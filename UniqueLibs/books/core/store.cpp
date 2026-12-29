#include "stdafx.h"
#include "store.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QScopeGuard>
#include <QtCore/qt_windows.h>

namespace hc::books::detail
{
    namespace
    {
        constexpr auto Schema = R"sql(
CREATE TABLE IF NOT EXISTS library(singleton INTEGER PRIMARY KEY CHECK(singleton=1),revision INTEGER NOT NULL,importedMs INTEGER);
INSERT OR IGNORE INTO library VALUES(1,0,NULL);
CREATE TABLE IF NOT EXISTS works(id TEXT PRIMARY KEY,groupKey TEXT UNIQUE NOT NULL,title TEXT,author TEXT,publisher TEXT,
 year INTEGER,summary TEXT,rating INTEGER NOT NULL CHECK(rating BETWEEN 0 AND 5),updatedMs INTEGER);
CREATE TABLE IF NOT EXISTS volumes(id TEXT PRIMARY KEY,workId TEXT NOT NULL REFERENCES works,path TEXT,pathKey TEXT UNIQUE,
 folderKey TEXT,fileKey TEXT,fingerprint TEXT,kind INTEGER,number TEXT,numberSource TEXT,bytes INTEGER,modifiedMs INTEGER,
 addedMs INTEGER,seenRun TEXT,availability INTEGER,error TEXT,hidden INTEGER DEFAULT 0,metadataJson TEXT,coverKey TEXT,
 stamp TEXT,updatedMs INTEGER,verified INTEGER DEFAULT 0);
CREATE TABLE IF NOT EXISTS overrides(volumeId TEXT PRIMARY KEY REFERENCES volumes,patchJson TEXT,seriesKey TEXT,coverSource TEXT,updatedMs INTEGER,coverTrusted INTEGER DEFAULT 0);
CREATE TABLE IF NOT EXISTS genres(workId TEXT REFERENCES works,genre TEXT,PRIMARY KEY(workId,genre));
CREATE TABLE IF NOT EXISTS reading(volumeId TEXT PRIMARY KEY REFERENCES volumes,state INTEGER,page INTEGER,pageCount INTEGER,
 pageId TEXT,pageName TEXT,part INTEGER,relative REAL,locator TEXT,progress REAL,direction INTEGER,lastReadMs INTEGER,updatedMs INTEGER,opened INTEGER);
CREATE TABLE IF NOT EXISTS shelves(id TEXT PRIMARY KEY,name TEXT,smart INTEGER,queryJson TEXT,ordinal INTEGER,updatedMs INTEGER);
CREATE TABLE IF NOT EXISTS shelf_items(shelfId TEXT REFERENCES shelves ON DELETE CASCADE,workId TEXT REFERENCES works,
 ordinal INTEGER,PRIMARY KEY(shelfId,workId));
CREATE TABLE IF NOT EXISTS scans(folderKey TEXT PRIMARY KEY,runId TEXT,completedMs INTEGER,error TEXT);
CREATE TABLE IF NOT EXISTS legacy(source TEXT,sourceKey TEXT,revision TEXT,volumeId TEXT,importedMs INTEGER,PRIMARY KEY(source,sourceKey,revision));
CREATE INDEX IF NOT EXISTS byWork ON volumes(workId);
CREATE INDEX IF NOT EXISTS byRun ON volumes(folderKey,seenRun);
CREATE INDEX IF NOT EXISTS byFile ON volumes(fileKey);
CREATE INDEX IF NOT EXISTS byHash ON volumes(fingerprint);
CREATE INDEX IF NOT EXISTS byCover ON volumes(coverKey);
CREATE INDEX IF NOT EXISTS recent ON reading(lastReadMs);
CREATE INDEX IF NOT EXISTS byGenre ON genres(genre,workId);
CREATE INDEX IF NOT EXISTS byShelfWork ON shelf_items(workId);
PRAGMA application_id=0x4843424B;
PRAGMA user_version=1;
)sql";
        const QStringList Suffixes = { "", "-wal", "-wal2", "-shm", "-journal" };

