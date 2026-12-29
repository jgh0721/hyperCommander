#include "stdafx.h"
#include "workspaceUi.hpp"

/// 모듈

/// UIs
#include "bookFolders.hpp"
#include "bookService.hpp"
#include "cmpPanel.hpp"
#include "dlgMain.hpp"
#include "panelSet.hpp"
#include "panelTree.hpp"
#include "tabManager.hpp"
#include "workspaceDrafts.hpp"
#include "workspaceManager.hpp"
#include "workspaceList.hpp"
#include "workspacePage.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/audio/audioSession.hpp"
#include "UniqueLibs/automation/backgroundController.hpp"
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/fileJobUi.hpp"
#include "UniqueLibs/qtViewerHost.hpp"
#include "UniqueLibs/git/core/gitRegistry.hpp"
#include "UniqueLibs/jobProgressText.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/remote/panelLocation.hpp"
#include "UniqueLibs/remote/profiles/profiles.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/workspace/ui/workspaceBar.hpp"
#include "UniqueLibs/workspace/ui/workspaceBooks.hpp"
#include "UniqueLibs/workspace/ui/workspaceSwitcher.hpp"
#include "UniqueLibs/workspace/workspaceSettings.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <fmstyle/ThemeManager.h>
#include <QDialog>
#include <QShortcut>
#include <QStatusBar>

DECLARE_CMNLIBSV2_NAMESPACE

using namespace hc::ui::workspace;
using hc::storage::LocatorKind;
using hc::workspace::PanelLayout;
using hc::workspace::TabState;
namespace RemotePanel = hc::remote::panel;

namespace
{
constexpr auto AudioOrigin = "hc.workspace.audioOrigin";

QString PlayingPanel( const hc::audio::AudioSession* Audio, const CWorkspacePage* Page )
{
    const auto Origin = Audio->property( AudioOrigin ).toStringList();
    return Origin.size() == 2 && Origin.first() == Page->Id() ? Origin.last() : QString{};
}

constexpr int RefreshDelay = 150, ProgressTick = 1000, FolderLimit = 200, RecentLimit = 12;
// 메인 창이 활성이 되기를 기다리는 간격(ms)과 횟수.
constexpr int ActivePoll = 10, ActiveTries = 30;
// 탭을 끌 때 쓰는 이름(tabManager.cpp).
const auto TabMime = QStringLiteral( "application/x-hypercommander-tab" );

hc::workspace::Settings CurrentSettings()
{
    return hc::workspace::ReadSettings( hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject() );
}

QJsonObject ConnectionProfiles() { return hc::settings::AppSettings().CommittedObject()["connections"].toObject(); }

hc::storage::Locator LocalPlace( const QString& Path )
{
    return { LocatorKind::Local, QDir::toNativeSeparators( QDir::cleanPath( Path ) ).toStdString() };
}

TabState TabAt( const hc::storage::Locator& Where )
{
    TabState Result;
    Result.id_ = CWorkspaceManager::NewId();
    Result.location_ = Where;
    return Result;
}

int Percent( const hc::operations::JobSnapshot& Job ) { return qRound( qBound( 0.0, double( hc::jobs::JobFraction( Job ).value_or( 0 ) ), 1.0 ) * 100 ); }

bool IsMove( hc::operations::JobKind Kind ) { return Kind == hc::operations::JobKind::Move || Kind == hc::operations::JobKind::ArchiveMove; }
bool IsCopy( hc::operations::JobKind Kind ) { return Kind == hc::operations::JobKind::Copy || Kind == hc::operations::JobKind::ArchiveAdd; }
}

CWorkspaceUi::CWorkspaceUi( QMainUI* Main, CommandUiBridge* Bridge )
    : QObject( Bridge->For( Main ) ), main_( Main ), bridge_( Bridge ), manager_( Main->Workspaces() )
{
    setObjectName( "hc.workspaceUi" );
    input_ = new CInputStateLabel;
    input_->setObjectName( "hc.inputState" );
    button_ = new CWorkspaceButton( TabMime );
    undo_ = new CUndoLine;
    main_->statusBar()->addWidget( undo_, 1 );
    undo_->hide();

    connect( button_, &CWorkspaceButton::pictureRequested, this, [this]( const QString& Id, QPixmap* Picture ) {
        if( auto* Page = manager_->Find( Id ); Page && CurrentSettings().pictures_ )
        {
            if( main_->Windows().Showing( Id ) ) Page->TakePicture();
            *Picture = Page->Picture();
        }
        else *Picture = {};
    } );
    connect( button_, &CWorkspaceButton::switchRequested, this, &CWorkspaceUi::go );
    connect( button_, &CWorkspaceButton::overviewRequested, this, &CWorkspaceUi::OpenSwitcher );
    connect( button_, &CWorkspaceButton::detachRequested, this, [this] { Invoke( "hc.workspace.detach" ); } );
    connect( button_, &CWorkspaceButton::mergeAllRequested, this, [this] { Invoke( "hc.workspace.gather" ); } );
    connect( button_, &CWorkspaceButton::reopenRequested, this, [this]( const QString& Id ) { main_->Windows().Reopen( Id, main_ ); } );
    connect( button_, &CWorkspaceButton::clearClosedRequested, this, [this] { main_->Windows().ClearClosed(); } );
    connect( button_, &CWorkspaceButton::reorderRequested, this, &CWorkspaceUi::reorder );
    connect( button_, &CWorkspaceButton::detachAtRequested, this, &CWorkspaceUi::detachAt );
    connect( button_, &CWorkspaceButton::mergeAtRequested, this, &CWorkspaceUi::mergeAt );
    connect( button_, &CWorkspaceButton::createRequested, this, &CWorkspaceUi::Create );
    connect( button_, &CWorkspaceButton::renameRequested, this, &CWorkspaceUi::Rename );
    connect( button_, &CWorkspaceButton::manageRequested, this, &CWorkspaceUi::Manage );
    connect( button_, &CWorkspaceButton::dropAsked, this, [this]( const QString& Id, QObject* Source, const QString& Tab, bool Copy, bool* Allowed ) {
        auto* Sender = qobject_cast<CTabManager*>( Source );
        *Allowed = Sender && !main_->Windows().Closing() && Sender->CanDropOnWorkspace( Id, Tab, Copy );
    } );
    connect( button_, &CWorkspaceButton::tabDropped, this, []( const QString& Id, QObject* Source, bool Copy ) {
        if( auto* Sender = qobject_cast<CTabManager*>( Source ) ) Sender->DropOnWorkspace( Id, Copy );
    } );
    connect( button_, &CWorkspaceButton::hoverRequested, this, [this]( const QString& Id ) {
        // 머무름은 열려 있는 창을 보여 주거나 여기서 전환만 한다. 직접 선택할 때의 합치기와 분리 설정은 쓰지 않는다.
        auto& App = main_->Windows();
        if( App.Closing() ) return;
        if( auto* Owner = App.Showing( Id ) ) App.ShowMain( {}, Owner );
        else if( manager_->Switch( Id ) ) App.ShowMain( {}, main_ );
    } );
    connect( undo_, &CUndoLine::undoRequested, this, [this]( const QString& Token ) {
        main_->Windows().Reopen( Token, main_ );
        updateUndoHeight();
    } );
    connect( undo_, &CUndoLine::expired, this, [this]( const QString& Token ) {
        updateUndoHeight();
        main_->Windows().expireClose( Token );
    } );

    refresh_.setSingleShot( true );
    refresh_.setInterval( RefreshDelay );
    connect( &refresh_, &QTimer::timeout, this, &CWorkspaceUi::rebuild );
    // 진행률은 신호 없이 바뀐다. 보이는 곳이 있을 때만 다시 읽는다.
    tick_.setInterval( ProgressTick );
    connect( &tick_, &QTimer::timeout, this, [this] { if( switcher_ || manager_->Count() > 1 ) rebuild(); } );
    tick_.start();

    // 재생 목록은 고른 패널의 목록에서 다음 곡을 찾는다.
    manager_->busyPanel_ = [this]( const CWorkspacePage* Page ) {
        const auto* Audio = bridge_->Audio();
        return Audio && Audio->IsActive() ? PlayingPanel( Audio, Page ) : QString{};
    };
    remember();
    connect( manager_, &CWorkspaceManager::switched, this, [this] { remember(); rebuild(); } );
    connect( manager_, &CWorkspaceManager::changed, this, &CWorkspaceUi::Refresh );
    connect( &main_->Windows(), &CAppWindows::windowsChanged, this, &CWorkspaceUi::Refresh );
    connect( TyStCommandMgr::GetInstance(), &CCommandMgr::ShortcutsChanged, this, &CWorkspaceUi::Refresh );
    connect( main_, &QMainUI::sigActivePanelChanged, this, [this] { remember(); } );
    ApplySettings();
}

QWidget* CWorkspaceUi::InputState() const { return input_; }
QWidget* CWorkspaceUi::Button() const { return button_; }

void CWorkspaceUi::remember()
{
    const auto* Page = manager_->Current();
    const auto* Panel = Page && Page->Panels() ? Page->Panels()->Active() : nullptr;
    Visit Now{ std::chrono::steady_clock::now(), Page ? Page->Id() : QString{}, Panel ? Panel->Id() : QString{} };
    if( !visits_.isEmpty() && visits_.last().workspace_ == Now.workspace_ && visits_.last().panel_ == Now.panel_ ) return;
    visits_.append( std::move( Now ) );
    // 오래된 것부터 버린다. 그보다 먼저 시작한 작업은 남은 것 가운데 첫 곳의 것으로 본다.
    if( visits_.size() > 4096 ) visits_.remove( 0, 1024 );
}

