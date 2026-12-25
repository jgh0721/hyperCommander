#include "stdafx.h"
#include "recycleBar.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/qtDialogFrame.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/Glyphs.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeColors.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Banner.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/SegmentedControl.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractButton>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui {
namespace {
using Kind = hc::recycle::PanelView::Kind;

// "복원" + R → "복원(&R)". 말줄임표는 접근 키 뒤에 둔다: "모두 복원(&A)…".
QString withKey(const QString& Label, QChar Key, bool Mnemonic)
{
    if (Key.isNull()) return Label;
    const bool Dots = Label.endsWith(QChar(0x2026));
    return (Dots ? Label.chopped(1) : Label) + (Mnemonic ? QStringLiteral("(&%1)") : QStringLiteral("(%1)")).arg(Key) + (Dots ? QString(QChar(0x2026)) : QString());
}

void setUp(fm::ui::Button* Button)
{
    Button->setCompact(true); Button->setAutoDefault(false);
    // 눌러도 파일 목록의 포커스를 가져가지 않는다( Tab 으로만 들어간다 ).
    Button->setFocusPolicy(Qt::TabFocus);
}
}

RecycleBar::RecycleBar(QWidget* Parent) : QWidget(Parent)
{
    setObjectName("hc.recycle.bar");
    layout_ = new QVBoxLayout(this); layout_->setContentsMargins(0, 0, 0, 0); layout_->setSpacing(2);
    row_ = new QWidget(this); row_->setObjectName("hc.recycle.row");
    auto* Row = new QHBoxLayout(row_); Row->setContentsMargins(0, 0, 0, 0); Row->setSpacing(4);
    add("hc.recycle.restore", tr("복원"), 'R')->setGlyph(fm::ui::glyph::Undo);
    add("hc.recycle.restoreAll", tr("모두 복원…"), 'A');
    add("hc.recycle.empty", tr("휴지통 비우기…"), 'B')->setGlyph(fm::ui::glyph::Trash);
    Row->addStretch(1);
    scope_ = new fm::ui::SegmentedControl({tr("이 드라이브"), tr("모든 드라이브")}, row_);
    scope_->setObjectName("hc.recycle.scope"); scope_->setSegmentSize(fm::ui::SegmentedControl::Compact); scope_->setSingleTabStop(true);
    connect(scope_, &fm::ui::SegmentedControl::currentIndexChanged, this, [this](int Index) {
        // 화면은 목록이 실제로 바뀐 뒤 따라간다.
        emit commandRequested(Index == 1 ? "hc.recycle.openAll" : "hc.recycle.open");
    });
    Row->addWidget(scope_);
    more_ = new fm::ui::Button(row_); more_->setObjectName("hc.recycle.more"); setUp(more_); more_->setGlyph(fm::ui::glyph::More);
    auto* Menu = new QMenu(more_); Menu->setObjectName("hc.recycle.moreMenu"); Menu->setToolTipsVisible(true);
    connect(Menu, &QMenu::aboutToShow, this, [this, Menu] { fillMenu(Menu); });
    connect(more_, &QPushButton::clicked, this, [this, Menu] {
        fillMenu(Menu); Menu->popup(more_->mapToGlobal(QPoint(more_->width() - Menu->sizeHint().width(), more_->height())));
    });
    Row->addWidget(more_);
    layout_->addWidget(row_);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, &RecycleBar::applyMetrics);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, &RecycleBar::applyMetrics);
    applyMetrics();
    hide();
}

fm::ui::Button* RecycleBar::add(const QString& Id, const QString& Label, QChar Key)
{
    auto* Button = new fm::ui::Button(row_); setUp(Button);
    Button->setObjectName("hc.recycle.button." + Id.section('.', -1));
    connect(Button, &QPushButton::clicked, this, [this, Id] { emit commandRequested(Id); });
    row_->layout()->addWidget(Button);
    entries_.push_back({Button, Id, Label, Key});
    return Button;
}

void RecycleBar::SetInset(int Left, int Right)
{
    left_ = Left; right_ = Right;
    applyMetrics();
}

