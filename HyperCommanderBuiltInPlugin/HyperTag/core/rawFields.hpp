#pragma once
#include "tagEdits.hpp"
#include <QRegularExpression>
#include <QObject>

namespace hc::tag
{
    inline QString RawScheme(const QString& Extension)
    {
        const auto Ext=Extension.toLower();
        if (QStringList{"mp3","wav","aif","aiff","dsf","dff"}.contains(Ext)) return "id3v2";
        if (QStringList{"ogg","opus","flac"}.contains(Ext)) return "vorbis";
        if (QStringList{"ape","wv"}.contains(Ext)) return "ape";
        if (QStringList{"mp4","mov","m4a","m4v"}.contains(Ext)) return "mp4";
        if (QStringList{"jpg","jpeg","tiff","tif"}.contains(Ext)) return "exif";
        if (QStringList{"heic","heif","avif","webp"}.contains(Ext)) return "xmp";
        if (Ext=="wma") return "asf";
        if (Ext=="mkv" || Ext=="png") return Ext;
        return {};
    }

    inline QString RawName(const meta::RawKey& Key)
    {
        if (Key.scheme_=="mkv") return QString::number(Key.target_)+"."+Key.name_;
        if (Key.scheme_=="exif") return Key.namespace_+"."+Key.name_;
        return Key.name_;
    }

    inline meta::RawKey UserKey(const QString& Scheme,QString Name)
    {
        meta::RawKey Key{Scheme};
        if (Scheme=="mkv") {
            Key.target_=50;
            if (Name.contains('.')) {
                Key.target_=Name.section('.',0,0).toInt();
                Name=Name.section('.',1);
            }
        }
        if (Scheme=="exif") {
            Key.namespace_=Name.section('.',0,0);
            Name=Name.section('.',1);
        }
        if (Scheme=="mp4" && !Name.contains(':') && !Name.startsWith("©") &&
            !QStringList{"aART","cprt","tvsh","rate"}.contains(Name)) Name.prepend("----:com.apple.iTunes:");
        if (Scheme=="id3v2" && !Name.contains(':') && !(Name.size()==4 && Name.startsWith('T'))) Name.prepend("TXXX:");
        if (Scheme=="vorbis" || Scheme=="mkv") Name=Name.toUpper();
        Key.name_=Name;
        return Key;
    }

    inline QString PhotoAlias(const QString& Name)
    {
        static const QHash<QString,QString> Names{
            {"dc:title","tag.title"},{"dc:description","tag.comment"},{"dc:rights","tag.copyright"},
            {"dc:creator","tag.artist"},{"dc:subject","tag.keywords"},{"xmp:Rating","tag.rating"},
            {"tiff:Model","tag.photo.camera"},{"aux:Lens","tag.photo.lens"},{"tiff:Orientation","tag.photo.orientation"},
            {"exif:DateTimeOriginal","tag.photo.taken"},{"exif:ISOSpeedRatings","tag.photo.iso"},
            {"exif:ExposureTime","tag.photo.exposure"},{"exif:FocalLength","tag.photo.focal"}
        };
        return Names.value(Name);
    }

    // Only paths we can read back are writable. Neither a WIC query nor an
    // ExifTool switch is ever constructed from a free-form user expression.
    inline const QMap<QString,int>& ExifPaths()
    {
        static const QMap<QString,int> Ids{{"Image.ImageDescription",270},{"Image.Make",271},
            {"Image.Model",272},{"Image.Orientation",274},{"Image.Copyright",33432},
            {"Photo.LensModel",42036},{"Photo.DateTimeOriginal",36867},{"Photo.ISOSpeedRatings",34855},
            {"Photo.ExposureTime",33434},{"Photo.FocalLength",37386}};
        return Ids;
    }

    inline QString RawIssue(const QString& Extension,const meta::RawKey& Key)
    {
        const auto& S=Key.scheme_;
        const auto& N=Key.name_;
        if (S=="mediainfo" || S=="hc") return QObject::tr("기술 정보는 읽기 전용입니다.");
        if (S.isEmpty() || S!=RawScheme(Extension)) return QObject::tr("이 형식에서 쓸 수 없는 체계입니다.");
        if (N.isEmpty() || N.trimmed()!=N || !N.isValidUtf16() || !CanRegister(RawId(Key),0) ||
            N.contains(QRegularExpression("[\\x00-\\x1f\\x7f]"))) return QObject::tr("키 이름의 길이, 공백 또는 제어 문자를 확인하세요.");
        if (S=="id3v2" && !(N.startsWith("TXXX:") && N.size()>5 && N.mid(5)==N.mid(5).trimmed()) &&
            !QStringList{"TIT2","TPE1","TPE2","TALB","TCON","TCOM","TCOP","TRCK","TPOS","TDRC","TBPM","TMOO","TENC","TSRC","TSOT","TSOP","TSOA"}.contains(N))
            return QObject::tr("지원되는 텍스트 프레임 또는 TXXX:이름을 입력하세요.");
        if (S=="vorbis" && (N.contains('=') || N.toUpper()!=N || N.contains(QRegularExpression("[^ -}]")) ||
            QStringList{"METADATA_BLOCK_PICTURE","COVERART","COVERARTMIME"}.contains(N)))
            return QObject::tr("Vorbis는 = 없는 ASCII 키를 사용합니다. 표지는 아트워크에서 편집하세요.");
        if (S=="ape" && (N.size()<2 || N.size()>255 || N.contains('=') || N.contains(QRegularExpression("[^ -~]")) ||
            N.startsWith("Cover Art",Qt::CaseInsensitive) || QStringList{"ID3","TAG","OGGS","MP+"}.contains(N.toUpper())))
            return QObject::tr("APE는 예약어와 =을 제외한 ASCII 2~255자를 사용합니다.");
        if (S=="mp4" && !QStringList{"©nam","©ART","©alb","aART","©gen","©day","©wrt","©cmt","©lyr","cprt","tvsh","rate"}.contains(N) &&
            !QRegularExpression("^----:[A-Za-z0-9.-]+:[^:]+$").match(N).hasMatch())
            return QObject::tr("MP4는 텍스트 atom 또는 ----:도메인:이름을 사용합니다.");
        if (S=="asf" && (N.startsWith("WM/Picture",Qt::CaseInsensitive) || N.startsWith("WM/WM",Qt::CaseInsensitive) ||
            N.size()>255)) return QObject::tr("ASF의 일반 텍스트 속성만 쓸 수 있습니다.");
        if (S=="mkv" && ((Key.target_!=30 && Key.target_!=50) || !QRegularExpression("^[A-Z0-9_]+$").match(N).hasMatch()))
            return QObject::tr("Matroska는 50.이름 또는 30.이름에 영문 대문자, 숫자, _를 사용합니다.");
        if (S=="exif" && !ExifPaths().contains(RawName(Key))) return QObject::tr("지원되는 Image 또는 Photo 쿼리 경로를 입력하세요.");
        if (S=="png" && !QStringList{"Title","Author","Description","Comment","Copyright"}.contains(N))
            return QObject::tr("PNG는 Title, Author, Description, Comment, Copyright를 지원합니다.");
        if (S=="xmp" && (PhotoAlias(N).isEmpty() || PhotoAlias(N).startsWith("tag.photo."))) return QObject::tr("다시 읽어 검증할 수 없는 XMP 속성입니다.");
        return {};
    }

