#include "stdafx.h"
#include "servicePolicy.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
#ifdef HC_TAG_LOCAL_KEYS
#include "hyperTagKeys.hpp"
#endif
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcServicePolicy, "hc.tag.online.servicePolicy")

namespace hc::tag::online
{
    const QList<Policy>& Policies()
    {
        static const QList<Policy> All{
            {Service::MusicBrainz,"MusicBrainz","musicbrainz.org","https://musicbrainz.org/doc/About/Data_License",QT_TRANSLATE_NOOP("QObject","앨범·트랙 검색"),1000,false,HC_TAG_MUSICBRAINZ},
            {Service::AcoustID,"AcoustID","api.acoustid.org","https://acoustid.org/webservice",QT_TRANSLATE_NOOP("QObject","음향 지문 조회"),334,true,HC_TAG_ACOUSTID},
            {Service::CoverArt,"Cover Art Archive","coverartarchive.org","https://musicbrainz.org/doc/Cover_Art_Archive",QT_TRANSLATE_NOOP("QObject","앨범 표지"),1000,false,HC_TAG_COVERART},
            {Service::Discogs,"Discogs","api.discogs.com","https://support.discogs.com/hc/en-us/articles/360009334593-API-Terms-of-Use",QT_TRANSLATE_NOOP("QObject","음반 판본 · 표지"),1000,true,HC_TAG_DISCOGS},
            {Service::TMDB,"TMDB","api.themoviedb.org","https://www.themoviedb.org/api-terms-of-use",QT_TRANSLATE_NOOP("QObject","영화·TV 작품 정보"),50,true,HC_TAG_TMDB},
            {Service::TVDB,"TheTVDB","api4.thetvdb.com","https://thetvdb.com/api-information",QT_TRANSLATE_NOOP("QObject","TV 회차"),1000,true,HC_TAG_TVDB},
            {Service::KMDb,"KMDb","api.koreafilm.or.kr","https://www.kmdb.or.kr/info/api/apiDetail/6",QT_TRANSLATE_NOOP("QObject","한국 영화 정보"),1000,true,HC_TAG_KMDB},
            {Service::Plex,"Plex","plex.tv","https://www.plex.tv/about/privacy-legal/plex-terms-of-service/",QT_TRANSLATE_NOOP("QObject","클라우드 작품 정보 · 비공식 API"),1000,true,HC_TAG_PLEX},
            {Service::LRCLIB,"LRCLIB","lrclib.net","https://lrclib.net/docs",QT_TRANSLATE_NOOP("QObject","가사 조회"),300,false,HC_TAG_LRCLIB},
            {Service::KMAS,"KMAS","www.kmas.or.kr","https://www.kmas.or.kr/guide/openapi",QT_TRANSLATE_NOOP("QObject","만화규장각 만화 정보"),500,true,HC_TAG_KMAS},
            {Service::YES24,"YES24","apis.yes24.com","https://developers.yes24.com/docs",QT_TRANSLATE_NOOP("QObject","책 정보 · 출간일 · ISBN"),150,true,HC_TAG_YES24},
        };
        return All;
    }
    const Policy& Rules(Service Id) { return Policies().at(int(Id)); }

    bool AllowedImageHost(Service Id,const QUrl& Url)
    {
        if (AllowedHost(Id,Url)) return true;
        if (Id!=Service::Plex || !Url.isValid() || Url.scheme()!="https" || !Url.userInfo().isEmpty() || Url.port(443)!=443) return false;
        const auto Host=Url.host();
        return Host=="metadata-static.plex.tv" || Host=="images.plex.tv" || Host=="image.tmdb.org";
    }

    bool AllowedHost(Service Id,const QUrl& Url)
    {
        if (!Url.isValid() || Url.scheme()!="https" || !Url.userInfo().isEmpty() || Url.port(443)!=443) return false;
        const auto Host=Url.host();
        return Host==Rules(Id).host_ ||
            (Id==Service::CoverArt && (Host=="archive.org" || Host.endsWith(".archive.org"))) ||
            (Id==Service::Discogs && Host=="i.discogs.com") ||
            (Id==Service::TMDB && Host=="image.tmdb.org") ||
            (Id==Service::TVDB && Host=="artworks.thetvdb.com") ||
            (Id==Service::YES24 && Host=="image.yes24.com") ||
            (Id==Service::Plex && (Host=="metadata.provider.plex.tv" || Host=="discover.provider.plex.tv"));
    }

    QByteArray BuiltInAppKey(Service Id)
    {
#ifdef HC_ACOUSTID_APP_KEY
        if (Id==Service::AcoustID && Rules(Id).built_) return HC_ACOUSTID_APP_KEY;
#endif
#ifdef HC_TVDB_APP_KEY
        if (Id==Service::TVDB && Rules(Id).built_) return HC_TVDB_APP_KEY;
#endif
#ifdef HC_TMDB_APP_TOKEN
        if (Id==Service::TMDB && Rules(Id).built_) return HC_TMDB_APP_TOKEN;
#endif
        Q_UNUSED(Id);
        return {};
    }
    QByteArray ProductVersion() { return HC_TAG_VERSION; }
    QByteArray Agent() { return "HyperCommander/" HC_TAG_VERSION " ( https://github.com/jgh0721/hyperCommander )"; }
    QString Credit(Service Id)
    {
        if (Id==Service::TMDB) return QStringLiteral("This product uses TMDB and the TMDB APIs but is not endorsed, certified, or otherwise approved by TMDB.");
        return QObject::tr("출처 · %1").arg(Rules(Id).name_);
    }
    QString Status(Service Id,bool Available,bool Connected)
    {
        if (!Available) return QObject::tr("이 빌드에서 사용할 수 없음");
        if (!Rules(Id).credential_) return QObject::tr("사용");
        return Connected ? QObject::tr("연결됨") : QObject::tr("키 없음");
    }
}
