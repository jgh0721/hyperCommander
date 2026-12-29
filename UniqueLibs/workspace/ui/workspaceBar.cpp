#include "stdafx.h"
#include "workspaceBar.hpp"

/// 모듈

/// UIs
#include "workspaceDrag.hpp"
#include "workspaceMarks.hpp"
#include "workspaceWidgets.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/qtPopupPanel.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/PaperFluentChrome.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/InputIndicator.h>
#include <fmwidgets/Menu.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QDragEnterEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLoggingCategory>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScreen>
#include <imm.h>

#pragma comment(lib, "imm32.lib")

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcWorkspaceBar, "hc.workspace.bar")

namespace hc::ui::workspace {
using fm::style::Token;
using fm::ui::InputIndicator;
using fm::ui::InputLanguage;

namespace {
constexpr int Tall = 32, NameRoom = 200, ListWidth = 304, RowTall = 32, ListGap = 8;

QFont NameFont(const QWidget* On, bool Heavy) { return fm::style::pixelFont(On->font(), 15, Heavy ? QFont::DemiBold : QFont::Normal); }
int   Height(const QWidget* On) { return qMax(Tall, QFontMetrics(NameFont(On, true)).height() + 12); }
QString MenuText(QString Text) { return Text.replace('&', QStringLiteral("&&")); }

int Others(const QList<Entry>& Entries)
{
    return int(std::count_if(Entries.cbegin(), Entries.cend(), [](const Entry& Item) { return Item.otherWindow_; }));
}

qreal WindowWidth(int Count, const QWidget* On)
{
    return Count ? 24 + QFontMetricsF(NameFont(On, false)).horizontalAdvance(QString::number(Count)) : 0;
}

void DrawWindows(QPainter* Painter, const QWidget* On, qreal X, int Count)
{
    if (!Count) return;
    PaintMark(Painter, Mark::Window, QRectF(X, On->height() / 2.0 - 6, 12, 12), InkColor(Ink::Link, On), On);
    Painter->setFont(NameFont(On, false));
    Painter->setPen(InkColor(Ink::Text, On));
    Painter->drawText(QRectF(X + 16, 0, WindowWidth(Count, On) - 23, On->height()), Qt::AlignVCenter | Qt::AlignLeft, QString::number(Count));
}
}

// ---------------------------------------------------------------- 단추 하나

// 그림 · 이름 · 번호 · 표시 · 꺾쇠. 바탕은 제품 단추 그대로다.
class SingleButton final : public QPushButton {
public:
    explicit SingleButton(QWidget* Parent) : QPushButton(Parent)
    {
        setObjectName("hc.workspace.button.single");
        setAutoDefault(false);
        setFocusPolicy(Qt::TabFocus);       // 눌러도 파일 목록의 포커스를 빼앗지 않는다
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }
    void Show(const Entry& Value, const QString& Waiting, int Count, bool Compact, int Others)
    {
        entry_ = Value;
        waiting_ = Waiting;
        count_ = Count;
        others_ = Others;
        compact_ = Compact;
        auto Text = CWorkspaceButton::tr("워크스페이스: %1").arg(Value.name_);
        if (Value.number_) Text += QStringLiteral(", ") + CWorkspaceButton::tr("번호 %1").arg(Value.number_);
        if (Others) Text += QStringLiteral(", ") + CWorkspaceButton::tr("다른 창 %1개").arg(Others);
        if (Compact) Text += QStringLiteral(", ") + CWorkspaceButton::tr("모두 %1개").arg(Count);
        if (!Waiting.isEmpty()) Text += QStringLiteral(", ") + Waiting;
        setAccessibleName(Text);
        setToolTip(Text);
        updateGeometry();
        update();
    }
    void SetOpen(bool On) { open_ = On; update(); }

