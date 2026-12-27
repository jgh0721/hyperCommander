#include "stdafx.h"
#include "refWatcher.hpp"

/// 모듈

/// UIs
#include "gitParts.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QPointer>
#include <QTimer>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
    namespace
    {
        std::wstring native( const QString& Path )
        {
            auto Text = QDir::toNativeSeparators( QDir::cleanPath( Path ) );
            if( Text.startsWith( QStringLiteral( "\\\\?\\" ) ) ) return Text.toStdWString();
            return ( Text.startsWith( QStringLiteral( "\\\\" ) ) ? QStringLiteral( "\\\\?\\UNC" ) + Text.mid( 1 ) : QStringLiteral( "\\\\?\\" ) + Text ).toStdWString();
        }

        void note( QCryptographicHash& Hash, const WIN32_FIND_DATAW& Found )
        {
            Hash.addData( QByteArrayView( reinterpret_cast<const char*>( Found.cFileName ), qsizetype( wcslen( Found.cFileName ) * sizeof( wchar_t ) ) ) );
            Hash.addData( QByteArrayView( reinterpret_cast<const char*>( &Found.ftLastWriteTime ), sizeof( FILETIME ) ) );
            Hash.addData( QByteArrayView( reinterpret_cast<const char*>( &Found.nFileSizeLow ), sizeof( DWORD ) ) );
        }

        QByteArray current( const QString& GitDirectory )
        {
            QFile File( GitDirectory + QStringLiteral( "/HEAD" ) );
            if( !File.open( QIODevice::ReadOnly ) ) return {};
            const auto Text = File.read( 4096 ).trimmed();
            // 밖으로 나가는 이름은 git도 받지 않는다.
            return Text.startsWith( "ref: refs/" ) && !Text.contains( ".." ) ? Text.mid( 5 ) : QByteArray();
        }

        std::atomic_int Started = 0;

        void file( QCryptographicHash& Hash, const std::wstring& Path )
        {
            WIN32_FIND_DATAW Found;
            const auto Handle = FindFirstFileExW( Path.c_str(), FindExInfoBasic, &Found, FindExSearchNameMatch, nullptr, 0 );
            if( Handle == INVALID_HANDLE_VALUE ) { Hash.addData( "-" ); return; }
            FindClose( Handle ); note( Hash, Found );
        }

    }

    /// 저장소 하나의 확인. 보고 있는 탭들이 나눠 쓰고, 마지막 탭이 떠나면 사라진다.
    class RefWatch final : public QObject
    {
    public:
        static std::shared_ptr<RefWatch> Of( const RepositoryInfo& Info )
        {
            static QHash<QString, std::weak_ptr<RefWatch>> Known;
            const auto Common = Info.commonDirectory_.isEmpty() ? Info.gitDirectory_ : Info.commonDirectory_;
            const auto Key = ( Info.gitDirectory_ + '\n' + Common ).toCaseFolded();
            if( auto Held = Known.value( Key ).lock() ) return Held;
            Known.removeIf( []( const auto& Item ) { return Item.value().expired(); } );
            // 마지막 탭은 확인의 답을 받는 도중에 떠날 수 있다. 그 답을 보내고 있는 자신을 그 자리에서 지우지 않는다.
            std::shared_ptr<RefWatch> Made( new RefWatch( Info.gitDirectory_, Common ), []( RefWatch* Watch ) { Watch->timer_.stop(); Watch->work_->Cancel(); Watch->deleteLater(); } );
            Known.insert( Key, Made );
            return Made;
        }

        void Join( RefWatcher* Member ) { members_.append( Member ); Refresh(); }
        void Leave( RefWatcher* Member ) { members_.removeIf( [Member]( const auto& Item ) { return !Item || Item == Member; } ); Refresh(); }

        void Refresh()
        {
            const bool Active = std::ranges::any_of( members_, []( const auto& Item ) { return Item && Item->active_; } );
            const bool Fresh = std::ranges::any_of( members_, []( const auto& Item ) { return Item && !Item->seen_; } );
            if( Active ) { if( !timer_.isActive() ) timer_.start(); } else timer_.stop();
            // 볼 탭이 없으면 하던 확인도 그만둔다. 처음 모습을 기다리는 탭이 있으면 그것까지는 읽는다.
            if( Active || Fresh ) Check(); else work_->Cancel();
        }

        void Check()
        {
            if( work_->Running() ) return;
            ++Started;
            struct Seen { std::optional<RefPrint> print_; std::shared_ptr<RefScan> scan_; };
            // 취소된 확인의 자리는 버려지고 다음에는 처음부터 본다.
            work_->Run( [Git = git_, Common = common_, Scan = std::exchange( scan_, nullptr )]( const OperationContext& Context ) mutable {
                if( !Scan ) Scan = std::make_shared<RefScan>();
                auto Print = RefWatcher::Read( Git, Common, *Scan, Context );
                return Seen{ std::move( Print ), std::move( Scan ) };
            }, [this]( const Seen& Got ) {
                const auto& Now = Got.print_;
                if( !Now ) return;
                scan_ = Got.scan_;
                timer_.setInterval( Now->remote_ ? 15000 : 2000 );       // 네트워크 저장소는 덜 자주 본다
                for( const auto& Member : QList( members_ ) ) if( Member ) Member->take( *Now );
            }, std::chrono::seconds( 10 ) );
        }

    private:
        RefWatch( const QString& Git, const QString& Common ) : git_( Git ), common_( Common ), work_( new Latest( this ) )
        {
            timer_.setInterval( 2000 );
            connect( &timer_, &QTimer::timeout, this, [this] { Check(); } );
        }
        QString             git_, common_;
        std::shared_ptr<RefScan> scan_;
        QTimer              timer_;
        Latest*             work_;
        QList<QPointer<RefWatcher>> members_;
    };

    RefWatcher::RefWatcher( QObject* Parent ) : QObject( Parent ) {}
    RefWatcher::~RefWatcher() { Stop(); }

    void RefWatcher::Start( const RepositoryInfo& Info )
    {
        Stop();
        watch_ = RefWatch::Of( Info ); watch_->Join( this );
    }

    void RefWatcher::Stop()
    {
        seen_.reset();
        if( const auto Held = std::exchange( watch_, nullptr ) ) Held->Leave( this );
    }

    void RefWatcher::SetActive( const bool Active )
    {
        if( std::exchange( active_, Active ) != Active && watch_ ) watch_->Refresh();
    }

    void RefWatcher::take( const RefPrint& Now )
    {
        // 가려진 탭은 본 것으로 치지 않는다. 다시 보일 때 마지막으로 본 모습과 견주어 한 번에 따라잡는다.
        if( seen_ && !active_ ) return;
        auto Next = Now;
        if( seen_ && Next.rest_.isEmpty() ) Next.rest_ = seen_->rest_;      // 다 보지 못한 것은 바뀐 것이 아니다
        const auto Before = std::exchange( seen_, Next );
        if( Before && ( Before->head_ != Next.head_ || ( !Before->rest_.isEmpty() && Before->rest_ != Next.rest_ ) ) ) emit sigChanged();
    }

    int RefWatcher::Checks() { return Started; }

    std::optional<RefPrint> RefWatcher::Read( const QString& GitDirectory, const QString& CommonDirectory, RefScan& Scan, const OperationContext& Context )
    {
        if( Context.stopToken_.stop_requested() ) return {};
        RefPrint Result;
        const auto Git = native( GitDirectory ), Common = native( CommonDirectory );
        const auto Drive = Common.substr( 4, 3 );
        Result.remote_ = Drive.starts_with( L"UNC" ) || GetDriveTypeW( Drive.c_str() ) == DRIVE_REMOTE;
        {
            QCryptographicHash Hash( QCryptographicHash::Md5 );
            const auto Branch = current( GitDirectory );
            // logs\HEAD 는 HEAD가 가리키는 브랜치가 앞으로 가기만 해도 자란다. 기록을 끈 저장소도 있으므로 브랜치 파일도 본다.
            Hash.addData( Branch ); file( Hash, Git + L"\\HEAD" ); file( Hash, Git + L"\\logs\\HEAD" );
            if( !Branch.isEmpty() ) file( Hash, Common + L"\\" + QDir::toNativeSeparators( QString::fromUtf8( Branch ) ).toStdWString() );
            file( Hash, Common + L"\\packed-refs" ); file( Hash, Common + L"\\reftable\\tables.list" ); file( Hash, Git + L"\\reftable\\tables.list" );
            Result.head_ = Hash.result();
        }
        // 얕은 폴더부터 본다. 한도나 기한에 닿으면 자리를 남기고 돌아가 다음 확인이 이어서 보고, 끝까지 본 때에만 결과를 적는다. 늘 앞부분만 보면 뒤쪽 참조의 변화를 영영 모른다.
        auto& Folders = Scan.folders_;
        if( Folders.empty() ) Folders.push_back( Common + L"\\refs" );
        auto Deadline = Context.deadline_;
        for( ; Scan.at_ < Folders.size(); ++Scan.at_, Scan.seen_ = 0 ) {
            if( Context.stopToken_.stop_requested() ) return {};
            const auto Path = Folders[ Scan.at_ ];
            WIN32_FIND_DATAW Found;
            const auto Handle = FindFirstFileExW( ( Path + L"\\*" ).c_str(), FindExInfoBasic, &Found, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH );
            if( Handle == INVALID_HANDLE_VALUE ) continue;
            const auto Close = qScopeGuard( [Handle] { FindClose( Handle ); } );
            int Skip = Scan.seen_; const auto Since = std::chrono::steady_clock::now();
            do {
                const std::wstring_view Name( Found.cFileName );
                if( Name == L"." || Name == L".." ) continue;
                if( Context.stopToken_.stop_requested() ) return {};
                // 이미 본 것을 지나치는 시간은 기한에서 뺀다. 그러지 않으면 느린 큰 폴더에서는 같은 자리까지만 되풀이한다.
                if( Skip > 0 ) { if( !--Skip ) Deadline += std::chrono::steady_clock::now() - Since; continue; }
                if( Result.entries_ >= Limit || std::chrono::steady_clock::now() > Deadline ) return Result;
                note( Scan.hash_, Found ); ++Scan.seen_; ++Result.entries_;
                if( Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY && !( Found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ) ) Folders.push_back( Path + L"\\" + Found.cFileName );
            } while( FindNextFileW( Handle, &Found ) );
        }
        Result.rest_ = Scan.hash_.result(); Scan = RefScan();
        return Result;
    }
}
