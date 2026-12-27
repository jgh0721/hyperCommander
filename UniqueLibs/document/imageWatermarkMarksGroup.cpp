#include "stdafx.h"
#include "imageWatermarkMarks.hpp"
/// 모듈

/// UIs

/// 기타 헤더파일
#include "imageWatermarkKernels.hpp"

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHash>
#include <QLineF>
#include <QSet>
#include <optional>

namespace hc::document::watermark
{
    using namespace detail;
    namespace
    {
        // 폭 700으로 맞춘 장을 20×10 칸으로 나눈다. 위쪽 절반은 윗변, 아래쪽 절반은 아랫변에서 세어
        // 높이가 조금 다른 장에서도 가장자리의 표식이 같은 칸에 온다.
        constexpr int CellW = 20, CellH = 10, Columns = 35, Rows = 100, Code = MarkTrace::Code;
        constexpr float Unit = 300;
        constexpr int Kindred = int(.55f*Unit*Unit);

        // 칸 하나의 윤곽 방향 400개를 부호만 다른 합 64개로 줄인다. 두 칸의 내적이 거의 보존되므로
        // 모든 장의 화소를 들고 있지 않아도 어느 장끼리 같은 획을 가졌는지 비교할 수 있다.
        const std::array<std::array<float,Code>,2*CellW*CellH>& Signs()
        {
            static const auto Table = [] {
                std::array<std::array<float,Code>,2*CellW*CellH> T{};
                quint64 State = 0x9e3779b97f4a7c15ull;
                for (auto& Row : T) {
                    State ^= State << 13;
                    State ^= State >> 7;
                    State ^= State << 17;
                    const quint64 Bits = State*0x2545f4914f6cdd1dull;
                    for (int I = 0; I < Code; ++I) Row[I] = (Bits >> I) & 1 ? 1.f : -1.f;
                }
                return T;
            }();
            return Table;
        }

        int Dot(const qint8* A, const qint8* B)
        {
            int Sum = 0;
            for (int I = 0; I < Code; ++I) Sum += int(A[I])*B[I];
            return Sum;
        }

        struct Party
        {
            std::vector<int> votes_;
            int cells_ = 0;
            std::vector<bool> Core() const
            {
                const int Top = *std::max_element(votes_.begin(),votes_.end());
                std::vector<bool> Result(votes_.size());
                for (size_t I = 0; I < votes_.size(); ++I) Result[I] = votes_[I] && votes_[I]*3 >= Top;
                return Result;
            }
        };

        double Overlap(const std::vector<bool>& A, const std::vector<bool>& B)
        {
            int Both = 0, Any = 0;
            for (size_t I = 0; I < A.size(); ++I) { Both += A[I] && B[I]; Any += A[I] || B[I]; }
            return Any ? double(Both)/Any : 0;
        }
    }

    MarkTrace TracePage(const MarkSample& Page, std::stop_token Stop)
    try {
        MarkTrace T{Page.page_,Page.original_.isEmpty() ? Page.image_.size() : Page.original_,{},{},{}};
        const int W = Columns*CellW;
        const int H = int(std::nearbyint(double(W)*T.size_.height()/T.size_.width()));
        if (Page.image_.isNull() || H < 2*CellH || H > 4*W || !Fits(Page.image_.size())) return T;
        const auto Gray = Reduce(GrayImage(Page.image_),QSize(W,H),Stop);
        if (Gray.isNull()) return T;
        const auto Tone = Reduce(Gray,QSize(MarkTrace::ToneW,MarkTrace::ToneH),Stop);
        for (int Y = 0; Y < Tone.height(); ++Y) T.tone_.insert(T.tone_.end(),Tone.constScanLine(Y),Tone.constScanLine(Y)+Tone.width());
        const auto& Table = Signs();
        const int Half = std::min(Rows,H/2/CellH);
        for (int Side : {0,1}) for (int R = 0; R < Half; ++R) {
            if (Stop.stop_requested()) return T;
            const int Top = Side ? H-(R+1)*CellH : R*CellH;
            for (int C = 0; C < Columns; ++C) {
                float U[2*CellW*CellH], Xx = 0, Yy = 0, Xy = 0;
                for (int Y = 0; Y < CellH; ++Y) {
                    const auto *A = Gray.constScanLine(std::max(0,Top+Y-1)), *B = Gray.constScanLine(Top+Y);
                    const auto* D = Gray.constScanLine(std::min(H-1,Top+Y+1));
                    for (int X = 0; X < CellW; ++X) {
                        const int I = C*CellW+X, L = std::max(0,I-1), N = std::min(W-1,I+1);
                        const float Dx = .25f*(A[N]-A[L]+2*(B[N]-B[L])+D[N]-D[L]);
                        const float Dy = .25f*(D[L]-A[L]+2*(D[I]-A[I])+D[N]-A[N]);
                        const float Length = std::sqrt(Dx*Dx+Dy*Dy)+.001f, K = std::min(1.f,Length/12)/Length;
                        auto* V = U+2*(Y*CellW+X);
                        V[0] = Dx*K;
                        V[1] = Dy*K;
                        Xx += V[0]*V[0];
                        Yy += V[1]*V[1];
                        Xy += V[0]*V[1];
                    }
                }
                // 빈 종이와 한 방향뿐인 칸선은 다른 장과 우연히 같아진다.
                const float Energy = Xx+Yy;
                if (Energy < .15f*CellW*CellH || std::sqrt((Xx-Yy)*(Xx-Yy)+4*Xy*Xy) > .85f*Energy) continue;
                std::array<float,Code> Sum{};
                for (int I = 0; I < 2*CellW*CellH; ++I) {
                    const float V = U[I];
                    if (V == 0) continue;
                    for (int J = 0; J < Code; ++J) Sum[J] += V*Table[I][J];
                }
                float Norm = 0;
                for (float V : Sum) Norm += V*V;
                Norm = Unit/std::sqrt(Norm+.001f);
                T.cells_.push_back(quint16((Side*Rows+R)*Columns+C));
                for (float V : Sum) T.codes_.push_back(qint8(std::clamp(int(std::nearbyint(V*Norm)),-127,127)));
            }
        }
        return T;
    } catch (...) { return {}; }

