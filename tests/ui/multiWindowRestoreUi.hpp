#pragma once

#include "HyperCommander/UIs/bookService.hpp"
#include "HyperCommander/UIs/cmpPanelBooks.hpp"
#include "HyperCommander/UIs/workspaceList.hpp"
#include "UniqueLibs/workspace/ui/workspaceCreateDialog.hpp"
#include <QPdfWriter>
#include "UniqueLibs/automation/backgroundController.hpp"
#include "UniqueLibs/startupTrace.hpp"
#include "UniqueLibs/workspace/sessionWriter.hpp"
#include "UniqueLibs/workspace/workspaceSettings.hpp"
#include "UniqueLibs/settings/singleInstance.hpp"
#include "UniqueLibs/workspace/taskbarMenu.hpp"
#include "UniqueLibs/workspace/ui/workspaceModel.hpp"
#include <ShlObj.h>
#include <shellapi.h>
#include <wrl/client.h>

inline void WorkspaceRestartSmoke( QMainUI* Main );

namespace hc::tests
{
struct MultiWindowRestore
{
    static void Seed( QMainUI* Main, const QDir& Dir )
    {
        auto& App = Main->Windows();
        QVERIFY( Main->SaveWorkspace() );
        auto& Store = settings::WorkspaceSettings();
        auto Saved = workspace::LoadSession( Store );
        auto Single = Saved.state_;
        Single.windows_.clear();
        Single.implicitWindow_.reset();
        QCOMPARE( workspace::EncodeSession( Single ), Saved.original_ );

        auto* Lead = App.OpenWindow( Main );
        QVERIFY( Lead );
        auto* Previous = Lead->Workspaces()->Current();
        auto* Extra = App.OpenWindow( Lead );
        QVERIFY( Extra );
        const auto Id = Extra->Workspaces()->Current()->Id();
        QCOMPARE( App.Merge( Id, Lead ), Lead );
        QCOMPARE( Lead->Workspaces()->Previous(), Previous );
        auto* Small = App.OpenWindow( Main );
        QVERIFY( Small );
        auto* Closing = App.OpenWindow( Main );
        QVERIFY( Closing );
        const auto Closed = Closing->Workspaces()->Current()->Id();
        Main->showMaximized();
        Small->showMinimized();
        Lead->showNormal();
        Lead->resize( 900, 560 );
        Lead->move( Lead->screen()->availableGeometry().topLeft() + QPoint( 30, 50 ) );
        QVERIFY( Closing->close() );
        App.ShowMain( {}, Lead );
        QTRY_COMPARE( App.Recent(), Lead );
        QVERIFY( Main->SaveWorkspace() );
        QSignalSpy Writes( App.Writer(), &workspace::SessionWriter::saved );
        for( int I = 1; I <= 20; ++I ) Lead->resize( 900 + I, 560 + I );
        QCOMPARE( Writes.size(), 0 );
        QTRY_VERIFY_WITH_TIMEOUT( !Writes.isEmpty(), 6000 );
        QCOMPARE( Writes.size(), 1 );
        QVERIFY( Store.Reload() );
        Saved = workspace::LoadSession( Store );
        const auto& State = Saved.state_;
        QCOMPARE( State.windows_.size(), 3 );
        QCOMPARE( State.windows_.first().current_, Id );
        QCOMPARE( State.windows_.first().previous_, Previous->Id() );
        QCOMPARE( State.windows_.first().position_.frame_.size(), Lead->frameGeometry().size() );
        QCOMPARE( State.current_, Main->Workspaces()->Current()->Id() );
        QCOMPARE( State.closed_.size(), 1 );
        QCOMPARE( State.closed_.first().workspace_.id_, Closed );
        QVERIFY( App.ClosedEntries().isEmpty() );
        QSaveFile Ready( Dir.filePath( "saved.json" ) );
        QVERIFY( Ready.open( QIODevice::WriteOnly ) );
        QCOMPARE( Ready.write( Saved.original_ ), Saved.original_.size() );
        QVERIFY( Ready.commit() );
        // 부모가 이 시험용 프로세스만 강제 종료한다. 정상 종료의 마지막 저장은 거치지 않는다.
        QTest::qWait( 15000 );
        QFAIL( "Parent did not stop the disposable process" );
    }

