#include "stdafx.h"
#include "musicBrainz.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonDocument>
#include <QJsonArray>
#include <QRegularExpression>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcMusicBrainz, "hc.tag.online.musicBrainz")

namespace hc::tag::online
{
    QByteArray Encoded(const QString& Text) { return QUrl::toPercentEncoding(Text); }
    namespace {
        QString credit(const QJsonObject& Object)
        {
            QString Text;
            for (const auto Part : Object["artist-credit"].toArray()) {
                const auto O=Part.toObject();
                Text+=O["name"].toString(O["artist"].toObject()["name"].toString())+O["joinphrase"].toString();
            }
            return Text;
        }
    }
    QList<Release> MusicBrainz(const QByteArray& Json)
    {
        auto Root=QJsonDocument::fromJson(Json).object();
        auto Items=Root["releases"].toArray();
        if (Root.contains("media") && Items.isEmpty()) Items.append(Root);
        QList<Release> Albums;
        for (const auto Value : Items) {
            auto R=Value.toObject();
            Release A;
            A.id_=R["id"].toString();
            A.title_=R["title"].toString();
            if (A.id_.isEmpty() || A.title_.isEmpty()) continue;
            A.artist_=credit(R);
            A.date_=R["date"].toString();
            A.country_=R["country"].toString();
            A.count_=R["track-count"].toInt();
            A.barcode_=R["barcode"].toString();
            A.catalog_=R["label-info"].toArray().at(0).toObject()["catalog-number"].toString();
            A.genre_=R["genres"].toArray().at(0).toObject()["name"].toString();
            const auto Media=R["media"].toArray();
            A.discs_=qMax(1,int(Media.size()));
            int Total=0;
            for (const auto Medium : Media) {
                const auto M=Medium.toObject();
                Total+=M["track-count"].toInt();
                for (const auto Track : M["tracks"].toArray()) {
                    const auto T=Track.toObject(), Recording=T["recording"].toObject();
                    const auto Title=T["title"].toString(Recording["title"].toString());
                    if (Title.isEmpty()) continue;
                    auto Name=credit(T);
                    if (Name.isEmpty()) Name=credit(Recording);
                    A.songs_.append({Title,Name.isEmpty() ? A.artist_ : Name,Recording["id"].toString(),
                        M["position"].toInt(1),T["position"].toInt(),T["length"].toInt(Recording["length"].toInt())});
                }
            }
            A.count_=qMax(A.count_,qMax(Total,int(A.songs_.size())));
            Albums.append(A);
            if (Albums.size()>=30) break;
        }
        return Albums;
    }

    QList<Release> Discogs(const QByteArray& Json)
    {
        const auto Root=QJsonDocument::fromJson(Json).object();
        auto Items=Root["results"].toArray();
        if (Root.contains("tracklist")) Items.append(Root);
        QList<Release> Albums;
        for (const auto Value : Items) {
            const auto R=Value.toObject();
            Release A;
            A.source_=Service::Discogs;
            A.id_=R["id"].toVariant().toString();
            A.title_=R["title"].toString();
            if (A.id_.isEmpty() || A.title_.isEmpty()) continue;
            A.artist_=R["artists"].toArray().at(0).toObject()["name"].toString();
            if (A.artist_.isEmpty() && A.title_.contains(" - ")) {
                A.artist_=A.title_.section(" - ",0,0);
                A.title_=A.title_.section(" - ",1);
            }
            A.date_=R["year"].toVariant().toString();
            A.country_=R["country"].toString();
            A.genre_=R["genres"].toArray().at(0).toString();
            A.catalog_=R["catno"].toString();
            A.cover_=R["images"].toArray().at(0).toObject()["uri"].toString(R["cover_image"].toString());
            for (auto V : R["tracklist"].toArray()) {
                const auto T=V.toObject();
                if (T["type_"]=="heading" || T["title"].toString().isEmpty()) continue;
                const auto Pos=T["position"].toString(), Len=T["duration"].toString();
                const int Disc=Pos.contains('-') ? qMax(1,Pos.section('-',0,0).toInt()) : 1;
                A.discs_=qMax(Disc,A.discs_);
                A.songs_.append({T["title"].toString(),A.artist_,{},Disc,Pos.section('-',-1).toInt(),
                    (Len.section(':',0,0).toInt()*60+Len.section(':',1,1).toInt())*1000});
            }
            A.count_=int(A.songs_.size());
            Albums.append(A);
            if (Albums.size()>=30) break;
        }
        return Albums;
    }