    QList<QList<int>> detail::GroupPages(const QList<MarkTrace>& Traces, std::stop_token Stop)
    try {
        const int N = int(Traces.size());
        std::vector<std::vector<std::pair<int,const qint8*>>> Cells(2*Rows*Columns);
        for (int I = 0; I < N; ++I)
            for (size_t K = 0; K < Traces[I].cells_.size(); ++K)
                Cells[Traces[I].cells_[K]].emplace_back(I,Traces[I].codes_.data()+K*Code);
        std::vector<Party> Parties;
        for (const auto& Cell : Cells) {
            if (Stop.stop_requested()) return {};
            const int A = int(Cell.size());
            if (A < MinimumGroup) continue;
            std::vector<uchar> Near(A*A);
            std::vector<int> Degree(A);
            for (int I = 0; I < A; ++I) for (int J = I+1; J < A; ++J) {
                if (Dot(Cell[I].second,Cell[J].second) < Kindred) continue;
                Near[I*A+J] = Near[J*A+I] = 1;
                ++Degree[I];
                ++Degree[J];
            }
            // 이웃이 가장 많은 장을 가운데에 두고 한 무리씩 떼어 낸다.
            for (;;) {
                const int Center = int(std::max_element(Degree.begin(),Degree.end())-Degree.begin());
                if (Degree[Center]+1 < MinimumGroup) break;
                std::vector<bool> Set(N);
                for (int J = 0; J < A; ++J) {
                    if (Degree[J] < 0 || (J != Center && !Near[Center*A+J])) continue;
                    Set[Cell[J].first] = true;
                    Degree[J] = -1;
                    for (int I = 0; I < A; ++I) if (Near[J*A+I] && Degree[I] > 0) --Degree[I];
                }
                double Best = .35;
                Party* Home = nullptr;
                for (auto& P : Parties) if (const auto V = Overlap(P.Core(),Set); V > Best) { Best = V; Home = &P; }
                if (!Home) Home = &Parties.emplace_back(Party{std::vector<int>(N),0});
                for (int I = 0; I < N; ++I) Home->votes_[I] += Set[I];
                ++Home->cells_;
            }
        }
        std::stable_sort(Parties.begin(),Parties.end(),[](const Party& A,const Party& B) { return A.cells_ > B.cells_; });
        QList<QList<int>> Result;
        std::vector<std::vector<bool>> Taken;
        for (const auto& P : Parties) {
            if (P.cells_ < 3) break;
            const auto Core = P.Core();
            const int Count = int(std::count(Core.begin(),Core.end(),true));
            if (Count < MinimumGroup) continue;
            if (std::any_of(Taken.begin(),Taken.end(),[&](const auto& Other) { return Overlap(Other,Core) > .6; })) continue;
            Taken.push_back(Core);
            QList<int> Pages;
            for (int I = 0; I < N; ++I) if (Core[I]) Pages.append(Traces[I].page_);
            Result.append(Pages);
            if (Result.size() == 6) break;
        }
        return Result;
    } catch (...) { return {}; }

    namespace
    {
        // 구멍은 좌우의 남은 화소를 이어 메운다. 흔적이 남았는지만 보므로 원화를 그려 낼 필요는 없다.
        void Bridge(QImage& Image, const MarkHole& Hole)
        {
            for (int Y = 0; Y < Hole.mask_.height(); ++Y) {
                const int V = Y+Hole.area_.y();
                if (V < 0 || V >= Image.height()) continue;
                auto* Row = Image.scanLine(V);
                const auto* Skip = Hole.mask_.constScanLine(Y);
                for (int X = 0; X < Hole.mask_.width(); ++X) {
                    if (!Skip[X]) continue;
                    int End = X;
                    while (End+1 < Hole.mask_.width() && Skip[End+1]) ++End;
                    const int L = X+Hole.area_.x()-1, R = End+Hole.area_.x()+1;
                    const int A = L >= 0 ? Row[std::min(L,Image.width()-1)] : R < Image.width() ? Row[R] : 255;
                    const int B = R < Image.width() ? Row[std::max(0,R)] : A;
                    for (int U = std::max(0,L+1); U < std::min(R,Image.width()); ++U) Row[U] = uchar(A+(B-A)*(U-L)/(R-L));
                    X = End;
                }
            }
        }

