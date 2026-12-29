#pragma once
/// UIs
#include "multiPanelUi.hpp"
#include "HyperCommander/UIs/workspaceDrafts.hpp"
#include "HyperCommander/UIs/workspaceManager.hpp"
#include "HyperCommander/UIs/workspacePage.hpp"
#include "HyperCommander/UIs/workspaceUi.hpp"
/// 고유 라이브러리
#include "HyperCommander/UIs/Components/cmpEnvironmentDetailView.hpp"
#include "HyperCommander/UIs/Components/cmpEnvironmentView.hpp"
#include "HyperCommander/UIs/Components/cmpRegistryDetailView.hpp"
#include "HyperCommander/UIs/Components/documentPage.hpp"
#include "HyperCommander/UIs/Components/cmpRegistryView.hpp"
#include "HyperCommander/UIs/Components/terminalPage.hpp"
#include "UniqueLibs/comic/comicUi.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/registry/registryModels.hpp"
#include "UniqueLibs/system/environmentApplication.hpp"
#include "tests/registry/fakeRegistryBackend.hpp"
#include <fmwidgets/ContentDialog.h>
#include <fmwidgets/PanelStatusBar.h>
#include "commonLibs/system/registryAccess.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/qtViewerHost.hpp"
#include "UniqueLibs/terminal/terminalView.hpp"
#include "UniqueLibs/workspace/draftStore.hpp"
#include "UniqueLibs/workspace/sessionWriter.hpp"
#include "UniqueLibs/workspace/ui/workspaceBar.hpp"
#include "UniqueLibs/workspace/ui/workspaceConfirm.hpp"
#include "UniqueLibs/workspace/ui/workspaceSettingsPage.hpp"
#include "UniqueLibs/workspace/ui/workspaceSwitcher.hpp"
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDirIterator>
#include <QLockFile>
#include <QLoggingCategory>
#include <QProcess>
#include <psapi.h>
#include <atomic>
#include <thread>

namespace hc::tests
{
// 묻는 창에 답할 때 쓴다. 창이 뜨는 도중에 누르면 닫혔다가 마저 떠서 한 번 더 보인다. 같은 창을 두 번째 볼 때 준다.
inline QDialog* SettledDialog( QPointer<QDialog>& Before )
{
    auto* Dialog = qobject_cast<QDialog*>( QApplication::activeModalWidget() );
    return std::exchange( Before, Dialog ) == Dialog ? Dialog : nullptr;
}

// 워크스페이스를 더하고 오가는 시험. 끝나면 처음 하나만 남긴다.
class WorkspaceHarness : public PanelHarness
{
  public:
    explicit WorkspaceHarness( QMainUI* Main ) : PanelHarness( Main ), home_( Main->Workspaces()->Current()->Id() ) {}
    ~WorkspaceHarness()
    {
        if( leave_ ) return;
        Manager()->Switch( home_ );
        QStringList Ids;
        for( const auto* Page : Manager()->Pages() ) if( Page->Id() != home_ ) Ids.append( Page->Id() );
        for( const auto& Id : std::as_const( Ids ) ) Drop( Id );
    }
    static ui::UnsavedItems Unsaved( const CWorkspacePage* Page )
    {
        ui::UnsavedItems Result;
        if( Page->IsOpened() )
        {
            for( const auto* Panel : Page->Panels()->Shown() ) for( int Tab = 0; Tab < Panel->TabCount(); ++Tab ) Result += Panel->UnsavedOf( Tab );
            return Result;
        }
        for( const auto& Panel : Page->Capture().panels_ ) for( const auto& Tab : Panel.tabs_ ) Result += CmpPanel::UnsavedOf( Tab );
        return Result;
    }
    // 고친 문서까지 버리고 없앤다. 고쳤다고 적힌 것만 버린다고 답하므로, 고친 것이 없는 문서는 제품이 스스로 닫아야 한다.
    bool Drop( const QString& Id ) const
    {
        const auto* Page = Manager()->Find( Id );
        const auto Approved = Page ? Unsaved( Page ) : ui::UnsavedItems{};
        if( !Page || !Manager()->Remove( Id ) ) return false;
        return Manager()->Discard( Id, Approved ).isEmpty() && !Manager()->Find( Id );
    }
    // 아무도 답하지 않는 창이 오래 떠 있으면 화면을 찍고 실패로 끝낸다. 그냥 두면 시간이 다 될 때까지 아무것도 남지 않는다.
    void GuardDialogs( int Milliseconds = 15000 )
    {
        guard_.setInterval( 500 );
        QObject::connect( &guard_, &QTimer::timeout, main_, [this, Milliseconds] {
            auto* Dialog = QApplication::activeModalWidget();
            if( Dialog != stuck_ )
            {
                stuck_ = Dialog;
                since_.start();
            }
            if( !Dialog || since_.elapsed() < Milliseconds ) return;
            const auto Out = qEnvironmentVariable( "HC_UI_ARTIFACT_DIR" );
            const auto Name = QString( "%1 · %2 · %3" ).arg( Dialog->metaObject()->className(), Dialog->objectName(), Dialog->windowTitle() );
            if( !Out.isEmpty() ) main_->screen()->grabWindow().save( QDir( Out ).filePath( QString( "stuck-%1.png" ).arg( QTest::currentTestFunction() ) ) );
            QTest::qFail( qPrintable( "Nobody answered: " + Name ), __FILE__, __LINE__ );
            stuck_.clear();
            if( auto* Box = qobject_cast<QDialog*>( Dialog ) ) Box->done( QDialog::Rejected );
            else Dialog->close();
        } );
        guard_.start();
    }
    CWorkspaceManager* Manager() const { return main_->Workspaces(); }
    QString Current() const { return Manager()->Current()->Id(); }
    // 패널마다 폴더 하나를 연 새 워크스페이스. 만들기만 하고 가지는 않는다.
    QString Add( const QString& Name, PanelLayout::Preset Kind, const QStringList& Folders )
    {
        auto Value = CWorkspaceManager::Blank( Name, "folder", Kind );
        if( Value.panels_.size() != Folders.size() ) return {};
        for( int Index = 0; Index < Folders.size(); ++Index )
        {
            if( !QDir().mkpath( Path( Folders[Index] ) ) || !Put( Path( Folders[Index] ) + "/in-" + Folders[Index] + ".txt", "synthetic" ) ) return {};
            Value.panels_[Index].tabs_ = { Tab( Folders[Index] ) };
        }
        const auto* Page = Manager()->Add( Value );
        return Page ? Page->Id() : QString{};
    }
    bool Ready() const
    {
        for( auto* Panel : Set()->Panels() ) if( !Loaded( Panel ) ) return false;
        return true;
    }
    // 무엇이 열려 있는지. 목록을 기다리다 그만둔 까닭을 적는다.
    QString Where() const
    {
        QStringList Result;
        for( auto* Panel : Set()->Panels() )
        {
            const auto* Folder = Model( Index( Panel ) );
            Result.append( QString( "[%1/%2 %3 %4]" ).arg( Panel->CurrentTabIndex() ).arg( Panel->TabCount() ).arg( Panel->DescribeTab( Panel->CurrentTabIndex() ).title_,
                Folder ? QString( "%1줄%2" ).arg( Folder->rowCount() ).arg( Folder->IsLoading() ? " 읽는 중" : "" ) : "폴더 아님" ) );
        }
        return Manager()->Current()->Name() + ' ' + Result.join( ' ' );
    }
    QStringList Names( int Index ) const
    {
        QStringList Result;
        const auto* Folder = Model( Index );
        for( int Row = 0; Folder && Row < Folder->rowCount(); ++Row ) Result.append( Folder->GetName( Folder->index( Row, 0 ) ) );
        return Result;
    }

    const QString home_;

  private:
    QTimer            guard_;
    QPointer<QWidget> stuck_;
    QElapsedTimer     since_;
};

// 메뉴 줄: 자리가 모자라면 찾기 칸, 관리자 표시, 워크스페이스 단추 차례로 줄이고 그래도 모자랄 때만 메뉴가 » 로 들어간다.
inline void CheckMenuRow( QMainUI* Main, int Count )
{
    auto* Bar = Main->findChild<QMenuBar*>( "menubar" );
    auto* Row = Main->findChild<QWidget*>( "hc.menuRow" );
    auto* Find = Main->findChild<QWidget*>( "hc.mainFind" );
    auto* Admin = Main->findChild<QLabel*>( "hc.adminIndicator" );
    auto* Button = Main->findChild<ui::workspace::CWorkspaceButton*>( "hc.workspace.button" );
    auto* Jobs = Main->findChild<QPushButton*>( "hc.jobs.indicator" );
    auto* JobUi = TyStCommandMgr::GetInstance()->Bridge()->FileJobs();
    QVERIFY( Bar && Row && Find && Admin && Button && Jobs );
    QVERIFY( JobUi->IndicatorWidth( true ) < JobUi->IndicatorWidth( false ) );
    using Form = ui::workspace::CWorkspaceButton::Form;
    const auto Before = Main->size();
    const bool Elevated = Admin->isVisible();
    const auto Restore = qScopeGuard( [&] {
        Admin->setVisible( Elevated );
        Main->resize( Before );
        Main->setMaximumSize( QWIDGETSIZE_MAX, QWIDGETSIZE_MAX );
        QTest::qWait( 50 );
    } );
    // 화면보다 넓은 창도 만들 수 있게 한다.
    Main->setMaximumSize( 8000, 8000 );
    const auto Full = Admin->accessibleName(), Short = Admin->property( "hc.short" ).toString();
    QVERIFY( Admin->toolTip().contains( Full.first( 5 ) ) && !Short.isEmpty() && Short != Full );
    struct Look
    {
        bool menus_, short_, compact_, jobs_;
        int  find_;
        bool operator==( const Look& ) const = default;
    };
    const auto Now = [&] {
        const auto* More = Bar->findChild<QWidget*>( "qt_menubar_ext_button" );
        return Look{ !More || !More->isVisible(), Admin->text() == Short, Count > 1 && Button->width() == Button->WidthOf( Form::Compact ), Jobs->width() < JobUi->IndicatorWidth( false ), Find->width() };
    };
    // 글자가 잘리거나 다른 단추 밑으로 들어간 곳. 어떤 너비에서도 없어야 한다.
    const auto Measures = [&] {
        QStringList Result;
        for( auto* Any : QList<QWidget*>{ Row, Bar, Find->parentWidget(), Find, Button, Admin, Jobs } )
            Result.append( QString( "%1 [%2,%3 폭 %4 최소 %5 바람 %6 최대 %7%8]" ).arg( Any->objectName() ).arg( Any->x() ).arg( Any->y() ).arg( Any->width() )
                .arg( qMax( Any->minimumWidth(), Any->minimumSizeHint().width() ) ).arg( Any->sizeHint().width() ).arg( Any->maximumWidth() ).arg( Any->isVisible() ? "" : " 숨음" ) );
        return Result.join( ' ' );
    };
    const auto Squeezed = [&]() -> QString {
        const auto Place = [&]( const QWidget* Any ) { return QRect( Any->mapTo( Row, QPoint() ), Any->size() ); };
        auto Items = Find->parentWidget()->findChildren<QWidget*>( Qt::FindDirectChildrenOnly );
        Items.removeIf( []( const QWidget* Any ) { return !Any->isVisible(); } );
        Items.append( Bar );
        for( const auto* One : std::as_const( Items ) )
        {
            if( !Row->rect().contains( Place( One ) ) ) return One->objectName() + " 밖";
            for( const auto* Other : std::as_const( Items ) ) if( One != Other && Place( One ).intersects( Place( Other ) ) ) return One->objectName() + " / " + Other->objectName();
        }
        if( Admin->isVisible() && Admin->width() < Admin->fontMetrics().horizontalAdvance( Admin->text() ) ) return "관리자 글";
        if( Jobs->width() < JobUi->IndicatorWidth( Now().jobs_ ) ) return "파일 작업 글";
        if( Button->isVisible() && Button->width() < Button->WidthOf( Now().compact_ ? Form::Compact : Button->IsExpanded() ? Form::Whole : Form::Single ) - 5 ) return "워크스페이스 이름";
        return {};
    };
    const auto Go = [&]( int Width ) {
        Main->resize( Width, Before.height() );
        QCoreApplication::sendPostedEvents();
        QApplication::processEvents();
    };
    for( const bool Raised : { false, true } )
    {
        Admin->setVisible( Raised );
        const auto Name = QString( "%1개 · %2" ).arg( Count ).arg( Raised ? "관리자" : "일반" );
        for( const int Width : { 1100, 1440, 1920 } )
        {
            Go( Width );
            QCOMPARE( Main->width(), Width );
            const auto Seen = Now();
            const auto Where = QString( "%1 · 너비 %2: 메뉴 %3, 짧은 글 %4, 그림과 개수 %5, 짧은 작업 %6, 찾기 %7" ).arg( Name ).arg( Width ).arg( Seen.menus_ ).arg( Seen.short_ ).arg( Seen.compact_ ).arg( Seen.jobs_ ).arg( Seen.find_ );
            qInfo().noquote() << Where;
            const auto Out = qEnvironmentVariable( "HC_UI_ARTIFACT_DIR" );
            if( !Out.isEmpty() ) Row->grab().save( QDir( Out ).filePath( QString( "menu-row-%1-%2-%3-%4.png" ).arg( Main->devicePixelRatio() ).arg( Count ).arg( Raised ? "admin" : "user" ).arg( Width ) ) );
            if( Width >= 1440 ) QVERIFY2( Seen.menus_, qPrintable( Where ) );
            QCOMPARE( Jobs->icon().isNull(), !Seen.jobs_ );
            if( Width == 1920 ) QVERIFY2( !Seen.short_ && !Seen.compact_ && !Seen.jobs_, qPrintable( Where ) );
            if( !Seen.menus_ ) QVERIFY2( ( !Raised || Seen.short_ ) && ( Count == 1 || Seen.compact_ ) && Seen.jobs_ && Seen.find_ == Find->minimumWidth(), qPrintable( Where ) );
        }
        // 창을 끄는 동안 단계마다 한 번만 바뀌고, 넓힐 때 같은 너비에서 거꾸로 돌아온다.
        QList<Look> Down, Up;
        QList<int> Widths;
        for( int Width = 1920; Width >= 1100; Width -= 12 ) Widths.append( Width );
        for( const int Width : std::as_const( Widths ) )
        {
            Go( Width );
            Down.append( Now() );
            // 가만히 두면 더 바뀌지 않는다.
            QApplication::processEvents();
            QCOMPARE( Now(), Down.last() );
            QVERIFY2( Squeezed().isEmpty(), qPrintable( QString( "%1 · 너비 %2: %3" ).arg( Name ).arg( Main->width() ).arg( Squeezed() ) ) );
            // 파일 작업은 다른 것을 모두 줄인 뒤에 줄인다.
            if( Down.last().jobs_ ) QVERIFY2( ( !Raised || Down.last().short_ ) && ( Count == 1 || Down.last().compact_ ), qPrintable( Name ) );
        }
        for( int Index = int( Widths.size() ) - 1; Index >= 0; --Index ) { Go( Widths[Index] ); Up.prepend( Now() ); }
        QVERIFY2( Down == Up, qPrintable( Name ) );
        const auto Turns = [&]( auto Pick ) {
            int Result = 0;
            for( int Index = 1; Index < Down.size(); ++Index ) Result += Pick( Down[Index] ) != Pick( Down[Index - 1] );
            return Result;
        };
        QVERIFY( Turns( []( const Look& Value ) { return Value.menus_; } ) <= 1 );
        QCOMPARE( Turns( []( const Look& Value ) { return Value.short_; } ), 1 );
        QCOMPARE( Turns( []( const Look& Value ) { return Value.jobs_; } ), 1 );
        // 창을 가장 좁게 줄여도 겹치지 않는다.
        for( int Width = 1088; Width >= 480; Width -= 16 )
        {
            Go( Width );
            QVERIFY2( Squeezed().isEmpty(), qPrintable( QString( "%1 · 너비 %2: %3\n%4" ).arg( Name ).arg( Main->width() ).arg( Squeezed(), Measures() ) ) );
            // 찾기 칸은 다른 것을 모두 줄이고 메뉴도 거의 다 들어간 뒤에만 더 줄어든다.
            QVERIFY2( Find->width() >= ( Width >= 700 ? 120 : 40 ), qPrintable( QString::number( Width ) + '\n' + Measures() ) );
            if( Main->width() > Width || Width == 480 ) qInfo().noquote() << Name << "· 가장 좁은 창" << Main->width() << "· 찾기" << Find->width();
            if( Main->width() > Width ) break;
        }
        QCOMPARE( Turns( []( const Look& Value ) { return Value.compact_; } ), Count > 1 ? 1 : 0 );
    }
    if( Count == 1 ) return;
    // '모두 펼치기'는 넓은 창에서도 메뉴를 밀어내면 단추 하나로 돌아간다.
    Button->SetExpanded( true );
    const auto Fold = qScopeGuard( [&] { Button->SetExpanded( false ); } );
    for( const int Width : { 1920, 1700, 1610, 1500 } )
    {
        Go( Width );
        QVERIFY2( Now().menus_, qPrintable( QString::number( Width ) ) );
        if( Width == 1500 ) QVERIFY( !Button->IsExpanded() );
    }
}

// 시스템 상세를 연 채 다른 워크스페이스로 가도 Ctrl+Q 는 그곳의 미리 보기를 열고, 상세가 든 탭을 옮겨도 Ctrl+Q 로 닫힌다.
// 숨은 워크스페이스의 탭으로 부른 화면 명령은 지금 화면을 바꾸지 않는다.
inline void CheckDetails( QMainUI* Main, WorkspaceHarness& H )
{
    auto* Manager = H.Manager();
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    const auto Previous = H.Current();
    const auto System = H.Add( "System", PanelLayout::Preset::OneAndTwo, { "d-1", "d-2", "d-3" } );
    const auto Files = H.Add( "Files", PanelLayout::Preset::SideBySide, { "d-4", "d-5" } );
    QVERIFY( Manager->Switch( System ) && H.Ready() );
    auto *A = H.At( 0 ), *B = H.At( 1 ), *C = H.At( 2 );
    PanelHarness::Activate( B );
    PanelHarness::Activate( A );
    QVERIFY( A->ShowSystemView( 1 ) );
    QVERIFY( H.Run( "hc.viewer.quick" ) );
    const auto DetailOn = [&]( const CmpPanel* Panel ) {
        for( int Index = 0; Index < Panel->TabCount(); ++Index ) if( auto* Detail = qobject_cast<CSystemDetailView*>( Panel->GetFocusView( Index ) ) ) return Detail;
        return static_cast<CSystemDetailView*>( nullptr );
    };
    QTRY_VERIFY( DetailOn( B ) );
    const QPointer<CSystemDetailView> Detail = DetailOn( B );
    auto* Hidden = H.Set();

    QVERIFY( Manager->Switch( Files ) && H.Ready() );
    for( const bool Open : { true, false } )
    {
        QVERIFY( H.Focus( 0, "in-d-4.txt" ) );
        QTRY_VERIFY( Bridge->Action( "hc.viewer.quick" )->isEnabled() );
        QVERIFY( H.Run( "hc.viewer.quick" ) );
        QTRY_COMPARE( H.Set()->Quick().view_ != nullptr, Open );
        QVERIFY( Detail && DetailOn( B ) == Detail );
    }
    const auto Before = H.Shape();
    const auto OfC = C->TabIds();
    commands::CommandInvocation Stale;
    Stale.context_.tabId_ = C->TabIds().value( C->CurrentTabIndex() ).toStdString();
    Stale.context_.location_ = { storage::LocatorKind::Local, QDir::toNativeSeparators( H.Path( "d-3" ) ).toStdString() };
    Stale.permissions_.insert( "navigation" );
    for( const auto* Id : { "hc.tab.moveToLeft", "hc.tab.moveToRight" } )
    {
        Stale.id_ = Id;
        // 명령은 이벤트 루프에서 돈다. 바로 get() 으로 기다리면 끝나지 않는다.
        auto Rejected = Bridge->DispatchInvocation( Stale );
        QTRY_VERIFY( Rejected.wait_for( std::chrono::milliseconds( 0 ) ) == std::future_status::ready );
        QVERIFY2( !Rejected.get().HasValue(), Id );
    }
    QCOMPARE( H.Shape(), Before );
    QCOMPARE( C->TabIds(), OfC );
    QVERIFY( !H.Set()->Target( C ) );
    QVERIFY( Hidden->Target( C ) );

    QVERIFY( Manager->Switch( System ) );
    QVERIFY( Detail && DetailOn( B ) == Detail );
    QVERIFY( B->MoveTabTo( C, B->CurrentTabIndex() ) );
    QVERIFY( Detail && DetailOn( C ) == Detail );
    PanelHarness::Activate( A );
    QVERIFY( H.Run( "hc.viewer.quick" ) );
    QTRY_VERIFY( !Detail );
    for( auto* Panel : Hidden->Shown() ) QVERIFY( !DetailOn( Panel ) );
    QVERIFY( Manager->Switch( Previous ) );
    QVERIFY( H.Drop( System ) && H.Drop( Files ) );
}

inline void WorkspaceSwitchUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Manager = H.Manager();
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    auto* Button = Main->findChild<QWidget*>( "hc.workspace.button" );
    auto* Input = Main->findChild<QWidget*>( "hc.inputState" );
    QVERIFY( Button && Input );
    // 하나면 단추가 없고, 오갈 곳이 있는 명령도 쓸 수 없다.
    QCOMPARE( Manager->Count(), 1 );
    QVERIFY( !Button->isVisible() );
    QVERIFY( Input->isVisible() );
    CheckMenuRow( Main, 1 );
    if( QTest::currentTestFailed() ) return;
    for( const auto* Id : { "hc.workspace.next", "hc.workspace.previous", "hc.workspace.delete" } ) QVERIFY2( !Bridge->Workspaces()->CanInvoke( Id ), Id );

    QVERIFY( H.Focus( 0, "second.txt" ) );
    const auto Cursor = H.Grid( 0 )->CaptureFocus();
    const QPointer<QWidget> Focus = QApplication::focusWidget();
    const auto Natives = PanelHarness::NativesOf( H.Set()->Panels() );
    const auto Title = Main->windowTitle();
    auto *L = H.At( 0 ), *R = H.At( 1 );
    const auto Second = H.Add( "Second", PanelLayout::Preset::SideBySide, { "w-left", "w-right" } );
    QVERIFY( !Second.isEmpty() );
    QTRY_VERIFY( Button->isVisible() );
    QCOMPARE( H.Current(), H.home_ );
    QVERIFY( QApplication::focusWidget() == Focus );

    H.Run( "hc.workspace.next" );
    QCOMPARE( H.Current(), Second );
    QVERIFY( H.At( 0 ) != L && H.At( 1 ) != R );
    QVERIFY( H.At( 0 )->isVisible() && !L->isVisible() && !R->isVisible() );
    QVERIFY( H.Ready() );
    QVERIFY( Main->Panels() == Manager->Current()->Panels() );
    QTRY_VERIFY( H.At( 0 )->isAncestorOf( QApplication::focusWidget() ) );
    QTRY_VERIFY( Main->windowTitle() != Title );
    // 복사는 지금 워크스페이스의 대상 패널로 간다.
    QVERIFY( H.Focus( 0, "in-w-left.txt" ) );
    auto Ask = H.AskCopy();
    QVERIFY( Ask.shown_ );
    QCOMPARE( QDir( Ask.target_ ), QDir( H.Path( "w-right" ) ) );
    // 숨은 동안 바뀐 폴더는 돌아왔을 때 보인다. 복사는 가려져도 계속한다.
    QVERIFY( SoloHarness::Put( H.Folder( 0 ) + "/while-away.txt", "synthetic" ) );
    QVERIFY( QDir().mkpath( H.Path( "w-left/many" ) ) );
    for( int Index = 0; Index < 300; ++Index ) QVERIFY( SoloHarness::Put( H.Path( QString( "w-left/many/%1.bin" ).arg( Index ) ), QByteArray( 40000, 'x' ) ) );
    QTRY_VERIFY( H.Names( 0 ).contains( "many" ) );
    QVERIFY( H.Focus( 0, "many" ) );
    QVERIFY( H.AskCopy( true ).ready_ );
    H.Run( "hc.workspace.previous" );
    QCOMPARE( H.Current(), H.home_ );
    QVERIFY( H.At( 0 ) == L && L->isVisible() );
    QCOMPARE( PanelHarness::Moved( Natives ), QString{} );
    QTRY_VERIFY( QApplication::focusWidget() == Focus );
    QCOMPARE( H.Grid( 0 )->CaptureFocus(), Cursor );
    QTRY_COMPARE( Main->windowTitle(), Title );
    QTRY_VERIFY( H.Names( 0 ).contains( "while-away.txt" ) );
    QTRY_VERIFY_WITH_TIMEOUT( QDir( H.Path( "w-right/many" ) ).entryList( QDir::Files ).size() == 300, 30000 );
    QVERIFY( H.Focus( 0, "first.txt" ) );
    Ask = H.AskCopy();
    QVERIFY( Ask.shown_ );
    QCOMPARE( QDir( Ask.target_ ), QDir( H.Folder( 1 ) ) );
    // 숨은 쪽의 신호가 활성 패널이나 제목을 바꾸지 않는다.
    auto* Hidden = Manager->Find( Second )->Panels();
    emit Hidden->At( 1 )->sig_NotifyPanelActivated();
    QCOMPARE( Main->Panels()->Active(), L );
    QCOMPARE( Main->windowTitle(), Title );
    QVERIFY( H.Focus( 0, "first.txt" ) );
    emit Hidden->At( 1 )->sig_NotifyPanelActivated();
    Ask = H.AskCopy();
    QVERIFY( Ask.shown_ );
    QCOMPARE( QDir( Ask.target_ ), QDir( H.Folder( 1 ) ) );

