#include "stdafx.h"
#include "bookBoards.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <QSignalSpy>
#include <QAccessible>
#include <QTemporaryFile>
#include <QCompleter>
#include <QPlainTextEdit>
#include <QToolButton>
#include <QWindow>
#include <cmath>

using namespace hc::books;
using namespace hc::books::ui;
using ShelfPtr = std::unique_ptr<ShelfPage>;
using InfoPtr = std::unique_ptr<BookInfoPage>;
class BookUiTests final : public QObject
{
    Q_OBJECT
  private slots:
    void initTestCase()
    {
        auto& Manager = fm::style::ThemeManager::instance();
        Manager.setDesign( fm::style::Design::PaperFluent );
        Manager.setScheme( fm::style::ThemeManager::Scheme::Light );
        Manager.install( *qApp );
        QFont Font( "Malgun Gothic" );
        Font.setPixelSize( 15 );
        QApplication::setFont( Font );
        QApplication::setFont( Font, "QMenu" );
        QApplication::setFont( Font, "QMenuBar" );
        Manager.setUiFontPx( 15 );
        QCOMPARE( QApplication::font().pixelSize(), 15 );
    }
    void defaults()
    {
        ShelfState Initial;
        QCOMPARE( Initial.view_, View::Cover );
        QCOMPARE( Initial.layout_, Layout::Both );
        QVERIFY( !Initial.follow_ );
        QVERIFY( ShelfPage::staticMetaObject.inherits( &BookPage::staticMetaObject ) );
        QVERIFY( BookInfoPage::staticMetaObject.inherits( &BookPage::staticMetaObject ) );
        QVERIFY( SettingsPage::staticMetaObject.inherits( &QWidget::staticMetaObject ) );
        auto Books = fixture();
        QCOMPARE( Books.volumeCount_, 52 );
        QCOMPARE( Books.works_.size(), 20 );
    }
    void selectionAndKeyboard()
    {
        ShelfPtr P( CreateShelfPage( nullptr ) );
        setupShelf( P.get(), fixture() );
        QList<Action> Commands;
        Selection Value;
        connect( P.get(), &BookPage::actionRequested, this, [&]( Action A, Selection S ) {
            Commands << A;
            Value = S;
        } );
        auto* Moon = control( P.get(), "달빛 식당, 12권 중 3권 · 19 %" );
        QVERIFY( Moon );
        QVERIFY( QAccessible::queryAccessibleInterface( Moon )->text( QAccessible::Name ).contains( "달빛 식당" ) );
        QTest::mouseClick( Moon, Qt::LeftButton );
        QCOMPARE( Commands.last(), Action::Select );
        QCOMPARE( Value.volumeId_, "moon:3" );
        QTest::mouseDClick( Moon, Qt::LeftButton );
        QCOMPARE( Commands.last(), Action::Resume );
        std::unique_ptr<QWidget> Bar( CreateLayoutBar( nullptr, P.get() ) );
        Bar->show();
        auto* Follow = control( Bar.get(), "선택 따라가기" );
        QVERIFY( Follow );
        Follow->click();
        QCOMPARE( Commands.last(), Action::Preview );
        auto* Grid = P->findChild<QWidget*>( "bookGrid" );
        QTest::keyClick( Grid, Qt::Key_Right );
        QCOMPARE( Value.workId_, "cat" );
        QCOMPARE( Commands.last(), Action::Preview );
        QTest::keyClick( Grid, Qt::Key_Return );
        QCOMPARE( Commands.last(), Action::Resume );
        QVERIFY( P->Capture().follow_ );
        QCOMPARE( P->Capture().selection_.workId_, "cat" );
        control( P.get(), "책등" )->click();
        settle();
        QCOMPARE( P->Capture().view_, View::Spine );
        QTest::keyClick( Grid, Qt::Key_Home );
        QTest::keyClick( Grid, Qt::Key_Right );
        QCOMPARE( Value.volumeId_, "moon:2" );
        control( P.get(), "목록" )->click();
        settle();
        QCOMPARE( P->Capture().view_, View::List );
        control( Bar.get(), "뷰어 넓게" )->click();
        QCOMPARE( P->Capture().layout_, Layout::ReadWide );
        control( Bar.get(), "책장 넓게" )->click();
        QCOMPARE( P->Capture().layout_, Layout::ShelfWide );
        QTest::keyClick( Grid, Qt::Key_Return );
        QCOMPARE( P->Capture().layout_, Layout::Both );
    }
    void statusAndRestore()
    {
        auto L = fixture();
        ShelfPtr Page( CreateShelfPage( nullptr ) );
        ShelfState S;
        S.view_ = View::Spine;
        S.selection_ = { "moon", "moon:6" };
        S.grouped_ = false;
        S.query_.sort_ = Sort::Author;
        setupShelf( Page.get(), L, S );
        QCOMPARE( Page->Capture().selection_.volumeId_, "moon:6" );
        QCOMPARE( Page->Capture().query_.sort_, Sort::Author );
        QVERIFY( !Page->Capture().grouped_ );
        ScanStatus Status;
        Status.running_ = true;
        Status.found_ = 12;
        Status.folder_ = "D:\\책";
        Page->SetScanStatus( Status );
        settle();
        QSignalSpy Actions( Page.get(), &BookPage::actionRequested );
        auto* Stop = control( Page.get(), "멈추기" );
        QVERIFY( Stop );
        Stop->click();
        QCOMPARE( Actions.size(), 1 );
        Status.running_ = false;
        Status.offline_ = true;
        Page->SetScanStatus( Status );
        settle();
        QSignalSpy Retry( Page.get(), &ShelfPage::retryRequested );
        auto* Reconnect = control( Page.get(), "다시 연결" );
        QVERIFY( Reconnect );
        Reconnect->click();
        QCOMPARE( Retry.size(), 1 );
        QCOMPARE( Retry.first().first().toString(), Status.folder_ );
    }
    void folderStartAndCancel()
    {
        ShelfPtr P( CreateShelfPage( nullptr ) );
        P->SetSuggestions( { { Folder{ "D:\\책" }, 0, 2 }, { Folder{ "D:\\문서" }, 0, 0, 4 } } );
        P->resize( 1084, 790 );
        P->show();
        settle();
        QList<Folder> Picked;
        connect( P.get(), &ShelfPage::foldersRequested, this, [&]( QList<Folder> F ) { Picked = F; } );
        auto* Make = control( P.get(), "고른 폴더 1개로 책장 만들기" );
        QVERIFY( Make );
        Make->click();
        QCOMPARE( Picked.size(), 1 );
        QCOMPARE( Picked.first().path_, "D:\\책" );
        std::unique_ptr<FolderDialog> Box( CreateFolderDialog( nullptr, Picked.first() ) );
        int Sent = 0;
        Folder Last;
        connect( Box.get(), &FolderDialog::folderAccepted, this, [&]( Folder F ) {
            Last = F;
            ++Sent;
        } );
        QSignalSpy Previews( Box.get(), &FolderDialog::previewRequested );
        Box->show();
        QTRY_COMPARE( Previews.size(), 1 );
        auto* Pdf = control( Box.get(), "PDF" );
        QVERIFY( Pdf && !Pdf->isChecked() );
        Pdf->click();
        Box->reject();
        QCOMPARE( Sent, 0 );
        Box->show();
        control( Box.get(), "bookAccept" )->click();
        QCOMPARE( Sent, 1 );
        QVERIFY( Last.kinds_.contains( Kind::Pdf ) );
    }
    void filtersAndTree()
    {
        ShelfPtr P( CreateShelfPage( nullptr ) );
        auto L = fixture();
        setupShelf( P.get(), L );
        int Queries = 0;
        Query Last;
        connect( P.get(), &ShelfPage::queryRequested, this, [&]( Query Q ) {
            Last = Q;
            ++Queries;
        } );
        P->SetListing( L );
        QCOMPARE( Queries, 0 );
        settle();
        auto* Tree = P->findChild<QListWidget*>();
        Tree->setCurrentRow( 1 );
        QTest::keyClick( Tree, Qt::Key_Return );
        QCOMPARE( Last.category_, "reading" );
        settle();
        auto* Genre = control( P.get(), "filter.genre" );
        QVERIFY( Genre );
        Genre->click();
        settle();
        auto* M = qobject_cast<QMenu*>( QApplication::activePopupWidget() );
        QVERIFY( M );
        auto* Popup = static_cast<Menu*>( M );
        const auto Panel = Genre->mapFromGlobal( M->pos() ) + QPoint( Popup->shadowMargins().left(), Popup->shadowMargins().top() );
        QVERIFY( qAbs( Panel.x() ) <= 1 );
        QVERIFY( qAbs( Panel.y() - Genre->height() - 12 ) <= 1 );
        auto* SF = action( M, "SF" );
        QVERIFY( SF );
        QVERIFY( SF->text().endsWith( "2" ) );
        SF->trigger();
        auto* Comedy = action( M, "코미디" );
        QVERIFY( Comedy );
        Comedy->trigger();
        QCOMPARE( Last.filters_.value( "genre" ), QStringList( { "SF", "코미디" } ) );
        M->close();
        settle();
        P->SetSearch( "한서우" );
        QCOMPARE( Last.text_, "한서우" );
        settle();
        auto* Clear = control( P.get(), "지우기" );
        QVERIFY( Clear );
        Clear->click();
        QVERIFY( Last.filters_.isEmpty() );
        QVERIFY( Last.text_.isEmpty() );
    }
    void dragShelf()
    {
        auto L = fixture();
        ShelfPtr P( CreateShelfPage( nullptr ) );
        setupShelf( P.get(), L );
        ShelfItems Changed;
        connect( P.get(), &BookPage::changeRequested, this, [&]( Change C ) { Changed = std::get<ShelfItems>( C ); } );
        auto* Tree = P->findChild<QListWidget*>();
        auto At = [&]( int I ) { return Tree->visualItemRect( Tree->item( I ) ).center(); };
        sendDrag( Tree->viewport(), At( 9 ), "net", true );
        QVERIFY( Changed.shelfId_.isEmpty() );
        sendDrag( Tree->viewport(), At( 6 ), "net", true );
        QCOMPARE( Changed.shelfId_, "bed" );
        QVERIFY( Changed.add_.contains( "net" ) );
        auto* Undo = control( P.get(), "되돌리기" );
        QVERIFY( Undo );
        Undo->click();
        QVERIFY( Changed.add_.isEmpty() );
        QCOMPARE( Changed.remove_, QStringList{ "net" } );
    }
    void infoAndMenus()
    {
        auto L = fixture();
        InfoPtr P( CreateBookInfoPage( nullptr ) );
        auto W = findWork( L, "roof" );
        P->SetWork( W, {}, L.shelves_ );
        P->resize( 810, 814 );
        P->show();
        settle();
        QList<Change> Changes;
        connect( P.get(), &BookPage::changeRequested, this, [&]( Change C ) { Changes << C; } );
        Selection Last;
        Action Command;
        connect( P.get(), &BookPage::actionRequested, this, [&]( Action A, Selection S ) {
            Last = S;
            Command = A;
        } );
        auto* Gap = control( P.get(), "2권 없음" );
        QVERIFY( Gap && !Gap->isEnabled() );
        auto* V3 = control( P.get(), "3권" );
        QVERIFY( V3 );
        V3->click();
        QCOMPARE( Last.volumeId_, "roof:3" );
        QCOMPARE( Command, Action::Resume );
        control( P.get(), "4점" )->click();
        QCOMPARE( std::get<Rate>( Changes.last() ).rating_, 4 );
        auto Trigger = [&]( QString Name ) {
            showMenu( P.get() );
            auto* M = qobject_cast<QMenu*>( QApplication::activePopupWidget() );
            QVERIFY( M );
            auto* A = action( M, Name );
            QVERIFY( A );
            A->trigger();
            M->close();
            settle();
        };
        Trigger( "파일 삭제…" );
        QCOMPARE( Command, Action::DeleteFile );
        QCOMPARE( Changes.size(), 1 );
        Trigger( "책장에서 빼기" );
        QCOMPARE( std::get<HideVolumes>( Changes.last() ).volumeIds_.size(), 2 );
        auto* Undo = control( P.get(), "되돌리기" );
        QVERIFY( Undo );
        Undo->click();
        QVERIFY( !std::get<HideVolumes>( Changes.last() ).hidden_ );
        Trigger( "시리즈 고치기…" );
        auto* Box = activeBox();
        QVERIFY( Box );
        auto* Table = Box->findChild<QTableWidget*>();
        QVERIFY( Table );
        Table->item( 1, 1 )->setText( "번외" );
        control( Box, "bookAccept" )->click();
        QCOMPARE( std::get<FixSeries>( Changes.last() ).numbersByVolume_.value( "roof:3" ), "번외" );
    }
    void shelfConfirm()
    {
        ShelfPtr P( CreateShelfPage( nullptr ) );
        auto L = fixture();
        setupShelf( P.get(), L );
        QList<Change> Changes;
        connect( P.get(), &BookPage::changeRequested, this, [&]( Change C ) { Changes << C; } );
        auto S = L.shelves_.first();
        removeShelf( P.get(), S, [] {} );
        auto* Dialog = activeBox();
        QVERIFY( Dialog );
        Dialog->reject();
        QVERIFY( Changes.isEmpty() );
        removeShelf( P.get(), S, [] {} );
        Dialog = activeBox();
        QVERIFY( Dialog );
        control( Dialog, "bookAccept" )->click();
        QCOMPARE( std::get<RemoveShelf>( Changes.last() ).shelfId_, "bed" );
        shelfName( P.get(), S );
        Dialog = activeBox();
        QVERIFY( Dialog );
        Dialog->findChild<QLineEdit*>()->setText( "다음 책" );
        control( Dialog, "bookAccept" )->click();
        QCOMPARE( std::get<Shelf>( Changes.last() ).name_, "다음 책" );
        P->SetSearch( "달빛" );
        settle();
        auto* Save = control( P.get(), "책장으로 저장" );
        QVERIFY( Save );
        Save->click();
        Dialog = activeBox();
        QVERIFY( Dialog );
        control( Dialog, "bookAccept" )->click();
        QCOMPARE( std::get<Shelf>( Changes.last() ).query_.text_, "달빛" );
        auto NewShelf = std::get<Shelf>( Changes.last() );
        NewShelf.id_ = "saved";
        L.shelves_ << NewShelf;
        ++L.revision_;
        P->SetListing( L );
        settle();
        auto* Undo = control( P.get(), "되돌리기" );
        QVERIFY( Undo );
        Undo->click();
        QCOMPARE( std::get<RemoveShelf>( Changes.last() ).shelfId_, "saved" );
    }
    void restoreScroll()
    {
        auto L = fixture();
        ShelfPtr Page( CreateShelfPage( nullptr ) );
        ShelfState S;
        S.view_ = View::Cover;
        setupShelf( Page.get(), L, S );
        auto* Grid = Page->findChild<QWidget*>( "bookGrid" );
        QTest::keyClick( Grid, Qt::Key_End );
        settle();
        auto Saved = Page->Capture();
        QVERIFY( Saved.scroll_ > 0 );
        QTest::keyClick( Grid, Qt::Key_Home );
        Page->Restore( Saved );
        Page->SetListing( L );
        settle();
        QCOMPARE( Page->Capture().scroll_, Saved.scroll_ );
        QCOMPARE( Page->Capture().selection_.workId_, Saved.selection_.workId_ );
        Page->SetSettings( fixtureSettings() );
        settle();
        QCOMPARE( Page->Capture().scroll_, Saved.scroll_ );
    }
    void settingsAndErrors()
    {
        std::unique_ptr<SettingsPage> P( CreateSettingsPage( nullptr ) );
        P->resize( 1059, 828 );
        P->show();
        auto S = fixtureSettings();
        S.newDays_ = 23;
        QSignalSpy Edits( P.get(), &SettingsPage::edited );
        P->SetSettings( S, {}, 0 );
        P->SetFolderCounts( { { "D:\\만화", 5 } } );
        QCOMPARE( Edits.size(), 0 );
        QCOMPARE( P->Capture().newDays_, 23 );
        QCOMPARE( P->findChild<QTableWidget*>()->item( 0, 3 )->text(), "5" );
        control( P.get(), "시리즈로 묶기" )->click();
        QCOMPARE( Edits.size(), 1 );
        QVERIFY( !P->Capture().grouped_ );
        auto V = fixture().works_.first().volumes_.first();
        V.availability_ = Availability::Locked;
        std::unique_ptr<ErrorPage> Error( CreateErrorPage( nullptr, "moon", V ) );
        Error->resize( 812, 480 );
        Error->show();
        settle();
        auto* Edit = Error->findChild<QLineEdit*>();
        QVERIFY( Edit );
        QCOMPARE( Edit->echoMode(), QLineEdit::Password );
        int Calls = 0;
        connect( Error.get(), &ErrorPage::unlockRequested, this, [&]( Selection S, const QString& Text, bool Save ) {
            QCOMPARE( S.volumeId_, V.id_ );
            QVERIFY( Text == "test" );
            QVERIFY( !Save );
            QVERIFY( Edit->text().isEmpty() );
            ++Calls;
        } );
        QTest::keyClicks( Edit, "test" );
        QTest::keyClick( Edit, Qt::Key_Return );
        QCOMPARE( Calls, 1 );
    }
    void performance()
    {
        auto Sample = fixture();
        Listing L;
        L.volumeCount_ = 10000;
        L.categories_["all"] = 10000;
        for ( int I = 0; I < 10000; ++I )
        {
            Work W = Sample.works_[1];
            W.id_ = QString::number( I );
            W.volumes_.first().coverKey_ = W.id_;
            W.currentVolumeId_ = W.volumes_.first().id_ = W.id_;
            L.works_ << W;
        }
        Listing Filter = L;
        Filter.works_ = L.works_.mid( 5000 );
        Filter.volumeCount_ = 5000;
        Filter.query_.text_ = "고양이";
        QElapsedTimer Clock;
        Clock.start();
        ShelfPtr Page( CreateShelfPage( nullptr ) );
        QSet<QString> Keys;
        connect( Page.get(), &BookPage::coverRequested, this, [&]( Cover C ) { Keys.insert( C.key_ ); } );
        setupShelf( Page.get(), L );
        auto First = Clock.elapsed();
        QVERIFY( !Keys.isEmpty() );
        QVERIFY( Keys.size() <= 24 );
        QVERIFY( !Keys.contains( "9999" ) );
        Keys.clear();
        Clock.restart();
        Page->SetSearch( Filter.query_.text_ );
        Page->SetListing( Filter );
        settle();
        auto Second = Clock.elapsed();
        auto* Grid = Page->findChild<QWidget*>( "bookGrid" );
        QTest::keyClick( Grid, Qt::Key_End );
        settle();
        QVERIFY( Keys.contains( "9999" ) );
        QVERIFY( Page->Capture().scroll_ > 0 );
        QVERIFY( Keys.size() <= 48 );
        qInfo() << "10k initial ms" << First << "filter ms" << Second;
        QVERIFY( First < 300 );
        QVERIFY( Second < 100 );
    }
    void coverCacheAndEmptyQuery()
    {
        auto L = fixture();
        ShelfPtr Page( CreateShelfPage( nullptr ) );
        QHash<QString, int> Counts;
        connect( Page.get(), &BookPage::coverRequested, Page.get(), [&]( Cover C ) {
            ++Counts[C.key_];
            // 작은 원본은 요청 경계보다 작게 돌아올 수 있다.
            QImage Small( 12, 16, QImage::Format_RGB32 );
            Small.fill( Qt::blue );
            Page->SetCover( C.key_, Small );
        } );
        setupShelf( Page.get(), L );
        settle();
        QCOMPARE( Counts.value( "c-moon3" ), 1 );
        QVERIFY( !Counts.contains( "c-scan" ) );
        Page->SetSearch( "없음" );
        L.works_.clear();
        L.volumeCount_ = 0;
        Page->SetListing( L );
        settle();
        auto* Clear = control( Page.get(), "필터 지우기" );
        QVERIFY( Clear );
        Clear->click();
        QVERIFY( Page->Capture().query_.text_.isEmpty() );
    }
    void submenus()
    {
        auto L = fixture();
        InfoPtr Page( CreateBookInfoPage( nullptr ) );
        Page->resize( 810, 814 );
        Page->SetWork( L.works_.front(), {}, L.shelves_ );
        Page->show();
        QList<Change> Changes;
        connect( Page.get(), &BookPage::changeRequested, this, [&]( Change Value ) { Changes << Value; } );
        showMenu( Page.get() );
        auto* Menu = qobject_cast<QMenu*>( QApplication::activePopupWidget() );
        QVERIFY( Menu );
        auto* States = action( Menu, "읽기 상태" );
        auto* Stars = action( Menu, "별점" );
        auto* Insert = action( Menu, "책장에 넣기" );
        QVERIFY( States && Stars && Insert );
        action( States->menu(), "다 읽음" )->trigger();
        QCOMPARE( Changes.size(), 1 );
        auto Done = std::get<SetReadings>( Changes.last() );
        QCOMPARE( Done.items_.size(), 12 );
        for ( int I = 0; I < 12; ++I )
        {
            QCOMPARE( Done.items_[I].volumeId_, L.works_.first().volumes_[I].id_ );
            QCOMPARE( Done.items_[I].reading_.state_, ReadState::Done );
        }
        auto* Undo = control( Page.get(), "되돌리기" );
        QVERIFY( Undo );
        Undo->click();
        QCOMPARE( Changes.size(), 2 );
        auto Restored = std::get<SetReadings>( Changes.last() );
        QCOMPARE( Restored.items_.size(), 12 );
        auto Original = Restored.items_[2].reading_;
        QCOMPARE( Original.position_.page_, 35 );
        QCOMPARE( Original.state_, ReadState::Reading );
        QCOMPARE( Original.lastReadMs_, L.works_.first().volumes_[2].reading_.lastReadMs_ );
        Changes.clear();
        action( States->menu(), "읽는 중" )->trigger();
        auto Reading = std::get<SetReadings>( Changes.last() );
        QCOMPARE( Reading.items_.size(), 1 );
        QCOMPARE( Reading.items_.first().volumeId_, "moon:3" );
        QCOMPARE( Reading.items_.first().reading_.position_.page_, Original.position_.page_ );
        QCOMPARE( Reading.items_.first().reading_.position_.progress_, Original.position_.progress_ );
        Changes.clear();
        action( States->menu(), "안 읽음" )->trigger();
        auto Unread = std::get<SetReadings>( Changes.last() );
        QCOMPARE( Unread.items_.size(), 12 );
        QCOMPARE( Unread.items_[2].reading_.position_.page_, -1 );
        action( Stars->menu(), "매기지 않음" )->trigger();
        QCOMPARE( std::get<Rate>( Changes.last() ).rating_, 0 );
        action( Insert->menu(), "아이와 함께" )->trigger();
        const auto Added = std::get<ShelfItems>( Changes.last() );
        QCOMPARE( Added.add_, QStringList{ "moon" } );
        QVERIFY( Added.remove_.isEmpty() );
        Menu->close();
        for ( auto& S : L.shelves_ )
            if ( S.id_ == Added.shelfId_ )
            {
                S.name_ = "나중에";
                S.workIds_ << "moon" << "another";
            }
        Page->SetWork( L.works_.front(), {}, L.shelves_ );
        Undo = control( Page.get(), "되돌리기" );
        QVERIFY( Undo );
        Undo->click();
        auto Updated = std::get<ShelfItems>( Changes.last() );
        QCOMPARE( Updated.shelfId_, Added.shelfId_ );
        QCOMPARE( Updated.remove_, QStringList{ "moon" } );
        QVERIFY( Updated.add_.isEmpty() );
    }
    void countAndAccessibility()
    {
        auto L = fixture();
        ShelfPtr P( CreateShelfPage( nullptr ) );
        setupShelf( P.get(), L );
        auto* Tree = P->findChild<QListWidget*>( "bookTree" );
        QVERIFY( Tree );
        QCOMPARE( Tree->item( 1 )->data( Qt::UserRole + 3 ).toInt(), 6 );
        QCOMPARE( Tree->item( 1 )->data( Qt::AccessibleTextRole ).toString(), "읽는 중, 6" );
        auto Grab = [&] {
            auto R = Tree->visualItemRect( Tree->item( 1 ) );
            R.setLeft( R.right() - 42 );
            R.setRight( R.right() - 12 );
            return Tree->viewport()->grab( R ).toImage();
        };
        auto Six = Grab();
        L.categories_["reading"] = 0;
        P->SetListing( L );
        settle();
        QCOMPARE( Tree->item( 1 )->data( Qt::UserRole + 3 ), QVariant( 0 ) );
        auto Zero = Grab();
        QVERIFY( Six != Zero );
        Tree->item( 1 )->setData( Qt::UserRole + 3, QVariant() );
        QVERIFY( Grab() != Zero );
    }
    void stableControls()
    {
        auto L = fixture();
        ShelfPtr P( CreateShelfPage( nullptr ) );
        setupShelf( P.get(), L );
        ScanStatus Scan;
        Scan.running_ = true;
        Scan.found_ = 52;
        P->SetScanStatus( Scan );
        settle();
        QSignalSpy Commands( P.get(), &BookPage::actionRequested );
        auto Press = [&]( QString Name ) {
            QPointer<QAbstractButton> B = control( P.get(), Name );
            QVERIFY( B );
            B->setFocus();
            QTest::mousePress( B, Qt::LeftButton );
            QVERIFY( B->isDown() );
            ++Scan.processed_;
            P->SetScanStatus( Scan );
            P->SetListing( L );
            settle();
            QVERIFY( B );
            QVERIFY( B == control( P.get(), Name ) );
            QVERIFY( B->hasFocus() );
            QTest::mouseRelease( B, Qt::LeftButton );
            settle();
        };
        Press( "멈추기" );
        QCOMPARE( Commands.count(), 1 );
        Press( "목록" );
        QCOMPARE( P->Capture().view_, View::List );
        Press( "filter.genre" );
        QVERIFY( QApplication::activePopupWidget() );
        QApplication::activePopupWidget()->close();
        settle();
        InfoPtr Info( CreateBookInfoPage( nullptr ) );
        Info->resize( 810, 490 );
        auto Work = L.works_.first();
        Info->SetWork( Work, {}, L.shelves_ );
        Info->show();
        settle();
        auto* Area = Info->findChild<QScrollArea*>();
        QVERIFY( Area );
        Area->verticalScrollBar()->setValue( 75 );
        settle();
        auto Offset = Area->verticalScrollBar()->value();
        QVERIFY( Offset > 0 );
        QPointer<QAbstractButton> Resume = control( Info.get(), "bookResume" );
        QVERIFY( Resume );
        Resume->setFocus();
        QSignalSpy Open( Info.get(), &BookPage::actionRequested );
        QTest::mousePress( Resume, Qt::LeftButton );
        Info->SetWork( Work, {}, L.shelves_ );
        settle();
        QVERIFY( Resume && Resume == control( Info.get(), "bookResume" ) && Resume->hasFocus() );
        Work.rating_ = 1;
        Info->SetWork( Work, {}, L.shelves_ );
        settle();
        QVERIFY( Resume && Resume->isDown() );
        QTest::mouseRelease( Resume, Qt::LeftButton );
        QCOMPARE( Open.count(), 1 );
        QTRY_VERIFY( Resume.isNull() );
        QTRY_VERIFY( control( Info.get(), "bookResume" )->hasFocus() );
        QCOMPARE( Info->findChild<QScrollArea*>()->verticalScrollBar()->value(), Offset );
    }
    void shortcuts()
    {
        ShelfPtr P( CreateShelfPage( nullptr ) );
        setupShelf( P.get(), fixture() );
        auto* Grid = P->findChild<QWidget*>( "bookGrid" );
        QList<Action> Actions;
        connect( P.get(), &BookPage::actionRequested, this, [&]( Action A, Selection ) { Actions.append( A ); } );
        QTest::keyClick( Grid, Qt::Key_Home );
        for ( auto Pair : QList<QPair<Qt::Key, Action>>{
                  { Qt::Key_F3, Action::Separate }, { Qt::Key_F4, Action::Edit }, { Qt::Key_Delete, Action::DeleteFile } } )
        {
            QTest::keyClick( Grid, Pair.first );
            QCOMPARE( Actions.last(), Pair.second );
        }
        QTest::keyClick( Grid, Qt::Key_Q, Qt::ControlModifier );
        QVERIFY( P->Capture().follow_ );
        QKeyEvent Letter( QEvent::KeyPress, 0, Qt::NoModifier, "퇴" );
        QApplication::sendEvent( Grid, &Letter );
        QCOMPARE( P->Capture().selection_.workId_, "cat" );
        QInputMethodEvent Commit;
        Commit.setCommitString( "달" );
        QApplication::sendEvent( Grid, &Commit );
        QCOMPARE( P->Capture().selection_.workId_, "moon" );
        for ( auto K : { Qt::Key_Menu, Qt::Key_F10 } )
        {
            QTest::keyClick( Grid, K, K == Qt::Key_Menu ? Qt::NoModifier : Qt::ShiftModifier );
            settle();
            auto* M = qobject_cast<QMenu*>( QApplication::activePopupWidget() );
            QVERIFY( M );
            QVERIFY( action( M, "따로 보기" ) );
            M->close();
            settle();
        }
    }
    void selectionInView()
    {
        auto L = fixture();
        ShelfPtr P( CreateShelfPage( nullptr ) );
        setupShelf( P.get(), L );
        auto* Grid = P->findChild<QWidget*>( "bookGrid" );
        QTest::keyClick( Grid, Qt::Key_End );
        settle();
        auto Id = P->Capture().selection_.workId_;
        QVERIFY( !Id.isEmpty() );
        for ( auto Name : { "목록", "시리즈로 묶기", "표지", "책등" } )
        {
            auto* B = control( P.get(), Name );
            QVERIFY( B );
            B->click();
            settle();
            QCOMPARE( P->Capture().selection_.workId_, Id );
            QVERIFY( P->Capture().scroll_ > 0 );
        }
        control( P.get(), "정렬" )->click();
        settle();
        auto* M = qobject_cast<QMenu*>( QApplication::activePopupWidget() );
        QVERIFY( M );
        action( M, "제목 순" )->trigger();
        M->close();
        L.works_.move( L.works_.size() - 1, 0 );
        P->SetListing( L );
        settle();
        QCOMPARE( P->Capture().scroll_, 0 );
    }
    void thumbnailAndSpines()
    {
        auto L = fixture();
        ShelfPtr P( CreateShelfPage( nullptr ) );
        Covers Cache( P.get() );
        auto W = L.works_.front();
        auto Key = W.volumes_.first().coverKey_;
        QImage Large( 600, 900, QImage::Format_RGB32 );
        for ( int X = 0; X < 600; ++X )
            for ( int Y = 0; Y < 900; ++Y )
                Large.setPixelColor( X, Y, ( X + Y ) % 2 ? Qt::white : Qt::black );
        Cache.Put( Key, Large );
        auto Sample = [&]() {
            QImage Picture( 39, 56, QImage::Format_ARGB32 );
            Picture.fill( Qt::transparent );
            QPainter Draw( &Picture );
            Cache.Paint( Draw, Picture.rect(), W, W.volumes_.first() );
            Draw.end();
            return Picture.pixelColor( 19, 28 );
        };
        QVERIFY( qAbs( Sample().red() - 127 ) < 6 );
        Large.fill( Qt::red );
        Cache.Put( Key, Large );
        QCOMPARE( Sample(), QColor( Qt::red ) );
        auto Red = Cache.Spine( W );
        QVERIFY( Red.red() > Red.green() );
        QVERIFY( Red.red() < 245 );
        Large.fill( Qt::white );
        Cache.Put( Key, Large );
        const auto Neutral = Cache.Spine( W );
        QVERIFY( Neutral.red() <= 118 && Neutral.green() <= 118 && Neutral.blue() <= 118 );
        Large.fill( Qt::blue );
        Cache.Put( Key, Large );
        QCOMPARE( Cache.Spine( W ), QColor( Qt::blue ) );
        // 표지가 없는 권도 같은 작품의 책등 색으로 칠한다.
        auto Bare = W.volumes_.first();
        Bare.coverKey_.clear();
        QImage Blank( 39, 56, QImage::Format_ARGB32 );
        {
            QPainter Draw( &Blank );
            Cache.Paint( Draw, Blank.rect(), W, Bare );
        }
        QCOMPARE( Blank.pixelColor( 5, 5 ), Cache.Spine( W ) );
        // 연결이 끊긴 책은 책장 타일만 흐려진다. 책 정보의 큰 표지는 원래 색이다.
        Large.fill( Qt::red );
        Cache.Put( Key, Large );
        auto Away = W.volumes_.first();
        Away.availability_ = Availability::Offline;
        for ( bool Tile : { false, true } )
        {
            QImage Picture( 120, 171, QImage::Format_ARGB32 );
            {
                QPainter Draw( &Picture );
                Cache.Paint( Draw, Picture.rect(), W, Away, false, false, Tile );
            }
            const auto Middle = Picture.pixelColor( 60, 80 );
            QCOMPARE( Middle == QColor( Qt::red ), !Tile );
        }
        Large.fill( Qt::blue );
        Cache.Put( Key, Large );
        CoverWidget Stack( &Cache, W, 0, { 200, 285 }, true );
        auto Layers = Stack.grab().toImage();
        QVERIFY( Layers.pixelColor( Layers.width() / 2, 0 ) != Layers.pixelColor( Layers.width() / 2, 2 ) );
        auto Art = Cache.DragCover( W, 0, 1. ).toImage();
        QCOMPARE( Art.pixelColor( 42, 55 ), QColor( Qt::blue ) );
        QCOMPARE( Art.pixelColor( 0, 0 ).alpha(), 0 );
        QHash<QString, int> Requested;
        connect( P.get(), &BookPage::coverRequested, this, [&]( Cover C ) { ++Requested[C.key_]; } );
        ShelfState State;
        State.view_ = View::Spine;
        L.continuing_.clear();
        setupShelf( P.get(), L, State );
        settle();
        QCOMPARE( Requested.value( Key ), 1 );
        QVERIFY( !Requested.contains( "c-moon2" ) );
        QVERIFY( Requested.size() <= L.works_.size() );
    }
    void spineArea()
    {
        ShelfPtr Page( CreateShelfPage( nullptr ) );
        Covers Cache( Page.get() );
        auto Work = findWork( fixture(), "inn" );
        auto Pick = [&]( QColor Base, int RedPixels ) {
            QImage Image( 24, 34, QImage::Format_RGB32 );
            Image.fill( Base );
            for ( int I = 0; I < RedPixels; ++I )
                Image.setPixelColor( I % 24, I / 24, QColor::fromHsv( I % 2 ? 354 : 6, 235, 190 ) );
            Cache.Put( Work.volumes_.first().coverKey_, Image );
            return Cache.Spine( Work ).toRgb();
        };
        // 816픽셀 중 65개는 8% 미만, 66개는 8% 이상이다. 빨간색은 색상환 양끝에 걸친다.
        QCOMPARE( Pick( QColor( 100, 100, 100 ), 65 ).hsvSaturation(), 0 );
        auto Red = Pick( QColor( 100, 100, 100 ), 66 );
        QVERIFY( Red.red() > Red.green() * 3 );
        auto Green = Pick( QColor( 61, 90, 69 ), 200 );
        QVERIFY( Green.green() > Green.red() );
    }
    void spineSamples()
    {
        const auto Root = qEnvironmentVariable( "HC_BOOK_UI_IMAGES" );
        if ( Root.isEmpty() )
            QSKIP( "HC_BOOK_UI_IMAGES is required for reference cover colors" );
        // sian/src/data.mjs의 책별 기준색이다.
        const QHash<QString, QString> Colors{
            { "moon", "#27345E" },  { "cat", "#4A3B6B" },    { "alley", "#24364A" },  { "silver", "#6A5B8C" },
            { "net", "#1F4FA3" },   { "summer", "#C79A10" }, { "diver", "#123A5E" },  { "season", "#2B313B" },
            { "birds", "#4C7A55" }, { "rail", "#7A5A34" },   { "roof", "#A83226" },   { "inn", "#24523F" },
            { "fox", "#B8455A" },   { "wave", "#1C5C73" },   { "north", "#5E8B69" },  { "algo", "#3A424E" },
            { "type", "#C63A25" },  { "bread", "#A8662C" },  { "camera", "#5F5E55" }, { "scan", "#8B8A7C" } };
        const QSet<QString> Must{ "inn", "north", "rail", "silver", "moon", "net", "summer", "roof" };
        ShelfPtr Page( CreateShelfPage( nullptr ) );
        Covers Cache( Page.get() );
        int Matches = 0;
        QStringList Missed;
        auto L = fixture();
        QCOMPARE( L.works_.size(), 20 );
        for ( const auto& W : std::as_const( L.works_ ) )
        {
            auto It =
                std::find_if( W.volumes_.cbegin(), W.volumes_.cend(), []( const Volume& V ) { return !V.coverKey_.isEmpty(); } );
            QVERIFY( It != W.volumes_.cend() );
            QImage Image( QDir( Root ).filePath( It->coverKey_ + ".png" ) );
            QVERIFY( !Image.isNull() );
            Cache.Put( It->coverKey_, Image );
            const auto Ink = Cache.Spine( W ).toRgb();
            const auto Expected = QColor( Colors.value( W.id_ ) );
            QVERIFY( Expected.isValid() );
            auto Linear = []( double X ) { return X <= .04045 ? X / 12.92 : std::pow( ( X + .055 ) / 1.055, 2.4 ); };
            double Y = .2126 * Linear( Ink.redF() ) + .7152 * Linear( Ink.greenF() ) + .0722 * Linear( Ink.blueF() );
            QVERIFY( 1.05 / ( Y + .05 ) >= 4.5 );
            int D = qAbs( Ink.hsvHue() - Expected.hsvHue() );
            D = qMin( D, 360 - D );
            bool Same = Ink.hsvSaturationF() < .12 && Expected.hsvSaturationF() < .12;
            Same |= Ink.hsvHue() >= 0 && D <= 30;
            qInfo() << W.id_ << Ink.name() << Expected.name() << D << Same;
            if ( Same )
                ++Matches;
            else if ( Must.contains( W.id_ ) )
                Missed << W.id_;
        }
        qInfo() << "matching colors" << Matches;
        QVERIFY2( Missed.isEmpty(), qPrintable( Missed.join( ", " ) ) );
        QVERIFY( Matches >= 16 );
    }
    void initialFocus()
    {
        ShelfPtr Page( CreateShelfPage( nullptr ) );
        auto L = fixture();
        setupShelf( Page.get(), L );
        Covers Cache( Page.get() );
        L.query_.text_ = "달빛";
        for ( int I = 0; I < 4; ++I )
        {
            if ( I == 0 )
                saveShelf( Page.get(), L, &Cache );
            else if ( I == 1 )
                shelfName( Page.get(), {} );
            else if ( I == 2 )
                shelfName( Page.get(), L.shelves_.first() );
            else
                seriesFix( Page.get(), L.works_.first() );
            auto* Box = activeBox();
            QVERIFY( Box );
            auto* Name = Box->findChild<QLineEdit*>();
            QVERIFY( Name );
            QCOMPARE( Box->focusWidget(), Name );
            QCOMPARE( QApplication::focusWidget(), Name );
            QCOMPARE( Name->selectedText(), Name->text() );
            Box->reject();
            settle();
        }
        for ( auto Path : { "", "D:\\책" } )
        {
            std::unique_ptr<FolderDialog> Box( CreateFolderDialog( nullptr, Folder{ Path } ) );
            Box->show();
            settle();
            auto* Target = Box->findChild<QWidget*>( *Path ? "bookAccept" : "bookFolderPath" );
            QVERIFY( Target );
            QCOMPARE( Box->focusWidget(), Target );
            QCOMPARE( QApplication::focusWidget(), Target );
            Box->reject();
            settle();
        }
    }
    void metadataDialog_data()
    {
        QTest::addColumn<QString>( "Id" );
        QTest::newRow( "epub" ) << QString( "alley" );
        QTest::newRow( "pdf" ) << QString( "net" );
    }
    void metadataDialog()
    {
        QFETCH( QString, Id );
        auto V = findWork( fixture(), Id ).volumes_.first();
        V.path_ = QString( "D:\\책\\긴 제목 %1.책" ).arg( QString( 120, 'A' ) );
        V.metadata_.direction_ = Direction::RightToLeft;
        V.metadata_.series_ = "처음 읽는 책";
        V.metadata_.number_ = "2";
        V.metadata_.summary_ = "첫 줄\n다음 줄";
        QWidget Parent;
        Parent.setGeometry( 120, 90, 1000, 700 );
        Parent.show();
        settle();
        QList<EditMetadata> Changes;
        auto Open = [&] {
            auto* Box = CreateMetadataDialog( &Parent, V, { "추리", "SF", " 판타지 ", "판타지" } );
            connect( Box, &MetadataDialog::changeRequested, &Parent, [&]( Change C ) { Changes << std::get<EditMetadata>( C ); } );
            Box->open();
            settle();
            return Box;
        };
        auto* Box = Open();
        QVERIFY( Box->isVisible() );
        QVERIFY( ( Box->frameGeometry().center() - Parent.mapToGlobal( Parent.rect().center() ) ).manhattanLength() <= 2 );
        auto Field = [&]( QString Name ) -> QLineEdit* {
            for ( auto* Edit : Box->findChildren<QLineEdit*>() )
                if ( Edit->accessibleName() == Name )
                    return Edit;
            return nullptr;
        };
        auto* Save = control( Box, "bookAccept" );
        QVERIFY( Save && !Save->isEnabled() );
        for ( auto Key : { "제목", "시리즈", "권", "작가", "출판사", "나온 해", "장르" } )
            QVERIFY2( Field( Key ), Key );
        auto* Title = Field( "제목" );
        QCOMPARE( Box->focusWidget(), Title );
        QCOMPARE( QApplication::focusWidget(), Title );
        QCOMPARE( Title->selectedText(), V.metadata_.title_ );
        QCOMPARE( Field( "작가" )->text(), V.metadata_.author_ );
        QCOMPARE( Field( "출판사" )->text(), V.metadata_.publisher_ );
        QCOMPARE( Field( "시리즈" )->text(), V.metadata_.series_ );
        QCOMPARE( Field( "권" )->text(), V.metadata_.number_ );
        auto* Year = Field( "나온 해" );
        QCOMPARE( Year->text(), QString::number( V.metadata_.year_ ) );
        auto* Genres = Field( "장르" );
        QCOMPARE( Genres->text(), V.metadata_.genres_.join( ", " ) );
        auto* Summary = Box->findChild<QPlainTextEdit*>();
        QVERIFY( Summary );
        QCOMPARE( Summary->toPlainText(), V.metadata_.summary_ );
        auto Message = [&]( QString Fragment ) {
            for ( auto* L : Box->findChildren<QLabel*>() )
                if ( L->isVisible() && L->text().contains( Fragment ) )
                    return true;
            return false;
        };
        QVERIFY( Message( "긴 제목" ) && Message( "…" ) && Message( ".책" ) );
        Title->setText( "  " );
        QVERIFY( !Save->isEnabled() && Message( "제목을 입력" ) );
        QTest::keyClick( Title, Qt::Key_Return );
        QVERIFY( Changes.isEmpty() && Box->isVisible() );
        Title->setText( V.metadata_.title_ );
        QVERIFY( !Save->isEnabled() );
        QTest::keyClick( Title, Qt::Key_Tab );
        QCOMPARE( Box->focusWidget(), Field( "시리즈" ) );
        Title->setText( "새 제목" );
        QVERIFY( Save->isEnabled() );
        for ( auto Bad : { "0", "10000", "-1", "20.3", "년" } )
        {
            Year->setText( Bad );
            QVERIFY( !Save->isEnabled() && Message( "9999" ) );
            Box->accept();
            QVERIFY( Changes.isEmpty() && Box->isVisible() );
        }
        for ( auto Good : { "", "1", "9999" } )
        {
            Year->setText( Good );
            QVERIFY( Save->isEnabled() );
        }
        Field( "시리즈" )->setText( " 새 시리즈 " );
        Field( "권" )->setText( "번외" );
        Field( "작가" )->setText( "김작가" );
        Field( "출판사" )->setText( "가나다" );
        QVERIFY( Genres->completer() );
        Genres->setText( "추리, 판" );
        auto* Completer = Genres->completer();
        Completer->setCompletionPrefix( Genres->text() );
        QCOMPARE( Completer->completionCount(), 1 );
        QCOMPARE( Completer->currentCompletion(), "추리, 판타지" );
        Genres->setText( " 추리, 판타지, ,추리 ,SF, sf, " );
        Summary->setPlainText( "내용" );
        Summary->setFocus();
        QTest::keyClick( Summary, Qt::Key_End );
        QTest::keyClick( Summary, Qt::Key_Return );
        Summary->insertPlainText( "둘째 줄" );
        QVERIFY( Changes.isEmpty() );
        Title->setFocus();
        QTest::keyClick( Title, Qt::Key_Return );
        settle();
        QCOMPARE( Changes.size(), 1 );
        auto M = Changes.first().metadata_;
        QCOMPARE( Changes.first().volumeId_, V.id_ );
        QCOMPARE( M.title_, "새 제목" );
        QCOMPARE( M.series_, "새 시리즈" );
        QCOMPARE( M.number_, "번외" );
        QCOMPARE( M.author_, "김작가" );
        QCOMPARE( M.publisher_, "가나다" );
        QCOMPARE( M.year_, 9999 );
        QCOMPARE( M.direction_, Direction::RightToLeft );
        QCOMPARE( M.genres_, QStringList( { "추리", "판타지", "SF" } ) );
        QCOMPARE( M.summary_, "내용\n둘째 줄" );

        V.metadata_ = M;
        Box = Open();
        Save = control( Box, "bookAccept" );
        QVERIFY( Save && !Save->isEnabled() );
        QCOMPARE( Field( "제목" )->selectedText(), M.title_ );
        QCOMPARE( Field( "장르" )->text(), "추리, 판타지, SF" );
        QCOMPARE( Box->findChild<QPlainTextEdit*>()->toPlainText(), M.summary_ );
        for ( auto Key : { "시리즈", "권", "작가", "출판사", "나온 해", "장르" } )
            Field( Key )->clear();
        Box->findChild<QPlainTextEdit*>()->clear();
        QVERIFY( Save->isEnabled() );
        QTest::keyClick( Box, Qt::Key_S, Qt::AltModifier );
        QTRY_COMPARE( Changes.size(), 2 );
        const auto Cleared = Changes.last().metadata_;
        QCOMPARE( Cleared.title_, M.title_ );
        QVERIFY( Cleared.series_.isEmpty() && Cleared.number_.isEmpty() && Cleared.author_.isEmpty() &&
                 Cleared.publisher_.isEmpty() );
        QVERIFY( Cleared.genres_.isEmpty() && Cleared.summary_.isEmpty() && !Cleared.year_ );
        for ( auto Key : { Qt::Key_Escape, Qt::Key_C } )
        {
            Box = Open();
            Field( "제목" )->setText( "취소" );
            QSignalSpy Rejected( Box, &QDialog::rejected );
            QTest::keyClick( Box, Key, Key == Qt::Key_C ? Qt::AltModifier : Qt::NoModifier );
            QTRY_COMPARE( Rejected.size(), 1 );
            QCOMPARE( Changes.size(), 2 );
        }
    }
    void scrollWidth()
    {
        InfoPtr Page( CreateBookInfoPage( nullptr ) );
        Page->resize( 810, 950 );
        Page->SetWork( findWork( fixture(), "moon" ), {}, {} );
        Page->show();
        settle();
        auto* Area = Page->findChild<QScrollArea*>();
        auto* First = control( Page.get(), "volume.moon:1" );
        auto* Ninth = control( Page.get(), "volume.moon:9" );
        auto* Tenth = control( Page.get(), "volume.moon:10" );
        QVERIFY( Area && First && Ninth && Tenth );
        auto* Bar = Area->verticalScrollBar();
        QVERIFY( !Bar->isVisible() );
        const auto At = Ninth->mapTo( Page.get(), QPoint() );
        QCOMPARE( At.y(), First->mapTo( Page.get(), QPoint() ).y() );
        for ( int Height : { 792, 480, 950, 792 } )
        {
            Page->resize( 810, Height );
            settle();
            QCOMPARE( Bar->isVisible(), Height < 950 );
            QCOMPARE( Ninth->mapTo( Page.get(), QPoint() ), At );
            QVERIFY( Tenth->y() > Ninth->y() );
            if ( Bar->isVisible() )
                QVERIFY( At.x() + Ninth->width() <= Bar->mapTo( Page.get(), QPoint() ).x() );
        }

        ShelfPtr Shelf( CreateShelfPage( nullptr ) );
        setupShelf( Shelf.get(), fixture() );
        auto* Tree = Shelf->findChild<QListWidget*>();
        auto* Grid = Shelf->findChild<QWidget*>( "bookGrid" );
        QVERIFY( Grid && Tree );
        auto Width = Grid->width();
        QVERIFY( !Tree->verticalScrollBar()->isVisible() );
        auto TreeNumbers = [&] { return Tree->viewport()->grab( QRect( 195, 0, 40, 140 ) ).toImage(); };
        auto Before = TreeNumbers();
        Shelf->resize( 1084, 440 );
        settle();
        QVERIFY( Tree->verticalScrollBar()->isVisible() );
        QCOMPARE( Grid->width(), Width );
        QCOMPARE( Tree->verticalScrollBar()->mapTo( Tree, QPoint() ).x(), Tree->width() - 8 );
        QCOMPARE( TreeNumbers(), Before );
    }
    void tabIcons()
    {
        QWidget Context;
        auto& Themes = fm::style::ThemeManager::instance();
        auto Images = [&] {
            QList<QImage> Result{ ShelfIcon( &Context ).pixmap( 16 ).toImage() };
            for ( auto Type : { Kind::Comic, Kind::Webtoon, Kind::Epub, Kind::Pdf } )
                Result << KindIcon( Type, &Context ).pixmap( 16 ).toImage();
            return Result;
        };
        auto Light = Images();
        Themes.setScheme( fm::style::ThemeManager::Scheme::Dark );
        auto Dark = Images();
        Themes.setScheme( fm::style::ThemeManager::Scheme::Light );
        for ( int I = 0; I < Light.size(); ++I )
        {
            QVERIFY( !Light[I].isNull() && !Dark[I].isNull() );
            QVERIFY( Light[I] != Dark[I] );
            for ( int J = 0; J < I; ++J )
                QVERIFY( Light[I] != Light[J] );
        }
    }
    void disappearingControls()
    {
        QWidget Host;
        Host.resize( 1150, 800 );
        auto* P = CreateShelfPage( &Host );
        QToolButton Outside( &Host );
        Outside.setObjectName( "fm.window.minimize" );
        Outside.move( 1100, 20 );
        P->resize( 1084, 790 );
        Host.show();
        settle();
        auto* Grid = P->findChild<QWidget*>( "bookGrid" );
        QVERIFY( Grid );
        auto Focus = [&]( QString Name ) {
            auto* B = control( P, Name );
            QVERIFY( B );
            B->setFocus();
            QCOMPARE( QApplication::focusWidget(), B );
        };
        Focus( "다른 폴더 고르기…" );
        P->SetSettings( fixtureSettings() );
        QCOMPARE( QApplication::focusWidget(), Grid );
        auto L = fixture();
        P->SetListing( L );
        settle();
        int Undo = 0;
        auto Notify = [&] { toast( P, "알림", [&] { ++Undo; } ); };
        auto Expire = [&] {
            auto* Box = P->findChild<QWidget*>( "bookToast" );
            QVERIFY( Box );
            auto* Timer = Box->findChild<QTimer*>( QString(), Qt::FindDirectChildrenOnly );
            QVERIFY( Timer );
            Timer->start( 0 );
            QTRY_VERIFY( !P->findChild<QWidget*>( "bookToast" ) );
        };
        Notify();
        Focus( "되돌리기" );
        QWidget::setTabOrder( QApplication::focusWidget(), &Outside );
        QTest::mouseClick( QApplication::focusWidget(), Qt::LeftButton );
        QCOMPARE( Undo, 1 );
        QCOMPARE( QApplication::focusWidget(), Grid );
        Notify();
        Focus( "되돌리기" );
        Expire();
        QCOMPARE( QApplication::focusWidget(), Grid );
        Notify();
        Focus( "되돌리기" );
        Notify();
        QCOMPARE( QApplication::focusWidget(), Grid );
        Outside.setFocus();
        Notify();
        Expire();
        QCOMPARE( QApplication::focusWidget(), &Outside );
        QCOMPARE( Undo, 1 );

        ScanStatus Running, Offline;
        Running.running_ = true;
        Offline.offline_ = true;
        P->SetScanStatus( Running );
        Focus( "멈추기" );
        P->SetScanStatus( Offline );
        QCOMPARE( QApplication::focusWidget(), Grid );
        Focus( "다시 연결" );
        P->SetScanStatus( Running );
        QCOMPARE( QApplication::focusWidget(), Grid );
        P->SetScanStatus( Offline );
        Focus( "폴더 설정" );
        P->SetScanStatus( {} );
        QCOMPARE( QApplication::focusWidget(), Grid );
        for ( QString Name : { "지우기", "찾기: 문학" } )
        {
            P->SetSearch( "문학" );
            Focus( Name );
            QTest::keyClick( QApplication::focusWidget(), Qt::Key_Space );
            QCOMPARE( QApplication::focusWidget(), Grid );
        }
        P->SetLayout( Layout::ReadWide );
        Focus( "책장 펼치기" );
        P->SetLayout( Layout::ShelfWide );
        QCOMPARE( QApplication::focusWidget(), Grid );
        Focus( "책장과 뷰어" );
        P->SetLayout( Layout::Both );
        QCOMPARE( QApplication::focusWidget(), Grid );

        auto* Bar = CreateLayoutBar( &Host, P );
        Bar->show();
        auto* Wide = control( Bar, "책장 넓게" );
        QVERIFY( Wide );
        Wide->setFocus();
        Wide->click();
        QCOMPARE( QApplication::focusWidget(), Grid );

        auto* Info = CreateBookInfoPage( &Host );
        Info->resize( 810, 490 );
        auto Book = L.works_.first();
        Info->SetWork( Book, {}, L.shelves_ );
        Info->show();
        settle();
        auto* Resume = control( Info, "bookResume" );
        QVERIFY( Resume );
        Resume->setFocus();
        ++Book.rating_;
        Info->SetWork( Book, {}, L.shelves_ );
        Outside.setFocus();
        settle();
        QCOMPARE( QApplication::focusWidget(), &Outside );
        ++Book.rating_;
        Info->SetWork( Book, {}, L.shelves_ );
        settle();
        QCOMPARE( QApplication::focusWidget(), &Outside );
    }
    void nativePopupOwner()
    {
        QWidget Host;
        Host.resize( 1100, 800 );
        auto* P = CreateShelfPage( &Host );
        P->setAttribute( Qt::WA_NativeWindow );
        Host.show();
        auto L = fixture();
        setupShelf( P, L );
        QVERIFY( P->windowHandle() && !P->windowHandle()->isTopLevel() );
        QVERIFY( Host.windowHandle() && Host.windowHandle()->isTopLevel() );
        auto Check = [&]( QWidget* W ) {
            QVERIFY( W && W->windowHandle() );
            QCOMPARE( W->parentWidget(), &Host );
            QCOMPARE( W->windowHandle()->transientParent(), Host.windowHandle() );
        };
        auto CloseMenu = [&] {
            QPointer<QWidget> Menu = QApplication::activePopupWidget();
            QVERIFY( Menu );
            Check( Menu );
            QTest::keyClick( Menu, Qt::Key_Escape );
            QTRY_VERIFY( !Menu );
        };
        for ( QString Name : { "filter.genre", "정렬" } )
        {
            auto* B = control( P, Name );
            QVERIFY( B );
            B->click();
            CloseMenu();
        }
        const auto Book = L.works_.first();
        bookMenu( P, Book, 0, L.shelves_, { 60, 60 }, true );
        CloseMenu();
        putMenu( P, Book, L.shelves_ )->popup( { 60, 60 } );
        CloseMenu();
        shelfName( P, {} );
        QPointer<QDialog> Box = activeBox();
        QVERIFY( Box );
        Check( Box );
        Box->reject();
        QTRY_VERIFY( !Box );
        Box = CreateFolderDialog( P );
        Box->open();
        Check( Box );
        Box->reject();
        QTRY_VERIFY( !Box );
        Box = CreateMetadataDialog( P, Book.volumes_.first() );
        Box->open();
        Check( Box );
        QPointer<QMenu> Menu = putMenu( P, Book, L.shelves_ );
        Menu->popup( { 60, 60 } );
        delete P;
        QTRY_VERIFY( !Menu && !Box );
    }
    void firstVolumeEdge()
    {
        InfoPtr Page( CreateBookInfoPage( nullptr ) );
        Page->resize( 810, 814 );
        Page->SetWork( findWork( fixture(), "moon" ), {}, {} );
        Page->show();
        settle();
        auto* First = control( Page.get(), "volume.moon:1" );
        QVERIFY( First );
        const QPoint Left = First->mapTo( Page.get(), QPoint( 4, 50 ) );
        QCOMPARE( Left.x(), 24 );
        auto Shot = Page->grab().toImage();
        auto Pixel = [&]( int X ) {
            return Shot.pixelColor( qRound( X * Shot.devicePixelRatio() ), qRound( Left.y() * Shot.devicePixelRatio() ) );
        };
        QVERIFY( Pixel( 23 ) != Pixel( 16 ) );
        QVERIFY( Pixel( 22 ) != Pixel( 16 ) );
    }
    void modifiedEnter()
    {
        ShelfPtr Page( CreateShelfPage( nullptr ) );
        setupShelf( Page.get(), fixture() );
        auto* Grid = Page->findChild<QWidget*>( "bookGrid" );
        QTest::keyClick( Grid, Qt::Key_Home );
        auto* Tile = control( Page.get(), "달빛 식당, 12권 중 3권 · 19 %" );
        QVERIFY( Tile );
        QSignalSpy Actions( Page.get(), &BookPage::actionRequested );
        for ( auto* Target : { Grid, static_cast<QWidget*>( Tile ) } )
            for ( auto K : { Qt::Key_Return, Qt::Key_Enter } )
                for ( auto Mod : { Qt::AltModifier, Qt::ShiftModifier, Qt::ControlModifier } )
                {
                    QKeyEvent Press( QEvent::KeyPress, K, Mod );
                    QApplication::sendEvent( Target, &Press );
                    QVERIFY( !Press.isAccepted() );
                    QCOMPARE( Actions.count(), 0 );
                }
        QTest::keyClick( Grid, Qt::Key_Enter, Qt::KeypadModifier );
        QVERIFY( !Actions.isEmpty() );
    }
    void restartFinished()
    {
        InfoPtr Page( CreateBookInfoPage( nullptr ) );
        Page->resize( 810, 814 );
        auto W = findWork( fixture(), "fox" );
        auto& Last = W.volumes_.first().reading_.position_;
        Last.locator_ = "end";
        Last.pageId_ = "end-id";
        Last.relative_ = .95;
        Last.part_ = 3;
        Page->SetWork( W, {}, {} );
        Page->show();
        QList<Change> Changes;
        connect( Page.get(), &BookPage::changeRequested, this, [&]( Change Value ) { Changes << Value; } );
        showMenu( Page.get() );
        auto* M = qobject_cast<QMenu*>( QApplication::activePopupWidget() );
        QVERIFY( M );
        action( action( M, "읽기 상태" )->menu(), "읽는 중" )->trigger();
        M->close();
        QCOMPARE( Changes.size(), 1 );
        auto R = std::get<SetReadings>( Changes.last() ).items_.first().reading_;
        QCOMPARE( R.state_, ReadState::Reading );
        QCOMPARE( R.position_.page_, 0 );
        QCOMPARE( R.position_.progress_, 0. );
        QCOMPARE( R.position_.pageCount_, Last.pageCount_ );
        QCOMPARE( R.position_.relative_, 0. );
        QCOMPARE( R.position_.part_, 0 );
        QVERIFY( R.position_.pageId_.isEmpty() && R.position_.locator_.isEmpty() );
        auto* Undo = control( Page.get(), "되돌리기" );
        QVERIFY( Undo );
        Undo->click();
        QCOMPARE( Changes.size(), 2 );
        R = std::get<SetReadings>( Changes.last() ).items_.first().reading_;
        QCOMPARE( R.state_, ReadState::Done );
        QCOMPARE( R.position_.page_, Last.page_ );
        QCOMPARE( R.position_.progress_, Last.progress_ );
        QCOMPARE( R.position_.locator_, Last.locator_ );
        QCOMPARE( R.position_.pageId_, Last.pageId_ );
        QCOMPARE( R.position_.relative_, Last.relative_ );
        QCOMPARE( R.position_.part_, Last.part_ );
    }
    void units()
    {
        auto W = findWork( fixture(), "cat" );
        auto& V = W.volumes_.first();
        for ( bool Episodic : { false, true } )
        {
            V.episodic_ = Episodic;
            auto Unit = Episodic ? "화" : "쪽";
            QCOMPARE( caption( W, V, true ), QString( "23 / 84" ) + Unit );
            QVERIFY( resume( W, V ).endsWith( Unit ) );
            InfoPtr Info( CreateBookInfoPage( nullptr ) );
            Info->SetWork( W, {}, {} );
            Info->resize( 810, 814 );
            Info->show();
            settle();
            bool Found = false;
            for ( auto* L : Info->findChildren<QLabel*>() )
                if ( L->text().startsWith( QString( "23 / 84" ) + Unit ) )
                    Found = true;
            QVERIFY( Found );
        }
        QCOMPARE( sizeText( 38 * 1024 * 1024 ), "38 MB" );
        QCOMPARE( sizeText( 1932735283 ), "1.80 GB" );
    }