    inline bool RawAlias(const QString& Id, const QString& Field)
    {
        const auto Key=ParseRawId(Id);
        if (!Key) return false;
        if (Field.startsWith("tag.raw.")) return false;
        const auto Name=Key->name_.toUpper();
        if (Key->scheme_=="xmp") return PhotoAlias(Key->name_)==Field;
        static const QHash<QString,QStringList> Aliases{
            {"tag.title",{"TITLE","TIT2","©NAM","INAM","NAME","GENERAL.TITLE","WM/TITLE"}},
            {"tag.comment",{"COMMENT","COMM","©CMT","ICMT","ANNO","IMAGEDESCRIPTION","GENERAL.COMMENT","DESCRIPTION"}},
            {"tag.artist",{"ARTIST","TPE1","©ART","IART","AUTH","AUTHOR"}},
            {"tag.album",{"ALBUM","TALB","©ALB","IPRD","WM/ALBUMTITLE"}},
            {"tag.genre",{"GENRE","TCON","©GEN","IGNR","WM/GENRE"}},
            {"tag.copyright",{"COPYRIGHT","TCOP","CPRT","ICOP","WM/COPYRIGHT"}},
            {"tag.albumArtist",{"ALBUMARTIST","TPE2","ALBUM ARTIST","AART","WM/ALBUMARTIST"}},
            {"tag.track",{"TRACKNUMBER","TRACK","TRCK","TRKN","ITRK","IPRT","WM/TRACKNUMBER","PART_NUMBER"}},
            {"tag.disc",{"DISCNUMBER","DISC","TPOS","DISK","WM/PARTOFSET"}},
            {"tag.trackTotal",{"TRACKNUMBER","TRCK","TRKN","TRACKTOTAL","TOTALTRACKS","WM/TRACKNUMBER"}},
            {"tag.discTotal",{"DISCNUMBER","TPOS","DISK","DISCTOTAL","TOTALDISCS","WM/PARTOFSET"}},
            {"tag.date",{"TDRC","TYER","DATE","YEAR","DATE_RELEASED","DATE_RECORDED","©DAY","WM/YEAR","ICRD"}},
            {"tag.rating",{"POPM","RATING","RATE","WM/SHAREDUSERRATING"}},
            {"tag.composer",{"TCOM","©WRT","COMPOSER","WM/COMPOSER"}},
            {"tag.lyrics",{"USLT","©LYR","LYRICS","WM/LYRICS"}},
            {"tag.mb.trackId",{"----:COM.APPLE.ITUNES:MUSICBRAINZ TRACK ID"}},
            {"tag.mb.releaseId",{"TXXX:MUSICBRAINZ ALBUM ID","----:COM.APPLE.ITUNES:MUSICBRAINZ ALBUM ID"}},
            {"tag.bpm",{"TBPM","TMPO","BPM","WM/BEATSPERMINUTE"}},
            {"tag.video.show",{"TVSH","TVSHOW","SHOW"}},
            {"tag.video.season",{"TVSN","TVSEASON"}},
            {"tag.video.episode",{"TVES","TVEPISODE"}},
            {"tag.photo.taken",{"DATETIMEORIGINAL"}},{"tag.photo.camera",{"MODEL"}},
            {"tag.photo.lens",{"LENSMODEL"}},{"tag.photo.iso",{"ISOSPEEDRATINGS"}},
            {"tag.photo.orientation",{"ORIENTATION"}},{"tag.photo.exposure",{"EXPOSURETIME"}},
            {"tag.photo.focal",{"FOCALLENGTH"}}
        };
        const auto Prop=tag::AudioProperties().value(Field);
        return Aliases.value(Field=="tag.year" ? "tag.date" : Field).contains(Name) || (!Prop.isEmpty() &&
            (Name==Prop || Name=="TXXX:"+Prop || Name=="----:COM.APPLE.ITUNES:"+Prop ||
             Name=="WM/"+Prop)) || (Field=="tag.artist" && Name=="AUTHOR");
    }
}
