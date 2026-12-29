#pragma once
#include "workspacesUi.hpp"
#include "UniqueLibs/settings/openReceiver.hpp"
#include "HyperCommander/UIs/workspaceUi.hpp"
#include "HyperCommander/UIs/soloMode.hpp"
#include "commonLibs/document/epub/epubTemplate.hpp"
#include "UniqueLibs/quickVideo.hpp"
#include "UniqueLibs/video/ui/videoPlayerWidget.hpp"
#include "UniqueLibs/qtPluginViewerSurface.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/document/documentFocusRestore.hpp"
#include "UniqueLibs/colorSchemeMgr.hpp"
#include <QStackedWidget>
#include <QPdfWriter>
#include <QSystemTrayIcon>
#include <fmwidgets/WindowChrome.h>
#include <fmstyle/ThemeManager.h>
#include <fmstyle/PaperFluentChrome.h>
#include <fmstyle/WatercolorChrome.h>
#include <QScopeGuard>
#include <QDrag>
#include <QTabBar>
#include <fmwidgets/PanelTabStrip.h>
#include "HyperCommander/UIs/tabManager.hpp"
#include "HyperCommander/UIs/tabTransfer.hpp"
#include "UniqueLibs/workspace/ui/workspaceSwitcher.hpp"

namespace hc::tests
{
inline double MovePrivateMiB()
{
    PROCESS_MEMORY_COUNTERS_EX Counters{};
    GetProcessMemoryInfo( GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>( &Counters ), sizeof( Counters ) );
    return Counters.PrivateUsage / 1048576.0;
}

inline void MultiWindowCurrentCardUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto& App = Main->Windows();
    const auto Cleanup = qScopeGuard( [&] {
        if( auto* Popup = QApplication::activePopupWidget() ) Popup->close();
        if( App.All().size() > 1 ) App.GatherAll( Main );
    } );
    auto* Ui = App.Commands().For( Main )->Workspaces();
    const auto Home = H.Current();
    for( int Step = 0; Step < 3; ++Step )
    {
        if( Step == 1 ) QVERIFY( !H.Add( "여분", PanelLayout::Preset::SideBySide, { "extra-l", "extra-r" } ).isEmpty() );
        QCOMPARE( H.Current(), Home );
        App.ShowMain( {}, Main );
        Ui->OpenSwitcher();
        auto* Board = qobject_cast<hc::ui::workspace::CWorkspaceSwitcher*>( QApplication::activePopupWidget() );
        QVERIFY( Board );
        QTest::keyClick( Board, Qt::Key_Home );
        QTRY_COMPARE( Board->Selected(), Home );
        auto* Hints = Board->findChild<QWidget*>( "hc.workspace.switcher.hints" );
        QVERIFY( Hints );
        QCOMPARE( Hints->accessibleName().contains( "Ctrl+Enter" ), Step != 0 );
        if( Step == 1 ) QTest::keyClick( Board, Qt::Key_Return, Qt::ControlModifier );
        else
        {
            QTest::keyClick( Board, Qt::Key_F10, Qt::ShiftModifier );
            auto* Menu = Board->findChild<QMenu*>( "hc.workspace.card.menu" );
            QVERIFY( Menu );
            QAction* Alternate = nullptr;
            for( auto* Item : Menu->actions() ) if( Item->text().endsWith( "\tCtrl+Enter" ) ) Alternate = Item;
            QCOMPARE( Alternate != nullptr, Step != 0 );
            Menu->close();
            if( !Step ) { Board->close(); continue; }
            Alternate->trigger();
        }
        QTRY_COMPARE( App.All().size(), 2 );
        QVERIFY( App.Showing( Home ) != Main );
        QCOMPARE( App.Merge( Home, Main ), Main );
    }
}

inline void MultiWindowTabGuardUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto& App = Main->Windows();
    const auto Cleanup = qScopeGuard( [&] {
        CTabTransfer::askPreviewForTest_ = {};
        if( App.All().size() > 1 ) App.GatherAll( Main );
    } );
    auto* From = H.At( 0 );
    auto* Beside = H.At( 1 );
    const auto Id = From->TabIds().first();
    const int Added = From->InsertTab( From->CopyAsFolder( 0 ), 1, true );
    QVERIFY( Added == 1 && From->TabIds().at( Added ) != Id );
    auto* Strip = From->TabStrip();
    auto* Bar = Strip->tabBar();
    QTest::mousePress( Bar, Qt::LeftButton, {}, Bar->tabRect( Added ).center() );
    QVERIFY( From->CloseTabAt( Added ) );
    struct Watch final : QObject
    {
        bool started_ = false;
        bool eventFilter( QObject*, QEvent* Event ) override
        {
            if( Event->type() == QEvent::ChildAdded ) started_ = true;
            return false;
        }
    } Watcher;
    Main->Tabs()->installEventFilter( &Watcher );
    QTimer Cancel;
    QObject::connect( &Cancel, &QTimer::timeout, &Watcher, [] { QDrag::cancel(); } );
    Cancel.start( 250 );
    emit Strip->tabDragRequested( From->CurrentTabIndex() );
    Cancel.stop();
    Main->Tabs()->removeEventFilter( &Watcher );
    QTest::mouseRelease( Bar, Qt::LeftButton );
    QVERIFY( !Watcher.started_ );
    QCOMPARE( From->TabIds(), QStringList{ Id } );

    auto* Other = App.OpenWindow( Main );
    QVERIFY( Other );
    auto* To = Other->Panels()->Active();
    Other->showMaximized();
    QTRY_VERIFY( Other->isMaximized() );
    Other->showMinimized();
    App.ShowMain( {}, Main );
    QTRY_VERIFY( Other->isMinimized() );
    QCOMPARE( From->InsertTab( From->CopyAsFolder( 0 ), 1, false ), 1 );
    const auto Before = From->TabIds();
    const auto Receiving = To->TabIds();
    Beside->OpenQuickView( Beside->CurrentTabIndex(), {} );
    auto& Quick = H.Set()->Quick();
    Quick.view_ = qobject_cast<CQuickView*>( Beside->GetFocusView( Beside->CurrentTabIndex() ) );
    QVERIFY( Quick.view_ );
    Quick.source_ = From;
    Quick.panel_ = Beside;
    bool AskedBefore = false;
    CTabTransfer::askPreviewForTest_ = [&] {
        AskedBefore = From->TabIds() == Before && To->TabIds() == Receiving;
        return false;
    };
    QVERIFY( !CTabTransfer::Move( From, To, 0, -1 ).isEmpty() );
    QVERIFY( AskedBefore && Quick.view_ );
    QCOMPARE( From->TabIds(), Before );
    QCOMPARE( To->TabIds(), Receiving );
    CTabTransfer::askPreviewForTest_ = {};
    QVERIFY( Beside->CloseQuickView( Beside->CurrentTabIndex(), false ) );
    Quick = {};
    const auto Target = Other->Workspaces()->Current()->Id();
    CTabTransfer::Plan Plan;
    Plan.route_ = { H.Current(), From->Id(), Id, Target, To->Id(), hc::ui::workspace::SendMode::Follow };
    QCOMPARE( CTabTransfer::Dispatch( H.Manager(), Plan ), QString{} );
    QTRY_VERIFY( !Other->isMinimized() && Other->isMaximized() );
    QCOMPARE( App.Recent(), Other );
    QCOMPARE( App.Showing( Target ), Other );
    QVERIFY( To->FindTab( Id ) >= 0 && From->FindTab( Id ) < 0 );
}

