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
#include <QLineF>
#include <QSet>
#include <QUuid>
#include <numeric>

namespace hc::document::watermark
{
    using namespace detail;
    bool detail::Alike(const Mark& A, const Mark& B)
    {
        if (A.page_ != B.page_) return true;
        const auto Corner = [](const Mark& M) { return (M.center_-QRectF(M.pattern_.rect()).center()).toPoint(); };
        const QRect Ra(Corner(A),A.pattern_.size()), Rb(Corner(B),B.pattern_.size());
        const auto At = [](const Mark& M, QPoint P, int C) {
            if (!M.pattern_.rect().contains(P)) return 0;
            const auto* V = M.pattern_.constScanLine(P.y())+4*P.x();
            return V[3]*(255-V[C])/255;
        };
        const auto All = Ra|Rb;
        int Ink = 0, Different = 0;
        for (int Y = All.top(); Y <= All.bottom(); ++Y) {
            for (int X = All.left(); X <= All.right(); ++X) {
                int Most = 0, Change = 0;
                for (int C = 0; C < 3; ++C) {
                    const int U = At(A,QPoint(X,Y)-Ra.topLeft(),C), V = At(B,QPoint(X,Y)-Rb.topLeft(),C);
                    Most = std::max({Most,U,V});
                    Change = std::max(Change,std::abs(U-V));
                }
                Ink += Most > 24;
                Different += Change > 24;
            }
        }
        return Different < 40 || Different*50 < Ink;
    }

    namespace
    {
        // 글줄의 끝 글자는 몇 장만 보면 다른 획보다 늦게 드러난다. 줄처럼 납작한 후보만 좌우로 넓게 살핀다.
        // 둥근 로고까지 넓히면 옆의 원화를 끌어들인다.
        int Reach(QRect Area, QSize Page)
        {
            return Area.width()*10 >= Area.height()*13 && Area.height()*20 < Page.height() ? 2*Area.height() : 0;
        }

        int Nearest(QPointF P, QSize Size)
        {
            double Best = 3;
            int Index = 0;
            for (int I = 0; I < 7; ++I) {
                const auto D = QPointF(P.x()/Size.width(), P.y()/Size.height()) - Anchors[I];
                const auto R = QPointF::dotProduct(D, D);
                if (R < Best) { Best = R; Index = I; }
            }
            return Index;
        }

        // 흰 종이에 찍혔을 때 가장 짙은 획도 회색에 머무는가
        bool Faint(const Mark& M)
        {
            int Histogram[256]{}, Count = 0;
            for (int Y = 0; Y < M.pattern_.height(); ++Y) {
                const auto *P = M.pattern_.constScanLine(Y), *Use = M.mask_.constScanLine(Y);
                for (int X = 0; X < M.pattern_.width(); ++X, P += 4) {
                    if (!Use[X] || !P[3]) continue;
                    ++Histogram[P[3]*(255-(299*P[0]+587*P[1]+114*P[2])/1000)/255];
                    ++Count;
                }
            }
            int Level = 255, Mass = 0;
            while (Level > 0 && (Mass += Histogram[Level])*20 < Count) --Level;
            return Count > 0 && Level < 140;
        }

        // 곧게 이어진 가는 선. 글자의 획이나 줄 맞춘 글자는 이만큼 길거나 고르지 않다.
        struct Rule { int at_, from_, to_; float level_; };
        std::vector<Rule> rules(const std::vector<float>& Ink, int Width, int Height, bool Upright, double Unit)
        {
            const int Apart = std::max(3,qRound(5*Unit)), Gap = std::max(2,qRound(6*Unit));
            const int Across = Upright ? Width : Height, Along = Upright ? Height : Width;
            const auto Whole = std::min(60*Unit,std::max(40*Unit,.9*Along));
            const auto At = [&](int A, int B) { return Ink[Upright ? size_t(B)*Width+A : size_t(A)*Width+B]; };
            const auto Side = [&](int A, int B) { return std::max(At(std::max(0,A-Apart),B),At(std::min(Across-1,A+Apart),B)); };
            std::vector<uchar> Ridge(Ink.size());
            for (int A = 0; A < Across; ++A)
                for (int B = 0; B < Along; ++B) Ridge[size_t(A)*Along+B] = At(A,B)-Side(A,B) > std::max(10.f,.35f*At(A,B));
            // 한 화소쯤 기울거나 끊어진 선도 하나로 본다.
            const auto Seen = [&](int A, int B) {
                for (int I = std::max(0,A-1); I <= std::min(Across-1,A+1); ++I) if (Ridge[size_t(I)*Along+B]) return true;
                return false;
            };
            std::vector<Rule> Result;
            for (int A = 0; A < Across; ++A)
                for (int B = 0; B < Along;) {
                    if (!Seen(A,B)) { ++B; continue; }
                    int End = B, Count = 0;
                    for (int I = B; I < Along && I-End <= Gap; ++I) if (Seen(A,I)) { End = I; ++Count; }
                    const int Long = End-B+1;
                    if (Long >= Whole && Count >= .7*Long) {
                        std::vector<float> Level, Order;
                        double Beside = 0;
                        for (int I = B; I <= End; ++I) {
                            float Most = 0;
                            for (int K = std::max(0,A-1); K <= std::min(Across-1,A+1); ++K) Most = std::max(Most,At(K,I));
                            Level.push_back(Most);
                            Beside += Side(A,I)/Long;
                        }
                        Order = Level;
                        std::nth_element(Order.begin(),Order.begin()+Order.size()/2,Order.end());
                        const float Middle = Order[Order.size()/2];
                        const auto Even = std::count_if(Level.begin(),Level.end(),[&](float V) { return std::abs(V-Middle) <= .35f*Middle; });
                        // 줄 맞춘 작은 글자는 몇 화소마다 짙기가 오르내린다. 끊어진 선은 그보다 길게 이어진다.
                        int Turns = 0;
                        for (int I = 1; I < Long; ++I) Turns += (Level[I] > .5f*Middle) != (Level[I-1] > .5f*Middle);
                        if (Even*10 >= Long*4 && Turns*10*Unit <= Long && Beside < .6*Middle) {
                            Result.push_back({A,B,End,Middle});
                            // 같은 줄에 토막 난 나머지도 그 선이다.
                            for (int I = 0; I < Along; ++I) {
                                if ((I >= B && I <= End) || !Seen(A,I)) continue;
                                int Tail = I;
                                while (Tail+1 < Along && Seen(A,Tail+1)) ++Tail;
                                if (Tail-I >= 3) Result.push_back({A,I,Tail,Middle});
                                I = Tail;
                            }
                        }
                    }
                    B = End+1;
                }
            return Result;
        }

