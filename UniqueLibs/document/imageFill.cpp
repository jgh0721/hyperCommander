#include "stdafx.h"
#include "imageFill.hpp"
/// 모듈
#include "imageColor.hpp"
#include "imageOnnx.hpp"
#include "imageUpscaler.hpp"
#include "imageUpscaleEngine.hpp"
#include "imageUpscaleRuntime.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <Windows.h>
#include <QDir>
#include <QElapsedTimer>
#include <QHash>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numeric>
#include <utility>
#include <vector>

namespace hc::document
{
    namespace
    {
        constexpr int Side = 512, Plane = Side * Side;
        constexpr int Limit = 12;

        void Check(std::stop_token Stop)
        {
            if (Stop.stop_requested()) throw ImageUpscaleError("image-fill-cancelled");
        }
        QString FillError(const ImageUpscaleError& Error)
        {
            return QString::fromLatin1(Error.what()).replace(QLatin1String("image-upscale-"), QLatin1String("image-fill-"));
        }

        std::unique_ptr<Ort::Session> Open(int Device)
        {
            const auto File = ImageUpscaleRuntime::FillModelFiles().first();
            const auto Path = QDir(ImageUpscaleRuntime::FillModelDirectory()).filePath(File.name_);
            const auto Lock = ImageUpscaleRuntime::Verify(Path, File);
            if (!Lock) throw ImageUpscaleError("image-fill-model-missing");
            auto& Environment = onnx::Runtime();
            // 확인한 핸들을 그대로 쓴다. ORT 는 세션을 만들 때 외부 가중치를 복사하므로 그 뒤에는 매핑을 놓는다.
            const std::unique_ptr<void, decltype(&CloseHandle)> Mapping(
                CreateFileMappingW(Lock.get(), nullptr, PAGE_READONLY, 0, 0, nullptr), CloseHandle);
            if (!Mapping) throw std::bad_alloc();
            const std::unique_ptr<void, decltype(&UnmapViewOfFile)> Bytes(
                MapViewOfFile(Mapping.get(), FILE_MAP_READ, 0, 0, size_t(File.size_)), UnmapViewOfFile);
            if (!Bytes) throw std::bad_alloc();
            auto Options = onnx::Options(Device);
            Options.AddExternalInitializersFromFilesInMemory({File.name_.toStdWString()}, {static_cast<char*>(Bytes.get())}, {size_t(File.size_)});
            const auto Graph = onnx::ModelPath(QStringLiteral("lama-manga-graph.onnx"));
            return std::make_unique<Ort::Session>(Environment, Graph.c_str(), Options);
        }
        void Predict(Ort::Session& Session, std::vector<float>& Image, std::vector<float>& Mask, std::vector<float>& Output)
        {
            const auto Memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
            const auto Tensor = [&](std::vector<float>& Data, int Channels) {
                const std::array<int64_t, 4> Shape{1, Channels, Side, Side};
                return Ort::Value::CreateTensor<float>(Memory, Data.data(), Data.size(), Shape.data(), Shape.size());
            };
            const char* Names[]{"image", "mask"};
            const char* Result = "output";
            const Ort::Value Inputs[]{Tensor(Image, 3), Tensor(Mask, 1)};
            auto Target = Tensor(Output, 3);
            Session.Run(Ort::RunOptions{nullptr}, Names, Inputs, 2, &Result, &Target, 1);
        }

