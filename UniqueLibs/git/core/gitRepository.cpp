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

#include <numeric>
#include <QThreadPool>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git
{
    namespace
    {
        QMutex OpenLock;
        QHash<QString, std::weak_ptr<Repository>> Opened;

        QDateTime seconds( const QByteArray& Time )
        {
            return QDateTime::fromSecsSinceEpoch( Time.toLongLong(), QTimeZone::UTC );
        }

        QByteArrayList logOptions()
        {
            return { "log", "--no-show-signature", "--no-ext-diff", "--no-textconv", "--no-notes", "--no-color",
                     "--no-decorate", "--no-renames", "--encoding=UTF-8", "-z" };
        }

        const QByteArray Fields = "%H%x00%P%x00%an%x00%ae%x00%cn%x00%ce%x00%at%x00%ct%x00%s";

        Commit parseCommit( const QByteArrayList& Row )
        {
            return { Row[0], Row[1].isEmpty() ? QByteArrayList() : Row[1].split( ' ' ),
                     QString::fromUtf8( Row[2] ), QString::fromUtf8( Row[3] ), QString::fromUtf8( Row[4] ), QString::fromUtf8( Row[5] ),
                     seconds( Row[6] ), seconds( Row[7] ), QString::fromUtf8( Row[8] ), Row.size() > 9 ? QString::fromUtf8( Row[9] ).trimmed() : QString() };
        }
    }

    Repository::Repository() : state_( std::make_unique<State>() ) {}
    Repository::~Repository()
    {
        // 마지막 탭을 닫는 스레드는 자식 종료와 배치 작업 스레드의 join을 기다리지 않는다.
        // 앱의 전역 풀이 종료 시 정리를 마치며, 강제 종료 때는 작업 개체가 자식을 닫는다.
        if( state_ && QThread::isMainThread() && QCoreApplication::instance() && !QCoreApplication::closingDown() )
            QThreadPool::globalInstance()->start( [State = std::move( state_ )]() mutable { State.reset(); } );
    }
    const RepositoryInfo& Repository::Info() const { return state_->info_; }

    Result<std::shared_ptr<Repository>> Repository::Open( const QString& Path, const QJsonObject& Settings, const OperationContext& Context )
    {
        if( auto Stop = stopped( Context ) ) return *Stop;
        const auto Found = FindCandidate( Path, true );
        if( !Found ) return failure( code::NotRepository, storage::ErrorCategory::NotFound, Path );
        const auto Root = Found->bare_ ? Found->gitDirectory_ : Found->workTree_;
        auto& Registry = RepositoryRegistry::Shared();
        const bool Trusted = Registry.IsTrusted( Root );
        if( Found->ownedByOther_ && !Trusted ) return failure( code::Untrusted, storage::ErrorCategory::AccessDenied, Root );
        const auto Git = FindProgram( Settings, Context );
        if( auto Stop = stopped( Context ) ) return *Stop;
        if( !Git.program_.Usable() ) return failure( Git.skippedPath_.isEmpty() ? code::ProgramMissing : code::ProgramOld,
                                                    storage::ErrorCategory::Unavailable, Git.skippedPath_ );
        auto Repo = std::shared_ptr<Repository>( new Repository );
        auto& S = *Repo->state_;
        if( Trusted ) {
            S.trusted_ = physicalPath( Root );
            if( S.trusted_.isEmpty() ) S.trusted_ = Root;
        }
        auto& Info = S.info_;
        Info.program_ = Git.program_;
        Info.workTree_ = Found->workTree_;
        Info.gitDirectory_ = Found->gitDirectory_;
        Info.bare_ = Found->bare_;
        const auto Details = S.run( { "rev-parse", "--absolute-git-dir", "--path-format=absolute", "--git-common-dir",
                                      "--is-bare-repository", "--show-object-format", "--is-shallow-repository" }, Context );
        if( !Details.HasValue() ) {
            auto Error = Details.Failure();
            Error.nativePath_ = Root.toStdString();
            return Error;
        }
        const auto Lines = Details.Value().split( '\n' );
        if( Lines.size() < 5 ) return failure( code::NotRepository );
        const auto Actual = QString::fromUtf8( Lines[0] );
        if( QFileInfo( Actual ) != QFileInfo( Info.gitDirectory_ ) ) {
            const auto Resolved = physicalPath( Info.gitDirectory_ );
            if( Resolved.isEmpty() || Resolved != physicalPath( Actual ) ) return failure( code::NotRepository );
        }
        Info.commonDirectory_ = QDir::cleanPath( QString::fromUtf8( Lines[1] ) );
        Info.bare_ = Lines[2] == "true" || Found->bare_;
        if( Info.bare_ ) Info.workTree_.clear();
        Info.idLength_ = Lines[3] == "sha256" ? 64 : 40;
        Info.shallow_ = Lines[4] == "true";
        Info.name_ = QFileInfo( Root ).fileName();
        const auto Partial = S.run( { "config", "-z", "--get-regexp", "^(extensions\\.partialclone|remote\\..*\\.promisor)$" }, Context, { 0, 1 } );
        if( !Partial.HasValue() ) return Partial.Failure();
        Info.partial_ = !Partial.Value().isEmpty();
        Info.id_ = Registry.Register( Root, Info.commonDirectory_, Info.name_ );
        if( Info.id_.isEmpty() ) return failure( code::Locked );
        QMutexLocker Guard( &OpenLock );
        Opened.removeIf( []( QHash<QString, std::weak_ptr<Repository>>::iterator Item ) { return Item.value().expired(); } );
        if( auto Existing = Opened.value( Info.id_ ).lock() ) {
            const auto& Old = Existing->Info();
            if( Old.gitDirectory_ == Info.gitDirectory_ && Old.program_.path_ == Info.program_.path_ &&
                Old.program_.lfsPath_ == Info.program_.lfsPath_ && Existing->state_->trusted_ == S.trusted_ &&
                Old.shallow_ == Info.shallow_ && Old.partial_ == Info.partial_ && Old.idLength_ == Info.idLength_ ) return Existing;
        }
        S.batch_ = std::make_unique<Batch>( Info.program_, S.batchCall() );
        Opened.insert( Info.id_, Repo );
        return Repo;
    }

    Result<std::shared_ptr<Repository>> Repository::OpenId( const QString& Id, const QJsonObject& Settings, const OperationContext& Context )
    {
        if( auto Stop = stopped( Context ) ) return *Stop;
        auto& Registry = RepositoryRegistry::Shared();
        auto Record = Registry.Find( Id );
        if( !Record || !QFileInfo::exists( Record->path_ ) ) return failure( code::RepositoryMissing, storage::ErrorCategory::NotFound );
        const auto Candidate = FindCandidate( Record->path_, true );
        if( !Candidate || QFileInfo( Candidate->bare_ ? Candidate->gitDirectory_ : Candidate->workTree_ ) != QFileInfo( Record->path_ ) )
            return failure( code::RepositoryMissing, storage::ErrorCategory::NotFound, Record->path_ );
        const bool Trusted = Registry.IsTrusted( Record->path_ );
        if( Candidate->ownedByOther_ && !Trusted ) return failure( code::Untrusted, storage::ErrorCategory::AccessDenied, Record->path_ );
        const auto Known = FindProgram( Settings, Context );
        {
            QMutexLocker Guard( &OpenLock );
            if( auto Existing = Opened.value( Id ).lock() ) {
                const auto& Info = Existing->Info();
                if( Known.program_.path_ == Info.program_.path_ && Known.program_.lfsPath_ == Info.program_.lfsPath_ &&
                    Info.gitDirectory_ == Candidate->gitDirectory_ && Trusted == !Existing->state_->trusted_.isEmpty() ) return Existing;
            }
        }
        auto Result = Open( Record->path_, Settings, Context );
        if( Result.HasValue() && Result.Value()->Info().id_ != Id ) return failure( code::RepositoryMissing );
        return Result;
    }

    Result<Commit> Repository::Read( const ObjectId& Id, const OperationContext& Context ) const
    {
        if( auto Stop = stopped( Context ) ) return *Stop;
        if( !state_->valid( Id ) ) return failure( code::CommitMissing, storage::ErrorCategory::NotFound );
        {
            QMutexLocker Guard( &state_->lock_ );
            const auto It = state_->commits_.constFind( Id );
            if( It != state_->commits_.cend() ) return It.value();
        }
        auto Args = logOptions();
        Args << "-1" << "--format=" + Fields + "%x00%b" << Id << "--";
        auto Data = state_->run( Args, Context );
        if( !Data.HasValue() ) {
            if( auto Stop = stopped( Context ) ) return *Stop;
            return failure( code::CommitMissing, storage::ErrorCategory::NotFound );
        }
        auto Values = Data.Value().split( '\0' );
        if( Values.size() < 10 || Values[0] != Id ) return failure( code::CommitMissing, storage::ErrorCategory::NotFound );
        auto Item = parseCommit( Values );
        QMutexLocker Guard( &state_->lock_ );
        if( state_->commits_.size() >= 256 ) state_->commits_.clear();
        state_->commits_.insert( Id, Item );
        return Item;
    }

    Result<QList<Commit>> Repository::ReadMany( const QList<ObjectId>& Ids, const OperationContext& Context ) const
    {
        if( auto Stop = stopped( Context ) ) return *Stop;
        QHash<ObjectId, Commit> Items;
        QByteArrayList Pending;
        auto Read = [&]() -> Result<storage::Unit> {
            auto Args = logOptions();
            Args << "--ignore-missing" << "--no-walk=unsorted" << "--format=" + Fields;
            Args += Pending;
            Args << "--";
            auto Data = state_->run( Args, Context );
            if( !Data.HasValue() ) return Data.Failure();
            const auto Records = Data.Value().split( '\0' );
            for( qsizetype I = 0; I + 9 <= Records.size(); I += 9 ) {
                auto Entry = parseCommit( Records.mid( I, 9 ) );
                Items.insert( Entry.id_, Entry );
            }
            Pending.clear();
            return storage::Unit{};
        };
        // 최근 목록은 20개다. 더 긴 요청도 Windows 명령줄 길이를 넘지 않게 나눈다.
        for( const auto& Id : Ids ) {
            if( !state_->valid( Id ) ) continue;
            Pending.append( Id );
            if( Pending.size() >= 256 ) {
                auto Result = Read();
                if( !Result.HasValue() ) return Result.Failure();
            }
        }
        if( !Pending.isEmpty() ) {
            auto Result = Read();
            if( !Result.HasValue() ) return Result.Failure();
        }
        QList<Commit> Result;
        for( const auto& Id : Ids ) if( Items.contains( Id ) ) Result.append( Items.value( Id ) );
        return Result;
    }

    Result<QList<Ref>> Repository::Refs( const OperationContext& Context ) const
    {
        // ref 이름에는 개행이 없고 subject는 Git이 한 줄로 만든다. 나머지 필드는 NUL로 분리한다.
        const auto Data = state_->run( { "for-each-ref", "--sort=-creatordate",
            "--format=%(refname)%00%(objecttype)%00%(objectname)%00%(authordate:unix)%00%(subject)%00%(*objecttype)%00%(*objectname)%00%(*authordate:unix)%00%(*subject)%00%(HEAD)%00",
            "refs/heads", "refs/tags", "refs/remotes" }, Context );
        if( !Data.HasValue() ) return Data.Failure();
        QList<Ref> Items;
        auto Parts = Data.Value().split( '\0' );
        for( qsizetype I = 0; I + 9 < Parts.size(); I += 10 ) {
            const auto Full = Parts[I].trimmed();
            const int Offset = Parts[I + 1] == "tag" ? 4 : 0;
            if( Parts[I + Offset + 1] != "commit" ) continue;
            const auto Kind = Full.startsWith( "refs/tags/" ) ? RefKind::Tag : Full.startsWith( "refs/remotes/" ) ? RefKind::RemoteBranch : RefKind::Branch;
            Items.append( Ref{ Kind, DisplayPath( Full.mid( Full.indexOf( '/', 5 ) + 1 ) ), Full, Parts[I + Offset + 2],
                               seconds( Parts[I + Offset + 3] ), QString::fromUtf8( Parts[I + Offset + 4] ), Parts[I + 9] == "*" } );
        }
        return Items;
    }

    namespace
    {
        int distance( QStringView Left, QStringView Right, int Limit )
        {
            if( std::abs( Left.size() - Right.size() ) > Limit || Left.size() > 256 ) return Limit + 1;
            QList<int> Row( Right.size() + 1 );
            std::iota( Row.begin(), Row.end(), 0 );
            for( auto C : Left ) {
                int Diagonal = Row[0]++;
                int Lowest = Row[0];
                for( int J = 1; J <= Right.size(); ++J ) {
                    const int Above = Row[J];
                    Row[J] = std::min( { Above + 1, Row[J - 1] + 1, Diagonal + ( C.toCaseFolded() != Right[J - 1].toCaseFolded() ) } );
                    Lowest = std::min( Lowest, Row[J] );
                    Diagonal = Above;
                }
                if( Lowest > Limit ) return Limit + 1;
            }
            return Row.last();
        }
    }

    Result<CommitLookup> Repository::Lookup( const QString& Input, const OperationContext& Context ) const
    {
        CommitLookup Lookup;
        if( Input.trimmed().isEmpty() ) { Lookup.problem_ = CommitProblem::Empty; return Lookup; }
        Lookup.problem_ = CommitProblem::NotFound;
        if( Input.contains( '\0' ) || Input.contains( '\n' ) || Input.contains( '\r' ) || Input.size() > 4096 ) return Lookup;
        const auto Name = Input.toUtf8();
        auto Verified = state_->run( { "rev-parse", "--verify", "--end-of-options", Name + "^{commit}" }, Context, { 0, 1, 128 } );
        if( !Verified.HasValue() ) return Verified.Failure();
        ObjectId Id = Verified.Value().trimmed();
        const auto Hex = Name.toLower();
        const bool Prefix = Name.size() >= 3 && Name.size() < Info().idLength_ && hexId( Hex );
        if( !state_->valid( Hex ) ) {
            auto Names = Refs( Context );
            if( !Names.HasValue() ) return Names.Failure();
            auto Choice = []( const Ref& R ) { return CommitChoice{ R.name_, R.target_, R.subject_, R.date_, R.kind_ }; };
            int Best = std::clamp<int>( Input.size() / 3, 1, 3 );
            std::optional<CommitChoice> Nearby;
            for( const auto& R : std::as_const( Names.Value() ) ) {
                if( R.full_ == Name || R.name_ == Input || R.full_ == "refs/" + Name ) {
                    Lookup.choices_.append( Choice( R ) );
                    Lookup.ref_ = R.full_;
                    Lookup.label_ = R.name_;
                } else if( Id.isEmpty() && !Prefix ) {
                    if( const int Score = distance( Input, R.name_, Best ); Score <= Best ) {
                        Best = Score - 1;
                        Nearby = Choice( R );
                    }
                }
            }
            if( Lookup.choices_.size() > 1 ) {
                Lookup.problem_ = CommitProblem::SameNameRefs;
                Lookup.label_.clear();
                Lookup.ref_.clear();
                return Lookup;
            }
            if( Lookup.choices_.size() == 1 ) Id = Lookup.choices_.first().commit_;
            Lookup.choices_.clear();
            if( Nearby && Id.isEmpty() ) Lookup.choices_.append( *Nearby );
        }
        if( Prefix && Lookup.ref_.isEmpty() && Id.isEmpty() ) {
            if( Name.size() >= 4 ) {
                auto Object = state_->run( { "rev-parse", "--verify", "--end-of-options", Name + "^{object}" }, Context, { 0, 1, 128 } );
                if( !Object.HasValue() ) return Object.Failure();
                if( state_->valid( Object.Value().trimmed() ) ) {
                    Lookup.problem_ = CommitProblem::NotCommit;
                    Lookup.choices_ = { CommitChoice{ Input, Object.Value().trimmed() } };
                    return Lookup;
                }
            }
            // --disambiguate는 네 자리부터 받는다. 세 자리 예시도 도달 가능한 커밋에서 찾는다.
            QByteArrayList Args = logOptions();
            Args << "--format=%H%x00%s%x00%at";
            Invocation Call;
            if( Name.size() == 3 ) {
                Args << "--all";
                Call = state_->call( Args );
            } else {
                auto Matches = state_->run( { "rev-parse", "--disambiguate=" + Hex }, Context );
                if( !Matches.HasValue() ) return Matches.Failure();
                if( Matches.Value().isEmpty() ) return Lookup;
                Args << "--no-walk" << "--stdin";
                Call = state_->call( Args );
                Call.input_ = Matches.Value();
            }
            auto Choices = RunGit( Info().program_, Call, Context );
            if( !Choices.HasValue() ) return Choices.Failure();
            auto Fields = Choices.Value().split( '\0' );
            for( int I = 0; I + 2 < Fields.size(); I += 3 ) {
                if( Fields[I].startsWith( Hex ) )
                    Lookup.choices_.append( CommitChoice{ ShortId( Fields[I] ), Fields[I], QString::fromUtf8( Fields[I + 1] ), seconds( Fields[I + 2] ) } );
            }
            if( Lookup.choices_.size() > 1 ) { Lookup.problem_ = CommitProblem::Ambiguous; return Lookup; }
            if( Lookup.choices_.size() == 1 ) { Id = Lookup.choices_.first().commit_; Lookup.choices_.clear(); }
        }
        if( !state_->valid( Id ) ) {
            auto Object = state_->run( { "rev-parse", "--verify", "--end-of-options", Name + "^{object}" }, Context, { 0, 1, 128 } );
            if( !Object.HasValue() ) return Object.Failure();
            if( state_->valid( Object.Value().trimmed() ) ) {
                Lookup.problem_ = CommitProblem::NotCommit;
                Lookup.choices_ = { CommitChoice{ Input, Object.Value().trimmed() } };
            }
            return Lookup;
        }
        auto Value = Read( Id, Context );
        if( !Value.HasValue() ) return Value.Failure();
        Lookup.commit_ = Value.Value();
        Lookup.problem_ = CommitProblem::None;
        return Lookup;
    }

    Result<storage::Unit> Repository::Log( const LogQuery& Query, const LogSink& Sink, const OperationContext& Context ) const
    {
        if( !Query.from_.isEmpty() && !state_->valid( Query.from_ ) ) return failure( code::CommitMissing );
        if( !validPath( Query.path_ ) ) return failure( code::PathMissing );
        auto Names = Refs( Context );
        if( !Names.HasValue() ) return Names.Failure();
        QHash<ObjectId, QList<Ref>> ById;
        for( const auto& R : std::as_const( Names.Value() ) ) ById[R.target_].append( R );
        const bool Follow = Query.follow_ && !Query.path_.isEmpty();
        const bool Search = !Query.text_.isEmpty();
        auto Args = logOptions();
        Args << "--date-order" << "--format=%x00" + Fields;
        if( !Query.contains_.isEmpty() ) {
            if( !hexId( Query.contains_ ) || Query.contains_.size() < 4 || Query.contains_.size() > Info().idLength_ ) return failure( code::ObjectMissing );
            Args << "--find-object=" + Query.contains_;
        }
        const bool AddedOnly = !Query.contains_.isEmpty() && Query.addedOnly_;
        if( AddedOnly || Follow ) Args << "--raw" << "--no-abbrev";
        // 병합에서 새로 정한 결과도 첫 부모와 비교한다. --first-parent는 곁가지 이력을 잃는다.
        if( Follow && Query.contains_.isEmpty() ) Args << "--diff-merges=first-parent";
        if( Follow && Info().partial_ ) Args << "--follow" << "-M100%";
        else if( Follow ) Args << "--follow" << "-M" << "--numstat";
        else if( Search && !AddedOnly ) Args << "--name-only";
        const auto OptionsEnd = Args.size();
        if( !Query.from_.isEmpty() ) Args << Query.from_;
        else {
            const auto Head = state_->run( { "rev-parse", "--verify", "-q", "HEAD^{commit}" }, Context, { 0, 1 } );
            if( !Head.HasValue() ) return Head.Failure();
            const auto Tip = Head.Value().trimmed();
            if( Tip.isEmpty() && ( !Query.allBranches_ || ById.isEmpty() ) ) return storage::Unit{};
            if( Query.allBranches_ ) Args << "--branches" << "--remotes" << "--tags";
            if( !Tip.isEmpty() ) Args << Tip;
        }
        QByteArray Input;
        if( !Query.path_.isValidUtf8() ) {
            // Windows의 유니코드 인수로 바꿀 수 없는 이름은 원래 바이트로 보낸다.
            if( Query.path_.contains( '\n' ) || Query.path_.contains( '\r' ) )
                return failure( code::PathMissing, storage::ErrorCategory::Unsupported, DisplayPath( Query.path_ ) );
            Args << "--stdin";
            Input = "--\n" + Query.path_ + '\n';
        } else {
            Args << "--";
            if( !Query.path_.isEmpty() ) Args << Query.path_;
        }

        bool Emitted = false;
        auto Run = [&]() -> Result<storage::Unit> {
            // git log의 --grep과 --author와 경로 조건은 서로 AND다. 경로·제목·작성자·번호의 OR는
            // git이 보낸 NUL 필드에서만 리터럴로 비교한다. 경로 안의 개행도 레코드 구분자가 아니다.
            QByteArray Buffer;
            QByteArrayList Header;
            QList<LogRow> Page;
            LogRow Row;
            bool InHeader = false, HasRow = false, Match = false, Halted = false;
            bool Added = false;
            int RawPaths = 0, StatPaths = 0;
            char Status = 0;
            auto Matches = [&]( const QString& Value ) { return Value.contains( Query.text_, Qt::CaseInsensitive ); };
            auto Flush = [&] {
                if( !Page.isEmpty() ) {
                    Halted = !Sink( Page );
                    Page.clear();
                    Emitted = true;
                }
                return !Halted;
            };
            auto Finish = [&] {
                if( HasRow && Match && ( !AddedOnly || Added ) ) {
                    if( Follow && !Row.oldPath_.isEmpty() && !Row.commit_.parents_.isEmpty() ) {
                        Row.previousCommit_ = Row.commit_.parents_.front();
                        Row.previousPath_ = Row.oldPath_;
                    }
                    Page.append( std::move( Row ) );
                }
                Added = false;
                RawPaths = StatPaths = 0;
                Row = {};
                HasRow = false;
                return ( Emitted && Page.size() < 128 ) || Flush();
            };
            auto Token = [&]( const QByteArray& Value ) {
                if( InHeader ) {
                    Header.append( Value );
                    if( Header.size() == 9 ) {
                        Row.commit_ = parseCommit( Header );
                        Row.refs_ = ById.value( Row.commit_.id_ );
                        Match = !Search || Matches( Row.commit_.author_ ) || Matches( Row.commit_.authorMail_ )
                            || Matches( Row.commit_.subject_ ) || Matches( QString::fromLatin1( Row.commit_.id_ ) );
                        HasRow = true;
                        InHeader = false;
                        Header.clear();
                        if( !Follow && !AddedOnly && Match ) return Finish();
                    }
                } else if( Value.isEmpty() ) {
                    if( !Finish() ) return false;
                    InHeader = true;
                } else if( HasRow ) {
                    if( StatPaths ) {
                        return --StatPaths > 0 || Finish();
                    }
                    if( RawPaths ) {
                        if( Follow ) {
                            if( RawPaths == 2 ) {
                                Row.oldPath_ = Value;
                                Row.renamedFrom_ = DisplayPath( Value );
                            } else {
                                if( Status != 'A' && Status != 'R' && Status != 'C' ) Row.oldPath_ = Value;
                                if( Status != 'D' ) Row.newPath_ = Value;
                            }
                        }
                        --RawPaths;
                    } else if( ( Follow || AddedOnly ) && ( Value.startsWith( ':' ) || Value.startsWith( "\n:" ) ) ) {
                        const auto Meta = Value.trimmed().split( ' ' );
                        if( Meta.size() < 5 || Meta.last().isEmpty() ) return true;
                        Status = Meta.last().front();
                        RawPaths = Status == 'R' || Status == 'C' ? 2 : 1;
                        if( AddedOnly && Meta[3].startsWith( Query.contains_ ) && Meta[3] != Meta[2] ) Added = true;
                        if( Follow ) {
                            switch( Status ) {
                            case 'A': Row.kind_ = ChangeKind::Added; break;
                            case 'D': Row.kind_ = ChangeKind::Deleted; break;
                            case 'C': case 'R': Row.kind_ = ChangeKind::Renamed; break;
                            case 'T': Row.kind_ = ChangeKind::TypeChanged; break;
                            default: Row.kind_ = ChangeKind::Modified; break;
                            }
                        }
                        return true;
                    } else if( Follow ) {
                        const auto Tab = Value.indexOf( '\t' );
                        const auto End = Value.indexOf( '\t', Tab + 1 );
                        if( Tab < 0 || End < 0 ) return true;
                        Row.stats_ = Value[Tab + 1] == '-' ? LineStats::Binary : LineStats::Text;
                        if( Row.stats_ == LineStats::Text ) {
                            Row.added_ = Value.first( Tab ).trimmed().toInt();
                            Row.removed_ = Value.mid( Tab + 1, End - Tab - 1 ).toInt();
                        }
                        if( End + 1 == Value.size() ) StatPaths = 2;
                        else return Finish();
                        return true;
                    }
                    if( Search && Matches( DisplayPath( Value ) ) ) Match = true;
                    if( Follow ) {
                        if( Info().partial_ && !RawPaths ) return Finish();
                    } else if( Match && ( !AddedOnly || Added ) ) return Finish();
                }
                return true;
            };
            auto Call = state_->call( Args );
            Call.input_ = Input;
            Call.outputLimit_ = std::numeric_limits<qint64>::max();
            auto Done = StreamGit( Info().program_, Call, [&]( const QByteArray& Chunk ) {
                Buffer += Chunk;
                qsizetype Start = 0, End;
                while( ( End = Buffer.indexOf( '\0', Start ) ) >= 0 ) {
                    if( !Token( Buffer.mid( Start, End - Start ) ) ) return false;
                    Start = End + 1;
                }
                Buffer.remove( 0, Start );
                // 다음 출력까지 오래 걸려도 이미 완성된 행은 이번 조각에서 보낸다.
                return Flush();
            }, Context );
            if( !Done.HasValue() ) return Done.Failure();
            if( !Halted && Finish() ) Flush();
            return storage::Unit{};
        };
        auto Done = Run();
        if( !Done.HasValue() || Emitted || Query.contains_.isEmpty() ) return Done;

        // 곁가지에서 온 내용은 원래 커밋만 보인다. 삭제 등을 거르고도 결과가 없을 때만
        // 첫 부모와 대조해 충돌을 해결하면서 새로 만든 내용을 한 번 더 찾는다.
        Args.insert( OptionsEnd, "--diff-merges=first-parent" );
        // 별도의 출력 형식이 없으면 Git이 패치 본문까지 붙인다.
        if( !Follow && !AddedOnly && !Search ) Args.insert( OptionsEnd + 1, "--no-patch" );
        return Run();
    }
}