const CWorkspaceUi::Visit* CWorkspaceUi::visit( std::chrono::steady_clock::time_point When ) const
{
    if( visits_.isEmpty() ) return nullptr;
    const auto After = std::ranges::upper_bound( visits_, When, {}, &Visit::at_ );
    return After == visits_.begin() ? &visits_.first() : &*std::prev( After );
}

void CWorkspaceUi::AudioStarted( const CmpPanel* Panel )
{
    const auto* Page = manager_->Owner( Panel );
    if( auto* Audio = bridge_->Audio() )
    {
        // 세션은 창보다 오래 산다. 처음 한 번만 연결하고 재생 대기열을 비울 때 위치도 함께 지운다.
        if( !Audio->property( AudioOrigin ).isValid() )
            connect( Audio, &hc::audio::AudioSession::sigStateChanged, Audio, [Audio] {
                if( !Audio->IsActive() ) Audio->setProperty( AudioOrigin, QStringList{} );
            } );
        Audio->setProperty( AudioOrigin, Page ? QStringList{ Page->Id(), Panel->Id() } : QStringList{} );
    }
}

CWorkspaceUi::Mark CWorkspaceUi::mark( const CWorkspacePage* Page ) const
{
    Mark Copy, Lost, Unsaved, Shells;
    int Answers = 0, Changed = 0, Running = 0;
    Mark Answer;
    if( auto* Jobs = bridge_->FileJobs() )
        for( const auto& Job : Jobs->Scheduler().Snapshots() )
        {
            if( hc::operations::IsTerminal( Job.state_ ) ) continue;
            const auto* From = Jobs->JobPlace( Job.id_ );
            if( !From || From->workspace_ != Page->Id() ) continue;
            if( Job.state_ == hc::operations::JobState::WaitingForUser )
            {
                if( !Answers++ ) Answer = { Badge::Answer, {}, From->panel_, {}, Job.id_ };
            }
            else if( Copy.kind_ == Badge::None )
                Copy = { Badge::Copy, IsMove( Job.metadata_.kind_ ) ? tr( "이동 %1%" ).arg( Percent( Job ) ) : IsCopy( Job.metadata_.kind_ )
                    ? tr( "복사 %1%" ).arg( Percent( Job ) ) : tr( "작업 %1%" ).arg( Percent( Job ) ), From->panel_, {}, Job.id_ };
        }
    if( Page->IsOpened() )
        for( const auto* Panel : Page->Panels()->Shown() )
            for( int Index = 0; Index < Panel->TabCount(); ++Index )
            {
                const auto Work = Panel->DescribeWork( Index );
                const auto Id = [&] { return Panel->DescribeTab( Index ).id_; };
                if( Work.lost_ && Lost.kind_ == Badge::None ) Lost = { Badge::Disconnected, tr( "연결 끊김" ), Panel->Id(), Id(), {} };
                if( Work.unsaved_ && !Changed++ ) Unsaved = { Badge::Unsaved, {}, Panel->Id(), Id(), {} };
                if( Work.shell_ ) ++Running;
            }
    // 다시 켠 뒤 아직 열지 않은 탭에 보관해 둔 것도 저장하지 않은 것이다.
    if( const auto* Drafts = main_->Drafts() )
        for( const auto& Item : Drafts->Kept( Page ) ) if( !Changed++ ) Unsaved = { Badge::Unsaved, {}, Item.panel_, Item.tab_, {} };
    if( Answers ) { Answer.text_ = tr( "응답 필요 %1" ).arg( Answers ); return Answer; }
    if( Lost.kind_ != Badge::None ) return Lost;
    if( Changed ) { Unsaved.text_ = tr( "저장 안 함 %1" ).arg( Changed ); return Unsaved; }
    if( Copy.kind_ != Badge::None ) return Copy;
    if( const auto* Audio = bridge_->Audio(); Audio
        && ( Audio->State() == hc::audio::SessionState::Playing || Audio->State() == hc::audio::SessionState::Resolving
            || Audio->State() == hc::audio::SessionState::Loading ) )
        if( const auto Panel = PlayingPanel( Audio, Page ); !Panel.isEmpty() )
            return { Badge::Playing, tr( "재생 중" ), Panel, {}, {} };
    if( Running ) return { Badge::Terminal, tr( "터미널 %1개" ).arg( Running ), {}, {}, {} };
    return {};
}

Entry CWorkspaceUi::describe( const CWorkspacePage* Page, int Number ) const
{
    Entry Result;
    Result.id_ = Page->Id();
    Result.name_ = Page->Name();
    Result.icon_ = Page->Icon();
    Result.number_ = Number <= 9 ? Number : 0;
    Result.current_ = Page == manager_->Current();
    auto& App = main_->Windows();
    auto* Visible = Result.current_ ? main_ : App.Showing( Result.id_ );
    Result.otherWindow_ = Visible && Visible != main_;
    Result.detached_ = Visible && !App.IsFirst( Visible );
    Result.canDetach_ = !Result.otherWindow_ && App.CanDetach( Result.id_, main_ );
    Result.canBring_ = Result.otherWindow_ && ( Result.detached_ || App.CanDetach( Result.id_, Visible ) );
    Result.opened_ = Page->IsOpened();
    Result.picture_ = Page->Picture();
    BookSummary Books;
    const auto Saved = Result.opened_ ? hc::workspace::Workspace{} : Page->Capture();
    const auto& Layout = Result.opened_ ? Page->Tree()->Layout() : Saved.layout_;
    // 배치만 필요하다. 넓게 잡아 반올림이 보이지 않게 한다.
    constexpr int Whole = 10000;
    const auto Placed = Layout.Arrange( QRect( 0, 0, Whole, Whole ), 0, []( const QString& ) { return QSize(); } ).panels_;
    const auto Area = [&]( const QString& Id ) {
        const auto At = Placed.value( Id );
        return QRectF( qreal( At.x() ) / Whole, qreal( At.y() ) / Whole, qreal( At.width() ) / Whole, qreal( At.height() ) / Whole );
    };
    if( Result.opened_ )
    {
        auto* Set = Page->Panels();
        for( const auto* Panel : Set->Panels() )
        {
            PanelEntry Item;
            Item.id_ = Panel->Id();
            Item.name_ = Set->DisplayName( Panel );
            Item.area_ = Area( Item.id_ );
            Item.active_ = Panel->CurrentTabIndex();
            Item.current_ = Panel == Set->Active();
            Item.target_ = Panel == Set->Target();
            Item.pinned_ = Panel == Set->Pinned();
            Item.full_ = Panel->TabCount() >= Panel->TabLimit();
            for( int Index = 0; Index < Panel->TabCount(); ++Index )
            {
                const auto Info = Panel->DescribeTab( Index );
                Books.Add( Info.bookView_, Index == Item.active_, Item.current_ );
                Item.tabs_.append( { Info.id_, Info.title_, Info.place_, Info.icon_, Info.color_, Info.tool_ || Info.preview_, Panel->DescribeWork( Index ).unsaved_, {} } );
            }
            Result.panels_.append( Item );
        }
    }
    else
    {
        const auto Kept = main_->Drafts() ? main_->Drafts()->Kept( Page ) : QList<CWorkspaceDrafts::KeptItem>{};
        for( const auto& Panel : Saved.panels_ )
        {
            PanelEntry Item;
            Item.id_ = Panel.id_;
            Item.name_ = Panel.name_.isEmpty() ? Layout.PlaceName( Panel.id_ ) : Panel.name_;
            Item.area_ = Area( Item.id_ );
            Item.active_ = Panel.active_;
            Item.current_ = Panel.id_ == Saved.activePanel_;
            Item.pinned_ = Item.target_ = Panel.id_ == Saved.target_;
            Item.full_ = Panel.tabs_.size() >= CmpPanel::MaxTabs;
            for( const auto& Tab : Panel.tabs_ )
            {
                // 열면 고치던 값의 상세 화면이 덮을 탭에는 연 뒤와 같은 이름을 보인다.
                const auto Over = std::ranges::find_if( Kept, [&]( const auto& Each ) { return !Each.at_.isEmpty() && Each.at_ == Tab.id_; } );
                const bool Edited = Over != Kept.end() || ( Tab.provider_ == "hc.document" && hc::workspace::HoldsDocument( Tab ) );
                auto Title = !Tab.name_.isEmpty() ? Tab.name_ : Over != Kept.end() && !Over->title_.isEmpty() ? Over->title_ : CmpPanel::PlaceTitle( Tab );
                if( Edited ) Title += QStringLiteral( " •" );
                Books.Add( Tab.view_, Item.tabs_.size() == Item.active_, Item.current_ );
                Item.tabs_.append( { Tab.id_, Title, CmpPanel::PlaceText( Tab ),
                    CmpPanel::PlaceIcon( Tab, main_ ), Tab.color_, !CmpPanel::ToolTitle( Tab ).isEmpty(), Edited, {} } );
            }
            Result.panels_.append( Item );
        }
    }
    const auto Sign = mark( Page );
    Result.bookSummary_ = Books.Text();
    Result.badge_ = Sign.kind_;
    Result.badgeText_ = Sign.text_;
    return Result;
}