    QStringList Covers(const QByteArray& Json)
    {
        QStringList List;
        for (auto Image : QJsonDocument::fromJson(Json).object()["images"].toArray()) {
            const auto I=Image.toObject();
            const auto Url=I["thumbnails"].toObject()["1200"].toString(I["image"].toString());
            if (!AllowedHost(Service::CoverArt,QUrl(Url))) continue;
            if (I["front"].toBool()) List.prepend(Url);
            else List.append(Url);
        }
        return List.mid(0,3);
    }
    QStringList RecordingIds(const QByteArray& Json)
    {
        QStringList List;
        for (auto Hit : QJsonDocument::fromJson(Json).object()["results"].toArray())
            for (auto Recording : Hit.toObject()["recordings"].toArray()) {
                const auto Id=Recording.toObject()["id"].toString();
                if (!Id.isEmpty() && !List.contains(Id)) List.append(Id);
            }
        return List;
    }

    QList<Match> Align(Release& Album,const QList<LocalSong>& Local)
    {
        QList<Match> Result;
        QSet<int> Taken;
        int Total=0;
        for (const auto& Track : Album.songs_) {
            Match Best;
            Best.reason_=QObject::tr("파일 없음");
            for (int I=0;I<Local.size();++I) {
                if (Taken.contains(I)) continue;
                const auto& F=Local[I];
                int Weight=0,Score=0;
                const auto Compare=[&](const QString& A,const QString& B,int N) {
                    if (A.isEmpty() || B.isEmpty()) return false;
                    Weight+=N;
                    const bool Same=!A.simplified().compare(B.simplified(),Qt::CaseInsensitive);
                    if (Same) Score+=N;
                    return Same;
                };
                const bool Finger=Compare(F.recording_,Track.id_,28);
                Compare(F.barcode_,Album.barcode_,28);
                Compare(F.catalog_,Album.catalog_,22);
                const bool Name=Compare(F.title_,Track.title_,13);
                const auto Delta=qAbs(qint64(F.ms_)-Track.ms_);
                const bool Length=F.ms_>0 && Track.ms_>0;
                if (Length) { Weight+=10; if (Delta<=2000) Score+=10; }
                Compare(F.album_,Album.title_,5);
                Compare(F.artist_,Track.artist_,4);
                Compare(F.year_,Album.date_.left(4),4);
                Weight+=4;
                if (Local.size()==Album.count_) Score+=4;
                const bool Number=F.number_>0 && F.number_==Track.number_ && (!F.disc_ || F.disc_==Track.disc_);
                if (F.number_>0) { Weight+=4; if (Number) Score+=4; }
                // Alternate editions often replace a track at the same position.
                // Do not override a different title and duration with the number alone.
                const bool PositionOnly=Number && (F.title_.isEmpty() || Track.title_.isEmpty() ||
                    (!Length && (F.album_.isEmpty() || Album.title_.isEmpty() || F.album_==Album.title_)));
                if (!Name && !PositionOnly && !Finger && !(Length && Delta<=2000)) continue;
                const int Percent=Score*100/Weight;
                if (Percent<=Best.score_) continue;
                const bool Diff=!Finger && Length && Delta>=500 && Delta<=2000;
                const auto Reason=Finger ? (F.fingerprintScore_>0 ? QObject::tr("지문 %1%").arg(F.fingerprintScore_) : QObject::tr("녹음 ID 일치")) :
                    Diff ? QObject::tr("길이 ±%1초").arg((Delta+500)/1000) :
                    Name ? QObject::tr("제목 일치") : Number ? QObject::tr("트랙 일치") : QObject::tr("길이 일치");
                Best={I,Percent,Reason,Diff};
            }
            if (Best.index_>=0) Taken.insert(Best.index_);
            Result.append(Best);
            Total+=Best.score_;
        }
        Album.score_=Total/qMax<qsizetype>(1,qMax(Local.size(),Album.songs_.size()));
        return Result;
    }

    FieldMap Adopt(const Release& Album,const Song& Song,const QSet<QString>& Keys)
    {
        FieldMap Out;
        auto Text=[&](const QString& Key,const QString& Value) {
            if (Keys.contains(Key) && !Value.isEmpty()) Out["tag."+Key]={{Value}};
        };
        Text("title",Song.title_);
        Text("artist",Song.artist_);
        Text("album",Album.title_);
        Text("genre",Album.genre_);
        if (Keys.contains("track")) {
            if (Song.number_>0) Out["tag.track"]={{qint64(Song.number_)}};
            if (Song.disc_>0) Out["tag.disc"]={{qint64(Song.disc_)}};
        }
        if (Keys.contains("date") && Album.date_.left(4).toInt()>0) {
            Out["tag.year"]={{Album.date_.left(4).toLongLong()}};
            Out["tag.date"]={{Album.date_}};
        }
        if (Keys.contains("mb") && Album.source_==Service::MusicBrainz) {
            if (!Album.id_.isEmpty()) Out["tag.mb.releaseId"]={{Album.id_}};
            if (!Song.id_.isEmpty()) Out["tag.mb.trackId"]={{Song.id_}};
        }
        return Out;
    }
}