    static void Boot( QMainUI* Main )
    {
        const auto Mode = qEnvironmentVariable( "HC_MW_RESTORE" );
        if( Mode.isEmpty() ) QSKIP( "Started by multiWindowRestoreUi" );
        const QDir Dir( qEnvironmentVariable( "HC_TEST_CONFIG_DIR" ) );
        if( Mode == "seed" ) return Seed( Main, Dir );
        if( Mode == "update" || Mode == "updated" ) return Update( Main, Dir, Mode == "update" );
        if( Mode == "editing" || Mode == "recover" ) return Papers( Main, Dir, Mode == "editing" );
        if( Mode == "book-seed" || Mode == "book-recover" ) return Books( Main, Dir, Mode == "book-seed" );
        if( Mode == "forward" ) return Forward();
        auto& App = Main->Windows();
        const auto Saved = workspace::LoadSession( settings::WorkspaceSettings() ).state_;
        const bool Missing = Mode == "missing";
        const bool All = Mode == "all" || Missing;
        QTRY_COMPARE_WITH_TIMEOUT( App.All().size(), All ? 3 : 1, 10000 );
        const auto Lead = Mode == "off" ? Saved.current_ : Saved.windows_.first().current_;
        QTRY_COMPARE( App.Recent(), App.Showing( Lead ) );
        QCOMPARE( App.IsFirst( App.Recent() ), !All );
        QCOMPARE( App.List()->Pages().size(), 4 );
        QCOMPARE( App.ClosedEntries().size(), 1 );
        for( const auto& State : Saved.windows_ )
        {
            auto* Window = App.Showing( State.current_ );
            if( Mode == "off" && !State.first_ ) { QVERIFY( !Window ); continue; }
            QVERIFY( Window );
            QTRY_VERIFY( Window->Workspaces()->Current()->IsOpened() );
            QCOMPARE( App.IsFirst( Window ), State.first_ );
            QCOMPARE( Window->isMinimized(), State.minimized_ );
            if( State.first_ && Mode != "one" ) QVERIFY( Window->isMaximized() );
            if( !State.previous_.isEmpty() )
            {
                QVERIFY( Window->Workspaces()->Previous() );
                QCOMPARE( Window->Workspaces()->Previous()->Id(), State.previous_ );
            }
            if( !State.first_ && !State.minimized_ )
            {
                const auto Frame = Window->frameGeometry();
                const auto Expected = State.position_.frame_;
                QVERIFY( Window->screen()->availableGeometry().contains( Frame.center() ) );
                if( Missing ) continue;
                const auto Detail = QString( "frame %1,%2 %3x%4 expected %5,%6 %7x%8" )
                    .arg( Frame.x() ).arg( Frame.y() ).arg( Frame.width() ).arg( Frame.height() )
                    .arg( Expected.x() ).arg( Expected.y() ).arg( Expected.width() ).arg( Expected.height() );
                QVERIFY2( ( Frame.topLeft() - Expected.topLeft() ).manhattanLength() <= 4, qPrintable( Detail ) );
                QVERIFY2( ( Frame.bottomRight() - Expected.bottomRight() ).manhattanLength() <= 4, qPrintable( Detail ) );
            }
        }
        for( auto* Page : App.List()->Pages() ) if( !App.Showing( Page->Id() ) ) QVERIFY( !Page->IsBuilt() );
        QTest::qWait( 250 );
        QCOMPARE( App.Recent(), App.Showing( Lead ) );
        startup::Flush();
        if( Missing )
        {
            QVERIFY( Main->SaveWorkspace() );
            const auto Again = workspace::LoadSession( settings::WorkspaceSettings() ).state_;
            QCOMPARE( Again.windows_.first().position_, Saved.windows_.first().position_ );
            return;
        }
        const auto Out = qEnvironmentVariable( "HC_UI_ARTIFACT_DIR" );
        if( All && !Out.isEmpty() )
        {
            QDir().mkpath( Out );
            int Index = 0;
            for( auto* Window : App.All() )
                QVERIFY( Window->grab().save( QDir( Out ).filePath( QString( "multiWindowRestore-%1-%2.png" )
                    .arg( Window->devicePixelRatioF() ).arg( ++Index ) ) ) );
        }
    }

    static void Start( const QDir& Dir, const QString& Mode, remote::test::Server* Server = nullptr )
    {
        QProcess Child;
        auto Env = QProcessEnvironment::systemEnvironment();
        Env.insert( "HC_TEST_CONFIG_DIR", Dir.absolutePath() );
        Env.insert( "HC_MW_RESTORE", Mode );
        if( Server ) Env.insert( "HC_MW_LOOPBACK_PORT", QString::number( Server->port_ ) );
        if( Mode == "update" ) Env.insert( "HC_RESTART_PHASE", "update" );
        if( Mode.startsWith( "book-" ) )
        {
            Env.insert( "HC_BOOK_COVERS_DIR", Dir.filePath( "covers" ) );
            Env.insert( "HC_COMIC_CACHE_DIR", Dir.filePath( "comic" ) );
        }
        const auto Artifacts = qEnvironmentVariable( "HC_UI_ARTIFACT_DIR", Dir.absolutePath() );
        QDir().mkpath( Artifacts );
        const auto Log = QDir( Artifacts ).filePath( "restore-" + Mode + ".txt" );
        Env.insert( "HC_STARTUP_TRACE", QDir( Artifacts ).filePath( "restore-" + Mode + ".json" ) );
        Child.setProcessEnvironment( Env );
        Child.start( QCoreApplication::applicationFilePath(), { "multiWindowRestoreBootUi", "-o", Log + ",txt" } );
        QVERIFY( Child.waitForStarted( 5000 ) );
        const bool SeedMode = Mode == "seed" || Mode == "editing";
        const auto Sent = Mode + "-shells";
        const auto Received = Mode + "-folders";
        bool Waiting = false;
        QElapsedTimer Elapsed;
        const bool Done = QTest::qWaitFor( [&] {
            // Folder()는 프롬프트가 오기 전에는 저장한 경로다. 서버가 실제 이동 요청을 받기 전에 자식을 닫지 않는다.
            if( Server && Dir.exists( Sent ) && !Dir.exists( Received ) )
            {
                const bool First = !std::exchange( Waiting, true );
                if( First ) Elapsed.start();
                const int App = Server->Count( "line cd /srv/www/app" );
                const int Logs = Server->Count( "line cd /srv/www/app/logs" );
                const int Expected = SeedMode ? 1 : 2;
                const bool Moved = App == Expected && Logs == Expected;
                if( First || Moved ) qInfo() << Mode << "server cd" << App << Logs << "after" << Elapsed.elapsed() << "ms";
                if( Moved )
                {
                    QFile Ack( Dir.filePath( Received ) );
                    if( !Ack.open( QIODevice::WriteOnly ) ) return false;
                }
            }
            return Child.state() == QProcess::NotRunning || ( SeedMode && Dir.exists( "saved.json" ) );
        }, Mode.startsWith( "book-" ) ? 100000 : Server ? 60000 : 25000 );
        if( !Done )
        {
            Child.kill();
            Child.waitForFinished( 5000 );
            QFAIL( qPrintable( "Child timeout: " + Log ) );
        }
        if( SeedMode && Child.state() != QProcess::NotRunning )
        {
            Child.kill();
            QVERIFY( Child.waitForFinished( 5000 ) );
            return;
        }
        QFile File( Log );
        QVERIFY( File.open( QIODevice::ReadOnly ) );
        QVERIFY2( !SeedMode && Child.exitStatus() == QProcess::NormalExit && Child.exitCode() == 0, File.readAll().constData() );
    }

