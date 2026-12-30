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
#include <bit>
#include <cmath>
#include <numeric>
#include <cstdint>
#include <numbers>

namespace hc::document::watermark
{
    using namespace detail;
    namespace
    {
#include "imageWatermarkLogos.inl"

        // 만화는 흑백이라 로고의 색차가 곧 신호다. 잉크가 반쯤 비쳐도 색차의 모양은 그대로다.
        struct Probe { float x_, y_, u_, v_; };
        struct Fold { int count_; double energy_; std::vector<Probe> probes_; }; // 평균을 뺀 색차
        struct Logo
        {
            const LogoData* data_;
            std::array<Fold, 3> folds_; // 앞의 24개 · 앞의 96개 · 전부
            QRectF core_;
            QImage hole_;
            std::array<Probe, 4> peaks_; // 줄여도 색이 남는 점
            std::array<Probe, 6> pale_; // 같은 그림 안에서 상대적으로 무채색인 점
        };

        std::vector<Logo> load()
        {
            std::vector<Logo> Result;
            for (const auto& Data : LogoTable) {
                Logo Item{&Data};
                const auto Raw = qUncompress(QByteArray::fromBase64(Data.probes_));
                const auto Bits = qUncompress(QByteArray::fromBase64(Data.hole_));
                const int Stride = (Data.width_+7)/8;
                if (Raw.size() < 96*6 || Bits.size() != Stride*Data.height_) continue;
                std::vector<Probe> All;
                float Left = 1e9f, Top = 1e9f, Right = 0, Bottom = 0;
                for (qsizetype I = 0; I+6 <= Raw.size(); I += 6) {
                    const auto* P = reinterpret_cast<const uchar*>(Raw.constData())+I;
                    const Probe Next{float(P[0]|P[1]<<8), float(P[2]|P[3]<<8), 2.f*qint8(P[4]), 2.f*qint8(P[5])};
                    All.push_back(Next);
                    if (std::abs(Next.u_)+std::abs(Next.v_) < 40) continue;
                    Left = std::min(Left,Next.x_);
                    Top = std::min(Top,Next.y_);
                    Right = std::max(Right,Next.x_);
                    Bottom = std::max(Bottom,Next.y_);
                }
                Item.core_ = QRectF(QPointF(Left,Top),QPointF(Right,Bottom));
                std::partial_sort_copy(All.begin(),All.begin()+24,Item.peaks_.begin(),Item.peaks_.end(),
                    [](const Probe& A, const Probe& B) { return A.u_*A.u_+A.v_*A.v_ > B.u_*B.u_+B.v_*B.v_; });
                std::partial_sort_copy(All.begin(),All.begin()+96,Item.pale_.begin(),Item.pale_.end(),
                    [](const Probe& A, const Probe& B) { return A.u_*A.u_+A.v_*A.v_ < B.u_*B.u_+B.v_*B.v_; });
                for (int K = 0; const size_t Most : {size_t(24),size_t(96),All.size()}) {
                    auto& F = Item.folds_[K++];
                    F.probes_.assign(All.begin(),All.begin()+Most);
                    F.count_ = int(Most);
                    F.energy_ = 0;
                    float U = 0, V = 0;
                    for (const auto& P : F.probes_) { U += P.u_/Most; V += P.v_/Most; }
                    for (auto& P : F.probes_) {
                        P.u_ -= U;
                        P.v_ -= V;
                        F.energy_ += P.u_*P.u_+P.v_*P.v_;
                    }
                }
                Item.hole_ = Plane({Data.width_,Data.height_});
                for (int Y = 0; Y < Data.height_; ++Y)
                    for (int X = 0; X < Data.width_; ++X)
                        if (Bits[Y*Stride+X/8] & (0x80 >> X%8)) Item.hole_.scanLine(Y)[X] = 255;
                Result.push_back(std::move(Item));
            }
            return Result;
        }

        const std::vector<Logo>& logos()
        {
            static const auto Table = load();
            return Table;
        }

        // R-G 와 (R+G)/2-B
        struct Tint
        {
            int width_ = 0, height_ = 0;
            std::vector<std::array<float,2>> data_;
            const std::array<float,2>& At(int X, int Y) const { return data_[size_t(Y)*width_+X]; }
        };
        std::array<float,2> tint(QRgb C) { return {float(qRed(C)-qGreen(C)), (qRed(C)+qGreen(C))/2.f-qBlue(C)}; }
        Tint tints(const QImage& RGB)
        {
            Tint Result{RGB.width(),RGB.height()};
            Result.data_.resize(size_t(RGB.width())*RGB.height());
            for (int Y = 0; Y < RGB.height(); ++Y) {
                const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(Y));
                for (int X = 0; X < RGB.width(); ++X) Result.data_[size_t(Y)*RGB.width()+X] = tint(Row[X]);
            }
            return Result;
        }

        struct Spot { double score_ = 0, rate_ = 0, x_ = 0, y_ = 0, unit_ = 0; const Logo* logo_ = nullptr; double detail_ = 0; };
        // 격자의 색 점과 장의 색차가 얼마나 닮았는지. 배경이 비치는 판도 rate_ 만 작아질 뿐 점수는 같다.
        template<class Sampler>
        std::pair<double,double> compare(const Fold& F, Sampler Read)
        {
            float U = 0, V = 0, Square = 0, Dot = 0;
            for (const auto& P : F.probes_) {
                const auto C = Read(P);
                U += C[0];
                V += C[1];
                Square += C[0]*C[0]+C[1]*C[1];
                Dot += C[0]*P.u_+C[1]*P.v_;
            }
            const double Energy = Square-(U*U+V*V)/F.count_;
            if (Energy < 40.*F.count_ || Dot <= 0) return {};
            return {Dot/std::sqrt(Energy*F.energy_), Dot/F.energy_};
        }

        // 가장 짙은 점 중 두 곳에도 비슷한 색이 없으면 첫 24점 비교를 건너뛴다.
        // 색차의 주성분과 부호별로 한 줄씩 비트로 모아 64자리씩 거른다.
        struct ColorRows
        {
            using Word = std::uint64_t;
            int stride_;
            std::vector<std::array<Word,5>> bits_;

            explicit ColorRows(const Tint& Small) : stride_((Small.width_+63)/64+1), bits_(size_t(stride_)*(Small.height_+1))
            {
                for (int Y = 0; Y < Small.height_; ++Y)
                    for (int X = 0; X < Small.width_; ++X) {
                        const auto& C = Small.At(X,Y);
                        auto& Bits = bits_[size_t(Y)*stride_+X/64];
                        const Word Bit = Word(1) << (X%64);
                        if (C[0] > 6) Bits[0] |= Bit;
                        if (C[0] < -6) Bits[1] |= Bit;
                        if (C[1] > 6) Bits[2] |= Bit;
                        if (C[1] < -6) Bits[3] |= Bit;
                        if (std::abs(C[0])+std::abs(C[1]) < 24) Bits[4] |= Bit;
                    }
            }
            Word At(int X, int Y, int K) const
            {
                const auto I = size_t(Y)*stride_+X/64;
                const int Shift = X%64;
                return (bits_[I][K] >> Shift) | (Shift ? bits_[I+1][K] << (64-Shift) : 0);
            }
        };

        // 줄인 장에서 로고마다 닮은 자리 몇 곳을 고른다.
        std::vector<Spot> rough(const Tint& Small, double Reference, std::stop_token Stop)
        {
            const int W = Small.width_, H = Small.height_;
            const ColorRows Colors(Small);
            const bool Strip = H > 2*W;
            std::vector<double> Sum(size_t(W+1)*(H+1));
            for (int Y = 0; Y < H; ++Y) {
                double Row = 0;
                for (int X = 0; X < W; ++X) {
                    const auto& C = Small.At(X,Y);
                    Row += std::abs(C[0])+std::abs(C[1]);
                    Sum[size_t(Y+1)*(W+1)+X+1] = Sum[size_t(Y)*(W+1)+X+1]+Row;
                }
            }
            const auto Total = [&](int X, int Y, int DX, int DY) {
                const auto At = [&](int U, int V) { return Sum[size_t(V)*(W+1)+U]; };
                return At(X+DX,Y+DY)-At(X,Y+DY)-At(X+DX,Y)+At(X,Y);
            };
            std::vector<Spot> Result;
            for (const auto& L : logos()) {
                std::vector<Spot> Best;
                for (double S = L.data_->least_; S <= L.data_->most_; S *= 1.08) {
                    const double Unit = L.data_->unit_*Reference*S;
                    const int DX = int(L.core_.width()*Unit), DY = int(L.core_.height()*Unit);
                    if (DX < 6 || DY < 6 || DX >= W || DY >= H) continue;
                    struct Offset { int x_, y_, channel_; };
                    std::array<Offset,4> Peaks;
                    std::array<QPoint,6> Pale;
                    for (size_t I = 0; I < Pale.size(); ++I) {
                        const auto& P = L.pale_[I];
                        Pale[I] = {std::clamp(qRound((P.x_-L.core_.x())*Unit),0,DX),
                                   std::clamp(qRound((P.y_-L.core_.y())*Unit),0,DY)};
                    }
                    for (size_t I = 0; I < Peaks.size(); ++I) {
                        const auto& P = L.peaks_[I];
                        const int Channel = std::abs(P.u_) > std::abs(P.v_) ? int(P.u_ < 0) : 2+int(P.v_ < 0);
                        Peaks[I] = {std::clamp(qRound((P.x_-L.core_.x())*Unit),0,DX),
                                    std::clamp(qRound((P.y_-L.core_.y())*Unit),0,DY),Channel};
                    }
                    // 앞 24점은 96점의 접두부다. 가장자리에서만 점마다 경계를 검사한다.
                    std::array<QPoint,96> Steps;
                    std::array<int,96> Indices;
                    int Left = 0, Top = 0, Right = W, Bottom = H;
                    for (size_t I = 0; I < Steps.size(); ++I) {
                        const auto& P = L.folds_[1].probes_[I];
                        const int X = qRound((P.x_-L.core_.x())*Unit), Y = qRound((P.y_-L.core_.y())*Unit);
                        Steps[I] = {X,Y};
                        Indices[I] = Y*W+X;
                        Left = std::max(Left,-X);
                        Top = std::max(Top,-Y);
                        Right = std::min(Right,W-X);
                        Bottom = std::min(Bottom,H-Y);
                    }
                    const auto Score = [&](size_t K, int X, int Y) {
                        size_t I = 0;
                        if (X >= Left && Y >= Top && X < Right && Y < Bottom) {
                            const auto* Origin = &Small.At(X,Y);
                            return compare(L.folds_[K],[&](const Probe&) { return Origin[Indices[I++]]; });
                        }
                        return compare(L.folds_[K],[&](const Probe&) -> std::array<float,2> {
                            const auto Step = Steps[I++];
                            const int U = X+Step.x(), V = Y+Step.y();
                            // 얼굴 밖의 점은 장을 벗어나거나 이웃 화소에 걸리기 쉽다.
                            return U >= 0 && V >= 0 && U < W && V < H ? Small.At(U,V) : std::array<float,2>{};
                        });
                    };
                    for (int Y = 0; Y+DY <= H; Y += 2) {
                        if (Stop.stop_requested()) return {};
                        // 아주 긴 띠는 로고가 붙는 양 끝만 본다.
                        if (H > 1600 && Y > 800 && Y < H-800) { Y = H-800; continue; }
                        // 이 줄 전체의 색차도 한 칸에 필요한 합보다 작으면 어느 자리도 통과하지 못한다.
                        const double Least = 9.*DX*DY;
                        if (Sum[size_t(Y+DY)*(W+1)+W]-Sum[size_t(Y)*(W+1)+W] < Least) continue;
                        for (int Base = 0; Base+DX <= W; Base += 64) {
                            // 옅은 원본 견본은 밑그림 때문에 개별 점의 색차 부호까지 바뀔 수 있다.
                            ColorRows::Word Candidates = 0x5555555555555555ULL;
                            if (L.data_->distinctPeaks_ || Strip) {
                                ColorRows::Word One = 0, Two = 0;
                                for (const auto& P : Peaks) {
                                    const auto Bits = Colors.At(Base+P.x_,Y+P.y_,P.channel_);
                                    Two |= One & Bits;
                                    One |= Bits;
                                }
                                Candidates &= Two;
                            }
                            // 긴 웹툰의 넓은 단색 면은 얼굴과 무채색 획이 함께 있는 곳만 비교한다.
                            if (Strip && Candidates) {
                                ColorRows::Word One = 0, Two = 0;
                                for (const auto& P : Pale) {
                                    const auto Bits = Colors.At(Base+P.x(),Y+P.y(),4);
                                    Two |= One & Bits;
                                    One |= Bits;
                                }
                                Candidates &= Two;
                            }
                            for (auto Bits = Candidates; Bits; Bits &= Bits-1) {
                                const int X = Base+std::countr_zero(Bits);
                                if (X+DX > W) break;
                                if (Total(X,Y,DX,DY) < Least || Score(0,X,Y).first < .5) continue;
                                Spot Near;
                                for (int V = std::max(0,Y-1); V <= Y+1; ++V)
                                    for (int U = std::max(0,X-1); U <= X+1; ++U)
                                        if (const auto [N,Rate] = Score(1,U,V); N > Near.score_)
                                            Near = {N,Rate,U-L.core_.x()*Unit,V-L.core_.y()*Unit,Unit,&L};
                                if (Near.score_ < .55) continue;
                                const auto Close = [&](const Spot& B) { return std::abs(B.x_-Near.x_) < DX/2+2 && std::abs(B.y_-Near.y_) < DY/2+2; };
                                if (const auto Old = std::find_if(Best.begin(),Best.end(),Close); Old != Best.end()) {
                                    if (Near.score_ > Old->score_) *Old = Near;
                                } else Best.push_back(Near);
                            }
                        }
                    }
                }
                // 한 장에 같은 로고가 둘 있기도 하다. 짙은 쪽의 언저리가 자리를 다 차지하지 않게 겹치는 것부터 버린다.
                std::ranges::sort(Best,std::greater{},&Spot::score_);
                std::vector<QRectF> Kept;
                for (const auto& At : Best) {
                    const QRectF Face(At.x_+L.core_.x()*At.unit_,At.y_+L.core_.y()*At.unit_,L.core_.width()*At.unit_,L.core_.height()*At.unit_);
                    if (std::ranges::any_of(Kept,[&](const QRectF& Old) { return Old.intersects(Face); })) continue;
                    Kept.push_back(Face);
                    Result.push_back(At);
                    if (Kept.size() == 3) break;
                }
            }
            return Result;
        }

