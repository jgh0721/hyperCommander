#include "stdafx.h"
#include "commonLibs/system/imageInfo.hpp"
#include "commonLibs/system/processActions.hpp"
#include "commonLibs/system/processInfo.hpp"
#include "commonLibs/system/processSnapshot.hpp"
#include "commonLibs/system/serviceControl.hpp"
#include "UniqueLibs/systemSessionService.hpp"
#include <QElapsedTimer>
#include <QSemaphore>
#include <thread>

#include <QtTest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QTemporaryFile>

#include <atomic>
#include <thread>

using namespace hc::system;

namespace {
struct Child
{
    PROCESS_INFORMATION info{};
    explicit Child( const QString& Arguments )
    {
        const auto Program = QCoreApplication::applicationFilePath();
        auto Command = ( '"' + QDir::toNativeSeparators( Program ) + "\" " + Arguments ).toStdWString();
        STARTUPINFOW Startup{};
        Startup.cb = sizeof( Startup );
        CreateProcessW( reinterpret_cast<LPCWSTR>( Program.utf16() ), Command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &Startup, &info );
    }
    ~Child()
    {
        if( info.hProcess )
        {
            TerminateProcess( info.hProcess, 0 );
            WaitForSingleObject( info.hProcess, 5000 );
            CloseHandle( info.hProcess );
            CloseHandle( info.hThread );
        }
    }
    ProcessTarget Target() const
    {
        return { info.dwProcessId, ProcessCreateTime( info.hProcess ), ProcessImagePath( info.hProcess ) };
    }
};

const ProcessEntry* Find( const Snapshot& Value, uint32_t Pid )
{
    for( const auto& Entry : Value.processes )
        if( Entry.sample.key.pid == Pid )
            return &Entry;
    return nullptr;
}

void Spin( std::chrono::milliseconds Duration )
{
    const auto End = std::chrono::steady_clock::now() + Duration;
    volatile uint64_t Value = 0;
    while( std::chrono::steady_clock::now() < End )
        Value = Value + 1;
}
} // namespace

class SystemCoreTests : public QObject
{
    Q_OBJECT
private slots:
    void cpuFormulas()
    {
        CpuInterval Interval;
        Interval.elapsed100ns = 1.0e7;   // 1초
        Interval.processors = 4;
        QCOMPARE( CpuPercentByTime( 1.0e7, Interval ), 25.0 );  // 한 코어 전체
        QCOMPARE( CpuPercentByTime( 4.0e7, Interval ), 100.0 );
        QCOMPARE( CpuPercentByTime( 9.0e7, Interval ), 100.0 ); // 상한
        Interval.processCycles = 300;
        Interval.idleCycles = 700;
        QCOMPARE( CpuPercentByCycles( 100, Interval ), -1.0 );  // 사이클 정보 없음
        Interval.cyclesValid = true;
        QCOMPARE( CpuPercentByCycles( 100, Interval ), 10.0 );
        Interval.interruptShare = 0.5;
        QCOMPARE( CpuPercentByCycles( 100, Interval ), 5.0 );
        QVERIFY( CycleIntervalPlausible( Interval, 0.68 ) );
        QVERIFY( !CycleIntervalPlausible( Interval, 0.2 ) );    // 유휴 몫이 크게 어긋남
        QVERIFY( CycleIntervalPlausible( Interval, -1.0 ) );    // 시간 기준 없음
    }

    void snapshotMeasuresOwnLoad()
    {
        ProcessCollector Collector;
        Snapshot First, Second;
        QVERIFY( Collector.Sample( First ) );
        QVERIFY( First.baseline );
        QVERIFY( First.processes.size() > 10 );
        QVERIFY( Find( First, 0 ) && Find( First, 4 ) );
        Spin( std::chrono::milliseconds( 400 ) );
        QVERIFY( Collector.Sample( Second ) );
        QVERIFY( !Second.baseline );
        const auto* Self = Find( Second, GetCurrentProcessId() );
        QVERIFY( Self );
        QVERIFY2( Self->cpu > 0.0, qPrintable( QString::number( Self->cpu ) ) );
        // 한 스레드는 코어 하나를 넘지 못한다(측정 오차를 감안).
        QVERIFY2( Self->cpu <= 100.0 / Second.totals.processors * 1.5 + 1.0, qPrintable( QString::number( Self->cpu ) ) );
        double Sum = 0;
        for( const auto& Entry : Second.processes )
            if( Entry.cpu > 0 ) Sum += Entry.cpu;
        Sum += Second.totals.interruptCpu;
        QVERIFY2( Sum > 60.0 && Sum < 140.0, qPrintable( QString::number( Sum ) ) );
        QVERIFY( Second.totals.physicalTotal > 0 && Second.totals.commitLimit > 0 );
    }