        std::optional<Mark> Solve(const std::vector<QImage>& Stack, const Seed& Candidate, QSize Page,
            int Samples, std::stop_token Stop)
        {
            const auto Size = Candidate.area_.size();
            const int W = Size.width(), H = Size.height();
            const auto Inner = Candidate.bounds_.translated(-Candidate.area_.topLeft());
            const int MarginSize = 8; // 표본에서 빠진 바깥 획까지 회귀할 여유
            const int Side = std::max(MarginSize,Reach(Inner,Page));
            const auto Support = Inner.adjusted(-Side,-MarginSize,Side,MarginSize).intersected(QRect({},Size));
            const auto Normal = Ordinary(Stack,Support,Stop);
            const int N = int(Normal.size());
            if (N < 4) return {};
            auto FitResult = Fit(Normal,Support,Stop);
            if (FitResult.pattern_.isNull()) return {};
            auto& Pattern = FitResult.pattern_;
            auto& Signal = FitResult.signal_;
            auto& Mask = FitResult.mask_;
            // 종이와의 차이와 투과율은 이미 정합 표본 전체에서 풀었다.
            // 평평한 면 안쪽도 같은 역함수를 쓰도록 추가적인 획 검사로 깎지 않는다.
            QRect Box;
            int Count = 0, Solid = 0;
            for (int Y = 1; Y < H-1; ++Y) {
                auto* Row = Mask.scanLine(Y);
                const auto* Mid = Signal.constScanLine(Y);
                for (int X = 1; X < W-1; ++X) {
                    if (!Row[X] || Mid[X] < 2) { Row[X] = 0; continue; }
                    if (Mid[X] < 6) continue;
                    Box |= QRect(X,Y,1,1);
                    ++Count;
                    Solid += Pattern.constScanLine(Y)[4*X+3] > 210;
                }
            }
            if (Count < 60 || Box.width() < 26 || Box.height() < 6 || Box.height() > Box.width()*3 ||
                Count * 40 < Box.width()*Box.height()) return {};
            const QRect Position = Box.translated(Candidate.area_.topLeft());
            const bool Margin = Position.bottom() < Page.height()*.12 || Position.top() > Page.height()*.88;
            const int Cap = std::clamp(qRound(Page.width()*24./1100), 1, 80);
            // 약한 그림자는 실루엣에서 바깥으로 한 겹씩 따라간다. 윤곽 길이에 비해
            // 반복 신호가 드문 첫 고리에서 멈춰 원화가 비치는 획 사이를 지킨다.
            auto Hole = Expand(Mask,2,2);
            int Radius = 0;
            for (int R = 1; R <= Cap; ++R) {
                if (Stop.stop_requested()) return {};
                auto Next = Expand(Hole,1,1);
                int Fringe = 0, Support = 0;
                for (int Y = 0; Y < H; ++Y) {
                    const auto *In = Hole.constScanLine(Y), *Out = Next.constScanLine(Y), *Power = Signal.constScanLine(Y);
                    for (int X = 0; X < W; ++X) {
                        if (In[X] || !Out[X]) continue;
                        ++Fringe;
                        Support += Power[X] >= 5;
                    }
                }
                if (Support < 4 || Support*20 < Fringe) break;
                Hole = Next;
                Radius = R;
            }
            const auto Rim = Expand(Mask,1,1);
            for (int Y = 0; Y < H; ++Y) {
                auto* Out = Pattern.scanLine(Y);
                auto* Use = Mask.scanLine(Y);
                auto* Cover = Hole.scanLine(Y);
                for (int X = 0; X < W; ++X) {
                    if (Rim.constScanLine(Y)[X] && Signal.constScanLine(Y)[X] >= 6) Use[X] = Cover[X] = 255;
                    if (!Use[X]) std::fill_n(Out+4*X,4,uchar(0));
                    if (!FitResult.inside_.constScanLine(Y)[X]) Cover[X] = 0;
                }
            }
            // 바탕의 편차를 다시 잴 띠를 남긴다. 잘린 원형의 원점도 같은 양만큼 옮긴다.
            const int Pad = std::max(Radius+7,2+qRound(.04*std::max(W,H)));
            Box = Box.adjusted(-Pad,-Pad,Pad,Pad).intersected(Mask.rect());
            Mark M;
            M.page_ = Page;
            M.center_ = QPointF(Candidate.area_.topLeft()) + QRectF(Box).center();
            M.anchor_ = Nearest(M.center_,Page);
            M.scaling_ = Candidate.mode_;
            M.pattern_ = Pattern.copy(Box);
            M.mask_ = Mask.copy(Box);
            M.hole_ = Hole.copy(Box);
            if (!Valid(M)) return {};
            CacheBody(M,Body(M.pattern_,M.pattern_.text(QStringLiteral("paper")).toUInt(),M.mask_));
            // 2~3자리 쪽 번호는 같은 첫 숫자가 반복되어도 제안만 한다.
            // 책에 인쇄된 것은 검은 잉크다. 옅은 회색의 큰 그림은 몇 화소씩 흔들리거나 일부 장에만 있어도 덧찍은 로고다.
            // 한쪽 면에만 되풀이되는 회색은 접힌 자국일 수 있어 그대로 둔다.
            const bool Printed = Candidate.printed_ && !(Candidate.parity_ >= .5 && std::min(Position.width(),Position.height()) >= Page.width()/12 && Faint(M));
            M.printed_ = Printed || (Margin && Position.width() < Page.width()/18 &&
                Position.height() < Page.height()/25 && std::abs(Position.center().x()-Page.width()/2) < Page.width()/8);
            M.kind_ = Margin ? Mark::Kind::Margin : Solid*2 > Count ? Mark::Kind::Opaque : Mark::Kind::Translucent;
            M.pages_ = int(Stack.size());
            M.samples_ = Samples;
            if (FitResult.ink_) {
                // 불투명한 잉크 밑에는 되살릴 것이 없다. 번진 가장자리까지 획만 골라 채운다.
                M.solid_ = true;
                auto Strokes = Plane(M.pattern_.size());
                for (int Y = 0; Y < Strokes.height(); ++Y)
                    for (int X = 0; X < Strokes.width(); ++X)
                        if (M.pattern_.constScanLine(Y)[4*X+3] > 30) Strokes.scanLine(Y)[X] = 255;
                M.hole_ = Expand(Strokes,1,1);
                CacheBody(M,M.hole_);
            }
            if (!Valid(M)) return {};
            // 좌표가 우연히 같은 두 원형을 구별하면서 다시 배워도 같은 식별자가 나오게 한다.
            const QByteArray Data(reinterpret_cast<const char*>(M.pattern_.constBits()), M.pattern_.sizeInBytes());
            M.id_ = QUuid::createUuidV5(QUuid(), Data + QByteArray::number(Position.x()) +
                ',' + QByteArray::number(Position.y())).toString(QUuid::WithoutBraces);
            if (M.Encode().isEmpty()) return {};
            return M;
        }