        // 두 색으로 나뉜 배경도 전체 모양은 로고와 닮는다. 얼굴을 아홉 칸으로 나눠 칸마다 평균을 빼고도 맞는지 본다.
        template<class Sampler>
        double detail(const Logo& L, Sampler Read)
        {
            struct Sum { double u_ = 0, v_ = 0, a_ = 0, b_ = 0, uu_ = 0, aa_ = 0, ua_ = 0; int count_ = 0; };
            std::array<Sum,9> Cells{};
            for (const auto& P : L.folds_[2].probes_) {
                if (!L.core_.contains(P.x_,P.y_)) continue;
                const auto C = Read(P);
                const int X = std::min(2,int(3*(P.x_-L.core_.x())/L.core_.width())), Y = std::min(2,int(3*(P.y_-L.core_.y())/L.core_.height()));
                auto& S = Cells[Y*3+X];
                ++S.count_;
                S.u_ += P.u_;
                S.v_ += P.v_;
                S.a_ += C[0];
                S.b_ += C[1];
                S.uu_ += P.u_*P.u_+P.v_*P.v_;
                S.aa_ += C[0]*C[0]+C[1]*C[1];
                S.ua_ += P.u_*C[0]+P.v_*C[1];
            }
            double UU = 0, AA = 0, UA = 0;
            for (const auto& S : Cells) {
                if (S.count_ < 4) continue;
                UU += S.uu_-(S.u_*S.u_+S.v_*S.v_)/S.count_;
                AA += S.aa_-(S.a_*S.a_+S.b_*S.b_)/S.count_;
                UA += S.ua_-(S.u_*S.a_+S.v_*S.b_)/S.count_;
            }
            return UU > 0 && AA > 0 ? UA/std::sqrt(UU*AA) : 0;
        }

        // 원본에서 소수 화소까지 자리와 크기를 맞춘다.
        void settle(const QImage& RGB, Spot& At, double Step)
        {
            const int W = RGB.width(), H = RGB.height();
            const auto Pixel = [&](int X, int Y) -> std::array<float,2> {
                return X >= 0 && Y >= 0 && X < W && Y < H ? tint(reinterpret_cast<const QRgb*>(RGB.constScanLine(Y))[X]) : std::array<float,2>{};
            };
            const auto Sample = [&](double X, double Y, double Unit) {
                return [&Pixel,X,Y,Unit](const Probe& P) -> std::array<float,2> {
                    const double U = X+(P.x_+.5)*Unit-.5, V = Y+(P.y_+.5)*Unit-.5;
                    const int L = int(std::floor(U)), T = int(std::floor(V));
                    const float A = float(U-L), B = float(V-T);
                    const auto P0 = Pixel(L,T), P1 = Pixel(L+1,T), P2 = Pixel(L,T+1), P3 = Pixel(L+1,T+1);
                    std::array<float,2> C;
                    for (int I = 0; I < 2; ++I) C[I] = (P0[I]*(1-A)+P1[I]*A)*(1-B)+(P2[I]*(1-A)+P3[I]*A)*B;
                    return C;
                };
            };
            const auto Score = [&](double X, double Y, double Unit) { return compare(At.logo_->folds_[2],Sample(X,Y,Unit)); };
            const auto Middle = At.logo_->core_.center();
            std::tie(At.score_,At.rate_) = Score(At.x_,At.y_,At.unit_);
            for (double Grow = .04; Step > .06; Step /= 2, Grow /= 2)
                for (bool Better = true; Better;) {
                    Better = false;
                    const auto From = At;
                    for (const auto& [X,Y,G] : {std::array{Step,0.,0.},{-Step,0.,0.},{0.,Step,0.},{0.,-Step,0.},{0.,0.,Grow},{0.,0.,-Grow}}) {
                        // 크기는 얼굴의 가운데를 붙잡고 바꾼다.
                        const double Unit = From.unit_*(1+G);
                        const double U = From.x_+X+Middle.x()*(From.unit_-Unit), V = From.y_+Y+Middle.y()*(From.unit_-Unit);
                        const auto [N,Rate] = Score(U,V,Unit);
                        if (N > At.score_+1e-5) { At = {N,Rate,U,V,Unit,At.logo_}; Better = true; }
                    }
                }
            At.detail_ = detail(*At.logo_,Sample(At.x_,At.y_,At.unit_));
        }

        // 원은 검은색을 고르게 얹은 것이라 밑의 그림이 그대로 남아 있다. 얹은 양과 테두리가 번진 모양을 그 장에서 잰다.
        struct Veil
        {
            double reach_ = 5; // 테두리 안팎으로 재는 거리( 격자 )
            double amount_ = 0;
            std::array<double,21> edge_{}; // 안쪽 1 에서 바깥쪽 0 까지
            // Depth 는 테두리에서 안으로 들어간 거리( 격자 )
            double At(double Depth) const
            {
                const double X = std::clamp((reach_-Depth)/reach_*10,0.,double(edge_.size()-1));
                const int I = std::min(int(X),int(edge_.size())-2);
                return amount_*(edge_[I]+(edge_[I+1]-edge_[I])*(X-I));
            }
        };
        Veil veil(const QImage& RGB, const Spot& At, const QImage& Hole, QPoint Corner, double Reach, int Floor = 110)
        {
            const auto& Data = *At.logo_->data_;
            const auto Point = [&](double Angle, double R) {
                return QPointF(At.x_+(Data.discX_+R*std::cos(Angle)+.5)*At.unit_-.5,At.y_+(Data.discY_+R*std::sin(Angle)+.5)*At.unit_-.5);
            };
            const auto Gray = [&](int X, int Y) {
                if (!RGB.rect().contains(X,Y)) return -1;
                if (const auto Q = QPoint(X,Y)-Corner; Hole.rect().contains(Q) && Hole.constScanLine(Q.y())[Q.x()]) return -1;
                return qGray(reinterpret_cast<const QRgb*>(RGB.constScanLine(Y))[X]);
            };
            // 망점과 선화에서도 작은 창의 가장 밝은 값은 종이 색이다.
            const int Side = Reach < 5 ? 1 : 2;
            const auto Paper = [&](QPointF P) {
                int Top = 0;
                for (int V = -Side; V <= Side; ++V)
                    for (int U = -Side; U <= Side; ++U) {
                        const int G = Gray(qRound(P.x())+U,qRound(P.y())+V);
                        if (G < 0) return -1;
                        Top = std::max(Top,G);
                    }
                return Top;
            };
            const double Away = Reach+(Side+1)/At.unit_;
            std::vector<std::pair<double,double>> Shares; // 얹은 양, 각도
            for (int I = 0; I < 360; ++I) {
                const double Angle = I*std::numbers::pi/180;
                const int In = Paper(Point(Angle,Data.radius_-Away)), Out = Paper(Point(Angle,Data.radius_+Away));
                if (In >= 0 && Out >= Floor) Shares.push_back({1-double(In)/Out,Angle});
            }
            Veil Result{Reach};
            if (Shares.size() < 16) return Result;
            const auto Middle = [](auto& List) {
                std::ranges::nth_element(List,List.begin()+List.size()/2);
                return List[List.size()/2];
            };
            const double Amount = Middle(Shares).first;
            // 그림의 어두운 곳에 걸친 테두리는 훨씬 짙게 재어진다. 로고가 흔히 쓰는 값을 벗어나면 둘레가 고르게 맞을 때만 원으로 본다.
            if (Amount < .06 || Amount > std::max(.55,Data.veil_)) return Result;
            const auto Agree = [&](const auto& S) { return std::abs(S.first-Amount) < (Floor < 110 ? .1 : .05); };
            const bool Usual = Floor >= 110 && Amount >= .1 && Amount <= Data.veil_ && Reach >= 5;
            if (std::ranges::count_if(Shares,Agree)*(Usual ? 6 : 3) < 2*std::ssize(Shares)) return Result;
            Result.amount_ = Amount;
            for (size_t K = 0; K < Result.edge_.size(); ++K) {
                std::vector<double> Seen;
                for (const auto& S : Shares) {
                    if (!Agree(S)) continue;
                    const auto P = Point(S.second,Data.radius_+Reach*(K/10.-1)), Far = Point(S.second,Data.radius_+Away);
                    const int G = Gray(qRound(P.x()),qRound(P.y())), Base = Gray(qRound(Far.x()),qRound(Far.y()));
                    if (G >= 0 && Base >= Floor) Seen.push_back((1-double(G)/Base)/Amount);
                }
                Result.edge_[K] = Seen.size() < 12 ? (K*2 < Result.edge_.size()-1 ? 1 : K*2 > Result.edge_.size()-1 ? 0 : .5) : std::clamp(Middle(Seen),0.,1.);
            }
            Result.edge_.front() = 1;
            Result.edge_.back() = 0;
            for (size_t K = 1; K < Result.edge_.size(); ++K) Result.edge_[K] = std::min(Result.edge_[K],Result.edge_[K-1]);
            return Result;
        }

        int apart(const QColor& A, const QColor& B)
        {
            return std::max({std::abs(A.red()-B.red()),std::abs(A.green()-B.green()),std::abs(A.blue()-B.blue())});
        }

        // 모서리까지 네모로 키우면 대각선 쪽에 더 먼 글자가 들어온다.
        QImage bleed(const QImage& Shape)
        {
            auto Hole = Expand(Shape,3,2);
            const auto Tall = Expand(Shape,2,3);
            for (int Y = 0; Y < Hole.height(); ++Y) {
                auto* Row = Hole.scanLine(Y);
                for (int X = 0; X < Hole.width(); ++X) Row[X] |= Tall.constScanLine(Y)[X];
            }
            return Hole;
        }

