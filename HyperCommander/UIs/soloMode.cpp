#include "stdafx.h"
#include "soloMode.hpp"

/// 모듈

/// UIs
#include "cmpPanel.hpp"
#include "cmpPanelGit.hpp"
#include "cmpPanelBooks.hpp"
#include "Components/documentPage.hpp"
#include "panelTree.hpp"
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

bool CSoloMode::Plan::operator==( const Plan& Other ) const
{
    return shape_ == Other.shape_ && main_ == Other.main_ && side_ == Other.side_ && width_ == Other.width_ && narrow_ == Other.narrow_;
}

CSoloMode::CSoloMode( QMainWindow* Window, CPanelSet* Set )
    : QObject( Window ), window_( Window ), set_( Set ), current_( Set->Active() )
{
    setObjectName( "hc.soloMode" );
    fullscreen_ = new CPreviewFullscreen( Window, Set );
    connect( fullscreen_, &CPreviewFullscreen::activeChanged, this, [this] {
        Relayout();
        syncPreviews();
        emit changed();
    } );
    auto* Tree = set_->Tree();
    connect( Tree, &CPanelTree::handleMoved, this, &CSoloMode::rememberDetailWidth );
    connect( Tree, &CPanelTree::handleDoubleClicked, this, [this] {
        if( plan_.shape_ != Shape::Detail ) return;
        widths_.remove( plan_.width_ );
        const auto Applied = plan_;
        apply( Applied );
    } );
    connect( Tree, &CPanelTree::fitsChanged, this, &CSoloMode::Relayout );
    // 숨길 패널에 있던 포커스는 숨기기 전에 옮긴다. 숨기면서 Qt 가 고르는 다음 위젯은 명령 줄일 수 있다.
    connect( Tree, &CPanelTree::aboutToHide, this, [this]( QWidget* Hidden ) {
        auto* Focus = QApplication::focusWidget();
        if( !Focus || !( Focus == Hidden || Hidden->isAncestorOf( Focus ) ) ) return;
        for( auto* Panel : { current_.data(), set_->Active(), set_->At( 0 ) } )
            if( Panel && Panel != Hidden && !Panel->isHidden() ) { Panel->SetFocusView( Panel->CurrentTabIndex() ); return; }
    } );
    connect( this, &CSoloMode::changed, this, &CSoloMode::syncTabBars );
    connect( TyStCommandMgr::GetInstance(), &CCommandMgr::ShortcutsChanged, this, &CSoloMode::syncTabBars );
}

void CSoloMode::SetWindow( QMainWindow* Window )
{
    window_ = Window;
    fullscreen_->SetWindow( Window );
    fullscreen_->setParent( this );
}

void CSoloMode::Bind( CmpPanel* Panel )
{
    if( bound_.contains( Panel ) ) return;
    auto& Item = bound_[Panel];
    connect( Panel, &CmpPanel::sigContentChanged, this, [this, Panel] { ContentChanged( Panel ); } );
    auto* Strip = Panel->findChild<fm::ui::PanelTabStrip*>( "hc.panelTabs" );
    if( !Strip ) return;
    auto* Bar = new CSoloTabBar;
    Item.bar_ = Bar;
    Strip->setTrailingWidget( Bar );
    connect( Bar, &CSoloTabBar::wideRequested, this, [this, Panel] { ShowOnly( Panel ); } );
    connect( Bar, &CSoloTabBar::bothRequested, this, &CSoloMode::ShowBoth );
    connect( Bar, &CSoloTabBar::swapRequested, this, &CSoloMode::switchRequested );
    connect( Bar, &CSoloTabBar::fullscreenRequested, this, &CSoloMode::ToggleFullscreen );
    connect( Bar, &CSoloTabBar::fileDrag, this, [this, Panel]( QEvent* Event, QWidget* At ) { if( auto* Into = other( Panel ) ) Into->FileDragEvent( Event, At ); } );
    connect( Panel, &CmpPanel::sig_NotifyCurrentDirectory, this, &CSoloMode::syncTabBars );
    connect( Panel, &CmpPanel::sigFileRevealed, this, [this, Panel] { if( IsHidden( Panel ) ) emit panelRequested( Panel ); } );
    syncTabBars();
}