QList<Entry> CWorkspaceUi::Entries() const
{
    QList<Entry> Result;
    for( const auto* Page : manager_->Pages() ) Result.append( describe( Page, int( Result.size() ) + 1 ) );
    return Result;
}

void CWorkspaceUi::Refresh()
{
    if( manager_->Current() && !refresh_.isActive() ) refresh_.start();
}

void CWorkspaceUi::rebuild()
{
    refresh_.stop();
    if( !manager_->Current() ) return;
    const auto* Previous = main_->Windows().Previous( main_ );
    // 하나뿐이면 단추가 숨어 있어 이름만 있으면 된다. 패널을 모두 훑지 않는다.
    if( manager_->Count() > 1 || switcher_ )
    {
        const auto Items = Entries();
        button_->SetEntries( Items );
        if( switcher_ ) switcher_->SetEntries( Items );
    }
    else
    {
        Entry Only;
        Only.id_ = manager_->Current()->Id();
        Only.name_ = manager_->Current()->Name();
        Only.icon_ = manager_->Current()->Icon();
        Only.number_ = 1;
        Only.current_ = true;
        button_->SetEntries( { Only } );
    }
    button_->SetPrevious( Previous ? Previous->Id() : QString{} );
    button_->SetClosed( main_->Windows().ClosedEntries() );
    if( const auto* Owner = bridge_->For( main_ ) )
    {
        const auto Key = [Owner]( const QString& Id ) {
            const auto* Command = Owner->Action( Id );
            return Command ? QKeySequence( Command->property( "hc.keyLabel" ).toString(), QKeySequence::NativeText ) : QKeySequence{};
        };
        button_->SetOverviewKey( Key( "hc.workspace.switcher" ) );
        button_->SetDetachKey( Key( "hc.workspace.detach" ) );
        button_->SetWindowKeys( Key( "hc.workspace.gather" ), Key( "hc.workspace.reopenClosed" ) );
        for( const auto* Id : { "hc.workspace.detach", "hc.workspace.gather", "hc.workspace.reopenClosed", "hc.workspace.newWindow" } )
            if( auto* Action = Owner->Action( Id ) ) Action->setEnabled( CanInvoke( Id ) );
    }
}

void CWorkspaceUi::ApplySettings()
{
    if( !manager_->Current() ) return;
    main_->Windows().TrimClosed();
    const auto Current = CurrentSettings();
    applyWindowSettings( Current );
    for( auto* Window : main_->Windows().All() )
        if( Window != main_ )
            if( auto* Owner = bridge_->For( Window ); Owner && Owner->Workspaces() ) Owner->Workspaces()->applyWindowSettings( Current );
}

void CWorkspaceUi::applyWindowSettings( const hc::workspace::Settings& Current )
{
    if( switcher_ )
    {
        switcher_->SetWindowOptions( { Current.newWindow_, Current.bringHere_ } );
        switcher_->SetPictures( Current.pictures_ );
    }
    button_->SetExpanded( Current.menu_ == "expanded" );
    manager_->SetPictures( Current.pictures_ );
    manager_->SetSleep( Current.sleepMinutes_ );
    if( auto* Drafts = main_->Drafts() ) Drafts->SetDays( Current.draftDays_ );
    rebuild();
}

int CWorkspaceUi::DraftCount() const { return main_->Drafts() ? main_->Drafts()->Count() : 0; }

void CWorkspaceUi::ClearDrafts()
{
    if( auto* Drafts = main_->Drafts() ) Drafts->Clear();
    Refresh();
}

bool CWorkspaceUi::CanInvoke( const QString& Id ) const
{
    if( !manager_->Current() ) return false;
    auto& App = main_->Windows();
    if( Id == "hc.workspace.detach" ) return App.IsFirst( main_ ) ? App.CanDetach( manager_->Current()->Id(), main_ ) : App.Recent( main_ ) != nullptr;
    if( Id == "hc.workspace.gather" ) return App.Recent( main_ ) != nullptr;
    if( Id == "hc.workspace.reopenClosed" ) return !App.ClosedEntries().isEmpty();
    if( Id == "hc.workspace.newWindow" ) return manager_->Room() > 0;
    if( Id.startsWith( "hc.workspace.go." ) )
    {
        const int Number = Id.section( '.', -1 ).toInt();
        return Number > 0 && Number <= qMin( 9, manager_->Count() );
    }
    if( Id == "hc.workspace.previous" ) return main_->Windows().Previous( main_ );
    if( Id == "hc.workspace.delete" ) return manager_->Count() > 1 && !App.Closing() && !CmpPanel::Settling();
    if( Id == "hc.workspace.next" || Id == "hc.workspace.prev" ) return manager_->Count() > 1;
    if( Id == "hc.workspace.new" ) return manager_->Count() < CWorkspaceManager::MaxWorkspaces;
    return true;
}

void CWorkspaceUi::Invoke( const QString& Id )
{
    if( QApplication::activeModalWidget() ) return;
    if( !CanInvoke( Id ) )
    {
        if( Id == "hc.workspace.delete" )
            notice( manager_->Count() < 2 ? tr( "마지막 워크스페이스는 삭제할 수 없습니다." )
                    : tr( "%1: 삭제하지 못했습니다." ).arg( manager_->Current()->Name() ) );
        return;
    }
    const int At = manager_->IndexOf( manager_->Current()->Id() ), Count = manager_->Count();
    if( Id.startsWith( "hc.workspace.go." ) ) go( manager_->Pages()[Id.section( '.', -1 ).toInt() - 1]->Id() );
    else if( Id == "hc.workspace.previous" ) go( main_->Windows().Previous( main_ )->Id() );
    else if( Id == "hc.workspace.next" ) go( manager_->Pages()[( At + 1 ) % Count]->Id() );
    else if( Id == "hc.workspace.prev" ) go( manager_->Pages()[( At + Count - 1 ) % Count]->Id() );
    else if( Id == "hc.workspace.switcher" ) OpenSwitcher();
    else if( Id == "hc.workspace.detach" )
    {
        auto& App = main_->Windows();
        const auto Current = manager_->Current()->Id();
        if( App.IsFirst( main_ ) ) App.Detach( Current, main_ );
        else App.Merge( Current );
    }
    else if( Id == "hc.workspace.gather" ) main_->Windows().GatherAll( main_ );
    else if( Id == "hc.workspace.newWindow" ) main_->Windows().OpenWindow( main_ );
    else if( Id == "hc.workspace.reopenClosed" )
    {
        button_->SetClosed( main_->Windows().ClosedEntries() );
        button_->OpenClosedMenu();
    }
    else if( Id == "hc.workspace.new" ) Create();
    else if( Id == "hc.workspace.rename" ) Rename( manager_->Current()->Id() );
    else if( Id == "hc.workspace.delete" ) Delete( manager_->Current()->Id() );
    else if( Id == "hc.workspace.manage" ) Manage();
}

void CWorkspaceUi::ShareKeys( QDialog* Dialog )
{
    // 도구 창과 팝업에서는 Qt 가 메인 창의 단축키를 그대로 받는다. 답을 기다리며 메인 창을 막는 창에서는 전환하지 않는다.
    static const auto Name = QStringLiteral( "hc.workspaceShortcut" );
    if( Dialog->windowType() != Qt::Dialog || Dialog->isModal() || Dialog->findChild<QShortcut*>( Name, Qt::FindDirectChildrenOnly ) ) return;
    // 만들기 · 이름 바꾸기 · 삭제는 묻는 창을 띄우므로 메인 창에서만 받는다.
    QStringList Ids{ "hc.workspace.switcher", "hc.workspace.previous", "hc.workspace.next", "hc.workspace.prev" };
    for( int Number = 1; Number <= 9; ++Number ) Ids.append( QString( "hc.workspace.go.%1" ).arg( Number ) );
    auto* Commands = TyStCommandMgr::GetInstance();
    for( const auto& Id : std::as_const( Ids ) )
    {
        auto* Key = new QShortcut( Dialog );
        Key->setObjectName( Name );
        Key->setAutoRepeat( false );
        const auto Update = [Key, Id] { Key->setKeys( hc::ui::CommandKeys( TyStCommandMgr::GetInstance()->Retrieve(), Id ) ); };
        Update();
        connect( Commands, &CCommandMgr::ShortcutsChanged, Key, Update );
        connect( Key, &QShortcut::activated, Dialog, [Dialog, Id] {
            if( Dialog->isModal() ) return;
            auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
            if( Bridge ) Bridge->RunFrom( Dialog, [&]( CommandWindow* Owner ) {
                if( auto* Ui = Owner->Workspaces() ) Ui->leaveDialog( Id );
            } );
        } );
    }
}

void CWorkspaceUi::leaveDialog( const QString& Id )
{
    if( leavingDialog_ || QApplication::activeModalWidget() || !main_->isVisible() || !CanInvoke( Id ) ) return;
    leavingDialog_ = true;
    // 패널을 누를 때와 같다. 진행 창은 숨고 작업은 백그라운드로 이어지며, 다른 창은 그대로 떠 있다.
    if( auto* Jobs = bridge_->FileJobs() ) Jobs->Background( true, main_ );
    main_->activateWindow();
    invokeActive( Id, ActiveTries );
}