        // 마스크에 여백이 있어도 구멍 자체가 조각 가운데에 오도록 한다.
        QRect Bounds(const ImageFillHole& Hole, const QRect& Page, std::stop_token Stop)
        {
            if (Hole.mask_.format() != QImage::Format_Grayscale8 || Hole.area_.size() != Hole.mask_.size()
                || (!Hole.kept_.isNull() && (Hole.kept_.format() != Hole.mask_.format() || Hole.kept_.size() != Hole.mask_.size())))
                throw ImageUpscaleError("image-fill-failed");
            const auto Area = Page.intersected(Hole.area_);
            QRect Box;
            for (int Y = Area.top(); Y <= Area.bottom(); ++Y) {
                Check(Stop);
                const auto* Row = Hole.mask_.constScanLine(Y - Hole.area_.y()) + (Area.x() - Hole.area_.x());
                int Left = 0, Right = Area.width() - 1;
                while (Left <= Right && !Row[Left]) ++Left;
                if (Left > Right) continue;
                while (!Row[Right]) --Right;
                Box |= QRect(Area.x() + Left, Y, Right - Left + 1, 1);
            }
            return Box;
        }
        QList<int> Starts(int A, int Width, int Length)
        {
            if (Width <= Side) return {std::max(0, std::min(A - (Side - Width + 1) / 2, Length - Side))};
            // 폭이 넓어 여러 조각을 쓸 때는 양쪽으로 문맥을 64화소씩 더 남긴다.
            const int First = std::max(0, A - 64);
            const int Last = std::min(Length - Side, A + Width - Side + 64);
            const int Steps = 1 + (Last - First - 1) / 384;
            QList<int> Values;
            for (int I = 0; I <= Steps; ++I) Values.append(First + int(std::nearbyint(double(Last - First) * I / Steps)));
            return Values;
        }
        int Mirror(int At, int Length)
        {
            const int I = At % (2 * Length);
            return I < Length ? I : 2 * Length - 1 - I;
        }
        struct Tile
        {
            QRect area_;
            std::vector<float> mask_, output_;
        };
        // 모형에게 가릴 자리. Painted 면 그 가운데 결과를 써넣을 자리만 돌려준다.
        QImage MaskIn(const QList<ImageFillHole>& Holes, const QRect& Area, bool Painted = false)
        {
            QImage Mask(Area.size(), QImage::Format_Grayscale8);
            if (Mask.isNull()) throw std::bad_alloc();
            std::memset(Mask.bits(), 0, size_t(Mask.sizeInBytes()));
            for (const auto& Hole : Holes) {
                const auto Part = Hole.area_.intersected(Area);
                for (int Y = Part.top(); Y <= Part.bottom(); ++Y) {
                    const auto* From = Hole.mask_.constScanLine(Y - Hole.area_.y());
                    const auto* Kept = Painted && !Hole.kept_.isNull() ? Hole.kept_.constScanLine(Y - Hole.area_.y()) : nullptr;
                    auto* To = Mask.scanLine(Y - Area.y());
                    for (int X = Part.left(); X <= Part.right(); ++X)
                        if (!Kept || !Kept[X - Hole.area_.x()]) To[X - Area.x()] |= From[X - Hole.area_.x()];
                }
            }
            return Mask;
        }
        std::vector<Tile> Plan(const QList<QRect>& Boxes, const QList<ImageFillHole>& Holes, const QRect& Page, std::stop_token Stop)
        {
            QList<QRect> Groups;
            for (const auto& Box : Boxes) {
                if (Box.isEmpty()) continue;
                auto Found = std::find_if(Groups.begin(), Groups.end(), [&](const QRect& Group) {
                    const auto Both = Box | Group;
                    return (Both.width() <= Side && Both.height() <= Side) || Group.contains(Box);
                });
                if (Found != Groups.end()) *Found |= Box;
                else Groups.append(Box);
            }
            std::vector<Tile> Tiles;
            for (const auto& Group : Groups) {
                const auto Columns = Starts(Group.left(), Group.width(), Page.width());
                for (int Top : Starts(Group.top(), Group.height(), Page.height())) {
                    for (int Left : Columns) {
                        Check(Stop);
                        const auto Area = Page.intersected(QRect(Left, Top, Side, Side));
                        if (std::ranges::any_of(Tiles, [&](const Tile& T) { return T.area_ == Area; })) continue;
                        auto Mask = MaskIn(Holes, Area);
                        if (std::none_of(Mask.constBits(), Mask.constBits() + Mask.sizeInBytes(), [](uchar V) { return V != 0; })) continue;
                        if (Tiles.size() == Limit) throw ImageUpscaleError("image-fill-too-large");
                        auto& T = Tiles.emplace_back();
                        T.area_ = Area;
                        T.mask_.resize(Plane);
                        // 작은 장은 양 끝 화소도 두 번 놓는 대칭 확장이다. 마스크와 그림이 같은 좌표를 써야 한다.
                        for (int Y = 0; Y < Side; ++Y) {
                            const auto* Row = Mask.constScanLine(Mirror(Y, Area.height()));
                            for (int X = 0; X < Side; ++X) T.mask_[Y * Side + X] = Row[Mirror(X, Area.width())] ? 1.f : 0.f;
                        }
                    }
                }
            }
            return Tiles;
        }

