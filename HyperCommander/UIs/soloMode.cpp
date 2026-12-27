#include "stdafx.h"
#include "soloMode.hpp"

/// 모듈

/// UIs
#include "cmpPanel.hpp"
#include "previewFullscreen.hpp"
#include "soloTabBar.hpp"
#include "Components/cmpEnvironmentDetailView.hpp"
#include "Components/cmpEnvironmentView.hpp"
#include "Components/cmpRegistryDetailView.hpp"
#include "Components/cmpRegistryView.hpp"
#include "Components/cmpSystemView.hpp"
#include "Components/cmpView.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/menuIcons.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/soloSettings.hpp"
#include "UniqueLibs/tag/tagDetailView.hpp"
#include "UniqueLibs/tag/tagView.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Menu.h>
#include <fmwidgets/PanelTabStrip.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QContextMenuEvent>
#include <QScopedValueRollback>
#include <QTabBar>
#include <QTimer>
#include <algorithm>

DECLARE_CMNLIBSV2_NAMESPACE

namespace
{
// 상세 화면이 따라가는 원본 화면과, 칸 너비를 기억할 이름.
struct DetailInfo
{
    const QWidget* source_ = nullptr;
    QString        key_;
};
DetailInfo DetailOf( const CViewT* View )
{
    if( const auto* System = qobject_cast<const CSystemDetailView*>( View ) )
        return { System->Source(), System->Source() && System->Source()->ViewKind() == CSystemView::Kind::Services ? "services" : "processes" };
    if( const auto* Registry = qobject_cast<const CRegistryDetailView*>( View ) ) return { Registry->Source(), "registry" };
    if( const auto* Environment = qobject_cast<const CEnvironmentDetailView*>( View ) ) return { Environment->Source(), "environment" };
    if( const auto* Tags = qobject_cast<const hc::tag::TagDetailView*>( View ) ) return { Tags->Source(), "tags" };
    return {};
}
const auto PreviewWidth = QStringLiteral( "preview" );

// 지금 지정된 키. Modified 면 Ctrl·Alt 를 함께 누르는 키만 찾는다. 그런 키는 미리 보기 안에서도 같은 일을 한다.
// F11 처럼 혼자 누르는 키는 미리 보기 안에서 전체 화면 키가 된다.
QString KeyText( const QString& Id, bool Modified = false )
{
    for( const auto& Key : hc::ui::CommandKeys( TyStCommandMgr::GetInstance()->Retrieve(), Id ) )
        if( !Modified || Key[0].keyboardModifiers() != Qt::NoModifier ) return Key.toString( QKeySequence::NativeText );
    return {};
}
// 미리 보기 안에서 전체 화면으로 가는 키. 단독 전환 키가 혼자 누르는 키면 그것이다.
QString PreviewFullscreenKey()
{
    for( const auto& Key : hc::ui::CommandKeys( TyStCommandMgr::GetInstance()->Retrieve(), "hc.panel.toggleSolo" ) )
        if( Key[0].keyboardModifiers() == Qt::NoModifier ) return Key.toString( QKeySequence::NativeText );
    return KeyText( "hc.viewer.fullscreen" );
}
}

CSoloMode::CSoloMode( QMainWindow* Window, CPanelSplitter* Splitter, CmpPanel* Left, CmpPanel* Right )
    : QObject( Window ), window_( Window ), splitter_( Splitter ), panels_{ Left, Right }
{
    setObjectName( "hc.soloMode" );
    fullscreen_ = new CPreviewFullscreen( Window, panels_ );
    connect( fullscreen_, &CPreviewFullscreen::activeChanged, this, [this] {
        Relayout();
        syncPreviews();
        emit changed();
    } );
    connect( splitter_, &QSplitter::splitterMoved, this, [this] { rememberDetailWidth(); } );
    connect( splitter_, &CPanelSplitter::sigHandleDoubleClicked, this, [this] {
        if( plan_.shape_ != Shape::Detail ) return;
        widths_.remove( plan_.width_ );
        const auto Applied = plan_;
        apply( Applied );
    } );
    for( const int Index : { 0, 1 } ) buildTabBar( Index );
    connect( this, &CSoloMode::changed, this, &CSoloMode::syncTabBars );
    connect( TyStCommandMgr::GetInstance(), &CCommandMgr::ShortcutsChanged, this, &CSoloMode::syncTabBars );
    syncTabBars();
}