    void measuredProcessIo()
    {
        ProcessCollector Collector;
        Snapshot Before, After;
        QTemporaryFile Temp;
        QVERIFY( Temp.open() );
        const ProcessKey Key{ GetCurrentProcessId(), ProcessCreateTime( GetCurrentProcess() ) };
        const auto First = QueryProcessPerformance( Key );
        QVERIFY( First.read && First.write );
        QVERIFY( Collector.Sample( Before ) );
        QVERIFY( Find( Before, Key.pid ) && Find( Before, Key.pid )->ioPerSec < 0 );
        const QByteArray Payload( 128 * 1024, 'x' );
        QCOMPARE( Temp.write( Payload ), Payload.size() );
        QVERIFY( Temp.flush() && Temp.seek( 0 ) );
        QCOMPARE( Temp.readAll(), Payload );
        QVERIFY( Collector.Sample( After ) );
        const auto* Entry = Find( After, Key.pid );
        QVERIFY( Entry && Entry->ioPerSec > 0 );
        QVERIFY( Entry->sample.ioBytes >= Find( Before, Key.pid )->sample.ioBytes + 2 * Payload.size() );
        const auto Last = QueryProcessPerformance( Key );
        QVERIFY( Last.write && Last.read );
        QVERIFY( Last.write->bytes >= First.write->bytes + Payload.size() );
        QVERIFY( Last.read->bytes >= First.read->bytes + Payload.size() );
        QVERIFY( Last.privateBytes && Last.workingSet && Last.sharedWorkingSet );
        QVERIFY( Last.peakHandles && Last.handles && *Last.peakHandles >= *Last.handles );
    }

    void inspectSelectedProcess()
    {
        Child Sleeper( "--sleep" );
        QVERIFY( Sleeper.info.hProcess );
        QVERIFY( WaitForSingleObject( Sleeper.info.hProcess, 150 ) == WAIT_TIMEOUT );
        const auto Target = Sleeper.Target();
        const ProcessKey Key{ Target.pid, Target.createTime };
        const auto Modules = QueryProcessModules( Key );
        QCOMPARE( Modules.error, 0u );
        QVERIFY( std::any_of( Modules.rows.begin(), Modules.rows.end(), []( const auto& Row ) {
            return _wcsicmp( Row.typeOrModule.c_str(), L"ntdll.dll" ) == 0 && !Row.nameOrPath.empty() && Row.value && Row.sizeOrAccess;
        } ) );
        const auto Handles = QueryProcessHandles( Key );
        QCOMPARE( Handles.error, 0u );
        QVERIFY( std::any_of( Handles.rows.begin(), Handles.rows.end(), []( const auto& Row ) {
            return Row.value && !Row.typeOrModule.empty();
        } ) );
        const auto Security = QueryProcessSecurity( Key );
        QVERIFY( Security.dep.value_or( false ) && Security.aslrFlags && Security.cfg.has_value() );
        const ProcessKey Reused{ Key.pid, Key.createTime + 1 };
        QVERIFY( QueryProcessModules( Reused ).error && QueryProcessHandles( Reused ).error && QueryProcessPerformance( Reused ).error );
        QVERIFY( !QueryProcessSecurity( Reused ).aslrFlags );
    }

    void detailsOfCurrentProcess()
    {
        ProcessDetails Details;
        QVERIFY( QueryProcessDetails( GetCurrentProcessId(), ProcessCreateTime( GetCurrentProcess() ), Details ) );
        QCOMPARE( QDir::cleanPath( QString::fromStdWString( Details.imagePath ) ).toLower(), QDir::cleanPath( QCoreApplication::applicationFilePath() ).toLower() );
        QCOMPARE( Details.userSid, CurrentUserSid() );
        QVERIFY( Details.integrity >= Integrity::Medium );
        QVERIFY( !Details.commandLine.empty() );
        QVERIFY( !QueryProcessDetails( GetCurrentProcessId(), 1, Details ) );  // 다른 생성 시각
    }