        // 가로 띠의 평평한 부분은 기울기가 없어 글자만 후보로 잡힌다.
        // 밝은 장에서도 종이보다 어두운 면이 상자 끝까지 이어지는지 성긴 격자로
        // 확인하고, 끝나는 곳까지만 확장한다. 접힌 자국 한 줄은 면적에 못 미친다.
        QRect Widen(const std::vector<Sample>& Book, const Seed& C, QSize Page, std::stop_token Stop)
        {
            auto Box = C.area_;
            if (Box.width() < Box.height()*2 ||
                (Box.top() > Page.height()/5 && Box.bottom() < Page.height()*4/5)) return Box;
            const int Step = std::max(2,Page.width()/350);
            const auto Dark = [&](int X,int Y) {
                int Max = 0, Second = 0, N = 0;
                for (int I = 0; I < int(Book.size()); ++I) {
                    if (!(C.hits_ & (1u<<I))) continue;
                    const auto& S = Book[I];
                    const auto P = Map(QPointF(X,Y)+C.shifts_[I],S.size_,Page,C.anchor_,C.mode_);
                    const int U = int(P.x()*S.gray_.width()/S.size_.width());
                    const int V = int(P.y()*S.gray_.height()/S.size_.height());
                    if (!S.gray_.rect().contains(U,V)) continue;
                    const int G = S.gray_.constScanLine(V)[U];
                    if (G > Max) { Second = Max; Max = G; }
                    else Second = std::max(Second,G);
                    ++N;
                }
                return N >= 4 && Second < 224;
            };
            for (int Side : {0,1,2,3}) {
                const bool Across = Side < 2, Positive = Side & 1;
                while (!Stop.stop_requested()) {
                    const int First = Across ? Box.top() : Box.left(), Last = Across ? Box.bottom() : Box.right();
                    const int Limit = Across ? Page.width() : Page.height();
                    const int Edge = Across ? (Positive ? Box.right() : Box.left()) : (Positive ? Box.bottom() : Box.top());
                    const int Next = std::clamp(Edge+(Positive ? Step : -Step),0,Limit-1);
                    if (Next == Edge) break;
                    int Count = 0, Occupied = 0;
                    for (int T = First; T <= Last; T += Step) {
                        ++Count;
                        Occupied += Across ? Dark(Next,T) : Dark(T,Next);
                    }
                    if (Occupied*2 <= Count || Count < 4) break;
                    auto Larger = Box;
                    if (Across) {
                        if (Positive) Larger.setRight(Next);
                        else Larger.setLeft(Next);
                    } else {
                        if (Positive) Larger.setBottom(Next);
                        else Larger.setTop(Next);
                    }
                    if (!Fits(Larger.size()+QSize(64,64),MaxPattern)) break;
                    Box = Larger;
                }
            }
            return Box;
        }

