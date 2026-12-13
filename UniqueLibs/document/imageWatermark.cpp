#include "stdafx.h"
#include "imageWatermark.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <algorithm>
#include <cmath>

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::document::watermark
{
namespace
{
constexpr int Limit = 384;
constexpr int MaxBytes = 8 * 1024 * 1024;
int Distance(QRgb A, QRgb B)
{
    return std::max({qAbs(qRed(A) - qRed(B)), qAbs(qGreen(A) - qGreen(B)), qAbs(qBlue(A) - qBlue(B))});
}
int Ink(QRgb A)
{
    return Distance(A, qRgb(255, 255, 255));
}
bool ColoredFringe(QRgb Pixel)
{
    return qGreen(Pixel) > qRed(Pixel) + 20 || qBlue(Pixel) > qRed(Pixel) + 20;
}
QJsonArray Bounds(const QRect &R)
{
    return {R.x(), R.y(), R.width(), R.height()};
}
QRect Restore(const QJsonValue &Value)
{
    const auto A = Value.toArray();
    if (A.size() != 4)
        return {};
    for (const auto V : A)
        if (V.toInt(-1) < 0 || V.toInt() > 1000000)
            return {};
    return {A[0].toInt(), A[1].toInt(), A[2].toInt(), A[3].toInt()};
}
}

QPoint SourcePoint(QRectF Placement, QRect Crop, QPointF Point)
{
    if (Placement.isEmpty() || !Placement.contains(Point) || Crop.isEmpty())
        return {-1, -1};
    return Crop.topLeft() +
           QPoint(qMin(Crop.width() - 1, int((Point.x() - Placement.x()) * Crop.width() / Placement.width())),
                  qMin(Crop.height() - 1, int((Point.y() - Placement.y()) * Crop.height() / Placement.height())));
}

// Keep the nearest edge as anchor. A longer strip must not stretch the template vertically.
QRect Pattern::Map(const QRect &Rect, QSize Size) const
{
    if (canvas_.isEmpty() || Size.isEmpty() || Rect.isEmpty())
        return {};
    const double Scale = double(Size.width()) / canvas_.width();
    const double Offset = area_.center().y() > canvas_.height() / 2 ? Size.height() - Scale * canvas_.height() : 0;
    return QRectF(Rect.x() * Scale, Rect.y() * Scale + Offset, Rect.width() * Scale, Rect.height() * Scale).toRect();
}

Pattern Sample(const QImage &Image, QRect Area)
{
    Pattern Result;
    Result.area_ = Area.intersected(Image.rect());
    Result.canvas_ = Image.size();
    if (Result.area_.isEmpty())
        return Result;
    auto Size = Result.area_.size();
    if (Size.width() > Limit || Size.height() > Limit)
        Size.scale(Limit, Limit, Qt::KeepAspectRatio);
    Size = Size.expandedTo(QSize(1, 1));
    Result.reference_ = QImage(Size, QImage::Format_RGB32);
    for (int Y = 0; Y < Size.height(); ++Y)
    {
        auto *Row = reinterpret_cast<QRgb *>(Result.reference_.scanLine(Y));
        for (int X = 0; X < Size.width(); ++X)
            Row[X] = Image.pixel(Result.area_.x() + int((X + .5) * Result.area_.width() / Size.width()),
                                 Result.area_.y() + int((Y + .5) * Result.area_.height() / Size.height()));
    }
    return Result;
}

Pattern Discover(const QList<QImage> &Samples, std::stop_token Stop)
{
    if (Samples.size() < 3 || Samples.front().width() < 64)
        return {};
    const int Width = qMin(480, Samples.front().width());
    const int Side = Width / 3;
    Pattern Best;
    int BestCount = 0;
    for (bool Bottom : {true, false})
        for (bool Right : {false, true})
        {
            QList<QImage> Corners;
            for (const auto &Image : Samples)
            {
                const int Span = qRound(double(Side) * Image.width() / Width);
                if (Span < 16 || Image.height() < Span * 2)
                    continue;
                auto Patch =
                    Sample(Image, QRect(Right ? Image.width() - Span : 0, Bottom ? Image.height() - Span : 0, Span, Span));
                Corners << Patch.reference_.scaled(Side, Side);
            }
            if (Corners.size() < 3)
                continue;
            QRect Box;
            int Count = 0;
            for (int Y = 2; Y < Side - 2; ++Y)
            {
                if (Stop.stop_requested())
                    return {};
                for (int X = 2; X < Side - 2; ++X)
                {
                    const auto First = Corners.front().pixel(X, Y);
                    if (Ink(First) < 13 || Ink(First) > 128)
                        continue;
                    if (Distance(First, Corners.front().pixel(X + 2, Y)) < 6 &&
                        Distance(First, Corners.front().pixel(X, Y + 2)) < 6)
                        continue;
                    int Same = 0;
                    for (const auto &Corner : Corners)
                        if (Distance(First, Corner.pixel(X, Y)) <= 9)
                            ++Same;
                    if (Same < 3 || Same * 3 < Corners.size() * 2)
                        continue;
                    Box |= QRect(X, Y, 1, 1);
                    ++Count;
                }
            }
            if (Count < 32 || Count <= BestCount || Box.width() < 10 || Box.height() < 10 ||
                Count * 40 < Box.width() * Box.height())
                continue;
            Box.adjust(-2, -2, 2, 2);
            // Select the lightest observed background. Never average unrelated artwork into a profile.
            int LeastInk = INT_MAX;
            for (const auto &Image : Samples)
            {
                const double Scale = double(Image.width()) / Width;
                const int Span = qRound(Side * Scale);
                if (Image.height() < Span * 2)
                    continue;
                auto Area =
                    QRectF(Box.x() * Scale, Box.y() * Scale, Box.width() * Scale, Box.height() * Scale).toAlignedRect();
                Area.translate(Right ? Image.width() - Span : 0, Bottom ? Image.height() - Span : 0);
                const auto Candidate = Sample(Image, Area);
                int Total = 0;
                for (int Y = 0; Y < Candidate.reference_.height(); ++Y)
                    for (int X = 0; X < Candidate.reference_.width(); ++X)
                        Total += Ink(Candidate.reference_.pixel(X, Y));
                Total /= qMax(1, Candidate.reference_.width() * Candidate.reference_.height());
                if (Total < LeastInk)
                {
                    Best = Candidate;
                    LeastInk = Total;
                    BestCount = Count;
                }
            }
        }
    return Best;
}

Decision Check(const QImage &Image, const Pattern &Rule)
{
    const auto Area = Rule.Map(Rule.area_, Image.size());
    if (Rule.reference_.isNull() || !Image.rect().contains(Area) || Area.width() < 10 || Area.height() < 10 ||
        Area.width() > Image.width() * .4 || Area.height() > Image.width() * .4 ||
        qint64(Area.width()) * Area.height() > 1024 * 1024)
        return {false, QObject::tr("위치 또는 크기 불일치")};
    const auto Ref = Rule.reference_.scaled(Area.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    int Signals = 0, Matches = 0, Edges = 0, Unrelated = 0;
    bool Opaque = false;
    int Color = 0;
    for (int Y = 0; Y < Area.height(); ++Y)
        for (int X = 0; X < Area.width(); ++X)
        {
            const auto R = Ref.pixel(X, Y), P = Image.pixel(Area.x() + X, Area.y() + Y);
            if (Ink(R) > 118)
                Opaque = true;
            if (ColoredFringe(R))
                ++Color;
            if (Ink(R) >= 12)
            {
                ++Signals;
                if (Distance(R, P) <= 9)
                    ++Matches;
                if (X && Distance(R, Ref.pixel(X - 1, Y)) > 8)
                    ++Edges;
            }
            if (Ink(P) > 135 || qAlpha(P) != 255 || Distance(R, P) > 24)
                ++Unrelated;
        }
    const int Score = 100 * Matches / qMax(1, Signals);
    if (Signals < 48 || Edges < 16 || Score < 85)
        return {false, QObject::tr("패턴 불일치"), Score};
    // Sparse JPEG chroma ringing around a red stamp is never itself corrected.
    if (Opaque || Color * 200 > Area.width() * Area.height())
        return {false, QObject::tr("불투명하거나 색상 확인 필요"), Score};
    if (Unrelated || Score < 97 || Area.intersects(Rule.Map(Rule.protect_, Image.size())))
        return {false, QObject::tr("다른 획 또는 보호 영역과 겹침"), Score};
    return {true, QObject::tr("여백의 반복 패턴 일치"), Score};
}

QImage Display(const QImage &Image, const Pattern &Rule, std::stop_token Stop)
{
    const auto Area = Rule.Map(Rule.area_, Image.size());
    if (Stop.stop_requested() || Rule.strength_ <= 0 || !Image.rect().contains(Area) ||
        Image.sizeInBytes() > 96 * 1024 * 1024 || qint64(Image.width()) * Image.height() > 24000000)
        return Image;
    const auto Protected = Rule.Map(Rule.protect_, Image.size());
    const bool Fill = Rule.reference_.isNull();
    const auto Ref = Fill ? QImage{} : Rule.reference_.scaled(Area.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (!Fill && Ref.isNull())
        return Image;
    auto Out = Image.convertToFormat(QImage::Format_ARGB32);
    if (Out.isNull())
        return Image;
    for (int Y = 0; Y < Area.height(); ++Y)
    {
        if (Stop.stop_requested())
            return Image;
        auto *Row = reinterpret_cast<QRgb *>(Out.scanLine(Area.y() + Y)) + Area.x();
        for (int X = 0; X < Area.width(); ++X)
        {
            if (Protected.contains(X + Area.x(), Y + Area.y()))
                continue;
            const auto Pixel = Row[X];
            const auto R = Fill ? 0u : Ref.pixel(X, Y);
            if (!Fill && (ColoredFringe(R) || ColoredFringe(Pixel) || Ink(R) < 8 || Ink(R) > 128 || Ink(Pixel) > 155 ||
                          Distance(Pixel, R) > 28))
                continue;
            // Conservative inverse blend against a white reference. Preserve differing glyphs and dark strokes.
            const double Alpha = qBound(.18, Ink(R) / 255., .5);
            const auto Blend = [&](int Value, int Reference) {
                const int Clean = Fill ? 255 : qBound(0, qRound(255 + (Value - Reference) / (1 - Alpha)), 255);
                return Value + qRound((Clean - Value) * Rule.strength_ / 100.);
            };
            Row[X] = qRgba(Blend(qRed(Pixel), qRed(R)), Blend(qGreen(Pixel), qGreen(R)), Blend(qBlue(Pixel), qBlue(R)),
                           qAlpha(Pixel));
        }
    }
    return Out;
}

QJsonObject Pattern::Encode() const
{
    const auto Ref = reference_.convertToFormat(QImage::Format_RGB32);
    const auto Pixels = QByteArray::fromRawData(reinterpret_cast<const char *>(Ref.constBits()), Ref.sizeInBytes());
    return {{"v", 1},
            {"id", id_},
            {"name", name_},
            {"allowed", allowed_},
            {"strength", strength_},
            {"area", Bounds(area_)},
            {"protect", Bounds(protect_)},
            {"canvas", Bounds(QRect(QPoint(), canvas_))},
            {"w", Ref.width()},
            {"h", Ref.height()},
            {"rgb", QString::fromLatin1(Pixels.toBase64())}};
}

Pattern Pattern::Decode(const QJsonObject &Data)
{
    Pattern P;
    if (Data["v"].toInt() != 1)
        return {};
    P.id_ = Data["id"].toString();
    P.name_ = Data["name"].toString();
    P.allowed_ = Data["allowed"].toBool();
    P.strength_ = Data["strength"].toInt();
    P.area_ = Restore(Data["area"]);
    P.protect_ = Restore(Data["protect"]);
    P.canvas_ = Restore(Data["canvas"]).size();
    const int W = Data["w"].toInt(), H = Data["h"].toInt();
    if (P.id_.isEmpty() || P.name_.isEmpty() || P.strength_ < 1 || P.strength_ > 100 ||
        !QRect(QPoint(), P.canvas_).contains(P.area_) || W < 1 || H < 1 || W > Limit || H > Limit)
        return {};
    const auto Bytes = QByteArray::fromBase64(Data["rgb"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (Bytes.size() != W * H * 4)
        return {};
    P.reference_ = QImage(reinterpret_cast<const uchar *>(Bytes.constData()), W, H, QImage::Format_RGB32).copy();
    return P;
}

bool Read(const QString &Path, QJsonObject &Data)
{
    QFile File(Path);
    Data = {};
    if (!File.exists())
        return true;
    if (!File.open(QIODevice::ReadOnly) || File.size() > MaxBytes)
        return false;
    const auto Root = QJsonDocument::fromJson(File.read(MaxBytes + 1)).object();
    if (Root["version"].toInt() != 1 || !Root["books"].isObject() || !Root["profiles"].isArray())
        return false;
    for (auto V : Root["profiles"].toArray())
        if (Pattern::Decode(V.toObject()).reference_.isNull())
            return false;
    Data = Root;
    return true;
}
bool Write(const QString &Path, const QJsonObject &Previous, const QJsonObject &Next)
{
    if (!QDir().mkpath(QFileInfo(Path).absolutePath()))
        return false;
    QLockFile Lock(Path + ".lock");
    QJsonObject Current;
    if (!Lock.tryLock(0) || !Read(Path, Current) || Current != Previous)
        return false;
    const auto Bytes = QJsonDocument(Next).toJson(QJsonDocument::Compact);
    QSaveFile File(Path);
    return Bytes.size() <= MaxBytes && File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size() &&
           File.commit();
}
}
