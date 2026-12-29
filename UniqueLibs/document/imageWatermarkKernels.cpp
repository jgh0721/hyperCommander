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
#include <bit>
#include <numbers>

namespace hc::document::watermark
{
namespace detail
{
    namespace
    {
        // 소벨의 정수 차분을 보관해 장당 두 실수 배열을 만들지 않는다.
        // 방향을 8비트로 먼저 양자화하면 약한 획의 판정 경계가 달라진다.
        struct Vector
        {
            short x_, y_;
            struct Unit { float x_, y_; };
            Unit Direction() const
            {
                const float X = x_*.25f, Y = y_*.25f;
                const float Length = std::sqrt(X*X+Y*Y)+.001f;
                const float K = std::min(1.f,Length/6.f)/Length;
                return {X*K,Y*K};
            }
        };
        struct Field
        {
            QSize size_;
            std::vector<Vector> data_;
        };
        struct Sum { float x_ = 0, y_ = 0; int count_ = 0; };

        int Reflect(int I, int Size)
        {
            return I < 0 ? -I : I < Size ? I : 2*Size-2-I;
        }

        Field Direction(const QImage& Gray, QSize Size, std::stop_token Stop)
        {
            const auto Input = Reduce(Gray,Size,Stop);
            if (Input.isNull()) throw std::bad_alloc();
            const int W = Size.width(), H = Size.height();
            auto Blur = Plane(Size);
            // 표준편차 0.8의 가우시안을 256분율로 양자화한다. 중간 결과에
            // 반올림을 넣으면 압축 잡음 수준의 기울기 방향이 뒤집힐 수 있다.
            std::vector<quint16> Temp(W*H);
            for (int Y = 0; Y < H; ++Y) {
                const auto* Row = Input.constScanLine(Y);
                auto* D = Temp.data()+Y*W;
                for (int X = 0; X < W; ++X)
                    D[X] = 6*(Row[Reflect(X-2,W)]+Row[Reflect(X+2,W)]) +
                        58*(Row[Reflect(X-1,W)]+Row[Reflect(X+1,W)]) + 128*Row[X];
            }
            for (int Y = 0; Y < H; ++Y) {
                const auto At = [&](int Delta) { return Temp.data()+Reflect(Y+Delta,H)*W; };
                const auto *A = At(-2), *B = At(-1), *C = At(0), *D = At(1), *E = At(2);
                auto* Out = Blur.scanLine(Y);
                for (int X = 0; X < W; ++X)
                    Out[X] = uchar((6*(A[X]+E[X])+58*(B[X]+D[X])+128*C[X]+32768)>>16);
            }
            Field F{Size, std::vector<Vector>(W*H)};
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return {};
                const auto *A = Blur.constScanLine(Reflect(Y-1,H)), *B = Blur.constScanLine(Y);
                const auto *C = Blur.constScanLine(Reflect(Y+1,H));
                for (int X = 0; X < W; ++X) {
                    const int L = Reflect(X-1,W), R = Reflect(X+1,W);
                    const int Dx = A[R]-A[L]+2*(B[R]-B[L])+C[R]-C[L];
                    const int Dy = C[L]-A[L]+2*(C[X]-A[X])+C[R]-A[R];
                    F.data_[Y*W+X] = {short(Dx),short(Dy)};
                }
            }
            return F;
        }

        QImage CloseGaps(const QImage& Mask, int X, int Y)
        {
            auto D = Expand(Mask,X,Y);
            D.invertPixels();
            auto E = Expand(D,X,Y);
            E.invertPixels();
            return E;
        }

        template<class Visitor>
        void Components(QImage Mask, Visitor Visit, std::stop_token Stop)
        {
            const int W = Mask.width(), H = Mask.height();
            std::vector<QPoint> Points;
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return;
                auto* Row = Mask.scanLine(Y);
                for (int X = 0; X < W; ++X) {
                    if (!Row[X]) continue;
                    Row[X] = 0;
                    Points.clear();
                    Points.emplace_back(X,Y);
                    for (size_t K = 0; K < Points.size(); ++K) {
                        const int I = Points[K].x(), J = Points[K].y();
                        for (int V = std::max(0,J-1); V <= std::min(H-1,J+1); ++V) {
                            auto* Near = Mask.scanLine(V);
                            for (int U = std::max(0,I-1); U <= std::min(W-1,I+1); ++U) {
                                if (Near[U]) { Near[U] = 0; Points.emplace_back(U,V); }
                            }
                        }
                    }
                    Visit(Points);
                }
            }
        }

        // 굵고 촘촘한 글줄은 윗변과 아랫변이 40화소 넘게 이어져 가로 직선처럼 보인다. 칸 테두리 둘레의 뚜렷한 화소는
        // 거의 모두 한 방향이므로(90%가 .24 아래), 둘레에서 방향이 다른 화소의 비율이 높은 조각은 글줄로 보고 남긴다.
        // 세로로 긴 칸 테두리는 배경 무늬와 이어지면 비율이 높아지므로 세로 직선에는 쓰지 않는다.
        QImage DropTextRows(const QImage& Runs, const QImage& Strong, const QImage& Flat, std::stop_token Stop)
        {
            constexpr int RadiusX = 4, RadiusY = 8;
            constexpr double CrossRatio = .3;
            const int W = Runs.width(), H = Runs.height();
            // 누적합의 앞은 뚜렷한 화소 수, 뒤는 그 가운데 가로가 아닌 화소 수다.
            std::vector<std::array<int,2>> Total(size_t(W+1)*(H+1));
            for (int Y = 0; Y < H; ++Y) {
                const auto *S = Strong.constScanLine(Y), *F = Flat.constScanLine(Y);
                int All = 0, Cross = 0;
                for (int X = 0; X < W; ++X) {
                    All += S[X] != 0;
                    Cross += S[X] && !F[X];
                    const auto& Above = Total[size_t(Y)*(W+1)+X+1];
                    Total[size_t(Y+1)*(W+1)+X+1] = {Above[0]+All,Above[1]+Cross};
                }
            }
            auto Out = Plane(Runs.size());
            Components(Runs,[&](const std::vector<QPoint>& Points) {
                double Ratio = 0;
                for (const auto& P : Points) {
                    const size_t X0 = std::max(0,P.x()-RadiusX), X1 = std::min(W,P.x()+RadiusX+1);
                    const size_t Y0 = std::max(0,P.y()-RadiusY)*size_t(W+1), Y1 = std::min(H,P.y()+RadiusY+1)*size_t(W+1);
                    const auto Count = [&](int I) { return Total[Y1+X1][I]-Total[Y0+X1][I]-Total[Y1+X0][I]+Total[Y0+X0][I]; };
                    Ratio += double(Count(1))/std::max(1,Count(0));
                }
                if (Ratio >= CrossRatio*Points.size()) return;
                for (const auto& P : Points) Out.scanLine(P.y())[P.x()] = 255;
            },Stop);
            return Out;
        }

        QImage Lines(const QImage& A, const QImage& B, const QImage& Strong, std::stop_token Stop)
        {
            auto Out = Plane(A.size());
            // 가로 직선을 먼저 찾아 글줄을 거른 뒤 같은 그림에 세로 직선을 더한다.
            for (int Axis : {0,1}) {
                const auto Mask = Axis ? CloseGaps(B,0,1) : CloseGaps(A,1,0);
                const int W = Axis ? Mask.height() : Mask.width(), H = Axis ? Mask.width() : Mask.height();
                const auto Pitch = Axis ? Mask.bytesPerLine() : 1;
                for (int Y = 0; Y < H; ++Y) {
                    const auto* Row = Axis ? Mask.constBits()+Y : Mask.constScanLine(Y);
                    auto* Dest = Axis ? Out.bits()+Y : Out.scanLine(Y);
                    int First = 0;
                    for (int X = 0; X <= W; ++X) {
                        if (X < W && Row[X*Pitch]) continue;
                        // 칸선과 접힌 자국은 보통 글자의 직선 구간보다 훨씬 길다.
                        // 짝수 길이 구조 요소의 중심은 오른쪽 가운데다.
                        if (X-First >= 40 || (!First && X >= 20) || (X == W && X-First >= 21))
                            for (int I = First ? First+1 : 0; I <= X && I < W; ++I) Dest[I*Pitch] = 255;
                        First = X+1;
                    }
                }
                if (!Axis) Out = DropTextRows(Out,Strong,A,Stop);
            }
            return Expand(Out,3,3);
        }

