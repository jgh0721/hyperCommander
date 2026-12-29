#include "stdafx.h"
#include "tabManager.hpp"

/// 모듈

/// UIs
#include "soloMode.hpp"
#include "panelCommands.hpp"
#include "panelTree.hpp"
#include "tabTransfer.hpp"
#include "workspaceManager.hpp"
#include "workspacePage.hpp"
#include "workspaceUi.hpp"
#include "tabGroupDialogs.hpp"
#include "Components/cmpView.hpp"
#include "Components/documentPage.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/menuIcons.hpp"
#include "UniqueLibs/tabs/tabSettings.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/Glyphs.h>
#include <fmstyle/StyleProps.h>
#include <fmstyle/TabMarks.h>
#include <fmwidgets/Menu.h>
#include <fmwidgets/PanelTabStrip.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QLayout>
#include <QDrag>
#include <QDragEnterEvent>
#include <QLoggingCategory>
#include <QMimeData>
#include <QStatusBar>
#include <QTabBar>
#include <QMouseEvent>
#include <QToolButton>
#include <QToolTip>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY( lcTabManager, "hc.ui.tabs.manager" )

namespace
{
using hc::ui::TabCrumbs;
using hc::ui::TabRow;
using hc::workspace::TabLockKind;
using hc::workspace::TabState;

constexpr int MenuWidth = 336, WideMenuWidth = 400, ColorMenuWidth = 240, HoverDelay = 600, MaxTabs = CmpPanel::MaxTabs;
const auto TabMime = QStringLiteral( "application/x-hypercommander-tab" );

CWorkspaceUi* WorkspaceUi(const QObject* Source)
{
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    auto* Owner = Bridge ? Bridge->For(Source) : nullptr;
    return Owner ? Owner->Workspaces() : nullptr;
}

QString KeyText( const QString& Id )
{
    const auto Keys = hc::ui::CommandKeys( TyStCommandMgr::GetInstance()->Retrieve(), Id );
    return Keys.isEmpty() ? QString{} : Keys.first().toString( QKeySequence::NativeText ).replace( "Backtab", "Tab" );
}
// 메뉴 글자에 그대로 보일 이름. '&' 는 글자 키가 아니고, 탭 문자는 오른쪽 글과 나누는 자리다.
QString Plain( const QString& Text ) { return QString( Text ).replace( '&', "&&" ).replace( '\t', ' ' ); }
// '으로' 또는 '로'.
QString DirectionParticle( const QString& Name )
{
    // 번역한 화면의 문장에는 조사가 없다. 빈 번역은 번역하지 않은 것으로 치므로, 번역이 있는지만 본다.
    return CTabManager::tr( "로" ) != QStringLiteral( "로" ) ? QString{} : hc::ui::DirectionParticle( Name );
}
// 메뉴 창에는 그림자 자리도 들어 있다. 보이는 판의 너비를 맞춘다.
void SetPanelWidth( QMenu* Menu, int Width )
{
    const auto Shadow = Menu->contentsMargins();
    Menu->setMinimumWidth( Width + Shadow.left() + Shadow.right() );
}
QString GroupCount( const hc::tabs::Group& Group )
{
    const auto Left = CTabManager::tr( "왼쪽 %1" ).arg( Group.left_.size() ), Right = CTabManager::tr( "오른쪽 %1" ).arg( Group.right_.size() );
    return Group.right_.isEmpty() ? Left : Group.left_.isEmpty() ? Right : Left + QStringLiteral( " · " ) + Right;
}
}

QString CTabManager::Toward( const QString& PanelName ) { return PanelName + DirectionParticle( PanelName ); }

CTabManager::CTabManager( QMainWindow* Window, CSoloMode* Solo, CPanelSet* Set )
    : QObject( Window ), window_( Window ), solo_( Solo ), set_( Set )
{
    setObjectName( "hc.tabManager" );
    // 끌기를 시작한 뒤 필터를 붙이면 창과 목록이 먼저 설치한 필터보다 앞서 이벤트를 가로챈다.
    // 탭 줄과 본문을 한 곳에서 살피고 다른 창의 끌기는 그대로 둔다.
    qApp->installEventFilter( this );
    switcher_ = new hc::ui::TabSwitcher( Window );
    hover_.setSingleShot( true );
    hover_.setInterval( HoverDelay );
    connect( &hover_, &QTimer::timeout, this, [this] {
        if( const int Index = hoverPanel_ ? hoverPanel_->FindTab( hoverTab_ ) : -1; Index >= 0 ) hoverPanel_->ActivateTab( Index );
    } );
    const auto AddSection = [this]( const char* Name, const QString& Title, int Width, auto Fill ) {
        auto* Menu = new fm::ui::Menu( Title, window_ );
        Menu->setObjectName( QStringLiteral( "hc.menu." ) + Name );
        SetPanelWidth( Menu, Width );
        sections_.insert( Name, Menu );
        connect( Menu, &QMenu::aboutToShow, this, [Menu, Fill] { Menu->clear(); Fill( Menu ); } );
    };
    const auto Current = [this]( auto Fill ) {
        return [this, Fill]( QMenu* Menu ) {
            auto* Panel = set_->Active();
            ( this->*Fill )( Menu, Panel, Panel->DescribeTab( Panel->CurrentTabIndex() ).id_ );
        };
    };
    AddSection( "tabColor", tr( "색" ), ColorMenuWidth, Current( &CTabManager::fillColor ) );
    AddSection( "tabLock", tr( "잠금" ), WideMenuWidth, Current( &CTabManager::fillLock ) );
    AddSection( "tabRecent", tr( "최근에 닫은 탭" ), WideMenuWidth, [this]( QMenu* Menu ) { fillRecent( Menu ); } );
    AddSection( "tabGroups", tr( "탭 묶음" ), MenuWidth, [this]( QMenu* Menu ) { fillGroups( Menu ); } );
}

CPanelCommands* CTabManager::Commands() const
{
    if( !set_ ) return nullptr;
    if( auto* Existing = set_->findChild<CPanelCommands*>( QString(), Qt::FindDirectChildrenOnly ) ) return Existing;
    CPanelCommands::Hooks Hooks;
    auto* Page = qobject_cast<CWorkspacePage*>( set_->parent() );
    Hooks.workspace_ = Page ? Page->Id() : QUuid::createUuid().toString( QUuid::WithoutBraces );
    if( Page && Page->Manager() )
    {
        // 패널 명령은 페이지와 함께 움직인다. 실행할 때마다 지금 창을 찾는다.
        Hooks.entries_ = [Page] {
            auto* Ui = WorkspaceUi(Page->Manager());
            return Ui ? Ui->Entries() : QList<CPanelCommands::Entry>{};
        };
        Hooks.newProblem_ = [Page] {
            auto* Manager = Page->Manager();
            return Manager && Manager->Count() < CWorkspaceManager::MaxWorkspaces ? QString{} : tr( "워크스페이스는 32개까지 만들 수 있습니다." );
        };
        Hooks.transfer_ = [Page]( const CPanelCommands::Plan& Request ) {
            const QPointer<CWorkspaceManager> Manager = Page->Manager();
            if( !Manager ) return tr( "보낼 탭이나 받을 패널이 닫혔습니다." );
            const auto Error = CTabTransfer::Dispatch( Manager, Request );
            if( Manager ) if( auto* Ui = WorkspaceUi(Manager) ) Ui->Refresh();
            return Error;
        };
    }
    Hooks.key_ = KeyText;
    auto* Commands = new CPanelCommands( set_, solo_, std::move( Hooks ) );
    connect( Commands, &CPanelCommands::notice, this, &CTabManager::message );
    connect( Commands, &CPanelCommands::transferred, this, &CTabManager::tabsOpened );
    return Commands;
}

