#include "stdafx.h"
#include "imageWatermarkKernels.hpp"
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )


namespace hc::document::watermark
{
namespace detail
{
    namespace
    {
        using Color = std::array<float,3>;
        using PlaneData = std::vector<float>;

        float Luma(const Color& V) { return V[0]*.299f+V[1]*.587f+V[2]*.114f; }
        float Difference(const Color& A, const Color& B)
        {
            return std::max({std::abs(A[0]-B[0]),std::abs(A[1]-B[1]),std::abs(A[2]-B[2])});
        }

        struct Bounds
        {
            Color white_{}, second_{}, low_{}, dark_{};
            float initial_ = 0, floor_ = 0;
            int near_ = 0;
            bool fixed_ = false;
            int ink_ = 0;
            float goal_ = 0, pull_ = .02f;
        };

        // 흰 종이에 찍힌 값은 가장 밝은 관측 하나보다 두 번째로 밝은 장과
        // 양자화 잡음 이내로 가까운 장들의 평균이 안정적이다.
        Bounds Observe(const std::array<const uchar*,24>& Rows, int N, int X)
        {
            int Channels[3][24];
            float Light[24]{}, Top = -1, Second = -1;
            for (int I = 0; I < N; ++I) {
                const auto* P = Rows[I]+X*4;
                for (int C = 0; C < 3; ++C) Channels[C][I] = P[C];
                Light[I] = P[0]*.299f+P[1]*.587f+P[2]*.114f;
                if (Light[I] > Top) { Second = Top; Top = Light[I]; }
                else Second = std::max(Second,Light[I]);
            }
            Bounds B;
            for (int I = 0; I < N; ++I) {
                if (Light[I] <= Second-10 || Light[I] >= Second+14) continue;
                ++B.near_;
                for (int C = 0; C < 3; ++C) B.white_[C] += Channels[C][I];
            }
            for (int C = 0; C < 3; ++C) {
                auto* A = Channels[C];
                std::sort(A,A+N);
                const auto At = [&](float Q) {
                    const float T = Q*(N-1);
                    const int I = int(T);
                    return A[I]+(T-I)*(A[I+1]-A[I]);
                };
                B.white_[C] /= B.near_;
                B.second_[C] = At(1-2.2f/N);
                B.low_[C] = At(.5f/N);
                B.dark_[C] = float(A[1]);
            }
            for (int I = 0; I < N; ++I) {
                const auto* P = Rows[I]+X*4;
                B.ink_ += std::max({B.white_[0]-P[0],B.white_[1]-P[1],B.white_[2]-P[2]}) > 30;
            }
            return B;
        }

        // 처음 한 번도 먹이 놓이지 않은 위치는 불투명도를 크게 추정한다.
        // 비슷한 색으로 찍힌 이웃 중 먹이 비친 쪽의 낮은 분위수를 따른다.
        void Initialize(std::vector<Bounds>& Data, QSize Size, QRect Inside, Color Paper, float Ink,
            std::stop_token Stop)
        {
            const int W = Size.width(), H = Size.height();
            PlaneData Raw(W*H);
            std::vector<Color> Guide(W*H), Temp(W*H);
            float K[4], Total = 0;
            for (int I = 0; I <= 3; ++I) {
                K[I] = std::exp(-I*I/(2*.7f*.7f));
                Total += (I ? 2 : 1)*K[I];
            }
            for (auto& V : K) V /= Total;
            for (int Axis = 0; Axis < 2; ++Axis) {
                for (int Y = 0; Y < H; ++Y) {
                    if (Stop.stop_requested()) return;
                    for (int X = 0; X < W; ++X) {
                        const int J = Y*W+X;
                        auto& Dest = Axis ? Guide[J] : Temp[J];
                        for (int I = -3; I <= 3; ++I) {
                            const auto& Src = Axis ? Temp[std::clamp(Y+I,0,H-1)*W+X] :
                                Data[Y*W+std::clamp(X+I,0,W-1)].second_;
                            for (int C = 0; C < 3; ++C) Dest[C] += Src[C]*K[std::abs(I)];
                        }
                        if (Axis) Raw[J] = std::clamp(1-(Luma(Dest)-Luma(Data[J].low_))/(Luma(Paper)-Ink),0.f,1.f);
                    }
                }
            }
            for (int Y = Inside.top(); Y <= Inside.bottom(); ++Y) {
                if (Stop.stop_requested()) return;
                for (int X = Inside.left(); X <= Inside.right(); ++X) {
                    const int J = Y*W+X;
                    auto& B = Data[J];
                    float Values[121];
                    int Count = 0;
                    for (int V = -10; V <= 10; V += 2) {
                        const int Row = std::clamp(Y+V,0,H-1)*W;
                        for (int U = -10; U <= 10; U += 2) {
                            const int I = Row+std::clamp(X+U,0,W-1);
                            if (Difference(Guide[J],Guide[I]) < 9) Values[Count++] = Raw[I];
                        }
                    }
                    const int Index = int(.12*(Count-1));
                    std::nth_element(Values,Values+Index,Values+Count);
                    float A = Values[Index], Transmission = .02f;
                    for (int C = 0; C < 3; ++C) {
                        A = std::max(A,1-Guide[J][C]/Paper[C]);
                        Transmission = std::max(Transmission,(B.white_[C]-B.dark_[C])/(Paper[C]-8));
                    }
                    B.initial_ = std::log(std::max(.03f,1-A));
                    B.floor_ = std::log(std::min(1.f,Transmission));
                }
            }
        }