inline void MultiWindowSelectUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto& App = Main->Windows();
    const auto Cleanup = qScopeGuard( [&] { if( App.All().size() > 1 ) App.GatherAll( Main ); } );
    const auto Home = H.Current();
    const auto Id = H.Add( "두 번째", PanelLayout::Preset::SideBySide, { "second-1", "second-2" } );
    QVERIFY( !Id.isEmpty() );
    QVERIFY( !App.Select( "invalid", Main ) );
    QCOMPARE( App.Select( Id, Main ), Main );
    QVERIFY( H.Ready() );
    QCOMPARE( H.Current(), Id );
    const auto Before = MovePrivateMiB();
    QElapsedTimer Clock;
    Clock.start();
    QPointer<QMainUI> Second = App.Detach( Id, Main );
    QVERIFY( Second );
    QCoreApplication::processEvents();
    qInfo() << "DETACH" << Clock.elapsed() << "ms" << MovePrivateMiB() - Before << "MiB";
    QVERIFY( App.IsFirst( Main ) && !App.IsFirst( Second ) && Second->isWindow() && !Second->parentWidget() );
    QCOMPARE( H.Current(), Home );
    QCOMPARE( App.Showing( Id ), Second.data() );
    QCOMPARE( App.Select( Id, Main ), Second.data() );
    QVERIFY( !App.CanDetach( Home, Main ) );
    QVERIFY( !App.Select( Home, Second, true ) );
    QCOMPARE( App.Select( Id, Main, true ), Main );
    QCOMPARE( App.All().size(), 1 );
    QCOMPARE( H.Current(), Id );
    QTRY_VERIFY( Second.isNull() );
    auto* Other = App.Select( Home, Main, true );
    QVERIFY( Other && Other != Main );
    auto* Third = App.OpenWindow( Other );
    QVERIFY( Third && Third != Other && Third != Main );
    const auto Blank = Third->Workspaces()->Current()->Id();
    QCOMPARE( App.Select( Home, Third ), Other );
    QCOMPARE( App.Select( Blank, Other ), Third );
    QCOMPARE( App.Previous( Third ), Other->Workspaces()->Current() );
    Third->showMaximized();
    QTRY_VERIFY( Third->isMaximized() );
    Third->showMinimized();
    QTRY_VERIFY( Third->isMinimized() );
    QCOMPARE( App.Select( Blank, Other ), Third );
    QTRY_VERIFY( !Third->isMinimized() && Third->isMaximized() );
    QCOMPARE( App.Merge( Blank ), Other );
    QCOMPARE( Other->Workspaces()->Current()->Id(), Blank );
    QCOMPARE( App.Merge( Id, Other ), Other );
    QCOMPARE( H.Current(), Home );
    QCOMPARE( App.GatherAll( Main ), Main );
    QCOMPARE( App.All().size(), 1 );
    QCOMPARE( H.Current(), Home );
    QCOMPARE( H.Manager()->Pages().size(), 3 );
}

// Qt의 자체 렌더링은 원래 자리에 남은 네이티브 메뉴를 보지 못한다. 합성된 바탕 화면에서 확인한다.
inline void MultiWindowFrameUi( QMainUI* Main )
{
    if( QGuiApplication::platformName() != "windows" ) QSKIP( "Needs a Windows desktop" );
    auto& App = Main->Windows();
    const bool Quit = qApp->quitOnLastWindowClosed();
    auto Restore = qScopeGuard( [&] {
        if( App.All().size() > 1 ) App.GatherAll( Main );
        App.ShowMain( {}, Main );
        qApp->setQuitOnLastWindowClosed( Quit );
    } );
    QStringList Failures;
    std::optional<QMargins> ResizeBorder;
    const auto Dir = qEnvironmentVariable( "HC_UI_ARTIFACT_DIR" );
    QImage Behind;
    QElapsedTimer Opened;
    QMap<qint64, QImage> Frames;
    qint64 Captured = 0;
    const auto Check = [&]( QMainUI* Window, const QString& Name ) {
        QVERIFY( Window );
        QVERIFY( QTest::qWaitForWindowExposed( Window ) && QTest::qWaitForWindowActive( Window ) );
        auto* Chrome = Window->menuWidget()->findChild<fm::ui::WindowChrome*>();
        QVERIFY( Chrome && Chrome->isVisible() );
        const auto& Colors = fm::style::themeColorsFor( Chrome );
        const auto Expected = Colors.isPaperFluent() ? fm::style::paperFluentChrome( Colors ).titleTop
                                                     : fm::style::watercolorChrome( Colors.variant() ).title;
        const auto Initial = Captured;
        constexpr qint64 Limit = 3000;
        QElapsedTimer Watch;
        Watch.start();
        bool Reported = false;
        for( auto Delay : { 0, 500 } )
        {
            if( Delay ) QTest::qWait( Delay );
            QApplication::processEvents();
            // 이번 프레임을 합성한 뒤 읽는다. 창을 다시 그리거나 크기를 바꾸지 않는다.
            using Flush = HRESULT (WINAPI*)();
            if( auto Sync = reinterpret_cast<Flush>( GetProcAddress( GetModuleHandleW( L"dwmapi.dll" ), "DwmFlush" ) ) ) Sync();
            const auto Frame = Window->frameGeometry();
            auto* Screen = Window->screen();
            const auto Origin = Screen->geometry().topLeft();
            const auto Dpr = Window->devicePixelRatioF();
            const QRect QtRect( Origin + ( Frame.topLeft() - Origin ) * Dpr, Frame.size() * Dpr );
            RECT Bounds{};
            QVERIFY( GetWindowRect( reinterpret_cast<HWND>( Window->winId() ), &Bounds ) );
            const QRect Actual( Bounds.left, Bounds.top, Bounds.right - Bounds.left, Bounds.bottom - Bounds.top );
            const auto Area = QRect( Chrome->mapToGlobal( QPoint() ) - Origin, Chrome->size() );
            const auto Label = QString( "frame-%1-%2" ).arg( Name ).arg( Delay );
            const auto Similar = []( const QColor& A, const QColor& B ) {
                return qAbs( A.red() - B.red() ) < 32 && qAbs( A.green() - B.green() ) < 32 && qAbs( A.blue() - B.blue() ) < 32;
            };
            QImage Image;
            for( ;; )
            {
                QElapsedTimer Grab;
                Grab.start();
                Image = Screen->grabWindow( 0, Area.x(), Area.y(), Area.width(), Area.height() ).toImage();
                Captured += Grab.elapsed();
                QVERIFY( !Image.isNull() );
                const auto Ms = Watch.elapsed() - ( Captured - Initial );
                int Good = 0, Samples = 0, Wrong = 0;
                for( int X = 36; X < qMin( 600, Chrome->width() - 150 ); X += 4 )
                {
                    const QPoint At( qRound( X * Dpr ), qRound( 6 * Dpr ) );
                    const auto Color = Image.pixelColor( At );
                    const auto Back = Area.topLeft() * Dpr + At;
                    if( Similar( Color, Expected ) ) ++Good;
                    else if( !Behind.valid( Back ) || !Similar( Color, Behind.pixelColor( Back ) ) ) ++Wrong;
                    ++Samples;
                }
                const bool Match = Samples && Good * 10 >= Samples * 9;
                if( !Match && Wrong && !Reported )
                {
                    Reported = true;
                    qWarning() << Label << "unexpected title pixels" << Ms << "ms" << Wrong << "of" << Samples;
                    if( !Dir.isEmpty() ) QVERIFY( Image.save( QDir( Dir ).filePath( Label + "-unexpected.png" ) ) );
                }
                if( Delay || Match || Ms >= Limit )
                {
                    qInfo() << Label << QtRect << Actual << Dpr << Expected << Good << Samples << Ms << "ms excluding" << Captured - Initial << "ms capture";
                    if( !Match || ( !Delay && Ms > Limit ) ) Failures << Label + "-title";
                    if( !Dir.isEmpty() ) QVERIFY( Image.save( QDir( Dir ).filePath( Label + ".png" ) ) );
                    break;
                }
                QTest::qWait( 20 );
            }
            // GetWindowRect에는 보이지 않는 크기 조절 테두리도 있다.
            // 첫 창과 같은 차이인지 보고 고배율 좌표의 반올림만 허용한다.
            if( !ResizeBorder )
                ResizeBorder = QMargins( QtRect.left() - Actual.left(), QtRect.top() - Actual.top(),
                                         Actual.right() - QtRect.right(), Actual.bottom() - QtRect.bottom() );
            const auto Visible = Actual.marginsRemoved( *ResizeBorder );
            const auto Near = []( QPoint A, QPoint B ) { return ( A - B ).manhattanLength() <= 2; };
            if( !Near( QtRect.topLeft(), Visible.topLeft() ) || !Near( QtRect.bottomRight(), Visible.bottomRight() ) )
                Failures << Label + "-geometry";

        }
    };
    App.ClearClosed();
    Check( Main, "first" );
    Behind = Main->screen()->grabWindow( 0 ).toImage();
    auto* Other = App.OpenWindow( Main );
    Opened.start();
    QVERIFY( Other );
    QTimer Capture;
    Capture.setTimerType( Qt::PreciseTimer );
    const auto SaveFrame = [&] {
        const auto Ms = Opened.elapsed();
        if( Ms >= 1000 ) { Capture.stop(); return; }
        QElapsedTimer Grab;
        Grab.start();
        Frames.insert( Ms, Other->screen()->grabWindow( 0 ).toImage() );
        Captured += Grab.elapsed();
    };
    if( !Dir.isEmpty() )
    {
        QObject::connect( &Capture, &QTimer::timeout, Main, SaveFrame );
        Capture.start( 50 );
        SaveFrame();
    }
    Check( Other, "new" );
    if( !Dir.isEmpty() )
    {
        if( Opened.elapsed() < 1000 ) QTest::qWait( int( 1000 - Opened.elapsed() ) );
        Capture.stop();
        // 압축과 파일 쓰기가 첫 1초의 합성 시점에 영향을 주지 않도록 모아 두었다가 저장한다.
        for( auto It = Frames.cbegin(); It != Frames.cend(); ++It )
            QVERIFY( It.value().save( QDir( Dir ).filePath( QString( "frame-open-%1.png" ).arg( It.key() ) ) ) );
        Frames.clear();
    }
    QCOMPARE( App.GatherAll( Main ), Main );
    const auto Id = Main->Workspaces()->Current()->Id();
    Behind = Main->screen()->grabWindow( 0 ).toImage();
    Other = App.Detach( Id, Main );
    QVERIFY( Other );
    Check( Other, "detach" );
    QVERIFY( Other->close() );
    auto* Undo = Main->findChild<QAbstractButton*>( "hc.workspace.undo.button" );
    QTRY_VERIFY( Undo && Undo->isVisible() );
    Behind = Main->screen()->grabWindow( 0 ).toImage();
    Undo->click();
    QTRY_VERIFY( App.Showing( Id ) );
    Other = App.Showing( Id );
    Check( Other, "undo" );
    QVERIFY( Other->close() );
    QCursor::setPos( Main->mapToGlobal( Main->rect().center() ) );
    QTRY_VERIFY_WITH_TIMEOUT( !App.ClosedEntries().isEmpty(), 15000 );
    Behind = Main->screen()->grabWindow( 0 ).toImage();
    Other = App.Reopen( App.ClosedEntries().first().id_, Main );
    QVERIFY( Other );
    Check( Other, "reopen" );
    if( QSystemTrayIcon::isSystemTrayAvailable() )
    {
        QTemporaryDir Config;
        QVERIFY( Config.isValid() );
        settings::Repository Repository( Config.path() );
        auto Jobs = std::make_shared<operations::FileJobService>( operations::FileJobService::Events(), Config.filePath( "jobs" ), false, false, 2 );
        rules::BackgroundController Controller( Repository, Jobs, qApp );
        App.HideWindows();
        QVERIFY( !Main->isVisible() && !Other->isVisible() );
        Behind = Main->screen()->grabWindow( 0 ).toImage();
        QCOMPARE( App.ShowMain(), Other );
        Check( Other, "tray" );
    }
    QVERIFY2( Failures.isEmpty(), qPrintable( Failures.join( ", " ) ) );
}