    // 전환 시간. 한 번 연 화면을 오갈 때 사용자가 기다리는 시간이다.
    const auto Four = H.Add( "Four", PanelLayout::Preset::Four, { "f-1", "f-2", "f-3", "f-4" } );
    QVERIFY( !Four.isEmpty() );
    H.Run( "hc.workspace.go.3" );
    QCOMPARE( H.Current(), Four );
    QVERIFY( H.Ready() );
    QCOMPARE( H.Set()->Count(), 4 );
    // QTRY 는 이벤트를 한 번 돌릴 때마다 10 ms 넘게 자므로 앱처럼 이벤트 루프를 돌려 잰다. Slept 는 그 차이를 보이려고 함께 적는다.
    const auto Time = [&]( const QString& When, bool Slept ) {
        QList<qint64> Switch, Paint;
        for( int Index = 0; Index < 30; ++Index )
        {
            QEventLoop Loop;
            QTimer Poll;
            Poll.setTimerType( Qt::PreciseTimer );
            QElapsedTimer Limit;
            Limit.start();
            QObject::connect( &Poll, &QTimer::timeout, &Loop, [&] { if( Manager->LastPaint() > 0 || Limit.hasExpired( 5000 ) ) Loop.quit(); } );
            QVERIFY( Manager->Switch( Index % 2 ? Four : H.home_ ) );
            if( Slept ) QTRY_VERIFY( Manager->LastPaint() > 0 );
            else
            {
                Poll.start( 1 );
                Loop.exec();
            }
            QVERIFY( Manager->LastPaint() > 0 );
            Switch.append( Manager->LastSwitch() );
            Paint.append( Manager->LastPaint() );
        }
        std::ranges::sort( Switch );
        std::ranges::sort( Paint );
        qInfo().noquote() << QString( "%1%2: 전환 %3 / %4 ms(가운데 · 가장 긴 것), 첫 그리기까지 %5 / %6 ms, 배율 %7, 자기 창 %8개" ).arg( When, Slept ? " · QTRY" : "" )
            .arg( Switch[15] / 1000.0, 0, 'f', 1 ).arg( Switch.last() / 1000.0, 0, 'f', 1 ).arg( Paint[15] / 1000.0, 0, 'f', 1 ).arg( Paint.last() / 1000.0, 0, 'f', 1 ).arg( Main->devicePixelRatio() )
            .arg( std::ranges::count_if( Main->findChildren<QWidget*>(), []( const QWidget* Any ) { return Any->internalWinId() != 0; } ) );
        QVERIFY2( Slept || Paint[15] <= 100000, qPrintable( QString::number( Paint[15] ) ) );
    };
    for( const bool Slept : { false, true } )
    {
        Time( "너비를 바꾸기 전", Slept );
        if( QTest::currentTestFailed() ) return;
    }
    // 전환이 끝난 뒤 첫 그리기까지 무엇이 언제 오는지 한 번 적는다.
    {
        struct Steps : QObject
        {
            QWidget*      main_ = nullptr;
            QWidget*      tree_ = nullptr;
            QStringList   seen_;
            QElapsedTimer time_;
            int           paints_ = 0;
            // 첫 그리기와 다음 그리기 사이에 온 것. 무엇이 다시 그리게 하는지 가른다.
            QMap<QString, int> between_;
            QStringList        gaps_;
            bool eventFilter( QObject* Object, QEvent* Event ) override
            {
                const auto Type = Event->type();
                if( Type != QEvent::Paint )
                    ++between_[QString( "%1 %2" ).arg( QString::fromLatin1( QMetaEnum::fromType<QEvent::Type>().valueToKey( Type ) ), QString::fromLatin1( Object->metaObject()->className() ) )];
                else if( Object == main_ )
                {
                    QStringList Kinds;
                    for( auto At = between_.cbegin(); At != between_.cend(); ++At ) Kinds.append( QString( "%1×%2" ).arg( At.key() ).arg( At.value() ) );
                    gaps_.append( QString( "%1 ms 앞: %2" ).arg( time_.nsecsElapsed() / 1e6, 0, 'f', 1 ).arg( Kinds.join( ", " ).left( 1500 ) ) );
                    between_.clear();
                }
                const bool Tree = Object == tree_, Top = Object == main_, Window = Object == main_->windowHandle();
                if( Type == QEvent::Paint ) ++paints_;
                if( seen_.size() < 60 && ( ( ( Tree || Top ) && ( Type == QEvent::Paint || Type == QEvent::UpdateRequest || Type == QEvent::LayoutRequest ) )
                    || ( Window && ( Type == QEvent::Expose || Type == QEvent::UpdateRequest || Type == QEvent::Paint ) ) ) )
                    seen_.append( QString( "%1 %2 %3(그린 위젯 %4)" ).arg( time_.nsecsElapsed() / 1e6, 0, 'f', 1 ).arg( Tree ? "배치" : Top ? "창" : "창 핸들",
                        QString::fromLatin1( QMetaEnum::fromType<QEvent::Type>().valueToKey( Type ) ) ).arg( paints_ ) );
                return false;
            }
        } Steps;
        Steps.main_ = Main;
        QVERIFY( Manager->Switch( H.home_ ) );
        QTRY_VERIFY( Manager->LastPaint() > 0 );
        QTest::qWait( 300 );
        qApp->installEventFilter( &Steps );
        Steps.tree_ = Manager->Find( Four )->Tree();
        Steps.time_.start();
        QVERIFY( Manager->Switch( Four ) );
        Steps.seen_.append( QString( "%1 전환 끝" ).arg( Steps.time_.nsecsElapsed() / 1e6, 0, 'f', 1 ) );
        Steps.between_.clear();
        QEventLoop Loop;
        QTimer Poll;
        Poll.setTimerType( Qt::PreciseTimer );
        QObject::connect( &Poll, &QTimer::timeout, &Loop, [&] { if( Manager->LastPaint() > 0 || Steps.time_.hasExpired( 5000 ) ) Loop.quit(); } );
        Poll.start( 1 );
        Loop.exec();
        qApp->removeEventFilter( &Steps );
        qInfo().noquote() << QString( "전환 순서(ms): %1 · 잰 값 %2 · 배치에 자기 창 %3" ).arg( Steps.seen_.join( ", " ) ).arg( Manager->LastPaint() / 1000.0, 0, 'f', 1 ).arg( Steps.tree_->internalWinId() != 0 );
        for( const auto& Gap : std::as_const( Steps.gaps_ ) ) qInfo().noquote() << "  그리기" << Gap;
        QVERIFY( Manager->LastPaint() > 0 );
        // 한 번 더 바꾸며 첫 그리기 뒤에 무엇이 다시 그리게 하는지 Qt 의 기록으로 본다. 기록하는 시간이 들어 위의 값과 견주지 않는다.
        QVERIFY( Manager->Switch( H.home_ ) );
        QTRY_VERIFY( Manager->LastPaint() > 0 );
        QTest::qWait( 300 );
        static QStringList Again;
        static QtMessageHandler Next;
        Again.clear();
        QVERIFY( Manager->Switch( Four ) );
        QLoggingCategory::setFilterRules( "qt.widgets.painting.info=true" );
        Next = qInstallMessageHandler( []( QtMsgType Type, const QMessageLogContext& Context, const QString& Text ) {
            if( qstrcmp( Context.category, "qt.widgets.painting" ) ) { Next( Type, Context, Text ); return; }
            if( !Text.startsWith( "Drawing" ) && Again.size() < 60 ) Again.append( Text.left( 260 ) );
        } );
        QTest::qWait( 300 );
        qInstallMessageHandler( Next );
        QLoggingCategory::setFilterRules( {} );
        qInfo().noquote() << "전환 뒤 다시 그리게 한 것:\n  " + Again.join( "\n  " );
    }
    CheckMenuRow( Main, 3 );
    if( QTest::currentTestFailed() ) return;
    for( const bool Slept : { false, true } )
    {
        Time( "너비를 바꾼 뒤", Slept );
        if( QTest::currentTestFailed() ) return;
    }

    // 전환 화면은 바로 전에 쓰던 것을 골라 두므로 Enter 만 누르면 오간다. '지금' 카드에도 화면이 보인다.
    QCOMPARE( H.Current(), Four );
    auto* Now = const_cast<CWorkspacePage*>( Manager->Current() );
    Now->ClearPicture();
    QElapsedTimer Opening;
    Opening.start();
    H.Run( "hc.workspace.switcher" );
    const auto Opened = Opening.nsecsElapsed() / 1e6;
    QVERIFY( !Now->Picture().isNull() );
    qInfo().noquote() << QString( "전환 화면 여는 시간 %1 ms(지금 화면을 찍는 것 포함), 창 %2×%3" ).arg( Opened, 0, 'f', 1 ).arg( Main->width() ).arg( Main->height() );
    QVERIFY2( Opened <= 100, qPrintable( QString::number( Opened ) ) );
    H.Capture( "switcher-now" );
    auto* Switcher = Main->findChild<ui::workspace::CWorkspaceSwitcher*>( "hc.workspace.switcher" );
    QVERIFY( Switcher );
    QTRY_VERIFY( Switcher->isVisible() );
    QCOMPARE( Switcher->Selected(), H.home_ );
    QTRY_VERIFY( QApplication::focusWidget() && Switcher->isAncestorOf( QApplication::focusWidget() ) );
    QTest::keyClick( QApplication::focusWidget(), Qt::Key_Return );
    QTRY_COMPARE( H.Current(), H.home_ );
    QTRY_VERIFY( L->isAncestorOf( QApplication::focusWidget() ) );

    // 삭제하면 바로 전에 쓰던 곳으로 가고, 되돌리면 화면이 그대로 돌아온다.
    QVERIFY( Manager->Switch( Second ) );
    auto* Kept = H.At( 0 );
    H.Run( "hc.workspace.delete" );
    QCOMPARE( Manager->Count(), 2 );
    QCOMPARE( H.Current(), H.home_ );
    auto* Undo = Main->findChild<QPushButton*>( "hc.workspace.undo.button" );
    QVERIFY( Undo );
    QTRY_VERIFY( Undo->isVisible() );
    Undo->click();
    QCOMPARE( Manager->Count(), 3 );
    QVERIFY( Manager->Find( Second ) && Manager->Find( Second )->Panels()->At( 0 ) == Kept );
    QVERIFY( Manager->Switch( Second ) );
    H.Run( "hc.workspace.delete" );
    Bridge->Workspaces()->FinishUndo();
    QVERIFY( !Manager->Find( Second ) );
    QVERIFY( Manager->Switch( Four ) );
    H.Run( "hc.workspace.delete" );
    Bridge->Workspaces()->FinishUndo();
    QCOMPARE( Manager->Count(), 1 );
    QTRY_VERIFY( !Button->isVisible() );
    CheckDetails( Main, H );
}

// 끝내라고 할 때까지 도는 파일 작업.
class HeldJob final : public operations::IJobTask
{
  public:
    explicit HeldJob( std::shared_ptr<std::atomic_bool> Finish ) : finish_( std::move( Finish ) ) {}
    operations::JobStep Advance( operations::JobStepContext ) override
    {
        std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
        operations::JobStep Step{ *finish_ ? operations::JobState::Completed : operations::JobState::Running };
        Step.progress_ = operations::JobProgress{ 512, 1024, "sample.bin", 256, 512, 10 };
        return Step;
    }
    std::vector<storage::Error> Finalize( operations::JobState ) override { return {}; }

  private:
    std::shared_ptr<std::atomic_bool> finish_;
};

// 메인 창과 함께 떠 있는 창(진행 창, 작업 관리자, 알림)에서 누른 전환 단축키.
inline void WorkspaceDialogKeysUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    H.GuardDialogs();
    QVERIFY( H.Prepare() );
    const auto Second = H.Add( "둘째", PanelLayout::Preset::SideBySide, { "keys-a", "keys-b" } );
    const auto Third = H.Add( "셋째", PanelLayout::Preset::SideBySide, { "keys-c", "keys-d" } );
    QVERIFY( !Second.isEmpty() && !Third.isEmpty() );
    auto* Jobs = TyStCommandMgr::GetInstance()->Bridge()->FileJobs();
    auto* Progress = Main->findChild<QDialog*>( "hc.fileJobs" );
    auto* Manager = Main->findChild<QDialog*>( "hc.jobManager" );
    QVERIFY( Jobs && Progress && Manager );
    const auto Finish = std::make_shared<std::atomic_bool>( false );
    const auto Limit = Jobs->Scheduler().ConcurrencyLimit();
    const auto Cleanup = qScopeGuard( [&] {
        *Finish = true;
        QTest::qWait( 300 );
        Jobs->Scheduler().SetConcurrencyLimit( Limit );
        Progress->hide();
        Manager->hide();
    } );
    const auto Start = [&]( const char* Name ) {
        operations::PreparedJob Work;
        Work.request_.metadata_ = { "test", "D:/source/sample.bin", "E:/destination/sample.bin", {}, {}, operations::JobKind::Copy };
        Work.task_ = std::make_unique<HeldJob>( Finish );
        const auto Started = Jobs->Submit( std::move( Work ), Name );
        return Started.HasValue() ? Started.Value().id_ : std::string{};
    };
    const auto Job = [&]( const std::string& Id ) { return Jobs->Scheduler().Snapshot( Id ).Value(); };
    // 실제 키 입력과 같은 길로 보낸다. 창이 활성이고 그 안의 위젯이 포커스를 가져야 한다.
    const auto Press = [&]( QWidget* Window, Qt::Key Code ) {
        if( !QTest::qWaitFor( [&] { return QApplication::activeWindow() == Window && QApplication::focusWidget() && QApplication::focusWidget()->window() == Window; }, 5000 ) ) return false;
        QTest::keyClick( QApplication::focusWidget(), Code, Qt::ControlModifier | Qt::ShiftModifier );
        return true;
    };
    const auto Settled = [&]( const QString& Id ) {
        return QTest::qWaitFor( [&] {
            const auto* Focus = QApplication::focusWidget();
            return H.Current() == Id && QApplication::activeWindow() == Main && Focus && H.Set()->Active()->isAncestorOf( Focus );
        }, 5000 );
    };
    const auto State = [&] {
        const auto Name = []( const QWidget* Any ) { return Any ? QString( "%1(%2)" ).arg( Any->metaObject()->className(), Any->objectName() ) : QString( "없음" ); };
        return QString( "지금 %1, 활성 창 %2, 포커스 %3" ).arg( H.Manager()->Current()->Name(), Name( QApplication::activeWindow() ), Name( QApplication::focusWidget() ) );
    };

    // 진행 창: 패널을 누를 때처럼 창은 숨고 작업은 백그라운드로 이어진다.
    QVERIFY( H.Focus( 0, "second.txt" ) );
    const auto First = Start( "first" );
    QVERIFY( !First.empty() );
    QTRY_VERIFY( Progress->isVisible() && Job( First ).state_ == operations::JobState::Running );
    H.Capture( "keys-progress" );
    QVERIFY2( Press( Progress, Qt::Key_2 ), qPrintable( State() ) );
    QVERIFY2( Settled( Second ), qPrintable( State() ) );
    QVERIFY( !Progress->isVisible() );
    QCOMPARE( Job( First ).state_, operations::JobState::Running );
    QVERIFY( !Job( First ).foreground_ );
    H.Capture( "keys-switched" );

    // 돌아오면 떠날 때 고른 파일에 그대로 있다.
    QVERIFY2( Press( Main, Qt::Key_1 ), qPrintable( State() ) );
    QVERIFY2( Settled( H.home_ ), qPrintable( State() ) );
    QVERIFY( H.At( 0 )->isAncestorOf( QApplication::focusWidget() ) );
    QCOMPARE( H.SoloHarness::Current( 0 ), QString( "second.txt" ) );

    // 백그라운드에 자리가 없으면 진행 창은 남고, 묻거나 알리는 창 없이 전환만 한다.
    QVERIFY( Jobs->Scheduler().SetConcurrencyLimit( 1 ).HasValue() );
    const auto Held = Start( "held" );
    QVERIFY( !Held.empty() );
    QTRY_VERIFY( Progress->isVisible() && Job( Held ).state_ == operations::JobState::Running );
    QVERIFY2( Press( Progress, Qt::Key_3 ), qPrintable( State() ) );
    QVERIFY2( Settled( Third ), qPrintable( State() ) );
    QVERIFY( Progress->isVisible() && Job( Held ).foreground_ );
    QVERIFY( !Main->findChild<QDialog*>( "hc.jobs.backgroundLimit" ) );
    H.Capture( "keys-limit" );
    QVERIFY( Jobs->Scheduler().SetConcurrencyLimit( Limit ).HasValue() );
    Jobs->Background();
    QTRY_VERIFY( !Progress->isVisible() );

    // 작업 관리자는 떠 있는 채로 전환한다. 다시 띄워도 단축키를 겹쳐 걸지 않는다.
    for( const auto& [Code, Id] : { std::pair{ Qt::Key_1, H.home_ }, std::pair{ Qt::Key_2, Second }, std::pair{ Qt::Key_2, Second } } )
    {
        Jobs->Show();
        QVERIFY2( Press( Manager, Code ), qPrintable( State() ) );
        QVERIFY2( Settled( Id ), qPrintable( State() ) );
        QVERIFY( Manager->isVisible() );
    }

    // 전환 화면도 연다. 열린 채로 있고 Enter 로 바로 전 것에 간다.
    Jobs->Show();
    QVERIFY2( Press( Manager, Qt::Key_QuoteLeft ), qPrintable( State() ) );
    QPointer<ui::workspace::CWorkspaceSwitcher> Switcher;
    QTRY_VERIFY( ( Switcher = Main->findChild<ui::workspace::CWorkspaceSwitcher*>( "hc.workspace.switcher" ) ) && Switcher->isVisible() );
    QTest::qWait( 300 );
    QVERIFY( Switcher && Switcher->isVisible() );
    QCOMPARE( Switcher->Selected(), H.home_ );
    QTRY_VERIFY( QApplication::focusWidget() && Switcher->isAncestorOf( QApplication::focusWidget() ) );
    H.Capture( "keys-switcher" );
    QTest::keyClick( QApplication::focusWidget(), Qt::Key_Return );
    QVERIFY2( Settled( H.home_ ), qPrintable( State() ) );
    Manager->hide();

    // 막지 않는 알림에서도 듣고, 답을 기다리며 메인 창을 막는 창에서는 듣지 않는다.
    for( const bool Blocks : { false, true } )
    {
        ui::MessageDialog Box( QMessageBox::Information, "알림", "시험", QMessageBox::Ok, Main );
        Box.setWindowModality( Blocks ? Qt::WindowModal : Qt::NonModal );
        Box.show();
        QVERIFY2( Press( &Box, Qt::Key_2 ), qPrintable( State() ) );
        if( Blocks )
        {
            QTest::qWait( 500 );
            QCOMPARE( H.Current(), H.home_ );
            QCOMPARE( QApplication::activeWindow(), static_cast<QWidget*>( &Box ) );
        }
        else
        {
            QVERIFY2( Settled( Second ), qPrintable( State() ) );
            QVERIFY( Box.isVisible() );
            QVERIFY( H.Manager()->Switch( H.home_ ) );
        }
    }
}

// Work 를 하는 동안 뜨는 창에 답하고 그 글을 돌려준다. 버릴지 묻는 창은 글 앞에 '[물음]'을, 만화 정보를 저장할지 묻는 창은 '[만화]'를 붙이고
// Answer 가 참일 때만 버린다.
inline QString WithAnswers( QMainUI* Main, const std::function<bool()>& Answer, const std::function<void()>& Work )
{
    QStringList Told;
    QPointer<QDialog> Before;
    QTimer Watch;
    QObject::connect( &Watch, &QTimer::timeout, Main, [&] {
        auto* Dialog = SettledDialog( Before );
        if( !Dialog ) return;
        const auto* Box = qobject_cast<QMessageBox*>( Dialog );
        const QPointer<QAbstractButton> Discard = Box ? Box->button( QMessageBox::Discard ) : nullptr;
        const bool Asks = Discard || Dialog->objectName() == "hc.workspace.delete";
        if( Asks ) Told.append( Discard ? "[만화]" : "[물음]" );
        for( const auto* Label : Dialog->findChildren<QLabel*>() ) Told.append( Label->text() );
        // 답하는 동안에도 이벤트가 돈다. 같은 창에 두 번 답하지 않는다.
        Watch.stop();
        const bool Yes = Asks && Answer && Answer();
        Before.clear();
        Watch.start( 100 );
        if( Yes && Discard ) Discard->click();
        else if( Yes ) Dialog->accept();
        else Dialog->reject();
    } );
    Watch.start( 100 );
    Work();
    return Told.join( ' ' );
}

// 설정 화면에서 고친 것을 적용하고, 바꾸지 못했다는 창이 뜨면 그 글을 돌려준다.
inline QString ApplySetups( QMainUI* Main, const QList<ui::workspace::WorkspaceSetup>& Items, const ui::UnsavedItems& Approved = {}, const std::function<bool()>& Answer = {} )
{
    return WithAnswers( Main, Answer, [&] { TyStCommandMgr::GetInstance()->Bridge()->Workspaces()->ApplySetups( Items, Approved ); } );
}

// 배치와 탭, 탭마다의 차례, 활성 · 대상 · 고정 패널.
inline QStringList PanelState( const WorkspaceHarness& H )
{
    auto Result = H.Shape();
    const auto* Set = H.Set();
    for( const auto* Panel : Set->Panels() ) Result.append( QString::number( Panel->CurrentTabIndex() ) + ':' + Panel->RecentTabs().join( ',' ) );
    for( const auto* Panel : { Set->Active(), Set->Target(), Set->Pinned() } ) Result.append( Panel ? Panel->Id() : QString{} );
    return Result;
}

// From 의 파일을 Into 의 문서 탭으로 연다.
inline CDocumentPage* OpenPaper( WorkspaceHarness& H, int From, const QString& Name, CmpPanel* Into )
{
    const auto* Before = Into->Document();
    PanelHarness::Activate( Into );
    PanelHarness::Activate( H.At( From ) );
    const auto* Command = TyStCommandMgr::GetInstance()->Bridge()->Action( "hc.tab.openDocument" );
    if( !H.Focus( From, Name ) || !QTest::qWaitFor( [&] { return Command && Command->isEnabled(); }, 5000 ) || !H.Run( "hc.tab.openDocument" ) ) return nullptr;
    const bool Opened = QTest::qWaitFor( [&] { return Into->Document() && Into->Document() != Before && Into->Document()->CurrentState() == CDocumentPage::State::Open; }, 20000 );
    return Opened ? Into->Document() : nullptr;
}

inline bool EditPaper( CDocumentPage* Page )
{
    return Page && Page->Document()->Send( { { "action", "replaceText" }, { "text", "edited" } } ) && QTest::qWaitFor( [&] { return Page->Document()->Dirty(); }, 5000 );
}

// 터미널 화면에 보이는 글.
inline QString TerminalText( hc::terminal::CTerminalView* View )
{
    const auto Grid = View->Grid();
    const auto First = View->CellRect( { 0, 0 } ), Last = View->CellRect( { Grid.width() - 1, Grid.height() - 1 } );
    QTest::mousePress( View, Qt::LeftButton, Qt::ShiftModifier, First.center().toPoint() - QPoint( int( First.width() / 2 ) - 1, 0 ) );
    QMouseEvent Move( QEvent::MouseMove, Last.center(), View->mapToGlobal( Last.center() ), Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier );
    QApplication::sendEvent( View, &Move );
    QTest::mouseRelease( View, Qt::LeftButton, Qt::ShiftModifier, Last.center().toPoint() );
    const auto Text = View->SelectedText();
    QTest::mouseClick( View, Qt::LeftButton, Qt::ShiftModifier, First.center().toPoint() );
    return Text;
}