void CWorkspaceUi::invokeActive( const QString& Id, int Tries )
{
    // 전환 화면은 팝업이다. Qt 는 팝업이 떠 있는 동안 온 활성 변경을 버리므로 메인 창이 활성이 된 뒤에 연다.
    if( QApplication::activeWindow() != main_ && Tries > 0 )
    {
        QTimer::singleShot( ActivePoll, this, [this, Id, Tries] { invokeActive( Id, Tries - 1 ); } );
        return;
    }
    leavingDialog_ = false;
    if( !QApplication::activeModalWidget() && main_->isVisible() )
        bridge_->RunFrom( main_, [&]( CommandWindow* ) { Invoke( Id ); } );
}

void CWorkspaceUi::notice( const QString& Text ) const { main_->statusBar()->showMessage( Text, 5000 ); }

// 이미 보고 있는 것을 고르면 창을 다시 활성화하지 않는다. 그사이 띄운 작업 관리자의 키보드를 빼앗는다.
void CWorkspaceUi::go( const QString& Id )
{
    if( manager_->Current()->Id() != Id ) select( Id, false );
}

// 번호와 카드 본문은 마지막 패널을 유지하고 배지를 누른 경우에만 작업 위치까지 간다.
void CWorkspaceUi::select( const QString& Id, bool Alternate, bool BadgeClick )
{
    auto* Window = main_->Windows().Select( Id, main_, Alternate );
    if( !Window || !BadgeClick ) return;
    auto* Page = Window->Workspaces()->Current();
    if( !Page || Page->Id() != Id ) return;
    const auto Sign = mark( Page );
    auto* Set = Page->Panels();
    if( Sign.kind_ == Badge::Answer )
    {
        if( auto* Jobs = bridge_->FileJobs() ) Jobs->Show( Window );
    }
    else if( !Sign.tab_.isEmpty() ) activateTab( Set, Sign.panel_, Sign.tab_ );
    else if( Sign.kind_ == Badge::Copy || Sign.kind_ == Badge::Playing )
        for( auto* Panel : Set->Panels() ) if( Panel->Id() == Sign.panel_ && Panel != Set->Active() ) emit Set->focusRequested( Panel );
}

void CWorkspaceUi::openTab( const QString& Workspace, const QString& Panel, const QString& Tab )
{
    if( auto* Window = main_->Windows().Select( Workspace, main_ ) )
        activateTab( Window->Workspaces()->Current()->Panels(), Panel, Tab );
}

void CWorkspaceUi::activateTab( CPanelSet* Set, const QString& Panel, const QString& Tab )
{
    for( auto* Each : Set->Shown() )
        if( Each->Id() == Panel )
        {
            if( const int Index = Each->FindTab( Tab ); Index >= 0 ) Each->ActivateTab( Index );
            emit Set->focusRequested( Each );
            return;
        }
}

QList<FolderEntry> CWorkspaceUi::folders()
{
    places_.clear();
    QList<FolderEntry> Result;
    // 최근 것이 앞이다. 지금 워크스페이스부터 본다.
    auto Pages = manager_->Pages();
    if( const int At = int( Pages.indexOf( manager_->Current() ) ); At > 0 ) Pages.move( At, 0 );
    for( const auto* Page : std::as_const( Pages ) )
        for( const auto& Panel : Page->Capture().panels_ )
            for( const auto& Tab : Panel.tabs_ )
                for( auto It = Tab.history_.crbegin(); It != Tab.history_.crend(); ++It )
                {
                    if( Result.size() >= FolderLimit ) return Result;
                    TabState Place;
                    Place.location_ = *It;
                    const auto Text = CmpPanel::PlaceText( Place );
                    if( Text.isEmpty() || places_.contains( Text ) ) continue;
                    places_.insert( Text, *It );
                    Result.append( { CmpPanel::PlaceTitle( Place ), Text } );
                }
    return Result;
}

void CWorkspaceUi::openFolder( const QString& Place )
{
    const auto Where = places_.constFind( Place );
    auto* Panel = manager_->Current()->Panels()->Active();
    if( Where == places_.cend() || !Panel ) return;
    Panel->UseFileTab();
    if( Where->kind_ == LocatorKind::Local || Where->kind_ == LocatorKind::Smb ) Panel->ChangeCurrentPath( QString::fromStdString( Where->root_ ), {} );
    else if( RemotePanel::IsRemote( *Where ) && Where->nesting_.empty() ) Panel->ChangeCurrentPath( QString::fromStdString( Where->root_ ), {} );
    else Panel->OpenFolderTab( TabAt( *Where ), Panel->CurrentTabIndex() );
    emit manager_->Current()->Panels()->focusRequested( Panel );
}

void CWorkspaceUi::OpenSwitcher()
{
    // 닫힌 팝업은 DeferredDelete 전까지 포인터가 남는다. 그 사이에 다시 열면 새 팝업이 필요하다.
    if( switcher_ && switcher_->isVisible() ) { switcher_->Next(); return; }
    auto* Panel = new CWorkspaceSwitcher( main_ );
    switcher_ = Panel;
    if( const auto* Owner = bridge_->For( main_ ) ) if( const auto* Command = Owner->Action( "hc.workspace.switcher" ) )
        Panel->SetOverviewKey( QKeySequence( Command->property( "hc.keyLabel" ).toString() ) );
    const auto Settings = CurrentSettings();
    Panel->SetWindowOptions( { Settings.newWindow_, Settings.bringHere_ } );
    const bool Pictures = Settings.pictures_;
    // 떠날 때만 찍으면 지금 보는 곳은 그림이 없거나 낡았다.
    if( Pictures )
        for( auto* Window : main_->Windows().All() )
            if( auto* Page = Window->Workspaces()->Current() ) Page->TakePicture();
    Panel->SetPictures( Pictures );
    Panel->SetEntries( Entries() );
    Panel->SetFolders( folders() );
    if( const auto* Previous = main_->Windows().Previous( main_ ) ) Panel->SetPrevious( Previous->Id() );
    connect( Panel, &CWorkspaceSwitcher::switchRequested, this, &CWorkspaceUi::go );
    connect( Panel, &CWorkspaceSwitcher::badgeRequested, this, [this]( const QString& Id ) { select( Id, false, true ); } );
    connect( Panel, &CWorkspaceSwitcher::alternateRequested, this, [this]( const QString& Id ) { select( Id, true ); } );
    connect( Panel, &CWorkspaceSwitcher::mergeAllRequested, this, [this] { Invoke( "hc.workspace.gather" ); } );
    connect( Panel, &CWorkspaceSwitcher::reorderRequested, this, &CWorkspaceUi::reorder );
    connect( Panel, &CWorkspaceSwitcher::detachAtRequested, this, &CWorkspaceUi::detachAt );
    connect( Panel, &CWorkspaceSwitcher::mergeAtRequested, this, &CWorkspaceUi::mergeAt );
    connect( Panel, &CWorkspaceSwitcher::tabRequested, this, &CWorkspaceUi::openTab );
    connect( Panel, &CWorkspaceSwitcher::folderRequested, this, &CWorkspaceUi::openFolder );
    connect( Panel, &CWorkspaceSwitcher::createRequested, this, &CWorkspaceUi::Create );
    connect( Panel, &CWorkspaceSwitcher::manageRequested, this, &CWorkspaceUi::Manage );
    connect( Panel, &CWorkspaceSwitcher::renameRequested, this, &CWorkspaceUi::Rename );
    connect( Panel, &CWorkspaceSwitcher::duplicateRequested, this, &CWorkspaceUi::Duplicate );
    connect( Panel, &CWorkspaceSwitcher::deleteRequested, this, &CWorkspaceUi::Delete );
    Panel->Open();
}

void CWorkspaceUi::reorder( const QString& Id, int Index )
{
    const int Before = manager_->IndexOf( Id );
    if( Before < 0 || Index < 0 || Index >= manager_->Count() || Before == Index ) return;
    QStringList Ids;
    for( auto* Page : manager_->Pages() ) Ids.append( Page->Id() );
    Ids.move( Before, Index );
    manager_->Reorder( Ids );
    rebuild();
}

void CWorkspaceUi::detachAt( const QString& Id, const QPoint& At )
{
    auto& App = main_->Windows();
    if( App.CanDetach( Id, main_ ) ) App.Detach( Id, main_, &At );
}

void CWorkspaceUi::mergeAt( const QString& Id, CWorkspaceButton* Target )
{
    auto& App = main_->Windows();
    auto* Into = App.Owner( Target );
    if( !Into || Into == main_ ) return;
    if( App.Showing( Id ) ) App.Merge( Id, Into );
    else App.Select( Id, Into, CurrentSettings().newWindow_ );
}

