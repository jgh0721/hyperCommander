#include "stdafx.h"
#include "tabDropOverlay.hpp"

/// 모듈

/// UIs
#include "workspaceWidgets.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/PanelTabStrip.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPainter>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::ui::workspace {
using fm::style::Token;
using hc::workspace::Edge;
using hc::workspace::PanelLayout;
namespace {
bool Beside(Edge Side) { return Side == Edge::Left || Side == Edge::Right; }

QPoint Offset(Edge Side)
{
    switch (Side) {
    case Edge::Top: return {0, -56};
    case Edge::Bottom: return {0, 56};
    case Edge::Left: return {-56, 0};
    case Edge::Right: return {56, 0};
    }
    return {};
}

QRect Button(QPoint Center) { return QRect(Center - QPoint(20, 20), QSize(40, 40)); }
QString Direction(Edge Side)
{
    switch (Side) {
    case Edge::Top: return TabDropOverlay::tr("위");
    case Edge::Bottom: return TabDropOverlay::tr("아래");
    case Edge::Left: return TabDropOverlay::tr("왼쪽");
    case Edge::Right: return TabDropOverlay::tr("오른쪽");
    }
    return {};
}

// 십자 단추를 먼저 검사하고 바깥쪽 1/5에서는 가장 가까운 변을 택한다.
std::optional<Edge> SideAt(const QRect& Area, QPoint Cursor)
{
    const auto Center = Area.center();
    if (Button(Center).contains(Cursor)) return {};
    for (auto Side : {Edge::Left, Edge::Top, Edge::Right, Edge::Bottom})
        if (Button(Center + Offset(Side)).contains(Cursor)) return Side;
    const int X = qMin(Cursor.x() - Area.left(), Area.right() - Cursor.x());
    const int Y = qMin(Cursor.y() - Area.top(), Area.bottom() - Cursor.y());
    if (X * 5 >= Area.width() && Y * 5 >= Area.height()) return {};
    if (X * Area.height() < Y * Area.width()) return Cursor.x() < Center.x() ? Edge::Left : Edge::Right;
    return Cursor.y() < Center.y() ? Edge::Top : Edge::Bottom;
}
}

void TabDropInput::ReadStrip(const QWidget* View, const fm::ui::PanelTabStrip* Strip, QPoint Cursor)
{
    strip_ = {};
    insertion_ = lineX_ = -1;
    const auto* Tabs = Strip->tabBar();
    tabs_ = Tabs->count();
    if (!Strip->isVisibleTo(View)) return;
    strip_ = QRect(Strip->mapTo(View, QPoint()), Strip->size());
    if (!strip_.contains(Cursor)) return;
    insertion_ = Strip->insertionIndexAt(Cursor - strip_.topLeft());
    const bool End = insertion_ == tabs_;
    const auto Tab = Tabs->tabRect(End ? tabs_ - 1 : insertion_);
    const int At = End ? Tab.right() + 1 : Tab.left();
    // PanelTabStrip::setInsertionMark와 같은 탭 사이 틈이다. 스크롤된 탭의 선은 줄 안에 남긴다.
    lineX_ = strip_.left() + Tabs->x() + qBound(-2, At - 2, Tabs->width() - 1);
}

