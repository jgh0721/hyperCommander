#include "stdafx.h"
#include "library.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "store.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QGuiApplication>
#include <QElapsedTimer>
#include <QThread>
#include <QScopeGuard>
#include <QLocalSocket>
#include <deque>
#include <mutex>
#include <thread>
#include "UniqueLibs/indexClient.hpp"
#include <QTimer>
#include <QtCore/qt_windows.h>
#include <winioctl.h>

namespace hc::books
{
    detail::WatchMode detail::Monitoring( bool Indexed, bool Fixed, bool Portable )
    {
        return Indexed ? WatchMode::Indexed : Fixed && !Portable ? WatchMode::Fixed : WatchMode::Periodic;
    }
    namespace
    {
        using namespace detail;
        struct Job
        {
            RequestId id_ = 0;
            Request value_;
            std::stop_source cancel_;
            QString coverGroup_, failure_;
            qint64 submitted_ = Now();
        };
        using Task = std::shared_ptr<Job>;
        using Result = std::variant<std::monostate, Work, Listing, QImage, qint64, QList<FolderSuggestion>, ScanStatus>;
        using Reply = std::function<void( Task, Result, QString )>;
        using Report = std::function<void( Task, ScanStatus )>;

        template <class Action> QString Attempt( Action Fn )
        {
            try
            {
                Fn();
                return {};
            }
            catch( const QString& Error )
            {
                return Error;
            }
            catch( ... )
            {
                return "library-error";
            }
        }

        // 파일 호출이 반환되지 않아도 큐 소유자는 즉시 빠져나간다. 실행 중인 작업은
        // 값으로 복사한 자료와 수신자가 닫힐 수 있는 통로만 보유한다.
        class Lane
        {
            struct State
            {
                std::mutex lock_;
                std::deque<std::function<void()>> pending_;
                int running_ = 0;
            };
            std::shared_ptr<State> state_ = std::make_shared<State>();

          public:
            ~Lane()
            {
                std::lock_guard Guard( state_->lock_ );
                state_->pending_.clear();
            }
            void Start( std::function<void()> Work )
            {
                auto S = state_;
                std::lock_guard Guard( S->lock_ );
                S->pending_.push_back( std::move( Work ) );
                if( S->running_ >= 2 )
                    return;
                ++S->running_;
                try
                {
                    std::thread( [S] {
                        for( ;; )
                        {
                            std::function<void()> Next;
                            {
                                std::lock_guard Guard( S->lock_ );
                                if( S->pending_.empty() )
                                {
                                    --S->running_;
                                    return;
                                }
                                Next = std::move( S->pending_.front() );
                                S->pending_.pop_front();
                            }
                            Next();
                        }
                    } ).detach();
                }
                catch( ... )
                {
                    --S->running_;
                    S->pending_.pop_back();
                    throw;
                }
            }
        };

        template <class T> class Mailbox
        {
            std::mutex lock_;
            T* target_;

          public:
            explicit Mailbox( T* Target ) : target_( Target ) {}
            void Close()
            {
                std::lock_guard Guard( lock_ );
                target_ = nullptr;
            }
            template <class Action> void Post( Action Fn )
            {
                std::lock_guard Guard( lock_ );
                if( target_ )
                    QMetaObject::invokeMethod(
                        target_, [Target = target_, Fn = std::move( Fn )]() mutable { Fn( *Target ); },
                        Qt::QueuedConnection );
            }
        };