        // 상자를 가로질러 밖까지 이어지는 칸선은 여러 장의 같은 자리에 있어도
        // 표식이 아니다. 표식으로 덮여 실제로 달라진 화소는 선에서 제외한다.
        QImage Printed(const std::vector<Bounds>& Data, QSize Size, QRect Inside, Color Paper)
        {
            auto Mask = Plane(Size);
            for (const bool Flip : {false,true}) {
                const int First = Flip ? Inside.top() : Inside.left(), Last = Flip ? Inside.bottom() : Inside.right();
                const int Limit = Flip ? Size.height() : Size.width();
                const int Start = Flip ? Inside.left() : Inside.top(), End = Flip ? Inside.right() : Inside.bottom();
                for (int A = Start; A <= End; ++A) {
                    const auto At = [&](int B) { return Flip ? B*Size.width()+A : A*Size.width()+B; };
                    for (const bool Right : {false,true}) {
                        const int Begin = Right ? Last+5 : std::max(0,First-24);
                        const int Stop = Right ? std::min(Last+25,Limit) : First-4;
                        const int N = Stop-Begin;
                        if (N < 6) continue;
                        Color Ref;
                        for (int C = 0; C < 3; ++C) {
                            float Values[20];
                            for (int B = Begin; B < Stop; ++B) Values[B-Begin] = Data[At(B)].white_[C];
                            std::sort(Values,Values+N);
                            Ref[C] = (Values[(N-1)/2]+Values[N/2])*.5f;
                        }
                        if (std::max({Paper[0]-Ref[0],Paper[1]-Ref[1],Paper[2]-Ref[2]}) <= 10) continue;
                        // 띠가 고른 선일 때만 칸선이다. 그림이 섞인 띠의 중앙값은 로고의 평평한 회색과 우연히 같을 수 있다.
                        int Even = 0;
                        for (int B = Begin; B < Stop; ++B) Even += Difference(Ref,Data[At(B)].white_) < 12;
                        if (Even*4 < N*3) continue;
                        int Count = 0;
                        for (int B = First; B <= Last; ++B) Count += Difference(Ref,Data[At(B)].white_) < 12;
                        if (Count*2 <= Last-First+1) continue;
                        for (int B = First; B <= Last; ++B)
                            if (Difference(Ref,Data[At(B)].white_) < 12)
                                Mask.scanLine(Flip ? B : A)[Flip ? A : B] = 255;
                    }
                }
            }
            return Expand(Mask,1,1);
        }