    static void Restart()
    {
        QTemporaryDir Source;
        QVERIFY( Source.isValid() );
        Start( QDir( Source.path() ), "seed" );
        if( QTest::currentTestFailed() ) return;
        QFile Snapshot( Source.filePath( "saved.json" ) );
        QVERIFY( Snapshot.open( QIODevice::ReadOnly ) );
        const auto Bytes = Snapshot.readAll();
        for( const QString Mode : { QStringLiteral( "all" ), QStringLiteral( "off" ), QStringLiteral( "one" ), QStringLiteral( "missing" ) } )
        {
            QTemporaryDir Copy;
            QVERIFY( Copy.isValid() );
            const auto File = settings::ProfileConfig::FileName( Copy.path() );
            QVERIFY( QFile::copy( settings::ProfileConfig::FileName( Source.path() ), File ) );
            settings::JsonStore Store( File, defaults::StoreDefaults(), nullptr, settings::JsonStore::Scope::Standalone,
                                       { { "workspace" }, true, {} } );
            auto Saved = workspace::LoadSession( Store );
            QCOMPARE( Saved.original_, Bytes );
            // 첫 화면 시간은 같은 워크스페이스를 같은 크기로 여는 한 창과 비교한다.
            if( Mode == "one" )
            {
                auto Value = Saved.state_;
                Value.windows_.resize( 1 );
                Value.windows_.first().first_ = true;
                Value.windows_.first().source_.clear();
                QVERIFY( workspace::SaveSession( Store, Saved, Value ) );
            }
            if( Mode == "missing" )
            {
                auto Value = Saved.state_;
                auto& Position = Value.windows_.first().position_;
                Position.work_.screen_ = "unplugged";
                Position.work_.area_.translate( 10000, 0 );
                Position.frame_.translate( 10000, 0 );
                QVERIFY( workspace::SaveSession( Store, Saved, Value ) );
            }
            if( Mode == "off" )
            {
                settings::Repository Options( Copy.path() );
                auto General = Options.Read( settings::Section::General ).toObject();
                auto Values = workspace::ReadSettings( General );
                Values.restoreWindows_ = false;
                workspace::WriteSettings( General, Values );
                QVERIFY( Options.Put( settings::Section::General, General ) && Options.Commit() );
            }
            Start( QDir( Copy.path() ), Mode );
            if( QTest::currentTestFailed() ) return;
        }
    }

    static void Update( QMainUI* Main, const QDir& Dir, bool Before )
    {
        auto& App = Main->Windows();
        if( Before )
        {
            auto* Other = App.OpenWindow( Main );
            QVERIFY( Other );
            auto* Panel = Other->Panels()->At( 0 );
            Panel->RenameTab( Panel->CurrentTabIndex(), "other-update-check", 2 );
            // 업데이트의 실제 닫기·저장·인계 진입점까지 간다. 준비된 패키지가 없으므로 인계는 거절된다.
            WorkspaceRestartSmoke( Main );
            if( QTest::currentTestFailed() ) return;
            QCOMPARE( App.All().size(), 2 );
            QVERIFY( Main->isVisible() && Other->isVisible() );
            // 정상 종료가 덮어쓰기 전 인계 시점 파일을 별도 프로필로 다시 연다.
            QVERIFY( Dir.mkdir( "handoff" ) );
            QVERIFY( QFile::copy( settings::WorkspaceSettings().FileName(),
                                  settings::ProfileConfig::FileName( Dir.filePath( "handoff" ) ) ) );
            return;
        }
        QTRY_COMPARE( App.All().size(), 2 );
        for( auto* Window : App.All() )
        {
            QTRY_VERIFY( Window->Workspaces()->Current()->IsOpened() );
            auto* Left = Window->Panels()->At( 0 );
            const auto Saved = Left->CaptureWorkspace( Left->CurrentTabIndex() );
            QCOMPARE( Saved.tabs_.size(), 1 );
            QCOMPARE( Saved.tabs_.first().name_, App.IsFirst( Window ) ? "update-restart-check" : "other-update-check" );
        }
    }

    static void UpdateRestart()
    {
        QTemporaryDir Root;
        QVERIFY( Root.isValid() );
        Start( QDir( Root.path() ), "update" );
        if( !QTest::currentTestFailed() ) Start( QDir( Root.filePath( "handoff" ) ), "updated" );
    }

    static void RestoreBooks()
    {
        QTemporaryDir Root;
        QVERIFY( Root.isValid() );
        Start( QDir( Root.path() ), "book-seed" );
        if( !QTest::currentTestFailed() ) Start( QDir( Root.path() ), "book-recover" );
    }