        bool Transform(const QImage& Page)
        {
            return Page.format() != QImage::Format_Alpha8 && Page.colorSpace().isValid() && ImageColorFitsPixels(Page)
                && Page.colorSpace().colorModel() != QColorSpace::ColorModel::Rgb;
        }
        QImage Colors(const QImage& Source, const QRect& Area)
        {
            auto Image = ImageColorSource(Source.copy(Area));
            if (Transform(Source)) Image = Image.convertedToColorSpace(QColorSpace::SRgb, QImage::Format_RGBA8888);
            else Image.convertTo(QImage::Format_RGBA8888);
            if (Image.isNull()) throw std::bad_alloc();
            return Image;
        }
        void Input(const QImage& Source, const QRect& Area, std::vector<float>& Image)
        {
            const auto Part = Colors(Source, Area);
            for (int Y = 0; Y < Side; ++Y) {
                const auto* Row = Part.constScanLine(Mirror(Y, Area.height()));
                for (int X = 0; X < Side; ++X) {
                    const auto* Pixel = Row + 4 * Mirror(X, Area.width());
                    for (int C = 0; C < 3; ++C) Image[C * Plane + Y * Side + X] = Pixel[C] / 255.f;
                }
            }
        }
        bool Gray(const QImage& Source, const QList<ImageFillHole>& Holes, const QRect& Box)
        {
            if (Source.pixelFormat().colorModel() == QPixelFormat::Grayscale) return true;
            // 표식 자체의 색 때문에 흑백 장에 색이 생기지 않도록 구멍은 세지 않는다.
            const auto Area = Source.rect().intersected(Box.adjusted(-256, -256, 256, 256));
            const auto Mask = MaskIn(Holes, Area);
            const auto Part = Colors(Source, Area);
            // JPEG의 작은 색차는 허용하되, 누런 종이처럼 고른 색조는 그대로 둔다.
            qint64 Count = 0, Colored = 0, Total = 0;
            for (int Y = 0; Y < Area.height(); ++Y) {
                const auto* Row = Part.constScanLine(Y);
                const auto* Skip = Mask.constScanLine(Y);
                for (int X = 0; X < Area.width(); ++X, Row += 4) {
                    if (Skip[X]) continue;
                    const auto [Low, High] = std::minmax({Row[0], Row[1], Row[2]});
                    ++Count;
                    Colored += High - Low > 10;
                    Total += High - Low;
                }
            }
            return Count && Colored * 100 <= Count && Total <= Count * 4;
        }
        int Edge(int At) { return std::min({At + 1, Side - At, 96}); }
        QColor Blend(const std::vector<Tile>& Tiles, int X, int Y, bool Gray)
        {
            float Sum[3]{}, Total = 0;
            for (const auto& T : Tiles) {
                if (!T.area_.contains(X, Y)) continue;
                const int U = X - T.area_.x(), V = Y - T.area_.y();
                const float Weight = float(Edge(U) * Edge(V));
                for (int C = 0; C < 3; ++C) Sum[C] += T.output_[C * Plane + V * Side + U] * Weight;
                Total += Weight;
            }
            if (!Total) throw ImageUpscaleError("image-fill-failed");
            for (auto& Value : Sum) Value /= Total;
            if (Gray) Sum[0] = Sum[1] = Sum[2] = .299f * Sum[0] + .587f * Sum[1] + .114f * Sum[2];
            return QColor(int(std::nearbyint(Sum[0])), int(std::nearbyint(Sum[1])), int(std::nearbyint(Sum[2])));
        }
        void WriteColor(QImage& Output, const QImage& Source, int X, int Y, QColor Color)
        {
            if (Source.format() == QImage::Format_Indexed8 || Source.depth() == 1) {
                // 팔레트를 바꾸면 구멍 밖의 같은 번호도 달라진다. 알파가 같은 항목 중 가장 가까운 색을 고른다.
                const int Alpha = qAlpha(Source.pixel(X, Y));
                int Index = Source.pixelIndex(X, Y), Best = INT_MAX;
                for (int I = 0; I < Source.colorCount(); ++I) {
                    const auto Entry = Source.color(I);
                    if (qAlpha(Entry) != Alpha) continue;
                    const int R = qRed(Entry) - Color.red(), G = qGreen(Entry) - Color.green(), B = qBlue(Entry) - Color.blue();
                    const int Distance = R * R + G * G + B * B;
                    if (Distance < Best) { Best = Distance; Index = I; }
                }
                Output.setPixel(X, Y, Index);
                return;
            }
            // QColor 를 거쳐 알파가 16비트로 반올림되지 않게 실수 형식은 색 세 성분만 쓴다.
            if (Source.format() == QImage::Format_RGBA32FPx4 || Source.format() == QImage::Format_RGBA32FPx4_Premultiplied) {
                auto* Pixel = reinterpret_cast<float*>(Output.scanLine(Y)) + 4 * X;
                const float Scale = Source.format() == QImage::Format_RGBA32FPx4 ? 1.f : Pixel[3];
                Pixel[0] = Color.redF() * Scale; Pixel[1] = Color.greenF() * Scale; Pixel[2] = Color.blueF() * Scale;
                return;
            }
            if (Source.format() == QImage::Format_RGBA16FPx4 || Source.format() == QImage::Format_RGBA16FPx4_Premultiplied) {
                auto* Pixel = reinterpret_cast<qfloat16*>(Output.scanLine(Y)) + 4 * X;
                const float Scale = Source.format() == QImage::Format_RGBA16FPx4 ? 1.f : float(Pixel[3]);
                Pixel[0] = qfloat16(Color.redF() * Scale); Pixel[1] = qfloat16(Color.greenF() * Scale); Pixel[2] = qfloat16(Color.blueF() * Scale);
                return;
            }
            Color.setAlphaF(Source.pixelColor(X, Y).alphaF());
            Output.setPixelColor(X, Y, Color);
        }
        void Paint(QImage& Output, const QImage& Source, const ImageFillHole& Hole, const QRect& Box, bool Gray,
            const std::vector<Tile>& Tiles, std::stop_token Stop)
        {
            // 프로필 변환과 양자화를 거친 값은 구멍 안에만 쓴다. 나머지는 원본의 바이트가 그대로 남는다.
            const bool Convert = Transform(Source);
            const auto Mark = MaskIn({Hole}, Box, true);
            QImage Patch;
            if (Convert) {
                Patch = QImage(Box.size(), QImage::Format_RGB32);
                if (Patch.isNull()) throw std::bad_alloc();
                Patch.setColorSpace(QColorSpace::SRgb);
                Patch.fill(Qt::black);
            }
            for (int Y = Box.top(); Y <= Box.bottom(); ++Y) {
                Check(Stop);
                const auto* Mask = Mark.constScanLine(Y - Box.y());
                for (int X = Box.left(); X <= Box.right(); ++X) {
                    if (!Mask[X - Box.x()]) continue;
                    auto Color = Blend(Tiles, X, Y, Gray);
                    if (Convert) Patch.setPixelColor(X - Box.x(), Y - Box.y(), Color);
                    else WriteColor(Output, Source, X, Y, Color);
                }
            }
            if (!Convert) return;
            Patch = Patch.convertedToColorSpace(Source.colorSpace(), Source.format());
            if (Patch.isNull()) throw ImageUpscaleError("image-fill-failed");
            const int Bytes = Source.depth() / 8;
            for (int Y = Box.top(); Y <= Box.bottom(); ++Y) {
                const auto* Mask = Mark.constScanLine(Y - Box.y());
                auto* Row = Output.scanLine(Y);
                const auto* From = Patch.constScanLine(Y - Box.y());
                for (int X = Box.left(); X <= Box.right(); ++X)
                    if (Mask[X - Box.x()]) std::memcpy(Row + X * Bytes, From + (X - Box.x()) * Bytes, Bytes);
            }
        }
    }

