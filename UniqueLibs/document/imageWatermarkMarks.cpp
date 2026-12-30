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
            if (!M.source_) {
                M.source_ = std::make_shared<Mark>(Known[F.index_]);
                M.frame_ = M.pattern_.rect();
            }
            const double Wide = double(Size.width())/M.pattern_.width(), High = double(Size.height())/M.pattern_.height();
            M.frame_ = {M.frame_.x()*Wide,M.frame_.y()*High,M.frame_.width()*Wide,M.frame_.height()*High};
            // 크기가 같은 여러 장에서 배운 표식은 화소 격자에 이미 맞아 있다. 다시 맞추면 그 장의 원화에 끌려간다.
            // 한 화 안에서도 장의 너비는 몇 화소씩 다르다. 견본을 늘이거나 줄이지 않고 놓을 수 있으면 화소까지 맞는 것은 같다.
            M.exact_ = M.samples_ >= 4 && Original == Page.image_.size() && Size == M.pattern_.size();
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

    bool detail::Uncrowded(const Layer& Ink, const QImage& Art)
    {
        qint64 Drawn = 0, Body = 0;
        for (int Y = 0; Y < Art.height(); ++Y)
            for (int X = 0; X < Art.width(); ++X) {
                if (Ink.data_[size_t(Y)*Art.width()+X][0] <= .02f) continue;
                ++Body;
                Drawn += Art.constScanLine(Y)[X] != 0;
            }
        // 772장 가운데 통째로 다시 그린 장을 견주면, 이보다 많이 그려진 장은 절반 넘게 대사나 그림을 잃었다.
        return Drawn*20 < Body*3;
    }
    bool detail::Bold(const QImage& Pattern)
    {
        QRect Box;
        int Body = 0, Heavy = 0;
        for (int Y = 0; Y < Pattern.height(); ++Y) {
            const auto* P = Pattern.constScanLine(Y);
            for (int X = 0; X < Pattern.width(); ++X, P += 4) {
                if (P[3] <= 30) continue;
                Box |= QRect(X,Y,1,1);
                ++Body;
                Heavy += P[3]*(255-qGray(P[0],P[1],P[2])) > 95*255;
            }
        }
        // 로고마다 짙은 쪽 4분의 1의 값을 재면 되살리는 편이 나은 로고는 82 까지, 획이 그대로 남는 로고는 113 부터다.
        // 원판이나 그림이 있는 로고는 상자의 절반 넘게 덮으므로 통째로 다시 그리면 원화를 너무 많이 잃는다.
        return Body > 0 && Heavy*4 >= Body && Body*2 < Box.width()*Box.height();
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

        // 몇 장으로 만든 견본에는 획에서 떨어진 곳에 옅은 잡티가 섞인다. 잿빛 종이에서는 그만큼 밝은 얼룩이 된다.
        // 옅은 원판과는 가릴 수 없으므로 원판이 들어갈 자리가 없는 가로로 아주 긴 글자 표식에서만 빼고, 넓으면 띠로 보고 둔다.
        QImage Unspotted(const QImage& Pattern)
        {
            const int W = Pattern.width(), H = Pattern.height();
            if (W*10 < H*35) return Pattern;
            auto Strokes = Plane(Pattern.size());
            for (int Y = 0; Y < H; ++Y)
                for (int X = 0; X < W; ++X) if (Pattern.constScanLine(Y)[4*X+3] > 38) Strokes.scanLine(Y)[X] = 255;
            const auto Near = Expand(Strokes,3,3);
            auto Out = Pattern.copy();
            if (Out.isNull()) throw std::bad_alloc();
            int Gone = 0;
            for (int Y = 0; Y < H; ++Y)
                for (int X = 0; X < W; ++X) {
                    auto* P = Out.scanLine(Y)+4*X;
                    if (Near.constScanLine(Y)[X] || !P[3]) continue;
                    std::fill_n(P,4,uchar(0));
                    ++Gone;
                }
            return Gone*4 < W*H ? Out : Pattern;
        }

        // 알아본 자리에서 견본을 화소보다 잘게 다시 놓는다. 한 화소만 어긋나도 지운 자리에 밝고 어두운 윤곽이 나란히 남는다.
        double Realign(Match& F, const Mark& M, const QImage& Page, std::stop_token Stop)
        {
            const auto& Source = *M.source_;
            const auto Clean = Unspotted(Source.pattern_);
            const double Wide = double(F.area_.width())/M.pattern_.width(), High = double(F.area_.height())/M.pattern_.height();
            const QRectF Seen(F.area_.x()+M.frame_.x()*Wide,F.area_.y()+M.frame_.y()*High,M.frame_.width()*Wide,M.frame_.height()*High);
            const auto Best = M.fitted_.isEmpty() ? Refit(Page,Clean,Seen,M.strength_,true,Stop) :
                Placement{M.fitted_,M.strength_,0,0,M.sharp_};
            const auto Area = Best.area_.toAlignedRect().intersected(Page.rect());
            if (Best.rest_ < 0 || Area.isEmpty() || Stop.stop_requested()) return M.strength_;
            const auto Ink = Place(Clean,Best.area_,Area,Best.sharp_);
            QImage Pattern(Area.size(),QImage::Format_RGBA8888);
            if (Pattern.isNull()) throw std::bad_alloc();
            auto Mask = Plane(Area.size()), Hole = Plane(Area.size());
            const int W = Source.pattern_.width(), H = Source.pattern_.height();
            for (int Y = 0; Y < Area.height(); ++Y) {
                const int V = std::clamp(int((Area.y()+Y+.5-Best.area_.y())*H/Best.area_.height()),0,H-1);
                const auto *From = Source.pattern_.constScanLine(V), *On = Source.mask_.constScanLine(V), *Open = Source.hole_.constScanLine(V);
                auto* P = Pattern.scanLine(Y);
                for (int X = 0; X < Area.width(); ++X, P += 4) {
                    const int U = std::clamp(int((Area.x()+X+.5-Best.area_.x())*W/Best.area_.width()),0,W-1);
                    const auto& Cell = Ink.data_[size_t(Y)*Area.width()+X];
                    const float A = Cell[0];
                    for (int C = 0; C < 3; ++C) P[C] = A > .002f ? Byte(Cell[C+1]/A) : uchar(0);
                    // 번호처럼 밑을 모르는 곳은 짙기를 낮춰 맞추더라도 구멍으로 남긴다.
                    const bool Lost = From[4*U+3] > 255*HoleAlpha && Best.strength_ < 1;
                    P[3] = Byte(255*std::min(1.,Lost ? A/Best.strength_ : double(A)));
                    if (On[U] || A > .004f) Mask.scanLine(Y)[X] = 255;
                    if (Open[U]) Hole.scanLine(Y)[X] = 255;
                }
            }
            F.area_ = Area;
            F.whole_ = Best.area_;
            F.pattern_ = Pattern;
            F.mask_ = Mask;
            F.hole_ = Hole;
            return Best.strength_;
        }

        // 흑백 원화에 색 로고가 비치지 않게 색을 뺄 때 손대지 않을 화소. 잿빛 획만 지나가 표식이 물들였을 수 없는 곳과,
        // 표식에서 떨어진 곳에서 이어져 들어온 원화의 색이다.
        QImage Colored(const QImage& Window, const Layer& Ink, const QImage& Strokes)
        {
            const int W = Window.width(), H = Window.height();
            auto Dyed = Plane(Window.size());
            for (int Y = 0; Y < H; ++Y)
                for (int X = 0; X < W; ++X) {
                    const auto& [A,R,G,B] = Ink.data_[size_t(Y)*W+X];
                    if (std::max({R,G,B})-std::min({R,G,B}) > 8) Dyed.scanLine(Y)[X] = 255;
                }
            Dyed = Expand(Dyed,4,4);
            const auto Near = Expand(Strokes,5,5);
            const auto Chroma = [&](int X, int Y) {
                const auto* P = Window.constScanLine(Y)+4*X;
                return std::max({P[0],P[1],P[2]})-std::min({P[0],P[1],P[2]});
            };
            // 화소마다 엇갈리는 색 잡음은 이웃과 합치면 사라진다. 원화의 색은 가는 선이라도 남는다.
            const auto Steady = [&](int X, int Y) {
                int Sum[3]{}, Count = 0;
                for (int V = std::max(0,Y-1); V <= std::min(H-1,Y+1); ++V)
                    for (int U = std::max(0,X-1); U <= std::min(W-1,X+1); ++U, ++Count)
                        for (int C = 0; C < 3; ++C) Sum[C] += Window.constScanLine(V)[4*U+C];
                return double(std::max({Sum[0],Sum[1],Sum[2]})-std::min({Sum[0],Sum[1],Sum[2]}))/Count;
            };
            auto Out = Plane(Window.size());
            std::vector<QPoint> Queue;
            for (int Y = 0; Y < H; ++Y)
                for (int X = 0; X < W; ++X)
                    if (Chroma(X,Y) > 30 && (!Near.constScanLine(Y)[X] || !Dyed.constScanLine(Y)[X]) && Steady(X,Y) > 12) Queue.emplace_back(X,Y);
            for (const auto P : Queue) Out.scanLine(P.y())[P.x()] = 255;
            for (size_t I = 0; I < Queue.size(); ++I) {
                const auto P = Queue[I];
                for (int Y = std::max(0,P.y()-1); Y <= std::min(H-1,P.y()+1); ++Y)
                    for (int X = std::max(0,P.x()-1); X <= std::min(W-1,P.x()+1); ++X) {
                        if (Out.constScanLine(Y)[X] || Chroma(X,Y) <= 18 || Steady(X,Y) <= 8) continue;
                        Out.scanLine(Y)[X] = 255;
                        Queue.emplace_back(X,Y);
                    }
            }
            if (!Queue.empty()) Out = Expand(Out,1,1);
            for (int Y = 0; Y < H; ++Y)
                for (int X = 0; X < W; ++X) if (!Dyed.constScanLine(Y)[X]) Out.scanLine(Y)[X] = 255;
            return Out;
        }

        // 통째로 다시 그릴 자리에 있는 원화의 글자. 흰 종이의 검은 획이나 검은 바탕의 흰 획이 로고가 만들 수 있는 짙기를 훨씬 넘고
        // 가늘면 원화의 획이다. 굵은 덩어리는 그림의 명암이므로 구멍에 남긴다. 이 표식은 견본과 다른 판이라 잿빛 바탕에서는
        // 로고의 획과 원화의 획을 가릴 수 없다.
        // inside_ 는 구멍 안에 홀로 있는 글자이고, joined_ 는 구멍 가장자리에서 바깥의 원화와 이어지는 획이다.
        struct Art { QImage inside_, joined_; };
        Art Written(const QImage& Gray, const QImage& Pattern, QPoint At, const QRect& Area, std::stop_token Stop)
        {
            constexpr int Side = 12, Reach = 8, Half = 5;
            constexpr double Beyond = 30, Black = 90, White = 150;
            const int W = Area.width(), H = Area.height();
            auto Out = Plane(Area.size());
            // 획마다 짙기가 달라 어긋난 자리에서도 넘지 않도록 표식 전체에서 가장 짙은 값과 가장 밝은 값을 쓴다.
            const auto Reachable = [&](double Paper, bool Dark) {
                double Value = Paper;
                for (int Y = 0; Y < Pattern.height(); Y += 2) {
                    const auto* P = Pattern.constScanLine(Y);
                    for (int X = 0; X < Pattern.width(); X += 2) {
                        const double A = P[4*X+3]/255., V = Paper*(1-A)+A*(.299*P[4*X]+.587*P[4*X+1]+.114*P[4*X+2]);
                        Value = Dark ? std::min(Value,V) : std::max(Value,V);
                    }
                }
                return Value;
            };
            std::map<int,double> Limits;
            for (int V = 0; V < H; V += Side)
                for (int U = 0; U < W; U += Side) {
                    if (Stop.stop_requested()) return {Plane(Area.size()),Plane(Area.size())};
                    const QRect Cell = QRect(U,V,Side,Side).intersected(Out.rect());
                    const auto Around = Cell.translated(At).adjusted(-Reach,-Reach,Reach,Reach).intersected(Gray.rect());
                    std::array<int,256> Counts{};
                    for (int Y = Around.top(); Y <= Around.bottom(); ++Y)
                        for (int X = Around.left(); X <= Around.right(); ++X) ++Counts[Gray.constScanLine(Y)[X]];
                    const int Total = Around.width()*Around.height();
                    const auto Rank = [&](double Share) {
                        int Level = 0;
                        for (int Sum = Counts[0]; Sum < Share*Total && Level < 255; Sum += Counts[++Level]) {}
                        return Level;
                    };
                    const bool Dark = Rank(.5) >= 128;
                    const int Paper = Rank(Dark ? .8 : .2);
                    if (Dark ? Paper < 215 : Paper > 60) continue;
                    const auto [Limit,New] = Limits.try_emplace(Paper*2+Dark,0.);
                    if (New) Limit->second = Dark ? std::min(Black,Reachable(Paper,true)-Beyond) : std::max(White,Reachable(Paper,false)+Beyond);
                    for (int Y = Cell.top(); Y <= Cell.bottom(); ++Y)
                        for (int X = Cell.left(); X <= Cell.right(); ++X) {
                            const auto P = At+QPoint(X,Y);
                            if (!Gray.rect().contains(P)) continue;
                            const double Value = Gray.constScanLine(P.y())[P.x()];
                            if (Dark ? Value < Limit->second : Value > Limit->second) Out.scanLine(Y)[X] = 255;
                        }
                }
            // 열어서 남는 굵은 덩어리와 그 둘레는 뺀다.
            auto Clear = Out.copy();
            Clear.invertPixels();
            auto Thick = Expand(Clear,Half,Half);
            Thick.invertPixels();
            Thick = Expand(Thick,Half+1,Half+1);
            for (int Y = 0; Y < H; ++Y)
                for (int X = 0; X < W; ++X) if (Thick.constScanLine(Y)[X]) Out.scanLine(Y)[X] = 0;
            // 로고의 획이 자른 선과 그림은 조각만 남아 점선이 되므로 모형이 잇게 둔다. 지켜야 하는 것은 로고 위로도 끊기지 않고 온전히
            // 남은 글자와, 끊기지 않고 구멍을 가로지르는 선이다.
            if (Pattern.size() != Area.size()) return {Plane(Area.size()),Plane(Area.size())};
            // 흰 종이(Dark)나 검은 바탕에 견본만 찍었을 때의 밝기
            const auto Printed = [&](int X, int Y, bool Dark) {
                const auto* P = Pattern.constScanLine(Y)+4*X;
                const double A = P[3]/255.;
                return (Dark ? 255*(1-A) : 0)+A*(.299*P[0]+.587*P[1]+.114*P[2]);
            };
            struct Letter { std::vector<QPoint> parts_; QRect box_, ends_; double same_ = 0; }; // ends_ 는 구멍 가장자리에 닿은 화소를 모두 품는 네모
            std::vector<Letter> Letters;
            Art Found{Plane(Area.size()),Plane(Area.size())};
            const auto Inner = Out.rect().adjusted(2,2,-2,-2);
            const auto Taken = Expand(Out,1,1);
            auto Left = Out.copy();
            int Logo = 0;
            for (int V = 0; V < H; ++V)
                for (int U = 0; U < W; ++U) {
                    if (!Left.constScanLine(V)[U]) continue;
                    if (Stop.stop_requested()) return Found;
                    Letter Next{{{U,V}},QRect(U,V,1,1),{}};
                    Left.scanLine(V)[U] = 0;
                    for (size_t I = 0; I < Next.parts_.size(); ++I) {
                        const auto P = Next.parts_[I];
                        Next.box_ |= QRect(P,QSize(1,1));
                        if (!Inner.contains(P)) Next.ends_ |= QRect(P,QSize(1,1));
                        for (int Y = std::max(0,P.y()-1); Y <= std::min(H-1,P.y()+1); ++Y)
                            for (int X = std::max(0,P.x()-1); X <= std::min(W-1,P.x()+1); ++X)
                                if (Left.constScanLine(Y)[X]) { Left.scanLine(Y)[X] = 0; Next.parts_.emplace_back(X,Y); }
                    }
                    const int Size = std::max(Next.box_.width(),Next.box_.height()), Count = int(Next.parts_.size());
                    if (Size < 8 || Count < std::max(12,Size)) continue;
                    const bool Dark = Gray.constScanLine(At.y()+V)[At.x()+U] < 128;
                    const auto Near = Next.box_.adjusted(-3,-3,3,3).intersected(Out.rect());
                    auto Own = Plane(Near.size());
                    for (const auto P : Next.parts_) Own.scanLine(P.y()-Near.y())[P.x()-Near.x()] = 255;
                    const auto Ring = Expand(Own,3,3);
                    // 견본과 장의 밝기를 획 위[0]와 그 둘레[1]에서 따로 더한다.
                    std::array<double,2> Print{}, Shown{};
                    std::array<int,2> Used{};
                    int Edge = 0, Cut = 0;
                    for (int Y = Near.top(); Y <= Near.bottom(); ++Y)
                        for (int X = Near.left(); X <= Near.right(); ++X) {
                            const auto P = At+QPoint(X,Y);
                            if (!Gray.rect().contains(P)) continue;
                            const double Value = Gray.constScanLine(P.y())[P.x()], Alone = Printed(X,Y,Dark);
                            const int To = Own.constScanLine(Y-Near.y())[X-Near.x()] ? 0 : 1;
                            Print[To] += Alone;
                            Shown[To] += Value;
                            ++Used[To];
                            if (Taken.constScanLine(Y)[X] || !Ring.constScanLine(Y-Near.y())[X-Near.x()]) continue;
                            // 획 바로 바깥이 종이에 로고만 찍은 것보다 획 쪽으로 치우쳤으면, 획은 거기서 끝난 것이 아니라 로고에 덮여 옅어졌다.
                            ++Edge;
                            Cut += Dark ? Value < Alone-45 : Value > Alone+45;
                        }
                    if (!Used[0] || !Used[1] || Cut*8 > Edge) continue;
                    // 견본에도 그 자리에 같은 모양의 무늬가 있으면 진하게 찍힌 로고의 일부다. 원화의 획은 견본과 상관이 없어 0에 가깝다.
                    Next.same_ = (Print[0]/Used[0]-Print[1]/Used[1])/(Shown[0]/Used[0]-Shown[1]/Used[1]);
                    if (Next.same_ >= .1) { ++Logo; continue; }
                    if (Size <= 64) Letters.push_back(std::move(Next));
                    else if (std::max(Next.ends_.width(),Next.ends_.height()) > 32)
                        for (const auto P : Next.parts_) Found.joined_.scanLine(P.y())[P.x()] = 255;
                }
            // 로고의 획이 절반을 넘는 장에서는 로고의 작은 조각도 섞여 있으므로 더 엄하게 가른다.
            if (Logo > int(Letters.size())) std::erase_if(Letters,[](const Letter& L) { return L.same_ >= .05; });
            for (const auto& Own : Letters) {
                const int Size = std::max(Own.box_.width(),Own.box_.height());
                // 홀로 있는 획은 글자인지 그림인지 알 수 없다. 대사와 쪽 번호는 비슷한 크기의 이웃이 곁에 있다.
                // 마침표처럼 작은 획은 곁에 있는 글자의 크기만큼 떨어져 있다. 그 글자는 구멍의 가장자리에서 잘려 작게 재지기도 한다.
                if (std::none_of(Letters.cbegin(),Letters.cend(),[&](const Letter& Other) {
                        const int There = std::max(Other.box_.width(),Other.box_.height()), Reach = std::max(Size,There)*3/2;
                        return &Other != &Own && There*5 >= Size*2 && There*2 <= Size*5
                            && Own.box_.adjusted(-Reach,-Reach,Reach,Reach).intersects(Other.box_);
                    })) continue;
                auto& To = Own.ends_.isNull() ? Found.inside_ : Found.joined_;
                for (const auto P : Own.parts_) To.scanLine(P.y())[P.x()] = 255;
            }
            return {Expand(Found.inside_,1,1),Expand(Found.joined_,1,1)};
        }

        // 구멍에 닿은 글자를 지킨다. 구멍을 통째로 남기면 로고가 다 남으므로, 글자 곁(Near)에서 로고의 잉크가 없는 화소만 구멍에서 뺀다.
        // 그런 화소는 원화 그대로이다. 잉크에 가린 획은 어차피 보이지 않으니 둘레에 남은 글자를 보고 잇게 둔다.
        // Corner 는 구멍의 왼쪽 위에서 본 견본의 자리.
        void SpareText(QImage& Holes, const QImage& Contacts, const QImage& Pattern, QPoint Corner, int Near, std::stop_token Stop)
        {
            // 견본의 빈 곳에도 불투명도 5% 안팎의 잡티가 있다. 압축이 번진 자국은 잉크에서 두 화소까지 본다.
            constexpr int Faint = 20, Stain = 2;
            if (auto Whole = Holes.copy(); ProtectText(Whole,Contacts,Stop).isNull()) return;
            auto Ink = Plane(Holes.size());
            for (int Y = 0; Y < Pattern.height(); ++Y) {
                const auto* Row = Pattern.constScanLine(Y);
                for (int X = 0; X < Pattern.width(); ++X)
                    if (const auto At = QPoint(X,Y)+Corner; Row[4*X+3] > Faint && Ink.rect().contains(At)) Ink.scanLine(At.y())[At.x()] = 255;
            }
            Ink = Expand(Ink,Stain,Stain);
            const auto Close = Expand(Contacts,Near,Near);
            for (int Y = 0; Y < Holes.height(); ++Y)
                for (int X = 0; X < Holes.width(); ++X)
                    if (Close.constScanLine(Y)[X] && !Ink.constScanLine(Y)[X]) Holes.scanLine(Y)[X] = 0;
        }

        // 사이트 로고로 알아본 표식만 글자 곁까지 지운다. 되풀이되는 자리에서 배웠을 뿐 무엇인지 모르는 표식은 잡지가 쪽마다 싣는 작품 제목일 수 있다.
        // 그런 표식의 짙은 획에 글자가 걸리면 통째로 남긴다. 남긴 자리를 돌려준다.
        QImage Sheltered(const Mark& M, QImage& Holes, const QImage& Contacts, const QImage& Pattern, QPoint Corner, int Near, std::stop_token Stop)
        {
            if (!M.id_.startsWith(QLatin1String("logo:"))) return ProtectText(Holes,Contacts,Stop);
            SpareText(Holes,Contacts,Pattern,Corner,Near,Stop);
            return {};
        }

        // 표식 바깥이 흑백인가. 색 잡음이 심한 JPEG 은 화소마다 채도가 있어도 이웃과 합치면 잿빛이다. 고르게 물든 종이는 그대로 색이 남는다.
        bool Colorless(const QImage& RGB, const QImage& Hole)
        {
            constexpr int Side = 8;
            qint64 Chroma = 0;
            int Outside = 0, Used = 0;
            double Steady = 0;
            for (int V = 0; V < RGB.height(); V += Side)
                for (int U = 0; U < RGB.width(); U += Side) {
                    int Red = 0, Blue = 0, Count = 0;
                    for (int Y = V; Y < std::min(V+Side,RGB.height()); ++Y)
                        for (int X = U; X < std::min(U+Side,RGB.width()); ++X) {
                            if (Hole.constScanLine(Y)[X]) continue;
                            const auto* P = RGB.constScanLine(Y)+4*X;
                            Chroma += std::max({P[0],P[1],P[2]})-std::min({P[0],P[1],P[2]});
                            Red += P[0]-P[1];
                            Blue += P[2]-P[1];
                            ++Count;
                        }
                    Outside += Count;
                    if (Count < Side*Side/3) continue;
                    Steady += std::max(std::abs(Red),std::abs(Blue));
                    Used += Count;
                }
            if (Outside <= 50) return false;
            return Chroma < 3*qint64(Outside) || (Used >= 300 && Chroma < 6*qint64(Outside) && Steady < 3.2*Used);
        }

        // 둘레가 모두 고른 종이인 구멍은 그 종이색으로 메운다. 흰 여백에서도 모형은 연필 자국 같은 결을 그려 넣는다. Whole 은 획이 아니라 판을 통째로 뺀 구멍이다.
        void Blank(const Match& F, QRect Area, QImage& Missing, const QImage& Page, MarkRepair& Result, bool Whole, std::stop_token Stop)
        {
            constexpr int Margin = 20;
            const auto Wide = Area.adjusted(-Margin,-Margin,Margin,Margin).intersected(Page.rect());
            auto Canvas = (Result.image_.isNull() ? Page : Result.image_).copy(Wide).convertToFormat(QImage::Format_RGBA8888);
            if (Canvas.isNull()) throw std::bad_alloc();
            const auto Step = Area.topLeft()-Wide.topLeft(), Drawn = F.area_.topLeft()-Wide.topLeft();
            Layer Ink{Wide.size(),std::vector<std::array<float,4>>(size_t(Wide.width())*Wide.height())};
            for (int Y = 0; Y < F.pattern_.height(); ++Y) {
                const auto* P = F.pattern_.constScanLine(Y);
                for (int X = 0; X < F.pattern_.width(); ++X, P += 4) {
                    const auto At = QPoint(X,Y)+Drawn;
                    const float A = P[3]/255.f;
                    if (Canvas.rect().contains(At)) Ink.data_[size_t(At.y())*Wide.width()+At.x()] = {A,A*P[0],A*P[1],A*P[2]};
                }
            }
            auto Holes = Plane(Wide.size()), Strokes = Plane(Wide.size()), Lines = Plane(Wide.size());
            for (int Y = 0; Y < Missing.height(); ++Y)
                for (int X = 0; X < Missing.width(); ++X)
                    if (const auto At = QPoint(X,Y)+Step; Missing.constScanLine(Y)[X] && Holes.rect().contains(At)) Holes.scanLine(At.y())[At.x()] = 255;
            // 판을 통째로 뺐어도 획 사이로는 원화가 보인다. 바닥선이 판을 따라 길게 지나면 판의 둘레에는 드러나지 않으므로 여기서 찾는다.
            std::array<int,256> Counts{};
            int Total = 0;
            for (int Y = 0; Y < Wide.height(); ++Y) {
                const auto* P = Canvas.constScanLine(Y);
                for (int X = 0; X < Wide.width(); ++X, P += 4) {
                    if (Ink.data_[size_t(Y)*Wide.width()+X][0] > .1f) Strokes.scanLine(Y)[X] = 255;
                    else if (!Holes.constScanLine(Y)[X]) { ++Counts[qGray(P[0],P[1],P[2])]; ++Total; }
                }
            }
            int Paper = 0;
            for (int Sum = Counts[0]; Sum*2 < Total && Paper < 255; Sum += Counts[Paper]) ++Paper;
            Strokes = Expand(Strokes,2,2);
            auto Art = Plane(Wide.size());
            for (int Y = 0; Y < Wide.height(); ++Y) {
                const auto* P = Canvas.constScanLine(Y);
                for (int X = 0; X < Wide.width(); ++X, P += 4)
                    if (!Strokes.constScanLine(Y)[X] && std::abs(qGray(P[0],P[1],P[2])-Paper) > 60) Art.scanLine(Y)[X] = 255;
            }
            // 원판 밑을 지나는 선은 획 사이로 드러나지 않는다. 종이에 찍은 견본보다 뚜렷이 어두운 화소도 원화다.
            // 한 화소 어긋난 획의 가장자리를 원화로 세지 않게 둘레에서 가장 어두운 값과 견준다. 그런 화소가 많으면 선이 아니라 더 진한 판이다.
            auto Dark = Plane(Wide.size());
            int Body = 0, Deep = 0;
            for (int Y = 0; Y < Wide.height(); ++Y) {
                const auto* P = Canvas.constScanLine(Y);
                for (int X = 0; X < Wide.width(); ++X, P += 4) {
                    if (!Strokes.constScanLine(Y)[X]) continue;
                    float Least = 255;
                    for (int V = std::max(0,Y-2); V <= std::min(Wide.height()-1,Y+2); ++V)
                        for (int U = std::max(0,X-2); U <= std::min(Wide.width()-1,X+2); ++U) {
                            const auto& [A,R,G,B] = Ink.data_[size_t(V)*Wide.width()+U];
                            Least = std::min(Least,(R*11+G*16+B*5)/32+(1-A)*Paper);
                        }
                    ++Body;
                    if (qGray(P[0],P[1],P[2]) < Least-60) { Dark.scanLine(Y)[X] = 255; ++Deep; }
                }
            }
            // 글자에 가려 띄엄띄엄 보이는 선도 한 줄이다. 같은 높이의 얇은 조각은 처음부터 끝까지 이어진 것으로 본다.
            constexpr int Thick = 4;
            for (int Y = Step.y(); Y < Step.y()+Area.height() && Whole; ++Y) {
                int First = -1, Last = -1;
                for (int X = 0; X < Wide.width(); ++X) {
                    int Top = Y, Bottom = Y;
                    if (!Art.constScanLine(Y)[X]) continue;
                    while (Top > 0 && Y-Top <= Thick && Art.constScanLine(Top-1)[X]) --Top;
                    while (Bottom+1 < Wide.height() && Bottom-Y <= Thick && Art.constScanLine(Bottom+1)[X]) ++Bottom;
                    if (Bottom-Top >= Thick) continue;
                    if (First < 0) First = X;
                    Last = X;
                }
                for (int X = First; X >= 0 && X <= Last; ++X) if (Holes.constScanLine(Y)[X]) Lines.scanLine(Y)[X] = 255;
            }
            for (int Y = 0; Y < Wide.height(); ++Y)
                for (int X = 0; X < Wide.width(); ++X) if (Lines.constScanLine(Y)[X]) Art.scanLine(Y)[X] = 255;
            // 획의 가장자리에서 한두 화소가 튄 것은 선이 아니다. 뭉친 것만 더하고, 위에서처럼 옆으로 잇지 않는다.
            for (int Y = 0; Y < Wide.height() && Deep*4 < Body; ++Y)
                for (int X = 0; X < Wide.width(); ++X) {
                    if (!Dark.constScanLine(Y)[X]) continue;
                    int Near = 0;
                    for (int V = std::max(0,Y-3); V <= std::min(Wide.height()-1,Y+3); ++V)
                        for (int U = std::max(0,X-3); U <= std::min(Wide.width()-1,X+3); ++U) Near += Dark.constScanLine(V)[U] != 0;
                    if (Near >= 12) Art.scanLine(Y)[X] = 255;
                }
            if (!FillFlat(Canvas,Ink,Art,Holes,Stop) || Stop.stop_requested()) return;
            // 넓은 판에 그림이 걸쳐 있으면 가운데만 메우지 않는다. 그 그림이 판 밑에서 끊긴다.
            // 가로로 긴 판은 세로로 자른 토막마다 따로 본다. 한쪽 끝에 그림이 걸쳐도 빈 종이 위의 글자는 메운다.
            const bool Long = Area.width() >= 3*Area.height();
            std::vector<uchar> Shut(size_t(Holes.width()));
            for (int Y = 0; Y < Holes.height() && Whole; ++Y)
                for (int X = 0; X < Holes.width(); ++X) if (Holes.constScanLine(Y)[X]) Shut[Long ? X : 0] = 1;
            if (Result.image_.isNull()) Result.image_ = Page.copy();
            if (Result.image_.isNull()) throw std::bad_alloc();
            for (int Y = 0; Y < Missing.height(); ++Y)
                for (int X = 0; X < Missing.width(); ++X) {
                    const auto At = QPoint(X,Y)+Step;
                    if (!Missing.constScanLine(Y)[X] || !Holes.rect().contains(At) || Holes.constScanLine(At.y())[At.x()] || Shut[Long ? At.x() : 0]) continue;
                    const auto* P = Canvas.constScanLine(At.y())+4*At.x();
                    const auto Pos = Area.topLeft()+QPoint(X,Y);
                    auto Color = Result.image_.pixelColor(Pos);
                    Color.setRed(P[0]);
                    Color.setGreen(P[1]);
                    Color.setBlue(P[2]);
                    Result.image_.setPixelColor(Pos,Color);
                    Missing.scanLine(Y)[X] = 0;
                }
        }

        // First 는 배운 견본을 그대로 뺐을 때의 어긋남. 다시 맞춘 것이 그보다 뚜렷이 나쁘면 아무것도 고치지 않고 false 를 돌려준다.
        bool Restore(const Match& Seen, const Mark& M, const QImage& Page, MarkRepair& Result, std::stop_token Stop, std::optional<double> First = {})
        {
            auto F = Seen;
            auto& Item = Result.items_[F.index_];
            // 배우는 동안에는 배운 견본 그대로 풀어 본다. 견본의 흠이 거기서 드러나야 고칠 수 있다.
            const bool Fresh = M.source_ && !F.strong_ && !M.solid_;
            // 학습 때 정해진 한 가지 역함수를 실루엣 전체에 쓴다. 화소마다 후보를
            // 바꾸면 원래 한 색이던 원판이 조각조각 남는다.
            const double K = Fresh && !M.exact_ ? Realign(F,M,Page,Stop) : M.strength_;
            if (Stop.stop_requested()) return true;
            const auto RGB = Page.copy(F.area_).convertToFormat(QImage::Format_RGBA8888);
            if (RGB.isNull()) throw std::bad_alloc();
            const auto Level = M.pattern_.text(QStringLiteral("paper")).toUInt();
            const int Near = qRound(.04*Page.width()); // 글자 하나의 크기쯤
            if (F.strong_ || M.solid_) {
                // 두어 장뿐인 진한 판에 옅은 판의 역함수를 쓰면 윤곽이 두 겹으로 남는다.
                auto Area = F.area_;
                auto Missing = F.hole_;
                QRect Window;
                const auto Gray = RepairWindow(Page,F.area_,RGB,Window);
                const bool Strokes = M.solid_ && Sparse(F.hole_);
                if (!F.strong_ && !Strokes) Halo(Gray,Window,F.pattern_,Level ? QRgb(Level) : qRgb(255,255,255),Area,Missing,Stop);
                if (Stop.stop_requested()) return true;
                QImage Letters;
                bool Kept = false, Drawn = false;
                if (M.source_ && F.strong_) {
                    const auto Found = Written(Gray,F.pattern_,Area.topLeft()-Window.topLeft(),Area,Stop);
                    Letters = Found.inside_;
                    // 바깥과 이어지는 획은 구멍에서 빼서 모형이 그 선을 따라 잇게 한다. 안에 홀로 있는 글자를 그렇게 보여 주면
                    // 모형이 그 획을 씨앗 삼아 벽돌 같은 무늬를 지어내므로, 가려서 보여 주고 결과에서만 남긴다.
                    for (int Y = 0; Y < Missing.height(); ++Y)
                        for (int X = 0; X < Missing.width(); ++X) {
                            auto& Open = Missing.scanLine(Y)[X];
                            if (!Open) continue;
                            if (Found.joined_.constScanLine(Y)[X]) { Open = 0; Drawn = true; }
                            else Kept |= Letters.constScanLine(Y)[X] != 0;
                        }
                }
                // 획만 메울 때는 밑의 글자가 거의 그대로 남으므로 보호하느라 표식을 남기지 않는다. 글자의 획을 이미 뺐을 때도 같다.
                const auto Contacts = Strokes || Kept || Drawn ? QImage() : TextContacts(Gray,Page.width(),Area.topLeft()-Window.topLeft(),Missing,Stop);
                if (Strokes) Unstain(F,Page,Result,Stop);
                const auto Keep = Sheltered(M,Missing,Contacts,F.pattern_,F.area_.topLeft()-Area.topLeft(),Near,Stop);
                if (!Kept && !Drawn && Keep.isNull()) Blank(F,Area,Missing,Page,Result,!Strokes,Stop);
                Item.area_ = Area;
                Item.state_ = Keep.isNull() ? State::Covered : State::Text;
                for (int Y = 0; Y < Missing.height(); ++Y) {
                    const auto* Row = Missing.constScanLine(Y);
                    if (std::any_of(Row,Row+Missing.width(),[](uchar V) { return V != 0; })) {
                        Result.holes_.append({Area,Missing,Kept ? Letters : QImage()});
                        break;
                    }
                }
                return true;
            }
            double Noise = 0;
            const auto Background = Median(RGB,F.hole_,&Noise);
            const auto PlaneFit = Noise > 4 ? PaperPlane(RGB,F.hole_) : std::optional<Surface>{};
            const int Base[] = {qRed(Background), qGreen(Background), qBlue(Background)};
            auto Changed = RGB.copy();
            if (Changed.isNull()) throw std::bad_alloc();
            auto Missing = Plane(RGB.size());
            const int W = RGB.width(), H = RGB.height();
            Projection All;
            int Count = 0, Lost = 0, Flat = 0;
            for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return true;
                const auto* Row = RGB.constScanLine(Y);
                const auto* Pattern = F.pattern_.constScanLine(Y);
                auto* Out = Changed.scanLine(Y);
                auto* Holes = Missing.scanLine(Y);
                for (int X = 0; X < W; ++X) {
                    if (!F.mask_.constScanLine(Y)[X]) continue;
                    const auto* P = Pattern+4*X;
                    const double A = P[3]*K/255;
                    ++Count;
                    // 짙기를 크게 낮춰 맞추면 밑을 모르는 화소도 HoleAlpha 아래로 내려온다. 끝까지 불투명한 견본은 그래도 구멍이다.
                    const bool Failed = A > HoleAlpha || (K < 1 && P[3] == 255);
                    // 짙기를 올려 맞추면 불투명도가 끝에 닿는다. 잉크도 같은 비율에서 멈추지 않으면 획이 희게 뒤집힌다.
                    const double Part = Fresh ? std::min(A,.86) : A;
                    int Error = 0;
                    for (int C = 0; C < 3; ++C) {
                        const int I = 4*X+C;
                        const double V = (Row[I]-Part*P[C])/std::max(.14,1-A);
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
            if (!Count) return true;
            if (Lost) Lost -= FillSiteNumbers(F,M,RGB,Changed,Missing);
            const bool Opaque = M.kind_ == Mark::Kind::Opaque || Lost*4 > Count*3;
            QRect HoleArea = F.area_;
            QImage Contacts;
            bool Border = false;
            if (Lost) {
                Missing = GrowHoles(Missing,F.hole_);
                QRect Window;
                const auto Gray = RepairWindow(Page,F.area_,Changed,Window);
                Border = Halo(Gray,Window,F.pattern_,Level ? QRgb(Level) : qRgb(255,255,255),HoleArea,Missing,Stop);
                if (Stop.stop_requested()) return true;
                Contacts = TextContacts(Gray,Page.width(),HoleArea.topLeft()-Window.topLeft(),Missing,Stop);
            }
            const auto Shift = F.area_.topLeft()-HoleArea.topLeft();
            const auto Keep = Sheltered(M,Missing,Contacts,F.pattern_,Shift,Near,Stop);
            const bool Text = !Keep.isNull();
            // 얕은 구멍은 채우더라도, 글자 무리가 걸린 곳을 한 색으로 덮지는 않는다.
            // 테두리가 발견되면 원래 상자 안에서 잰 바탕색도 그 테두리에 오염될 수 있다.
            const bool Paper = !Border && Contacts.isNull() && (Lost || M.samples_ < 4) && (Noise <= (Opaque ? 8 : 5) || PlaneFit) &&
                (Opaque || Flat*100 >= Count*98);
            if (!Paper && !Fresh) Clean(Changed,F.pattern_,F.mask_,K,Level ? QRgb(Level) : Background,Stop);
            // 흑백 원화에 첫 장의 색 글자가 비치지 않도록 표식 바깥의 채도로만 판단한다.
            const bool Plain = Colorless(RGB,F.hole_);
            const double Residual = All.Ratio();
            // 장에 맞추고도 견본만큼의 획이 도로 남으면 그림은 닮았어도 다른 판이다. 뺄수록 없던 획이 생기므로 진한 판처럼 통째로 다시 그린다.
            const auto Redraw = [&] {
                auto Whole = Seen;
                Whole.strong_ = true;
                Whole.hole_ = ReadBody(M).scaled(Whole.area_.size(),Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
                return Restore(Whole,M,Page,Result,Stop);
            };
            // 그림이 촘촘한 장에서는 짙기를 다시 재다가 크게 틀리기도 한다. 짙기는 많이 바뀌었는데 획은 더 남았으면 틀린 것이다.
            // 다시 맞춰서 남은 획이 뚜렷이 줄지 않으면 배운 그대로가 낫다. 결이 촘촘한 장에서는 맞추는 자리가 원화에 끌려간다.
            if (First && std::abs(Residual) > .8* *First) return false;
            QImage Kept;
            bool Holes = false;
            for (int Y = 0; !Paper && Lost && !Holes && Y < Missing.height(); ++Y) {
                const auto* Row = Missing.constScanLine(Y);
                Holes = std::any_of(Row,Row+Missing.width(),[](uchar V) { return V != 0; });
            }
            if (Fresh) {
                // 표식의 테두리 밖 둘레까지 한 창에서 본다. 다른 표식을 먼저 지웠으면 그 결과 위에서 이어 한다.
                constexpr int Margin = 20;
                const auto Wide = F.area_.adjusted(-Margin,-Margin,Margin,Margin).intersected(Page.rect());
                const auto Old = (Result.image_.isNull() ? Page : Result.image_).copy(Wide).convertToFormat(QImage::Format_RGBA8888);
                auto Canvas = Old.copy();
                if (Canvas.isNull()) throw std::bad_alloc();
                const auto Step = F.area_.topLeft()-Wide.topLeft(), Turn = HoleArea.topLeft()-Wide.topLeft();
                const int Span = Wide.width();
                Layer Ink{Wide.size(),std::vector<std::array<float,4>>(size_t(Span)*Wide.height())};
                auto Skip = Plane(Wide.size()), Strokes = Plane(Wide.size());
                for (int V = 0; V < H; ++V)
                    for (int U = 0; U < W; ++U) {
                        if (!F.mask_.constScanLine(V)[U]) continue;
                        const auto *P = F.pattern_.constScanLine(V)+4*U, *After = Changed.constScanLine(V)+4*U;
                        std::copy_n(After,3,Canvas.scanLine(V+Step.y())+4*(U+Step.x()));
                        const float A = float(std::min(P[3]*K/255,.86));
                        Ink.data_[size_t(V+Step.y())*Span+U+Step.x()] = {A,A*P[0],A*P[1],A*P[2]};
                        if (A > .02f) Strokes.scanLine(V+Step.y())[U+Step.x()] = 255;
                    }
                for (int V = 0; V < Missing.height(); ++V)
                    for (int U = 0; U < Missing.width(); ++U)
                        if (Missing.constScanLine(V)[U] && Skip.rect().contains(QPoint(U,V)+Turn)) Skip.scanLine(V+Turn.y())[U+Turn.x()] = 255;
                // 번호 자리는 밑을 몰라 구멍으로 두지만, 번호도 둘레의 글자와 같은 잉크로 찍힌다. 우선 그 짙기로 풀어 둔다.
                const bool Buried = Solid(Ink);
                const auto Drawn = Buried ? Plane(Old.size()) : Inked(Old,Ink,Stop);
                std::vector<std::pair<QPoint,std::array<float,4>>> Guessed;
                for (int V = 0; V < Drawn.height(); ++V)
                    for (int U = 0; U < Span; ++U) {
                        if (!Skip.constScanLine(V)[U]) continue;
                        std::array<float,4> Sum{};
                        int Count = 0;
                        for (int Y = std::max(0,V-6); Y <= std::min(Drawn.height()-1,V+6); ++Y)
                            for (int X = std::max(0,U-6); X <= std::min(Span-1,U+6); ++X) {
                                const auto& Cell = Ink.data_[size_t(Y)*Span+X];
                                if (Cell[0] <= .05f || Cell[0] >= .8f) continue;
                                for (int C = 0; C < 4; ++C) Sum[C] += Cell[C];
                                ++Count;
                            }
                        for (auto& Value : Sum) Value /= std::max(1,Count);
                        const auto* From = Old.constScanLine(V)+4*U;
                        for (int C = 0; C < 3; ++C) Canvas.scanLine(V)[4*U+C] = Byte((From[C]-Sum[C+1])/(1-Sum[0]));
                        Guessed.push_back({{U,V},Sum});
                    }
                // 결이 있는 바탕은 고른 바탕으로 칠하지 않는다. 배운 견본은 화소까지 맞으므로 그런 곳에서는 되살린 값을 그대로 둔다.
                constexpr int Beside = 80;
                const auto Broad = Wide.adjusted(-Beside,-Beside,Beside,Beside).intersected(Page.rect());
                const auto Weave = Buried ? Plane(Old.size()) : Woven((Result.image_.isNull() ? Page : Result.image_).copy(Broad).convertToFormat(QImage::Format_RGBA8888),
                    Wide.topLeft()-Broad.topLeft(),Canvas,Ink,Skip,M.exact_,Stop);
                // 표식만으로는 나올 수 없게 어두운 화소는 원화의 획이다. 구멍에서 빼서 푼 값을 남긴다.
                for (const auto& [At,Cell] : Guessed) {
                    if (!Drawn.constScanLine(At.y())[At.x()]) continue;
                    Ink.data_[size_t(At.y())*Span+At.x()] = Cell;
                    Skip.scanLine(At.y())[At.x()] = 0;
                    if (const auto In = At-Turn; Missing.rect().contains(In)) Missing.scanLine(In.y())[In.x()] = 0;
                }
                const auto Lines = Threads(Canvas,Ink,Skip,Stop,!M.exact_);
                // 이 책에서 배운 견본은 다시 맞추더라도 획 밑을 되살릴 수 있다. 획을 통째로 구멍으로 넘기면 밑의 대사와 쪽수가 사라진다.
                // 짙은 글자는 배운 견본이 조금만 틀려도 결 위에 흰 획이 남는다. 그런 자리의 획은 배운 뒤에도 다시 그린다.
                if (!First && Bold(M.pattern_)) {
                    // 불투명한 글자 로고처럼 획만 골라 다시 그린다. 자리는 이 장에 맞춘 것을 쓰고, 고른 종이 위의 획은 종이색으로 덮는다.
                    // 획 아래로 지나는 원화의 선은 위에서 먼저 찾아 두었다. 획을 구멍으로 넘긴 뒤에는 선의 끊긴 자리가 넓어 이어진 줄 모른다.
                    auto Letters = Plane(Wide.size());
                    for (int V = 0; V < H; ++V)
                        for (int U = 0; U < W; ++U) if (F.pattern_.constScanLine(V)[4*U+3] > 30) Letters.scanLine(V+Step.y())[U+Step.x()] = 255;
                    Letters = Expand(Letters,1,1);
                    for (int V = 0; M.exact_ && V < Letters.height(); ++V)
                        for (int U = 0; U < Span; ++U)
                            if (Weave.constScanLine(V)[U] != 255) Letters.scanLine(V)[U] = 0;
                    for (int V = 0; V < Missing.height(); ++V)
                        for (int U = 0; U < Missing.width(); ++U)
                            if (const auto At = QPoint(U,V)+Turn; Letters.rect().contains(At) && Letters.constScanLine(At.y())[At.x()])
                                Missing.scanLine(V)[U] = Skip.scanLine(At.y())[At.x()] = 255;
                    Holes = true;
                }
                const auto Raw = Canvas.copy();
                const auto Return = [&](bool Texture) {
                    for (int V = 0; V < Weave.height(); ++V)
                        for (int U = 0; U < Span; ++U)
                            if (((Texture && Weave.constScanLine(V)[U]) || Drawn.constScanLine(V)[U]) && !Skip.constScanLine(V)[U]) std::copy_n(Raw.constScanLine(V)+4*U,4,Canvas.scanLine(V)+4*U);
                };
                Flatten(Canvas,Ink,Skip,Stop,!M.exact_);
                Return(true);
                // 고른 종이로 칠한 자리 가운데 원화의 선이 지나는 곳은 되돌린다.
                for (int V = 0; V < Lines.height(); ++V)
                    for (int U = 0; U < Span; ++U)
                        if (Lines.constScanLine(V)[U] && !Skip.constScanLine(V)[U]) std::copy_n(Raw.constScanLine(V)+4*U,4,Canvas.scanLine(V)+4*U);
                if (!M.exact_) Seam(Canvas,Ink,Skip,Stop);
                Grain(Canvas,Ink,Skip,Stop);
                Return(M.exact_);
                auto Art = Firm(Canvas,Ink,Skip,Stop);
                // 선 몇 줄이 지난다고 그림이 많은 장은 아니다. 선을 더하기 전에 본다.
                const bool Quiet = !M.exact_ && std::abs(Residual) > .6 && Plain && Uncrowded(Ink,Art);
                // 구멍 안에서는 건너편으로 이어지는 선만 원화로 친다.
                for (int V = 0; V < Lines.height(); ++V)
                    for (int U = 0; U < Span; ++U)
                        if (Lines.constScanLine(V)[U] || Skip.constScanLine(V)[U]) Art.scanLine(V)[U] = Lines.constScanLine(V)[U];
                // 로고 밑에 그림이 많으면 다시 그리는 동안 그 그림이 사라진다. 윤곽이 남더라도 원화가 있는 편이 낫다.
                // 견본보다 두 배 넘게 진한 판은 빼고 남은 획이 로고 그대로 읽히므로 처음부터 진한 판으로 본 장과 같게 다룬다.
                const auto Bare = [&] {
                    const auto Body = ReadBody(M).scaled(F.area_.size(),Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
                    auto Under = Plane(Old.size());
                    for (int V = 0; V < H; ++V) std::copy_n(Body.constScanLine(V),W,Under.scanLine(V+Step.y())+Step.x());
                    return !Occupied(Old,Ink,Under,Stop);
                };
                if ((Quiet || (!M.exact_ && std::abs(Residual) > 1.2)) && Bare()) return Redraw();
                if (Holes) {
                    // 되살리지 못한 번호나 짙은 획도 둘레가 고른 종이면 그 색이 맞다. 남은 구멍만 AI 에 맡긴다.
                    // 망점의 점들도 종이 위의 획처럼 보이지만 결이 분명한 곳은 고른 종이가 아니다.
                    for (int V = 0; V < Weave.height(); ++V)
                        for (int U = 0; U < Span; ++U) if (Skip.constScanLine(V)[U] && Weave.constScanLine(V)[U] == 255) Art.scanLine(V)[U] = 255;
                    FillFlat(Canvas,Ink,Art,Skip,Stop,Drawn);
                    // 짙은 획의 둘레에 번진 자국까지 다시 그리게 한 겹 넓힌다. 로고가 덮지 않은 화소는 넘지 않는다.
                    const auto Wider = Expand(Skip,2,2);
                    Holes = false;
                    for (int V = 0; V < Missing.height(); ++V) {
                        auto* Row = Missing.scanLine(V);
                        for (int U = 0; U < Missing.width(); ++U) {
                            const auto At = QPoint(U,V)+Turn;
                            if (!Skip.rect().contains(At)) { Holes |= Row[U] != 0; continue; }
                            const bool Left = Skip.constScanLine(At.y())[At.x()] ||
                                (Wider.constScanLine(At.y())[At.x()] && Ink.data_[size_t(At.y())*Span+At.x()][0] > .02f && !Art.constScanLine(At.y())[At.x()] &&
                                !Drawn.constScanLine(At.y())[At.x()]);
                            Row[U] = Left ? 255 : 0;
                            Holes |= Left;
                        }
                    }
                }
                if (Stop.stop_requested()) return true;
                // 되살린 값이 고르다고 자국이 없는 것은 아니다. 획의 윤곽이 아직 보이면 견본을 이 장에 다시 맞춰 보고,
                // 그래도 남는 획만 AI 에 맡긴다.
                auto Left = Visible(Canvas,Ink,Skip,Art,Stop);
                // 앞 화에서 배운 표식은 번호나 화소 자리가 달라 그대로 빼면 다른 획이 남는다. 제 화에서 배운 표식의 비율은 0.07 을 넘지 않았다.
                const auto Wrong = Misfit(Canvas,Ink,Skip,Stop);
                // 촘촘한 결 위에서는 원화의 경사가 우연히 견본과 겹쳐 비율이 커진다. 결이 거의 없을 때만 비율을 믿는다.
                const auto Fine = [&] {
                    int All = 0, Hidden = 0;
                    for (int V = 0; V < Weave.height(); ++V)
                        for (int U = 0; U < Span; ++U) if (Strokes.constScanLine(V)[U]) { ++All; Hidden += Weave.constScanLine(V)[U] != 0; }
                    return 2*Hidden > All;
                };
                // 획이 몇 군데 보이는 것만으로는 다시 맞추지 않는다. 그 획만 아래에서 다시 그린다.
                if (M.exact_ && (!Wrong.isNull() || (!Left.isNull() && std::abs(Residual) > .07) || (std::abs(Residual) > .12 && !Fine()))) {
                    auto Again = M;
                    Again.exact_ = false;
                    if (Restore(Seen,Again,Page,Result,Stop,std::abs(Residual))) return true;
                }
                if (!Left.isNull() || !Wrong.isNull()) {
                    if (Left.isNull()) Left = Plane(Wide.size());
                    auto More = Expand(Left,2,2);
                    auto Thin = Left.copy();
                    for (int V = 0; V < Thin.height(); ++V)
                        for (int U = 0; U < Span; ++U) if (Thin.constScanLine(V)[U] != 255) Thin.scanLine(V)[U] = 0;
                    Thin = Expand(Thin,2,2);
                    for (int V = 0; V < More.height(); ++V)
                        for (int U = 0; U < Span; ++U)
                            if ((Ink.data_[size_t(V)*Span+U][0] <= .02f && !Thin.constScanLine(V)[U]) || Skip.constScanLine(V)[U] || Art.constScanLine(V)[U]) More.scanLine(V)[U] = 0;
                    // 획이 다른 칸에는 거꾸로 찍힌 글자가 원화처럼 뚜렷하므로 원화로 본 화소도 함께 다시 그린다.
                    for (int V = 0; !Wrong.isNull() && V < More.height(); ++V)
                        for (int U = 0; U < Span; ++U) if (!Skip.constScanLine(V)[U]) More.scanLine(V)[U] |= Wrong.constScanLine(V)[U];
                    // 원화가 분명한 획과, 바깥으로 이어지는 결은 다시 그리지 않는다. AI 는 촘촘한 빗금과 망점을 되살리지 못한다.
                    for (int V = 0; V < More.height(); ++V)
                        for (int U = 0; U < Span; ++U) if (Drawn.constScanLine(V)[U] || Weave.constScanLine(V)[U]) More.scanLine(V)[U] = 0;
                    QRect Window;
                    const auto Gray = RepairWindow(Page,Wide,Canvas,Window);
                    const auto Letters = TextContacts(Gray,Page.width(),Wide.topLeft()-Window.topLeft(),More,Stop);
                    ProtectText(More,Letters,Stop);
                    for (int V = 0; V < H; ++V)
                        for (int U = 0; U < W; ++U) {
                            if (!More.constScanLine(V+Step.y())[U+Step.x()]) continue;
                            const auto At = QPoint(U,V)+Shift;
                            Missing.scanLine(At.y())[At.x()] = 255;
                            Holes = true;
                        }
                }
                // 구멍 안에 남긴 획을 그대로 보여 주면 모형이 그것을 씨앗 삼아 얼룩을 지어낸다. 가려서 보여 주고 결과에서만 남긴다.
                if (Holes) {
                    const auto Reach = Expand(Missing,2,2);
                    for (const auto& [At,Cell] : Guessed) {
                        const auto In = At-Turn;
                        if (!Drawn.constScanLine(At.y())[At.x()] || !Missing.rect().contains(In) || !Reach.constScanLine(In.y())[In.x()]) continue;
                        if (Kept.isNull()) Kept = Plane(Missing.size());
                        Missing.scanLine(In.y())[In.x()] = Kept.scanLine(In.y())[In.x()] = 255;
                    }
                }
                if (Stop.stop_requested()) return true;
                if (M.exact_) Seam(Canvas,Ink,Skip,Stop,true);
                const auto Tinted = Plain ? Colored(Canvas,Ink,Strokes) : QImage();
                // 어두운 한 색 위에서는 JPEG 의 색 잡음이 되살리면서 커져 로고 자리가 얼룩진다. 밝은 종이의 옅은 결과 달리 원화로 볼 것이 없다.
                const bool Night = Paper && qGray(Background) < 64;
                for (int V = 0; V < Wide.height(); ++V)
                    for (int U = 0; U < Span; ++U) {
                        const QPoint In = QPoint(U,V)-Step;
                        if (Text && Keep.rect().contains(In+Shift) && Keep.constScanLine(In.y()+Shift.y())[In.x()+Shift.x()]) continue;
                        const bool Inside = RGB.rect().contains(In);
                        const auto *Before = Old.constScanLine(V)+4*U, *After = Canvas.constScanLine(V)+4*U;
                        const auto Alike = [&] {
                            int Sum = 0;
                            for (int C = 0; C < 3; ++C) Sum += std::abs(After[C]-(PlaneFit ? PlaneFit->At(In.x(),In.y(),C) : Base[C]));
                            return Sum <= 45;
                        };
                        const bool Fill = Paper && Inside && (Skip.constScanLine(V)[U] ||
                            (Night && F.mask_.constScanLine(In.y())[In.x()] && !Art.constScanLine(V)[U] && Alike()));
                        const auto Value = [&](int C) { return !Fill ? int(After[C]) : PlaneFit ? PlaneFit->At(In.x(),In.y(),C) : Base[C]; };
                        int R = Value(0), G = Value(1), B = Value(2);
                        if (Plain && Strokes.constScanLine(V)[U] && (Tinted.isNull() || !Tinted.constScanLine(V)[U]))
                            R = G = B = Byte(.299*R+.587*G+.114*B);
                        if (Before[0] == R && Before[1] == G && Before[2] == B) continue;
                        if (Result.image_.isNull()) {
                            Result.image_ = Page.copy();
                            if (Result.image_.isNull()) throw std::bad_alloc();
                        }
                        const auto Pos = Wide.topLeft()+QPoint(U,V);
                        auto Color = Result.image_.pixelColor(Pos);
                        Color.setRed(R);
                        Color.setGreen(G);
                        Color.setBlue(B);
                        Result.image_.setPixelColor(Pos,Color);
                    }
            }
            else for (int Y = 0; Y < H; ++Y) {
                if (Stop.stop_requested()) return true;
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
            if (Text) {
                // 지키기로 한 글자는 뒤의 다듬기가 다시 구멍으로 넘겼더라도 원래대로 둔다.
                Holes = false;
                for (int Y = 0; Y < Missing.height(); ++Y) {
                    auto* Row = Missing.scanLine(Y);
                    for (int X = 0; X < Missing.width(); ++X) {
                        if (Keep.constScanLine(Y)[X]) Row[X] = 0;
                        Holes |= !Paper && Row[X];
                    }
                }
            }
            Item.area_ = HoleArea;
            Item.residual_ = Paper ? 0 : std::abs(Residual);
            Item.state_ = Text ? State::Text : !Holes ? State::Restored : Opaque ? State::Covered : State::Partial;
            if (Holes) Result.holes_.append({HoleArea,Missing,Kept});
            return true;
        }
    }

    namespace
    {
        // 잉크가 놓인 범위. 배운 표식의 가장자리에는 잡티가 섞이므로 양 끝의 얼마 안 되는 잉크는 뺀다.
        QRectF Extent(const Mark& M)
        {
            const int W = M.pattern_.width(), H = M.pattern_.height();
            std::vector<double> Columns(W), Rows(H);
            for (int Y = 0; Y < H; ++Y) {
                const auto* P = M.pattern_.constScanLine(Y);
                for (int X = 0; X < W; ++X, P += 4) { Columns[X] += P[3]; Rows[Y] += P[3]; }
            }
            const auto Ends = [](const std::vector<double>& V) {
                double All = 0, Sum = 0, First = 0, Last = double(V.size());
                for (const double A : V) All += A;
                for (size_t I = 0; I < V.size(); Sum += V[I++]) {
                    if (V[I] <= 0) continue;
                    if (Sum <= .02*All && Sum+V[I] > .02*All) First = I+(.02*All-Sum)/V[I];
                    if (Sum <= .98*All && Sum+V[I] > .98*All) Last = I+(.98*All-Sum)/V[I];
                }
                return std::pair{First,Last};
            };
            const auto [Left,Right] = Ends(Columns);
            const auto [Top,Bottom] = Ends(Rows);
            return {QPointF(Left,Top),QPointF(Right,Bottom)};
        }
    }

    // 배운 표식을 이 장에서 맞춘 자리 · 크기로 옮겨 놓는다. 되살릴 때는 원래 견본에서 한 번에 다시 놓는다.
    static Mark Settle(const Mark& M, const detail::Placement& Fit, const QImage& Page, QSize Original)
    {
        const double Rx = double(Page.width())/Original.width(), Ry = double(Page.height())/Original.height();
        const QRectF Placed(Fit.area_.x()/Rx,Fit.area_.y()/Ry,Fit.area_.width()/Rx,Fit.area_.height()/Ry);
        const auto Inside = Placed.toAlignedRect().intersected(QRect({},Original));
        auto Next = M;
        Next.source_ = std::make_shared<Mark>(M);
        Next.fitted_ = Fit.area_;
        Next.frame_ = Placed.translated(-Inside.topLeft());
        Next.strength_ = Fit.strength_;
        Next.sharp_ = Fit.sharp_;
        Next.page_ = Original;
        Next.center_ = QPointF(Inside.topLeft())+QRectF(QPointF(),Inside.size()).center();
        Next.samples_ = Next.pages_ = 1;
        // 알아보는 데 쓰는 견본은 장 안에 들어오는 만큼만 잘라 화소 격자에 놓는다.
        const auto Cut = Next.frame_.toAlignedRect().size();
        const QRect Part(-Next.frame_.topLeft().toPoint(),Inside.size());
        for (auto* Image : {&Next.pattern_,&Next.mask_,&Next.hole_})
            *Image = Image->scaled(Cut,Qt::IgnoreAspectRatio,Qt::SmoothTransformation).convertToFormat(Image->format()).copy(Part);
        Next.pattern_.setText(QStringLiteral("paper"),M.pattern_.text(QStringLiteral("paper")));
        CacheBody(Next,Body(Next.pattern_,Next.pattern_.text(QStringLiteral("paper")).toUInt(),Next.mask_));
        return Next;
    }

    QList<Mark> RoamMarks(const QImage& Page, QSize Original, const QList<Mark>& Learned, std::stop_token Stop)
    try {
        if (Original.isEmpty()) Original = Page.size();
        if (!Fits(Page.size()) || !Fits(Original)) return {};
        QList<const Mark*> Able;
        for (const auto& M : Learned)
            if (!M.solid_ && !M.printed_ && M.samples_ >= 4 && M.kind_ == Mark::Kind::Translucent && Valid(M) &&
                (M.page_.width() > M.page_.height()) == (Original.width() > Original.height())) Able.append(&M);
        std::stable_sort(Able.begin(),Able.end(),[](const Mark* A, const Mark* B) { return A->samples_ > B->samples_; });
        if (Able.size() > 3) Able.resize(3);
        const double Rx = double(Page.width())/Original.width(), Ry = double(Page.height())/Original.height();
        for (const bool Whole : {false,true}) {
            QList<Mark> Out;
            double Least = 0;
            for (const auto* M : std::as_const(Able)) {
                if (Stop.stop_requested()) return {};
                // 같은 책의 같은 로고는 장 너비에 맞춰 커지고 작아진다.
                const double S = Scale(Original,M->page_,M->scaling_);
                const QSizeF Size(M->pattern_.width()*S*Rx,M->pattern_.height()*S*Ry);
                const auto Center = Map(M->center_,Original,M->page_,M->anchor_,M->scaling_);
                const QPointF Home(Center.x()*Rx-Size.width()/2,Center.y()*Ry-Size.height()/2);
                // 제자리에서는 견주는 곳이 몇 군데뿐이라 우연히 닮는 일이 거의 없다. 그래서 조금만 닮아도 맞춰 본다.
                for (const auto& Spot : Seek(Page,M->pattern_,Size,Whole ? std::optional<QPointF>{} : Home,Whole ? .5 : .25,Stop)) {
                    if (Spot.score_ <= Least) continue;
                    const QRectF Area(Spot.pos_,Size);
                    const auto Fit = Refit(Page,M->pattern_,Area,M->strength_,true,Stop);
                    if (!Settled(Fit,Area)) continue;
                    auto Next = Settle(*M,Fit,Page,Original);
                    if (!Valid(Next)) continue;
                    Least = Spot.score_;
                    Out = {std::move(Next)};
                }
                // 장 전체를 훑는 일은 오래 걸리므로 이 책에서 가장 많이 본 표식 하나로만 한다.
                if (Whole) break;
            }
            if (!Out.isEmpty()) return Out;
        }
        return {};
    } catch (...) { return {}; }

    Mark BorrowMark(const QImage& Page, QSize Original, const QList<Mark>& Learned, const Mark& Site, std::stop_token Stop)
    try {
        if (Original.isEmpty()) Original = Page.size();
        if (Site.solid_ || !Valid(Site) || Site.page_ != Original || !Fits(Page.size())) return Site;
        const double Rx = double(Page.width())/Original.width(), Ry = double(Page.height())/Original.height();
        const auto Corner = Site.center_-QRectF(Site.pattern_.rect()).center();
        const auto Frame = Site.source_ ? Site.frame_ : QRectF(Site.pattern_.rect());
        const auto OnPage = [&](QRectF Area) { return QRectF(Area.x()*Rx,Area.y()*Ry,Area.width()*Rx,Area.height()*Ry); };
        auto Best = Site;
        const auto Own = Refit(Page,(Site.source_ ? *Site.source_ : Site).pattern_,OnPage(Frame.translated(Corner)),Site.strength_,true,Stop);
        // 지워도 매끄러워지지 않거나 훨씬 진하면 옅은 견본으로 풀 판이 아니다. 진한 판은 구멍으로 채우는 길이 따로 있다.
        if (Own.rest_ < 0 || Own.rest_ >= Own.plain_ || Own.strength_ > 1.5 || Stop.stop_requested()) return Site;
        if (!Best.source_) { Best.source_ = std::make_shared<Mark>(Site); Best.frame_ = Site.pattern_.rect(); }
        Best.fitted_ = Own.area_;
        Best.strength_ = Own.strength_;
        Best.sharp_ = Own.sharp_;
        double Least = Own.rest_/Own.plain_;
        // 크기가 가까운 것일수록 늘리거나 줄이며 흐려지는 것이 적다.
        const auto Target = Extent(Site);
        QList<const Mark*> Near;
        for (const auto& M : Learned)
            if (!M.solid_ && !M.printed_ && M.samples_ >= 4 && M.kind_ == Mark::Kind::Translucent && Valid(M)) Near.append(&M);
        const auto Ratio = [&](const Mark* M) { return Target.width()/std::max(1.,Extent(*M).width()); };
        std::stable_sort(Near.begin(),Near.end(),[&](const Mark* A, const Mark* B) {
            if ((A->id_ == Site.id_) != (B->id_ == Site.id_)) return A->id_ == Site.id_;
            return std::abs(std::log(Ratio(A))) < std::abs(std::log(Ratio(B)));
        });
        int Tried = 0;
        for (const auto* M : std::as_const(Near)) {
            if (Stop.stop_requested()) return Site;
            const auto Ink = Extent(*M);
            const double Wide = Target.width()/std::max(1.,Ink.width()), High = Target.height()/std::max(1.,Ink.height());
            if (Wide < .5 || Wide > 2 || std::abs(std::log(Wide/High)) > .08) continue;
            const double S = std::sqrt(Wide*High);
            const auto Center = Corner+Target.center()+(QRectF(M->pattern_.rect()).center()-Ink.center())*S;
            QRectF Area(QPointF(),QSizeF(M->pattern_.size())*S);
            Area.moveCenter(Center);
            const auto Fit = Refit(Page,M->pattern_,OnPage(Area),M->strength_,true,Stop);
            if (Fit.rest_ >= 0 && Fit.plain_ > 0 && Fit.strength_ < 1.5 && Fit.rest_/Fit.plain_ < Least) {
                auto Next = Settle(*M,Fit,Page,Original);
                if (Valid(Next)) { Least = Fit.rest_/Fit.plain_; Best = std::move(Next); }
            }
            if (++Tried == 2) break;
        }
        return Best;
    } catch (...) { return Site; }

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
