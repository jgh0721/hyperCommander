#include "stdafx.h"

/// 모듈
/// UIs
#include "HyperCommander/UIs/panelTree.hpp"
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QDirIterator>
#include <QLineEdit>
#include <QMainWindow>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QSplitter>
#include <QTest>
#include <QVBoxLayout>

using hc::workspace::Edge;
using hc::workspace::PanelLayout;

namespace
{
// 자체 창 핸들을 가진 화면(웹 · 터미널)을 품은 패널을 흉내 낸다.
class Pane : public QWidget
{
  public:
    explicit Pane( QSize Least = { 300, 160 } ) : least_( Least )
    {
        auto* Layout = new QVBoxLayout( this );
        edit_ = new QLineEdit;
        native_ = new QWidget;
        native_->setAttribute( Qt::WA_NativeWindow );
        Layout->addWidget( edit_ );
        Layout->addWidget( native_, 1 );
    }
    QSize      minimumSizeHint() const override { return least_; }
    QSize      sizeHint() const override { return least_ * 2; }
    QSize      least_;
    QLineEdit* edit_;
    QWidget*   native_;
};

class Bench
{
  public:
    explicit Bench( PanelLayout::Preset Kind, QSize Size, QSize Least = { 300, 160 } )
    {
        QStringList Ids;
        for( int Index = 0; Index < PanelLayout::PresetCount( Kind ); ++Index ) Ids.append( QString( "p%1" ).arg( Index ) );
        tree_ = new CPanelTree;
        window_.setCentralWidget( tree_ );
        for( const auto& Id : Ids ) Add( Id, Least );
        tree_->SetLayout( PanelLayout::Make( Kind, Ids ) );
        window_.resize( Size );
        window_.show();
        (void)QTest::qWaitForWindowExposed( &window_ );
    }
    Pane* Add( const QString& Id, QSize Least = { 300, 160 } )
    {
        auto* Panel = new Pane( Least );
        tree_->Insert( Id, Panel );
        panes_[Id] = Panel;
        return Panel;
    }
    Pane*                 At( const QString& Id ) const { return panes_.value( Id ); }
    QMainWindow           window_;
    CPanelTree*           tree_ = nullptr;
    QHash<QString, Pane*> panes_;
};

void Drag( CPanelTreeHandle* Handle, int Delta )
{
    const auto From = Handle->rect().center();
    const auto Start = Handle->mapToGlobal( From );
    QTest::mousePress( Handle, Qt::LeftButton, {}, From );
    const auto  To = Start + ( Handle->Orientation() == Qt::Horizontal ? QPoint( Delta, 0 ) : QPoint( 0, Delta ) );
    QMouseEvent Move( QEvent::MouseMove, QPointF( Handle->mapFromGlobal( To ) ), QPointF( To ), Qt::NoButton, Qt::LeftButton, {} );
    QApplication::sendEvent( Handle, &Move );
    QTest::mouseRelease( Handle, Qt::LeftButton, {}, Handle->rect().center() );
}
}