// 도구 줄 · 경로 줄과 같은 띠다( 시안 .bbar ): 단추와 범위 세그먼트는 높이와 글꼴이 같다.
// 세그먼트는 디자인이 정한 높이를, 단추는 글자 높이를 따르므로 큰 쪽을 양쪽에 똑같이 건다.
void RecycleBar::applyMetrics()
{
    const auto Segments = scope_->segmentButtons();
    if (Segments.isEmpty()) return;
    const bool Paper = fm::style::themeColorsFor(this).isPaperFluent();
    QList<QAbstractButton*> Buttons{more_};
    for (const auto& Entry : entries_) Buttons.append(Entry.button_);
    int Height = Segments.front()->sizeHint().height();
    for (auto* Button : Buttons) { Button->setFont(fm::style::pixelFont(QFont(), 12)); Height = std::max(Height, Button->sizeHint().height()); }
    for (auto* Button : Buttons + Segments) Button->setFixedHeight(Height);
    row_->layout()->setContentsMargins(left_, 0, right_, 0); row_->layout()->setSpacing(Paper ? 8 : 4);
    if (Paper) row_->setFixedHeight(std::max(32, Height));
    else { row_->setMinimumHeight(0); row_->setMaximumHeight(QWIDGETSIZE_MAX); }
    fit();
}

QString RecycleBar::caption(const QString& Label, QChar Key) const { return withKey(Label, Key, state_.active_); }

void RecycleBar::SetState(const State& Value)
{
    const bool Changed = !(state_ == Value), Activation = state_.active_ != Value.active_;
    state_ = Value;
    if (Changed || entries_.front().button_->text().isEmpty()) refresh();
    if (Activation) rebuildNotices();
}

void RecycleBar::refresh()
{
    const bool List = state_.kind_ == Kind::Drive || state_.kind_ == Kind::Everywhere;
    for (auto& Entry : entries_) {
        Entry.button_->setText(caption(Entry.label_, Entry.key_));
        Entry.button_->setEnabled(List && (Entry.id_ == "hc.recycle.restore" ? state_.selected_ > 0 : state_.items_ > 0));
    }
    {
        const QSignalBlocker Blocker(scope_);
        const QStringList Names{caption(tr("이 드라이브"), 'I'), caption(tr("모든 드라이브"), 'L')};
        const bool Renamed = scope_->items() != Names;
        if (Renamed) scope_->setItems(Names);
        scope_->setCurrentIndex(state_.kind_ == Kind::Everywhere ? 1 : 0);
        for (auto* Button : scope_->segmentButtons()) Button->setFocusPolicy(Qt::TabFocus);
        if (Renamed) applyMetrics();   // 조각을 새로 만들었다
    }
    more_->setText(caption(tr("더 보기"), 'M'));
    row_->setVisible(List);
    setVisible(List || !banners_.empty());
    fit();
}

void RecycleBar::fit()
{
    if (state_.kind_ != Kind::Drive && state_.kind_ != Kind::Everywhere) return;
    // 좁으면 글자를 줄이지 않고 범위 전환부터 차례로 '더 보기' 에 옮긴다.
    const std::vector<QWidget*> Order{scope_, entries_[2].button_, entries_[1].button_};
    const int Room = width() - left_ - right_;
    int Needed = more_->sizeHint().width();
    for (const auto& Entry : entries_) Needed += Entry.button_->sizeHint().width() + row_->layout()->spacing();
    Needed += scope_->sizeHint().width() + row_->layout()->spacing() * 2;
    for (auto* Widget : Order) {
        const bool Fits = Needed <= Room;
        if (!Fits) Needed -= Widget->sizeHint().width() + row_->layout()->spacing();
        if (Widget->isVisibleTo(row_) != Fits) Widget->setVisible(Fits);
    }
}

void RecycleBar::resizeEvent(QResizeEvent* Event) { QWidget::resizeEvent(Event); fit(); }

void RecycleBar::changeEvent(QEvent* Event)
{
    QWidget::changeEvent(Event);
    if (Event->type() == QEvent::FontChange || Event->type() == QEvent::StyleChange) fit();
}