    void actionPolicy()
    {
        const auto Self = CheckAction( GetCurrentProcess(), GetCurrentProcessId(), 0, {}, {} );
        QCOMPARE( Self.verdict, Verdict::Blocked );
        QCOMPARE( QString::fromStdString( Self.reason ), QString( "self" ) );
        QCOMPARE( CheckAction( nullptr, 4, 0, {}, {} ).verdict, Verdict::Blocked );
        QVERIFY( IsSystemCriticalName( L"C:\\Windows\\System32\\csrss.exe" ) );
        QVERIFY( !IsSystemCriticalName( L"notepad.exe" ) );
        Child Sleeper( "--sleep" );
        QVERIFY( Sleeper.info.hProcess );
        const auto Name = QFileInfo( QCoreApplication::applicationFilePath() ).fileName().toStdWString();
        QCOMPARE( CheckAction( Sleeper.info.hProcess, Sleeper.info.dwProcessId, 0, {}, { Name } ).verdict, Verdict::Warn );
        QCOMPARE( CheckAction( Sleeper.info.hProcess, Sleeper.info.dwProcessId, 0, { Name }, {} ).verdict, Verdict::Blocked );
        QCOMPARE( CheckAction( Sleeper.info.hProcess, Sleeper.info.dwProcessId, 0, {}, {} ).verdict, Verdict::Allowed );
    }

    void suspendAndTerminateVerifyIdentity()
    {
        Child Sleeper( "--sleep" );
        QVERIFY( Sleeper.info.hProcess );
        const auto Target = Sleeper.Target();
        ActionLimits Limits;
        auto Wrong = Target;
        Wrong.createTime += 1;
        QCOMPARE( TerminateProcessTarget( Wrong, Limits ).outcome, Outcome::TargetChanged );
        QCOMPARE( SuspendProcessTarget( Target, true, Limits ).outcome, Outcome::Completed );
        ProcessCollector Collector;
        Snapshot Value;
        QVERIFY( Collector.Sample( Value ) );
        const auto* Entry = Find( Value, Target.pid );
        QVERIFY( Entry && Entry->sample.suspended );
        QCOMPARE( SuspendProcessTarget( Target, false, Limits ).outcome, Outcome::Completed );
        QCOMPARE( SetPriorityTarget( Target, BELOW_NORMAL_PRIORITY_CLASS, Limits ).outcome, Outcome::Completed );
        QCOMPARE( GetPriorityClass( Sleeper.info.hProcess ), DWORD( BELOW_NORMAL_PRIORITY_CLASS ) );
        QCOMPARE( TerminateProcessTarget( Target, Limits ).outcome, Outcome::Completed );
        QCOMPARE( TerminateProcessTarget( Target, Limits ).outcome, Outcome::AlreadyGone );
    }

    void commandSplitting()
    {
        std::wstring File, Arguments;
        SplitCommand( L"  \"C:\\Program Files\\App\\a.exe\" -x \"y z\"", File, Arguments );
        QCOMPARE( File, std::wstring( L"C:\\Program Files\\App\\a.exe" ) );
        QCOMPARE( Arguments, std::wstring( L"-x \"y z\"" ) );
        SplitCommand( L"pwsh.exe -NoLogo", File, Arguments );
        QCOMPARE( File, std::wstring( L"pwsh.exe" ) );
        QCOMPARE( Arguments, std::wstring( L"-NoLogo" ) );
        SplitCommand( L"notepad", File, Arguments );
        QCOMPARE( File, std::wstring( L"notepad" ) );
        QVERIFY( Arguments.empty() );
    }

    void serviceImagePaths()
    {
        wchar_t Windows[MAX_PATH]{};
        const auto Root = QString::fromWCharArray( Windows, GetWindowsDirectoryW( Windows, MAX_PATH ) );
        const auto Svchost = QDir::toNativeSeparators( Root + "/System32/svchost.exe" ).toLower();
        QCOMPARE( QString::fromStdWString( ResolveServiceImage( L"%SystemRoot%\\System32\\svchost.exe -k netsvcs -p" ) ).toLower(), Svchost );
        QCOMPARE( QString::fromStdWString( ResolveServiceImage( L"\"C:\\Program Files\\Vendor\\svc.exe\" /run" ) ), QString( "C:\\Program Files\\Vendor\\svc.exe" ) );
        QCOMPARE( QString::fromStdWString( ResolveServiceImage( L"\\SystemRoot\\System32\\drivers\\null.sys" ) ).toLower(),
                  QDir::toNativeSeparators( Root + "/System32/drivers/null.sys" ).toLower() );
        QCOMPARE( QString::fromStdWString( ResolveServiceImage( L"\\??\\C:\\x\\y.sys" ) ), QString( "C:\\x\\y.sys" ) );
        QCOMPARE( QString::fromStdWString( ResolveServiceImage( L"System32\\svchost.exe -k x" ) ).toLower(), Svchost );
    }

