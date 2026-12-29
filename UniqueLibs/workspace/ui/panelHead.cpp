#include "stdafx.h"
#include "panelHead.hpp"

/// 모듈

/// UIs
#include "workspaceWidgets.hpp"
#include "workspacePicture.hpp"
#include "panelIcons.hpp"
#include <fmstyle/MenuIcons.h>

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmstyle/StyleProps.h>
#include <fmwidgets/PanelTabStrip.h>
#include <fmwidgets/ValueInputs.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPainter>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui::workspace {
using fm::style::Token;
using hc::workspace::Edge;
using hc::workspace::PanelLayout;
using Preset = PanelLayout::Preset;
namespace {
class LayoutChoice final : public QAbstractButton {
public:
    LayoutChoice(Preset Kind, const QString& Detail, bool On, QWidget* Parent) : QAbstractButton(Parent), detail_(Detail)
    {
        setText(PresetTitle(Kind));
        setAccessibleName(text());
        setAccessibleDescription(Detail);
        setCheckable(true);
        setChecked(On);
        setFocusPolicy(Qt::StrongFocus);
        QStringList Ids;
        for (int Index = 0; Index < PanelLayout::PresetCount(Kind); ++Index) Ids << QString::number(Index);
        const auto Areas = PanelAreas(PanelLayout::Make(Kind, Ids));
        for (const auto& Id : Ids) boxes_.append({Id, Areas.value(Id), {}});
    }
    QSize sizeHint() const override { return {204, 176}; }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter Painter(this);
        if (!isEnabled()) Painter.setOpacity(.5);
        const auto& Colors = fm::style::themeColorsFor(this);
        const auto Area = QRect(0, 0, width(), height() - 52);
        PaintBoxes(&Painter, Area, boxes_, this);
        if (hasFocus() || isChecked() || underMouse()) {
            Painter.setPen(QPen(Colors[Token::Accent], hasFocus() ? 3 : 2));
            Painter.drawRoundedRect(Area.adjusted(1, 1, -1, -1), 4, 4);
        }
        Painter.setFont(fm::style::pixelFont(font(), 15, QFont::DemiBold));
        Painter.setPen(Colors[Token::Fg]);
        Painter.drawText(QRect(0, height() - 44, width(), 20), Qt::AlignVCenter, text());
        Painter.setFont(fm::style::pixelFont(font(), 12));
        Painter.setPen(Colors[Token::Fg2]);
        Painter.drawText(QRect(0, height() - 16, width(), 16), Qt::AlignVCenter, detail_);
    }
    void keyPressEvent(QKeyEvent* Event) override
    {
        const auto Key = Event->key();
        if (Key == Qt::Key_Return || Key == Qt::Key_Enter) click();
        else if (Key >= Qt::Key_Left && Key <= Qt::Key_Down) {
            // QAbstractButton의 기본 화살표 동작은 묶음의 선택까지 바꾸므로, Enter 전에는 포커스만 옮긴다.
            const int Step = Key == Qt::Key_Left ? -1 : Key == Qt::Key_Right ? 1 : Key == Qt::Key_Up ? -3 : 3;
            const auto Buttons = group()->buttons();
            for (int I = int(Buttons.indexOf(this)) + Step; I >= 0 && I < Buttons.size(); I += Step)
                if (Buttons[I]->isEnabled()) { Buttons[I]->setFocus(); break; }
        } else QAbstractButton::keyPressEvent(Event);
    }
private:
    QList<PictureBox> boxes_;
    QString detail_;
};

QString MenuText(const QString& Label, const QString& Detail)
{
    return Detail.isEmpty() ? Label : Label + QChar('\t') + Detail;
}
}