        // 외장 SSD는 DRIVE_FIXED로도 보인다. 장치 종류를 확인할 수 없는 경우에도 분리를 방해하지 않는다.
        bool FixedDisk( const QString& Path )
        {
            const auto Drive = QDir::toNativeSeparators( Path.left( 3 ) );
            if( Drive.size() != 3 || Drive.at( 1 ) != ':' ||
                GetDriveTypeW( reinterpret_cast<LPCWSTR>( Drive.utf16() ) ) != DRIVE_FIXED )
                return false;
            const auto Device = QStringLiteral( "\\\\.\\" ) + Drive.left( 2 );
            auto H = CreateFileW( reinterpret_cast<LPCWSTR>( Device.utf16() ), 0,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0,
                                  nullptr );
            if( H == INVALID_HANDLE_VALUE )
                return false;
            auto Close = qScopeGuard( [&] { CloseHandle( H ); } );
            STORAGE_PROPERTY_QUERY Query{ StorageDeviceProperty, PropertyStandardQuery };
            STORAGE_DEVICE_DESCRIPTOR Descriptor{};
            DWORD Bytes = 0;
            return DeviceIoControl( H, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof( Query ), &Descriptor,
                                    sizeof( Descriptor ), &Bytes, nullptr ) &&
                   Bytes >= offsetof( STORAGE_DEVICE_DESCRIPTOR, BusType ) + sizeof( Descriptor.BusType ) &&
                   Descriptor.BusType != BusTypeUsb && !Descriptor.RemovableMedia;
        }
        struct Watch
        {
            Folder folder_;
            HANDLE change_ = INVALID_HANDLE_VALUE;
            std::unique_ptr<QLocalSocket> socket_;
            qint64 due_ = 0;
            bool remote_ = false, probeOnly_ = false;
            WatchMode mode_ = WatchMode::Periodic;
            ~Watch() { disarm(); }
            void Arm( bool Indexed, bool Offline = false )
            {
                if( !folder_.automatic_ )
                    return;
                auto Mode =
                    Monitoring( Indexed && !remote_, !Indexed && !remote_ && FixedDisk( folder_.path_ ), remote_ );
                if( Offline && !remote_ && mode_ != WatchMode::Periodic )
                    Mode = mode_;
                probeOnly_ = Offline && Mode != WatchMode::Periodic;
                if( probeOnly_ )
                {
                    disarm();
                    mode_ = Mode;
                    due_ = Now() + 30000;
                    return;
                }
                if( Mode != mode_ )
                {
                    disarm();
                    mode_ = Mode;
                }
                if( Mode == WatchMode::Indexed && !socket_ )
                {
                    auto Socket = std::make_unique<QLocalSocket>();
                    if( index::IndexClient().Subscribe( *Socket, folder_.path_,
                                                        [this]( QStringList ) { due_ = Now() + 500; } ) )
                        socket_ = std::move( Socket );
                }
                if( Mode == WatchMode::Fixed && change_ == INVALID_HANDLE_VALUE )
                {
                    const auto Path = QDir::toNativeSeparators( folder_.path_ );
                    change_ =
                        FindFirstChangeNotificationW( reinterpret_cast<LPCWSTR>( Path.utf16() ), folder_.recursive_,
                                                      FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                                          FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE );
                }
                if( !due_ && !socket_ && change_ == INVALID_HANDLE_VALUE )
                    due_ = Now() + ( Mode == WatchMode::Periodic ? 1800000 : 30000 );
            }
            bool Changed()
            {
                if( socket_ && socket_->state() == QLocalSocket::UnconnectedState )
                {
                    socket_.reset();
                    due_ = Now() + 30000;
                }
                if( change_ == INVALID_HANDLE_VALUE )
                    return false;
                auto State = WaitForSingleObject( change_, 0 );
                if( State == WAIT_TIMEOUT )
                    return false;
                if( State != WAIT_OBJECT_0 || !FindNextChangeNotification( change_ ) )
                    disarm();
                return true;
            }

          private:
            void disarm()
            {
                socket_.reset();
                if( change_ != INVALID_HANDLE_VALUE )
                    FindCloseChangeNotification( change_ );
                change_ = INVALID_HANDLE_VALUE;
            }
        };

