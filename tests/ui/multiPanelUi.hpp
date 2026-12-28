#pragma once
/// UIs
#include "soloModeUi.hpp"
#include "HyperCommander/UIs/dialogShell.hpp"
#include "HyperCommander/UIs/tabManager.hpp"
#include "HyperCommander/UIs/tabTransfer.hpp"
#include "HyperCommander/UIs/Components/cmpSystemView.hpp"
/// 고유 라이브러리
#include "UniqueLibs/fileJobUi.hpp"
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QMenu>
#include <QStatusBar>
#include <QTimer>
#include <QUuid>

namespace hc::tests
{
using workspace::Edge;
using workspace::PanelLayout;

// 패널을 나누고 닫는 시험. 끝나면 처음 두 패널만 남긴다.
class PanelHarness : public SoloHarness
{
  public:
    explicit PanelHarness( QMainUI* Main ) : SoloHarness( Main ), first_( { At( 0 ), At( 1 ) } ) {}
    ~PanelHarness()
    {
        if( leave_ ) return;
        Solo()->ShowBoth();
        if( main_->isMaximized() ) main_->showNormal();
        Set()->Pin( nullptr );
        Set()->CloseTemporary();
        for( auto* Panel : Set()->Panels() ) if( Set()->Count() > 2 && !first_.contains( Panel ) ) Set()->Close( Panel );
        if( Set()->Count() == 1 ) (void)Set()->Split( At( 0 ), Edge::Right );
        if( Set()->Count() == 2 && ( At( 1 ) == first_[0] || At( 0 ) == first_[1] ) ) Set()->Exchange( At( 0 ), At( 1 ) );
        // 뒤에 도는 시험은 처음 두 패널을 이름으로 찾는다.
        const QStringList Names{ "cmpLeftPanel", "cmpRightPanel" };
        for( int Index = 0; Index < 2; ++Index ) if( auto* Panel = At( Index ); Panel && Panel->objectName() != Names[Index] ) Panel->SetIdentity( Panel->Id(), Names[Index] );
    }
    CPanelSet* Set() const { return main_->Panels(); }
    int        Index( const CmpPanel* Panel ) const { return Set()->IndexOf( Panel ); }
    static void Activate( CmpPanel* Panel ) { emit Panel->sig_NotifyPanelActivated(); }
    QString    Path( const QString& Name ) const { return extra_.filePath( Name ); }
    bool       Loaded( CmpPanel* Panel ) const
    {
        return QTest::qWaitFor( [&] { const auto* Folder = Model( Index( Panel ) ); return Folder && !Folder->IsLoading() && Folder->rowCount() > 0; }, 10000 );
    }
    // 화면이 작으면 창을 최대로 키워야 나눌 자리가 난다.
    bool Room( CmpPanel* From, Edge Where )
    {
        if( !Set()->SplitProblem( From, Where ).isEmpty() )
        {
            main_->showMaximized();
            QTest::qWait( 300 );
        }
        const auto Problem = Set()->SplitProblem( From, Where );
        if( !Problem.isEmpty() ) qInfo() << "나눌 자리가 없다" << Problem << main_->size() << From->size() << main_->devicePixelRatio();
        return Problem.isEmpty();
    }
    // 나누고 자기 폴더를 연다.
    CmpPanel* Split( CmpPanel* From, Edge Where, const QString& Name )
    {
        auto* Panel = Set()->Split( From, Where );
        return Panel && Go( Panel, Name ) ? Panel : nullptr;
    }
    bool Go( CmpPanel* Panel, const QString& Name )
    {
        if( !QDir().mkpath( Path( Name ) ) || !Put( Path( Name ) + "/in-" + Name + ".txt", "synthetic" ) ) return false;
        workspace::PaneState Pane;
        Pane.tabs_ = { Tab( Name ) };
        Panel->RestoreWorkspace( Pane );
        return Loaded( Panel ) && QDir( Panel->CurrentPath() ) == QDir( Path( Name ) );
    }
    workspace::TabState Tab( const QString& Name ) const
    {
        workspace::TabState Result;
        Result.id_ = QUuid::createUuid().toString( QUuid::WithoutBraces );
        Result.location_ = { storage::LocatorKind::Local, QDir::toNativeSeparators( Path( Name ) ).toStdString() };
        return Result;
    }
    // 배치와 탭이 그대로인지 견준다.
    QStringList Shape() const
    {
        QStringList Result{ QString::fromUtf8( QJsonDocument( Set()->Tree()->Layout().Encode() ).toJson( QJsonDocument::Compact ) ) };
        for( const auto* Panel : Set()->Panels() ) Result.append( Panel->Id() + ':' + Panel->TabIds().join( ',' ) );
        return Result;
    }
    // 복사 창을 열어 적혀 있는 대상 폴더를 읽는다. Accept 면 그대로 복사한다.
    struct Asked { bool shown_ = false, ready_ = false; QString target_; };
    Asked AskCopy( bool Accept = false, const QString& Id = "hc.file.copy" )
    {
        Asked Result;
        QTimer::singleShot( 0, main_, [&] {
            auto* Dialog = static_cast<ui::FileOperationDialog*>( main_->findChild<QDialog*>( "hc.dialog.fileOperation" ) );
            if( !Dialog ) return;
            Result.shown_ = true;
            Result.target_ = QDir::fromNativeSeparators( Dialog->findChild<QLineEdit*>( "hc.operation.editor" )->text() );
            Result.ready_ = QTest::qWaitFor( [&] { return Dialog->AcceptButton()->isEnabled(); }, Accept ? 5000 : 300 );
            if( Accept && Result.ready_ ) Dialog->AcceptButton()->click();
            else Dialog->reject();
        } );
        Run( Id );
        return Result;
    }
    // 패널 안의 창 핸들과 부모. 웹 화면과 터미널은 핸들이 바뀌면 다시 그려지거나 멈춘다.
    using Natives = QHash<QWidget*, QPair<WId, QWidget*>>;
    static Natives NativesOf( const QList<CmpPanel*>& Panels )
    {
        Natives Result;
        for( auto* Panel : Panels )
            for( auto* Widget : QList<QWidget*>{ Panel } + Panel->findChildren<QWidget*>() )
                if( !Widget->isWindow() && Widget->internalWinId() ) Result.insert( Widget, { Widget->internalWinId(), Widget->parentWidget() } );
        return Result;
    }
    static QString Moved( const Natives& Before )
    {
        for( auto It = Before.cbegin(); It != Before.cend(); ++It )
            if( It.key()->internalWinId() != It->first || It.key()->parentWidget() != It->second ) return It.key()->metaObject()->className();
        return {};
    }

