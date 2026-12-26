#include "stdafx.h"
#include "terminalView.hpp"

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/ContentDialog.h>
#include <fmwidgets/FindBox.h>
#include <fmwidgets/Menu.h>

/// 플랫폼/프레임워크 헤더파일
#include <QAccessible>
#include <QClipboard>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPointer>
#include <QGlyphRun>
#include <QRawFont>

namespace hc::terminal
{
namespace
{
using fm::style::Token;
constexpr int Horizontal = 16, Vertical = 8, Border = 1;
constexpr int FontPixels = 17, LinePixels = 22;

QColor resolve(Color C, const fm::style::ThemeColors& Theme, Token Default)
{
    switch (C.index) {
    case -1: return Theme[Default];
    case 1: return Theme[Token::Danger];
    case 2: return Theme[Token::Ok];
    case 4: return Theme[Token::AccentFg];
    case 8: return Theme[Token::Fg3];
    default: return QColor::fromRgb(C.rgb);
    }
}

// 셸은 바탕이 어둡다고 보고 색을 고르는 일이 많아, 라이트 테마에서는 밝은 노랑이나 흰 글자가 바탕에 묻힌다.
// 기본 바탕 위의 16색 글자만 읽을 수 있을 만큼 본문 색 쪽으로 옮긴다. 바탕까지 정한 칸은 그대로 둔다.
QColor readable(QColor Color, const fm::style::ThemeColors& Theme)
{
    const auto& Ink = Theme[Token::Fg];
    const auto& Paper = Theme[Token::Field];
    const auto Mix = [](int From, int To) { return From + (To - From) / 8; };
    for (int Step = 0; Step < 30 && fm::style::contrastRatio(Color, Paper) < 4.5; ++Step)
        Color = QColor(Mix(Color.red(), Ink.red()), Mix(Color.green(), Ink.green()), Mix(Color.blue(), Ink.blue()));
    return Color;
}

Button button(Qt::MouseButtons Buttons)
{
    if (Buttons & Qt::LeftButton) return Button::Left;
    if (Buttons & Qt::RightButton) return Button::Right;
    if (Buttons & Qt::MiddleButton) return Button::Middle;
    return Button::None;
}
}

CTerminalView::CTerminalView(QWidget* Parent, int HistoryLimit, unsigned CodePage)
    : QWidget(Parent), terminal_({80, 28}, HistoryLimit, CodePage)
{
    setAttribute(Qt::WA_InputMethodEnabled);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAccessibleName(tr("터미널"));
    find_ = new fm::ui::FindBox(this);
    find_->hide();
    find_->setAccessibleName(tr("찾기"));
    find_->setPlaceholderText(tr("찾기"));
    find_->installEventFilter(this);
    connect(find_, &QLineEdit::returnPressed, this, [this] {
        terminal_.Find(find_->text(), QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier));
        refresh();
    });
    // Don't invoke panel callbacks or open dialogs from inside Ghostty's parser.
    terminal_.titleChanged = [this](const QString& Title) {
        QMetaObject::invokeMethod(this, [this, Title] { emit TitleChanged(Title); }, Qt::QueuedConnection);
    };
    terminal_.bell = [this] { QMetaObject::invokeMethod(this, &CTerminalView::Bell, Qt::QueuedConnection); };
    connect(&blink_, &QTimer::timeout, this, [this] {
        if (terminal_.Caret().blinking && preedit_.isEmpty()) {
            lit_ = !lit_;
            update(lineRect(terminal_.Caret().position.y()));
        }
    });
    connect(&scroll_, &QTimer::timeout, this, [this] {
        terminal_.Scroll(drag_.y() < 0 ? -1 : 1);
        extendSelection();
    });
    pump_.setSingleShot(true);
    connect(&pump_, &QTimer::timeout, this, &CTerminalView::drain);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] { update(); });
    QFont Font(QStringLiteral("D2Coding"));
    Font.setPixelSize(FontPixels);
    SetTerminalFont(Font);
}

