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
#include <QHash>
#include <QCache>
#include <QLineF>
#include <algorithm>
#include <cmath>
#include <emmintrin.h>
#include <optional>

namespace hc::document::watermark
{
    using namespace detail;
    namespace
    {
#include "imageWatermarkSites.inl"

        constexpr QSize Reference900{900,1286};
        constexpr int Coarse = 360, Step = 2, Rim = 4;

        // 가로와 세로 기울기를 번갈아 담는다.
        struct Slopes
        {
            int width_ = 0, height_ = 0;
            std::vector<qint16> values_;
            const qint16* Row(int Y) const { return values_.data()+size_t(Y)*width_*2; }
        };
        Slopes slopes(const QImage& Gray)
        {
            Slopes S{Gray.width(),Gray.height(),std::vector<qint16>(size_t(Gray.width())*Gray.height()*2)};
            for (int Y = 1; Y+1 < S.height_; ++Y) {
                const auto *Up = Gray.constScanLine(Y-1), *Row = Gray.constScanLine(Y), *Down = Gray.constScanLine(Y+1);
                auto* Out = S.values_.data()+size_t(Y)*S.width_*2;
                for (int X = 1; X+1 < S.width_; ++X) {
                    Out[2*X] = qint16(Row[X+1]-Row[X-1]);
                    Out[2*X+1] = qint16(Down[X]-Up[X]);
                }
            }
            return S;
        }
        struct Stencil
        {
            double scale_ = 1;
            Slopes slopes_;
            int limit_ = 0;
            double energy_ = 0;
            // 다른 모서리를 볼 때는 먼저 4×4 칸마다 가장 뚜렷한 획의 방향만 본다.
            // 비교할 장의 줄 너비로 이동량을 미리 계산한다.
            struct Edge { int index_ = 0, value_ = 0, row_ = 0; };
            std::array<Edge,16> edges_{};
            int threshold_ = 0;
            void Prepare()
            {
                const auto& S = slopes_;
                for (int Y = 0; Y < S.height_; ++Y) {
                    const auto* Row = S.Row(Y);
                    for (int X = 0; X < 2*S.width_; ++X) {
                        auto& E = edges_[4*(4*Y/S.height_)+2*X/S.width_];
                        if (std::abs(Row[X]) > std::abs(E.value_)) E = {2*Y*(Coarse+32)+X,Row[X],Y};
                    }
                }
                for (const auto& E : edges_) threshold_ += std::min(limit_,std::abs(E.value_))*std::abs(E.value_);
            }
            // 한 줄에서 이웃한 네 자리의 검사를 함께 한다. 주어진 방향의 기울기만 곱한다.
            int Four(const Slopes& Page, int X, int Y) const
            {
                const auto* P = Page.Row(Y)+2*X;
                const auto High = _mm_set1_epi16(short(limit_)), Low = _mm_set1_epi16(short(-limit_));
                auto Dot = _mm_setzero_si128();
                for (const auto& E : edges_) {
                    const auto V = _mm_max_epi16(Low,_mm_min_epi16(High,_mm_loadu_si128(reinterpret_cast<const __m128i*>(P+E.index_))));
                    Dot = _mm_add_epi32(Dot,_mm_madd_epi16(V,_mm_set1_epi32(quint16(E.value_))));
                }
                const auto Good = _mm_cmpgt_epi32(_mm_add_epi32(Dot,Dot),_mm_set1_epi32(threshold_));
                return _mm_movemask_ps(_mm_castsi128_ps(Good));
            }
            bool Promising(const Slopes& Page, int X, int Y, int Factor = 2) const
            {
                if (X < 0 || Y < 0 || X+slopes_.width_ > Page.width_ || Y+slopes_.height_ > Page.height_) return false;
                const auto* P = Page.Row(Y)+2*X;
                int Dot = 0;
                const int Extra = 2*(Page.width_-Coarse-32);
                for (const auto& E : edges_) Dot += E.value_*std::clamp<int>(P[E.index_+Extra*E.row_],-limit_,limit_);
                return Dot*Factor > threshold_;
            }
        };
        Stencil stencil(const QImage& Gray, double S, double Unit)
        {
            Stencil T;
            T.scale_ = S;
            T.slopes_ = slopes(Gray.scaled((QSizeF(Gray.size())*S*Unit).toSize(),Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8));
            std::array<int,512> Histogram{};
            const auto& V = T.slopes_.values_;
            for (size_t I = 0; I < V.size(); I += 2) ++Histogram[std::min(511,std::max(std::abs(V[I]),std::abs(V[I+1])))];
            size_t Tail = 0;
            int Level = 511;
            while (Level > 6 && (Tail += Histogram[Level])*66 < V.size()) --Level;
            T.limit_ = Level;
            for (int Y = 0; Y < T.slopes_.height_; Y += Step) {
                const auto* Row = T.slopes_.Row(Y);
                for (int X = 0; X < 2*T.slopes_.width_; ++X) T.energy_ += double(Row[X])*Row[X];
            }
            return T;
        }
        // 같은 크기로 다시 찾을 때는 내장 견본의 기울기를 한 번만 계산한다.
        // 크기가 같은 보간 결과만 공유한다. 실제 배율은 후보마다 다르다.
        const Stencil& scaledStencil(const QImage& Gray, double Scale, double Unit)
        {
            const auto Size = (QSizeF(Gray.size())*Scale*Unit).toSize();
            using Key = std::pair<qint64,QSize>;
            constexpr int Limit = 8*1024*1024;
            thread_local QCache<Key,Stencil> Cache(Limit);
            const Key Id{Gray.cacheKey(),Size};
            if (const auto* Hit = Cache.object(Id)) return *Hit;
            auto Data = std::make_unique<Stencil>(stencil(Gray,Scale,Unit));
            const auto Bytes = qsizetype(sizeof(Stencil)+sizeof(qint16)*Data->slopes_.values_.size());
            if (Bytes > Limit) {
                thread_local Stencil Large;
                Large = std::move(*Data);
                return Large;
            }
            const auto* Result = Data.get();
            Cache.insert(Id,Data.release(),Bytes);
            return *Result;
        }

        struct Likeness { double score_ = 0, gain_ = 0; };
        // 원화의 짙은 선이 점수를 휘두르지 않게, 견본에서 나올 수 있는 만큼만 기울기를 센다.
        // 한 블록을 벡터로 누적하고 마지막에만 수평 합을 낸다.
        // 한 레인에 최대 2*255*255 씩 더하므로 8192 회마다 비운다.
        double total(__m128i V)
        {
            alignas(16) int Sum[4];
            _mm_store_si128(reinterpret_cast<__m128i*>(Sum),V);
            return double(Sum[0])+Sum[1]+Sum[2]+Sum[3];
        }
        Likeness compare(const Slopes& Page, const Stencil& T, int X, int Y)
        {
            const auto& S = T.slopes_;
            if (X < 0 || Y < 0 || X+S.width_ > Page.width_ || Y+S.height_ > Page.height_ || T.energy_ <= 0) return {};
            const auto High = _mm_set1_epi16(short(T.limit_)), Low = _mm_set1_epi16(short(-T.limit_));
            double Cross = 0, Energy = 0;
            const int Count = 2*S.width_;
            auto C = _mm_setzero_si128(), E = _mm_setzero_si128();
            int Blocks = 0;
            for (int R = 0; R < S.height_; R += Step) {
                const auto *A = S.Row(R), *B = Page.Row(Y+R)+2*X;
                if (Blocks+Count/8 > 8192) {
                    Cross += total(C); Energy += total(E);
                    Blocks = 0;
                    C = E = _mm_setzero_si128();
                }
                Blocks += Count/8;
                int I = 0;
                for (; I+8 <= Count; I += 8) {
                    const auto V = _mm_max_epi16(Low,_mm_min_epi16(High,_mm_loadu_si128(reinterpret_cast<const __m128i*>(B+I))));
                    C = _mm_add_epi32(C,_mm_madd_epi16(V,_mm_loadu_si128(reinterpret_cast<const __m128i*>(A+I))));
                    E = _mm_add_epi32(E,_mm_madd_epi16(V,V));
                }
                for (; I < Count; ++I) {
                    const int V = std::clamp<int>(B[I],-T.limit_,T.limit_);
                    Cross += V*A[I];
                    Energy += V*V;
                }
            }
            Cross += total(C); Energy += total(E);
            return {Energy > 0 ? Cross/std::sqrt(Energy*T.energy_) : 0,Cross/T.energy_};
        }

        // 가로선 하나가 글자 띠와 우연히 맞아도 세로획은 맞지 않는다.
        bool bothDirections(const Slopes& Page, const Stencil& T, QPoint P)
        {
            const auto& S = T.slopes_;
            if (P.x() < 0 || P.y() < 0 || P.x()+S.width_ > Page.width_ || P.y()+S.height_ > Page.height_) return false;
            double Energy[2]{}, Cross[2]{};
            for (int Y = 0; Y < S.height_; ++Y) {
                const auto *A = S.Row(Y), *B = Page.Row(P.y()+Y)+2*P.x();
                for (int X = 0; X < 2*S.width_; ++X) {
                    Energy[X%2] += A[X]*A[X];
                    Cross[X%2] += A[X]*std::clamp<int>(B[X],-T.limit_,T.limit_);
                }
            }
            return Cross[0] > .08*Energy[0] && Cross[1] > .08*Energy[1];
        }

        // DL-Raw 와 제이마나의 옅은 띠는 흑백 원화가 복잡해도 색차에는 획만 남는다.
        // 실제 크기와 여백이 알려진 판에 한해 작은 영역에서 한 번 더 찾는다.
        QImage chroma(const QImage& Image)
        {
            const auto RGB = Image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
            auto Out = Plane(Image.size());
            for (int Y = 0; Y < Image.height(); ++Y) {
                const auto* P = RGB.constScanLine(Y);
                auto* Row = Out.scanLine(Y);
                for (int X = 0; X < Image.width(); ++X, P += 4) Row[X] = uchar(128+(P[0]-P[2])/2);
            }
            return Out;
        }