void CSoloMode::buildTabBar( int Index )
{
    auto* Strip = panel( Index )->findChild<fm::ui::PanelTabStrip*>( "hc.panelTabs" );
    if( !Strip ) return;
    auto* Bar = bars_[Index] = new CSoloTabBar;
    Strip->setTrailingWidget( Bar );
    // 두 패널은 자리를 바꿀 수 있다. 순번은 부를 때 다시 구한다.
    auto* Panel = panel( Index );
    connect( Bar, &CSoloTabBar::wideRequested, this, [this, Panel] { ShowOnly( indexOf( Panel ) ); } );
    connect( Bar, &CSoloTabBar::bothRequested, this, &CSoloMode::ShowBoth );
    connect( Bar, &CSoloTabBar::swapRequested, this, &CSoloMode::switchRequested );
    connect( Bar, &CSoloTabBar::fullscreenRequested, this, &CSoloMode::ToggleFullscreen );
    connect( Bar, &CSoloTabBar::fileDrag, this, [this, Panel]( QEvent* Event, QWidget* At ) { panel( 1 - indexOf( Panel ) )->FileDragEvent( Event, At ); } );
    connect( Panel, &CmpPanel::sig_NotifyCurrentDirectory, this, &CSoloMode::syncTabBars );
    connect( Panel, &CmpPanel::sigFileRevealed, this, [this, Panel] { if( IsHidden( Panel ) ) emit panelRequested( indexOf( Panel ) ); } );
    connect( Strip->tabBar(), &QTabBar::tabBarDoubleClicked, this, [this, Panel]( int Tab ) {
        if( Tab < 0 || !hc::solo::CurrentSettings().tabDoubleClick_ ) return;
        if( active_ ) ShowBoth(); else ShowOnly( indexOf( Panel ) );
    } );
    Strip->tabBar()->setContextMenuPolicy( Qt::CustomContextMenu );
    connect( Strip->tabBar(), &QWidget::customContextMenuRequested, this, [this, Panel, Tabs = Strip->tabBar()]( const QPoint& At ) {
        if( Tabs->tabAt( At ) < 0 ) return;
        auto* Menu = new fm::ui::Menu( Tabs );
        Menu->setObjectName( "hc.tabMenu" );
        Menu->setAttribute( Qt::WA_DeleteOnClose );
        fillTabMenu( Menu, indexOf( Panel ) );
        Menu->popup( Tabs->mapToGlobal( At ) );
    } );
}

void CSoloMode::fillTabMenu( QMenu* Menu, int Index )
{
    const auto Add = [&]( const QString& Text, const QString& Key, const char* Icon, auto Run ) {
        auto* Action = Menu->addAction( Key.isEmpty() ? Text : Text + '\t' + Key );
        hc::ui::SetMenuIcon( Action, Icon );
        connect( Action, &QAction::triggered, this, Run );
    };
    const auto Key = KeyText( "hc.panel.toggleSolo" );
    if( active_ ) Add( tr( "양쪽 보기" ), Key, "twopanel", [this] { ShowBoth(); } );
    else Add( tr( "이 패널만 보기" ), Key, "solo", [this, Index] { ShowOnly( Index ); } );
    Add( tr( "반대 패널만 보기" ), {}, "", [this, Index] { ShowOnly( 1 - Index ); } );
    if( const auto* Quick = qobject_cast<CQuickView*>( view( panel( Index ) ) ); Quick && Quick->OptionsMenu() )
    {
        Menu->addSeparator();
        Menu->addAction( tr( "보기 방식" ) )->setMenu( Quick->OptionsMenu() );
    }
}

bool CSoloMode::previewOpen() const
{
    return qobject_cast<CQuickView*>( view( panels_[0] ) ) || qobject_cast<CQuickView*>( view( panels_[1] ) );
}