    QSize sizeHint() const override { return {WidthOf(compact_), Height(this)}; }
    int WidthOf(bool Compact) const
    {
        // 테두리와 여백 17, 그림 16, 간격 8, 개수. 답을 기다리는 곳이 있으면 간격 8, 표시 12.
        if (Compact) return qRound(34 + 16 + 8 + countWidth() + otherWidth() + (waiting_.isEmpty() ? 0 : 20));
        // 테두리와 여백 17, 그림 16, 간격 8, 이름, 간격 8, 번호, 간격 8, 꺾쇠 16.
        qreal Width = 34 + 16 + 8 + nameWidth() + 8 + 16;
        if (entry_.number_) Width += numberWidth() + 8;
        if (!waiting_.isEmpty()) Width += waitingWidth() + 8;
        return qRound(Width + otherWidth());
    }
    // 더 좁아지면 이름이 한두 글자만 남는다. 그때는 줄을 가진 쪽이 그림과 개수로 바꾼다.
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter Painter(this);
        PaintButtonFrame(&Painter, this, open_);
        const auto Name = NameFont(this, true);
        const QFontMetricsF Metrics(Name);
        const qreal Middle = height() / 2.0;
        // 자리가 모자라면 이름부터 줄인다.
        const qreal Over = qMax<qreal>(0, sizeHint().width() - width());
        const qreal Room = qMax<qreal>(24, nameWidth() - Over);
        qreal At = 17;
        PaintMark(&Painter, MarkOf(entry_.icon_), QRectF(At, Middle - 8, 16, 16), InkColor(Ink::Text, this), this);
        At += 24;
        Painter.setFont(Name);
        Painter.setPen(InkColor(Ink::Text, this));
        if (compact_) {
            Painter.drawText(QRectF(At, 0, countWidth() + 1, height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, QString::number(count_));
            DrawWindows(&Painter, this, At + countWidth() + 8, others_);
            if (!waiting_.isEmpty()) PaintMark(&Painter, Mark::Warn, QRectF(At + countWidth() + 8 + otherWidth(), Middle - 6, 12, 12), InkColor(Ink::Warn, this), this);
            return;
        }
        Painter.drawText(QRectF(At, 0, Room + 1, height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, Metrics.elidedText(entry_.name_, Qt::ElideRight, Room));
        At += Room + 8;
        if (entry_.number_) {
            Painter.setFont(fm::style::pixelFont(font(), 12));
            Painter.setPen(InkColor(Ink::Faint, this));
            Painter.drawText(QRectF(At, 0, numberWidth() + 1, height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, QString::number(entry_.number_));
            At += numberWidth() + 8;
        }
        DrawWindows(&Painter, this, At, others_);
        At += otherWidth();
        if (!waiting_.isEmpty()) {
            PaintMark(&Painter, Mark::Warn, QRectF(At, Middle - 6, 12, 12), InkColor(Ink::Warn, this), this);
            Painter.setFont(NameFont(this, false));
            Painter.setPen(InkColor(Ink::Text, this));
            Painter.drawText(QRectF(At + 16, 0, waitingWidth() - 15, height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, waiting_);
        }
        PaintMark(&Painter, Mark::Down, QRectF(width() - 33, Middle - 8, 16, 16), InkColor(Ink::Text, this), this);
    }
    void keyPressEvent(QKeyEvent* Event) override
    {
        if (Event->key() == Qt::Key_Return || Event->key() == Qt::Key_Enter || Event->key() == Qt::Key_Down) { click(); return; }
        QPushButton::keyPressEvent(Event);
    }

private:
    qreal otherWidth() const { return WindowWidth(others_, this); }
    qreal nameWidth() const { return qMin<qreal>(NameRoom, QFontMetricsF(NameFont(this, true)).horizontalAdvance(entry_.name_)); }
    qreal numberWidth() const { return QFontMetricsF(fm::style::pixelFont(font(), 12)).horizontalAdvance(QString::number(entry_.number_)); }
    qreal countWidth() const { return QFontMetricsF(NameFont(this, true)).horizontalAdvance(QString::number(count_)); }
    qreal waitingWidth() const { return 16 + QFontMetricsF(NameFont(this, false)).horizontalAdvance(waiting_); }

    Entry   entry_;
    QString waiting_;
    int     count_ = 0, others_ = 0;
    bool    open_ = false, compact_ = false;
};

// ---------------------------------------------------------------- 모두 펼치기

// 이어 붙인 단추 하나. 줄 전체의 둥근 틀에서 자기 몫만 그린다.
class SegmentButton final : public QPushButton {
public:
    SegmentButton(QWidget* Row) : QPushButton(Row)
    {
        setCheckable(true);
        setAutoDefault(false);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setAttribute(Qt::WA_Hover);
    }
    void Show(const Entry& Value, int Count)
    {
        entry_ = Value;
        others_ = Value.current_ ? Count : 0;
        setObjectName(QStringLiteral("hc.workspace.segment.") + Value.id_);
        setChecked(Value.current_);
        // Tab 은 지금 것에서 한 번만 멈추고 ←→로 옮긴다.
        setFocusPolicy(Value.current_ ? Qt::TabFocus : Qt::NoFocus);
        auto Text = CWorkspaceButton::tr("워크스페이스: %1").arg(Value.name_);
        if (Value.number_) Text += QStringLiteral(", ") + CWorkspaceButton::tr("번호 %1").arg(Value.number_);
        if (Value.otherWindow_) Text += QStringLiteral(", ") + OtherText();
        if (others_) Text += QStringLiteral(", ") + CWorkspaceButton::tr("다른 창 %1개").arg(others_);
        if (const auto Badge = BadgeText(Value); !Badge.isEmpty()) Text += QStringLiteral(", ") + Badge;
        setAccessibleName(Text);
        setToolTip(Text);
        updateGeometry();
        update();
    }
    const Entry& Value() const { return entry_; }
    void SetHovered(bool On) { if (std::exchange(hovered_, On) != On) update(); }
    // 만들기 전에 재는 너비. 첫 칸의 1 px 는 어느 칸이 될지 몰라 늘 더한다.
    static int WidthFor(const Entry& Value, const QWidget* On, int Count)
    {
        return qRound(32 + 16 + 8 + NameWidth(Value, On, Value.current_) + WindowWidth(Value.current_ ? Count : 0, On) + 1 + (!Value.current_ && Value.badge_ == Badge::Answer ? 20 : 0)) + 1;
    }
    QSize sizeHint() const override
    {
        // 앞칸과 맞닿는 테두리는 뒤 칸이 갖지 않는다: 첫 칸만 왼쪽 1 px 를 더한다.
        return {qRound(32 + 16 + 8 + nameWidth() + WindowWidth(others_, this) + 1 + (alert() ? 20 : 0)) + (first() ? 1 : 0), Height(this)};
    }

protected:
    void nextCheckState() override {}
    void paintEvent(QPaintEvent*) override
    {
        const auto& Colors = fm::style::themeColorsFor(this);
        const auto  Chrome = fm::style::paperFluentChrome(Colors);
        const auto  Whole = QRectF(parentWidget()->rect()).translated(-x(), 0);
        QPainter Painter(this);
        Painter.setRenderHint(QPainter::Antialiasing);
        const auto Shape = Whole.adjusted(.5, .5, -.5, -.5);
        QPainterPath Inner;
        Inner.addRoundedRect(Shape, 5.5, 5.5);
        Painter.save();
        Painter.setClipPath(Inner);
        QLinearGradient Wash(0, 0, 0, height());
        Wash.setColorAt(0, Chrome.buttonHi);
        Wash.setColorAt(1, Chrome.buttonLo);
        const bool On = isChecked() || hovered_;
        Painter.fillRect(rect(), On ? QBrush(Colors[Token::AccentSoft]) : isDown() ? QBrush(Chrome.buttonLo) : underMouse() ? QBrush(Colors[Token::Tint]) : QBrush(Wash));
        if (!last()) Painter.fillRect(QRect(width() - 1, 0, 1, height()), Colors[Token::BtnLine]);
        Painter.restore();
        Painter.setBrush(Qt::NoBrush);
        Painter.setPen(QPen(Colors[Token::BtnLine], 1));
        Painter.drawRoundedRect(Shape, 5.5, 5.5);

        const auto Color = InkColor(isChecked() ? Ink::Link : Ink::Muted, this);
        qreal At = first() ? 17 : 16;
        PaintMark(&Painter, MarkOf(entry_.icon_), QRectF(At, height() / 2.0 - 8, 16, 16), Color, this);
        At += 24;
        const auto Font = NameFont(this, isChecked());
        Painter.setFont(Font);
        Painter.setPen(Color);
        Painter.drawText(QRectF(At, 0, nameWidth() + 1, height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine,
            QFontMetricsF(Font).elidedText(entry_.name_, Qt::ElideRight, nameWidth() + .5));
        DrawWindows(&Painter, this, At + nameWidth() + 8, others_);
        if (alert()) PaintMark(&Painter, Mark::Warn, QRectF(At + nameWidth() + 8, height() / 2.0 - 6, 12, 12), InkColor(Ink::Warn, this), this);
        if (hasFocus() && window()->testAttribute(Qt::WA_KeyboardFocusChange)) {
            Painter.setPen(QPen(Colors[Token::Focus], 2));
            Painter.drawRoundedRect(QRectF(rect()).adjusted(2, 2, -3, -2), 4, 4);
        }
    }
    void keyPressEvent(QKeyEvent* Event) override
    {
        if (Event->key() == Qt::Key_Left || Event->key() == Qt::Key_Right) {
            auto* Row = parentWidget()->layout();
            const int At = Row->indexOf(this) + (Event->key() == Qt::Key_Left ? -1 : 1);
            if (auto* Next = Row->itemAt(At)) Next->widget()->setFocus(Qt::TabFocusReason);
            return;
        }
        if (Event->key() == Qt::Key_Return || Event->key() == Qt::Key_Enter) { click(); return; }
        QPushButton::keyPressEvent(Event);
    }

private:
    bool  first() const { return x() == 0; }
    bool  last() const { return geometry().right() == parentWidget()->rect().right(); }
    bool  alert() const { return !entry_.current_ && entry_.badge_ == Badge::Answer; }
    static qreal NameWidth(const Entry& Value, const QWidget* On, bool Heavy) { return qMin<qreal>(NameRoom, QFontMetricsF(NameFont(On, Heavy)).horizontalAdvance(Value.name_)); }
    qreal nameWidth() const { return NameWidth(entry_, this, isChecked()); }

    Entry entry_;
    int   others_ = 0;
    bool  hovered_ = false;
};

// ---------------------------------------------------------------- 끌어온 탭의 목록

// 끄는 동안에만 뜨는 목록. 활성도 포커스도 받지 않는다.
class DropList final : public QWidget {
public:
    explicit DropList(CWorkspaceButton* Owner)
        : QWidget(Owner, Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowDoesNotAcceptFocus), owner_(Owner)
    {
        setObjectName("hc.workspace.dropList");
        setAccessibleName(CWorkspaceButton::tr("탭을 놓을 워크스페이스"));
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_DeleteOnClose);
        setAcceptDrops(true);
    }
    void OpenUnder(const QWidget* Button)
    {
        const int Line = qMax(RowTall, QFontMetrics(NameFont(this, false)).height() + 12);
        line_ = Line;
        const QSize Panel(ListWidth, int(owner_->entries_.size()) * Line + 10);
        const auto Screen = Button->screen()->availableGeometry();
        QPoint At = Button->mapToGlobal(QPoint(0, Button->height() + ListGap));
        At.setX(qBound(Screen.left(), At.x(), qMax(Screen.left(), Screen.right() + 1 - Panel.width())));
        setGeometry(QRect(At, Panel).marginsAdded(ShadowMargins));
        show();
    }
    QString RowAt(const QPoint& At) const
    {
        const auto Inside = rect().marginsRemoved(ShadowMargins).adjusted(1, 5, -1, -5);
        if (!Inside.contains(At)) return {};
        return owner_->entries_.value((At.y() - Inside.top()) / line_).id_;
    }

protected:
    void dragEnterEvent(QDragEnterEvent* Event) override
    {
        if (!Event->mimeData()->hasFormat(owner_->tabMime_)) return;
        owner_->hideTimer_.stop();
        Event->accept();
    }
    void dragMoveEvent(QDragMoveEvent* Event) override
    {
        const auto Id = RowAt(Event->position().toPoint());
        const bool Copy = Event->modifiers().testFlag(Qt::ControlModifier);
        allowed_ = owner_->accepts(Id, Event);
        owner_->hover(allowed_ ? Id : QString());
        update();
        if (!allowed_) { Event->ignore(); return; }
        Event->setDropAction(Copy ? Qt::CopyAction : Qt::MoveAction);
        Event->accept();
    }
    void dragLeaveEvent(QDragLeaveEvent*) override
    {
        owner_->hover({});
        owner_->hideTimer_.start();
        update();
    }
    void dropEvent(QDropEvent* Event) override
    {
        const auto Id = RowAt(Event->position().toPoint());
        const bool Copy = Event->modifiers().testFlag(Qt::ControlModifier);
        const QPointer Owner(owner_);
        if (!Owner->accepts(Id, Event)) { Event->ignore(); Owner->closeList(); return; }
        Event->setDropAction(Copy ? Qt::CopyAction : Qt::MoveAction);
        Event->accept();
        Owner->closeList();
        emit Owner->tabDropped(Id, Event->source(), Copy);
    }
    void paintEvent(QPaintEvent* Event) override
    {
        PaintPopupPanel(this, Event);
        const auto& Colors = fm::style::themeColorsFor(this);
        QPainter Painter(this);
        auto Row = rect().marginsRemoved(ShadowMargins).adjusted(1, 5, -1, 0);
        Row.setHeight(line_);
        for (const auto& Value : owner_->entries_) {
            const bool On = Value.id_ == owner_->hovered_;
            if (On) Painter.fillRect(Row, Colors[Token::Tint]);
            const bool Blocked = On && !allowed_;
            PaintMark(&Painter, MarkOf(Value.icon_), QRectF(Row.x() + 16, Row.y() + (line_ - 16) / 2.0, 16, 16), InkColor(Blocked ? Ink::Faint : Ink::Text, this), this);
            const auto Font = NameFont(this, false), Small = fm::style::pixelFont(font(), 12);
            Painter.setFont(Font);
            Painter.setPen(InkColor(Blocked ? Ink::Faint : Ink::Text, this));
            Painter.drawText(Row.adjusted(40, 0, -48, 0), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, QFontMetrics(Font).elidedText(Value.name_, Qt::ElideRight, Row.width() - 88));
            if (Value.number_) {
                Painter.setFont(Small);
                Painter.setPen(InkColor(Ink::Faint, this));
                Painter.drawText(Row.adjusted(0, 0, -16, 0), Qt::AlignVCenter | Qt::AlignRight | Qt::TextSingleLine, QString::number(Value.number_));
            }
            Row.translate(0, line_);
        }
    }

private:
    CWorkspaceButton* owner_;
    int               line_ = RowTall;
    bool              allowed_ = true;
};

// ---------------------------------------------------------------- 메뉴 줄 단추

CWorkspaceButton::CWorkspaceButton(const QString& TabMime, QWidget* Parent) : QWidget(Parent), tabMime_(TabMime), overview_(QKeySequence("Ctrl+Shift+`"))
{
    setObjectName("hc.workspace.button");
    setAcceptDrops(true);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto* Line = new QHBoxLayout(this);
    Line->setContentsMargins(0, 0, 0, 0);
    Line->setSpacing(0);
    single_ = new SingleButton(this);
    watchDrag(single_);
    row_ = new QWidget(this);
    auto* Row = new QHBoxLayout(row_);
    Row->setContentsMargins(0, 0, 0, 0);
    Row->setSpacing(0);
    Line->addWidget(single_);
    Line->addWidget(row_);
    // 끌기와 구분하려고 뗄 때 연다. 메뉴를 닫으려고 누른 것이면 다시 열지 않는다.
    connect(single_, &QPushButton::clicked, this, [this] {
        if (!closed_.isValid() || closed_.elapsed() > 100) OpenMenu();
    });
    for (auto* Timer : {&openTimer_, &switchTimer_, &hideTimer_}) Timer->setSingleShot(true);
    openTimer_.setInterval(DragDelay);
    switchTimer_.setInterval(DragDelay);
    hideTimer_.setInterval(400);           // 단추와 목록 사이의 틈을 지나는 동안
    connect(&openTimer_, &QTimer::timeout, this, &CWorkspaceButton::openList);
    connect(&hideTimer_, &QTimer::timeout, this, &CWorkspaceButton::closeList);
    connect(&switchTimer_, &QTimer::timeout, this, [this] {
        const auto Id = hovered_;
        if (!mayDrop(Id)) { hover({}); return; }
        closeList();
        for (auto* Item : segments_) Item->SetHovered(false);
        if (const auto* Now = current(); !Now || Now->id_ != Id) emit hoverRequested(Id);
    });
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] { single_->update(); row_->update(); });
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, &CWorkspaceButton::refresh);
    hide();
}

CWorkspaceButton::~CWorkspaceButton() = default;

const Entry* CWorkspaceButton::current() const
{
    for (const auto& Value : entries_)
        if (Value.current_) return &Value;
    return nullptr;
}

const Entry* CWorkspaceButton::waiting() const
{
    for (const auto& Value : entries_)
        if (!Value.current_ && Value.badge_ == Badge::Answer) return &Value;
    return nullptr;
}

void CWorkspaceButton::SetEntries(const QList<Entry>& Entries)
{
    entries_ = Entries;
    // 단추를 끌 때 쓸 지금 창의 그림만 남긴다.
    for (auto& Value : entries_) if (!Value.current_) Value.picture_ = {};
    refresh();
}

void CWorkspaceButton::SetPrevious(const QString& Id) { previous_ = Id; }
void CWorkspaceButton::SetOverviewKey(const QKeySequence& Key) { overview_ = Key; }

void CWorkspaceButton::SetExpanded(bool On)
{
    expanded_ = On;
    refresh();
}

void CWorkspaceButton::ShowAs(Form Value)
{
    if (std::exchange(form_, Value) != Value) refresh();
}

bool CWorkspaceButton::spreads() const { return entries_.size() > 1 && expanded_ && window()->width() >= WideWindow; }

int CWorkspaceButton::WidthOf(Form Value) const
{
    if (Value != Form::Whole || !spreads()) return single_->WidthOf(Value == Form::Compact);
    int Width = 0;
    const int Count = Others(entries_);
    for (const auto& Item : entries_) Width += SegmentButton::WidthFor(Item, row_, Count);
    return Width;
}

void CWorkspaceButton::refresh()
{
    const bool Many = entries_.size() > 1 || (!entries_.isEmpty() && !recent_.isEmpty());
    wide_ = spreads() && form_ == Form::Whole;
    const int Count = Others(entries_);
    if (Many) {
        const auto* Now = current();
        const auto* Alert = waiting();
        single_->Show(Now ? *Now : entries_.first(), Alert ? tr("%1에서 응답 필요").arg(Alert->name_) : QString(), int(entries_.size()), form_ == Form::Compact, Count);
    }
    const int Wanted = wide_ ? int(entries_.size()) : 0;
    while (segments_.size() > Wanted) delete segments_.takeLast();
    while (segments_.size() < Wanted) {
        auto* Item = new SegmentButton(row_);
        watchDrag(Item);
        connect(Item, &QPushButton::clicked, this, [this, Item] { if (!Item->Value().current_) emit switchRequested(Item->Value().id_); });
        Item->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(Item, &QWidget::customContextMenuRequested, this, &CWorkspaceButton::OpenMenu);
        row_->layout()->addWidget(Item);
        segments_.append(Item);
    }
    for (int At = 0; At < Wanted; ++At) segments_[At]->Show(entries_[At], Count);
    row_->setVisible(wide_);
    single_->setVisible(!wide_);
    if (!Many) hide();
    else if (parentWidget()) show();
    if (Many) { row_->layout()->activate(); layout()->activate(); }
    updateGeometry();
}

void CWorkspaceButton::setDropActive(bool On)
{
    single_->SetOpen(On || (menu_ && menu_->isVisible()));
}

void CWorkspaceButton::watchDrag(QPushButton* Source)
{
    auto* Drag = new WorkspaceDrag(Source, this, [this, Source] {
        const auto* Value = current();
        if (Source != single_) return static_cast<SegmentButton*>(Source)->Value();
        return Value ? *Value : Entry{};
    });
    connect(Drag, &WorkspaceDrag::pictureRequested, this, &CWorkspaceButton::pictureRequested);
    connect(Drag, &WorkspaceDrag::inside, this, [this](const QString& Id, const QPoint& At) {
        if (!wide_) return;
        const auto To = segmentAt(mapFromGlobal(At));
        if (To.isEmpty() || To == Id) return;
        for (int Index = 0; Index < entries_.size(); ++Index)
            if (entries_[Index].id_ == To) { emit reorderRequested(Id, Index); break; }
    });
    connect(Drag, &WorkspaceDrag::detach, this, &CWorkspaceButton::detachAtRequested);
    connect(Drag, &WorkspaceDrag::merge, this, &CWorkspaceButton::mergeAtRequested);
}

void CWorkspaceButton::watchWindow()
{
    if (window_ == window()) return;
    if (window_) window_->removeEventFilter(this);
    window_ = window();
    window_->installEventFilter(this);
}

void CWorkspaceButton::showEvent(QShowEvent* Event)
{
    watchWindow();
    if (expanded_) refresh();
    QWidget::showEvent(Event);
}

bool CWorkspaceButton::eventFilter(QObject* Object, QEvent* Event)
{
    if (Object == window_ && Event->type() == QEvent::Resize && expanded_ && wide_ != (spreads() && form_ == Form::Whole)) refresh();
    return QWidget::eventFilter(Object, Event);
}

void CWorkspaceButton::OpenMenu()
{
    if (entries_.isEmpty() || menu_) return;
    auto* Menu = new fm::ui::Menu(this);
    menu_ = Menu;
    Menu->setObjectName("hc.workspace.menu");
    Menu->setItemHeight(32);
    Menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto Shadow = Menu->shadowMargins();
    Menu->setMinimumWidth(376 + Shadow.left() + Shadow.right());
    const QFontMetrics Metrics(NameFont(this, false));
    const auto* Now = current();
    for (const auto& Value : entries_) {
        auto Text = MenuText(Metrics.elidedText(Value.name_, Qt::ElideRight, 160));
        if (Value.number_) Text += QStringLiteral("\tCtrl+Shift+%1").arg(Value.number_);
        auto* Item = Menu->addAction(WorkspaceIcon(Value.icon_, Menu), Text);
        Item->setData(Value.id_);
        if (Value.current_ || Value.otherWindow_) MarkNow(Item, Menu, Value.otherWindow_);
        else if (Value.badge_ == Badge::Answer) Item->setProperty("fm.afterLabelIcon", QVariant::fromValue(MarkIcon(Mark::Warn, Menu, Ink::Warn)));
        connect(Item, &QAction::triggered, this, [this, Id = Value.id_] {
            const auto* Now = current();
            if (!Now || Now->id_ != Id) emit switchRequested(Id);
        });
    }
    Menu->addSeparator();
    const bool Detached = Now && Now->detached_;
    const bool HasOthers = Others(entries_) > 0;
    auto Toggle = Detached ? tr("다시 합치기(&D)") : tr("새 창으로 분리(&D)");
    if (!detachKey_.isEmpty()) Toggle += '\t' + detachKey_.toString(QKeySequence::NativeText);
    auto* Detach = Menu->addAction(MarkIcon(Detached ? Mark::Merge : Mark::Detach, Menu), Toggle);
    Detach->setEnabled(Detached ? HasOthers : Now && Now->canDetach_ && entries_.size() > 1);
    connect(Detach, &QAction::triggered, this, &CWorkspaceButton::detachRequested);
    auto GatherText = tr("모든 창 합치기(&M)");
    if (!gatherKey_.isEmpty()) GatherText += '\t' + gatherKey_.toString(QKeySequence::NativeText);
    auto* Gather = Menu->addAction(MarkIcon(Mark::Gather, Menu), GatherText);
    Gather->setEnabled(HasOthers && std::any_of(entries_.cbegin(), entries_.cend(), [](const Entry& Item) { return Item.detached_; }));
    connect(Gather, &QAction::triggered, this, &CWorkspaceButton::mergeAllRequested);
    auto ReopenText = tr("최근에 닫은 워크스페이스(&Z)");
    if (!reopenKey_.isEmpty()) ReopenText += '\t' + reopenKey_.toString(QKeySequence::NativeText);
    auto* Recent = Menu->addMenu(MarkIcon(Mark::Back, Menu), ReopenText);
    Recent->menuAction()->setEnabled(!recent_.isEmpty());
    fillClosed(Recent);
    Menu->addSeparator();
    auto* Back = Menu->addAction(MarkIcon(Mark::Back, Menu), tr("바로 전 워크스페이스(&B)"));
    const bool Known = std::any_of(entries_.cbegin(), entries_.cend(), [this](const Entry& Value) { return !Value.current_ && Value.id_ == previous_; });
    Back->setEnabled(Known);
    connect(Back, &QAction::triggered, this, [this] { emit switchRequested(previous_); });
    auto All = tr("모두 보기(&A)");
    if (!overview_.isEmpty()) All += '\t' + overview_.toString(QKeySequence::NativeText);
    connect(Menu->addAction(MarkIcon(Mark::Grid, Menu), All), &QAction::triggered, this, &CWorkspaceButton::overviewRequested);
    Menu->addSeparator();
    connect(Menu->addAction(MarkIcon(Mark::Plus, Menu), tr("새 워크스페이스(&N)…")), &QAction::triggered, this, &CWorkspaceButton::createRequested);
    connect(Menu->addAction(MarkIcon(Mark::Pen, Menu), tr("이름과 아이콘 바꾸기(&R)…")), &QAction::triggered, this, [this, Id = Now ? Now->id_ : QString()] { emit renameRequested(Id); });
    connect(Menu->addAction(MarkIcon(Mark::Gear, Menu), tr("워크스페이스 관리(&S)…")), &QAction::triggered, this, &CWorkspaceButton::manageRequested);
    connect(Menu, &QMenu::aboutToHide, this, [this] { single_->SetOpen(false); closed_.start(); });
    single_->SetOpen(true);
    Menu->popup(mapToGlobal(QPoint(0, height() + 4)));
}

void CWorkspaceButton::SetClosed(const QList<ClosedEntry>& Items)
{
    recent_ = Items;
    refresh();
}

void CWorkspaceButton::OpenClosedMenu()
{
    if (recent_.isEmpty() || menu_) return;
    auto* Menu = new fm::ui::Menu(this);
    menu_ = Menu;
    Menu->setAttribute(Qt::WA_DeleteOnClose);
    fillClosed(Menu);
    Menu->popup(mapToGlobal(QPoint(0, height() + 4)));
}

void CWorkspaceButton::fillClosed(fm::ui::Menu* Menu)
{
    Menu->setObjectName("hc.workspace.recent");
    Menu->setItemHeight(32);
    const auto Shadow = Menu->shadowMargins();
    Menu->setMinimumWidth(392 + Shadow.left() + Shadow.right());
    const QFontMetrics Metrics(NameFont(this, false));
    const auto Now = QDateTime::currentDateTime();
    for (const auto& Item : recent_) {
        const auto Date = Item.closed_.toLocalTime();
        const auto When = Date.secsTo(Now) < 60 ? tr("방금") : Date.date() == Now.date() ? Date.toString("HH:mm")
            : Date.date().daysTo(Now.date()) == 1 ? tr("어제") : Date.toString("MM-dd");
        const auto Text = MenuText(Metrics.elidedText(Item.name_, Qt::ElideRight, 176)) + '\t'
            + tr("%1 · 패널 %2 · 탭 %3").arg(When).arg(Item.panels_).arg(Item.tabs_);
        auto* Open = Menu->addAction(WorkspaceIcon(Item.icon_, Menu), Text);
        connect(Open, &QAction::triggered, this, [this, Id = Item.id_] { emit reopenRequested(Id); });
    }
    Menu->addSeparator();
    connect(Menu->addAction(tr("목록 지우기(&L)")), &QAction::triggered, this, &CWorkspaceButton::clearClosedRequested);
}

bool CWorkspaceButton::accepts(const QString& Id, const QDropEvent* Event)
{
    source_ = Event->source();
    tab_ = QString::fromUtf8(Event->mimeData()->data(tabMime_));
    copy_ = Event->modifiers().testFlag(Qt::ControlModifier);
    return mayDrop(Id);
}

bool CWorkspaceButton::mayDrop(const QString& Id)
{
    if (Id.isEmpty() || tab_.isEmpty()) return false;
    bool Allowed = false;
    emit dropAsked(Id, source_, tab_, copy_, &Allowed);
    return Allowed;
}

void CWorkspaceButton::hover(const QString& Id)
{
    if (Id == hovered_) return;
    hovered_ = Id;
    for (auto* Item : segments_) Item->SetHovered(Item->Value().id_ == Id);
    if (Id.isEmpty()) switchTimer_.stop();
    else switchTimer_.start();
}

QString CWorkspaceButton::segmentAt(const QPoint& At) const
{
    for (auto* Item : segments_)
        if (Item->rect().contains(Item->mapFrom(this, At))) return Item->Value().id_;
    return {};
}

void CWorkspaceButton::openList()
{
    if (wide_ || list_) return;
    if (std::none_of(entries_.cbegin(), entries_.cend(), [this](const Entry& Item) { return mayDrop(Item.id_); })) {
        single_->SetOpen(false);
        return;
    }
    list_ = new DropList(this);
    list_->OpenUnder(single_);
}

void CWorkspaceButton::closeList()
{
    hideTimer_.stop();
    openTimer_.stop();
    switchTimer_.stop();
    hovered_.clear();
    single_->SetOpen(false);
    if (list_) list_->close();
}

void CWorkspaceButton::dragEnterEvent(QDragEnterEvent* Event)
{
    if (!Event->mimeData()->hasFormat(tabMime_)) return;
    hideTimer_.stop();
    if (!wide_) {
        accepts({}, Event);
        single_->SetOpen(true);
        if (!list_) openTimer_.start();
    }
    // 받아 두어야 움직임을 계속 듣는다. 단추 자체에는 놓을 수 없다.
    Event->accept();
}

void CWorkspaceButton::dragMoveEvent(QDragMoveEvent* Event)
{
    const auto Id = wide_ ? segmentAt(Event->position().toPoint()) : QString();
    const bool Copy = Event->modifiers().testFlag(Qt::ControlModifier);
    const bool Changed = copy_ != Copy;
    const bool Allowed = accepts(Id, Event);
    if (!wide_ && !list_ && Changed) openTimer_.start();
    hover(Allowed ? Id : QString());
    if (!Allowed) { Event->ignore(); return; }
    Event->setDropAction(Copy ? Qt::CopyAction : Qt::MoveAction);
    Event->accept();
}

void CWorkspaceButton::dragLeaveEvent(QDragLeaveEvent*)
{
    openTimer_.stop();
    hover({});
    if (list_) hideTimer_.start();
    else single_->SetOpen(false);
}

void CWorkspaceButton::dropEvent(QDropEvent* Event)
{
    const auto Id = wide_ ? segmentAt(Event->position().toPoint()) : QString();
    const bool Copy = Event->modifiers().testFlag(Qt::ControlModifier);
    hover({});
    closeList();
    if (!accepts(Id, Event)) { Event->ignore(); return; }
    Event->setDropAction(Copy ? Qt::CopyAction : Qt::MoveAction);
    Event->accept();
    emit tabDropped(Id, Event->source(), Copy);
}

// ---------------------------------------------------------------- 입력 상태

CInputStateLabel::CInputStateLabel(QWidget* Parent) : QWidget(Parent), read_(&CInputStateLabel::WindowsState)
{
    setObjectName("hc.inputState");
    setFocusPolicy(Qt::NoFocus);
    setFixedSize(32, 32);
    // 캐럿 표시(InputIndicator)와 같은 간격이다.
    poll_.setInterval(150);
    connect(&poll_, &QTimer::timeout, this, &CInputStateLabel::Refresh);
    connect(qApp, &QApplication::focusChanged, this, [this] { QTimer::singleShot(0, this, &CInputStateLabel::Refresh); });
    // 뒤에 있는 동안에는 다시 읽지 않고 마지막 상태를 둔다.
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState State) {
        if (State == Qt::ApplicationActive) { poll_.start(); Refresh(); }
        else poll_.stop();
    });
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, qOverload<>(&QWidget::update));
    if (QGuiApplication::applicationState() == Qt::ApplicationActive) poll_.start();
    Refresh();
}