        // 아는 표식을 모두 지운 뒤에도 같은 자리에 반복되는 흔적
        QList<QRect> Leftovers(const QList<MarkSample>& Samples, const QList<Mark>& Known, std::stop_token Stop)
        {
            std::vector<Sample> Book;
            for (const auto& S : Samples) {
                if (Stop.stop_requested()) return {};
                const auto Done = RepairMarks(S.image_,S.original_,Known,Stop);
                auto Gray = GrayImage(Done.image_.isNull() ? S.image_ : Done.image_);
                Gray.detach();
                for (const auto& Hole : Done.holes_) Bridge(Gray,Hole);
                if (!Fits(Gray.size(),2000000)) Gray = Gray.scaled(QSize(1200,1666),Qt::KeepAspectRatio,Qt::SmoothTransformation);
                Book.push_back({&S,S.original_,Gray});
            }
            QList<QRect> Areas;
            for (const auto& C : Detect(Book,Reference(Book).toSize(),Stop)) if (C.Accepted()) Areas.append(C.area_);
            return Areas;
        }

        // 획 사이로 원화가 비치는 장의 수. 책에 인쇄된 제목이나 장식은 언제나 저만의 빈자리에 놓인다.
        int Crossed(const Mark& M, const QList<MarkSample>& Samples)
        {
            int Count = 0;
            const auto Corner = (M.center_-QRectF(M.pattern_.rect()).center()).toPoint();
            const auto Paper = M.pattern_.text(QStringLiteral("paper")).toUInt();
            const auto Near = Expand(M.mask_,4,4), Edge = Expand(M.mask_,1,1);
            for (const auto& S : Samples) {
                if (S.original_ != M.page_ || S.image_.size() != M.page_) continue;
                const auto Gray = GrayImage(S.image_.copy(QRect(Corner,M.pattern_.size())));
                int Seen = 0, Dark = 0;
                for (int Y = 0; Y < Gray.height(); ++Y) {
                    const auto *Row = Gray.constScanLine(Y), *In = Near.constScanLine(Y), *Skip = Edge.constScanLine(Y);
                    for (int X = 0; X < Gray.width(); ++X) {
                        if (!In[X] || Skip[X]) continue;
                        ++Seen;
                        Dark += Row[X] < qGray(Paper)-60;
                    }
                }
                Count += Seen && Dark*20 > Seen;
            }
            return Count;
        }

        // 저장본에는 다른 책의 표식도 있다. 이 장들에 정말 찍혀 있을 때만 근거로 삼는다.
        bool Stamped(const Mark& M, const QList<MarkSample>& Samples, std::stop_token Stop)
        {
            const auto Count = std::count_if(Samples.cbegin(),Samples.cend(),[&](const auto& S) { return !RecognizeMarks(S,{M},Stop).isEmpty(); });
            return Count > 0 && Count*2 >= Samples.size();
        }
    }

    QList<Mark> detail::LearnGroup(const QList<MarkSample>& Samples, const QList<Mark>& Known, std::stop_token Stop)
    try {
        if (Samples.size() < MinimumGroup) return {};
        const auto Left = Leftovers(Samples,Known,Stop);
        if (Left.isEmpty()) return {};
        const auto Found = LearnMarks(Samples,{},Stop);
        const int Odd = int(std::count_if(Samples.cbegin(),Samples.cend(),[](const auto& S) { return S.page_ & 1; }));
        // 왼쪽 장이나 오른쪽 장에만 있는 반복은 면주다. 표식은 넘긴 순서대로 찍혀 양쪽에 섞인다.
        const bool OneSide = std::min(Odd,int(Samples.size())-Odd)*8 < Samples.size();
        const int Needed = std::max(2,int(Samples.size()+5)/6);
        QList<Mark> Result;
        int Crossing = 0;
        bool Plate = false;
        for (const auto& M : Found) {
            const QRect Area((M.center_-QRectF(M.pattern_.rect()).center()).toPoint(),M.pattern_.size());
            if (std::none_of(Left.cbegin(),Left.cend(),[&](const QRect& R) { return R.intersects(Area); })) continue;
            Crossing = std::max(Crossing,Crossed(M,Samples));
            // 이미 표식으로 확인된 자리의 다른 판은 인쇄물인지 다시 묻지 않는다.
            Plate = Plate || std::any_of(Known.cbegin(),Known.cend(),[&](const Mark& K) {
                return !K.printed_ && SamePlace(M,K) && Stamped(K,Samples,Stop);
            });
            if (!M.printed_) Result.append(M);
        }
        // 쪽 번호와 머리글은 언제나 빈 여백에 있고 책마다 달라 표식 목록만 채운다.
        return Stop.stop_requested() || (!Plate && (OneSide || Crossing < Needed)) ? QList<Mark>{} : Result;
    } catch (...) { return {}; }

    bool detail::SamePlace(const Mark& A, const Mark& B)
    {
        return QLineF(A.center_,Map(B.center_,A.page_,B.page_,B.anchor_,B.scaling_)).length() < std::max(8.,A.pattern_.width()*.2);
    }