void CTabManager::Bind( CmpPanel* Panel )
{
    auto* Strip = Panel->TabStrip();
    if( !Strip ) return;
    auto* Tabs = Strip->tabBar();
    Strip->listButton()->show();
    // 시작할 때 두 번째 패널의 단독 모드 줄도 붙은 다음에 머리를 만든다.
    QTimer::singleShot( 0, this, [this] { Commands(); } );
    Panel->setAcceptDrops( true );
    connect( Strip, &fm::ui::PanelTabStrip::tabListRequested, this, [this, Panel] { OpenList( Panel ); } );
    connect( Strip, &fm::ui::PanelTabStrip::closeTabRequested, this, [this, Panel]( int Index ) {
        const auto Rule = hc::tabs::CurrentSettings().middleClick_;
        if( Rule == "close" ) Panel->RequestCloseTab( Index );
        else if( Rule == "duplicate" ) { Panel->DuplicateTab( Index ); emit tabsOpened(); }
    } );
    connect( Tabs, &QTabBar::tabBarDoubleClicked, this, [this, Panel]( int Index ) {
        if( Index < 0 ) return;
        const auto Rule = hc::tabs::CurrentSettings().doubleClick_;
        if( Rule == "solo" ) { if( solo_->Active() ) solo_->ShowBoth(); else solo_->ShowOnly( Panel ); }
        else if( Rule == "close" ) Panel->RequestCloseTab( Index );
        // 두 번째 누름을 떼는 신호가 새로 뜬 창에 가지 않게 다음 차례에 연다.
        else if( Rule == "rename" ) QTimer::singleShot( 0, this, [this, Guard = QPointer<CmpPanel>( Panel ), Id = Panel->DescribeTab( Index ).id_] {
            if( Guard && CPanelSet::Owner( Guard ) == set_ ) OpenName( Guard, Guard->FindTab( Id ) );
        } );
        else if( Rule == "lock" ) run( "hc.tab.lock", Panel, Index );
    } );
    connect( Strip, &fm::ui::PanelTabStrip::emptyDoubleClicked, this, [this, Panel] {
        if( hc::tabs::CurrentSettings().emptyDoubleClick_ == "newTab" ) run( "hc.tab.new", Panel, Panel->CurrentTabIndex() );
    } );
    connect( Strip, &fm::ui::PanelTabStrip::emptyMenuRequested, this, [this, Panel]( const QPoint& At ) { OpenStripMenu( Panel, At ); } );
    Tabs->setContextMenuPolicy( Qt::CustomContextMenu );
    connect( Tabs, &QWidget::customContextMenuRequested, this, [this, Panel, Tabs]( const QPoint& At ) {
        if( const int Index = Tabs->tabAt( At ); Index >= 0 ) OpenTabMenu( Panel, Index, Tabs->mapToGlobal( At ), false );
        else OpenStripMenu( Panel, Tabs->mapToGlobal( At ) );
    } );
    connect( Strip, &fm::ui::PanelTabStrip::tabDragRequested, this, [this, Panel]( int Index ) { startDrag( Panel, Index ); } );
    for( QWidget* Target : { static_cast<QWidget*>( Strip ), static_cast<QWidget*>( Tabs ) } )
    {
        Target->setAcceptDrops( true );
    }
    connect( Panel, &CmpPanel::sigTabClosed, this, [this, Panel]( const TabState& Tab, int Index ) {
        const int Keep = hc::tabs::CurrentSettings().closedCount_;
        const auto* Owner = CPanelSet::Owner( Panel );
        auto& Closed = !Owner || Owner == set_ ? closed_ : closedElsewhere_[Owner];
        Closed.prepend( { Tab, Panel, Index } );
        if( Closed.size() > Keep ) Closed.resize( Keep );
        RefreshSections();
    } );
    connect( Panel, &CmpPanel::sigTabsChanged, this, [this] { if( list_ ) list_->Refresh(); } );
}

void CTabManager::Release( CmpPanel* Panel )
{
    // 떠 있는 목록과 전환 창은 없어질 패널의 탭을 보이고 있을 수 있다.
    if( list_ ) list_->close();
    if( switcher_->Active() ) switcher_->Cancel();
    if( menuPanel_ == Panel && menu_ ) menu_->close();
    if( pressedPanel_ == Panel ) pressedPanel_.clear();
    if( hoverPanel_ == Panel ) clearDrop();
    if( dropPanel_ == Panel ) dropPanel_.clear();
    if( dragPanel_ == Panel )
    {
        // 끌던 탭의 패널이 없어진다. startDrag 가 돌아와서 이 값을 보고 그만둔다.
        dragPanel_.clear();
        QDrag::cancel();
    }
}

QList<CTabManager::ClosedTab> CTabManager::Detach( CWorkspacePage* Page )
{
    auto* Set = Page ? Page->Panels() : nullptr;
    if( !Set ) return {};
    if( auto* Commands = Set->findChild<CPanelCommands*>( QString(), Qt::FindDirectChildrenOnly ) )
        disconnect( Commands, nullptr, this, nullptr );
    for( auto* Panel : Set->Panels() )
    {
        Release( Panel );
        disconnect( Panel, nullptr, this, nullptr );
        if( auto* Strip = Panel->TabStrip() )
        {
            disconnect( Strip, nullptr, this, nullptr );
            disconnect( Strip->tabBar(), nullptr, this, nullptr );
        }
    }
    if( Set != set_ ) return closedElsewhere_.take( Set );
    Leave();
    return std::exchange( closed_, {} );
}

void CTabManager::Attach( CWorkspacePage* Page, QList<ClosedTab> History )
{
    auto* Set = Page ? Page->Panels() : nullptr;
    if( !Set ) return;
    if( auto* Commands = Set->findChild<CPanelCommands*>( QString(), Qt::FindDirectChildrenOnly ) )
    {
        connect( Commands, &CPanelCommands::notice, this, &CTabManager::message, Qt::UniqueConnection );
        connect( Commands, &CPanelCommands::transferred, this, &CTabManager::tabsOpened, Qt::UniqueConnection );
    }
    if( Set == set_ )
    {
        closed_ = std::move( History );
        RefreshSections();
    }
    else
    {
        closedElsewhere_[Set] = std::move( History );
        connect( Set, &QObject::destroyed, this, [this]( QObject* Gone ) { closedElsewhere_.remove( Gone ); } );
    }
}

void CTabManager::Use( CSoloMode* Solo, CPanelSet* Set )
{
    if( !Set )
    {
        qApp->removeEventFilter( this );
        hover_.stop();
        set_ = nullptr;
        solo_ = nullptr;
        closed_.clear();
        closedElsewhere_.clear();
        return;
    }
    if( Set == set_ ) { solo_ = Solo; return; }
    if( set_ ) closedElsewhere_[set_] = std::exchange( closed_, {} );
    solo_ = Solo;
    set_ = Set;
    if( const auto Known = closedElsewhere_.constFind( Set ); Known != closedElsewhere_.cend() ) closed_ = closedElsewhere_.take( Set );
    else connect( Set, &QObject::destroyed, this, [this]( QObject* Gone ) { closedElsewhere_.remove( Gone ); } );
    RefreshSections();
}

void CTabManager::Remember( const QList<TabState>& Tabs )
{
    for( auto It = Tabs.crbegin(); It != Tabs.crend(); ++It ) closed_.prepend( { *It, {}, MaxTabs } );
    if( const int Keep = hc::tabs::CurrentSettings().closedCount_; closed_.size() > Keep ) closed_.resize( Keep );
    RefreshSections();
}

void CTabManager::Leave()
{
    if( list_ ) list_->close();
    if( switcher_->Active() ) switcher_->Cancel();
    if( menu_ ) menu_->close();
    // 탭을 끌고 온 채로 바꾸는 중일 수 있다. 끌기는 이어지고, 놓을 곳은 새로 앞에 온 화면에서 다시 고른다. 끌던 탭의 패널이
    // 없어질 때만 Release 가 그만둔다.
    clearDrop();
    dropPanel_.clear();
}

CmpPanel* CTabManager::panelOf( const QObject* Widget ) const
{
    for( auto* Panel : set_->Shown() )
        if( auto* Strip = Panel->TabStrip(); Strip && ( Widget == Strip || Widget == Strip->tabBar() ) ) return Panel;
    return nullptr;
}

void CTabManager::activate( CmpPanel* Panel )
{
    if( Panel ) emit panelRequested( Panel );
}

void CTabManager::message( const QString& Text ) const { window_->statusBar()->showMessage( Text, 8000 ); }

void CTabManager::overflow( const CmpPanel* Panel ) const
{
    message( tr( "%1에는 탭을 %2개까지 열 수 있습니다." ).arg( set_->DisplayName( Panel ) ).arg( MaxTabs ) );
}

// ---------------------------------------------------------------- 명령

bool CTabManager::Handles( const QString& Id )
{
    static const QSet<QString> Ids{ "hc.tab.menu", "hc.tab.list", "hc.tab.reopen", "hc.tab.openFolder", "hc.tab.openFolderOther", "hc.tab.openDocument", "hc.tab.openParent",
        "hc.tab.sendTo", "hc.tab.moveToOther", "hc.tab.copyToOther", "hc.tab.rename", "hc.tab.lock", "hc.tab.closeOthers", "hc.tab.closeLeft", "hc.tab.closeRight",
        "hc.tab.closeSame", "hc.tab.closeOthersBoth", "hc.tab.saveGroup", "hc.tab.groups", "hc.tab.settings" };
    return Ids.contains( Id );
}

