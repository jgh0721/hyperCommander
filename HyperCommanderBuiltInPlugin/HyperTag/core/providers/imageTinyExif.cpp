#include "stdafx.h"
#include "providers.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
#include <TinyEXIF.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::tag
{
    void Exif(QByteArray Block, Fields& Out)
    {
        if (!Block.startsWith("Exif")) Block.prepend("Exif\0\0",6);
        TinyEXIF::EXIFInfo Info;
        // parseFromEXIFSegment skips the initialization performed by parseFrom.
        // Missing GPS and lens fields must not inherit the worker's stack bytes.
        Info.clear();
        if (Info.parseFromEXIFSegment(reinterpret_cast<const uint8_t*>(Block.data()), unsigned(Block.size())) != TinyEXIF::PARSE_SUCCESS) return;
        Out.Text("tag.photo.camera", QString::fromStdString(Info.Model));
        Out.Text("tag.photo.lens", QString::fromStdString(Info.LensInfo.Model));
        Out.Text("tag.copyright", QString::fromStdString(Info.Copyright));
        Out.Text("tag.comment", QString::fromStdString(Info.ImageDescription));
        const auto Date = QDateTime::fromString(QString::fromStdString(Info.DateTimeOriginal), "yyyy:MM:dd HH:mm:ss");
        if (Date.isValid()) Out.Add("tag.photo.taken", {Date});
        if (Info.Orientation && Info.Orientation <= 8) Out.Add("tag.photo.orientation", {qint64(Info.Orientation)});
        if (Info.ISOSpeedRatings) Out.Add("tag.photo.iso", {qint64(Info.ISOSpeedRatings)});
        if (Info.ExposureTime > 0) Out.Add("tag.photo.exposure", {Info.ExposureTime});
        if (Info.FocalLength > 0) Out.Add("tag.photo.focal", {Info.FocalLength});
        if (Info.GeoLocation.hasLatLon())
            Out.Text("tag.photo.gps", QString("%1,%2").arg(Info.GeoLocation.Latitude,0,'g',12).arg(Info.GeoLocation.Longitude,0,'g',12));
    }

    bool ImageTinyExif(Input& Source, const QString& Format, Fields& Out)
    {
        if (Format != "webp") {
            for (qint64 At = 2; At < Source.Size();) {
                const auto Header = Source.Bytes(At,4);
                if (Header.size() != 4 || uchar(Header[0]) != 255 || uchar(Header[1]) == 0xda) break;
                const auto Size = qFromBigEndian<quint16>(Header.data()+2);
                if (Size < 2 || Size > Source.Size()-At-2) return false;
                if (uchar(Header[1]) == 0xe1) {
                    const auto Block = Source.Bytes(At+4,Size-2);
                    if (Block.startsWith("Exif")) Exif(Block,Out);
                    if (Block.startsWith("http://ns.adobe.com/xap/1.0/")) Xmp(Block.mid(29),Out);
                }
                At += Size+2;
            }
            return Out.values_.contains("tag.photo.width");
        }
        const auto Size = Source.Bytes(4,4);
        if (Size.size() != 4) return false;
        const auto End = qint64(qFromLittleEndian<quint32>(Size.data())) + 8;
        if (End > Source.Size()) return false;
        for (qint64 At = 12; At+8 <= End;) {
            const auto Header = Source.Bytes(At,8);
            if (Header.size() != 8) return false;
            const auto N = qint64(qFromLittleEndian<quint32>(Header.data()+4));
            At += 8;
            if (N > End-At) return false;
            if (Header.startsWith("EXIF")) Exif(Source.Bytes(At,N),Out);
            if (Header.startsWith("XMP ")) Xmp(Source.Bytes(At,N),Out);
            if (!Out.values_.contains("tag.photo.width") && Header.startsWith("VP8")) {
                const auto D = Source.Bytes(At, qMin(10LL,N));
                if (D.size() >= 5 && Header.startsWith("VP8L")) {
                    const auto V = qFromLittleEndian<quint32>(D.data()+1);
                    if (!Out.Dimensions(1+(V&16383),1+((V>>14)&16383),Source)) return false;
                } else if (D.size() == 10 && Header.startsWith("VP8X")) {
                    const auto U24 = [&](int I) { return uchar(D[I]) + 256*uchar(D[I+1]) + 65536*uchar(D[I+2]); };
                    if (!Out.Dimensions(1+U24(4),1+U24(7),Source)) return false;
                } else if (D.size() == 10 && Header.startsWith("VP8 ")) {
                    if (!Out.Dimensions(qFromLittleEndian<quint16>(D.data()+6)&16383,
                        qFromLittleEndian<quint16>(D.data()+8)&16383,Source)) return false;
                }
            }
            At += N + (N&1);
        }
        return Out.values_.contains("tag.photo.width");
    }
}
