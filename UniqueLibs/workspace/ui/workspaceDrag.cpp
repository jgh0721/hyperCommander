#include "stdafx.h"
#include "workspaceDrag.hpp"

/// 모듈

/// UIs
#include "workspacePicture.hpp"
#include "workspaceWidgets.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractButton>
#include <QApplication>
#include <QGraphicsOpacityEffect>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#ifdef Q_OS_WIN
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#endif

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui::workspace {
using fm::style::Token;

namespace {
class Outline final : public QWidget {
public:
    explicit Outline(QWidget* Button) : QWidget(Button->window())
    {
        setObjectName("hc.workspace.dropOutline");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setGeometry(QRect(Button->mapTo(parentWidget(), QPoint()), Button->size()).adjusted(-4, -4, 4, 4));
        show();
        raise();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter Painter(this);
        Painter.setRenderHint(QPainter::Antialiasing);
        Painter.setPen(QPen(InkColor(Ink::Accent, this), 2));
        Painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 10, 10);
    }
};
}

class DragPicture final : public QWidget {
public:
    DragPicture(QWidget* Source, Entry Value)
        : QWidget(Source, Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowStaysOnTopHint
            | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput), entry_(std::move(Value))
    {
        setObjectName("hc.workspace.dragPicture");
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

    void Follow(const QPoint& At, bool Merge, bool Outside)
    {
        const int Width = Merge ? 240 : 336;
        const QSize Size(Width, 36 + qRound((Width - 4) * .522));
        panel_ = QRect(QPoint(32, 24), Size);
        const auto Text = Merge ? CWorkspaceButton::tr("놓으면 이 창으로 합칩니다") : Outside ? CWorkspaceButton::tr("놓으면 새 창으로 분리합니다") : QString();
        const QFontMetrics Metrics(fm::style::pixelFont(font(), 12));
        const QPoint Offset = Merge ? QPoint(48, -12) : QPoint(160, 144);
        tip_ = QRect(panel_.topLeft() + (Merge ? QPoint(80, 136) : QPoint(192, 168)), QSize(Metrics.horizontalAdvance(Text) + 18, Metrics.height() + 10));
        const QSize Whole(qMax(panel_.right() + 33, tip_.right() + 12), panel_.bottom() + 41);
        QPoint Origin = At - Offset - panel_.topLeft();
        if (auto* Screen = QGuiApplication::screenAt(At)) {
            const auto Bounds = Screen->geometry();
            Origin.setX(qBound(Bounds.left() - 32, Origin.x(), qMax(Bounds.left(), Bounds.right() - Whole.width() + 8)));
            Origin.setY(qBound(Bounds.top() - 24, Origin.y(), qMax(Bounds.top(), Bounds.bottom() - Whole.height() + 32)));
        }
        setGeometry(QRect(Origin, Whole));
        if (text_ != Text) { text_ = Text; update(); }
        if (!isVisible()) show();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        const auto& Colors = fm::style::themeColorsFor(this);
        QPainter Painter(this);
        Painter.setRenderHint(QPainter::Antialiasing);
        PaintSoftShadow(&Painter, panel_, Colors[Token::Shadow]);
        Painter.setBrush(Colors[Token::AccentSoft]);
        Painter.setPen(QPen(Colors[Token::Accent], 2));
        Painter.drawRoundedRect(QRectF(panel_).adjusted(1, 1, -1, -1), 7, 7);
        const auto Header = panel_.adjusted(10, 2, -10, 0);
        PaintMark(&Painter, MarkOf(entry_.icon_), QRectF(Header.x(), Header.y() + 8, 16, 16), Colors[Token::Fg], this);
        Painter.setPen(Colors[Token::Fg]);
        Painter.setFont(fm::style::pixelFont(font(), 15, QFont::DemiBold));
        Painter.drawText(QRect(Header.x() + 24, Header.y(), Header.width() - 24, 32), Qt::AlignVCenter | Qt::AlignLeft,
            Painter.fontMetrics().elidedText(entry_.name_, Qt::ElideRight, Header.width() - 24));
        const auto Area = panel_.adjusted(2, 34, -2, -2);
        QPainterPath Clip;
        Clip.addRoundedRect(Area, 5, 5);
        Painter.setClipPath(Clip);
        Painter.fillRect(Area, Colors[Token::Surface]);
        if (entry_.picture_.isNull()) PaintBoxes(&Painter, Area, BoxesOf(entry_), this);
        else {
            const auto Fitted = FitPicture(entry_.picture_, Area.size(), devicePixelRatioF());
            Painter.drawPixmap(Fitted.place_.translated(Area.topLeft()), Fitted.picture_, QRectF(Fitted.picture_.rect()));
        }
        Painter.setClipping(false);
        if (text_.isEmpty()) return;
        Painter.setBrush(Colors[Token::Surface]);
        Painter.setPen(QPen(Colors[Token::Line], 1));
        Painter.drawRoundedRect(QRectF(tip_).adjusted(.5, .5, -.5, -.5), 4, 4);
        Painter.setPen(Colors[Token::Fg]);
        Painter.setFont(fm::style::pixelFont(font(), 12));
        Painter.drawText(tip_, Qt::AlignCenter, text_);
    }

private:
    Entry entry_;
    QRect panel_, tip_;
    QString text_;
};

WorkspaceDrag::WorkspaceDrag(QAbstractButton* Source, QWidget* Host, Read Value)
    : QObject(Source), source_(Source), host_(Host), read_(std::move(Value))
{
    Source->installEventFilter(this);
}

WorkspaceDrag::~WorkspaceDrag()
{
    if (target_) target_->setDropActive(false);
    delete outline_;
}

void WorkspaceDrag::move(const QPoint& Global)
{
    // 끌기 그림은 입력을 받지 않으므로 바로 아래에 있는 실제 단추를 찾는다.
    CWorkspaceButton* Target = nullptr;
    const auto At = [&](QWidget* Window) -> CWorkspaceButton* {
        if (!Window || Window == host_->window() || !Window->isVisible() || Window->isMinimized()) return nullptr;
        for (auto* Hit = Window->childAt(Window->mapFromGlobal(Global)); Hit; Hit = Hit->parentWidget()) {
            if (auto* Button = qobject_cast<CWorkspaceButton*>(Hit)) return Button->isEnabled() ? Button : nullptr;
            if (Hit->isWindow()) break;
        }
        return nullptr;
    };
    // 입력이 투명한 끌기 그림 밑에서도 실제로 포인터가 닿는 창 하나만 본다.
    QWidget* Top = nullptr;
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName() == "windows") {
        if (auto* Screen = QGuiApplication::screenAt(Global)) {
            const auto Origin = Screen->geometry().topLeft();
            const auto Point = Origin + (Global - Origin) * Screen->devicePixelRatio();
            const auto Root = GetAncestor(WindowFromPoint({Point.x(), Point.y()}), GA_ROOT);
            DWORD Cloaked = 0;
            if (Root && SUCCEEDED(DwmGetWindowAttribute(Root, DWMWA_CLOAKED, &Cloaked, sizeof(Cloaked))) && !Cloaked)
                Top = QWidget::find(reinterpret_cast<WId>(Root));
        }
    } else
#endif
    {
        Top = QApplication::topLevelAt(Global);
        if (Top == picture_) {
            picture_->hide();
            Top = QApplication::topLevelAt(Global);
        }
    }
    Target = At(Top);
    const auto Value = read_();
    if (Value.otherWindow_ || (Value.current_ && !Value.detached_ && !Value.canDetach_)) Target = nullptr;
    if (target_ != Target || (!Target && outline_)) {
        if (target_) target_->setDropActive(false);
        delete outline_;
        target_ = Target;
        if (Target) {
            Target->setDropActive(true);
            outline_ = new Outline(Target);
        }
    }
    merging_ = Target != nullptr;
    outside_ = !Target && !host_->window()->frameGeometry().contains(Global)
        && !Value.otherWindow_ && Value.canDetach_;
    picture_->Follow(Global, Target, outside_);
}

