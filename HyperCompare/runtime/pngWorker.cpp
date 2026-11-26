#include "stdafx.h"
#include "extensionEngine.hpp"
#include "UniqueLibs/document/imageCodecSupport.hpp"
#include <QBuffer>
#include <QColorSpace>
#include <QCryptographicHash>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QtEndian>

namespace hc::compare
{
    namespace
    {
        bool validSize(QSize Size, int PixelLimit)
        {
            return !Size.isEmpty() && Size.width() <= imageDimensionLimit && Size.height() <= imageDimensionLimit &&
                qint64(Size.width()) * Size.height() <= PixelLimit;
        }
        QSize pngSize(const QByteArray& Data)
        {
            if (Data.size() < 33 || !Data.startsWith(QByteArray::fromHex("89504e470d0a1a0a")) || Data.mid(12, 4) != "IHDR" ||
                qFromBigEndian<quint32>(Data.constData() + 8) != 13) throw Failure("InvalidPng");
            const auto width = qFromBigEndian<quint32>(Data.constData() + 16), height = qFromBigEndian<quint32>(Data.constData() + 20);
            if (width > imageDimensionLimit || height > imageDimensionLimit ||
                !validSize({int(width), int(height)}, imageRasterLimit)) throw Failure("ImagePixelLimit");
            if (quint8(Data[24]) == 16) throw Failure("Png16BitUnsupported");
            qsizetype offset = 8; bool ended = false;
            while (offset <= Data.size() - 12)
            {
                const auto length = qFromBigEndian<quint32>(Data.constData() + offset);
                if (length > quint64(Data.size() - offset - 12)) throw Failure("TruncatedPng");
                const auto type = Data.mid(offset + 4, 4);
                if (type == "acTL") throw Failure("AnimatedPngUnsupported");
                offset += qsizetype(length) + 12;
                if (type == "IEND") { if (length) throw Failure("InvalidPng"); ended = true; break; }
            }
            if (!ended || offset != Data.size()) throw Failure("TruncatedOrTrailingPng");
            return {int(width), int(height)};
        }
        QString digest(QByteArrayView Bytes)
        { return QString::fromLatin1(QCryptographicHash::hash(Bytes, QCryptographicHash::Sha256).toHex()); }
        QByteArray codecKey(const QString& Format)
        {
            if (Format == "jpg" || Format == "jpe" || Format == "jfif") return "jpeg";
            if (Format == "tif") return "tiff";
            return Format.toLatin1();
        }
        QSize scaledSize(QSize Size, int Maximum)
        {
            return Size.scaled(Maximum, Maximum, Qt::KeepAspectRatio).expandedTo({1, 1});
        }
    }
    QJsonObject ImageWorkerRequest(const QJsonObject& Payload, const WorkerProgress& Progress)
    {
        const auto resources = Payload["resources"].toArray(), formats = Payload["formats"].toArray();
        if (resources.size() < 1 || resources.size() > 2) throw Failure("ImageArityUnsupported");
        if (formats.size() != resources.size()) throw Failure("ImageFormatRequired");
        const bool pngOnly = std::all_of(formats.begin(), formats.end(), [](const QJsonValue& Format) { return Format == "png"; });
        if (!pngOnly) hc::document::PreloadBundledImageCodecs();
        const auto supported = pngOnly ? QStringList{"png"} : hc::document::SupportedImageExtensions();
        qunsetenv("QT_IMAGEIO_MAXALLOC"); QImageReader::setAllocationLimit(pngOnly ? 64 : 128);
        QJsonArray documents; QVector<QImage> images; QVector<QByteArray> sources;
        Budget limits; limits.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        for (qsizetype side = 0; side < resources.size(); ++side)
        {
            limits.Check();
            const auto format = formats[side].toString();
            if (!supported.contains(format)) throw Failure("ImageCodecUnavailable");
            const bool png = format == "png";
            const auto encoded = resources[side].toString(); if (encoded.size() > 24 * 1024 * 1024) throw Failure("InputLimit");
            auto decoded = QByteArray::fromBase64Encoding(encoded.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
            if (!decoded) throw Failure("InvalidInputEncoding");
            auto source = std::move(decoded.decoded); if (source.size() > imageInputLimit) throw Failure("InputLimit");
            QBuffer buffer(&source); buffer.open(QIODevice::ReadOnly);
            QImageReader reader(&buffer, codecKey(format)); reader.setAutoDetectImageFormat(false); reader.setAutoTransform(!png);
            const auto headerSize = png ? pngSize(source) : reader.size();
            const auto pixelLimit = png ? imageRasterLimit : imagePixelLimit;
            if (headerSize.isValid() && !validSize(headerSize, pixelLimit)) throw Failure("ImagePixelLimit");
            auto image = reader.read();
            if (image.isNull() || (png && image.size() != headerSize)) throw Failure(png ? "PngDecodeFailed" : "ImageDecodeFailed");
            if (!validSize(image.size(), pixelLimit)) throw Failure("ImagePixelLimit");
            const auto decodedDepth = image.depth();
            image = image.convertToFormat(QImage::Format_RGBA8888); if (image.isNull()) throw Failure("ImageDecodeFailed");
            QJsonObject document{{"width", image.width()}, {"height", image.height()}, {"format", format},
                {"frameScope", png ? "single" : "first-or-primary"}, {"decodedBitsPerPixel", decodedDepth},
                {"rawSha256", digest(source)}, {"pixelSha256", digest(QByteArrayView(reinterpret_cast<const char*>(image.constBits()), image.sizeInBytes()))},
                {"profileSha256", digest(image.colorSpace().iccProfile())}, {"colorProfilePresent", image.colorSpace().isValid()}};
            if (png) document["bitDepth"] = int(quint8(source[24]));
            if (Payload["raster"].toBool())
            {
                auto view = image;
                if (!validSize(image.size(), imageRasterLimit)) {
                    view = image.scaled(scaledSize(image.size(), 2048), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                    document["rasterWidth"] = view.width(); document["rasterHeight"] = view.height();
                }
                view = view.colorSpace().isValid() ? view.convertedToColorSpace(QColorSpace::SRgb, QImage::Format_RGBA8888) :
                    view.convertToFormat(QImage::Format_RGBA8888);
                if (view.isNull()) throw Failure("ImageColorConversionFailed");
                if (Progress) {
                    const auto preview = view.scaled(scaledSize(view.size(), 256), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
                    const QByteArrayView pixels(reinterpret_cast<const char*>(preview.constBits()), preview.sizeInBytes());
                    Progress({{"kind", "image"}, {"side", documents.size()}, {"image", QJsonObject{
                        {"width", preview.width()}, {"height", preview.height()}, {"rgba", QString::fromLatin1(pixels.toByteArray().toBase64())}}}});
                }
                document["rgba"] = QString::fromLatin1(QByteArrayView(reinterpret_cast<const char*>(view.constBits()), view.sizeInBytes()).toByteArray().toBase64());
            }
            documents.append(document); images.push_back(std::move(image)); sources.push_back(std::move(source));
        }
        QJsonArray pairs;
        if (images.size() == 2)
        {
            const auto& a = images[0]; const auto& b = images[1]; const auto width = std::min(a.width(), b.width()), height = std::min(a.height(), b.height());
            qint64 different = qint64(a.width()) * a.height() + qint64(b.width()) * b.height() - 2 * qint64(width) * height;
            int minX = std::max(a.width(), b.width()), minY = std::max(a.height(), b.height()), maxX = -1, maxY = -1;
            if (a.size() != b.size()) { minX = minY = 0; maxX = std::max(a.width(), b.width()) - 1; maxY = std::max(a.height(), b.height()) - 1; }
            for (int y = 0; y < height; ++y)
            {
                limits.Check(); const auto* left = a.constScanLine(y); const auto* right = b.constScanLine(y);
                for (int x = 0; x < width; ++x)
                    if (memcmp(left + x * 4, right + x * 4, 4)) { ++different; minX = std::min(minX, x); minY = std::min(minY, y); maxX = std::max(maxX, x); maxY = std::max(maxY, y); }
                if (Progress && (y % 64 == 0 || y + 1 == height))
                    Progress({{"kind", "image"}, {"rows", y + 1}, {"different", different}});
            }
            const QJsonObject rectangle = different ? QJsonObject{{"x", minX}, {"y", minY}, {"width", maxX - minX + 1}, {"height", maxY - minY + 1}} : QJsonObject{};
            QJsonArray locations;
            for (const auto& value : documents)
            {
                const auto document = value.toObject(); QJsonObject local;
                if (different)
                {
                    const auto x = std::min(minX, document["width"].toInt()), y = std::min(minY, document["height"].toInt());
                    local = {{"x", x}, {"y", y}, {"width", std::max(0, std::min(maxX + 1, document["width"].toInt()) - x)},
                        {"height", std::max(0, std::min(maxY + 1, document["height"].toInt()) - y)}};
                }
                locations.append(QJsonObject{{"schema", "image.rect.v1"}, {"version", 1}, {"resourceRevision", "sha256:" + document["rawSha256"].toString()}, {"payload", local}});
            }
            pairs.append(QJsonObject{{"inputs", QJsonArray{0, 1}}, {"differentPixels", double(different)}, {"pixelEqual", different == 0},
                {"rawEqual", sources[0] == sources[1]}, {"bounds", rectangle}, {"locations", locations}});
        }
        return {{"status", "Complete"}, {"payloadSchema", "image.rgba.v1"}, {"documents", documents}, {"pairs", pairs},
            {"pixelPolicy", "decoded RGBA8 before color conversion; transparent RGB included"},
            {"displayPolicy", "sRGB conversion when profile is valid; otherwise sRGB assumed"}, {"merge", false}};
    }
}