void CSoloMode::syncTabBars()
{
    for( const int Index : { 0, 1 } )
    {
        auto* Bar = bars_[Index];
        if( !Bar ) continue;
        CSoloTabBar::Look Look;
        const auto* Quick = qobject_cast<CQuickView*>( view( panel( Index ) ) );
        if( plan_.shape_ == Shape::Both )
        {
            // 미리 보기 옆의 목록에는 단추를 두지 않는다. 미리 보기 쪽의 전체 화면 단추 하나로 충분하다.
            Look.fullscreen_ = Quick;
            Look.fullscreenKey_ = KeyText( "hc.viewer.fullscreen" );
            Look.wide_ = !previewOpen();
            Look.wideKey_ = KeyText( "hc.panel.toggleSolo" );
        }
        else if( plan_.shape_ == Shape::Preview )
        {
            Look.fullscreen_ = Look.both_ = Index == plan_.side_;
            Look.fullscreenKey_ = PreviewFullscreenKey();
            Look.bothKey_ = KeyText( "hc.panel.toggleSolo", true );
        }
        else if( Index == plan_.main_ )
        {
            Look.swap_ = Look.both_ = true;
            Look.hiddenRight_ = Index == 0;
            Look.hiddenPath_ = panel( 1 - Index )->PlaceText();
            Look.swapKey_ = KeyText( panel( Index )->Terminal() ? "hc.terminal.toggle" : "hc.panel.switch" );
            Look.bothKey_ = panel( Index )->Terminal() ? KeyText( "hc.panel.toggleSolo", true ) : KeyText( "hc.panel.toggleSolo" );
        }
        else if( Quick )
        {
            Look.fullscreen_ = true;
            Look.fullscreenKey_ = KeyText( "hc.viewer.fullscreen" );
        }
        if( Quick && Quick->HasVideo() && !Quick->CanFullscreen() ) Look.fullscreen_ = false;
        Bar->SetLook( Look );
    }
}

void CSoloMode::SetHiddenProgress( const CmpPanel* Target, std::optional<double> Value )
{
    for( const int Index : { 0, 1 } )
        if( bars_[Index] ) bars_[Index]->SetProgress( panel( 1 - Index ) == Target ? Value : std::nullopt );
}

bool CSoloMode::ParkDetail()
{
    if( plan_.shape_ != Shape::Detail || plan_.width_ == PreviewWidth || current_ != plan_.main_ ) return true;
    auto*     Side = panel( plan_.side_ );
    const int Main = plan_.main_;
    QPointer<QWidget> Source = view( panel( Main ) );
    if( !Side->CloseQuickView( Side->CurrentTabIndex() ) ) return false;
    parked_ = Source;
    parkedMain_ = Main;
    return true;
}

CViewT* CSoloMode::view( const CmpPanel* Panel )
{
    return Panel ? Panel->GetFocusView( Panel->CurrentTabIndex() ) : nullptr;
}

// '열 때 바로 단독 모드로' 설정에서 이 화면을 부르는 이름.
QString CSoloMode::target( const CmpPanel* Panel )
{
    auto* View = view( Panel );
    if( !View ) return {};
    if( qobject_cast<CQuickView*>( View ) ) return "quickView";
    if( View->GetViewMode() == CViewT::VM_TERMINAL ) return "terminal";
    if( Panel->IsToolTab() || View->GetViewMode() == CViewT::VM_DETAIL ) return {};
    if( Panel->TagEditor() ) return "tags";
    return Panel->HasSystemToolView() ? "systemTools" : QString{};
}

CmpPanel* CSoloMode::HiddenPanel() const
{
    return plan_.shape_ == Shape::List ? panel( 1 - plan_.main_ ) : nullptr;
}

CSoloMode::Plan CSoloMode::wanted() const
{
    // 전체 화면은 양쪽 보기에서도 미리 보기 하나만 보인다.
    if( fullscreen_->Active() )
        if( const int Side = fullscreen_->PreviewPanel(); Side >= 0 ) return { Shape::Preview, 1 - Side, Side, {} };
    if( !active_ ) return {};
    // 미리 보기나 상세에 들어가 있으면 그 원본 목록이 있는 패널이 기준이다.
    for( const int Side : { 1 - current_, current_ } )
    {
        const int Main = 1 - Side;
        auto* Shown = view( panel( Side ) );
        auto* List = view( panel( Main ) );
        if( !Shown || !List || panel( Side )->IsToolTab() ) continue;
        if( qobject_cast<CQuickView*>( Shown ) )
        {
            // 원본 패널이 파일 목록이 아니면 미리 보기는 그 화면과 상관이 없다.
            if( List->GetViewMode() != CViewT::VM_GRID ) continue;
            if( hc::solo::CurrentSettings().previewBeside_ ) return { Shape::Detail, Main, Side, PreviewWidth };
            return { Shape::Preview, Main, Side, {} };
        }
        if( const auto Info = DetailOf( Shown ); Info.source_ && Info.source_ == List ) return { Shape::Detail, Main, Side, Info.key_ };
    }
    return { Shape::List, current_, -1, {} };
}

void CSoloMode::captureBoth()
{
    bothState_ = splitter_->saveState();
    bothSizes_ = splitter_->sizes();
}

