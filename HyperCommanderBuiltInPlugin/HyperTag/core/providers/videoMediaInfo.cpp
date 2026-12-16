#include "stdafx.h"
#include "providers.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
#include <MediaInfo/MediaInfo.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::tag
{
    namespace {
        // A long recording can have several MiB of offsets and sample sizes per
        // track. Feed MediaInfo a metadata-only view, keeping the original
        // headers, stream descriptions, edit lists, language and user data.
        // TagLib reads the original, including its item lists and artwork.
        bool appendBoxes(Input& Source, QByteArray& View, qint64 At, qint64 End, int Depth)
        {
            if (Depth>5) return false;
            while (At<End) {
                if (End-At<8) return false;
                const auto Header = Source.Bytes(At,qMin(16LL,End-At));
                if (Header.size()<8) return false;
                const auto Type = Header.mid(4,4);
                quint64 Size = qFromBigEndian<quint32>(Header.data());
                const int Prefix = Size==1 ? 16 : 8;
                if (Prefix==16) {
                    if (Header.size()<16) return false;
                    Size = qFromBigEndian<quint64>(Header.data()+8);
                } else if (!Size) Size = End-At;
                if (Size<quint64(Prefix) || Size>quint64(End-At)) return false;
                const auto Next = At+qint64(Size);
                if (Type=="moov" || Type=="trak" || Type=="mdia" || Type=="minf" || Type=="stbl") {
                    const auto Start = View.size();
                    View.append(Header.constData(),8);
                    if (!appendBoxes(Source,View,At+Prefix,Next,Depth+1)) return false;
                    qToBigEndian<quint32>(quint32(View.size()-Start),View.data()+Start);
                } else if (Type!="free" && Type!="skip" && Type!="stco" && Type!="co64" && Type!="stsc"
                    && Type!="stsz" && Type!="stz2" && Type!="ctts" && Type!="stss" && Type!="sdtp"
                    && !(Type=="stts" && Size>1024*1024)) {
                    const auto Bytes = Source.Bytes(At,qint64(Size));
                    if (Bytes.size()!=qint64(Size)) return false;
                    View.append(Bytes);
                }
                At = Next;
            }
            return true;
        }
    }

    bool VideoMediaInfo(Input& Source, const QString& Format, Fields& Out)
    {
        using namespace MediaInfoLib;
        MediaInfo Media;
        // At nonzero speed Matroska can sample hundreds of blocks per stream
        // before following SeekHead. Large frames exhaust the shared read budget.
        const bool Matroska = Format == "mkv" || Format == "webm";
        const bool Large = Source.Size()>meta::limits::IndexReadBytes;
        const auto MovieInfo = Large && (Format=="mp4" || Format=="m4v" || Format=="mov") ? MovieBox(Source) : Movie{};
        qint64 AsfEnd = 0;
        if (Large && Format=="wmv") {
            const auto Bytes = Source.Bytes(16,8);
            if (Bytes.size()!=8) return false;
            const auto Size = qFromLittleEndian<quint64>(Bytes.data());
            if (Size>=30 && Size<=quint64(Source.Size())) AsfEnd = qint64(Size);
        }
        const bool Fast = Matroska || AsfEnd || MovieInfo.end_ || Format == "avi" || Format == "ts";
        Media.Option(L"ParseSpeed", Fast ? L"0" : L"0.2");
        // MPEG-TS otherwise permits a 64 MiB scan at each end of the file.
        if (Format == "ts") Media.Option(L"MpegTs_MaximumOffset", L"2097152");
        Media.Option(L"Internet", L"No");
        QByteArray View;
        if (MovieInfo.end_-MovieInfo.begin_>4*1024*1024) {
            const auto Header = Source.Bytes(0,8);
            if (Header.size()==8 && Header.mid(4)=="ftyp") {
                const auto Size = qFromBigEndian<quint32>(Header.data());
                if (Size>=8 && Size<=65536) View = Source.Bytes(0,Size);
            }
            if (!appendBoxes(Source,View,MovieInfo.begin_,MovieInfo.end_,0)) return Source.Reject("moov-box");
        }
        Media.Open_Buffer_Init(View.isEmpty() ? Source.Size() : View.size(), 0);
        qint64 At = 0, Read = 0;
        while (At < Source.Size()) {
            const auto Data = View.isEmpty() ? Source.Bytes(At, 65536) : View;
            if (Data.isEmpty()) return Source.Reject(!MovieInfo.end_ ? "no-moov" :
                MovieInfo.end_-MovieInfo.begin_>4*1024*1024 ? "large-moov" : "payload");
            const auto State = Media.Open_Buffer_Continue(reinterpret_cast<const unsigned char*>(Data.data()), Data.size());
            Read += Data.size();
            if (!View.isEmpty() || (State & 8)) break;
            // OpenDML can probe up to 300 payload packets for each stream. Once
            // AVI has been accepted, finalize from the headers and sampled data.
            if (Format == "avi" && Source.Size() > meta::limits::IndexReadBytes
                && (State & 1) && Read >= 2*1024*1024) break;
            const auto End = At+Data.size();
            // ASF stores stream properties, duration and descriptive objects in
            // its header. Matroska's separate TagLib pass follows SeekHead to
            // Tags. Stop probing Cluster frames once the tracks are known.
            if (State & 1) {
                if (AsfEnd && End>=AsfEnd) break;
                if (MovieInfo.end_ && At<MovieInfo.end_ && End>=MovieInfo.end_) break;
                if (Large && Matroska && Read>=1024*1024 && Media.Count_Get(Stream_Video)>0) break;
            }
            auto Seek = Media.Open_Buffer_Continue_GoTo_Get();
            if (MovieInfo.begin_>=End && (Seek==UINT64_MAX || Seek>quint64(MovieInfo.begin_)))
                Seek = quint64(MovieInfo.begin_);
            if (Seek == UINT64_MAX) At += Data.size();
            else {
                if (Seek > quint64(Source.Size()) || Seek == At) return Source.Reject("seek");
                At = qint64(Seek);
                Media.Open_Buffer_Init(Source.Size(), At);
            }
        }
        Media.Open_Buffer_Finalize();
        const auto Get = [&](stream_t Stream, const wchar_t* Name, size_t Index = 0) {
            return QString::fromStdWString(Media.Get(Stream, Index, Name));
        };
        const auto Width = Get(Stream_Video,L"Width").toLongLong();
        const auto Height = Get(Stream_Video,L"Height").toLongLong();
        if (Width>0 && Height>0) {
            Out.Add("tag.video.width", {Width});
            Out.Add("tag.video.height", {Height});
        } else if (Media.Count_Get(Stream_Video)) {
            return Source.Reject("dimensions");
        } else if (!Media.Count_Get(Stream_Audio)) {
            return Source.Reject("no-tracks");
        }
        bool Ok = false;
        const auto Duration = Get(Stream_General,L"Duration").toDouble(&Ok);
        if (Ok && Duration >= 0 && Duration < double(INT64_MAX)) Out.Add("tag.video.duration", {qRound64(Duration)});
        Out.Text("tag.video.codec", Get(Stream_Video,L"Format"));
        Out.Text("tag.title", Get(Stream_General,L"Title"));
        Out.Text("tag.comment", Get(Stream_General,L"Comment"));
        Out.Text("tag.video.show", Get(Stream_General,L"Collection"));
        for (const auto Type : {Stream_Audio, Stream_Text}) {
            const auto Count = Media.Count_Get(Type);
            for (size_t I = 0; I < Count && I < meta::limits::Fields; ++I)
                Out.Text(Type == Stream_Audio ? "tag.video.audioTracks" : "tag.video.subtitles",
                    (Get(Type,L"Format",I) + " " + Get(Type,L"Language",I)).trimmed(), true);
        }
        for (const auto Name : {L"Format", L"Encoded_Application", L"Duration", L"Title", L"Comment"})
            Out.Raw("mediainfo", "General." + QString::fromWCharArray(Name), Get(Stream_General, Name));
        return !Source.Status();
    }
}