    // 덜 지우면 획이, 지나치게 지우면 얼룩과 잡음이 남아 밝기 변화가 늘어난다. 덜 지운 자리는 망점의 대비도 낮으므로
    // 뚜렷한 변화는 세기와 관계없이 같은 값으로 치고, 망점이 많은 장에 묻히지 않도록 장마다 비율로 견준다.
    double detail::Rougher(const Mark& Old, const Mark& New, const QList<MarkSample>& Samples, QRect Area, std::stop_token Stop)
    {
        const auto Measure = [&](const MarkSample& S, const Mark& M) {
            const auto Done = RepairMarks(S.image_,S.original_,{M},Stop);
            auto Gray = GrayImage(Done.image_.isNull() ? S.image_ : Done.image_);
            Gray.detach();
            for (const auto& Hole : Done.holes_) Bridge(Gray,Hole);
            const auto Box = Area.intersected(Gray.rect().adjusted(1,1,0,0));
            double Sum = 0;
            for (int Y = Box.top(); Y <= Box.bottom(); ++Y) {
                const auto *Row = Gray.constScanLine(Y), *Above = Gray.constScanLine(Y-1);
                for (int X = Box.left(); X <= Box.right(); ++X)
                    Sum += std::clamp(std::abs(Row[X]-Row[X-1])-3,0,12)+std::clamp(std::abs(Row[X]-Above[X])-3,0,12);
            }
            return Sum;
        };
        const double Floor = .2*Area.width()*Area.height();
        double Total = 0;
        for (const auto& S : Samples) {
            if (Stop.stop_requested()) return 0;
            Total += std::log((Measure(S,New)+Floor)/(Measure(S,Old)+Floor));
        }
        return Samples.isEmpty() ? 0 : Total/Samples.size();
    }

    namespace
    {
        // 불투명도는 표식 밑이 흰 종이인 장과 어두운 장이 함께 있어야 정해진다. 여백에 걸친 쪽은 고른 표본이 모두 희어
        // 실제보다 진하게 배우고, 여백까지 그림이 찬 장에서 얼룩이 된다. 칸마다 어두운 장과 밝은 장이 고루 들도록 고른다.
        QList<int> Contrasting(const QList<MarkTrace>& Traces, const QSet<int>& Pages, const Mark& M, int Most)
        {
            constexpr int W = MarkTrace::ToneW, H = MarkTrace::ToneH;
            const auto Corner = M.center_-QRectF(M.pattern_.rect()).center();
            const int Left = std::clamp(int(Corner.x()*W/M.page_.width()),0,W-1), Top = std::clamp(int(Corner.y()*H/M.page_.height()),0,H-1);
            const int Right = std::clamp(int((Corner.x()+M.pattern_.width())*W/M.page_.width()),Left,W-1);
            const int Bottom = std::clamp(int((Corner.y()+M.pattern_.height())*H/M.page_.height()),Top,H-1);
            struct Range { int low_ = 255, high_ = 0; std::array<float,5> dark_{}; std::array<float,3> light_{}; };
            const int Wide = Right-Left+1;
            std::vector<Range> Cells(size_t(Wide)*(Bottom-Top+1));
            const auto Visit = [&](const MarkTrace& T, auto Action) {
                for (int Y = Top; Y <= Bottom; ++Y) for (int X = Left; X <= Right; ++X) Action(Cells[(Y-Top)*Wide+X-Left],int(T.tone_[Y*W+X]));
            };
            std::vector<const MarkTrace*> Rest;
            for (const auto& T : Traces) {
                if (!Pages.contains(T.page_) || T.size_ != M.page_ || T.tone_.size() != size_t(W*H)) continue;
                Rest.push_back(&T);
                Visit(T,[](Range& C, int V) { C.low_ = std::min(C.low_,V); C.high_ = std::max(C.high_,V); });
            }
            // 배열의 첫 값이 지금까지 고른 장 가운데 가장 모자란 값이다.
            const auto Better = [](auto& Kept, float V, bool Store) {
                const float Gain = std::max(0.f,V-Kept[0]);
                if (Store && Gain > 0) { Kept[0] = V; std::sort(Kept.begin(),Kept.end()); }
                return Gain;
            };
            QList<int> Result;
            while (!Rest.empty() && Result.size() < Most) {
                size_t Best = 0;
                float Value = 0;
                const auto Weigh = [&](const MarkTrace& T, bool Store) {
                    float Sum = 0;
                    Visit(T,[&](Range& C, int V) {
                        const float Span = float(std::max(40,C.high_-C.low_));
                        Sum += Better(C.dark_,(C.high_-V)/Span,Store)+Better(C.light_,(V-C.low_)/Span,Store);
                    });
                    return Sum;
                };
                for (size_t I = 0; I < Rest.size(); ++I)
                    if (const float V = Weigh(*Rest[I],false); V > Value) { Value = V; Best = I; }
                if (Value <= 0) break;
                Weigh(*Rest[Best],true);
                Result.append(Rest[Best]->page_);
                Rest.erase(Rest.begin()+Best);
            }
            return Result;
        }