        void coverNumber(Mark& M, const QImage& Number);
        struct Site
        {
            Mark mark_;
            std::shared_ptr<const Mark> prepared_; // 한 장 경로에서만 쓰는, 번호 자리를 포함한 원본
            QImage number_;
            QImage gray_; // 흰 종이에 찍은 모습. 둘레에 Rim 만큼 여백을 둔다.
            QImage midtone_; // 회색 종이에서는 흰 획도 보이고, 옅은 원형 테두리의 대비가 바뀐다.
            std::vector<Stencil> coarse_, muted_;
            std::optional<Stencil> chroma_, native_, nativeMid_;
            bool small_ = false, fixed_ = false, corners_ = false;
            std::array<int,8> columns_{};
            int index_ = 0, family_ = 0;
            // 로고는 모서리에 붙어 있고 책마다 크기만 다르다. 글자 띠는 크기가 비슷하고 여백이 다르다.
            int Reach() const { return small_ ? 6 : 1; }
        };
        std::vector<Site> load()
        {
            std::vector<Site> Result;
            int Index = 0;
            for (const auto& Data : Sites) {
                Site S;
                auto& M = S.mark_;
                M.id_ = QStringLiteral("logo:%1#%2").arg(QString::fromUtf8(Data.name_)).arg(++Index);
                M.pattern_ = QImage::fromData(QByteArray::fromBase64(Data.pattern_)).convertToFormat(QImage::Format_RGBA8888);
                const auto Shape = QImage::fromData(QByteArray::fromBase64(Data.shape_)).convertToFormat(QImage::Format_Grayscale8);
                if (M.pattern_.isNull() || Shape.size() != M.pattern_.size()) continue;
                M.anchor_ = Data.anchor_;
                M.scaling_ = 1;
                M.solid_ = Data.solid_;
                M.page_ = QSize(Data.reference_,Reference900.height());
                M.center_ = {Data.x_,Data.y_};
                M.pages_ = M.samples_ = 1;
                M.pattern_.setText(QStringLiteral("paper"),QString::number(qRgb(255,255,255)));
                M.mask_ = Plane(Shape.size());
                M.hole_ = Plane(Shape.size());
                auto Number = Plane(Shape.size());
                bool Numbered = false;
                S.gray_ = QImage(Shape.size()+QSize(2*Rim,2*Rim),QImage::Format_Grayscale8);
                S.gray_.fill(255);
                S.midtone_ = QImage(S.gray_.size(),QImage::Format_Grayscale8);
                S.midtone_.fill(128);
                for (int Y = 0; Y < Shape.height(); ++Y) {
                    const auto *Row = Shape.constScanLine(Y), *Ink = M.pattern_.constScanLine(Y);
                    auto *Mask = M.mask_.scanLine(Y), *Hole = M.hole_.scanLine(Y), *Digit = Number.scanLine(Y);
                    auto *Gray = S.gray_.scanLine(Y+Rim)+Rim, *Mid = S.midtone_.scanLine(Y+Rim)+Rim;
                    for (int X = 0; X < Shape.width(); ++X, Ink += 4) {
                        Mask[X] = Row[X] & 1 ? 255 : 0;
                        Hole[X] = Row[X] & 2 ? 255 : 0;
                        Digit[X] = Row[X] & 4 ? 255 : 0;
                        Numbered |= Digit[X] != 0;
                        const int Level = qGray(Ink[0],Ink[1],Ink[2]);
                        Gray[X] = Byte(255-Ink[3]*(255-Level)/255.);
                        Mid[X] = Byte(128-Ink[3]*(128-Level)/255.);
                    }
                }
                if (!Valid(M)) continue;
                if (Numbered) S.number_ = Number;
                auto Prepared = std::make_shared<Mark>(M);
                coverNumber(*Prepared,S.number_);
                S.prepared_ = std::move(Prepared);
                S.small_ = std::min(Shape.width(),Shape.height()) < 80;
                S.index_ = Index;
                S.fixed_ = Data.fixed_;
                S.columns_ = Data.columns_;
                S.corners_ = Data.corners_;
                if (S.fixed_) {
                    S.native_ = stencil(S.gray_,1,1);
                    S.native_->Prepare();
                    if (!S.small_ && !M.solid_ && M.anchor_ != 3)
                        S.nativeMid_ = stencil(S.midtone_,1,1);
                }
                S.family_ = Data.family_ ? Data.family_ : Index;
                if (Data.family_ && S.small_) {
                    auto Tone = stencil(chroma(M.pattern_),1,1);
                    if (Tone.energy_ >= 100000) S.chroma_ = std::move(Tone);
                }
                if (!Data.family_ && !Data.fixed_) {
                    const double Unit = double(Coarse)/Data.reference_;
                    if (S.small_) for (const double Scale : {.94,.97,1.,1.03,1.06}) S.coarse_.push_back(stencil(S.gray_,Scale,Unit));
                    else for (double Scale = .58; Scale < 1.32; Scale *= 1.02) S.coarse_.push_back(stencil(S.gray_,Scale,Unit));
                    for (auto& T : S.coarse_) {
                        T.Prepare();
                        if (!M.solid_ && std::min(Shape.width(),Shape.height()) > 100 && T.scale_ >= .75)
                            S.muted_.push_back(stencil(S.midtone_,T.scale_,Unit));
                    }
                }
                Result.push_back(std::move(S));
            }
            return Result;
        }
        const std::vector<Site>& table()
        {
            static const auto Table = load();
            return Table;
        }

        // 견본의 가운데가 놓일 자리. 로고는 가까운 모서리에서 잰 여백과 함께 커지고 작아진다.
        QPointF predict(const Mark& M, QSizeF Page, double S)
        {
            const double U = Page.width()/M.page_.width()*S;
            const auto At = [&](double Value, double Reference, double Size, double Anchor) { return Size*Anchor+(Value-Reference*Anchor)*U; };
            return {At(M.center_.x(),M.page_.width(),Page.width(),Anchors[M.anchor_].x()),
                At(M.center_.y(),M.page_.height(),Page.height(),Anchors[M.anchor_].y())};
        }
    }

    namespace
    {
        // 견본을 화소 격자에 놓고, 장 밖으로 나간 여백은 잘라 낸다. 표식을 찾을 때는 장 안의 자리만 보므로 그대로 두면 그만큼 어긋난다.
        bool settle(Mark& M, QImage* Number = nullptr)
        {
            const QRect Whole((M.center_-QRectF(M.pattern_.rect()).center()).toPoint(),M.pattern_.size());
            const auto Inside = Whole.intersected(QRect({},M.page_));
            if (Inside.width() < 8 || Inside.height() < 8) return false;
            if (!M.frame_.isEmpty()) M.frame_.translate(Whole.topLeft()-Inside.topLeft());
            if (Inside != Whole)
                for (auto* Image : {&M.pattern_,&M.mask_,&M.hole_,Number})
                    if (Image && !Image->isNull()) *Image = Image->copy(Inside.translated(-Whole.topLeft()));
            M.center_ = QPointF(Inside.topLeft())+QRectF(QPointF(),Inside.size()).center();
            return true;
        }

