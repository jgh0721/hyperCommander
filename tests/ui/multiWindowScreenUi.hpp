#pragma once

#include "workspacesUi.hpp"
#include "HyperCommander/UIs/dlgOpts.hpp"
#include "UniqueLibs/workspace/ui/workspaceSettingsPage.hpp"
#include "UniqueLibs/audio/audioSession.hpp"
#include "UniqueLibs/qtTranslation.hpp"
#include "HyperCommander/UIs/tabTransfer.hpp"
#include "UniqueLibs/workspace/ui/tabDropOverlay.hpp"
#include "UniqueLibs/workspace/ui/windowClose.hpp"
#include "UniqueLibs/workspace/ui/workspaceBar.hpp"
#include "UniqueLibs/workspace/ui/workspaceConfirm.hpp"
#include "UniqueLibs/workspace/ui/workspaceSwitcher.hpp"
#include <fmstyle/ThemeManager.h>
#include <QContextMenuEvent>
#include <QClipboard>
#include <QMimeData>
#include <QHelpEvent>
#include <QPainter>
#include <QToolTip>
#include <QListWidget>
#include <QScrollArea>
#include <QScrollBar>
#include <QStatusBar>
#include <QScopedValueRollback>
#include <QScopeGuard>

namespace hc::tests
{
// VM 오른쪽 520 물리 픽셀에는 다른 프로그램의 항상 위 알림이 있을 수 있다.
inline QRect MultiWindowArea( QWidget* Window )
{
    auto* Screen = Window->screen();
    auto Area = Screen->availableGeometry();
    Area.setWidth( qMin( Area.width(), qFloor( 1400 / Screen->devicePixelRatio() ) ) );
    return Area.adjusted( 8, 8, -8, -8 );
}

inline QPixmap MultiWindowGrab( QWidget* Window, const QRect& Area )
{
    auto* Screen = Window->screen();
    const auto Local = Area.translated( -Screen->geometry().topLeft() );
    return Screen->grabWindow( 0, Local.x(), Local.y(), Local.width(), Local.height() );
}

inline bool MultiWindowHit( QWidget* Widget, const QPoint& At )
{
    auto* Window = Widget->window();
    const auto Pos = Widget->mapTo( Window, At );
    const auto Ratio = Window->devicePixelRatioF();
    POINT Pt{ qRound( Pos.x() * Ratio ), qRound( Pos.y() * Ratio ) };
    const auto Expected = reinterpret_cast<HWND>( Window->winId() );
    if( !ClientToScreen( Expected, &Pt ) ) return false;
    const auto Actual = GetAncestor( WindowFromPoint( Pt ), GA_ROOT );
    if( Actual == Expected ) return true;
    wchar_t Class[128]{};
    GetClassNameW( Actual, Class, 128 );
    qWarning() << "WindowFromPoint covered" << Widget->objectName() << Pt.x << Pt.y
               << "expected" << Expected << "found" << Actual << QString::fromWCharArray( Class );
    return false;
}

inline void MultiWindowShortcutUi( QMainUI* Main )
{
    using namespace hc::ui::workspace;
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto& App = Main->Windows();
    const auto Cleanup = qScopeGuard( [&] {
        if( auto* Popup = QApplication::activePopupWidget() ) Popup->close();
        if( App.All().size() > 1 ) App.GatherAll( Main );
    } );
    const auto Id = H.Add( "서버", PanelLayout::Preset::SideBySide, { "web01", "db01" } );
    QPointer<QMainUI> Other = App.Detach( Id, Main );
    QVERIFY( Other );
    auto* First = App.Commands().For( Main );
    auto* Second = App.Commands().For( Other );
    QVERIFY( First && Second && First != Second );
    QTRY_VERIFY( Other->isActiveWindow() );
    for( const auto* Key : { "hc.workspace.detach", "hc.workspace.switcher", "hc.tab.new", "hc.search.focus" } )
    {
        auto* A = First->Action( Key );
        auto* B = Second->Action( Key );
        QVERIFY( A && B && A != B );
        const auto Label = A->property( "hc.keyLabel" ).toString();
        qInfo() << Key << Label << B->property( "hc.keyLabel" ) << B->toolTip();
        QVERIFY( !Label.isEmpty() );
        QCOMPARE( B->property( "hc.keyLabel" ).toString(), Label );
        QCOMPARE( B->text(), A->text() );
        QCOMPARE( B->toolTip(), A->toolTip() );
    }
    const bool Native = QGuiApplication::platformName() == "windows";
    const auto SendChord = [&]( WORD Key, bool Alt = false ) {
        const auto Root = reinterpret_cast<HWND>( Other->winId() );
        if( !ActivateTestWindow( Root ) ) return false;
        if( !QTest::qWaitFor( [&] {
            auto* Focus = QApplication::focusWidget();
            return Other->isActiveWindow() && QApplication::activeWindow() == Other && GetForegroundWindow() == Root
                && Focus && Focus->window() == Other && NativeFocusReaches( Focus );
        }, 3000 ) ) return false;
        INPUT Keys[8]{};
        UINT Count = 0;
        const auto Put = [&]( WORD Code, DWORD Flags ) {
            auto& Event = Keys[Count++];
            Event.type = INPUT_KEYBOARD;
            Event.ki.wVk = Code;
            Event.ki.dwFlags = Flags;
        };
        Put( VK_CONTROL, 0 );
        if( Alt ) Put( VK_MENU, 0 );
        Put( VK_SHIFT, 0 );
        Put( Key, 0 );
        Put( Key, KEYEVENTF_KEYUP );
        Put( VK_SHIFT, KEYEVENTF_KEYUP );
        if( Alt ) Put( VK_MENU, KEYEVENTF_KEYUP );
        Put( VK_CONTROL, KEYEVENTF_KEYUP );
        return GetForegroundWindow() == Root && SendInput( Count, Keys, sizeof( INPUT ) ) == Count;
    };
    if( Native ) { QVERIFY( SendChord( VK_OEM_3 ) ); }
    else QTest::keyClick( Other.data(), Qt::Key_QuoteLeft, Qt::ControlModifier | Qt::ShiftModifier );
    QTRY_VERIFY( Other->findChild<CWorkspaceSwitcher*>() );
    auto* Popup = Other->findChild<CWorkspaceSwitcher*>();
    QTRY_VERIFY( Popup->isVisible() );
    QTest::keyClick( Popup, Qt::Key_Escape );
    QTRY_VERIFY( !QApplication::activePopupWidget() );
    QTRY_VERIFY( Other->isActiveWindow() );
    if( Native ) { QVERIFY( SendChord( 'W', true ) ); }
    else QTest::keyClick( Other.data(), Qt::Key_W, Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier );
    QTRY_COMPARE( App.All().size(), 1 );
    QCOMPARE( H.Current(), Id );
}

inline void MultiWindowTabDragUi( QMainUI* Main )
{
    if( QGuiApplication::platformName() != "windows" ) QSKIP( "Requires native Windows drag and drop" );
    WorkspaceHarness H( Main );
    H.GuardDialogs();
    QVERIFY( H.Prepare() );
    auto& App = Main->Windows();
    const auto Old = Main->saveGeometry();
    const auto Cleanup = qScopeGuard( [&] {
        if( App.All().size() > 1 ) App.GatherAll( Main );
        Main->restoreGeometry( Old );
    } );
    auto* From = H.At( 1 );
    QVERIFY( H.Go( From, "원고" ) );
    From->SetTabLock( 0, workspace::TabLockKind::Closed );
    const auto Id = H.Add( "서버", PanelLayout::Preset::SideBySide, { "web01", "db01" } );
    auto* Other = App.Detach( Id, Main );
    QVERIFY( Other );
    auto* To = Other->Panels()->At( 0 );
    QVERIFY( To );
    const auto Left = From->TabIds(), Right = To->TabIds();
    QCOMPARE( Left.size(), 1 );
    QCOMPARE( Right.size(), 1 );
    const QPointer<QWidget> View = From->GetFocusView( 0 );
    QVERIFY( View );
    {
        QScopedValueRollback<int> Fail( CTabTransfer::failAfterForTest_, 1 );
        const auto Error = CTabTransfer::Move( From, To, 0, 0 );
        QCOMPARE( Error, CTabTransfer::tr( "시험용 탭 이동 중단" ) );
        QCOMPARE( From->TabIds(), Left );
        QCOMPARE( To->TabIds(), Right );
        QCOMPARE( From->CurrentTabIndex(), 0 );
        QCOMPARE( To->CurrentTabIndex(), 0 );
        QVERIFY( View && From->GetFocusView( 0 ) == View && View->window() == Main );
    }
    const auto Area = MultiWindowArea( Main );
    auto* Source = From->TabStrip()->tabBar();
    auto* Target = To->TabStrip()->tabBar();
    const auto Width = qMin( 990, Area.width() );
    // 먼저 누른 창이 앞으로 올라와도 위쪽 창의 탭과 끼우기 표시가 보인다.
    Other->showNormal();
    Other->setGeometry( QRect( Area.topLeft(), QSize( Width, 540 ) ) );
    const int Gap = qMin( 270, Area.height() / 3 );
    Main->setGeometry( QRect( Area.topLeft() + QPoint( Area.width() - Width, Gap ),
                              QSize( Width, qMin( 600, Area.height() - Gap ) ) ) );
    const auto Out = qEnvironmentVariable( "HC_UI_ARTIFACT_DIR" );
    const auto Drag = [&]( bool Copy ) {
        Main->raise();
        Main->activateWindow();
        if( !QTest::qWaitForWindowActive( Main ) ) return false;
        QTest::qWait( 240 );
        const auto Start = Source->tabRect( 0 ).center();
        const auto End = Target->tabRect( 0 ).center() - QPoint( 10, 0 );
        if( !MultiWindowHit( Source, Start ) || !MultiWindowHit( Target, End ) ) return false;
        bool Saved = Out.isEmpty();
        bool Inserting = false;
        const bool Arrived = NativeDrag( Source, Start, Target, End, [&] {
            auto* Overlay = Other->findChild<hc::ui::workspace::TabDropOverlay*>();
            const auto Insert = hc::ui::workspace::TabDropOverlay::tr( "‘%1’에 끼우기" ).arg( Other->Panels()->DisplayName( To ) );
            Inserting = Overlay && Overlay->isVisible() && Overlay->accessibleDescription().startsWith( Insert );
            if( !Saved )
            {
                const auto File = QString( "TabDrag-%1-%2-%3.png" ).arg( Copy ? "copy" : "move",
                    fm::style::ThemeManager::instance().scheme() == fm::style::ThemeManager::Scheme::Dark ? "dark" : "light" )
                    .arg( qRound( Main->devicePixelRatioF() * 100 ) );
                Saved = MultiWindowGrab( Main, Area ).save( QDir( Out ).filePath( File ) );
            }
        }, Copy );
        return Arrived && Saved && Inserting;
    };
    QVERIFY( Drag( true ) );
    QTRY_COMPARE( To->TabCount(), 2 );
    QCOMPARE( From->TabIds(), Left );
    QCOMPARE( To->DescribeTab( 0 ).lock_, workspace::TabLockKind::None );
    QVERIFY( To->GetFocusView( 0 ) != View && To->FindTab( Left.first() ) == -1 );
    QVERIFY( Drag( false ) );
    QTRY_COMPARE( To->TabCount(), 3 );
    QCOMPARE( From->TabCount(), 1 );
    QCOMPARE( From->FindTab( Left.first() ), -1 );
    QCOMPARE( To->FindTab( Left.first() ), 0 );
    QCOMPARE( To->DescribeTab( 0 ).lock_, workspace::TabLockKind::Closed );
    QVERIFY( View && To->GetFocusView( 0 ) == View && View->window() == Other );
}

inline void MultiWindowAudioUi( QMainUI* Main )
{
    using namespace hc::ui::workspace;
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto& App = Main->Windows();
    auto* Audio = App.Commands().Audio();
    QVERIFY( Audio );
    const auto Cleanup = qScopeGuard( [&] {
        Audio->Stop();
        if( App.All().size() > 1 ) App.GatherAll( Main );
    } );
    auto* Other = App.OpenWindow( Main );
    QVERIFY( Other );
    auto* First = App.Commands().For( Main )->Workspaces();
    auto* Second = App.Commands().For( Other )->Workspaces();
    for( auto* Window : { Main, Other } )
    {
        auto* Ui = App.Commands().For( Window )->Workspaces();
        Ui->AudioStarted( Window->Panels()->At( 0 ) );
        // 엔진을 열기 전에 세션이 Loading이 되는 순간을 본다. 소리 장치가 없어도 된다.
        QStringList Seen;
        const auto Link = QObject::connect( Audio, &hc::audio::AudioSession::sigTrackChanged, Main, [&] {
            if( Audio->State() != hc::audio::SessionState::Loading ) return;
            for( auto* Watcher : { First, Second } )
                for( const auto& Entry : Watcher->Entries() ) if( Entry.badge_ == Badge::Playing ) Seen.append( Entry.id_ );
        } );
        hc::audio::AudioTrack Track;
        Track.name_ = "probe.wav";
        Audio->Start( { Track }, 0 );
        QObject::disconnect( Link );
        const auto Id = Window->Workspaces()->Current()->Id();
        QCOMPARE( Seen, QStringList( { Id, Id } ) );
    }
}

inline void MultiWindowDeleteUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto& App = Main->Windows();
    auto* Ui = App.Commands().For( Main )->Workspaces();
    const auto Cleanup = qScopeGuard( [&] {
        if( App.All().size() > 1 ) App.GatherAll( Main );
        Ui->FinishUndo();
    } );
    QVERIFY( !Ui->CanInvoke( "hc.workspace.delete" ) );
    Ui->Invoke( "hc.workspace.delete" );
    QVERIFY( !Main->statusBar()->currentMessage().isEmpty() );
    for( const bool Batch : { false, true } )
    {
        auto* Other = App.OpenWindow( Main );
        QVERIFY( Other );
        auto* Second = App.Commands().For( Other )->Workspaces();
        const auto Id = Other->Workspaces()->Current()->Id();
        QVERIFY( Second->CanInvoke( "hc.workspace.delete" ) );
        if( Batch )
        {
            auto Items = Ui->Setups();
            Items.removeIf( [&]( const auto& Item ) { return Item.id_ == Id; } );
            const auto Told = WithAnswers( Main, {}, [&] { Ui->ApplySetups( Items ); } );
            QVERIFY2( Told.isEmpty(), qPrintable( Told ) );
        }
        else
        {
            const auto Remove = [&] { Second->Invoke( "hc.workspace.delete" ); };
            QVERIFY( WithAnswers( Other, {}, Remove ).contains( "[물음]" ) );
            QVERIFY( App.Showing( Id ) == Other );
            QVERIFY( WithAnswers( Other, [] { return true; }, Remove ).contains( "[물음]" ) );
        }
        QTRY_COMPARE( App.All().size(), 1 );
        QVERIFY( !H.Manager()->Find( Id ) );
        Ui->FinishUndo();
    }
}