        // 밝은 화소 주변에 먹이 자주 놓이는데도 그 자리만 모든 장에서 희면
        // 종이가 아니라 흰 테두리일 수 있다. 종이에 가까운 곳에서만 횟수를 평균한다.
        void WhiteBorder(std::vector<Bounds>& Data, QSize Size, QRect Inside, Color Paper, std::stop_token Stop)
        {
            const int W = Size.width(), H = Size.height();
            struct Pair { float ink_ = 0, paper_ = 0; };
            std::vector<Pair> Row(W*H);
            // 표준편차 12, 양쪽 네 표준편차까지의 분리형 가우시안이다.
            float K[49], Total = 0;
            for (int I = 0; I <= 48; ++I) {
                K[I] = std::exp(-I*I/288.f);
                Total += K[I]*(I ? 2 : 1);
            }
            for (auto& V : K) V /= Total;
            const auto Fold = [](int I, int N) {
                while (I < 0 || I >= N) I = I < 0 ? -I : 2*N-2-I;
                return I;
            };
            auto Potential = Plane(Size);
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return;
                for (int X = 0; X < W; ++X) {
                    const auto& B = Data[Y*W+X];
                    if (Difference(B.white_,Paper) >= 6) continue;
                    for (int I = -48; I <= 48; ++I) {
                        auto& Out = Row[Y*W+Fold(X+I,W)];
                        Out.ink_ += B.ink_*K[std::abs(I)];
                        Out.paper_ += K[std::abs(I)];
                    }
                }
            }
            for (int Y = Inside.top(); Y <= Inside.bottom(); ++Y) {
                if (Stop.stop_requested()) return;
                auto* Dest = Potential.scanLine(Y);
                for (int X = Inside.left(); X <= Inside.right(); ++X) {
                    const auto& B = Data[Y*W+X];
                    if (B.fixed_ || B.ink_ || Difference(B.white_,Paper) >= 6) continue;
                    Pair Sum;
                    for (int I = -48; I <= 48; ++I) {
                        const auto V = Row[Fold(Y+I,H)*W+X];
                        Sum.ink_ += V.ink_*K[std::abs(I)];
                        Sum.paper_ += V.paper_*K[std::abs(I)];
                    }
                    if (Sum.ink_ > 3*std::max(.05f,Sum.paper_)) Dest[X] = 255;
                }
            }
            // 2×2 열기로 혼자 남은 흰 점을 지운다. 짝수 창의 기준은 오른쪽 아래다.
            auto Cover = Plane(Size);
            for (int Y = 1; Y < H-1; ++Y) {
                const auto *A = Potential.constScanLine(Y-1), *B = Potential.constScanLine(Y);
                for (int X = 1; X < W-1; ++X) {
                    if (!A[X-1] || !A[X] || !B[X-1] || !B[X]) continue;
                    for (int I : {Y,Y+1}) {
                        auto* Out = Cover.scanLine(I);
                        Out[X] = Out[X+1] = 255;
                    }
                }
            }
            for (int Y = Inside.top(); Y <= Inside.bottom(); ++Y) {
                for (int X = Inside.left(); X <= Inside.right(); ++X) {
                    auto& B = Data[Y*W+X];
                    if (B.fixed_) continue;
                    const bool Covered = Cover.constScanLine(Y)[X] != 0;
                    const bool Clear = !Covered && Difference(B.white_,Paper) < 6;
                    if (Clear) B.initial_ = 0;
                    B.goal_ = Covered ? std::log(.03f) : B.initial_;
                    B.pull_ = Clear || Covered ? .3f : .02f;
                    // 먹이 한 번도 비치지 않은 자리에서 밝기의 범위만으로 구한
                    // 불투명도는 1로 치우친다. 종이색으로 설명되는 최솟값에서 시작한다.
                    if (!B.ink_ && Difference(B.white_,Paper) >= 6) {
                        float T = 1;
                        for (int C = 0; C < 3; ++C) T = std::min(T,B.white_[C]/Paper[C]);
                        B.initial_ = B.goal_ = std::log(std::max(.03f,T));
                        B.pull_ = .3f;
                    }
                }
            }
        }

        Color BrightPaper(const std::vector<Bounds>& Data, QSize Size, QRect Inside)
        {
            // 컬러 그림이 대부분인 쪽은 중앙값도 그림색이다. 밝은 쪽 95분위에
            // 가까운 표본이 둘 이상 모인 자리에서 종이색을 잰다.
            std::vector<Color> Samples;
            PlaneData Gray;
            for (int Minimum : {2,1}) {
                Samples.clear();
                Gray.clear();
                for (int Y = 0; Y < Size.height(); ++Y)
                    for (int X = 0; X < Size.width(); ++X) {
                        const auto& P = Data[Y*Size.width()+X];
                        if (Inside.contains(X,Y) || P.near_ < Minimum) continue;
                        Samples.push_back(P.white_);
                        Gray.push_back(Luma(P.white_));
                    }
                if (Samples.size() > 50) break;
            }
            Color Paper{255,255,255};
            if (Gray.empty()) return Paper;
            const double Index = (Gray.size()-1)*.95;
            const size_t I = size_t(Index);
            std::nth_element(Gray.begin(),Gray.begin()+I,Gray.end());
            const float Top = I+1 < Gray.size() ? *std::min_element(Gray.begin()+I+1,Gray.end()) : Gray[I];
            const float Cut = Gray[I]+float(Index-I)*(Top-Gray[I])-6;
            for (int C = 0; C < 3; ++C) {
                Gray.clear();
                for (const auto& P : Samples) if (Luma(P) > Cut) Gray.push_back(P[C]);
                auto Mid = Gray.begin()+Gray.size()/2;
                std::nth_element(Gray.begin(),Mid,Gray.end());
                Paper[C] = std::max(200.f,Gray.size()%2 ? *Mid : (*std::max_element(Gray.begin(),Mid)+*Mid)*.5f);
            }
            return Paper;
        }

