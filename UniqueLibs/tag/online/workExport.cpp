#include "stdafx.h"
#include "workExport.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFileInfo>
#include <QDir>
#include <QRegularExpression>
#include <QXmlStreamWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryFile>
#include <QImage>
#include <QBuffer>
#include <QImageReader>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcWorkExport, "hc.tag.online.workExport")

namespace hc::tag::online
{
    QString SearchPath(Service Source,const Estimate& What,const QString& Language)
    {
        const auto Q=QString::fromLatin1(Encoded(What.title_));
        switch (Source) {
        case Service::TMDB: return "/3/search/multi?language="+Language+"&query="+Q;
        case Service::Plex: return "https://discover.provider.plex.tv/library/search?query="+Q+
                "&searchTypes=movies,tv&searchProviders=discover&includeMetadata=1&limit=30";
        case Service::KMDb: return "/openapi-data2/wisenut/search_api/search_json2.jsp?collection=kmdb_new2&title="+Q;
        case Service::TVDB: return "/v4/search?type=series&query="+Q;
        default: return {};
        }
    }

    QString DetailPath(const Work& A,const Estimate& What,const QString& Language)
    {
        const auto Id=QString::fromLatin1(Encoded(A.id_));
        if (A.source_==Service::Plex)
            return "https://metadata.provider.plex.tv/library/metadata/"+Id+
                (A.tv_ && What.episode_>0 ? "/children?episodeOrder=aired" : "?episodeOrder=aired");
        if (A.source_==Service::TVDB) return "/v4/series/"+Id+(What.episode_>0 ?
            QString("/episodes/default?season=%1&episodeNumber=%2").arg(What.season_).arg(What.episode_) : QString("/extended"));
        if (A.source_!=Service::TMDB) return {};
        return QString("/3/")+(A.tv_ ? "tv/" : "movie/")+Id+(A.tv_ && What.episode_>0 ?
            QString("/season/%1/episode/%2").arg(What.season_).arg(What.episode_) : QString())+
            "?language="+Language+"&append_to_response=credits,external_ids,release_dates,content_ratings";
    }