    static void Books( QMainUI* Main, const QDir& Dir, bool Before )
    {
        auto& App = Main->Windows();
        auto& Library = books::BookService::Instance();
        const QStringList Names{ "Aster", "Birch" };
        if( Before )
        {
            QVERIFY( Dir.mkdir( "library" ) );
            for( const auto& Name : Names )
            {
                QPdfWriter Pdf( Dir.filePath( "library/" + Name + ".pdf" ) );
                Pdf.setTitle( Name );
                QPainter Paint( &Pdf );
                QVERIFY( Paint.isActive() );
                Paint.drawText( QPoint( 300, 300 ), Name );
                QVERIFY( Paint.end() );
            }
            books::Settings Options;
            Options.folders_.append( books::Folder{ Dir.filePath( "library" ), { books::Kind::Pdf } } );
            QString Error;
            QVERIFY2( Library.Save( Options, Error ), qPrintable( Error ) );
        }
        // 실제 색인으로 다시 찾을 수 있어야 한다. 같은 책을 두 창이 잘못 공유하는 경우도 가려낸다.
        const auto Lookup = [&]( const QString& Name ) {
            for( const auto& Item : Library.Catalog().works_ )
                for( const auto& Part : Item.volumes_ )
                    if( QFileInfo( Part.path_ ).completeBaseName() == Name && Part.availability_ == books::Availability::Ready )
                        return std::pair{ Item, Part };
            return std::pair{ books::Work{}, books::Volume{} };
        };
        for( const auto& Name : Names )
            QVERIFY2( QTest::qWaitFor( [&] { return !Lookup( Name ).second.id_.isEmpty(); }, 15000 ), qPrintable( Name ) );
        QTimer Guard;
        int Asked = 0;
        QObject::connect( &Guard, &QTimer::timeout, Main, [&] {
            if( auto* Box = qobject_cast<QDialog*>( QApplication::activeModalWidget() ) )
            {
                ++Asked;
                Box->reject();
            }
        } );
        Guard.start( 30 );

        const auto Check = [&]( QMainUI* Window, const QString& Name ) {
            QVERIFY( Window );
            QTRY_VERIFY( Window->Workspaces()->Current()->IsOpened() );
            QCOMPARE( Window->Workspaces()->Current()->Name(), Name );
            auto* Left = Window->Panels()->At( 0 );
            auto* Right = Window->Panels()->At( 1 );
            QTRY_VERIFY( BookPanel::Current( Left ) );
            const auto Shelf = BookPanel::Current( Left )->Capture();
            QCOMPARE( Shelf["kind"].toString(), QStringLiteral( "books.shelf" ) );
            QCOMPARE( Shelf["query"].toObject()["text"].toString(), Name );
            QCOMPARE( Right->TabCount(), 2 );
            QCOMPARE( Right->CurrentTabIndex(), 1 );
            QTRY_VERIFY( Right->Document() );
            auto* Reader = Right->Document();
            // 오프스크린에는 별도 뷰어를 붙일 HWND가 없다. Windows에서는 실제로 펼쳐질 때까지 기다린다.
            if( QGuiApplication::platformName() == "offscreen" ) Reader->Document()->hide();
            else
            {
                using State = CDocumentPage::State;
                QVERIFY2( QTest::qWaitFor( [&] {
                    return Reader->CurrentState() == State::Open || Reader->CurrentState() == State::ReadOnly;
                }, 20000 ), qPrintable( Reader->Document()->Error() ) );
            }
            const auto Part = Lookup( Name ).second;
            QTRY_COMPARE( Reader->property( "hc.book.id" ).toString(), Part.id_ );
            QCOMPARE( QFileInfo( QString::fromStdString( Reader->Document()->Location().root_ ) ), QFileInfo( Part.path_ ) );
            const auto Saved = Right->CaptureWorkspace();
            QCOMPARE( Saved.tabs_.size(), 2 );
            QCOMPARE( Saved.tabs_[0].view_["system"].toObject()["kind"].toString(), QStringLiteral( "books.info" ) );
            QCOMPARE( Saved.tabs_[1].view_["hc.book.volumeId"].toString(), Part.id_ );
            QVERIFY( !Saved.tabs_[1].view_["hc.book.title"].toString().isEmpty() );
            QVERIFY( !Right->DescribeWork( 1 ).unsaved_ && !Right->DescribeWork( 1 ).shell_ && Right->UnsavedOf( 1 ).isEmpty() );
            CommandScope Scope( App.Commands(), { App.Commands().For( Window ) } );
            auto* Ui = App.Commands().Workspaces();
            QVERIFY( Ui && Ui->Running( Window->Workspaces()->Current()->Id() ).isEmpty() );
            QVERIFY( Ui->Running().isEmpty() && Ui->ConfirmQuit( true ) );
            QCOMPARE( Asked, 0 );
        };
        if( Before )
        {
            App.ClearClosed();
            for( const auto& Name : Names )
            {
                CWorkspaceUi::CreateRequest Request;
                Request.kind_ = ui::workspace::Template::Books;
                Request.name_ = Name;
                Request.icon_ = "book";
                CommandScope Scope( App.Commands(), { App.Commands().For( Main ) } );
                const auto Id = App.Commands().Workspaces()->Make( Request );
                QVERIFY( !Id.isEmpty() );
                auto* Window = Main;
                if( Name == Names.first() ) QVERIFY( Main->Workspaces()->Switch( Id ) );
                else Window = App.Detach( Id, Main );
                QVERIFY( Window );
                QTRY_VERIFY( Window->Workspaces()->Current()->IsOpened() );
                auto* Left = Window->Panels()->At( 0 );
                auto* Right = Window->Panels()->At( 1 );
                QTRY_VERIFY( BookPanel::Current( Left ) && BookPanel::Current( Right ) );
                BookPanel::Current( Left )->SetSearch( Name );
                const auto [Item, Part] = Lookup( Name );
                BookPanel::Open( Right, Item, Part );
                QVERIFY( Right->Document() );
                Check( Window, Name );
                if( QTest::currentTestFailed() ) return;
            }
            auto* Other = App.Recent( Main );
            QVERIFY( Other );
            const auto Id = Other->Workspaces()->Current()->Id();
            QPointer<CDocumentPage> Original = Other->Panels()->At( 1 )->Document();
            QVERIFY( Other->close() );
            QCOMPARE( Asked, 0 );
            QVERIFY( !App.Showing( Id ) && App.ClosedEntries().isEmpty() );
            auto* Undo = Main->findChild<QAbstractButton*>( "hc.workspace.undo.button" );
            QVERIFY( Undo && Undo->isVisible() );
            Undo->click();
            QTRY_VERIFY( App.Showing( Id ) );
            Other = App.Showing( Id );
            QVERIFY( Original && Other->Panels()->At( 1 )->Document() == Original );
            Check( Other, Names.last() );
            if( QTest::currentTestFailed() ) return;
            QVERIFY( Other->close() );
            QCOMPARE( Asked, 0 );
            QCursor::setPos( Main->mapToGlobal( Main->rect().center() ) );
            QTRY_VERIFY_WITH_TIMEOUT( !App.ClosedEntries().isEmpty() && !Original, 15000 );
            const auto Token = App.ClosedEntries().first().id_;
            Other = App.Reopen( Token, Main );
            QVERIFY( Other && App.ClosedEntries().isEmpty() );
        }
        QTRY_COMPARE( App.All().size(), 2 );
        for( auto* Window : App.All() )
        {
            Check( Window, App.IsFirst( Window ) ? Names.first() : Names.last() );
            if( QTest::currentTestFailed() ) return;
        }
        if( Before ) QVERIFY( Main->SaveWorkspace() );
    }

