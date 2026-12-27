#include "stdafx.h"
#include "gitRegistry.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/settings/unifiedConfig.hpp"
#include "commonLibs/Qt/sha256.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

#include <QApplicationStatic>
#include <condition_variable>
#include <QDeadlineTimer>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git
{
    namespace
    {
        bool samePath( const QString& Left, const QString& Right )
        {
            return QDir::cleanPath( Left ).compare( QDir::cleanPath( Right ), Qt::CaseInsensitive ) == 0;
        }

        struct Snapshot
        {
            QJsonObject data_;
            bool unreadable_ = false, malformed_ = false;
        };

        // 짧은 쓰기의 연속에서도 한 프로세스가 거듭 선점하지 않게 Windows 대기열에 선다.
        // 다른 세션·기존 버전과는 파일 잠금을 공유한다. 종료 신호는 대기열에서 빠지지 않고 함께 기다린다.
        class RegistryGuard final
        {
        public:
            RegistryGuard( const QString& File, HANDLE Shutdown, DWORD WaitMs = 5000 )
            {
                const auto Key = QString::fromLatin1( crypto::Sha256::Hash( File.toCaseFolded().toUtf8() ).toHex() );
                const auto Name = ( "Local\\HC-Git-" + Key ).toStdWString();
                mutex_ = CreateMutexW( nullptr, FALSE, Name.c_str() );
                if( !mutex_ ) return;
                HANDLE Events[]{ mutex_, Shutdown };
                const auto Wait = WaitForMultipleObjects( Shutdown ? 2 : 1, Events, FALSE, WaitMs );
                acquired_ = Wait == WAIT_OBJECT_0 || Wait == WAIT_ABANDONED_0;
            }
            ~RegistryGuard() { Unlock(); }
            bool Ready() const { return !mutex_ || acquired_; }
            void Unlock()
            {
                if( acquired_ ) ReleaseMutex( mutex_ );
                acquired_ = false;
                if( mutex_ ) CloseHandle( std::exchange( mutex_, nullptr ) );
            }
        private:
            HANDLE mutex_ = nullptr;
            bool acquired_ = false;
        };

        Snapshot readSnapshot( const QString& File, QDeadlineTimer Deadline = QDeadlineTimer( QDeadlineTimer::Forever ) )
        {
            // 다른 프로세스의 교체 도중 공유 위반은 파일 손상과 구별한다.
            const auto Native = QDir::toNativeSeparators( File ).toStdWString();
            for( int Waited = 0; ; Waited += 10 ) {
                // QFile의 기본 읽기 공유는 교체를 막는다. 열린 핸들은 교체 전의 한 버전만 읽는다.
                HANDLE Input = CreateFileW( Native.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
                if( Input == INVALID_HANDLE_VALUE ) {
                    if( GetLastError() == ERROR_FILE_NOT_FOUND && Waited >= 20 ) return {};
                } else {
                    auto Close = qScopeGuard( [&] { CloseHandle( Input ); } );
                    LARGE_INTEGER Size{};
                    if( GetFileSizeEx( Input, &Size ) && Size.QuadPart >= 0 && Size.QuadPart <= std::numeric_limits<int>::max() ) {
                        QByteArray Bytes( Size.QuadPart, Qt::Uninitialized );
                        DWORD Count = 0;
                        if( ReadFile( Input, Bytes.data(), DWORD( Bytes.size() ), &Count, nullptr ) && Count == Bytes.size() ) {
                            const auto Data = QJsonDocument::fromJson( Bytes ).object();
                            if( Data["repositories"].isArray() && Data["trusted"].isArray() ) return { Data };
                            if( Waited >= 20 ) return { {}, false, true };
                        }
                    }
                }
                if( Waited >= settings::SaveWaitMs || Deadline.hasExpired() ) return { {}, true };
                QThread::msleep( 10 );
            }
        }

        Snapshot load( const QString& File, HANDLE Shutdown )
        {
            // 교체 중 열린 파일의 크기 조회도 실패할 수 있으므로 읽기와 교체의 구간을 분리한다.
            RegistryGuard Guard( File, Shutdown );
            if( !Guard.Ready() ) return { {}, true };
            return readSnapshot( File );
        }

        QDateTime date( const QJsonObject& Object )
        {
            return QDateTime::fromString( Object["time"].toString(), Qt::ISODateWithMs );
        }

        QString now() { return QDateTime::currentDateTimeUtc().toString( Qt::ISODateWithMs ); }

        int position( const QJsonArray& Items, const QString& Id )
        {
            for( int I = 0; I < Items.size(); ++I )
                if( Items[I].toObject()["id"].toString() == Id ) return I;
            return -1;
        }
    }

    // 앱보다 오래 남은 감시자가 종료 도중 이미 사라진 설정 폴더에 접근하지 않게 한다.
    Q_APPLICATION_STATIC( RepositoryRegistry, SharedRegistry, hc::defaults::GitRepositoriesFile( hc::settings::Paths().directory_ ) )

    RepositoryRegistry& RepositoryRegistry::Shared()
    {
        auto& Instance = *SharedRegistry;
        if( Instance.thread() == QThread::currentThread() && Instance.thread() != qApp->thread() )
            Instance.moveToThread( qApp->thread() );
        return Instance;
    }

    struct RepositoryRegistry::State
    {
        using Edit = std::function<void( QJsonArray&, QJsonArray& )>;
        std::mutex lock_;
        std::timed_mutex io_;
        std::condition_variable ready_;
        QList<Edit> notes_;
        bool refresh_ = true, loaded_ = false;
        std::atomic_bool closing_ = false;
        HANDLE shutdown_ = CreateEventW( nullptr, TRUE, FALSE, nullptr );
        std::jthread worker_;

        ~State() { if( shutdown_ ) CloseHandle( shutdown_ ); }
    };

    RepositoryRegistry::~RepositoryRegistry()
    {
        {
            std::lock_guard Guard( state_->lock_ );
            state_->closing_ = true;
            if( state_->shutdown_ ) SetEvent( state_->shutdown_ );
        }
        state_->ready_.notify_all();
        state_->worker_.join();
    }

    RepositoryRegistry::RepositoryRegistry( const QString& File, QObject* Parent )
        : QObject( Parent ), file_( QFileInfo( File ).absoluteFilePath() ), state_( std::make_shared<State>() )
    {
        // 파일 감시가 교체 직후 파일을 다시 열면 다음 저장의 이름 변경이 막힌다.
        // 이 등록부는 항상 원자적으로 교체하므로 폴더의 이름 변경 알림만 받는다.
        QDir().mkpath( QFileInfo( file_ ).absolutePath() );
        auto* Watcher = new QFileSystemWatcher( this );
        auto Refresh = [this] {
            std::lock_guard Guard( state_->lock_ );
            state_->refresh_ = true;
            state_->ready_.notify_all();
        };
        Watcher->addPath( QFileInfo( file_ ).absolutePath() );
        connect( Watcher, &QFileSystemWatcher::directoryChanged, this, Refresh );
        Refresh();

        // 파일 감시 신호가 겹치면 한 번만 다시 읽는다. 열기 기록은 접수 순서를 보존해 묶어서 쓴다.
        state_->worker_ = std::jthread( [this] {
            auto& S = *state_;
            using Clock = std::chrono::steady_clock;
            Clock::time_point ReadAt{}, WriteAt{};
            qsizetype Count = 0;
            int Failures = 0;
            std::unique_lock Guard( S.lock_ );
            for( ;; ) {
                const auto Now = Clock::now();
                if( S.closing_ && S.notes_.isEmpty() ) return;
                if( !S.notes_.isEmpty() && ( S.closing_ || Now >= WriteAt ) ) {
                    // 재시도하는 동안 접수한 기록까지 함께 버리지 않는다.
                    if( !Count || S.closing_ ) Count = S.notes_.size();
                    const auto Pending = S.notes_.first( Count );
                    Guard.unlock();
                    const bool Saved = update( [&]( QJsonArray& Items, QJsonArray& Trust ) {
                        for( const auto& Apply : Pending ) Apply( Items, Trust );
                    }, Write::Note );
                    Guard.lock();
                    if( !Saved && !S.closing_ && ++Failures < 4 ) {
                        WriteAt = Clock::now() + std::chrono::milliseconds( 100 << ( Failures - 1 ) );
                        continue;
                    }
                    S.notes_.remove( 0, Count );
                    Count = Failures = 0;
                    if( !Saved ) QMetaObject::invokeMethod( this, [this] { emit sigChanged(); }, Qt::QueuedConnection );
                    if( S.closing_ && !Saved ) return;
                    continue;
                }
                if( !S.refresh_ || Now < ReadAt ) {
                    const auto Wake = std::min( S.refresh_ ? ReadAt : Clock::time_point::max(),
                                                S.notes_.isEmpty() ? Clock::time_point::max() : WriteAt );
                    if( Wake == Clock::time_point::max() ) S.ready_.wait( Guard );
                    else S.ready_.wait_until( Guard, Wake );
                    continue;
                }
                S.refresh_ = false;
                Guard.unlock();
                {
                    std::lock_guard Io( S.io_ );
                    auto Data = load( file_, S.shutdown_ );
                    Guard.lock();
                    if( Data.unreadable_ ) {
                        S.refresh_ = true;
                        ReadAt = Clock::now() + std::chrono::milliseconds( 200 );
                        continue;
                    }
                    S.loaded_ = true;
                    S.ready_.notify_all();
                    if( Data.data_ != seen_ ) {
                        seen_ = std::move( Data.data_ );
                        QMetaObject::invokeMethod( this, [this] { emit sigChanged(); }, Qt::QueuedConnection );
                    }
                }
            }
        } );
    }

    bool RepositoryRegistry::update( const std::function<void( QJsonArray&, QJsonArray& )>& Edit, Write Mode )
    {
        // 화면의 세 잠금과 읽기에 하나의 기한을 쓰고 원자적 교체의 재시도 시간은 남겨 둔다.
        const bool Normal = Mode == Write::Normal;
        QDeadlineTimer Deadline( Normal ? 5000 : Mode == Write::Interactive ? 500 : 120 );
        std::unique_lock Io( state_->io_, std::defer_lock );
        if( !Io.try_lock_for( std::chrono::milliseconds( Deadline.remainingTime() ) ) ) return false;
        RegistryGuard Queue( file_, state_->shutdown_, DWORD( Deadline.remainingTime() ) );
        if( !Queue.Ready() ) return false;
        QLockFile Lock( file_ + ".lock" );
        while( !Lock.tryLock( 0 ) ) {
            if( state_->closing_ || Deadline.hasExpired() ) return false;
            QThread::msleep( 20 );
        }
        auto Loaded = readSnapshot( file_, Deadline );
        if( Loaded.unreadable_ || Deadline.hasExpired() ) return false;
        auto& Data = Loaded.data_;
        if( Loaded.malformed_ ) {
            if( !QFile::rename( file_, file_ + ".broken-" + QUuid::createUuid().toString( QUuid::Id128 ) ) ) return false;
            Data = {};
        }
        auto Repos = Data["repositories"].toArray();
        auto Trust = Data["trusted"].toArray();
        Edit( Repos, Trust );
        Data["version"] = 1;
        Data["repositories"] = Repos;
        Data["trusted"] = Trust;
        // 설정 도우미는 교체 실패를 재시도한다. 임시 파일을 여는 단계의 공유 위반도
        // 같은 잠금 안에서 재시도하되 종료할 때에는 대기를 늘리지 않는다.
        const auto Bytes = QJsonDocument( Data ).toJson();
        QDeadlineTimer Save( 1500 );
        while( !settings::WriteAtomically( file_, Bytes ) ) {
            if( !Normal || state_->closing_ || Save.hasExpired() ) return false;
            QThread::msleep( 30 );
        }
        Lock.unlock();
        Queue.Unlock();
        {
            std::lock_guard Guard( state_->lock_ );
            seen_ = std::move( Data );
            state_->loaded_ = true;
            state_->ready_.notify_all();
        }
        Io.unlock();
        QMetaObject::invokeMethod( this, [this] { emit sigChanged(); }, Qt::QueuedConnection );
        return true;
    }

    QList<KnownRepository> RepositoryRegistry::Repositories() const
    {
        QJsonArray Records, Unused;
        QList<State::Edit> Pending;
        {
            std::unique_lock Guard( state_->lock_ );
            if( !QThread::isMainThread() )
                state_->ready_.wait_for( Guard, std::chrono::seconds( 6 ), [&] { return state_->loaded_ || state_->closing_; } );
            Records = seen_.value( "repositories" ).toArray();
            Pending = state_->notes_;
        }
        for( const auto& Apply : Pending ) Apply( Records, Unused );
        QList<KnownRepository> Items;
        for( const auto& Value : std::as_const( Records ) ) {
            const auto R = Value.toObject();
            KnownRepository Repo{ R["id"].toString(), R["path"].toString(), R["common"].toString(), R["name"].toString(), date( R ) };
            for( const auto& Item : R["commits"].toArray() ) {
                const auto C = Item.toObject();
                Repo.commits_.append( RecentCommit{ C["id"].toString().toLatin1(), C["label"].toString(),
                    QByteArray::fromBase64( C["ref"].toString().toLatin1() ), date( C ) } );
            }
            Items.append( std::move( Repo ) );
        }
        return Items;
    }

    std::optional<KnownRepository> RepositoryRegistry::Find( const QString& Id ) const
    {
        for( const auto& Repo : Repositories() ) if( Repo.id_ == Id ) return Repo;
        return {};
    }

    QString RepositoryRegistry::Register( const QString& Path, const QString& Common, const QString& Name )
    {
        QString Id;
        const bool Saved = update( [&]( QJsonArray& Items, QJsonArray& ) {
            QJsonObject Repo;
            for( int I = 0; I < Items.size(); ++I ) {
                const auto Item = Items[I].toObject();
                if( samePath( Path, Item["path"].toString() ) && samePath( Common, Item["common"].toString() ) ) {
                    Repo = Items.takeAt( I ).toObject();
                    break;
                }
            }
            Id = Repo["id"].toString();
            if( QUuid( Id ).isNull() ) Id = QUuid::createUuid().toString( QUuid::WithoutBraces );
            Repo["id"] = Id;
            Repo["path"] = Path;
            Repo["common"] = Common;
            Repo["name"] = Name;
            Repo["time"] = now();
            Items.prepend( Repo );
        } );
        return Saved ? Id : QString();
    }

    bool RepositoryRegistry::NoteOpened( const QString& Id, const RecentCommit& Commit )
    {
        const auto Time = Commit.opened_.isValid() ? Commit.opened_.toUTC().toString( Qt::ISODateWithMs ) : now();
        std::lock_guard Guard( state_->lock_ );
        if( state_->closing_ ) return false;
        state_->notes_.append( [Id, Commit, Time]( QJsonArray& Items, QJsonArray& ) {
            const auto Index = position( Items, Id );
            if( Index < 0 ) return;
            auto Repo = Items.takeAt( Index ).toObject();
            auto List = Repo["commits"].toArray();
            const auto Key = QString::fromLatin1( Commit.commit_ );
            if( const int Old = position( List, Key ); Old >= 0 ) List.removeAt( Old );
            List.prepend( QJsonObject{ { "id", Key }, { "label", Commit.label_ },
                { "ref", QString::fromLatin1( Commit.ref_.toBase64() ) }, { "time", Time } } );
            while( List.size() > 20 ) List.removeLast();
            Repo["commits"] = List;
            Repo["time"] = Time;
            Items.prepend( Repo );
        } );
        state_->ready_.notify_all();
        return true;
    }

    std::optional<RecentCommit> RepositoryRegistry::Opened( const QString& Id, const ObjectId& Commit ) const
    {
        if( const auto Repo = Find( Id ) )
            for( const auto& Item : Repo->commits_ ) if( Item.commit_ == Commit ) return Item;
        return {};
    }

    bool RepositoryRegistry::Move( const QString& Id, const QString& Path, const QString& Common )
    {
        bool Found = false;
        return update( [&]( QJsonArray& Items, QJsonArray& ) {
            const auto Index = position( Items, Id );
            if( Index < 0 ) return;
            auto Repo = Items[Index].toObject();
            Repo["path"] = Path;
            Repo["common"] = Common;
            Repo["name"] = QFileInfo( Path ).fileName();
            Items[Index] = Repo;
            Found = true;
        } ) && Found;
    }

    bool RepositoryRegistry::Forget( const QString& Id )
    {
        return update( [&]( QJsonArray& Items, QJsonArray& ) {
            if( const auto I = position( Items, Id ); I >= 0 ) Items.removeAt( I );
        }, Write::Interactive );
    }

    QList<TrustedPath> RepositoryRegistry::Trusted( bool* Ok ) const
    {
        const auto Read = load( file_, state_->shutdown_ );
        // 처음 쓰는 PC에는 파일이 없으므로 정상적인 빈 목록이다.
        if( Ok ) *Ok = !Read.unreadable_ && !Read.malformed_;
        QList<TrustedPath> Items;
        for( const auto& Value : Read.data_["trusted"].toArray() ) {
            const auto Item = Value.toObject();
            Items.append( TrustedPath{ Item["path"].toString(), date( Item ) } );
        }
        return Items;
    }

    bool RepositoryRegistry::IsTrusted( const QString& Path ) const
    {
        for( const auto& Item : Trusted() ) if( samePath( Path, Item.path_ ) ) return true;
        return false;
    }

    bool RepositoryRegistry::Trust( const QString& Path )
    {
        if( !QDir::isAbsolutePath( Path ) || Path.contains( '*' ) ) return false;
        return update( [&]( QJsonArray&, QJsonArray& Items ) {
            for( const auto& Item : std::as_const( Items ) )
                if( samePath( Path, Item.toObject()["path"].toString() ) ) return;
            Items.prepend( QJsonObject{ { "path", QDir::cleanPath( Path ) }, { "time", now() } } );
        }, Write::Interactive );
    }

    bool RepositoryRegistry::Distrust( const QString& Path )
    {
        return update( [&]( QJsonArray&, QJsonArray& Items ) {
            for( int I = Items.size() - 1; I >= 0; --I )
                if( samePath( Path, Items[I].toObject()["path"].toString() ) ) Items.removeAt( I );
        }, Write::Interactive );
    }
}