        QSet<QString> Affected( Db& D, const Change& Value )
        {
            QStringList Ids;
            QSet<QString> Works;
            std::visit(
                [&]( const auto& V ) {
                    if constexpr( requires { V.volumeId_; } )
                        Ids << V.volumeId_;
                    else if constexpr( requires { V.workId_; } )
                        Works.insert( V.workId_ );
                    else if constexpr( requires { V.volumeIds_; } )
                        Ids = V.volumeIds_;
                    else if constexpr( requires { V.items_; } )
                    {
                        for( const auto& Item : V.items_ )
                            Ids << Item.volumeId_;
                    }
                    else if constexpr( requires {
                                           V.add_;
                                           V.remove_;
                                       } )
                    {
                        for( const auto& Id : V.add_ )
                            Works.insert( Id );
                        for( const auto& Id : V.remove_ )
                            Works.insert( Id );
                    }
                    else if constexpr( requires { V.numbersByVolume_; } )
                        Ids = V.numbersByVolume_.keys();
                },
                Value );
            for( const auto& Id : Ids )
                Works.insert( One( D, "SELECT workId FROM volumes WHERE id=?", { Id } ).toString() );
            Works.remove( QString{} );
            return Works;
        }
        class Worker final : public QObject
        {
          public:
            Worker( Paths Paths, Reply Finish, Report Progress, std::function<void( quint64, QStringList )> Changed,
                    Hook Options )
                : store_( std::move( Paths ) ), finish_( std::move( Finish ) ), progress_( std::move( Progress ) ),
                  changed_( std::move( Changed ) ), options_( std::move( Options ) )
            {
            }
            void Shutdown()
            {
                gate_->Close();
                if( timer_ )
                    timer_->stop();
                for( const auto& Task : std::as_const( active_ ) )
                    Task->cancel_.request_stop();
                watches_.clear();
                QThread::currentThread()->quit();
            }
            void Poll()
            {
                if( !store_.db_ || !versionQuery_ )
                    return;
                QElapsedTimer Elapsed;
                if( options_ && options_->poll_ )
                    Elapsed.start();
                Attempt( [&] {
                    // 같은 연결의 쓰기는 이미 publish했다. 다른 연결이 쓴 경우만 리비전을 읽는다.
                    versionQuery_->Bind( {} );
                    Require( versionQuery_->Next(), "library-version" );
                    auto Version = versionQuery_->Long( 0 );
                    versionQuery_->Bind( {} );
                    if( Version != version_ )
                    {
                        auto Revision = store_.Revision();
                        if( Revision != revision_ )
                            publish( Revision );
                        version_ = Version;
                    }
                    const auto Time = options_ && options_->clock_ ? options_->clock_() : Now();
                    active_.removeIf( []( const auto& Pair ) { return Pair.value()->cancel_.stop_requested(); } );
                    // 큰 책장을 처음 열 때 등록 폴더 수만큼 DB 스냅숏을 미리 쌓지 않는다.
                    std::shared_ptr<Watch> Next;
                    for( const auto& W : std::as_const( watches_ ) )
                    {
                        if( W->Changed() )
                            W->due_ = Time + 500;
                        const auto KeyValue = Key( W->folder_.path_ );
                        if( !W->due_ || W->due_ > Time || active_.contains( KeyValue ) )
                            continue;
                        if( W->probeOnly_ )
                        {
                            probe( W, Time );
                            continue;
                        }
                        if( !Next || W->due_ < Next->due_ )
                            Next = W;
                    }
                    if( Next )
                    {
                        Next->due_ = 0;
                        auto T = std::make_shared<Job>();
                        T->value_ = Scan{ Next->folder_ };
                        Start( T );
                    }
                } );
                if( options_ && options_->poll_ )
                    options_->poll_( Elapsed.nsecsElapsed() );
            }
            void Start( const Task& T )
            {
                Result Out;
                bool Async = false;
                const auto Token = T->cancel_.get_token();
                auto Error = Attempt( [&] {
                    Check( Token );
                    auto& Value = T->value_;
                    if( auto S = std::get_if<Settings>( &Value ) )
                    {
                        configure( *S );
                        return;
                    }
                    Require( bool( store_.db_ ), "library-not-open" );
                    if( auto Q = std::get_if<Query>( &Value ) )
                        Out = store_.Snapshot( Token ).List( *Q, Token );
                    else if( auto Find = std::get_if<FindVolume>( &Value ) )
                        Out = store_.Snapshot( Token ).Find( *Find );
                    else if( auto ScanValue = std::get_if<Scan>( &Value ) )
                    {
                        scan( T, *ScanValue );
                        Async = true;
                    }
                    else if( auto C = std::get_if<Cover>( &Value ) )
                    {
                        auto Source = store_.CoverSource( C->key_ );
                        auto Dir = store_.paths_.coverDirectory_;
                        ( remote( Source.volume_.path_ ) || ( !Source.chosen_.isEmpty() && remote( Source.chosen_ ) )
                              ? remoteCovers_
                              : covers_ )
                            .Start( [Finish = finish_, T, Source, Dir, Token, Size = C->pixels_] {
                                QImage Image;
                                auto Error = Attempt( [&] { Image = Render( Dir, Source, Size, Token ); } );
                                Finish( T, Image, Error );
                            } );
                        Async = true;
                    }
                    else if( std::holds_alternative<SuggestFolders>( Value ) )
                    {
                        if( store_.paths_.useIndexer_ )
                        {
                            scans_.Start( [Finish = finish_, T, Token] {
                                QList<FolderSuggestion> Items;
                                auto Error = Attempt( [&] {
                                    Check( Token );
                                    Items = Suggest( Token );
                                } );
                                Finish( T, Items, Error );
                            } );
                            Async = true;
                        }
                        else
                            Out = QList<FolderSuggestion>{};
                    }
                    else if( std::holds_alternative<CacheUsage>( Value ) )
                        Out = Cache( store_.paths_.coverDirectory_, false, Token );
                    else
                        Async = change( T, std::get<Change>( Value ) );
                } );
                if( !Async )
                    finish_( T, std::move( Out ), Error );
            }

