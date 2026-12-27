#include "stdafx.h"
#include "gitFixture.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/git/core/gitProvider.hpp"
#include "UniqueLibs/git/core/gitInternal.hpp"
#include "UniqueLibs/git/core/gitBatch.hpp"
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "UniqueLibs/folderSize.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/archive/creationPlan.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <QtConcurrent>
#include <TlHelp32.h>
#include <Aclapi.h>
#include <Psapi.h>
#include <sddl.h>
#include <QStorageInfo>
#include <filesystem>
#include <random>

using namespace hc::git;
namespace Test = hc::test;

class GitCore final : public QObject
{
    Q_OBJECT
    QTemporaryDir area_;
private slots:
    void initTestCase();
    void addresses();
    void registry();
    void program();
    void history();
    void objects();
    void layouts();
    void changes();
    void guards();
    void provider();
    void web();
    void cancellation();
    void scale();
    void ownership();
    void otherVolume();
    void otherOwner();
    void concurrentRegistry();
    void sparseAndConflict();
    void filtered();
    void discovery();
    void localAliases();
    void reftable();
    void workIndex();
    void parallelReads();
    void reservedNames();
    void planningScale();
    void randomMerges();
    void filteredBatch();
    void missingLfs();
    void blobLimit();
    void fileHistory();
    void containsAndRecent();
    void containsMerges();
    void asyncRegistry();
    void releaseLatency();
    void branchedFile();
    void explicitReopen();
    void relativeFilter();
    void optionalFilter();
    void leadingSpace();
    void exitedWriter();
    void immediateLog();
    void mergePlanningScale();
    void registryReadRetry();
    void registryBoundedWrite();
    void registryDropNote();
    void selectionDates();
    void folderBytes();
    void workLfs();
    void ignoredAndCase();
    void resolvedMerge();
    void abbreviations();
};

void GitCore::initTestCase()
{
    QVERIFY( area_.isValid() );
    Test::IsolateGit();
    qputenv( "HC_GIT_RUNTIME_DIR", area_.filePath( "runtime" ).toUtf8() );
}

void GitCore::addresses()
{
    Location Root{ QUuid::createUuid().toString( QUuid::WithoutBraces ), QByteArray( 64, 'a' ) };
    const auto File = ChildOf( Root, "한글 \"\n%\xff", false );
    QCOMPARE( ParseLocation( ToLocator( File ) ), std::optional<Location>( File ) );
    QCOMPARE( ParentOf( File ), std::optional<Location>( Root ) );
    QVERIFY( !ParentOf( Root ) );
    QVERIFY( !ParseLocation( Address( Root ) + "%2e%2e" ) );
    QVERIFY( !ParseLocation( Address( Root ) + "a%2fb" ) );
    QCOMPARE( DisplayPath( "가 나" ), QStringLiteral( "가 나" ) );
    QCOMPARE( DisplayPath( "x\xff" ), "x%FF" );
}

void GitCore::registry()
{
    const auto Path = area_.filePath( "config/repositories.json" );
    Test::WriteFile( Path, R"({"trusted":[{"path":"C:/unsafe"}],"repositories":"broken"})" );
    RepositoryRegistry A( Path ), B( Path );
    QSignalSpy Changed( &B, &RepositoryRegistry::sigChanged );
    QVERIFY( !A.IsTrusted( "C:/unsafe" ) );
    const auto Id = A.Register( "C:/a", "C:/a/.git", "a" );
    QVERIFY( !Id.isEmpty() );
    QTRY_VERIFY( !Changed.isEmpty() );
    QCOMPARE( QDir( QFileInfo( Path ).absolutePath() ).entryList( { "*.broken-*" } ).size(), 1 );
    QCOMPARE( B.Register( "c:/a", "C:/a/.git", "a" ), Id );
    B.Trust( "C:/b" );
    for( int I = 1; I <= 21; ++I ) A.NoteOpened( Id, RecentCommit{ QByteArray::number( I ), "v", "refs/tags/v" } );
    QCOMPARE( A.Find( Id )->commits_.size(), 20 );
    QTRY_VERIFY( B.Find( Id ) && B.Find( Id )->commits_.size() == 20 );
    QVERIFY( A.IsTrusted( "c:/b" ) );
    QVERIFY( A.Move( Id, "C:/b", "C:/b/.git" ) );
    QCOMPARE( B.Opened( Id, "21" )->ref_, "refs/tags/v" );
    B.Forget( Id );
    QTRY_VERIFY( !A.Find( Id ) );
}

void GitCore::program()
{
    const QJsonObject Settings{ { "program", "path" }, { "programPath", Test::GitProgram() } };
    ForgetProgram();
    const auto Git = FindProgram( Settings, {} ).program_;
    QCOMPARE( Git.source_, ProgramSource::Chosen );
    QVERIFY( Git.version_ >= MinimumVersion() );
    const auto Before = StartedProcessCount();
    QCOMPARE( FindProgram( Settings, {} ).program_.path_, Git.path_ );
    QCOMPARE( StartedProcessCount(), Before );
    Invocation Call{ { "--version" }, area_.path() };
    Call.outputLimit_ = 1;
    QCOMPARE( RunGit( Git, Call, {} ).Failure().category_, hc::storage::ErrorCategory::BudgetExceeded );
    std::stop_source Stop;
    Stop.request_stop();
    hc::storage::OperationContext Context;
    Context.stopToken_ = Stop.get_token();
    QCOMPARE( RunGit( Git, Call, Context ).Failure().category_, hc::storage::ErrorCategory::Cancelled );
}

namespace
{
    QByteArray bytes( const QString& Path )
    {
        QFile F( Path );
        return F.open( QIODevice::ReadOnly ) ? F.readAll() : QByteArray();
    }

    QMap<QString, QPair<qint64, QDateTime>> snapshot( const QString& Path )
    {
        QMap<QString, QPair<qint64, QDateTime>> Items;
        QDirIterator Files( Path, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories );
        while( Files.hasNext() ) {
            const auto File = Files.nextFileInfo();
            Items.insert( File.filePath(), { File.size(), File.lastModified() } );
        }
        return Items;
    }

    QByteArray contents( const std::shared_ptr<hc::storage::IReadStream>& Stream )
    {
        QByteArray Out;
        for( ;; ) {
            auto Part = Stream->Read( 65536, {} ).get();
            if( !Part.HasValue() ) return {};
            Out.append( reinterpret_cast<const char*>( Part.Value().bytes_.data() ), Part.Value().bytes_.size() );
            if( Part.Value().eof_ ) return Out;
        }
    }

    void init( const QString& Path, bool Long = false )
    {
        QDir().mkpath( Path );
        Test::RunGit( Path, { "init", "-q", Long ? "--object-format=sha256" : "--object-format=sha1" } );
    }

    QByteArray indexTree( const QString& Path, const QByteArray& Index, const QString& Message )
    {
        Test::RunGit( Path, { "-c", "core.protectNTFS=false", "update-index", "-z", "--index-info" }, Index );
        Test::RunGit( Path, { "commit", "-qm", Message } );
        return Test::RunGit( Path, { "rev-parse", "HEAD" } ).trimmed();
    }
}

#define REQUIRE_RESULT( V ) do { if( !( V ).HasValue() ) QFAIL( ( ( V ).Failure().code_ + " " + ( V ).Failure().userAction_ ).c_str() ); } while( false )

void GitCore::history()
{
    const auto Dir = area_.filePath( "테스트 repo" );
    init( Dir );
    QVERIFY( ReadHeadLabel( *FindCandidate( Dir ) )->unborn_ );
    const QByteArray Text( "첫 줄\n둘째 줄\n" );
    Test::WriteFile( Dir + "/src/가 나", Text );
    const auto One = Test::Commit( Dir, "첫 [.*] 제목\n\n본문", 0 );
    Test::RunGit( Dir, { "mv", "src/가 나", "src/나 다" } );
    const auto Two = Test::Commit( Dir, "rename", 1, "새이름" );
    Test::RunGit( Dir, { "tag", "-a", "release", "-m", "tag text", One } );
    Test::RunGit( Dir, { "branch", "release", Two } );
    Test::RunGit( Dir, { "branch", "한글", One } );
    const auto Before = snapshot( Dir );
    const auto Index = bytes( Dir + "/.git/index" );
    const auto N = StartedProcessCount();
    auto Candidate = FindCandidate( Dir + "/src" );
    QVERIFY( Candidate && !Candidate->ownedByOther_ );
    QCOMPARE( ReadHeadLabel( *Candidate )->text_, "main" );
    QCOMPARE( StartedProcessCount(), N );
    qputenv( "GIT_DIR", "not-this-dir" );
    auto Open = Repository::Open( Dir + "/src", {}, {} );
    qunsetenv( "GIT_DIR" );
    REQUIRE_RESULT( Open );
    auto Repo = Open.Value();
    QCOMPARE( Repository::OpenId( Repo->Info().id_, {}, {} ).Value(), Repo );
    auto Lookup = Repo->Lookup( "release", {} );
    REQUIRE_RESULT( Lookup );
    QCOMPARE( Lookup.Value().problem_, CommitProblem::SameNameRefs );
    QCOMPARE( Lookup.Value().choices_.size(), 2 );
    QCOMPARE( Repo->Lookup( "refs/tags/release", {} ).Value().commit_->id_, One );
    QCOMPARE( Repo->Lookup( "한글", {} ).Value().commit_->body_, QStringLiteral( "본문" ) );
    QCOMPARE( Repo->Lookup( "releas", {} ).Value().choices_.size(), 1 );
    for( const auto& Name : { "-h", "xx xx", "main\nfoo" } )
        QCOMPARE( Repo->Lookup( Name, {} ).Value().problem_, CommitProblem::NotFound );
    const auto Entry = Repo->Entry( Two, "src/나 다", {} );
    REQUIRE_RESULT( Entry );
    QCOMPARE( Repo->Lookup( Entry.Value().id_, {} ).Value().problem_, CommitProblem::NotCommit );
    auto ShortBlob = Repo->Lookup( ShortId( Entry.Value().id_ ), {} );
    REQUIRE_RESULT( ShortBlob );
    QCOMPARE( ShortBlob.Value().problem_, CommitProblem::NotCommit );
    QVERIFY( !ShortBlob.Value().choices_.isEmpty() );
    QCOMPARE( ShortBlob.Value().choices_.first().commit_, Entry.Value().id_ );
    auto Blob = Repo->OpenBlob( Entry.Value().id_, {} );
    REQUIRE_RESULT( Blob );
    QCOMPARE( contents( Blob.Value() ), Test::RunGit( Dir, { "cat-file", "blob", Entry.Value().id_ } ) );
    QVERIFY( Blob.Value()->Seek( 2, {} ).get().HasValue() );
    QCOMPARE( contents( Blob.Value() ), Text.mid( 2 ) );
    QList<LogRow> Rows;
    auto Append = [&]( const QList<LogRow>& Page ) { Rows += Page; return true; };
    auto Log = Repo->Log( { Two, false, {}, "src/나 다", true }, Append, {} );
    REQUIRE_RESULT( Log );
    QCOMPARE( Rows.size(), 2 );
    QCOMPARE( Rows[0].renamedFrom_, QStringLiteral( "src/가 나" ) );
    QCOMPARE( Rows[1].added_, 2 );
    QCOMPARE( Rows[1].commit_.id_, One );
    for( const auto& Query : QStringList{ "[.*]", "새이름", ShortId( One ), "가 나" } ) {
        Rows.clear();
        auto Found = Repo->Log( { {}, false, Query }, Append, {} );
        REQUIRE_RESULT( Found );
        // 이전 경로는 파일을 만든 커밋과 이름을 바꾼 커밋 양쪽에 있다.
        const bool OldPath = Query == QStringLiteral( "가 나" );
        QCOMPARE( Rows.size(), OldPath ? 2 : 1 );
        QCOMPARE( Rows.first().commit_.id_, OldPath || Query == QStringLiteral( "새이름" ) ? Two : One );
        if( OldPath ) QCOMPARE( Rows.last().commit_.id_, One );
    }
    Rows.clear();
    LogQuery Contains;
    Contains.allBranches_ = true;
    Contains.contains_ = Entry.Value().id_;
    auto Containing = Repo->Log( Contains, Append, {} );
    REQUIRE_RESULT( Containing );
    QVERIFY( !Rows.isEmpty() );
    QCOMPARE( Rows.last().commit_.id_, One );
    int Calls = 0;
    QVERIFY( Repo->Log( {}, [&]( const auto& ) { ++Calls; return false; }, {} ).HasValue() );
    QCOMPARE( Calls, 1 );
    QCOMPARE( bytes( Dir + "/.git/index" ), Index );
    QCOMPARE( snapshot( Dir ), Before );
}

void GitCore::objects()
{
    const auto Dir = area_.filePath( "object-types" );
    init( Dir, true );
    Test::RunGit( Dir, { "config", "core.ignorecase", "false" } );
    const auto Parent = Test::Commit( Dir, "empty", 0 );
    const auto Data = Test::RunGit( Dir, { "hash-object", "-w", "--stdin" }, "../relative" ).trimmed();
    const auto Pointer = Test::RunGit( Dir, { "hash-object", "-w", "--stdin" },
        "version https://git-lfs.github.com/spec/v1\noid sha256:" + QByteArray( 64, 'a' ) + "\nsize 98765\n" ).trimmed();
    QByteArray Index;
    auto Add = [&]( const QByteArray& Mode, const QByteArray& Id, const QByteArray& Name ) { Index += Mode + ' ' + Id + '\t' + Name + '\0'; };
    Add( "160000", Parent, "submodule" );
    Add( "120000", Data, "symlink" );
    Add( "100755", Data, "exe" );
    Add( "100644", Pointer, "lfs" );
    for( auto Name : { "한글\n\" file", "not-utf8-\xff", "dir/a", "x", "X", "aux.md", "trailing.", "space ", "bad:name" } )
        Add( "100644", Data, Name );
    const auto Id = indexTree( Dir, Index, "objects" );
    Test::RunGit( Dir, { "config", "submodule.submodule.ignore", "all" } );
    auto Open = Repository::Open( Dir, {}, {} );
    REQUIRE_RESULT( Open );
    auto Repo = Open.Value();
    QCOMPARE( Repo->Info().idLength_, 64 );
    QVERIFY( Repo->Tree( Parent, {}, {} ).Value().isEmpty() );
    QCOMPARE( Repo->CountFiles( Id, {} ).Value(), 13 );
    QCOMPARE( Repo->Entry( Id, "submodule", {} ).Value().kind_, TreeKind::Submodule );
    QCOMPARE( Repo->Entry( Id, "symlink", {} ).Value().kind_, TreeKind::Link );
    QCOMPARE( Repo->Entry( Id, "exe", {} ).Value().kind_, TreeKind::Executable );
    QCOMPARE( Repo->Entry( Id, "한글\n\" file", {} ).Value().id_, Data );
    QCOMPARE( Repo->Entry( Id, "not-utf8-\xff", {} ).Value().id_, Data );
    QCOMPARE( contents( Repo->OpenBlob( Pointer, {} ).Value() ), Test::RunGit( Dir, { "cat-file", "blob", Pointer } ) );
    QCOMPARE( contents( Repo->OpenBlob( Data, {} ).Value() ), "../relative" );
    QList<LogRow> Rows;
    auto Log = Repo->Log( { Id, false, {}, "not-utf8-\xff", true }, [&]( const auto& Part ) { Rows += Part; return true; }, {} );
    REQUIRE_RESULT( Log );
    QCOMPARE( Rows.size(), 1 );
    QCOMPARE( Rows.front().commit_.id_, Id );
    auto PointerRead = Repo->OpenFiltered( Id, "lfs", {} );
    QVERIFY( !PointerRead.HasValue() );
    QCOMPARE( PointerRead.Failure().code_, code::LfsPointer );
    ObjectId Changed;
    const auto Changes = Repo->LastChanges( Id, {}, false, [&]( const auto& Items ) {
        for( const auto& Item : Items ) if( Item.path_ == "submodule" ) Changed = Item.commit_;
        return true;
    }, {} );
    REQUIRE_RESULT( Changes );
    QCOMPARE( Changed, Id );
    auto Provider = MakeProvider( Repo, Id );
    auto Root = Location{ Repo->Info().id_, Id };
    OperationContext Browse;
    Browse.freshEnumerationMetadata_ = Browse.allowUnavailableChildMetadata_ = true;
    const auto Processes = StartedProcessCount();
    auto Listing = Provider->Enumerate( ToLocator( Root ), Browse ).get();
    QCOMPARE( StartedProcessCount(), Processes );
    REQUIRE_RESULT( Listing );
    const auto Page = Listing.Value()->Next( 256, {} ).get();
    REQUIRE_RESULT( Page );
    QCOMPARE( Page.Value().entries_.size(), 13u );
    for( const auto& Item : Page.Value().entries_ ) {
        const auto Name = Item.hints_.at( "rawName" );
        if( Name == "submodule" ) {
            const auto Submodule = Provider->OpenRead( Item.id_, {} ).get();
            QVERIFY( !Submodule.HasValue() && Submodule.Failure().code_ == code::Submodule );
        } else if( Item.hints_.contains( "git.copyError" ) ) {
            OperationContext Copy;
            Copy.freshEnumerationMetadata_ = true;
            auto Stat = Provider->Stat( Item.id_, Copy ).get();
            QVERIFY( !Stat.HasValue() );
            QCOMPARE( Stat.Failure().code_, Name == "x" || Name == "X" ? "windows-name-collision" : "windows-name-invalid" );
        } else QVERIFY( Item.directory_ || Name == "symlink" || Name == "exe" || Name == "lfs" );
    }
}

