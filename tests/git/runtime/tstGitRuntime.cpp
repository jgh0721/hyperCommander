#include "stdafx.h"
#include "gitFixture.hpp"

/// 모듈
#include "UniqueLibs/git/runtime/gitArchive.hpp"
#include "UniqueLibs/git/runtime/gitDistribution.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <zlib.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTcpServer>
#include <QTcpSocket>
#include <QtEndian>
#include <QtTest>

using namespace hc::git;

namespace
{
    struct Fixture
    {
        runtime::Distribution info_;
        QByteArray zip_, url_, digest_;
    };

    Fixture Git, Lfs;
    bool Live = false;

    QByteArray zip( const QByteArray& Name, const QByteArray& Bytes, quint32 Mode = 0 )
    {
        QByteArray Result;
        auto U16 = [&]( quint16 Value ) { Result.append( reinterpret_cast<const char*>( &Value ), 2 ); };
        auto U32 = [&]( quint32 Value ) { Result.append( reinterpret_cast<const char*>( &Value ), 4 ); };
        const auto Crc = crc32( 0, reinterpret_cast<const Bytef*>( Bytes.constData() ), uInt( Bytes.size() ) );
        auto Header = [&] {
            U16( 20 ); U16( 0 ); U16( 0 ); U32( 0 ); U32( Crc );
            U32( quint32( Bytes.size() ) ); U32( quint32( Bytes.size() ) ); U16( quint16( Name.size() ) ); U16( 0 );
        };
        U32( 0x04034b50 ); Header(); Result += Name; Result += Bytes;
        const auto Central = quint32( Result.size() );
        U32( 0x02014b50 ); U16( 0x0314 ); Header(); U16( 0 ); U16( 0 ); U16( 0 ); U32( Mode ); U32( 0 ); Result += Name;
        const auto Length = quint32( Result.size() ) - Central;
        U32( 0x06054b50 ); U32( 0 ); U16( 1 ); U16( 1 ); U32( Length ); U32( Central ); U16( 0 );
        return Result;
    }

    void configure( int Port )
    {
        QFile Helper( QCoreApplication::applicationDirPath() + "/hc_git_runtime_fixture.exe" );
        if( !Helper.open( QIODevice::ReadOnly ) ) qFatal( "missing runtime fixture" );
        const auto Image = Helper.readAll();
        for( auto* F : { &Git, &Lfs } )
        {
            F->info_ = F == &Git ? runtime::MinGit : runtime::Lfs;
            F->info_.files_ = 1;
            F->zip_ = zip( F->info_.executable_, Image );
            F->url_ = "http://127.0.0.1:" + QByteArray::number( Port ) + ( F == &Git ? "/git" : "/lfs" );
            F->digest_ = QCryptographicHash::hash( F->zip_, QCryptographicHash::Sha256 ).toHex();
            F->info_.part_.bytes_ = F->zip_.size();
            F->info_.part_.sha256_ = F->digest_.constData();
            F->info_.part_.url_ = F->url_.constData();
        }
    }

    bool done()
    {
        const auto State = RuntimeInstaller::Shared().State();
        return State == RuntimeState::Failed || State == RuntimeState::Ready || State == RuntimeState::Idle;
    }
}

namespace hc::git::runtime
{
    const Distribution& Package( Part Which )
    {
        if( Live ) return Which == Part::Git ? MinGit : runtime::Lfs;
        return Which == Part::Git ? ::Git.info_ : ::Lfs.info_;
    }
}