void CTerminalView::SetTerminalFont(QFont Font)
{
    Font.setStyleHint(QFont::Monospace);
    Font.setKerning(false);
    Font.setStyleStrategy(QFont::PreferNoShaping);
    font_ = Font;
    auto Pixels = QFontInfo(Font).pixelSize();
    // D2Coding's half-em advances must not round up to whole logical pixels at 100% DPI.
    const auto Advance = Font.family() == QStringLiteral("D2Coding") ? Pixels / 2.0 : QFontMetricsF(Font).horizontalAdvance('0');
    cell_ = {qMax(1.0, Advance), qreal(qRound(Pixels * LinePixels / double(FontPixels)))};
    resizeGrid();
    update();
}

void CTerminalView::SetClipboardPolicy(std::function<bool(const QString&)> Write)
{
    terminal_.clipboardWrite = std::move(Write);
}

QRectF CTerminalView::CellRect(QPoint Cell) const
{
    return {Horizontal + Cell.x() * cell_.width(), Vertical + Border + Cell.y() * cell_.height(), cell_.width(), cell_.height()};
}

QPoint CTerminalView::CellAt(QPointF Pixel) const
{
    const QPointF P = Pixel - CellRect({}).topLeft();
    return {qBound(0, qFloor(P.x() / cell_.width()), Grid().width() - 1),
        qBound(0, qFloor(P.y() / cell_.height()), Grid().height() - 1)};
}

QRect CTerminalView::lineRect(int Row) const
{
    return {0, qRound(CellRect({0, Row}).top()), width(), qRound(cell_.height())};
}

void CTerminalView::resizeGrid()
{
    QSize Size(qBound(1, qFloor((width() - 2 * Horizontal) / cell_.width()), 1024),
        qBound(1, qFloor((height() - Border - 2 * Vertical) / cell_.height()), 512));
    auto Old = Grid();
    if (terminal_.Resize(Size, cell_.toSize())) {
        refresh();
        if (Old != Size) emit GridChanged(Size);
    }
}

void CTerminalView::resizeEvent(QResizeEvent*)
{
    const auto Hint = find_->sizeHint();
    const int Width = qMin(Hint.width(), qMax(1, width() - 2 * Horizontal));
    find_->setGeometry(width() - Width - Horizontal, Vertical, Width, Hint.height());
    resizeGrid();
}

void CTerminalView::Feed(QByteArray Bytes)
{
    if (Bytes.isEmpty()) return;
    queue_.enqueue(std::move(Bytes));
    if (!pump_.isActive()) pump_.start(0);
}

void CTerminalView::drain()
{
    QElapsedTimer Slice;
    Slice.start();
    qint64 Done = 0;
    do {
        const auto Part = QByteArrayView(queue_.constFirst()).sliced(offset_).first(
            qMin<qsizetype>(65536, queue_.constFirst().size() - offset_));
        terminal_.Feed(Part);
        Done += Part.size();
        offset_ += Part.size();
        if (offset_ == queue_.constFirst().size()) {
            queue_.dequeue();
            offset_ = 0;
        }
    } while (!queue_.isEmpty() && Slice.elapsed() < 3);
    if (!queue_.isEmpty()) pump_.start(0);
    if (queue_.isEmpty() || !frame_.isValid() || frame_.elapsed() >= 16)
        refresh();
    else if (auto Replies = terminal_.TakeReplies(); !Replies.isEmpty())
        emit BytesReady(Replies);
    emit BytesApplied(Done);
}

void CTerminalView::refresh()
{
    const auto Old = terminal_.Caret();
    const auto Dirty = terminal_.Refresh();
    const auto Cursor = terminal_.Caret();
    frame_.start();
    QRegion Region;
    for (int Y : Dirty)
        Region += lineRect(Y);
    if (Old != Cursor) {
        Region += lineRect(Old.position.y());
        Region += lineRect(Cursor.position.y());
        lit_ = true;
        if (hasFocus()) QGuiApplication::inputMethod()->update(Qt::ImCursorRectangle);
    }
    if (!Region.isEmpty()) update(Region);
    if (Cursor.visible && (Old != Cursor || Dirty.contains(Cursor.position.y()))) {
        QString Text;
        for (const auto& C : terminal_.Row(Cursor.position.y())) {
            if (C.width) Text += C.invisible || C.text.isEmpty() ? QStringLiteral(" ") : C.text;
        }
        while (Text.endsWith(' ')) Text.chop(1);
        if (Text != accessibleDescription()) {
            setAccessibleDescription(Text);
            QAccessibleEvent Changed(this, QAccessible::DescriptionChanged);
            QAccessible::updateAccessibility(&Changed);
        }
    }
    if (history_ != terminal_.History()) {
        history_ = terminal_.History();
        emit HistoryChanged(history_);
    }
    if (auto Replies = terminal_.TakeReplies(); !Replies.isEmpty())
        emit BytesReady(Replies);
}