    static void Documents()
    {
        QTemporaryDir Root;
        QVERIFY( Root.isValid() );
        remote::test::Server Server;
        Server.key_ = Root.filePath( "host.key" );
        QVERIFY( Server.Start( "shell-design" ) );
        Start( QDir( Root.path() ), "editing", &Server );
        if( QTest::currentTestFailed() ) return;
        QTRY_COMPARE_WITH_TIMEOUT( Server.Count( "shell-open" ), 2, 5000 );
        Start( QDir( Root.path() ), "recover", &Server );
        if( QTest::currentTestFailed() ) return;
        QTRY_COMPARE_WITH_TIMEOUT( Server.Count( "shell-open" ), 4, 5000 );
        for( const auto& Folder : { QByteArray( "/srv/www/app" ), QByteArray( "/srv/www/app/logs" ) } )
            QTRY_COMPARE_WITH_TIMEOUT( Server.Count( "line cd " + Folder ), 2, 5000 );
    }

    static void Papers( QMainUI* Main, const QDir& Dir, bool Before )
    {
        namespace R = hc::remote::panel;
        auto& App = Main->Windows();
        auto& Options = settings::AppSettings();
        const int Port = qEnvironmentVariableIntValue( "HC_MW_LOOPBACK_PORT" );
        QVERIFY( Port > 0 );
        if( Before )
        {
            auto Item = remote::profiles::NewItem( "Restore", "127.0.0.1", "dev" );
            Item["port"] = Port;
            Item["auth"] = QJsonArray{ QJsonObject{ { "kind", "password" } } };
            auto Profiles = remote::profiles::Defaults();
            Profiles["items"] = QJsonArray{ Item };
            QVERIFY( Options.Put( settings::Section::Connections, Profiles ) && Options.Commit() );
            QVERIFY( App.OpenWindow( Main ) );
        }
        const auto Profiles = Options.Read( settings::Section::Connections ).toObject();
        const auto Item = Profiles["items"].toArray().at( 0 ).toObject();
        QCOMPARE( Item["port"].toInt(), Port );
        const auto Prefix = "sftp://" + Item["id"].toString() + "/srv/www/app";
        QTimer Answers;
        QObject::connect( &Answers, &QTimer::timeout, Main, [] {
            for( auto* Window : QApplication::topLevelWidgets() )
            {
                auto* Box = qobject_cast<QDialog*>( Window );
                if( !Box || !Box->isVisible() ) continue;
                if( Box->objectName() == "host.unknown" ) Box->accept();
                else if( Box->objectName() == "auth.required" )
                    if( auto* Input = Box->findChild<QLineEdit*>( "remote.input" ) )
                    {
                        QTest::keyClicks( Input, "fixture-password" );
                        Box->accept();
                    }
            }
        } );
        Answers.start( 20 );
        auto& Sessions = R::Sessions::Shared();
        const auto Stop = qScopeGuard( [&] {
            if( auto Client = std::exchange( Sessions.client_, {} ) )
            {
                Client->Wait( Client->Submit( { "shutdown" } ) );
                Client->Stop();
            }
            Sessions.links_.clear();
            Sessions.recent_.clear();
        } );
        if( Before )
        {
            const auto At = R::ParsePath( Prefix );
            QVERIFY( At );
            const auto Id = Item["id"].toString();
            Sessions.Open( Main, Main, settings::Paths().directory_, Profiles, *At, []( const remote::Frame& ) {} );
            QVERIFY2( QTest::qWaitFor( [&] {
                return Sessions.Status( Id ) == R::State::Ready || Sessions.Status( Id ) == R::State::Failed;
            }, 15000 ) && Sessions.Status( Id ) == R::State::Ready, qPrintable( Sessions.links_.value( Id ).code_ ) );
        }
        QTRY_COMPARE( App.All().size(), 2 );
        for( auto* Window : App.All() )
        {
            QTRY_VERIFY( Window->Workspaces()->Current()->IsOpened() );
            App.ShowMain( {}, Window );
            const bool First = App.IsFirst( Window );
            const auto Name = First ? QStringLiteral( "one.md" ) : QStringLiteral( "two.md" );
            const auto Text = "# changed " + Name;
            const auto Folder = First ? Prefix : Prefix + "/logs";
            auto* Left = Window->Panels()->At( 0 );
            auto* Right = Window->Panels()->At( 1 );
            if( Before )
            {
                const QDir Files( Dir.filePath( "papers" ) );
                QVERIFY( Dir.mkpath( "papers" ) && SoloHarness::Put( Files.filePath( Name ), "# original" ) );
                DocumentHarness H( Window );
                H.leave_ = true;
                CommandScope Scope( App.Commands(), { App.Commands().For( Window ) } );
                Left->ChangeCurrentPath( QDir::toNativeSeparators( Files.absolutePath() ), {} );
                QTRY_VERIFY( H.Focus( 0, Name ) );
                QVERIFY2( Left->OpenDocument( H.Grid( 0 )->BaseView()->focusedRow().modelIndex( 0 ) ), qPrintable( Name ) );
            }
            else
            {
                // 그래픽 시험의 최초 파일 목록을 유지한 채로 죽었다. 두 번째 탭을 처음 보면서 복원한다.
                Left->ShowTab( 1 );
                Right->ShowTab( 1 );
            }
            // 복원 기록의 고침 표시만으로는 뷰어가 명령을 받을 수 있는지 알 수 없다.
            QVERIFY2( QTest::qWaitFor( [&] { return Right->Document() != nullptr; }, 20000 ), qPrintable( Name ) );
            auto* Page = Right->Document();
            auto* Tab = Page->Document();
            auto* Surface = Tab->findChild<QtPluginViewerSurface*>();
            QVERIFY2( Surface, qPrintable( Name ) );
            const auto Lifecycle = [&] {
                const auto Records = Tab->Details().documentState_["documents"].toArray();
                return Records.isEmpty() ? QString{} : Records.first().toObject()["lifecycle"].toString();
            };
            const auto Ready = [&] {
                return Surface->IsReady() && Lifecycle() == "ready" && Page->CurrentState() == CDocumentPage::State::Open
                    && !Tab->Busy() && ( Before || Page->Dirty() );
            };
            const auto Status = [&] {
                return QStringLiteral( "%1 state=%2 ready=%3 busy=%4 dirty=%5 lifecycle=%6 error=%7 reply=%8" ).arg( Name )
                    .arg( int( Page->CurrentState() ) ).arg( Surface->IsReady() ).arg( Tab->Busy() ).arg( Page->Dirty() )
                    .arg( Lifecycle(), Tab->Error(), Tab->Details().documentReply_["error"].toString() );
            };
            QVERIFY2( QTest::qWaitFor( Ready, 20000 ), qPrintable( Status() ) );
            QCOMPARE( Page->Title(), Name );
            if( Before )
            {
                QVERIFY2( DocumentHarness::Edit( Page, Text ), qPrintable( Status() ) );
                const auto At = R::ParsePath( Folder );
                QVERIFY( At && Left->OpenTerminal( *At ) );
            }
            else
            {
                const auto Copy = Dir.filePath( "recovered-" + Name );
                QVERIFY2( Page->SaveAs( Copy ), qPrintable( Status() ) );
                QVERIFY2( QTest::qWaitFor( [&] {
                    return !Page->Dirty() && !Tab->Busy() && QFileInfo::exists( Copy );
                }, 15000 ), qPrintable( Status() ) );
                QFile File( Copy );
                QVERIFY( File.open( QIODevice::ReadOnly ) );
                QCOMPARE( File.readAll().trimmed(), Text.toUtf8() );
                QFile Original( Dir.filePath( "papers/" + Name ) );
                QVERIFY( Original.open( QIODevice::ReadOnly ) );
                QCOMPARE( Original.readAll(), QByteArray( "# original" ) );
            }
            QTRY_VERIFY( Left->Terminal() );
            auto* Shell = Left->Terminal();
            QTRY_VERIFY_WITH_TIMEOUT( Shell->CurrentState() != CTerminalPage::State::Opening, 12000 );
            if( !Before && Shell->CurrentState() == CTerminalPage::State::Failed )
            {
                // 저장하지 않은 로그인은 자동으로 묻지 않고 다시 연결을 표시한다.
                QAbstractButton* Again = nullptr;
                for( auto* Button : Shell->findChildren<QAbstractButton*>() )
                    if( Button->isVisible() && Button->text() == CTerminalPage::tr( "다시 연결(&R)" ) ) Again = Button;
                QVERIFY( Again );
                Again->click();
            }
            QTRY_COMPARE_WITH_TIMEOUT( Shell->CurrentState(), CTerminalPage::State::Open, 15000 );
            QTRY_COMPARE_WITH_TIMEOUT( R::Path( Shell->Folder() ), Folder, 5000 );
            QVERIFY( Shell->Running() && !Shell->StatusLeft().isEmpty() );
            if( Before )
            {
                Left->ShowTab( 0 );
                Right->ShowTab( 0 );
                QVERIFY( Shell->Running() );
            }
        }
        const auto Mode = qEnvironmentVariable( "HC_MW_RESTORE" );
        QFile Sent( Dir.filePath( Mode + "-shells" ) );
        QVERIFY( Sent.open( QIODevice::WriteOnly ) );
        Sent.close();
        QTRY_VERIFY_WITH_TIMEOUT( Dir.exists( Mode + "-folders" ), 8000 );
        if( !Before ) return;
        auto* Tabs = App.DocumentsIfCreated();
        QVERIFY( Tabs && Tabs->CheckpointForShutdown() );
        QVERIFY( Main->SaveWorkspace() );
        for( auto* Window : App.All() )
        {
            QVERIFY( Window->Panels()->At( 0 )->Terminal( 1 ) && Window->Panels()->At( 0 )->Terminal( 1 )->Running() );
            QVERIFY( Window->Panels()->At( 1 )->Document( 1 ) && Window->Panels()->At( 1 )->Document( 1 )->Dirty() );
        }
        QSaveFile Ready( Dir.filePath( "saved.json" ) );
        QVERIFY( Ready.open( QIODevice::WriteOnly ) && Ready.commit() );
        QTest::qWait( 15000 );
        QFAIL( "Expected parent to stop the disposable process" );
    }

