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
#include <QJsonDocument>
#include <QtEndian>
#include <cstring>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace hc::document::watermark
{
    using namespace detail;
    namespace
    {
        // 압축하기 전에 행 끝의 정렬 바이트를 버린다. 같은 입력의 저장값이 매번 같아야 한다.
        constexpr int MaxBytes = 400 * 1024;

        bool Storable(const Mark& M)
        {
            return Valid(M) && !M.id_.isEmpty() && M.id_.size() <= 128 && M.pages_ >= 0 &&
                M.pages_ <= M.samples_ && M.samples_ <= 24 && int(M.kind_) >= 0 && int(M.kind_) <= 2;
        }
    }

    QJsonObject Mark::Encode() const
    try {
        if (!Storable(*this)) return {};
        QByteArray Raw;
        const auto Shape = ReadBody(*this);
        for (const auto* Image : {&pattern_, &mask_, &hole_, &Shape})
            for (int Y = 0; Y < Image->height(); ++Y)
                Raw.append(reinterpret_cast<const char*>(Image->constScanLine(Y)),Image->width()*(Image->depth()/8));
        const auto Compressed = qCompress(Raw);
        QJsonObject Value{{"version",2},{"id",id_},{"kind",int(kind_)},{"anchor",anchor_},{"scaling",scaling_},
            {"width",page_.width()},{"height",page_.height()},{"x",center_.x()},{"y",center_.y()},
            {"w",pattern_.width()},{"h",pattern_.height()},{"strength",strength_},{"pages",pages_},
            {"samples",samples_},{"printed",printed_},{"solid",solid_},{"data",QString::fromLatin1(Compressed.toBase64())}};
        const auto Paper = pattern_.text(QStringLiteral("paper"));
        if (!Paper.isEmpty()) Value.insert("paper",Paper);
        if (Compressed.isEmpty() || QJsonDocument(Value).toJson(QJsonDocument::Compact).size() > MaxBytes) return {};
        return Value;
    } catch (...) { return {}; }

    std::optional<Mark> Mark::Decode(const QJsonObject& Value)
    try {
        if (Value["version"].toInt() != 2 || !Value["printed"].isBool() || !Value["solid"].isBool() ||
            Value.size() != (Value.contains("paper") ? 18 : 17)) return {};
        Mark M;
        M.id_ = Value["id"].toString();
        M.kind_ = Kind(Value["kind"].toInt(-1));
        M.anchor_ = Value["anchor"].toInt(-1);
        M.scaling_ = Value["scaling"].toInt(-1);
        M.page_ = QSize(Value["width"].toInt(), Value["height"].toInt());
        M.center_ = QPointF(Value["x"].toDouble(-1), Value["y"].toDouble(-1));
        M.strength_ = Value["strength"].toDouble();
        M.pages_ = Value["pages"].toInt(-1);
        M.samples_ = Value["samples"].toInt(-1);
        M.printed_ = Value["printed"].toBool();
        M.solid_ = Value["solid"].toBool();
        const QSize Size(Value["w"].toInt(),Value["h"].toInt());
        if (!Fits(Size,MaxPattern) || Value["data"].toString().size() > MaxBytes) return {};
        const auto Z = QByteArray::fromBase64(Value["data"].toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
        const int Length = Size.width()*Size.height()*7;
        if (Z.size() <= 4 || qFromBigEndian<quint32>(Z.constData()) != quint32(Length)) return {};
        const auto Raw = qUncompress(Z);
        if (Raw.size() != Length) return {};
        M.pattern_ = QImage(Size,QImage::Format_RGBA8888);
        M.mask_ = Plane(Size);
        M.hole_ = Plane(Size);
        if (!Storable(M)) return {};
        auto* Src = Raw.constData();
        auto Shape = Plane(Size);
        for (auto* Image : {&M.pattern_, &M.mask_, &M.hole_, &Shape}) {
            const int Bytes = Image->width() * (Image->depth()/8);
            for (int Y = 0; Y < Image->height(); ++Y, Src += Bytes) std::memcpy(Image->scanLine(Y),Src,Bytes);
        }
        CacheBody(M,Shape);
        if (Value.contains("paper")) {
            const auto Paper = Value["paper"].toString();
            if (Paper.size() > 10 || qAlpha(Paper.toUInt()) != 255) return {};
            M.pattern_.setText(QStringLiteral("paper"),Paper);
        }
        return M;
    } catch (...) { return {}; }

    namespace
    {
        using State = MarkRepair::State;

        // 주변에 종이가 많으면 종이에서 떨어진 양으로, 망점과 선화에서는
        // 윤곽 양쪽의 차이로 세기를 잰다. 음각을 만들 수 있는 극단값은 배제한다.
        double Gain(const QImage& Input, const Match& F, QRgb Background, double Prior)
        {
            std::vector<double> Levels, Edges;
            const int Base = qGray(Background);
            for (int Y = 1; Y < Input.height()-1; ++Y) {
                const auto* P = F.pattern_.constScanLine(Y);
                const auto* Row = Input.constScanLine(Y);
                for (int X = 1; X < Input.width()-1; ++X) {
                    const auto* T = P+4*X;
                    if (!T[3]) continue;
                    const auto* V = Row+4*X;
                    const auto Gray = [](const uchar* Pixel) { return qGray(Pixel[0],Pixel[1],Pixel[2]); };
                    const double Change = (Gray(T)-Base)*T[3]/255.;
                    if (std::abs(Change) >= 15) Levels.push_back((Gray(V)-Base)/Change);
                    for (int D : {4, int(Input.bytesPerLine())}) {
                        const auto* B = T-D;
                        const auto* A = V-D;
                        const double Delta = Change - (Gray(B)-Base)*B[3]/255.;
                        if (std::abs(Delta) >= 16) Edges.push_back((Gray(V)-Gray(A))/Delta);
                    }
                }
            }
            // 여백과 그림에 걸친 표식은 중앙값이 원화에 끌려간다. 두 측정이 같은 세기를 가리키고
            // 배운 세기보다 더 많은 화소가 꼭 맞을 때만 다른 책의 판으로 보고 바꾼다.
            double Result = 0;
            for (auto* Values : {&Levels,&Edges}) {
                if (Values->size() < 24) continue;
                auto Mid = Values->begin() + Values->size()/2;
                std::nth_element(Values->begin(),Mid,Values->end());
                const double K = *Mid;
                const auto Agree = [&](double At, double Part) {
                    return std::count_if(Values->begin(),Values->end(),[&](double V) { return std::abs(V-At) < Part*At; });
                };
                if (K < .18 || K > 2.8 || Agree(K,.3)*2 < int(Values->size()) ||
                    Agree(K,.04)*4 <= Agree(Prior,.04)*5 || (Result && std::abs(K-Result) > .08*Result)) return Prior;
                if (!Result) Result = K;
            }
            if (Result) return Result;
            return Prior;
        }
    }

    QList<Mark> RecognizeMarks(const MarkSample& Page, const QList<Mark>& Known, std::stop_token Stop)
    try {
        QList<Mark> Output;
        const auto Original = Page.original_.isEmpty() ? Page.image_.size() : Page.original_;
        for (const auto& F : Locate(Page.image_,Original,Known,Stop)) {
            if (Stop.stop_requested()) return {};
            auto M = Known[F.index_];
            const auto RGB = Page.image_.copy(F.area_).convertToFormat(QImage::Format_RGBA8888);
            if (RGB.isNull()) return {};
            if (!F.strong_ && !M.solid_) M.strength_ = Gain(RGB,F,Median(RGB,F.hole_),M.strength_);
            const auto Center = QRectF(F.area_).center();
            M.center_ = QPointF(Center.x()*Original.width()/Page.image_.width(),Center.y()*Original.height()/Page.image_.height());
            const double R = Scale(Original,M.page_,M.scaling_);
            const auto Size = M.pattern_.size()*R;
            if (!Fits(Size,MaxPattern)) continue;
            for (auto* Image : {&M.pattern_,&M.mask_,&M.hole_})
                *Image = Image->scaled(Size, Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(Image->format());
            if (Size != Known[F.index_].pattern_.size()) CacheBody(M,ReadBody(Known[F.index_]).scaled(Size));
            M.page_ = Original;
            M.samples_ = M.pages_ = 1;
            if (Valid(M)) Output.append(M);
        }
        return Stop.stop_requested() ? QList<Mark>{} : Output;
    } catch (...) { return {}; }

    namespace
    {
        struct Run { int y_, first_, last_; };

        // 반전한 장에서는 흰 여백 전체가 한 성분이다. 한 화소씩 큐에 넣지 않고
        // 가로로 이어진 구간을 지우면서 위아래의 대각선 이웃까지 따라간다.
        template<class Visitor>
        void Regions(QImage Mask, Visitor Visit, std::stop_token Stop)
        {
            const int W = Mask.width(), H = Mask.height();
            std::vector<Run> Runs;
            const auto Take = [&](uchar* Row,int X,int Y) {
                int Left = X;
                while (Left && Row[Left-1]) --Left;
                while (X+1 < W && Row[X+1]) ++X;
                std::fill_n(Row+Left,X-Left+1,uchar(0));
                Runs.push_back({Y,Left,X});
                return X;
            };
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return;
                auto* Row = Mask.scanLine(Y);
                for (int X = 0; X < W; ++X) {
                    if (!Row[X]) continue;
                    Runs.clear();
                    X = Take(Row,X,Y);
                    for (size_t I = 0; I < Runs.size(); ++I) {
                        if ((I & 1023) == 0 && Stop.stop_requested()) return;
                        const auto R = Runs[I];
                        for (int V : {R.y_-1,R.y_+1}) {
                            if (V < 0 || V >= H) continue;
                            auto* Next = Mask.scanLine(V);
                            for (int U = std::max(0,R.first_-1); U <= std::min(W-1,R.last_+1); ++U)
                                if (Next[U]) U = Take(Next,U,V);
                        }
                    }
                    Visit(Runs);
                }
            }
        }

        // 반경 3인 타원의 각 줄 반폭. 글자 둘레와 구멍까지의 거리에 같은 모양을 쓴다.
        constexpr int Radius3[] = {0,2,3,3,3,2,0};

        bool OnPaper(const std::vector<Run>& Runs,QRect Box,const QImage& Gray,const QImage& Exclude,bool Dark)
        {
            // 잘린 창의 가장자리는 실제로 보이는 둘레만 센다. 획에 바로 붙은
            // 한 화소는 인쇄 번짐일 수 있고, 구멍 안에는 표식의 색만 남아 있다.
            Box = Box.adjusted(-3,-3,3,3).intersected(Gray.rect());
            auto Ring = Plane(Box.size());
            for (int Radius : {3,1}) {
                for (const auto& R : Runs) {
                    for (int D = -Radius; D <= Radius; ++D) {
                        const int Y = R.y_+D-Box.top();
                        if (Y < 0 || Y >= Box.height()) continue;
                        const int Half = Radius == 3 ? Radius3[D+3] : 1-std::abs(D);
                        const int Start = std::max(Box.left(),R.first_-Half);
                        const int End = std::min(Box.right(),R.last_+Half);
                        std::fill_n(Ring.scanLine(Y)+Start-Box.left(),End-Start+1,uchar(Radius == 3));
                    }
                }
            }
            int N = 0, Paper = 0;
            for (int Y = 0; Y < Box.height(); ++Y) {
                const auto* Row = Ring.constScanLine(Y);
                const auto* G = Gray.constScanLine(Y+Box.top())+Box.left();
                const auto* H = Exclude.constScanLine(Y+Box.top())+Box.left();
                for (int X = 0; X < Box.width(); ++X) {
                    if (!Row[X] || H[X]) continue;
                    ++N;
                    Paper += (Dark ? G[X] : 255-G[X]) > 185;
                }
            }
            return N >= 6 && Paper*10 >= 7*N;
        }

        bool LetterGroup(std::vector<int>& Heights,int Area,int Other,int White,int Outside)
        {
            if (Heights.size() < 3 || !Outside) return false;
            // 얇은 부호는 무리에 포함하되 비슷한 높이의 본문 글자 수에는 넣지 않는다.
            std::sort(Heights.begin(),Heights.end());
            const auto N = Heights.size();
            const double Minimum = .3*(Heights[(N-1)/2]+Heights[N/2]);
            int Count = 0;
            double Sum = 0, Squares = 0;
            for (int H : Heights) {
                if (H < Minimum) continue;
                ++Count;
                Sum += H;
                Squares += double(H)*H;
            }
            if (Count < 3) return false;
            const double Spread = std::sqrt(std::max(0.,Count*Squares-Sum*Sum))/Sum;
            // 참고 판정은 소수 둘째 자리로 반올림한 비율을 비교한다.
            return std::nearbyint(100.*Other/Area) <= 40 && std::nearbyint(100*Spread) <= 45 &&
                std::nearbyint(100.*White/Outside) >= 85;
        }

        // 참고 구현의 5×5 거리 변환과 같은 직선·대각선·두 칸 비스듬한
        // 이동 비용이다. 두 줄씩 여유를 둬 창 가장자리에서도 같은 식을 쓴다.
        QImage HaloDistance(const QImage& Core,QRect Box,std::stop_token Stop)
        {
            const int W = Box.width(), H = Box.height(), Pitch = W+4;
            std::vector<float> D(Pitch*(H+4),1000.f);
            const auto Step = [](float* P,int S,int R) {
                return std::min({P[0],P[-S]+1,P[-R]+1,
                    std::min(P[-R-S],P[-R+S])+1.4f,
                    std::min({P[-R-2*S],P[-R+2*S],P[-2*R-S],P[-2*R+S]})+2.1969f});
            };
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return {};
                const auto* Row = Core.constScanLine(Y+Box.y())+Box.x();
                auto* P = D.data()+(Y+2)*Pitch+2;
                for (int X = 0; X < W; ++X) P[X] = Row[X] ? 0 : Step(P+X,1,Pitch);
            }
            auto Out = Plane(Box.size());
            for (int Y = H-1; Y >= 0; --Y) {
                if (Stop.stop_requested()) return {};
                auto* P = D.data()+(Y+2)*Pitch+2;
                auto* Row = Out.scanLine(Y);
                for (int X = W-1; X >= 0; --X) {
                    P[X] = Step(P+X,-1,-Pitch);
                    Row[X] = uchar(std::min(255.f,std::ceil(P[X])));
                }
            }
            return Out;
        }

        // 알맹이와 흰 테두리 자체를 바탕으로 오인하지 않게 먼 화소만 넣는다.
        // 밝기와 표본 가중치를 함께 흐리고 나눗셈을 부등식으로 바꾼다.
        QImage DarkSide(const QImage& Gray,QRect Box,const QImage& Distance,int R,float Paper,std::stop_token Stop)
        {
            const float Sigma = 1.6f*R;
            const int Radius = qRound(Sigma*8+1)/2;
            const int W = Box.width(), H = Box.height();
            std::vector<float> K(Radius+1);
            float Sum = 0;
            for (int I = 0; I <= Radius; ++I) {
                K[I] = std::exp(-I*I/(2*Sigma*Sigma));
                Sum += K[I]*(I ? 2 : 1);
            }
            for (auto& V : K) V /= Sum;
            const auto Mirror = [](int X,int N) {
                if (N == 1) return 0;
                X = std::abs(X)%(2*N-2);
                return std::min(X,2*N-2-X);
            };
            // 바깥 표본은 넓힌 창에서 읽고 합성곱 결과는 거리 판정에 쓸 곳만 구한다.
            // 이웃을 더할 때마다 같은 행을 메모리에 다시 쓰지 않고 여덟 화소의
            // 밝기와 가중치를 한꺼번에 누적한다. 두 방향 모두 같은 순서로 더한다.
            const auto Filter = [&](float* Out,const float* Mid,int Step) {
                int X = 0;
#if defined(_M_X64) || defined(__SSE2__)
                for (; X+16 <= 2*W; X += 16) {
                    const auto* P = Mid+X;
                    const auto Center = _mm_set1_ps(K[0]);
                    auto A = _mm_mul_ps(_mm_loadu_ps(P),Center);
                    auto B = _mm_mul_ps(_mm_loadu_ps(P+4),Center);
                    auto C = _mm_mul_ps(_mm_loadu_ps(P+8),Center);
                    auto D = _mm_mul_ps(_mm_loadu_ps(P+12),Center);
                    for (int I = 1; I <= Radius; ++I) {
                        const auto Factor = _mm_set1_ps(K[I]);
                        const auto Pair = [&](int J) {
                            return _mm_mul_ps(Factor,_mm_add_ps(_mm_loadu_ps(P+J-I*Step),_mm_loadu_ps(P+J+I*Step)));
                        };
                        A = _mm_add_ps(A,Pair(0));
                        B = _mm_add_ps(B,Pair(4));
                        C = _mm_add_ps(C,Pair(8));
                        D = _mm_add_ps(D,Pair(12));
                    }
                    _mm_storeu_ps(Out+X,A);
                    _mm_storeu_ps(Out+X+4,B);
                    _mm_storeu_ps(Out+X+8,C);
                    _mm_storeu_ps(Out+X+12,D);
                }
#endif
                for (; X < 2*W; ++X) {
                    float V = K[0]*Mid[X];
                    for (int I = 1; I <= Radius; ++I) V += K[I]*(Mid[X-I*Step]+Mid[X+I*Step]);
                    Out[X] = V;
                }
            };
            std::vector<float> Line(2*(W+2*Radius)), Temp(2*W*(H+2*Radius));
            std::vector<int> Columns(W+2*Radius);
            for (int I = 0; I < int(Columns.size()); ++I)
                Columns[I] = Mirror(Box.x()+I-Radius,Gray.width());
            for (int Y = 0; Y < H+2*Radius; ++Y) {
                if (Stop.stop_requested()) return {};
                const int J = Mirror(Box.y()+Y-Radius,Gray.height());
                const auto* Row = Gray.constScanLine(J);
                const auto* D = J >= Box.top() && J <= Box.bottom() ? Distance.constScanLine(J-Box.y()) : nullptr;
                if (!D && std::all_of(Row+1,Row+Gray.width(),[&](uchar V) { return V == Row[0]; })) {
                    // 평평한 바탕 한 줄은 정규화한 가우시안을 거쳐도 같은 값이다.
                    auto* Out = Temp.data()+Y*2*W;
                    for (int X = 0; X < W; ++X) {
                        Out[2*X] = Row[0];
                        Out[2*X+1] = 1;
                    }
                    continue;
                }
                for (int X = 0; X < int(Columns.size()); ++X) {
                    const int I = Columns[X];
                    const bool Far = !D || I < Box.left() || I > Box.right() || D[I-Box.x()] > R+2;
                    Line[2*X] = Far ? Row[I] : 0;
                    Line[2*X+1] = float(Far);
                }
                Filter(Temp.data()+Y*2*W,Line.data()+2*Radius,2);
            }
            auto Zone = Plane(Box.size());
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return {};
                Filter(Line.data(),Temp.data()+(Y+Radius)*2*W,2*W);
                auto* Row = Zone.scanLine(Y);
                const auto* D = Distance.constScanLine(Y);
                for (int X = 0; X < W; ++X)
                    if (D[X] && Line[2*X+1] > .02f && Line[2*X] < (Paper-45)*Line[2*X+1]) Row[X] = 255;
            }
            return Zone;
        }

        bool Halo(const QImage& Gray,QRect Window,const QImage& Pattern,QRgb Paper,
            QRect& Area,QImage& Holes,std::stop_token Stop)
        {
            const int W = Pattern.width(), H = Pattern.height();
            const auto Offset = Area.topLeft()-Window.topLeft();
            auto Core = Plane(Gray.size());
            // 종이 - U = A * (종이 - 표식색). 그림자와 불투명한 흰 테두리는
            // 거리의 기준이 될 수 없다. 2×2 열기로 홀로 남은 점도 뺀다.
            const auto Solid = [&](const uchar* P) {
                return P[3] > 255*HoleAlpha && P[3]*std::max({qRed(Paper)-P[0],
                    qGreen(Paper)-P[1],qBlue(Paper)-P[2]}) > 40*255;
            };
            QRect Bounds;
            int Count = 0;
            for (int Y = 1; Y < H; ++Y) {
                if (Stop.stop_requested()) return false;
                const auto *A = Pattern.constScanLine(Y-1), *B = Pattern.constScanLine(Y);
                const int V = Y+Offset.y();
                auto* Top = Core.scanLine(V);
                auto* Bottom = Core.scanLine(std::min(V+1,Core.height()-1));
                bool Previous = Solid(A) && Solid(B);
                for (int X = 1; X < W; ++X) {
                    const bool Both = Solid(A+4*X) && Solid(B+4*X);
                    if (Previous && Both) {
                        const int U = X+Offset.x();
                        const int Last = std::min(U+1,Core.width()-1);
                        for (int I = U; I <= Last; ++I) {
                            if (!Top[I]) { Top[I] = 255; ++Count; }
                            if (!Bottom[I]) { Bottom[I] = 255; ++Count; }
                        }
                        Bounds |= QRect(U,V,2,2);
                    }
                    Previous = Both;
                }
            }
            if (Count < 60) return false;
            const int L = std::max(Bounds.width(),Bounds.height())-1;
            const int R = std::clamp(int(std::nearbyint(.028*L)),4,12);
            const int Limit = R+4;
            // 바탕 판정의 팽창이 끝 고리 바깥 세 화소까지 읽는다.
            const int Pad = Limit+3;
            const auto Box = Bounds.adjusted(-Pad,-Pad,Pad,Pad).intersected(Gray.rect());
            const float Pg = .299f*qRed(Paper)+.587f*qGreen(Paper)+.114f*qBlue(Paper);
            const auto Distance = HaloDistance(Core,Box,Stop);
            if (Distance.isNull()) return false;
            // 첫 세 고리의 표본 30개 중 75%가 희려면 적어도 23개는 있어야 한다.
            int Candidates = 0;
            for (int Y = 0; Y < Box.height() && Candidates < 23; ++Y) {
                const auto* G = Gray.constScanLine(Y+Box.y())+Box.x();
                const auto* D = Distance.constScanLine(Y);
                for (int X = 0; X < Box.width(); ++X) Candidates += D[X] && D[X] <= 3 && G[X] > Pg-40;
            }
            if (Candidates < 23) return false;
            // 흰 여백에서 알맹이 자체는 어둡게 남아도 바깥 표본이 모두 밝으면
            // 가중 평균이 어두워질 수 없다. 이때는 흐리기를 건너뛴다.
            bool Dark = false;
            for (int Y = 0; Y < Gray.height() && !Dark; ++Y) {
                const auto* G = Gray.constScanLine(Y);
                const auto* D = Y >= Box.top() && Y <= Box.bottom() ? Distance.constScanLine(Y-Box.y()) : nullptr;
                for (int X = 0; X < Gray.width(); ++X) {
                    if (G[X] >= Pg-45) continue;
                    if (D && X >= Box.left() && X <= Box.right() && D[X-Box.x()] <= R+2) continue;
                    Dark = true;
                    break;
                }
            }
            if (!Dark) return false;
            const auto Zone = DarkSide(Gray,Box,Distance,R,Pg,Stop);
            if (Zone.isNull()) return false;
            int Seen[17]{}, Bright[17]{};
            for (int Y = 0; Y < Box.height(); ++Y) {
                const auto* G = Gray.constScanLine(Y+Box.y())+Box.x();
                const auto* D = Distance.constScanLine(Y);
                const auto* Z = Zone.constScanLine(Y);
                for (int X = 0; X < Box.width(); ++X) {
                    if (!Z[X] || D[X] > Limit) continue;
                    ++Seen[D[X]];
                    Bright[D[X]] += G[X] > Pg-40;
                }
            }
            // 표본이 드문 고리는 버린다. 흰색이 계속되는 말풍선은 테두리가
            // 아니므로 한 칸을 건너뛴 뒤 실제로 어두워지는지도 확인한다.
            const auto Ratio = [&](int D) { return Seen[D] >= 30 ? double(Bright[D])/Seen[D] : -1.; };
            int Width = 1;
            for (int I = 2; I <= 3; ++I) if (Ratio(I) > Ratio(Width)) Width = I;
            if (Ratio(Width) < .75) return false;
            while (Width < Limit && Ratio(Width+1) >= .5) ++Width;
            if (Width > R+2) return false;
            bool Ends = false;
            for (int I = Width+2; I <= std::min(Limit,Width+4); ++I)
                if (Ratio(I) >= 0 && Ratio(I) <= .4) Ends = true;
            if (!Ends) return false;

            auto Expanded = Plane(Gray.size());
            for (int Y = 0; Y < H; ++Y)
                std::copy_n(Holes.constScanLine(Y),W,Expanded.scanLine(Y+Offset.y())+Offset.x());
            auto Larger = Area.translated(-Window.topLeft());
            for (int Y = 0; Y < Box.height(); ++Y) {
                auto* Out = Expanded.scanLine(Y+Box.y())+Box.x();
                const auto* D = Distance.constScanLine(Y);
                for (int X = 0; X < Box.width(); ++X) {
                    if (D[X] > Width+2 || Out[X]) continue;
                    bool Near = false;
                    for (int J = -3; J <= 3 && !Near; ++J) {
                        if (Y+J < 0 || Y+J >= Box.height()) continue;
                        const int Half = Radius3[J+3];
                        const auto* Row = Zone.constScanLine(Y+J);
                        for (int I = std::max(0,X-Half); I <= std::min(Box.width()-1,X+Half); ++I)
                            if (Row[I]) { Near = true; break; }
                    }
                    if (!Near) continue;
                    Out[X] = 255;
                    Larger |= QRect(X+Box.x(),Y+Box.y(),1,1);
                }
            }
            Holes = Expanded.copy(Larger);
            if (Holes.isNull()) throw std::bad_alloc();
            Area = Larger.translated(Window.topLeft());
            return true;
        }

        QImage RepairWindow(const QImage& Page,QRect Area,const QImage& Restored,QRect& Window)
        {
            // 표식 밖으로 이어진 글자와 테두리 너머의 바탕을 같은 창에서 본다.
            const int Pad = qRound(.07*Page.width());
            Window = Area.adjusted(-Pad,-Pad,Pad,Pad).intersected(Page.rect());
            const auto Offset = Area.topLeft()-Window.topLeft();
            auto Gray = GrayImage(Page.copy(Window));
            const auto Patch = GrayImage(Restored);
            if (Gray.isNull() || Patch.isNull()) throw std::bad_alloc();
            for (int Y = 0; Y < Area.height(); ++Y)
                std::copy_n(Patch.constScanLine(Y),Area.width(),Gray.scanLine(Y+Offset.y())+Offset.x());
            return Gray;
        }

        QImage TextContacts(const QImage& Gray,int Width,QPoint Offset,const QImage& Holes,std::stop_token Stop)
        {
            auto Exclude = Plane(Gray.size());
            for (int Y = 0; Y < Holes.height(); ++Y)
                std::copy_n(Holes.constScanLine(Y),Holes.width(),Exclude.scanLine(Y+Offset.y())+Offset.x());
            const int W = Gray.width(), H = Gray.height();
            QImage Contacts;
            for (bool Dark : {true,false}) {
                auto Ink = Plane(Gray.size());
                for (int Y = 0; Y < H; ++Y) {
                    if (Stop.stop_requested()) return {};
                    const auto* Row = Gray.constScanLine(Y);
                    const auto* Skip = Exclude.constScanLine(Y);
                    auto* Out = Ink.scanLine(Y);
                    for (int X = 0; X < W; ++X) Out[X] = !Skip[X] && (Dark ? Row[X] : 255-Row[X]) < 140;
                }
                auto Letters = Plane(Gray.size());
                std::vector<QPoint> Anchors;
                std::vector<int> Heights;
                Regions(std::move(Ink),[&](const auto& Runs) {
                    QRect Box;
                    int Pixels = 0;
                    for (const auto& R : Runs) {
                        Box |= QRect(R.first_,R.y_,R.last_-R.first_+1,1);
                        Pixels += R.last_-R.first_+1;
                    }
                    const int Length = std::max(Box.width(),Box.height());
                    if (Pixels < 8 || Length < std::max(5.,.006*Width) || Length > .05*Width ||
                        Pixels < .12*Box.width()*Box.height() || !OnPaper(Runs,Box,Gray,Exclude,Dark)) return;
                    for (const auto& R : Runs)
                        std::fill_n(Letters.scanLine(R.y_)+R.first_,R.last_-R.first_+1,uchar(255));
                    Anchors.emplace_back(Runs.front().first_,Runs.front().y_);
                    Heights.push_back(Box.height());
                },Stop);
                if (Heights.size() < 3) continue;

                // 조각마다 한 점에만 높이를 적어 무리를 합친 뒤에도 한 번씩만 센다.
                std::vector<int> Height(W*H);
                for (size_t I = 0; I < Anchors.size(); ++I)
                    Height[Anchors[I].y()*W+Anchors[I].x()] = Heights[I];
                const int R = std::max(3,int(std::nearbyint(.008*Width)));
                Regions(Expand(Letters,R,R),[&](const auto& Runs) {
                    Heights.clear();
                    int Pixels = 0, Other = 0, White = 0, Outside = 0;
                    for (const auto& Line : Runs) {
                        const int Y = Line.y_;
                        const auto* L = Letters.constScanLine(Y);
                        const auto* G = Gray.constScanLine(Y);
                        const auto* Skip = Exclude.constScanLine(Y);
                        for (int X = Line.first_; X <= Line.last_; ++X) {
                            if (Skip[X]) continue;
                            if (L[X]) {
                                ++Pixels;
                                if (Height[Y*W+X]) Heights.push_back(Height[Y*W+X]);
                            } else {
                                const int V = Dark ? G[X] : 255-G[X];
                                Other += V < 140;
                                White += V > 185;
                                ++Outside;
                            }
                        }
                    }
                    if (!LetterGroup(Heights,Pixels,Other,White,Outside)) return;
                    // 무리를 묶을 때 넓힌 상자가 아니라 실제 획이 닿은 구멍만 표시한다.
                    for (const auto& Line : Runs) {
                        const auto* L = Letters.constScanLine(Line.y_);
                        for (int X = Line.first_; X <= Line.last_; ++X) {
                            if (!L[X]) continue;
                            for (int D = -3; D <= 3; ++D) {
                                const int Y = Line.y_+D-Offset.y();
                                if (Y < 0 || Y >= Holes.height()) continue;
                                const int Half = Radius3[D+3], U = X-Offset.x();
                                const auto* Row = Holes.constScanLine(Y);
                                for (int I = std::max(0,U-Half); I <= std::min(Holes.width()-1,U+Half); ++I) {
                                    if (!Row[I]) continue;
                                    if (Contacts.isNull()) Contacts = Plane(Holes.size());
                                    Contacts.scanLine(Y)[I] = 255;
                                }
                            }
                        }
                    }
                },Stop);
            }
            return Contacts;
        }

        struct Surface
        {
            std::array<double,3> origin_{}, dx_{}, dy_{};
            int At(int X, int Y, int C) const { return Byte(origin_[C]+X*dx_[C]+Y*dy_[C]); }
        };

        // 종이의 완만한 명암은 한 색으로 덮으면 테두리로 남는다. 외곽 띠에서
        // 평면을 맞추고, 띠가 아닌 모든 노출 화소에서도 잡음 수준일 때만 쓴다.
        std::optional<Surface> PaperPlane(const QImage& Input, const QImage& Hole)
        {
            const int W = Input.width(), H = Input.height();
            if (W < 8 || H < 8) return {};
            Surface S;
            for (int C = 0; C < 3; ++C) {
                double Sum = 0, XSum = 0, YSum = 0, XX = 0, YY = 0;
                int N = 0;
                for (int Y = 0; Y < H; ++Y) {
                    const auto* Row = Input.constScanLine(Y);
                    for (int X = 0; X < W; ++X) {
                        if (Y >= 2 && Y < H-2 && X >= 2 && X < W-2) continue;
                        if (Hole.constScanLine(Y)[X]) return {};
                        const double U = X-(W-1)*.5, V = Y-(H-1)*.5;
                        const int A = Row[4*X+C];
                        Sum += A;
                        XSum += U*A;
                        YSum += V*A;
                        XX += U*U;
                        YY += V*V;
                        ++N;
                    }
                }
                S.dx_[C] = XSum/XX;
                S.dy_[C] = YSum/YY;
                if (std::abs(S.dx_[C]) > .5 || std::abs(S.dy_[C]) > .5) return {};
                S.origin_[C] = Sum/N - S.dx_[C]*(W-1)*.5 - S.dy_[C]*(H-1)*.5;
            }
            int N = 0, Bad = 0;
            double Err = 0;
            for (int Y = 0; Y < H; ++Y) {
                const auto* Row = Input.constScanLine(Y);
                for (int X = 0; X < W; ++X) {
                    if (Hole.constScanLine(Y)[X]) continue;
                    for (int C = 0; C < 3; ++C) {
                        const int V = Row[4*X+C] - S.At(X,Y,C);
                        Err += V*V;
                        Bad += std::abs(V) > 20;
                        ++N;
                    }
                }
            }
            if (Err > 16.*N || Bad*200 > N) return {};
            return S;
        }

    }

    QImage detail::GrowHoles(const QImage& Missing, const QImage& Limit)
    {
        auto Wide = Expand(Missing,1,1);
        Wide.invertPixels();
        auto Closed = Expand(Wide,1,1);
        Closed.invertPixels();
        // 불투명한 획의 JPEG 번짐까지 반경 2인 타원으로 넓힌다.
        auto Out = Expand(Closed,2,1);
        for (int Y = 0; Y < Out.height(); ++Y) {
            auto* Row = Out.scanLine(Y);
            const auto* Top = Y >= 2 ? Closed.constScanLine(Y-2) : nullptr;
            const auto* Bottom = Y+2 < Out.height() ? Closed.constScanLine(Y+2) : nullptr;
            for (int X = 0; X < Out.width(); ++X) {
                if (!Limit.constScanLine(Y)[X]) Row[X] = 0;
                else if ((Top && Top[X]) || (Bottom && Bottom[X])) Row[X] = 255;
            }
        }
        return Out;
    }

    namespace
    {
        void Clean(QImage& Image, const QImage& Pattern, const QImage& Mask, double K, QRgb Paper,
            std::stop_token Stop)
        {
            // 흰 종이 위의 작은 양자화 오차만 지운다. 이웃의 흐린 값까지 종이색과
            // 가까워야 하므로 글자의 가장자리와 망점은 바뀌지 않는다.
            const int W = Image.width(), H = Image.height();
            const int White[] = {qRed(Paper), qGreen(Paper), qBlue(Paper)};
            if (qGray(Paper) < 200) return;
            float Weights[5], Total = 0;
            for (int I = 0; I <= 4; ++I) {
                Weights[I] = std::exp(-I*I/(2*1.2f*1.2f));
                Total += Weights[I]*(I ? 2 : 1);
            }
            for (auto& V : Weights) V /= Total;
            std::vector<std::array<float,3>> Temp(W*H);
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return;
                const auto* Row = Image.constScanLine(Y);
                for (int X = 0; X < W; ++X) {
                    auto& D = Temp[Y*W+X];
                    for (int I = -4; I <= 4; ++I) {
                        const auto* Pixel = Row+4*std::clamp(X+I,0,W-1);
                        for (int C = 0; C < 3; ++C) D[C] += Weights[std::abs(I)]*Pixel[C];
                    }
                }
            }
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return;
                auto* Row = Image.scanLine(Y);
                const auto* P = Pattern.constScanLine(Y);
                for (int X = 0; X < W; ++X) {
                    const double A = K*P[4*X+3]/255;
                    if (A <= .03 || !Mask.constScanLine(Y)[X]) continue;
                    const double Tolerance = 5/std::max(.15,1-A);
                    bool Flat = true;
                    for (int C = 0; C < 3 && Flat; ++C) {
                        if (std::abs(Row[4*X+C]-White[C]) >= Tolerance*1.6) { Flat = false; break; }
                        float V = 0;
                        for (int I = -4; I <= 4; ++I)
                            V += Weights[std::abs(I)]*Temp[std::clamp(Y+I,0,H-1)*W+X][C];
                        Flat = std::abs(V-White[C]) < Tolerance*.6;
                    }
                    if (Flat) for (int C = 0; C < 3; ++C) Row[4*X+C] = uchar(White[C]);
                }
            }
        }

        struct Projection
        {
            double dot_ = 0, norm_ = 0;
            int count_ = 0;
            void Add(double Signal, double Value)
            {
                dot_ += Signal*Value;
                norm_ += Signal*Signal;
                ++count_;
            }
            double Ratio() const { return norm_ > 0 ? dot_/norm_ : 0; }
        };

        bool Sparse(const QImage& Holes)
        {
            QRect Box;
            int Count = 0;
            for (int Y = 0; Y < Holes.height(); ++Y) {
                const auto* Row = Holes.constScanLine(Y);
                for (int X = 0; X < Holes.width(); ++X) if (Row[X]) { Box |= QRect(X,Y,1,1); ++Count; }
            }
            return Count*10 < Box.width()*Box.height()*7;
        }

        // JPEG은 색을 밝기보다 거칠게 담아 잉크 색이 획 밖으로 서너 화소 번진다. 밝기는 원화의 것이므로
        // 둘레의 색에서 잉크 쪽으로 치우친 만큼만 되돌린다.
        void Unstain(const Match& F, const QImage& Page, MarkRepair& Result, std::stop_token Stop)
        {
            constexpr int Spread = 4, R = 8;
            const auto Area = F.area_.adjusted(-Spread,-Spread,Spread,Spread).intersected(Page.rect());
            const auto Source = Page.copy(Area).convertToFormat(QImage::Format_RGBA8888);
            if (Source.isNull()) throw std::bad_alloc();
            const int W = Area.width(), H = Area.height();
            const auto Shift = F.area_.topLeft()-Area.topLeft();
            auto Strokes = Plane(Area.size());
            double Ink[3]{}, Weight = 0;
            for (int Y = 0; Y < F.area_.height(); ++Y) {
                const auto* P = F.pattern_.constScanLine(Y);
                for (int X = 0; X < F.area_.width(); ++X) {
                    if (F.hole_.constScanLine(Y)[X] && Strokes.rect().contains(QPoint(X,Y)+Shift))
                        Strokes.scanLine(Y+Shift.y())[X+Shift.x()] = 255;
                    for (int C = 0; C < 3; ++C) Ink[C] += double(P[4*X+C])*P[4*X+3];
                    Weight += P[4*X+3];
                }
            }
            if (Weight <= 0) return;
            const auto Light = [](const auto& V) { return .299*V[0]+.587*V[1]+.114*V[2]; };
            for (auto& V : Ink) V /= Weight;
            const double Level = Light(Ink);
            double Square = 0;
            for (auto& V : Ink) { V -= Level; Square += V*V; }
            if (Square < 100) return;
            const auto Near = Expand(Strokes,Spread,Spread);
            struct Sum { double tint_[3]{}; int count_ = 0; };
            std::vector<Sum> Total((W+1)*(H+1));
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return;
                Sum Line;
                for (int X = 0; X < W; ++X) {
                    const auto* V = Source.constScanLine(Y)+4*X;
                    if (!Near.constScanLine(Y)[X]) {
                        const double L = Light(V);
                        for (int C = 0; C < 3; ++C) Line.tint_[C] += V[C]-L;
                        ++Line.count_;
                    }
                    auto& Out = Total[(Y+1)*(W+1)+X+1];
                    const auto& Above = Total[Y*(W+1)+X+1];
                    for (int C = 0; C < 3; ++C) Out.tint_[C] = Above.tint_[C]+Line.tint_[C];
                    Out.count_ = Above.count_+Line.count_;
                }
            }
            if (Result.image_.isNull()) Result.image_ = Page.copy();
            if (Result.image_.isNull()) throw std::bad_alloc();
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return;
                for (int X = 0; X < W; ++X) {
                    if (!Near.constScanLine(Y)[X] || Strokes.constScanLine(Y)[X]) continue;
                    const int A = std::max(0,Y-R)*(W+1), B = std::min(H,Y+R+1)*(W+1), L = std::max(0,X-R), N = std::min(W,X+R+1);
                    const int Seen = Total[B+N].count_-Total[A+N].count_-Total[B+L].count_+Total[A+L].count_;
                    if (Seen < 8) continue;
                    const QPoint Pos = Area.topLeft()+QPoint(X,Y);
                    const auto Old = Result.image_.pixelColor(Pos);
                    const int V[] = {Old.red(),Old.green(),Old.blue()};
                    const double Gray = Light(V);
                    double Lean = 0;
                    for (int C = 0; C < 3; ++C) {
                        const double Base = (Total[B+N].tint_[C]-Total[A+N].tint_[C]-Total[B+L].tint_[C]+Total[A+L].tint_[C])/Seen;
                        Lean += (V[C]-Gray-Base)*Ink[C]/Square;
                    }
                    Lean = std::clamp(Lean,0.,1.);
                    if (Lean <= 0) continue;
                    Result.image_.setPixelColor(Pos,QColor(Byte(V[0]-Lean*Ink[0]),Byte(V[1]-Lean*Ink[1]),Byte(V[2]-Lean*Ink[2]),Old.alpha()));
                }
            }
        }

        void Restore(const Match& F, const Mark& M, const QImage& Page, MarkRepair& Result, std::stop_token Stop)
        {
            auto& Item = Result.items_[F.index_];
            const auto RGB = Page.copy(F.area_).convertToFormat(QImage::Format_RGBA8888);
            if (RGB.isNull()) throw std::bad_alloc();
            const auto Level = M.pattern_.text(QStringLiteral("paper")).toUInt();
            if (F.strong_ || M.solid_) {
                // 두어 장뿐인 진한 판에 옅은 판의 역함수를 쓰면 윤곽이 두 겹으로 남는다.
                auto Area = F.area_;
                auto Missing = F.hole_;
                QRect Window;
                const auto Gray = RepairWindow(Page,F.area_,RGB,Window);
                const bool Strokes = M.solid_ && Sparse(F.hole_);
                if (!F.strong_ && !Strokes) Halo(Gray,Window,F.pattern_,Level ? QRgb(Level) : qRgb(255,255,255),Area,Missing,Stop);
                if (Stop.stop_requested()) return;
                // 획만 메울 때는 밑의 글자가 거의 그대로 남으므로 보호하느라 표식을 남기지 않는다.
                const auto Contacts = Strokes ? QImage() : TextContacts(Gray,Page.width(),Area.topLeft()-Window.topLeft(),Missing,Stop);
                if (Strokes) Unstain(F,Page,Result,Stop);
                const auto Keep = ProtectText(Missing,Contacts,Stop);
                Item.area_ = Area;
                Item.state_ = Keep.isNull() ? State::Covered : State::Text;
                for (int Y = 0; Y < Missing.height(); ++Y) {
                    const auto* Row = Missing.constScanLine(Y);
                    if (std::any_of(Row,Row+Missing.width(),[](uchar V) { return V != 0; })) {
                        Result.holes_.append({Area,Missing});
                        break;
                    }
                }
                return;
            }
            double Noise = 0;
            const auto Background = Median(RGB,F.hole_,&Noise);
            const auto PlaneFit = Noise > 4 ? PaperPlane(RGB,F.hole_) : std::optional<Surface>{};
            const int Base[] = {qRed(Background), qGreen(Background), qBlue(Background)};
            // 학습 때 정해진 한 가지 역함수를 실루엣 전체에 쓴다. 화소마다 후보를
            // 바꾸면 원래 한 색이던 원판이 조각조각 남는다.
            const double K = M.strength_;
            auto Changed = RGB.copy();
            if (Changed.isNull()) throw std::bad_alloc();
            auto Missing = Plane(RGB.size());
            const int W = RGB.width(), H = RGB.height();
            Projection All;
            int Count = 0, Lost = 0, Flat = 0;
            int Chroma = 0, Outside = 0;
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return;
                const auto* Row = RGB.constScanLine(Y);
                const auto* Pattern = F.pattern_.constScanLine(Y);
                auto* Out = Changed.scanLine(Y);
                auto* Holes = Missing.scanLine(Y);
                for (int X = 0; X < W; ++X) {
                    if (!F.hole_.constScanLine(Y)[X]) {
                        const auto* V = Row+4*X;
                        Chroma += std::max({V[0],V[1],V[2]})-std::min({V[0],V[1],V[2]});
                        ++Outside;
                    }
                    if (!F.mask_.constScanLine(Y)[X]) continue;
                    const auto* P = Pattern+4*X;
                    const double A = P[3]*K/255;
                    ++Count;
                    const bool Failed = A > HoleAlpha;
                    int Error = 0;
                    for (int C = 0; C < 3; ++C) {
                        const int I = 4*X+C;
                        const double V = (Row[I]-A*P[C])/std::max(.14,1-A);
                        Out[I] = Byte(V);
                        Error += std::abs(Out[I]-(PlaneFit ? PlaneFit->At(X,Y,C) : Base[C]));
                    }
                    Flat += Error <= 45;
                    if (Failed) { ++Lost; Holes[X] = 255; }
                    if (X == 0 || Y == 0 || A > HoleAlpha) continue;
                    for (const int D : {4,int(RGB.bytesPerLine())}) {
                        const auto* B = P-D;
                        const auto* Pixel = Out+4*X;
                        const auto Gray = [](const uchar* V) { return qGray(V[0],V[1],V[2]); };
                        const int Surface = (Gray(Pixel)+Gray(Pixel-D))/2;
                        const double Signal = A*(Gray(P)-Surface)-B[3]*K/255*(Gray(B)-Surface);
                        if (std::abs(Signal) < 9) continue;
                        const int Detail = std::clamp(Gray(Pixel)-Gray(Pixel-D), -64, 64);
                        All.Add(Signal,Detail);
                    }
                }
            }
            if (!Count) return;
            const bool Opaque = M.kind_ == Mark::Kind::Opaque || Lost*4 > Count*3;
            QRect HoleArea = F.area_;
            QImage Contacts;
            bool Border = false;
            if (Lost) {
                Missing = GrowHoles(Missing,F.hole_);
                QRect Window;
                const auto Gray = RepairWindow(Page,F.area_,Changed,Window);
                Border = Halo(Gray,Window,F.pattern_,Level ? QRgb(Level) : qRgb(255,255,255),HoleArea,Missing,Stop);
                if (Stop.stop_requested()) return;
                Contacts = TextContacts(Gray,Page.width(),HoleArea.topLeft()-Window.topLeft(),Missing,Stop);
            }
            const auto Shift = F.area_.topLeft()-HoleArea.topLeft();
            const auto Keep = ProtectText(Missing,Contacts,Stop);
            const bool Text = !Keep.isNull();
            // 얕은 구멍은 채우더라도, 글자 무리가 걸린 곳을 한 색으로 덮지는 않는다.
            // 테두리가 발견되면 원래 상자 안에서 잰 바탕색도 그 테두리에 오염될 수 있다.
            const bool Paper = !Border && Contacts.isNull() && (Lost || M.samples_ < 4) && (Noise <= (Opaque ? 8 : 5) || PlaneFit) &&
                (Opaque || Flat*100 >= Count*98);
            if (!Paper) Clean(Changed,F.pattern_,F.mask_,K,Level ? QRgb(Level) : Background,Stop);
            // 흑백 원화에 첫 장의 색 글자가 비치지 않도록 표식 바깥의 채도로만 판단한다.
            const bool Plain = Outside > 50 && Chroma < 3*Outside;
            const double Residual = All.Ratio();
            bool Holes = false;
            for (int Y = 0; !Paper && Lost && !Holes && Y < Missing.height(); ++Y) {
                const auto* Row = Missing.constScanLine(Y);
                Holes = std::any_of(Row,Row+Missing.width(),[](uchar V) { return V != 0; });
            }
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return;
                const auto* Before = RGB.constScanLine(Y);
                const auto* After = Changed.constScanLine(Y);
                for (int X = 0; X < W; ++X) {
                    const bool Hole = Missing.constScanLine(Y+Shift.y())[X+Shift.x()] != 0;
                    if (!(Paper && Hole) && !F.mask_.constScanLine(Y)[X]) continue;
                    if (Text && Keep.constScanLine(Y+Shift.y())[X+Shift.x()]) continue;
                    const int I = X*4;
                    // 구멍 밖에서 되살린 획은 평평한 여백의 색으로 덮으면 사라진다.
                    const auto Tone = [&](int C) { return PlaneFit ? PlaneFit->At(X,Y,C) : Base[C]; };
                    const bool Fill = Paper && (Hole || (std::abs(After[I]-Tone(0)) +
                        std::abs(After[I+1]-Tone(1)) + std::abs(After[I+2]-Tone(2)) <= 45));
                    const auto Value = [&](int C) { return Fill ? Tone(C) : int(After[I+C]); };
                    int R = Value(0), G = Value(1), B = Value(2);
                    if (Plain && F.pattern_.constScanLine(Y)[I+3]*K > .02*255)
                        R = G = B = Byte(.299*R+.587*G+.114*B);
                    if (Before[I] == R && Before[I+1] == G && Before[I+2] == B) continue;
                    if (Result.image_.isNull()) {
                        // 회색 ICC를 RGB 그림에 붙이면 뷰어의 색 변환이 실패한다.
                        // 입력의 복사본에 바뀐 화소만 써서 프로필과 정밀도, 알파를 그대로 둔다.
                        Result.image_ = Page.copy();
                        if (Result.image_.isNull()) throw std::bad_alloc();
                    }
                    const auto Pos = F.area_.topLeft()+QPoint(X,Y);
                    auto Color = Page.pixelColor(Pos);
                    Color.setRed(R);
                    Color.setGreen(G);
                    Color.setBlue(B);
                    Result.image_.setPixelColor(Pos,Color);
                }
            }
            Item.area_ = HoleArea;
            Item.residual_ = Paper ? 0 : std::abs(Residual);
            Item.state_ = Text ? State::Text : !Holes ? State::Restored : Opaque ? State::Covered : State::Partial;
            if (Holes) Result.holes_.append({HoleArea,Missing});
        }
    }

    MarkRepair RepairMarks(const QImage& Page, QSize Original, const QList<Mark>& Marks, std::stop_token Stop)
    try {
        MarkRepair Result;
        if (!Fits(Page.size()) || Stop.stop_requested() || Page.depth() < 8 || Page.format() == QImage::Format_Indexed8 ||
            Page.format() == QImage::Format_Alpha8) return {};
        for (const auto& M : Marks) Result.items_.append({M.id_,State::Absent,{},0});
        for (const auto& F : Locate(Page,Original,Marks,Stop)) {
            if (Stop.stop_requested()) return {};
            Restore(F,Marks[F.index_],Page,Result,Stop);
        }
        return Stop.stop_requested() ? MarkRepair{} : Result;
    } catch (...) { return {}; }

    std::optional<MarkHole> FindPasted(const QImage& Page, QSize Original, const Mark& M, std::stop_token Stop)
    try {
        constexpr int Near = 45, Vivid = 60, Few = 400;
        struct Probe { int x_, y_; QRgb ink_; };
        if (!Valid(M) || !Fits(Page.size()) || Page.depth() < 8) return {};
        if (Original.isEmpty()) Original = Page.size();
        const double Base = Scale(Original,M.page_,M.scaling_)*Page.width()/Original.width();
        const int W = M.pattern_.width(), H = M.pattern_.height();
        std::array<int,256> Alpha{};
        for (int Y = 0; Y < H; ++Y)
            for (int X = 0; X < W; ++X) ++Alpha[M.pattern_.constScanLine(Y)[4*X+3]];
        // 배운 불투명도는 옅은 판의 것이다. 가장 짙은 5% 를 꽉 찬 잉크로 본다.
        int Top = 255;
        for (int N = 0, All = W*H-Alpha[0]; Top > 1 && (N += Alpha[Top]) < All/20; --Top) {}
        const auto Colour = [](const uchar* P) { return std::max({P[0],P[1],P[2]})-std::min({P[0],P[1],P[2]}); };
        QImage Ink(M.pattern_.size(),QImage::Format_RGBA8888);
        if (Ink.isNull()) return {};
        std::vector<Probe> Inside, Outside;
        for (int Y = 0; Y < H; ++Y) {
            const auto* P = M.pattern_.constScanLine(Y);
            auto* Q = Ink.scanLine(Y);
            for (int X = 0; X < W; ++X, P += 4, Q += 4) {
                std::copy_n(P,3,Q);
                Q[3] = uchar(std::min(255,P[3]*255/Top));
                if (Q[3] > 150 && Colour(P) > Vivid) Inside.push_back({X,Y,qRgb(P[0],P[1],P[2])});
            }
        }
        if (int(Inside.size()) < Few) return {};
        const auto Input = Page.convertToFormat(QImage::Format_RGB32);
        if (Input.isNull()) return {};
        // 흑백 장은 여기서 끝난다.
        const auto Row = [](const QImage& I, int Y) { return reinterpret_cast<const QRgb*>(I.constScanLine(Y)); };
        qint64 Bright = 0;
        for (int Y = 0; Y < Input.height(); Y += 4)
            for (int X = 0; X < Input.width(); X += 4) {
                const auto C = Row(Input,Y)[X];
                Bright += std::max({qRed(C),qGreen(C),qBlue(C)})-std::min({qRed(C),qGreen(C),qBlue(C)}) > Vivid/2;
            }
        if (Bright*16 < Few/2) return {};
        const auto Solid = [&](int X, int Y) { return X >= 0 && Y >= 0 && X < W && Y < H && Ink.constScanLine(Y)[4*X+3] > 60; };
        for (const auto& P : Inside)
            for (const auto D : {QPoint(5,0),QPoint(-5,0),QPoint(0,5),QPoint(0,-5)})
                if (!Solid(P.x_+D.x(),P.y_+D.y()) && !Solid(P.x_+D.x()*3/5,P.y_+D.y()*3/5)) Outside.push_back({P.x_+D.x(),P.y_+D.y(),P.ink_});
        // 이웃한 화소는 거의 같은 말을 하므로 흩어서 조금만 견준다.
        const auto Thin = [](std::vector<Probe>& List, size_t Most) {
            for (size_t I = 0, N = List.size(); I < std::min(Most,N); ++I) std::swap(List[I],List[I+(I*7919+104729)%(N-I)]);
            List.resize(std::min(Most,List.size()));
        };
        Thin(Inside,192);
        Thin(Outside,192);
        if (Outside.size() < 48) return {};
        const auto Same = [](QRgb A, QRgb B) {
            return std::abs(qRed(A)-qRed(B)) < Near && std::abs(qGreen(A)-qGreen(B)) < Near && std::abs(qBlue(A)-qBlue(B)) < Near;
        };
        // 불투명도를 낮게 배운 만큼 잉크는 실제보다 진하다. 흰 종이 위의 모습은 그대로 두고 불투명도를 바꾼 색
        const auto Ease = [](QRgb C, double Rate) {
            const auto Part = [Rate](int V) { return qRound(255-(255-V)/Rate); };
            return qRgb(Part(qRed(C)),Part(qGreen(C)),Part(qBlue(C)));
        };
        struct Place { int hits_ = 0; double scale_ = 0, rate_ = 1; int x_ = 0, y_ = 0; };
        const auto Hits = [&](const QImage& Where, const std::vector<Probe>& List, size_t From, size_t To, double S, int X, int Y) {
            int N = 0;
            for (size_t I = From; I < std::min(To,List.size()); ++I) {
                const int U = X+qRound(List[I].x_*S), V = Y+qRound(List[I].y_*S);
                if (U >= 0 && V >= 0 && U < Where.width() && V < Where.height()) N += Same(Row(Where,V)[U],List[I].ink_);
            }
            return N;
        };
        // 줄인 그림에서 후보를 찾고 원본에서 자리를 다듬는다.
        const int Shrink = std::clamp(int(std::min(W,H)*Base/40),1,4);
        const auto Small = Shrink == 1 ? Input : Input.scaled(Input.width()/Shrink,Input.height()/Shrink,Qt::IgnoreAspectRatio,Qt::SmoothTransformation)
            .convertToFormat(QImage::Format_RGB32);
        if (Small.isNull()) return {};
        Place Best;
        std::vector<Probe> Used;
        for (const double Rate : {1.,1.15,1.3}) {
            auto Inks = Inside;
            for (auto& P : Inks) P.ink_ = Ease(P.ink_,Rate);
            Place Rough;
            for (double S = .7*Base; S < 1.42*Base; S *= 1.035) {
                const double Z = S/Shrink;
                for (int Y = 0; Y < Small.height()-int(H*Z); ++Y) {
                    if (Stop.stop_requested()) return {};
                    for (int X = 0; X < Small.width()-int(W*Z); ++X) {
                        int N = Hits(Small,Inks,0,8,Z,X,Y);
                        if (N < 3 || (N += Hits(Small,Inks,8,32,Z,X,Y)) < 11) continue;
                        N += Hits(Small,Inks,32,Inks.size(),Z,X,Y);
                        if (N > Rough.hits_) Rough = {N,S,Rate,X*Shrink,Y*Shrink};
                    }
                }
            }
            if (!Rough.hits_) continue;
            const int Reach = Shrink+3;
            for (const double F : {.97,.98,.99,1.,1.01,1.02,1.03})
                for (int Y = -Reach; Y <= Reach; ++Y)
                    for (int X = -Reach; X <= Reach; ++X)
                        if (const int N = Hits(Input,Inks,0,Inks.size(),Rough.scale_*F,Rough.x_+X,Rough.y_+Y); N > Best.hits_)
                            Best = {N,Rough.scale_*F,Rate,Rough.x_+X,Rough.y_+Y};
        }
        if (!Best.hits_) return {};
        for (auto& P : Outside) P.ink_ = Ease(P.ink_,Best.rate_);
        const double In = double(Best.hits_)/Inside.size();
        const double Out = double(Hits(Input,Outside,0,Outside.size(),Best.scale_,Best.x_,Best.y_))/Outside.size();
        if (In < .5 || Out > In/2) return {};
        const int Edge = std::max(4,qRound(5*Best.scale_)), Reach = std::max(8,qRound(12*Best.scale_));
        const QRect Spot(Best.x_,Best.y_,std::max(1,qRound(W*Best.scale_)),std::max(1,qRound(H*Best.scale_)));
        const auto Area = Spot.adjusted(-Reach-Edge,-Reach-Edge,Reach+Edge,Reach+Edge).intersected(Input.rect());
        const auto Shape = Ink.scaled(Spot.size(),Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
        if (Shape.isNull()) return {};
        // 함께 찍힌 글자가 빠지는 등 판이 조금씩 다르므로 색이 맞는 화소만 덮는다.
        auto Found = Plane(Area.size());
        std::vector<std::pair<QPoint,QRgb>> Now, Next;
        const auto Shift = Spot.topLeft()-Area.topLeft();
        const auto Seen = [&](QPoint P) { return Row(Input,P.y()+Area.y())[P.x()+Area.x()]; };
        for (int Y = 0; Y < Shape.height(); ++Y)
            for (int X = 0; X < Shape.width(); ++X) {
                const auto P = QPoint(X,Y)+Shift;
                const auto* Q = Shape.constScanLine(Y)+4*X;
                if (Q[3] < 128 || !Found.rect().contains(P)) continue;
                const auto C = Ease(qRgb(Q[0],Q[1],Q[2]),Best.rate_);
                if (!Same(Seen(P),C)) continue;
                Found.scanLine(P.y())[P.x()] = 255;
                if (Colour(Q) > Vivid) Now.push_back({P,C});
            }
        // 배울 때 다른 글자에 가려 모르는 끝부분은 이어진 같은 색으로 넓힌다.
        for (int Step = 0; Step < Reach && !Now.empty(); ++Step, Now.swap(Next), Next.clear())
            for (const auto& [P,C] : Now)
                for (const auto D : {QPoint(1,0),QPoint(-1,0),QPoint(0,1),QPoint(0,-1)}) {
                    const auto Q = P+D;
                    if (!Found.rect().contains(Q) || Found.constScanLine(Q.y())[Q.x()] || !Same(Seen(Q),C)) continue;
                    Found.scanLine(Q.y())[Q.x()] = 255;
                    Next.push_back({Q,C});
                }
        return MarkHole{Area,Expand(Found,Edge,Edge)};
    } catch (...) { return {}; }
}
