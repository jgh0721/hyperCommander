#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QBuffer>
#include <QImageReader>

namespace hc::document
{
    inline bool CanDeferOriginal(const QByteArray& Format)
    {
        return Format=="jpeg" || Format=="jpg" || Format=="jp2" || Format=="j2k";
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

    inline QImage DecodeCapturedOriginal(const QByteArray& Bytes,QSize Expected)
    {
        QBuffer Buffer;Buffer.setData(Bytes);Buffer.open(QIODevice::ReadOnly);
        QImageReader Reader(&Buffer);Reader.setAutoTransform(true);
        auto Image=Reader.read();
        return Image.size()==Expected?Image:QImage{};
    }
}
