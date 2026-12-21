#include "stdafx.h"
#include "systemSessionService.hpp"

/// 내부 라이브러리
#include "adminChannel.hpp"
#include "registry/registryProtocol.hpp"
#include "system/environmentProcessProtocol.hpp"

/// 공통 라이브러리
#include "commonLibs/system/processActions.hpp"
#include "commonLibs/system/processInfo.hpp"
#include "commonLibs/system/processSnapshot.hpp"
#include "commonLibs/system/serviceControl.hpp"
#include "commonLibs/system/defenderExclusion.hpp"
#include "commonLibs/index/serviceProtection.hpp"
#include "indexClient.hpp"
#include "HyperIndexer/indexDataStorage.hpp"
#include <QFileInfo>
#include <utility>

/// 플랫폼
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <QSysInfo>

namespace hc::admin {
namespace {
const ChannelSpec& Spec()
{
    static const ChannelSpec Value{ "hc.system", 1, "HyperCommander-system-", "--system-session", 65536 };
    return Value;
}

std::wstring Wide( const QString& Text ) { return Text.toStdWString(); }
QString      Text( const std::wstring& Value ) { return QString::fromStdWString( Value ); }

// 조회 요청은 결과를 모르는 채 끝나도(전송 실패) 다시 보내도 된다. 동작 요청만 Unknown으로 알린다.
bool IsAction( const QString& Kind )
{
    if (Kind == "process.environment" || Kind.startsWith("process.environment.")) return false;
    if (Kind.startsWith("registry.")) return Kind == "registry.apply" || Kind == "registry.policyApply";
    return Kind != "ping" && Kind != "process.details" && Kind != "process.performance"
        && Kind != "service.query" && Kind != "service.details" && Kind != "service.preflight";
}

// 양쪽에서 같은 필드 목록을 사용한다. 누락된 계수와 실제 0을 구분한다.
template<class Visitor>
void visitPerformance( hc::system::ProcessPerformance& V, Visitor Visit )
{
    Visit( "kernelTime", V.kernelTime ); Visit( "userTime", V.userTime ); Visit( "cycles", V.cycles );
    Visit( "virtualBytes", V.virtualBytes ); Visit( "privateBytes", V.privateBytes ); Visit( "peakPrivate", V.peakPrivate );
    Visit( "workingSet", V.workingSet ); Visit( "peakWorkingSet", V.peakWorkingSet );
    Visit( "privateWorkingSet", V.privateWorkingSet ); Visit( "shareableWorkingSet", V.shareableWorkingSet );
    Visit( "sharedWorkingSet", V.sharedWorkingSet ); Visit( "faults", V.faults );
    Visit( "memoryPriority", V.memoryPriority ); Visit( "ioPriority", V.ioPriority );
    Visit( "handles", V.handles ); Visit( "peakHandles", V.peakHandles ); Visit( "gdi", V.gdi ); Visit( "user", V.user );
    Visit( "read", V.read ); Visit( "write", V.write ); Visit( "other", V.other );
}

hc::system::ProcessTarget TargetFrom( const QJsonObject& Object )
{
    hc::system::ProcessTarget Target;
    Target.pid = quint32( Object["pid"].toInteger() );
    Target.createTime = Object["created"].toString().toULongLong();
    Target.image = Wide( Object["image"].toString() );
    return Target;
}

QJsonObject ResultObject( const hc::system::ActionResult& Result )
{
    return { { "outcome", QString::fromLatin1( hc::system::OutcomeName( Result.outcome ) ) }, { "nativeCode", QString::number( Result.nativeCode ) },
             { "reason", QString::fromStdString( Result.reason ) } };
}

QJsonObject ErrorObject( unsigned long Code )
{
    return { { "outcome", Code == ERROR_SUCCESS ? "Completed" : ( Code == ERROR_ACCESS_DENIED ? "AccessDenied" : "Failed" ) }, { "nativeCode", QString::number( Code ) } };
}

QString StartTypeName( hc::system::StartType Type )
{
    using hc::system::StartType;
    switch( Type )
    {
        case StartType::Boot:        return "boot";
        case StartType::System:      return "system";
        case StartType::Auto:        return "auto";
        case StartType::AutoDelayed: return "autoDelayed";
        case StartType::Manual:      return "manual";
        case StartType::Disabled:    return "disabled";
        default:                     return {};
    }
}

hc::system::StartType StartTypeFrom( const QString& Name )
{
    if( Name == "boot" ) return hc::system::StartType::Boot;
    if( Name == "system" ) return hc::system::StartType::System;
    if( Name == "auto" ) return hc::system::StartType::Auto;
    if( Name == "autoDelayed" ) return hc::system::StartType::AutoDelayed;
    if( Name == "manual" ) return hc::system::StartType::Manual;
    if( Name == "disabled" ) return hc::system::StartType::Disabled;
    return hc::system::StartType::Unknown;
}

hc::system::ActionLimits Limits( quint32 CallerPid, bool AllowWarned )
{
    hc::system::ActionLimits Value;
    Value.callerPid = CallerPid;
    Value.blocked = { L"HyperCommander.exe", L"HyperCommanderAdmin.exe" };
    Value.product = { L"HyperCommanderUpdater.exe", L"hc-plugin-host-x64.exe", L"HyperViewer.exe", L"HyperEditor.exe", L"HyperEditorWeb.exe",
                      L"HyperCompare.exe", L"HyperSearch.exe", L"hc-search-index.exe", L"hc-indexd.exe" };
    Value.allowWarned = AllowWarned;
    return Value;
}

QJsonObject Handle( const QString& Kind, const QJsonObject& Request, quint32 CallerPid )
{
    const bool AllowWarned = Request["allowWarned"].toBool();
    if( Kind == "ping" )
        return { { "outcome", "Completed" } };
    if( Kind == "process.terminate" )
    {
        const int Graceful = std::clamp( Request["gracefulMs"].toInt( 0 ), 0, 60000 );
        QJsonArray Results;
        for( const auto& Value : Request["targets"].toArray() )
        {
            const auto Target = TargetFrom( Value.toObject() );
            if( Graceful > 0 && hc::system::HasTopLevelWindows( Target.pid ) )
                if( hc::system::RequestCloseWindows( Target ).outcome == hc::system::Outcome::Completed && hc::system::WaitForExit( Target, DWORD( Graceful ) ) )
                {
                    Results.append( QJsonObject{ { "pid", qint64( Target.pid ) }, { "outcome", "Completed" }, { "graceful", true } } );
                    continue;
                }
            auto Result = ResultObject( hc::system::TerminateProcessTarget( Target, Limits( CallerPid, AllowWarned ) ) );
            Result["pid"] = qint64( Target.pid );
            Results.append( Result );
        }
        return { { "outcome", "Completed" }, { "results", Results } };
    }
    if( Kind == "process.suspend" )
        return ResultObject( hc::system::SuspendProcessTarget( TargetFrom( Request["target"].toObject() ), !Request["resume"].toBool(), Limits( CallerPid, AllowWarned ) ) );
    if( Kind == "process.priority" )
        return ResultObject( hc::system::SetPriorityTarget( TargetFrom( Request["target"].toObject() ), quint32( Request["priorityClass"].toInteger() ), Limits( CallerPid, AllowWarned ) ) );
    if( Kind == "process.efficiency" )
        return ResultObject( hc::system::SetEfficiencyTarget( TargetFrom( Request["target"].toObject() ), Request["enable"].toBool(), Limits( CallerPid, AllowWarned ) ) );
    if( Kind == "service.details" )
    {
        const auto Info = ReadServiceDetails( Request["name"].toString() );
        const auto& Config = Info.config;
        const auto& Failure = Config.failure;
        QJsonArray Dependencies, Privileges, Actions, Dependents;
        for( const auto& Item : Config.dependencies ) Dependencies.append( Text( Item ) );
        for( const auto& Item : Config.privileges ) Privileges.append( Text( Item ) );
        for( const auto& Item : Failure.actions )
            Actions.append( QJsonObject{ { "type", qint64( Item.type ) }, { "delay", qint64( Item.delayMs ) } } );
        for( const auto& Item : Info.dependents )
            Dependents.append( QJsonObject{ { "name", Text( Item.name ) }, { "displayName", Text( Item.displayName ) }, { "state", int( Item.state ) } } );
        QJsonObject Result{
            { "outcome", "Completed" }, { "configError", qint64( Info.configError ) }, { "dependentError", qint64( Info.dependentError ) },
            { "statusError", qint64( Info.statusError ) }, { "state", int( Info.status.state ) }, { "controls", qint64( Info.status.controlsAccepted ) },
            { "start", StartTypeName( Config.start ) }, { "trigger", Config.triggerStart },
            { "binaryPath", Text( Config.binaryPath ) },
            { "account", Text( Config.account ) },
            { "displayName", Text( Config.displayName ) },
            { "description", Text( Config.description ) },
            { "resolvedImage", Text( Config.resolvedImage ) },
            { "serviceDll", Text( Config.serviceDll ) },
            { "loadOrderGroup", Text( Config.loadOrderGroup ) },
            { "type", qint64( Config.type ) },
            { "triggerCount", qint64( Config.triggerCount ) },
            { "errorControl", qint64( Config.errorControl ) },
            { "sidType", qint64( Config.sidType ) },
            { "launchProtected", qint64( Config.launchProtected ) },
            { "dependencies", Dependencies }, { "privileges", Privileges }, { "dependents", Dependents },
            { "actions", Actions }, { "reset", qint64( Failure.resetPeriodSec ) }, { "reboot", Text( Failure.rebootMessage ) },
            { "command", Text( Failure.command ) }, { "nonCrash", Failure.onNonCrashFailures }
        };
        if( QJsonDocument( Result ).toJson( QJsonDocument::Compact ).size() > 64000 ) return ErrorObject( ERROR_MORE_DATA );
        return Result;
    }
    if( Kind == "service.query" )
    {
        hc::system::ServiceConfig Config;
        uint32_t Error = 0;
        if( !hc::system::QueryServiceConfiguration( Wide( Request["name"].toString() ), Config, &Error ) )
            return ErrorObject( Error ? Error : ERROR_GEN_FAILURE );
        return { { "outcome", "Completed" }, { "startType", StartTypeName( Config.start ) }, { "trigger", Config.triggerStart },
                 { "account", Text( Config.account ) }, { "description", Text( Config.description ) }, { "image", Text( Config.resolvedImage ) },
                 { "binaryPath", Text( Config.binaryPath ) } };
    }
    if( Kind == "process.performance" )
    {
        const auto Pid = Request["pid"].toInteger();
        const auto Created = Request["created"].toString().toULongLong();
        if( Pid <= 0 || Pid > UINT32_MAX || !Created ) return ErrorObject( ERROR_INVALID_PARAMETER );
        auto Value = hc::system::QueryProcessPerformance( { quint32( Pid ), Created } );
        auto Result = ErrorObject( Value.error );
        if( Value.error ) return Result;
        visitPerformance( Value, [&]<class T>( const char* Name, const std::optional<T>& Field ) {
            if( !Field ) return;
            if constexpr( std::is_same_v<T, hc::system::ProcessPerformance::Io> )
                Result[Name] = QJsonArray{ QString::number( Field->operations ), QString::number( Field->bytes ) };
            else Result[Name] = QString::number( *Field );
        } );
        return Result;
    }
    if( Kind == "process.details" )
    {
        hc::system::ProcessDetails Details;
        if( !hc::system::QueryProcessDetails( quint32( Request["pid"].toInteger() ), Request["created"].toString().toULongLong(), Details ) )
            return { { "outcome", "Failed" }, { "nativeCode", QString::number( GetLastError() ) } };
        return { { "outcome", "Completed" }, { "opened", Details.opened }, { "image", Text( Details.imagePath ) }, { "commandLine", Text( Details.commandLine ) },
                 { "user", Text( Details.userName ) }, { "userSid", Text( Details.userSid ) }, { "integrity", int( Details.integrity ) },
                 { "elevated", Details.elevated }, { "wow64", Details.wow64 }, { "priorityClass", qint64( Details.priorityClass ) },
                 { "critical", Details.critical }, { "protected", Details.protectedProcess }, { "packaged", Details.packaged },
                 { "package", Text( Details.packageName ) } };
    }
    if (Kind == "index.maintenance") {
        const auto Action = Request["action"].toString();
        // contentMove·contentRecreate: 본문 색인 파일 위치 변경(root = 새 폴더). 옮기기는 복사 시간이 걸리므로 오래 기다린다.
        const bool Relocate = Action == "contentMove" || Action == "contentRecreate";
        if (Action != "rebuild" && Action != "content" && Action != "contentRebuild" && !Relocate) return ErrorObject(ERROR_INVALID_PARAMETER);
        const auto Type = Action == "rebuild" ? hc::index::Message::RebuildVolume : hc::index::Message::RefreshContent;
        auto Payload = Action == "contentRebuild" ? QByteArray("rebuild") : Request["root"].toString().toUtf8();
        if (Relocate) Payload.prepend(Action == "contentMove" ? "move:" : "recreate:");
        const auto Reply = hc::index::IndexClient(QStringLiteral("HyperCommander.Index")).Request(Type, Payload, Relocate ? 3600000 : 3000);
        return ErrorObject(Reply ? ERROR_SUCCESS : ERROR_NOT_READY);
    }
    if (Kind == "index.defender") {
        // Microsoft Defender 프로세스 예외: 이 설치(관리자 도우미와 같은 폴더)의 hc-indexd.exe 전체 경로만 넣고 뺀다.
        // 요청이 준 경로가 그 파일과 다르면(다른 폴더, 다른 이름, 연결 경로로 가리킨 파일) 거부한다.
        const auto Action = Request["action"].toString();
        if (Action != "add" && Action != "remove" && Action != "query") return ErrorObject(ERROR_INVALID_PARAMETER);
        const QFileInfo Expected(QDir(QCoreApplication::applicationDirPath()).filePath("hc-indexd.exe"));
        const QFileInfo Given(Request["path"].toString());
        const auto Canonical = Expected.canonicalFilePath();
        if (Canonical.isEmpty() || !Expected.isFile() || Expected.isSymLink() || Given.canonicalFilePath().compare(Canonical, Qt::CaseInsensitive)
            || !SameImage(Given.absoluteFilePath(), Expected.absoluteFilePath()))
            return ErrorObject(ERROR_ACCESS_DENIED);
        const auto Image = QDir::toNativeSeparators(Canonical).toStdWString();
        const auto Status = hc::system::QueryDefenderStatus();
        const auto Availability = Status.availability == hc::system::DefenderAvailability::Active ? "active"
            : Status.availability == hc::system::DefenderAvailability::Passive ? "passive"
            : Status.availability == hc::system::DefenderAvailability::Absent ? "absent" : "unknown";
        if (Status.availability != hc::system::DefenderAvailability::Active) {
            auto Result = ErrorObject(Status.error ? Status.error : ERROR_SERVICE_DISABLED);
            Result["defender"] = Availability;
            return Result;
        }
        if (Action != "query")
            if (const auto Code = hc::system::SetDefenderProcessExclusion(Image, Action == "add")) {
                auto Result = ErrorObject(Code);
                Result["defender"] = Availability;
                return Result;
            }
        uint32_t Error = 0;
        const auto Excluded = hc::system::DefenderProcessExcluded(Image, &Error);
        QJsonObject Result{{"outcome", "Completed"}, {"defender", Availability}, {"path", QDir::toNativeSeparators(Canonical)}};
        if (Excluded) Result["excluded"] = *Excluded;
        else Result["queryError"] = QString::number(Error);
        return Result;
    }
    if (Kind == "index.settings") {
        const auto Config = Request["config"];
        const auto Expected = Request["expected"];
        if (!Config.isObject() || !Expected.isObject()) return ErrorObject(ERROR_INVALID_DATA);
        const auto Payload = QJsonDocument(QJsonObject{{"expected", Expected}, {"config", Config}, {"merge", Request["merge"].toBool()}}).toJson(QJsonDocument::Compact);
        const auto Reply = hc::index::IndexClient(QStringLiteral("HyperCommander.Index")).Request(hc::index::Message::SetConfig, Payload, 30000);
        if (Reply && Request["merge"].toBool()) {
            auto Result = QJsonDocument::fromJson(*Reply).object();
            if (!Result.contains("problem")) return ErrorObject(ERROR_INVALID_DATA);
            Result["outcome"] = "Completed";
            return Result;
        }
        return ErrorObject(Reply ? ERROR_SUCCESS : ERROR_WRITE_FAULT);
    }
    if (Kind == "index.moveData") {
        const auto Parent = Request["parent"];
        if (!Parent.isString() || Parent.toString().isEmpty()) return ErrorObject(ERROR_INVALID_PARAMETER);
        const auto Move = hc::index::RelocateServiceData(Parent.toString(), QCoreApplication::applicationDirPath());
        auto Result = ErrorObject(Move.error_);
        Result["path"] = Move.path_;
        Result["remainingFiles"] = Move.remainingFiles_;
        Result["restartError"] = qint64(Move.restartError_);
        return Result;
    }
    if (Kind == "index.serviceMode") {
        const auto Enable = Request["enable"];
        const auto AcceptRisk = Request["acceptWritableInstallRisk"];
        if (!Enable.isBool() || !(AcceptRisk.isUndefined() || AcceptRisk.isBool())) return ErrorObject(ERROR_INVALID_PARAMETER);
        const auto Root = std::filesystem::path(QDir::toNativeSeparators(QCoreApplication::applicationDirPath()).toStdWString());
        const auto Command = L"\"" + (Root / L"hc-indexd.exe").wstring() + L"\" service";
        constexpr auto Name = L"HyperCommanderIndex";
        if (!Enable.toBool()) {
            // Removal lowers privilege, so it needs no installation check; the command must name this root.
            const auto Code = hc::system::RemoveMatchingService(Name, Command);
            if (Code == ERROR_SUCCESS) hc::index::service::ClearWritableInstall();
            return ErrorObject(Code == ERROR_SERVICE_DOES_NOT_EXIST ? ERROR_SUCCESS : Code);
        }
        // 일반 사용자가 바꿀 수 있는 설치(권한·소유자 사유만 있음)는 사용자가 위험 안내를 확인했을 때만 등록하고,
        // 그 동의를 서비스의 HKLM Parameters 키에 남긴다. 연결 경로·해석할 수 없는 DACL 사유는 언제나 거절한다.
        const auto Report = hc::index::service::ReportInstallation(Root);
        const bool Writable = Report.reason_ && Report.overridable_;
        if (Report.reason_ && !(Writable && AcceptRisk.toBool())) return ErrorObject(ERROR_ACCESS_DENIED);
        const auto Created = hc::system::RegisterDelayedService(Name, L"HyperCommander File Index", Command);
        if (Created == ERROR_SERVICE_EXISTS) {
            hc::system::ServiceConfig Existing;
            if (!hc::system::QueryServiceConfiguration(Name, Existing) || _wcsicmp(Existing.binaryPath.c_str(), Command.c_str()))
                return ErrorObject(ERROR_SERVICE_NOT_IN_EXE);
        } else if (Created) return ErrorObject(Created);
        if (const auto Recorded = Writable ? hc::index::service::RecordWritableInstall(Root) : hc::index::service::ClearWritableInstall()) {
            if (!Created) hc::system::RemoveMatchingService(Name, Command);
            return ErrorObject(Recorded);
        }
        const auto Started = hc::system::ControlServiceByName(Name, hc::system::ServiceControl::Start, {}, 30000);
        if (Started == ERROR_SERVICE_ALREADY_RUNNING) return ErrorObject(ERROR_SUCCESS);
        if (Started && !Created) hc::system::RemoveMatchingService(Name, Command);
        return ErrorObject(Started);
    }
    if( Kind == "service.preflight" )
        return ErrorObject( hc::system::CheckServiceStop( Wide( Request["name"].toString() ),
            hc::system::ServiceState( Request["expected"].toInt() ), Request["restart"].toBool() ) );
    if( Kind == "service.control" )
    {
        const auto Name = Wide( Request["name"].toString() );
        const auto Control = Request["control"].toString();
        if( Name.empty() )
            return ErrorObject( ERROR_INVALID_PARAMETER );
        if( Control == "restart" )
            return ErrorObject( hc::system::RestartServiceByName( Name ) );
        const auto Code = Control == "start"      ? hc::system::ControlServiceByName( Name, hc::system::ServiceControl::Start )
                          : Control == "stop"     ? hc::system::ControlServiceByName( Name, hc::system::ServiceControl::Stop )
                          : Control == "pause"    ? hc::system::ControlServiceByName( Name, hc::system::ServiceControl::Pause )
                          : Control == "continue" ? hc::system::ControlServiceByName( Name, hc::system::ServiceControl::Continue )
                                                  : ERROR_INVALID_PARAMETER;
        return ErrorObject( Code );
    }
    if( Kind == "service.config" )
    {
        const auto Name = Wide( Request["name"].toString() );
        const auto Changes = Request["changes"].toObject();
        if( Name.empty() )
            return ErrorObject( ERROR_INVALID_PARAMETER );
        hc::system::ServiceConfigChange Change;
        if( Changes.contains( "startType" ) ) Change.start = StartTypeFrom( Changes["startType"].toString() );
        if( Changes.contains( "displayName" ) ) Change.displayName = Wide( Changes["displayName"].toString() );
        if( Changes.contains( "description" ) ) Change.description = Wide( Changes["description"].toString() );
        if( Changes.contains( "errorControl" ) ) Change.errorControl = quint32( Changes["errorControl"].toInteger() );
        if( Changes.contains( "sidType" ) ) Change.sidType = quint32( Changes["sidType"].toInteger() );
        if( Changes.contains( "account" ) )
        {
            Change.account = Wide( Changes["account"].toString() );
            if( Changes.contains( "password" ) ) Change.password = Wide( Changes["password"].toString() );
        }
        if( Changes.contains( "failure" ) )
        {
            const auto Failure = Changes["failure"].toObject();
            hc::system::FailureActions Actions;
            Actions.resetPeriodSec = quint32( Failure["resetPeriodSec"].toInteger() );
            Actions.command = Wide( Failure["command"].toString() );
            Actions.rebootMessage = Wide( Failure["rebootMessage"].toString() );
            Actions.onNonCrashFailures = Failure["onNonCrashFailures"].toBool();
            for( const auto& Item : Failure["actions"].toArray() )
                Actions.actions.push_back( { quint32( Item.toObject()["type"].toInteger() ), quint32( Item.toObject()["delayMs"].toInteger() ) } );
            Change.failure = Actions;
        }
        if( Change.start && *Change.start == hc::system::StartType::Unknown )
            return ErrorObject( ERROR_INVALID_PARAMETER );
        const auto Code = hc::system::ApplyServiceConfig( Name, Change );
        if( Change.password )
            SecureZeroMemory( Change.password->data(), Change.password->size() * sizeof( wchar_t ) );
        return ErrorObject( Code );
    }
    return { { "outcome", "Rejected" }, { "nativeCode", QString::number( ERROR_INVALID_FUNCTION ) } };
}
} // namespace

SystemSessionClient::SystemSessionClient( QString Helper, Launcher Launch, bool Elevated )
    : helper_( std::move( Helper ) ), launcher_( std::move( Launch ) ), elevated_( Elevated )
{
}

SystemSessionClient::~SystemSessionClient() = default;

bool SystemSessionClient::Connected() const
{
    // UI 타이머와 표본 반영은 실행기나 전송 완료를 기다리지 않는다.
    std::unique_lock Lock( mutex_, std::try_to_lock );
    if( Lock.owns_lock() )
        connected_ = channel_ && channel_->Connected() && !channel_->Cancelled() && channel_->HelperAlive();
    return connected_.load() && !disconnect_.load();
}

void SystemSessionClient::Close()
{
    std::lock_guard Lock( mutex_ );
    channel_.reset();
    connected_ = false;
    disconnect_ = false;
}

QJsonObject SystemSessionClient::RequestIfConnected( const QString& Kind, QJsonObject Payload, unsigned long Timeout )
{
    // 확인과 전송을 한 잠금 안에서 한다. 그 사이 도우미가 끝나도 새로 띄우지 않는다.
    std::lock_guard Lock( mutex_ );
    if( disconnect_ || !channel_ || !channel_->Connected() || channel_->Cancelled() || !channel_->HelperAlive() )
        return { { "outcome", "Unavailable" }, { "nativeCode", QString::number( ERROR_NOT_CONNECTED ) } };
    Payload["kind"] = Kind;
    Payload["requestId"] = NewId();
    auto Reply = channel_->Exchange( std::move( Payload ), Timeout, IsAction( Kind ) );
    if( channel_->Cancelled() ) connected_ = false;
    return Reply;
}

bool SystemSessionClient::ReadPerformanceIfConnected( const hc::system::ProcessKey& Key, hc::system::ProcessPerformance& Value )
{
    const auto Reply = RequestIfConnected( "process.performance",
        { { "pid", qint64( Key.pid ) }, { "created", QString::number( Key.createTime ) } } );
    if( Reply["outcome"] != "Completed" ) return false;
    visitPerformance( Value, [&]<class T>( const char* Name, std::optional<T>& Field ) {
        const auto Item = Reply.value( Name );
        if( Item.isUndefined() ) return;
        if constexpr( std::is_same_v<T, hc::system::ProcessPerformance::Io> )
        {
            const auto Pair = Item.toArray();
            if( Pair.size() == 2 ) Field = T{ Pair.at( 0 ).toString().toULongLong(), Pair.at( 1 ).toString().toULongLong() };
        }
        else Field = T( Item.toString().toULongLong() );
    } );
    Value.error = 0;
    return true;
}

QJsonObject SystemSessionClient::Request( const QString& Kind, QJsonObject Payload, unsigned long Timeout )
{
    const auto Failures = failedStarts_.load();
    std::lock_guard Lock( mutex_ );
    if( disconnect_ ) return TransportError( false, ERROR_CANCELLED );
    // 동시에 같은 승인을 기다리던 요청은 그 거절을 공유한다.
    if( Failures != failedStarts_ ) return lastFailure_;
    if( channel_ && ( channel_->Cancelled() || ( channel_->Connected() && !channel_->HelperAlive() ) ) )
        channel_.reset();
    const bool Opening = !channel_;
    if( Opening )
    {
        connected_ = false;
        starting_ = true;
        channel_ = std::make_unique<ChannelClient>( Spec(), elevated_, helper_, launcher_ );
        channel_->SetBootstrap( { { "idleMs", idleMs_.load() } } );
    }
    Payload["kind"] = Kind;
    Payload["requestId"] = NewId();
    auto Reply = channel_->Exchange( std::move( Payload ), Timeout, IsAction( Kind ) );
    connected_ = !channel_->Cancelled() && channel_->Connected() && channel_->HelperAlive();
    if( Opening )
    {
        if( connected_ ) ++generation_;
        else
        {
            // 다른 요청의 결과나 민감한 데이터는 공유하지 않는다.
            lastFailure_ = TransportError( false, Reply["nativeCode"].toString().toUInt() );
            ++failedStarts_;
        }
        starting_ = false;
    }
    // 비밀번호가 담긴 요청 객체는 이 함수가 끝나면 사라진다. 응답에는 비밀번호를 넣지 않는다.
    return Reply;
}

QJsonObject SystemCommandSession::Request( const QString& Kind, QJsonObject Payload )
{
    if( stopped_ ) return TransportError( false, ERROR_CANCELLED );
    const bool Existing = std::exchange( attempted_, true );
    auto Reply = Existing ? client_.RequestIfConnected( Kind, std::move( Payload ), 60000 )
                          : client_.Request( Kind, std::move( Payload ) );
    stopped_ = Reply["outcome"] == "Unavailable" || Reply["outcome"] == "Unknown"
        || Reply["nativeCode"].toString().toUInt() == ERROR_CANCELLED;
    return Reply;
}

ServiceDetails ReadServiceDetails( const QString& Name, SystemSessionClient* Client, SystemCommandSession* Command )
{
    ServiceDetails Info;
    const auto Service = Wide( Name );
    if( !hc::system::QueryServiceConfiguration( Service, Info.config, &Info.configError ) && !Info.configError ) Info.configError = ERROR_GEN_FAILURE;
    if( !hc::system::QueryServiceStatusInfo( Service, Info.status, &Info.statusError ) && !Info.statusError ) Info.statusError = ERROR_GEN_FAILURE;
    if( !hc::system::QueryDependents( Service, Info.dependents, &Info.dependentError ) && !Info.dependentError ) Info.dependentError = ERROR_GEN_FAILURE;
    if( Command ? ( Info.dependentError != ERROR_ACCESS_DENIED && Info.statusError != ERROR_ACCESS_DENIED )
                : ( !Client || !Client->Connected() || ( Info.configError != ERROR_ACCESS_DENIED && Info.dependentError != ERROR_ACCESS_DENIED
                    && Info.statusError != ERROR_ACCESS_DENIED ) ) )
        return Info;
    const QJsonObject Payload{ { "name", Name } };
    const auto Reply = Command ? Command->Request( "service.details", Payload ) : Client->RequestIfConnected( "service.details", Payload );
    if( Reply["outcome"] != "Completed" || !Reply.contains( "dependentError" ) )
    {
        const auto Code = Reply["nativeCode"].toString().toUInt();
        if( Code && Info.dependentError ) Info.dependentError = Code;
        if( Code && Info.configError ) Info.configError = Code;
        return Info;
    }
    if( Info.dependentError )
    {
        Info.dependentError = quint32( Reply["dependentError"].toInteger( ERROR_INVALID_DATA ) );
        Info.dependents.clear();
        for( const auto& Value : Reply["dependents"].toArray() )
        {
            const auto Item = Value.toObject();
            Info.dependents.push_back( { Wide( Item["name"].toString() ), Wide( Item["displayName"].toString() ), 0,
                                        hc::system::ServiceState( Item["state"].toInt() ) } );
        }
    }
    if( Info.statusError )
    {
        Info.statusError = quint32( Reply["statusError"].toInteger( ERROR_INVALID_DATA ) );
        Info.status.state = hc::system::ServiceState( Reply["state"].toInt() );
        Info.status.controlsAccepted = quint32( Reply["controls"].toInteger() );
    }
    if( !Info.configError ) return Info;
    Info.configError = quint32( Reply["configError"].toInteger( ERROR_INVALID_DATA ) );
    auto& Config = Info.config;
    Config = {};
    Config.start = StartTypeFrom( Reply["start"].toString() );
    Config.triggerStart = Reply["trigger"].toBool();
    Config.binaryPath = Wide( Reply["binaryPath"].toString() );
    Config.account = Wide( Reply["account"].toString() );
    Config.displayName = Wide( Reply["displayName"].toString() );
    Config.description = Wide( Reply["description"].toString() );
    Config.resolvedImage = Wide( Reply["resolvedImage"].toString() );
    Config.serviceDll = Wide( Reply["serviceDll"].toString() );
    Config.loadOrderGroup = Wide( Reply["loadOrderGroup"].toString() );
    Config.type = quint32( Reply["type"].toInteger() );
    Config.triggerCount = quint32( Reply["triggerCount"].toInteger() );
    Config.errorControl = quint32( Reply["errorControl"].toInteger() );
    Config.sidType = quint32( Reply["sidType"].toInteger() );
    Config.launchProtected = quint32( Reply["launchProtected"].toInteger() );
    for( const auto& Item : Reply["dependencies"].toArray() ) Config.dependencies.push_back( Wide( Item.toString() ) );
    for( const auto& Item : Reply["privileges"].toArray() ) Config.privileges.push_back( Wide( Item.toString() ) );
    Config.failure.resetPeriodSec = quint32( Reply["reset"].toInteger() );
    Config.failure.command = Wide( Reply["command"].toString() );
    Config.failure.rebootMessage = Wide( Reply["reboot"].toString() );
    Config.failure.onNonCrashFailures = Reply["nonCrash"].toBool();
    for( const auto& Value : Reply["actions"].toArray() )
    {
        const auto Item = Value.toObject();
        Config.failure.actions.push_back( { quint32( Item["type"].toInteger() ), quint32( Item["delay"].toInteger() ) } );
    }
    return Info;
}

unsigned long ExecuteSystemSession( const QJsonObject& Bootstrap, const QString& ExpectedCaller, bool RequireElevation, const QString& RegistryTestRoot )
{
    if( RequireElevation && !Bootstrap["elevated"].toBool() )
        return ERROR_INVALID_PARAMETER;
    AcceptedChannel Channel;
    if( const auto Code = AcceptChannel( Bootstrap, Spec(), ExpectedCaller, Channel ) )
        return Code;
    hc::registry::WinRegistryBackend RegistryBackend;
    // AcceptChannel has checked this SID against the still-open parent process.
    // In over-the-shoulder UAC the helper's HKCU belongs to a different account.
    hc::registry::RegistrySessionServer Registry(RegistryBackend, Bootstrap["callerSid"].toString(),
        QString::fromLatin1(QSysInfo::machineUniqueId().toHex()), RegistryTestRoot);
    const auto Idle = static_cast<unsigned long>( std::clamp( Bootstrap["idleMs"].toInt( 600000 ), 60000, 7200000 ) );
    hc::environment::ProcessEnvironmentServer Environment;
    QHash<QString, QJsonObject> Receipts;
    while( Channel.ParentAlive() )
    {
        const auto Request = ReceiveFrame( Channel.pipe, Spec(), Channel.nonce, Idle );
        if( !Request )
            return Channel.ParentAlive() ? ERROR_TIMEOUT : ERROR_BROKEN_PIPE;
        const auto Kind = ( *Request )["kind"].toString(), RequestId = ( *Request )["requestId"].toString();
        if( QUuid( RequestId ).isNull() )
            return ERROR_INVALID_PARAMETER;
        QJsonObject Reply;
        if( Receipts.contains( RequestId ) )
            Reply = Receipts.value( RequestId );
        else
        {
            const bool EnvironmentRead = Kind == "process.environment" || Kind.startsWith("process.environment.");
            Reply = EnvironmentRead ? Environment.Handle(Kind, *Request) : Kind.startsWith("registry.") ? Registry.Handle(Kind, *Request) : Handle( Kind, *Request, Channel.parentPid );
            Reply["requestId"] = RequestId;
            if( Receipts.size() >= 256 )
                Receipts.clear();
            // Environment chunks may contain credentials: retain them only in
            // the short-lived explicitly released snapshot, never in receipts.
            if (!EnvironmentRead) Receipts.insert( RequestId, Reply );
        }
        if( !SendFrame( Channel.pipe, Reply, Spec(), Channel.nonce ) )
            return ERROR_BROKEN_PIPE;
    }
    return ERROR_SUCCESS;
}

} // namespace hc::admin
