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
#include <numbers>
#include <numeric>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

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

    namespace
    {
        // 견본을 한 방향으로 옮겨 놓을 때 화소마다 읽을 견본 화소와 그 무게. 견본 밖은 비어 있다고 본다.
        struct Taps
        {
            struct Item { int from_ = 0, count_ = 0, first_ = 0; };
            std::vector<Item> items_;
            std::vector<float> weights_;
            Taps(int Count, int Limit, double Begin, double Length)
            {
                // 줄일 때는 건너뛰는 화소가 없도록 폭을 넓힌다.
                const double Scale = Length/Limit, Rate = std::min(1.,Scale), Radius = 2/Rate;
                items_.reserve(Count);
                for (int I = 0; I < Count; ++I) {
                    const double Center = (I+.5-Begin)/Scale-.5;
                    Item Next{0,0,int(weights_.size())};
                    double Sum = 0;
                    for (int N = int(std::ceil(Center-Radius)), Last = int(std::floor(Center+Radius)); N <= Last; ++N) {
                        const double X = std::abs(N-Center)*Rate;
                        const double V = X < 1 ? (1.5*X-2.5)*X*X+1 : X < 2 ? ((2.5-.5*X)*X-4)*X+2 : 0;
                        Sum += V;
                        if (N < 0 || N >= Limit) continue;
                        if (!Next.count_++) Next.from_ = N;
                        weights_.push_back(float(V));
                    }
                    for (size_t N = Next.first_; N < weights_.size(); ++N) weights_[N] /= float(Sum);
                    items_.push_back(Next);
                }
            }
        };

        template<size_t N> using Grid = std::vector<std::array<float,N>>;

        // 첫 채널은 불투명도, 나머지는 그만큼 곱한 잉크다. 곱하지 않은 색을 섞으면 투명한 화소의 색이 획의 가장자리로 번진다.
        template<size_t N>
        Grid<N> Warp(const Grid<N>& Source, QSize Size, QRectF Area, QSize Window)
        {
            const int W = Window.width(), H = Window.height();
            const Taps Across(W,Size.width(),Area.left(),Area.width()), Down(H,Size.height(),Area.top(),Area.height());
            Grid<N> Rows(size_t(W)*Size.height()), Out(size_t(W)*H);
            for (int Y = 0; Y < Size.height(); ++Y) {
                const auto* Row = Source.data()+size_t(Y)*Size.width();
                auto* To = Rows.data()+size_t(Y)*W;
                for (int X = 0; X < W; ++X) {
                    const auto& T = Across.items_[X];
                    const auto* K = Across.weights_.data()+T.first_;
                    std::array<float,N> Sum{};
                    for (int I = 0; I < T.count_; ++I)
                        for (size_t C = 0; C < N; ++C) Sum[C] += K[I]*Row[T.from_+I][C];
                    To[X] = Sum;
                }
            }
            for (int Y = 0; Y < H; ++Y) {
                const auto& T = Down.items_[Y];
                float* To = Out[size_t(Y)*W].data();
                for (int I = 0; I < T.count_; ++I) {
                    const float K = Down.weights_[T.first_+I];
                    const float* From = Rows[size_t(T.from_+I)*W].data();
                    for (size_t J = 0; J < N*W; ++J) To[J] += K*From[J];
                }
                for (size_t J = 0; J < N*W; ++J) To[J] = std::max(0.f,To[J]);
                for (int X = 0; X < W; ++X) To[N*X] = std::min(1.f,To[N*X]);
            }
            return Out;
        }

        // 불투명도와 잉크를 같은 무게로 걸러 둘의 짝이 깨지지 않게 한다. Smooth 는 Source 를 한 겹 흐린 것이다.
        template<size_t N>
        Grid<N> Soften(const Grid<N>& Source, QSize Size)
        {
            const int W = Size.width(), H = Size.height();
            Grid<N> Rows(Source.size()), Out(Source.size());
            const auto Mix = [](const auto& A, const auto& B, const auto& C) {
                std::array<float,N> Sum;
                for (size_t I = 0; I < N; ++I) Sum[I] = .25f*A[I]+.5f*B[I]+.25f*C[I];
                return Sum;
            };
            const auto Line = [&](auto* To, const auto* A, const auto* B, const auto* C, int Count) {
                int X = 0;
#if defined(_M_X64) || defined(__SSE2__)
                const auto Half = _mm_set1_ps(.5f), Quarter = _mm_set1_ps(.25f);
                for (; X+int(4/N) <= Count; X += int(4/N)) {
                    const auto L = _mm_mul_ps(Quarter,_mm_loadu_ps(A[X].data()));
                    const auto M = _mm_mul_ps(Half,_mm_loadu_ps(B[X].data()));
                    const auto R = _mm_mul_ps(Quarter,_mm_loadu_ps(C[X].data()));
                    _mm_storeu_ps(To[X].data(),_mm_add_ps(_mm_add_ps(L,M),R));
                }
#endif
                for (; X < Count; ++X) To[X] = Mix(A[X],B[X],C[X]);
            };
            static_assert(N == 2 || N == 4);
            for (int Y = 0; Y < H; ++Y) {
                const auto* Row = Source.data()+size_t(Y)*W;
                auto* To = Rows.data()+size_t(Y)*W;
                if (W == 1) { To[0] = Mix(Row[0],Row[0],Row[0]); continue; }
                To[0] = Mix(Row[0],Row[0],Row[1]);
                Line(To+1,Row,Row+1,Row+2,W-2);
                To[W-1] = Mix(Row[W-2],Row[W-1],Row[W-1]);
            }
            for (int Y = 0; Y < H; ++Y)
                Line(Out.data()+size_t(Y)*W,Rows.data()+size_t(std::max(0,Y-1))*W,Rows.data()+size_t(Y)*W,Rows.data()+size_t(std::min(H-1,Y+1))*W,W);
            return Out;
        }
        template<size_t N>
        void Sharpen(const Grid<N>& Source, const Grid<N>& Smooth, double Sharp, Grid<N>& Out)
        {
            const float S = float(Sharp);
            Out.resize(Source.size());
            for (size_t J = 0; J < Source.size(); ++J) {
                for (size_t I = 0; I < N; ++I) Out[J][I] = std::max(0.f,Source[J][I]+S*(Source[J][I]-Smooth[J][I]));
                Out[J][0] = std::min(1.f,Out[J][0]);
                // 가장자리를 세우다가 흰색보다 밝은 잉크가 되지 않게 한다.
                for (size_t I = 1; I < N; ++I) Out[J][I] = std::min(255*Out[J][0],Out[J][I]);
            }
        }

        // 되살린 화소의 불투명도가 이보다 커지지 않게 한다. 나머지는 어차피 구멍으로 채운다.
        constexpr float Most = .86f;

        // 둘레 R 화소에서 가장 큰 값과 가장 작은 값의 차이
        PlaneData Range(const PlaneData& Source, int W, int H, int R)
        {
            PlaneData Low = Source, High = Source, Out(Source.size());
            // 짧은 반경을 화소마다 다시 훑지 않고 행 전체를 한 칸씩 옮겨 겹친다.
            for (int Y = 0; Y < H; ++Y) {
                const auto* Row = Source.data()+size_t(Y)*W;
                auto *Min = Low.data()+size_t(Y)*W, *Max = High.data()+size_t(Y)*W;
                for (int I = -R; I <= R; ++I) {
                    if (!I) continue;
                    const int End = std::min(W,W-I);
                    for (int X = std::max(0,-I); X < End; ++X) {
                        Min[X] = std::min(Min[X],Row[X+I]);
                        Max[X] = std::max(Max[X],Row[X+I]);
                    }
                }
            }
            PlaneData Top(W), Bottom(W);
            for (int Y = 0; Y < H; ++Y) {
                std::fill(Top.begin(),Top.end(),-1e9f);
                std::fill(Bottom.begin(),Bottom.end(),1e9f);
                for (int I = std::max(0,Y-R); I <= std::min(H-1,Y+R); ++I)
                    for (int X = 0; X < W; ++X) {
                        Top[X] = std::max(Top[X],High[size_t(I)*W+X]);
                        Bottom[X] = std::min(Bottom[X],Low[size_t(I)*W+X]);
                    }
                for (int X = 0; X < W; ++X) Out[size_t(Y)*W+X] = Top[X]-Bottom[X];
            }
            return Out;
        }

        // 둘레 R 화소 안의 가장 큰 값
        PlaneData Highest(const PlaneData& Values, int W, int H, int R)
        {
            PlaneData Temp(Values.size()), Out(Values.size());
            for (int Y = 0; Y < H; ++Y)
                for (int X = 0; X < W; ++X) {
                    const auto Row = Values.begin()+qsizetype(Y)*W;
                    Temp[size_t(Y)*W+X] = *std::max_element(Row+std::max(0,X-R),Row+std::min(W,X+R+1));
                }
            for (int Y = 0; Y < H; ++Y)
                for (int V = std::max(0,Y-R); V <= std::min(H-1,Y+R); ++V)
                    for (int X = 0; X < W; ++X) Out[size_t(Y)*W+X] = std::max(Out[size_t(Y)*W+X],Temp[size_t(V)*W+X]);
            return Out;
        }

        // 화소 사이의 잡음을 조금 눌러 잰 밝기의 기울기(단계/화소)
        Grid<2> Slopes(PlaneData Gray, int W, int H)
        {
            constexpr float K[] = {.0096f,.2054f,.57f,.2054f,.0096f};
            PlaneData Temp(Gray.size());
            for (int Y = 0; Y < H; ++Y)
                for (int X = 0; X < W; ++X) {
                    float Sum = 0;
                    for (int I = -2; I <= 2; ++I) Sum += K[I+2]*Gray[size_t(Y)*W+std::clamp(X+I,0,W-1)];
                    Temp[size_t(Y)*W+X] = Sum;
                }
            for (int Y = 0; Y < H; ++Y)
                for (int X = 0; X < W; ++X) {
                    float Sum = 0;
                    for (int I = -2; I <= 2; ++I) Sum += K[I+2]*Temp[size_t(std::clamp(Y+I,0,H-1))*W+X];
                    Gray[size_t(Y)*W+X] = Sum;
                }
            Grid<2> Out(Gray.size());
            for (int Y = 1; Y+1 < H; ++Y)
                for (int X = 1; X+1 < W; ++X) {
                    const float *P = Gray.data()+size_t(Y)*W+X, *A = P-W, *B = P+W;
                    Out[size_t(Y)*W+X] = {(2*(P[1]-P[-1])+A[1]-A[-1]+B[1]-B[-1])/8,(2*(B[0]-A[0])+B[1]-A[1]+B[-1]-A[-1])/8};
                }
            return Out;
        }

        // 한 칸의 둘레에서 가장 흔한 밝기 둘. 칸 테두리나 색 띠에 걸친 자리에는 바탕이 둘이다.
        struct Tone { float level_ = -1; Color color_{}; };
        struct Ground { std::array<Tone,2> tones_; float dotted_ = -1; bool busy_ = false, plain_ = false; };
    }

    Layer Place(const QImage& Pattern, QRectF Area, QRect Window, double Sharp)
    {
        Layer Result{Window.size(),{}};
        const auto Size = Pattern.size();
        if (Size.isEmpty() || Window.isEmpty() || Area.width() <= 0 || Area.height() <= 0) return Result;
        Grid<4> Source(size_t(Size.width())*Size.height());
        for (int Y = 0; Y < Size.height(); ++Y) {
            const auto* P = Pattern.constScanLine(Y);
            for (int X = 0; X < Size.width(); ++X, P += 4) {
                const float A = P[3]/255.f;
                Source[size_t(Y)*Size.width()+X] = {A,A*P[0],A*P[1],A*P[2]};
            }
        }
        Result.data_ = Warp(Source,Size,Area.translated(-Window.topLeft()),Window.size());
        if (Sharp != 0) {
            const auto Plain = Result.data_;
            Sharpen(Plain,Soften(Plain,Window.size()),Sharp,Result.data_);
        }
        return Result;
    }

    // 학습에서 칸 선으로 비워 둔 열이 이 장에서는 흰 여백일 수 있다.
    // 양쪽 원판의 예상 회색이 빈 열에 그대로 이어지고 위아래로 뻗는 획이 없어야 한다.
    static void PaperGap(QImage& Window, const Layer& Ink, const QImage& Skip)
    {
        const int W = Window.width(), H = Window.height();
        const auto White = [&](int X, int Y) {
            const auto* P = Window.constScanLine(Y)+4*X;
            return std::min({P[0],P[1],P[2]}) >= 238 && !Skip.constScanLine(Y)[X];
        };
        std::vector<int> Runs(W);
        for (int Y = 0; Y < H; ++Y) {
            const auto* Row = Ink.data_.data()+size_t(Y)*W;
            for (int X = 4; X+10 < W; ++X) {
                if (Row[X][0] > .06f || Row[X-1][0] < .3f) { Runs[X] = 0; continue; }
                int End = X;
                while (End-X < 7 && Row[End][0] <= .06f) ++End;
                const auto Matches = [&] {
                    if (End-X < 3 || End-X > 6 || Row[End][0] < .3f) return false;
                    for (int U = X; U < End; ++U) {
                        const auto* P = Window.constScanLine(Y)+4*U;
                        for (int C = 0; C < 3; ++C)
                            for (int Side : {X-1,End})
                                if (std::abs(255*(1-Row[Side][0])+Row[Side][C+1]-P[C]) > 16) return false;
                    }
                    return true;
                };
                if (!Matches()) { Runs[X] = 0; continue; }
                if (++Runs[X] != 8) continue;
                // 한 쪽씩 번지는 JPEG 잡음도 포함하되 그 바깥 세 열은 양쪽 모두 흰 종이여야 한다.
                const auto Clear = [&](int V) {
                    for (int U = X-1; U <= End; ++U) if (!White(U,V)) return false;
                    return true;
                };
                int Top = Y-7, Bottom = Y;
                while (Top > 0 && !Clear(Top-1)) --Top;
                while (Bottom+1 < H && !Clear(Bottom+1)) ++Bottom;
                if (!Top || Bottom+1 == H) continue;
                bool Blank = true;
                for (int V = Top; V <= Bottom && Blank; ++V)
                    for (int U = X-4; U < End+4; ++U) {
                        if (U < X-1 || U > End) Blank &= White(U,V);
                        else if (!Skip.constScanLine(V)[U]) {
                            const auto* P = Window.constScanLine(V)+4*U;
                            Blank &= std::min({P[0],P[1],P[2]}) > 60 &&
                                std::max({P[0],P[1],P[2]})-std::min({P[0],P[1],P[2]}) < 12;
                        }
                    }
                if (!Blank) continue;
                for (int V = Top; V <= Bottom; ++V) {
                    auto* P = Window.scanLine(V);
                    for (int U = X-1; U <= End; ++U)
                        if (!Skip.constScanLine(V)[U]) std::copy_n(P+4*(X-2),3,P+4*U);
                }
            }
        }
    }

    void Seam(QImage& Window, const Layer& Ink, const QImage& Skip, std::stop_token Stop, bool Exact)
    {
        // 견본과 장이 한 화소보다 작게 어긋나면 표식의 바깥 윤곽을 따라 한두 화소 너비의 선이 남는다. 질감이 있는 바탕에는
        // 되돌릴 한 가지 색이 없으므로, 그 선만 바로 바깥의 원화로 메운다.
        constexpr int R = 4, Long = 10, Gap = 2;
        const int W = Window.width(), H = Window.height();
        if (Ink.size_ != Window.size() || Skip.size() != Window.size() || W < 4*R || H < 4*R) return;
        PaperGap(Window,Ink,Skip);
        if (Exact) return;
        const auto Cover = [&](int X, int Y) { return Ink.data_[size_t(Y)*W+X][0]; };
        auto Band = Plane(Window.size());
        for (int Y = 1; Y < H-1; ++Y)
            for (int X = 1; X < W-1; ++X) {
                float Low = 1, High = 0;
                for (int V = Y-1; V <= Y+1; ++V)
                    for (int U = X-1; U <= X+1; ++U) { Low = std::min(Low,Cover(U,V)); High = std::max(High,Cover(U,V)); }
                if (Low < .03f && High-Low > .06f) Band.scanLine(Y)[X] = 255;
            }
        const auto Near = Expand(Band,3,3);
        // 띠가 아닌 둘레의 가운데값에서 벗어난 만큼. 채널 가운데 가장 많이 벗어난 것을 쓴다.
        std::vector<signed char> Side(size_t(W)*H,0);
        std::vector<std::array<float,6>> Off(Side.size(),std::array<float,6>{}); // 채널마다 벗어난 값과 둘레의 흩어짐
        for (int Y = R; Y < H-R; ++Y) {
            if (Stop.stop_requested()) return;
            for (int X = R; X < W-R; ++X) {
                if (!Near.constScanLine(Y)[X] || Skip.constScanLine(Y)[X]) continue;
                std::array<int,(2*R+1)*(2*R+1)> Around[3];
                int Count = 0;
                for (int V = Y-R; V <= Y+R; ++V)
                    for (int U = X-R; U <= X+R; ++U) {
                        if (Band.constScanLine(V)[U] || Skip.constScanLine(V)[U]) continue;
                        const auto* P = Window.constScanLine(V)+4*U;
                        for (int C = 0; C < 3; ++C) Around[C][Count] = P[C];
                        ++Count;
                    }
                if (Count < 20) continue;
                double Most = 0;
                for (auto& Values : Around) {
                    const auto First = Values.begin(), Last = First+Count, Mid = First+Count/2;
                    const int C = int(&Values-Around);
                    std::nth_element(First,Mid,Last);
                    const int Center = *Mid;
                    for (auto I = First; I != Last; ++I) *I = std::abs(*I-Center);
                    std::nth_element(First,Mid,Last);
                    const double D = Window.constScanLine(Y)[4*X+C]-Center;
                    Off[size_t(Y)*W+X][C] = float(D);
                    Off[size_t(Y)*W+X][C+3] = float(*Mid);
                    if (const double Out = D/std::max(12.,3.*(*Mid)); std::abs(Out) > std::abs(Most)) Most = Out;
                }
                Side[size_t(Y)*W+X] = Most > 1 ? 1 : Most < -1 ? -1 : 0;
            }
        }
        // 화소 하나로는 질감에 묻히는 옅은 선도 윤곽을 따라 평균하면 드러난다. 질감은 서로 지워진다.
        for (int Y = 2*R; Y < H-2*R; ++Y)
            for (int X = 2*R; X < W-2*R; ++X) {
                const auto J = size_t(Y)*W+X;
                if (!Band.constScanLine(Y)[X] || Side[J] || Skip.constScanLine(Y)[X]) continue;
                double Gx = 0, Gy = 0;
                for (int V = -2; V <= 2; ++V)
                    for (int U = -2; U <= 2; ++U) { const double A = Cover(X+U,Y+V); Gx += U*A; Gy += V*A; }
                const double Size = std::hypot(Gx,Gy);
                if (Size < .3) continue;
                double Most = 0;
                std::array<double,3> Sum{};
                for (int T = -R; T <= R; ++T) {
                    const auto& V = Off[size_t(Y+int(std::lround(T*Gx/Size)))*W+X-int(std::lround(T*Gy/Size))];
                    for (int C = 0; C < 3; ++C) Sum[C] += V[C];
                }
                for (int C = 0; C < 3; ++C)
                    if (const double Out = Sum[C]/(2*R+1)/std::max(10.,1.4*Off[J][C+3]); std::abs(Out) > std::abs(Most)) Most = Out;
                Side[J] = Most > 1 ? 1 : Most < -1 ? -1 : 0;
            }
        const auto Source = Window.copy();
        // 표식이 덮지 않은 바깥에서 가장 가까운 화소. 없으면 안쪽이라도 띠가 아닌 화소를 쓴다.
        const auto Beside = [&](int J) {
            const int X = J%W, Y = J/W;
            int Best = -1, Least = INT_MAX;
            for (int V = std::max(0,Y-R); V <= std::min(H-1,Y+R); ++V)
                for (int U = std::max(0,X-R); U <= std::min(W-1,X+R); ++U) {
                    if (Band.constScanLine(V)[U] || Skip.constScanLine(V)[U]) continue;
                    const int Away = (U-X)*(U-X)+(V-Y)*(V-Y)+(Cover(U,V) > .01f ? 100 : 0);
                    if (Away < Least) { Least = Away; Best = V*W+U; }
                }
            return Best;
        };
        // 견본이 한 화소 어긋나 생기는 차이는 그 자리에서 불투명도가 바뀌는 폭을 넘지 못한다. 그보다 크게 달라지면 윤곽과 나란한 원화의 경계이다.
        const auto Possible = [&](int J, int To) {
            const int X = J%W, Y = J/W;
            float Low = 1;
            const std::array<float,4>* Top = nullptr;
            for (int V = std::max(0,Y-1); V <= std::min(H-1,Y+1); ++V)
                for (int U = std::max(0,X-1); U <= std::min(W-1,X+1); ++U) {
                    const auto& A = Ink.data_[size_t(V)*W+U];
                    Low = std::min(Low,A[0]);
                    if (!Top || A[0] > (*Top)[0]) Top = &A;
                }
            const float High = (*Top)[0], Swing = 1.5f*(High-Low)/std::max(.15f,1-High);
            const auto *Old = Source.constScanLine(Y)+4*X, *New = Source.constScanLine(To/W)+4*(To%W);
            for (int C = 0; C < 3; ++C) {
                const float Tone = (*Top)[C+1]/std::max(.01f,High);
                if (std::abs(Old[C]-New[C]) > 16+Swing*std::max(std::abs(Tone-Old[C]),std::abs(Tone-New[C]))) return false;
            }
            return true;
        };
        std::vector<uchar> Seen(Side.size(),0);
        std::vector<std::pair<int,int>> Fix;
        for (int First = 0; First < int(Side.size()); ++First) {
            if (Seen[First] || !Side[First] || !Band.constScanLine(First/W)[First%W]) continue;
            if (Stop.stop_requested()) return;
            // 점선처럼 끊긴 것도 한 줄로 본다.
            std::vector<int> Line{First};
            Seen[First] = 1;
            QRect Box;
            int Beyond = 0;
            for (size_t I = 0; I < Line.size(); ++I) {
                const int X = Line[I]%W, Y = Line[I]/W;
                Box |= QRect(X,Y,1,1);
                Beyond += !Band.constScanLine(Y)[X];
                for (int V = std::max(0,Y-Gap); V <= std::min(H-1,Y+Gap); ++V)
                    for (int U = std::max(0,X-Gap); U <= std::min(W-1,X+Gap); ++U) {
                        const int J = V*W+U;
                        // 띠 밖에서는 붙어 있는 화소만 잇는다. 가까운 잔무늬까지 이으면 윤곽이 원화로 보인다.
                        if (Seen[J] || Side[J] != Side[First] || (!Band.constScanLine(V)[U] && std::max(std::abs(U-X),std::abs(V-Y)) > 1)) continue;
                        Seen[J] = 1;
                        Line.push_back(J);
                    }
            }
            const int Length = std::max(Box.width(),Box.height());
            // 짧으면 윤곽을 가로지르는 선이거나 질감이고, 띠 밖으로 이어지면 원화의 선이다.
            if (Length < Long || Beyond*4 > int(Line.size()) || int(Line.size()) > 4*(Box.width()+Box.height())) continue;
            const auto Start = Fix.size();
            int Real = 0;
            for (const int J : Line) {
                if (!Band.constScanLine(J/W)[J%W]) continue;
                const int To = Beside(J);
                if (To < 0) continue;
                if (Possible(J,To)) Fix.emplace_back(J,To);
                else ++Real;
            }
            // 일부만 메우면 원화의 경계가 들쭉날쭉해진다.
            if (Real*5 > int(Fix.size()-Start)) Fix.resize(Start);
        }
        for (const auto& [J,To] : Fix) std::copy_n(Source.constScanLine(To/W)+4*(To%W),3,Window.scanLine(J/W)+4*(J%W));
    }

    void Grain(QImage& Window, const Layer& Ink, const QImage& Skip, std::stop_token Stop)
    {
        // 로고를 빼면 밑에 있던 JPEG 잡음도 1/(1-불투명도) 만큼 커져, 종이결이 있는 장에서는 획 모양이 거칠게 남는다.
        // 바로 둘레의 같은 밝기보다 거친 만큼만 낮춘다. 원화의 선은 잡음보다 훨씬 크게 벗어나므로 건드리지 않는다.
        constexpr int Side = 16, Bands = 17, Reach = 3;
        constexpr float Cap = 60;
        const int W = Window.width(), H = Window.height();
        if (Ink.size_ != Window.size() || Skip.size() != Window.size() || W < 16 || H < 16) return;
        std::array<PlaneData,3> Plates; // 밝기와 두 색차
        for (auto& P : Plates) P.resize(size_t(W)*H);
        auto Strokes = Plane(Window.size());
        for (int Y = 0; Y < H; ++Y) {
            const auto* P = Window.constScanLine(Y);
            for (int X = 0; X < W; ++X, P += 4) {
                const auto J = size_t(Y)*W+X;
                Plates[0][J] = .299f*P[0]+.587f*P[1]+.114f*P[2];
                Plates[1][J] = float(P[0]-P[1]);
                Plates[2][J] = float(P[2]-P[1]);
                if (Ink.data_[J][0] > .01f) Strokes.scanLine(Y)[X] = 255;
            }
        }
        const auto Close = Expand(Strokes,3,3);
        PlaneData Rough(Plates[0].size(),0), Tone(Rough.size(),0);
        for (int Y = 4; Y < H-4; ++Y) {
            if (Stop.stop_requested()) return;
            for (int X = 4; X < W-4; ++X) {
                const auto J = size_t(Y)*W+X;
                const auto Bend = [&](const PlaneData& V) {
                    const auto At = [&](qsizetype N) { return std::abs(2*V[J]-V[J-N]-V[J+N]); };
                    return std::min(Cap,(At(1)+At(W)+At(2)+At(2*qsizetype(W)))/4);
                };
                Rough[J] = std::max(Bend(Plates[0]),.7f*std::max(Bend(Plates[1]),Bend(Plates[2])));
                float Sum = 0;
                for (int V = -4; V <= 4; V += 2) for (int U = -4; U <= 4; U += 2) Sum += Plates[0][size_t(Y+V)*W+X+U];
                Tone[J] = Sum/25;
            }
        }
        // 칸과 밝기 띠마다 획 안과 바깥의 거칠기를 모은다. 띠는 반씩 겹쳐 경계에 걸린 바탕도 온전히 들어간다.
        struct Sum { float inside_ = 0, outside_ = 0; int in_ = 0, out_ = 0; };
        const int Across = (W+Side-1)/Side, Down = (H+Side-1)/Side;
        std::vector<std::array<Sum,Bands>> Cells(size_t(Across)*Down), Near(Cells.size());
        for (int Y = 4; Y < H-4; ++Y)
            for (int X = 4; X < W-4; ++X) {
                const auto J = size_t(Y)*W+X;
                if (Skip.constScanLine(Y)[X]) continue;
                const float A = Ink.data_[J][0];
                const bool In = A > .04f && A < .8f;
                if (!In && Close.constScanLine(Y)[X]) continue;
                const int Band = std::clamp(int(Tone[J])/16,0,15);
                for (const int B : {Band,Band+1}) {
                    auto& C = Cells[size_t(Y/Side)*Across+X/Side][B];
                    (In ? C.inside_ : C.outside_) += Rough[J];
                    ++(In ? C.in_ : C.out_);
                }
            }
        // 획 안은 바로 이웃 칸까지, 견줄 바깥은 세 칸까지 본다.
        std::vector<std::array<float,2*Bands>> Shrink(Cells.size());
        bool Any = false;
        for (int V = 0; V < Down; ++V)
            for (int U = 0; U < Across; ++U)
                for (int B = 0; B < Bands; ++B) {
                    Sum All;
                    for (int Q = std::max(0,V-Reach); Q <= std::min(Down-1,V+Reach); ++Q)
                        for (int P = std::max(0,U-Reach); P <= std::min(Across-1,U+Reach); ++P) {
                            const auto& C = Cells[size_t(Q)*Across+P][B];
                            All.outside_ += C.outside_;
                            All.out_ += C.out_;
                            if (std::abs(P-U) > 1 || std::abs(Q-V) > 1) continue;
                            All.inside_ += C.inside_;
                            All.in_ += C.in_;
                        }
                    auto& S = Shrink[size_t(V)*Across+U];
                    S[2*B] = 1;
                    S[2*B+1] = 0;
                    if (All.in_ < 60 || All.out_ < 200) continue;
                    const float Inside = All.inside_/All.in_, Outside = All.outside_/All.out_;
                    S[2*B+1] = Outside;
                    // 매끈한 종이에는 맞출 결이 없다. 거기 남은 거칠기는 색 선 둘레의 JPEG 잡음이다.
                    if (Outside < 2 || Inside < 1.2f*Outside || Inside-Outside < 2) continue;
                    S[2*B] = std::clamp(Outside/Inside,.3f,1.f);
                    Any = true;
                }
        if (!Any) return;
        const auto Source = Window.copy();
        for (int Y = 4; Y < H-4; ++Y) {
            if (Stop.stop_requested()) { Window = Source; return; }
            auto* Out = Window.scanLine(Y);
            for (int X = 4; X < W-4; ++X) {
                const auto J = size_t(Y)*W+X;
                if (Ink.data_[J][0] <= .02f || Skip.constScanLine(Y)[X]) continue;
                // 이 밝기가 띠의 가운데에 더 가까운 쪽을 쓰고, 칸 사이는 부드럽게 잇는다.
                const int Level = std::clamp(int(Tone[J]),0,255), Band = Level/16+(Level%16 >= 8);
                const float Cx = (X+.5f)/Side-.5f, Cy = (Y+.5f)/Side-.5f;
                const int Left = int(std::floor(Cx)), Top = int(std::floor(Cy));
                float Mass = 0, Keep = 0, Usual = 0;
                for (int V = Top; V <= Top+1; ++V)
                    for (int U = Left; U <= Left+1; ++U) {
                        if (U < 0 || V < 0 || U >= Across || V >= Down) continue;
                        const float Weight = (1-std::abs(Cx-U))*(1-std::abs(Cy-V));
                        const auto& S = Shrink[size_t(V)*Across+U];
                        Mass += Weight;
                        Keep += Weight*S[2*Band];
                        Usual += Weight*S[2*Band+1];
                    }
                if (Mass <= 0 || Keep >= .98f*Mass) continue;
                Keep /= Mass;
                Usual /= Mass;
                // 둘레의 결보다 몇 배 크게 벗어난 화소는 선이나 망점이다. 평균에도 넣지 않아야 선의 색이 번지지 않는다.
                const float Limit = 2.2f*Usual/Keep+6;
                const auto* From = Source.constScanLine(Y)+4*X;
                float Mean[3]{}, Most = 0;
                int Alike = 0;
                for (int V = Y-2; V <= Y+2; ++V) {
                    const auto* P = Source.constScanLine(V)+4*(X-2);
                    for (int U = 0; U < 5; ++U, P += 4) {
                        if (std::max({std::abs(P[0]-From[0]),std::abs(P[1]-From[1]),std::abs(P[2]-From[2])}) > 2*Limit) continue;
                        for (int C = 0; C < 3; ++C) Mean[C] += P[C];
                        ++Alike;
                    }
                }
                if (Alike < 13) continue; // 둘레와 다른 쪽이 더 많으면 선의 화소다.
                for (int C = 0; C < 3; ++C) { Mean[C] /= Alike; Most = std::max(Most,std::abs(From[C]-Mean[C])); }
                if (Most > .5f*Limit) {
                    // 결이 거친 표지에서는 흰 글자도 한계 안에 든다. 잡음은 화소마다 흩어지지만 획은 이웃 화소도 같은 쪽으로 벗어난다.
                    int Along = 0;
                    for (int V = Y-1; V <= Y+1; ++V) {
                        const auto* P = Source.constScanLine(V)+4*(X-1);
                        for (int U = 0; U < 3; ++U, P += 4) {
                            float Same = 0, Own = 0;
                            for (int C = 0; C < 3; ++C) {
                                const float Away = From[C]-Mean[C];
                                Same += (P[C]-Mean[C])*Away;
                                Own += Away*Away;
                            }
                            Along += Same > .7f*Own;
                        }
                    }
                    if (Along >= 3) continue; // 자신을 포함한 수
                }
                const float Part = std::clamp(2-Most/Limit,0.f,1.f), Factor = 1-(1-Keep)*Part;
                for (int C = 0; C < 3; ++C) Out[4*X+C] = Byte(Mean[C]+(From[C]-Mean[C])*Factor);
            }
        }
    }

    Placement Refit(const QImage& Page, const QImage& Pattern, QRectF Area, double Strength, bool Move, std::stop_token Stop)
    {
        constexpr int Reach = 2, Pad = Reach+6;
        const Placement Start{Area,Strength};
        const auto Window = Area.toAlignedRect().adjusted(-Pad,-Pad,Pad,Pad).intersected(Page.rect());
        const int W = Window.width(), H = Window.height();
        if (W < 4*Pad || H < 2*Pad || Pattern.isNull() || !Fits(Window.size(),4*MaxPattern)) return Start;
        const auto Input = Page.copy(Window).convertToFormat(QImage::Format_RGBA8888);
        if (Input.isNull()) throw std::bad_alloc();
        PlaneData Seen(size_t(W)*H), Clean(Seen.size()), Rest(Seen.size());
        for (int Y = 0; Y < H; ++Y) {
            const auto* P = Input.constScanLine(Y);
            for (int X = 0; X < W; ++X, P += 4) Seen[size_t(Y)*W+X] = .299f*P[0]+.587f*P[1]+.114f*P[2];
        }
        const auto Size = Pattern.size();
        Grid<2> Source(size_t(Size.width())*Size.height()), Placed, Plain, Smooth;
        for (int Y = 0; Y < Size.height(); ++Y) {
            const auto* P = Pattern.constScanLine(Y);
            for (int X = 0; X < Size.width(); ++X, P += 4) {
                const float A = P[3]/255.f;
                Source[size_t(Y)*Size.width()+X] = {A,A*(.299f*P[0]+.587f*P[1]+.114f*P[2])};
            }
        }
        QRectF Held;
        double Edge = 0;
        const auto Put = [&](const QRectF& To, double Sharp = 0) {
            const bool Same = To == Held;
            if (Same && Sharp == Edge) return;
            if (!Same) {
                Plain = Warp(Source,Size,To.translated(-Window.topLeft()),Window.size());
                Smooth.clear();
            }
            Held = To;
            Edge = Sharp;
            if (Sharp == 0) { Placed = Plain; return; }
            if (Smooth.empty()) Smooth = Soften(Plain,Window.size());
            Sharpen(Plain,Smooth,Sharp,Placed);
        };
        Put(Area);
        // 짙은 획은 잡음이 커지므로 옅은 획과 가장자리만 본다. 볼 화소는 처음 자리에서 한 번만 정해 자리마다 같은 화소를 견준다.
        auto Soft = Plane(Window.size());
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X)
                if (const float A = Placed[size_t(Y)*W+X][0]; A > .02f && A < .6f) Soft.scanLine(Y)[X] = 255;
        const auto Wide = Expand(Soft,Reach+1,Reach+1);
        std::vector<int> On;
        for (int Y = Reach; Y < H-Reach-1; ++Y)
            for (int X = Reach; X < W-Reach-1; ++X) if (Wide.constScanLine(Y)[X]) On.push_back(Y*W+X);
        if (On.size() < 60) return Start;
        // 큰 로고는 고르게 뽑은 일부면 충분하다.
        if (const size_t Skip = On.size()/40000+1; Skip > 1) {
            size_t Count = 0;
            for (size_t I = 0; I < On.size(); I += Skip) On[Count++] = On[I];
            On.resize(Count);
        }
        // 되살린 그림에 남은 기울기. 원화의 센 선은 어느 자리에서나 같으므로 옅은 기울기만 세고, 되살리며 커진 만큼은 줄여서 센다.
        // 그러지 않으면 원화의 선이 짙기를 끌고 간다.
        const auto Cost = [&](double K, int Dx = 0, int Dy = 0) {
            const float Gain = float(K);
            for (int Y = Reach; Y < H-Reach; ++Y) {
                const auto* From = Placed.data()+qptrdiff(Y-Dy)*W-Dx;
                const auto* In = Seen.data()+size_t(Y)*W;
                auto *Out = Clean.data()+size_t(Y)*W, *Share = Rest.data()+size_t(Y)*W;
                int X = Reach;
#if defined(_M_X64) || defined(__SSE2__)
                const auto Factor = _mm_set1_ps(Gain), Limit = _mm_set1_ps(Most), One = _mm_set1_ps(1), Least = _mm_set1_ps(1e-4f);
                for (; X+4 <= W-Reach; X += 4) {
                    const auto L = _mm_loadu_ps(From[X].data()), R = _mm_loadu_ps(From[X+2].data());
                    const auto A = _mm_shuffle_ps(L,R,_MM_SHUFFLE(2,0,2,0)), Ink = _mm_shuffle_ps(L,R,_MM_SHUFFLE(3,1,3,1));
                    const auto T = _mm_sub_ps(One,_mm_min_ps(_mm_mul_ps(A,Factor),Limit));
                    const auto Part = _mm_min_ps(Factor,_mm_div_ps(Limit,_mm_max_ps(A,Least)));
                    _mm_storeu_ps(Out+X,_mm_div_ps(_mm_sub_ps(_mm_loadu_ps(In+X),_mm_mul_ps(Ink,Part)),T));
                    _mm_storeu_ps(Share+X,T);
                }
#endif
                for (; X < W-Reach; ++X) {
                    const auto [A,Ink] = From[X];
                    Share[X] = 1-std::min(A*Gain,Most);
                    Out[X] = (In[X]-Ink*std::min(Gain,Most/std::max(A,1e-4f)))/Share[X];
                }
            }
            double Sum = 0;
            size_t I = 0;
#if defined(_M_X64) || defined(__SSE2__)
            // 이웃한 네 화소만 묶고 배정밀도 합은 원래 순서로 더한다.
            const auto Squash = [](__m128 V) {
                const auto Q = _mm_mul_ps(V,V);
                return _mm_div_ps(Q,_mm_add_ps(_mm_set1_ps(36),Q));
            };
            for (; I+4 <= On.size(); ) {
                const int J = On[I];
                if (On[I+3] != J+3) {
                    const float A = (Clean[J+1]-Clean[J])*Rest[J], B = (Clean[J+W]-Clean[J])*Rest[J];
                    Sum += A*A/(36+A*A)+B*B/(36+B*B);
                    ++I;
                    continue;
                }
                const auto Here = _mm_loadu_ps(Clean.data()+J), Part = _mm_loadu_ps(Rest.data()+J);
                const auto A = _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(Clean.data()+J+1),Here),Part);
                const auto B = _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(Clean.data()+J+W),Here),Part);
                alignas(16) float Values[4];
                _mm_store_ps(Values,_mm_add_ps(Squash(A),Squash(B)));
                for (float V : Values) Sum += V;
                I += 4;
            }