void CTerminalView::paintEvent(QPaintEvent* Event)
{
    const auto& Theme = fm::style::themeColorsFor(this);
    QPainter Painter(this);
    Painter.setFont(font_);
    Painter.fillRect(Event->rect(), Theme[Token::Field]);
    Painter.fillRect(0, 0, width(), Border, Theme[Token::Line]);
    const auto Caret = terminal_.Caret();
    const auto Ink = caret_.isValid() ? caret_ : Theme[Token::Fg];
    const auto Metrics = QFontMetricsF(font_);
    const auto Baseline = (cell_.height() - Metrics.height()) / 2 + Metrics.ascent();
    // Explicit glyph positions keep fractional advances independent of font hinting.
    const auto Raw = QRawFont::fromFont(font_);
    quint32 Map[128]{};
    QColor Basic[16];
    QVector<quint32> Glyphs;
    QVector<QPointF> Positions;
    auto Simple = [](const Cell& C) {
        return C.width == 1 && C.text.size() == 1 && C.text.front().unicode() >= 32 && C.text.front().unicode() < 127
            && !C.italic && !C.bold && !C.strike && !C.underline && !C.link && !C.invisible && !C.faint
            && !C.selected && !C.inverse && C.background.index == -1;
    };
    for (int Y = 0; Y < Grid().height(); ++Y) {
        if (!Event->region().intersects(lineRect(Y))) continue;
        auto& Row = terminal_.Row(Y);
        for (int X = 0; X < Row.size(); ++X) {
            const auto& C = Row[X];
            if (!C.width) continue;
            QRectF Box = CellRect({X, Y});
            Box.setWidth(cell_.width() * C.width);
            const bool CursorHere = Caret.visible && Caret.position == QPoint(X, Y)
                && (!hasFocus() || !Caret.blinking || lit_) && preedit_.isEmpty();
            QColor Fg = resolve(C.foreground, Theme, Token::Fg);
            QColor Bg = resolve(C.background, Theme, Token::Field);
            if (C.background.index == -1 && C.foreground.index >= 0 && C.foreground.index < 16) {
                auto& Shown = Basic[C.foreground.index];
                if (!Shown.isValid()) Shown = readable(Fg, Theme);
                Fg = Shown;
            }
            if (C.inverse) std::swap(Fg, Bg);
            if (C.selected) {
                Bg = Theme[Token::Sel];
                Fg = Theme[Theme.fillsSelection() ? Token::OnAccent : Token::Fg];
            }
            if (!CursorHere && Simple(C) && Raw.isValid()) {
                Glyphs.clear();
                Positions.clear();
                for (int I = X; I < Row.size(); ++I) {
                    const auto& Next = Row[I];
                    if (!Simple(Next) || Next.foreground != C.foreground || (Caret.visible && Caret.position == QPoint(I, Y)))
                        break;
                    auto& Index = Map[Next.text.front().unicode()];
                    if (!Index) {
                        const auto Ids = Raw.glyphIndexesForString(Next.text);
                        if (Ids.isEmpty() || !Ids.front()) break;
                        Index = Ids.front();
                    }
                    Glyphs.append(Index);
                    Positions.append({I * cell_.width(), 0});
                }
                if (!Glyphs.isEmpty()) {
                    QGlyphRun Run;
                    Run.setRawFont(Raw);
                    Run.setRawData(Glyphs.constData(), Positions.constData(), int(Glyphs.size()));
                    Painter.setPen(Fg);
                    Painter.drawGlyphRun(CellRect({0, Y}).topLeft() + QPointF(0, Baseline), Run);
                    X += int(Glyphs.size()) - 1;
                    continue;
                }
            }
            if (Bg != Theme[Token::Field]) Painter.fillRect(Box, Bg);
            if (CursorHere && hasFocus() && Caret.shape == Cursor::Block) {
                Painter.fillRect(Box.adjusted(0, 1, 0, -2), Ink);
                Fg = Bg;
            }
            if (!C.invisible && (!C.text.isEmpty() || C.underline)) {
                QFont Font = font_;
                if (C.bold) Font.setBold(true);
                if (C.italic) Font.setItalic(true);
                if (C.underline || C.link) Font.setUnderline(true);
                if (C.strike) Font.setStrikeOut(true);
                if (C.faint) Fg.setAlphaF(0.6f);
                Painter.setFont(Font);
                Painter.setPen(Fg);
                Painter.drawText(Box.topLeft() + QPointF(0, Baseline), C.text);
            }
            if (CursorHere) {
                if (!hasFocus() || Caret.shape == Cursor::Hollow) {
                    Painter.setPen(Ink);
                    Painter.drawRect(Box.adjusted(0, 0, -1, -1));
                } else if (Caret.shape == Cursor::Bar) {
                    Painter.fillRect(QRectF(Box.topLeft(), QSizeF(2, Box.height())), Ink);
                } else if (Caret.shape == Cursor::Underline) {
                    Painter.fillRect(Box.adjusted(0, Box.height() - 2, 0, 0), Ink);
                }
            }
        }
    }
    if (!preedit_.isEmpty() && Caret.visible) {
        QRectF At = CellRect(Caret.position);
        At.setWidth(qMax(At.width() * 2, Metrics.horizontalAdvance(preedit_)));
        const auto Paper = composition_.background();
        Painter.fillRect(At, Paper.style() == Qt::NoBrush ? QBrush(Theme[Token::Field]) : Paper);
        auto Font = font_;
        Font.setUnderline(composition_.fontUnderline());
        Painter.setFont(Font);
        Painter.setPen(composition_.foreground().style() == Qt::NoBrush ? Ink : composition_.foreground().color());
        Painter.drawText(At.topLeft() + QPointF(0, Baseline), preedit_);
    }
}

