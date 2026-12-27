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
            if (Hole.mask_.format() != QImage::Format_Grayscale8 || Hole.area_.size() != Hole.mask_.size())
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
        QImage MaskIn(const QList<ImageFillHole>& Holes, const QRect& Area)
        {
            QImage Mask(Area.size(), QImage::Format_Grayscale8);
            if (Mask.isNull()) throw std::bad_alloc();
            std::memset(Mask.bits(), 0, size_t(Mask.sizeInBytes()));
            for (const auto& Hole : Holes) {
                const auto Part = Hole.area_.intersected(Area);
                for (int Y = Part.top(); Y <= Part.bottom(); ++Y) {
                    const auto* From = Hole.mask_.constScanLine(Y - Hole.area_.y());
                    auto* To = Mask.scanLine(Y - Area.y());
                    for (int X = Part.left(); X <= Part.right(); ++X) To[X - Area.x()] |= From[X - Hole.area_.x()];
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
            QImage Patch;
            if (Convert) {
                Patch = QImage(Box.size(), QImage::Format_RGB32);
                if (Patch.isNull()) throw std::bad_alloc();
                Patch.setColorSpace(QColorSpace::SRgb);
                Patch.fill(Qt::black);
            }
            for (int Y = Box.top(); Y <= Box.bottom(); ++Y) {
                Check(Stop);
                const auto* Mask = Hole.mask_.constScanLine(Y - Hole.area_.y());
                for (int X = Box.left(); X <= Box.right(); ++X) {
                    if (!Mask[X - Hole.area_.x()]) continue;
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
                const auto* Mask = Hole.mask_.constScanLine(Y - Hole.area_.y());
                auto* Row = Output.scanLine(Y);
                const auto* From = Patch.constScanLine(Y - Box.y());
                for (int X = Box.left(); X <= Box.right(); ++X)
                    if (Mask[X - Hole.area_.x()]) std::memcpy(Row + X * Bytes, From + (X - Box.x()) * Bytes, Bytes);
            }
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
        Check(Stop);
        return {Output, {}, int(Tiles.size()), (Clock.nsecsElapsed() - Setup) / 1.e6};
    }
    catch (const ImageUpscaleError& Error) { return {{}, FillError(Error)}; }
    catch (const std::bad_alloc&) { return {{}, "image-fill-memory"}; }
}