    void servicesEnumerateAndQuery()
    {
        std::vector<ServiceStatusInfo> List;
        QVERIFY( EnumerateServices( false, List ) );
        QVERIFY( List.size() > 20 );
        const auto Found = std::find_if( List.begin(), List.end(), [] ( const auto& Item ) { return _wcsicmp( Item.name.c_str(), L"EventLog" ) == 0; } );
        QVERIFY( Found != List.end() );
        QCOMPARE( Found->state, ServiceState::Running );
        QVERIFY( Found->pid > 0 );
        ServiceConfig Config;
        QVERIFY( QueryServiceConfiguration( L"EventLog", Config ) );
        QCOMPARE( Config.start, StartType::Auto );
        QVERIFY( !Config.resolvedImage.empty() );
        std::vector<ServiceStatusInfo> Drivers;
        QVERIFY( EnumerateServices( true, Drivers ) );
        QVERIFY( Drivers.size() > List.size() );
        // 표준 권한으로 서비스 제어는 거부되거나 없는 서비스 오류가 된다.
        QCOMPARE( ControlServiceByName( L"HcNoSuchService-0F3B", ServiceControl::Start ), uint32_t( ERROR_SERVICE_DOES_NOT_EXIST ) );
    }

    void serviceMonitorDelivers()
    {
        ServiceMonitor Monitor;
        std::atomic_int Calls{ 0 };
        std::atomic_size_t Count{ 0 };
        Monitor.Start( false, [&] ( std::vector<ServiceStatusInfo> List ) { Count = List.size(); ++Calls; } );
        QTRY_VERIFY_WITH_TIMEOUT( Calls.load() > 0, 10000 );
        QVERIFY( Count.load() > 20 );
        QElapsedTimer Timer;
        Timer.start();
        Monitor.Stop();
        qInfo() << "ServiceMonitor stop ms" << Timer.elapsed();
    }

    void serviceGroupRestart()
    {
        const std::vector<ServiceStatusInfo> Group{
            { L"child", {}, 0, ServiceState::Paused }, { L"parent", {}, 0, ServiceState::Running } };
        QStringList Calls;
        bool Fail = false;
        const auto Execute = [&]( const std::wstring& Name, ServiceControl Control ) -> uint32_t {
            const auto Op = Control == ServiceControl::Start ? "start " : Control == ServiceControl::Stop ? "stop " : "pause ";
            Calls << ( Op + QString::fromStdWString( Name ) );
            return Fail && Name == L"parent" ? ERROR_ACCESS_DENIED : ERROR_SUCCESS;
        };
        QVERIFY( StopServiceGroup( Group, true, Execute ).empty() );
        QCOMPARE( Calls, QStringList( { "stop child", "stop parent", "start parent", "start child", "pause child" } ) );
        Calls.clear();
        QVERIFY( StopServiceGroup( Group, false, Execute ).empty() );
        QCOMPARE( Calls, QStringList( { "stop child", "stop parent" } ) );
        Calls.clear();
        Fail = true;
        const auto Errors = StopServiceGroup( Group, true, Execute );
        QCOMPARE( Errors.size(), size_t( 1 ) );
        QCOMPARE( Calls, QStringList( { "stop child", "stop parent", "start child", "pause child" } ) );
    }

