#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "media.hpp"
#include "UniqueLibs/document/sqlite/sqliteConnection.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDateTime>

namespace hc::books::detail
{
    using Db = sqlite::Connection;
    using Args = QList<QVariant>;
    class Rows
    {
      public:
        Rows( Db& Connection, const QString& Sql, const Args& Values = {} );
        void Bind( const Args& Values );
        bool Next();
        QVariant operator[]( int Index ) const { return statement_.Value( Index ); }
        QString Text( int Index ) const { return statement_.Value( Index ).toString(); }
        int Int( int Index ) const { return statement_.Value( Index ).toInt(); }
        qint64 Long( int Index ) const { return statement_.Value( Index ).toLongLong(); }
        int Columns() const { return statement_.ColumnCount(); }
        QString Column( int I ) const { return statement_.ColumnName( I ); }

      private:
        sqlite::Statement statement_;
    };
    void Run( Db& D, const QString& Sql, const Args& Values = {} );
    QVariant One( Db& D, const QString& Sql, const Args& Values = {} );
    class Transaction
    {
      public:
        explicit Transaction( Db& D, bool Write = true );
        ~Transaction();
        quint64 Commit( Stop Token = {}, bool Changed = true );

      private:
        Db& db_;
        bool write_, active_ = true;
    };

    inline QString Json( const QJsonObject& Value )
    {
        return QString::fromUtf8( QJsonDocument( Value ).toJson( QJsonDocument::Compact ) );
    }
    inline QJsonObject Object( const QString& Value )
    {
        return QJsonDocument::fromJson( Value.toUtf8() ).object();
    }
    QJsonObject Encode( const Metadata& M );
    Metadata Decode( QJsonObject M, const QJsonObject& Patch = {} );
    QJsonObject Encode( const Query& Q );
    Query DecodeQuery( const QJsonObject& O );
    void SaveReading( Db& D, const SetReading& Value, qint64 Updated, bool Restore = false );
    void History( Db& D, const Paths& Locations, const EpubHashes& Hashes, Stop Token );
    void Transfer( Db& D, const QString& File, bool Import, Stop Token );
    void Apply( Db& D, const Change& Value, Stop Token );
    void Merge( Db& D, ScanResult& Batch, Stop Token, bool Explicit = false );
    struct Catalog
    {
        QList<Work> works_;
        QList<Shelf> shelves_;
        QHash<QString, int> ids_, paths_;
        quint64 revision_ = 0;
        qint64 expires_ = 0;
        void Load( Db& D, const Settings& Scope, bool Private, Stop Token );
        Listing List( const Query& Q, Stop Token ) const;
        Work Find( const FindVolume& Find ) const;
    };
    class Store
    {
      public:
        explicit Store( Paths Locations ) : paths_( std::move( Locations ) ) {}
        ~Store();
        void Open();
        quint64 Revision() const;
        Known Previous() const;
        Source CoverSource( const QString& Key ) const;
        Catalog& Snapshot( Stop Token );
        Paths paths_;
        Settings settings_;
        std::unique_ptr<Db> db_;
        Catalog catalog_;

      private:
        void* guard_ = nullptr;
    };
}