void CInputStateLabel::SetReader(Reader Read)
{
    read_ = Read ? std::move(Read) : Reader(&CInputStateLabel::WindowsState);
    Refresh();
}

void CInputStateLabel::Refresh()
{
    const auto Now = read_();
    if (!Now && language_ != 0) return;
    const auto Next = Now.value_or(InputLanguage::Unknown);
    if (int(Next) != language_) {
        language_ = int(Next);
        const auto Name = Next == InputLanguage::Hangul ? tr("한글") : Next == InputLanguage::Latin ? tr("영문") : QString();
        setAccessibleName(Name.isEmpty() ? QString() : tr("입력 상태: %1").arg(Name));
        setToolTip(Name.isEmpty() ? QString() : tr("입력 상태: %1\n한/영 키로 바꿉니다.").arg(Name));
        update();
        emit languageChanged();
    }
    // 부모가 생기기 전에 보이게 하면 따로 창이 된다.
    if (Next == InputLanguage::Unknown) hide();
    else if (parentWidget()) show();
}

std::optional<InputLanguage> CInputStateLabel::WindowsState()
{
    if (const auto Known = InputIndicator::windowsLanguage(QApplication::focusWidget()); Known != InputLanguage::Unknown) return Known;
    // 글자를 받지 않는 목록은 입력 문맥이 없고, 터미널은 다른 프로세스의 창일 수 있다. 그 창의 IME 창에 직접 묻는다.
    const HWND Front = GetForegroundWindow();
    DWORD Process = 0;
    if (!Front || !GetWindowThreadProcessId(Front, &Process) || Process != GetCurrentProcessId()) return std::nullopt;
    GUITHREADINFO Info{sizeof(GUITHREADINFO)};
    const HWND Focus = GetGUIThreadInfo(GetWindowThreadProcessId(Front, nullptr), &Info) && Info.hwndFocus ? Info.hwndFocus : Front;
    if (PRIMARYLANGID(LOWORD(reinterpret_cast<quintptr>(GetKeyboardLayout(GetWindowThreadProcessId(Focus, nullptr))))) != LANG_KOREAN) return InputLanguage::Unknown;
    constexpr WPARAM OpenStatus = 0x0005, ConversionMode = 0x0001;     // IMC_GETOPENSTATUS, IMC_GETCONVERSIONMODE
    const HWND Ime = ImmGetDefaultIMEWnd(Focus);
    DWORD_PTR Open = 0, Mode = 0;
    const auto Ask = [Ime](WPARAM What, DWORD_PTR* Answer) { return SendMessageTimeoutW(Ime, WM_IME_CONTROL, What, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 30, Answer) != 0; };
    if (!Ime || !Ask(OpenStatus, &Open) || (Open && !Ask(ConversionMode, &Mode))) return std::nullopt;
    return Open && (Mode & IME_CMODE_NATIVE) ? InputLanguage::Hangul : InputLanguage::Latin;
}

void CInputStateLabel::paintEvent(QPaintEvent*)
{
    const auto  Language = InputLanguage(language_);
    if (Language == InputLanguage::Unknown) return;
    const auto& Colors = fm::style::themeColorsFor(this);
    QPainter Painter(this);
    Painter.setRenderHint(QPainter::Antialiasing);
    Painter.setPen(QPen(Colors[Token::Line], 1));
    Painter.setBrush(Colors[Token::Surface]);
    Painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 5.5, 5.5);
    Painter.setFont(fm::style::pixelFont(font(), 15, QFont::DemiBold));
    Painter.setPen(InputIndicator::languageColor(Language, Colors.isDark()));
    Painter.drawText(rect(), Qt::AlignCenter, Language == InputLanguage::Hangul ? QStringLiteral("가") : QStringLiteral("A"));
}
}
