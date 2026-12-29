#include "stdafx.h"
#include "imageWatermark.hpp"

/// 모듈
#include "imageColor.hpp"

/// UIs

/// 기타 헤더파일
#include "imageWatermarkKernels.hpp"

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
#include <QtMath>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <mutex>
#include <vector>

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
    if (badge_)
    {
        const double Ratio = double(Size.height()) / canvas_.height();
        return QRectF(Size.width() - (canvas_.width() - Rect.x()) * Ratio,
                      Size.height() - (canvas_.height() - Rect.y()) * Ratio, Rect.width() * Ratio, Rect.height() * Ratio)
            .toRect();
    }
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

namespace
{
// The two "ungas" wordmarks use different type weights. Test both strokes
// and counters so an unrelated caption or a solid panel never qualifies.
struct Lettering
{
    int x_, y_, width_, height_;
    const char *mask_;
    bool pale_;
    bool stroke(int X, int Y) const
    {
        return X >= 0 && X < width_ && Y >= 0 && Y < height_ && mask_[Y * width_ + X] == '#';
    }
};
constexpr Lettering Black{4,
                          5,
                          53,
                          15,
                          "###....##...##.####......#######...######......#####."
                          "###....##...########....########...#######....#######"
                          "###....##...###...###..###...###.........##..###....#"
                          "###....##...##.....##..##....###.........##..##......"
                          "###....##...##.....##.###....###....#######..#####..."
                          "###....##...##.....##.###....###...########...######."
                          "###....##...##.....##.###....###..###....##......####"
                          "###....##...##.....##..##....###..##.....##........##"
                          ".##...###...##.....##..###...###..###...###..##...###"
                          ".########...##.....##...########...########..########"
                          "..####.##...##.....##...########...#####.##...#####.."
                          ".............................###....................."
                          "............................###......................"
                          ".......................########......................"
                          "........................######.......................",
                          false};
constexpr Lettering Pale{718,
                         93,
                         56,
                         16,
                         "##......##..##..####.......####.##....######......#####."
                         "##......##..#########.....########....#######....#######"
                         "##......##..###....###...###....##.........###..##.....#"
                         "##......##..##......##..##......##..........##..##......"
                         "##......##..##......##..##......##.....#######..###....."
                         "##......##..##......##..##......##....####..##...#####.."
                         "##......##..##......##..##......##...##.....##....#####."
                         "##......##..##......##..##......##..##......##.......###"
                         "##......##..##......##..##......##..##......##........##"
                         "###....###..##......##...##....###...##....###..#.....##"
                         ".#########..##......##....########....########..#######."
                         "..####..##..##......##.....####.##.....####.##...#####.."
                         "................................###....................."
                         "...............................###......................"
                         ".........................########......................."
                         ".........................######.........................",
                         true};

struct LetterScale
{
    double x_ = 0, y_ = 0;
    explicit operator bool() const { return x_ > 0; }
    QRect area(const Lettering &Mark) const
    {
        return QRectF(Mark.x_ * x_, Mark.y_ * y_, Mark.width_ * x_, Mark.height_ * y_).toAlignedRect();
    }
};

bool LetterMatch(const QImage &Page, const Lettering &Mark, LetterScale Scale)
{
    if (Scale.x_ < .45 || Scale.y_ < .45 || !Page.rect().contains(Scale.area(Mark)))
        return false;
    int Strokes = 0, Hits = 0, Noise = 0, Color = 0, Paper = 0;
    int StrokeSum = 0, GapSum = 0;
    for (int Y = 0; Y < Mark.height_; ++Y)
        for (int X = 0; X < Mark.width_; ++X)
        {
            const auto P = Page.pixel(int((Mark.x_ + X + .5) * Scale.x_), int((Mark.y_ + Y + .5) * Scale.y_));
            const int G = qGreen(P);
            const bool Tint = G - qRed(P) >= 3 && qBlue(P) - qRed(P) >= 2 && qAbs(G - qBlue(P)) <= 12;
            const bool InkHere = Mark.pale_ ? ((G >= 194 && G <= 238) || (G >= 30 && G <= 68)) : G <= 161;
            if (qAlpha(P) != 255)
                return false;
            if (Mark.stroke(X, Y))
            {
                ++Strokes;
                StrokeSum += G;
                Hits += InkHere;
                Color += Tint;
            }
            else
            {
                GapSum += G;
                Noise += InkHere;
                Paper += G >= 225;
            }
        }
    const int Gaps = Mark.width_ * Mark.height_ - Strokes;
    if (Mark.pale_)
        return Color * 100 >= Strokes * 40 && Hits * 100 >= Strokes * 49 &&
               Hits * Gaps - Noise * Strokes >= Strokes * Gaps * .25;
    // A scaled preview combines paper and ink in one pixel. Keep the contrast
    // test in glyph coordinates even if neighbours use different decode sizes.
    if (Scale.x_ < 1.)
        return GapSum / Gaps >= 180 && GapSum / Gaps - StrokeSum / Strokes >= 85 && Hits * 100 >= Strokes * 61;
    return Hits * 100 >= Strokes * 80 && Noise * 100 <= Gaps * 16 && Paper * 100 >= Gaps * 77;
}

LetterScale LocateLetters(const QImage &Page, const Lettering &Mark, QSize Original)
{
    if (Page.width() < 400 || Page.width() > 3200 || Page.height() < Page.width() / 2)
        return {};
    if (Original.isEmpty())
        Original = Page.size();
    // Some editions stamp the same pixel coordinates on differently cropped pages.
    // Only the decoder's actual resize affects these marks. Also try editions
    // resized after stamping, where both the page and lettering scale together.
    const LetterScale Native{double(Page.width()) / Original.width(), double(Page.height()) / Original.height()};
    if (LetterMatch(Page, Mark, Native))
        return Native;
    const LetterScale Relative{Page.width() / 800., Page.width() / 800.};
    if (Original.width() != 800 && LetterMatch(Page, Mark, Relative))
        return Relative;
    return {};
}

void RestoreLetters(QImage &Out, const Lettering &Mark, LetterScale Scale, QRect Protect, int Strength)
{
    const auto Area = Scale.area(Mark);
    for (int Y = Area.top(); Y <= Area.bottom(); ++Y)
    {
        auto *Row = reinterpret_cast<QRgb *>(Out.scanLine(Y));
        for (int X = Area.left(); X <= Area.right(); ++X)
        {
            if (Protect.contains(X, Y))
                continue;
            const int U = int((X + .5) / Scale.x_) - Mark.x_, V = int((Y + .5) / Scale.y_) - Mark.y_;
            const bool Core = Mark.stroke(U, V);
            if (!Core && !Mark.stroke(U - 1, V) && !Mark.stroke(U + 1, V) && !Mark.stroke(U, V - 1) &&
                !Mark.stroke(U, V + 1))
                continue;
            const auto P = Row[X];
            const int G = qGreen(P);
            if (qAlpha(P) != 255 || Distance(P, qRgb(G, G, G)) > 20)
                continue;
            if (Mark.pale_)
            {
                // Only lift the tinted stroke on paper or undo its lightening on solid black ink.
                // Keep intermediate tones and unrelated contours untouched.
                if (G - qRed(P) < 2 || !((G >= 194 && G <= 244) || (G >= 30 && G <= 68)))
                    continue;
            }
            else if (Scale.x_ >= 1. && !Core && G < 65)
                continue;
            const int Goal = Mark.pale_ && G < 100 ? 0 : 255;
            auto Blend = [&](int Value) { return Value + qRound((Goal - Value) * Strength / 100.); };
            Row[X] = qRgb(Blend(qRed(P)), Blend(G), Blend(qBlue(P)));
        }
    }
}

// Ink coverage over a translucent white strip. The three layouts share the
// same caption but the glyphs move by several pixels relative to the box.
struct ToonStrip
{
    int left_, bottomOffset_, width_, height_;
    const char *packed_;
};

#include "imageWatermarkToon.inl"

QImage ToonInk(int Layout)
{
    static const auto Masks = [] {
        std::array<QImage, std::size(ToonStrips)> Result;
        for (size_t I = 0; I < Result.size(); ++I)
        {
            const auto &Strip = ToonStrips[I];
            const auto Raw = qUncompress(QByteArray::fromBase64(QByteArray(Strip.packed_)));
            if (Raw.size() == Strip.width_ * Strip.height_)
                Result[I] = QImage(reinterpret_cast<const uchar *>(Raw.constData()), Strip.width_, Strip.height_,
                                   Strip.width_, QImage::Format_Grayscale8).copy();
        }
        return Result;
    }();
    return Masks[Layout];
}

// Compare local contrast at strokes in four different parts of the lettering.
// Clipping keeps a few black borders from dominating the score on a busy page.
// 이만큼 닮으면 여러 장에 되풀이되는지만 보고도 문구로 친다. 망점 위의 문구는 조금 모자라므로, 지워 보아 윤곽이 줄어드는지까지 본다.
constexpr int ToonAlike = 100, ToonFaint = 80;

int ToonScore(const QImage &Page, const QRect &Area, const QImage &Mask)
{
    if (Mask.isNull() || !Page.rect().contains(Area))
        return 0;
    const int Step = qMax(1, qRound(Page.width() * 3. / 700));
    int Counts[4]{}, Scores[4]{};
    for (int Y = Step; Y < Area.height() - Step; ++Y)
    {
        const auto *Row = Mask.constScanLine(Y);
        const auto *Above = Mask.constScanLine(Y - Step);
        const auto *Below = Mask.constScanLine(Y + Step);
        for (int X = Step; X < Area.width() - Step; ++X)
        {
            const int Edge = 4 * Row[X] - Row[X - Step] - Row[X + Step] - Above[X] - Below[X];
            if (qAbs(Edge) < 88)
                continue;
            const int I = X * 4 / Area.width();
            const int U = Area.left() + X, V = Area.top() + Y;
            const int Delta = qGreen(Page.pixel(U - Step, V)) + qGreen(Page.pixel(U + Step, V)) +
                              qGreen(Page.pixel(U, V - Step)) + qGreen(Page.pixel(U, V + Step)) -
                              4 * qGreen(Page.pixel(U, V));
            Scores[I] += qBound(-90, Edge > 0 ? Delta : -Delta, 90);
            ++Counts[I];
        }
    }
    int Total = 0, Sectors = 0;
    for (int I = 0; I < 4; ++I)
    {
        if (Counts[I] < 12)
            return 0;
        const int Score = qRound(100. * Scores[I] / (90 * Counts[I]));
        Total += Score;
        Sectors += Score >= 15;
    }
    return Sectors >= 3 && Total >= ToonFaint ? Total : 0;
}

struct ToonMatch
{
    QRect area_;
    QImage ink_;
    int score_ = 0;
};

// 견본을 소수 픽셀 자리와 크기로 놓은 모습. 한 픽셀만 어긋나도 지운 글자 둘레에 돋을새김 같은 윤곽이 남고,
// 여러 번 나눠 늘리면 획이 흐려져 옅은 테두리가 남으므로 한 번에 옮긴다.
ToonMatch PlaceToon(int Layout, QPointF At, double Scale)
{
    const auto Ink = ToonInk(Layout);
    const QSize Size(qRound(Ink.width() * Scale), qRound(Ink.height() * Scale));
    ToonMatch Out{QRect(At.toPoint(), Size), QImage(Size, QImage::Format_Grayscale8)};
    if (Ink.isNull() || Out.ink_.isNull())
        return {};
    struct Tap { int from_; std::vector<float> weights_; };
    const auto Taps = [Scale](int Count, int Limit, double Shift) {
        std::vector<Tap> Result(Count);
        // 줄일 때는 건너뛰는 화소가 없도록 폭을 넓힌다.
        const double Rate = qMin(1., Scale), Radius = 2 / Rate;
        for (int I = 0; I < Count; ++I)
        {
            const double Center = (I + .5 + Shift) / Scale - .5;
            const int From = qMax(0, qCeil(Center - Radius)), To = qMin(Limit - 1, qFloor(Center + Radius));
            auto &Item = Result[I];
            Item.from_ = qMin(From, Limit - 1);
            double Sum = 0;
            for (int N = Item.from_; N <= To || Item.weights_.empty(); ++N)
            {
                const double X = qAbs(N - Center) * Rate;
                const double V = X < 1 ? (1.5 * X - 2.5) * X * X + 1 : X < 2 ? ((2.5 - .5 * X) * X - 4) * X + 2 : 0;
                Item.weights_.push_back(float(V));
                Sum += V;
            }
            for (auto &V : Item.weights_)
                V = Sum > .01 ? float(V / Sum) : 1.f / Item.weights_.size();
        }
        return Result;
    };
    const auto Across = Taps(Size.width(), Ink.width(), Out.area_.left() - At.x());
    const auto Down = Taps(Size.height(), Ink.height(), Out.area_.top() - At.y());
    std::vector<float> Rows(size_t(Size.width()) * Ink.height());
    for (int Y = 0; Y < Ink.height(); ++Y)
        for (int X = 0; X < Size.width(); ++X)
        {
            float Sum = 0;
            for (size_t N = 0; N < Across[X].weights_.size(); ++N)
                Sum += Across[X].weights_[N] * Ink.constScanLine(Y)[Across[X].from_ + N];
            Rows[size_t(Y) * Size.width() + X] = Sum;
        }
    for (int Y = 0; Y < Size.height(); ++Y)
        for (int X = 0; X < Size.width(); ++X)
        {
            float Sum = 0;
            for (size_t N = 0; N < Down[Y].weights_.size(); ++N)
                Sum += Down[Y].weights_[N] * Rows[(Down[Y].from_ + N) * Size.width() + X];
            Out.ink_.scanLine(Y)[X] = uchar(qBound(0, qRound(Sum), 77));
        }
    return Out;
}

// 자리를 어림할 때 쓰는, 견본마다 크기를 조금씩 바꾼 굵은 윤곽. 한 책의 쪽은 폭이 거의 같으므로 만든 것을 다시 쓴다.
struct ToonGuide
{
    struct Edge { int x_, y_, sign_; };
    int layout_;
    double size_;
    QSize extent_;
    std::vector<Edge> edges_;
};
std::shared_ptr<const std::vector<ToonGuide>> ToonGuides(int Width, int Step)
{
    static std::mutex Mutex;
    static QHash<int, std::shared_ptr<const std::vector<ToonGuide>>> Known;
    {
        std::lock_guard Lock(Mutex);
        if (const auto Found = Known.value(Width))
            return Found;
    }
    auto Result = std::make_shared<std::vector<ToonGuide>>();
    for (int I = 0; I < int(std::size(ToonStrips)); ++I)
        for (const double Size : {.985, .9925, 1., 1.0075, 1.015})
        {
            const auto Ink = PlaceToon(I, {}, Width / 700. * Size).ink_;
            std::vector<ToonGuide::Edge> Edges;
            for (int Y = Step; Y < Ink.height() - Step; ++Y)
            {
                const auto *Row = Ink.constScanLine(Y), *Above = Ink.constScanLine(Y - Step), *Below = Ink.constScanLine(Y + Step);
                for (int X = Step; X < Ink.width() - Step; ++X)
                    if (const int E = 4 * Row[X] - Row[X - Step] - Row[X + Step] - Above[X] - Below[X]; qAbs(E) >= 88)
                        Edges.push_back({X, Y, E > 0 ? 1 : -1});
            }
            // 어림에는 고르게 뽑은 일부면 충분하다.
            const size_t Skip = qMax<size_t>(1, Edges.size() / 900);
            ToonGuide Guide{I, Size, Ink.size(), {}};
            for (size_t N = 0; N < Edges.size(); N += Skip)
                Guide.edges_.push_back(Edges[N]);
            Result->push_back(std::move(Guide));
        }
    std::lock_guard Lock(Mutex);
    if (Known.size() >= 8)
        Known.clear();
    Known.insert(Width, Result);
    return Result;
}

// 같은 문구라도 책에 따라 1~2 픽셀 옮겨지고 크기도 1% 안팎 다르다. 굵은 윤곽으로 자리를 찾은 뒤 소수 픽셀까지 맞춘다.
ToonMatch FindToon(const QImage &Page)
{
    ToonMatch Best;
    const double Unit = Page.width() / 700.;
    const int Reach = qCeil(5 * Unit), Stride = qMax(1, qRound(Unit)), Coarse = qMax(1, qRound(3 * Unit));
    // 견본이 놓일 수 있는 아래쪽만 밝기로 바꾼다.
    const QRect Band = QRect(0, qMax(0, Page.height() - qCeil(41 * Unit) - Reach - Coarse - 1), Page.width(), Page.height())
                           .intersected(Page.rect());
    const auto Part = Page.copy(Band).convertToFormat(QImage::Format_RGB32);
    if (Part.isNull())
        return Best;
    const int W = Part.width(), H = Part.height();
    // 이웃 넷보다 어두운 만큼. 검은 테두리 몇 개가 값을 좌우하지 않도록 자른다.
    const auto Relief = [&](int Step) {
        std::vector<short> Out(size_t(W) * H);
        const auto At = [&](int X, int Y) { return qGreen(reinterpret_cast<const QRgb *>(Part.constScanLine(Y))[X]); };
        for (int Y = Step; Y < H - Step; ++Y)
            for (int X = Step; X < W - Step; ++X)
                Out[size_t(Y) * W + X] = short(qBound(-90, At(X - Step, Y) + At(X + Step, Y) + At(X, Y - Step) + At(X, Y + Step) - 4 * At(X, Y), 90));
        return Out;
    };
    const auto Wide = Relief(Coarse), Fine = Relief(Stride);
    // 놓은 견본의 가는 윤곽이 그림과 얼마나 같은지
    const auto Match = [&](const ToonMatch &Mark) {
        const auto Area = Mark.area_.translated(0, -Band.top());
        if (Mark.ink_.isNull() || !Part.rect().contains(Area))
            return 0.;
        double Same = 0, Own = 1;
        for (int Y = Stride; Y < Area.height() - Stride; ++Y)
        {
            const auto *Row = Mark.ink_.constScanLine(Y), *Above = Mark.ink_.constScanLine(Y - Stride), *Below = Mark.ink_.constScanLine(Y + Stride);
            const auto *Seen = Fine.data() + size_t(Area.top() + Y) * W + Area.left();
            for (int X = Stride; X < Area.width() - Stride; ++X)
            {
                const int E = 4 * Row[X] - Row[X - Stride] - Row[X + Stride] - Above[X] - Below[X];
                Same += E * Seen[X];
                Own += E * E;
            }
        }
        return Same / std::sqrt(Own);
    };
    const auto Guides = ToonGuides(Page.width(), Coarse);
    double Top = 0;
    for (int I = 0; I < int(std::size(ToonStrips)); ++I)
    {
        const auto &Strip = ToonStrips[I];
        double Size = 1, Score = 0;
        QPointF At;
        const QPoint Home(qRound(Strip.left_ * Unit), qRound(Page.height() - Strip.bottomOffset_ * Unit) - Band.top());
        for (const auto &Guide : *Guides)
        {
            if (Guide.layout_ != I || Guide.edges_.empty())
                continue;
            for (int DY = -Reach; DY <= Reach; DY += Stride)
                for (int DX = -Reach; DX <= Reach; DX += Stride)
                {
                    const QRect Area(Home + QPoint(DX, DY), Guide.extent_);
                    if (!Part.rect().contains(Area))
                        continue;
                    int Sum = 0;
                    const auto *From = Wide.data() + size_t(Area.top()) * W + Area.left();
                    for (const auto &E : Guide.edges_)
                        Sum += E.sign_ * From[size_t(E.y_) * W + E.x_];
                    if (const double Value = double(Sum) / Guide.edges_.size(); Value > Score)
                    {
                        Score = Value;
                        Size = Guide.size_;
                        At = Area.topLeft() + QPoint(0, Band.top());
                    }
                }
        }
        auto Mark = PlaceToon(I, At, Unit * Size);
        if (!Score || !ToonScore(Page, Mark.area_, Mark.ink_))
            continue;
        double Fit = Match(Mark);
        for (double Step = Stride; Step > .1; Step /= 2)
            for (bool Moved = true; Moved;)
            {
                Moved = false;
                const auto From = At;
                const double Wider = Size;
                const auto Try = [&](QPointF To, double S) {
                    auto Next = PlaceToon(I, To, Unit * S);
                    if (const double Value = Match(Next); Value > Fit * 1.0001)
                    {
                        Fit = Value;
                        At = To;
                        Size = S;
                        Mark = std::move(Next);
                        Moved = true;
                    }
                };
                for (const auto By : {QPointF(Step, 0), QPointF(-Step, 0), QPointF(0, Step), QPointF(0, -Step)})
                    Try(From + By, Wider);
                // 크기는 가운데를 그대로 두고 바꾼다.
                for (const double By : {2 * Step, -2 * Step})
                {
                    const double S = Wider + By / (Strip.width_ * Unit);
                    if (S > .98 && S < 1.02)
                        Try(From - QPointF(By / 2, By / 2 * Strip.height_ / Strip.width_), S);
                }
            }
        Mark.score_ = ToonScore(Page, Mark.area_, Mark.ink_);
        if (Mark.score_ && Fit > Top)
        {
            Top = Fit;
            Best = std::move(Mark);
        }
    }
    return Best;
}

// 한 쪽을 배우고 확인하고 지우는 동안 같은 자리를 여러 번 묻는다.
ToonMatch LocateToon(const QImage &Page)
{
    if (Page.width() < 320 || Page.width() > 2100 || Page.height() < Page.width() || Page.height() > 2 * Page.width())
        return {};
    static std::mutex Mutex;
    static QList<std::pair<qint64, ToonMatch>> Recent;
    {
        std::lock_guard Lock(Mutex);
        for (const auto &[Key, Mark] : std::as_const(Recent))
            if (Key == Page.cacheKey())
                return Mark;
    }
    const auto Mark = FindToon(Page);
    std::lock_guard Lock(Mutex);
    Recent.prepend({Page.cacheKey(), Mark});
    if (Recent.size() > 8)
        Recent.removeLast();
    return Mark;
}

Pattern LearnToon(const QList<QImage> &Samples)
{
    const auto &Page = Samples.front();
    const auto Mark = LocateToon(Page);
    if (Mark.score_ < ToonAlike)
        return {};
    QSet<qint64> Seen{Page.cacheKey()};
    for (const auto &Peer : Samples)
    {
        if (Seen.contains(Peer.cacheKey()) || LocateToon(Peer).score_ < ToonAlike)
            continue;
        Seen.insert(Peer.cacheKey());
        if (Seen.size() == 3)
        {
            auto Rule = Sample(Page, Mark.area_);
            Rule.toon_ = true;
            return Rule;
        }
    }
    return {};
}

// 문구를 옅은 흰 띠와 검은 글자를 합친 반투명한 한 겹으로 나타낸다. 흰 종이에서는 글자만큼 어두워지고, 먹에서는 띠만큼 밝아진다.
QImage ToonLayer(const QImage &Ink)
{
    QImage Out(Ink.size(), QImage::Format_RGBA8888);
    for (int Y = 0; Y < Out.height(); ++Y)
    {
        const auto *In = Ink.constScanLine(Y);
        auto *Row = Out.scanLine(Y);
        for (int X = 0; X < Out.width(); ++X, Row += 4)
        {
            const double Light = 33. * (77 - In[X]) / 77, Cover = In[X] + Light;
            Row[0] = Row[1] = Row[2] = uchar(qRound(255 * Light / Cover));
            Row[3] = uchar(qRound(Cover));
        }
    }
    return Out;
}

// 띠의 짙기도 책마다 조금씩 다르다. 되살린 자리에 글자의 윤곽이 가장 적게 남는 값을 쓴다.
detail::Placement ToonStrength(const QImage &Page, const ToonMatch &Mark)
{
    return detail::Refit(Page, ToonLayer(Mark.ink_), Mark.area_, 1, false, {});
}

// 한 장만 보고도 문구라고 할 수 있는지. 찍히지 않은 장에서는 지우려 할수록 없던 글자가 생기므로, 손대지 않는 것이 가장 매끄럽다.
bool ToonCertain(const QImage &Page, const ToonMatch &Mark)
{
    if (!Mark.score_)
        return false;
    const auto Fit = ToonStrength(Page, Mark);
    if (Fit.rest_ >= 0 && Fit.strength_ > .7 && Fit.strength_ < 1.4 && Fit.rest_ < Fit.plain_ * .97)
        return true;
    // 망점 위에서는 점마다의 윤곽이 글자의 윤곽을 덮는다. 두 화소씩 묶어 점을 뭉갠 그림에서 한 번 더 본다.
    auto Window = Mark.area_.adjusted(-24, -24, 24, 24).intersected(Page.rect());
    // 홀수이면 줄일 때 배율이 어긋나 글자 끝이 한 화소쯤 밀린다.
    Window.setSize({Window.width() / 2 * 2, Window.height() / 2 * 2});
    const QRectF Area((Mark.area_.left() - Window.left()) / 2., (Mark.area_.top() - Window.top()) / 2., Mark.area_.width() / 2., Mark.area_.height() / 2.);
    const auto Shrink = [](const QImage &Image) { return Image.scaled(qMax(1, Image.width() / 2), qMax(1, Image.height() / 2), Qt::IgnoreAspectRatio, Qt::SmoothTransformation); };
    const auto Half = detail::Refit(Shrink(Page.copy(Window)), Shrink(ToonLayer(Mark.ink_)), Area, 1, false, {});
    return Half.rest_ >= 0 && Half.strength_ > .8 && Half.strength_ < 1.4 && Half.rest_ < Half.plain_ * .9;
}

void RestoreToon(QImage &Out, const ToonMatch &Mark, QRect Protect, int Strength)
{
    const auto Source = Out;
    const auto Fit = ToonStrength(Out, Mark);
    const double Gain = Fit.rest_ < 0 ? 1 : qBound(.8, Fit.strength_, 1.3);
    // On white, black ink darkens the paper by up to 77 levels. On black,
    // the backing adds about 33 levels between strokes. Invert both layers
    // together to keep the drawing visible through the lettering.
    const auto &Area = Mark.area_;
    const auto Ink = [&](int X, int Y) {
        return Mark.ink_.constScanLine(qBound(0, Y - Area.top(), Area.height() - 1))[qBound(0, X - Area.left(), Area.width() - 1)];
    };
    const auto Undo = [Gain](int C, int Mask, double Cover) {
        Cover *= Gain;
        const double Offset = Cover * 33 * (77 - Mask) / 77, Transmission = 255 - Cover * Mask - Offset;
        return qBound(0, qRound(255. * (C - Offset) / Transmission), 255);
    };
    // 띠는 픽셀 중간에서 끝나기도 한다. 가장자리를 통째로 빼면 밝은 선이, 빼지 않으면 어두운 선이 남으므로
    // 변마다 안쪽 한 줄과 바깥 한 줄에 걸친 길이를 바꿔 보며 둘레와 가장 잘 이어지는 값을 고른다.
    const auto Extent = [&](QPoint From, QPoint Along, int Count, QPoint Outward) {
        const auto Seen = [&](QPoint P) { return qGreen(reinterpret_cast<const QRgb *>(Out.constScanLine(P.y()))[P.x()]); };
        const auto Last = From + Along * (Count - 1);
        if (!Out.rect().contains(From + Outward * 2) || !Out.rect().contains(Last + Outward * 2))
            return 1.;
        double Best = 1, Least = 1e300;
        for (const double Try : {1., .75, 1.25, .5, 1.5, .25, 1.75, 0., 2.})
        {
            double Cost = 0;
            for (int I = 0; I < Count; ++I)
            {
                const auto Edge = From + Along * I, Outer = Edge + Outward, Inner = Edge - Outward;
                const int Around = Seen(Outer + Outward), Inside = Undo(Seen(Inner), Ink(Inner.x(), Inner.y()), 1), Mask = Ink(Edge.x(), Edge.y());
                const int A = Undo(Seen(Edge), Mask, qMin(1., Try)), B = Undo(Seen(Outer), Mask, qMax(0., Try - 1));
                Cost += qMin(40., qAbs(A - (2 * Inside + Around) / 3.)) + qMin(40., qAbs(B - (Inside + 2 * Around) / 3.));
            }
            if (Cost < Least * .98)
            {
                Least = Cost;
                Best = Try;
            }
        }
        return Best;
    };
    const double Left = Extent(Area.topLeft() + QPoint(0, 2), {0, 1}, Area.height() - 4, {-1, 0});
    const double Right = Extent(Area.topRight() + QPoint(0, 2), {0, 1}, Area.height() - 4, {1, 0});
    const double Top = Extent(Area.topLeft() + QPoint(2, 0), {1, 0}, Area.width() - 4, {0, -1});
    const double Bottom = Extent(Area.bottomLeft() + QPoint(2, 0), {1, 0}, Area.width() - 4, {0, 1});
    const auto Covered = [](int At, int First, int Last, double Before, double After) {
        return At < First ? qMax(0., Before - 1) : At == First ? qMin(1., Before) : At > Last ? qMax(0., After - 1) : At == Last ? qMin(1., After) : 1.;
    };
    const auto Whole = Area.adjusted(-1, -1, 1, 1).intersected(Out.rect());
    const auto Window = Area.adjusted(-20, -20, 20, 20).intersected(Out.rect());
    detail::Layer Layer{Window.size(), std::vector<std::array<float, 4>>(size_t(Window.width()) * Window.height())};
    for (int Y = Whole.top(); Y <= Whole.bottom(); ++Y)
    {
        auto *Row = reinterpret_cast<QRgb *>(Out.scanLine(Y));
        const double Down = Covered(Y, Area.top(), Area.bottom(), Top, Bottom);
        for (int X = Whole.left(); X <= Whole.right(); ++X)
        {
            const double Cover = Down * Covered(X, Area.left(), Area.right(), Left, Right);
            if (Cover <= 0 || Protect.contains(X, Y) || qAlpha(Row[X]) != 255)
                continue;
            const int Mask = Ink(X, Y);
            Row[X] = qRgb(Undo(qRed(Row[X]), Mask, Cover), Undo(qGreen(Row[X]), Mask, Cover), Undo(qBlue(Row[X]), Mask, Cover));
            const float Light = float(Cover * Gain * 33 * (77 - Mask) / 77);
            Layer.data_[size_t(Y - Window.top()) * Window.width() + X - Window.left()] =
                {(Light + float(Cover * Gain * Mask)) / 255, Light, Light, Light};
        }
    }
    // 고른 바탕에서는 역계산이 남긴 옅은 획을 그 자리의 바탕색으로 덮는다.
    auto Part = Out.copy(Window).convertToFormat(QImage::Format_RGBA8888);
    if (Part.isNull())
        return;
    detail::Flatten(Part, Layer, detail::Plane(Window.size()), {}, false, 4);
    for (int Y = Window.top(); Y <= Window.bottom(); ++Y)
    {
        auto *Row = reinterpret_cast<QRgb *>(Out.scanLine(Y));
        const auto *Before = reinterpret_cast<const QRgb *>(Source.constScanLine(Y));
        const auto *Clean = Part.constScanLine(Y - Window.top());
        for (int X = Window.left(); X <= Window.right(); ++X, Clean += 4)
        {
            if (Protect.contains(X, Y) || qAlpha(Row[X]) != 255)
                continue;
            const auto Mix = [&](int From, int To) { return From + qRound((To - From) * Strength / 100.); };
            Row[X] = qRgb(Mix(qRed(Before[X]), Clean[0]), Mix(qGreen(Before[X]), Clean[1]), Mix(qBlue(Before[X]), Clean[2]));
        }
    }
}
}