    void sessionStatusDuringApproval()
    {
        QSemaphore Entered, Release;
        std::atomic_int Launches{ 0 };
        hc::admin::SystemSessionClient Client( QCoreApplication::applicationFilePath(),
            [&]( const QString&, const QString&, bool ) -> void* {
                if( ++Launches == 1 ) { Entered.release(); Release.tryAcquire( 1, 1500 ); }
                SetLastError( ERROR_CANCELLED );
                return nullptr;
            }, false );
        hc::admin::SystemCommandSession Batch( Client );
        std::jthread Pending( [&] { Batch.Request( "ping", {} ); } );
        QVERIFY( Entered.tryAcquire( 1, 5000 ) );
        QVERIFY( Client.Starting() );
        QElapsedTimer Timer;
        Timer.start();
        for( int I = 0; I < 1000; ++I ) QVERIFY( !Client.Connected() );
        qInfo() << "1000 status calls during approval (us)" << Timer.nsecsElapsed() / 1000;
        QVERIFY( Timer.elapsed() < 500 );
        Release.release();
        Pending.join();
        QVERIFY( Batch.Stopped() );
        for( int I = 0; I < 10; ++I ) Batch.Request( "ping", {} );
        QCOMPARE( Launches.load(), 1 );
        hc::admin::SystemCommandSession Next( Client );
        Next.Request( "ping", {} );
        QCOMPARE( Launches.load(), 2 );
    }

    void imageInformation()
    {
        wchar_t System[MAX_PATH]{};
        GetSystemDirectoryW( System, MAX_PATH );
        const auto Kernel = std::wstring( System ) + L"\\kernel32.dll";
        VersionInfo Version;
        QVERIFY( ReadVersionInfo( Kernel, Version ) );
        QVERIFY( QString::fromStdWString( Version.company ).contains( "Microsoft" ) );
        const auto Notepad = std::wstring( System ) + L"\\notepad.exe";
        if( QFileInfo::exists( QString::fromStdWString( Notepad ) ) )
            QCOMPARE( VerifySignature( Kernel ).state, SignatureState::Signed );
    }

    void systemSessionProtocol()
    {
        HANDLE Observed = nullptr;
        const auto Cleanup = qScopeGuard( [&] { if( Observed ) CloseHandle( Observed ); } );
        auto Launcher = [&] ( const QString& Program, const QString& Arguments, bool ) -> void* {
            auto Command = ( '"' + QDir::toNativeSeparators( Program ) + "\" " + Arguments ).toStdWString();
            STARTUPINFOW Startup{};
            Startup.cb = sizeof( Startup );
            PROCESS_INFORMATION Process{};
            if( !CreateProcessW( reinterpret_cast<LPCWSTR>( Program.utf16() ), Command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &Startup, &Process ) )
                return nullptr;
            CloseHandle( Process.hThread );
            DuplicateHandle( GetCurrentProcess(), Process.hProcess, GetCurrentProcess(), &Observed, 0, FALSE, DUPLICATE_SAME_ACCESS );
            return Process.hProcess;
        };
        hc::admin::SystemSessionClient Client( QCoreApplication::applicationFilePath(), Launcher, false );
        QCOMPARE( Client.Request( "ping", {} )["outcome"].toString(), QString( "Completed" ) );
        QVERIFY( Client.Connected() );
        const ProcessKey Self{ GetCurrentProcessId(), ProcessCreateTime( GetCurrentProcess() ) };
        ProcessPerformance Counters;
        QVERIFY( Client.ReadPerformanceIfConnected( Self, Counters ) );
        QVERIFY( Counters.kernelTime && Counters.userTime && Counters.cycles && Counters.read && Counters.write );
        QVERIFY( Counters.workingSet && *Counters.workingSet > 0 );
        QVERIFY( !Client.ReadPerformanceIfConnected( { Self.pid, Self.createTime + 1 }, Counters ) );
        QVERIFY( !Client.ReadPerformanceIfConnected( { Self.pid, 0 }, Counters ) );
        const auto Details = Client.RequestIfConnected( "service.details", { { "name", "EventLog" } } );
        QCOMPARE( Details["outcome"].toString(), QString( "Completed" ) );
        QCOMPARE( Details["configError"].toInt( -1 ), 0 );
        QVERIFY( !Details["displayName"].toString().isEmpty() );
        QVERIFY( Details["dependents"].isArray() );
        Child Sleeper( "--sleep" );
        const auto Target = Sleeper.Target();
        const QJsonObject TargetJson{ { "pid", qint64( Target.pid ) }, { "created", QString::number( Target.createTime ) }, { "image", QString::fromStdWString( Target.image ) } };
        auto Wrong = TargetJson;
        Wrong["created"] = QString::number( Target.createTime + 1 );
        auto Reply = Client.Request( "process.terminate", { { "targets", QJsonArray{ Wrong } } } );
        QCOMPARE( Reply["results"].toArray().first().toObject()["outcome"].toString(), QString( "TargetChanged" ) );
        Reply = Client.Request( "process.suspend", { { "target", TargetJson } } );
        QCOMPARE( Reply["outcome"].toString(), QString( "Completed" ) );
        Reply = Client.Request( "process.terminate", { { "targets", QJsonArray{ TargetJson } } } );
        QCOMPARE( Reply["results"].toArray().first().toObject()["outcome"].toString(), QString( "Completed" ) );
        Reply = Client.Request( "service.control", { { "name", "HcNoSuchService-0F3B" }, { "control", "start" } } );
        QCOMPARE( Reply["nativeCode"].toString(), QString::number( ERROR_SERVICE_DOES_NOT_EXIST ) );
        Reply = Client.Request( "unknown.kind", {} );
        QCOMPARE( Reply["outcome"].toString(), QString( "Rejected" ) );
        Reply = Client.RequestIfConnected( "service.preflight",
            { { "name", "HcNoSuchService-0F3B" }, { "expected", int( ServiceState::Running ) }, { "restart", true } } );
        QCOMPARE( Reply["nativeCode"].toString(), QString::number( ERROR_SERVICE_DOES_NOT_EXIST ) );
        hc::admin::SystemCommandSession Batch( Client );
        QCOMPARE( Batch.Request( "ping", {} )["outcome"].toString(), QString( "Completed" ) );
        const auto FirstGeneration = Client.Generation();
        // 도우미가 끝나면 진행 중인 명령은 멈추고 새 명령만 세션을 연다.
        QVERIFY( Observed );
        TerminateProcess( Observed, 0 );
        WaitForSingleObject( Observed, 5000 );
        CloseHandle( Observed );
        Observed = nullptr;
        QVERIFY( !Client.Connected() );
        QCOMPARE( Batch.Request( "ping", {} )["outcome"].toString(), QString( "Unavailable" ) );
        QVERIFY( Batch.Stopped() );
        QVERIFY( !Observed );
        QCOMPARE( Client.Generation(), FirstGeneration );
        QCOMPARE( Client.Request( "ping", {} )["outcome"].toString(), QString( "Completed" ) );
        QCOMPARE( Client.Generation(), FirstGeneration + 1 );
        Client.Disconnect();
        QVERIFY( !Client.Connected() );
        QCOMPARE( Client.RequestIfConnected( "ping", {} )["outcome"].toString(), QString( "Unavailable" ) );
        Client.Close();
        QVERIFY( !Client.Disconnecting() );
    }

