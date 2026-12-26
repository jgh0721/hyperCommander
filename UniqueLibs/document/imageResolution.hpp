#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QBuffer>
#include <QImageReader>
#include <QColorSpace>
#include <QLibrary>
#include <QTemporaryFile>
#include <cstring>
#include <limits>
#include "UniqueLibs/scratchSession.hpp"
#include "imagePerformance.hpp"

namespace hc::document
{
    // A reduced copy keeps this many times the screen's pixels in each direction. The filter the user chose
    // then makes the last reduction; reading at screen size left it nothing to do.
    inline constexpr int DisplayDecodeReserve = 2;

    inline bool CanDeferOriginal(const QByteArray& Format)
    {
        return Format=="jpeg" || Format=="jpg" || Format=="jp2" || Format=="j2k" || Format=="png";
    }

    inline bool SetPreviewScale(QImageReader& Reader,QSize Bounds)
    {
        const auto Size=Reader.size();
        if(Size.isEmpty()||Bounds.isEmpty()||!Reader.supportsOption(QImageIOHandler::ScaledSize))return false;
        const auto Effective=Reader.effectiveSize();
        if(Effective.isEmpty()||(Effective.width()<=Bounds.width() && Effective.height()<=Bounds.height()))return false;
        const double Scale=qMin(double(Bounds.width())/Effective.width(),double(Bounds.height())/Effective.height());
        Reader.setScaledSize((Size*Scale).expandedTo(QSize(1,1)));
        return true;
    }

    inline QImage DecodeCapturedOriginal(const QByteArray& Bytes,QSize Expected, bool* FileBacked = nullptr)
    {
        QBuffer Buffer;Buffer.setData(Bytes);Buffer.open(QIODevice::ReadOnly);
        QImageReader Reader(&Buffer);Reader.setAutoTransform(true);
        if (FileBacked) *FileBacked = false;
        const auto PixelCount = qint64(Expected.width()) * Expected.height();
        if (!Expected.isEmpty() && PixelCount >= 16 * 1024 * 1024 &&
            PixelCount <= std::numeric_limits<qint64>::max() / 4 &&
            Reader.format() == "png" && Reader.transformation() == QImageIOHandler::TransformationNone &&
            Reader.size() == Expected) {
            using Decode = bool(*)(const QByteArray*, QIODevice*, QColorSpace*);
            struct PngCodec {
                QLibrary library_{QCoreApplication::applicationDirPath() + "/Libs/imageformats/qhcmodern.dll"};
                Decode decode_ = nullptr;
                PngCodec() {
                    library_.setLoadHints(QLibrary::PreventUnloadHint);
                    decode_ = reinterpret_cast<Decode>(library_.resolve("HC_ReadPngRows"));
                }
            };
            static PngCodec Codec;
            if (Codec.decode_) {
                auto File = std::make_unique<QTemporaryFile>(hc::scratch::Session::Current().Template("raster-rows"));
                const qint64 Stride = qint64(Expected.width()) * 4;
                const qint64 Length = PixelCount * 4;
                // The codec emits one scanline per call. Batch those writes
                // before mapping the result so decoding stays off the viewer's
                // working set and does not issue thousands of small writes.
                class RasterSink final : public QIODevice {
                public:
                    RasterSink(QFile& File, qint64 Length) :
                        file_(File), length_(Length), buffer_(4 * 1024 * 1024, Qt::Uninitialized)
                    { open(WriteOnly | Unbuffered); }
                    bool Finish() { return accepted_ == length_ && flush() && file_.flush(); }
                    bool isSequential() const override { return true; }
                private:
                    bool flush() {
                        if (used_ && file_.write(buffer_.constData(), used_) != used_) return false;
                        used_ = 0;
                        return true;
                    }
                    qint64 readData(char*, qint64) override { return -1; }
                    qint64 writeData(const char* Data, qint64 Size) override {
                        if (Size < 0 || Size > length_ - accepted_) return -1;
                        if (Size > buffer_.size() - used_ && !flush()) return -1;
                        if (Size >= buffer_.size()) {
                            if (file_.write(Data, Size) != Size) return -1;
                        } else {
                            std::memcpy(buffer_.data() + used_, Data, static_cast<std::size_t>(Size));
                            used_ += Size;
                        }
                        accepted_ += Size;
                        return Size;
                    }
                    QFile& file_;
                    qint64 length_, accepted_ = 0, used_ = 0;
                    QByteArray buffer_;
                };
                if (File->open()) {
                    RasterSink Sink(*File, Length);
                    QColorSpace Color;
                    if (Codec.decode_(&Bytes, &Sink, &Color) && Sink.Finish()) {
                        if (auto* Pixels = File->map(0, Length)) {
                            QImage Mapped(Pixels, Expected.width(), Expected.height(), Stride, QImage::Format_RGBA8888,
                                [](void* Owner) { delete static_cast<QTemporaryFile*>(Owner); }, File.release());
                            if (Color.isValid()) Mapped.setColorSpace(Color);
                            if (FileBacked) *FileBacked = true;
                            ImageTraceSpan Trace("image.raster-backed");
                            Trace.AddBytes(Length);
                            return Mapped;
                        }
                    }
                }
            }
        }
        auto Image=Reader.read();
        return Image.size()==Expected?Image:QImage{};
    }
}