// 설정에서 지금 보는 워크스페이스의 패널을 줄인다. 터미널과 고친 문서는 살아 있는 채로 옮겨 가고, 도중에 실패하면 처음 그대로다.
inline void CheckLiveReshape( QMainUI* Main, WorkspaceHarness& H )
{
    using Closed = ui::workspace::WorkspaceSetup::Closed;
    auto* Manager = H.Manager();
    const auto Previous = H.Current();
    const auto Id = H.Add( "Reshape", PanelLayout::Preset::OneAndTwo, { "r-1", "r-2", "r-3" } );
    QVERIFY( Manager->Switch( Id ) && H.Ready() );
    auto* Set = H.Set();
    const QPointer<CmpPanel> A = H.At( 0 ), B = H.At( 1 ), C = H.At( 2 );
    PanelHarness::Activate( C );
    PanelHarness::Activate( A );
    QVERIFY( H.Focus( 0, "in-r-1.txt" ) );
    QCOMPARE( Set->Target(), C.data() );
    auto* Command = TyStCommandMgr::GetInstance()->Bridge()->Action( "hc.tab.openDocument" );
    QTRY_VERIFY( Command && Command->isEnabled() );
    QVERIFY( H.Run( "hc.tab.openDocument" ) );
    QTRY_VERIFY_WITH_TIMEOUT( C->Document() && C->Document()->CurrentState() == CDocumentPage::State::Open, 20000 );
    const QPointer<CDocumentPage> Paper = C->Document();
    QVERIFY( Paper->Document()->Send( { { "action", "replaceText" }, { "text", "edited" } } ) );
    QTRY_VERIFY( Paper->Document()->Dirty() );
    const auto Session = [&] { return Paper->Document()->Details().documentState_["documents"].toArray().at( 0 )["documentId"].toString(); };
    const auto Opened = Session();
    QVERIFY( !Opened.isEmpty() );

    // 문서 탭에서 연 새 탭은 그 문서가 있는 폴더다. 같은 문서를 또 열려고 하지 않으며 닫을 수 있다.
    QVERIFY( C->AddTab() );
    QCOMPARE( C->TabCount(), 3 );
    QVERIFY( !C->IsToolTab() && H.Loaded( C ) );
    QCOMPARE( QDir( C->CurrentPath() ), QDir( H.Path( "r-1" ) ) );
    C->CloseTab();
    QCOMPARE( C->TabCount(), 2 );
    C->ActivateTab( C->ToolTab( Paper ) );

    // 외부 연결 없이 도는 셸을 터미널 탭에 잇는다.
    const QPointer<CTerminalPage> Page = new CTerminalPage( {}, {}, {} );
    auto* View = new hc::terminal::CTerminalView( Page );
    static_cast<QVBoxLayout*>( Page->layout() )->insertWidget( 0, View, 1 );
    QVERIFY( C->OpenToolTab( Page, "terminal" ) >= 0 );
    QProcess Shell;
    QObject::connect( &Shell, &QProcess::readyReadStandardOutput, View, [&] { View->Feed( Shell.readAllStandardOutput() ); } );
    QObject::connect( View, &hc::terminal::CTerminalView::BytesReady, &Shell, [&]( QByteArray Data ) { Shell.write( Data.replace( "\r", "\r\n" ) ); } );
    Shell.start( QDir::toNativeSeparators( qEnvironmentVariable( "SystemRoot" ) + "/System32/cmd.exe" ), { "/d", "/q" } );
    QTRY_COMPARE( Shell.state(), QProcess::Running );
    const auto Process = Shell.processId();
    const auto Echo = [&]( const QByteArray& Text ) {
        Shell.write( "echo " + Text + "\r\n" );
        return QTest::qWaitFor( [&] { return TerminalText( View ).contains( QString::fromLatin1( Text ) ); }, 5000 );
    };
    QTRY_VERIFY( View->isVisible() );
    QVERIFY( Echo( "HC-before" ) );
    PanelHarness::Activate( C );
    PanelHarness::Activate( A );
    Set->Pin( B );

    const auto Kept = [&]( const CmpPanel* Where ) -> QString {
        if( !Paper || !Page || !Where->isAncestorOf( Paper ) || !Where->isAncestorOf( Page ) || !Page->isAncestorOf( View ) ) return "화면이 바뀜";
        if( Session() != Opened || !Paper->Document()->Dirty() || Paper->CurrentState() != CDocumentPage::State::Open ) return "문서가 다시 열림";
        if( Shell.state() != QProcess::Running || Shell.processId() != Process || Page->CurrentState() == CTerminalPage::State::Ended ) return "셸이 끝남";
        QFile File( H.Path( "r-1/in-r-1.txt" ) );
        return File.open( QIODevice::ReadOnly ) && File.readAll() == "synthetic" ? QString{} : "원본이 바뀜";
    };
    const auto Fingerprint = [&] { return PanelState( H ); };
    const auto Apply = [&]( const QList<Closed>& Gone, const PanelLayout& Layout, const QString& New = {} ) {
        auto Items = TyStCommandMgr::GetInstance()->Bridge()->Workspaces()->Setups();
        for( auto& Item : Items )
        {
            if( Item.id_ != Id ) continue;
            Item.closed_ = Gone;
            Item.layout_ = Layout;
            Item.panels_.removeIf( [&]( const auto& Panel ) { return !Layout.Contains( Panel.id_ ); } );
            if( !New.isEmpty() ) Item.panels_.append( { New, "New", 1, true } );
            if( !Layout.Contains( Item.target_ ) ) Item.target_.clear();
        }
        return ApplySetups( Main, Items );
    };
    const auto First = A->Id(), Second = B->Id(), Third = C->Id();
    const auto Remembered = Main->Tabs()->ClosedTabs().size();

    // 셋을 하나로 줄이다가 둘째 묶음의 마지막 탭에서 실패하면 첫째 묶음까지 돌아온다.
    auto Before = Fingerprint();
    QCOMPARE( C->TabCount(), 3 );
    CTabTransfer::failAfterForTest_ = 3;
    const auto Why = Apply( { { Second, First }, { Third, First } }, PanelLayout::Make( PanelLayout::Preset::One, { First } ) );
    CTabTransfer::failAfterForTest_ = 0;
    QVERIFY2( Why.contains( "시험용" ), qPrintable( Why ) );
    QCoreApplication::sendPostedEvents( nullptr, QEvent::DeferredDelete );
    QVERIFY( A && B && C );
    QCOMPARE( Fingerprint(), Before );
    QCOMPARE( Kept( C ), QString() );
    QVERIFY( Echo( "HC-returned" ) );
    PanelHarness::Activate( A );

    // 셋을 둘로 줄인다. 보던 탭과 활성 패널은 그대로고, 옮겨 온 탭은 뒤에 붙는다.
    const auto Tabs = B->TabIds() + C->TabIds(), Recent = B->RecentTabs() + C->RecentTabs();
    const auto Shown = B->TabIds().value( B->CurrentTabIndex() );
    QCOMPARE( Apply( { { Third, Second } }, PanelLayout::Make( PanelLayout::Preset::SideBySide, { First, Second } ) ), QString() );
    QTRY_VERIFY( !C );
    QCOMPARE( Set->Panels(), ( QList<CmpPanel*>{ A, B } ) );
    QCOMPARE( B->TabIds(), Tabs );
    QCOMPARE( B->RecentTabs(), Recent );
    QCOMPARE( B->TabIds().value( B->CurrentTabIndex() ), Shown );
    QCOMPARE( Set->Active(), A.data() );
    QCOMPARE( Set->Target(), B.data() );
    QCOMPARE( Set->Pinned(), B.data() );
    QCOMPARE( Kept( B ), QString() );
    B->ActivateTab( B->ToolTab( Page ) );
    QTRY_VERIFY( View->isVisible() );
    QVERIFY( Echo( "HC-moved" ) );
    QVERIFY( TerminalText( View ).contains( "HC-before" ) );

    // 새 패널로 옮기다가 실패하면 새 패널도 남지 않는다.
    PanelHarness::Activate( A );
    Before = Fingerprint();
    const auto New = CWorkspaceManager::NewId();
    const auto Beside = PanelLayout::Make( PanelLayout::Preset::SideBySide, { First, New } );
    CTabTransfer::failAfterForTest_ = 2;
    QVERIFY( Apply( { { Second, New } }, Beside, New ).contains( "시험용" ) );
    CTabTransfer::failAfterForTest_ = 0;
    QCOMPARE( Fingerprint(), Before );
    QCOMPARE( Kept( B ), QString() );
    QCOMPARE( Apply( { { Second, New } }, Beside, New ), QString() );
    QTRY_VERIFY( !B );
    auto* N = Manager->Find( Id )->Panel( New );
    QVERIFY( N && Set->Panels() == ( QList<CmpPanel*>{ A, N } ) );
    QCOMPARE( N->TabIds().mid( 1 ), Tabs );
    QCOMPARE( Set->Active(), A.data() );
    QCOMPARE( Kept( N ), QString() );
    QCOMPARE( Main->Tabs()->ClosedTabs().size(), Remembered );

    // 문서 탭만 남은 패널에서 그 탭을 옮기면 빈자리는 문서가 있는 폴더다. 같은 문서를 또 열려고 하지 않는다.
    for( const auto& Tab : N->TabIds() ) if( N->FindTab( Tab ) != N->ToolTab( Paper ) ) QVERIFY( N->MoveTabTo( A, N->FindTab( Tab ) ) );
    QCOMPARE( N->TabCount(), 1 );
    QVERIFY( N->MoveTabTo( A, 0 ) );
    QCOMPARE( Kept( A ), QString() );
    QCOMPARE( N->TabCount(), 1 );
    QVERIFY( !N->IsToolTab( 0 ) );
    QVERIFY( H.Loaded( N ) );
    QCOMPARE( QDir( N->CurrentPath() ), QDir( H.Path( "r-1" ) ) );

    Shell.write( "exit\r\n" );
    QTRY_COMPARE( Shell.state(), QProcess::NotRunning );
    QVERIFY( A->CloseToolTab( Page ) );
    QVERIFY( Manager->Switch( Previous ) && H.Drop( Id ) );
    QTRY_VERIFY_WITH_TIMEOUT( !Paper, 15000 );
}

// 여러 패널을 탭까지 닫는다. 하나라도 그만두거나 옮기지 못하면 앞서 답한 패널의 문서와 셸, 닫은 탭 기록까지 그대로다.
inline void CheckShutTogether( QMainUI* Main, WorkspaceHarness& H )
{
    auto* Manager = H.Manager();
    const auto Previous = H.Current();
    const auto Id = H.Add( "Shut", PanelLayout::Preset::OneAndTwo, { "c-1", "c-2", "c-3" } );
    QVERIFY( H.Put( H.Path( "c-1/more.txt" ), "synthetic" ) );
    QVERIFY( Manager->Switch( Id ) && H.Ready() );
    auto* Set = H.Set();
    const QPointer<CmpPanel> A = H.At( 0 ), B = H.At( 1 ), C = H.At( 2 );
    const QPointer<CDocumentPage> First = OpenPaper( H, 0, "in-c-1.txt", B ), Second = OpenPaper( H, 0, "more.txt", C );
    QVERIFY( EditPaper( First ) && EditPaper( Second ) );
    const QPointer<CTerminalPage> Shell = new CTerminalPage( {}, {}, {} );
    QVERIFY( B->OpenToolTab( Shell, "terminal" ) >= 0 );
    PanelHarness::Activate( A );
    const auto Paper = B->TabIds().value( B->ToolTab( First ) );
    const auto Mark = B->UnsavedOf( B->ToolTab( First ) );
    QCOMPARE( Mark.size(), 1 );
    const auto Before = PanelState( H );
    const auto Remembered = Main->Tabs()->ClosedTabs().size();
    const auto Same = [&]() -> QString {
        QCoreApplication::sendPostedEvents( nullptr, QEvent::DeferredDelete );
        QTest::qWait( 300 );
        if( !A || !B || !C || Set->Panels() != QList<CmpPanel*>{ A, B, C } ) return "패널이 바뀜";
        if( PanelState( H ) != Before ) return PanelState( H ).join( '\n' ) + "\n이전\n" + Before.join( '\n' );
        if( !First || !Second || !B->isAncestorOf( First ) || !C->isAncestorOf( Second ) ) return "문서 화면이 없어짐";
        for( const auto& Each : { First, Second } ) if( !Each->Document()->Dirty() || Each->CurrentState() != CDocumentPage::State::Open ) return "고친 문서가 바뀜";
        if( !Shell || !B->isAncestorOf( Shell ) || Shell->CurrentState() == CTerminalPage::State::Ended ) return "셸이 끝남";
        return Main->Tabs()->ClosedTabs().size() == Remembered ? QString{} : "닫은 탭에 적힘";
    };
    const auto Only = PanelLayout::Make( PanelLayout::Preset::One, { A->Id() } );
    QString Why;
    // B 의 문서는 이미 버리겠다고 했고 C 의 문서에서 그만둔다.
    auto Told = WithAnswers( Main, {}, [&] { Why = Set->Reshape( Only, {}, { { B->Id(), {} }, { C->Id(), {} } }, Mark ); } );
    QVERIFY2( Told.count( "[물음]" ) == 1 && Why.contains( "저장하지 않은" ), qPrintable( Told + '|' + Why ) );
    Why = Same();
    QVERIFY2( Why.isEmpty(), qPrintable( Why ) );
    // B 는 닫고 C 는 A 로 옮기다가 옮기지 못한다.
    CTabTransfer::failAfterForTest_ = 1;
    Told = WithAnswers( Main, {}, [&] { Why = Set->Reshape( Only, {}, { { B->Id(), {} }, { C->Id(), A->Id() } }, Mark ); } );
    CTabTransfer::failAfterForTest_ = 0;
    QVERIFY2( Told.isEmpty() && Why.contains( "시험용" ), qPrintable( Told + '|' + Why ) );
    Why = Same();
    QVERIFY2( Why.isEmpty(), qPrintable( Why ) );
    // 새 패널로 모으다가 둘째를 옮기지 못하고, 그 뒤로도 탭을 끼우는 일이 모두 실패한다. 첫째는 그래도 돌아온다.
    CPanelSet::Seat Seat;
    Seat.id_ = CWorkspaceManager::NewId();
    const auto Watch = QObject::connect( Set, &CPanelSet::panelAdded, Main, [&]( CmpPanel* Panel ) {
        QObject::connect( Panel, &CmpPanel::sigViewSettingsChanged, Panel, [Panel, Paper] { if( Panel->FindTab( Paper ) >= 0 ) CTabTransfer::failAfterForTest_ = 1; } );
    } );
    Told = WithAnswers( Main, {}, [&] { Why = Set->Reshape( PanelLayout::Make( PanelLayout::Preset::SideBySide, { A->Id(), Seat.id_ } ), { Seat }, { { B->Id(), Seat.id_ }, { C->Id(), Seat.id_ } } ); } );
    QObject::disconnect( Watch );
    const int Broken = std::exchange( CTabTransfer::failAfterForTest_, 0 );
    QVERIFY2( Broken == 1 && Told.isEmpty() && Why.contains( "시험용" ), qPrintable( Told + '|' + Why ) );
    Why = Same();
    QVERIFY2( Why.isEmpty(), qPrintable( Why ) );

    // 모두 버리겠다고 하면 한 번만 묻고 닫는다. 폴더 탭은 닫은 탭으로 남고 원본은 그대로다.
    auto Items = TyStCommandMgr::GetInstance()->Bridge()->Workspaces()->Setups();
    for( auto& Item : Items )
    {
        if( Item.id_ != Id ) continue;
        Item.closed_ = { { B->Id(), {} }, { C->Id(), {} } };
        Item.layout_ = Only;
        Item.panels_.resize( 1 );
    }
    Told = ApplySetups( Main, Items, {}, [] { return true; } );
    QVERIFY2( Told.count( "[물음]" ) == 1 && Told.contains( "2개" ), qPrintable( Told ) );
    QTRY_VERIFY_WITH_TIMEOUT( !B && !C && !First && !Second && !Shell, 15000 );
    QCOMPARE( Set->Panels(), QList<CmpPanel*>{ A } );
    QVERIFY( Main->Tabs()->ClosedTabs().size() > Remembered );
    for( const auto* Name : { "c-1/in-c-1.txt", "c-1/more.txt" } )
    {
        QFile File( H.Path( Name ) );
        QVERIFY( File.open( QIODevice::ReadOnly ) );
        QCOMPARE( File.readAll(), QByteArray( "synthetic" ) );
    }
    QVERIFY( Manager->Switch( Previous ) && H.Drop( Id ) );
}

// 한 워크스페이스의 빠른 보기와 그 안의 문서.
struct PreviewHand
{
    WorkspaceHarness& h_;
    CPanelSet*        set_;

    QtPluginViewerSurface* Viewer() const
    {
        const auto View = set_->Quick().view_;
        return View ? View->findChild<QtPluginViewerSurface*>() : nullptr;
    }
    QJsonObject Record() const { return Viewer() ? Viewer()->Details().documentState_["documents"].toArray().at( 0 ).toObject() : QJsonObject{}; }
    bool Ready() const
    {
        const auto View = set_->Quick().view_;
        const auto* Surface = View ? View->findChild<QtViewerSurface*>() : nullptr;
        return Surface && Surface->IsReady();
    }
    // 뷰어는 문서를 열었지만 이쪽 화면은 준비되지 않은 때에 멈춰 둔다. 그 사이에도 고칠 수 있다. 다시 부르면 이어서 준비한다.
    void Hold( bool On ) const
    {
        if( !Viewer() ) return;
        for( auto* Timer : Viewer()->findChildren<QTimer*>( Qt::FindDirectChildrenOnly ) )
            if( Timer->interval() == 50 ) { if( On ) Timer->stop(); else Timer->start(); }
    }
    // From 에서 고른 파일을 Into 에 미리 본다. Early 이면 화면이 준비되기 전에 멈춘다.
    bool Open( CmpPanel* From, CmpPanel* Into, const QString& Name, bool Early = false ) const
    {
        PanelHarness::Activate( Into );
        PanelHarness::Activate( From );
        auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
        return h_.Focus( int( set_->Panels().indexOf( From ) ), Name ) && QTest::qWaitFor( [&] { return Bridge->Action( "hc.viewer.quick" )->isEnabled(); }, 5000 ) && h_.Run( "hc.viewer.quick" )
            && QTest::qWaitFor( [&] { if( Early ) Hold( true ); return Record()["canSave"].toBool() && !Record()["loading"].toBool() && Ready() != Early; }, 20000 ) && set_->Quick().source_ == From && set_->Quick().panel_ == Into;
    }
    // 보내기만 한다. 고쳤다는 것은 다음에 상태를 읽을 때 나타난다.
    bool Write( const QString& Text ) const
    {
        if( !Viewer() ) { qWarning() << "편집을 보낼 미리 보기가 없음"; return false; }
        const auto Sent = Viewer()->SendDocument( { { "action", "replaceText" }, { "documentId", Record()["documentId"] }, { "text", Text } } );
        if( !Sent.HasValue() ) qWarning().noquote() << "편집을 보내지 못함:" << Sent.Failure().code_.c_str() << QJsonDocument( Record() ).toJson( QJsonDocument::Compact ).left( 400 );
        return Sent.HasValue();
    }
    bool Edit( const QString& Text ) const
    {
        const auto Revision = Record()["revision"].toString();
        return Write( Text ) && QTest::qWaitFor( [&] { return Record()["dirty"].toBool() && Record()["revision"].toString() != Revision; }, 5000 );
    }
};

// 빠른 보기와 만화 정보는 탭을 모두 옮긴 뒤에 닫는다. 옮기지 못하면 버리겠다고 한 것도 그대로다. 들어가기만 한 문서는 묻지 않는다.
inline void CheckCovers( QMainUI* Main, WorkspaceHarness& H, const std::function<bool( const QString&, const QString& )>& Book )
{
    auto* Manager = H.Manager();
    auto* Bridge = TyStCommandMgr::GetInstance()->Bridge();
    const auto Previous = H.Current();
    const auto Id = H.Add( "Covers", PanelLayout::Preset::Four, { "k-1", "k-2", "k-3", "k-4" } );
    QVERIFY( Book( H.Path( "k-4" ), "book.cbz" ) );
    QVERIFY( Manager->Switch( Id ) && H.Ready() );
    auto* Set = H.Set();
    const QPointer<CmpPanel> A = H.At( 0 ), B = H.At( 1 ), C = H.At( 2 ), D = H.At( 3 );
    const PreviewHand Hand{ H, Set };
    const auto Original = [&]( const char* Name ) { QFile File( H.Path( Name ) ); return File.open( QIODevice::ReadOnly ) && File.readAll() == "synthetic"; };
    const auto Yes = [] { return true; };
    QString Why;

    // D 의 아래쪽 만화 정보와 D 를 따라가는 미리 보기를 모두 고친다.
    PanelHarness::Activate( D );
    QVERIFY( H.Focus( 3, "book.cbz" ) );
    QVERIFY( H.Run( "hc.comic.below" ) );
    QTRY_VERIFY( Bridge->Comics()->Bar() && D->BottomPane() == Bridge->Comics()->Bar() );
    const QPointer<comic::ComicBar> Bar = Bridge->Comics()->Bar();
    const auto Session = Bar->Session();
    QTRY_VERIFY_WITH_TIMEOUT( !Session->Reading() && Session->Selected().size() == 1, 20000 );
    auto* Publisher = qobject_cast<QLineEdit*>( Bar->Form()->InputFor( comic::Key::Publisher )->Editor() );
    QVERIFY( Publisher );
    QTest::keyClicks( Publisher, "Wind" );
    QTRY_COMPARE( Session->Touched().size(), 1 );
    QVERIFY( Hand.Open( D, C, "in-k-4.txt" ) && Hand.Edit( "first" ) );
    const QPointer<CQuickView> Shown = Set->Quick().view_;
    const auto Before = PanelState( H );
    const auto Same = [&]() -> QString {
        QCoreApplication::sendPostedEvents( nullptr, QEvent::DeferredDelete );
        QTest::qWait( 500 );
        if( !A || !B || !C || !D || PanelState( H ) != Before ) return PanelState( H ).join( '\n' ) + "\n이전\n" + Before.join( '\n' );
        if( !Shown || Set->Quick().view_ != Shown || Set->Quick().source_ != D || !C->isAncestorOf( Shown ) || !Hand.Record()["dirty"].toBool() ) return "미리 보기가 바뀜";
        return Bar && D->BottomPane() == Bar && Session->Touched().size() == 1 ? QString{} : "만화 정보가 바뀜";
    };
    const auto Three = PanelLayout::Make( PanelLayout::Preset::OneAndTwo, { A->Id(), B->Id(), C->Id() } );
    const auto Fold = [&] { Why = Set->Reshape( Three, {}, { { D->Id(), A->Id() } } ); };
    // 모두 버리겠다고 했지만 탭을 옮기지 못한다.
    CTabTransfer::failAfterForTest_ = 1;
    auto Told = WithAnswers( Main, Yes, Fold );
    CTabTransfer::failAfterForTest_ = 0;
    QVERIFY2( Told.count( "[물음]" ) == 1 && Told.count( "[만화]" ) == 1 && Why.contains( "시험용" ), qPrintable( Told + '|' + Why ) );
    Why = Same();
    QVERIFY2( Why.isEmpty(), qPrintable( Why ) );
    // 묻는 동안 같은 문서를 더 고치면 다시 묻는다.
    int Asked = 0;
    Told = WithAnswers( Main, [&] { return ++Asked == 1 && Hand.Edit( "second" ); }, Fold );
    QVERIFY2( Asked == 2 && Told.count( "[물음]" ) == 2 && Why.contains( "저장하지 않은" ), qPrintable( Told + '|' + Why ) );
    Why = Same();
    QVERIFY2( Why.isEmpty(), qPrintable( Why ) );
    // 버리고 옮긴다.
    Told = WithAnswers( Main, Yes, Fold );
    QVERIFY2( Why.isEmpty() && Told.count( "[물음]" ) == 1 && Told.count( "[만화]" ) == 1, qPrintable( Told + '|' + Why ) );
    QTRY_VERIFY_WITH_TIMEOUT( !D && !Shown && !Bar, 15000 );
    QVERIFY( Session->Touched().isEmpty() );
    QVERIFY( !Set->Quick().view_ );
    QCOMPARE( Set->Panels(), ( QList<CmpPanel*>{ A, B, C } ) );
    QVERIFY( Original( "k-4/in-k-4.txt" ) );

    // 들어갔지만 고치지 않은 미리 보기는 한 번에 닫힌다.
    QVERIFY( Hand.Open( C, B, "in-k-3.txt" ) );
    const QPointer<CQuickView> Clean = Set->Quick().view_;
    Clean->findChild<QtViewerSurface*>()->Pin();
    QVERIFY( Clean->IsPinned() && !Clean->HasChanges() );
    const auto Front = B->TabIds().value( B->CurrentTabIndex() );
    Told = WithAnswers( Main, {}, [&] { Why = Set->Reshape( PanelLayout::Make( PanelLayout::Preset::SideBySide, { A->Id(), B->Id() } ), {}, { { C->Id(), A->Id() } } ); } );
    QVERIFY2( Told.isEmpty() && Why.isEmpty(), qPrintable( Told + '|' + Why ) );
    QTRY_VERIFY_WITH_TIMEOUT( !C && !Clean, 15000 );
    QCOMPARE( B->TabIds().value( B->CurrentTabIndex() ), Front );
    QVERIFY( Original( "k-3/in-k-3.txt" ) );

    // 고친 것이 아직 상태에 나타나지 않았으면 묻지 못한다. 뷰어가 닫지 않으므로 배치도 미리 보기도 그대로 두고 까닭을 알린다.
    QVERIFY( Hand.Open( B, A, "in-k-2.txt" ) );
    const QPointer<CQuickView> Late = Set->Quick().view_;
    Late->findChild<QtViewerSurface*>()->Pin();
    QVERIFY( !Late->HasChanges() && Hand.Write( "late" ) && !Late->HasChanges() );
    const auto Still = PanelState( H );
    const auto Single = [&] { Why = Set->Reshape( PanelLayout::Make( PanelLayout::Preset::One, { A->Id() } ), {}, { { B->Id(), A->Id() } } ); };
    Told = WithAnswers( Main, {}, Single );
    QVERIFY2( Told.isEmpty() && Why.contains( "in-k-2.txt" ) && Why.contains( "저장하지 않은" ), qPrintable( Told + '|' + Why ) );
    QCOMPARE( Main->statusBar()->currentMessage(), Why );
    QVERIFY( B && Late && Set->Quick().view_ == Late && Late->isVisible() );
    QCOMPARE( PanelState( H ), Still );
    QTRY_VERIFY( Hand.Record()["dirty"].toBool() );
    // 이제 고친 것이 보이므로 묻고, 버리겠다고 하면 바꾼다.
    Told = WithAnswers( Main, Yes, Single );
    QVERIFY2( Told.count( "[물음]" ) == 1 && Why.isEmpty(), qPrintable( Told + '|' + Why ) );
    QTRY_VERIFY_WITH_TIMEOUT( !B && !Late, 15000 );
    QCOMPARE( Set->Panels(), QList<CmpPanel*>{ A } );
    QVERIFY( !Set->Quick().view_ );
    QVERIFY( Original( "k-2/in-k-2.txt" ) );
    QVERIFY( Manager->Switch( Previous ) && H.Drop( Id ) );
}

// 문서 탭에서 연 새 탭은 어느 길로 열어도 그 문서가 있는 폴더다. 문서의 세션과 그 아래에 있던 화면은 넘기지 않는다.
inline void CheckPaperCopies( WorkspaceHarness& H )
{
    auto* Manager = H.Manager();
    const auto Previous = H.Current();
    auto Paper = H.Tab( "p-2/in-p-2.txt" );
    Paper.provider_ = "hc.document";
    workspace::SetViewerSession( Paper, QUuid::createUuid().toString( QUuid::Id128 ) );
    Paper.view_["hc.document.dirty"] = false;
    Paper.view_["system"] = QJsonObject{ { "kind", "registry" } };
    // 글자를 크게 쓰는 화면에서는 두 패널 가운데 하나를 더 나눌 자리가 없다.
    auto Value = CWorkspaceManager::Blank( "Copies", "folder", PanelLayout::Preset::One );
    Value.panels_[0].tabs_ = { H.Tab( "p-1" ), Paper };
    const auto* Page = Manager->Add( Value );
    QVERIFY( Page && Manager->Switch( Page->Id() ) && H.Ready() );
    auto* Panel = H.At( 0 );
    const auto Problem = [&]( CmpPanel* Where ) -> QString {
        const int Index = Where->CurrentTabIndex();
        const auto Tab = Where->CaptureWorkspace( Index ).tabs_.value( 0 );
        if( Where->IsToolTab( Index ) || Tab.provider_ == "hc.document" ) return "문서 탭이 열림";
        if( !workspace::ViewerSessionOf( Tab ).isEmpty() || Tab.view_.contains( "system" ) ) return "문서의 상태가 따라옴";
        if( !H.Loaded( Where ) ) return "목록이 없음";
        if( QDir( Where->CurrentPath() ) == QDir( H.Path( "p-2" ) ) ) return {};
        QStringList Told{ QDir( Where->CurrentPath() ).dirName(), QString( "처음 %1 %2" ).arg( Index ).arg( QString::fromStdString( Tab.location_.root_ ) ), H.Where() };
        for( const auto& Each : Where->CaptureWorkspace().tabs_ ) Told.append( Each.provider_ + ':' + QFileInfo( QString::fromStdString( Each.location_.root_ ) ).fileName() );
        return Told.join( " | " );
    };
    // 보지 않는 문서 탭을 복제한다. 탭 메뉴와 탭을 가운데 단추로 누르는 것이 이 길이다.
    Panel->DuplicateTab( 1 );
    QCOMPARE( Panel->TabCount(), 3 );
    QCOMPARE( Problem( Panel ), QString() );
    // 보고 있는 문서 탭에서 새 탭을 연다.
    Panel->ActivateTab( Panel->FindTab( Paper.id_ ) );
    QVERIFY( Panel->AddTab() );
    QCOMPARE( Panel->TabCount(), 4 );
    QCOMPARE( Problem( Panel ), QString() );
    // 문서 탭을 보다가 패널을 나눈다.
    Panel->ActivateTab( Panel->FindTab( Paper.id_ ) );
    const auto Tight = H.Set()->SplitProblem( Panel, workspace::Edge::Right );
    QVERIFY2( Tight.isEmpty(), qPrintable( Tight ) );
    auto* Beside = H.Set()->Split( Panel, workspace::Edge::Right );
    QVERIFY( Beside );
    QCOMPARE( Beside->TabCount(), 1 );
    QCOMPARE( Problem( Beside ), QString() );
    QVERIFY( Manager->Switch( Previous ) && H.Drop( Page->Id() ) );
}