    void systemSessionRejectsUntrustedCaller()
    {
        QJsonObject Bootstrap{ { "version", 1 }, { "nonce", QUuid::createUuid().toString( QUuid::WithoutBraces ) }, { "pid", int( GetCurrentProcessId() ) },
                               { "created", QString::number( ProcessCreateTime( GetCurrentProcess() ) ) }, { "callerSid", QString::fromStdWString( CurrentUserSid() ) },
                               { "utc", QDateTime::currentDateTimeUtc().toString( Qt::ISODateWithMs ) }, { "elevated", false } };
        QCOMPARE( hc::admin::ExecuteSystemSession( Bootstrap, QDir::temp().filePath( "untrusted.exe" ), false ), 0UL + ERROR_ACCESS_DENIED );
        QCOMPARE( hc::admin::ExecuteSystemSession( Bootstrap ), 0UL + ERROR_INVALID_PARAMETER );  // 제품 경로는 관리자 권한 세션만
        Bootstrap["utc"] = QDateTime::currentDateTimeUtc().addSecs( -600 ).toString( Qt::ISODateWithMs );
        QCOMPARE( hc::admin::ExecuteSystemSession( Bootstrap, QCoreApplication::applicationFilePath(), false ), 0UL + ERROR_INVALID_PARAMETER );
    }
};

int main( int Argc, char** Argv )
{
    QCoreApplication App( Argc, Argv );
    const auto Args = App.arguments();
    if( Args.size() == 2 && Args[1] == "--sleep" )
    {
        Sleep( 60000 );
        return 0;
    }
    if( Args.size() == 3 && Args[1] == "--system-session" )
    {
        const auto Request = QJsonDocument::fromJson( QByteArray::fromBase64( Args[2].toLatin1(), QByteArray::Base64UrlEncoding ) ).object();
        return int( hc::admin::ExecuteSystemSession( Request, QCoreApplication::applicationFilePath(), false ) );
    }
    SystemCoreTests Tests;
    return QTest::qExec( &Tests, Argc, Argv );
}
#include "tstSystemCore.moc"