inline void MultiWindowSurvivorUi( QMainUI* Main )
{
    auto& App = Main->Windows();
    QVERIFY( App.OpenWindow( Main ) );
    auto* Last = App.OpenWindow( Main );
    QVERIFY( Last && !App.IsFirst( Last ) );
    QCOMPARE( App.GatherAll( Last ), Last );
    QCOMPARE( App.All().size(), 1 );
    QVERIFY( App.IsFirst( Last ) );
    auto* Close = Last->findChild<QToolButton*>( "fm.window.close" );
    QVERIFY( Close );
    QTRY_COMPARE( Close->toolTip(), Close->accessibleName() );
    CommandScope Scope( App.Commands(), { App.Commands().For( Last ) } );
    auto* Ui = App.Commands().Workspaces();
    QVERIFY( Ui && Ui->CanInvoke( "hc.workspace.detach" ) );
    Ui->Invoke( "hc.workspace.detach" );
    QCOMPARE( App.All().size(), 2 );
    QVERIFY( App.IsFirst( Last ) && !App.IsFirst( App.Recent( Last ) ) );
    QCOMPARE( App.GatherAll( Last ), Last );
}

inline void MultiWindowRetiredSignalsUi( QMainUI* Main )
{
    auto& App = Main->Windows();
    using Style = fm::style::ThemeManager;
    auto& Theme = Style::instance();
    const auto Scheme = Theme.scheme();
    const int Px = Theme.uiFontPx();
    const auto Reset = qScopeGuard( [&] { Theme.setScheme( Scheme ); Theme.setUiFontPx( Px ); } );
    const auto Change = [&] {
        Theme.setScheme( Theme.scheme() == Style::Scheme::Dark ? Style::Scheme::Light : Style::Scheme::Dark );
        Theme.setUiFontPx( Theme.uiFontPx() == Px ? Px + 1 : Px );
    };
    const auto Released = [&]( QMainUI* Old ) {
        return !Old->Solo() && !Old->Panels() && !Old->Tabs() && !Old->Workspaces()->Current()
            && !App.Commands().For( Old );
    };

    QPointer<QMainUI> Detached = App.OpenWindow( Main );
    QVERIFY( Detached );
    const auto Id = Detached->Workspaces()->Current()->Id();
    QCOMPARE( App.Merge( Id, Main ), Main );
    Change();
    QVERIFY( Detached && Released( Detached ) );
    QTRY_VERIFY( !Detached );

    // 창을 직접 소유하면 닫은 뒤에도 그 창은 살아 있고, 옮겨 간 페이지가 먼저 사라진다.
    QMainUI First;
    QVERIFY( QMetaObject::invokeMethod( &First, "initialize", Qt::DirectConnection ) );
    QCOMPARE( App.GatherAll( &First ), &First );
    QVERIFY( App.IsFirst( &First ) );
    QPointer<CWorkspacePage> Page = First.Workspaces()->Current();
    QVERIFY( Page );
    const auto OldId = Page->Id();
    auto* Next = App.OpenWindow( &First );
    QVERIFY( Next );
    auto* View = Next->Workspaces();
    QVERIFY( First.close() );
    QVERIFY( Released( &First ) );
    QVERIFY( Page && Page->Attached() == Next );
    QVERIFY( View->Switch( OldId ) && View->Remove( OldId ) );
    QVERIFY( View->Discard( OldId ).isEmpty() && !Page );

    Change();
    emit TyStCommandMgr::GetInstance()->ShortcutsChanged();
    auto* Colors = TyStColorSchemeMgr::GetInstance();
    emit Colors->sigColorSchemeChanged( Colors->Current() );
    auto* Ui = App.Commands().For( Next )->Workspaces();
    QVERIFY( Ui );
    Ui->ApplySettings();
    QCoreApplication::processEvents();
    QVERIFY( Released( &First ) );
    QVERIFY( Next->Solo() && Next->Panels() && Next->Tabs() );
    QVERIFY( App.OpenWindow( Next ) );
    QCOMPARE( App.All().size(), 2 );
    QVERIFY( App.RequestExit( Next ) );
}

inline void MultiWindowRetireUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto& App = Main->Windows();
    const auto Cleanup = qScopeGuard( [&] { if( App.All().size() > 1 ) App.GatherAll( Main ); } );
    auto* View = H.Manager();
    const auto Home = H.Current();
    const auto Id = H.Add( "순서", PanelLayout::Preset::SideBySide, { "order-1", "order-2" } );
    QVERIFY( !Id.isEmpty() && View->Switch( Id ) );
    const auto Reorder = QObject::connect( View, &CWorkspaceManager::switched, Main,
        [=] { View->Reorder( { Id, Home } ); }, Qt::SingleShotConnection );
    const bool Removed = View->Remove( Id );
    QObject::disconnect( Reorder );
    QVERIFY( Removed && !View->Find( Id ) && View->Find( Home ) == View->Current() );
    QVERIFY( View->Restore( Id ) );
    QPointer<QMainUI> Second = App.Detach( Id, Main );
    QVERIFY( Second );
    using Receiver = hc::settings::OpenReceiver;
    Receiver Queue( nullptr, Receiver::Count{}, Receiver::Deliver{} );
    QList<QObject*> Delivered;
    int Count = 0;
    bool Wait = false;
    Queue.Route( [&]( QObject* Target ) { return App.RequestTarget( qobject_cast<QMainUI*>( Target ) ); },
        [&]( QObject* Window ) { return Window == Main ? Count : 0; },
        [&]( QObject* Window, const auto& ) { Delivered.append( Window ); ++Count; },
        [&] { return Wait || App.Closing(); } );
    const auto Enqueue = [&] {
        hc::settings::OpenRequest Request;
        Request.folder_ = QDir::toNativeSeparators( QDir::tempPath() );
        return Queue.Accept( Request );
    };
    QCOMPARE( Enqueue(), "OK\n" );
    QCOMPARE( Enqueue(), "OK\n" );
    Wait = true;
    QCOMPARE( Enqueue(), "ERROR\n" );
    QCOMPARE( App.Merge( Id, Main ), Main );
    QVERIFY( Second && !Second->isVisible() );
    QCOMPARE( App.ShowMain( {}, Second ), Main );
    QVERIFY( !Second->isVisible() );
    QVERIFY( !App.Merge( Id, Second ) );
    QCOMPARE( App.Showing( Id ), Main );
    Count = 63;
    Wait = false;
    QTRY_COMPARE( Delivered.size(), 1 );
    QCOMPARE( Delivered.front(), Main );
    QTest::qWait( 120 );
    QCOMPARE( Delivered.size(), 1 );
}