        void Execute( Db& D, const QString& Sql )
        {
            Require( D.Exec( Sql ), "library-sql" );
        }
        HANDLE Guard( const QString& Path, bool Exclusive )
        {
            const auto Name = QDir::toNativeSeparators( Path + ".guard" );
            auto H =
                CreateFileW( reinterpret_cast<LPCWSTR>( Name.utf16() ), GENERIC_READ, Exclusive ? 0 : FILE_SHARE_READ,
                             nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr );
            Require( H != INVALID_HANDLE_VALUE, "library-busy" );
            return H;
        }
        bool Healthy( Db& D )
        {
            try
            {
                Require( One( D, "PRAGMA user_version" ).toInt() <= 1, "library-newer-version" );
                const auto App = One( D, "PRAGMA application_id" ).toInt();
                Require( App == 0x4843424b ||
                             ( App == 0 && One( D, "SELECT count(*) FROM sqlite_schema" ).toInt() == 0 &&
                               One( D, "PRAGMA user_version" ).toInt() == 0 ),
                         "library-other-format" );
                return One( D, "PRAGMA quick_check(1)" ).toString() == "ok";
            }
            catch( const QString& E )
            {
                // 잠금·설치·권한 오류에는 복구를 시도하지 않는다.
                const int Code = D.ErrorCode() & 255;
                if( E != "library-sql" || ( Code != 11 && Code != 26 ) )
                    throw;
                sqlite::Statement Probe( D, "PRAGMA integrity_check(1)" );
                if( !Probe.Valid() )
                {
                    Require( ( D.ErrorCode() & 255 ) == 11 || ( D.ErrorCode() & 255 ) == 26, "library-sql" );
                    return false;
                }
                const int Rc = Probe.Step() & 255;
                if( Rc == 11 || Rc == 26 )
                    return false;
                Require( Rc == 100, "library-sql" );
                return Probe.Value( 0 ).toString() == "ok";
            }
        }
        void Backup( const QString& Path )
        {
            const auto Tag = ".corrupt-" + QString::number( Now() ) + "-" + Id();
            QStringList Saved;
            for( const auto& S : Suffixes )
            {
                auto Name = Path + S;
                if( !QFileInfo::exists( Name ) )
                    continue;
                if( !QFile::rename( Name, Name + Tag ) )
                {
                    for( const auto& Old : Saved )
                        QFile::rename( Old + Tag, Old );
                    throw QString( "library-backup" );
                }
                Saved.prepend( Name );
            }
        }
    }
    Rows::Rows( Db& Connection, const QString& Sql, const Args& Values ) : statement_( Connection, Sql )
    {
        Require( statement_.Valid(), "library-sql" );
        Bind( Values );
    }
    void Rows::Bind( const Args& Values )
    {
        statement_.Reset();
        int I = 0;
        for( const auto& V : Values )
            Require( statement_.Bind( ++I, V ), "library-bind" );
    }
    bool Rows::Next()
    {
        const int Rc = statement_.Step();
        Require( Rc == 100 || Rc == 101, "library-sql" );
        return Rc == 100;
    }
    void Run( Db& D, const QString& Sql, const Args& Values )
    {
        Rows R( D, Sql, Values );
        while( R.Next() )
        {
        }
    }
    QVariant One( Db& D, const QString& Sql, const Args& Values )
    {
        Rows R( D, Sql, Values );
        return R.Next() ? R[0] : QVariant{};
    }
    Transaction::Transaction( Db& D, bool Write ) : db_( D ), write_( Write )
    {
        Execute( D, Write ? "BEGIN IMMEDIATE" : "BEGIN" );
    }
    Transaction::~Transaction()
    {
        if( active_ )
            db_.Exec( "ROLLBACK" );
    }
    quint64 Transaction::Commit( Stop Token, bool Changed )
    {
        quint64 Revision = 0;
        if( write_ && Changed )
            Revision = One( db_, "UPDATE library SET revision=revision+1 RETURNING revision" ).toULongLong();
        Check( Token );
        Execute( db_, "COMMIT" );
        active_ = false;
        return Revision;
    }
    bool Reparse( const QString& Path )
    {
        const auto Name = QDir::toNativeSeparators( Path );
        auto Attr = GetFileAttributesW( reinterpret_cast<LPCWSTR>( Name.utf16() ) );
        return Attr != INVALID_FILE_ATTRIBUTES && ( Attr & FILE_ATTRIBUTE_REPARSE_POINT );
    }
    bool Remote( const QString& Path )
    {
        const auto Clean = QDir::fromNativeSeparators( Path );
        if( Clean.startsWith( "//" ) )
            return true;
        const auto Drive = QDir::toNativeSeparators( Clean.left( 3 ) );
        return GetDriveTypeW( reinterpret_cast<LPCWSTR>( Drive.utf16() ) ) == DRIVE_REMOTE;
    }
    Store::~Store()
    {
        db_.reset();
        if( guard_ )
            CloseHandle( guard_ );
    }
    namespace
    {
        // 아직 없는 하위 폴더는 가장 가까운 기존 폴더를 연 뒤 붙인다.
        // 정션을 따라간 최종 경로로 검사하고 이후 DB·표지도 같은 위치에서 연다.
        QString LocalDirectory( const QString& Path )
        {
            Require( !Path.isEmpty() && QDir::isAbsolutePath( Path ) && !Path.contains( QChar::Null ) &&
                         !Remote( Path ),
                     "library-path" );
            auto Parent = QDir::cleanPath( QDir::fromNativeSeparators( Path ) );
            QStringList Tail;
            for( ;; )
            {
                auto Native = QDir::toNativeSeparators( Parent );
                auto H = CreateFileW( reinterpret_cast<LPCWSTR>( Native.utf16() ), 0,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_BACKUP_SEMANTICS, nullptr );
                if( H != INVALID_HANDLE_VALUE )
                {
                    auto Close = qScopeGuard( [&] { CloseHandle( H ); } );
                    std::wstring Buffer( 32768, L'\0' );
                    auto Length = GetFinalPathNameByHandleW( H, Buffer.data(), DWORD( Buffer.size() ),
                                                             FILE_NAME_NORMALIZED | VOLUME_NAME_DOS );
                    Require( Length && Length < Buffer.size(), "library-path" );
                    auto Target = QDir::fromNativeSeparators( QString::fromWCharArray( Buffer.data(), int( Length ) ) );
                    if( Target.startsWith( "//?/" ) )
                        Target.remove( 0, 4 );
                    Require( Target.size() >= 3 && Target.at( 1 ) == ':' && Target.at( 2 ) == '/' && !Remote( Target ),
                             "library-path" );
                    return Tail.isEmpty() ? Target : QDir( Target ).filePath( Tail.join( '/' ) );
                }
                const auto Error = GetLastError();
                Require( ( Error == ERROR_PATH_NOT_FOUND || Error == ERROR_FILE_NOT_FOUND ) && !Reparse( Parent ),
                         "library-path" );
                QFileInfo Info( Parent );
                auto Next = Info.absolutePath();
                Require( Next != Parent, "library-path" );
                Tail.prepend( Info.fileName() );
                Parent = Next;
            }
        }
    }
    void Store::Open()
    {
        if( db_ )
            return;
        paths_.configDirectory_ = LocalDirectory( paths_.configDirectory_ );
        paths_.coverDirectory_ = LocalDirectory( paths_.coverDirectory_ );
        const auto Dir = LocalDirectory( QDir( paths_.configDirectory_ ).filePath( "meta" ) );
        const auto Path = QDir( Dir ).filePath( "library.db" );
        Require( QDir().mkpath( Dir ) && !Reparse( Path + ".guard" ), "library-path" );
        for( const auto& S : Suffixes )
            Require( !Reparse( Path + S ), "library-reparse" );
        auto Lock = Guard( Path, false );
        auto Close = qScopeGuard( [&] {
            if( Lock )
                CloseHandle( Lock );
        } );
        auto Connect = [&] {
            auto D = Db::Open( Path, { .create_ = true }, nullptr );
            Require( bool( D ), "library-open" );
            Execute( *D, "PRAGMA trusted_schema=OFF; PRAGMA foreign_keys=ON" );
            return D;
        };
        auto D = Connect();
        if( !Healthy( *D ) )
        {
            D.reset();
            CloseHandle( std::exchange( Lock, nullptr ) );
            Lock = Guard( Path, true );
            // 잠금을 바꿀 때 다른 프로세스가 먼저 복구했을 수도 있다.
            D = Connect();
            if( !Healthy( *D ) )
            {
                D.reset();
                Backup( Path );
                D = Connect();
            }
            D.reset();
            CloseHandle( std::exchange( Lock, nullptr ) );
            Lock = Guard( Path, false );
            D = Connect();
            Require( Healthy( *D ), "library-corrupt" );
        }
        Require( One( *D, "PRAGMA journal_mode=WAL" ).toString() == "wal", "library-wal" );
        if( One( *D, "PRAGMA user_version" ).toInt() == 0 )
        {
            Transaction Init( *D, true );
            Require( One( *D, "PRAGMA user_version" ).toInt() <= 1, "library-newer-version" );
            Execute( *D, Schema );
            Init.Commit();
        }
        Require( One( *D, "SELECT revision FROM library WHERE singleton=1" ).isValid(), "library-schema" );
        guard_ = std::exchange( Lock, nullptr );
        db_ = std::move( D );
    }
    quint64 Store::Revision() const
    {
        return One( *db_, "SELECT revision FROM library" ).toULongLong();
    }
    Catalog& Store::Snapshot( Stop Token )
    {
        if( catalog_.revision_ != Revision() || catalog_.expires_ <= Now() )
        {
            Catalog Next;
            Next.Load( *db_, settings_, paths_.privateReading_, Token );
            catalog_ = std::move( Next );
        }
        return catalog_;
    }
    Known Store::Previous() const
    {
        Known Out;
        Rows R( *db_,
                "SELECT pathKey,id,path,fileKey,fingerprint,stamp,kind,availability,verified,folderKey,workId FROM "
                "volumes WHERE pathKey IS NOT NULL AND verified=1" );
        while( R.Next() )
        {
            Entry E;
            E.volume_.id_ = R.Text( 1 );
            E.volume_.path_ = R.Text( 2 );
            E.fileKey_ = R.Text( 3 );
            E.fingerprint_ = R.Text( 4 );
            E.work_ = R.Text( 10 );
            E.volume_.availability_ = Availability( R.Int( 7 ) );
            if( E.volume_.availability_ != Availability::Busy && E.volume_.availability_ != Availability::Offline &&
                E.volume_.availability_ != Availability::Missing )
                E.stamp_ = R.Text( 5 );
            E.volume_.kind_ = Kind( R.Int( 6 ) );
            E.volume_.folder_ = R.Text( 9 );
            Out.insert( R.Text( 0 ), E );
        }
        return Out;
    }
    Source Store::CoverSource( const QString& KeyValue ) const
    {
        Require( !KeyValue.isEmpty(), "cover-key" );
        Rows R( *db_,
                "SELECT path,kind,CASE WHEN coverTrusted=1 THEN coverSource END,folderKey,availability FROM volumes v "
                "LEFT JOIN overrides o ON "
                "o.volumeId=v.id "
                "WHERE v.coverKey=? AND verified=1 AND hidden=0",
                { KeyValue } );
        Require( R.Next(), "cover-unknown" );
        Source S;
        S.volume_.coverKey_ = KeyValue;
        S.volume_.path_ = R.Text( 0 );
        S.volume_.kind_ = Kind( R.Int( 1 ) );
        S.volume_.availability_ = Availability( R.Int( 4 ) );
        S.chosen_ = R.Text( 2 );
        for( const auto& Root : settings_.folders_ )
            if( Key( Root.path_ ) == R.Text( 3 ) && Permitted( Root, S.volume_.path_ ) )
                return S;
        throw QString( "cover-inactive" );
    }
}
