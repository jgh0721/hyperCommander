#include "stdafx.h"
#include "loudnessStore.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/document/sqlite/sqliteRuntime.hpp"

/// 공통 라이브러리
#include "commonLibs/Qt/sha256.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDateTime>
#include <QDir>
#include <QLockFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QUuid>
#include <cmath>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::audio
{
    namespace
    {
        constexpr int Revision = 2;

        QByteArray key( const QString& Path, qint64 BeginMs, qint64 EndMs )
        {
            const auto Normal = QDir::cleanPath( QDir::fromNativeSeparators( Path ) ).toLower().toUtf8();
            return crypto::Sha256::Hash( Normal + '\0' + QByteArray::number( BeginMs ) + ':' + QByteArray::number( EndMs ) );
        }

        // Qt SQL 연결은 만든 스레드에서만 쓴다. 객체를 공유해도 호출마다 연결과 수명이 독립적이다.
        class Connection
        {
        public:
            explicit Connection( const QString& Path )
            {
                if( !sqlite::Runtime::Load() ) return;
                db_ = QSqlDatabase::addDatabase( "QSQLITE", name_ );
                db_.setDatabaseName( Path );
                // 호출은 모두 작업 스레드에서 한다. 짧게 끊으면 컴퓨터가 바쁠 때 잰 값을 잃고 다음에 다시 잰다.
                db_.setConnectOptions( "QSQLITE_BUSY_TIMEOUT=1000" );
            }
            ~Connection()
            {
                if( db_.connectionName().isEmpty() ) return;
                db_ = {};
                QSqlDatabase::removeDatabase( name_ );
            }

            bool Open()
            {
                const auto Path = db_.databaseName();
                if( Path.isEmpty() || !QDir().mkpath( QFileInfo( Path ).absolutePath() ) ) return false;
                if( initialize() ) return true;
                db_.close();
                if( !corrupt_ ) return false;

                // 동시에 복구에 들어온 다른 HC가 이미 새 파일을 만들었을 수 있다.
                QLockFile Lock( Path + ".repair" );
                if( !Lock.tryLock() ) return false;
                if( initialize() ) return true;
                db_.close();
                if( !corrupt_ || !QFile::remove( Path ) ) return false;
                QFile::remove( Path + "-shm" );
                QFile::remove( Path + "-wal" );
                return initialize();
            }

            QSqlDatabase& Database() { return db_; }

        private:
            bool initialize()
            {
                corrupt_ = false;
                if( !db_.open() ) return false;
                QSqlQuery Query( db_ );
                if( Query.exec( "PRAGMA journal_mode=WAL" ) && Query.exec( "PRAGMA synchronous=NORMAL" ) &&
                    Query.exec( "CREATE TABLE IF NOT EXISTS loudness (id BLOB PRIMARY KEY, size INTEGER, modified INTEGER, "
                                "revision INTEGER, lufs REAL, estimated INTEGER, used INTEGER)" ) &&
                    Query.exec( "CREATE INDEX IF NOT EXISTS last_use ON loudness(used)" ) ) return true;
                // SQLITE_CORRUPT, SQLITE_NOTADB만 복구한다. 잠김과 일시적인 I/O 오류는 정상 기록을 보존한다.
                const int Code = Query.lastError().nativeErrorCode().toInt() & 255;
                corrupt_ = Code == 11 || Code == 26;
                return false;
            }

            const QString name_ = "audio-loudness-" + QUuid::createUuid().toString();
            QSqlDatabase db_;
            bool corrupt_ = false;
        };
    }

    QString LoudnessStore::DefaultPath()
    {
        const auto Override = qEnvironmentVariable( "HC_AUDIO_LOUDNESS_DIR" );
        const auto Directory = QDir::isAbsolutePath( Override ) ? Override :
            QStandardPaths::writableLocation( QStandardPaths::GenericDataLocation ) + "/HyperCommander/AudioLoudness";
        return QDir( Directory ).filePath( "loudness.db" );
    }

    std::optional<StoredLoudness> LoudnessStore::Find( const QString& Path, qint64 BeginMs, qint64 EndMs,
                                                       qint64 Size, qint64 ModifiedMs ) const
    {
        Connection Db( path_ );
        if( !Db.Open() ) return {};
        QSqlQuery Query( Db.Database() );
        Query.prepare( "UPDATE loudness SET used=? WHERE id=? AND size=? AND modified=? AND revision=? RETURNING lufs,estimated" );
        Query.addBindValue( QDateTime::currentMSecsSinceEpoch() );
        Query.addBindValue( key( Path, BeginMs, EndMs ) );
        Query.addBindValue( Size );
        Query.addBindValue( ModifiedMs );
        Query.addBindValue( Revision );
        if( !Query.exec() || !Query.next() || Query.isNull( 0 ) ) return {};
        const double Lufs = Query.value( 0 ).toDouble();
        if( !std::isfinite( Lufs ) ) return {};
        return StoredLoudness{ Lufs, Query.value( 1 ).toBool() };
    }

    bool LoudnessStore::Put( const QString& Path, qint64 BeginMs, qint64 EndMs, qint64 Size, qint64 ModifiedMs, StoredLoudness Value ) const
    {
        if( !std::isfinite( Value.lufs_ ) ) return false;
        Connection Db( path_ );
        if( !Db.Open() || !Db.Database().transaction() ) return false;
        QSqlQuery Query( Db.Database() );
        // 같은 파일 판본끼리만 전체 측정을 우선한다. 두 HC가 동시에 마쳐도 한 문장 안에서 판정한다.
        Query.prepare( "INSERT INTO loudness (id,size,modified,revision,lufs,estimated,used) VALUES (?,?,?,?,?,?,?) "
                       "ON CONFLICT(id) DO UPDATE SET size=excluded.size,modified=excluded.modified,revision=excluded.revision,"
                       "lufs=excluded.lufs,estimated=excluded.estimated,used=excluded.used "
                       "WHERE estimated OR NOT excluded.estimated OR size<>excluded.size OR modified<>excluded.modified OR revision<>excluded.revision" );
        Query.addBindValue( key( Path, BeginMs, EndMs ) );
        Query.addBindValue( Size );
        Query.addBindValue( ModifiedMs );
        Query.addBindValue( Revision );
        Query.addBindValue( Value.lufs_ );
        Query.addBindValue( Value.estimated_ );
        Query.addBindValue( QDateTime::currentMSecsSinceEpoch() );
        return Query.exec() &&
            Query.exec( "DELETE FROM loudness WHERE rowid IN (SELECT rowid FROM loudness ORDER BY used DESC,rowid DESC LIMIT -1 OFFSET 100000)" ) &&
            Db.Database().commit();
    }

    int LoudnessStore::Count() const
    {
        Connection Db( path_ );
        if( !Db.Open() ) return 0;
        QSqlQuery Query( Db.Database() );
        return Query.exec( "SELECT count(*) FROM loudness" ) && Query.next() ? Query.value( 0 ).toInt() : 0;
    }

    bool LoudnessStore::Clear() const
    {
        Connection Db( path_ );
        return Db.Open() && QSqlQuery( Db.Database() ).exec( "DELETE FROM loudness" );
    }
}