CreateOptions CWorkspaceUi::Options() const
{
    CreateOptions Result;
    Result.homeFolder_ = QDir::homePath();
    Result.nextNumber_ = manager_->Count() < 9 ? manager_->Count() + 1 : 0;
    for( const auto* Page : manager_->Pages() ) Result.usedNames_.append( Page->Name() );
    for( const auto& Known : hc::git::RepositoryRegistry::Shared().Repositories() )
        if( Result.recentRepositories_.size() < RecentLimit ) Result.recentRepositories_.append( Known.path_ );
    Result.gitAvailable_ = true;
    for( const auto& Book : hc::books::BookService::Read().folders_ ) Result.bookFolders_.append( Book.path_ );
    for( const auto& Panel : manager_->Current()->Capture().panels_ )
        for( const auto& Tab : Panel.tabs_ )
            for( auto It = Tab.history_.crbegin(); It != Tab.history_.crend(); ++It )
                if( It->kind_ == LocatorKind::Local && Result.recentFolders_.size() < RecentLimit )
                    if( const auto Path = QDir::cleanPath( QDir::fromNativeSeparators( QString::fromStdString( It->root_ ) ) ); !Result.recentFolders_.contains( Path, Qt::CaseInsensitive ) )
                        Result.recentFolders_.append( Path );
    for( const auto& Item : hc::remote::profiles::Sorted( ConnectionProfiles()["items"].toArray() ) )
        if( Item["type"] == "sftp" ) Result.connections_.append( { Item["id"].toString(), Item["name"].toString(), "server" } );
    if( RemotePanel::pcSource )
        for( const auto& Pc : RemotePanel::pcSource( false ) )
            if( Pc.visible_ ) Result.connections_.append( { Pc.id_, Pc.name_, "computer" } );
    Result.current_ = describe( manager_->Current(), manager_->IndexOf( manager_->Current()->Id() ) + 1 );
    return Result;
}

QString CWorkspaceUi::Make( const CreateRequest& Request )
{
    if( Request.kind_ == Template::Books )
    {
        auto Settings = hc::books::BookService::Read();
        QString Error;
        if( hc::books::AppendFolders( Settings, Request.bookFolders_ ) && !hc::books::BookService::Instance().Save( Settings, Error ) )
        {
            hc::ui::MessageDialog::warning( main_, tr( "서적" ), Error );
            return {};
        }
    }
    const auto Value = Fill( Request );
    if( Value.panels_.isEmpty() ) return {};
    const auto* Page = manager_->Add( Value, Request.kind_ == Template::Duplicate ? manager_->IndexOf( Request.source_ ) + 1 : -1 );
    return Page ? Page->Id() : QString{};
}

hc::workspace::Workspace CWorkspaceUi::Fill( const CreateRequest& Request ) const
{
    using Preset = PanelLayout::Preset;
    if( Request.kind_ == Template::Duplicate )
    {
        auto Copy = manager_->Copy( Request.source_, Request.name_ );
        if( !Request.icon_.isEmpty() ) Copy.icon_ = Request.icon_;
        return Copy;
    }
    const auto Kind = Request.kind_ == Template::Files || Request.kind_ == Template::Books ? Preset::SideBySide : Request.kind_ == Template::Terminal ? Preset::OneAndTwo
        : Request.kind_ == Template::Document ? Preset::NarrowWide : Preset::One;
    auto Value = CWorkspaceManager::Blank( Request.name_, Request.icon_, Kind );
    const auto Folder = LocalPlace( Request.folder_.isEmpty() || Request.kind_ == Template::Books ? QDir::homePath() : Request.folder_ );
    if( Request.kind_ == Template::Terminal )
    {
        const auto Profile = RemotePanel::Profile( ConnectionProfiles(), Request.connection_ );
        const auto Root = Profile.isEmpty() ? "hc://" + Request.connection_ + "/" : "sftp://" + Request.connection_ + Profile["start"].toString( "/" );
        for( int Index = 0; Index < Value.panels_.size(); ++Index )
        {
            auto Tab = TabAt( { LocatorKind::Plugin, Root.toStdString() } );
            if( const auto Where = RemotePanel::ParsePath( Root ) ) Tab.location_ = *Where;
            if( Index < 2 ) hc::workspace::SetTerminal( Tab, { Request.connection_, Root, Profile.isEmpty() ? RemotePanel::PcLabel( Request.connection_ ) : Profile["name"].toString() } );
            Value.panels_[Index].tabs_ = { Tab };
        }
    }
    else
        for( auto& Panel : Value.panels_ ) Panel.tabs_ = { TabAt( Folder ) };
    if( Request.kind_ == Template::Books )
    {
        SizeBookPanels( Value.layout_ );
        auto& Left = Value.panels_[0].tabs_;
        Left[0].view_["system"] = BookSystem( true, Request.resumeLast_ );
        Value.panels_[1].tabs_[0].view_["system"] = BookSystem( false, false );
        if( Request.withFiles_ && !Request.folder_.isEmpty() )
        {
            auto Files = LocalPlace( Request.folder_ );
            if( Request.folder_.startsWith( "//" ) ) Files.kind_ = LocatorKind::Smb;
            Left.append( TabAt( Files ) );
        }
    }
    if( Request.kind_ == Template::Git )
    {
        auto& Tabs = Value.panels_[0].tabs_;
        auto History = Tabs[0];
        History.id_ = CWorkspaceManager::NewId();
        History.view_["system"] = QJsonObject{ { "kind", "git" }, { "path", Request.folder_ }, { "title", tr( "Git 이력" ) } };
        if( Request.withFiles_ ) Tabs.prepend( History );
        else Tabs = { History };
    }
    return Value;
}

QList<WorkspaceSetup> CWorkspaceUi::Setups() const
{
    QList<WorkspaceSetup> Result;
    for( const auto* Page : manager_->Pages() )
    {
        const auto Now = Page->Capture();
        WorkspaceSetup Item;
        Item.id_ = Now.id_;
        Item.name_ = Now.name_;
        Item.icon_ = Now.icon_;
        Item.layout_ = Now.layout_;
        Item.target_ = Now.target_;
        Item.fixed_ = Page->IsFixed();
        for( const auto& Panel : Now.panels_ )
        {
            const auto* Live = Page->IsOpened() ? Page->Panel( Panel.id_ ) : nullptr;
            Item.panels_.append( { Panel.id_, Panel.name_, Live ? Live->TabCount() : int( Panel.tabs_.size() ), false } );
        }
        Result.append( Item );
    }
    return Result;
}

namespace
{
QList<std::pair<QString, QString>> ClosedPairs( const WorkspaceSetup& Item )
{
    QList<std::pair<QString, QString>> Result;
    for( const auto& Gone : Item.closed_ ) Result.append( { Gone.id_, Gone.into_ } );
    return Result;
}

// 설정 화면에서 고친 배치를 아직 열지 않은 워크스페이스의 값에 옮긴다. 옮길 수 없으면 값을 그대로 두고 까닭을 돌려준다.
// 탭까지 닫는 패널은 Dropped 에 담는다.
QString Reshape( hc::workspace::Workspace& Value, const WorkspaceSetup& Item, QList<hc::workspace::Panel>& Dropped )
{
    const auto Ids = Item.layout_.Ids();
    const auto Lost = CPanelSet::Losing( Item.layout_, ClosedPairs( Item ) );
    const auto Changed = [] { return CPanelSet::tr( "그 사이에 패널이 바뀌어 배치를 바꾸지 않았습니다." ); };
    // 새 워크스페이스는 틀이 만든 패널을 닫은 것이라 적혀 있지 않다.
    for( const auto& Panel : std::as_const( Value.panels_ ) )
        if( !Item.isNew_ && !Ids.contains( Panel.id_ ) && std::ranges::find( Item.closed_, Panel.id_, &WorkspaceSetup::Closed::id_ ) == Item.closed_.end() ) return Changed();
    const auto Find = [&]( const QString& Id ) { return std::ranges::find( Value.panels_, Id, &hc::workspace::Panel::id_ ); };
    // 들어가지 못한 탭은 사라진다. 옮긴 뒤의 수를 먼저 센다. 새 패널에는 홈 폴더 탭이 하나 있다.
    QHash<QString, int> Tabs;
    for( const auto& Setup : Item.panels_ ) Tabs[Setup.id_] = 1;
    for( const auto& Panel : std::as_const( Value.panels_ ) ) Tabs[Panel.id_] = int( Panel.tabs_.size() );
    for( const auto& Gone : Item.closed_ )
    {
        if( Ids.contains( Gone.id_ ) || !Tabs.contains( Gone.id_ ) ) continue;
        const int Moved = Tabs.take( Gone.id_ );
        if( Lost.contains( Gone.id_ ) ) continue;
        if( !Tabs.contains( Gone.into_ ) ) return Changed();
        if( ( Tabs[Gone.into_] += Moved ) > CmpPanel::MaxTabs ) return CPanelSet::TooManyTabs( Tabs[Gone.into_] );
    }
    // 옮겨 갈 패널이 새로 생기는 것일 수 있으므로 만들기가 먼저다.
    for( const auto& Setup : Item.panels_ )
    {
        if( Find( Setup.id_ ) != Value.panels_.end() ) continue;
        hc::workspace::Panel New;
        New.id_ = Setup.id_;
        New.columnKey_ = QStringLiteral( "panel-" ) + Setup.id_;
        New.tabs_ = { TabAt( LocalPlace( QDir::homePath() ) ) };
        Value.panels_.append( New );
    }
    for( const auto& Gone : Item.closed_ )
    {
        const auto From = Find( Gone.id_ );
        if( Ids.contains( Gone.id_ ) || From == Value.panels_.end() ) continue;
        const auto Panel = *From;
        Value.panels_.erase( From );
        if( Lost.contains( Gone.id_ ) ) Dropped.append( Panel );
        else Find( Gone.into_ )->tabs_ += Panel.tabs_;
    }
    Value.panels_.removeIf( [&]( const auto& Panel ) { return !Ids.contains( Panel.id_ ); } );
    for( const auto& Setup : Item.panels_ ) if( const auto At = Find( Setup.id_ ); At != Value.panels_.end() ) At->name_ = Setup.name_;
    Value.layout_ = Item.layout_;
    Value.target_ = Item.target_;
    if( !Ids.contains( Value.activePanel_ ) ) Value.activePanel_ = Ids.value( 0 );
    return {};
}
}

