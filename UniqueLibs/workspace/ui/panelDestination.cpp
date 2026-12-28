#include "stdafx.h"
#include "panelDestination.hpp"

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

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPainter>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui::workspace {
using fm::style::Token;
namespace {
DestinationOptions Resolve(const QList<Entry>& Entries, DestinationOptions Options)
{
    for (const auto& Value : Entries) {
        if (Options.workspace_.isEmpty() ? !Value.current_ : Value.id_ != Options.workspace_) continue;
        Options.workspace_ = Value.id_;
        if (Options.panel_.isEmpty())
            for (const auto& Panel : Value.panels_) if (Panel.current_) Options.panel_ = Panel.id_;
        break;
    }
    return Options;
}

QString Folder(const DestinationOptions& Options, const Entry& Value, const PanelEntry& Panel)
{
    const auto Paths = Options.folders_.value(Value.id_);
    if (Paths.contains(Panel.id_)) return Paths.value(Panel.id_);
    const auto Tab = Panel.tabs_.value(Panel.active_);
    return Tab.tool_ ? QString() : Tab.place_;
}

bool Full(const PanelEntry& Panel) { return Panel.full_ || Panel.tabs_.size() >= 64; }
QString Escaped(QString Text) { return Text.replace('&', "&&"); }
QString Name(const PanelEntry& Panel)
{
    if (!Panel.name_.isEmpty()) return Panel.name_;
    const auto Title = Panel.tabs_.value(Panel.active_).title_;
    return Title.isEmpty() ? CTabSendDialog::tr("패널") : Title;
}

// 그림은 배치 자료로 그리지만 각 자리는 따로 포커스를 받고 화면 읽기 프로그램에도 단추로 보인다.
class PlaceButton final : public QAbstractButton {
public:
    PlaceButton(const QStringList& Lines, const QString& Workspace, QWidget* Parent) : QAbstractButton(Parent), lines_(Lines)
    {
        setFocusPolicy(Qt::StrongFocus);
        setAccessibleName((Workspace + ' ' + Lines.join(' ')).trimmed());
        setToolTip(accessibleName());
    }
    void Pick(bool On) { pick_ = On; update(); parentWidget()->update(); }
protected:
    void paintEvent(QPaintEvent*) override
    {
        const auto& Colors = fm::style::themeColorsFor(this);
        QPainter Painter(this);
        Painter.setRenderHint(QPainter::Antialiasing);
        const auto Border = pick_ ? Token::Accent : Token::BtnLine;
        QPen Pen(Colors[Border]);
        if (lines_.isEmpty() || !isEnabled()) Pen.setDashPattern({3, 3});
        Painter.setPen(Pen);
        if (pick_) Painter.setBrush(Colors[Token::Accent]);
        else if (underMouse() && isEnabled()) Painter.setBrush(Colors[Token::Tint]);
        else if (isEnabled() && !lines_.isEmpty()) Painter.setBrush(Colors[Token::Surface]);
        Painter.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), lines_.isEmpty() ? 8 : 4, lines_.isEmpty() ? 8 : 4);
        const auto Color = Colors[pick_ ? Token::OnAccent : isEnabled() ? Token::Fg2 : Token::Fg3];
        Painter.setPen(Color);
        if (lines_.isEmpty()) {
            PaintMark(&Painter, Mark::Plus, QRectF(width() / 2 - 8, height() / 2 - 36, 16, 16), Color, this);
            Painter.drawText(rect(), Qt::AlignCenter, accessibleName());
            PaintKey(&Painter, QRectF(width() / 2 - 10, height() / 2 + 16, 20, 20), "N", this);
            return;
        }
        const int Count = height() < 36 ? 1 : int(lines_.size());
        const int Line = pick_ && height() >= 44 ? 20 : 16;
        for (int I = 0; I < Count; ++I) {
            Painter.setFont(fm::style::pixelFont(font(), 12, pick_ && !I ? QFont::Bold : QFont::Normal));
            Painter.drawText(QRect(4, (height() - Line * Count) / 2 + I * Line, width() - 8, Line), Qt::AlignCenter,
                             Painter.fontMetrics().elidedText(lines_[I], Qt::ElideRight, width() - 8));
        }
    }
private:
    QStringList lines_;
    bool pick_ = false;
};