          private:
            // 사라진 로컬 폴더는 변경 핸들이 없어도 돌아올 수 있다. 열거 없이 속성만 확인한다.
            void probe( const std::shared_ptr<Watch>& W, qint64 Time )
            {
                W->due_ = Time + 30000;
                scans_.Start(
                    [Path = W->folder_.path_, Weak = std::weak_ptr<Watch>( W ), Gate = gate_, Options = options_] {
                        auto Name = QDir::toNativeSeparators( Path );
                        auto Attr = GetFileAttributesW( reinterpret_cast<LPCWSTR>( Name.utf16() ) );
                        if( Options && Options->probe_ )
                            Options->probe_();
                        if( Attr == INVALID_FILE_ATTRIBUTES || !( Attr & FILE_ATTRIBUTE_DIRECTORY ) )
                            return;
                        Gate->Post( [Weak]( Worker& Owner ) {
                            auto Current = Weak.lock();
                            if( !Current || !Current->probeOnly_ ||
                                Owner.active_.contains( Key( Current->folder_.path_ ) ) )
                                return;
                            auto T = std::make_shared<Job>();
                            T->value_ = Scan{ Current->folder_ };
                            Owner.Start( T );
                        } );
                    } );
            }
            void publish( quint64 Revision, QStringList Works = {} )
            {
                revision_ = Revision;
                changed_( Revision, Works );
            }
            void configure( const Settings& Next )
            {
                for( const auto& Root : Next.folders_ )
                    Require( QDir::isAbsolutePath( Root.path_ ) && !Root.path_.contains( QChar::Null ), "folder-path" );
                store_.Open();
                const bool First = !timer_;
                if( First )
                {
                    versionQuery_ = std::make_unique<Rows>( *store_.db_, "PRAGMA data_version" );
                    timer_ = new QTimer( this );
                    connect( timer_, &QTimer::timeout, this, &Worker::Poll );
                    timer_->start( 500 );
                }
                for( const auto& T : std::as_const( active_ ) )
                    T->cancel_.request_stop();
                watches_.clear();
                for( const auto& Root : Next.folders_ )
                {
                    auto W = std::make_shared<Watch>();
                    W->folder_ = Root;
                    W->remote_ = remote( Root.path_ );
                    if( !store_.paths_.useIndexer_ )
                        W->Arm( false );
                    if( Root.automatic_ ||
                        !One( *store_.db_, "SELECT 1 FROM scans WHERE folderKey=?", { Key( Root.path_ ) } ).isValid() )
                        W->due_ = Now();
                    watches_.insert( Key( Root.path_ ), W );
                }
                store_.settings_ = Next;
                store_.catalog_ = {};
                revision_ = store_.Revision();
                if( !First )
                    changed_( revision_, {} );
                QTimer::singleShot( 0, this, &Worker::Poll );
            }
            bool remote( const QString& Path ) const
            {
                return options_ && options_->network_ ? options_->network_( Path ) : Remote( Path );
            }
            void batch( const Task& T, const Scan& Value, ScanResult Batch, bool Last, bool Import )
            {
                const auto RootKey = Key( Value.folder_.path_ );
                const auto Token = T->cancel_.get_token();
                if( Last && active_.value( RootKey ) == T )
                {
                    active_.remove( RootKey );
                    if( auto W = watches_.value( RootKey ) )
                        W->Arm( Batch.status_.indexed_, Batch.status_.offline_ );
                }
                auto Failure = Attempt( [&] {
                    Check( Token );
                    if( !T->failure_.isEmpty() )
                        throw T->failure_;
                    if( Value.preview_ || ( !Batch.status_.error_.isEmpty() && !Batch.status_.offline_ ) )
                        return;
                    auto& D = *store_.db_;
                    Transaction Tx( D );
                    const auto Before = One( D, "SELECT total_changes()" ).toLongLong();
                    Batch.editedVolumeId_ = Value.editedVolumeId_;
                    Merge( D, Batch, Token );
                    if( Last && Import && Batch.status_.error_.isEmpty() )
                        History( D, store_.paths_, Batch.epubHashes_, Token );
                    // 완료 시의 scans 기록 한 건은 목록을 바꾸지 않는다.
                    bool Dirty = One( D, "SELECT total_changes()" ).toLongLong() > Before + ( Last ? 1 : 0 );
                    auto Revision = Tx.Commit( Token, Dirty );
                    if( Dirty )
                        publish( Revision );
                } );
                if( !Failure.isEmpty() )
                    T->failure_ = Batch.status_.error_ = Failure;
                if( Last )
                    finish_( T, Batch.status_, Batch.status_.error_ );
            }
            void scan( const Task& T, Scan Value )
            {
                const auto RootKey = Key( Value.folder_.path_ );
                bool Import = false;
                if( !Value.preview_ )
                {
                    auto W = watches_.value( RootKey );
                    Require( bool( W ), "folder-unregistered" );
                    Value.folder_ = W->folder_;
                    if( auto Other = active_.value( RootKey ) )
                        Other->cancel_.request_stop();
                    Import =
                        !One( *store_.db_, "SELECT completedMs FROM scans WHERE folderKey=?", { RootKey } ).isValid();
                    active_[RootKey] = T;
                    W->due_ = 0;
                }
                auto Token = T->cancel_.get_token();
                ( remote( Value.folder_.path_ ) ? network_ : scans_ )
                    .Start( [Value, T, Token, Import, Gate = gate_, Progress = progress_, Options = options_,
                             Previous = Value.preview_ ? Known{} : store_.Previous(), Locations = store_.paths_] {
                        ScanResult Batch;
                        BatchReady Commit;
                        if( !Value.preview_ )
                            Commit = [Gate, T, Value]( ScanResult Part ) {
                                Gate->Post( [T, Value, Part = std::move( Part )]( Worker& W ) mutable {
                                    W.batch( T, Value, std::move( Part ), false, false );
                                } );
                            };
                        auto Error = Attempt( [&] {
                            Check( Token );
                            Batch = Discover(
                                Value.folder_, Locations, Previous, Token,
                                [&]( ScanStatus S ) {
                                    Batch.status_.indexed_ = S.indexed_;
                                    Progress( T, S );
                                },
                                Commit, Import, Options );
                        } );
                        if( !Error.isEmpty() )
                        {
                            Batch.status_.folder_ = Value.folder_.path_;
                            Batch.status_.error_ = Error;
                            Batch.status_.offline_ = Error == "folder-offline";
                        }
                        Gate->Post( [T, Value, Import, Batch = std::move( Batch )]( Worker& W ) mutable {
                            W.batch( T, Value, std::move( Batch ), true, Import );
                        } );
                    } );
            }
            bool change( const Task& T, const Change& Value )
            {
                const auto Token = T->cancel_.get_token();
                auto& D = *store_.db_;
                if( auto Export = std::get_if<ExportLibrary>( &Value ) )
                {
                    Transfer( D, Export->path_, false, Token );
                    return false;
                }
                if( auto Move = std::get_if<Relocate>( &Value ) )
                {
                    Rows R( D, "SELECT path,fileKey,fingerprint,bytes FROM volumes WHERE id=?", { Move->volumeId_ } );
                    Require( R.Next(), "volume-not-found" );
                    Entry Old;
                    Old.volume_.id_ = Move->volumeId_;
                    Old.volume_.path_ = R.Text( 0 );
                    Old.fileKey_ = R.Text( 1 );
                    Old.fingerprint_ = R.Text( 2 );
                    Old.volume_.bytes_ = R.Long( 3 );
                    ( Move->path_.isEmpty() || remote( Move->path_ ) ? network_ : scans_ )
                        .Start( [Gate = gate_, Old, Path = Move->path_, Settings = store_.settings_, Token, T] {
                            Entry Found;
                            auto Error = Attempt( [&] {
                                Check( Token );
                                Found = Locate( Old, Path, Settings, Token );
                            } );
                            Gate->Post( [Found, T, Error, Token]( Worker& W ) {
                                auto Failure = Attempt( [&] {
                                    Check( Token );
                                    Require( Error.isEmpty(), Error );
                                    Require( W.watches_.contains( Key( Found.volume_.folder_ ) ),
                                             "folder-unregistered" );
                                    ScanResult Batch;
                                    Batch.entries_ << Found;
                                    auto& DbRef = *W.store_.db_;
                                    Transaction Tx( DbRef );
                                    auto& ChangeValue = std::get<Change>( T->value_ );
                                    auto Works = Affected( DbRef, ChangeValue );
                                    Merge( DbRef, Batch, Token, true );
                                    Works.unite( Affected( DbRef, ChangeValue ) );
                                    W.publish( Tx.Commit( Token ), Works.values() );
                                } );
                                W.finish_( T, {}, Failure );
                            } );
                        } );
                    return true;
                }
                if( std::holds_alternative<ImportHistory>( Value ) )
                {
                    QStringList Files;
                    Rows R( D,
                            "SELECT path FROM volumes v WHERE verified=1 AND kind=? AND availability=? AND pathKey IS "
                            "NOT NULL "
                            "AND NOT EXISTS(SELECT 1 FROM reading r WHERE r.volumeId=v.id)",
                            { int( Kind::Epub ), int( Availability::Ready ) } );
                    while( R.Next() )
                        Files << R.Text( 0 );
                    network_.Start( [Gate = gate_, Locations = store_.paths_, Files, Token, T] {
                        EpubHashes Hashes;
                        auto Error = Attempt( [&] { Hashes = History( Locations, Files, Token ); } );
                        Gate->Post( [T, Token, Hashes, Error]( Worker& W ) {
                            auto Failure = Attempt( [&] {
                                Check( Token );
                                Require( Error.isEmpty(), Error );
                                Transaction Tx( *W.store_.db_ );
                                History( *W.store_.db_, W.store_.paths_, Hashes, Token );
                                W.publish( Tx.Commit( Token ) );
                            } );
                            W.finish_( T, {}, Failure );
                        } );
                    } );
                    return true;
                }
                if( std::holds_alternative<ClearCovers>( Value ) )
                    Cache( store_.paths_.coverDirectory_, true, Token );
                Transaction Tx( D );
                auto Works = Affected( D, Value );
                if( auto Import = std::get_if<ImportLibrary>( &Value ) )
                    Transfer( D, Import->path_, true, Token );
                else if( auto Reading = std::get_if<SetReading>( &Value ) )
                {
                    Require( !store_.paths_.privateReading_, "private-reading" );
                    SaveReading( D, *Reading, T->submitted_ );
                }
                else if( auto Readings = std::get_if<SetReadings>( &Value ) )
                {
                    Require( !store_.paths_.privateReading_, "private-reading" );
                    // 명시적인 되돌리기는 과거의 마지막 읽은 시각도 그대로 복구한다.
                    for( const auto& Item : Readings->items_ )
                    {
                        Check( Token );
                        SaveReading( D, Item, T->submitted_, true );
                    }
                }
                else if( !std::holds_alternative<ClearCovers>( Value ) )
                    Apply( D, Value, Token );
                Works.unite( Affected( D, Value ) );
                publish( Tx.Commit( Token ), Works.values() );
                return false;
            }
            Store store_;
            Reply finish_;
            Report progress_;
            std::function<void( quint64, QStringList )> changed_;
            QTimer* timer_ = nullptr;
            Hook options_;
            std::shared_ptr<Mailbox<Worker>> gate_ = std::make_shared<Mailbox<Worker>>( this );
            Lane scans_, network_, covers_, remoteCovers_;
            QHash<QString, std::shared_ptr<Watch>> watches_;
            QHash<QString, Task> active_;
            quint64 revision_ = 0;
            std::unique_ptr<Rows> versionQuery_;
            qint64 version_ = -1;
        };

