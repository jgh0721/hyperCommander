#pragma once

/// UIs
#include "workspacesUi.hpp"
#include "HyperCommander/UIs/Components/documentPage.hpp"
#include "HyperCommander/UIs/tabTransfer.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QScreen>
#include <QScopedValueRollback>
#include <QThread>

#include <QMessageBox>

namespace hc::document
{
// 전송이 지연된 상태와 보관 실패를 재현한다. 실제 파일과 뷰어에는 시험 폴더만 쓴다.
struct DocumentTabProbe
{
    static bool FirstEditDuringPark( DocumentTab* Tab )
    {
        // ParkAll 접수 뒤, 뷰어가 park를 꺼내기 직전에 들어온 입력이다. 호스트의 화면 갱신을 기다리지 않는다.
        const auto Edit = Tab->surface_->SendDocument( { { "action", "replaceText" }, { "documentId", Tab->document_ },
            { "text", "first during park" } } );
        return Edit.HasValue() && Tab->park( false );
    }
    static quint64 WaitForParkReply( DocumentTab* Tab )
    {
        // 뷰어는 보관을 마쳤지만 UI의 pump가 아직 돌지 않은 순간을 만든다.
        QElapsedTimer Time;
        Time.start();
        while( Time.elapsed() < 5000 )
        {
            const auto Info = Tab->Details();
            if( Info.HasDocumentState( Tab->operation_ ) )
                return Info.commandSequence_ == Tab->operation_ && Info.documentReply_["parked"].toBool()
                    && Info.documentReply_["dirty"].toBool() ? Tab->operation_ : 0;
            QThread::msleep( 5 );
        }
        return 0;
    }
    static bool OtherSession( DocumentTabs* Tabs, DocumentTab* Tab )
    {
        QScopedValueRollback<QString> Other( Tab->session_, QStringLiteral( "other-session" ) );
        return Tabs->CheckpointForShutdown();
    }
    static bool MissingReply( DocumentTabs* Tabs, DocumentTab* Tab )
    {
        QScopedValueRollback<quint64> Future( Tab->operation_, ~quint64( 0 ) );
        return Tabs->CheckpointForShutdown();
    }
    static void Disconnect( DocumentTab* Tab )
    {
        Tab->session_.clear();
        Tab->failure( "host-exited" );
    }
    static void FailAndDelay( DocumentTab* Failed, DocumentTab* Slow )
    {
        Failed->blocked_ = true;
        Slow->lastCommand_ = ~quint64( 0 );
    }
    static void Release( DocumentTab* Slow ) { Slow->lastCommand_ = 0; }
};
}