class Card final : public QWidget {
public:
    Card(const Entry& Value, QWidget* Parent) : QWidget(Parent), value_(Value)
    {
        setAccessibleName(Value.name_);
        value_.picture_ = {};
    }
    QSize sizeHint() const override { return {335, 186}; }
    void Add(PlaceButton* Button, const QRectF& Area) { boxes_.append({Button, Area}); }
protected:
    void resizeEvent(QResizeEvent*) override
    {
        for (const auto& [Button, Area] : boxes_) {
            const auto Box = BoxRect(QRectF(9, 37, width() - 21, height() - 46), Area);
            Button->setGeometry(Box.toRect());
        }
    }
    void paintEvent(QPaintEvent*) override
    {
        const auto& Colors = fm::style::themeColorsFor(this);
        QPainter Painter(this);
        Painter.setRenderHint(QPainter::Antialiasing);
        Painter.setBrush(Colors[Token::Surface]);
        const bool Active = isAncestorOf(QApplication::focusWidget());
        Painter.setPen(QPen(Colors[Active ? Token::Accent : Token::Line], Active ? 2 : 1));
        Painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 8, 8);
        PaintMark(&Painter, MarkOf(value_.icon_), QRectF(9, 11, 16, 16), Colors[Token::Fg], this);
        Painter.setFont(fm::style::pixelFont(font(), 15, QFont::DemiBold));
        Painter.setPen(Colors[Token::Fg]);
        const auto Label = Painter.fontMetrics().elidedText(value_.name_, Qt::ElideRight, width() - 76 - (value_.current_ ? 48 : 0));
        Painter.drawText(QRect(33, 9, width() - 72, 20), Qt::AlignVCenter, Label);
        if (value_.current_) PaintNow(&Painter, QRectF(41 + Painter.fontMetrics().horizontalAdvance(Label), 11, 40, 16), tr("지금"), false, this);
        if (value_.number_) PaintKey(&Painter, QRectF(width() - 29, 9, 20, 20), QString::number(value_.number_), this);
    }
private:
    Entry value_;
    QList<QPair<PlaceButton*, QRectF>> boxes_;
};

QStringList Lines(const Entry& Value, const PanelEntry& Panel, const DestinationOptions& Options, bool Origin)
{
    QStringList Text;
    if (!Panel.name_.isEmpty()) Text << Panel.name_;
    if (Origin) Text << CTabSendDialog::tr("지금 자리");
    else if (Options.folder_) {
        const auto Path = Folder(Options, Value, Panel);
        const auto Why = Options.blocked_.value(Value.id_).value(Panel.id_);
        Text << (!Why.isEmpty() ? Why : Path.isEmpty() ? CTabSendDialog::tr("폴더 고르기…") : Path);
    } else if (Full(Panel)) Text << CTabSendDialog::tr("탭 64개 · 가득 참");
    else if (Value.id_ == Options.workspace_) {
        if (Panel.target_) Text << CTabSendDialog::tr("대상");
    } else {
        auto Tab = Panel.tabs_.value(Panel.active_).title_;
        if (!Tab.isEmpty() && Tab != Panel.name_) {
            if (Panel.tabs_.size() > 1) Tab += CTabSendDialog::tr(" 외 %1").arg(Panel.tabs_.size() - 1);
            Text << Tab;
        }
    }
    if (Text.isEmpty()) Text << Name(Panel);
    return Text;
}
}

