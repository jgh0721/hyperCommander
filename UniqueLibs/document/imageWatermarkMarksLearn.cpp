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
#include <QUuid>

namespace hc::document::watermark
{
    using namespace detail;
    namespace
    {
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

        std::optional<Mark> Solve(const std::vector<QImage>& Stack, const Seed& Candidate, QSize Page,
            int Samples, std::stop_token Stop)
        {
            const auto Size = Candidate.area_.size();
            const int W = Size.width(), H = Size.height();
            const auto Inner = Candidate.bounds_.translated(-Candidate.area_.topLeft());
            const int MarginSize = 8; // 표본에서 빠진 바깥 획까지 회귀할 여유
            const auto Support = Inner.adjusted(-MarginSize,-MarginSize,MarginSize,MarginSize).intersected(QRect({},Size));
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
            M.printed_ = Candidate.printed_ || (Margin && Position.width() < Page.width()/18 &&
                Position.height() < Page.height()/25 && std::abs(Position.center().x()-Page.width()/2) < Page.width()/8);
            M.kind_ = Margin ? Mark::Kind::Margin : Solid*2 > Count ? Mark::Kind::Opaque : Mark::Kind::Translucent;
            M.pages_ = int(Stack.size());
            M.samples_ = Samples;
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
                    const int Pad = std::max(32,std::clamp(qRound(Page.width()*24./1100)+9,14,85));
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

    QList<Mark> LearnMarks(const QList<MarkSample>& Samples, const QList<Mark>& Known, std::stop_token Stop)
    try {
        QList<Mark> Result;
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
        for (auto& M : Result) {
            if (!Unsolved(M,Samples,Stop)) continue;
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
        // 이전 책의 식별자를 계속 써야 사용자가 끈 표식을 다음 책에서 다시 켜지 않는다.
        if (!Known.isEmpty() && Samples.size() >= 4) {
            QList<int> Hits(Known.size(),0);
            QList<Mark> Adjusted = Known;
            for (const auto& S : Samples.mid(0,24)) {
                if (Stop.stop_requested()) return {};
                for (const auto& M : RecognizeMarks(S,Known,Stop)) {
                    for (int I = 0; I < Known.size(); ++I) {
                        if (M.id_ != Known[I].id_) continue;
                        if (!Hits[I]++) Adjusted[I] = M;
                    }
                }
            }
            for (int I = 0; I < Hits.size(); ++I) {
                if (Hits[I] < 2) continue;
                auto M = Adjusted[I];
                M.pages_ = Hits[I];
                M.samples_ = int(std::min<qsizetype>(24,Samples.size()));
                const auto It = std::find_if(Result.begin(), Result.end(), [&](const Mark& B) {
                    return QLineF(B.center_,Map(M.center_,B.page_,M.page_,M.anchor_,M.scaling_)).length() <
                        std::max(8.,B.pattern_.width()*.2);
                });
                if (It != Result.end()) It->id_ = M.id_;
                else if (Result.size() < 6) Result.append(M);
            }
        }
        return Stop.stop_requested() ? QList<Mark>{} : Result;
    } catch (...) { return {}; }
}