Pattern FindFooter(const QImage &Image, bool Certain)
{
    const auto Mark = LocateToon(Image);
    if (!Mark.score_ || ((Certain || Mark.score_ < ToonAlike) && !ToonCertain(Image, Mark)))
        return {};
    auto Rule = Sample(Image, Mark.area_);
    Rule.toon_ = true;
    return Rule;
}

Pattern LearnLettering(const QList<QImage> &Samples, const SourceSizes &Sizes)
{
    if (Samples.size() < 3)
        return {};
    const auto &Page = Samples.front();
    const auto Original = Sizes.value(Page.cacheKey());
    const auto Left = LocateLetters(Page, Black, Original);
    const auto Right = LocateLetters(Page, Pale, Original);
    if (!Left && !Right)
        return LearnToon(Samples);
    QSet<qint64> Seen;
    for (const auto &Peer : Samples)
    {
        if (Seen.contains(Peer.cacheKey()))
            continue;
        const auto Size = Sizes.value(Peer.cacheKey());
        if ((Left && LocateLetters(Peer, Black, Size)) || (Right && LocateLetters(Peer, Pale, Size)))
            Seen.insert(Peer.cacheKey());
        if (Seen.size() < 3)
            continue;
        auto Rule = Sample(Page, Left ? Left.area(Black) : Right.area(Pale));
        Rule.ungas_ = true;
        return Rule;
    }
    return {};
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

namespace
{
// With a constant-opacity stamp the same logo pixel has two observable values:
// D on black ink and D + Base on white paper. Estimate Base at the outer edge
// and D from other pages, never from the page being corrected.
int Residual(QRgb Pixel, int Base)
{
    const int Gray = qGreen(Pixel);
    if (qAlpha(Pixel) != 255 || qAbs(Gray - qBlue(Pixel)) > 6 || qAbs(Gray - qRed(Pixel)) > 6)
        return -1;
    if (Gray >= Base - 3)
        return qMax(0, Gray - Base);
    if (Gray <= 255 - Base + 3)
        return qMin(255 - Base, Gray);
    return -1;
}

Decision CheckStamp(const QImage &Image, const Pattern &Rule, QRect Area, const QImage &Ref)
{
    // A blank margin can match the plain background of the logo. Require
    // spatial detail in several cells and compare against a displaced control.
    int Evidence = 0, Aligned = 0, Shifted = 0, Color = 0, Details = 0;
    std::array<int, 16> Cells{};
    const int Base = Rule.transmission_;
    const int Step = qMax(1, Area.width() / 150);
    for (int Y = 0; Y < Area.height(); Y += Step)
        for (int X = 0; X < Area.width(); X += Step)
        {
            const auto Pixel = Image.pixel(Area.x() + X, Area.y() + Y);
            if (Distance(Pixel, qRgb(qGreen(Pixel), qGreen(Pixel), qGreen(Pixel))) > 8)
                ++Color;
            const int A = qRed(Ref.pixel(X, Y)) - Base;
            const int B = qRed(Ref.pixel((X + Area.width() / 7) % Area.width(), Y)) - Base;
            const int D = Residual(Pixel, Base);
            if (A < 0 || B < 0 || D < 0 || qAbs(A - B) < 12)
                continue;
            ++Evidence;
            if (qAbs(A - D) <= 5)
            {
                ++Aligned;
                if (A >= 10 && A < 250 - Base)
                    ++Details;
                ++Cells[4 * (4 * Y / Area.height()) + 4 * X / Area.width()];
            }
            if (qAbs(B - D) <= 5)
                ++Shifted;
        }
    const int Sectors = int(std::count_if(Cells.cbegin(), Cells.cend(), [](int N) { return N >= 5; }));
    if (Color * Step * Step * 50 > Area.width() * Area.height() || Evidence < 100 || Details < 40 || Sectors < 5 ||
        Aligned * 100 < Evidence * 66 || Aligned - Shifted < Evidence * .32)
        return {false, QObject::tr("반복 로고의 명암 또는 위치 불일치")};
    return {true, QObject::tr("반복 반투명 로고 일치"), 100};
}
}

namespace
{
// The round badge and its outlined caption have different opacities.
// Align the lower right corners by page height, independent of gutter width.
QRect BadgeArea(QSize Size)
{
    const int W = qRound(Size.height() * 168. / 1080), H = qRound(Size.height() * 140. / 1080);
    if (W < 72 || W > Limit || W > Size.width() / 3)
        return {};
    return {Size.width() - W, Size.height() - H, W, H};
}

bool BadgeShape(const QImage &Patch, QRect Area)
{
    // Check both sides of the gray disc above the lettering. A repeated
    // footer or a page number alone must not qualify.
    int Bands[2]{}, Samples = 0;
    for (int Y = Area.height() / 4; Y < Area.height() * 46 / 100; Y += 2)
        for (int X = Area.width() / 5; X < Area.width() * 28 / 100; X += 2)
        {
            ++Samples;
            for (int Side = 0; Side < 2; ++Side)
            {
                const int G = qGreen(Patch.pixel(Area.left() + (Side ? Area.width() - 1 - X : X), Area.top() + Y));
                Bands[Side] += G >= 181 && G <= 225;
            }
        }
    return Samples > 0 && qMax(Bands[0], Bands[1]) * 3 >= Samples && (Bands[0] + Bands[1]) * 2 >= Samples;
}

Decision CheckBadge(const QImage &Image, QRect Area, const QImage &Ref)
{
    int Detail = 0, Hits = 0, Shifted = 0, Color = 0, Header = 0, Text = 0;
    std::array<int, 6> Cells{};
    const int W = Area.width(), H = Area.height();
    for (int Y = 0; Y < H; ++Y)
        for (int X = 0; X < W; ++X)
        {
            const auto P = Image.pixel(Area.x() + X, Area.y() + Y);
            const int G = qGreen(P);
            if (qAlpha(P) != 255 || Distance(P, qRgb(G, G, G)) > 10)
                ++Color;
            const int A = qGreen(Ref.pixel(X, Y));
            const int B = qGreen(Ref.pixel((X + W / 6) % W, Y));
            if (A < 90 || A > 236 || qAbs(A - B) < 26)
                continue;
            if (Y < H / 2)
            {
                Header += qAbs(A - G) <= 12;
                continue;
            }
            ++Detail;
            if (qAbs(A - G) <= 12)
            {
                ++Hits;
                Text += A < 181;
                ++Cells[3 * qMin(1, (Y - H / 2) * 4 / H) + 3 * X / W];
            }
            Shifted += qAbs(B - G) <= 12;
        }
    const int Sectors = int(std::count_if(Cells.cbegin(), Cells.cend(), [](int N) { return N >= 8; }));
    if (Color * 50 > W * H || Header * 200 < W * H || Text * 100 < W * H || Detail * 40 < W * H || Sectors < 4 ||
        Hits * 100 < Detail * 30 || (Hits - Shifted) * 100 < Detail * 22)
        return {false, QObject::tr("오른쪽 아래 로고 또는 문구 불일치")};
    return {true, QObject::tr("오른쪽 아래 원형 로고와 문구 일치"), 100};
}

Pattern LearnBadge(const QList<QImage> &Samples, std::stop_token Stop)
{
    const auto &Page = Samples.front();
    const auto Area = BadgeArea(Page.size());
    if (Area.isEmpty() || !BadgeShape(Page, Area))
        return {};
    QList<QImage> Peers;
    QSet<qint64> Keys{Page.cacheKey()};
    bool Matched = false;
    for (const auto &Peer : Samples)
    {
        if (Stop.stop_requested())
            return {};
        const auto Box = BadgeArea(Peer.size());
        if (Box.isEmpty() || Keys.contains(Peer.cacheKey()))
            continue;
        Keys.insert(Peer.cacheKey());
        if (BadgeShape(Peer, Box))
        {
            Peers << Peer.copy(Box).scaled(Area.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            // Require an independent match before the current image participates in the estimate.
            Matched = Matched || CheckBadge(Page, Area, Peers.back()).safe_;
        }
        if (Peers.size() == 7)
            break;
    }
    if (!Matched || Peers.size() < 2)
        return {};
    Pattern Rule;
    Rule.badge_ = true;
    Rule.canvas_ = Page.size();
    Rule.area_ = Area;
    Rule.reference_ = QImage(Area.size(), QImage::Format_RGB32);
    // Strokes can only darken the impression on white paper. Use the
    // brightest observation supported by another page, ignoring outliers.
    for (int Y = 0; Y < Area.height(); ++Y)
    {
        if (Stop.stop_requested())
            return {};
        auto *Row = reinterpret_cast<QRgb *>(Rule.reference_.scanLine(Y));
        for (int X = 0; X < Area.width(); ++X)
        {
            const double Dx = (X + .5) * 168 / Area.width() - 84;
            const double Dy = (Y + .5) * 140 / Area.height() - 70;
            if (Dy > 67 || (Dy < -5 && Dx * Dx + Dy * Dy > 69 * 69))
            {
                Row[X] = qRgb(255, 255, 255);
                continue;
            }
            const int Current = qGreen(Page.pixel(Area.x() + X, Area.y() + Y));
            int White = 0;
            for (int I = 0; I < Peers.size(); ++I)
            {
                const int Value = qGreen(Peers[I].pixel(X, Y));
                if (Value <= White || Value < 90)
                    continue;
                bool Supported = qAbs(Current - Value) <= 12;
                for (int J = 0; J < Peers.size() && !Supported; ++J)
                    Supported = J != I && qAbs(qGreen(Peers[J].pixel(X, Y)) - Value) <= 12;
                if (Supported)
                    White = Value;
            }
            if (!White)
                White = 255;
            Row[X] = qRgb(White, White, White);
        }
    }
    if (!CheckBadge(Page, Area, Rule.reference_).safe_)
        return {};
    int Support = 0;
    for (const auto &Peer : std::as_const(Peers))
        if (CheckBadge(Peer, Peer.rect(), Rule.reference_).safe_ && ++Support == 2)
            return Rule;
    return {};
}
}

bool HasBadgeBands(const QImage &Image)
{
    const auto Area = BadgeArea(Image.size());
    return Area.isValid() && BadgeShape(Image, Area);
}

Pattern LearnStamp(const QList<QImage> &Samples, std::stop_token Stop)
{
    if (Samples.size() < 3 || Samples.front().width() < 200 || Stop.stop_requested())
        return {};
    if (auto Badge = LearnBadge(Samples, Stop); Badge.badge_)
        return Badge;
    const QSize Size = Samples.front().size();
    const int Low = qMax(40, Size.width() / 10);
    const int High = std::min({Size.width() / 3, Size.height() / 2, Limit});
    if (High < Low)
        return {};
    QList<QImage> Peers;
    std::array<int, Limit + 1> Votes{};
    std::array<int, 256> Tones{};
    QSet<qint64> Keys{Samples.front().cacheKey()};
    for (const auto &Page : Samples)
    {
        if (Page.size() != Size || Keys.contains(Page.cacheKey()))
            continue;
        Keys.insert(Page.cacheKey());
        Peers << Page;
        // Find the horizontal and vertical steps from a tinted square to white
        // paper. A stroke crossing one edge need not hide the other edge.
        for (int K = 2; K < Low; K += qMax(1, Low / 36))
        {
            if (Stop.stop_requested())
                return {};
            for (bool Vertical : {false, true})
            {
                const auto At = [&](int I) {
                    return qGreen(Page.pixel(Vertical ? K : I, Size.height() - 1 - (Vertical ? I : K)));
                };
                for (int Side = Low; Side <= High; ++Side)
                {
                    const int Inside = At(Side - 2);
                    if (Inside < 185 || Inside > 231 || At(Side + 1) < 249 || At(Side) - At(Side - 1) < 12)
                        continue;
                    ++Votes[Side];
                    ++Tones[Inside];
                }
            }
        }
        if (Peers.size() == 7)
            break;
    }
    const int Span = int(std::max_element(Votes.begin(), Votes.end()) - Votes.begin());
    const int Base = int(std::max_element(Tones.begin(), Tones.end()) - Tones.begin());
    if (Peers.size() < 2 || Votes[Span] < 12 || Tones[Base] < 6)
        return {};

    Pattern Rule;
    Rule.transmission_ = Base;
    Rule.canvas_ = Size;
    Rule.area_ = QRect(0, Size.height() - Span, Span, Span);
    Rule.reference_ = QImage(Span, Span, QImage::Format_RGB32);
    int Known = 0;
    for (int Y = 0; Y < Span; ++Y)
    {
        if (Stop.stop_requested())
            return {};
        auto *Row = reinterpret_cast<QRgb *>(Rule.reference_.scanLine(Y));
        for (int X = 0; X < Span; ++X)
        {
            std::array<int, 7> Values{};
            int N = 0;
            for (const auto &Page : std::as_const(Peers))
            {
                const int D = Residual(Page.pixel(X, Rule.area_.top() + Y), Base);
                if (D >= 0)
                    Values[N++] = D;
            }
            // Use the densest agreeing group. Unobserved pixels remain masked.
            int Best = 0, Mean = 0;
            for (int I = 0; I < N; ++I)
            {
                int Count = 0, Sum = 0;
                for (int J = 0; J < N; ++J)
                    if (qAbs(Values[I] - Values[J]) <= 5)
                    {
                        ++Count;
                        Sum += Values[J];
                    }
                if (Count > Best)
                {
                    Best = Count;
                    Mean = (Sum + Count / 2) / Count;
                }
            }
            const int Value = Best >= 2 ? Base + Mean : 0;
            if (Value)
                ++Known;
            Row[X] = qRgb(Value, Value, Value);
        }
    }
    if (Known * 100 < Span * Span * 60 || !Check(Samples.front(), Rule).safe_)
        return {};
    int Support = 0;
    for (const auto &Peer : std::as_const(Peers))
        if (Check(Peer, Rule).safe_ && ++Support >= 2)
            return Rule;
    return {};
}

Decision Check(const QImage &Image, const Pattern &Rule, QSize Original)
{
    if (Rule.toon_ && !Rule.reference_.isNull())
    {
        if (LocateToon(Image).score_ >= ToonAlike)
            return {true, QObject::tr("11toon 하단 문구 일치"), 100};
        return {false, QObject::tr("11toon 하단 문구 불일치")};
    }
    const auto Area = Rule.Map(Rule.area_, Image.size());
    if (Rule.reference_.isNull() || !Image.rect().contains(Area) || Area.width() < 10 ||
        Area.height() < (Rule.ungas_ ? 7 : 10) || Area.width() > Image.width() * .4 || Area.height() > Image.width() * .4 ||
        qint64(Area.width()) * Area.height() > 1024 * 1024)
        return {false, QObject::tr("위치 또는 크기 불일치")};
    const auto Ref = Rule.reference_.scaled(Area.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (Rule.ungas_)
    {
        if (LocateLetters(Image, Black, Original) || LocateLetters(Image, Pale, Original))
            return {true, QObject::tr("ungas 글자 일치"), 100};
        return {false, QObject::tr("ungas 글자 불일치")};
    }
    if (Rule.badge_)
        return CheckBadge(Image, Area, Ref);
    if (Rule.transmission_)
        return CheckStamp(Image, Rule, Area, Ref);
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

namespace
{
// Patching works on 8-bit RGB pixels, but convertToFormat() keeps a gray
// page's gray ICC profile on the RGB copy. Qt cannot color-convert that
// pairing, so the reader dropped every patched gray page with
// "image-render-allocation-or-color". Give gray pages back as gray with
// their own profile: Qt expands gray v to (v, v, v) and qGray(v, v, v) == v,
// so untouched pixels keep their exact values and the page keeps its tone.
QImage DisplayCopy(QImage Patched, const QImage &Source)
{
    if (Source.pixelFormat().colorModel() == QPixelFormat::Grayscale)
    {
        QImage Gray(Patched.size(), QImage::Format_Grayscale8);
        if (!Gray.isNull())
        {
            for (int Y = 0; Y < Patched.height(); ++Y)
            {
                const auto *In = reinterpret_cast<const QRgb *>(Patched.constScanLine(Y));
                auto *Out = Gray.scanLine(Y);
                for (int X = 0; X < Patched.width(); ++X)
                    Out[X] = uchar(qGray(In[X]));
            }
            Gray.setColorSpace(Source.colorSpace());
            Gray.setDotsPerMeterX(Source.dotsPerMeterX());
            Gray.setDotsPerMeterY(Source.dotsPerMeterY());
            return Gray;
        }
    }
    // Any other profile the RGB copy cannot carry (CMYK) is dropped, as for
    // an untagged page.
    if (!ImageColorFitsPixels(Patched))
        Patched.setColorSpace(QColorSpace());
    return Patched;
}
}

QImage Display(const QImage &Image, const Pattern &Rule, std::stop_token Stop, QSize Original)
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
    if (Rule.toon_ && !Fill)
    {
        const auto Strip = LocateToon(Image);
        if (!Strip.score_ || (Strip.score_ < ToonAlike && !ToonCertain(Image, Strip)))
            return Image;
        RestoreToon(Out, Strip, Protected, Rule.strength_);
        return DisplayCopy(std::move(Out), Image);
    }
    if (Rule.ungas_)
    {
        for (const auto &Mark : {Black, Pale})
            if (const auto Scale = LocateLetters(Image, Mark, Original))
                RestoreLetters(Out, Mark, Scale, Protected, Rule.strength_);
        return DisplayCopy(std::move(Out), Image);
    }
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
            if (!Fill && Rule.badge_)
            {
                // Only lift pixels consistent with the impression on paper.
                // Dark strokes, midtones under the mark and color stay intact.
                const int White = qGreen(R), G = qGreen(Pixel);
                if (White < 90 || White > 249 || qAlpha(Pixel) != 255 || qAbs(G - White) > 16 ||
                    Distance(Pixel, qRgb(G, G, G)) > 10)
                    continue;
                const int Clean = 255 - qMax(0, White - G);
                auto Lift = [&](int Channel) { return Channel + qRound((Clean - Channel) * Rule.strength_ / 100.); };
                Row[X] = qRgb(Lift(qRed(Pixel)), Lift(G), Lift(qBlue(Pixel)));
                continue;
            }
            if (!Fill && Rule.transmission_)
            {
                const int Base = Rule.transmission_;
                const int Offset = qRed(R) - Base;
                if (Offset < 0 || qAlpha(Pixel) != 255 ||
                    Distance(Pixel, qRgb(qGreen(Pixel), qGreen(Pixel), qGreen(Pixel))) > 8)
                    continue;
                const auto Undo = [&](int Value) {
                    const int Clean = qBound(0, qRound((Value - Offset) * 255. / Base), 255);
                    return Value + qRound((Clean - Value) * Rule.strength_ / 100.);
                };
                Row[X] = qRgb(Undo(qRed(Pixel)), Undo(qGreen(Pixel)), Undo(qBlue(Pixel)));
                continue;
            }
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
    return DisplayCopy(std::move(Out), Image);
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
            {"transmission", transmission_},
            {"badge", badge_},
            {"ungas", ungas_},
            {"toon", toon_},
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
    P.badge_ = Data["badge"].toBool();
    P.ungas_ = Data["ungas"].toBool();
    P.toon_ = Data["toon"].toBool();
    P.transmission_ = Data["transmission"].toInt();
    if (P.toon_ && (P.badge_ || P.ungas_ || P.transmission_))
        return {};
    if (P.badge_ && (P.ungas_ || P.transmission_))
        return {};
    if (P.transmission_ && (P.transmission_ < 185 || P.transmission_ > 231))
        return {};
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

bool Read(const QString &Path, QJsonObject &Data, bool Marks)
{
    QFile File(Path);
    Data = {};
    if (!File.exists())
        return true;
    if (!File.open(QIODevice::ReadOnly) || File.size() > MaxBytes)
        return false;
    const auto Root = QJsonDocument::fromJson(File.read(MaxBytes + 1)).object();
    if (Root["version"].toInt() != 1) return false;
    if (Marks) {
        if (!Root["marks"].isArray() || Root["marks"].toArray().size() > 40) return false;
        // 끄기로 저장한 표식을 손상된 설정 때문에 자동으로 지우지 않는다.
        if (Root.contains("choices") && !Root["choices"].isObject()) return false;
        for (const auto &Choice : Root["choices"].toObject())
            if (!Choice.isBool()) return false;
        Data = Root;
        return true;
    }
    if (!Root["books"].isObject() || !Root["profiles"].isArray())
        return false;
    for (auto V : Root["profiles"].toArray())
        if (Pattern::Decode(V.toObject()).reference_.isNull())
            return false;
    Data = Root;
    return true;
}
bool Write(const QString &Path, const QJsonObject &Previous, const QJsonObject &Next, bool Marks)
{
    if (!QDir().mkpath(QFileInfo(Path).absolutePath()))
        return false;
    QLockFile Lock(Path + ".lock");
    QJsonObject Current;
    if (!Lock.tryLock(0) || !Read(Path, Current, Marks) || Current != Previous)
        return false;
    const auto Bytes = QJsonDocument(Next).toJson(QJsonDocument::Compact);
    QSaveFile File(Path);
    return Bytes.size() <= MaxBytes && File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size() &&
           File.commit();
}
}