    namespace
    {
        // 모형은 종이 위에도 지워진 획을 흐릿하게 다시 그린다. 구멍 밖의 원화와 이어지지 않고 고른 바탕에 홀로 뜬 자국만
        // 둘레의 바탕색으로 되돌린다. 선이나 망점에 닿은 것은 모형이 이은 원화이므로 그대로 둔다.
        void Tidy(QImage& Output, const QList<ImageFillHole>& Holes, const QRect& Box, std::stop_token Stop)
        {
            constexpr int Cell = 24, Far = 72, Dark = 110, Step = 12;
            const int Bytes = Output.depth() / 8;
            const auto Area = Box.adjusted(-Far, -Far, Far, Far).intersected(Output.rect());
            const int W = Area.width(), H = Area.height();
            if (Box.isEmpty() || Bytes < 1 || W < 8 || H < 8) return;
            const auto Mask = MaskIn(Holes, Area, true);
            const auto Part = Colors(Output, Area);
            std::vector<float> Gray(size_t(W) * H), Level(Gray.size(), -1);
            for (int Y = 0; Y < H; ++Y) {
                const auto* Row = Part.constScanLine(Y);
                for (int X = 0; X < W; ++X, Row += 4) Gray[size_t(Y) * W + X] = .299f * Row[0] + .587f * Row[1] + .114f * Row[2];
            }
            // 구멍에 바로 붙은 고리(구멍에서 3~9 화소). 로고 곁에 그림이 있으면 넓은 창에서는 종이가 절반도 되지 않는다.
            std::vector<uchar> Ring(Gray.size(), 0);
            {
                std::vector<int> Steps(Gray.size(), 99);
                const auto Relax = [&](int To, int Next) { Steps[To] = std::min(Steps[To], Steps[Next] + 1); };
                for (int Y = 0; Y < H; ++Y) {
                    const auto* Row = Mask.constScanLine(Y);
                    for (int X = 0; X < W; ++X) {
                        const int J = Y * W + X;
                        if (Row[X]) { Steps[J] = 0; continue; }
                        if (X) Relax(J, J - 1);
                        if (Y) Relax(J, J - W);
                    }
                }
                for (int J = W * H - 1; J >= 0; --J) {
                    if (J % W + 1 < W) Relax(J, J + 1);
                    if (J + W < W * H) Relax(J, J + W);
                    Ring[J] = Steps[J] >= 3 && Steps[J] <= 9;
                }
            }
            // 구멍 밖 화소만으로 자리마다 바탕을 잰다. 바탕색을 그대로 옮길 수 있도록 그 밝기에 가장 가까운 화소를 기억한다.
            // 창에 그림이 많아 흔한 색이 없으면 고리가 거의 한 색인지 본다. 그렇게 정한 바탕은 덜 미더우므로 따로 적어 둔다.
            std::vector<uchar> Guess(Gray.size(), 0);
            std::vector<int> From(Gray.size(), -1);
            for (int V = 0; V < H; V += Cell)
                for (int U = 0; U < W; U += Cell) {
                    Check(Stop);
                    const QRect Spot = QRect(U, V, Cell, Cell).intersected(Mask.rect());
                    // 구멍에 바로 붙은 칸도 바탕을 알아야 한다. 모르면 그 칸에 닿은 자국까지 원화에 이어진 것으로 보인다.
                    const auto Touch = Spot.adjusted(-3, -3, 3, 3).intersected(Mask.rect());
                    bool Any = false;
                    for (int Y = Touch.top(); Y <= Touch.bottom() && !Any; ++Y) {
                        const auto* Row = Mask.constScanLine(Y);
                        Any = std::any_of(Row + Touch.left(), Row + Touch.right() + 1, [](uchar Value) { return Value != 0; });
                    }
                    if (!Any) continue;
                    std::array<int, 256> Counts{};
                    int Total = 0;
                    QRect Around;
                    int Best = 0, Most = 0, Even = 0;
                    bool Found = false, Ringed = false;
                    for (const auto& [R, Close] : {std::pair{Far / 2, false}, std::pair{Far, false}, std::pair{Far / 3, true}}) {
                        if (R == Far && Total > 400) continue;
                        Around = Spot.adjusted(-R, -R, R, R).intersected(Mask.rect());
                        Counts.fill(0);
                        Total = Best = Most = Even = 0;
                        for (int Y = Around.top(); Y <= Around.bottom(); ++Y)
                            for (int X = Around.left(); X <= Around.right(); ++X)
                                if (Close ? Ring[size_t(Y) * W + X] != 0 : !Mask.constScanLine(Y)[X]) { ++Counts[int(Gray[size_t(Y) * W + X])]; ++Total; }
                        for (int L = 3; L < 253; ++L) {
                            const int Sum = std::accumulate(Counts.cbegin() + L - 3, Counts.cbegin() + L + 4, 0);
                            if (Sum > Most) { Most = Sum; Best = L; }
                        }
                        // 결이 있는 바탕을 한 색으로 덮으면 그 자리만 매끈해진다. 고른 종이는 거의 모두가 한두 단계 안에 든다.
                        const auto Peak = std::max_element(Counts.begin() + Best - 3, Counts.begin() + Best + 4) - Counts.begin();
                        for (auto I = std::max<qsizetype>(0, Peak - 1); I <= std::min<qsizetype>(255, Peak + 1); ++I) Even += Counts[I];
                        Found = Total >= 200 && Even * 2 >= Most && (Close ? Most * 5 >= Total * 4 : Most * 2 >= Total);
                        Ringed = Close;
                        if (Found && (Close || Total > 400 || R == Far)) break;
                    }
                    if (!Found) continue;
                    double Sum = 0;
                    int Count = 0;
                    for (int I = Best - 3; I <= Best + 3; ++I) { Sum += double(I) * Counts[I]; Count += Counts[I]; }
                    const float Paper = float(Sum / Count) + .5f;
                    // 밝기가 같은 다른 색의 선이 곁에 있을 수 있다. 그 밝기인 화소들의 채널마다의 가운데값에 가장 가까운 화소를 고른다.
                    std::array<std::array<int, 256>, 3> Tones{};
                    int Same = 0;
                    const auto Alike = [&](int X, int Y) { return !Mask.constScanLine(Y)[X] && std::abs(Gray[size_t(Y) * W + X] - Paper) <= 4; };
                    for (int Y = Around.top(); Y <= Around.bottom(); ++Y)
                        for (int X = Around.left(); X <= Around.right(); ++X)
                            if (Alike(X, Y)) {
                                for (int C = 0; C < 3; ++C) ++Tones[C][Part.constScanLine(Y)[4 * X + C]];
                                ++Same;
                            }
                    std::array<int, 3> Middle{};
                    for (int C = 0; C < 3; ++C)
                        for (int Sum = 0; Middle[C] < 255 && (Sum += Tones[C][Middle[C]]) * 2 < Same; ++Middle[C]) {}
                    int Nearest = -1, Least = INT_MAX;
                    for (int Y = Around.top(); Y <= Around.bottom(); ++Y)
                        for (int X = Around.left(); X <= Around.right(); ++X) {
                            if (!Alike(X, Y)) continue;
                            const auto* P = Part.constScanLine(Y) + 4 * X;
                            const int Away = std::abs(P[0] - Middle[0]) + std::abs(P[1] - Middle[1]) + std::abs(P[2] - Middle[2]);
                            if (Away < Least) { Least = Away; Nearest = Y * W + X; }
                        }
                    for (int Y = Spot.top(); Y <= Spot.bottom(); ++Y)
                        for (int X = Spot.left(); X <= Spot.right(); ++X) { Level[size_t(Y) * W + X] = Paper; From[size_t(Y) * W + X] = Nearest; Guess[size_t(Y) * W + X] = Ringed; }
                }
            const auto Around = [&](int J, int R, const auto& Visit) {
                const int X = J % W, Y = J / W;
                for (int V = std::max(0, Y - R); V <= std::min(H - 1, Y + R); ++V)
                    for (int U = std::max(0, X - R); U <= std::min(W - 1, X + R); ++U) Visit(V * W + U);
            };
            const auto Hidden = [&](int J) { return Mask.constScanLine(J / W)[J % W] != 0; };
            // 1 = 바탕과 뚜렷이 다른 심, 3 = 심의 둘레에 번진 옅은 그늘, 2 = 이미 묶은 것
            std::vector<uchar> Mark(Gray.size(), 0);
            int Whole = 0;
            for (int J = 0; J < int(Gray.size()); ++J) {
                if (!Hidden(J)) continue;
                ++Whole;
                // 구멍의 바로 바깥까지 이어서 봐야 원화에 닿았는지 안다.
                Around(J, 3, [&](int K) {
                    if (Mark[K]) return;
                    const float Away = Level[K] < 0 ? 255 : std::abs(Gray[K] - Level[K]);
                    Mark[K] = Away > 12 ? 1 : Away > 5 ? 3 : 0;
                });
            }
            // 덩이의 둘레가 온통 빈 종이인가. 이어질 원화가 가까이 없으면 모형이 지어낸 것이다.
            const auto Alone = [&](const std::vector<int>& Parts) {
                QRect Box;
                for (const int J : Parts) Box |= QRect(J % W, J / W, 1, 1);
                Box = Box.adjusted(-Cell, -Cell, Cell, Cell).intersected(Mask.rect());
                int Count = 0, Drawn = 0;
                for (int Y = Box.top(); Y <= Box.bottom(); ++Y)
                    for (int X = Box.left(); X <= Box.right(); ++X) {
                        const int J = Y * W + X;
                        if (!Ring[J]) continue;
                        ++Count;
                        Drawn += std::abs(Gray[J] - Level[Parts.front()]) > 30;
                    }
                return Count > 100 && Drawn < 3;
            };
            struct Blob { std::vector<int> parts_; bool tied_ = false; size_t core_ = 0; };
            std::vector<Blob> Blobs;
            for (const uchar Kind : {uchar(1), uchar(3)}) {
                for (int First = 0; First < int(Mark.size()); ++First) {
                    if (Mark[First] != Kind) continue;
                    Check(Stop);
                    Blob Next{{First}};
                    Mark[First] = 2;
                    int Soft = 0, Firm = 0;
                    float Deep = 0;
                    bool Unsure = false, Edged = false;
                    for (size_t I = 0; I < Next.parts_.size(); ++I) {
                        const int J = Next.parts_[I];
                        const float Away = std::abs(Gray[J] - Level[J]);
                        // 구멍 밖에는 로고에서 번진 JPEG 잡음도 조금 남아 있다. 원화의 선은 그보다 훨씬 짙고, 옅은 그림자는 넓게 이어진다.
                        Next.tied_ |= Level[J] < 0;
                        Firm += !Hidden(J) && Away > 30;
                        Deep = std::max(Deep, Away);
                        if (Guess[J]) {
                            Unsure = true;
                            Around(J, 1, [&](int K) { Edged |= Level[K] >= 0 && std::abs(Level[K] - Level[J]) > Step; });
                        }
                        Soft += !Hidden(J) && Away > 12;
                        // 망점처럼 띄엄띄엄 이어진 것은 한 그림으로 본다.
                        Around(J, Kind == 1 ? 4 : 1, [&](int K) { if (Mark[K] == Kind) { Mark[K] = 2; Next.parts_.push_back(K); } });
                    }
                    // 가는 선도 구멍 밖 세 줄에서 한 화소씩은 보인다. 그보다 적으면 옅은 덩이이거나 둘레가 빈 종이일 때 잡티로 본다.
                    Next.tied_ |= Firm >= 3 || (Soft >= 8 && Soft * 10 > int(Next.parts_.size()));
                    // 고리로 짐작한 바탕에서는 옅은 자국만 지운다. 원화 곁의 짙은 획과, 바탕이 바뀌는 경계에 닿은 것은 모형이 이은 그림이다.
                    Next.tied_ |= (Unsure && Edged) || ((Unsure || Firm) && Deep > Dark && !Next.tied_ && !Alone(Next.parts_));
                    Next.core_ = Next.parts_.size();
                    Blobs.push_back(std::move(Next));
                }
                if (Kind != 1) break;
                // 옅은 그늘은 가장 가까운 심에 붙인다. 그늘만으로 이어진 자국과 원화의 선은 한 덩이가 아니다.
                std::vector<std::pair<int, int>> Edge;
                for (int B = 0; B < int(Blobs.size()); ++B) for (const int J : Blobs[B].parts_) Edge.emplace_back(J, B);
                for (size_t I = 0; I < Edge.size(); ++I)
                    Around(Edge[I].first, 1, [&, B = Edge[I].second](int K) {
                        if (Mark[K] != 3) return;
                        Mark[K] = 2;
                        Blobs[B].parts_.push_back(K);
                        Edge.emplace_back(K, B);
                    });
            }
            std::vector<int> Clear, Kept;
            for (const auto& [Parts, Tied, Core] : Blobs) {
                // 짙은 심이 구멍을 넓게 채웠으면 자국이 아니라 모형이 그린 그림이다.
                auto& To = Tied || Core * 5 > size_t(Whole) * 2 ? Kept : Clear;
                To.insert(To.end(), Parts.begin(), Parts.end());
            }
            if (Clear.empty()) return;
            std::vector<uchar> Held(Gray.size(), 0);
            for (const int J : Kept) Around(J, 1, [&](int K) { Held[K] = 1; });
            // 바이트를 그대로 옮기므로 어떤 형식과 프로필에서도 둘레의 바탕과 똑같은 색이 된다.
            const auto Source = Output.copy(Area);
            for (const int J : Clear)
                Around(J, 2, [&](int K) {
                    if (!Hidden(K) || Held[K] || From[K] < 0) return;
                    Held[K] = 1;
                    std::memcpy(Output.scanLine(K / W + Area.y()) + (K % W + Area.x()) * Bytes,
                        Source.constScanLine(From[K] / W) + (From[K] % W) * Bytes, Bytes);
                });
        }
    }