    using Menu = workspace::TaskbarMenu;
    using Instance = settings::SingleInstance;

    static void Forward()
    {
        const auto Link = "hc.exe " + qEnvironmentVariable( "HC_MW_LINK" );
        int Size = 0;
        auto** Parts = CommandLineToArgvW( qUtf16Printable( Link ), &Size );
        QVERIFY( Parts );
        QStringList Args;
        for( int I = 0; I < Size; ++I ) Args.append( QString::fromWCharArray( Parts[I] ) );
        LocalFree( Parts );
        const auto Request = Instance::Parse( Args );
        QVERIFY( Request );
        const auto Profile = qEnvironmentVariable( "HC_MW_PROFILE" );
        QVERIFY( !Profile.isEmpty() && Args.last() == "--config-dir=" + Profile );
        Instance Sender;
        QCOMPARE( Sender.Start( Profile, *Request, {} ), Instance::Result::Forwarded );
    }

    static void Deliver( const QDir& Profile, const QString& Arguments )
    {
        QTemporaryDir Own;
        QVERIFY( Own.isValid() );
        auto Env = QProcessEnvironment::systemEnvironment();
        Env.insert( "HC_TEST_CONFIG_DIR", Own.path() );
        Env.insert( "HC_MW_PROFILE", Profile.absolutePath() );
        Env.insert( "HC_MW_RESTORE", "forward" );
        Env.insert( "HC_MW_LINK", Arguments );
        QProcess Child;
        Child.setProcessEnvironment( Env );
        const auto Log = Own.filePath( "sender.txt" );
        Child.start( QCoreApplication::applicationFilePath(), { "multiWindowRestoreBootUi", "-o", Log + ",txt" } );
        QVERIFY( Child.waitForStarted( 5000 ) );
        QTRY_COMPARE_WITH_TIMEOUT( Child.state(), QProcess::NotRunning, 20000 );
        QFile File( Log );
        QVERIFY( File.open( QIODevice::ReadOnly ) );
        QVERIFY2( Child.exitStatus() == QProcess::NormalExit && Child.exitCode() == 0, File.readAll().constData() );
    }