QStringList CTabManager::closable( CmpPanel* Panel, int Index, Side Which ) const
{
    QStringList Result;
    const int First = Which == Side::Right ? Index + 1 : 0, Last = Which == Side::Left ? Index : Panel->TabCount();
    for( int At = First; At < Last; ++At )
        if( const auto Info = Panel->DescribeTab( At ); At != Index && Info.lock_ == TabLockKind::None && Panel->CanCloseTab( At ) ) Result.append( Info.id_ );
    return Result;
}

QModelIndex CTabManager::cursorItem( const CmpPanel* Panel ) const
{
    const auto* List = qobject_cast<const CGridView*>( Panel->GetFocusView( Panel->CurrentTabIndex() ) );
    return List ? List->CursorIndexForMenu() : QModelIndex{};
}

bool CTabManager::can( const QString& Id, CmpPanel* Panel, int Index, const QModelIndex& Item ) const
{
    if( !Panel || Index < 0 || Index >= Panel->TabCount() ) return false;
    if( Id == "hc.tab.reopen" ) return !closed_.isEmpty();
    if( Id == "hc.tab.closeOthers" ) return !closable( Panel, Index, Side::Others ).isEmpty();
    if( Id == "hc.tab.closeLeft" ) return !closable( Panel, Index, Side::Left ).isEmpty();
    if( Id == "hc.tab.closeRight" ) return !closable( Panel, Index, Side::Right ).isEmpty();
    if( Id == "hc.tab.closeOthersBoth" )
        return std::ranges::any_of( set_->Panels(), [&]( CmpPanel* Each ) { return !closable( Each, Each == Panel ? Index : Each->CurrentTabIndex(), Side::Others ).isEmpty(); } );
    if( Id == "hc.tab.closeSame" ) return !Panel->DuplicatePlaces().isEmpty();
    if( Id == "hc.tab.close" ) return Panel->CanCloseTab( Index );
    if( Id == "hc.tab.openFolder" || Id == "hc.tab.openFolderOther" )
        return ( Id == "hc.tab.openFolder" || other( Panel ) ) && Panel->IsFolder( Item.isValid() ? Item : cursorItem( Panel ) );
    if( Id == "hc.tab.openDocument" ) return Panel->CanOpenDocument( Item.isValid() ? Item : cursorItem( Panel ) );
    if( Id == "hc.tab.openParent" ) return Panel->ParentPlace( Index ).has_value();
    if( Id == "hc.tab.sendTo" ) return !Panel->DescribeTab( Index ).preview_ && !Panel->IsTemporary();
    if( Id == "hc.tab.moveToOther" ) return !Panel->DescribeTab( Index ).preview_ && other( Panel ) && other( Panel )->TabCount() < MaxTabs;
    if( Id == "hc.tab.copyToOther" ) return CTabTransfer::CanCopy( Panel, Index ) && other( Panel ) && other( Panel )->TabCount() < MaxTabs;
    if( Id == "hc.tab.rename" || Id == "hc.tab.lock" ) return !Panel->DescribeTab( Index ).preview_;
    return true;
}

bool CTabManager::CanInvoke( const QString& Id ) const
{
    auto* Panel = set_->Active();
    return Panel && can( Id, Panel, Panel->CurrentTabIndex() );
}

void CTabManager::Invoke( const QString& Id, const QModelIndex& Index )
{
    auto* Panel = set_->Active();
    if( Panel && can( Id, Panel, Panel->CurrentTabIndex(), Index ) ) run( Id, Panel, Panel->CurrentTabIndex(), Index );
}

bool CTabManager::Step( int Delta )
{
    auto* Panel = set_->Active();
    return Panel && hc::tabs::CurrentSettings().switcher_ && switcher_->Step( Panel, Delta );
}

void CTabManager::run( const QString& Id, CmpPanel* Panel, int Index, const QModelIndex& Item )
{
    auto* Other = other( Panel );
    const bool Unseen = solo_->IsHidden( Other );
    // 단독 모드에서는 반대 패널이 보이지 않는다. 무엇이 어디로 갔는지 상태 줄에 적는다.
    const auto Told = [&]( const QString& Title, const QString& Text ) {
        if( Unseen ) message( solo_->StatusText() + Text.arg( Title, set_->DisplayName( Other ) ) );
    };
    if( Id == "hc.tab.new" )
    {
        activate( Panel );
        Panel->AddTab();
        Panel->SetFocusView( Panel->CurrentTabIndex() );
        emit tabsOpened();
    }
    else if( Id == "hc.tab.menu" )
    {
        const auto* Tabs = Panel->TabStrip()->tabBar();
        OpenTabMenu( Panel, Index, Tabs->mapToGlobal( Tabs->tabRect( Index ).bottomLeft() + QPoint( 0, 1 ) ), true );
    }
    else if( Id == "hc.tab.list" ) OpenList( Panel );
    else if( Id == "hc.tab.reopen" ) Reopen();
    else if( Id == "hc.tab.openDocument" )
    {
        if( Panel->OpenDocument( Item.isValid() ? Item : cursorItem( Panel ) ) ) emit tabsOpened();
        else message( tr( "문서를 열 수 없습니다. 뷰어 설정과 탭 수를 확인하세요." ) );
    }
    else if( Id == "hc.tab.openFolder" || Id == "hc.tab.openFolderOther" )
    {
        const auto Tab = Panel->FolderTab( Item.isValid() ? Item : cursorItem( Panel ) );
        if( !Tab ) return;
        const bool Across = Id.endsWith( "Other" );
        auto* Target = Across ? Other : Panel;
        if( Target->OpenFolderTab( *Tab, Target->CurrentTabIndex() ) < 0 ) { overflow( Target ); return; }
        emit tabsOpened();
        // 반대 패널에 열어도 보던 목록에서 계속 일한다.
        activate( Panel );
        if( Across ) Told( CmpPanel::PlaceTitle( *Tab ), tr( " · ‘%1’ 폴더를 %2의 새 탭에서 열었습니다" ) );
    }
    else if( Id == "hc.tab.openParent" )
    {
        const auto Tab = Panel->ParentTab( Index );
        if( !Tab ) return;
        if( Panel->OpenFolderTab( *Tab, Index ) < 0 ) { overflow( Panel ); return; }
        emit tabsOpened();
        activate( Panel );
    }
    else if( Id == "hc.tab.sendTo" ) Commands()->Choose( Panel, Index );
    else if( Id == "hc.tab.moveToOther" )
    {
        const auto Title = Panel->DescribeTab( Index ).title_;
        if( const auto Why = CTabTransfer::Move( Panel, Other, Index, -1 ); !Why.isEmpty() ) { message( Why ); return; }
        emit tabsOpened();
        Told( Title, tr( " · ‘%1’ 탭을 %2%3 옮겼습니다" ).arg( "%1", "%2", DirectionParticle( set_->DisplayName( Other ) ) ) );
    }
    else if( Id == "hc.tab.copyToOther" )
    {
        const auto Title = Panel->DescribeTab( Index ).title_;
        if( const auto Why = CTabTransfer::Copy( Panel, Other, Index, -1 ); !Why.isEmpty() ) { message( Why ); return; }
        emit tabsOpened();
        activate( Panel );
        Told( Title, tr( " · ‘%1’ 탭을 %2에 복사했습니다" ) );
    }
    else if( Id == "hc.tab.rename" ) OpenName( Panel, Index );
    else if( Id == "hc.tab.lock" ) Panel->SetTabLock( Index, Panel->DescribeTab( Index ).lock_ == TabLockKind::None ? TabLockKind::Closed : TabLockKind::None );
    else if( Id == "hc.tab.close" ) Panel->CloseTabAt( Index );
    else if( Id == "hc.tab.closeOthers" ) Panel->CloseTabs( closable( Panel, Index, Side::Others ) );
    else if( Id == "hc.tab.closeLeft" ) Panel->CloseTabs( closable( Panel, Index, Side::Left ) );
    else if( Id == "hc.tab.closeRight" ) Panel->CloseTabs( closable( Panel, Index, Side::Right ) );
    else if( Id == "hc.tab.closeSame" ) Panel->CloseTabs( Panel->DuplicatePlaces() );
    else if( Id == "hc.tab.closeOthersBoth" )
    {
        QList<QPair<CmpPanel*, QStringList>> Groups;
        for( auto* Each : set_->Panels() ) Groups.append( { Each, closable( Each, Each == Panel ? Index : Each->CurrentTabIndex(), Side::Others ) } );
        hc::ui::UnsavedItems Approved;
        if( !CmpPanel::ConfirmDocuments( Groups, Approved ) ) return;
        for( const auto& [Each, Ids] : Groups ) Each->CloseTabs( Ids, &Approved );
    }
    else if( Id == "hc.tab.saveGroup" ) saveGroup();
    else if( Id == "hc.tab.groups" ) manageGroups();
    else if( Id == "hc.tab.settings" ) emit settingsRequested();
}

