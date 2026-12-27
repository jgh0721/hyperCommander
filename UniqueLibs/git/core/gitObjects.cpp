#include "stdafx.h"
#include "gitRepository.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitState.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git
{
    namespace
    {
        TreeKind type( const QByteArray& Mode )
        {
            if( Mode == "040000" ) return TreeKind::Folder;
            if( Mode == "160000" ) return TreeKind::Submodule;
            if( Mode == "120000" ) return TreeKind::Link;
            if( Mode == "100755" ) return TreeKind::Executable;
            return TreeKind::File;
        }

        using Trees = QHash<QByteArray, TreeData>;

        Result<Trees> parseTrees( const QByteArray& Bytes, const QByteArray& Root, const OperationContext& Context )
        {
            Trees Result;
            Result[Root];
            const auto Prefix = Root.endsWith( '/' ) ? Root : Root + '/';
            qsizetype Begin = 0;
            int Count = 0;
            while( Begin < Bytes.size() ) {
                if( !( Count++ % 512 ) ) if( auto Stop = stopped( Context ) ) return *Stop;
                const auto Tab = Bytes.indexOf( '\t', Begin );
                const auto End = Bytes.indexOf( '\0', Tab + 1 );
                if( Tab < 0 || End < 0 ) return failure();
                const auto Meta = Bytes.mid( Begin, Tab - Begin ).simplified().split( ' ' );
                if( Meta.size() != 4 ) return failure();
                bool Ok;
                const auto Size = Meta[3].toLongLong( &Ok );
                const auto Path = Bytes.mid( Tab + 1, End - Tab - 1 );
                const auto Slash = Path.lastIndexOf( '/' );
                auto& Tree = Result[Slash < 0 ? Root : Prefix + Path.first( Slash )];
                auto Name = Path.mid( Slash + 1 );
                Tree.names_.insert( Name, Tree.items_.size() );
                Tree.items_.append( TreeEntry{ type( Meta[0] ), std::move( Name ), Meta[2], Ok ? Size : -1 } );
                Begin = End + 1;
            }
            return Result;
        }

        // nativeMaterializer는 경로를 다른 프로그램에 빌려 줄 때 쓴다. 여기서는 경로를 내보내지 않고
        // 1 MiB까지만 메모리에 둔다. 더 크면 같은 열린 핸들로 읽고 마지막 참조나 취소 때 바로 지운다.
        // 자동 작업은 OperationContext의 한도를 따르고 명시적 복사는 남은 디스크 공간까지 허용한다.
        class Blob final : public SizedStream
        {
        public:
            bool Append( const QByteArray& Data )
            {
                if( !disk_ && size_ + Data.size() > 1024 * 1024 ) {
                    disk_ = std::make_unique<QTemporaryFile>( QDir::tempPath() + "/hc-git-XXXXXX" );
                    if( !disk_->open() || disk_->write( buffer_ ) != buffer_.size() ) return false;
                    buffer_.clear();
                }
                if( disk_ ) {
                    if( disk_->write( Data ) != Data.size() ) return false;
                } else buffer_ += Data;
                size_ += Data.size();
                return true;
            }

            bool LfsPointer() const { return !disk_ && IsLfsPointer( buffer_ ); }

            qint64 Size() const override { return size_; }
            bool Finish() { return !disk_ || ( disk_->flush() && disk_->seek( 0 ) ); }
            bool CanSeek() const override { return true; }
            storage::ReadAccess Access() const override { return storage::ReadAccess::Materialized; }

            storage::Task<storage::ReadChunk> Read( std::size_t Max, OperationContext Context ) override
            {
                using Chunk = storage::ReadChunk;
                if( auto Stop = stopped( Context ) ) return storage::Ready<Chunk>( *Stop );
                if( !Max || !Context.maxReadBytes_ ) return storage::Ready<Chunk>( failure( code::Failed, storage::ErrorCategory::InvalidRequest ) );
                const auto Count = std::min( { Max, Context.maxReadBytes_, std::size_t( size_ - offset_ ) } );
                Chunk Result;
                Result.bytes_.resize( Count );
                auto* Dest = reinterpret_cast<char*>( Result.bytes_.data() );
                if( Count ) {
                    if( disk_ ) {
                        if( disk_->read( Dest, Count ) != Count ) return storage::Ready<Chunk>( failure() );
                    } else memcpy( Dest, buffer_.constData() + offset_, Count );
                }
                offset_ += Count;
                Result.eof_ = offset_ == size_;
                Context.Advance();
                return storage::Ready<Chunk>( std::move( Result ) );
            }

            storage::Task<storage::Unit> Seek( std::uint64_t Offset, OperationContext Context ) override
            {
                if( auto Stop = stopped( Context ) ) return storage::Ready<storage::Unit>( *Stop );
                if( Offset > quint64( size_ ) || ( disk_ && !disk_->seek( Offset ) ) )
                    return storage::Ready<storage::Unit>( failure( code::Failed, storage::ErrorCategory::InvalidRequest ) );
                offset_ = Offset;
                return storage::Ready<storage::Unit>( storage::Unit{} );
            }

        private:
            QByteArray buffer_;
            std::unique_ptr<QTemporaryFile> disk_;
            qint64 size_ = 0, offset_ = 0;
        };
    }

    bool IsLfsPointer( const QByteArray& Bytes )
    {
        if( Bytes.size() > 1024 || !Bytes.startsWith( "version https://git-lfs.github.com/spec/v1\n" ) ) return false;
        static const QRegularExpression Pointer(
            R"(\Aversion https://git-lfs\.github\.com/spec/v1\n(?:ext-[^\n]+\n)*oid sha256:[a-f0-9]{64}\nsize [0-9]+\n?\z)" );
        return Pointer.match( QString::fromLatin1( Bytes ) ).hasMatch();
    }

    Result<BlobHead> Repository::ReadBlobHead( const ObjectId& Id, qint64 Limit, const OperationContext& Context ) const
    {
        if( !state_->valid( Id ) ) return failure( code::ObjectMissing );
        if( Limit < 0 ) return failure( code::Failed, storage::ErrorCategory::InvalidRequest );
        auto Size = state_->batch_->BlobSize( Id, Context );
        if( !Size.HasValue() ) return Size.Failure();
        BlobHead Head{ Size.Value() };
        if( Head.size_ > Limit || ( Context.workload_.IsAutomatic() && quint64( Head.size_ ) > Context.workload_.automaticFileBytes_ ) ) {
            Head.truncated_ = true;
            return Head;
        }
        if( !Head.size_ ) return Head;
        Head.bytes_.reserve( Head.size_ );
        auto Read = state_->batch_->Contents( Id, "blob", [&]( const QByteArray& Part ) {
            if( Head.bytes_.size() + Part.size() > Head.size_ ) return false;
            Head.bytes_ += Part;
            return true;
        }, Context );
        if( !Read.HasValue() ) return Read.Failure();
        if( Head.bytes_.size() != Head.size_ ) return failure();
        return Head;
    }

    Result<int> Repository::CountFiles( const ObjectId& Id, const OperationContext& Context ) const
    {
        if( !state_->valid( Id ) ) return failure( code::CommitMissing );
        int Count = 0;
        auto Call = state_->call( { "ls-tree", "-r", "-z", "--name-only", Id } );
        Call.outputLimit_ = std::numeric_limits<qint64>::max();
        const auto Done = StreamGit( Info().program_, Call, [&]( const QByteArray& Data ) {
            Count += Data.count( '\0' );
            return true;
        }, Context );
        if( !Done.HasValue() ) return Done.Failure();
        return Count;
    }

    Result<storage::Unit> Repository::PrepareTree( const ObjectId& Id, const OperationContext& Context, const RepoPath& Folder ) const
    {
        if( auto Stop = stopped( Context ) ) return *Stop;
        if( !state_->valid( Id ) ) return failure( code::CommitMissing );
        if( !validPath( Folder ) ) return failure( code::PathMissing );
        const auto Key = Id + '/' + Folder;
        {
            QMutexLocker Guard( &state_->lock_ );
            if( state_->prepared_.contains( Id + '/' ) || state_->prepared_.contains( Key ) ) return storage::Unit{};
        }
        auto Object = Id;
        if( !Folder.isEmpty() ) {
            auto Directory = Entry( Id, Folder, Context );
            if( !Directory.HasValue() ) return Directory.Failure();
            if( Directory.Value().kind_ != TreeKind::Folder ) return failure( code::PathMissing );
            Object = Directory.Value().id_;
        }
        const auto Data = state_->run( { "ls-tree", "-r", "-t", "-l", "-z", Object }, Context );
        if( !Data.HasValue() ) return Data.Failure();
        auto Parsed = parseTrees( Data.Value(), Key, Context );
        if( !Parsed.HasValue() ) return Parsed.Failure();
        // 고른 하위 트리를 한 번에 보관해 복사 중 앞에서 읽은 폴더를 다시 묻지 않는다.
        QMutexLocker Guard( &state_->lock_ );
        if( state_->prepared_.size() >= 4 ) {
            state_->prepared_.clear();
            state_->trees_.clear();
        }
        state_->trees_.insert( std::move( Parsed.Value() ) );
        state_->prepared_.insert( Key );
        return storage::Unit{};
    }

    Result<QList<TreeEntry>> Repository::Tree( const ObjectId& Id, const RepoPath& Folder, const OperationContext& Context ) const
    {
        if( auto Stop = stopped( Context ) ) return *Stop;
        if( !state_->valid( Id ) ) return failure( code::CommitMissing );
        if( !validPath( Folder ) ) return failure( code::PathMissing );
        const auto Key = Id + '/' + Folder;
        {
            QMutexLocker Guard( &state_->lock_ );
            const auto It = state_->trees_.constFind( Key );
            if( It != state_->trees_.cend() ) return It->items_;
        }
        // Windows 인수로 표현할 수 없는 경로도 부모가 돌려준 트리 번호로 열 수 있다.
        auto Object = Id;
        if( !Folder.isEmpty() ) {
            auto Directory = Entry( Id, Folder, Context );
            if( !Directory.HasValue() ) return Directory.Failure();
            if( Directory.Value().kind_ != TreeKind::Folder ) return failure( code::PathMissing );
            Object = Directory.Value().id_;
        }
        const auto Data = state_->run( { "ls-tree", "-z", "-l", Object }, Context );
        if( !Data.HasValue() ) return Data.Failure();
        auto Parsed = parseTrees( Data.Value(), Key, Context );
        if( !Parsed.HasValue() ) return Parsed.Failure();
        const auto Tree = Parsed.Value().value( Key );
        QMutexLocker Guard( &state_->lock_ );
        if( state_->trees_.size() >= 512 && state_->prepared_.isEmpty() ) state_->trees_.clear();
        state_->trees_.insert( Key, Tree );
        return Tree.items_;
    }

    Result<TreeEntry> Repository::Entry( const ObjectId& Id, const RepoPath& Path, const OperationContext& Context ) const
    {
        if( !validPath( Path ) ) return failure( code::PathMissing );
        const auto Slash = Path.lastIndexOf( '/' );
        const auto Folder = Slash < 0 ? RepoPath() : Path.first( Slash );
        const auto Name = Path.mid( Slash + 1 );
        auto Data = Tree( Id, Folder, Context );
        if( !Data.HasValue() ) return Data.Failure();
        if( Path.isEmpty() ) return TreeEntry{ TreeKind::Folder, {}, Id };
        QMutexLocker Guard( &state_->lock_ );
        const auto It = state_->trees_.constFind( Id + '/' + Folder );
        if( It != state_->trees_.cend() ) {
            const int I = It->names_.value( Name, -1 );
            if( I >= 0 ) return It->items_[I];
        } else {
            for( const auto& Item : std::as_const( Data.Value() ) ) if( Item.name_ == Name ) return Item;
        }
        return failure( code::PathMissing, storage::ErrorCategory::NotFound );
    }

    Result<std::shared_ptr<storage::IReadStream>> Repository::OpenBlob( const ObjectId& Id, const OperationContext& Context ) const
    {
        if( !state_->valid( Id ) ) return failure( code::ObjectMissing );
        auto Content = std::make_shared<Blob>();
        auto Done = state_->batch_->Contents( Id, "blob", [&]( const QByteArray& Part ) { return Content->Append( Part ); }, Context );
        if( !Done.HasValue() ) return Done.Failure();
        if( !Content->Finish() ) return failure();
        return std::shared_ptr<storage::IReadStream>( Content );
    }

    Result<std::shared_ptr<storage::IReadStream>> Repository::OpenFiltered( const ObjectId& Id, const RepoPath& Path, const OperationContext& Context, FilterSession* Session ) const
    {
        if( Context.workload_.IsAutomatic() ) return failure( code::Failed, storage::ErrorCategory::AccessDenied );
        auto Item = Entry( Id, Path, Context );
        if( !Item.HasValue() ) return Item.Failure();
        if( Item.Value().kind_ == TreeKind::Submodule ) return failure( code::Submodule );
        if( Item.Value().kind_ == TreeKind::Link ) return OpenBlob( Item.Value().id_, Context );
        if( Item.Value().kind_ == TreeKind::Folder ) return failure( code::PathMissing );
        auto Content = std::make_shared<Blob>();
        // StreamGit은 수신자가 멈춰도 성공을 돌려준다. 임시 파일 쓰기 실패는 별도로 전달한다.
        bool Stored = true;
        auto Append = [&]( const QByteArray& Part ) {
            Stored = Content->Append( Part );
            return Stored;
        };
        auto Convert = [&]() -> Result<storage::Unit> {
            // --batch는 구분자 뒤 공백을 전부 건너뛰므로 이 이름만 별도 인수로 보낸다.
            if( Path.startsWith( ' ' ) || Path.startsWith( '\t' ) ) {
                auto Call = state_->call( { "--attr-source=" + Id, "cat-file", "--filters", "--path=" + Path, Item.Value().id_ } );
                Call.automatic_ = false;
                Call.outputLimit_ = std::numeric_limits<qint64>::max();
                return StreamGit( Info().program_, Call, Append, Context );
            }
            FilterSession Local;
            auto& Filters = Session ? *Session : Local;
            if( !Filters.batch_ || Filters.commit_ != Id || Filters.directory_ != Info().gitDirectory_ ) {
                Filters.batch_ = std::make_unique<Batch>( Info().program_, state_->batchCall( Id ) );
                Filters.commit_ = Id;
                Filters.directory_ = Info().gitDirectory_;
            }
            return Filters.batch_->Contents( Item.Value().id_, "blob", Append, Context, Path );
        };
        auto Done = Convert();
        if( !Done.HasValue() ) return Done.Failure();
        if( !Stored || !Content->Finish() ) return failure();
        if( Content->LfsPointer() ) return failure( code::LfsPointer );
        return std::shared_ptr<storage::IReadStream>( Content );
    }
}