        float Contrast(const std::array<float,3>& A, const std::array<float,3>& B)
        {
            return std::max({std::abs(A[0]-B[0]),std::abs(A[1]-B[1]),std::abs(A[2]-B[2])});
        }
        Colors Raw(const std::vector<float>& Seen, const std::vector<float>& Real)
        {
            Colors Result(Seen.size());
            for (size_t J = 0; J < Seen.size(); ++J) Result[J] = {Seen[J],Real[J],0};
            return Result;
        }
        // 잉크가 분명한 화소의 불투명도가 한 값에 몰려 있으면 그 값, 여러 불투명도가 섞인 그림이면 0
        float Even(const std::vector<float>& Through, const std::vector<float>& Real, const Colors& White, const Colors& Weight,
            const std::array<float,3>& Base)
        {
            constexpr int Bins = 200, Near = 8;
            std::array<double,Bins+1> Count{};
            double All = 0;
            for (size_t J = 0; J < Through.size(); ++J) {
                if (Weight[J][0] == 1 || Contrast(White[J],Base) < 25) continue;
                const double K = std::min(Real[J],3000.f);
                Count[std::clamp(int((1-Through[J])*Bins+.5f),0,Bins)] += K;
                All += K;
            }
            double Best = 0;
            int Peak = 0;
            for (int I = Near; I <= Bins-Near; ++I) {
                double Sum = 0;
                for (int D = -Near; D <= Near; ++D) Sum += Count[I+D];
                if (Sum > Best) { Best = Sum; Peak = I; }
            }
            return Best > .7*All ? float(Peak)/Bins : 0;
        }