namespace hc::tests
{
class DocumentHarness : public WorkspaceHarness
{
  public:
    explicit DocumentHarness( QMainUI* Main ) : WorkspaceHarness( Main ) { GuardDialogs(); }
    bool Start()
    {
        const auto Id = Add( "Paper", PanelLayout::Preset::SideBySide, { "docs", "view" } );
        return !Id.isEmpty() && Put( Path( "docs/b.txt" ), "b" ) && Put( Path( "docs/c.txt" ), "c" )
            && Manager()->Switch( Id ) && Ready();
    }
    CDocumentPage* OpenFile( const QString& Name )
    {
        auto* Command = TyStCommandMgr::GetInstance()->Bridge()->Action( "hc.tab.openDocument" );
        if( !QTest::qWaitFor( [&] { return Focus( 0, Name ) && Command && Command->isEnabled(); }, 5000 )
            || !Run( "hc.tab.openDocument" ) ) return nullptr;
        return QTest::qWaitFor( [&] {
            auto* Page = At( 1 )->Document();
            return Page && Page->Title() == Name && Page->CurrentState() == CDocumentPage::State::Open && !Page->Document()->Busy();
        }, 20000 ) ? At( 1 )->Document() : nullptr;
    }
    static bool Edit( CDocumentPage* Page, const QString& Text )
    {
        return Page && Page->Document()->Send( { { "action", "replaceText" }, { "text", Text } } )
            && QTest::qWaitFor( [Page] { return Page->Dirty() && !Page->Document()->Busy(); }, 8000 );
    }
};

inline void DocumentRetireUi( QMainUI* Main )
{
    DocumentHarness H( Main );
    QVERIFY( H.Start() );
    auto* Right = H.At( 1 );
    auto* A = H.OpenFile( "in-docs.txt" );
    QVERIFY( H.Edit( A, "approved" ) );
    auto* B = H.OpenFile( "b.txt" );
    QVERIFY( B );
    QPointer<hc::document::DocumentTab> Known = A->Document(), Late = B->Document();
    QPointer<QDialog> Before;
    QTimer Answer;
    int Asked = 0;
    bool During = true;
    QObject::connect( &Answer, &QTimer::timeout, Main, [&] {
        auto* Dialog = qobject_cast<ui::workspace::CWorkspaceDeleteDialog*>( SettledDialog( Before ) );
        if( !Dialog ) return;
        // 첫 창이 떠 있는 동안 묻지 않은 문서를 고친다. 고친 것이 보인 뒤에 답한다.
        if( std::exchange( During, false ) ) Late->Send( { { "action", "replaceText" }, { "text", "seen edit" } } );
        if( !Late->Dirty() ) return;
        ++Asked;
        Dialog->accept();
    } );
    Answer.start( 50 );
    // 그 문서는 다시 묻고, 둘 다 버리겠다고 하면 둘 다 닫는다. 더 고친 것이 없으면 되묻지 않는다.
    QCOMPARE( Right->CloseTabs( Right->TabIds().mid( 1 ) ), 2 );
    QCOMPARE( Asked, 2 );
    QTRY_VERIFY_WITH_TIMEOUT( !Known && !Late, 15000 );
    QCOMPARE( Right->TabCount(), 1 );
    for( const auto& [Name, Text] : { std::pair{ "docs/in-docs.txt", "synthetic" }, std::pair{ "docs/b.txt", "b" } } )
    {
        QFile File( H.Path( Name ) );
        QVERIFY( File.open( QIODevice::ReadOnly ) );
        QCOMPARE( File.readAll(), QByteArray( Text ) );
    }

    // 버리겠다고 한 문서라도 답한 뒤에 들어온 편집은 버리지 않고 탭으로 되돌린다.
    A = H.OpenFile( "in-docs.txt" );
    QVERIFY( H.Edit( A, "approved" ) );
    Known = A->Document();
    Late = Known;
    Asked = 0;
    QCOMPARE( Right->CloseTabs( Right->TabIds().mid( 1 ) ), 1 );
    QCOMPARE( Asked, 1 );
    QVERIFY( Known && Known->Send( { { "action", "replaceText" }, { "text", "after answer" } } ) );
    QTRY_VERIFY_WITH_TIMEOUT( Known && Right->Document() && Right->Document()->Document() == Known && Known->Dirty() && !Known->Busy(), 15000 );
    QCOMPARE( Right->TabCount(), 2 );
    QCOMPARE( Right->CloseTabs( Right->TabIds().mid( 1 ) ), 1 );
    QCOMPARE( Asked, 2 );
    QTRY_VERIFY_WITH_TIMEOUT( !Known, 15000 );

    // 묻지 않은 문서에 마지막 답 뒤에 편집이 들어와도 같다.
    A = H.OpenFile( "in-docs.txt" );
    QVERIFY( H.Edit( A, "approved" ) );
    Late = A->Document();
    B = H.OpenFile( "b.txt" );
    QVERIFY( B );
    const QPointer<hc::document::DocumentTab> Fresh = B->Document();
    Asked = 0;
    QCOMPARE( Right->CloseTabs( Right->TabIds().mid( 1 ) ), 2 );
    QCOMPARE( Asked, 1 );
    Answer.stop();
    Late = Fresh;
    QVERIFY( Late && Late->Send( { { "action", "replaceText" }, { "text", "late edit" } } ) );
    QTRY_VERIFY_WITH_TIMEOUT( Late && Right->Document() && Right->Document()->Document() == Late && Late->Dirty(), 12000 );
    QCOMPARE( Right->TabCount(), 2 );
    QVERIFY( Right->Document()->Save() );
    QTRY_VERIFY( !Late->Dirty() );
    QFile Original( H.Path( "docs/b.txt" ) );
    QVERIFY( Original.open( QIODevice::ReadOnly ) );
    QCOMPARE( Original.readAll(), QByteArray( "late edit" ) );
    Original.close();
    QVERIFY( H.Edit( Right->Document(), "lost" ) );
    hc::document::DocumentTabProbe::Disconnect( Late );
    int Prompts = 0;
    QTimer Close;
    QObject::connect( &Close, &QTimer::timeout, Main, [&] {
        auto* Box = qobject_cast<QMessageBox*>( SettledDialog( Before ) );
        if( !Box || !Box->text().contains( "되살릴 수 없습니다" ) ) return;
        if( auto* Button = Box->button( ++Prompts == 1 ? QMessageBox::Cancel : QMessageBox::Discard ) ) Button->click();
    } );
    Close.start( 50 );
    Right->RequestCloseTab( Right->CurrentTabIndex() );
    QCOMPARE( Prompts, 1 );
    QVERIFY( Late && Late->Dirty() );
    Right->RequestCloseTab( Right->CurrentTabIndex() );
    QCOMPARE( Prompts, 2 );
    QTRY_VERIFY( !Late && Right->TabCount() == 1 );
    Close.stop();
    auto* Clean = H.OpenFile( "c.txt" );
    QVERIFY( Clean );
    auto* Changed = H.OpenFile( "in-docs.txt" );
    QVERIFY( H.Edit( Changed, "stored draft" ) );
    QPointer<hc::document::DocumentTab> Missing = Clean->Document();
    QPointer<hc::document::DocumentTab> Held = Changed->Document();
    auto* Tabs = Main->findChild<hc::document::DocumentTabs*>();
    QVERIFY( Tabs );
    QSignalSpy Done( Tabs, &hc::document::DocumentTabs::parkFinished );
    Right->ActivateTab( 0 );
    QVERIFY( Tabs->ParkAll() );
    QTRY_VERIFY_WITH_TIMEOUT( !Done.isEmpty(), 15000 );
    QCOMPARE( Missing->CurrentState(), CDocumentPage::State::Parked );
    QCOMPARE( Held->CurrentState(), CDocumentPage::State::Parked );
    QVERIFY( !Missing->Dirty() && Missing->Known() && !Missing->SessionId().isEmpty() && Held->Dirty() );
    Tabs->Resume();
    QVERIFY( QFile::remove( H.Path( "docs/c.txt" ) ) );
    // 둘 다 깨끗하다고 기록돼도 실제 보관본을 가진 탭만 원래 편집 내용으로 되돌린다.
    Held->RestoreDirty( false );
    QCOMPARE( Right->CloseTabs( Right->TabIds().mid( 1 ) ), 2 );
    QTRY_VERIFY_WITH_TIMEOUT( !Missing && Held && Right->Document() && Right->Document()->Document() == Held
        && Held->Dirty() && Held->Running() && !Held->Busy(), 20000 );
    QCOMPARE( Right->TabCount(), 2 );
    const auto Copy = H.Path( "saved-draft.txt" );
    QVERIFY( Held->SaveAs( Copy ) );
    QTRY_VERIFY( !Held->Dirty() );
    QFile Draft( Copy );
    QVERIFY( Draft.open( QIODevice::ReadOnly ) );
    QCOMPARE( Draft.readAll(), QByteArray( "stored draft" ) );
}

inline void DocumentShutdownUi( QMainUI* Main )
{
    DocumentHarness H( Main );
    QVERIFY( H.Start() );
    auto* A = H.OpenFile( "in-docs.txt" );
    QVERIFY( A && !A->Dirty() );
    auto* Tabs = Main->findChild<hc::document::DocumentTabs*>();
    QVERIFY( Tabs && A->Document()->Parkable() );
    auto* First = A->Document();
    qint64 Longest = 0;
    for( int I = 0; I < 20; ++I )
    {
        // 앞선 편집의 표시가 남아 있어도 통과하지 않도록 매번 원본 상태에서 시작한다.
        if( I )
        {
            QVERIFY( A->Undo() );
            QTRY_VERIFY( !A->Dirty() && !First->Busy() );
        }
        const auto Sent = First->Send( { { "action", "replaceText" }, { "text", QString( "first-%1" ).arg( I ) } } );
        QVERIFY( Sent && !A->Dirty() );
        QElapsedTimer Elapsed;
        Elapsed.start();
        QVERIFY( Tabs->CheckpointForShutdown() );
        Longest = qMax( Longest, Elapsed.elapsed() );
        const auto Saved = H.At( 1 )->CaptureWorkspace( H.At( 1 )->ToolTab( A ) ).tabs_.first();
        QVERIFY( Saved.view_["hc.document.dirty"].toBool() && !workspace::ViewerSessionOf( Saved ).isEmpty() );
        const auto Observed = First->Details();
        QVERIFY( Observed.commandSequence_ > Sent && Observed.documentStateSequence_ > Sent );
        QVERIFY( Observed.documentState_["documents"].toArray().at( 0 ).toObject()["view"].toObject()["checkpointCurrent"].toBool() );
    }
    qInfo() << "first edit checkpoint x20, max ms" << Longest;
    QVERIFY( Longest <= 1000 );
    // Windows가 종료를 취소하면 같은 뷰어에서 계속 고친다.
    const auto Prior = First->Send( { { "action", "checkpoint" } } );
    QVERIFY( Prior );
    const auto Edit = First->Send( { { "action", "replaceText" }, { "text", "last revision" } } );
    QVERIFY( Edit > Prior );
    bool Reentered = false;
    QTimer Timer;
    QObject::connect( &Timer, &QTimer::timeout, Main, [&] { Reentered = true; } );
    Timer.start( 0 );
    QElapsedTimer Time;
    Time.start();
    const auto Done = Tabs->CheckpointForShutdown();
    Timer.stop();
    qInfo() << "end session checkpoint ms" << Time.elapsed() << "finished" << Done;
    QVERIFY( !Reentered && Time.elapsed() <= 1000 && Done );
    const auto Report = First->Details();
    QVERIFY( Report.commandSequence_ > Edit && Report.documentStateSequence_ > Edit );
    QVERIFY( Report.documentState_["documents"].toArray().at( 0 ).toObject()["view"].toObject()["checkpointCurrent"].toBool() );
    auto* B = H.OpenFile( "b.txt" );
    QVERIFY( H.Edit( B, "slow" ) );
    auto* Slow = B->Document();
    QPointer<QDialog> Before;
    QTimer Answer;
    QStringList Asked;
    QObject::connect( &Answer, &QTimer::timeout, Main, [&] {
        auto* Dialog = qobject_cast<QMessageBox*>( SettledDialog( Before ) );
        if( !Dialog ) return;
        Asked.append( Dialog->text() );
        for( auto* Button : Dialog->buttons() )
            if( Button->text().startsWith( "지금 끝내기" ) ) { Button->click(); return; }
        Dialog->reject();
    } );
    Answer.start( 50 );
    QVERIFY( Tabs->ParkAll() );
    hc::document::DocumentTabProbe::FailAndDelay( First, Slow );
    QTRY_VERIFY_WITH_TIMEOUT( Asked.size() >= 2 && !Tabs->Parking(), 14000 );
    Answer.stop();
    hc::document::DocumentTabProbe::Release( Slow );
    QCOMPARE( Asked.size(), 2 );
    QVERIFY( Asked.first().contains( "b.txt" ) && !Asked.first().contains( "in-docs.txt" ) );
    QVERIFY( Asked.last().contains( "in-docs.txt" ) && !Asked.last().contains( "b.txt" ) );
    QVERIFY( Main->isVisible() && A->Dirty() && B->Dirty() && First->Running() && Slow->Running() );
    QVERIFY( A->Save() && B->Save() );
    QTRY_VERIFY( !A->Dirty() && !B->Dirty() );
    QTRY_VERIFY( !Slow->Busy() && Slow->Parkable() );
    QSignalSpy Parked( Tabs, &hc::document::DocumentTabs::parkFinished );
    QVERIFY( Tabs->ParkAll() );
    const auto Session = Slow->SessionId();
    QVERIFY( hc::document::DocumentTabProbe::FirstEditDuringPark( Slow ) );
    const auto Operation = hc::document::DocumentTabProbe::WaitForParkReply( Slow );
    QVERIFY( Operation && !B->Dirty() );
    QVERIFY( !hc::document::DocumentTabProbe::OtherSession( Tabs, Slow ) );
    QVERIFY( !B->Dirty() );
    Time.restart();
    QVERIFY( !hc::document::DocumentTabProbe::MissingReply( Tabs, Slow ) );
    const auto Wait = Time.elapsed();
    QVERIFY( Wait >= 900 && Wait <= 1000 && !B->Dirty() );
    // WM_ENDSESSION 재시도처럼 다시 확인한다. 이미 보관한 뷰어에는 새 명령을 보내지 않는다.
    Time.restart();
    QVERIFY( Tabs->CheckpointForShutdown() );
    qInfo() << "park pending timeout ms" << Wait << "retry ms" << Time.elapsed();
    QVERIFY( Time.elapsed() <= 1000 && Parked.isEmpty() && Slow->Running() );
    const auto Early = H.At( 1 )->CaptureWorkspace( H.At( 1 )->ToolTab( B ) ).tabs_.first();
    QVERIFY( Early.view_["hc.document.dirty"].toBool() );
    QCOMPARE( workspace::ViewerSessionOf( Early ), Session );
    QCOMPARE( Slow->Details().commandSequence_, Operation );
    QTRY_VERIFY_WITH_TIMEOUT( !Parked.isEmpty(), 15000 );
    QCOMPARE( B->CurrentState(), CDocumentPage::State::Parked );
    const auto Captured = H.At( 1 )->CaptureWorkspace( H.At( 1 )->ToolTab( B ) ).tabs_.first();
    QVERIFY( Captured.view_["hc.document.dirty"].toBool() && !workspace::ViewerSessionOf( Captured ).isEmpty() );
    Tabs->Resume();
}

inline void DocumentCollisionUi( QMainUI* Main )
{
    DocumentHarness H( Main );
    QVERIFY( H.Start() );
    QPointer<CDocumentPage> Clean = H.OpenFile( "b.txt" );
    QVERIFY( Clean );
    auto* A = H.OpenFile( "in-docs.txt" );
    QVERIFY( H.Edit( A, "first" ) );
    const auto Overwrite = [&]( const QString& Name ) {
        return A->Document()->Send( { { "action", "saveAs" }, { "path", H.Path( "docs/" + Name ) }, { "overwrite", true } } );
    };
    QVERIFY( Overwrite( "b.txt" ) );
    QTRY_VERIFY_WITH_TIMEOUT( A->Title() == "b.txt" && !A->Dirty() && !Clean, 12000 );
    auto* Tabs = Main->findChild<hc::document::DocumentTabs*>();
    QVERIFY( Tabs );
    QTRY_VERIFY( !Tabs->ClosingDocuments() );
    auto* C = H.OpenFile( "c.txt" );
    QVERIFY( H.Edit( C, "other draft" ) && H.Edit( A, "second" ) );
    QVERIFY( Overwrite( "c.txt" ) );
    QTRY_VERIFY_WITH_TIMEOUT( A->Title() == "c.txt" && !A->Dirty(), 12000 );
    QVERIFY( H.Edit( A, "new draft" ) );
    auto* Right = H.At( 1 );
    QCOMPARE( Right->TabCount(), 3 );
    QVERIFY( A->Dirty() && C->Dirty() && A->Document()->SessionId() != C->Document()->SessionId() );
    QSignalSpy Done( Tabs, &hc::document::DocumentTabs::parkFinished );
    QVERIFY( Tabs->ParkAll() );
    QTRY_VERIFY_WITH_TIMEOUT( !Done.isEmpty(), 15000 );
    QCOMPARE( A->CurrentState(), CDocumentPage::State::Parked );
    QCOMPARE( C->CurrentState(), CDocumentPage::State::Parked );
    const auto Saved = Right->CaptureWorkspace();
    QCOMPARE( Saved.tabs_.size(), 3 );
    const auto One = Saved.tabs_.at( Right->ToolTab( A ) ), Two = Saved.tabs_.at( Right->ToolTab( C ) );
    QVERIFY( H.Manager()->Switch( H.home_ ) );
    // 마친 실행의 화면은 숨기고 같은 위치·다른 세션인 두 탭을 저장 정보로 다시 만든다.
    A->Document()->Retire();
    C->Document()->Retire();
    Tabs->Resume();
    QWidget Frame( Main );
    Frame.resize( 650, 450 );
    Frame.show();
    bool Existing = false;
    auto* First = CDocumentPage::Restore( *Tabs, One, &Frame, &Existing );
    QVERIFY( First && !Existing );
    auto* Second = CDocumentPage::Restore( *Tabs, Two, &Frame, &Existing );
    QVERIFY( Second && !Existing && First != Second );
    int Order = 0;
    for( auto* Page : { First, Second } )
    {
        Page->resize( Frame.size() );
        Page->show();
        QTRY_VERIFY_WITH_TIMEOUT( Page->Document()->Running() && !Page->Document()->Busy() && Page->Dirty(), 20000 );
        const auto Path = H.Path( QString( "draft-%1.txt" ).arg( ++Order ) );
        QVERIFY( Page->SaveAs( Path ) );
        QTRY_VERIFY_WITH_TIMEOUT( !Page->Dirty(), 12000 );
        QFile Copy( Path );
        QVERIFY( Copy.open( QIODevice::ReadOnly ) );
        QCOMPARE( Copy.readAll(), Order == 1 ? QByteArray( "new draft" ) : QByteArray( "other draft" ) );
    }
}

inline void DocumentLookUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    H.GuardDialogs();
    const auto Text = QStringLiteral(
        "# PhotoNote 1.5 사용 안내\r\n\r\nPhotoNote는 이 PC의 사진을 앨범으로 묶어\r\n"
        "보여 줍니다. 사진 파일은 옮기지 않습니다.\r\n\r\n## 새로 바뀐 점\r\n\r\n"
        "- HEIC 사진을 바로 엽니다.\r\n- 썸네일을 미리 읽어 스크롤이 부드럽습니다.\r\n"
        "- 캐시 크기를 설정에서 바꿀 수 있습니다.\r\n\r\n## 처음 시작하기\r\n\r\n"
        "1. **폴더 추가**를 누릅니다.\r\n2. 사진이 있는 폴더를 고릅니다.\r\n"
        "3. 앨범 이름을 적고 **만들기**를 누릅니다.\r\n\r\n## 문제가 생기면\r\n\r\n"
        "`설정 › 진단`에서 기록을 저장해 보내 주세요." );
    const auto Docs = H.Path( "Projects/PhotoNote/docs" );
    QVERIFY( QDir().mkpath( Docs + "/그림" ) );
    const QStringList Names{ "README.md", "바뀐 내용.md", "사용 안내.md", "설치 방법.md", "자주 묻는 질문.md", "화면 용어.txt" };
    for( const auto& Name : Names ) QVERIFY( H.Put( Docs + '/' + Name, Text.left( 100 ).toUtf8() ) );
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    ui::workspace::CreateRequest Request;
    Request.name_ = "문서";
    Request.folder_ = Docs;
    Request.kind_ = ui::workspace::Template::Document;
    Request.icon_ = "document";
    const auto Id = Bridge->Workspaces()->Make( Request );
    QVERIFY( !Id.isEmpty() && H.Manager()->Switch( Id ) && H.Ready() );
    const auto Old = Main->saveGeometry();
    const auto Restore = qScopeGuard( [Main, Old] { Main->restoreGeometry( Old ); } );
    Main->showNormal();
    Main->raise();
    Main->activateWindow();
    QVERIFY( QTest::qWaitForWindowActive( Main ) );
    const auto Screen = Main->screen();
    const auto Origin = Screen->geometry().topLeft();
    if( qFuzzyCompare( Screen->devicePixelRatio(), 1.0 ) )
        QVERIFY( SetWindowPos( reinterpret_cast<HWND>( Main->winId() ), nullptr, Origin.x(), Origin.y(), 1920, 1000,
                               SWP_NOZORDER | SWP_NOACTIVATE ) );
    else Main->showMaximized();
    auto* Right = H.At( 1 );
    for( const int File : { 1, 2, 3, 5, 2 } )
    {
        QTRY_VERIFY( H.Focus( 0, Names[File] ) );
        QTRY_VERIFY( Bridge->Action( "hc.tab.openDocument" ) && Bridge->Action( "hc.tab.openDocument" )->isEnabled() );
        QVERIFY( H.Run( "hc.tab.openDocument" ) );
        QTRY_VERIFY_WITH_TIMEOUT( Right->Document() && Right->Document()->Title() == Names[File]
            && Right->Document()->CurrentState() == CDocumentPage::State::Open, 20000 );
    }
    auto* Page = Right->Document();
    QVERIFY( Page->Document()->Send( { { "action", "replaceText" }, { "text", Text } } ) );
    QTRY_VERIFY( Page->Dirty() && !Page->Document()->Busy() );
    const auto Rendered = [Page] {
        const auto Items = Page->Document()->Details().documentState_["documents"].toArray();
        if( Items.isEmpty() ) return false;
        const auto State = Items.first().toObject()["view"].toObject()["markdown"].toObject();
        return State["mode"] == "split" && State["renderedRevision"].toInt( -1 ) >= 0 && State["renderedRevision"] == State["revision"];
    };
    QTRY_VERIFY_WITH_TIMEOUT( Rendered(), 12000 );
    QTest::qWait( 1400 );
    const auto Folder = qEnvironmentVariable( "HC_UI_ARTIFACT_DIR" );
    QVERIFY( !Folder.isEmpty() );
    auto Shot = qFuzzyCompare( Screen->devicePixelRatio(), 1.0 ) ? Screen->grabWindow( 0, 0, 0, 1920, 1000 ) : Screen->grabWindow( 0 );
    QVERIFY( Shot.save( Folder + "/document-look.png" ) );
    qInfo() << "문서 탭" << Shot.size() << Page->Header() << Page->StatusLeft() << Page->StatusRight();
    QCOMPARE( Page->Header(), QString( "사용 안내.md •" ) );
    QVERIFY( Page->StatusLeft().contains( "Markdown" ) && Page->StatusLeft().contains( "CRLF" ) );
    QCOMPARE( Page->StatusRight(), QString( "저장 Ctrl+S" ) );
    auto* Find = Main->findChild<QLineEdit*>( "hc.mainFind" );
    QVERIFY( Find && Find->isEnabled() && Find->placeholderText().contains( "이 문서에서 찾기" ) );
    Find->setFocus();
    Find->setText( "HEIC" );
    QTest::keyClick( Find, Qt::Key_Return );
    QTRY_VERIFY( Page->StatusLeft().startsWith( "줄 8 /" ) );
    QVERIFY( H.At( 0 )->Search().isEmpty() );
    QVERIFY( Page->Save() );
    QTRY_VERIFY_WITH_TIMEOUT( !Page->Dirty(), 20000 );
    // 그림 탭에서는 목록을 검색하지 않는다. 문서로 돌아가면 그 문서의 검색어가 남는다.
    QImage Sample( 20, 20, QImage::Format_ARGB32 );
    Sample.fill( Qt::transparent );
    QVERIFY( Sample.save( H.Path( "photo.png" ) ) );
    auto Picture = H.Tab( "photo.png" );
    Picture.provider_ = "hc.document";
    QVERIFY( Right->InsertTab( Picture, -1, true ) >= 0 );
    QTRY_VERIFY_WITH_TIMEOUT( Right->Document() && Right->Document()->Title() == "photo.png"
        && Right->Document()->Document()->Running() && !Right->Document()->Document()->Busy(), 20000 );
    QTRY_VERIFY( !Find->isEnabled() );
    Right->ActivateTab( Right->ToolTab( Page ) );
    QTRY_VERIFY( Find->isEnabled() && Find->text() == "HEIC" );
    QVERIFY( H.Focus( 0, Names[2] ) );
    QTRY_VERIFY( Find->isEnabled() && Find->text().isEmpty() && Find->placeholderText().contains( "현재 폴더" ) );
}