// 설정에서 워크스페이스나 패널을 없애면 사용자가 보고 버리겠다고 한 것만 버린다. 답한 뒤에 고친 것은 다시 묻는다.
inline void CheckApprovals( QMainUI* Main, WorkspaceHarness& H )
{
    auto* Manager = H.Manager();
    auto* Ui = TyStCommandMgr::GetInstance()->Bridge()->Workspaces();
    const auto Previous = H.Current();
    const auto No = [] { return false; };
    const auto Yes = [] { return true; };
    const auto Counts = [&] {
        QList<int> Result;
        for( const auto* Panel : H.Set()->Panels() ) Result.append( Panel->TabCount() );
        return Result;
    };
    const auto Settled = Counts();
    {
        const auto Id = H.Add( "Papers", PanelLayout::Preset::SideBySide, { "p-1", "p-2" } );
        QVERIFY( H.Put( H.Path( "p-1/more.txt" ), "synthetic" ) );
        QVERIFY( Manager->Switch( Id ) && H.Ready() );
        const QPointer<CDocumentPage> First = OpenPaper( H, 0, "in-p-1.txt", H.At( 1 ) ), Second = OpenPaper( H, 0, "more.txt", H.At( 1 ) );
        QVERIFY( First && Second );
        const auto Mark = [&] { return H.At( 1 )->UnsavedOf( H.At( 1 )->ToolTab( First ) ); };
        // 고친 것이 없을 때 지우기로 했으므로 설정 화면은 묻지 않았다. 적용하기 전에 문서 하나를 고친다.
        const auto Early = Ui->AskLoss( Id, {}, "Papers", Main );
        QVERIFY( Early && Early->isEmpty() );
        auto Items = Ui->Setups();
        QCOMPARE( Items.removeIf( [&]( const auto& Item ) { return Item.id_ == Id; } ), 1 );
        QVERIFY( EditPaper( First ) );
        const auto At = Manager->IndexOf( Id );
        auto Told = ApplySetups( Main, Items, *Early, No );
        QVERIFY2( Told.count( "[물음]" ) == 1 && Told.contains( "1개" ) && Told.contains( "삭제하지 않았습니다" ), qPrintable( Told ) );
        QCOMPARE( Manager->IndexOf( Id ), At );
        QCOMPARE( H.Current(), Id );
        QVERIFY( First && Second && First->Document()->Dirty() && First->CurrentState() == CDocumentPage::State::Open );
        // 그 문서만 버리겠다고 한 뒤, 묻는 동안 고친 다른 문서는 다시 묻는다.
        int Asked = 0;
        Told = ApplySetups( Main, Items, {}, [&] { return ++Asked == 1 && EditPaper( Second ); } );
        QVERIFY2( Asked == 2 && Told.contains( "2개" ) && Told.contains( "삭제하지 않았습니다" ), qPrintable( Told ) );
        QVERIFY( Manager->Find( Id ) && First && Second && First->Document()->Dirty() && Second->Document()->Dirty() );
        // 같은 문서라도 버리겠다고 한 뒤에 더 고쳤으면 다시 묻는다.
        const auto Known = Mark();
        const auto Again = First->Document()->Content();
        QVERIFY( First->Document()->Send( { { "action", "replaceText" }, { "text", "edited again" } } ) );
        QTRY_VERIFY( !( First->Document()->Content() == Again ) );
        QVERIFY( Known.size() == 1 && !ui::AllAnswered( Known, Mark() ) );
        const auto Other = H.At( 1 )->UnsavedOf( H.At( 1 )->ToolTab( Second ) );
        Told = ApplySetups( Main, Items, Known + Other, No );
        QVERIFY2( Told.count( "[물음]" ) == 1 && Told.contains( "삭제하지 않았습니다" ), qPrintable( Told ) );
        QVERIFY( Manager->Find( Id ) && First && First->Document()->Dirty() );
        Told = ApplySetups( Main, Items, Mark(), Yes );
        QVERIFY2( Told.count( "[물음]" ) == 1 && !Told.contains( "삭제하지 않았습니다" ), qPrintable( Told ) );
        QVERIFY( !Manager->Find( Id ) );
        QTRY_VERIFY_WITH_TIMEOUT( !First && !Second, 15000 );
        QVERIFY( Manager->Switch( Previous ) );
        QCOMPARE( Counts(), Settled );
        for( const auto* Name : { "p-1/in-p-1.txt", "p-1/more.txt" } )
        {
            QFile File( H.Path( Name ) );
            QVERIFY( File.open( QIODevice::ReadOnly ) );
            QCOMPARE( File.readAll(), QByteArray( "synthetic" ) );
        }
    }
    // 다시 켠 뒤 아직 열지 않은 워크스페이스의 패널도 보관한 문서를 보이고 묻는다.
    {
        auto Paper = H.Tab( "p-2/in-p-2.txt" );
        Paper.provider_ = "hc.document";
        workspace::SetViewerSession( Paper, QUuid::createUuid().toString( QUuid::Id128 ) );
        Paper.view_["hc.document.dirty"] = true;
        auto Value = CWorkspaceManager::Blank( "Stored", "folder", PanelLayout::Preset::SideBySide );
        Value.panels_[0].tabs_ = { H.Tab( "p-1" ) };
        Value.panels_[1].tabs_ = { H.Tab( "p-2" ), Paper };
        const auto* Page = Manager->Add( Value );
        QVERIFY( Page && !Page->IsBuilt() );
        const auto Going = Value.panels_[1].id_;
        std::optional<ui::UnsavedItems> Answer;
        const auto Ask = [&] { Answer = Ui->AskLoss( Page->Id(), { Going }, "Stored", Main ); };
        auto Told = WithAnswers( Main, No, Ask );
        QVERIFY2( Told.count( "[물음]" ) == 1 && Told.contains( "1개" ) && !Answer, qPrintable( Told ) );
        Told = WithAnswers( Main, Yes, Ask );
        QVERIFY( Told.count( "[물음]" ) == 1 && Answer && *Answer == CmpPanel::UnsavedOf( Paper ) );
        auto Items = Ui->Setups();
        for( auto& Item : Items )
        {
            if( Item.id_ != Page->Id() ) continue;
            Item.closed_ = { { Going, {} } };
            Item.panels_.resize( 1 );
            Item.layout_ = PanelLayout::Make( PanelLayout::Preset::One, { Value.panels_[0].id_ } );
        }
        Told = ApplySetups( Main, Items, {}, No );
        QVERIFY2( Told.count( "[물음]" ) == 1 && Told.contains( "배치를 바꾸지 않았습니다" ), qPrintable( Told ) );
        QCOMPARE( Page->Capture().panels_.size(), 2 );
        QCOMPARE( Page->TabIds().size(), 3 );
        const auto Closed = Main->Tabs()->ClosedTabs().size();
        QCOMPARE( ApplySetups( Main, Items, *Answer ), QString() );
        QCOMPARE( Page->Capture().panels_.size(), 1 );
        QCOMPARE( Main->Tabs()->ClosedTabs().size(), Closed + 2 );
        QTest::qWait( 1000 );
        QCOMPARE( Counts(), Settled );
        QVERIFY( H.Drop( Page->Id() ) );
    }
    // 빠른 보기에서 고치던 문서는 그것이 덮던 탭이 앞에 올 때까지 열지 않는다. 그동안에도 저장하지 않은 것으로 센다.
    {
        auto Value = CWorkspaceManager::Blank( "Late", "folder", PanelLayout::Preset::SideBySide );
        Value.panels_[0].tabs_ = { H.Tab( "p-1" ) };
        Value.panels_[1].tabs_ = { H.Tab( "p-2" ), H.Tab( "p-1" ) };
        workspace::SetDetail( Value.panels_[0].tabs_[0], { { "type", "document" }, { "panel", Value.panels_[1].id_ }, { "at", Value.panels_[1].tabs_[1].id_ },
            { "view", QJsonObject{ { "session", QUuid::createUuid().toString( QUuid::Id128 ) }, { "location", workspace::EncodeLocation( H.Tab( "p-1/in-p-1.txt" ).location_ ) } } } } );
        const auto* Page = Manager->Add( Value );
        QVERIFY( Page );
        const auto Sign = [&] {
            for( const auto& Each : Ui->Entries() ) if( Each.id_ == Page->Id() ) return Each.badge_ == ui::workspace::Badge::Unsaved ? Each.badgeText_ : QString( "표시 없음" );
            return QString( "없음" );
        };
        const auto Kept = Sign();
        QVERIFY2( Kept.contains( '1' ), qPrintable( Kept ) );
        QVERIFY( Manager->Switch( Page->Id() ) && H.Ready() );
        QTest::qWait( 500 );
        QVERIFY( !H.Set()->Quick().view_ );
        QCOMPARE( Sign(), Kept );
        // 그 탭이 있는 패널을 닫으면 묻고, 버린 뒤에는 닫은 탭에 세션을 남기지 않는다.
        auto* First = H.At( 0 );
        const auto Tab = First->TabIds().value( 0 );
        const auto Only = PanelLayout::Make( PanelLayout::Preset::One, { H.At( 1 )->Id() } );
        QString Why;
        const auto Shut = [&] { Why = H.Set()->Reshape( Only, {}, { { First->Id(), {} } } ); };
        auto Told = WithAnswers( Main, No, Shut );
        QVERIFY2( Told.count( "[물음]" ) == 1 && Why.contains( "저장하지 않은" ), qPrintable( Told + '|' + Why ) );
        QVERIFY( H.Set()->Count() == 2 && First->KeepsDocument( 0 ) );
        Told = WithAnswers( Main, Yes, Shut );
        QVERIFY2( Told.count( "[물음]" ) == 1 && Why.isEmpty() && H.Set()->Count() == 1, qPrintable( Told + '|' + Why ) );
        const auto Clear = []( const workspace::TabState& Item ) { return workspace::DetailOf( Item ).isEmpty() && workspace::ViewerSessionOf( Item ).isEmpty(); };
        const auto& Closed = Main->Tabs()->ClosedTabs();
        const auto Found = std::ranges::find_if( Closed, [&]( const auto& Item ) { return Item.tab_.id_ == Tab; } );
        QVERIFY( Found != Closed.end() && Clear( Found->tab_ ) );
        const auto All = CWorkspaceManager::ClosedTabs( Value.panels_ );
        QVERIFY( All.size() == 3 && std::ranges::all_of( All, Clear ) );
        QTest::qWait( 1000 );
        QCOMPARE( H.At( 0 )->TabCount(), 2 );
        QVERIFY( Manager->Switch( Previous ) && H.Drop( Page->Id() ) );
    }
    // 서른두 개일 때도 하나를 지우고 하나를 만들 수 있다. 만들지 못하면 지우지도 않는다.
    QStringList Fillers;
    while( Manager->Count() < CWorkspaceManager::MaxWorkspaces )
    {
        Fillers.append( H.Add( QString( "Fill %1" ).arg( Fillers.size() ), PanelLayout::Preset::One, { "p-1" } ) );
        QVERIFY( !Fillers.last().isEmpty() );
    }
    QString Newest;
    {
        ui::workspace::CWorkspaceSettingsPage Page;
        Page.SetLossQuestion( [&]( const QString& Workspace, const QStringList& Panels, const QString& Title ) { return Ui->AskLoss( Workspace, Panels, Title, Main ); } );
        Page.SetWorkspaces( Ui->Setups(), Fillers.last() );
        QString Told = "적용하지 않음";
        QObject::connect( &Page, &ui::workspace::CWorkspaceSettingsPage::workspacesApplied, Main,
            [&]( const QList<ui::workspace::WorkspaceSetup>& Items, const ui::UnsavedItems& Approved ) { Told = ApplySetups( Main, Items, Approved ); } );
        QVERIFY( Page.Remove() );
        ui::workspace::CreateRequest Request;
        Request.kind_ = ui::workspace::Template::Files;
        Request.name_ = "Newest";
        Request.icon_ = "folder";
        Page.Add( Request );
        Page.Apply();
        QCOMPARE( Told, QString() );
        QCOMPARE( Manager->Count(), CWorkspaceManager::MaxWorkspaces );
        QVERIFY( !Manager->Find( Fillers.takeLast() ) );
        QCOMPARE( Manager->Pages().last()->Name(), QString( "Newest" ) );
        Newest = Manager->Pages().last()->Id();
    }
    auto Items = Ui->Setups();
    auto& Broken = Items.last();
    Broken.id_ = CWorkspaceManager::NewId();
    Broken.name_ = "Broken";
    Broken.isNew_ = true;
    Broken.source_ = "missing";
    const auto Told = ApplySetups( Main, Items );
    QVERIFY2( Told.contains( "만들지 못했습니다" ) && Told.contains( "삭제하지 않았습니다" ), qPrintable( Told ) );
    QCOMPARE( Manager->Count(), CWorkspaceManager::MaxWorkspaces );
    QVERIFY( Manager->Find( Newest ) );
    for( const auto& Id : Fillers + QStringList{ Newest } ) QVERIFY( H.Drop( Id ) );
}

// 보기가 처음 숨는 순간에 Work 를 부른다.
class HideHook final : public QObject
{
  public:
    HideHook( QWidget* View, std::function<void()> Work ) : QObject( View ), work_( std::move( Work ) ) { View->installEventFilter( this ); }
    bool eventFilter( QObject* Object, QEvent* Event ) override
    {
        if( Event->type() == QEvent::Hide && work_ ) std::exchange( work_, {} )();
        return QObject::eventFilter( Object, Event );
    }

  private:
    std::function<void()> work_;
};

// 보관본이 없어진 깨끗한 문서에는 버릴 것이 없다. 탭, 패널, 워크스페이스 가운데 무엇과 함께 닫아도 되돌아오지 않는다.
// 보관본은 있는데 읽지 못하면 무엇이 들었는지 모르므로 닫지 않는다.
inline void CheckLostSessions( QMainUI* Main, WorkspaceHarness& H )
{
    auto* Manager = H.Manager();
    auto* Ui = TyStCommandMgr::GetInstance()->Bridge()->Workspaces();
    const auto Previous = H.Current();
    const auto Paper = [&]( const QString& Name, const QString& Session = {} ) {
        auto Result = H.Tab( Name );
        Result.provider_ = "hc.document";
        workspace::SetViewerSession( Result, Session.isEmpty() ? QUuid::createUuid().toString( QUuid::Id128 ) : Session );
        Result.view_["hc.document.dirty"] = false;
        return Result;
    };
    const auto Papers = [&] {
        int Count = 0;
        for( const auto* Page : Manager->Pages() )
            for( const auto& Panel : Page->Capture().panels_ )
                Count += int( std::ranges::count( Panel.tabs_, QString( "hc.document" ), &workspace::TabState::provider_ ) );
        return Count;
    };
    // 닫은 문서는 뷰어의 답을 기다리는 동안 창에 숨어 있다. 그것까지 없어진 뒤에 센다.
    const auto Settled = [&] {
        return QTest::qWaitFor( [&] {
            QCoreApplication::sendPostedEvents( nullptr, QEvent::DeferredDelete );
            return Main->findChildren<hc::document::DocumentTab*>( Qt::FindDirectChildrenOnly ).isEmpty();
        }, 25000 );
    };
    const auto Id = H.Add( "Lost", PanelLayout::Preset::OneAndTwo, { "l-1", "l-2", "l-3" } );
    auto* const Page = Manager->Find( Id );
    QVERIFY( Page );
    for( const auto* Name : { "l-1/a.txt", "l-1/b.txt", "l-1/c.txt", "l-1/d.txt", "l-3/root.txt" } ) QVERIFY( H.Put( H.Path( Name ), "synthetic" ) );
    auto Value = Page->Capture();
    Value.panels_[0].tabs_.append( Paper( "l-1/a.txt" ) );
    Value.panels_[0].tabs_.append( Paper( "l-1/b.txt" ) );
    Value.panels_[1].tabs_.append( Paper( "l-2/in-l-2.txt" ) );
    Value.panels_[2].tabs_.append( Paper( "l-3/in-l-3.txt" ) );
    Page->Prepare( Value );
    auto Closed = CWorkspaceManager::Blank( "Closed", "folder", PanelLayout::Preset::One );
    Closed.panels_[0].tabs_ = { H.Tab( "l-1" ), Paper( "l-1/c.txt" ) };
    const auto* Added = Manager->Add( Closed );
    QVERIFY( Added );
    const auto Stored = Added->Id();
    const auto Home = Manager->Find( Previous )->TabIds();
    QVERIFY( Manager->Switch( Id ) && H.Ready() );
    int Left = Papers();
    QCOMPARE( Left, 5 );

    // 탭. 보지 않은 것과 본 것.
    auto* A = H.At( 0 );
    for( const int At : { 1, 2 } )
    {
        const auto Tab = Value.panels_[0].tabs_[At].id_;
        if( At == 2 )
        {
            A->ActivateTab( A->FindTab( Tab ) );
            QTRY_VERIFY( A->Document() );
            const auto Seen = [&] { return A->Document()->CurrentState(); };
            QTRY_VERIFY_WITH_TIMEOUT( Seen() != CDocumentPage::State::Dormant && Seen() != CDocumentPage::State::Opening, 20000 );
        }
        A->RequestCloseTab( A->FindTab( Tab ) );
        QTRY_COMPARE_WITH_TIMEOUT( A->FindTab( Tab ), -1, 20000 );
        QVERIFY( Settled() );
        QCOMPARE( Papers(), --Left );
    }
    // 패널. 뷰어에 열어 둔 고치지 않은 문서도 함께 닫는다.
    const QPointer<CDocumentPage> Open = OpenPaper( H, 2, "root.txt", H.At( 1 ) );
    QVERIFY( Open );
    const auto Root = Open->Document()->Details().documentState_["recoveryRoot"].toString();
    QVERIFY( !Root.isEmpty() );
    QCOMPARE( Papers(), Left + 1 );
    QVERIFY( H.Set()->Close( H.At( 1 ) ) );
    QVERIFY( Settled() && !Open );
    QCOMPARE( Papers(), --Left );
    // 연 워크스페이스와 열지 않은 워크스페이스.
    for( const auto& Each : { Id, Stored } )
    {
        const auto Told = WithAnswers( Main, {}, [&] { Ui->Delete( Each ); Ui->FinishUndo(); } );
        QVERIFY2( Told.isEmpty(), qPrintable( Told ) );
        QVERIFY( !Manager->Find( Each ) );
        QVERIFY( Settled() );
        QCOMPARE( Papers(), --Left );
        QCOMPARE( H.Current(), Previous );
        QCOMPARE( Manager->Find( Previous )->TabIds(), Home );
    }
    QCOMPARE( Left, 0 );

    // 읽지 못한 보관본은 지운 워크스페이스 대신 지금 워크스페이스로 돌아오고 어디에 있는지 알린다.
    const auto Session = QUuid::createUuid().toString( QUuid::Id128 );
    const auto Damaged = Root + "/sessions/" + Session + ".json";
    QVERIFY( QDir().mkpath( Root + "/sessions" ) && H.Put( Damaged, "damaged" ) );
    const auto Remove = qScopeGuard( [&] { QFile::remove( Damaged ); } );
    auto Broken = CWorkspaceManager::Blank( "Damaged", "folder", PanelLayout::Preset::One );
    Broken.panels_[0].tabs_ = { H.Tab( "l-1" ), Paper( "l-1/d.txt", Session ) };
    Added = Manager->Add( Broken );
    QVERIFY( Added );
    const auto Told = WithAnswers( Main, {}, [&, Gone = Added->Id()] { Ui->Delete( Gone ); Ui->FinishUndo(); } );
    QVERIFY2( Told.isEmpty(), qPrintable( Told ) );
    QTRY_VERIFY_WITH_TIMEOUT( Papers() == 1 && Settled(), 40000 );
    const auto Notice = Main->statusBar()->currentMessage();
    QVERIFY2( Notice.contains( "d.txt" ) && Notice.contains( Manager->Current()->Name() ), qPrintable( Notice ) );
    auto* Back = H.Set()->Active();
    QVERIFY( Back->Document() );
    const QPointer<hc::document::DocumentTab> Kept = Back->Document()->Document();
    QVERIFY( Kept->HasChanges() );
    QTRY_VERIFY_WITH_TIMEOUT( !Kept->Running(), 20000 );
    QVERIFY( QFile::exists( Damaged ) && QFile::remove( Damaged ) );
    const auto Answer = Back->UnsavedOf( Back->CurrentTabIndex() );
    QCOMPARE( Back->CloseTabs( { Back->TabIds().value( Back->CurrentTabIndex() ) }, &Answer ), 1 );
    QTRY_VERIFY_WITH_TIMEOUT( !Kept, 20000 );
    QCOMPARE( Papers(), 0 );
    QCOMPARE( Manager->Find( Previous )->TabIds(), Home );
}