CPanelHead* CPanelHead::Attach(fm::ui::PanelTabStrip* Strip, QWidget* Bar)
{
    // 이미 붙은 단독 모드 줄을 바꾸면 기존 단추들이 deleteLater된다. 이 경우에는 같은 줄 끝을 쓴다.
    if (auto* Existing = Strip->trailingWidget()) {
        if (auto* Head = qobject_cast<CPanelHead*>(Existing)) return Head;
        if (auto* Head = Existing->findChild<CPanelHead*>(QString(), Qt::FindDirectChildrenOnly)) return Head;
        if (!Existing->layout() || Bar) return nullptr;
        auto* Head = new CPanelHead(Strip, nullptr);
        Existing->layout()->addWidget(Head);
        Head->refresh();
        return Head;
    }
    auto* Head = new CPanelHead(Strip, Bar);
    Strip->setTrailingWidget(Head);
    Head->refresh();
    return Head;
}

CPanelHead::CPanelHead(fm::ui::PanelTabStrip* Strip, QWidget* Bar) : QWidget(Strip), strip_(Strip), bar_(Bar)
{
    setObjectName("hc.panel.head");
    if (bar_) {
        bar_->setParent(this);
        bar_->installEventFilter(this);
    }
    edit_ = new fm::ui::TextField(this);
    edit_->setAccessibleName(tr("패널 이름"));
    edit_->setFont(fm::style::pixelFont(font(), 12));
    edit_->setFixedSize(160, 24);
    edit_->hide();
    edit_->installEventFilter(this);
    auto* Menu = new QToolButton(this);
    menu_ = Menu;
    Menu->setAutoRaise(true);
    Menu->setText(QStringLiteral("⋯"));
    Menu->setFixedSize(24, 24);
    Menu->setAccessibleName(tr("패널 메뉴"));
    Menu->setToolTip(Menu->accessibleName());
    connect(Menu, &QToolButton::clicked, this, [this] { emit menuRequested(menu_->mapToGlobal(QPoint(0, menu_->height()))); });
    connect(edit_, &QLineEdit::editingFinished, this, [this] { finish(true); });
    strip_->installEventFilter(this);
}

void CPanelHead::SetPanel(const QString& GivenName, int Count, bool Target, bool Pinned)
{
    name_ = GivenName;
    pinned_ = Pinned;
    badge_ = Count >= 3 && Target ? (Pinned ? tr("대상 고정") : tr("대상")) : QString();
    refresh();
}

QSize CPanelHead::sizeHint() const
{
    const auto Small = QFontMetrics(fm::style::pixelFont(font(), 12));
    const bool Narrow = strip_->width() < 480;
    int Width = editing_ ? 160 : menu_->isHidden() ? 0 : 24;
    if (!editing_ && !badge_.isEmpty()) Width += 36 + (Narrow ? 0 : Small.horizontalAdvance(badge_) + 4);
    if (!editing_ && !Narrow && !name_.isEmpty()) Width += 8 + qMin(160, Small.horizontalAdvance(name_));
    QSize Size(Width, 24);
    if (bar_ && !bar_->isHidden()) Size = QSize(Width + (Width ? 8 : 0) + bar_->sizeHint().width(), qMax(24, bar_->sizeHint().height()));
    return Size;
}

void CPanelHead::refresh()
{
    const auto Label = QStringList{name_, badge_}.join(' ').trimmed();
    setAccessibleName(Label.isEmpty() ? tr("패널") : Label);
    setToolTip(Label);
    menu_->setVisible(!editing_ && !Label.isEmpty());
    setVisible(editing_ || !Label.isEmpty() || (bar_ && !bar_->isHidden()));
    updateGeometry();
    // 줄은 LayoutRequest에서 오른쪽 여백과 자리를 함께 다시 계산한다.
    QEvent Request(QEvent::LayoutRequest);
    QCoreApplication::sendEvent(this, &Request);
    placeWidgets();
    update();
}

void CPanelHead::resizeEvent(QResizeEvent* Event)
{
    QWidget::resizeEvent(Event);
    placeWidgets();
}

void CPanelHead::placeWidgets()
{
    menu_->move(width() - 24, (height() - 24) / 2);
    edit_->move(width() - 160, (height() - 24) / 2);
    if (bar_) bar_->setGeometry(0, 0, bar_->sizeHint().width(), height());
}

void CPanelHead::BeginRename()
{
    editing_ = true;
    edit_->setText(name_);
    edit_->show();
    refresh();
    edit_->setFocus();
    edit_->selectAll();
}