    namespace {
        QString names(const QJsonValue& List,const QString& Key,const QString& Job={})
        {
            QStringList Output;
            for (auto V : List.toArray()) {
                auto O=V.toObject();
                if (!Job.isEmpty() && O["job"]!=Job) continue;
                auto Name=O[Key].toString(V.toString());
                if (!Name.isEmpty()) Output.append(Name);
                if (Output.size()==6) break;
            }
            return Output.join(" · ");
        }
        QString id(const QJsonValue& V) { return V.toVariant().toString(); }
        Work tmdb(const QJsonObject& O)
        {
            Work A;
            A.id_=A.tmdb_=id(O["id"]);
            A.tv_=O["media_type"]=="tv" || O.contains("first_air_date") || O.contains("episode_number");
            A.title_=O["title"].toString(O["name"].toString());
            A.original_=O["original_title"].toString(O["original_name"].toString());
            A.year_=O["release_date"].toString(O["first_air_date"].toString(O["air_date"].toString())).left(4);
            A.plot_=O["overview"].toString();
            A.imdb_=O["imdb_id"].toString(O["external_ids"].toObject()["imdb_id"].toString());
            auto Credits=O["credits"].toObject();
            A.director_=names(Credits["crew"],"name","Director");
            A.cast_=names(Credits["cast"],"name");
            A.genre_=names(O["genres"],"name");
            A.country_=names(O["production_countries"],"name");
            A.minutes_=O["runtime"].toInt();
            A.rating_=O["vote_average"].toDouble();
            const auto Ratings=O[A.tv_ ? "content_ratings" : "release_dates"].toObject()["results"].toArray();
            for (auto Entry : Ratings) {
                auto Region=Entry.toObject();
                if (Region["iso_3166_1"]!="KR") continue;
                A.certificate_=Region["rating"].toString();
                for (auto Release : Region["release_dates"].toArray()) {
                    A.certificate_=Release.toObject()["certification"].toString();
                    if (!A.certificate_.isEmpty()) break;
                }
                if (A.certificate_.toInt()>0) A.certificate_=QObject::tr("%1세 이상").arg(A.certificate_);
                break;
            }
            const auto Background=O["backdrop_path"].toString();
            if (Background.startsWith('/')) A.fanart_="https://image.tmdb.org/t/p/original"+Background;
            A.season_=O["season_number"].toInt();
            A.episode_=O["episode_number"].toInt();
            const auto Path=O["poster_path"].toString(O["still_path"].toString());
            if (Path.startsWith('/')) A.poster_="https://image.tmdb.org/t/p/original"+Path;
            return A;
        }
        Work plexCloud(const QJsonObject& O)
        {
            Work A;
            A.source_=Service::Plex;
            A.id_=id(O["ratingKey"]);
            A.tv_=O["type"]!="movie";
            A.title_=O["title"].toString();
            A.original_=O["originalTitle"].toString();
            A.year_=id(O["year"]);
            A.plot_=O["summary"].toString();
            A.genre_=names(O["Genre"],"tag");
            A.director_=names(O["Director"],"tag");
            A.cast_=names(O["Role"],"tag");
            A.poster_=O["thumb"].toString();
            if (A.poster_.isEmpty()) {
                for (const auto V : O["Image"].toArray()) {
                    const auto Image=V.toObject();
                    if (Image["type"]=="coverPoster") { A.poster_=Image["url"].toString(); break; }
                }
            }
            if (A.poster_.startsWith("/library/metadata/")) A.poster_.prepend("https://metadata.provider.plex.tv");
            A.certificate_=O["contentRating"].toString();
            A.minutes_=O["duration"].toInt()/60000;
            if (O["type"]=="season") A.season_=O["index"].toInt();
            if (O["type"]=="episode") {
                A.season_=O["parentIndex"].toInt();
                A.episode_=O["index"].toInt();
            }
            for (auto V : O["Guid"].toArray()) {
                auto Guid=V.toObject()["id"].toString();
                if (Guid.startsWith("tmdb://")) A.tmdb_=Guid.mid(7);
                if (Guid.startsWith("imdb://")) A.imdb_=Guid.mid(7);
            }
            return A;
        }
        Work tvdb(const QJsonObject& O)
        {
            Work A;
            A.source_=Service::TVDB;
            A.tv_=true;
            A.id_=id(O["tvdb_id"]);
            if (A.id_.isEmpty()) A.id_=id(O["id"]);
            A.title_=O["name"].toString();
            A.year_=id(O["year"]);
            A.plot_=O["overview"].toString();
            A.poster_=O["image"].toString(O["image_url"].toString());
            A.season_=O["seasonNumber"].toInt();
            A.episode_=O["number"].toInt();
            A.genre_=names(O["genres"],"name");
            return A;
        }
        Work kmdb(const QJsonObject& O)
        {
            Work A;
            A.source_=Service::KMDb;
            A.id_=id(O["DOCID"]);
            A.title_=O["title"].toString().remove("!HS").remove("!HE").simplified();
            A.original_=O["titleOrg"].toString();
            A.year_=id(O["prodYear"]);
            A.plot_=O["plots"].toObject()["plot"].toArray().at(0).toObject()["plotText"].toString();
            A.director_=names(O["directors"].toObject()["director"],"directorNm");
            A.cast_=names(O["actors"].toObject()["actor"],"actorNm");
            A.genre_=O["genre"].toString();
            A.minutes_=id(O["runtime"]).toInt();
            A.country_=O["nation"].toString();
            return A;
        }
    }
    QList<Work> Works(Service Source,const QByteArray& Data)
    {
        const auto Root=QJsonDocument::fromJson(Data).object();
        QJsonArray List;
        if (Source==Service::TMDB) {
            List=Root["results"].toArray();
            if (Root.contains("id")) List.append(Root);
        } else if (Source==Service::KMDb) List=Root["Data"].toArray().at(0).toObject()["Result"].toArray();
        else if (Source==Service::TVDB) {
            const auto D=Root["data"];
            List=D.toArray();
            if (D.isObject()) {
                List=D.toObject()["episodes"].toArray();
                if (List.isEmpty()) List.append(D);
            }
        } else if (Source==Service::Plex) {
            const auto Container=Root["MediaContainer"].toObject();
            List=Container["Metadata"].toArray();
            for (auto V : Container["SearchResults"].toArray()) {
                const auto Group=V.toObject();
                if (Group["id"]!="external") continue;
                for (auto R : Group["SearchResult"].toArray()) List.append(R.toObject()["Metadata"]);
            }
        }
        QList<Work> Result;
        for (auto V : List) {
            auto O=V.toObject();
            if (O["media_type"]=="person") continue;
            Work A=Source==Service::TMDB ? tmdb(O) : Source==Service::TVDB ? tvdb(O) : Source==Service::Plex ? plexCloud(O) : kmdb(O);
            if (A.id_.isEmpty() || A.title_.isEmpty()) continue;
            if (!AllowedImageHost(Source,QUrl(A.poster_))) A.poster_.clear();
            if (!AllowedHost(Source,QUrl(A.fanart_))) A.fanart_.clear();
            Result.append(A);
            if (Result.size()==30) break;
        }
        return Result;
    }
    QString WatchState(const QByteArray& Data)
    {
        auto Container=QJsonDocument::fromJson(Data).object()["MediaContainer"].toObject();
        auto O=Container["Metadata"].toArray().at(0).toObject();
        if (O.isEmpty()) O=Container;
        QStringList State;
        if (O["viewCount"].toInt()>0) State.append(QObject::tr("시청함"));
        if (O["watchlistedAt"].toDouble()>0) State.append(QObject::tr("워치리스트"));
        return State.join(" · ");
    }
    FieldMap WorkFields(const Work& A,const QSet<QString>& Fields)
    {
        FieldMap Result;
        auto Set=[&](const QString& Id,const QString& Value) {
            if (Fields.contains(Id) && !Value.isEmpty()) Result["tag."+Id]={{Value}};
        };
        Set("title",A.title_);
        Set("genre",A.genre_);
        Set("comment",A.plot_);
        if (Fields.contains("year") && A.year_.toInt()>0) Result["tag.year"]={{A.year_.toLongLong()}};
        if (Fields.contains("episode") && A.tv_) {
            if (!A.show_.isEmpty()) Result["tag.video.show"]={{A.show_}};
            if (A.episode_>0) {
                Result["tag.video.season"]={{qint64(A.season_)}};
                Result["tag.video.episode"]={{qint64(A.episode_)}};
            }
        }
        if (Fields.contains("ids")) {
            if (!A.tmdb_.isEmpty()) Result["tag.video.tmdbId"]={{A.tmdb_}};
            if (!A.imdb_.isEmpty()) Result["tag.video.imdbId"]={{A.imdb_}};
        }
        return Result;
    }