    struct ImageFiller::Private
    {
        std::shared_ptr<ImageUpscaler> owner_;
        Inference predict_;
        std::unique_ptr<Ort::Session> session_;
        ImageFillOptions options_;
        QHash<QString, QString> failures_;
        std::atomic<double> elapsed_ = 0;
        std::atomic_bool slow_ = false;
        bool processor_ = false, fresh_ = false;
        // 화면은 업스케일러의 풀에서, 저장은 자기 스레드에서 채운다. 세션은 하나라 차례를 기다린다.
        std::timed_mutex turn_;
        std::unique_lock<std::timed_mutex> wait(std::stop_token Stop)
        {
            std::unique_lock Turn(turn_, std::defer_lock);
            while (!Turn.try_lock_for(std::chrono::milliseconds(20))) Check(Stop);
            return Turn;
        }

        QString prepare(const ImageFillOptions& Options, std::stop_token Stop)
        {
            Check(Stop);
            if (predict_ || (session_ && Options == options_)) return {};
            session_.reset();
            elapsed_ = 0;
            auto Adapters = ImageUpscaleAdapters();
            const auto Chosen = std::find_if(Adapters.cbegin(), Adapters.cend(), [&](const auto& A) { return A.id_ == Options.device_; });
            if (Chosen != Adapters.cend()) Adapters.move(Chosen - Adapters.cbegin(), 0);
            if (Options.processor_) Adapters.append({QStringLiteral("cpu"), {}, -1, {}});
            QString Failure = QStringLiteral("image-fill-no-device");
            for (const auto& Adapter : std::as_const(Adapters)) {
                Check(Stop);
                if (Adapter.index_ < 0 && Adapter.id_ != QLatin1String("cpu")) continue;
                if (failures_.contains(Adapter.id_)) { Failure = failures_.value(Adapter.id_); continue; }
                try {
                    try { session_ = Open(Adapter.index_); }
                    catch (const Ort::Exception& Error) { onnx::Fail(Error, "LaMa"); }
                    options_ = Options;
                    slow_ = processor_ = Adapter.index_ < 0;
                    fresh_ = true;
                    return {};
                } catch (const ImageUpscaleError& Error) {
                    Failure = FillError(Error);
                    if (Failure.endsWith(QLatin1String("-missing"))) return Failure;
                    failures_.insert(Adapter.id_, Failure);
                }
            }
            return Failure;
        }
    };