        struct Equation { float diagonal_, right_, across_, down_;
            bool fixed_; };

        // 희소 행렬을 만들지 않고 가로·세로 이웃과 대각 원소만 기억한다.
        // 실루엣 밖은 투과율 1이므로 로그가 0인 고정 경계다.
        void Refine(const std::vector<Equation>& E, PlaneData& Solution, QRect Inside, int W, std::stop_token Stop)
        {
            PlaneData R(E.size()), P(E.size()), Q(E.size());
            const auto Visit = [&](auto Action) {
                for (int Y = Inside.top(); Y <= Inside.bottom(); ++Y)
                    for (int J = Y*W+Inside.left(), Last = Y*W+Inside.right(); J <= Last; ++J) if (!E[J].fixed_) Action(J);
            };
            const auto Apply = [&](int J,const PlaneData& V) {
                return E[J].diagonal_*V[J]-E[J-1].across_*V[J-1]-E[J].across_*V[J+1]-
                    E[J-W].down_*V[J-W]-E[J].down_*V[J+W];
            };
            double Norm = 0;
            Visit([&](int J) {
                R[J] = E[J].right_-Apply(J,Solution);
                P[J] = R[J]/E[J].diagonal_;
                Norm += R[J]*P[J];
            });
            // 대각 전처리 켤레기울기법으로 풀되 관측의 정밀도보다 더 반복하지 않는다.
            const double Threshold = Norm*.001;
            for (int Step = 0; Step < 80 && Norm > Threshold; ++Step) {
                if (Stop.stop_requested()) return;
                double Dot = 0;
                Visit([&](int J) {
                    Q[J] = Apply(J,P);
                    Dot += P[J]*Q[J];
                });
                if (Dot < 1e-12) break;
                const float Alpha = float(Norm/Dot);
                double Next = 0;
                Visit([&](int J) {
                    Solution[J] += Alpha*P[J];
                    R[J] -= Alpha*Q[J];
                    Q[J] = R[J]/E[J].diagonal_;
                    Next += R[J]*Q[J];
                });
                const float Beta = float(Next/Norm);
                Visit([&](int J) { P[J] = Q[J]+Beta*P[J]; });
                Norm = Next;
            }
            Visit([&](int J) { Solution[J] = std::clamp(Solution[J],-3.506558f,0.f); });
        }

        struct Dark
        {
            float log_, variance_;
        };