CTabSendDialog::CTabSendDialog(const QList<Entry>& Entries, const DestinationOptions& Options, QWidget* Parent)
    : QDialog(Parent, Qt::Popup | Qt::FramelessWindowHint), options_(Resolve(Entries, Options))
{
    const auto Title = Options.folder_ ? tr("대상 패널") : tr("탭을 보낼 곳");
    setWindowTitle(Title);
    setAccessibleName(Title);
    auto* Body = new QVBoxLayout(this);
    Body->setSpacing(0);
    Body->setContentsMargins(1, 1, 1, 1);
    auto* Head = new QHBoxLayout;
    Head->setContentsMargins(16, 0, 16, 0);
    Head->setSpacing(8);
    Head->addWidget(new MarkLabel(Mark::Folder, Ink::Text));
    if (!Options.title_.isEmpty()) {
        auto* Label = new TextLabel(Options.title_, 18, Ink::Text, this, QFont::DemiBold);
        Label->SetElide(Qt::ElideRight);
        Label->setMaximumWidth(420);
        Head->addWidget(Label);
        Head->addSpacing(8);
    }
    Head->addWidget(new TextLabel(Title, 18, Ink::Muted));
    Head->addStretch();
    auto* Bar = new QWidget;
    Bar->setFixedHeight(56);
    Bar->setLayout(Head);
    Body->addWidget(Bar);
    scroll_ = new QScrollArea;
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidgetResizable(true);
    scroll_->setFocusPolicy(Qt::NoFocus);
    scroll_->viewport()->setAutoFillBackground(false);
    auto* Inside = new QWidget;
    scroll_->setWidget(Inside);
    Inside->setAutoFillBackground(false);
    Body->addWidget(scroll_, 1);
    auto* Grid = new QGridLayout(Inside);
    Grid->setSpacing(16);
    Grid->setContentsMargins(16, 16, 16, 16);
    const auto Available = (Parent ? Parent->screen() : screen())->availableGeometry().size();
    const int Columns = qBound(1, (Available.width() - 32) / 300, 3);
    for (int I = 0; I < Columns; ++I) Grid->setColumnStretch(I, 1);
    int Count = 0;
    auto Add = [&](QWidget* Widget) {
        Widget->setFixedHeight(186);
        Grid->addWidget(Widget, Count / Columns, Count % Columns);
        ++Count;
    };
    const auto Register = [&](Place Place) {
        const int At = int(places_.size());
        places_.append(Place);
        Place.button_->installEventFilter(this);
        connect(Place.button_, &QAbstractButton::clicked, this, [this, At] { choose(At, QApplication::keyboardModifiers()); });
    };
    for (const auto& Value : Entries) {
        if (options_.folder_ && Value.id_ == options_.workspace_) continue;
        auto* Tile = new Card(Value, Inside);
        Add(Tile);
        for (const auto& Panel : Value.panels_) {
            const bool Here = Value.id_ == options_.workspace_;
            const bool Origin = Here && Panel.id_ == options_.panel_;
            auto* Button = new PlaceButton(Lines(Value, Panel, options_, Origin), Value.name_, Tile);
            Tile->Add(Button, Panel.area_);
            const auto Why = options_.blocked_.value(Value.id_).value(Panel.id_);
            Button->setEnabled(!Origin && (options_.folder_ ? Why.isEmpty() : !Full(Panel)));
            if (!Why.isEmpty()) Button->setToolTip(Why);
            Register({Button, Value.id_, Panel.id_, Value.number_, Here ? Panel.target_ : Panel.current_});
        }
    }
    if (!options_.folder_) {
        auto* New = new PlaceButton({}, tr("새 워크스페이스로"), Inside);
        New->setEnabled(options_.newProblem_.isEmpty());
        if (!New->isEnabled()) New->setToolTip(options_.newProblem_);
        Add(New);
        Register({New, {}, {}, 0, false});
    }
    const int Rows = qMax(1, (Count + Columns - 1) / Columns);
    Grid->setRowStretch(Rows, 1);
    auto* Footer = new HintLine;
    Footer->setFixedHeight(40);
    QList<KeyHint> Hints{{"1~9", tr("워크스페이스")}, {"←→↑↓", tr("패널")}, {"Enter", options_.folder_ ? tr("고르기") : tr("보내기")}};
    if (!options_.folder_) {
        Hints.append({"Shift+Enter", tr("보내고 따라가기")});
        if (options_.copyProblem_.isEmpty()) Hints.append({"Ctrl+Enter", tr("복사본 보내기")});
    }
    Footer->SetHints(Hints, {"Esc", tr("취소")});
    Body->addWidget(Footer);
    resize(QSize(1072, 114 + 202 * Rows).boundedTo(Available - QSize(24, 24)));
    for (int At = 0; At < places_.size(); ++At)
        if (places_[At].button_->isEnabled()) { focus(At); break; }
}

void CTabSendDialog::focus(int Index)
{
    if (Index < 0 || Index >= places_.size() || !places_[Index].button_->isEnabled()) return;
    if (index_ >= 0) static_cast<PlaceButton*>(places_[index_].button_)->Pick(false);
    index_ = Index;
    auto* Button = static_cast<PlaceButton*>(places_[Index].button_);
    Button->Pick(true);
    Button->setFocus();
    scroll_->ensureWidgetVisible(Button);
}