inline void MultiWindowSettingsUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto& App = Main->Windows();
    const auto Cleanup = qScopeGuard( [&] { if( App.All().size() > 1 ) App.GatherAll( Main ); } );
    auto* Other = App.OpenWindow( Main );
    QVERIFY( Other );
    auto* First = App.Commands().For( Main )->Action( "hc.workspace.switcher" );
    auto* Second = App.Commands().For( Other )->Action( "hc.workspace.switcher" );
    QVERIFY( First && Second );
    const auto Expected = First->property( "hc.keyLabel" ).toString();
    QVERIFY( !Expected.isEmpty() );
    App.Commands().RunFrom( Main, [&]( CommandWindow* ) {
        QMainOpts Dialog( Main );
        Dialog.show();
        QTest::qWait( 150 );
        First->setProperty( "hc.keyLabel", "stale" );
        Second->setProperty( "hc.keyLabel", "stale" );
        bool Ok = false;
        const auto Told = WithAnswers( Main, {}, [&] { Ok = Dialog.SaveSettings(); } );
        QVERIFY2( Ok, qPrintable( Told ) );
        QCOMPARE( First->property( "hc.keyLabel" ).toString(), Expected );
        QCOMPARE( Second->property( "hc.keyLabel" ).toString(), Expected );
    } );

    // 직접 선택의 두 설정이 모두 켜져 있어도 머무름만으로는 창이 늘거나 줄지 않는다.
    const auto Section = hc::settings::Section::General;
    const auto Saved = hc::settings::AppSettings().Read( Section ).toObject();
    const auto Restore = qScopeGuard( [&] { hc::settings::AppSettings().Put( Section, Saved ); } );
    auto General = Saved;
    auto Options = General["workspaces"].toObject();
    Options["newWindow"] = true;
    Options["bringHere"] = true;
    General["workspaces"] = Options;
    QVERIFY( hc::settings::AppSettings().Put( Section, General ) );
    const auto Home = H.Current();
    const auto Remote = Other->Workspaces()->Current()->Id();
    const auto Hidden = H.Add( "숨은 항목", PanelLayout::Preset::One, { "hidden" } );
    QVERIFY( !Hidden.isEmpty() );
    auto* Button = qobject_cast<hc::ui::workspace::CWorkspaceButton*>( App.Commands().For( Main )->Workspaces()->Button() );
    QVERIFY( Button );
    Other->showMinimized();
    Button->hoverRequested( Remote );
    QCOMPARE( App.All().size(), 2 );
    QCOMPARE( App.Showing( Remote ), Other );
    QVERIFY( !Other->isMinimized() );
    QCOMPARE( H.Current(), Home );
    Button->hoverRequested( Hidden );
    QCOMPARE( App.All().size(), 2 );
    QCOMPARE( App.Showing( Hidden ), Main );
    QCOMPARE( App.Showing( Remote ), Other );
}