        class Front final : public Library
        {
          public:
            Front( Paths Locations, QObject* Parent, Hook Options = {} ) : Library( Parent )
            {
                InitPdf();
                worker_ = new Worker(
                    std::move( Locations ),
                    [Gate = gate_]( Task T, Result Value, QString Error ) {
                        Gate->Post( [T, Value = std::move( Value ), Error]( Front& F ) {
                            if( T->coverGroup_.isEmpty() )
                                F.respond( T, Value, Error );
                            else if( !T->cancel_.stop_requested() )
                            {
                                const auto Ids = F.groups_.take( T->coverGroup_ );
                                for( auto Id : Ids )
                                    if( auto Item = F.pending_.value( Id ) )
                                        F.respond( Item, Value, Error );
                            }
                        } );
                    },
                    [Gate = gate_]( Task T, ScanStatus S ) {
                        Gate->Post( [T, S]( Front& F ) {
                            if( !T->cancel_.stop_requested() )
                                emit F.scanChanged( T->id_, S );
                        } );
                    },
                    [Gate = gate_]( quint64 Revision, QStringList Works ) {
                        Gate->Post( [Revision, Works]( Front& F ) { emit F.changed( Revision, Works ); } );
                    },
                    std::move( Options ) );
                worker_->moveToThread( queue_ );
                connect( queue_, &QThread::finished, worker_, &QObject::deleteLater );
                connect( queue_, &QThread::finished, queue_, &QObject::deleteLater );
                if( auto App = qobject_cast<QGuiApplication*>( QCoreApplication::instance() ) )
                    connect( App, &QGuiApplication::applicationStateChanged, worker_,
                             [W = worker_]( Qt::ApplicationState S ) {
                                 if( S == Qt::ApplicationActive )
                                     W->Poll();
                             } );
                queue_->start();
            }
            ~Front() override
            {
                closing_ = true;
                gate_->Close();
                for( const auto& T : std::as_const( pending_ ) )
                {
                    // 이 세 변경은 작업 큐에서 바로 커밋한다. 이미 제출한 쓰기는 뒤에 놓인 Shutdown까지 마친다.
                    const auto* C = std::get_if<Change>( &T->value_ );
                    if( C && ( std::holds_alternative<SetReading>( *C ) || std::holds_alternative<Rate>( *C ) ||
                               std::holds_alternative<EditMetadata>( *C ) ) )
                        continue;
                    T->cancel_.request_stop();
                }
                QMetaObject::invokeMethod( worker_, &Worker::Shutdown, Qt::QueuedConnection );
                queue_->wait( 800 );
            }
            RequestId Submit( Request Value ) override
            {
                if( closing_ )
                    return 0;
                auto T = std::make_shared<Job>();
                T->id_ = ++last_;
                T->value_ = std::move( Value );
                pending_[last_] = T;
                if( auto C = std::get_if<Cover>( &T->value_ ) )
                {
                    T->coverGroup_ = C->key_ + ":" + QString::number( C->pixels_.width() ) + "x" +
                                     QString::number( C->pixels_.height() );
                    auto& List = groups_[T->coverGroup_];
                    List << last_;
                    if( List.size() > 1 )
                    {
                        T->cancel_ = pending_.value( List.first() )->cancel_;
                        return last_;
                    }
                }
                QMetaObject::invokeMethod( worker_, [W = worker_, T] { W->Start( T ); }, Qt::QueuedConnection );
                return last_;
            }
            void Cancel( RequestId Id ) override
            {
                auto T = pending_.value( Id );
                if( !T )
                    return;
                if( T->coverGroup_.isEmpty() )
                    T->cancel_.request_stop();
                else
                {
                    auto& Members = groups_[T->coverGroup_];
                    Members.removeAll( Id );
                    if( Members.isEmpty() )
                    {
                        groups_.remove( T->coverGroup_ );
                        T->cancel_.request_stop();
                    }
                }
                pending_.remove( Id );
                QMetaObject::invokeMethod(
                    this, [this, Id] { emit finished( Id, "cancelled" ); }, Qt::QueuedConnection );
            }