TabDrop TabDropAt(const PanelLayout& Layout, const PanelLayout::Placement& Placed, QPoint Cursor, const TabDropInput& Input)
{
    TabDrop Result;
    for (const auto& Id : Layout.Ids()) {
        const auto Area = Placed.panels_.value(Id);
        if (!Area.contains(Cursor)) continue;
        Result.panel_ = Id;
        Result.panelRect_ = Area;
        break;
    }
    const auto Reject = [&](const QString& Reason) {
        Result.hint_ = Reason;
        return Result;
    };
    if (Result.panel_.isEmpty()) return Reject(TabDropOverlay::tr("패널 안에 놓으세요."));
    if (Input.quick_) return Reject(TabDropOverlay::tr("빠른 보기는 혼자 옮기지 못합니다. F3으로 따로 여세요."));
    if (Input.copy_ && Input.unsaved_) return Reject(TabDropOverlay::tr("저장하지 않은 문서는 복사할 수 없습니다. 저장한 뒤 다시 여세요."));
    const auto Area = Result.panelRect_;
    const int Gap = qMax(0, Input.handleWidth_);
    const int Width = (Area.width() - Gap) / 2, Height = (Area.height() - Gap) / 2;
    const bool Limit = Layout.Count() >= PanelLayout::MaxPanels;
    const bool Strip = Input.strip_.contains(Cursor);
    if (!Strip && !Limit && Placed.fits_ && Area.width() >= PanelLayout::SplitWidth && Area.height() >= PanelLayout::SplitHeight) {
        if (Width >= PanelLayout::SplitWidth) Result.edges_ << Edge::Left << Edge::Right;
        if (Height >= PanelLayout::SplitHeight) Result.edges_ << Edge::Top << Edge::Bottom;
    }
    const auto Name = Input.name_.isEmpty() ? Layout.PlaceName(Result.panel_) : Input.name_;
    if (const auto Side = SideAt(Area, Cursor); !Strip && Side) {
        if (Limit) return Reject(TabDropOverlay::tr("패널은 여섯 개까지 둘 수 있습니다."));
        if (!Result.edges_.contains(*Side))
            return Reject(TabDropOverlay::tr("나눈 뒤 너비가 %1, 높이가 %2 이상이어야 합니다.").arg(PanelLayout::SplitWidth).arg(PanelLayout::SplitHeight));
        Result.kind_ = TabDrop::Kind::Split;
        Result.edge_ = *Side;
        Result.mark_ = Area;
        if (Beside(*Side)) Result.mark_.setWidth(Width);
        else Result.mark_.setHeight(Height);
        if (*Side == Edge::Right) Result.mark_.moveRight(Area.right());
        if (*Side == Edge::Bottom) Result.mark_.moveBottom(Area.bottom());
        Result.hint_ = TabDropOverlay::tr("‘%1’ %2에 새 패널로 열기").arg(Name, Direction(*Side));
    } else {
        // 가득 찬 패널도 자기 안에서 순서를 바꾸거나 가장자리를 나눌 수 있다.
        if (Input.tabs_ >= 64 && (Input.copy_ || Input.source_ != Result.panel_))
            return Reject(TabDropOverlay::tr("받는 패널의 탭이 64개입니다. 다른 패널에 놓으세요."));
        Result.kind_ = Strip ? TabDrop::Kind::Insert : TabDrop::Kind::Append;
        Result.insertion_ = Strip && Input.insertion_ >= 0 ? qMin(Input.insertion_, Input.tabs_) : Input.tabs_;
        Result.mark_ = Strip ? QRect(Input.lineX_ < 0 ? Cursor.x() : Input.lineX_, Input.strip_.top() + 2, 3, Input.strip_.height() - 4) : Area;
        Result.hint_ = Strip ? TabDropOverlay::tr("‘%1’에 끼우기").arg(Name) : TabDropOverlay::tr("‘%1’ 맨 뒤에 추가").arg(Name);
    }
    if (Input.copy_) Result.hint_ += TabDropOverlay::tr(" · 복사");
    else if (!Input.unsaved_) Result.hint_ += TabDropOverlay::tr(" · Ctrl을 누르면 복사");
    return Result;
}

TabDropOverlay::TabDropOverlay(QWidget* Parent)
    : QWidget(Parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus)
{
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_TranslucentBackground);
    setAccessibleName(tr("탭을 놓을 곳"));
}

void TabDropOverlay::ShowDrop(const QWidget* View, const TabDrop& Drop, QPoint Cursor, const TabEntry& Tab)
{
    drop_ = Drop;
    cursor_ = Cursor;
    tab_ = Tab;
    setAccessibleDescription(Drop.hint_);
    setGeometry(QRect(View->mapToGlobal(QPoint()), View->size()));
    show();
    update();
}

