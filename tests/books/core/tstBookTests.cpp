#include "stdafx.h"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "sampleBooks.hpp"
#include "UniqueLibs/books/core/networkZip.hpp"
#include "UniqueLibs/books/core/store.hpp"
#include "UniqueLibs/document/bookChannel.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDirIterator>
#include <QFileSystemWatcher>
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QTimer>
#include <QSemaphore>
#include <atomic>
#include <QStorageInfo>
#include <QtCore/qt_windows.h>
#include <winioctl.h>
#include <QtTest>

using namespace hc::books;
using namespace hc::books::detail;

namespace
{
    bool MakeJunction( const std::wstring& Link, const std::wstring& Target )
    {
        if( !CreateDirectoryW( Link.c_str(), nullptr ) )
            return false;
        const auto Substitute = std::wstring( L"\\??\\" ) + Target;
        const auto PathBytes = ( Substitute.size() + Target.size() + 2 ) * sizeof( wchar_t );
        std::vector<BYTE> Buffer( 16 + PathBytes );
        const auto Put16 = [&]( size_t Offset, size_t Value ) {
            const WORD Word = WORD( Value );
            memcpy( Buffer.data() + Offset, &Word, 2 );
        };
        const DWORD Tag = IO_REPARSE_TAG_MOUNT_POINT;
        memcpy( Buffer.data(), &Tag, 4 );
        Put16( 4, 8 + PathBytes );
        Put16( 8, 0 );
        Put16( 10, Substitute.size() * 2 );
        Put16( 12, ( Substitute.size() + 1 ) * 2 );
        Put16( 14, Target.size() * 2 );
        memcpy( Buffer.data() + 16, Substitute.c_str(), ( Substitute.size() + 1 ) * 2 );
        memcpy( Buffer.data() + 16 + ( Substitute.size() + 1 ) * 2, Target.c_str(), ( Target.size() + 1 ) * 2 );
        const auto Handle = CreateFileW( Link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                         FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr );
        if( Handle == INVALID_HANDLE_VALUE )
            return false;
        DWORD Returned = 0;
        const bool Set = DeviceIoControl( Handle, FSCTL_SET_REPARSE_POINT, Buffer.data(), DWORD( Buffer.size() ),
                                          nullptr, 0, &Returned, nullptr );
        CloseHandle( Handle );
        return Set;
    }
    struct Fixture
    {
        QTemporaryDir root_;
        Paths paths_{ root_.filePath( "config" ), root_.filePath( "covers" ), false };
        hc::books::Folder folder_{ root_.filePath( "books" ) };
        Hook hooks_;
        QList<QStringList> changes_;
        std::unique_ptr<Library> library_;
        QHash<RequestId, QString> completions_;
        QHash<RequestId, int> finishes_;
        QHash<RequestId, QImage> images_;
        Listing list_;
        Work found_;
        ScanStatus scan_;
        qint64 bytes_ = -1;
        int automatic_ = 0;
        Fixture()
        {
            folder_.automatic_ = false;
            folder_.kinds_ << Kind::Pdf;
            QDir().mkpath( folder_.path_ );
            QDir().mkpath( paths_.configDirectory_ );
            Restart();
        }
        QString File( const QString& Name ) const { return QDir( folder_.path_ ).filePath( Name ); }
        void Restart()
        {
            library_.reset( hooks_ ? CreateTestLibrary( paths_, hooks_ ) : CreateLibrary( paths_, nullptr ) );
            changes_.clear();
            QObject::connect( library_.get(), &Library::changed,
                              [this]( quint64, QStringList Works ) { changes_ << Works; } );
            completions_.clear();
            finishes_.clear();
            images_.clear();
            automatic_ = 0;
            auto L = library_.get();
            QObject::connect( L, &Library::finished, [this]( RequestId Id, const QString& Error ) {
                completions_[Id] = Error;
                ++finishes_[Id];
            } );
            QObject::connect( L, &Library::listed, [this]( RequestId, Listing Value ) { list_ = std::move( Value ); } );
            QObject::connect( L, &Library::found, [this]( RequestId, Work Value ) { found_ = std::move( Value ); } );
            QObject::connect( L, &Library::coverReady,
                              [this]( RequestId Id, QString, QImage Image ) { images_[Id] = Image; } );
            QObject::connect( L, &Library::cacheMeasured, [this]( RequestId, qint64 Value ) { bytes_ = Value; } );
            QObject::connect( L, &Library::scanChanged, [this]( RequestId Id, ScanStatus S ) {
                if( !Id && !S.running_ )
                    ++automatic_;
                scan_ = S;
            } );
        }
        QString Wait( RequestId Id )
        {
            if( !completions_.contains( Id ) )
            {
                QEventLoop Loop;
                QObject::connect( library_.get(), &Library::finished, &Loop, [&]( RequestId Done, const QString& ) {
                    if( Done == Id )
                        Loop.quit();
                } );
                QTimer::singleShot( 120000, &Loop, &QEventLoop::quit );
                Loop.exec();
            }
            return completions_.value( Id, "timeout" );
        }
        QString Do( Request Value )
        {
            const auto Id = library_->Submit( std::move( Value ) );
            if( !Id || completions_.contains( Id ) )
                return "synchronous";
            return Wait( Id );
        }
        QString Open() { return Do( Settings{ { folder_ } } ); }
        QString ScanAll()
        {
            auto Error = Do( Scan{ folder_ } );
            return Error.isEmpty() ? Do( Query{} ) : Error;
        }
        QString DbPath() const { return QDir( paths_.configDirectory_ ).filePath( "meta/library.db" ); }
    };
    bool Pictures( const QString& Dir, const QString& Series, const QString& Number, const QString& Author = "유나",
                   bool Strip = false )
    {
        if( !QDir().mkpath( Dir ) )
            return false;
        QDir Folder( Dir );
        auto B = sample::Books().at( Strip ? 1 : 0 );
        for( int I = 1; I <= 3; ++I )
            if( !sample::Write( Folder.filePath( QString::number( I ) + ".png" ), sample::Png( B, I ) ) )
                return false;
        return sample::Write( Folder.filePath( "ComicInfo.xml" ),
                              QString( "<ComicInfo><Series>%1</Series><Number>%2</Number>"
                                       "<Writer>%3</Writer><Publisher>새벽</Publisher><Genre>SF, "
                                       "일상</Genre><Tags>모험</Tags><Year>2024</Year>"
                                       "<Manga>No</Manga></ComicInfo>" )
                                  .arg( Series, Number, Author )
                                  .toUtf8() );
    }
}

