#pragma once
#include <QImage>
#include <QColorSpace>
#include <QTransform>
#include <QString>
#include <QRect>
#include <functional>
#include <stop_token>
#include <vector>
#include <cstdint>
#include <QThreadPool>
#include <memory>
namespace hc::document
{
    struct ImageFilter
    {
        QString id_, label_;
        double support_;
        bool elliptical_ = false;
        std::function<double(double)> kernel_;
        // Custom kernels retain serialized execution unless explicitly reentrant.
        bool threadSafe_ = false;
    };
    class ImageFilterRegistry
    {
    public:
        static std::vector<ImageFilter> Filters();
        static bool Register(ImageFilter Filter);
        // OriginalSize is the size of the same area before a reduced decode. The automatic choice compares
        // the screen with the original, so reading a smaller copy never turns a reduction into an enlargement.
        static ImageFilter Resolve(const QString& Id, const QTransform& Transform, QSize SourceSize = {}, QSize OriginalSize = {});
        // Whether the area is shown larger than the original in Resolve's terms.
        static bool Enlarges(const QTransform& Transform, QSize SourceSize = {}, QSize OriginalSize = {});
    };
    struct ImageRenderRequest
    {
        QImage source_;
        QSize outputSize_;
        QTransform sourceToOutput_;
        QString filter_ = "auto";
        QString traceSource_;
        // Tiles use global output coordinates. Every sample reads the full halo
        // from the immutable source, so a tile edge never becomes an image edge.
        QRect tile_;
        std::stop_token stop_;
        bool transparentBoundary_ = false;
        QColorSpace targetColor_;
        QRect sourceRect_; // Source coordinates of a split page; transforms are relative to its origin.
        QSize originalSize_; // The original size of sourceRect_ when source_ was decoded smaller.
        bool forceScalar_ = false; // Reference path for numerical verification.
    };
    struct ImageRenderResult { QImage image_; QString error_; };
    std::shared_ptr<QThreadPool> ImageWorkerPool();
    ImageRenderResult ResampleImage(const ImageRenderRequest& Request);
    QString ImageCacheKey(std::uint64_t Revision, const ImageRenderRequest& Request, qreal Dpr);
}