    void themeSwitch_data()
    {
        QTest::addColumn<QString>( "Board" );
        for ( const auto* Name : { "Shelf", "Info", "NoInfo", "Gap", "Locked", "Gone", "Damaged", "Start", "Settings", "Scan", "Nas",
                                   "Toast", "Blank" } )
            QTest::newRow( Name ) << QString( Name );
    }
    void themeSwitch()
    {
        QFETCH( QString, Board );
        auto& Manager = fm::style::ThemeManager::instance();
        auto L = fixture();
        auto Create = [&]() -> QWidget* {
            if ( Board == "Info" || Board == "NoInfo" || Board == "Gap" || Board == "Blank" )
            {
                auto* P = CreateBookInfoPage( nullptr );
                P->resize( 810, 814 );
                supplyImages( P );
                if ( Board != "Blank" )
                    P->SetWork( findWork( L, Board == "Info" ? "moon" : Board == "Gap" ? "roof" : "scan" ), {}, L.shelves_ );
                return P;
            }
            if ( Board == "Locked" || Board == "Gone" || Board == "Damaged" )
            {
                auto V = L.works_.front().volumes_.first();
                V.availability_ = Board == "Locked" ? Availability::Locked
                                  : Board == "Gone" ? Availability::Missing
                                                    : Availability::Damaged;
                V.readablePages_ = 142;
                auto* P = CreateErrorPage( nullptr, "moon", V );
                P->resize( 812, 480 );
                return P;
            }
            if ( Board == "Settings" )
            {
                auto* P = CreateSettingsPage( nullptr );
                P->SetSettings( fixtureSettings(), {}, 38 * 1024 * 1024 );
                P->resize( 1059, 828 );
                return P;
            }
            auto* P = CreateShelfPage( nullptr );
            P->resize( 1084, 790 );
            supplyImages( P );
            if ( Board == "Start" )
                P->SetSuggestions( { { Folder{ "D:\\책" }, 1, 1 } } );
            else
                setupShelf( P, L );
            if ( Board == "Scan" || Board == "Nas" )
            {
                ScanStatus Status;
                Status.running_ = Board == "Scan";
                Status.offline_ = !Status.running_;
                Status.folder_ = "D:\\책";
                Status.found_ = 10;
                Status.processed_ = 3;
                P->SetScanStatus( Status );
            }
            if ( Board == "Toast" )
                toast( P, "책장에서 뺐습니다.", [] {} );
            return P;
        };
        auto Grab = [&]( bool Switch ) {
            Manager.setScheme( Switch ? fm::style::ThemeManager::Scheme::Light : fm::style::ThemeManager::Scheme::Dark );
            std::unique_ptr<QWidget> P( Create() );
            P->show();
            settle();
            if ( Switch )
                Manager.setScheme( fm::style::ThemeManager::Scheme::Dark );
            settle();
            P->clearFocus();
            if ( P->focusWidget() )
                P->focusWidget()->clearFocus();
            settle();
            return P->grab().toImage();
        };
        auto Changed = Grab( true );
        auto Initial = Grab( false );
        Manager.setScheme( fm::style::ThemeManager::Scheme::Light );
        if ( Changed != Initial )
        {
            QRect Rect;
            int Count = 0;
            for ( int Y = 0; Y < Changed.height(); ++Y )
                for ( int X = 0; X < Changed.width(); ++X )
                    if ( Changed.pixel( X, Y ) != Initial.pixel( X, Y ) )
                    {
                        Rect |= QRect( X, Y, 1, 1 );
                        ++Count;
                    }
            qInfo() << "pixel differences" << Board << Count << Rect;
        }
        QVERIFY( Changed == Initial );
    }
    void boards()
    {
        if ( qEnvironmentVariableIsEmpty( "HC_BOOK_UI_SHOTS" ) )
            return;
        bool Scaled = qApp->devicePixelRatio() > 1.2;
        captureBoards( Scaled ? "-150" : "" );
        auto& M = fm::style::ThemeManager::instance();
        M.setScheme( fm::style::ThemeManager::Scheme::Dark );
        captureBoards( Scaled ? "-dark-150" : "-dark" );
        M.setScheme( fm::style::ThemeManager::Scheme::Light );
    }
};
int main( int Argc, char** Argv )
{
    // 기본 offscreen 화면은 800px 폭이라 150%에서는 Qt가 필터 메뉴를 왼쪽으로 밀어낸다.
    // 드라이브 문자의 콜론이 플랫폼 인수로 해석되지 않도록 상대 경로를 넘긴다.
    QTemporaryFile Screen( "hc-books-screen-XXXXXX" );
    if ( qEnvironmentVariable( "QT_QPA_PLATFORM" ) == "offscreen" )
    {
        if ( !Screen.open() )
            return 1;
        Screen.write(
            R"({"screens":[{"name":"books","x":0,"y":0,"width":3840,"height":2160,"logicalDpi":96,"logicalBaseDpi":96,"dpr":1.0}]})" );
        Screen.close();
        qputenv( "QT_QPA_PLATFORM", "offscreen:configfile=" + QFileInfo( Screen.fileName() ).fileName().toUtf8() );
    }
    QApplication App( Argc, Argv );
    BookUiTests Tests;
    return QTest::qExec( &Tests, Argc, Argv );
}
#include "tstBookUiTests.moc"