// 뷰어의 답을 받기 전에 문서나 화면이 바뀐다. 사용자가 보고 버리겠다고 한 것만 버리고 다른 워크스페이스의 화면은 건드리지 않는다.
inline void WorkspaceRepliesUi( QMainUI* Main, const QString& Which )
{
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    H.GuardDialogs();
    if( Which == "missing" ) { CheckLostSessions( Main, H ); return; }
    auto* Manager = H.Manager();
    const auto Yes = [] { return true; };
    const auto Pin = []( CQuickView* View ) { View->findChild<QtViewerSurface*>()->Pin(); return View->IsPinned(); };
    const auto Id = H.Add( "Replies", PanelLayout::Preset::OneAndTwo, { "q-1", "q-2", "q-3" } );
    auto* const Page = Manager->Find( Id );
    QVERIFY( Page );
    if( Which == "kept" )
    {
        // 첫 패널의 탭에는 아직 열지 않은 보관본이 있다. 그것이 덮던 탭은 뒤에 있다.
        auto Value = Page->Capture();
        Value.panels_[1].tabs_.append( H.Tab( "q-1" ) );
        workspace::SetDetail( Value.panels_[0].tabs_[0], { { "type", "document" }, { "panel", Value.panels_[1].id_ }, { "at", Value.panels_[1].tabs_[1].id_ },
            { "view", QJsonObject{ { "session", QUuid::createUuid().toString( QUuid::Id128 ) }, { "location", workspace::EncodeLocation( H.Tab( "q-1/in-q-1.txt" ).location_ ) } } } } );
        Page->Prepare( Value );
    }
    if( Which == "close" || Which == "fresh" )
    {
        auto Value = Page->Capture();
        Value.panels_[0].tabs_.append( H.Tab( "q-1" ) );
        Page->Prepare( Value );
    }
    const auto Other = Which == "switch" ? H.Add( "Other", PanelLayout::Preset::SideBySide, { "y-1", "y-2" } ) : QString{};
    QPointer<CQuickView> Calm;
    if( !Other.isEmpty() )
    {
        QVERIFY( Manager->Switch( Other ) && H.Ready() );
        QVERIFY( ( PreviewHand{ H, H.Set() } ).Open( H.At( 0 ), H.At( 1 ), "in-y-1.txt" ) );
        Calm = H.Set()->Quick().view_;
        QVERIFY( Calm && !Calm->HasChanges() );
    }
    QVERIFY( Manager->Switch( Id ) && H.Ready() );
    auto* const Set = H.Set();
    const PreviewHand Hand{ H, Set };
    const QPointer<CmpPanel> A = H.At( 0 ), B = H.At( 1 ), C = H.At( 2 );
    QString Why, Told;

    if( Which == "edit" )
    {
        // 버리겠다고 답한 뒤 보기가 숨는 순간에 더 고친다. 고친 것을 상태에서 본 뒤에 닫아도 그것은 답한 내용이 아니다.
        QVERIFY( Hand.Open( C, B, "in-q-3.txt" ) );
        const QPointer<CQuickView> View = Set->Quick().view_;
        QVERIFY( Pin( View ) && Hand.Edit( "first" ) );
        bool Wrote = false;
        new HideHook( View, [&] { Wrote = !Hand.Record().isEmpty() && Hand.Edit( "later" ); } );
        Told = WithAnswers( Main, Yes, [&] { Why = Set->Reshape( PanelLayout::Make( PanelLayout::Preset::SideBySide, { A->Id(), C->Id() } ), {}, { { B->Id(), {} } } ); } );
        QVERIFY2( Told.count( "[물음]" ) == 1 && Why.isEmpty(), qPrintable( Told + '|' + Why ) );
        QTRY_VERIFY( !B );
        QTest::qWait( 3000 );
        QVERIFY2( !Wrote || ( View && View->HasChanges() ), "답한 뒤에 고친 내용이 사라졌다" );
        QVERIFY2( Wrote || !View, "버린 미리 보기가 남았다" );
        // 버리겠다고 답하는 순간에 더 고친다. 그 편집이 상태에 나타났으면 다시 묻고, 아직이면 뷰어가 닫지 않는다. 어느 쪽이든 그대로 남는다.
        QVERIFY( Hand.Open( C, A, "in-q-3.txt" ) );
        const QPointer<CQuickView> Next = Set->Quick().view_;
        QVERIFY( Pin( Next ) && Hand.Edit( "second" ) );
        const auto Before = PanelState( H );
        const auto Only = [&] { Why = Set->Reshape( PanelLayout::Make( PanelLayout::Preset::One, { C->Id() } ), {}, { { A->Id(), C->Id() } } ); };
        int Asked = 0;
        Told = WithAnswers( Main, [&] { return ++Asked == 1 && Hand.Write( "third" ); }, Only );
        QVERIFY2( Asked >= 1 && Asked <= 2 && Why.contains( "저장하지 않은" ), qPrintable( Told + '|' + Why ) );
        QVERIFY( A && Next && Set->Quick().view_ == Next && Next->isVisible() );
        QCOMPARE( PanelState( H ), Before );
        QTRY_VERIFY( Hand.Record()["dirty"].toBool() && !Hand.Record()["saving"].toBool() );
        QTest::qWait( 500 );
        Told = WithAnswers( Main, Yes, Only );
        QVERIFY2( Told.count( "[물음]" ) == 1 && Why.isEmpty(), qPrintable( Told + '|' + Why ) );
        QTRY_VERIFY( !A && !Next );
        QCOMPARE( Set->Panels(), QList<CmpPanel*>{ C } );
    }
    if( Which == "undo" )
    {
        auto* Ui = TyStCommandMgr::GetInstance()->Bridge()->Workspaces();
        const auto Remembered = Main->Tabs()->ClosedTabs().size();
        const auto At = Manager->IndexOf( Id );
        QVERIFY( Hand.Open( C, B, "in-q-3.txt", true ) );
        const QPointer<CQuickView> View = Set->Quick().view_;
        QVERIFY( Pin( View ) && !View->HasChanges() );
        const auto Before = PanelState( H );
        const auto Stays = [&]() -> QString {
            if( Manager->IndexOf( Id ) != At || !Manager->Switch( Id ) ) return "워크스페이스가 없음";
            if( PanelState( H ) != Before ) return PanelState( H ).join( '\n' ) + "\n이전\n" + Before.join( '\n' );
            if( !View || Set->Quick().view_ != View || !View->isVisible() ) return "미리 보기가 없음";
            if( !QTest::qWaitFor( [&] { return View->HasChanges(); }, 5000 ) ) return "고친 것이 없음";
            if( !QTest::qWaitFor( [&] { return Hand.Ready(); }, 5000 ) ) return "미리 보기가 실패 화면이 됨";
            return Main->Tabs()->ClosedTabs().size() == Remembered ? QString{} : "닫은 탭에 적힘";
        };
        // 지운 뒤 되돌리기를 기다리는 동안 마지막 편집이 뷰어에 들어왔다. 화면이 아직 준비되지 않았어도 말없이 없애지도, 말없이 돌아오지도 않는다.
        Told = WithAnswers( Main, {}, [&] { Ui->Delete( Id ); } );
        QVERIFY2( Told.isEmpty(), qPrintable( Told ) );
        QVERIFY( !Manager->Find( Id ) && View && View->findChild<QtPluginViewerSurface*>() );
        QVERIFY( Hand.Write( "late" ) && !Hand.Ready() );
        Main->statusBar()->clearMessage();
        Ui->FinishUndo();
        const auto Notice = Main->statusBar()->currentMessage();
        Hand.Hold( false );
        QVERIFY2( Notice.contains( "Replies" ) && Notice.contains( "다시 표시했습니다" ) && Notice.contains( "in-q-3.txt" ), qPrintable( Notice ) );
        Why = Stays();
        QVERIFY2( Why.isEmpty(), qPrintable( Why ) );
        // 지우겠다고 답하는 순간에 더 고친 것도 버리지 않는다.
        int Asked = 0;
        Told = WithAnswers( Main, [&] { return ++Asked == 1 && Hand.Write( "later" ); }, [&] { Ui->Delete( Id ); } );
        QVERIFY2( Asked >= 1 && Asked <= 2, qPrintable( Told ) );
        Why = Stays();
        QVERIFY2( Why.isEmpty(), qPrintable( Why ) );
        // 설정 화면에서 지울 때도 같다.
        QTest::qWait( 500 );
        auto Items = Ui->Setups();
        QCOMPARE( Items.removeIf( [&]( const auto& Item ) { return Item.id_ == Id; } ), 1 );
        Asked = 0;
        Told = ApplySetups( Main, Items, {}, [&] { return ++Asked == 1 && Hand.Write( "latest" ); } );
        QVERIFY2( Asked >= 1 && Asked <= 2 && Told.contains( "삭제하지 않았습니다" ), qPrintable( Told ) );
        Why = Stays();
        QVERIFY2( Why.isEmpty(), qPrintable( Why ) );
        // 더 고치지 않으면 한 번 묻고 없앤다. 닫은 탭에는 폴더만 남는다.
        QTest::qWait( 500 );
        Told = WithAnswers( Main, Yes, [&] { Ui->Delete( Id ); } );
        QVERIFY2( Told.count( "[물음]" ) == 1, qPrintable( Told ) );
        QVERIFY( !Manager->Find( Id ) );
        QTRY_VERIFY( !View );
        QCOMPARE( Main->Tabs()->ClosedTabs().size(), Remembered + 3 );
        for( const auto& Item : Main->Tabs()->ClosedTabs() ) QVERIFY( !workspace::HoldsDocument( Item.tab_ ) );
        // 들어가기만 한 문서는 되돌리기가 끝나면 그대로 닫힌다.
        const auto Calmer = H.Add( "Calm", PanelLayout::Preset::SideBySide, { "y-3", "y-4" } );
        QVERIFY( Manager->Switch( Calmer ) && H.Ready() );
        QVERIFY( ( PreviewHand{ H, H.Set() } ).Open( H.At( 0 ), H.At( 1 ), "in-y-3.txt" ) );
        const QPointer<CQuickView> Quiet = H.Set()->Quick().view_;
        QVERIFY( Pin( Quiet ) && !Quiet->HasChanges() );
        Told = WithAnswers( Main, {}, [&] { Ui->Delete( Calmer ); Ui->FinishUndo(); } );
        QVERIFY2( Told.isEmpty(), qPrintable( Told ) );
        QVERIFY( !Manager->Find( Calmer ) );
        QTRY_VERIFY( !Quiet );
    }
    if( Which == "refused" )
    {
        // 다시 쓰는 뷰어는 문서를 명령으로 연다. 그 뒤에 거절된 명령을 여는 데 실패한 것으로 보면 고치던 화면이 없어지고, 그 문서를 묻지도 않고 버린다.
        auto* Ui = TyStCommandMgr::GetInstance()->Bridge()->Workspaces();
        QVERIFY( Hand.Open( C, B, "in-q-3.txt" ) );
        QVERIFY( H.Run( "hc.viewer.close" ) );
        QTRY_VERIFY( !Set->Quick().view_ );
        QVERIFY( Hand.Open( C, B, "in-q-3.txt", true ) );
        const QPointer<CQuickView> View = Set->Quick().view_;
        QVERIFY( Pin( View ) && Hand.Edit( "first" ) );
        const auto Refuse = [&]() -> QString {
            const auto Sent = Hand.Viewer()->SendDocument( { { "action", "close" }, { "documentId", Hand.Record()["documentId"] } } );
            if( !Sent.HasValue() || !QTest::qWaitFor( [&] { return Hand.Viewer()->Details().HasDocumentState( Sent.Value() ); }, 5000 ) ) return "답이 없음";
            const auto Error = Hand.Viewer()->Details().commandError_;
            return Error ? QString::fromStdString( Error->code_ ) : "거절하지 않음";
        };
        const auto Shown = [&] { return View && View->isVisible() && Hand.Ready() && View->Content() && View->HasChanges(); };
        // 화면이 준비되기 전에 거절된 것도 같다.
        Why = Refuse();
        QVERIFY2( Why.startsWith( "document-close-" ) && !Hand.Ready() && View->NeedsReply(), qPrintable( Why ) );
        Hand.Hold( false );
        QVERIFY2( QTest::qWaitFor( Shown, 5000 ), "준비되기 전에 거절된 명령 뒤에 미리 보기가 실패 화면이 되었다" );
        Why = Refuse();
        QVERIFY2( Why.startsWith( "document-close-" ), qPrintable( Why ) );
        QTest::qWait( 500 );
        QVERIFY2( Shown(), "거절된 명령 뒤에 미리 보기가 실패 화면이 되었다" );
        // 지울 때 묻고, 그만두면 그대로다.
        Told = WithAnswers( Main, {}, [&] { Ui->Delete( Id ); } );
        QVERIFY2( Told.count( "[물음]" ) == 1 && Manager->Find( Id ) == Page && Shown(), qPrintable( Told ) );
        Told = WithAnswers( Main, Yes, [&] { Ui->Delete( Id ); } );
        QVERIFY2( Told.count( "[물음]" ) == 1 && !Manager->Find( Id ), qPrintable( Told ) );
        QTRY_VERIFY( !View );
    }
    if( Which == "kept" )
    {
        // 그 탭 위에 다른 문서를 미리 보며 고친다. 둘을 모두 버리고 패널을 닫으면 닫은 탭에는 폴더만 남는다.
        const auto Tab = A->TabIds().value( 0 );
        QTest::qWait( 500 );
        QVERIFY( !Set->Quick().view_ && A->KeepsDocument( 0 ) );
        QVERIFY( Hand.Open( B, A, "in-q-2.txt" ) && Hand.Edit( "other" ) );
        QVERIFY( A->KeepsDocument( 0 ) );
        Told = WithAnswers( Main, Yes, [&] { Why = Set->Reshape( PanelLayout::Make( PanelLayout::Preset::One, { C->Id() } ), {}, { { B->Id(), C->Id() }, { A->Id(), {} } } ); } );
        QVERIFY2( Told.count( "[물음]" ) == 1 && Why.isEmpty(), qPrintable( Told + '|' + Why ) );
        QTRY_VERIFY( !A && !B );
        const auto& Closed = Main->Tabs()->ClosedTabs();
        const auto Found = std::ranges::find_if( Closed, [&]( const auto& Item ) { return Item.tab_.id_ == Tab; } );
        QVERIFY( Found != Closed.end() );
        QVERIFY2( workspace::DetailOf( Found->tab_ ).isEmpty() && !workspace::HoldsDocument( Found->tab_ ), "버린 보관본이 닫은 탭에 남았다" );
        Main->Tabs()->Reopen( int( Found - Closed.begin() ) );
        QTest::qWait( 2000 );
        QCOMPARE( C->TabCount(), 4 );
        for( int Index = 0; Index < C->TabCount(); ++Index ) QVERIFY( !C->IsToolTab( Index ) && !C->KeepsDocument( Index ) );
        QVERIFY( !Set->Quick().view_ );
    }
    if( Which == "switch" )
    {
        // 고친 것이 아직 상태에 나타나지 않은 채로 배치를 바꾸고, 뷰어가 답하기 전에 다른 워크스페이스로 간다.
        QVERIFY( Hand.Open( C, B, "in-q-3.txt" ) );
        const QPointer<CQuickView> Late = Set->Quick().view_;
        QVERIFY( Pin( Late ) && Hand.Write( "late" ) && !Late->HasChanges() );
        // 기다리는 동안에는 끝내지 않는다. 다른 워크스페이스로 가는 것은 막지 않는다.
        bool Waited = false, Shut = true;
        QTimer::singleShot( 0, Main, [&] { Waited = CmpPanel::Settling(); Manager->Switch( Other ); Shut = Main->close(); } );
        Told = WithAnswers( Main, {}, [&] { Why = Set->Reshape( PanelLayout::Make( PanelLayout::Preset::SideBySide, { A->Id(), B->Id() } ), {}, { { C->Id(), A->Id() } } ); } );
        QVERIFY2( Told.isEmpty() && Why.contains( "in-q-3.txt" ), qPrintable( Told + '|' + Why ) );
        QVERIFY( Waited && !Shut && Main->isVisible() && !CmpPanel::Settling() );
        QCOMPARE( H.Current(), Other );
        QTest::qWait( 3000 );
        const auto& Near = H.Set()->Quick();
        QVERIFY2( Calm && Near.view_ == Calm && Near.source_ == H.At( 0 ) && Near.panel_ == H.At( 1 ) && Calm->isVisible() && !Calm->HasChanges(), "다른 워크스페이스의 빠른 보기가 바뀌었다" );
        QVERIFY( Manager->Switch( Id ) );
        QTRY_VERIFY2( Late && Set->Quick().view_ == Late && Late->isVisible() && Late->HasChanges(), "고친 문서가 원래 자리에 없다" );
        QVERIFY( A && B && C && Set->Panels() == ( QList<CmpPanel*>{ A, B, C } ) && B->isAncestorOf( Late ) );
    }
    if( Which == "close" )
    {
        // 패널을 닫으며 빠른 보기의 답을 기다리는 동안 앞 탭이 없어진다. 없어진 자리를 읽지 않고, 남은 탭은 그대로 둔다.
        const auto Ids = A->TabIds();
        QCOMPARE( Ids.size(), 2 );
        A->ActivateTab( 1 );
        QVERIFY2( H.Ready(), qPrintable( H.Where() ) );
        QVERIFY( Hand.Open( C, A, "in-q-3.txt" ) );
        const QPointer<CQuickView> View = Set->Quick().view_;
        QVERIFY( Pin( View ) && !View->HasChanges() );
        bool Waited = false, Closed = true;
        int Gone = 0;
        QTimer::singleShot( 0, Main, [&] { Waited = CmpPanel::Settling(); Gone = A->CloseTabs( { Ids[0] } ); } );
        Told = WithAnswers( Main, {}, [&] { Closed = Set->Close( A ); } );
        QVERIFY2( Told.isEmpty(), qPrintable( Told ) );
        QVERIFY( Waited && Gone == 1 && !Closed && A );
        QCOMPARE( Set->Panels(), ( QList<CmpPanel*>{ A, B, C } ) );
        QCOMPARE( A->TabIds(), QStringList{ Ids[1] } );
        QTRY_VERIFY( !View );
        QVERIFY2( H.Ready(), qPrintable( H.Where() ) );
        // 그 사이에 바뀐 것이 없으면 닫힌다.
        QVERIFY( Set->Close( A ) );
        QTRY_VERIFY( !A );
        QCOMPARE( Set->Panels(), ( QList<CmpPanel*>{ B, C } ) );
    }
    if( Which == "fresh" )
    {
        auto* Application = environment::EnvironmentApplication::Shared();
        const auto Fake = std::dynamic_pointer_cast<FakeRegistryBackend>( Application->Backend() );
        QVERIFY( Fake );
        const auto User = environment::EnvironmentLocation( environment::Scope::User, Application->CallerSid() );
        const auto Clean = qScopeGuard( [&] {
            for( auto* Item : Main->findChildren<CEnvironmentDetailView*>() ) Item->Editor()->Discard();
            (void)Fake->DeleteValue( User, "SYNTHETIC_FRESH" );
            Application->Refresh();
        } );
        QCOMPARE( Fake->Write( User, environment::EncodeEnvironmentValue( { L"SYNTHETIC_FRESH", L"before", environment::ValueType::String, environment::Scope::User } ) ), quint32( 0 ) );
        // 닫을 패널의 앞 탭은 환경 변수 상세가 덮는다. 뒤 탭의 파일은 옆 패널에 미리 보며 들어가기만 한다.
        PanelHarness::Activate( A );
        PanelHarness::Activate( C );
        QVERIFY( H.Run( "hc.navigate.systemEnvironment" ) );
        QTRY_VERIFY( C->EnvironmentView() );
        auto* List = C->EnvironmentView();
        List->Refresh();
        QTRY_VERIFY( !List->Session()->Pending() );
        List->Select( "SYNTHETIC_FRESH" );
        QTRY_VERIFY( List->Current() && List->Current()->name_ == "SYNTHETIC_FRESH" );
        QVERIFY( H.Run( "hc.systemEnvironment.edit" ) );
        QTRY_VERIFY( qobject_cast<CEnvironmentDetailView*>( A->GetFocusView( 0 ) ) );
        const QPointer<CEnvironmentDetailView> Detail = qobject_cast<CEnvironmentDetailView*>( A->GetFocusView( 0 ) );
        const QPointer<QLineEdit> Field = Detail->Editor()->findChild<QLineEdit*>( "hc.environment.text" );
        QVERIFY( Field );
        QTRY_COMPARE( Field->text(), QString( "before" ) );
        const auto Enter = [&] {
            A->ActivateTab( 1 );
            return H.Loaded( A ) && Hand.Open( A, B, "in-q-1.txt" ) && Pin( Set->Quick().view_ ) && !Set->Quick().view_->HasChanges() && Set->Quick().view_->NeedsReply() && !Detail->CaptureDraft();
        };
        bool Waited = false;
        const auto During = [&]( const std::function<void()>& Change ) {
            Waited = false;
            QTimer::singleShot( 0, Main, [&Waited, Change] { Waited = CmpPanel::Settling(); Change(); } );
        };
        const auto Only = [&] { Why = Set->Reshape( PanelLayout::Make( PanelLayout::Preset::SideBySide, { B->Id(), C->Id() } ), {}, { { A->Id(), {} } } ); };

        // 답을 기다리는 동안 새로 열린 탭은 닫겠다고 한 것이 아니다.
        QVERIFY( Enter() );
        During( [&] { A->InsertTab( H.Tab( "q-2" ), A->TabCount(), false ); } );
        Told = WithAnswers( Main, {}, Only );
        QVERIFY2( Waited && Told.isEmpty() && Why.contains( "그 사이에 패널이 바뀌어" ), qPrintable( Told + '|' + Why ) );
        QVERIFY( A && Detail && A->TabCount() == 3 );
        QCOMPARE( Set->Panels(), ( QList<CmpPanel*>{ A, B, C } ) );

        // 되돌리기가 끝나 지우는 동안 고친 값이 있으면 워크스페이스를 다시 보인다.
        auto* Ui = TyStCommandMgr::GetInstance()->Bridge()->Workspaces();
        QTRY_VERIFY( !Set->Quick().view_ );
        QVERIFY( Enter() );
        Told = WithAnswers( Main, {}, [&] {
            Ui->Delete( Id );
            During( [&] { Field->setText( "undone" ); } );
            Ui->FinishUndo();
        } );
        const auto Notice = Main->statusBar()->currentMessage();
        QVERIFY2( Waited && Told.isEmpty() && Notice.contains( "다시 표시했습니다" ) && Notice.contains( "삭제하지 않았습니다" ), qPrintable( Told + '|' + Notice ) );
        QVERIFY( Manager->Find( Id ) == Page && Manager->Switch( Id ) );
        QVERIFY( Detail && Field && Field->text() == "undone" && Detail->CaptureDraft() );
        QVERIFY( !Set->Quick().view_ );
        Detail->Editor()->Discard();
        QTRY_VERIFY( !Detail->CaptureDraft() );

        // 배치를 바꾸는 동안 고친 값은 묻고, 남기겠다고 하면 그대로다. 버리겠다고 하면 닫는다.
        QVERIFY( Enter() );
        During( [&] { Field->setText( "after" ); } );
        Told = WithAnswers( Main, {}, Only );
        QVERIFY2( Waited && Told.count( "[물음]" ) == 1 && Why.contains( "저장하지 않은" ), qPrintable( Told + '|' + Why ) );
        QVERIFY( A && Detail && Field && Field->text() == "after" && Detail->CaptureDraft() );
        QCOMPARE( A->TabCount(), 3 );
        Told = WithAnswers( Main, Yes, Only );
        QVERIFY2( Told.count( "[물음]" ) == 1 && Why.isEmpty(), qPrintable( Told + '|' + Why ) );
        QTRY_VERIFY( !A && !Detail );
        QCOMPARE( Set->Panels(), ( QList<CmpPanel*>{ B, C } ) );
        QCOMPARE( registry::RegistryValueCodec::DecodeText( Fake->Read( User, "SYNTHETIC_FRESH" ).value ).text, QString( "before" ) );
    }
    for( const auto* Name : { "q-1", "q-2", "q-3" } )
    {
        QFile File( H.Path( QString( "%1/in-%1.txt" ).arg( Name ) ) );
        QVERIFY( File.open( QIODevice::ReadOnly ) );
        QCOMPARE( File.readAll(), QByteArray( "synthetic" ) );
    }
}

// 바뀌면 스스로 저장한다. 파일에 적힌 것이 화면과 같고, 잇달아 바뀌어도 몇 번만 쓴다.
inline void WorkspaceStoreUi( QMainUI* Main, const std::function<bool( const QString&, const QString& )>& Book )
{
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Manager = H.Manager();
    auto* Writer = Main->findChild<workspace::SessionWriter*>( "hc.sessionWriter" );
    QVERIFY( Writer );
    QSignalSpy Saved( Writer, &workspace::SessionWriter::saved );
    const auto Read = [] {
        settings::JsonStore Store( settings::WorkspaceSettings().FileName() );
        return workspace::LoadSession( Store );
    };
    const auto Quiet = [&] {
        for( int Before = -1; Before != Saved.count(); ) { Before = int( Saved.count() ); QTest::qWait( 2600 ); }
    };
    const auto Same = [&]( QString& Problem ) {
        workspace::Session Now;
        Manager->Capture( Now );
        const auto Disk = Read();
        if( Disk.damaged_ || !Disk.writable_ ) { Problem = "읽지 못함 " + Disk.error_; return false; }
        if( Disk.state_.workspaces_.size() != Now.workspaces_.size() || Disk.state_.current_ != Now.current_ ) { Problem = "수나 지금 것이 다름"; return false; }
        for( int Index = 0; Index < Now.workspaces_.size(); ++Index )
        {
            const auto &A = Now.workspaces_[Index], &B = Disk.state_.workspaces_[Index];
            Problem = B.name_;
            if( A.id_ != B.id_ || A.name_ != B.name_ || A.icon_ != B.icon_ || A.layout_.Encode() != B.layout_.Encode() || A.activePanel_ != B.activePanel_ || A.target_ != B.target_
                || A.panels_.size() != B.panels_.size() ) return false;
            for( int Panel = 0; Panel < A.panels_.size(); ++Panel )
            {
                const auto &C = A.panels_[Panel], &D = B.panels_[Panel];
                if( C.id_ != D.id_ || C.name_ != D.name_ || C.active_ != D.active_ || C.tabs_.size() != D.tabs_.size() ) return false;
                for( int Tab = 0; Tab < C.tabs_.size(); ++Tab )
                    if( C.tabs_[Tab].id_ != D.tabs_[Tab].id_ || C.tabs_[Tab].location_ != D.tabs_[Tab].location_ || C.tabs_[Tab].name_ != D.tabs_[Tab].name_ || C.tabs_[Tab].color_ != D.tabs_[Tab].color_ ) return false;
            }
        }
        return true;
    };
    QString Problem;
    const auto Second = H.Add( "두 번째", PanelLayout::Preset::OneAndTwo, { "s-1", "s-2", "s-3" } );
    const auto Third = H.Add( "세 번째", PanelLayout::Preset::One, { "t-1" } );
    QVERIFY( !Second.isEmpty() && !Third.isEmpty() );
    Manager->SetLook( Third, "이름 바꿈", "terminal" );
    QVERIFY( Manager->Switch( Second ) );
    QVERIFY( H.Ready() );
    H.At( 1 )->RenameTab( 0, "붙인 이름", 2 );
    H.Set()->Pin( H.At( 2 ) );
    QVERIFY( Main->SaveWorkspace() );
    QVERIFY2( Same( Problem ), qPrintable( Problem ) );
    Quiet();
    QVERIFY2( Same( Problem ), qPrintable( Problem ) );

    // 바꾼 뒤 저장까지 걸리는 시간.
    Saved.clear();
    QElapsedTimer Clock;
    Clock.start();
    H.At( 0 )->RenameTab( 0, "시간 재기", 1 );
    QTRY_VERIFY_WITH_TIMEOUT( Saved.count() > 0, 5000 );
    const auto Wait = Clock.elapsed();
    QVERIFY2( Same( Problem ), qPrintable( Problem ) );
    QVERIFY2( Wait < 1500, qPrintable( QString::number( Wait ) ) );
    // 2초 동안 마흔 번 바꾼다.
    Quiet();
    Saved.clear();
    for( int Index = 0; Index < 40; ++Index )
    {
        H.At( 0 )->RenameTab( 0, QString( "이름 %1" ).arg( Index ), Index % 5 );
        QTest::qWait( 50 );
    }
    Quiet();
    qint64 Time = 0, Bytes = 0;
    for( const auto& Each : Saved ) { Time = std::max( Time, Each[0].toLongLong() ); Bytes = Each[1].toLongLong(); }
    qInfo().noquote() << QString( "저장까지 %1 ms, 2초 동안 40번 바꿨을 때 %2번 씀, 한 번에 %3바이트, 가장 긴 쓰기 %4 ms" ).arg( Wait ).arg( Saved.count() ).arg( Bytes ).arg( Time / 1000.0, 0, 'f', 1 );
    QVERIFY2( Same( Problem ), qPrintable( Problem ) );
    QVERIFY2( Saved.count() <= 8, qPrintable( QString::number( Saved.count() ) ) );
    // 가만히 있으면 쓰지 않는다.
    Saved.clear();
    QTest::qWait( 5000 );
    QCOMPARE( Saved.count(), 0 );

    // 정한 탭만 여는 워크스페이스는 뒤에 연 탭도 저장하지만 켤 때는 정한 것만 쓴다.
    auto* Page = Manager->Find( Second );
    Page->SetFixed( true );
    const auto Fixed = H.At( 0 )->TabIds();
    QVERIFY( H.At( 0 )->AddTabOrTell() );
    QCOMPARE( H.At( 0 )->TabCount(), 2 );
    QVERIFY( Main->SaveWorkspace() );
    const auto Disk = Read();
    const auto Start = workspace::AtStartup( Disk.state_.workspaces_[1] );
    QCOMPARE( Disk.state_.workspaces_[1].panels_[0].tabs_.size(), 2 );
    QCOMPARE( Start.panels_[0].tabs_.size(), 1 );
    QCOMPARE( Start.panels_[0].tabs_[0].id_, Fixed[0] );

    // 열지 않은 워크스페이스에서 '정한 탭만'만 바꿔도 저장한다. 탭이 넘치는 배치는 바꾸지 않고 알린다.
    auto* Ui = TyStCommandMgr::GetInstance()->Bridge()->Workspaces();
    auto Crowded = CWorkspaceManager::Blank( "Crowded", "folder", PanelLayout::Preset::SideBySide );
    for( int Index = 0; Index < 65; ++Index ) Crowded.panels_[Index < 63 ? 0 : 1].tabs_.append( H.Tab( "s-1" ) );
    const auto* Full = Manager->Add( Crowded );
    QVERIFY( Full && !Full->IsOpened() );
    Quiet();
    Saved.clear();
    auto Setups = Ui->Setups();
    auto& Last = Setups.last();
    QCOMPARE( Last.id_, Full->Id() );
    Last.fixed_ = true;
    Ui->ApplySetups( Setups );
    QTRY_VERIFY_WITH_TIMEOUT( Saved.count() > 0, 3000 );
    QCOMPARE( int( Read().state_.workspaces_.last().startup_ ), int( workspace::Startup::Fixed ) );
    const auto Shrink = [&]( const QString& Id ) {
        auto Items = Ui->Setups();
        for( auto& Item : Items )
        {
            if( Item.id_ != Id ) continue;
            const auto Ids = Item.layout_.Ids();
            for( int Index = 1; Index < Ids.size(); ++Index ) Item.closed_.append( { Ids[Index], Ids[0] } );
            Item.panels_.resize( 1 );
            Item.layout_ = PanelLayout::Make( PanelLayout::Preset::One, { Ids[0] } );
        }
        return ApplySetups( Main, Items );
    };
    QVERIFY( Shrink( Full->Id() ).contains( "65" ) );
    QCOMPARE( Full->Capture().panels_.size(), 2 );
    QCOMPARE( Full->TabIds().size(), 65 );
    CheckLiveReshape( Main, H );
    if( QTest::currentTestFailed() ) return;
    CheckShutTogether( Main, H );
    if( QTest::currentTestFailed() ) return;
    CheckCovers( Main, H, Book );
    if( QTest::currentTestFailed() ) return;
    CheckApprovals( Main, H );
    if( QTest::currentTestFailed() ) return;
    CheckPaperCopies( H );
    if( QTest::currentTestFailed() ) return;

    // Windows 가 끝날 때 탭 백 개를 저장하는 데 걸리는 시간. 한 번 막혀도 정말 끝날 때 다시 쓴다.
    auto Hundred = CWorkspaceManager::Blank( "Hundred", "folder", PanelLayout::Preset::Four );
    for( int Index = 0; Index < 100; ++Index ) Hundred.panels_[Index % 4].tabs_.append( H.Tab( "s-2" ) );
    const auto* Big = Manager->Add( Hundred );
    QVERIFY( Big && Manager->Switch( Big->Id() ) && H.Ready() );
    QVERIFY( Shrink( Big->Id() ).contains( "75" ) );
    QCOMPARE( H.Set()->Count(), 4 );
    QCOMPARE( Big->TabIds().size(), 100 );
    Quiet();
    const auto Message = [&]( UINT Kind, WPARAM Value ) {
        MSG Native{ reinterpret_cast<HWND>( Main->winId() ), Kind, Value };
        qintptr Result = 0;
        QElapsedTimer Time;
        Time.start();
        (void)static_cast<QAbstractNativeEventFilter*>( Main )->nativeEventFilter( "windows_generic_MSG", &Native, &Result );
        return Time.elapsed();
    };
    H.At( 0 )->RenameTab( 0, "끝나기 직전", 1 );
    const auto Ending = Message( WM_QUERYENDSESSION, 0 );
    QVERIFY2( Same( Problem ), qPrintable( Problem ) );
    (void)Message( WM_ENDSESSION, 0 );
    {
        QLockFile Lock( settings::WorkspaceSettings().FileName() + ".lock" );
        Lock.setStaleLockTime( 0 );
        H.At( 0 )->RenameTab( 0, "막혔을 때", 1 );
        QVERIFY( Lock.tryLock( 1000 ) );
        const auto Blocked = Message( WM_QUERYENDSESSION, 0 );
        QVERIFY2( Blocked < 3200, qPrintable( QString::number( Blocked ) ) );
        QVERIFY( !Same( Problem ) );
        Lock.unlock();
        const auto Again = Message( WM_ENDSESSION, 1 );
        QVERIFY2( Same( Problem ), qPrintable( Problem ) );
        (void)Message( WM_ENDSESSION, 0 );
        qInfo().noquote() << QString( "Windows 종료: 워크스페이스 %1개 · 탭 %2개 저장 %3 ms, 막혔을 때 %4 ms, 다시 쓰기 %5 ms" )
            .arg( Manager->Count() ).arg( Manager->TabIds().size() ).arg( Ending ).arg( Blocked ).arg( Again );
    }
    QVERIFY2( Ending < 1000, qPrintable( QString::number( Ending ) ) );
}