class PanelTreeTests : public QObject
{
    Q_OBJECT
  private slots:
    // 두 패널은 QSplitter 와 같은 자리에 놓이고, 저장한 바이트도 서로 읽는다.
    void sameAsSplitter()
    {
        Bench B( PanelLayout::Preset::SideBySide, { 1207, 640 } );
        QMainWindow Window;
        auto*       Splitter = new QSplitter;
        Splitter->setChildrenCollapsible( false );
        Splitter->addWidget( new Pane );
        Splitter->addWidget( new Pane );
        Window.setCentralWidget( Splitter );
        Window.resize( B.window_.size() );
        Window.show();
        QVERIFY( QTest::qWaitForWindowExposed( &Window ) );
        QCOMPARE( B.tree_->HandleWidth(), Splitter->handleWidth() );
        QCOMPARE( B.tree_->minimumSizeHint(), Splitter->minimumSizeHint() );
        for( const int Left : { 600, 431, 350, 700, 100, 1100 } )
        {
            const int Right = Splitter->width() - Splitter->handleWidth() - Left;
            Splitter->setSizes( { Left, Right } );
            QVERIFY( B.tree_->SetWidths( Left, Right ) );
            QCOMPARE( B.tree_->Widths(), Splitter->sizes() );
            QCOMPARE( B.At( "p1" )->x(), Splitter->widget( 1 )->x() );
            // 옛 값을 읽는다.
            const auto Saved = Splitter->saveState();
            QVERIFY( B.tree_->SetWidths( 500, 500 ) && B.tree_->RestoreSplitter( Saved ) );
            QCOMPARE( B.tree_->Widths(), Splitter->sizes() );
            // 새로 쓴 값을 예전 QSplitter 가 읽는다.
            const auto Mine = B.tree_->SaveSplitter();
            const auto Expected = Splitter->sizes();
            Splitter->setSizes( { 500, 500 } );
            QVERIFY( Splitter->restoreState( Mine ) );
            QCOMPARE( Splitter->sizes(), Expected );
        }
        QVERIFY( !B.tree_->RestoreSplitter( "invalid" ) );
        // 창 너비가 바뀌어도 비율을 지킨다.
        QVERIFY( B.tree_->SetWidths( 800, 400 ) );
        B.window_.resize( 1807, 640 );
        QTRY_COMPARE( B.tree_->width(), 1807 );
        QVERIFY( qAbs( B.tree_->Widths().at( 0 ) * 2 - B.tree_->Widths().at( 1 ) * 4 ) <= 12 );
    }

    // 어떤 배치와 모양에서도 부모와 창 핸들이 그대로다.
    void parentsAndHandlesStay()
    {
        Bench B( PanelLayout::Preset::SideBySide, { 1600, 900 } );
        for( const auto* Id : { "p2", "p3", "t" } ) B.Add( Id );
        QHash<QString, WId> Before;
        for( auto It = B.panes_.cbegin(); It != B.panes_.cend(); ++It ) Before[It.key()] = It.value()->native_->winId();
        const auto Same = [&] {
            for( auto It = B.panes_.cbegin(); It != B.panes_.cend(); ++It )
                if( It.value()->parentWidget() != B.tree_ || It.value()->native_->internalWinId() != Before[It.key()] ) return false;
            return true;
        };
        auto Layout = B.tree_->Layout();
        QVERIFY( Layout.Split( "p1", Edge::Bottom, "p2" ) && B.tree_->SetLayout( Layout ) );
        QVERIFY( Same() && B.At( "p2" )->isVisible() );
        QVERIFY( Layout.Split( "p0", Edge::Right, "p3" ) && B.tree_->SetLayout( Layout ) );
        QVERIFY( Same() );
        QVERIFY( Layout.Exchange( "p0", "p2" ) && B.tree_->SetLayout( Layout ) );
        QVERIFY( Same() );
        B.tree_->ShowSingle( B.At( "p1" ) );
        QVERIFY( Same() && B.At( "p1" )->size() == B.tree_->size() && !B.At( "p0" )->isVisible() );
        B.tree_->ShowCover( B.At( "p1" ), B.At( "p0" ) );
        QVERIFY( Same() );
        B.tree_->ShowDetail( B.At( "p0" ), B.At( "p1" ), 480, 384, 640 );
        QVERIFY( Same() );
        B.tree_->ShowAll();
        QVERIFY( Layout.Remove( "p3" ) && B.tree_->SetLayout( Layout ) );
        QVERIFY( Same() && !B.At( "p3" )->isVisible() );
        B.tree_->SetTemporary( "t", "p1" );
        QVERIFY( Same() && B.At( "t" )->isVisible() && !B.tree_->Layout().Contains( "t" ) );
        B.tree_->SetTemporary( {} );
        QVERIFY( Same() && !B.At( "t" )->isVisible() );
        // 받아 두지 않은 패널이 든 배치는 쓰지 않는다.
        auto Wrong = Layout;
        QVERIFY( Wrong.Split( "p1", Edge::Left, "none" ) && !B.tree_->SetLayout( Wrong ) );
        QCOMPARE( B.tree_->Layout(), Layout );
    }

