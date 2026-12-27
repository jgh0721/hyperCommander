#include "stdafx.h"
#include "imageWatermarkMarks.hpp"
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "imageWatermarkKernels.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <vector>

namespace hc::document::watermark
{
    using namespace detail;
    namespace
    {
#include "imageWatermarkPlates.inl"

        // 진짜는 이보다 뚜렷하고, 그림이 없는 쪽은 이보다 훨씬 낮다.
        constexpr double CoarseMatch = .10, FineMatch = .12;

        struct Plate { const PlateData* data_; QImage picture_; };
        const std::vector<Plate>& plates()
        {
            static const auto Table = [] {
                std::vector<Plate> Result;
                for (const auto& Data : Plates) {
                    const auto Picture = QImage::fromData(QByteArray::fromBase64(Data.picture_)).convertToFormat(QImage::Format_RGB32);
                    if (!Picture.isNull()) Result.push_back({&Data,Picture});
                }
                return Result;
            }();
            return Table;
        }

        // 왼쪽 아래 구석에 맞춘 평면. 줄은 아래에서 위로 센다.
        struct Corner
        {
            int width_ = 0, height_ = 0;
            std::vector<float> gray_, red_, blue_; // 밝기와 두 색차
            Corner(const QImage& RGB, bool Tints) : width_(RGB.width()), height_(RGB.height()), gray_(size_t(width_)*height_)
            {
                if (Tints) { red_.resize(gray_.size()); blue_.resize(gray_.size()); }
                for (int Y = 0; Y < height_; ++Y) {
                    const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(height_-1-Y));
                    for (int X = 0; X < width_; ++X) {
                        const size_t At = size_t(Y)*width_+X;
                        const int Red = qRed(Row[X]), Green = qGreen(Row[X]), Blue = qBlue(Row[X]);
                        gray_[At] = (299*Red+587*Green+114*Blue)/1000.f;
                        if (!Tints) continue;
                        red_[At] = float(Red-Green);
                        blue_[At] = (Red+Green)*.5f-Blue;
                    }
                }
            }
        };

        // 그림의 윤곽이 장에 얼마나 비치는지. 만화의 짙은 선은 잘라, 선 몇 개가 결과를 정하지 못하게 한다.
        struct Trace { double amount_ = 0, match_ = 0; };
        Trace trace(const Corner& Picture, const Corner& Page, int Dx, int Dy, double Amount, int Step)
        {
            const float Most = float(Amount*130);
            double Up = 0, Ink = 0, Seen = 0;
            const int Right = std::min(Picture.width_-1,Page.width_-1-Dx), Top = std::min(Picture.height_-1,Page.height_-1-Dy);
            for (int Y = std::max(0,-Dy); Y < Top; Y += Step) {
                const auto* P = Picture.gray_.data()+size_t(Y)*Picture.width_;
                const auto* V = Page.gray_.data()+size_t(Y+Dy)*Page.width_+Dx;
                for (int X = std::max(0,-Dx); X < Right; ++X)
                    for (const auto [Next,Far] : {std::pair{1,1},std::pair{Picture.width_,Page.width_}}) {
                        const float Edge = P[X+Next]-P[X];
                        if (std::abs(Edge) < 24) continue;
                        const float Change = std::clamp(V[X+Far]-V[X],-Most,Most);
                        Up += Edge*Change;
                        Ink += Edge*Edge;
                        Seen += Change*Change;
                    }
            }
            return Ink <= 0 || Seen <= 0 ? Trace{} : Trace{Up/Ink,Up/std::sqrt(Ink*Seen)};
        }

        struct Place
        {
            const Plate* plate_ = nullptr;
            int width_ = 0, height_ = 0, x_ = 0, y_ = 0; // y_ 는 아랫변에서 센다
            Trace trace_;
        };

        QImage bottomLeft(const QImage& RGB, int Width, int Height)
        {
            return RGB.copy(0,RGB.height()-Height,Width,Height);
        }