        // 배지 옆의 공지는 줄 수와 문장이 바뀐다. 무채색 바탕에 같은 파란 잉크가
        // 여러 줄 모일 때만 그 획을 덮고, 글줄 사이의 목차와 쪽 번호는 남긴다.
        bool note(const QImage& RGB, const QRect& Badge, MarkRepair& Result)
        {
            const auto Area = Badge.adjusted(Badge.width()/2,-7*Badge.height()/2,7*Badge.width()/2,Badge.height()/4).intersected(RGB.rect());
            if (Area.isEmpty()) return false;
            auto Ink = Plane(Area.size());
            int Blue = 0, Other = 0;
            QRect Bounds;
            for (int Y = 0; Y < Area.height(); ++Y) {
                const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(Area.y()+Y))+Area.left();
                for (int X = 0; X < Area.width(); ++X) {
                    if (Badge.contains(X+Area.x(),Y+Area.y())) continue;
                    const int R = qRed(Row[X]), G = qGreen(Row[X]), B = qBlue(Row[X]);
                    if (B-std::max(R,G) > 26 && std::abs(R-G) < 50) {
                        Ink.scanLine(Y)[X] = 255;
                        Bounds |= QRect(X,Y,1,1);
                        ++Blue;
                    } else if (std::max({R,G,B})-std::min({R,G,B}) > 45) ++Other;
                }
            }
            if (Bounds.width() < Badge.width()/2 || Bounds.height() < Badge.height()/2 ||
                Blue < Badge.width()*Badge.height()/20 || Blue > Bounds.width()*Bounds.height()/2 || Other > Blue/3) return false;
            auto Hole = bleed(Ink);
            for (int Y = 0; Y < Area.height(); ++Y)
                for (int X = 0; X < Area.width(); ++X) {
                    if (Ink.constScanLine(Y)[X] || !Hole.constScanLine(Y)[X]) continue;
                    const auto C = RGB.pixel(X+Area.x(),Y+Area.y());
                    if (qGray(C) < 160 && qBlue(C)-std::max(qRed(C),qGreen(C)) < 14)
                        Hole.scanLine(Y)[X] = 0;
                }
            Result.holes_.append({Area,Hole});
            return true;
        }

        // 제목과 주소의 길이가 달라지면 견본 끝에서 글자가 잘린다.
        // 마지막 줄의 흑백 획이 계속 이어지는 동안에만 기준선을 내린다.
        void address(const QImage& RGB, const QRect& Area, QImage& Shape, const Spot& At)
        {
            const auto& D = *At.logo_->data_;
            if (!D.distinctPeaks_ && D.width_ >= 2*D.height_) {
                // 짧은 세 줄 판은 마지막 빗금 바로 옆에 본문이 붙기도 한다.
                // 첫 줄 글자와 오른쪽 여백이 모두 확인되면 그 판의 행 길이를 쓴다.
                const auto Column = [&](double U) { return std::clamp(qRound(At.x_+U*At.unit_)-Area.x(),0,Area.width()); };
                const auto Line = [&](double V) { return std::clamp(qRound(At.y_+V*At.unit_)-Area.y(),0,Area.height()); };
                const auto Dark = [&](int X) {
                    int N = 0;
                    for (int Y = Line(19); Y < Line(32); ++Y)
                        N += qGray(RGB.pixel(X+Area.x(),Y+Area.y())) < 140;
                    return N;
                };
                int Letters = 0, Gap = 0;
                for (int X = Column(90); X < Column(175); ++X) Letters += Dark(X) > 0;
                for (int X = Column(182); X < Column(189); ++X) Gap += Dark(X) == 0;
                if (Letters >= 20*At.unit_ && Gap >= 3*At.unit_) {
                    for (int Y = 0; Y < Shape.height(); ++Y) {
                        auto* Row = Shape.scanLine(Y);
                        const int End = Column(Y < Line(52) ? 182 : 190);
                        std::fill(Row+End,Row+Shape.width(),0);
                    }
                    return;
                }
                // 옆으로 긴 판의 오른쪽 끝은 그림만으로 맞춘 위치에서
                // 벗어나기도 한다. 같은 잉크가 이어진 부분만 따라간다.
                for (int Y = 0; Y < Shape.height(); ++Y) {
                    auto* Row = Shape.scanLine(Y);
                    int X = Shape.width()-1;
                    while (X >= 0 && !Row[X]) --X;
                    if (X < Shape.width()*.8) continue;
                    const auto Color = RGB.pixelColor(Area.x()+X,Area.y()+Y);
                    if (qGray(Color.rgb()) < 65 || qGray(Color.rgb()) > 190) continue;
                    for (int U = X+1; U < std::min(X+11,Shape.width()); ++U) {
                        if (apart(RGB.pixelColor(Area.x()+U,Area.y()+Y),Color) > 16) break;
                        Row[U] = 255;
                    }
                }
            }
            if (!D.distinctPeaks_ || D.radius_ <= 0) return;
            const int L = std::max(qRound(At.x_)-Area.x()-2,0);
            const int R = std::min(qRound(At.x_+D.width_*At.unit_)-Area.x()+3,Area.width());
            const int Base = std::max(0,qRound(At.y_+D.height_*At.unit_)-Area.y());
            for (int Y = std::max(0,Base-qRound(D.height_*At.unit_*.38)); Y < Area.height(); ++Y) {
                const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(Area.y()+Y))+Area.x();
                int Strokes = 0;
                for (int X = L+2; X < R; ++X)
                    Strokes += std::abs(qGray(Row[X])-qGray(Row[X-2])) > 55;
                if (Strokes < (Y+qRound(D.height_*At.unit_*.22) < Base ? std::max(12,(R-L)/6) : 8)) {
                    if (Y >= Base) break;
                    continue;
                }
                // 줄이 끝나는 지점 뒤의 칸 선이나 쪽 번호까지 덮지 않는다.
                auto* To = Shape.scanLine(Y);
                for (int X = L+2; X < R; ++X)
                    if (std::abs(qGray(Row[X])-qGray(Row[X-2])) > 55) To[X] = To[X-1] = To[X-2] = 255;
            }
        }

        // 색이 옅은 판에서는 흰 여백에 인쇄된 검은 획이 얼굴이나 글자
        // 밑으로도 비친다. 어두운 바탕에서는 로고 자체의 검정을 구별할 수 없다.
        bool lightPaper(const QImage& RGB, const QRect& Area, const QImage& Shape, const Spot& At)
        {
            if (At.logo_->data_->radius_ <= 0 || At.rate_ >= .7) return false;
            int White = 0, Dark = 0, Free = 0, Gray = 0, Total = 0;
            for (int Y = 0; Y < Area.height(); Y += 2) {
                const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(Area.y()+Y))+Area.x();
                for (int X = 0; X < Area.width(); X += 2) {
                    Gray += qGray(Row[X]) < 170;
                    ++Total;
                    if (!Shape.constScanLine(Y)[X]) {
                        White += qGray(Row[X]) >= 200;
                        Dark += qGray(Row[X]) < 120;
                        ++Free;
                    }
                }
            }
            return (White*4 > Free*3 && Gray*6 < Total) || (At.rate_ < .48 && White*2 > Free && Dark*10 < Free);
        }

        // 원화의 획은 로고 밖에서부터 이어진다. 견본 끝의 검정 외곽선은
        // 구멍 안에 남기고 대사처럼 밖에서 들어온 선만 따라서 보호한다.
        QImage originalInk(const QImage& RGB, const QRect& Area, const QImage& Shape, bool Light, bool Screen)
        {
            const auto Outer = Expand(Shape,3,3);
            const auto Stamp = Expand(Shape,2,2);
            const auto Clear = [&](int X, int Y) {
                // 검은 여백 자체를 글자처럼 추적하지 않는다.
                for (int V = std::max(Y-3,0); V <= std::min(Y+3,Area.height()-1); ++V) {
                    const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(Area.y()+V))+Area.x();
                    for (int U = std::max(X-3,0); U <= std::min(X+3,Area.width()-1); ++U)
                        if (!Stamp.constScanLine(V)[U] && qGray(Row[U]) > 175) return true;
                }
                return false;
            };

            auto Ink = Plane(Area.size());
            std::vector<QPoint> Edge;
            for (int Y = 0; Y < Area.height(); ++Y) {
                const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(Area.y()+Y))+Area.x();
                auto* To = Ink.scanLine(Y);
                for (int X = 0; X < Area.width(); ++X) {
                    const auto C = Row[X];
                    const int Low = std::min({qRed(C),qGreen(C),qBlue(C)});
                    const int High = std::max({qRed(C),qGreen(C),qBlue(C)});
                    if (Light && qGray(C) < (Screen ? 76 : 105) && High-Low < 80) {
                        To[X] = 255;
                        Edge.emplace_back(X,Y);
                    } else if (High <= 158 && High-Low <= 33 && !Outer.constScanLine(Y)[X] && Clear(X,Y)) {
                        To[X] = 255;
                        Edge.emplace_back(X,Y);
                    } else if (Light ? qGray(C) < (Screen ? 139 : 147) && High-Low < 58 : High <= 160 && High-Low <= (Shape.constScanLine(Y)[X] ? 10 : 30)) To[X] = 1;
                }
            }
            for (int I = 0; I < 7 && !Edge.empty(); ++I) {
                std::vector<QPoint> More;
                for (const auto P : Edge)
                    for (int Y = std::max(P.y()-1,0); Y <= std::min(P.y()+1,Ink.height()-1); ++Y)
                        for (int X = std::max(P.x()-1,0); X <= std::min(P.x()+1,Ink.width()-1); ++X) {
                            auto& V = Ink.scanLine(Y)[X];
                            if (V != 1) continue;
                            V = 255;
                            More.emplace_back(X,Y);
                        }
                Edge.swap(More);
            }
            // 물음표와 느낌표의 점은 본 획에서 떨어져 있다. 바로 위까지
            // 이어진 획이 있고 양옆이 밝은 좁은 점도 남긴다.
            for (int Y = 4; Y+1 < Ink.height(); ++Y)
                for (int X = 2; X+2 < Ink.width(); ++X) {
                    if (Ink.constScanLine(Y)[X] != 1 || Ink.constScanLine(Y-1)[X]) continue;
                    const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(Y+Area.y()))+Area.x();
                    if (qGray(Row[X-2]) < 185 || qGray(Row[X+2]) < 185 || qGray(Row[X]) > 110) continue;
                    if (Ink.constScanLine(Y-3)[X] != 255 && Ink.constScanLine(Y-4)[X] != 255) continue;
                    for (int V = Y; V <= Y+1; ++V)
                        for (int U = X-1; U <= X+1; ++U)
                            if (Ink.constScanLine(V)[U]) Ink.scanLine(V)[U] = 255;
                }
            return Ink;
        }

        // 불투명한 부분을 제외하고 흑백 대비가 있는 획과 그 주위 한 화소를 남긴다.
        // 균일한 검은 면을 획으로 잡으면 얼굴 그림이나 회색 원의 끝까지 함께 남는다.
        QImage strokeBorder(const QImage& Out, const QRect& Area, const QImage& Shape, const QImage& Narrow,
                            const QImage& Wide, const QImage& Keep)
        {
            auto Lines = Plane(Area.size());
            for (int Y = 0; Y < Area.height(); ++Y) {
                auto* Ink = Lines.scanLine(Y);
                for (int X = 0; X < Area.width(); ++X) {
                    if (Narrow.constScanLine(Y)[X]) continue;
                    const auto P = Area.topLeft()+QPoint(X,Y);
                    const auto C = Out.pixel(P);
                    const int High = std::max({qRed(C),qGreen(C),qBlue(C)});
                    const int Low = std::min({qRed(C),qGreen(C),qBlue(C)});
                    if (High-Low > 38 || qGray(C) > 149) continue;
                    for (int V = std::max(Y-3,0); V <= std::min(Y+3,Area.height()-1) && !Ink[X]; ++V)
                        for (int U = std::max(X-3,0); U <= std::min(X+3,Area.width()-1); ++U)
                            if ((!Narrow.constScanLine(V)[U] || (qGray(C) < 70 && !Shape.constScanLine(V)[U])) &&
                                qGray(Out.pixel(Area.x()+U,Area.y()+V)) >= qGray(C)+45) {
                                Ink[X] = 255;
                                break;
                            }
                }
            }
            // 1~3화소만 고립된 점은 채우기가 긴 선으로 늘린다. 연결된 문장 부호는 예외다.
            auto Clean = Lines;
            for (int Y = 0; Y < Area.height(); ++Y)
                for (int X = 0; X < Area.width(); ++X) {
                    if (!Lines.constScanLine(Y)[X] || !Wide.constScanLine(Y)[X]) continue;
                    int Neighbours = 0;
                    for (int V = std::max(Y-2,0); V <= std::min(Y+2,Area.height()-1); ++V)
                        for (int U = std::max(X-2,0); U <= std::min(X+2,Area.width()-1); ++U)
                            Neighbours += Lines.constScanLine(V)[U] != 0;
                    if (Neighbours < 4 && Keep.constScanLine(Y)[X] != 255) Clean.scanLine(Y)[X] = 0;
                }
            return Expand(Clean,1,1);
        }

        // 위에서 들어온 가는 칸 선을 찾는다. 아래에서도 같은 폭의 선이
        // 확인될 때만 가려진 구간에 위쪽의 명암을 그대로 잇는다.
        struct Rules
        {
            std::vector<bool> margin_;
            std::vector<int> through_;

            Rules(const QImage& RGB, const QRect& Area) : margin_(Area.width())
            {
                if (Area.height() < 32) return;
                const auto Dark = [&](int X, int Y, int N) {
                    for (int I = Y; I < Y+N; ++I)
                        if (qGray(RGB.pixel(Area.x()+X,Area.y()+I)) >= 125) return false;
                    return true;
                };
                for (int X = 3; X+3 < Area.width(); ++X) {
                    if (!Dark(X,0,16)) continue;
                    const int Left = X;
                    while (X+1 < Area.width() && Dark(X+1,0,16)) ++X;
                    if (X-Left > 5 || X+3 >= Area.width() || Dark(Left-1,0,16)) continue;
                    const auto Clear = [&](int Y) {
                        return qGray(RGB.pixel(Area.x()+Left-3,Y)) > 165 &&
                               qGray(RGB.pixel(Area.x()+X+3,Y)) > 165;
                    };
                    if (!Clear(Area.top()) || !Clear(Area.top()+12)) continue;
                    std::fill(margin_.begin()+Left-3,margin_.begin()+X+4,true);
                    if (!Clear(Area.bottom()) || Dark(Left-1,Area.height()-5,5) || Dark(X+1,Area.height()-5,5)) continue;
                    bool Same = true;
                    for (int I = Left; I <= X; ++I) Same &= Dark(I,Area.height()-5,5);
                    if (Same)
                        for (int I = Left; I <= X; ++I) through_.push_back(I);
                }
            }
        };

        // 아래와 양옆이 흰 여백인 주소만 종이 색으로 채운다. 그림이 섞인 부분은 구멍으로 둔다.
        void paperMargins(const QImage& RGB, const QImage& Out, const QRect& Area, int CaptionTop, int End,
                          bool Wings, const Rules& Lines, const QImage& Wide, QImage& Hole, const auto& Paint)
        {
            if (Wings && Area.right() == RGB.width()-1 && Area.bottom() == RGB.height()-1) {
                for (int X = Area.width()-1; X >= Area.width()*3/4; --X) {
                    if (Lines.margin_[X]) break;
                    int White = 0, Dark = 0;
                    for (int Y = 0; Y < Area.height(); ++Y) {
                        if (Hole.constScanLine(Y)[X]) continue;
                        const int V = qGray(Out.pixel(Area.x()+X,Area.y()+Y));
                        White += V >= 245;
                        Dark += V < 227;
                    }
                    if (Dark || White < 10 || qGray(RGB.pixel(Area.x()+X,Area.bottom())) < 238) break;
                    for (int Y = 0; Y < Area.height(); ++Y) {
                        // 날개 끝에서 이미 밝게 복원한 회색 점도 흰 열에 포함한다.
                        if (!Hole.constScanLine(Y)[X] && qGray(Out.pixel(Area.x()+X,Area.y()+Y)) >= 245) continue;
                        Paint(Area.topLeft()+QPoint(X,Y),Qt::white);
                        Hole.scanLine(Y)[X] = 0;
                    }
                }
            }
            if (Area.width() < 20 || Area.width() == RGB.width()) return;
            int Start = Area.height();
            for (int Y = Area.height()-1; Y >= std::max(0,CaptionTop); --Y) {
                bool White = true;
                for (int I = 0; I < 4; ++I) {
                    if (Area.left() && qGray(RGB.pixel(Area.left()+I,Area.y()+Y)) < 238) White = false;
                    if (Area.right()+1 < RGB.width() && qGray(RGB.pixel(Area.right()-I,Area.y()+Y)) < 238) White = false;
                }
                if (!White) break;
                Start = Y;
            }
            if (Area.height()-Start <= 10) return;
            int Seen = 0;
            for (int X = 0; X < Area.width(); ++X)
                Seen += qGray(RGB.pixel(Area.x()+X,Area.bottom())) >= 245;
            if (Seen*10 < Area.width()*9) return;
            // 변형된 마지막 글자의 테두리가 견본 끝을 넘은 경우도 주소에 붙은 곳만 처리한다.
            for (int Y = Start; Y < Area.height(); ++Y) {
                auto* Row = Hole.scanLine(Y);
                for (int X = 0; X < Area.width(); ++X) {
                    const bool Tail = End >= 0 && X >= End-4 && X <= End+8 && X >= 7 && Wide.constScanLine(Y)[X-7];
                    if (Lines.margin_[X] || (!Row[X] && !Tail)) continue;
                    Paint(Area.topLeft()+QPoint(X,Y),Qt::white);
                    Row[X] = 0;
                }
            }
        }

        // 견본 바깥의 색과 망점을 센다. 글자 몇 획이나 JPEG 잡음 하나 때문에
        // 흰 여백을 무늬로 판단하지 않도록 이웃한 두 방향에서 밝기 변화를 잰다.
        enum class Ground { Plain, Color, Screen, Gray };

        Ground ground(const QImage& RGB, const QRect& Area, const QImage& Shape, bool Faint)
        {
            const auto Edge = Expand(Shape,4,4);
            int Seen = 0, Color = 0, Grain = 0, Mid = 0, White = 0, Dark = 0;
            for (int Y = 1; Y+1 < Area.height(); ++Y) {
                const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(Area.y()+Y))+Area.x();
                const auto* Above = reinterpret_cast<const QRgb*>(RGB.constScanLine(Area.y()+Y-1))+Area.x();
                for (int X = 1; X+1 < Area.width(); ++X) {
                    if (Edge.constScanLine(Y)[X]) continue;
                    const auto C = Row[X];
                    const int V = qGray(C);
                    Color += std::max({qRed(C),qGreen(C),qBlue(C)})-std::min({qRed(C),qGreen(C),qBlue(C)}) > 30;
                    Grain += std::abs(V-qGray(Row[X-1]))+std::abs(V-qGray(Above[X])) >= 24;
                    Mid += V >= 20 && V < 190;
                    White += V >= 223;
                    Dark += V < 100;
                    ++Seen;
                }
            }
            if (Seen > 50 && Color*5 > Seen) return Ground::Color;
            // 중간 명도만 가득하면 얇은 원호도 드러난다. 검은 선이나
            // 짙은 점이 섞여 실제 명암 차가 큰 자리만 좁게 채운다.
            if (Seen > 50 && !Faint && Grain*3 > Seen && Mid*3 > Seen && Mid*3 < Seen*2 &&
                Dark*5 > Seen && White*20 < Seen*7)
                return Grain*2 < Seen && Mid*2 > Seen ? Ground::Gray : Ground::Screen;
            return Ground::Plain;
        }

        // 뒤로 칸 선이 지나가면 밝은 종이도 둘로 나뉜다. 선 하나에
        // 붙어 있는 주소를 살리거나, 잘린 선을 흰 테두리로 두르지 않는다.
        bool panelLine(const QImage& RGB, const QRect& Area, int Top)
        {
            const int H = std::min(Area.height(),Top);
            if (H < 32) return false;
            int Longest = 0, Bottom = 0;
            for (int X = 0; X < Area.width(); ++X) {
                int Line = 0;
                for (int Y = 0; Y < H; ++Y) {
                    const int V = qGray(RGB.pixel(Area.x()+X,Area.y()+Y));
                    Line += V < 160;
                    Bottom += Y*5 >= H*4 && V < 80;
                }
                Longest = std::max(Line,Longest);
            }
            return Longest*5 >= H*3 && (Longest*5 >= H*4 || Bottom < H/2);
        }

        // 칸 선 바깥으로 흰 여백이 장 끝까지 이어지면 그 띠에서 모형이
        // 칸 안의 무늬를 반복해 그리지 않게 한다. 옅은 로고를 뚫고 보이는
        // 획이나 종이보다 어두운 바탕에 닿으면 여백은 거기서 멈춘다.
        int whiteMargin(const QImage& RGB, const QRect& Area, const QImage& Hole, bool Left)
        {
            if (Left ? Area.left() != 0 : Area.right() != RGB.width()-1) return 0;
            int X = 0;
            for (; X < Area.width(); ++X) {
                const int U = Left ? X : Area.width()-1-X;
                int Free = 0, White = 0;
                for (int Y = 0; Y < Area.height(); ++Y) {
                    const int V = qGray(RGB.pixel(U+Area.x(),Y+Area.y()));
                    if (V < 100) return std::max(0,X-3);
                    if (Hole.constScanLine(Y)[U]) continue;
                    if (V < 185) return std::max(0,X-3);
                    ++Free;
                    White += V >= 245;
                }
                if (Free < 8 || White*5 < Free*4) break;
            }
            return std::max(0,X-3);
        }

        // 옅은 인쇄 아래의 진한 획을 연결 성분별로 가린다. 주소의 검은
        // 윤곽과 고립된 망점은 대사로 볼 수 없다.
        void selectInk(QImage& Ink, const QImage& RGB, const QRect& Area, const QImage& Shape, int Caption)
        {
            const auto Edge = Expand(Shape,2,2);
            std::vector<QPoint> Group;
            for (int Y = 0; Y < Ink.height(); ++Y)
                for (int X = 0; X < Ink.width(); ++X) {
                    if (Ink.constScanLine(Y)[X] != 255) continue;
                    Group.clear();
                    Group.emplace_back(X,Y);
                    Ink.scanLine(Y)[X] = 2;
                    int Outside = 0, Dark = 0;
                    for (size_t I = 0; I < Group.size(); ++I) {
                        const auto P = Group[I];
                        const int V = qGray(RGB.pixel(Area.topLeft()+P));
                        Outside += !Edge.constScanLine(P.y())[P.x()] && V < 125;
                        Dark += V < 60;
                        for (int J = std::max(0,P.y()-1); J <= std::min(Ink.height()-1,P.y()+1); ++J)
                            for (int K = std::max(0,P.x()-1); K <= std::min(Ink.width()-1,P.x()+1); ++K) {
                                auto& Next = Ink.scanLine(J)[K];
                                if (Next != 255) continue;
                                Next = 2;
                                Group.emplace_back(K,J);
                            }
                    }
                    // 회색 망점은 서로 이어져 주소까지 한 덩어리가 된다.
                    // 그 안에 실제로 짙은 먹이 드물면 원화의 획으로 보지 않는다.
                    const bool Tone = Dark*10 < std::ssize(Group) &&
                        std::ranges::any_of(Group,[&](QPoint P) { return P.y() >= Caption; });
                    for (const auto P : Group) {
                        const bool Text = P.y() >= Caption && Shape.constScanLine(P.y())[P.x()];
                        if (Tone || (Outside < 3 && (Text || Dark < 5 || Group.size() < 10)))
                            Ink.scanLine(P.y())[P.x()] = 0;
                    }
                }
            for (int Y = 0; Y < Ink.height(); ++Y) {
                auto* Row = Ink.scanLine(Y);
                for (int X = 0; X < Ink.width(); ++X) Row[X] = Row[X] == 2 ? 255 : 0;
            }
        }

        struct Film
        {
            QByteArray bytes_;
            const uchar* at(int X, int Y) const
            {
                return reinterpret_cast<const uchar*>(bytes_.constData())+4*(Y*LayerWidth+X);
            }
        };

        // 고른 바탕에서도 밝기가 서서히 변한다. 인쇄 밖의 작은 칸을
        // 모아 바탕의 밝기와 색차를 거리 가중 평균으로 보간한다.
        struct ToneBox
        {
            double n_ = 0, gray_ = 0, square_ = 0, red_ = 0, blue_ = 0;
            int low_ = 255, high_ = 0;

            void add(int R, int G, int B)
            {
                const int V = qGray(R,G,B);
                ++n_;
                gray_ += V;
                square_ += V*V;
                red_ += R-G;
                blue_ += B-G;
                low_ = std::min(low_,V);
                high_ = std::max(high_,V);
            }

            void mix(const ToneBox& A, double Weight)
            {
                n_ += Weight*A.n_;
                gray_ += Weight*A.gray_;
                square_ += Weight*A.square_;
                red_ += Weight*A.red_;
                blue_ += Weight*A.blue_;
                low_ = std::min(low_,A.low_);
                high_ = std::max(high_,A.high_);
            }

            double mean() const { return gray_/n_; }
            double deviation() const { return std::sqrt(std::max(0.,square_/n_-mean()*mean())); }
        };

        void tidy(const QImage& Page, const QImage& RGB, const QRect& Area, const QImage& Back,
                  QImage& Done, const QImage& Hole, bool Mono, QImage& Out)
        {
            // 테두리 바로 옆은 색차가 번져 있다. 숫자를 채우도록 맡긴 자리도 빼 둔다.
            const auto Edge = Expand(Done,2,2);
            constexpr int Step = 5;
            struct Patch { int x_, y_; ToneBox box_; double level_, noise_; };
            std::vector<Patch> Patches;
            for (int V = -std::min(Area.y(),10); V < LayerHeight; V += Step)
                for (int U = 0; U < std::min(RGB.width(),LayerWidth+10); U += Step) {
                    ToneBox Box;
                    for (int Y = V; Y < std::min(V+Step,LayerHeight); ++Y)
                        for (int X = U; X < std::min(U+Step,RGB.width()); ++X) {
                            if (Y >= 0 && X < LayerWidth && (Edge.constScanLine(Y)[X] || Hole.constScanLine(Y)[X])) continue;
                            const auto C = RGB.pixel(X,Area.y()+Y);
                            Box.add(qRed(C),qGreen(C),qBlue(C));
                        }
                    if (Box.n_ >= 8) Patches.push_back({U+Step/2,V+Step/2,Box,Box.mean(),Box.deviation()});
                }

            for (int Y = 0; Y < LayerHeight; ++Y)
                for (int X = 0; X < LayerWidth; ++X) {
                    if (!Edge.constScanLine(Y)[X] || Hole.constScanLine(Y)[X]) continue;
                    ToneBox Inner;
                    for (int V = std::max(0,Y-3); V <= std::min(LayerHeight-1,Y+3); ++V) {
                        const auto* Row = Back.constScanLine(V);
                        for (int U = std::max(0,X-3); U <= std::min(LayerWidth-1,X+3); ++U) {
                            if (Hole.constScanLine(V)[U]) continue;
                            const auto* A = Row+4*U;
                            Inner.add(A[0],A[1],A[2]);
                        }
                    }
                    const auto* Q = Back.constScanLine(Y)+4*X;
                    double Gray = qGray(Q[0],Q[1],Q[2]);
                    const double Spread = Inner.deviation();
                    ToneBox Outer, Flat;
                    // 획을 가로질러 반대편의 종이를 끌어오지 않는다.
                    for (const auto& P : Patches) {
                        const int D = (X-P.x_)*(X-P.x_)+(Y-P.y_)*(Y-P.y_);
                        if (D > 90*90 || std::abs(P.level_-Inner.mean()) > 65) continue;
                        const double W = 100./(D+64);
                        Outer.mix(P.box_,W*W*W);
                        if (P.noise_ <= 3) Flat.mix(P.box_,W*W*W);
                    }
                    double R = Inner.red_/Inner.n_, B = Inner.blue_/Inner.n_;
                    if (Outer.n_ > 0) {
                        // 주소의 가는 획에는 역산 뒤에도 압축 오차가 크다.
                        // 고른 바탕이 안쪽에 비치고 진한 획이 없으면 그 면을 쓴다.
                        const auto Uniform = [&](const ToneBox& A) {
                            return A.deviation() <= 4 && Inner.low_ < A.mean()+8 && Inner.high_ > A.mean()-8 &&
                                   std::max(Inner.high_-A.mean(),A.mean()-Inner.low_) < 165;
                        };
                        if (Flat.n_ > .4*Outer.n_ && Uniform(Flat)) Outer = Flat;
                        const double Noise = Outer.deviation();
                        const bool Plain = Uniform(Outer);
                        const double Trust = Plain ? 1. : std::clamp((27-Noise)/12,0.,1.)*std::clamp((47-Spread)/14,0.,1.);
                        if (Trust > 0 && (Plain || std::abs(Gray-Outer.mean()) < 110)) {
                            const double Ratio = Noise < 1.25 ? 0. : std::min(1.,Noise/std::max(1.,Spread));
                            double Target = Outer.mean()+(Gray-Inner.mean())*Ratio;
                            if (Outer.high_-Outer.low_ < 8)
                                Target = std::clamp(Target,double(Outer.low_),double(Outer.high_));
                            Gray += Trust*(Target-Gray);
                        }
                        // 색차의 해상도가 낮으므로 점별 역산 대신 안팎을 잇는다.
                        const double Weight = .7+.3*Trust;
                        R += Weight*(Outer.red_/Outer.n_-R);
                        B += Weight*(Outer.blue_/Outer.n_-B);
                    }
                    if (Mono) R = B = 0;
                    const double G = Gray-(11*R+5*B)/32;
                    const auto P = Area.topLeft()+QPoint(X,Y);
                    Out.setPixelColor(P,QColor(Byte(G+R),Byte(G),Byte(G+B),Page.pixelColor(P).alpha()));
                    Done.scanLine(Y)[X] = 255;
                }
        }

        // 색 점으로 위치를 잡은 뒤, 주소와 모자의 밝기 변화가 원래 화소 격자에
        // 그대로 맞는지 확인한다. 조금이라도 늘이거나 줄인 판은 역산하지 않는다.
        bool unblend(const QImage& Page, const QImage& RGB, const Spot& At, MarkRepair& Result)
        {
            if (At.logo_->data_ != LogoTable || At.x_ > 0 || At.y_+At.unit_*LogoTable[0].height_ < RGB.height()-16 ||
                RGB.width() < LayerWidth || RGB.height() < LayerHeight) return false;
            static const auto Films = [] {
                std::vector<Film> List;
                for (const auto& Layer : LogoLayers) {
                    auto Bytes = qUncompress(QByteArray::fromBase64(Layer.pixels_));
                    if (Bytes.size() == 4*LayerWidth*LayerHeight) List.push_back({std::move(Bytes)});
                }
                return List;
            }();
            const QRect Area(0,RGB.height()-LayerHeight,LayerWidth,LayerHeight);
            const auto Row = [&](int Y) { return reinterpret_cast<const QRgb*>(RGB.constScanLine(Area.y()+Y)); };
            struct Fit
            {
                double own_ = 0, seen_ = 0, cross_ = 0, error_ = 0;
                void add(int Pattern, int Value)
                {
                    own_ += Pattern*Pattern;
                    seen_ += Value*Value;
                    cross_ += Pattern*Value;
                    error_ += std::min(30,std::abs(Value-Pattern));
                }
                double score() const { return cross_/std::sqrt(1+own_*seen_); }
                double gain() const { return cross_/(1+own_); }
            };
            const Film* Best = nullptr;
            double Error = 1e9, Gain = 0;
            bool Digits = false, Mismatch = false;
            for (const auto& F : Films) {
                Fit Text, Face, Number, Last;
                double Red = 0;
                const auto Tone = [](const uchar* P) { return qGray(P[0],P[1],P[2])-P[3]; };
                for (int Y = 25; Y < 143; ++Y) {
                    const auto* Line = Row(Y);
                    for (int X = 7; X < 111; ++X) {
                        const auto* P = F.at(X,Y);
                        const int D = Tone(P+4)-Tone(P);
                        const int V = qGray(Line[X+1])-qGray(Line[X]);
                        if (Y >= 97 && X < 77) Text.add(D,V);
                        if (Y < 95 && X >= 25 && X < 83) Face.add(D,V);
                        if (Y >= 109 && X >= 77) {
                            Number.add(D,V);
                            // 두 줄의 끝 숫자는 나머지 글자와 독립적으로 확인한다.
                            if ((Y < 127 && X >= 100) || (Y >= 129 && X >= 88 && X < 98)) Last.add(D,V);
                            const auto Tint = [](QRgb C) { return qRed(C)-qGreen(C); };
                            Red += std::abs(Tint(Line[X+1])-Tint(Line[X])-P[4]+P[5]+P[0]-P[1]);
                        }
                    }
                }
                if (Text.score() < .52 || Text.gain() < .61 || Text.gain() > 1.63 ||
                    Face.score() < .18 || Face.gain() < .55 || std::abs(Face.gain()-Text.gain()) > .34) continue;
                const double Cost = Number.error_+.4*Red+.13*Text.error_-4200*Last.score();
                if (Cost >= Error) continue;
                Best = &F;
                Error = Cost;
                Gain = Text.gain();
                // 다시 압축한 진한 인쇄는 주소만 약해 보일 수 있다.
                // 얼굴 농도와 숫자가 모두 맞지 않으면 판 전체를 쓰지 않는다.
                Mismatch = Face.gain() > 1.16 && Gain < 1.35 && Number.score() < .8;
                Digits = Number.score() > (Face.score() > .55 ? .67 : .45) && Number.gain() > .49 && Red < 21000 &&
                         Last.score() >= (Gain > 1.23 ? .79 : .49);
            }
            if (!Best || Mismatch) return false;

            auto Back = RGB.copy(Area).convertToFormat(QImage::Format_RGBA8888);
            if (Back.isNull()) throw std::bad_alloc();
            auto Done = Plane(Area.size()), Hole = Plane(Area.size());
            // 같은 판을 두 농도로 인쇄했다. JPEG로 약해진 고주파를
            // 불투명도로 오인하지 않도록 두 농도 사이를 보간하지 않는다.
            const double Strength = Gain > 1.23 ? 1.5 : 1.;
            int Vivid = 0, Count = 0;
            for (int Y = 0; Y < LayerHeight; ++Y) {
                auto* Line = Back.scanLine(Y);
                for (int X = 0; X < LayerWidth; ++X) {
                    const auto* P = Best->at(X,Y);
                    auto* Q = Line+4*X;
                    if (!Digits && Y >= 108 && Y < 145 && (Y < 128 ? X >= 87 && X < 113 : X >= 78 && X < 99)) {
                        Hole.scanLine(Y)[X] = 255;
                        continue;
                    }
                    if (!P[3]) {
                        Vivid += std::max({Q[0],Q[1],Q[2]})-std::min({Q[0],Q[1],Q[2]}) > 16;
                        ++Count;
                        continue;
                    }
                    Done.scanLine(Y)[X] = 255;
                    const double K = 1-Strength*P[3]/255.;
                    for (int C = 0; C < 3; ++C) Q[C] = Byte((Q[C]-Strength*P[C])/K);
                }
            }
            // 둘레에서 떨어지는 정도가 오히려 커지면 기존 보정에 맡긴다.
            int Before = 0, After = 0, Edges = 0;
            for (int Y = 0; Y < LayerHeight; ++Y) {
                const auto* Line = Row(Y);
                const auto* Use = Done.constScanLine(Y);
                for (int X = 1; X < LayerWidth; ++X) {
                    if (Use[X] == Use[X-1] || Hole.constScanLine(Y)[X] || Hole.constScanLine(Y)[X-1]) continue;
                    Before += std::abs(qGray(Line[X])-qGray(Line[X-1]));
                    After += std::abs(qGray(Back.pixel(X,Y))-qGray(Back.pixel(X-1,Y)));
                    ++Edges;
                }
            }
            if (!Edges || After > Before+Edges*8) return false;

            const bool Mono = Vivid*50 < Count;
            double Scatter = 0;
            if (!Mono) Median(Back,Expand(Done,5,5),&Scatter);
            // 색 표지의 복잡한 무늬에서는 배경의 색차와 JPEG 색 번짐을
            // 나누기 어렵다. 이때는 색 로고의 좁은 채우기를 유지한다.
            if (!Mono && Scatter > 28) return false;
            auto& Out = Result.image_;
            if (Out.isNull()) Out = Page.copy();
            if (Out.isNull()) throw std::bad_alloc();
            tidy(Page,RGB,Area,Back,Done,Hole,Mono,Out);
            Result.painted_.append({Area,Done});
            if (!Digits) Result.holes_.append({Area,Hole});
            Result.items_.append({QStringLiteral("logo:")+QString::fromUtf8(At.logo_->data_->name_),
                                  MarkRepair::State::Restored,Area,1-At.score_});
            return true;
        }

        bool hasRule(const QImage& RGB, const QRect& Area, int Top)
        {
            for (int Y = 0; Y < std::min(Area.height(),Top); ++Y) {
                const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(Y+Area.y()))+Area.x();
                int Black = 0;
                for (int X = 0; X < Area.width(); ++X) Black += qGray(Row[X]) < 130;
                if (Black*2 > Area.width()) return true;
            }
            return false;
        }

        // 본문과 칸 선이 인쇄에 맞닿으면 원 안을 가로지르는 원화도
        // 남겨야 한다. 흰 여백의 점 얼룩 한두 개는 획으로 보지 않는다.
        bool touchesInk(const QImage& RGB, const QRect& Area, const QImage& Shape)
        {
            const auto Inner = Expand(Shape,2,2), Outer = Expand(Shape,9,9);
            int Dark = 0, Gray = 0;
            for (int Y = 0; Y < Area.height(); ++Y) {
                const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(Y+Area.y()))+Area.x();
                for (int X = 0; X < Area.width(); ++X) {
                    if (Inner.constScanLine(Y)[X] || !Outer.constScanLine(Y)[X]) continue;
                    const auto C = Row[X];
                    if (std::max({qRed(C),qGreen(C),qBlue(C)}) < 90) ++Dark;
                    if (qGray(C) < 150) ++Gray;
                }
            }
            return Dark >= 5 && Gray >= 9;
        }

        void cover(const QImage& Page, const QImage& RGB, const Spot& At, MarkRepair& Result)
        {
            const auto& L = *At.logo_;
            const auto Whole = QRectF(At.x_,At.y_,L.data_->width_*At.unit_,L.data_->height_*At.unit_).toAlignedRect();
            // 옆에 글이 붙은 판은 왼쪽 그림만으로도 높은 점수를 받는다.
            // 폭의 절반도 장에 들어오지 않으면 가장자리의 원화를 보호한다.
            if (Whole.intersected(RGB.rect()).width()*2 < Whole.width()) return;
            // 네 변에 모두 닿는 배지는 번짐까지 덮어도 바깥에 종이 색을 잴 자리가 있어야 한다.
            const auto Bounds = Whole.adjusted(-8,-8,8,8).intersected(RGB.rect());
            const int Margin = L.data_->blueNote_ ? 8 : L.data_->radius_ > 0 ? 10 : 0;
            const auto Area = Bounds.adjusted(-Margin,-Margin,Margin,Margin).intersected(RGB.rect());
            if (Area.isEmpty()) return;
            const auto Grid = [&](int X, int Y) { return QPointF((X+.5-At.x_)/At.unit_-.5,(Y+.5-At.y_)/At.unit_-.5); };
            auto Shape = Plane(Area.size());
            for (int Y = 0; Y < Area.height(); ++Y)
                for (int X = 0; X < Area.width(); ++X) {
                    const auto P = Grid(X+Area.x(),Y+Area.y()).toPoint();
                    if (L.hole_.rect().contains(P) && L.hole_.constScanLine(P.y())[P.x()])
                        Shape.scanLine(Y)[X] = 255;
                }
            const auto Stamp = Shape;
            address(RGB,Area,Shape,At);
            const bool Light = lightPaper(RGB,Area,Shape,At);
            const bool Screen = Light && At.rate_ < .48;
            const bool Disc = L.data_->radius_ > 0;
            // 짙은 원을 쓰는 작은 배지는 주소가 원 한가운데서 시작한다.
            const double Caption = L.data_->height_*(L.data_->veil_ > .55 ? .46 : L.data_->distinctPeaks_ ? .62 : .64);
            const int Top = int(std::ceil(At.y_+(Caption+.5)*At.unit_-.5))-Area.y();
            const auto Background = Light || L.data_->distinctPeaks_ ? Ground::Plain : ground(RGB,Area,Stamp,At.rate_ < .7);
            // 인쇄 영역의 바깥 크기가 고정된 토끼와 가로 두 줄 판에만 쓴다.
            const bool InText = (L.data_ == LogoTable || L.data_ == LogoTable+7) && Background == Ground::Plain &&
                ((At.rate_ >= .7 && (Bounds.left() == 0 || Bounds.right()+1 == RGB.width()) &&
                  (L.data_ != LogoTable || !panelLine(RGB,Area,Top)) && touchesInk(RGB,Area,Stamp)) ||
                 (At.rate_ < .7 && Whole.left() > 0 && Whole.right()+1 < RGB.width() && Whole.top() > 0 &&
                  Whole.bottom()+1 < RGB.height() && !panelLine(RGB,Area,Top) && !hasRule(RGB,Area,Top)));
            const bool Fine = InText || Background != Ground::Plain || (Light && !L.data_->distinctPeaks_ && panelLine(RGB,Area,Top));
            if (Fine) Shape = Stamp;
            // 균일한 망점과 색지 위에서는 불투명 획의 색 번짐이 도드라진다.
            const bool Fringe = Disc && At.rate_ >= .7 && (Background == Ground::Color || Background == Ground::Gray);
            const int Edge = std::max(1,qRound((Fringe ? 4.5 : 1.5)*At.unit_));
            auto Hole = Fine ? Expand(Shape,Edge,Edge) : bleed(Shape);
            const auto Covered = Light && !Fine ? Hole : QImage{};
            auto Keep = Fine ? Plane(Area.size()) : originalInk(RGB,Area,Shape,Light,Screen);
            if (Light && !Fine) selectInk(Keep,RGB,Area,Shape,Top);
            const auto Depth = [&](int X, int Y) {
                const auto G = Grid(X+Area.x(),Y+Area.y());
                return L.data_->radius_-std::hypot(G.x()-L.data_->discX_,G.y()-L.data_->discY_);
            };
            // 가장자리에서 선과 원이 만나는 곳은 역계산만 한다. 주변과
            // 밝기가 맞지 않는 원호만 좁게 정리한다.
            const auto Check = Fine ? Hole : Expand(Shape,1,1);
            auto Shade = Disc ? veil(RGB,At,Check,Area.topLeft(),5) : Veil{};
            if (Disc && Shade.amount_ <= 0) Shade = veil(RGB,At,Check,Area.topLeft(),2);
            // 짙은 색지에는 밝기 110 이상의 표본이 없다. 이때는 둘레
            // 표본의 2/3 이상이 같은 농도를 가리킬 때만 역산한다.
            if (Background == Ground::Color && Disc && At.rate_ >= .7 && Shade.amount_ <= 0)
                Shade = veil(RGB,At,Shape,Area.topLeft(),2,70);
            if (!Fine && Disc && Shade.amount_ <= 0) Shade = veil(RGB,At,Shape,Area.topLeft(),2);
            // 잘린 판이나 짙은 배경에서는 종이의 밝기를 재지 못할 수 있다.
            // 둘레의 실제 색 변화가 보통 농도와 맞는 경우에만 보완한다.
            double Base = 0;
            if (!Fine && Disc && Shade.amount_ <= 0) {
                int Black = 0, White = 0;
                for (int Y = 0; Y < Area.height(); Y += 2)
                    for (int X = 0; X < Area.width(); ++X) {
                        const double D = Depth(X,Y);
                        if (std::abs(D*At.unit_) > 1) continue;
                        const auto G = Grid(X+Area.x(),Y+Area.y());
                        const QPoint Step = (QPointF(G.x()-L.data_->discX_,G.y()-L.data_->discY_)*(5./(L.data_->radius_-D))).toPoint();
                        const QPoint A = QPoint(X,Y)+Step, B = QPoint(X,Y)-Step;
                        if (!Shape.rect().contains(A) || !Shape.rect().contains(B) ||
                            Shape.constScanLine(B.y())[B.x()] || Shape.constScanLine(A.y())[A.x()]) continue;
                        const int In = qGray(RGB.pixel(Area.topLeft()+B)), Outer = qGray(RGB.pixel(Area.topLeft()+A));
                        Black += Outer > 70 && std::abs(In-.8*Outer) <= 12;
                        White += Outer < 55 && In >= 80 && In <= 120;
                    }
                if (At.rate_ < .7 && White >= 5) {
                    Shade.amount_ = .5;
                    Base = 200;
                } else if (At.rate_ >= .7 && Black >= 2) Shade.amount_ = .2;
                for (size_t K = 0; K < Shade.edge_.size(); ++K)
                    Shade.edge_[K] = std::clamp(5.5-.5*K,0.,1.);
            }
            auto& Out = Result.image_;
            if (Out.isNull()) Out = Page.copy();
            if (Out.isNull()) throw std::bad_alloc();
            const auto Paint = [&](QPoint P, QColor C) {
                C.setAlpha(Page.pixelColor(P).alpha());
                Out.setPixelColor(P,C);
            };
            // 반투명 원은 검정이 얹힌 정도만큼 되돌린다. 농도를 재지 못했어도
            // 원 전체를 덮지 않는다. 글자와 망점이 비치는 자리일 수 있다.
            for (int Y = 0; Y < Area.height(); ++Y)
                for (int X = 0; X < Area.width(); ++X) {
                    auto& Mask = Hole.scanLine(Y)[X];
                    const bool Protected = Keep.constScanLine(Y)[X] == 255;
                    if (Protected) {
                        const auto G = Grid(Area.x()+X,Area.y()+Y);
                        const bool Wing = L.data_->darkWings_ && G.y() >= L.data_->discY_-1.1*L.data_->radius_ &&
                                          std::abs(G.x()-L.data_->discX_) >= .39*L.data_->radius_;
                        if (Light || !Disc || (G.y() < Caption && !Wing) || !Shape.constScanLine(Y)[X]) Mask = 0;
                    }
                    if (Mask || Shade.amount_ <= 0) continue;
                    const double D = Depth(X,Y);
                    const double Dark = Shade.At(D);
                    const QPoint P = Area.topLeft()+QPoint(X,Y);
                    if (Dark > .004) {
                        const auto C = reinterpret_cast<const QRgb*>(RGB.constScanLine(P.y()))[P.x()];
                        const double K = 1/(1-Dark);
                        const auto Back = [&](int V) { return Byte((V-Base*Dark)*K); };
                        Paint(P,QColor(Back(qRed(C)),Back(qGreen(C)),Back(qBlue(C))));
                    }
                    if (Fine) continue;
                    // 흰 여백 위에서 날개 그림자와 원이 겹치면 그 자리만 한 번 더 어두워진다.
                    if (L.data_->darkWings_ && D*At.unit_ > -12 && D*At.unit_ < 18 && qGray(RGB.pixel(P)) >= 137) {
                        const auto G = Grid(P.x(),P.y());
                        const int Side = G.x() < L.data_->discX_ ? -1 : 1;
                        const QPoint Q = P+QPoint(Side*qRound(12+std::max(0.,D*At.unit_)),0);
                        if (std::abs(G.x()-L.data_->discX_) > .62*L.data_->radius_ &&
                            RGB.rect().contains(Q+QPoint(0,-2)) && RGB.rect().contains(Q+QPoint(0,2)) &&
                            qGray(RGB.pixel(Q)) >= 249 && qGray(RGB.pixel(Q+QPoint(0,-2))) >= 249 && qGray(RGB.pixel(Q+QPoint(0,2))) >= 249) {
                            // 흰 여백에 떨어진 회색 그림자와 본 획에 붙은 회색 번짐을 구분한다.
                            if (Protected) {
                                bool Line = false;
                                for (int V = std::max(0,Y-3); V <= std::min(Y+3,Shape.height()-1); ++V)
                                    for (int U = std::max(0,X-3); U <= std::min(X+3,Shape.width()-1); ++U)
                                        if (!Shape.constScanLine(V)[U] && qGray(RGB.pixel(Area.x()+U,Area.y()+V)) < 125) Line = true;
                                if (Line) continue;
                            }
                            Paint(P,Qt::white);
                            continue;
                        }
                    }
                    const bool Offset = At.score_ < .82 || Base > 0;
                    if (D >= L.data_->radius_ || std::abs(D*At.unit_) > (Offset ? 5 : 3)) continue;
                    // 원호 안팎의 복원된 종이가 같은 색이라면 그 사이에 남은
                    // 얇은 테두리만 채운다. 선이 가로지르는 곳은 보존한다.
                    const auto G = Grid(P.x(),P.y());
                    const QPoint Step = (QPointF(G.x()-L.data_->discX_,G.y()-L.data_->discY_)*((Offset ? 6. : 4.)/(L.data_->radius_-D))).toPoint();
                    if (!RGB.rect().contains(P+Step) || !RGB.rect().contains(P-Step)) continue;
                    const auto Outer = RGB.pixelColor(P+Step), Inner = RGB.pixelColor(P-Step);
                    if (apart(Out.pixelColor(P),Outer) <= 4 || (Protected && qGray(RGB.pixel(P)) < 65 && !Base)) continue;
                    if (std::abs(qGray(Inner.rgb())-Base*Shade.amount_-qGray(Outer.rgb())*(1-Shade.amount_)) <= 35 || (!Protected && At.score_ < .82))
                        Mask = 255;
                }
            // 어두운 글자의 윤곽만 구멍 가운데 남기면 채우기가 그 획을
            // 반복해 그린다. 흰 여백에서는 글자 둘레도 흰색으로 맞춘다.
            {
                auto Strokes = Keep.copy();
                for (int Y = 0; Y < Area.height(); ++Y)
                    for (int X = 0; X < Area.width(); ++X)
                        if (Strokes.constScanLine(Y)[X] != 255) Strokes.scanLine(Y)[X] = 0;
                const auto Border = Expand(Strokes,3,3);
                for (int Y = 0; Y < Area.height(); ++Y)
                    for (int X = 0; X < Area.width(); ++X) {
                        if (!Border.constScanLine(Y)[X] || !Hole.constScanLine(Y)[X]) continue;
                        const QPoint P = Area.topLeft()+QPoint(X,Y);
                        if (Light && qGray(RGB.pixel(P)) < (Screen ? 139 : 147)) continue;
                        if (!Light && !Shape.constScanLine(Y)[X] && qGray(RGB.pixel(P)) < 140) continue;
                        if (!Light) {
                            if (!Disc || Grid(P.x(),P.y()).y() >= Caption || L.data_->darkWings_) continue;
                            int White = 0;
                            for (int V = -5; V <= 5; ++V)
                                for (int U = -5; U <= 5; ++U) {
                                    const QPoint Q = P+QPoint(U,V);
                                    const auto Local = Q-Area.topLeft();
                                    if (Area.contains(Q) && !Shape.constScanLine(Local.y())[Local.x()] && qGray(RGB.pixel(Q)) >= 246) ++White;
                                }
                            if (White < 29) continue;
                        }
                        Paint(P,Qt::white);
                        Hole.scanLine(Y)[X] = 0;
                    }
            }
            // 둘레가 한 색이면 AI 를 부르지 않고 그 색으로 메운다. 로고의 JPEG 잔물결은 봐주고 구멍에 닿는 선은 봐주지 않는다.
            const auto Ring = Expand(Hole,4,4);
            const auto Around = [&](auto&& Use) {
                for (int Y = 0; Y < Area.height(); ++Y)
                    for (int X = 0; X < Area.width(); ++X)
                        if (!Hole.constScanLine(Y)[X] && Ring.constScanLine(Y)[X]) Use(QPoint(X+Area.x(),Y+Area.y()));
            };
            std::array<std::array<int,256>,3> Levels{};
            int Count = 0;
            Around([&](QPoint P) {
                const auto C = Out.pixelColor(P);
                ++Levels[0][C.red()];
                ++Levels[1][C.green()];
                ++Levels[2][C.blue()];
                ++Count;
            });
            std::array<int,3> Mid{};
            for (int C = 0; C < 3; ++C)
                for (int N = 0; Mid[C] < 255 && (N += Levels[C][Mid[C]]) <= Count/2; ++Mid[C]) {}
            QColor Paper(Mid[0],Mid[1],Mid[2]);
            int Close = 0, Near = 0, Ink = 0;
            Around([&](QPoint P) {
                const int Off = apart(Out.pixelColor(P),Paper);
                Close += Off <= 12;
                Near += Off <= 24;
                Ink += Off > 48;
            });
            const Rules Lines(RGB,Area);
            bool Flat = Lines.through_.empty() && Count > 0 && Close*10 >= Count*9 && Near*100 >= Count*99 && Ink == 0;
            if (Flat) {
                // 로고에 닿은 곳은 번져 있으므로 메울 색은 조금 떨어진 종이에서 잰다. 그 종이가 두 색으로 갈리면 AI 에 맡긴다.
                const auto Wide = Expand(Hole,10,10);
                std::array<std::vector<int>,3> Far;
                for (int Y = 0; Y < Area.height(); ++Y)
                    for (int X = 0; X < Area.width(); ++X) {
                        if (!Wide.constScanLine(Y)[X] || Ring.constScanLine(Y)[X] || (Shade.amount_ > 0 && Depth(X,Y) > -6)) continue;
                        const auto C = Out.pixelColor(X+Area.x(),Y+Area.y());
                        if (apart(C,Paper) > 24) continue;
                        Far[0].push_back(C.red());
                        Far[1].push_back(C.green());
                        Far[2].push_back(C.blue());
                    }
                if (Far[0].size() >= 100) {
                    std::array<int,3> Away{};
                    for (int C = 0; C < 3; ++C) {
                        auto& List = Far[C];
                        std::ranges::nth_element(List,List.begin()+List.size()/2);
                        Away[C] = List[List.size()/2];
                        Flat = Flat && std::ranges::count_if(List,[&](int V) { return std::abs(V-Away[C]) <= 8; })*10 >= std::ssize(List)*9;
                    }
                    Paper = QColor(Away[0],Away[1],Away[2]);
                }
            }
            if (Flat) {
                auto Done = Plane(Area.size());
                for (int Y = 0; Y < Area.height(); ++Y)
                    for (int X = 0; X < Area.width(); ++X) {
                        const QPoint P(X+Area.x(),Y+Area.y());
                        // 옅은 로고의 원이 하나 더 겹쳐 있으면 원 안은 종이보다 조금 어둡다.
                        const bool Under = Shade.amount_ > 0 && Depth(X,Y) > -3 && apart(Out.pixelColor(P),Paper) <= 20;
                        if (!Hole.constScanLine(Y)[X] && ((!Ring.constScanLine(Y)[X] && !Under) || apart(Out.pixelColor(P),Paper) > 48)) continue;
                        Paint(P,Paper);
                        Done.scanLine(Y)[X] = 255;
                    }
                Result.painted_.append({Area,Done});
            }
            if (!Flat) {
                // 종이 쪽의 작은 JPEG 얼룩도 메우는 모델이 긴 획으로 이을 수 있다.
                // 이웃한 바탕이 실제 흰색 또는 검은색일 때만 작은 차이를 없앤다.
                if (!Fine) Around([&](QPoint P) {
                    const auto C = Out.pixelColor(P);
                    const int Tone = C.green() > 127 ? 255 : 0;
                    const QColor Plain(Tone,Tone,Tone);
                    const int Gap = apart(C,Plain);
                    if (!Gap || Gap > 15) return;
                    int Same = 0;
                    for (int Y = -4; Y <= 4; Y += 2)
                        for (int X = -4; X <= 4; X += 2) {
                            const QPoint Q = P+QPoint(X,Y);
                            if (RGB.rect().contains(Q) && apart(RGB.pixelColor(Q),Plain) <= 2) ++Same;
                        }
                    if (Same >= 10) Paint(P,Plain);
                });
                // 종이가 비치는 로고 아래의 본문은 명암을 남기고 색 번짐만 없앤다.
                if (Light && Disc) {
                    for (int Y = 0; Y < Area.height(); ++Y)
                        for (int X = 0; X < Area.width(); ++X) {
                            if (!Keep.constScanLine(Y)[X] || !Shape.constScanLine(Y)[X]) continue;
                            const auto P = Area.topLeft()+QPoint(X,Y);
                            const int V = qGray(Out.pixel(P));
                            Paint(P,QColor(V,V,V));
                        }
                }
                if (!Disc && L.data_->distinctPeaks_ && !L.data_->blueNote_ && Paper.green() < 8 && Close*3 > Count*2)
                    Hole = Expand(Shape,6,6);
                if (!Fine && !Light && (Disc || (L.data_->distinctPeaks_ && !L.data_->blueNote_ && Close*4 > Count*3 && Paper.green() > 245))) {
                    const int Pad = Disc ? 10 : 6;
                    auto Wide = Expand(Shape,Pad,Pad);
                    if (Disc) {
                        for (int Y = 0; Y < Area.height(); ++Y)
                            for (int X = 0; X < Area.width(); ++X)
                                if (Depth(X,Y)*At.unit_ >= -Pad) Wide.scanLine(Y)[X] = 255;
                    }
                    const auto Guard = strokeBorder(Out,Area,Shape,Hole,Wide,Keep);
                    // 빨간 번호는 위치가 조금씩 달라진다. 검은 외곽선도 함께 덮는다.
                    auto Number = Plane(Area.size());
                    if (Disc && L.data_->distinctPeaks_) {
                        for (int Y = 0; Y < Area.height(); ++Y)
                            for (int X = 0; X < Area.width(); ++X) {
                                const auto G = Grid(X+Area.x(),Y+Area.y());
                                if (G.x() <= L.data_->discX_+L.data_->radius_*.50 || G.y() >= Caption) continue;
                                const auto C = RGB.pixel(X+Area.x(),Y+Area.y());
                                if (qRed(C)-std::max(qGreen(C),qBlue(C)) > 65) Number.scanLine(Y)[X] = 255;
                            }
                        Number = Expand(Number,6,6);
                    }
                    for (int Y = 0; Y < Area.height(); ++Y) {
                        auto* Row = Hole.scanLine(Y);
                        for (int X = 0; X < Area.width(); ++X) {
                            if (Row[X] || !Wide.constScanLine(Y)[X]) continue;
                            const auto P = Area.topLeft()+QPoint(X,Y);
                            const auto C = Out.pixel(P);
                            const int High = std::max({qRed(C),qGreen(C),qBlue(C)});
                            const int Low = std::min({qRed(C),qGreen(C),qBlue(C)});
                            // 불투명한 주소의 첫 글줄과 겹친 검은 테두리를 획으로 남기지 않는다.
                            if (Disc && L.data_->distinctPeaks_ && Shape.constScanLine(Y)[X] &&
                                Grid(P.x(),P.y()).x() > L.data_->discX_ && Grid(P.x(),P.y()).y() >= Caption-5) {
                                Row[X] = 255;
                                continue;
                            }
                            if (Guard.constScanLine(Y)[X] && High-Low <= 42 && !Number.constScanLine(Y)[X] &&
                                (!Base || std::abs(Depth(X,Y)*At.unit_) > 6)) continue;
                            Row[X] = 255;
                        }
                    }
                    if (Disc) {
                        const int End = L.data_->distinctPeaks_ ? Whole.right()-Area.x() : -1;
                        paperMargins(RGB,Out,Area,Top,End,L.data_->darkWings_,Lines,Wide,Hole,Paint);
                    }
                }
                // 모형에는 획과 그 흰 가장자리까지 가린다. 그 자리는 채운
                // 그림을 쓰지 않아 바탕으로 흰색이 번지는 것을 막는다.
                QImage Saved;
                if (Light && Fine && !InText) {
                    const int Left = whiteMargin(RGB,Area,Hole,true), Right = whiteMargin(RGB,Area,Hole,false);
                    if (std::max(Left,Right) >= 12) {
                        Saved = Plane(Area.size());
                        for (int Y = 0; Y < Area.height(); ++Y)
                            for (int X = 0; X < Area.width(); ++X) {
                                if (Lines.margin_[X] || (X >= Left && X < Area.width()-Right)) continue;
                                if (!Hole.constScanLine(Y)[X]) continue;
                                Paint(Area.topLeft()+QPoint(X,Y),Qt::white);
                                Saved.scanLine(Y)[X] = 255;
                            }
                    }
                } else if (Light && !Fine) {
                    Saved = Plane(Area.size());
                    for (int Y = 0; Y < Area.height(); ++Y) {
                        auto* Row = Hole.scanLine(Y);
                        auto* Skip = Saved.scanLine(Y);
                        for (int X = 0; X < Area.width(); ++X)
                            if (!Row[X] && Covered.constScanLine(Y)[X]) {
                                Row[X] = 255;
                                // 검은 획도 밝은 인쇄를 통과하면 회색으로 바뀐다.
                                // 인쇄의 중간 밝기와 구분되지 않는 점은 남기지 않는다.
                                const auto C = Out.pixel(Area.x()+X,Area.y()+Y);
                                if (!Stamp.constScanLine(Y)[X] || qGray(C) < 125 || qGray(C) >= 249) Skip[X] = 255;
                            }
                    }
                }
                for (int X : Lines.through_) {
                    if (Saved.isNull()) Saved = Plane(Area.size());
                    const auto Ink = RGB.pixelColor(Area.x()+X,Area.top());
                    for (int Y = 0; Y < Area.height(); ++Y) {
                        if (!Hole.constScanLine(Y)[X] && qGray(Out.pixel(Area.x()+X,Area.y()+Y)) < 125) continue;
                        Paint(Area.topLeft()+QPoint(X,Y),Ink);
                        Hole.scanLine(Y)[X] = Saved.scanLine(Y)[X] = 255;
                    }
                }
                // 원판 밖에는 먹과 종이가 함께 보이는데 안쪽은 같은 짙은 회색이면 불투명 인쇄다.
                // 바탕이 비치는 원판은 역산한 값을 그대로 둔다.
                if (Disc && !Fine && At.rate_ >= .7 && Shade.amount_ <= 0) {
                    int Inside = 0, Outside = 0, Dark = 0, Bright = 0;
                    std::array<int,256> Tones{};
                    for (int Y = 0; Y < Top && Y < Area.height(); ++Y)
                        for (int X = 0; X < Area.width(); ++X) {
                            if (Stamp.constScanLine(Y)[X]) continue;
                            const double D = Depth(X,Y)*At.unit_;
                            const int Tone = qGray(RGB.pixel(Area.x()+X,Area.y()+Y));
                            if (D >= 5 && D < 16) { ++Inside; ++Tones[Tone]; }
                            if (D > -7 && D <= -2) {
                                ++Outside;
                                Dark += Tone < 24;
                                Bright += Tone > 160;
                            }
                        }
                    if (Inside >= 100 && Outside >= 60 && Dark*20 >= Outside && Bright*3 >= Outside) {
                        const int Mode = int(std::max_element(Tones.begin(),Tones.end())-Tones.begin());
                        if (Mode >= 16 && Mode < 80 && std::accumulate(Tones.begin()+Mode-7,Tones.begin()+Mode+8,0)*10 >= Inside*9)
                            for (int Y = 0; Y < Area.height(); ++Y)
                                for (int X = 0; X < Area.width(); ++X) {
                                    if (Depth(X,Y)*At.unit_ < -2) continue;
                                    Hole.scanLine(Y)[X] = 255;
                                    if (!Saved.isNull()) Saved.scanLine(Y)[X] = 0;
                                }
                    }
                }
                Result.holes_.append({Area,Hole,Saved});
            }
            const bool Extra = L.data_->blueNote_ && note(RGB,Whole,Result);
            Result.items_.append({QStringLiteral("logo:")+QString::fromUtf8(L.data_->name_),
                                  Flat && !Extra ? MarkRepair::State::Restored : MarkRepair::State::Covered,Bounds,1-At.score_});
        }
    }

    std::optional<QRect> RepairBeneath(QImage& Page, QSize Original, const Mark& M, const QList<MarkHole>& Holes, std::stop_token Stop)
    try {
        if (M.solid_ || M.printed_ || !Valid(M) || Page.isNull() || Page.depth() < 24 || Original.isEmpty()) return {};
        const double X = double(Page.width())/Original.width(), Y = double(Page.height())/Original.height();
        const double S = Scale(Original,M.page_,M.scaling_);
        const QSize Size(qRound(M.pattern_.width()*S*X),qRound(M.pattern_.height()*S*Y));
        if (!Fits(Size,MaxPattern) || Size.width() < 8 || Size.height() < 8) return {};
        const auto Middle = Map(M.center_,Original,M.page_,M.anchor_,M.scaling_);
        const auto Fitted = [&](const QImage& From) { return From.size() == Size ? From : From.scaled(Size,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(From.format()); };
        const auto Pattern = Fitted(M.pattern_), Use = Fitted(M.mask_);
        const auto Home = (QPointF(Middle.x()*X,Middle.y()*Y)-QPointF(Size.width()/2.,Size.height()/2.)).toPoint();
        // 구멍과 그 언저리는 로고의 잉크다.
        const QRect Around = QRect(Home,Size).adjusted(-4,-4,4,4).intersected(Page.rect());
        if (Around.isEmpty()) return {};
        auto Taken = Plane(Around.size());
        for (const auto& Hole : Holes)
            for (int V = 0; V < Hole.mask_.height(); ++V)
                for (int U = 0; U < Hole.mask_.width(); ++U)
                    if (const auto P = Hole.area_.topLeft()+QPoint(U,V)-Around.topLeft(); Hole.mask_.constScanLine(V)[U] && Taken.rect().contains(P)) Taken.scanLine(P.y())[P.x()] = 255;
        const auto Shut = Taken;
        Taken = Expand(Taken,2,2);
        const auto Gray = GrayImage(Page.copy(Around));
        if (Gray.isNull()) return {};
        // 표식이 있다면 옆 화소와 달라졌을 만큼과 실제로 다른 만큼을 견준다.
        struct Fit { double match_ = 0, amount_ = 0; QPoint shift_; };
        Fit Best;
        const auto Ink = [&](int U, int V) {
            const auto* P = Pattern.constScanLine(V)+4*U;
            const double A = Use.constScanLine(V)[U] ? P[3]/255. : 0;
            return std::array{A,A*(299*P[0]+587*P[1]+114*P[2])/1000};
        };
        for (int Down = -2; Down <= 2; ++Down)
            for (int Right = -2; Right <= 2; ++Right) {
                if (Stop.stop_requested()) return {};
                const auto From = Home+QPoint(Right,Down)-Around.topLeft();
                double Up = 0, Own = 0, Seen = 0;
                int Count = 0;
                for (int V = 0; V+1 < Size.height(); ++V)
                    for (int U = 0; U+1 < Size.width(); ++U) {
                        const auto P = From+QPoint(U,V);
                        if (!Taken.rect().contains(P) || Taken.constScanLine(P.y())[P.x()]) continue;
                        const auto A = Ink(U,V);
                        const double Here = Gray.constScanLine(P.y())[P.x()];
                        for (const auto Step : {QPoint(1,0),QPoint(0,1)}) {
                            const auto Q = P+Step;
                            if (!Taken.rect().contains(Q) || Taken.constScanLine(Q.y())[Q.x()]) continue;
                            const auto B = Ink(U+Step.x(),V+Step.y());
                            if (std::max(A[0],B[0]) > HoleAlpha) continue;
                            const double Base = std::clamp((Here-A[1])/(1-A[0]),0.,255.), Change = B[1]-A[1]-(B[0]-A[0])*Base;
                            if (std::abs(Change) < 4) continue;
                            const double Real = std::clamp(double(Gray.constScanLine(Q.y())[Q.x()])-Here,-40.,40.);
                            Up += Change*Real;
                            Own += Change*Change;
                            Seen += Real*Real;
                            ++Count;
                        }
                    }
                if (Count < 60 || Own <= 0 || Seen <= 0) continue;
                if (const double Match = Up/std::sqrt(Own*Seen); Match > Best.match_) Best = {Match,Up/Own,QPoint(Right,Down)};
            }
        // 찍히지 않은 장에서는 .1 을 넘지 않는다.
        if (Best.match_ < .2 || Best.amount_ < .45 || Best.amount_ > 1.6) return {};
        const QRect Area = QRect(Home+Best.shift_,Size).intersected(Page.rect());
        for (int V = Area.top(); V <= Area.bottom(); ++V)
            for (int U = Area.left(); U <= Area.right(); ++U) {
                if (Shut.constScanLine(V-Around.y())[U-Around.x()]) continue;
                const auto P = QPoint(U,V)-Home-Best.shift_;
                const auto* C = Pattern.constScanLine(P.y())+4*P.x();
                const double A = C[3]/255.;
                if (!Use.constScanLine(P.y())[P.x()] || A <= 0 || A > HoleAlpha) continue;
                const auto Old = Page.pixelColor(U,V);
                const auto Back = [&](int Value, int Over) { return Byte((Value-A*Over)/(1-A)); };
                Page.setPixelColor(U,V,QColor(Back(Old.red(),C[0]),Back(Old.green(),C[1]),Back(Old.blue(),C[2]),Old.alpha()));
            }
        return Area;
    } catch (...) { return {}; }

    MarkRepair RepairLogos(const QImage& Page, std::stop_token Stop)
    try {
        MarkRepair Result;
        if (!Fits(Page.size()) || Page.depth() < 24 || std::min(Page.width(),Page.height()) < 200) return Result;
        const auto RGB = Page.convertToFormat(QImage::Format_RGB32);
        if (RGB.isNull()) return Result;
        // 흑백 장은 여기서 끝난다.
        const double Reference = Page.width() > Page.height() ? Page.width()*6./11 : Page.width();
        qint64 Vivid = 0;
        for (int Y = 0; Y < RGB.height(); Y += 4) {
            const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(Y));
            for (int X = 0; X < RGB.width(); X += 4)
                Vivid += std::max({qRed(Row[X]),qGreen(Row[X]),qBlue(Row[X])})-std::min({qRed(Row[X]),qGreen(Row[X]),qBlue(Row[X])}) > 24;
        }
        if (Vivid*16 < Reference*Reference*.0003) return Result;
        const double Shrink = std::min(1.,240/Reference);
        const auto Small = RGB.scaled(std::max(1,qRound(RGB.width()*Shrink)),std::max(1,qRound(RGB.height()*Shrink)),
                                      Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
        if (Small.isNull()) return Result;
        auto Spots = rough(tints(Small),Reference*Shrink,Stop);
        for (auto& At : Spots) {
            if (Stop.stop_requested()) return {};
            // 줄인 화소의 가운데가 원본의 어디인지
            At.x_ = (At.x_+.5)/Shrink-.5;
            At.y_ = (At.y_+.5)/Shrink-.5;
            At.unit_ /= Shrink;
            settle(RGB,At,1.2/Shrink);
        }
        std::ranges::sort(Spots,std::greater{},&Spot::score_);
        std::vector<QRectF> Taken;
        for (const auto& At : Spots) {
            const auto& Data = *At.logo_->data_;
            if (At.score_ < Data.score_ || At.detail_ < Data.detail_ || At.rate_ < .35 || At.rate_ > 1.3) continue;
            const auto& Core = At.logo_->core_;
            const QRectF Face(At.x_+Core.x()*At.unit_,At.y_+Core.y()*At.unit_,Core.width()*At.unit_,Core.height()*At.unit_);
            if (std::ranges::any_of(Taken,[&](const QRectF& Old) { return Old.intersects(Face); })) continue;
            Taken.push_back(Face);
            if (!unblend(Page,RGB,At,Result)) cover(Page,RGB,At,Result);
        }
        return Stop.stop_requested() ? MarkRepair{} : Result;
    } catch (...) { return {}; }
}