void CTabManager::Reopen( int Which )
{
    if( Which < 0 || Which >= closed_.size() ) return;
    const auto Item = closed_.takeAt( Which );
    auto* Panel = Item.panel_ ? Item.panel_.data() : set_->Active();
    if( CmpPanel::ShowExistingDocument( Panel->window(), Item.tab_ ) ) { RefreshSections(); return; }
    if( Panel->InsertTab( Item.tab_, Item.index_, true ) < 0 )
    {
        closed_.insert( Which, Item );
        overflow( Panel );
        return;
    }
    emit tabsOpened();
    activate( Panel );
    RefreshSections();
}

bool CTabManager::ShowExisting( const QString& Path )
{
    auto* Panel = set_->Active();
    if( !Panel || Path.isEmpty() || !hc::tabs::CurrentSettings().openExisting_ ) return false;
    const auto Text = QDir::toNativeSeparators( Path );
    const bool Unc = Text.startsWith( "\\\\" ) && !Text.startsWith( "\\\\?\\" ) && !Text.startsWith( "\\\\\\" );
    if( !Unc && !( Text.size() >= 2 && Text.at( 1 ) == ':' ) ) return false;
    // 같은 폴더를 다시 고른 것이면 지금 탭에서 새로 읽게 둔다.
    const int Index = Panel->FindPlace( { Unc ? hc::storage::LocatorKind::Smb : hc::storage::LocatorKind::Local, Text.toStdString() } );
    if( Index < 0 || Index == Panel->CurrentTabIndex() ) return false;
    Panel->ActivateTab( Index );
    activate( Panel );
    return true;
}

// ---------------------------------------------------------------- 메뉴

fm::ui::Menu* CTabManager::newMenu( const char* Name, int Width )
{
    auto* Menu = new fm::ui::Menu( window_ );
    Menu->setObjectName( Name );
    Menu->setAttribute( Qt::WA_DeleteOnClose );
    SetPanelWidth( Menu, Width );
    return Menu;
}

void CTabManager::RefreshSections()
{
    if( auto* Recent = sections_.value( "tabRecent" ).data() ) Recent->menuAction()->setEnabled( !closed_.isEmpty() );
    const auto* Panel = set_->Active();
    const bool Preview = Panel && Panel->DescribeTab( Panel->CurrentTabIndex() ).preview_;
    for( const auto* Name : { "tabColor", "tabLock" } ) if( auto* Menu = sections_.value( Name ).data() ) Menu->menuAction()->setEnabled( !Preview );
}

void CTabManager::fillColor( QMenu* Menu, CmpPanel* Panel, const QString& Tab )
{
    for( int Color = 0; Color < fm::style::kTabColorCount; ++Color )
    {
        auto* Action = Menu->addAction( fm::style::tabColorIcon( fm::style::TabColor( Color ), Menu ), QStringLiteral( "%1(&%2)" ).arg( hc::ui::TabColorName( Color ) ).arg( Color ) );
        Action->setObjectName( QStringLiteral( "hc.tabColor.%1" ).arg( Color ) );
        connect( Action, &QAction::triggered, Panel, [Panel, Tab, Color] { Panel->SetTabColor( Panel->FindTab( Tab ), Color ); } );
    }
}

void CTabManager::fillLock( QMenu* Menu, CmpPanel* Panel, const QString& Tab )
{
    const auto Info = Panel->DescribeTab( Panel->FindTab( Tab ) );
    const auto Add = [&]( const QString& Text, const QString& Note, TabLockKind Kind ) {
        auto* Action = Menu->addAction( Text );
        Action->setObjectName( QStringLiteral( "hc.tabLock.%1" ).arg( int( Kind ) ) );
        Action->setProperty( fm::style::props::kMenuDescription, Note );
        Action->setCheckable( true );
        Action->setChecked( Info.lock_ == Kind );
        connect( Action, &QAction::triggered, Panel, [Panel, Tab, Kind] { Panel->SetTabLock( Panel->FindTab( Tab ), Kind ); } );
    };
    Add( tr( "잠그지 않음(&1)" ), tr( "보통 탭입니다" ), TabLockKind::None );
    Add( Info.tool_ ? tr( "닫히지 않게 잠그기(&2)" ) : tr( "폴더 고정(&2)" ), Info.tool_ ? tr( "Ctrl+W를 눌러도 닫지 않습니다" ) : tr( "다른 폴더로 가면 새 탭에서 엽니다" ), TabLockKind::Closed );
    if( !Info.tool_ ) Add( tr( "이동 허용(&3)" ), tr( "탭을 떠났다 돌아오면 잠근 폴더로 되돌립니다" ), TabLockKind::Open );
}

void CTabManager::fillRecent( QMenu* Menu )
{
    // 긴 이름과 위치는 줄여 메뉴 너비를 지킨다. 위치는 단축키 자리라 작은 글자로 그리지만 QMenu 는 메뉴 글꼴로 잰다.
    constexpr int Frame = 84, NameLimit = 200;
    const QFontMetrics Metrics( Menu->font() );
    QStringList Names;
    int Widest = 0;
    for( const auto& Item : closed_ )
    {
        Names.append( Metrics.elidedText( Item.tab_.name_.isEmpty() ? CmpPanel::PlaceTitle( Item.tab_ ) : Item.tab_.name_, Qt::ElideRight, NameLimit ) );
        Widest = qMax( Widest, Metrics.horizontalAdvance( Names.last() ) );
    }
    for( int Which = 0; Which < closed_.size(); ++Which )
    {
        const auto& Tab = closed_[Which].tab_;
        const auto Place = Metrics.elidedText( TabCrumbs( CmpPanel::PlaceText( Tab ) ), Qt::ElideMiddle, WideMenuWidth - Frame - Widest );
        auto* Action = Menu->addAction( CmpPanel::PlaceIcon( Tab, Menu ), Plain( Names[Which] ) + '\t' + Plain( Place ) );
        // 메뉴가 떠 있는 동안 목록이 바뀌어도 고른 탭을 연다.
        connect( Action, &QAction::triggered, this, [this, Id = Tab.id_] {
            for( int At = 0; At < closed_.size(); ++At ) if( closed_[At].tab_.id_ == Id ) { Reopen( At ); return; }
        } );
    }
    if( closed_.isEmpty() ) { Menu->addAction( tr( "닫은 탭이 없습니다" ) )->setEnabled( false ); return; }
    Menu->addSeparator();
    auto* Clear = Menu->addAction( tr( "목록 지우기(&D)" ) );
    hc::ui::SetMenuIcon( Clear, "trash" );
    connect( Clear, &QAction::triggered, this, [this] { closed_.clear(); RefreshSections(); } );
}

void CTabManager::fillGroups( QMenu* Menu )
{
    auto* Save = Menu->addAction( tr( "지금 탭을 묶음으로 저장(&S)…" ) );
    hc::ui::SetMenuIcon( Save, "save" );
    connect( Save, &QAction::triggered, this, [this] { saveGroup(); } );
    Menu->addSeparator();
    const auto Groups = hc::tabs::Groups();
    for( int Which = 0; Which < Groups.size(); ++Which )
    {
        const auto& Group = Groups[Which];
        auto* Action = Menu->addAction( Plain( Group.name_ ) + ( Which < 9 ? QStringLiteral( "(&%1)" ).arg( Which + 1 ) : QString{} ) + '\t' + GroupCount( Group ) );
        connect( Action, &QAction::triggered, this, [this, Group] { OpenGroup( Group ); } );
    }
    if( !Groups.isEmpty() ) Menu->addSeparator();
    auto* Manage = Menu->addAction( tr( "묶음 관리(&M)…" ) );
    hc::ui::SetMenuIcon( Manage, "gear" );
    connect( Manage, &QAction::triggered, this, [this] { manageGroups(); } );
}