    // 덮인 목록은 보이지 않지만 키 입력을 계속 받는다.
    void coveredListKeepsFocus()
    {
        Bench B( PanelLayout::Preset::SideBySide, { 1200, 700 } );
        B.window_.activateWindow();
        B.At( "p0" )->edit_->setFocus();
        QTRY_VERIFY( B.At( "p0" )->edit_->hasFocus() );
        B.tree_->ShowCover( B.At( "p1" ), B.At( "p0" ) );
        QVERIFY( B.At( "p0" )->edit_->hasFocus() && B.At( "p0" )->isVisible() );
        QCOMPARE( B.At( "p1" )->geometry(), B.tree_->rect() );
        QCOMPARE( B.At( "p0" )->size(), B.tree_->size() );
        QVERIFY( !B.At( "p0" )->geometry().intersects( B.tree_->rect() ) );
        QTest::keyClicks( QApplication::focusWidget(), "ab" );
        QCOMPARE( B.At( "p0" )->edit_->text(), QString( "ab" ) );
        B.tree_->ShowAll();
        QVERIFY( B.At( "p0" )->edit_->hasFocus() );
    }

    // 숨기기 전에 알린다. 그때 대신 보일 패널은 이미 보인다.
    void tellsBeforeHiding()
    {
        Bench B( PanelLayout::Preset::SideBySide, { 1200, 700 } );
        B.window_.activateWindow();
        B.At( "p1" )->edit_->setFocus();
        QTRY_VERIFY( B.At( "p1" )->edit_->hasFocus() );
        int Told = 0;
        connect( B.tree_, &CPanelTree::aboutToHide, this, [&]( QWidget* Panel ) {
            ++Told;
            QCOMPARE( Panel, B.At( "p1" ) );
            QVERIFY( Panel->isVisible() && B.At( "p0" )->isVisible() );
            B.At( "p0" )->edit_->setFocus();
        } );
        B.tree_->ShowSingle( B.At( "p0" ) );
        QCOMPARE( Told, 1 );
        QVERIFY( B.At( "p0" )->edit_->hasFocus() );
    }

    // 셋 이상이 들어가지 않으면 알리고, 넓어지면 되돌린다. 둘은 창의 최소 크기가 막는다.
    void minimumSizes()
    {
        const QSize Least( 400, 240 );
        Bench       Two( PanelLayout::Preset::SideBySide, { 1000, 600 }, Least );
        QCOMPARE( Two.tree_->minimumSizeHint(), QSize( 800 + Two.tree_->HandleWidth(), 240 ) );
        Two.window_.resize( 300, 100 );
        QTest::qWait( 20 );
        QVERIFY( Two.tree_->width() >= 800 && Two.tree_->Fits() );

        Bench      Three( PanelLayout::Preset::OneAndTwo, { 1300, 700 }, Least );
        QSignalSpy Changed( Three.tree_, &CPanelTree::fitsChanged );
        QVERIFY( Three.tree_->Fits() );
        for( auto* Panel : Three.panes_ ) QVERIFY( Panel->width() >= 400 && Panel->height() >= 240 );
        Three.window_.resize( 700, 700 );
        QTRY_VERIFY( !Three.tree_->Fits() );
        QCOMPARE( Changed.size(), 1 );
        QCOMPARE( Three.tree_->minimumSizeHint(), Least );
        Three.window_.resize( 1300, 400 );
        QTRY_COMPARE( Three.tree_->height(), 400 );
        QVERIFY( !Three.tree_->Fits() );
        Three.window_.resize( 1300, 700 );
        QTRY_VERIFY( Three.tree_->Fits() );
        QCOMPARE( Changed.size(), 2 );
    }