    const QList<QPointer<CmpPanel>> first_;
    QTemporaryDir                   extra_;
};

// 대상 패널: 둘 · 셋 · 여럿. 복사가 정말 그 폴더로 가는지까지 본다.
inline void PanelTargetsUi( QMainUI* Main )
{
    PanelHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Set = H.Set();
    auto *L = H.At( 0 ), *R = H.At( 1 );
    QCOMPARE( Set->Count(), 2 );
    QCOMPARE( Set->Active(), L );
    QCOMPARE( Set->Target(), R );
    QCOMPARE( Set->Target( R ), L );
    QCOMPARE( Main->TargetPanel(), R );
    QCOMPARE( Set->DisplayName( L ), QStringLiteral( "왼쪽 패널" ) );
    QCOMPARE( Set->DisplayName( R ), QStringLiteral( "오른쪽 패널" ) );
    auto Ask = H.AskCopy();
    QVERIFY( Ask.shown_ );
    QCOMPARE( QDir( Ask.target_ ), QDir( H.Folder( 1 ) ) );

    // 셋: 바로 전에 쓰던 패널이 대상이다.
    if( !H.Room( R, Edge::Bottom ) ) QSKIP( "화면이 작아 패널을 셋으로 나눌 수 없다" );
    PanelHarness::Activate( R );
    auto* C = H.Split( R, Edge::Bottom, "c" );
    QVERIFY( C );
    QCOMPARE( Set->Panels(), ( QList<CmpPanel*>{ L, R, C } ) );
    QCOMPARE( Set->Active(), C );
    QCOMPARE( Set->Target(), R );
    QCOMPARE( Set->DisplayName( R ), QStringLiteral( "오른쪽 위 패널" ) );
    QCOMPARE( Set->DisplayName( C ), QStringLiteral( "오른쪽 아래 패널" ) );
    QVERIFY( H.Focus( 0, "first.txt" ) );
    QCOMPARE( Set->Active(), L );
    QCOMPARE( Set->Target(), C );
    QCOMPARE( Main->TargetPanel(), C );
    QTRY_VERIFY2( H.State().startsWith( QStringLiteral( "복사 · 이동의 대상: 오른쪽 아래 패널 (" ) ), qPrintable( H.State() ) );
    H.Capture( "panels-3" );
    Ask = H.AskCopy( true );
    QVERIFY( Ask.shown_ && Ask.ready_ );
    QCOMPARE( QDir( Ask.target_ ), QDir( H.Path( "c" ) ) );
    QTRY_VERIFY_WITH_TIMEOUT( QFile::exists( H.Path( "c/first.txt" ) ), 15000 );
    QVERIFY( !QFile::exists( H.Folder( 1 ) + "/first.txt" ) );
    for( auto* Dialog : Main->findChildren<QDialog*>( "hc.fileJobs" ) ) Dialog->hide();

    // Tab 은 활성과 대상을 오간다.
    QVERIFY( H.Focus( 0, "second.txt" ) );
    H.Key( Qt::Key_Tab );
    QTRY_COMPARE( Set->Active(), C );
    QTRY_VERIFY( C->isAncestorOf( QApplication::focusWidget() ) );
    QCOMPARE( Set->Target(), L );
    H.Key( Qt::Key_Tab );
    QTRY_COMPARE( Set->Active(), L );

    // 빠른 보기는 대상을 덮는다. 그동안에도 복사는 그 패널에서 보던 폴더로 간다.
    QTRY_VERIFY( L->isAncestorOf( QApplication::focusWidget() ) );
    H.Key( Qt::Key_Q, Qt::ControlModifier );
    QTRY_VERIFY( H.Quick( 2 ) );
    QVERIFY( !H.Quick( 1 ) );
    QCOMPARE( Set->Quick().panel_.data(), C );
    QCOMPARE( Set->Quick().source_.data(), L );
    QVERIFY( H.Focus( 0, "second.txt" ) );
    Ask = H.AskCopy();
    QVERIFY( Ask.shown_ );
    QCOMPARE( QDir( Ask.target_ ), QDir( H.Path( "c" ) ) );
    QVERIFY( H.Focus( 0, "second.txt" ) );
    H.Key( Qt::Key_Q, Qt::ControlModifier );
    QTRY_VERIFY( !H.Quick( 2 ) );

    // 고정하면 최근에 쓴 것과 상관없이 그 패널이다. 고정한 패널에서는 바로 전 패널로 간다.
    PanelHarness::Activate( C );
    PanelHarness::Activate( L );
    Set->Pin( R );
    QCOMPARE( Set->Target(), R );
    Ask = H.AskCopy();
    QCOMPARE( QDir( Ask.target_ ), QDir( H.Folder( 1 ) ) );
    PanelHarness::Activate( R );
    QCOMPARE( Set->Target(), L );
    Set->Pin( nullptr );
    PanelHarness::Activate( C );
    QCOMPARE( Set->Target(), R );
    // 다른 패널에서 보면 지금 쓰는 패널이 바로 전 패널이다.
    QCOMPARE( Set->Target( L ), C );

    // 여럿이면 어느 패널이든 자기 자신이 대상이 되지 않고, 쓴 차례를 거슬러 간다.
    Main->showMaximized();
    QTest::qWait( 200 );
    while( Set->Count() < PanelLayout::MaxPanels )
    {
        CmpPanel* Next = nullptr;
        for( auto* Panel : Set->Panels() )
            for( const auto Where : { Edge::Right, Edge::Bottom } )
                if( !Next && Set->SplitProblem( Panel, Where ).isEmpty() ) Next = H.Split( Panel, Where, QString( "n%1" ).arg( Set->Count() ) );
        if( !Next ) break;
    }
    qInfo() << "panels" << Set->Count() << Main->size() << Main->devicePixelRatio();
    if( Set->Count() == PanelLayout::MaxPanels ) QCOMPARE( Set->SplitProblem( L, Edge::Right ), QStringLiteral( "패널은 여섯 개까지 둘 수 있습니다." ) );
    QVERIFY( Set->Count() > 3 );
    CmpPanel* Previous = Set->Active();
    for( auto* Panel : Set->Panels() + Set->Panels() )
    {
        if( Panel == Previous ) continue;
        PanelHarness::Activate( Panel );
        QCOMPARE( Set->Target(), Previous );
        for( auto* Each : Set->Panels() ) QVERIFY( Set->Target( Each ) && Set->Target( Each ) != Each );
        Previous = Panel;
    }
    H.Capture( "panels-many" );
    Main->showNormal();
}

// 나누기 · 닫기 · 교환 · 배치. 포커스, 매달린 포인터, 창 핸들.
inline void PanelLifetimeUi( QMainUI* Main )
{
    PanelHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Set = H.Set();
    auto *L = H.At( 0 ), *R = H.At( 1 );
    const auto Columns = [] { return settings::AppSettings().Read( settings::Section::Columns ).toObject(); };
    auto Edited = Columns();
    Edited["ColumnsV2/Widths/" + R->ColumnKey() + "/panel-test"] = 7;
    QVERIFY( settings::AppSettings().Put( settings::Section::Columns, Edited ) && settings::AppSettings().Commit() );
    const auto Before = PanelHarness::NativesOf( { L, R } );
    QVERIFY( !Before.isEmpty() );

    if( !H.Room( R, Edge::Bottom ) ) QSKIP( "화면이 작아 패널을 셋으로 나눌 수 없다" );
    PanelHarness::Activate( R );
    QPointer<CmpPanel> C = Set->Split( R, Edge::Bottom );
    QVERIFY( C && H.Loaded( C ) );
    // 키 입력도 새 패널로 간다.
    QCOMPARE( Set->Active(), C.data() );
    QTRY_VERIFY( QApplication::focusWidget() && C->isAncestorOf( QApplication::focusWidget() ) );
    // 같은 폴더를 새 탭 하나로 열고, 열 설정을 물려받는다.
    QCOMPARE( C->TabCount(), 1 );
    QCOMPARE( QDir( C->CurrentPath() ), QDir( R->CurrentPath() ) );
    QVERIFY( C->TabIds() != R->TabIds() );
    const auto Key = "ColumnsV2/Widths/" + C->ColumnKey() + "/panel-test";
    QCOMPARE( Columns().value( Key ).toInt(), 7 );
    QCOMPARE( PanelHarness::Moved( Before ), QString() );
    const auto Three = PanelHarness::NativesOf( Set->Panels() );

    QVERIFY( Set->Exchange( L, C ) );
    QCOMPARE( Set->Panels(), ( QList<CmpPanel*>{ C, R, L } ) );
    QCOMPARE( Set->DisplayName( C ), QStringLiteral( "왼쪽 패널" ) );
    QCOMPARE( PanelHarness::Moved( Three ), QString() );
    QVERIFY( Set->Exchange( L, C ) );
    Set->Equalize();
    H.Solo()->ShowOnly( C );
    QCOMPARE( H.Solo()->Hidden().size(), 2 );
    H.Solo()->ShowBoth();
    QCOMPARE( PanelHarness::Moved( Three ), QString() );

    // 포커스가 든 패널을 닫으면 바로 전 패널이 받는다.
    PanelHarness::Activate( L );
    PanelHarness::Activate( C );
    C->SetFocusView( C->CurrentTabIndex() );
    QTRY_VERIFY( C->isAncestorOf( QApplication::focusWidget() ) );
    const auto Closed = Main->Tabs()->ClosedTabs().size();
    QVERIFY( Set->Close( C ) );
    QCOMPARE( Set->Active(), L );
    QCOMPARE( Set->Target(), R );
    QTRY_VERIFY( QApplication::focusWidget() && L->isAncestorOf( QApplication::focusWidget() ) );
    QTRY_VERIFY( !C );
    QVERIFY( !Columns().contains( Key ) );
    QVERIFY( Columns().contains( "ColumnsV2/Widths/" + R->ColumnKey() + "/panel-test" ) );
    QCOMPARE( Main->Tabs()->ClosedTabs().size(), Closed + 1 );
    QCOMPARE( PanelHarness::Moved( Before ), QString() );

    // 목록이 닫히면 그 목록을 따라가던 미리 보기도 닫힌다.
    QPointer<CmpPanel> D = H.Split( L, Edge::Bottom, "d" );
    QVERIFY( D );
    PanelHarness::Activate( R );
    QVERIFY( H.Focus( H.Index( D ), "in-d.txt" ) );
    H.Key( Qt::Key_Q, Qt::ControlModifier );
    QTRY_VERIFY( H.Quick( H.Index( R ) ) );
    QCOMPARE( Set->Quick().source_.data(), D.data() );
    QVERIFY( Set->Close( D ) );
    QTRY_VERIFY( !D && !Set->Quick().view_ );
    QVERIFY( H.Grid( H.Index( R ) ) );
    // 미리 보기가 있는 패널을 닫아도 목록은 그대로다.
    PanelHarness::Activate( R );
    D = H.Split( R, Edge::Bottom, "e" );
    QVERIFY( D && H.Focus( 0, "first.txt" ) );
    QCOMPARE( Set->Target(), D.data() );
    H.Key( Qt::Key_Q, Qt::ControlModifier );
    QTRY_VERIFY( Set->Quick().view_ && Set->Quick().panel_ == D );
    QVERIFY( Set->Close( D ) );
    QTRY_VERIFY( !D && !Set->Quick().view_ && !Set->Quick().source_ );
    QCOMPARE( H.Current( 0 ), QString( "first.txt" ) );
    QVERIFY( H.Focus( 0, "second.txt" ) );

    // 배치: 넷으로 늘렸다가 둘로 줄이면 남는 탭이 옮겨 간다.
    if( Set->Arrange( PanelLayout::Preset::Four ) )
    {
        QCOMPARE( Set->Count(), 4 );
        QCOMPARE( Set->Active(), L );
        QCOMPARE( Set->Target(), R );
        for( auto* Panel : Set->Panels() ) QVERIFY( H.Loaded( Panel ) );
        QCOMPARE( Set->Active(), L );
        QTRY_VERIFY( QApplication::focusWidget() && L->isAncestorOf( QApplication::focusWidget() ) );
        H.Capture( "panels-4" );
        PanelHarness::Activate( R );
        PanelHarness::Activate( L );
        int Tabs = 0;
        for( auto* Panel : Set->Panels() ) Tabs += Panel->TabCount();
        QVERIFY( Set->Arrange( PanelLayout::Preset::SideBySide ) );
        QCOMPARE( Set->Panels(), ( QList<CmpPanel*>{ L, R } ) );
        QCOMPARE( L->TabCount() + R->TabCount(), Tabs );
        QCOMPARE( PanelHarness::Moved( Before ), QString() );
    }
    Edited = Columns();
    Edited.remove( "ColumnsV2/Widths/" + R->ColumnKey() + "/panel-test" );
    QVERIFY( settings::AppSettings().Put( settings::Section::Columns, Edited ) && settings::AppSettings().Commit() );
}

// 패널 하나: 대상이 없다. 빠른 보기는 임시 칸, 복사는 폴더를 묻는다.
inline void SinglePanelUi( QMainUI* Main )
{
    PanelHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Set = H.Set();
    auto* L = H.At( 0 );
    QVERIFY( Set->Close( H.At( 1 ) ) );
    QCOMPARE( Set->Panels(), QList<CmpPanel*>{ L } );
    QVERIFY( !Set->Target() && !Main->TargetPanel() );
    QVERIFY( !Set->Close( L ) );
    QCOMPARE( Set->DisplayName( L ), QStringLiteral( "패널" ) );
    QTRY_COMPARE( H.State(), QStringLiteral( "패널 하나" ) );
    QTRY_COMPARE( L->width(), H.Splitter()->width() );
    QVERIFY( H.Focus( 0, "first.txt" ) );
    // 키는 다음 차례에 처리된다.
    H.Key( Qt::Key_F11 );
    QTRY_COMPARE( Main->statusBar()->currentMessage(), QStringLiteral( "패널이 하나뿐입니다" ) );
    QVERIFY( !H.Solo()->Active() );
    QVERIFY( !Main->SwapPanels() );
    H.Key( Qt::Key_Tab );
    QCOMPARE( Set->Active(), L );
    QVERIFY( H.Focus( 0, "first.txt" ) );
    auto Ask = H.AskCopy();
    QVERIFY( Ask.shown_ && !Ask.ready_ );
    QCOMPARE( Ask.target_, QString() );

    // 임시 칸은 화면이 닫히면 없어지고, 어느 때도 복사 대상이 아니다.
    QVERIFY( H.Focus( 0, "first.txt" ) );
    QStringList Log;
    const auto Added = QObject::connect( Set, &CPanelSet::panelAdded, Main, [&] { Log << "added"; } );
    const auto Gone = QObject::connect( Set, &CPanelSet::panelRemoving, Main, [&] { Log << "removed"; } );
    H.Key( Qt::Key_Q, Qt::ControlModifier );
    const auto Now = [&] {
        const auto* Quick = TyStCommandMgr::GetInstance()->Bridge()->Action( "hc.viewer.quick" );
        const auto* Focus = QApplication::focusWidget();
        return QString( "temporary=%1 view=%2 log=%3 status=%4 focus=%5 enabled=%6 active=%7 current=%8" )
            .arg( Set->Temporary() != nullptr ).arg( Set->Quick().view_ != nullptr ).arg( Log.join( ',' ), Main->statusBar()->currentMessage(),
                Focus ? QString( Focus->metaObject()->className() ) + '/' + Focus->objectName() : QStringLiteral( "-" ) )
            .arg( Quick && Quick->isEnabled() ).arg( Set->IndexOf( Set->Active() ) ).arg( H.Current( 0 ) );
    };
    QTRY_VERIFY2( Set->Temporary() && Set->Quick().view_, qPrintable( Now() ) );
    QObject::disconnect( Added );
    QObject::disconnect( Gone );
    QPointer<CmpPanel> Beside = Set->Temporary();
    QTRY_VERIFY( Beside->isVisible() && Beside->width() > 100 );
    H.Capture( "single-preview" );
    QCOMPARE( Set->Count(), 1 );
    QVERIFY( !Set->Target() );
    QCOMPARE( Beside->TabLimit(), 1 );
    Beside->AddTab();
    QCOMPARE( Beside->TabCount(), 1 );
    QVERIFY( H.Focus( 0, "second.txt" ) );
    Ask = H.AskCopy();
    QVERIFY( Ask.shown_ );
    QCOMPARE( Ask.target_, QString() );
    QVERIFY( H.Focus( 0, "second.txt" ) );
    H.Key( Qt::Key_Q, Qt::ControlModifier );
    QTRY_VERIFY( !Set->Temporary() && !Beside );
    QVERIFY( !Set->Quick().view_ );
    QTRY_COMPARE( L->width(), H.Splitter()->width() );
    QCOMPARE( H.Current( 0 ), QString( "second.txt" ) );
}

// 셋 이상의 단독 모드와, 창이 좁아 다 들어가지 않을 때.
inline void PanelSoloUi( QMainUI* Main )
{
    PanelHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Set = H.Set();
    auto *L = H.At( 0 ), *R = H.At( 1 );
    if( !H.Room( R, Edge::Bottom ) ) QSKIP( "화면이 작아 패널을 셋으로 나눌 수 없다" );
    auto* C = H.Split( R, Edge::Bottom, "c" );
    QVERIFY( C && H.Focus( 0, "first.txt" ) );
    auto* Tree = Set->Tree();
    const auto Places = [&] { QList<QRect> Result; for( auto* Panel : Set->Panels() ) Result.append( Panel->geometry() ); return Result; };
    const auto Before = Places();
    H.Key( Qt::Key_F11 );
    QTRY_VERIFY( H.Solo()->Active() );
    QVERIFY( L->isVisible() && !R->isVisible() && !C->isVisible() );
    QCOMPARE( L->geometry(), Tree->rect() );
    QCOMPARE( H.Solo()->Hidden(), ( QList<CmpPanel*>{ R, C } ) );
    // 단추와 진행률은 숨은 것 가운데 복사의 대상을 가리킨다.
    QCOMPARE( Set->Target(), C );
    QCOMPARE( H.Solo()->HiddenPanel(), C );
    QCOMPARE( H.State(), QStringLiteral( "단독 모드 · 왼쪽 패널 · 숨은 패널 2개" ) );
    H.Capture( "solo-3" );
    H.Key( Qt::Key_Tab );
    QTRY_COMPARE( Set->Active(), C );
    QVERIFY( C->isVisible() && !L->isVisible() && !R->isVisible() );
    H.Key( Qt::Key_Tab );
    QTRY_COMPARE( Set->Active(), L );
    H.Key( Qt::Key_F11 );
    QTRY_VERIFY( !H.Solo()->Active() );
    QCOMPARE( Places(), Before );

    if( Main->isMaximized() ) return;
    // 낮은 창에는 위아래로 나눈 두 패널이 들어가지 않는다.
    const auto Size = Main->size();
    const int  Need = Tree->MinimumOf( R->Id() ).height() + Tree->MinimumOf( C->Id() ).height();
    Main->resize( Size.width(), Size.height() - Tree->height() + Need - 40 );
    QTest::qWait( 100 );
    if( Tree->Fits() ) qInfo() << "창을 더 줄일 수 없어 좁은 창은 보지 못했다" << Tree->size() << Need;
    else
    {
        QVERIFY( !H.Solo()->Active() );
        QVERIFY( L->isVisible() && !R->isVisible() && !C->isVisible() );
        QCOMPARE( H.State(), QStringLiteral( "왼쪽 패널 · 숨은 패널 2개" ) );
        H.Capture( "narrow-3" );
        QVERIFY( H.Focus( 0, "first.txt" ) );
        H.Key( Qt::Key_Tab );
        QTRY_VERIFY( C->isVisible() && !L->isVisible() );
        H.Key( Qt::Key_Tab );
        QTRY_VERIFY( L->isVisible() && !C->isVisible() );
    }
    Main->resize( Size );
    QTRY_VERIFY( Tree->Fits() && L->isVisible() && R->isVisible() && C->isVisible() );
    QTRY_COMPARE( Places(), Before );
}

// 거절되거나 도중에 대상이 바뀌어도 탭과 배치가 어긋나지 않는다.
inline void PanelGuardsUi( QMainUI* Main )
{
    using enum PanelLayout::Preset;
    PanelHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Set = H.Set();
    auto *L = H.At( 0 ), *R = H.At( 1 );
    const QStringList Names{ "cmpLeftPanel", "cmpRightPanel" };
    const auto Keys = [&] { return QStringList{ L->ColumnKey(), R->ColumnKey() }; };
    {
        // 같은 자리를 두 번 적은 저장 파일로는 아무 패널도 만들지 않는다.
        QWidget   Window;
        auto*     Tree = new CPanelTree( &Window );
        CPanelSet Extra( Tree, nullptr );
        QVERIFY( !Extra.Create( PanelLayout::Make( SideBySide, { "a", "b" } ), { { "a", {}, "x" }, { "a", {}, "y" } } ) );
        QCOMPARE( Extra.Count(), 0 );
        QVERIFY( Tree->findChildren<CmpPanel*>().isEmpty() );
    }

    // 나눴다가 처음 패널을 닫고 끝낸 창은 새로 만든 열 설정 키로 되살아난다.
    const auto Saved = Main->CaptureWorkspace();
    QCOMPARE( Keys(), Names );
    auto Later = Saved;
    Later.solo_["columnKeys"] = QJsonArray{ "panel-test", "cmpLeftPanel" };
    Main->RestoreWorkspace( Later );
    QCOMPARE( Keys(), ( QStringList{ "panel-test", "cmpLeftPanel" } ) );
    QCOMPARE( Main->CaptureWorkspace().solo_["columnKeys"].toVariant().toStringList(), Keys() );
    Main->RestoreWorkspace( Saved );
    QCOMPARE( Set->Panels(), ( QList<CmpPanel*>{ L, R } ) );
    QCOMPARE( Keys(), Names );

    // 탭이 가득 찬 패널에서는 새 탭에 열던 것이 보던 탭을 바꾸지 않는다.
    QVERIFY( H.Go( L, "left" ) && H.Go( R, "right" ) );
    const auto Front = L->TabIds().value( L->CurrentTabIndex() );
    while( L->TabCount() < CmpPanel::MaxTabs ) QVERIFY( L->InsertTab( H.Tab( "left" ), L->TabCount(), false ) >= 0 );
    QVERIFY( !L->AddTab() );
    QVERIFY( !L->AddTabOrTell() );
    QCOMPARE( Main->statusBar()->currentMessage(), QStringLiteral( "왼쪽 패널에는 탭을 64개까지 열 수 있습니다." ) );
    QCOMPARE( L->TabIds().value( L->CurrentTabIndex() ), Front );

    if( !H.Room( R, Edge::Bottom ) ) QSKIP( "화면이 작아 패널을 셋으로 나눌 수 없다" );
    auto* C = H.Split( R, Edge::Bottom, "c" );
    QVERIFY( C );
    // 남길 두 패널에 탭이 다 들어가지 않으면 그대로 둔다.
    PanelHarness::Activate( L );
    PanelHarness::Activate( C );
    auto Before = H.Shape();
    QVERIFY( !Set->ArrangeProblem( SideBySide ).isEmpty() );
    QVERIFY( !Set->Arrange( SideBySide ) );
    QCOMPARE( H.Shape(), Before );
    Main->RestoreWorkspace( Saved );
    QCOMPARE( H.Shape(), Before );
    QCOMPARE( Main->statusBar()->currentMessage(), QStringLiteral( "닫지 못한 탭이 있어 저장된 탭을 되살리지 않았습니다." ) );
    QVERIFY( H.Go( L, "left" ) );

    // 도구 탭도 화면이 살아 있는 채로 옮겨 간다. 하나라도 옮기지 못하면 배치와 탭이 그대로다.
    auto* Tool = new CViewT;
    QVERIFY( L->OpenToolTab( new CViewT, "L" ) >= 0 && C->OpenToolTab( Tool, "C" ) >= 0 );
    PanelHarness::Activate( C );
    PanelHarness::Activate( R );
    Before = H.Shape();
    const auto OfL = L->TabIds(), OfC = C->TabIds();
    const int  Seen = L->CurrentTabIndex();
    QCOMPARE( Set->ArrangeProblem( SideBySide ), QString() );
    CTabTransfer::failAfterForTest_ = int( OfC.size() );
    QVERIFY( !Set->Arrange( SideBySide ) );
    CTabTransfer::failAfterForTest_ = 0;
    QCOMPARE( H.Shape(), Before );
    QVERIFY( C->isAncestorOf( Tool ) );
    QCOMPARE( Set->Active(), R );
    QCOMPARE( Set->Target(), C );
    QVERIFY( Set->Arrange( SideBySide ) );
    QCOMPARE( Set->Panels(), ( QList<CmpPanel*>{ L, R } ) );
    QCOMPARE( L->TabIds(), OfL + OfC );
    QCOMPARE( L->CurrentTabIndex(), Seen );
    QVERIFY( L->isAncestorOf( Tool ) );
    QCOMPARE( Set->Active(), R );
    QCOMPARE( Set->Target(), L );
    for( int Index = L->TabCount() - 1; Index >= 0; --Index ) if( L->IsToolTab( Index ) ) QVERIFY( L->CloseQuickView( Index ) );
    QVERIFY( H.Go( L, "left" ) && H.Room( R, Edge::Bottom ) );
    C = H.Split( R, Edge::Bottom, "c" );
    QVERIFY( C );

    // 묶음의 오른쪽 탭은 둘째 패널이 아니라 대상 패널에 열린다.
    PanelHarness::Activate( L );
    Set->Pin( C );
    tabs::Group Group;
    Group.left_ = { H.Tab( "left" ) };
    Group.right_ = { H.Tab( "c" ) };
    const int InR = R->TabCount(), InC = C->TabCount();
    QCOMPARE( Main->Tabs()->OpenGroup( Group ), 2 );
    QCOMPARE( R->TabCount(), InR );
    QCOMPARE( C->TabCount(), InC + 1 );

    // 미리 보기가 있는 탭을 다른 패널로 옮긴 뒤에도 그 자리에서 닫힌다.
    const auto Previews = [&] {
        int Result = 0;
        for( auto* Panel : Set->Shown() )
            for( int Index = 0; Index < Panel->TabCount(); ++Index ) if( qobject_cast<CQuickView*>( Panel->GetFocusView( Index ) ) ) ++Result;
        return Result;
    };
    QVERIFY( H.Go( L, "left" ) && H.Focus( 0, "in-left.txt" ) );
    H.Key( Qt::Key_Q, Qt::ControlModifier );
    QTRY_VERIFY( Set->Quick().view_ && Set->Quick().panel_ == C );
    QVERIFY( C->MoveTabTo( R, C->CurrentTabIndex() ) );
    QCOMPARE( Set->Quick().panel_.data(), R );
    QCOMPARE( Set->Quick().source_.data(), L );
    QCOMPARE( Previews(), 1 );
    QVERIFY( H.Focus( 0, "in-left.txt" ) );
    H.Key( Qt::Key_Q, Qt::ControlModifier );
    QTRY_VERIFY( !Set->Quick().view_ );
    QCOMPARE( Previews(), 0 );

    // 원본 패널을 닫으면 다른 패널에 열어 둔 상세도 함께 닫힌다.
    QVERIFY( H.Go( R, "right" ) );
    PanelHarness::Activate( R );
    QVERIFY( R->ShowSystemView( 1 ) );
    H.Run( "hc.viewer.quick" );
    const auto Detail = [&] { return qobject_cast<CSystemDetailView*>( C->GetFocusView( C->CurrentTabIndex() ) ); };
    QTRY_VERIFY( Detail() && Detail()->Source() == R->SystemView() );
    // 열린 탭 메뉴는 그 패널과 함께 없어진다.
    Main->Tabs()->OpenTabMenu( R, 0, R->mapToGlobal( QPoint( 20, 40 ) ), false );
    QPointer<QMenu> Menu = Main->findChild<QMenu*>( "hc.tabMenu" );
    QVERIFY( Menu && Menu->isVisible() );
    Set->Pin( nullptr );
    QVERIFY( Set->Close( R ) );
    QVERIFY( !Detail() );
    QTRY_VERIFY( !Menu );
    QCOMPARE( Set->Panels(), ( QList<CmpPanel*>{ L, C } ) );
}

// 대상 패널의 압축 파일을 미리 보기가 덮고 있어도 복사는 그 안으로 들어간다. Pack( 압축 파일, 폴더, 이름들 ), Packed( 압축 파일 ).
inline void PanelCoveredTargetUi( QMainUI* Main, const std::function<bool( QString, QString, QStringList )>& Pack, const std::function<QMap<QString, QByteArray>( QString )>& Packed )
{
    PanelHarness H( Main );
    QVERIFY( H.Prepare() );
    auto* Set = H.Set();
    auto *L = H.At( 0 ), *R = H.At( 1 );
    if( !H.Room( R, Edge::Bottom ) ) QSKIP( "화면이 작아 패널을 셋으로 나눌 수 없다" );
    PanelHarness::Activate( R );
    auto* C = H.Split( R, Edge::Bottom, "c" );
    QVERIFY( C );
    const auto File = H.Path( "c/box.7z" );
    QVERIFY( Pack( File, H.Path( "c" ), { "in-c.txt" } ) );
    C->ChangeCurrentPath( QDir::toNativeSeparators( H.Path( "c" ) ), {} );
    QVERIFY( QTest::qWaitFor( [&] { return H.Focus( 2, "box.7z" ); }, 10000 ) );
    C->ReturnOnCurrentTab( H.Grid( 2 )->ViewIndex( [&] {
        const auto* Folder = H.Model( 2 );
        for( int Row = 0; Row < Folder->rowCount(); ++Row ) if( const auto At = Folder->index( Row, 0 ); Folder->GetName( At ) == "box.7z" ) return At;
        return QModelIndex{};
    }() ) );
    QTRY_VERIFY_WITH_TIMEOUT( H.Model( 2 ) && H.Model( 2 )->WorkspaceLocation().kind_ == storage::LocatorKind::Archive && !H.Model( 2 )->IsLoading(), 15000 );
    QVERIFY( H.Focus( 0, "second.txt" ) );
    QCOMPARE( Set->Target(), C );
    H.Key( Qt::Key_Q, Qt::ControlModifier );
    QTRY_VERIFY( H.Quick( 2 ) );
    QVERIFY( H.Focus( 0, "second.txt" ) );
    // 창이 좁으면 목록과 미리 보기만 남기고, 상태 줄은 숨은 패널의 수를 적는다. 넓혀서 대상이 보일 때를 본다.
    if( H.Solo()->IsHidden( R ) )
    {
        Main->showMaximized();
        QTest::qWait( 300 );
        QVERIFY( H.Focus( 0, "second.txt" ) );
        if( H.Solo()->IsHidden( R ) ) qInfo() << "화면이 좁아 대상 패널의 상태 글은 보지 못했다" << Main->size() << Main->devicePixelRatio();
    }
    if( !H.Solo()->IsHidden( R ) ) QTRY_VERIFY2( H.State().contains( "box.7z" ), qPrintable( H.State() ) );
    const auto Ask = H.AskCopy( true );
    QVERIFY( Ask.shown_ && Ask.ready_ );
    QTRY_VERIFY_WITH_TIMEOUT( Packed( File ).contains( "second.txt" ), 20000 );
    QVERIFY( !QFile::exists( H.Folder( 1 ) + "/second.txt" ) && !QFile::exists( H.Path( "c/second.txt" ) ) );
    for( auto* Dialog : Main->findChildren<QDialog*>( "hc.fileJobs" ) ) Dialog->hide();
}
}