        PlaneData Transmission(const std::vector<QImage>& Stack, const std::vector<Bounds>& Data,
            QRect Inside, std::stop_token Stop)
        {
            const int W = Stack.front().width(), H = Stack.front().height(), N = int(Stack.size());
            PlaneData Log(W*H);
            std::vector<Equation> E(W*H);
            for (int J = 0; J < W*H; ++J) Log[J] = Data[J].fixed_ ? 0 : Data[J].initial_;
            // U-I=(1-A)(종이-J). 로그를 빼면 이웃한 원화의 밝기가 같은 곳에서
            // 투과율의 비만 남는다. 밝기 차가 큰 원화 선은 반복할수록 가중치가 줄어든다.
            // 관측은 1/16단계로 표를 만들어 6회 반복 중에 로그를 다시 계산하지 않는다.
            std::array<Dark,4081> Table;
            for (int I = 0; I <= 4080; ++I) {
                const float D = std::max(.5f,I/16.f);
                Table[I] = {std::log(D),D < 9 ? 10000.f : 16/(D*D)};
            }
            // 전체 표본의 로그 배열 대신 직전 행만 보관한다.
            std::vector<Dark> Above(W*N*3);
            for (int Round = 0; Round < 6; ++Round) {
                for (int J = 0; J < W*H; ++J) {
                    const auto& B = Data[J];
                    const float Low = Log[J] < B.floor_-.03f ? 30.f : 0.f;
                    E[J] = {Low+B.pull_,Low*B.floor_+B.pull_*B.goal_,0,0,B.fixed_};
                }
                for (int Y = Inside.top()-1; Y <= Inside.bottom()+1; ++Y) {
                    if (Stop.stop_requested()) return {};
                    std::array<const uchar*,24> Rows;
                    for (int I = 0; I < N; ++I) Rows[I] = Stack[I].constScanLine(Y);
                    for (int X = Inside.left()-1; X <= Inside.right()+1; ++X) {
                        const int J = Y*W+X;
                        Dark Here[72];
                        for (int I = 0; I < N; ++I) {
                            for (int C = 0; C < 3; ++C) {
                                const float D = Data[J].white_[C]-Rows[I][4*X+C];
                                Here[I*3+C] = Table[std::max(0,int(16*D+.5f))];
                            }
                        }
                        const auto Link = [&](int K, const Dark* Previous, float& Edge) {
                            const float Delta = Log[K]-Log[J];
                            float Sum = 0, Weighted = 0, Best = 0, Second = 0;
                            for (int I = 0; I < N; ++I) {
                                float Mass = 0;
                                for (int C = I*3; C < I*3+3; ++C) {
                                    const float G = Previous[C].log_-Here[C].log_;
                                    const float Error = G-Delta;
                                    const float Weight = 1/(Previous[C].variance_+Here[C].variance_+.0025f+Error*Error);
                                    Mass += Weight;
                                    Weighted += G*Weight;
                                }
                                Sum += Mass;
                                if (Mass > Best) { Second = Best; Best = Mass; }
                                else Second = std::max(Second,Mass);
                            }
                            // 한두 장만 먹이 닿은 곳은 그 장의 선을 표식으로 배우기 쉽다.
                            // 가장 강한 두 장을 제외한 증거의 비율로 양변을 함께 줄인다.
                            const float Trust = std::max(0.f,1-(Best+Second)/std::max(Sum,1e-9f));
                            Sum *= Trust;
                            Weighted *= Trust;
                            const float DifferenceHere = Difference(Data[K].white_,Data[J].white_);
                            Edge = Sum + std::exp(-DifferenceHere*DifferenceHere/50.f)+.02f;
                            E[K].diagonal_ += Edge;
                            E[J].diagonal_ += Edge;
                            E[K].right_ += Weighted;
                            E[J].right_ -= Weighted;
                        };
                        auto* Prev = Above.data()+X*N*3;
                        if (Y >= Inside.top()) Link(J-W,Prev,E[J-W].down_);
                        if (X >= Inside.left()) Link(J-1,Prev-N*3,E[J-1].across_);
                        std::copy_n(Here,N*3,Prev);
                    }
                }
                Refine(E,Log,Inside,W,Stop);
            }
            return Log;
        }

