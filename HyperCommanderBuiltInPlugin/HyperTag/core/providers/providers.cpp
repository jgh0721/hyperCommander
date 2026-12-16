#include "stdafx.h"
#include "providers.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "../providerRegistry.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

#include <cstring>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::tag
{
    int Input::Status()
    {
        if (source_.cancelled(source_.context)) Fail(HC_TAG_CANCELLED);
        if (deadline_.hasExpired()) Fail(HC_TAG_LIMIT);
        return error_;
    }

    qint64 Input::ReadAt(qint64 Offset, char* Buffer, qint64 Length)
    {
        if (Status()) return -1;
        ++logical_;
        if (!Buffer || Offset < 0 || Length < 0 || Length > INT64_MAX - Offset) return Fail();
        if (Offset >= size_ || !Length) return 0;
        qint64 Done = 0;
        Length = qMin(Length, size_ - Offset);
        while (Done < Length) {
            if (Status()) return -1;
            const auto Position = Offset + Done;
            const auto Base = Position - Position%block_;
            auto& Data = blocks_[Base];
            if (Data.isEmpty()) {
                const auto Size = qMin(block_,size_-Base);
                if (Size>remaining_) return Fail(HC_TAG_LIMIT);
                Data.resizeForOverwrite(Size);
                for (qint64 Have=0; Have<Size;) {
                    if (Status()) return -1;
                    if (requests_>=32768) return Fail(HC_TAG_LIMIT);
                    ++requests_;
                    const auto N = source_.readAt(source_.context,Base+Have,Data.data()+Have,Size-Have);
                    if (N<=0 || N>Size-Have) return Fail();
                    remaining_ -= N;
                    Have += N;
                }
            }
            const auto Skip = Position-Base;
            const auto N = qMin(Length-Done,Data.size()-Skip);
            std::memcpy(Buffer+Done,Data.constData()+Skip,size_t(N));
            Done += N;
        }
        return Done;
    }

    QByteArray Input::Bytes(qint64 Offset, qint64 Count)
    {
        if (Offset < 0 || Offset >= size_ || Count <= 0 || Status()) return {};
        Count = qMin(Count, size_ - Offset);
        if (Count > meta::limits::IndexReadBytes) { Fail(HC_TAG_LIMIT); return {}; }
        QByteArray Data(Count, Qt::Uninitialized);
        if (ReadAt(Offset, Data.data(), Count) != Count) return {};
        return Data;
    }

    int Input::Picture(const QByteArray& Mime, const QByteArray& Data)
    {
        const auto* Sink = Media();
        if (!Sink || !Sink->picture || Data.isEmpty() || Status()) return 0;
        return Sink->picture(source_.context, {Mime.data(), uint64_t(Mime.size())}, {Data.data(), uint64_t(Data.size())});
    }

    void Fields::Add(const QString& Key, meta::TagValue Value, bool Repeat)
    {
        if (Key.isEmpty() || (!Repeat && values_.contains(Key))) return;
        if (count_ >= meta::limits::Fields) { truncated_ = true; return; }
        auto Items = values_.value(Key).toArray();
        Items.append(meta::ValueJson(Value));
        values_[Key] = Items;
        ++count_;
    }

    void Fields::Text(const QString& Key, const QString& Value, bool Repeat)
    {
        if (!Value.isEmpty()) Add(Key, meta::Preview(Value), Repeat);
    }

    void Fields::Raw(const QString& Scheme, const QString& Name, const QString& Value, const QString& Group, int Target)
    {
        if (Name.size() > meta::limits::PreviewBytes || Name.contains(QChar::Null)) { truncated_ = true; return; }
        Text(RawId({Scheme, Group, Name, Target}), Value, true);
    }

    bool Fields::Dimensions(qint64 Width, qint64 Height, Input&)
    {
        // These are scalar metadata. Pixel budgets apply at decode/allocation.
        if (Width <= 0 || Height <= 0) return false;
        Add("tag.photo.width", {Width});
        Add("tag.photo.height", {Height});
        return true;
    }

    namespace {
        struct Provider {
            ProviderInfo info_;
            QString engine_, groups_;
            int priority_, cost_;
            Reader read_;
            bool accepts(const QString& Ext) const { return Ext.isEmpty() || info_.Accepts(Ext); }
        };

        const Provider Providers[] = {
            {Audio, "TagLib", "audio", 100, 1, AudioTagLib},
            {Wic, "WIC", "photo", 95, 0, ImageWic},
            {Heif, "ExifTool", "photo", 95, 0, ImageHeif},
            {Raw, "sidecar", "photo", 95, 1, RawLibRaw},
            {XmpReader, "XMPToolkit", "photo", 95, 0, XmpSidecar},
            {Tiny, "ExifTool", "photo", 90, 0, ImageTinyExif},
            {Video, "", "video", 80, 1, VideoMediaInfo}
        };
    }

    QJsonArray Descriptors(const QString& Format)
    {
        QJsonArray List;
        for (const auto& P : Providers) {
            if (!P.accepts(Format)) continue;
            QJsonArray Keys;
            for (const auto& F : Schema) {
                const auto Id = QString::fromUtf8(F.id_.data(), F.id_.size());
                const bool Common = QStringList{"tag.title","tag.comment","tag.rating","tag.keywords","tag.copyright"}.contains(Id);
                const auto Group = Id.startsWith("tag.photo.") ? "photo" : Id.startsWith("tag.video.") ? "video" : "audio";
                if (P.read_==AudioTagLib && !Format.isEmpty() && !Common) {
                    if (Video.Accepts(Format) && QString(Group)!="video" && Id!="tag.year" && Id!="tag.genre") continue;
                    if (!Video.Accepts(Format) && QString(Group)=="video") continue;
                }
                if (!Common && Group != P.groups_ && !(P.groups_ == "audio" && QString(Group) == "video" && !F.technical_)
                    && !(P.groups_ == "photo" && Id == "tag.artist")) continue;
                const bool Writable = !F.technical_ && !P.engine_.isEmpty() && Format != "webm"
                    && !(P.read_ == ImageTinyExif && Format != "webp");
                Keys.append(QJsonObject{{"id", Id}, {"type", int(F.type_)}, {"multiple", F.multiple_},
                    {"writable", Writable}, {"cost", P.cost_}, {"lifetime", "revision"}});
            }
            List.append(QJsonObject{{"id", P.info_.id_}, {"version", P.info_.version_}, {"priority", P.priority_},
                {"extensions", QJsonArray::fromStringList(QString::fromLatin1(P.info_.extensions_).split(' '))}, {"engine", P.engine_},
                {"fields", Keys}, {"readOnly", QJsonArray{"webm"}}});
        }
        return List;
    }

    // Top-level box lengths let us jump over mdat even when moov is last.
    // Fragment sample tables are not required for stream and tag metadata.
    Movie MovieBox(Input& Source)
    {
        for (qint64 At=0, I=0; At<=Source.Size()-8 && I<512; ++I) {
            const auto Box = Source.Bytes(At,16);
            if (Box.size()<8) break;
            quint64 Size = qFromBigEndian<quint32>(Box.data());
            if (Size==1) {
                if (Box.size()<16) break;
                Size = qFromBigEndian<quint64>(Box.data()+8);
                if (Size<16) break;
            }
            if (!Size) Size = Source.Size()-At;
            if (Size<8 || Size>quint64(Source.Size()-At)) break;
            if (Box.mid(4,4)=="moov") return {At,At+qint64(Size)};
            At += qint64(Size);
        }
        return {};
    }

    static bool matches(Input& Source, const QString& Ext, const QByteArray& B)
    {
        if (B.size()<4) return false;
        const auto Invalid = [&] { Source.Fail(); return Source.Reject("length"); };
        if (Ext == "mp3") {
            if (!B.startsWith("ID3")) return false;
            if (B.size() < 10) return Invalid();
            int Size = 0;
            for (int I = 6; I < 10; ++I) {
                if (uchar(B[I]) >= 128) return Invalid();
                Size = Size * 128 + B[I];
            }
            return Size + 10 <= Source.Size() || Invalid();
        }
        if (Ext == "jpg" || Ext == "jpeg") return B.startsWith("\xff\xd8\xff");
        if (Ext == "png") return B.startsWith("\x89PNG\r\n\x1a\n") && B.mid(12,4) == "IHDR";
        if (Ext == "flac") return B.startsWith("fLaC") || B.startsWith("ID3");
        if (Ext == "wv") return B.startsWith("wvpk");
        if (Ext == "ape") return B.startsWith("MAC ");
        if (Ext == "dsf") return B.startsWith("DSD ");
        if (Ext == "dff") return B.startsWith("FRM8");
        if (Ext == "aif" || Ext == "aiff") return B.startsWith("FORM");
        if (Ext == "ogg" || Ext == "opus") return B.startsWith("OggS");
        if (Ext == "mkv" || Ext == "webm") return B.startsWith("\x1a\x45\xdf\xa3");
        if (Ext == "wmv" || Ext == "wma") return B.startsWith("\x30\x26\xb2\x75");
        if (Ext == "ts") return B[0] == 0x47 && Source.Bytes(188, 1) == "G";
        if (Ext == "xmp") return B.trimmed().startsWith('<') || B.startsWith("\xef\xbb\xbf");
        if (Ext == "tiff" || Ext == "tif" || Ext == "dng" || Ext == "nef" || Ext == "arw")
            return B.first(4) == QByteArrayView("II*\0",4) || B.first(4) == QByteArrayView("MM\0*",4);
        if (Ext == "avi" || Ext == "wav" || Ext == "webp")
            return B.startsWith("RIFF") && B.mid(8,4) == (Ext == "avi" ? "AVI " : Ext == "wav" ? "WAVE" : "WEBP");
        const auto Box = B.mid(4,4);
        const bool Movie = Ext=="mov" || Ext=="mp4" || Ext=="m4v" || Ext=="m4a";
        if (Box!="ftyp" && !(Movie && (Box=="moov" || Box=="mdat" || Box=="wide" || Box=="free" || Box=="skip"))) return false;
        const auto Length = qFromBigEndian<quint32>(B.data());
        return (Length<=Source.Size() && (Length==0 || Length==1 || Length>=8)) || Invalid();
    }

    namespace {
        // MPEG Layer III. VBR can change the bitrate between consecutive frames,
        // but the version, layer and sample rate must agree.
        int frameLength(const char* P)
        {
            const auto H = qFromBigEndian<quint32>(P);
            const int Version = (H>>19)&3, Rate = (H>>10)&3, Bitrate = (H>>12)&15;
            if ((H&0xffe60000u)!=0xffe20000u || Version==1 || Rate==3 || !Bitrate || Bitrate==15) return 0;
            constexpr int Rates[] = {44100,48000,32000};
            constexpr int Mpeg1[] = {0,32,40,48,56,64,80,96,112,128,160,192,224,256,320};
            constexpr int Mpeg2[] = {0,8,16,24,32,40,48,56,64,80,96,112,128,144,160};
            const auto Hz = Rates[Rate] >> (Version==3 ? 0 : Version==2 ? 1 : 2);
            return (Version==3 ? 144000*Mpeg1[Bitrate] : 72000*Mpeg2[Bitrate])/Hz + ((H>>9)&1);
        }

        bool mp3Frames(const QByteArray& Head)
        {
            for (int I=0; I+4<=Head.size(); ++I) {
                const auto* P = Head.constData()+I;
                if (uchar(*P)!=255) continue;
                const auto N = frameLength(P);
                if (N && I+N+4<=Head.size() && frameLength(P+N)
                    && ((qFromBigEndian<quint32>(P)^qFromBigEndian<quint32>(P+N))&0x001e0c00u)==0)
                    return true;
            }
            return false;
        }

        bool mp3Footer(Input& Source)
        {
            if (Source.Size()>=128 && Source.Bytes(Source.Size()-128,3)=="TAG") return true;
            if (Source.Size()<32) return false;
            const auto Footer = Source.Bytes(Source.Size()-32,32);
            if (Footer.size()!=32 || !Footer.startsWith("APETAGEX")) return false;
            const auto Version = qFromLittleEndian<quint32>(Footer.data()+8);
            const auto Size = qFromLittleEndian<quint32>(Footer.data()+12);
            return (Version==1000 || Version==2000) && Size>=32 && Size<=Source.Size();
        }

        QString sniff(const QByteArray& B)
        {
            if (B.startsWith("ID3")) return "mp3";
            if (B.startsWith("fLaC")) return "flac";
            if (B.startsWith("wvpk")) return "wv";
            if (B.startsWith("MAC ")) return "ape";
            if (B.startsWith("DSD ")) return "dsf";
            if (B.startsWith("FRM8")) return "dff";
            if (B.startsWith("FORM")) return "aiff";
            if (B.startsWith("OggS")) return B.left(128).contains("OpusHead") ? "opus" : "ogg";
            if (B.startsWith("\x1a\x45\xdf\xa3")) return B.left(256).contains("webm") ? "webm" : "mkv";
            if (B.startsWith("\x30\x26\xb2\x75")) return "wmv";
            if (B.startsWith("\xff\xd8\xff")) return "jpg";
            if (B.startsWith("\x89PNG\r\n\x1a\n")) return "png";
            if (B.startsWith("RIFF")) {
                const auto Kind = B.mid(8,4);
                if (Kind=="AVI ") return "avi";
                if (Kind=="WAVE") return "wav";
                if (Kind=="WEBP") return "webp";
            }
            if (B.startsWith(QByteArray("II*\0",4)) || B.startsWith(QByteArray("MM\0*",4))) return "tiff";
            const auto Box = B.mid(4,4);
            if (Box=="ftyp") {
                const auto Brand = B.mid(8,4);
                if (Brand=="avif" || Brand=="avis") return "avif";
                if (Brand=="heic" || Brand=="heix" || Brand=="hevc" || Brand=="hevx") return "heic";
                if (Brand=="mif1" || Brand=="msf1") return "heif";
                if (Brand=="crx ") return "cr3";
                if (Brand=="M4A " || Brand=="M4B ") return "m4a";
                if (Brand=="qt  ") return "mov";
                return "mp4";
            }
            if (Box=="moov" || Box=="mdat" || Box=="wide" || Box=="free" || Box=="skip") return "mov";
            if (B.size()>376 && B[0]=='G' && B[188]=='G' && B[376]=='G') return "ts";
            if (B.left(512).contains("<x:xmpmeta")) return "xmp";
            return {};
        }
    }

    QString Detect(Input& Source, const QString& Ext)
    {
        const auto B = Source.Bytes(0,32);
        if (B.size()>=8 && qFromBigEndian<quint32>(B.data())==0x00051607 &&
            B[4]==0 && (B[5]==1 || B[5]==2) && B[6]==0 && B[7]==0) {
            Source.Reject("appledouble");
            return {};
        }
        if (matches(Source,Ext,B)) return Ext;
        if (Source.Status()) return {};
        const auto Head = Source.Bytes(0,65536);
        auto Actual = sniff(Head);
        if (Actual.isEmpty() && mp3Frames(Head)) return "mp3";
        // APE and ID3v1 are shared across containers. A footer can justify
        // tag-only reading of .mp3, not changing an unknown file into MPEG.
        if (Actual.isEmpty() && Ext=="mp3" && mp3Footer(Source)) {
            Source.SetFooterOnly();
            return "mp3";
        }
        if (!Actual.isEmpty() && Actual!=Ext && matches(Source,Actual,B)) return Actual;
        if (Source.Status()) return {};
        if (!Head.isEmpty() && std::all_of(Head.begin(),Head.end(),[](char C){ return !C; }))
            Source.Reject("zero");
        else if (Head.startsWith("\xff\xfe") || Head.startsWith("\xfe\xff") ||
            (!Head.isEmpty() && std::all_of(Head.begin(),Head.end(),[](uchar C){
                return C>=32 || C=='\t' || C=='\n' || C=='\r' || C=='\f';
            }))) Source.Reject("text");
        else Source.Reject("binary");
        return {};
    }

    bool Collect(Input& Source, const QString& Ext, Fields& Out)
    {
        bool Ok = false;
        for (const auto& P : Providers) {
            if (!P.accepts(Ext)) continue;
            if (Source.Status()) return false;
#ifdef HC_TAG_METRICS
            if (Source.Measure(P.info_.id_,[&] { return P.read_(Source, Ext, Out); })) Ok = true;
#else
            if (P.read_(Source, Ext, Out)) Ok = true;
#endif
            else if (P.read_ != AudioTagLib && P.read_ != ImageTinyExif) return false;
        }
        return Ok;
    }
}