void CTabManager::fillTabMenu( fm::ui::Menu* Menu, CmpPanel* Panel, int Index )
{
    const auto Info = Panel->DescribeTab( Index );
    const auto Tab = Info.id_;
    const auto Add = [&]( const QString& Text, const QString& Key, const QString& Icon, bool Enabled, auto Run ) {
        auto* Action = Menu->addAction( Key.isEmpty() ? Text : Text + '\t' + Key );
        hc::ui::SetMenuIcon( Action, Icon );
        Action->setEnabled( Enabled );
        connect( Action, &QAction::triggered, this, Run );
        return Action;
    };
    // 명령은 누른 탭에 적용한다. 메뉴가 떠 있는 동안 순서가 바뀌어도 그 탭을 찾는다.
    const auto Command = [&]( const QString& Text, const QString& Id, const QString& Icon, const QString& KeyId = {} ) {
        Add( Text, KeyText( KeyId.isEmpty() ? Id : KeyId ), Icon, can( Id, Panel, Index ), [this, Panel, Tab, Id] {
            if( const int Now = Panel->FindTab( Tab ); can( Id, Panel, Now ) ) run( Id, Panel, Now );
        } )->setObjectName( Id );
    };
    const auto Submenu = [&]( const QString& Text, const QString& Icon, int Width, auto Fill ) {
        auto* Child = new fm::ui::Menu( Text, Menu );
        SetPanelWidth( Child, Width );
        hc::ui::SetMenuIcon( Child->menuAction(), Icon );
        connect( Child, &QMenu::aboutToShow, this, [Child, Fill] { if( Child->isEmpty() ) Fill( Child ); } );
        Menu->addMenu( Child );
    };
    const auto SoloItems = [&] {
        const auto Key = KeyText( "hc.panel.toggleSolo" );
        const bool Several = set_->Count() > 2;
        if( solo_->Active() ) Add( Several ? tr( "모든 패널 보기(&S)" ) : tr( "양쪽 보기(&S)" ), Key, "twopanel", true, [this] { solo_->ShowBoth(); } );
        else Add( tr( "이 패널만 보기(&S)" ), Key, "solo", set_->Count() > 1, [this, Panel] { solo_->ShowOnly( Panel ); } );
        Add( Several ? tr( "대상 패널만 보기(&H)" ) : tr( "반대 패널만 보기(&H)" ), {}, {}, other( Panel ), [this, Panel] { solo_->ShowOnly( other( Panel ) ); } );
    };
    if( Info.preview_ )
    {
        SoloItems();
        if( const auto* Quick = qobject_cast<CQuickView*>( Panel->GetFocusView( Index ) ); Quick && Quick->OptionsMenu() )
        {
            Menu->addSeparator();
            auto* View = Menu->addAction( tr( "보기 방식(&V)" ) );
            hc::ui::SetMenuIcon( View, "layout" );
            View->setMenu( Quick->OptionsMenu() );
        }
        Menu->addSeparator();
        Add( tr( "미리 보기 닫기(&C)" ), KeyText( "hc.viewer.quick" ), "cross", true, [Source = QPointer<CmpPanel>(Panel)] {
            if( auto* Bridge = TyStCommandMgr::GetInstance()->Bridge(); Source && Bridge ) Bridge->ExecuteFrom( Source, "hc.viewer.close" );
        } );
        return;
    }
    if( const auto* Document = Panel->Document( Index ) )
    {
        Add( tr( "다른 이름으로 저장(&V)…" ), {}, "save", true, [Panel, Tab] {
            const int Now = Panel->FindTab( Tab );
            if( Now < 0 || !Panel->Document( Now ) ) return;
            Panel->ActivateTab( Now );
            Panel->Document( Now )->SaveAs();
        } )->setObjectName( "hc.document.saveAs" );
        Command( set_->Count() > 2 ? tr( "대상 패널로 이동(&M)" ) : tr( "반대 패널로 이동(&M)" ), "hc.tab.moveToOther", "move" );
        auto* Copy = Add( tr( "다른 패널에 복사(&Y)" ), {}, "copy", false, [] {} );
        Copy->setToolTip( Document->CopyProblem() );
        Menu->setToolTipsVisible( true );
        Menu->addSeparator();
    }
    if( Info.away_ && Info.lock_ == TabLockKind::Open )
    {
        Add( tr( "잠근 폴더로 돌아가기(&B)" ), {}, "reset", true, [Panel, Tab] { Panel->ReturnToLock( Panel->FindTab( Tab ) ); } );
        Add( tr( "지금 폴더로 다시 잠그기(&K)" ), {}, {}, true, [Panel, Tab] { Panel->RelockHere( Panel->FindTab( Tab ) ); } );
        Menu->addSeparator();
    }
    if( !Info.tool_ )
    {
        Add( tr( "탭 복제(&D)" ), KeyText( "hc.tab.new" ), "copy", Panel->TabCount() < MaxTabs, [this, Panel, Tab] { Panel->DuplicateTab( Panel->FindTab( Tab ) ); emit tabsOpened(); } );
        Command( tr( "상위 폴더를 새 탭으로(&P)" ), "hc.tab.openParent", "parent" );
        Menu->addSeparator();
        const bool Several = set_->Count() > 2;
        // 둘이면 왼쪽 · 오른쪽으로 보내는 키가 이 메뉴와 같은 일을 한다. 셋 이상이면 대상으로 보내는 명령의 키만 맞는다.
        Command( Several ? tr( "대상 패널로 이동(&M)" ) : tr( "반대 패널로 이동(&M)" ), "hc.tab.moveToOther", "move",
            Several ? QString{} : set_->IndexOf( other( Panel ) ) == 1 ? QStringLiteral( "hc.tab.moveToRight" ) : QStringLiteral( "hc.tab.moveToLeft" ) );
        Command( Several ? tr( "대상 패널에 복사(&Y)" ) : tr( "반대 패널에 복사(&Y)" ), "hc.tab.copyToOther", {} );
    }
    // 처음 두 패널뿐인 창은 기존 메뉴를 지킨다. 이때도 보내기 키는 쓸 수 있다.
    if( set_->Count() != 2 || Commands()->HasOtherWorkspaces() )
    {
        if( auto* Send = Commands()->SendMenu( Panel, Index, Menu ) )
        {
            hc::ui::SetMenuIcon( Send->menuAction(), "move" );
            Menu->addMenu( Send );
        }
    }
    SoloItems();
    Menu->addSeparator();
    Command( tr( "이름 바꾸기(&N)…" ), "hc.tab.rename", "rename" );
    Submenu( tr( "색(&O)" ), "tag", ColorMenuWidth, [this, Panel, Tab]( QMenu* Child ) { fillColor( Child, Panel, Tab ); } );
    if( Info.tool_ )
    {
        const bool Locked = Info.lock_ != TabLockKind::None;
        auto* Lock = Add( tr( "닫히지 않게 잠그기(&L)" ), {}, "lock", true, [Panel, Tab, Locked] { Panel->SetTabLock( Panel->FindTab( Tab ), Locked ? TabLockKind::None : TabLockKind::Closed ); } );
        Lock->setCheckable( true );
        Lock->setChecked( Locked );
    }
    else
    {
        const auto Now = Info.lock_ == TabLockKind::Open ? tr( "이동 허용" ) : Info.lock_ == TabLockKind::Closed ? tr( "폴더 고정" ) : QString{};
        Submenu( tr( "잠금(&L)" ) + ( Now.isEmpty() ? QString{} : '\t' + Now ), "lock", WideMenuWidth, [this, Panel, Tab]( QMenu* Child ) { fillLock( Child, Panel, Tab ); } );
    }
    Menu->addSeparator();
    Command( tr( "탭 닫기(&C)" ), "hc.tab.close", "tabclose" );
    Command( tr( "다른 탭 모두 닫기(&A)" ), "hc.tab.closeOthers", {} );
    Command( tr( "왼쪽 탭 모두 닫기(&F)" ), "hc.tab.closeLeft", {} );
    Command( tr( "오른쪽 탭 모두 닫기(&R)" ), "hc.tab.closeRight", {} );
    Command( tr( "같은 위치의 탭 정리(&X)" ), "hc.tab.closeSame", {} );
    Command( tr( "닫은 탭 다시 열기(&Z)" ), "hc.tab.reopen", "undo" );
    Menu->addSeparator();
    Submenu( tr( "탭 묶음(&G)" ), "layoutsave", MenuWidth, [this]( QMenu* Child ) { fillGroups( Child ); } );
}

