#pragma once

#include "commonLibs/meta/metaTypes.hpp"
#include <string_view>

namespace hc::tag
{
    struct Field
    {
        std::string_view id_;
        meta::Type type_;
        bool multiple_ = false;
        bool technical_ = false;
    };

    // date may be partial. rating 0..5, duration ms, exposure seconds, focal mm.
    // Actual write support also requires a writable provider for the file.
    inline constexpr Field Schema[] = {
        {"tag.title", meta::Type::Text},
        {"tag.comment", meta::Type::Text},
        {"tag.copyright", meta::Type::Text},
        {"tag.album", meta::Type::Text},
        {"tag.albumArtist", meta::Type::Text},
        {"tag.date", meta::Type::Text},
        {"tag.composer", meta::Type::Text},
        {"tag.lyrics", meta::Type::Text},
        {"tag.mb.trackId", meta::Type::Text},
        {"tag.mb.releaseId", meta::Type::Text},
        {"tag.photo.camera", meta::Type::Text},
        {"tag.photo.lens", meta::Type::Text},
        {"tag.photo.gps", meta::Type::Text},
        {"tag.video.codec", meta::Type::Text, false, true},
        {"tag.video.show", meta::Type::Text},
        {"tag.video.tmdbId", meta::Type::Text},
        {"tag.video.imdbId", meta::Type::Text},
        {"tag.rating", meta::Type::Integer},
        {"tag.track", meta::Type::Integer},
        {"tag.trackTotal", meta::Type::Integer},
        {"tag.disc", meta::Type::Integer},
        {"tag.discTotal", meta::Type::Integer},
        {"tag.year", meta::Type::Integer},
        {"tag.photo.iso", meta::Type::Integer},
        {"tag.photo.orientation", meta::Type::Integer},
        {"tag.photo.width", meta::Type::Integer, false, true},
        {"tag.photo.height", meta::Type::Integer, false, true},
        {"tag.duration", meta::Type::Integer, false, true},
        {"tag.bitrate", meta::Type::Integer, false, true},
        {"tag.video.duration", meta::Type::Integer, false, true},
        {"tag.video.width", meta::Type::Integer, false, true},
        {"tag.video.height", meta::Type::Integer, false, true},
        {"tag.video.season", meta::Type::Integer},
        {"tag.video.episode", meta::Type::Integer},
        {"tag.bpm", meta::Type::Real},
        {"tag.replayGain.trackGain", meta::Type::Real},
        {"tag.replayGain.albumGain", meta::Type::Real},
        {"tag.replayGain.trackPeak", meta::Type::Real},
        {"tag.replayGain.albumPeak", meta::Type::Real},
        {"tag.photo.exposure", meta::Type::Real},
        {"tag.photo.focal", meta::Type::Real},
        {"tag.photo.taken", meta::Type::DateTime},
        {"tag.keywords", meta::Type::Text, true},
        {"tag.artist", meta::Type::Text, true},
        {"tag.genre", meta::Type::Text, true},
        {"tag.video.audioTracks", meta::Type::Text, true, true},
        {"tag.video.subtitles", meta::Type::Text, true, true},
    };

    // A provider can declare additional format-specific aliases. These
    // canonical names are shared by readers and change-conflict checks.
    struct Mapping
    {
        std::string_view field_, scheme_, name_;
    };
    inline constexpr Mapping CommonKeys[] = {
        {"tag.title", "id3v2", "TIT2"}, {"tag.artist", "id3v2", "TPE1"},
        {"tag.album", "id3v2", "TALB"}, {"tag.albumArtist", "id3v2", "TPE2"},
        {"tag.genre", "id3v2", "TCON"}, {"tag.track", "id3v2", "TRCK"},
        {"tag.trackTotal", "id3v2", "TRCK"}, {"tag.disc", "id3v2", "TPOS"},
        {"tag.discTotal", "id3v2", "TPOS"}, {"tag.title", "vorbis", "TITLE"},
        {"tag.artist", "vorbis", "ARTIST"}, {"tag.artist", "ape", "Artist"},
        {"tag.title", "mp4", "©nam"}, {"tag.artist", "mp4", "©ART"},
        {"tag.title", "riff", "INAM"}, {"tag.artist", "riff", "IART"},
        {"tag.title", "asf", "Title"}, {"tag.rating", "xmp", "xmp:Rating"},
        {"tag.keywords", "xmp", "dc:subject"}, {"tag.title", "png", "Title"},
        {"tag.album", "vorbis", "ALBUM"}, {"tag.album", "mp4", "©alb"},
        {"tag.album", "asf", "WM/AlbumTitle"}, {"tag.album", "ape", "Album"},
        {"tag.album", "riff", "IPRD"}, {"tag.album", "mkv", "ALBUM"},
        {"tag.albumArtist", "mp4", "aART"}, {"tag.albumArtist", "asf", "WM/AlbumArtist"},
        {"tag.artist", "asf", "Author"}, {"tag.artist", "aiff", "AUTH"},
        {"tag.title", "aiff", "NAME"}, {"tag.title", "mkv", "TITLE"},
        {"tag.comment", "id3v2", "COMM"}, {"tag.comment", "mp4", "©cmt"},
        {"tag.comment", "riff", "ICMT"}, {"tag.comment", "aiff", "ANNO"},
        {"tag.comment", "asf", "Description"}, {"tag.comment", "png", "Comment"},
        {"tag.composer", "id3v2", "TCOM"}, {"tag.composer", "mp4", "©wrt"},
        {"tag.composer", "asf", "WM/Composer"}, {"tag.genre", "mp4", "©gen"},
        {"tag.genre", "asf", "WM/Genre"}, {"tag.genre", "riff", "IGNR"},
        {"tag.lyrics", "id3v2", "USLT"}, {"tag.lyrics", "mp4", "©lyr"},
        {"tag.lyrics", "asf", "WM/Lyrics"}, {"tag.bpm", "id3v2", "TBPM"},
        {"tag.bpm", "mp4", "tmpo"}, {"tag.bpm", "asf", "WM/BeatsPerMinute"},
        {"tag.copyright", "id3v2", "TCOP"}, {"tag.copyright", "mp4", "cprt"},
        {"tag.copyright", "riff", "ICOP"}, {"tag.copyright", "asf", "Copyright"},
        {"tag.rating", "id3v2", "POPM"}, {"tag.rating", "asf", "WM/SharedUserRating"},
        {"tag.track", "mp4", "trkn"}, {"tag.trackTotal", "mp4", "trkn"},
        {"tag.track", "asf", "WM/TrackNumber"}, {"tag.track", "riff", "ITRK"},
        {"tag.disc", "mp4", "disk"}, {"tag.discTotal", "mp4", "disk"},
        {"tag.disc", "asf", "WM/PartOfSet"}, {"tag.date", "id3v2", "TYER"},
        {"tag.date", "mp4", "©day"}, {"tag.date", "asf", "WM/Year"},
        {"tag.date", "riff", "ICRD"}, {"tag.date", "mkv", "DATE_RELEASED"},
        {"tag.video.show", "mp4", "tvsh"}, {"tag.video.season", "mp4", "tvsn"},
        {"tag.video.episode", "mp4", "tves"}, {"tag.mb.trackId", "id3v2", "UFID"},
        {"tag.mb.releaseId", "id3v2", "TXXX:MusicBrainz Album Id"},
        {"tag.mb.trackId", "mp4", "----:com.apple.iTunes:MusicBrainz Track Id"},
        {"tag.mb.releaseId", "mp4", "----:com.apple.iTunes:MusicBrainz Album Id"},
        {"tag.photo.taken", "exif", "Photo.DateTimeOriginal"}, {"tag.photo.iso", "exif", "Photo.ISOSpeedRatings"},
        {"tag.photo.camera", "exif", "Image.Model"}, {"tag.photo.lens", "exif", "Photo.LensModel"},
        {"tag.photo.orientation", "exif", "Image.Orientation"}, {"tag.photo.focal", "exif", "Photo.FocalLength"},
        {"tag.photo.exposure", "exif", "Photo.ExposureTime"}, {"tag.comment", "exif", "Image.ImageDescription"},
        {"tag.copyright", "exif", "Image.Copyright"},
    };