#endif
            for (; I < On.size(); ++I) {
                const int J = On[I];
                const float A = (Clean[J+1]-Clean[J])*Rest[J], B = (Clean[J+W]-Clean[J])*Rest[J];
                Sum += A*A/(36+A*A)+B*B/(36+B*B);
            }
            return Sum/On.size();
        };
        auto Best = Start;
        Best.plain_ = Cost(0);
        Best.rest_ = Cost(Strength);
        const double Low = std::min(.6,.8*Strength), High = std::max(1.35,1.1*Strength);
        if (Move) {
            for (const double Scale : {1.,.99,1.01}) {
                if (Stop.stop_requested()) return Start;
                const auto Gap = QPointF(Area.width(),Area.height())*(1-Scale)/2;
                const QRectF To(Area.topLeft()+Gap,Area.size()*Scale);
                Put(To);
                for (int Dy = -Reach; Dy <= Reach; ++Dy)
                    for (int Dx = -Reach; Dx <= Reach; ++Dx)
                        if (const double Value = Cost(Strength,Dx,Dy); Value < Best.rest_-1e-6) {
                            Best.rest_ = Value;
                            Best.area_ = To.translated(Dx,Dy);
                        }
            }
        }
        // 앞에서 비교한 자리는 그 사이 최솟값이 작아져도 다시 이길 수 없다.
        std::vector<std::array<double,6>> Tried;
        const auto Try = [&](const QRectF& To, double K, double Sharp) {
            if (Sharp < -.8 || Sharp > 3) return false;
            const std::array Key{To.x(),To.y(),To.width(),To.height(),K,Sharp};
            if (std::find(Tried.begin(),Tried.end(),Key) != Tried.end()) return false;
            Tried.push_back(Key);
            Put(To,Sharp);
            const double Value = Cost(K);
            if (Value >= Best.rest_-1e-6) return false;
            Best.rest_ = Value;
            Best.area_ = To;
            Best.strength_ = K;
            Best.sharp_ = Sharp;
            return true;
        };
        // 또렷함부터 본다. 흐린 견본을 그대로 두고 짙기를 먼저 올리면 거기서 멈춘다.
        if (Move) for (const double Sharp : {.7,1.4}) Try(Best.area_,Best.strength_,Sharp);
        for (double Step = .5; Step > .04; Step /= 2)
            for (bool Moved = true; Moved;) {
                if (Stop.stop_requested()) return Start;
                Moved = false;
                for (const double D : {Step,-Step}) {
                    if (Move) {
                        Moved |= Try(Best.area_.translated(D,0),Best.strength_,Best.sharp_);
                        Moved |= Try(Best.area_.translated(0,D),Best.strength_,Best.sharp_);
                        Moved |= Try(Best.area_.adjusted(-D/2,0,D/2,0),Best.strength_,Best.sharp_);
                        Moved |= Try(Best.area_.adjusted(0,-D/2,0,D/2),Best.strength_,Best.sharp_);
                        Moved |= Try(Best.area_,Best.strength_,Best.sharp_+D);
                    }
                    Moved |= Try(Best.area_,std::clamp(Best.strength_+.12*D,Low,High),Best.sharp_);
                }
            }
        // 내장 견본은 같은 로고라도 책마다 짙기가 크게 다르다. 끝에 닿았으면 더 넓게 본다.
        if (Best.strength_ > High-.05) {
            const auto Spot = Best.area_;
            const double Sharp = Best.sharp_;
            for (double K = High; K < 2*High; K += .1) Try(Spot,K,Sharp);
            for (double Step = .05; Step > .01; Step /= 2)
                while (Try(Spot,Best.strength_+Step,Sharp) || Try(Spot,Best.strength_-Step,Sharp)) {}
        }
        return Best;
    }

    namespace
    {
        // 흰 종이에 찍은 견본의 기울기 가운데 뚜렷한 점들. 장의 기울기도 같은 값에서 잘라 짙은 원화가 점수를 휘두르지 못하게 한다.
        struct Trace
        {
            static constexpr int Edge = 3; // 견본 둘레에 더한 흰 종이
            struct Dot { int x_, y_; float gx_, gy_; };
            std::vector<Dot> dots_;
            QSize size_;
            float limit_ = 0;
            double power_ = 0;
        };
        Trace Draw(const QImage& Pattern, QSizeF Size, size_t Most)
        {
            constexpr int Edge = Trace::Edge;
            const QSize Whole(int(std::lround(Size.width()))+2*Edge,int(std::lround(Size.height()))+2*Edge);
            Trace Out;
            if (Whole.width() < 24 || Whole.height() < 24) return Out;
            const auto Ink = Place(Pattern,QRectF(QPointF(Edge,Edge),Size),QRect({},Whole));
            PlaneData Gray(Ink.data_.size());
            for (size_t J = 0; J < Gray.size(); ++J) {
                const auto& [A,R,G,B] = Ink.data_[J];
                Gray[J] = 255*(1-A)+.299f*R+.587f*G+.114f*B;
            }
            const auto S = Slopes(std::move(Gray),Whole.width(),Whole.height());
            std::vector<float> Long(S.size());
            std::transform(S.begin(),S.end(),Long.begin(),[](const auto& V) { return std::hypot(V[0],V[1]); });
            auto Order = Long;
            std::nth_element(Order.begin(),Order.begin()+Order.size()*985/1000,Order.end());
            Out.limit_ = std::max(3.f,Order[Order.size()*985/1000]);
            const auto Weakest = Order.size()-std::min(Order.size()-1,Most);
            std::nth_element(Order.begin(),Order.begin()+Weakest,Order.end());
            const float Least = std::max(.18f*Out.limit_,Order[Weakest]);
            Out.size_ = Whole;
            for (int Y = 0; Y < Whole.height(); ++Y)
                for (int X = 0; X < Whole.width(); ++X) {
                    const auto J = size_t(Y)*Whole.width()+X;
                    if (Long[J] <= Least) continue;
                    const float Gx = std::clamp(S[J][0],-Out.limit_,Out.limit_), Gy = std::clamp(S[J][1],-Out.limit_,Out.limit_);
                    Out.dots_.push_back({X,Y,Gx,Gy});
                    Out.power_ += Gx*Gx+Gy*Gy;
                }
            return Out;
        }
        // 기울기 판 하나. 장 밖으로 조금 나간 자리도 보도록 둘레에 여백을 둔다.
        struct Field
        {
            static constexpr int Pad = 16;
            int width_, height_;
            PlaneData x_, y_, power_;
            Field(const Grid<2>& S, int W, int H, float Limit)
                : width_(W+2*Pad), height_(H+2*Pad), x_(size_t(width_)*height_,0.f), y_(x_), power_(x_)
            {
                for (int Y = 0; Y < H; ++Y)
                    for (int X = 0; X < W; ++X) {
                        const auto J = size_t(Y+Pad)*width_+X+Pad;
                        const auto& V = S[size_t(Y)*W+X];
                        x_[J] = std::clamp(V[0],-Limit,Limit);
                        y_[J] = std::clamp(V[1],-Limit,Limit);
                        power_[J] = x_[J]*x_[J]+y_[J]*y_[J];
                    }
            }
        };
        double Alike(double Sum, double Power, double Full) { return Sum/std::sqrt(std::max(Power,.12*Full)*Full+1e-6); }
    }

    bool Settled(const Placement& Fit, QRectF Area)
    {
        const auto Moved = Fit.area_.center()-Area.center();
        return Fit.rest_ >= 0 && Fit.rest_ < .97*Fit.plain_ && Fit.strength_ > .75 && Fit.strength_ < 1.3 &&
            std::abs(Fit.area_.width()/Area.width()-1) < .05 && std::abs(Fit.area_.height()/Area.height()-1) < .05 &&
            std::hypot(Moved.x(),Moved.y()) < 5;
    }

    QList<Likeness> Seek(const QImage& Page, const QImage& Pattern, QSizeF Size, std::optional<QPointF> Home, double Least, std::stop_token Stop)
    {
        constexpr int Coarse = 360, Pad = Field::Pad;
        const int W = Page.width(), H = Page.height();
        // 작은 로고는 획이 몇 개뿐이라 장 전체에서는 닮은 그림이 너무 많다.
        const double Small1 = Home ? 40 : 64;
        if (W < 120 || H < 120 || Size.width() < Small1 || Size.height() < Small1 || Size.width() > W || Size.height() > H) return {};
        const auto Gray = Page.convertToFormat(QImage::Format_Grayscale8);
        const double F = std::min(1.,double(Coarse)/W);
        const QSize Small(std::max(8,int(std::lround(W*F))),std::max(8,int(std::lround(H*F))));
        const auto Slope = [](const QImage& G) {
            PlaneData V(size_t(G.width())*G.height());
            for (int Y = 0; Y < G.height(); ++Y) std::copy_n(G.constScanLine(Y),G.width(),V.begin()+qsizetype(Y)*G.width());
            return Slopes(std::move(V),G.width(),G.height());
        };
        const double Fx = double(Small.width())/W, Fy = double(Small.height())/H;
        std::vector<QPoint> Spots;
        if (Home) Spots.push_back((*Home-QPointF(Trace::Edge,Trace::Edge)).toPoint());
        else {
            // 작은 그림에서는 뚜렷한 점 몇백 개만 견주어도 자리를 고를 수 있다.
            const auto Rough = Draw(Pattern,{Size.width()*Fx,Size.height()*Fy},420);
            if (Rough.dots_.size() < 60) return {};
            const auto Thin = Gray.scaled(Small,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
            const Field G(Slope(Thin),Small.width(),Small.height(),Rough.limit_);
            const int Wide = G.width_-Rough.size_.width(), Tall = G.height_-Rough.size_.height();
            if (Wide <= 0 || Tall <= 0) return {};
            std::vector<float> Sum(Wide), Power(Wide);
            PlaneData Score(size_t(Wide)*Tall);
            for (int Y = 0; Y < Tall; ++Y) {
                if (Stop.stop_requested()) return {};
                std::fill(Sum.begin(),Sum.end(),0.f);
                std::fill(Power.begin(),Power.end(),0.f);
                for (const auto& D : Rough.dots_) {
                    const auto J = size_t(Y+D.y_)*G.width_+D.x_;
                    const float *A = G.x_.data()+J, *B = G.y_.data()+J, *P = G.power_.data()+J;
                    for (int X = 0; X < Wide; ++X) {
                        Sum[X] += A[X]*D.gx_+B[X]*D.gy_;
                        Power[X] += P[X];
                    }
                }
                for (int X = 0; X < Wide; ++X) Score[size_t(Y)*Wide+X] = float(Alike(Sum[X],Power[X],Rough.power_));
            }
            for (int I = 0; I < 4; ++I) {
                const auto Top = std::max_element(Score.begin(),Score.end());
                if (*Top < .55*Least) break;
                const int At = int(Top-Score.begin()), X = At%Wide, Y = At/Wide;
                Spots.push_back({int(std::lround((X-Pad+Trace::Edge)/Fx))-Trace::Edge,int(std::lround((Y-Pad+Trace::Edge)/Fy))-Trace::Edge});
                for (int V = std::max(0,Y-6); V <= std::min(Tall-1,Y+6); ++V)
                    std::fill(Score.begin()+qsizetype(V)*Wide+std::max(0,X-6),Score.begin()+qsizetype(V)*Wide+std::min(Wide,X+7),-1.f);
            }
        }
        if (Spots.empty()) return {};
        const auto Fine = Draw(Pattern,Size,4000);
        QList<Likeness> Out;
        const int Reach = Home ? 5 : int(3/F)+2;
        for (const auto Mid : Spots) {
            if (Stop.stop_requested()) return {};
            const auto Part = QRect(Mid,Fine.size_).adjusted(-Reach-4,-Reach-4,Reach+4,Reach+4).intersected(Gray.rect());
            if (Part.width() < 40 || Part.height() < 40) continue;
            const Field G(Slope(Gray.copy(Part)),Part.width(),Part.height(),Fine.limit_);
            Likeness Best{{},0};
            for (int Dy = -Reach; Dy <= Reach; ++Dy)
                for (int Dx = -Reach; Dx <= Reach; ++Dx) {
                    double Sum = 0, Power = 0;
                    for (const auto& D : Fine.dots_) {
                        const int X = Mid.x()+Dx+D.x_-Part.x()+Pad, Y = Mid.y()+Dy+D.y_-Part.y()+Pad;
                        if (X < 0 || Y < 0 || X >= G.width_ || Y >= G.height_) continue;
                        const auto J = size_t(Y)*G.width_+X;
                        Sum += G.x_[J]*D.gx_+G.y_[J]*D.gy_;
                        Power += G.power_[J];
                    }
                    if (const double Value = Alike(Sum,Power,Fine.power_); Value > Best.score_) Best = {QPointF(Mid.x()+Dx+Trace::Edge,Mid.y()+Dy+Trace::Edge),Value};
                }
            if (Best.score_ >= Least) Out.append(Best);
        }
        std::sort(Out.begin(),Out.end(),[](const auto& A, const auto& B) { return A.score_ > B.score_; });
        return Out;
    }

    QImage Threads(const QImage& Window, const Layer& Ink, const QImage& Skip, std::stop_token Stop, bool Loose)
    {
        // 양옆은 Side 화소 떨어진 곳에서 본다. Reach 안에서 믿을 만한 화소 Need 개가 곧게 이어져야 선으로 친다. 뚜렷한 선(Strong)은
        // 글자 사이로 토막토막 보여도 한 줄로 늘어서면 선이다.
        constexpr int Side = 3, Reach = 40, Need = 17, Few = 8, Turns = 16, Gap = 7, Recent = 12;
        constexpr float Strong = 40, Plainly = 9, Plain = 60;
        constexpr float None = -1e9f;
        const int W = Window.width(), H = Window.height();
        auto Out = Plane(Window.size());
        if (Ink.size_ != Window.size() || Skip.size() != Window.size() || std::min(W,H) < 2*Need) return Out;
        PlaneData Gray(size_t(W)*H), Cover(Gray.size()), Tone(Gray.size());
        for (int Y = 0; Y < H; ++Y) {
            const auto *P = Window.constScanLine(Y), *Hidden = Skip.constScanLine(Y);
            for (int X = 0; X < W; ++X, P += 4) {
                const auto J = size_t(Y)*W+X;
                const auto& [A,R,G,B] = Ink.data_[J];
                Gray[J] = Hidden[X] ? None : .299f*P[0]+.587f*P[1]+.114f*P[2];
                Cover[J] = 255*A;
                Tone[J] = .299f*R+.587f*G+.114f*B;
            }
        }
        const auto CoverStep = Range(Cover,W,H,1), ToneStep = Range(Tone,W,H,1);
        // 글자 사이의 빈틈은 표식 밖이 아니다.
        auto Close = Plane(Window.size());
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X) if (Cover[size_t(Y)*W+X] >= 3) Close.scanLine(Y)[X] = 255;
        Close = Expand(Close,1,1);
        // 표식이 한 화소까지 어긋나면 그 자리의 경사만큼, 되살리면서는 불투명도로 나눈 만큼 커진 자국이 남는다. 선의 짙기가 그보다
        // 뚜렷이 크면 믿는다. 고른 원판 밑이나 구멍 바로 곁이 그렇다.
        const auto Calm = [&](QPointF P, float Strength) {
            // 내부의 양수 좌표만 들어온다.
            const auto J = size_t(P.y()+.5)*W+int(P.x()+.5);
            return std::max(CoverStep[J],ToneStep[J])/std::max(.14f,1-Cover[J]/255) <= std::max({8.f,.5f*Strength,Strength-30});
        };
        const auto At = [&](QPointF P) {
            if (P.x() < 0 || P.y() < 0 || P.x() >= W-1 || P.y() >= H-1) return None;
            const int X = int(P.x()), Y = int(P.y());
            const auto* G = Gray.data()+size_t(Y)*W+X;
            if (std::min({G[0],G[1],G[W],G[W+1]}) < 0) return None;
            const float U = float(P.x()-X), V = float(P.y()-Y);
            return (1-V)*((1-U)*G[0]+U*G[1])+V*((1-U)*G[W]+U*G[W+1]);
        };
        // D 쪽으로 가는 선이 양옆보다 어두운 만큼. Sign 이 음수이면 밝은 만큼.
        const auto Depth = [&](QPointF P, QPointF D, int Sign) {
            const QPointF Beside(-Side*D.y(),Side*D.x());
            const float Here = At(P), A = At(P-Beside), B = At(P+Beside);
            if (Here == None || (A == None && B == None)) return None;
            return std::min(A == None ? 1e9f : Sign*A,B == None ? 1e9f : Sign*B)-Sign*Here;
        };
        std::array<QPointF,Turns> Directions;
        for (int K = -2; K < Turns-2; ++K) {
            const double Angle = K*std::numbers::pi/Turns;
            Directions[K+2] = {std::cos(Angle),std::sin(Angle)};
        }
        const auto Inside = [&](QPointF P) { return P.x() >= 1 && P.y() >= 1 && P.x() < W-2 && P.y() < H-2; };
        auto Seen = Plane(Window.size());

        struct Step { QPointF at_, across_; float depth_ = None; bool calm_ = false; };
        std::vector<Step> Ahead, Behind;
        std::vector<QPointF> Trail;
        const auto Follow = [&](std::vector<Step>& Path, QPointF P, QPointF D, int Sign, float Mean) {
            Path.clear();
            Trail.assign(1,P);
            const float Least = std::max(4.f,.45f*Mean);
            const int Jump = Mean < Strong ? 45 : 80;
            for (int Missed = 0, Blind = 0, Streak = 0;;) {
                P += D;
                if (!Inside(P)) break;
                const QPointF Across(-D.y(),D.x());
                float Best = None;
                double Shift = 0;
                for (const double Offset : {0.,-.5,.5,-1.,1.})
                    if (const float Value = Depth(P+Offset*Across,D,Sign); Value != None && Value-.2*Mean*std::abs(Offset) > Best) {
                        Best = float(Value-.2*Mean*std::abs(Offset));
                        Shift = Offset;
                    }
                const bool Hit = Best >= Least, Sure = Best != None && Calm(P,Mean);
                Path.push_back({Hit ? P+Shift*Across : P,Across,Best == None ? None : std::clamp(Best,-1.5f*Mean,1.5f*Mean),Sure});
                if (!Hit) {
                    Streak = 0;
                    // 획의 가장자리에서 놓친 것은 선이 끊긴 증거가 아니다. 구멍과 똑같이 모르는 화소로 센다.
                    if (Sure ? ++Missed > Gap : ++Blind > Jump) break;
                    continue;
                }
                Missed = 0;
                if (Sure && ++Streak > 1) Blind = 0;
                P += .5*Shift*Across;
                Trail.push_back(P);
                if (Trail.size() <= Recent) continue;
                const auto Way = P-Trail[Trail.size()-1-std::min<size_t>(Trail.size()-1,2*Recent)];
                D = Way/std::hypot(Way.x(),Way.y());
            }
            // 선이 끝난 뒤에도 자국을 선으로 잘못 따라간다. 믿을 화소에서 다시 나타나거나, 획 밑에서도 고르게 짙은 만큼만 남긴다.
            struct Tail
            {
                std::array<float,Recent> last_{};
                int count_ = 0, next_ = 0;
                float sum_ = 0;
                float Add(float Value)
                {
                    sum_ += Value;
                    if (count_ < Recent) ++count_;
                    else sum_ -= last_[next_];
                    last_[next_] = Value;
                    next_ = (next_+1)%Recent;
                    return sum_/count_;
                }
            } All, Known;
            size_t End = 0;
            int Away = 0;
            for (size_t I = 0; I < Path.size(); ++I) {
                const auto& S = Path[I];
                if (S.depth_ == None) { ++Away; continue; }
                const float Level = All.Add(S.depth_);
                if (!S.calm_) {
                    ++Away;
                    if (S.depth_ >= Least && Level >= .7f*Mean && (All.count_ >= 6 || I < 6)) End = I+1;
                    continue;
                }
                if (std::exchange(Away,0) > 6) Known = {};
                const float Now = Known.Add(S.depth_);
                if (Now < .55f*Mean) { if (Known.count_ >= 6) break; continue; }
                if (S.depth_ >= Least && (Known.count_ >= 3 || I < 6)) End = I+1;
            }
            Path.resize(End);
        };
        const auto Mark = [](QImage& Mask, QPointF P, int R) {
            const int X = int(std::lround(P.x())), Y = int(std::lround(P.y()));
            for (int V = std::max(0,Y-R); V <= std::min(Mask.height()-1,Y+R); ++V)
                for (int U = std::max(0,X-R); U <= std::min(Mask.width()-1,X+R); ++U) Mask.scanLine(V)[U] = 255;
        };
        for (int Y = Side; Y < H-Side; ++Y) {
            if (Stop.stop_requested()) return Out;
            for (int X = Side; X < W-Side; ++X) {
                const auto J = size_t(Y)*W+X;
                if (Gray[J] < 0 || Seen.constScanLine(Y)[X]) continue;
                // 네 방향으로 먼저 추린다.
                float Coarse = 4.5f;
                int Turn = -1, Sign = 1;
                constexpr int Ways[4][2] = {{0,Side},{-2,2},{Side,0},{2,2}};
                for (int K = 0; K < 4; ++K) {
                    const float A = Gray[J-Ways[K][1]*W-Ways[K][0]], B = Gray[J+Ways[K][1]*W+Ways[K][0]];
                    if (A < 0 || B < 0) continue;
                    if (const float D = std::min(A,B)-Gray[J]; D > Coarse) { Coarse = D; Turn = 4*K; Sign = 1; }
                    if (const float D = Gray[J]-std::max(A,B); D > Coarse) { Coarse = D; Turn = 4*K; Sign = -1; }
                }
                const QPointF Mid(X,Y);
                if (Turn < 0 || !Calm(Mid,Coarse)) continue;
                float Mean = 0;
                QPointF Best;
                for (int K = Turn-2; K <= Turn+2; ++K) {
                    const auto D = Directions[K+2];
                    int Count = 0, Missed = 0;
                    float Sum = 0;
                    for (int T = 0; T <= Reach && Count < Need && Missed <= 4; ++T)
                        for (const int S : {T,-T}) {
                            const auto P = Mid+S*D;
                            if ((!T && S) || !Inside(P) || !Calm(P,Coarse)) continue;
                            const float Value = Depth(P,D,Sign);
                            if (Value == None) continue;
                            ++Count;
                            Missed += Value < 3;
                            Sum += std::min(Value,2*Coarse);
                        }
                    const bool Enough = Count >= Need-3 || (Count >= Few && !Missed && Sum >= Strong*Count);
                    if (!Enough || Missed > 4 || Sum <= Mean*Count) continue;
                    Mean = Sum/Count;
                    Best = D;
                }
                if (Mean < (Loose ? Plainly : 5)) continue;
                Mark(Seen,Mid,1);
                Follow(Ahead,Mid,Best,Sign,Mean);
                Follow(Behind,Mid,-1*Best,Sign,Mean);
                // 견본이 조금 어긋나면 글자의 윗단이 늘어선 자국도 한 줄로 이어진다. 그럴 수 있거나 아주 옅은 선은 표식 밖으로도
                // 이어져 보여야 원화다. 자국의 줄이 옆을 지나는 원화의 곡선에 옮겨붙기도 하므로 처음 방향과 나란한 데까지만 센다.
                // 자국은 이만큼(Plain) 짙지 않다.
                if (Mean < (Loose ? Plain : Plainly)) {
                    const QPointF Side1(-Best.y(),Best.x());
                    int Beyond = 0;
                    for (const auto* Path : {&Ahead,&Behind})
                        for (const auto& P : *Path) {
                            if (std::abs(QPointF::dotProduct(P.across_,Side1)) < .95) break;
                            Beyond += P.calm_ && P.depth_ >= 3 && !Close.constScanLine(int(std::lround(P.at_.y())))[std::lround(P.at_.x())];
                        }
                    if (Beyond < 4) continue;
                }
                for (const auto* Path : {&Ahead,&Behind})
                    for (const auto& P : *Path) {
                        Mark(Seen,P.at_,1);
                        Mark(Out,P.at_,0);
                        // 두세 화소 굵기의 선은 바로 옆 화소도 선이다.
                        if (P.depth_ == None) continue;
                        const float Base = Sign*At(P.at_)+P.depth_;
                        for (const int Beside : {1,-1}) {
                            const auto Q = P.at_+Beside*P.across_;
                            if (const auto V = At(Q); V != None && Base-Sign*V >= .35f*Mean) Mark(Out,Q,0);
                        }
                    }
            }
        }
        return Out;
    }

    static QImage Shrink(const QImage& Mask, int R)
    {
        const auto Turn = [](QImage Out) {
            for (int Y = 0; Y < Out.height(); ++Y) { auto* P = Out.scanLine(Y); for (int X = 0; X < Out.width(); ++X) P[X] = P[X] ? 0 : 255; }
            return Out;
        };
        return Turn(Expand(Turn(Mask),R,R));
    }

    bool Solid(const Layer& Ink)
    {
        int Dark = 0, Letters = 0;
        for (const auto& [A,R,G,B] : Ink.data_) {
            Letters += A > .3f;
            Dark += A >= .8f && .299f*R+.587f*G+.114f*B < 128*A;
        }
        return Dark*8 > Letters;
    }

    QImage Inked(const QImage& Before, const Layer& Ink, std::stop_token Stop)
    {
        // 밑을 모르는 번호도 둘레의 글자와 같은 잉크로 찍힌다. 밑을 아는 획 가운데 가장 많이 어둡게 하는 값을 표식 전체의 한계로 쓴다.
        constexpr int Reach = 10, Step = 16, Levels = 256/Step+1;
        constexpr float Sure = 24, Edge = 6, Unknown = .8f;
        const int W = Before.width(), H = Before.height();
        auto Out = Plane(Before.size());
        if (Ink.size_ != Before.size() || W < 8 || H < 8) return Out;
        PlaneData Gray(size_t(W)*H), Mean(Gray.size());
        for (int Y = 0; Y < H; ++Y) {
            const auto* P = Before.constScanLine(Y);
            for (int X = 0; X < W; ++X, P += 4) Gray[size_t(Y)*W+X] = .299f*P[0]+.587f*P[1]+.114f*P[2];
        }
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X) {
                float Sum = 0;
                for (int V = Y-1; V <= Y+1; ++V)
                    for (int U = X-1; U <= X+1; ++U) Sum += Gray[size_t(std::clamp(V,0,H-1))*W+std::clamp(U,0,W-1)];
                Mean[size_t(Y)*W+X] = Sum/9;
            }
        const auto Paper = Highest(Mean,W,H,Reach);
        std::vector<std::array<float,2>> Known;
        for (const auto& [A,R,G,B] : Ink.data_) if (A > .015f && A < Unknown) Known.push_back({A,.299f*R+.587f*G+.114f*B});
        if (Known.size() < 60) return Out;
        std::array<float,Levels> Most{};
        std::vector<float> Darker(Known.size());
        for (int I = 0; I < Levels; ++I) {
            if (Stop.stop_requested()) return Out;
            for (size_t J = 0; J < Known.size(); ++J) Darker[J] = Known[J][0]*I*Step-Known[J][1];
            const auto At = Darker.begin()+Darker.size()*997/1000;
            std::nth_element(Darker.begin(),At,Darker.end());
            Most[I] = std::max(0.f,*At);
        }
        const auto Lowest = [&](size_t J) {
            const float At = std::clamp(Paper[J],0.f,255.f)/Step;
            const int I = std::min(int(At),Levels-2);
            // 획이 겹쳐 유난히 짙은 화소는 견본에서도 드물다. 그런 자리는 제 값만큼 어두워도 로고다.
            const auto& [A,R,G,B] = Ink.data_[J];
            const float Own = A*Paper[J]-(.299f*R+.587f*G+.114f*B);
            // 불투명한 검은 글자는 밑을 가린다. 거기서는 아무리 어두워도 원화를 알 수 없다. 옅은 번호판만 획이 비친다.
            if (A >= Unknown && .299f*R+.587f*G+.114f*B < 128*A) return 0.f;
            return Paper[J]-std::max(Own,Most[I]*(I+1-At)+Most[I+1]*(At-I));
        };
        auto Marked = Plane(Before.size());
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X) if (Ink.data_[size_t(Y)*W+X][0] > .015f) Marked.scanLine(Y)[X] = 255;
        Marked = Expand(Marked,1,1);
        std::vector<uchar> Kinds(Gray.size());
        for (size_t J = 0; J < Gray.size(); ++J) {
            if (!Marked.constScanLine(int(J/W))[J%W]) continue;
            const float D = Lowest(J)-Gray[J];
            Kinds[J] = D > Sure ? 2 : D > Edge ? 1 : 0;
        }
        for (int First = 0; First < int(Kinds.size()); ++First) {
            if (!Kinds[First]) continue;
            std::vector<int> Part{First};
            int Count = Kinds[First] == 2;
            Kinds[First] = 0;
            for (size_t I = 0; I < Part.size(); ++I)
                for (int V = std::max(0,Part[I]/W-1); V <= std::min(H-1,Part[I]/W+1); ++V)
                    for (int U = std::max(0,Part[I]%W-1); U <= std::min(W-1,Part[I]%W+1); ++U) {
                        const int J = V*W+U;
                        if (!Kinds[J]) continue;
                        Count += Kinds[J] == 2;
                        Kinds[J] = 0;
                        Part.push_back(J);
                    }
            if (Count >= 2) for (const int J : Part) Out.scanLine(J/W)[J%W] = 255;
        }
        // 짙은 획이 거의 다 걸리면 원화가 아니라 견본보다 진하게 찍힌 표식이다.
        int Deep = 0, Hit = 0;
        for (size_t J = 0; J < Gray.size(); ++J) {
            const auto& [A,R,G,B] = Ink.data_[J];
            if (A >= Unknown || A*255-(.299f*R+.587f*G+.114f*B) < .6f*Most[Levels-1]) continue;
            ++Deep;
            Hit += Out.constScanLine(int(J/W))[J%W] != 0;
        }
        if (Hit*2 > Deep) return Plane(Before.size());
        // 넓게 어두운 곳은 획이 아니라 바탕이다. 거기서는 어둡다는 것만 알 뿐이라 푼 값을 남기면 번호가 비친다.
        const auto Thick = Expand(Shrink(Out,3),4,4);
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X) if (Thick.constScanLine(Y)[X]) Out.scanLine(Y)[X] = 0;
        return Out;
    }

    bool Occupied(const QImage& Before, const Layer& Ink, const QImage& Body, std::stop_token Stop)
    {
        // 밝은 바탕에서만 어두운 획이 원화임을 안다. 로고가 닿는 만큼 떨어진 곳까지 바탕의 밝기를 찾는다.
        constexpr int Reach = 10;
        constexpr float Lit = 160, Sure = 24;
        const int W = Before.width(), H = Before.height();
        if (Ink.size_ != Before.size() || Body.size() != Before.size() || W < 8 || H < 8) return false;
        PlaneData Gray(size_t(W)*H), Mean(Gray.size()), Drop(Gray.size());
        for (int Y = 0; Y < H; ++Y) {
            const auto* P = Before.constScanLine(Y);
            for (int X = 0; X < W; ++X, P += 4) Gray[size_t(Y)*W+X] = .299f*P[0]+.587f*P[1]+.114f*P[2];
        }
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X) {
                float Sum = 0;
                for (int V = Y-1; V <= Y+1; ++V)
                    for (int U = X-1; U <= X+1; ++U) Sum += Gray[size_t(std::clamp(V,0,H-1))*W+std::clamp(U,0,W-1)];
                Mean[size_t(Y)*W+X] = Sum/9;
            }
        const auto Paper = Highest(Mean,W,H,Reach);
        if (Stop.stop_requested()) return false;
        const auto Rank = [](std::vector<float>& Values, int Percent) {
            const auto At = Values.begin()+Values.size()*Percent/100;
            std::nth_element(Values.begin(),At,Values.end());
            return *At;
        };
        std::vector<float> Known;
        for (size_t J = 0; J < Drop.size(); ++J) {
            const auto& [A,R,G,B] = Ink.data_[J];
            if (A <= .015f || A >= .8f) continue;
            Drop[J] = 255*A-(.299f*R+.587f*G+.114f*B);
            Known.push_back(Drop[J]);
        }
        if (Known.size() < 60) return false;
        const float Most = Rank(Known,99);
        // 견본보다 진하게 찍힌 판이므로 이 장에 찍힌 짙은 획에서 로고의 짙기를 다시 잰다. 그 가운데 일부는 원화와 겹쳐 있다.
        std::vector<float> Seen;
        for (size_t J = 0; J < Drop.size(); ++J) if (Drop[J] >= .8f*Most && Paper[J] >= Lit) Seen.push_back(Paper[J]-Gray[J]);
        if (Seen.size() < 60) return false;
        const float Darkest = std::max(Most,Rank(Seen,85));
        auto Dark = Plane(Before.size());
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X) {
                const auto J = size_t(Y)*W+X;
                if (Paper[J] >= Lit && Gray[J] < Paper[J]-Darkest-Sure) Dark.scanLine(Y)[X] = 255;
            }
        // 넓은 면은 다시 그려도 둘레와 이어진다. 사라지면 되찾지 못하는 것은 글자와 가는 획이다.
        const auto Thick = Expand(Shrink(Dark,3),7,7);
        int All = 0, Fine = 0;
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X) {
                if (!Body.constScanLine(Y)[X]) continue;
                ++All;
                Fine += Dark.constScanLine(Y)[X] && !Thick.constScanLine(Y)[X];
            }
        return Fine*100 > All*3;
    }

    QImage Woven(const QImage& Wide, QPoint At, const QImage& Window, const Layer& Ink, const QImage& Skip, bool Exact, std::stop_token Stop)
    {
        // 결 하나의 간격은 여섯 화소쯤이다. 안쪽은 점 서너 개가 드는 창으로, 바깥은 글자 띠의 한가운데서도 둘레가 닿을 만큼 넓게 본다.
        constexpr int Near = 8, Far = 80, Bin = 16;
        const int W = Wide.width(), H = Wide.height();
        auto Out = Plane(Window.size());
        if (Window.size() != Ink.size_ || Skip.size() != Window.size() || !Wide.rect().contains(QRect(At,Window.size()))) return Out;
        PlaneData Gray(size_t(W)*H), Cover(Gray.size()), Tone(Gray.size());
        auto Marked = Plane(Wide.size()), Hidden = Plane(Wide.size());
        for (int Y = 0; Y < H; ++Y) {
            const auto* P = Wide.constScanLine(Y);
            for (int X = 0; X < W; ++X, P += 4) {
                const auto J = size_t(Y)*W+X;
                const QPoint In = QPoint(X,Y)-At;
                const auto* Q = P;
                if (Window.rect().contains(In)) {
                    Q = Window.constScanLine(In.y())+4*In.x();
                    const auto& [A,R,G,B] = Ink.data_[size_t(In.y())*Window.width()+In.x()];
                    Cover[J] = 255*A;
                    Tone[J] = .299f*R+.587f*G+.114f*B;
                    if (A > .015f) Marked.scanLine(Y)[X] = 255;
                    Hidden.scanLine(Y)[X] = Skip.constScanLine(In.y())[In.x()];
                }
                Gray[J] = .299f*Q[0]+.587f*Q[1]+.114f*Q[2];
            }
        }
        const auto Close = Expand(Marked,3,3);
        const auto CoverStep = Range(Cover,W,H,2), ToneStep = Range(Tone,W,H,2), Local = Range(Gray,W,H,1);
        // 화소마다: 1 쓸 수 있음 · 2 잘게 흔들림 · 4 옅은 결까지 볼 수 있음 · 8 고름
        std::vector<uchar> Kind(Gray.size());
        for (int Y = 2; Y < H-2; ++Y) {
            const auto* Off = Hidden.constScanLine(Y);
            for (int X = 2; X < W-2; ++X) {
                const auto J = size_t(Y)*W+X;
                const float A = Cover[J]/255, Open = std::max(.2f,1-A);
                // 되살리며 커진 잡음과 어긋난 견본이 남긴 자국은 결로 세지 않는다.
                const float Limit = 4+(2+(Exact ? .08f : .35f)*std::max(CoverStep[J],ToneStep[J]))/Open;
                if (Off[X] || A >= .75f || Limit >= 40) continue;
                const float Bend = std::max(std::abs(2*Gray[J]-Gray[J-2]-Gray[J+2]),std::abs(2*Gray[J]-Gray[J-2*size_t(W)]-Gray[J+2*size_t(W)]));
                Kind[J] = uchar(1|(Bend > Limit ? 2 : 0)|(Limit < 14 ? 4 : 0)|(Local[J] <= Limit ? 8 : 0));
            }
        }
        // 켜진 화소의 수를 사각 창마다 바로 읽는 누적표
        const auto Table = [&](const auto& On) {
            std::vector<int> Sum(size_t(W+1)*(H+1));
            for (int Y = 0; Y < H; ++Y) {
                int Row = 0;
                for (int X = 0; X < W; ++X) {
                    Row += On(size_t(Y)*W+X);
                    Sum[size_t(Y+1)*(W+1)+X+1] = Sum[size_t(Y)*(W+1)+X+1]+Row;
                }
            }
            return Sum;
        };
        const auto Count = [&](const auto& Sum, int X, int Y, int R) {
            const int L = std::max(0,X-R), T = std::max(0,Y-R), E = std::min(W,X+R+1), B = std::min(H,Y+R+1);
            return Sum[size_t(B)*(W+1)+E]-Sum[size_t(T)*(W+1)+E]-Sum[size_t(B)*(W+1)+L]+Sum[size_t(T)*(W+1)+L];
        };
        const auto Used = Table([&](size_t J) { return Kind[J]&1; }), Busy = Table([&](size_t J) { return (Kind[J]&2) != 0; });
        const auto Soft = Table([&](size_t J) { return (Kind[J]&4) != 0; }), Still = Table([&](size_t J) { return (Kind[J]&12) == 12; });
        const auto Bright = Table([&](size_t J) { return int(Gray[J]+.5f); });
        std::vector<uchar> Mean(Gray.size());
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X) {
                const int Area = (std::min(W,X+Near+1)-std::max(0,X-Near))*(std::min(H,Y+Near+1)-std::max(0,Y-Near));
                Mean[size_t(Y)*W+X] = uchar(std::clamp(Count(Bright,X,Y,Near)/Area,0,255));
            }
        if (Stop.stop_requested()) return Out;
        constexpr int Full = (2*Near+1)*(2*Near+1);
        auto Blank = Plane(Window.size()), Gaps = Plane(Window.size());
        // 안쪽은 밝기별로 한 번만 나누고, 바깥의 세 누적표는 한 번에 만든다.
        std::array<std::vector<QPoint>,256/Bin> Groups;
        for (int Y = At.y(); Y < At.y()+Window.height(); ++Y) {
            const auto* Row = Close.constScanLine(Y);
            for (int X = At.x(); X < At.x()+Window.width(); ++X)
                if (Row[X]) Groups[Mean[size_t(Y)*W+X]/Bin].emplace_back(X,Y);
        }
        for (int Y = 0; Y < H; ++Y) {
            const auto* Row = Close.constScanLine(Y);
            for (int X = 0; X < W; ++X) if (Row[X]) Kind[size_t(Y)*W+X] = 0;
        }
        // 직사각형을 뺀 뒤의 화소 수만 한 칸에 들어가면 된다. 세 누적표를 한 번에 읽는다.
        constexpr int Bits = 21, Mask = (1<<Bits)-1;
        static_assert((2*Far+1)*(2*Far+1) <= Mask);
        std::vector<quint64> Outer(Used.size());
        for (int Low = 0; Low < 256; Low += Bin) {
            if (Stop.stop_requested()) return Plane(Window.size());
            if (Groups[Low/Bin].empty()) continue;
            for (int Y = 0; Y < H; ++Y) {
                quint64 Row = 0;
                for (int X = 0; X < W; ++X) {
                    const auto J = size_t(Y)*W+X, K = J+Y+1;
                    const quint64 Flags = Mean[J] >= Low-10 && Mean[J] < Low+Bin+10 ? Kind[J] : 0;
                    Row += (Flags&1) | ((Flags&2)<<(Bits-1)) | ((Flags&8)<<(2*Bits-3));
                    Outer[K+W+1] = Outer[K]+Row;
                }
            }
            for (const auto& Point : Groups[Low/Bin]) {
                const int X = Point.x(), Y = Point.y(), V = Y-At.y(), U = X-At.x();
                const auto Counts = Count(Outer,X,Y,Far);
                const int N = Count(Used,X,Y,Near), S = Count(Soft,X,Y,Near), M = int(Counts&Mask);
                const double Inside = 5*N >= 2*Full ? double(Count(Busy,X,Y,Near))/N : -1;
                const double Flat = 4*S >= Full ? double(Count(Still,X,Y,Near))/S : -1;
                const double Outside = M >= 200 ? double((Counts>>Bits)&Mask)/M : -1, Plain = M >= 200 ? double((Counts>>(2*Bits))&Mask)/M : 1;
                // 배운 견본은 화소까지 맞는다. 고른 바탕이 분명한 곳만 다듬고, 결이든 글자든 그 밖의 것은 되살린 값이 가장 낫다.
                if (Exact) {
                    // 견줄 바깥이 없으면 종이와 먹만 고른 바탕으로 친다. 어두운 번짐은 잘게 흔들리지 않아도 한 색이 아니다.
                    const auto Shade = [&](int A, int B) { return int(Mean[size_t(std::clamp(B,0,H-1))*W+std::clamp(A,0,W-1)]); };
                    const int Tone = Shade(X,Y);
                    // 가로 글자와 달리 원판은 바탕을 넓게 덮는다. 고르다는 근거가 약하면 결을 남긴다.
                    const bool Disc = Window.width() < 2*Window.height() && Tone < 248;
                    const bool Fades = (Disc || Tone < 232) && std::max(std::abs(Shade(X+Near,Y)-Shade(X-Near,Y)),std::abs(Shade(X,Y+Near)-Shade(X,Y-Near))) > 4;
                    // 획이 빽빽해 견줄 화소가 모자라도, 획에서 떨어진 얼마 안 되는 화소까지 거의 다 흔들리면 옅은 망점이다.
                    const bool Stirred = Flat < 0 && 10*S >= Full && Inside >= .5 && 5*Count(Still,X,Y,Near) <= S;
                    const bool Calm = !Fades && !Stirred && (Flat >= 0 ? Flat >= (Disc ? .8 : .5) && (Outside < 0 ? Tone >= 240 || Tone < 16 : Plain >= .25) : Outside >= 0 && Plain >= .5);
                    // 안팎이 함께 흔들리고 바깥이 넉넉히 넓으면 결이 분명하다. 그렇지 않으면 고르지 않다는 것만 안다.
                    // 안팎이 온통 흔들리는 빗금은 같은 밝기의 바깥이 좁아도 알 수 있다.
                    const int Enough = std::min(Inside,Outside) >= .8 ? 500 : 1500;
                    if (!Calm) Out.scanLine(V)[U] = Inside >= .25 && Outside >= .35 && M >= Enough ? 255 : 128;
                    continue;
                }
                // 안에서 바로 보이거나, 획이 빽빽해 고른지 알 수 없으면 같은 밝기의 바깥이 온통 결인 곳
                // 옅은 망점은 되살리며 커진 잡음에 가려 안에서는 덜 흔들려 보인다. 바깥이 분명히 결이면 안쪽은 그 절반만 되어도 된다.
                const bool Woven1 = Outside >= .55 && Plain <= .4;
                const bool Sure = Flat >= 0 && ((Inside >= .45 && Flat <= .15 && (Outside < 0 || Outside >= .3)) || (Inside >= .28 && Flat <= .2 && Woven1));
                const bool Same = Flat < 0 && ((Outside >= .5 && Plain <= .15) || (Inside >= .25 && Woven1) || (Inside < 0 && Outside >= .7 && Plain <= .25));
                // 성긴 망점은 안팎 모두 고른 화소가 많다. 바깥이 결이고 안쪽이 그와 같은 만큼 흔들리고 고르면 이어진 결이다.
                const bool Alike = Flat >= 0 && Outside >= .35 && Plain <= .6 && Inside >= .75*Outside && Flat <= Plain+.1;
                // 종이에 가까운 옅은 망점은 점 몇 개만 잡음의 한계를 넘는다. 같은 밝기의 바깥이 반 넘게 결이고 안쪽이 바깥보다 고르지 않으면 이어진 결로 본다.
                const bool Faint = Flat >= 0 && Outside >= .5 && Plain <= .5 && Inside >= .3*Outside && Flat <= Plain;
                // 획이 빽빽해 안에서는 알 수 없는 자리에서, 종이보다 어두운데 고르다는 근거가 없으면 건드리지 않는다.
                // 흰 종이에 남은 로고 자국은 종이색에 가깝거나 바깥보다 훨씬 거칠다.
                const int Level = Mean[size_t(Y)*W+X];
                const bool Unknown = Level >= 16 && Level < 240 && (Outside < 0 ? Inside >= 0 && Inside <= .35 && (Flat < 0 || (Flat <= .35 && Inside >= .15)) :
                    Flat < 0 && Outside >= .4 && Plain <= .6 && Inside >= .15 && Inside <= Outside);
                if (Sure || Same || Alike || Faint || Unknown) Out.scanLine(V)[U] = 255;
                else if (Plain >= .6 && Inside < .28) Blank.scanLine(V)[U] = 255;
                else if (Level >= 16 && Level < 245 && Inside >= .25 && Flat <= .35) Gaps.scanLine(V)[U] = 255;
            }
        }
        if (Exact) return Out;
        // 성긴 망점은 밝기가 종이와 겹쳐 흰 종이와 견주게 되기도 한다. 결에 둘러싸인 거친 틈은 같은 결이다.
        const auto Around = Shrink(Expand(Out,12,12),12);
        for (int V = 0; V < Out.height(); ++V)
            for (int U = 0; U < Out.width(); ++U) if (Gaps.constScanLine(V)[U] && Around.constScanLine(V)[U]) Out.scanLine(V)[U] = 255;
        // 드문드문 빈 곳은 잇고 홀로 떨어진 조각은 버린다. 결에 붙은 빈 종이까지 넘어가면 거기 남은 자국을 닦지 못한다.
        Out = Expand(Shrink(Shrink(Expand(Out,6,6),6),3),3,3);
        for (int V = 0; V < Out.height(); ++V)
            for (int U = 0; U < Out.width(); ++U) if (Blank.constScanLine(V)[U]) Out.scanLine(V)[U] = 0;
        return Out;
    }

    void Flatten(QImage& Window, const Layer& Ink, const QImage& Skip, std::stop_token Stop, bool Loose, int Calm)
    {
        // 표식 둘레의 JPEG 잔물결까지 보고, 원화의 선은 획 하나를 건널 만큼 따라간다.
        constexpr int Side = 16, Reach = 17, Ring = 3, Follow = 4;
        const int W = Window.width(), H = Window.height();
        if (Ink.size_ != Window.size() || Skip.size() != Window.size() || W < 8 || H < 8) return;
        PlaneData Gray(size_t(W)*H);
        auto Strokes = Plane(Window.size());
        for (int Y = 0; Y < H; ++Y) {
            const auto* P = Window.constScanLine(Y);
            for (int X = 0; X < W; ++X, P += 4) {
                Gray[size_t(Y)*W+X] = .299f*P[0]+.587f*P[1]+.114f*P[2];
                if (Ink.data_[size_t(Y)*W+X][0] > .015f) Strokes.scanLine(Y)[X] = 255;
            }
        }
        const auto Close = Expand(Strokes,Ring,Ring);
        // 주소의 마침표처럼 획에서 떨어진 점은 견본에서 통째로 빠지기도 한다. 옅은 외톨이 점은 표식 둘레까지 본다.
        const auto Wider = Expand(Strokes,10,10);

        // 획의 가장자리에서 떨어져 표식이 고르게 덮은 화소. 여기에 있는 잔무늬는 견본의 탓이 아니라 원화의 질감이다.
        PlaneData Cover(Gray.size()), Tone(Gray.size());
        for (size_t J = 0; J < Cover.size(); ++J) {
            const auto& [A,R,G,B] = Ink.data_[J];
            Cover[J] = 255*A;
            Tone[J] = .299f*R+.587f*G+.114f*B;
        }
        const auto CoverStep = Range(Cover,W,H,2), ToneStep = Range(Tone,W,H,2);
        constexpr int Fine = 8;
        const auto Bend = [&](int X, int Y) {
            const auto J = size_t(Y)*W+X;
            const auto* P = Window.constScanLine(Y)+4*X;
            const auto Line = Window.bytesPerLine();
            const auto Hue = [P](int C, qsizetype N) { return std::abs(2*(P[C]-P[1])-(P[C-N]-P[1-N])-(P[C+N]-P[1+N])); };
            return std::pair(std::max(std::abs(2*Gray[J]-Gray[J-2]-Gray[J+2]),std::abs(2*Gray[J]-Gray[J-2*size_t(W)]-Gray[J+2*size_t(W)])),
                std::max({Hue(0,8),Hue(2,8),Hue(0,2*Line),Hue(2,2*Line)}));
        };
        const auto Middle = [](const auto& Values, int Total) {
            int At = 0;
            for (int Sum = Values[0]; Sum*2 < Total; Sum += Values[At]) ++At;
            return At;
        };
        // 표식 바깥에서 같은 밝기의 바탕이 매끈하면, 안쪽이 거친 것은 원화가 아니라 견본의 흠이다.
        std::array<std::array<int,16*Fine>,16> Outer{};
        std::array<int,16> Outers{};
        for (int Y = 2; Y < H-2; ++Y)
            for (int X = 2; X < W-2; ++X) {
                if (Close.constScanLine(Y)[X] || Skip.constScanLine(Y)[X]) continue;
                const auto [D,Hue] = Bend(X,Y);
                const int Tone = Byte(Gray[size_t(Y)*W+X])/16;
                ++Outer[Tone][std::min(int(Outer[0].size())-1,int(Fine*std::max(D,float(Hue))))];
                ++Outers[Tone];
            }
        const auto Outskirts = [&](int Level) {
            auto Sum = Outer[Level/16];
            int Total = Outers[Level/16];
            const int Beside = std::clamp(Level%16 < 8 ? Level/16-1 : Level/16+1,0,15);
            if (Beside != Level/16) {
                for (size_t I = 0; I < Sum.size(); ++I) Sum[I] += Outer[Beside][I];
                Total += Outers[Beside];
            }
            return Total < 150 ? -1 : Middle(Sum,Total);
        };
        const auto Smooth = [&](int Level) {
            const int Value = Outskirts(Level);
            return Value >= 0 && Value <= Calm*Fine;
        };
        // 표식의 획이 촘촘해 안쪽의 결을 재기 어려울 때는, 바로 바깥의 같은 밝기가 망점이면 안쪽도 망점이다.
        const auto Dotted = [&](int Level) { return Calm > 1 && Outskirts(Level) > 3*Calm*Fine; };
        const auto Rough = [&](QRect Area) {
            // 남은 자국은 견본의 경사가 클수록 거칠고 원화의 질감은 경사와 무관하다. 완만한 화소부터 세고, 가파른 화소까지 쓸수록 더 거칠어야 질감으로 본다.
            constexpr float Steps[] = {5,10,20,40,1e9f};
            constexpr double Limits[] = {2,3,4.5,8,12};
            std::array<int,64*Fine> Counts[5]{}, Hues{};
            int Totals[5]{}, Neutral = 0;
            for (int Y = std::max(2,Area.top()); Y <= std::min(H-3,Area.bottom()); ++Y) {
                const auto* Hidden = Skip.constScanLine(Y);
                for (int X = std::max(2,Area.left()); X <= std::min(W-3,Area.right()); ++X) {
                    const auto J = size_t(Y)*W+X;
                    if (Hidden[X]) continue;
                    const auto Edge = std::lower_bound(std::begin(Steps),std::end(Steps),std::max(CoverStep[J],ToneStep[J]))-std::begin(Steps);
                    const auto [D,Hue] = Bend(X,Y);
                    ++Counts[Edge][std::min(int(Counts[0].size())-1,int(Fine*D*(1-Ink.data_[J][0])))];
                    ++Totals[Edge];
                    const auto& [A,R,G,B] = Ink.data_[J];
                    if (std::max({R,G,B})-std::min({R,G,B}) > 6) continue;
                    ++Hues[std::min(int(Hues.size())-1,int(Fine*Hue*(1-A)))];
                    ++Neutral;
                }
            }
            // 잿빛 표식의 자국에는 색이 없다. 색이 잘게 흔들리면 획이 아무리 빽빽해도 원화의 질감이다.
            if (Neutral >= 60 && Middle(Hues,Neutral) > 2.5*Fine) return true;
            int Used = 0;
            while (Totals[0] < 60 && Used < 4) {
                ++Used;
                for (size_t I = 0; I < Counts[0].size(); ++I) Counts[0][I] += Counts[Used][I];
                Totals[0] += Totals[Used];
            }
            return Middle(Counts[0],Totals[0]) > Limits[Used]*Fine;
        };

        // 표식 전체가 놓인 상자. 견본에서 통째로 빠진 옅은 원판도 이 안에 있다.
        int Left = W, Right = -1, Top = H, Bottom = -1;
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X) if (Close.constScanLine(Y)[X]) {
                Left = std::min(Left,X); Right = std::max(Right,X);
                Top = std::min(Top,Y); Bottom = std::max(Bottom,Y);
            }
        // 원판은 글자와 그림보다 조금 더 불룩하다.
        const int Bulge = std::max(4,(Right-Left)/12);
        Left -= Bulge; Right += Bulge; Top -= Bulge; Bottom += Bulge;

        // 상자 바깥이 고른 종이이면 그 색을 알아 둔다. 원판이 통째로 남은 칸에서는 남은 색이 오히려 가장 흔하다.
        std::array<int,256> Outside{}, Even{};
        int Paper = -1, Beside1 = 0;
        Color Sheet{};
        const auto Boxed = [&](int X, int Y) { return X >= Left && X <= Right && Y >= Top && Y <= Bottom; };
        const auto Among = [&](int Level, int R) {
            return std::accumulate(Outside.begin()+std::max(0,Level-R),Outside.begin()+std::min(255,Level+R)+1,0);
        };
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X)
                if (!Boxed(X,Y) && !Skip.constScanLine(Y)[X]) {
                    const auto J = size_t(Y)*W+X;
                    ++Outside[Byte(Gray[J])];
                    ++Beside1;
                    // 선 둘레의 JPEG 잔물결은 여러 밝기를 조금씩 지난다. 평평하게 이어진 화소만 명암으로 센다.
                    Even[Byte(Gray[J])] += X > 1 && Y > 1 && std::abs(Gray[J]-Gray[J-2]) <= 3 && std::abs(Gray[J]-Gray[J-2*size_t(W)]) <= 3;
                }
        for (int L = 0; L < 256; ++L) if (Outside[L] && (Paper < 0 || Among(L,3) > Among(Paper,3))) Paper = L;
        if (Paper >= 0 && Among(Paper,4) >= std::max(150,Beside1*2/5) && Smooth(Paper)) {
            double Mass = 0;
            std::array<double,4> Sum{};
            for (int Y = 0; Y < H; ++Y)
                for (int X = 0; X < W; ++X) {
                    const auto J = size_t(Y)*W+X;
                    if (Boxed(X,Y) || Skip.constScanLine(Y)[X] || std::abs(Gray[J]-Paper) > 4) continue;
                    const auto* P = Window.constScanLine(Y)+4*X;
                    for (int C = 0; C < 3; ++C) Sum[C] += P[C];
                    Sum[3] += Gray[J];
                    ++Mass;
                }
            for (int C = 0; C < 3; ++C) Sheet[C] = float(Sum[C]/Mass);
            Paper = int(std::lround(Sum[3]/Mass));
        } else Paper = -1;

        // 칸마다 둘레의 가장 흔한 밝기를 바탕으로 본다. 짙은 획 밑에서 되살린 값은 덜 믿는다.
        const int Across = (W+Side-1)/Side, Down = (H+Side-1)/Side;
        std::vector<Ground> Grounds(size_t(Across)*Down);
        for (int V = 0; V < Down; ++V) {
            if (Stop.stop_requested()) return;
            for (int U = 0; U < Across; ++U) {
                const QRect Cell = QRect(U*Side,V*Side,Side,Side).intersected(Window.rect());
                bool Needed = Cell.right() >= Left && Cell.left() <= Right && Cell.bottom() >= Top && Cell.top() <= Bottom;
                for (int Y = Cell.top(); Y <= Cell.bottom() && !Needed; ++Y) {
                    const auto* Row = Wider.constScanLine(Y);
                    Needed = std::any_of(Row+Cell.left(),Row+Cell.right()+1,[](uchar Value) { return Value != 0; });
                }
                if (!Needed) continue;
                const auto Area = Cell.adjusted(-Reach,-Reach,Reach,Reach).intersected(Window.rect());
                std::array<int,256> Counts{};
                int Total = 0;
                for (int Y = Area.top(); Y <= Area.bottom(); ++Y) {
                    const auto* Hidden = Skip.constScanLine(Y);
                    for (int X = Area.left(); X <= Area.right(); ++X) {
                        if (Hidden[X]) continue;
                        const auto J = size_t(Y)*W+X;
                        const int Weight = Ink.data_[J][0] < .2f ? 2 : 1;
                        Counts[Byte(Gray[J])] += Weight;
                        Total += Weight;
                    }
                }
                if (Total < 100) continue;
                const auto Sum = [&](int Level, int R) {
                    return std::accumulate(Counts.begin()+std::max(0,Level-R),Counts.begin()+std::min(255,Level+R)+1,0);
                };
                int Common = 0;
                for (int L = 1; L < 256; ++L) if (Sum(L,3) > Sum(Common,3)) Common = L;
                const bool Even1 = Smooth(Common), Plain = Loose && Even1;
                const bool Coarse = !Even1 && (Dotted(Common) || Rough(Area));
                if (Coarse && Calm == 1) continue;
                auto& G = Grounds[size_t(V)*Across+U];
                G.plain_ = Plain;
                int Levels[2]{-1,-1};
                for (int I = 0; I < 2; ++I) {
                    int Peak = 0;
                    for (int L = 0; L < 256; ++L) {
                        if (I && std::abs(L-Levels[0]) <= 14) continue;
                        if (const int N = Sum(L,3); N > Peak) { Peak = N; Levels[I] = L; }
                    }
                    if (Levels[I] < 0 || Sum(Levels[I],5) < (I ? .2 : .3)*Total) { Levels[I] = -1; break; }
                }
                if (Levels[0] < 0) continue;
                // 고른 종이와 망점이 한 칸에 섞이면 고른 쪽만 바탕으로 쓴다. 망점까지 바탕으로 보면 망점이 평평해진다.
                if (Coarse) {
                    if (Levels[1] < 0 || !Smooth(Levels[1])) continue;
                    G.dotted_ = float(Levels[0]);
                    Levels[0] = std::exchange(Levels[1],-1);
                } else if (Levels[1] >= 0 && Dotted(Levels[1])) G.dotted_ = float(std::exchange(Levels[1],-1));
                double Mass[2]{}, Bright[2]{}, Colors[2][3]{};
                int Starts = 0, Counted = 0;
                for (int Y = Area.top(); Y <= Area.bottom(); ++Y) {
                    const auto *Hidden = Skip.constScanLine(Y), *Near = Close.constScanLine(Y);
                    const auto* P = Window.constScanLine(Y)+4*Area.left();
                    bool Last = false;
                    for (int X = Area.left(); X <= Area.right(); ++X, P += 4) {
                        if (Hidden[X]) { Last = false; continue; }
                        const auto J = size_t(Y)*W+X;
                        float Away = 255;
                        for (int I = 0; I < 2; ++I) {
                            if (Levels[I] < 0) continue;
                            const float D = std::abs(Gray[J]-Levels[I]);
                            Away = std::min(Away,D);
                            if (D > 5) continue;
                            const double Weight = Ink.data_[J][0] < .2f ? 2 : 1;
                            Mass[I] += Weight;
                            Bright[I] += Weight*Gray[J];
                            for (int C = 0; C < 3; ++C) Colors[I][C] += Weight*P[C];
                        }
                        // 망점은 한 줄에서 여러 번 켜졌다 꺼진다. 표식 자리에서는 남은 자국일 수 있어 뚜렷한 것만 센다.
                        const bool Now = Away > (Near[X] ? 60 : 14);
                        Starts += Now && !Last;
                        Last = Now;
                        ++Counted;
                    }
                }
                for (int I = 0; I < 2; ++I) {
                    if (Mass[I] <= 0) continue;
                    G.tones_[I].level_ = float(Bright[I]/Mass[I]);
                    for (int C = 0; C < 3; ++C) G.tones_[I].color_[C] = float(Colors[I][C]/Mass[I]);
                }
                G.busy_ = Starts*20 > Counted;
                // 종이와 조금 다른 이 밝기가 상자 밖에는 없으면 원화의 명암이 아니라 남은 원판이다.
                const auto Shaded = [&](int L) {
                    return std::accumulate(Even.begin()+std::max(0,L-3),Even.begin()+std::min(255,L+3)+1,0) >= std::max(20,Beside1/100);
                };
                for (auto& T : G.tones_)
                    if (Plain && Paper >= 0 && T.level_ >= 0 && std::abs(T.level_-Paper) > 4 && std::abs(T.level_-Paper) <= 18 &&
                        !Shaded(int(std::lround(T.level_)))) {
                        T.level_ = float(Paper);
                        T.color_ = Sheet;
                    }
            }
        }

        // 화소마다 제 바탕을 고른다. 가까운 둘레에 그 밝기가 없으면 바탕이 아니라 그림이다.
        PlaneData Level(Gray.size(),-1), Opposite(Gray.size(),-1);
        Colors Shade(Gray.size());
        for (int Y = 0; Y < H; ++Y) {
            if (Stop.stop_requested()) return;
            for (int X = 0; X < W; ++X) {
                const auto& G = Grounds[size_t(Y/Side)*Across+X/Side];
                if (G.tones_[0].level_ < 0) continue;
                int Chosen = -1;
                // 굵은 획의 한가운데서는 바탕이 멀다. 표식이 덮은 화소에서만 한 번 더 넓게 본다.
                for (const int Far : {4,8}) {
                    if (Far > 4 && Ink.data_[size_t(Y)*W+X][0] < .1f) break;
                    int Votes[2]{}, Seen = 0, Dots = 0;
                    for (int V = std::max(0,Y-Far); V <= std::min(H-1,Y+Far); V += Far/2)
                        for (int U = std::max(0,X-Far); U <= std::min(W-1,X+Far); U += Far/2) {
                            if (Skip.constScanLine(V)[U]) continue;
                            ++Seen;
                            Dots += G.dotted_ >= 0 && std::abs(Gray[size_t(V)*W+U]-G.dotted_) < 12;
                            for (int I = 0; I < 2; ++I)
                                Votes[I] += G.tones_[I].level_ >= 0 && std::abs(Gray[size_t(V)*W+U]-G.tones_[I].level_) < 8;
                        }
                    const int Most = Votes[1] > Votes[0];
                    if (Dots > Votes[Most]) break;
                    if (Votes[1-Most] >= 2) Opposite[size_t(Y)*W+X] = G.tones_[1-Most].level_;
                    if (Votes[Most] < 2 || Votes[Most]*5 < Seen) continue;
                    Chosen = Most;
                    break;
                }
                // 견본에 빠진 원판은 넓어서 가까운 둘레까지 온통 그 색이다. 매끈한 바탕과 조금만 다르면 바탕을 아는 것으로 친다.
                if (Chosen < 0 && G.plain_ && Boxed(X,Y) &&
                    std::abs(Gray[size_t(Y)*W+X]-G.tones_[0].level_) <= 18) Chosen = 0;
                if (Chosen < 0) continue;
                const float Own = G.tones_[Chosen].level_;
                // 칸마다 한 색이면 완만한 명암에서 칸의 경계가 보인다. 비슷한 이웃 칸과 이어 준다.
                const float Cx = (X+.5f)/Side-.5f, Cy = (Y+.5f)/Side-.5f;
                const int Left = int(std::floor(Cx)), Top = int(std::floor(Cy));
                float Mass = 0, Bright = 0;
                Color Sum{};
                for (int V = Top; V <= Top+1; ++V)
                    for (int U = Left; U <= Left+1; ++U) {
                        if (U < 0 || V < 0 || U >= Across || V >= Down) continue;
                        const float Weight = (1-std::abs(Cx-U))*(1-std::abs(Cy-V));
                        for (const auto& T : Grounds[size_t(V)*Across+U].tones_) {
                            if (T.level_ < 0 || std::abs(T.level_-Own) > 10) continue;
                            Mass += Weight;
                            Bright += Weight*T.level_;
                            for (int C = 0; C < 3; ++C) Sum[C] += Weight*T.color_[C];
                            break;
                        }
                    }
                const auto J = size_t(Y)*W+X;
                if (Mass < .01f) { Level[J] = Own; Shade[J] = G.tones_[Chosen].color_; continue; }
                Level[J] = Bright/Mass;
                for (int C = 0; C < 3; ++C) Shade[J][C] = Sum[C]/Mass;
            }
        }

        // 표식이 이 바탕에서 바꾼 밝기와, 가장 많이 바꾼 색. 되살린 값의 어긋남은 이 변화를 따라간다.
        PlaneData Push(Gray.size()), Tint(Gray.size());
        for (size_t J = 0; J < Gray.size(); ++J) {
            const auto& [A,R,G,B] = Ink.data_[J];
            if (A <= 0) continue;
            const float Base = Level[J] < 0 ? Gray[J] : Level[J];
            Push[J] = .299f*R+.587f*G+.114f*B-A*Base;
            for (int C = 0; C < 3; ++C) {
                const float D = Ink.data_[J][C+1]-A*(Level[J] < 0 ? Gray[J] : Shade[J][C]);
                if (std::abs(D) > std::abs(Tint[J])) Tint[J] = D;
            }
        }
        const auto Edge = Range(Push,W,H,1), EdgeTint = Range(Tint,W,H,1), Wave = Range(Push,W,H,3), WaveTint = Range(Tint,W,H,3);

        // 표식은 조금 어긋나 있어도 둘레의 가장 짙은 획보다 어두운 값을 내지 못한다. 원래 화면이 그보다 뚜렷이 어둡거나 밝으면
        // 획이 아무리 짙어도 원화가 있다는 증거다.
        PlaneData Shown(Gray.size()), Dim(Gray.size(),0), Bright(Gray.size(),0);
        for (size_t J = 0; J < Gray.size(); ++J) {
            Shown[J] = Gray[J]*(1-Ink.data_[J][0])+Tone[J];
            if (Level[J] < 0) continue;
            Bright[J] = Level[J]+Push[J];
            Dim[J] = 255-Bright[J];
        }
        const std::array Dimmest{Highest(Dim,W,H,4),Highest(Dim,W,H,10)}, Brightest{Highest(Bright,W,H,4),Highest(Bright,W,H,10)};
        const auto Proven = [&](int J, bool Far) {
            if (Level[J] < 0) return false;
            const float Low = 255-Dimmest[Far][J], High = Brightest[Far][J];
            return Shown[J] < Low-20 || Shown[J] > High+20;
        };

        // 표식을 잘못 놓거나 잘못 잰 것으로 설명되지 않는 만큼 바탕과 다르면 원화다.
        PlaneData Away(Gray.size(),0);
        std::vector<uchar> Kinds(Gray.size(),0), Border(Kinds); // 1 바탕과 조금 다름 · 2 원화 · 3 본 원화 · 4 남길 화소
        for (int Y = 0; Y < H; ++Y) {
            if (Stop.stop_requested()) return;
            const auto* P = Window.constScanLine(Y);
            const auto* Hidden = Skip.constScanLine(Y);
            for (int X = 0; X < W; ++X, P += 4) {
                const auto J = size_t(Y)*W+X;
                if (Level[J] < 0 || Hidden[X]) continue;
                float D = std::abs(Gray[J]-Level[J]);
                // JPEG 은 색을 거칠게 담는다. 색만 조금 다른 것은 바탕으로 본다.
                for (int C = 0; C < 3; ++C) D = std::max(D,std::abs(P[C]-Shade[J][C])-6);
                Away[J] = D;
                const float Noise = 5/std::max(.2f,1-Ink.data_[J][0]);
                const float Step = std::max(Edge[J],EdgeTint[J]), Wide = std::max(Wave[J],WaveTint[J]);
                float Limit = Noise+std::max(std::min(26.f,.5f*Step),.12f*Wide);
                // 망점의 작은 점은 획 안에 통째로 들어가기도 한다. 그런 곳에서는 뚜렷이 옅은 것만 자국으로 본다.
                // 글자를 정확히 아는 표식은 크게 어긋날 일이 없다. 넓게 봐주면 그 자리의 옅은 그늘이 함께 지워진다.
                if (Calm == 1 && !Grounds[size_t(Y/Side)*Across+X/Side].busy_)
                    Limit = std::max({Limit,Noise+.9f*Step,Noise+.27f*std::max(std::abs(Push[J]),std::abs(Tint[J]))});
                Kinds[J] = D > Limit || Proven(int(J),false) ? 2 : D > Noise ? 1 : 0;
                // 두 바탕이 맞닿은 줄의 화소는 다른 쪽 바탕이거나 두 색이 섞인 값이다. 한쪽 색으로 바꾸면 곧은 경계가 톱니가 된다.
                if (Opposite[J] < 0 || D <= Noise || (Gray[J] < Level[J]) != (Opposite[J] < Level[J])) continue;
                for (const auto I : {J, X > 0 ? J-1 : J, X+1 < W ? J+1 : J, Y > 0 ? J-W : J, Y+1 < H ? J+W : J})
                    if (std::abs(Gray[I]-Opposite[J]) < 14) Border[J] = 1;
            }
        }
        // 획 바로 곁에 홀로 떨어져 있고 그 획보다 짙지 않은 조각은 견본에 빠진 표식의 끄트머리다. 여럿이 모여 있으면 망점이다.
        PlaneData Force(Push.size());
        // 되살린 값으로 견주므로 불투명도로 나눈 만큼 커진 짙기를 쓴다.
        for (size_t J = 0; J < Push.size(); ++J) Force[J] = std::abs(Push[J])/std::max(.2f,1-Ink.data_[J][0]);
        const auto Beside = Highest(Force,W,H,4), Nearby = Highest(Force,W,H,10);
        auto Drop = Plane(Window.size());
        std::vector<std::vector<int>> Pieces;
        std::vector<int> Crowd(Grounds.size(),0), Beyond(Grounds.size(),0);
        // 획 하나를 건너는 동안에는 원화의 선도 자국만큼 옅을 수 있다. 확실한 원화에서 이어진 만큼은 남긴다.
        std::vector<int> Queue, Next;
        const auto Around = [&](int J, const auto& Visit) {
            const int X = J%W, Y = J/W;
            for (int V = std::max(0,Y-1); V <= std::min(H-1,Y+1); ++V)
                for (int U = std::max(0,X-1); U <= std::min(W-1,X+1); ++U) Visit(V*W+U);
        };
        // 매끈한 바탕에서 표식 상자에 갇힌 아주 옅은 덩어리는 견본에 빠진 원판이다. 원화의 명암은 상자 안에서 끝나지 않는다.
        // 원화의 선에 닿은 덩어리가 선을 따라 상자 밖으로 이어지지 않도록 짙은 화소 바로 곁은 빼고 묶는다.
        const auto Dark = Highest(Away,W,H,2);
        // 잿빛 표식이 남긴 조각에는 색이 없다. 로고 안에서 끝나는 짧은 색 선은 원화다.
        const auto Tinged = [&](int J) {
            const auto* P = Window.constScanLine(J/W)+4*(J%W);
            const auto& S = Shade[J];
            const float R = P[0]-S[0], G = P[1]-S[1], B = P[2]-S[2];
            const auto& [A,Ir,Ig,Ib] = Ink.data_[J];
            return std::max({R,G,B})-std::min({R,G,B}) > 16 && std::max({Ir,Ig,Ib})-std::min({Ir,Ig,Ib}) <= 6;
        };
        const auto Pale = [&](int J) {
            return Kinds[J] == 2 && Away[J] <= 18 && Dark[J] <= 40 && Grounds[size_t(J/W/Side)*Across+J%W/Side].plain_;
        };
        for (int First = 0; First < int(Kinds.size()); ++First) {
            if (!Pale(First)) continue;
            if ((First & 1023) == 0 && Stop.stop_requested()) return;
            std::vector<int> Part{First};
            Kinds[First] = 5;
            bool Inside = true;
            for (size_t I = 0; I < Part.size(); ++I) {
                const int X = Part[I]%W, Y = Part[I]/W;
                Inside = Inside && Boxed(X,Y);
                Around(Part[I],[&](int J) { if (Pale(J)) { Kinds[J] = 5; Part.push_back(J); } });
            }
            if (Inside && Part.size() >= 30 && std::count_if(Part.begin(),Part.end(),Tinged)*2 <= qsizetype(Part.size())) for (const int J : Part) Drop.scanLine(J/W)[J%W] = 255;
            else for (const int J : Part) Kinds[J] = 6;
        }
        for (auto& Kind : Kinds) if (Kind == 6) Kind = 2;
        for (int First = 0; First < int(Kinds.size()); ++First) {
            if (Kinds[First] != 2) continue;
            if ((First & 1023) == 0 && Stop.stop_requested()) return;
            std::vector<int> Part{First};
            Kinds[First] = 3;
            float Peak = 0;
            for (size_t I = 0; I < Part.size(); ++I) {
                Peak = std::max(Peak,Away[Part[I]]);
                Around(Part[I],[&](int J) { if (Kinds[J] == 2) { Kinds[J] = 3; Part.push_back(J); } });
            }
            if (Part.size() < 4 && Peak <= 60) continue;
            // 질감이 거친 칸은 통째로 바탕을 몰라 여기서 끊긴다. 그런 칸으로 짙게 이어지면 조각이 아니라 원화의 선이다.
            const bool Cut = Peak > 60 && std::any_of(Part.begin(),Part.end(),[&](int J) {
                bool Runs = false;
                if (Away[J] > 60) Around(J,[&](int I) {
                    if (Skip.constScanLine(I/W)[I%W]) return;
                    Runs |= Grounds[size_t(I/W/Side)*Across+I%W/Side].tones_[0].level_ < 0 && std::abs(Gray[I]-Level[J]) > 60;
                    // 옆 칸만 아는 바탕이 이 칸까지 조금 넘어온 것도 조각이 아니다.
                    Runs |= Level[I] >= 0 && std::abs(Level[I]-Level[J]) > 60 && 4*std::abs(Gray[J]-Level[I]) < Away[J];
                });
                return Runs;
            });
            const auto Real = [&](bool Far) {
                const auto Count = std::count_if(Part.begin(),Part.end(),[&](int J) { return Proven(J,Far); });
                return Count >= 3 || Count*4 >= qsizetype(Part.size());
            };
            const bool Art = Real(false);
            float Side1 = 0;
            const bool Alone = !Cut && !Art && Part.size() <= 60 && std::all_of(Part.begin(),Part.end(),[&](int J) {
                Side1 = std::max(Side1,Beside[J]);
                return Close.constScanLine(J/W)[J%W] != 0;
            });
            float Side2 = 0;
            const bool Dot = !Cut && !Real(true) && Part.size() <= 24 && std::all_of(Part.begin(),Part.end(),[&](int J) {
                Side2 = std::max(Side2,Nearby[J]);
                return Wider.constScanLine(J/W)[J%W] != 0;
            });
            const int J0 = Part.front(), Cell = J0/W/Side*Across+J0%W/Side;
            // 매끈한 바탕에서 획 둘레에 갇힌, 획만 한 짙기의 조각은 글자가 다르거나 어긋난 견본이 남긴 것이다.
            // 원화의 선은 이런 울타리 안에서 끝나지 않는다.
            const bool Colorful = std::count_if(Part.begin(),Part.end(),Tinged)*2 > qsizetype(Part.size());
            const bool Misfit = !Cut && !Art && Grounds[Cell].plain_ && Part.size() <= 400 && !Colorful && std::all_of(Part.begin(),Part.end(),[&](int J) {
                return Wider.constScanLine(J/W)[J%W] && Away[J] <= 6+1.1f*Nearby[J];
            });
            if (Part.size() <= 60 && !Misfit && std::any_of(Part.begin(),Part.end(),[&](int J) { return !Wider.constScanLine(J/W)[J%W]; })) ++Beyond[Cell];
            if (Misfit || (!Colorful && Alone && Peak <= 6+1.1f*Side1) || (!Colorful && Dot && Peak <= 6+1.1f*Side2)) {
                ++Crowd[Cell];
                Pieces.push_back(std::move(Part));
                continue;
            }
            for (const int J : Part) Kinds[J] = 4;
            Queue.insert(Queue.end(),Part.begin(),Part.end());
        }
        for (const auto& Part : Pieces) {
            const int U = Part.front()%W/Side, V = Part.front()/W/Side;
            const auto& G = Grounds[size_t(V)*Across+U];
            int Count = 0, Out = 0;
            for (int Y = std::max(0,V-2); Y <= std::min(Down-1,V+2); ++Y)
                for (int X = std::max(0,U-2); X <= std::min(Across-1,U+2); ++X) {
                    if (std::abs(Y-V) < 2 && std::abs(X-U) < 2) Count += Crowd[size_t(Y)*Across+X];
                    Out += Beyond[size_t(Y)*Across+X];
                }
            // 망점은 표식 바깥으로도 이어진다. 매끈한 바탕에서 표식 자리에만 모여 있으면 견본이 남긴 조각이다.
            if (G.plain_ ? Out < 4 : Count <= 6 && !G.busy_) {
                for (const int J : Part) Drop.scanLine(J/W)[J%W] = 255;
                continue;
            }
            for (const int J : Part) Kinds[J] = 4;
            Queue.insert(Queue.end(),Part.begin(),Part.end());
        }
        for (int Step = 0; Step < Follow && !Queue.empty(); ++Step, Queue.swap(Next), Next.clear())
            for (const int I : Queue)
                Around(I,[&](int J) { if (Kinds[J] == 1) { Kinds[J] = 4; Next.push_back(J); } });
        auto Keep = Plane(Window.size());
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X) if (Kinds[size_t(Y)*W+X] == 4) Keep.scanLine(Y)[X] = 255;
        Keep = Expand(Keep,1,1);
        Drop = Expand(Drop,1,1);
        for (int Y = 0; Y < H; ++Y) {
            auto* P = Window.scanLine(Y);
            const auto *Near = Close.constScanLine(Y), *Hidden = Skip.constScanLine(Y), *Held = Keep.constScanLine(Y), *Stray = Drop.constScanLine(Y);
            for (int X = 0; X < W; ++X, P += 4) {
                const auto J = size_t(Y)*W+X;
                if ((!Near[X] && !Stray[X]) || Hidden[X] || Held[X] || Level[J] < 0 || Border[J]) continue;
                for (int C = 0; C < 3; ++C) P[C] = Byte(Shade[J][C]);
            }
        }
    }

    // 뚜렷한 원화로 보아 남기려던 화소 가운데 표식의 윤곽만 따라가는 덩어리를 뺀다. 글자처럼 획이 빽빽한 칸에서는 무엇이든
    // 윤곽을 따라가는 것처럼 보이므로 건드리지 않는다.
    static void Release(QImage& Art, const QImage& Near, QRect Cell)
    {
        const int W = Cell.width();
        int Dense = 0;
        for (int Y = Cell.top(); Y <= Cell.bottom(); ++Y)
            for (int X = Cell.left(); X <= Cell.right(); ++X) Dense += Near.constScanLine(Y)[X] != 0;
        if (Dense*3 > W*Cell.height()) return;
        std::vector<bool> Done(size_t(W)*Cell.height());
        std::vector<QPoint> Part;
        for (int Y = Cell.top(); Y <= Cell.bottom(); ++Y)
            for (int X = Cell.left(); X <= Cell.right(); ++X) {
                const auto Visit = [&](int U, int V) {
                    if (!Cell.contains(U,V) || !Art.constScanLine(V)[U]) return;
                    const auto I = size_t(V-Cell.top())*W+U-Cell.left();
                    if (Done[I]) return;
                    Done[I] = true;
                    Part.push_back({U,V});
                };
                Part.clear();
                Visit(X,Y);
                int Along = 0;
                for (size_t I = 0; I < Part.size(); ++I) {
                    const auto P = Part[I];
                    Along += Near.constScanLine(P.y())[P.x()] != 0;
                    for (int V = -1; V <= 1; ++V)
                        for (int U = -1; U <= 1; ++U) Visit(P.x()+U,P.y()+V);
                }
                if (Along*20 < int(Part.size())*17) continue;
                for (const auto P : Part) Art.scanLine(P.y())[P.x()] = 0;
            }
    }

    QImage Visible(const QImage& Window, const Layer& Ink, const QImage& Skip, QImage& Art, std::stop_token Stop)
    {
        constexpr int Side = 40;
        const int W = Window.width(), H = Window.height();
        PlaneData Gray(size_t(W)*H);
        Colors Known(Gray.size());
        for (int Y = 0; Y < H; ++Y) {
            const auto *P = Window.constScanLine(Y), *Hidden = Skip.constScanLine(Y);
            for (int X = 0; X < W; ++X, P += 4) {
                const auto J = size_t(Y)*W+X;
                Gray[J] = .299f*P[0]+.587f*P[1]+.114f*P[2];
                if (!Hidden[X]) Known[J] = {Gray[J],1,0};
            }
        }
        // 이 바탕에서 표식이 남길 수 있는 윤곽
        const auto Base = Average(Known,Window.size(),10);
        PlaneData Push(Gray.size());
        for (size_t J = 0; J < Push.size(); ++J) {
            const auto& [A,R,G,B] = Ink.data_[J];
            if (A > 0) Push[J] = .299f*R+.587f*G+.114f*B-A*(Base[J][1] > .01f ? Base[J][0]/Base[J][1] : Gray[J]);
        }
        const auto Wanted = Slopes(std::move(Push),W,H), Seen = Slopes(Gray,W,H);
        const auto Length = [](const std::array<float,2>& V) { return std::sqrt(V[0]*V[0]+V[1]*V[1]); };
        std::vector<float> Strong;
        for (const auto& V : Wanted) if (const float L = Length(V); L > .8f) Strong.push_back(L);
        if (Strong.size() < 30) return {};
        std::nth_element(Strong.begin(),Strong.begin()+Strong.size()*9/10,Strong.end());
        const float Least = std::max(1.2f,.3f*Strong[Strong.size()*9/10]);
        // 법선 방향으로 가장 센 화소만 남긴다.
        struct Point { int x_, y_; float nx_, ny_, weight_; bool rim_; };
        std::vector<Point> Points;
        auto Line = Plane(Window.size());
        for (int Y = 2; Y < H-2; ++Y)
            for (int X = 2; X < W-2; ++X) {
                const auto& V = Wanted[size_t(Y)*W+X];
                const float L = Length(V);
                if (L < Least || Skip.constScanLine(Y)[X]) continue;
                const float Nx = V[0]/L, Ny = V[1]/L;
                const int Dx = int(std::lround(Nx)), Dy = int(std::lround(Ny));
                if (L < Length(Wanted[size_t(Y+Dy)*W+X+Dx]) || L <= Length(Wanted[size_t(Y-Dy)*W+X-Dx])) continue;
                // 표식의 바깥 테두리. 견본의 폭이 어긋난 흠은 여기에만 남으므로 안쪽 획과 섞어 세면 묻힌다.
                bool Rim = false;
                for (const int I : {-4,-3,3,4}) {
                    const int U = std::clamp(X+int(std::lround(I*Nx)),0,W-1), V = std::clamp(Y+int(std::lround(I*Ny)),0,H-1);
                    Rim |= Ink.data_[size_t(V)*W+U][0] < .02f;
                }
                Points.push_back({X,Y,Nx,Ny,L,Rim});
                Line.scanLine(Y)[X] = 255;
            }
        if (Points.size() < 30 || Stop.stop_requested()) return {};
        // 원화가 복잡할수록 같은 자국이 덜 보인다. 윤곽에서 떨어진 둘레의 기울기로 잰다.
        const auto Near = Expand(Line,2,2);
        Colors Busy(Gray.size());
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X)
                if (const auto J = size_t(Y)*W+X; !Near.constScanLine(Y)[X] && !Skip.constScanLine(Y)[X])
                    Busy[J] = {std::pow(std::min(40.f,Length(Seen[J])),2.f),1,0};
        const auto Tight = Average(Busy,Window.size(),8), Loose = Average(Busy,Window.size(),24);
        const auto Mask = [&](size_t J) {
            const auto& V = Tight[J][1] > .12f ? Tight[J] : Loose[J];
            // 움직이며 더하고 뺀 합은 반올림 때문에 0 아래로 살짝 내려갈 수 있다.
            return V[1] > 0 ? std::sqrt(std::max(0.f,V[0])/V[1]) : 0.f;
        };
        const int Across = (W+Side-1)/Side, Down = (H+Side-1)/Side;
        struct Cell { double sum_ = 0, weight_ = 0, ridge_ = 0; int count_ = 0; };
        // 안쪽 획은 큰 칸에, 가늘게 이어지는 바깥 테두리는 그 반 칸에 세고, 마지막 하나에 전체를 모은다.
        const int Fine = (W+Side/2-1)/(Side/2), Rows = (H+Side/2-1)/(Side/2);
        const auto Inner = size_t(Across)*Down;
        const auto Spot = [&](const Point& P) {
            return P.rim_ ? Inner+size_t(P.y_/(Side/2))*Fine+P.x_/(Side/2) : size_t(P.y_/Side)*Across+P.x_/Side;
        };
        const auto Score = [&](int Dx, int Dy) {
            std::vector<Cell> Cells(Inner+size_t(Fine)*Rows+1);
            for (const auto& P : Points) {
                float Sum = 0, Ridge = 0;
                bool Inside = true;
                for (int I = -1; I <= 1 && Inside; ++I) {
                    const int X = P.x_+Dx+int(std::lround(I*P.nx_)), Y = P.y_+Dy+int(std::lround(I*P.ny_));
                    Inside = X > 0 && Y > 0 && X < W-1 && Y < H-1 && !Skip.constScanLine(Y)[X];
                    if (Inside) Sum += Seen[size_t(Y)*W+X][0]*P.nx_+Seen[size_t(Y)*W+X][1]*P.ny_;
                }
                if (!Inside) continue;
                for (int I = -4; I <= 4 && Inside; ++I) {
                    if (std::abs(I) == 2) continue;
                    const int X = std::clamp(P.x_+Dx+int(std::lround(I*P.nx_)),0,W-1), Y = std::clamp(P.y_+Dy+int(std::lround(I*P.ny_)),0,H-1);
                    Ridge += Gray[size_t(Y)*W+X]*(std::abs(I) < 2 ? 1/3.f : -1/4.f);
                }
                const float Hide = 1+1.5f*Mask(size_t(P.y_+Dy)*W+P.x_+Dx);
                const float R = std::clamp(Sum/3/Hide,-1.f,1.f), T = std::clamp(Ridge/3/Hide,-1.f,1.f);
                for (auto* C : {&Cells[Spot(P)],&Cells.back()}) {
                    C->sum_ += R*P.weight_;
                    C->ridge_ += T*P.weight_;
                    C->weight_ += P.weight_;
                    ++C->count_;
                }
            }
            return Cells;
        };
        const auto Here = Score(0,0);
        std::vector<std::array<double,2>> Null(Here.size());
        int Shifts = 0;
        for (const int R : {10,14})
            for (const auto D : {QPoint(1,0),QPoint(-1,0),QPoint(0,1),QPoint(0,-1),QPoint(1,1),QPoint(-1,-1),QPoint(1,-1),QPoint(-1,1)}) {
                if (Stop.stop_requested()) return {};
                const auto Moved = Score(D.x()*R,D.y()*R);
                for (size_t I = 0; I < Null.size(); ++I)
                    if (Moved[I].weight_ > 0) {
                        Null[I][0] += std::pow(Moved[I].sum_/Moved[I].weight_,2);
                        Null[I][1] += std::pow(Moved[I].ridge_/Moved[I].weight_,2);
                    }
                ++Shifts;
            }
        // 칸 하나에서는 우연히 닮을 때가 있어 높게, 표식 전체가 닮았으면 그보다 낮게 본다. 눈으로 매긴 등급에 맞춘 값이다.
        const auto Seems = [&](size_t I, double Least, double Times, bool Ridge = false) {
            if (Here[I].count_ < (I < Inner ? 20 : 8)) return false;
            const double Value = std::abs((Ridge ? Here[I].ridge_ : Here[I].sum_)/Here[I].weight_), Usual = std::sqrt(Null[I][Ridge]/Shifts);
            return Value >= Least && Value >= Times*std::max(.03,Usual);
        };
        const bool Whole = Seems(Here.size()-1,.1,3);
        // 견본의 폭이 어긋나면 가는 줄만 남는다. 줄의 양쪽 경사는 서로 지우므로 줄 자체의 밝기로 따로 본다.
        std::vector<uchar> Marked(Here.size(),0); // 1 윤곽 · 2 가는 줄
        for (size_t I = 0; I+1 < Marked.size(); ++I)
            Marked[I] = Seems(I,I < Inner ? .3 : .25,3,true) ? 2 : Seems(I,Whole ? .2 : .3,3) ? 1 : 0;
        // 테두리는 이어진 선이다. 걸린 칸의 옆 칸은 조금 덜 뚜렷해도 같은 줄로 본다.
        for (bool Grown = true; Grown;) {
            Grown = false;
            for (size_t I = Inner; I+1 < Marked.size(); ++I) {
                if (Marked[I] || !Seems(I,.15,1.8,true)) continue;
                const int U = int((I-Inner)%Fine), V = int((I-Inner)/Fine);
                for (int Y = std::max(0,V-1); Y <= std::min(Rows-1,V+1); ++Y)
                    for (int X = std::max(0,U-1); X <= std::min(Fine-1,U+1); ++X) Marked[I] |= Marked[Inner+size_t(Y)*Fine+X] & 2;
                Grown |= Marked[I] != 0;
            }
        }
        QImage Out;
        for (const auto& P : Points) {
            const auto Kind = Marked[Spot(P)];
            if (!Kind) continue;
            if (Out.isNull()) Out = Plane(Window.size());
            Out.scanLine(P.y_)[P.x_] = Kind == 2 ? 255 : 128;
        }
        for (size_t I = 0; I+1 < Marked.size(); ++I) {
            if (Marked[I] != 2) continue;
            const int Size = I < Inner ? Side : Side/2, Columns = I < Inner ? Across : Fine;
            const int At = int(I < Inner ? I : I-Inner);
            const int Rest = (Side-Size)/2;
            Release(Art,Near,QRect(At%Columns*Size,At/Columns*Size,Size,Size).adjusted(-Rest,-Rest,Rest,Rest).intersected(Window.rect()));
        }
        return Out;
    }

    QImage Misfit(const QImage& Window, const Layer& Ink, const QImage& Skip, std::stop_token Stop)
    {
        constexpr int Side = 12;
        const int W = Window.width(), H = Window.height();
        if (Ink.size_ != Window.size() || Skip.size() != Window.size() || W < 32 || H < 32) return {};
        PlaneData Gray(size_t(W)*H), Push(Gray.size());
        Colors Known(Gray.size());
        for (int Y = 0; Y < H; ++Y) {
            const auto *P = Window.constScanLine(Y), *Hidden = Skip.constScanLine(Y);
            for (int X = 0; X < W; ++X, P += 4) {
                const auto J = size_t(Y)*W+X;
                Gray[J] = .299f*P[0]+.587f*P[1]+.114f*P[2];
                if (!Hidden[X]) Known[J] = {Gray[J],1,0};
            }
        }
        const auto Base = Average(Known,Window.size(),10);
        for (size_t J = 0; J < Push.size(); ++J) {
            const auto& [A,R,G,B] = Ink.data_[J];
            if (A > 0) Push[J] = (.299f*R+.587f*G+.114f*B-A*(Base[J][1] > .01f ? Base[J][0]/Base[J][1] : Gray[J]))/std::max(.14f,1-A);
        }
        const auto Wanted = Slopes(std::move(Push),W,H), Seen = Slopes(Gray,W,H);
        const int Across = (W+Side-1)/Side, Down = (H+Side-1)/Side;
        struct Cell { double sum_ = 0, all_ = 0; int count_ = 0; };
        // 견본의 경사에 남은 경사를 투영한다. 맞는 견본은 0, 그 자리에 없는 획을 뺐으면 -1 에 가깝다.
        // 원화의 짙은 선 하나가 칸 전체를 좌우하지 않도록 화소마다 자른다. 번호가 칸 경계에 걸리지 않도록 반 칸씩 겹쳐 본다.
        const auto Project = [&](int Dx, int Dy) {
            std::vector<Cell> Tiles(size_t(Across)*Down), Cells(Tiles.size());
            for (int Y = 2; Y < H-2; ++Y) {
                const auto* Hidden = Skip.constScanLine(Y);
                for (int X = 2; X < W-2; ++X) {
                    const auto& V = Wanted[size_t(Y)*W+X];
                    const float L = V[0]*V[0]+V[1]*V[1];
                    if (L < 2.25f || Hidden[X]) continue;
                    const int U = std::clamp(X+Dx,2,W-3), T = std::clamp(Y+Dy,2,H-3);
                    if (Skip.constScanLine(T)[U]) continue;
                    const auto& G = Seen[size_t(T)*W+U];
                    const float Length = std::sqrt(L);
                    auto& C = Tiles[size_t(Y/Side)*Across+X/Side];
                    C.sum_ += Length*std::clamp((G[0]*V[0]+G[1]*V[1])/L,-1.5f,1.5f);
                    C.all_ += Length;
                    ++C.count_;
                }
            }
            for (int V = 0; V+1 < Down; ++V)
                for (int U = 0; U+1 < Across; ++U)
                    for (const int I : {0,1,Across,Across+1}) {
                        const auto& From = Tiles[size_t(V)*Across+U+I];
                        auto& To = Cells[size_t(V)*Across+U];
                        To.sum_ += From.sum_; To.all_ += From.all_; To.count_ += From.count_;
                    }
            return Cells;
        };
        const auto Here = Project(0,0);
        // 판마다 다른 것은 글자뿐이다. 그림 칸의 가는 선은 글자의 테두리보다 훨씬 옅다.
        std::vector<float> Lengths;
        for (const auto& V : Wanted) if (const float L = V[0]*V[0]+V[1]*V[1]; L >= 2.25f) Lengths.push_back(std::sqrt(L));
        if (Lengths.size() < 60) return {};
        std::nth_element(Lengths.begin(),Lengths.begin()+Lengths.size()*9/10,Lengths.end());
        const double Letter = .42*Lengths[Lengths.size()*9/10];
        std::vector<double> Null(Here.size());
        int Shifts = 0;
        for (const int R : {7,10,14})
            for (const auto D : {QPoint(1,0),QPoint(-1,0),QPoint(0,1),QPoint(0,-1),QPoint(1,1),QPoint(-1,-1),QPoint(1,-1),QPoint(-1,1)}) {
                if (Stop.stop_requested()) return {};
                const auto Moved = Project(D.x()*R,D.y()*R);
                for (size_t I = 0; I < Null.size(); ++I) if (Moved[I].all_ > 0) Null[I] += std::pow(Moved[I].sum_/Moved[I].all_,2);
                ++Shifts;
            }
        QImage Out;
        for (size_t I = 0; I < Here.size(); ++I) {
            if (Here[I].count_ < 60 || Here[I].all_ < Letter*Here[I].count_) continue;
            // 제 화에서 배운 표식 37장의 4,100칸에서 이 문턱에 걸린 것은 한 칸이다.
            const double Value = -Here[I].sum_/Here[I].all_;
            if (Value < .2 || Value < 3.5*std::max(.03,std::sqrt(Null[I]/Shifts))) continue;
            if (Out.isNull()) Out = Plane(Window.size());
            const QRect Area = QRect(int(I%Across)*Side,int(I/Across)*Side,2*Side,2*Side).intersected(Window.rect());
            for (int Y = Area.top(); Y <= Area.bottom(); ++Y)
                for (int X = Area.left(); X <= Area.right(); ++X) if (Ink.data_[size_t(Y)*W+X][0] > .02f) Out.scanLine(Y)[X] = 255;
        }
        return Out;
    }

    QImage Firm(const QImage& Window, const Layer& Ink, const QImage& Skip, std::stop_token Stop)
    {
        constexpr int Reach = 12;
        const int W = Window.width(), H = Window.height();
        auto Out = Plane(Window.size());
        PlaneData Gray(size_t(W)*H), Middle(Gray.size(),-1);
        std::vector<uchar> Level(Gray.size());
        for (int Y = 0; Y < H; ++Y) {
            const auto* P = Window.constScanLine(Y);
            for (int X = 0; X < W; ++X, P += 4) {
                const auto J = size_t(Y)*W+X;
                Gray[J] = .299f*P[0]+.587f*P[1]+.114f*P[2];
                Level[J] = Byte(Gray[J]);
            }
        }
        for (int Y = 0; Y < H; ++Y) {
            if (Stop.stop_requested()) return Out;
            std::array<int,256> Counts{};
            int Total = 0;
            const auto Column = [&](int X, int Sign) {
                if (X < 0 || X >= W) return;
                for (int V = std::max(0,Y-Reach); V <= std::min(H-1,Y+Reach); ++V)
                    if (!Skip.constScanLine(V)[X]) { Counts[Level[size_t(V)*W+X]] += Sign; Total += Sign; }
            };
            for (int X = 0; X < Reach; ++X) Column(X,1);
            for (int X = 0; X < W; ++X) {
                Column(X+Reach,1);
                Column(X-Reach-1,-1);
                if (Total < 60) continue;
                int L = 0;
                for (int Sum = Counts[0]; Sum*2 < Total; Sum += Counts[L]) ++L;
                Middle[size_t(Y)*W+X] = float(L);
            }
        }
        PlaneData Push(Gray.size());
        Colors Loose(Gray.size());
        for (size_t J = 0; J < Push.size(); ++J) {
            const auto& [A,R,G,B] = Ink.data_[J];
            const float Base = Middle[J] < 0 ? Gray[J] : Middle[J];
            if (A > 0) Push[J] = .299f*R+.587f*G+.114f*B-A*Base;
            Loose[J] = {std::min(30.f,std::abs(Gray[J]-Base)),1,0};
        }
        const auto Step = Range(Push,W,H,1);
        const auto Texture = Average(Loose,Window.size(),Reach);
        const auto Excess = [&](size_t J) {
            const float Limit = 12+2.5f*(Texture[J][1] > 0 ? Texture[J][0]/Texture[J][1] : 0)+std::max(.9f*Step[J],.35f*std::abs(Push[J]));
            return std::abs(Gray[J]-Middle[J])/std::min(90.f,Limit);
        };
        std::vector<int> Queue;
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X) {
                const auto J = size_t(Y)*W+X;
                if (Skip.constScanLine(Y)[X] || Middle[J] < 0 || Excess(J) < 1) continue;
                Out.scanLine(Y)[X] = 255;
                Queue.push_back(int(J));
            }
        // 선의 흐린 가장자리까지 이어서 남긴다.
        for (size_t I = 0; I < Queue.size(); ++I) {
            const int X = Queue[I]%W, Y = Queue[I]/W;
            for (int V = std::max(0,Y-1); V <= std::min(H-1,Y+1); ++V)
                for (int U = std::max(0,X-1); U <= std::min(W-1,X+1); ++U) {
                    const auto J = size_t(V)*W+U;
                    if (Out.constScanLine(V)[U] || Skip.constScanLine(V)[U] || Middle[J] < 0 || Excess(J) < .6f) continue;
                    Out.scanLine(V)[U] = 255;
                    Queue.push_back(int(J));
                }
        }
        return Expand(Out,1,1);
    }

    int FillFlat(QImage& Window, const Layer& Ink, const QImage& Art, QImage& Holes, std::stop_token Stop, const QImage& Drawn)
    {
        constexpr int Side = 12;
        const int W = Window.width(), H = Window.height();
        const auto Source = Window.copy();
        const auto Hidden = Holes.copy();
        // 구멍에 바로 붙은 두 화소. 여기에 바탕과 다른 것이 있으면 원화의 선이 구멍으로 들어가는 것이다.
        const auto Border = Expand(Hidden,2,2);
        const auto Beside = Drawn.size() == Window.size() ? Expand(Drawn,2,2) : QImage();
        int Filled = 0;
        for (int V = 0; V < H; V += Side)
            for (int U = 0; U < W; U += Side) {
                if (Stop.stop_requested()) return Filled;
                const QRect Cell = QRect(U,V,Side,Side).intersected(Window.rect());
                bool Any = false;
                for (int Y = Cell.top(); Y <= Cell.bottom() && !Any; ++Y) {
                    const auto* Row = Hidden.constScanLine(Y);
                    Any = std::any_of(Row+Cell.left(),Row+Cell.right()+1,[](uchar Value) { return Value != 0; });
                }
                if (!Any) continue;
                // 구멍을 건너 이어지는 원화의 선이 지나면 한 색으로 덮지 않는다.
                bool Crossed = false;
                for (int Y = Cell.top(); Y <= Cell.bottom() && !Crossed; ++Y)
                    for (int X = Cell.left(); X <= Cell.right(); ++X) Crossed |= Hidden.constScanLine(Y)[X] && Art.constScanLine(Y)[X];
                if (Crossed) continue;
                for (const int R : {20,40}) {
                    const auto Area = Cell.adjusted(-R,-R,R,R).intersected(Window.rect());
                    std::array<std::array<int,256>,3> Counts{};
                    int Total = 0;
                    // 획 밑에서 되살린 값은 표식의 자국일 수 있어 바탕을 재는 데 쓰지 않는다.
                    const auto Known = [&](const auto& Visit) {
                        for (int Y = Area.top(); Y <= Area.bottom(); ++Y) {
                            const auto *Skip = Hidden.constScanLine(Y), *P = Source.constScanLine(Y), *Held = Art.constScanLine(Y);
                            for (int X = Area.left(); X <= Area.right(); ++X)
                                if (!Skip[X] && (Held[X] || Ink.data_[size_t(Y)*W+X][0] < .3f)) Visit(P+4*X,X,Y);
                        }
                    };
                    Known([&](const uchar* P, int, int) { ++Total; for (int C = 0; C < 3; ++C) ++Counts[C][P[C]]; });
                    if (Total < 250) continue;
                    int Mid[3]{};
                    for (int C = 0; C < 3; ++C)
                        for (int Sum = Counts[C][0]; Sum*2 < Total; Sum += Counts[C][Mid[C]]) ++Mid[C];
                    const auto Off = [&](const uchar* P) { return std::max({std::abs(P[0]-Mid[0]),std::abs(P[1]-Mid[1]),std::abs(P[2]-Mid[2])}); };
                    // 대사 한 줄이 지나면 짙은 획만으로도 바탕이 고르지 않아 보인다. 획과 그 번짐을 빼고 남은 종이만 본다.
                    QImage Letters;
                    if (!Beside.isNull()) {
                        Letters = Plane(Area.size());
                        for (int Y = Area.top(); Y <= Area.bottom(); ++Y)
                            for (int X = Area.left(); X <= Area.right(); ++X)
                                if (!Hidden.constScanLine(Y)[X] && Off(Source.constScanLine(Y)+4*X) > 60) Letters.scanLine(Y-Area.y())[X-Area.x()] = 255;
                        Letters = Expand(Letters,2,2);
                        Total = 0;
                        Known([&](const uchar*, int X, int Y) { Total += !Letters.constScanLine(Y-Area.y())[X-Area.x()]; });
                        if (Total < 250) continue;
                    }
                    int Same = 0, Lines = 0;
                    double Mean[3]{};
                    const auto Rim = Cell.adjusted(-6,-6,6,6);
                    Known([&](const uchar* P, int X, int Y) {
                        const int D = Off(P);
                        if (!Beside.isNull() && Beside.constScanLine(Y)[X]) return;
                        if (!Letters.isNull() && Letters.constScanLine(Y-Area.y())[X-Area.x()]) {
                            Lines += D > 14 && Rim.contains(X,Y) && Border.constScanLine(Y)[X];
                            return;
                        }
                        if (D < 8) { ++Same; for (int C = 0; C < 3; ++C) Mean[C] += P[C]; }
                        Lines += D > 14 && Rim.contains(X,Y) && Border.constScanLine(Y)[X];
                    });
                    if (Same*100 < Total*93 || Lines > 1) break;
                    for (int Y = Cell.top(); Y <= Cell.bottom(); ++Y) {
                        auto *P = Window.scanLine(Y)+4*Cell.left(), *Row = Holes.scanLine(Y);
                        for (int X = Cell.left(); X <= Cell.right(); ++X, P += 4) {
                            if (!Row[X]) continue;
                            for (int C = 0; C < 3; ++C) P[C] = Byte(Mean[C]/Same);
                            Row[X] = 0;
                            ++Filled;
                        }
                    }
                    break;
                }
            }
        return Filled;
    }
}
}
