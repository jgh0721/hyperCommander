#pragma once
/// UIs
#include "HyperCommander/UIs/cmpPanel.hpp"
#include "HyperCommander/UIs/dlgMain.hpp"
#include "HyperCommander/UIs/panelSet.hpp"
#include "HyperCommander/UIs/panelTree.hpp"
#include "HyperCommander/UIs/previewFullscreen.hpp"
#include "HyperCommander/UIs/soloMode.hpp"
#include "HyperCommander/UIs/soloTabBar.hpp"
#include "HyperCommander/UIs/Components/cmpView.hpp"
#include "HyperCommander/UIs/Components/cmpSystemView.hpp"
/// 고유 라이브러리
#include "UniqueLibs/colorSchemeMgr.hpp"
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiBridge.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/qtPluginViewerSurface.hpp"
#include "UniqueLibs/qtViewerSurface.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/system/environmentApplication.hpp"
#include "UniqueLibs/soloSettings.hpp"
#include "UniqueLibs/tag/tagDetailView.hpp"
#include "UniqueLibs/tag/tagView.hpp"
#include "UniqueLibs/tag/tagForm.hpp"
/// 공통 라이브러리
#include "commonLibs/document/epub/epubTemplate.hpp"
/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/PanelTabStrip.h>
#include <fmwidgets/SegmentedControl.h>
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <functional>
#include <QAbstractProxyModel>
#include <QBuffer>
#include <QCryptographicHash>
#include <QLineEdit>
#include <QLabel>
#include <QMimeData>
#include <QPainter>
#include <QPdfWriter>
#include <QSplitter>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>
#include <QtitanGrid.h>

namespace hc::tests
{
// 두 패널에 임시 폴더를 하나씩 연 실제 메인 창. 끝나면 설정과 작업공간을 되돌린다.
class SoloHarness
{
  public:
    explicit SoloHarness( QMainUI* Main )
        : main_( Main ), saved_( Main->CaptureWorkspace() ), settings_( hc::settings::AppSettings().Object() ), scheme_( fm::style::ThemeManager::instance().scheme() )
    {
        // 화면을 시안과 대조할 때 테마를 정해 찍는다. 없으면 시스템 설정을 따른다.
        const auto Scheme = qEnvironmentVariable( "HC_UI_SCHEME" );
        if( Scheme.isEmpty() ) return;
        auto General = hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject();
        General["themeMode"] = Scheme;
        hc::settings::AppSettings().Put( hc::settings::Section::General, General );
        show( Scheme == "dark" ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light );
    }
    ~SoloHarness()
    {
        if( leave_ ) return;
        Solo()->ShowBoth();
        for( const int Index : { 0, 1 } )
            if( auto* Panel = At( Index ); qobject_cast<CQuickView*>( View( Index ) ) ) Panel->CloseQuickView( Panel->CurrentTabIndex() );
        hc::settings::AppSettings().Replace( settings_ );
        hc::settings::AppSettings().Commit();
        if( fm::style::ThemeManager::instance().scheme() != scheme_ ) show( scheme_ );
        main_->RestoreWorkspace( saved_ );
    }
    // 끝난 모습을 그대로 둔다. 다음 프로세스가 저장된 것을 이어서 본다.
    bool leave_ = false;
    // 파일 목록의 색은 테마와 따로 전해진다.
    static void show( fm::style::ThemeManager::Scheme Scheme )
    {
        fm::style::ThemeManager::instance().setScheme( Scheme );
        auto* Colors = TyStColorSchemeMgr::GetInstance();
        Colors->Refresh();
        emit Colors->sigColorSchemeChanged( Colors->Current() );
    }
    bool Prepare( const QStringList& Names = { "first.txt", "second.txt", "third.txt" } )
    {
        if( !left_.isValid() || !right_.isValid() ) return false;
        for( const auto& Name : Names )
            for( const auto* Folder : { &left_, &right_ } )
                if( !Put( Folder->filePath( ( Folder == &right_ ? "r-" : "" ) + Name ), "synthetic " + Name.toUtf8() ) ) return false;
        main_->showNormal();
        // 배율이 높으면 화면이 이 크기보다 작다. 넘치는 창은 되돌릴 때 화면 안으로 옮겨져 자리를 견줄 수 없다.
        const auto Room = main_->screen()->availableGeometry();
        const auto Frame = main_->frameGeometry().size() - main_->size();
        main_->resize( QSize( 1360, 850 ).boundedTo( Room.size() - Frame - QSize( 16, 16 ) ) );
        main_->move( Room.topLeft() + QPoint( 8, 8 ) );
        for( const int Index : { 0, 1 } )
        {
            hc::workspace::TabState Tab;
            Tab.id_ = QString( "solo-%1" ).arg( Index );
            Tab.location_ = { hc::storage::LocatorKind::Local, QDir::toNativeSeparators( Folder( Index ) ).toStdString() };
            hc::workspace::PaneState Pane;
            Pane.tabs_ = { Tab };
            At( Index )->RestoreWorkspace( Pane );
            if( !QTest::qWaitFor( [&] { return Model( Index ) && !Model( Index )->IsLoading() && Model( Index )->rowCount() > 1; }, 10000 ) ) return false;
        }
        main_->raise();
        main_->activateWindow();
        if( !QTest::qWaitForWindowActive( main_ ) ) return false;
        return Focus( 0, "first.txt" );
    }
    static bool Put( const QString& Path, const QByteArray& Bytes )
    {
        QFile File( Path );
        return File.open( QIODevice::WriteOnly ) && File.write( Bytes ) == Bytes.size();
    }

    CSoloMode*      Solo() const { return main_->Solo(); }
    CPanelTree*     Splitter() const { return main_->Panels()->Tree(); }
    CmpPanel*       At( int Index ) const { return main_->Panels()->At( Index ); }
    CViewT*         View( int Index ) const { return At( Index )->GetFocusView( At( Index )->CurrentTabIndex() ); }
    CGridView*      Grid( int Index ) const { return qobject_cast<CGridView*>( View( Index ) ); }
    CFSModel*       Model( int Index ) const { return Grid( Index ) ? qobject_cast<CFSModel*>( Grid( Index )->BaseModel() ) : nullptr; }
    CQuickView*     Quick( int Index ) const { return qobject_cast<CQuickView*>( View( Index ) ); }
    QString         Folder( int Index ) const { return Index ? right_.path() : left_.path(); }
    CKeyButton*     Button( int Index, const char* Name ) const { return At( Index )->findChild<CKeyButton*>( Name ); }
    bool            Shown( int Index, const char* Name ) const { const auto* Item = Button( Index, Name ); return Item && Item->isVisible(); }
    QString         State() const { return main_->findChild<QLabel*>( "hc.soloState" )->text(); }
    int             Active() const { return main_->CaptureWorkspace().activePane_; }

    static QModelIndex Source( QModelIndex Index )
    {
        while( const auto* Proxy = qobject_cast<const QAbstractProxyModel*>( Index.model() ) ) Index = Proxy->mapToSource( Index );
        return Index;
    }
    bool Focus( int Index, const QString& Name ) const
    {
        auto* List = Grid( Index );
        if( !List ) return false;
        for( int Row = 0; Row < List->BaseView()->modelController()->getGridRowCount(); ++Row )
        {
            List->BaseView()->setFocusedRowIndex( Row );
            if( const auto Item = Source( List->BaseView()->focusedRow().modelIndex( 0 ) ); Item.isValid() && Model( Index )->GetName( Item ) == Name )
            {
                emit At( Index )->sig_NotifyPanelActivated();
                List->EnsureKeyboardFocusOnView();
                return true;
            }
        }
        return false;
    }
    QString Current( int Index ) const
    {
        const auto Row = Grid( Index )->BaseView()->focusedRow();
        return Row.isValid() ? Model( Index )->GetName( Source( Row.modelIndex( 0 ) ) ) : QString{};
    }
    static void Key( Qt::Key Code, Qt::KeyboardModifiers Modifiers = Qt::NoModifier )
    {
        QVERIFY( QApplication::focusWidget() );
        QTest::keyClick( QApplication::focusWidget(), Code, Modifiers );
    }
    // 단축키와 같은 길이다. 메뉴에 있는 명령은 켜져 있어야 실행된다.
    static bool Run( const QString& Id )
    {
        auto* Commands = TyStCommandMgr::GetInstance();
        if( const auto* Action = Commands->Bridge()->Action( Id ); Action && !Action->isEnabled() ) return false;
        return Commands->Bridge()->ExecuteCommand( Id ) || Commands->InvokeCommand( Id, {} );
    }
    static bool Enabled( QMainUI* Main, const QString& Id )
    {
        const auto* Action = Main->findChild<QAction*>( "hc.menu." + Id );
        return Action && Action->isEnabled();
    }
    bool OpenPreview( int From, const QString& Name )
    {
        if( !Focus( From, Name ) ) return false;
        Key( Qt::Key_Q, Qt::ControlModifier );
        return QTest::qWaitFor( [&] { return Quick( 1 - From ) != nullptr; }, 5000 );
    }
    bool Ready( int Index ) const
    {
        return QTest::qWaitFor( [&] {
            const auto* Surface = Quick( Index ) ? Quick( Index )->findChild<QtViewerSurface*>() : nullptr;
            return Surface && Surface->IsReady();
        }, 20000 );
    }
    void Capture( const QString& Name ) const
    {
        const auto Out = qEnvironmentVariable( "HC_UI_ARTIFACT_DIR" );
        if( Out.isEmpty() ) return;
        QTest::qWait( 200 );
        // 미리 보기는 다른 프로세스의 창이고 웹 문서와 떠 있는 막대는 이 창의 그림에도 없다. 화면에서 그대로 옮긴다.
        auto       Image = main_->grab();
        const auto Area = QRect( main_->mapToGlobal( QPoint() ), main_->size() ).translated( -main_->screen()->geometry().topLeft() );
        const auto Screen = main_->screen()->grabWindow( 0, Area.x(), Area.y(), Area.width(), Area.height() );
        ( Screen.isNull() ? Image : Screen ).save( QDir( Out ).filePath( QString( "%1-dpr%2.png" ).arg( Name ).arg( main_->devicePixelRatioF() ) ) );
    }

