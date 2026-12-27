#include "stdafx.h"
#include "gitProvider.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitInternal.hpp"
#include "gitBatch.hpp"
#include "gitWindowsPath.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git
{
    namespace
    {
        using namespace hc::storage;
        using Stream = std::shared_ptr<IReadStream>;
        using Cursor = std::unique_ptr<IEntryCursor>;

        // 패널도 freshEnumerationMetadata_를 켜지만 읽을 수 없는 항목의 표시를 요청한다.
        // 작업 계획에서만 모든 날짜를 기다리고 Windows 대상 이름을 검사한다.
        bool planning( const OperationContext& Context )
        {
            return Context.freshEnumerationMetadata_ && !Context.allowUnavailableChildMetadata_;
        }

        // 복사기는 계획한 길이와 실제 길이를 대조한다. 변환을 다시 실행하지 않도록
        // 한 임시 파일에 결과를 모으고 읽을 때는 구간마다 독립적인 위치를 준다.
        struct FilterStore
        {
            QMutex lock_;
            QTemporaryFile file_;
            qint64 end_ = 0;
        };

        struct FilterRange { qint64 begin_, size_; };

        class FilterStream final : public SizedStream
        {
        public:
            FilterStream( std::shared_ptr<FilterStore> Store, FilterRange Range ) : store_( std::move( Store ) ), range_( Range ) {}
            qint64 Size() const override { return range_.size_; }
            bool CanSeek() const override { return true; }
            ReadAccess Access() const override { return ReadAccess::Materialized; }

            Task<Unit> Seek( std::uint64_t Offset, OperationContext Context ) override
            {
                if( auto Stop = stopped( Context ) ) return Ready<Unit>( *Stop );
                if( Offset > quint64( Size() ) ) return Ready<Unit>( failure( code::Failed, ErrorCategory::InvalidRequest ) );
                offset_ = Offset;
                return Ready<Unit>( Unit{} );
            }

            Task<ReadChunk> Read( std::size_t Max, OperationContext Context ) override
            {
                if( auto Stop = stopped( Context ) ) return Ready<ReadChunk>( *Stop );
                if( !Max || !Context.maxReadBytes_ ) return Ready<ReadChunk>( failure( code::Failed, ErrorCategory::InvalidRequest ) );
                const auto Count = std::min( { Max, Context.maxReadBytes_, std::size_t( Size() - offset_ ) } );
                ReadChunk Part;
                Part.bytes_.resize( Count );
                if( Count ) {
                    QMutexLocker Guard( &store_->lock_ );
                    auto& File = store_->file_;
                    if( !File.seek( range_.begin_ + offset_ ) || File.read( reinterpret_cast<char*>( Part.bytes_.data() ), Count ) != Count )
                        return Ready<ReadChunk>( failure() );
                }
                offset_ += Count;
                Part.eof_ = offset_ == Size();
                Context.Advance();
                return Ready<ReadChunk>( std::move( Part ) );
            }
        private:
            std::shared_ptr<FilterStore> store_;
            FilterRange range_;
            qint64 offset_ = 0;
        };

        class PageCursor final : public IEntryCursor
        {
        public:
            std::vector<EntrySnapshot> entries_;
            bool verified_ = false;

            Task<EntryPage> Next( std::size_t Count, OperationContext Context ) override
            {
                if( auto Stop = stopped( Context ) ) return Ready<EntryPage>( *Stop );
                EntryPage Page;
                const auto N = std::min( entries_.size() - next_, std::max<std::size_t>( 1, std::min( Count, Context.maxPageItems_ ) ) );
                Page.entries_.assign( std::make_move_iterator( entries_.begin() + next_ ),
                                      std::make_move_iterator( entries_.begin() + next_ + N ) );
                next_ += N;
                Page.end_ = next_ == entries_.size();
                Page.verifiedChildMetadata_ = verified_;
                return Ready<EntryPage>( std::move( Page ) );
            }
        private:
            std::size_t next_ = 0;
        };

        template<class T, class Function>
        Task<T> schedule( const OperationContext& Context, Function Work )
        {
            if( Context.workerRead_ || !QThread::isMainThread() ) return Ready<T>( Work() );
            return std::async( std::launch::async, std::move( Work ) );
        }

        const char* kind( TreeKind Kind )
        {
            switch( Kind ) {
            case TreeKind::Executable: return "executable";
            case TreeKind::Link: return "link";
            case TreeKind::Folder: return "folder";
            case TreeKind::Submodule: return "submodule";
            default: return "file";
            }
        }

        class Provider final : public IStorageProvider, public std::enable_shared_from_this<Provider>
        {
        public:
            Provider( std::shared_ptr<Repository> Repo, ObjectId Id, ProviderOptions Options )
                : repo_( std::move( Repo ) ), commit_( std::move( Id ) ), options_( std::move( Options ) ) {}

            ProviderId Id() const override { return { "git" }; }
            bool SupportsFreshEnumerationMetadata() const override { return true; }
            // 한 저장소의 배치 파이프는 직렬이고 읽어 낸 스트림은 각각 따로 탐색할 수 있다.
            bool SupportsParallelReads() const override { return false; }
            bool UsesOrderedReads() const override { return false; }
            ProviderCapabilities Capabilities() const override
            {
                return { ReadAccess::Materialized, BatchSupport::None, ProviderConcurrency::SerializedPerSession, CommitSemantics::ReadOnly };
            }

            Task<SupportDecision> Supports( Operation Request, OperationContext Context ) override
            {
                if( auto Stop = stopped( Context ) ) return Ready<SupportDecision>( *Stop );
                if( Request == Operation::Write ) return Ready<SupportDecision>( SupportDecision{ Availability::Unsupported, "read-only" } );
                return Ready<SupportDecision>( SupportDecision{ Availability::Supported } );
            }

            Task<Cursor> Enumerate( Locator At, OperationContext Context ) override
            {
                return schedule<Cursor>( Context, [Self = shared_from_this(), At = std::move( At ), Context] {
                    return Self->list( At, Context );
                } );
            }

            Task<EntrySnapshot> Resolve( Locator At, OperationContext Context ) override
            {
                return schedule<EntrySnapshot>( Context, [Self = shared_from_this(), At = std::move( At ), Context] {
                    return Self->resolve( At, nullptr, Context );
                } );
            }

            Task<EntrySnapshot> Stat( ResourceId Resource, OperationContext Context ) override
            {
                return schedule<EntrySnapshot>( Context, [Self = shared_from_this(), Resource = std::move( Resource ), Context] {
                    return Self->resolve( { LocatorKind::Plugin, Resource.key_ }, &Resource, Context );
                } );
            }

            Task<Stream> OpenRead( ResourceId Resource, OperationContext Context ) override
            {
                return schedule<Stream>( Context, [Self = shared_from_this(), Resource = std::move( Resource ), Context]() -> git::Result<Stream> {
                    const Locator At{ LocatorKind::Plugin, Resource.key_ };
                    auto Item = Self->resolve( At, &Resource, Context );
                    if( !Item.HasValue() ) return Item.Failure();
                    auto& Entry = Item.Value();
                    if( Entry.directory_ ) return failure( code::PathMissing, ErrorCategory::InvalidRequest );
                    if( Entry.hints_.at( "git.kind" ) == "submodule" ) return failure( code::Submodule, ErrorCategory::Unsupported );
                    if( Self->options_.filtered_ ) {
                        const auto Path = ParseLocation( At )->path_;
                        QMutexLocker Lock( &Self->lock_ );
                        const auto It = Self->filtered_.constFind( Path );
                        if( It == Self->filtered_.cend() ) return failure( code::PathMissing );
                        return Stream( std::make_shared<FilterStream>( Self->store_, It.value() ) );
                    }
                    return Self->repo_->OpenBlob( QByteArray::fromStdString( Entry.hints_.at( "git.id" ) ), Context );
                } );
            }

        private:
            bool accepts( const Location& At ) const
            {
                if( At.repository_ != repo_->Info().id_ || At.commit_ != commit_ ) return false;
                if( options_.only_.isEmpty() || At.path_.isEmpty() ) return true;
                for( const auto& Path : options_.only_ )
                    if( Path == At.path_ || Path.startsWith( At.path_ + '/' ) || At.path_.startsWith( Path + '/' ) ) return true;
                return false;
            }

            bool planned( RepoPath Path, bool Recursive ) const
            {
                if( !Recursive && direct_.contains( Path ) ) return true;
                for( ;; ) {
                    if( recursive_.contains( Path ) ) return true;
                    if( Path.isEmpty() ) return false;
                    Path.truncate( std::max<qsizetype>( 0, Path.lastIndexOf( '/' ) ) );
                }
            }

            git::Result<storage::Unit> prepare( const RepoPath& Folder, const RepoPath& Target, bool Recursive, const OperationContext& Context )
            {
                const bool Plan = planning( Context );
                bool NeedNames, NeedPlan;
                {
                    QMutexLocker Lock( &lock_ );
                    NeedNames = !checked_.contains( Folder );
                    NeedPlan = Plan && !planned( Target, Recursive );
                    if( !NeedNames && !NeedPlan ) return Unit{};
                }
                if( NeedPlan ) {
                    // 파일은 목록의 날짜를 재사용하고 폴더만 선택 범위 안에서 재귀로 읽는다.
                    if( Recursive ) {
                        auto Trees = repo_->PrepareTree( commit_, Context, Target );
                        if( !Trees.HasValue() ) return Trees.Failure();
                    }
                    if( options_.date_ == ProviderOptions::Date::LastChange ) {
                        auto Done = repo_->LastChanges( commit_, Target, Recursive, [&]( const QList<LastChange>& Items ) {
                            QMutexLocker Lock( &lock_ );
                            for( const auto& Item : Items ) dates_.insert( Item.path_, Item.date_.toMSecsSinceEpoch() );
                            return true;
                        }, Context );
                        if( !Done.HasValue() ) return Done.Failure();
                    }
                    QMutexLocker Lock( &lock_ );
                    ( Recursive ? recursive_ : direct_ ).insert( Target );
                }
                if( NeedNames ) {
                    auto Children = repo_->Tree( commit_, Folder, Context );
                    if( !Children.HasValue() ) return Children.Failure();
                    QHash<QString, QByteArray> Keys;
                    QHash<QByteArray, const char*> Errors;
                    const auto Prefix = Folder.isEmpty() ? QByteArray() : Folder + '/';
                    for( const auto& Item : std::as_const( Children.Value() ) ) {
                        const auto& Name = Item.name_;
                        const auto Key = DisplayPath( Name ).toCaseFolded();
                        if( !WindowsPath( Name ) )
                            Errors.insert( Prefix + Name, "windows-name-invalid" );
                        else if( Keys.contains( Key ) ) {
                            Errors.insert( Prefix + Name, "windows-name-collision" );
                            Errors.insert( Prefix + Keys.value( Key ), "windows-name-collision" );
                        } else Keys.insert( Key, Name );
                    }
                    QMutexLocker Lock( &lock_ );
                    invalid_.insert( Errors );
                    checked_.insert( Folder );
                }
                if( options_.date_ == ProviderOptions::Date::Commit ) {
                    auto Commit = repo_->Read( commit_, Context );
                    if( !Commit.HasValue() ) return Commit.Failure();
                    QMutexLocker Lock( &lock_ );
                    commitDate_ = Commit.Value().committed_.toMSecsSinceEpoch();
                }
                return Unit{};
            }

            git::Result<FilterRange> convert( const RepoPath& Path, const OperationContext& Context, FilterSession* Session )
            {
                if( Context.workload_.IsAutomatic() ) return failure( code::Failed, ErrorCategory::AccessDenied );
                {
                    QMutexLocker Lock( &lock_ );
                    const auto It = filtered_.constFind( Path );
                    if( It != filtered_.cend() ) return It.value();
                    if( !store_ ) store_ = std::make_shared<FilterStore>();
                }
                auto Converted = repo_->OpenFiltered( commit_, Path, Context, Session );
                if( !Converted.HasValue() ) return Converted.Failure();
                QMutexLocker Guard( &store_->lock_ );
                auto& File = store_->file_;
                if( ( !File.isOpen() && !File.open() ) || !File.seek( store_->end_ ) ) return failure();
                const auto Begin = store_->end_;
                auto Active = Context;
                Active.pauseRequested_ = {};
                for( ;; ) {
                    auto Part = Converted.Value()->Read( 65536, Active ).get();
                    if( !Part.HasValue() ) return Part.Failure();
                    const auto& Bytes = Part.Value().bytes_;
                    if( !Bytes.empty() && File.write( reinterpret_cast<const char*>( Bytes.data() ), Bytes.size() ) != Bytes.size() )
                        return failure();
                    if( Part.Value().eof_ ) break;
                }
                store_->end_ = File.pos();
                const FilterRange Range{ Begin, store_->end_ - Begin };
                QMutexLocker Lock( &lock_ );
                filtered_.insert( Path, Range );
                return Range;
            }

            git::Result<EntrySnapshot> snapshot( const Location& At, const TreeEntry& Item, const OperationContext& Context, FilterSession* Session = nullptr )
            {
                EntrySnapshot Entry;
                Entry.locator_ = ToLocator( At );
                const auto Kind = kind( Item.kind_ );
                Entry.id_ = { Id(), Entry.locator_.root_, IdentityScope::Persistent, ResourceRevision{
                    Item.id_.toStdString() + ":" + Kind + ( options_.filtered_ ? ":filtered" : "" ) } };
                Entry.name_ = At.path_.isEmpty() ? repo_->Info().name_.toStdString() : DisplayPath( Item.name_ ).toStdString();
                Entry.directory_ = Item.kind_ == TreeKind::Folder;
                Entry.attributes_ = Entry.directory_ ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
                Entry.size_ = std::max<qint64>( 0, Item.size_ );
                auto& Hints = Entry.hints_;
                Hints["rawName"] = Item.name_.toStdString();
                Hints["caseSensitive"] = "1";
                Hints["timePrecision"] = "s";
                Hints["git.kind"] = Kind;
                Hints["git.id"] = Item.id_.toStdString();
                if( Item.size_ < 0 && !Entry.directory_ ) Hints["git.sizeUnknown"] = "1";
                {
                    QMutexLocker Lock( &lock_ );
                    Entry.modifiedUtcMs_ = options_.date_ == ProviderOptions::Date::Now ? now_ :
                        options_.date_ == ProviderOptions::Date::Commit ? commitDate_ : dates_.value( At.path_ );
                    if( const auto Reason = !At.path_.isEmpty() && !WindowsPath( At.path_ ) ? "windows-name-invalid" : invalid_.value( At.path_ ) ) {
                        Hints["git.copyError"] = Reason;
                        Hints["nameUnrepresentable"] = "1";
                        // 목록에서는 항목별로 제외 사유를 넘긴다. 직접 지정한 원본은 압축 계획에서도 거부한다.
                        if( ( planning( Context ) && ( !Context.archivePlanning_ || !Session ) ) || Context.expectedWriteBytes_ )
                            return failure( Reason, ErrorCategory::InvalidRequest, DisplayPath( At.path_ ) );
                    }
                }
                if( options_.filtered_ && !Entry.directory_ && Item.kind_ != TreeKind::Submodule && !Hints.contains( "git.copyError" ) ) {
                    auto Range = convert( At.path_, Context, Session );
                    if( !Range.HasValue() ) return Range.Failure();
                    Entry.size_ = Range.Value().size_;
                    Hints.erase( "git.sizeUnknown" );
                }
                return Entry;
            }

            git::Result<EntrySnapshot> resolve( const Locator& Locator, const ResourceId* Expected, const OperationContext& Context )
            {
                auto At = ParseLocation( Locator );
                if( !At || !accepts( *At ) || ( Expected && Expected->providerId_ != Id() ) ) return failure( code::PathMissing );
                auto Value = repo_->Entry( commit_, At->path_, Context );
                if( !Value.HasValue() ) return Value.Failure();
                if( At->folder_ != ( Value.Value().kind_ == TreeKind::Folder ) ) return failure( code::PathMissing );
                auto Parent = ParentOf( *At );
                const auto Folder = Parent ? Parent->path_ : RepoPath();
                const auto Prep = prepare( Folder, At->folder_ ? At->path_ : Folder, At->folder_, Context );
                if( !Prep.HasValue() ) return Prep.Failure();
                auto Result = snapshot( *At, Value.Value(), Context );
                if( Result.HasValue() && Expected && Expected->revision_ && Expected->revision_ != Result.Value().id_.revision_ )
                    return failure( code::Failed, ErrorCategory::StaleRevision );
                return Result;
            }

            git::Result<Cursor> list( const Locator& Folder, const OperationContext& Context )
            {
                auto At = ParseLocation( Folder );
                if( !At || !At->folder_ || !accepts( *At ) ) return failure( code::PathMissing );
                const auto Prep = prepare( At->path_, At->path_, true, Context );
                if( !Prep.HasValue() ) return Prep.Failure();
                auto Items = repo_->Tree( commit_, At->path_, Context );
                if( !Items.HasValue() ) return Items.Failure();
                auto Page = std::make_unique<PageCursor>();
                Page->verified_ = planning( Context );
                FilterSession Filters;
                Page->entries_.reserve( Items.Value().size() );
                for( const auto& Item : std::as_const( Items.Value() ) ) {
                    if( auto Stop = stopped( Context ) ) return *Stop;
                    auto Child = ChildOf( *At, Item.name_, Item.kind_ == TreeKind::Folder );
                    if( !accepts( Child ) ) continue;
                    if( Page->entries_.size() >= Context.EnumerationLimit() ) return failure( code::Failed, ErrorCategory::BudgetExceeded );
                    auto Entry = snapshot( Child, Item, Context, &Filters );
                    if( !Entry.HasValue() ) return Entry.Failure();
                    Page->entries_.push_back( std::move( Entry.Value() ) );
                }
                return Cursor( std::move( Page ) );
            }

            std::shared_ptr<Repository> repo_;
            ObjectId commit_;
            ProviderOptions options_;
            QMutex lock_;
            QHash<RepoPath, const char*> invalid_;
            QSet<RepoPath> checked_;
            QSet<RepoPath> direct_, recursive_;
            QHash<RepoPath, qint64> dates_;
            QHash<RepoPath, FilterRange> filtered_;
            std::shared_ptr<FilterStore> store_;
            qint64 now_ = QDateTime::currentMSecsSinceEpoch(), commitDate_ = 0;
        };
    }

    std::shared_ptr<storage::IStorageProvider> MakeProvider( std::shared_ptr<Repository> Repo, const ObjectId& Id, ProviderOptions Options )
    {
        if( !Repo ) return {};
        return std::make_shared<Provider>( std::move( Repo ), Id, std::move( Options ) );
    }
}