    inline QString EncodeSegment(const QString& Value)
    {
        static constexpr char Hex[] = "0123456789ABCDEF";
        QByteArray Result;
        for (unsigned char Byte : Value.toUtf8()) {
            if ((Byte >= 'a' && Byte <= 'z') || (Byte >= 'A' && Byte <= 'Z')
                || (Byte >= '0' && Byte <= '9') || Byte == '-') Result += char(Byte);
            else {
                Result += '_';
                Result += Hex[Byte >> 4];
                Result += Hex[Byte & 15];
            }
        }
        return QString::fromLatin1(Result);
    }

    inline std::optional<QString> DecodeSegment(const QString& Segment)
    {
        if (Segment.isEmpty()) return {};
        const auto Input = Segment.toLatin1();
        QByteArray Bytes;
        for (qsizetype Index = 0; Index < Input.size(); ++Index) {
            if (Input[Index] != '_') Bytes.append(Input[Index]);
            else {
                if (Index + 2 >= Input.size()) return {};
                Bytes.append(QByteArray::fromHex(Input.mid(Index + 1, 2)));
                Index += 2;
            }
        }
        if (!Bytes.isValidUtf8() || Bytes.contains('\0')) return {};
        const auto Value = QString::fromUtf8(QByteArrayView(Bytes));
        if (EncodeSegment(Value) != Segment) return {};
        return Value;
    }

    // XMP name includes prefix, namespace_ retains the URI separately.
    // repeat_ is a value ordinal and never creates a second dictionary column.
    inline QString RawId(const meta::RawKey& Key)
    {
        const auto& Scheme = Key.scheme_;
        if (Scheme.isEmpty() || Key.name_.isEmpty() || Key.repeat_ < 0) return {};
        for (const auto Ch : Scheme)
            if (!(Ch >= 'a' && Ch <= 'z') && !(Ch >= '0' && Ch <= '9')) return {};
        QString Id = "tag.raw." + Scheme + ".";
        if (Scheme == "exif") {
            if (Key.namespace_.isEmpty()) return {};
            Id += EncodeSegment(Key.namespace_) + ".";
        } else if (Scheme == "mkv") {
            if (Key.target_ < 0) return {};
            Id += QString::number(Key.target_) + ".";
        }
        return Id + EncodeSegment(Key.name_);
    }

    inline std::optional<meta::RawKey> ParseRawId(const QString& Id)
    {
        const auto Parts = Id.split('.');
        if (Parts.size() < 4 || Parts[0] != "tag" || Parts[1] != "raw") return {};
        meta::RawKey Key;
        Key.scheme_ = Parts[2];
        if (Key.scheme_ == "exif") Key.namespace_ = DecodeSegment(Parts[3]).value_or(QString());
        if (Key.scheme_ == "mkv") Key.target_ = Parts[3].toInt();
        Key.name_ = DecodeSegment(Parts.last()).value_or(QString());
        if (RawId(Key) != Id) return {};
        return Key;
    }

    inline bool CanRegister(const QString& Id, qsizetype Existing)
    {
        return Existing >= 0 && Existing < meta::limits::DictionaryKeys
            && Id.size() <= meta::limits::DictionaryKeyBytes && ParseRawId(Id).has_value();
    }
}