inline void MultiWindowWidthUi( QMainUI* Main )
{
    for( const bool English : { false, true } )
    {
        std::unique_ptr<QTranslator> Language;
        if( English )
        {
            Language.reset( hc::ui::InstallTagTranslation( *qApp, QLocale( QLocale::English ) ) );
            QVERIFY( Language );
        }
        QScrollArea Scroll;
        Scroll.setFrameShape( QFrame::NoFrame );
        Scroll.setWidgetResizable( true );
        auto* Page = new hc::ui::workspace::CWorkspaceSettingsPage( &Scroll );
        Scroll.setWidget( Page );
        Page->SetWorkspaces( Main->Windows().Commands().For( Main )->Workspaces()->Setups() );
        auto* Button = Page->findChild<QPushButton*>( "hc.settings.workspace.splitRight" );
        auto* Picture = Page->findChild<QWidget*>( "hc.settings.workspace.picture" );
        QVERIFY( Button && Picture );
        const auto Text = Button->text();
        qInfo() << "split label" << Text;
        Scroll.resize( 1210, 520 );
        Scroll.show();
        for( const int Width : { 1210, 938, 755, 1210 } )
        {
            Scroll.resize( Width, 520 );
            QTest::qWait( 120 );
            const int Room = Scroll.viewport()->width();
            qInfo() << "viewport, page, picture, overflow" << Room << Page->width() << Picture->width() << Scroll.horizontalScrollBar()->maximum();
            QCOMPARE( Scroll.horizontalScrollBar()->maximum(), 0 );
            if( Width == 1210 )
            {
                QCOMPARE( Button->text(), Text );
                QCOMPARE( Picture->width(), 260 );
            }
            else
            {
                QVERIFY( Button->text().isEmpty() );
                QCOMPARE( Button->accessibleName(), Text );
                QCOMPARE( Button->toolTip(), Text );
            }
        }
    }
}