inline void MultiWindowRehostUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto& App = Main->Windows();
    const auto Cleanup = qScopeGuard( [&] { if( App.All().size() > 1 ) App.GatherAll( Main ); } );
    const auto Id = H.Add( "왕복", PanelLayout::Preset::SideBySide, { "away-1", "away-2" } );
    QVERIFY( H.Manager()->Switch( Id ) && H.Ready() );
    auto* Page = H.Manager()->Current();
    const QPointer<CPanelTree> Tree = Page->Tree();
    const QPointer<CmpPanel> Panel = H.At( 0 );
    QVERIFY( H.Focus( 0, "in-away-1.txt" ) );
    auto* Grid = H.Grid( 0 );
    const auto Focus = Grid->CaptureFocus();
    const auto Selection = Grid->CaptureSelection();
    Page->Solo()->ShowOnly( Panel );
    QVERIFY( Page->Solo()->Active() );
    QVERIFY( Grid->BeginRename( Grid->CursorIndexForMenu(), true, {} ) );
    QPointer<QLineEdit> Edit = Grid->findChild<QLineEdit*>( "hc.file.renameEditor" );
    QVERIFY( Edit );
    Edit->setText( "draft" );
    const auto Tabs = Page->TabIds();
    const auto Plain = Main->winId();
    const auto Check = [&]( QMainUI* Window ) {
        return Window && Tree && Panel && Window->Workspaces()->Current() == Page && Page->Attached() == Window
            && Tree->window() == Window && Panel->window() == Window && Page->Panels() == Window->Panels()
            && Page->Solo() == Window->Solo() && Page->TabIds() == Tabs && Main->winId() == Plain
            && Window->Solo()->Active() && Grid->CaptureFocus() == Focus && Grid->CaptureSelection() == Selection
            && ( !Edit || !Edit->isVisible() ) && QFile::exists( H.Path( "away-1/in-away-1.txt" ) )
            && !QFile::exists( H.Path( "away-1/draft" ) )
            && App.Commands().For( Panel ) == App.Commands().For( Window );
    };
    for( int I = 0; I < 3; ++I )
    {
        QPointer<QMainUI> Second = App.Detach( Id, Main );
        QVERIFY( Second && Check( Second ) );
        QVERIFY( App.Merge( Id ) == Main && Check( Main ) );
        QTRY_VERIFY( Second.isNull() );
        QVERIFY( Check( Main ) );
    }
}
inline void MultiWindowDragSelectionUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto& App = Main->Windows();
    const auto Cleanup = qScopeGuard( [&] { if( App.All().size() > 1 ) App.GatherAll( Main ); } );
    const auto One = H.Add( "원본", PanelLayout::Preset::SideBySide, { "same", "src" } );
    const auto Two = H.Add( "대상", PanelLayout::Preset::SideBySide, { "same", "dest" } );
    QVERIFY( H.Manager()->Switch( Two ) && H.Ready() );
    auto* Other = H.Grid( 0 );
    QVERIFY( H.Manager()->Switch( One ) && H.Ready() );
    auto* Source = H.Grid( 0 );
    QVERIFY( Source && Other && Other != Source );
    auto* Model = qobject_cast<CFSModel*>( Source->BaseModel() );
    QVERIFY( Model );
    QModelIndex At;
    for( int Row = 0; Row < Model->rowCount(); ++Row )
        if( Model->GetName( Model->index( Row, 0 ) ) == "in-same.txt" ) At = Model->index( Row, 0 );
    QVERIFY( At.isValid() && Model->GetFileInfo( At ) && Model->GetFileInfo( At )->storageEntry_ );
    const auto Key = hc::workspace::SelectionKey( *Model->GetFileInfo( At )->storageEntry_ );
    const QStringList Paths{ Model->GetFileFullPath( At ) };
    const auto Empty = App.Commands().DragSelection( Source, Paths );
    QVERIFY( Empty );
    Source->RestoreSelection( { Key }, Key );
    const auto Done = App.Commands().DragSelection( Source, Paths );
    QVERIFY( Done && App.Detach( One, Main ) );
    QCOMPARE( H.Current(), Two );
    Other->RestoreSelection( { Key }, Key );
    Empty();
    QCOMPARE( Source->CaptureSelection(), QStringList{ Key } );
    Done();
    QVERIFY( Source->CaptureSelection().isEmpty() );
    QCOMPARE( Other->CaptureSelection(), QStringList{ Key } );
}