void RecycleBar::fillMenu(QMenu* Menu)
{
    Menu->clear();
    const bool Everywhere = state_.kind_ == Kind::Everywhere;
    const auto Add = [this, Menu](const QString& Id, const QString& Label, QChar Key, bool Enabled = true) {
        auto* Action = Menu->addAction(withKey(Label, Key, true)); Action->setObjectName("hc.recycle.menu." + Id.section('.', -1)); Action->setEnabled(Enabled);
        connect(Action, &QAction::triggered, this, [this, Id] { emit commandRequested(Id); });
        return Action;
    };
    if (!scope_->isVisibleTo(row_)) {
        for (const auto& [Id, Label, Key, On] : {std::tuple{"hc.recycle.open", tr("이 드라이브"), 'I', !Everywhere}, std::tuple{"hc.recycle.openAll", tr("모든 드라이브"), 'L', Everywhere}}) {
            auto* Action = Add(Id, Label, Key); Action->setCheckable(true); Action->setChecked(On);
        }
        Menu->addSeparator();
    }
    for (const auto& Entry : entries_)
        if (!Entry.button_->isVisibleTo(row_)) Add(Entry.id_, Entry.label_, Entry.key_, Entry.button_->isEnabled());
    Add("hc.recycle.restoreTo", tr("다른 위치로 복원…"), 'P', state_.selected_ > 0);
    Add("hc.recycle.openOriginal", tr("원래 위치 열기"), 'W', state_.selected_ > 0);
    Menu->addSeparator();
    auto* Others = Add("hc.recycle.others", tr("다른 사용자의 휴지통"), 'U', !Everywhere);
    auto* Raw = Add("hc.recycle.raw", tr("실제 파일 구조로 보기"), 'F', !Everywhere);
    if (Everywhere) for (auto* Action : {Others, Raw}) Action->setToolTip(tr("드라이브 하나의 휴지통에서 쓸 수 있습니다."));
}

void RecycleBar::SetStanding(std::vector<RecycleNotice> Notices)
{
    if (standing_ == Notices) return;
    standing_ = std::move(Notices); rebuildNotices();
}

void RecycleBar::ShowResult(RecycleNotice Notice) { result_ = std::move(Notice); rebuildNotices(); }
void RecycleBar::ClearResult() { if (result_) { result_.reset(); rebuildNotices(); } }

void RecycleBar::rebuildNotices()
{
    for (auto& Banner : banners_) if (Banner) { layout_->removeWidget(Banner); Banner->hide(); Banner->deleteLater(); }
    banners_.clear();
    const auto Show = [this](const RecycleNotice& Notice, bool Result) {
        const auto Tone = Notice.tone_ == RecycleNotice::Tone::Warning ? fm::ui::Banner::Warn : Notice.tone_ == RecycleNotice::Tone::Danger ? fm::ui::Banner::Danger
            : Notice.tone_ == RecycleNotice::Tone::Done ? fm::ui::Banner::Ok : fm::ui::Banner::Info;
        const auto Glyph = Notice.tone_ == RecycleNotice::Tone::Warning || Notice.tone_ == RecycleNotice::Tone::Danger ? fm::ui::glyph::Warning
            : Notice.tone_ == RecycleNotice::Tone::Done ? fm::ui::glyph::Check : fm::ui::glyph::Info;
        auto* Banner = new fm::ui::Banner(Tone, Glyph, Notice.text_.toHtmlEscaped(), this);
        Banner->setObjectName(Result ? "hc.recycle.result" : "hc.recycle.notice." + Notice.id_);
        Banner->setAccessibleName(Notice.detail_.isEmpty() ? Notice.text_ : Notice.text_ + ' ' + Notice.detail_);
        Banner->setDetail(Notice.detail_.toHtmlEscaped()); Banner->setActionsAtEnd(true);
        for (const auto& Action : Notice.actions_) {
            auto* Button = Banner->addAction(withKey(Action.label_, Action.key_, state_.active_));
            Button->setObjectName("hc.recycle.action." + Action.id_.section('.', -1)); Button->setFocusPolicy(Qt::TabFocus);
            if (Action.primary_) Button->setRole(fm::ui::Button::Primary);
            if (Action.elevation_) SetElevationButtonIcon(Button);
            connect(Button, &QPushButton::clicked, this, [this, Id = Action.id_] { emit commandRequested(Id); });
        }
        Banner->setClosable(Notice.closable_);
        if (Notice.closable_) connect(Banner, &fm::ui::Banner::closeRequested, this, [this] { QMetaObject::invokeMethod(this, &RecycleBar::ClearResult, Qt::QueuedConnection); });
        layout_->addWidget(Banner); Banner->show();
        banners_.push_back(Banner);
    };
    for (const auto& Notice : standing_) Show(Notice, false);
    if (result_) Show(*result_, true);
    setVisible(state_.kind_ == Kind::Drive || state_.kind_ == Kind::Everywhere || !banners_.empty());
}