bool CTabSendDialog::eventFilter(QObject* Object, QEvent* Event)
{
    if (Event->type() == QEvent::FocusIn) {
        for (int I = 0; I < places_.size(); ++I)
            if (Object == places_[I].button_ && I != index_) { focus(I); break; }
    }
    if (Event->type() == QEvent::KeyPress) {
        auto* Key = static_cast<QKeyEvent*>(Event);
        if (Key->key() >= Qt::Key_Left && Key->key() <= Qt::Key_Down) {
            step(Key->key());
            return true;
        }
    }
    return QDialog::eventFilter(Object, Event);
}

void CTabSendDialog::Select(const QString& Workspace, const QString& Panel)
{
    int First = -1;
    for (int I = 0; I < places_.size(); ++I) {
        const auto& Item = places_[I];
        if (Item.workspace_ != Workspace || !Item.button_->isEnabled()) continue;
        if (Panel.isEmpty() ? Item.preferred_ : Item.panel_ == Panel) { focus(I); return; }
        if (First < 0) First = I;
    }
    if (Panel.isEmpty()) focus(First);
}

void CTabSendDialog::step(int Key)
{
    if (index_ < 0) return;
    const bool X = Key == Qt::Key_Left || Key == Qt::Key_Right;
    const int Sign = Key == Qt::Key_Left || Key == Qt::Key_Up ? -1 : 1;
    const auto Rect = [&](int I) {
        auto* Widget = places_[I].button_;
        return QRect(Widget->mapTo(scroll_->widget(), QPoint()), Widget->size());
    };
    const auto From = Rect(index_);
    int Best = -1, Score = INT_MAX;
    for (int I = 0; I < places_.size(); ++I) {
        if (I == index_ || !places_[I].button_->isEnabled()) continue;
        const auto To = Rect(I);
        const auto Delta = To.center() - From.center();
        const int Forward = Sign * (X ? Delta.x() : Delta.y());
        if (Forward <= 0) continue;
        const int Across = qAbs(X ? Delta.y() : Delta.x());
        const int Gap = Across - (X ? From.height() + To.height() : From.width() + To.width()) / 2;
        const int Cost = Forward + Across + qMax(0, Gap) * 4;
        if (Cost < Score) { Score = Cost; Best = I; }
    }
    focus(Best);
}

void CTabSendDialog::choose(int Index, Qt::KeyboardModifiers Modifiers)
{
    if (Index < 0 || !places_[Index].button_->isEnabled()) return;
    const auto Mode = options_.folder_ ? SendMode::Move : Modifiers.testFlag(Qt::ControlModifier) ? SendMode::Copy :
                      Modifiers.testFlag(Qt::ShiftModifier) ? SendMode::Follow : SendMode::Move;
    if (Mode == SendMode::Copy && !options_.copyProblem_.isEmpty()) {
        QToolTip::showText(places_[Index].button_->mapToGlobal(QPoint()), options_.copyProblem_, this);
        return;
    }
    const auto Item = places_[Index];
    QPointer<CTabSendDialog> Guard(this);
    accept();
    if (!Guard) return;
    if (Item.workspace_.isEmpty()) emit newRequested(Mode);
    else emit selected(Item.workspace_, Item.panel_, Mode);
}

void CTabSendDialog::keyPressEvent(QKeyEvent* Event)
{
    const int Key = Event->key();
    if (Key >= Qt::Key_1 && Key <= Qt::Key_9) {
        for (const auto& Item : places_) if (Item.number_ == Key - Qt::Key_0) { Select(Item.workspace_); break; }
    } else if (Key >= Qt::Key_Left && Key <= Qt::Key_Down) step(Key);
    else if (Key == Qt::Key_Return || Key == Qt::Key_Enter) choose(index_, Event->modifiers());
    else if (Key == Qt::Key_N && !options_.folder_) choose(int(places_.size()) - 1, Event->modifiers());
    else QDialog::keyPressEvent(Event);
}