        void LearnBook(std::vector<Sample>& Book, QList<Mark>& Output, std::stop_token Stop)
        {
            if (Book.size() < 4) return;
            const QSize Page = Reference(Book).toSize();
            auto Candidates = Detect(Book,Page,Stop);
            for (auto C : Candidates) {
                if (!C.Accepted()) continue;
                if (Stop.stop_requested() || Output.size() >= 6) return;
                if (std::any_of(Output.cbegin(), Output.cend(), [&](const Mark& M) {
                    return M.page_ == Page && C.area_.contains(M.center_.toPoint());
                })) continue;
                {
                    int Pad = std::max(32,std::clamp(qRound(Page.width()*24./1100)+9,14,85));
                    if (const int Side = Reach(C.area_,Page)) Pad = std::max(Pad,Side+24);
                    C.bounds_ = Widen(Book,C,Page,Stop);
                    C.area_ = C.bounds_;
                    C.area_ = C.area_.adjusted(-Pad,-Pad,Pad,Pad).intersected(QRect({},Page));
                    if (!Fits(C.area_.size(),MaxPattern)) continue;
                }
                std::vector<QImage> Stack;
                std::vector<int> Contrasts;
                const auto Inner = C.bounds_.translated(-C.area_.topLeft());
                for (int I = 0; I < int(Book.size()); ++I) {
                    if (Stop.stop_requested()) return;
                    if (!(C.hits_ & (1u << I))) continue;
                    const auto& S = Book[I];
                    const auto& Input = S.source_->image_;
                    const auto P = Map(C.area_.topLeft(), S.size_, Page, C.anchor_, C.mode_);
                    const auto R = Scale(S.size_,Page,C.mode_);
                    const double Rx = double(Input.width())/S.size_.width(), Ry = double(Input.height())/S.size_.height();
                    const QRect Box(qRound(P.x()*Rx), qRound(P.y()*Ry), qRound(C.area_.width()*R*Rx), qRound(C.area_.height()*R*Ry));
                    if (!Fits(Box.size()) || !Input.rect().intersects(Box)) return;
                    auto RGB = Input.copy(Box).scaled(C.area_.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                        .convertToFormat(QImage::Format_RGBA8888);
                    if (RGB.isNull()) throw std::bad_alloc();
                    const auto Shift = C.shifts_[I];
                    if (!Shift.isNull()) RGB = RGB.copy(QRect(Shift,RGB.size()));
                    if (RGB.isNull()) throw std::bad_alloc();
                    const auto Gray = RGB.convertToFormat(QImage::Format_Grayscale8);
                    if (Gray.isNull()) throw std::bad_alloc();
                    const auto Region = Inner.intersected(Gray.rect().adjusted(1,1,-1,-1));
                    if (Region.isEmpty()) continue;
                    int Histogram[256]{}, Active = 0;
                    for (int Y = Region.top(); Y <= Region.bottom(); ++Y) {
                        const auto* Row = Gray.constScanLine(Y);
                        const auto* Prev = Gray.constScanLine(Y-1);
                        const auto* Next = Gray.constScanLine(Y+1);
                        const auto* Prior = C.prior_.constScanLine((Y-Inner.y())*C.prior_.height()/Inner.height());
                        for (int X = Region.left(); X <= Region.right(); ++X) {
                            const int D = std::max(std::abs(Row[X+1]-Row[X-1]),std::abs(Next[X]-Prev[X]));
                            if (!Prior[(X-Inner.x())*C.prior_.width()/Inner.width()]) continue;
                            ++Histogram[D];
                            ++Active;
                        }
                    }
                    int High = 255, Mass = 0;
                    while (High > 0 && (Mass += Histogram[High])*5 < Active) --High;
                    Contrasts.push_back(High);
                    Stack.push_back(RGB);
                }
                // 같은 자리에 농도가 크게 다른 판이 섞인 경우에만 나눈다.
                // 한두 장의 원화 선은 새 판의 근거가 되지 않는다.
                std::vector<int> Sorted = Contrasts;
                std::sort(Sorted.begin(),Sorted.end());
                int Cut = 0;
                for (int I = 4; I+4 <= int(Sorted.size()); ++I) {
                    if (Sorted[I] <= 2*Sorted[I-1]+12 || Sorted[I-1] < 10) continue;
                    // 종이와 먹에 따라 명암 대비만 바뀌는 것은 다른 판이 아니다.
                    int Light[2]{}, Counts[2]{};
                    for (int J = 0; J < int(Stack.size()); ++J) {
                        const int Side = Contrasts[J] >= Sorted[I];
                        Light[Side] += qGray(Stack[J].pixel(0,0));
                        ++Counts[Side];
                    }
                    if (std::abs(Light[0]/Counts[0]-Light[1]/Counts[1]) < 45) Cut = Sorted[I];
                }
                if (!Cut) {
                    if (auto M = Solve(Stack,C,Page,int(Book.size()),Stop)) Output.append(*M);
                } else {
                    for (int Side : {0,1}) {
                        std::vector<QImage> Part;
                        for (int I = 0; I < int(Stack.size()); ++I)
                            if ((Contrasts[I] >= Cut) == Side) Part.push_back(Stack[I]);
                        if (Output.size() < 6)
                            if (auto M = Solve(Part,C,Page,int(Book.size()),Stop)) Output.append(*M);
                    }
                }
            }
        }
    }

