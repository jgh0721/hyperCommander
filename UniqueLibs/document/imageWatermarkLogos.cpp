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

        // 줄인 장에서 로고마다 닮은 자리 몇 곳을 고른다.
        std::vector<Spot> rough(const Tint& Small, double Reference, std::stop_token Stop)
        {
            const int W = Small.width_, H = Small.height_;
            std::vector<double> Sum(size_t(W+1)*(H+1));
            for (int Y = 0; Y < H; ++Y) {
                double Row = 0;
                for (int X = 0; X < W; ++X) {
                    const auto& C = Small.At(X,Y);
                    Row += std::abs(C[0])+std::abs(C[1]);
                    Sum[size_t(Y+1)*(W+1)+X+1] = Sum[size_t(Y)*(W+1)+X+1]+Row;
                }
            }
            const auto Mean = [&](int X, int Y, int DX, int DY) {
                const auto At = [&](int U, int V) { return Sum[size_t(V)*(W+1)+U]; };
                return (At(X+DX,Y+DY)-At(X,Y+DY)-At(X+DX,Y)+At(X,Y))/(double(DX)*DY);
            };
            std::vector<Spot> Result;
            for (const auto& L : logos()) {
                std::vector<Spot> Best;
                for (double S = L.data_->least_; S <= L.data_->most_; S *= 1.08) {
                    const double Unit = L.data_->unit_*Reference*S;
                    const int DX = int(L.core_.width()*Unit), DY = int(L.core_.height()*Unit);
                    if (DX < 6 || DY < 6 || DX >= W || DY >= H) continue;
                    std::array<std::vector<int>,3> Steps;
                    const auto Place = [&](size_t K) {
                        if (!Steps[K].empty()) return;
                        for (const auto& P : L.folds_[K].probes_) {
                            const int X = qRound((P.x_-L.core_.x())*Unit), Y = qRound((P.y_-L.core_.y())*Unit);
                            Steps[K].push_back(X);
                            Steps[K].push_back(Y);
                        }
                    };
                    const auto Score = [&](size_t K, int X, int Y) {
                        Place(K);
                        const int* Step = Steps[K].data();
                        return compare(L.folds_[K],[&](const Probe&) -> std::array<float,2> {
                            const int U = X+Step[0], V = Y+Step[1];
                            Step += 2;
                            // 얼굴 밖의 점은 장을 벗어나거나 이웃 화소에 걸리기 쉽다.
                            return U >= 0 && V >= 0 && U < W && V < H ? Small.At(U,V) : std::array<float,2>{};
                        });
                    };
                    for (int Y = 0; Y+DY <= H; Y += 2) {
                        if (Stop.stop_requested()) return {};
                        // 아주 긴 띠는 로고가 붙는 양 끝만 본다.
                        if (H > 1600 && Y > 800 && Y < H-800) { Y = H-800; continue; }
                        for (int X = 0; X+DX <= W; X += 2) {
                            if (Mean(X,Y,DX,DY) < 9 || Score(0,X,Y).first < .5) continue;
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
        Veil veil(const QImage& RGB, const Spot& At, const QImage& Hole, QPoint Corner, double Reach)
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
                if (In >= 0 && Out >= 110) Shares.push_back({1-double(In)/Out,Angle});
            }
            Veil Result{Reach};
            if (Shares.size() < 16) return Result;
            const auto Middle = [](auto& List) {
                std::ranges::nth_element(List,List.begin()+List.size()/2);
                return List[List.size()/2];
            };
            const double Amount = Middle(Shares).first;
            // 그림의 어두운 곳에 걸친 테두리는 훨씬 짙게 재어진다. 로고가 흔히 쓰는 값을 벗어나면 둘레가 고르게 맞을 때만 원으로 본다.
            if (Amount < .06 || Amount > .55) return Result;
            const auto Agree = [&](const auto& S) { return std::abs(S.first-Amount) < .05; };
            const bool Usual = Amount >= .1 && Amount <= Data.veil_ && Reach >= 5;
            if (std::ranges::count_if(Shares,Agree)*(Usual ? 6 : 3) < 2*std::ssize(Shares)) return Result;
            Result.amount_ = Amount;
            for (size_t K = 0; K < Result.edge_.size(); ++K) {
                std::vector<double> Seen;
                for (const auto& S : Shares) {
                    if (!Agree(S)) continue;
                    const auto P = Point(S.second,Data.radius_+Reach*(K/10.-1)), Far = Point(S.second,Data.radius_+Away);
                    const int G = Gray(qRound(P.x()),qRound(P.y())), Base = Gray(qRound(Far.x()),qRound(Far.y()));
                    if (G >= 0 && Base >= 110) Seen.push_back((1-double(G)/Base)/Amount);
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

        void cover(const QImage& Page, const QImage& RGB, const Spot& At, MarkRepair& Result)
        {
            const auto& L = *At.logo_;
            const auto Whole = QRectF(At.x_,At.y_,L.data_->width_*At.unit_,L.data_->height_*At.unit_).toAlignedRect();
            const auto Area = Whole.adjusted(-8,-8,8,8).intersected(RGB.rect());
            if (Area.isEmpty()) return;
            const auto Grid = [&](int X, int Y) { return QPointF((X+.5-At.x_)/At.unit_-.5,(Y+.5-At.y_)/At.unit_-.5); };
            auto Hole = Plane(Area.size());
            for (int Y = 0; Y < Area.height(); ++Y)
                for (int X = 0; X < Area.width(); ++X) {
                    const auto P = Grid(X+Area.x(),Y+Area.y());
                    const int U = qRound(P.x()), V = qRound(P.y());
                    if (L.hole_.rect().contains(U,V) && L.hole_.constScanLine(V)[U]) Hole.scanLine(Y)[X] = 255;
                }
            // JPEG 의 잔물결까지 덮는다.
            const int Edge = std::max(1,qRound(1.5*At.unit_));
            Hole = Expand(Hole,Edge,Edge);
            auto Shade = L.data_->radius_ > 0 ? veil(RGB,At,Hole,Area.topLeft(),5) : Veil{};
            // 그림이 원을 거의 다 가리면 좁은 틈에서 잰다.
            if (L.data_->radius_ > 0 && Shade.amount_ <= 0) Shade = veil(RGB,At,Hole,Area.topLeft(),2);
            auto& Out = Result.image_;
            if (Out.isNull()) Out = Page.copy();
            if (Out.isNull()) throw std::bad_alloc();
            const auto Paint = [&](QPoint P, QColor C) {
                C.setAlpha(Page.pixelColor(P).alpha());
                Out.setPixelColor(P,C);
            };
            for (int Y = 0; Shade.amount_ > 0 && Y < Area.height(); ++Y)
                for (int X = 0; X < Area.width(); ++X) {
                    if (Hole.constScanLine(Y)[X]) continue;
                    const QPoint P(X+Area.x(),Y+Area.y());
                    const auto G = Grid(P.x(),P.y());
                    const double Dark = Shade.At(L.data_->radius_-std::hypot(G.x()-L.data_->discX_,G.y()-L.data_->discY_));
                    if (Dark <= .004) continue;
                    const auto C = reinterpret_cast<const QRgb*>(RGB.constScanLine(P.y()))[P.x()];
                    const double K = 1/(1-Dark);
                    Paint(P,QColor(Byte(qRed(C)*K),Byte(qGreen(C)*K),Byte(qBlue(C)*K)));
                }
            // 원의 테두리에는 한 화소쯤 금이 남는다. 안팎이 같은 색이면 그 색으로 덮는다.
            const auto Outward = [&](int X, int Y) { return Grid(X+Area.x(),Y+Area.y())-QPointF(L.data_->discX_,L.data_->discY_); };
            const auto Rim = [&](QPointF G) { return Shade.amount_ > 0 && std::abs(std::hypot(G.x(),G.y())-L.data_->radius_) < 3; };
            const auto Restored = Out.copy(Area);
            for (int Y = 0; Shade.amount_ > 0 && Y < Area.height(); ++Y)
                for (int X = 0; X < Area.width(); ++X) {
                    const auto G = Outward(X,Y);
                    if (Hole.constScanLine(Y)[X] || !Rim(G)) continue;
                    std::array<int,3> Low{255,255,255}, High{}, Sum{};
                    std::array<int,2> Sides{};
                    for (const int Step : {-6,-5,-4,4,5,6}) {
                        const auto Q = (QPointF(At.x_,At.y_)+(QPointF(L.data_->discX_,L.data_->discY_)+G*((L.data_->radius_+Step)/std::hypot(G.x(),G.y()))+QPointF(.5,.5))*At.unit_-QPointF(.5,.5)).toPoint()-Area.topLeft();
                        if (!Restored.rect().contains(Q) || Hole.constScanLine(Q.y())[Q.x()]) continue;
                        const auto C = Restored.pixelColor(Q);
                        for (int I = 0; const int V : {C.red(),C.green(),C.blue()}) {
                            Low[I] = std::min(Low[I],V);
                            High[I] = std::max(High[I],V);
                            Sum[I++] += V;
                        }
                        ++Sides[Step > 0];
                    }
                    const int Seen = Sides[0]+Sides[1];
                    if (!Sides[0] || !Sides[1] || std::max({High[0]-Low[0],High[1]-Low[1],High[2]-Low[2]}) > 10) continue;
                    const QColor Paper(Sum[0]/Seen,Sum[1]/Seen,Sum[2]/Seen);
                    if (apart(Restored.pixelColor(X,Y),Paper) <= 48) Paint({X+Area.x(),Y+Area.y()},Paper);
                }
            // 둘레가 한 색이면 AI 를 부르지 않고 그 색으로 메운다. 로고의 JPEG 잔물결은 봐주고 구멍에 닿는 선은 봐주지 않는다.
            const auto Ring = Expand(Hole,4,4);
            const auto Around = [&](auto&& Use) {
                for (int Y = 0; Y < Area.height(); ++Y)
                    for (int X = 0; X < Area.width(); ++X)
                        if (!Hole.constScanLine(Y)[X] && Ring.constScanLine(Y)[X] && !Rim(Outward(X,Y))) Use(QPoint(X+Area.x(),Y+Area.y()));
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
            bool Flat = Count > 0 && Close*10 >= Count*9 && Near*100 >= Count*99 && Ink*300 <= Count;
            const auto Depth = [&](int X, int Y) { const auto G = Outward(X,Y); return L.data_->radius_-std::hypot(G.x(),G.y()); };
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
                        if (!Ring.constScanLine(Y)[X] && !Under) continue;
                        Paint(P,Paper);
                        Done.scanLine(Y)[X] = 255;
                    }
                Result.painted_.append({Area,Done});
            }
            if (!Flat) Result.holes_.append({Area,Hole});
            Result.items_.append({QStringLiteral("logo:")+QString::fromUtf8(L.data_->name_),
                                  Flat ? MarkRepair::State::Restored : MarkRepair::State::Covered,Area,1-At.score_});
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
            cover(Page,RGB,At,Result);
        }
        return Stop.stop_requested() ? MarkRepair{} : Result;
    } catch (...) { return {}; }
}