// 끝낼 때 끊기는 일은 어느 워크스페이스의 것이든 한 번만 묻는다. '보기'는 그곳으로 가고 끝내기를 그만둔다.
inline void WorkspaceQuitUi( QMainUI* Main )
{
    using namespace operations;
    using namespace storage;
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Manager = H.Manager();
    auto* Jobs = TyStCommandMgr::GetInstance()->Bridge()->FileJobs();
    H.GuardDialogs();
    const auto Second = H.Add( "Second", PanelLayout::Preset::SideBySide, { "q-1", "q-2" } );
    QVERIFY( H.Put( H.Path( "q-1/next.txt" ), "next" ) );
    QVERIFY( Manager->Switch( Second ) );
    QVERIFY( H.Ready() );
    bool Refilled = false;
    const bool Last = qApp->quitOnLastWindowClosed();
    qApp->setQuitOnLastWindowClosed( false );
    const auto Restore = qScopeGuard( [&] {
        if( !Main->isVisible() ) Main->show();
        qApp->setQuitOnLastWindowClosed( Last );
    } );
    int Asked = 0;
    QStringList Pressed;
    // 지울지 묻고 답을 기다리는 작업. 끝내면 취소된다.
    const auto Submit = [&]( const QString& Name ) {
        Locator At{ LocatorKind::Local, QDir::toNativeSeparators( H.Path( Name ) ).toStdString() };
        auto Reader = MakeNativeReadProvider( At.kind_ );
        auto Entry = Reader->Resolve( At, {} ).get();
        if( !Entry.HasValue() ) return Result<JobHandle>( Entry.Failure() );
        FileOperationRequest Request;
        Request.operation_ = operations::FileOperation::Delete;
        Request.sources_.push_back( { Entry.Value(), Reader, MakeNativeWritableStorage( At.kind_, Reader ) } );
        return Jobs->Submit( std::move( Request ), {} );
    };
    // 물음이 뜨면 그 단추를 누른다. 다른 창이 뜨면 닫고 실패로 센다.
    const auto Close = [&]( const QString& Press ) {
        QTimer Watch;
        QElapsedTimer Time;
        Time.start();
        Pressed.clear();
        QPointer<QDialog> Before;
        QObject::connect( &Watch, &QTimer::timeout, Main, [&] {
            auto* Dialog = SettledDialog( Before );
            if( !Dialog ) return;
            Asked += Dialog->objectName() == "hc.quit" ? 1 : 100;
            // 빈 이름으로 찾으면 아무 단추나 나온다.
            const QPointer<QAbstractButton> Button = Press.isEmpty() ? nullptr : Dialog->findChild<QAbstractButton*>( Press );
            const QPointer<QDialog> Shown = Dialog;
            const auto Now = QString( "%1 ms %2/%3 단추 %4 보임 %5" ).arg( Time.elapsed() ).arg( Dialog->objectName() ).arg( quintptr( Dialog ), 0, 16 )
                .arg( !Button ? "없음" : Button->isEnabled() ? "켜짐" : "꺼짐" ).arg( Dialog->isVisible() );
            if( Button ) Button->click();
            else Dialog->reject();
            Pressed.append( Now + QString( " → 결과 %1 보임 %2" ).arg( Shown ? Shown->result() : -1 ).arg( Shown && Shown->isVisible() ) );
        } );
        Watch.start( 100 );
        return Main->close();
    };
    // 끊길 일이 없으면 묻지 않는다.
    QVERIFY( Close( {} ) );
    QCOMPARE( Asked, 0 );
    QVERIFY( !Main->isVisible() );
    Main->show();
    Main->activateWindow();
    QVERIFY( QTest::qWaitForWindowActive( Main ) );
    QCOMPARE( H.Current(), Second );

    // 작업공간을 저장하지 못하면 닫기를 멈추고 묻는다. 그만두면 아무것도 바뀌지 않는다.
    {
        QLockFile Lock( settings::WorkspaceSettings().FileName() + ".lock" );
        Lock.setStaleLockTime( 0 );
        int Told = 0;
        const auto Answer = [&]( const QString& Text ) {
            QTimer Watch;
            QPointer<QDialog> Before;
            QObject::connect( &Watch, &QTimer::timeout, Main, [&] {
                auto* Dialog = SettledDialog( Before );
                if( !Dialog ) return;
                if( Dialog->objectName() != "hc.saveFailed" ) { Told += 100; Dialog->reject(); return; }
                if( ++Told == 1 ) H.Capture( "save-failed" );
                // 다시 시도하기 전에 까닭이 풀린다.
                if( Text.startsWith( "다시" ) ) Lock.unlock();
                for( auto* Button : Dialog->findChildren<QAbstractButton*>() ) if( Button->text().startsWith( Text ) ) { Button->click(); return; }
                Told += 1000;
                Dialog->reject();
            } );
            Watch.start( 100 );
            return Main->close();
        };
        const auto Hold = [&]( const QString& Name ) {
            H.At( 0 )->RenameTab( 0, Name, 1 );
            Told = 0;
            return Lock.tryLock( 3000 );
        };
        QVERIFY( Hold( "하나" ) );
        QVERIFY( !Answer( "취소" ) );
        QCOMPARE( Told, 1 );
        QVERIFY( Main->isVisible() && !Jobs->IsClosing() );
        Told = 0;
        QVERIFY( Answer( "다시 시도" ) );
        QCOMPARE( Told, 1 );
        QVERIFY( !Main->isVisible() );
        Main->show();
        QVERIFY( Hold( "둘" ) );
        // 그래도 끝내겠다고 하면 닫는 동안 다시 묻지 않는다.
        QVERIFY( Answer( "그래도" ) );
        QCOMPARE( Told, 1 );
        QVERIFY( !Main->isVisible() );
        Lock.unlock();
        QVERIFY( Main->SaveWorkspace() );
        Main->show();
        Main->activateWindow();
        QVERIFY( QTest::qWaitForWindowActive( Main ) );
        QCOMPARE( H.Current(), Second );
    }

    // 보관할 수 없는 문서가 여럿이면 한 창에 모아 한 번 묻는다. 트레이에 숨길 때는 묻지도 닫지도 않는다.
    {
        auto& Settings = settings::AppSettings();
        const auto Before = Settings.Object();
        const auto Back = qScopeGuard( [&] {
            Settings.Replace( Before );
            Settings.Commit();
        } );
        auto General = Settings.Read( settings::Section::General ).toObject();
        // 다시 켤 때 탭을 열지 않으면 보관해도 열 곳이 없다.
        General["restoreWorkspace"] = false;
        QVERIFY( Settings.Put( settings::Section::General, General ) && Settings.Commit() );
        auto* Host = TyStCommandMgr::GetInstance()->Bridge()->Viewers();
        const auto Viewer = [&]( CPanelSet* Set ) -> QtPluginViewerSurface* {
            for( auto* Panel : Set->Panels() )
                if( auto* Quick = qobject_cast<CQuickView*>( Panel->GetFocusView( Panel->CurrentTabIndex() ) ) ) return Quick->findChild<QtPluginViewerSurface*>();
            return nullptr;
        };
        const auto Record = []( QtPluginViewerSurface* View ) { return View ? View->Details().documentState_["documents"].toArray().at( 0 ).toObject() : QJsonObject{}; };
        const auto Open = [&]( const QString& Name ) {
            if( !H.OpenPreview( 0, Name ) || !static_cast<const SoloHarness&>( H ).Ready( 1 ) ) return false;
            auto* View = Viewer( H.Set() );
            return QTest::qWaitFor( [&] { return Record( View )["canSave"].toBool() && !Record( View )["loading"].toBool(); }, 20000 )
                && View->SendDocument( { { "action", "replaceText" }, { "documentId", Record( View )["documentId"] }, { "text", "edited" } } ).HasValue()
                && QTest::qWaitFor( [&] { return Record( View )["dirty"].toBool(); }, 5000 );
        };
        // 문서 탭은 열지 않은 워크스페이스에서도, 연 뒤 아직 보지 않았을 때도 고친 것만 한 번 나온다.
        {
            auto Value = CWorkspaceManager::Blank( "Papers", "folder", PanelLayout::Preset::One );
            Value.panels_[0].tabs_ = { H.Tab( "q-1" ) };
            for( const bool Dirty : { true, false } )
            {
                auto Paper = H.Tab( Dirty ? "q-1/dirty.txt" : "q-1/clean.txt" );
                Paper.provider_ = "hc.document";
                workspace::SetViewerSession( Paper, QUuid::createUuid().toString( QUuid::Id128 ) );
                Paper.view_["hc.document.dirty"] = Dirty;
                Value.panels_[0].tabs_.append( Paper );
            }
            const auto* Papers = Manager->Add( Value );
            QVERIFY( Papers );
            const auto Seen = [&] {
                QStringList Found;
                for( const auto& Item : TyStCommandMgr::GetInstance()->Bridge()->Workspaces()->Running( Papers->Id() ) ) Found.append( Item.title_ + " · " + Item.detail_ );
                return Found;
            };
            auto Found = Seen();
            QVERIFY2( Found.size() == 1 && Found[0].contains( "1개" ), qPrintable( Found.join( '\n' ) ) );
            QVERIFY( Manager->Switch( Papers->Id() ) && H.Ready() );
            Found = Seen();
            QVERIFY2( Found.size() == 1 && Found[0].contains( "1개" ) && Found[0].contains( "dirty.txt" ), qPrintable( Found.join( '\n' ) ) );
            QVERIFY( H.Drop( Papers->Id() ) );
            QVERIFY( Manager->Switch( Second ) && H.Ready() );

            // 설정 화면에서 지우면 거기서 이미 물었다. 고친 문서가 지금 패널의 탭으로 되돌아오지 않는다.
            auto Lost = CWorkspaceManager::Blank( "Lost", "folder", PanelLayout::Preset::One );
            Lost.panels_[0].tabs_ = { H.Tab( "q-1" ), H.Tab( "q-1/dirty.txt" ) };
            auto& Edited = Lost.panels_[0].tabs_[1];
            Edited.provider_ = "hc.document";
            workspace::SetViewerSession( Edited, QUuid::createUuid().toString( QUuid::Id128 ) );
            Edited.view_["hc.document.dirty"] = true;
            const auto* Added = Manager->Add( Lost );
            QVERIFY( Added );
            const auto Gone = Added->Id();
            auto* Ui = TyStCommandMgr::GetInstance()->Bridge()->Workspaces();
            auto Setups = Ui->Setups();
            QCOMPARE( Setups.removeIf( [&]( const auto& Item ) { return Item.id_ == Gone; } ), 1 );
            Ui->ApplySetups( Setups, CmpPanel::UnsavedOf( Edited ) );
            QVERIFY( !Manager->Find( Gone ) );
            QTest::qWait( 1000 );
            QVERIFY2( H.At( 0 )->TabCount() == 1 && H.At( 1 )->TabCount() == 1 && H.Model( 0 ) && H.Model( 1 ), qPrintable( H.Where() ) );
        }
        // 저장하지 않은 것이 있는 워크스페이스를 지우려다 그만두면 그대로 남고, 지우겠다고 하면 원본은 두고 닫는다.
        {
            const auto Delete = [&]( const QString& Id, const QString& Press ) {
                int Told = 0;
                QTimer Watch;
                QPointer<QDialog> Before;
                QObject::connect( &Watch, &QTimer::timeout, Main, [&] {
                    auto* Dialog = SettledDialog( Before );
                    if( !Dialog ) return;
                    Told += Dialog->objectName() == "hc.workspace.delete" ? 1 : 100;
                    H.Capture( "delete-unsaved" );
                    auto* Button = Press.isEmpty() ? nullptr : Dialog->findChild<QAbstractButton*>( Press );
                    if( Button ) Button->click();
                    else Dialog->reject();
                } );
                Watch.start( 100 );
                TyStCommandMgr::GetInstance()->Bridge()->Workspaces()->Delete( Id );
                return Told;
            };
            // 문서 탭은 뷰어가 고쳤다고 알린 바로 그때 지운다. 탭의 고침 표시는 조금 뒤에 바뀐다.
            const auto Fourth = H.Add( "Fourth", PanelLayout::Preset::SideBySide, { "q-5", "q-6" } );
            QVERIFY( Manager->Switch( Fourth ) );
            QVERIFY2( H.Ready() && H.Focus( 0, "in-q-5.txt" ), qPrintable( H.Where() ) );
            auto* Command = TyStCommandMgr::GetInstance()->Bridge()->Action( "hc.tab.openDocument" );
            QTRY_VERIFY( Command && Command->isEnabled() );
            QVERIFY( H.Run( "hc.tab.openDocument" ) );
            QTRY_VERIFY_WITH_TIMEOUT( H.At( 1 )->Document() && H.At( 1 )->Document()->CurrentState() == CDocumentPage::State::Open, 20000 );
            const QPointer<hc::document::DocumentTab> Paper = H.At( 1 )->Document()->Document();
            QVERIFY( Paper->Send( { { "action", "replaceText" }, { "text", "edited" } } ) );
            QVERIFY( QTest::qWaitFor( [&] { return Paper->Details().documentState_["documents"].toArray().at( 0 )["dirty"].toBool(); }, 5000 ) );
            const bool Marked = Paper->Dirty();
            QCOMPARE( Delete( Fourth, {} ), 1 );
            qInfo().noquote() << "문서 탭을 고치자마자 지움: 고침 표시" << ( Marked ? "있음" : "아직 없음" );
            QVERIFY( Manager->Find( Fourth ) && Paper );
            // 다음에 켤 때 탭을 열지 않으므로, 보관할 수 있는 문서도 끝내기 전에 묻는다. 그만두면 그대로 있다.
            Asked = 0;
            QVERIFY( !Close( {} ) );
            QCOMPARE( Asked, 1 );
            QVERIFY( Main->isVisible() && Paper && Paper->HasChanges() );
            // 버리고 끝내겠다고 답한 바로 뒤에 더 고쳤다. 그 답으로 끝내지 않고 다시 묻는다. 그만두면 작업도 끊지 않고, 새 작업도 받는다.
            {
                auto Busy = Submit( "q-6/in-q-6.txt" );
                QVERIFY2( Busy.HasValue(), Busy.HasValue() ? "" : Busy.Failure().code_.c_str() );
                QTRY_COMPARE( Jobs->Scheduler().Snapshot( Busy.Value().id_ ).Value().state_, JobState::WaitingForUser );
                QStringList Shown;
                quint64 Wrote = 0;
                QTimer Watch;
                QPointer<QDialog> Before;
                QObject::connect( &Watch, &QTimer::timeout, Main, [&] {
                    auto* Dialog = SettledDialog( Before );
                    if( !Dialog ) return;
                    const auto* Box = qobject_cast<QMessageBox*>( Dialog );
                    Shown.append( Box ? Box->text() : Dialog->objectName() );
                    auto* Quit = Shown.size() == 1 ? Dialog->findChild<QAbstractButton*>( "hc.quit.accept" ) : nullptr;
                    if( !Quit ) { Dialog->reject(); return; }
                    Wrote = Paper->Send( { { "action", "replaceText" }, { "text", "edited later" } } );
                    Quit->click();
                } );
                Watch.start( 100 );
                QVERIFY( !Main->close() );
                QTRY_VERIFY_WITH_TIMEOUT( Shown.size() >= 2 && !Main->property( "hc.viewer.closePending" ).toBool(), 20000 );
                Watch.stop();
                QVERIFY2( Wrote && Shown.size() == 2 && Shown[0] == "hc.quit" && Shown[1].contains( "in-q-5.txt" ), qPrintable( Shown.join( '|' ) ) );
                QVERIFY( Main->isVisible() && Paper && Paper->HasChanges() );
                QTRY_VERIFY_WITH_TIMEOUT( Paper->Running() && !Paper->Busy() && Paper->HasChanges(), 20000 );
                QCOMPARE( Jobs->Scheduler().Snapshot( Busy.Value().id_ ).Value().state_, JobState::WaitingForUser );
                QVERIFY( QFile::exists( H.Path( "q-6/in-q-6.txt" ) ) && !Jobs->IsClosing() );
                auto Next = Submit( "q-6/in-q-6.txt" );
                QVERIFY2( Next.HasValue(), Next.HasValue() ? "" : Next.Failure().code_.c_str() );
                for( const auto& Each : { Next.Value(), Busy.Value() } )
                {
                    Jobs->Scheduler().Cancel( Each.id_ );
                    QTRY_VERIFY( Each.completion_.wait_for( std::chrono::milliseconds( 0 ) ) == std::future_status::ready );
                }
                // 그만둔 끝내기의 답으로 끝내지 않는다. 다시 끝내면 처음부터 묻는다.
                Asked = 0;
                QVERIFY( !Close( {} ) );
                QCOMPARE( Asked, 1 );
                QVERIFY( Main->isVisible() && Paper && Paper->HasChanges() );
            }
            Asked = 0;
            QCOMPARE( Delete( Fourth, "hc.workspace.delete.accept" ), 1 );
            QVERIFY( !Manager->Find( Fourth ) );
            QTRY_VERIFY_WITH_TIMEOUT( !Paper, 15000 );
            QFile Kept( H.Path( "q-5/in-q-5.txt" ) );
            QVERIFY( Kept.open( QIODevice::ReadOnly ) );
            QCOMPARE( Kept.readAll(), QByteArray( "synthetic" ) );

            const auto Third = H.Add( "Third", PanelLayout::Preset::SideBySide, { "q-3", "q-4" } );
            QVERIFY( Manager->Switch( Third ) && H.Ready() );
            QVERIFY( Open( "in-q-3.txt" ) );
            const QPointer<QtPluginViewerSurface> Edited = Viewer( H.Set() );
            QCOMPARE( Delete( Third, {} ), 1 );
            QVERIFY( Manager->Find( Third ) && Edited && Record( Edited )["dirty"].toBool() );
            QCOMPARE( Delete( Third, "hc.workspace.delete.accept" ), 1 );
            QVERIFY( !Manager->Find( Third ) );
            QTRY_VERIFY( !Edited );
            QFile File( H.Path( "q-3/in-q-3.txt" ) );
            QVERIFY( File.open( QIODevice::ReadOnly ) );
            QCOMPARE( File.readAll(), QByteArray( "synthetic" ) );
            QVERIFY( Manager->Switch( Second ) && H.Ready() );
        }
        QVERIFY( Open( "in-q-1.txt" ) );
        QCOMPARE( Host->Losing().size(), 1 );
        QVERIFY( Manager->Switch( H.home_ ) );
        QVERIFY( Open( "second.txt" ) );
        QCOMPARE( Host->Losing().size(), 2 );
        const QPointer<QtPluginViewerSurface> First = Viewer( Manager->Find( Second )->Panels() ), Other = Viewer( H.Set() );
        const auto Kept = [&] { return Record( First )["dirty"].toBool() && Record( Other )["dirty"].toBool() && Main->isVisible() && !Main->property( "hc.viewer.closePending" ).toBool(); };
        QVERIFY( Kept() );
        Asked = 0;
        QVERIFY( !Close( {} ) );
        QCOMPARE( Asked, 1 );
        QVERIFY( Kept() );
        Asked = 0;
        QVERIFY( !Close( "hc.quit.show.1" ) );
        QCOMPARE( Asked, 1 );
        QVERIFY( Kept() );
        // 버리고 끝내겠다고 답한 바로 뒤에 미리 보기를 더 고쳤다. 그 답으로 끝내지 않고 뷰어가 저장할지 묻는다. 그만두면 둘 다 그대로다.
        {
            struct Search { DWORD process_ = 0; HWND window_ = nullptr; } Prompt{ DWORD( Other->Details().host_.processId_ ) };
            const auto Find = [&] {
                Prompt.window_ = nullptr;
                EnumWindows( []( HWND Window, LPARAM Param ) -> BOOL {
                    auto& Value = *reinterpret_cast<Search*>( Param );
                    DWORD Owner = 0;
                    GetWindowThreadProcessId( Window, &Owner );
                    wchar_t Title[128]{};
                    GetWindowTextW( Window, Title, int( std::size( Title ) ) );
                    if( Owner != Value.process_ || !IsWindowVisible( Window ) || QString::fromWCharArray( Title ) != "변경 내용 저장" ) return TRUE;
                    Value.window_ = Window;
                    return FALSE;
                }, reinterpret_cast<LPARAM>( &Prompt ) );
                return Prompt.window_ != nullptr;
            };
            bool Wrote = false;
            int Quits = 0;
            QTimer Watch;
            QPointer<QDialog> Before;
            QObject::connect( &Watch, &QTimer::timeout, Main, [&] {
                auto* Dialog = SettledDialog( Before );
                if( !Dialog ) return;
                auto* Quit = ++Quits == 1 ? Dialog->findChild<QAbstractButton*>( "hc.quit.accept" ) : nullptr;
                if( !Quit ) { Dialog->reject(); return; }
                Wrote = Other->SendDocument( { { "action", "replaceText" }, { "documentId", Record( Other )["documentId"] }, { "text", "edited later" } } ).HasValue();
                Quit->click();
            } );
            Watch.start( 100 );
            QVERIFY( !Main->close() );
            QTRY_VERIFY_WITH_TIMEOUT( Find(), 15000 );
            Watch.stop();
            QVERIFY( Wrote && Quits == 1 && Main->isVisible() );
            QVERIFY( PostMessageW( Prompt.window_, WM_CLOSE, 0, 0 ) );
            QTRY_VERIFY( !Find() );
            QTRY_VERIFY_WITH_TIMEOUT( Kept(), 5000 );
        }
        if( QSystemTrayIcon::isSystemTrayAvailable() )
        {
            QTemporaryDir Config;
            settings::Repository Repository( Config.path() );
            auto Service = std::make_shared<FileJobService>( FileJobService::Events(), Config.filePath( "jobs" ), false, false, 2 );
            rules::BackgroundController Controller( Repository, Service, qApp );
            // F3 으로 연 창에서 고치던 문서도 그대로 둔다. '보기'가 다른 워크스페이스로 데려갔다. 한쪽 패널은 미리 보기가 덮고 있다.
            QVERIFY( Manager->Switch( H.home_ ) );
            QVERIFY( H.Focus( 0, "first.txt" ) );
            H.Key( Qt::Key_F3 );
            const auto Full = [&]() -> QtPluginViewerSurface* {
                auto* Window = Main->findChild<QDialog*>( "hc.document.workspace" );
                return Window ? Window->findChild<QtPluginViewerSurface*>() : nullptr;
            };
            QTRY_VERIFY_WITH_TIMEOUT( Full() && Record( Full() )["canSave"].toBool() && !Record( Full() )["loading"].toBool(), 20000 );
            const auto Send = [&]( const QString& Action ) { return Full()->SendDocument( { { "action", Action }, { "documentId", Record( Full() )["documentId"] }, { "text", "standalone" } } ).HasValue(); };
            QVERIFY( Send( "replaceText" ) );
            QTRY_VERIFY( Record( Full() )["dirty"].toBool() );
            Asked = 0;
            QVERIFY( !Close( {} ) );
            QTRY_VERIFY( !Main->isVisible() && Controller.Headless() );
            QCOMPARE( Asked, 0 );
            QTest::qWait( 500 );
            Controller.Window( true );
            Main->show();
            QVERIFY( Kept() );
            QVERIFY( Full() && Record( Full() )["dirty"].toBool() );
            QVERIFY( Send( "save" ) );
            QTRY_VERIFY( !Record( Full() )["dirty"].toBool() );
            (void)Main->findChild<QDialog*>( "hc.document.workspace" )->close();
            QTRY_VERIFY_WITH_TIMEOUT( !Full(), 10000 );
        }
        Asked = 0;
        // 닫기가 몇 번 다시 왔고 무엇을 기다리는지 적는다.
        struct Closings : QObject
        {
            QMainUI*    main_ = nullptr;
            QStringList seen_;
            QElapsedTimer time_;
            bool eventFilter( QObject* Object, QEvent* Event ) override
            {
                if( Object == main_ && ( Event->type() == QEvent::Close || Event->type() == QEvent::Hide || ( Event->type() == QEvent::DynamicPropertyChange
                    && static_cast<QDynamicPropertyChangeEvent*>( Event )->propertyName() == "hc.viewer.closePending" ) ) )
                    seen_.append( QString( "%1 ms %2%3" ).arg( time_.elapsed() ).arg( Event->type() == QEvent::Close ? "닫기" : Event->type() == QEvent::Hide ? "숨김" : "기다림=" )
                        .arg( Event->type() == QEvent::DynamicPropertyChange ? QString::number( main_->property( "hc.viewer.closePending" ).toBool() ) : QString() ) );
                return false;
            }
        } Closing;
        Closing.main_ = Main;
        Closing.time_.start();
        qApp->installEventFilter( &Closing );
        (void)Close( "hc.quit.accept" );
        const bool Closed = QTest::qWaitFor( [&] { return !Main->isVisible(); }, 15000 );
        if( !Closed ) H.Capture( "quit-stuck" );
        QStringList Papers;
        for( const auto* Page : Main->findChildren<CDocumentPage*>() )
            Papers.append( QString( "%1/돎 %2/고침 %3" ).arg( Page->Title() ).arg( Page->Document()->Running() ).arg( Page->Dirty() ) );
        QVERIFY2( Closed, qPrintable( QString( "물음 %1 · %2 · 뷰어 쉼 %3 · 잃을 문서 %4 · 고침 %5,%6 · 문서 탭 [%7] · 작업 닫는 중 %8 · 창 %9 · 상태 줄 '%10'" ).arg( Asked ).arg( Closing.seen_.join( ", " ) )
            .arg( Host->IsIdle() ).arg( Host->Losing().size() ).arg( Record( First )["dirty"].toBool() ).arg( Record( Other )["dirty"].toBool() ).arg( Papers.join( ", " ) ).arg( Jobs->IsClosing() )
            .arg( QApplication::activeModalWidget() ? QApplication::activeModalWidget()->objectName() : "없음", Main->statusBar()->currentMessage() ) ) );
        qApp->removeEventFilter( &Closing );
        qInfo().noquote() << "고친 문서를 버리고 끝내기:" << Closing.seen_.join( ", " ) << "· 누름" << Pressed.join( " | " );
        // 버린 문서를 거두고 뷰어가 모두 끝나기를 기다리며 세 번까지 다시 닫는다. 더 많으면 닫는 동안 뷰어를 새로 연 것이다.
        QVERIFY( Closing.seen_.filter( "닫기" ).size() <= 4 );
        QCOMPARE( Asked, 1 );
        QFile File( H.Path( "q-1/in-q-1.txt" ) );
        QVERIFY( File.open( QIODevice::ReadOnly ) );
        QCOMPARE( File.readAll(), QByteArray( "synthetic" ) );
        Main->show();
        Main->activateWindow();
        QVERIFY( QTest::qWaitForWindowActive( Main ) );

        // 문서 탭 하나만 고치고 작업이 하나 있을 때도 한 번 묻고, 버리겠다고 하면 원본은 두고 끝난다.
        // 문서를 먼저 거두고 취소한 작업이 끝나기를 기다린다. 그동안 문서를 되살리면 이미 답한 것을 또 묻는다.
        const auto Fifth = H.Add( "Fifth", PanelLayout::Preset::SideBySide, { "q-5", "q-6" } );
        QVERIFY( Manager->Switch( Fifth ) );
        QVERIFY2( H.Ready() && H.Focus( 0, "in-q-5.txt" ), qPrintable( H.Where() ) );
        QTRY_VERIFY( TyStCommandMgr::GetInstance()->Bridge()->Action( "hc.tab.openDocument" )->isEnabled() );
        QVERIFY( H.Run( "hc.tab.openDocument" ) );
        QTRY_VERIFY_WITH_TIMEOUT( H.At( 1 )->Document() && H.At( 1 )->Document()->CurrentState() == CDocumentPage::State::Open, 20000 );
        const QPointer<hc::document::DocumentTab> Single = H.At( 1 )->Document()->Document();
        QVERIFY( Single->Send( { { "action", "replaceText" }, { "text", "edited" } } ) );
        QTRY_VERIFY( Single->Dirty() );
        {
            auto Busy = Submit( "q-6/in-q-6.txt" );
            QVERIFY2( Busy.HasValue(), Busy.HasValue() ? "" : Busy.Failure().code_.c_str() );
            QTRY_COMPARE( Jobs->Scheduler().Snapshot( Busy.Value().id_ ).Value().state_, JobState::WaitingForUser );
            QStringList Shown;
            QTimer Watch;
            QPointer<QDialog> Before;
            QObject::connect( &Watch, &QTimer::timeout, Main, [&] {
                auto* Dialog = SettledDialog( Before );
                if( !Dialog ) return;
                const auto* Box = qobject_cast<QMessageBox*>( Dialog );
                Shown.append( Box ? Box->text() : Dialog->objectName() );
                auto* Quit = Shown.size() == 1 ? Dialog->findChild<QAbstractButton*>( "hc.quit.accept" ) : nullptr;
                if( Quit ) Quit->click();
                else Dialog->reject();
            } );
            Watch.start( 100 );
            (void)Main->close();
            const bool Closed = QTest::qWaitFor( [&] { return !Main->isVisible(); }, 15000 );
            Watch.stop();
            QVERIFY2( Closed && Shown == QStringList{ "hc.quit" }, qPrintable( Shown.join( '|' ) ) );
            QVERIFY( Busy.Value().completion_.wait_for( std::chrono::milliseconds( 0 ) ) == std::future_status::ready );
            QCOMPARE( Busy.Value().completion_.get().snapshot_.state_, JobState::Cancelled );
            QVERIFY( QFile::exists( H.Path( "q-6/in-q-6.txt" ) ) );
            // 실제로는 여기서 앱이 끝난다. 시험은 같은 창을 다시 쓴다.
            Jobs->Reopen();
            QVERIFY( !Jobs->IsClosing() );
            if( auto* Window = Main->findChild<QDialog*>( "hc.jobManager" ) ) Window->hide();
        }
        QFile Untouched( H.Path( "q-5/in-q-5.txt" ) );
        QVERIFY( Untouched.open( QIODevice::ReadOnly ) );
        QCOMPARE( Untouched.readAll(), QByteArray( "synthetic" ) );
        Asked = 0;
        Main->show();
        Main->activateWindow();
        QVERIFY( QTest::qWaitForWindowActive( Main ) );
        // 버린 미리 보기는 같은 파일을 고르고 있는 동안 빈 채로 패널을 덮는다. 다른 파일을 고르면 다시 열려야 하고, 닫을 수도 있어야 한다.
        QVERIFY( Manager->Switch( Second ) );
        QVERIFY2( H.Quick( 1 ) && !H.Quick( 1 )->IsPinned(), qPrintable( H.Where() ) );
        QVERIFY2( H.Focus( 0, "next.txt" ), qPrintable( H.Where() ) );
        Refilled = static_cast<const SoloHarness&>( H ).Ready( 1 );
        qInfo().noquote() << "버린 미리 보기: 다른 파일을 고르면 다시 열림" << Refilled;
        QVERIFY2( H.Run( "hc.viewer.close" ), qPrintable( H.Where() ) );
        QVERIFY2( H.Ready(), qPrintable( H.Where() ) );
    }

    auto Job = Submit( "q-1/in-q-1.txt" );
    QVERIFY2( Job.HasValue(), Job.HasValue() ? "" : Job.Failure().code_.c_str() );
    const auto State = [&] { return Jobs->Scheduler().Snapshot( Job.Value().id_ ).Value().state_; };
    QTRY_COMPARE( State(), JobState::WaitingForUser );
    QVERIFY( Manager->Switch( H.home_ ) );
    const auto Work = TyStCommandMgr::GetInstance()->Bridge()->Workspaces()->Running();
    QCOMPARE( Work.size(), 1 );
    QCOMPARE( Work[0].workspace_, Second );

    QVERIFY( !Close( "hc.quit.show.1" ) );
    QCOMPARE( Asked, 1 );
    QTRY_COMPARE( H.Current(), Second );
    QVERIFY( Main->isVisible() );
    QCOMPARE( State(), JobState::WaitingForUser );
    // 그만두면 아무것도 끊기지 않고 새 작업도 받는다. 최소화한 창에서도 묻는 창이 보인다.
    Asked = 0;
    Main->showMinimized();
    QTRY_VERIFY( Main->isMinimized() );
    QVERIFY( !Close( {} ) );
    QVERIFY( !Main->isMinimized() );
    QCOMPARE( Asked, 1 );
    QCOMPARE( State(), JobState::WaitingForUser );
    QVERIFY( !Jobs->IsClosing() );
    // 다른 필터가 닫기를 삼키면 창까지 가지 않는다. 같은 자리에 만든 다음 닫기는 새 닫기이므로 다시 묻는다.
    {
        struct Swallow : QObject
        {
            bool done_ = false;
            bool eventFilter( QObject*, QEvent* Event ) override
            {
                if( Event->type() != QEvent::Close || std::exchange( done_, true ) ) return false;
                Event->ignore();
                return true;
            }
        } Filter;
        Main->installEventFilter( &Filter );
        int Prompts = 0;
        QTimer Answer;
        QPointer<QDialog> Before;
        QObject::connect( &Answer, &QTimer::timeout, Main, [&] {
            auto* Dialog = SettledDialog( Before );
            if( !Dialog ) return;
            // 처음에는 끝내겠다고 하고, 다시 물으면 그만둔다.
            if( ++Prompts == 1 ) Dialog->accept();
            else Dialog->reject();
        } );
        Answer.start( 100 );
        alignas( QCloseEvent ) std::byte Place[sizeof( QCloseEvent )];
        for( int Turn = 0; Turn < 2; ++Turn )
        {
            auto* Event = new( Place ) QCloseEvent;
            QCoreApplication::sendEvent( Main, Event );
            QVERIFY( !Event->isAccepted() );
            std::destroy_at( Event );
        }
        Answer.stop();
        QVERIFY( Filter.done_ );
        QCOMPARE( Prompts, 2 );
        QVERIFY( Main->isVisible() && !Jobs->IsClosing() );
        QCOMPARE( State(), JobState::WaitingForUser );
    }
    Asked = 0;
    (void)Close( "hc.quit.accept" );
    QTRY_VERIFY( Job.Value().completion_.wait_for( std::chrono::milliseconds( 0 ) ) == std::future_status::ready );
    QCOMPARE( Job.Value().completion_.get().snapshot_.state_, JobState::Cancelled );
    QTRY_VERIFY( !Main->isVisible() );
    QCOMPARE( Asked, 1 );
    QVERIFY( QFile::exists( H.Path( "q-1/in-q-1.txt" ) ) );
    // 뒤의 단계를 가리지 않도록 마지막에 본다.
    QVERIFY( Refilled );
}