inline QString Natives( QWidget* Top )
{
    struct Seen { QStringList text_; int total_ = 0, foreign_ = 0; } All;
    EnumChildWindows( reinterpret_cast<HWND>( Top->winId() ), []( HWND Item, LPARAM Data ) -> BOOL {
        auto& Out = *reinterpret_cast<Seen*>( Data );
        DWORD Process = 0;
        GetWindowThreadProcessId( Item, &Process );
        ++Out.total_;
        if( Process == GetCurrentProcessId() ) return TRUE;
        ++Out.foreign_;
        wchar_t Name[128]{};
        GetClassNameW( Item, Name, 128 );
        RECT Area{};
        GetWindowRect( Item, &Area );
        if( IsWindowVisible( Item ) ) Out.text_.append( QString( "%1 pid%2 %3x%4 %5" ).arg( quintptr( Item ), 0, 16 ).arg( Process ).arg( Area.right - Area.left ).arg( Area.bottom - Area.top ).arg( QString::fromWCharArray( Name ).left( 28 ) ) );
        return TRUE;
    }, reinterpret_cast<LPARAM>( &All ) );
    return QString( "자식 창 %1, 다른 프로세스 %2, 보이는 것 {%3}" ).arg( All.total_ ).arg( All.foreign_ ).arg( All.text_.join( " | " ) );
}
inline QString NativeFocus()
{
    GUITHREADINFO Info{ sizeof( GUITHREADINFO ) };
    GetGUIThreadInfo( 0, &Info );
    wchar_t Name[128]{};
    if( Info.hwndFocus ) GetClassNameW( Info.hwndFocus, Name, 128 );
    DWORD Process = 0;
    GetWindowThreadProcessId( Info.hwndFocus, &Process );
    QString Image;
    if( auto Handle = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Process ) )
    {
        wchar_t Path[1024]{};
        DWORD Size = 1024;
        if( QueryFullProcessImageNameW( Handle, 0, Path, &Size ) ) Image = QFileInfo( QString::fromWCharArray( Path ) ).fileName();
        CloseHandle( Handle );
    }
    return QString( "키 입력 %1 pid%2 (%3)" ).arg( QString::fromWCharArray( Name ).left( 40 ) ).arg( Process ).arg( Image );
}
inline void PressKey( WORD Code )
{
    INPUT Events[2]{};
    Events[0].type = Events[1].type = INPUT_KEYBOARD;
    Events[0].ki.wVk = Events[1].ki.wVk = Code;
    Events[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput( 2, Events, sizeof( INPUT ) );
}
// 운영체제, 애플리케이션, 터미널 위젯의 세 지점 중 어디까지 입력이 왔는지 기록한다.
class MoveInputTrace final : public QObject, public QAbstractNativeEventFilter
{
public:
    explicit MoveInputTrace( QWidget* Target, std::function<void( const QString& )> Log )
        : target_( Target ), log_( std::move( Log ) )
    {
        qApp->installNativeEventFilter( this );
        qApp->installEventFilter( this );
        tap_.watch_ = this;
        target_->installEventFilter( &tap_ );
        connect( qApp, &QApplication::focusChanged, this, [this] { record( "focus", QApplication::focusWidget(), 0 ); } );
    }
    ~MoveInputTrace() override
    {
        qApp->removeNativeEventFilter( this );
        qApp->removeEventFilter( this );
        if( target_ ) target_->removeEventFilter( &tap_ );
    }
    void record( const QString& Where, const QObject* Object, int Key ) const
    {
        if( !target_ ) return;
        const auto Name = []( const QObject* O ) { return O ? QString::fromLatin1( O->metaObject()->className() ) : QStringLiteral( "-" ); };
        const auto* Main = target_->window();
        const auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        log_( QString( "%1 key=%2 to=%3 focus=%4 object=%5 windowFocus=%6 WA_IME=%7 input=%8 registered=%9 %10" )
            .arg( Where ).arg( Key ).arg( Name( Object ), Name( QApplication::focusWidget() ),
                Name( QGuiApplication::focusObject() ), Name( Main->focusWidget() ) )
            .arg( target_->testAttribute( Qt::WA_InputMethodEnabled ) )
            .arg( target_->inputMethodQuery( Qt::ImEnabled ).toBool() )
            .arg( Bridge && Bridge->For( target_ ) && Bridge->For( target_ )->Main() == Main ).arg( NativeFocus() ) );
    }
    bool eventFilter( QObject* Object, QEvent* Event ) override
    {
        if( Event->type() == QEvent::KeyPress || Event->type() == QEvent::ShortcutOverride )
            record( Event->type() == QEvent::KeyPress ? "key" : "override", Object, static_cast<QKeyEvent*>( Event )->key() );
        else if( Event->type() == QEvent::InputMethod ) record( "ime", Object, 0 );
        return false;
    }
    bool nativeEventFilter( const QByteArray& Type, void* Event, qintptr* ) override
    {
        if( Type != "windows_generic_MSG" ) return false;
        const auto* Msg = static_cast<MSG*>( Event );
        if( Msg->message == WM_KEYDOWN || Msg->message == WM_IME_STARTCOMPOSITION )
            record( QString( "HWND %1" ).arg( quintptr( Msg->hwnd ), 0, 16 ), QWidget::find( WId( Msg->hwnd ) ), int( Msg->wParam ) );
        return false;
    }
private:
    struct TerminalTap final : QObject
    {
        MoveInputTrace* watch_ = nullptr;
        bool eventFilter( QObject* Object, QEvent* Event ) override
        {
            if( Event->type() == QEvent::KeyPress || Event->type() == QEvent::ShortcutOverride )
                watch_->record( Event->type() == QEvent::KeyPress ? "terminal.key" : "terminal.override",
                    Object, static_cast<QKeyEvent*>( Event )->key() );
            return false;
        }
    } tap_;
    QPointer<QWidget> target_;
    std::function<void( const QString& )> log_;
};
enum class MovePart { Documents, Close, Terminal, Video };
inline void MultiWindowMoveUi( QMainUI* Main, MovePart Part = MovePart::Documents )
{
    if( QGuiApplication::platformName() != "windows" ) QSKIP( "Requires native Windows keyboard input" );
    const auto Dir = qEnvironmentVariable( "HC_UI_ARTIFACT_DIR" );
    const auto LogName = Part == MovePart::Documents ? "keyboard.txt" : Part == MovePart::Close ? "close-focus.txt" : Part == MovePart::Terminal ? "terminal-move.txt" : "video-move.txt";
    QFile Log( QDir( Dir ).filePath( LogName ) );
    if( !Dir.isEmpty() ) QVERIFY( Log.open( QIODevice::WriteOnly | QIODevice::Truncate ) );
    const auto Note = [&]( const QString& Text ) {
        qInfo().noquote() << "MOVE" << Text;
        if( Log.isOpen() )
        {
            Log.write( QByteArray::number( GetTickCount64() ) + " " + Text.toUtf8() + '\n' );
            Log.flush();
        }
    };
    QStringList Failures;
    WorkspaceHarness H( Main );
    H.GuardDialogs();
    QVERIFY( H.Prepare() );
    auto& App = Main->Windows();
    const auto Cleanup = qScopeGuard( [&] { if( App.All().size() > 1 ) App.GatherAll( Main ); } );
    const auto Id = H.Add( "분리", PanelLayout::Preset::SideBySide, { "d-1", "d-2" } );
    QVERIFY( !Id.isEmpty() );
    const auto Folder = H.Path( "d-1" );
    QVERIFY( H.Put( Folder + "/guide.md", "# Synthetic\n\n## Part one\n\ntext\n" ) );
    QVERIFY( H.Put( Folder + "/notes.rst", "Synthetic\n=========\n\nPart one\n--------\n\ntext\n" ) );
    QImage Picture( 640, 480, QImage::Format_RGB32 );
    Picture.fill( QColor( "#2f7d4f" ) );
    QVERIFY( Picture.save( Folder + "/a1.png" ) );
    {
        QPdfWriter Writer( Folder + "/paper.pdf" );
        QPainter Paint( &Writer );
        Paint.setFont( QFont( "Arial", 40 ) );
        for( int I = 1; I <= 8; ++I )
        {
            if( I > 1 ) Writer.newPage();
            Paint.drawText( 600, 1200, QString( "Synthetic page %1" ).arg( I ) );
        }
    }
    const auto Book = hc::document::epub::CreateBook( { "Synthetic book", {}, "en", "Synthetic chapter" } );
    QVERIFY( H.Put( Folder + "/book.epub", Book.bytes_ ) );
    for( const auto& Name : { "sample.docx", "sample.xlsx", "sample.hwp" } ) QFile::copy( QCoreApplication::applicationDirPath() + "/fixtures/" + Name, Folder + '/' + Name );
    QVERIFY( H.Put( Folder + "/01.mp4", "one" ) );
    QVERIFY( H.Manager()->Switch( Id ) && H.Ready() );
    auto* Page = H.Manager()->Current();
    auto* Tree = Page->Tree();
    auto* Home = qobject_cast<QStackedWidget*>( Tree->parentWidget() );
    QVERIFY( Home );
    const QPointer<CmpPanel> A = H.At( 0 ), B = H.At( 1 );
    QTRY_VERIFY_WITH_TIMEOUT( H.Model( 0 )->rowCount() >= 7, 10000 );

    QPointer<QMainUI> Second;
    const auto Shot = []( QWidget* Window, const QString& Name ) {
        const auto Out = qEnvironmentVariable( "HC_UI_ARTIFACT_DIR" );
        const QRect Area( Window->mapToGlobal( QPoint() ) - Window->screen()->geometry().topLeft(), Window->size() );
        if( !Out.isEmpty() ) Window->screen()->grabWindow( 0, Area.x(), Area.y(), Area.width(), Area.height() ).save( QDir( Out ).filePath( Name + ".png" ) );
    };
    double Took = 0;
    const auto Go = [&]( bool Out ) {
        const auto Before = MovePrivateMiB();
        QElapsedTimer Clock;
        Clock.start();
        if( Out ) Second = App.Detach( Id, Main );
        auto* Window = Out ? Second.data() : App.Merge( Id, Main );
        if( !Window || Page->Tree() != Tree || Tree->window() != Window || !A || !B ) return false;
        QApplication::processEvents();
        Took = Clock.nsecsElapsed() / 1e6;
        const bool Active = QTest::qWaitForWindowActive( Window, 5000 );
        Note( QString( "이동 %1 ms, %2 MiB, 창 %3, %4" ).arg( Took ).arg( MovePrivateMiB() - Before )
            .arg( Window->winId(), 0, 16 ).arg( NativeFocus() ) );
        return Active;
    };
    const auto Anchors = [&] {
        QStringList Result;
        for( auto* Item : B->findChildren<QWidget*>() ) if( Item->testAttribute( Qt::WA_NativeWindow ) && Item->isVisible() ) Result.append( QString( "%1:%2" ).arg( Item->metaObject()->className() ).arg( Item->internalWinId(), 0, 16 ) );
        return Result.join( ' ' );
    };
    bool Active = false;
    if( Part == MovePart::Documents )
    {
        // 파일 목록이 새 창에서 키를 받는가.
        auto* Grid = H.Grid( 0 );
        const auto Row = [&] { return Grid->BaseView()->focusedRowIndex(); };
        QVERIFY( H.Focus( 0, "guide.md" ) );
        A->SetFocusView( A->CurrentTabIndex() );
        const auto Plain = quintptr( Main->winId() );
        Active = Go( true );
        int Before = Row();
        QVERIFY( Active );
        PressKey( VK_UP );
        if( !QTest::qWaitFor( [&] { return Row() != Before; }, 1500 ) ) Failures << "목록 " + NativeFocus();
        Note( QString( "목록: 활성 %1, 옮기는 데 %2 ms, 행 %3 -> %4, 메인 창 핸들 그대로 %5, %6" ).arg( Active ).arg( Took, 0, 'f', 1 ).arg( Before ).arg( Row() ).arg( Plain == quintptr( Main->winId() ) ).arg( Natives( Second ) ) );
        Shot( Second, "probe-list-away" );
        Active = Go( false );
        Before = Row();
        QVERIFY( Active );
        PressKey( VK_DOWN );
        if( !QTest::qWaitFor( [&] { return Row() != Before; }, 1500 ) ) Failures << "목록 " + NativeFocus();
        Note( QString( "목록 되돌림: 활성 %1, %2 ms, 행 %3 -> %4" ).arg( Active ).arg( Took, 0, 'f', 1 ).arg( Before ).arg( Row() ) );

        QVERIFY( H.Focus( 0, "guide.md" ) );
        QVERIFY( Grid->BeginRename( Grid->CursorIndexForMenu(), true, {} ) );
        QPointer<QLineEdit> Editor = Grid->findChild<QLineEdit*>( "hc.file.renameEditor" );
        QVERIFY( Editor );
        Editor->setText( "renamed" );
        for( const bool Out : { true, false } )
        {
            QVERIFY( Go( Out ) );
            if( ( Editor && Editor->isVisible() ) || !QFile::exists( Folder + "/guide.md" ) || QFile::exists( Folder + "/renamed" ) )
                Failures << "이름 변경 취소";
            const auto Start = Row();
            PressKey( Out ? VK_UP : VK_DOWN );
            if( !QTest::qWaitFor( [&] { return Row() != Start; }, 1000 ) ) Failures << "이름 변경 뒤 목록 " + NativeFocus();
        }

        // 클릭의 mouse-up은 다른 프로세스가 처리한다. 키를 받는 실제 창이 이 패널 아래로 올 때까지 확인한다.
        const auto ViewerInput = [&] {
            QElapsedTimer Wait;
            Wait.start();
            const auto Ready = QTest::qWaitFor( [&] {
                GUITHREADINFO Info{ sizeof( GUITHREADINFO ) };
                if( !GetGUIThreadInfo( 0, &Info ) || !Info.hwndFocus ) return false;
                DWORD Process = 0;
                GetWindowThreadProcessId( Info.hwndFocus, &Process );
                wchar_t Name[128]{};
                GetClassNameW( Info.hwndFocus, Name, 128 );
                return Process != GetCurrentProcessId() && !QString::fromWCharArray( Name ).startsWith( "HyperViewer.Container" )
                    && IsChild( reinterpret_cast<HWND>( B->winId() ), Info.hwndFocus );
            }, 2000 );
            Note( QString( "뷰어 입력 전환 %1 ms, %2" ).arg( Wait.elapsed() ).arg( NativeFocus() ) );
            return Ready;
        };
        QList<QPair<QString, QPointer<CDocumentPage>>> Papers;
        const auto State = []( CDocumentPage* Paper ) {
            if( !Paper ) return QString( "없어짐" );
            const auto Data = Paper->Document()->Details().documentState_["documents"].toArray().at( 0 ).toObject();
            return QString( "상태 %1, 문서 %2, 판 %3, 고침 %4, 준비 %5" ).arg( int( Paper->CurrentState() ) ).arg( Data["documentId"].toString().left( 8 ), Data["revision"].toString().left( 10 ) )
                .arg( Data["dirty"].toBool() ).arg( Data["lifecycle"] == "ready" );
        };
        for( const QString& Name : qEnvironmentVariable( "HC_PROBE_NAMES", "in-d-1.txt,guide.md,a1.png,paper.pdf" ).split( ',' ) )
        {
            auto* BeforePaper = B->Document();
            PanelHarness::Activate( B );
            PanelHarness::Activate( A );
            const auto* Action = App.Commands().Action( "hc.tab.openDocument" );
            const bool Selected = H.Focus( 0, Name );
            const bool Ran = Selected && QTest::qWaitFor( [&] { return Action && Action->isEnabled(); }, 5000 ) && H.Run( "hc.tab.openDocument" );
            const bool Opened = Ran && QTest::qWaitFor( [&] {
                auto* Now = B->Document();
                return Now && Now != BeforePaper && ( Now->CurrentState() == CDocumentPage::State::Open
                    || Now->CurrentState() == CDocumentPage::State::ReadOnly );
            }, 20000 );
            auto* Paper = B->Document();
            if( !Opened )
            {
                Note( QString( "%1 열지 못함, 파일 %2, 고름 %3, 실행 %4, %5, %6" ).arg( Name )
                    .arg( QFileInfo( Folder + '/' + Name ).size() ).arg( Selected ).arg( Ran ).arg( State( Paper ) )
                    .arg( Paper ? Paper->Document()->Error() : QString{} ) );
                Failures << Name + " 열지 못함";
                continue;
            }
            Papers.append( { Name, Paper } );
            const bool Text = Name.endsWith( ".txt" ) || Name.endsWith( ".md" ) || Name.endsWith( ".rst" );
            const bool Edited = Text && EditPaper( Paper );
            const auto Hit = [&]( const QString& Label, bool Click ) {
                if( Click ) H.Click( B->mapToGlobal( QPoint( B->width() / 3, B->height() / 2 ) ) );
                const bool Received = ViewerInput();
                const auto Focus = NativeFocus();
                const auto Read = [&] { return Paper->Document()->Details().documentState_["documents"].toArray().at( 0 ).toObject(); };
                const auto Old = Read();
                PressKey( Text ? 'Z' : VK_NEXT );
                const bool Changed = QTest::qWaitFor( [&] { return Text ? Read().value( "revision" ) != Old.value( "revision" ) : Read().value( "view" ) != Old.value( "view" ); }, 1700 );
                Note( QString( "%1 입력 %2, %3, %4, 변화 %5" ).arg( Label ).arg( Click ).arg( Focus, State( Paper ) ).arg( Changed ) );
                if( !Changed ) Note( "보기 상태 " + QString::fromUtf8( QJsonDocument( Read().value( "view" ).toObject() ).toJson( QJsonDocument::Compact ).left( 512 ) ) );
                if( !Received || ( !Changed && ( Text || Name.endsWith( ".pdf" ) ) ) ) Failures << Label + Focus;
            };
            QTest::qWait( Name.endsWith( ".epub" ) ? 5000 : 2500 );
            Note( QString( "%1 처음: 편집 %2, %3, 자리 [%4], %5" ).arg( Name ).arg( Edited ).arg( State( Paper ), Anchors(), Natives( Main ) ) );
            Hit( Name + " 처음", true );
            Shot( Main, "probe-" + Name + "-0" );
            for( const bool Out : { true, false } )
            {
                Active = Go( Out );
                QVERIFY( Active );
                QWidget* Window = Out ? static_cast<QWidget*>( Second.data() ) : Main;
                const QString Label = Name + ( Out ? " 나감" : " 되돌림" );
                Note( QString( "%1: 활성 %2, %3 ms, %4, 자리 [%5], %6" ).arg( Label ).arg( Active ).arg( Took, 0, 'f', 1 ).arg( State( Paper ), Anchors(), Natives( Window ) ) );
                Hit( Label + " 바로", false );
                Hit( Label + " 클릭", true );
                Shot( Window, "probe-" + Name + ( Out ? "-1away" : "-2back" ) );
            }
        }
        // 한꺼번에 여러 번 옮긴 뒤에도 뒤에 있던 문서가 살아 있는가.
        for( const auto& [Name, Paper] : Papers ) { QVERIFY( Paper ); Note( QString( "마지막 %1: %2" ).arg( Name, State( Paper ) ) ); }

        // 빠른 보기: 다른 프로세스의 창이 따라오는가.
        for( const QString& Name : qEnvironmentVariable( "HC_PROBE_QUICK" ).split( ',', Qt::SkipEmptyParts ) )
        {
            PanelHarness::Activate( B );
            PanelHarness::Activate( A );
            // 옮긴 뒤에는 H.Set()이 이 창에 남은 다른 워크스페이스를 가리킨다.
            const QPointer<CPanelSet> Owner = H.Set();
            const auto Surface = [&]() -> QtPluginViewerSurface* {
                // 앞 문서 탭의 화면은 빠른 보기를 여는 동안에도 보일 수 있다.
                auto* Quick = Owner ? Owner->Quick().view_.data() : nullptr;
                if( !Quick ) return nullptr;
                for( auto* Item : Quick->findChildren<QtPluginViewerSurface*>() ) if( Item->isVisible() ) return Item;
                return nullptr;
            };
            const auto View = [&] {
                const auto* Item = Surface();
                const auto Data = Item ? Item->Details().documentState_["documents"].toArray().at( 0 ).toObject() : QJsonObject{};
                return QString( "문서 %1 (%2), 준비 %3, 자식 %4" ).arg( Data["displayName"].toString(), Data["documentId"].toString().left( 8 ) )
                    .arg( Data["lifecycle"] == "ready" ).arg( Item ? Item->Details().child_ : "없음" );
            };
            const bool Picked = H.Focus( 0, Name );
            const bool Ran = H.Run( "hc.viewer.quick" );
            const bool Shown = QTest::qWaitFor( [&] {
                auto* Item = Surface();
                if( !Item || !Item->IsReady() ) return false;
                const auto Data = Item->Details().documentState_["documents"].toArray().at( 0 ).toObject();
                return Data["displayName"] == Name && Data["lifecycle"] == "ready";
            }, 40000 );
            Note( QString( "빠른 보기 %1: 고름 %2, 실행 %3, 표시 %4, %5, %6" ).arg( Name ).arg( Picked ).arg( Ran ).arg( Shown ).arg( View(), Natives( Main ) ) );
            if( !Shown )
            {
                Failures << Name + " 빠른 보기";
                if( auto* Quick = H.Set()->Quick().view_.data() ) emit Quick->CloseRequested();
                continue;
            }
            H.Click( B->mapToGlobal( QPoint( B->width() / 2, B->height() / 2 ) ) );
            if( !ViewerInput() ) Failures << Name + " 빠른 보기 처음";
            const QPointer<QtPluginViewerSurface> Original = Surface();
            Shot( Main, "probe-quick-" + Name + "-0" );
            for( const bool Out : { true, false } )
            {
                Active = Go( Out );
                QVERIFY( Active );
                QWidget* Window = Out ? static_cast<QWidget*>( Second.data() ) : Main;
                Note( QString( "빠른 보기 %1 %2: 활성 %3, %4 ms, %5, %6" ).arg( Name, Out ? "나감" : "되돌림" ).arg( Active ).arg( Took, 0, 'f', 1 ).arg( View(), Natives( Window ) ) );
                QVERIFY( Original && Surface() == Original );
                for( bool Click : { false, true } )
                {
                    if( Click ) H.Click( B->mapToGlobal( QPoint( B->width() / 2, B->height() / 2 ) ) );
                    const bool Received = ViewerInput();
                    const auto Read = [&] { return Original->Details().documentState_["documents"].toArray().at( 0 ).toObject(); };
                    const auto Old = Read();
                    PressKey( VK_NEXT );
                    const bool Changed = QTest::qWaitFor( [&] { return Read() != Old; }, 1200 );
                    Note( QString( "%1 클릭 %2, %3, 변화 %4" ).arg( Name ).arg( Click ).arg( NativeFocus() ).arg( Changed ) );
                    if( !Received || ( Name.endsWith( ".pdf" ) && !Changed ) ) Failures << Name + " 빠른 보기 " + NativeFocus();
                }
                Note( QString( "빠른 보기 %1 %2 클릭: %3, %4, 앞 창 %5" ).arg( Name, Out ? "나감" : "되돌림", NativeFocus(), View() ).arg( Window->isActiveWindow() ) );
                Shot( Window, "probe-quick-" + Name + ( Out ? "-1away" : "-2back" ) );
            }
            A->SetFocusView( A->CurrentTabIndex() );
            QTest::qWait( 200 );
            H.Run( "hc.viewer.quick" );
            QTest::qWait( 800 );
        }

    }

    // 키보드를 쥔 문서를 닫아도 그 창이 앞에 남아 다음 키를 받는가.
    if( Part == MovePart::Close )
    {
        const QPointer<CPanelSet> Owner = H.Set();
        const QPointer<CGridView> Left = H.Grid( 0 ), Right = H.Grid( 1 );
        const auto Rows = [&] { return std::pair( Left ? Left->BaseView()->focusedRowIndex() : -1, Right ? Right->BaseView()->focusedRowIndex() : -1 ); };
        const auto Viewer = [&]() -> QtPluginViewerSurface* {
            auto* Quick = Owner ? Owner->Quick().view_.data() : nullptr;
            if( Quick ) for( auto* Item : Quick->findChildren<QtPluginViewerSurface*>() ) if( Item->isVisible() ) return Item;
            return nullptr;
        };
        for( int Moves = 0; Moves < 3; ++Moves )
            for( const bool Quick : { false, true } )
            {
                const auto Label = QString( "%1 %2" ).arg( Quick ? "빠른 보기" : "문서 탭", Moves == 0 ? "원래 창" : Moves == 1 ? "분리한 창" : "합친 창" );
                PanelHarness::Activate( B );
                PanelHarness::Activate( A );
                QVERIFY( H.Focus( 0, "paper.pdf" ) );
                const auto* Action = App.Commands().Action( "hc.tab.openDocument" );
                QVERIFY( Quick || QTest::qWaitFor( [&] { return Action && Action->isEnabled(); }, 5000 ) );
                QVERIFY( H.Run( Quick ? "hc.viewer.quick" : "hc.tab.openDocument" ) );
                QVERIFY2( QTest::qWaitFor( [&] {
                    if( Quick ) return Viewer() && Viewer()->IsReady()
                        && Viewer()->Details().documentState_["documents"].toArray().at( 0 ).toObject()["lifecycle"] == "ready";
                    auto* Paper = B->Document();
                    return Paper && ( Paper->CurrentState() == CDocumentPage::State::Open || Paper->CurrentState() == CDocumentPage::State::ReadOnly );
                }, 20000 ), qPrintable( Label ) );
                for( int Move = 0; Move < Moves; ++Move ) QVERIFY( Go( Move == 0 ) );
                QWidget* Window = Moves == 1 ? static_cast<QWidget*>( Second.data() ) : Main;
                const auto Root = reinterpret_cast<HWND>( Window->winId() );
                // 화면 오른쪽에는 다른 프로그램의 알림이 떠 있을 수 있다.
                H.Click( B->mapToGlobal( QPoint( B->width() / 4, B->height() / 2 ) ) );
                const bool Entered = QTest::qWaitFor( [&] {
                    const auto Focus = hc::document::KeyboardFocusWindow();
                    DWORD Process = 0;
                    if( Focus ) GetWindowThreadProcessId( Focus, &Process );
                    return Focus && Process != GetCurrentProcessId() && IsChild( Root, Focus );
                }, 5000 );
                if( Quick ) emit Owner->Quick().view_->CloseRequested();
                else
                {
                    INPUT Keys[4]{};
                    for( auto& Key : Keys ) Key.type = INPUT_KEYBOARD;
                    Keys[0].ki.wVk = Keys[3].ki.wVk = VK_CONTROL;
                    Keys[1].ki.wVk = Keys[2].ki.wVk = 'W';
                    Keys[2].ki.dwFlags = Keys[3].ki.dwFlags = KEYEVENTF_KEYUP;
                    SendInput( 4, Keys, sizeof( INPUT ) );
                }
                const bool Closed = QTest::qWaitFor( [&] { return Quick ? !Viewer() : !B->Document(); }, 5000 );
                // 도우미가 자기 창을 다 정리한 뒤까지 본다. 그때 키보드가 숨은 창으로 넘어가면 안 된다.
                QTest::qWait( 1500 );
                const auto Focus = hc::document::KeyboardFocusWindow();
                const bool Front = GetForegroundWindow() == Root && Focus && ( Focus == Root || ( IsChild( Root, Focus ) && IsWindowVisible( Focus ) ) );
                const auto Before = Rows();
                bool Typed = false;
                for( const WORD Code : { VK_DOWN, VK_UP } )
                {
                    if( Typed ) break;
                    PressKey( Code );
                    Typed = QTest::qWaitFor( [&] { return Rows() != Before; }, 1000 );
                }
                Note( QString( "닫기 %1: 들어감 %2, 닫힘 %3, 앞 %4, 다음 키 %5, %6" ).arg( Label ).arg( Entered ).arg( Closed ).arg( Front ).arg( Typed ).arg( NativeFocus() ) );
                if( !Entered || !Closed || !Front || !Typed ) Failures << Label;
                if( Moves == 1 ) QVERIFY( Go( false ) );
            }
    }

    // 터미널: 셸과 화면이 그대로인가.
    if( Part == MovePart::Terminal )
    {
        const QPointer<CTerminalPage> Shown = new CTerminalPage( {}, {}, {} );
        auto* View = new hc::terminal::CTerminalView( Shown );
        static_cast<QVBoxLayout*>( Shown->layout() )->insertWidget( 0, View, 1 );
        QVERIFY( B->OpenToolTab( Shown, "terminal" ) >= 0 );
        MoveInputTrace Trace( View, Note );
        QByteArray Typed;
        QProcess Shell;
        QObject::connect( &Shell, &QProcess::readyReadStandardOutput, View, [&] { View->Feed( Shell.readAllStandardOutput() ); } );
        QObject::connect( View, &hc::terminal::CTerminalView::BytesReady, &Shell, [&]( QByteArray Data ) { Typed += Data; Shell.write( Data.replace( "\r", "\r\n" ) ); } );
        Shell.start( QDir::toNativeSeparators( qEnvironmentVariable( "SystemRoot" ) + "/System32/cmd.exe" ), { "/d", "/q" } );
        QTRY_COMPARE( Shell.state(), QProcess::Running );
        View->setFocus();
        Shell.write( "echo before-move\r\n" );
        QTest::qWait( 700 );
        for( const bool Out : { true, false } )
        {
            Active = Go( Out );
            if( !Active ) { Failures << "터미널 창 활성화 " + NativeFocus(); break; }
            QCOMPARE( Shell.state(), QProcess::Running );
            Trace.record( "before", View, 0 );
            Note( QString( "터미널 입력 직전 %1, Qt %2" ).arg( NativeFocus(), QApplication::focusWidget() ? QApplication::focusWidget()->metaObject()->className() : "-" ) );
            QElapsedTimer Input;
            Input.start();
            Typed.clear();
            PressKey( 'E' );
            const auto FirstKey = QTest::qWaitFor( [&] { return !Typed.isEmpty(); }, 1000 );
            const auto FirstMs = Input.elapsed();
            if( FirstKey )
            {
                for( const char Letter : QByteArray( "CHO" ) ) PressKey( WORD( Letter ) );
                PressKey( VK_SPACE );
                PressKey( Out ? 'A' : 'B' );
                PressKey( VK_RETURN );
            }
            Note( QString( "터미널 첫 입력 %1 ms, 수신 %2" ).arg( FirstMs ).arg( FirstKey ) );
            if( FirstKey ) (void)QTest::qWaitFor( [&] { return Typed.contains( '\r' ); }, 1000 );
            Note( "터미널 입력 " + QString::fromLatin1( Typed.toHex() ) );
            if( !Typed.toLower().contains( Out ? "echo a" : "echo b" ) ) Failures << "터미널 " + NativeFocus();
            Note( QString( "터미널 %1: 활성 %2, %3 ms, 셸 %4, 화면 {%5}" ).arg( Out ? "나감" : "되돌림" ).arg( Active ).arg( Took, 0, 'f', 1 ).arg( int( Shell.state() ) ).arg( TerminalText( View ).simplified().right( 90 ) ) );
            Shot( Out ? static_cast<QWidget*>( Second.data() ) : Main, QString( "probe-terminal-%1" ).arg( Out ) );
        }
        Shell.kill();
        Shell.waitForFinished( 3000 );
        B->CloseTab();
    }

    // 동영상: 재생이 끊기지 않는가.
    if( Part == MovePart::Video )
    {
        using namespace hc::video;
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        auto* Control = Bridge->findChild<QuickVideo*>();
        auto* Client = Control ? Control->findChild<VideoClient*>() : nullptr;
        QVERIFY( Client );
        qputenv( "HC_VIDEO_PATTERN_TEST", "1" );
        auto General = hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject();
        auto Video = hc::defaults::VideoPlayer();
        Video["quickAction"] = "play";
        General["videoPlayer"] = Video;
        QVERIFY( hc::settings::AppSettings().Put( hc::settings::Section::General, General ) );
        Bridge->ReloadVideoSettings();
        QVERIFY( QDir( Folder ).exists( "01.mp4" ) );
        const auto Session = [&]() -> IVideoSession* {
            for( auto* Item : Client->findChildren<IVideoSession*>() ) if( Item->Snapshot().state_ != hc::video::State::Idle ) return Item;
            return nullptr;
        };
        PanelHarness::Activate( B );
        PanelHarness::Activate( A );
        const bool Focused = H.Focus( 0, "01.mp4" );
        H.Grid( 0 )->EnsureKeyboardFocusOnView();
        Bridge->Action( "hc.audio.playPause" )->setEnabled( false );
        const bool Ran = Bridge->ExecuteCommand( "hc.audio.playPause" );
        Note( QString( "동영상 고름 %1, 실행 %2" ).arg( Focused ).arg( Ran ) );
        const bool Started = Ran && QTest::qWaitFor( [&] { return Session() && Session()->Snapshot().state_ == hc::video::State::Playing; }, 20000 );
        Note( QString( "동영상 시작 %1" ).arg( Started ) );
        if( !Started ) Failures << "동영상 시작";
        if( Started )
        {
            const QPointer<IVideoSession> First = Session();
            const auto Where = [&] { return First ? QString( "상태 %1, 위치 %2" ).arg( int( First->Snapshot().state_ ) ).arg( First->Snapshot().positionMs_ ) : QString( "세션 없음" ); };
            QTest::qWait( 1000 );
            Note( QString( "동영상 처음: %1, 자리 [%2]" ).arg( Where(), Anchors() ) );
            Shot( Main, "probe-video-0" );
            for( const bool Out : { true, false } )
            {
                Active = Go( Out );
                QVERIFY( Active );
                QVERIFY( First && Session() == First );
                const auto At = Where();
                const auto Position = First->Snapshot().positionMs_;
                if( !QTest::qWaitFor( [&] { return First && First->Snapshot().positionMs_ > Position; }, 1500 ) )
                    Failures << "동영상 재생 멈춤";
                Note( QString( "동영상 %1: 활성 %2, %3 ms, %4 -> %5, 자리 [%6]" ).arg( Out ? "나감" : "되돌림" ).arg( Active ).arg( Took, 0, 'f', 1 ).arg( At, Where(), Anchors() ) );
                Shot( Out ? static_cast<QWidget*>( Second.data() ) : Main, QString( "probe-video-%1" ).arg( Out ? "1away" : "2back" ) );
            }
            const auto Quick = H.Set()->Quick().view_;
            QPointer<VideoPlayerWidget> Player = Quick ? Quick->findChild<VideoPlayerWidget*>( "hc.quickVideo" ) : nullptr;
            QVERIFY( Player );
            emit Player->PipRequested();
            QTRY_VERIFY( Client->OwnsPip() && Player && Player->IsAway() );
            const auto Pip = Client->PipId();
            for( const bool Out : { true, false } )
            {
                QVERIFY( Go( Out ) );
                const bool Kept = Client->OwnsPip() && Client->PipId() == Pip && Player && Player->IsAway();
                Note( QString( "PIP %1 유지 %2" ).arg( Out ? "나감" : "되돌림" ).arg( Kept ) );
                if( !Kept ) Failures << "PIP";
            }
            if( Client->OwnsPip() )
            {
                auto* Taken = Client->TakePip( Place::Panel );
                Taken->Close();
                Taken->deleteLater();
            }
        }
        if( auto* Quick = H.Set()->Quick().view_.data() ) emit Quick->CloseRequested();
        QTest::qWait( 1000 );
        qunsetenv( "HC_VIDEO_PATTERN_TEST" );
    }
    Note( "실패 " + Failures.join( ", " ) );
    QVERIFY2( Failures.isEmpty(), qPrintable( Failures.join( ", " ) ) );
}

// 링크 만들기 창이 떠 있는 동안 폴더 목록이 새로 고쳐져도 정해 둔 원본으로 링크를 만든다.
inline void MultiWindowLinkPromptUi( QMainUI* Main )
{
    PanelHarness H( Main );
    auto* Panel = H.At( 0 );
    QVERIFY( Panel && H.Go( Panel, "links" ) );
    PanelHarness::Activate( Panel );
    QVERIFY( H.Focus( 0, "in-links.txt" ) );
    const QPointer<CFSModel> Folder = H.Model( 0 );
    QVERIFY( Folder );
    const int Rows = Folder->rowCount();
    const auto Link = H.Path( "links/made.txt" );
    bool Changed = false, Typed = false, Answered = false;
    QTimer Answer;
    QObject::connect( &Answer, &QTimer::timeout, &Answer, [&] {
        auto* Modal = QApplication::activeModalWidget();
        if( !Modal || Modal->objectName() != "hc.mklink.dialog" ) return;
        auto* Dialog = static_cast<hc::ui::DialogShell*>( Modal );
        if( !Changed )
        {
            Changed = PanelHarness::Put( H.Path( "links/later.txt" ), "x" );
            (void)TyStCommandMgr::GetInstance()->Bridge()->Dispatch( "hc.navigate.refresh", {}, "test", Folder->index( 0, 0 ) );
            return;
        }
        if( !Folder || Folder->IsLoading() || Folder->rowCount() <= Rows ) return;
        if( !Typed )
        {
            Typed = true;
            Dialog->findChild<QLineEdit*>( "hc.mklink.editor" )->setText( QDir::toNativeSeparators( Link ) );
            return;
        }
        if( !Dialog->AcceptButton()->isEnabled() || !Dialog->findChild<QLabel*>( "hc.mklink.preview" )->accessibleName().contains( "made.txt" ) ) return;
        Answer.stop();
        Answered = true;
        Dialog->AcceptButton()->click();
    } );
    Answer.start( 100 );
    const auto Leave = qScopeGuard( [] { if( auto* Dialog = QApplication::activeModalWidget() ) Dialog->close(); } );
    QVERIFY( H.Run( "hc.file.mklink" ) );
    QTRY_VERIFY_WITH_TIMEOUT( Answered, 15000 );
    QTRY_VERIFY_WITH_TIMEOUT( QFileInfo::exists( Link ), 10000 );
}
}