void CSoloMode::rememberDetailWidth()
{
    if( plan_.shape_ == Shape::Detail && !applying_ && splitter_->DetailWidth() > 0 ) widths_[plan_.width_] = splitter_->DetailWidth();
}

void CSoloMode::Relayout()
{
    if( applying_ ) { again_ = true; return; }
    for( int Turn = 0; Turn < 4; ++Turn )
    {
        again_ = false;
        if( const auto Next = wanted(); !( Next == plan_ ) ) apply( Next );
        if( !again_ ) break;
    }
}

void CSoloMode::apply( const Plan& Next )
{
    const QScopedValueRollback Applying( applying_, true );
    if( plan_.shape_ == Shape::Both && Next.shape_ != Shape::Both ) captureBoth();
    auto* Main = panel( Next.main_ );
    auto* Side = panel( 1 - Next.main_ );
    // 숨길 패널에 있던 포커스는 숨기기 전에 옮긴다. 숨기면서 Qt 가 고르는 다음 위젯은 명령 줄일 수 있다.
    const auto Release = [&]( CmpPanel* Hidden, CmpPanel* Shown ) {
        auto* Focus = QApplication::focusWidget();
        if( Focus && ( Focus == Hidden || Hidden->isAncestorOf( Focus ) ) ) Shown->SetFocusView( Shown->CurrentTabIndex() );
    };
    if( Next.shape_ != Shape::Detail ) splitter_->SetDetail( nullptr, 0, 0, 0 );
    if( Next.shape_ == Shape::List )
    {
        Main->show();
        Release( Side, Main );
        Side->hide();
        splitter_->Cover( nullptr );
        // 손잡이는 다음 LayoutRequest 에야 숨는다. 지금 맞추지 않으면 손잡이 너비만큼 비었다가 넓어진다.
        splitter_->refresh();
        splitter_->setSizes( { 1, 1 } );
    }
    else if( Next.shape_ == Shape::Preview )
    {
        // 순서: 목록을 옮기기 전에 미리 보기가 먼저 보여야 빈 화면이 스치지 않는다.
        Side->show();
        Main->show();
        splitter_->refresh();
        splitter_->Cover( Main );
    }
    else
    {
        splitter_->Cover( nullptr );
        Main->show();
        Side->show();
        splitter_->refresh();
        if( Next.shape_ == Shape::Detail )
        {
            const int Half = qMax( hc::defaults::SoloDetailWidth, splitter_->width() / 2 );
            splitter_->SetDetail( Side, widths_.value( Next.width_, Next.width_ == PreviewWidth ? Half : hc::defaults::SoloDetailWidth ),
                hc::defaults::SoloDetailMinimum, hc::defaults::SoloListMinimum );
        }
        else
        {
            if( splitter_->indexOf( panels_[0] ) != 0 ) { splitter_->insertWidget( 0, panels_[0] ); splitter_->refresh(); }
            splitter_->setSizes( bothSizes_.size() == 2 && bothSizes_[0] + bothSizes_[1] > 0 ? bothSizes_ : QList<int>{ 1, 1 } );
        }
    }
    Main->SetPaused( false );
    Side->SetPaused( Next.shape_ == Shape::List );
    syncColumns( Next );
    const bool Pane = Next.shape_ == Shape::Detail && Next.width_ != PreviewWidth;
    for( const int Index : { 0, 1 } ) panel( Index )->SetDetailPane( Pane && Index == Next.side_ );
    plan_ = Next;
    syncPreviews();
    emit changed();
}

void CSoloMode::ReloadSettings()
{
    Relayout();
    syncColumns( plan_ );
}

void CSoloMode::syncColumns( const Plan& Next )
{
    const bool Wide = active_ && hc::solo::CurrentSettings().wideColumns_;
    if( Next.shape_ == Shape::List ) panel( Next.main_ )->SetWideColumns( Wide );
    // 단독 모드의 미리 보기는 목록을 덮을 뿐이다. 닫으면 다시 보일 목록이라 열을 그대로 둔다.
    else if( Next.shape_ != Shape::Preview || !active_ )
        for( auto* Panel : panels_ ) Panel->SetWideColumns( false );
}

void CSoloMode::syncPreviews()
{
    for( auto* Panel : panels_ )
    {
        auto* Quick = qobject_cast<CQuickView*>( view( Panel ) );
        if( Quick ) Quick->SetSolo( plan_.shape_ == Shape::Preview );
        Panel->SetAlone( Quick && plan_.shape_ == Shape::Preview );
        Panel->SetBare( fullscreen_->Active() );
    }
}