        // 흰 종이 위에서 보이는 모습은 정확히 배우지만 불투명도는 어두운 장이 모자라면 낮게 배운다. 표식을 지운 자리가
        // 둘레와 이어지게 하는 투과율을 넓은 둘레에서 좁은 둘레로 좁혀 가며 다시 맞춘다.
        std::optional<Mark> Balance(Mark M, const QList<MarkSample>& Samples, std::stop_token Stop)
        {
            constexpr int Margin = 24;
            const QRect Own((M.center_-QRectF(M.pattern_.rect()).center()).toPoint(),M.pattern_.size());
            const auto Area = Own.adjusted(-Margin,-Margin,Margin,Margin).intersected(QRect({},M.page_));
            const auto Shift = Own.topLeft()-Area.topLeft();
            const int W = Area.width(), H = Area.height(), N = W*H;
            const auto Level = M.pattern_.text(QStringLiteral("paper")).toUInt();
            const auto Paper = Level ? QRgb(Level) : qRgb(255,255,255);
            const std::array<float,3> Base{float(qRed(Paper)),float(qGreen(Paper)),float(qBlue(Paper))};
            Colors White(N,Base), Weight(N,{1,1,1});
            std::vector<float> Through(N,1), Most(N,1);
            for (int Y = 0; Y < Own.height(); ++Y) {
                const auto* P = M.pattern_.constScanLine(Y);
                for (int X = 0; X < Own.width(); ++X, P += 4) {
                    const QPoint At = QPoint(X,Y)+Shift;
                    if (!QRect(0,0,W,H).contains(At) || !(M.mask_.constScanLine(Y)[X] || M.hole_.constScanLine(Y)[X])) continue;
                    const int J = At.y()*W+At.x();
                    const float A = float(std::min(1.,P[3]*M.strength_/255));
                    Through[J] = 1-A;
                    Weight[J].fill(.003f);
                    for (int C = 0; C < 3; ++C) {
                        White[J][C] = Base[C]*(1-A)+A*P[C];
                        Most[J] = std::min(Most[J],White[J][C]/Base[C]);
                    }
                }
            }
            std::vector<Colors> Lost; // 흰 종이일 때보다 어두운 만큼. 표식 밑에서는 투과율이 곱해져 있다.
            for (const auto& S : Samples) {
                const auto Input = S.image_.copy(Area).convertToFormat(QImage::Format_RGBA8888);
                if (Input.isNull()) throw std::bad_alloc();
                auto& Out = Lost.emplace_back(N);
                for (int Y = 0; Y < H; ++Y) for (int X = 0; X < W; ++X) for (int C = 0; C < 3; ++C)
                    Out[Y*W+X][C] = White[Y*W+X][C]-Input.constScanLine(Y)[4*X+C];
            }
            const auto Blur = [&](const Colors& V, int R) { return Average(Average(V,Area.size(),R),Area.size(),R); };
            for (const int R : {29,22,14,9,7,6}) {
                const auto Share = Blur(Weight,R);
                std::vector<float> Seen(N), Real(N);
                std::vector<Colors> Means, Trusts;
                for (const auto& Page : Lost) {
                    if (Stop.stop_requested()) return {};
                    Colors First(N), Second(N);
                    for (int J = 0; J < N; ++J) for (int C = 0; C < 3; ++C) {
                        const float V = Page[J][C]/std::max(.14f,Through[J]);
                        First[J][C] = V*Weight[J][C];
                        Second[J][C] = V*First[J][C];
                    }
                    First = Blur(First,R);
                    Second = Blur(Second,R);
                    auto& Middle = Means.emplace_back(N);
                    auto& Trust = Trusts.emplace_back(N);
                    for (int J = 0; J < N; ++J) {
                        if (Weight[J][0] == 1) continue;
                        for (int C = 0; C < 3; ++C) {
                            const float Mean = First[J][C]/Share[J][C];
                            const float Spread = std::max(0.f,Second[J][C]/Share[J][C]-Mean*Mean);
                            const float K = 1/(Spread+16+.0004f*Mean*Mean);
                            Seen[J] += K*Mean*Page[J][C];
                            Real[J] += K*Mean*Mean;
                            Middle[J][C] = Mean;
                            Trust[J][C] = K;
                        }
                    }
                }
                // Real 은 투과율의 정밀도이기도 하다. 망점뿐인 화소는 근거가 약해 무늬가 옮아 붙으므로,
                // 가까이에 있는 같은 색의 획은 불투명도도 같다고 보고 확실한 이웃을 따르게 한다. 둘레까지 근거가
                // 약하면 표식 전체에서 색이 같은 곳을 따른다.
                constexpr int Side = 33;
                std::vector<std::array<float,2>> Shades(Side*Side*Side);
                const auto Shade = [&](int J, auto Action) {
                    int Low[3];
                    float Part[3];
                    for (int C = 0; C < 3; ++C) {
                        const float V = std::clamp(White[J][C],0.f,255.f)/8;
                        Low[C] = std::min(int(V),Side-2);
                        Part[C] = V-Low[C];
                    }
                    for (int K = 0; K < 8; ++K) {
                        float Rate = 1;
                        int At = 0;
                        for (int C = 0; C < 3; ++C) {
                            const int Up = K >> C & 1;
                            Rate *= Up ? Part[C] : 1-Part[C];
                            At = At*Side+Low[C]+Up;
                        }
                        Action(Shades[At],Rate);
                    }
                };
                for (int J = 0; J < N; ++J)
                    if (Weight[J][0] != 1) Shade(J,[&](auto& S, float Rate) { S[0] += Rate*Seen[J]; S[1] += Rate*Real[J]; });
                const float Flat = Even(Through,Real,White,Weight,Base);
                const auto Ink = Flat > 0 ? Average(Raw(Seen,Real),Area.size(),2) : Colors{};
                // 흰 종이에서 보이지 않는 흰 잉크는 어두운 장에서 본 가까운 화소들로 있는지만 가린다.
                std::vector<uchar> Filled(N);
                for (int J = 0; Flat > 0 && J < N; ++J) {
                    if (Weight[J][0] == 1) continue;
                    const float A = Ink[J][1] > 0 ? 1-Ink[J][0]/Ink[J][1] : 1-Through[J];
                    Filled[J] = Contrast(White[J],Base) > 12 || A > Flat/2;
                }
                const auto Inside = [&](int J) {
                    const int X = J%W, Y = J/W;
                    if (X == 0 || Y == 0 || X == W-1 || Y == H-1) return false;
                    for (int V = -W; V <= W; V += W) for (int U = -1; U <= 1; ++U) if (Filled[J+V+U] != Filled[J]) return false;
                    return true;
                };
                std::vector<float> Fresh = Through;
                for (int J = 0; J < N; ++J) {
                    if (Weight[J][0] == 1) continue;
                    constexpr int Reach = 6;
                    constexpr float Firm = 800, Rest = 100, Steady = 400;
                    float Alike[2]{Through[J],1};
                    Shade(J,[&](const auto& S, float Rate) { Alike[0] += Rate*S[0]; Alike[1] += Rate*S[1]; });
                    constexpr float Doubt = 3000;
                    float Sum = Doubt*Alike[0]/Alike[1], Total = Doubt;
                    const int X = J%W, Y = J/W;
                    for (int V = std::max(0,Y-Reach); V <= std::min(H-1,Y+Reach); ++V)
                        for (int U = std::max(0,X-Reach); U <= std::min(W-1,X+Reach); ++U) {
                            const int I = V*W+U;
                            if (Weight[I][0] == 1) continue;
                            const float Far = std::abs(White[I][0]-White[J][0])+std::abs(White[I][1]-White[J][1])+std::abs(White[I][2]-White[J][2]);
                            if (Far >= 24) continue;
                            const float K = (1-Far/24)*(1-Far/24);
                            Sum += K*Seen[I];
                            Total += K*Real[I];
                        }
                    // 한 가지 불투명도로 찍은 그림이면 번진 가장자리를 빼고는 잉크가 있는 곳이 모두 그 값이다.
                    float Hold = Rest;
                    if (Flat > 0 && Inside(J)) {
                        Sum = Filled[J] ? 1-Flat : 1;
                        Total = 1;
                        Hold = Steady;
                    }
                    // 검은 면의 가장자리처럼 마침 이 화소만 밝은 장이 한 장 있으면 그 장이 값을 정해 버린다.
                    // 한 장의 표를 제한한 중앙값을 구하고, 거기서 크게 어긋나는 장은 그만큼 덜 믿는다.
                    std::array<std::pair<float,float>,25> Votes;
                    Votes[0] = {Sum/Total,Firm};
                    float All = Firm;
                    const size_t Count = Lost.size();
                    for (size_t I = 0; I < Count; ++I) {
                        float Up = 0, Down = 1e-6f;
                        for (int C = 0; C < 3; ++C) {
                            Up += Trusts[I][J][C]*Means[I][J][C]*Lost[I][J][C];
                            Down += Trusts[I][J][C]*Means[I][J][C]*Means[I][J][C];
                        }
                        Votes[I+1] = {Up/Down,std::min(Firm/2,Down)};
                        All += Votes[I+1].second;
                    }
                    std::sort(Votes.begin(),Votes.begin()+Count+1);
                    size_t At = 0;
                    for (float Half = Votes[0].second; Half*2 < All && At < Count; Half += Votes[At].second) ++At;
                    const float Expected = Votes[At].first;
                    float Up = Hold*Sum/Total, Down = Hold;
                    for (size_t I = 0; I < Count; ++I)
                        for (int C = 0; C < 3; ++C) {
                            const float Mean = Means[I][J][C], Error = Lost[I][J][C]-Expected*Mean;
                            const float K = Trusts[I][J][C]/(1+Error*Error*Trusts[I][J][C]/9);
                            Up += K*Mean*Lost[I][J][C];
                            Down += K*Mean*Mean;
                        }
                    Fresh[J] = std::clamp(Up/Down,0.f,Most[J]);
                }
                Through = std::move(Fresh);
            }
            for (int Y = 0; Y < Own.height(); ++Y) {
                auto *P = M.pattern_.scanLine(Y), *Use = M.mask_.scanLine(Y);
                for (int X = 0; X < Own.width(); ++X, P += 4) {
                    const QPoint At = QPoint(X,Y)+Shift;
                    const int J = At.y()*W+At.x();
                    if (!QRect(0,0,W,H).contains(At) || Weight[J][0] == 1) continue;
                    const float A = 1-Through[J];
                    Use[X] = A >= .5f/255 ? 255 : 0;
                    P[3] = Use[X] ? Byte(255*A) : 0;
                    for (int C = 0; C < 3; ++C) P[C] = Use[X] ? Byte((White[J][C]-Base[C]*Through[J])/A) : 0;
                }
            }
            M.strength_ = 1;
            if (!Valid(M)) return {};
            CacheBody(M,Body(M.pattern_,Paper,M.mask_));
            return M;
        }