void CSoloMode::Release( CmpPanel* Panel )
{
    bound_.remove( Panel );
    if( current_ == Panel ) current_ = set_->Active();
    if( parkedMain_ == Panel ) parked_.clear();
}

void CSoloMode::PanelsChanged()
{
    // 패널이 하나 남으면 단독 모드가 할 일이 없다. 임시 칸의 미리 보기가 스스로 켠 것은 그 화면과 함께 끝난다.
    if( active_ && !automatic_ && set_->Count() < 2 ) { setActive( false ); return; }
    Relayout();
    syncPaused( plan_ );
    emit changed();
}

void CSoloMode::SetAway( bool On )
{
    if( std::exchange( away_, On ) != On ) syncPaused( plan_ );
}

void CSoloMode::syncPaused( const Plan& Next )
{
    for( auto* Panel : set_->Shown() ) Panel->SetPaused( away_ || ( Next.shape_ != Shape::Both && Panel != Next.main_ && Panel != Next.side_ ) );
}

CmpPanel* CSoloMode::other( const CmpPanel* Panel ) const
{
    auto* Next = set_->Target( Panel );
    return Next || Panel == set_->Temporary() ? Next : set_->Temporary();
}

bool CSoloMode::previewOpen() const
{
    return std::ranges::any_of( set_->Shown(), []( const CmpPanel* Panel ) { return qobject_cast<CQuickView*>( view( Panel ) ) != nullptr; } );
}

void CSoloMode::syncTabBars()
{
    const auto Shown = set_->Shown();
    const bool Several = Shown.size() > 2;
    for( auto* Panel : Shown )
    {
        auto* Bar = bound_.value( Panel ).bar_.data();
        if( !Bar ) continue;
        CSoloTabBar::Look Look;
        const auto* Quick = qobject_cast<CQuickView*>( view( Panel ) );
        if( plan_.shape_ == Shape::Both )
        {
            // 미리 보기 옆의 목록에는 단추를 두지 않는다. 미리 보기 쪽의 전체 화면 단추 하나로 충분하다.
            Look.fullscreen_ = Quick;
            Look.fullscreenKey_ = KeyText( "hc.viewer.fullscreen" );
            Look.wide_ = !previewOpen() && set_->Count() > 1 &&
                !(BookPanel::Active(Panel) && BookPanel::Active(other(Panel)));
            Look.wideKey_ = KeyText( "hc.panel.toggleSolo" );
        }
        else if( plan_.shape_ == Shape::Preview )
        {
            Look.fullscreen_ = Panel == plan_.side_;
            Look.both_ = Look.fullscreen_ && !plan_.narrow_;
            Look.fullscreenKey_ = PreviewFullscreenKey();
            Look.bothKey_ = KeyText( "hc.panel.toggleSolo", true );
        }
        else if( Panel == plan_.main_ && !(BookPanel::Current(Panel) && BookPanel::Current(Panel)->Wide()) )
        {
            const auto* Next = other( Panel );
            Look.swap_ = Next && Next != set_->Temporary();
            Look.both_ = true;
            Look.hiddenRight_ = set_->IndexOf( Panel ) < set_->IndexOf( Next );
            // 셋 이상이면 복사가 받는 폴더를 보인다. 터미널이나 미리 보기가 그 폴더를 덮고 있을 수 있다.
            Look.hiddenPath_ = !Next ? QString{} : set_->Count() > 2 ? Next->TargetText() : Next->PlaceText();
            if (const auto* Books = BookPanel::Current(Next)) Look.hiddenPath_ = BookPanel::Label(Books->Kind());
            else if (Next && Next->Document() && !Next->Document()->bookTitle_.isEmpty()) Look.hiddenPath_ = Next->Document()->bookTitle_;
            Look.swapKey_ = KeyText( Panel->Terminal() ? "hc.terminal.toggle" : "hc.panel.switch" );
            // 터미널과 서적 화면에서는 F11을 다른 일에 쓴다.
            Look.bothKey_ = KeyText( "hc.panel.toggleSolo", Panel->Terminal() || BookPanel::Active( Panel ) );
        }
        else if( Quick )
        {
            Look.fullscreen_ = true;
            Look.fullscreenKey_ = KeyText( "hc.viewer.fullscreen" );
        }
        // 미리 보기가 덮은 목록도 보이지 않는 패널이다.
        if( Several && plan_.shape_ != Shape::Both ) Look.hidden_ = int( Shown.size() ) - ( plan_.shape_ == Shape::Detail ? 2 : 1 );
        Look.narrow_ = plan_.narrow_;
        if( Quick && Quick->HasVideo() && !Quick->CanFullscreen() ) Look.fullscreen_ = false;
        Bar->SetLook( Look );
    }
}