void CTabManager::OpenTabMenu( CmpPanel* Panel, int Index, const QPoint& At, bool Keyboard )
{
    if( Index < 0 || Index >= Panel->TabCount() ) return;
    Panel->ClearLockNotice();
    auto* Menu = newMenu( "hc.tabMenu", MenuWidth );
    menu_ = Menu;
    menuPanel_ = Panel;
    fillTabMenu( Menu, Panel, Index );
    // 지금 탭이 아니면 어느 탭의 메뉴인지 테두리로 보인다.
    if( Index != Panel->CurrentTabIndex() )
    {
        Panel->SetTabEmphasis( Index, fm::style::TabEmphasis::Target );
        connect( Menu, &QMenu::aboutToHide, Panel, [Panel, Tab = Panel->DescribeTab( Index ).id_] { Panel->SetTabEmphasis( Panel->FindTab( Tab ), fm::style::TabEmphasis::None ); } );
    }
    Menu->popup( At );
    if( Keyboard )
        for( auto* Action : Menu->actions() ) if( Action->isEnabled() && !Action->isSeparator() ) { Menu->setActiveAction( Action ); break; }
}

void CTabManager::OpenStripMenu( CmpPanel* Panel, const QPoint& At )
{
    Panel->ClearLockNotice();
    auto* Menu = newMenu( "hc.tabStripMenu", MenuWidth );
    menu_ = Menu;
    menuPanel_ = Panel;
    const auto Command = [&]( const QString& Text, const QString& Id, const QString& Icon ) {
        const auto Key = KeyText( Id );
        auto* Action = Menu->addAction( Key.isEmpty() ? Text : Text + '\t' + Key );
        Action->setObjectName( Id );
        hc::ui::SetMenuIcon( Action, Icon );
        Action->setEnabled( Id == "hc.tab.new" ? Panel->TabCount() < MaxTabs : can( Id, Panel, Panel->CurrentTabIndex() ) );
        connect( Action, &QAction::triggered, this, [this, Panel, Id] { run( Id, Panel, Panel->CurrentTabIndex() ); } );
    };
    const auto Submenu = [&]( const QString& Text, const QString& Icon, int Width, auto Fill ) {
        auto* Child = new fm::ui::Menu( Text, Menu );
        SetPanelWidth( Child, Width );
        hc::ui::SetMenuIcon( Child->menuAction(), Icon );
        connect( Child, &QMenu::aboutToShow, this, [Child, Fill] { if( Child->isEmpty() ) Fill( Child ); } );
        return Menu->addMenu( Child );
    };
    Command( tr( "새 탭(&T)" ), "hc.tab.new", "tabnew" );
    Command( tr( "닫은 탭 다시 열기(&Z)" ), "hc.tab.reopen", "undo" );
    Submenu( tr( "최근에 닫은 탭(&R)" ), "history", WideMenuWidth, [this]( QMenu* Child ) { fillRecent( Child ); } )->setEnabled( !closed_.isEmpty() );
    Menu->addSeparator();
    Command( tr( "탭 목록(&I)…" ), "hc.tab.list", "flat" );
    Command( tr( "같은 위치의 탭 정리(&X)" ), "hc.tab.closeSame", {} );
    Submenu( tr( "탭 묶음(&G)" ), "layoutsave", MenuWidth, [this]( QMenu* Child ) { fillGroups( Child ); } );
    Menu->addSeparator();
    Command( tr( "탭 설정(&S)…" ), "hc.tab.settings", "gear" );
    Menu->popup( At );
}

// ---------------------------------------------------------------- 창

QList<TabRow> CTabManager::rows() const
{
    QList<TabRow> Result;
    auto* Active = set_->Active();
    for( auto* Panel : set_->Panels() )
        for( int Index = 0; Index < Panel->TabCount(); ++Index )
            Result.append( { Panel, Panel->DescribeTab( Index ), Panel == Active && Index == Panel->CurrentTabIndex(), int( Result.size() ) + 1 } );
    return Result;
}

void CTabManager::OpenList( CmpPanel* Panel )
{
    if( list_ ) { list_->close(); return; }
    Panel->ClearLockNotice();
    auto* Strip = Panel->TabStrip();
    list_ = new hc::ui::TabListPopup( [this] { return rows(); }, window_ );
    connect( list_, &hc::ui::TabListPopup::activated, this, [this]( CmpPanel* Target, const QString& Id ) {
        if( const int Index = Target->FindTab( Id ); Index >= 0 ) { Target->ActivateTab( Index ); activate( Target ); }
    } );
    connect( list_, &hc::ui::TabListPopup::closeRequested, this, [this]( CmpPanel* Target, const QString& Id ) {
        const int Index = Target->FindTab( Id );
        if( Index < 0 || !Target->CanCloseTab( Index ) ) return;
        // 잠긴 탭은 탭 줄 아래에 알림이 뜬다. 목록이 가리지 않게 먼저 닫는다.
        if( Target->DescribeTab( Index ).lock_ != TabLockKind::None && hc::tabs::CurrentSettings().lockedClose_ != "close" )
        {
            list_->close();
            QTimer::singleShot( 0, Target, [Target, Id] { Target->RequestCloseTab( Target->FindTab( Id ) ); } );
            return;
        }
        Target->RequestCloseTab( Index );
    } );
    auto* Button = Strip->listButton();
    // 방금 바뀐 탭 폭을 먼저 반영한 자리에서 연다.
    Strip->layout()->activate();
    Button->setDown( true );
    connect( list_, &QObject::destroyed, Button, [Button] { Button->setDown( false ); } );
    // 단추의 오른쪽 끝에 맞춘다. 단추가 왼쪽에 있으면 탭 줄 안쪽에서 시작한다.
    const auto Right = Button->mapToGlobal( QPoint( Button->width(), Button->height() + 3 ) );
    const int Width = list_->PanelRect().width();
    list_->ShowAt( { qMax( Right.x() - Width, Strip->mapToGlobal( QPoint( 8, 0 ) ).x() ), Right.y() }, Panel );
}

void CTabManager::OpenName( CmpPanel* Panel, int Index )
{
    if( Index < 0 || Index >= Panel->TabCount() ) return;
    Panel->ClearLockNotice();
    const auto Info = Panel->DescribeTab( Index );
    const auto State = Panel->DescribeName( Index );
    auto* Popup = new hc::ui::TabNamePopup( State.first, State.second, Info.place_, Info.color_, window_ );
    const auto Mark = [Panel, Tab = Info.id_]( fm::style::TabEmphasis Emphasis ) { Panel->SetTabEmphasis( Panel->FindTab( Tab ), Emphasis ); };
    if( Index != Panel->CurrentTabIndex() ) Mark( fm::style::TabEmphasis::Target );
    connect( Popup, &QObject::destroyed, Panel, [Mark] { Mark( fm::style::TabEmphasis::None ); } );
    connect( Popup, &hc::ui::TabNamePopup::accepted, Panel, [Panel, Tab = Info.id_]( const QString& Name, int Color ) { Panel->RenameTab( Panel->FindTab( Tab ), Name, Color ); } );
    const auto* Tabs = Panel->TabStrip()->tabBar();
    Popup->ShowAt( Tabs->mapToGlobal( Tabs->tabRect( Index ).bottomLeft() + QPoint( 0, 9 ) ), Panel );
}

// ---------------------------------------------------------------- 묶음

CTabManager::GroupPanels CTabManager::groupPanels() const
{
    auto* First = set_->At( 0 );
    auto* Second = First ? set_->Target( First ) : nullptr;
    return { First, Second ? Second : First };
}

void CTabManager::saveGroup()
{
    QList<hc::ui::GroupEntry> Entries;
    const auto Where = groupPanels();
    for( const auto& Row : rows() )
    {
        if( Row.panel_ != Where.left_ && Row.panel_ != Where.right_ ) continue;
        if( Row.panel_->IsToolTab( Row.panel_->FindTab( Row.info_.id_ ) ) ) continue;
        Entries.append( { Row.panel_ == Where.left_, Row.panel_->CaptureWorkspace( Row.panel_->FindTab( Row.info_.id_ ) ).tabs_.value( 0 ), Row.info_, !Row.info_.tool_ } );
    }
    auto Groups = hc::tabs::Groups();
    QStringList Names;
    for( const auto& Group : Groups ) Names.append( Group.name_ );
    hc::ui::TabGroupSaveDialog Dialog( Entries, Names, set_->Active() == Where.left_, window_ );
    if( Dialog.exec() != QDialog::Accepted ) return;
    const auto Next = Dialog.Result();
    const auto Same = std::ranges::find_if( Groups, [&]( const auto& Group ) { return Group.name_.compare( Next.name_, Qt::CaseInsensitive ) == 0; } );
    if( Same != Groups.end() ) *Same = Next; else Groups.append( Next );
    if( hc::tabs::SaveGroups( Groups ) ) message( tr( "탭 묶음 ‘%1’%2 저장했습니다." ).arg( Next.name_, hc::ui::ObjectParticle( Next.name_ ) ) );
    else message( tr( "탭 묶음을 저장하지 못했습니다." ) );
}