        std::optional<Mark> Deepen(const Mark& M, const QList<Mark>& All, const QList<MarkTrace>& Traces, const QSet<int>& Pages,
            const MarkReader& Read, std::stop_token Stop)
        {
            auto Chosen = Contrasting(Traces,Pages,M,24);
            if (Chosen.size() < MinimumGroup) return {};
            std::sort(Chosen.begin(),Chosen.end());
            auto Samples = Read(Chosen,int(Chosen.size()));
            Samples.removeIf([&](const MarkSample& S) {
                const auto Found = RecognizeMarks(S,All,Stop);
                return S.image_.size() != M.page_ || std::none_of(Found.cbegin(),Found.cend(),[&](const Mark& F) { return F.id_ == M.id_; });
            });
            if (Samples.size() < MinimumGroup || Stop.stop_requested()) return {};
            const QRect Area((M.center_-QRectF(M.pattern_.rect()).center()).toPoint(),M.pattern_.size());
            auto Better = Balance(M,Samples,Stop);
            if (Better && Rougher(M,*Better,Samples,Area,Stop) > -.01) Better.reset();
            // 그래도 여러 장에 똑같이 남는 획이 있으면 마저 고친다.
            auto Fine = Better.value_or(M);
            if (Refine(Fine,Better.value_or(M),Samples,Stop) && Rougher(Better.value_or(M),Fine,Samples,Area,Stop) < -.02) Better = Fine;
            return Stop.stop_requested() || (Better && !ClearRules(*Better)) ? std::nullopt : Better;
        }
    }