void CSoloMode::SetHiddenProgress( const CmpPanel* Target, std::optional<double> Value )
{
    for( auto It = bound_.cbegin(); It != bound_.cend(); ++It )
        if( It->bar_ ) It->bar_->SetProgress( Target && It.key() != Target ? Value : std::nullopt );
}

bool CSoloMode::ParkDetail()
{
    if( plan_.shape_ != Shape::Detail || plan_.width_ == PreviewWidth || current_ != plan_.main_ || !plan_.side_ ) return true;
    const QPointer<CmpPanel> Side = plan_.side_, Main = plan_.main_;
    QPointer<QWidget> Source = view( Main );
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

QList<CmpPanel*> CSoloMode::Hidden() const
{
    QList<CmpPanel*> Result;
    if( plan_.shape_ != Shape::Both )
        for( auto* Panel : set_->Shown() ) if( Panel != plan_.main_ && Panel != plan_.side_ ) Result.append( Panel );
    return Result;
}

CmpPanel* CSoloMode::HiddenPanel() const
{
    const auto List = Hidden();
    auto*      Next = plan_.main_ ? other( plan_.main_ ) : nullptr;
    if( List.contains( Next ) ) return Next;
    return set_->Count() > 2 ? nullptr : List.value( 0 );
}

const QWidget* CSoloMode::DetailSource( const CViewT* View ) { return DetailOf( View ).source_; }

bool CSoloMode::IsHidden( const CmpPanel* Panel ) const
{
    return Panel && plan_.shape_ != Shape::Both && Panel != plan_.main_ && Panel != plan_.side_;
}

CmpPanel* CSoloMode::sourceOf( const CmpPanel* Side ) const
{
    const auto Shown = set_->Shown();
    // 둘이면 짝은 언제나 다른 쪽이다.
    if( Shown.size() == 2 ) return Shown[Shown[0] == Side ? 1 : 0];
    if( const auto Info = DetailOf( view( Side ) ); Info.source_ ) return set_->PanelOf( Info.source_ );
    for( auto* Panel : Shown ) if( Panel != Side && view( Side ) && Panel->Git() && Panel->Git()->Preview() == view( Side ) ) return Panel;
    auto& Quick = set_->Quick();
    return Quick.panel_ == Side ? Quick.source_.data() : nullptr;
}

CSoloMode::Plan CSoloMode::wanted() const
{
    // 전체 화면은 모두 보는 화면에서도 미리 보기 하나만 보인다.
    if( fullscreen_->Active() )
        if( auto* Side = fullscreen_->PreviewPanel() )
        {
            auto* Main = sourceOf( Side );
            if( !Main && current_ != Side ) Main = current_;
            return { Shape::Preview, Main, Side, {} };
        }
    const bool Narrow = !active_ && !set_->Tree()->Fits();
    if( !active_ && !Narrow ) return {};
    // 미리 보기나 상세에 들어가 있으면 그 원본 목록이 있는 패널이 기준이다.
    auto Sides = set_->Shown();
    Sides.removeAll( current_ );
    Sides.append( current_ );
    for( auto* Side : Sides )
    {
        auto* Main = sourceOf( Side );
        if( !Main || Main == Side || ( Side != current_ && Main != current_ ) ) continue;
        auto* Shown = view( Side );
        auto* List = view( Main );
        if( !Shown || !List || Side->IsToolTab() ) continue;
        const bool GitPreview = Shown->objectName() == "hc.git.preview";
        if( qobject_cast<CQuickView*>( Shown ) || GitPreview )
        {
            // 원본 패널이 파일 목록이 아니면 미리 보기는 그 화면과 상관이 없다. 차이 보기만 이력 탭의 선택에서도 열린다.
            if( List->GetViewMode() != CViewT::VM_GRID && !( GitPreview && List->objectName() == "hc.git.page" ) ) continue;
            if( hc::solo::CurrentSettings().previewBeside_ ) return { Shape::Detail, Main, Side, PreviewWidth, Narrow };
            return { Shape::Preview, Main, Side, {}, Narrow };
        }
        if( const auto Info = DetailOf( Shown ); Info.source_ && Info.source_ == List ) return { Shape::Detail, Main, Side, Info.key_, Narrow };
    }
    return { Shape::List, current_, {}, {}, Narrow };
}

void CSoloMode::rememberDetailWidth()
{
    const int Width = set_->Tree()->DetailWidth();
    if( plan_.shape_ == Shape::Detail && !applying_ && Width > 0 ) widths_[plan_.width_] = Width;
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
    auto*      Tree = set_->Tree();
    const auto Shown = set_->Shown();
    if( Next.shape_ == Shape::List ) Tree->ShowSingle( Next.main_ );
    else if( Next.shape_ == Shape::Preview ) Tree->ShowCover( Next.side_, Next.main_ );
    else if( Next.shape_ == Shape::Detail )
    {
        const int Half = qMax( hc::defaults::SoloDetailWidth, Tree->width() / 2 );
        Tree->ShowDetail( Next.main_, Next.side_, widths_.value( Next.width_, Next.width_ == PreviewWidth ? Half : hc::defaults::SoloDetailWidth ),
            hc::defaults::SoloDetailMinimum, hc::defaults::SoloListMinimum );
    }
    else Tree->ShowAll();
    const bool Pane = Next.shape_ == Shape::Detail && Next.width_ != PreviewWidth;
    syncPaused( Next );
    for( auto* Panel : Shown ) Panel->SetDetailPane( Pane && Panel == Next.side_ );
    syncColumns( Next );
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
    if( Next.shape_ == Shape::List ) { if( Next.main_ ) Next.main_->SetWideColumns( Wide ); }
    // 단독 모드의 미리 보기는 목록을 덮을 뿐이다. 닫으면 다시 보일 목록이라 열을 그대로 둔다.
    else if( Next.shape_ != Shape::Preview || !active_ )
        for( auto* Panel : set_->Shown() ) Panel->SetWideColumns( false );
}

void CSoloMode::syncPreviews()
{
    for( auto* Panel : set_->Shown() )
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
    // 전체 화면에서는 이 키 하나로 모두 보는 화면까지 되돌아간다.
    const bool Leaving = fullscreen_->Active();
    if( Leaving ) fullscreen_->Leave();
    if( !Leaving && !active_ && set_->Count() < 2 ) { emit noticeRequested( tr( "패널이 하나뿐입니다" ) ); return; }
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
    // 다른 탭에 갔다가 돌아오면 같은 미리 보기를 다시 받는다. 겹쳐 이으면 단추 하나가 여러 번 듣는다.
    disconnect( View, nullptr, this, nullptr );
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

void CSoloMode::ShowOnly( CmpPanel* Panel )
{
    if( !Panel ) return;
    const QPointer<CmpPanel> Before = current_;
    fullscreen_->Leave();
    if( Panel != Before ) emit panelRequested( Panel );
    if( set_->Count() < 2 ) emit noticeRequested( tr( "패널이 하나뿐입니다" ) );
    else setActive( true );
}

bool CSoloMode::CanExchange() const { return !active_ && !fullscreen_->Active() && plan_.shape_ == Shape::Both && set_->Count() > 1; }

void CSoloMode::SetCurrentPanel( CmpPanel* Panel )
{
    current_ = Panel;
    Relayout();
    if( !active_ || !parked_ || current_ != parkedMain_ ) return;
    // 포커스를 옮기는 도중일 수 있다. 옮기기가 끝난 뒤에 상세를 연다.
    QTimer::singleShot( 0, this, [this] {
        if( !parked_ || !active_ || current_ != parkedMain_ ) return;
        QPointer<QWidget> Source = parked_;
        parked_.clear();
        if( Source && Source == view( current_ ) ) emit detailRequested( Source );
    } );
}

void CSoloMode::ContentChanged( CmpPanel* Panel )
{
    auto* View = view( Panel );
    auto& Seen = bound_[Panel].seen_;
    const bool Fresh = Seen != View;
    Seen = View;
    if( auto* Quick = qobject_cast<CQuickView*>( View ); Quick && Fresh ) bindPreview( Quick );
    fullscreen_->ContentChanged();
    // 자동으로 켠 단독 모드는 그 화면이 닫히거나 다른 탭 뒤로 가면 끝난다.
    if( automatic_ && std::ranges::none_of( set_->Shown(), [this]( const CmpPanel* Each ) { return automatic_ == view( Each ); } ) )
    {
        setActive( false );
        return;
    }
    if( !active_ && Fresh && View && !Panel->IsRestoring() )
        if( const auto Name = target( Panel ); !Name.isEmpty() && hc::solo::CurrentSettings().Opens( Name ) && ( set_->Count() > 1 || Name == "quickView" ) )
        {
            active_ = true;
            automatic_ = View;
            // 도구를 연 패널이 앞에 와야 한다. 미리 보기는 목록에 포커스를 남긴다.
            if( Name != "quickView" && Panel != current_ ) emit panelRequested( Panel );
            Relayout();
            emit changed();
            return;
        }
    Relayout();
    syncPreviews();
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
    setActive( Saved.value( "active" ).toBool() && hc::solo::CurrentSettings().rememberState_ && set_->Count() > 1 );
}

CQuickView* CSoloMode::InsidePreview() const
{
    return active_ && plan_.shape_ == Shape::Preview && current_ == plan_.side_ && !fullscreen_->Active() ? fullscreen_->Preview() : nullptr;
}

QString CSoloMode::BothKeyText() { return KeyText( "hc.panel.toggleSolo", true ); }
QString CSoloMode::FullscreenKeyText() { return PreviewFullscreenKey(); }

QString CSoloMode::StatusText() const
{
    const auto Side = set_->DisplayName( current_ );
    if( !active_ )
    {
        // 창이 좁아 하나만 보인다.
        if( plan_.narrow_ ) return tr( "%1 · 숨은 패널 %2개" ).arg( Side ).arg( Hidden().size() );
        if( set_->Count() < 2 ) return previewOpen() ? tr( "패널 하나 · 미리 보기 열림" ) : tr( "패널 하나" );
        if( const auto* Next = set_->Count() > 2 ? set_->Target() : nullptr )
        {
            const auto Folder = Next->TargetText();
            return Folder.isEmpty() ? tr( "복사 · 이동의 대상: %1" ).arg( set_->DisplayName( Next ) ) : tr( "복사 · 이동의 대상: %1 (%2)" ).arg( set_->DisplayName( Next ), Folder );
        }
        return ( previewOpen() ? tr( "양쪽 보기 · %1 · 미리 보기 열림" ) : tr( "양쪽 보기 · %1" ) ).arg( Side );
    }
    if( plan_.shape_ == Shape::Detail ) return ( plan_.width_ == PreviewWidth ? tr( "단독 모드 · %1 · 미리 보기 열림" ) : tr( "단독 모드 · %1 · 상세 열림" ) ).arg( Side );
    if( plan_.shape_ == Shape::List && set_->Count() > 2 ) return tr( "단독 모드 · %1 · 숨은 패널 %2개" ).arg( Side ).arg( Hidden().size() );
    if( plan_.shape_ != Shape::Preview ) return tr( "단독 모드 · %1" ).arg( Side );
    auto Result = current_ == plan_.side_ ? tr( "단독 모드 · 키 입력: 문서 안" ) : tr( "단독 모드 · 미리 보기 · ↑↓로 파일 넘기기" );
    if( const auto Key = KeyText( "hc.viewer.returnFocus" ); current_ == plan_.side_ && !Key.isEmpty() ) Result += tr( " · %1 파일 패널로" ).arg( Key );
    if( const auto Key = KeyText( "hc.panel.switch" ); current_ != plan_.side_ && !Key.isEmpty() )
        if( const auto* View = fullscreen_->Preview(); View && !View->EnterHint().isEmpty() ) Result += QStringLiteral( " · " ) + View->EnterHint().arg( Key );
    if( const auto* View = fullscreen_->Preview(); View && View->HasVideo() && !View->CanFullscreen() ) return Result;
    if( const auto Key = PreviewFullscreenKey(); !Key.isEmpty() ) Result += tr( " · %1 전체 화면" ).arg( Key );
    return Result;
}