class GitRuntime final : public QObject
{
    Q_OBJECT
    QTemporaryDir root_;
    QTcpServer server_;
    RuntimeInstaller& installer_ = RuntimeInstaller::Shared();
    QByteArray response_;
    QList<QByteArray> requests_;
    void serve( QTcpSocket* Socket )
    {
        QByteArray Request = Socket->readAll();
        const auto Path = Request.split( ' ' ).value( 1 );
        requests_ << Path;
        auto Data = Path == "/git" ? Git.zip_ : Lfs.zip_;
        if( response_ == "404" ) Socket->write( "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n" );
        else if( response_ == "redirect" ) Socket->write( "HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:1/file\r\nContent-Length: 0\r\n\r\n" );
        else
        {
            if( response_ == "hash" || ( Path == "/lfs" && response_ == "bad-lfs" ) ) Data[0] = 'X';
            if( response_ == "large" ) Data += "x";
            if( response_ == "small" ) Data.chop( 1 );
            Socket->write( "HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number( Data.size() ) + "\r\nConnection: close\r\n\r\n" );
            if( response_ == "stall" || response_ == "cut" ) Socket->write( Data.left( 30 ) );
            else Socket->write( Data );
        }
        if( response_ != "stall" ) Socket->disconnectFromHost();
    }
private slots:
    void initTestCase()
    {
        QVERIFY( root_.isValid() );
        QVERIFY( server_.listen( QHostAddress::LocalHost ) );
        configure( server_.serverPort() );
        connect( &server_, &QTcpServer::newConnection, this, [this] {
            auto* Socket = server_.nextPendingConnection();
            connect( Socket, &QTcpSocket::readyRead, this, [this, Socket] { serve( Socket ); }, Qt::SingleShotConnection );
            connect( Socket, &QTcpSocket::disconnected, Socket, &QObject::deleteLater );
        } );
    }
    void init()
    {
        Live = false;
        configure( server_.serverPort() );
        requests_.clear();
        response_.clear();
        qputenv( "HC_GIT_RUNTIME_DIR", root_.filePath( QUuid::createUuid().toString( QUuid::Id128 ) ).toUtf8() );
    }
    void cleanup()
    {
        if( !done() ) installer_.Cancel();
        QTRY_VERIFY( done() );
    }
    void both()
    {
        QSignalSpy Ready( &installer_, &RuntimeInstaller::sigReady );
        installer_.Install( { Part::Git, Part::Lfs } );
        QTRY_VERIFY( done() );
        QCOMPARE( installer_.Error(), RuntimeError::None );
        QCOMPARE( Ready.size(), 1 );
        QCOMPARE( requests_, QList<QByteArray>( { "/git", "/lfs" } ) );
        QCOMPARE( installer_.Received(), installer_.Total() );
        QVERIFY( QFileInfo::exists( InstalledRuntime().git_ ) );
        QVERIFY( QFileInfo::exists( InstalledRuntime().lfs_ ) );
        installer_.Install( { Part::Git, Part::Lfs } );
        QTRY_VERIFY( done() );
        QCOMPARE( requests_.size(), 2 );
        QCOMPARE( installer_.Remove(), QString{} );
        QVERIFY( InstalledRuntime().git_.isEmpty() && InstalledRuntime().lfs_.isEmpty() );
    }
    void errors_data()
    {
        QTest::addColumn<QByteArray>( "response" );
        QTest::addColumn<int>( "reason" );
        for( auto Name : { "404", "cut", "redirect", "hash", "small", "large" } )
            QTest::newRow( Name ) << QByteArray( Name ) << int( QByteArrayList{ "404", "cut", "redirect" }.contains( Name )
                ? RuntimeError::Network : RuntimeError::Mismatch );
    }
    void errors()
    {
        QFETCH( QByteArray, response );
        QFETCH( int, reason );
        response_ = response;
        installer_.Install( { Part::Git } );
        QTRY_VERIFY( done() );
        QCOMPARE( int( installer_.Error() ), reason );
        QVERIFY( !installer_.ErrorText().isEmpty() );
        QVERIFY( InstalledRuntime().git_.isEmpty() );
    }
    void cancel()
    {
        response_ = "stall";
        installer_.Install( { Part::Git } );
        QTRY_COMPARE( requests_.size(), 1 );
        installer_.Cancel();
        QTRY_COMPARE_WITH_TIMEOUT( installer_.Error(), RuntimeError::Cancelled, 2000 );
        QVERIFY( InstalledRuntime().git_.isEmpty() );
    }
    void stalledTransfer()
    {
        if( !qEnvironmentVariableIsSet( "HC_TEST_GIT_TIMEOUT" ) ) QSKIP( "HC_TEST_GIT_TIMEOUT" );
        response_ = "stall";
        QElapsedTimer Elapsed;
        Elapsed.start();
        installer_.Install( { Part::Git } );
        QTRY_VERIFY_WITH_TIMEOUT( done(), 36000 );
        QCOMPARE( installer_.Error(), RuntimeError::Network );
        QVERIFY( Elapsed.elapsed() >= 29000 && Elapsed.elapsed() < 36000 );
        QVERIFY( InstalledRuntime().git_.isEmpty() );
    }
    void concurrent()
    {
        // 두 프로세스가 같은 잠금을 기다리게 한 뒤 동시에 설치를 시작한다.
        QVERIFY( QDir().mkpath( RuntimeFolder() ) );
        QLockFile Hold( RuntimeFolder() + "/install.lock" );
        QVERIFY( Hold.tryLock() );
        QProcess Peer;
        Peer.start( QCoreApplication::applicationFilePath(), { "--peer", QString::number( server_.serverPort() ) } );
        QVERIFY( Peer.waitForStarted() );
        installer_.Install( { Part::Git } );
        installer_.Install( { Part::Git, Part::Lfs } );
        QTest::qWait( 250 );
        QVERIFY( requests_.isEmpty() );
        Hold.unlock();
        QTRY_VERIFY_WITH_TIMEOUT( done() && Peer.state() == QProcess::NotRunning, 20000 );
        QCOMPARE( Peer.exitCode(), 0 );
        QCOMPARE( installer_.State(), RuntimeState::Ready );
        QCOMPARE( requests_.count( "/git" ), 1 );
        QCOMPARE( requests_.count( "/lfs" ), 1 );
    }
    void retryOnlyMissing()
    {
        response_ = "bad-lfs";
        installer_.Install( { Part::Git, Part::Lfs } );
        QTRY_VERIFY( done() );
        QCOMPARE( installer_.Error(), RuntimeError::Mismatch );
        QVERIFY( !InstalledRuntime().git_.isEmpty() && InstalledRuntime().lfs_.isEmpty() );
        response_.clear();
        installer_.Install( { Part::Git, Part::Lfs } );
        QTRY_VERIFY( done() );
        QCOMPARE( requests_, QList<QByteArray>( { "/git", "/lfs", "/lfs" } ) );
        QCOMPARE( installer_.Finished(), QList<Part>{ Part::Lfs } );
    }
    void disk()
    {
        Git.info_.installedBytes_ = 1LL << 60;
        installer_.Install( { Part::Git } );
        QTRY_VERIFY( done() );
        QCOMPARE( installer_.Error(), RuntimeError::Disk );
        QVERIFY( requests_.isEmpty() );
    }
    void offline()
    {
        const auto Good = root_.filePath( "other.zip" ), Other = root_.filePath( "git.zip" ), Bad = root_.filePath( "unknown.zip" );
        hc::test::WriteFile( Good, Git.zip_ );
        hc::test::WriteFile( Other, Lfs.zip_ );
        hc::test::WriteFile( Bad, "wrong" );
        installer_.InstallFiles( { Good, Bad } );
        QTRY_VERIFY( done() );
        QCOMPARE( installer_.Error(), RuntimeError::WrongFile );
        QVERIFY( installer_.ErrorText().contains( "unknown.zip" ) );
        QVERIFY( InstalledRuntime().git_.isEmpty() );
        installer_.InstallFiles( { Other } );
        QTRY_VERIFY( done() );
        QVERIFY( InstalledRuntime().git_.isEmpty() && !InstalledRuntime().lfs_.isEmpty() );
        installer_.InstallFiles( { Other, Good } );
        QTRY_VERIFY( done() );
        QCOMPARE( installer_.State(), RuntimeState::Ready );
        QVERIFY( !InstalledRuntime().git_.isEmpty() );
        QVERIFY( requests_.isEmpty() );
    }
    void zipValidation()
    {
        auto Reject = [&]( QByteArray Data ) {
            QTemporaryDir Temp;
            QVERIFY( Temp.isValid() );
            QCOMPARE( runtime::Extract( Data, Temp.path(), 1, false ), RuntimeError::Mismatch );
        };
        for( const auto* Name : { "../escape", "a/../../x", "/absolute", "C:/a", "a\\b", "aux.txt", "foo/COM1", "a.", "a ", "a//b", "a:b" } )
            Reject( zip( Name, "data" ) );
        Reject( zip( "link", "target", 0120777u << 16 ) );
        Reject( zip( "link", "target", 0x400 ) );
        auto Data = zip( "ok", "data" );
        Reject( Data.chopped( 1 ) );
        Reject( Data.left( 8 ) );
        auto Large = Data;
        qToLittleEndian<quint32>( 0xffffffff, Large.data() + 36 + 24 );
        Reject( Large );
        auto Count = Data;
        qToLittleEndian<quint32>( 0x04010401, Count.data() + Count.size() - 14 );
        Reject( Count );
        Data[32] = '!';
        Reject( Data );
    }
    void interruptedInstall_data()
    {
        QTest::addColumn<QByteArray>( "owner" );
        QTest::newRow( "missing-owner" ) << QByteArray{};
        QTest::newRow( "empty-owner" ) << QByteArray( "" );
        QTest::newRow( "valid-owner" ) << Git.digest_;
    }

    void interruptedInstall()
    {
        QFETCH( QByteArray, owner );
        const auto Staging = RuntimeFolder() + "/MinGit/2.56.1-" + QString::fromLatin1( Git.digest_.left( 12 ) ) + ".tmp";
        hc::test::WriteFile( Staging + "/half-ready", "short" );
        if( !owner.isNull() ) hc::test::WriteFile( Staging + ".owner", owner );
        QVERIFY( InstalledRuntime().git_.isEmpty() );
        installer_.Install( { Part::Git } );
        QTRY_VERIFY( done() );
        QCOMPARE( installer_.State(), RuntimeState::Ready );
        QVERIFY( !QFileInfo::exists( Staging ) && !QFileInfo::exists( Staging + ".owner" ) );
        const auto Path = InstalledRuntime().git_;
        QVERIFY( !Path.isEmpty() );
        QVERIFY( QFile::remove( Path ) );
        QVERIFY( InstalledRuntime().git_.isEmpty() );
        installer_.Install( { Part::Git } );
        QTRY_VERIFY( done() );
        QCOMPARE( InstalledRuntime().git_, Path );
        hc::test::WriteFile( Staging + "/half-ready", "short" );
        if( !owner.isNull() ) hc::test::WriteFile( Staging + ".owner", owner );
        QCOMPARE( installer_.Remove(), QString{} );
        QVERIFY( !QFileInfo::exists( Staging ) && !QFileInfo::exists( Staging + ".owner" ) );
    }

    void repairStamp_data()
    {
        QTest::addColumn<bool>( "empty" );
        QTest::addColumn<bool>( "old" );
        QTest::newRow( "missing" ) << false << false;
        QTest::newRow( "empty" ) << true << false;
        QTest::newRow( "old-left-behind" ) << false << true;
    }

    void repairStamp()
    {
        QFETCH( bool, empty );
        QFETCH( bool, old );
        const auto Version = RuntimeFolder() + "/MinGit/2.56.1-" + QString::fromLatin1( Git.digest_.left( 12 ) );
        const auto Marker = Version + "/.hc-git-runtime";
        installer_.Install( { Part::Git } );
        QTRY_VERIFY( done() );
        const auto Program = InstalledRuntime().git_;
        QVERIFY( !Program.isEmpty() );
        const auto Interrupt = [&] {
            QVERIFY( QFile::remove( Marker ) );
            if( empty ) hc::test::WriteFile( Marker, "" );
            if( old ) hc::test::WriteFile( Version + ".old/remainder", "partial" );
            QVERIFY( InstalledRuntime().git_.isEmpty() );
        };
        Interrupt();
        installer_.Install( { Part::Git } );
        QTRY_VERIFY( done() );
        QCOMPARE( installer_.State(), RuntimeState::Ready );
        QCOMPARE( InstalledRuntime().git_, Program );
        QCOMPARE( requests_.size(), 2 );
        QVERIFY( !QFileInfo::exists( Version + ".old" ) );
        Interrupt();
        QCOMPARE( installer_.Remove(), QString{} );
        QVERIFY( !QFileInfo::exists( Version ) && !QFileInfo::exists( Version + ".old" ) );
    }

    void preserveUnmanaged()
    {
        const auto Name = "2.56.1-" + QString::fromLatin1( Git.digest_.left( 12 ) );
        const auto Parent = RuntimeFolder() + "/MinGit/";
        const QStringList Keep{ root_.filePath( Name ), RuntimeFolder() + "/" + Name, Parent + "personal/" + Name,
            Parent + "prefix-" + Name, Parent + Name + ".old.copy", Parent + Name + ".tmp.owner",
            Parent + Name + ".tmp-extra", Parent + Name.toUpper() + ".backup", Parent + "1.0-00000000000" };
        for( const auto& Dir : Keep )
        {
            hc::test::WriteFile( Dir + "/keep", "unrelated" );
            hc::test::WriteFile( Dir + "/.hc-git-runtime", Git.digest_ );
        }
        hc::test::WriteFile( Parent + Name + ".old/half-gone", "old" );
        installer_.Install( { Part::Git, Part::Lfs } );
        QTRY_VERIFY( done() );
        QCOMPARE( installer_.State(), RuntimeState::Ready );
        hc::test::WriteFile( Parent + Name + ".old/half-gone", "old" );
        QCOMPARE( installer_.Remove(), QString{} );
        QVERIFY( !QFileInfo::exists( Parent + Name ) && !QFileInfo::exists( Parent + Name + ".old" ) );
        for( const auto& Dir : Keep )
        {
            QVERIFY( QFileInfo::exists( Dir + "/keep" ) );
            QVERIFY( QFileInfo::exists( Dir + "/.hc-git-runtime" ) );
        }
    }

    void preserveJunction()
    {
        const auto Target = root_.filePath( "outside" );
        const auto Version = RuntimeFolder() + "/MinGit/2.56.1-" + QString::fromLatin1( Git.digest_.left( 12 ) );
        const auto Link = QDir::toNativeSeparators( Version + "/outside" );
        hc::test::WriteFile( Target + "/keep", "outside" );
        QVERIFY( QDir().mkpath( Version ) );
        // 심볼릭 링크 권한이 없는 PC에서도 외부를 가리키는 디렉터리 연결을 시험한다.
        QProcess Shell;
        auto Env = QProcessEnvironment::systemEnvironment();
        Env.insert( "HC_TEST_LINK", Link );
        Env.insert( "HC_TEST_TARGET", QDir::toNativeSeparators( Target ) );
        Shell.setProcessEnvironment( Env );
        Shell.setCreateProcessArgumentsModifier( []( QProcess::CreateProcessArguments* Args ) { Args->flags |= CREATE_NO_WINDOW; } );
        Shell.start( Env.value( "SystemRoot" ) + "/System32/WindowsPowerShell/v1.0/powershell.exe",
                     { "-NoProfile", "-NonInteractive", "-Command",
                       "New-Item -ItemType Junction -Path $env:HC_TEST_LINK -Target $env:HC_TEST_TARGET -ErrorAction Stop | Out-Null" } );
        QVERIFY( Shell.waitForFinished() );
        const auto Unlink = qScopeGuard( [&] { if( QFileInfo( Link ).isJunction() ) RemoveDirectoryW( qUtf16Printable( Link ) ); } );
        QCOMPARE( Shell.exitCode(), 0 );
        QVERIFY( QFileInfo( Link ).isJunction() );
        QVERIFY( !installer_.Remove().isEmpty() );
        installer_.Install( { Part::Git } );
        QTRY_VERIFY( done() );
        QCOMPARE( installer_.Error(), RuntimeError::Disk );
        QVERIFY( QFileInfo( Link ).isJunction() && QFileInfo::exists( Target + "/keep" ) );
    }

    void oldVersionInUse()
    {
        installer_.Install( { Part::Git } );
        QTRY_VERIFY( done() );
        const auto Previous = InstalledRuntime().git_;
        QVERIFY( !Previous.isEmpty() );
        QProcess Active;
        Active.start( Previous, { "--hold" } );
        QVERIFY( Active.waitForReadyRead() );
        QVERIFY( !installer_.Remove().isEmpty() );
        QCOMPARE( InstalledRuntime().git_, Previous );
        Git.info_.part_.version_ = "2.56.2";
        installer_.Install( { Part::Git } );
        QTRY_VERIFY( done() );
        QCOMPARE( installer_.State(), RuntimeState::Ready );
        QVERIFY( QFileInfo::exists( Previous ) );
        QVERIFY( !InstalledRuntime().git_.isEmpty() && InstalledRuntime().git_ != Previous );
        Active.closeWriteChannel();
        QVERIFY( Active.waitForFinished() );
        installer_.Install( { Part::Git } );
        QTRY_VERIFY( done() );
        QVERIFY( !QFileInfo::exists( Previous ) );
        QCOMPARE( requests_.size(), 2 );
    }
    void badVersion()
    {
        Git.info_.versionOutput_ = "git version 0.0";
        installer_.Install( { Part::Git } );
        QTRY_VERIFY( done() );
        QCOMPARE( installer_.Error(), RuntimeError::Mismatch );
        QVERIFY( InstalledRuntime().git_.isEmpty() );
    }
    void officialFiles()
    {
        const auto Source = qEnvironmentVariable( "HC_TEST_GIT_PACKAGES" );
        if( Source.isEmpty() ) QSKIP( "HC_TEST_GIT_PACKAGES" );
        Live = true;
        installer_.InstallFiles( { QDir( Source ).filePath( PartInfo( Part::Lfs ).fileName_ ),
                                   QDir( Source ).filePath( PartInfo( Part::Git ).fileName_ ) } );
        QTRY_VERIFY_WITH_TIMEOUT( done(), 90000 );
        QVERIFY2( installer_.State() == RuntimeState::Ready, qPrintable( installer_.ErrorText() ) );
        const auto Files = InstalledRuntime();
        QVERIFY( !Files.git_.isEmpty() && !Files.lfs_.isEmpty() );
        QVERIFY( requests_.isEmpty() );
        QVERIFY( installer_.Remove().isEmpty() );
        QVERIFY( !QFileInfo::exists( Files.git_ ) && !QFileInfo::exists( Files.lfs_ ) );
    }
    void official()
    {
        if( !qEnvironmentVariableIsSet( "HC_TEST_GIT_DOWNLOAD" ) ) QSKIP( "HC_TEST_GIT_DOWNLOAD" );
        Live = true;
        installer_.Install( { Part::Git, Part::Lfs } );
        QTRY_VERIFY_WITH_TIMEOUT( done(), 180000 );
        QVERIFY2( installer_.State() == RuntimeState::Ready, qPrintable( installer_.ErrorText() ) );
        const auto Files = InstalledRuntime();
        for( const auto& Path : { Files.git_, Files.lfs_ } )
        {
            QProcess Child;
            Child.setWorkingDirectory( RuntimeFolder() );
            Child.start( Path, { "--version" } );
            QVERIFY( Child.waitForFinished() );
            QCOMPARE( Child.exitCode(), 0 );
            qInfo().noquote() << Child.readAllStandardOutput().trimmed();
        }
        QCOMPARE( installer_.Remove(), QString{} );
        QVERIFY( !QFileInfo::exists( Files.git_ ) && !QFileInfo::exists( Files.lfs_ ) );
    }
};

int main( int Argc, char** Argv )
{
    QCoreApplication App( Argc, Argv );
    hc::test::IsolateGit();
    if( App.arguments().value( 1 ) == "--peer" )
    {
        configure( App.arguments().at( 2 ).toInt() );
        auto& Installer = RuntimeInstaller::Shared();
        QObject::connect( &Installer, &RuntimeInstaller::sigChanged, &App, [&] {
            if( done() ) App.exit( Installer.State() == RuntimeState::Ready ? 0 : 1 );
        } );
        Installer.Install( { Part::Git, Part::Lfs } );
        return App.exec();
    }
    GitRuntime Tests;
    return QTest::qExec( &Tests, Argc, Argv );
}
#include "tstGitRuntime.moc"
