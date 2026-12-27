#include "gitFixture.hpp"
#include "photoNote.hpp"

/// 모듈
#include "UniqueLibs/git/core/gitProcess.hpp"
#include "UniqueLibs/git/ui/commitGraph.hpp"
#include "UniqueLibs/git/ui/commitModel.hpp"
#include "UniqueLibs/git/ui/diffCanvas.hpp"
#include "UniqueLibs/git/ui/diffEngine.hpp"
#include "UniqueLibs/git/ui/fileHistoryPage.hpp"
#include "UniqueLibs/git/ui/gitUi.hpp"
#include "UniqueLibs/git/ui/historyPage.hpp"
#include "UniqueLibs/git/ui/openCommitDialog.hpp"
#include "UniqueLibs/git/ui/refWatcher.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "tests/remote/captureBoard.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/SegmentedControl.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <QtWidgets>
#include <AclAPI.h>
#include <TlHelp32.h>

using namespace hc::git;
using namespace hc::git::ui;
using hc::test::At;
using hc::test::RunGit;
using hc::test::WriteFile;
using Scheme = fm::style::ThemeManager::Scheme;

namespace
{
    constexpr int Wait = 20000;

    /// 이 시험이 띄운 git 가운데 아직 살아 있는 것. 다른 프로그램의 git은 세지 않는다.
    int childProcesses()
    {
        const HANDLE Snapshot = CreateToolhelp32Snapshot( TH32CS_SNAPPROCESS, 0 );
        PROCESSENTRY32W Entry{ sizeof( Entry ) }; int Count = 0;
        for( BOOL More = Process32FirstW( Snapshot, &Entry ); More; More = Process32NextW( Snapshot, &Entry ) )
            if( Entry.th32ParentProcessID == GetCurrentProcessId() && QString::fromWCharArray( Entry.szExeFile ).startsWith( QStringLiteral( "git" ), Qt::CaseInsensitive ) ) ++Count;
        CloseHandle( Snapshot );
        return Count;
    }

    /// 저장소의 상태를 나타내는 파일. 조회가 하나라도 바꾸면 알아챈다.
    QByteArray stateOf( const QString& Repository )
    {
        QCryptographicHash Hash( QCryptographicHash::Sha256 );
        QDirIterator Files( Repository, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories );
        QStringList Names; while( Files.hasNext() ) Names.append( Files.next() );
        Names.sort();
        for( const auto& Name : Names ) {
            QFile File( Name ); if( !File.open( QIODevice::ReadOnly ) ) continue;
            Hash.addData( Name.toUtf8() ); Hash.addData( File.readAll() );
        }
        return Hash.result();
    }

    void capture( QWidget& Page, const QString& Name )
    {
        const auto Folder = qEnvironmentVariable( "HC_GIT_UI_CAPTURE" );
        if( Folder.isEmpty() ) return;
        QTest::qWait( 80 );
        QVERIFY( QDir().mkpath( Folder ) );
        const auto Scheme = fm::style::ThemeManager::instance().scheme() == fm::style::ThemeManager::Scheme::Dark ? "dark" : "light";
        QVERIFY( Page.grab().save( QStringLiteral( "%1/history-%2-%3.png" ).arg( Folder, Name, QLatin1StringView( Scheme ) ) ) );
    }
    void captureBoth( QWidget& Page, const QString& Name )
    {
        if( qEnvironmentVariable( "HC_GIT_UI_CAPTURE" ).isEmpty() ) return;
        capture( Page, Name );
        fm::style::ThemeManager::instance().setScheme( Scheme::Dark ); capture( Page, Name ); fm::style::ThemeManager::instance().setScheme( Scheme::Light );
    }

    template< class Type > Type* child( QWidget& Parent, const char* Name ) { return static_cast<Type*>( Parent.findChild<QWidget*>( QString::fromLatin1( Name ) ) ); }
    QStringList subjects( const CommitModel& Model ) { QStringList Result; for( int Row = 0; Row < Model.Count(); ++Row ) Result.append( Model.At( Row ).log_.commit_.subject_ ); return Result; }
    CommitModel* modelOf( QWidget& Page, const char* List ) { return static_cast<CommitModel*>( child<RowList>( Page, List )->model() ); }
    QStringList names( const ChangeModel& Model ) { QStringList Result; for( int Row = 0; Row < Model.Count(); ++Row ) Result.append( DisplayPath( PathOf( Model.At( Row ) ) ) ); return Result; }

    /// 패널이 하는 일: 이력이 알릴 때마다 반대쪽 빠른 보기에 지금 차이를 보이고, 없으면 비운다.
    struct Follower
    {
        std::unique_ptr<DiffView> view_{ MakeDiffView() };
        DiffCanvas*         canvas_ = view_->findChild<DiffCanvas*>();
        int                 shown_ = 0;
        explicit Follower( Page& From )
        {
            view_->resize( 700, 500 ); view_->show();
            QObject::connect( &From, &Page::sigSelectionChanged, view_.get(), [this, &From] { if( const auto Now = From.CurrentDiff() ) { ++shown_; view_->Show( *Now ); } else view_->Clear(); } );
        }
        /// 앞 파일의 글도, 그것으로 할 수 있는 일도 없음.
        [[nodiscard]] bool Empty() const { return !canvas_->Rows() && canvas_->SelectedText().isEmpty() && !child<QPushButton>( *view_, "hc.git.diff.compare" )->isEnabled() && view_->Title() == QStringLiteral( "차이" ); }
        [[nodiscard]] QString Text() const { canvas_->SelectAll(); return canvas_->SelectedText(); }
    };

    /// 폴더 주인을 읽을 수 없게 한다. 주인을 모르는 폴더는 Git도 다른 사람의 것으로 보므로, 관리자 권한 없이 '신뢰해야 열리는 저장소'가 된다. 사라질 때 되돌린다.
    class Stranger final
    {
    public:
        explicit Stranger( const QString& Folder )
        {
            const auto Path = QDir::toNativeSeparators( Folder ).toStdWString();
            // 막은 뒤에는 권한을 읽을 수도 없으므로 되돌릴 핸들을 먼저 연다.
            handle_ = CreateFileW( Path.c_str(), READ_CONTROL | WRITE_DAC, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr );
            if( handle_ == INVALID_HANDLE_VALUE || GetSecurityInfo( handle_, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &before_, nullptr, &descriptor_ ) != ERROR_SUCCESS ) return;
            BYTE Sid[ SECURITY_MAX_SID_SIZE ]; DWORD Size = sizeof( Sid );
            if( !CreateWellKnownSid( WinCreatorOwnerRightsSid, nullptr, Sid, &Size ) ) return;
            EXPLICIT_ACCESSW Deny{}; Deny.grfAccessPermissions = READ_CONTROL; Deny.grfAccessMode = DENY_ACCESS; Deny.grfInheritance = NO_INHERITANCE; Deny.Trustee.TrusteeForm = TRUSTEE_IS_SID; Deny.Trustee.ptstrName = reinterpret_cast<LPWSTR>( Sid );
            PACL Now = nullptr;
            ready_ = SetEntriesInAclW( 1, &Deny, before_, &Now ) == ERROR_SUCCESS && SetSecurityInfo( handle_, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, Now, nullptr ) == ERROR_SUCCESS;
            LocalFree( Now );
        }
        ~Stranger()
        {
            if( ready_ ) SetSecurityInfo( handle_, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, before_, nullptr );
            LocalFree( descriptor_ ); if( handle_ != INVALID_HANDLE_VALUE ) CloseHandle( handle_ );
        }
        Q_DISABLE_COPY_MOVE( Stranger )
        [[nodiscard]] bool Ready() const { return ready_; }
    private:
        HANDLE              handle_ = INVALID_HANDLE_VALUE;
        PACL                before_ = nullptr;
        PSECURITY_DESCRIPTOR descriptor_ = nullptr;
        bool                ready_ = false;
    };
}

class GitUi final : public QObject
{
    Q_OBJECT
    QTemporaryDir folder_{ QDir::temp().filePath( QStringLiteral( "hc-git-ui-XXXXXX" ) ) };
    hc::test::PhotoNote photo_;
    QString big_, many_;

    QString folder( const char* Name ) const { return folder_.filePath( QString::fromLatin1( Name ) ); }
    std::unique_ptr<HistoryPage> history( const QString& Path )
    {
        auto Page = std::make_unique<HistoryPage>( Path, nullptr );
        Page->resize( 946, 750 ); Page->show();
        return Page;
    }
    static bool ready( HistoryPage& Page )
    {
        auto* Model = modelOf( Page, "hc.git.history.commits" );
        return QTest::qWaitFor( [&] { return Model->Count() > 0 && !Model->Loading(); }, Wait );
    }
    /// 고른 커밋의 바뀐 파일까지 나올 때까지.
    static bool settled( HistoryPage& Page )
    {
        if( QTest::qWaitFor( [&] { return ready( Page ) && Page.CurrentDiff().has_value(); }, Wait ) ) return true;
        auto* Model = modelOf( Page, "hc.git.history.commits" ); auto* Files = modelOf2( Page );
        qWarning().noquote() << "끝나지 않음: 커밋" << Model->Count() << "읽는 중" << Model->Loading() << "고른 줄" << child<RowList>( Page, "hc.git.history.commits" )->CurrentRow() << "파일" << Files->rowCount() << "고른 파일" << child<RowList>( Page, "hc.git.history.files" )->CurrentRow()
            << "| 상태" << Page.StatusLeft() << "| 일하는 스레드" << Pool()->activeThreadCount() << "자식" << childProcesses();
        for( auto* Shown : Page.findChildren<Notice*>() ) if( Shown->isVisible() ) qWarning().noquote() << "안내:" << Shown->Title() << Shown->Detail();
        return false;
    }
    /// 파일 이력이 지금 보이는 비교. 줄을 고른 직후에는 잠깐 비어 있다.
    static DiffRequest chosen( FileHistoryPage& Page ) { (void)QTest::qWaitFor( [&] { return Page.CurrentDiff().has_value(); }, Wait ); return Page.CurrentDiff().value_or( DiffRequest() ); }
    static QAbstractItemModel* modelOf2( HistoryPage& Page ) { return child<RowList>( Page, "hc.git.history.files" )->model(); }
    std::unique_ptr<OpenCommitDialog> dialog( const OpenCommitRequest& Request, QList<OpenCommitChoice>* Chosen = nullptr )
    {
        auto Dialog = std::make_unique<OpenCommitDialog>( Request, [Chosen]( const OpenCommitChoice& Choice ) { if( Chosen ) Chosen->append( Choice ); }, nullptr );
        Dialog->show();
        return Dialog;
    }
    static bool confirmed( OpenCommitDialog& Dialog, const QByteArray& Id )
    {
        auto* State = child<fm::ui::Label>( Dialog, "hc.git.openCommit.state" );
        if( QTest::qWaitFor( [&] { return State->isVisible() && State->text() == ShortId( Id ) + QStringLiteral( " 확인됨" ); }, Wait ) ) return true;
        // 기다려도 오지 않으면 창이 무엇을 보이고 있었는지 남긴다.
        qWarning().noquote() << "확인되지 않음:" << ShortId( Id ) << "| 상태" << State->isVisible() << State->text() << "| 입력" << child<QLineEdit>( Dialog, "hc.git.openCommit.input" )->text();
        qWarning() << "일하는 스레드" << Pool()->activeThreadCount() << "자식" << childProcesses();
        for( auto* Shown : Dialog.findChildren<Notice*>() ) if( Shown->isVisible() ) qWarning().noquote() << "안내:" << Shown->Title() << Shown->Detail();
        for( auto* Shown : Dialog.findChildren<ProblemBand*>() ) if( Shown->isVisible() ) qWarning().noquote() << "띠:" << Shown->Title() << Shown->Detail();
        return false;
    }
    static void type( OpenCommitDialog& Dialog, const QString& Text )
    {
        auto* Input = child<QLineEdit>( Dialog, "hc.git.openCommit.input" );
        Input->setFocus(); Input->selectAll(); QTest::keyClick( Input, Qt::Key_Delete ); QTest::keyClicks( Input, Text );
    }
    static bool troubled( OpenCommitDialog& Dialog )
    {
        auto* Problem = child<QWidget>( Dialog, "hc.git.openCommit.problem" );
        return QTest::qWaitFor( [&] { return Problem->isVisible(); }, Wait );
    }
    static QStringList trouble( OpenCommitDialog& Dialog )
    {
        auto* Problem = child<QWidget>( Dialog, "hc.git.openCommit.problem" );
        auto* Band = Problem->findChild<ProblemBand*>();
        QStringList Result{ Band->Title(), Band->Detail() };
        for( auto* Button : Problem->findChildren<QPushButton*>() ) if( Button->isVisible() ) Result.append( Button->text() );
        return Result;
    }
    static bool canOpen( OpenCommitDialog& Dialog ) { return child<QPushButton>( Dialog, "hc.git.openCommit.opposite" )->isEnabled() || child<QPushButton>( Dialog, "hc.git.openCommit.tab" )->isEnabled(); }

private slots:
    void initTestCase()
    {
        hc::test::IsolateGit();
        QVERIFY( folder_.isValid() );
        // 임시 폴더가 다른 저장소 안에 있어도 저장소를 찾는 일이 여기서 멈춘다. 빈 .git 파일은 저장소가 아니면서 위로 올라가는 것도 막는다.
        WriteFile( folder( ".git" ), {} );
        photo_ = hc::test::MakePhotoNote( folder( "PhotoNote" ) );
        QCOMPARE( RunGit( photo_.path_, { "rev-list", "--count", "--all" } ).trimmed(), "412" );
        QCOMPARE( RunGit( photo_.path_, { "ls-tree", "-r", "--name-only", "v1.4.0" } ).count( '\n' ), 214 );
    }
    void cleanup() { fm::style::ThemeManager::instance().setScheme( Scheme::Light ); }
    void cleanupTestCase() { QTRY_COMPARE_WITH_TIMEOUT( childProcesses(), 0, 5000 ); }

    // ---- 흐름 그림
    void lanes()
    {
        // 병합 여러 개, 부모가 넷인 병합, 뿌리 둘. 실제 저장소에서 읽은 순서로 확인한다.
        hc::test::Importer In; int Minute = 0;
        const auto when = [&] { return At( "2026-01-01 00:00" ).addSecs( 60 * ++Minute ); };
        const QString Who = QStringLiteral( "이도윤" );
        const int Root = In.Commit( "refs/heads/main", "root", Who, when(), {} );
        const int Second = In.Commit( "refs/heads/docs", "second root", Who, when(), {} );
        const int A = In.Commit( "refs/heads/a", "a", Who, when(), { Root } ), B = In.Commit( "refs/heads/b", "b", Who, when(), { Root } ), D = In.Commit( "refs/heads/d", "d", Who, when(), { Root } );
        const int Main = In.Commit( "refs/heads/main", "main", Who, when(), { Root } );
        const int Octopus = In.Commit( "refs/heads/main", "octopus", Who, when(), { Main, A, B, D } );
        const int Joined = In.Commit( "refs/heads/main", "join roots", Who, when(), { Octopus, Second } );
        In.Commit( "refs/heads/main", "tip", Who, when(), { Joined } );
        const auto Path = folder( "lanes" ); In.Write( Path );

        auto Page = history( Path ); QVERIFY( ready( *Page ) );
        auto& Model = *modelOf( *Page, "hc.git.history.commits" );
        QCOMPARE( subjects( Model ), ( QStringList{ "tip", "join roots", "octopus", "main", "d", "b", "a", "second root", "root" } ) );
        // 첫 부모는 언제나 같은 차선이다.
        for( const auto* Name : { "tip", "join roots", "octopus", "main", "root" } ) QCOMPARE( Model.At( int( subjects( Model ).indexOf( Name ) ) ).graph_.lane_, quint16( 0 ) );
        // 문어발 병합의 줄에는 점에서 나가는 선이 셋 더 있다.
        const auto& Merge = Model.At( 2 ).graph_;
        QCOMPARE( std::ranges::count_if( Merge.lines_, []( const GraphLine& Line ) { return ( Line.parts_ & GraphLine::Joins ) && ( Line.parts_ & GraphLine::Below ) && Line.lane_ != 0; } ), 3 );
        QSet<int> Lanes; for( const auto* Name : { "main", "a", "b", "d", "second root" } ) Lanes.insert( Model.At( int( subjects( Model ).indexOf( Name ) ) ).graph_.lane_ );
        QCOMPARE( Lanes.size(), 5 );
        // 어느 줄이든 아래로 나간 선은 다음 줄의 위에서 이어진다.
        for( int Row = 0; Row + 1 < Model.Count(); ++Row ) {
            QSet<int> Out, Into;
            for( const auto& Line : Model.At( Row ).graph_.lines_ ) if( Line.parts_ & GraphLine::Below ) Out.insert( Line.lane_ );
            for( const auto& Line : Model.At( Row + 1 ).graph_.lines_ ) if( Line.parts_ & GraphLine::Above ) Into.insert( Line.lane_ );
            QCOMPARE( Out, Into );
        }
        // 뿌리 아래로는 선이 나가지 않는다.
        for( const auto& Line : Model.At( Model.Count() - 1 ).graph_.lines_ ) QVERIFY( !( Line.parts_ & GraphLine::Below ) );
        capture( *Page, "lanes" );
    }

    void subjectsOfEveryKind()
    {
        hc::test::Importer In;
        const QString Long = QStringLiteral( "아주 긴 제목 " ).repeated( 200 );
        int Last = In.Commit( "refs/heads/main", "", QStringLiteral( "이도윤" ), At( "2026-01-01 01:00" ), {} );
        Last = In.Commit( "refs/heads/main", Long, QStringLiteral( "이도윤" ), At( "2026-01-01 02:00" ), { Last } );
        Last = In.Commit( "refs/heads/main", QStringLiteral( "한글 \u202E뒤집힌 제목" ), QStringLiteral( "이도윤" ), At( "2026-01-01 03:00" ), { Last } );
        const auto Path = folder( "subjects" ); In.Write( Path );
        auto Page = history( Path ); QVERIFY( ready( *Page ) );
        auto* Model = modelOf( *Page, "hc.git.history.commits" );
        const auto title = [&]( const int Row ) { return Model->index( Row, 1 ).data( CellRole ).value<Cell>().text_; };
        QCOMPARE( title( 2 ), QStringLiteral( "(제목 없음)" ) );
        QVERIFY( title( 1 ).startsWith( QStringLiteral( "아주 긴 제목" ) ) && title( 1 ).size() <= 1001 );
        QCOMPARE( title( 0 ), QStringLiteral( "한글 뒤집힌 제목" ) );
        auto* List = child<RowList>( *Page, "hc.git.history.commits" );
        QCOMPARE( List->horizontalScrollBar()->maximum(), 0 );
        capture( *Page, "subjects" );
    }

    // ---- 이력
    void historyPage()
    {
        const auto Before = stateOf( photo_.path_ );
        auto Page = history( photo_.path_ ); QVERIFY( settled( *Page ) );
        auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Model = modelOf( *Page, "hc.git.history.commits" );
        auto* Files = child<RowList>( *Page, "hc.git.history.files" ); auto* Changes = static_cast<ChangeModel*>( Files->model() );
        QCOMPARE( Page->Title(), QStringLiteral( "Git · PhotoNote" ) );
        QCOMPARE( Page->StatusLeft(), QStringLiteral( "커밋 412개" ) );
        QCOMPARE( child<NamePlate>( *Page, "hc.git.history.branch" )->Text(), "main" );
        QCOMPARE( subjects( *Model ).first( 3 ), ( QStringList{ QStringLiteral( "썸네일 캐시 크기 제한을 설정에서 바꾼다" ), QStringLiteral( "쓰지 않는 레거시 보기 코드를 지운다" ), QStringLiteral( "README 설치 방법을 고친다" ) } ) );

        List->SelectRow( 1 );
        QTRY_COMPARE_WITH_TIMEOUT( names( *Changes ), ( QStringList{ "CMakeLists.txt", "src/legacy.cpp", "src/legacy.hpp", "src/view.cpp" } ), Wait );
        const auto lines = [&]( const int Row ) { const auto& Item = Changes->At( Row ); return LinesText( Item.stats_, Item.added_, Item.removed_ ); };
        QCOMPARE( lines( 1 ), QStringLiteral( "+0 −612" ) ); QCOMPARE( lines( 3 ), QStringLiteral( "+3 −6" ) );
        const auto Diff = Page->CurrentDiff(); QVERIFY( Diff );
        QCOMPARE( Diff->new_.commit_, photo_[ "b81f0d2" ] ); QCOMPARE( Diff->old_.commit_, photo_[ "e07a3c5" ] );
        QVERIFY( !Page->findChildren<fm::ui::Label*>().isEmpty() );
        const auto Meta = [&] { for( auto* Label : Page->findChildren<fm::ui::Label*>() ) if( Label->text().contains( QStringLiteral( " · 부모 " ) ) ) return Label->text(); return QString(); };
        QCOMPARE( Meta(), QStringLiteral( "%1 · 김하늘 · 2026-12-24 18:10 · 아직 올리지 않음 · 부모 %2" ).arg( ShortId( photo_[ "b81f0d2" ] ), ShortId( photo_[ "e07a3c5" ] ) ) );

        // 병합 커밋: 부모를 고르면 비교가 바뀐다.
        List->SelectRow( Model->Find( photo_[ "e07a3c5" ] ) );
        QTRY_VERIFY_WITH_TIMEOUT( Page->CurrentDiff() && Page->CurrentDiff()->new_.commit_ == photo_[ "e07a3c5" ], Wait );
        QCOMPARE( names( *Changes ), ( QStringList{ "src/decoder/decoder.hpp", "src/decoder/heicDecoder.cpp" } ) );
        fm::ui::SegmentedControl* Parents = nullptr;
        for( auto* Item : Page->findChildren<fm::ui::SegmentedControl*>() ) if( Item->isVisible() && Item->items().first().startsWith( QStringLiteral( "부모" ) ) ) Parents = Item;
        QVERIFY( Parents );
        Parents->button( 1 )->click();
        QTRY_COMPARE_WITH_TIMEOUT( names( *Changes ), QStringList{ "docs/log.txt" }, Wait );
        QCOMPARE( Page->CurrentDiff()->old_.commit_, photo_[ "7f2b9ae" ] );

        // 찾기, 지금 브랜치, 경로
        auto* Find = child<QLineEdit>( *Page, "hc.git.history.find" );
        Find->setText( QStringLiteral( "디코더" ) );
        QTRY_COMPARE_WITH_TIMEOUT( subjects( *Model ), ( QStringList{ QStringLiteral( "HEIC 디코더를 추가한다" ), QStringLiteral( "디코더 인터페이스를 나눈다" ) } ), Wait );
        QTRY_COMPARE( Page->StatusLeft(), QStringLiteral( "커밋 412개 · 2개 표시" ) );
        Find->setText( QStringLiteral( "박지우" ) ); QTRY_COMPARE_WITH_TIMEOUT( Model->Count(), 4, Wait );
        Find->setText( ShortId( photo_[ "1b7c3d8" ] ) ); QTRY_COMPARE_WITH_TIMEOUT( subjects( *Model ), QStringList{ QStringLiteral( "v1.4.0 버전을 확정한다" ) }, Wait );
        Find->setText( QStringLiteral( "없는 말" ) );
        QTRY_VERIFY_WITH_TIMEOUT( child<Notice>( *Page, "hc.git.history.empty" )->isVisible(), Wait );
        QCOMPARE( child<Notice>( *Page, "hc.git.history.empty" )->Title(), QStringLiteral( "찾은 커밋이 없습니다" ) );
        QVERIFY( !Page->CurrentDiff() );
        Find->clear(); QTRY_COMPARE_WITH_TIMEOUT( Model->Count(), 412, Wait );
        Page->findChild<fm::ui::SegmentedControl*>()->setCurrentIndex( 0 );
        QTRY_COMPARE_WITH_TIMEOUT( Model->Count(), 411, Wait );

        // 저장과 되살리기
        auto State = Page->CaptureState(); State[ "narrow" ] = "src/decoder"; State[ "all" ] = true;
        List->SelectRow( 0 );
        HistoryPage Other( photo_.path_, nullptr ); Other.resize( 946, 750 ); Other.RestoreState( State ); Other.show();
        auto* OtherModel = modelOf( Other, "hc.git.history.commits" );
        QTRY_COMPARE_WITH_TIMEOUT( OtherModel->Count(), 2, Wait );
        // 늘어나는 제목 칸은 세로 스크롤 막대가 있고 없음에 따라 달라진다.
        for( const int Column : { 0, 2, 3, 4 } ) QCOMPARE( Other.CaptureState()[ "columns" ][ Column ], State[ "columns" ][ Column ] );
        // 패널은 240까지 좁아진다. 화면이 패널을 밀어 넓히지 않고, 숨긴 칸의 폭도 잊지 않는다.
        QVERIFY2( Other.minimumSizeHint().width() <= 240, qPrintable( QString::number( Other.minimumSizeHint().width() ) ) );
        Other.resize( 240, 500 ); QTest::qWait( 50 ); auto* Narrow = child<RowList>( Other, "hc.git.history.commits" ); QVERIFY( Narrow->isColumnHidden( 2 ) && Narrow->isColumnHidden( 3 ) && Narrow->columnWidth( 1 ) > 50 );
        for( const int Column : { 0, 2, 3, 4 } ) QCOMPARE( Other.CaptureState()[ "columns" ][ Column ], State[ "columns" ][ Column ] );
        Other.resize( 946, 750 ); QTest::qWait( 50 ); QVERIFY( !Narrow->isColumnHidden( 2 ) && !Narrow->isColumnHidden( 4 ) );
        QCOMPARE( stateOf( photo_.path_ ), Before );
    }