inline void DocumentTabsUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    H.GuardDialogs();
    QVERIFY( CmpPanel::SupportsDocument( "notes.txt" ) );
    for( const auto* Name : { "setup.exe", "file.zip", "data.7z", "unknown.not-a-document" } )
        QVERIFY( !CmpPanel::SupportsDocument( Name ) );
    const auto Id = H.Add( "Documents", PanelLayout::Preset::SideBySide, { "source", "into" } );
    const auto Other = H.Add( "Other", PanelLayout::Preset::One, { "other" } );
    QVERIFY( H.Put( H.Path( "other/next.txt" ), "original" ) );
    QVERIFY( !Id.isEmpty() && !Other.isEmpty() && H.Manager()->Switch( Id ) && H.Ready() );
    const auto Path = H.Path( "source/in-source.txt" );
    const auto Read = [&] {
        QFile Input( Path );
        return Input.open( QIODevice::ReadOnly ) ? Input.readAll() : QByteArray{};
    };
    auto* Left = H.At( 0 );
    auto* Right = H.At( 1 );
    const auto RunTab = [&]( const QString& Key ) {
        auto* Command = TyStCommandMgr::GetInstance()->Bridge()->Action( Key );
        return Command && QTest::qWaitFor( [Command] { return Command->isEnabled(); }, 5000 ) && H.Run( Key );
    };
    const auto Open = [&] { return H.Focus( 0, "in-source.txt" ) && RunTab( "hc.tab.openDocument" ); };
    QTRY_VERIFY( H.Focus( 0, "in-source.txt" ) );
    QVERIFY( Open() );
    QTRY_VERIFY( Right->Document() );
    QPointer<CDocumentPage> Page = Right->Document();
    QTRY_VERIFY_WITH_TIMEOUT( Page->CurrentState() == CDocumentPage::State::Open, 20000 );
    QCOMPARE( Right->TabCount(), 2 );
    QCOMPARE( Page->Header(), QString( "in-source.txt" ) );
    const auto Process = Page->Document()->Details().host_.processId_;
    QVERIFY( Process );
    QVERIFY( Open() );
    QCOMPARE( Right->TabCount(), 2 );
    QCOMPARE( Right->Document(), Page.data() );
    QVERIFY( !CTabTransfer::CanCopy( Right, Right->CurrentTabIndex() ) );
    QVERIFY( Page->Document()->Send( { { "action", "replaceText" }, { "text", "workspace edit" } } ) );
    QTRY_VERIFY( Page->Dirty() && !Page->Document()->Busy() );
    QCOMPARE( Page->Header(), QString( "in-source.txt •" ) );
    QCOMPARE( Page->StatusRight(), QString( "저장 Ctrl+S" ) );
    QVERIFY( !CTabTransfer::CanCopy( Right, Right->CurrentTabIndex() ) );
    const auto Saved = Right->CaptureWorkspace();
    QCOMPARE( Saved.tabs_.size(), 2 );
    const auto Tab = Saved.tabs_.at( Saved.active_ );
    QCOMPARE( Tab.provider_, QString( "hc.document" ) );
    QVERIFY( !workspace::ViewerSessionOf( Tab ).isEmpty() );
    QCOMPARE( Tab.view_.value( "hc.document.dirty" ), QJsonValue( true ) );
    const auto Session = H.Manager()->Find( Id )->Capture();
    QCOMPARE( Session.panels_.size(), 2 );
    QCOMPARE( Session.panels_.at( 1 ).tabs_.at( 1 ).view_.value( "hc.document.dirty" ), QJsonValue( true ) );
    const auto Clone = H.Manager()->Copy( Id, "DocCopy" );
    QCOMPARE( Clone.panels_.size(), 2 );
    QCOMPARE( Clone.panels_.at( 1 ).tabs_.size(), 1 );
    QVERIFY( workspace::ViewerSessionOf( Clone.panels_.at( 1 ).tabs_.first() ).isEmpty() );
    const auto Decoded = workspace::DecodeTab( workspace::EncodeTab( Tab ) );
    QVERIFY( Decoded && Decoded->provider_ == Tab.provider_ && workspace::SamePlace( Decoded->location_, Tab.location_ ) );
    QCOMPARE( Decoded->view_.value( "hc.document.dirty" ), QJsonValue( true ) );
    QCOMPARE( Read(), QByteArray( "synthetic" ) );
    const auto Folder = qEnvironmentVariable( "HC_UI_ARTIFACT_DIR" );
    if( !Folder.isEmpty() ) Main->screen()->grabWindow( 0 ).save( Folder + "/document-app.png" );
    QVERIFY( H.Manager()->Switch( Other ) && H.Ready() );
    auto* Single = H.At( 0 );
    const auto Error = CTabTransfer::Move( Right, Single, Right->ToolTab( Page ), Single->TabCount() );
    QVERIFY2( Error.isEmpty(), qPrintable( Error ) );
    Single->ActivateTab( Single->ToolTab( Page ) );
    QCOMPARE( Single->Document(), Page.data() );
    QCOMPARE( Page->Document()->Details().host_.processId_, Process );
    QVERIFY( Page->Dirty() );
    QVERIFY( H.Manager()->Switch( Id ) );
    QCOMPARE( H.At( 0 ), Left );
    QVERIFY( Open() );
    QTRY_COMPARE( H.Current(), Other );
    QCOMPARE( Single->Document(), Page.data() );
    QVERIFY( H.Manager()->Switch( Id ) );
    QVERIFY( Page->Save() );
    QTRY_VERIFY_WITH_TIMEOUT( !Page->Dirty() && Read() == "workspace edit", 20000 );
    QVERIFY( H.Manager()->Switch( Other ) );
    QCOMPARE( Single->CaptureWorkspace( Single->ToolTab( Page ) ).tabs_.first().view_.value( "hc.document.dirty" ), QJsonValue( false ) );
    Single->CloseTabAt( Single->ToolTab( Page ) );
    QTRY_VERIFY_WITH_TIMEOUT( !Page && Single->TabCount() == 1, 20000 );
    QVERIFY( H.Focus( 0, "in-other.txt" ) && RunTab( "hc.tab.openDocument" ) );
    QTRY_VERIFY_WITH_TIMEOUT( Single->Document() && Single->Document()->CurrentState() == CDocumentPage::State::Open, 20000 );
    QCOMPARE( Single->Document()->Title(), QString( "in-other.txt" ) );
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    const auto Press = [Main]( WORD Key, bool Control = false ) {
        if( GetForegroundWindow() != reinterpret_cast<HWND>( Main->winId() ) ) return false;
        INPUT Keys[4]{};
        const WORD Codes[]{ VK_CONTROL, Key, Key, VK_CONTROL };
        for( int I = 0; I < 4; ++I )
        {
            Keys[I].type = INPUT_KEYBOARD;
            Keys[I].ki.wVk = Codes[I];
            Keys[I].ki.dwFlags = I >= 2 ? KEYEVENTF_KEYUP : 0;
        }
        // 격리 뷰어가 Ctrl을 읽기 전에 떼지 않도록 누름과 뗌 사이를 띄운다.
        bool Sent = true;
        for( int I = Control ? 0 : 1; I < ( Control ? 4 : 3 ); ++I )
        {
            if( SendInput( 1, Keys + I, sizeof( INPUT ) ) != 1 ) Sent = false;
            QTest::qWait( 40 );
        }
        return Sent;
    };
    // 뒤의 폴더에 파일 작업을 적용하지 않는다.
    Main->raise();
    Main->activateWindow();
    QVERIFY( QTest::qWaitForWindowActive( Main ) );
    auto* First = Single->Document();
    const auto FocusWindow = []() -> HWND {
        GUITHREADINFO Info{ sizeof( GUITHREADINFO ) };
        return GetGUIThreadInfo( 0, &Info ) ? Info.hwndFocus : nullptr;
    };
    const auto FocusPid = []( HWND Window ) {
        DWORD Pid = 0;
        if( Window ) GetWindowThreadProcessId( Window, &Pid );
        return Pid;
    };
    const auto View = [First] {
        const auto Items = First->Document()->Details().documentState_["documents"].toArray();
        return Items.isEmpty() ? QJsonObject{} : Items.first().toObject()["view"].toObject();
    };
    const auto LogKey = [&]( const char* Where ) {
        const auto* Doc = First->Document();
        const auto Report = View();
        qInfo() << Where << "panelKey" << Report["panelKey"].toObject()
                << "hwnd" << quintptr( FocusWindow() ) << "focus pid" << FocusPid( FocusWindow() ) << "host pid" << Doc->Details().host_.processId_
                << "inputFocused" << Report["inputFocused"] << "current" << Single->CurrentTabIndex()
                << "canClose" << Single->CanCloseTab( Single->ToolTab( First ) ) << "busy" << Doc->Busy()
                << "dirty" << Doc->Dirty() << "error" << Doc->Error();
    };
    const auto Focus = [&] {
        First->Document()->Focus();
        LogKey( "focus requested" );
        // 이전 활성화 때의 inputFocused가 남을 수 있다. 호스트 안의 마지막 입력 창이 유지되는지 본다.
        HWND Last = nullptr;
        QElapsedTimer Stable;
        const auto Ready = [&] {
            const auto Now = FocusWindow();
            if( Now != Last || !Now || FocusPid( Now ) != First->Document()->Details().host_.processId_
                || !First->Document()->HasInputFocus() || !View()["inputFocused"].toBool() )
            {
                Last = Now;
                Stable.invalidate();
                return false;
            }
            if( !Stable.isValid() ) Stable.start();
            return Stable.elapsed() >= 200;
        };
        const bool Ok = QTest::qWaitFor( Ready, 5000 );
        LogKey( Ok ? "focus received" : "focus timeout" );
        return Ok;
    };
    QVERIFY( Focus() );
    for( const auto* Name : { "hc.file.rename", "hc.file.copy", "hc.file.move", "hc.file.delete", "hc.clipboard.copy" } )
        if( const auto* Action = Bridge->Action( Name ) ) QTRY_VERIFY( !Action->isEnabled() );
    for( const WORD Code : { VK_F2, VK_F5, VK_F6, VK_F8, int( 'C' ) } )
    {
        QVERIFY( Press( Code, Code == 'C' ) );
        QTest::qWait( 80 );
        QVERIFY( !QApplication::activeModalWidget() && Single->Document() == First );
        QVERIFY( QFileInfo::exists( H.Path( "other/in-other.txt" ) ) );
    }
    QVERIFY( Press( VK_ESCAPE ) );
    QTRY_COMPARE( Single->CurrentTabIndex(), 0 );
    Single->ActivateTab( Single->ToolTab( First ) );
    QVERIFY( Focus() );
    QSignalSpy Switched( First, &CDocumentPage::tabKeyRequested );
    QVERIFY( Press( VK_TAB, true ) );
    if( !QTest::qWaitFor( [Single] { return Single->CurrentTabIndex() == 0; }, 5000 ) )
    {
        LogKey( "Ctrl+Tab timeout" );
        qWarning() << "tabKeyRequested" << Switched.size() << Switched.value( 0 );
        H.Capture( "document-ctrl-tab" );
    }
    QCOMPARE( Single->CurrentTabIndex(), 0 );
    qInfo() << "Ctrl+Tab tabKeyRequested" << Switched.size() << Switched.value( 0 );
    QCOMPARE( Switched.size(), 1 );
    QCOMPARE( Switched.first().first().toInt(), 1 );
    const int Serial = View()["panelKey"].toObject()["serial"].toInt();
    Single->ActivateTab( Single->ToolTab( First ) );
    QVERIFY( Focus() );
    QVERIFY( Press( VK_TAB, true ) );
    QTRY_COMPARE( Single->CurrentTabIndex(), 0 );
    QCOMPARE( Switched.size(), 2 );
    QCOMPARE( Switched.last().first().toInt(), 1 );
    QCOMPARE( View()["panelKey"].toObject()["serial"].toInt(), Serial + 1 );
    Single->ActivateTab( Single->ToolTab( First ) );
    QVERIFY( Focus() );
    QPointer<CDocumentPage> ClosingPage = First;
    QSignalSpy Sent( First, &CDocumentPage::tabKeyRequested );
    QSignalSpy Closed( First, &CDocumentPage::closeRequested );
    QVERIFY( Press( 'W', true ) );
    if( !QTest::qWaitFor( [Single] { return Single->TabCount() == 1; }, 10000 ) )
    {
        if( ClosingPage ) LogKey( "Ctrl+W timeout" );
        qWarning() << "tabKeyRequested" << Sent.size() << "closeRequested" << Closed.size();
        H.Capture( "document-ctrl-w" );
    }
    QCOMPARE( Single->TabCount(), 1 );
    qInfo() << "Ctrl+W tabKeyRequested" << Sent.size() << Sent.value( 0 ) << "closeRequested" << Closed.size();
    QCOMPARE( Sent.size(), 1 );
    QCOMPARE( Sent.first().first().toInt(), 2 );
    QCOMPARE( Closed.size(), 1 );
    QVERIFY( RunTab( "hc.tab.reopen" ) );
    QTRY_VERIFY_WITH_TIMEOUT( Single->Document() && Single->Document()->CurrentState() == CDocumentPage::State::Open, 20000 );
    QVERIFY( !Single->Document()->Dirty() );
    const auto Edit = []( CDocumentPage* Current ) {
        return Current->Document()->Send( { { "action", "replaceText" }, { "text", "temporary" } } )
            && QTest::qWaitFor( [Current] { return Current->Dirty() && !Current->Document()->Busy(); }, 8000 );
    };
    QVERIFY( Edit( Single->Document() ) );
    const auto Changed = [Single] {
        const auto State = Single->CaptureWorkspace();
        return State.tabs_.at( State.active_ ).view_.value( "hc.document.dirty" );
    };
    QCOMPARE( Changed(), QJsonValue( true ) );
    QVERIFY( Single->Document()->Undo() );
    QTRY_COMPARE( Changed(), QJsonValue( false ) );
    QVERIFY( Single->Document()->Redo() );
    QTRY_COMPARE( Changed(), QJsonValue( true ) );
    const auto FirstId = Single->TabIds().at( Single->CurrentTabIndex() );
    Single->ActivateTab( 0 );
    QTRY_VERIFY( H.Focus( 0, "next.txt" ) );
    QVERIFY( RunTab( "hc.tab.openDocument" ) );
    QTRY_VERIFY_WITH_TIMEOUT( Single->Document() && Single->Document()->CurrentState() == CDocumentPage::State::Open, 20000 );
    QVERIFY( Edit( Single->Document() ) );
    const auto SecondId = Single->TabIds().at( Single->CurrentTabIndex() );
    const QStringList Closing{ FirstId, SecondId };
    int Prompts = 0;
    bool Accept = false;
    QPointer<QDialog> Before;
    QTimer Answer;
    QObject::connect( &Answer, &QTimer::timeout, Main, [&] {
        auto* Dialog = qobject_cast<ui::workspace::CWorkspaceDeleteDialog*>( SettledDialog( Before ) );
        if( !Dialog ) return;
        ++Prompts;
        if( Accept ) Dialog->accept(); else Dialog->reject();
    } );
    Answer.start( 50 );
    QCOMPARE( Single->CloseTabs( Closing ), 0 );
    QCOMPARE( Prompts, 1 );
    QVERIFY( !Single->RequestClose() );
    QCOMPARE( Prompts, 2 );
    Bridge->Workspaces()->Delete( Other );
    QCOMPARE( Prompts, 3 );
    QCOMPARE( H.Current(), Other );
    QCOMPARE( Single->TabCount(), 3 );
    for( const auto& Key : Closing ) QVERIFY( Single->Document( Single->FindTab( Key ) )->Dirty() );
    Accept = true;
    QCOMPARE( Single->CloseTabs( Closing ), 2 );
    QCOMPARE( Prompts, 4 );
    Answer.stop();
    QTRY_COMPARE_WITH_TIMEOUT( Main->findChildren<hc::document::DocumentTab*>().size(), 0, 20000 );
    QVERIFY( RunTab( "hc.tab.reopen" ) );
    QTRY_VERIFY_WITH_TIMEOUT( Single->Document() && Single->Document()->CurrentState() == CDocumentPage::State::Open, 20000 );
    QVERIFY( !Single->Document()->Dirty() );
    QCOMPARE( Single->Document()->Title(), QString( "next.txt" ) );
    QFile Original( H.Path( "other/next.txt" ) );
    QVERIFY( Original.open( QIODevice::ReadOnly ) );
    QCOMPARE( Original.readAll(), QByteArray( "original" ) );
    Single->CloseTabAt( Single->CurrentTabIndex() );
    QTRY_COMPARE_WITH_TIMEOUT( Single->TabCount(), 1, 20000 );
    // 삭제를 되돌릴 수 있는 시간 안에 다른 워크스페이스에서 같은 파일을 연다.
    auto Removed = CWorkspaceManager::Blank( "Remove", "document", PanelLayout::Preset::One );
    Removed.panels_.first().tabs_ = { H.Tab( "source" ) };
    QVERIFY( H.Manager()->Add( Removed ) && H.Manager()->Switch( Removed.id_ ) && H.Ready() );
    QVERIFY( Open() );
    QTRY_VERIFY_WITH_TIMEOUT( H.At( 0 )->Document() && H.At( 0 )->Document()->CurrentState() == CDocumentPage::State::Open, 20000 );
    QPointer<CDocumentPage> OldPage = H.At( 0 )->Document();
    QVERIFY( H.Manager()->Switch( Id ) );
    Bridge->Workspaces()->Delete( Removed.id_ );
    QVERIFY( OldPage && !H.Manager()->Find( Removed.id_ ) );
    QVERIFY( Open() );
    QTRY_VERIFY_WITH_TIMEOUT( Right->Document() && Right->Document()->CurrentState() == CDocumentPage::State::Open, 20000 );
    QVERIFY( !OldPage );
    QCOMPARE( Right->Document()->Title(), QString( "in-source.txt" ) );
    Right->CloseTabAt( Right->CurrentTabIndex() );
    QTRY_COMPARE_WITH_TIMEOUT( Right->TabCount(), 1, 20000 );
    QVERIFY( H.Manager()->Switch( Other ) );
    // 아직 한 번도 열지 않은 탭의 보관 상태를 저장 정보만으로 구분한다.
    auto Restored = Tab;
    Restored.view_["hc.document.dirty"] = false;
    const int Clean = Single->InsertTab( Restored, -1, false );
    QVERIFY( Clean > 0 && !Single->Document( Clean ) && !Single->DescribeWork( Clean ).unsaved_ );
    Restored.view_["hc.document.dirty"] = true;
    Restored.location_.root_ = QDir::toNativeSeparators( H.Path( "other/in-other.txt" ) ).toStdString();
    workspace::SetViewerSession( Restored, QUuid::createUuid().toString( QUuid::Id128 ) );
    const int Held = Single->InsertTab( Restored, -1, false );
    QVERIFY( Held > Clean && !Single->Document( Held ) && Single->DescribeWork( Held ).unsaved_ );
    Accept = false;
    Answer.start( 50 );
    QCOMPARE( Single->CloseTabs( Single->TabIds().mid( 1 ) ), 0 );
    QCOMPARE( Prompts, 5 );
    Answer.stop();
    QCOMPARE( Single->TabCount(), 3 );
}
}
