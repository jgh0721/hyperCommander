#pragma once
/// UIs
#include "HyperCommander/UIs/dlgOpts.hpp"
#include "HyperCommander/UIs/tabGroupDialogs.hpp"
#include "HyperCommander/UIs/tabManager.hpp"
#include "HyperCommander/UIs/tabPopups.hpp"
#include "HyperCommander/UIs/tabSettingsPage.hpp"
#include "soloModeUi.hpp"
/// 고유 라이브러리
#include "UniqueLibs/fileJobUi.hpp"
#include "UniqueLibs/tabs/tabGroups.hpp"
#include "UniqueLibs/tabs/tabSettings.hpp"
/// 외부 라이브러리
#include <fmstyle/StyleProps.h>
#include <fmwidgets/Menu.h>
#include <fmwidgets/SegmentedControl.h>
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QComboBox>
#include <QListView>
#include <QListWidget>
#include <QMenuBar>
#include <QRadioButton>
#include <QToolButton>
#include <QTreeView>
#include <thread>

namespace hc::tests
{
// 단독 모드 시험의 창에 탭을 다루는 도우미를 더한다.
class TabHarness : public SoloHarness
{
  public:
    using SoloHarness::SoloHarness;
    ~TabHarness()
    {
        Tabs()->Switcher().Cancel();
        if( auto* Popup = QApplication::activePopupWidget() ) Popup->close();
        for( const int Index : { 0, 1 } ) for( int Tab = 0; Tab < At( Index )->TabCount(); ++Tab ) At( Index )->SetTabLock( Tab, workspace::TabLockKind::None );
    }
    CTabManager* Tabs() const { return main_->Tabs(); }
    QTabBar*     Bar( int Index ) const { return At( Index )->TabStrip()->tabBar(); }
    // 왼쪽 패널에 하위 폴더마다 탭을 하나씩 연다. 첫 탭은 바깥 폴더다.
    bool Open( const QStringList& Names, int Side = 0 )
    {
        workspace::PaneState Pane;
        for( const auto& Name : QStringList{ QString{} } + Names )
        {
            if( !Name.isEmpty() && !QDir().mkpath( Path( Name, Side ) ) ) return false;
            if( !Name.isEmpty() && !Put( Path( Name, Side ) + "/in-" + QFileInfo( Name ).fileName() + ".txt", "synthetic" ) ) return false;
            workspace::TabState Tab;
            Tab.id_ = QUuid::createUuid().toString( QUuid::WithoutBraces );
            Tab.location_ = { storage::LocatorKind::Local, QDir::toNativeSeparators( Path( Name, Side ) ).toStdString() };
            Pane.tabs_.append( Tab );
        }
        At( Side )->RestoreWorkspace( Pane );
        return Loaded( Side ) && Focus( Side, ( Side ? "r-" : "" ) + QString( "first.txt" ) );
    }
    QString Path( const QString& Name, int Side = 0 ) const { return Name.isEmpty() ? Folder( Side ) : Folder( Side ) + '/' + Name; }
    bool    Loaded( int Index ) const { return QTest::qWaitFor( [&] { return Model( Index ) && !Model( Index )->IsLoading() && Model( Index )->rowCount() > 0; }, 10000 ); }
    QStringList Titles( int Index ) const
    {
        QStringList Result;
        for( int Tab = 0; Tab < At( Index )->TabCount(); ++Tab ) Result.append( At( Index )->DescribeTab( Tab ).title_ );
        return Result;
    }
    CmpPanel::TabInfo Now( int Index ) const { return At( Index )->DescribeTab( At( Index )->CurrentTabIndex() ); }
    QString Here( int Index ) const { return QDir::cleanPath( QDir::fromNativeSeparators( Now( Index ).place_ ) ); }
    void    Set( const QString& Key, const QJsonValue& Value ) const
    {
        auto General = settings::AppSettings().Read( settings::Section::General ).toObject();
        auto Values = General.value( "tabs" ).toObject( defaults::Tabs() );
        Values[Key] = Value;
        General["tabs"] = Values;
        QVERIFY( settings::AppSettings().Put( settings::Section::General, General ) );
    }
    static fm::ui::Menu* Menu( const char* Name )
    {
        auto* Popup = qobject_cast<fm::ui::Menu*>( QApplication::activePopupWidget() );
        return Popup && Popup->objectName() == Name ? Popup : nullptr;
    }
    static QStringList Texts( const QMenu* Menu )
    {
        QStringList Result;
        for( const auto* Action : Menu->actions() ) Result.append( Action->isSeparator() ? QStringLiteral( "-" ) : Action->text().section( '\t', 0, 0 ) );
        return Result;
    }
    static QAction* Item( const QMenu* Menu, const QString& Start )
    {
        for( auto* Action : Menu->actions() ) if( Action->text().startsWith( Start ) ) return Action;
        return nullptr;
    }
    // 탭 메뉴에서 하위 메뉴를 키보드처럼 펼쳐 찍는다.
    void CaptureSub( const QString& Start, const QString& Name )
    {
        auto* Root = Menu( "hc.tabMenu" );
        auto* Entry = Root ? Item( Root, Start ) : nullptr;
        QVERIFY2( Entry && Entry->menu(), qPrintable( Start ) );
        Root->setActiveAction( Entry );
        QTRY_VERIFY( Entry->menu()->isVisible() );
        Capture( Name );
        Entry->menu()->hide();
    }
    QWidget* Notice( int Index ) const
    {
        auto* Item = At( Index )->findChild<QWidget*>( "hc.tabLockNotice" );
        return Item && Item->isVisible() ? Item : nullptr;
    }
};

// 끌어온 것이 놓을 위젯에 들어왔는지 본다.
struct DragArrival : QObject
{
    QWidget*          Target;
    std::atomic<bool> Entered{ false };
    explicit DragArrival( QWidget* To ) : Target( To ) { qApp->installEventFilter( this ); }
    bool eventFilter( QObject* Object, QEvent* Event ) override
    {
        if( Event->type() == QEvent::DragEnter || Event->type() == QEvent::DragMove )
        {
            // 패널 가운데에 놓을 때는 목록의 뷰포트가 먼저 받는다. 탭 줄은 지정한 위젯에 도착해야 한다.
            auto* Widget = qobject_cast<QWidget*>( Object );
            if( Object == Target || ( Widget && qobject_cast<CmpPanel*>( Target ) && Target->isAncestorOf( Widget ) ) ) Entered = true;
        }
        return false;
    }
};
// 진짜 마우스로 끌어 놓는다. 끌기는 놓을 때까지 돌아오지 않으므로 다른 스레드가 마우스를 움직인다.
inline bool NativeDrag( QWidget* From, const QPoint& Press, QWidget* To, const QPoint& Drop, const std::function<void()>& Over = {}, bool Control = false,
    QWidget* Last = nullptr, const QPoint& LastAt = {}, int DwellMs = 0,
    const std::function<std::pair<QWidget*, QPoint>()>& Via = {} )
{
    const auto Physical = []( QWidget* Widget, const QPoint& At ) {
        POINT Point{ LONG( qRound( At.x() * Widget->devicePixelRatioF() ) ), LONG( qRound( At.y() * Widget->devicePixelRatioF() ) ) };
        const auto Origin = Widget->window()->mapFromGlobal( Widget->mapToGlobal( QPoint() ) );
        Point.x += LONG( qRound( Origin.x() * Widget->devicePixelRatioF() ) );
        Point.y += LONG( qRound( Origin.y() * Widget->devicePixelRatioF() ) );
        ClientToScreen( reinterpret_cast<HWND>( Widget->window()->winId() ), &Point );
        return Point;
    };
    const auto Start = Physical( From, Press ), End = Physical( To, Drop );
    // 머문 뒤에 다른 곳으로 옮겨 놓을 자리.
    const auto Finish = Last ? Physical( Last, LastAt ) : End;
    POINT Before{};
    GetCursorPos( &Before );
    std::atomic<bool> Done{ false }, Hovering{ false }, Captured{ !Over };
    // 끌기가 시작된 뒤에야 보이는 목록의 위치는 GUI 스레드에서 구한다.
    std::atomic<bool> ViaReady{ false };
    POINT ViaPoint{};
    DragArrival Arrival( To );
    // 같은 줄에서 순서만 바꿀 때는 Qt가 마우스로 옮긴다. 끌어 놓기 신호가 없다.
    if( From == To ) Arrival.Entered = true;
    std::thread Hand( [&] {
        const auto Send = []( DWORD Flags ) { INPUT Event{}; Event.type = INPUT_MOUSE; Event.mi.dwFlags = Flags; SendInput( 1, &Event, sizeof( INPUT ) ); };
        const auto Ctrl = []( bool Down ) { INPUT Event{}; Event.type = INPUT_KEYBOARD; Event.ki.wVk = VK_CONTROL; Event.ki.dwFlags = Down ? 0 : KEYEVENTF_KEYUP; SendInput( 1, &Event, sizeof( INPUT ) ); };
        // SetCursorPos 만으로는 놓을 창에 움직임이 전해지지 않을 때가 있다.
        const auto Move = [&]( POINT Point ) { SetCursorPos( Point.x, Point.y ); Send( MOUSEEVENTF_MOVE ); Sleep( 25 ); };
        Move( Start );
        Sleep( 120 );
        Send( MOUSEEVENTF_LEFTDOWN );
        Sleep( 80 );
        if( Control ) Ctrl( true );
        for( int Step = 1; Step <= 16; ++Step ) Move( { Start.x + ( End.x - Start.x ) * Step / 16, Start.y + ( End.y - Start.y ) * Step / 16 } );
        // 끌기가 시작되기 전에 단추를 떼면 끌기 루프가 다음 마우스 입력을 끝없이 기다린다.
        for( int Wait = 0; Wait < 100 && !Arrival.Entered; ++Wait ) Move( { End.x + Wait % 2, End.y } );
        if( Via )
            for( int Wait = 0; Wait < 80 && !ViaReady; ++Wait ) { Move( { End.x + Wait % 2, End.y } ); Sleep( 15 ); }
        const auto Stay = ViaReady ? ViaPoint : End;
        // 머무는 동안 실제 끌기 루프에서 이동과 타이머를 처리한 다음 결과를 관찰한다.
        for( int Ms = 0; Ms < DwellMs; Ms += 40 ) { Move( { Stay.x + ( Ms / 40 ) % 2, Stay.y } ); Sleep( 15 ); }
        Hovering = true;
        for( int Wait = 0; Wait < 100 && !Captured; ++Wait ) { Move( Stay ); Sleep( 20 ); }
        if( Last ) for( int Step = 1; Step <= 8; ++Step ) Move( { Stay.x + ( Finish.x - Stay.x ) * Step / 8, Stay.y + ( Finish.y - Stay.y ) * Step / 8 } );
        Sleep( 100 );
        Send( MOUSEEVENTF_LEFTUP );
        for( int Nudge = 0; Nudge < 4; ++Nudge ) Move( { Finish.x + Nudge % 2, Finish.y } );
        if( Control ) { Sleep( 80 ); Ctrl( false ); }
        Sleep( 120 );
        Done = true;
    } );
    QTimer Watch;
    QObject::connect( &Watch, &QTimer::timeout, qApp, [&] {
        if( Via && Arrival.Entered && !ViaReady )
        {
            const auto [List, Point] = Via();
            if( List ) { ViaPoint = Physical( List, Point ); ViaReady = true; }
        }
        if( Hovering && !Captured ) { Over(); Captured = true; }
    } );
    Watch.start( 20 );
    const bool Ended = QTest::qWaitFor( [&] { return Done.load(); }, 15000 );
    Hand.join();
    SetCursorPos( Before.x, Before.y );
    QTest::qWait( 50 );
    return Ended && Captured && Arrival.Entered;
}

// 탭 메뉴: 키보드로 열기, 항목, 이름과 색, 잠금, 포커스.
inline void TabMenuUi( QMainUI* Main )
{
    TabHarness H( Main );
    QVERIFY( H.Prepare() && H.Open( { "one", "two", "three" } ) );
    auto* Panel = H.At( 0 );
    H.Capture( "tab-strip" );

    H.Key( Qt::Key_F10, Qt::ControlModifier );
    QTRY_VERIFY( H.Menu( "hc.tabMenu" ) );
    auto* Menu = H.Menu( "hc.tabMenu" );
    QVERIFY( Menu->activeAction() );
    QVERIFY( Menu->activeAction()->text().startsWith( QObject::tr( "탭 복제" ) ) );
    QCOMPARE( H.Texts( Menu ), QStringList( { "탭 복제(&D)", "상위 폴더를 새 탭으로(&P)", "-", "반대 패널로 이동(&M)", "반대 패널에 복사(&Y)", "이 패널만 보기(&S)", "반대 패널만 보기(&H)", "-",
        "이름 바꾸기(&N)…", "색(&O)", "잠금(&L)", "-", "탭 닫기(&C)", "다른 탭 모두 닫기(&A)", "왼쪽 탭 모두 닫기(&F)", "오른쪽 탭 모두 닫기(&R)", "같은 위치의 탭 정리(&X)",
        "닫은 탭 다시 열기(&Z)", "-", "탭 묶음(&G)" } ) );
    // 지금 할 수 없는 항목은 흐리다.
    QVERIFY( !H.Item( Menu, "왼쪽 탭" )->isEnabled() && H.Item( Menu, "오른쪽 탭" )->isEnabled() );
    QVERIFY( !H.Item( Menu, "닫은 탭" )->isEnabled() && !H.Item( Menu, "같은 위치" )->isEnabled() );
    // 메뉴는 지금 탭의 왼쪽 아래에서 시작한다. 그림자는 바깥이다.
    const auto Under = H.Bar( 0 )->mapToGlobal( H.Bar( 0 )->tabRect( 0 ).bottomLeft() );
    QVERIFY2( qAbs( Menu->mapToGlobal( Menu->contentsRect().topLeft() ).x() - Under.x() ) <= 12, qPrintable( QString( "%1 %2" ).arg( Menu->x() ).arg( Under.x() ) ) );
    H.Capture( "tab-menu" );
    QTest::keyClick( Menu, Qt::Key_Escape );
    QTRY_VERIFY( !QApplication::activePopupWidget() );
    QTRY_VERIFY( H.Grid( 0 )->isAncestorOf( QApplication::focusWidget() ) );

    // 다른 탭을 누르면 메뉴는 그 탭에 적용되고 보던 탭은 바뀌지 않는다.
    emit H.Bar( 0 )->customContextMenuRequested( H.Bar( 0 )->tabRect( 2 ).center() );
    QTRY_VERIFY( H.Menu( "hc.tabMenu" ) );
    QCOMPARE( Panel->CurrentTabIndex(), 0 );
    QCOMPARE( Panel->TabStrip()->tabMark( 2 ).emphasis, fm::style::TabEmphasis::Target );
    H.Capture( "tab-menu-other" );
    auto* Colors = H.Item( H.Menu( "hc.tabMenu" ), "색" )->menu();
    emit Colors->aboutToShow();
    QCOMPARE( Colors->actions().size(), 7 );
    H.CaptureSub( "색", "tab-menu-color" );
    H.CaptureSub( "잠금", "tab-menu-lock" );
    Colors->actions().at( 4 )->trigger();
    H.Menu( "hc.tabMenu" )->close();
    QTRY_COMPARE( Panel->TabStrip()->tabMark( 2 ).emphasis, fm::style::TabEmphasis::None );
    QCOMPARE( Panel->DescribeTab( 2 ).color_, 4 );

    // 이름과 색을 함께 정한다. 비우면 폴더 이름으로 돌아간다.
    QVERIFY( H.Run( "hc.tab.rename" ) );
    auto* Name = qobject_cast<ui::TabNamePopup*>( QApplication::activePopupWidget() );
    QVERIFY( Name );
    auto* Edit = Name->findChild<QLineEdit*>( "hc.tabName.edit" );
    QVERIFY( Edit && Edit->hasFocus() );
    Edit->setText( "작업 폴더" );
    Name->findChild<ui::TabColorPicker*>()->SetColor( 1 );
    H.Capture( "tab-name" );
    QTest::keyClick( Edit, Qt::Key_Return );
    QTRY_VERIFY( !QApplication::activePopupWidget() );
    QCOMPARE( H.Now( 0 ).title_, QString( "작업 폴더" ) );
    QCOMPARE( H.Now( 0 ).color_, 1 );
    QCOMPARE( H.Bar( 0 )->tabText( 0 ), QString( "작업 폴더" ) );
    QTRY_VERIFY( H.Grid( 0 )->isAncestorOf( QApplication::focusWidget() ) );
    // 붙인 이름은 다른 폴더로 옮겨도 남고, 작업공간에 저장된다.
    Panel->ChangeCurrentPath( QDir::toNativeSeparators( H.Path( "one" ) ), {} );
    QTRY_COMPARE( H.Here( 0 ), H.Path( "one" ) );
    QCOMPARE( H.Now( 0 ).title_, QString( "작업 폴더" ) );
    const auto Saved = Panel->CaptureWorkspace();
    QCOMPARE( Saved.tabs_[0].name_, QString( "작업 폴더" ) );
    QCOMPARE( Saved.tabs_[2].color_, 4 );
    QCOMPARE( Main->windowTitle().section( " — ", 0, 0 ), H.Now( 0 ).title_ );
    Panel->RenameTab( 0, {}, 0 );
    QCOMPARE( H.Now( 0 ).title_, QString( "one" ) );

    // 탭 줄의 빈 곳.
    emit Panel->TabStrip()->emptyMenuRequested( Panel->TabStrip()->mapToGlobal( QPoint( 420, 16 ) ) );
    QTRY_VERIFY( H.Menu( "hc.tabStripMenu" ) );
    QCOMPARE( H.Texts( H.Menu( "hc.tabStripMenu" ) ), QStringList( { "새 탭(&T)", "닫은 탭 다시 열기(&Z)", "최근에 닫은 탭(&R)", "-", "탭 목록(&I)…", "같은 위치의 탭 정리(&X)", "탭 묶음(&G)", "-", "탭 설정(&S)…" } ) );
    H.Capture( "tab-strip-menu" );
    H.Menu( "hc.tabStripMenu" )->close();
}

// 도구 탭과 빠른 보기 탭의 메뉴에는 뜻이 있는 항목만 있다.
inline void TabToolMenuUi( QMainUI* Main )
{
    TabHarness H( Main );
    QVERIFY( H.Prepare() && H.Open( { "one" } ) );
    H.At( 0 )->ShowSystemView( 1 );
    QTRY_COMPARE( H.View( 0 )->GetViewMode(), CViewT::VM_SYSTEM );
    QVERIFY( H.Run( "hc.tab.menu" ) );
    QTRY_VERIFY( H.Menu( "hc.tabMenu" ) );
    QCOMPARE( H.Texts( H.Menu( "hc.tabMenu" ) ), QStringList( { "이 패널만 보기(&S)", "반대 패널만 보기(&H)", "-", "이름 바꾸기(&N)…", "색(&O)", "닫히지 않게 잠그기(&L)", "-", "탭 닫기(&C)",
        "다른 탭 모두 닫기(&A)", "왼쪽 탭 모두 닫기(&F)", "오른쪽 탭 모두 닫기(&R)", "같은 위치의 탭 정리(&X)", "닫은 탭 다시 열기(&Z)", "-", "탭 묶음(&G)" } ) );
    H.Capture( "tab-menu-tool" );
    H.Item( H.Menu( "hc.tabMenu" ), "닫히지 않게" )->trigger();
    H.Menu( "hc.tabMenu" )->close();
    QCOMPARE( H.Now( 0 ).lock_, workspace::TabLockKind::Closed );
    QVERIFY( H.Now( 0 ).tool_ );
    // 탭 목록과 묶음에도 탭 줄과 같은 도구 그림을 보인다.
    QCOMPARE( H.At( 0 )->TabStrip()->tabMenuIcon( 0 ), hc::ui::MenuIconKey( "hc.system.services.open" ) );
    QVERIFY( !H.Now( 0 ).icon_.isNull() );
    QVERIFY( !CmpPanel::PlaceIcon( H.At( 0 )->CaptureWorkspace( 0 ).tabs_.front(), Main ).isNull() );
    H.At( 0 )->SetTabLock( 0, workspace::TabLockKind::None );
    QVERIFY( H.At( 0 )->HideSystemView() );
    QTRY_VERIFY( H.Grid( 0 ) );

    QVERIFY( H.OpenPreview( 0, "first.txt" ) );
    emit H.Bar( 1 )->customContextMenuRequested( H.Bar( 1 )->tabRect( H.At( 1 )->CurrentTabIndex() ).center() );
    QTRY_VERIFY( H.Menu( "hc.tabMenu" ) );
    QCOMPARE( H.Texts( H.Menu( "hc.tabMenu" ) ), QStringList( { "이 패널만 보기(&S)", "반대 패널만 보기(&H)", "-", "보기 방식(&V)", "-", "미리 보기 닫기(&C)" } ) );
    H.Capture( "tab-menu-preview" );
    H.Item( H.Menu( "hc.tabMenu" ), "미리 보기 닫기" )->trigger();
    H.Menu( "hc.tabMenu" )->close();
    QTRY_VERIFY( !H.Quick( 1 ) );
}

// 잠금 두 가지와 닫기 알림.
inline void TabLockUi( QMainUI* Main )
{
    TabHarness H( Main );
    QVERIFY( H.Prepare() && H.Open( { "one", "two" } ) );
    auto* Panel = H.At( 0 );
    const auto First = H.Now( 0 ).id_;
    // 폴더 고정: 다른 폴더로 가면 그 폴더를 새 탭에서 연다.
    Panel->SetTabLock( 0, workspace::TabLockKind::Closed );
    QCOMPARE( Panel->TabStrip()->tabMark( 0 ).lock, fm::style::TabLock::Closed );
    QVERIFY( H.Focus( 0, "one" ) );
    H.Key( Qt::Key_Return );
    QTRY_COMPARE( Panel->TabCount(), 4 );
    QVERIFY( H.Loaded( 0 ) );
    QTRY_COMPARE( H.Here( 0 ), H.Path( "one" ) );
    QVERIFY( H.Now( 0 ).id_ != First );
    QCOMPARE( H.Now( 0 ).lock_, workspace::TabLockKind::None );
    QCOMPARE( QDir::fromNativeSeparators( Panel->DescribeTab( Panel->FindTab( First ) ).place_ ), H.Folder( 0 ) );
    H.Capture( "tab-locked" );

    // Ctrl+W 는 잠긴 탭을 닫지 않고 알린다.
    Panel->ActivateTab( Panel->FindTab( First ) );
    QVERIFY( H.Loaded( 0 ) && H.Focus( 0, "first.txt" ) );
    H.Key( Qt::Key_W, Qt::ControlModifier );
    QTRY_VERIFY( H.Notice( 0 ) );
    QCOMPARE( Panel->TabCount(), 4 );
    H.Capture( "tab-lock-notice" );
    // 다른 일을 시작하면 사라진다.
    Panel->ActivateTab( Panel->FindTab( First ) + 1 );
    QTRY_VERIFY( !H.Notice( 0 ) );
    // 여러 탭 닫기는 잠긴 탭을 남긴다.
    QVERIFY( H.Run( "hc.tab.closeOthers" ) );
    QTRY_COMPARE( Panel->TabCount(), 2 );
    QVERIFY( Panel->FindTab( First ) >= 0 );

    // 이동 허용: 자유롭게 옮기고, 떠났다 돌아오면 잠근 폴더다.
    Panel->SetTabLock( Panel->FindTab( First ), workspace::TabLockKind::Open );
    Panel->ActivateTab( Panel->FindTab( First ) );
    QVERIFY( H.Loaded( 0 ) && H.Focus( 0, "two" ) );
    H.Key( Qt::Key_Return );
    QTRY_COMPARE( H.Here( 0 ), H.Path( "two" ) );
    QCOMPARE( H.Now( 0 ).id_, First );
    QVERIFY( H.Now( 0 ).away_ );
    QCOMPARE( H.Now( 0 ).title_, QFileInfo( H.Folder( 0 ) ).fileName() );
    QCOMPARE( H.Now( 0 ).note_, QStringLiteral( "› two" ) );
    H.Capture( "tab-lock-away" );
    QVERIFY( H.Run( "hc.tab.menu" ) );
    QTRY_VERIFY( H.Menu( "hc.tabMenu" ) );
    QCOMPARE( H.Texts( H.Menu( "hc.tabMenu" ) ).mid( 0, 3 ), QStringList( { "잠근 폴더로 돌아가기(&B)", "지금 폴더로 다시 잠그기(&K)", "-" } ) );
    QCOMPARE( H.Item( H.Menu( "hc.tabMenu" ), "잠금" )->text().section( '\t', 1 ), QString( "이동 허용" ) );
    H.Capture( "tab-menu-away" );
    H.Menu( "hc.tabMenu" )->close();
    const int Other = Panel->FindTab( First ) == 0 ? 1 : 0;
    Panel->ActivateTab( Other );
    QVERIFY( H.Loaded( 0 ) );
    Panel->ActivateTab( Panel->FindTab( First ) );
    QTRY_COMPARE( H.Here( 0 ), H.Folder( 0 ) );
    QTRY_VERIFY( !H.Now( 0 ).away_ );
    // 작업공간에 남는다.
    const auto Saved = Panel->CaptureWorkspace();
    const auto Found = std::ranges::find_if( Saved.tabs_, [&]( const auto& Tab ) { return Tab.id_ == First; } );
    QVERIFY( Found != Saved.tabs_.end() && Found->lock_.kind_ == workspace::TabLockKind::Open );
}

// 닫기, 다시 열기, 같은 위치 정리, 주 메뉴.
inline void TabCloseUi( QMainUI* Main )
{
    TabHarness H( Main );
    QVERIFY( H.Prepare() && H.Open( { "one", "two", "three" } ) );
    auto* Panel = H.At( 0 );
    const auto Base = H.Titles( 0 );
    Panel->SetTabColor( 2, 5 );
    Panel->ActivateTab( 2 );
    QVERIFY( H.Loaded( 0 ) && H.Focus( 0, "in-two.txt" ) );
    H.Key( Qt::Key_W, Qt::ControlModifier );
    QTRY_COMPARE( Panel->TabCount(), 3 );
    // 직전에 있던 탭으로 간다.
    QCOMPARE( Panel->CurrentTabIndex(), 0 );
    QVERIFY( H.Loaded( 0 ) && H.Focus( 0, "first.txt" ) );
    H.Key( Qt::Key_W, Qt::ControlModifier | Qt::AltModifier );
    QTRY_COMPARE( Panel->TabCount(), 4 );
    QCOMPARE( Panel->CurrentTabIndex(), 2 );
    QTRY_COMPARE( H.Here( 0 ), H.Path( "two" ) );
    QCOMPARE( H.Now( 0 ).color_, 5 );
    QCOMPARE( H.Titles( 0 ), Base );
    QTRY_VERIFY( H.Grid( 0 ) && H.Grid( 0 )->isAncestorOf( QApplication::focusWidget() ) );

    Panel->ActivateTab( 1 );
    QVERIFY( H.Run( "hc.tab.closeRight" ) );
    QTRY_COMPARE( H.Titles( 0 ), Base.mid( 0, 2 ) );
    QVERIFY( H.Run( "hc.tab.closeLeft" ) );
    QTRY_COMPARE( H.Titles( 0 ), Base.mid( 1, 1 ) );
    QCOMPARE( H.Tabs()->ClosedTabs().size(), 3 );
    // 마지막 폴더 탭은 닫지 않는다.
    QVERIFY( !Panel->CanCloseTab( 0 ) );

    auto* Recent = H.Tabs()->Sections().value( "tabRecent" ).data();
    emit Recent->aboutToShow();
    QCOMPARE( Recent->actions().size(), 5 );
    QVERIFY( Recent->actions().first()->text().contains( QStringLiteral( " › " ) ) );
    Recent->popup( Main->mapToGlobal( QPoint( 200, 120 ) ) );
    H.Capture( "tab-recent" );
    Recent->close();
    while( !H.Tabs()->ClosedTabs().isEmpty() ) H.Tabs()->Reopen();
    QTRY_COMPARE( Panel->TabCount(), 4 );

    // 같은 폴더를 연 탭은 하나만 남긴다. 지금 탭이 먼저다.
    Panel->DuplicateTab( 1 );
    QTRY_COMPARE( Panel->TabCount(), 5 );
    const auto Kept = H.Now( 0 ).id_;
    QVERIFY( H.Loaded( 0 ) );
    QVERIFY( H.Run( "hc.tab.closeSame" ) );
    QTRY_COMPARE( Panel->TabCount(), 4 );
    QCOMPARE( H.Now( 0 ).id_, Kept );

    // 주 메뉴의 탭 메뉴는 지금 탭에 적용된다.
    const QPointer<QMenu> Root = Main->findChild<QMenu*>( "hc.userMenu.tabs" );
    QVERIFY( Root );
    Root->popup( Main->mapToGlobal( QPoint( 160, 90 ) ) );
    QTRY_VERIFY( Root->isVisible() );
    const auto Lines = H.Texts( Root );
    for( const auto* Text : { "색(&O)", "잠금(&L)", "최근에 닫은 탭(&R)", "탭 묶음(&G)", "탭 메뉴 열기(&K)" } ) QVERIFY2( Lines.contains( QString::fromUtf8( Text ) ), qPrintable( Lines.join( '|' ) ) );
    QVERIFY2( H.Item( Root, QStringLiteral( "반대 패널로 이동" ) )->text().contains( '\t' ), qPrintable( H.Item( Root, QStringLiteral( "반대 패널로 이동" ) )->text() ) );
    H.Capture( "tab-main-menu" );
    if( auto* Several = H.Item( Root, QStringLiteral( "여러 탭 닫기" ) )->menu() )
    {
        Root->setActiveAction( Several->menuAction() );
        QTRY_VERIFY( Several->isVisible() );
        H.Capture( "tab-main-close" );
        Several->hide();
    }
    QVERIFY( Root && Root->isVisible() );
    Root->close();
}

// 새 탭으로 열기와 패널 사이 옮기기.
inline void TabOpenUi( QMainUI* Main )
{
    TabHarness H( Main );
    QVERIFY( H.Prepare() && H.Open( { "one", "two" } ) );
    auto *Left = H.At( 0 ), *Right = H.At( 1 );
    // Ctrl+↑: 커서의 폴더를 새 탭에서 연다. 파일 위에서는 아무 일도 하지 않고 커서도 그대로다.
    QVERIFY( H.Focus( 0, "first.txt" ) );
    H.Key( Qt::Key_Up, Qt::ControlModifier );
    QTest::qWait( 50 );
    QCOMPARE( Left->TabCount(), 3 );
    QCOMPARE( H.Current( 0 ), QString( "first.txt" ) );
    QVERIFY( H.Focus( 0, "one" ) );
    H.Key( Qt::Key_Up, Qt::ControlModifier );
    QTRY_COMPARE( Left->TabCount(), 4 );
    QTRY_COMPARE( H.Here( 0 ), H.Path( "one" ) );
    QTRY_VERIFY( H.Grid( 0 )->isAncestorOf( QApplication::focusWidget() ) );
    // 상위 폴더를 새 탭으로.
    QVERIFY( H.Loaded( 0 ) && H.Focus( 0, "in-one.txt" ) );
    QVERIFY( H.Run( "hc.tab.openParent" ) );
    QTRY_COMPARE( Left->TabCount(), 5 );
    QTRY_COMPARE( H.Here( 0 ), H.Folder( 0 ) );
    // 가운데 단추.
    QVERIFY( H.Loaded( 0 ) && H.Focus( 0, "two" ) );
    auto* View = H.Grid( 0 )->findChild<Qtitan::Grid*>()->viewport();
    View->repaint();
    QPoint At;
    for( const auto& Hit : H.Grid( 0 )->findChild<Qtitan::Grid*>()->hitInfoAll() )
        if( Hit.info() == Qtitan::GridHitInfo::Cell && H.Source( Hit.modelIndex() ).row() == H.Source( H.Grid( 0 )->BaseView()->focusedRow().modelIndex( 0 ) ).row() ) { At = Hit.rect().topLeft() + QPoint( 60, Hit.rect().height() / 2 ); break; }
    QVERIFY( !At.isNull() && H.Focus( 0, "first.txt" ) );
    QTest::mouseClick( View, Qt::MiddleButton, Qt::NoModifier, At );
    QTRY_COMPARE( Left->TabCount(), 6 );
    QTRY_COMPARE( H.Here( 0 ), H.Path( "two" ) );

    // 반대 패널의 새 탭에서 열기. 보던 패널에서 계속 입력한다.
    Left->ActivateTab( 0 );
    QVERIFY( H.Loaded( 0 ) && H.Focus( 0, "one" ) );
    const int Before = Right->TabCount();
    QVERIFY( H.Run( "hc.tab.openFolderOther" ) );
    QTRY_COMPARE( Right->TabCount(), Before + 1 );
    QTRY_COMPARE( H.Here( 1 ), H.Path( "one" ) );
    QCOMPARE( H.Active(), 0 );
    // 옮기기와 복사.
    const auto Moved = Left->DescribeTab( 1 ).id_;
    Left->SetTabColor( 1, 3 );
    Left->ActivateTab( 1 );
    QVERIFY( H.Loaded( 0 ) );
    QVERIFY( H.Run( "hc.tab.copyToOther" ) );
    QTRY_COMPARE( Right->TabCount(), Before + 2 );
    QCOMPARE( H.Now( 1 ).color_, 3 );
    QCOMPARE( H.Active(), 0 );
    QVERIFY( H.Run( "hc.tab.moveToOther" ) );
    QTRY_VERIFY( Right->FindTab( Moved ) >= 0 && Left->FindTab( Moved ) < 0 );
    QCOMPARE( H.Now( 1 ).id_, Moved );

    // 이미 열린 폴더면 그 탭으로 간다( 설정 ).
    H.Set( "openExisting", true );
    Left->ActivateTab( 0 );
    QVERIFY( H.Loaded( 0 ) && H.Focus( 0, "two" ) );
    const int Tabs = Left->TabCount();
    QVERIFY( H.Run( "hc.tab.openFolder" ) );
    QTRY_COMPARE( H.Here( 0 ), H.Path( "two" ) );
    QCOMPARE( Left->TabCount(), Tabs );
    Left->ActivateTab( 0 );
    QVERIFY( H.Loaded( 0 ) );
    TyStCommandMgr::GetInstance()->ProcessFavoriteDir( "cd " + QDir::toNativeSeparators( H.Path( "two" ) ), {} );
    QTRY_COMPARE( H.Here( 0 ), H.Path( "two" ) );
    QCOMPARE( Left->TabCount(), Tabs );
}

// 탭 목록과 전환 창.
inline void TabListUi( QMainUI* Main )
{
    TabHarness H( Main );
    QVERIFY( H.Prepare() && H.Open( { "alpha", "beta", "gamma" } ) );
    auto* Panel = H.At( 0 );
    Panel->SetTabColor( 1, 2 );
    Panel->SetTabLock( 2, workspace::TabLockKind::Closed );
    H.Key( Qt::Key_L, Qt::ControlModifier | Qt::AltModifier );
    QTRY_VERIFY( qobject_cast<ui::TabListPopup*>( QApplication::activePopupWidget() ) );
    auto* List = qobject_cast<ui::TabListPopup*>( QApplication::activePopupWidget() );
    auto* Find = List->findChild<QLineEdit*>( "hc.tabList.find" );
    auto* Rows = List->findChild<QListView*>( "hc.tabList.rows" );
    QVERIFY( Find && Find->hasFocus() && Rows );
    H.Capture( "tab-list" );
    // 단추의 오른쪽 끝에 맞춘다.
    const auto* Button = Panel->TabStrip()->listButton();
    QVERIFY( qAbs( List->mapToGlobal( List->PanelRect().topRight() ).x() + 1 - Button->mapToGlobal( QPoint( Button->width(), 0 ) ).x() ) <= 1
        || List->mapToGlobal( List->PanelRect().topLeft() ).x() <= Panel->TabStrip()->mapToGlobal( QPoint( 8, 0 ) ).x() );
    QTest::keyClicks( Find, "bet" );
    QTest::qWait( 50 );
    H.Capture( "tab-list-find" );
    QTest::keyClick( Find, Qt::Key_Return );
    QTRY_VERIFY( !QApplication::activePopupWidget() );
    QTRY_COMPARE( H.Now( 0 ).title_, QString( "beta" ) );
    QTRY_VERIFY( H.Loaded( 0 ) && H.Grid( 0 )->isAncestorOf( QApplication::focusWidget() ) );

    // 전환 창: Ctrl 을 떼면 고른 탭으로 간다.
    bool Down = true;
    auto& Switcher = H.Tabs()->Switcher();
    const auto Real = std::exchange( Switcher.ctrlDown_, [&Down] { return Down; } );
    const auto Restore = qScopeGuard( [&] { Switcher.ctrlDown_ = Real; } );
    const int From = Panel->CurrentTabIndex();
    // Ctrl 을 누른 채로 둔다. keyClick 은 끝에 Ctrl 도 뗀다.
    const auto Tab = [] { QTest::keyPress( QApplication::focusWidget(), Qt::Key_Tab, Qt::ControlModifier ); };
    Tab();
    QVERIFY( Switcher.Active() );
    QCOMPARE( Panel->CurrentTabIndex(), From );
    QTest::qWait( 300 );
    H.Capture( "tab-switcher" );
    Tab();
    Down = false;
    QTRY_VERIFY( !Switcher.Active() );
    QTRY_COMPARE( Panel->CurrentTabIndex(), ( From + 2 ) % Panel->TabCount() );
    // Esc 는 그대로 둔다.
    Down = true;
    const int Stay = Panel->CurrentTabIndex();
    QVERIFY( H.Loaded( 0 ) );
    Tab();
    QVERIFY( Switcher.Active() );
    QTest::keyClick( QApplication::focusWidget(), Qt::Key_Escape );
    QVERIFY( !Switcher.Active() );
    QCOMPARE( Panel->CurrentTabIndex(), Stay );
    // 전환 창을 끄면 바로 옮긴다.
    H.Set( "switcher", false );
    H.Key( Qt::Key_Tab, Qt::ControlModifier );
    QTRY_COMPARE( Panel->CurrentTabIndex(), ( Stay + 1 ) % Panel->TabCount() );
    // 최근에 쓴 순서면 직전 탭과 오간다.
    H.Set( "order", "recent" );
    QVERIFY( H.Loaded( 0 ) );
    H.Key( Qt::Key_Tab, Qt::ControlModifier );
    QTRY_COMPARE( Panel->CurrentTabIndex(), Stay );
}

// 탭 묶음 저장 · 열기 · 관리.
inline void TabGroupsUi( QMainUI* Main )
{
    TabHarness H( Main );
    QVERIFY( H.Prepare() && H.Open( { "one", "two" } ) && H.Open( { "three" }, 1 ) );
    QVERIFY( H.Focus( 0, "first.txt" ) );
    H.At( 0 )->RenameTab( 1, "초안", 1 );
    H.At( 0 )->SetTabLock( 2, workspace::TabLockKind::Closed );
    const auto Later = []( auto Run ) { QTimer::singleShot( 300, qApp, Run ); };
    bool Seen = false;
    Later( [&] {
        auto* Dialog = qobject_cast<ui::TabGroupSaveDialog*>( QApplication::activeModalWidget() );
        if( !Dialog ) return;
        const auto Close = qScopeGuard( [Dialog] { if( Dialog->isVisible() ) Dialog->reject(); } );
        auto* Name = Dialog->findChild<QLineEdit*>( "hc.tabGroup.name" );
        auto* List = Dialog->findChild<QListWidget*>( "hc.tabGroup.tabs" );
        QVERIFY( Name && Name->hasFocus() && List );
        QCOMPARE( List->count(), 5 );
        QVERIFY( !Dialog->AcceptButton()->isEnabled() );
        Name->setText( "월말 보고" );
        QVERIFY( Dialog->AcceptButton()->isEnabled() );
        H.Capture( "tab-group-save" );
        Dialog->findChild<fm::ui::SegmentedControl*>( "hc.tabGroup.scope" )->setCurrentIndex( 0 );
        QCOMPARE( Dialog->Result().right_.size(), 0 );
        QCOMPARE( Dialog->Result().left_.size(), 3 );
        Dialog->findChild<fm::ui::SegmentedControl*>( "hc.tabGroup.scope" )->setCurrentIndex( 2 );
        // 체크 칸을 눌러도 한 번만 바뀐다.
        QTest::mouseClick( List->viewport(), Qt::LeftButton, Qt::NoModifier, List->visualItemRect( List->item( 0 ) ).topLeft() + QPoint( 18, 16 ) );
        QCOMPARE( List->item( 0 )->checkState(), Qt::Unchecked );
        QCOMPARE( Dialog->Result().Count(), 4 );
        Seen = true;
        Dialog->AcceptButton()->click();
    } );
    QVERIFY( H.Run( "hc.tab.saveGroup" ) );
    QVERIFY( Seen );
    auto Groups = tabs::Groups();
    QCOMPARE( Groups.size(), 1 );
    QCOMPARE( Groups[0].name_, QString( "월말 보고" ) );
    QCOMPARE( Groups[0].left_.size(), 2 );
    QCOMPARE( Groups[0].left_[0].name_, QString( "초안" ) );
    QCOMPARE( Groups[0].left_[1].lock_.kind_, workspace::TabLockKind::Closed );
    QVERIFY( !Groups[0].replace_ );

    // 지금 탭 뒤에 더한다.
    QCOMPARE( H.Tabs()->OpenGroup( Groups[0] ), 4 );
    QTRY_COMPARE( H.At( 0 )->TabCount(), 5 );
    QCOMPARE( H.At( 1 )->TabCount(), 4 );
    QCOMPARE( H.Now( 0 ).title_, QString( "초안" ) );
    QTRY_COMPARE( H.Here( 0 ), H.Path( "one" ) );
    QCOMPARE( H.Active(), 0 );
    // 지금 탭을 닫고 연다. 잠긴 탭 둘은 남는다.
    Groups[0].replace_ = true;
    QCOMPARE( H.Tabs()->OpenGroup( Groups[0] ), 4 );
    QTRY_COMPARE( H.At( 0 )->TabCount(), 4 );
    QCOMPARE( H.At( 1 )->TabCount(), 2 );

    auto Two = Groups;
    Two.append( { "사진 정리", { Groups[0].left_[0] }, {}, false } );
    QVERIFY( tabs::SaveGroups( Two ) );
    auto* Section = H.Tabs()->Sections().value( "tabGroups" ).data();
    emit Section->aboutToShow();
    QCOMPARE( H.Texts( Section ), QStringList( { "지금 탭을 묶음으로 저장(&S)…", "-", "월말 보고(&1)", "사진 정리(&2)", "-", "묶음 관리(&M)…" } ) );
    QCOMPARE( Section->actions().at( 2 )->text().section( '\t', 1 ), QString( "왼쪽 2 · 오른쪽 2" ) );
    Section->popup( Main->mapToGlobal( QPoint( 200, 120 ) ) );
    H.Capture( "tab-groups-menu" );
    Section->close();
    Seen = false;
    Later( [&] {
        auto* Dialog = qobject_cast<ui::TabGroupsDialog*>( QApplication::activeModalWidget() );
        if( !Dialog ) return;
        const auto Close = qScopeGuard( [Dialog] { if( Dialog->isVisible() ) Dialog->reject(); } );
        auto* List = Dialog->findChild<QListWidget*>( "hc.tabGroup.list" );
        auto* Table = Dialog->findChild<QTreeView*>( "hc.tabGroup.tabs" );
        QVERIFY( List && Table );
        QCOMPARE( Table->model()->rowCount(), 4 );
        H.Capture( "tab-group-manage" );
        Dialog->findChild<QPushButton*>( "hc.tabGroup.down" )->click();
        QCOMPARE( List->currentRow(), 1 );
        Table->setCurrentIndex( Table->model()->index( 0, 0 ) );
        Dialog->findChild<QPushButton*>( "hc.tabGroup.takeOut" )->click();
        QCOMPARE( Table->model()->rowCount(), 3 );
        // 같은 이름이 둘이면 저장할 수 없다.
        auto* Name = Dialog->findChild<QLineEdit*>( "hc.tabGroup.name" );
        Name->setText( "사진 정리" );
        emit Name->textEdited( "사진 정리" );
        QVERIFY( !Dialog->AcceptButton()->isEnabled() );
        Name->setText( "월말" );
        emit Name->textEdited( "월말" );
        QVERIFY( Dialog->AcceptButton()->isEnabled() );
        Seen = true;
        Dialog->AcceptButton()->click();
    } );
    QVERIFY( H.Run( "hc.tab.groups" ) );
    QVERIFY( Seen );
    Groups = tabs::Groups();
    QCOMPARE( Groups.size(), 2 );
    QCOMPARE( Groups[0].name_, QString( "사진 정리" ) );
    QCOMPARE( Groups[1].name_, QString( "월말" ) );
    QCOMPARE( Groups[1].Count(), 3 );
}

// 마우스로 탭과 파일을 끌어 놓는다. 진짜 창에서만 돈다.
inline void TabDragUi( QMainUI* Main )
{
    if( QGuiApplication::platformName() == "offscreen" ) QSKIP( "native drag needs a real window" );
    TabHarness H( Main );
    QVERIFY( H.Prepare() && H.Open( { "one", "two", "three" } ) );
    auto *Left = H.At( 0 ), *Right = H.At( 1 );
    const auto Order = Left->TabIds();
    const auto Middle = [&]( int Side, int Tab ) { return H.Bar( Side )->tabRect( Tab ).center(); };
    // 같은 줄에서 순서를 바꾼다.
    QVERIFY( NativeDrag( H.Bar( 0 ), Middle( 0, 1 ), H.Bar( 0 ), H.Bar( 0 )->tabRect( 3 ).center() + QPoint( 20, 0 ), [&] { H.Capture( "tab-drag-order" ); } ) );
    QTRY_COMPARE( Left->TabIds(), QStringList( { Order[0], Order[2], Order[3], Order[1] } ) );
    // 반대 패널로 옮긴다.
    QVERIFY( NativeDrag( H.Bar( 0 ), Middle( 0, 1 ), H.Bar( 1 ), Middle( 1, 0 ) + QPoint( 20, 0 ), [&] { H.Capture( "tab-drag-move" ); } ) );
    QTRY_VERIFY( Right->FindTab( Order[2] ) == 1 && Left->FindTab( Order[2] ) < 0 );
    QCOMPARE( H.Active(), 1 );
    // Ctrl 을 누르면 복사한다.
    const int Count = Right->TabCount();
    QVERIFY( NativeDrag( H.Bar( 0 ), Middle( 0, 1 ), H.Bar( 1 ), Middle( 1, 0 ) - QPoint( 20, 0 ), {}, true ) );
    QTRY_COMPARE( Right->TabCount(), Count + 1 );
    QVERIFY( Left->FindTab( Order[3] ) >= 0 );

    // 파일을 탭으로 끌면 그 폴더에 복사한다. 머물면 그 탭이 열린다.
    const auto Grab = [&]( const QString& Name, QWidget*& View ) {
        Left->ActivateTab( 0 );
        if( !H.Loaded( 0 ) || !H.Focus( 0, Name ) ) return QPoint{};
        auto* Grid = H.Grid( 0 )->findChild<Qtitan::Grid*>();
        View = Grid->viewport();
        View->repaint();
        const auto Row = H.Source( H.Grid( 0 )->BaseView()->focusedRow().modelIndex( 0 ) ).row();
        for( const auto& Hit : Grid->hitInfoAll() )
            if( Hit.info() == Qtitan::GridHitInfo::Cell && H.Source( Hit.modelIndex() ).row() == Row ) return Hit.rect().topLeft() + QPoint( 60, Hit.rect().height() / 2 );
        return QPoint{};
    };
    const int Target = Left->FindTab( Order[1] );
    QWidget* View = nullptr;
    auto At = Grab( "first.txt", View );
    QVERIFY( !At.isNull() );
    // 머물지 않고 놓으면 보던 탭은 그대로다.
    QVERIFY( NativeDrag( View, At, H.Bar( 0 ), Middle( 0, Target ) ) );
    QTRY_VERIFY_WITH_TIMEOUT( QFile::exists( H.Path( "one/first.txt" ) ), 10000 );
    QVERIFY( QFile::exists( H.Path( "first.txt" ) ) );
    QCOMPARE( Left->CurrentTabIndex(), 0 );
    QCOMPARE( Left->TabStrip()->tabMark( Target ).emphasis, fm::style::TabEmphasis::None );
    // 머물러 탭이 열린 뒤 그 탭에 놓는다.
    const auto Opened = [&] {
        QCOMPARE( Left->TabStrip()->tabMark( Target ).emphasis, fm::style::TabEmphasis::Drop );
        H.Capture( "tab-drag-file" );
        QTRY_COMPARE_WITH_TIMEOUT( Left->CurrentTabIndex(), Target, 3000 );
    };
    At = Grab( "second.txt", View );
    QVERIFY( !At.isNull() );
    QVERIFY( NativeDrag( View, At, H.Bar( 0 ), Middle( 0, Target ), Opened ) );
    QTRY_VERIFY_WITH_TIMEOUT( QFile::exists( H.Path( "one/second.txt" ) ), 10000 );
    // 열린 탭의 목록 안에도 놓을 수 있다.
    At = Grab( "third.txt", View );
    QVERIFY( !At.isNull() );
    QVERIFY( NativeDrag( View, At, H.Bar( 0 ), Middle( 0, Target ), Opened, false, View, QPoint( View->width() / 2, View->height() - 40 ) ) );
    QTRY_VERIFY_WITH_TIMEOUT( QFile::exists( H.Path( "one/third.txt" ) ), 10000 );
    QVERIFY( QFile::exists( H.Path( "third.txt" ) ) );
}

// 한글 입력 상태에서도 메뉴의 글자 키가 듣는다. 진짜 입력기가 필요하다.
inline void TabMenuInputUi( QMainUI* Main )
{
    if( QGuiApplication::platformName() == "offscreen" ) QSKIP( "native input needs a real window" );
    TabHarness H( Main );
    QVERIFY( H.Prepare() && H.Open( { "one" } ) );
    const auto Shell = reinterpret_cast<HWND>( Main->winId() );
    QTRY_COMPARE( GetForegroundWindow(), Shell );
    const auto Before = GetKeyboardLayout( 0 );
    const auto Korean = LoadKeyboardLayoutW( L"00000412", KLF_NOTELLSHELL );
    QVERIFY( Korean && ActivateKeyboardLayout( Korean, 0 ) );
    const auto Restore = qScopeGuard( [Before] { ActivateKeyboardLayout( Before, 0 ); } );
    QTest::qWait( 300 );
    auto* Focus = QApplication::focusWidget();
    QVERIFY( Focus && Focus->testAttribute( Qt::WA_InputMethodEnabled ) );
    const auto Key = []( std::initializer_list<WORD> Codes ) {
        std::vector<INPUT> Events;
        for( const auto Code : Codes ) { INPUT Event{}; Event.type = INPUT_KEYBOARD; Event.ki.wVk = Code; Events.push_back( Event ); }
        for( auto It = std::rbegin( Codes ); It != std::rend( Codes ); ++It ) { INPUT Event{}; Event.type = INPUT_KEYBOARD; Event.ki.wVk = *It; Event.ki.dwFlags = KEYEVENTF_KEYUP; Events.push_back( Event ); }
        return SendInput( UINT( Events.size() ), Events.data(), sizeof( INPUT ) ) == Events.size();
    };
    const auto Hangul = [Shell] {
        const auto Context = ImmGetContext( Shell );
        DWORD Conversion = 0, Sentence = 0;
        const bool Open = Context && ImmGetOpenStatus( Context ) && ImmGetConversionStatus( Context, &Conversion, &Sentence ) && ( Conversion & IME_CMODE_NATIVE );
        if( Context ) ImmReleaseContext( Shell, Context );
        return Open;
    };
    if( !Hangul() ) QVERIFY( Key( { VK_HANGUL } ) );
    QTRY_VERIFY( Hangul() );
    QVERIFY( Key( { VK_CONTROL, VK_F10 } ) );
    QTRY_VERIFY( H.Menu( "hc.tabMenu" ) );
    QVERIFY( !Focus->testAttribute( Qt::WA_InputMethodEnabled ) );
    QTest::qWait( 100 );
    // D: 탭 복제.
    const int Count = H.At( 0 )->TabCount();
    // 창에서 입력기가 떨어져 있어야 글자 키가 메뉴로 간다.
    QTRY_VERIFY( !Hangul() );
    QVERIFY( Key( { 'D' } ) );
    QTRY_COMPARE( H.At( 0 )->TabCount(), Count + 1 );
    QTRY_VERIFY( !QApplication::activePopupWidget() );
    // 메뉴가 닫히면 목록에서 다시 한글을 쓸 수 있다.
    QVERIFY( Focus->testAttribute( Qt::WA_InputMethodEnabled ) );
    QTRY_VERIFY( Hangul() );
    QVERIFY( Key( { VK_HANGUL } ) );
}

// 설정 › 파일 패널 › 탭.
inline void TabSettingsUi( QMainUI* Main, const std::function<bool( QMainOpts&, const QString& )>& Shot )
{
    TabHarness H( Main );
    QVERIFY( H.Prepare() );
    QMainOpts Dialog( Main );
    Dialog.show();
    Dialog.ShowSearchPage( "tabs" );
    auto* Page = Dialog.findChild<ui::TabSettingsPage*>();
    QVERIFY( Page );
    QTRY_VERIFY( Page->isVisible() );
    const auto Combo = [Page]( const char* Name ) { return Page->findChild<QComboBox*>( Name ); };
    QCOMPARE( Combo( "hc.settings.tabs.afterClose" )->currentData().toString(), QString( "previous" ) );
    QCOMPARE( Combo( "hc.settings.tabs.closedCount" )->currentData().toInt(), 20 );
    QVERIFY( Page->findChild<QCheckBox*>( "hc.settings.tabs.switcher" )->isChecked() );
    QVERIFY( Shot( Dialog, "tab-settings" ) );
    auto* Apply = Dialog.findChild<QPushButton*>( "btnApply" );
    Apply->setEnabled( false );
    const auto Pick = [&]( const char* Name, const QVariant& Value ) { Combo( Name )->setCurrentIndex( Combo( Name )->findData( Value ) ); };
    Pick( "hc.settings.newTabPosition", "right" );
    Pick( "hc.settings.tabs.doubleClick", "rename" );
    Pick( "hc.settings.tabs.closedCount", 0 );
    Page->findChild<QCheckBox*>( "hc.settings.tabs.openExisting" )->click();
    QVERIFY( Apply->isEnabled() );
    Apply->click();
    const auto Saved = tabs::CurrentSettings();
    QCOMPARE( Saved.doubleClick_, QString( "rename" ) );
    QCOMPARE( Saved.closedCount_, 0 );
    QVERIFY( Saved.openExisting_ );
    QCOMPARE( settings::AppSettings().Read( settings::Section::General ).toObject().value( "newTabPosition" ).toString(), QString( "right" ) );
}
}