void CPanelHead::finish(bool Save)
{
    if (!editing_) return;
    editing_ = false;
    const auto Name = edit_->text().trimmed();
    edit_->hide();
    refresh();
    if (Save && Name != name_) emit renameRequested(Name);
}

bool CPanelHead::eventFilter(QObject* Watched, QEvent* Event)
{
    if (Watched == edit_ && Event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(Event)->key() == Qt::Key_Escape) {
        finish(false);
        return true;
    }
    if ((Watched == strip_ && Event->type() == QEvent::Resize) ||
        (Watched == bar_ && (Event->type() == QEvent::ShowToParent || Event->type() == QEvent::HideToParent || Event->type() == QEvent::LayoutRequest)))
        refresh();
    return QWidget::eventFilter(Watched, Event);
}

void CPanelHead::mouseDoubleClickEvent(QMouseEvent* Event)
{
    if (Event->button() == Qt::LeftButton) BeginRename();
}

void CPanelHead::contextMenuEvent(QContextMenuEvent* Event) { emit menuRequested(Event->globalPos()); }

void CPanelHead::paintEvent(QPaintEvent*)
{
    if (editing_ || menu_->isHidden()) return;
    const auto& Colors = fm::style::themeColorsFor(this);
    QPainter Painter(this);
    Painter.setRenderHint(QPainter::Antialiasing);
    Painter.setFont(fm::style::pixelFont(font(), 12));
    const bool Narrow = strip_->width() < 480;
    int Left = bar_ && !bar_->isHidden() ? bar_->sizeHint().width() + 8 : 0;
    if (!badge_.isEmpty()) {
        const int Width = 28 + (Narrow ? 0 : Painter.fontMetrics().horizontalAdvance(badge_) + 4);
        Painter.setBrush(Colors[Token::AccentSoft]);
        Painter.setPen(Qt::NoPen);
        Painter.drawRoundedRect(QRect(Left, (height() - 20) / 2, Width, 20), 8, 8);
        const QRectF Icon(Left + 8, (height() - 12) / 2, 12, 12);
        if (pinned_) detail::PaintPanelGlyph(&Painter, detail::PanelGlyph::Pin, Icon, Colors[Token::AccentFg]);
        else PaintMark(&Painter, Mark::Target, Icon, Colors[Token::AccentFg], this);
        Painter.setPen(Colors[Token::AccentFg]);
        if (!Narrow) Painter.drawText(QRect(Left + 24, 0, Width - 24, height()), Qt::AlignVCenter, badge_);
        Left += Width + 8;
    }
    if (!Narrow && !name_.isEmpty()) {
        Painter.setPen(Colors[Token::Fg2]);
        Painter.drawText(QRect(Left, 0, width() - Left - 24, height()), Qt::AlignVCenter, Painter.fontMetrics().elidedText(name_, Qt::ElideRight, 160));
    }
}