void TabDropOverlay::paintEvent(QPaintEvent*)
{
    const auto& Colors = fm::style::themeColorsFor(this);
    QPainter Painter(this);
    Painter.setRenderHint(QPainter::Antialiasing);
    const auto Accent = Colors[Token::Accent];
    if (drop_.kind_ == TabDrop::Kind::Insert) Painter.fillRect(drop_.mark_, Accent);
    else if (drop_.Allowed()) {
        auto Fill = Accent;
        Fill.setAlphaF(.18);
        Painter.setBrush(Fill);
        Painter.setPen(QPen(Accent, 2));
        Painter.drawRoundedRect(drop_.mark_.adjusted(1, 1, -1, -1), 4, 4);
        const auto Center = drop_.panelRect_.center();
        const auto PaintButton = [&](QPoint At, bool On, std::optional<Edge> Side) {
            const auto Box = Button(At);
            Painter.setBrush(Colors[On ? Token::Accent : Token::Surface]);
            Painter.setPen(Colors[On ? Token::Accent : Token::BtnLine]);
            Painter.drawRoundedRect(Box, 6, 6);
            const auto Ink = Colors[On ? Token::OnAccent : Token::Fg2];
            Painter.save();
            Painter.translate(At);
            if (!Side || *Side == Edge::Top) Painter.scale(1, -1);
            else if (*Side == Edge::Left) Painter.scale(-1, 1);
            PaintMark(&Painter, Side && Beside(*Side) ? Mark::SplitRight : Mark::SplitDown, {-10, -10, 20, 20}, Ink, this);
            Painter.restore();
        };
        PaintButton(Center, drop_.kind_ == TabDrop::Kind::Append, {});
        for (const auto Side : drop_.edges_) PaintButton(Center + Offset(Side), drop_.kind_ == TabDrop::Kind::Split && drop_.edge_ == Side, Side);
    }
    const auto Title = fm::style::pixelFont(font(), 15, QFont::DemiBold);
    const auto Small = fm::style::pixelFont(font(), 12);
    const int Ghost = qMin(qMin(280, width()), QFontMetrics(Title).horizontalAdvance(tab_.title_) + 58);
    const int Tip = qMin(width(), QFontMetrics(Small).horizontalAdvance(drop_.hint_) + 18);
    const int X = qMax(0, qMin(cursor_.x() + 22, width() - qMax(Ghost, Tip)));
    const int Y = cursor_.y() + 86 <= height() ? cursor_.y() + 20 : qMax(0, cursor_.y() - 80);
    Painter.translate(X, Y);
    Painter.setBrush(Colors[Token::Surface]);
    Painter.setPen(Accent);
    Painter.drawRoundedRect(QRect(0, 0, Ghost - 1, 32), 4, 4);
    Painter.fillRect(3, 0, Ghost - 6, 2, Accent);
    if (tab_.icon_.isNull()) PaintMark(&Painter, Mark::Folder, {17, 8, 16, 16}, Colors[Token::Fg], this);
    else tab_.icon_.paint(&Painter, QRect(17, 8, 16, 16));
    Painter.setFont(Title);
    Painter.setPen(Colors[Token::Fg]);
    Painter.drawText(QRect(41, 0, Ghost - 48, 32), Qt::AlignVCenter, Painter.fontMetrics().elidedText(tab_.title_, Qt::ElideRight, Ghost - 48));
    Painter.setPen(Colors[Token::Line]);
    Painter.drawRoundedRect(QRect(0, 40, Tip - 1, 25), 4, 4);
    Painter.setPen(Colors[drop_.Allowed() ? Token::Fg : Token::Danger]);
    Painter.setFont(Small);
    Painter.drawText(QRect(9, 40, Tip - 18, 26), Qt::AlignVCenter, Painter.fontMetrics().elidedText(drop_.hint_, Qt::ElideRight, Tip - 18));
}
}