void GitCore::layouts()
{
    const auto Dir = area_.filePath( "source" );
    init( Dir );
    Test::WriteFile( Dir + "/file", "remote only" );
    Test::WriteFile( Dir + "/before", "one\ntwo\nthree\n" );
    Test::WriteFile( Dir + "/same", "exact" );
    const auto Base = Test::Commit( Dir, "base", 0 );
    Test::RunGit( Dir, { "mv", "same", "exact" } );
    Test::RunGit( Dir, { "mv", "before", "after" } );
    Test::WriteFile( Dir + "/after", "one\ntwo\nfour\n" );
    const auto Head = Test::Commit( Dir, "second", 1 );
    Test::RunGit( Dir, { "config", "uploadpack.allowFilter", "true" } );
    const auto Url = QUrl::fromLocalFile( Dir ).toString( QUrl::FullyEncoded );
    Test::RunGit( Dir, { "worktree", "add", "-q", "-b", "other", "../linked" } );
    Test::RunGit( Dir, { "clone", "--bare", "-q", Url, "../bare" } );
    Test::RunGit( Dir, { "clone", "--depth=1", "-q", Url, "../shallow" } );
    Test::RunGit( Dir, { "clone", "--filter=blob:none", "--no-checkout", "-q", Url, "../partial" } );
    for( const auto& Layout : QStringList{ "linked", "bare", "shallow", "partial" } ) {
        const auto Folder = area_.filePath( Layout );
        const auto Before = snapshot( Folder );
        auto Open = Repository::Open( Folder, {}, {} );
        REQUIRE_RESULT( Open );
        auto Repo = Open.Value();
        QCOMPARE( Repo->Info().bare_, Layout == "bare" );
        QCOMPARE( Repo->Info().partial_, Layout == "partial" );
        QCOMPARE( Repo->Info().shallow_, Layout == "shallow" );
        QCOMPARE( Repo->Read( Head, {} ).Value().id_, Head );
        const auto Entry = Repo->Entry( Head, "file", {} );
        REQUIRE_RESULT( Entry );
        if( Layout == "partial" ) {
            QCOMPARE( Entry.Value().size_, -1 );
            const auto Missing = Repo->OpenBlob( Entry.Value().id_, {} );
            QVERIFY( !Missing.HasValue() );
            QCOMPARE( Missing.Failure().code_, code::ObjectMissing );
            const auto Delta = Repo->CommitChanges( Head, 0, {} );
            REQUIRE_RESULT( Delta );
            QCOMPARE( Delta.Value().size(), 3 );
            QCOMPARE( Delta.Value().front().stats_, LineStats::Unknown );
            auto Tree = Repo->TreeChanges( Base, Head, {} );
            REQUIRE_RESULT( Tree );
            QCOMPARE( Tree.Value().size(), 3 );
            auto Work = Repo->WorkChanges( Base, nullptr, {} );
            REQUIRE_RESULT( Work );
            for( const auto& Name : { "file", "after", "exact" } ) {
                QList<LogRow> Rows;
                auto Log = Repo->Log( { Head, false, {}, Name, true }, [&]( const auto& Part ) { Rows += Part; return true; }, {} );
                REQUIRE_RESULT( Log );
                QVERIFY( !Rows.isEmpty() );
                QCOMPARE( Rows.front().added_, -1 );
                QCOMPARE( Rows.front().stats_, LineStats::Unknown );
                if( QByteArray( Name ) == "exact" ) {
                    QCOMPARE( Rows.size(), 2 );
                    QCOMPARE( Rows.front().renamedFrom_, "same" );
                }
            }
        } else QCOMPARE( contents( Repo->OpenBlob( Entry.Value().id_, {} ).Value() ), "remote only" );
        QCOMPARE( snapshot( Folder ), Before );
    }
}

void GitCore::changes()
{
    const auto Dir = area_.filePath( "changes" );
    init( Dir );
    Test::WriteFile( Dir + "/old", "old\n" );
    Test::WriteFile( Dir + "/gone", "gone\n" );
    Test::WriteFile( Dir + "/common", "common\n" );
    const auto Root = Test::Commit( Dir, "root", 0 );
    Test::RunGit( Dir, { "switch", "-qc", "side" } );
    Test::WriteFile( Dir + "/side", "side\n" );
    const auto Side = Test::Commit( Dir, "side", 1 );
    Test::RunGit( Dir, { "switch", "-q", "main" } );
    Test::RunGit( Dir, { "mv", "old", "new" } );
    QVERIFY( QFile::remove( Dir + "/gone" ) );
    const auto Main = Test::Commit( Dir, "main", 2 );
    Test::RunGit( Dir, { "merge", "-q", "--no-ff", "-m", "merge", "side" } );
    const auto Merge = Test::RunGit( Dir, { "rev-parse", "HEAD" } ).trimmed();
    Test::RunGit( Dir, { "mv", "side", "work" } );
    Test::WriteFile( Dir + "/extra", "untracked" );
    Test::WriteFile( Dir + "/common", "new text\n" );
    const auto Before = snapshot( Dir );
    const auto Index = bytes( Dir + "/.git/index" );
    auto Open = Repository::Open( Dir, {}, {} );
    REQUIRE_RESULT( Open );
    auto Repo = Open.Value();
    const auto First = Repo->CommitChanges( Root, 0, {} );
    REQUIRE_RESULT( First );
    QCOMPARE( First.Value().size(), 3 );
    QCOMPARE( First.Value().first().kind_, ChangeKind::Added );
    QCOMPARE( First.Value().first().added_, 1 );
    const auto Changes = Repo->CommitChanges( Main, 0, {} );
    REQUIRE_RESULT( Changes );
    QCOMPARE( Changes.Value().size(), 2 );
    QCOMPARE( Changes.Value()[0].kind_, ChangeKind::Deleted );
    QCOMPARE( Changes.Value()[1].kind_, ChangeKind::Renamed );
    QCOMPARE( Changes.Value()[1].oldPath_, "old" );
    QCOMPARE( Changes.Value()[1].newSize_, 4 );
    QCOMPARE( Repo->CommitChanges( Merge, 0, {} ).Value().size(), 1 );
    QCOMPARE( Repo->CommitChanges( Merge, 1, {} ).Value().size(), 2 );
    QCOMPARE( Repo->TreeChanges( Side, Merge, {} ).Value().size(), 2 );
    int Other = 0;
    auto Work = Repo->WorkChanges( Merge, &Other, {} );
    REQUIRE_RESULT( Work );
    QCOMPARE( Other, 1 );
    QCOMPARE( Work.Value().size(), 2 );
    QVERIFY( std::any_of( Work.Value().begin(), Work.Value().end(), []( const auto& C ) { return C.kind_ == ChangeKind::Renamed; } ) );
    QHash<QByteArray, ObjectId> Last;
    auto Sink = [&]( const auto& Entries ) {
        for( const auto& Item : Entries ) Last.insert( Item.path_, Item.commit_ );
        return true;
    };
    QVERIFY( Repo->Tree( Merge, {}, {} ).HasValue() );
    const auto Count = StartedProcessCount();
    const auto Done = Repo->LastChanges( Merge, {}, false, Sink, {} );
    REQUIRE_RESULT( Done );
    QCOMPARE( Last.size(), 3 );
    QVERIFY( Repo->LastChanges( Merge, {}, false, Sink, {} ).HasValue() );
    QCOMPARE( StartedProcessCount() - Count, 1u );
    for( const auto& Path : { "common", "new", "side" } )
        QCOMPARE( Last.value( Path ), Test::RunGit( Dir, { "log", "-1", "--format=%H", Merge, "--", Path } ).trimmed() );
    QCOMPARE( bytes( Dir + "/.git/index" ), Index );
    QCOMPARE( snapshot( Dir ), Before );
}

void GitCore::guards()
{
    const auto Dir = area_.filePath( "guards" );
    init( Dir );
    Test::WriteFile( Dir + "/file", "data\n" );
    Test::WriteFile( Dir + "/.gitattributes", "file diff=trap filter=trap\n" );
    const auto Head = Test::Commit( Dir, "root", 0 );
    Test::WriteFile( Dir + "/file", "modified\n" );
    const auto Marker = Dir + "/executed";
    const auto Script = Dir + "/.git/hooks/trigger";
    Test::WriteFile( Script, "#!/bin/sh\necho executed >> '" + Marker.toUtf8() + "'\ncat\n" );
    Test::WriteFile( Dir + "/.git/hooks/post-index-change", bytes( Script ) );
    for( auto Key : { "core.fsmonitor", "diff.trap.textconv", "diff.external", "filter.trap.clean", "filter.trap.smudge", "filter.trap.process" } )
        Test::RunGit( Dir, { "config", Key, Script } );
    Test::RunGit( Dir, { "config", "filter.trap.required", "true" } );
    const auto Before = snapshot( Dir );
    const auto Index = bytes( Dir + "/.git/index" );
    auto Open = Repository::Open( Dir, {}, {} );
    REQUIRE_RESULT( Open );
    auto Repo = Open.Value();
    QVERIFY( Repo->Lookup( "HEAD", {} ).Value().commit_ );
    QVERIFY( Repo->Log( { Head, false, {}, "file", true }, []( const auto& ) { return true; }, {} ).HasValue() );
    QVERIFY( Repo->CommitChanges( Head, 0, {} ).HasValue() );
    const auto Work = Repo->WorkChanges( Head, nullptr, {} );
    REQUIRE_RESULT( Work );
    QCOMPARE( Work.Value().size(), 1 );
    QVERIFY( Work.Value().first().comparisonUnavailable_ );
    const auto Id = Repo->Entry( Head, "file", {} ).Value().id_;
    QCOMPARE( contents( Repo->OpenBlob( Id, {} ).Value() ), "data\n" );
    QVERIFY( !QFileInfo::exists( Marker ) );
    QCOMPARE( bytes( Dir + "/.git/index" ), Index );
    QCOMPARE( snapshot( Dir ), Before );
    // 같은 프로그램이 명시적 필터 요청에서는 실제로 실행되어야 차단 시험에 의미가 있다.
    Test::RunGit( Dir, { "config", "--unset", "filter.trap.process" } );
    Test::RunGit( Dir, { "-c", "core.fsmonitor=false", "cat-file", "--filters", "--path=file", Id } );
    QVERIFY( QFileInfo::exists( Marker ) );
}

void GitCore::provider()
{
    namespace Storage = hc::storage;
    namespace Jobs = hc::operations;
    const auto Dir = area_.filePath( "copy" );
    init( Dir );
    Test::WriteFile( Dir + "/folder/file.txt", QByteArray( "a\0b", 3 ) );
    Test::WriteFile( Dir + "/folder/next.txt", "two\n" );
    Test::WriteFile( Dir + "/folder/한 글/새 문서.txt", "nested\n" );
    const auto Head = Test::Commit( Dir, "files", 0 );
    const auto Before = snapshot( Dir );
    auto Open = Repository::Open( Dir, {}, {} );
    REQUIRE_RESULT( Open );
    const auto Repo = Open.Value();
    auto Provider = MakeProvider( Repo, Head );
    const Location Folder{ Repo->Info().id_, Head, "folder" };
    QHash<QByteArray, ObjectId> Recursive;
    auto Dates = Repo->LastChanges( Head, "folder", true, [&]( const QList<LastChange>& Changes ) {
        for( const auto& Change : Changes ) Recursive.insert( Change.path_, Change.commit_ );
        return true;
    }, {} );
    REQUIRE_RESULT( Dates );
    QCOMPARE( Recursive.value( "folder/한 글/새 문서.txt" ), Head );
    QCOMPARE( Recursive.value( "folder/한 글" ), Head );
    auto Selected = Provider->Resolve( ToLocator( Folder ), {} ).get();
    REQUIRE_RESULT( Selected );
    Storage::OperationContext Context;
    Context.freshEnumerationMetadata_ = true;
    auto Cursor = Provider->Enumerate( ToLocator( Folder ), Context ).get();
    REQUIRE_RESULT( Cursor );
    auto Page = Cursor.Value()->Next( 1, Context ).get();
    REQUIRE_RESULT( Page );
    QVERIFY( !Page.Value().end_ && Page.Value().verifiedChildMetadata_ );
    const auto& Entry = Page.Value().entries_.front();
    QCOMPARE( Entry.modifiedUtcMs_, Repo->Read( Head, {} ).Value().committed_.toMSecsSinceEpoch() );
    QVERIFY( Provider->Stat( Entry.id_, Context ).get().HasValue() );
    auto Stale = Entry.id_;
    Stale.revision_->token_ = "wrong";
    QVERIFY( !Provider->OpenRead( Stale, {} ).get().HasValue() );
    Jobs::FileOperationRequest Request;
    Request.sources_.push_back( { Selected.Value(), Provider, {} } );
    const auto Out = area_.filePath( "out" );
    QVERIFY( QDir().mkpath( Out ) );
    Request.destination_ = { Storage::LocatorKind::Local, Out.toStdString() };
    Request.destinationWriter_ = Storage::MakeNativeWritableStorage( Storage::LocatorKind::Local,
        Storage::MakeNativeReadProvider( Storage::LocatorKind::Local ) );
    Jobs::FileJobService Service( Jobs::FileJobService::Events(), area_.filePath( "journal" ), false, false, 1 );
    Service.Attach();
    Service.Recovered().waitForFinished();
    auto Job = Jobs::PrepareFileOperation( Request );
    REQUIRE_RESULT( Job );
    auto Submitted = Service.Submit( std::move( Job.Value() ) );
    REQUIRE_RESULT( Submitted );
    auto Result = Submitted.Value().completion_.get();
    Service.Detach();
    if( Result.snapshot_.error_ ) QFAIL( Result.snapshot_.error_->code_.c_str() );
    QCOMPARE( Result.snapshot_.state_, Jobs::JobState::Completed );
    for( const auto& Name : QStringList{ "file.txt", "next.txt", "한 글/새 문서.txt" } )
        QCOMPARE( bytes( Out + "/folder/" + Name ), Test::RunGit( Dir, { "cat-file", "blob", "HEAD:folder/" + Name } ) );
    hc::archive::PlanRequest Plan;
    Plan.format_ = "zip";
    Plan.destination_ = { Storage::LocatorKind::Local, ( Out + "/files.zip" ).toStdString() };
    Plan.sources_ = Request.sources_;
    hc::archive::CreationPlanner Planner( std::move( Plan ) );
    for( int I = 0; I < 100; ++I ) {
        const auto Step = Planner.Advance( {} );
        if( Step.error_ ) QFAIL( Step.error_->code_.c_str() );
        if( Step.next_ == Jobs::JobState::Completed ) break;
    }
    const auto Output = Planner.Take();
    QCOMPARE( Output.size(), 1u );
    QVERIFY( Output[0].entries_.size() >= 3 );
    bool Nested = false;
    for( const auto& Entry : Output[0].entries_ ) {
        if( Entry.source_.entry_.directory_ ) continue;
        const auto Resource = Entry.source_.entry_.id_;
        auto Read = Entry.source_.reader_->OpenRead( Resource, {} ).get();
        REQUIRE_RESULT( Read );
        const auto Location = ParseLocation( Entry.source_.entry_.locator_ );
        QVERIFY( Location );
        if( Location->path_ == "folder/한 글/새 문서.txt" ) Nested = true;
        QCOMPARE( contents( Read.Value() ), Test::RunGit( Dir, { "cat-file", "blob", "HEAD:" + DisplayPath( Location->path_ ) } ) );
    }
    QVERIFY( Nested );
    QCOMPARE( snapshot( Dir ), Before );
}

