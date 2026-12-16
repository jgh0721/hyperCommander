#include "stdafx.h"
#include "providers.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
#include <wincodec.h>
#include <wrl/client.h>
#include <propvarutil.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::tag
{
    namespace {
        using Microsoft::WRL::ComPtr;

        class ImageStream final : public IStream {
        public:
            explicit ImageStream(Input& Source) : source_(Source) {}
            HRESULT STDMETHODCALLTYPE QueryInterface(REFIID Id, void** Object) override
            {
                if (!Object) return E_POINTER;
                *Object = nullptr;
                if (Id != IID_IUnknown && Id != IID_ISequentialStream && Id != IID_IStream) return E_NOINTERFACE;
                *Object = static_cast<IStream*>(this);
                AddRef();
                return S_OK;
            }
            ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
            ULONG STDMETHODCALLTYPE Release() override
            {
                const auto Left = --refs_;
                if (!Left) delete this;
                return Left;
            }
            HRESULT STDMETHODCALLTYPE Read(void* Data, ULONG Count, ULONG* Actual) override
            {
                const auto N = source_.ReadAt(at_, static_cast<char*>(Data), Count);
                if (Actual) *Actual = ULONG(qMax(0LL,N));
                if (N < 0) return STG_E_READFAULT;
                at_ += N;
                return N == Count ? S_OK : S_FALSE;
            }
            HRESULT STDMETHODCALLTYPE Seek(LARGE_INTEGER Delta, DWORD From, ULARGE_INTEGER* New) override
            {
                if (From > STREAM_SEEK_END) return STG_E_INVALIDFUNCTION;
                const auto Base = From == STREAM_SEEK_SET ? 0 : From == STREAM_SEEK_CUR ? at_ : source_.Size();
                if (Delta.QuadPart < -Base || Delta.QuadPart > INT64_MAX - Base) return STG_E_SEEKERROR;
                at_ = Base + Delta.QuadPart;
                if (New) New->QuadPart = at_;
                return S_OK;
            }
            HRESULT STDMETHODCALLTYPE Stat(STATSTG* Stat, DWORD) override
            {
                if (!Stat) return E_POINTER;
                *Stat = {};
                Stat->type = STGTY_STREAM;
                Stat->cbSize.QuadPart = source_.Size();
                return S_OK;
            }
            HRESULT STDMETHODCALLTYPE Clone(IStream** Other) override
            {
                if (!Other) return E_POINTER;
                auto* Stream = new (std::nothrow) ImageStream(source_);
                if (!Stream) return E_OUTOFMEMORY;
                Stream->at_ = at_;
                *Other = Stream;
                return S_OK;
            }
            HRESULT STDMETHODCALLTYPE Write(const void*,ULONG,ULONG*) override { return STG_E_ACCESSDENIED; }
            HRESULT STDMETHODCALLTYPE SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
            HRESULT STDMETHODCALLTYPE CopyTo(IStream*,ULARGE_INTEGER,ULARGE_INTEGER*,ULARGE_INTEGER*) override { return E_NOTIMPL; }
            HRESULT STDMETHODCALLTYPE Commit(DWORD) override { return E_NOTIMPL; }
            HRESULT STDMETHODCALLTYPE Revert() override { return E_NOTIMPL; }
            HRESULT STDMETHODCALLTYPE LockRegion(ULARGE_INTEGER,ULARGE_INTEGER,DWORD) override { return E_NOTIMPL; }
            HRESULT STDMETHODCALLTYPE UnlockRegion(ULARGE_INTEGER,ULARGE_INTEGER,DWORD) override { return E_NOTIMPL; }
        private:
            std::atomic<ULONG> refs_{1};
            Input& source_;
            qint64 at_ = 0;
        };
    }

    // WIC rejects some TIFF encodings even though their IFD is readable.
    static bool tiffSize(Input& Source, Fields& Out)
    {
        const auto Header = Source.Bytes(0,8);
        if (Header.size() != 8) return false;
        const bool Le = Header[0] == 'I';
        const auto U16 = [Le](const char* P) { return Le ? qFromLittleEndian<quint16>(P) : qFromBigEndian<quint16>(P); };
        const auto U32 = [Le](const char* P) { return Le ? qFromLittleEndian<quint32>(P) : qFromBigEndian<quint32>(P); };
        const qint64 At = U32(Header.data()+4);
        const auto Size = Source.Bytes(At,2);
        if (Size.size() != 2) return false;
        const int N = U16(Size.data());
        if (!N || N > 4096) return false;
        const auto Table = Source.Bytes(At+2,N*12+4);
        if (Table.size() != N*12+4 || U32(Table.data()+N*12) == At) return false;
        quint32 W = 0, H = 0;
        for (int I = 0; I < N; ++I) {
            const auto* P = Table.data()+12*I;
            if (U16(P)==700 && U16(P+2)==1 && U32(P+4)>4 && U32(P+4)<=(2<<20) &&
                qint64(U32(P+8))+U32(P+4)<=Source.Size())
                Xmp(Source.Bytes(U32(P+8),U32(P+4)),Out);
            if (U32(P+4) != 1 || (U16(P+2) != 3 && U16(P+2) != 4)) continue;
            const auto Value = U16(P+2) == 3 ? U16(P+8) : U32(P+8);
            if (U16(P) == 256) W = Value;
            if (U16(P) == 257) H = Value;
            if (U16(P) == 274 && Value > 0 && Value <= 8) Out.Add("tag.photo.orientation",{qint64(Value)});
        }
        return Out.Dimensions(W,H,Source);
    }

    bool ImageWic(Input& Source, const QString& Format, Fields& Out)
    {
        const bool Png = Format == "png", Tiff = Format.startsWith("tif") || Format=="dng";
        // DNG uses only the primary IFD dimensions from rawLibRaw.
        if (Png) {
            const auto Header = Source.Bytes(16, 8);
            if (Header.size() != 8 || !Out.Dimensions(qFromBigEndian<quint32>(Header.data()),
                qFromBigEndian<quint32>(Header.data()+4), Source)) return false;
        }
        if (Tiff && Format!="dng" && !tiffSize(Source,Out)) return false;
        ComPtr<IStream> Stream;
        Stream.Attach(new ImageStream(Source));
        ComPtr<IWICBitmapDecoder> Decoder;
        const auto& Id = Png ? CLSID_WICPngDecoder : Tiff ? CLSID_WICTiffDecoder : CLSID_WICJpegDecoder;
        if (FAILED(CoCreateInstance(Id, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Decoder)))
            || FAILED(Decoder->Initialize(Stream.Get(), WICDecodeMetadataCacheOnDemand))) return Tiff && Format!="dng" && tiffSize(Source,Out);
        ComPtr<IWICBitmapFrameDecode> Frame;
        UINT W = 0, H = 0;
        if (FAILED(Decoder->GetFrame(0, &Frame)) || FAILED(Frame->GetSize(&W,&H))) return Tiff && Format!="dng" && tiffSize(Source,Out);
        if (Format!="dng" && !Out.Dimensions(W,H,Source)) return false;
        ComPtr<IWICMetadataQueryReader> Meta;
        if (FAILED(Frame->GetMetadataQueryReader(&Meta))) return true;
        const auto Query = [&](const QString& Path) {
            PROPVARIANT V{};
            QString Result;
            if (SUCCEEDED(Meta->GetMetadataByName(Path.toStdWString().c_str(), &V))) {
                if (V.vt == VT_LPSTR) Result = QString::fromLatin1(V.pszVal);
                else if (V.vt == VT_LPWSTR) Result = QString::fromWCharArray(V.pwszVal);
                else if (V.vt == VT_UI2) Result = QString::number(V.uiVal);
                else if (V.vt == VT_UI4) Result = QString::number(V.ulVal);
                else if (V.vt == VT_UI8 && V.uhVal.HighPart) Result = QString::number(double(V.uhVal.LowPart)/V.uhVal.HighPart,'g',14);
            }
            PropVariantClear(&V);
            return Result;
        };
        if (Png) {
            // WIC exposes tEXt only. Read the uncompressed default-language
            // iTXt form without decoding pixels or reading IDAT payloads.
            QHash<QString,QString> International;
            for (qint64 At=8; At<=Source.Size()-12;) {
                const auto H=Source.Bytes(At,8);
                if (H.size()!=8) return false;
                const qint64 Size=qFromBigEndian<quint32>(H.data());
                if (Size>Source.Size()-At-12) return false;
                if (H.endsWith("IEND")) break;
                if (H.endsWith("tEXt") && Size>=2 && Size<=65536) {
                    const auto Body=Source.Bytes(At+8,Size);
                    const auto End=Body.indexOf(char(0));
                    if (End>0 && End<=79)
                        International.insert(QString::fromLatin1(Body.first(End)),QString::fromLatin1(Body.mid(End+1)));
                }
                if (H.endsWith("iTXt") && Size>=6 && Size<=65536) {
                    const auto Body=Source.Bytes(At+8,Size);
                    const auto End=Body.indexOf(char(0));
                    if (End>0 && End<=79 && Body.mid(End,5)==QByteArray(5,0))
                        International.insert(QString::fromLatin1(Body.first(End)),QString::fromUtf8(Body.mid(End+5)));
                }
                At+=12+Size;
            }
            const auto Packet=International.value("XML:com.adobe.xmp");
            if (!Packet.isEmpty()) Xmp(Packet.toUtf8(),Out);
            for (auto Name : {"Title","Description","Copyright","Author","Comment"}) {
                const auto Value = International.value(Name,Query("/tEXt/" + QString::fromLatin1(Name)));
                Out.Raw("png", Name, Value);
                Out.Text(QString(Name) == "Title" ? "tag.title" : QString(Name) == "Copyright" ? "tag.copyright"
                    : QString(Name) == "Author" ? "tag.artist" : "tag.comment", Value);
            }
            return true;
        }
        const QString Root = Tiff ? "/ifd" : "/app1/ifd";
        const auto Read = [&](int Id, const QString& Name) {
            const bool Photo = Id > 33000 && Id != 33432;
            const auto Value = Query(Root + (Photo ? "/exif" : "") + "/{ushort=" + QString::number(Id) + "}");
            Out.Raw("exif", Name, Value, Photo ? "Photo" : "Image");
            return Value;
        };
        Read(271, "Make");
        Out.Text("tag.photo.camera", Read(272,"Model"));
        Out.Text("tag.comment", Read(270,"ImageDescription"));
        Out.Text("tag.copyright", Read(33432,"Copyright"));
        Out.Text("tag.photo.lens", Read(42036,"LensModel"));
        const auto Taken = QDateTime::fromString(Read(36867,"DateTimeOriginal"),"yyyy:MM:dd HH:mm:ss");
        if (Taken.isValid()) Out.Add("tag.photo.taken",{Taken});
        const auto Rotation = Read(274,"Orientation").toLongLong();
        if (Rotation >= 1 && Rotation <= 8) Out.Add("tag.photo.orientation",{Rotation});
        const auto Iso = Read(34855,"ISOSpeedRatings").toLongLong();
        if (Iso) Out.Add("tag.photo.iso",{Iso});
        const auto Exposure = Read(33434,"ExposureTime").toDouble();
        const auto Focal = Read(37386,"FocalLength").toDouble();
        if (Exposure > 0) Out.Add("tag.photo.exposure",{Exposure});
        if (Focal > 0) Out.Add("tag.photo.focal",{Focal});
        return true;
    }
}