void CTabManager::manageGroups()
{
    // '지금 탭으로 바꾸기': 도구 탭을 뺀 두 패널의 탭.
    const auto Current = [this]( hc::tabs::Group Group ) {
        Group.left_.clear();
        Group.right_.clear();
        const auto Where = groupPanels();
        for( const auto& Row : rows() )
            if( !Row.info_.tool_ && ( Row.panel_ == Where.left_ || Row.panel_ == Where.right_ ) ) ( Row.panel_ == Where.left_ ? Group.left_ : Group.right_ ).append( Row.panel_->CaptureWorkspace( Row.panel_->FindTab( Row.info_.id_ ) ).tabs_.value( 0 ) );
        return Group;
    };
    hc::ui::TabGroupsDialog Dialog( hc::tabs::Groups(), Current, window_ );
    if( Dialog.exec() != QDialog::Accepted ) return;
    if( !hc::tabs::SaveGroups( Dialog.Groups() ) ) message( tr( "탭 묶음을 저장하지 못했습니다." ) );
    if( const auto Chosen = Dialog.Opened() ) OpenGroup( *Chosen );
}

int CTabManager::OpenGroup( const hc::tabs::Group& Group )
{
    int Opened = 0;
    auto* const Working = set_->Active();
    const auto  Where = groupPanels();
    for( const bool First : { true, false } )
    {
        auto*       Panel = First ? Where.left_ : Where.right_;
        if( !Panel ) break;
        const auto& Tabs = First ? Group.left_ : Group.right_;
        // 묶음에 이 패널의 탭이 없으면 그 패널은 그대로 둔다.
        if( Tabs.isEmpty() ) continue;
        // 패널이 하나면 오른쪽 탭은 방금 연 왼쪽 탭 뒤에 이어진다.
        const auto Old = Group.replace_ && ( First || Panel != Where.left_ || Group.left_.isEmpty() ) ? Panel->TabIds() : QStringList{};
        bool Full = false;
        for( const auto& Tab : Tabs )
        {
            const int Index = Panel->InsertTab( Tab, -1, false );
            if( Index < 0 ) { Full = true; break; }
            ++Opened;
            if( &Tab != &Tabs.first() ) continue;
            // 첫 탭을 보이고 나서 지금 탭을 닫는다. 남은 탭이 들어갈 자리도 이때 생긴다.
            Panel->ActivateTab( Index );
            Panel->CloseTabs( Old );
        }
        if( Full ) overflow( Panel );
    }
    if( Opened == 0 ) return 0;
    emit tabsOpened();
    // 탭을 여는 동안 반대 패널이 활성이 된다. 일하던 패널로 돌아온다.
    if( Working ) activate( Working );
    return Opened;
}

// ---------------------------------------------------------------- 끌어 놓기

void CTabManager::hint( const QString& Text, QWidget* At ) const
{
    if( Text.isEmpty() ) QToolTip::hideText();
    else QToolTip::showText( QCursor::pos() + QPoint( 12, 12 ), Text, At );
}

void CTabManager::clearDrop()
{
    hover_.stop();
    if( hoverPanel_ ) hoverPanel_->SetTabEmphasis( hoverPanel_->FindTab( hoverTab_ ), fm::style::TabEmphasis::None );
    hoverPanel_.clear();
    hoverTab_.clear();
    if( set_ ) for( auto* Panel : set_->Shown() ) if( auto* Strip = Panel->TabStrip() ) Strip->setInsertionMark( -1 );
    if( overlay_ ) overlay_->hide();
    QToolTip::hideText();
}

bool CTabManager::CanDropOnWorkspace( const QString& Id, const QString& Tab, bool Copy ) const
{
    if( !dragPanel_ || Tab != dragTab_ || dragPanel_->IsTemporary() ) return false;
    // 머무르는 중에 보이는 페이지가 바뀌어도 끌기를 시작한 패널 집합의 명령으로 검사한다.
    auto* Set = CPanelSet::Owner( dragPanel_ );
    auto* Origin = Set ? Set->findChild<CPanelCommands*>( QString(), Qt::FindDirectChildrenOnly ) : nullptr;
    if( !Origin ) return false;
    using hc::ui::workspace::SendMode;
    return Origin->Check( { Origin->Workspace(), dragPanel_->Id(), Tab, Id, {}, Copy ? SendMode::Copy : SendMode::Move } ).Allowed();
}

void CTabManager::DropOnWorkspace( const QString& Id, bool Copy )
{
    onWorkspace_ = true;
    dropWorkspace_ = Id;
    dropPanel_.clear();
    dropAt_ = -1;
    dropSide_.reset();
    dropCopy_ = Copy;
}

void CTabManager::startDrag( CmpPanel* Panel, int Index )
{
    const auto Info = Panel->DescribeTab( Index );
    // 눌렀던 탭이 사라지면 같은 번호로 옮겨 온 이웃 탭을 끌지 않는다.
    if( Panel != pressedPanel_ || Info.id_ != pressedTab_ ) return;
    pressedPanel_.clear();
    if( Info.id_.isEmpty() || dragPanel_ || Panel->IsTemporary() ) return;
    if( Info.preview_ ) { message( hc::ui::workspace::MoveRules::Blocked( true, false, false ) ); return; }
    // 창을 전환해도 출발지 명령은 바꾸지 않는다. 끝난 뒤 두 패널과 탭의 소속을 다시 검사한다.
    const QPointer<CPanelCommands> Origin = Commands();
    const auto Options = Origin->Destinations( Panel, Index );
    const QPointer<CmpPanel> Source = Panel;
    dragPanel_ = Panel;
    dragTab_ = Info.id_;
    dropPanel_.clear();
    dropSide_.reset();
    dropWorkspace_.clear();
    auto* Drag = new QDrag( this );
    auto* Mime = new QMimeData;
    Mime->setData( TabMime, Info.id_.toUtf8() );
    Drag->setMimeData( Mime );
    const auto Picture = Panel->TabStrip()->tabPixmap( Index );
    Drag->setPixmap( Picture );
    Drag->setHotSpot( { int( Picture.width() / Picture.devicePixelRatio() / 2 ), int( Picture.height() / Picture.devicePixelRatio() / 2 ) } );
    Panel->SetTabEmphasis( Index, fm::style::TabEmphasis::Dragged );
    onWorkspace_ = false;
    const QPointer<CTabManager> Self = this;
    const auto Action = Drag->exec( Qt::MoveAction | Qt::CopyAction, Qt::MoveAction );
    if( !Self || !set_ ) return;
    const bool OnWorkspace = onWorkspace_;
    const auto Receiver = std::exchange( dropOwner_, {} );
    if( Receiver && Receiver != this && Receiver->set_ ) Receiver->clearDrop();
    clearDrop();
    const bool Gone = !Source || dragPanel_ != Source;
    dragPanel_.clear();
    const QPointer<CmpPanel> Target = std::exchange( dropPanel_, {} );
    if( Gone ) return;
    const int From = Source->FindTab( Info.id_ );
    if( From >= 0 ) Source->SetTabEmphasis( From, fm::style::TabEmphasis::None );
    if( !Origin || From < 0 || Action == Qt::IgnoreAction || dropWorkspace_.isEmpty() ) return;
    if( !OnWorkspace && ( !Target || !Receiver || !Receiver->set_
        || Receiver->set_ != CPanelSet::Owner( Target ) || Receiver->Commands()->Workspace() != dropWorkspace_ ) ) return;
    const auto Mode = dropCopy_ ? hc::ui::workspace::SendMode::Copy : hc::ui::workspace::SendMode::Move;
    const CPanelCommands::Route Route{ Options.workspace_, Options.panel_, Info.id_, dropWorkspace_, Target ? Target->Id() : QString{}, Mode, dropAt_, dropSide_ };
    if( !Origin->Send( Route ) || !Self ) return;
    const auto Owner = dropCopy_ ? Self : Receiver;
    if( !Owner || !Owner->set_ || ( OnWorkspace && !dropCopy_ ) ) return;
    auto* Focus = dropCopy_ ? Source.data() : dropSide_ ? Owner->set_->Active() : Target.data();
    if( !Focus || Owner->set_->IndexOf( Focus ) < 0 ) return;
    if( Owner != this ) { Owner->window_->raise(); Owner->window_->activateWindow(); }
    Owner->activate( Focus );
}

