#include "stdafx.h"
#include "systemCommands.hpp"

/// UIs
#include "HyperCommander/UIs/Components/cmpSystemView.hpp"
#include "HyperCommander/UIs/systemDialogs.hpp"
#include "UIs/cmpPanel.hpp"
#include "HyperCommander/UIs/panelSet.hpp"

/// 내부 라이브러리
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/permissionService.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/systemSessionService.hpp"
#include "systemSupport.hpp"

/// 공통 라이브러리
#include "commonLibs/system/processActions.hpp"
#include "commonLibs/system/serviceControl.hpp"

/// 프레임워크
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QJsonArray>
#include <QMainWindow>
#include <QMenu>
#include <QStatusBar>
#include <QUrl>

namespace hc::sys {
namespace {


hc::system::ProcessTarget TargetOf( const ProcessRef& Ref )
{
    return { Ref.key.pid, Ref.key.createTime, Ref.image.toStdWString() };
}

QJsonObject TargetJson( const ProcessRef& Ref )
{
    return { { "pid", qint64( Ref.key.pid ) }, { "created", QString::number( Ref.key.createTime ) }, { "image", Ref.image } };
}

struct Attempt
{
    QString name;
    quint32 pid = 0;
    QString outcome, reason;
    quint32 code = 0;
    bool    ok() const { return outcome == "Completed" || outcome == "AlreadyGone"; }
};

Attempt FromResult( const ProcessRef& Ref, const hc::system::ActionResult& Result )
{
    return { Ref.name, Ref.key.pid, QString::fromLatin1( hc::system::OutcomeName( Result.outcome ) ), QString::fromStdString( Result.reason ), Result.nativeCode };
}

Attempt FromReply( const QString& Name, quint32 Pid, const QJsonObject& Reply )
{
    return { Name, Pid, Reply["outcome"].toString(), Reply["reason"].toString(), Reply["nativeCode"].toString().toUInt() };
}

// 표준 권한에서 거부되었으면 관리자 도우미로 보낼 수 있다.
bool NeedsHelper( const hc::system::ActionResult& Result )
{
    return Result.outcome == hc::system::Outcome::AccessDenied && !hc::permissions::Elevated();
}

QStringList Failures( const QVector<Attempt>& Attempts )
{
    QStringList Result;
    for( const auto& Item : Attempts )
        if( !Item.ok() )
            Result.append( QObject::tr("%1 (%2): %3" ).arg( Item.name ).arg( Item.pid ).arg( OutcomeText( Item.outcome, Item.reason, Item.code ) ) );
    return Result;
}

QString ServiceError( quint32 Code )
{
    return Code == 0 ? QString{} : Win32ErrorText( Code );
}

quint32 ServiceReplyCode( const QJsonObject& Reply )
{
    if( Reply["outcome"] == "Completed" ) return 0;
    const auto Code = Reply["nativeCode"].toString().toUInt();
    return Code ? Code : ERROR_GEN_FAILURE;
}

// 로컬로 시도하고, 접근 거부면 관리자 도우미에 같은 동작을 요청한다. 반환은 Win32 오류 코드.
quint32 ServiceRequest( hc::admin::SystemCommandSession& Session, const QString& Name, const QString& Control )
{
    using hc::system::ServiceControl;
    const auto Wide = Name.toStdWString();
    const quint32 Code = Control == "start"  ? hc::system::ControlServiceByName( Wide, ServiceControl::Start )
                         : Control == "stop"   ? hc::system::ControlServiceByName( Wide, ServiceControl::Stop )
                         : Control == "pause"  ? hc::system::ControlServiceByName( Wide, ServiceControl::Pause )
                                               : hc::system::ControlServiceByName( Wide, ServiceControl::Continue );
    if( Code != ERROR_ACCESS_DENIED || hc::permissions::Elevated() )
        return Code;
    const auto Reply = Session.Request( "service.control", { { "name", Name }, { "control", Control } } );
    return ServiceReplyCode( Reply );
}

} // namespace

SystemCommands::SystemCommands( QMainWindow* Main, CommandUiBridge* Bridge, PanelAccessor Active )
    : QObject( Main ), main_( Main ), bridge_( Bridge ), active_( std::move( Active ) )
{
    followTimer_.setSingleShot( true );
    connect( &followTimer_, &QTimer::timeout, this, &SystemCommands::followNow );
    AdminSession().SetIdleTimeout( Settings::Load().helperIdleMinutes * 60000 );
}

bool SystemCommands::Handles( const QString& Id )
{
    return Id.startsWith( "hc.system." ) || Id.startsWith( "hc.process." ) || Id.startsWith( "hc.service." ) || Id.startsWith( "hc.panel.locationMenu" );
}

CmpPanel* SystemCommands::panelOf( const QObject* Object ) const
{
    for( auto* Item = Object; Item; Item = Item->parent() )
        if( auto* Panel = qobject_cast<CmpPanel*>( const_cast<QObject*>( Item ) ) )
            return Panel;
    return nullptr;
}

CmpPanel* SystemCommands::opposite( CmpPanel* Panel ) const
{
    const auto* Set = CPanelSet::Owner( Panel );
    return Set ? Set->Target( Panel ) : nullptr;
}

CmpPanel* SystemCommands::beside( CmpPanel* Panel ) const
{
    if( auto* Other = opposite( Panel ) ) return Other;
    return Panel && Panel->AddTabOrTell() ? Panel : nullptr;
}

CSystemView* SystemCommands::target( QObject* Source ) const
{
    if( auto* View = qobject_cast<CSystemView*>( Source ) )
        return View;
    if( auto* Detail = qobject_cast<CSystemDetailView*>( Source ) )
        return Detail->Source();
    auto* Panel = active_ ? active_() : nullptr;
    // 상세 보기 패널에서 명령을 부르면 그 상세 보기의 원본을 대상으로 한다.
    if( const auto* Detail = Panel ? qobject_cast<CSystemDetailView*>( Panel->GetFocusView( Panel->CurrentTabIndex() ) ) : nullptr )
        return Detail->Source();
    return Panel ? Panel->SystemView() : nullptr;
}

int SystemCommands::ActiveKind() const
{
    auto* Panel = active_ ? active_() : nullptr;
    if( !Panel )
        return -1;
    // 상세 보기가 덮은 패널은 시스템 보기가 아니다. 원본 보기 쪽에서 명령을 쓴다.
    auto* View = qobject_cast<CSystemView*>( Panel->GetFocusView( Panel->CurrentTabIndex() ) );
    return View ? int( View->ViewKind() ) : -1;
}

void SystemCommands::status( const QString& Text ) const
{
    if( main_ ) main_->statusBar()->showMessage( Text, 8000 );
}

void SystemCommands::report( const QString& Title, const QStringList& Problems, const QString& Success ) const
{
    if( Problems.isEmpty() )
    {
        status( Success );
        return;
    }
    hc::ui::MessageDialog::warning( main_, Title, Problems.join( '\n' ) );
}

bool SystemCommands::Execute( const QString& Id, const QVariant& Argument, QObject* Source )
{
    if( Id == "hc.system.processes.open" ) { openView( 0 ); return true; }
    if( Id == "hc.system.services.open" ) { openView( 1 ); return true; }
    if( Id == "hc.system.startAdminHelper" ) { startHelper(); return true; }
    if( Id == "hc.panel.locationMenuLeft" || Id == "hc.panel.locationMenuRight" )
    {
        // 화면 순서의 첫째와 둘째 패널이다.
        const auto* Set = CPanelSet::Of( main_ );
        if( auto* Panel = Set ? Set->At( Id.endsWith( "Left" ) ? 0 : 1 ) : nullptr ) Panel->ShowLocationMenu();
        return true;
    }
    if( Id == "hc.process.run" ) { run( target( Source ) ); return true; }
    if( Id == "hc.system.followLocation" ) { setFollow( !follow_ ); return true; }
    auto* View = target( Source );
    if( !View )
    {
        status( QObject::tr("프로세스·서비스 보기에서 사용할 수 있는 명령입니다." ) );
        return false;
    }
    const bool Processes = View->ViewKind() == CSystemView::Kind::Processes;
    if( Id == "hc.system.refreshPause" ) { View->TogglePause(); RefreshState(); return true; }
    if( Id.startsWith( "hc.process." ) && !Processes ) return false;
    if( Id.startsWith( "hc.service." ) && Processes ) return false;

    if( Id == "hc.process.properties" ) processProperties( View );
    else if( Id == "hc.process.openLocation" ) openLocation( View, false );
    else if( Id == "hc.process.openLocationNewTab" ) openLocation( View, true );
    else if( Id == "hc.process.switchToWindow" )
    {
        if( const auto Current = View->CurrentProcess(); Current && !hc::system::SwitchToProcessWindow( Current->key.pid ) )
            status( QObject::tr("%1에는 전환할 창이 없습니다." ).arg( Current->name ) );
    }
    else if( Id == "hc.process.suspendToggle" ) suspend( View );
    else if( Id == "hc.process.priority" ) priority( View, Argument );
    else if( Id == "hc.process.efficiencyMode" ) efficiency( View );
    else if( Id == "hc.process.terminate" ) terminate( View, false, false );
    else if( Id == "hc.process.terminateTree" ) terminate( View, true, false );
    else if( Id == "hc.process.restart" ) terminate( View, false, true );
    else if( Id == "hc.process.copy" ) copyProcess( View, Argument );
    else if( Id == "hc.process.searchOnline" )
    {
        if( const auto Current = View->CurrentProcess() )
            QDesktopServices::openUrl( QUrl( "https://www.bing.com/search?q=" + QString::fromLatin1( QUrl::toPercentEncoding( Current->name ) ) ) );
    }
    else if( Id == "hc.process.contextMenu" || Id == "hc.service.contextMenu" ) View->ShowContextMenu();
    else if( Id == "hc.process.viewMode" ) { View->SetFlat( !View->Flat() ); RefreshState(); }
    else if( Id == "hc.process.showServices" )
    {
        const auto Current = View->CurrentProcess();
        if( !Current ) return true;
        if( View->Processes()->Services( Current->key.pid ).isEmpty() )
        {
            status( QObject::tr("%1은(는) 서비스를 호스팅하지 않습니다." ).arg( Current->name ) );
            return true;
        }
        const quint32 Pid = Current->key.pid;
        auto* Other = beside( panelOf( View ) );
        if( auto* Services = Other ? Other->ShowSystemView( 1 ) : nullptr )
            selectLater( Services, [Pid]( CSystemView* Target ) {
                if( !Target->Services() || Target->Services()->rowCount() == 0 ) return false;
                Target->SelectServiceByPid( Pid );
                return true;
            } );
    }
    else if( Id == "hc.service.properties" ) serviceProperties( View );
    else if( Id == "hc.service.openLocation" ) openLocation( View, false );
    else if( Id == "hc.service.openLocationNewTab" ) openLocation( View, true );
    else if( Id == "hc.service.start" ) serviceControl( View, "start" );
    else if( Id == "hc.service.stop" ) serviceControl( View, "stop" );
    else if( Id == "hc.service.restart" ) serviceControl( View, "restart" );
    else if( Id == "hc.service.pauseToggle" ) serviceControl( View, "pauseToggle" );
    else if( Id == "hc.service.startType" ) serviceStartType( View, Argument );
    else if( Id == "hc.service.copy" ) copyService( View, Argument );
    else if( Id == "hc.service.toggleDrivers" ) { View->SetIncludeDrivers( !View->IncludeDrivers() ); RefreshState(); }
    else if( Id == "hc.service.showProcess" )
    {
        const auto* Row = View->ServiceRow( View->CurrentService() );
        if( !Row ) return true;
        if( !Row->status.pid )
        {
            status( QObject::tr("%1 서비스는 실행 중이 아닙니다." ).arg( View->CurrentService() ) );
            return true;
        }
        const quint32 Pid = Row->status.pid;
        auto* Other = beside( panelOf( View ) );
        if( auto* Processes = Other ? Other->ShowSystemView( 0 ) : nullptr )
            selectLater( Processes, [Pid]( CSystemView* Target ) {
                if( !Target->Processes() || !Target->Processes()->HasPid( Pid ) ) return false;
                Target->SelectProcess( Pid );
                return true;
            } );
    }
    else
        return false;
    return true;
}

void SystemCommands::RefreshState()
{
    if( !bridge_ )
        return;
    const int Kind = ActiveKind();
    // 상세 보기에서 부른 명령도 원본 보기에 적용된다.
    const auto* Panel = active_ ? active_() : nullptr;
    const auto* Detail = Panel ? qobject_cast<CSystemDetailView*>( Panel->GetFocusView( Panel->CurrentTabIndex() ) ) : nullptr;
    const int Effective = Kind >= 0 ? Kind : Detail && Detail->Source() ? int( Detail->Source()->ViewKind() ) : -1;
    const auto Set = [this]( const char* Id, bool Enabled ) { if( auto* Action = bridge_->Action( Id ) ) Action->setEnabled( Enabled ); };
    const auto Check = [this]( const char* Id, bool Checked ) {
        if( auto* Action = bridge_->Action( Id ) )
        {
            Action->setCheckable( true );
            if( Action->isChecked() != Checked ) Action->setChecked( Checked );
        }
    };
    for( const auto* Id : { "hc.process.properties", "hc.process.openLocation", "hc.process.openLocationNewTab", "hc.process.switchToWindow",
                            "hc.process.suspendToggle", "hc.process.priority", "hc.process.efficiencyMode", "hc.process.terminate",
                            "hc.process.terminateTree", "hc.process.restart", "hc.process.copy", "hc.process.searchOnline", "hc.process.contextMenu",
                            "hc.process.viewMode", "hc.process.showServices" } )
        Set( Id, Effective == 0 );
    for( const auto* Id : { "hc.service.properties", "hc.service.openLocation", "hc.service.openLocationNewTab", "hc.service.start", "hc.service.stop",
                            "hc.service.restart", "hc.service.pauseToggle", "hc.service.startType", "hc.service.showProcess", "hc.service.toggleDrivers",
                            "hc.service.copy", "hc.service.contextMenu" } )
        Set( Id, Effective == 1 );
    Set( "hc.system.refreshPause", Effective >= 0 );
    Set( "hc.system.followLocation", Effective >= 0 || follow_ );
    Set( "hc.system.startAdminHelper", !hc::permissions::Elevated() );
    auto* View = target( nullptr );
    Check( "hc.system.followLocation", follow_ );
    Check( "hc.system.refreshPause", View && View->Paused() );
    Check( "hc.process.viewMode", View && View->Flat() );
    Check( "hc.service.toggleDrivers", View && View->IncludeDrivers() );
    // 서비스 단추는 현재 행의 상태를 따른다.
    if( View && Effective == 1 )
        if( const auto* Row = View->ServiceRow( View->CurrentService() ) )
        {
            using hc::system::ServiceState;
            const auto State = Row->status.state;
            Set( "hc.service.start", State == ServiceState::Stopped );
            Set( "hc.service.stop", ( State == ServiceState::Running || State == ServiceState::Paused ) && ( Row->status.controlsAccepted & SERVICE_ACCEPT_STOP ) );
            Set( "hc.service.restart", State == ServiceState::Running && ( Row->status.controlsAccepted & SERVICE_ACCEPT_STOP ) );
            Set( "hc.service.pauseToggle", State == ServiceState::Paused || ( State == ServiceState::Running && ( Row->status.controlsAccepted & SERVICE_ACCEPT_PAUSE_CONTINUE ) ) );
            Set( "hc.service.showProcess", Row->status.pid != 0 );
        }
    // 따라가기 원본이 바뀌면 새 원본을 따른다.
    if( follow_ && View && View != followSource_ )
        setFollow( true, false );
}

//////////////////////////////////////////////////////////////////////////////
/// 보기 열기·위치

void SystemCommands::openView( int Kind )
{
    auto* Panel = active_ ? active_() : nullptr;
    if( !Panel )
        return;
    // 이미 같은 보기를 가진 탭이 있으면 그 탭으로 간다.
    if( const int Tab = Panel->FindSystemTab( Kind ); Tab >= 0 && Tab != Panel->CurrentTabIndex() )
    {
        if( auto* Tabs = Panel->findChild<QTabWidget*>( "tabWidget" ) ) Tabs->setCurrentIndex( Tab );
        emit Panel->sig_NotifyPanelActivated();
        Panel->SetFocusView( Tab );
        return;
    }
    Panel->ShowSystemView( Kind );
}

void SystemCommands::revealIn( CmpPanel* Panel, const QString& Path, bool NewTab, bool Focus )
{
    if( !Panel || Path.isEmpty() )
        return;
    if( NewTab && !Panel->AddTabOrTell() ) return;
    Panel->RevealFile( Path );
    emit Panel->sigFileRevealed();
    if( Focus )
    {
        emit Panel->sig_NotifyPanelActivated();
        Panel->SetFocusView( Panel->CurrentTabIndex() );
    }
}

void SystemCommands::openLocation( CSystemView* View, bool NewTab )
{
    const auto Process = View->CurrentProcess();
    const auto Service = View->CurrentService();
    if( !Process && Service.isEmpty() ) return;
    // 경로를 읽는 동안 다른 패널을 쓰면 대상이 바뀐다. 명령을 부를 때의 대상에 연다.
    const QPointer<CmpPanel> Into = opposite( panelOf( View ) );
    RunAsync( this, [Process, Service] {
        QString Path;
        if( Process )
        {
            Path = Process->image;
            hc::system::ProcessDetails Details;
            if( Path.isEmpty() && ReadProcessDetails( Process->key, Details ) ) Path = QString::fromStdWString( Details.imagePath );
        }
        else
        {
            const auto Info = hc::admin::ReadServiceDetails( Service, &AdminSession() );
            if( !Info.configError )
                Path = QString::fromStdWString( Info.config.serviceDll.empty() ? Info.config.resolvedImage : Info.config.serviceDll );
        }
        return std::pair{ Path, !Path.isEmpty() && QFileInfo::exists( Path ) };
    }, [this, Guard = QPointer<CSystemView>( View ), Into, Had = !Into.isNull(), NewTab]( const std::pair<QString, bool>& Result ) {
        if( !Guard || !Guard->isVisible() || ( Had && !CPanelSet::Owner( Into ) ) ) return;
        if( Result.first.isEmpty() ) status( QObject::tr( "실행 파일 경로를 읽을 수 없습니다. 관리자 권한이 필요할 수 있습니다." ) );
        else if( !Result.second ) status( QObject::tr( "파일이 없습니다: %1" ).arg( QDir::toNativeSeparators( Result.first ) ) );
        else revealIn( Into ? Into.data() : panelOf( Guard ), Result.first, NewTab || !Into, true );
    } );
}

void SystemCommands::selectLater( CSystemView* View, std::function<bool( CSystemView* )> Select, int Tries )
{
    const QPointer<CSystemView> Guard( View );
    if( !Guard || Select( Guard ) || Tries <= 0 ) return;
    QTimer::singleShot( 100, this, [this, Guard, Select = std::move( Select ), Tries] {
        if( Guard ) selectLater( Guard, Select, Tries - 1 );
    } );
}

void SystemCommands::setFollow( bool Follow, bool Announce )
{
    follow_ = Follow;
    disconnect( followConnection_ );
    followSource_ = Follow ? target( nullptr ) : nullptr;
    followShown_.clear();
    followPanel_.clear();
    if( followSource_ )
    {
        followConnection_ = connect( followSource_, &CSystemView::sigCursorChanged, this, [this] {
            followTimer_.start( std::max( 50, Settings::Load().followDebounceMs ) );
        } );
        followTimer_.start( 0 );
    }
    if( !Announce )
        return;
    if( Follow && !followSource_ )
        status( QObject::tr("따라가기는 프로세스·서비스 보기에서 켭니다." ) );
    else if( const auto* Set = CPanelSet::Of( main_ ); Follow && Set && Set->Count() != 2 )
        status( Set->Count() > 2 ? QObject::tr("커서를 옮기면 대상 패널이 실행 파일 위치를 따라갑니다." ) : QObject::tr("패널이 하나뿐이라 위치를 따라갈 패널이 없습니다." ) );
    else
        status( Follow ? QObject::tr("커서를 옮기면 반대 패널이 실행 파일 위치를 따라갑니다." ) : QObject::tr("위치 따라가기를 껐습니다." ) );
}

void SystemCommands::followNow()
{
    if( !follow_ || !followSource_ )
        return;
    QString Path;
    if( const auto Current = followSource_->CurrentProcess() )
        Path = Current->image;
    else if( const auto* Row = followSource_->ServiceRow( followSource_->CurrentService() ) )
        Path = Row->image;
    // 따라가기는 포커스를 옮기지 않는다. 반대 패널이 시스템 보기면 걷지 않고 건너뛴다.
    auto* Other = opposite( panelOf( followSource_ ) );
    if( !Other || Other->SystemView() || qobject_cast<CSystemDetailView*>( Other->GetFocusView( Other->CurrentTabIndex() ) ) )
        return;
    if( Path.isEmpty() || ( Path == followShown_ && Other == followPanel_ ) || !QFileInfo::exists( Path ) )
        return;
    followShown_ = Path;
    followPanel_ = Other;
    Other->RevealFile( Path );
}

void SystemCommands::ToggleDetail()
{
    if( CloseDetail() )
        return;
    auto* View = target( nullptr );
    if( OpenDetail( View, nullptr ) ) View->EnsureKeyboardFocusOnView();
}

CSystemDetailView* SystemCommands::OpenDetail( CSystemView* View, CmpPanel* Into )
{
    auto* Set = View ? CPanelSet::Owner( View ) : nullptr;
    auto* Other = !Set ? nullptr : Into ? Into : Set->TargetOrTemporary( panelOf( View ) );
    if( !Other )
        return nullptr;
    const int Index = Other->UseFileTab();
    Other->OpenDetailView( Index, View );
    return qobject_cast<CSystemDetailView*>( Other->GetFocusView( Index ) );
}

CSystemDetailView* SystemCommands::detail() const
{
    auto* Panel = active_ ? active_() : nullptr;
    const auto* Set = Panel ? CPanelSet::Owner( Panel ) : nullptr;
    for( const auto* Each : Set ? Set->Shown() : QList<CmpPanel*>{} )
        for( int Index = 0; Index < Each->TabCount(); ++Index )
            if( auto* Detail = qobject_cast<CSystemDetailView*>( Each->GetFocusView( Index ) ) ) return Detail;
    return nullptr;
}

bool SystemCommands::CloseDetail()
{
    const auto* Detail = detail();
    if( !Detail )
        return false;
    auto* Panel = panelOf( Detail );
    for( int Index = 0; Panel && Index < Panel->TabCount(); ++Index )
        if( Panel->GetFocusView( Index ) == Detail )
        {
            Panel->CloseQuickView( Index );
            break;
        }
    return true;
}

//////////////////////////////////////////////////////////////////////////////
/// 프로세스 동작

void SystemCommands::processProperties( CSystemView* View )
{
    const auto Current = View->CurrentProcess();
    if( !Current )
        return;
    struct Properties
    {
        hc::system::ProcessDetails details;
        hc::system::VersionInfo version;
        bool found = false;
    };
    RunAsync( this, [Current] {
        Properties Result;
        Result.found = ReadProcessDetails( Current->key, Result.details );
        const auto Image = Result.details.imagePath.empty() ? Current->image.toStdWString() : Result.details.imagePath;
        if( !Image.empty() ) hc::system::ReadVersionInfo( Image, Result.version );
        return Result;
    }, [this, Guard = QPointer<CSystemView>( View ), Current, Services = View->Processes()->Services( Current->key.pid )]( const Properties& Result ) {
        if( Guard && Guard->isVisible() )
            hc::ui::ShowProcessProperties( main_, *Current, Services, Result.details, Result.version, Result.found );
    } );
}

void SystemCommands::terminate( CSystemView* View, bool Tree, bool Restart )
{
    auto Targets = Tree ? ( View->CurrentProcess() ? View->TreeOf( View->CurrentProcess()->key ) : QVector<ProcessRef>{} ) : View->SelectedProcesses();
    if( Restart && !Targets.isEmpty() ) Targets = { Targets.front() };
    if( Targets.isEmpty() )
        return;
    const auto Config = Settings::Load();
    hc::ui::TerminateChoice Choice;
    // 한 개를 끝낼 때의 확인은 설정으로 끌 수 있다. 여러 개·트리·다시 시작은 항상 묻는다.
    if( Targets.size() == 1 && !Tree && !Restart && !Config.confirmSingleTerminate
        && !IsProductImage( Targets.front().image ) && !Targets.front().critical )
    {
        Choice.accepted = true;
        Choice.graceful = Config.gracefulClose;
    }
    else
        Choice = hc::ui::ConfirmTerminate( main_, Targets, Tree, Restart );
    if( !Choice.accepted )
        return;
    const int GracefulMs = Choice.graceful ? Config.gracefulWaitSec * 1000 : 0;
    const auto Limits = ProcessLimits( Choice.allowWarned );
    const QPointer<CSystemView> Guard( View );
    RunAsync( this,
              [Targets, GracefulMs, Limits, AllowWarned = Choice.allowWarned] {
                  QVector<Attempt> Attempts;
                  QVector<ProcessRef> Denied;
                  for( const auto& Ref : Targets )
                  {
                      const auto Target = TargetOf( Ref );
                      if( GracefulMs > 0 && hc::system::HasTopLevelWindows( Target.pid )
                          && hc::system::RequestCloseWindows( Target ).outcome == hc::system::Outcome::Completed && hc::system::WaitForExit( Target, GracefulMs ) )
                      {
                          Attempts.append( { Ref.name, Ref.key.pid, "Completed", {}, 0 } );
                          continue;
                      }
                      const auto Result = hc::system::TerminateProcessTarget( Target, Limits );
                      if( NeedsHelper( Result ) ) Denied.append( Ref );
                      else Attempts.append( FromResult( Ref, Result ) );
                  }
                  if( !Denied.isEmpty() )
                  {
                      QJsonArray List;
                      for( const auto& Ref : Denied ) List.append( TargetJson( Ref ) );
                      const auto Reply = AdminSession().Request( "process.terminate", { { "targets", List }, { "gracefulMs", 0 }, { "allowWarned", AllowWarned } } );
                      const auto Results = Reply["results"].toArray();
                      for( const auto& Ref : Denied )
                      {
                          QJsonObject Found{ { "outcome", Reply["outcome"].toString() == "Completed" ? QStringLiteral( "Unknown" ) : Reply["outcome"].toString() },
                                             { "nativeCode", Reply["nativeCode"] } };
                          for( const auto& Item : Results )
                              if( quint32( Item.toObject()["pid"].toInteger() ) == Ref.key.pid ) Found = Item.toObject();
                          Attempts.append( FromReply( Ref.name, Ref.key.pid, Found ) );
                      }
                  }
                  return Attempts;
              },
              [this, Guard, Targets, Restart]( const QVector<Attempt>& Attempts ) {
                  const auto Problems = Failures( Attempts );
                  if( Guard ) Guard->Refresh();
                  if( !Restart || !Problems.isEmpty() )
                  {
                      report( Restart ? QObject::tr("프로세스 다시 시작" ) : QObject::tr("프로세스 끝내기" ), Problems, QObject::tr("프로세스 %1개를 끝냈습니다." ).arg( Attempts.size() ) );
                      return;
                  }
                  // 같은 명령줄로 다시 실행한다. 작업 폴더는 실행 파일 폴더를 쓴다.
                  const auto& Ref = Targets.front();
                  hc::system::RunRequest Request;
                  Request.command = ( Ref.commandLine.isEmpty() ? '"' + QDir::toNativeSeparators( Ref.image ) + '"' : Ref.commandLine ).toStdWString();
                  Request.directory = QDir::toNativeSeparators( QFileInfo( Ref.image ).absolutePath() ).toStdWString();
                  Request.priorityClass = Ref.priorityClass == NORMAL_PRIORITY_CLASS ? 0 : Ref.priorityClass;
                  const auto Started = hc::system::RunProcess( Request );
                  if( Started.started ) status( QObject::tr("%1을(를) 다시 시작했습니다(PID %2)." ).arg( Ref.name ).arg( Started.pid ) );
                  else report( QObject::tr("프로세스 다시 시작" ), { QObject::tr("%1을(를) 다시 실행하지 못했습니다: %2" ).arg( Ref.name, Win32ErrorText( Started.nativeCode ) ) }, {} );
              } );
}

void SystemCommands::suspend( CSystemView* View )
{
    const auto Targets = View->SelectedProcesses();
    if( Targets.isEmpty() )
        return;
    // 첫 대상이 일시 중단 상태면 모두 재개하고, 아니면 모두 일시 중단한다.
    const bool Resume = Targets.front().suspended;
    const auto Limits = ProcessLimits( false );
    const QPointer<CSystemView> Guard( View );
    RunAsync( this,
              [Targets, Resume, Limits] {
                  QVector<Attempt> Attempts;
                  hc::admin::SystemCommandSession Session( AdminSession() );
                  for( const auto& Ref : Targets )
                  {
                      if( Session.Stopped() )
                      {
                          Attempts.append( { Ref.name, Ref.key.pid, "Failed", {}, ERROR_CANCELLED } );
                          continue;
                      }
                      const auto Result = hc::system::SuspendProcessTarget( TargetOf( Ref ), !Resume, Limits );
                      if( NeedsHelper( Result ) )
                          Attempts.append( FromReply( Ref.name, Ref.key.pid, Session.Request( "process.suspend", { { "target", TargetJson( Ref ) }, { "resume", Resume } } ) ) );
                      else
                          Attempts.append( FromResult( Ref, Result ) );
                  }
                  return Attempts;
              },
              [this, Guard, Resume]( const QVector<Attempt>& Attempts ) {
                  if( Guard ) Guard->Refresh();
                  report( Resume ? QObject::tr("프로세스 재개" ) : QObject::tr("프로세스 일시 중단" ), Failures( Attempts ),
                          Resume ? QObject::tr("프로세스 %1개를 재개했습니다." ).arg( Attempts.size() ) : QObject::tr("프로세스 %1개를 일시 중단했습니다." ).arg( Attempts.size() ) );
              } );
}

void SystemCommands::priority( CSystemView* View, const QVariant& Argument )
{
    const auto Targets = View->SelectedProcesses();
    if( Targets.isEmpty() )
        return;
    quint32 Class = Argument.toUInt();
    if( !Class )
    {
        QMenu Menu( View );
        Menu.setObjectName( "hc.process.priorityMenu" );
        for( const auto Value : { REALTIME_PRIORITY_CLASS, HIGH_PRIORITY_CLASS, ABOVE_NORMAL_PRIORITY_CLASS, NORMAL_PRIORITY_CLASS, BELOW_NORMAL_PRIORITY_CLASS, IDLE_PRIORITY_CLASS } )
        {
            auto* Item = Menu.addAction( PriorityText( Value ) );
            Item->setData( quint32( Value ) );
            Item->setCheckable( true );
            Item->setChecked( Targets.front().priorityClass == Value );
        }
        auto* Chosen = Menu.exec( View->CursorPoint() );
        if( !Chosen ) return;
        Class = Chosen->data().toUInt();
    }
    if( Class == REALTIME_PRIORITY_CLASS
        && hc::ui::MessageDialog::warning( main_, QObject::tr("우선순위 변경" ), QObject::tr("실시간 우선순위는 입력 장치와 시스템 응답을 막을 수 있습니다. 계속하시겠습니까?" ),
                                           QMessageBox::Yes | QMessageBox::No, QMessageBox::No ) != QMessageBox::Yes )
        return;
    const auto Limits = ProcessLimits( false );
    const QPointer<CSystemView> Guard( View );
    RunAsync( this,
              [Targets, Class, Limits] {
                  QVector<Attempt> Attempts;
                  hc::admin::SystemCommandSession Session( AdminSession() );
                  for( const auto& Ref : Targets )
                  {
                      if( Session.Stopped() )
                      {
                          Attempts.append( { Ref.name, Ref.key.pid, "Failed", {}, ERROR_CANCELLED } );
                          continue;
                      }
                      const auto Result = hc::system::SetPriorityTarget( TargetOf( Ref ), Class, Limits );
                      if( NeedsHelper( Result ) )
                          Attempts.append( FromReply( Ref.name, Ref.key.pid, Session.Request( "process.priority", { { "target", TargetJson( Ref ) }, { "priorityClass", qint64( Class ) } } ) ) );
                      else
                          Attempts.append( FromResult( Ref, Result ) );
                  }
                  return Attempts;
              },
              [this, Guard, Class]( const QVector<Attempt>& Attempts ) {
                  if( Guard ) Guard->Refresh();
                  report( QObject::tr("우선순위 변경" ), Failures( Attempts ), QObject::tr("우선순위를 %1(으)로 바꿨습니다." ).arg( PriorityText( Class ) ) );
              } );
}

void SystemCommands::efficiency( CSystemView* View )
{
    const auto Targets = View->SelectedProcesses();
    if( Targets.isEmpty() )
        return;
    const bool Enable = Targets.front().priorityClass != IDLE_PRIORITY_CLASS;
    const auto Limits = ProcessLimits( false );
    const QPointer<CSystemView> Guard( View );
    RunAsync( this,
              [Targets, Enable, Limits] {
                  QVector<Attempt> Attempts;
                  hc::admin::SystemCommandSession Session( AdminSession() );
                  for( const auto& Ref : Targets )
                  {
                      if( Session.Stopped() )
                      {
                          Attempts.append( { Ref.name, Ref.key.pid, "Failed", {}, ERROR_CANCELLED } );
                          continue;
                      }
                      const auto Result = hc::system::SetEfficiencyTarget( TargetOf( Ref ), Enable, Limits );
                      if( NeedsHelper( Result ) )
                          Attempts.append( FromReply( Ref.name, Ref.key.pid, Session.Request( "process.efficiency", { { "target", TargetJson( Ref ) }, { "enable", Enable } } ) ) );
                      else
                          Attempts.append( FromResult( Ref, Result ) );
                  }
                  return Attempts;
              },
              [this, Guard, Enable]( const QVector<Attempt>& Attempts ) {
                  if( Guard ) Guard->Refresh();
                  report( QObject::tr("효율 모드" ), Failures( Attempts ), Enable ? QObject::tr("효율 모드를 켰습니다." ) : QObject::tr("효율 모드를 껐습니다." ) );
              } );
}

void SystemCommands::run( CSystemView* View )
{
    auto* Panel = active_ ? active_() : nullptr;
    const auto Directory = Panel && !Panel->SystemView() ? Panel->CurrentPath() : QDir::homePath();
    hc::system::RunRequest Request;
    if( !hc::ui::PromptRun( main_, Request, Directory ) )
        return;
    const QPointer<CSystemView> Guard( View );
    RunAsync( this, [Request] { return hc::system::RunProcess( Request ); },
              [this, Guard, Command = QString::fromStdWString( Request.command )]( const hc::system::RunResult& Result ) {
                  if( !Result.started )
                  {
                      if( Result.nativeCode != ERROR_CANCELLED )
                          report( QObject::tr("새 작업 실행" ), { QObject::tr("%1\n%2" ).arg( Command, Win32ErrorText( Result.nativeCode ) ) }, {} );
                      return;
                  }
                  status( Result.pid ? QObject::tr("실행했습니다(PID %1)." ).arg( Result.pid ) : QObject::tr("실행했습니다." ) );
                  if( Guard && Result.pid && Guard->ViewKind() == CSystemView::Kind::Processes )
                  {
                      const quint32 Pid = Result.pid;
                      Guard->Refresh();
                      selectLater( Guard, [Pid]( CSystemView* Target ) {
                          if( !Target->Processes()->HasPid( Pid ) ) return false;
                          Target->SelectProcess( Pid );
                          return true;
                      }, 30 );
                  }
              } );
}

void SystemCommands::copyProcess( CSystemView* View, const QVariant& Argument )
{
    auto Field = Argument.toString();
    if( Field.isEmpty() )
    {
        QMenu Menu( View );
        for( const auto& [Key, Label] : { std::pair{ "name", QObject::tr("이름" ) }, std::pair{ "pid", QObject::tr("PID" ) }, std::pair{ "commandLine", QObject::tr("명령줄" ) },
                                          std::pair{ "image", QObject::tr("이미지 경로" ) }, std::pair{ "row", QObject::tr("행 전체" ) } } )
            Menu.addAction( Label )->setData( QString( Key ) );
        auto* Chosen = Menu.exec( View->CursorPoint() );
        if( !Chosen ) return;
        Field = Chosen->data().toString();
    }
    QStringList Lines;
    for( const auto& Ref : View->SelectedProcesses() )
    {
        if( Field == "name" ) Lines << Ref.name;
        else if( Field == "pid" ) Lines << QString::number( Ref.key.pid );
        else if( Field == "commandLine" ) Lines << Ref.commandLine;
        else if( Field == "image" ) Lines << QDir::toNativeSeparators( Ref.image );
        else Lines << QStringList{ Ref.name, QString::number( Ref.key.pid ), QString::number( Ref.parentPid ), QDir::toNativeSeparators( Ref.image ), Ref.commandLine }.join( '\t' );
    }
    QApplication::clipboard()->setText( Lines.join( "\r\n" ) );
    status( QObject::tr("%1줄을 복사했습니다." ).arg( Lines.size() ) );
}

//////////////////////////////////////////////////////////////////////////////
/// 서비스 동작

void SystemCommands::serviceControl( CSystemView* View, const QString& Requested, QStringList Names )
{
    if( Names.isEmpty() ) Names = View->SelectedServices();
    if( Names.isEmpty() )
        return;
    QString Control = Requested;
    if( Control == "pauseToggle" )
    {
        const auto* Row = View->ServiceRow( Names.front() );
        Control = Row && Row->status.state == hc::system::ServiceState::Paused ? "continue" : "pause";
    }
    const QPointer<CSystemView> Guard( View );
    const auto Session = std::make_shared<hc::admin::SystemCommandSession>( AdminSession() );
    using namespace hc::system;
    struct Plan
    {
        std::vector<ServiceStatusInfo> ordered;
        QStringList names;
        QString error;
    };
    const bool Stop = Control == "stop" || Control == "restart";
    status( QObject::tr( "서비스 상태를 확인하는 중…" ) );
    RunAsync( this, [Names, Session, Stop] {
        Plan Result;
        if( !Stop ) { Result.names = Names; return Result; }
        QSet<QString> Seen;
        std::function<bool( const QString& )> Visit = [&]( const QString& Name ) {
            const auto Key = Name.toLower();
            if( Seen.contains( Key ) ) return true;
            Seen.insert( Key );
            auto Info = hc::admin::ReadServiceDetails( Name, nullptr, Session.get() );
            const auto Error = Info.dependentError ? Info.dependentError : Info.statusError;
            if( Error || ( Info.status.state != ServiceState::Running && Info.status.state != ServiceState::Paused ) )
            {
                Result.error = QObject::tr( "%1 상태 또는 종속 서비스 확인 실패 · %2" ).arg( Name,
                    Error ? ServiceError( Error ) : ServiceStateText( Info.status.state ) );
                return false;
            }
            for( const auto& Item : Info.dependents )
                if( Item.state != ServiceState::Stopped && !Visit( QString::fromStdWString( Item.name ) ) ) return false;
            Info.status.name = Name.toStdWString();
            Result.ordered.push_back( std::move( Info.status ) );
            Result.names << Name;
            return true;
        };
        for( const auto& Name : Names ) if( !Visit( Name ) ) break;
        return Result;
    }, [this, Guard, Session, Control, Stop]( const Plan& Result ) {
        if( !Guard || !Guard->isVisible() ) return;
        status( {} );
        if( !Result.error.isEmpty() ) { report( QObject::tr( "서비스 제어" ), { Result.error }, {} ); return; }
        if( Stop )
        {
            const auto Text = ( Control == "restart"
                ? QObject::tr( "종속 관계에 따라 다음 서비스를 중지한 뒤 역순으로 시작합니다. 일시 중지 상태도 복원합니다.\n\n%1\n\n계속하시겠습니까?" )
                : QObject::tr( "종속 관계에 따라 다음 서비스를 중지하시겠습니까?\n\n%1" ) ).arg( Result.names.join( '\n' ) );
            if( hc::ui::MessageDialog::warning( main_, QObject::tr( "서비스 제어" ), Text, QMessageBox::Yes | QMessageBox::No,
                                                 QMessageBox::No ) != QMessageBox::Yes || !Guard ) return;
        }
        status( QObject::tr( "서비스 제어 요청을 처리하는 중…" ) );
        RunAsync( this, [Session, Control, Result, Stop] {
            QStringList Problems;
            if( Stop )
            {
                // 대상마다 권한이 다를 수 있다. UAC 취소 시 앞선 서비스까지 중지되는 것을 막는다.
                const bool Restart = Control == "restart";
                for( const auto& Item : Result.ordered )
                {
                    const auto Name = QString::fromStdWString( Item.name );
                    auto Code = CheckServiceStop( Item.name, Item.state, Restart );
                    if( Code == ERROR_ACCESS_DENIED && !hc::permissions::Elevated() )
                        Code = ServiceReplyCode( Session->Request( "service.preflight",
                            { { "name", Name }, { "expected", int( Item.state ) }, { "restart", Restart } } ) );
                    if( Code ) return QStringList{ QObject::tr( "%1 · 중지 전 확인 실패 · %2" ).arg( Name, ServiceError( Code ) ) };
                }
                const auto Errors = StopServiceGroup( Result.ordered, Restart, [&]( const std::wstring& Name, ServiceControl Action ) {
                    return ServiceRequest( *Session, QString::fromStdWString( Name ),
                        Action == ServiceControl::Stop ? "stop" : Action == ServiceControl::Start ? "start" : "pause" );
                } );
                for( const auto& Error : Errors )
                    Problems << QObject::tr( "%1 · %2 실패 · %3" ).arg( QString::fromStdWString( Error.name ),
                        Error.control == ServiceControl::Stop ? QObject::tr( "중지" ) : QObject::tr( "상태 복원" ), ServiceError( Error.error ) );
            }
            else for( const auto& Name : Result.names )
            {
                if( Session->Stopped() ) { Problems << QObject::tr( "나머지 서비스는 처리하지 않았습니다." ); break; }
                if( const auto Code = ServiceRequest( *Session, Name, Control ) )
                    Problems << QObject::tr( "%1 · %2" ).arg( Name, ServiceError( Code ) );
            }
            return Problems;
        }, [this, Guard, Names = Result.names]( const QStringList& Problems ) {
            if( Guard ) Guard->RefreshServices( Names, false );
            report( QObject::tr( "서비스 제어" ), Problems, QObject::tr( "서비스 %1개를 처리했습니다." ).arg( Names.size() ) );
        } );
    } );
}

void SystemCommands::serviceStartType( CSystemView* View, const QVariant& Argument )
{
    const auto Names = View->SelectedServices();
    if( Names.isEmpty() )
        return;
    auto Type = Argument.toString();
    if( Type.isEmpty() )
    {
        QMenu Menu( View );
        Menu.setObjectName( "hc.service.startTypeMenu" );
        for( const auto& [Key, Label] : { std::pair{ "auto", QObject::tr("자동" ) }, std::pair{ "autoDelayed", QObject::tr("자동(지연된 시작)" ) }, std::pair{ "manual", QObject::tr("수동" ) },
                                          std::pair{ "disabled", QObject::tr("사용 안 함" ) } } )
            Menu.addAction( Label )->setData( QString( Key ) );
        auto* Chosen = Menu.exec( View->CursorPoint() );
        if( !Chosen ) return;
        Type = Chosen->data().toString();
    }
    using hc::system::StartType;
    const auto Start = Type == "auto" ? StartType::Auto : Type == "autoDelayed" ? StartType::AutoDelayed : Type == "manual" ? StartType::Manual : StartType::Disabled;
    const QPointer<CSystemView> Guard( View );
    RunAsync( this,
              [Names, Start, Type] {
                  QStringList Problems;
                  hc::admin::SystemCommandSession Session( AdminSession() );
                  for( const auto& Name : Names )
                  {
                      if( Session.Stopped() ) { Problems << QObject::tr( "나머지 서비스는 처리하지 않았습니다." ); break; }
                      hc::system::ServiceConfigChange Change;
                      Change.start = Start;
                      bool OpenDenied = false;
                      quint32 Code = hc::system::ApplyServiceConfig( Name.toStdWString(), Change, &OpenDenied );
                      if( OpenDenied && !hc::permissions::Elevated() )
                      {
                          const auto Reply = Session.Request( "service.config", { { "name", Name }, { "changes", QJsonObject{ { "startType", Type } } } } );
                          Code = ServiceReplyCode( Reply );
                      }
                      if( Code ) Problems << QObject::tr( "%1: %2" ).arg( Name, ServiceError( Code ) );
                  }
                  return Problems;
              },
              [this, Guard, Names]( const QStringList& Problems ) {
                  if( Guard ) Guard->RefreshServices( Names, true );
                  report( QObject::tr("시작 유형 변경" ), Problems, QObject::tr("서비스 %1개의 시작 유형을 바꿨습니다." ).arg( Names.size() ) );
              } );
}

void SystemCommands::serviceProperties( CSystemView* View )
{
    const auto Name = View->CurrentService();
    if( Name.isEmpty() )
        return;
    const QPointer<CSystemView> Guard( View );
    status( QObject::tr( "서비스 속성을 읽는 중…" ) );
    RunAsync( this, [Name] { return hc::admin::ReadServiceDetails( Name, &AdminSession() ); },
        [this, Name, Guard]( const hc::admin::ServiceDetails& Info ) {
        if( !Guard || !Guard->isVisible() ) return;
        status( {} );
        if( Info.configError )
        {
            auto Message = ServiceError( Info.configError );
            if( Info.configError == ERROR_ACCESS_DENIED && !AdminSessionConnected() )
                Message += QObject::tr( " 관리자 도우미를 연결한 후 다시 시도하세요." );
            report( QObject::tr( "서비스 속성" ), { Message }, {} );
            return;
        }
        QHash<QString, QString> States;
        for( const auto& Dependency : Info.config.dependencies )
        {
            const auto Key = QString::fromStdWString( Dependency );
            if( const auto* Row = Guard->ServiceRow( Key ) ) States.insert( Key.toLower(), ServiceStateText( Row->status.state ) );
        }
        hc::ui::ShowServiceProperties(
            main_, Name, Info, States,
            [Name]( const hc::system::ServiceConfigChange& Change, const QJsonObject& Json ) -> QString {
                bool OpenDenied = false;
                quint32 Code = hc::system::ApplyServiceConfig( Name.toStdWString(), Change, &OpenDenied );
                if( OpenDenied && !hc::permissions::Elevated() )
                {
                    const auto Reply = AdminSession().Request( "service.config", { { "name", Name }, { "changes", Json } } );
                    if( Reply["outcome"] == "Unknown" )
                        return QObject::tr( "저장 결과를 확인할 수 없습니다. 다시 적용하기 전에 속성을 다시 여세요." );
                    Code = ServiceReplyCode( Reply );
                }
                if( Code == ERROR_CANCELLED ) return QObject::tr( "관리자 승인을 취소했습니다. 암호는 다시 입력하세요." );
                return Code ? QObject::tr( "설정을 바꾸지 못했습니다: %1" ).arg( ServiceError( Code ) ) : QString{};
            },
            [this, Guard, Name]( const QString& Control ) {
                if( Guard ) serviceControl( Guard, Control, { Name } );
            } );
        if( Guard ) Guard->RefreshServices( { Name }, true );
    } );
}

void SystemCommands::copyService( CSystemView* View, const QVariant& Argument )
{
    auto Field = Argument.toString();
    if( Field.isEmpty() )
    {
        QMenu Menu( View );
        for( const auto& [Key, Label] : { std::pair{ "name", QObject::tr("서비스 이름" ) }, std::pair{ "displayName", QObject::tr("표시 이름" ) }, std::pair{ "image", QObject::tr("실행 파일" ) },
                                          std::pair{ "row", QObject::tr("행 전체" ) } } )
            Menu.addAction( Label )->setData( QString( Key ) );
        auto* Chosen = Menu.exec( View->CursorPoint() );
        if( !Chosen ) return;
        Field = Chosen->data().toString();
    }
    QStringList Lines;
    for( const auto& Name : View->SelectedServices() )
    {
        const auto* Row = View->ServiceRow( Name );
        if( !Row ) continue;
        const auto Display = QString::fromStdWString( Row->status.displayName );
        if( Field == "name" ) Lines << Name;
        else if( Field == "displayName" ) Lines << Display;
        else if( Field == "image" ) Lines << QDir::toNativeSeparators( Row->image );
        else Lines << QStringList{ Name, Display, ServiceStateText( Row->status.state ), Row->configLoaded ? StartTypeText( Row->start, Row->trigger ) : QString{},
                                   Row->status.pid ? QString::number( Row->status.pid ) : QString{}, QDir::toNativeSeparators( Row->image ) }.join( '\t' );
    }
    QApplication::clipboard()->setText( Lines.join( "\r\n" ) );
    status( QObject::tr("%1줄을 복사했습니다." ).arg( Lines.size() ) );
}

void SystemCommands::startHelper()
{
    if( hc::permissions::Elevated() )
    {
        status( QObject::tr("HyperCommander가 이미 관리자 권한으로 실행 중입니다." ) );
        return;
    }
    if( AdminSessionConnected() )
    {
        status( QObject::tr("관리자 도우미가 이미 연결되어 있습니다." ) );
        return;
    }
    status( QObject::tr("관리자 도우미를 시작합니다…" ) );
    RunAsync( this, [] { return AdminSession().Request( "ping", {}, 120000 ); },
              [this]( const QJsonObject& Reply ) {
                  if( Reply["outcome"].toString() == "Completed" )
                  {
                      status( QObject::tr("관리자 도우미가 연결되었습니다. 설정한 시간 동안 쓰지 않으면 스스로 끝납니다." ) );
                      NotifyAdminConnected();
                  }
                  else
                      report( QObject::tr("관리자 도우미" ), { OutcomeText( Reply["outcome"].toString(), Reply["reason"].toString(), Reply["nativeCode"].toString().toUInt() ) }, {} );
              } );
}

} // namespace hc::sys