class BookTests final : public QObject
{
    Q_OBJECT
  private slots:
    void defaults()
    {
        QVERIFY( !hc::books::Folder{}.kinds_.contains( Kind::Pdf ) );
        QCOMPARE( Settings{}.newDays_, 14 );
        QCOMPARE( Reading{}.position_.page_, -1 );
        QVERIFY( Library::staticMetaObject.inherits( &QObject::staticMetaObject ) );
        QCOMPARE( hc::document::book::ConfigureAction, QLatin1StringView( "book.configure" ) );
        QCOMPARE( sample::SampleListing().works_.size(), 20 );
        Fixture F;
        QCOMPARE( F.Do( Query{} ), "library-not-open" );
        F.paths_.configDirectory_.clear();
        F.Restart();
        QCOMPARE( F.Open(), "library-path" );
    }
    void closeWithQueuedWrites()
    {
        Fixture F;
        QVERIFY( Pictures( F.File( "last" ), "마지막", "1" ) );
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.works_.size(), 1 );
        const auto W = F.list_.works_.first();
        auto M = W.volumes_.first().metadata_;
        M.summary_ = "last edit";
        Reading R;
        R.state_ = ReadState::Reading;
        R.position_.page_ = 2;
        R.position_.pageCount_ = 3;
        R.position_.pageName_ = "3.png";
        // 완료 신호를 하나도 받지 않은 채 저장소를 닫는다.
        F.library_->Submit( Change{ Rate{ W.id_, 4 } } );
        F.library_->Submit( Change{ SetReading{ W.currentVolumeId_, R } } );
        F.library_->Submit( Change{ EditMetadata{ W.currentVolumeId_, M } } );
        QElapsedTimer Time;
        Time.start();
        F.library_.reset();
        QVERIFY( Time.elapsed() < 1000 );
        F.Restart();
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.Do( FindVolume{ W.currentVolumeId_ } ), "" );
        QCOMPARE( F.found_.rating_, 4 );
        QCOMPARE( F.found_.volumes_.first().reading_.position_.page_, 2 );
        QCOMPARE( F.found_.volumes_.first().metadata_.summary_, M.summary_ );
    }

    void renameWatchedFolder()
    {
        Fixture F;
        F.folder_.automatic_ = true;
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ >= 1, 5000 );
        QVERIFY( Pictures( F.File( "before" ), "감시", "1" ) );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ >= 2, 5000 );
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.volumeCount_, 1 );
        auto Id = F.list_.works_.first().currentVolumeId_;
        QVERIFY( QDir().rename( F.File( "before" ), F.File( "after" ) ) );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ >= 3, 5000 );
        QCOMPARE( F.Do( FindVolume{ Id } ), "" );
        QCOMPARE( F.found_.volumes_.first().path_, F.File( "after" ) );
        QVERIFY( QDir().rename( F.folder_.path_, F.root_.filePath( "renamed" ) ) );
        QVERIFY( QDir( F.root_.filePath( "renamed" ) ).removeRecursively() );
    }
    void recovery()
    {
        Fixture F;
        QVERIFY( QDir().mkpath( QFileInfo( F.DbPath() ).path() ) );
        QVERIFY( sample::Write( F.DbPath(), QByteArray( 4096, 'x' ) ) );
        QCOMPARE( F.Do( Settings{} ), "" );
        QDir Meta( QFileInfo( F.DbPath() ).path() );
        auto Backups = Meta.entryList( { "library.db.corrupt-*" }, QDir::Files );
        QCOMPARE( Backups.size(), 1 );
        QFile File( Meta.filePath( Backups.first() ) );
        QVERIFY( File.open( QIODevice::ReadOnly ) );
        QCOMPARE( File.readAll(), QByteArray( 4096, 'x' ) );
        F.library_.reset();
        auto D = Db::Open( F.DbPath(), {}, nullptr );
        QVERIFY( D );
        QCOMPARE( One( *D, "PRAGMA application_id" ).toInt(), 0x4843424b );
        QCOMPARE( One( *D, "PRAGMA user_version" ).toInt(), 1 );
        QCOMPARE( One( *D, "PRAGMA journal_mode" ).toString(), "wal" );
        QVERIFY( D->Exec( "PRAGMA user_version=2" ) );
        F.Restart();
        QCOMPARE( F.Open(), "library-newer-version" );
        QCOMPARE( Meta.entryList( { "library.db.corrupt-*" }, QDir::Files ), Backups );
        QCOMPARE( One( *D, "PRAGMA user_version" ).toInt(), 2 );
    }
    void twoConnections()
    {
        Fixture F;
        QVERIFY( Pictures( F.File( "1" ), "밤", "1" ) );
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.volumeCount_, 1 );
        const auto Id = F.list_.works_.front().currentVolumeId_;
        Fixture G;
        G.paths_ = F.paths_;
        G.folder_ = F.folder_;
        G.Restart();
        QCOMPARE( G.Open(), "" );
        Reading R;
        R.state_ = ReadState::Reading;
        R.position_.page_ = 2;
        R.lastReadMs_ = 200;
        QCOMPARE( G.Do( Change{ SetReading{ Id, R } } ), "" );
        R.position_.page_ = 1;
        R.lastReadMs_ = 100;
        QCOMPARE( F.Do( Change{ SetReading{ Id, R } } ), "" );
        QCOMPARE( F.Do( FindVolume{ Id } ), "" );
        QCOMPARE( F.found_.volumes_.first().reading_.position_.page_, 2 );
        auto D = Db::Open( F.DbPath(), {}, nullptr );
        QVERIFY( D && D->Exec( "BEGIN IMMEDIATE" ) );
        QVERIFY( !G.Do( Change{ Rate{ F.found_.id_, 5 } } ).isEmpty() );
        QVERIFY( D->Exec( "ROLLBACK" ) );
        QCOMPARE( G.Do( Change{ Rate{ F.found_.id_, 4 } } ), "" );
        QCOMPARE( F.Do( FindVolume{ Id } ), "" );
        QCOMPARE( F.found_.rating_, 4 );
    }
    void rulesAndShelves()
    {
        Fixture F;
        for( auto Number : QStringList{ "1", "3", "3", "번외", "3.5" } )
        {
            auto Name = Number + "-" + Id();
            QVERIFY( Pictures( F.File( Name ), "밤", Number ) );
        }
        QVERIFY( Pictures( F.File( "기타" ), "다른 책", "1", "지수", true ) );
        QCOMPARE( F.Do( Settings{} ), "" );
        QCOMPARE( F.Do( SuggestFolders{} ), "" );
        QCOMPARE( F.Do( Scan{ F.folder_, true } ), "" );
        QCOMPARE( F.scan_.counts_.value( Kind::Comic ), 5 );
        QCOMPARE( F.scan_.counts_.value( Kind::Webtoon ), 1 );
        QVERIFY( !F.scan_.indexed_ );
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.volumeCount_, 0 );
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.works_.size(), 2 );
        QCOMPARE( F.list_.categories_.value( "dir:" + F.folder_.path_ ), 2 );
        QCOMPARE( F.list_.categories_.value( "new" ), 2 );
        QCOMPARE( F.Do( Query{ "author:유나" } ), "" );
        QCOMPARE( F.list_.works_.size(), 1 );
        auto W = F.list_.works_.first();
        QCOMPARE( W.gaps_, QList<int>{ 2 } );
        QCOMPARE( W.volumes_.size(), 5 );
        QCOMPARE( W.volumes_.at( 3 ).metadata_.number_, "3.5" );
        QCOMPARE( W.volumes_.last().metadata_.number_, "번외" );
        QCOMPARE( W.metadata_.direction_, Direction::LeftToRight );
        QVERIFY( W.metadata_.genres_.contains( "모험" ) );
        QCOMPARE( F.Do( Change{ Rate{ W.id_, 5 } } ), "" );
        Query Q;
        Q.filters_ = { { "rate", { "high" } },
                       { "genre", { "모험", "없는 것" } },
                       { "year", { "2024+" } },
                       { "kind", { "comic", "webtoon" } } };
        Q.text_ = "새벽";
        QCOMPARE( F.Do( Q ), "" );
        QCOMPARE( F.list_.works_.size(), 1 );
        QCOMPARE( F.list_.facets_["rate"]["none"], 1 );
        QCOMPARE( F.list_.facets_["kind"]["comic"], 1 );
        QCOMPARE( F.Do( Change{ Shelf{ {}, "다 읽을 책", true, Q } } ), "" );
        QCOMPARE( F.Do( Change{ Shelf{ {}, "내 책", false, {}, { W.id_ } } } ), "" );
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.shelves_.size(), 2 );
        auto Shelves = F.list_.shelves_;
        QCOMPARE( F.Do( Query{ "smart:" + Shelves.front().id_ } ), "" );
        QCOMPARE( F.list_.works_.size(), 1 );
        QCOMPARE( F.Do( Query{ "shelf:" + Shelves.back().id_ } ), "" );
        QCOMPARE( F.list_.works_.size(), 1 );
        QCOMPARE( F.Do( Change{ RemoveShelf{ Shelves.back().id_ } } ), "" );
        Reading R;
        R.state_ = ReadState::Done;
        R.lastReadMs_ = 1;
        QCOMPARE( F.Do( Change{ SetReading{ W.currentVolumeId_, R } } ), "" );
        QCOMPARE( F.Do( Query{ "reading" } ), "" );
        QCOMPARE( F.list_.continuing_.size(), 1 );
        QCOMPARE( F.list_.works_.first().currentVolumeId_, W.volumes_.at( 1 ).id_ );
        FixSeries Fix{ "고친 제목", {} };
        for( int I = 0; I < 5; ++I )
            Fix.numbersByVolume_.insert( W.volumes_.at( I ).id_, QString::number( I + 1 ) );
        QCOMPARE( F.Do( Change{ Fix } ), "" );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.Do( FindVolume{ W.currentVolumeId_ } ), "" );
        QCOMPARE( F.found_.metadata_.title_, "고친 제목" );
        QCOMPARE( F.found_.id_, W.id_ );
        QCOMPARE( F.found_.volumes_.size(), 5 );
        QVERIFY( F.found_.gaps_.isEmpty() );
        QCOMPARE( F.found_.rating_, 5 );
    }
    void offlineAndReplace()
    {
        Fixture F;
        const auto First = F.File( "first.epub" ), Next = F.File( "next.epub" );
        auto Bytes = sample::Epub( sample::Books().at( 2 ) );
        QVERIFY( sample::Write( First, Bytes ) );
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.volumeCount_, 1 );
        auto W = F.list_.works_.first();
        auto Id = W.currentVolumeId_;
        auto M = W.metadata_;
        M.title_ = "교정";
        M.publisher_.clear();
        QCOMPARE( F.Do( Change{ EditMetadata{ Id, M } } ), "" );
        QVERIFY( QFile::rename( First, Next ) );
        QCOMPARE( F.Do( Change{ Relocate{ Id, {} } } ), "" );
        QCOMPARE( F.Do( FindVolume{ {}, Next } ), "" );
        QCOMPARE( F.found_.currentVolumeId_, Id );
        QCOMPARE( F.found_.metadata_.title_, "교정" );
        QCOMPARE( F.found_.metadata_.publisher_, "" );
        auto Away = F.root_.filePath( "away" );
        QVERIFY( QDir().rename( F.folder_.path_, Away ) );
        QCOMPARE( F.Do( Scan{ F.folder_ } ), "folder-offline" );
        QVERIFY( F.scan_.offline_ );
        QCOMPARE( F.Do( FindVolume{ Id } ), "" );
        QCOMPARE( F.found_.volumes_.first().availability_, Availability::Offline );
        QVERIFY( QDir().rename( Away, F.folder_.path_ ) );
        QVERIFY( QFile::rename( Next, F.root_.filePath( "old" ) ) );
        QCOMPARE( F.Do( Change{ Relocate{ Id, {} } } ), "relocate-not-found" );
        QVERIFY( sample::Write( First, Bytes ) );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.works_.first().currentVolumeId_, Id );
        QVERIFY( QFile::rename( First, F.root_.filePath( "saved" ) ) );
        QVERIFY( sample::Write( First, sample::Epub( sample::Books().at( 5 ) ) ) );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.volumeCount_, 1 );
        QVERIFY( F.list_.works_.first().currentVolumeId_ != Id );
        QCOMPARE( F.Do( Change{ Relocate{ Id, First } } ), "relocate-conflict" );
        QVERIFY( QFile::remove( First ) );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.works_.first().volumes_.first().availability_, Availability::Missing );
    }

    void formatsAndCovers()
    {
        Fixture F;
        const auto Samples = sample::Books();
        QVERIFY( sample::Write( F.File( "달빛 1.cbz" ), sample::Comic( Samples.at( 0 ), 1 ) ) );
        QVERIFY( Pictures( F.File( "웹툰" ), "세로", "1", "작가", true ) );
        QVERIFY( sample::Write(
            F.File( "book.epub" ),
            sample::Epub(
                Samples.at( 2 ),
                R"(<meta property="belongs-to-collection" id="s">시리즈</meta><meta refines="#s" property="group-position">4</meta>)" ) ) );
        QVERIFY( sample::Pdf( F.File( "network.pdf" ), Samples.at( 4 ) ) );
        hc::document::epub::detail::StoredZipWriter Empty( {} );
        Empty.Add( "note.txt", "text" );
        QVERIFY( sample::Write( F.File( "other.zip" ), Empty.Finish() ) );
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.works_.size(), 4 );
        auto All = F.list_.works_;
        QSet<Kind> Seen;
        for( const auto& W : All )
        {
            auto V = W.volumes_.first();
            qInfo() << V.path_ << V.error_ << V.metadata_.title_;
            QCOMPARE( V.availability_, Availability::Ready );
            Seen.insert( V.kind_ );
            if( V.kind_ == Kind::Comic )
                QCOMPARE( V.metadata_.author_, "한서우" );
            if( V.kind_ == Kind::Pdf )
                QCOMPARE( V.metadata_.title_, "처음 배우는 네트워크" );
            if( V.kind_ == Kind::Epub )
            {
                QCOMPARE( V.metadata_.series_, "시리즈" );
                QCOMPARE( V.metadata_.number_, "4" );
            }
            Cover Request{ V.coverKey_, { 128, 128 } };
            auto Id = F.library_->Submit( Request );
            auto Cancel = F.library_->Submit( Request );
            F.library_->Cancel( Cancel );
            QCOMPARE( F.Wait( Cancel ), "cancelled" );
            QCOMPARE( F.Wait( Id ), "" );
            QCOMPARE( F.finishes_.value( Cancel ), 1 );
            QVERIFY( !F.images_.contains( Cancel ) );
            auto Image = F.images_.value( Id );
            QVERIFY( !Image.isNull() );
            QVERIFY( Image.width() <= 128 && Image.height() <= 128 );
        }
        QCOMPARE( Seen.size(), 4 );
        QCOMPARE( F.Do( CacheUsage{} ), "" );
        QVERIFY( F.bytes_ > 0 );
        const auto Chosen = F.root_.filePath( "choice.png" );
        QImage Red( 42, 42, QImage::Format_RGB32 );
        Red.fill( Qt::red );
        QVERIFY( Red.save( Chosen ) );
        QCOMPARE( F.Do( Change{ SetCover{ All.front().currentVolumeId_, Chosen } } ), "" );
        QCOMPARE( F.Do( Change{ ClearCovers{} } ), "" );
        QCOMPARE( F.Do( CacheUsage{} ), "" );
        QCOMPARE( F.bytes_, 0 );
        QCOMPARE( F.Do( FindVolume{ All.front().currentVolumeId_ } ), "" );
        auto Id = F.library_->Submit( Cover{ F.found_.volumes_.first().coverKey_, { 80, 80 } } );
        QCOMPARE( F.Wait( Id ), "" );
        QCOMPARE( F.images_[Id].pixelColor( 0, 0 ), QColor( Qt::red ) );
        auto ScanId = F.library_->Submit( Scan{ F.folder_ } );
        F.library_->Cancel( ScanId );
        QCOMPARE( F.Wait( ScanId ), "cancelled" );
        QCOMPARE( F.finishes_.value( ScanId ), 1 );
    }
    void damagedAndDisabled()
    {
        Fixture F;
        auto Path = F.File( "broken" );
        QVERIFY( Pictures( Path, "손상", "1" ) );
        QVERIFY( sample::Write( QDir( Path ).filePath( "2.png" ), "not image" ) );
        QVERIFY( sample::Write( F.File( "error.pdf" ), "invalid" ) );
        F.folder_.kinds_.removeAll( Kind::Pdf );
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.volumeCount_, 1 );
        QCOMPARE( F.automatic_ <= 1, true );
        auto W = F.list_.works_.first();
        auto V = W.volumes_.front();
        QCOMPARE( V.availability_, Availability::Damaged );
        QCOMPARE( V.readablePages_, 1 );
        QCOMPARE( V.reading_.position_.pageCount_, 3 );
        QCOMPARE( F.Do( Change{ HideVolumes{ { V.id_ } } } ), "" );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.volumeCount_, 0 );
        QCOMPARE( F.Do( Change{ HideVolumes{ { V.id_ }, false } } ), "" );
        QCOMPARE( F.Do( Settings{} ), "" );
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.volumeCount_, 0 );
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.volumeCount_, 1 );
    }
    void historyAndBackup()
    {
        Fixture F;
        const auto Epub = sample::Epub( sample::Books().at( 2 ) );
        auto File = F.File( "comic.cbz" );
        QVERIFY( sample::Write( File, sample::Comic( sample::Books().at( 0 ), 1 ) ) );
        QVERIFY( sample::Write( F.File( "one.epub" ), Epub ) );
        QFileInfo Info( File );
        auto Rev = QString::number( Info.size() ) + ":" + QString::number( Info.lastModified().toMSecsSinceEpoch() );
        auto Entry = QJsonObject{ { "page", 1 },    { "pageCount", 3 },   { "pageId", "old" }, { "revision", Rev },
                                  { "saved", 345 }, { "relative", 0.75 }, { "part", 1 } };
        QDir Config( F.paths_.configDirectory_ );
        auto Old = Config.filePath( "HyperViewer-reading.json" );
        auto Legacy = Json( { { File, Entry } } ).toUtf8();
        QVERIFY( sample::Write( Old, Legacy ) );
        QVERIFY( Config.mkdir( "epub-state" ) );
        QVERIFY( sample::Write( Config.filePath( "epub-state/" + Hash( Epub ) + ".json" ),
                                R"json({"schemaVersion":1,"locator":"epubcfi(/6/2)"})json" ) );
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.works_.size(), 2 );
        QCOMPARE( F.list_.continuing_.size(), 2 );
        auto W = F.list_.works_.front();
        auto V = W.volumes_.first();
        QCOMPARE( V.reading_.position_.relative_, 0.75 );
        QCOMPARE( V.reading_.position_.page_, 1 );
        auto R = F.list_.works_.back().volumes_.front().reading_;
        QCOMPARE( R.position_.locator_, "epubcfi(/6/2)" );
        QCOMPARE( R.position_.progress_, -1. );
        QCOMPARE( R.lastReadMs_, 0 );
        R.position_.page_ = 2;
        R.lastReadMs_ = 1000;
        QCOMPARE( F.Do( Change{ SetReading{ V.id_, R } } ), "" );
        QCOMPARE( F.Do( Change{ ImportHistory{} } ), "" );
        QCOMPARE( F.Do( FindVolume{ V.id_ } ), "" );
        QCOMPARE( F.found_.volumes_.first().reading_.position_.page_, 2 );
        QFile Read( Old );
        QVERIFY( Read.open( QIODevice::ReadOnly ) );
        QCOMPARE( Read.readAll(), Legacy );
        QCOMPARE( F.Do( Change{ Shelf{ {}, "선반", false, {}, { W.id_ } } } ), "" );
        const auto Backup = F.root_.filePath( "backup.json" );
        QCOMPARE( F.Do( Change{ ExportLibrary{ Backup } } ), "" );
        Fixture G;
        G.folder_ = F.folder_;
        QCOMPARE( G.Do( Settings{} ), "" );
        QCOMPARE( G.Do( Change{ ImportLibrary{ Backup } } ), "" );
        QCOMPARE( G.Do( Query{} ), "" );
        QCOMPARE( G.list_.volumeCount_, 0 );
        QCOMPARE( G.Open(), "" );
        QCOMPARE( G.Do( FindVolume{ V.id_ } ), "" );
        QCOMPARE( G.found_.volumes_.first().reading_.lastReadMs_, 1000 );
        QCOMPARE( G.Do( Query{} ), "" );
        QCOMPARE( G.list_.shelves_.size(), 1 );
        QCOMPARE( G.Do( Change{ Rate{ W.id_, 5 } } ), "" );
        QCOMPARE( G.Do( Change{ ImportLibrary{ Backup } } ), "" );
        QCOMPARE( G.Do( FindVolume{ V.id_ } ), "" );
        QCOMPARE( G.found_.rating_, 5 );
        QFile Source( Backup );
        QVERIFY( Source.open( QIODevice::ReadOnly ) );
        auto Doc = QJsonDocument::fromJson( Source.readAll() ).object();
        auto Items = Doc["volumes"].toArray();
        auto Bad = Items.first().toObject();
        Bad["id"] = hc::books::detail::Id();
        Items[0] = Bad;
        Doc["volumes"] = Items;
        auto Invalid = F.root_.filePath( "bad.json" );
        QVERIFY( sample::Write( Invalid, Json( Doc ).toUtf8() ) );
        QCOMPARE( G.Do( Change{ ImportLibrary{ Invalid } } ), "import-path-conflict" );
        QCOMPARE( G.Do( Query{} ), "" );
        QCOMPARE( G.list_.volumeCount_, 2 );
        F.paths_.privateReading_ = true;
        F.Restart();
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.Do( FindVolume{ V.id_ } ), "" );
        QCOMPARE( F.found_.state_, ReadState::Unread );
        QCOMPARE( F.Do( Change{ SetReading{ V.id_, R } } ), "private-reading" );
    }
    void explicitReplacementAndExclusions()
    {
        Fixture F;
        auto Books = sample::Books();
        auto Path = F.File( "volume.epub" );
        QVERIFY( sample::Write( Path, sample::Epub( Books.at( 2 ) ) ) );
        QVERIFY( Pictures( F.File( "skip" ), "제외", "1" ) );
        F.folder_.exclusions_ = { "skip" };
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.volumeCount_, 1 );
        auto Before = F.list_.works_.front();
        QCOMPARE( F.Do( Change{ Rate{ Before.id_, 4 } } ), "" );
        QVERIFY( QFile::rename( Path, F.root_.filePath( "before" ) ) );
        QVERIFY( sample::Write( Path, sample::Epub( Books.at( 5 ) ) ) );
        QCOMPARE( F.Do( Scan{ F.folder_, false, Before.currentVolumeId_ } ), "" );
        QCOMPARE( F.Do( FindVolume{ Before.currentVolumeId_ } ), "" );
        QCOMPARE( F.found_.rating_, 4 );
        QCOMPARE( F.found_.metadata_.title_, Books.at( 5 ).title_ );
        QCOMPARE( F.found_.id_, Before.id_ );
        const auto Key = F.found_.volumes_.first().coverKey_;
        auto Cancelled = F.library_->Submit( Cover{ Key, { 51, 51 } } );
        F.library_->Cancel( Cancelled );
        auto Again = F.library_->Submit( Cover{ Key, { 51, 51 } } );
        QCOMPARE( F.Wait( Cancelled ), "cancelled" );
        QCOMPARE( F.Wait( Again ), "" );
        QVERIFY( !F.images_.value( Again ).isNull() );
    }
    void sampleLibrary()
    {
        Fixture F;
        F.folder_ = sample::WriteBooks( F.folder_.path_, false );
        QVERIFY( !F.folder_.path_.isEmpty() );
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.ScanAll(), "" );
        const auto Expected = sample::SampleListing();
        int Episodic = 0;
        for( const auto& W : F.list_.works_ )
        {
            if( W.volumes_.front().kind_ == Kind::Webtoon )
                ++Episodic;
            for( const auto& V : W.volumes_ )
                QCOMPARE( V.episodic_, V.kind_ == Kind::Webtoon );
        }
        QCOMPARE( Episodic, 2 );
        QCOMPARE( F.list_.volumeCount_, Expected.volumeCount_ );
        QCOMPARE( F.list_.works_.size(), Expected.works_.size() );
        for( const auto& Change : sample::ReadingChanges( F.list_ ) )
            QCOMPARE( F.Do( Change ), "" );
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.continuing_.size(), 4 );
        QCOMPARE( F.list_.works_.first().metadata_.title_, "달빛 식당" );
        QCOMPARE( F.list_.works_.first().rating_, 5 );
        QCOMPARE( F.list_.categories_.value( "reading" ), 6 );
        QCOMPARE( F.list_.categories_.value( "done" ), 4 );
        QCOMPARE( F.list_.categories_.value( "unread" ), 10 );
    }
    void sampledFingerprint()
    {
        Fixture F;
        auto Path = F.File( "large.bin" );
        QByteArray Bytes( 4 * 1024 * 1024, 'a' );
        QVERIFY( sample::Write( Path, Bytes ) );
        qint64 Read = 0;
        auto Original = Fingerprint( { Path }, {}, &Read );
        QVERIFY( Original.startsWith( "s1:" ) );
        QCOMPARE( Read, 192 * 1024 );
        for( auto Offset : { qsizetype( 0 ), Bytes.size() / 2, Bytes.size() - 1 } )
        {
            Bytes[Offset] = 'b';
            QVERIFY( sample::Write( Path, Bytes ) );
            QVERIFY( Fingerprint( { Path }, {} ) != Original );
            Bytes[Offset] = 'a';
        }
    }
    void networkZipFallback()
    {
        const auto Original = sample::Comic( sample::Books().first(), 1 );
        const auto Central = Original.indexOf( "PK\x01\x02" );
        QVERIFY( Central > 0 );
        const auto Accepted = []( const QByteArray& Bytes ) {
            ZipSample Sample;
            return NetworkZip().Read( Sample, Bytes.size(), Bytes.right( 65536 ), {},
                                      [&]( qint64 At, qint64 Length ) { return Bytes.mid( At, Length ); } );
        };
        QVERIFY( Accepted( Original ) );
        // ZIP 암호 비트가 있거나, 헤더와 CRC가 맞지 않으면 일반 판독기의 판정에 맡긴다.
        auto Changed = Original;
        Changed[Central + 8] |= 1;
        Changed[6] |= 1;
        QVERIFY( !Accepted( Changed ) );
        Changed = Original;
        Changed[Central + 16] ^= 1;
        Changed[14] ^= 1;
        QVERIFY( !Accepted( Changed ) );
        Changed = Original;
        Changed[Central + 45] = 127;
        QVERIFY( !Accepted( Changed ) );
        QVERIFY( !Accepted( Original.chopped( 1 ) ) );
    }
    void networkZipIdentity()
    {
        Fixture F;
        auto Options = std::make_shared<Hooks>();
        auto Fast = std::make_shared<std::atomic_int>();
        auto Files = std::make_shared<std::atomic_int>();
        Options->network_ = []( const QString& ) { return true; };
        Options->networkZip_ = [Fast] { ++*Fast; };
        Options->fileId_ = [Files]( const QString& ) { ++*Files; };
        F.hooks_ = Options;
        F.Restart();
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
        const auto Page = sample::Png( sample::Books().first() );
        QStringList Paths;
        // 작은 ZIP 전체와 머리·가운데·끝 구간을 나누어 읽는 큰 ZIP을 함께 확인한다.
        for( int I = 0; I < 8; ++I )
        {
            hc::document::epub::detail::StoredZipWriter Zip( {} );
            Zip.Add( "첫 장/001.png", Page );
            Zip.Add( "첫 장/002.png", Page + QByteArray( I * 110000, '0' ) );
            Zip.Add( "첫 장/003.png", Page );
            Paths << F.File( QString( "archive %1.zip" ).arg( I ) );
            QVERIFY( sample::Write( Paths.last(), Zip.Finish() ) );
        }
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.volumeCount_, Paths.size() );
        QCOMPARE( Fast->load(), Paths.size() );
        auto D = Db::Open( F.DbPath(), {}, nullptr );
        QVERIFY( D );
        for( const auto& Path : std::as_const( Paths ) )
        {
            const auto Stored = One( *D, "SELECT fingerprint FROM volumes WHERE pathKey=?", { Key( Path ) } );
            QCOMPARE( Stored.toString(), Fingerprint( { Path }, {} ) );
        }
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( Files->load(), Paths.size() );
        const auto Id = One( *D, "SELECT id FROM volumes WHERE pathKey=?", { Key( Paths.last() ) } );
        const auto Next = F.File( "renamed.zip" );
        QVERIFY( QFile::rename( Paths.last(), Next ) );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( One( *D, "SELECT id FROM volumes WHERE pathKey=?", { Key( Next ) } ), Id );
    }
    void mixedArchives()
    {
        const auto Book = sample::Books().first();
        const auto Normal = sample::Png( Book );
        QImage Strip( 64, 640, QImage::Format_RGB32 );
        Strip.fill( Qt::red );
        QBuffer Long;
        QVERIFY( Long.open( QIODevice::WriteOnly ) );
        QVERIFY( Strip.save( &Long, "PNG" ) );
        // 압축 순서와 읽는 순서가 다르고, 표지와 본문의 가로세로 비율도 다르다.
        auto Archive = [&]( bool Broken ) {
            hc::document::epub::detail::StoredZipWriter Zip( {} );
            Zip.Add( "003.png", Long.data() );
            Zip.Add( "001.png", Broken ? QByteArray( "broken" ) : Normal );
            Zip.Add( "002.png", Long.data() );
            return Zip.Finish();
        };
        const QList<QByteArray> Inputs{ sample::Comic( Book, 1, 1 ), Archive( false ), Archive( true ),
                                        sample::Comic( Book, 2, 2 ), sample::Comic( Book, 3, 7 ) };
        QStringList Expected;
        for( int Pass = 0; Pass < 2; ++Pass )
        {
            Fixture F;
            auto Options = std::make_shared<Hooks>();
            auto Fast = std::make_shared<std::atomic_int>();
            Options->network_ = [Pass]( const QString& ) { return Pass != 0; };
            Options->networkZip_ = [Fast] { ++*Fast; };
            F.hooks_ = Options;
            F.Restart();
            QCOMPARE( F.Open(), "" );
            QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
            for( int I = 0; I < Inputs.size(); ++I )
                QVERIFY( sample::Write( F.File( QString( "item %1.cbz" ).arg( I ) ), Inputs.at( I ) ) );
            QCOMPARE( F.ScanAll(), "" );
            QCOMPARE( F.list_.volumeCount_, Inputs.size() );
            // 첫 쪽이 손상된 한 권은 기존 압축 판독기가 판정한다.
            QCOMPARE( Fast->load(), Pass ? 4 : 0 );
            QMap<QString, Volume> ByName;
            for( const auto& W : F.list_.works_ )
                for( const auto& V : W.volumes_ )
                    ByName.insert( QFileInfo( V.path_ ).fileName(), V );
            QCOMPARE( ByName.size(), Inputs.size() );
            QStringList Actual;
            for( int I = 0; I < Inputs.size(); ++I )
            {
                const auto Name = QString( "item %1.cbz" ).arg( I );
                QVERIFY( ByName.contains( Name ) );
                const auto V = ByName.value( Name );
                QCOMPARE( V.availability_, I == 2 ? Availability::Damaged : Availability::Ready );
                QCOMPARE( V.kind_, I == 1 || I == 2 ? Kind::Webtoon : Kind::Comic );
                QCOMPARE( V.episodic_, I == 1 || I == 2 );
                const QList<int> Counts{ 1, 3, 3, 2, 7 };
                QCOMPARE( V.reading_.position_.pageCount_, Counts.at( I ) );
                Actual << Name << V.metadata_.series_ << V.metadata_.number_ << V.metadata_.author_
                       << V.error_ << QString::number( V.readablePages_ );
            }
            if( Pass )
                QCOMPARE( Actual, Expected );
            Expected = Actual;
        }
    }
    void stopArchiveScan_data()
    {
        QTest::addColumn<bool>( "Network" );
        QTest::newRow( "local" ) << false;
        QTest::newRow( "network" ) << true;
    }
    void stopArchiveScan()
    {
        QFETCH( bool, Network );
        for( const bool Close : { false, true } )
        {
            Fixture F;
            auto Options = std::make_shared<Hooks>();
            Options->network_ = [Network]( const QString& ) { return Network; };
            F.hooks_ = Options;
            F.Restart();
            QCOMPARE( F.Open(), "" );
            QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
            const auto Bytes = sample::Comic( sample::Books().first(), 1, 5 );
            for( int I = 0; I < 60; ++I )
                QVERIFY( sample::Write( F.File( QString( "stop %1.cbz" ).arg( I ) ), Bytes ) );
            QObject Guard;
            QEventLoop Loop;
            int Last = 0;
            bool Ordered = true;
            connect( F.library_.get(), &Library::scanChanged, &Guard, [&]( RequestId Id, const ScanStatus& Status ) {
                if( !Id )
                    return;
                Ordered &= Status.processed_ >= Last;
                Last = Status.processed_;
                if( Last > 0 )
                    Loop.quit();
            } );
            QTimer::singleShot( 5000, &Loop, &QEventLoop::quit );
            const auto Request = F.library_->Submit( Scan{ F.folder_ } );
            Loop.exec();
            QVERIFY( Ordered && Last > 0 && Last < 60 );
            QElapsedTimer Timer;
            Timer.start();
            if( !Close )
            {
                F.library_->Cancel( Request );
                QCOMPARE( F.Wait( Request ), "cancelled" );
                QCOMPARE( F.finishes_.value( Request ), 1 );
                Timer.restart();
            }
            F.library_.reset();
            const auto Elapsed = Timer.elapsed();
            qInfo() << "archive close ms" << Elapsed << "after cancel" << !Close;
            QVERIFY( Elapsed <= 800 );
            F.Restart();
            QCOMPARE( F.Open(), "" );
            QCOMPARE( F.Do( Query{} ), "" );
            QVERIFY( F.list_.volumeCount_ < 60 );
        }
    }
    void threeHundredArchives()
    {
        const int Count = qEnvironmentVariableIsSet( "HC_BOOK_MEASURE_2000" ) ? 2000 : 300;
        Fixture F;
        auto Options = std::make_shared<Hooks>();
        auto Backends = std::make_shared<std::atomic_int>();
        auto Ids = std::make_shared<std::atomic_int>();
        Options->backend_ = [Backends] { ++*Backends; };
        Options->fileId_ = [Ids]( const QString& ) { ++*Ids; };
        F.hooks_ = Options;
        F.Restart();
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
        auto Book = sample::Books().front();
        for( int I = 1; I <= Count; ++I )
            QVERIFY( sample::Write( F.File( QString( "library %1.cbz" ).arg( I ) ), sample::Comic( Book, I ) ) );
        QElapsedTimer Timer;
        qint64 First = -1;
        int Visible = 0;
        RequestId QueryId = 0;
        QObject Guard;
        connect( F.library_.get(), &Library::changed, &Guard, [&] {
            if( !QueryId )
                QueryId = F.library_->Submit( Query{} );
        } );
        connect( F.library_.get(), &Library::listed, &Guard, [&]( RequestId Id, const Listing& List ) {
            if( Id == QueryId )
            {
                First = Timer.elapsed();
                Visible = List.volumeCount_;
            }
        } );
        Timer.start();
        QCOMPARE( F.Do( Scan{ F.folder_ } ), "" );
        qInfo() << Count << "CBZ first" << First << "ms visible" << Visible << "complete" << Timer.elapsed() << "ms batches"
                << F.changes_.size() << "backend" << Backends->load();
        QVERIFY( First >= 0 && First < 1000 );
        QVERIFY( Visible > 0 && Visible < Count );
        QVERIFY( F.changes_.size() >= 1 + ( Count + 48 ) / 50 );
        QCOMPARE( Backends->load(), 1 );
        QCOMPARE( Ids->load(), Count );
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.volumeCount_, Count );
        auto Revision = F.list_.revision_;
        auto DbConn = Db::Open( F.DbPath(), {}, nullptr );
        QVERIFY( DbConn );
        QVERIFY( DbConn->Exec(
            "CREATE TRIGGER reject_update BEFORE UPDATE ON volumes BEGIN SELECT RAISE(ABORT,'unchanged'); END" ) );
        F.changes_.clear();
        for( int I = 0; I < 3; ++I )
        {
            Timer.restart();
            QCOMPARE( F.ScanAll(), "" );
            qInfo() << "unchanged scan and query" << Timer.nsecsElapsed() / 1e6 << "ms";
        }
        QVERIFY( F.changes_.isEmpty() );
        QCOMPARE( F.list_.revision_, Revision );
        QCOMPARE( Ids->load(), Count );
        QCOMPARE( Backends->load(), 1 );
    }
    // 실제 NAS 책 폴더를 읽기만 한다. 이름은 남기지 않고 개수와 시간만 적는다.
    void realFolder()
    {
        const auto Path = qEnvironmentVariable( "HC_BOOK_REAL_FOLDER" );
        if( Path.isEmpty() )
            QSKIP( "HC_BOOK_REAL_FOLDER is not set" );
        const auto State = [&] {
            QHash<QString, QPair<qint64, QDateTime>> Result;
            QDirIterator It( Path, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories );
            while( It.hasNext() )
            {
                const auto Info = It.nextFileInfo();
                Result[Info.filePath()] = { Info.size(), Info.lastModified() };
            }
            return Result;
        };
        const auto Before = State();
        Fixture F;
        F.folder_.path_ = QDir::fromNativeSeparators( Path );
        auto Options = std::make_shared<Hooks>();
        // 자동 검사와 수동 검사가 같은 파일을 두 번 열지 않도록 예약 시각을 고정한다.
        Options->clock_ = [] { return 1LL; };
        auto Fast = std::make_shared<std::atomic_int>();
        auto Active = std::make_shared<std::atomic_int>();
        auto Fallback = std::make_shared<std::atomic_int>();
        Options->networkZip_ = [Fast] { ++*Fast; };
        Options->archiveJob_ = [Active]( int Delta ) { *Active += Delta; };
        Options->backend_ = [Fallback] { ++*Fallback; };
        F.hooks_ = Options;
        F.Restart();
        QCOMPARE( F.Open(), "" );
        QElapsedTimer Timer;
        qint64 First = -1;
        QObject Guard;
        connect( F.library_.get(), &Library::changed, &Guard, [&] {
            if( First < 0 )
                First = Timer.elapsed();
        } );
        Timer.start();
        const auto Id = F.library_->Submit( Scan{ F.folder_ } );
        const auto Limit = qEnvironmentVariableIntValue( "HC_BOOK_REAL_MS" );
        const bool Complete = QTest::qWaitFor( [&] { return F.completions_.contains( Id ); },
                                               Limit > 0 ? qMin( Limit, 80000 ) : 80000 );
        if( !Complete )
            F.library_->Cancel( Id );
        const auto Spent = Timer.elapsed();
        QCOMPARE( F.Wait( Id ).isEmpty(), Complete );
        const bool Drained = QTest::qWaitFor( [&] { return !Active->load(); }, 1000 );
        qInfo() << "fast" << Fast->load() << "backends" << Fallback->load() << "drain ms" << Timer.elapsed() - Spent;
        QCOMPARE( F.Do( Query{} ), "" );
        QHash<int, int> Kinds, States;
        int Informed = 0, Episodic = 0, NoCover = 0;
        for( const auto& W : F.list_.works_ )
            for( const auto& V : W.volumes_ )
            {
                ++Kinds[int( V.kind_ )];
                ++States[int( V.availability_ )];
                Informed += V.hasMetadata_;
                Episodic += V.episodic_;
                NoCover += V.coverKey_.isEmpty();
            }
        qInfo() << "files" << Before.size() << "complete" << Complete << "first" << First << "ms total" << Spent << "ms works"
                << F.list_.works_.size() << "volumes" << F.list_.volumeCount_ << "kinds" << Kinds << "states" << States << "metadata"
                << Informed << "episodic" << Episodic << "no cover" << NoCover;
        if( Complete )
        {
            Timer.restart();
            QCOMPARE( F.ScanAll(), "" );
            qInfo() << "unchanged rescan" << Timer.elapsed() << "ms";
        }
        QVERIFY( State() == Before );
        QVERIFY( Drained );
    }
    void cancelAfterCommit()
    {
        Fixture F;
        auto Old = F.File( "old.epub" );
        QVERIFY( sample::Write( Old, sample::Epub( sample::Books().at( 2 ) ) ) );
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
        QCOMPARE( F.Do( Query{} ), "" );
        auto Id = F.list_.works_.first().currentVolumeId_;
        QVERIFY( QFile::remove( Old ) );
        for( int I = 0; I < 2; ++I )
            QVERIFY( Pictures( F.File( QString::number( I ) ), "batch", QString::number( I + 1 ) ) );
        auto Options = std::make_shared<Hooks>();
        auto Block = std::make_shared<QSemaphore>();
        auto Calls = std::make_shared<std::atomic_int>();
        Options->fileId_ = [Block, Calls]( const QString& ) {
            if( ++*Calls == 2 )
                Block->tryAcquire( 1, 10000 );
        };
        F.hooks_ = Options;
        F.Restart();
        QCOMPARE( F.Open(), "" );
        auto Request = F.library_->Submit( Scan{ F.folder_ } );
        QTRY_VERIFY_WITH_TIMEOUT( Calls->load() == 2 && !F.changes_.isEmpty(), 5000 );
        F.library_->Cancel( Request );
        QCOMPARE( F.Wait( Request ), "cancelled" );
        Block->release();
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.volumeCount_, 2 );
        QCOMPARE( F.Do( FindVolume{ Id } ), "" );
        QCOMPARE( F.found_.volumes_.first().availability_, Availability::Ready );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.Do( FindVolume{ Id } ), "" );
        QCOMPARE( F.found_.volumes_.first().availability_, Availability::Missing );
        QCOMPARE( F.finishes_[Request], 1 );
    }
    void stalledShare()
    {
        Fixture F;
        auto Options = std::make_shared<Hooks>();
        auto Enter = std::make_shared<QSemaphore>(), Release = std::make_shared<QSemaphore>(),
             Done = std::make_shared<QSemaphore>();
        auto Network = F.root_.filePath( "simulated" );
        Options->network_ = [Network]( const QString& Path ) { return Path.startsWith( Network ); };
        Options->openFolder_ = [Network, Enter, Release, Done]( const QString& Path ) {
            if( Path.startsWith( Network ) )
            {
                Enter->release();
                Release->tryAcquire( 1, 20000 );
                Done->release();
            }
            return 0UL;
        };
        F.hooks_ = Options;
        F.Restart();
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
        auto A = F.library_->Submit( Scan{ { Network + "1" }, true } );
        auto B = F.library_->Submit( Scan{ { Network + "2" }, true } );
        QTRY_VERIFY_WITH_TIMEOUT( Enter->available() == 2, 5000 );
        QElapsedTimer Timer;
        Timer.start();
        QVERIFY( Pictures( F.File( "local" ), "local", "1" ) );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.volumeCount_, 1 );
        QCOMPARE( F.Do( Cover{ F.list_.works_.first().volumes_.first().coverKey_, { 128, 128 } } ), "" );
        auto Local = Timer.restart();
        F.library_->Cancel( A );
        QCOMPARE( F.Wait( A ), "cancelled" );
        auto Cancel = Timer.restart();
        QVERIFY( !F.completions_.contains( B ) );
        F.library_.reset();
        auto Close = Timer.elapsed();
        Release->release( 2 );
        QVERIFY( Done->tryAcquire( 2, 5000 ) );
        qInfo() << "blocked shares local scan/query/cover" << Local << "cancel" << Cancel << "close" << Close << "ms";
        QVERIFY( Local < 5000 && Cancel < 1000 && Close < 1000 );
        QCoreApplication::processEvents();
        QCOMPARE( F.finishes_.value( A ), 1 );
        QVERIFY( !F.finishes_.contains( B ) );
    }
    void skippedSubfolders()
    {
        Fixture F;
        auto Denied = F.File( "denied" ), Busy = F.File( "busy" );
        QVERIFY( Pictures( Denied, "denied", "1" ) && Pictures( Busy, "busy", "1" ) );
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
        auto Options = std::make_shared<Hooks>();
        Options->openFolder_ = [Denied, Busy]( const QString& Path ) {
            return Path == Denied ? 5UL : Path == Busy ? 32UL : 0UL;
        };
        F.hooks_ = Options;
        F.Restart();
        QCOMPARE( F.Open(), "" );
        QVERIFY( Pictures( F.File( "added" ), "other", "1" ) );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.volumeCount_, 3 );
        for( const auto& W : F.list_.works_ )
            QCOMPARE( W.volumes_.first().availability_, Availability::Ready );
        QCOMPARE( F.Do( Scan{ { Denied }, true } ), "folder-access" );
        QVERIFY( !F.scan_.offline_ );
    }
    void resavedAndTargeted()
    {
        Fixture F;
        auto Path = F.File( "series.cbz" );
        auto Book = sample::Books().first();
        QVERIFY( sample::Write( Path, sample::Comic( Book, 1, 5 ) ) );
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
        QCOMPARE( F.Do( Query{} ), "" );
        auto Work = F.list_.works_.first();
        auto Id = Work.currentVolumeId_;
        QStringList AffectedWork{ Work.id_ };
        QCOMPARE( F.Do( Change{ Shelf{ "", "manual", false, {}, AffectedWork } } ), "" );
        QCOMPARE( F.Do( Change{ Rate{ Work.id_, 4 } } ), "" );
        QCOMPARE( F.changes_.last(), AffectedWork );
        Reading R;
        R.state_ = ReadState::Reading;
        R.position_.pageCount_ = 5;
        R.position_.page_ = 4;
        R.position_.pageName_ = "002.png";
        QCOMPARE( F.Do( Change{ SetReading{ Id, R } } ), "" );
        QCOMPARE( F.changes_.last(), AffectedWork );
        QVERIFY( QFile::rename( Path, F.root_.filePath( "old" ) ) );
        QVERIFY( sample::Write( Path, sample::Comic( Book, 1, 3 ) ) );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.shelves_.first().workIds_, AffectedWork );
        auto Updated = F.list_.works_.first();
        QCOMPARE( Updated.rating_, 4 );
        QCOMPARE( Updated.currentVolumeId_, Id );
        QCOMPARE( Updated.volumes_.first().reading_.position_.page_, 1 );
        QCOMPARE( Updated.volumes_.first().reading_.position_.pageCount_, 3 );
        R.position_.page_ = 2;
        R.position_.pageCount_ = 3;
        R.position_.pageName_ = "003.png";
        QCOMPARE( F.Do( Change{ SetReading{ Id, R } } ), "" );
        QVERIFY( QFile::rename( Path, F.root_.filePath( "previous" ) ) );
        QVERIFY( sample::Write( Path, sample::Comic( Book, 1, 2 ) ) );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.works_.first().volumes_.first().reading_.position_.page_, 1 );
        auto Metadata = Updated.volumes_.first().metadata_;
        Metadata.summary_ = "edited";
        QCOMPARE( F.Do( Change{ EditMetadata{ Id, Metadata } } ), "" );
        QCOMPARE( F.changes_.last(), AffectedWork );
        QCOMPARE( F.Do( Change{ HideVolumes{ { Id } } } ), "" );
        QCOMPARE( F.changes_.last(), AffectedWork );
        QVERIFY( QFile::rename( Path, F.root_.filePath( "different" ) ) );
        QVERIFY( sample::Write( Path, sample::Comic( Book, 2, 3 ) ) );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.volumeCount_, 1 );
        QVERIFY( F.list_.works_.first().currentVolumeId_ != Id );
    }
    void looseImages()
    {
        Fixture F;
        auto Bytes = sample::Png( sample::Books().first(), 1 );
        for( auto Name : { "single", "two", "three", "metadata", "archive", "calibre", "pdf" } )
        {
            auto Base = F.File( Name ) + "/";
            QVERIFY( QDir().mkpath( Base ) );
            auto Count = QString( Name ) == "single" || QString( Name ) == "metadata" ? 1
                         : QString( Name ) == "two"                                   ? 2
                                                                                      : 3;
            for( int I = 0; I < Count; ++I )
                QVERIFY( sample::Write( Base + QString::number( I ) + ".png", Bytes ) );
        }
        QVERIFY( sample::Write( F.File( "metadata/ComicInfo.xml" ), "<ComicInfo><Title>test</Title></ComicInfo>" ) );
        QVERIFY( sample::Write( F.File( "archive/book.cbz" ), sample::Comic( sample::Books().first(), 1 ) ) );
        QVERIFY( sample::Write( F.File( "calibre/book.epub" ), sample::Epub( sample::Books().at( 2 ) ) ) );
        QVERIFY( sample::Pdf( F.File( "pdf/test.pdf" ), sample::Books().at( 4 ) ) );
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.volumeCount_, 5 );
        QCOMPARE( F.Do( FindVolume{ {}, F.File( "metadata" ) } ), "" );
        QCOMPARE( F.Do( FindVolume{ {}, F.File( "three" ) } ), "" );
    }
    void rankedHints()
    {
        auto Hints = RankSuggestions( { { "D:/만화/a/title.cbz", 1 },
                                        { "D:/만화/a/extra.zip", 2 },
                                        { "D:/만화/b/여름 2권.rar", 3 },
                                        { "D:/만화/c/backup.zip", 100 },
                                        { "C:/Users/person/Documents/책/a.epub", 4 },
                                        { "C:/Users/person/Documents/b.pdf", 5 },
                                        { "C:/Windows/test.epub" },
                                        { "C:/Program Files/test.pdf" },
                                        { "C:/ProgramData/file.cbz" },
                                        { "D:/$Recycle.Bin/old.cbz" },
                                        { "C:/Users/person/AppData/Local/test.cbz" },
                                        { "D:/Other/archive.7z" } },
                                      {} );
        QCOMPARE( Hints.size(), 2 );
        QCOMPARE( Hints.first().folder_.path_, "D:/만화" );
        QCOMPARE( Hints.first().comics_, 3 );
        QCOMPARE( Hints.first().subfolders_, 2 );
        QCOMPARE( Hints.first().bytes_, 6 );
        QCOMPARE( Hints.last().folder_.path_, "C:/Users/person/Documents" );
        QCOMPARE( Hints.last().epubs_, 1 );
        QCOMPARE( Hints.last().pdfs_, 1 );
    }
    void placeholdersAndTags()
    {
        QVERIFY( !FollowEntry( 0x400, 0xa0000003 ) );
        QVERIFY( !FollowEntry( 0x400, 0xa000000c ) );
        QVERIFY( FollowEntry( 0x400, 0x9000001a ) );
        QVERIFY( FollowEntry( 0x400, 0x80000013 ) );
        Fixture F;
        auto Options = std::make_shared<Hooks>();
        auto Cloud = std::make_shared<std::atomic_bool>( true );
        auto Ids = std::make_shared<std::atomic_int>();
        Options->attributes_ = [Cloud]( const QString& Path, unsigned long A ) {
            return !Cloud->load() ? A : A | ( Path.endsWith( ".cbz" ) ? 0x400000UL : 0x1000UL );
        };
        Options->fileId_ = [Ids]( const QString& ) { ++*Ids; };
        F.hooks_ = Options;
        F.Restart();
        QVERIFY( sample::Write( F.File( "cloud.cbz" ), sample::Comic( sample::Books().first(), 1 ) ) );
        QVERIFY( sample::Write( F.File( "offline.epub" ), sample::Epub( sample::Books().at( 2 ) ) ) );
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.volumeCount_, 2 );
        QStringList Before;
        for( const auto& W : F.list_.works_ )
        {
            auto V = W.volumes_.first();
            QCOMPARE( V.availability_, Availability::Pending );
            QCOMPARE( F.Do( Cover{ V.coverKey_, { 64, 64 } } ), "cloud-placeholder" );
            Before << V.id_;
        }
        QCOMPARE( Ids->load(), 0 );
        *Cloud = false;
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( Ids->load(), 2 );
        for( const auto& W : F.list_.works_ )
        {
            auto V = W.volumes_.first();
            QCOMPARE( V.availability_, Availability::Ready );
            QVERIFY( V.hasMetadata_ && Before.contains( V.id_ ) );
        }
    }
    void splitEpisodes()
    {
        Fixture F;
        QImage Image( 100, 300, QImage::Format_RGB32 );
        Image.fill( Qt::blue );
        for( int I = 1; I <= 3; ++I )
            QVERIFY( Image.save( F.File( QString::number( I ) + ".png" ) ) );
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.volumeCount_, 1 );
        auto Volume = F.list_.works_.first().volumes_.first();
        QCOMPARE( Volume.kind_, Kind::Webtoon );
        QVERIFY( !Volume.episodic_ );
        QVERIFY( QFile::rename( F.File( "2.png" ), F.File( "2화.png" ) ) );
        QCOMPARE( F.ScanAll(), "" );
        QVERIFY( F.list_.works_.first().volumes_.first().episodic_ );
    }
    void watchPolicy()
    {
        QCOMPARE( Monitoring( true, true, false ), WatchMode::Indexed );
        QCOMPARE( Monitoring( false, true, false ), WatchMode::Fixed );
        QCOMPARE( Monitoring( false, true, true ), WatchMode::Periodic );
        QCOMPARE( Monitoring( false, false, false ), WatchMode::Periodic );
    }
    void coverBudget()
    {
        Fixture F;
        auto Dir = F.paths_.coverDirectory_;
        QVERIFY( QDir().mkpath( Dir ) );
        auto File = [&]( char Name ) { return QDir( Dir ).filePath( "v1-" + QString( 64, QChar( Name ) ) + ".png" ); };
        auto Recent = File( 'a' ), Old = File( 'b' );
        QVERIFY( sample::Write( Recent, "recent" ) && sample::Write( Old, "old" ) );
        QFile Stamp( Old );
        QVERIFY( Stamp.open( QIODevice::ReadWrite ) );
        QVERIFY(
            Stamp.setFileTime( QDateTime::currentDateTimeUtc().addDays( -1 ), QFileDevice::FileModificationTime ) );
        Stamp.close();
        auto Other = QDir( Dir ).filePath( "other.png" );
        QVERIFY( sample::Write( Other, "untouched" ) );
        TrimCache( Dir, 6 );
        QVERIFY( !QFile::exists( Old ) );
        QVERIFY( QFile::exists( Recent ) && QFile::exists( Other ) );
        QCOMPARE( Cache( Dir, false, {} ), 6 );
        Source Book;
        Book.volume_.coverKey_ = "cached";
        Book.volume_.availability_ = Availability::Offline;
        const auto Path = QDir( Dir ).filePath( "v1-" + Hash( "cached:32x32" ) + ".png" );
        QImage Image( 32, 32, QImage::Format_RGB32 );
        Image.fill( Qt::green );
        QVERIFY( Image.save( Path ) );
        QFile Hit( Path );
        QVERIFY( Hit.open( QIODevice::ReadWrite ) );
        QVERIFY( Hit.setFileTime( QDateTime::currentDateTimeUtc().addDays( -2 ), QFileDevice::FileModificationTime ) );
        Hit.close();
        QVERIFY( !Render( Dir, Book, { 32, 32 }, {} ).isNull() );
        QVERIFY( QFileInfo( Path ).lastModified() > QDateTime::currentDateTimeUtc().addDays( -1 ) );
        TrimCache( Dir, QFileInfo( Path ).size() );
        QVERIFY( QFile::exists( Path ) && !QFile::exists( Recent ) );
    }
    void fileId_data()
    {
        QTest::addColumn<QString>( "Root" );
        QTest::newRow( "NTFS" ) << QDir::tempPath();
        QTest::newRow( "ReFS" ) << QString( "D:/" );
    }
    void fileId()
    {
        QFETCH( QString, Root );
        QStorageInfo Drive( Root );
        const bool Refs = Root == "D:/";
        if( Refs && Drive.fileSystemType().toLower() != "refs" )
            QSKIP( "D: is not ReFS" );
        QTemporaryDir Books( QDir( Root ).filePath( "hc-books-id-XXXXXX" ) );
        if( Refs && !Books.isValid() )
            QSKIP( "D: temporary folder unavailable" );
        QVERIFY( Books.isValid() );
        Fixture F;
        F.folder_.path_ = Books.path();
        auto First = F.File( "one.epub" ), Next = F.File( "two.epub" );
        QVERIFY( sample::Write( First, sample::Epub( sample::Books().at( 2 ) ) ) );
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
        auto DbConn = Db::Open( F.DbPath(), {}, nullptr );
        QVERIFY( DbConn );
        auto FileId = [&]( const QString& P ) {
            return One( *DbConn, "SELECT fileKey FROM volumes WHERE pathKey=?", { Key( P ) } ).toString();
        };
        const auto Identity = FileId( First );
        QVERIFY( QRegularExpression( "^f2:[0-9a-f]{16}:[0-9a-f]{32}$" ).match( Identity ).hasMatch() );
        QCOMPARE( F.Do( FindVolume{ {}, First } ), "" );
        auto Volume = F.found_.currentVolumeId_;
        auto HashBefore = One( *DbConn, "SELECT fingerprint FROM volumes WHERE id=?", { Volume } );
        QVERIFY( QFile::rename( First, Next ) );
        // 지문으로는 연결할 수 없도록 이름 변경 뒤 같은 파일의 내용도 바꾼다.
        QVERIFY(
            sample::Write( Next, sample::Epub( sample::Books().at( 2 ), "<meta name=\"changed\" content=\"1\"/>" ) ) );
        QCOMPARE( F.ScanAll(), "" );
        QCOMPARE( F.list_.volumeCount_, 1 );
        QCOMPARE( FileId( Next ), Identity );
        QCOMPARE( F.list_.works_.first().currentVolumeId_, Volume );
        QVERIFY( One( *DbConn, "SELECT fingerprint FROM volumes WHERE id=?", { Volume } ) != HashBefore );
        qInfo() << Drive.fileSystemType() << "128-bit f2 identity and volume preserved across rename";
        if( !Refs )
        {
            auto Link = QDir::toNativeSeparators( First ).toStdWString();
            auto Existing = QDir::toNativeSeparators( Next ).toStdWString();
            QVERIFY( CreateHardLinkW( Link.c_str(), Existing.c_str(), nullptr ) );
            QCOMPARE( F.ScanAll(), "" );
            QCOMPARE( F.list_.volumeCount_, 2 );
            QCOMPARE( FileId( First ), Identity );
            auto LinkId = One( *DbConn, "SELECT id FROM volumes WHERE pathKey=?", { Key( First ) } ).toString();
            QVERIFY( !LinkId.isEmpty() && LinkId != Volume );
            QCOMPARE( F.ScanAll(), "" );
            QCOMPARE( F.list_.volumeCount_, 2 );
            QCOMPARE( One( *DbConn, "SELECT id FROM volumes WHERE pathKey=?", { Key( Next ) } ).toString(), Volume );
        }
        F.library_.reset();
        QVERIFY( Books.remove() );
    }
    void localJunction()
    {
        Fixture F;
        const auto Real = F.root_.filePath( "real" ), Link = F.root_.filePath( "linked" );
        QVERIFY( QDir().mkpath( Real ) );
        QVERIFY( MakeJunction( QDir::toNativeSeparators( Link ).toStdWString(),
                               QDir::toNativeSeparators( Real ).toStdWString() ) );
        F.paths_.configDirectory_ = Link + "/settings";
        F.paths_.coverDirectory_ = Link + "/cache/covers";
        F.Restart();
        QVERIFY( Pictures( F.File( "work" ), "local", "1" ) );
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.volumeCount_, 1 );
        auto Work = F.list_.works_.first();
        QCOMPARE( F.Do( Change{ Rate{ Work.id_, 5 } } ), "" );
        QCOMPARE( F.Do( Cover{ Work.volumes_.first().coverKey_, { 64, 64 } } ), "" );
        QVERIFY( QFile::exists( Real + "/settings/meta/library.db" ) );
        QCOMPARE( QDir( Real + "/cache/covers" ).entryList( { "v1-*.png" }, QDir::Files ).size(), 1 );
        F.Restart();
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.Do( FindVolume{ Work.currentVolumeId_ } ), "" );
        QCOMPARE( F.found_.rating_, 5 );
        F.library_.reset();
        auto Side = QDir::toNativeSeparators( F.DbPath() + "-wal" ).toStdWString();
        QVERIFY( MakeJunction( Side, QDir::toNativeSeparators( F.root_.filePath( "config" ) ).toStdWString() ) );
        F.Restart();
        QCOMPARE( F.Open(), "library-reparse" );
        QVERIFY( RemoveDirectoryW( Side.c_str() ) );
        QVERIFY( RemoveDirectoryW( QDir::toNativeSeparators( Link ).toStdWString().c_str() ) );
    }
    void offlineReturn()
    {
        Fixture F;
        auto Options = std::make_shared<Hooks>();
        auto Probes = std::make_shared<std::atomic_int>(), Opens = std::make_shared<std::atomic_int>();
        auto Clock = std::make_shared<std::atomic<qint64>>( Now() );
        Options->openFolder_ = [Opens]( const QString& ) {
            ++*Opens;
            return 0UL;
        };
        Options->probe_ = [Probes] { ++*Probes; };
        Options->clock_ = [Clock] { return Clock->load(); };
        F.hooks_ = Options;
        F.folder_.automatic_ = true;
        F.Restart();
        QVERIFY( Pictures( F.File( "1" ), "watch", "1" ) );
        *Clock = Now() + 1000;
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ >= 1, 5000 );
        auto Away = F.root_.filePath( "away" );
        QVERIFY( QDir().rename( F.folder_.path_, Away ) );
        QCOMPARE( F.Do( Scan{ F.folder_ } ), "folder-offline" );
        const auto Initial = Opens->load();
        *Clock = Now() + 29000;
        QTest::qWait( 650 );
        QCOMPARE( Probes->load(), 0 );
        *Clock = Now() + 31000;
        QTRY_COMPARE_WITH_TIMEOUT( Probes->load(), 1, 3000 );
        QCOMPARE( Opens->load(), Initial );
        *Clock += 31000;
        QTRY_COMPARE_WITH_TIMEOUT( Probes->load(), 2, 3000 );
        QCOMPARE( Opens->load(), Initial );
        QVERIFY( QDir().rename( Away, F.folder_.path_ ) );
        const auto Before = F.automatic_;
        *Clock += 31000;
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > Before, 5000 );
        QCOMPARE( Probes->load(), 3 );
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.works_.first().volumes_.first().availability_, Availability::Ready );
        QVERIFY( Opens->load() > Initial );
    }
    void shelfDeltas()
    {
        Fixture F;
        for( int I = 1; I <= 4; ++I )
            QVERIFY( Pictures( F.File( QString::number( I ) ), "work" + QString::number( I ), "1" ) );
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
        QCOMPARE( F.Do( Query{} ), "" );
        auto Works = F.list_.works_;
        QCOMPARE( Works.size(), 4 );
        auto A = Works.at( 0 ).id_, B = Works.at( 1 ).id_, C = Works.at( 2 ).id_, D = Works.at( 3 ).id_;
        QCOMPARE( F.Do( Change{ Shelf{ "", "shelf", false, {}, { A, B } } } ), "" );
        QCOMPARE( F.Do( Change{ Shelf{ "", "smart", true, {}, {} } } ), "" );
        QCOMPARE( F.Do( Query{} ), "" );
        auto Id = F.list_.shelves_.first().id_, Smart = F.list_.shelves_.last().id_;
        Fixture Other;
        Other.paths_ = F.paths_;
        Other.folder_ = F.folder_;
        Other.Restart();
        QCOMPARE( Other.Open(), "" );
        F.changes_.clear();
        QCOMPARE( Other.Do( Change{ ShelfItems{ Id, { C, C }, {} } } ), "" );
        QTRY_COMPARE_WITH_TIMEOUT( F.changes_.size(), 1, 3000 );
        QCOMPARE( F.Do( Change{ ShelfItems{ Id, { A, D, D, B }, {} } } ), "" );
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.shelves_.first().workIds_, QStringList( { A, B, C, D } ) );
        QCOMPARE( F.Do( Change{ ShelfItems{ Id, {}, { B } } } ), "" );
        QCOMPARE( F.Do( Change{ ShelfItems{ Id, { B }, {} } } ), "" );
        QCOMPARE( F.Do( Change{ ShelfItems{ Smart, { D }, {} } } ), "shelf-smart" );
        QCOMPARE( F.Do( Change{ ShelfItems{ Id, { "unknown" }, { A } } } ), "work-not-found" );
        QCOMPARE( F.Do( Change{ ShelfItems{ Id, {}, { "unknown" } } } ), "work-not-found" );
        QCOMPARE( F.Do( Change{ ShelfItems{ "unknown", { A }, {} } } ), "shelf-not-found" );
        QCOMPARE( Other.Do( Query{} ), "" );
        QCOMPARE( Other.list_.shelves_.first().workIds_, QStringList( { A, C, D, B } ) );
    }
    void readingUndo()
    {
        Fixture F;
        for( int I = 1; I <= 3; ++I )
            QVERIFY( Pictures( F.File( QString::number( I ) ), "series", QString::number( I ) ) );
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
        QCOMPARE( F.Do( Query{} ), "" );
        auto W = F.list_.works_.first();
        QCOMPARE( W.volumes_.size(), 3 );
        auto Revision = F.list_.revision_;
        SetReadings Before, After;
        for( const auto& V : W.volumes_ )
        {
            Reading R;
            R.state_ = ReadState::Reading;
            R.lastReadMs_ = 100;
            R.position_.page_ = 1;
            R.position_.pageCount_ = 3;
            Before.items_ << SetReading{ V.id_, R };
            R.state_ = ReadState::Done;
            R.position_.page_ = 2;
            R.lastReadMs_ = 200;
            After.items_ << SetReading{ V.id_, R };
        }
        F.changes_.clear();
        QCOMPARE( F.Do( Change{ Before } ), "" );
        QCOMPARE( F.Do( Change{ After } ), "" );
        QCOMPARE( F.Do( Change{ Before } ), "" );
        QCOMPARE( F.changes_.size(), 3 );
        for( const auto& Targets : F.changes_ )
            QCOMPARE( Targets, QStringList{ W.id_ } );
        auto Invalid = After;
        Invalid.items_.last().volumeId_ = "missing";
        QCOMPARE( F.Do( Change{ Invalid } ), "volume-not-found" );
        QCOMPARE( F.changes_.size(), 3 );
        QCOMPARE( F.Do( Query{} ), "" );
        QCOMPARE( F.list_.revision_, Revision + 3 );
        for( const auto& V : F.list_.works_.front().volumes_ )
        {
            QCOMPARE( V.reading_.lastReadMs_, 100 );
            QCOMPARE( V.reading_.state_, ReadState::Reading );
            QCOMPARE( V.reading_.position_.page_, 1 );
        }
        F.paths_.privateReading_ = true;
        F.Restart();
        QCOMPARE( F.Open(), "" );
        QCOMPARE( F.Do( Change{ After } ), "private-reading" );
    }
    void tenThousand()
    {
        Fixture F;
        const bool MeasureIdle = qEnvironmentVariableIsSet( "HC_BOOK_MEASURE_IDLE" );
        struct Metrics
        {
            std::atomic_bool enabled_ = false;
            std::atomic_int count_ = 0;
            std::atomic<qint64> total_ = 0, max_ = 0;
        };
        auto Stats = std::make_shared<Metrics>();
        if( MeasureIdle )
        {
            auto Options = std::make_shared<Hooks>();
            Options->poll_ = [Stats]( qint64 Time ) {
                if( !Stats->enabled_ )
                    return;
                ++Stats->count_;
                Stats->total_ += Time;
                if( Time > Stats->max_.load() )
                    Stats->max_ = Time;
            };
            F.hooks_ = Options;
            F.folder_.automatic_ = true;
            F.Restart();
        }
        QCOMPARE( F.Open(), "" );
        QTRY_VERIFY_WITH_TIMEOUT( F.automatic_ > 0, 5000 );
        auto D = Db::Open( F.DbPath(), {}, nullptr );
        QVERIFY( D );
        {
            Transaction Tx( *D );
            Rows WorkRow( *D, "INSERT INTO works(id,groupKey,title,rating,updatedMs) VALUES(?,?,?,?,1)" );
            Rows VolumeRow( *D, "INSERT INTO "
                                "volumes(id,workId,path,pathKey,folderKey,kind,metadataJson,addedMs,availability,"
                                "updatedMs) VALUES(?,?,?,?,?,?,?,1,1,1)" );
            QString WorkId;
            for( int I = 0; I < 10000; ++I )
            {
                Metadata M;
                M.title_ = M.series_ = "시리즈 " + QString::number( I / 3 );
                M.author_ = "작가 " + QString::number( ( I / 3 ) % 80 );
                M.publisher_ = "출판사";
                M.genres_ = { "판타지", "일상" };
                M.year_ = 2024;
                M.number_ = QString::number( I % 3 + 1 );
                if( !( I % 3 ) )
                {
                    WorkId = Id();
                    WorkRow.Bind( { WorkId, WorkId, M.title_, ( I / 3 ) % 6 } );
                    WorkRow.Next();
                }
                auto Path = F.File( QString::number( I ) + ".cbz" );
                VolumeRow.Bind(
                    { Id(), WorkId, Path, Key( Path ), Key( F.folder_.path_ ), ( I / 3 ) % 4, Json( Encode( M ) ) } );
                VolumeRow.Next();
            }
            Tx.Commit();
        }
        auto Measure = [&]( Query Q ) {
            QElapsedTimer Timer;
            Timer.start();
            auto Status = F.Do( Q );
            auto Ms = Timer.nsecsElapsed() / 1000000.;
            qInfo() << "listing" << Q.category_ << Q.filters_ << Q.text_ << F.list_.works_.size() << Ms << "ms"
                    << Status;
            return Status.isEmpty() ? Ms : 1e8;
        };
        auto First = Measure( {} );
        QCOMPARE( F.list_.volumeCount_, 10000 );
        QCOMPARE( F.list_.works_.size(), 3334 );
        auto Category = Measure( Query{ "kind:comic" } );
        auto Filter =
            Measure( Query{ "all", {}, { { "rate", { "high" } }, { "kind", { "pdf", "epub" } } }, Sort::Rating } );
        auto Search = Measure( Query{ "all", "작가 1" } );
        QVERIFY( First < 300 );
        QVERIFY( Category < 100 && Filter < 100 && Search < 100 );
        if( MeasureIdle )
        {
            // 30초 동안 시험 코드도 폴링하지 않도록 단일 타이머로 이벤트 루프를 빠져나온다.
            auto Cpu = []() {
                FILETIME Started{}, Ended{}, Kernel{}, User{};
                if( !GetProcessTimes( GetCurrentProcess(), &Started, &Ended, &Kernel, &User ) )
                    return qint64( -1 );
                auto Ticks = []( FILETIME T ) { return ( qint64( T.dwHighDateTime ) << 32 ) | T.dwLowDateTime; };
                return Ticks( Kernel ) + Ticks( User );
            };
            // 별도 연결의 시험 자료 쓰기를 다음 갱신 주기에 모두 반영한다.
            QTest::qWait( 900 );
            QEventLoop Wait;
            QElapsedTimer Wall;
            F.changes_.clear();
            QTimer::singleShot( 30000, Qt::PreciseTimer, &Wait, &QEventLoop::quit );
            auto Before = Cpu();
            QVERIFY( Before >= 0 );
            Wall.start();
            Stats->enabled_ = true;
            Wait.exec();
            Stats->enabled_ = false;
            auto Duration = Wall.elapsed(), Used = Cpu() - Before;
            auto Count = Stats->count_.load();
            QVERIFY( Count >= 55 && Count <= 65 );
            QVERIFY( F.changes_.isEmpty() );
            qInfo() << "idle window ms" << Duration << "polls" << Count << "mean us"
                    << Stats->total_.load() / 1000. / Count << "max us" << Stats->max_.load() / 1000.
                    << "process CPU ms" << Used / 10000.;
        }
    }
};

QTEST_MAIN( BookTests )
#include "tstBookTests.moc"