        std::optional<Place> find(const QImage& RGB, std::stop_token Stop)
        {
            constexpr int Coarse = 100, Margin = 20;
            Place Best;
            for (const auto& Item : plates()) {
                const double Side = Item.data_->side_*RGB.width();
                if (Side < 40 || Side > 1200 || Side*1.25 > RGB.height()) continue;
                // 줄인 그림으로 이 구석에 있는지부터 가린다. 대부분의 쪽은 여기서 끝난다.
                const int Whole = qRound(Side*(Coarse+Margin)/Coarse);
                const Corner Page(bottomLeft(RGB,Whole,Whole).scaled(Coarse+Margin,Coarse+Margin,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32),false);
                const Corner Picture(Item.picture_.scaled(Coarse,Coarse,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32),false);
                const auto Here = trace(Picture,Page,0,0,Item.data_->amount_,1);
                if (Here.match_ < CoarseMatch || Here.match_ <= Best.trace_.match_) continue;
                // 다른 자리에서도 비슷하면 만화의 결이 우연히 닮은 것이다.
                double Other = 0;
                for (const auto [Dx,Dy] : {std::pair{8,0},{0,8},{14,0},{0,14},{12,12},{18,18}})
                    Other = std::max(Other,std::abs(trace(Picture,Page,Dx,Dy,Item.data_->amount_,1).match_));
                if (Here.match_ < 2.5*Other) continue;
                Best = {&Item,0,0,0,0,Here};
            }
            if (!Best.plate_ || Stop.stop_requested()) return {};
            // 사이트가 크기를 반올림한 방식까지 맞춘다. 한 화소만 어긋나도 글자의 테두리가 남는다.
            const int Side = qRound(Best.plate_->data_->side_*RGB.width());
            const Corner Page(bottomLeft(RGB,Side+8,Side+8),false);
            const int Step = std::max(1,Side/150);
            Place Exact;
            for (int Extra = -2; Extra <= 2; ++Extra) {
                if (Stop.stop_requested()) return {};
                const Corner Picture(Best.plate_->picture_.scaled(Side+Extra,Side+Extra,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32),false);
                for (int Dy = -2; Dy <= 2; ++Dy)
                    for (int Dx = -2; Dx <= 2; ++Dx) {
                        const auto Now = trace(Picture,Page,Dx,Dy,Best.plate_->data_->amount_,Step);
                        if (Now.match_ > Exact.trace_.match_) Exact = {Best.plate_,Side+Extra,Side+Extra,Dx,Dy,Now};
                    }
            }
            if (Exact.trace_.match_ < FineMatch) return {};
            return Exact;
        }

        // 되푼 자리에 그림이 얼마나 남는지. 덜 지우면 양수, 지나치게 지우면 음수다.
        double remains(const Corner& Picture, const Corner& Page, const Place& At, double Amount)
        {
            auto Clean = Page;
            for (int Y = std::max(0,-At.y_); Y < std::min(Picture.height_,Page.height_-At.y_); ++Y)
                for (int X = std::max(0,-At.x_); X < std::min(Picture.width_,Page.width_-At.x_); ++X) {
                    auto& V = Clean.gray_[size_t(Y+At.y_)*Page.width_+X+At.x_];
                    V = std::clamp(float((V-Amount*Picture.gray_[size_t(Y)*Picture.width_+X])/(1-Amount)),0.f,255.f);
                }
            return trace(Picture,Clean,At.x_,At.y_,At.plate_->data_->amount_,1).match_;
        }

        // 얹은 양은 사이트마다 정해져 있다. 망점과 선이 섞인 쪽에서 잰 값보다 정한 값이 정확하므로, 정한 값으로 그림이
        // 사라지지 않을 때만 사라지는 값을 찾는다. 어떤 값으로도 남으면 같은 그림이 아니다.
        std::optional<double> amount(const Corner& Picture, const Corner& Page, const Place& At)
        {
            const double Match = At.trace_.match_, Known = At.plate_->data_->amount_;
            const double Left = remains(Picture,Page,At,Known);
            // 아주 큰 쪽에서는 늘린 견본이 무뎌 테두리가 조금 남는다. 그만큼은 양이 다른 것으로 보지 않는다.
            if (std::abs(Left) < std::max(.04,Match*.5)) return Known;
            double Low = Left > 0 ? Known : .04, High = Left > 0 ? .85 : Known;
            for (int I = 0; I < 7; ++I) {
                const double Middle = (Low+High)/2;
                (remains(Picture,Page,At,Middle) > 0 ? Low : High) = Middle;
            }
            const double Result = (Low+High)/2;
            if (std::abs(remains(Picture,Page,At,Result)) < std::max(.04,Match*.25)) return Result;
            return {};
        }