    QList<Mark> LearnRare(const QList<MarkTrace>& Traces, const QList<Mark>& Known, const MarkReader& Read, std::stop_token Stop)
    try {
        auto Groups = GroupPages(Traces,Stop);
        // 드문 묶음부터 배우고, 흔한 묶음은 드문 장을 뺀 나머지로 배운다. 한 표본에 두 판이 섞이면 서로 다른 글자가 지워진다.
        QSet<int> Few;
        for (const auto& Group : Groups)
            if (Group.size()*4 < Traces.size()*3) Few.unite(QSet<int>(Group.cbegin(),Group.cend()));
        std::stable_partition(Groups.begin(),Groups.end(),[&](const auto& Group) { return Group.size()*4 < Traces.size()*3; });
        QList<Mark> All = Known, New;
        QHash<QString,QSet<int>> Home; // 표식이 절반 이상에서 보인 가장 큰 묶음
        for (auto Group : Groups) {
            if (Stop.stop_requested()) return {};
            if (Group.size()*4 >= Traces.size()*3) {
                auto Pure = Group;
                Pure.removeIf([&](int Page) { return Few.contains(Page); });
                if (Pure.size()*2 > Group.size()) Group = Pure;
            }
            const auto Samples = Read(Group,20);
            auto Found = LearnGroup(Samples,All,Stop);
            QHash<QString,int> Hits;
            for (const auto& S : Samples)
                for (const auto& M : RecognizeMarks(S,All+Found,Stop)) ++Hits[M.id_];
            // 제가 배운 장에서도 다른 판에 밀리는 판은 쓰이지 않는다.
            Found.removeIf([&](const Mark& M) { return Hits.value(M.id_)*3 < Samples.size(); });
            All += Found;
            New += Found;
            for (const auto& M : std::as_const(All))
                if (Hits.value(M.id_)*2 >= Samples.size() && Group.size() > Home.value(M.id_).size()) Home[M.id_] = QSet<int>(Group.cbegin(),Group.cend());
        }
        // 지문은 어두운 바탕이나 망점에 찍힌 장을 놓치는데, 불투명도를 맞추는 데는 그런 장이 가장 쓸모 있다. 나머지 장에서 마저 찾는다.
        QList<Mark> Wanted;
        for (const auto& M : std::as_const(All)) if (!M.printed_ && !M.solid_ && Home.contains(M.id_)) Wanted.append(M);
        QList<int> Rest;
        for (const auto& T : Traces)
            if (std::any_of(Wanted.cbegin(),Wanted.cend(),[&](const Mark& M) { return !Home[M.id_].contains(T.page_); })) Rest.append(T.page_);
        for (qsizetype I = 0; I < Rest.size(); I += 20) {
            if (Stop.stop_requested()) return {};
            for (const auto& S : Read(Rest.mid(I,20),20))
                for (const auto& M : RecognizeMarks(S,Wanted,Stop)) Home[M.id_].insert(S.page_);
        }
        for (auto& M : All) {
            if (Stop.stop_requested()) return {};
            if (M.printed_ || M.solid_ || !Home.contains(M.id_)) continue;
            const auto Better = Deepen(M,All,Traces,Home[M.id_],Read,Stop);
            if (!Better) continue;
            M = *Better;
            New.removeIf([&](const Mark& K) { return K.id_ == M.id_; });
            New.append(M);
        }
        if (New.isEmpty()) return {};
        // 판이 섞인 표본에서 배운 표식은 더 맞는 판이 생기면 쓰이지 않는다. 이름을 물려주어 목록이 불어나지 않게 한다.
        QList<int> Pages;
        for (const auto& T : Traces) Pages.append(T.page_);
        QHash<QString,QList<MarkSample>> Hits;
        for (const auto& S : Read(Pages,24))
            for (const auto& M : RecognizeMarks(S,All,Stop)) Hits[M.id_].append(S);
        QSet<QString> Named;
        for (const auto& Old : Known) {
            if (Hits.contains(Old.id_)) continue;
            Mark* Heir = nullptr;
            for (auto& M : New)
                if (SamePlace(M,Old) && Hits.contains(M.id_) && !Named.contains(M.id_) && (!Heir || Hits[M.id_].size() > Hits[Heir->id_].size())) Heir = &M;
            if (!Heir || !Stamped(Old,Hits[Heir->id_],Stop)) continue;
            Heir->id_ = Old.id_;
            Named.insert(Old.id_);
        }
        return Stop.stop_requested() ? QList<Mark>{} : New;
    } catch (...) { return {}; }

    ChapterMarks LearnChapter(const QList<int>& Pages, const QList<Mark>& Known, const MarkReader& Read, std::stop_token Stop)
    try {
        QHash<QString,Mark> Before;
        for (const auto& M : Known) Before.insert(M.id_,M);
        ChapterMarks Result;
        auto All = Known;
        // 아는 표식의 이름으로 돌아온 것이 정말 같은 판이면 그대로, 다른 판이면 새 이름으로 둔다.
        const auto Adopt = [&](const QList<Mark>& Found) {
            for (auto M : Found) {
                if (const auto It = Before.constFind(M.id_); It != Before.cend()) {
                    auto Old = *It;
                    const bool Resized = Old.page_ != M.page_;
                    if (Resized) {
                        const double S = Scale(M.page_,Old.page_,Old.scaling_);
                        const auto Size = (QSizeF(Old.pattern_.size())*S).toSize();
                        Old.center_ = Map(Old.center_,M.page_,Old.page_,Old.anchor_,Old.scaling_);
                        if (Fits(Size,MaxPattern))
                            Old.pattern_ = Old.pattern_.scaled(Size,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
                        Old.page_ = M.page_;
                    }
                    if (Alike(Old,M)) {
                        // 크기만 다른 장에서 알아본 것은 줄이고 늘린 사본일 뿐이다. 배운 원래 것을 쓴다.
                        if (Resized) M = *It;
                    } else {
                        const auto Data = QByteArray::fromRawData(reinterpret_cast<const char*>(M.pattern_.constBits()),M.pattern_.sizeInBytes());
                        const auto From = std::exchange(M.id_,QUuid::createUuidV5(QUuid(It->id_),Data).toString(QUuid::WithoutBraces));
                        Result.origins_.insert(M.id_,Result.origins_.value(From,From));
                    }
                }
                const auto Same = [&](const Mark& K) { return K.id_ == M.id_; };
                All.removeIf(Same);
                Result.marks_.removeIf(Same);
                All.prepend(M);
                Result.marks_.prepend(M);
            }
        };
        Adopt(LearnMarks(Read(Pages,16),Known,Stop));
        QList<MarkTrace> Traces;
        size_t Memory = 0;
        for (qsizetype I = 0; I < Pages.size() && Memory < 128*1024*1024;) {
            if (Stop.stop_requested()) return {};
            // 한 장만 남기지 않는다. 한 장짜리 표본은 읽지 않는다.
            const auto Count = Pages.size()-I == 21 ? 21 : std::min<qsizetype>(20,Pages.size()-I);
            for (const auto& S : Read(Pages.mid(I,Count),int(Count))) {
                Traces.append(TracePage(S,Stop));
                Memory += Traces.back().codes_.size();
            }
            I += Count;
        }
        for (const auto& M : std::as_const(Result.marks_)) Before.remove(M.id_);
        Adopt(LearnRare(Traces,All,Read,Stop));
        return Stop.stop_requested() ? ChapterMarks{} : Result;
    } catch (...) { return {}; }
}