    // 화면에 실제로 보이는 색. 미리 보기는 다른 프로세스가 그린다.
    // 뷰어는 다른 프로세스의 창이라 Qt 이벤트가 닿지 않는다.
    static bool Click( QPoint Global )
    {
        const auto* Screen = QGuiApplication::screenAt( Global );
        if( !Screen ) return false;
        const auto Origin = Screen->geometry().topLeft();
        const auto At = Origin + ( QPointF( Global - Origin ) * Screen->devicePixelRatio() ).toPoint();
        INPUT Events[2]{};
        Events[0].type = Events[1].type = INPUT_MOUSE;
        Events[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        Events[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        // 사람이 누르는 만큼 누르고 있는다. 미리 보기는 다른 프로세스 위의 클릭을 타이머로 살핀다.
        if( !SetCursorPos( At.x(), At.y() ) || SendInput( 1, Events, sizeof( INPUT ) ) != 1 ) return false;
        QTest::qWait( 120 );
        return SendInput( 1, Events + 1, sizeof( INPUT ) ) == 1;
    }
    QColor Pixel( QPoint Global ) const
    {
        const auto At = Global - main_->screen()->geometry().topLeft();
        return main_->screen()->grabWindow( 0, At.x(), At.y(), 1, 1 ).toImage().pixelColor( 0, 0 );
    }

    QMainUI*              main_;
    hc::workspace::State  saved_;
    QJsonObject           settings_;
    fm::style::ThemeManager::Scheme scheme_;
    QTemporaryDir         left_, right_;
};

// 전환 키 · 단추 · 탭 두 번 누르기 · Tab · 상태 줄 · 저장한 상태.
inline void SoloPanelsUi( QMainUI* Main )
{
    SoloHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Solo = H.Solo();
    auto* Splitter = H.Splitter();
    QVERIFY( Solo && Splitter );
    QVERIFY( !Solo->Active() );
    Splitter->SetWidths( 500, Splitter->width() - 500 );
    const auto Before = Splitter->Widths();
    QCOMPARE( H.State(), QStringLiteral( "양쪽 보기 · 왼쪽 패널" ) );
    QVERIFY( H.Shown( 0, "hc.solo.wide" ) && H.Shown( 1, "hc.solo.wide" ) );
    QVERIFY( !H.Shown( 0, "hc.solo.both" ) && !H.Shown( 0, "hc.solo.swap" ) );
    H.Capture( "both-list" );

    // F11 은 목록에 포커스를 둔 채 그 패널을 넓힌다.
    H.Key( Qt::Key_F11 );
    QTRY_VERIFY( Solo->Active() );
    QVERIFY( H.At( 0 )->isVisible() && !H.At( 1 )->isVisible() );
    QCOMPARE( H.At( 0 )->width(), Splitter->width() );
    QCOMPARE( Solo->HiddenPanel(), H.At( 1 ) );
    QVERIFY( H.Grid( 0 )->isAncestorOf( QApplication::focusWidget() ) );
    QCOMPARE( H.Current( 0 ), QString( "first.txt" ) );
    QVERIFY( H.Shown( 0, "hc.solo.both" ) && H.Shown( 0, "hc.solo.swap" ) && !H.Shown( 0, "hc.solo.wide" ) );
    QCOMPARE( H.State(), QStringLiteral( "단독 모드 · 왼쪽 패널" ) );
    QVERIFY( !H.Button( 0, "hc.solo.both" )->geometry().intersects( H.Button( 0, "hc.solo.swap" )->geometry() ) );
    // 창 제목은 전체 경로가 아니라 탭에 보이는 이름이다.
    QTRY_COMPARE( Main->windowTitle(), QFileInfo( H.Folder( 0 ) ).fileName() + QStringLiteral( " — HyperCommander" ) );
    H.Capture( "solo-list" );

    // Tab 은 숨은 패널로 바꾼다. 다시 누르면 돌아온다.
    H.Key( Qt::Key_Tab );
    QTRY_VERIFY( H.At( 1 )->isVisible() && !H.At( 0 )->isVisible() );
    QCOMPARE( H.Active(), 1 );
    QCOMPARE( H.At( 1 )->width(), Splitter->width() );
    QTRY_VERIFY( H.Grid( 1 )->isAncestorOf( QApplication::focusWidget() ) );
    QCOMPARE( H.State(), QStringLiteral( "단독 모드 · 오른쪽 패널" ) );
    QTest::mouseClick( H.Button( 1, "hc.solo.swap" ), Qt::LeftButton );
    QTRY_VERIFY( H.At( 0 )->isVisible() && !H.At( 1 )->isVisible() );

    // 저장하는 나눔 비율은 양쪽 보기의 것이다.
    const auto Saved = Main->CaptureWorkspace();
    QVERIFY( Saved.solo_.value( "active" ).toBool() );
    QTest::mouseClick( H.Button( 0, "hc.solo.both" ), Qt::LeftButton );
    QTRY_VERIFY( !Solo->Active() );
    QVERIFY( H.At( 0 )->isVisible() && H.At( 1 )->isVisible() );
    QCOMPARE( Splitter->Widths(), Before );
    Main->RestoreWorkspace( Saved );
    QTRY_VERIFY( Solo->Active() && !H.At( 1 )->isVisible() );
    QTRY_VERIFY( H.Model( 0 ) && !H.Model( 0 )->IsLoading() && H.Model( 0 )->rowCount() > 1 );
    QVERIFY( H.Focus( 0, "second.txt" ) );
    // Ctrl+Alt+F9 도 같은 일을 한다.
    H.Key( Qt::Key_F9, Qt::ControlModifier | Qt::AltModifier );
    QTRY_VERIFY( !Solo->Active() );
    QCOMPARE( Splitter->Widths(), Before );

    // 탭을 두 번 누르면 그 패널만 보인다. 설정에서 끌 수 있다.
    auto* Tabs = H.At( 1 )->findChild<fm::ui::PanelTabStrip*>( "hc.panelTabs" )->tabBar();
    emit Tabs->tabBarDoubleClicked( 0 );
    QTRY_VERIFY( Solo->Active() && H.At( 1 )->isVisible() && !H.At( 0 )->isVisible() );
    QCOMPARE( H.Active(), 1 );
    emit Tabs->tabBarDoubleClicked( 0 );
    QTRY_VERIFY( !Solo->Active() );
    auto General = hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject();
    auto Values = hc::defaults::Tabs();
    Values["doubleClick"] = "none";
    General["tabs"] = Values;
    QVERIFY( hc::settings::AppSettings().Put( hc::settings::Section::General, General ) );
    emit Tabs->tabBarDoubleClicked( 0 );
    QTest::qWait( 50 );
    QVERIFY( !Solo->Active() );

    // Esc 는 단독 모드를 끝내지 않는다.
    QVERIFY( H.Focus( 0, "first.txt" ) );
    H.Key( Qt::Key_F11 );
    QTRY_VERIFY( Solo->Active() );
    H.Key( Qt::Key_Escape );
    QTest::qWait( 50 );
    QVERIFY( Solo->Active() );
}

// 넓은 목록의 열. 저장해 둔 열 구성은 바뀌지 않는다.
inline void SoloColumnsUi( QMainUI* Main )
{
    SoloHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Grid = H.Grid( 0 );
    const auto Fields = []( const hc::columns::ColumnProfile& Profile ) {
        QStringList Result;
        for( const auto& Column : Profile.columns_ ) if( !Column.widths_[0].hidden_ ) Result << Column.fieldId_;
        return Result;
    };
    // 화면에 실제로 나온 열 제목.
    const auto Shown = [&] {
        QStringList Result;
        auto*       View = Grid->BaseView();
        QList<QPair<int, QString>> Order;
        for( int I = 0; I < View->getColumnCount(); ++I )
            if( auto* Column = View->getColumn( I ); Column->isVisible() ) Order << QPair( Column->visualIndex(), Column->caption() );
        std::sort( Order.begin(), Order.end() );
        for( const auto& Item : Order ) Result << Item.second;
        return Result;
    };
    const auto Status = [&] { return H.At( 0 )->findChild<QLabel*>( "lblStatus" )->text(); };
    const QStringList Wide{ "이름", "확장자", "크기", "수정 날짜", "만든 날짜", "속성" };
    const auto Room = H.Splitter()->width();
    // 1줄 목록과, 좁아서 2줄이 된 목록에서 넓힌다. 2줄이 모아 둔 열 순서가 넓은 목록에 남지 않아야 한다.
    for( const bool TwoLine : { false, true } )
    {
        H.Splitter()->SetWidths( TwoLine ? 440 : Room - 360, TwoLine ? Room - 440 : 360 );
        QTRY_COMPARE( Grid->IsTwoLine(), TwoLine );
        QTest::qWait( 50 );
        const auto Narrow = Shown();
        const auto Own = Fields( Grid->ColumnProfile() );
        H.Key( Qt::Key_F11 );
        QTRY_VERIFY( H.Solo()->Active() && Grid->IsWide() && !Grid->IsTwoLine() );
        QTRY_COMPARE( Shown(), Wide );
        QTRY_VERIFY2( Status().contains( QStringLiteral( "넓은 목록" ) ), qPrintable( Status() ) );
        QCOMPARE( Fields( Grid->ColumnProfile() ), Own );
        H.Capture( TwoLine ? "solo-columns-two" : "solo-columns" );
        H.Key( Qt::Key_F11 );
        QTRY_VERIFY( !H.Solo()->Active() && !Grid->IsWide() );
        QTRY_COMPARE( Shown(), Narrow );
        QTRY_VERIFY2( !Status().contains( QStringLiteral( "넓은 목록" ) ), qPrintable( Status() ) );
        QCOMPARE( Fields( Grid->ColumnProfile() ), Own );
    }
    H.Splitter()->SetWidths( Room - 360, 360 );
    QTRY_VERIFY( !Grid->IsTwoLine() );
    QTest::qWait( 50 );
    const auto Narrow = Shown();

    // '양쪽 보기와 같게'로 바꾸면 열을 그대로 둔다.
    auto General = hc::settings::AppSettings().Read( hc::settings::Section::General ).toObject();
    auto Values = hc::defaults::Solo();
    Values["columns"] = "same";
    General["solo"] = Values;
    QVERIFY( hc::settings::AppSettings().Put( hc::settings::Section::General, General ) );
    H.Key( Qt::Key_F11 );
    QTRY_VERIFY( H.Solo()->Active() );
    QCOMPARE( Shown(), Narrow );
}

// 단독 모드의 빠른 보기: 미리 보기가 창을 채우고, 키 입력은 목록에 남는다.
inline void SoloPreviewUi( QMainUI* Main )
{
    SoloHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Solo = H.Solo();
    // 양쪽 보기의 미리 보기에는 '전체 화면'만 있고, 목록 쪽 탭 줄에는 단추가 없다.
    QVERIFY( H.OpenPreview( 0, "first.txt" ) );
    QVERIFY( H.Ready( 1 ) );
    QTRY_VERIFY( H.Shown( 1, "hc.solo.fullscreen" ) );
    QVERIFY( !H.Shown( 1, "hc.solo.both" ) && !H.Shown( 1, "hc.solo.wide" ) && !H.Shown( 0, "hc.solo.wide" ) );
    QCOMPARE( H.State(), QStringLiteral( "양쪽 보기 · 왼쪽 패널 · 미리 보기 열림" ) );
    H.Capture( "both-preview" );

    H.Key( Qt::Key_F11 );
    QTRY_VERIFY( Solo->Active() );
    QCOMPARE( Solo->Current().shape_, CSoloMode::Shape::Preview );
    QCOMPARE( H.At( 1 )->width(), H.Splitter()->width() );
    QVERIFY( H.Shown( 1, "hc.solo.fullscreen" ) && H.Shown( 1, "hc.solo.both" ) );
    QTRY_VERIFY( H.Grid( 0 )->isAncestorOf( QApplication::focusWidget() ) );
    QTRY_COMPARE( Main->windowTitle(), QStringLiteral( "first.txt — HyperCommander" ) );
    QVERIFY( H.State().startsWith( QStringLiteral( "단독 모드 · 미리 보기 · ↑↓로 파일 넘기기" ) ) );
    QTRY_VERIFY( H.State().contains( QStringLiteral( " · Tab으로 문서 안으로 · " ) ) );
    QTest::qWait( 600 );
    H.Capture( "solo-preview" );

    // ↑↓ 와 이전/다음 단추는 목록의 커서를 옮긴다.
    const auto Name = [&] { return QString::fromStdString( H.Quick( 1 )->findChild<QtViewerSurface*>()->Snapshot().source_.name_ ); };
    H.Key( Qt::Key_Down );
    QTRY_COMPARE_WITH_TIMEOUT( Name(), QString( "second.txt" ), 10000 );
    auto* Next = H.Button( 1, "hc.preview.next" );
    QVERIFY( Next && Next->isVisible() && Next->isEnabled() );
    QTest::mouseClick( Next, Qt::LeftButton );
    QTRY_COMPARE_WITH_TIMEOUT( Name(), QString( "third.txt" ), 10000 );
    QCOMPARE( H.Current( 0 ), QString( "third.txt" ) );
    QCOMPARE( H.Quick( 1 )->findChild<QLabel*>( "hc.preview.position" )->text(), QString( "3 / 3" ) );

    // F11 로 전체 화면, Esc 로 들어오기 전 화면.
    QVERIFY( H.Ready( 1 ) );
    QTRY_VERIFY_WITH_TIMEOUT( Solo->Fullscreen().CanToggle(), 10000 );
    const auto Geometry = Main->geometry();
    H.Key( Qt::Key_F11 );
    QTRY_VERIFY( Solo->Fullscreen().Active() );
    QVERIFY( Main->isFullScreen() );
    QTRY_COMPARE( Main->geometry(), Main->screen()->geometry() );
    QVERIFY( !Main->menuWidget()->isVisible() );
    QCOMPARE( H.At( 1 )->width(), Main->width() );
    H.Capture( "fullscreen-text" );
    Solo->Fullscreen().Leave();
    QTRY_VERIFY( !Main->isFullScreen() );
    QTRY_COMPARE( Main->geometry(), Geometry );
    QVERIFY( Solo->Active() && Main->menuWidget()->isVisible() );
    QCOMPARE( Solo->Current().shape_, CSoloMode::Shape::Preview );

    // 전체 화면에서 Ctrl+Alt+F9 는 양쪽 보기로 바로 돌아간다.
    QVERIFY( Solo->Fullscreen().Enter() );
    Solo->PressKey( true );
    QTRY_VERIFY( !Main->isFullScreen() && !Solo->Active() );
    QVERIFY( H.At( 0 )->isVisible() && H.At( 1 )->isVisible() && H.Quick( 1 ) );

    // 닫으면 목록으로 돌아온다.
    QVERIFY( H.Focus( 0, "first.txt" ) );
    H.Key( Qt::Key_F11 );
    QTRY_COMPARE( Solo->Current().shape_, CSoloMode::Shape::Preview );
    H.Key( Qt::Key_Q, Qt::ControlModifier );
    QTRY_VERIFY_WITH_TIMEOUT( !H.Quick( 1 ), 5000 );
    QTRY_COMPARE( Solo->Current().shape_, CSoloMode::Shape::List );
    QVERIFY( H.At( 0 )->isVisible() && !H.At( 1 )->isVisible() );
    QTRY_VERIFY( H.Grid( 0 )->isAncestorOf( QApplication::focusWidget() ) );

    // Tab 으로 문서 안에 들어가면 기능 키 막대가 그 문서의 키로 바뀐다. 막대의 단추로도 나오고 닫는다.
    const auto Button = [&]( const char* Name ) {
        auto* Bar = Main->findChild<QWidget*>( "hc.functionBar" );
        auto* Found = Bar ? Bar->findChild<QAbstractButton*>( Name ) : nullptr;
        return Found && Found->isVisible() && Found->isEnabled() ? Found : nullptr;
    };
    const auto Where = [&] {
        wchar_t    Class[128]{};
        const auto Front = GetAncestor( GetForegroundWindow(), GA_ROOT );
        GetClassNameW( Front, Class, 128 );
        const auto* Focus = QApplication::focusWidget();
        return QString( "front=%1 own=%2 focus=%3 active=%4 state=%5" ).arg( QString::fromWCharArray( Class ) )
            .arg( Front == reinterpret_cast<HWND>( Main->winId() ) ).arg( Focus ? Focus->objectName() + '/' + Focus->metaObject()->className() : "-" )
            .arg( H.Active() ).arg( H.State() );
    };
    H.Key( Qt::Key_Q, Qt::ControlModifier );
    QTRY_VERIFY( H.Quick( 1 ) );
    QVERIFY( H.Ready( 1 ) );
    QTRY_COMPARE( Solo->Current().shape_, CSoloMode::Shape::Preview );
    QVERIFY( H.Run( "hc.panel.switch" ) );
    QTRY_VERIFY2_WITH_TIMEOUT( H.State().startsWith( QStringLiteral( "단독 모드 · 키 입력: 문서 안" ) ), qPrintable( H.State() ), 5000 );
    QTRY_VERIFY( Main->findChild<QAbstractButton*>( "hc.document.text.find" ) );
    H.Capture( "solo-preview-inside" );
    QTRY_VERIFY( Button( "hc.document.return" ) );
    // 파일 패널로 돌아가는 명령은 이 창이 맨 앞일 때만 키 입력을 옮긴다. 단추를 누르는 사람에게는 언제나 그렇다.
    Main->activateWindow();
    qInfo().noquote() << "before return:" << Where();
    Button( "hc.document.return" )->click();
    QTRY_VERIFY2( H.Grid( 0 )->isAncestorOf( QApplication::focusWidget() ), qPrintable( Where() ) );
    QTRY_VERIFY( !Main->findChild<QAbstractButton*>( "hc.document.text.find" ) );
    QCOMPARE( Solo->Current().shape_, CSoloMode::Shape::Preview );
    QVERIFY( H.Run( "hc.panel.switch" ) );
    QTRY_VERIFY2_WITH_TIMEOUT( Button( "hc.document.close" ), qPrintable( Where() ), 5000 );
    Button( "hc.document.close" )->click();
    QTRY_VERIFY_WITH_TIMEOUT( !H.Quick( 1 ), 5000 );
    QTRY_COMPARE( Solo->Current().shape_, CSoloMode::Shape::List );
}

// 단독 모드의 시스템 도구: 목록 + 상세 칸.
inline void SoloDetailUi( QMainUI* Main )
{
    SoloHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Solo = H.Solo();
    auto* Splitter = H.Splitter();
    auto* System = H.At( 0 )->ShowSystemView( 0 );
    QVERIFY( System );
    emit H.At( 0 )->sig_NotifyPanelActivated();
    H.At( 0 )->SetFocusView( H.At( 0 )->CurrentTabIndex() );
    QTRY_VERIFY_WITH_TIMEOUT( System->CurrentProcess().has_value(), 15000 );
    Solo->PressKey( true );
    QTRY_VERIFY( Solo->Active() && !H.At( 1 )->isVisible() );
    QTRY_VERIFY_WITH_TIMEOUT( System->VisibleRowCount() > 5, 15000 );
    // 옮겨 다닐 경로가 없는 도구에는 경로 줄이 없다. 탭과 단추에는 도구의 그림이 있다.
    const auto Shown = [&]( const char* Name ) { return H.At( 0 )->findChild<QWidget*>( Name )->isVisible(); };
    const auto TabIcon = [&] { return H.At( 0 )->findChild<fm::ui::PanelTabStrip*>( "hc.panelTabs" )->tabMenuIcon( H.At( 0 )->CurrentTabIndex() ); };
    QVERIFY( Shown( "hc.panelDrive" ) && !Shown( "hc.panelPath" ) );
    QCOMPARE( TabIcon(), QString( "chip" ) );
    QTest::qWait( 2500 );
    H.Capture( "solo-process" );
    QVERIFY( H.Run( "hc.viewer.quick" ) );
    QTRY_COMPARE_WITH_TIMEOUT( Solo->Current().shape_, CSoloMode::Shape::Detail, 5000 );
    QVERIFY( H.At( 0 )->isVisible() && H.At( 1 )->isVisible() );
    QCOMPARE( H.At( 1 )->width(), hc::defaults::SoloDetailWidth );
    // 상세 칸에는 탭 줄 대신 제목 옆 닫기가 있다.
    QVERIFY( !H.At( 1 )->findChild<fm::ui::PanelTabStrip*>( "hc.panelTabs" )->isVisible() );
    QTRY_VERIFY( H.At( 1 )->findChild<QWidget*>( "hc.detail.close" ) && H.At( 1 )->findChild<QWidget*>( "hc.detail.close" )->isVisible() );
    QTest::qWait( 1500 );
    H.Capture( "solo-process-detail" );

    // 손잡이로 너비를 바꾸고, 창 크기가 바뀌어도 상세 너비를 지킨다.
    const auto Drag = [&]( int Delta ) {
        auto* Handle = Splitter->Handles().value( 0 );
        const auto From = Handle->rect().center();
        // 손잡이는 끄는 동안 함께 움직인다. 처음 자리에서 잰다.
        const auto Start = Handle->mapToGlobal( From );
        QTest::mousePress( Handle, Qt::LeftButton, {}, From );
        for( int Step = 1; Step <= 4; ++Step )
        {
            const auto To = Start + QPoint( Delta * Step / 4, 0 );
            QMouseEvent Move( QEvent::MouseMove, QPointF( Handle->mapFromGlobal( To ) ), QPointF( To ), Qt::NoButton, Qt::LeftButton, {} );
            QApplication::sendEvent( Handle, &Move );
        }
        QTest::mouseRelease( Handle, Qt::LeftButton, {}, Handle->rect().center() );
    };
    const auto Full = Main->size();
    Drag( -120 );
    const int Wider = H.At( 1 )->width();
    // 좁은 화면에서는 목록의 최소 너비가 먼저 막는다.
    const int Room = Splitter->width() - Splitter->HandleWidth() - hc::defaults::SoloListMinimum;
    QCOMPARE( Wider, std::min( hc::defaults::SoloDetailWidth + 120, Room ) );
    if( Wider < Room ) Main->resize( Main->width() - std::min( 60, Room - Wider ), Main->height() );
    QTRY_COMPARE( H.At( 1 )->width(), Wider );
    Main->resize( Full );
    QTRY_COMPARE( H.At( 1 )->width(), Wider );
    // 상세는 384, 목록은 640보다 좁아지지 않는다.
    Drag( 600 );
    QCOMPARE( H.At( 1 )->width(), hc::defaults::SoloDetailMinimum );
    Drag( -1200 );
    QVERIFY( H.At( 0 )->width() >= hc::defaults::SoloListMinimum );
    // 두 번 누르면 기본 너비.
    QTest::mouseDClick( Splitter->Handles().value( 0 ), Qt::LeftButton );
    QTRY_COMPARE( H.At( 1 )->width(), hc::defaults::SoloDetailWidth );

    // Tab 은 숨은 패널의 파일 목록으로 바꾸고, 돌아오면 상세가 다시 열린다.
    H.At( 0 )->SetFocusView( H.At( 0 )->CurrentTabIndex() );
    QVERIFY( H.Run( "hc.panel.switch" ) );
    QTRY_VERIFY( H.At( 1 )->isVisible() && !H.At( 0 )->isVisible() && H.Grid( 1 ) );
    QVERIFY( H.Run( "hc.panel.switch" ) );
    QTRY_COMPARE_WITH_TIMEOUT( Solo->Current().shape_, CSoloMode::Shape::Detail, 5000 );
    QVERIFY( H.At( 0 )->isVisible() && H.At( 1 )->isVisible() );

    // ✕ 로 닫으면 목록만 남는다.
    const auto Close = [&] {
        auto* Row = H.At( 1 )->findChild<QWidget*>( "hc.detail.close" );
        auto* Button = Row && Row->isVisible() ? Row->findChild<QAbstractButton*>() : nullptr;
        if( Button ) Button->click();
        return Button != nullptr;
    };
    QTRY_VERIFY( Close() );
    QTRY_COMPARE( Solo->Current().shape_, CSoloMode::Shape::List );
    QVERIFY( H.At( 0 )->isVisible() && !H.At( 1 )->isVisible() );

    // 다른 시스템 도구도 같다. 상세 칸에는 목록의 상태 줄이 없고, 아래 단추는 글이 잘리지 않는다.
    const std::pair<const char*, std::function<QWidget*()>> Tools[]{
        { "service", [&]() -> QWidget* { return H.At( 0 )->ShowSystemView( 1 ); } },
        { "registry", [&]() -> QWidget* { return H.At( 0 )->ShowRegistryView(); } },
        { "environment", [&]() -> QWidget* { return H.At( 0 )->ShowEnvironmentView(); } },
    };
    {
        using namespace hc::environment;
        auto* Application = EnvironmentApplication::Shared();
        QTRY_VERIFY( Application->Session()->Ready() && !Application->Session()->Pending() );
        const auto User = EnvironmentLocation( Scope::User, Application->CallerSid() );
        for( const auto& Item : { Value{ L"Path", L"%USERPROFILE%\\AppData\\Local\\Microsoft\\WindowsApps;C:\\Windows\\system32;C:\\Windows;C:\\hc-no-such-folder\\bin", ValueType::ExpandString, Scope::User },
                                  Value{ L"PATHEXT", L".COM;.EXE;.BAT;.CMD;.VBS;.JS;.MSC", ValueType::String, Scope::User },
                                  Value{ L"TEMP", L"%USERPROFILE%\\AppData\\Local\\Temp", ValueType::ExpandString, Scope::User } } )
            QCOMPARE( Application->Backend()->Write( User, EncodeEnvironmentValue( Item ) ), quint32( 0 ) );
        Application->Refresh();
    }
    const QStringList Icons{ "service", "registry", "env" };
    int Tool = 0;
    for( const auto& [Name, Show] : Tools )
    {
        QVERIFY2( Show(), Name );
        QVERIFY2( !Shown( "hc.panelPath" ) && Shown( "hc.panelDrive" ) == !Tool, Name );
        QCOMPARE( TabIcon(), Icons[Tool++] );
        if( auto* Registry = H.At( 0 )->RegistryView() )
        {
            const QString Key = "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
            QVERIFY( Registry->Navigate( Key, QString( "HideFileExt" ) ) );
            QTRY_COMPARE( Registry->PathText(), Key );
            QTRY_VERIFY( Registry->VisibleRowCount() > 3 );
            // 키 트리도 그 키까지 따라간다.
            auto* Keys = Registry->findChild<Qtitan::TreeGrid*>( "hc.registry.keys" );
            QVERIFY( Keys );
            QTRY_VERIFY( [&] {
                const auto Row = Keys->view<Qtitan::GridTreeView>()->focusedRow();
                if( !Row.isValid() || Row.modelIndex( 0 ).data().toString() != "Advanced" ) return false;
                const auto Shown = Keys->hitInfoAll();
                return std::ranges::any_of( Shown, [&]( const auto& Hit ) {
                    return Hit.info() == Qtitan::GridHitInfo::Cell && Hit.row().rowIndex() == Row.rowIndex() && Keys->viewport()->rect().contains( Hit.rect().center() );
                } );
            }() );
        }
        emit H.At( 0 )->sig_NotifyPanelActivated();
        H.At( 0 )->SetFocusView( H.At( 0 )->CurrentTabIndex() );
        QTRY_VERIFY( H.View( 0 ) && H.View( 0 )->isAncestorOf( QApplication::focusWidget() ) );
        QTest::qWait( 1200 );
        if( !H.At( 0 )->RegistryView() ) QTest::keyClick( QApplication::focusWidget(), Qt::Key_Down );
        H.Capture( QString( "solo-%1" ).arg( Name ) );
        QVERIFY2( H.Run( "hc.viewer.quick" ), Name );
        QTRY_COMPARE_WITH_TIMEOUT( Solo->Current().shape_, CSoloMode::Shape::Detail, 5000 );
        QCOMPARE( H.At( 1 )->width(), hc::defaults::SoloDetailWidth );
        QVERIFY( !H.At( 1 )->findChild<QWidget*>( "hc.panelStatus" )->isVisible() );
        for( const auto* Button : H.View( 1 )->findChildren<QPushButton*>() )
            if( Button->isVisible() && !Button->text().isEmpty() ) QVERIFY2( Button->width() >= Button->sizeHint().width(), qPrintable( Name + QString( ": " ) + Button->text() ) );
        QTest::qWait( 600 );
        H.Capture( QString( "solo-%1-detail" ).arg( Name ) );
        QTRY_VERIFY( Close() );
        QTRY_COMPARE( Solo->Current().shape_, CSoloMode::Shape::List );
    }

    // 태그 상세도 상세 칸이다. 저장 상태는 칸 아래쪽에 있고, 온라인 자료의 출처를 알릴 때만 상태 줄이 나온다.
    QTemporaryDir Album;
    QVERIFY( Album.isValid() );
    const QStringList Songs{ "새벽길", "강가에서", "비 갠 오후", "오래된 다리", "창문 너머", "겨울 정류장", "돌아오는 길", "등불", "긴 산책" };
    const auto SongFile = [&]( int Index ) { return QString( "%1 %2.wav" ).arg( Index + 1, 2, 10, QChar( '0' ) ).arg( Songs[Index] ); };
    {
        QByteArray  Wave;
        QDataStream Out( &Wave, QIODevice::WriteOnly );
        Out.setByteOrder( QDataStream::LittleEndian );
        const quint32 Rate = 8000, Bytes = Rate * 2;
        Out.writeRawData( "RIFF", 4 ); Out << quint32( 36 + Bytes ); Out.writeRawData( "WAVEfmt ", 8 );
        Out << quint32( 16 ) << quint16( 1 ) << quint16( 1 ) << Rate << quint32( Rate * 2 ) << quint16( 2 ) << quint16( 16 );
        Out.writeRawData( "data", 4 ); Out << Bytes;
        Wave.append( QByteArray( Bytes, '\0' ) );
        for( int Index = 0; Index < Songs.size(); ++Index ) QVERIFY( H.Put( Album.filePath( SongFile( Index ) ), Wave ) );
    }
    H.At( 0 )->HideSystemView();
    H.At( 0 )->ChangeCurrentPath( QDir::toNativeSeparators( Album.path() ), {} );
    QTRY_VERIFY_WITH_TIMEOUT( H.Model( 0 ) && !H.Model( 0 )->IsLoading() && H.Model( 0 )->rowCount() >= Songs.size(), 10000 );
    auto& Settings = hc::settings::AppSettings();
    auto  General = Settings.Read( hc::settings::Section::General ).toObject();
    auto Tags = hc::defaults::TagSettings();
    Tags["enabled"] = true;
    General["tags"] = Tags;
    QVERIFY( Settings.Put( hc::settings::Section::General, General ) );
    auto* Editor = H.At( 0 )->ShowTagView();
    QVERIFY( Editor );
    using hc::tag::FieldText;
    auto* Model = Editor->Model();
    const auto Song = [&]( int Index ) {
        for( int Row = 0; Row < Model->rowCount(); ++Row ) if( Model->Row( Row ).name_ == SongFile( Index ) ) return Row;
        return -1;
    };
    QTRY_VERIFY_WITH_TIMEOUT( Song( 7 ) >= 0, 10000 );
    // 파일은 두고 화면에 보일 값만 넣는다.
    QImage Cover( 1200, 1200, QImage::Format_RGB32 );
    Cover.fill( QColor( "#5C8069" ) );
    QByteArray Png;
    {
        QBuffer Buffer( &Png );
        QVERIFY( Buffer.open( QIODevice::WriteOnly ) && Cover.save( &Buffer, "png" ) );
    }
    const auto Hash = QCryptographicHash::hash( Png, QCryptographicHash::Sha256 );
    const auto Fill = [&] {
        for( int Index = 0; Index < Songs.size(); ++Index )
        {
            auto& Row = Model->Row( Song( Index ) );
            Row.original_.state_ = hc::meta::ReadState::Hit;
            auto& Fields = Row.original_.fields_;
            Fields["tag.title"] = { { Songs[Index] } };
            Fields["tag.artist"] = Fields["tag.albumArtist"] = { { QString( "푸른 언덕" ) } };
            Fields["tag.album"] = { { QString( "긴 산책" ) } };
            Fields["tag.track"] = { { qint64( Index + 1 ) } };
            Fields["tag.trackTotal"] = { { qint64( Songs.size() ) } };
            Fields["tag.disc"] = Fields["tag.discTotal"] = { { qint64( 1 ) } };
            Fields["tag.year"] = { { QString( "2024" ) } };
            if( Index < 7 ) Fields["tag.genre"] = { { QString( "포크" ) } };
            Fields["tag.replayGain.trackGain"] = { { -7.8 } };
            Fields["tag.artwork"] = { { hc::meta::BinaryRef{ "Front Cover", "image/png", Png.size(), Hash } } };
            Row.images_.insert( Hash, Png );
            Row.artworkLoaded_ = true;
            Model->Notify( Song( Index ) );
        }
    };
    Editor->Select( { Album.filePath( SongFile( 7 ) ) } );
    QTRY_COMPARE( Editor->Selected(), QList<int>{ Song( 7 ) } );
    if( !Editor->Detail() ) emit Editor->detailRequested( true );
    QTRY_VERIFY_WITH_TIMEOUT( H.At( 1 )->TagDetail(), 5000 );
    QTRY_VERIFY_WITH_TIMEOUT( Model->Row( Song( 7 ) ).detailed_, 20000 );
    Fill();
    Editor->RefreshForm();
    Editor->ShowArtwork();
    QTRY_COMPARE( Solo->Current().shape_, CSoloMode::Shape::Detail );
    QTRY_COMPARE( H.At( 1 )->width(), hc::defaults::SoloDetailWidth );
    QVERIFY( !H.At( 1 )->findChild<QWidget*>( "hc.panelStatus" )->isVisible() );
    auto* Detail = H.At( 1 )->TagDetail();
    auto* Pages = Detail->findChild<QStackedWidget*>( "tagDetailPages" );
    auto* Selector = Detail->findChild<fm::ui::SegmentedControl*>( "tagDetailTabs" );
    const auto Field = [&]( const char* Name ) { return Detail->findChild<QLineEdit*>( Name ); };
    QVERIFY( Pages && Selector && Pages->currentIndex() == 0 && !Selector->isVisible() );
    QTRY_VERIFY( Field( "tag.track" ) && Field( "tag.track" )->text() == "8 / 9" );
    QCOMPARE( Field( "tag.disc" )->text(), QString( "1 / 1" ) );
    QCOMPARE( Field( "tag.genre" )->placeholderText(), QStringLiteral( "비어 있음" ) );
    QVERIFY( Field( "tag.title" )->height() >= 32 );
    QVERIFY( Detail->findChild<QWidget*>( "tagCoverReplace" )->isVisible() && Detail->findChild<QWidget*>( "tagCoverRemove" )->isVisible() );
    QTest::qWait( 600 );
    H.Capture( "solo-tags-detail" );
    // 번호와 전체 수를 한 칸에서 고친다. 빗금 뒤를 지우면 전체 수도 지운다.
    const auto Pending = [&]( const char* Name ) -> QString {
        const auto& Changes = Model->Row( Song( 7 ) ).pending_;
        return Changes.contains( Name ) ? "=" + FieldText( Name, Changes.value( Name ) ) : QString( "-" );
    };
    const auto Type = [&]( const QString& Text ) {
        auto* Edit = Field( "tag.track" );
        Edit->setFocus();
        Edit->selectAll();
        QTest::keyClicks( Edit, Text );
    };
    Type( "3 / 12" );
    QCOMPARE( Pending( "tag.track" ), QString( "=3" ) );
    QCOMPARE( Pending( "tag.trackTotal" ), QString( "=12" ) );
    Type( "4" );
    QCOMPARE( Pending( "tag.track" ), QString( "=4" ) );
    QCOMPARE( Pending( "tag.trackTotal" ), QString( "=" ) );
    QVERIFY( Editor->Form() );
    QVERIFY( Detail->findChild<hc::tag::TagForm*>( "tagForm" )->CancelField() );
    QCOMPARE( Pending( "tag.track" ), QString( "-" ) );
    QCOMPARE( Pending( "tag.trackTotal" ), QString( "-" ) );
    QCOMPARE( Field( "tag.track" )->text(), QString( "8 / 9" ) );
    // 다른 쪽으로 가면 탭이 나와 돌아올 수 있다.
    emit Editor->tabRequested( 2, false );
    QTRY_VERIFY( Pages->currentIndex() == 2 && Selector->isVisible() );
    H.Capture( "solo-tags-detail-raw" );
    emit Editor->tabRequested( 0, false );
    QTRY_VERIFY( Pages->currentIndex() == 0 && !Selector->isVisible() );
    // 양쪽 보기로 돌아가면 탭과 작은 입력 칸도 돌아온다.
    Solo->PressKey( true );
    QTRY_VERIFY( !Solo->Active() );
    QTRY_VERIFY( Selector->isVisible() && Field( "tag.track" ) && Field( "tag.track" )->text() == "8" );
    QVERIFY( H.At( 1 )->findChild<QWidget*>( "hc.panelStatus" )->isVisible() );
    H.Capture( "both-tags-detail" );
    H.At( 0 )->SetFocusView( H.At( 0 )->CurrentTabIndex() );
    Solo->PressKey( true );
    QTRY_COMPARE( Solo->Current().shape_, CSoloMode::Shape::Detail );
    QTRY_VERIFY( !Selector->isVisible() );
    H.At( 1 )->findChild<QAbstractButton*>( "tagDetailClose" )->click();
    QTRY_COMPARE( Solo->Current().shape_, CSoloMode::Shape::List );
}

// 숨은 패널 단추에 파일을 놓으면 그 폴더로 복사하고, 머물면 그 패널이 열린다.
inline void SoloHiddenPanelUi( QMainUI* Main )
{
    SoloHarness H( Main );
    QVERIFY( H.Prepare() );
    H.Key( Qt::Key_F11 );
    QTRY_VERIFY( H.Solo()->Active() );
    auto* Swap = H.Button( 0, "hc.solo.swap" );
    QVERIFY( Swap && Swap->isVisible() );
    QMimeData Mime;
    Mime.setUrls( { QUrl::fromLocalFile( H.left_.filePath( "first.txt" ) ) } );
    const auto At = Swap->rect().center();
    QDragEnterEvent Enter( At, Qt::CopyAction, &Mime, Qt::LeftButton, Qt::NoModifier );
    QApplication::sendEvent( Swap, &Enter );
    QVERIFY( Enter.isAccepted() );
    H.Capture( "solo-drop" );
    // 머물면 숨은 패널이 열린다.
    QTRY_VERIFY_WITH_TIMEOUT( H.At( 1 )->isVisible() && !H.At( 0 )->isVisible(), 5000 );
    QDragLeaveEvent Leave;
    QApplication::sendEvent( Swap, &Leave );

    // 다른 폴더의 파일 위치를 숨은 패널에서 열면 그 패널로 바뀐다.
    QVERIFY( H.Focus( 1, "r-first.txt" ) );
    QVERIFY( H.Solo()->IsHidden( H.At( 0 ) ) );
    H.At( 0 )->RevealFile( QDir::toNativeSeparators( H.left_.filePath( "third.txt" ) ) );
    QTRY_VERIFY( H.At( 0 )->isVisible() && !H.At( 1 )->isVisible() );
    QTRY_COMPARE( H.Current( 0 ), QString( "third.txt" ) );
}

// 두 패널의 자리 바꾸기.
inline void SwapPanelsUi( QMainUI* Main )
{
    SoloHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Splitter = H.Splitter();
    Splitter->SetWidths( 480, Splitter->width() - 480 );
    const auto  Sizes = Splitter->Widths();
    auto* const Left = H.At( 0 );
    auto* const Right = H.At( 1 );
    auto* const LeftGrid = H.Grid( 0 );
    const auto  LeftFolder = Left->CurrentPath(), RightFolder = Right->CurrentPath();
    QVERIFY( H.Focus( 0, "second.txt" ) );
    const auto Check = [&]( bool Swapped ) {
        QCOMPARE( H.At( 0 ), Swapped ? Right : Left );
        QCOMPARE( H.At( 1 ), Swapped ? Left : Right );
        QCOMPARE( Main->Panels()->IndexOf( Swapped ? Right : Left ), 0 );
        QCOMPARE( Splitter->Widths(), Swapped ? QList<int>( { Sizes[1], Sizes[0] } ) : Sizes );
        QVERIFY( Left->x() < Right->x() == !Swapped );
        // 목록은 다시 읽지 않는다: 같은 화면, 같은 폴더, 같은 커서.
        QCOMPARE( Left->GetFocusView( 0 ), static_cast<CViewT*>( LeftGrid ) );
        QCOMPARE( Left->CurrentPath(), LeftFolder );
        QCOMPARE( Right->CurrentPath(), RightFolder );
        QCOMPARE( H.Active(), Swapped ? 1 : 0 );
        QCOMPARE( H.Current( Swapped ? 1 : 0 ), QString( "second.txt" ) );
        QVERIFY( LeftGrid->isAncestorOf( QApplication::focusWidget() ) );
    };
    H.Key( Qt::Key_Slash, Qt::ControlModifier | Qt::AltModifier );
    QTRY_COMPARE( H.At( 0 ), Right );
    Check( true );
    H.Capture( "swapped" );
    // 저장한 작업공간도 바뀐 자리를 따른다.
    const auto State = Main->CaptureWorkspace();
    QCOMPARE( State.activePane_, 1 );
    QVERIFY( QString::fromStdString( State.left_.tabs_.value( State.left_.active_ ).location_.root_ ).contains( QDir::toNativeSeparators( H.Folder( 1 ) ).section( '\\', -1 ) ) );
    // Tab 은 여전히 반대 패널로 간다.
    H.Key( Qt::Key_Tab );
    QTRY_COMPARE( H.Active(), 0 );
    H.Key( Qt::Key_Tab );
    QTRY_COMPARE( H.Active(), 1 );
    // 바꾼 뒤의 단독 모드는 지금 자리를 기준으로 보인다.
    H.Key( Qt::Key_F11 );
    QTRY_VERIFY( H.Solo()->Active() );
    QVERIFY( Left->isVisible() && !Right->isVisible() );
    QCOMPARE( H.State(), QStringLiteral( "단독 모드 · 오른쪽 패널" ) );
    // 단독 모드에서는 자리를 바꾸지 않는다.
    QVERIFY( !Main->SwapPanels() );
    H.Key( Qt::Key_F11 );
    QTRY_VERIFY( !H.Solo()->Active() );
    Check( true );
    QVERIFY( H.Run( "hc.panel.swapPosition" ) );
    Check( false );

    // 미리 보기도 짝과 함께 옮긴다.
    QVERIFY( H.OpenPreview( 0, "first.txt" ) );
    QVERIFY( H.Ready( 1 ) );
    QPointer<CQuickView> Quick = H.Quick( 1 );
    QVERIFY( Main->SwapPanels() );
    QVERIFY( Quick && H.Quick( 0 ) == Quick );
    QVERIFY( H.Focus( 1, "second.txt" ) );
    QTRY_VERIFY_WITH_TIMEOUT( Quick && Quick->findChild<QtViewerSurface*>()->Snapshot().source_.name_ == "second.txt", 10000 );
    H.Capture( "swapped-preview" );
    H.Key( Qt::Key_Q, Qt::ControlModifier );
    QTRY_VERIFY_WITH_TIMEOUT( Quick.isNull(), 5000 );
    QVERIFY( Main->SwapPanels() );
}

// 형식마다 전체 화면으로 들어갔다 나온다. 배율 · 쪽 · 고친 내용은 문서가 들고 있어 다시 열지 않는다.
// MakeComic 은 그 폴더에 만화 압축 파일을 만들고 이름을 돌려준다.
inline void SoloFullscreenUi( QMainUI* Main, const std::function<QString( const QString& )>& MakeComic )
{
    SoloHarness H( Main );
    QVERIFY( H.Prepare() );
    const auto Comic = MakeComic( H.left_.path() );
    QVERIFY( !Comic.isEmpty() );
    const auto Image = []( const QString& Path, QSize Size, QColor Color ) {
        QImage Picture( Size, QImage::Format_RGB32 );
        Picture.fill( Color );
        QPainter( &Picture ).drawEllipse( Picture.rect().adjusted( 20, 20, -20, -20 ) );
        return Picture.save( Path );
    };
    QVERIFY( Image( H.left_.filePath( "a1.png" ), { 800, 500 }, Qt::darkCyan ) );
    QVERIFY( Image( H.left_.filePath( "a2.png" ), { 640, 640 }, Qt::darkGreen ) );
    QVERIFY( H.Put( H.left_.filePath( "guide.md" ), "# Synthetic\n\n## Part one\n\ntext\n\n## Part two\n\ntext\n" ) );
    QVERIFY( H.Put( H.left_.filePath( "notes.rst" ), "Synthetic\n=========\n\nPart one\n--------\n\n- text\n- text\n\nPart two\n--------\n\ntext\n" ) );
    {
        QPdfWriter Writer( H.left_.filePath( "paper.pdf" ) );
        QPainter   Painter( &Writer );
        for( int Page = 1; Page <= 3; ++Page )
        {
            Painter.drawText( 200, 400, QString( "synthetic page %1" ).arg( Page ) );
            if( Page < 3 ) Writer.newPage();
        }
    }
    H.At( 0 )->ChangeCurrentPath( QDir::toNativeSeparators( H.left_.path() ), {} );
    QTRY_VERIFY( !H.Model( 0 )->IsLoading() && H.Model( 0 )->rowCount() >= 8 );
    QTest::qWait( 100 );
    auto* Solo = H.Solo();
    auto& Full = Solo->Fullscreen();
    const auto Chrome = [&] { return Main->menuWidget()->isVisible(); };
    const bool Web = QFileInfo::exists( QCoreApplication::applicationDirPath() + "/Qt6WebEngineCore.dll" );
    if( Web )
    {
        const auto Book = hc::document::epub::CreateBook( { "Synthetic book", {}, "en", "Synthetic chapter" } );
        QVERIFY2( Book.error_.isEmpty(), qPrintable( Book.error_ ) );
        QVERIFY( H.Put( H.left_.filePath( "book.epub" ), Book.bytes_ ) );
        QTRY_VERIFY_WITH_TIMEOUT( H.Model( 0 )->rowCount() >= 9, 10000 );
    }
    for( const QString Name : { "a1.png", "guide.md", "notes.rst", "paper.pdf", "first.txt", "book.epub" } )
    {
        // EPUB 은 고정된 실행 환경을 함께 넣은 묶음에서만 열린다.
        if( Name.endsWith( ".epub" ) && ( !Web || qEnvironmentVariable( "HC_UI_EPUB" ) != "1" ) ) continue;
        if( !Web && ( Name.endsWith( ".md" ) || Name.endsWith( ".rst" ) ) )
        {
            // 웹 엔진을 뺀 시험 묶음에서는 Markdown 과 reST 를 그릴 수 없다. 뷰어가 스스로 전체 화면을 끝내고, 키는 그 뒤에도 그대로다.
            QVERIFY( H.OpenPreview( 0, Name ) && H.Ready( 1 ) );
            QTRY_VERIFY_WITH_TIMEOUT( Full.CanToggle(), 20000 );
            QVERIFY( H.Run( "hc.viewer.fullscreen" ) );
            QTRY_VERIFY_WITH_TIMEOUT( !Full.Active() && !Main->isFullScreen() && Chrome(), 20000 );
            QTest::qWait( 1500 );
            QVERIFY2( !Full.Active() && !Solo->Active(), qPrintable( H.State() ) );
            QVERIFY( H.Focus( 0, Name ) );
            H.Key( Qt::Key_F9, Qt::ControlModifier | Qt::AltModifier );
            QTRY_VERIFY2( Solo->Active(), qPrintable( H.State() ) );
            H.Key( Qt::Key_F9, Qt::ControlModifier | Qt::AltModifier );
            QTRY_VERIFY2( !Solo->Active(), qPrintable( H.State() ) );
            H.Key( Qt::Key_Q, Qt::ControlModifier );
            QTRY_VERIFY_WITH_TIMEOUT( !H.Quick( 1 ), 5000 );
            continue;
        }
        QVERIFY2( H.OpenPreview( 0, Name ), qPrintable( Name ) );
        QVERIFY2( H.Ready( 1 ), qPrintable( Name ) );
        QTRY_VERIFY2_WITH_TIMEOUT( Full.CanToggle(), qPrintable( Name ), 20000 );
        if( Name.endsWith( ".epub" ) )
            QTRY_VERIFY2_WITH_TIMEOUT( H.Quick( 1 )->findChild<QtPluginViewerSurface*>()->Details().documentState_["documents"].toArray().first()
                .toObject()["view"].toObject()["ready"].toBool(), qPrintable( Name ), 60000 );
        // 바깥 도구 줄이 같은 일을 하므로 표면의 도구 줄과 상태 글은 접혀 있다.
        QVERIFY( !H.Quick( 1 )->findChild<QWidget*>( "hc.viewer.toolbar" )->isVisible() );
        QTRY_VERIFY( !H.Quick( 1 )->findChild<QWidget*>( "hc.viewer.status" )->isVisible() );
        QVERIFY( H.Quick( 1 )->OptionsMenu() );
        Solo->PressKey( true );
        QTRY_VERIFY( Solo->Active() );
        if( qEnvironmentVariableIsSet( "HC_UI_ARTIFACT_DIR" ) ) QTest::qWait( Web ? 2500 : 600 );
        H.Capture( "solo-" + QFileInfo( Name ).suffix() );
        if( Name.endsWith( ".md" ) || Name.endsWith( ".rst" ) )
        {
            // 나란히 보기의 도구 줄과 옆에 붙은 개요를 남긴다. 단추는 다른 프로세스의 창에 있어 자리를 눌러 바꾼다.
            QVERIFY( H.Click( H.Quick( 1 )->mapToGlobal( QPoint( 170, 84 ) ) ) );
            // 미리 보기에 처음 들어가는 클릭도 단추를 누른 것이다.
            const auto Mode = [&] {
                const auto Documents = H.Quick( 1 )->findChild<QtPluginViewerSurface*>()->Details().documentState_["documents"].toArray();
                const auto View = Documents.isEmpty() ? QJsonObject{} : Documents[0].toObject()["view"].toObject();
                return View[Name.endsWith( ".md" ) ? "markdown" : "rst"].toObject()["mode"].toString();
            };
            QTRY_COMPARE_WITH_TIMEOUT( Mode(), QString( "split" ), 5000 );
            if( qEnvironmentVariableIsSet( "HC_UI_ARTIFACT_DIR" ) ) QTest::qWait( Web ? 2000 : 600 );
            H.Capture( "solo-split-" + QFileInfo( Name ).suffix() );
        }
        if( Name.endsWith( ".pdf" ) && qEnvironmentVariableIsSet( "HC_UI_ARTIFACT_DIR" ) )
        {
            // 찾기 칸을 누르면 글자가 그 칸으로 들어간다.
            QVERIFY( H.Click( H.Quick( 1 )->mapToGlobal( QPoint( 400, 84 ) ) ) );
            QTest::qWait( 600 );
            INPUT Typed[2]{};
            Typed[0].type = Typed[1].type = INPUT_KEYBOARD;
            Typed[0].ki.wVk = Typed[1].ki.wVk = '7';
            Typed[1].ki.dwFlags = KEYEVENTF_KEYUP;
            QCOMPARE( SendInput( 2, Typed, sizeof( INPUT ) ), 2u );
            QTest::qWait( 600 );
            H.Capture( "solo-find-pdf" );
        }
        Solo->PressKey( true );
        QTRY_VERIFY( !Solo->Active() );
        H.Capture( "both-" + QFileInfo( Name ).suffix() );
        const auto Geometry = Main->geometry();
        QVERIFY( H.Run( "hc.viewer.fullscreen" ) );
        QTRY_VERIFY2( Full.Active() && Main->isFullScreen() && !Chrome(), qPrintable( Name ) );
        QTRY_COMPARE( H.Quick( 1 )->mapToGlobal( QPoint() ), Main->screen()->geometry().topLeft() );
        QCOMPARE( H.Quick( 1 )->size(), Main->screen()->geometry().size() );
        const auto Document = [&] {
            const auto Documents = H.Quick( 1 )->findChild<QtPluginViewerSurface*>()->Details().documentState_;
            return Documents["hostFullscreen"].toBool();
        };
        QTRY_VERIFY2_WITH_TIMEOUT( Document(), qPrintable( Name ), 5000 );
        if( Web && !Name.endsWith( ".txt" ) ) QTest::qWait( 1200 );
        H.Capture( "fullscreen-" + QFileInfo( Name ).suffix() );
        // 그림은 어두운 바탕에, 쪽 문서는 밝은 바탕에 놓는다.
        const auto Screen = Main->screen()->geometry();
        const auto Edge = [&] { return H.Pixel( Screen.topLeft() + QPoint( 6, Screen.height() * 3 / 5 ) ); };
        if( Name.endsWith( ".png" ) ) QTRY_VERIFY2( Edge().lightness() < 48, qPrintable( Edge().name() ) );
        if( Name.endsWith( ".pdf" ) && qEnvironmentVariable( "HC_UI_SCHEME" ) == "light" ) QTRY_VERIFY2( Edge().lightness() > 160, qPrintable( Edge().name() ) );
        // 이 키는 전체 화면을 끝내기만 한다. 양쪽 보기에서 들어왔으니 양쪽 보기로 나온다.
        Solo->PressKey( false );
        QTRY_VERIFY2( !Full.Active() && !Main->isFullScreen() && Chrome(), qPrintable( Name ) );
        QTRY_COMPARE( Main->geometry(), Geometry );
        QVERIFY( !Solo->Active() && H.At( 0 )->isVisible() && H.At( 1 )->isVisible() );
        QTRY_VERIFY2_WITH_TIMEOUT( !Document(), qPrintable( Name ), 5000 );
        QVERIFY( H.Focus( 0, Name ) );
        H.Key( Qt::Key_Q, Qt::ControlModifier );
        QTRY_VERIFY2_WITH_TIMEOUT( !H.Quick( 1 ), qPrintable( Name ), 5000 );
    }
    // 만화도 같은 길로 들어간다. 쪽 넘기기는 미리 보기 안으로 들어가야 하므로 상태 줄이 그 키를 알린다.
    {
        QVERIFY( H.OpenPreview( 0, Comic ) && H.Ready( 1 ) );
        const auto Reading = [&] {
            const auto Tabs = H.Quick( 1 )->findChild<QtPluginViewerSurface*>()->Details().documentState_["documents"].toArray();
            return Tabs.isEmpty() ? QJsonObject{} : Tabs[0].toObject()["view"].toObject()["reading"].toObject();
        };
        QTRY_VERIFY_WITH_TIMEOUT( Reading()["pageCount"].toInt() == 5, 20000 );
        Solo->PressKey( true );
        QTRY_VERIFY( Solo->Active() );
        QTRY_VERIFY_WITH_TIMEOUT( H.State().contains( QStringLiteral( " · Tab을 누르면 쪽 넘기기 · " ) ), 5000 );
        H.Capture( "solo-comic" );
        QTRY_VERIFY_WITH_TIMEOUT( Full.CanToggle(), 20000 );
        QVERIFY( Full.Enter() );
        QTRY_VERIFY( Main->isFullScreen() );
        QTest::qWait( 300 );
        H.Capture( "fullscreen-comic" );
        QCOMPARE( Reading()["pageCount"].toInt(), 5 );
        const auto Screen = Main->screen()->geometry();
        const auto Edge = [&] { return H.Pixel( Screen.topLeft() + QPoint( 6, Screen.height() * 3 / 5 ) ); };
        QTRY_VERIFY2( Edge().lightness() < 48, qPrintable( Edge().name() ) );
        // 전체 화면에서 보기 방식을 웹툰으로 바꾸면 막대도 웹툰의 것으로 바뀐다.
        const auto Mode = [&]( int Value ) {
            auto* Surface = H.Quick( 1 )->findChild<QtPluginViewerSurface*>();
            const auto Id = Surface->Details().documentState_["documents"].toArray()[0].toObject()["documentId"].toString();
            return Surface->SendDocument( { { "action", "reading.mode" }, { "mode", Value }, { "documentId", Id } } ).HasValue();
        };
        QVERIFY( Mode( 2 ) );
        QTRY_VERIFY_WITH_TIMEOUT( Reading()["mode"].toInt() == 2, 10000 );
        QTest::qWait( 800 );
        H.Capture( "fullscreen-webtoon" );
        QTRY_VERIFY2( Edge().lightness() < 48, qPrintable( Edge().name() ) );
        QVERIFY( Main->isFullScreen() );
        QVERIFY( Mode( 1 ) );
        QTRY_VERIFY_WITH_TIMEOUT( Reading()["mode"].toInt() == 1, 10000 );
        Solo->PressKey( true );
        QTRY_VERIFY( !Main->isFullScreen() && !Solo->Active() );
        QVERIFY( H.Focus( 0, Comic ) );
        H.Key( Qt::Key_Q, Qt::ControlModifier );
        QTRY_VERIFY_WITH_TIMEOUT( !H.Quick( 1 ), 5000 );
    }
    // 전체 화면에서 닫으면 목록으로 나온다.
    QVERIFY( H.OpenPreview( 0, "a1.png" ) && H.Ready( 1 ) );
    QTRY_VERIFY_WITH_TIMEOUT( Full.CanToggle(), 20000 );
    QVERIFY( Full.Enter() );
    QVERIFY( H.Run( "hc.viewer.quick" ) );
    QTRY_VERIFY_WITH_TIMEOUT( !H.Quick( 1 ) && !Main->isFullScreen(), 5000 );
    QTRY_VERIFY( H.Grid( 0 )->isAncestorOf( QApplication::focusWidget() ) );
}
}
