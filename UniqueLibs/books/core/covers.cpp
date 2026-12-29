#include "stdafx.h"
#include "media.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/comic/comicPages.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QImageReader>
#include <QRegularExpression>
#include <QSaveFile>
#include <QMutex>
#include <QtCore/qt_windows.h>

namespace hc::books::detail
{
    namespace
    {
        // 새로 만든 표지를 셀 때마다 폴더 전체를 읽지 않는다. 다른 프로세스의 쓰기도 주기적으로 반영한다.
        struct Usage
        {
            qint64 bytes_ = 0, measured_ = 0;
        };
        QMutex CacheLock;
        QHash<QString, Usage> UsageByFolder;
        constexpr qint64 BudgetBytes = 1LL << 30;
        bool Managed( const QFileInfo& Item )
        {
            static const QRegularExpression Pattern( "^v1-[0-9a-f]{64}\\.png$" );
            return Pattern.match( Item.fileName() ).hasMatch() && !Reparse( Item.filePath() );
        }
        void Prune( const QString& Directory, qint64 Budget, qint64 Added )
        {
            QMutexLocker Guard( &CacheLock );
            auto& Current = UsageByFolder[Directory];
            Current.bytes_ += Added;
            if( Budget == BudgetBytes && Current.bytes_ <= Budget && Now() - Current.measured_ < 60000 )
                return;
            Require( !Reparse( Directory ), "cover-directory" );
            auto Files =
                QDir( Directory )
                    .entryInfoList( { "v1-*.png" }, QDir::Files | QDir::NoSymLinks, QDir::Time | QDir::Reversed );
            Files.removeIf( []( const auto& Item ) { return !Managed( Item ); } );
            Current = { 0, Now() };
            for( const auto& Item : Files )
                Current.bytes_ += Item.size();
            for( const auto& Item : Files )
            {
                if( Current.bytes_ <= Budget )
                    break;
                if( QFile::remove( Item.filePath() ) )
                    Current.bytes_ -= Item.size();
            }
        }
    }
    void TrimCache( const QString& Directory, qint64 Budget )
    {
        Prune( Directory, Budget, 0 );
    }
    qint64 Cache( const QString& Directory, bool Clear, Stop Token )
    {
        Require( !Reparse( Directory ), "cover-directory" );
        qint64 Total = 0;
        QMutexLocker Guard( &CacheLock );
        for( const auto& Item : QDir( Directory ).entryInfoList( { "v1-*.png" }, QDir::Files | QDir::NoSymLinks ) )
        {
            Check( Token );
            if( !Managed( Item ) )
                continue;
            Total += Item.size();
            if( Clear )
                Require( QFile::remove( Item.filePath() ), "cache-remove" );
        }
        UsageByFolder[Directory] = { Clear ? 0 : Total, Now() };
        return Total;
    }
    QImage Render( const QString& Directory, const Source& Book, QSize Bound, Stop Token )
    {
        Check( Token );
        Require( !Bound.isEmpty() && Bound.width() <= 4096 && Bound.height() <= 4096, "cover-size" );
        Require( !Reparse( Directory ) && QDir().mkpath( Directory ), "cover-directory" );
        const auto Digest = Hash( ( Book.volume_.coverKey_ + ":" + QString::number( Bound.width() ) + "x" +
                                    QString::number( Bound.height() ) )
                                      .toUtf8() );
        const auto Path = QDir( Directory ).filePath( "v1-" + Digest + ".png" );
        Require( !Reparse( Path ), "cover-path" );
        if( QFileInfo::exists( Path ) )
        {
            QImageReader Reader( Path, "png" );
            if( Reader.size().boundedTo( Bound ) == Reader.size() )
                if( auto Image = Reader.read(); !Image.isNull() )
                {
                    QFile Hit( Path );
                    if( Hit.open( QIODevice::ReadWrite ) )
                        Hit.setFileTime( QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime );
                    Hit.close();
                    Prune( Directory, BudgetBytes, 0 );
                    return Image;
                }
        }
        Check( Token );
        QImage Image;
        if( !Book.chosen_.isEmpty() )
        {
            QFile Chosen( Book.chosen_ );
            if( Chosen.open( QIODevice::ReadOnly ) && Chosen.size() <= comic::MaxPageBytes )
                Image = comic::DecodePage( Chosen.read( comic::MaxPageBytes ), Bound );
        }
        if( Image.isNull() )
        {
            Require( Book.volume_.availability_ != Availability::Offline, "folder-offline" );
            Require( Book.volume_.availability_ != Availability::Pending, "cloud-placeholder" );
            if( Reparse( Book.volume_.path_ ) )
            {
                WIN32_FIND_DATAW Data{};
                auto Name = QDir::toNativeSeparators( Book.volume_.path_ );
                auto Handle = FindFirstFileW( reinterpret_cast<LPCWSTR>( Name.utf16() ), &Data );
                Require( Handle != INVALID_HANDLE_VALUE, "cover-path" );
                FindClose( Handle );
                Require( FollowEntry( Data.dwFileAttributes, Data.dwReserved0 ), "cover-path" );
                Require( !( Data.dwFileAttributes & ( FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS ) ),
                         "cloud-placeholder" );
            }
            Image = ReadCover( Book.volume_, Bound, Token );
        }
        Require( !Image.isNull(), "cover-missing" );
        Check( Token );
        QSaveFile File( Path );
        Require( File.open( QIODevice::WriteOnly ) && Image.save( &File, "PNG" ), "cover-write" );
        Check( Token );
        auto Added = File.size();
        Require( File.commit(), "cover-write" );
        Prune( Directory, BudgetBytes, Added );
        return Image;
    }
}
