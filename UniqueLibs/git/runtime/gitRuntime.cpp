#include "stdafx.h"
#include "gitRuntime.hpp"

/// 모듈
#include "gitArchive.hpp"
#include "gitDistribution.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/productDefaults.hpp"

/// 공통 라이브러리
#include "commonLibs/Qt/sha256.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QNetworkAccessManager>
#include <QNetworkProxyFactory>
#include <QNetworkProxyQuery>
#include <QNetworkReply>
#include <QtConcurrentRun>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git
{
using runtime::Package;
const RuntimePart& PartInfo( Part Which ) { return Package( Which ).part_; }
qint64 InstalledBytes() { return Package( Part::Git ).installedBytes_ + Package( Part::Lfs ).installedBytes_; }
QString RuntimeFolder() { return hc::defaults::GitRuntimeDirectory(); }

namespace
{
    using Error = RuntimeError;
    using State = RuntimeState;
    constexpr Part All[] = { Part::Git, Part::Lfs };
    QString tr( const char* Text ) { return RuntimeInstaller::tr( Text ); }

    QString parentFolder( Part Which )
    {
        return RuntimeFolder() + ( Which == Part::Git ? "/MinGit" : "/LFS" );
    }

    bool localDirectory( const QString& Path )
    {
        const auto Native = QDir::toNativeSeparators( Path );
        const auto Attributes = GetFileAttributesW( qUtf16Printable( Native ) );
        return Attributes != INVALID_FILE_ATTRIBUTES && ( Attributes & FILE_ATTRIBUTE_DIRECTORY ) && !( Attributes & FILE_ATTRIBUTE_REPARSE_POINT );
    }

    bool managedParent( Part Which )
    {
        return localDirectory( RuntimeFolder() ) && localDirectory( parentFolder( Which ) );
    }

    QString folder( Part Which )
    {
        const auto& Info = PartInfo( Which );
        return parentFolder( Which ) + "/" + Info.version_ + "-" + QString::fromLatin1( Info.sha256_, 12 );
    }

    QString marker( const QString& Directory ) { return Directory + "/.hc-git-runtime"; }
    QString program( Part Which )
    {
        const auto Root = folder( Which );
        const QFileInfo Dir( Root );
        if( !managedParent( Which ) || !Dir.isDir() || Dir.isJunction() || Dir.isSymbolicLink() ) return {};
        QFile Stamp( marker( Root ) );
        if( !Stamp.open( QIODevice::ReadOnly ) || Stamp.read( 65 ) != PartInfo( Which ).sha256_ ) return {};
        const auto Path = Root + "/" + Package( Which ).executable_;
        if( !QFileInfo( Path ).isFile() ) return {};
        int Count = 0;
        for( const auto& File : QDirListing( Root, QDirListing::IteratorFlag::Recursive | QDirListing::IteratorFlag::FilesOnly ) )
            if( File.isFile() && File.fileName() != ".hc-git-runtime" ) ++Count;
        return Count == Package( Which ).files_ ? Path : QString{};
    }

    // 표식은 실행에만 필요하다. 설치가 끊겨 표식이 사라져도 전용 폴더 바로 아래의 정해진 이름만 복구한다.
    const QRegularExpression Managed( R"(\A([0-9]+(?:\.[0-9]+)+-[a-f0-9]{12})(\.old|\.tmp(?:\.owner)?)?\z)" );

    bool discard( Part Which, const QString& Name )
    {
        const auto Match = Managed.match( Name );
        if( !Match.hasMatch() || !managedParent( Which ) ) return false;
        QDir Parent( parentFolder( Which ) );
        const auto Root = Parent.filePath( Name );
        const QFileInfo Dir( Root );
        if( Dir.isJunction() || Dir.isSymbolicLink() ) return false;
        if( !Dir.exists() ) return true;
        // Windows가 대소문자나 짧은 이름으로 찾은 다른 항목을 지우지 않는다.
        if( !Parent.entryList( { Name }, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::CaseSensitive ).contains( Name ) ) return false;
        // 구 버전의 압축 해제 표식이다. 내용이 비어 있어도 같은 이름의 폴더는 건드리지 않는다.
        if( Match.captured( 2 ) == ".tmp.owner" ) return Dir.isFile() && QFile::remove( Root );
        if( !localDirectory( Root ) ) return false;
        // 실행 중인 Windows 이미지에는 쓰기 핸들을 열 수 없다. 하나라도 사용 중이면 전부 남긴다.
        for( const auto& File : QDirListing( Root, QDirListing::IteratorFlag::Recursive | QDirListing::IteratorFlag::IncludeHidden ) )
        {
            if( File.fileInfo().isJunction() || File.isSymLink() || ( File.isDir() && !localDirectory( File.filePath() ) ) ) return false;
            if( !File.isFile() ) continue;
            const auto Native = QDir::toNativeSeparators( File.filePath() );
            const auto Handle = CreateFileW( qUtf16Printable( Native ), GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                             nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
            if( Handle == INVALID_HANDLE_VALUE ) return false;
            CloseHandle( Handle );
        }
        // 중간에 삭제가 멈춘 .old를 먼저 비워야 같은 버전을 한 번에 바꿀 수 있다.
        const auto Old = Match.captured( 1 ) + ".old";
        if( Name != Old && ( !discard( Which, Old ) || !Parent.rename( Name, Old ) ) ) return false;
        return QDir( Parent.filePath( Old ) ).removeRecursively();
    }

    bool cleanVersions( Part Which, bool RemoveCurrent )
    {
        const QDir Parent( parentFolder( Which ) );
        if( !managedParent( Which ) ) return !Parent.exists();
        const auto Current = QFileInfo( folder( Which ) ).fileName();
        bool Ok = true;
        for( const auto& Item : Parent.entryInfoList( QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot | QDir::NoSymLinks ) )
        {
            const auto Name = Item.fileName();
            if( !Managed.match( Name ).hasMatch() || ( !RemoveCurrent && Name == Current ) ) continue;
            if( Name.endsWith( ".tmp.owner" ) ? !Item.isFile() : !Item.isDir() ) continue;
            Ok &= discard( Which, Name );
        }
        return Ok;
    }

    // 전역 프록시 설정은 바꾸지 않는다. GitHub가 파일 서버로 넘길 때도 목적지에 맞는 시스템 규칙을 쓴다.
    class SystemProxy final : public QNetworkProxyFactory
    {
    public:
        QList<QNetworkProxy> queryProxy( const QNetworkProxyQuery& Query ) override
        {
            return systemProxyForQuery( Query );
        }
    };

    struct Update
    {
        State state_ = RuntimeState::Idle;
        Error error_ = RuntimeError::None;
        QString message_;
        QList<Part> parts_, finished_;
        std::optional<Part> current_;
        qint64 received_ = 0, total_ = 0, partReceived_ = 0;
    };

    // 네트워크와 압축 해제 모두 작업 스레드에서 수행한다. 화면을 닫아도 공유 설치는 계속된다.
    struct Job
    {
        QPromise<Update>& results_;
        const std::atomic_bool& cancel_;
        Update progress_;
        QByteArray data_;

        void publish( State Step )
        {
            progress_.state_ = Step;
            results_.addResult( progress_ );
        }

        void fail( Error Reason, const QString& Message = {} )
        {
            progress_.error_ = Reason;
            progress_.message_ = Message;
            publish( Reason == RuntimeError::Cancelled ? RuntimeState::Idle : RuntimeState::Failed );
        }

        Error download( Part Which )
        {
            const auto& Info = PartInfo( Which );
            QNetworkAccessManager Network;
            const QUrl Url( QString::fromLatin1( Info.url_ ) );
            if( Url.scheme() == "https" ) Network.setProxyFactory( new SystemProxy );
            else if( Url.scheme() == "http" && Url.host() == "127.0.0.1" ) Network.setProxy( QNetworkProxy::NoProxy );
            else return RuntimeError::Network;
            QNetworkRequest Request( Url );
            Request.setAttribute( QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::UserVerifiedRedirectPolicy );
            Request.setRawHeader( "Accept-Encoding", "identity" );
            Request.setTransferTimeout( 30000 );
            auto* Reply = Network.get( Request );
            Reply->setReadBufferSize( 1024 * 1024 );
            QEventLoop Loop;
            QTimer Watch;
            QElapsedTimer LastData, LastProgress;
            LastData.start();
            LastProgress.start();
            Error Failure = RuntimeError::None;
            const auto Read = [&] {
                if( Failure != RuntimeError::None ) return;
                const auto Status = Reply->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt();
                const auto Bytes = Reply->readAll();
                if( Status != 200 || Bytes.isEmpty() ) return;
                LastData.restart();
                if( data_.size() + Bytes.size() > Info.bytes_ )
                {
                    Failure = RuntimeError::Mismatch;
                    Reply->abort();
                    return;
                }
                data_.append( Bytes );
                progress_.partReceived_ += Bytes.size();
                progress_.received_ += Bytes.size();
                if( data_.size() == Bytes.size() || LastProgress.elapsed() >= 75 )
                {
                    publish( RuntimeState::Downloading );
                    LastProgress.restart();
                }
            };
            QObject::connect( Reply, &QNetworkReply::readyRead, &Loop, Read );
            QObject::connect( Reply, &QNetworkReply::redirected, &Loop, [&]( const QUrl& Next ) {
                if( Next.scheme() != "https" || Next.host().isEmpty() || !Next.userInfo().isEmpty() )
                {
                    Failure = RuntimeError::Network;
                    Reply->abort();
                }
                else Reply->redirectAllowed();
            } );
            QObject::connect( Reply, &QNetworkReply::finished, &Loop, &QEventLoop::quit );
            QObject::connect( &Watch, &QTimer::timeout, &Loop, [&] {
                if( cancel_ || LastData.elapsed() >= 30000 )
                {
                    Failure = cancel_ ? RuntimeError::Cancelled : RuntimeError::Network;
                    Reply->abort();
                }
            } );
            Watch.start( 75 );
            if( !Reply->isFinished() ) Loop.exec();
            if( Failure != RuntimeError::None ) return Failure;
            if( Reply->error() != QNetworkReply::NoError || Reply->attribute( QNetworkRequest::HttpStatusCodeAttribute ).toInt() != 200 )
                return RuntimeError::Network;
            Read();
            return data_.size() == Info.bytes_ ? RuntimeError::None : RuntimeError::Mismatch;
        }

        bool checkVersion( Part Which, const QString& Root ) const
        {
            const auto& Dist = Package( Which );
            QProcess Child;
            auto Environment = QProcessEnvironment::systemEnvironment();
            for( const auto& Key : Environment.keys() )
                if( Key.startsWith( "GIT_", Qt::CaseInsensitive ) ) Environment.remove( Key );
            Environment.insert( "GIT_CONFIG_NOSYSTEM", "1" );
            Environment.insert( "GIT_CONFIG_GLOBAL", "NUL" );
            Environment.insert( "GIT_TERMINAL_PROMPT", "0" );
            Child.setProcessEnvironment( Environment );
            Child.setWorkingDirectory( Root );
            Child.setCreateProcessArgumentsModifier( []( QProcess::CreateProcessArguments* Args ) { Args->flags |= CREATE_NO_WINDOW; } );
            Child.start( Root + "/" + Dist.executable_, { "--version" } );
            Child.closeWriteChannel();
            QElapsedTimer Elapsed;
            Elapsed.start();
            while( !Child.waitForFinished( 100 ) )
            {
                if( Child.state() == QProcess::NotRunning ) return false;
                if( cancel_ || Elapsed.elapsed() > 10000 )
                {
                    Child.kill();
                    Child.waitForFinished();
                    return false;
                }
            }
            const auto Text = Child.readAllStandardOutput().trimmed();
            return Child.exitStatus() == QProcess::NormalExit && Child.exitCode() == 0
                && ( Which == Part::Git ? Text == Dist.versionOutput_ : Text.startsWith( Dist.versionOutput_ ) );
        }

        Error install( Part Which ) const
        {
            const auto Final = folder( Which ), Temp = Final + ".tmp";
            // 이전 프로세스가 도중에 끝난 경우 잠금을 얻은 쪽만 이 임시 폴더를 다시 만든다.
            if( !QDir().mkpath( parentFolder( Which ) ) || !managedParent( Which ) ) return RuntimeError::Disk;
            const auto Name = QFileInfo( Final ).fileName();
            const auto Staging = Name + ".tmp";
            if( !discard( Which, Staging ) || !QDir().mkdir( Temp ) ) return RuntimeError::Disk;
            const auto Cleanup = qScopeGuard( [&] { if( QFileInfo::exists( Temp ) ) discard( Which, Staging ); } );
            const auto Result = runtime::Extract( data_, Temp, Package( Which ).files_, cancel_ );
            if( Result != RuntimeError::None ) return Result;
            if( !checkVersion( Which, Temp ) ) return cancel_ ? RuntimeError::Cancelled : RuntimeError::Mismatch;
            QFile Stamp( marker( Temp ) );
            if( !Stamp.open( QIODevice::WriteOnly | QIODevice::NewOnly ) || Stamp.write( PartInfo( Which ).sha256_ ) != 64 || !Stamp.flush() )
                return RuntimeError::Disk;
            Stamp.close();
            if( cancel_ ) return RuntimeError::Cancelled;
            if( !discard( Which, Name ) || !QDir().rename( Temp, Final ) ) return RuntimeError::Disk;
            cleanVersions( Which, false );
            return RuntimeError::None;
        }

        void run( QList<Part> Parts, const QStringList& Files )
        {
            if( !QDir().mkpath( RuntimeFolder() ) || !localDirectory( RuntimeFolder() ) ) return fail( RuntimeError::Disk );
            QLockFile Lock( RuntimeFolder() + "/install.lock" );
            Lock.setStaleLockTime( 0 );
            while( !Lock.tryLock( 100 ) )
            {
                if( cancel_ ) return fail( RuntimeError::Cancelled );
                if( Lock.error() != QLockFile::LockFailedError ) return fail( RuntimeError::Disk );
            }
            QMap<Part, QByteArray> Archives;
            // 이름이 바뀌어도 배포판과 같은 바이트만 쓰고, 낯선 파일이 섞이면 설치 전에 알린다.
            for( const auto& Path : Files )
            {
                if( cancel_ ) return fail( RuntimeError::Cancelled );
                QFile File( Path );
                const auto Name = QFileInfo( Path ).fileName();
                if( !File.open( QIODevice::ReadOnly ) )
                    return fail( RuntimeError::WrongFile, tr( "%1 파일을 열 수 없습니다." ).arg( Name ) );
                bool Found = false;
                for( auto Which : All )
                {
                    const auto& Info = PartInfo( Which );
                    if( File.size() != Info.bytes_ ) continue;
                    auto Bytes = File.read( Info.bytes_ + 1 );
                    if( Bytes.size() != Info.bytes_ || crypto::Sha256::Hash( Bytes ).toHex() != Info.sha256_ ) continue;
                    if( !Archives.contains( Which ) ) Parts.append( Which );
                    Archives.insert( Which, std::move( Bytes ) );
                    Found = true;
                    break;
                }
                if( !Found ) return fail( RuntimeError::WrongFile, tr( "%1 파일의 크기나 SHA-256 확인값이 공식 배포본과 다릅니다." ).arg( Name ) );
            }

            qint64 Space = 4 * 1024 * 1024;
            for( auto Which : Parts )
            {
                if( !program( Which ).isEmpty() )
                {
                    cleanVersions( Which, false );
                    continue;
                }
                progress_.parts_.append( Which );
                progress_.total_ += PartInfo( Which ).bytes_;
                Space += Package( Which ).installedBytes_;
            }
            const auto Available = QStorageInfo( RuntimeFolder() ).bytesAvailable();
            if( !progress_.parts_.isEmpty() && Available >= 0 && Available < Space )
                return fail( RuntimeError::Disk, tr( "디스크 여유 공간이 부족합니다. 약 %1 MB가 필요합니다." ).arg( ( Space + 999999 ) / 1000000 ) );
            for( auto Which : std::as_const( progress_.parts_ ) )
            {
                if( cancel_ ) return fail( RuntimeError::Cancelled );
                progress_.current_ = Which;
                progress_.partReceived_ = 0;
                const auto& Info = PartInfo( Which );
                if( Files.isEmpty() )
                {
                    // 중간 파일과 서명된 임시 URL은 저장하지 않는다. 다시 시도하면 실패한 ZIP만 처음부터 받는다.
                    publish( RuntimeState::Downloading );
                    data_.clear();
                    data_.reserve( Info.bytes_ );
                    const auto Result = download( Which );
                    if( Result != RuntimeError::None ) return fail( Result );
                    publish( RuntimeState::Verifying );
                    if( crypto::Sha256::Hash( data_ ).toHex() != Info.sha256_ ) return fail( RuntimeError::Mismatch );
                }
                else
                {
                    data_ = Archives.take( Which );
                    progress_.received_ += Info.bytes_;
                    progress_.partReceived_ = Info.bytes_;
                }
                if( cancel_ ) return fail( RuntimeError::Cancelled );
                publish( RuntimeState::Unpacking );
                const auto Result = install( Which );
                if( Result != RuntimeError::None ) return fail( Result );
                progress_.finished_.append( Which );
            }
            progress_.current_.reset();
            progress_.partReceived_ = 0;
            publish( RuntimeState::Ready );
        }
    };
}

RuntimeFiles InstalledRuntime() { return { program( Part::Git ), program( Part::Lfs ) }; }

struct RuntimeInstaller::Private
{
    Update status_;
    QList<Part> queued_;
    QFutureWatcher<Update> watcher_;
    std::shared_ptr<std::atomic_bool> cancel_;

    void start( RuntimeInstaller* Owner, QList<Part> Parts, QStringList Files )
    {
        if( cancel_ )
        {
            for( auto Which : Parts )
                if( !status_.parts_.contains( Which ) && !queued_.contains( Which ) ) queued_.append( Which );
            return;
        }
        status_ = {};
        status_.parts_ = Parts;
        status_.state_ = Files.isEmpty() ? RuntimeState::Downloading : RuntimeState::Verifying;
        for( auto Which : Parts ) status_.total_ += PartInfo( Which ).bytes_;
        cancel_ = std::make_shared<std::atomic_bool>( false );
        watcher_.setFuture( QtConcurrent::run( [Parts, Files, Stop = cancel_]( QPromise<Update>& Results ) {
            Job Work{ Results, *Stop };
            try { Work.run( Parts, Files ); }
            catch( const std::exception& ) { Work.fail( RuntimeError::Disk ); }
        } ) );
        emit Owner->sigChanged();
    }
};

RuntimeInstaller::RuntimeInstaller() : d_( std::make_unique<Private>() )
{
    connect( qApp, &QCoreApplication::aboutToQuit, this, &RuntimeInstaller::Cancel );
    connect( &d_->watcher_, &QFutureWatcher<Update>::resultReadyAt, this, [this]( int Index ) {
        const auto Value = d_->watcher_.resultAt( Index );
        if( Value.state_ == RuntimeState::Downloading || Value.state_ == RuntimeState::Verifying || Value.state_ == RuntimeState::Unpacking )
        {
            d_->status_ = Value;
            emit sigChanged();
        }
    } );
    connect( &d_->watcher_, &QFutureWatcher<Update>::finished, this, [this] {
        auto Future = d_->watcher_.future();
        d_->status_ = Future.resultAt( Future.resultCount() - 1 );
        d_->cancel_.reset();
        ForgetProgram();
        auto Next = std::exchange( d_->queued_, {} );
        const bool Ready = State() == RuntimeState::Ready;
        if( Ready && !Next.isEmpty() ) return d_->start( this, Next, {} );
        emit sigChanged();
        if( Ready ) emit sigReady();
    } );
}
RuntimeInstaller::~RuntimeInstaller() { Cancel(); }
RuntimeInstaller& RuntimeInstaller::Shared() { static RuntimeInstaller Instance; return Instance; }

void RuntimeInstaller::Install( const QList<Part>& Parts )
{
    QList<Part> Unique;
    for( auto Which : Parts ) if( !Unique.contains( Which ) ) Unique.append( Which );
    if( !Unique.isEmpty() ) d_->start( this, Unique, {} );
}
void RuntimeInstaller::InstallFiles( const QStringList& Files )
{
    if( !Files.isEmpty() ) d_->start( this, {}, Files );
}
void RuntimeInstaller::Cancel()
{
    d_->queued_.clear();
    if( d_->cancel_ ) *d_->cancel_ = true;
}
QString RuntimeInstaller::Remove()
{
    if( !QFileInfo::exists( RuntimeFolder() ) ) return {};
    if( !localDirectory( RuntimeFolder() ) ) return tr( "전용 Git 폴더의 위치를 확인하세요." );
    QLockFile Lock( RuntimeFolder() + "/install.lock" );
    Lock.setStaleLockTime( 0 );
    if( !Lock.tryLock() ) return tr( "Git을 준비하고 있습니다. 끝난 뒤에 다시 시도하세요." );
    const bool GitRemoved = cleanVersions( Part::Git, true );
    const bool LfsRemoved = cleanVersions( Part::Lfs, true );
    ForgetProgram();
    return GitRemoved && LfsRemoved ? QString{} : tr( "전용 Git을 지우지 못했습니다. 사용 중인 Git 작업을 닫고 다시 시도하세요." );
}

RuntimeState RuntimeInstaller::State() const { return d_->status_.state_; }
RuntimeError RuntimeInstaller::Error() const { return d_->status_.error_; }
QString RuntimeInstaller::ErrorText() const
{
    if( !d_->status_.message_.isEmpty() ) return d_->status_.message_;
    switch( Error() )
    {
    case RuntimeError::Network: return tr( "github.com에 연결할 수 없습니다. 회사 네트워크에서 막혀 있으면 다른 PC에서 받은 파일로 설치할 수 있습니다." );
    case RuntimeError::Mismatch: return tr( "받는 중에 끊겼거나, 중간에서 파일을 바꾸는 네트워크일 수 있습니다." );
    case RuntimeError::Disk: return tr( "전용 폴더에 설치하지 못했습니다. 쓰기 권한과 여유 공간을 확인하세요." );
    case RuntimeError::Cancelled: return tr( "내려받기를 중지했습니다." );
    default: return {};
    }
}
std::optional<Part> RuntimeInstaller::CurrentPart() const { return d_->status_.current_; }
QList<Part> RuntimeInstaller::Parts() const { return d_->status_.parts_; }
QList<Part> RuntimeInstaller::Finished() const { return d_->status_.finished_; }
qint64 RuntimeInstaller::Received() const { return d_->status_.received_; }
qint64 RuntimeInstaller::Total() const { return d_->status_.total_; }
qint64 RuntimeInstaller::PartReceived() const { return d_->status_.partReceived_; }
}
