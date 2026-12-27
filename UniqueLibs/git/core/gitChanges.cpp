#include "stdafx.h"
#include "gitRepository.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitState.hpp"

/// 공통 라이브러리
#include "commonLibs/Qt/sha256.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git
{
    namespace
    {
        ChangeKind changeKind( char Letter )
        {
            switch( Letter ) {
            case 'A': return ChangeKind::Added;
            case 'D': return ChangeKind::Deleted;
            case 'R': return ChangeKind::Renamed;
            case 'T': return ChangeKind::TypeChanged;
            case 'U': return ChangeKind::Unmerged;
            default: return ChangeKind::Modified;
            }
        }

        ObjectId nonzero( const QByteArray& Id )
        {
            return Id.count( '0' ) == Id.size() ? ObjectId() : Id;
        }

        // --raw --numstat -z: 먼저 모드와 번호, 이어서 통계가 같은 순서로 온다.
        // 이름 바꿈은 통계의 경로 칸이 비고 이전·새 이름이 NUL로 하나씩 더 온다.
        Result<QList<Change>> parseDiff( const QByteArray& Bytes, bool Stats )
        {
            auto Tokens = Bytes.split( '\0' );
            qsizetype I = 0;
            QList<Change> Items;
            while( I < Tokens.size() && Tokens[I].startsWith( ':' ) ) {
                const auto Meta = Tokens[I++].mid( 1 ).split( ' ' );
                if( Meta.size() != 5 || Meta[4].isEmpty() || I >= Tokens.size() ) return failure();
                Change Item;
                Item.kind_ = changeKind( Meta[4][0] );
                Item.oldMode_ = Meta[0].toUInt( nullptr, 8 );
                Item.newMode_ = Meta[1].toUInt( nullptr, 8 );
                Item.oldId_ = nonzero( Meta[2] );
                Item.newId_ = nonzero( Meta[3] );
                const auto& Name = Tokens[I++];
                if( Item.kind_ != ChangeKind::Added ) Item.oldPath_ = Name;
                if( Item.kind_ == ChangeKind::Renamed ) {
                    if( I >= Tokens.size() ) return failure();
                    Item.newPath_ = Tokens[I++];
                } else if( Item.kind_ != ChangeKind::Deleted ) Item.newPath_ = Name;
                Items.append( std::move( Item ) );
            }
            if( Stats ) for( auto& Item : Items ) {
                if( I >= Tokens.size() ) return failure();
                const auto& Stat = Tokens[I++];
                const auto Tab = Stat.indexOf( '\t' );
                const auto End = Stat.indexOf( '\t', Tab + 1 );
                if( Tab < 1 || End < 0 ) return failure();
                Item.stats_ = Stat.front() == '-' ? LineStats::Binary : LineStats::Text;
                if( Item.stats_ == LineStats::Text ) {
                    Item.added_ = Stat.first( Tab ).toInt();
                    Item.removed_ = Stat.mid( Tab + 1, End - Tab - 1 ).toInt();
                }
                if( End + 1 == Stat.size() ) I += 2;
            }
            return Items;
        }

        // 일치 여부를 모르면 거짓으로 단정하지 않는다. 자동 조회에서는 큰 파일을 열지 않는다.
        std::optional<bool> sameLfsContent( const QString& Name, qint64 Size, const QByteArray& Pointer,
                                            const OperationContext& Context, quint64& Hashed )
        {
            bool Ok;
            const auto Expected = Pointer.mid( Pointer.lastIndexOf( "size " ) + 5 ).trimmed().toLongLong( &Ok );
            if( !Ok || Size < 0 ) return {};
            if( Size != Expected ) return false;
            if( Context.workload_.IsAutomatic() ) return {};
            QFile File( Name );
            if( !File.open( QIODevice::ReadOnly ) || File.size() != Size ) return {};
            try {
                crypto::Sha256 Hash;
                QByteArray Buffer( 1024 * 1024, Qt::Uninitialized );
                for( qint64 Left = Size; Left > 0; ) {
                    if( stopped( Context ) ) return {};
                    const auto Count = File.read( Buffer.data(), std::min<qint64>( Buffer.size(), Left ) );
                    if( Count <= 0 ) return {};
                    Hash.AddData( QByteArrayView( Buffer.data(), Count ) );
                    Left -= Count;
                    Hashed += Count;
                    Context.Advance();
                    if( Context.progress_ ) Context.progress_( Hashed );
                }
                if( !File.atEnd() || File.size() != Size ) return {};
                return Hash.Result().toHex() == Pointer.mid( Pointer.lastIndexOf( "oid sha256:" ) + 11, 64 );
            } catch( const std::runtime_error& ) {
                return {};
            }
        }

        QByteArrayList diffArgs( bool Work, bool Stats, bool Partial )
        {
            QByteArrayList Args{ Work ? "diff" : "diff-tree", "-r", "--raw", "--no-abbrev", "--no-ext-diff", "--no-textconv",
                                 "--ignore-submodules=dirty", Partial ? "-M100%" : "-M", "-z" };
            if( !Work ) Args << "--no-commit-id";
            if( Stats ) Args << "--numstat";
            return Args;
        }
    }

    Result<QList<Change>> Repository::State::changes( QByteArrayList Args, bool Stats, bool Work, const OperationContext& Context ) const
    {
        auto Diff = call( std::move( Args ) );
        std::optional<QTemporaryDir> Scratch;
        if( Work ) {
            // 시각만 바뀐 파일은 실제 내용을 비교해야 한다. Git은 --no-optional-locks여도
            // autoRefreshIndex에서 index를 갱신하므로 이 프로세스에만 별도 복사본을 준다.
            Scratch.emplace();
            if( !Scratch->isValid() ) return failure();
            const auto Index = info_.gitDirectory_ + "/index";
            Diff.indexFile_ = Scratch->filePath( "index" );
            if( QFileInfo::exists( Index ) && !QFile::copy( Index, Diff.indexFile_ ) ) return failure();
        }
        const auto Raw = RunGit( info_.program_, Diff, Context );
        if( !Raw.HasValue() ) return Raw.Failure();
        auto Parsed = parseDiff( Raw.Value(), Stats );
        if( !Parsed.HasValue() ) return Parsed.Failure();
        auto& Items = Parsed.Value();
        if( Items.isEmpty() ) return Items;
        QHash<ObjectId, qint64> Sizes;
        QList<ObjectId> Order;
        auto Query = call( { "cat-file", "--batch-check=%(objectsize)" } );
        for( const auto& Item : std::as_const( Items ) ) {
            for( const auto& Id : { Item.oldId_, Item.newId_ } ) {
                if( Id.isEmpty() || Sizes.contains( Id ) ) continue;
                Sizes.insert( Id, -1 );
                Order.append( Id );
                Query.input_ += Id + '\n';
            }
        }
        if( !Order.isEmpty() ) {
            auto Result = RunGit( info_.program_, Query, Context );
            if( !Result.HasValue() ) return Result.Failure();
            const auto Lines = Result.Value().split( '\n' );
            for( qsizetype I = 0; I < Order.size() && I < Lines.size(); ++I ) {
                bool Ok;
                const auto Bytes = Lines[I].toLongLong( &Ok );
                if( Ok ) Sizes[Order[I]] = Bytes;
            }
        }
        for( auto& Item : Items ) {
            if( auto Stop = stopped( Context ) ) return *Stop;
            Item.oldSize_ = Sizes.value( Item.oldId_, -1 );
            Item.newSize_ = Sizes.value( Item.newId_, -1 );
            if( Work && !Item.newPath_.isEmpty() && Item.newPath_.isValidUtf8() && validPath( Item.newPath_ )
                && !Item.newPath_.contains( '\\' ) && !Item.newPath_.contains( ':' ) ) {
                QFileInfo File( QDir( info_.workTree_ ).filePath( QString::fromUtf8( Item.newPath_ ) ) );
                if( File.isFile() && !File.isSymLink() ) Item.newSize_ = File.size();
            }
        }
        return Parsed;
    }

    Result<QList<Change>> Repository::CommitChanges( const ObjectId& Id, int Parent, const OperationContext& Context ) const
    {
        auto Details = Read( Id, Context );
        if( !Details.HasValue() ) return Details.Failure();
        auto Args = diffArgs( false, !Info().partial_, Info().partial_ );
        const auto& Parents = Details.Value().parents_;
        if( Parents.isEmpty() && Parent == 0 ) Args << "--root";
        else if( Parent < 0 || Parent >= Parents.size() ) return failure( code::CommitMissing );
        else Args << Parents[Parent];
        Args << Id << "--";
        return state_->changes( Args, !Info().partial_, false, Context );
    }

    Result<QList<Change>> Repository::TreeChanges( const ObjectId& Old, const ObjectId& New, const OperationContext& Context ) const
    {
        if( !state_->valid( Old ) || !state_->valid( New ) ) return failure( code::CommitMissing );
        auto Args = diffArgs( false, false, Info().partial_ );
        Args << Old << New << "--";
        return state_->changes( Args, false, false, Context );
    }

    Result<QList<Change>> Repository::WorkChanges( const ObjectId& Id, int* Untracked, const OperationContext& Context ) const
    {
        if( Untracked ) *Untracked = 0;
        if( Info().bare_ ) return failure( code::NotRepository, storage::ErrorCategory::Unsupported );
        if( !state_->valid( Id ) ) return failure( code::CommitMissing );
        // diff는 --no-textconv와 무관하게 작업 파일을 읽을 때 clean/process를 부를 수 있다.
        // 시스템·사용자·저장소·include의 필터를 읽어 이번 프로세스에서만 모두 해제한다.
        auto Keys = state_->run( { "config", "-z", "--name-only", "--get-regexp", "^filter\\..*\\.(clean|process|required)$" }, Context, { 0, 1 } );
        if( !Keys.HasValue() ) return Keys.Failure();
        QByteArrayList Args{ "-c", "diff.autoRefreshIndex=true", "-c", "core.splitIndex=false" };
        QSet<QByteArray> Drivers;
        for( const auto& Key : Keys.Value().split( '\0' ) ) {
            if( Key.isEmpty() ) continue;
            const auto Driver = Key.first( Key.lastIndexOf( '.' ) );
            if( !Driver.isValidUtf8() || Driver.contains( '=' ) || Driver.contains( '\n' ) ) return failure();
            Drivers.insert( Driver );
        }
        for( const auto& Driver : std::as_const( Drivers ) )
            Args << "-c" << Driver + ".clean=" << "-c" << Driver + ".process=" << "-c" << Driver + ".required=false";
        Args += diffArgs( true, false, Info().partial_ );
        Args << Id << "--";
        auto Result = state_->changes( Args, false, true, Context );
        if( !Result.HasValue() ) return Result.Failure();
        if( Untracked ) {
            auto Others = state_->run( { "ls-files", "-z", "--others", "--exclude-standard" }, Context );
            if( !Others.HasValue() ) return Others.Failure();
            *Untracked = Others.Value().count( '\0' );
        }
        auto Unmerged = state_->run( { "ls-files", "--unmerged", "-z" }, Context );
        if( !Unmerged.HasValue() ) return Unmerged.Failure();
        QSet<RepoPath> Paths;
        for( const auto& Row : Unmerged.Value().split( '\0' ) ) if( !Row.isEmpty() ) Paths.insert( Row.mid( Row.indexOf( '\t' ) + 1 ) );
        for( auto& Item : Result.Value() ) {
            const auto Path = Item.newPath_.isEmpty() ? Item.oldPath_ : Item.newPath_;
            if( Paths.remove( Path ) ) {
                Item.kind_ = ChangeKind::Unmerged;
                Item.oldPath_ = Item.newPath_ = Path;
            }
        }
        for( const auto& Path : std::as_const( Paths ) ) Result.Value().append( Change{ ChangeKind::Unmerged, Path, Path } );
        // 제외 규칙에 가려진 파일도 남겨야 한다. Windows의 대소문자 무시와 달리 Git 이름은 바이트로 비교한다.
        auto& Items = Result.Value();
        if( std::any_of( Items.cbegin(), Items.cend(), []( const auto& Row ) { return Row.kind_ == ChangeKind::Deleted; } ) ) {
            auto Others = state_->run( { "ls-files", "--others", "-z" }, Context );
            if( !Others.HasValue() ) return Others.Failure();
            const auto Names = Others.Value().split( '\0' );
            const QSet<RepoPath> Remaining( Names.cbegin(), Names.cend() );
            for( auto& Item : Items )
                if( Item.kind_ == ChangeKind::Deleted ) Item.noLongerTracked_ = Remaining.contains( Item.oldPath_ );
        }

        auto Attr = state_->call( { "check-attr", "--stdin", "-z", "filter" } );
        for( const auto& Item : std::as_const( Items ) )
            if( Item.kind_ == ChangeKind::Modified ) Attr.input_ += Item.newPath_ + '\0';
        if( Attr.input_.isEmpty() ) return Result;
        auto Data = RunGit( Info().program_, Attr, Context );
        if( !Data.HasValue() ) return Data.Failure();
        const auto Fields = Data.Value().split( '\0' );
        qsizetype I = 0;
        QSet<RepoPath> Equal;
        quint64 Hashed = 0;
        for( auto& Item : Items ) {
            if( Item.kind_ != ChangeKind::Modified ) continue;
            if( I + 2 >= Fields.size() || Fields[I] != Item.newPath_ ) return failure();
            const auto& Driver = Fields[I + 2];
            I += 3;
            if( Driver != "unspecified" && Driver != "unset" && Driver != "lfs" ) {
                Item.comparisonUnavailable_ = true;
                continue;
            }
            if( Item.oldSize_ < 100 || Item.oldSize_ > 1024 || Item.oldMode_ != Item.newMode_ ||
                ( Item.oldMode_ != 0100644 && Item.oldMode_ != 0100755 ) ) continue;
            auto Head = ReadBlobHead( Item.oldId_, 1024, Context );
            if( !Head.HasValue() ) return Head.Failure();
            const auto& Pointer = Head.Value().bytes_;
            if( !IsLfsPointer( Pointer ) ) continue;
            const auto& Path = Item.newPath_;
            if( !Path.isValidUtf8() || !validPath( Path ) || Path.contains( '\\' ) || Path.contains( ':' ) ) {
                Item.comparisonUnavailable_ = true;
                continue;
            }
            const auto Name = QDir( Info().workTree_ ).filePath( QString::fromUtf8( Path ) );
            const QFileInfo File( Name );
            const auto Same = sameLfsContent( Name, File.isFile() && !File.isSymLink() ? File.size() : -1, Pointer, Context, Hashed );
            if( auto Stop = stopped( Context ) ) return *Stop;
            if( !Same ) Item.comparisonUnavailable_ = true;
            else if( *Same ) Equal.insert( Path );
        }
        if( !Equal.isEmpty() ) Items.removeIf( [&]( const Change& Item ) { return Equal.contains( Item.newPath_ ); } );
        return Result;
    }

    Result<QString> Repository::WebAddress( const ObjectId& Id, const RepoPath& Path, const OperationContext& Context ) const
    {
        if( !state_->valid( Id ) || !validPath( Path ) ) return failure( code::PathMissing );
        auto Remote = state_->run( { "config", "--get", "remote.origin.url" }, Context, { 0, 1 } );
        if( !Remote.HasValue() ) return Remote.Failure();
        auto Text = QString::fromUtf8( Remote.Value().trimmed() );
        if( !Text.contains( "://" ) ) {
            static const QRegularExpression Scp( R"(^(?:[^/@:]+@)?([A-Za-z0-9.-]+):(.+)$)" );
            auto Match = Scp.match( Text );
            if( !Match.hasMatch() ) return QString();
            Text = "ssh://" + Match.captured( 1 ) + '/' + Match.captured( 2 );
        }
        const QUrl Url( Text, QUrl::StrictMode );
        if( !Url.isValid() || !QStringList{ "https", "http", "ssh", "git" }.contains( Url.scheme() ) ) return QString();
        const auto Host = Url.host().toLower();
        auto Base = Url.path( QUrl::FullyEncoded );
        if( Base.endsWith( '/' ) ) Base.chop( 1 );
        if( Base.endsWith( ".git" ) ) Base.chop( 4 );
        if( Base.count( '/' ) < 2 || Base.contains( "/../" ) ) return QString();
        QString CommitPart, FilePart;
        if( Host == "github.com" || Host.startsWith( "github." ) ) { CommitPart = "/commit/"; FilePart = "/blob/"; }
        else if( Host == "gitlab.com" || Host.startsWith( "gitlab." ) ) { CommitPart = "/-/commit/"; FilePart = "/-/blob/"; }
        else if( Host == "bitbucket.org" || Host.startsWith( "bitbucket." ) ) { CommitPart = "/commits/"; FilePart = "/src/"; }
        else if( Host == "codeberg.org" || Host == "gitea.com" || Host.startsWith( "gitea." ) ) { CommitPart = "/commit/"; FilePart = "/src/commit/"; }
        else return QString();
        QString Address = "https://" + Host;
        if( Url.scheme() == "https" && Url.port() > 0 ) Address += ':' + QString::number( Url.port() );
        Address += Base + ( Path.isEmpty() ? CommitPart : FilePart ) + QString::fromLatin1( Id );
        if( !Path.isEmpty() ) Address += '/' + QString::fromLatin1( Path.toPercentEncoding( "/" ) );
        return Address;
    }

    Result<storage::Unit> Repository::LastChanges( const ObjectId& Id, const RepoPath& Folder, bool Recursive,
                                                  const LastChangeSink& Sink, const OperationContext& Context ) const
    {
        if( auto Stop = stopped( Context ) ) return *Stop;
        if( !state_->valid( Id ) || !validPath( Folder ) ) return failure( code::PathMissing );
        const auto Key = Id + ( Recursive ? "/r/" : "/d/" ) + Folder;
        {
            QMutexLocker Guard( &state_->lock_ );
            const auto It = state_->dates_.constFind( Key );
            if( It != state_->dates_.cend() ) {
                const auto Saved = It.value();
                Guard.unlock();
                if( !Saved.isEmpty() ) Sink( Saved );
                return storage::Unit{};
            }
        }
        const auto Prefix = Folder.isEmpty() ? RepoPath() : Folder + '/';
        QSet<RepoPath> Targets;
        if( Recursive ) {
            auto Prepared = PrepareTree( Id, Context, Folder );
            if( !Prepared.HasValue() ) return Prepared.Failure();
            if( !Folder.isEmpty() ) Targets.insert( Folder );
            QMutexLocker Guard( &state_->lock_ );
            const auto Root = Id + '/';
            for( auto It = state_->trees_.cbegin(); It != state_->trees_.cend(); ++It ) {
                if( !It.key().startsWith( Root ) ) continue;
                auto Directory = It.key().mid( Root.size() );
                if( !Directory.isEmpty() ) Directory += '/';
                if( !Directory.startsWith( Prefix ) ) continue;
                for( const auto& Entry : It->items_ ) Targets.insert( Directory + Entry.name_ );
            }
        } else {
            auto Entries = Tree( Id, Folder, Context );
            if( !Entries.HasValue() ) return Entries.Failure();
            for( const auto& Entry : std::as_const( Entries.Value() ) ) Targets.insert( Prefix + Entry.name_ );
        }
        if( Targets.isEmpty() ) return storage::Unit{};

        // 경로마다 git log -1과 같은 부모를 고른다. 위상 순서라서 부모를 읽을 때는
        // 모든 자식의 선택이 끝났다. 부모가 하나면 변경분만 빼고 집합 자체를 넘긴다.
        auto Call = state_->call( { "log", "--no-show-signature", "--no-notes", "--no-ext-diff", "--no-textconv",
            "--no-decorate", "--no-renames", "--ignore-submodules=none", "--topo-order", "--diff-merges=separate",
            "--root", "--raw", "-r", "-t", "-z", "--format=%x00%H %ct %T %P", Id, "--" } );
        Call.outputLimit_ = std::numeric_limits<qint64>::max();
        QHash<ObjectId, QSet<RepoPath>> Routes;
        Routes.insert( Id, std::move( Targets ) );
        QList<LastChange> All, Page;
        QSet<RepoPath> Active;
        QList<QSet<RepoPath>> Changes;
        QByteArrayList Parents;
        ObjectId Current, TreeId;
        QDateTime Date;
        QByteArray Buffer;
        bool Halted = false, PathNext = false;
        std::optional<storage::Error> Error;
        QElapsedTimer Sent;
        Sent.start();
        auto Send = [&] {
            if( Page.isEmpty() ) return true;
            Halted = !Sink( Page );
            Page.clear();
            Sent.restart();
            return !Halted;
        };
        auto Found = [&]( const RepoPath& Path ) {
            All.append( LastChange{ Path, Current, Date } );
            Page.append( All.last() );
            return ( All.size() > 1 && Page.size() < 128 ) || Send();
        };
        auto Finish = [&] {
            if( Active.isEmpty() ) return !Routes.isEmpty();
            if( Parents.isEmpty() ) {
                for( const auto& Path : std::as_const( Active ) ) if( !Found( Path ) ) return false;
                return !Routes.isEmpty();
            }
            if( Parents.size() > 1 ) {
                // 부모 트리 전체가 같으면 Git은 해당 부모의 출력 자체를 생략한다.
                // 이 경우에만 상시 프로세스로 부모 트리 번호를 확인해 빈 칸을 복원한다.
                if( Changes.size() < Parents.size() ) {
                    for( int I = 0; I < Parents.size() && Changes.size() < Parents.size(); ++I ) {
                        QByteArray Header;
                        auto Read = state_->batch_->Contents( Parents[I], "commit", [&]( const QByteArray& Part ) {
                            if( Header.size() < 80 ) Header += Part.first( std::min<qsizetype>( 80, Part.size() ) );
                            return true;
                        }, Context );
                        if( !Read.HasValue() ) { Error = Read.Failure(); return false; }
                        if( Header.startsWith( "tree " + TreeId + '\n' ) ) Changes.insert( I, QSet<RepoPath>{} );
                    }
                }
                // 첫 부모와 같은 경로는 다른 부모와 견줄 필요가 없다.
                if( Changes.size() != Parents.size() ) { Error = failure(); return false; }
                for( const auto& Path : std::as_const( Changes.first() ) ) {
                    Active.remove( Path );
                    int I = 1;
                    while( I < Parents.size() && I < Changes.size() && Changes[I].contains( Path ) ) ++I;
                    if( I < Parents.size() ) Routes[Parents[I]].insert( Path );
                    else if( !Found( Path ) ) return false;
                }
            }
            // 경로가 많은 쪽의 해시 표를 그대로 넘겨 병합마다 전체를 복사하지 않는다.
            if( !Active.isEmpty() ) {
                auto& Next = Routes[Parents.front()];
                if( Next.size() < Active.size() ) Next.swap( Active );
                Next.unite( Active );
            }
            return !Routes.isEmpty();
        };
        auto Token = [&]( const QByteArray& Value ) {
            if( PathNext ) {
                PathNext = false;
                if( Parents.size() <= 1 ) {
                    if( Active.remove( Value ) && !Found( Value ) ) return false;
                    if( Active.isEmpty() && Routes.isEmpty() ) return false;
                } else if( Active.contains( Value ) ) Changes.last().insert( Value );
            } else if( Value.startsWith( ':' ) || Value.startsWith( "\n:" ) ) {
                PathNext = true;
            } else if( !Value.isEmpty() ) {
                const auto Fields = Value.split( ' ' );
                if( Fields.size() < 3 || !state_->valid( Fields[0] ) ) { Error = failure(); return false; }
                if( Current != Fields[0] ) {
                    if( !Finish() ) return false;
                    Current = Fields[0];
                    Date = QDateTime::fromSecsSinceEpoch( Fields[1].toLongLong(), QTimeZone::UTC );
                    TreeId = Fields[2];
                    Parents = Fields.size() < 4 || Fields[3].isEmpty() ? QByteArrayList() : Fields.mid( 3 );
                    Active = Routes.take( Current );
                    Changes.clear();
                }
                if( Parents.size() > 1 ) Changes.emplaceBack();
            }
            return true;
        };
        auto Done = StreamGit( Info().program_, Call, [&]( const QByteArray& Chunk ) {
            Buffer += Chunk;
            qsizetype Start = 0, End;
            while( ( End = Buffer.indexOf( '\0', Start ) ) >= 0 ) {
                if( !Token( Buffer.mid( Start, End - Start ) ) ) return false;
                Start = End + 1;
            }
            Buffer.remove( 0, Start );
            return Sent.elapsed() < 100 || Send();
        }, Context );
        if( !Done.HasValue() ) return Done.Failure();
        if( Error ) return *Error;
        if( !Halted ) Send();
        if( !Halted ) {
            QMutexLocker Guard( &state_->lock_ );
            if( state_->dates_.size() >= 512 ) state_->dates_.clear();
            state_->dates_.insert( Key, All );
        }
        return storage::Unit{};
    }
}