RecyclePage::RecyclePage(QWidget* Parent) : QWidget(Parent)
{
    setObjectName("hc.recycle.page");
    auto* Layout = new QVBoxLayout(this); Layout->setContentsMargins(24, 24, 24, 24); Layout->setSpacing(12);
    icon_ = new QLabel(this); icon_->setAlignment(Qt::AlignCenter);
    title_ = new QLabel(this); title_->setObjectName("hc.recycle.pageTitle");
    detail_ = new QLabel(this); detail_->setObjectName("hc.recycle.pageDetail"); note_ = new QLabel(this); note_->setObjectName("hc.recycle.pageNote");
    auto Font = title_->font(); Font.setPointSizeF(Font.pointSizeF() * 1.25); Font.setBold(true); title_->setFont(Font);
    for (auto* Label : {title_, detail_, note_}) { Label->setAlignment(Qt::AlignCenter); Label->setWordWrap(true); Label->setTextFormat(Qt::PlainText); }
    actions_ = new QWidget(this); auto* Row = new QHBoxLayout(actions_); Row->setContentsMargins(0, 4, 0, 0); Row->setSpacing(8);
    Layout->addStretch(2); Layout->addWidget(icon_); Layout->addWidget(title_); Layout->addWidget(detail_); Layout->addWidget(note_);
    Layout->addWidget(actions_, 0, Qt::AlignHCenter); Layout->addStretch(3);
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, &RecyclePage::applyColors);
    hide();
}

void RecyclePage::SetContent(const Content& Value, bool Active)
{
    if (id_ == Value.id_ && active_ == Active && title_->text() == Value.title_) return;
    id_ = Value.id_; active_ = Active; locked_ = Value.locked_;
    title_->setText(Value.title_); detail_->setText(Value.detail_); note_->setText(Value.note_); note_->setVisible(!Value.note_.isEmpty());
    setAccessibleName(Value.title_); setAccessibleDescription(Value.detail_);
    while (auto* Item = actions_->layout()->takeAt(0)) { if (Item->widget()) Item->widget()->deleteLater(); delete Item; }
    for (const auto& Action : Value.actions_) {
        auto* Button = new fm::ui::Button(withKey(Action.label_, Action.key_, Active), actions_);
        Button->setObjectName("hc.recycle.action." + Action.id_.section('.', -1)); Button->setAutoDefault(false); Button->setFocusPolicy(Qt::TabFocus);
        if (Action.primary_) Button->setRole(fm::ui::Button::Primary);
        if (Action.elevation_) SetElevationButtonIcon(Button);
        connect(Button, &QPushButton::clicked, this, [this, Id = Action.id_] { emit commandRequested(Id); });
        actions_->layout()->addWidget(Button); Button->show();
    }
    applyColors();
}

void RecyclePage::applyColors()
{
    const auto& Colors = fm::style::themeColorsFor(this);
    icon_->setPixmap(fm::style::glyphIcon(locked_ ? fm::style::Glyph::Lock : fm::style::Glyph::Trash, Colors[fm::style::Token::Fg3]).pixmap(QSize(40, 40), devicePixelRatioF()));
    for (const auto& [Label, Token] : {std::pair{title_, fm::style::Token::Fg}, std::pair{detail_, fm::style::Token::Fg2}, std::pair{note_, fm::style::Token::Fg2}}) {
        auto Palette = Label->palette(); Palette.setColor(QPalette::WindowText, Colors[Token]); Label->setPalette(Palette);
    }
    update();
}

void RecyclePage::paintEvent(QPaintEvent*)
{
    QPainter Painter(this); Painter.fillRect(rect(), fm::style::themeColorsFor(this)[fm::style::Token::Field]);
}

} // namespace hc::ui