void CTerminalView::send(const QByteArray& Bytes)
{
    if (Bytes.isEmpty()) return;
    terminal_.Bottom();
    terminal_.ClearSelection();
    refresh();
    emit BytesReady(Bytes);
}

void CTerminalView::Copy()
{
    const auto Text = SelectedText();
    if (!Text.isEmpty()) QApplication::clipboard()->setText(Text);
}

void CTerminalView::Paste()
{
    const auto Text = QApplication::clipboard()->text();
    if (Text.isEmpty()) return;
    if (confirm_ && Terminal::NeedsConfirmation(Text)) {
        QPointer<CTerminalView> Alive(this);
        using Dialog = fm::ui::ContentDialog;
        const auto Result = Dialog::ask(this, tr("여러 줄을 붙여 넣기 전에 확인"), tr("터미널에 여러 줄을 붙여 넣을까요?"),
            tr("붙여넣기(&O)"), {}, tr("취소(&C)"), Dialog::CloseButton);
        if (!Alive || Result != Dialog::Primary) return;
    }
    send(terminal_.Paste(Text));
}

void CTerminalView::Find()
{
    find_->show();
    find_->setFocus();
    find_->selectAll();
}

void CTerminalView::Clear()
{
    terminal_.Bottom();
    terminal_.Clear();
    refresh();
}

bool CTerminalView::eventFilter(QObject* Watched, QEvent* Event)
{
    if (Watched == find_ && (Event->type() == QEvent::KeyPress || Event->type() == QEvent::ShortcutOverride)
        && static_cast<QKeyEvent*>(Event)->key() == Qt::Key_Escape) {
        Event->accept();
        if (Event->type() == QEvent::KeyPress) {
            find_->hide();
            setFocus();
        }
        return true;
    }
    return QWidget::eventFilter(Watched, Event);
}

bool CTerminalView::event(QEvent* Event)
{
    // A find field can propagate Return and modifier releases to its parent.
    if (find_ && find_->hasFocus()) return QWidget::event(Event);
    switch (Event->type()) {
    case QEvent::ShortcutOverride:
        Event->setAccepted(!hostKeys_ || !hostKeys_(static_cast<QKeyEvent*>(Event)->keyCombination()));
        return true;
    case QEvent::KeyPress:
    case QEvent::KeyRelease:
        Event->accept();
        handleKey(static_cast<QKeyEvent*>(Event));
        return true;
    default:
        return QWidget::event(Event);
    }
}