    static void JumpList( QMainUI* Main )
    {
        QTemporaryDir Profile;
        QVERIFY( Profile.isValid() );
        const QDir Dir( Profile.path() );
        auto& App = Main->Windows();
        const auto Quit = qApp->quitOnLastWindowClosed();
        qApp->setQuitOnLastWindowClosed( false );
        const auto Restore = qScopeGuard( [Quit] { qApp->setQuitOnLastWindowClosed( Quit ); } );
        const auto Icon = []( const QString& Name, int Size ) {
            return ui::workspace::WorkspaceIcon( Name, nullptr ).pixmap( QSize( Size, Size ), 1.0 ).toImage();
        };
        const bool Native = qEnvironmentVariable( "HC_TEST_TASKBAR_VM" ) == "1";
        const auto Id = "HyperCommander.WorkspaceTest." + QUuid::createUuid().toString( QUuid::Id128 );
        if( Native ) QVERIFY( SUCCEEDED( CoInitializeEx( nullptr, COINIT_APARTMENTTHREADED ) ) );
        const auto Leave = qScopeGuard( [Native] { if( Native ) CoUninitialize(); } );
        Microsoft::WRL::ComPtr<ICustomDestinationList> List;
        const auto Clear = qScopeGuard( [&] { if( List ) List->DeleteList( qUtf16Printable( Id ) ); } );
        std::unique_ptr<Menu> System;
        if( Native )
        {
            QVERIFY( SUCCEEDED( SetCurrentProcessExplicitAppUserModelID( qUtf16Printable( Id ) ) ) );
            QVERIFY( SUCCEEDED( CoCreateInstance( CLSID_DestinationList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS( &List ) ) ) );
            System = std::make_unique<Menu>( Profile.path(), true, Icon );
        }
        // 시험 모드의 앱은 운영 프로필의 수신기와 점프 목록을 만들지 않는다. 임시 프로필에 연결한다.
        Menu::List Captured;
        Menu Inspect( Profile.path(), true, Icon, nullptr, [&]( const Menu::List& Value ) { Captured = Value; return true; } );
        QVERIFY( Inspect.Flush() );
        App.SetTaskbar( &Inspect );
        const auto Publish = [&] {
            if( System )
            {
                App.SetTaskbar( System.get() );
                App.UpdateTaskbar();
                if( !System->Flush() ) return false;
                App.SetTaskbar( &Inspect );
            }
            App.UpdateTaskbar();
            return Inspect.Flush() && Inspect.Flush();
        };
        bool Ended = false;
        Instance Primary;
        const auto Receive = [&]( const Instance::Request& Request ) {
            if( Request.action_ == Instance::Action::Quit )
            {
                QTimer::singleShot( 0, &Primary, [&] { Ended = App.RequestExit(); } );
                return true;
            }
            return App.ShowMain( Request ) != nullptr;
        };
        QCOMPARE( Primary.Start( Profile.path(), Instance::Request{}, Receive ), Instance::Result::Primary );
        auto* Original = Main->Workspaces()->Current();
        QVERIFY( Publish() );
        QCOMPARE( Captured.destinations_.size(), 1 );
        QCOMPARE( Captured.tasks_.size(), 2 );
        const auto New = Captured.tasks_[0].arguments_, Stop = Captured.tasks_[1].arguments_;
        const auto First = Captured.destinations_.first().arguments_;
        QVERIFY( First.contains( "--workspace=" + Original->Id() ) && New.contains( "--new-window" ) && Stop.contains( "--quit" ) );
        Deliver( Dir, New );
        if( QTest::currentTestFailed() ) return;
        QTRY_COMPARE( App.All().size(), 2 );
        QPointer<QMainUI> Second = App.Recent();
        QVERIFY( Second && Second != Main );
        const auto Active = []( QMainUI* Window ) {
            return Window->isVisible() && Window->Windows().Recent() == Window
                && ( QGuiApplication::platformName() == "offscreen" || Window->isActiveWindow() );
        };
        QTRY_VERIFY( Active( Second ) );
        QVERIFY( Publish() );
        QCOMPARE( Captured.destinations_.size(), 2 );
        const auto Other = Captured.destinations_[1].arguments_;
        for( int I = 0; I < 2; ++I )
            QCOMPARE( Captured.destinations_[I].title_, QCoreApplication::translate( "TaskbarMenu", "%1 (떠 있음)" )
                .arg( App.List()->Pages().at( I )->Name() ) );
        Deliver( Dir, First );
        QTRY_VERIFY( Active( Main ) );
        Deliver( Dir, Other );
        QTRY_VERIFY( Active( Second ) );
        QVERIFY( Main->close() );
        QTRY_COMPARE( App.All().size(), 1 );
        QVERIFY( Publish() );
        QCOMPARE( Captured.destinations_.size(), 2 );
        QCOMPARE( Captured.destinations_[0].title_, Original->Name() );
        Deliver( Dir, First );
        QTRY_VERIFY( Active( Second ) && App.Showing( Original->Id() ) == Second );
        QCOMPARE( App.All().size(), 1 );
        Deliver( Dir, Stop );
        QTRY_VERIFY( Ended && ( !Second || !Second->isVisible() ) );
        if( List )
        {
            QVERIFY( SUCCEEDED( List->DeleteList( qUtf16Printable( Id ) ) ) );
            List.Reset();
        }
    }