void CWorkspaceUi::ApplySetups( const QList<WorkspaceSetup>& Items, hc::ui::UnsavedItems Approved )
{
    if( CmpPanel::Settling() ) return;
    QStringList Problems, Stay;
    bool Changed = false;
    // 지울 워크스페이스(panels_ 가 비었다)와 탭까지 닫을 패널.
    struct Loss { QString id_; QStringList panels_; };
    QList<Loss> Losses;
    for( const auto* Page : manager_->Pages() )
    {
        const auto Item = std::ranges::find_if( Items, [&]( const auto& Each ) { return !Each.isNew_ && Each.id_ == Page->Id(); } );
        if( Item == Items.end() ) Losses.append( { Page->Id(), {} } );
        else if( const auto Panels = CPanelSet::Losing( Item->layout_, ClosedPairs( *Item ) ); !Panels.isEmpty() ) Losses.append( { Page->Id(), Panels } );
    }
    // 설정 화면에서 답한 뒤에 고친 것은 사용자가 보지 못했다. 더 물을 것이 없을 때까지 묻고, 남기겠다고 한 것은 그대로 둔다.
    const auto Ask = [&] {
        for( bool Again = true; std::exchange( Again, false ); )
            for( const auto& Each : std::as_const( Losses ) )
            {
                const auto* Page = Stay.contains( Each.id_ ) ? nullptr : manager_->Find( Each.id_ );
                if( !Page || hc::ui::AllAnswered( Approved, unsaved( Page, Each.panels_ ) ) ) continue;
                const auto Title = Each.panels_.isEmpty() ? Page->Name() : QStringLiteral( "%1 · %2" ).arg( Page->Name(), CmpPanel::tr( "패널" ) );
                if( const auto Answer = AskLoss( Each.id_, Each.panels_, Title, QApplication::activeModalWidget() ? QApplication::activeModalWidget() : main_ ) ) Approved += *Answer;
                else
                {
                    Stay.append( Each.id_ );
                    Problems.append( QStringLiteral( "%1: %2" ).arg( Page->Name(), Each.panels_.isEmpty() ? tr( "저장하지 않은 내용이 있어 삭제하지 않았습니다." )
                        : CPanelSet::tr( "저장하지 않은 내용이 있어 배치를 바꾸지 않았습니다." ) ) );
                }
                Again = true;
            }
    };
    Ask();
    // 있던 것을 먼저 고친다. 복제는 고친 바탕에서 만든다.
    for( const auto& Item : Items )
    {
        auto* Page = Item.isNew_ ? nullptr : manager_->Find( Item.id_ );
        if( !Page ) continue;
        manager_->SetLook( Item.id_, Item.name_, Item.icon_ );
        auto Now = Page->Capture();
        QStringList Names, Wanted;
        for( const auto& Panel : Now.panels_ ) Names.append( Panel.id_ + '=' + Panel.name_ );
        for( const auto& Panel : Item.panels_ ) Wanted.append( Panel.id_ + '=' + Panel.name_ );
        Names.sort();
        Wanted.sort();
        if( !Stay.contains( Item.id_ ) && ( Names != Wanted || Now.layout_ != Item.layout_ || Now.target_ != Item.target_ ) )
        {
            if( Page->IsBuilt() )
            {
                if( const auto Why = reshape( Page, Item, Approved ); !Why.isEmpty() ) Problems.append( QStringLiteral( "%1: %2" ).arg( Page->Name(), Why ) );
            }
            else
            {
                QList<hc::workspace::Panel> Dropped;
                if( const auto Why = Reshape( Now, Item, Dropped ); !Why.isEmpty() ) Problems.append( QStringLiteral( "%1: %2" ).arg( Page->Name(), Why ) );
                else
                {
                    Page->Prepare( Now );
                    // 닫을 화면이 없다. 보관한 문서를 정리하고 폴더 탭은 닫은 탭으로 남긴다.
                    for( const auto& Panel : std::as_const( Dropped ) ) CmpPanel::DiscardSaved( main_, Item.id_, Panel.tabs_, Approved );
                    if( auto* Tabs = main_->Tabs() ) Tabs->Remember( CWorkspaceManager::ClosedTabs( Dropped ) );
                }
            }
            Changed = true;
        }
        if( Page->IsFixed() != Item.fixed_ )
        {
            Page->SetFixed( Item.fixed_ );
            Changed = true;
        }
    }
    // 배치를 바꾸며 물은 것이 있으면 그동안에도 고칠 수 있었다. 여기부터는 묻지 않으므로 답이 바뀌지 않는다.
    Losses.removeIf( []( const auto& Each ) { return !Each.panels_.isEmpty(); } );
    Ask();
    QStringList Gone;
    for( const auto* Page : manager_->Pages() )
        if( !Stay.contains( Page->Id() ) && std::ranges::none_of( Items, [&]( const auto& Item ) { return !Item.isNew_ && Item.id_ == Page->Id(); } ) ) Gone.append( Page->Id() );
    // 되돌리기를 기다리는 것이 새것의 자리를 막지 않게 한다.
    const auto News = std::ranges::count_if( Items, &WorkspaceSetup::isNew_ );
    if( News > manager_->Room() + Gone.size() ) FinishUndo();
    // 새것은 먼저 값만 모두 만들어 본다. 하나라도 만들지 못하면 지우기로 한 것도 남긴다.
    QHash<QString, hc::workspace::Workspace> Ready;
    QStringList Made;
    bool Failed = false;
    const auto Full = [&]( const QString& Name ) {
        Problems.append( tr( "%1: 워크스페이스는 %2개까지 만들 수 있습니다." ).arg( Name ).arg( CWorkspaceManager::MaxWorkspaces ) );
        Failed = true;
    };
    const auto Fail = [&]( const QString& Name, const QString& Why ) {
        Problems.append( Why.isEmpty() ? tr( "%1: 만들지 못했습니다." ).arg( Name ) : QStringLiteral( "%1: %2" ).arg( Name, Why ) );
        Failed = true;
    };
    for( auto Item : Items )
    {
        if( !Item.isNew_ ) continue;
        if( Made.size() >= manager_->Room() + Gone.size() ) { Full( Item.name_ ); continue; }
        CreateRequest Request;
        if( Item.create_ ) Request = *Item.create_;
        else
        {
            Request.kind_ = Template::Duplicate;
            Request.source_ = Item.source_;
        }
        // 설정 화면이 아는 패널 id 를 실제로 만든 것의 id 로 바꾼다. 복제한 것은 바탕과 id 가 같기 때문이다.
        auto Known = Item.made_;
        if( const auto* From = Item.create_ ? nullptr : manager_->Find( Item.source_ ) )
        {
            Known.clear();
            for( const auto& Panel : From->Capture().panels_ ) Known.append( Panel.id_ );
        }
        auto Value = Fill( Request );
        if( Value.panels_.isEmpty() ) { Fail( Item.name_, {} ); continue; }
        QHash<QString, QString> Ids;
        for( int Index = 0; Index < Known.size() && Index < Value.panels_.size(); ++Index ) Ids.insert( Known[Index], Value.panels_[Index].id_ );
        for( const auto& Panel : std::as_const( Item.panels_ ) ) if( !Ids.contains( Panel.id_ ) ) Ids.insert( Panel.id_, CWorkspaceManager::NewId() );
        // 복제한 뒤에 닫은 패널이 적혀 있지 않아도 바탕의 탭은 잃지 않는다.
        if( !Item.create_ )
            for( const auto& Id : std::as_const( Known ) )
                if( !Item.layout_.Contains( Id ) && std::ranges::find( Item.closed_, Id, &WorkspaceSetup::Closed::id_ ) == Item.closed_.end() )
                    Item.closed_.append( { Id, Item.layout_.Ids().value( 0 ) } );
        QStringList Panels;
        for( auto& Panel : Item.panels_ ) Panels.append( Panel.id_ = Ids.value( Panel.id_ ) );
        const auto Layout = CWorkspaceManager::Renamed( Item.layout_, Ids, Panels );
        if( !Layout ) { Fail( Item.name_, {} ); continue; }
        Item.layout_ = *Layout;
        for( auto& Gone : Item.closed_ )
        {
            Gone.id_ = Ids.value( Gone.id_ );
            Gone.into_ = Ids.value( Gone.into_ );
        }
        Item.target_ = Ids.value( Item.target_ );
        QList<hc::workspace::Panel> Dropped;
        if( const auto Why = Reshape( Value, Item, Dropped ); !Why.isEmpty() ) { Fail( Item.name_, Why ); continue; }
        // '켤 때 열기' 설정이 새 워크스페이스를 가리킬 수 있으므로 설정 화면이 정한 id 를 쓴다.
        Value.id_ = Item.id_;
        Value.name_ = Item.name_;
        Value.icon_ = Item.icon_;
        Made.append( Item.id_ );
        Ready.insert( Item.id_, Value );
    }
    if( Failed )
        for( const auto& Id : std::exchange( Gone, {} ) )
        {
            Stay.append( Id );
            Problems.append( tr( "%1: 새 워크스페이스를 만들지 못해 삭제하지 않았습니다." ).arg( manager_->Find( Id )->Name() ) );
        }
    // 들어갔거나 고친 빠른 보기의 답은 무엇이든 더하거나 빼기 전에 받는다. 닫지 못하면 그 워크스페이스는 그대로 둔다.
    QStringList Refused;
    for( const auto& Id : std::as_const( Gone ) )
        if( const auto* Page = manager_->Find( Id ); Page && Page->IsOpened() && !Page->Panels()->SettleQuick( Approved ).isEmpty() ) Refused.append( Id );
    // 기다리는 동안 다른 것을 더 고친 워크스페이스도 둔다.
    Gone.removeIf( [&]( const QString& Id ) {
        const auto* Page = manager_->Find( Id );
        if( !Page ) return true;
        if( !Refused.contains( Id ) && hc::ui::AllAnswered( Approved, unsaved( Page ) ) ) return false;
        Stay.append( Id );
        Problems.append( QStringLiteral( "%1: %2" ).arg( Page->Name(), tr( "저장하지 않은 내용이 있어 삭제하지 않았습니다." ) ) );
        return true;
    } );
    QStringList Order;
    int Leaving = int( Gone.size() );
    for( const auto& Item : Items )
    {
        if( !Item.isNew_ )
        {
            if( manager_->Find( Item.id_ ) ) Order.append( Item.id_ );
            continue;
        }
        if( !Ready.contains( Item.id_ ) ) continue;
        auto* Page = manager_->Add( Ready.value( Item.id_ ), -1, Leaving );
        // 지우지 않기로 해 자리가 모자라면 넘치는 것만 만들지 않는다.
        if( !Page ) { Full( Item.name_ ); continue; }
        if( Item.fixed_ ) Page->SetFixed( true );
        Order.append( Page->Id() );
    }
    // 지울 것은 새것이 생긴 뒤에 뺀다.
    auto& App = main_->Windows();
    for( const auto& Id : std::as_const( Gone ) )
    {
        const auto* Page = manager_->Find( Id );
        if( !Page ) continue;
        const auto Name = Page->Name();
        if( auto* Window = App.Showing( Id ); Window && ( Window != main_ || !App.CanDetach( Id, main_ ) ) )
        {
            // 설정 창의 부모를 닫으면 적용 중인 대화상자도 함께 사라진다.
            if( Window == main_ && QApplication::activeModalWidget() )
            {
                Problems.append( tr( "%1: 설정을 닫은 뒤 이 창에서 삭제하세요." ).arg( Name ) );
                continue;
            }
            if( App.DeleteShowing( Id, main_, Approved ) ) continue;
        }
        else if( manager_->Remove( Id ) && discard( Id, Approved ) ) continue;
        Problems.append( tr( "%1: 삭제하지 못했습니다." ).arg( Name ) );
    }
    // 삭제가 거부되어 자리가 모자라면 이번에 만든 항목만 뒤에서부터 되돌린다.
    for( auto It = Made.crbegin(); manager_->Room() < 0 && It != Made.crend(); ++It )
        if( auto* Page = manager_->Find( *It ) )
        {
            const auto Name = Page->Name();
            if( manager_->Remove( *It ) && discard( *It ) ) Full( Name );
        }
    // 지우지 않은 것은 있던 자리에 둔다.
    for( const auto* Page : manager_->Pages() ) if( !Order.contains( Page->Id() ) ) Order.insert( qMin( manager_->IndexOf( Page->Id() ), int( Order.size() ) ), Page->Id() );
    manager_->Reorder( Order );
    // 이름이나 순서가 그대로면 관리자가 알리지 않는다.
    if( Changed ) emit manager_->List()->changed();
    Refresh();
    if( !Problems.isEmpty() ) hc::ui::MessageDialog::warning( QApplication::activeModalWidget() ? QApplication::activeModalWidget() : main_, tr( "워크스페이스" ), tr( "바꾸지 못한 것이 있습니다.\n%1" ).arg( Problems.join( '\n' ) ) );
}