void GitCore::web()
{
    const auto Dir = area_.filePath( "web" );
    init( Dir );
    const auto Head = Test::Commit( Dir, "root", 0 );
    const auto Repo = Repository::Open( Dir, {}, {} ).Value();
    for( const auto& Pair : QList<QPair<QString, QString>>{
            { "git@github.com:owner/name.git", "https://github.com/owner/name/commit/" },
            { "https://login:secret@gitlab.com/team/repo.git", "https://gitlab.com/team/repo/-/commit/" },
            { "ssh://git@bitbucket.org/group/repo", "https://bitbucket.org/group/repo/commits/" },
            { "git@gitea.test:org/repo.git", "https://gitea.test/org/repo/commit/" } } ) {
        Test::RunGit( Dir, { "config", "remote.origin.url", Pair.first } );
        QCOMPARE( Repo->WebAddress( Head, {}, {} ).Value(), Pair.second + QString::fromLatin1( Head ) );
        QVERIFY( Repo->WebAddress( Head, "one two", {} ).Value().endsWith( "/one%20two" ) );
    }
    Test::RunGit( Dir, { "config", "remote.origin.url", "ssh://unknown.test/team/repo" } );
    QVERIFY( Repo->WebAddress( Head, {}, {} ).Value().isEmpty() );
}

namespace
{
    QSet<DWORD> gitChildren()
    {
        QSet<DWORD> Found;
        HANDLE Snap = CreateToolhelp32Snapshot( TH32CS_SNAPPROCESS, 0 );
        if( Snap == INVALID_HANDLE_VALUE ) return Found;
        PROCESSENTRY32W Entry{};
        Entry.dwSize = sizeof Entry;
        QMultiHash<DWORD, DWORD> Parents;
        if( Process32FirstW( Snap, &Entry ) ) do {
            if( !wcsicmp( Entry.szExeFile, L"git.exe" ) ) Parents.insert( Entry.th32ParentProcessID, Entry.th32ProcessID );
        } while( Process32NextW( Snap, &Entry ) );
        CloseHandle( Snap );
        auto Queue = Parents.values( GetCurrentProcessId() );
        while( !Queue.isEmpty() ) {
            const auto Pid = Queue.takeFirst();
            if( Found.contains( Pid ) ) continue;
            Found.insert( Pid );
            Queue.append( Parents.values( Pid ) );
        }
        return Found;
    }
}

void GitCore::cancellation()
{
    const auto Dir = area_.filePath( "large" );
    init( Dir );
    QFile Big( Dir + "/large" );
    QVERIFY( Big.open( QIODevice::WriteOnly ) && Big.resize( 200LL * 1024 * 1024 ) );
    Big.close();
    const auto Id = Test::RunGit( Dir, { "hash-object", "-w", "large" } ).trimmed();
    const auto Small = Test::RunGit( Dir, { "hash-object", "-w", "--stdin" }, "after" ).trimmed();
    const auto Before = snapshot( Dir );
    QSet<DWORD> Pids;
    {
        auto Open = Repository::Open( Dir, {}, {} );
        REQUIRE_RESULT( Open );
        auto Repo = Open.Value();
        auto First = Repo->OpenBlob( Small, {} );
        REQUIRE_RESULT( First );
        Pids = gitChildren();
        QVERIFY( !Pids.isEmpty() );
        const auto Count = StartedProcessCount();
        std::stop_source Source;
        OperationContext Context;
        Context.stopToken_ = Source.get_token();
        auto Future = QtConcurrent::run( [=] { return Repo->OpenBlob( Id, Context ); } );
        QTest::qSleep( 50 );
        Source.request_stop();
        const auto Read = Future.result();
        QVERIFY( !Read.HasValue() );
        QCOMPARE( Read.Failure().category_, hc::storage::ErrorCategory::Cancelled );
        QCOMPARE( contents( Repo->OpenBlob( Small, {} ).Value() ), "after" );
        QCOMPARE( StartedProcessCount() - Count, 1u );
        Pids.unite( gitChildren() );
        auto PrivateBytes = [] {
            PROCESS_MEMORY_COUNTERS_EX Data{};
            Data.cb = sizeof Data;
            return K32GetProcessMemoryInfo( GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>( &Data ), sizeof Data )
                ? Data.PrivateUsage : SIZE_T{};
        };
        const auto Base = PrivateBytes();
        QVERIFY( Base > 0 );
        auto Peak = Base;
        std::atomic_bool Pause = false, Waiting = false;
        OperationContext Copy;
        Copy.pauseRequested_ = [&] {
            if( !Pause.load() ) return false;
            Waiting = true;
            return true;
        };
        Copy.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds( 30 );
        auto Large = QtConcurrent::run( [=] { return Repo->OpenBlob( Id, Copy ); } );
        QTest::qSleep( 30 );
        Pause = true;
        while( !Waiting && !Large.isFinished() ) {
            Peak = std::max( Peak, PrivateBytes() );
            QTest::qSleep( 2 );
        }
        const bool Paused = Waiting && !Large.isFinished();
        OperationContext Preview;
        Preview.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds( 2 );
        const auto Other = Repo->OpenBlob( Small, Preview );
        Pause = false;
        while( !Large.isFinished() ) {
            Peak = std::max( Peak, PrivateBytes() );
            QTest::qSleep( 2 );
        }
        auto BigRead = Large.result();
        REQUIRE_RESULT( BigRead );
        QVERIFY( Paused );
        REQUIRE_RESULT( Other );
        QCOMPARE( contents( Other.Value() ), "after" );
        Peak = std::max( Peak, PrivateBytes() );
        qInfo() << "200 MiB private growth KiB" << ( Peak - Base ) / 1024;
        QVERIFY( Peak - Base <= 32 * 1024 * 1024 );
        QCOMPARE( static_cast<SizedStream*>( BigRead.Value().get() )->Size(), 200LL * 1024 * 1024 );
        QVERIFY( BigRead.Value()->Seek( 200LL * 1024 * 1024 - 10, {} ).get().HasValue() );
        QCOMPARE( contents( BigRead.Value() ), QByteArray( 10, 0 ) );
        QVERIFY( BigRead.Value()->Seek( 0, {} ).get().HasValue() );
        QCOMPARE( BigRead.Value()->Read( 16, {} ).get().Value().bytes_.size(), 16u );
    }
    for( const auto Pid : std::as_const( Pids ) ) {
        HANDLE Process = OpenProcess( SYNCHRONIZE, FALSE, Pid );
        if( Process ) {
            const auto State = WaitForSingleObject( Process, 3000 );
            CloseHandle( Process );
            QCOMPARE( State, DWORD( WAIT_OBJECT_0 ) );
        }
    }
    QCOMPARE( snapshot( Dir ), Before );
}

void GitCore::scale()
{
    const auto Dir = area_.filePath( "scale" );
    init( Dir );
    const auto Blob = Test::RunGit( Dir, { "hash-object", "-w", "--stdin" }, "abc" ).trimmed();
    QByteArray Entries;
    for( int I = 0; I < 10000; ++I )
        Entries += "100644 blob " + Blob + "\tfile-" + QByteArray::number( I ) + '\0';
    const auto Folder = Test::RunGit( Dir, { "mktree", "-z" }, Entries ).trimmed();
    QByteArray Folders;
    for( int I = 0; I < 10; ++I ) Folders += "040000 tree " + Folder + "\td" + QByteArray::number( I ) + '\0';
    const auto Tree = Test::RunGit( Dir, { "mktree", "-z" }, Folders ).trimmed();
    const auto Head = Test::RunGit( Dir, { "commit-tree", Tree, "-m", "100000" } ).trimmed();
    Test::RunGit( Dir, { "update-ref", "HEAD", Head } );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    OperationContext Context;
    Context.workerRead_ = true;
    Context.freshEnumerationMetadata_ = Context.allowUnavailableChildMetadata_ = true;
    auto Provider = MakeProvider( Repo, Head );
    const auto At = ToLocator( { Repo->Info().id_, Head, "d0" } );
    auto Start = StartedProcessCount();
    QElapsedTimer Timer;
    Timer.start();
    QCOMPARE( Repo->CountFiles( Head, {} ).Value(), 100000 );
    qInfo() << "count 100000 ms" << Timer.restart() << "processes" << StartedProcessCount() - Start;
    Start = StartedProcessCount();
    auto Items = Repo->Tree( Head, "d0", {} );
    REQUIRE_RESULT( Items );
    QCOMPARE( Items.Value().size(), 10000 );
    qInfo() << "tree 10000 ms" << Timer.restart() << "processes" << StartedProcessCount() - Start;
    Start = StartedProcessCount();
    QList<double> Times;
    std::vector<hc::storage::EntrySnapshot> Selected;
    for( int Run = 0; Run < 20; ++Run ) {
        Selected.clear();
        Timer.restart();
        auto Cursor = Provider->Enumerate( At, Context ).get();
        REQUIRE_RESULT( Cursor );
        for( ;; ) {
            auto Page = Cursor.Value()->Next( 256, Context ).get();
            REQUIRE_RESULT( Page );
            for( auto& Entry : Page.Value().entries_ ) Selected.push_back( std::move( Entry ) );
            if( Page.Value().end_ ) break;
        }
        Times.append( Timer.nsecsElapsed() / 1.e6 );
        QCOMPARE( Selected.size(), 10000u );
    }
    const auto First = Times.first();
    std::sort( Times.begin(), Times.end() );
    qInfo() << "enumerate 10000 first/p95 ms" << First << Times[18] << "processes" << StartedProcessCount() - Start;
    Start = StartedProcessCount();
    Timer.restart();
    const auto Out = area_.filePath( "copies" );
    QVERIFY( QDir().mkpath( Out ) );
    for( const auto& Entry : Selected ) {
        auto Read = Provider->OpenRead( Entry.id_, Context ).get();
        REQUIRE_RESULT( Read );
        const auto Data = contents( Read.Value() );
        QCOMPARE( Data, "abc" );
        QFile Destination( Out + '/' + QString::fromStdString( Entry.name_ ) );
        QVERIFY( Destination.open( QIODevice::WriteOnly | QIODevice::NewOnly ) );
        QCOMPARE( Destination.write( Data ), 3 );
    }
    qInfo() << "copy 10000 ms" << Timer.elapsed() << "processes" << StartedProcessCount() - Start;
    QCOMPARE( StartedProcessCount() - Start, 1u );
}