    static void Tray( QMainUI* Main )
    {
        if( !QSystemTrayIcon::isSystemTrayAvailable() ) QSKIP( "Tray unavailable" );
        QTemporaryDir Config;
        QVERIFY( Config.isValid() );
        settings::Repository Repository( Config.path() );
        auto Jobs = std::make_shared<operations::FileJobService>( operations::FileJobService::Events(), Config.filePath( "jobs" ), false, false, 2 );
        rules::BackgroundController Controller( Repository, Jobs, qApp );
        auto& App = Main->Windows();
        const bool Quit = qApp->quitOnLastWindowClosed();
        auto Restore = qScopeGuard( [&] { App.ShowMain( {}, Main ); qApp->setQuitOnLastWindowClosed( Quit ); } );
        auto* Other = App.OpenWindow( Main );
        QVERIFY( Other );
        App.HideWindows();
        QVERIFY( Controller.Headless() && !Main->isVisible() && !Other->isVisible() );
        QCOMPARE( App.ShowMain(), Other );
        QTRY_VERIFY( Main->isVisible() && Other->isVisible() );
        QVERIFY( App.Merge( Other->Workspaces()->Current()->Id(), Main ) );
    }
};
}

#define HC_MULTI_WINDOW_RESTORE_SLOTS \
    void multiWindowRestoreUi() { hc::tests::MultiWindowRestore::Restart(); } \
    void multiWindowRestoreBootUi() { hc::tests::MultiWindowRestore::Boot( main_ ); } \
    void multiWindowRestoreUpdateUi() { hc::tests::MultiWindowRestore::UpdateRestart(); } \
    void multiWindowRestoreBooksUi() { hc::tests::MultiWindowRestore::RestoreBooks(); } \
    void multiWindowRestoreDocumentsUi() { hc::tests::MultiWindowRestore::Documents(); } \
    void multiWindowRestoreJumpListUi() { hc::tests::MultiWindowRestore::JumpList( main_ ); } \
    void multiWindowRestoreTrayUi() { hc::tests::MultiWindowRestore::Tray( main_ ); }