QString CWorkspaceUi::reshape( CWorkspacePage* Page, const WorkspaceSetup& Item, const hc::ui::UnsavedItems& Approved )
{
    auto* Set = Page->Panels();
    QList<CPanelSet::Seat> Seats;
    for( const auto& Panel : Item.panels_ )
    {
        CPanelSet::Seat Seat;
        Seat.id_ = Panel.id_;
        Seat.name_ = Panel.name_;
        Seats.append( Seat );
    }
    if( Page->Tree()->Layout() != Item.layout_ )
        if( const auto Why = Set->Reshape( Item.layout_, Seats, ClosedPairs( Item ), Approved ); !Why.isEmpty() ) return Why;
    for( const auto& Panel : Item.panels_ ) if( auto* Each = Page->Panel( Panel.id_ ) ) Set->Rename( Each, Panel.name_ );
    Set->Pin( Item.target_.isEmpty() ? nullptr : Page->Panel( Item.target_ ) );
    return {};
}

void CWorkspaceUi::Create()
{
    if( manager_->Count() >= CWorkspaceManager::MaxWorkspaces ) { notice( tr( "워크스페이스는 %1개까지 만들 수 있습니다." ).arg( CWorkspaceManager::MaxWorkspaces ) ); return; }
    CWorkspaceCreateDialog Dialog( Options(), main_ );
    if( Dialog.exec() != QDialog::Accepted ) return;
    const auto Request = Dialog.Result();
    const auto Id = Make( Request );
    if( Id.isEmpty() ) { notice( tr( "워크스페이스를 만들지 못했습니다." ) ); return; }
    main_->Windows().Select( Id, main_ );
}

void CWorkspaceUi::Rename( const QString& Id )
{
    const auto* Page = manager_->Find( Id );
    if( !Page ) return;
    CWorkspaceRenameDialog Dialog( describe( Page, manager_->IndexOf( Id ) + 1 ), main_ );
    if( Dialog.exec() == QDialog::Accepted ) manager_->SetLook( Id, Dialog.Name(), Dialog.Icon() );
}

void CWorkspaceUi::Duplicate( const QString& Id )
{
    CreateRequest Request;
    Request.kind_ = Template::Duplicate;
    Request.source_ = Id;
    if( const auto Made = Make( Request ); !Made.isEmpty() ) main_->Windows().Select( Made, main_ );
}

hc::ui::UnsavedItems CWorkspaceUi::unsaved( const CWorkspacePage* Page, const QStringList& Panels ) const
{
    auto Result = main_->Drafts() ? main_->Drafts()->Held( Page, Panels ) : hc::ui::UnsavedItems{};
    if( Page->IsOpened() )
        for( const auto* Panel : Page->Panels()->Shown() )
            if( Panels.isEmpty() || Panels.contains( Panel->Id() ) )
                for( int Index = 0; Index < Panel->TabCount(); ++Index ) Result += Panel->UnsavedOf( Index );
    return Result;
}

std::optional<hc::ui::UnsavedItems> CWorkspaceUi::AskLoss( const QString& Workspace, const QStringList& Panels, const QString& Title, QWidget* Parent, bool Confirm ) const
{
    const auto* Page = manager_->Find( Workspace );
    if( !Page ) return hc::ui::UnsavedItems{};
    // 묻는 동안 고친 것은 확인을 받은 것이 아니다. 목록을 먼저 구한다.
    const auto Lost = unsaved( Page, Panels );
    const auto Work = Running( Workspace, Panels );
    if( Work.isEmpty() && !Confirm ) return Lost;
    auto Value = describe( Page, manager_->IndexOf( Workspace ) + 1 );
    Value.name_ = Title;
    if( !Panels.isEmpty() ) Value.panels_.removeIf( [&]( const auto& Panel ) { return !Panels.contains( Panel.id_ ); } );
    CWorkspaceDeleteDialog Dialog( Value, Work, Parent );
    if( Dialog.exec() != QDialog::Accepted ) return std::nullopt;
    return Lost;
}