        // 흰 종이에서만 보면 불투명한 회색 글자와 반투명한 검은 글자가 같아 보인다. 한 색으로 찍힌
        // 글자가 어두운 그림 위에서도 제 색이면 불투명한 잉크로 다시 푼다. 반투명으로 풀면 획이 희게 뒤집힌다.
        void SolidInk(Fitted& Result, const std::vector<QImage>& Stack, const std::vector<Bounds>& Data,
            QRect Inside, Color Paper, std::stop_token Stop)
        {
            const int W = Stack.front().width(), H = Stack.front().height();
            std::vector<std::pair<float,int>> Strokes;
            for (int Y = Inside.top(); Y <= Inside.bottom(); ++Y)
                for (int X = Inside.left(); X <= Inside.right(); ++X)
                    if (const float D = Luma(Paper)-Luma(Data[Y*W+X].white_); Result.mask_.constScanLine(Y)[X] && D > 16)
                        Strokes.emplace_back(D,Y*W+X);
            if (Strokes.size() < 60) return;
            const size_t Top = std::max<size_t>(8,Strokes.size()/20);
            std::nth_element(Strokes.begin(),Strokes.begin()+Top,Strokes.end(),std::greater{});
            Color Ink{}, Axis{};
            float Square = 0;
            for (int C = 0; C < 3; ++C) {
                for (size_t I = 0; I < Top; ++I) Ink[C] += Data[Strokes[I].second].white_[C]/Top;
                Axis[C] = Paper[C]-Ink[C];
                Square += Axis[C]*Axis[C];
            }
            if (Square < 60*60) return;
            PlaneData Cover(W*H);
            float Away = 0;
            for (int Y = Inside.top(); Y <= Inside.bottom(); ++Y) {
                for (int X = Inside.left(); X <= Inside.right(); ++X) {
                    const int J = Y*W+X;
                    if (!Result.mask_.constScanLine(Y)[X]) continue;
                    float Dot = 0;
                    for (int C = 0; C < 3; ++C) Dot += (Paper[C]-Data[J].white_[C])*Axis[C];
                    Cover[J] = std::clamp(Dot/Square,0.f,1.f);
                }
            }
            for (const auto& [D,J] : Strokes) {
                Color Line;
                for (int C = 0; C < 3; ++C) Line[C] = Paper[C]-Cover[J]*Axis[C];
                Away += Difference(Line,Data[J].white_);
            }
            if (Away > 12*Strokes.size()) return;
            // 이미 불투명으로 풀린 획은 그대로 둔다. 테두리가 다른 색인 로고를 한 색으로 뭉개지 않는다.
            const auto Clearer = std::count_if(Strokes.begin(),Strokes.end(),[&](const auto& Item) {
                const int J = Item.second;
                return Cover[J] > .9f && Result.pattern_.constScanLine(J/W)[4*(J%W)+3] < HoleAlpha*255;
            });
            if (Clearer < 40 || Clearer*4 < std::ssize(Strokes)) return;
            // 획 사이로 보이는 바탕의 평균과 비교한다. 어두운 바탕에 걸린 획만 두 설명을 가른다.
            constexpr int R = 4;
            double Clear = 0, Opaque = 0;
            int Count = 0, Pages = 0;
            // 가는 선은 바탕의 평균을 어둡게 하지 못한다. 획의 양쪽에 같은 선이 보이면 획 밑으로도 지나간다.
            const auto Through = [&](const QImage& Image, int X, int Y, Color& Back) {
                const auto Side = [&](int Dx, int Dy) -> const uchar* {
                    for (int K = 1; K <= 7; ++K) {
                        const int U = X+K*Dx, V = Y+K*Dy;
                        if (U < 0 || V < 0 || U >= W || V >= H) break;
                        if (Cover[V*W+U] < .04f) return Image.constScanLine(V)+4*U;
                    }
                    return nullptr;
                };
                for (const auto D : {QPoint(1,0),QPoint(0,1),QPoint(1,1),QPoint(1,-1)}) {
                    const auto *A = Side(D.x(),D.y()), *B = Side(-D.x(),-D.y());
                    if (!A || !B) continue;
                    const Color One{float(A[0]),float(A[1]),float(A[2])}, Two{float(B[0]),float(B[1]),float(B[2])};
                    if (std::max(Luma(One),Luma(Two)) > Luma(Paper)-90 || Difference(One,Two) > 40) continue;
                    for (int C = 0; C < 3; ++C) Back[C] = (One[C]+Two[C])/2;
                    return true;
                }
                return false;
            };
            struct Sum { float rgb_[3]{}; int count_ = 0; };
            std::vector<Sum> Total((W+1)*(H+1));
            for (const auto& Image : Stack) {
                if (Stop.stop_requested()) return;
                for (int Y = 0; Y < H; ++Y) {
                    const auto* Row = Image.constScanLine(Y);
                    Sum Line;
                    for (int X = 0; X < W; ++X) {
                        if (Cover[Y*W+X] < .04f) {
                            for (int C = 0; C < 3; ++C) Line.rgb_[C] += Row[4*X+C];
                            ++Line.count_;
                        }
                        auto& Out = Total[(Y+1)*(W+1)+X+1];
                        const auto& Above = Total[Y*(W+1)+X+1];
                        for (int C = 0; C < 3; ++C) Out.rgb_[C] = Above.rgb_[C]+Line.rgb_[C];
                        Out.count_ = Above.count_+Line.count_;
                    }
                }
                int Here = 0;
                for (const auto& [D,J] : Strokes) {
                    if (Cover[J] < .5f) continue;
                    const int X = J%W, Y = J/W;
                    const int A = std::max(0,Y-R)*(W+1), B = std::min(H,Y+R+1)*(W+1), L = std::max(0,X-R), N = std::min(W,X+R+1);
                    const auto Box = [&](auto Value) { return Value(Total[B+N])-Value(Total[A+N])-Value(Total[B+L])+Value(Total[A+L]); };
                    const int Seen = Box([](const Sum& S) { return S.count_; });
                    Color Back = Paper;
                    if (Seen >= 8) for (int C = 0; C < 3; ++C) Back[C] = Box([C](const Sum& S) { return S.rgb_[C]; })/Seen;
                    if (Luma(Back) > Luma(Paper)-90 && !Through(Image,X,Y,Back)) continue;
                    const auto* V = Image.constScanLine(Y)+4*X;
                    const auto* P = Result.pattern_.constScanLine(Y)+4*X;
                    const float T = 1-P[3]/255.f;
                    for (int C = 0; C < 3; ++C) {
                        Clear += std::abs(V[C]-(P[C]*P[3]/255.f+T*Back[C]));
                        Opaque += std::abs(V[C]-(Ink[C]*Cover[J]+(1-Cover[J])*Back[C]));
                    }
                    ++Here;
                }
                Count += Here;
                Pages += Here >= 12;
            }
            if (Count < 60 || Pages < 2 || Opaque > .7*Clear) return;
            for (int Y = Inside.top(); Y <= Inside.bottom(); ++Y) {
                auto* Row = Result.pattern_.scanLine(Y);
                for (int X = Inside.left(); X <= Inside.right(); ++X) {
                    if (!Result.mask_.constScanLine(Y)[X]) continue;
                    for (int C = 0; C < 3; ++C) Row[4*X+C] = Byte(Ink[C]);
                    Row[4*X+3] = Byte(255*Cover[Y*W+X]);
                }
            }
            Result.ink_ = true;
        }
    }