inline void MultiWindowScreenUi( QMainUI* Main )
{
    using namespace hc::ui::workspace;
    using Theme = fm::style::ThemeManager;
    using Preset = PanelLayout::Preset;
    WorkspaceHarness H( Main );
    H.GuardDialogs();
    QVERIFY( H.Prepare() );
    auto& App = Main->Windows();
    auto* Ui = App.Commands().For( Main )->Workspaces();
    const auto Home = H.Current();
    const auto Name = H.Manager()->Current()->Name(), Icon = H.Manager()->Current()->Icon();
    const auto Old = Main->saveGeometry();
    const auto Cleanup = qScopeGuard( [&] {
        if( auto* Popup = QApplication::activePopupWidget() ) Popup->close();
        Ui->FinishUndo();
        if( App.All().size() > 1 ) App.GatherAll( Main );
        H.Manager()->SetLook( Home, Name, Icon );
        Main->restoreGeometry( Old );
    } );
    const auto Out = qEnvironmentVariable( "HC_UI_ARTIFACT_DIR" );
    if( !Out.isEmpty() ) QVERIFY( QDir().mkpath( Out ) );
    const auto Folder = [&]( const QString& Title ) {
        auto Tab = H.Tab( Title );
        Tab.name_ = Title;
        if( !QDir().mkpath( H.Path( Title ) ) || !H.Put( H.Path( Title + "/README.txt" ), "PhotoNote" ) ) Tab.id_.clear();
        return Tab;
    };
    const auto Add = [&]( const QString& Title, const QString& Mark, Preset Layout, const QList<QStringList>& Tabs, const QStringList& Names ) -> QString {
        auto Value = CWorkspaceManager::Blank( Title, Mark, Layout );
        for( int I = 0; I < Value.panels_.size(); ++I )
        {
            auto& Panel = Value.panels_[I];
            Panel.name_ = Names.value( I );
            for( const auto& Label : Tabs.at( I ) )
            {
                const auto Tab = Folder( Label );
                if( Tab.id_.isEmpty() ) return {};
                Panel.tabs_.append( Tab );
            }
        }
        const auto* Page = H.Manager()->Add( Value );
        return Page ? Page->Id() : QString{};
    };
    H.Manager()->SetLook( Home, "파일 관리", "folder" );
    for( int I = 0; I < 2; ++I )
    {
        workspace::PaneState Pane;
        for( const auto& Label : I ? QStringList{ "문서 백업", "사진" } : QStringList{ "PhotoNote", "문서", "내려받기" } )
            Pane.tabs_.append( Folder( Label ) );
        H.At( I )->RestoreWorkspace( Pane );
    }
    const auto Git = Add( "PhotoNote", "git", Preset::One, { { "Git · PhotoNote", "src", "src @ v1.4.0" } }, {} );
    const auto Server = Add( "서버", "terminal", Preset::OneAndTwo, { { "web01" }, { "db01" }, { "nginx", "web02" } },
                             { "서비스 로그", "데이터베이스", "파일" } );
    const auto Docs = Add( "문서", "document", Preset::NarrowWide, { { "원고" }, { "문서" } }, {} );
    const auto Photos = Add( "사진 정리", "picture", Preset::OneAndTwo, { { "2026-12", "휴대폰" }, { "가족", "여행" }, { "가족 사진", "보관" } },
                             { "원본", "고른 사진", "NAS 백업" } );
    QVERIFY( !Git.isEmpty() && !Server.isEmpty() && !Docs.isEmpty() && !Photos.isEmpty() );
    const QStringList Papers{ "차례.md", "참고.md", "메모.txt", "원고.md" };
    const auto Text = QStringLiteral( "# PhotoNote\r\n\r\n## 사진 정리\r\n\r\n1. 사진이 있는 폴더를 고릅니다.\r\n2. 앨범 이름을 적습니다.\r\n" );
    for( const auto& Paper : Papers ) QVERIFY( H.Put( H.Path( "원고/" + Paper ), Text.toUtf8() ) );
    const auto Area = MultiWindowArea( Main );
    Main->showNormal();
    const QRect Frame( Area.topLeft(), Area.size().boundedTo( QSize( 1384, 900 ) ) );
    Main->setGeometry( Frame );
    QCOMPARE( App.Select( Docs, Main ), Main );
    QVERIFY( H.Ready() );
    auto* Right = H.At( 1 );
    for( const auto& Paper : Papers ) QVERIFY( OpenPaper( H, 0, Paper, Right ) );
    auto* Document = Right->Document();
    QVERIFY( Document && Document->Document()->Send( { { "action", "replaceText" }, { "text", Text + "\r\n## 문서 백업" } } ) );
    QTRY_VERIFY( Document->Dirty() && !Document->Document()->Busy() );
    const auto Page = H.Manager()->Find( Server );
    auto* Other = App.Detach( Server, Main );
    QVERIFY( Other && Page && Other->Workspaces()->Current() == Page );
    Other->showNormal();
    Other->setGeometry( Frame );
    auto* Button = qobject_cast<CWorkspaceButton*>( Ui->Button() );
    auto* OtherUi = App.Commands().For( Other )->Workspaces();
    QVERIFY( Button && OtherUi );
    const auto InspectHeads = [&]( const char* Step ) {
        int Checked = 0;
        for( auto* Panel : Other->Panels()->Panels() )
        {
            auto* Head = Panel->findChild<QWidget*>( "hc.panel.head" );
            if( !Head || !Head->isVisible() ) continue;
            auto* Menu = Head->findChild<QToolButton*>( QString(), Qt::FindDirectChildrenOnly );
            if( !Menu || !Menu->isVisible() ) continue;
            ++Checked;
            const int Gap = Head->rect().right() - Menu->geometry().right();
            qInfo() << "panel head" << Step << Head->accessibleName() << Head->size() << Menu->geometry() << "gap" << Gap;
            if( Gap ) return -1;
        }
        return Checked;
    };

    const auto Drag = []( QWidget* Source, const QPoint& At ) {
        QTest::mousePress( Source, Qt::LeftButton );
        QMouseEvent Event( QEvent::MouseMove, Source->mapFromGlobal( At ), At, Qt::NoButton, Qt::LeftButton, Qt::NoModifier );
        QApplication::sendEvent( Source, &Event );
    };
    for( const bool Dark : { false, true } )
    {
        auto General = hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject();
        General["themeMode"] = Dark ? "dark" : "light";
        hc::settings::AppSettings().Put( hc::settings::Section::General, General );
        SoloHarness::show( Dark ? Theme::Scheme::Dark : Theme::Scheme::Light );
        Main->setGeometry( Frame );
        Other->setGeometry( Frame );
        const auto Save = [&]( const QString& Scene, const QPixmap& Image ) {
            const auto File = QString( "%1-%2-%3.png" ).arg( Scene, Dark ? "dark" : "light" ).arg( qRound( Main->devicePixelRatioF() * 100 ) );
            return !Image.isNull() && ( Out.isEmpty() || Image.save( QDir( Out ).filePath( File ) ) );
        };
        Other->raise();
        Other->activateWindow();
        QTest::qWait( 450 );
        QVERIFY( InspectHeads( "detach" ) > 0 );
        const auto Entries = Ui->Entries();
        QCOMPARE( Entries.size(), 5 );
        QVERIFY( Entries[2].id_ == Server && Entries[2].otherWindow_ && Entries[2].detached_ );
        QVERIFY( Entries[3].id_ == Docs && Entries[3].current_ && !Entries[3].detached_ );
        QVERIFY( Ui->CanInvoke( "hc.workspace.gather" ) && OtherUi->CanInvoke( "hc.workspace.detach" ) );
        // 두 번째 창도 실제 목록 바탕색이 바뀌었는지 확인한다. 빈 줄의 대부분을 차지하는 색을 본다.
        for( auto* Window : { Main, Other } )
        {
            auto* Panel = Window->Panels()->At( 0 );
            auto* List = Panel->GetFocusView( Panel->CurrentTabIndex() );
            QVERIFY( List && List->isVisible() );
            const auto Image = List->grab().toImage();
            int Pixels = 0, Sum = 0;
            for( int Y = Image.height() / 2; Y < Image.height() * 9 / 10; Y += 5 )
                for( int X = Image.width() / 10; X < Image.width() * 9 / 10; X += 5 )
                {
                    Sum += Image.pixelColor( X, Y ).lightness();
                    ++Pixels;
                }
            qInfo() << Window->windowTitle() << "list lightness" << Sum / qMax( 1, Pixels );
            QVERIFY( Pixels > 0 );
            QCOMPARE( Sum / Pixels < 128, Dark );
        }
        // 문서 본문은 네이티브 자식 창이다. 창마다 앞으로 불러 화면에서 직접 읽는다.
        const auto Pair = [&] {
            const auto Capture = [&]( QWidget* Window ) {
                Window->raise();
                Window->activateWindow();
                if( !QTest::qWaitForWindowActive( Window ) ) return QPixmap{};
                QTest::qWait( 300 );
                return MultiWindowGrab( Window, Window->geometry().intersected( Area ) );
            };
            const auto LeftImage = Capture( Main );
            const auto RightImage = Capture( Other );
            if( LeftImage.isNull() || RightImage.isNull() ) return QPixmap{};
            const auto Ratio = Main->devicePixelRatioF();
            const QSize Canvas( Frame.width() * 2 + 72, Frame.height() + 96 );
            QPixmap Image( Canvas * Ratio );
            Image.setDevicePixelRatio( Ratio );
            Image.fill( Main->palette().window().color() );
            QPainter Painter( &Image );
            Painter.drawPixmap( QPoint( 24, 24 ), LeftImage );
            Painter.drawPixmap( QPoint( Frame.width() + 48, 72 ), RightImage );
            Painter.end();
            return Image;
        };
        QVERIFY( Save( "Main", Pair() ) );
        auto* X = Other->menuWidget()->findChild<QToolButton*>( "fm.window.close" );
        QVERIFY( X && X->isVisible() );
        QCOMPARE( X->toolTip(), CloseWindowTip( "서버" ) );
        QCOMPARE( X->accessibleDescription(), X->toolTip() );
        QHelpEvent Help( QEvent::ToolTip, X->rect().center(), X->mapToGlobal( X->rect().center() ) );
        QApplication::sendEvent( X, &Help );
        QTest::qWait( 240 );
        bool GotTip = false;
        for( auto* Tip : QApplication::topLevelWidgets() )
            if( Tip->isVisible() && Tip->windowType() == Qt::ToolTip )
            {
                // 알림이 덮는 곳을 피하면서 X와 말풍선을 한 화면에 담는다.
                Tip->move( X->mapToGlobal( X->rect().bottomRight() ) + QPoint( -Tip->width(), 4 ) );
                QTest::qWait( 100 );
                QVERIFY( Save( "CloseX-tip", MultiWindowGrab( Other, QRect( Frame.topRight() - QPoint( 499, 0 ), QSize( 500, 115 ) ) ) ) );
                GotTip = true;
                break;
            }
        QToolTip::hideText();
        QVERIFY( GotTip );
        Main->raise();
        Main->activateWindow();
        QVERIFY( QTest::qWaitForWindowActive( Main ) );
        Ui->OpenSwitcher();
        QTest::qWait( 220 );
        auto* Switcher = Main->findChild<CWorkspaceSwitcher*>( "hc.workspace.switcher" );
        QVERIFY( Switcher && Switcher->isVisible() );
        QVERIFY( Save( "Switch", Switcher->grab() ) );
        for( const auto& Id : { Photos, Server } )
        {
            auto* Item = Switcher->findChild<QWidget*>( "hc.workspace.card." + Id );
            QVERIFY( Item );
            QContextMenuEvent Event( QContextMenuEvent::Mouse, Item->rect().center(), Item->mapToGlobal( Item->rect().center() ) );
            QApplication::sendEvent( Item, &Event );
            QTest::qWait( 160 );
            auto* Menu = Switcher->findChild<QMenu*>( "hc.workspace.card.menu" );
            QVERIFY( Menu && Menu->isVisible() );
            QVERIFY( Save( Id == Server ? "CardMenu-other" : "CardMenu-hidden", Menu->grab() ) );
            Menu->close();
            QTest::qWait( 100 );
        }
        auto* Card = Switcher->findChild<QWidget*>( "hc.workspace.card." + Photos );
        QVERIFY( Card );
        Drag( Card, Main->frameGeometry().topRight() + QPoint( 80, 300 ) );
        auto* Ghost = Card->findChild<QWidget*>( "hc.workspace.dragPicture" );
        QVERIFY( Ghost && Ghost->isVisible() );
        QVERIFY( Save( "DragOut", Ghost->grab() ) );
        QVERIFY( Save( "DragOut-switcher", Switcher->grab() ) );
        QTest::keyClick( Card, Qt::Key_Escape );
        QCOMPARE( App.All().size(), 2 );
        Switcher->close();
        QTest::qWait( 100 );
        for( auto* Bar : { Button, qobject_cast<CWorkspaceButton*>( OtherUi->Button() ) } )
        {
            QVERIFY( Bar );
            Bar->OpenMenu();
            QTest::qWait( 180 );
            auto* Menu = Bar->window()->findChild<QMenu*>( "hc.workspace.menu" );
            QVERIFY( Menu && Menu->isVisible() );
            QVERIFY( Save( Bar == Button ? "BarMenu" : "BarMenu-detached", Menu->grab() ) );
            Menu->close();
            QTest::qWait( 60 );
        }
        const auto Now = QDateTime::currentDateTime();
        Button->SetClosed( { { "recent-1", "서버", "terminal", Now, 3, 5 },
                             { "recent-2", "여름 여행 고르기", "picture", Now.addDays( -1 ), 2, 3 },
                             { "recent-3", "이사 준비", "folder", QDateTime( QDate( 2025, 12, 21 ), QTime( 12, 0 ) ), 2, 6 } } );
        Button->OpenMenu();
        auto* BarMenu = Button->findChild<QMenu*>( "hc.workspace.menu" );
        auto* Recent = Button->findChild<QMenu*>( "hc.workspace.recent" );
        QVERIFY( BarMenu && Recent && Recent->actions().size() == 5 );
        BarMenu->setActiveAction( Recent->menuAction() );
        QTest::keyClick( BarMenu, Qt::Key_Right );
        QTRY_VERIFY( Recent->isVisible() );
        QTest::qWait( 180 );
        QVERIFY( Save( "CloseX-recent", Recent->grab() ) );
        Recent->close();
        BarMenu->close();
        Button->SetClosed( App.ClosedEntries() );
        using Kind = RunningItem::Kind;
        // 실제 창의 자료에 확인 창이 표시할 실행 중인 작업을 넣는다. 외부 서버에 연결하지 않는다.
        CWindowCloseDialog Close( Entries.at( 2 ), {
            { Kind::Shell, Server, "terminal", "web01, web02, db01", "셸 3개가 실행 중이며 닫으면 끝납니다" },
            { Kind::Document, Server, "document", "nginx.conf", "저장하지 않은 변경이 있습니다", false, true } }, Other );
        Close.show();
        QTest::qWait( 150 );
        QVERIFY( Save( "CloseX", Close.grab() ) );
        Close.reject();
        auto* Closing = App.OpenWindow( Main );
        QVERIFY( Closing );
        H.Manager()->SetLook( Closing->Workspaces()->Current()->Id(), "서버", "terminal" );
        App.Activate( Main );
        App.Activate( Closing );
        QVERIFY( Closing->close() );
        auto* Notice = Main->statusBar()->findChild<CUndoLine*>();
        QTRY_VERIFY( Notice && Notice->isVisible() && Notice->IsWaiting() );
        auto* Seconds = Notice->findChild<QLabel*>( "hc.workspace.undo.seconds" );
        QVERIFY( Seconds && Seconds->isVisible() );
        QTest::qWait( 160 );
        QVERIFY( Save( "CloseX-undo", Main->statusBar()->grab() ) );
        Ui->FinishUndo();
        CQuitDialog Quit( { { Kind::Copy, Home, "folder", "파일 관리", "문서 백업으로 복사 중 · 64%" },
            { Kind::Shell, Server, "terminal", "서버", "셸 3개 실행 중", true } }, Main, int( App.All().size() ) );
        Quit.show();
        QTest::qWait( 150 );
        QVERIFY( Save( "CloseRules", Quit.grab() ) );
        Quit.reject();
        QPixmap Settings, SettingsCard, SettingsList;
        const int Expected = H.Manager()->Count();
        QTimer CheckSettings;
        QDeadlineTimer Limit( 12000 );
        QObject::connect( &CheckSettings, &QTimer::timeout, Main, [&] {
            auto* Dialog = qobject_cast<QDialog*>( QApplication::activeModalWidget() );
            if( !Dialog ) return;
            auto* List = Dialog->findChild<QListWidget*>( "hc.settings.workspace.list" );
            auto* Panels = Dialog->findChild<QListWidget*>( "hc.settings.workspace.panels" );
            auto* Windows = Dialog->findChild<QWidget*>( "hc.settings.workspace.windows" );
            auto* Page = Dialog->findChild<QWidget*>( "hc.settings.workspace" );
            if( !List || !Panels || !Windows || !Page || List->count() != Expected || !Panels->count() || !Windows->isVisible() )
            {
                if( Limit.hasExpired() ) Dialog->reject();
                return;
            }
            CheckSettings.stop();
            const auto Close = qScopeGuard( [Dialog] { Dialog->reject(); } );
            auto* Scroll = qobject_cast<QScrollArea*>( Page->parentWidget()->parentWidget() );
            QVERIFY( Scroll && Page->layout() && Page->layout()->itemAt( 0 ) );
            const int Upper = Page->layout()->itemAt( 0 )->minimumSize().width();
            const int View = Scroll->viewport()->width();
            const int Overflow = Scroll->horizontalScrollBar()->maximum();
            qInfo() << "workspace widths (viewport, editor, windows, overflow)" << View << Upper << Windows->minimumSizeHint().width() << Overflow;
            QVERIFY( Windows->minimumSizeHint().width() <= Upper );
            QCOMPARE( Overflow, 0 );
            Scroll->horizontalScrollBar()->setValue( 0 );
            Scroll->verticalScrollBar()->setValue( 0 );
            SettingsList = Dialog->grab();
            Scroll->ensureWidgetVisible( Windows, 0, 10 );
            Scroll->horizontalScrollBar()->setValue( 0 );
            SettingsCard = Windows->grab();
            Settings = Dialog->grab();
        } );
        CheckSettings.start( 150 );
        Ui->Manage();
        CheckSettings.stop();
        QVERIFY( Save( "Settings-list", SettingsList ) && Save( "Settings", Settings ) && Save( "Settings-card", SettingsCard ) );
        const int Narrow = qMin( 900, Area.width() );
        Main->setGeometry( QRect( Area.topLeft(), QSize( Narrow, qMin( 600, Area.height() ) ) ) );
        const int Gap = qMin( 310, Area.height() / 2 );
        Other->setGeometry( QRect( Area.topLeft() + QPoint( Area.width() - Narrow, Gap ), QSize( Narrow, 500 ) ) );
        Other->raise();
        Other->activateWindow();
        QVERIFY( QTest::qWaitForWindowActive( Other ) );
        QTest::qWait( 280 );
        QVERIFY( InspectHeads( "resize" ) > 0 );
        auto* Single = OtherUi->Button()->findChild<QPushButton*>( "hc.workspace.button.single" );
        QVERIFY( Single && Single->isVisible() );
        QVERIFY( MultiWindowHit( Button, Button->rect().center() ) );
        Drag( Single, Button->mapToGlobal( Button->rect().center() ) );
        auto* Outline = Main->findChild<QWidget*>( "hc.workspace.dropOutline" );
        auto* Picture = Single->findChild<QWidget*>( "hc.workspace.dragPicture" );
        QVERIFY( Outline && Picture );
        QTest::qWait( 180 );
        QVERIFY( Save( "DragIn", MultiWindowGrab( Main, Area ) ) );
        QVERIFY( Save( "DragIn-picture", Picture->grab() ) );
        QTest::keyClick( Single, Qt::Key_Escape );
        QCOMPARE( App.All().size(), 2 );
        Main->setGeometry( Frame );
        Other->setGeometry( Frame );
        QTest::qWait( 160 );

        // 편집 중인 탭이 다른 창으로 갔다가 돌아와도 문서 인스턴스와 수정 상태는 그대로다.
        const int At = Right->CurrentTabIndex();
        const auto Tab = Right->TabIds().at( At );
        auto* Receiver = Other->Panels()->At( 0 );
        QVERIFY( !CTabTransfer::Copy( Right, Receiver, At, -1 ).isEmpty() );
        QCOMPARE( CTabTransfer::Move( Right, Receiver, At, -1 ), QString{} );
        QTest::qWait( 220 );
        QCOMPARE( Receiver->Document(), Document );
        QVERIFY( Document->Dirty() && Document->window() == Other );
        QVERIFY( InspectHeads( "move" ) > 0 );
        QVERIFY( Save( "MoveStates", Pair() ) );
        QCOMPARE( CTabTransfer::Move( Receiver, Right, Receiver->FindTab( Tab ), At ), QString{} );
        QCOMPARE( Right->Document(), Document );
        QVERIFY( Document->Dirty() && Document->window() == Main );
    }

    // 다른 창을 번호와 카드로 부를 때는 미저장 문서 대신 마지막 목록을 유지한다.
    auto* Left = H.At( 0 );
    QVERIFY( App.Select( Docs, Other ) == Main );
    QTRY_VERIFY( Main->isActiveWindow() );
    QTRY_VERIFY( H.Focus( 0, "메모.txt" ) );
    Main->showMinimized();
    QTRY_VERIFY( Main->isMinimized() );
    QCOMPARE( App.Select( Server, Other ), Other );
    QTRY_VERIFY( Other->isActiveWindow() && QApplication::focusWidget() && QApplication::focusWidget()->window() == Other );
    QTest::keyClick( QApplication::focusWidget(), Qt::Key_4, Qt::ControlModifier | Qt::ShiftModifier );
    QTRY_VERIFY( Main->isActiveWindow() && !Main->isMinimized() );
    QCOMPARE( App.Showing( Server ), Other );
    QCOMPARE( App.Showing( Docs ), Main );
    QTRY_COMPARE( H.Set()->Active(), Left );
    QPointer<CWorkspaceSwitcher> LastPopup;
    const auto OpenOther = [&]( const char* Step ) -> QPointer<CWorkspaceSwitcher> {
        const auto Trace = [&]( const char* Moment ) {
            qInfo() << "switcher" << Step << Moment << "previous" << LastPopup.data()
                    << "active" << QApplication::activeWindow() << "popup" << QApplication::activePopupWidget()
                    << "focus" << QApplication::focusWidget() << "other-active" << Other->isActiveWindow();
            for( const auto* View : Other->findChildren<CWorkspaceSwitcher*>() )
                qInfo() << "switcher child" << View << "visible" << View->isVisible() << "delete on close" << View->testAttribute( Qt::WA_DeleteOnClose );
        };
        Trace( "before" );
        OtherUi->OpenSwitcher();
        Trace( "opened" );
        LastPopup = qobject_cast<CWorkspaceSwitcher*>( QApplication::activePopupWidget() );
        QTest::qWait( 100 );
        Trace( "settled" );
        return LastPopup;
    };
    for( const bool BadgeClick : { false, true } )
    {
        QCOMPARE( App.Select( Server, Main ), Other );
        QTRY_VERIFY( Other->isActiveWindow() );
        auto Popup = OpenOther( BadgeClick ? "badge" : "card" );
        QVERIFY( Popup && Popup->isVisible() && QApplication::activePopupWidget() == Popup );
        QCOMPARE( Popup->Selected(), Docs );
        auto* Card = Popup->findChild<QWidget*>( "hc.workspace.card." + Docs );
        QVERIFY( Card && Card->isVisible() );
        QTest::mouseClick( Card, Qt::LeftButton, Qt::NoModifier,
                           BadgeClick ? Card->rect().bottomRight() - QPoint( 24, 16 ) : Card->rect().center() );
        QTRY_VERIFY( Main->isActiveWindow() );
        QTRY_COMPARE( H.Set()->Active(), BadgeClick ? Right : Left );
    }
    QCOMPARE( Right->Document(), Document );

    auto& Bridge = App.Commands();
    auto Saved = std::make_unique<QMimeData>();
    if( const auto* Mime = QApplication::clipboard()->mimeData() )
        for( const auto& Format : Mime->formats() ) Saved->setData( Format, Mime->data( Format ) );
    const auto Clipboard = qScopeGuard( [&] { Bridge.CancelClipboard(); QApplication::clipboard()->setMimeData( Saved.release() ); } );
    QVERIFY( H.Focus( 0, "메모.txt" ) );
    QTRY_VERIFY( QApplication::focusWidget() && Left->isAncestorOf( QApplication::focusWidget() ) );
    QTest::keyClick( QApplication::focusWidget(), Qt::Key_C, Qt::ControlModifier | Qt::AltModifier );
    QTRY_VERIFY( Bridge.HasFileClipboard() );
    QCOMPARE( App.Select( Server, Main ), Other );
    QTRY_VERIFY( Other->isActiveWindow() );
    auto* To = Other->Panels()->At( 0 );
    auto* Grid = qobject_cast<CGridView*>( To->GetFocusView( To->CurrentTabIndex() ) );
    QVERIFY( Grid );
    PanelHarness::Activate( To );
    Grid->EnsureKeyboardFocusOnView();
    QTRY_VERIFY( QApplication::focusWidget() && To->isAncestorOf( QApplication::focusWidget() ) );
    QTRY_VERIFY( Bridge.For( Other )->Action( "hc.clipboard.paste" )->isEnabled() );
    QTest::keyClick( QApplication::focusWidget(), Qt::Key_V, Qt::ControlModifier | Qt::AltModifier );
    QFile Copy( H.Path( "web01/메모.txt" ) );
    QTRY_VERIFY_WITH_TIMEOUT( Copy.exists(), 15000 );
    QVERIFY( Copy.open( QIODevice::ReadOnly ) );
    QCOMPARE( Copy.readAll(), Text.toUtf8() );
    QVERIFY( QFile::exists( H.Path( "원고/메모.txt" ) ) );

    // 첫 창의 항목을 가져오면 첫 창에는 숨겨 둔 다른 항목이 보인다.
    auto Popup = OpenOther( "bring" );
    QVERIFY( Popup && Popup->isVisible() && QApplication::activePopupWidget() == Popup );
    QCOMPARE( Popup->Selected(), Docs );
    QTest::keyClick( Popup.data(), Qt::Key_Return, Qt::ControlModifier );
    QTRY_COMPARE( App.Showing( Docs ), Other );
    QCOMPARE( App.All().size(), 2 );
    QVERIFY( H.Current() != Docs && H.Current() != Server );
    for( auto* Window : { Main, Other } )
    {
        const auto* Current = Window->Workspaces()->Current();
        const auto Number = H.Manager()->IndexOf( Current->Id() ) + 1;
        QTRY_VERIFY( Window->windowTitle().startsWith( Current->Name() ) );
        const auto NumberShown = [&] {
            auto* Bar = Bridge.For( Window )->Workspaces()->Button();
            for( auto* Part : Bar->findChildren<QAbstractButton*>() )
                if( Part->isVisible() && Part->accessibleName().contains( Current->Name() )
                    && Part->accessibleName().contains( CWorkspaceButton::tr( "번호 %1" ).arg( Number ) )
                    && Part->accessibleName().contains( CWorkspaceButton::tr( "다른 창 %1개" ).arg( 1 ) ) ) return true;
            return false;
        };
        QTRY_VERIFY( NumberShown() );
        qInfo() << "after Ctrl+Enter" << Window->windowTitle() << Number;
    }
    QCOMPARE( App.GatherAll( Main ), Main );
}
}

#define HC_MULTI_WINDOW_SCREEN_SLOTS \
    void multiWindowAudioUi() { hc::tests::MultiWindowAudioUi( main_ ); } \
    void multiWindowDeleteUi() { hc::tests::MultiWindowDeleteUi( main_ ); } \
    void multiWindowSettingsUi() { hc::tests::MultiWindowSettingsUi( main_ ); } \
    void multiWindowWidthUi() { hc::tests::MultiWindowWidthUi( main_ ); } \
    void multiWindowShortcutUi() { hc::tests::MultiWindowShortcutUi( main_ ); } \
    void multiWindowScreenUi() { hc::tests::MultiWindowScreenUi( main_ ); } \
    void multiWindowTabDragUi() { hc::tests::MultiWindowTabDragUi( main_ ); }