    std::shared_ptr<ImageFiller> ImageFiller::Shared()
    {
        static std::weak_ptr<ImageFiller> Current;
        auto Value = Current.lock();
        if (!Value) {
            Value = std::make_shared<ImageFiller>();
            Value->d_->owner_ = ImageUpscaler::Shared();
            Current = Value;
        }
        return Value;
    }
    ImageFiller::ImageFiller(Inference Predict) : d_(std::make_unique<Private>()) { d_->predict_ = std::move(Predict); }
    ImageFiller::~ImageFiller() { if (d_->owner_) d_->owner_->Pool()->waitForDone(); }
    bool ImageFiller::Slow() const { return d_->slow_ && d_->elapsed_ > 0; }
    double ImageFiller::TileMilliseconds() const { return d_->elapsed_.load(); }
    QString ImageFiller::Prepare(const ImageFillOptions& Options, std::stop_token Stop) try
    {
        const auto Turn = d_->wait(Stop);
        const auto Error = d_->prepare(Options, Stop);
        Check(Stop);
        return Error;
    }
    catch (const ImageUpscaleError& Error) { return FillError(Error); }
    catch (const std::bad_alloc&) { return QStringLiteral("image-fill-memory"); }

    ImageFillResult ImageFiller::Fill(const QImage& Source, const QList<ImageFillHole>& Holes, const ImageFillOptions& Options, std::stop_token Stop) try
    {
        Check(Stop);
        if (Source.isNull()) return {{}, "image-fill-failed"};
        if (Source.format() == QImage::Format_Alpha8) return {Source};
        QElapsedTimer Clock;
        Clock.start();
        QList<QRect> Boxes;
        for (const auto& Hole : Holes) Boxes.append(Bounds(Hole, Source.rect(), Stop));
        auto Tiles = Plan(Boxes, Holes, Source.rect(), Stop);
        Check(Stop);
        if (Tiles.empty()) return {Source};
        const auto BeforePrepare = Clock.nsecsElapsed();
        auto Turn = d_->wait(Stop);
        if (const auto Error = d_->prepare(Options, Stop); !Error.isEmpty()) return {{}, Error};
        qint64 Setup = Clock.nsecsElapsed() - BeforePrepare;
        std::vector<float> Image(3 * Plane);
        bool Retried = false;
        for (auto& T : Tiles) {
            Check(Stop);
            Input(Source, T.area_, Image);
            T.output_.resize(3 * Plane);
            for (;;) {
                const auto Start = Clock.nsecsElapsed();
                try {
                    if (d_->predict_) d_->predict_(Image, T.mask_, T.output_);
                    else Predict(*d_->session_, Image, T.mask_, T.output_);
                    d_->elapsed_ = (Clock.nsecsElapsed() - Start) / 1.e6;
                    // 새로 연 장치의 첫 조각에는 준비 시간이 섞인다. 다른 작업에 잠깐 밀린 장치는 다음 조각에서 되돌린다.
                    if (!std::exchange(d_->fresh_, false)) d_->slow_ = d_->processor_ || d_->elapsed_ > 500;
                    break;
                } catch (const Ort::Exception& Error) {
                    // 드라이버가 다시 시작되면 이전 장치에 묶인 세션을 더는 쓸 수 없다.
                    d_->session_.reset();
                    if (Retried) onnx::Fail(Error, "LaMa");
                    Retried = true;
                    const auto Before = Clock.nsecsElapsed();
                    if (const auto Reason = d_->prepare(Options, Stop); !Reason.isEmpty()) return {{}, Reason};
                    Setup += Clock.nsecsElapsed() - Before;
                }
            }
            Check(Stop);
            for (auto& Value : T.output_) {
                if (!std::isfinite(Value)) return {{}, "image-fill-failed"};
                Value = std::clamp(Value, 0.f, 1.f) * 255.f;
            }
        }
        Turn.unlock();
        auto Output = Source.copy();
        if (Output.isNull()) throw std::bad_alloc();
        for (qsizetype I = 0; I < Holes.size(); ++I) {
            if (Boxes[I].isEmpty()) continue;
            Paint(Output, Source, Holes[I], Boxes[I], Gray(Source, Holes, Boxes[I]), Tiles, Stop);
        }
        for (const auto& Box : std::as_const(Boxes)) Tidy(Output, Holes, Box, Stop);
        Check(Stop);
        return {Output, {}, int(Tiles.size()), (Clock.nsecsElapsed() - Setup) / 1.e6};
    }
    catch (const ImageUpscaleError& Error) { return {{}, FillError(Error)}; }
    catch (const std::bad_alloc&) { return {{}, "image-fill-memory"}; }
}