void CSoloMode::setActive( bool Active )
{
    automatic_.clear();
    parked_.clear();
    if( active_ == Active ) return;
    active_ = Active;
    Relayout();
    // 배치가 그대로여도(예: 저장한 상태를 읽을 때) 단추와 메뉴는 새 상태를 보여야 한다.
    emit changed();
}

void CSoloMode::Toggle()
{
    // 전체 화면에서는 이 키 하나로 양쪽 보기까지 되돌아간다.
    const bool Leaving = fullscreen_->Active();
    if( Leaving ) fullscreen_->Leave();
    setActive( !Leaving && !active_ );
}

void CSoloMode::ShowBoth()
{
    fullscreen_->Leave();
    setActive( false );
}

void CSoloMode::PressKey( bool Modified )
{
    if( Modified ) { Toggle(); return; }
    if( fullscreen_->Active() ) { fullscreen_->Leave(); return; }
    // 미리 보기를 보고 있을 때만 전체 화면이다. 양쪽 보기의 목록에서는 목록을 넓힌다.
    const auto* View = fullscreen_->Preview();
    const bool  Watching = View && ( View->HasKeyboard() || plan_.shape_ == Shape::Preview );
    if( Watching && View->HasVideo() ) { ToggleFullscreen(); return; }
    if( !Watching || !fullscreen_->Enter() ) Toggle();
}

void CSoloMode::ToggleFullscreen()
{
    if( auto* View = fullscreen_->Preview(); View && View->HasVideo() )
    {
        View->ToggleVideoFullscreen();
        return;
    }
    fullscreen_->Toggle();
}

QString CSoloMode::PreviewTitle() const
{
    if( plan_.shape_ != Shape::Preview ) return {};
    const auto* View = fullscreen_->Preview();
    return View ? View->Title() : QString{};
}

void CSoloMode::bindPreview( CQuickView* View )
{
    // 단추가 겹치지 않게, 미리 보기 안에서 온 요청은 언제나 미리 보기를 보고 있는 것으로 친다.
    connect( View, &CQuickView::SoloKeyPressed, this, &CSoloMode::PressKey );
    connect( View, &CQuickView::ShowBothRequested, this, &CSoloMode::ShowBoth );
    connect( View, &CQuickView::FullscreenKeyPressed, this, &CSoloMode::ToggleFullscreen );
    connect( View, &CQuickView::FullscreenRequested, this, [this]( bool Enter ) {
        if( !Enter || fullscreen_->Active() ) fullscreen_->Leave();
        else if( !fullscreen_->Enter() ) Toggle();
    } );
    connect( View, &CQuickView::StepRequested, this, &CSoloMode::stepRequested );
    connect( View, &CQuickView::Changed, this, &CSoloMode::changed );
}

void CSoloMode::ShowOnly( int Index )
{
    const int Before = current_;
    fullscreen_->Leave();
    if( Index != Before ) emit panelRequested( Index );
    setActive( true );
}

bool CSoloMode::CanExchange() const { return !active_ && !fullscreen_->Active() && plan_.shape_ == Shape::Both; }

void CSoloMode::ExchangePanels()
{
    std::swap( panels_[0], panels_[1] );
    std::swap( bars_[0], bars_[1] );
    seen_[0].swap( seen_[1] );
    fullscreen_->ExchangePanels();
    current_ = 1 - current_;
    parkedMain_ = 1 - parkedMain_;
    auto Sizes = splitter_->sizes();
    std::reverse( Sizes.begin(), Sizes.end() );
    splitter_->insertWidget( 0, panels_[0] );
    splitter_->refresh();
    splitter_->setSizes( Sizes );
    emit changed();
}

void CSoloMode::SetCurrentPanel( int Index )
{
    current_ = Index == 1 ? 1 : 0;
    Relayout();
    if( !active_ || !parked_ || current_ != parkedMain_ ) return;
    // 포커스를 옮기는 도중일 수 있다. 옮기기가 끝난 뒤에 상세를 연다.
    QTimer::singleShot( 0, this, [this] {
        if( !parked_ || !active_ || current_ != parkedMain_ ) return;
        QPointer<QWidget> Source = parked_;
        parked_.clear();
        if( Source && Source == view( panel( current_ ) ) ) emit detailRequested( Source );
    } );
}