QList<RunningItem> CWorkspaceUi::Running( const QString& Workspace, const QStringList& Panels ) const
{
    const auto Within = [&]( const CmpPanel* Panel ) { return Panels.isEmpty() || Panels.contains( Panel->Id() ); };
    QList<RunningItem> Result;
    auto* Jobs = Workspace.isEmpty() ? bridge_->FileJobs() : nullptr;
    const auto Closing = Jobs ? Jobs->ClosingJobs() : QList<hc::operations::JobSnapshot>{};
    for( const auto* Page : manager_->Pages() )
    {
        if( !Workspace.isEmpty() && Page->Id() != Workspace ) continue;
        if( Jobs )
            for( const auto& Job : Closing )
            {
                const auto* From = Jobs->JobPlace( Job.id_ );
                // 그 워크스페이스를 지웠으면 지금 것에 적는다.
                const auto Owner = From && manager_->Find( From->workspace_ ) ? From->workspace_ : manager_->Current()->Id();
                if( Owner != Page->Id() ) continue;
                const auto Into = QString::fromStdString( Job.metadata_.destination_ );
                const auto Name = QDir::cleanPath( QDir::fromNativeSeparators( Into ) ).section( '/', -1 );
                const auto Kind = Job.metadata_.kind_;
                const auto What = !Name.isEmpty() && IsCopy( Kind ) ? tr( "%1 복사 중" ).arg( CTabManager::Toward( Name ) )
                    : !Name.isEmpty() && IsMove( Kind ) ? tr( "%1 이동 중" ).arg( CTabManager::Toward( Name ) )
                    : Job.metadata_.label_.empty() ? tr( "파일 작업 중" ) : QString::fromStdString( Job.metadata_.label_ );
                Result.append( { RunningItem::Kind::Copy, Page->Id(), Page->Icon(), Page->Name(), QStringLiteral( "%1 · %2%" ).arg( What ).arg( Percent( Job ) ) } );
            }
        if( const int Held = Workspace.isEmpty() || !main_->Drafts() ? 0 : CWorkspaceDrafts::TabsOf( main_->Drafts()->Held( Page, Panels ) ) )
            Result.append( { RunningItem::Kind::Document, Page->Id(), "document", tr( "아직 다시 열지 않은 탭" ), tr( "저장하지 않은 내용 %1개가 있으며 삭제하면 사라집니다" ).arg( Held ) } );
        if( !Page->IsOpened() ) continue;
        if( !Workspace.isEmpty() )
        {
            QStringList Titles;
            int Unsaved = 0;
            for( const auto* Panel : Page->Panels()->Shown() )
                for( int Index = 0; Within( Panel ) && Index < Panel->TabCount(); ++Index )
                    if( Panel->DescribeWork( Index ).unsaved_ )
                    {
                        ++Unsaved;
                        if( const auto Name = Panel->DescribeTab( Index ).title_; !Titles.contains( Name ) ) Titles.append( Name );
                    }
            if( Unsaved ) Result.append( { RunningItem::Kind::Document, Page->Id(), "document", Titles.join( ", " ), tr( "저장하지 않은 내용 %1개가 있으며 삭제하면 사라집니다" ).arg( Unsaved ) } );
        }
        QStringList Names;
        int Count = 0;
        for( const auto* Panel : Page->Panels()->Shown() )
            for( int Index = 0; Within( Panel ) && Index < Panel->TabCount(); ++Index )
                if( Panel->DescribeWork( Index ).shell_ )
                {
                    ++Count;
                    if( const auto Name = Panel->DescribeTab( Index ).title_; !Names.contains( Name ) ) Names.append( Name );
                }
        if( !Count ) continue;
        if( Workspace.isEmpty() ) Result.append( { RunningItem::Kind::Shell, Page->Id(), Page->Icon(), Page->Name(), tr( "셸 %1개 실행 중" ).arg( Count ) } );
        else Result.append( { RunningItem::Kind::Shell, Page->Id(), "terminal", Names.join( ", " ), tr( "셸 %1개가 실행 중이며 삭제하면 끝납니다" ).arg( Count ) } );
    }
    return Result;
}

void CWorkspaceUi::Delete( const QString& Id )
{
    auto& App = main_->Windows();
    const auto* Page = manager_->Find( Id );
    if( !Page ) return;
    if( App.Closing() || CmpPanel::Settling() ) { notice( tr( "%1: 삭제하지 못했습니다." ).arg( Page->Name() ) ); return; }
    if( manager_->Count() < 2 ) { notice( tr( "마지막 워크스페이스는 삭제할 수 없습니다." ) ); return; }
    const auto Name = Page->Name();
    // 답을 받은 뒤에만 닫는다. 취소하면 셸도 고치던 내용도 그대로다.
    const auto* Shown = App.Showing( Id );
    const bool CloseWindow = Shown && ( Shown != main_ || !App.CanDetach( Id, main_ ) );
    const bool Busy = !Running( Id ).isEmpty();
    hc::ui::UnsavedItems Approved;
    if( Busy || CloseWindow )
    {
        // 묻거나 뷰어의 답을 기다리는 동안 더 고친 것은 사용자가 보지 못했다. 답이 지금 내용을 모두 덮을 때까지 묻는다.
        do
        {
            const auto Answer = AskLoss( Id, {}, Name, main_, CloseWindow );
            Page = manager_->Find( Id );
            if( !Answer || !Page ) return;
            Approved += *Answer;
            if( !hc::ui::AllAnswered( Approved, unsaved( Page ) ) ) continue;
            // 목록에서 빼기 전에 빠른 보기의 답을 받는다. 그 문서를 더 고쳤으면 아무것도 바꾸지 않는다.
            if( Page->IsOpened() && !Page->Panels()->SettleQuick( Approved ).isEmpty() ) return;
            Page = manager_->Find( Id );
            if( !Page ) return;
        } while( !hc::ui::AllAnswered( Approved, unsaved( Page ) ) );
    }
    if( CloseWindow )
    {
        if( App.DeleteShowing( Id, main_, Approved ) ) return;
    }
    else if( manager_->Remove( Id ) )
    {
        if( Busy ) discard( Id, Approved );
        else App.UndoDelete( Id, main_, Name );
        return;
    }
    notice( tr( "%1: 삭제하지 못했습니다." ).arg( Name ) );
}

bool CWorkspaceUi::discard( const QString& Id, const hc::ui::UnsavedItems& Approved )
{
    const auto Closed = manager_->RemovedTabs( Id );
    const auto Why = manager_->Discard( Id, Approved );
    if( const auto* Page = manager_->Find( Id ) )
    {
        // 지운 것이 말없이 돌아오지 않게 한다.
        if( !Why.isEmpty() ) main_->statusBar()->showMessage( tr( "‘%1’ 워크스페이스를 다시 표시했습니다. %2" ).arg( Page->Name(), Why ), 10000 );
        return false;
    }
    // 폴더 탭은 '닫은 탭 다시 열기'로 되살린다.
    if( auto* Tabs = main_->Tabs() ) Tabs->Remember( Closed );
    return true;
}

void CWorkspaceUi::updateUndoHeight()
{
    auto* Status = main_->statusBar();
    if( fm::style::themeColorsFor( main_ ).isPaperFluent() )
        Status->setFixedHeight( undo_->isHidden() ? 24 : undo_->sizeHint().height() + 5 );
}

void CWorkspaceUi::FinishUndo() { if( undo_ ) undo_->Finish(); }

void CWorkspaceUi::Manage() { main_->ShowSearchSettings( "workspaces" ); }

bool CWorkspaceUi::ConfirmQuit( bool Exiting )
{
    if( asking_ ) return false;
    auto Work = Running();
    if( const auto* Background = hc::rules::BackgroundController::Instance(); Exiting && Background && Background->HasAssignedJobs() )
        Work.append( { RunningItem::Kind::Copy, manager_->Current()->Id(), "network", tr( "원격 작업" ), tr( "다른 PC에서 맡긴 작업이 중지됩니다" ) } );
    // 답과 함께 넘길 것은 묻기 전에 읽는다. 창이 떠 있는 동안 고친 것은 답한 내용이 아니다.
    const auto Papers = bridge_->Viewers()->Losing();
    const auto Values = main_->Drafts() ? main_->Drafts()->Losing() : QList<CWorkspaceDrafts::LostValue>{};
    auto Lost = Papers;
    Lost.removeIf( [this]( const auto& Item ) { return main_->Windows().answeredClose( Item.content_ ); } );
    for( const auto& Item : Values ) Lost.append( { Item.view_, Item.name_ } );
    // 다음에 켤 때 탭을 열지 않으면, 아직 다시 열지 않은 탭에 보관해 둔 것도 열 곳이 없어진다.
    if( auto* Drafts = main_->KeepsSession() ? nullptr : main_->Drafts() )
        for( const auto* Page : manager_->Pages() )
            if( const int Held = CWorkspaceDrafts::TabsOf( Drafts->Held( Page, {}, true ) ) )
                Work.append( { RunningItem::Kind::Document, Page->Id(), "document", Page->Name(), tr( "다시 열지 않은 탭에 저장하지 않은 내용 %1개" ).arg( Held ) } );
    if( Work.isEmpty() && Lost.isEmpty() )
    {
        if( !Papers.isEmpty() ) bridge_->Viewers()->Drop( Papers );
        return true;
    }
    for( const auto& Item : Lost )
    {
        const auto* Page = manager_->Owner( Item.view_ );
        if( !Page ) Page = manager_->Current();
        Work.append( { RunningItem::Kind::Document, Page->Id(), "document", Page->Name(), tr( "%1 · 고친 내용을 보관할 수 없음" ).arg( Item.name_ ) } );
    }
    const QScopedValueRollback<bool> Asking( asking_, true );
    auto& App = main_->Windows();
    for( auto& Item : Work )
        if( auto* Owner = App.Showing( Item.workspace_ ) ) Item.otherWindow_ = Owner != main_;
    CQuitDialog Dialog( Work, main_, int( App.All().size() ) );
    connect( &Dialog, &CQuitDialog::showRequested, this, [this]( const QString& Id ) {
        // 트레이에서 끝내기를 골랐으면 창이 숨어 있다.
        if( const auto* Background = hc::rules::BackgroundController::Instance(); Background && !main_->isVisible() && Background->open_ ) Background->open_();
        auto* Owner = main_->Windows().Showing( Id );
        main_->Windows().Select( Id, Owner ? Owner : main_ );
    }, Qt::QueuedConnection );
    main_->Unfold();
    if( Dialog.exec() != QDialog::Accepted ) return false;
    // 모두 답한 뒤에야 버린다. 그 전에 그만두면 아무것도 바뀌지 않는다.
    if( !Papers.isEmpty() || !Values.isEmpty() )
    {
        bridge_->Viewers()->Drop( Papers );
        if( auto* Drafts = main_->Drafts() ) Drafts->Drop( Values );
    }
    return true;
}