    namespace
    {
        // 로고 M 을 덮는 더 넓은 표식 B 에서 로고 바깥의 가장 넓은 자리. B 가 M 을 덮지 않으면 빈 자리.
        QRect Outside(const Mark& B, const Mark& M)
        {
            const auto Size = QSizeF(M.pattern_.size())*Scale(B.page_,M.page_,M.scaling_);
            const auto Inner = QRectF(Map(M.center_,B.page_,M.page_,M.anchor_,M.scaling_)-QRectF(QPointF(),Size).center(),Size).toAlignedRect();
            const QRect Whole((B.center_-QRectF(B.pattern_.rect()).center()).toPoint(),B.pattern_.size());
            const auto Shared = Whole.intersected(Inner);
            if (Shared.width()*Shared.height() < .8*Inner.width()*Inner.height()) return {};
            QRect Best;
            for (const auto& Side : {QRect(Whole.topLeft(),QPoint(Whole.right(),Shared.top()-1)),QRect(QPoint(Whole.left(),Shared.bottom()+1),Whole.bottomRight()),
                     QRect(Whole.topLeft(),QPoint(Shared.left()-1,Whole.bottom())),QRect(QPoint(Shared.right()+1,Whole.top()),Whole.bottomRight())})
                if (Side.isValid() && Side.width()*Side.height() > Best.width()*Best.height()) Best = Side;
            return Best;
        }

        // 장마다 크기가 조금씩 다른 불투명한 글자는 평균이 흐려져 농도가 낮게 배워진다.
        // 표본에 풀어 보고 획이 그대로 남으면 그 표식은 되살릴 수 없다. 옅은 표식은
        // 획이 조금 남더라도 밑그림을 되살린 쪽이 낫다.
        bool Unsolved(Mark M, const QList<MarkSample>& Samples, std::stop_token Stop)
        {
            int Histogram[256]{}, Count = 0;
            for (int Y = 0; Y < M.pattern_.height(); ++Y) {
                const auto *P = M.pattern_.constScanLine(Y), *Use = M.mask_.constScanLine(Y);
                for (int X = 0; X < M.pattern_.width(); ++X) {
                    if (!Use[X] || P[4*X+3] <= 25) continue;
                    ++Histogram[P[4*X+3]];
                    ++Count;
                }
            }
            int High = 255, Mass = 0;
            while (High > 0 && (Mass += Histogram[High])*5 < Count) --High;
            if (High < 153) return false;
            M.printed_ = false;
            std::vector<double> Left;
            const auto Step = std::max<qsizetype>(1,(Samples.size()+7)/8);
            for (qsizetype I = 0; I < Samples.size(); I += Step) {
                if (Stop.stop_requested()) return false;
                for (const auto& Item : RepairMarks(Samples[I].image_,Samples[I].original_,{M},Stop).items_)
                    if (Item.state_ != MarkRepair::State::Absent && (Item.state_ != MarkRepair::State::Covered || Item.residual_ > 0))
                        Left.push_back(Item.residual_);
            }
            if (Left.size() < 3) return false;
            const auto Middle = Left.begin()+Left.size()/2;
            std::nth_element(Left.begin(),Middle,Left.end());
            return *Middle > .3;
        }
    }

    namespace
    {
        std::vector<float> Darkness(const Mark& M)
        {
            const int W = M.pattern_.width(), H = M.pattern_.height();
            std::vector<float> Ink(size_t(W)*H);
            for (int Y = 0; Y < H; ++Y) {
                const auto *P = M.pattern_.constScanLine(Y), *Use = M.mask_.constScanLine(Y);
                for (int X = 0; X < W; ++X, P += 4)
                    if (Use[X]) Ink[size_t(Y)*W+X] = P[3]*(255-(299*P[0]+587*P[1]+114*P[2])/1000.f)/255;
            }
            return Ink;
        }