        void Analyse(const std::vector<Sample>& Book, QSize Page, const std::vector<Field>& Fields, QSize Size, double Ratio, int Anchor, int Mode,
            QList<Seed>& Result, std::stop_token Stop)
        {
            const int W = Size.width(), H = Size.height(), N = int(Fields.size());
            std::vector<Sum> Sums(W*H);
            std::array<QPoint,24> Origins;
            for (int I = 0; I < N; ++I) {
                if (Stop.stop_requested()) return;
                const auto& F = Fields[I];
                const auto OffsetHere = (Offset(Size,Anchor)-Offset(F.size_,Anchor)).toPoint();
                Origins[I] = OffsetHere;
                const auto Clip = QRect(OffsetHere,F.size_).intersected(QRect({},Size));
                for (int Y = Clip.top(); Y <= Clip.bottom(); ++Y) {
                    const auto* Src = F.data_.data()+(Y-OffsetHere.y())*F.size_.width()+Clip.left()-OffsetHere.x();
                    auto* D = Sums.data()+Y*W+Clip.left();
                    for (int X = 0; X < Clip.width(); ++X) {
                        const auto U = Src[X].Direction();
                        D[X].x_ += U.x_;
                        D[X].y_ += U.y_;
                        ++D[X].count_;
                    }
                }
            }
            // 서로 무관한 단위 벡터라면 합의 길이 제곱을 장수로 나눈 값은 평균 1 이하이다.
            // 방향이 같은 긴 선은 가로·세로를 따로 검사해 빽빽한 글자가 지워지지 않게 한다.
            std::vector<float> Power(W*H), Temp(W*H), Blur(W*H);
            auto Horizontal = Plane(Size), Vertical = Plane(Size), Strong = Plane(Size);
            for (int Y = 0; Y < H; ++Y) {
                auto *A = Horizontal.scanLine(Y), *B = Vertical.scanLine(Y), *C = Strong.scanLine(Y);
                for (int X = 0; X < W; ++X) {
                    const auto& S = Sums[Y*W+X];
                    if (S.count_ < 4 || S.count_*5 < 3*N) continue;
                    const float Length = S.x_*S.x_+S.y_*S.y_;
                    const float Z = Length/S.count_;
                    Power[Y*W+X] = Z;
                    if (Z <= 2.5f) continue;
                    C[X] = 255;
                    const float Threshold = .95f*(std::sqrt(Length)+.001f);
                    if (std::abs(S.y_) > Threshold) A[X] = 255;
                    if (std::abs(S.x_) > Threshold) B[X] = 255;
                }
            }
            const auto Straight = Lines(Horizontal,Vertical,Strong,Stop);
            if (Stop.stop_requested()) return;
            // 표준편차 2로 주위를 함께 본다. 한 화소씩 우연히 일치하는 망점을 거른다.
            float Kernel[9], TotalWeight = 0;
            for (int I = 0; I <= 8; ++I) {
                Kernel[I] = std::exp(-I*I/8.f);
                TotalWeight += (I ? 2 : 1)*Kernel[I];
            }
            for (auto& K : Kernel) K /= TotalWeight;
            for (int Y = 0; Y < H; ++Y) {
                const auto* Row = Straight.constScanLine(Y);
                for (int X = 0; X < W; ++X) if (Row[X]) Power[Y*W+X] = 0;
                for (int X = 0; X < W; ++X) {
                    const int J = Y*W+X;
                    float Z = Power[J]*Kernel[0];
                    for (int I = 1; I <= 8; ++I)
                        Z += (Power[Y*W+Reflect(X-I,W)]+Power[Y*W+Reflect(X+I,W)])*Kernel[I];
                    Temp[J] = Z;
                }
            }
            auto Soft = Plane(Size), Dense = Plane(Size);
            std::vector<int> Cols(W);
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return;
                auto* Row = Soft.scanLine(Y);
                for (int I = 0; I <= 8; ++I) {
                    const auto *A = Temp.data()+Reflect(Y-I,H)*W, *B = Temp.data()+Reflect(Y+I,H)*W;
                    auto* Dest = Blur.data()+Y*W;
                    const float K = I ? Kernel[I] : Kernel[I]*.5f;
                    for (int X = 0; X < W; ++X) Dest[X] += K*(A[X]+B[X]);
                }
                for (int X = 0; X < W; ++X)
                    Row[X] = Blur[Y*W+X] > std::max(1.8f,.09f*N) && Power[Y*W+X] > 1;
            }
            // 17×13 창의 1/5 이상이 획인 곳만 글자 사이를 이어 붙인다.
            for (int Y = -6; Y < H; ++Y) {
                const auto* Add = Soft.constScanLine(Reflect(Y+6,H));
                const auto* Remove = Y > 6 ? Soft.constScanLine(Y-7) : nullptr;
                for (int X = 0; X < W; ++X) Cols[X] += (Add ? Add[X] : 0)-(Remove ? Remove[X] : 0);
                if (Y < 0) continue;
                auto* Row = Dense.scanLine(Y);
                const auto* In = Soft.constScanLine(Y);
                int Sum = 0;
                if (Y < 6) {
                    for (int I = 1; I <= 6-Y; ++I)
                        for (int X = 0; X < W; ++X) Cols[X] += Soft.constScanLine(I)[X];
                }
                for (int X = -8; X < W; ++X) {
                    Sum += Cols[Reflect(X+8,W)];
                    if (X > 8) Sum -= Cols[X-9];
                    if (X >= 0 && X < 8) for (int I = 1; I <= 8-X; ++I) Sum += Cols[I];
                    if (X >= 0 && In[X] && Sum*5 > 17*13) Row[X] = 255;
                    if (X >= 0 && X < 8) for (int I = 1; I <= 8-X; ++I) Sum -= Cols[I];
                }
                if (Y < 6) {
                    for (int I = 1; I <= 6-Y; ++I)
                        for (int X = 0; X < W; ++X) Cols[X] -= Soft.constScanLine(I)[X];
                }
            }
            auto Padded = Dense.copy(-16,-16,W+32,H+32);
            if (Padded.isNull()) throw std::bad_alloc();
            Components(CloseGaps(Padded,9,7).copy(16,16,W,H),[&](const auto& Points) {
                if (Points.size() < 90 || Stop.stop_requested()) return;
                QRect Box;
                int Count = 0;
                std::vector<QPoint> Ink;
                int Histogram[12]{};
                double Total = 0, Strength = 0;
                for (auto P : Points) {
                    const int J = P.y()*W+P.x();
                    Count += Blur[J] > std::max(3.f,.16f*N);
                    Box |= QRect(P,QSize(1,1));
                    if (!Dense.constScanLine(P.y())[P.x()]) continue;
                    Ink.push_back(P);
                    const auto& S = Sums[J];
                    const double Angle = std::atan2(double(S.y_),double(S.x_))/std::numbers::pi;
                    ++Histogram[std::clamp(int((Angle+1)*6),0,11)];
                    Total += Power[J]-1;
                    Strength += std::sqrt(Power[J]/S.count_);
                }
                const int Area = int(Ink.size());
                if (Area < 90 || Count < 40 || Box.width() < 16 || Box.height() < 7) return;
                double Entropy = 0;
                for (int K : Histogram) {
                    const double Q = double(K)/Area;
                    if (K) Entropy -= Q*std::log(Q)/std::log(12.);
                }
                // 방향이 한쪽에 몰린 스캔 자국과 성긴 망점은 제안하지 않는다.
                const auto Round = [](double V) { return std::nearbyint(V*1000)/1000; };
                Entropy = Round(Entropy);
                Seed C;
                C.pixels_ = Area;
                C.seed_ = Count;
                C.box_ = Box;
                C.entropy_ = Entropy;
                C.density_ = Round(double(Area)/(Box.width()*Box.height()));
                C.strength_ = Round(Strength/Area);
                int Moved = 0, Parity[2]{}, Seen[2]{};
                double Highest = -1;
                for (int I = 0; I < N; ++I) {
                    if (Stop.stop_requested()) return;
                    const auto& F = Fields[I];
                    const int FW = F.size_.width(), FH = F.size_.height();
                    int Side = Book[I].source_->page_ & 1;
                    ++Parity[Side];
                    double Scores[49]{};
                    for (auto P : Ink) {
                        const auto Q = P-Origins[I];
                        if (Q.x() < 0 || Q.y() < 0 || Q.x() >= FW || Q.y() >= FH) continue;
                        const auto G = F.data_[Q.y()*FW+Q.x()].Direction();
                        const auto& S = Sums[P.y()*W+P.x()];
                        // 자기 몫을 제외한 평균과 비교한다. 점수가 비슷하면 이동하지 않는다.
                        const float X = S.x_-G.x_, Y = S.y_-G.y_;
                        const float Norm = 1.f/(std::sqrt(X*X+Y*Y)+.001f);
                        for (int V = -3; V <= 3; ++V) {
                            const auto* Line = F.data_.data()+std::clamp(Q.y()+V,0,FH-1)*FW;
                            for (int U = -3; U <= 3; ++U) {
                                const auto D = Line[std::clamp(Q.x()+U,0,FW-1)].Direction();
                                Scores[(V+3)*7+U+3] += (D.x_*X+D.y_*Y)*Norm;
                            }
                        }
                    }
                    Scores[24] += .01*Area;
                    const int Best = int(std::max_element(Scores,Scores+49)-Scores);
                    const double Score = Scores[Best]/Area-.01;
                    if (Score <= .25) continue;
                    if (Score > Highest) { C.ref_ = I; Highest = Score; }
                    C.hits_ |= 1u << I;
                    C.shifts_[I] = QPoint(qRound((Best%7-3)/Ratio),qRound((Best/7-3)/Ratio));
                    ++Seen[Side];
                    Moved += Best != 24;
                }
                const int Hits = std::popcount(C.hits_);
                if (Hits < 4) return;
                C.ratio_ = Round(double(Hits)/N);
                C.jitter_ = std::nearbyint(100.*Moved/Hits)*.01;
                const double A = double(Seen[0])/std::max(1,Parity[0]), B = double(Seen[1])/std::max(1,Parity[1]);
                C.parity_ = std::min(Parity[0],Parity[1]) < 2 ? 1. : std::nearbyint(100.*std::min(A,B)/std::max(A,B))*.01;
                C.printed_ = !C.RepeatedBadge() && (C.parity_ < .5 || C.jitter_ > .2 || C.ratio_ < .55);
                C.area_ = QRectF(Box.x()/Ratio,Box.y()/Ratio,Box.width()/Ratio,Box.height()/Ratio).toAlignedRect()
                    .intersected(QRect({},Page));
                if (!Fits(C.area_.size(),MaxPattern)) return;
                C.anchor_ = Anchor;
                C.mode_ = Mode;
                C.votes_ = qRound(Total);
                C.prior_ = Plane(Box.size());
                for (auto P : Ink) C.prior_.scanLine(P.y()-Box.y())[P.x()-Box.x()] = 255;
                Result.append(C);
            },Stop);
        }
    }

    // 작은 글자의 기울기는 축소할 때 한 단계 차이에도 달라진다. 각 원본 화소가
    // 출력 칸과 겹치는 면적으로 가중하고 두 축을 모두 계산한 뒤 한 번만 반올림한다.
    QImage Reduce(const QImage& Gray, QSize Size, std::stop_token Stop)
    {
        if (Size == Gray.size()) return Gray;
        if (Size.width() > Gray.width() || Size.height() > Gray.height())
            return Gray.scaled(Size,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
        struct Tap { int from_, to_; float weight_; };
        const auto Weights = [](int Before, int After) {
            std::vector<Tap> List;
            const double R = double(Before)/After;
            for (int I = 0; I < After; ++I) {
                const double A = I*R, B = (I+1)*R;
                for (int J = int(A); J < std::min(Before,int(std::ceil(B))); ++J) {
                    const double Cover = std::min(B,J+1.)-std::max(A,double(J));
                    if (Cover > .001) List.push_back({J,I,float(Cover/R)});
                }
            }
            return List;
        };
        const auto X = Weights(Gray.width(),Size.width()), Y = Weights(Gray.height(),Size.height());
        auto Out = Plane(Size);
        const int W = Size.width();
        std::vector<float> Temp(W), Row(W);
        int Last = -1;
        for (const auto& T : Y) {
            if (Stop.stop_requested()) return {};
            if (T.to_ != Last) {
                if (Last >= 0) {
                    auto* D = Out.scanLine(Last);
                    for (int I = 0; I < W; ++I) D[I] = uchar(std::nearbyint(Row[I]));
                }
                std::fill(Row.begin(),Row.end(),0.f);
                Last = T.to_;
            }
            const auto* Src = Gray.constScanLine(T.from_);
            std::fill(Temp.begin(),Temp.end(),0.f);
            for (const auto& U : X) Temp[U.to_] += Src[U.from_]*U.weight_;
            for (int I = 0; I < W; ++I) Row[I] += Temp[I]*T.weight_;
        }
        auto* D = Out.scanLine(Last);
        for (int I = 0; I < W; ++I) D[I] = uchar(std::nearbyint(Row[I]));
        return Out;
    }

    QImage GrayImage(const QImage& Source)
    {
        if (Source.format() == QImage::Format_Grayscale8) return Source;
        // 예전 스캔의 색이 남아 있어도 회색으로 읽은 견본과 같은 밝기를 써야 한다.
        // BT.601의 15비트 계수로 한 번만 변환하고 알파는 섞지 않는다.
        const auto RGB = Source.convertToFormat(QImage::Format_RGB32);
        if (RGB.isNull()) throw std::bad_alloc();
        auto Out = Plane(RGB.size());
        for (int Y = 0; Y < RGB.height(); ++Y) {
            const auto* Row = reinterpret_cast<const QRgb*>(RGB.constScanLine(Y));
            auto* D = Out.scanLine(Y);
            for (int X = 0; X < RGB.width(); ++X)
                D[X] = uchar((qRed(Row[X])*9797+qGreen(Row[X])*19234+qBlue(Row[X])*3737)>>15);
        }
        return Out;
    }

    QSizeF Reference(const std::vector<Sample>& Book)
    {
        // 짝수 장이거나 가로와 세로 순서가 다를 때도 두 축의 중앙값을 따로 보존한다.
        std::vector<int> Widths, Heights;
        for (const auto& S : Book) {
            Widths.push_back(S.size_.width());
            Heights.push_back(S.size_.height());
        }
        const auto Middle = [](std::vector<int>& V) {
            std::sort(V.begin(),V.end());
            return (V[V.size()/2]+V[(V.size()-1)/2])*.5;
        };
        return {Middle(Widths),Middle(Heights)};
    }

    QList<Seed> Detect(const std::vector<Sample>& Book,QSize Page,std::stop_token Stop)
    {
        QList<Seed> All;
        const auto MedianSize = Reference(Book);
        const double Ratio = std::min(1.,700./MedianSize.width());
        const auto Rounded = [](QSizeF V) {
            return QSize(int(std::nearbyint(V.width())),int(std::nearbyint(V.height())));
        };
        const auto Size = Rounded(MedianSize*Ratio);
        if (!Fits(Size,2000000)) return {};
        const auto Factor = [&](QSize S,int Mode) {
            return Mode == 1 ? MedianSize.width()/S.width() : Mode == 2 ? MedianSize.height()/S.height() : 1.;
        };
        std::vector<int> Done;
        for (int Mode : {1,2,0}) {
            const auto Same = [&](int Previous) {
                return std::all_of(Book.begin(),Book.end(),[&](const auto& S) {
                    return std::abs(Factor(S.size_,Mode)-Factor(S.size_,Previous))*
                        std::max(MedianSize.width(),MedianSize.height()) < 1.5;
                });
            };
            if (std::any_of(Done.begin(),Done.end(),Same)) continue;
            Done.push_back(Mode);
            std::vector<Field> Fields;
            double Left = 1e9, Right = 0, Top = 1e9, Bottom = 0;
            qsizetype Pixels = 0;
            for (const auto& S : Book) {
                const auto Extent = QSizeF(S.size_)*(Ratio*Factor(S.size_,Mode));
                const auto D = Rounded(Extent);
                Pixels += qsizetype(D.width())*D.height();
                if (D.width() < 10 || D.height() < 10 || !Fits(D,2000000) || Pixels > 25000000) break;
                Left = std::min(Left,Extent.width());
                Right = std::max(Right,Extent.width());
                Top = std::min(Top,Extent.height());
                Bottom = std::max(Bottom,Extent.height());
                Fields.push_back(Direction(S.gray_,D,Stop));
                if (Stop.stop_requested()) return {};
            }
            if (Fields.size() != Book.size()) continue;
            for (int Anchor : {0,2,4,6}) {
                if ((Right-Left <= 1 && Anchors[Anchor].x()) || (Bottom-Top <= 1 && Anchors[Anchor].y())) continue;
                Analyse(Book,Page,Fields,Size,Ratio,Anchor,Mode,All,Stop);
                if (Stop.stop_requested()) return {};
            }
        }
        std::stable_sort(All.begin(),All.end(),[](const Seed& A,const Seed& B) { return A.votes_ > B.votes_; });
        QList<Seed> Result;
        for (const auto& C : All) {
            if (std::any_of(Result.cbegin(),Result.cend(),[&](const Seed& Other) {
                return Other.box_.intersects(C.box_);
            })) continue;
            Result.append(C);
            if (Result.size() >= 12) break;
        }
        return Result;
    }

    QImage Expand(const QImage& Mask, int X, int Y)
    {
        auto Temp = Plane(Mask.size()), Out = Plane(Mask.size());
        const int W = Mask.width(), H = Mask.height();
        // 사각 창에 켜진 화소 수만 갱신한다. 큰 그림자도 반경에 비례해 느려지지 않는다.
        for (int J = 0; J < H; ++J) {
            const auto* Row = Mask.constScanLine(J);
            auto* Dest = Temp.scanLine(J);
            int N = 0;
            for (int I = -X; I < W; ++I) {
                if (I + X < W) N += Row[I + X];
                if (I > X) N -= Row[I - X - 1];
                if (I >= 0 && N) Dest[I] = 255;
            }
        }
        std::vector<int> Counts(W);
        for (int J = -Y; J < H; ++J) {
            auto* Dest = J >= 0 ? Out.scanLine(J) : nullptr;
            const auto* Add = J + Y < H ? Temp.constScanLine(J + Y) : nullptr;
            const auto* Sub = J > Y ? Temp.constScanLine(J - Y - 1) : nullptr;
            for (int I = 0; I < W; ++I) {
                Counts[I] += (Add ? Add[I] : 0) - (Sub ? Sub[I] : 0);
                if (Dest && Counts[I]) Dest[I] = 255;
            }
        }
        return Out;
    }

    QRgb Median(const QImage& Image, const QImage& Exclude, double* Scatter)
    {
        int Hist[3][256]{}, N = 0;
        for (int Y = 0; Y < Image.height(); ++Y) {
            const auto* Row = Image.constScanLine(Y);
            const auto* Skip = Exclude.constScanLine(Y);
            for (int X = 0; X < Image.width(); ++X) {
                if (Skip[X]) continue;
                ++N;
                for (int C = 0; C < 3; ++C) ++Hist[C][Row[4 * X + C]];
            }
        }
        int Mid[3]{};
        double Error = 0;
        for (int C = 0; C < 3; ++C) {
            int Sum = 0;
            for (int I = 0; I < 256; ++I) {
                Sum += Hist[C][I];
                if (Sum * 2 > N) { Mid[C] = I; break; }
            }
            for (int I = 0; I < 256; ++I)
                Error += double(Hist[C][I]) * (I - Mid[C]) * (I - Mid[C]);
        }
        if (Scatter) *Scatter = N >= 16 ? std::sqrt(Error / (3 * N)) : 255;
        return qRgb(Mid[0], Mid[1], Mid[2]);
    }

    namespace
    {
        struct Gradient
        {
            float x_, y_;
            float Length() const { return std::sqrt(x_*x_+y_*y_); }
        };

        // U를 기준으로 세기를 재므로 원화의 밝기나 선의 개수에 끌리지 않는다.
        // 장마다 같은 윤곽을 쓰도록 기울기를 구한 뒤에만 영역을 제한한다.
        float Light(const uchar* P) { return .299f*P[0]+.587f*P[1]+.114f*P[2]; }

        std::vector<Gradient> Gradients(const std::vector<float>& Gray,int W,int H)
        {
            std::vector<Gradient> Result(W*H);
            for (int Y = 1; Y < H-1; ++Y) {
                for (int J = Y*W+1; J < (Y+1)*W-1; ++J) {
                    const auto* D = Gray.data()+J;
                    Result[J] = {(D[1-W]+D[1]+D[1+W]-D[-1-W]-D[-1]-D[-1+W])/6,
                        (D[W-1]+D[W]+D[W+1]-D[-W-1]-D[-W]-D[-W+1])/6};
                }
            }
            return Result;
        }

        std::vector<Gradient> Gradients(const QImage& RGB)
        {
            const int W = RGB.width(), H = RGB.height();
            std::vector<float> Gray(W*H);
            for (int Y = 0; Y < H; ++Y) {
                const auto* Row = RGB.constScanLine(Y);
                for (int X = 0; X < W; ++X) Gray[Y*W+X] = Light(Row+4*X);
            }
            return Gradients(Gray,W,H);
        }

        struct Outline
        {
            std::vector<Gradient> gradient_;
            std::vector<int> on_, off_;
            int width_;
        };
        Outline OutlineOf(std::vector<Gradient> G,const QImage& Mask,float Minimum)
        {
            const int W = Mask.width(), H = Mask.height();
            Outline O{std::move(G),{},{},W};
            std::vector<float> Strength;
            for (int Y = 0; Y < H; ++Y) {
                const auto* Row = Mask.constScanLine(Y);
                for (int X = 0; X < W; ++X)
                    if (Row[X]) Strength.push_back(O.gradient_[Y*W+X].Length());
            }
            if (Strength.empty()) return O;
            const auto I = (Strength.size()-1)*4/5;
            std::nth_element(Strength.begin(),Strength.begin()+I,Strength.end());
            const float Next = I+1 < Strength.size() ?
                *std::min_element(Strength.begin()+I+1,Strength.end()) : Strength[I];
            const float Cut = std::max(Minimum,Strength[I]+float((Strength.size()-1)*4%5)*.2f*(Next-Strength[I]));
            auto Selected = Plane(Mask.size());
            for (int Y = 0; Y < H; ++Y) {
                const auto* Row = Mask.constScanLine(Y);
                auto* Out = Selected.scanLine(Y);
                for (int X = 0; X < W; ++X) {
                    const int J = Y*W+X;
                    if (!Row[X] || O.gradient_[J].Length() <= Cut) continue;
                    Out[X] = 255;
                    O.on_.push_back(J);
                }
            }
            const auto Wide = Expand(Selected,1,1);
            for (int Y = 0; Y < H; ++Y) {
                const auto *Row = Mask.constScanLine(Y), *Skip = Wide.constScanLine(Y);
                for (int X = 0; X < W; ++X) if (Row[X] && !Skip[X]) O.off_.push_back(Y*W+X);
            }
            return O;
        }

        // 투과율이 낮을수록 역산한 바탕에 잡음이 크다. 분자와 분모를
        // 표준편차 5의 같은 가우시안으로 흐려 투과율 제곱으로 가중한다.
        struct Weighted { float value_, weight_; };
        void Smooth(std::vector<Weighted>& Data, int W, int H, std::stop_token Stop)
        {
            float K[21], Sum = 0;
            for (int I = 0; I <= 20; ++I) {
                K[I] = std::exp(-I*I/50.f);
                Sum += (I ? 2 : 1)*K[I];
            }
            for (auto& V : K) V /= Sum;
            std::vector<Weighted> Temp(W*H);
            for (int Pass = 0; Pass < 2; ++Pass) {
                std::vector<Weighted> Pad(W+40);
                for (int Y = 0; Y < H; ++Y) {
                    if (Stop.stop_requested()) return;
                    std::copy_n(Data.data()+Y*W,W,Pad.data()+20);
                    for (int I = 1; I <= 20; ++I) {
                        const int J = W == 1 ? 0 : I%(2*W-2);
                        const int D = J < W ? J : 2*W-2-J;
                        Pad[20-I] = Pad[20+D];
                        Pad[19+W+I] = Pad[19+W-D];
                    }
                    for (int X = 0; X < W; ++X) {
                        const auto* P = Pad.data()+20+X;
                        Weighted A{P->value_*K[0],P->weight_*K[0]};
                        for (int I = 1; I <= 20; ++I) {
                            A.value_ += K[I]*(P[-I].value_+P[I].value_);
                            A.weight_ += K[I]*(P[-I].weight_+P[I].weight_);
                        }
                        Temp[X*H+Y] = A;
                    }
                }
                Data.swap(Temp);
                std::swap(W,H);
            }
        }

        // 흰 종이 위의 윤곽은 먹 위에서 방향이 뒤집힌다. 그 장의 바탕 밝기 J에
        // 맞춘 합성식의 기울기 grad(B) - J*grad(A)를 비교 기준으로 쓴다.
        Outline Predict(const QImage& Pattern,const QImage& Mask,const QImage& Input,QPoint Pos,
            double Gain,std::stop_token Stop)
        {
            const int W = Pattern.width(), H = Pattern.height();
            std::vector<float> A(W*H), B(W*H);
            std::vector<Weighted> Back(W*H);
            for (int Y = 0; Y < H; ++Y) {
                const auto* P = Pattern.constScanLine(Y);
                const auto* Row = Input.constScanLine(Y+Pos.y())+4*Pos.x();
                for (int X = 0; X < W; ++X) {
                    const int J = Y*W+X;
                    A[J] = std::min(1.f,float(P[4*X+3]*Gain/255));
                    B[J] = A[J]*Light(P+4*X);
                    const float T = std::max(.05f,1-A[J]);
                    const float Original = std::clamp((Light(Row+4*X)-B[J])/T,0.f,255.f);
                    Back[J] = {Original*T*T,T*T};
                }
            }
            Smooth(Back,W,H,Stop);
            if (Stop.stop_requested()) return {};
            const auto Slope = Gradients(A,W,H);
            auto Color = Gradients(B,W,H);
            for (int J = 0; J < W*H; ++J) {
                const float Original = Back[J].value_/std::max(.001f,Back[J].weight_);
                Color[J].x_ -= Original*Slope[J].x_;
                Color[J].y_ -= Original*Slope[J].y_;
            }
            return OutlineOf(std::move(Color),Mask,2);
        }

        struct Presence
        {
            double strength_ = 0, concentration_ = 0, remaining_ = 0, even_ = 0;
            int Verdict() const
            {
                // 여러 구역에서 비슷하게 큰 잔상이 있어야 진한 판으로 본다.
                // 칸선 한 줄이나 본문 일부만 겹쳐도 평균 기울기는 커질 수 있다.
                if (strength_ > 1.35 && concentration_ >= 1.2) return 2;
                if (strength_ >= .85) return 1;
                if (concentration_ >= 2.2 && remaining_ >= 35 && even_ >= .65) return 2;
                return strength_ >= .6 ? 1 : 0;
            }
            int Kind() const
            {
                // 첫 장·끝 장에만 찍힌 진한 판은 세기가 크거나, 보통 판을 뺀
                // 뒤에도 표식의 윤곽에만 진한 선이 집중되어 남는다.
                if (strength_ >= 1.5 || (concentration_ >= 1.8 && remaining_ >= 20)) return 2;
                return strength_ > .35 ? 1 : 0;
            }
        };

        Presence Measure(const Outline& O, const std::vector<Gradient>& Page, int Stride, QPoint Origin,
            const QImage* Holes = nullptr)
        {
            if (O.on_.empty() || (Holes && O.on_.size() < 30)) return {};
            const auto At = [&](int J) {
                return Page[(J/O.width_+Origin.y())*Stride+J%O.width_+Origin.x()];
            };
            std::vector<float> Ratios;
            Ratios.reserve(O.on_.size());
            for (int J : O.on_) {
                const auto A = At(J), B = O.gradient_[J];
                Ratios.push_back((A.x_*B.x_+A.y_*B.y_)/(B.x_*B.x_+B.y_*B.y_));
            }
            const auto Mid = Ratios.begin()+Ratios.size()/2;
            std::nth_element(Ratios.begin(),Mid,Ratios.end());
            const double S = Ratios.size()%2 ? *Mid : (*Mid+*std::max_element(Ratios.begin(),Mid))*.5;
            if (Holes) {
                QRect Box;
                for (int J : O.on_) Box |= QRect(J%O.width_,J/O.width_,1,1);
                int Counts[9]{}, Large[9]{}, On = 0, Off = 0;
                double Total = 0, Outside = 0;
                const float K = float(std::clamp(S,0.,1.));
                for (const auto* Pixels : {&O.on_,&O.off_}) {
                    for (int J : *Pixels) {
                        const int X = J%O.width_, Y = J/O.width_;
                        if (Holes->constScanLine(Y)[X]) continue;
                        const auto A = At(J), B = O.gradient_[J];
                        const auto V = std::min(60.f,Gradient{A.x_-K*B.x_,A.y_-K*B.y_}.Length());
                        if (Pixels == &O.off_) { Outside += V; ++Off; continue; }
                        const int Cell = ((Y-Box.y())*3/Box.height())*3+(X-Box.x())*3/Box.width();
                        ++Counts[Cell];
                        Large[Cell] += V > 12;
                        ++On;
                        Total += V;
                    }
                }
                if (On <= 20 || Off <= 20) return {S};
                std::vector<double> RatiosByCell;
                for (int I = 0; I < 9; ++I)
                    if (Counts[I] > std::max(20.,.03*O.on_.size()))
                        RatiosByCell.push_back(double(Large[I])/Counts[I]);
                std::sort(RatiosByCell.begin(),RatiosByCell.end());
                const double Even = RatiosByCell.empty() ? 0 : RatiosByCell[RatiosByCell.size()/4];
                return {S,(Total/On)/(Outside/Off+2),Total/On,Even};
            }
            const auto Residual = [&](const std::vector<int>& Pixels) {
                if (Pixels.empty()) return 0.;
                const float K = float(std::clamp(S,0.,1.));
                double Total = 0;
                for (int J : Pixels) {
                    const auto A = At(J), B = O.gradient_[J];
                    Total += std::min(60.f,Gradient{A.x_-K*B.x_,A.y_-K*B.y_}.Length());
                }
                return Total/Pixels.size();
            };
            const double On = Residual(O.on_);
            return {S,On/(Residual(O.off_)+2),On};
        }

        QImage Resize(const QImage& Source, QSize Size)
        {
            if (Source.size() == Size) return Source;
            auto Out = Source.scaled(Size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(Source.format());
            if (Out.isNull()) throw std::bad_alloc();
            return Out;
        }
    }

    QImage ProtectText(QImage& Holes,const QImage& Contacts,std::stop_token Stop)
    {
        if (Contacts.isNull() || Holes.size() != Contacts.size()) return {};
        // 반경 3의 원을 온전히 품을 수 있는 화소가 있어야 배경까지의 최장
        // 거리가 3을 넘는다. 얕은 구멍은 획 사이에 남은 작은 점이라 채워도 된다.
        const auto Deep = [&](int X,int Y) {
            if (X < 3 || Y < 3 || X+3 >= Holes.width() || Y+3 >= Holes.height()) return false;
            for (int I = -3; I <= 3; ++I) {
                const auto* Row = Holes.constScanLine(Y+I);
                const int R = I == 0 ? 3 : std::abs(I) == 3 ? 0 : 2;
                for (int J = -R; J <= R; ++J) if (!Row[X+J]) return false;
            }
            return true;
        };
        QImage Keep;
        Components(Holes,[&](const auto& Points) {
            if (Points.size() < 29) return;
            bool Thick = false;
            bool Touch = false;
            for (const auto P : Points) {
                if (!Thick) Thick = Deep(P.x(),P.y());
                Touch |= Contacts.constScanLine(P.y())[P.x()] != 0;
                if (Thick && Touch) break;
            }
            if (!Thick || !Touch) return;
            if (Keep.isNull()) Keep = Plane(Holes.size());
            for (const auto P : Points) {
                Keep.scanLine(P.y())[P.x()] = 255;
                Holes.scanLine(P.y())[P.x()] = 0;
            }
        },Stop);
        return Keep;
    }

    QImage Body(const QImage& Pattern, QRgb Paper, const QImage& Mask)
    {
        const int W = Mask.width(), H = Mask.height();
        // 길쭉한 세로 표식도 반경만큼 이웃 행을 순회하는 비용이 커지지 않게 한다.
        if (H > 2*W) {
            const auto Rotate = QTransform().rotate(90);
            return Body(Pattern.transformed(Rotate),Paper,Mask.transformed(Rotate)).transformed(Rotate.inverted());
        }
        auto D = Plane(Mask.size());
        if (!Paper) Paper = qRgb(255,255,255);
        for (int Y = 0; Y < H; ++Y) {
            auto* Out = D.scanLine(Y);
            const auto* Row = Pattern.constScanLine(Y);
            for (int X = 0; X < W; ++X) {
                const auto* P = Row+4*X;
                const int Delta = std::max({std::abs(qRed(Paper)-P[0]),std::abs(qGreen(Paper)-P[1]),
                    std::abs(qBlue(Paper)-P[2])});
                if (Mask.constScanLine(Y)[X] && Delta*P[3] > 5*255) Out[X] = 255;
            }
        }
        const auto Core = Silhouette(D,Mask);
        // 진한 판에서만 여유를 준다. 원판의 테두리가 한 줄이라도 남으면
        // 채우기 모형이 원을 다시 그린다. 긴 변 200화소에서 반경 8이다.
        const int Radius = std::max(4,int(std::nearbyint(.04*std::max(W,H))));
        auto Wide = Plane(Mask.size());
        std::vector<int> Distance(W*H);
        for (int Y = 0; Y < H; ++Y) {
            const auto* Row = Core.constScanLine(Y);
            int Last = -W-Radius;
            for (int X = 0; X < W; ++X) {
                if (Row[X]) Last = X;
                Distance[Y*W+X] = X-Last;
            }
            Last = 2*W+Radius;
            for (int X = W-1; X >= 0; --X) {
                if (Row[X]) Last = X;
                auto& V = Distance[Y*W+X];
                V = std::min(V,Last-X);
            }
        }
        for (int Y = 0; Y < H; ++Y) {
            auto* Row = Wide.scanLine(Y);
            for (int I = std::max(0,Y-Radius); I <= std::min(H-1,Y+Radius); ++I) {
                const int Limit = qRound(std::sqrt(double(Radius)*Radius-double(Y-I)*(Y-I)));
                for (int X = 0; X < W; ++X) if (Distance[I*W+X] <= Limit) Row[X] = 255;
            }
        }
        return Wide;
    }

    QImage Silhouette(const QImage& D, const QImage& Mask)
    {
        const int W = Mask.width(), H = Mask.height();
        // 작은 점을 떼고 가까운 획을 이은 뒤 바깥에서 들어갈 수 없는 곳까지
        // 메운다. 옅은 판에서는 비어 있던 부분도 진한 판에서는 가려진다.
        auto Open = Plane(Mask.size());
        for (int Y = 1; Y < H; ++Y) {
            const auto *A = D.constScanLine(Y-1), *B = D.constScanLine(Y);
            auto *Top = Open.scanLine(Y), *Bottom = Open.scanLine(std::min(Y+1,H-1));
            for (int X = 1; X < W; ++X) {
                if (A[X-1] && A[X] && B[X-1] && B[X]) {
                    Top[X] = Bottom[X] = 255;
                    if (X+1 < W) Top[X+1] = Bottom[X+1] = 255;
                }
            }
        }
        auto Filled = CloseGaps(Open,3,3);
        std::vector<QPoint> Queue;
        const auto Add = [&](QPoint P) {
            if (!Filled.rect().contains(P)) return;
            auto& Pixel = Filled.scanLine(P.y())[P.x()];
            if (Pixel) return;
            Pixel = 1;
            Queue.push_back(P);
        };
        for (int X = 0; X < W; ++X) { Add({X,0}); Add({X,H-1}); }
        for (int Y = 0; Y < H; ++Y) { Add({0,Y}); Add({W-1,Y}); }
        for (size_t I = 0; I < Queue.size(); ++I) {
            const auto P = Queue[I];
            for (const auto V : {QPoint(0,1),QPoint(0,-1),QPoint(1,0),QPoint(-1,0)}) Add(P+V);
        }
        for (int Y = 0; Y < H; ++Y) {
            auto* Row = Filled.scanLine(Y);
            for (int X = 0; X < W; ++X) Row[X] = Row[X] == 1 ? 0 : 255;
        }
        int Largest = 0;
        Components(Filled,[&](const auto& Points) { Largest = std::max(Largest,int(Points.size())); },{});
        auto Out = Plane(Mask.size());
        Components(Filled,[&](const auto& Points) {
            if (int(Points.size()) <= std::max(12,Largest/100)) return;
            for (auto P : Points) Out.scanLine(P.y())[P.x()] = 255;
        },{});
        Out = Expand(Out,4,4);
        for (int Y = 0; Y < H; ++Y) {
            auto* Row = Out.scanLine(Y);
            for (int X = 0; X < W; ++X) if (!Mask.constScanLine(Y)[X]) Row[X] = 0;
        }
        return Out;
    }

    // 공개 그림 형식과 보통 판의 채움 범위는 그대로 두고 진한 판의 이진
    // 영역을 한 화소에 한 비트로 보관한다. 크기가 바뀌면 다시 만든다.
    void CacheBody(Mark& M, const QImage& Shape)
    {
        const int W = Shape.width(), H = Shape.height();
        QByteArray Bits((W*H+7)/8,0);
        for (int Y = 0; Y < H; ++Y) {
            const auto* Row = Shape.constScanLine(Y);
            for (int X = 0; X < W; ++X) {
                const int I = Y*W+X;
                if (Row[X]) Bits[I/8] |= char(1 << (I%8));
            }
        }
        M.hole_.setText(QStringLiteral("body"),QString::fromLatin1(Bits.toBase64()));
    }

    QImage ReadBody(const Mark& M)
    {
        const int W = M.mask_.width(), H = M.mask_.height();
        const auto Bits = QByteArray::fromBase64(M.hole_.text(QStringLiteral("body")).toLatin1());
        if (Bits.size() != (W*H+7)/8)
            return Body(M.pattern_,M.pattern_.text(QStringLiteral("paper")).toUInt(),M.mask_);
        auto Out = Plane(M.mask_.size());
        for (int Y = 0; Y < H; ++Y) {
            auto* Row = Out.scanLine(Y);
            for (int X = 0; X < W; ++X) {
                const int I = Y*W+X;
                Row[X] = (Bits[I/8] & (1 << (I%8))) ? 255 : 0;
            }
        }
        return Out;
    }

    std::vector<int> Kinds(const std::vector<QImage>& Stack, const QImage& White, const QImage& Mask,
        std::stop_token Stop)
    {
        const auto O = OutlineOf(Gradients(White),Mask,3);
        std::vector<int> Result;
        for (const auto& Image : Stack) {
            if (Stop.stop_requested()) return {};
            Result.push_back(Measure(O,Gradients(Image),Image.width(),{}).Kind());
        }
        return Result;
    }

    Colors Average(const Colors& Source, QSize Size, int R)
    {
        const int W = Size.width(), H = Size.height();
        const float K = 1.f/(2*R+1);
        Colors Temp(Source.size()), Out(Source.size());
        const auto Slide = [&](const Colors& From, Colors& To, int N, int Lines, int Step, int Next) {
            for (int L = 0; L < Lines; ++L) {
                const auto At = [&](int I) -> const std::array<float,3>& { return From[L*Next+std::clamp(I,0,N-1)*Step]; };
                double Sum[3]{};
                for (int I = -R-1; I < R; ++I) for (int C = 0; C < 3; ++C) Sum[C] += At(I)[C];
                for (int I = 0; I < N; ++I)
                    for (int C = 0; C < 3; ++C) {
                        Sum[C] += At(I+R)[C]-At(I-R-1)[C];
                        To[L*Next+I*Step][C] = float(Sum[C]*K);
                    }
            }
        };
        Slide(Source,Temp,W,H,1,W);
        Slide(Temp,Out,H,W,W,1);
        return Out;
    }

    namespace
    {
        // 색 글자와 색 그림은 망점이나 어두운 바탕 위에서 밝기 윤곽이 묻힌다. 흑백 원화에는 색이 없고 컬러 원화의
        // 색은 획 모양으로 되풀이되지 않으므로, 둘레의 색을 뺀 색차가 견본과 닮았는지로 가려낸다.
        struct Tint
        {
            double slope_ = 0, match_ = 0, signal_ = 0;
            bool Usable() const { return signal_ >= 3; }
            bool Found() const { return Usable() && match_ >= .5 && slope_ >= .5 && slope_ <= 1.6; }
        };
        double Saturation(const QImage& Pattern)
        {
            double Ink = 0, Weight = 0;
            for (int Y = 0; Y < Pattern.height(); ++Y) {
                const auto* P = Pattern.constScanLine(Y);
                for (int X = 0; X < Pattern.width(); ++X, P += 4) {
                    Ink += P[3]*(std::max({P[0],P[1],P[2]})-std::min({P[0],P[1],P[2]}));
                    Weight += P[3];
                }
            }
            return Weight > 0 ? Ink/Weight : 0;
        }
        Tint MeasureTint(const QImage& Page, QRect Area, const QImage& Pattern, double Strength)
        {
            constexpr int R = 8;
            const auto Split = [](const uchar* V) {
                const float L = .299f*V[0]+.587f*V[1]+.114f*V[2];
                return std::array<float,3>{V[0]-L,V[1]-L,V[2]-L};
            };
            if (Saturation(Pattern) < 10) return {};
            const auto Around = Area.adjusted(-R-2,-R-2,R+2,R+2).intersected(Page.rect());
            const auto Input = Page.copy(Around).convertToFormat(QImage::Format_RGBA8888);
            if (Input.isNull()) throw std::bad_alloc();
            const int W = Around.width(), H = Around.height();
            Colors Seen(size_t(W)*H), Mark(size_t(W)*H);
            for (int Y = 0; Y < H; ++Y)
                for (int X = 0; X < W; ++X) Seen[Y*W+X] = Split(Input.constScanLine(Y)+4*X);
            const auto Base = Average(Seen,Around.size(),R);
            const auto Shift = Area.topLeft()-Around.topLeft();
            for (int Y = std::max(0,-Shift.y()); Y < Area.height() && Y+Shift.y() < H; ++Y)
                for (int X = std::max(0,-Shift.x()); X < Area.width() && X+Shift.x() < W; ++X) {
                    const auto* P = Pattern.constScanLine(Y)+4*X;
                    if (!P[3]) continue;
                    const int J = (Y+Shift.y())*W+X+Shift.x();
                    const auto Color = Split(P);
                    for (int C = 0; C < 3; ++C) Mark[J][C] = float(std::min(1.,P[3]*Strength/255)*(Color[C]-Base[J][C]));
                }
            // JPEG은 색을 두 화소마다 담으므로 그만큼 흐린 값끼리 견준다.
            for (auto* Data : {&Seen,&Mark}) {
                *Data = Average(*Data,Around.size(),1);
                const auto Wide = Average(*Data,Around.size(),R);
                for (size_t J = 0; J < Wide.size(); ++J) for (int C = 0; C < 3; ++C) (*Data)[J][C] -= Wide[J][C];
            }
            double Both = 0, Own = 0, Other = 0;
            int Count = 0;
            for (size_t J = 0; J < Mark.size(); ++J) {
                if (std::max({std::abs(Mark[J][0]),std::abs(Mark[J][1]),std::abs(Mark[J][2])}) <= 1.5f) continue;
                ++Count;
                for (int C = 0; C < 3; ++C) {
                    Both += Mark[J][C]*Seen[J][C];
                    Own += Mark[J][C]*Mark[J][C];
                    Other += Seen[J][C]*Seen[J][C];
                }
            }
            if (Count < 40) return {};
            return {Both/Own,Both/std::sqrt(Own*Other+1e-6),std::sqrt(Own/Count)};
        }

        // Learned 는 둘 다 여러 장에서 배운 견본일 때다.
        bool Smoother(const QImage& Page, const Match& A, const Match& B, bool Learned)
        {
            const auto Both = A.area_.intersected(B.area_);
            if (Both.width()*Both.height()*2 < std::max(A.area_.width()*A.area_.height(),B.area_.width()*B.area_.height())) return false;
            if (A.tint_ >= 0 && B.tint_ >= 0 && std::abs(A.tint_-B.tint_) > .15) return A.tint_ > B.tint_;
            const auto Input = Page.copy(Both).convertToFormat(QImage::Format_RGBA8888);
            if (Input.isNull()) throw std::bad_alloc();
            const int W = Both.width(), H = Both.height();
            const auto Pixel = [&](const Match& M,int X,int Y) {
                return M.pattern_.constScanLine(Y+Both.y()-M.area_.y())+4*(X+Both.x()-M.area_.x());
            };
            // 밝기와 두 색차. 흑백 원화에 색 글자를 얹은 표식은 망점 위에서도 색차로 가려진다.
            const auto Clean = [&](const Match& M,int X,int Y) {
                const auto *P = Pixel(M,X,Y), *V = Input.constScanLine(Y)+4*X;
                const float K = P[3]/255.f, T = std::max(.14f,1-K);
                float C[3];
                for (int I = 0; I < 3; ++I) C[I] = std::clamp((V[I]-P[I]*K)/T,0.f,255.f);
                return std::array<float,3>{.299f*C[0]+.587f*C[1]+.114f*C[2],C[0]-C[1],C[2]-C[1]};
            };
            double Rough[2]{}, Tint[2]{};
            int Count = 0, Blind[2]{};
            for (int Y = 1; Y < H; ++Y) {
                for (int X = 1; X < W; ++X) {
                    const auto *P = Pixel(A,X,Y), *Q = Pixel(B,X,Y);
                    // 로고의 글자가 본디 불투명하면 흰 종이에서는 상대 견본도 그만큼 짙다. 한쪽에만 있는 짙은 잉크만 센다.
                    const auto Depth = [](const uchar* Cell) { return Cell[3]*(255-qGray(Cell[0],Cell[1],Cell[2]))/255; };
                    Blind[0] += P[3] > HoleAlpha*255 && Depth(P) > Depth(Q)+64;
                    Blind[1] += Q[3] > HoleAlpha*255 && Depth(Q) > Depth(P)+64;
                    if (std::max(P[3],Q[3]) > HoleAlpha*255) continue;
                    int Change = 0;
                    for (int C = 0; C < 3; ++C) Change = std::max(Change,std::abs(P[3]*(255-P[C])-Q[3]*(255-Q[C]))/255);
                    if (Change < 16) continue;
                    ++Count;
                    int Side = 0;
                    for (const auto* M : {&A,&B}) {
                        const auto V = Clean(*M,X,Y), L = Clean(*M,X-1,Y), U = Clean(*M,X,Y-1);
                        Rough[Side] += std::abs(V[0]-L[0])+std::abs(V[0]-U[0]);
                        for (int C = 1; C < 3; ++C) Tint[Side] += std::abs(V[C]-L[C])+std::abs(V[C]-U[C]);
                        ++Side;
                    }
                }
            }
            // 내장 견본은 로고의 일부만 담기도 하므로, 배운 견본끼리만 견준다. 장마다 같은 자리에 찍힌 쪽수와 잡지 이름까지 배운 견본은 그것을 지울수록 매끄럽다. 그런 화소가 훨씬 많은 쪽은 고르지 않는다.
            if (const int Most = std::max(Blind[0],Blind[1]), Least = std::min(Blind[0],Blind[1]); Learned && Most > 2*Least+W*H/200) return Blind[0] < Blind[1];
            if (Count < 40) return false;
            const auto Gap = [&](const double (&V)[2]) { return (V[0]-V[1])/(V[0]+V[1]+Count); };
            return Gap(Rough)+2*Gap(Tint) < 0;
        }
    }

    namespace
    {
        // 검은 바탕 위의 검은 글자처럼 거의 묻힌 표식은 세기가 약하게 나온다. 자리를 조금만 옮겨도 사라지는 세기라면
        // 그림의 결과 우연히 닮은 것이 아니다.
        bool Buried(const QImage& Page, QRect Here, const Outline& O, double Strength)
        {
            constexpr int Far = 14, Step = 7;
            if (Strength < .2) return false;
            const auto Wide = Here.adjusted(-Far,-Far,Far,Far).intersected(Page.rect());
            const auto Input = Page.copy(Wide).convertToFormat(QImage::Format_RGBA8888);
            if (Input.isNull()) throw std::bad_alloc();
            const auto G = Gradients(Input);
            int Count = 0;
            for (int Y = -Far; Y <= Far; Y += Step)
                for (int X = -Far; X <= Far; X += Step) {
                    const auto Moved = Here.translated(X,Y);
                    if ((!X && !Y) || !Wide.contains(Moved)) continue;
                    if (std::abs(Measure(O,G,Wide.width(),Moved.topLeft()-Wide.topLeft()).strength_)*5 > Strength) return false;
                    ++Count;
                }
            return Count >= 6;
        }
    }

    QList<Match> Locate(const QImage& Page, QSize Original, const QList<Mark>& Marks, std::stop_token Stop)
    {
        QList<Match> Found, Close;
        if (Original.isEmpty()) Original = Page.size();
        if (!Fits(Page.size()) || !Fits(Original) || Stop.stop_requested()) return {};
        const double Rx = double(Page.width()) / Original.width(), Ry = double(Page.height()) / Original.height();
        for (int I = 0; I < Marks.size(); ++I) {
            const auto& M = Marks[I];
            if (Stop.stop_requested()) return {};
            if (M.printed_ || !Valid(M) ||
                ((M.page_.width() > M.page_.height()) != (Original.width() > Original.height()))) continue;
            const auto Center = Map(M.center_, Original, M.page_, M.anchor_, M.scaling_);
            const double S = Scale(Original, M.page_, M.scaling_);
            const QSizeF Dims(M.pattern_.width() * S * Rx, M.pattern_.height() * S * Ry);
            if (Dims.width() > Page.width() + 2 || Dims.height() > Page.height() + 2 ||
                !Fits(Dims.toSize(), MaxPattern * 2)) continue;
            const auto Size = Dims.toSize();
            const QPoint Pos(qRound(Center.x()*Rx - Size.width()*.5), qRound(Center.y()*Ry - Size.height()*.5));
            const int Radius = std::clamp(qRound(3 * Rx), 2, 6);
            const auto Window = QRect(Pos, Size).adjusted(-Radius,-Radius,Radius,Radius).intersected(Page.rect());
            if (Window.isEmpty()) continue;
            const auto Input = Page.copy(Window).convertToFormat(QImage::Format_RGBA8888);
            if (Input.isNull()) throw std::bad_alloc();
            const auto Pattern = Resize(M.pattern_,Size), Mask = Resize(M.mask_,Size);
            const auto G = Gradients(Input);
            const QRect Feasible(Window.topLeft(),Window.size()-Size+QSize(1,1));
            if (Feasible.isEmpty()) continue;
            const auto Predicted = QPoint(std::clamp(Pos.x(),Feasible.left(),Feasible.right()),
                std::clamp(Pos.y(),Feasible.top(),Feasible.bottom()));
            auto Here = Predicted;
            const auto O = Predict(Pattern,Mask,Input,Here-Window.topLeft(),M.strength_,Stop);
            if (O.on_.size() < 30) continue;
            const auto Limit = Resize(M.hole_,Size);
            auto Core = Plane(Size);
            bool Any = false;
            for (int Y = 0; Y < Size.height(); ++Y) {
                const auto* P = Pattern.constScanLine(Y);
                auto* Row = Core.scanLine(Y);
                for (int X = 0; X < Size.width(); ++X)
                    if (P[X*4+3]*M.strength_ > HoleAlpha*255) { Row[X] = 255; Any = true; }
            }
            const auto Holes = Any ? GrowHoles(Core,Limit) : Core;
            auto Test = Measure(O,G,Window.width(),Here-Window.topLeft(),&Holes);
            // 책에서 배운 정확한 자리에서는 세기만 판정한다. 축소판과 다른
            // 장 크기, 이전 책의 견본은 좌표를 반올림하면서 어긋날 수 있다.
            if (Original != M.page_ || Original != Page.size() || (M.samples_ <= 1 && !Test.Verdict())) {
                double Quality = Test.strength_-.02*Test.remaining_;
                for (int Y = Feasible.top(); Y <= Feasible.bottom(); ++Y) {
                    if (Stop.stop_requested()) return {};
                    for (int X = Feasible.left(); X <= Feasible.right(); ++X) {
                        const QPoint P(X,Y);
                        if (P == Predicted) continue;
                        const auto Probe = Measure(O,G,Window.width(),P-Window.topLeft(),&Holes);
                        const double Value = Probe.strength_-.02*Probe.remaining_-.01;
                        if (Value > Quality) {
                            Quality = Value;
                            Test = Probe;
                            Here = P;
                        }
                    }
                }
            }
            if (Here != Predicted) {
                const auto Aligned = Predict(Pattern,Mask,Input,Here-Window.topLeft(),M.strength_,Stop);
                Test = Measure(Aligned,G,Window.width(),Here-Window.topLeft(),&Holes);
            }
            // 문턱에 조금 못 미친 판도 같은 자리의 다른 판과 견줄 때는 쓴다.
            const auto Color = MeasureTint(Page,QRect(Here,Size),Pattern,M.strength_);
            const bool Present = Test.Verdict() || !M.fitted_.isEmpty() || Color.Found() || Buried(Page,QRect(Here,Size),O,Test.strength_);
            if (!Present && Test.strength_ < .45) continue;
            Match Best;
            Best.index_ = I;
            Best.area_ = QRect(Here,Size);
            Best.score_ = 1/(1+std::abs((Color.Found() && !Test.Verdict() ? Color.slope_ : Test.strength_)-1)+.02*Test.remaining_);
            if (Color.Usable()) Best.tint_ = std::max(0.,Color.match_);
            // 이 장에 맞춰 짙기를 이미 잰 표식은 진한 판이 아니다. 견본의 가장자리가 흐리면 여기서는 획이 더 세게 보인다.
            Best.strong_ = Test.Verdict() == 2 && M.fitted_.isEmpty();
            Best.pattern_ = Pattern;
            Best.mask_ = Mask;
            Best.hole_ = Resize(Best.strong_ ? ReadBody(M) : M.hole_,Size);
            (Present ? Found : Close).append(Best);
        }
        std::stable_sort(Found.begin(), Found.end(), [](const Match& A, const Match& B) { return A.score_ > B.score_; });
        const auto Learned = [&](const Match& A, const Match& B) {
            return std::min(Marks[A.index_].samples_,Marks[B.index_].samples_) >= 4 && !Marks[A.index_].solid_ && !Marks[B.index_].solid_;
        };
        // 로고는 같고 그 위의 글자만 옮겨 찍힌 두 판은 점수가 거의 같다. 서로 다른 화소만 풀어 보고 매끄러운 쪽을 남긴다.
        for (auto& F : Found)
            for (const auto& C : Close)
                if (!F.strong_ && !C.strong_ && Smoother(Page,C,F,Learned(C,F))) F = C;
        for (qsizetype I = 0; I+1 < Found.size(); ++I)
            for (qsizetype J = I+1; J < Found.size(); ++J)
                if (Found[I].strong_ == Found[J].strong_ && Smoother(Page,Found[J],Found[I],Learned(Found[J],Found[I]))) Found.swapItemsAt(I,J);
        QList<Match> Result;
        for (const auto& F : Found) {
            // 같은 위치의 다른 판에 역계산을 두 번 하면 획이 음각으로 남는다.
            if (std::none_of(Result.begin(), Result.end(), [&](const Match& R) {
                return R.area_.contains(F.area_.center()) || F.area_.contains(R.area_.center());
            })) Result.append(F);
            if (Result.size() == 6) break;
        }
        return Result;
    }
}
}
