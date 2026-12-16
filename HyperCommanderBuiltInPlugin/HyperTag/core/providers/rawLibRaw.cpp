#include "stdafx.h"
#include "providers.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
#include <libraw/libraw.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::tag
{
    namespace {
        // Classic TIFF offsets in DNG are relative to the file start. Inspect
        // only IFD0 and its SubIFDs. A thumbnail's size is never the raw size.
        bool dngMetadata(Input& Source, Fields& Out)
        {
            const auto Header = Source.Bytes(0,8);
            if (Header.size()!=8) return false;
            const bool Little = Header[0]=='I';
            const auto U16 = [Little](const char* P) { return Little ? qFromLittleEndian<quint16>(P) : qFromBigEndian<quint16>(P); };
            const auto U32 = [Little](const char* P) { return Little ? qFromLittleEndian<quint32>(P) : qFromBigEndian<quint32>(P); };
            QList<quint32> Offsets{U32(Header.data()+4)};
            bool Version = false;
            for (int Index=0; Index<Offsets.size(); ++Index) {
                const qint64 At = Offsets[Index];
                const auto Count = Source.Bytes(At,2);
                if (Count.size()!=2) continue;
                const auto N = U16(Count.data());
                if (!N || N>4096) continue;
                const auto Table = Source.Bytes(At+2,N*12+4);
                if (Table.size()!=N*12+4) continue;
                quint32 Kind = UINT32_MAX, Width = 0, Height = 0;
                qint64 Crop[2]{};
                for (int I=0; I<N; ++I) {
                    const auto* P = Table.data()+12*I;
                    const auto Id = U16(P), Type = U16(P+2);
                    const auto Items = U32(P+4), Value = U32(P+8);
                    if (!Index && Id==50706 && Type==1 && Items==4 && P[8]==1) Version = true;
                    if (!Index && Id==330 && (Type==4 || Type==13) && Items && Items<=64) {
                        const auto Children = Items==1 ? QByteArray(P+8,4) : Source.Bytes(Value,4*Items);
                        if (Children.size()!=4*Items) continue;
                        for (quint32 J=0; J<Items && Offsets.size()<=64; ++J) {
                            const auto Child = U32(Children.data()+4*J);
                            if (Child && !Offsets.contains(Child)) Offsets.append(Child);
                        }
                    }
                    if (Items==1 && (Type==3 || Type==4)) {
                        const auto V = Type==3 ? U16(P+8) : Value;
                        if (Id==254) Kind = V;
                        if (Id==256) Width = V;
                        if (Id==257) Height = V;
                    }
                    if (Id==50720 && Items==2 && (Type==3 || Type==4 || Type==5)) {
                        const int Bytes = Type==3 ? 4 : Type==4 ? 8 : 16;
                        const auto Data = Bytes==4 ? QByteArray(P+8,4) : Source.Bytes(Value,Bytes);
                        if (Data.size()!=Bytes) continue;
                        for (int J=0; J<2; ++J) {
                            const auto* Part = Data.data()+J*Bytes/2;
                            const auto Denominator = Type==5 ? U32(Part+4) : 1u;
                            const auto Numerator = Type==3 ? U16(Part) : U32(Part);
                            if (Denominator) Crop[J] = qRound64(double(Numerator)/Denominator);
                        }
                    }
                }
                if (!Version) return false;
                if (Kind!=0 || !Width || !Height) continue;
                if (Crop[0]>0 && Crop[1]>0 && Crop[0]<=Width && Crop[1]<=Height)
                    return Out.Dimensions(Crop[0],Crop[1],Source);
                return Out.Dimensions(Width,Height,Source);
            }
            return Version;
        }

        class RawStream final : public LibRaw_abstract_datastream {
        public:
            explicit RawStream(Input& Source) : source_(Source) {}
            int valid() override { return !source_.LastError(); }
            INT64 tell() override { return at_; }
            INT64 size() override { return source_.Size(); }
            int eof() override { return at_ >= size() || !valid(); }
            int seek(INT64 Offset, int From) override
            {
                const auto Base = From == SEEK_SET ? 0 : From == SEEK_CUR ? at_ : size();
                if (Offset < -Base || Offset > size()-Base) return -1;
                at_ = Base+Offset;
                return 0;
            }
            int read(void* Dest, size_t Unit, size_t Count) override
            {
                if (!Unit || Count > INT_MAX/Unit || eof()) return 0;
                const auto N = source_.ReadAt(at_,static_cast<char*>(Dest),Unit*Count);
                if (N <= 0) return 0;
                at_ += N;
                return int(N/Unit);
            }
            int get_char() override { unsigned char C; return read(&C,1,1) ? C : -1; }
            char* gets(char* Dest, int Count) override
            {
                int I = 0;
                while (I+1 < Count && read(Dest+I,1,1)) if (Dest[I++] == '\n') break;
                if (!I) return nullptr;
                Dest[I] = 0;
                return Dest;
            }
            int scanf_one(const char* Format, void* Value) override
            {
                const auto Data = source_.Bytes(at_,256);
                if (Data.isEmpty()) return -1;
                LibRaw_buffer_datastream Buffer(Data.data(),Data.size());
                const int N = Buffer.scanf_one(Format,Value);
                at_ += Buffer.tell();
                return N;
            }
        private:
            Input& source_;
            qint64 at_ = 0;
        };
    }

    bool RawLibRaw(Input& Source, const QString& Format, Fields& Out)
    {
        const bool Dng = Format=="dng" && dngMetadata(Source,Out);
        if (Source.Status()) return false;
        RawStream Stream(Source);
        auto Raw = std::make_unique<LibRaw>();
        const auto Status = Raw->open_datastream(&Stream);
        if (!Source.Status() && (Status == LIBRAW_TOO_BIG || Status == LIBRAW_FILE_UNSUPPORTED)) {
            if (Dng) {
                ImageWic(Source,Format,Out);
                return !Source.Status();
            }
            Source.Fail(HC_TAG_UNSUPPORTED);
        }
        if (Status != LIBRAW_SUCCESS || Source.Status()) return Source.Reject("raw"+QByteArray::number(int(Status)));
        const auto& D = Raw->imgdata;
        const auto Make = QString::fromUtf8(D.idata.make).trimmed();
        auto Model = QString::fromUtf8(D.idata.model).trimmed();
        if (!Make.isEmpty() && !Model.startsWith(Make,Qt::CaseInsensitive)) Model.prepend(Make + " ");
        Out.Text("tag.photo.camera",Model.trimmed());
        Out.Text("tag.photo.lens",QString::fromUtf8(D.lens.Lens));
        Out.Raw("exif","Model",QString::fromUtf8(D.idata.model),"Image");
        if (D.other.iso_speed > 0 && D.other.iso_speed < INT_MAX) Out.Add("tag.photo.iso",{qint64(D.other.iso_speed)});
        if (D.other.shutter > 0) Out.Add("tag.photo.exposure",{double(D.other.shutter)});
        if (D.other.focal_len > 0) Out.Add("tag.photo.focal",{double(D.other.focal_len)});
        if (D.other.timestamp > 0) Out.Add("tag.photo.taken",{QDateTime::fromSecsSinceEpoch(D.other.timestamp)});
        if (D.sizes.flip == 3 || D.sizes.flip == 5 || D.sizes.flip == 6)
            Out.Add("tag.photo.orientation",{qint64(D.sizes.flip == 5 ? 8 : D.sizes.flip)});
        return Format=="dng" || Out.Dimensions(D.sizes.raw_width,D.sizes.raw_height,Source);
    }
}
