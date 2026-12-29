#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "library.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
#include <functional>
#include <stop_token>
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDateTime>
#include <QDir>
#include <QSet>
#include <QUuid>

namespace hc::plugins
{
    class IArchiveBackend;
}
namespace hc::books::detail
{
    using Stop = std::stop_token;
    inline void Require( bool Ok, const QString& Error = "invalid-data" )
    {
        if( !Ok )
            throw Error;
    }
    inline void Check( Stop Token )
    {
        Require( !Token.stop_requested(), "cancelled" );
    }
    inline QString Id()
    {
        return QUuid::createUuid().toString( QUuid::Id128 );
    }
    inline QString Key( const QString& Path )
    {
        return QDir::cleanPath( QDir::fromNativeSeparators( Path ) ).toCaseFolded();
    }
    inline qint64 Now()
    {
        return QDateTime::currentMSecsSinceEpoch();
    }
    bool Remote( const QString& Path );
    bool Reparse( const QString& Path );
    bool Permitted( const Folder& Root, const QString& Path );
    bool ImageName( const QString& Path );
    QString Hash( const QByteArray& Data );

    // 시험은 로컬 임시 폴더로 지연·오류·클라우드 속성을 재현한다.
    struct Hooks
    {
        std::function<unsigned long( const QString& )> openFolder_;
        std::function<unsigned long( const QString&, unsigned long )> attributes_;
        std::function<void( const QString& )> fileId_;
        std::function<bool( const QString& )> network_;
        std::function<void()> backend_;
        std::function<void()> networkZip_;
        std::function<void( int )> archiveJob_;
        std::function<void( qint64 )> poll_;
        std::function<void()> probe_;
        std::function<qint64()> clock_;
    };
    using Hook = std::shared_ptr<const Hooks>;
    Library* CreateTestLibrary( Paths Locations, Hook Options );
    enum class WatchMode
    {
        Indexed,
        Fixed,
        Periodic
    };
    WatchMode Monitoring( bool Indexed, bool Fixed, bool Portable );
    bool FollowEntry( unsigned long Attributes, unsigned long Tag );
    struct Hint
    {
        QString path_;
        qint64 bytes_ = 0;
    };
    QList<FolderSuggestion> RankSuggestions( const QList<Hint>& Rows, Stop Token );
    QString Fingerprint( const QStringList& Files, Stop Token, qint64* Read = nullptr );

    struct Entry
    {
        Volume volume_;
        QString fileKey_, fingerprint_, stamp_, oldPath_;
        QStringList pages_;
        QString work_;
        bool unchanged_ = false, directory_ = false, deferred_ = false;
    };
    struct ScanResult
    {
        ScanStatus status_;
        QList<Entry> entries_;
        QSet<QString> absent_;
        QHash<QString, QString> missing_, epubHashes_;
        QString editedVolumeId_;
    };
    using Progress = std::function<void( ScanStatus )>;
    using Known = QHash<QString, Entry>;
    using BatchReady = std::function<void( ScanResult )>;
    ScanResult Discover( const Folder& Root, const Paths& Locations, const Known& Previous, Stop Token, Progress Notify,
                         BatchReady Commit, bool Import, const Hook& Options = {} );
    using EpubHashes = QHash<QString, QString>;
    EpubHashes History( const Paths& Locations, const QStringList& Files, Stop Token );
    QList<FolderSuggestion> Suggest( Stop Token );
    Entry Locate( const Entry& Previous, const QString& Path, const Settings& Scope, Stop Token );
    QString Group( const Volume& V );
    void InitPdf();
    using Backend = std::shared_ptr<plugins::IArchiveBackend>;
    struct ZipSample;
    bool Inspect( Entry& Item, const QStringList& Siblings, Stop Token, Backend& Reader, const Hook& Options,
                  ZipSample* Sample = nullptr );
    QImage ReadCover( const Volume& V, QSize Bound, Stop Token );
    struct Source
    {
        Volume volume_;
        QString chosen_;
    };
    QImage Render( const QString& Directory, const Source& Book, QSize Bound, Stop Token );
    void TrimCache( const QString& Directory, qint64 Budget );
    qint64 Cache( const QString& Directory, bool Clear, Stop Token );
}