    std::vector<QImage> Ordinary(const std::vector<QImage>& Stack,QRect Inside,std::stop_token Stop)
    {
        if (Stack.size() < 4 || Stack.size() > 24) return {};
        const auto Size = Stack.front().size();
        auto Mask = Plane(Size);
        QImage White(Size,QImage::Format_RGBA8888);
        if (White.isNull()) throw std::bad_alloc();
        for (int Y = Inside.top(); Y <= Inside.bottom(); ++Y)
            std::fill_n(Mask.scanLine(Y)+Inside.left(),Inside.width(),uchar(255));

        // 첫 장과 끝 장의 진한 판이 섞여 있으면 보통 판의 윤곽도 치우친다.
        // 보통 판끼리만 흰 바탕의 색을 다시 구한 다음 원래 장 전체를 재판정한다.
        auto Selected = Stack;
        for (int Pass = 0; Pass < 2; ++Pass) {
            for (int Y = 0; Y < Size.height(); ++Y) {
                if (Stop.stop_requested()) return {};
                auto* Out = White.scanLine(Y);
                std::array<const uchar*,24> Rows{};
                for (int I = 0; I < int(Selected.size()); ++I) Rows[I] = Selected[I].constScanLine(Y);
                for (int X = 0; X < Size.width(); ++X) {
                    const auto B = Observe(Rows,int(Selected.size()),X);
                    for (int C = 0; C < 3; ++C) Out[4*X+C] = Byte(B.white_[C]);
                    Out[4*X+3] = 255;
                }
            }
            const auto Types = Kinds(Stack,White,Mask,Stop);
            if (Stop.stop_requested()) return {};
            Selected.clear();
            for (size_t I = 0; I < Types.size(); ++I)
                if (Types[I] == 1) Selected.push_back(Stack[I]);
            if (Selected.size() < 4) return Stack;
            if (Selected.size() == Stack.size() && Pass == 0) break;
        }
        return Selected;
    }