        // 표식에서 선을 걷어 낸다. Least 보다 옅은 선은 둔다. 걷어 낸 선이 없으면 false.
        bool Unruled(Mark& M, float Least)
        {
            const int W = M.pattern_.width(), H = M.pattern_.height();
            const double Unit = std::max(.5,std::min(M.page_.width(),M.page_.height())/900.);
            bool Found = false;
            for (const bool Upright : {true,false}) {
                auto Lines = rules(Darkness(M),W,H,Upright,Unit);
                std::erase_if(Lines,[&](const Rule& L) { return L.level_ < Least; });
                if (Lines.empty()) continue;
                Found = true;
                const int Half = std::max(1,qRound(2*Unit)), Across = Upright ? W : H, Along = Upright ? H : W;
                std::vector<uchar> Line(size_t(Across)*Along);
                for (const auto& L : Lines)
                    for (int A = std::max(0,L.at_-Half); A <= std::min(Across-1,L.at_+Half); ++A)
                        std::fill(Line.begin()+size_t(A)*Along+L.from_,Line.begin()+size_t(A)*Along+L.to_+1,uchar(1));
                const auto Pixel = [&](int A, int B) { return Upright ? QPoint(A,B) : QPoint(B,A); };
                // 선 밑의 로고는 선 양옆의 값을 이어 메운다.
                for (int B = 0; B < Along; ++B)
                    for (int A = 0; A < Across; ++A) {
                        if (!Line[size_t(A)*Along+B]) continue;
                        int End = A;
                        while (End+1 < Across && Line[size_t(End+1)*Along+B]) ++End;
                        std::array<std::array<double,4>,2> Ends{};
                        std::array<bool,2> Used{}, Hole{};
                        for (const int Side : {0,1}) {
                            const int From = Side ? End+1 : A-1;
                            if (From < 0 || From >= Across) continue;
                            const auto At = Pixel(From,B);
                            const auto* P = M.pattern_.constScanLine(At.y())+4*At.x();
                            Used[Side] = M.mask_.constScanLine(At.y())[At.x()];
                            Hole[Side] = M.hole_.constScanLine(At.y())[At.x()];
                            for (int C = 0; C < 4 && Used[Side]; ++C) Ends[Side][C] = C == 3 ? P[3] : P[C]*P[3]/255.;
                        }
                        for (int I = A; I <= End; ++I) {
                            const auto At = Pixel(I,B);
                            const double K = double(I-A+1)/(End-A+2);
                            auto* P = M.pattern_.scanLine(At.y())+4*At.x();
                            const double Alpha = Ends[0][3]*(1-K)+Ends[1][3]*K;
                            const bool Keep = Alpha >= .5 && (Used[0] || Used[1]);
                            for (int C = 0; C < 3; ++C) P[C] = Keep ? Byte((Ends[0][C]*(1-K)+Ends[1][C]*K)*255/Alpha) : 0;
                            P[3] = Keep ? Byte(Alpha) : 0;
                            M.mask_.scanLine(At.y())[At.x()] = Keep ? 255 : 0;
                            M.hole_.scanLine(At.y())[At.x()] = Keep && Hole[0] && Hole[1] ? 255 : 0;
                        }
                        A = End;
                    }
            }
            return Found;
        }
    }

    bool detail::ClearRules(Mark& M)
    {
        // 선과 그 언저리를 뺀 나머지. 종이 결이나 번진 그늘만 남으면 획이 있는 표식이 아니다.
        auto Rest = M;
        if (!Unruled(Rest,0)) return true;
        const int W = M.pattern_.width(), H = M.pattern_.height();
        const auto Ink = Darkness(Rest);
        std::vector<float> Levels;
        int Strokes = 0;
        for (int Y = 0; Y+1 < H; ++Y)
            for (int X = 0; X+1 < W; ++X) {
                const float V = Ink[size_t(Y)*W+X];
                if (V >= 10) Levels.push_back(V);
                Strokes += std::max(std::abs(Ink[size_t(Y)*W+X+1]-V),std::abs(Ink[size_t(Y+1)*W+X]-V)) >= 10;
            }
        if (Strokes*25 < W*H || Levels.empty()) return false;
        // 글자를 두른 테두리는 글자만큼 짙다. 로고보다 훨씬 짙은 선만 만화의 칸 테두리다.
        const auto Dark = Levels.begin()+Levels.size()*9/10;
        std::nth_element(Levels.begin(),Dark,Levels.end());
        if (!Unruled(M,2*(*Dark))) return true;
        const auto Paper = M.pattern_.text(QStringLiteral("paper"));
        CacheBody(M,M.solid_ ? M.hole_ : Body(M.pattern_,Paper.isEmpty() ? qRgb(255,255,255) : Paper.toUInt(),M.mask_));
        return true;
    }

    namespace
    {
        // 이 책에 찍힌 로고의 가로세로 비율이 내장 로고와 뚜렷이 다른가. 견본을 다시 맞춘 크기가 여러 장에서 똑같이 다를 때만 그렇게 본다.
        bool Stretched(const Mark& Site, const QList<MarkSample>& Samples, std::stop_token Stop)
        {
            constexpr int Most = 5;
            // 맞추는 크기의 걸음이 1% 남짓이라 같은 책에서도 그만큼은 흔들린다.
            constexpr double Near = .015, Far = .04;
            if (Site.solid_ || Site.kind_ != Mark::Kind::Translucent) return false;
            QList<const MarkSample*> Same;
            for (const auto& S : Samples) if (S.image_.size() == Site.page_ && (S.original_.isEmpty() || S.original_ == Site.page_)) Same.append(&S);
            std::vector<QSizeF> Sizes;
            const auto Count = std::min<qsizetype>(Most,Same.size());
            for (qsizetype I = 0; I < Count; ++I) {
                const auto& S = *Same[I*(Same.size()-1)/std::max<qsizetype>(1,Count-1)];
                for (const auto& M : SeekSites(S.image_,S.original_,false,Stop)) {
                    if (M.id_ != Site.id_ || M.solid_) continue;
                    const QRectF Area(M.center_-QRectF(M.pattern_.rect()).center(),QSizeF(M.pattern_.size()));
                    const auto Fit = Refit(S.image_,M.pattern_,Area,M.strength_,true,Stop);
                    if (Fit.rest_ >= 0 && Fit.rest_ < .97*Fit.plain_ && Fit.strength_ > .75 && Fit.strength_ < 1.3)
                        Sizes.emplace_back(Fit.area_.width()/Site.pattern_.width(),Fit.area_.height()/Site.pattern_.height());
                }
                if (Stop.stop_requested()) return false;
            }
            return std::any_of(Sizes.cbegin(),Sizes.cend(),[&](const QSizeF& S) {
                const auto Alike = std::count_if(Sizes.cbegin(),Sizes.cend(),[&](const QSizeF& T) {
                    return std::abs(S.width()-T.width()) < Near && std::abs(S.height()-T.height()) < Near;
                });
                return std::abs(S.width()/S.height()-1) > Far && Alike >= 3 && Alike*2 > qsizetype(Sizes.size());
            });
        }
    }