void WorkspaceDrag::stop()
{
    armed_ = merging_ = false;
    qApp->removeEventFilter(this);
    if (target_) target_->setDropActive(false);
    delete outline_;
    target_.clear();
    if (!picture_) return;
    delete picture_;
    source_->setGraphicsEffect(nullptr);
    emit dragging(false);
}

bool WorkspaceDrag::eventFilter(QObject* Object, QEvent* Event)
{
    const auto Type = Event->type();
    if (!armed_) {
        // Esc 뒤 같은 단추 위로 돌아와 놓아도 클릭이 되지 않는다.
        if (cancelled_ && Object == source_) {
            if (Type == QEvent::MouseButtonPress) cancelled_ = false;
            if (Type == QEvent::MouseMove && static_cast<QMouseEvent*>(Event)->buttons().testFlag(Qt::LeftButton)) return true;
            if (Type == QEvent::MouseButtonRelease) { cancelled_ = false; return true; }
        }
        if (Object == source_ && Type == QEvent::MouseButtonPress && host_) {
            const auto* Mouse = static_cast<QMouseEvent*>(Event);
            if (Mouse->button() != Qt::LeftButton) return false;
            id_ = read_().id_;
            if (id_.isEmpty()) return false;
            start_ = Mouse->globalPosition().toPoint();
            armed_ = true;
            qApp->installEventFilter(this);
        }
        return false;
    }
    if (!host_ || (Object == source_ && Type == QEvent::Hide) || Type == QEvent::ApplicationDeactivate) {
        stop();
        return false;
    }
    if (picture_ && (Type == QEvent::ShortcutOverride || Type == QEvent::KeyPress)) {
        Event->accept();
        if (Type == QEvent::KeyPress && static_cast<QKeyEvent*>(Event)->key() == Qt::Key_Escape) {
            cancelled_ = true;
            stop();
        }
        return true;
    }
    // QWindow에 오는 원본 이벤트를 막으면 Qt가 마우스 붙들기를 풀지 못한다.
    if (!Object->isWidgetType() || (Type != QEvent::MouseMove && Type != QEvent::MouseButtonRelease)) return false;
    const auto* Mouse = static_cast<QMouseEvent*>(Event);
    const auto At = Mouse->globalPosition().toPoint();
    if (Type == QEvent::MouseButtonRelease && Mouse->button() != Qt::LeftButton) return false;
    if (!picture_ && Type == QEvent::MouseButtonRelease) { stop(); return false; }
    if (Type == QEvent::MouseMove && !Mouse->buttons().testFlag(Qt::LeftButton)) { stop(); return false; }
    auto Value = read_();
    if (Value.id_ != id_) { source_->setDown(false); stop(); return true; }
    if (!picture_) {
        if ((At - start_).manhattanLength() < QApplication::startDragDistance()) return false;
        source_->setDown(false);
        auto* Fade = new QGraphicsOpacityEffect;
        Fade->setOpacity(.4);
        source_->setGraphicsEffect(Fade);
        emit pictureRequested(id_, &Value.picture_);
        picture_ = new DragPicture(source_, Value);
        emit dragging(true);
    }
    const bool Merge = merging_;
    const auto Before = target_;
    move(At);
    if (Type == QEvent::MouseButtonRelease) {
        // 이미 합치기로 안내한 단추가 사라지거나 다른 창이 그 자리를 덮었다.
        if (Merge && (!Before || Before != target_)) { stop(); return true; }
        const auto Target = target_;
        const bool Outside = outside_;
        stop();
        if (Target) emit merge(id_, Target);
        else if (Outside) emit detach(id_, At);
        else if (host_ && host_->window()->frameGeometry().contains(At)) emit inside(id_, At);
    }
    return true;
}
}