    Fitted Fit(const std::vector<QImage>& Stack,QRect Inside,std::stop_token Stop)
    {
        if (Stack.size() < 4 || Stack.size() > 24) return {};
        const auto Size = Stack.front().size();
        const int W = Size.width(), H = Size.height(), N = int(Stack.size());
        Inside &= QRect({},Size).adjusted(1,1,-1,-1);
        if (Inside.isEmpty()) return {};
        std::vector<Bounds> Data(W*H);
        std::array<PlaneData,3> Levels;
        std::array<int,256> Histogram{};
        int Outside = 0;
        for (int Y = 0; Y < H; ++Y) {
            if (Stop.stop_requested()) return {};
            std::array<const uchar*,24> Rows;
            for (int I = 0; I < N; ++I) Rows[I] = Stack[I].constScanLine(Y);
            for (int X = 0; X < W; ++X) {
                auto& B = Data[Y*W+X];
                B = Observe(Rows,N,X);
                if (Inside.contains(X,Y)) continue;
                for (int C = 0; C < 3; ++C) Levels[C].push_back(B.second_[C]);
                for (int I = 0; I < N; ++I) {
                    const auto* P = Rows[I]+4*X;
                    ++Histogram[qGray(P[0],P[1],P[2])];
                }
                ++Outside;
            }
        }
        Color Paper{255,255,255};
        for (int C = 0; C < 3; ++C) {
            auto& V = Levels[C];
            if (Outside < 50) break;
            std::nth_element(V.begin(),V.begin()+Outside/2,V.end());
            const float Mid = Outside%2 ? V[Outside/2] :
                (*std::max_element(V.begin(),V.begin()+Outside/2)+V[Outside/2])*.5f;
            Paper[C] = std::max(200.f,Mid);
        }
        int Ink = 0, Sum = 0;
        while (Ink < 40 && (Sum += Histogram[Ink]) < Outside*N*.015) ++Ink;
        const auto InitialPaper = Paper;
        Paper = BrightPaper(Data,Size,Inside);
        const auto Exclude = Printed(Data,Size,Inside,Paper);
        for (int Y = Inside.top(); Y <= Inside.bottom(); ++Y)
            for (int X = Inside.left(); X <= Inside.right(); ++X)
                Data[Y*W+X].fixed_ = Exclude.constScanLine(Y)[X] != 0;
        Initialize(Data,Size,Inside,InitialPaper,float(Ink),Stop);
        WhiteBorder(Data,Size,Inside,Paper,Stop);
        if (Stop.stop_requested()) return {};
        const auto Log = Transmission(Stack,Data,Inside,Stop);
        if (Log.empty() || Stop.stop_requested()) return {};
        Fitted Result{QImage(Size,QImage::Format_RGBA8888),Plane(Size),Plane(Size),Plane(Size)};
        if (Result.pattern_.isNull()) throw std::bad_alloc();
        // 종이와 다른 몸통과 흰 테두리까지만 허용해 멀리 떨어진 칸선을 보호한다.
        auto Different = Plane(Size);
        for (int Y = Inside.top(); Y <= Inside.bottom(); ++Y) {
            auto* Allowed = Result.inside_.scanLine(Y);
            auto* D = Different.scanLine(Y);
            for (int X = Inside.left(); X <= Inside.right(); ++X) {
                const auto& B = Data[Y*W+X];
                if (B.fixed_) continue;
                Allowed[X] = 255;
                if (Difference(B.white_,Paper) > 5) D[X] = 255;
            }
        }
        const auto Rim = Expand(Silhouette(Different,Result.inside_),2,2);
        Result.pattern_.fill(0);
        Result.pattern_.setText(QStringLiteral("paper"),QString::number(qRgb(Byte(Paper[0]),Byte(Paper[1]),Byte(Paper[2]))));
        for (int Y = Inside.top(); Y <= Inside.bottom(); ++Y) {
            if (Stop.stop_requested()) return {};
            auto* Row = Result.pattern_.scanLine(Y);
            auto* Mask = Result.mask_.scanLine(Y);
            auto* Signal = Result.signal_.scanLine(Y);
            for (int X = Inside.left(); X <= Inside.right(); ++X) {
                const int J = Y*W+X;
                const auto& B = Data[J];
                if (!Rim.constScanLine(Y)[X]) Result.inside_.scanLine(Y)[X] = 0;
                if (!Result.inside_.constScanLine(Y)[X]) continue;
                float T = std::exp(Log[J]);
                for (int C = 0; C < 3; ++C) T = std::min(T,B.white_[C]/Paper[C]);
                const float D = Difference(Paper,B.white_);
                const float A = 1-T;
                if (A < .5f/255) continue;
                auto* P = Row+4*X;
                P[3] = Byte(255*A);
                for (int C = 0; C < 3; ++C) P[C] = Byte((B.white_[C]-Paper[C]*T)/A);
                Signal[X] = Byte(std::max(D,255*A-D));
                Mask[X] = 255;
            }
        }
        SolidInk(Result,Stack,Data,Inside,Paper,Stop);
        return Result;
    }
}
}