void CTabSendDialog::paintEvent(QPaintEvent*)
{
    const auto& Colors = fm::style::themeColorsFor(this);
    QPainter Painter(this);
    Painter.fillRect(rect(), Colors[Token::Win]);
    Painter.fillRect(1, 1, width() - 2, 55, Colors[Token::Surface]);
    Painter.fillRect(1, height() - 41, width() - 2, 40, Colors[Token::Foot]);
    Painter.setPen(Colors[Token::Line]);
    Painter.drawLine(1, 56, width() - 2, 56);
    Painter.drawLine(1, height() - 41, width() - 2, height() - 41);
    Painter.drawRect(rect().adjusted(0, 0, -1, -1));
}

namespace {
void DrawMini(QPainter& Painter, const QRectF& Box, const Entry& Value, const QString& Chosen, const QWidget* On)
{
    const auto& Colors = fm::style::themeColorsFor(On);
    Painter.save();
    Painter.setRenderHint(QPainter::Antialiasing);
    for (const auto& Panel : Value.panels_) {
        const auto& R = Panel.area_;
        const QRectF Tile(Box.x() + Box.width() * R.x(), Box.y() + Box.height() * R.y(), Box.width() * R.width(), Box.height() * R.height());
        const bool Picked = Panel.id_ == Chosen;
        Painter.setPen(Colors[Picked ? Token::Accent : Token::Fg3]);
        Painter.setBrush(Picked ? QBrush(Colors[Token::Accent]) : Qt::NoBrush);
        Painter.drawRoundedRect(Tile.adjusted(1, 1, -1, -1), 1.5, 1.5);
    }
    Painter.restore();
}

QAction* Reason(QAction* Action, const QString& Text)
{
    if (!Text.isEmpty()) {
        Action->setEnabled(false);
        Action->setToolTip(Text);
        Action->setText(Action->text() + '\t' + Text);
    }
    return Action;
}

QIcon MiniIcon(const Entry& Value, const PanelEntry& Panel, QWidget* On)
{
    const auto Scale = On->devicePixelRatioF();
    QPixmap Pic(qRound(24 * Scale), qRound(16 * Scale));
    Pic.setDevicePixelRatio(Scale);
    Pic.fill(Qt::transparent);
    QPainter Painter(&Pic);
    DrawMini(Painter, {0, 0, 24, 16}, Value, Panel.id_, On);
    return QIcon(Pic);
}

// 스타일이 배지의 시작 자리(16×16)를 준다. 글자를 그 칸 너비로 줄이지 않는다.
class TargetEngine final : public QIconEngine {
public:
    explicit TargetEngine(QWidget* On) : on_(On) {}
    bool isNull() override { return false; }
    QIconEngine* clone() const override { return new TargetEngine(*this); }
    void paint(QPainter* Painter, const QRect& Area, QIcon::Mode, QIcon::State) override
    {
        if (on_) PaintNow(Painter, QRectF(Area.x() + 4, Area.y(), 40, 16), CTabSendMenu::tr("대상"), false, on_);
    }
private:
    QPointer<QWidget> on_;
};
}