    // 끌면 그 경계의 두 패널만 바뀌고, 두 번 누르면 둘이 같아진다.
    void handles()
    {
        Bench B( PanelLayout::Preset::One, { 1606, 700 } );
        for( const auto* Id : { "p1", "p2" } ) B.Add( Id );
        auto Layout = B.tree_->Layout();
        QVERIFY( Layout.Split( "p0", Edge::Right, "p1" ) && Layout.Split( "p1", Edge::Right, "p2" ) );
        Layout.Equalize();
        QVERIFY( B.tree_->SetLayout( Layout ) );
        const auto Before = B.tree_->Widths();
        QCOMPARE( B.tree_->Handles().size(), 2 );
        QSignalSpy Moved( B.tree_, &CPanelTree::handleMoved );
        Drag( B.tree_->Handles().at( 0 ), 90 );
        QCOMPARE( Moved.size(), 1 );
        QVERIFY( qAbs( B.tree_->Widths().at( 0 ) - Before[0] - 90 ) <= 1 && qAbs( B.tree_->Widths().at( 1 ) - Before[1] + 90 ) <= 1 );
        QCOMPARE( B.tree_->Widths().at( 2 ), Before[2] );
        // 최소 너비에서 멈춘다.
        Drag( B.tree_->Handles().at( 0 ), 2000 );
        QCOMPARE( B.tree_->Widths().at( 1 ), 300 );
        QCOMPARE( B.tree_->Widths().at( 2 ), Before[2] );
        QTest::mouseDClick( B.tree_->Handles().at( 0 ), Qt::LeftButton );
        QVERIFY( qAbs( B.tree_->Widths().at( 0 ) - B.tree_->Widths().at( 1 ) ) <= 1 );
        QCOMPARE( B.tree_->Widths().at( 2 ), Before[2] );
        QCOMPARE( B.tree_->Handles().at( 0 )->cursor().shape(), Qt::SplitHCursor );
        QVERIFY( Layout.Split( "p2", Edge::Bottom, "p3" ) );
        B.Add( "p3" );
        QVERIFY( B.tree_->SetLayout( Layout ) );
        QCOMPARE( std::ranges::count_if( B.tree_->Handles(), []( const CPanelTreeHandle* Handle ) { return Handle->cursor().shape() == Qt::SplitVCursor; } ), 1 );
    }

    void detailColumn()
    {
        Bench B( PanelLayout::Preset::SideBySide, { 1600, 700 } );
        QVERIFY( B.tree_->SetWidths( 500, 1100 ) );
        const auto Before = B.tree_->Widths();
        B.tree_->ShowDetail( B.At( "p0" ), B.At( "p1" ), 480, 384, 640 );
        QCOMPARE( B.tree_->DetailWidth(), 480 );
        QCOMPARE( B.At( "p1" )->width(), 480 );
        QCOMPARE( B.At( "p1" )->geometry().right(), B.tree_->rect().right() );
        // 창이 바뀌면 목록만 바뀐다.
        B.window_.resize( 1400, 700 );
        QTRY_COMPARE( B.tree_->width(), 1400 );
        QCOMPARE( B.At( "p1" )->width(), 480 );
        Drag( B.tree_->Handles().at( 0 ), 1000 );
        QCOMPARE( B.At( "p1" )->width(), 384 );
        Drag( B.tree_->Handles().at( 0 ), -2000 );
        QCOMPARE( B.At( "p0" )->width(), 640 );
        B.window_.resize( 1600, 700 );
        QTRY_COMPARE( B.tree_->width(), 1600 );
        // 배치의 비율은 그동안 바뀌지 않는다.
        B.tree_->ShowAll();
        QCOMPARE( B.tree_->Widths(), Before );
    }