    void historyCommands()
    {
        auto Page = history( photo_.path_ ); QVERIFY( settled( *Page ) );
        auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Files = child<RowList>( *Page, "hc.git.history.files" );
        List->SelectRow( modelOf( *Page, "hc.git.history.commits" )->Find( photo_[ "1b7c3d8" ] ) );
        QTRY_VERIFY_WITH_TIMEOUT( Page->CurrentDiff() && Page->CurrentDiff()->new_.commit_ == photo_[ "1b7c3d8" ], Wait );
        QSignalSpy Open( Page.get(), &Page::sigOpenCommit ), Preview( Page.get(), &Page::sigPreview ), View( Page.get(), &Page::sigView ), Compare( Page.get(), &Page::sigCompare ), Copy( Page.get(), &Page::sigCopy ), Path( Page.get(), &Page::sigFileHistory );
        QVERIFY( Page->Execute( "hc.git.openCommit" ) ); QCOMPARE( Open.size(), 1 );
        const auto Choice = Open[ 0 ][ 0 ].value<OpenCommitChoice>();
        QCOMPARE( Choice.at_.commit_, photo_[ "1b7c3d8" ] ); QCOMPARE( Choice.label_, "v1.4.0" ); QVERIFY( !Choice.newTab_ );
        // 최근에 연 커밋은 실제로 연 패널이 적는다. 화면은 부탁만 한다.
        QVERIFY( !RepositoryRegistry::Shared().Opened( Choice.at_.repository_, Choice.at_.commit_ ) );
        // 커밋을 두 번 누르면 바뀐 파일로 옮긴다.
        Page->activateWindow(); List->setFocus();
        QTest::mouseDClick( List->viewport(), Qt::LeftButton, {}, List->visualRect( List->currentIndex() ).center() );
        QTRY_VERIFY( Files->hasFocus() );
        QVERIFY( Page->Execute( "hc.viewer.quick" ) ); QCOMPARE( Preview.size(), 1 );
        QVERIFY( Page->Execute( "hc.viewer.open" ) ); QCOMPARE( View[ 0 ][ 1 ].toByteArray(), photo_[ "1b7c3d8" ] );
        QVERIFY( Page->Execute( "hc.file.compare" ) ); QCOMPARE( Compare[ 0 ][ 0 ].value<DiffRequest>().new_.kind_, DiffSide::Kind::WorkFile );
        QVERIFY( Page->Execute( "hc.file.copy" ) ); QCOMPARE( Copy.size(), 1 );
        QVERIFY( Page->Execute( "hc.git.fileHistory" ) ); QCOMPARE( Path.size(), 1 );
        QVERIFY( Page->Execute( "hc.git.copyCommitId" ) ); QCOMPARE( QGuiApplication::clipboard()->text().toLatin1(), photo_[ "1b7c3d8" ] );
        QVERIFY( !Page->CanExecute( "hc.file.delete" ) );
        QVERIFY( !Page->CanExecute( "hc.git.webPage" ) );       // 원격 주소가 없는 저장소
    }