// 고치던 값과 문서는 정상으로 끝내든 강제로 끝나든 다시 켜면 돌아온다. 앱 프로세스를 실제로 다시 띄운다.
// 이 함수는 그 프로세스 안에서 돈다. 끝난 모습을 다음 프로세스가 읽으므로 되돌리지 않는다.
// 지금 탭의 이름과 패널 상태 줄 오른쪽 글.
inline QString DetailTitle( CmpPanel* Panel )
{
    const auto* Status = Panel->findChild<fm::ui::PanelStatusBar*>( "hc.panelStatus" );
    return Panel->TabStrip()->tabBar()->tabText( Panel->CurrentTabIndex() ) + '|' + ( Status ? Status->rightText() : QString( "?" ) );
}

// 상세 탭은 고치는 동안에만 그 값의 이름과 표시를 보인다. 고치지 않았거나 저장 · 취소하면 전과 같은 글자다.
inline void WorkspaceDraftTitleUi( QMainUI* Main )
{
    using namespace registry;
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    const auto Path = "HKCU\\Software\\HyperCommanderTest-" + QUuid::createUuid().toString( QUuid::WithoutBraces );
    const auto Key = RegistryLocation::Parse( Path );
    QVERIFY( Key && Key->key.startsWith( "Software\\HyperCommanderTest-" ) );
    WinRegistryBackend Registry;
    QCOMPARE( Registry.Create( *Key ), quint32( 0 ) );
    auto* Application = environment::EnvironmentApplication::Shared();
    const auto Fake = std::dynamic_pointer_cast<FakeRegistryBackend>( Application->Backend() );
    QVERIFY( Fake );
    const auto User = environment::EnvironmentLocation( environment::Scope::User, Application->CallerSid() );
    const auto Clean = qScopeGuard( [&] {
        for( auto* Item : Main->findChildren<CRegistryDetailView*>() ) Item->Editor()->Discard();
        for( auto* Item : Main->findChildren<CEnvironmentDetailView*>() ) Item->Editor()->Discard();
        for( const auto* Name : { "HideFileExt", "" } ) (void)Registry.DeleteValue( *Key, Name );
        (void)Registry.DeleteKey( *Key );
        (void)Fake->DeleteValue( User, "SYNTHETIC_TITLE" );
        Application->Refresh();
    } );
    for( const auto* Name : { "HideFileExt", "" } )
        QCOMPARE( Registry.Write( *Key, { Name, REG_SZ, RegistryValueCodec::EncodeText( REG_SZ, "before" ).value } ), quint32( 0 ) );
    QCOMPARE( Fake->Write( User, environment::EncodeEnvironmentValue( { L"SYNTHETIC_TITLE", L"before", environment::ValueType::String, environment::Scope::User } ) ), quint32( 0 ) );
    // 저장하기 전에 바뀔 것을 보여 주는 창에는 그대로 하겠다고 답한다.
    QPointer<QDialog> Before;
    QTimer Watch;
    QObject::connect( &Watch, &QTimer::timeout, Main, [&] {
        if( auto* Dialog = qobject_cast<fm::ui::ContentDialog*>( SettledDialog( Before ) ) ) Dialog->button( fm::ui::ContentDialog::PrimaryButton )->click();
    } );
    Watch.start( 100 );
    auto* Panel = H.At( 1 );
    const auto Is = [&]( const QString& Text ) { return QTest::qWaitFor( [&] { return DetailTitle( Panel ) == Text; }, 5000 ); };
    const auto Edited = [&]( const QString& Name ) { return Is( Name + QStringLiteral( " •|저장하지 않은 변경 1개" ) ); };

    PanelHarness::Activate( H.At( 0 ) );
    QVERIFY( H.Run( "hc.navigate.systemRegistry" ) );
    QTRY_VERIFY( H.At( 0 )->RegistryView() );
    const auto Plain = QStringLiteral( "레지스트리 상세|" );
    for( const auto& [Name, Shown] : { std::pair( QString( "HideFileExt" ), QString( "HideFileExt" ) ), std::pair( QString( "" ), QStringLiteral( "(기본값)" ) ) } )
    {
        auto* View = H.At( 0 )->RegistryView();
        QVERIFY( View->Navigate( Path, Name ) );
        QTRY_COMPARE( View->CurrentSource().siblingAtColumn( RegistryTreeModel::Name ).data().toString(), Shown );
        PanelHarness::Activate( H.At( 0 ) );
        QVERIFY( H.Run( "hc.registry.edit" ) );
        const auto Detail = [&] { return qobject_cast<CRegistryDetailView*>( H.View( 1 ) ); };
        QTRY_VERIFY( Detail() );
        auto* Editor = Detail()->Editor();
        auto* Field = Editor->findChild<QLineEdit*>( "hc.registry.text" );
        QVERIFY( Field );
        QTRY_COMPARE( Field->text(), QString( "before" ) );
        QVERIFY2( Is( Plain ), qPrintable( DetailTitle( Panel ) ) );
        Field->setText( "after" );
        QVERIFY2( Edited( Shown ), qPrintable( DetailTitle( Panel ) ) );
        // 붙인 이름이 있으면 그 이름 뒤에 표시만 붙고, 저장되는 이름에는 표시가 없다.
        Panel->RenameTab( Panel->CurrentTabIndex(), "Named", 0 );
        QVERIFY2( Edited( "Named" ), qPrintable( DetailTitle( Panel ) ) );
        QCOMPARE( Panel->DescribeName( Panel->CurrentTabIndex() ), std::pair( QString( "Named" ), Shown ) );
        for( const auto& Each : H.Manager()->Current()->Capture().panels_ ) for( const auto& Tab : Each.tabs_ ) QVERIFY( !Tab.name_.contains( QStringLiteral( "•" ) ) );
        Panel->RenameTab( Panel->CurrentTabIndex(), {}, 0 );
        Editor->findChild<QPushButton*>( "hc.registry.cancel" )->click();
        QVERIFY2( Is( Plain ), qPrintable( DetailTitle( Panel ) ) );
        Field->setText( "saved" );
        QVERIFY2( Edited( Shown ), qPrintable( DetailTitle( Panel ) ) );
        Editor->findChild<QPushButton*>( "hc.registry.save" )->click();
        QTRY_COMPARE_WITH_TIMEOUT( RegistryValueCodec::DecodeText( Registry.Read( *Key, Name ).value ).text, QString( "saved" ), 10000 );
        QVERIFY2( Is( Plain ), qPrintable( DetailTitle( Panel ) ) );
    }
    QVERIFY( Panel->CloseQuickView( Panel->CurrentTabIndex() ) );
    H.At( 0 )->HideSystemView();

    PanelHarness::Activate( H.At( 0 ) );
    QVERIFY( H.Run( "hc.navigate.systemEnvironment" ) );
    QTRY_VERIFY( H.At( 0 )->EnvironmentView() );
    auto* View = H.At( 0 )->EnvironmentView();
    View->Refresh();
    QTRY_VERIFY( !View->Session()->Pending() );
    View->Select( "SYNTHETIC_TITLE" );
    QTRY_VERIFY( View->Current() && View->Current()->name_ == "SYNTHETIC_TITLE" );
    QVERIFY( H.Run( "hc.systemEnvironment.edit" ) );
    const auto Detail = [&] { return qobject_cast<CEnvironmentDetailView*>( H.View( 1 ) ); };
    QTRY_VERIFY( Detail() );
    auto* Field = Detail()->Editor()->findChild<QLineEdit*>( "hc.environment.text" );
    QVERIFY( Field );
    QTRY_COMPARE( Field->text(), QString( "before" ) );
    QVERIFY2( Is( QStringLiteral( "환경 변수 상세|" ) ), qPrintable( DetailTitle( Panel ) ) );
    Field->setText( "after" );
    QVERIFY2( Edited( "SYNTHETIC_TITLE" ), qPrintable( DetailTitle( Panel ) ) );
    H.Capture( "draft-title-environment" );
    Detail()->Editor()->findChild<QPushButton*>( "hc.environment.discard" )->click();
    QVERIFY2( Is( QStringLiteral( "환경 변수 상세|" ) ), qPrintable( DetailTitle( Panel ) ) );
    QVERIFY( Panel->CloseQuickView( Panel->CurrentTabIndex() ) );
    H.At( 0 )->HideSystemView();
}

inline void WorkspaceDraftsPhase( QMainUI* Main, int Phase )
{
    const QDir Root( qEnvironmentVariable( "HC_DRAFTS_ROOT" ) );
    const auto Key = qEnvironmentVariable( "HC_DRAFTS_KEY" );
    const QString Values[]{ "first-draft-of-value", "second-draft-of-value" };
    const QString Texts[]{ QString( "edited line\n" ).repeated( 12 ), QString( "edited again\n" ).repeated( 9 ) };
    WorkspaceHarness H( Main );
    H.leave_ = true;
    qApp->setQuitOnLastWindowClosed( false );
    auto* Manager = H.Manager();
    QStringList Asked;
    QTimer Watch;
    QObject::connect( &Watch, &QTimer::timeout, Main, [&] {
        if( auto* Dialog = qobject_cast<QDialog*>( QApplication::activeModalWidget() ) )
        {
            Asked.append( Dialog->objectName() + '/' + Dialog->windowTitle() );
            Dialog->reject();
        }
    } );
    Watch.start( 100 );
    Main->showNormal();
    // 되살린 모습은 시안과 같은 크기로 찍는다.
    Main->resize( ( Phase == 1 ? QSize( 1360, 850 ) : QSize( 1920, 1000 ) ).boundedTo( Main->screen()->availableGeometry().size() - QSize( 40, 60 ) ) );
    Main->move( Main->screen()->availableGeometry().topLeft() + QPoint( 8, 8 ) );
    Main->raise();
    Main->activateWindow();
    QVERIFY( QTest::qWaitForWindowActive( Main ) );
    // 고친 것의 수를 잠깐 알린다. 3단계에는 열어 보지 않은 탭의 값이 하나 더 있다.
    if( Phase > 1 ) QTRY_COMPARE( Main->statusBar()->currentMessage(), QStringLiteral( "지난번 상태로 열었습니다 · 저장하지 않은 변경 %1개" ).arg( Phase ) );

    const auto Viewer = [&]() -> QtPluginViewerSurface* {
        for( int Index = 0; Index < H.Set()->Count(); ++Index ) if( auto* Quick = H.Quick( Index ) ) return Quick->findChild<QtPluginViewerSurface*>();
        return nullptr;
    };
    const auto Document = [&] { auto* View = Viewer(); return View ? View->Details().documentState_["documents"].toArray().at( 0 ).toObject() : QJsonObject{}; };
    const auto Place = [&] { const auto View = Document()["view"].toObject(); return QPoint( View["column"].toInt(), View["line"].toInt() ); };
    const auto Owner = []( HWND Window ) {
        DWORD Process = 0;
        GetWindowThreadProcessId( Window, &Process );
        wchar_t Path[MAX_PATH]{}, Class[128]{};
        DWORD Size = MAX_PATH;
        if( const auto Handle = OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Process ) )
        {
            QueryFullProcessImageNameW( Handle, 0, Path, &Size );
            CloseHandle( Handle );
        }
        GetClassNameW( Window, Class, 128 );
        return QString( "%1/%2(%3)" ).arg( QFileInfo( QString::fromWCharArray( Path ) ).fileName(), QString::fromWCharArray( Class ) ).arg( Process );
    };
    // 실패한 단계와 그때 키 입력을 가진 창.
    QString Stopped;
    const auto Stop = [&]( const QString& Step ) {
        GUITHREADINFO Front{ sizeof( GUITHREADINFO ) }, Inner{ sizeof( GUITHREADINFO ) };
        GetGUIThreadInfo( 0, &Front );
        const auto Child = Viewer() ? reinterpret_cast<HWND>( quintptr( Viewer()->Details().child_.toULongLong( nullptr, 16 ) ) ) : HWND{};
        GetGUIThreadInfo( GetWindowThreadProcessId( Child, nullptr ), &Inner );
        Stopped = QString( "%1: 앞 창 %2, 입력 창 %3, 뷰어 %4의 입력 창 %5, Qt %6, 자리 %7,%8, 고침 %9" ).arg( Step, Owner( GetForegroundWindow() ), Owner( Front.hwndFocus ), Owner( Child ), Owner( Inner.hwndFocus ),
            QString::fromLatin1( QApplication::focusWidget() ? QApplication::focusWidget()->metaObject()->className() : "없음" ) ).arg( Place().x() ).arg( Place().y() ).arg( Document()["dirty"].toBool() );
        return false;
    };
    // 내용을 바꾸고 커서를 Line 줄 Column 칸에 둔다. 뷰어는 다른 프로세스의 창이라 실제 키를 보낸다.
    // 복구 사본은 글이 바뀔 때만 쓴다. 강제로 끝낼 때의 자리를 확인하려면 Touch 로 그 자리에서 한 칸을 넣었다 지운다.
    const auto Edit = [&]( const QString& Text, int Line, int Column, bool Touch = false ) {
        if( !Viewer()->SendDocument( { { "action", "replaceText" }, { "documentId", Document()["documentId"] }, { "text", Text } } ).HasValue() ) return Stop( "보내기" );
        if( !QTest::qWaitFor( [&] { return Document()["dirty"].toBool(); }, 5000 ) ) return Stop( "고침 표시" );
        H.Quick( H.Quick( 0 ) ? 0 : 1 )->EnsureKeyboardFocusOnView();
        Viewer()->setFocus( Qt::TabFocusReason );
        const auto Child = reinterpret_cast<HWND>( quintptr( Viewer()->Details().child_.toULongLong( nullptr, 16 ) ) );
        if( !QTest::qWaitFor( [&] {
            GUITHREADINFO Info{ sizeof( GUITHREADINFO ) };
            return GetGUIThreadInfo( GetWindowThreadProcessId( Child, nullptr ), &Info ) && Info.hwndFocus && ( Info.hwndFocus == Child || IsChild( Child, Info.hwndFocus ) );
        }, 5000 ) ) return Stop( "키 입력 옮기기" );
        // 창이 입력을 받은 뒤 편집기까지 닿는 데 한 번 더 걸린다. 그 사이에 온 키는 갈 곳이 없다.
        if( !QTest::qWaitFor( [&] { return Document()["view"].toObject()["inputFocused"].toBool(); }, 5000 ) ) return Stop( "편집기 입력" );
        const auto From = Place();
        // 한꺼번에 보낸 키는 드물게 놓친다. 사람처럼 사이를 띄운다.
        const auto Press = []( WORD Code, bool Control = false ) {
            INPUT Keys[4]{};
            const WORD Codes[]{ VK_CONTROL, Code, Code, VK_CONTROL };
            for( int Index = 0; Index < 4; ++Index )
            {
                Keys[Index].type = INPUT_KEYBOARD;
                Keys[Index].ki.wVk = Codes[Index];
                const bool Plain = Codes[Index] == VK_CONTROL || Codes[Index] == VK_SPACE || Codes[Index] == VK_BACK;
                Keys[Index].ki.dwFlags = ( Index >= 2 ? KEYEVENTF_KEYUP : 0 ) | ( Plain ? 0 : KEYEVENTF_EXTENDEDKEY );
            }
            for( int Index = Control ? 0 : 1; Index < ( Control ? 4 : 3 ); ++Index )
            {
                SendInput( 1, Keys + Index, sizeof( INPUT ) );
                QTest::qWait( 20 );
            }
        };
        const auto Move = [&] {
            Press( VK_HOME, true );
            for( int Index = 1; Index < Line; ++Index ) Press( VK_DOWN );
            for( int Index = 1; Index < Column; ++Index ) Press( VK_RIGHT );
            return QTest::qWaitFor( [&] { return Place() == QPoint( Column, Line ); }, 5000 );
        };
        const auto Leave = [&] {
            if( !Touch ) return true;
            Press( VK_SPACE );
            if( !QTest::qWaitFor( [&] { return Place() == QPoint( Column + 1, Line ); }, 5000 ) ) return Stop( "한 칸 넣기" );
            Press( VK_BACK );
            return QTest::qWaitFor( [&] { return Place() == QPoint( Column, Line ); }, 5000 ) || Stop( "한 칸 지우기" );
        };
        if( Move() ) return Leave();
        // 다시 눌러 되면 키를 놓친 것이고, 그래도 안 되면 문서가 입력을 받지 못하는 것이다.
        (void)Stop( "커서 옮기기" );
        qInfo().noquote() << QString( "키를 놓침(처음 자리 %1,%2):" ).arg( From.x() ).arg( From.y() ) << Stopped;
        return Move() ? Leave() : Stop( "커서 옮기기, 두 번째" );
    };
    const auto Detail = [&] { return qobject_cast<CRegistryDetailView*>( H.View( 1 ) ); };
    const auto Field = [&] { return Detail() ? Detail()->Editor()->findChild<QLineEdit*>( "hc.registry.text" ) : nullptr; };
    const auto Close = [&] {
        // 문서를 보관하는 동안에는 닫기를 미뤘다가 스스로 다시 닫는다.
        (void)Main->close();
        return QTest::qWaitFor( [&] { return !Main->isVisible(); }, 20000 );
    };

    if( Phase == 1 )
    {
        const auto Folder = [&]( const QString& Name ) {
            workspace::TabState Tab;
            Tab.id_ = QUuid::createUuid().toString( QUuid::WithoutBraces );
            Tab.location_ = { storage::LocatorKind::Local, QDir::toNativeSeparators( Root.filePath( Name ) ).toStdString() };
            workspace::PaneState Pane;
            Pane.tabs_ = { Tab };
            return Pane;
        };
        H.At( 0 )->RestoreWorkspace( Folder( "docs" ) );
        H.At( 1 )->RestoreWorkspace( Folder( "side" ) );
        QVERIFY( H.Ready() );
        PanelHarness::Activate( H.At( 0 ) );
        QVERIFY( H.Run( "hc.navigate.systemRegistry" ) );
        QTRY_VERIFY( H.At( 0 )->RegistryView() );
        auto* View = H.At( 0 )->RegistryView();
        QVERIFY( View->Navigate( Key, QString( "value" ) ) );
        QTRY_COMPARE( View->CurrentSource().data( registry::RegistryTreeModel::ValueNameRole ).toString(), QString( "value" ) );
        QVERIFY( H.Run( "hc.registry.edit" ) );
        QTRY_VERIFY( Field() );
        QTRY_COMPARE( Field()->text(), QString( "before" ) );
        Field()->setText( Values[0] );
        Field()->setCursorPosition( 3 );
        QVERIFY( Detail()->Editor()->IsModified() );

        auto Value = CWorkspaceManager::Blank( "Documents", "folder", PanelLayout::Preset::SideBySide );
        Value.panels_[0].tabs_ = Folder( "docs" ).tabs_;
        Value.panels_[1].tabs_ = Folder( "side" ).tabs_;
        const auto* Page = Manager->Add( Value );
        QVERIFY( Page && Manager->Switch( Page->Id() ) );
        QVERIFY( H.Ready() );
        QVERIFY( H.OpenPreview( 0, "note.txt" ) );
        QVERIFY( static_cast<const SoloHarness&>( H ).Ready( 1 ) );
        QTRY_VERIFY_WITH_TIMEOUT( Document()["canSave"].toBool() && !Document()["loading"].toBool(), 20000 );
        QVERIFY2( Edit( Texts[0], 6, 4 ), qPrintable( Stopped ) );
        QTRY_VERIFY( Document()["parkable"].toBool() && !Document()["sessionId"].toString().isEmpty() );

        // 고치던 값은 암호화한 파일에만 있다. 설정 폴더의 어느 파일에서도 그대로 읽히지 않는다.
        const QDir Config = QFileInfo( settings::WorkspaceSettings().FileName() ).absoluteDir();
        QTRY_VERIFY( QFile::exists( Config.filePath( "recovery/workspace-drafts.dat" ) ) );
        QVERIFY( Main->SaveWorkspace() );
        const auto Utf16 = QByteArray( reinterpret_cast<const char*>( Values[0].utf16() ), Values[0].size() * 2 );
        int Files = 0;
        QDirIterator Each( Config.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories );
        while( Each.hasNext() )
        {
            QFile File( Each.next() );
            if( !File.open( QIODevice::ReadOnly ) ) continue;
            const auto Bytes = File.readAll();
            QVERIFY2( !Bytes.contains( Values[0].toUtf8() ) && !Bytes.contains( Utf16 ), qPrintable( File.fileName() ) );
            ++Files;
        }
        QVERIFY( Files >= 2 );
        // 저장하지 않았다는 표시는 화면에만 있다. 탭 이름은 작업공간 파일에만 적힌다. 정책 설명을 담은 캐시에는 이 글자가 원래 있다.
        QFile Session( settings::WorkspaceSettings().FileName() );
        QVERIFY( Session.open( QIODevice::ReadOnly ) );
        const auto Written = QString::fromUtf8( Session.readAll() );
        QVERIFY( Written.contains( "\"tabs\"" ) );
        QVERIFY( !Written.contains( QStringLiteral( "•" ) ) && !Written.contains( "\\u2022", Qt::CaseInsensitive ) );
        QVERIFY( Close() );
        QVERIFY2( Asked.isEmpty(), qPrintable( Asked.join( '\n' ) ) );
        return;
    }

    // 문서는 보던 워크스페이스에, 고치던 값은 다른 워크스페이스에 있다.
    const int Last = Phase - 2;
    QCOMPARE( Manager->Count(), 2 );
    QCOMPARE( Manager->Current()->Name(), QString( "Documents" ) );
    const auto Documents = H.Current();
    const auto Tools = Manager->Pages()[0]->Id();
    {
        // 아직 열지 않은 워크스페이스의 카드에도 고치던 값의 이름과 수가 나온다.
        QVERIFY( !Manager->Find( Tools )->IsOpened() );
        const auto Card = [&] { return TyStCommandMgr::GetInstance()->Bridge()->Workspaces()->Entries().value( 0 ); };
        QTRY_COMPARE( Card().badgeText_, QStringLiteral( "저장 안 함 %1" ).arg( Last + 1 ) );
        const auto Beside = Card().panels_.value( 1 );
        QCOMPARE( Beside.tabs_.value( Beside.active_ ).title_, QStringLiteral( "value •" ) );
        QVERIFY( Beside.tabs_.value( Beside.active_ ).unsaved_ );
    }
    if( Phase == 2 )
    {
        // 문서를 다시 여는 도중에 다른 워크스페이스로 갔다 온다. 문서를 가리키는 값을 잃지 않는다.
        QTRY_VERIFY_WITH_TIMEOUT( Viewer() && Viewer()->isVisible(), 10000 );
        const bool Opening = !Viewer()->IsReady();
        qInfo().noquote() << "떠날 때 문서:" << ( Opening ? "여는 중" : "이미 열림" );
        QVERIFY( Manager->Switch( Tools ) );
        const auto Session = [&] {
            QStringList Found;
            for( const auto& Panel : Manager->Find( Documents )->Capture().panels_ )
                for( const auto& Tab : Panel.tabs_ ) Found.append( workspace::DetailOf( Tab )["view"].toObject()["session"].toString() );
            Found.removeAll( QString{} );
            return Found;
        };
        if( !Opening ) QTRY_COMPARE( Session().size(), 1 );
        QCOMPARE( Session().size(), 1 );
        QTest::qWait( 300 );
        QCOMPARE( Session().size(), 1 );
        QVERIFY( Manager->Switch( Documents ) );
    }
    else
    {
        // 열어 보지 않고 닫은 탭의 값은 암호화 파일에서도 지운다.
        const auto File = QFileInfo( settings::WorkspaceSettings().FileName() ).absoluteDir().filePath( "recovery/workspace-drafts.dat" );
        QString Stored;
        const auto Kept = [&] {
            workspace::DraftStore Store( File, 30 );
            Stored = QString( "상태 %1:" ).arg( int( Store.Load() ) );
            for( const auto& Item : Store.All() ) Stored += QString( " %1/%2" ).arg( Item.key_.tab_, Item.key_.kind_ );
            return Store.Get( { Tools, "closed-unseen", "registry" } ).has_value();
        };
        QVERIFY( Kept() );
        QVERIFY( Manager->Switch( Tools ) );
        const int At = H.At( 0 )->FindTab( "closed-unseen" );
        QVERIFY( At >= 0 && At != H.At( 0 )->CurrentTabIndex() );
        QVERIFY( H.At( 0 )->CloseTabAt( At ) );
        QTRY_VERIFY2( !Kept(), qPrintable( Stored + " · " + Main->statusBar()->currentMessage() ) );
        QVERIFY( Manager->Switch( Documents ) );
    }
    QTRY_VERIFY_WITH_TIMEOUT( Document()["dirty"].toBool() && !Document()["loading"].toBool(), 30000 );
    QTRY_COMPARE( Place(), Last ? QPoint( 1, 3 ) : QPoint( 4, 6 ) );
    H.Capture( QString( "drafts-document-%1" ).arg( Phase ) );
    // 되살린 문서에는 언제나 안내가 붙는다. 원본을 알아보지 못했다는 말이 아니어야 하고, 원본에 그대로 저장할 수 있어야 한다.
    const auto Notice = Document()["recoveryNotice"].toString();
    QVERIFY2( Document()["canSave"].toBool() && Document()["originalComparison"].toString() != "changed"
        && !Notice.contains( QStringLiteral( "원본 파일이 바뀌었거나" ) ) && !Notice.contains( QStringLiteral( "별도 문서로" ) ),
        qPrintable( QString( "canSave=%1 comparison=%2 notice=%3" ).arg( Document()["canSave"].toBool() )
            .arg( Document()["originalComparison"].toString(), Notice ) ) );
    QVERIFY( Manager->Switch( Tools ) );
    QTRY_VERIFY_WITH_TIMEOUT( Field() && Detail()->Editor()->IsModified(), 15000 );
    QCOMPARE( Field()->text(), Values[Last] );
    QTRY_COMPARE( DetailTitle( H.At( 1 ) ), QStringLiteral( "value •|저장하지 않은 변경 1개" ) );
    H.Capture( QString( "drafts-value-%1" ).arg( Phase ) );
    if( Phase == 2 )
    {
        QCOMPARE( Field()->cursorPosition(), 3 );
        Field()->setText( Values[1] );
        QVERIFY( Manager->Switch( Documents ) );
        QTRY_VERIFY( Viewer() && Viewer()->IsReady() );
        QVERIFY2( Edit( Texts[1], 3, 1, true ), qPrintable( Stopped ) );
        // 스스로 보관할 때까지 둔다. 그 뒤에는 이끄는 프로세스가 이 프로세스를 강제로 끝낸다.
        QTest::qWait( 6000 );
        QVERIFY2( Asked.isEmpty(), qPrintable( Asked.join( '\n' ) ) );
        QVERIFY( SoloHarness::Put( Root.filePath( "ready" ), "1" ) );
        QTest::qWait( 60000 );
        QFAIL( "The leading process did not end this one" );
    }
    // 끈 사이에 값이 바뀌었으면 고르기 전에는 저장할 수 없다.
    auto* Compare = Detail()->findChild<QWidget*>( "hc.workspace.draftComparison" );
    QVERIFY( Compare && Compare->isVisible() );
    QVERIFY( !Detail()->Editor()->findChild<QPushButton*>( "hc.registry.save" )->isEnabled() );
    auto* Reset = Detail()->findChild<QPushButton*>( "hc.workspace.reset" );
    QVERIFY( Reset );
    Reset->click();
    QTRY_COMPARE( Field()->text(), QString( "changed" ) );
    QVERIFY( !Detail()->Editor()->IsModified() );
    QTRY_COMPARE( DetailTitle( H.At( 1 ) ), QStringLiteral( "레지스트리 상세|" ) );
    // 되살린 문서를 저장하면 고치던 내용이 원본에 그대로 들어간다.
    QVERIFY( Manager->Switch( Documents ) );
    QVERIFY( Viewer()->SendDocument( { { "action", "save" }, { "documentId", Document()["documentId"] } } ).HasValue() );
    QTRY_VERIFY_WITH_TIMEOUT( !Document()["dirty"].toBool(), 15000 );
    QFile File( Root.filePath( "docs/note.txt" ) );
    QVERIFY( File.open( QIODevice::ReadOnly ) );
    QCOMPARE( QString::fromUtf8( File.readAll() ).replace( "\r\n", "\n" ), Texts[1] );
    File.close();
    QVERIFY( Close() );
    QVERIFY2( Asked.isEmpty(), qPrintable( Asked.join( '\n' ) ) );
}