CPanelMenu::CPanelMenu(const PanelMenuState& State, QWidget* Parent) : fm::ui::Menu(Parent)
{
    setAccessibleName(tr("패널 메뉴"));
    setItemHeight(32);
    setMinimumWidth(320 + shadowMargins().left() + shadowMargins().right());
    setToolTipsVisible(true);
    const auto Add = [&](Command Which, const QIcon& Icon, const QString& Name, const QString& Problem = {}, const QString& Key = {}) {
        auto* Action = addAction(Icon, MenuText(Name, Problem.isEmpty() ? Key : Problem));
        Action->setEnabled(Problem.isEmpty());
        if (!Problem.isEmpty()) Action->setToolTip(Problem);
        connect(Action, &QAction::triggered, this, [this, Which] { emit requested(Which); });
    };
    const auto Alone = State.count_ == 1 ? tr("패널이 하나뿐입니다.") : QString();
    const auto Max = State.count_ >= PanelLayout::MaxPanels ? tr("패널은 여섯 개까지 둘 수 있습니다.") : QString();
    Add(Command::Rename, MarkIcon(Mark::Pen, this), tr("패널 이름 바꾸기(&N)"));
    Add(Command::Pin, detail::PanelIcon(detail::PanelGlyph::Pin, this), State.pinned_ ? tr("대상 고정 해제(&T)") : tr("대상으로 고정(&T)"), Alone);
    addSeparator();
    Add(Command::SplitRight, MarkIcon(Mark::SplitRight, this), tr("오른쪽에 패널 추가(&R)"), Max.isEmpty() ? State.rightProblem_ : Max);
    Add(Command::SplitDown, MarkIcon(Mark::SplitDown, this), tr("아래에 패널 추가(&D)"), Max.isEmpty() ? State.downProblem_ : Max);
    auto* Layouts = addMenu(MarkIcon(Mark::Workspace, this), tr("배치 바꾸기(&L)"));
    layouts_ = Layouts;
    auto* Item = new QWidgetAction(Layouts);
    auto* Grid = new QWidget;
    Grid->setAccessibleName(tr("미리 만든 배치"));
    auto* Tiles = new QGridLayout(Grid);
    Tiles->setContentsMargins(12, 12, 12, 12);
    Tiles->setSpacing(16);
    const QStringList Details{tr("Git · 문서"), tr("파일 관리 · 처음 배치"), tr("폴더와 편집기"), tr("목록과 터미널"), tr("원본과 대상 둘"), tr("폴더 네 곳")};
    auto* Group = new QButtonGroup(Grid);
    for (int Index = 0; Index < Details.size(); ++Index) {
        const auto Kind = Preset(Index);
        const auto Reason = State.disabled_.value(Kind);
        auto* Tile = new LayoutChoice(Kind, Details[Index], State.preset_ == Kind, Grid);
        Tile->setEnabled(Reason.isEmpty());
        if (!Reason.isEmpty()) Tile->setToolTip(Reason);
        Tiles->addWidget(Tile, Index / 3, Index % 3);
        Group->addButton(Tile);
        connect(Tile, &QAbstractButton::clicked, this, [this, Layouts, Kind] {
            Layouts->close();
            close();
            emit layoutRequested(Kind);
        });
    }
    for (auto* Button : Group->buttons()) {
        if (!Button->isEnabled()) continue;
        if (!Grid->focusProxy() || Button->isChecked()) Grid->setFocusProxy(Button);
    }
    connect(Layouts, &QMenu::aboutToShow, Grid, [Grid] {
        QTimer::singleShot(0, Grid, [Grid] { if (Grid->isVisible()) Grid->setFocus(); });
    });
    Item->setDefaultWidget(Grid);
    Layouts->addAction(Item);
    addSeparator();
    Add(Command::Solo, State.solo_ ? fm::style::menuIcon(u"twopanel", this) : detail::PanelIcon(detail::PanelGlyph::Solo, this), State.solo_ ? tr("모든 패널 보기(&S)") : tr("이 패널만 보기(&S)"), Alone, State.soloKey_);
    Add(Command::Exchange, fm::style::menuIcon(u"swap", this), tr("대상과 자리 바꾸기(&W)"), Alone.isEmpty() ? State.exchangeProblem_ : Alone, State.swapKey_);
    Add(Command::Equalize, MarkIcon(Mark::Grid, this), tr("크기 같게 맞추기(&E)"), Alone);
    addSeparator();
    Add(Command::Detach, detail::PanelIcon(detail::PanelGlyph::Send, this), tr("이 패널을 새 워크스페이스로(&O)"), Alone.isEmpty() ? State.newProblem_ : Alone);
    Add(Command::Close, MarkIcon(Mark::Close, this), tr("패널 닫기(&C)…"), Alone);
}