void CTerminalView::handleKey(QKeyEvent* Event)
{
    const auto Key = Event->key();
    const auto Mods = Event->modifiers();
    const bool Release = Event->type() == QEvent::KeyRelease;
    if (hostKeys_ && hostKeys_(Event->keyCombination())) return;
    if (Mods == (Qt::ControlModifier | Qt::ShiftModifier)
        && (Key == Qt::Key_C || Key == Qt::Key_V || Key == Qt::Key_F || Key == Qt::Key_K)) {
        if (Release || Event->isAutoRepeat()) return;
        finishComposition();
        if (Key == Qt::Key_C) Copy();
        if (Key == Qt::Key_V) Paste();
        if (Key == Qt::Key_F) Find();
        if (Key == Qt::Key_K) Clear();
        return;
    }
    if (Mods == Qt::ControlModifier && (Key == Qt::Key_QuoteLeft || Key == Qt::Key_Tab)) {
        if (Release || Event->isAutoRepeat()) return;
        finishComposition();
        if (Key == Qt::Key_Tab) emit NextTabRequested();
        else emit PanelRequested();
        return;
    }
    if (!preedit_.isEmpty()) return;
    send(terminal_.Key(Key, Mods, Event->text(), Release, Event->isAutoRepeat()));
}

void CTerminalView::finishComposition()
{
    if (preedit_.isEmpty()) return;
    QGuiApplication::inputMethod()->reset();
    preedit_.clear();
    update(lineRect(terminal_.Caret().position.y()));
}

void CTerminalView::inputMethodEvent(QInputMethodEvent* Event)
{
    preedit_ = Event->preeditString();
    composition_ = {};
    composition_.setFontUnderline(true);
    for (const auto& Item : Event->attributes()) {
        if (Item.type == QInputMethodEvent::TextFormat)
            composition_ = Item.value.value<QTextFormat>().toCharFormat();
    }
    Event->accept();
    update(lineRect(terminal_.Caret().position.y()));
    if (!Event->commitString().isEmpty())
        send(terminal_.Encode(Event->commitString()));
}

QVariant CTerminalView::inputMethodQuery(Qt::InputMethodQuery Query) const
{
    if (Query == Qt::ImCursorRectangle || Query == Qt::ImAnchorRectangle)
        return CellRect(terminal_.Caret().position).toAlignedRect();
    if (Query == Qt::ImCursorPosition || Query == Qt::ImAnchorPosition) return 0;
    if (Query == Qt::ImSurroundingText || Query == Qt::ImCurrentSelection) return QString();
    return QWidget::inputMethodQuery(Query);
}

void CTerminalView::setInputCaretColor(const QColor& Color)
{
    if (Color == caret_) return;
    caret_ = Color;
    update(lineRect(terminal_.Caret().position.y()));
}

void CTerminalView::focusOutEvent(QFocusEvent* Event)
{
    finishComposition();
    dragging_ = false;
    scroll_.stop();
    blink_.stop();
    QWidget::focusOutEvent(Event);
    update(lineRect(terminal_.Caret().position.y()));
}

void CTerminalView::focusInEvent(QFocusEvent* Event)
{
    QWidget::focusInEvent(Event);
    lit_ = true;
    if (QApplication::cursorFlashTime() > 0)
        blink_.start(QApplication::cursorFlashTime() / 2);
    update(lineRect(terminal_.Caret().position.y()));
}

QPoint CTerminalView::mousePixel(QPointF Pixel) const
{
    const auto Relative = Pixel - CellRect({}).topLeft();
    return {qFloor(Relative.x() * cell_.toSize().width() / cell_.width()), qFloor(Relative.y())};
}