    // 배치 · 최소 크기 · 비율은 배율이 바뀌어도 논리 픽셀로 같다. 배율은 시험을 부를 때 QT_SCALE_FACTOR 로 준다.
    void scaleFactor()
    {
        Bench B( PanelLayout::Preset::Four, { 1210, 808 }, { 384, 240 } );
        QVERIFY( B.tree_->Fits() );
        for( auto* Panel : B.panes_ ) QVERIFY( Panel->width() >= 384 && Panel->height() >= 240 );
        QRegion Covered;
        for( auto* Panel : B.panes_ ) { QVERIFY( !Covered.intersects( Panel->geometry() ) ); Covered += Panel->geometry(); }
        for( auto* Handle : B.tree_->Handles() ) { QVERIFY( !Covered.intersects( Handle->geometry() ) ); Covered += Handle->geometry(); }
        QCOMPARE( Covered, QRegion( B.tree_->rect() ) );
        qInfo() << "device pixel ratio" << B.window_.devicePixelRatio();
    }

    // 제품 코드는 패널을 이름이나 왼쪽 · 오른쪽으로 찾지 않는다. 반대 패널을 찾는 곳이 하나라도 남으면 셋 이상에서 엉뚱한 폴더로
    // 복사한다.
    void noPanelByName()
    {
        const QString Root = QStringLiteral( HC_SOURCE_DIR );
        if( !QFileInfo::exists( Root + "/HyperCommander" ) ) QSKIP( "소스가 없는 곳에서는 훑지 않는다." );
        // 처음 두 패널의 이름을 붙이는 곳과, 예전 저장 값을 옮길 때 그 열 설정을 잇는 곳.
        const QHash<QString, int> Named{ { "HyperCommander/UIs/panelSet.cpp", 1 }, { "HyperCommander/UIs/dlgMain.cpp", 0 }, { "UniqueLibs/workspace/workspaceState.cpp", 2 } };
        const QRegularExpression  Name( "cmp(Left|Right)Panel" ), Side( "\\b(IsLeft|SetSide|SetFromLeft)\\s*\\(" ), Every( "findChild(ren)?\\s*<\\s*CmpPanel\\b" );
        QStringList               Wrong;
        int                       Files = 0;
        for( const auto* Folder : { "HyperCommander", "UniqueLibs", "commonLibs" } )
        {
            QDirIterator It( Root + '/' + Folder, { "*.cpp", "*.hpp", "*.h", "*.cc", "*.hxx", "*.ui", "*.inl" }, QDir::Files, QDirIterator::Subdirectories );
            while( It.hasNext() )
            {
                QFile File( It.next() );
                QVERIFY( File.open( QIODevice::ReadOnly ) );
                ++Files;
                const auto Path = QDir( Root ).relativeFilePath( File.fileName() );
                int        Names = 0, Line = 0;
                for( const auto& Text : QString::fromUtf8( File.readAll() ).split( '\n' ) )
                {
                    ++Line;
                    if( Text.contains( Name ) ) ++Names;
                    // 콤보 상자의 IsLeft( 글자를 왼쪽에 두는가 )는 패널이 아니다.
                    if( ( Text.contains( Side ) && !Path.contains( "uiComboBoxWidget" ) ) || Text.contains( Every ) ) Wrong.append( QString( "%1:%2 %3" ).arg( Path ).arg( Line ).arg( Text.trimmed() ) );
                }
                if( Names > Named.value( Path ) ) Wrong.append( QString( "%1: 이름 %2줄" ).arg( Path ).arg( Names ) );
            }
        }
        QVERIFY2( Files > 500, qPrintable( QString::number( Files ) ) );
        QVERIFY2( Wrong.isEmpty(), qPrintable( '\n' + Wrong.join( '\n' ) ) );
    }
};

QTEST_MAIN( PanelTreeTests )
#include "treeTests.moc"
