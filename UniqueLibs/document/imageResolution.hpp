#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QBuffer>
#include <QImageReader>
#include <QColorSpace>
#include <QLibrary>
#include <QTemporaryFile>
#include "UniqueLibs/scratchSession.hpp"
#include "imagePerformance.hpp"

namespace hc::document
{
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
        if (qint64(Expected.width()) * Expected.height() >= 16 * 1024 * 1024 &&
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
                const qint64 Length = Stride * Expected.height();
                QColorSpace Color;
                if (File->open() && Codec.decode_(&Bytes, File.get(), &Color) && File->flush() && File->size() == Length) {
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
        auto Image=Reader.read();
        return Image.size()==Expected?Image:QImage{};
    }
}
