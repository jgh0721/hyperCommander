#pragma once

#include "tagSchema.hpp"
#include "commonLibs/meta/metaJson.hpp"
#include <QSet>
#include <QMap>

namespace hc::tag
{
    using Values = QList<meta::TagValue>;
    using FieldMap = QHash<QString,Values>;

    inline const Field* Definition(const QString& Key)
    {
        static constexpr Field Artwork{"tag.artwork",meta::Type::Binary,true};
        if (Key=="tag.artwork") return &Artwork;
        static constexpr Field Text{"tag.raw",meta::Type::Text,true};
        if (Key.startsWith("tag.raw.") && CanRegister(Key,0)) return &Text;
        for (const auto& F : Schema)
            if (Key == QLatin1StringView(F.id_.data(),qsizetype(F.id_.size()))) return &F;
        return nullptr;
    }

    inline QString DisplayValue(const meta::TagValue& Item)
    {
        return std::visit([](const auto& V) -> QString {
            using T = std::decay_t<decltype(V)>;
            if constexpr (std::is_same_v<T,QString>) return V;
            else if constexpr (std::is_same_v<T,QDateTime>) return V.toString(Qt::ISODateWithMs);
            else if constexpr (std::is_same_v<T,meta::BinaryRef>) return QString::fromLatin1(V.sha256_.toHex());
            else if constexpr (std::is_same_v<T,double>) return QString::number(V,'g',17);
            else return QString::number(V);
        },Item.value_);
    }

    inline QStringList Strings(const Values& Items)
    {
        QStringList Text;
        for (const auto& Item : Items) Text.append(DisplayValue(Item));
        return Text;
    }

    inline bool ValidValues(const QString& Key, const Values& Items)
    {
        const auto* F=Definition(Key);
        if (!F || F->technical_ || (!F->multiple_ && Items.size()>1) || Items.size()>128) return false;
        for (const auto& V : Items) {
            if (V.truncated_ || int(V.value_.index())!=int(F->type_)) return false;
            if (const auto* B=std::get_if<meta::BinaryRef>(&V.value_)) {
                if (B->id_.isEmpty() || B->id_.size()>100 || B->sha256_.size()!=32 || B->size_<1 ||
                    B->size_>meta::limits::IndexReadBytes || Items.size()>8) return false;
            }
            const auto S=DisplayValue(V);
            if (S.isEmpty() || S.contains(QChar::Null) || !S.isValidUtf16() || S.toUtf8().size()>meta::limits::PreviewBytes) return false;
            if (auto N=std::get_if<qint64>(&V.value_)) {
                if (*N<0 || *N>INT_MAX || (Key=="tag.rating" && *N>5) ||
                    (Key=="tag.photo.orientation" && (*N<1 || *N>8)) ||
                    (Key=="tag.year" && (*N<1 || *N>9999))) return false;
            }
            if (auto N=std::get_if<double>(&V.value_); N && !std::isfinite(*N)) return false;
            if (Key=="tag.photo.gps") {
                const auto Parts=S.split(',');
                bool A=false,B=false;
                if (Parts.size()!=2 || !(qAbs(Parts[0].toDouble(&A))<=90) ||
                    !(qAbs(Parts[1].toDouble(&B))<=180) || !A || !B) return false;
            }
        }
        return true;
    }

    // Reuse the same typed representation as the journal. Missing keys are
    // untouched. An explicitly present empty array removes that property.
    inline QJsonObject EncodeFields(const FieldMap& Fields)
    {
        QJsonObject Object;
        for (auto It=Fields.cbegin();It!=Fields.cend();++It) {
            QJsonArray A;
            for (const auto& Value : It.value()) A.append(meta::ValueJson(Value));
            Object.insert(It.key(),A);
        }
        return Object;
    }

    inline std::optional<FieldMap> DecodeFields(const QJsonObject& Object)
    {
        FieldMap Fields;
        for (auto It=Object.begin();It!=Object.end();++It) {
            if (!It.value().isArray()) return {};
            auto& Items=Fields[It.key()];
            for (const auto Item : It.value().toArray()) {
                auto V=meta::ParseValue(Item.toObject());
                if (!V) return {};
                Items.append(*V);
            }
            if (!ValidValues(It.key(),Items)) return {};
        }
        return Fields;
    }

    inline QMap<QString,QStringList> PhotoProperties(const FieldMap& Fields)
    {
        static const QHash<QString,QString> Names{
            {"tag.title","dc:title"},{"tag.comment","dc:description"},{"tag.copyright","dc:rights"},
            {"tag.artist","dc:creator"},{"tag.keywords","dc:subject"},{"tag.rating","xmp:Rating"},
            {"tag.photo.camera","tiff:Model"},{"tag.photo.lens","aux:Lens"},{"tag.photo.iso","exif:ISOSpeedRatings"},
            {"tag.photo.exposure","exif:ExposureTime"},{"tag.photo.focal","exif:FocalLength"},
            {"tag.photo.orientation","tiff:Orientation"},{"tag.photo.taken","exif:DateTimeOriginal"}
        };
        QMap<QString,QStringList> Result;
        for (auto It=Fields.cbegin(); It!=Fields.cend(); ++It) {
            const auto Parts=Strings(It.value());
            if (It.key()=="tag.photo.gps") {
                const auto Point=Parts.value(0).split(',');
                for (int I=0;I<2;++I) {
                    auto& V=Result[I ? "exif:GPSLongitude" : "exif:GPSLatitude"];
                    if (Parts.isEmpty()) continue;
                    const auto N=Point.value(I).toDouble();
                    const auto D=int(qAbs(N));
                    V.append(QString::number(D)+","+QString::number((qAbs(N)-D)*60,'f',10)+
                        (I ? (N<0 ? "W" : "E") : (N<0 ? "S" : "N")));
                }
            } else if (Names.contains(It.key())) Result[Names.value(It.key())]=Parts;
            else return {};
        }
        return Result;
    }

    inline const QHash<QString,QString>& AudioProperties()
    {
        static const QHash<QString,QString> Names{
            {"tag.title","TITLE"},{"tag.artist","ARTIST"},{"tag.album","ALBUM"},{"tag.albumArtist","ALBUMARTIST"},
            {"tag.comment","COMMENT"},{"tag.copyright","COPYRIGHT"},{"tag.keywords","KEYWORDS"},{"tag.genre","GENRE"},
            {"tag.track","TRACKNUMBER"},{"tag.trackTotal","TRACKTOTAL"},{"tag.disc","DISCNUMBER"},{"tag.discTotal","DISCTOTAL"},
            {"tag.date","DATE"},{"tag.year","DATE"},{"tag.rating","RATING"},{"tag.composer","COMPOSER"},{"tag.lyrics","LYRICS"},
            {"tag.bpm","BPM"},{"tag.mb.trackId","MUSICBRAINZ_TRACKID"},{"tag.mb.releaseId","MUSICBRAINZ_ALBUMID"},
            {"tag.replayGain.trackGain","REPLAYGAIN_TRACK_GAIN"},{"tag.replayGain.albumGain","REPLAYGAIN_ALBUM_GAIN"},
            {"tag.replayGain.trackPeak","REPLAYGAIN_TRACK_PEAK"},{"tag.replayGain.albumPeak","REPLAYGAIN_ALBUM_PEAK"},
            {"tag.video.show","TVSHOW"},{"tag.video.season","TVSEASON"},{"tag.video.episode","TVEPISODE"},
            {"tag.video.tmdbId","TMDBID"},{"tag.video.imdbId","IMDBID"}
        };
        return Names;
    }
}