    QByteArray Nfo(const Work& A)
    {
        if (A.source_==Service::Plex || A.title_.isEmpty() || A.id_.isEmpty()) return {};
        QByteArray Bytes;
        QXmlStreamWriter Xml(&Bytes);
        Xml.setAutoFormatting(true);
        Xml.writeStartDocument();
        Xml.writeStartElement(A.episode_>0 ? "episodedetails" : A.tv_ ? "tvshow" : "movie");
        const auto Text=[&](const QString& Name,const QString& Value) {
            if (!Value.isEmpty()) Xml.writeTextElement(Name,Value);
        };
        Text("title",A.title_);
        Text("originaltitle",A.original_);
        Text("showtitle",A.show_);
        Text("year",A.year_);
        Text("plot",A.plot_);
        for (const auto& Genre : A.genre_.split(" · ",Qt::SkipEmptyParts)) Text("genre",Genre);
        for (const auto& Name : A.director_.split(" · ",Qt::SkipEmptyParts)) Text("director",Name);
        for (const auto& Actor : A.cast_.split(" · ",Qt::SkipEmptyParts)) {
            Xml.writeStartElement("actor");
            Text("name",Actor);
            Xml.writeEndElement();
        }
        if (A.minutes_>0) Text("runtime",QString::number(A.minutes_));
        if (A.episode_>0) {
            Text("season",QString::number(A.season_));
            Text("episode",QString::number(A.episode_));
        }
        Xml.writeStartElement("uniqueid");
        Xml.writeAttribute("type",A.source_==Service::TVDB ? "tvdb" : Rules(A.source_).name_.toLower());
        Xml.writeAttribute("default","true");
        Xml.writeCharacters(A.id_);
        Xml.writeEndElement();
        Xml.writeEndElement();
        Xml.writeEndDocument();
        return Xml.hasError() ? QByteArray{} : Bytes;
    }

    QString NfoName(const Work& A,const QString& Video)
    {
        return A.episode_>0 ? QFileInfo(Video).completeBaseName()+".nfo" : A.tv_ ? "tvshow.nfo" : "movie.nfo";
    }

    bool Export(const Work& A,const QString& Video,bool Poster,const QByteArray& Bytes,bool Fanart)
    {
        const QFileInfo File(Video);
        if (!File.isFile() || File.isSymLink() || A.source_==Service::Plex || A.id_.isEmpty()) return false;
        const auto Target=File.dir().filePath(Poster ? (Fanart ? "fanart.jpg" : "poster.jpg") : NfoName(A,Video));
        if (QFileInfo::exists(Target)) return false;
        QTemporaryFile Temp(Target+".XXXXXX");
        if (!Temp.open()) return false;
        if (Poster) {
            if (!AllowedHost(A.source_,QUrl(Fanart ? A.fanart_ : A.poster_)) || Bytes.size()>8*1024*1024) return false;
            QBuffer Image;
            Image.setData(Bytes);
            Image.open(QIODevice::ReadOnly);
            const bool Jpeg=Bytes.startsWith("\xff\xd8\xff");
            if (!Jpeg && !Bytes.startsWith("\x89PNG\r\n\x1a\n")) return false;
            QImageReader Reader(&Image,Jpeg ? "jpeg" : "png");
            Reader.setAutoDetectImageFormat(false);
            const auto Size=Reader.size();
            if (!Size.isValid() || qint64(Size.width())*Size.height()>16000000) return false;
            const auto Picture=Reader.read();
            if (Picture.isNull()) return false;
            QByteArray Payload=Bytes;
            if (!Jpeg) {
                QBuffer Encoded(&Payload);
                if (!Encoded.open(QIODevice::WriteOnly|QIODevice::Truncate) || !Picture.save(&Encoded,"jpeg",95)) return false;
            }
            if (Temp.write(Payload)!=Payload.size()) return false;
        } else {
            const auto Data=Nfo(A);
            if (Data.isEmpty() || Temp.write(Data)!=Data.size()) return false;
        }
        if (!Temp.flush()) return false;
        Temp.close();
        if (!Temp.rename(Target)) return false;
        Temp.setAutoRemove(false);
        return true;
    }
}