CTabSendMenu::CTabSendMenu(const QList<Entry>& Entries, const DestinationOptions& Options, const QString& RightProblem,
                           const QString& DownProblem, QWidget* Parent, const QString& Key)
    : fm::ui::Menu(tr("다른 곳으로 보내기(&W)"), Parent)
{
    setAccessibleName(tr("다른 곳으로 보내기"));
    setItemHeight(32);
    setMinimumWidth(368 + shadowMargins().left() + shadowMargins().right());
    setToolTipsVisible(true);
    const auto Source = Resolve(Entries, Options);
    auto* Follow = addPersistentCheck(tr("보낸 뒤 따라가기(&F)"));
    const auto Mode = [Follow] { return Follow->isChecked() ? SendMode::Follow : SendMode::Move; };
    const auto Add = [&](fm::ui::Menu* Menu, const Entry& Value, const PanelEntry& Panel, bool Local) {
        const auto Icon = Local || Value.panels_.size() > 1 ? MiniIcon(Value, Panel, Menu) : WorkspaceIcon(Value.icon_, Menu);
        auto* Action = Menu->addAction(Icon, Escaped(Local || Value.panels_.size() > 1 ? Name(Panel) : Value.name_));
        if (Local && Panel.target_) Action->setProperty("fm.afterLabelIcon", QIcon(new TargetEngine(Menu)));
        if (Full(Panel)) Reason(Action, tr("탭 64개 · 가득 참"));
        connect(Action, &QAction::triggered, this, [this, W = Value.id_, P = Panel.id_, Mode] { emit selected(W, P, Mode()); });
    };
    const auto Caption = [this](const QString& Text) {
        auto* Label = addAction(Text);
        Label->setEnabled(false);
        Label->setProperty("fm.menuCaption", true);
    };
    for (const auto& Value : Entries) {
        if (Value.id_ != Source.workspace_) continue;
        Caption(tr("이 워크스페이스 · %1").arg(Escaped(Value.name_)));
        for (const auto& Panel : Value.panels_) if (Panel.id_ != Source.panel_) Add(this, Value, Panel, true);
    }
    auto* Right = Reason(addAction(MarkIcon(Mark::SplitRight, this), tr("오른쪽에 새 패널(&R)")), RightProblem);
    auto* Down = Reason(addAction(MarkIcon(Mark::SplitDown, this), tr("아래에 새 패널(&D)")), DownProblem);
    connect(Right, &QAction::triggered, this, [this, Mode] { emit splitRequested(Qt::Horizontal, Mode()); });
    connect(Down, &QAction::triggered, this, [this, Mode] { emit splitRequested(Qt::Vertical, Mode()); });
    addSeparator();
    Caption(tr("다른 워크스페이스"));
    for (const auto& Value : Entries) {
        if (Value.id_ == Source.workspace_ || Value.panels_.isEmpty()) continue;
        if (Value.panels_.size() == 1) Add(this, Value, Value.panels_.first(), false);
        else {
            auto* Sub = addMenu(WorkspaceIcon(Value.icon_, this), Escaped(Value.name_));
            Sub->setItemHeight(32);
            Sub->setMinimumWidth(240 + Sub->shadowMargins().left() + Sub->shadowMargins().right());
            for (const auto& Panel : Value.panels_) Add(Sub, Value, Panel, false);
        }
    }
    auto* New = Reason(addAction(MarkIcon(Mark::Plus, this), tr("새 워크스페이스로(&N)…")), Options.newProblem_);
    connect(New, &QAction::triggered, this, [this, Mode] { emit newRequested(Mode()); });
    addSeparator();
    // addPersistentCheck가 만든 항목을 단축키 안내 바로 위로 옮긴다.
    addAction(Follow);
    auto* Picker = addAction(fm::style::menuIcon(u"keyboard", this), tr("키보드로 골라 보내기(&K)…") + (Key.isEmpty() ? QString() : '\t' + Key));
    connect(Picker, &QAction::triggered, this, [this, Follow] { emit pickerRequested(Follow->isChecked()); });
}

namespace {
class FolderButton final : public QPushButton {
public:
    explicit FolderButton(bool Row, QWidget* Parent) : QPushButton(Parent), row_(Row)
    {
        setAutoDefault(false);
        setFocusPolicy(Qt::StrongFocus);
        setFixedHeight(Row ? 56 : 32);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    void Set(const Entry& Value, const PanelEntry& Panel, const QString& Path)
    {
        value_ = Value;
        value_.picture_ = {};
        panel_ = Panel;
        path_ = Path;
        setAccessibleName((Panel.id_.isEmpty() ? tr("폴더 고르기…") : Name(Panel)) +
                          (Panel.target_ ? tr(" · 대상") : QString()) + " " + Path);
        setToolTip(accessibleName());
        update();
    }
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter Painter(this);
        const auto& Colors = fm::style::themeColorsFor(this);
        if (row_) {
            if (hasFocus() || underMouse()) Painter.fillRect(rect(), Colors[Token::AccentSoft]);

            if (hasFocus()) {
                Painter.setPen(QPen(Colors[Token::Focus], 2));
                Painter.drawRect(rect().adjusted(1, 1, -1, -1));
            }
        } else {
            PaintButtonFrame(&Painter, this, isDown());
            PaintMark(&Painter, Mark::Down, QRectF(width() - 32, 8, 16, 16), Colors[Token::Fg], this);
        }
        DrawMini(Painter, {16., height() / 2. - 10, 32, 20}, value_, panel_.id_, this);
        int End = width() - (row_ ? 16 : 40);
        if (panel_.target_) {
            PaintNow(&Painter, QRectF(End - 40, height() / 2 - 8, 40, 16), tr("대상"), row_, this);
            End -= 48;
        }
        Painter.setPen(Colors[Token::Fg]);
        const auto Text = panel_.id_.isEmpty() ? tr("폴더 고르기…") : Name(panel_);
        Painter.drawText(QRect(56, row_ ? 10 : 6, End - 56, 20), Qt::AlignVCenter, Painter.fontMetrics().elidedText(Text, Qt::ElideRight, End - 56));
        if (!row_) return;
        Painter.setPen(Colors[Token::Fg2]);
        Painter.setFont(fm::style::pixelFont(font(), 12));
        Painter.drawText(QRect(56, 30, End - 56, 16), Qt::AlignVCenter,
                         Painter.fontMetrics().elidedText(path_.isEmpty() ? tr("폴더 고르기…") : path_, Qt::ElideMiddle, End - 56));
    }
private:
    bool row_;
    Entry value_;
    PanelEntry panel_;
    QString path_;
};

class FolderCommand final : public QPushButton {
public:
    using QPushButton::QPushButton;
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter Painter(this);
        const auto& Colors = fm::style::themeColorsFor(this);
        if (hasFocus() || underMouse()) Painter.fillRect(rect(), Colors[Token::AccentSoft]);
        icon().paint(&Painter, QRect(16, 8, 16, 16), Qt::AlignCenter, isEnabled() ? QIcon::Normal : QIcon::Disabled);
        Painter.setPen(Colors[isEnabled() ? Token::Fg : Token::Fg3]);
        Painter.drawText(rect().adjusted(40, 0, -8, 0), Qt::AlignVCenter | Qt::TextHideMnemonic, text());
    }
};