    QList<Mark> LearnMarks(const QList<MarkSample>& Samples, const QList<Mark>& Before, std::stop_token Stop)
    try {
        QList<Mark> Result;
        // 이 표본에 찍힌 내장 로고도 전에 배운 표식처럼 견준다.
        auto Sites = Samples.size() >= 4 ? AdoptSites(Samples,Stop) : QList<Mark>{};
        auto Known = Before;
        // 비율이 다른 견본을 겹쳐 다듬으면 획마다 이웃한 원화가 배어든다. 그런 로고는 배우지 않고, 장마다 내장 로고를 맞추어 지우게 둔다.
        QList<Mark> Loose;
        Sites.removeIf([&](const Mark& Site) {
            if (!Stretched(Site,Samples,Stop)) return false;
            Known.removeIf([&](const Mark& M) { return M.id_ == Site.id_; });
            Loose.append(Site);
            return true;
        });
        for (const auto& Site : Sites) {
            Known.removeIf([&](const Mark& M) { return M.id_ == Site.id_; });
            Known.append(Site);
        }
        for (bool Spread : {false,true}) {
            std::vector<Sample> Book;
            QList<const MarkSample*> Eligible;
            for (const auto& S : Samples) {
                if (Stop.stop_requested()) return {};
                const auto Size = S.original_.isEmpty() ? S.image_.size() : S.original_;
                if (!Fits(Size) || !Fits(S.image_.size()) || Size.width() < 48 || Size.height() < 48 ||
                    (Size.width() > Size.height()) != Spread) continue;
                Eligible.append(&S);
            }
            const int Limit = int(std::min<qsizetype>(24,Eligible.size()));
            for (int I = 0; I < Limit; ++I) {
                if (Stop.stop_requested()) return {};
                const auto& S = *Eligible[I*(Eligible.size()-1)/std::max(1,Limit-1)];
                const auto Size = S.original_.isEmpty() ? S.image_.size() : S.original_;
                // 찾을 때만 축소한다. 정합과 회귀는 원본 조각에서 하므로 큰 장을 모두 복제하지 않는다.
                auto Gray = S.image_;
                if (!Fits(Gray.size(),2000000))
                    Gray = Gray.scaled(QSize(1200,1666), Qt::KeepAspectRatio, Qt::FastTransformation);
                Gray = GrayImage(Gray);
                if (Gray.isNull()) return {};
                Book.push_back({&S, Size, Gray});
            }
            // 표지나 부록이 섞인 책은 종횡비가 6% 이내인 가장 큰 무리부터 살핀다.
            while (Book.size() >= 4 && Result.size() < 6) {
                if (Stop.stop_requested()) return {};
                const auto Aspect = [](const Sample& S) { return double(S.size_.width())/S.size_.height(); };
                int Best = 0;
                double Ratio = 0;
                for (const auto& Ref : Book) {
                    const auto R = Aspect(Ref);
                    const int Count = int(std::count_if(Book.begin(),Book.end(),[&](const auto& S) {
                        return std::abs(Aspect(S)/R-1) < .06;
                    }));
                    if (Count > Best) { Best = Count; Ratio = R; }
                }
                if (Best < 4) break;
                std::vector<Sample> Group;
                std::erase_if(Book,[&](const Sample& S) {
                    if (std::abs(Aspect(S)/Ratio-1) >= .06) return false;
                    Group.push_back(S);
                    return true;
                });
                LearnBook(Group,Result,Stop);
            }
        }
        QList<Mark> Clear;
        for (auto M : std::as_const(Result)) if (M.printed_ || ClearRules(M)) Clear.append(M);
        Result = std::move(Clear);
        for (auto& M : Result) {
            if (Stop.stop_requested()) return {};
            if (!M.solid_ && !M.printed_) {
                auto Better = M;
                const QRect Area((M.center_-QRectF(M.pattern_.rect()).center()).toPoint(),M.pattern_.size());
                QList<MarkSample> Same;
                for (const auto& S : Samples.mid(0,24)) if (S.image_.size() == M.page_) Same.append(S);
                if (Refine(Better,M,Samples,Stop) && ClearRules(Better) && Rougher(M,Better,Same,Area,Stop) < -.02) M = Better;
            }
            if (M.solid_ || !Unsolved(M,Samples,Stop)) continue;
            M.solid_ = true;
            // 글줄은 일부 글자만 배워졌을 수 있다. 줄 전체를 한 덩어리로 채워야 나머지가 본문 글자로 보호되지 않는다.
            QRect Box;
            for (int Y = 0; Y < M.mask_.height(); ++Y) {
                const auto* Row = M.mask_.constScanLine(Y);
                for (int X = 0; X < M.mask_.width(); ++X) if (Row[X]) Box |= QRect(X,Y,1,1);
            }
            if (Box.width() < 3*Box.height()) continue;
            Box = Box.adjusted(-3,-3,3,3).intersected(M.hole_.rect());
            for (int Y = Box.top(); Y <= Box.bottom(); ++Y) std::fill_n(M.hole_.scanLine(Y)+Box.x(),Box.width(),uchar(255));
        }
        Result.removeIf([&](const Mark& M) { return std::any_of(Loose.cbegin(),Loose.cend(),[&](const Mark& Site) { return SamePlace(M,Site); }); });
        // 이전 책의 식별자를 계속 써야 사용자가 끈 표식을 다음 책에서 다시 켜지 않는다.
        if (!Known.isEmpty() && Samples.size() >= 4) {
            QList<int> Hits(Known.size(),0);
            QList<Mark> Adjusted = Known;
            for (const auto& S : Samples.mid(0,24)) {
                if (Stop.stop_requested()) return {};
                for (const auto& M : RecognizeMarks(S,Known,Stop)) {
                    for (int I = 0; I < Known.size(); ++I) {
                        if (M.id_ != Known[I].id_) continue;
                        if (Hits[I]++) continue;
                        // 한 장에서 알아본 값은 배운 표식에 남기지 않는다.
                        Adjusted[I] = M;
                        Adjusted[I].source_.reset();
                        Adjusted[I].exact_ = false;
                    }
                }
            }
            // 같은 자리에 글자만 옮겨 찍은 판이 둘일 수 있다. 가장 많이 맞은 판이 이름을 잇고, 다른 판은 따로 남긴다.
            std::vector<int> Order(Hits.size());
            std::iota(Order.begin(),Order.end(),0);
            std::stable_sort(Order.begin(),Order.end(),[&](int A,int B) { return Hits[A] > Hits[B]; });
            QSet<QString> Named;
            for (const int I : Order) {
                if (Hits[I] < 2) break;
                auto M = Adjusted[I];
                M.pages_ = Hits[I];
                M.samples_ = int(std::min<qsizetype>(24,Samples.size()));
                // 종이가 회색이거나 여러 장에 같은 그림이 있으면 로고에 원화가 섞여 배워진다. 깨끗한 내장 로고로 바꾼다.
                if (const auto Site = std::find_if(Sites.cbegin(),Sites.cend(),[&](const Mark& S) { return S.id_ == M.id_; }); Site != Sites.cend()) {
                    const bool Refined = Site->samples_ > 1;
                    bool Wider = false;
                    Result.removeIf([&](const Mark& B) {
                        if (Named.contains(B.id_)) return false;
                        const auto Rest = Outside(B,M);
                        if (!SamePlace(B,M) && Rest.isEmpty()) return false;
                        if (!Refined) return SamePlace(B,M) && Foreign(B,M) > .25;
                        // 로고에 다른 글자가 겹쳐 찍힌 책도 있다. 배운 표식이 로고 바깥도 거의 모든 장에서 지우면 그것을 쓴다.
                        int Pages = 0, Cleaner = 0;
                        if (Rest.width()*Rest.height() > .3*M.pattern_.width()*M.pattern_.height())
                            for (const auto& S : Samples.mid(0,24)) {
                                if (S.image_.size() != B.page_ || Stop.stop_requested()) continue;
                                ++Pages;
                                if (Rougher(M,B,{S},Rest,Stop) < -.02) ++Cleaner;
                            }
                        const bool Keep = Pages >= 4 && Cleaner*5 >= Pages*4;
                        Wider |= Keep;
                        return !Keep;
                    });
                    if (Wider) continue;
                }
                const auto It = std::find_if(Result.begin(), Result.end(), [&](const Mark& B) { return SamePlace(B,M); });
                if (It != Result.end() && !Named.contains(It->id_)) {
                    // 판이 섞인 표본에서 새로 배운 것보다 전에 배운 판이 장마다 더 잘 맞으면 그것을 계속 쓴다.
                    // 같은 판이면 전에 더 넓은 표본에서 배운 것을 지금의 표본이 뚜렷이 나을 때만 바꾼다.
                    int Old = 0, Fresh = 0;
                    if (Alike(*It,M)) {
                        const QRect Area((It->center_-QRectF(It->pattern_.rect()).center()).toPoint(),It->pattern_.size());
                        QList<MarkSample> Same;
                        for (const auto& S : Samples.mid(0,24)) if (S.image_.size() == It->page_) Same.append(S);
                        Old = !M.printed_ && !It->printed_ && M.solid_ == It->solid_ && !Same.isEmpty() &&
                            Rougher(M,*It,Same,Area,Stop) > -.05;
                    } else
                        for (const auto& S : Samples.mid(0,24))
                            for (const auto& Best : RecognizeMarks(S,{*It,M},Stop)) ++(Best.id_ == M.id_ ? Old : Fresh);
                    if (Old > Fresh) *It = M;
                    else It->id_ = M.id_;
                }
                else if (Result.size() < 6 && (It == Result.end() || !Alike(*It,M))) Result.append(M);
                else continue;
                Named.insert(M.id_);
            }
        }
        return Stop.stop_requested() ? QList<Mark>{} : Result;
    } catch (...) { return {}; }
}