void CTerminalView::mouse(QMouseEvent* Event, MouseAction Action)
{
    bool Local = dragging_ || !terminal_.MouseTracking() || Event->modifiers().testFlag(Qt::ShiftModifier);
    if (!Local) {
        auto Which = Action == MouseAction::Motion ? button(Event->buttons()) : button(Event->button());
        auto Bytes = terminal_.Mouse(Action, Which, mousePixel(Event->position()), Event->modifiers());
        if (!Bytes.isEmpty()) emit BytesReady(Bytes);
        return;
    }
    if (Action == MouseAction::Press && Event->button() == Qt::LeftButton) {
        scroll_.stop();
        dragging_ = false;
        const auto At = CellAt(Event->position());
        const bool Triple = doubleClick_.isValid() && doubleClick_.elapsed() < QApplication::doubleClickInterval()
            && (Event->position() - clicked_).manhattanLength() < QApplication::startDragDistance();
        doubleClick_.invalidate();
        if (Triple) {
            terminal_.Select({0, At.y()}, {Grid().width() - 1, At.y()});
        } else if (Event->type() == QEvent::MouseButtonDblClick) {
            clicked_ = Event->position();
            doubleClick_.start();
            const auto& Row = terminal_.Row(At.y());
            auto Separator = [&](int I) {
                const auto& C = Row[I];
                return C.width && (C.text.isEmpty() || C.text.front().isSpace()
                    || QStringLiteral("'\"()[]{}<>\u2018\u2019\u201c\u201d").contains(C.text.front()));
            };
            int Left = At.x(), Right = Left;
            if (!Separator(Left)) {
                while (Left && !Separator(Left - 1)) --Left;
                while (Right + 1 < Row.size() && !Separator(Right + 1)) ++Right;
            }
            terminal_.Select({Left, At.y()}, {Right, At.y()});
        } else {
            dragging_ = true;
            anchor_ = At + QPoint(0, terminal_.ViewportTop());
            terminal_.ClearSelection();
        }
    } else if (dragging_) {
        drag_ = Event->position();
        if (Action == MouseAction::Release) dragging_ = false;
        if (dragging_ && (drag_.y() < 0 || drag_.y() >= height())) {
            if (!scroll_.isActive()) scroll_.start(45);
        } else scroll_.stop();
        extendSelection();
        return;
    } else return;
    refresh();
}

void CTerminalView::extendSelection()
{
    const auto Cell = CellAt(drag_) + QPoint(0, terminal_.ViewportTop());
    if (Cell != anchor_) terminal_.SelectRows(anchor_, Cell);
    else terminal_.ClearSelection();
    refresh();
}

void CTerminalView::mouseDoubleClickEvent(QMouseEvent* Event) { mouse(Event, MouseAction::Press); }
void CTerminalView::mousePressEvent(QMouseEvent* Event) { mouse(Event, MouseAction::Press); }
void CTerminalView::mouseReleaseEvent(QMouseEvent* Event) { mouse(Event, MouseAction::Release); }
void CTerminalView::mouseMoveEvent(QMouseEvent* Event) { mouse(Event, MouseAction::Motion); }

void CTerminalView::contextMenuEvent(QContextMenuEvent* Event)
{
    if (terminal_.MouseTracking() && !Event->modifiers().testFlag(Qt::ShiftModifier)) return;
    auto* Menu = new fm::ui::Menu(this);
    Menu->setAttribute(Qt::WA_DeleteOnClose);
    Menu->addAction(tr("복사") + "\tCtrl+Shift+C", this, &CTerminalView::Copy)->setEnabled(!SelectedText().isEmpty());
    Menu->addAction(tr("붙여넣기") + "\tCtrl+Shift+V", this, &CTerminalView::Paste);
    Menu->addAction(tr("찾기") + "\tCtrl+Shift+F", this, &CTerminalView::Find);
    Menu->addAction(tr("화면 지우기") + "\tCtrl+Shift+K", this, &CTerminalView::Clear);
    Menu->popup(Event->globalPos());
}

void CTerminalView::wheelEvent(QWheelEvent* Event)
{
    wheel_ += Event->angleDelta().y();
    const auto Steps = wheel_ / 120;
    wheel_ %= 120;
    if (!Steps) return;
    if (terminal_.MouseTracking() && !Event->modifiers().testFlag(Qt::ShiftModifier)) {
        const auto Which = Steps > 0 ? Button::WheelUp : Button::WheelDown;
        for (int I = 0; I < qAbs(Steps); ++I) {
            auto Bytes = terminal_.Mouse(MouseAction::Press, Which, mousePixel(Event->position()), Event->modifiers());
            if (!Bytes.isEmpty()) emit BytesReady(Bytes);
        }
    } else if (terminal_.Alternate()) {
        send(terminal_.Key(Steps > 0 ? Qt::Key_Up : Qt::Key_Down).repeated(qAbs(Steps)));
    } else {
        terminal_.Scroll(-Steps * QApplication::wheelScrollLines());
        refresh();
    }
}
}