          private:
            void respond( const Task& T, const Result& Value, QString Error )
            {
                auto Id = T->id_;
                if( Id && !pending_.remove( Id ) )
                    return;
                if( T->cancel_.stop_requested() )
                    Error = "cancelled";
                else if( auto Status = std::get_if<ScanStatus>( &Value ) )
                    emit scanChanged( Id, *Status );
                else if( Error.isEmpty() )
                {
                    if( auto W = std::get_if<Work>( &Value ) )
                        emit found( Id, *W );
                    if( auto L = std::get_if<Listing>( &Value ) )
                        emit listed( Id, *L );
                    if( auto I = std::get_if<QImage>( &Value ) )
                        emit coverReady( Id, std::get<Cover>( T->value_ ).key_, *I );
                    if( auto Bytes = std::get_if<qint64>( &Value ) )
                        emit cacheMeasured( Id, *Bytes );
                    if( auto Items = std::get_if<QList<FolderSuggestion>>( &Value ) )
                        emit suggested( Id, *Items );
                }
                if( Id )
                    emit finished( Id, Error );
            }
            QThread* queue_ = new QThread;
            std::shared_ptr<Mailbox<Front>> gate_ = std::make_shared<Mailbox<Front>>( this );
            Worker* worker_;
            bool closing_ = false;
            RequestId last_ = 0;
            QHash<RequestId, Task> pending_;
            QHash<QString, QList<RequestId>> groups_;
        };
    }
    Library* detail::CreateTestLibrary( Paths Locations, Hook Options )
    {
        return new Front( std::move( Locations ), nullptr, std::move( Options ) );
    }
    Library* CreateLibrary( Paths Locations, QObject* Parent )
    {
        return new Front( std::move( Locations ), Parent );
    }
}
