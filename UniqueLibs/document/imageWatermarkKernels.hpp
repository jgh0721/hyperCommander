#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일
#include "imageWatermarkMarks.hpp"

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace hc::document::watermark::detail
{
    constexpr int MaxPixels = 24000000;
    // 한 장 전체에 대한 모형은 들고 있지 않는다. 채널별 임시 배열도 이 크기를 따른다.
    constexpr int MaxPattern = 512 * 1024;
    constexpr std::array<QPointF, 7> Anchors{{{0,0}, {.5,0}, {1,0}, {.5,.5}, {0,1}, {.5,1}, {1,1}}};
    inline bool Fits(QSize Size, int Limit = MaxPixels)
    {
        return !Size.isEmpty() && qint64(Size.width()) * Size.height() <= Limit;
    }
    inline bool Valid(const Mark& M)
    {
        return Fits(M.page_) && Fits(M.pattern_.size(), MaxPattern) && M.anchor_ >= 0 && M.anchor_ < 7 &&
            M.scaling_ >= 0 && M.scaling_ <= 2 && M.strength_ > 0 && M.strength_ <= 4 &&
            QRectF(QPointF(), M.page_).contains(M.center_) &&
            M.pattern_.format() == QImage::Format_RGBA8888 && M.mask_.format() == QImage::Format_Grayscale8 &&
            M.hole_.format() == QImage::Format_Grayscale8 && M.pattern_.size() == M.mask_.size() &&
            M.pattern_.size() == M.hole_.size();
    }
    inline uchar Byte(double V) { return uchar(std::clamp(int(V + .5), 0, 255)); }
    inline QPointF Offset(QSize Size, int Anchor)
    {
        const auto A = Anchors[Anchor];
        return {Size.width() * A.x(), Size.height() * A.y()};
    }
    inline double Scale(QSize Page, QSize Reference, int Mode)
    {
        return Mode == 1 ? double(Page.width()) / Reference.width() :
            Mode == 2 ? double(Page.height()) / Reference.height() : 1.;
    }
    inline QPointF Map(QPointF Center, QSize Page, QSize Reference, int Anchor, int Mode)
    {
        return Offset(Page, Anchor) + (Center - Offset(Reference, Anchor)) * Scale(Page, Reference, Mode);
    }
    inline QImage Plane(QSize Size)
    {
        QImage Result(Size, QImage::Format_Grayscale8);
        if (Result.isNull()) throw std::bad_alloc();
        Result.fill(0);
        return Result;
    }
    struct Sample
    {
        const MarkSample* source_;
        QSize size_;
        QImage gray_;
    };
    struct Seed
    {
        QRect area_;
        int ref_, anchor_, mode_, votes_;
        unsigned hits_ = 0;
        QImage prior_;
        QRect bounds_;
        std::array<QPoint,24> shifts_{};
        bool printed_ = false;
        QRect box_;
        int pixels_ = 0, seed_ = 0;
        double entropy_ = 0, density_ = 0, strength_ = 0, ratio_ = 0, parity_ = 0, jitter_ = 0;
        // 같은 자리의 정렬 후보를 먼저 비교해야 낮은 순위의 오탐이 되살아나지 않는다.
        bool RepeatedBadge() const
        {
            // 여러 출처가 섞인 책에서는 일부 화에만 촘촘한 배지가 찍힌다.
            const int Short = std::min(box_.width(),box_.height());
            const bool Badge = Short >= 60 && std::max(box_.width(),box_.height()) < 2.5*Short;
            return seed_ >= 1200 && density_ >= .25 && entropy_ >= .93 && jitter_ <= .2 &&
                ratio_ >= .3 && (parity_ >= .5 || Badge);
        }
        bool Accepted() const
        {
            if ((entropy_ < .9 && !(entropy_ > .8 && strength_ > .8)) || density_ < .2) return false;
            // 약한 칸선의 교차점과 작지만 또렷한 글자를 구별한다.
            return RepeatedBadge() || ((seed_ >= 300 || strength_ >= .7) && ratio_ >= .4);
        }
    };
    // 한 묶음을 표식의 근거로 삼는 가장 적은 장수
    constexpr int MinimumGroup = 5;
    // 같은 자리에 같은 획이 있는 장끼리 묶는다. 많은 칸에서 되풀이되는 묶음부터 돌려준다.
    QList<QList<int>> GroupPages(const QList<MarkTrace>& Traces, std::stop_token Stop);
    // 한 묶음에서 아는 표식을 지운 뒤에도 남는 표식만 배운다. 책에 인쇄된 것으로 보이면 돌려주지 않는다.
    QList<Mark> LearnGroup(const QList<MarkSample>& Samples, const QList<Mark>& Known, std::stop_token Stop);
    using Colors = std::vector<std::array<float,3>>;
    Colors Average(const Colors& Source, QSize Size, int R);
    // Old 대신 New 로 지우면 그 자리가 얼마나 거칠어지는지. 음수면 New 가 낫다.
    double Rougher(const Mark& Old, const Mark& New, const QList<MarkSample>& Samples, QRect Area, std::stop_token Stop);
    // 두 표식이 흰 종이에 남기는 색이 같은지. 로고는 같아도 그 위의 글자가 옮겨 찍힌 판은 다른 표식이다.
    bool Alike(const Mark& A, const Mark& B);
    // 여러 장의 같은 자리에 있어 함께 배워진 칸 테두리를 걷어 낸다. 표식이라 할 것이 남지 않으면 false.
    bool ClearRules(Mark& M);
    // 표본에서 M 을 지우고 똑같이 남는 획만큼 M 을 고친다. 자리는 Probe 로 잡는다. 표본이 모자라면 고치지 않는다.
    bool Refine(Mark& M, const Mark& Probe, const QList<MarkSample>& Samples, std::stop_token Stop);
    // 여러 장의 같은 자리에서 찾은 내장 로고. 이 표본으로 다듬었으면 samples_ 가 1 보다 크다.
    QList<Mark> AdoptSites(const QList<MarkSample>& Samples, std::stop_token Stop);
    // 배운 표식에 내장 로고가 아닌 잉크가 얼마나 섞였는지
    double Foreign(const Mark& Learned, const Mark& Site);
    // 두 표식이 같은 자리에 찍히는지
    bool SamePlace(const Mark& A, const Mark& B);
    QImage GrayImage(const QImage& Source);
    QImage Reduce(const QImage& Gray, QSize Size, std::stop_token Stop);
    QSizeF Reference(const std::vector<Sample>& Book);
    QList<Seed> Detect(const std::vector<Sample>& Book, QSize Page, std::stop_token Stop);
    // 투과율 18% 미만에서는 잡음이 다섯 배 넘게 커진다.
    constexpr double HoleAlpha = .82;
    QImage ProtectText(QImage& Holes,const QImage& Strokes,std::stop_token Stop);
    QImage GrowHoles(const QImage& Missing,const QImage& Limit);
    QImage Expand(const QImage& Mask, int X, int Y);
    QRgb Median(const QImage& Image, const QImage& Exclude, double* Scatter = nullptr);
    struct Fitted { QImage pattern_, mask_, signal_, inside_; bool ink_ = false; };
    std::vector<int> Kinds(const std::vector<QImage>& Stack, const QImage& White, const QImage& Mask, std::stop_token Stop);
    std::vector<QImage> Ordinary(const std::vector<QImage>& Stack,QRect Inside,std::stop_token Stop);
    QImage Silhouette(const QImage& D, const QImage& Mask);
    QImage Body(const QImage& Pattern, QRgb Paper, const QImage& Mask);
    void CacheBody(Mark& M, const QImage& Shape);
    QImage ReadBody(const Mark& M);
    Fitted Fit(const std::vector<QImage>& Stack, QRect Inside, std::stop_token Stop);
    struct Match
    {
        int index_ = -1;
        QRect area_;
        double score_ = 0;
        QImage pattern_, mask_, hole_;
        bool strong_ = false;
        double tint_ = -1; // 색차가 견본과 닮은 정도. 색이 없는 표식이면 음수.
    };
    QList<Match> Locate(const QImage& Page, QSize Original, const QList<Mark>& Marks, std::stop_token Stop);
}