bool CTabManager::tabDrag( QEvent* Event, QWidget* At, CmpPanel* Panel )
{
    using namespace hc::ui::workspace;
    auto* Drop = static_cast<QDropEvent*>( Event );
    // QDrag의 실제 출발지를 확인한다. 같은 MIME을 가진 외부 자료는 탭으로 받지 않는다.
    auto* Sender = qobject_cast<CTabManager*>( Drop->source() );
    if( !Sender || !Sender->dragPanel_ || Drop->mimeData()->data( TabMime ) != Sender->dragTab_.toUtf8() || Panel->IsTemporary() )
    {
        Event->ignore();
        return true;
    }
    if( Sender->dropOwner_ && Sender->dropOwner_ != this ) Sender->dropOwner_->clearDrop();
    Sender->dropOwner_ = this;
    auto* Dragged = Sender->dragPanel_.data();
    const int From = Dragged->FindTab( Sender->dragTab_ );
    if( From < 0 ) { Event->ignore(); return true; }
    const auto Info = Dragged->DescribeTab( From );
    auto* Tree = set_->Tree();
    const auto Cursor = At->mapTo( Tree, Drop->position().toPoint() );
    auto* Strip = Panel->TabStrip();
    TabDropInput Input;
    Input.source_ = Dragged->Id();
    Input.name_ = set_->DisplayName( Panel );
    Input.handleWidth_ = Tree->HandleWidth();
    Input.ReadStrip( Tree, Strip, Cursor );
    Input.quick_ = Info.preview_;
    Input.copy_ = Drop->modifiers().testFlag( Qt::ControlModifier ) && ( Panel != Dragged || !Input.strip_.contains( Cursor ) );
    // 단독 모드에서는 배치에 저장된 사각형과 보이는 사각형이 다르다.
    hc::workspace::PanelLayout::Placement Placed;
    Placed.fits_ = true;
    Placed.panels_.insert( Panel->Id(), QRect( Panel->mapTo( Tree, QPoint() ), Panel->size() ) );
    auto Where = TabDropAt( Tree->Layout(), Placed, Cursor, Input );
    if( Where.Allowed() && Input.copy_ && !CTabTransfer::CanCopy( Dragged, From ) )
    {
        Where.kind_ = TabDrop::Kind::Invalid;
        const auto* Document = Dragged->Document( From );
        Where.hint_ = Document ? Document->CopyProblem() : tr( "폴더와 터미널 탭만 복사할 수 있습니다." );
    }
    if( Where.kind_ == TabDrop::Kind::Split )
    {
        const auto Why = set_->SplitProblem( Panel, Where.edge_ );
        if( !Why.isEmpty() ) { Where.kind_ = TabDrop::Kind::Invalid; Where.hint_ = Why; }
    }
    const bool Insert = Where.kind_ == TabDrop::Kind::Insert;
    const bool Still = Insert && Dragged == Panel && ( Where.insertion_ == From || Where.insertion_ == From + 1 );
    Strip->setInsertionMark( Insert && !Still ? Where.insertion_ : -1 );
    // 창을 건너면 앞 창의 말풍선과 다른 창의 삽입 표시를 번갈아 갱신하지 않는다.
    // 대상 창의 같은 오버레이에 거절 사유와 다음 삽입 위치를 그린다.
    if( Sender == this && ( !Where.Allowed() || Insert ) )
    {
        if( overlay_ ) overlay_->hide();
        hint( Still ? QString{} : Where.hint_, At );
    }
    else
    {
        QToolTip::hideText();
        if( !overlay_ ) overlay_ = new TabDropOverlay( window_ );
        overlay_->ShowDrop( Tree, Where, Cursor, TabEntry{ Info.id_, Info.title_, Info.place_, Info.icon_, Info.color_, Info.tool_ } );
    }
    if( !Where.Allowed() )
    {
        Drop->setDropAction( Qt::IgnoreAction );
        if( Event->type() == QEvent::DragEnter ) Drop->accept(); else Drop->ignore();
        return true;
    }
    if( Event->type() == QEvent::Drop && !Still )
    {
        Sender->dropPanel_ = Panel;
        Sender->dropWorkspace_ = Commands()->Workspace();
        Sender->dropCopy_ = Input.copy_;
        Sender->dropAt_ = Where.insertion_;
        if( Where.kind_ == TabDrop::Kind::Split ) Sender->dropSide_ = Where.edge_;
    }
    Drop->setDropAction( Input.copy_ ? Qt::CopyAction : Qt::MoveAction );
    Drop->accept();
    return true;
}

bool CTabManager::fileDrag( QEvent* Event, QWidget* At, CmpPanel* Panel )
{
    auto* Drop = static_cast<QDropEvent*>( Event );
    const auto* Tabs = Panel->TabStrip()->tabBar();
    const int Index = Tabs->tabAt( At->mapTo( Panel->TabStrip(), Drop->position().toPoint() ) - Tabs->pos() );
    const auto Info = Index >= 0 ? Panel->DescribeTab( Index ) : CmpPanel::TabInfo{};
    if( hoverPanel_ != Panel || hoverTab_ != Info.id_ )
    {
        if( hoverPanel_ ) hoverPanel_->SetTabEmphasis( hoverPanel_->FindTab( hoverTab_ ), fm::style::TabEmphasis::None );
        hover_.stop();
        hoverPanel_ = Panel;
        hoverTab_ = Info.id_;
        // 잠깐 머물면 그 탭이 열려 하위 폴더에도 놓을 수 있다.
        if( Index >= 0 && Index != Panel->CurrentTabIndex() && !Info.tool_ ) hover_.start();
    }
    const auto Type = Event->type();
    if( Index < 0 || Info.tool_ || Info.preview_ ) { Drop->setDropAction( Qt::IgnoreAction ); Drop->ignore(); }
    else Panel->TabFileDrag( Event, Index, At );
    const bool Taken = Drop->isAccepted() && Drop->dropAction() != Qt::IgnoreAction;
    if( Type == QEvent::Drop ) { clearDrop(); return true; }
    if( Index >= 0 ) Panel->SetTabEmphasis( Index, Taken ? fm::style::TabEmphasis::Drop : fm::style::TabEmphasis::None );
    const bool Move = Drop->dropAction() == Qt::MoveAction;
    hint( !Taken ? QString{} : Move ? tr( "‘%1’%2 이동" ).arg( Info.title_, DirectionParticle( Info.title_ ) ) : tr( "‘%1’에 복사" ).arg( Info.title_ ), At );
    // 들어올 때 거절하면 다른 탭 위로 옮겨 가도 알려 주지 않는다.
    if( Type == QEvent::DragEnter && !Drop->isAccepted() ) { Drop->setDropAction( Qt::IgnoreAction ); Drop->accept(); }
    return true;
}

bool CTabManager::eventFilter( QObject* Object, QEvent* Event )
{
    const auto Type = Event->type();
    if( Type == QEvent::MouseButtonPress && set_ && static_cast<QMouseEvent*>( Event )->button() == Qt::LeftButton )
    {
        pressedPanel_.clear();
        if( auto* Bar = qobject_cast<QTabBar*>( Object ); Bar && Bar->window() == window_ )
            if( auto* Panel = panelOf( Bar ) )
            {
                const int Index = Bar->tabAt( static_cast<QMouseEvent*>( Event )->position().toPoint() );
                if( Index >= 0 )
                {
                    pressedPanel_ = Panel;
                    pressedTab_ = Panel->DescribeTab( Index ).id_;
                }
            }
    }
    if( Type != QEvent::DragEnter && Type != QEvent::DragMove && Type != QEvent::Drop && Type != QEvent::DragLeave ) return QObject::eventFilter( Object, Event );
    auto* Widget = qobject_cast<QWidget*>( Object );
    if( !set_ || !Widget || Widget->window() != window_ ) return false;
    if( Type == QEvent::DragLeave ) clearDrop();
    else if( static_cast<QDropEvent*>( Event )->mimeData()->hasFormat( TabMime ) )
    {
        if( auto* Owner = set_->PanelOf( Widget ) ) return tabDrag( Event, Widget, Owner );
        return false;
    }
    if( dragPanel_ ) return false;
    auto* Panel = panelOf( Object );
    if( !Panel ) return QObject::eventFilter( Object, Event );
    if( Type == QEvent::DragLeave ) { Event->accept(); return true; }
    const auto* Data = static_cast<QDropEvent*>( Event )->mimeData();
    // HC 목록에서 끈 파일은 셸에만 맞는 형식을 쓰려고 text/uri-list 를 숨긴다. hasUrls() 로는 알 수 없다.
    if( !Data->urls().isEmpty() || Data->hasFormat( "application/x-hypercommander-remote" ) ) return fileDrag( Event, static_cast<QWidget*>( Object ), Panel );
    Event->ignore();
    return true;
}