    void followsOtherTools()
    {
        const auto Path = folder( "follow" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q" } );
        for( int Index = 0; Index < 60; ++Index ) hc::test::Commit( Path, QStringLiteral( "커밋 %1" ).arg( Index ), Index );
        auto Page = history( Path ); QVERIFY( ready( *Page ) );
        auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Model = modelOf( *Page, "hc.git.history.commits" );
        List->SelectRow( 30 ); List->verticalScrollBar()->setValue( 25 );
        QTest::qWait( 1000 );       // 고른 커밋의 바뀐 파일을 다 읽은 뒤부터 센다
        const auto Kept = Model->At( 30 ).log_.commit_.id_;
        const auto Started = StartedProcessCount();
        QTest::qWait( 2500 );
        QCOMPARE( StartedProcessCount(), Started );             // 바뀐 것이 없으면 git을 띄우지 않는다
        hc::test::Commit( Path, QStringLiteral( "밖에서 만든 커밋" ), 61 ); RunGit( Path, { "branch", "topic" } );
        QTRY_COMPARE_WITH_TIMEOUT( Model->Count(), 61, Wait );
        QCOMPARE( Model->At( List->CurrentRow() ).log_.commit_.id_, Kept ); QCOMPARE( List->CurrentRow(), 31 );
        QCOMPARE( List->verticalScrollBar()->value(), 26 );     // 고른 줄이 화면의 같은 자리에 있다
        RunGit( Path, { "symbolic-ref", "HEAD", "refs/heads/topic" } );
        QTRY_COMPARE_WITH_TIMEOUT( child<NamePlate>( *Page, "hc.git.history.branch" )->Text(), "topic", Wait );
    }

    void lateAnswersAreDropped()
    {
        auto Page = history( photo_.path_ ); QVERIFY( settled( *Page ) );
        auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Model = modelOf( *Page, "hc.git.history.commits" );
        for( int Round = 0; Round < 3; ++Round ) {
            // 읽기가 시작된 뒤에 다음 줄로 옮긴다. 앞 줄의 답이 나중 줄 아래에 나타나면 안 된다.
            for( int Row = 1; Row < 12; ++Row ) {
                List->SelectRow( Row ); QTest::qWait( 65 );
                if( const auto Now = Page->CurrentDiff() ) QCOMPARE( Now->new_.commit_.isEmpty() ? Now->old_.commit_ : Now->new_.commit_, Model->At( Row ).log_.commit_.id_ );
            }
        }
        QTRY_VERIFY_WITH_TIMEOUT( Page->CurrentDiff() && Page->CurrentDiff()->new_.commit_ == Model->At( 11 ).log_.commit_.id_, Wait );
        // 찾는 말을 이어 바꾸면 마지막 것만 남는다.
        auto* Find = child<QLineEdit>( *Page, "hc.git.history.find" );
        for( const auto& Text : { QStringLiteral( "작업" ), QStringLiteral( "이도윤" ), QStringLiteral( "HEIC" ) } ) { Find->setText( Text ); QTest::qWait( 320 ); }
        QTRY_COMPARE_WITH_TIMEOUT( Model->Count(), 1, Wait ); QTest::qWait( 500 ); QCOMPARE( Model->Count(), 1 );
    }

    // ---- 파일 이력
    void fileHistory()
    {
        const auto Opened = Repository::Open( photo_.path_, Settings(), MakeContext( {} ) ); QVERIFY( Opened.HasValue() );
        FileHistoryPage Page( Opened.Value()->Info().id_, {}, "src/gridView.hpp", nullptr ); Page.resize( 948, 760 ); Page.show();
        auto* List = child<RowList>( Page, "hc.git.fileHistory.versions" ); auto* Model = static_cast<CommitModel*>( List->model() );
        QTRY_COMPARE_WITH_TIMEOUT( Model->Count(), 4, Wait ); QTRY_VERIFY( Model->Complete() );
        QCOMPARE( Page.Title(), QStringLiteral( "gridView.hpp 이력" ) ); QCOMPARE( Page.StatusLeft(), QStringLiteral( "버전 4개" ) );
        const auto cell = [&]( const int Row, const int Column ) { return Model->index( Row, Column ).data( CellRole ).value<Cell>(); };
        QCOMPARE( cell( 0, 3 ).text_, QStringLiteral( "+9 −4" ) ); QCOMPARE( cell( 1, 3 ).text_, QStringLiteral( "+5 −1" ) ); QCOMPARE( cell( 2, 3 ).text_, QStringLiteral( "+38 −0" ) ); QCOMPARE( cell( 3, 3 ).text_, QStringLiteral( "+41 −0" ) );
        QCOMPARE( cell( 2, 1 ).chips_.size(), 1 ); QCOMPARE( cell( 2, 1 ).chips_[ 0 ].text_, QStringLiteral( "src/ui/tile.hpp에서 이동" ) );
        // 비교하는 쪽은 바로 앞 커밋에 있던 파일이고, 사람에게는 그 내용을 넣은 버전의 번호를 보인다.
        const auto content = [&]( const DiffSide& Side ) { return RunGit( photo_.path_, { "rev-parse", QString::fromLatin1( Side.commit_ + ':' + Side.path_ ) } ).trimmed(); };
        QCOMPARE( content( chosen( Page ).old_ ), content( { DiffSide::Kind::Commit, photo_[ "2f7ac98" ], "src/gridView.hpp", {} } ) );
        QTRY_COMPARE_WITH_TIMEOUT( chosen( Page ).old_.label_, ShortId( photo_[ "2f7ac98" ] ), Wait );
        List->SelectRow( 2 ); QCOMPARE( chosen( Page ).old_.path_, "src/ui/tile.hpp" ); QCOMPARE( chosen( Page ).new_.path_, "src/gridView.hpp" );
        List->SelectRow( 3 ); QCOMPARE( chosen( Page ).old_.kind_, DiffSide::Kind::None ); QCOMPARE( chosen( Page ).new_.path_, "src/ui/tile.hpp" );
        QSignalSpy Open( &Page, &Page::sigOpenCommit ), Compare( &Page, &Page::sigCompare );
        QVERIFY( Page.Execute( "hc.git.openCommit" ) ); QTRY_COMPARE_WITH_TIMEOUT( Open.size(), 1, Wait ); QCOMPARE( Open[ 0 ][ 0 ].value<OpenCommitChoice>().at_.path_, "src/ui" );
        QVERIFY( Page.Execute( "hc.file.compare" ) ); QCOMPARE( Compare[ 0 ][ 0 ].value<DiffRequest>().new_.path_, "src/gridView.hpp" );

        FileHistoryPage Other( {}, {}, {}, nullptr ); Other.RestoreState( Page.CaptureState() ); Other.show();
        auto* OtherList = child<RowList>( Other, "hc.git.fileHistory.versions" );
        QTRY_COMPARE_WITH_TIMEOUT( OtherList->CurrentRow(), 3, Wait );
    }

    // ---- 커밋 열기 창
    void openByName()
    {
        const auto Before = stateOf( photo_.path_ );
        QList<OpenCommitChoice> Chosen; OpenCommitRequest Request; Request.path_ = photo_.path_;
        auto Dialog = dialog( Request, &Chosen );
        QVERIFY( confirmed( *Dialog, photo_[ "4c9e17b" ] ) );       // 처음에는 지금 커밋
        type( *Dialog, "v1.4.0" ); QVERIFY( !canOpen( *Dialog ) );
        QVERIFY( confirmed( *Dialog, photo_[ "1b7c3d8" ] ) ); QVERIFY( canOpen( *Dialog ) );
        auto* Summary = child<QWidget>( *Dialog, "hc.git.openCommit.summary" );
        const auto text = [&] { QStringList Lines; for( auto* Label : Summary->findChildren<fm::ui::Label*>() ) Lines.append( Label->text() ); return Lines; };
        QTRY_COMPARE_WITH_TIMEOUT( text(), ( QStringList{ QStringLiteral( "v1.4.0 버전을 확정한다" ), QStringLiteral( "김하늘 · 2026-12-20 14:00 · 파일 3개 변경 · 이 커밋의 전체 파일 214개" ), QString::fromLatin1( photo_[ "1b7c3d8" ] ) } ), Wait );
        QTRY_COMPARE_WITH_TIMEOUT( child<RowList>( *Dialog, "hc.git.openCommit.history" )->CurrentRow(), modelOf( *Dialog, "hc.git.openCommit.history" )->Find( photo_[ "1b7c3d8" ] ), Wait );
        const auto Tabs = child<fm::ui::SegmentedControl>( *Dialog, "hc.git.openCommit.tabs" )->items();
        QCOMPARE( Tabs.first( 3 ), ( QStringList{ QStringLiteral( "이력" ), QStringLiteral( "브랜치 3" ), QStringLiteral( "태그 6" ) } ) ); QVERIFY( Tabs[ 3 ].startsWith( QStringLiteral( "최근에 연 커밋" ) ) );
        type( *Dialog, "HEAD~2" ); QVERIFY( confirmed( *Dialog, photo_[ "e07a3c5" ] ) );
        // 확인이 끝나기 전에 누른 Shift+Enter 도 이어서 연다.
        type( *Dialog, "main" ); QTest::keyClick( Dialog->focusWidget(), Qt::Key_Return, Qt::ShiftModifier );
        QTRY_COMPARE_WITH_TIMEOUT( Chosen.size(), 1, Wait );
        QCOMPARE( Chosen[ 0 ].at_.commit_, photo_[ "4c9e17b" ] ); QCOMPARE( Chosen[ 0 ].label_, "main" ); QCOMPARE( Chosen[ 0 ].ref_, "refs/heads/main" ); QVERIFY( Chosen[ 0 ].newTab_ ); QVERIFY( Chosen[ 0 ].at_.path_.isEmpty() );
        QVERIFY( !Dialog->isVisible() );
        QCOMPARE( stateOf( photo_.path_ ), Before );
    }

    void openFromLists()
    {
        QList<OpenCommitChoice> Chosen; OpenCommitRequest Request; Request.path_ = photo_.path_; Request.current_ = photo_[ "8e5f2a0" ]; Request.preferTab_ = true;
        auto Dialog = dialog( Request, &Chosen ); QVERIFY( confirmed( *Dialog, photo_[ "8e5f2a0" ] ) );
        auto* Tabs = child<fm::ui::SegmentedControl>( *Dialog, "hc.git.openCommit.tabs" ); auto* Find = child<QLineEdit>( *Dialog, "hc.git.openCommit.find" ); auto* Input = child<QLineEdit>( *Dialog, "hc.git.openCommit.input" );
        QTRY_COMPARE_WITH_TIMEOUT( Tabs->items().value( 2 ), QStringLiteral( "태그 6" ), Wait );
        auto* Tags = child<RowList>( *Dialog, "hc.git.openCommit.tags" ); auto* Branches = child<RowList>( *Dialog, "hc.git.openCommit.branches" ); auto* History = child<RowList>( *Dialog, "hc.git.openCommit.history" );
        Tabs->button( 2 )->click(); QVERIFY( Tags->isVisible() ); QCOMPARE( Tags->model()->rowCount(), 6 );
        Find->setText( "1.4" ); QCOMPARE( Tags->model()->rowCount(), 1 );
        Tags->SelectRow( 0 ); QVERIFY( confirmed( *Dialog, photo_[ "1b7c3d8" ] ) ); QCOMPARE( Input->text(), "v1.4.0" );
        Find->clear(); Tabs->button( 1 )->click(); QCOMPARE( Branches->model()->rowCount(), 3 );
        capture( *Dialog, "open-branches" );
        for( int Row = 0; Row < 3; ++Row ) if( Branches->model()->index( Row, 1 ).data().toString().startsWith( "feature/decoder" ) ) Branches->SelectRow( Row );
        QVERIFY( confirmed( *Dialog, photo_[ "7f2b9ae" ] ) );
        // 이력에서 찾기: 제목과 바뀐 경로
        Tabs->button( 0 )->click(); Find->setText( "heicDecoder.cpp" );
        QTRY_COMPARE_WITH_TIMEOUT( subjects( *modelOf( *Dialog, "hc.git.openCommit.history" ) ), QStringList{ QStringLiteral( "HEIC 디코더를 추가한다" ) }, Wait );
        // 입력 칸에서 ↓ 로 목록을 옮긴다.
        Find->clear(); QTRY_VERIFY_WITH_TIMEOUT( History->model()->rowCount() > 100, Wait );
        Input->setFocus(); History->SelectRow( 3 ); QTest::keyClick( Input, Qt::Key_Down );
        QCOMPARE( History->CurrentRow(), 4 ); QVERIFY( Input->hasFocus() || Dialog->focusWidget() == Input ); QVERIFY( confirmed( *Dialog, photo_[ "7f2b9ae" ] ) );
        QTest::keyClick( Input, Qt::Key_Return ); QTRY_COMPARE_WITH_TIMEOUT( Chosen.size(), 1, Wait );
        QVERIFY( Chosen[ 0 ].newTab_ );                          // openIn 이 "tab" 이면 새 탭이 기본
    }

    void problems()
    {
        // ① 번호 앞부분이 겹침. 412개면 앞 세 자가 같은 커밋이 언제나 있다.
        QHash<QByteArray, int> Counts; for( const auto& Id : RunGit( photo_.path_, { "rev-list", "--all" } ).split( '\n' ) ) if( !Id.isEmpty() ) ++Counts[ Id.first( 3 ) ];
        const auto Pair = std::find_if( Counts.cbegin(), Counts.cend(), []( const int Count ) { return Count == 2; } ); QVERIFY( Pair != Counts.cend() );
        // ② 같은 이름의 브랜치와 태그
        RunGit( photo_.path_, { "branch", "release", QString::fromLatin1( photo_[ "8e5f2a0" ] ) } ); RunGit( photo_.path_, { "tag", "release", QString::fromLatin1( photo_[ "f3b06c9" ] ) } );
        const auto Restore = qScopeGuard( [&] { RunGit( photo_.path_, { "branch", "-D", "release" } ); RunGit( photo_.path_, { "tag", "-d", "release" } ); } );
        QList<OpenCommitChoice> Chosen; OpenCommitRequest Request; Request.path_ = photo_.path_; Request.folder_ = "src/decoder";
        auto Dialog = dialog( Request, &Chosen ); QVERIFY( confirmed( *Dialog, photo_[ "4c9e17b" ] ) );
        auto* Choices = child<RowList>( *Dialog, "hc.git.openCommit.choices" );
        QTRY_VERIFY_WITH_TIMEOUT( child<fm::ui::SegmentedControl>( *Dialog, "hc.git.openCommit.tabs" )->items().value( 1 ).contains( ' ' ), Wait );

        const auto Prefix = QString::fromLatin1( Pair.key() );
        type( *Dialog, Prefix ); QVERIFY( troubled( *Dialog ) ); QVERIFY( !canOpen( *Dialog ) );
        QVERIFY2( trouble( *Dialog )[ 0 ].endsWith( QStringLiteral( "로 시작하는 커밋이 2개 있습니다" ) ), qPrintable( trouble( *Dialog )[ 0 ] ) );
        QCOMPARE( trouble( *Dialog )[ 1 ], QStringLiteral( "열 커밋을 고르거나 번호를 더 입력하세요." ) );
        QCOMPARE( Choices->model()->rowCount(), 2 ); QCOMPARE( Choices->CurrentRow(), -1 );     // 대신 골라 두지 않는다
        captureBoth( *Dialog, "error-prefix" );
        Choices->SelectRow( 1 ); QTRY_VERIFY_WITH_TIMEOUT( canOpen( *Dialog ), Wait ); QVERIFY( Choices->isVisible() );

        type( *Dialog, "release" ); QTRY_VERIFY_WITH_TIMEOUT( troubled( *Dialog ) && trouble( *Dialog )[ 0 ] == QStringLiteral( "이름이 release인 브랜치와 태그가 모두 있습니다" ), Wait ); QVERIFY( !canOpen( *Dialog ) );
        int Tag = -1; for( int Row = 0; Row < 2; ++Row ) if( Choices->model()->index( Row, 0 ).data().toString() == QStringLiteral( "태그" ) ) Tag = Row;
        QVERIFY( Tag >= 0 ); Choices->SelectRow( Tag ); QVERIFY( confirmed( *Dialog, photo_[ "f3b06c9" ] ) );
        captureBoth( *Dialog, "error-names" );

        type( *Dialog, "v1.5.0" ); QTRY_VERIFY_WITH_TIMEOUT( troubled( *Dialog ) && trouble( *Dialog )[ 0 ] == QStringLiteral( "v1.5.0이라는 커밋, 브랜치, 태그가 없습니다" ), Wait ); QVERIFY( !canOpen( *Dialog ) );
        QCOMPARE( trouble( *Dialog )[ 1 ], QStringLiteral( "원격에만 있을 수 있습니다. 가장 비슷한 태그는 v1.4.0입니다." ) ); QCOMPARE( trouble( *Dialog ).value( 2 ), QStringLiteral( "v1.4.0 고르기(&V)" ) );
        captureBoth( *Dialog, "error-missing" );
        Dialog->findChild<QWidget*>( "hc.git.openCommit.problem" )->findChild<QPushButton*>()->click(); QVERIFY( confirmed( *Dialog, photo_[ "1b7c3d8" ] ) );

        const auto Blob = RunGit( photo_.path_, { "rev-parse", QString::fromLatin1( photo_[ "7f2b9ae" ] ) + ":src/decoder/heicDecoder.cpp" } ).trimmed();
        type( *Dialog, ShortId( Blob ) ); QTRY_VERIFY_WITH_TIMEOUT( troubled( *Dialog ) && trouble( *Dialog )[ 0 ].contains( QStringLiteral( "커밋이 아니라 파일 내용입니다" ) ), Wait ); QVERIFY( !canOpen( *Dialog ) );
        QCOMPARE( trouble( *Dialog )[ 1 ], QStringLiteral( "이 내용을 담은 커밋을 이력에서 찾아 여세요." ) );
        captureBoth( *Dialog, "error-content" );
        QCOMPARE( trouble( *Dialog ).value( 2 ), QStringLiteral( "이 내용이 들어간 커밋 찾기(&L)" ) );
        for( auto* Button : Dialog->findChild<QWidget*>( "hc.git.openCommit.problem" )->findChildren<QPushButton*>() ) if( Button->isVisible() ) { Button->click(); break; }
        QTRY_COMPARE_WITH_TIMEOUT( subjects( *modelOf( *Dialog, "hc.git.openCommit.history" ) ), QStringList{ QStringLiteral( "HEIC 디코더를 추가한다" ) }, Wait );

        QVERIFY( child<QLineEdit>( *Dialog, "hc.git.openCommit.find" )->placeholderText().startsWith( ShortId( Blob ) ) );

        // ⑤ 그 커밋에 없는 하위 폴더. 고르기 전에는 열지 않는다. 다시 적으면 내용으로 좁힌 목록도 풀린다.
        type( *Dialog, "v1.3.2" ); QVERIFY( confirmed( *Dialog, photo_[ "2f7ac98" ] ) );
        QTRY_VERIFY_WITH_TIMEOUT( modelOf( *Dialog, "hc.git.openCommit.history" )->Count() > 100, Wait ); child<QPushButton>( *Dialog, "hc.git.openCommit.opposite" )->click();
        QTRY_VERIFY_WITH_TIMEOUT( troubled( *Dialog ) && trouble( *Dialog )[ 0 ] == QStringLiteral( "v1.3.2에는 src\\decoder 폴더가 없습니다" ), Wait );
        QCOMPARE( trouble( *Dialog ).mid( 1 ), ( QStringList{ QStringLiteral( "가장 가까운 상위 폴더인 src를 엽니다." ), QStringLiteral( "src 열기(&O)" ), QStringLiteral( "맨 위 폴더 열기(&R)" ) } ) );
        QVERIFY( Chosen.isEmpty() ); QVERIFY( !canOpen( *Dialog ) );
        captureBoth( *Dialog, "error-folder" );
        QTest::keyClick( Dialog->focusWidget(), Qt::Key_Return ); QTRY_COMPARE( Chosen.size(), 1 );
        QCOMPARE( Chosen[ 0 ].at_.path_, "src" ); QCOMPARE( Chosen[ 0 ].at_.commit_, photo_[ "2f7ac98" ] ); QCOMPARE( Chosen[ 0 ].label_, "v1.3.2" ); QVERIFY( !Chosen[ 0 ].newTab_ );
    }

    // Git이 없으면 준비 화면이 같은 자리에 뜨고, 준비되면 스스로 채운다. 저장소가 아니면 이유를 보이고 다시 읽을 수 있다.
    void waitsForGit()
    {
        // 설치된 Git은 레지스트리로도 찾으므로 이 PC에서 없는 것처럼 만들 수 없다. 화면이 받는 오류를 그대로 넣는다.
        struct Exposed : HistoryPage { using HistoryPage::HistoryPage; using PageBase::explain; };
        Exposed Page( photo_.path_, nullptr ); Page.resize( 946, 750 ); Page.show(); QVERIFY( ready( Page ) );
        hc::storage::Error Missing; Missing.category_ = hc::storage::ErrorCategory::NotFound; Missing.code_ = code::ProgramMissing;
        Page.explain( Missing );
        auto* Setup = Page.findChild<SetupPage*>(); QVERIFY( Setup && Setup->isVisible() ); QVERIFY( !Page.CanExecute( "hc.git.openCommit" ) ); QVERIFY( Page.StatusLeft().isEmpty() );
        emit Setup->sigReady(); QTRY_VERIFY_WITH_TIMEOUT( !Setup->isVisible() && Page.CanExecute( "hc.git.openCommit" ), Wait );

        const auto Plain = folder( "plain" ); QDir().mkpath( Plain );
        auto Other = history( Plain ); auto* Why = Other->findChild<Notice*>( "hc.git.page.notice" );
        QTRY_VERIFY_WITH_TIMEOUT( Why->isVisible() && Why->findChild<QPushButton*>(), Wait ); qInfo().noquote() << "저장소 아님:" << Why->Title() << Why->Detail();
        RunGit( Plain, { "init", "-q" } ); hc::test::Commit( Plain, "first", 0 );
        Why->findChild<QPushButton*>()->click(); QVERIFY( ready( *Other ) ); QVERIFY( !Why->isVisible() );
    }

    void closingCancels()
    {
        makeBig();
        for( int Round = 0; Round < 4; ++Round ) {
            { auto Page = history( big_ ); QTest::qWait( 60 * Round + 30 ); }
            { OpenCommitRequest Request; Request.path_ = big_; auto Dialog = dialog( Request ); QTest::qWait( 60 * Round + 30 ); Dialog->reject(); }
        }
        QTRY_COMPARE_WITH_TIMEOUT( childProcesses(), 0, 3000 );
        const auto Started = StartedProcessCount(); QTest::qWait( 500 ); QCOMPARE( StartedProcessCount(), Started );
    }

    // ---- 큰 저장소
    void makeBig()
    {
        if( !big_.isEmpty() ) return;
        big_ = folder( "big" );
        hc::test::Importer In; const auto Start = At( "2020-01-01 00:00" ); const QStringList People{ QStringLiteral( "김하늘" ), QStringLiteral( "박지우" ), QStringLiteral( "이도윤" ) };
        int Main = In.Commit( "refs/heads/main", "root", People[ 0 ], Start, {}, { { "log.txt", "0" } } ), Count = 1; QList<int> Side;
        while( Count < 50000 ) {
            const auto When = Start.addSecs( 1800LL * Count );
            const auto Title = QStringLiteral( "작업 %1을 정리한다" ).arg( Count );
            if( Count % 7 == 3 ) { Side.append( In.Commit( "refs/heads/side", Title, People[ 1 ], When, { Main }, { { "side.txt", QByteArray::number( Count ) } } ) ); ++Count; }
            else if( Count % 23 == 11 && Side.size() >= 2 ) { Main = In.Commit( "refs/heads/main", Title, People[ 2 ], When, QList<int>{ Main } + Side, { { "log.txt", QByteArray::number( Count ) } } ); Side.clear(); ++Count; }
            else { Main = In.Commit( "refs/heads/main", Title, People[ Count % 3 ], When, { Main }, { { "log.txt", QByteArray::number( Count ) } } ); ++Count; }
        }
        In.Write( big_ );
    }

    void bigRepository()
    {
        makeBig();
        QElapsedTimer Clock; Clock.start();
        auto Page = history( big_ );
        auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Model = modelOf( *Page, "hc.git.history.commits" );
        QVERIFY( QTest::qWaitFor( [&] { return Model->Count() > 0; }, Wait ) ); const auto First = Clock.elapsed(); const int FirstCount = Model->Count();
        QVERIFY( ready( *Page ) ); const auto Loaded = Clock.elapsed(); const int LoadedCount = Model->Count();
        // 한 화면씩 내려가며 실제로 그린 시간을 잰다.
        QList<double> Times; QElapsedTimer Paint; QImage Canvas( List->viewport()->size(), QImage::Format_ARGB32_Premultiplied );
        const auto scroll = [&]( const int Step ) {
            Times.clear();
            for( int Turn = 0; Turn < 300; ++Turn ) {
                Paint.start();
                List->verticalScrollBar()->setValue( ( List->verticalScrollBar()->value() + Step ) % qMax( 1, List->verticalScrollBar()->maximum() ) );
                List->viewport()->render( &Canvas ); Times.append( double( Paint.nsecsElapsed() ) / 1e6 );
            }
            std::ranges::sort( Times ); return std::array{ Times[ 150 ], Times[ 284 ], Times.last() };
        };
        const auto Line = scroll( 3 ), Leap = scroll( 53 );
        // 끝까지 내려가면 나머지를 이어 읽는다.
        Clock.restart(); int Turns = 0;
        while( !Model->Complete() && Clock.elapsed() < 60000 ) { List->verticalScrollBar()->setValue( List->verticalScrollBar()->maximum() ); QTest::qWait( 20 ); ++Turns; }
        // 마지막 병합 뒤의 곁가지는 끝의 것만 브랜치가 가리킨다. 그래서 git이 세는 수와 견준다.
        const auto Rest = Clock.elapsed(); QCOMPARE( Model->Count(), RunGit( big_, { "rev-list", "--count", "--all" } ).trimmed().toInt() ); QVERIFY( Model->Count() > 49900 ); QCOMPARE( subjects( *Model ).last(), "root" );
        qInfo().noquote() << QStringLiteral( "[5만 커밋] 첫 줄 %1 ms(%2줄) · %3줄까지 %4 ms · 나머지 %5 ms · 세 줄 스크롤 그리기 가운데값 %6 · 95%% %7 · 최대 %8 ms · 53줄 건너뛰기 %9 · %10 · %11 ms" ).arg( First ).arg( FirstCount ).arg( LoadedCount ).arg( Loaded ).arg( Rest )
            .arg( Line[ 0 ], 0, 'f', 2 ).arg( Line[ 1 ], 0, 'f', 2 ).arg( Line[ 2 ], 0, 'f', 2 ).arg( Leap[ 0 ], 0, 'f', 2 ).arg( Leap[ 1 ], 0, 'f', 2 ).arg( Leap[ 2 ], 0, 'f', 2 );
        QVERIFY2( Line[ 1 ] < 16, "스크롤 한 번을 한 화면 갱신 시간 안에 그려야 한다" );
        OpenCommitRequest Request; Request.path_ = big_; Clock.restart();
        auto Dialog = dialog( Request ); QVERIFY( QTest::qWaitFor( [&] { return child<RowList>( *Dialog, "hc.git.openCommit.history" )->model()->rowCount() > 0; }, Wait ) );
        qInfo().noquote() << QStringLiteral( "[5만 커밋] 커밋 열기 창의 첫 줄 %1 ms" ).arg( Clock.elapsed() );
    }

    // ---- 차이 보기
    void differences()
    {
        const auto Path = folder( "diff" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q" } );
        const auto file = [&]( const char* Name ) { return Path + '/' + Name; };
        QStringEncoder Korean( "windows-949" ); const auto cp949 = [&]( const QString& Text ) { return QByteArray( Korean( Text ) ); };
        const QByteArray Big = QByteArray( "0123456789abcde\n" ).repeated( 5 * 65536 + 1 );
        QImage Picture( 40, 30, QImage::Format_RGB32 ); Picture.fill( Qt::red ); QByteArray Png; { QBuffer Out( &Png ); Out.open( QIODevice::WriteOnly ); Picture.save( &Out, "PNG" ); }
        WriteFile( file( "text.cpp" ), "int a = 1;\nint b = 2;\nint c = 3;\n" ); WriteFile( file( "ending.txt" ), "one\r\ntwo\r\n" ); WriteFile( file( "korean.txt" ), cp949( QStringLiteral( "안녕하세요. 이 파일은 오래된 인코딩입니다.\n둘째 줄\n" ) ) );
        WriteFile( file( "data.bin" ), QByteArray( "\0\1\2\3", 4 ).repeated( 100 ) ); WriteFile( file( "big.txt" ), Big ); WriteFile( file( "photo.png" ), Png ); WriteFile( file( "gone.txt" ), "bye\n" );
        WriteFile( file( "lfs.psd" ), "version https://git-lfs.github.com/spec/v1\noid sha256:4d7a214614ab2935c943f9e0ff69d22eadbb8f32b1258daaa5e2ca24d17e2393\nsize 149422080\n" );
        const auto Old = hc::test::Commit( Path, "old", 0 );
        WriteFile( file( "text.cpp" ), "int a = 1;\nint b = 20;\nint c = 3;\nint d = 4;\n" ); WriteFile( file( "ending.txt" ), "one\ntwo\n" ); WriteFile( file( "korean.txt" ), cp949( QStringLiteral( "안녕하세요. 이 파일은 오래된 인코딩입니다.\n셋째 줄\n" ) ) );
        WriteFile( file( "data.bin" ), QByteArray( "\0\1\2\4", 4 ).repeated( 100 ) ); WriteFile( file( "big.txt" ), Big + "x\n" ); WriteFile( file( "photo.png" ), Png + "x" ); QFile::remove( file( "gone.txt" ) ); WriteFile( file( "fresh.txt" ), "hi\n" );
        const auto New = hc::test::Commit( Path, "new", 1 );
        const auto Opened = Repository::Open( Path, Settings(), MakeContext( {} ) ); QVERIFY( Opened.HasValue() ); const auto Id = Opened.Value()->Info().id_;
        std::unique_ptr<DiffView> View( MakeDiffView() ); View->resize( 946, 600 ); View->show();
        auto* Canvas = View->findChild<DiffCanvas*>(); auto* Why = View->findChild<Notice*>( "hc.git.diff.notice" ); QVERIFY( Canvas && Why );
        const auto show = [&]( const RepoPath& File, const bool HasOld = true, const bool HasNew = true ) {
            DiffRequest Request; Request.repository_ = Id;
            if( HasOld ) Request.old_ = { DiffSide::Kind::Commit, Old, File, ShortId( Old ) };
            if( HasNew ) Request.new_ = { DiffSide::Kind::Commit, New, File, ShortId( New ) };
            QSignalSpy Changed( View.get(), &DiffView::sigChanged ); View->Show( Request ); return Changed.wait( Wait );
        };
        QVERIFY2( View->minimumSizeHint().width() <= 240, qPrintable( QString::number( View->minimumSizeHint().width() ) ) );
        QVERIFY( show( "text.cpp" ) ); QTRY_VERIFY_WITH_TIMEOUT( Canvas->isVisible(), Wait ); QCOMPARE( Canvas->Changes(), 2 ); QCOMPARE( View->Title(), QStringLiteral( "text.cpp 차이" ) );
        for( const auto Mode : { DiffView::Mode::Unified, DiffView::Mode::Content, DiffView::Mode::SideBySide } ) {
            View->SetMode( Mode ); QTRY_COMPARE_WITH_TIMEOUT( Canvas->Mode(), Mode, Wait ); QVERIFY( Canvas->isVisible() );
            if( Mode != DiffView::Mode::Content ) QCOMPARE( Canvas->Changes(), 2 );
        }
        const auto told = [&]( const QString& Text ) { return QTest::qWaitFor( [&] { return Why->isVisible() && ( Why->Title() + '\n' + Why->Detail() ).contains( Text ); }, Wait ); };
        QVERIFY( show( "ending.txt" ) ); QTRY_VERIFY_WITH_TIMEOUT( View->StatusRight().contains( QStringLiteral( "줄 끝" ) ), Wait ); qInfo().noquote() << "줄 끝:" << View->StatusRight() << Why->Title();
        QVERIFY( show( "korean.txt" ) ); QTRY_VERIFY_WITH_TIMEOUT( Canvas->isVisible() && Canvas->Changes() == 1, Wait ); capture( *View, "diff-korean" );
        show( "data.bin" ); QVERIFY2( told( QStringLiteral( "400" ) ), qPrintable( Why->Title() + Why->Detail() ) ); qInfo().noquote() << "바이너리:" << Why->Title() << Why->Detail(); capture( *View, "diff-binary" );
        show( "big.txt" ); QVERIFY( told( QStringLiteral( "5.00 MB" ) ) ); qInfo().noquote() << "큰 파일:" << Why->Title() << Why->Detail();
        show( "photo.png" ); QVERIFY( told( QStringLiteral( "40" ) ) ); qInfo().noquote() << "이미지:" << Why->Title() << Why->Detail();
        show( "lfs.psd" ); QVERIFY( told( QStringLiteral( "주소만" ) ) ); qInfo().noquote() << "LFS:" << Why->Title() << Why->Detail(); captureBoth( *View, "diff-lfs" );
        show( "gone.txt", true, false ); QTRY_VERIFY_WITH_TIMEOUT( Canvas->isVisible(), Wait ); capture( *View, "diff-deleted" ); show( "fresh.txt", false, true ); QTRY_VERIFY_WITH_TIMEOUT( Canvas->isVisible(), Wait );
        // 작업 파일은 다른 프로그램이 쓰는 중이어도 읽고, 읽는 동안 이름을 바꾸거나 지울 수 있다.
        QFile Held( file( "text.cpp" ) ); QVERIFY( Held.open( QIODevice::ReadWrite ) );
        View->Show( { Id, { DiffSide::Kind::Commit, Old, "text.cpp", "old" }, { DiffSide::Kind::WorkFile, {}, "text.cpp", QStringLiteral( "현재" ) } } ); QTRY_VERIFY_WITH_TIMEOUT( Canvas->isVisible() && Canvas->Changes() == 2, Wait );
        // 이어서 여러 번 부르면 마지막 것만 남는다.
        for( const auto* Name : { "big.txt", "data.bin", "korean.txt", "photo.png", "text.cpp" } ) View->Show( { Id, { DiffSide::Kind::Commit, Old, Name, "old" }, { DiffSide::Kind::Commit, New, Name, "new" } } );
        QTRY_COMPARE_WITH_TIMEOUT( View->Title(), QStringLiteral( "text.cpp 차이" ), Wait ); QTRY_VERIFY_WITH_TIMEOUT( Canvas->isVisible() && Canvas->Changes() == 2, Wait ); QTest::qWait( 400 ); QCOMPARE( Canvas->Changes(), 2 ); QVERIFY( Canvas->isVisible() );
    }

    // ---- 고른 것과 답( 검토 1 · 2 · 5 · 9 · 14 )
    // 같은 이름의 두 후보 사이를 옮기는 동안 앞 후보가 열리면 안 된다.
    void candidatesNeverCross()
    {
        const auto Path = folder( "twins" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q", "-b", "main" } );
        WriteFile( Path + "/src/one.txt", "1\n" ); const auto First = hc::test::Commit( Path, QStringLiteral( "브랜치 쪽" ), 0 ); RunGit( Path, { "branch", "release" } );
        WriteFile( Path + "/src/one.txt", "2\n" ); const auto Second = hc::test::Commit( Path, QStringLiteral( "태그 쪽" ), 1 ); RunGit( Path, { "tag", "release" } );
        hc::test::Commit( Path, QStringLiteral( "지금" ), 2 );
        const auto start = [&]( QList<OpenCommitChoice>& Chosen ) {
            OpenCommitRequest Request; Request.path_ = Path + "/src"; auto Dialog = dialog( Request, &Chosen );
            type( *Dialog, "release" ); return troubled( *Dialog ) ? std::move( Dialog ) : nullptr;
        };
        const auto rowOf = []( RowList& List, const QString& Kind ) { for( int Row = 0; Row < List.model()->rowCount(); ++Row ) if( List.model()->index( Row, 0 ).data().toString() == Kind ) return Row; return -1; };
        const auto Branch = QStringLiteral( "브랜치" ), Tag = QStringLiteral( "태그" );
        {
            QList<OpenCommitChoice> Chosen; auto Dialog = start( Chosen ); QVERIFY( Dialog );
            auto* Choices = child<RowList>( *Dialog, "hc.git.openCommit.choices" ); auto* State = child<QWidget>( *Dialog, "hc.git.openCommit.state" );
            Choices->SelectRow( rowOf( *Choices, Branch ) ); QVERIFY( confirmed( *Dialog, First ) ); QVERIFY( canOpen( *Dialog ) );
            // 옮기는 순간 앞의 확인 · 요약 · 단추가 사라진다.
            Choices->SelectRow( rowOf( *Choices, Tag ) );
            QVERIFY( !canOpen( *Dialog ) ); QVERIFY( !State->isVisible() ); for( auto* Label : child<QWidget>( *Dialog, "hc.git.openCommit.summary" )->findChildren<fm::ui::Label*>() ) QVERIFY( Label->text().isEmpty() );
            Choices->setFocus(); QTest::keyClick( Choices, Qt::Key_Return );
            QTRY_COMPARE_WITH_TIMEOUT( Chosen.size(), 1, Wait );
            QCOMPARE( Chosen[ 0 ].at_.commit_, Second ); QCOMPARE( Chosen[ 0 ].ref_, "refs/tags/release" ); QCOMPARE( Chosen[ 0 ].at_.path_, "src" );
        }
        {
            // 하위 폴더를 확인하는 동안 다른 후보를 고르면 앞의 열기는 없던 일이 된다.
            QList<OpenCommitChoice> Chosen; auto Dialog = start( Chosen ); QVERIFY( Dialog ); auto* Choices = child<RowList>( *Dialog, "hc.git.openCommit.choices" );
            Choices->SelectRow( rowOf( *Choices, Branch ) ); QVERIFY( confirmed( *Dialog, First ) );
            child<QPushButton>( *Dialog, "hc.git.openCommit.opposite" )->click(); QVERIFY( Chosen.isEmpty() );
            Choices->SelectRow( rowOf( *Choices, Tag ) ); QVERIFY( confirmed( *Dialog, Second ) ); QTest::qWait( 500 );
            QVERIFY( Chosen.isEmpty() ); QVERIFY( Dialog->isVisible() );
        }
        {
            // 고른 후보를 읽지 못하면 이유를 알리고 열지 않는다. 다른 후보는 여전히 고를 수 있다.
            QList<OpenCommitChoice> Chosen; auto Dialog = start( Chosen ); QVERIFY( Dialog ); auto* Choices = child<RowList>( *Dialog, "hc.git.openCommit.choices" );
            Choices->SelectRow( rowOf( *Choices, Branch ) ); QVERIFY( confirmed( *Dialog, First ) );
            const auto Object = Path + "/.git/objects/" + QString::fromLatin1( Second.first( 2 ) ) + '/' + QString::fromLatin1( Second.mid( 2 ) );
            QFile( Object ).setPermissions( QFile::ReadOwner | QFile::WriteOwner ); QVERIFY( QFile::rename( Object, Object + ".away" ) );
            Choices->SelectRow( rowOf( *Choices, Tag ) );
            QTRY_VERIFY_WITH_TIMEOUT( trouble( *Dialog )[ 0 ] != QStringLiteral( "이름이 release인 브랜치와 태그가 모두 있습니다" ), Wait );
            QVERIFY( !canOpen( *Dialog ) ); QVERIFY( Choices->isVisible() ); QTest::keyClick( Choices, Qt::Key_Return ); QTest::qWait( 200 ); QVERIFY( Chosen.isEmpty() );
            QVERIFY( QFile::rename( Object + ".away", Object ) );
        }
    }

    // 커밋을 왕복하거나 병합의 부모를 바꾸어도 아래 목록과 명령은 지금 고른 것의 것이다.
    void answersMatchTheChoice()
    {
        auto Page = history( photo_.path_ ); QVERIFY( settled( *Page ) );
        auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Model = modelOf( *Page, "hc.git.history.commits" ); auto* Files = child<RowList>( *Page, "hc.git.history.files" ); auto* Changes = static_cast<ChangeModel*>( Files->model() );
        const auto shows = [&]( const QByteArray& Commit ) { const auto Now = Page->CurrentDiff(); return Now && ( Now->new_.commit_.isEmpty() ? Now->old_.commit_ : Now->new_.commit_ ) == Commit; };
        const auto idle = [&] { return !Page->CurrentDiff() && !Changes->rowCount() && !Page->CanExecute( "hc.viewer.quick" ) && !Page->CanExecute( "hc.viewer.open" ) && !Page->CanExecute( "hc.file.copy" ) && !Page->CanExecute( "hc.file.compare" ); };
        const int A = 1, B = Model->Find( photo_[ "e07a3c5" ] );
        List->SelectRow( A ); QTRY_VERIFY_WITH_TIMEOUT( shows( Model->At( A ).log_.commit_.id_ ), Wait ); const auto Expected = names( *Changes );
        for( const int Pause : { 0, 30, 60, 62, 65, 70, 80 } ) {
            List->SelectRow( B ); QVERIFY( idle() ); QTest::qWait( Pause );
            List->SelectRow( A ); QTRY_VERIFY_WITH_TIMEOUT( shows( Model->At( A ).log_.commit_.id_ ), Wait ); QCOMPARE( names( *Changes ), Expected );
            QTest::qWait( 80 ); QVERIFY( shows( Model->At( A ).log_.commit_.id_ ) ); QCOMPARE( names( *Changes ), Expected );
        }
        // 부모를 바꾸는 순간 앞 부모의 파일로는 아무것도 할 수 없다.
        List->SelectRow( B ); QTRY_VERIFY_WITH_TIMEOUT( shows( photo_[ "e07a3c5" ] ), Wait ); const auto Merged = names( *Changes );
        fm::ui::SegmentedControl* Parents = nullptr; for( auto* Item : Page->findChildren<fm::ui::SegmentedControl*>() ) if( Item->isVisible() && Item->items().first().startsWith( QStringLiteral( "부모" ) ) ) Parents = Item; QVERIFY( Parents );
        Parents->button( 1 )->click(); QVERIFY( idle() );
        QTRY_COMPARE_WITH_TIMEOUT( names( *Changes ), QStringList{ "docs/log.txt" }, Wait ); QCOMPARE( Page->CurrentDiff()->old_.commit_, photo_[ "7f2b9ae" ] );
        // 둘째 부모를 고른 채 다른 커밋을 잠깐 거쳐 돌아오면 다시 첫 부모이고, 목록도 첫 부모의 것이다.
        List->SelectRow( A ); QTest::qWait( 65 ); List->SelectRow( B ); QCOMPARE( Parents->currentIndex(), 0 );
        QTRY_VERIFY_WITH_TIMEOUT( shows( photo_[ "e07a3c5" ] ), Wait ); QCOMPARE( names( *Changes ), Merged );
        // 첫 파일은 첫 부모에 없던 파일이다. 둘째 부모를 기준으로 삼았다면 앞쪽이 있었다.
        QCOMPARE( Page->CurrentDiff()->old_.kind_, DiffSide::Kind::None ); QCOMPARE( Changes->At( 0 ).kind_, ChangeKind::Added );
        // 찾은 것이 없으면 늦게 온 파일도 나타나지 않는다.
        List->SelectRow( A ); QTest::qWait( 65 ); child<QLineEdit>( *Page, "hc.git.history.find" )->setText( QStringLiteral( "없는 말" ) );
        QTRY_VERIFY_WITH_TIMEOUT( child<Notice>( *Page, "hc.git.history.empty" )->isVisible(), Wait ); QVERIFY( idle() ); QTest::qWait( 500 ); QVERIFY( idle() );
    }

    // 읽지 못했으면 앞의 자료를 지우거나, 남기려면 앞의 것임을 알린다.
    void failuresAreTold()
    {
        const auto Path = folder( "broken" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q", "-b", "main" } );
        for( int Index = 0; Index < 6; ++Index ) { WriteFile( Path + "/one.txt", QByteArray::number( Index ) + "\n" ); hc::test::Commit( Path, QStringLiteral( "커밋 %1" ).arg( Index ), Index ); }
        // HEAD 가 없으면 git은 저장소로 보지 않는다. 이미 연 화면의 다음 조회가 실패한다.
        const auto Head = Path + "/.git/HEAD"; const auto cut = [&] { return QTest::qWaitFor( [&] { return QFile::rename( Head, Head + ".away" ); }, 5000 ); }; const auto mend = [&] { return QTest::qWaitFor( [&] { return QFile::rename( Head + ".away", Head ); }, 5000 ); };
        {
            auto Page = history( Path ); QVERIFY( settled( *Page ) );
            auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Model = modelOf( *Page, "hc.git.history.commits" ); auto* Told = child<StaleStrip>( *Page, "hc.git.history.stale" ); auto* Why = child<Notice>( *Page, "hc.git.history.empty" );
            List->SelectRow( 2 ); QVERIFY( Told->Text().isEmpty() );
            QVERIFY( cut() ); Page->Refresh();
            QTRY_VERIFY_WITH_TIMEOUT( Told->Text().startsWith( QStringLiteral( "새로 읽지 못해 앞서 읽은 이력을 보입니다" ) ), Wait );
            QCOMPARE( Model->Count(), 6 ); QCOMPARE( List->CurrentRow(), 2 ); QVERIFY( List->isVisible() );
            // 조건이 다른 조회가 실패하면 앞 조건의 커밋은 남지 않는다.
            QSignalSpy Changed( Page.get(), &Page::sigSelectionChanged ); child<QLineEdit>( *Page, "hc.git.history.find" )->setText( QStringLiteral( "커밋 3" ) );
            QTRY_VERIFY_WITH_TIMEOUT( Why->isVisible(), Wait ); QCOMPARE( Model->Count(), 0 ); QVERIFY( !Page->CurrentDiff() ); QVERIFY( !Page->CanExecute( "hc.git.openCommit" ) ); QVERIFY( !Changed.isEmpty() );
            QVERIFY( Why->Title() != QStringLiteral( "찾은 커밋이 없습니다" ) );
            QVERIFY( mend() ); for( auto* Button : Why->findChildren<QPushButton*>() ) if( !Button->isHidden() ) { Button->click(); break; }
            QTRY_COMPARE_WITH_TIMEOUT( subjects( *Model ), QStringList{ QStringLiteral( "커밋 3" ) }, Wait ); QVERIFY( Told->Text().isEmpty() );
        }
        {
            const auto Id = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info().id_;
            FileHistoryPage Page( Id, {}, "one.txt", nullptr ); Page.resize( 948, 760 ); Page.show();
            auto* Model = static_cast<CommitModel*>( child<RowList>( Page, "hc.git.fileHistory.versions" )->model() ); auto* Canvas = Page.findChild<DiffCanvas*>();
            QTRY_VERIFY_WITH_TIMEOUT( Model->Count() == 6 && Canvas->Rows() > 0, Wait );
            QVERIFY( cut() ); Page.Refresh(); QTRY_VERIFY_WITH_TIMEOUT( child<StaleStrip>( Page, "hc.git.fileHistory.stale" )->Text().startsWith( QStringLiteral( "새로 읽지 못해" ) ), Wait ); QCOMPARE( Model->Count(), 6 );
            QVERIFY( mend() ); Page.Refresh(); QTRY_VERIFY_WITH_TIMEOUT( child<StaleStrip>( Page, "hc.git.fileHistory.stale" )->Text().isEmpty() && Canvas->Rows() > 0, Wait );
            // 이 브랜치에 없는 파일로 바꾸면 목록과 함께 아래 차이도 빈다.
            auto State = Page.CaptureState(); State[ "path" ] = "none.txt"; State.remove( "commit" ); Page.RestoreState( State ); QSignalSpy Changed( &Page, &Page::sigSelectionChanged ); Page.Refresh();
            QTRY_COMPARE_WITH_TIMEOUT( Model->Count(), 0, Wait ); QCOMPARE( Canvas->Rows(), 0 ); QVERIFY( !Page.CurrentDiff() ); QVERIFY( !Changed.isEmpty() );
        }
        {
            OpenCommitRequest Request; Request.path_ = Path; auto Dialog = dialog( Request ); auto* Model = modelOf( *Dialog, "hc.git.openCommit.history" ); auto* Nothing = child<Notice>( *Dialog, "hc.git.openCommit.nothing" );
            QTRY_VERIFY_WITH_TIMEOUT( Model->Count() == 6 && !Model->Loading(), Wait );
            QVERIFY( cut() ); child<QLineEdit>( *Dialog, "hc.git.openCommit.find" )->setText( QStringLiteral( "커밋 4" ) );
            QTRY_VERIFY_WITH_TIMEOUT( Nothing->isVisible() && !Model->Loading() && Model->Failure(), Wait ); QCOMPARE( Model->Count(), 0 ); QVERIFY( Nothing->Title() != QStringLiteral( "찾은 것이 없습니다" ) );
            QVERIFY( mend() ); for( auto* Button : Nothing->findChildren<QPushButton*>() ) if( !Button->isHidden() ) { Button->click(); break; }
            QTRY_COMPARE_WITH_TIMEOUT( subjects( *Model ), QStringList{ QStringLiteral( "커밋 4" ) }, Wait );
        }
    }

    // 일반 폴더에서 부르면 저장소를 연 뒤에 하위 폴더를 안다.
    void plainFolderFindsItsPlace()
    {
        const auto Path = folder( "Place" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q", "-b", "main" } );
        WriteFile( Path + QStringLiteral( "/src/Decoder/one.txt" ), "1\n" ); WriteFile( Path + QStringLiteral( "/사진 모음/둘.txt" ), "2\n" ); hc::test::Commit( Path, "first", 0 );
        RunGit( folder_.path(), { "clone", "-q", "--bare", Path, folder( "place.git" ) } );
        const auto offered = [&]( const QString& From, QList<OpenCommitChoice>* Chosen = nullptr ) {
            OpenCommitRequest Request; Request.path_ = From; auto Dialog = dialog( Request, Chosen ); auto* State = child<QWidget>( *Dialog, "hc.git.openCommit.state" );
            if( !QTest::qWaitFor( [&] { return State->isVisible(); }, Wait ) ) return QStringLiteral( "?" );
            auto* Follow = child<QCheckBox>( *Dialog, "hc.git.openCommit.follow" ); auto* Text = child<fm::ui::Label>( *Dialog, "hc.git.openCommit.folder" );
            const auto Shown = Follow->isVisible() ? Text->text() : QString();
            if( Chosen ) { QTest::keyClick( Dialog->focusWidget(), Qt::Key_Return ); if( !QTest::qWaitFor( [&] { return !Chosen->isEmpty(); }, Wait ) ) return QStringLiteral( "??" ); }
            return Shown;
        };
        QList<OpenCommitChoice> Chosen;
        QCOMPARE( offered( Path + "/src/Decoder", &Chosen ), QStringLiteral( "src\\Decoder" ) ); QCOMPARE( Chosen[ 0 ].at_.path_, "src/Decoder" );
        Chosen.clear(); QCOMPARE( offered( QDir::toNativeSeparators( Path + "/SRC/decoder/" ), &Chosen ), QStringLiteral( "src\\Decoder" ) ); QCOMPARE( Chosen[ 0 ].at_.path_, "src/Decoder" );
        QCOMPARE( offered( Path + QStringLiteral( "/사진 모음" ) ), QStringLiteral( "사진 모음" ) );
        QCOMPARE( offered( Path ), QString() ); QCOMPARE( offered( folder( "place.git" ) ), QString() );
        QCOMPARE( FolderInside( Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info(), Path + "/.git/refs" ), RepoPath() );
        QCOMPARE( FolderInside( Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info(), folder( "Placement" ) ), RepoPath() );
    }

    // 새 파일을 읽는 동안에는 앞 파일의 글 · 단추로 아무것도 할 수 없다.
    void diffForgetsAtOnce()
    {
        const auto Path = folder( "forget" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q" } );
        WriteFile( Path + "/a.txt", "one\ntwo\n" ); WriteFile( Path + "/b.txt", "x\n" ); WriteFile( Path + "/p.bin", "version https://git-lfs.github.com/spec/v1\noid sha256:4d7a214614ab2935c943f9e0ff69d22eadbb8f32b1258daaa5e2ca24d17e2393\nsize 100\n" );
        const auto Old = hc::test::Commit( Path, "old", 0 );
        WriteFile( Path + "/a.txt", "one\nTWO\n" ); WriteFile( Path + "/b.txt", "x\ny\nz\nw\n" ); const auto New = hc::test::Commit( Path, "new", 1 );
        const auto Id = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info().id_;
        std::unique_ptr<DiffView> View( MakeDiffView() ); View->resize( 946, 600 ); View->show();
        auto* Canvas = View->findChild<DiffCanvas*>(); auto* Why = View->findChild<Notice*>( "hc.git.diff.notice" ); auto* Compare = child<QPushButton>( *View, "hc.git.diff.compare" ); auto* Next = child<QPushButton>( *View, "hc.git.diff.next" );
        const auto request = [&]( const char* Name ) { return DiffRequest{ Id, { DiffSide::Kind::Commit, Old, Name, "old" }, { DiffSide::Kind::Commit, New, Name, "new" } }; };
        QSignalSpy Sent( View.get(), &DiffView::sigCompare );
        View->Show( request( "a.txt" ) ); QTRY_VERIFY_WITH_TIMEOUT( Canvas->Rows() > 0, Wait ); QVERIFY( Compare->isEnabled() ); Canvas->SelectAll(); QVERIFY( !Canvas->SelectedText().isEmpty() );
        View->Show( request( "b.txt" ) );
        QCOMPARE( Canvas->Rows(), 0 ); QVERIFY( Canvas->SelectedText().isEmpty() ); QVERIFY( !Compare->isEnabled() ); QVERIFY( !Next->isEnabled() ); Compare->click(); QVERIFY( Sent.isEmpty() ); QCOMPARE( View->Title(), QStringLiteral( "b.txt 차이" ) );
        QTRY_COMPARE_WITH_TIMEOUT( Canvas->Rows(), 4, Wait ); Compare->click(); QCOMPARE( Sent.size(), 1 ); QCOMPARE( Sent[ 0 ][ 0 ].value<DiffRequest>(), request( "b.txt" ) );
        // 앞 파일의 LFS 주소 보기 단추가 다음 파일을 바꾸지 못한다.
        View->Show( request( "p.bin" ) ); QTRY_VERIFY_WITH_TIMEOUT( Why->isVisible() && Why->findChild<QPushButton*>(), Wait ); QPointer<QPushButton> Raw = Why->findChild<QPushButton*>();
        View->Show( request( "a.txt" ) ); QVERIFY( !Raw || !Raw->isVisible() ); if( Raw ) Raw->click(); QTRY_VERIFY_WITH_TIMEOUT( Canvas->isVisible() && Canvas->Rows() == 3, Wait ); QCOMPARE( View->Title(), QStringLiteral( "a.txt 차이" ) );
        View->Show( request( "p.bin" ) ); QTRY_VERIFY_WITH_TIMEOUT( Why->isVisible() && Why->findChild<QPushButton*>() && Why->findChild<QPushButton*>()->isVisible(), Wait );
        View->Clear(); QCOMPARE( Canvas->Rows(), 0 ); QVERIFY( !Why->isVisible() ); QVERIFY( !Compare->isEnabled() ); QCOMPARE( View->Title(), QStringLiteral( "차이" ) ); QTest::qWait( 400 ); QVERIFY( !Why->isVisible() );
    }

    // ---- 그 밖의 검토 결함
    // 3: 비교 기준은 다음 줄이 아니라 그 커밋의 실제 부모다.   4: 지운 버전과 바이트 이름
    void versionsFollowParents()
    {
        const auto Path = folder( "parents" ); QDir().mkpath( Path );
        hc::test::Importer In; const auto Start = At( "2026-03-01 09:00" ); const auto Who = QStringLiteral( "김하늘" ); const QByteArray Raw = QByteArray( "\xFF" ) + ".txt";
        const QByteArray Body = "one\ntwo\nthree\nfour\nfive\nsix\nseven\neight\n";
        const int Base = In.Commit( "refs/heads/main", "base", Who, Start, {}, { { "file.txt", Body }, { Raw, Body + "raw\n" }, { "%FF.txt", "literal\n" } } );
        const int Left = In.Commit( "refs/heads/main", "left", Who, Start.addSecs( 60 ), { Base }, { { "file.txt", Body + "left\n" } } );
        const int Right = In.Commit( "refs/heads/side", "right", Who, Start.addSecs( 120 ), { Base }, { { "file.txt", "right\n" + Body } } );
        const int Merge = In.Commit( "refs/heads/main", "merge", Who, Start.addSecs( 180 ), { Left, Right }, { { "file.txt", "right\n" + Body + "left\n" } } );
        const int Moved = In.Commit( "refs/heads/main", "moved", Who, Start.addSecs( 240 ), { Merge }, { { "new.txt", Body + "raw\n", false, Raw }, { "extra.txt", "extra\n" } } );
        const int Gone = In.Commit( "refs/heads/main", "gone", Who, Start.addSecs( 300 ), { Moved }, { { "file.txt", {}, true }, { "extra.txt", {}, true } } );
        const auto Ids = In.Write( Path ); const auto Id = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info().id_;
        {
            FileHistoryPage Page( Id, {}, "file.txt", nullptr ); Page.resize( 948, 760 ); Page.show();
            auto* List = child<RowList>( Page, "hc.git.fileHistory.versions" ); auto* Model = static_cast<CommitModel*>( List->model() );
            QTRY_VERIFY_WITH_TIMEOUT( Model->Count() >= 4 && !Model->Loading(), Wait );
            const auto select = [&]( const int Mark ) { const int Row = Model->Find( Ids[ Mark ] ); if( Row >= 0 ) List->SelectRow( Row ); return Row >= 0; };
            for( const int Mark : { Left, Right } ) { QVERIFY( select( Mark ) ); QCOMPARE( chosen( Page ).old_.commit_, Ids[ Base ] ); QCOMPARE( chosen( Page ).new_.commit_, Ids[ Mark ] ); }
            // 지운 커밋에는 파일이 없다. 뒤쪽은 비우고, 보기와 복사는 지우기 전의 내용으로 간다.
            QVERIFY( select( Gone ) ); QCOMPARE( chosen( Page ).new_.kind_, DiffSide::Kind::None ); QCOMPARE( chosen( Page ).old_.commit_, Ids[ Moved ] );
            QSignalSpy View( &Page, &Page::sigView ), Copy( &Page, &Page::sigCopy ), Compare( &Page, &Page::sigCompare );
            QVERIFY( Page.Execute( "hc.viewer.open" ) ); QCOMPARE( View[ 0 ][ 1 ].toByteArray(), Ids[ Moved ] ); QCOMPARE( View[ 0 ][ 2 ].toByteArray(), "file.txt" );
            QVERIFY( Page.Execute( "hc.file.copy" ) ); QCOMPARE( Copy[ 0 ][ 1 ].toByteArray(), Ids[ Moved ] );
            QVERIFY( Page.Execute( "hc.file.compare" ) ); QCOMPARE( Compare[ 0 ][ 0 ].value<DiffRequest>().old_.commit_, Ids[ Moved ] );
            QTRY_VERIFY_WITH_TIMEOUT( Page.findChild<DiffCanvas*>()->Rows() > 0, Wait );
        }
        {
            FileHistoryPage Page( Id, {}, "new.txt", nullptr ); Page.resize( 948, 760 ); Page.show();
            auto* List = child<RowList>( Page, "hc.git.fileHistory.versions" ); auto* Model = static_cast<CommitModel*>( List->model() );
            QTRY_VERIFY_WITH_TIMEOUT( Model->Count() == 2 && !Model->Loading(), Wait );
            QCOMPARE( chosen( Page ).old_.path_, Raw ); List->SelectRow( 1 ); QCOMPARE( chosen( Page ).new_.path_, Raw );
            QSignalSpy View( &Page, &Page::sigView ); QVERIFY( Page.Execute( "hc.viewer.open" ) ); QCOMPARE( View[ 0 ][ 2 ].toByteArray(), Raw );
        }
        // 11: 그 내용을 넣은 커밋만 찾는다. 지운 커밋에는 그 내용이 없다.
        const auto Blob = RunGit( Path, { "rev-parse", QString::fromLatin1( Ids[ Moved ] ) + ":extra.txt" } ).trimmed();
        OpenCommitRequest Request; Request.path_ = Path; auto Dialog = dialog( Request ); QVERIFY( confirmed( *Dialog, Ids[ Gone ] ) );
        type( *Dialog, QString::fromLatin1( Blob ) ); QVERIFY( troubled( *Dialog ) );
        for( auto* Button : child<QWidget>( *Dialog, "hc.git.openCommit.problem" )->findChildren<QPushButton*>() ) if( Button->isVisible() ) { Button->click(); break; }
        QTRY_COMPARE_WITH_TIMEOUT( subjects( *modelOf( *Dialog, "hc.git.openCommit.history" ) ), QStringList{ "moved" }, Wait );
    }

    // 8 · 10: 창이 뜨자마자 입력해도 이력을 읽고, 찾기에서도 Return 이 열며, 지나가는 것만으로는 고르지 않는다.
    void dialogKeys()
    {
        QList<OpenCommitChoice> Chosen; OpenCommitRequest Request; Request.path_ = photo_.path_;
        {
            auto Dialog = dialog( Request, &Chosen ); type( *Dialog, "v1.4.0" ); QVERIFY( confirmed( *Dialog, photo_[ "1b7c3d8" ] ) );
            auto* Model = modelOf( *Dialog, "hc.git.openCommit.history" ); QTRY_COMPARE_WITH_TIMEOUT( Model->Count(), 412, Wait );
            // 0건을 찾은 채 다른 목록에서 찾는 말을 지우고 돌아온다.
            auto* Find = child<QLineEdit>( *Dialog, "hc.git.openCommit.find" ); auto* Tabs = child<fm::ui::SegmentedControl>( *Dialog, "hc.git.openCommit.tabs" );
            Find->setText( QStringLiteral( "없는 말" ) ); QTRY_COMPARE_WITH_TIMEOUT( Model->Count(), 0, Wait ); Tabs->button( 2 )->click(); Find->clear(); QTest::qWait( 400 ); Tabs->button( 0 )->click();
            QTRY_COMPARE_WITH_TIMEOUT( Model->Count(), 412, Wait );
            auto* History = child<RowList>( *Dialog, "hc.git.openCommit.history" ); QTRY_COMPARE_WITH_TIMEOUT( History->CurrentRow(), Model->Find( photo_[ "1b7c3d8" ] ), Wait );
            // 조합을 끝내는 Return 은 글자만 확정한다.
            Find->setFocus(); { QInputMethodEvent Compose( QStringLiteral( "ㅎ" ), {} ); QApplication::sendEvent( Find, &Compose ); } QTest::keyClick( Find, Qt::Key_Return );
            { QInputMethodEvent Commit; Commit.setCommitString( QStringLiteral( "하" ) ); QApplication::sendEvent( Find, &Commit ); } QTest::keyClick( Find, Qt::Key_Return );
            QTest::qWait( 100 ); QVERIFY( Chosen.isEmpty() ); QVERIFY( Dialog->isVisible() );
            Find->clear(); QTRY_COMPARE_WITH_TIMEOUT( Model->Count(), 412, Wait ); QVERIFY( confirmed( *Dialog, photo_[ "1b7c3d8" ] ) );
            QTest::keyClick( Find, Qt::Key_Return, Qt::ShiftModifier ); QTRY_COMPARE_WITH_TIMEOUT( Chosen.size(), 1, Wait ); QCOMPARE( Chosen[ 0 ].at_.commit_, photo_[ "1b7c3d8" ] ); QVERIFY( Chosen[ 0 ].newTab_ );
            // 최근에 연 커밋은 실제로 연 곳이 적는다( 7 ).
            QVERIFY( !RepositoryRegistry::Shared().Opened( Chosen[ 0 ].at_.repository_, Chosen[ 0 ].at_.commit_ ) );
        }
        RunGit( photo_.path_, { "branch", "both", QString::fromLatin1( photo_[ "8e5f2a0" ] ) } ); RunGit( photo_.path_, { "tag", "both", QString::fromLatin1( photo_[ "f3b06c9" ] ) } );
        const auto Restore = qScopeGuard( [&] { RunGit( photo_.path_, { "branch", "-D", "both" } ); RunGit( photo_.path_, { "tag", "-d", "both" } ); } );
        auto Dialog = dialog( Request, &Chosen ); type( *Dialog, "both" ); QVERIFY( troubled( *Dialog ) ); Chosen.clear();
        auto* Choices = child<RowList>( *Dialog, "hc.git.openCommit.choices" ); Choices->setFocus( Qt::TabFocusReason ); QTest::qWait( 200 );
        QCOMPARE( Choices->CurrentRow(), -1 ); QVERIFY( !canOpen( *Dialog ) ); QTest::keyClick( Choices, Qt::Key_Return ); QTest::qWait( 200 ); QVERIFY( Chosen.isEmpty() );
        QTest::keyClick( Choices, Qt::Key_Down ); QVERIFY( Choices->CurrentRow() >= 0 ); QTRY_VERIFY_WITH_TIMEOUT( canOpen( *Dialog ), Wait );
        // 열기 단추에서도 Shift 는 새 탭이다.
        auto* Opposite = child<QPushButton>( *Dialog, "hc.git.openCommit.opposite" ); Opposite->setFocus(); QTest::keyClick( Opposite, Qt::Key_Return, Qt::ShiftModifier );
        QTRY_COMPARE_WITH_TIMEOUT( Chosen.size(), 1, Wait ); QVERIFY( Chosen[ 0 ].newTab_ );
    }

    // 12: 고른 줄은 찾기 · 깊은 이력 · 이어 읽기를 지나도 남는다.
    void choiceSurvives()
    {
        makeBig();
        {
            auto Page = history( big_ ); auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Model = modelOf( *Page, "hc.git.history.commits" ); QVERIFY( ready( *Page ) );
            QElapsedTimer Clock; Clock.start(); while( !Model->Complete() && Clock.elapsed() < 60000 ) { List->verticalScrollBar()->setValue( List->verticalScrollBar()->maximum() ); QTest::qWait( 20 ); }
            QVERIFY( Model->Count() > 46000 ); List->SelectRow( 45000 ); const auto Deep = Model->At( 45000 ).log_.commit_.id_;
            QSignalSpy Replaced( Model, &CommitModel::sigReplaced ); Page->Refresh(); QTRY_VERIFY_WITH_TIMEOUT( !Replaced.isEmpty(), Wait ); QCOMPARE( Model->At( List->CurrentRow() ).log_.commit_.id_, Deep );
            // 찾은 결과의 뒤쪽에서 고른 줄
            child<QLineEdit>( *Page, "hc.git.history.find" )->setText( QStringLiteral( "이도윤" ) ); QTRY_VERIFY_WITH_TIMEOUT( Model->Plain() && !Model->Loading() && Model->Count() > 5000, Wait );
            const int Late = Model->Count() - 100; List->SelectRow( Late ); const auto Found = Model->At( Late ).log_.commit_.id_;
            Replaced.clear(); Page->Refresh(); QTRY_VERIFY_WITH_TIMEOUT( !Replaced.isEmpty() && !Model->Loading(), Wait ); QCOMPARE( Model->At( List->CurrentRow() ).log_.commit_.id_, Found );
        }
        // 이어 읽는 사이에 이력이 짧아졌다.
        const auto Path = folder( "shrunk" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q", "-b", "main" } );
        hc::test::Importer In; int Last = -1, Third = -1; for( int Index = 0; Index < 300; ++Index ) { Last = In.Commit( "refs/heads/main", QStringLiteral( "커밋 %1" ).arg( Index ), QStringLiteral( "김하늘" ), At( "2026-01-01 00:00" ).addSecs( 60 * Index ), Last < 0 ? QList<int>{} : QList<int>{ Last }, { { "a.txt", QByteArray::number( Index ) } } ); if( Index == 2 ) Third = Last; }
        const auto Ids = In.Write( Path ); const auto Repo = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value();
        CommitModel Model( { CommitModel::Column::Title }, nullptr ); Model.Load( Repo, {}, 100 ); QTRY_VERIFY_WITH_TIMEOUT( Model.Count() >= 100 && !Model.Loading(), Wait ); QVERIFY( !Model.Complete() );
        RunGit( Path, { "update-ref", "refs/heads/main", QString::fromLatin1( Ids[ Third ] ) } );
        Model.More(); QTRY_VERIFY_WITH_TIMEOUT( Model.Complete() && !Model.Loading(), Wait ); QCOMPARE( Model.Count(), 3 );
        // 그 사이에 새 커밋이 많이 쌓여 고른 커밋이 처음 읽는 양보다 뒤로 밀렸으면 그 커밋까지 읽는다.
        RunGit( Path, { "update-ref", "refs/heads/main", QString::fromLatin1( Ids[ Last ] ) } ); const auto Pushed = Ids[ Third + 20 ];
        CommitModel Behind( { CommitModel::Column::Title }, nullptr ); Behind.Load( Repo, {}, 100, Pushed ); QTRY_VERIFY_WITH_TIMEOUT( Behind.Count() >= 100 && !Behind.Loading(), Wait ); QCOMPARE( Behind.Find( Pushed ), 277 );        // 23번째로 만든 커밋
    }

    // 13: 되살릴 때 같은 저장소만 열고, 없어진 것은 알린다.
    void restoresTheSamePlace()
    {
        const auto Path = folder( "restore" ), Inner = Path + "/inner"; QDir().mkpath( Path + "/sub" ); RunGit( Path, { "init", "-q", "-b", "main" } );
        WriteFile( Path + "/sub/a.txt", "1\n" ); hc::test::Commit( Path, "outer", 0 ); WriteFile( Path + "/sub/a.txt", "2\n" ); const auto Second = hc::test::Commit( Path, "outer 2", 1 );
        QDir().mkpath( Inner ); RunGit( Inner, { "init", "-q", "-b", "main" } ); WriteFile( Inner + "/b.txt", "1\n" ); hc::test::Commit( Inner, "inner", 0 );
        const auto restored = [&]( const QString& Given, const QJsonObject& State ) { auto Page = std::make_unique<HistoryPage>( Given, nullptr ); Page->resize( 946, 750 ); Page->RestoreState( State ); Page->show(); return Page; };
        QJsonObject State, InnerState;
        { auto Page = history( Path + "/sub" ); QVERIFY( ready( *Page ) ); State = Page->CaptureState(); }
        { auto Page = history( Inner ); QVERIFY( ready( *Page ) ); InnerState = Page->CaptureState(); }
        QCOMPARE( State[ "version" ].toInt(), 2 ); QCOMPARE( State[ "inner" ].toString(), "sub" ); QVERIFY( !State[ "repository" ].toString().isEmpty() );
        // 처음 연 하위 폴더만 없어졌다. 저장소는 그대로다.
        QVERIFY( QDir( Path + "/sub" ).removeRecursively() );
        { auto Page = restored( Path + "/sub", State ); QVERIFY( ready( *Page ) ); QCOMPARE( Page->Title(), QStringLiteral( "Git · restore" ) ); }
        // 안쪽 저장소가 사라지고 폴더만 남았다. 바깥 저장소를 대신 열지 않는다. 등록 목록까지 지워졌어도 같다.
        const auto Away = [&] { return QTest::qWaitFor( [&] { return QDir().rename( Inner + "/.git", folder( "inner.away" ) ); }, 5000 ); }; QVERIFY( Away() );
        for( const bool Forgotten : { false, true } ) {
            if( Forgotten ) QVERIFY( RepositoryRegistry::Shared().Forget( InnerState[ "repository" ].toString() ) );
            auto Page = restored( Inner, InnerState ); auto* Why = Page->findChild<Notice*>( "hc.git.page.notice" );
            QTRY_VERIFY_WITH_TIMEOUT( Why->isVisible() && Why->findChild<QPushButton*>(), Wait ); QVERIFY( !Page->CanExecute( "hc.git.openCommit" ) );
        }
        QVERIFY( QDir().rename( folder( "inner.away" ), Inner + "/.git" ) );
        { auto Page = restored( Inner, InnerState ); QVERIFY( ready( *Page ) ); QCOMPARE( subjects( *modelOf( *Page, "hc.git.history.commits" ) ), QStringList{ "inner" } ); }
        // 저장한 커밋이 사라졌으면 알린다. 번호 · 경로 · 너비가 망가졌으면 기본값을 쓴다.
        {
            auto Lost = State; Lost[ "commit" ] = QString( 40, 'a' ); auto Page = restored( Path, Lost ); QVERIFY( ready( *Page ) );
            QTRY_VERIFY_WITH_TIMEOUT( child<StaleStrip>( *Page, "hc.git.history.stale" )->Text().contains( "aaaaaaa" ), Wait );
        }
        {
            auto Broken = State; Broken[ "commit" ] = "not a number"; Broken[ "narrow" ] = "../outside"; Broken[ "columns" ] = QJsonArray{ 87, 0, 0, -5, 90 }; Broken[ "fileColumns" ] = QJsonArray{ 1, 2 }; Broken[ "split" ] = QJsonArray{ 0, 5 }; Broken[ "parent" ] = -4;
            auto Page = restored( Path, Broken ); QVERIFY( ready( *Page ) ); QCOMPARE( modelOf( *Page, "hc.git.history.commits" )->Count(), 2 ); QVERIFY( child<StaleStrip>( *Page, "hc.git.history.stale" )->Text().isEmpty() );
            const auto Columns = Page->CaptureState()[ "columns" ].toArray(); QCOMPARE( Columns[ 2 ].toInt(), 80 ); QCOMPARE( Columns[ 3 ].toInt(), 136 ); QCOMPARE( Columns[ 4 ].toInt(), 90 ); QCOMPARE( Page->CaptureState()[ "parent" ].toInt(), 0 );
        }
        // 더 새로운 판의 상태는 뜻을 모르므로 받은 저장소만 연다. 이전 판은 연 폴더로 연다.
        { auto Newer = State; Newer[ "version" ] = 9; Newer[ "text" ] = "zzz"; auto Page = restored( Path, Newer ); QVERIFY( ready( *Page ) ); QCOMPARE( modelOf( *Page, "hc.git.history.commits" )->Count(), 2 ); }
        { auto Page = restored( {}, { { "version", 1 }, { "path", Path }, { "all", true }, { "commit", QString::fromLatin1( Second ) } } ); QVERIFY( ready( *Page ) ); QCOMPARE( modelOf( *Page, "hc.git.history.commits" )->Count(), 2 ); }
        // 파일 이력: 안쪽 상태가 비어 있어도 받은 저장소와 파일을 지킨다.
        const auto Id = State[ "repository" ].toString();
        for( const auto& Empty : { QJsonObject(), QJsonObject{ { "version", 1 }, { "repository", "" }, { "path", "" } } } ) {
            FileHistoryPage Page( Id, {}, "sub/a.txt", nullptr ); Page.RestoreState( Empty ); Page.resize( 948, 760 ); Page.show();
            QTRY_COMPARE_WITH_TIMEOUT( child<RowList>( Page, "hc.git.fileHistory.versions" )->model()->rowCount(), 2, Wait );
        }
        // 부모 번호도 되살린다.
        {
            auto Page = history( photo_.path_ ); QVERIFY( settled( *Page ) ); auto* List = child<RowList>( *Page, "hc.git.history.commits" ); List->SelectRow( modelOf( *Page, "hc.git.history.commits" )->Find( photo_[ "e07a3c5" ] ) );
            auto Saved = Page->CaptureState(); Saved[ "parent" ] = 1; auto Other = restored( photo_.path_, Saved ); QVERIFY( settled( *Other ) ); QCOMPARE( Other->CurrentDiff()->old_.commit_, photo_[ "7f2b9ae" ] );
        }
    }

    // 6 · 15 · 21 · 22: 읽기 전에 크기를 보고, 줄 끝과 인코딩의 차이를 잃지 않고, 막힌 이유를 가른다.
    void readsWithinLimits()
    {
        const auto Path = folder( "limits" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q" } ); const auto file = [&]( const char* Name ) { return Path + '/' + Name; };
        const auto Text = []( const qint64 Size ) { auto Bytes = QByteArray( "0123456789abcde\n" ).repeated( Size / 16 + 1 ); Bytes.truncate( Size ); return Bytes; };
        WriteFile( file( "under" ), Text( DiffLimit - 1 ) ); WriteFile( file( "exact" ), Text( DiffLimit ) ); WriteFile( file( "over" ), Text( DiffLimit + 1 ) ); WriteFile( file( "huge" ), Text( 200 * 1024 * 1024 ) );
        WriteFile( file( "lines" ), QByteArray( DiffLines + 1, '\n' ) ); WriteFile( file( "mixed" ), "a\r\nb\n" ); WriteFile( file( "bom" ), "\xEF\xBB\xBF" "a\r\nb\r\n" ); WriteFile( file( "same" ), "a\nb\n" ); WriteFile( file( "end" ), "a\nb" );
        const auto Wild = []( const char Letter ) { QByteArray Bytes; for( int Line = 0; Line < 250000; ++Line ) Bytes += Letter + QByteArray::number( Line * 7919 % 1000003 ) + Letter + '\n'; return Bytes; };
        WriteFile( file( "wild" ), Wild( 'a' ) );
        WriteFile( file( "fake" ), "version https://git-lfs.github.com/spec/v1\nThis file explains the format.\n" ); WriteFile( file( "both" ), QByteArray( "\0\1\2", 3 ).repeated( 50 ) );
        const auto Old = hc::test::Commit( Path, "old", 0 );
        WriteFile( file( "mixed" ), "a\nb\r\n" ); WriteFile( file( "bom" ), "a\nb\n" ); WriteFile( file( "end" ), "a\nb\n" ); WriteFile( file( "fake" ), "version https://git-lfs.github.com/spec/v1\nThis file describes the format.\n" ); WriteFile( file( "both" ), Text( DiffLimit + 10 ) );
        WriteFile( file( "wild" ), Wild( 'b' ) );
        const auto New = hc::test::Commit( Path, "new", 1 ); const auto Id = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info().id_;
        const auto built = [&]( const char* Name ) { return BuildDiff( { Id, { DiffSide::Kind::Commit, Old, Name, "old" }, { DiffSide::Kind::Commit, New, Name, "new" } }, Settings(), false, MakeContext( {} ) ); };
        QCOMPARE( built( "under" )->obstacle_, Obstacle::None ); QCOMPARE( built( "exact" )->obstacle_, Obstacle::None ); QCOMPARE( built( "over" )->obstacle_, Obstacle::TooLarge ); QCOMPARE( built( "over" )->sides_[ 0 ].size_, DiffLimit + 1 );
        // 빠른 PC에서는 200 MB를 다 읽어도 0.5초가 안 걸린다. 시간이 아니라 이 프로세스가 받은 바이트로 본다.
        const auto received = [] { IO_COUNTERS Seen{}; GetProcessIoCounters( GetCurrentProcess(), &Seen ); return qint64( Seen.ReadTransferCount ); };
        QElapsedTimer Clock; Clock.start(); const auto Before = received(); QCOMPARE( built( "huge" )->obstacle_, Obstacle::TooLarge ); const auto Taken = received() - Before; qInfo().noquote() << "200 MB 파일의 크기만 보는 데" << Clock.elapsed() << "ms ·" << Taken << "바이트"; QVERIFY2( Taken < 4 * 1024 * 1024, qPrintable( QString::number( Taken ) ) );
        QCOMPARE( built( "lines" )->obstacle_, Obstacle::TooManyLines );
        QVERIFY( built( "mixed" )->SameText() && built( "mixed" )->breaksDiffer_ ); QVERIFY( !built( "same" )->breaksDiffer_ ); QVERIFY( !built( "end" )->SameText() );
        QCOMPARE( built( "fake" )->obstacle_, Obstacle::None ); const auto Both = built( "both" ); QCOMPARE( Both->obstacles_[ 0 ], Obstacle::Binary ); QCOMPARE( Both->obstacles_[ 1 ], Obstacle::TooLarge );
        std::unique_ptr<DiffView> View( MakeDiffView() ); View->resize( 946, 600 ); View->show(); auto* Canvas = View->findChild<DiffCanvas*>(); auto* Why = View->findChild<Notice*>( "hc.git.diff.notice" );
        const auto show = [&]( const char* Name ) { QSignalSpy Changed( View.get(), &DiffView::sigChanged ); View->Show( { Id, { DiffSide::Kind::Commit, Old, Name, "old" }, { DiffSide::Kind::Commit, New, Name, "new" } } ); Changed.clear(); return QTest::qWaitFor( [&] { return !Changed.isEmpty() && !View->StatusRight().startsWith( QStringLiteral( "읽는 중" ) ) && ( Canvas->Rows() || ( Why->isVisible() && Why->Title() != QStringLiteral( "차이를 읽는 중…" ) ) ); }, Wait ); };
        QVERIFY( show( "mixed" ) ); QCOMPARE( View->StatusRight(), QStringLiteral( "줄 끝만 다름(섞인 자리)" ) );
        QVERIFY( show( "bom" ) ); QCOMPARE( View->StatusRight(), QStringLiteral( "줄 끝과 인코딩만 다름(CRLF → LF · UTF-8 BOM → UTF-8)" ) );
        QVERIFY( show( "same" ) ); QCOMPARE( View->StatusRight(), QStringLiteral( "차이 없음" ) );
        QVERIFY( show( "lines" ) ); QCOMPARE( Why->Title(), QStringLiteral( "줄이 많아 여기서 비교하지 않습니다" ) );
        QVERIFY( show( "both" ) ); { const auto Told = Why->Title() + Why->Detail(); QVERIFY2( Told.contains( QStringLiteral( "바이너리" ) ) && Told.contains( QStringLiteral( "큰 파일" ) ), qPrintable( Told ) ); }
        // 보기 방식을 바꾸어도 화면이 줄 구성을 기다리지 않는다.
        QVERIFY( show( "exact" ) ); QVERIFY( Canvas->Rows() > 300000 ); Clock.restart(); View->SetMode( DiffView::Mode::Content ); const auto Took = Clock.elapsed(); QCOMPARE( Canvas->Mode(), DiffView::Mode::SideBySide ); QTRY_COMPARE_WITH_TIMEOUT( Canvas->Mode(), DiffView::Mode::Content, Wait ); qInfo().noquote() << "33만 줄 보기 전환: 화면이 쓴 시간" << Took << "ms"; QVERIFY( Took < 50 );
        {
            // 모든 줄이 다른 큰 두 파일: 읽고 보기를 바꾸는 동안 화면이 멈춘 가장 긴 시간을 잰다.
            QElapsedTimer Tick; Tick.start(); qint64 Longest = 0; QTimer Beat; connect( &Beat, &QTimer::timeout, View.get(), [&] { Longest = qMax( Longest, Tick.restart() ); } ); Beat.start( 1 );
            QVERIFY( show( "wild" ) ); const auto Shown = std::exchange( Longest, 0 ); QStringList Took{ QStringLiteral( "열기 %1" ).arg( Shown ) }; QVERIFY2( Canvas->Rows() > 200000, qPrintable( Why->Title() ) );
            for( const auto Mode : { DiffView::Mode::Unified, DiffView::Mode::SideBySide, DiffView::Mode::Content } ) { View->SetMode( Mode ); QTRY_COMPARE_WITH_TIMEOUT( Canvas->Mode(), Mode, Wait ); Canvas->grab(); QTest::qWait( 20 ); Took.append( QStringLiteral( "%1줄 %2" ).arg( Canvas->Rows() ).arg( std::exchange( Longest, 0 ) ) ); }
            View->Clear(); QTest::qWait( 50 ); Took.append( QStringLiteral( "비우기 %1" ).arg( Longest ) ); qInfo().noquote() << "모든 줄이 다른 큰 파일에서 화면이 멈춘 시간(ms):" << Took.join( QStringLiteral( " · " ) );
        }
        // 22: 세지 않은 것과 바이너리는 다르다.
        QCOMPARE( LinesText( LineStats::Unknown, -1, -1 ), QStringLiteral( "세지 않음" ) ); QCOMPARE( LinesText( LineStats::Binary, -1, -1 ), QStringLiteral( "바이너리" ) ); QCOMPARE( LinesText( LineStats::Text, 3, 6 ), QStringLiteral( "+3 −6" ) );
    }

    // 16 · 17: 긴 줄과 파일 끝까지 복사하고, 손으로 옮긴 자리에서 앞뒤 차이를 찾는다.
    void canvasKeepsItsPlace()
    {
        const auto Path = folder( "canvas" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q" } );
        const auto Emoji = QString::fromUcs4( U"\U0001F600", 1 ); const auto Long = QString( 9999, 'x' ) + Emoji + QStringLiteral( "tail\n" ); const auto Lines = QString( 10001, 'y' ) + QStringLiteral( "\nlast\n" );
        QStringList Far; for( int Line = 0; Line < 900; ++Line ) Far.append( QStringLiteral( "line %1" ).arg( Line ) );
        WriteFile( Path + "/long", Long.toUtf8() ); WriteFile( Path + "/lines", Lines.toUtf8() ); WriteFile( Path + "/far", ( Far.join( '\n' ) + '\n' ).toUtf8() ); WriteFile( Path + "/tail", ( Far.join( '\n' ) + '\n' ).toUtf8() ); WriteFile( Path + "/close", ( Far.join( '\n' ) + '\n' ).toUtf8() ); WriteFile( Path + "/tabs", QByteArray( 2400, '\t' ) + "end\n" ); const auto Old = hc::test::Commit( Path, "old", 0 );
        { auto Close = Far; for( const int Line : { 400, 403, 406 } ) Close[ Line ] += QStringLiteral( " changed" ); WriteFile( Path + "/close", ( Close.join( '\n' ) + '\n' ).toUtf8() ); }
        { auto Tail = Far; for( const int Line : { 100, 896 } ) Tail[ Line ] += QStringLiteral( " changed" ); WriteFile( Path + "/tail", ( Tail.join( '\n' ) + '\n' ).toUtf8() ); }
        for( const int Line : { 100, 450, 800 } ) Far[ Line ] += QStringLiteral( " changed" ); WriteFile( Path + "/far", ( Far.join( '\n' ) + '\n' ).toUtf8() ); const auto New = hc::test::Commit( Path, "new", 1 );
        const auto Id = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info().id_; std::unique_ptr<DiffView> View( MakeDiffView() ); View->resize( 946, 500 ); View->show(); auto* Canvas = View->findChild<DiffCanvas*>();
        const auto show = [&]( const char* Name ) { View->Show( { Id, { DiffSide::Kind::Commit, Old, Name, "old" }, { DiffSide::Kind::Commit, New, Name, "new" } } ); return QTest::qWaitFor( [&] { return Canvas->Rows() > 0; }, Wait ); };
        View->SetMode( DiffView::Mode::Content );
        QVERIFY( show( "long" ) ); Canvas->SelectAll(); QCOMPARE( Canvas->SelectedText(), Long ); QTest::keyClick( Canvas, Qt::Key_C, Qt::ControlModifier ); QCOMPARE( QGuiApplication::clipboard()->text(), Long );
        QVERIFY( show( "lines" ) ); Canvas->SelectAll(); QCOMPARE( Canvas->SelectedText(), Lines );
        // 탭은 글자 하나가 네 칸이다. 줄 끝까지 스크롤할 수 있어야 한다.
        QVERIFY( show( "tabs" ) ); Canvas->grab(); QVERIFY( Canvas->horizontalScrollBar()->maximum() + Canvas->viewport()->width() >= 2400 * 4 * 7 );
        View->SetMode( DiffView::Mode::SideBySide ); QVERIFY( show( "far" ) ); QTRY_COMPARE_WITH_TIMEOUT( Canvas->Mode(), DiffView::Mode::SideBySide, Wait ); QCOMPARE( Canvas->Changes(), 3 );
        auto* Next = child<QPushButton>( *View, "hc.git.diff.next" ); auto* Previous = child<QPushButton>( *View, "hc.git.diff.previous" ); Canvas->setFocus();
        QTest::keyClick( Canvas, Qt::Key_End ); QVERIFY( Previous->isEnabled() ); QVERIFY( !Next->isEnabled() ); QCOMPARE( Canvas->Target( -1 ), 2 ); Previous->click(); QCOMPARE( Canvas->CurrentChange(), 2 );
        QTest::keyClick( Canvas, Qt::Key_Home ); QVERIFY( Next->isEnabled() ); QVERIFY( !Previous->isEnabled() ); QCOMPARE( Canvas->Target( 1 ), 0 );
        Canvas->verticalScrollBar()->setValue( 600 ); QCOMPARE( Canvas->Target( 1 ), 2 ); QCOMPARE( Canvas->Target( -1 ), 1 );
        // 마지막 화면에 남은 차이는 더 내려갈 수 없어도 지나온 것이다. 다음 차이로 갈 곳이 있는 것처럼 보이지 않는다.
        QVERIFY( show( "tail" ) ); QCOMPARE( Canvas->Changes(), 2 ); Canvas->setFocus(); QTest::keyClick( Canvas, Qt::Key_End ); QCOMPARE( Canvas->CurrentChange(), 1 ); QVERIFY( !Next->isEnabled() ); QVERIFY( Previous->isEnabled() );
        // 차이가 한 화면에 여럿이면, 짚은 것이 보이는 동안에는 조금 움직여도 짚은 것이 바뀌지 않는다.
        QVERIFY( show( "close" ) ); QCOMPARE( Canvas->Changes(), 3 ); Next->click(); Next->click(); const int Held = Canvas->CurrentChange(); QVERIFY( Held > 0 ); auto* Bar = Canvas->verticalScrollBar();
        Bar->setValue( Bar->value() - 1 ); QCOMPARE( Canvas->CurrentChange(), Held ); Bar->setValue( Bar->value() + 3 ); QCOMPARE( Canvas->CurrentChange(), Held );
        QVERIFY( show( "far" ) ); QCOMPARE( Canvas->Changes(), 3 ); Canvas->setFocus(); Canvas->verticalScrollBar()->setValue( 600 );
        // 24: 화면 읽기는 지금 줄의 번호와 종류를 안다.
        Previous->click(); QVERIFY2( Canvas->Reading().contains( "451" ) && Canvas->Reading().contains( "changed" ), qPrintable( Canvas->Reading() ) );
        auto* Access = QAccessible::queryAccessibleInterface( Canvas ); QVERIFY( Access && Access->text( QAccessible::Value ).contains( "changed" ) );
        // 아주 낮은 창에서도 가려는 줄이 보인다.
        View->resize( 946, 41 + 41 + 60 ); QTest::qWait( 50 ); Next->click(); QCOMPARE( Canvas->CurrentChange(), 2 ); const int Top = Canvas->verticalScrollBar()->value(); QVERIFY( Top <= 800 && 800 < Top + qMax( 1, Canvas->viewport()->height() / 20 ) );
    }

    // 18 · 20: 확인은 저장소마다 하나만 돌고, 가려진 탭은 조용하며, 참조가 아주 많아도 지금 브랜치의 변화를 안다.
    void watchesOnce()
    {
        const auto Path = folder( "watched" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q", "-b", "main" } ); const auto First = hc::test::Commit( Path, "first", 0 );
        const auto Info = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info();
        std::vector<std::unique_ptr<RefWatcher>> Tabs; std::vector<std::unique_ptr<QSignalSpy>> Heard;
        const int Before = RefWatcher::Checks(); QElapsedTimer Clock; Clock.start();
        for( int Tab = 0; Tab < 6; ++Tab ) { Tabs.push_back( std::make_unique<RefWatcher>() ); Heard.push_back( std::make_unique<QSignalSpy>( Tabs.back().get(), &RefWatcher::sigChanged ) ); Tabs.back()->SetActive( Tab < 5 ); Tabs.back()->Start( Info ); }
        QTest::qWait( 4500 ); const int Checked = RefWatcher::Checks() - Before; QVERIFY2( Checked <= int( Clock.elapsed() / 2000 ) + 3, qPrintable( QString::number( Checked ) ) );
        hc::test::Commit( Path, "second", 1 );
        for( int Tab = 0; Tab < 5; ++Tab ) QTRY_COMPARE_WITH_TIMEOUT( Heard[ size_t( Tab ) ]->size(), 1, 6000 );
        QCOMPARE( Heard[ 5 ]->size(), 0 ); Tabs[ 5 ]->SetActive( true ); QTRY_COMPARE_WITH_TIMEOUT( Heard[ 5 ]->size(), 1, 6000 );
        // 보는 탭이 없으면 확인하지 않는다.
        for( const auto& Tab : Tabs ) Tab->SetActive( false ); QTest::qWait( 200 ); const int Quiet = RefWatcher::Checks(); QTest::qWait( 2500 ); QCOMPARE( RefWatcher::Checks(), Quiet );
        // 한 탭이 알림을 받는 도중에 모든 탭이 닫혀도 된다.
        for( const auto& Tab : Tabs ) Tab->SetActive( true ); QTest::qWait( 200 ); connect( Tabs[ 0 ].get(), &RefWatcher::sigChanged, this, [&] { Heard.clear(); for( auto& Tab : Tabs ) if( Tab.get() != Tabs[ 0 ].get() ) Tab.reset(); } );
        hc::test::Commit( Path, "third", 2 ); QTRY_VERIFY_WITH_TIMEOUT( Heard.empty(), 6000 ); QTest::qWait( 100 ); Tabs.clear();
        // 참조가 한도보다 많다. 훑기는 한도에서 멈추고, 지금 브랜치의 변화는 그래도 나타난다.
        makeMany(); const auto Many = Repository::Open( many_, Settings(), MakeContext( {} ) ).Value()->Info();
        const auto read = [&]( RefScan& Scan ) { return RefWatcher::Read( Many.gitDirectory_, Many.commonDirectory_, Scan, MakeContext( {} ) ); };
        { RefScan Scan; Clock.restart(); const auto One = read( Scan ); qInfo().noquote() << "참조 2만 개 훑기" << Clock.elapsed() << "ms"; QVERIFY( One && One->entries_ == RefWatcher::Limit && One->rest_.isEmpty() ); const auto Two = read( Scan ); QVERIFY( Two && Two->entries_ >= 300 && Two->entries_ < 1000 && !Two->rest_.isEmpty() ); QCOMPARE( Two->head_, One->head_ ); }
        // 방금 만든 파일의 시각은 폴더 목록에 조금 늦게 적힌다. 멈춘 뒤에는 끝까지 볼 때마다 같아야 한다.
        const auto whole = [&] { RefScan Scan; auto Now = read( Scan ); while( Now && Now->rest_.isEmpty() ) Now = read( Scan ); return Now; };
        auto Seen = whole(); const auto steady = [&] { auto Next = whole(); const bool Same = Next->rest_ == Seen->rest_; Seen = std::move( Next ); return Same; }; QTRY_VERIFY_WITH_TIMEOUT( steady(), Wait ); for( int Turn = 0; Turn < 5; ++Turn ) QVERIFY( steady() );
        { RefScan Scan; QTest::qWait( 20 ); WriteFile( many_ + "/.git/refs/heads/main", First + "\n\n" ); QVERIFY( read( Scan )->head_ != Seen->head_ ); }
        // 취소는 무엇을 읽기 전에 듣는다. 기한이 지났으면 지금 브랜치만 알리고, 한 걸음씩이라도 끝까지 간다.
        std::stop_source Stop; Stop.request_stop(); { RefScan Scan; QVERIFY( !RefWatcher::Read( Many.gitDirectory_, Many.commonDirectory_, Scan, MakeContext( Stop.get_token() ) ) ); QVERIFY( Scan.folders_.empty() ); }
        auto Late = MakeContext( {} ); Late.deadline_ = std::chrono::steady_clock::now() - std::chrono::seconds( 1 ); { RefScan Scan; const auto Partial = RefWatcher::Read( Many.gitDirectory_, Many.commonDirectory_, Scan, Late ); QVERIFY( Partial && !Partial->head_.isEmpty() && Partial->rest_.isEmpty() ); }
        {
            RefScan Scan; int Turns = 0; std::optional<RefPrint> Now;
            do { auto Short = MakeContext( {} ); Short.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds( 1 ); Now = RefWatcher::Read( Many.gitDirectory_, Many.commonDirectory_, Scan, Short ); QVERIFY( Now ); } while( Now->rest_.isEmpty() && ++Turns < 2000 );
            qInfo().noquote() << "1 ms 씩 나누어 끝까지 본 횟수" << Turns; QVERIFY( Turns > 0 && Turns < 2000 ); QCOMPARE( Now->rest_, whole()->rest_ );
        }
    }
    /// 한 번에 훑는 한도보다 참조가 많은 저장소.
    void makeMany()
    {
        if( !many_.isEmpty() ) return;
        many_ = folder( "far" ); QDir().mkpath( many_ ); RunGit( many_, { "init", "-q", "-b", "main" } ); const auto First = hc::test::Commit( many_, "first", 0 );
        const auto Refs = many_ + "/.git/refs/heads/many"; QDir().mkpath( Refs ); for( int Index = 0; Index < RefWatcher::Limit + 300; ++Index ) { QFile File( QStringLiteral( "%1/r%2" ).arg( Refs ).arg( Index, 6, 10, QChar( '0' ) ) ); if( File.open( QIODevice::WriteOnly ) ) File.write( First + '\n' ); }
    }

    // 20: 읽는 중에 온 변화는 끝난 뒤 한 번으로 합친다.   18: 닫을 때 화면이 기다리지 않는다.
    void changesAreMerged()
    {
        makeBig(); auto Page = history( big_ ); auto* Model = modelOf( *Page, "hc.git.history.commits" ); auto* Watch = Page->findChild<RefWatcher*>(); QVERIFY( Watch );
        QTRY_VERIFY_WITH_TIMEOUT( Model->Loading(), Wait ); QSignalSpy Replaced( Model, &CommitModel::sigReplaced );
        const int Already = Model->Count() ? 0 : 1; for( int Turn = 0; Turn < 5; ++Turn ) emit Watch->sigChanged();
        QVERIFY( Model->Loading() ); QTRY_COMPARE_WITH_TIMEOUT( Replaced.size(), Already + 1, Wait ); QTRY_VERIFY_WITH_TIMEOUT( !Model->Loading(), Wait ); QTest::qWait( 500 ); QCOMPARE( Replaced.size(), Already + 1 );
        QElapsedTimer Clock; Page->Refresh(); QTest::qWait( 30 ); Clock.start(); Page.reset(); const auto History = Clock.elapsed();
        const auto Id = Repository::Open( photo_.path_, Settings(), MakeContext( {} ) ).Value()->Info().id_;
        auto File = std::make_unique<FileHistoryPage>( Id, ObjectId(), "src/gridView.hpp", nullptr ); File->resize( 948, 760 ); File->show(); QTRY_VERIFY_WITH_TIMEOUT( File->findChild<DiffCanvas*>()->Rows() > 0, Wait );
        Clock.restart(); File.reset(); const auto Versions = Clock.elapsed(); qInfo().noquote() << "닫는 데 쓴 시간: 이력" << History << "ms · 파일 이력" << Versions << "ms"; QVERIFY( History <= 50 && Versions <= 50 );
    }

    // 23: 최근 목록은 처음 열 때 한 번에 읽는다. 그리는 동안 셸을 부르지 않는다.
    void recentIsReadOnce()
    {
        const auto Id = Repository::Open( photo_.path_, Settings(), MakeContext( {} ) ).Value()->Info().id_; auto& Registry = RepositoryRegistry::Shared();
        QStringList Expected; for( const auto* Board : { "1b7c3d8", "8e5f2a0", "2f7ac98", "f3b06c9", "7f2b9ae" } ) QVERIFY( Registry.NoteOpened( Id, { photo_[ Board ], {}, {}, QDateTime::currentDateTimeUtc() } ) );
        QTRY_VERIFY_WITH_TIMEOUT( Registry.Opened( Id, photo_[ "7f2b9ae" ] ), Wait );
        OpenCommitRequest Request; Request.path_ = photo_.path_; auto Dialog = dialog( Request ); QVERIFY( confirmed( *Dialog, photo_[ "4c9e17b" ] ) ); QTRY_COMPARE_WITH_TIMEOUT( modelOf( *Dialog, "hc.git.openCommit.history" )->Count(), 412, Wait ); QTest::qWait( 600 );
        const auto Started = StartedProcessCount(); auto* Tabs = child<fm::ui::SegmentedControl>( *Dialog, "hc.git.openCommit.tabs" ); Tabs->button( 3 )->click(); auto* Recent = child<RowList>( *Dialog, "hc.git.openCommit.recent" ); QVERIFY( Recent );
        QTRY_VERIFY_WITH_TIMEOUT( Recent->model()->rowCount() >= 5 && [&] { for( int Column = 0; Column < Recent->model()->columnCount(); ++Column ) if( Recent->model()->index( 0, Column ).data().toString().contains( QStringLiteral( "HEIC" ) ) ) return true; return false; }(), Wait );
        QVERIFY2( StartedProcessCount() - Started <= 2, qPrintable( QString::number( StartedProcessCount() - Started ) ) );
    }

    // 24: 보이는 화면의 첫 조작 대상이 포커스를 받는다.
    void focusFollowsTheScreen()
    {
        const auto Plain = folder( "focus" ); QDir().mkpath( Plain );
        auto Page = history( Plain ); Page->activateWindow(); Page->FocusContent(); const auto focused = [&] { return Page->window()->focusWidget(); };
        auto* Why = Page->findChild<Notice*>( "hc.git.page.notice" ); QTRY_VERIFY_WITH_TIMEOUT( Why->isVisible() && qobject_cast<QPushButton*>( focused() ) && Why->isAncestorOf( focused() ), Wait );
        RunGit( Plain, { "init", "-q" } ); hc::test::Commit( Plain, "first", 0 ); static_cast<QPushButton*>( focused() )->click(); QVERIFY( ready( *Page ) );
        auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Find = child<QLineEdit>( *Page, "hc.git.history.find" ); QCOMPARE( focused(), List );
        // 찾은 것이 없으면 찾는 말을 고칠 수 있게 찾기 칸이 받는다. 찾기 칸에서 입력하던 중이면 그대로다.
        Find->setText( QStringLiteral( "없는 말" ) ); QTRY_VERIFY_WITH_TIMEOUT( child<Notice>( *Page, "hc.git.history.empty" )->isVisible(), Wait ); QCOMPARE( focused(), Find );
        Find->clear(); QTRY_VERIFY_WITH_TIMEOUT( List->isVisible(), Wait ); QCOMPARE( focused(), Find ); Page->FocusContent(); QCOMPARE( focused(), List );
        // 차이: 글이 없으면 단추가, 단추도 없으면 화면 자신이 받는다.
        WriteFile( Plain + "/p.bin", "version https://git-lfs.github.com/spec/v1\noid sha256:4d7a214614ab2935c943f9e0ff69d22eadbb8f32b1258daaa5e2ca24d17e2393\nsize 100\n" ); WriteFile( Plain + "/b.bin", QByteArray( "\0\1", 2 ).repeated( 9 ) ); WriteFile( Plain + "/t.txt", "x\n" ); const auto Commit = hc::test::Commit( Plain, "second", 1 );
        const auto Id = Repository::Open( Plain, Settings(), MakeContext( {} ) ).Value()->Info().id_; std::unique_ptr<DiffView> View( MakeDiffView() ); View->resize( 946, 500 ); View->show(); View->activateWindow(); View->setFocus(); auto* Canvas = View->findChild<DiffCanvas*>(); auto* Told = View->findChild<Notice*>( "hc.git.diff.notice" );
        const auto show = [&]( const char* Name ) { View->Show( { Id, {}, { DiffSide::Kind::Commit, Commit, Name, "new" } } ); };
        show( "p.bin" ); QTRY_VERIFY_WITH_TIMEOUT( Told->isVisible() && qobject_cast<QPushButton*>( View->window()->focusWidget() ) && Told->isAncestorOf( View->window()->focusWidget() ), Wait );
        show( "b.bin" ); QTRY_VERIFY_WITH_TIMEOUT( Told->isVisible() && Told->Title().contains( QStringLiteral( "바이너리" ) ), Wait ); QCOMPARE( View->window()->focusWidget(), View.get() );
        show( "t.txt" ); QTRY_VERIFY_WITH_TIMEOUT( Canvas->Rows() == 1, Wait ); QCOMPARE( View->window()->focusWidget(), Canvas );
    }

    // ---- 시안의 값( fix-history-mockup 1~8 )
    // ---- 2차 검토
    // 1: 같은 커밋이라도 따라온 경로가 다르면 다른 버전이다.
    void sameCommitOtherPath()
    {
        const auto Path = folder( "crossed" ); hc::test::Importer In; const auto Start = At( "2026-06-01 09:00" ); const auto Who = QStringLiteral( "김하늘" );
        const int Both = In.Commit( "refs/heads/one", "both", Who, Start, {}, { { "dir-a/a.txt", "AAA!\n" }, { "dir-b/b.txt", "BBB!\n" } } );
        In.Commit( "refs/heads/one", "one", Who, Start.addSecs( 60 ), { Both }, { { "x.txt", "AAA!\n", false, "dir-a/a.txt" } } );
        In.Commit( "refs/heads/two", "two", Who, Start.addSecs( 120 ), { Both }, { { "x.txt", "BBB!\n", false, "dir-b/b.txt" } } );
        const auto Ids = In.Write( Path, "refs/heads/one" ); const auto Id = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info().id_;
        FileHistoryPage Page( Id, {}, "x.txt", nullptr ); Page.resize( 948, 760 ); Follower Quick( Page ); Page.show();
        auto* List = child<RowList>( Page, "hc.git.fileHistory.versions" ); auto* Model = static_cast<CommitModel*>( List->model() ); auto* Canvas = Page.findChild<DiffCanvas*>();
        const auto text = [&] { Canvas->SelectAll(); return Canvas->SelectedText().trimmed(); };
        QTRY_VERIFY_WITH_TIMEOUT( Model->Count() == 2 && !Model->Loading(), Wait ); List->SelectRow( 1 );
        QTRY_COMPARE_WITH_TIMEOUT( text(), "AAA!", Wait ); QTRY_COMPARE_WITH_TIMEOUT( Quick.Text().trimmed(), "AAA!", Wait );
        QSignalSpy Open( &Page, &Page::sigOpenCommit );
        RunGit( Path, { "symbolic-ref", "HEAD", "refs/heads/two" } ); Page.Refresh();
        QTRY_VERIFY_WITH_TIMEOUT( Model->Count() == 2 && Model->At( 0 ).log_.commit_.subject_ == "two" && !Model->Loading(), Wait );
        QCOMPARE( List->CurrentRow(), 1 ); QCOMPARE( Model->At( 1 ).log_.commit_.id_, Ids[ Both ] );
        QTRY_COMPARE_WITH_TIMEOUT( text(), "BBB!", 3000 ); QTRY_COMPARE_WITH_TIMEOUT( Quick.Text().trimmed(), "BBB!", 3000 );
        QSignalSpy View( &Page, &Page::sigView ), Copy( &Page, &Page::sigCopy ), Preview( &Page, &Page::sigPreview );
        QVERIFY( Page.Execute( "hc.viewer.open" ) ); QCOMPARE( View[ 0 ][ 2 ].toByteArray(), "dir-b/b.txt" );
        QVERIFY( Page.Execute( "hc.file.copy" ) ); QCOMPARE( Copy[ 0 ][ 2 ].value<QList<RepoPath>>(), QList<RepoPath>{ "dir-b/b.txt" } );
        QVERIFY( Page.Execute( "hc.viewer.quick" ) ); QCOMPARE( Preview[ 0 ][ 0 ].value<DiffRequest>().new_.path_, "dir-b/b.txt" );
        QVERIFY( Page.Execute( "hc.git.openCommit" ) ); QTRY_COMPARE_WITH_TIMEOUT( Open.size(), 1, Wait ); QCOMPARE( Open[ 0 ][ 0 ].value<OpenCommitChoice>().at_.path_, "dir-b" );
    }

    // 2: 신뢰를 빼면 열린 화면도 멈추고 비운다. 다시 허용하면 보던 자리로 돌아온다.
    void distrustReachesOpenPages()
    {
        const auto Path = folder( "stranger" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q", "-b", "main" } ); QList<QByteArray> Ids;
        for( int Index = 0; Index < 4; ++Index ) { WriteFile( Path + "/a.txt", QByteArray::number( Index ) + "\n" ); Ids.append( hc::test::Commit( Path, QStringLiteral( "커밋 %1" ).arg( Index ), Index ) ); }
        const Stranger Hidden( Path ); if( !Hidden.Ready() ) QSKIP( "폴더 권한을 바꿀 수 없음" );
        auto& Registry = RepositoryRegistry::Shared();
        { const auto Blocked = Repository::Open( Path, Settings(), MakeContext( {} ) ); QVERIFY( !Blocked.HasValue() ); QCOMPARE( Blocked.Failure().code_, code::Untrusted ); }
        QVERIFY( Registry.Trust( Path ) ); const auto Id = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info().id_;
        auto Shown = history( Path ), Behind = history( Path ); FileHistoryPage File( Id, {}, "a.txt", nullptr ); File.resize( 948, 760 ); File.show(); Follower Quick( *Shown );
        std::unique_ptr<DiffView> View( MakeDiffView() ); View->resize( 946, 600 ); View->show(); auto* Canvas = View->findChild<DiffCanvas*>(); auto* Why = View->findChild<Notice*>( "hc.git.diff.notice" );
        View->Show( { Id, { DiffSide::Kind::Commit, Ids[ 0 ], "a.txt", "old" }, { DiffSide::Kind::Commit, Ids[ 3 ], "a.txt", "new" } } );
        auto* Commits = child<RowList>( *Shown, "hc.git.history.commits" ); auto* Versions = child<RowList>( File, "hc.git.fileHistory.versions" );
        const auto whole = [&] { return QTest::qWaitFor( [&] { return modelOf( *Shown, "hc.git.history.commits" )->Count() == 4 && modelOf( *Behind, "hc.git.history.commits" )->Count() == 4 && Versions->model()->rowCount() == 4 && Shown->CurrentDiff() && Behind->CurrentDiff() && File.CurrentDiff() && File.findChild<DiffCanvas*>()->Rows() && Canvas->Rows() && Quick.canvas_->Rows(); }, Wait ); };
        QVERIFY( whole() ); Commits->SelectRow( 2 ); Versions->SelectRow( 1 ); QVERIFY( whole() ); Behind->hide(); QTest::qWait( 300 );
        // 최근에 연 커밋을 적는 것만으로는 아무것도 다시 읽지 않는다.
        QSignalSpy Told( &Registry, &RepositoryRegistry::sigChanged ), Again( modelOf( *Shown, "hc.git.history.commits" ), &CommitModel::sigReplaced ); auto Started = StartedProcessCount();
        QVERIFY( Registry.NoteOpened( Id, { Ids[ 1 ], {}, {}, QDateTime::currentDateTimeUtc() } ) ); QTRY_VERIFY_WITH_TIMEOUT( !Told.isEmpty(), Wait ); QTest::qWait( 300 );
        QCOMPARE( Again.size(), 0 ); QCOMPARE( StartedProcessCount(), Started ); QVERIFY( Canvas->Rows() );

        const auto closed = []( Page& One ) { auto* Setup = One.findChild<SetupPage*>(); return Setup && Setup->isVisible() && !One.CurrentDiff() && !One.CanExecute( "hc.git.openCommit" ) && !One.CanExecute( "hc.viewer.open" ) && One.StatusLeft().isEmpty(); };
        for( int Round = 0; Round < 2; ++Round ) {
            QVERIFY( Registry.Distrust( Path ) ); Started = StartedProcessCount();
            QTRY_VERIFY_WITH_TIMEOUT( closed( *Shown ), 3000 ); QTRY_VERIFY_WITH_TIMEOUT( closed( File ), 3000 ); QVERIFY( Quick.Empty() ); QCOMPARE( File.findChild<DiffCanvas*>()->Rows(), 0 );
            QTRY_VERIFY_WITH_TIMEOUT( !Canvas->Rows() && Why->isVisible(), 3000 ); QVERIFY( !child<QPushButton>( *View, "hc.git.diff.compare" )->isEnabled() );
            // F5도, 밖에서 바뀐 참조도, 숨어 있던 탭으로 돌아오는 것도 그 저장소에서 git을 실행하지 않는다.
            Shown->Refresh(); File.Refresh(); WriteFile( Path + "/.git/refs/heads/topic", Ids[ Round ] + "\n" ); QVERIFY( !Behind->CurrentDiff() ); Behind->show(); QTRY_VERIFY_WITH_TIMEOUT( closed( *Behind ), 3000 ); QTest::qWait( 2500 );
            QVERIFY( closed( *Shown ) && closed( File ) && closed( *Behind ) ); QCOMPARE( StartedProcessCount(), Started );
            // 설정에서 다시 허용하면 보던 자리가 돌아온다. 준비 화면에서 허용해도 같다.
            Behind->hide();
            if( Round ) { auto* Allow = Shown->findChild<QPushButton*>( "hc.git.setup.trust" ); QVERIFY( Allow ); QTRY_VERIFY_WITH_TIMEOUT( Allow->isEnabled(), Wait ); Allow->click(); } else QVERIFY( Registry.Trust( Path ) );
            QVERIFY( whole() ); QCOMPARE( modelOf( *Shown, "hc.git.history.commits" )->At( Commits->CurrentRow() ).log_.commit_.id_, Ids[ 1 ] ); QCOMPARE( static_cast<CommitModel*>( Versions->model() )->At( Versions->CurrentRow() ).log_.commit_.id_, Ids[ 2 ] );
            QTest::qWait( 300 );
        }
        Registry.Distrust( Path );
        // 커밋 열기 창도 같다.
        QVERIFY( Registry.Trust( Path ) ); OpenCommitRequest Request; Request.path_ = Path; auto Dialog = dialog( Request ); QVERIFY( confirmed( *Dialog, Ids[ 3 ] ) );
        QVERIFY( Registry.Distrust( Path ) ); QTRY_VERIFY_WITH_TIMEOUT( Dialog->findChild<SetupPage*>() && Dialog->findChild<SetupPage*>()->isVisible() && !canOpen( *Dialog ), 3000 );
        QVERIFY( Registry.Trust( Path ) ); QVERIFY( confirmed( *Dialog, Ids[ 3 ] ) ); QVERIFY( canOpen( *Dialog ) ); QVERIFY( Registry.Distrust( Path ) );
    }

    // 3: 고른 것이 바뀌는 순간 반대쪽 빠른 보기도 빈다. 새 차이는 한 번만 읽는다.
    void previewLeavesAtOnce()
    {
        {
            auto Page = history( photo_.path_ ); Follower Quick( *Page ); QVERIFY( settled( *Page ) );
            auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Model = modelOf( *Page, "hc.git.history.commits" ); auto* Files = child<RowList>( *Page, "hc.git.history.files" );
            const auto arrived = [&] { return QTest::qWaitFor( [&] { return Quick.canvas_->Rows() > 0; }, Wait ); };
            QVERIFY( arrived() ); QTest::qWait( 300 ); Quick.canvas_->SelectAll();
            for( const int Row : { 1, 5, Model->Find( photo_[ "e07a3c5" ] ) } ) {
                Quick.shown_ = 0; List->SelectRow( Row ); QVERIFY2( Quick.Empty(), qPrintable( QString::number( Row ) ) );
                QVERIFY( arrived() ); QTest::qWait( 300 ); QCOMPARE( Quick.shown_, 1 );
            }
            // 부모를 바꿀 때와 찾은 것이 없을 때
            fm::ui::SegmentedControl* Parents = nullptr; for( auto* Item : Page->findChildren<fm::ui::SegmentedControl*>() ) if( Item->isVisible() && Item->items().first().startsWith( QStringLiteral( "부모" ) ) ) Parents = Item; QVERIFY( Parents );
            Quick.shown_ = 0; Parents->button( 1 )->click(); QVERIFY( Quick.Empty() ); QVERIFY( arrived() ); QTest::qWait( 300 ); QCOMPARE( Quick.shown_, 1 );
            // 같은 커밋을 다시 읽는 것은 고른 것이 바뀐 것이 아니다.
            Quick.shown_ = 0; QSignalSpy Replaced( Model, &CommitModel::sigReplaced ); Page->Refresh(); QTRY_VERIFY_WITH_TIMEOUT( !Replaced.isEmpty() && !Model->Loading(), Wait ); QTest::qWait( 200 ); QCOMPARE( Quick.shown_, 0 ); QVERIFY( Quick.canvas_->Rows() > 0 );
            List->SelectRow( 1 ); QVERIFY( arrived() ); QTRY_VERIFY_WITH_TIMEOUT( Files->model()->rowCount() > 1, Wait ); QTest::qWait( 200 ); Quick.shown_ = 0; Files->SelectRow( 1 ); QCOMPARE( Quick.shown_, 1 ); QVERIFY( Quick.canvas_->SelectedText().isEmpty() );
            child<QLineEdit>( *Page, "hc.git.history.find" )->setText( QStringLiteral( "없는 말" ) ); QTRY_VERIFY_WITH_TIMEOUT( child<Notice>( *Page, "hc.git.history.empty" )->isVisible(), Wait ); QVERIFY( Quick.Empty() );
        }
        const auto Id = Repository::Open( photo_.path_, Settings(), MakeContext( {} ) ).Value()->Info().id_;
        FileHistoryPage Page( Id, {}, "src/gridView.hpp", nullptr ); Page.resize( 948, 760 ); Follower Quick( Page ); Page.show(); auto* List = child<RowList>( Page, "hc.git.fileHistory.versions" );
        const auto arrived = [&] { return QTest::qWaitFor( [&] { return Quick.canvas_->Rows() > 0; }, Wait ); };
        QVERIFY( arrived() ); QTest::qWait( 300 );
        for( const int Row : { 1, 2, 3 } ) { Quick.shown_ = 0; List->SelectRow( Row ); QVERIFY2( Quick.Empty(), qPrintable( QString::number( Row ) ) ); QVERIFY( arrived() ); QTest::qWait( 300 ); QCOMPARE( Quick.shown_, 1 ); }
        // 빠르게 지나간 줄은 읽지 않는다.
        Quick.shown_ = 0; for( const int Row : { 2, 1, 0 } ) List->SelectRow( Row ); QVERIFY( Quick.Empty() ); QVERIFY( arrived() ); QTest::qWait( 300 ); QCOMPARE( Quick.shown_, 1 );
        // 늦추는 사이에도 명령은 지금 고른 것을 쓴다.
        QSignalSpy Preview( &Page, &Page::sigPreview ); List->SelectRow( 3 ); QVERIFY( Page.Execute( "hc.viewer.quick" ) ); QCOMPARE( Preview[ 0 ][ 0 ].value<DiffRequest>().new_.path_, "src/ui/tile.hpp" );
    }

    // 8: 경로가 길어도 부제는 한 줄이고 창의 높이가 달라지지 않는다.
    void longPlaceKeepsTheHeight()
    {
        QList<int> Heights;
        for( const int Size : { 0, 110, 190 } ) {
            const auto Path = Size ? folder_.path() + '/' + QString( qMax( 8, Size - int( folder_.path().size() ) - 1 ), 'r' ) : photo_.path_;
            if( Size ) { QDir().mkpath( Path ); RunGit( Path, { "init", "-q" } ); WriteFile( Path + "/a.txt", "1\n" ); hc::test::Commit( Path, "first", 0 ); }
            const auto Id = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info().id_;
            for( const bool ByNumber : { false, true } ) {
                OpenCommitRequest Request; if( ByNumber ) Request.repository_ = Id; else Request.path_ = Path;
                auto Dialog = dialog( Request ); auto* Input = child<QWidget>( *Dialog, "hc.git.openCommit.input" ); QTRY_VERIFY_WITH_TIMEOUT( Input->isVisible(), Wait );
                // 화면 없는 시험의 화면은 창보다 낮아 창이 줄어 있다. 보이기 전에 창이 바라는 높이를 견주고, 시안의 높이에서 목록이 아홉 줄인지 본다.
                { OpenCommitDialog Plain( Request, {}, nullptr ); Heights.append( Plain.sizeHint().height() ); }
                child<QWidget>( *Dialog, "hc.git.openCommit.follow" )->parentWidget()->show(); Dialog->resize( 960, 774 ); QTest::qWait( 50 ); QCOMPARE( child<QWidget>( *Dialog, "hc.git.openCommit.lists" )->height(), 322 );
                auto* Header = Dialog->findChild<QWidget*>( "hc.dialog.header" ); QCOMPARE( Header->height(), 46 ); QVERIFY( Header->accessibleDescription().endsWith( QDir::toNativeSeparators( Path ) ) );
                if( Size == 190 ) { Dialog->grab(); QVERIFY( Header->toolTip().endsWith( QDir::toNativeSeparators( Path ) ) ); }
                capture( *Dialog, QStringLiteral( "open-long-%1" ).arg( Size ) );
            }
        }
        for( const int Height : Heights ) QCOMPARE( Height, Heights.first() );
    }

    // 4: 찾기를 멈춘 것과 이력이 끝난 것은 다르다. 끝까지 읽은 뒤에만 사라졌다고 말한다.
    void deepPlaceIsNotLost()
    {
        makeBig(); const auto All = RunGit( big_, { "log", "--all", "--topo-order", "--format=%H" } ).split( '\n' ); const auto Deep = All[ 45000 ];
        const auto restored = [&]( const QByteArray& Commit ) { auto Page = std::make_unique<HistoryPage>( QString(), nullptr ); Page->resize( 946, 750 ); Page->RestoreState( { { "version", 1 }, { "path", big_ }, { "all", true }, { "commit", QString::fromLatin1( Commit ) } } ); Page->show(); return Page; };
        const auto told = []( QWidget& Page, const char* Name ) { return child<StaleStrip>( Page, Name )->Text(); };
        {
            auto Page = restored( Deep ); auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Model = modelOf( *Page, "hc.git.history.commits" );
            QVERIFY( ready( *Page ) ); QVERIFY( !Model->Complete() ); QVERIFY( Model->Find( Deep ) < 0 ); QCOMPARE( told( *Page, "hc.git.history.stale" ), QString() );
            // 찾는 사이에 다시 읽거나 저장해도 찾던 커밋을 잊지 않는다.
            QCOMPARE( Page->CaptureState()[ "commit" ].toString(), QString::fromLatin1( Deep ) ); Page->Refresh(); QVERIFY( ready( *Page ) ); QCOMPARE( told( *Page, "hc.git.history.stale" ), QString() );
            while( Model->Find( Deep ) < 0 && !Model->Complete() ) { Model->More(); QVERIFY( ready( *Page ) ); }
            QCOMPARE( Model->At( List->CurrentRow() ).log_.commit_.id_, Deep ); QCOMPARE( told( *Page, "hc.git.history.stale" ), QString() );
        }
        {
            // 새로 고른 것이 있으면 나중에 나와도 옮기지 않는다.
            auto Page = restored( Deep ); auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Model = modelOf( *Page, "hc.git.history.commits" ); QVERIFY( ready( *Page ) ); List->SelectRow( 7 );
            while( !Model->Complete() ) { Model->More(); QVERIFY( ready( *Page ) ); } QCOMPARE( List->CurrentRow(), 7 ); QCOMPARE( told( *Page, "hc.git.history.stale" ), QString() );
        }
        {
            auto Page = restored( QByteArray( 40, 'a' ) ); auto* Model = modelOf( *Page, "hc.git.history.commits" ); QVERIFY( ready( *Page ) ); QCOMPARE( told( *Page, "hc.git.history.stale" ), QString() );
            while( !Model->Complete() ) { Model->More(); QVERIFY( ready( *Page ) ); } QTRY_VERIFY_WITH_TIMEOUT( told( *Page, "hc.git.history.stale" ).contains( "aaaaaaa" ), Wait );
        }
        // 파일 이력도 같다.
        const auto Id = Repository::Open( big_, Settings(), MakeContext( {} ) ).Value()->Info().id_; const auto Versions = RunGit( big_, { "log", "--topo-order", "--format=%H", "HEAD", "--", "log.txt" } ).split( '\n' ); const auto Old = Versions[ 30000 ];
        FileHistoryPage File( Id, {}, "log.txt", nullptr ); File.resize( 948, 760 ); File.RestoreState( { { "version", 1 }, { "path", "log.txt" }, { "commit", QString::fromLatin1( Old ) } } ); File.show();
        auto* List = child<RowList>( File, "hc.git.fileHistory.versions" ); auto* Model = static_cast<CommitModel*>( List->model() ); const auto done = [&] { return QTest::qWaitFor( [&] { return Model->Count() && !Model->Loading(); }, 60000 ); };
        QVERIFY( done() ); QVERIFY( !Model->Complete() ); QCOMPARE( told( File, "hc.git.fileHistory.stale" ), QString() ); QCOMPARE( File.CaptureState()[ "commit" ].toString(), QString::fromLatin1( Old ) );
        while( Model->Find( Old ) < 0 && !Model->Complete() ) { Model->More(); QVERIFY( done() ); }
        QCOMPARE( Model->At( List->CurrentRow() ).log_.commit_.id_, Old ); QCOMPARE( told( File, "hc.git.fileHistory.stale" ), QString() );
    }

    // 5: 비교할 부모를 바꾸어도 보던 파일을 새 목록에서 찾는다. 단추로 고를 때와 메뉴로 고를 때가 같다.
    void parentKeepsTheFile()
    {
        const auto Path = folder( "parentKeeps" ); hc::test::Importer In; const auto Start = At( "2026-07-01 09:00" ); const auto Who = QStringLiteral( "김하늘" );
        const auto on = [&]( const char* Ref, const int From, const char* File, const int Minute ) { return In.Commit( Ref, File, Who, Start.addSecs( 60 * Minute ), { From }, { { File, QByteArray( File ) + Ref + "\n" } } ); };
        const int Base = In.Commit( "refs/heads/main", "base", Who, Start, {}, { { "a.txt", "a\n" }, { "b.txt", "b\n" }, { "c.txt", "c\n" }, { "m.txt", "m\n" }, { "z.txt", "z\n" } } );
        const int Left = on( "refs/heads/main", Base, "b.txt", 1 ), Right = on( "refs/heads/r", Base, "a.txt", 2 ), Third = on( "refs/heads/s", Base, "z.txt", 3 ), Fourth = on( "refs/heads/t", Base, "c.txt", 4 );
        const auto of = []( const char* File, const char* Ref ) { return hc::test::FileChange{ File, QByteArray( File ) + Ref + "\n" }; };
        const int Two = In.Commit( "refs/heads/main", "two", Who, Start.addSecs( 600 ), { Left, Right }, { of( "a.txt", "refs/heads/r" ), { "m.txt", "merged\n" } } );
        In.Commit( "refs/heads/main", "four", Who, Start.addSecs( 660 ), { Two, Third, Fourth, Right }, { of( "z.txt", "refs/heads/s" ), of( "c.txt", "refs/heads/t" ), { "m.txt", "merged again\n" } } ); In.Write( Path );
        auto Page = history( Path ); QVERIFY( settled( *Page ) ); auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Model = modelOf( *Page, "hc.git.history.commits" ); auto* Files = child<RowList>( *Page, "hc.git.history.files" ); auto* Changes = static_cast<ChangeModel*>( Files->model() );
        const auto pick = [&]( const QByteArray& File ) { const int Row = Changes->Find( File ); if( Row >= 0 ) Files->SelectRow( Row ); return Row; };
        const auto shown = [&] { return QTest::qWaitFor( [&] { return Page->CurrentDiff().has_value(); }, Wait ) ? Page->CurrentDiff()->new_.path_ : RepoPath(); };
        // 부모가 넷: 메뉴
        QCOMPARE( List->CurrentRow(), 0 ); QCOMPARE( pick( "m.txt" ), 1 ); QVERIFY( child<QPushButton>( *Page, "hc.git.history.parent" )->isVisible() );
        const auto choose = [&]( const int At ) { for( auto* Item : Page->findChildren<QMenu*>() ) if( Item->actions().size() == 4 && Item->actions().first()->text().startsWith( QStringLiteral( "부모" ) ) ) { Item->actions()[ At ]->trigger(); return true; } return false; };
        QVERIFY( choose( 3 ) ); QVERIFY( !Page->CurrentDiff() ); QCOMPARE( shown(), "m.txt" ); QVERIFY( Changes->Find( "m.txt" ) != 1 );
        QVERIFY( choose( 0 ) ); QCOMPARE( shown(), "m.txt" );
        // 부모가 둘: 단추. 읽는 사이에 거듭 바꾸어도 잃지 않는다.
        List->SelectRow( Model->Find( RunGit( Path, { "rev-parse", "main^" } ).trimmed() ) ); QVERIFY( shown().size() ); QCOMPARE( pick( "m.txt" ), 1 );
        fm::ui::SegmentedControl* Parents = nullptr; for( auto* Item : Page->findChildren<fm::ui::SegmentedControl*>() ) if( Item->isVisible() && Item->items().first().startsWith( QStringLiteral( "부모" ) ) ) Parents = Item; QVERIFY( Parents );
        Parents->button( 1 )->click(); QCOMPARE( shown(), "m.txt" ); QCOMPARE( names( *Changes ), ( QStringList{ "b.txt", "m.txt" } ) );
        Parents->button( 0 )->click(); Parents->button( 1 )->click(); Parents->button( 0 )->click(); QCOMPARE( shown(), "m.txt" ); QCOMPARE( names( *Changes ), ( QStringList{ "a.txt", "m.txt" } ) );
    }

    // 6: 커밋 열기 창에서도 설정을 열고, 설정이 바뀐 채 돌아오면 스스로 다시 읽는다.
    void settingsFromTheDialog()
    {
        auto Values = Settings(); Values[ "acquire" ] = "never"; SetSettingsSource( [&Values] { return Values; } ); const auto Restore = qScopeGuard( [] { SetSettingsSource( {} ); } );
        struct Exposed : OpenCommitDialog { using OpenCommitDialog::OpenCommitDialog; using OpenCommitDialog::explain; };
        struct ExposedPage : HistoryPage { using HistoryPage::HistoryPage; using PageBase::explain; };
        hc::storage::Error Missing; Missing.category_ = hc::storage::ErrorCategory::NotFound; Missing.code_ = code::ProgramMissing;
        const auto away = []( QWidget& From ) { QDialog Other( &From ); Other.open(); Other.activateWindow(); const bool Left = QTest::qWaitFor( [&] { return Other.isActiveWindow(); }, 3000 ); Other.close(); From.activateWindow(); return Left && QTest::qWaitFor( [&] { return From.isActiveWindow(); }, 3000 ); };
        OpenCommitRequest Request; Request.path_ = photo_.path_; const auto open = []( QWidget& From ) { auto* Button = child<QPushButton>( From, "hc.git.setup.settings" ); return Button && Button->isVisible() ? Button : nullptr; };
        {
            Exposed Dialog( Request, {}, nullptr ); Dialog.show(); QVERIFY( confirmed( Dialog, photo_[ "4c9e17b" ] ) ); QSignalSpy Asked( &Dialog, &OpenCommitDialog::sigSettings );
            Dialog.explain( Missing ); QVERIFY( open( Dialog ) ); open( Dialog )->click(); QCOMPARE( Asked.size(), 1 );
            QVERIFY( away( Dialog ) ); QTest::qWait( 300 ); QVERIFY( open( Dialog ) );       // 바꾼 것이 없으면 다시 읽지 않는다
            Values[ "acquire" ] = "ask"; QVERIFY( away( Dialog ) ); QTRY_VERIFY_WITH_TIMEOUT( child<QWidget>( Dialog, "hc.git.openCommit.input" )->isVisible(), Wait ); QVERIFY( confirmed( Dialog, photo_[ "4c9e17b" ] ) );
        }
        Values[ "acquire" ] = "never";
        {
            ExposedPage Page( photo_.path_, nullptr ); Page.resize( 946, 750 ); Page.show(); QVERIFY( ready( Page ) ); QSignalSpy Asked( &Page, &Page::sigSettings );
            Page.explain( Missing ); QVERIFY( open( Page ) ); open( Page )->click(); QCOMPARE( Asked.size(), 1 );
            Values[ "acquire" ] = "ask"; QVERIFY( away( Page ) ); QTRY_VERIFY_WITH_TIMEOUT( Page.CanExecute( "hc.git.openCommit" ), Wait );
        }
        // 창을 여는 함수로도 받는다.
        int Count = 0; QWidget Host; Host.show(); OpenCommit( &Host, Request, {}, [&Count] { ++Count; } ); auto* Opened = Host.findChild<OpenCommitDialog*>(); QVERIFY( Opened ); emit Opened->sigSettings(); QCOMPARE( Count, 1 ); Opened->reject();
    }

    // 9: 시작 커밋을 적지 않았거나 망가졌으면 받은 것을 지킨다. 비워 적은 것은 '지금 브랜치'라는 뜻이다.
    void restoreKeepsTheStart()
    {
        const auto Path = folder( "starts" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q", "-b", "main" } ); QList<QByteArray> Ids;
        for( int Index = 0; Index < 3; ++Index ) { WriteFile( Path + "/a.txt", QByteArray::number( Index ) + "\n" ); WriteFile( Path + "/b.txt", QByteArray::number( Index ) + "\n" ); Ids.append( hc::test::Commit( Path, QStringLiteral( "커밋 %1" ).arg( Index ), Index ) ); }
        const auto Id = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info().id_; const auto First = QString::fromLatin1( Ids[ 0 ] ), Second = QString::fromLatin1( Ids[ 1 ] );
        const auto count = [&]( const QJsonObject& State ) {
            FileHistoryPage Page( Id, Ids[ 0 ], "a.txt", nullptr ); Page.RestoreState( State ); Page.resize( 948, 760 ); Page.show(); auto* Model = static_cast<CommitModel*>( child<RowList>( Page, "hc.git.fileHistory.versions" )->model() );
            return QTest::qWaitFor( [&] { return Model->Count() && !Model->Loading(); }, Wait ) ? Model->Count() : -1;
        };
        QCOMPARE( count( { { "version", 1 }, { "path", "a.txt" } } ), 1 ); QCOMPARE( count( { { "version", 2 }, { "repository", Id }, { "path", "a.txt" }, { "from", "zz" } } ), 1 ); QCOMPARE( count( { { "version", 2 }, { "path", "a.txt" }, { "from", 7 } } ), 1 );
        QCOMPARE( count( { { "version", 2 }, { "repository", Id }, { "path", "a.txt" }, { "from", "" } } ), 3 ); QCOMPARE( count( { { "version", 2 }, { "repository", Id }, { "path", "a.txt" }, { "from", Second } } ), 2 );
        // 다른 파일의 상태에는 받은 시작 커밋이 맞지 않는다.
        QCOMPARE( count( { { "version", 1 }, { "path", "b.txt" } } ), 3 );
        // 판 번호가 없으면 첫 판이고, 숫자가 아니면 모르는 판이다.
        QCOMPARE( VersionOf( {} ), 1 ); QCOMPARE( VersionOf( { { "version", 2 } } ), 2 ); for( const auto& Bad : { QJsonValue( "2" ), QJsonValue( QJsonValue::Null ), QJsonValue( 1.5 ), QJsonValue( true ), QJsonValue( 0 ), QJsonValue( 9 ) } ) QCOMPARE( VersionOf( { { "version", Bad } } ), 0 );
        QCOMPARE( count( { { "version", "2" }, { "path", "b.txt" }, { "from", Second } } ), 1 );
    }

    // 10: 한쪽만 있는 파일은 있는 쪽이 고르기의 시작이다. 앞 파일에서 고르던 쪽은 남지 않는다.
    void oneSidedFilesCanBeCopied()
    {
        const auto Path = folder( "sides" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q" } ); WriteFile( Path + "/gone.txt", "old\n" ); WriteFile( Path + "/both.txt", "1\n" ); const auto Old = hc::test::Commit( Path, "old", 0 );
        QVERIFY( QFile::remove( Path + "/gone.txt" ) ); WriteFile( Path + "/come.txt", "new\n" ); WriteFile( Path + "/both.txt", "2\n" ); const auto New = hc::test::Commit( Path, "new", 1 );
        const auto Id = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info().id_; std::unique_ptr<DiffView> View( MakeDiffView() ); View->resize( 946, 500 ); View->show(); auto* Canvas = View->findChild<DiffCanvas*>();
        const auto copied = [&]( const char* Name ) {
            View->Show( { Id, { DiffSide::Kind::Commit, Old, Name, "old" }, { DiffSide::Kind::Commit, New, Name, "new" } } ); if( !QTest::qWaitFor( [&] { return Canvas->Rows() > 0; }, Wait ) ) return QString();
            QGuiApplication::clipboard()->setText( "-" ); Canvas->setFocus(); QTest::keyClick( Canvas, Qt::Key_A, Qt::ControlModifier ); QTest::keyClick( Canvas, Qt::Key_C, Qt::ControlModifier ); return QGuiApplication::clipboard()->text();
        };
        for( const auto Mode : { DiffView::Mode::SideBySide, DiffView::Mode::Unified, DiffView::Mode::Content } ) {
            View->SetMode( Mode ); QCOMPARE( copied( "gone.txt" ), "old\n" ); QCOMPARE( copied( "come.txt" ), "new\n" ); QCOMPARE( copied( "gone.txt" ), "old\n" ); if( Mode != DiffView::Mode::Unified ) QCOMPARE( copied( "both.txt" ), "2\n" );
        }
    }

    // 11: 큰 반복은 취소를 확인하고, 큰 결과의 마지막 참조는 화면 스레드에서 놓지 않는다.
    void bigResultsLeaveQuietly()
    {
        const auto Path = folder( "quiet" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q" } ); WriteFile( Path + "/gone.txt", "1\n2\n" ); WriteFile( Path + "/both.txt", "1\n2\n" ); const auto Old = hc::test::Commit( Path, "old", 0 );
        QVERIFY( QFile::remove( Path + "/gone.txt" ) ); WriteFile( Path + "/both.txt", "1\n2x\n" ); const auto New = hc::test::Commit( Path, "new", 1 ); const auto Id = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info().id_;
        std::stop_source Stop; Stop.request_stop();
        for( const char* Name : { "gone.txt", "both.txt" } ) {
            const auto Content = BuildDiff( { Id, { DiffSide::Kind::Commit, Old, Name, "old" }, { DiffSide::Kind::Commit, New, Name, "new" } }, Settings(), false, MakeContext( {} ) ); QCOMPARE( Content->obstacle_, Obstacle::None );
            for( const auto Mode : { DiffView::Mode::SideBySide, DiffView::Mode::Unified, DiffView::Mode::Content } ) { QVERIFY( Content->Rows( Mode ) ); QVERIFY2( !Content->Rows( Mode, Stop.get_token() ), Name ); }
        }
        {
            // 구간의 끝은 줄 구성과 함께 정해져 있다.
            const auto Content = BuildDiff( { Id, { DiffSide::Kind::Commit, Old, "both.txt", "old" }, { DiffSide::Kind::Commit, New, "both.txt", "new" } }, Settings(), false, MakeContext( {} ) ); using Places = std::vector<int>;
            const auto Beside = Content->Rows( DiffView::Mode::SideBySide ), Under = Content->Rows( DiffView::Mode::Unified ); QVERIFY( Beside->changes_ == Places{ 1 } && Beside->ends_ == Places{ 2 } ); QVERIFY( Under->changes_ == Places{ 2 } && Under->ends_ == Places{ 4 } );
            // 보기를 왕복하는 사이에 다른 파일을 열거나 비우거나 닫아도 앞의 줄이 뒤의 내용에 붙지 않는다.
            std::unique_ptr<DiffView> View( MakeDiffView() ); View->resize( 946, 500 ); View->show(); auto* Canvas = View->findChild<DiffCanvas*>();
            const auto show = [&]( const char* Name ) { View->Show( { Id, { DiffSide::Kind::Commit, Old, Name, "old" }, { DiffSide::Kind::Commit, New, Name, "new" } } ); }; const auto swing = [&] { for( const auto Mode : { DiffView::Mode::Unified, DiffView::Mode::Content, DiffView::Mode::SideBySide } ) View->SetMode( Mode ); };
            show( "both.txt" ); QTRY_VERIFY_WITH_TIMEOUT( Canvas->Rows(), Wait ); swing(); show( "gone.txt" ); swing(); QTRY_VERIFY_WITH_TIMEOUT( Canvas->Rows(), Wait ); QTest::qWait( 100 ); QCOMPARE( Canvas->Mode(), DiffView::Mode::SideBySide ); Canvas->SelectAll(); QCOMPARE( Canvas->SelectedText(), "1\n2\n" );
            swing(); View->Clear(); QTest::qWait( 100 ); QCOMPARE( Canvas->Rows(), 0 ); show( "both.txt" ); QTRY_VERIFY_WITH_TIMEOUT( Canvas->Rows(), Wait ); swing();
        }
        std::atomic<QThread*> Freed = nullptr; const auto big = [&Freed] { return std::shared_ptr<const int>( new int( 1 ), [&Freed]( const int* Value ) { delete Value; Freed = QThread::currentThread(); } ); };
        // 다 만든 결과가 화면에 닿기 전에 다른 것을 골랐거나 화면이 닫혔다.
        for( const bool Closed : { false, true } ) {
            Freed = nullptr; auto Work = std::make_unique<Latest>( nullptr ); std::atomic_bool Made = false; int Taken = 0; Work->Run( [&]( const hc::storage::OperationContext& ) { auto Value = big(); Made = true; return Value; }, [&]( const std::shared_ptr<const int>& ) { ++Taken; } );
            while( !Made || Pool()->activeThreadCount() ) QThread::msleep( 1 );
            if( Closed ) Work.reset(); else Work->Cancel(); QTRY_VERIFY_WITH_TIMEOUT( Freed.load(), 3000 ); QVERIFY( Freed != QThread::currentThread() ); QCOMPARE( Taken, 0 );
        }
        // 그리던 화면이 마지막으로 들고 있던 것
        {
            Freed = nullptr; const auto Content = std::shared_ptr<const DiffContent>( new DiffContent, [&Freed]( const DiffContent* Value ) { delete Value; Freed = QThread::currentThread(); } ); auto Canvas = std::make_unique<DiffCanvas>(); auto Rows = std::make_shared<DiffRows>(); Rows->mode_ = DiffView::Mode::Content;
            Canvas->Set( Content, Rows ); const_cast<std::shared_ptr<const DiffContent>&>( Content ).reset(); QVERIFY( !Freed ); Canvas.reset(); QTRY_VERIFY_WITH_TIMEOUT( Freed.load(), 3000 ); QVERIFY( Freed != QThread::currentThread() );
        }
    }

    // 12: 한 번에 다 보지 못하는 저장소는 다음 차례에 이어서 본다. 늘 같은 앞부분만 보지 않는다.
    void farReferencesAreSeen()
    {
        makeMany(); const auto Info = Repository::Open( many_, Settings(), MakeContext( {} ) ).Value()->Info();
        RefWatcher Watcher; QSignalSpy Changed( &Watcher, &RefWatcher::sigChanged ); Watcher.SetActive( true ); Watcher.Start( Info ); QTest::qWait( 7000 ); Changed.clear();
        // 파일 내용만 바뀌므로 폴더의 시각으로는 알 수 없다.
        WriteFile( QStringLiteral( "%1/.git/refs/heads/many/r%2" ).arg( many_ ).arg( RefWatcher::Limit + 299, 6, 10, QChar( '0' ) ), QByteArray( 40, 'a' ) + "\n\n" ); QTRY_VERIFY_WITH_TIMEOUT( !Changed.isEmpty(), 9000 ); QTest::qWait( 4500 ); Changed.clear(); QTest::qWait( 4500 ); QCOMPARE( Changed.size(), 0 );
    }

    // 13: 읽지 못한 후보의 이유는 다른 후보로 옮기면 사라지고 처음 안내가 돌아온다.
    void candidateForgetsTheFailure()
    {
        const auto Path = folder( "candidates" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q", "-b", "main" } );
        WriteFile( Path + "/one.txt", "1\n" ); const auto First = hc::test::Commit( Path, QStringLiteral( "브랜치 쪽" ), 0 ); RunGit( Path, { "branch", "release" } ); WriteFile( Path + "/one.txt", "2\n" ); const auto Second = hc::test::Commit( Path, QStringLiteral( "태그 쪽" ), 1 ); RunGit( Path, { "tag", "release" } ); hc::test::Commit( Path, QStringLiteral( "지금" ), 2 );
        OpenCommitRequest Request; Request.path_ = Path; auto Dialog = dialog( Request ); type( *Dialog, "release" ); QVERIFY( troubled( *Dialog ) ); auto* Choices = child<RowList>( *Dialog, "hc.git.openCommit.choices" ); const auto Asked = trouble( *Dialog );
        const auto rowOf = [&]( const QString& Kind ) { for( int Row = 0; Row < Choices->model()->rowCount(); ++Row ) if( Choices->model()->index( Row, 0 ).data().toString() == Kind ) return Row; return -1; };
        const auto Object = Path + "/.git/objects/" + QString::fromLatin1( Second.first( 2 ) ) + '/' + QString::fromLatin1( Second.mid( 2 ) ); QFile( Object ).setPermissions( QFile::ReadOwner | QFile::WriteOwner ); QVERIFY( QFile::rename( Object, Object + ".away" ) );
        Choices->SelectRow( rowOf( QStringLiteral( "태그" ) ) ); QTRY_VERIFY_WITH_TIMEOUT( trouble( *Dialog )[ 0 ] != Asked[ 0 ], Wait ); QVERIFY( !canOpen( *Dialog ) );
        Choices->SelectRow( rowOf( QStringLiteral( "브랜치" ) ) ); QCOMPARE( trouble( *Dialog ), Asked ); QVERIFY( confirmed( *Dialog, First ) ); QCOMPARE( trouble( *Dialog ), Asked ); QVERIFY( canOpen( *Dialog ) );
        QVERIFY( QFile::rename( Object + ".away", Object ) ); Choices->SelectRow( rowOf( QStringLiteral( "태그" ) ) ); QVERIFY( confirmed( *Dialog, Second ) ); QCOMPARE( trouble( *Dialog ), Asked );
    }

    // 14: 자르기 · 고르기 · 화면 읽기가 겹친 글자와 이모지를 나누지 않고, 읽는 줄이 바뀔 때만 알린다.
    void lettersStayWhole()
    {
        const auto Emoji = QString::fromUcs4( U"\U0001F600", 1 ), Cafe = QStringLiteral( "cafe\u0301" ), Pile = QChar( 'a' ) + QString( LetterLimit + 5, QChar( 0x0301 ) ) + 'z';
        const auto Read = QStringLiteral( "\ta  b " ) + QString( 293, 'x' ) + Emoji + "tail";       // 앞 300자의 끝이 이모지의 가운데다
        QStringList Lines{ Cafe + QStringLiteral( " 둘" ), Pile, Read }; for( int Line = 3; Line < 200; ++Line ) Lines.append( QStringLiteral( "line %1" ).arg( Line ) );
        const auto Path = folder( "letters" ); QDir().mkpath( Path ); RunGit( Path, { "init", "-q" } ); WriteFile( Path + "/a.txt", ( Lines.join( '\n' ) + '\n' ).toUtf8() ); WriteFile( Path + "/b.txt", "other\n" ); const auto Commit = hc::test::Commit( Path, "one", 0 );
        const auto Id = Repository::Open( Path, Settings(), MakeContext( {} ) ).Value()->Info().id_; std::unique_ptr<DiffView> View( MakeDiffView() ); View->SetMode( DiffView::Mode::Content ); View->resize( 946, 500 ); View->show(); auto* Canvas = View->findChild<DiffCanvas*>();
        const auto show = [&]( const char* Name ) { View->Show( { Id, {}, { DiffSide::Kind::Commit, Commit, Name, "one" } } ); return QTest::qWaitFor( [&] { return Canvas->Rows() > 0; }, Wait ); };
        QVERIFY( show( "a.txt" ) ); Canvas->setFocus(); Canvas->grab(); const int Tall = qMax( 20, QFontMetrics( ListMono() ).height() + 4 ), Left = 36 + 16, Letter = QFontMetrics( ListMono() ).horizontalAdvance( '0' ); const auto at = [&]( const int Row, const int X ) { return QPoint( X, 8 + Row * Tall + Tall / 2 ); };
        QTest::mouseDClick( Canvas->viewport(), Qt::LeftButton, {}, at( 0, Left + 14 + Letter ) ); QCOMPARE( Canvas->SelectedText(), Cafe );
        // 첫 글자 하나가 그리는 한도보다 길어도, 끝까지 끌면 줄 전체다.
        QTest::mousePress( Canvas->viewport(), Qt::LeftButton, {}, at( 1, Left ) ); QTest::mouseMove( Canvas->viewport(), at( 1, Canvas->viewport()->width() - 4 ) ); QTest::mouseRelease( Canvas->viewport(), Qt::LeftButton, {}, at( 1, Canvas->viewport()->width() - 4 ) ); QVERIFY2( Canvas->SelectedText() == Pile, qPrintable( QString::number( Canvas->SelectedText().size() ) ) );

        static QStringList Heard; Heard.clear(); QAccessible::setActive( true ); auto* Before = QAccessible::installUpdateHandler( []( QAccessibleEvent* Event ) { if( Event->type() == QAccessible::Announcement ) Heard.append( static_cast<QAccessibleAnnouncementEvent*>( Event )->message() ); } );
        const auto Restore = qScopeGuard( [&] { QAccessible::installUpdateHandler( Before ); QAccessible::setActive( false ); } );
        // 누른 줄이 읽는 줄이다. 같은 줄을 다시 눌러도 거듭 읽지 않는다.
        QTest::mouseClick( Canvas->viewport(), Qt::LeftButton, {}, at( 2, Left + 20 ) ); QCOMPARE( Heard.size(), 1 ); QVERIFY2( Heard[ 0 ].endsWith( QStringLiteral( "\ta  b " ) + QString( 293, 'x' ) ), qPrintable( Heard[ 0 ] ) ); QCOMPARE( Canvas->Reading(), Heard[ 0 ] );
        QTest::mouseClick( Canvas->viewport(), Qt::LeftButton, {}, at( 2, Left + 40 ) ); QCOMPARE( Heard.size(), 1 );
        QTest::mousePress( Canvas->viewport(), Qt::LeftButton, {}, at( 3, Left + 4 ) ); QTest::mouseMove( Canvas->viewport(), at( 5, Left + 4 ) ); QTest::mouseMove( Canvas->viewport(), at( 5, Left + 30 ) ); QTest::mouseRelease( Canvas->viewport(), Qt::LeftButton, {}, at( 5, Left + 30 ) );
        QCOMPARE( Heard.size(), 3 ); QVERIFY( Heard.last().contains( "line 5" ) );
        // 키로 옮기면 한 번, 끝에서 더 누르면 조용하다.
        QTest::keyClick( Canvas, Qt::Key_Down ); QCOMPARE( Heard.size(), 4 ); QVERIFY( Heard.last().contains( "line 6" ) ); QTest::keyClick( Canvas, Qt::Key_PageDown ); QCOMPARE( Heard.size(), 5 );
        QTest::keyClick( Canvas, Qt::Key_End ); QCOMPARE( Heard.size(), 6 ); QVERIFY( Heard.last().contains( "line 199" ) ); QTest::keyClick( Canvas, Qt::Key_Down ); QCOMPARE( Heard.size(), 6 );
        // 읽던 줄이 화면 밖으로 밀리면 새 줄을 알린다. 아직 보이면 그대로다.
        auto* Bar = Canvas->verticalScrollBar(); Bar->setValue( Bar->maximum() - 3 ); QCOMPARE( Heard.size(), 7 ); QTest::keyClick( Canvas, Qt::Key_Up ); Heard.clear(); Bar->setValue( Bar->value() - 1 ); QVERIFY( Heard.size() <= 1 ); Bar->setValue( 0 ); QVERIFY( Heard.size() >= 1 );
        // 포커스를 둔 채 새 파일이 오면 그 첫 줄을 읽는다.
        Heard.clear(); Canvas->setFocus(); QVERIFY( show( "b.txt" ) ); QVERIFY( Canvas->hasFocus() ); QTRY_COMPARE_WITH_TIMEOUT( Heard.size(), 1, 3000 ); QVERIFY( Heard[ 0 ].contains( "other" ) );
        // 포커스가 다른 곳에 있으면 조용하다.
        child<QPushButton>( *View, "hc.git.diff.compare" )->parentWidget()->setFocusPolicy( Qt::StrongFocus ); child<QPushButton>( *View, "hc.git.diff.compare" )->parentWidget()->setFocus(); Heard.clear(); QVERIFY( show( "a.txt" ) ); QTest::qWait( 100 ); QCOMPARE( Heard, QStringList() );
    }

    // 병합하면서 새로 생긴 내용도 '이 내용이 들어간 커밋 찾기'로 찾는다. 어느 부모에도 없던 내용이라 보통의 이력 조회에는 나오지 않는다.
    void contentMadeByMerging()
    {
        const auto Path = folder( "merging" ); hc::test::Importer In; const auto Start = At( "2026-08-01 09:00" ); const auto Who = QStringLiteral( "김하늘" );
        const int Base = In.Commit( "refs/heads/main", "base", Who, Start, {}, { { "f.txt", "1\n" } } ), Left = In.Commit( "refs/heads/main", "left", Who, Start.addSecs( 60 ), { Base }, { { "f.txt", "2\n" } } ), Right = In.Commit( "refs/heads/side", "right", Who, Start.addSecs( 120 ), { Base }, { { "f.txt", "3\n" } } );
        const int Merge = In.Commit( "refs/heads/main", "merge", Who, Start.addSecs( 180 ), { Left, Right }, { { "f.txt", "2 and 3\n" } } ); In.Commit( "refs/heads/main", "later", Who, Start.addSecs( 240 ), { Merge }, { { "f.txt", "4\n" } } );
        const auto Ids = In.Write( Path ); const auto Blob = RunGit( Path, { "rev-parse", QString::fromLatin1( Ids[ Merge ] ) + ":f.txt" } ).trimmed();
        OpenCommitRequest Request; Request.path_ = Path; auto Dialog = dialog( Request ); QVERIFY( Dialog ); type( *Dialog, QString::fromLatin1( Blob ) ); QVERIFY( troubled( *Dialog ) );
        for( auto* Button : child<QWidget>( *Dialog, "hc.git.openCommit.problem" )->findChildren<QPushButton*>() ) if( Button->isVisible() ) { Button->click(); break; }
        auto* List = child<RowList>( *Dialog, "hc.git.openCommit.history" ); QTRY_COMPARE_WITH_TIMEOUT( subjects( *modelOf( *Dialog, "hc.git.openCommit.history" ) ), QStringList{ "merge" }, Wait );
        List->SelectRow( 0 ); QVERIFY( confirmed( *Dialog, Ids[ Merge ] ) ); QVERIFY( canOpen( *Dialog ) );
    }

    void mockupValues()
    {
        const auto Id = Repository::Open( photo_.path_, Settings(), MakeContext( {} ) ).Value()->Info().id_;
        const auto alike = []( const QColor& Left, const QColor& Right, const int Room ) { return qAbs( Left.red() - Right.red() ) <= Room && qAbs( Left.green() - Right.green() ) <= Room && qAbs( Left.blue() - Right.blue() ) <= Room; };
        const auto count = []( const QImage& Image, const QRect& Where, const QColor& Color ) { int Result = 0; const auto Room = Where & Image.rect(); for( int Y = Room.top(); Y <= Room.bottom(); ++Y ) for( int X = Room.left(); X <= Room.right(); ++X ) Result += Image.pixelColor( X, Y ).rgb() == Color.rgb(); return Result; };
        QImage LightIcon; QColor LightBack;
        for( const auto Look : { Scheme::Light, Scheme::Dark } ) {
            const bool Dark = Look == Scheme::Dark; fm::style::ThemeManager::instance().setScheme( Look ); const auto Tag = Dark ? QColor( 0xe8b45a ) : QColor( 0x9a6500 ), Soft = fm::style::ThemeManager::instance().colors()[ Token::Fg3 ]; if( !Dark ) QCOMPARE( Soft, QColor( 0x6b6a5f ) );
            auto Page = history( photo_.path_ ); QVERIFY( settled( *Page ) ); auto* List = child<RowList>( *Page, "hc.git.history.commits" ); auto* Model = modelOf( *Page, "hc.git.history.commits" ); auto* Files = child<RowList>( *Page, "hc.git.history.files" );
            // ⑥ 처음 연 목록의 마지막 줄이 잘리지 않는다.
            const int Row = List->rowHeight( 0 ); QCOMPARE( Row, 32 ); QCOMPARE( List->viewport()->height() % Row, 0 );
            // ① 파일 아이콘은 16부터 24칸, 글자는 48부터
            List->SelectRow( 1 ); QTRY_COMPARE_WITH_TIMEOUT( Files->model()->rowCount(), 4, Wait ); QTest::qWait( 400 );
            const auto Shot = Files->viewport()->grab().toImage(); const auto Line = Files->visualRect( Files->model()->index( 2, 0 ) ); const auto Back = Shot.pixelColor( 6, Line.center().y() );
            const auto ink = [&]( const int From, const int To ) { for( int X = From; X < To; ++X ) for( int Y = Line.top() + 4; Y < Line.bottom() - 4; ++Y ) if( !alike( Shot.pixelColor( X, Y ), Back, 12 ) ) return X; return -1; };
            const int Icon = ink( 0, 44 ), Text = ink( 40, 120 ); QVERIFY2( Icon >= 16 && Icon <= 20, qPrintable( QString::number( Icon ) ) ); QVERIFY2( Text >= 48 && Text <= 51, qPrintable( QString::number( Text ) ) );
            // 라이트에서 바탕이 비치는 자리는 다크에서도 바탕이어야 한다. 아니면 둘레가 하얗게 뜬다.
            const auto Cell = Shot.copy( 16, Line.top() + 4, 24, 24 ); if( !Dark ) { LightIcon = Cell; LightBack = Back; }
            else { int Halo = 0; for( int Y = 0; Y < 24; ++Y ) for( int X = 0; X < 24; ++X ) if( LightIcon.pixelColor( X, Y ).rgb() == LightBack.rgb() && !alike( Cell.pixelColor( X, Y ), Back, 6 ) ) ++Halo; QCOMPARE( Halo, 0 ); }
            // ② 태그 이름표와 주황 차선
            int Tagged = -1; for( int At = 0; At < Model->Count() && Tagged < 0; ++At ) for( const auto& Ref : Model->At( At ).log_.refs_ ) if( Ref.kind_ == RefKind::Tag ) Tagged = At; QVERIFY( Tagged > 0 );
            List->SelectRow( Tagged - 1 ); List->scrollTo( Model->index( Tagged, 0 ), QAbstractItemView::PositionAtCenter ); QTest::qWait( 50 ); auto Commits = List->viewport()->grab().toImage(); QVERIFY2( count( Commits, List->visualRect( Model->index( Tagged, 1 ) ), Tag ) > 20, "태그 이름표의 색" );
            int Lane = 0; for( int Top = 0; Top < 60 && !Lane; Top += 9 ) { List->verticalScrollBar()->setValue( Top ); QTest::qWait( 20 ); Commits = List->viewport()->grab().toImage(); Lane = count( Commits, QRect( 0, 0, List->columnWidth( 0 ), Commits.height() ), Tag ); } QVERIFY2( Lane > 10, "주황 차선의 색" );
            // ③ 머리 띠는 오른쪽 끝까지, 막대는 그 아래부터
            auto* Tail = child<QWidget>( *List, "hc.git.headerTail" ); QVERIFY( Tail && Tail->isVisible() ); const auto Whole = List->grab().toImage(); const int Head = List->horizontalHeader()->height(), Bar = List->verticalScrollBar()->mapTo( List, QPoint() ).y();
            QVERIFY( Bar >= Head ); QCOMPARE( Tail->mapTo( List, QPoint( Tail->width(), 0 ) ).x(), List->width() - List->frameWidth() ); for( const int Y : { 4, Head / 2, Head - 1 } ) QCOMPARE( Whole.pixelColor( List->width() - 3, Y ), Whole.pixelColor( List->viewport()->width() - 3, Y ) );
            // ④ 메뉴 단추
            auto* Narrow = child<QPushButton>( *Page, "hc.git.history.path" ); QCOMPARE( Narrow->height(), 24 ); QVERIFY2( qAbs( Narrow->width() - 87 ) <= 5, qPrintable( QString::number( Narrow->width() ) ) ); QCOMPARE( Narrow->width(), Narrow->fontMetrics().horizontalAdvance( Narrow->text() ) + 18 );
            // ⑤ ⑥ ⑧ 커밋 열기 창
            OpenCommitRequest Request; Request.path_ = photo_.path_ + "/src"; auto Dialog = dialog( Request ); QVERIFY( confirmed( *Dialog, photo_[ "4c9e17b" ] ) ); QTRY_COMPARE_WITH_TIMEOUT( modelOf( *Dialog, "hc.git.openCommit.history" )->Count(), 412, Wait );
            // 화면 없는 시험의 화면 높이는 800이라 창이 줄어 있다. 보통 화면에서 처음 여는 높이로 맞춘다.
            Dialog->resize( 960, Dialog->sizeHint().height() ); QTest::qWait( 100 );
            QCOMPARE( child<QWidget>( *Dialog, "hc.git.openCommit.lists" )->height(), 322 ); QCOMPARE( child<QWidget>( *Dialog, "hc.git.openCommit.summary" )->height(), 102 ); QCOMPARE( child<RowList>( *Dialog, "hc.git.openCommit.history" )->viewport()->height(), 9 * 32 );
            // 카드와 바닥 띠 사이의 하위 폴더 줄은 위아래로 16 씩 떨어진 글 한 줄이다.
            auto* Card = child<QWidget>( *Dialog, "hc.git.openCommit.summary" ); auto* Follow = child<QCheckBox>( *Dialog, "hc.git.openCommit.follow" ); QCOMPARE( Follow->mapTo( Dialog.get(), QPoint() ).y() + Follow->height() / 2 - Card->mapTo( Dialog.get(), QPoint( 0, Card->height() ) ).y(), 26 );
            {
                // 낮춘 확인란의 글이 위아래로 잘리지 않는다.
                const auto Shown = Follow->grab().toImage(); const auto Under = Shown.pixelColor( Shown.width() - 1, 0 ); int Top = -1, Bottom = -1;
                for( int Y = 0; Y < Shown.height(); ++Y ) for( int X = 26; X < Shown.width(); ++X ) if( !alike( Shown.pixelColor( X, Y ), Under, 60 ) ) { if( Top < 0 ) Top = Y; Bottom = Y; }
                const int Ink = Bottom - Top + 1, Full = Follow->fontMetrics().tightBoundingRect( Follow->text().remove( '&' ) ).height();
                QVERIFY2( Top >= 0 && qAbs( Ink - Full ) <= 2, qPrintable( QStringLiteral( "글 높이 %1, 온전한 높이 %2, 칸 %3" ).arg( Ink ).arg( Full ).arg( Shown.height() ) ) );
            }
            const auto Full = Dialog->grab().toImage(); auto* Help = child<QWidget>( *Dialog, "hc.git.openCommit.help" ); const QRect Told( Help->mapTo( Dialog.get(), QPoint() ), Help->size() ); const auto Paper = Full.pixelColor( Told.topLeft() );
            // 작은 글자는 가장 짙은 점도 글자색에 이르지 않는다. 같은 글꼴로 그 색을 칠한 것과 견준다.
            const auto strongest = [&]( const QImage& Image, const QRect& Where ) { auto Result = Paper; for( int Y = Where.top(); Y <= Where.bottom(); ++Y ) for( int X = Where.left(); X <= Where.right(); ++X ) if( const auto Here = Image.pixelColor( X, Y ); qAbs( Here.lightness() - Paper.lightness() ) > qAbs( Result.lightness() - Paper.lightness() ) ) Result = Here; return Result; };
            const auto painted = [&]( const QColor& Color ) { QImage Sample( Help->size(), QImage::Format_RGB32 ); Sample.fill( Paper ); { QPainter Painter( &Sample ); Painter.setFont( Help->font() ); Painter.setPen( Color ); Painter.drawText( Sample.rect().adjusted( 144, 0, 0, 0 ), Qt::AlignVCenter | Qt::AlignLeft, static_cast<fm::ui::Label*>( Help )->text() ); } return strongest( Sample, Sample.rect() ); };
            const auto Shown = strongest( Full, Told ), Wanted = painted( Soft ); QVERIFY2( alike( Shown, Wanted, 6 ), qPrintable( Shown.name() + ' ' + Wanted.name() ) );
            auto* Mark = child<QWidget>( *Dialog, "hc.git.openCommit.mark" ); const auto Sign = Mark->grab().toImage(); const auto Under = Full.pixelColor( Mark->mapTo( Dialog.get(), QPoint( 0, 0 ) ) ); const auto Green = fm::style::themeColorsFor( Dialog.get() )[ Token::Ok ];
            const auto Seen = Full.copy( QRect( Mark->mapTo( Dialog.get(), QPoint() ), Mark->size() ) ); int Left = 99, Right = -1, Above = 99, Below = -1; for( int Y = 0; Y < 16; ++Y ) for( int X = 0; X < 16; ++X ) if( !alike( Seen.pixelColor( X, Y ), Under, 24 ) ) { Left = qMin( Left, X ); Right = qMax( Right, X ); Above = qMin( Above, Y ); Below = qMax( Below, Y ); }
            QVERIFY2( Right - Left + 1 >= 13 && Right - Left + 1 <= 15 && Below - Above + 1 >= 13 && Below - Above + 1 <= 15, qPrintable( QStringLiteral( "%1 %2 %3 %4" ).arg( Left ).arg( Right ).arg( Above ).arg( Below ) ) );
            // 왼쪽 테두리를 가로지르며 덮인 만큼을 더하면 선의 굵기다.
            double Thick = 0; for( int X = 0; X < 5; ++X ) Thick += double( Under.green() + Under.red() - Seen.pixelColor( X, 8 ).green() - Seen.pixelColor( X, 8 ).red() ) / double( Under.green() + Under.red() - Green.green() - Green.red() ); QVERIFY2( Thick > 0.6 && Thick < 1.5, qPrintable( QString::number( Thick ) ) );
        }
        // ④ 부모가 넷 이상이면 메뉴 단추로 바뀐다.
        const auto Path = folder( "octopus" ); QDir().mkpath( Path ); hc::test::Importer In; const auto Who = QStringLiteral( "김하늘" ); const auto Start = At( "2026-05-01 09:00" ); const int Base = In.Commit( "refs/heads/main", "base", Who, Start, {}, { { "a", "0" } } ); QList<int> Tips; for( int Index = 0; Index < 5; ++Index ) Tips.append( In.Commit( "refs/heads/t" + QByteArray::number( Index ), "tip", Who, Start.addSecs( 60 * Index + 60 ), { Base }, { { "f" + QByteArray::number( Index ), "1" } } ) );
        In.Commit( "refs/heads/main", "octopus", Who, Start.addSecs( 900 ), Tips, { { "a", "1" } } ); In.Write( Path ); auto Page = history( Path ); QVERIFY( settled( *Page ) ); auto* Parent = child<QPushButton>( *Page, "hc.git.history.parent" ); QVERIFY( Parent->isVisible() ); QCOMPARE( Parent->height(), 24 ); QCOMPARE( Parent->width(), Parent->fontMetrics().horizontalAdvance( Parent->text() ) + 18 );
        // ⑦ 위아래 보기는 짝마다 지운 줄 바로 아래에 넣은 줄이 온다.
        FileHistoryPage Versions( Id, {}, "src/gridView.hpp", nullptr ); Versions.show(); QTRY_VERIFY_WITH_TIMEOUT( Versions.CurrentDiff().has_value(), Wait ); const auto Content = BuildDiff( *Versions.CurrentDiff(), Settings(), false, MakeContext( {} ) ); const auto Laid = Content->Rows( DiffView::Mode::Unified ); QStringList Order; for( const auto& Item : Laid->rows_ ) if( Item.kind_ == DiffRow::Kind::Hunk ) Order.append( "/" ); else if( Item.kind_ == DiffRow::Kind::Removed ) Order.append( QString::number( Item.old_ + 1 ) + '-' ); else if( Item.kind_ == DiffRow::Kind::Added ) Order.append( QString::number( Item.new_ + 1 ) + '+' );
        QCOMPARE( Order.join( ' ' ), QStringLiteral( "/ 17- 17+ 18+ 19+ 20- 22+ 23+ / 35- 38+ 36- 39+ 40+ 41+" ) );
    }

    // ---- 시안과 견줄 그림
    void boards()
    {
        if( qEnvironmentVariable( "HC_GIT_UI_CAPTURE" ).isEmpty() ) QSKIP( "HC_GIT_UI_CAPTURE 가 있을 때만 그린다" );
        const auto Id = Repository::Open( photo_.path_, Settings(), MakeContext( {} ) ).Value()->Info().id_;
        RepositoryRegistry::Shared().NoteOpened( Id, { photo_[ "1b7c3d8" ], "v1.4.0", "refs/tags/v1.4.0", QDateTime::currentDateTimeUtc() } );
        for( const auto Look : { Scheme::Light, Scheme::Dark } ) {
            fm::style::ThemeManager::instance().setScheme( Look );
            {
                auto Page = history( photo_.path_ ); QVERIFY( settled( *Page ) );
                auto* Split = Page->findChild<QSplitter*>(); Split->setSizes( { 385, Split->height() - 386 } );
                auto* List = child<RowList>( *Page, "hc.git.history.commits" ); List->SelectRow( 1 ); QTRY_VERIFY_WITH_TIMEOUT( Page->CurrentDiff() && Page->CurrentDiff()->new_.commit_ == photo_[ "b81f0d2" ], Wait );
                List->setFocus(); capture( *Page, "history" );
                List->SelectRow( modelOf( *Page, "hc.git.history.commits" )->Find( photo_[ "e07a3c5" ] ) ); QTRY_VERIFY_WITH_TIMEOUT( Page->CurrentDiff() && Page->CurrentDiff()->new_.commit_ == photo_[ "e07a3c5" ], Wait ); capture( *Page, "merge" );
                Page->resize( 470, 600 ); capture( *Page, "narrow" );
            }
            {
                FileHistoryPage Page( Id, {}, "src/gridView.hpp", nullptr ); Page.resize( 948, 760 ); Page.show();
                auto* List = child<RowList>( Page, "hc.git.fileHistory.versions" ); QTRY_COMPARE_WITH_TIMEOUT( List->model()->rowCount(), 4, Wait ); List->setFocus();
                auto* Split = Page.findChild<QSplitter*>(); Split->setSizes( { 192, Split->height() - 193 } );
                QTRY_VERIFY_WITH_TIMEOUT( Page.findChild<DiffCanvas*>()->isVisible() && Page.findChild<DiffCanvas*>()->Changes() > 0, Wait ); capture( Page, "file" );
                Page.resize( 470, 600 ); capture( Page, "file-narrow" );
            }
            {
                std::unique_ptr<DiffView> View( MakeDiffView() ); View->resize( 946, 750 ); View->show();
                View->Show( { Id, { DiffSide::Kind::Commit, photo_[ "1b7c3d8" ], "src/view.cpp", "v1.4.0" }, { DiffSide::Kind::WorkFile, {}, "src/view.cpp", QStringLiteral( "현재" ) } } );
                auto* Canvas = View->findChild<DiffCanvas*>(); QTRY_COMPARE_WITH_TIMEOUT( Canvas->Changes(), 4, Wait ); capture( *View, "diff" );
                View->SetMode( DiffView::Mode::Unified ); QTRY_COMPARE_WITH_TIMEOUT( Canvas->Mode(), DiffView::Mode::Unified, Wait ); capture( *View, "diff-unified" );
                View->SetMode( DiffView::Mode::Content ); QTRY_COMPARE_WITH_TIMEOUT( Canvas->Mode(), DiffView::Mode::Content, Wait ); capture( *View, "diff-content" );
                View->SetMode( DiffView::Mode::SideBySide ); QTRY_COMPARE_WITH_TIMEOUT( Canvas->Mode(), DiffView::Mode::SideBySide, Wait ); View->resize( 470, 500 ); capture( *View, "diff-narrow" );
            }
            {
                OpenCommitRequest Request; Request.path_ = photo_.path_ + "/src"; auto Dialog = dialog( Request ); QVERIFY( confirmed( *Dialog, photo_[ "4c9e17b" ] ) );
                QTRY_VERIFY_WITH_TIMEOUT( child<RowList>( *Dialog, "hc.git.openCommit.history" )->model()->rowCount() > 100, Wait );
                type( *Dialog, "v1.4.0" ); QVERIFY( confirmed( *Dialog, photo_[ "1b7c3d8" ] ) ); Dialog->resize( 960, Dialog->sizeHint().height() ); QTest::qWait( 400 ); capture( *Dialog, "open" );
            }
        }
    }
};

int main( int Argc, char** Argv )
{
    // 실제 설정과 등록부를 건드리지 않는다. 신뢰와 최근 커밋도 이 폴더에만 적힌다.
    QTemporaryDir Profile( QDir::temp().filePath( QStringLiteral( "hc-git-ui-profile-XXXXXX" ) ) );
    if( !Profile.isValid() ) return 1;
    qputenv( "QT_QPA_PLATFORM", "offscreen" ); qputenv( "QT_QPA_FONTDIR", "C:/Windows/Fonts" );
    qputenv( "HC_GIT_RUNTIME_DIR", Profile.filePath( "runtime" ).toUtf8() );
    QStandardPaths::setTestModeEnabled( true );
    auto Switch = "--config-dir=" + Profile.path().toLocal8Bit();
    QList<char*> Args{ Argv[ 0 ], Switch.data(), nullptr }; int Count = 2;
    QApplication App( Count, Args.data() );
    if( hc::settings::Paths().directory_ != Profile.path() ) return 2;
    fm::style::ThemeManager::instance().install( App );
    hc::tests::CaptureFonts Fonts( true, 15 );
    GitUi Tests;
    return QTest::qExec( &Tests, Argc, Argv );
}
#include "tstGitUi.moc"