CPanelCloseDialog::CPanelCloseDialog(const QString& Workspace, const QString& Panel, int Tabs, const QString& To,
                                     QWidget* Parent, const QString& MoveProblem, int Shells) : QDialog(Parent)
{
    auto* Body = new QVBoxLayout(this);
    Body->setSpacing(12);
    move_ = new QRadioButton(tr("탭을 ‘%1’ 패널로 옮기기(&M)").arg(QString(To).replace("&", "&&")));
    move_->setEnabled(MoveProblem.isEmpty() && !To.isEmpty());
    move_->setToolTip(MoveProblem);
    auto* All = new QRadioButton(tr("탭도 모두 닫기(&A)"));
    move_->setChecked(move_->isEnabled());
    if (Shells > 0) Body->addWidget(new TextLabel(tr("탭도 모두 닫으면 실행 중인 셸 %1개가 끝납니다.").arg(Shells), 12, Ink::Warn));
    Body->addWidget(move_);
    Body->addWidget(All);
    if (!MoveProblem.isEmpty()) Body->addWidget(new TextLabel(MoveProblem, 12, Ink::Warn));
    auto* Footer = FrameDialog(this, Mark::Info, tr("‘%1’ 패널을 닫을까요?").arg(Panel), tr("%1 · 탭 %2개").arg(Workspace).arg(Tabs));
    // 두 줄짜리 머리가 본문 라디오 단추의 최소 높이 때문에 줄어들지 않게 한다.
    if (auto* Band = findChild<QWidget*>("hc.dialog.headerBand")) Band->setMinimumHeight(Band->sizeHint().height());
    auto* Cancel = new QPushButton(tr("취소(&C)"));
    auto* Close = new QPushButton(tr("패널 닫기(&O)"));
    Close->setEnabled(move_->isChecked());
    connect(All, &QRadioButton::toggled, Close, [this, Close](bool On) { Close->setEnabled(On || move_->isEnabled()); });
    fm::style::setButtonRole(Close, fm::style::ButtonRole::Primary);
    Footer->addWidget(Cancel);
    Footer->addWidget(Close);
    connect(Cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(Close, &QPushButton::clicked, this, &QDialog::accept);
    Cancel->setDefault(true);
    setMinimumSize(658, 228);
    resize(Shells || !MoveProblem.isEmpty() ? minimumSize().expandedTo(minimumSizeHint()) : minimumSize());
}

bool CPanelCloseDialog::MoveTabs() const { return move_->isChecked(); }

CSplitNotice::CSplitNotice(Edge Where, const QString& Reason, bool CanTryOther, QWidget* Parent) : QWidget(Parent)
{
    const bool Beside = Where == Edge::Right || Where == Edge::Left;
    const auto Title = Beside ? tr("이 패널은 좌우로 나눌 수 없습니다") : tr("이 패널은 위아래로 나눌 수 없습니다");
    const auto Heading = Where == Edge::Right ? tr("이 패널은 오른쪽으로 나눌 수 없습니다") :
                         Where == Edge::Bottom ? tr("이 패널은 아래로 나눌 수 없습니다") : Title;
    auto Detail = Reason;
    if (CanTryOther) Detail += Beside ? tr(" 아래로 나누거나 창을 넓히세요.") : tr(" 오른쪽으로 나누거나 창을 키우세요.");
    setAccessibleName(Heading);
    setAccessibleDescription(Detail);
    auto* Row = new QHBoxLayout(this);
    Row->setContentsMargins(16, 9, 16, 9);
    Row->setSpacing(16);
    Row->addWidget(new MarkLabel(Mark::Info, Ink::Accent), 0, Qt::AlignTop);
    auto* Text = new QVBoxLayout;
    Text->setSpacing(0);
    Text->addWidget(new TextLabel(Heading, 15, Ink::Text, this, QFont::DemiBold));
    auto* Note = new TextLabel(Detail, 15, Ink::Muted);
    Note->setWordWrap(true);
    Text->addWidget(Note);
    Row->addLayout(Text, 1);
    if (CanTryOther) {
        auto* Try = new SmallButton(Beside ? tr("아래로 나누기(&D)") : tr("오른쪽에 나누기(&R)"));
        Row->addWidget(Try, 0, Qt::AlignTop);
        connect(Try, &QPushButton::clicked, this, [this, Beside] { emit splitRequested(Beside ? Edge::Bottom : Edge::Right); });
    }
}

void CSplitNotice::paintEvent(QPaintEvent*)
{
    const auto& Colors = fm::style::themeColorsFor(this);
    QPainter Painter(this);
    Painter.setRenderHint(QPainter::Antialiasing);
    Painter.setBrush(Colors[Token::Surface]);
    Painter.setPen(Colors[Token::Line]);
    Painter.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 8, 8);
}
}
