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
        struct Likeness { double score_ = 0, gain_ = 0; };
        // 원화의 짙은 선이 점수를 휘두르지 않게, 견본에서 나올 수 있는 만큼만 기울기를 센다.
        Likeness compare(const Slopes& Page, const Stencil& T, int X, int Y)
        {
            const auto& S = T.slopes_;
            if (X < 0 || Y < 0 || X+S.width_ > Page.width_ || Y+S.height_ > Page.height_ || T.energy_ <= 0) return {};
            const auto High = _mm_set1_epi16(short(T.limit_)), Low = _mm_set1_epi16(short(-T.limit_));
            double Cross = 0, Energy = 0;
            const int Count = 2*S.width_;
            for (int R = 0; R < S.height_; R += Step) {
                const auto *A = S.Row(R), *B = Page.Row(Y+R)+2*X;
                auto C = _mm_setzero_si128(), E = _mm_setzero_si128();
                int I = 0;
                for (; I+8 <= Count; I += 8) {
                    const auto V = _mm_max_epi16(Low,_mm_min_epi16(High,_mm_loadu_si128(reinterpret_cast<const __m128i*>(B+I))));
                    C = _mm_add_epi32(C,_mm_madd_epi16(V,_mm_loadu_si128(reinterpret_cast<const __m128i*>(A+I))));
                    E = _mm_add_epi32(E,_mm_madd_epi16(V,V));
                }
                alignas(16) int Sum[4];
                _mm_store_si128(reinterpret_cast<__m128i*>(Sum),C);
                Cross += double(Sum[0])+Sum[1]+Sum[2]+Sum[3];
                _mm_store_si128(reinterpret_cast<__m128i*>(Sum),E);
                Energy += double(Sum[0])+Sum[1]+Sum[2]+Sum[3];
                for (; I < Count; ++I) {
                    const int V = std::clamp<int>(B[I],-T.limit_,T.limit_);
                    Cross += V*A[I];
                    Energy += V*V;
                }
            }
            return {Energy > 0 ? Cross/std::sqrt(Energy*T.energy_) : 0,Cross/T.energy_};
        }

        struct Site
        {
            Mark mark_;
            QImage number_;
            QImage gray_; // 흰 종이에 찍은 모습. 둘레에 Rim 만큼 여백을 둔다.
            std::vector<Stencil> coarse_;
            bool small_ = false;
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
                M.page_ = Reference900;
                M.center_ = {Data.x_,Data.y_};
                M.pages_ = M.samples_ = 1;
                M.pattern_.setText(QStringLiteral("paper"),QString::number(qRgb(255,255,255)));
                M.mask_ = Plane(Shape.size());
                M.hole_ = Plane(Shape.size());
                auto Number = Plane(Shape.size());
                bool Numbered = false;
                S.gray_ = QImage(Shape.size()+QSize(2*Rim,2*Rim),QImage::Format_Grayscale8);
                S.gray_.fill(255);
                for (int Y = 0; Y < Shape.height(); ++Y) {
                    const auto *Row = Shape.constScanLine(Y), *Ink = M.pattern_.constScanLine(Y);
                    auto *Mask = M.mask_.scanLine(Y), *Hole = M.hole_.scanLine(Y), *Digit = Number.scanLine(Y), *Gray = S.gray_.scanLine(Y+Rim)+Rim;
                    for (int X = 0; X < Shape.width(); ++X, Ink += 4) {
                        Mask[X] = Row[X] & 1 ? 255 : 0;
                        Hole[X] = Row[X] & 2 ? 255 : 0;
                        Digit[X] = Row[X] & 4 ? 255 : 0;
                        Numbered |= Digit[X] != 0;
                        Gray[X] = Byte(255-Ink[3]*(255-qGray(Ink[0],Ink[1],Ink[2]))/255.);
                    }
                }
                if (!Valid(M)) continue;
                if (Numbered) S.number_ = Number;
                S.small_ = std::min(Shape.width(),Shape.height()) < 80;
                if (S.small_) for (const double Scale : {.94,.97,1.,1.03,1.06}) S.coarse_.push_back(stencil(S.gray_,Scale,Coarse/900.));
                else for (double Scale = .58; Scale < 1.32; Scale *= 1.02) S.coarse_.push_back(stencil(S.gray_,Scale,Coarse/900.));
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
            const double U = Page.width()/Reference900.width()*S;
            const auto At = [&](double Value, double Reference, double Size, double Anchor) { return Size*Anchor+(Value-Reference*Anchor)*U; };
            return {At(M.center_.x(),Reference900.width(),Page.width(),Anchors[M.anchor_].x()),
                At(M.center_.y(),Reference900.height(),Page.height(),Anchors[M.anchor_].y())};
        }
    }

    namespace
    {
        void coverNumber(Mark& M, const QImage& Number);

        // 견본을 화소 격자에 놓고, 장 밖으로 나간 여백은 잘라 낸다. 표식을 찾을 때는 장 안의 자리만 보므로 그대로 두면 그만큼 어긋난다.
        bool settle(Mark& M, QImage* Number = nullptr)
        {
            const QRect Whole((M.center_-QRectF(M.pattern_.rect()).center()).toPoint(),M.pattern_.size());
            const auto Inside = Whole.intersected(QRect({},M.page_));
            if (Inside.width() < 8 || Inside.height() < 8) return false;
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

        // Ready 면 한 장에 바로 쓰도록 번호 자리를 덮어 둔다.
        QList<Mark> seek(const QImage& Page, QSize Original, bool Certain, bool Ready, std::stop_token Stop)
        try {
            if (Original.isEmpty()) Original = Page.size();
            if (!Fits(Page.size()) || !Fits(Original) || Page.width() < Coarse || Page.width() > Page.height()) return {};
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
            const auto Rough = Around(Gray,Coarse);
            const QSizeF Small(Coarse,Rough.height_-32);
            struct Hit { const Site* site_; double score_, scale_; QPointF center_; };
            std::vector<Hit> Hits;
            for (const auto& S : table()) {
                if (Stop.stop_requested()) return {};
                Hit Best{&S,0,1,{}};
                for (const auto& T : S.coarse_) {
                    const auto C = predict(S.mark_,Small,T.scale_);
                    const QPointF Half(T.slopes_.width_*.5,T.slopes_.height_*.5);
                    const QPoint P(qRound(C.x()-Half.x())+16,qRound(C.y()-Half.y())+16);
                    const int R = S.Reach();
                    for (int Y = -R; Y <= R; ++Y)
                        for (int X = -R; X <= R; ++X) {
                            const auto L = compare(Rough,T,P.x()+X,P.y()+Y);
                            if (L.score_ > Best.score_) Best = {&S,L.score_,T.scale_,QPointF(P.x()+X-16,P.y()+Y-16)+Half};
                        }
                }
                if (Best.score_ > (S.small_ ? (Certain ? .45 : .35) : (Certain ? .24 : .2))) Hits.push_back(Best);
            }
            std::sort(Hits.begin(),Hits.end(),[](const Hit& A,const Hit& B) { return A.score_ > B.score_; });

            // 큰 그림에서 크기와 자리를 화소까지 맞추고, 짙기가 닮은 견본을 고른다.
            QList<Mark> Result;
            QList<double> Scores;
            std::optional<Slopes> Sharp;
            const int Width = std::min(1200,Page.width());
            QHash<int,int> Tried;
            for (const auto& H : Hits) {
                if (Stop.stop_requested()) return {};
                const auto& M = H.site_->mark_;
                if (++Tried[M.anchor_] > 5) continue;
                if (!Sharp) Sharp = Around(Gray,Width);
                const double U = double(Width)/Coarse;
                auto Center = H.center_*U;
                double Scale = H.scale_, Best = 0, Gain = 0;
                const auto Try = [&](double Size, int Radius) {
                    const auto T = stencil(H.site_->gray_,Size,Width/900.);
                    const QPointF Half(T.slopes_.width_*.5,T.slopes_.height_*.5);
                    const auto From = H.site_->small_ ? Center : predict(M,QSizeF(Width,Sharp->height_-32),Size);
                    const QPoint P(qRound(From.x()-Half.x())+16,qRound(From.y()-Half.y())+16);
                    for (int Y = -Radius; Y <= Radius; ++Y)
                        for (int X = -Radius; X <= Radius; ++X) {
                            const auto L = compare(*Sharp,T,P.x()+X,P.y()+Y);
                            if (L.score_ > Best) { Best = L.score_; Gain = L.gain_; Scale = Size; Center = QPointF(P.x()+X-16,P.y()+Y-16)+Half; }
                        }
                };
                Try(H.scale_,int(std::ceil(U))+1);
                for (const double D : {.012,.006,.003})
                    for (const double Way : {-D,D,-D,D}) Try(Scale+Way,2);
                // 회색 종이에서는 같은 로고도 흰 종이에서보다 옅다.
                if (Best < (H.site_->small_ ? .4 : .2) || Gain < .35 || Gain > 1.8) continue;
                const double F = Scale*Original.width()/900.;
                auto Out = M;
                const auto Size = (QSizeF(M.pattern_.size())*F).toSize();
                if (!Fits(Size,MaxPattern)) continue;
                for (auto* Image : {&Out.pattern_,&Out.mask_,&Out.hole_})
                    *Image = Image->scaled(Size,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(Image->format());
                Out.page_ = Original;
                Out.center_ = Center*(double(Original.width())/Width);
                if (Ready) {
                    coverNumber(Out,number(Out));
                    if (!settle(Out)) continue;
                    CacheBody(Out,Body(Out.pattern_,qRgb(255,255,255),Out.mask_));
                }
                if (!Valid(Out)) continue;
                // 짙기가 다른 견본은 획의 자리가 같아도 덜 맞는 것으로 친다.
                const double Value = Best-.15*std::abs(std::log(Gain));
                const auto Spot = std::find_if(Result.begin(),Result.end(),[&](const Mark& R) {
                    return QLineF(R.center_,Out.center_).length() < std::max(R.pattern_.width(),Out.pattern_.width())*.4;
                });
                if (Spot == Result.end()) { Result.append(Out); Scores.append(Value); }
                else if (auto& Old = Scores[Spot-Result.begin()]; Value > Old) { *Spot = Out; Old = Value; }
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
                auto* P = M.pattern_.scanLine(Y);
                for (int X = 0; X < Number.width(); ++X, P += 4) {
                    if (Use[X] < 128 || !P[3]) continue;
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
        bool polish(Mark& M, const QList<Crop>& Crops, std::stop_token Stop)
        {
            const int W = M.pattern_.width(), H = M.pattern_.height();
            const auto N = size_t(W)*H;
            const int Radius = std::max(4,W/18);
            std::vector<float> Alpha(N), Shade(N);
            std::vector<uchar> Use(N);
            for (int Y = 0; Y < H; ++Y) {
                const auto *P = M.pattern_.constScanLine(Y), *Mask = M.mask_.constScanLine(Y);
                for (int X = 0; X < W; ++X, P += 4) {
                    const auto I = size_t(Y)*W+X;
                    Alpha[I] = std::min(.8f,P[3]/255.f);
                    Shade[I] = float(qGray(P[0],P[1],P[2]));
                    // 견본에 빠진 옅은 무늬도 여러 장에 같이 있으면 배운다.
                    if (!Mask[X]) Alpha[I] = 0;
                    Use[I] = !Mask[X] || P[3] <= 255*HoleAlpha;
                }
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
                    if (std::abs(Shared[I]) > 60) Shared[I] = 0;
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

    bool detail::Refine(Mark& M, const Mark& Probe, const QList<MarkSample>& Samples, std::stop_token Stop)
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
        if (Crops.size() < 6 || !polish(M,Crops,Stop)) return false;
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
        QList<Mark> Result;
        for (const auto& G : Groups) {
            if (G.size() < 2 || Result.size() == 6 || Stop.stop_requested()) break;
            // 같은 로고가 여백만 달리 찍힌 화도 있다. 이름이 겹치면 가장 흔한 자리만 쓴다.
            if (std::any_of(Result.cbegin(),Result.cend(),[&](const Mark& R) { return R.id_ == G.front().mark_.id_; })) continue;
            // 장마다 크기가 달라도 로고의 화소 수가 같은 책이 있다.
            double Pixels[2]{1e9,0}, Ratios[2]{1e9,0};
            for (const auto& S : G) {
                const double Size = S.mark_.pattern_.width(), Ratio = Size*G.front().mark_.page_.width()/S.mark_.page_.width();
                Pixels[0] = std::min(Pixels[0],Size); Pixels[1] = std::max(Pixels[1],Size);
                Ratios[0] = std::min(Ratios[0],Ratio); Ratios[1] = std::max(Ratios[1],Ratio);
            }
            const bool Fixed = Pixels[1]-Pixels[0] < Ratios[1]-Ratios[0];
            // 잰 크기는 장마다 조금씩 다르다. 가운데 크기를 쓴다.
            std::vector<const Seen*> Order;
            for (const auto& S : G) Order.push_back(&S);
            std::nth_element(Order.begin(),Order.begin()+Order.size()/2,Order.end(),[](const Seen* A,const Seen* B) { return A->mark_.pattern_.width() < B->mark_.pattern_.width(); });
            auto M = Order[Order.size()/2]->mark_;
            M.scaling_ = Fixed ? 0 : 1;
            auto Number = number(M);
            if (!settle(M,&Number)) continue;
            auto Probe = M;
            coverNumber(Probe,Number);
            CacheBody(Probe,Body(Probe.pattern_,qRgb(255,255,255),Probe.mask_));
            if (Refine(M,Probe,Samples,Stop)) M.samples_ = 24;
            else M = Probe;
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