        // 이 크기로 줄인 견본의 번호 자리
        QImage number(const Mark& M)
        {
            for (const auto& S : table())
                if (S.mark_.id_ == M.id_)
                    return S.number_.isNull() ? QImage() : S.number_.scaled(M.pattern_.size(),Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
            return {};
        }

        // 정수 격자에서 찾은 자리의 잔차를 기울기 변화로 푼다.
        // 왼쪽과 오른쪽의 오차가 같으면 이동이고, 반대이면 폭이 다르다. 세로도 같다.
        struct Correction
        {
            double weight_ = 0, first_ = 0, second_ = 0, offset_ = 0, slope_ = 0;
            void Add(double Position, double Derivative, double Error)
            {
                const double Weight = Derivative*Derivative;
                weight_ += Weight;
                first_ += Weight*Position;
                second_ += Weight*Position*Position;
                offset_ += Derivative*Error;
                slope_ += Derivative*Error*Position;
            }
            std::pair<double,double> Fit(double Unit) const
            {
                const double D = weight_*second_-first_*first_;
                if (weight_ < 1000 || D < .02*weight_*weight_) return {};
                const double Shift = std::clamp((second_*offset_-first_*slope_)/D,-.55,.55);
                const double Size = std::clamp((weight_*slope_-first_*offset_)/D,-.5,.5);
                return {Unit*Shift,Unit*Size};
            }
        };
        void alignInk(Mark& M, const QImage& Original, const Slopes& Page, const Stencil& T, QPoint P, double Gain)
        {
            const auto& S = T.slopes_;
            Correction H, V;
            for (int Y = 1; Y+1 < S.height_; ++Y) {
                const auto *A = S.Row(Y), *Up = S.Row(Y-1), *Down = S.Row(Y+1), *B = Page.Row(Y+P.y())+2*P.x();
                for (int X = 2; X < 2*(S.width_-1); ++X) {
                    const double Error = A[X]-B[X]/Gain;
                    if (std::abs(Error) > T.limit_) continue;
                    H.Add((2.*(X/2)+1)/S.width_-1,.5*(A[X+2]-A[X-2]),Error);
                    V.Add((2.*Y+1)/S.height_-1,.5*(Down[X]-Up[X]),Error);
                }
            }
            const auto [Dx,Dw] = H.Fit(1.);
            const auto [Dy,Dh] = V.Fit(1.);
            if (std::max(std::abs(Dx)+std::abs(Dw),std::abs(Dy)+std::abs(Dh)) < .16) return;
            // 격자가 이미 바뀐 그림을 또 보간하면 획이 무뎌져 진한 판으로 오인한다.
            // 원래 견본에서 바로 읽고, 실제 획과의 일치도가 좋아질 때만 채택한다.
            const auto Ink = Original.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
            const int W = M.pattern_.width(), Height = M.pattern_.height();
            const auto Corner = (M.center_-QPointF(W*.5,Height*.5)).toPoint()+QPoint(16,16);
            const auto Measure = [&](const QImage& Pattern) {
                auto Gray = Plane(Pattern.size());
                for (int Y = 0; Y < Height; ++Y) {
                    const auto* Pixel = Pattern.constScanLine(Y);
                    auto* Row = Gray.scanLine(Y);
                    for (int X = 0; X < W; ++X, Pixel += 4)
                        Row[X] = Byte(255-Pixel[3]*(255-qGray(Pixel[0],Pixel[1],Pixel[2]))/255.);
                }
                return compare(Page,stencil(Gray,1,1),Corner.x(),Corner.y());
            };
            auto Result = M.pattern_.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
            for (int Y = 0; Y < Height; ++Y) {
                const double Sy = std::clamp((Y+.5-Dy-Dh*((2.*Y+1)/Height-1))*Ink.height()/Height-.5,0.,double(Ink.height()-1));
                const int Top = int(Sy);
                const auto *A = Ink.constScanLine(Top), *B = Ink.constScanLine(std::min(Top+1,Ink.height()-1));
                auto* Out = Result.scanLine(Y);
                for (int X = 0; X < W; ++X, Out += 4) {
                    const double Sx = std::clamp((X+.5-Dx-Dw*((2.*X+1)/W-1))*Ink.width()/W-.5,0.,double(Ink.width()-1));
                    const int Left = int(Sx), Right = std::min(Left+1,Ink.width()-1);
                    const auto At = [&](const uchar* Row, int C) {
                        return Row[4*Left+C]+(Sx-Left)*(Row[4*Right+C]-Row[4*Left+C]);
                    };
                    for (int C = 0; C < 4; ++C) Out[C] = Byte((1-(Sy-Top))*At(A,C)+(Sy-Top)*At(B,C));
                }
            }
            Result = Result.convertToFormat(QImage::Format_RGBA8888);
            const auto After = Measure(Result);
            if (After.gain_ < .5 || After.gain_ > 1.2 || After.score_ < Measure(M.pattern_).score_+.006) return;
            M.pattern_ = std::move(Result);
            // 역방향 표본 좌표를 다시 풀어 원래 견본의 정확한 앞뒤 모서리를 기록한다.
            const double XScale = W/(W-2*Dw), YScale = Height/(Height-2*Dh);
            M.frame_ = QRectF((Dx-Dw)*XScale,(Dy-Dh)*YScale,W*XScale,Height*YScale);
            for (int Y = 0; Y < Height; ++Y) {
                auto* Mask = M.mask_.scanLine(Y);
                const auto* Row = M.pattern_.constScanLine(Y);
                for (int X = 0; X < W; ++X) if (Row[4*X+3] >= 10) Mask[X] = 255;
            }
        }

        bool Together(const Mark& A, const Mark& B)
        {
            // 왼쪽 아래 배지와 아래 가운데 주소가 일부 겹쳐 찍히기도 한다.
            const int Width = A.anchor_ == B.anchor_ ? std::max(A.pattern_.width(),B.pattern_.width())
                                                     : std::min(A.pattern_.width(),B.pattern_.width());
            return QLineF(A.center_,B.center_).length() < Width*.4;
        }

        // 두 견본을 저마다 지워 보고, 넓은 면이 서로 다른 자리에 남는 가장자리를 견준다.
        struct Lean
        {
            // 앞은 넓은 면, 뒤는 그 밖의 획. 얻은 것이 양수면 둘째 견본으로 지웠을 때 가장자리가 덜 남는다.
            double gain_[2]{}, weight_[2]{};
            void Add(const Lean& Other) { for (int I = 0; I < 2; ++I) { gain_[I] += Other.gain_[I]; weight_[I] += Other.weight_[I]; } }
            Lean Back() const { return {{-gain_[0],-gain_[1]},{weight_[0],weight_[1]}}; }
            // Sure 는 넓은 면이 뚜렷이 기울었다고 볼 정도
            bool Second(double Sure) const
            {
                // 믿을 만한 가장자리의 양, 획은 같다고 볼 정도
                constexpr double Enough = 12000, Same = .1;
                // 획까지 같은 쪽으로 기울면 모양이 아니라 짙기가 다른 견본이다. 짙기는 지울 때 다시 맞추므로 바꾸지 않는다.
                // 획에서 잃는 것이 면에서 얻는 것보다 많아도 맞는 견본이 아니다.
                return weight_[0] >= Enough && gain_[0] > Sure*weight_[0] && gain_[1] < Same*weight_[1] && gain_[0]+gain_[1] > 0;
            }
        };
        Lean faces(const QImage& Gray, const Mark& First, const Mark& Second)
        {
            // 획은 이보다 좁고, 견본의 잡음은 이보다 옅다. 원화의 짙은 선 하나가 답을 정하지 않게 화소마다 셀 만큼을 묶는다.
            constexpr int Radius = 2;
            constexpr float Least = 16, Edge = 4, Most = 24;
            const auto Area = [](const Mark& M) { return QRect((M.center_-QRectF(M.pattern_.rect()).center()).toPoint(),M.pattern_.size()); };
            const auto Box = Area(First).united(Area(Second)).adjusted(-3,-3,3,3).intersected(Gray.rect());
            if (Box.width() < 16 || Box.height() < 16) return {};
            const int W = Box.width(), H = Box.height();
            std::vector<float> Alpha[2], Ink[2];
            auto Skip = Plane(Box.size());
            for (int K = 0; K < 2; ++K) {
                const auto& M = K ? Second : First;
                Alpha[K].resize(size_t(W)*H);
                Ink[K].resize(size_t(W)*H);
                const auto Digits = number(M);
                const auto Top = Area(M).topLeft()-Box.topLeft();
                for (int Y = 0; Y < M.pattern_.height(); ++Y) {
                    if (Y+Top.y() < 0 || Y+Top.y() >= H) continue;
                    const auto* P = M.pattern_.constScanLine(Y);
                    const auto* Digit = Digits.isNull() ? nullptr : Digits.constScanLine(Y);
                    for (int X = 0; X < M.pattern_.width(); ++X) {
                        if (X+Top.x() < 0 || X+Top.x() >= W) continue;
                        const auto I = size_t(Y+Top.y())*W+X+Top.x();
                        const float A = std::min(.86f,P[4*X+3]/255.f);
                        Alpha[K][I] = A;
                        Ink[K][I] = A*qGray(P[4*X],P[4*X+1],P[4*X+2]);
                        if (Digit && Digit[X] >= 32) Skip.scanLine(Y+Top.y())[X+Top.x()] = 255;
                    }
                }
            }
            // 흰 종이나 검은 바탕에서 한쪽 견본만 뚜렷이 짙거나 옅은 덩어리
            auto Wide = Plane(Box.size());
            for (const float Paper : {255.f,0.f})
                for (const float Sign : {1.f,-1.f}) {
                    auto Rest = Plane(Box.size());
                    bool Any = false;
                    for (int Y = 0; Y < H; ++Y) {
                        auto* Row = Rest.scanLine(Y);
                        for (int X = 0; X < W; ++X) {
                            const auto I = size_t(Y)*W+X;
                            const bool Same = Sign*(Ink[1][I]-Ink[0][I]-Paper*(Alpha[1][I]-Alpha[0][I])) < Least;
                            Row[X] = Same ? 255 : 0;
                            Any |= !Same;
                        }
                    }
                    if (!Any) continue;
                    auto Core = Expand(Rest,Radius,Radius);
                    for (int Y = 0; Y < H; ++Y) { auto* Row = Core.scanLine(Y); for (int X = 0; X < W; ++X) Row[X] = Row[X] ? 0 : 255; }
                    Core = Expand(Core,2*Radius,2*Radius);
                    for (int Y = 0; Y < H; ++Y) { const auto* Row = Core.constScanLine(Y); auto* Out = Wide.scanLine(Y); for (int X = 0; X < W; ++X) Out[X] |= Row[X]; }
                }
            Lean Result;
            for (int Y = 0; Y+1 < H; ++Y) {
                const auto *Page = Gray.constScanLine(Y+Box.y())+Box.x(), *Below = Gray.constScanLine(Y+1+Box.y())+Box.x();
                const auto *Use = Wide.constScanLine(Y), *Shut = Skip.constScanLine(Y), *Under = Skip.constScanLine(Y+1);
                for (int X = 0; X+1 < W; ++X) {
                    if (Shut[X]) continue;
                    const int Part = Use[X] ? 0 : 1;
                    for (const bool Down : {false,true}) {
                        if (Down ? Under[X] : Shut[X+1]) continue;
                        const auto I = size_t(Y)*W+X, J = I+(Down ? W : 1);
                        const float A = Page[X], B = Down ? Below[X] : Page[X+1];
                        // 이 밝기의 바탕에서 두 견본이 만드는 가장자리가 같은 곳은 잡음만 보탠다.
                        const float Step = Ink[1][J]-Ink[1][I]-Ink[0][J]+Ink[0][I]-(A+B)/2*(Alpha[1][J]-Alpha[1][I]-Alpha[0][J]+Alpha[0][I]);
                        if (std::abs(Step) < Edge) continue;
                        float Left[2];
                        // 되살리며 커진 잡음을 도로 줄여, 짙은 견본이 잡음 때문에 지지 않게 한다.
                        for (int K = 0; K < 2; ++K)
                            Left[K] = std::min(Most,std::abs((B-Ink[K][J])/(1-Alpha[K][J])-(A-Ink[K][I])/(1-Alpha[K][I]))*(1-(Alpha[K][I]+Alpha[K][J])/2));
                        Result.gain_[Part] += Left[0]-Left[1];
                        Result.weight_[Part] += std::abs(Left[0]-Left[1]);
                    }
                }
            }
            return Result;
        }

        // Ready 면 한 장에 바로 쓰도록 번호 자리를 덮어 둔다.
        QList<Mark> seek(const QImage& Page, QSize Original, bool Certain, bool Ready, std::stop_token Stop)
        try {
            if (Original.isEmpty()) Original = Page.size();
            if (!Fits(Page.size()) || !Fits(Original) || Page.width() < Coarse) return {};
            const bool Landscape = Page.width() > Page.height();
            const auto Gray = GrayImage(Page);
            const auto Around = [](const QImage& Image, int Width) {
                // 견본의 여백이 장 밖으로 나가는 자리도 재도록 둘레를 흰색으로 넓힌다.
                const auto Small = Image.width() == Width ? Image : Image.scaledToWidth(Width,Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
                auto Inner = slopes(Small);
                Slopes S{Inner.width_+2*16,Inner.height_+2*16,{}};
                S.values_.resize(size_t(S.width_)*S.height_*2);
                for (int Y = 0; Y < Inner.height_; ++Y) std::copy_n(Inner.Row(Y),2*Inner.width_,S.values_.data()+(size_t(Y+16)*S.width_+16)*2);
                return S;
            };
            constexpr double Close = .25; // 견본끼리 다시 견줄 점수 차
            const auto Rough = Landscape ? Slopes{} : Around(Gray,Coarse);
            const QSizeF Small(Coarse,Rough.height_-32);
            struct Hit
            {
                const Site* site_;
                int anchor_;
                double score_, scale_;
                QPointF center_;
                bool alternate_ = false, muted_ = false, shifted_ = false;
            };
            std::vector<Hit> Hits;
            for (const auto& S : table()) {
                if (Stop.stop_requested()) return {};
                if (Landscape || S.coarse_.empty()) continue;
                const auto Find = [&](int Anchor, bool Alternate, bool Muted = false, bool Shifted = false) {
                    Hit Best{&S,Anchor,0,1,{},Alternate,Muted,Shifted};
                    const auto A = Anchors[Anchor];
                    const auto& M = S.mark_;
                    const auto Edge = M.center_-Offset(M.page_,M.anchor_);
                    int Index = 0;
                    for (const auto& T : (Muted ? S.muted_ : S.coarse_)) {
                        if (Alternate && !S.small_ && (++Index%2 == 0)) continue;
                        const double F = double(Coarse)*T.scale_/M.page_.width();
                        const QPointF Half(T.slopes_.width_*.5,T.slopes_.height_*.5);
                        auto C = predict(M,Small,T.scale_);
                        if (Alternate) {
                            // 옮겨 찍을 때는 옆 여백이 없는 판도 있다. 상하 가운데의 가로 여백은 쓰지 않는다.
                            const auto Pos = [&](double Size, double Side, double Margin, double Length) {
                                if (Side == .5) return Size*.5;
                                const double Gap = std::clamp(std::abs(Margin)-Length*.5,0.,4.);
                                return Size*Side+(1-2*Side)*(Length*.5+Gap)*F;
                            };
                            C = {Pos(Small.width(),A.x(),Edge.x(),M.pattern_.width()),
                                 Pos(Small.height(),A.y(),Edge.y(),M.pattern_.height())};
                        }
                        const QPoint P(qRound(C.x()-Half.x())+16,qRound(C.y()-Half.y())+16);
                        const int R = Shifted ? 4 : Alternate ? (S.small_ ? 2 : 1) : S.Reach();
                        for (int Y = -R; Y <= R; ++Y) {
                            const int Row = P.y()+Y;
                            if (Row < 0 || Row+T.slopes_.height_ > Rough.height_) continue;
                            int Bits = 0, Next = -R;
                            for (int X = -R; X <= R; ++X) {
                                if (Shifted && std::abs(X) <= 1 && std::abs(Y) <= 1) continue;
                                const int Left = P.x()+X;
                                if (Alternate || Shifted) {
                                    if (X >= Next) {
                                        // 마지막 화소의 세로 기울기부터 읽어도 한 줄 안에 있어야 한다.
                                        if (Left >= 0 && Left+T.slopes_.width_+4 <= Rough.width_ && X+1 <= R) {
                                            Bits = T.Four(Rough,Left,Row);
                                            Next = X+4;
                                        } else if (!T.Promising(Rough,Left,Row)) continue;
                                    }
                                    if (X < Next && !(Bits & (1<<(4+X-Next)))) continue;
                                }
                                const auto L = compare(Rough,T,Left,Row);
                                if (L.score_ > Best.score_) Best = {&S,Anchor,L.score_,T.scale_,QPointF(Left-16,Row-16)+Half,Alternate,Muted,Shifted};
                            }
                        }
                    }
                    return Best;
                };
                const auto Best = Find(S.mark_.anchor_,false);
                const double Gate = S.small_ ? (Certain ? .45 : .35) : (Certain ? .24 : .2);
                const bool Badge = !S.small_ && S.mark_.pattern_.width() > 100 && S.mark_.pattern_.height() > 100;
                if (Best.score_ > Gate || (Badge && Best.score_ > .175)) Hits.push_back(Best);
                if (Best.score_ <= Gate) {
                    if (!S.muted_.empty()) {
                        const auto Muted = Find(S.mark_.anchor_,false,true);
                        if (Muted.score_ > .14 && (Best.score_ <= .175 || Muted.score_ > Best.score_))
                            Hits.push_back(Muted);
                    }
                    // 가장자리에 띠를 덧댄 장에서는 원래 모서리에서도 몇 화소 안으로 밀린다.
                    if (Badge) {
                        const auto Shifted = Find(S.mark_.anchor_,false,false,true);
                        if (Shifted.score_ > std::max(.205,Best.score_)) Hits.push_back(Shifted);
                    }
                    Hit Elsewhere{};
                    for (const int Anchor : {0,2,4,6,1,5}) {
                        if (Anchor == S.mark_.anchor_) continue;
                        const auto Other = Find(Anchor,true);
                        if (Other.score_ > Elsewhere.score_) Elsewhere = Other;
                    }
                    if (Elsewhere.score_ > (S.small_ ? .58 : .39)) Hits.push_back(Elsewhere);
                }
            }
            std::sort(Hits.begin(),Hits.end(),[](const Hit& A,const Hit& B) { return A.score_ > B.score_; });

            // 큰 그림에서 크기와 자리를 화소까지 맞추고, 짙기가 닮은 견본을 고른다.
            QList<Mark> Result;
            QList<double> Scores;
            struct Try { const Site* site_; Mark mark_; double value_; };
            std::vector<Try> Tries;
            const auto Finish = [&](const Site& S, Mark& Out) {
                if (Ready) {
                    Out.source_ = S.prepared_;
                    if (Out.frame_.isEmpty()) Out.frame_ = QRectF(Out.pattern_.rect());
                    coverNumber(Out,number(Out));
                    if (!settle(Out)) return false;
                    CacheBody(Out,Body(Out.pattern_,qRgb(255,255,255),Out.mask_));
                }
                return Valid(Out);
            };
            const auto Keep = [&](const Site& S, Mark Out, double Value) {
                const auto Same = std::find_if(Result.begin(),Result.end(),[&](const Mark& R) { return Together(R,Out); });
                // 번역자 이름이 얼굴에 겹친 마루마루 판은 공통 획만으로도 높은 점수를 얻는다.
                // 이 판으로 일반 얼굴을 지우면 여분의 글자 자리에 원화까지 다시 그리므로
                // 같은 자리를 찾은 다른 견본이 없을 때만 보조로 쓴다. 검출 문턱은 그대로 둔다.
                constexpr int MaruCredit = 51;
                // 왼쪽 아래에 옮겨 찍힌 얼굴 위로 마나토끼가 한 번 더 찍힌 책도 있다.
                // 두 번 역산하지 않고 원래 자리에 맞는 판을 우선한다.
                constexpr int FirstMaruFace = 7, LastMaruFace = 10;
                const bool MovedFace = S.index_ >= FirstMaruFace && S.index_ <= LastMaruFace && Out.anchor_ == 4;
                if (S.index_ == MaruCredit || MovedFace) Value -= 1.;
                if (!S.small_ && !Out.solid_) Tries.push_back({&S,Out,Value});
                if (Same != Result.end() && Value <= Scores[Same-Result.begin()]) return;
                if (!Finish(S,Out)) return;
                if (Same == Result.end()) { Result.append(Out); Scores.append(Value); }
                else { Scores[Same-Result.begin()] = Value; *Same = Out; }
            };
            std::optional<Slopes> Sharp;
            const int Width = std::min(1200,Page.width());
            QHash<int,int> Tried;
            for (const auto& H : Hits) {
                if (Stop.stop_requested()) return {};
                if (!H.alternate_ && !H.muted_ && !H.shifted_ && ++Tried[H.anchor_] > 5) continue;
                if (!Sharp) Sharp = Around(Gray,Width);
                const double U = double(Width)/Coarse;
                const QSizeF Fine(Width,Sharp->height_-32);
                const auto& Lead = H.site_->mark_;
                const auto Fit = [&](const Site& S, bool Variant) {
                    const auto& M = S.mark_;
                    const double Unit = double(Width)/M.page_.width();
                    auto Center = H.center_*U;
                    double Scale = H.scale_, Best = 0, Gain = 0;
                    Stencil Chosen;
                    QPoint Spot;
                    // 같은 크기와 자리를 거듭 지날 때 이미 훑은 범위는 건너뛴다.
                    struct Search { QSize size_; QRect area_; };
                    std::vector<Search> Searched;
                    const auto Try = [&](double Size, int Radius) {
                        const auto& T = scaledStencil(H.muted_ ? S.midtone_ : S.gray_,Size,Unit);
                        const QPointF Half(T.slopes_.width_*.5,T.slopes_.height_*.5);
                        const auto From = S.small_ || H.alternate_ || H.shifted_ || Variant ? Center : predict(M,Fine,Size);
                        const QPoint P(qRound(From.x()-Half.x())+16,qRound(From.y()-Half.y())+16);
                        const QSize Pixels(T.slopes_.width_,T.slopes_.height_);
                        const QRect Area(P-QPoint(Radius,Radius),P+QPoint(Radius,Radius));
                        for (const auto& Past : Searched)
                            if (Past.size_ == Pixels && Past.area_.contains(Area)) return;
                        Searched.push_back({Pixels,Area});
                        bool Improved = false;
                        for (int Y = -Radius; Y <= Radius; ++Y)
                            for (int X = -Radius; X <= Radius; ++X) {
                                const auto L = compare(*Sharp,T,P.x()+X,P.y()+Y);
                                if (L.score_ > Best) {
                                    Improved = true;
                                    Best = L.score_; Gain = L.gain_; Scale = Size;
                                    Spot = P+QPoint(X,Y);
                                    Center = QPointF(Spot-QPoint(16,16))+Half;
                                }
                            }
                        if (Improved) Chosen = T;
                    };
                    if (Variant) {
                        // 대표가 가리키는 크기에 가까운 판만 원래 격자에서 비교한다.
                        const double Native = double(M.page_.width())/Original.width();
                        const double Expected = Lead.pattern_.width()*H.scale_*Original.width()/Lead.page_.width();
                        const double Ratio = Expected/M.pattern_.width();
                        if (Ratio < .90 || Ratio > 1.10) return;
                        if (!H.alternate_ && !H.shifted_) {
                            const auto Exact = predict(M,Fine,Native);
                            if (QLineF(Exact,Center).length() < 4*U) Center = Exact;
                        }
                        Try(Native,2);
                    } else {
                        Try(H.scale_,int(std::ceil(U))+1);
                        for (const double D : {.012,.006,.003})
                            for (const double Way : {-D,D,-D,D}) Try(Scale+Way,2);
                    }
                    const double F = Scale*Original.width()/M.page_.width();
                    const auto Size = (QSizeF(M.pattern_.size())*F).toSize();
                    if (!Fits(Size,MaxPattern)) return;
                    const bool Tiny = std::max(Size.width(),Size.height()) < Original.width()*.063;
                    // 짙은 표지는 축소하면 배경에 묻힌다. 큰 그림에서 획이 선명한 때만 되살린다.
                    const bool Weak = !H.site_->small_ && H.score_ <= (Certain ? .24 : .2);
                    const double Minimum = H.alternate_ ? .48 : H.shifted_ ? .28 : S.small_ ? .4 : Tiny ? .34 : Weak ? .225 : .2;
                    if (Best < Minimum || Gain < .35 || Gain > 1.8) return;
                    if (Weak && Gain < .5) return;
                    if ((Weak || H.alternate_ || H.shifted_ || Size.width() > 2*Size.height()) && !bothDirections(*Sharp,Chosen,Spot)) return;
                    auto Out = M;
                    Out.anchor_ = H.anchor_;
                    for (auto* Image : {&Out.pattern_,&Out.mask_,&Out.hole_})
                        *Image = Image->scaled(Size,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(Image->format());
                    Out.page_ = Original;
                    Out.center_ = Center*(double(Original.width())/Width);
                    if (Ready) {
                        const auto TopLeft = (Out.center_-QRectF(Out.pattern_.rect()).center()).toPoint();
                        const auto Actual = QSizeF(M.pattern_.size())*F;
                        Out.frame_ = QRectF(Out.center_-QPointF(TopLeft)-QRectF(QPointF(),Actual).center(),Actual);
                    }
                    if (Ready && !M.solid_ && !H.muted_ && Best > .32 && Width == Original.width())
                        alignInk(Out,M.pattern_,*Sharp,Chosen,Spot,Gain);
                    Keep(S,std::move(Out),Best-.15*std::abs(std::log(Gain)));
                };
                Fit(*H.site_,false);
                for (const auto& S : table()) {
                    if (Stop.stop_requested()) return {};
                    if (!S.fixed_ && S.family_ == H.site_->index_ && &S != H.site_) Fit(S,true);
                }
            }
            // 고정 크기로 찍는 판은 장 너비에 비례하는 탐색 범위 밖에 있기도 하다.
            // 세로로 긴 장에서는 같은 표식이 여러 높이에 나타난다. 실제 조각에서
            // 반복된 열을 따라 후보를 좁힌 뒤 원래 크기의 가로·세로 획을 확인한다.
            if (Page.size() == Original) {
                for (const auto& S : table()) {
                    if (Stop.stop_requested()) return {};
                    if (!S.fixed_ || (Landscape && S.mark_.anchor_ != 0 && S.mark_.anchor_ != 4)) continue;
                    const auto& M = S.mark_;
                    const bool Floating = M.anchor_ == 3;
                    if (!Floating && M.pattern_.width() > 220 && Width < M.page_.width()*.68) continue;
                    if (Floating && (Width != Page.width() || (Page.height() < 1.8*Width && Width != M.page_.width()) || Width > 1.4*M.page_.width())) continue;
                    const auto Half = QRectF(M.pattern_.rect()).center();
                    constexpr int Pad = 16-Rim;
                    const auto& T = *S.native_;
                    const auto Verify = [&](const Slopes& Sample, QPoint Origin, int Anchor, int X, int Y, int Radius) {
                        Likeness Best;
                        QPoint Pos;
                        for (int J = Y-Radius; J <= Y+Radius; ++J)
                            for (int I = X-Radius; I <= X+Radius; ++I) {
                                if (!T.Promising(Sample,I+Pad,J+Pad,Floating ? 2 : 3)) continue;
                                const auto L = compare(Sample,T,I+Pad,J+Pad);
                                if (L.score_ > Best.score_) { Best = L; Pos = {I,J}; }
                            }
                        const QPoint Spot = Pos+QPoint(Pad,Pad);
                        double Minimum = Floating ? .48 : S.small_ ? .32 : .245;
                        if (S.corners_) Minimum = M.pattern_.width() < 60 ? .67 : .54;
                        if (S.nativeMid_ && Best.score_ > .205 && Best.score_ < .75 && Best.gain_ >= .5) {
                            // 색 표지와 촘촘한 망점에서는 고정 위치가 두 바탕 모두에서
                            // 일치할 때만 약한 후보까지 허용한다.
                            const auto Mid = compare(Sample,*S.nativeMid_,Spot.x(),Spot.y());
                            if (Mid.score_ > .205 && Mid.gain_ >= .5 && bothDirections(Sample,*S.nativeMid_,Spot)) {
                                Minimum = .205;
                                if (Mid.score_ > Best.score_) Best = Mid;
                            }
                        }
                        if (Best.score_ < Minimum || Best.gain_ < .35 || Best.gain_ > 1.8) return;
                        if (!bothDirections(Sample,T,Spot)) return;
                        auto Out = M;
                        Out.anchor_ = Anchor;
                        Out.page_ = Original;
                        Out.center_ = Origin+Pos+Half;
                        // 같은 무늬의 보간본과 점수가 비슷하면 실제 격자의 견본을 쓴다.
                        Keep(S,std::move(Out),Best.score_-.15*std::abs(std::log(Best.gain_))+.025);
                    };
                    if (!Floating) {
                        const auto At = [&](int Anchor, QPoint Top) {
                            const auto Box = QRect(Top,M.pattern_.size()).adjusted(-16,-16,16,16).intersected(Gray.rect());
                            if (Box.isEmpty()) return;
                            const auto Patch = Around(Gray.copy(Box),Box.width());
                            const auto P = Top-Box.topLeft();
                            Verify(Patch,Box.topLeft(),Anchor,P.x(),P.y(),S.small_ ? 5 : 2);
                        };
                        if (S.corners_) {
                            // 한 장의 네 귀에 같은 작은 도장을 모두 찍기도 한다.
                            if (std::abs(Original.width()-M.page_.width()) > M.page_.width()/10) continue;
                            const auto Edge = M.center_-Offset(M.page_,M.anchor_);
                            const QPointF Gap(std::abs(Edge.x()),std::abs(Edge.y()));
                            for (const int Anchor : {0,2,4,6}) {
                                const auto A = Anchors[Anchor];
                                const QPointF C(A.x() ? Original.width()-Gap.x() : Gap.x(),
                                                A.y() ? Original.height()-Gap.y() : Gap.y());
                                At(Anchor,(C-Half).toPoint());
                            }
                        } else {
                            const double Scale = double(M.page_.width())/Page.width();
                            At(M.anchor_,(predict(M,Original,Scale)-Half).toPoint());
                        }
                        continue;
                    }
                    if (!Sharp) Sharp = Around(Gray,Width);
                    for (const int Center : S.columns_) {
                        if (Center <= 0) break;
                        const int X = qRound(Center-Half.x());
                        if (X < -Rim || X+M.pattern_.width() > Width+Rim) continue;
                        for (int Y = 0; Y+M.pattern_.height() <= Page.height(); ++Y) {
                            if (Stop.stop_requested()) return {};
                            for (int I = X-3; I <= X+3; ++I)
                                Verify(*Sharp,{},M.anchor_,I,Y,0);
                        }
                    }
                }
            }
            if (!Landscape && Original == Page.size() && Page.format() != QImage::Format_Grayscale8) {
                for (const auto& S : table()) {
                    if (Stop.stop_requested()) return {};
                    if (!S.chroma_) continue;
                    auto M = S.mark_;
                    if (M.pattern_.width() > Original.width() || M.pattern_.height() > Original.height()) continue;
                    const auto Expected = predict(M,Original,double(M.page_.width())/Original.width());
                    if (std::any_of(Result.begin(),Result.end(),[&](const Mark& R) {
                        return R.id_ == M.id_ && QLineF(R.center_,Expected).length() < 5;
                    })) continue;
                    const QRect Box((Expected-QRectF(M.pattern_.rect()).center()).toPoint(),M.pattern_.size());
                    constexpr int Margin = 4;
                    const auto Sample = slopes(chroma(Page.copy(Box.adjusted(-Margin,-Margin,Margin,Margin))));
                    Likeness Best;
                    QPoint Shift;
                    for (int Y = -Margin; Y <= Margin; ++Y) for (int X = -Margin; X <= Margin; ++X) {
                        const auto L = compare(Sample,*S.chroma_,X+Margin,Y+Margin);
                        if (L.score_ > Best.score_) { Best = L; Shift = {X,Y}; }
                    }
                    if (Best.score_ < .48 || Best.gain_ < .34 || Best.gain_ > 1.9) continue;
                    M.center_ = QRectF(Box).center()+Shift;
                    M.page_ = Original;
                    Keep(S,std::move(M),Best.score_-.15*std::abs(std::log(Best.gain_)));
                }
            }
            // 글자 띠가 같고 얼굴이나 날개만 다른 판은 획의 점수로 갈리지 않는다. 찾은 자리는 그대로 두고, 점수가 비슷한 견본끼리만
            // 넓은 면이 이 장에 찍힌 것과 맞는지 보고 다시 고른다.
            if (Page.size() == Original)
                for (qsizetype I = 0; I < Result.size(); ++I) {
                    const auto Now = std::find_if(Tries.cbegin(),Tries.cend(),[&](const Try& T) { return T.value_ == Scores[I] && T.mark_.id_ == Result[I].id_; });
                    if (Now == Tries.cend()) continue;
                    const Try* Best = &*Now;
                    for (const auto& T : Tries) {
                        if (T.mark_.id_ == Best->mark_.id_ || T.value_ < Now->value_-Close || !Together(Now->mark_,T.mark_)) continue;
                        if (faces(Gray,Best->mark_,T.mark_).Second(.3)) Best = &T;
                    }
                    if (Best == &*Now) continue;
                    auto Out = Best->mark_;
                    if (Finish(*Best->site_,Out)) Result[I] = Out;
                }
            return Result;
        } catch (...) { return {}; }
    }

    QList<Mark> SeekSites(const QImage& Page, QSize Original, bool Certain, std::stop_token Stop)
    {
        return seek(Page,Original,Certain,true,Stop);
    }

    namespace
    {
        // 견본에서 책마다 다른 번호 자리. 한 장만 보고는 알 수 없으므로 되살리지 않고 채운다.
        void coverNumber(Mark& M, const QImage& Number)
        {
            if (Number.isNull()) return;
            constexpr double Cover = .86;
            for (int Y = 0; Y < Number.height(); ++Y) {
                const auto* Use = Number.constScanLine(Y);
                auto *P = M.pattern_.scanLine(Y), *Mask = M.mask_.scanLine(Y), *Hole = M.hole_.scanLine(Y);
                for (int X = 0; X < Number.width(); ++X, P += 4) {
                    if (Use[X] < 96) continue;
                    Mask[X] = Hole[X] = 255;
                    for (int C = 0; C < 3; ++C) P[C] = Byte(255-P[3]*(255-P[C])/(255*Cover));
                    P[3] = Byte(255*Cover);
                }
            }
        }

        // 둘레의 평균. 테두리에서는 안쪽 화소만 센다.
        std::vector<float> smooth(const std::vector<float>& Source, int W, int H, int R)
        {
            std::vector<double> Sum(size_t(W+1)*(H+1));
            for (int Y = 0; Y < H; ++Y) {
                double Row = 0;
                for (int X = 0; X < W; ++X) {
                    Row += Source[size_t(Y)*W+X];
                    Sum[size_t(Y+1)*(W+1)+X+1] = Sum[size_t(Y)*(W+1)+X+1]+Row;
                }
            }
            std::vector<float> Out(Source.size());
            for (int Y = 0; Y < H; ++Y) {
                const int T = std::max(0,Y-R), B = std::min(H,Y+R+1);
                for (int X = 0; X < W; ++X) {
                    const int L = std::max(0,X-R), E = std::min(W,X+R+1);
                    Out[size_t(Y)*W+X] = float((Sum[size_t(B)*(W+1)+E]-Sum[size_t(T)*(W+1)+E]-Sum[size_t(B)*(W+1)+L]+Sum[size_t(T)*(W+1)+L])/((B-T)*(E-L)));
                }
            }
            return Out;
        }

        // 둘레의 가운데 값. 칸 테두리에서 흑백이 갈려도 자기 쪽 바탕을 가리킨다.
        std::vector<float> middle(const std::vector<float>& Source, int W, int H, int R)
        {
            std::vector<uchar> Level(Source.size());
            for (size_t I = 0; I < Source.size(); ++I) Level[I] = uchar(std::clamp(Source[I]+.5f,0.f,255.f));
            std::vector<float> Out(Source.size());
            for (int Y = 0; Y < H; ++Y) {
                const int Top = std::max(0,Y-R), Bottom = std::min(H-1,Y+R);
                int Counts[256]{}, Total = 0, Below = 0, Mid = 0;
                const auto Column = [&](int X, int Sign) {
                    for (int V = Top; V <= Bottom; ++V) {
                        const int L = Level[size_t(V)*W+X];
                        Counts[L] += Sign;
                        Total += Sign;
                        if (L < Mid) Below += Sign;
                    }
                };
                for (int X = 0; X < std::min(R,W); ++X) Column(X,1);
                for (int X = 0; X < W; ++X) {
                    if (X+R < W) Column(X+R,1);
                    if (X-R-1 >= 0) Column(X-R-1,-1);
                    while (Below > Total/2) Below -= Counts[--Mid];
                    while (Below+Counts[Mid] <= Total/2) Below += Counts[Mid++];
                    Out[size_t(Y)*W+X] = float(Mid);
                }
            }
            return Out;
        }

        struct Crop { QImage gray_; int paper_; };

        // 견본으로 지운 여러 장에 똑같이 남는 획은 원화가 아니라 견본의 오차다. 그만큼 견본을 고친다.
        // Slipped 는 글자가 밀려 찍힌 만큼 크게 어긋난 획도 고칠 때다.
        bool polish(Mark& M, const QList<Crop>& Crops, bool Slipped, std::stop_token Stop)
        {
            const int W = M.pattern_.width(), H = M.pattern_.height();
            const auto N = size_t(W)*H;
            const int Radius = std::max(4,W/18);
            std::vector<float> Alpha(N), Shade(N);
            std::vector<uchar> Use(N);
            std::vector<float> Deep;
            for (int Y = 0; Y < H; ++Y) {
                const auto *P = M.pattern_.constScanLine(Y), *Mask = M.mask_.constScanLine(Y);
                for (int X = 0; X < W; ++X, P += 4) {
                    const auto I = size_t(Y)*W+X;
                    Alpha[I] = std::min(.8f,P[3]/255.f);
                    Shade[I] = float(qGray(P[0],P[1],P[2]));
                    // 견본에 빠진 옅은 무늬도 여러 장에 같이 있으면 배운다.
                    if (!Mask[X]) Alpha[I] = 0;
                    Use[I] = !Mask[X] || P[3] <= 255*HoleAlpha;
                    if (Alpha[I] > .1f && Use[I]) Deep.push_back(Alpha[I]*(255-Shade[I]));
                }
            }
            // 주소의 숫자가 다르면 그 앞의 글자까지 한두 화소 밀려 찍힌다. 획이 통째로 어긋난 자리는 로고의 가장 짙은 획만큼 다르다.
            // 표본이 몇 장뿐이면 우연히 같은 자리에 있는 원화도 그만큼 어긋나 보이므로 넉넉할 때만 그렇게 본다.
            float Most = 60;
            if (Slipped && Deep.size() >= 100 && Crops.size() >= 10) {
                const auto At = Deep.begin()+Deep.size()*98/100;
                std::nth_element(Deep.begin(),At,Deep.end());
                Most = std::clamp(1.1f**At,60.f,120.f);
            }
            for (const bool Fade : {false,false,false,true,true,true,false,false}) {
                std::vector<std::vector<float>> Left, Under;
                for (const auto& Crop : Crops) {
                    if (Stop.stop_requested()) return false;
                    std::vector<float> Clean(N);
                    for (int Y = 0; Y < H; ++Y) {
                        const auto* O = Crop.gray_.constScanLine(Y);
                        for (int X = 0; X < W; ++X) {
                            const auto I = size_t(Y)*W+X;
                            Clean[I] = std::clamp((O[X]-Alpha[I]*Shade[I])/(1-Alpha[I]),-40.f,295.f);
                        }
                    }
                    auto Base = middle(Clean,W,H,Radius);
                    // 여백과 말풍선은 종이색을 알므로 넓은 면의 짙기까지 맞출 수 있다.
                    for (auto& B : Base) if (std::abs(B-Crop.paper_) < 16) B = float(Crop.paper_);
                    for (size_t I = 0; I < N; ++I) Clean[I] = (Clean[I]-Base[I])*(1-Alpha[I]);
                    Left.push_back(std::move(Clean));
                    Under.push_back(std::move(Base));
                }
                std::vector<float> Shared(N), Color(N), Slope(N), Paper(N), Values;
                // 견본이 틀린 곳은 거의 모든 장이 같은 쪽으로 어긋난다. 칸 테두리와 글자는 일부 장에만 있으므로 작은 쪽 값을 쓴다.
                const auto Agree = [&] {
                    const auto Low = Values.begin()+Values.size()*3/10, High = Values.end()-1-Values.size()*3/10;
                    std::nth_element(Values.begin(),Low,Values.end());
                    std::nth_element(Low+1,High,Values.end());
                    return *Low > 0 ? *Low : *High < 0 ? *High : 0;
                };
                for (size_t I = 0; I < N; ++I) {
                    if (!Use[I]) continue;
                    Values.clear();
                    for (const auto& L : Left) Values.push_back(L[I]);
                    Shared[I] = Agree();
                    // 쪽 번호의 앞자리처럼 모든 장에 진하게 인쇄된 것도 있다.
                    if (std::abs(Shared[I]) > Most) Shared[I] = 0;
                }
                // 여러 장에서 길게 이어지는 어두운 칸 선은 밀린 글자가 아니다.
                if (Most > 60 && W < 2*H) {
                    const auto Before = Shared;
                    for (size_t I = 0; I < N; ++I) {
                        if (Before[I] >= -60) continue;
                        const int X = int(I%W), Y = int(I/W);
                        int Along = 0, Across = 0;
                        for (int D = -8; D <= 8; ++D) {
                            if (X+D >= 0 && X+D < W) Along += Before[I+D] < -30;
                            if (Y+D >= 0 && Y+D < H) Across += Before[I+D*W] < -30;
                        }
                        if (std::max(Along,Across) < 12) continue;
                        // 밀린 획은 한쪽이 진하고 바로 옆은 옅다.
                        const auto Row = Before.data()+I-X;
                        if (std::none_of(Row+std::max(0,X-8),Row+std::min(W,X+9),[](float V) { return V > 30; }))
                            Shared[I] = 0;
                    }
                }
                // 함께 어긋난 양과 크게 다른 곳과 그 옆은 그 장의 원화다.
                std::vector<std::vector<uchar>> Drawn;
                for (const auto& L : Left) {
                    std::vector<uchar> Art(N);
                    for (int Y = 0; Y < H; ++Y)
                        for (int X = 0; X < W; ++X) {
                            const auto I = size_t(Y)*W+X;
                            if (std::abs(L[I]-Shared[I]) < 60) continue;
                            for (int V = std::max(0,Y-1); V <= std::min(H-1,Y+1); ++V)
                                for (int U = std::max(0,X-1); U <= std::min(W-1,X+1); ++U) Art[size_t(V)*W+U] = 1;
                        }
                    Drawn.push_back(std::move(Art));
                }
                for (size_t I = 0; I < N; ++I) {
                    if (!Use[I]) continue;
                    double Count = 0, B = 0, BB = 0, R = 0, RB = 0;
                    Values.clear();
                    for (size_t K = 0; K < Left.size(); ++K) {
                        if (Drawn[K][I]) continue;
                        const double Off = Left[K][I], Part = 1/(1+Off*Off/400), Back = Under[K][I];
                        Values.push_back(float(Off));
                        Count += Part; B += Part*Back; BB += Part*Back*Back; R += Part*Off; RB += Part*Off*Back;
                    }
                    if (Values.size() < 4) { Paper[I] = 255; continue; }
                    Paper[I] = float(B/Count);
                    if (Fade) {
                        // 밝은 바탕과 어두운 바탕에서 반대로 어긋나면 색이 아니라 투명도가 틀린 것이다.
                        Count += 1; BB += 6400;
                        const double D = Count*BB-B*B;
                        Color[I] = float((R*BB-RB*B)/D);
                        Slope[I] = float((Count*RB-R*B)/D);
                    } else {
                        Color[I] = Agree();
                    }
                }
                if (Fade) {
                    // 오차는 둘레와 견주어 쟀다. 넓은 면의 짙기는 알 수 없으므로 견본대로 둔다.
                    for (auto* Map : {&Color,&Slope}) {
                        const auto Wide = smooth(*Map,W,H,Radius);
                        for (size_t I = 0; I < N; ++I) (*Map)[I] -= Wide[I];
                    }
                }
                for (size_t I = 0; I < N; ++I) {
                    if (!Use[I]) continue;
                    const float Ink = Alpha[I]*Shade[I]+Color[I];
                    float A = std::clamp(Alpha[I]-Slope[I],0.f,.8f);
                    // 검정보다 짙거나 흰색보다 밝은 잉크는 없다. 이 장들의 바탕에서 같은 밝기가 되는 투명도를 쓴다.
                    const float Limit = Ink < 0 ? 0.f : 255.f;
                    if ((Ink < 0 || Ink > 255*A) && std::abs(Limit-Paper[I]) > 24)
                        A = std::clamp((Ink-A*Paper[I])/(Limit-Paper[I]),0.f,.8f);
                    Shade[I] = Ink < 0 || Ink > 255*A ? Limit : A > 0 ? Ink/A : Shade[I];
                    Alpha[I] = A;
                }
            }
            for (int Y = 0; Y < H; ++Y) {
                auto *P = M.pattern_.scanLine(Y), *Mask = M.mask_.scanLine(Y);
                for (int X = 0; X < W; ++X, P += 4) {
                    const auto I = size_t(Y)*W+X;
                    if (!Use[I] || (!Mask[X] && Alpha[I] < .012f)) continue;
                    Mask[X] = 255;
                    const float Shift = Shade[I]-qGray(P[0],P[1],P[2]);
                    for (int C = 0; C < 3; ++C) P[C] = Byte(P[C]+Shift);
                    P[3] = Byte(255*Alpha[I]);
                }
            }
            return true;
        }
    }

    namespace detail
    {
        // 한 견본을 여러 장에 쓰므로 바탕색은 견본을 만들 때가 아니라 각 장의 역산 뒤에 잰다.
        // 고른 종이로 입증되지 않는 부분은 Restore 의 획 보호와 채우기 경로에 맡긴다.
        int FillSiteNumbers(Match& F, const Mark& M, const QImage& RGB, QImage& Changed, QImage& Missing)
        {
            if (!M.id_.startsWith(QStringLiteral("logo:")) || F.pattern_.size() != RGB.size()) return 0;
            const bool Placed = !F.whole_.isEmpty();
            const auto Number = number(Placed && M.source_ ? *M.source_ : M);
            if (Number.isNull()) return 0;
            QImage Digits;
            if (!Placed) {
                Digits = Number.scaled(RGB.size(),Qt::IgnoreAspectRatio,Qt::FastTransformation);
            } else {
                Digits = Plane(RGB.size());
                // 전체 사각형에 놓은 번호 그림에서 장 안에 들어온 부분만 읽는다.
                const double U = Number.width()/F.whole_.width(), V = Number.height()/F.whole_.height();
                for (int Y = 0; Y < RGB.height(); ++Y) {
                    const int Row = int(std::floor((F.area_.y()+Y+.5-F.whole_.y())*V));
                    if (Row < 0 || Row >= Number.height()) continue;
                    const auto* From = Number.constScanLine(Row);
                    auto* To = Digits.scanLine(Y);
                    for (int X = 0; X < RGB.width(); ++X) {
                        const int Column = int(std::floor((F.area_.x()+X+.5-F.whole_.x())*U));
                        if (Column >= 0 && Column < Number.width()) To[X] = From[Column];
                    }
                }
            }
            int Left = RGB.width(), Right = -1, Top = RGB.height(), Bottom = -1;
            for (int Y = 0; Y < RGB.height(); ++Y) {
                const auto *Use = Digits.constScanLine(Y), *Lost = Missing.constScanLine(Y);
                for (int X = 0; X < RGB.width(); ++X) {
                    if (!Lost[X] || Use[X] < 32) continue;
                    Left = std::min(Left,X); Right = std::max(Right,X);
                    Top = std::min(Top,Y); Bottom = std::max(Bottom,Y);
                }
            }
            if (Right < Left) return 0;
            const QRect Box(QPoint(Left,Top),QPoint(Right,Bottom));
            const int R = std::clamp(RGB.width()/24,4,10);
            const auto Around = Box.adjusted(-R,-R,R,R).intersected(RGB.rect());
            auto Skip = Missing.copy(Around);
            // 번호를 비스듬히 가로지르는 가는 칸 선도 분산만으로는 놓친다.
            // 중앙값과 크게 다른 화소가 이어지면 종이로 간주하지 않는다.
            double Scatter = 0;
            const auto Paper = Median(Changed.copy(Around),Skip,&Scatter);
            if (Scatter > 10) return 0;
            const int Base[] = {qRed(Paper),qGreen(Paper),qBlue(Paper)};
            for (int Y = Around.top(); Y <= Around.bottom(); ++Y) {
                const auto *After = Changed.constScanLine(Y), *Raw = RGB.constScanLine(Y);
                const auto *Lost = Missing.constScanLine(Y), *Use = Digits.constScanLine(Y);
                int Run = 0;
                for (int X = Around.left(); X <= Around.right(); ++X) {
                    if (Lost[X]) {
                        if (Use[X] < 32) continue;
                        // 옅은 숫자의 가능한 농도 밖이면 아래에 원화가 겹쳤다고 본다.
                        for (int C = 0; C < 3; ++C) {
                            const int Value = Raw[4*X+C];
                            if (Value < Base[C]*.58-12 || Value > Base[C]*.58+119) return 0;
                        }
                        Run = 0;
                        continue;
                    }
                    int Error = 0;
                    for (int C = 0; C < 3; ++C) Error = std::max(Error,std::abs(After[4*X+C]-Base[C]));
                    Run = Error > 34 ? Run+1 : 0;
                    if (Run >= 2 || Error > 52) return 0;
                }
            }
            int Filled = 0;
            for (int Y = Top; Y <= Bottom; ++Y) {
                auto *Out = Changed.scanLine(Y), *Lost = Missing.scanLine(Y);
                auto *Ink = F.pattern_.scanLine(Y), *Limit = F.hole_.scanLine(Y);
                const auto* Use = Digits.constScanLine(Y);
                for (int X = Left; X <= Right; ++X) {
                    if (!Lost[X] || Use[X] < 32) continue;
                    for (int C = 0; C < 3; ++C) Out[4*X+C] = uchar(Base[C]);
                    // 복원한 자리가 뒤의 잔상 검사에서 다시 채울 후보가 되지 않도록 한다.
                    Ink[4*X+3] = Limit[X] = Lost[X] = 0;
                    ++Filled;
                }
            }
            return Filled;
        }
    }

    bool detail::Refine(Mark& M, const Mark& Probe, const QList<MarkSample>& Samples, std::stop_token Stop, bool Slipped)
    {
        if (M.solid_ || M.kind_ != Mark::Kind::Translucent) return false;
        struct Place { QPoint shift_; Crop crop_; };
        QList<Place> Places;
        const auto Count = std::min<qsizetype>(24,Samples.size());
        for (qsizetype I = 0; I < Count; ++I) {
            const auto& S = Samples[I*(Samples.size()-1)/std::max<qsizetype>(1,Count-1)];
            if (!S.original_.isEmpty() && S.original_ != S.image_.size()) continue;
            // 지울 때와 같은 방법으로 자리를 잡아야 다듬은 표식이 그 화소 격자에 꼭 맞는다.
            for (const auto& F : RecognizeMarks(S,{Probe},Stop)) {
                if (F.pattern_.size() != M.pattern_.size()) continue;
                const auto Gray = GrayImage(S.image_);
                int Counts[256]{};
                for (int Y = 0; Y < Gray.height(); Y += 4) for (int X = 0; X < Gray.width(); X += 4) ++Counts[Gray.constScanLine(Y)[X]];
                const int Paper = int(std::max_element(Counts+160,Counts+256)-Counts);
                Places.append({(F.center_-Map(M.center_,S.image_.size(),M.page_,M.anchor_,M.scaling_)).toPoint(),
                    {Gray.copy(QRect((F.center_-QRectF(F.pattern_.rect()).center()).toPoint(),F.pattern_.size())),
                        Counts[Paper]*50 > (Gray.width()/4)*(Gray.height()/4) ? Paper : -255}});
            }
        }
        // 견본이 조금 틀리면 자리도 한두 화소 비껴 잡힌다. 가장 흔한 자리만 겹치고, 고친 표식은 그 자리에 둔다.
        QPoint Shift;
        qsizetype Most = 0;
        for (const auto& P : Places)
            if (const auto Same = std::count_if(Places.cbegin(),Places.cend(),[&](const Place& Q) { return Q.shift_ == P.shift_; }); Same > Most) { Most = Same; Shift = P.shift_; }
        QList<Crop> Crops;
        for (const auto& P : Places) if (P.shift_ == Shift) Crops.append(P.crop_);
        if (Crops.size() < 6 || !polish(M,Crops,Slipped,Stop)) return false;
        M.center_ += Shift;
        CacheBody(M,Body(M.pattern_,qRgb(255,255,255),M.mask_));
        return true;
    }

    QList<Mark> detail::AdoptSites(const QList<MarkSample>& Samples, std::stop_token Stop)
    {
        struct Seen { Mark mark_; const MarkSample* sample_; };
        std::vector<std::vector<Seen>> Groups;
        const auto Count = std::min<qsizetype>(24,Samples.size());
        for (qsizetype I = 0; I < Count; ++I) {
            if (Stop.stop_requested()) return {};
            const auto& S = Samples[I*(Samples.size()-1)/std::max<qsizetype>(1,Count-1)];
            for (const auto& M : seek(S.image_,S.original_,false,false,Stop)) {
                const auto It = std::find_if(Groups.begin(),Groups.end(),[&](const auto& G) {
                    const auto& K = G.front().mark_;
                    const double R = Scale(K.page_,M.page_,1);
                    return K.id_ == M.id_ && std::abs(M.pattern_.width()*R/K.pattern_.width()-1) < .025 &&
                        QLineF(Map(M.center_,K.page_,M.page_,M.anchor_,1),K.center_).length() < std::max(2.5,K.page_.width()/300.);
                });
                if (It == Groups.end()) Groups.push_back({{M,&S}});
                else It->push_back({M,&S});
            }
        }
        std::stable_sort(Groups.begin(),Groups.end(),[](const auto& A,const auto& B) { return A.size() > B.size(); });
        // 묶음에서 가운데 크기인 것. 잰 크기는 장마다 조금씩 다르다.
        const auto Middle = [](const std::vector<Seen>& G) {
            std::vector<const Seen*> Order;
            for (const auto& S : G) Order.push_back(&S);
            std::nth_element(Order.begin(),Order.begin()+Order.size()/2,Order.end(),[](const Seen* A,const Seen* B) { return A->mark_.pattern_.width() < B->mark_.pattern_.width(); });
            return Order[Order.size()/2]->mark_;
        };
        QList<Mark> Result;
        QStringList Used, Lost;
        for (const auto& First : Groups) {
            if (First.size() < 2 || Result.size() == 6 || Stop.stop_requested()) break;
            // 같은 로고가 여백만 달리 찍힌 화도 있다. 이름이 겹치면 가장 흔한 자리만 쓴다.
            if (Used.contains(First.front().mark_.id_)) continue;
            // 얼굴이나 날개가 검은 칸에 묻힌 장은 어느 견본인지 알 수 없어 점수로 고른 견본에 남고, 그런 장이 더 많은 화도 있다.
            // 같은 자리에서 갈린 묶음은 장 수로 정하지 않고 두 묶음의 장을 모두 더해 견준다. 진 견본은 배우지 않는다.
            // 진 쪽의 장들이 스스로 그 견본을 가리키면 두 로고가 섞인 책이라 둘 다 둔다.
            constexpr double Sure = .2; // 여러 장을 더하면 원화가 섞여 드는 몫이 줄어 한 장에서보다 낮게 잡는다.
            const auto* Chosen = &First;
            QStringList Beaten;
            for (const auto& Other : Groups) {
                if (Other.size() < 2 || Stop.stop_requested()) break;
                const auto A = Middle(*Chosen), B = Middle(Other);
                if (A.id_ == B.id_ || A.page_ != B.page_ || Used.contains(B.id_) || !Together(A,B)) continue;
                const auto Read = [&](const std::vector<Seen>& G) {
                    Lean Sum;
                    for (const auto& S : G)
                        if (S.sample_->original_ == A.page_ && S.sample_->image_.size() == A.page_) Sum.Add(faces(GrayImage(S.sample_->image_),A,B));
                    return Sum;
                };
                const auto Mine = Read(*Chosen), Its = Read(Other);
                auto Sum = Mine;
                Sum.Add(Its);
                auto Ready = B;
                if (Sum.Second(Sure) && !Mine.Back().Second(Sure) && settle(Ready)) {
                    Beaten << A.id_;
                    Chosen = &Other;
                } else if (Sum.Back().Second(Sure) && !Its.Second(Sure)) Beaten << B.id_;
            }
            const auto& G = *Chosen;
            // 장마다 크기가 달라도 로고의 화소 수가 같은 책이 있다.
            double Pixels[2]{1e9,0}, Ratios[2]{1e9,0};
            for (const auto& S : G) {
                const double Size = S.mark_.pattern_.width(), Ratio = Size*G.front().mark_.page_.width()/S.mark_.page_.width();
                Pixels[0] = std::min(Pixels[0],Size); Pixels[1] = std::max(Pixels[1],Size);
                Ratios[0] = std::min(Ratios[0],Ratio); Ratios[1] = std::max(Ratios[1],Ratio);
            }
            const bool Fixed = Pixels[1]-Pixels[0] < Ratios[1]-Ratios[0];
            auto M = Middle(G);
            M.scaling_ = Fixed ? 0 : 1;
            auto Number = number(M);
            if (!settle(M,&Number)) continue;
            auto Probe = M;
            coverNumber(Probe,Number);
            CacheBody(Probe,Body(Probe.pattern_,qRgb(255,255,255),Probe.mask_));
            // 같은 자리에 다른 견본도 남아 있으면 크게 어긋난 획은 밀린 글자가 아니라 틀린 견본의 표시다. 억지로 맞추면 그 견본이 장을 가져간다.
            const bool Alone = std::none_of(Groups.cbegin(),Groups.cend(),[&](const auto& Other) {
                const auto& Rival = Other.front().mark_;
                return Other.size() > 1 && Rival.id_ != M.id_ && !Beaten.contains(Rival.id_) && !Lost.contains(Rival.id_) && Together(M,Rival);
            });
            if (Refine(M,Probe,Samples,Stop,Alone)) M.samples_ = 24;
            else M = Probe;
            Used << Beaten << M.id_;
            Lost << Beaten;
            Result.append(M);
        }
        return Stop.stop_requested() ? QList<Mark>{} : Result;
    }

    double detail::Foreign(const Mark& Learned, const Mark& Site)
    {
        // 내장 로고와 같은 자리에서 배운 표식이 로고가 아닌 것까지 바꾸는 정도. 로고가 흰 종이와 회색 종이를 바꾸는 만큼을 1 로 본다.
        const double S = Scale(Learned.page_,Site.page_,Site.scaling_);
        const auto Size = (QSizeF(Site.pattern_.size())*S).toSize();
        if (!Fits(Size,MaxPattern)) return 0;
        const auto Pattern = Site.pattern_.scaled(Size,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
        const auto At = Map(Site.center_,Learned.page_,Site.page_,Site.anchor_,Site.scaling_)-QRectF(QPointF(),Size).center()-
            (Learned.center_-QRectF(Learned.pattern_.rect()).center());
        const QPoint Shift(qRound(At.x()),qRound(At.y()));
        double Worst = 0;
        for (const int Paper : {255,190}) {
            const auto Change = [&](const QImage& Image, int X, int Y) {
                if (!Image.rect().contains(X,Y)) return 0.;
                const auto* P = Image.constScanLine(Y)+4*X;
                return P[3]*(Paper-qGray(P[0],P[1],P[2]))/255.;
            };
            double Extra = 0, Whole = 0;
            for (int Y = 0; Y < Size.height(); ++Y) for (int X = 0; X < Size.width(); ++X) Whole += std::abs(Change(Pattern,X,Y));
            for (int Y = 0; Y < Learned.pattern_.height(); ++Y)
                for (int X = 0; X < Learned.pattern_.width(); ++X) {
                    const double Mine = Change(Learned.pattern_,X,Y);
                    // 획의 자리는 한 화소쯤 어긋날 수 있다.
                    double Least = 255;
                    for (const int Dy : {-1,0,1}) for (const int Dx : {-1,0,1}) Least = std::min(Least,std::abs(Mine-Change(Pattern,X-Shift.x()+Dx,Y-Shift.y()+Dy)));
                    Extra += Least;
                }
            if (Whole > 0) Worst = std::max(Worst,Extra/Whole);
        }
        return Worst;
    }
}