class FolderPopup final : public QWidget {
public:
    explicit FolderPopup(QWidget* Parent) : QWidget(Parent, Qt::Popup | Qt::FramelessWindowHint)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        setAccessibleName(tr("대상 패널"));
    }
protected:
    void keyPressEvent(QKeyEvent* Event) override
    {
        switch (Event->key()) {
        case Qt::Key_Up: focusNextPrevChild(false); break;
        case Qt::Key_Down: focusNextPrevChild(true); break;
        case Qt::Key_Escape: close(); break;
        case Qt::Key_Return:
        case Qt::Key_Enter: if (auto* Button = qobject_cast<QPushButton*>(focusWidget())) Button->click(); break;
        case Qt::Key_W: findChild<QPushButton*>("hc.target.other")->click(); break;
        case Qt::Key_B: findChild<QPushButton*>("hc.target.browse")->click(); break;
        default: QWidget::keyPressEvent(Event);
        }
    }
    void paintEvent(QPaintEvent*) override
    {
        const auto& Colors = fm::style::themeColorsFor(this);
        QPainter Painter(this);
        Painter.fillRect(rect(), Colors[Token::Surface]);
        // 시안은 마지막 56px 줄 뒤에 4px를 더 띄운 뒤 구분선을 둔다.
        Painter.fillRect(1, height() - 74, width() - 2, 1, Colors[Token::Grid]);
        Painter.setPen(Colors[Token::Line]);
        Painter.drawRect(rect().adjusted(0, 0, -1, -1));
    }
};
}

CCopyTarget::CCopyTarget(QWidget* Parent) : QWidget(Parent)
{
    auto* Row = new QHBoxLayout(this);
    Row->setContentsMargins(0, 0, 0, 0);
    Row->setSpacing(16);
    auto* Label = new TextLabel(tr("대상 패널(&P)"), 15, Ink::Muted);
    Label->setFixedWidth(160);
    button_ = new FolderButton(false, this);
    button_->setObjectName("hc.target.panel");
    Label->setBuddy(button_);
    setFocusProxy(button_);
    setAccessibleName(tr("대상 패널"));
    Row->addWidget(Label);
    Row->addWidget(button_, 1);
    connect(button_, &QPushButton::clicked, this, &CCopyTarget::popup);
    SetTarget({}, {});
}

void CCopyTarget::SetEntries(const QList<Entry>& Entries, const DestinationOptions& Options)
{
    options_ = Resolve(Entries, Options);
    options_.folder_ = true;
    entries_ = Entries;
    for (const auto& Value : entries_) if (Value.id_ == options_.workspace_)
        for (const auto& Panel : Value.panels_) if (Panel.target_ && Panel.id_ != options_.panel_) {
            SetTarget(Value.id_, Panel.id_);
            return;
        }
    SetTarget({}, {});
}

