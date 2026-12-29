#include "stdafx.h"
#include "store.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Edit.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFile>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QSaveFile>

namespace hc::books::detail
{
    namespace
    {
        constexpr qint64 BackupLimit = 128 * 1024 * 1024;
        const QStringList Tables = { "works",   "volumes", "overrides",   "genres",
                                     "reading", "shelves", "shelf_items", "legacy" };
        QJsonObject ReadFile( const QString& Path, qint64 Limit, bool Required = false )
        {
            QFile F( Path );
            if( !F.open( QIODevice::ReadOnly ) )
            {
                Require( !Required, "import-open" );
                return {};
            }
            auto Bytes = F.read( Limit + 1 );
            if( Bytes.size() > Limit || F.error() != QFileDevice::NoError )
            {
                Require( !Required, "import-size" );
                return {};
            }
            return QJsonDocument::fromJson( Bytes ).object();
        }
        QStringList Columns( Db& D, const QString& Table )
        {
            Rows R( D, "SELECT * FROM " + Table + " LIMIT 0" );
            QStringList Names;
            for( int I = 0; I < R.Columns(); ++I )
                if( R.Column( I ) != "seenRun" && R.Column( I ) != "verified" && R.Column( I ) != "coverTrusted" )
                    Names << R.Column( I );
            return Names;
        }
        void Export( Db& D, const QString& File, Stop Token )
        {
            QJsonObject Root{ { "version", 1 } };
            Transaction Read( D, false );
            for( const auto& Table : Tables )
            {
                QJsonArray Items;
                const auto Names = Columns( D, Table );
                Rows R( D, "SELECT " + Names.join( ',' ) + " FROM " + Table );
                while( R.Next() )
                {
                    Check( Token );
                    QJsonObject Item;
                    for( int I = 0; I < Names.size(); ++I )
                        Item.insert( Names.at( I ), QJsonValue::fromVariant( R[I] ) );
                    Items.append( Item );
                }
                Root.insert( Table, Items );
            }
            Read.Commit( Token );
            const auto Bytes = QJsonDocument( Root ).toJson( QJsonDocument::Compact );
            Require( Bytes.size() <= BackupLimit, "export-size" );
            QSaveFile Target( File );
            Require( Target.open( QIODevice::WriteOnly ) && Target.write( Bytes ) == Bytes.size(), "export-write" );
            Check( Token );
            Require( Target.commit(), "export-commit" );
        }
        void Validate( const QString& Table, const QJsonObject& Item )
        {
            static const QRegularExpression Uuid( "^[0-9a-f]{32}$" );
            auto Range = [&]( const QString& Key, qint64 Min, qint64 Max ) {
                const auto Value = Item[Key].toInteger( -500 );
                Require( Value >= Min && Value <= Max, "import-range" );
            };
            for( auto I = Item.begin(); I != Item.end(); ++I )
            {
                Require( I.value().isString() || I.value().isNull() || I.value().isDouble(), "import-type" );
                if( I.value().isString() )
                    Require( !I.value().toString().contains( QChar::Null ), "import-string" );
                if( I.key() == "id" || I.key() == "workId" || I.key() == "shelfId" || I.key() == "volumeId" )
                    Require( Uuid.match( I.value().toString() ).hasMatch(), "import-id" );
                if( I.key().endsWith( "Ms" ) || I.key() == "bytes" || I.key() == "ordinal" )
                    Range( I.key(), 0, 9007199254740991LL );
            }
            if( Table == "works" )
            {
                Range( "rating", 0, 5 );
                Range( "year", 0, 9999 );
                Require( !Item["groupKey"].toString().isEmpty() );
            }
            if( Table == "volumes" )
            {
                Range( "kind", 0, 3 );
                Range( "availability", 0, 6 );
                Range( "hidden", 0, 1 );
                auto Path = Item["path"].toString();
                Require( QDir::isAbsolutePath( Path ) &&
                             ( Item["pathKey"].isNull() || Key( Path ) == Item["pathKey"].toString() ),
                         "import-path" );
                auto Fingerprint = Item["fingerprint"].toString();
                static const QRegularExpression Sha( "^(?:s1:)?[0-9a-f]{64}$" );
                Require( Fingerprint.isEmpty() || Sha.match( Fingerprint ).hasMatch(), "import-hash" );
            }
            if( Table == "volumes" || Table == "overrides" )
            {
                const auto Field = Table == "volumes" ? "metadataJson" : "patchJson";
                const auto Doc = QJsonDocument::fromJson( Item[Field].toString().toUtf8() );
                Require( Doc.isObject() || ( Table == "overrides" && Item[Field].isNull() ), "import-metadata" );
                const auto O = Doc.object();
                if( O.contains( "direction" ) )
                    Require( unsigned( O["direction"].toInt( -1 ) ) <= 2 );
                if( O.contains( "year" ) )
                    Require( unsigned( O["year"].toInt( -1 ) ) <= 9999 );
                for( auto K : { "pages", "readable" } )
                    if( O.contains( K ) )
                        Require( O[K].toInt( -1 ) >= 0 );
            }
            if( Table == "reading" )
            {
                Range( "state", 0, 2 );
                Range( "opened", 0, 1 );
                Range( "direction", 0, 2 );
                Range( "part", 0, INT_MAX );
                Range( "pageCount", 0, INT_MAX );
                Range( "page", -1, Item["pageCount"].toInt() ? Item["pageCount"].toInt() - 1 : INT_MAX );
                auto Progress = Item["progress"].toDouble( -2 ), Relative = Item["relative"].toDouble( -2 );
                Require( ( Progress == -1 || ( Progress >= 0 && Progress <= 1 ) ) && Relative >= 0 && Relative <= 1,
                         "import-progress" );
            }
            if( Table == "shelves" )
            {
                Range( "smart", 0, 1 );
                Require( !Item["name"].toString().trimmed().isEmpty() );
                if( Item["smart"].toInt() )
                {
                    auto Q = Object( Item["queryJson"].toString() );
                    Require( Q["filters"].isObject() && unsigned( Q["sort"].toInt( -1 ) ) <= 4, "import-query" );
                }
                else
                    Require( Item["queryJson"].isNull(), "import-query" );
            }
        }
        void Import( Db& D, const QJsonObject& Root, Stop Token )
        {
            Require( Root["version"].toInt() == 1, "import-version" );
            QSet<QString> Older;
            for( const auto& Table : Tables )
            {
                Require( Root[Table].isArray(), "import-table" );
                const auto Names = Columns( D, Table );
                QStringList Updates;
                for( const auto& N : Names )
                    Updates << N + "=excluded." + N;
                auto Sql = "INSERT INTO " + Table + "(" + Names.join( ',' ) + ") VALUES(" +
                           QStringList( Names.size(), "?" ).join( ',' ) + ")";
                const bool Timestamp = Names.contains( "updatedMs" );
                if( Timestamp )
                {
                    if( Table == "volumes" )
                        Updates << "verified=0" << "seenRun=NULL";
                    // 백업의 표지 경로는 보존하되 사용자가 직접 고르기 전에는 파일을 열지 않는다.
                    if( Table == "overrides" )
                        Updates << "coverTrusted=0";
                    Sql += " ON CONFLICT(" + Names.first() + ") DO UPDATE SET " + Updates.join( ',' ) +
                           " WHERE excluded.updatedMs>" + Table + ".updatedMs";
                }
                else
                    Sql += " ON CONFLICT DO NOTHING";
                Rows Insert( D, Sql );
                QSet<QString> Seen;
                for( const auto& Value : Root[Table].toArray() )
                {
                    Check( Token );
                    const auto Item = Value.toObject();
                    Require( Item.size() == Names.size(), "import-columns" );
                    Validate( Table, Item );
                    Args Values;
                    for( const auto& N : Names )
                    {
                        Require( Item.contains( N ), "import-columns" );
                        Values.append( Item[N].isNull() ? QVariant{} : Item[N].toVariant() );
                    }
                    if( Timestamp )
                    {
                        auto KeyValue = Values.first().toString();
                        Require( !Seen.contains( KeyValue ), "import-duplicate" );
                        Seen.insert( KeyValue );
                        if( Table == "volumes" )
                        {
                            Require( !One( D, "SELECT 1 FROM volumes WHERE pathKey=? AND id<>?",
                                           { Item["pathKey"].toString(), KeyValue } )
                                          .isValid(),
                                     "import-path-conflict" );
                        }
                        if( Table == "shelves" )
                        {
                            if( One( D, "SELECT 1 FROM shelves WHERE id=? AND updatedMs>=?",
                                     { KeyValue, Item["updatedMs"].toInteger() } )
                                    .isValid() )
                                Older.insert( KeyValue );
                            else
                                Run( D, "DELETE FROM shelf_items WHERE shelfId=?", { KeyValue } );
                        }
                    }
                    if( Table == "shelf_items" )
                    {
                        if( Older.contains( Item["shelfId"].toString() ) )
                            continue;
                        Require(
                            One( D, "SELECT smart FROM shelves WHERE id=?", { Item["shelfId"].toString() } ).toInt() ==
                                0,
                            "import-smart" );
                    }
                    if( Table == "legacy" )
                        Require(
                            One( D, "SELECT 1 FROM volumes WHERE id=?", { Item["volumeId"].toString() } ).isValid(),
                            "import-legacy" );
                    Insert.Bind( Values );
                    Insert.Next();
                }
            }
            Require( !One( D, "PRAGMA foreign_key_check" ).isValid(), "import-reference" );
        }
    }
    void Transfer( Db& D, const QString& File, bool Loading, Stop Token )
    {
        Require( QDir::isAbsolutePath( File ) && !File.contains( QChar::Null ) &&
                     !Key( File ).startsWith( Key( D.Path() ) ),
                 "backup-path" );
        if( !Loading )
            Export( D, File, Token );
        else
            Import( D, ReadFile( File, BackupLimit, true ), Token );
    }
    EpubHashes History( const Paths& Locations, const QStringList& Files, Stop Token )
    {
        EpubHashes Result;
        if( Locations.privateReading_ || Files.isEmpty() )
            return Result;
        QDir Legacy( QDir( Locations.configDirectory_ ).filePath( "epub-state" ) );
        static const QRegularExpression KeyName( "^[0-9a-f]{64}\\.json$" );
        QSet<QString> Names;
        for( const auto& Name : Legacy.entryList( { "*.json" }, QDir::Files | QDir::NoSymLinks ) )
            if( KeyName.match( Name ).hasMatch() )
                Names.insert( Name.left( 64 ) );
        if( Names.isEmpty() )
            return Result;
        // 옛 EPUB 상태만 원본 전체의 키를 쓴다. DB 트랜잭션 밖의 파일 작업에서만 계산한다.
        for( const auto& Path : Files )
        {
            Check( Token );
            if( !Path.endsWith( ".epub", Qt::CaseInsensitive ) )
                continue;
            QFile F( Path );
            if( !F.open( QIODevice::ReadOnly ) )
                continue;
            QCryptographicHash H( QCryptographicHash::Sha256 );
            while( !F.atEnd() )
            {
                Check( Token );
                auto Bytes = F.read( 1024 * 1024 );
                if( Bytes.isEmpty() )
                    break;
                H.addData( Bytes );
            }
            if( F.error() != QFileDevice::NoError || !F.atEnd() )
                continue;
            auto Digest = QString::fromLatin1( H.result().toHex() );
            if( Names.contains( Digest ) )
                Result.insert( Key( Path ), Digest );
        }
        return Result;
    }
    void History( Db& D, const Paths& Locations, const EpubHashes& Hashes, Stop Token )
    {
        if( Locations.privateReading_ )
            return;
        QDir Config( Locations.configDirectory_ );
        const auto Old = ReadFile( defaults::edit::ImageReadingFile( Config.path() ), 16 * 1024 * 1024 );
        const bool HasEpub = !Hashes.isEmpty();
        if( !HasEpub && Old.isEmpty() )
            return;
        QHash<QString, QJsonObject> Entries;
        for( auto I = Old.begin(); I != Old.end(); ++I )
            Entries.insert( Key( I.key() ), I.value().toObject() );
        const auto Time = Now();
        Rows Volumes( D, "SELECT id,pathKey,kind,bytes,modifiedMs,fingerprint FROM volumes v WHERE verified=1 "
                         "AND NOT EXISTS(SELECT 1 FROM reading r WHERE r.volumeId=v.id) AND pathKey IS NOT NULL" );
        bool Imported = false;
        while( Volumes.Next() )
        {
            Check( Token );
            const auto KindValue = Kind( Volumes.Int( 2 ) );
            if( KindValue == Kind::Pdf )
                continue;
            QString From, SourceKey, Revision;
            Reading R;
            R.state_ = ReadState::Reading;
            auto& P = R.position_;
            if( KindValue == Kind::Epub )
            {
                if( !HasEpub )
                    continue;
                From = "epub-state";
                SourceKey = Hashes.value( Volumes.Text( 1 ) );
                if( SourceKey.size() != 64 )
                    continue;
                const auto O = ReadFile( Config.filePath( "epub-state/" + SourceKey + ".json" ), 256 * 1024 );
                if( O["schemaVersion"].toInt() != 1 )
                    continue;
                P.locator_ = O["locator"].toString();
                if( P.locator_.size() > 8192 || !P.locator_.startsWith( "epubcfi(" ) || !P.locator_.endsWith( ')' ) )
                    continue;
                Revision = Hash( P.locator_.toUtf8() );
            }
            else
            {
                From = "reading.json";
                SourceKey = Volumes.Text( 1 );
                const auto O = Entries.value( SourceKey );
                Revision = Volumes.Text( 3 ) + ":" + Volumes.Text( 4 );
                if( O["revision"].toString() != Revision )
                    continue;
                P.pageId_ = O["pageId"].toString();
                P.pageName_ = O["pageName"].toString();
                P.page_ = O["page"].toInt( -1 );
                P.pageCount_ = O["pageCount"].toInt();
                P.part_ = O["part"].toInt();
                P.relative_ = O["relative"].toDouble();
                R.lastReadMs_ = O["saved"].toInteger();
                if( P.page_ < -1 || P.pageCount_ < 0 || ( P.pageCount_ && P.page_ >= P.pageCount_ ) || P.part_ < 0 ||
                    P.relative_ < 0 || P.relative_ > 1 || R.lastReadMs_ < 0 )
                    continue;
            }
            if( One( D, "INSERT OR IGNORE INTO legacy VALUES(?,?,?,?,?) RETURNING source",
                     { From, SourceKey, Revision, Volumes.Text( 0 ), Time } )
                    .isValid() )
            {
                SaveReading( D, { Volumes.Text( 0 ), R }, Time );
                Imported = true;
            }
        }
        if( Imported )
            Run( D, "UPDATE library SET importedMs=?", { Time } );
    }
}