#define HC_MULTI_WINDOW_MOVE_SLOTS \
    void multiWindowDragSelectionUi() { hc::tests::MultiWindowDragSelectionUi( main_ ); } \
    void multiWindowFrameUi() { hc::tests::MultiWindowFrameUi( main_ ); } \
    void multiWindowSurvivorUi() { hc::tests::MultiWindowSurvivorUi( main_ ); } \
    void multiWindowRetiredSignalsUi() { hc::tests::MultiWindowRetiredSignalsUi( main_ ); } \
    void multiWindowRetireUi() { hc::tests::MultiWindowRetireUi( main_ ); } \
    void multiWindowCurrentCardUi() { hc::tests::MultiWindowCurrentCardUi( main_ ); } \
    void multiWindowTabGuardUi() { hc::tests::MultiWindowTabGuardUi( main_ ); } \
    void multiWindowSelectUi() { hc::tests::MultiWindowSelectUi( main_ ); } \
    void multiWindowRehostUi() { hc::tests::MultiWindowRehostUi( main_ ); } \
    void multiWindowLinkPromptUi() { hc::tests::MultiWindowLinkPromptUi( main_ ); } \
    void multiWindowCloseFocusUi() { hc::tests::MultiWindowMoveUi( main_, hc::tests::MovePart::Close ); } \
    void multiWindowMoveTerminalUi() { hc::tests::MultiWindowMoveUi( main_, hc::tests::MovePart::Terminal ); } \
    void multiWindowMoveVideoUi() { hc::tests::MultiWindowMoveUi( main_, hc::tests::MovePart::Video ); } \
    void multiWindowMoveUi() { hc::tests::MultiWindowMoveUi( main_ ); }
