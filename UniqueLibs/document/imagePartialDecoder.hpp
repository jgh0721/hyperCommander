#pragma once
#include "imageResolution.hpp"
#include <QBuffer>
#include "imagePngPreview.hpp"
#include "imageJpegStructure.hpp"
#include <QCoreApplication>
#include <QLibrary>
#include <QImageReader>
#include <QElapsedTimer>
#include "imagePerformance.hpp"
#include "cmake/JpegXl/jxlPreview.hpp"
#include <functional>
#include <algorithm>
#include <memory>

namespace hc::document
{
    // Preview pixels are provisional and never enter the decoded-source cache.
    class ImagePartialDecoder
    {
    public:
        explicit ImagePartialDecoder(QSize Bounds = {1024, 1024}) : bounds_(Bounds) {}

        static QImage DecodeCompletePreview(const QByteArray& Bytes, QSize Bounds=QSize(1024,1024),
            QSize* DeferredSize = nullptr)
        {
            if (DeferredSize) *DeferredSize = {};
            QBuffer Input;Input.setData(Bytes);Input.open(QIODevice::ReadOnly);
            QImageReader Reader(&Input);Reader.setAutoTransform(true);
            const auto Format = Reader.format().toLower();
            if (Format == "png" && Reader.transformation() == QImageIOHandler::TransformationNone) {
                const auto Size = Reader.size();
                if (Size.isEmpty() || (Size.width() <= Bounds.width() && Size.height() <= Bounds.height())) return {};
                using Decode = bool(*)(const QByteArray*, const QSize*, QImage*);
                struct PngCodec {
                    QLibrary library_{QCoreApplication::applicationDirPath() + "/Libs/imageformats/qhcmodern.dll"};
                    Decode decode_ = nullptr;
                    PngCodec() {
                        library_.setLoadHints(QLibrary::PreventUnloadHint);
                        decode_ = reinterpret_cast<Decode>(library_.resolve("HC_ReadPngScaled"));
                    }
                };
                static PngCodec Codec;
                QImage Image;
                if (Codec.decode_ && Codec.decode_(&Bytes, &Bounds, &Image)) {
                    ImageTraceSpan Trace("image.png-scaled");
                    Trace.AddBytes(Image.sizeInBytes());
                    if (DeferredSize) *DeferredSize = Size;
                    return Image;
                }
                ImageTraceSpan Trace(Codec.decode_ ? "image.png-scaled-fallback" : "image.png-scaled-loader", Codec.library_.errorString());
                return {};
            }
            const auto Original = Reader.effectiveSize();
            if(!SetPreviewScale(Reader,Bounds))return {};
            ImageTraceSpan Trace("image.decode-preview");
            auto Image = Reader.read();
            if (DeferredSize && CanDeferOriginal(Format) && !Image.isNull() && Image.size() != Original)
                *DeferredSize = Original;
            return Image;
        }
        // The copy at Reserve times the screen takes longer to decode than one at screen size only for a large
        // JPEG. Show the small one first there, so that turning pages quickly stays as quick as before.
        static QImage DecodeQuickPreview(const QByteArray& Bytes, QSize Screen, QSize Detailed)
        {
            constexpr qint64 LargePixels = 8 * 1024 * 1024;
            if (!Bytes.startsWith(QByteArray("\xff\xd8", 2)) || qint64(Detailed.width()) * Detailed.height() < LargePixels
                || Detailed.width() < Screen.width() * 5 / 4) return {};
            return DecodeCompletePreview(Bytes, Screen);
        }
        // Only the display copy may lose data. Resume at restart markers,
        // where JPEG predictors reset, or end the scan after the usable prefix.
        static QImage RecoverJpeg(const QByteArray& Bytes, qsizetype BrokenScan)
        {
            if (BrokenScan < 0) return {};
            QByteArray Copy = Bytes.left(BrokenScan);
            qsizetype Start = -1;
            for (auto I = BrokenScan; I + 1 < Bytes.size(); ++I) {
                if (quint8(Bytes[I]) != 0xff) continue;
                const auto Marker = quint8(Bytes[I + 1]);
                if (Marker == 0xff) continue;
                if (Marker >= 0xd0 && Marker <= 0xd7) {
                    if (Start < 0) Start = I;
                } else if (Marker != 0) {
                    if (Start >= 0) Copy.append(Bytes.constData() + Start, I - Start);
                    Start = -1;
                    if (Marker == 0xd9) break;
                }
                ++I;
            }
            if (Start >= 0) Copy.append(Bytes.constData() + Start, Bytes.size() - Start);
            Copy.append("\xff\xd9", 2);
            QBuffer Buffer(&Copy);
            Buffer.open(QIODevice::ReadOnly);
            QImageReader Reader(&Buffer, "jpeg");
            Reader.setAutoTransform(true);
            return Reader.read();
        }
        static QImage Decode(const QByteArray& Bytes)
        {
            if(Bytes.startsWith(QByteArray("\x89PNG\r\n\x1a\n",8)))return DecodePngPreview(Bytes);
            const bool Webp=Bytes.startsWith("RIFF")&&Bytes.mid(8,4)=="WEBP",Avif=Bytes.mid(4,4)=="ftyp";
            if(Webp||Avif){
                struct Plugin {
                    using Decode=bool(*)(const QByteArray*,QImage*);
                    QLibrary library_;Decode webp_=nullptr,avif_=nullptr;
                    Plugin():library_(QCoreApplication::applicationDirPath()+"/Libs/imageformats/qhcmodern.dll"){
                        library_.setLoadHints(QLibrary::ResolveAllSymbolsHint|QLibrary::PreventUnloadHint);
                        if(library_.load()){webp_=reinterpret_cast<Decode>(library_.resolve("HC_ReadWebpPreview"));avif_=reinterpret_cast<Decode>(library_.resolve("HC_ReadAvifPreview"));}
                    }
                };
                static Plugin Codec;const auto Decode=Webp?Codec.webp_:Codec.avif_;QImage Image;
                return Decode&&Decode(&Bytes,&Image)?Image:QImage{};
            }
            if(!Bytes.startsWith(QByteArray("\xff\xd8",2)))return {};
            QBuffer Input;Input.setData(Bytes);Input.open(QIODevice::ReadOnly);
            QImageReader Reader(&Input,"jpeg");Reader.setAutoTransform(true);
            const auto Size=Reader.size();if(!Size.isValid())return {};
            Reader.setScaledSize(Size.scaled(1024,1024,Qt::KeepAspectRatio));
            return Reader.read();
        }
        void Update(const QByteArray& Bytes,const std::function<void(QImage)>& Publish)
        {
            if (!Publish) return;
            if(!elapsed_.isValid())elapsed_.start();
            if (Bytes.startsWith(QByteArrayView("\xff\x0a", 2))
                || Bytes.startsWith(QByteArrayView("\0\0\0\x0cJXL \x0d\x0a\x87\x0a", 12))) {
                updateJxl(Bytes, Publish);
                return;
            }
            // Let fast local reads reach EOF. On slow inputs, send only the
            // unread suffix to the same decoder and throttle frame publication.
            if (elapsed_.elapsed() < (published_ ? 100 : 16)) return;
            const bool Png=Bytes.startsWith(QByteArrayView("\x89PNG\r\n\x1a\n",8));
            const bool Jpeg=Bytes.startsWith(QByteArrayView("\xff\xd8",2));
            const bool Avif=Bytes.mid(4,4)=="ftyp";
            if(Png || Jpeg || Avif || (Bytes.startsWith("RIFF") && Bytes.mid(8,4)=="WEBP")) {
                if(!streamDone_ && Bytes.size()>=4*1024) {
                    elapsed_.restart();
                    updateStream(Bytes,Png?0:Jpeg?2:Avif?3:1,Publish);
                }
                return;
            }

        }
    private:
        using Destroy = void(*)(void*);
        std::unique_ptr<void,Destroy> stream_{nullptr,nullptr};
        qsizetype consumed_=0;
        bool streamDone_=false;
        bool published_=false;
        void updateStream(const QByteArray& Bytes,int Format,const std::function<void(QImage)>& Publish)
        {
            struct Codec {
                QLibrary lib_{QCoreApplication::applicationDirPath()+"/Libs/imageformats/qhcmodern.dll"};
                using Create=void*(*)(int,const QSize*);
                using Append=bool(*)(void*,const QByteArray*,qsizetype,QImage*);
                Create create_ = nullptr; Append append_=nullptr; Destroy destroy_=nullptr;
                Codec() {
                    lib_.setLoadHints(QLibrary::PreventUnloadHint);
                    create_=reinterpret_cast<Create>(lib_.resolve("HC_CreateStreamPreview"));
                    append_=reinterpret_cast<Append>(lib_.resolve("HC_AppendStreamPreview"));
                    destroy_=reinterpret_cast<Destroy>(lib_.resolve("HC_DestroyStreamPreview"));
                }
            };
            static Codec Plugin;
            if(!stream_ && Plugin.create_ && Plugin.append_ && Plugin.destroy_)
                stream_=decltype(stream_)(Plugin.create_(Format,&bounds_),Plugin.destroy_);
            QImage Image;
            if(!stream_ || !Plugin.append_(stream_.get(),&Bytes,consumed_,&Image)) {
                streamDone_=true;stream_.reset();
            }
            consumed_=Bytes.size();
            if(!Image.isNull() && Format==2) {
                QBuffer Input;Input.setData(Bytes);Input.open(QIODevice::ReadOnly);
                QImageReader Reader(&Input,"jpeg");
                const auto Transform=Reader.transformation();
                if(Transform & QImageIOHandler::TransformationMirror)Image=Image.flipped(Qt::Horizontal);
                if(Transform & QImageIOHandler::TransformationFlip)Image=Image.flipped(Qt::Vertical);
                if(Transform & QImageIOHandler::TransformationRotate90)Image=Image.transformed(QTransform().rotate(90));
            }
            if (!Image.isNull()) {
                published_ = true;
                Publish(std::move(Image));
            }
        }
        void updateJxl(const QByteArray& Bytes, const std::function<void(QImage)>& Publish)
        {
            if (jxlDone_ || (!jxl_ && elapsed_.elapsed() < 100)) return;
            struct Codec
            {
                QLibrary library_{QCoreApplication::applicationDirPath() + "/Libs/imageformats/kimg_jxl.dll"};
                decltype(&HC_CreateJxlPreview) create_ = nullptr;
                decltype(&HC_DestroyJxlPreview) destroy_ = nullptr;
                decltype(&HC_UpdateJxlPreview) update_ = nullptr;
                Codec()
                {
                    library_.setLoadHints(QLibrary::ResolveAllSymbolsHint | QLibrary::PreventUnloadHint);
                    if (!library_.load()) return;
                    create_ = reinterpret_cast<decltype(create_)>(library_.resolve("HC_CreateJxlPreview"));
                    destroy_ = reinterpret_cast<decltype(destroy_)>(library_.resolve("HC_DestroyJxlPreview"));
                    update_ = reinterpret_cast<decltype(update_)>(library_.resolve("HC_UpdateJxlPreview"));
                }
            };
            static Codec Plugin;
            if (!jxl_) {
                if (Plugin.create_ && Plugin.destroy_ && Plugin.update_)
                    jxl_ = decltype(jxl_)(Plugin.create_(&bounds_), Plugin.destroy_);
                if (!jxl_) { jxlDone_ = true; return; }
            }
            QImage Image;
            if (!Plugin.update_(jxl_.get(), &Bytes, &Image)) { jxl_.reset(); jxlDone_ = true; }
            if (!Image.isNull()) Publish(std::move(Image));
        }

        QSize bounds_;
        QElapsedTimer elapsed_;
        std::unique_ptr<void, decltype(&HC_DestroyJxlPreview)> jxl_{nullptr, nullptr};
        bool jxlDone_ = false;
    };
}
