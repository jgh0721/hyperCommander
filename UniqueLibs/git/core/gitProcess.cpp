#include "stdafx.h"
#include "gitProcess.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitInternal.hpp"
#include "gitBatch.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <condition_variable>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git
{
    namespace
    {
        std::atomic<quint64> Started;

        QProcessEnvironment environment( const Program& Git, bool Automatic )
        {
            auto Env = QProcessEnvironment::systemEnvironment();
            for( const auto& Key : Env.keys() ) {
                const auto Name = Key.toUpper();
                if( Name.startsWith( "GIT_" ) && Name != "GIT_CONFIG_NOSYSTEM" && Name != "GIT_CONFIG_GLOBAL" )
                    Env.remove( Key );
            }
            Env.insert( "LC_ALL", "C.UTF-8" );
            Env.insert( "GIT_TERMINAL_PROMPT", "0" );
            Env.insert( "GCM_INTERACTIVE", "never" );
            Env.insert( "GIT_OPTIONAL_LOCKS", "0" );
            Env.insert( "GIT_NO_LAZY_FETCH", "1" );
            if( Automatic ) {
                Env.insert( "GIT_ALLOW_PROTOCOL", "none" );
                Env.insert( "GIT_LFS_SKIP_SMUDGE", "1" );
            }
            if( !Git.lfsPath_.isEmpty() )
                Env.insert( "PATH", QDir::toNativeSeparators( QFileInfo( Git.lfsPath_ ).absolutePath() ) + ';' + Env.value( "PATH" ) );
            return Env;
        }

        // QProcess는 소비자가 디스크에 쓰는 동안에도 출력을 무제한 읽는다.
        // 상시 자식의 표준 출력만 직접 받아 64 KiB 한 조각을 처리한 뒤 다음 읽기를 건다.
        class OutputPipe final
        {
        public:
            ~OutputPipe()
            {
                ReleaseWriter();
                if( reader_ != INVALID_HANDLE_VALUE ) CloseHandle( reader_ );
                if( event_ ) CloseHandle( event_ );
            }

            bool Create()
            {
                const auto Name = ( "\\\\.\\pipe\\hc-git-" + QUuid::createUuid().toString( QUuid::Id128 ) ).toStdWString();
                event_ = CreateEventW( nullptr, TRUE, FALSE, nullptr );
                reader_ = CreateNamedPipeW( Name.c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                             PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 65536, 0, nullptr );
                if( !event_ || reader_ == INVALID_HANDLE_VALUE ) return false;
                SECURITY_ATTRIBUTES Inherit{ sizeof( SECURITY_ATTRIBUTES ), nullptr, TRUE };
                writer_ = CreateFileW( Name.c_str(), GENERIC_WRITE, 0, &Inherit, OPEN_EXISTING, 0, nullptr );
                return writer_ != INVALID_HANDLE_VALUE;
            }

            HANDLE Writer() const { return writer_; }
            void ReleaseWriter()
            {
                if( writer_ != INVALID_HANDLE_VALUE ) CloseHandle( std::exchange( writer_, INVALID_HANDLE_VALUE ) );
            }

            bool Read( QByteArray& Part, QProcess& Process, const OperationContext& Context )
            {
                Part.resize( 65536 );
                OVERLAPPED Pending{};
                Pending.hEvent = event_;
                DWORD Bytes = 0;
                if( !ReadFile( reader_, Part.data(), DWORD( Part.size() ), &Bytes, &Pending ) ) {
                    if( GetLastError() != ERROR_IO_PENDING ) return false;
                    bool Exited = false;
                    while( !GetOverlappedResultEx( reader_, &Pending, &Bytes, 20, FALSE ) ) {
                        if( GetLastError() != WAIT_TIMEOUT ) return false;
                        // 필터가 표준 오류를 계속 써도 막히지 않게 Qt 쪽 파이프도 비운다.
                        if( Process.state() != QProcess::NotRunning ) Process.waitForFinished( 0 );
                        // 다른 자식이 쓰기 핸들을 물려받아도 Git 종료 뒤 남은 자료만 받는다.
                        if( Exited || Context.Check( { "git" } ) ) {
                            CancelIoEx( reader_, &Pending );
                            if( GetOverlappedResult( reader_, &Pending, &Bytes, TRUE ) && Exited ) break;
                            return false;
                        }
                        Exited = Process.state() == QProcess::NotRunning;
                    }
                }
                Part.resize( Bytes );
                return Bytes > 0;
            }

        private:
            HANDLE reader_ = INVALID_HANDLE_VALUE, writer_ = INVALID_HANDLE_VALUE, event_ = nullptr;
        };

        class Child final
        {
        public:
            ~Child()
            {
                if( job_ ) CloseHandle( job_ );
                if( process_.state() != QProcess::NotRunning ) process_.waitForFinished( 3000 );
            }

            bool Start( const Program& Git, const Invocation& Call, bool Bounded = false )
            {
                if( !QDir::isAbsolutePath( Git.path_ ) || !Git.path_.endsWith( ".exe", Qt::CaseInsensitive ) ) return false;
                QStringList Args;
                if( Call.arguments_ != QByteArrayList{ "--version" } ) {
                    Args << "--no-pager" << "--literal-pathspecs" << "--no-optional-locks" << "--no-lazy-fetch"
                         << "--no-replace-objects" << "-c" << "core.fsmonitor=false" << "-c" << "core.hooksPath=NUL"
                         << "-c" << "log.showSignature=false" << "-c" << "color.ui=false" << "-c" << "gc.auto=0"
                         << "-c" << "maintenance.auto=false" << "-c" << "submodule.recurse=false";
                    if( !Call.trustedPath_.isEmpty() ) Args << "-c" << "safe.directory=" + Call.trustedPath_;
                }
                for( const auto& Item : Call.arguments_ ) {
                    if( Item.contains( '\0' ) || !Item.isValidUtf8() ) return false;
                    Args << QString::fromUtf8( Item );
                }
                job_ = CreateJobObjectW( nullptr, nullptr );
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
                Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                if( !job_ || !SetInformationJobObject( job_, JobObjectExtendedLimitInformation, &Limits, sizeof Limits ) ) return false;

                // git.exe가 실제 Git을 바로 띄우는 경우도 있으므로 생성과 동시에 작업 개체에 넣는다.
                SIZE_T Bytes = 0;
                InitializeProcThreadAttributeList( nullptr, 2, 0, &Bytes );
                QByteArray Buffer( Bytes, Qt::Uninitialized );
                STARTUPINFOEXW Start{};
                Start.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>( Buffer.data() );
                if( !InitializeProcThreadAttributeList( Start.lpAttributeList, 2, 0, &Bytes ) ) return false;
                auto Cleanup = qScopeGuard( [&] { DeleteProcThreadAttributeList( Start.lpAttributeList ); } );
                if( !UpdateProcThreadAttribute( Start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job_, sizeof job_, nullptr, nullptr ) )
                    return false;
                if( Bounded ) {
                    if( !output_.Create() ) return false;
                    process_.setStandardOutputFile( QProcess::nullDevice() );
                }
                HANDLE Streams[3]{};
                process_.setCreateProcessArgumentsModifier( [&]( QProcess::CreateProcessArguments* Args ) {
                    Start.StartupInfo = *Args->startupInfo;
                    Start.StartupInfo.cb = sizeof Start;
                    if( Bounded ) Start.StartupInfo.hStdOutput = output_.Writer();
                    Streams[0] = Start.StartupInfo.hStdInput;
                    Streams[1] = Start.StartupInfo.hStdOutput;
                    Streams[2] = Start.StartupInfo.hStdError;
                    if( !UpdateProcThreadAttribute( Start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                    Streams, sizeof Streams, nullptr, nullptr ) ) {
                        Args->applicationName = L"";
                        return;
                    }
                    Args->startupInfo = &Start.StartupInfo;
                    Args->flags |= CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT;
                } );
                process_.setWorkingDirectory( Call.directory_ );
                auto Env = environment( Git, Call.automatic_ );
                if( !Call.indexFile_.isEmpty() ) Env.insert( "GIT_INDEX_FILE", Call.indexFile_ );
                process_.setProcessEnvironment( Env );
                QObject::connect( &process_, &QProcess::readyReadStandardError, &process_, [this] {
                    error_ = ( error_ + process_.readAllStandardError() ).right( 16384 );
                } );
                process_.start( Git.path_, Args );
                if( !process_.waitForStarted() ) return false;
                output_.ReleaseWriter();
                ++Started;
                return true;
            }

            bool FilterFailed()
            {
                // 필수가 아닌 필터의 실패는 종료 코드가 0이고 원본이 그대로 온다.
                if( process_.state() != QProcess::NotRunning ) process_.waitForFinished( 0 );
                if( error_.contains( "error: external filter" ) || error_.contains( "error: cannot fork to run external filter" ) )
                    return true;
                error_.clear();
                return false;
            }

            storage::Error Error() const
            {
                if( error_.contains( "git-lfs" ) && ( error_.contains( "not found" ) || error_.contains( "No such file" )
                                                     || error_.contains( "cannot run" ) || error_.contains( "not a git command" ) ) )
                    return failure( code::LfsMissing, storage::ErrorCategory::Unavailable );
                if( error_.contains( "dubious ownership" ) ) return failure( code::Untrusted, storage::ErrorCategory::AccessDenied );
                auto Last = QString::fromUtf8( error_.trimmed() ).section( '\n', -1 ).left( 1024 );
                static const QRegularExpression Login( R"([^\s/]+@[^\s/]+)" );
                Last.replace( Login, "***" );
                return failure( code::Failed, storage::ErrorCategory::Unavailable, {}, Last );
            }

            QProcess process_;
            OutputPipe output_;
        private:
            HANDLE job_ = nullptr;
            QByteArray error_;
        };
    }

    quint64 StartedProcessCount() { return Started.load(); }

    Result<storage::Unit> StreamGit( const Program& Git, const Invocation& Call, const OutputSink& Sink, const OperationContext& Context )
    {
        if( const auto Stop = stopped( Context ) ) return *Stop;
        Child ChildProcess;
        if( !ChildProcess.Start( Git, Call ) ) return failure();
        auto& Process = ChildProcess.process_;
        if( !Call.input_.isEmpty() ) Process.write( Call.input_ );
        Process.closeWriteChannel();
        qint64 Total = 0;
        for( ;; ) {
            if( const auto Stop = stopped( Context ) ) return *Stop;
            auto Chunk = Process.readAllStandardOutput();
            if( !Chunk.isEmpty() ) {
                Total += Chunk.size();
                if( Total > Call.outputLimit_ ) return failure( code::Failed, storage::ErrorCategory::BudgetExceeded );
                Context.Advance();
                if( !Sink( Chunk ) ) return storage::Unit{};
            }
            if( Process.state() == QProcess::NotRunning ) break;
            Process.waitForReadyRead( 20 );
        }
        if( Process.exitStatus() != QProcess::NormalExit || !Call.accepted_.contains( Process.exitCode() )
            || ( !Call.automatic_ && Call.arguments_.contains( "--filters" ) && ChildProcess.FilterFailed() ) )
            return ChildProcess.Error();
        return storage::Unit{};
    }

    Result<QByteArray> RunGit( const Program& Git, const Invocation& Call, const OperationContext& Context )
    {
        QByteArray Output;
        auto Done = StreamGit( Git, Call, [&]( const QByteArray& Chunk ) { Output += Chunk; return true; }, Context );
        if( !Done.HasValue() ) return Done.Failure();
        return Output;
    }

    // QProcess는 생성한 스레드에서만 쓴다. 대기 중인 호출은 취소할 수 있고, 30초 쉬면 자식만 닫는다.
    struct Batch::State
    {
        Program git_;
        Invocation call_;
        std::timed_mutex serial_;
        std::mutex lock_;
        std::condition_variable ready_;
        std::function<void()> request_;
        std::unique_ptr<Child> child_;
        std::jthread worker_;

        State( Program Git, Invocation Call ) : git_( std::move( Git ) ), call_( std::move( Call ) ),
            worker_( [this]( std::stop_token Stop ) {
                std::unique_lock Guard( lock_ );
                for( ;; ) {
                    if( !ready_.wait_for( Guard, std::chrono::seconds( 30 ), [&] { return Stop.stop_requested() || request_; } ) )
                        child_.reset();
                    if( Stop.stop_requested() ) break;
                    if( auto Work = std::exchange( request_, {} ) ) {
                        Guard.unlock();
                        Work();
                        Guard.lock();
                    }
                }
                child_.reset();
            } ) {}

        ~State()
        {
            { std::lock_guard Guard( lock_ ); worker_.request_stop(); }
            ready_.notify_one();
            worker_.join();
        }

        Result<storage::Unit> read( const ObjectId& Id, const QByteArray& Kind, const OutputSink& Sink, const OperationContext& Context,
                                    const RepoPath& FilterPath )
        {
            bool Complete = false;
            auto Cleanup = qScopeGuard( [&] { if( !Complete ) child_.reset(); } );
            if( !child_ || child_->process_.state() == QProcess::NotRunning ) {
                child_ = std::make_unique<Child>();
                if( !child_->Start( git_, call_, true ) ) return failure();
            }
            auto& Process = child_->process_;
            const bool Filter = !FilterPath.isEmpty();
            const bool Info = Kind.isEmpty();
            // --filters의 objectsize는 변환 전 길이다. NUL 요청 뒤 매번 새로 만든
            // 존재하지 않는 이름의 응답을 붙여 개행과 NUL이 섞인 변환 결과의 끝을 구분한다.
            const auto Boundary = Filter ? "hc-" + QUuid::createUuid().toByteArray( QUuid::Id128 ) : QByteArray();
            const auto Tail = '\0' + Boundary + " missing" + '\0';
            const auto Request = Filter ? Id + ' ' + FilterPath + '\0' + Boundary + '\0' : ( Info ? "info " : "contents " ) + Id + '\n';
            if( Process.write( Request ) != Request.size() ) return failure();
            while( Process.bytesToWrite() ) {
                if( auto Stop = stopped( Context ) ) return *Stop;
                if( !Process.waitForBytesWritten( 20 ) && Process.state() == QProcess::NotRunning ) return child_->Error();
            }
            qint64 Left = -1;
            QByteArray Pending, Chunk;
            for( ;; ) {
                if( const auto Stop = stopped( Context ) ) return *Stop;
                if( !child_->output_.Read( Chunk, Process, Context ) ) {
                    if( auto Stop = stopped( Context ) ) return *Stop;
                    Process.waitForFinished( 300 );
                    return child_->Error();
                }
                Context.Advance();
                Pending += Chunk;
                if( Left < 0 ) {
                    const auto End = Pending.indexOf( Filter ? '\0' : '\n' );
                    if( End < 0 ) {
                        if( Pending.size() > 256 ) return failure();
                        continue;
                    }
                    auto Fields = Pending.first( End ).split( ' ' );
                    Pending.remove( 0, End + 1 );
                    if( Fields.size() == 2 && Fields[1] == "missing" ) {
                        Complete = !Filter;
                        return failure( code::ObjectMissing, storage::ErrorCategory::NotFound );
                    }
                    if( Fields.size() != 3 || Fields[0] != Id || Fields[1] != ( Info ? QByteArray( "blob" ) : Kind ) ) return failure();
                    if( Info ) {
                        if( !Pending.isEmpty() || !Sink( Fields[2] ) ) return failure();
                        Complete = true;
                        return storage::Unit{};
                    }
                    bool Ok;
                    Left = Fields[2].toLongLong( &Ok );
                    if( !Ok || Left < 0 ) return failure();
                    if( Context.workload_.IsAutomatic() && quint64( Left ) > Context.workload_.automaticFileBytes_ )
                        return failure( code::Failed, storage::ErrorCategory::BudgetExceeded );
                }
                if( Filter ) {
                    Complete = Pending.endsWith( Tail );
                    const auto Bytes = Pending.size() - Tail.size();
                    if( Bytes > 0 ) {
                        if( !Sink( Pending.first( Bytes ) ) ) return failure();
                        Pending.remove( 0, Bytes );
                    }
                    if( Complete && child_->FilterFailed() ) {
                        Complete = false;
                        return child_->Error();
                    }
                    if( Complete ) return storage::Unit{};
                    continue;
                }
                const qsizetype Count = std::min<qint64>( Pending.size(), Left );
                if( Count && !Sink( Pending.first( Count ) ) ) return failure();
                Pending.remove( 0, Count );
                Left -= Count;
                if( !Left && !Pending.isEmpty() ) {
                    if( Pending != "\n" ) return failure();
                    Complete = true;
                    return storage::Unit{};
                }
            }
        }
    };

    Batch::Batch( Program Git, Invocation Call ) : state_( std::make_unique<State>( std::move( Git ), std::move( Call ) ) ) {}
    Batch::~Batch() = default;

    Result<qint64> Batch::BlobSize( const ObjectId& Id, const OperationContext& Context )
    {
        qint64 Size = -1;
        auto Query = Contents( Id, {}, [&]( const QByteArray& Field ) {
            bool Ok;
            Size = Field.toLongLong( &Ok );
            return Ok && Size >= 0;
        }, Context );
        if( !Query.HasValue() ) return Query.Failure();
        return Size;
    }

    Result<storage::Unit> Batch::Contents( const ObjectId& Id, const QByteArray& Kind, const OutputSink& Sink,
                                           const OperationContext& Context, const RepoPath& FilterPath )
    {
        if( auto Stop = stopped( Context ) ) return *Stop;
        std::unique_lock Guard( state_->serial_, std::defer_lock );
        while( !Guard.try_lock_for( std::chrono::milliseconds( 20 ) ) )
            if( const auto Stop = stopped( Context ) ) return *Stop;
        // 한 항목은 끝까지 받아 파이프를 넘긴 뒤 정지한다. 취소와 기한은 읽는 동안에도 유효하다.
        auto Active = Context;
        Active.pauseRequested_ = {};
        std::promise<Result<storage::Unit>> Reply;
        auto Future = Reply.get_future();
        {
            std::lock_guard Lock( state_->lock_ );
            state_->request_ = [&] { Reply.set_value( state_->read( Id, Kind, Sink, Active, FilterPath ) ); };
        }
        state_->ready_.notify_one();
        auto Result = Future.get();
        Guard.unlock();
        if( auto Stop = stopped( Context ) ) return *Stop;
        return Result;
    }
}