void CCopyTarget::SetTarget(const QString& Workspace, const QString& Panel)
{
    workspace_ = Workspace;
    panel_ = Panel;
    auto* Button = static_cast<FolderButton*>(button_);
    for (const auto& Value : entries_) if (Value.id_ == Workspace)
        for (const auto& Item : Value.panels_) if (Item.id_ == Panel) {
            Button->Set(Value, Item, Folder(options_, Value, Item));
            return;
        }
    workspace_.clear();
    panel_.clear();
    Button->Set({}, {}, {});
}

QString CCopyTarget::Path() const
{
    for (const auto& Value : entries_) if (Value.id_ == workspace_)
        for (const auto& Item : Value.panels_) if (Item.id_ == panel_) return Folder(options_, Value, Item);
    return {};
}

void CCopyTarget::pick(const QString& Workspace, const QString& Panel)
{
    SetTarget(Workspace, Panel);
    emit selected(Workspace, Panel, Path());
}

void CCopyTarget::other()
{
    auto* Picker = new CTabSendDialog(entries_, options_, this);
    Picker->setAttribute(Qt::WA_DeleteOnClose);
    connect(Picker, &CTabSendDialog::selected, this, &CCopyTarget::pick);
    const auto Room = screen()->availableGeometry();
    const auto At = window()->frameGeometry().center() - Picker->rect().center();
    Picker->move(qMax(Room.left(), qMin(At.x(), Room.right() - Picker->width() + 1)),
                 qMax(Room.top(), qMin(At.y(), Room.bottom() - Picker->height() + 1)));
    Picker->show();
}

void CCopyTarget::popup()
{
    auto* Popup = new FolderPopup(this);
    auto* Rows = new QVBoxLayout(Popup);
    Rows->setContentsMargins(1, 1, 1, 5);
    Rows->setSpacing(0);
    QPushButton* Active = nullptr;
    bool Other = false;
    for (const auto& Value : entries_) {
        if (Value.id_ != options_.workspace_) { Other |= !Value.panels_.isEmpty(); continue; }
        for (const auto& Panel : Value.panels_) {
            if (Panel.id_ == options_.panel_) continue;
            auto* Row = new FolderButton(true, Popup);
            const auto Why = options_.blocked_.value(Value.id_).value(Panel.id_);
            Row->Set(Value, Panel, Why.isEmpty() ? Folder(options_, Value, Panel) : Why);
            Row->setEnabled(Why.isEmpty());
            Row->setProperty("hc.panelId", Panel.id_);
            if (workspace_ == Value.id_ && panel_ == Panel.id_) Active = Row;
            Rows->addWidget(Row);
            connect(Row, &QPushButton::clicked, this, [this, Popup, W = Value.id_, P = Panel.id_] {
                Popup->close();
                pick(W, P);
            });
        }
    }
    Rows->addSpacing(9);
    auto Add = [&](const QString& Id, const QIcon& Icon, const QString& Text, auto Handler) {
        auto* Button = new FolderCommand(Icon, Text, Popup);
        Button->setObjectName(Id);
        Button->setFlat(true);
        Button->setFixedHeight(32);
        Rows->addWidget(Button);
        connect(Button, &QPushButton::clicked, this, [this, Popup, Handler] {
            Popup->close();
            (this->*Handler)();
        });
        return Button;
    };
    Add("hc.target.other", detail::PanelIcon(detail::PanelGlyph::Send, Popup), tr("다른 워크스페이스의 패널(&W)…"), &CCopyTarget::other)->setEnabled(Other);
    Add("hc.target.browse", MarkIcon(Mark::Folder, Popup), tr("폴더 고르기(&B)…"), &CCopyTarget::browseRequested);
    const auto Room = screen()->availableGeometry();
    Popup->resize(qMin(Room.width(), qMax(320, button_->width())), Rows->sizeHint().height());
    auto At = button_->mapToGlobal(QPoint(0, button_->height() + 2));
    if (At.y() + Popup->height() > Room.bottom()) At.setY(button_->mapToGlobal(QPoint()).y() - Popup->height() - 2);
    Popup->move(qBound(Room.left(), At.x(), Room.right() - Popup->width() + 1), qMax(Room.top(), At.y()));
    Popup->show();
    if (Active) Active->setFocus();
}
}
