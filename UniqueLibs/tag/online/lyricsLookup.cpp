#include "stdafx.h"
#include "lyricsLookup.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcLyricsLookup, "hc.tag.online.lyricsLookup")

namespace hc::tag::online
{
    namespace {
        QList<Lyrics> parse(const Reply& Result,const Track& Song)
        {
            const auto Doc=QJsonDocument::fromJson(Result.data_);
            const auto Items=Doc.isObject() ? QJsonArray{Doc.object()} : Doc.array();
            QList<Lyrics> Out;
            for (const auto& Value : Items) {
                const auto Item=Value.toObject();
                Lyrics L;
                L.title_=Item["trackName"].toString();
                L.artist_=Item["artistName"].toString();
                L.album_=Item["albumName"].toString();
                L.instrumental_=Item["instrumental"].toBool();
                if (!L.instrumental_) {
                    L.plain_=Item["plainLyrics"].toString();
                    L.synced_=Item["syncedLyrics"].toString();
                    if (L.plain_.trimmed().isEmpty() && L.synced_.trimmed().isEmpty()) continue;
                }
                const auto Duration=Item["duration"].toDouble();
                if (Duration>0 && Duration<86400 && Song.milliseconds_>0)
                    L.difference_=qRound64(Duration*1000)-Song.milliseconds_;
                Out.append(std::move(L));
                if (Out.size()==20) break;
            }
            return Out;
        }
    }

    void FindLyrics(LookupClient* Client,QObject* Owner,Track Song,bool Single,int Days,LyricsHandler Done)
    {
        const auto Encode=[](const QString& Text){return QString::fromLatin1(QUrl::toPercentEncoding(Text));};
        const auto Names="track_name="+Encode(Song.title_)+"&artist_name="+Encode(Song.artist_);
        const auto Path="/api/get?"+Names+"&album_name="+Encode(Song.album_)+
            "&duration="+QString::number(qRound64(Song.milliseconds_/1000.0));
        Client->Request({Service::LRCLIB,Path,"ko-KR",Days},Owner,[=](Reply Result) {
            if (!Result.error_.isEmpty() && Result.error_!="tag-online-missing") return Done({},Result.error_);
            const auto Found=parse(Result,Song);
            if (!Found.isEmpty() && Found.first().Matches()) return Done(Found,{});
            if (!Single) return Done({},{});
            // Leave the album and duration out so other editions are visible for manual selection.
            Client->Request({Service::LRCLIB,"/api/search?"+Names,"ko-KR",Days},Owner,[=](Reply Search) {
                Done(parse(Search,Song),Search.error_=="tag-online-missing" ? QString{} : Search.error_);
            });
        });
    }
}