void CSoloMode::ContentChanged( CmpPanel* Panel )
{
    const int Index = indexOf( Panel );
    auto* View = view( Panel );
    const bool Fresh = seen_[Index] != View;
    seen_[Index] = View;
    if( auto* Quick = qobject_cast<CQuickView*>( View ); Quick && Fresh ) bindPreview( Quick );
    fullscreen_->ContentChanged();
    // 자동으로 켠 단독 모드는 그 화면이 닫히거나 다른 탭 뒤로 가면 끝난다.
    if( automatic_ && automatic_ != view( panels_[0] ) && automatic_ != view( panels_[1] ) )
    {
        setActive( false );
        return;
    }
    if( !active_ && Fresh && View && !Panel->IsRestoring() )
        if( const auto Name = target( Panel ); !Name.isEmpty() && hc::solo::CurrentSettings().Opens( Name ) )
        {
            active_ = true;
            automatic_ = View;
            // 도구를 연 패널이 앞에 와야 한다. 미리 보기는 목록에 포커스를 남긴다.
            if( Name != "quickView" && Index != current_ ) emit panelRequested( Index );
            Relayout();
            emit changed();
            return;
        }
    Relayout();
    syncPreviews();
}

QByteArray CSoloMode::SplitterState() const
{
    return plan_.shape_ == Shape::Both || bothState_.isEmpty() ? splitter_->saveState() : bothState_;
}

QJsonObject CSoloMode::Capture() const
{
    QJsonObject Widths;
    for( auto It = widths_.cbegin(); It != widths_.cend(); ++It ) Widths[It.key()] = It.value();
    // 자동으로 켠 단독 모드는 그 화면과 함께 끝나는 상태라 저장하지 않는다.
    return { { "active", active_ && !automatic_ }, { "detailWidths", Widths } };
}

void CSoloMode::Restore( const QJsonObject& Saved )
{
    widths_.clear();
    const auto Widths = Saved.value( "detailWidths" ).toObject();
    for( auto It = Widths.begin(); It != Widths.end(); ++It )
        if( const int Width = It.value().toInt(); Width >= hc::defaults::SoloDetailMinimum && Width <= 10000 ) widths_[It.key()] = Width;
    setActive( Saved.value( "active" ).toBool() && hc::solo::CurrentSettings().rememberState_ );
}

CQuickView* CSoloMode::InsidePreview() const
{
    return active_ && plan_.shape_ == Shape::Preview && current_ == plan_.side_ && !fullscreen_->Active() ? fullscreen_->Preview() : nullptr;
}

QString CSoloMode::BothKeyText() { return KeyText( "hc.panel.toggleSolo", true ); }
QString CSoloMode::FullscreenKeyText() { return PreviewFullscreenKey(); }

QString CSoloMode::StatusText() const
{
    const auto Side = current_ ? tr( "오른쪽 패널" ) : tr( "왼쪽 패널" );
    if( !active_ ) return ( previewOpen() ? tr( "양쪽 보기 · %1 · 미리 보기 열림" ) : tr( "양쪽 보기 · %1" ) ).arg( Side );
    if( plan_.shape_ == Shape::Detail ) return ( plan_.width_ == PreviewWidth ? tr( "단독 모드 · %1 · 미리 보기 열림" ) : tr( "단독 모드 · %1 · 상세 열림" ) ).arg( Side );
    if( plan_.shape_ != Shape::Preview ) return tr( "단독 모드 · %1" ).arg( Side );
    auto Result = current_ == plan_.side_ ? tr( "단독 모드 · 키 입력: 문서 안" ) : tr( "단독 모드 · 미리 보기 · ↑↓로 파일 넘기기" );
    if( const auto Key = KeyText( "hc.viewer.returnFocus" ); current_ == plan_.side_ && !Key.isEmpty() ) Result += tr( " · %1 파일 패널로" ).arg( Key );
    if( const auto Key = KeyText( "hc.panel.switch" ); current_ != plan_.side_ && !Key.isEmpty() )
        if( const auto* View = fullscreen_->Preview(); View && !View->EnterHint().isEmpty() ) Result += QStringLiteral( " · " ) + View->EnterHint().arg( Key );
    if( const auto* View = fullscreen_->Preview(); View && View->HasVideo() && !View->CanFullscreen() ) return Result;
    if( const auto Key = PreviewFullscreenKey(); !Key.isEmpty() ) Result += tr( " · %1 전체 화면" ).arg( Key );
    return Result;
}