inline void WorkspaceDraftsUi( QMainUI* Main )
{
    if( const int Phase = qEnvironmentVariableIntValue( "HC_DRAFTS_PHASE" ) )
    {
        WorkspaceDraftsPhase( Main, Phase );
        return;
    }
    using namespace registry;
    QTemporaryDir Root;
    QVERIFY( Root.isValid() );
    for( const auto* Name : { "docs", "side", "config" } ) QVERIFY( QDir( Root.path() ).mkdir( Name ) );
    QByteArray Original;
    for( int Index = 1; Index <= 40; ++Index ) Original += "original line " + QByteArray::number( Index ) + "\r\n";
    const auto Note = Root.filePath( "docs/note.txt" );
    QVERIFY( SoloHarness::Put( Note, Original ) );
    const auto Path = "HKCU\\Software\\HyperCommanderTest-" + QUuid::createUuid().toString( QUuid::WithoutBraces );
    const auto Key = RegistryLocation::Parse( Path );
    QVERIFY( Key && Key->key.startsWith( "Software\\HyperCommanderTest-" ) );
    WinRegistryBackend Registry;
    QCOMPARE( Registry.Create( *Key ), quint32( 0 ) );
    Main->hide();
    const auto Clean = qScopeGuard( [&] {
        (void)Registry.DeleteValue( *Key, "value" );
        (void)Registry.DeleteKey( *Key );
        Main->show();
    } );
    const auto Set = [&]( const QString& Text ) { return Registry.Write( *Key, { "value", REG_SZ, RegistryValueCodec::EncodeText( REG_SZ, Text ).value } ); };
    const auto Get = [&] { return RegistryValueCodec::DecodeText( Registry.Read( *Key, "value" ).value ).text; };
    const auto Read = [&] { QFile File( Note ); return File.open( QIODevice::ReadOnly ) ? File.readAll() : QByteArray{}; };
    QCOMPARE( Set( "before" ), quint32( 0 ) );
    const auto Run = [&]( int Phase, bool Kill ) {
        QProcess Child;
        auto Environment = QProcessEnvironment::systemEnvironment();
        Environment.insert( "HC_DRAFTS_PHASE", QString::number( Phase ) );
        Environment.insert( "HC_DRAFTS_ROOT", Root.path() );
        Environment.insert( "HC_DRAFTS_KEY", Path );
        Environment.insert( "HC_TEST_CONFIG_DIR", Root.filePath( "config" ) );
        Child.setProcessEnvironment( Environment );
        const auto Log = Root.filePath( QString( "phase-%1.txt" ).arg( Phase ) );
        Child.start( QCoreApplication::applicationFilePath(), { "workspaceDraftsUi", "-o", Log + ",txt" } );
        if( !Child.waitForStarted( 5000 ) ) return QString( "not started" );
        const auto Ended = [&] { return Child.state() == QProcess::NotRunning; };
        const bool Ready = QTest::qWaitFor( [&] { return Ended() || ( Kill && QFile::exists( Root.filePath( "ready" ) ) ); }, 90000 );
        const bool Alive = !Ended();
        if( Alive )
        {
            Child.kill();
            Child.waitForFinished( 5000 );
        }
        QFile File( Log );
        const auto Said = File.open( QIODevice::ReadOnly ) ? QString::fromUtf8( File.readAll() ) : QString{};
        if( Ready && ( Kill ? Alive : Child.exitStatus() == QProcess::NormalExit && Child.exitCode() == 0 ) )
        {
            for( const auto& Line : Said.split( '\n' ) ) if( Line.contains( "떠날 때 문서" ) || Line.contains( "키를 놓침" ) ) qInfo().noquote() << Phase << Line.trimmed();
            return QString{};
        }
        return QString( "phase %1 · exit %2\n" ).arg( Phase ).arg( Child.exitCode() ) + Said;
    };
    for( const int Phase : { 1, 2 } )
    {
        const auto Problem = Run( Phase, Phase == 2 );
        QVERIFY2( Problem.isEmpty(), qPrintable( Problem ) );
        // 끝내거나 되살리는 동안 아무것도 쓰지 않는다.
        QCOMPARE( Get(), QString( "before" ) );
        QCOMPARE( Read(), Original );
    }
    QCOMPARE( Set( "changed" ), quint32( 0 ) );
    // 다음에 켤 때 열어 보지 않고 닫을 탭과 그 탭에서 고치던 값을 더한다.
    {
        settings::JsonStore Store( Root.filePath( "config/HyperCommander.json" ), defaults::StoreDefaults(), nullptr, settings::JsonStore::Scope::Standalone, { { "workspace" }, true, {} } );
        auto Loaded = workspace::LoadSession( Store );
        QVERIFY( Loaded.exists_ && Loaded.writable_ && Loaded.state_.workspaces_.size() == 2 );
        auto Next = Loaded.state_;
        workspace::TabState Extra;
        Extra.id_ = "closed-unseen";
        Extra.location_ = { storage::LocatorKind::Local, QDir::toNativeSeparators( Root.filePath( "side" ) ).toStdString() };
        Next.workspaces_[0].panels_[0].tabs_.append( Extra );
        QVERIFY2( workspace::SaveSession( Store, Loaded, Next ), qPrintable( Loaded.error_ ) );
        workspace::DraftStore Drafts( Root.filePath( "config/recovery/workspace-drafts.dat" ), 30 );
        Drafts.Load();
        QVERIFY( Drafts.Put( { { Next.workspaces_[0].id_, Extra.id_, "registry" }, "unseen", { { "value", "x" } }, QDateTime::currentDateTimeUtc() } ) && Drafts.Flush() );
    }
    const auto Problem = Run( 3, false );
    QVERIFY2( Problem.isEmpty(), qPrintable( Problem ) );
    QCOMPARE( Get(), QString( "changed" ) );
}

// 빠른 보기에서 글자 하나를 치고 되돌리기를 되풀이한다. 저장 예약(0.4초 · 2초)과 뷰어의 보관이 여러 때에 겹치도록 사이를 바꾼다.
// 앞 창이나 키 입력 창이 바뀐 때를 적는다.
struct FocusLog
{
    FocusLog()
    {
        This() = this;
        time_.start();
        hooks_[0] = SetWinEventHook( EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, &FocusLog::seen, 0, 0, WINEVENT_OUTOFCONTEXT );
        hooks_[1] = SetWinEventHook( EVENT_OBJECT_FOCUS, EVENT_OBJECT_FOCUS, nullptr, &FocusLog::seen, 0, 0, WINEVENT_OUTOFCONTEXT );
    }
    ~FocusLog()
    {
        for( auto* Hook : hooks_ ) if( Hook ) UnhookWinEvent( Hook );
        This() = nullptr;
    }
    QString Last() const { return seen_.isEmpty() ? QString( "없음" ) : QString( "%1 ms 전 %2" ).arg( time_.elapsed() - at_ ).arg( seen_ ); }
  private:
    static FocusLog*& This() { static FocusLog* Value = nullptr; return Value; }
    static void CALLBACK seen( HWINEVENTHOOK, DWORD Event, HWND Window, LONG, LONG, DWORD, DWORD )
    {
        if( !This() ) return;
        DWORD Process = 0;
        wchar_t Class[128]{};
        GetWindowThreadProcessId( Window, &Process );
        GetClassNameW( Window, Class, 128 );
        This()->at_ = This()->time_.elapsed();
        This()->seen_ = QString( "%1 %2(%3)" ).arg( Event == EVENT_OBJECT_FOCUS ? "입력 창" : "앞 창", QString::fromWCharArray( Class ) ).arg( Process );
    }
    QElapsedTimer time_;
    HWINEVENTHOOK hooks_[2]{};
    qint64 at_ = 0;
    QString seen_;
};

inline void QuickPreviewUndoUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    const auto Original = QByteArray( "Ctrl+Z keyboard line\r\n" ).repeated( 200 );
    const auto Path = QDir( H.Folder( 0 ) ).filePath( "first.txt" );
    QVERIFY( SoloHarness::Put( Path, Original ) );
    QTest::qWait( 1000 );
    QVERIFY( H.OpenPreview( 0, "first.txt" ) );
    QVERIFY( static_cast<const SoloHarness&>( H ).Ready( 1 ) );
    const auto Viewer = [&]() -> QtPluginViewerSurface* { auto* Quick = H.Quick( 1 ); return Quick ? Quick->findChild<QtPluginViewerSurface*>() : nullptr; };
    const auto Record = [&] { return Viewer() ? Viewer()->Details().documentState_["documents"].toArray().at( 0 ).toObject() : QJsonObject{}; };
    const auto Keyboard = [] { GUITHREADINFO Info{ sizeof( Info ) }; return GetGUIThreadInfo( GetCurrentThreadId(), &Info ) ? Info.hwndFocus : HWND{}; };
    const auto Inside = [&] {
        DWORD Process = 0;
        return Keyboard() && GetWindowThreadProcessId( Keyboard(), &Process ) && Process != GetCurrentProcessId();
    };
    // Hold 는 사람처럼 키 사이를 띄운다. 아니면 누름과 뗌을 한꺼번에 보낸다.
    const auto Press = []( std::initializer_list<WORD> Codes, bool Hold = false ) {
        std::vector<INPUT> Keys;
        const auto Add = [&]( WORD Code, DWORD Flags ) {
            INPUT Key{};
            Key.type = INPUT_KEYBOARD;
            Key.ki.wVk = Code;
            Key.ki.dwFlags = Flags;
            Keys.push_back( Key );
        };
        for( const auto Code : Codes ) Add( Code, 0 );
        for( auto At = std::rbegin( Codes ); At != std::rend( Codes ); ++At ) Add( *At, KEYEVENTF_KEYUP );
        if( !Hold ) return SendInput( UINT( Keys.size() ), Keys.data(), sizeof( INPUT ) ) == Keys.size();
        for( auto& Key : Keys )
        {
            if( SendInput( 1, &Key, sizeof( INPUT ) ) != 1 ) return false;
            QTest::qWait( 40 );
        }
        return true;
    };
    const auto Is = [&]( bool Edited ) { return Record()["view"].toObject()["canUndo"].toBool() == Edited && Record()["dirty"].toBool() == Edited; };
    const auto State = [&] {
        const auto Now = Record();
        return QString( "canUndo=%1 dirty=%2 column=%3 revision=%4 saved=%5 checkpointing=%6 inside=%7 focus=%8" ).arg( Now["view"].toObject()["canUndo"].toBool() ).arg( Now["dirty"].toBool() )
            .arg( Now["view"].toObject()["column"].toInt() ).arg( Now["revision"].toString(), Now["savedRevision"].toString() ).arg( Now["checkpointing"].toBool() ).arg( Inside() )
            .arg( QApplication::focusWidget() ? QApplication::focusWidget()->metaObject()->className() : "none" );
    };
    QTRY_VERIFY_WITH_TIMEOUT( Record()["canSave"].toBool() && !Record()["loading"].toBool(), 20000 );
    QVERIFY( Press( { VK_TAB } ) );
    QTRY_VERIFY2_WITH_TIMEOUT( Inside() && Record()["view"].toObject()["inputFocused"].toBool(), qPrintable( State() ), 10000 );
    // 0초에 누르고 떼는 키는 사람이 만들 수 없다. 사람처럼 누른 쪽만 통과 여부를 정하고, 한꺼번에 보낸 쪽은 견주려고 적는다.
    const FocusLog Focus;
    // 놓치는 비율이 몇 퍼센트라 견줄 때는 횟수를 늘린다.
    const int Asked = qEnvironmentVariableIntValue( "HC_UNDO_ROUNDS" ), Rounds = Asked > 0 ? Asked : 64;
    const int Waits[]{ 0, 40, 150, 450, 40, 0, 150, Rounds > 64 ? 40 : 1900 };
    for( const bool Hold : { false, true } )
    {
        QStringList Failed;
        int Lost = 0;
        for( int Round = 0; Round < Rounds; ++Round )
        {
            const int Wait = Waits[Round % 8];
            const auto Fail = [&]( const char* Step ) { Failed.append( QString( "%1번째 · 사이 %2 ms · %3: %4 · 마지막 바뀜 %5" ).arg( Round + 1 ).arg( Wait ).arg( Step, State(), Focus.Last() ) ); };
            QVERIFY( Press( { 'X' } ) );
            if( !QTest::qWaitFor( [&] { return Is( true ); }, 5000 ) ) { Fail( "X" ); break; }
            if( Wait ) QTest::qWait( Wait );
            QVERIFY( Press( { VK_CONTROL, 'Z' }, Hold ) );
            if( !QTest::qWaitFor( [&] { return Is( false ); }, 2000 ) )
            {
                ++Lost;
                Fail( "Ctrl+Z" );
                // 키를 놓친 것인지 되돌린 뒤에도 고친 것으로 남은 것인지 가른다.
                QVERIFY( Press( { VK_CONTROL, 'Z' }, true ) );
                if( !QTest::qWaitFor( [&] { return Is( false ); }, 5000 ) ) { Fail( "Ctrl+Z 한 번 더" ); break; }
            }
        }
        qInfo().noquote() << QString( "%1: %2번 가운데 %3번 놓침" ).arg( Hold ? "키 사이를 띄움" : "한꺼번에 보냄" ).arg( Rounds ).arg( Lost ) << Failed.join( " | " );
        QVERIFY2( !Hold || Failed.isEmpty(), qPrintable( Failed.join( '\n' ) ) );
    }
    QFile File( Path );
    QVERIFY( File.open( QIODevice::ReadOnly ) );
    QCOMPARE( File.readAll(), Original );
}

// 탭 스무 개를 한 워크스페이스에 둔 것과 다섯 워크스페이스에 나눈 것의 메모리 · 핸들. 쉬게 한 뒤 다시 보면 목록이 그대로다.
inline void WorkspaceMemoryUi( QMainUI* Main )
{
    WorkspaceHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Manager = H.Manager();
    constexpr int Tabs = 20, Files = 500;
    for( int Index = 0; Index < Tabs; ++Index )
    {
        QVERIFY( QDir().mkpath( H.Path( QString( "m-%1" ).arg( Index ) ) ) );
        for( int File = 0; File < Files; ++File ) QVERIFY( SoloHarness::Put( H.Path( QString( "m-%1/file-%2.txt" ).arg( Index ).arg( File ) ), "x" ) );
    }
    struct Usage { double megabytes_; int user_, gdi_; };
    const auto Now = [] {
        QTest::qWait( 1500 );
        PROCESS_MEMORY_COUNTERS_EX Counters{};
        GetProcessMemoryInfo( GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>( &Counters ), sizeof( Counters ) );
        return Usage{ Counters.PrivateUsage / 1048576.0, int( GetGuiResources( GetCurrentProcess(), GR_USEROBJECTS ) ), int( GetGuiResources( GetCurrentProcess(), GR_GDIOBJECTS ) ) };
    };
    const auto Report = []( const QString& Name, const Usage& From, const Usage& To ) {
        qInfo().noquote() << QString( "%1: 전용 메모리 %2 MB(+%3), USER %4(+%5), GDI %6(+%7)" ).arg( Name ).arg( To.megabytes_, 0, 'f', 1 ).arg( To.megabytes_ - From.megabytes_, 0, 'f', 1 )
            .arg( To.user_ ).arg( To.user_ - From.user_ ).arg( To.gdi_ ).arg( To.gdi_ - From.gdi_ );
    };
    // 탭을 하나씩 앞에 내어 목록을 모두 읽는다.
    const auto Visit = [&] {
        for( int Panel = 0; Panel < H.Set()->Count(); ++Panel )
            for( int Tab = 0; Tab < H.At( Panel )->TabCount(); ++Tab )
            {
                H.At( Panel )->ShowTab( Tab );
                if( !QTest::qWaitFor( [&] { return H.Model( Panel ) && !H.Model( Panel )->IsLoading() && H.Model( Panel )->rowCount() > Files; }, 10000 ) ) return false;
            }
        return true;
    };
    const auto Fill = [&]( int Workspaces ) {
        QStringList Ids;
        for( int Index = 0; Index < Workspaces; ++Index )
        {
            auto Value = CWorkspaceManager::Blank( QString( "M%1" ).arg( Index ), "folder", PanelLayout::Preset::SideBySide );
            const int Each = Tabs / Workspaces;
            for( int Tab = 0; Tab < Each; ++Tab ) Value.panels_[Tab % 2].tabs_.append( H.Tab( QString( "m-%1" ).arg( Index * Each + Tab ) ) );
            const auto* Page = Manager->Add( Value );
            Ids.append( Page ? Page->Id() : QString{} );
        }
        return Ids;
    };
    const auto Drop = [&]( const QStringList& Ids ) {
        Manager->Switch( H.home_ );
        for( const auto& Id : Ids ) if( Manager->Remove( Id ) ) Manager->Discard( Id );
        QCoreApplication::sendPostedEvents( nullptr, QEvent::DeferredDelete );
    };
    // 처음 만들 때만 드는 것을 먼저 치른다.
    auto Ids = Fill( 1 );
    QVERIFY( Manager->Switch( Ids[0] ) && Visit() );
    Drop( Ids );
    const auto Start = Now();
    Ids = Fill( 1 );
    QVERIFY( Manager->Switch( Ids[0] ) && Visit() );
    const auto One = Now();
    Report( "워크스페이스 1개 · 탭 20개", Start, One );
    Drop( Ids );
    const auto Again = Now();
    Report( "모두 닫은 뒤", Start, Again );
    Ids = Fill( 5 );
    for( const auto& Id : std::as_const( Ids ) ) QVERIFY( Manager->Switch( Id ) && Visit() );
    const auto Five = Now();
    Report( "워크스페이스 5개 · 탭 20개", Again, Five );
    // 보이지 않는 넷을 쉬게 한다.
    for( const auto& Id : std::as_const( Ids ) ) if( Id != H.Current() ) Manager->Find( Id )->Rest( {} );
    const auto Resting = Now();
    Report( "넷을 쉬게 한 뒤", Again, Resting );
    QVERIFY( Manager->Find( Ids[0] )->IsResting() );
    QVERIFY( Manager->Switch( Ids[0] ) );
    QVERIFY( !Manager->Current()->IsResting() );
    for( const int Panel : { 0, 1 } )
        QTRY_VERIFY( H.Model( Panel ) && !H.Model( Panel )->IsLoading() && H.Model( Panel )->rowCount() > Files );
    QCOMPARE( H.At( 0 )->TabCount(), 2 );
}
}
