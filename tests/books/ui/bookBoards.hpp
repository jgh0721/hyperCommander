#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "bookFixture.hpp"
#include "UniqueLibs/books/ui/bookGrid.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QTableWidget>
#include <QListWidget>
#include <QDragEnterEvent>
#include <QMimeData>
#include <QRadioButton>
#include <QScrollBar>
#include <QTest>
#include <QSignalSpy>
#include <QComboBox>

namespace hc::books::ui
{

    inline void settle()
    {
        for ( int I = 0; I < 6; ++I )
            QCoreApplication::processEvents();
    }
    inline QAbstractButton* control( QWidget* W, QString Name )
    {
        for ( auto* B : W->findChildren<QAbstractButton*>() )
            if ( B->isVisibleTo( W ) && ( B->text() == Name || B->accessibleName() == Name || B->objectName() == Name ) )
                return B;
        return nullptr;
    }
    inline QAction* action( QMenu* M, QString Name )
    {
        for ( auto* A : M->actions() )
            if ( A->text().section( '\t', 0, 0 ) == Name )
                return A;
        return nullptr;
    }
    inline void setupShelf( ShelfPage* Page, Listing L, ShelfState S = {} )
    {
        Page->resize( S.layout_ == Layout::ReadWide ? 320 : S.layout_ == Layout::ShelfWide ? 1904 : 1084, 790 );
        Page->SetSettings( fixtureSettings() );
        Page->Restore( S );
        Page->SetListing( L );
        Page->show();
        settle();
    }
    inline void sendDrag( QWidget* Source, QPoint At, QString Id, bool Drop )
    {
        QMimeData Data;
        Data.setData( WorkMime, Id.toUtf8() );
        QDragEnterEvent Enter( At, Qt::CopyAction, &Data, Qt::LeftButton, {} );
        QApplication::sendEvent( Source, &Enter );
        QDragMoveEvent Move( At, Qt::CopyAction, &Data, Qt::LeftButton, {} );
        QApplication::sendEvent( Source, &Move );
        if ( Drop )
        {
            QDropEvent End( At, Qt::CopyAction, &Data, Qt::LeftButton, {} );
            QApplication::sendEvent( Source, &End );
        }
    }
    inline void showMenu( QWidget* Page )
    {
        auto* B = control( Page, "더 보기" );
        if ( B )
            B->click();
        settle();
    }
    inline QDialog* activeBox()
    {
        settle();
        return qobject_cast<QDialog*>( QApplication::activeModalWidget() );
    }
    inline void saveShot( QWidget* Widget, QString Name, QMenu* Popup = nullptr, QDrag* Drag = nullptr, QPoint Cursor = {} )
    {
        settle();
        auto Pix = Widget->grab();
        // OS가 별도 레이어에 그리는 실제 드래그 이미지를 offscreen 갈무리에 포함한다.
        if ( Drag )
        {
            QPainter P( &Pix );
            P.drawPixmap( Cursor - Drag->hotSpot(), Drag->pixmap() );
        }
        if ( Popup )
        {
            QPainter P( &Pix );
            P.drawPixmap( Widget->mapFromGlobal( Popup->pos() ), Popup->grab() );
        }
        auto Folder = qEnvironmentVariable( "HC_BOOK_UI_SHOTS" );
        QVERIFY( !Folder.isEmpty() );
        QVERIFY( Pix.save( QDir( Folder ).filePath( Name + ".png" ) ) );
        const QString Key = Name.section( '-', 0, 0 );
        static const QHash<QString, QSize> Sizes{
            { "EditMeta", { 720, 560 } },  { "InfoScroll", { 810, 792 } }, { "Info", { 810, 814 } },
            { "NoInfo", { 810, 814 } },    { "GapInfo", { 810, 814 } },    { "StartInfo", { 810, 814 } },
            { "Locked", { 812, 480 } },    { "Gone", { 812, 480 } },       { "Damaged", { 812, 480 } },
            { "SaveShelf", { 640, 472 } }, { "AddFolder", { 720, 480 } },  { "SeriesFix", { 720, 472 } },
            { "Settings", { 1059, 828 } }, { "ShelfWide", { 1904, 790 } }, { "ReadWide", { 320, 790 } },
            { "NewShelf", { 480, 224 } },  { "RenameShelf", { 480, 224 } } };
        const auto Expected = Sizes.value( Key, QSize( 1084, 790 ) );
        QCOMPARE( Widget->size(), Expected );
        QCOMPARE( Pix.size(), Expected * Widget->devicePixelRatioF() );
    }
    inline void menuShot( QWidget* Page, QString Name )
    {
        showMenu( Page );
        auto* M = qobject_cast<QMenu*>( QApplication::activePopupWidget() );
        QVERIFY( M );
        auto* Put = action( M, "책장에 넣기" );
        QVERIFY( Put && Put->menu() );
        auto* Sub = Put->menu();
        M->setActiveAction( M->actions().first() );
        Sub->popup( { 328, 132 } );
        settle();
        QPixmap Canvas( QSize( 600, 472 ) * Page->devicePixelRatioF() );
        Canvas.setDevicePixelRatio( Page->devicePixelRatioF() );
        Canvas.fill( color( T::Win ) );
        QPainter P( &Canvas );
        P.drawPixmap( 16, 20, M->grab() );
        P.drawPixmap( 316, 128, Sub->grab() );
        P.end();
        QVERIFY( Canvas.save( QDir( qEnvironmentVariable( "HC_BOOK_UI_SHOTS" ) ).filePath( Name + ".png" ) ) );
        Sub->close();
        M->close();
        settle();
    }
    inline void captureBoards( QString Suffix )
    {
        auto L = fixture();
        auto Name = [&]( QString Board ) { return Board + Suffix; };
        for ( auto Board : QStringList{ "Main", "ReadWide", "Spine", "Follow", "List", "ShelfWide", "Nas", "Scan", "Filter",
                                        "PutShelf", "NoInfoShelf" } )
        {
            std::unique_ptr<ShelfPage> Page( CreateShelfPage( nullptr ) );
            supplyImages( Page.get() );
            ShelfState S;
            auto Books = L;
            S.selection_.workId_ = Board == "Follow"                   ? "cat"
                                   : Board == "Spine"                  ? "silver"
                                   : Board == "List" || Board == "Nas" ? "roof"
                                   : Board == "ReadWide"               ? "alley"
                                   : Board == "Filter"                 ? "diver"
                                   : Board == "NoInfoShelf"            ? "scan"
                                                                       : "moon";
            S.view_ = Board == "Spine" ? View::Spine : Board == "List" || Board == "Follow" ? View::List : View::Cover;
            S.follow_ = Board == "Follow";
            S.layout_ = Board == "ShelfWide" ? Layout::ShelfWide : Board == "ReadWide" ? Layout::ReadWide : Layout::Both;
            if ( Board == "Filter" )
            {
                S.query_ = L.shelves_.last().query_;
                applyFixture( S.query_, Books );
            }
            if ( Board == "NoInfoShelf" )
            {
                S.query_.category_ = "unread";
                applyFixture( S.query_, Books );
            }
            if ( Board == "Scan" )
                for ( int I = 9; I < Books.works_.size(); ++I )
                    for ( auto& V : Books.works_[I].volumes_ )
                        V.availability_ = Availability::Pending;
            if ( Board == "Nas" )
                for ( auto& W : Books.works_ )
                    for ( auto& V : W.volumes_ )
                        if ( V.folder_.startsWith( "\\" ) )
                            V.availability_ = Availability::Offline;
            setupShelf( Page.get(), Books, S );
            if ( Board == "Scan" )
            {
                ScanStatus Scan;
                Scan.running_ = true;
                Scan.processed_ = 31;
                Scan.found_ = 52;
                Scan.folder_ = "D:\\책";
                Page->SetScanStatus( Scan );
            }
            if ( Board == "Nas" )
            {
                ScanStatus Scan;
                Scan.offline_ = true;
                Scan.works_ = 4;
                Scan.folder_ = "\\\\NAS\\Comics";
                Page->SetScanStatus( Scan );
            }
            if ( Board == "PutShelf" )
            {
                auto* Tree = Page->findChild<QListWidget*>();
                auto At = QPoint( 231, Tree->visualItemRect( Tree->item( 6 ) ).center().y() - 7 );
                auto* Grid = static_cast<BookGrid*>( Page->findChild<QWidget*>( "bookGrid" ) );
                std::unique_ptr<QDrag> Drag( Grid->CreateDrag( 0 ) );
                QVERIFY( Drag && !Drag->pixmap().isNull() );
                sendDrag( Tree->viewport(), At, QString::fromUtf8( Drag->mimeData()->data( WorkMime ) ), false );
                saveShot( Page.get(), Name( Board ), nullptr, Drag.get(), Tree->viewport()->mapTo( Page.get(), At ) );
                continue;
            }
            if ( Board == "Filter" )
            {
                auto* B = control( Page.get(), "filter.genre" );
                QVERIFY( B );
                B->click();
                settle();
                auto* M = qobject_cast<QMenu*>( QApplication::activePopupWidget() );
                QVERIFY( M );
                saveShot( Page.get(), Name( Board ), M );
                M->close();
                settle();
                auto* Save = control( Page.get(), "책장으로 저장" );
                QVERIFY( Save );
                Save->click();
                auto* Box = activeBox();
                QVERIFY( Box );
                auto* Edit = Box->findChild<QLineEdit*>();
                QCOMPARE( Box->focusWidget(), Edit );
                QCOMPARE( Edit->selectedText(), Edit->text() );
                QInputMethodEvent Input;
                Input.setCommitString( "안 읽은 SF" );
                QApplication::sendEvent( Edit, &Input );
                saveShot( Box, Name( "SaveShelf" ) );
                Box->reject();
            }
            else
                saveShot( Page.get(), Name( Board ) );
            if ( Board == "Main" && Suffix.startsWith( "-dark" ) )
                saveShot( Page.get(), "MainDark" + Suffix.mid( 5 ) );
        }
        std::unique_ptr<ShelfPage> Start( CreateShelfPage( nullptr ) );
        Start->resize( 1084, 790 );
        Start->SetSuggestions( { { Folder{ "D:\\만화" }, 32, 0, 0, 4, 6893422510LL },
                                 { Folder{ "D:\\책" }, 0, 6, 5, 0, 247463936 },
                                 { Folder{ "C:\\Users\\haneul\\Documents" }, 0, 0, 214, 0, 1932735283 } } );
        Start->show();
        saveShot( Start.get(), Name( "Start" ) );
        Start->hide();
        std::unique_ptr<BookInfoPage> Info( CreateBookInfoPage( nullptr ) );
        Info->resize( 810, 814 );
        supplyImages( Info.get() );
        Info->show();
        saveShot( Info.get(), Name( "StartInfo" ) );
        for ( auto Id : QStringList{ "moon", "scan", "roof" } )
        {
            auto W = findWork( L, Id );
            Info->SetWork( W, {}, L.shelves_ );
            settle();
            saveShot( Info.get(), Name( Id == "moon" ? "Info" : Id == "scan" ? "NoInfo" : "GapInfo" ) );
            if ( Id == "moon" )
            {
                Info->resize( 810, 792 );
                saveShot( Info.get(), Name( "InfoScroll" ) );
                Info->resize( 810, 814 );
                menuShot( Info.get(), Name( "BookMenu" ) );
            }
            if ( Id == "roof" )
            {
                auto Extra = W.volumes_.last();
                Extra.id_ = "roof:extra";
                Extra.metadata_.number_ = "번외";
                Extra.path_ = "옥상의_밤_번외.cbz";
                Extra.numberSource_ = "파일 이름";
                W.volumes_.last().path_ = "옥상의 밤 03 (완결).cbz";
                W.volumes_.last().numberSource_ = "파일 이름";
                W.volumes_ << Extra;
                seriesFix( Info.get(), W );
                auto* Box = activeBox();
                QVERIFY( Box );
                saveShot( Box, Name( "SeriesFix-initial" ) );
                auto* Table = Box->findChild<QTableWidget*>();
                Table->setCurrentCell( 2, 1 );
                Table->editItem( Table->item( 2, 1 ) );
                saveShot( Box, Name( "SeriesFix" ) );
                Box->reject();
            }
        }
        auto Volume = findWork( L, "alley" ).volumes_.first();
        auto* Editor = CreateMetadataDialog( Info.get(), Volume, { "소설", "판타지", "일상" } );
        Editor->open();
        saveShot( Editor, Name( "EditMeta" ) );
        Editor->reject();
        for ( bool Rename : { false, true } )
        {
            shelfName( Info.get(), Rename ? L.shelves_.first() : Shelf{} );
            auto* Box = activeBox();
            QVERIFY( Box );
            saveShot( Box, Name( Rename ? "RenameShelf" : "NewShelf" ) );
            Box->reject();
        }
        Info->hide();
        std::unique_ptr<FolderDialog> Add( CreateFolderDialog( nullptr, Folder{ "\\\\NAS\\Comics" } ) );
        Add->show();
        QTest::qWait( 330 );
        ScanStatus Preview;
        Preview.folder_ = "\\\\NAS\\Comics";
        Preview.counts_ = { { Kind::Comic, 7 }, { Kind::Webtoon, 2 } };
        Add->SetPreview( Preview );
        saveShot( Add.get(), Name( "AddFolder" ) );
        Add->hide();
        std::unique_ptr<FolderDialog> Empty( CreateFolderDialog( nullptr, {} ) );
        Empty->show();
        saveShot( Empty.get(), Name( "AddFolder-empty" ) );
        Empty->hide();
        for ( auto A : { Availability::Missing, Availability::Damaged, Availability::Locked } )
        {
            auto V = findWork( L, A == Availability::Missing ? "rail" : A == Availability::Damaged ? "inn" : "roof" ).volumes_[1];
            V.availability_ = A;
            V.readablePages_ = A == Availability::Damaged ? 142 : 0;
            std::unique_ptr<ErrorPage> Page( CreateErrorPage( nullptr, "id", V ) );
            Page->resize( 812, 480 );
            Page->show();
            if ( A == Availability::Damaged )
            {
                Page->resize( 810, 446 );
                settle();
                QVERIFY( Page->grab().save(
                    QDir( qEnvironmentVariable( "HC_BOOK_UI_SHOTS" ) ).filePath( Name( "Damaged-body" ) + ".png" ) ) );
                Page->resize( 812, 480 );
            }
            saveShot( Page.get(), Name( A == Availability::Missing ? "Gone" : A == Availability::Damaged ? "Damaged" : "Locked" ) );
        }
        std::unique_ptr<SettingsPage> Options( CreateSettingsPage( nullptr ) );
        Options->SetSettings( fixtureSettings(), { "D:\\HyperCommander", "%LOCALAPPDATA%\\HyperCommander\\BookCovers" },
                              38 * 1024 * 1024 );
        Options->SetFolderCounts( { { "D:\\만화", 5 }, { "D:\\책", 11 }, { "\\\\NAS\\Comics", 4 } } );
        Options->resize( 1059, 828 );
        Options->show();
        saveShot( Options.get(), Name( "Settings" ) );
    }
}
