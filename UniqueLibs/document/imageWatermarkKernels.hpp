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
    // Slipped 는 이 자리에 다른 견본이 없어, 크게 어긋난 획도 밀려 찍힌 글자로 보고 고칠 때다.
    bool Refine(Mark& M, const Mark& Probe, const QList<MarkSample>& Samples, std::stop_token Stop, bool Slipped = true);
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
        QRectF whole_;     // 화소보다 잘게 맞춘 견본 전체의 자리. 맞추지 않았으면 비어 있다.
    };
    QList<Match> Locate(const QImage& Page, QSize Original, const QList<Mark>& Marks, std::stop_token Stop);
    // 책마다 다른 번호 자리는 되살릴 수 없지만, 밑이 고른 바탕이면 그 색을 안다. 메운 구멍의 화소 수를 돌려준다.
    int FillSiteNumbers(Match& F, const Mark& M, const QImage& RGB, QImage& Changed, QImage& Missing);
    // 표식 한 겹. 화소마다 불투명도(0~1)와 그만큼 곱한 잉크의 RGB(0~255)를 담는다.
    struct Layer
    {
        QSize size_;
        std::vector<std::array<float,4>> data_;
    };
    // 견본(RGBA8888)을 소수 화소 자리 Area 에 놓은 모습에서 Window 만큼을 잘라 낸다. 견본에서 한 번에 옮긴다.
    // Sharp 가 양수면 획의 가장자리를 세우고 음수면 흐린다.
    Layer Place(const QImage& Pattern, QRectF Area, QRect Window, double Sharp = 0);
    // 같은 표식이라도 장마다 한두 화소 비껴 찍히고 크기와 짙기가 조금씩 다르다. 되살린 그림에 표식의 윤곽이 가장 적게 남는
    // 자리와 짙기를 찾는다. 여러 책을 겹쳐 만든 견본은 획의 가장자리가 흐려서, 또렷함을 따로 맞추지 않으면 짙기가 부풀려져
    // 색이 있는 바탕이 과하게 빠진다. rest_ 와 plain_ 은 그렇게 되살렸을 때와 손대지 않았을 때 남는 윤곽이고, 잴 수 없으면 음수다.
    struct Placement
    {
        QRectF area_;
        double strength_ = 1, rest_ = -1, plain_ = -1, sharp_ = 0;
    };
    Placement Refit(const QImage& Page, const QImage& Pattern, QRectF Area, double Strength, bool Move, std::stop_token Stop);
    // Pattern 을 Size 만 한 크기로 찍은 자국과 가장 닮은 자리. 닮은 정도(0~1)가 Least 를 넘는 것만 닮은 순서로 돌려준다.
    // Home 이 있으면 그 둘레 몇 화소만, 없으면 장 전체를 본다.
    struct Likeness { QPointF pos_; double score_; };
    QList<Likeness> Seek(const QImage& Page, const QImage& Pattern, QSizeF Size, std::optional<QPointF> Home, double Least, std::stop_token Stop);
    // 정말 그 표식이면 맞추기가 제자리에서 끝난다. 닮기만 한 그림에서는 짙기가 바닥까지 내려가거나 크기가 엉뚱하게 줄어든다.
    bool Settled(const Placement& Fit, QRectF Area);
    // 표식 자리를 지나는 원화의 가는 선. 옅은 선은 한 화소씩 보면 표식의 자국과 구별되지 않지만, 획이 없는 곳에서부터 곧게 이어져
    // 들어온다. 획 밑에서도 같은 짙기로 이어지는 만큼을 돌려준다. 구멍을 건너 다시 나타나면 그 사이도 잇는다.
    // Loose 이면 견본이 이 책에서 배운 것이 아니라고 보고, 표식 밖에서도 보이는 선만 돌려준다.
    QImage Threads(const QImage& Window, const Layer& Ink, const QImage& Skip, std::stop_token Stop, bool Loose = false);
    // 되살린 창(RGBA8888)에서, 고른 바탕 위에 옅게 남은 표식의 자국을 바로 그 자리의 바탕색으로 덮는다. 자국은 바탕보다
    // 어둡기도 밝기도 하다. 표식 밖에서 이어져 들어오는 원화의 선과 망점은 남긴다. Skip 은 채울 구멍이라 읽지도 쓰지도 않는다.
    // Loose 이면 문구나 원판이 다른 판일 수 있다고 보고, 매끈한 바탕에서 표식 자리에 갇힌 옅은 조각까지 지운다.
    // Calm 은 매끈한 종이로 칠 잔물결의 크기다. 자리와 글자를 아는 표식은 종이가 JPEG 때문에 조금 거칠어도 된다.
    void Flatten(QImage& Window, const Layer& Ink, const QImage& Skip, std::stop_token Stop, bool Loose = false, int Calm = 1);
    // 글자가 검고 불투명해 밑이 비치지 않는 표식인지. 가장자리의 번짐까지 짙어서 짙기로 로고와 원화를 가를 수 없고, 되살릴 결도 없다.
    bool Solid(const Layer& Ink);
    // 표식을 지우기 전의 화면에서 이 표식만으로는 나올 수 없게 어두운 화소. 짧은 획이라도 그 밑에 원화가 있다는 증거다.
    QImage Inked(const QImage& Before, const Layer& Ink, std::stop_token Stop);
    // 견본과 다른 판이 덮은 자리(Body)에 쪽수나 대사, 그림처럼 다시 그리면 사라질 획이 많은지. 어두운 바탕이라 알 수 없으면 false.
    bool Occupied(const QImage& Before, const Layer& Ink, const QImage& Body, std::stop_token Stop);
    // 되살린 창에서 원화의 결(망점, 빗금)이 표식 바깥의 결과 이어지는 곳. Wide 는 창보다 넓게 자른 원래 장이고 창은 그 안의 At 에 놓인다.
    // 결은 바탕과 조금만 다른 점들이라, 고른 종이처럼 다루면 한 색으로 뭉개진다. Exact 면 이 책에서 배운 견본이라 남은 자국이 거의 없다.
    QImage Woven(const QImage& Wide, QPoint At, const QImage& Window, const Layer& Ink, const QImage& Skip, bool Exact, std::stop_token Stop);
    // 질감이 있는 바탕에서 표식의 바깥 윤곽을 따라 남은 가는 선을 바로 바깥의 원화로 메운다.
    void Seam(QImage& Window, const Layer& Ink, const QImage& Skip, std::stop_token Stop, bool Exact = false);
    // 역계산하며 커진 잡음을 바로 둘레의 결만큼 낮춘다.
    void Grain(QImage& Window, const Layer& Ink, const QImage& Skip, std::stop_token Stop);
    // 견본이 어긋났거나 짙기를 잘못 쟀다는 것만으로는 설명되지 않을 만큼 둘레와 다른 화소. 대사와 칸 선처럼 반드시 남겨야 할 원화다.
    QImage Firm(const QImage& Window, const Layer& Ink, const QImage& Skip, std::stop_token Stop);
    // 둘레가 모두 고른 바탕이고 구멍으로 들어가는 선이 없는 곳은 AI 에 맡기지 않고 그 바탕색으로 메운다. 메운 화소는 Holes 에서 지운다.
    // 구멍 안의 Art 는 그 자리를 건너 이어지는 선이다.
    // Drawn 은 원화임이 이미 드러나 남겨 둔 획이다. 주면 그 획 때문에 나머지 종이를 비워 두지 않는다.
    int FillFlat(QImage& Window, const Layer& Ink, const QImage& Art, QImage& Holes, std::stop_token Stop, const QImage& Drawn = {});
    // 지운 창에 표식의 윤곽이 아직 보이는 곳. 같은 견본을 옆으로 옮겨 놓았을 때보다 뚜렷이 닮은 칸만 자국으로 보고, 그 칸의 획을 돌려준다.
    // 보이는 곳이 없으면 비어 있다. 견본의 폭이 어긋나 윤곽 바로 바깥까지 남은 가는 줄은 255, 나머지는 128 이다. 표식의 윤곽만 따라 남은 줄은 원화로 잘못 본 것이므로 Art 에서 뺀다.
    QImage Visible(const QImage& Window, const Layer& Ink, const QImage& Skip, QImage& Art, std::stop_token Stop);
    // 화마다 번호가 다르거나 문구가 다른 판이면 그 자리에 없는 획을 뺀 셈이 되어 글자가 거꾸로 찍힌다. 그런 칸에서 표식이 덮은 화소를 모두 돌려준다.
    QImage Misfit(const QImage& Window, const Layer& Ink, const QImage& Skip, std::stop_token Stop);
    // 표식이 덮은 자리에 원화(Art, Firm 이 돌려준 것)가 적은가. 적을 때만 그 자리를 통째로 다시 그려도 된다.
    bool Uncrowded(const Layer& Ink, const QImage& Art);
    // 글자뿐이고 획이 종이를 뚜렷이 어둡게 하는 로고인가. 그만큼 짙으면 견본이 조금만 달라도 되살린 자리에 글자 모양이 남는다.
    bool Bold(const QImage& Pattern);
}