void GitCore::ownership()
{
    const auto Dir = area_.filePath( "owner" );
    init( Dir );
    QVERIFY( !FindCandidate( Dir )->ownedByOther_ );
    QCOMPARE( Test::RunGit( Dir, { "rev-parse", "--is-inside-work-tree" } ).trimmed(), "true" );
    BYTE Sid[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof Sid;
    QVERIFY( CreateWellKnownSid( WinBuiltinAdministratorsSid, nullptr, Sid, &Size ) );
    auto Path = QDir::toNativeSeparators( Dir + "/.git" ).toStdWString();
    const auto Error = SetNamedSecurityInfoW( Path.data(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION,
                                              Sid, nullptr, nullptr, nullptr );
    if( Error != ERROR_SUCCESS ) {
        qInfo() << "Administrators owner change unavailable, Windows" << Error;
        return;
    }
    QProcess Probe;
    Probe.setWorkingDirectory( Dir );
    Probe.start( Test::GitProgram(), { "rev-parse", "--is-inside-work-tree" } );
    QVERIFY( Probe.waitForFinished() );
    const auto Candidate = FindCandidate( Dir );
    QCOMPARE( Candidate->ownedByOther_, Probe.exitCode() != 0 );
    qInfo() << "Administrators owned fixture, Git permits" << ( Probe.exitCode() == 0 );
    if( Candidate->ownedByOther_ ) {
        const auto Before = StartedProcessCount();
        auto Blocked = Repository::Open( Dir, {}, {} );
        QVERIFY( !Blocked.HasValue() && Blocked.Failure().code_ == code::Untrusted );
        QCOMPARE( StartedProcessCount(), Before );
        RepositoryRegistry::Shared().Trust( Dir );
        QVERIFY( Repository::Open( Dir, {}, {} ).HasValue() );
        RepositoryRegistry::Shared().Distrust( Dir );
    }
}

namespace
{
    struct TrustFixture
    {
        ObjectId first_, head_;
        QByteArray committed_;
    };

    TrustFixture makeTrustFixture( const QString& Dir )
    {
        init( Dir );
        const auto File = Dir + "/sample.bin";
        Test::WriteFile( File, "initial" );
        const auto First = Test::Commit( Dir, "first", 0 );
        Test::WriteFile( File, QByteArray::fromHex( "00ff410d0a0080" ) );
        const auto Head = Test::Commit( Dir, "binary", 1 );
        const auto Expected = Test::RunGit( Dir, { "cat-file", "blob", "HEAD:sample.bin" } );

        // 작업 파일을 그대로 복사해도 통과하는 시험이 되지 않게 한다.
        Test::WriteFile( File, "different working copy" );
        return { First, Head, Expected };
    }

    void verifyTrustFlow( const QString& Dir, const TrustFixture& Fixture, const QString& Owner = {} )
    {
        namespace Storage = hc::storage;
        namespace Jobs = hc::operations;
        const QJsonObject Settings{ { "program", "path" }, { "programPath", Test::GitProgram() } };
        auto& Registry = RepositoryRegistry::Shared();
        QVERIFY( !Registry.IsTrusted( Dir ) );

        // 캐시가 있어도 신뢰 검사보다 버전 확인을 먼저 한 회귀를 놓치지 않는다.
        ForgetProgram();
        const auto Before = StartedProcessCount();
        const auto Candidate = FindCandidate( Dir );
        QVERIFY( Candidate && Candidate->ownedByOther_ );
        if( !Owner.isEmpty() ) QCOMPARE( Candidate->ownerName_, Owner );
        const auto Blocked = Repository::Open( Dir, Settings, {} );
        QCOMPARE( StartedProcessCount(), Before );
        QVERIFY( !Blocked.HasValue() );
        QCOMPARE( Blocked.Failure().code_, code::Untrusted );

        QVERIFY( Registry.Trust( Dir ) );
        auto Revoke = qScopeGuard( [&] { Registry.Distrust( Dir ); } );
        const auto Index = bytes( Dir + "/.git/index" );
        QVERIFY( !Index.isEmpty() );
        auto Open = Repository::Open( Dir, Settings, {} );
        REQUIRE_RESULT( Open );
        auto Repo = Open.Value();
        QCOMPARE( Repo->Info().program_.source_, ProgramSource::Chosen );
        QVERIFY( StartedProcessCount() > Before );
        QList<ObjectId> History;
        const auto Log = Repo->Log( {}, [&]( const QList<LogRow>& Page ) {
            for( const auto& Row : Page ) History.append( Row.commit_.id_ );
            return true;
        }, {} );
        REQUIRE_RESULT( Log );
        QCOMPARE( History, QList<ObjectId>( { Fixture.head_, Fixture.first_ } ) );
        auto Tree = Repo->Tree( Fixture.head_, {}, {} );
        REQUIRE_RESULT( Tree );
        QCOMPARE( Tree.Value().size(), 1 );
        QCOMPARE( Tree.Value().front().name_, "sample.bin" );
        QCOMPARE( Tree.Value().front().size_, Fixture.committed_.size() );

        auto Provider = MakeProvider( Repo, Fixture.head_ );
        auto Source = Provider->Resolve( ToLocator( { Repo->Info().id_, Fixture.head_, "sample.bin", false } ), {} ).get();
        REQUIRE_RESULT( Source );
        QTemporaryDir Out;
        QVERIFY( Out.isValid() );
        Jobs::FileOperationRequest Request;
        Request.sources_.push_back( { Source.Value(), Provider, {} } );
        Request.destination_ = { Storage::LocatorKind::Local, Out.path().toStdString() };
        Request.destinationWriter_ = Storage::MakeNativeWritableStorage( Storage::LocatorKind::Local,
            Storage::MakeNativeReadProvider( Storage::LocatorKind::Local ) );
        auto Job = Jobs::PrepareFileOperation( std::move( Request ) );
        REQUIRE_RESULT( Job );
        auto& Task = Job.Value().task_;
        auto Cancel = qScopeGuard( [&] { Task->Finalize( Jobs::JobState::Cancelled ); } );
        Jobs::JobStepContext Context;
        Context.operation_.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds( 30 );
        Jobs::JobState State = Jobs::JobState::Preparing;
        while( !Jobs::IsTerminal( State ) ) {
            const auto Step = Task->Advance( Context );
            if( Step.error_ ) QFAIL( Step.error_->code_.c_str() );
            QVERIFY( !Step.interaction_ );
            State = Step.next_;
            Context.committing_ = State == Jobs::JobState::Committing;
        }
        Cancel.dismiss();
        QVERIFY( Task->Finalize( State ).empty() );
        QCOMPARE( State, Jobs::JobState::Completed );
        QCOMPARE( bytes( Out.filePath( "sample.bin" ) ), Fixture.committed_ );

        int Untracked = -1;
        const auto Work = Repo->WorkChanges( Fixture.head_, &Untracked, {} );
        REQUIRE_RESULT( Work );
        QCOMPARE( Untracked, 0 );
        QCOMPARE( Work.Value().size(), 1 );
        QCOMPARE( Work.Value().front().kind_, ChangeKind::Modified );
        QCOMPARE( Work.Value().front().newPath_, "sample.bin" );
        QCOMPARE( bytes( Dir + "/.git/index" ), Index );

        // 상시 프로세스가 떠 있는 동안 이름을 바꿔 보고 원래 경로에서 신뢰 철회를 검증한다.
        const auto Moved = Dir + "-renamed";
        QVERIFY( QDir().rename( Dir, Moved ) );
        QVERIFY( QDir().rename( Moved, Dir ) );
        QVERIFY( Registry.Distrust( Dir ) );
        Revoke.dismiss();
        QVERIFY( !Registry.IsTrusted( Dir ) );
        const auto After = StartedProcessCount();
        const auto Again = Repository::Open( Dir, Settings, {} );
        const auto ById = Repository::OpenId( Repo->Info().id_, Settings, {} );
        QCOMPARE( StartedProcessCount(), After );
        QVERIFY( !Again.HasValue() && Again.Failure().code_ == code::Untrusted );
        QVERIFY( !ById.HasValue() && ById.Failure().code_ == code::Untrusted );
    }

    DWORD setFixtureOwner( const QString& Dir, PSID Owner )
    {
        // 소유권 설정 호출에만 권한을 켜고 Git 자식을 만들기 전에 원래 상태를 복원한다.
        HANDLE Token = nullptr;
        if( !OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES, &Token ) ) return GetLastError();
        auto Close = qScopeGuard( [&] { CloseHandle( Token ); } );
        TOKEN_PRIVILEGES Enable{}, Previous{};
        Enable.PrivilegeCount = 1;
        if( !LookupPrivilegeValueW( nullptr, L"SeRestorePrivilege", &Enable.Privileges[0].Luid ) ) return GetLastError();
        Enable.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        DWORD Size = sizeof Previous;
        SetLastError( ERROR_SUCCESS );
        if( !AdjustTokenPrivileges( Token, FALSE, &Enable, sizeof Previous, &Previous, &Size ) ) return GetLastError();
        const auto Error = GetLastError();
        if( Error != ERROR_SUCCESS ) return Error;
        auto Restore = qScopeGuard( [&] { AdjustTokenPrivileges( Token, FALSE, &Previous, 0, nullptr, nullptr ); } );
        auto Path = QDir::toNativeSeparators( Dir + "/.git" ).toStdWString();
        return SetNamedSecurityInfoW( Path.data(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, Owner, nullptr, nullptr, nullptr );
    }
}

void GitCore::otherVolume()
{
    const auto Root = QDir::fromNativeSeparators( qEnvironmentVariable( "HC_TEST_GIT_VOLUME" ) );
    if( Root.isEmpty() ) QSKIP( "HC_TEST_GIT_VOLUME is unset (exFAT VM only)" );
    QVERIFY( Root.size() == 3 && Root.endsWith( ":/" ) && localGitPath( Root ) );
    const QStorageInfo Volume( Root );
    QVERIFY( Volume.isValid() && Volume.isReady() && !Volume.isReadOnly() );
    QCOMPARE( Volume.fileSystemType().toLower(), "exfat" );
    const auto Local = area_.filePath( "volume-source" );
    const auto Fixture = makeTrustFixture( Local );
    QTemporaryDir Trial( Root + "hc-git-volume-XXXXXX" );
    QVERIFY( Trial.isValid() );
    const auto Dir = Trial.filePath( "repo" );
    // exFAT에는 소유자 정보가 없으므로 저장소를 준비할 때까지는 로컬 볼륨에서만 Git을 실행한다.
    std::error_code Error;
    std::filesystem::copy( QDir( Local ).filesystemPath(), QDir( Dir ).filesystemPath(), std::filesystem::copy_options::recursive, Error );
    QVERIFY2( !Error, Error.message().c_str() );
    verifyTrustFlow( Dir, Fixture );
}

void GitCore::otherOwner()
{
    const auto Sid = qEnvironmentVariable( "HC_TEST_GIT_OWNER" );
    if( Sid.isEmpty() ) QSKIP( "HC_TEST_GIT_OWNER is unset (elevated VM only)" );
    PSID Owner = nullptr;
    QVERIFY( ConvertStringSidToSidW( reinterpret_cast<LPCWSTR>( Sid.utf16() ), &Owner ) );
    auto FreeOwner = qScopeGuard( [&] { LocalFree( Owner ); } );
    const auto Dir = area_.filePath( "other-owner" );
    const auto Fixture = makeTrustFixture( Dir );
    auto Path = QDir::toNativeSeparators( Dir + "/.git" ).toStdWString();
    PSID Original = nullptr;
    PSECURITY_DESCRIPTOR Descriptor = nullptr;
    QCOMPARE( GetNamedSecurityInfoW( Path.data(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &Original,
                                    nullptr, nullptr, nullptr, &Descriptor ), DWORD( ERROR_SUCCESS ) );
    auto FreeDescriptor = qScopeGuard( [&] { LocalFree( Descriptor ); } );
    QVERIFY( Original && !EqualSid( Original, Owner ) );
    QCOMPARE( setFixtureOwner( Dir, Owner ), DWORD( ERROR_SUCCESS ) );
    verifyTrustFlow( Dir, Fixture, Sid );
    QCOMPARE( setFixtureOwner( Dir, Original ), DWORD( ERROR_SUCCESS ) );
}

void GitCore::concurrentRegistry()
{
    QTemporaryDir Trial( area_.filePath( "registry-XXXXXX" ) );
    QVERIFY( Trial.isValid() );
    const auto File = Trial.filePath( "concurrent.json" );
    RepositoryRegistry Registry( File );
    QSignalSpy Changed( &Registry, &RepositoryRegistry::sigChanged );
    QProcess One, Two;
    One.start( QCoreApplication::applicationFilePath(), { "register", File, "C:/repo1" } );
    Two.start( QCoreApplication::applicationFilePath(), { "register", File, "C:/repo2" } );
    QVERIFY( One.waitForFinished() && Two.waitForFinished() );
    QCOMPARE( One.exitCode(), 0 );
    QCOMPARE( Two.exitCode(), 0 );
    QTRY_VERIFY( Changed.size() > 0 );
    QTRY_COMPARE( Registry.Repositories().size(), 2 );
    QVERIFY( Registry.Trust( "C:/stable" ) );
    std::array<QProcess, 8> Writers;
    for( int I = 0; I < Writers.size(); ++I )
        Writers[I].start( QCoreApplication::applicationFilePath(), { "registerMany", File, "C:/writer" + QString::number( I ) } );
    int Reads = 0, Lost = 0;
    while( std::any_of( Writers.begin(), Writers.end(), []( auto& P ) { return P.state() != QProcess::NotRunning; } ) ) {
        if( !Registry.IsTrusted( "C:/stable" ) ) ++Lost;
        ++Reads;
        QTest::qWait( 1 );
    }
    for( auto& Writer : Writers ) {
        const auto Errors = Writer.readAllStandardError();
        QVERIFY2( Writer.exitCode() == 0, Errors.constData() );
    }
    QCOMPARE( Lost, 0 );
    QTRY_COMPARE( Registry.Repositories().size(), 322 );
    qInfo() << "registry 8 writers x40 reads" << Reads;
    const auto Native = QDir::toNativeSeparators( File ).toStdWString();
    auto Held = CreateFileW( Native.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr );
    QVERIFY( Held != INVALID_HANDLE_VALUE );
    const bool Saved = Registry.Distrust( "C:/stable" );
    CloseHandle( Held );
    QVERIFY( !Saved );
    QVERIFY( Registry.IsTrusted( "C:/stable" ) );
    QVERIFY( Registry.Distrust( "C:/stable" ) );
    QCOMPARE( Registry.Repositories().size(), 322 );
    QVERIFY( QDir( Trial.path() ).entryList( { "concurrent.json.broken-*" } ).isEmpty() );
}

void GitCore::sparseAndConflict()
{
    const auto Dir = area_.filePath( "sparse" );
    init( Dir );
    Test::WriteFile( Dir + "/shown/file", "visible" );
    Test::WriteFile( Dir + "/hidden/file", "hidden" );
    const auto Id = Test::Commit( Dir, "root", 0 );
    Test::RunGit( Dir, { "sparse-checkout", "set", "shown" } );
    QVERIFY( !QFileInfo::exists( Dir + "/hidden/file" ) );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    auto Index = bytes( Dir + "/.git/index" );
    auto Work = Repo->WorkChanges( Id, nullptr, {} );
    REQUIRE_RESULT( Work );
    QVERIFY( Work.Value().isEmpty() );
    QCOMPARE( Index, bytes( Dir + "/.git/index" ) );
    Test::RunGit( Dir, { "sparse-checkout", "disable" } );
    const auto File = Test::RunGit( Dir, { "rev-parse", "HEAD:shown/file" } ).trimmed();
    const auto Other = Test::RunGit( Dir, { "rev-parse", "HEAD:hidden/file" } ).trimmed();
    Test::RunGit( Dir, { "update-index", "--index-info" },
        "0 " + QByteArray( 40, '0' ) + "\tshown/file\n100644 " + File + " 2\tshown/file\n100644 " + Other + " 3\tshown/file\n" );
    Index = bytes( Dir + "/.git/index" );
    Work = Repo->WorkChanges( Id, nullptr, {} );
    REQUIRE_RESULT( Work );
    QCOMPARE( Work.Value().size(), 1 );
    QCOMPARE( Work.Value()[0].kind_, ChangeKind::Unmerged );
    QCOMPARE( Index, bytes( Dir + "/.git/index" ) );
}

void GitCore::filtered()
{
    const auto Dir = area_.filePath( "filtered" );
    init( Dir );
    Test::WriteFile( Dir + "/.gitattributes", "*.txt text eol=crlf\n" );
    Test::WriteFile( Dir + "/text.txt", "a\nb\n" );
    const auto Head = Test::Commit( Dir, "text", 0 );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    ProviderOptions Options;
    Options.filtered_ = true;
    auto Provider = MakeProvider( Repo, Head, Options );
    auto Entry = Provider->Resolve( ToLocator( { Repo->Info().id_, Head, "text.txt", false } ), {} ).get();
    REQUIRE_RESULT( Entry );
    QCOMPARE( Entry.Value().size_, 6u );
    auto Stream = Provider->OpenRead( Entry.Value().id_, {} ).get();
    REQUIRE_RESULT( Stream );
    QCOMPARE( contents( Stream.Value() ), "a\r\nb\r\n" );
}

void GitCore::discovery()
{
    const auto Before = StartedProcessCount();
    for( const auto* Name : { "//192.0.2.1/share/x", "\\\\192.0.2.1\\share\\x", "\\\\?\\UNC\\192.0.2.1\\share",
                              "\\\\?\\C:\\x", "\\\\.\\pipe\\x", "\\??\\C:\\x", "C:drive-relative", "/root", "..\\bad:stream" } )
        QVERIFY2( !localGitPath( Name ), Name );
    QVERIFY( localGitPath( "../repo/.git/worktrees/a" ) );
    QVERIFY( localGitPath( area_.path() ) );
    const auto Path = area_.filePath( "probe" );
    Test::WriteFile( Path + "/.git", "gitdir: \\\\?\\C:\\placeholder\n" );
    QVERIFY( !FindCandidate( Path ) );
    Test::WriteFile( Path + "/.git", "gitdir: local\n" );
    Test::WriteFile( Path + "/local/HEAD", "ref: refs/heads/main\n" );
    Test::WriteFile( Path + "/local/commondir", "\\\\.\\pipe\\placeholder\n" );
    QVERIFY( !FindCandidate( Path ) );
    QVERIFY( !ReadHeadLabel( { Path, Path + "/local" } ) );
    QVERIFY( FindCandidate( Path, true ) );
    const auto Home = qgetenv( "HOME" ), Profile = qgetenv( "USERPROFILE" );
    auto Restore = qScopeGuard( [&] {
        if( Home.isNull() ) qunsetenv( "HOME" ); else qputenv( "HOME", Home );
        if( Profile.isNull() ) qunsetenv( "USERPROFILE" ); else qputenv( "USERPROFILE", Profile );
    } );
    qunsetenv( "HOME" );
    qputenv( "USERPROFILE", "C:\\test-profile" );
    QVERIFY( gitHome( "C:/test-profile" ) );
    QVERIFY( !gitHome( "C:/test-profile/sub" ) );
    qputenv( "HOME", "C:/another" );
    QVERIFY( !gitHome( "C:/test-profile" ) );
    const auto Git = Path + "/cmd/git.exe";
    for( const auto& Folder : { "/ucrt64/libexec/git-core", "/ucrt64/bin" } ) {
        const auto File = Path + Folder + "/git-lfs.exe";
        Test::WriteFile( File, "test" );
        QCOMPARE( bundledLfs( Git, {}, {} ), File );
    }
    QCOMPARE( StartedProcessCount(), Before );
}

void GitCore::localAliases()
{
    const auto Parent = area_.filePath( "parent" );
    const auto Dir = Parent + "/repo";
    init( Dir );
    Test::WriteFile( Dir + "/a", "alpha" );
    const auto Commit = Test::Commit( Dir, "first", 0 );
    const auto Bin = QDir::cleanPath( QFileInfo( Test::GitProgram() ).absolutePath() + "/../bin/git.exe" );
    const QJsonObject Settings{ { "program", "path" }, { "programPath", Bin } };
    auto Check = [&]( const QString& Path ) {
        QVERIFY( RepositoryRegistry::Shared().Trust( Path ) );
        auto Open = Repository::Open( Path, Settings, {} );
        REQUIRE_RESULT( Open );
        auto Repo = Open.Value();
        QCOMPARE( Repo->Info().program_.source_, ProgramSource::Chosen );
        const auto Before = StartedProcessCount();
        const auto Again = Repository::OpenId( Repo->Info().id_, Settings, {} );
        REQUIRE_RESULT( Again );
        QCOMPARE( Again.Value(), Repo );
        QCOMPARE( StartedProcessCount(), Before );
        const auto Entry = Repo->Entry( Commit, "a", {} );
        REQUIRE_RESULT( Entry );
        auto Read = Repo->OpenBlob( Entry.Value().id_, {} );
        REQUIRE_RESULT( Read );
        QCOMPARE( contents( Read.Value() ), "alpha" );
        QVERIFY( RepositoryRegistry::Shared().Distrust( Path ) );
    };
    const auto Link = QDir::toNativeSeparators( area_.filePath( "junction" ) );
    const auto System = qEnvironmentVariable( "SystemRoot" ) + "/System32/";
    QProcess Junction;
    Junction.start( System + "cmd.exe", { "/d", "/c", "mklink", "/J", Link, QDir::toNativeSeparators( Parent ) } );
    QVERIFY( Junction.waitForFinished() );
    QCOMPARE( Junction.exitCode(), 0 );
    Check( QDir::fromNativeSeparators( Link ) + "/repo" );
    QVERIFY( RemoveDirectoryW( reinterpret_cast<LPCWSTR>( Link.utf16() ) ) );
    const auto Used = GetLogicalDrives();
    QVERIFY( Used );
    int Drive = 25;
    while( Drive >= 3 && ( Used & ( 1u << Drive ) ) ) --Drive;
    QVERIFY( Drive >= 3 );
    const auto Letter = QString( QChar( 'A' + Drive ) ) + ':';
    const auto Subst = System + "subst.exe";
    QCOMPARE( QProcess::execute( Subst, { Letter, QDir::toNativeSeparators( Parent ) } ), 0 );
    {
        auto Release = qScopeGuard( [&] { QProcess::execute( Subst, { Letter, "/D" } ); } );
        Check( Letter + "/repo" );
    }
    QVERIFY( !( GetLogicalDrives() & ( 1u << Drive ) ) );
    auto Open = Repository::Open( Dir, {}, {} );
    REQUIRE_RESULT( Open );
    auto Repo = Open.Value();
    auto Provider = MakeProvider( Repo, Commit );
    auto Item = Provider->Resolve( ToLocator( { Repo->Info().id_, Commit, "a", false } ), {} ).get();
    REQUIRE_RESULT( Item );
    auto Stream = Provider->OpenRead( Item.Value().id_, {} ).get();
    REQUIRE_RESULT( Stream );
    QVERIFY( !gitChildren().isEmpty() );
    QVERIFY( QDir().rename( Parent, Parent + "-renamed" ) );
    QCOMPARE( contents( Stream.Value() ), "alpha" );
}

void GitCore::reftable()
{
    const auto Dir = area_.filePath( "reftable" );
    QVERIFY( QDir().mkpath( Dir ) );
    Test::RunGit( Dir, { "init", "--ref-format=reftable", "-q" } );
    const auto Found = FindCandidate( Dir );
    QVERIFY( Found );
    QVERIFY( !ReadHeadLabel( *Found ) );
    auto Open = Repository::Open( Dir, {}, {} );
    REQUIRE_RESULT( Open );
    QList<LogRow> Rows;
    auto Sink = [&]( const QList<LogRow>& Page ) { Rows += Page; return true; };
    QVERIFY( Open.Value()->Log( {}, Sink, {} ).HasValue() );
    QVERIFY( Rows.isEmpty() );
    const auto Head = Test::Commit( Dir, "first", 0 );
    QVERIFY( Open.Value()->Log( {}, Sink, {} ).HasValue() );
    QCOMPARE( Rows.size(), 1 );
    QCOMPARE( Rows.first().commit_.id_, Head );
}

void GitCore::workIndex()
{
    const auto Dir = area_.filePath( "work-index" );
    init( Dir );
    Test::WriteFile( Dir + "/a", "same" );
    Test::WriteFile( Dir + "/b", "same" );
    const auto Head = Test::Commit( Dir, "base", 0 );
    for( const auto& Name : { "/a", "/b" } ) {
        QFile File( Dir + Name );
        QVERIFY( File.open( QIODevice::ReadWrite ) );
        QVERIFY( File.setFileTime( QDateTime::currentDateTimeUtc().addDays( -1 ), QFileDevice::FileModificationTime ) );
    }
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    auto Before = snapshot( Dir );
    const auto Index = bytes( Dir + "/.git/index" );
    auto Work = Repo->WorkChanges( Head, nullptr, {} );
    REQUIRE_RESULT( Work );
    QCOMPARE( Work.Value().size(), 0 );
    QCOMPARE( bytes( Dir + "/.git/index" ), Index );
    QCOMPARE( snapshot( Dir ), Before );
    Test::RunGit( Dir, { "rm", "--cached", "a" } );
    QVERIFY( QFile::remove( Dir + "/b" ) );
    int Untracked = 0;
    Work = Repo->WorkChanges( Head, &Untracked, {} );
    REQUIRE_RESULT( Work );
    QCOMPARE( Untracked, 1 );
    QCOMPARE( Work.Value().size(), 2 );
    QCOMPARE( Work.Value().front().oldPath_, "a" );
    QVERIFY( Work.Value().front().noLongerTracked_ );
    QCOMPARE( Work.Value().back().oldPath_, "b" );
    QCOMPARE( Work.Value().back().kind_, ChangeKind::Deleted );
    QVERIFY( !Work.Value().back().noLongerTracked_ );
}

void GitCore::parallelReads()
{
    const auto Dir = area_.filePath( "threads" );
    init( Dir );
    QList<ObjectId> Ids;
    QList<QByteArray> Values;
    for( int I = 0; I < 8; ++I ) {
        Values.append( QByteArray( 12345 * ( I + 1 ), char( I ) ) );
        Ids.append( Test::RunGit( Dir, { "hash-object", "-w", "--stdin" }, Values.back() ).trimmed() );
    }
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    const auto Before = StartedProcessCount();
    std::vector<std::future<bool>> Workers;
    for( int I = 0; I < 8; ++I ) Workers.emplace_back( std::async( std::launch::async, [=] {
        for( int J = 0; J < 40; ++J ) {
            const auto Index = ( I + J ) % 8;
            auto Read = Repo->OpenBlob( Ids[Index], {} );
            if( !Read.HasValue() || contents( Read.Value() ) != Values[Index] ) return false;
        }
        return true;
    } ) );
    for( auto& Worker : Workers ) QVERIFY( Worker.get() );
    QCOMPARE( StartedProcessCount() - Before, 1u );
}

void GitCore::reservedNames()
{
    const auto Dir = area_.filePath( "reserved" );
    init( Dir );
    const auto Id = Test::RunGit( Dir, { "hash-object", "-w", "--stdin" }, "test" ).trimmed();
    const auto Sub = Test::RunGit( Dir, { "mktree", "-z" }, "100644 blob " + Id + "\tconfig" + '\0' ).trimmed();
    QByteArray Objects;
    for( const auto& Name : { ".git", ".GiT", "GIT~1" } ) Objects += "040000 tree " + Sub + '\t' + Name + '\0';
    const auto Tree = Test::RunGit( Dir, { "mktree", "-z" }, Objects ).trimmed();
    const auto Commit = Test::RunGit( Dir, { "commit-tree", Tree, "-m", "test" } ).trimmed();
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    auto Provider = MakeProvider( Repo, Commit );
    const Location Root{ Repo->Info().id_, Commit };
    auto List = Provider->Enumerate( ToLocator( Root ), {} ).get();
    REQUIRE_RESULT( List );
    auto Page = List.Value()->Next( 10, {} ).get();
    REQUIRE_RESULT( Page );
    QCOMPARE( Page.Value().entries_.size(), 3u );
    OperationContext Plan;
    Plan.freshEnumerationMetadata_ = true;
    for( const auto& Row : Page.Value().entries_ ) {
        QCOMPARE( Row.hints_.at( "git.copyError" ), "windows-name-invalid" );
        auto Child = ChildOf( *ParseLocation( Row.locator_ ), "config", false );
        for( bool Archive : { false, true } ) {
            Plan.archivePlanning_ = Archive;
            auto Check = Provider->Resolve( ToLocator( Child ), Plan ).get();
            QVERIFY( !Check.HasValue() );
            QCOMPARE( Check.Failure().code_, "windows-name-invalid" );
        }
    }
}

void GitCore::planningScale()
{
    namespace Storage = hc::storage;
    namespace Jobs = hc::operations;
    const auto Dir = area_.filePath( "planning" );
    init( Dir );
    QByteArray Import;
    for( int I = 0; I < 20000; ++I ) {
        Import += "commit refs/heads/main\ncommitter test <test@example.invalid> " + QByteArray::number( 1700000000 + I )
            + " +0000\n" + ( I == 0 || I >= 19997 ? "data 6\nsparse\n" : "data 1\nx\n" );
        if( I == 19999 ) Import += "M 100644 inline d0/f0\ndata 1\ny\n";
        if( !I ) for( int File = 0; File < 9999; ++File )
            Import += "M 100644 inline d" + QByteArray::number( File / 5 ) + "/f" + QByteArray::number( File ) + "\ndata 1\nz\n";
        Import += "M 100644 inline current\ndata 1\n";
        Import += char( 'a' + I % 26 );
        Import += "\n\n";
    }
    Test::RunGit( Dir, { "fast-import", "--quiet" }, Import );
    const auto Head = Test::RunGit( Dir, { "rev-parse", "HEAD" } ).trimmed();
    QCOMPARE( Test::RunGit( Dir, { "rev-list", "--count", "HEAD" } ).trimmed(), "20000" );
    const auto Out = area_.filePath( "planning-out" );
    QVERIFY( QDir().mkpath( Out ) );
    for( bool Archive : { false, true } ) {
        auto Repo = Repository::Open( Dir, {}, {} ).Value();
        auto Provider = MakeProvider( Repo, Head );
        const auto Start = StartedProcessCount();
        QElapsedTimer Timer;
        Timer.start();
        auto Source = Provider->Resolve( ToLocator( { Repo->Info().id_, Head } ), {} ).get();
        REQUIRE_RESULT( Source );
        if( !Archive ) {
            Jobs::FileOperationRequest Request;
            Request.sources_.push_back( { Source.Value(), Provider, {} } );
            Request.destination_ = { Storage::LocatorKind::Local, Out.toStdString() };
            Request.destinationWriter_ = Storage::MakeNativeWritableStorage( Storage::LocatorKind::Local,
                Storage::MakeNativeReadProvider( Storage::LocatorKind::Local ) );
            auto Job = Jobs::PrepareFileOperation( Request );
            REQUIRE_RESULT( Job );
            auto& Task = Job.Value().task_;
            Jobs::JobStep Step;
            do {
                Step = Task->Advance( {} );
                if( Step.error_ ) QFAIL( Step.error_->code_.c_str() );
                QVERIFY( !Step.interaction_ );
            } while( Step.next_ == Jobs::JobState::Preparing && Timer.elapsed() < 30000 );
            QVERIFY( Step.progress_ && Step.progress_->bytesTotal_ );
            QCOMPARE( *Step.progress_->bytesTotal_, 10000u );
            QVERIFY( Task->Finalize( Jobs::JobState::Cancelled ).empty() );
        } else {
            hc::archive::PlanRequest Request;
            Request.format_ = "zip";
            Request.destination_ = { Storage::LocatorKind::Local, ( Out + "/all.zip" ).toStdString() };
            Request.sources_.push_back( { Source.Value(), Provider, {} } );
            hc::archive::CreationPlanner Planner( std::move( Request ) );
            for( ;; ) {
                const auto Step = Planner.Advance( {} );
                if( Step.error_ ) QFAIL( Step.error_->code_.c_str() );
                QVERIFY( !Step.interaction_ && Timer.elapsed() < 30000 );
                if( Step.next_ == Jobs::JobState::Completed ) break;
            }
            auto Plans = Planner.Take();
            QCOMPARE( Plans.size(), 1u );
            int Count = 0;
            for( const auto& Item : Plans.front().entries_ ) {
                const auto& Entry = Item.source_.entry_;
                if( Entry.directory_ ) continue;
                QCOMPARE( Entry.modifiedUtcMs_, Entry.name_ == "current" || Entry.name_ == "f0" ? 1700019999000LL : 1700000000000LL );
                ++Count;
            }
            QCOMPARE( Count, 10000 );
        }
        const auto Elapsed = Timer.elapsed();
        const auto Started = StartedProcessCount() - Start;
        qInfo() << ( Archive ? "zip plan" : "copy plan" ) << "20000 commits 2000 folders 10000 files ms" << Elapsed << "processes" << Started;
        QVERIFY( Started <= 3 );
        if( !Archive ) QVERIFY( Elapsed < 10000 );
    }
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    QList<int> Results;
    auto Log = Repo->Log( { Head, false, "sparse" }, [&]( const auto& Page ) { Results.append( int( Page.size() ) ); return true; }, {} );
    REQUIRE_RESULT( Log );
    QVERIFY( Results.size() >= 3 );
    QCOMPARE( Results.front(), 1 );
    QCOMPARE( Results.back(), 1 );
    QList<int> Dates;
    auto Last = Repo->LastChanges( Head, {}, false, [&]( const auto& Page ) {
        Dates.append( int( Page.size() ) );
        return Dates.size() < 2;
    }, {} );
    REQUIRE_RESULT( Last );
    QCOMPARE( Dates, QList<int>( { 1, 1 } ) );
}

void GitCore::randomMerges()
{
    std::mt19937 Generator( 731 );
    for( int Trial = 0; Trial < 6; ++Trial ) {
        const auto Dir = area_.filePath( "merge-" + QString::number( Trial ) );
        init( Dir );
        QByteArray Import;
        int Mark = 0;
        auto Commit = [&]( const QByteArray& Branch, int First, int Second, const QByteArray& Values ) {
            ++Mark;
            Import += "commit refs/heads/" + Branch + "\nmark :" + QByteArray::number( Mark )
                + "\ncommitter test <test@example.invalid> " + QByteArray::number( 1700000000 + Mark ) + " +0000\ndata 1\nx\n";
            if( First ) Import += "from :" + QByteArray::number( First ) + '\n';
            if( Second ) Import += "merge :" + QByteArray::number( Second ) + '\n';
            for( int I = 0; I < Values.size(); ++I ) {
                Import += "M 100644 inline d" + QByteArray::number( I / 4 ) + "/p" + QByteArray::number( I ) + "\ndata 1\n";
                Import += Values[I];
                Import += '\n';
            }
            Import += '\n';
            return Mark;
        };
        QByteArray Values( 8, 'a' );
        int Base = Commit( "main", 0, 0, Values );
        for( int Level = 0; Level < 7; ++Level ) {
            auto Main = Values, Side = Values;
            for( int I = 0; I < Values.size(); ++I ) {
                if( Generator() % 3 == 0 ) Main[I] = char( 'a' + Generator() % 4 );
                if( Generator() % 2 == 0 ) Side[I] = char( 'a' + Generator() % 4 );
            }
            Main[0] = Side[0] = char( 'b' + Level );
            const auto A = Commit( "main", Base, 0, Main );
            const auto B = Commit( "side" + QByteArray::number( Level ), Base, 0, Side );
            for( int I = 0; I < Values.size(); ++I ) Values[I] = Generator() % 2 ? Main[I] : Side[I];
            if( Level == 6 && Trial % 3 == 1 ) Values = Main;
            if( Level == 6 && Trial % 3 == 2 ) Values = Side;
            Base = Commit( "main", A, B, Values );
        }
        Test::RunGit( Dir, { "fast-import", "--quiet" }, Import );
        const auto Head = Test::RunGit( Dir, { "rev-parse", "HEAD" } ).trimmed();
        auto Repo = Repository::Open( Dir, {}, {} ).Value();
        QHash<RepoPath, ObjectId> Dates;
        auto Result = Repo->LastChanges( Head, {}, true, [&]( const QList<LastChange>& Changes ) {
            for( const auto& Change : Changes ) Dates.insert( Change.path_, Change.commit_ );
            return true;
        }, {} );
        REQUIRE_RESULT( Result );
        const auto Paths = Test::RunGit( Dir, { "ls-tree", "-r", "-t", "--name-only", "HEAD" } ).trimmed().split( '\n' );
        QCOMPARE( Dates.size(), Paths.size() );
        for( const auto& Path : Paths ) {
            const auto Expected = Test::RunGit( Dir, { "log", "-1", "--format=%H", "HEAD", "--", QString::fromLatin1( Path ) } ).trimmed();
            QCOMPARE( Dates.value( Path ), Expected );
        }
    }
}

void GitCore::filteredBatch()
{
    const auto Dir = area_.filePath( "filters" );
    init( Dir );
    Test::WriteFile( Dir + "/.gitattributes", "*.dat filter=sample\n" );
    for( int I = 0; I < 32; ++I ) Test::WriteFile( Dir + "/item " + QString::number( I ) + ".dat", QByteArray( "\0bin\n\0", 6 ) );
    const auto Head = Test::Commit( Dir, "data", 0 );
    const auto Marker = Dir + "/calls";
    const auto Script = Dir + "/.git/filter";
    Test::WriteFile( Script, "#!/bin/sh\necho ran >> '" + Marker.toUtf8() + "'\nprintf converted\ncat\n" );
    Test::RunGit( Dir, { "config", "filter.sample.smudge", "'" + Script + "'" } );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    ProviderOptions Options;
    Options.filtered_ = true;
    Options.date_ = ProviderOptions::Date::Now;
    auto Provider = MakeProvider( Repo, Head, Options );
    OperationContext Context;
    Context.workerRead_ = Context.freshEnumerationMetadata_ = true;
    const auto Start = StartedProcessCount();
    auto Items = Provider->Enumerate( ToLocator( { Repo->Info().id_, Head } ), Context ).get();
    REQUIRE_RESULT( Items );
    auto Page = Items.Value()->Next( 256, Context ).get();
    REQUIRE_RESULT( Page );
    QCOMPARE( Page.Value().entries_.size(), 33u );
    for( const auto& Entry : Page.Value().entries_ ) {
        if( Entry.name_ == ".gitattributes" ) continue;
        QCOMPARE( Entry.size_, 15u );
        auto Read = Provider->OpenRead( Entry.id_, Context ).get();
        REQUIRE_RESULT( Read );
        QCOMPARE( contents( Read.Value() ), QByteArray( "converted\0bin\n\0", 15 ) );
    }
    QCOMPARE( bytes( Marker ).count( '\n' ), 32 );
    QCOMPARE( StartedProcessCount() - Start, 2u );
    QVERIFY( QDir().rename( Dir, Dir + "-moved" ) );
}

void GitCore::missingLfs()
{
    const auto Dir = area_.filePath( "missing-lfs" );
    init( Dir );
    Test::WriteFile( Dir + "/.gitattributes", "item filter=lfs\n" );
    Test::WriteFile( Dir + "/item", "version https://git-lfs.github.com/spec/v1\noid sha256:" + QByteArray( 64, 'a' ) + "\nsize 99\n" );
    const auto Head = Test::Commit( Dir, "pointer", 0 );
    Test::RunGit( Dir, { "config", "filter.lfs.smudge", "git-lfs-hc-missing-test smudge" } );
    Test::RunGit( Dir, { "config", "filter.lfs.required", "true" } );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    auto Read = Repo->OpenFiltered( Head, "item", {} );
    QVERIFY( !Read.HasValue() );
    QCOMPARE( Read.Failure().code_, code::LfsMissing );
}

void GitCore::blobLimit()
{
    const auto Dir = area_.filePath( "limit" );
    init( Dir );
    const auto Data = QByteArray( 5 * 1024 * 1024, 'x' );
    const auto Blob = Test::RunGit( Dir, { "hash-object", "-w", "--stdin" }, Data ).trimmed();
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    const auto Before = StartedProcessCount();
    for( int Diff : { -1, 0, 1 } ) {
        const auto Read = Repo->ReadBlobHead( Blob, Data.size() + Diff, {} );
        REQUIRE_RESULT( Read );
        QCOMPARE( Read.Value().truncated_, Diff < 0 );
        QCOMPARE( Read.Value().size_, Data.size() );
        QCOMPARE( Read.Value().bytes_, Diff < 0 ? QByteArray() : Data );
    }
    QCOMPARE( StartedProcessCount() - Before, 1u );
    QVERIFY( !IsLfsPointer( "version https://git-lfs.github.com/spec/v1\n" ) );
    QVERIFY( IsLfsPointer( "version https://git-lfs.github.com/spec/v1\noid sha256:" + QByteArray( 64, 'a' ) + "\nsize 0\n" ) );
}

void GitCore::fileHistory()
{
    const auto Dir = area_.filePath( "file-history" );
    init( Dir );
    const auto Blob = Test::RunGit( Dir, { "hash-object", "-w", "--stdin" }, QByteArray( "a\0b", 3 ) ).trimmed();
    const RepoPath Old = "\xff.txt";
    const auto First = indexTree( Dir, "100644 " + Blob + '\t' + Old + '\0', "first" );
    const auto Renamed = indexTree( Dir, "0 " + QByteArray( 40, '0' ) + '\t' + Old + '\0' +
        "100644 " + Blob + "\tnew.txt" + '\0', "rename" );
    const auto Deleted = indexTree( Dir, "0 " + QByteArray( 40, '0' ) + "\tnew.txt" + '\0', "delete" );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    QList<LogRow> Rows;
    auto Append = [&]( const auto& Page ) { Rows += Page; return true; };
    auto Result = Repo->Log( { Deleted, false, {}, "new.txt", true }, Append, {} );
    REQUIRE_RESULT( Result );
    QCOMPARE( Rows.size(), 3 );
    QCOMPARE( Rows[0].kind_, ChangeKind::Deleted );
    QCOMPARE( Rows[0].stats_, LineStats::Binary );
    QVERIFY( Rows[0].newPath_.isEmpty() );
    QCOMPARE( Rows[0].previousCommit_, Renamed );
    QCOMPARE( Rows[0].previousPath_, "new.txt" );
    QCOMPARE( Rows[1].kind_, ChangeKind::Renamed );
    QCOMPARE( Rows[1].oldPath_, Old );
    QCOMPARE( Rows[1].newPath_, "new.txt" );
    QCOMPARE( Rows[1].previousCommit_, First );
    QCOMPARE( Rows[1].previousPath_, Old );
    QCOMPARE( Rows[2].kind_, ChangeKind::Added );
    QCOMPARE( Rows[2].newPath_, Old );
    QVERIFY( Rows[2].previousCommit_.isEmpty() );
    const auto Changes = Repo->CommitChanges( Deleted, 0, {} );
    REQUIRE_RESULT( Changes );
    QCOMPARE( Changes.Value().front().stats_, LineStats::Binary );
}

void GitCore::containsAndRecent()
{
    const auto Dir = area_.filePath( "recent" );
    init( Dir );
    Test::WriteFile( Dir + "/a", "alpha" );
    const auto First = Test::Commit( Dir, "first", 0 );
    const auto Blob = Test::RunGit( Dir, { "rev-parse", "HEAD:a" } ).trimmed();
    QVERIFY( QFile::remove( Dir + "/a" ) );
    const auto Delete = Test::Commit( Dir, "removed", 1 );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    LogQuery Query;
    Query.contains_ = Blob;
    Query.addedOnly_ = true;
    QList<LogRow> Rows;
    auto Found = Repo->Log( Query, [&]( const auto& Page ) { Rows += Page; return true; }, {} );
    REQUIRE_RESULT( Found );
    QCOMPARE( Rows.size(), 1 );
    QCOMPARE( Rows.front().commit_.id_, First );
    const auto Before = StartedProcessCount();
    auto Recent = Repo->ReadMany( { Delete, QByteArray( 40, 'a' ), First }, {} );
    REQUIRE_RESULT( Recent );
    QCOMPARE( Recent.Value().size(), 2 );
    QCOMPARE( Recent.Value()[0].subject_, "removed" );
    QCOMPARE( Recent.Value()[1].id_, First );
    QVERIFY( Recent.Value()[1].committed_.isValid() );
    QCOMPARE( StartedProcessCount() - Before, 1u );
}

void GitCore::containsMerges()
{
    const auto Dir = area_.filePath( "contains-merges" );
    init( Dir );
    Test::WriteFile( Dir + "/file", "base\n" );
    Test::Commit( Dir, "base", 0 );
    Test::RunGit( Dir, { "switch", "-qc", "side" } );
    Test::WriteFile( Dir + "/file", "right\n" );
    Test::WriteFile( Dir + "/other", "from side\n" );
    const auto Side = Test::Commit( Dir, "side", 1 );
    const auto FromSide = Test::RunGit( Dir, { "rev-parse", "HEAD:other" } ).trimmed();
    Test::RunGit( Dir, { "switch", "-q", "main" } );
    Test::WriteFile( Dir + "/file", "left\n" );
    const auto Main = Test::Commit( Dir, "main", 2 );
    // 해결한 내용은 단일 부모 커밋을 거치지 않고 병합 트리에만 둔다.
    Test::WriteFile( Dir + "/file", "resolved\n" );
    Test::WriteFile( Dir + "/other", "from side\n" );
    Test::RunGit( Dir, { "add", "-A" } );
    const auto Tree = Test::RunGit( Dir, { "write-tree" } ).trimmed();
    const auto Merge = Test::RunGit( Dir, { "commit-tree", Tree, "-p", Main, "-p", Side, "-m", "merged" } ).trimmed();
    const auto Resolved = Test::RunGit( Dir, { "rev-parse", Merge + ":file" } ).trimmed();
    const auto Missing = Test::RunGit( Dir, { "hash-object", "--stdin" }, "never added" ).trimmed();
    const auto Later = Test::RunGit( Dir, { "commit-tree", "HEAD^{tree}", "-p", Merge, "-m", "removed" } ).trimmed();
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    LogQuery Query;
    Query.from_ = Merge;
    auto Check = [&]( const ObjectId& Blob, const QByteArrayList& Expected, int Passes ) {
        Query.contains_ = Blob;
        QByteArrayList Rows;
        const auto Before = StartedProcessCount();
        auto Log = Repo->Log( Query, [&]( const auto& Page ) {
            for( const auto& Row : Page ) Rows.append( Row.commit_.id_ );
            return true;
        }, {} );
        REQUIRE_RESULT( Log );
        QCOMPARE( Rows, Expected );
        // 참조 조회 한 번과 시작점을 지정하지 않았을 때의 HEAD 확인은 재사용한다.
        QCOMPARE( StartedProcessCount() - Before, quint64( 1 + Query.from_.isEmpty() + Passes ) );
    };
    for( bool AddedOnly : { false, true } ) {
        Query.addedOnly_ = AddedOnly;
        Check( FromSide, { Side }, 1 );
        Check( Resolved, { Merge }, 2 );
        Check( Missing, {}, 2 );
    }
    // 첫 조회의 삭제 행을 거른 뒤에야 결과가 비는 경우에도 두 번째 조회에서 삭제는 빼야 한다.
    Query.from_ = Later;
    Check( Resolved, { Merge }, 2 );
    Query.addedOnly_ = false;
    Check( Resolved, { Later }, 1 );

    // 커밋 열기 화면과 같은 전체 브랜치 조회에서도 검색어와 추가 조건을 유지한다.
    Test::RunGit( Dir, { "branch", "merged", Later } );
    Query.from_.clear();
    Query.allBranches_ = true;
    Query.addedOnly_ = true;
    Query.text_ = "file";
    Check( Resolved, { Merge }, 2 );
    Query.text_ = "removed";
    Check( Resolved, {}, 2 );
    Query.text_.clear();
    Check( FromSide, { Side }, 1 );

    Query.from_ = Merge;
    Query.allBranches_ = false;
    Query.contains_ = Resolved;
    const auto Before = StartedProcessCount();
    OperationContext Context;
    std::stop_source Stop;
    Context.stopToken_ = Stop.get_token();
    Context.pauseRequested_ = [&] {
        if( StartedProcessCount() - Before >= 3 ) Stop.request_stop();
        return false;
    };
    auto Cancelled = Repo->Log( Query, []( const auto& ) { return true; }, Context );
    QVERIFY( !Cancelled.HasValue() );
    QCOMPARE( Cancelled.Failure().category_, hc::storage::ErrorCategory::Cancelled );
    QCOMPARE( StartedProcessCount() - Before, 3u );
}

void GitCore::asyncRegistry()
{
    const auto File = area_.filePath( "async.json" );
    RepositoryRegistry Registry( File );
    const auto Id = Registry.Register( "C:/a", "C:/a/.git", "a" );
    QVERIFY( !Id.isEmpty() );
    QLockFile Lock( File + ".lock" );
    QVERIFY( Lock.tryLock() );
    QElapsedTimer Timer;
    Timer.start();
    const bool Queued = Registry.NoteOpened( Id, RecentCommit{ QByteArray( 40, 'a' ), "v1" } );
    const auto Time = Timer.elapsed();
    Lock.unlock();
    QVERIFY( Time < 20 );
    QVERIFY( Queued );
    QTRY_VERIFY( bytes( File ).contains( "v1" ) );
    const auto Native = QDir::toNativeSeparators( File ).toStdWString();
    HANDLE Held = CreateFileW( Native.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr );
    QVERIFY( Held != INVALID_HANDLE_VALUE );
    Timer.start();
    const auto Item = Registry.Find( Id );
    const auto Items = Registry.Repositories();
    const auto LookupTime = Timer.elapsed();
    CloseHandle( Held );
    QVERIFY( Item && Items.size() == 1 );
    QVERIFY( LookupTime < 20 );
    const auto Another = area_.filePath( "shutdown.json" );
    {
        RepositoryRegistry Writer( Another );
        const auto Saved = Writer.Register( "C:/flush", "C:/flush/.git", "flush" );
        QVERIFY( Writer.NoteOpened( Saved, { QByteArray( 40, 'b' ), "flush-me" } ) );
    }
    QVERIFY( bytes( Another ).contains( "flush-me" ) );
    QLockFile Busy( Another + ".lock" );
    QVERIFY( Busy.tryLock() );
    Timer.restart();
    {
        RepositoryRegistry Writer( Another );
        QVERIFY( Writer.NoteOpened( Id, { QByteArray( 40, 'c' ), "blocked" } ) );
    }
    QVERIFY( Timer.elapsed() < 1000 );
}

void GitCore::releaseLatency()
{
    const auto Dir = area_.filePath( "release" );
    init( Dir );
    const auto Blob = Test::RunGit( Dir, { "hash-object", "-w", "--stdin" }, "test" ).trimmed();
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    QVERIFY( Repo->OpenBlob( Blob, {} ).HasValue() );
    QVERIFY( !gitChildren().isEmpty() );
    QElapsedTimer Timer;
    Timer.start();
    Repo.reset();
    const auto Elapsed = Timer.nsecsElapsed() / 1.e6;
    qInfo() << "release repository ms" << Elapsed;
    QVERIFY( Elapsed <= 20 );
    QTRY_VERIFY( gitChildren().isEmpty() );
}

void GitCore::branchedFile()
{
    const auto Dir = area_.filePath( "file-branches" );
    init( Dir );
    Test::WriteFile( Dir + "/file", "base" );
    const auto Base = Test::Commit( Dir, "root", 0 );
    Test::RunGit( Dir, { "switch", "-qc", "side" } );
    Test::WriteFile( Dir + "/file", "right" );
    const auto Side = Test::Commit( Dir, "side", 2 );
    Test::RunGit( Dir, { "switch", "-q", "main" } );
    Test::WriteFile( Dir + "/file", "left" );
    const auto Main = Test::Commit( Dir, "main", 1 );
    const auto Head = Test::RunGit( Dir, { "commit-tree", "HEAD^{tree}", "-p", Main, "-p", Side, "-m", "merge" } ).trimmed();
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    QList<LogRow> Rows;
    auto Log = Repo->Log( { Head, false, {}, "file", true }, [&]( const auto& Page ) { Rows += Page; return true; }, {} );
    REQUIRE_RESULT( Log );
    int Count = 0;
    for( const auto& Row : Rows ) {
        if( Row.commit_.id_ != Main && Row.commit_.id_ != Side ) continue;
        ++Count;
        QCOMPARE( Row.previousCommit_, Base );
        QCOMPARE( Row.previousPath_, "file" );
        QCOMPARE( Row.kind_, ChangeKind::Modified );
        QCOMPARE( Row.stats_, LineStats::Text );
    }
    QCOMPARE( Count, 2 );
}

void GitCore::explicitReopen()
{
    // 실제 서버나 네트워크 드라이브 없이 자동 탐색에서 거르는 로컬 장치 표기만 쓴다.
    const auto Dir = area_.filePath( "explicit" );
    const auto Meta = area_.filePath( "explicit-meta" );
    init( Dir );
    Test::WriteFile( Dir + "/file", "a" );
    const auto Base = Test::Commit( Dir, "base", 0 );
    Test::WriteFile( Dir + "/file", "b" );
    const auto Head = Test::Commit( Dir, "change", 1 );
    QVERIFY( QDir().rename( Dir + "/.git", Meta ) );
    Test::WriteFile( Dir + "/.git", "gitdir: ../explicit-meta\n" );
    Test::WriteFile( Meta + "/commondir", "\\\\?\\" + QDir::toNativeSeparators( Meta ).toUtf8() + '\n' );
    QVERIFY( !FindCandidate( Dir ) );
    auto Found = FindCandidate( Dir, true );
    QVERIFY( Found );
    const auto Label = ReadHeadLabel( *Found, true );
    QVERIFY( Label );
    QCOMPARE( Label->text_, "main" );
    QVERIFY( RepositoryRegistry::Shared().Trust( Dir ) );
    auto Open = Repository::Open( Dir, {}, {} );
    REQUIRE_RESULT( Open );
    const auto Id = Open.Value()->Info().id_;
    Open.Value().reset();
    auto Again = Repository::OpenId( Id, {}, {} );
    REQUIRE_RESULT( Again );
    const auto Names = Again.Value()->Refs( {} );
    REQUIRE_RESULT( Names );
    QVERIFY( !Names.Value().isEmpty() );
    const auto Diff = Again.Value()->TreeChanges( Base, Head, {} );
    REQUIRE_RESULT( Diff );
    QCOMPARE( Diff.Value().size(), 1 );
    const auto Content = Again.Value()->ReadBlobHead( Diff.Value().front().newId_, 16, {} );
    REQUIRE_RESULT( Content );
    QCOMPARE( Content.Value().bytes_, "b" );
    QVERIFY( RepositoryRegistry::Shared().Distrust( Dir ) );
}

void GitCore::relativeFilter()
{
    const auto Dir = area_.filePath( "relative-filter" );
    init( Dir );
    Test::WriteFile( Dir + "/.gitattributes", "sample filter=sample\n" );
    Test::WriteFile( Dir + "/sample", "raw" );
    const auto Head = Test::Commit( Dir, "relative", 0 );
    Test::WriteFile( Dir + "/.git/convert", "#!/bin/sh\nprintf converted\ncat\n" );
    Test::RunGit( Dir, { "config", "filter.sample.smudge", "sh .git/convert" } );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    auto Read = Repo->OpenFiltered( Head, "sample", {} );
    REQUIRE_RESULT( Read );
    QCOMPARE( contents( Read.Value() ), "convertedraw" );
    QVERIFY( QDir().rename( Dir, Dir + "-moved" ) );
}

void GitCore::optionalFilter()
{
    const auto Dir = area_.filePath( "optional" );
    init( Dir );
    Test::WriteFile( Dir + "/.gitattributes", "sample filter=sample\n" );
    Test::WriteFile( Dir + "/sample", "raw" );
    const auto Head = Test::Commit( Dir, "optional", 0 );
    Test::RunGit( Dir, { "config", "filter.sample.smudge", "exit 1" } );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    QVERIFY( !Repo->OpenFiltered( Head, "sample", {} ).HasValue() );
}

void GitCore::leadingSpace()
{
    const auto Dir = area_.filePath( "leading" );
    init( Dir );
    Test::WriteFile( Dir + "/.gitattributes", "\" sample\" text eol=crlf\n\"\\tsample\" text eol=crlf\nsample -text\n" );
    Test::Commit( Dir, "attributes", 0 );
    const auto Blob = Test::RunGit( Dir, { "hash-object", "-w", "--stdin" }, "raw\n" ).trimmed();
    QByteArray Index;
    for( auto Name : { " sample", "\tsample", "sample" } ) Index += "100644 " + Blob + '\t' + Name + '\0';
    const QByteArray Large( 2 * 1024 * 1024, 'x' );
    const auto LargeId = Test::RunGit( Dir, { "hash-object", "-w", "--stdin" }, Large ).trimmed();
    Index += "100644 " + LargeId + "\t large" + '\0';
    const auto Head = indexTree( Dir, Index, "leading blanks" );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    for( auto Name : { " sample", "\tsample", "sample" } ) {
        auto Read = Repo->OpenFiltered( Head, Name, {} );
        REQUIRE_RESULT( Read );
        QCOMPARE( contents( Read.Value() ), Name[0] == 's' ? "raw\n" : "raw\r\n" );
    }
    auto Read = Repo->OpenFiltered( Head, " large", {} );
    REQUIRE_RESULT( Read );
    QCOMPARE( contents( Read.Value() ), Large );
    // 임시 파일을 만들 수 없을 때 중간까지 받은 내용을 성공으로 내보내면 안 된다.
    const auto Temp = qgetenv( "TEMP" ), Tmp = qgetenv( "TMP" );
    auto Restore = qScopeGuard( [&] {
        if( Temp.isNull() ) qunsetenv( "TEMP" ); else qputenv( "TEMP", Temp );
        if( Tmp.isNull() ) qunsetenv( "TMP" ); else qputenv( "TMP", Tmp );
    } );
    const auto Missing = QDir::toNativeSeparators( Dir + "/missing/temp" ).toLocal8Bit();
    qputenv( "TEMP", Missing );
    qputenv( "TMP", Missing );
    QVERIFY( !Repo->OpenFiltered( Head, " large", {} ).HasValue() );
}

void GitCore::exitedWriter()
{
    Program Stub{ ProgramSource::Chosen, QCoreApplication::applicationFilePath() };
    Batch Reader( Stub, { { "exitKeepingPipe" }, area_.path() } );
    QElapsedTimer Timer;
    Timer.start();
    QVERIFY( !Reader.BlobSize( QByteArray( 40, 'a' ), {} ).HasValue() );
    QVERIFY( QFileInfo::exists( area_.filePath( "held" ) ) );
    QVERIFY( Timer.elapsed() < 1000 );
}

void GitCore::immediateLog()
{
    const auto Dir = area_.filePath( "immediate" );
    init( Dir );
    const auto Head = Test::Commit( Dir, "first", 0 );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    const_cast<Program&>( Repo->Info().program_ ).path_ = QCoreApplication::applicationFilePath();
    QElapsedTimer Timer;
    Timer.start();
    qint64 First = -1;
    auto Log = Repo->Log( { Head }, [&]( const auto& Page ) {
        if( Page.size() == 1 && Page.first().commit_.subject_ == "first" ) First = Timer.elapsed();
        return false;
    }, {} );
    REQUIRE_RESULT( Log );
    QVERIFY( First >= 0 && First < 1000 );
    // 두 줄을 한 조각으로 보내고 Git이 다음 변경을 오래 찾는 동안 두 번째 줄도 보여야 한다.
    Timer.restart();
    QList<LogRow> Rows;
    auto FileLog = Repo->Log( { Head, false, {}, "file", true }, [&]( const auto& Page ) {
        Rows += Page;
        return Rows.size() < 2;
    }, {} );
    REQUIRE_RESULT( FileLog );
    QCOMPARE( Rows.size(), 2 );
    QCOMPARE( Rows.last().newPath_, "file" );
    QCOMPARE( Rows.last().added_, 2 );
    QVERIFY( Timer.elapsed() < 1000 );
}

void GitCore::mergePlanningScale()
{
    namespace Storage = hc::storage;
    namespace Jobs = hc::operations;
    const auto Dir = area_.filePath( "merge-plan" );
    init( Dir );
    QByteArray Import;
    for( int I = 0; I < 40000; ++I ) {
        const bool Merge = I && ( !( I % 2 ) || I == 39999 );
        Import += "commit refs/heads/main\nmark :" + QByteArray::number( I + 1 )
            + "\ncommitter test <test@example.invalid> " + QByteArray::number( 1700000000 + I ) + " +0000\ndata 1\nx\n";
        if( !I ) {
            for( int F = 0; F < 9998; ++F )
                Import += "M 100644 inline d" + QByteArray::number( F / 100 ) + "/f" + QByteArray::number( F ) + "\ndata 1\nz\n";
            Import += "M 100644 inline side\ndata 1\n0\nM 100644 inline tip\ndata 1\n0\n";
        } else {
            if( Merge ) {
                Import += I == 39999 ? QByteArray( "from :39999\nmerge :39998\n" )
                    : "from :" + QByteArray::number( I - 1 ) + "\nmerge :" + QByteArray::number( I ) + '\n';
            }
            Import += Merge ? "M 100644 inline tip\n" : "M 100644 inline side\n";
            Import += "data 1\n";
            Import += char( 'a' + I % 26 );
            Import += '\n';
        }
        Import += '\n';
    }
    Test::RunGit( Dir, { "fast-import", "--quiet" }, Import );
    const auto Head = Test::RunGit( Dir, { "rev-parse", "HEAD" } ).trimmed();
    QCOMPARE( Test::RunGit( Dir, { "rev-list", "--count", "HEAD" } ).trimmed(), "40000" );
    QCOMPARE( Test::RunGit( Dir, { "rev-list", "--merges", "--count", "HEAD" } ).trimmed(), "20000" );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    auto Provider = MakeProvider( Repo, Head );
    const auto Out = area_.filePath( "merge-out" );
    QVERIFY( QDir().mkpath( Out ) );
    QElapsedTimer Timer;
    Timer.start();
    auto Baseline = StreamGit( Repo->Info().program_, { { "log", "--no-show-signature", "--no-notes", "--no-ext-diff",
        "--no-textconv", "--no-decorate", "--no-renames", "--ignore-submodules=none", "--topo-order", "--diff-merges=separate",
        "--root", "--raw", "-r", "-t", "-z", "--format=%x00%H %ct %T %P", Head, "--" }, Dir }, []( const auto& ) { return true; }, {} );
    REQUIRE_RESULT( Baseline );
    const auto GitMs = Timer.restart();
    auto Source = Provider->Resolve( ToLocator( { Repo->Info().id_, Head } ), {} ).get();
    REQUIRE_RESULT( Source );
    Jobs::FileOperationRequest Request;
    Request.sources_.push_back( { Source.Value(), Provider, {} } );
    Request.destination_ = { Storage::LocatorKind::Local, Out.toStdString() };
    Request.destinationWriter_ = Storage::MakeNativeWritableStorage( Storage::LocatorKind::Local,
        Storage::MakeNativeReadProvider( Storage::LocatorKind::Local ) );
    auto Job = Jobs::PrepareFileOperation( Request );
    REQUIRE_RESULT( Job );
    auto& Task = Job.Value().task_;
    Jobs::JobStep Step;
    do {
        Step = Task->Advance( {} );
        if( Step.error_ ) QFAIL( Step.error_->code_.c_str() );
        QVERIFY( !Step.interaction_ );
    } while( Step.next_ == Jobs::JobState::Preparing && Timer.elapsed() < 30000 );
    QVERIFY( Step.progress_ && Step.progress_->bytesTotal_ );
    QCOMPARE( *Step.progress_->bytesTotal_, 10000u );
    QVERIFY( Task->Finalize( Jobs::JobState::Cancelled ).empty() );
    const auto Time = Timer.elapsed();
    qInfo() << "40000 commits, 20000 merges, 10000 files. Git ms" << GitMs << "copy plan ms" << Time;
    QVERIFY( Time <= std::min<qint64>( 10000, GitMs * 2 ) );
}

void GitCore::registryReadRetry()
{
    const auto File = area_.filePath( "first-read/registry.json" );
    QString Id;
    {
        RepositoryRegistry Writer( File );
        Id = Writer.Register( "C:/first", "C:/first/.git", "first" );
    }
    const auto Name = QDir::toNativeSeparators( File ).toStdWString();
    HANDLE Held = CreateFileW( Name.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr );
    QVERIFY( Held != INVALID_HANDLE_VALUE );
    RepositoryRegistry Reader( File );
    QTest::qSleep( 800 );
    CloseHandle( Held );
    QTRY_VERIFY_WITH_TIMEOUT( Reader.Find( Id ).has_value(), 2000 );
}

void GitCore::registryBoundedWrite()
{
    const auto File = area_.filePath( "bounded/registry.json" );
    RepositoryRegistry Registry( File );
    const auto Id = Registry.Register( "C:/first", "C:/first/.git", "first" );
    QVERIFY( Registry.Trust( "C:/first" ) );
    QLockFile Lock( File + ".lock" );
    QVERIFY( Lock.tryLock() );
    QElapsedTimer Timer;
    Timer.start();
    QVERIFY( !Registry.Trust( "C:/second" ) );
    QVERIFY( Timer.restart() < 1000 );
    QVERIFY( !Registry.Distrust( "C:/first" ) );
    QVERIFY( Timer.restart() < 1000 );
    QVERIFY( !Registry.Forget( Id ) );
    QVERIFY( Timer.elapsed() < 1000 );
    QVERIFY( Registry.Find( Id ) );
    QVERIFY( Registry.IsTrusted( "C:/first" ) );
    QVERIFY( !Registry.IsTrusted( "C:/second" ) );
}

void GitCore::registryDropNote()
{
    const auto File = area_.filePath( "notes/registry.json" );
    RepositoryRegistry Registry( File );
    const auto Id = Registry.Register( "C:/note", "C:/note/.git", "note" );
    QLockFile Lock( File + ".lock" );
    QVERIFY( Lock.tryLock() );
    const QByteArray A( 40, 'a' ), B( 40, 'b' );
    QVERIFY( Registry.NoteOpened( Id, { A, "first" } ) );
    QVERIFY( Registry.Opened( Id, A ) );
    QTest::qSleep( 550 );
    QVERIFY( Registry.NoteOpened( Id, { B, "second" } ) );
    QTRY_VERIFY_WITH_TIMEOUT( !Registry.Opened( Id, A ), 4000 );
    QVERIFY( Registry.Opened( Id, B ) );
    Lock.unlock();
    QTRY_VERIFY( bytes( File ).contains( "second" ) );
    QVERIFY( !bytes( File ).contains( "first" ) );
}

void GitCore::selectionDates()
{
    const auto Dir = area_.filePath( "selection" );
    init( Dir );
    Test::WriteFile( Dir + "/sub/nested/item", "one" );
    Test::WriteFile( Dir + "/other", "two" );
    const auto First = Test::Commit( Dir, "first", 0 );
    Test::WriteFile( Dir + "/sub/new", "three" );
    const auto Head = Test::Commit( Dir, "second", 1 );
    OperationContext Plan;
    Plan.workerRead_ = Plan.freshEnumerationMetadata_ = true;
    for( bool Folder : { false, true } ) {
        auto Repo = Repository::Open( Dir, {}, {} ).Value();
        const auto Date = Repo->Read( First, {} ).Value().committed_.toMSecsSinceEpoch();
        auto Provider = MakeProvider( Repo, Head );
        const auto Path = Folder ? "sub" : "sub/nested";
        QVERIFY( Repo->LastChanges( Head, Path, Folder, []( const auto& ) { return true; }, {} ).HasValue() );
        const auto Before = StartedProcessCount();
        if( Folder ) {
            auto Cursor = Provider->Enumerate( ToLocator( { Repo->Info().id_, Head, Path } ), Plan ).get();
            REQUIRE_RESULT( Cursor );
            auto Nested = Provider->Enumerate( ToLocator( { Repo->Info().id_, Head, "sub/nested" } ), Plan ).get();
            REQUIRE_RESULT( Nested );
        }
        auto Entry = Provider->Resolve( ToLocator( { Repo->Info().id_, Head, "sub/nested/item", false } ), Plan ).get();
        REQUIRE_RESULT( Entry );
        QCOMPARE( Entry.Value().modifiedUtcMs_, Date );
        QCOMPARE( StartedProcessCount(), Before );
    }
}

void GitCore::folderBytes()
{
    const auto Dir = area_.filePath( "folder-bytes" );
    init( Dir );
    const auto Blob = Test::RunGit( Dir, { "hash-object", "-w", "--stdin" }, "data" ).trimmed();
    const auto Head = indexTree( Dir, "100644 " + Blob + "\taux.md" + '\0' + "100644 " + Blob + "\tfolder/file" + '\0', "names" );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    auto Provider = MakeProvider( Repo, Head );
    QVERIFY( Repo->PrepareTree( Head, {} ).HasValue() );
    auto Root = Provider->Resolve( ToLocator( { Repo->Info().id_, Head } ), {} ).get();
    REQUIRE_RESULT( Root );
    const auto Before = StartedProcessCount();
    auto Size = hc::folders::Measure( *Provider, Root.Value(), {} );
    REQUIRE_RESULT( Size );
    QCOMPARE( Size.Value(), 8u );
    QCOMPARE( StartedProcessCount(), Before );
}

void GitCore::workLfs()
{
    const auto Dir = area_.filePath( "work-lfs" );
    init( Dir );
    const QByteArray Content( 4 * 1024 * 1024, 'x' );
    const auto Pointer = "version https://git-lfs.github.com/spec/v1\noid sha256:" +
        QCryptographicHash::hash( Content, QCryptographicHash::Sha256 ).toHex() + "\nsize " + QByteArray::number( Content.size() ) + '\n';
    Test::WriteFile( Dir + "/.gitattributes", "sample filter=lfs\n" );
    Test::WriteFile( Dir + "/sample", Pointer );
    const auto Head = Test::Commit( Dir, "pointer", 0 );
    Test::RunGit( Dir, { "config", "filter.lfs.clean", "exit 1" } );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    Test::WriteFile( Dir + "/sample", Content );
    auto Work = Repo->WorkChanges( Head, nullptr, {} );
    REQUIRE_RESULT( Work );
    QVERIFY( Work.Value().isEmpty() );
    OperationContext Cancel;
    std::stop_source Stop;
    Cancel.stopToken_ = Stop.get_token();
    quint64 Hashed = 0;
    Cancel.progress_ = [&]( quint64 Bytes ) { Hashed = Bytes; Stop.request_stop(); };
    auto Interrupted = Repo->WorkChanges( Head, nullptr, Cancel );
    QVERIFY( !Interrupted.HasValue() );
    QCOMPARE( Interrupted.Failure().category_, hc::storage::ErrorCategory::Cancelled );
    QVERIFY( Hashed > 0 && Hashed < quint64( Content.size() ) );
    Hashed = 0;
    OperationContext Automatic;
    Automatic.progress_ = [&]( quint64 Bytes ) { Hashed = Bytes; };
    Automatic.workload_.intent_ = hc::storage::WorkloadIntent::Automatic;
    Work = Repo->WorkChanges( Head, nullptr, Automatic );
    REQUIRE_RESULT( Work );
    QCOMPARE( Work.Value().size(), 1 );
    QVERIFY( Work.Value().first().comparisonUnavailable_ );
    QCOMPARE( Hashed, 0u );
    for( const auto& Data : { QByteArray( Content.size(), 'a' ), QByteArray( "short" ) } ) {
        Test::WriteFile( Dir + "/sample", Data );
        OperationContext Verify;
        Hashed = 0;
        Verify.progress_ = Automatic.progress_;
        Work = Repo->WorkChanges( Head, nullptr, Verify );
        REQUIRE_RESULT( Work );
        QCOMPARE( Work.Value().size(), 1 );
        QVERIFY( !Work.Value().first().comparisonUnavailable_ );
        QCOMPARE( Hashed, Data.size() == Content.size() ? quint64( Content.size() ) : 0u );
    }
}

void GitCore::ignoredAndCase()
{
    const auto Dir = area_.filePath( "ignored" );
    init( Dir );
    Test::WriteFile( Dir + "/gone", "one" );
    Test::WriteFile( Dir + "/lower", "two" );
    const auto Head = Test::Commit( Dir, "base", 0 );
    Test::RunGit( Dir, { "rm", "--cached", "gone" } );
    Test::WriteFile( Dir + "/.git/info/exclude", "gone\n" );
    Test::RunGit( Dir, { "mv", "lower", "LOWER" } );
    Test::WriteFile( Dir + "/LOWER", "rewritten" );
    Test::RunGit( Dir, { "add", "LOWER" } );
    int Others = -1;
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    auto Work = Repo->WorkChanges( Head, &Others, {} );
    REQUIRE_RESULT( Work );
    QCOMPARE( Others, 0 );
    QCOMPARE( Work.Value().size(), 3 );
    for( const auto& Row : Work.Value() ) {
        QCOMPARE( Row.noLongerTracked_, Row.oldPath_ == "gone" );
        if( Row.oldPath_ == "lower" ) QCOMPARE( Row.kind_, ChangeKind::Deleted );
        if( Row.newPath_ == "LOWER" ) QCOMPARE( Row.kind_, ChangeKind::Added );
    }
}

void GitCore::resolvedMerge()
{
    const auto Dir = area_.filePath( "resolved" );
    init( Dir );
    Test::WriteFile( Dir + "/old", "base\n" );
    const auto Base = Test::Commit( Dir, "base", 0 );
    Test::RunGit( Dir, { "mv", "old", "file" } );
    const auto Renamed = Test::Commit( Dir, "rename", 1 );
    Test::RunGit( Dir, { "switch", "-qc", "side" } );
    Test::WriteFile( Dir + "/file", "side\n" );
    const auto Side = Test::Commit( Dir, "side", 3 );
    Test::RunGit( Dir, { "switch", "-q", "main" } );
    Test::WriteFile( Dir + "/file", "main\n" );
    const auto Main = Test::Commit( Dir, "main", 2 );
    Test::WriteFile( Dir + "/file", "resolved\n" );
    Test::Commit( Dir, "resolution", 4 );
    const auto Merge = Test::RunGit( Dir, { "commit-tree", "HEAD^{tree}", "-p", Main, "-p", Side, "-m", "merge" } ).trimmed();
    auto Reference = [&]( bool Merges ) {
        QStringList Args{ "log", "--date-order", "--follow", "-M", "--raw", "--numstat", "--format=row-%H" };
        if( Merges ) Args << "--diff-merges=first-parent";
        Args << Merge << "--" << "file";
        QByteArrayList Rows;
        for( const auto& Line : Test::RunGit( Dir, Args ).split( '\n' ) )
            if( Line.startsWith( "row-" ) ) Rows.append( Line.mid( 4 ) );
        return Rows;
    };
    const auto Oracle = Reference( true );
    const auto Original = Reference( false );
    QCOMPARE( Oracle, QByteArrayList( { Merge, Side, Main, Renamed, Base } ) );
    QCOMPARE( Oracle.mid( 1 ), Original );
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    QList<LogRow> Rows;
    auto Log = Repo->Log( { Merge, false, {}, "file", true }, [&]( const auto& Page ) { Rows += Page; return true; }, {} );
    REQUIRE_RESULT( Log );
    QCOMPARE( Rows.size(), Oracle.size() );
    for( int I = 0; I < Rows.size(); ++I ) QCOMPARE( Rows[I].commit_.id_, Oracle[I] );
    QCOMPARE( Rows[0].previousCommit_, Main );
    QCOMPARE( Rows[0].previousPath_, "file" );
    QCOMPARE( Rows[0].added_, 1 );
    QCOMPARE( Rows[0].removed_, 1 );
    QCOMPARE( Rows[3].renamedFrom_, "old" );
}

void GitCore::abbreviations()
{
    const auto Dir = area_.filePath( "abbreviations" );
    init( Dir );
    QByteArray Commits;
    for( int I = 1; I <= 350; ++I )
        Commits += "commit refs/heads/main\ncommitter test <test@example.invalid> " + QByteArray::number( 1700000000 + I ) + " +0000\ndata 1\nx\n\n";
    Test::RunGit( Dir, { "fast-import", "--quiet" }, Commits );
    const auto Ids = Test::RunGit( Dir, { "rev-list", "--all" } ).trimmed().split( '\n' );
    QHash<QByteArray, int> Counts;
    for( const auto& Id : Ids ) ++Counts[Id.first( 3 )];
    auto Repo = Repository::Open( Dir, {}, {} ).Value();
    int Checked = 0;
    for( auto It = Counts.cbegin(); It != Counts.cend(); ++It ) {
        if( It.value() < 2 ) continue;
        auto Lookup = Repo->Lookup( QString::fromLatin1( It.key() ), {} );
        REQUIRE_RESULT( Lookup );
        QCOMPARE( Lookup.Value().problem_, CommitProblem::Ambiguous );
        QCOMPARE( Lookup.Value().choices_.size(), It.value() );
        ++Checked;
        break;
    }
    QCOMPARE( Checked, 1 );
}

int main( int Argc, char** Argv )
{
    if( Argc == 2 && QByteArray( Argv[1] ) == "holdPipe" ) {
        Sleep( 2000 );
        return 0;
    }
    if( Argc > 2 && QByteArray( Argv[1] ) == "--no-pager" ) {
        // 자식이 표준 출력을 물려받은 채 부모만 먼저 끝나는 경우를 재현한다.
        if( QByteArray( Argv[Argc - 1] ) == "exitKeepingPipe" ) {
            wchar_t Exe[32768]{};
            GetModuleFileNameW( nullptr, Exe, 32768 );
            STARTUPINFOW Start{ sizeof Start };
            PROCESS_INFORMATION Child{};
            wchar_t Args[] = L"stub holdPipe";
            if( !CreateProcessW( Exe, Args, nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &Start, &Child ) ) return 2;
            CloseHandle( Child.hThread );
            CloseHandle( Child.hProcess );
            Test::WriteFile( "held", "ok" );
            return 0;
        }
        for( int I = 2; I < Argc; ++I ) {
            if( QByteArray( Argv[I] ) != "log" ) continue;
            auto Line = QByteArrayList{ "", QByteArray( 40, 'a' ), "", "a", "a", "a", "a", "0", "0", "first", "" }.join( '\0' );
            if( QByteArray( Argv[Argc - 1] ) == "file" ) {
                Line += QByteArrayList{ "\n:100644 100644 a b M", "file", "2\t1\tfile", "" }.join( '\0' );
                Line += QByteArray( Line ).replace( "first", "second" );
            }
            DWORD Written;
            WriteFile( GetStdHandle( STD_OUTPUT_HANDLE ), Line.data(), DWORD( Line.size() ), &Written, nullptr );
            Sleep( 2000 );
        }
        return 0;
    }
    QTemporaryDir Settings;
    if( !Settings.isValid() ) return 2;
    QByteArray Config = "--config-dir=" + Settings.path().toLocal8Bit();
    int Count = 2;
    char* Args[] = { Argv[0], Config.data(), nullptr };
    QCoreApplication App( Count, Args );
    if( Argc == 4 && QByteArray( Argv[1] ) == "registerMany" ) {
        RepositoryRegistry Registry( QString::fromLocal8Bit( Argv[2] ) );
        for( int I = 0; I < 40; ++I ) {
            const auto Path = QString::fromLocal8Bit( Argv[3] ) + '/' + QString::number( I );
            if( Registry.Register( Path, Path + "/.git", "shared" ).isEmpty() ) return 3;
            QCoreApplication::processEvents();
        }
        return 0;
    }
    if( Argc == 4 && QByteArray( Argv[1] ) == "register" ) {
        RepositoryRegistry Registry( QString::fromLocal8Bit( Argv[2] ) );
        const QString Path = QString::fromLocal8Bit( Argv[3] );
        return Registry.Register( Path, Path + "/.git", "shared" ).isEmpty() ? 3 : 0;
    }
    GitCore Tests;
    return QTest::qExec( &Tests, Argc, Argv );
}

#include "tstGitCore.moc"