        // 흑백으로 저장한 쪽에는 그림도 흑백으로 얹혀 있다. 쪽의 바탕색에 흔들리지 않게 색이 바뀌는 자리만 견준다.
        bool colored(const Corner& Picture, const Corner& Page, const Place& At, double Amount)
        {
            constexpr int Apart = 4; // JPEG 는 색을 두 화소씩 묶어 저장한다
            double Up = 0, Ink = 0;
            for (int Y = std::max(0,-At.y_); Y < std::min(Picture.height_,Page.height_-At.y_)-Apart; ++Y)
                for (int X = std::max(0,-At.x_); X < std::min(Picture.width_,Page.width_-At.x_)-Apart; ++X) {
                    const size_t P = size_t(Y)*Picture.width_+X, V = size_t(Y+At.y_)*Page.width_+X+At.x_;
                    for (const auto [Next,Far] : {std::pair{size_t(Apart),size_t(Apart)},std::pair{size_t(Apart)*Picture.width_,size_t(Apart)*Page.width_}})
                        for (const auto [Own,Seen] : {std::pair{&Picture.red_,&Page.red_},std::pair{&Picture.blue_,&Page.blue_}}) {
                            const float Edge = (*Own)[P+Next]-(*Own)[P];
                            if (std::abs(Edge) < 40) continue;
                            Up += Edge*std::clamp((*Seen)[V+Far]-(*Seen)[V],-60.f,60.f);
                            Ink += Edge*Edge;
                        }
                }
            return Ink > 0 && Up/Ink > Amount*.3;
        }
    }

    MarkRepair RepairPlates(const QImage& Page, std::stop_token Stop)
    try {
        MarkRepair Result;
        if (!Fits(Page.size()) || std::min(Page.width(),Page.height()) < 200) return Result;
        const auto RGB = Page.convertToFormat(QImage::Format_RGB32);
        if (RGB.isNull()) return Result;
        const auto Found = find(RGB,Stop);
        if (!Found) return Result;
        const auto& At = *Found;
        const auto Picture = At.plate_->picture_.scaled(At.width_,At.height_,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
        const auto Here = bottomLeft(RGB,At.width_+8,At.height_+8);
        const Corner Whole(Picture,true), Seen(Here,true);
        const auto Measured = amount(Whole,Seen,At);
        if (!Measured || Stop.stop_requested()) return Result;
        const double Amount = *Measured;
        const bool Tinted = colored(Whole,Seen,At,Amount);
        auto Out = Page.depth() >= 24 ? Page.copy() : RGB;
        if (Out.isNull()) return Result;
        const QRect Area = QRect(At.x_,Page.height()-At.height_-At.y_,At.width_,At.height_).intersected(Page.rect());
        for (int Y = Area.top(); Y <= Area.bottom(); ++Y) {
            const auto* Over = reinterpret_cast<const QRgb*>(Picture.constScanLine(Y-(Page.height()-At.height_-At.y_)));
            const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(Y));
            for (int X = Area.left(); X <= Area.right(); ++X) {
                const auto C = Over[X-At.x_];
                const int Gray = (299*qRed(C)+587*qGreen(C)+114*qBlue(C)+500)/1000;
                const auto Back = [&](int V, int Ink) { return Byte((V-Amount*(Tinted ? Ink : Gray))/(1-Amount)); };
                QColor Clean(Back(qRed(Row[X]),qRed(C)),Back(qGreen(Row[X]),qGreen(C)),Back(qBlue(Row[X]),qBlue(C)));
                Clean.setAlpha(Page.hasAlphaChannel() ? Page.pixelColor(X,Y).alpha() : 255);
                Out.setPixelColor(X,Y,Clean);
            }
        }
        if (Stop.stop_requested()) return Result;
        Result.image_ = Out;
        Result.items_.append({QStringLiteral("logo:")+QString::fromUtf8(At.plate_->data_->name_),MarkRepair::State::Restored,Area,std::abs(remains(Whole,Seen,At,Amount))/At.trace_.match_});
        return Result;
    } catch (...) { return {}; }
}
