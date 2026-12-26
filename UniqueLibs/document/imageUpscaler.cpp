#include "stdafx.h"
#include "imageUpscaler.hpp"
/// 모듈

/// UIs

/// 기타 헤더파일
#include "imageColor.hpp"
#include "imagePerformance.hpp"
#include "imageUpscaleEngine.hpp"

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCache>
#include <QMutexLocker>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <numbers>
#include <emmintrin.h>

namespace hc::document
{
    namespace
    {
        struct BlockKey
        {
            qint64 image_; QString options_; int x_, y_;
            bool operator==(const BlockKey&) const = default;
        };
        size_t qHash(const BlockKey& Key, size_t Seed = 0) { return qHashMulti(Seed, Key.image_, Key.options_, Key.x_, Key.y_); }

        // 4배 그림을 3배로: 화소 네 개가 세 개가 되는 고정된 세 위상의 Lanczos3( 폭 4 ). 14비트 정수로 계산한다.
        struct Phases { std::array<std::array<short, 8>, 3> weights_; std::array<int, 3> first_{-3, -2, -1}; };
        const Phases& ThreeQuarters()
        {
            static const Phases Value = [] {
                Phases Result;
                const auto Sinc = [](double X) { return std::abs(X) < 1e-12 ? 1. : std::sin(std::numbers::pi * X) / (std::numbers::pi * X); };
                for (int Phase = 0; Phase < 3; ++Phase) {
                    const double Center = (Phase + .5) * 4 / 3 - .5;
                    std::array<double, 8> Values; double Total = 0;
                    for (int I = 0; I < 8; ++I) {
                        const double X = (Result.first_[size_t(Phase)] + I - Center) * .75;
                        Values[size_t(I)] = std::abs(X) < 3 ? Sinc(X) * Sinc(X / 3) : 0; Total += Values[size_t(I)];
                    }
                    int Sum = 0, Largest = 0;
                    auto& Weights = Result.weights_[size_t(Phase)];
                    for (int I = 0; I < 8; ++I) {
                        Weights[size_t(I)] = short(std::lround(Values[size_t(I)] / Total * 16384)); Sum += Weights[size_t(I)];
                        if (Weights[size_t(I)] > Weights[size_t(Largest)]) Largest = I;
                    }
                    Weights[size_t(Largest)] = short(Weights[size_t(Largest)] + 16384 - Sum); // 한 가지 색은 그대로 남아야 한다.
                }
                return Result;
            }();
            return Value;
        }
        // 모델은 RGB 값을 그대로 다룬다. 회색 · CMYK 프로필의 그림만 먼저 sRGB 로 바꾼다.
        bool KeepsColor(const QImage& Source)
        {
            return !Source.colorSpace().isValid() || (ImageColorFitsPixels(Source) && Source.colorSpace().colorModel() == QColorSpace::ColorModel::Rgb);
        }
        QColorSpace EnlargedColor(const QImage& Source) { return KeepsColor(Source) ? Source.colorSpace() : QColorSpace(QColorSpace::SRgb); }
        __m128i Pair(short First, short Second) { return _mm_set1_epi32(int(quint32(quint16(First)) | quint32(quint16(Second)) << 16)); }
        // Input 은 Area( 4배 좌표 )를 담고, 결과는 3배 좌표의 Target 이다. Area 밖은 가장자리 화소를 쓴다.
        QImage ReduceToThree(const QImage& Input, const QPoint& Origin, const QRect& Target)
        {
            const auto& Table = ThreeQuarters();
            QImage Rows(Input.width(), Target.height(), QImage::Format_RGBA8888), Output(Target.size(), QImage::Format_RGBA8888);
            if (Rows.isNull() || Output.isNull()) throw std::bad_alloc();
            const auto Round = _mm_set1_epi32(8192), Zero = _mm_setzero_si128();
            for (int Y = 0; Y < Target.height(); ++Y) {
                const int At = Target.y() + Y, Phase = At % 3, First = At / 3 * 4 + Table.first_[size_t(Phase)] - Origin.y();
                const auto& Weights = Table.weights_[size_t(Phase)];
                std::array<const uchar*, 8> Lines;
                for (int I = 0; I < 8; ++I) Lines[size_t(I)] = Input.constScanLine(std::clamp(First + I, 0, Input.height() - 1));
                auto* Out = Rows.scanLine(Y);
                // QImage 의 줄은 4바이트 단위다. 네 화소씩 계산하고 남은 화소는 임시 칸에서 마친다.
                const auto Four = [&](const std::array<const uchar*, 8>& From, uchar* To) {
                    auto Low = Round, LowHigh = Round, HighLow = Round, High = Round;
                    for (int I = 0; I < 8; I += 2) {
                        const auto A = _mm_loadu_si128(reinterpret_cast<const __m128i*>(From[size_t(I)]));
                        const auto B = _mm_loadu_si128(reinterpret_cast<const __m128i*>(From[size_t(I) + 1]));
                        const auto W = Pair(Weights[size_t(I)], Weights[size_t(I) + 1]);
                        const auto L = _mm_unpacklo_epi8(A, B), H = _mm_unpackhi_epi8(A, B);
                        Low = _mm_add_epi32(Low, _mm_madd_epi16(_mm_unpacklo_epi8(L, Zero), W));
                        LowHigh = _mm_add_epi32(LowHigh, _mm_madd_epi16(_mm_unpackhi_epi8(L, Zero), W));
                        HighLow = _mm_add_epi32(HighLow, _mm_madd_epi16(_mm_unpacklo_epi8(H, Zero), W));
                        High = _mm_add_epi32(High, _mm_madd_epi16(_mm_unpackhi_epi8(H, Zero), W));
                    }
                    const auto Left = _mm_packs_epi32(_mm_srai_epi32(Low, 14), _mm_srai_epi32(LowHigh, 14));
                    const auto Right = _mm_packs_epi32(_mm_srai_epi32(HighLow, 14), _mm_srai_epi32(High, 14));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(To), _mm_packus_epi16(Left, Right));
                };
                int X = 0;
                for (; X + 4 <= Input.width(); X += 4) {
                    std::array<const uchar*, 8> From;
                    for (size_t I = 0; I < 8; ++I) From[I] = Lines[I] + 4 * X;
                    Four(From, Out + 4 * X);
                }
                if (X < Input.width()) {
                    const auto Rest = size_t(Input.width() - X) * 4;
                    uchar Buffer[8][16]{}, Done[16];
                    std::array<const uchar*, 8> From;
                    for (size_t I = 0; I < 8; ++I) { std::memcpy(Buffer[I], Lines[I] + 4 * X, Rest); From[I] = Buffer[I]; }
                    Four(From, Done);
                    std::memcpy(Out + 4 * X, Done, Rest);
                }
            }
            std::array<uchar, 32> Edge;
            for (int Y = 0; Y < Target.height(); ++Y) {
                const auto* In = Rows.constScanLine(Y);
                auto* Out = Output.scanLine(Y);
                for (int X = 0; X < Target.width(); ++X) {
                    const int At = Target.x() + X, Phase = At % 3, First = At / 3 * 4 + Table.first_[size_t(Phase)] - Origin.x();
                    const auto& Weights = Table.weights_[size_t(Phase)];
                    const uchar* From = In + 4 * qsizetype(First);
                    if (First < 0 || First + 8 > Input.width()) {
                        for (int I = 0; I < 8; ++I) std::memcpy(Edge.data() + 4 * I, In + 4 * qsizetype(std::clamp(First + I, 0, Input.width() - 1)), 4);
                        From = Edge.data();
                    }
                    auto Sum = Round;
                    for (int I = 0; I < 8; I += 4) {
                        const auto Four = _mm_loadu_si128(reinterpret_cast<const __m128i*>(From + 4 * I));
                        const auto Next = _mm_srli_si128(Four, 4);
                        const auto Mixed = _mm_unpacklo_epi8(Four, Next), Others = _mm_unpackhi_epi8(Four, Next);
                        Sum = _mm_add_epi32(Sum, _mm_madd_epi16(_mm_unpacklo_epi8(Mixed, Zero), Pair(Weights[size_t(I)], Weights[size_t(I) + 1])));
                        Sum = _mm_add_epi32(Sum, _mm_madd_epi16(_mm_unpacklo_epi8(Others, Zero), Pair(Weights[size_t(I) + 2], Weights[size_t(I) + 3])));
                    }
                    const auto Words = _mm_packs_epi32(_mm_srai_epi32(Sum, 14), Zero);
                    const int Pixel = _mm_cvtsi128_si32(_mm_packus_epi16(Words, Zero));
                    std::memcpy(Out + 4 * X, &Pixel, 4);
                }
            }
            return Output;
        }
        // 투명도는 모델이 다루지 않으므로 매끄럽게 따로 키운다.
        void RestoreAlpha(QImage& Output, const QImage& Source, const QRect& Core, int Scale)
        {
            const auto Around = Core.adjusted(-2, -2, 2, 2).intersected(Source.rect());
            const auto Alpha = Source.copy(Around).convertToFormat(QImage::Format_Alpha8);
            const auto Bits = Alpha.constBits();
            if (std::all_of(Bits, Bits + Alpha.sizeInBytes(), [](uchar Value) { return Value == 255; })) return;
            bool Opaque = true;
            for (int Y = 0; Y < Alpha.height() && Opaque; ++Y)
                Opaque = std::all_of(Alpha.constScanLine(Y), Alpha.constScanLine(Y) + Alpha.width(), [](uchar Value) { return Value == 255; });
            if (Opaque) return;
            QImage Gray(Alpha.constBits(), Alpha.width(), Alpha.height(), Alpha.bytesPerLine(), QImage::Format_Grayscale8);
            const auto Large = Gray.scaled(Around.size() * Scale, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
            const auto Offset = (Core.topLeft() - Around.topLeft()) * Scale;
            for (int Y = 0; Y < Output.height(); ++Y) {
                const auto* From = Large.constScanLine(Y + Offset.y()) + Offset.x();
                auto* To = Output.scanLine(Y) + 3;
                for (int X = 0; X < Output.width(); ++X) To[4 * X] = From[X];
            }
        }
    }
    QImage ImageUpscaleEngine::Double(const QImage& Input, const QRect& Core, std::stop_token Stop, const std::function<void(double)>& Progress)
    {
        QImage Output(Core.size() * 2, QImage::Format_RGBA8888);
        if (Output.isNull()) throw std::bad_alloc();
        const auto Tile = coreTile();
        const int Total = ((Core.width() - 1) / Tile.width() + 1) * ((Core.height() - 1) / Tile.height() + 1);
        int Done = 0;
        for (int Y = 0; Y < Core.height(); Y += Tile.height())
            for (int X = 0; X < Core.width(); X += Tile.width()) {
                if (Stop.stop_requested()) throw ImageUpscaleError("image-upscale-cancelled");
                const QRect Part(Core.x() + X, Core.y() + Y, std::min(Tile.width(), Core.width() - X), std::min(Tile.height(), Core.height() - Y));
                {
                    QMutexLocker Guard(&mutex_);
                    run(Input, Part, Output.scanLine(2 * Y) + 8 * qsizetype(X), Output.bytesPerLine());
                }
                if (Progress) Progress(double(++Done) / Total);
            }
        return Output;
    }
    struct ImageUpscaler::Private
    {
        QMutex mutex_, engineMutex_;
        QCache<BlockKey, QImage> blocks_{256 * 1024};
        std::map<QString, std::shared_ptr<ImageUpscaleEngine>> engines_;
        std::map<QString, QString> failures_;
    };
    static std::weak_ptr<ImageUpscaler>& Current() { static std::weak_ptr<ImageUpscaler> Value; return Value; }
    std::shared_ptr<ImageUpscaler> ImageUpscaler::Existing() { return Current().lock(); }
    std::shared_ptr<ImageUpscaler> ImageUpscaler::Shared()
    {
        auto Value = Existing();
        if (!Value) { Value = std::make_shared<ImageUpscaler>(); Current() = Value; }
        return Value;
    }
    ImageUpscaler::ImageUpscaler() : d_(std::make_unique<Private>()), pool_(std::make_unique<QThreadPool>())
    {
        pool_->setMaxThreadCount(1);
        pool_->setThreadPriority(QThread::LowPriority);
    }
    ImageUpscaler::~ImageUpscaler() { pool_->waitForDone(); }
    QStringList ImageUpscaler::Models() { return {QStringLiteral("anime4k"), QStringLiteral("waifu2x")}; }
    QString ImageUpscaler::ModelName(const QString& Model) { return Model == QLatin1String("waifu2x") ? QStringLiteral("waifu2x CUNet") : QStringLiteral("Anime4K"); }
    QList<ImageUpscaleDevice> ImageUpscaler::Devices()
    {
        QList<ImageUpscaleDevice> Result;
        for (const auto& Adapter : ImageUpscaleAdapters()) Result.append({Adapter.id_, Adapter.name_});
        return Result;
    }
    void ImageUpscaler::ClearCache() { QMutexLocker Guard(&d_->mutex_); d_->blocks_.clear(); }
    static QString EngineKey(const ImageUpscaleOptions& Options)
    {
        return Options.model_ + QLatin1Char('|') + Options.device_ + (Options.processor_ ? QStringLiteral("|cpu") : QString());
    }
    std::shared_ptr<ImageUpscaleEngine> ImageUpscaler::engine(const ImageUpscaleOptions& Options)
    {
        QMutexLocker Guard(&d_->engineMutex_);
        const auto Key = EngineKey(Options);
        if (const auto Found = d_->engines_.find(Key); Found != d_->engines_.end()) return Found->second;
        if (const auto Found = d_->failures_.find(Key); Found != d_->failures_.end()) throw ImageUpscaleError(Found->second.toLatin1().constData());
        const auto Create = Options.model_ == QLatin1String("waifu2x") ? CreateWaifu2xEngine : CreateAnime4kEngine;
        try {
            auto Adapters = ImageUpscaleAdapters();
            // 고른 장치가 사라졌으면 가장 빠른 장치를 쓴다.
            const auto Chosen = std::find_if(Adapters.cbegin(), Adapters.cend(), [&](const auto& Adapter) { return Adapter.id_ == Options.device_; });
            if (Chosen != Adapters.cend()) Adapters.move(Chosen - Adapters.cbegin(), 0);
            std::unique_ptr<ImageUpscaleEngine> Engine;
            QByteArray Failure = "image-upscale-no-device";
            for (const auto& Adapter : Adapters) {
                try { Engine = Create(&Adapter); break; }
                catch (const ImageUpscaleError& Error) { Failure = Error.what(); }
            }
            if (!Engine && Options.processor_) Engine = Create(nullptr);
            if (!Engine) throw ImageUpscaleError(Failure.constData());
            return d_->engines_[Key] = std::move(Engine);
        } catch (const ImageUpscaleError& Error) {
            // 없는 장치 · 파일을 그림마다 다시 찾지 않는다. 뷰를 모두 닫으면 다시 본다.
            d_->failures_[Key] = QString::fromLatin1(Error.what());
            throw;
        }
    }
    QImage ImageUpscaler::block(const QImage& Source, const QRect& Core, const ImageUpscaleOptions& Options, std::stop_token Stop,
        const std::function<void(double)>& Progress)
    {
        const auto Engine = engine(Options);
        try { return block(Source, Core, Options.scale_, *Engine, Stop, Progress); }
        catch (const ImageUpscaleError& Error) { if (qstrcmp(Error.what(), "image-upscale-failed") != 0) throw; }
        // 드라이버가 다시 시작되면 만들어 둔 장치는 계속 실패한다. 버리고 새 장치로 한 번만 더 계산한다.
        {
            QMutexLocker Guard(&d_->engineMutex_);
            if (const auto Found = d_->engines_.find(EngineKey(Options)); Found != d_->engines_.end() && Found->second == Engine) d_->engines_.erase(Found);
        }
        return block(Source, Core, Options.scale_, *engine(Options), Stop, Progress);
    }
    QImage ImageUpscaler::block(const QImage& Source, const QRect& Core, int Scale, ImageUpscaleEngine& Engine, std::stop_token Stop,
        const std::function<void(double)>& Progress)
    {
        const int Context = Engine.Context();
        // 두 번째 단계와 3배 축소가 읽을 이웃까지 첫 단계에서 만든다.
        const int Extra = Scale == 2 ? 0 : (Context + 4 + 1) / 2;
        const auto First = Core.adjusted(-Extra, -Extra, Extra, Extra).intersected(Source.rect());
        const auto Area = First.adjusted(-Context, -Context, Context, Context).intersected(Source.rect());
        auto Input = ImageColorSource(Source.copy(Area));
        if (Input.isNull()) throw std::bad_alloc();
        const bool Alpha = Input.hasAlphaChannel();
        if (!KeepsColor(Source)) Input = Input.convertedToColorSpace(QColorSpace(QColorSpace::SRgb), QImage::Format_RGBA8888);
        else Input.convertTo(QImage::Format_RGBA8888);
        if (Input.isNull()) throw std::bad_alloc();
        const auto Part = [&Progress](double From, double Length) -> std::function<void(double)> {
            if (!Progress) return {};
            return [&Progress, From, Length](double Value) { Progress(From + Length * Value); };
        };
        auto Result = Engine.Double(Input, First.translated(-Area.topLeft()), Stop, Part(0, Scale == 2 ? 1 : .2));
        if (Scale != 2) {
            const QRect Second(QPoint(2 * (Core.x() - First.x()), 2 * (Core.y() - First.y())), 2 * Core.size());
            const int Halo = Scale == 3 ? 2 : 0;
            const auto Wide = Second.adjusted(-Halo, -Halo, Halo, Halo).intersected(Result.rect());
            Result = Engine.Double(Result, Wide, Stop, Part(.2, .8));
            // 원본 좌표 0 은 어느 배율에서도 칸의 시작이라 위상이 맞는다.
            if (Scale == 3) Result = ReduceToThree(Result, 2 * (Wide.topLeft() - Second.topLeft()), QRect(QPoint(), 3 * Core.size()));
        }
        if (Alpha) RestoreAlpha(Result, Source, Core, Scale);
        return Result;
    }
    ImageUpscaleResult ImageUpscaler::Enlarge(const QImage& Source, const QRect& Region, const ImageUpscaleOptions& Options, std::stop_token Stop,
        const std::function<void(double)>& Progress) try
    {
        const auto Area = Region.isNull() ? Source.rect() : Region.intersected(Source.rect());
        if (Area.isEmpty() || Options.scale_ < 2 || Options.scale_ > 4) return {{}, "image-upscale-failed"};
        engine(Options); // 장치가 없으면 결과 그림을 잡기 전에 끝낸다.
        const int Columns = (Area.width() - 1) / Block + 1, Rows = (Area.height() - 1) / Block + 1;
        QImage Output(Area.size() * Options.scale_, QImage::Format_RGBA8888);
        if (Output.isNull()) return {{}, "image-upscale-memory"};
        for (int Y = 0; Y < Rows; ++Y)
            for (int X = 0; X < Columns; ++X) {
                const auto Core = QRect(Area.x() + X * Block, Area.y() + Y * Block, Block, Block).intersected(Area);
                const double Before = double(Y * Columns + X) / (Rows * Columns);
                const std::function<void(double)> Part = [&](double Value) { if (Progress) Progress(Before + Value / (Rows * Columns)); };
                const auto Piece = block(Source, Core, Options, Stop, Part);
                const auto At = (Core.topLeft() - Area.topLeft()) * Options.scale_;
                for (int Row = 0; Row < Piece.height(); ++Row)
                    std::memcpy(Output.scanLine(At.y() + Row) + 4 * qsizetype(At.x()), Piece.constScanLine(Row), size_t(Piece.width()) * 4);
            }
        Output.setColorSpace(EnlargedColor(Source));
        Output.setDotsPerMeterX(Source.dotsPerMeterX()); Output.setDotsPerMeterY(Source.dotsPerMeterY());
        return {Output, {}, Options.scale_};
    }
    catch (const ImageUpscaleError& Error) { return {{}, QString::fromLatin1(Error.what())}; }
    catch (const std::bad_alloc&) { return {{}, "image-upscale-memory"}; }
    catch (...) { return {{}, "image-upscale-failed"}; }

    ImageUpscaleResult ImageUpscaler::Render(const ImageRenderRequest& Request, const ImageUpscaleOptions& Options)
    {
        ImageTraceSpan Trace("image.upscale", Request.traceSource_);
        const auto Attempt = [&](const ImageUpscaleOptions& Now) -> ImageUpscaleResult {
            try {
                const auto& Source = Request.source_;
                const auto Crop = Request.sourceRect_.isNull() ? Source.rect() : Request.sourceRect_;
                const auto& Map = Request.sourceToOutput_;
                if (Source.isNull() || Crop.isEmpty() || Map.m12() != 0 || Map.m21() != 0 || Map.m11() <= 0 || Map.m22() <= 0)
                    return {{}, "image-render-budget-or-transform"};
                const int Scale = Now.scale_;
                const auto Tile = Request.tile_.isEmpty() ? QRect(QPoint(), Request.outputSize_) : Request.tile_.intersected(QRect(QPoint(), Request.outputSize_));
                if (Tile.isEmpty()) return {{}, "image-render-empty-tile"};
                // 키운 그림에서 화면으로 가는 배율로 필터를 다시 고른다. 배율이 똑같으면 화소를 그대로 옮긴다.
                const auto Shrink = QTransform::fromScale(1. / Scale, 1. / Scale) * Map;
                const bool Same = std::abs(Shrink.m11() - 1) < 1e-6 && std::abs(Shrink.m22() - 1) < 1e-6;
                const auto Filter = ImageFilterRegistry::Resolve(Same ? QStringLiteral("lanczos3") : Request.filter_, Shrink, Crop.size() * Scale);
                if (!Filter.kernel_) return {{}, "image-filter-unknown"};
                const double Reach = Filter.support_ * std::max({1., 1 / Shrink.m11(), 1 / Shrink.m22()}) + 2;
                const auto Mapped = Shrink.inverted().mapRect(QRectF(Tile)).adjusted(-Reach, -Reach, Reach, Reach);
                const QRect Whole(QPoint(), Crop.size() * Scale);
                const auto Needed = Mapped.toAlignedRect().intersected(Whole).translated(Crop.topLeft() * Scale);
                if (Needed.isEmpty()) return {{}, "image-render-empty-tile"};

                const QRect Cells(QPoint(Needed.left() / Scale / Block, Needed.top() / Scale / Block),
                                  QPoint(Needed.right() / Scale / Block, Needed.bottom() / Scale / Block));
                QImage Region; QPoint Origin;
                for (int Y = Cells.top(); Y <= Cells.bottom(); ++Y)
                    for (int X = Cells.left(); X <= Cells.right(); ++X) {
                        if (Request.stop_.stop_requested()) return {{}, "image-upscale-cancelled"};
                        const auto Core = QRect(X * Block, Y * Block, Block, Block).intersected(Source.rect());
                        const BlockKey Key{Source.cacheKey(), Now.Key() + Now.device_, X, Y};
                        QImage Piece;
                        { QMutexLocker Guard(&d_->mutex_); if (const auto* Found = d_->blocks_.object(Key)) Piece = *Found; }
                        if (Piece.isNull()) {
                            Piece = block(Source, Core, Now, Request.stop_, {});
                            QMutexLocker Guard(&d_->mutex_);
                            d_->blocks_.insert(Key, new QImage(Piece), std::max(1, int(Piece.sizeInBytes() / 1024)));
                        }
                        const QRect Place(Core.topLeft() * Scale, Piece.size());
                        if (Place.contains(Needed)) { Region = Piece; Origin = Place.topLeft(); break; }
                        if (Region.isNull()) {
                            Region = QImage(Needed.size(), QImage::Format_RGBA8888); Origin = Needed.topLeft();
                            if (Region.isNull()) throw std::bad_alloc();
                        }
                        const auto Common = Place.intersected(Needed);
                        for (int Row = Common.top(); Row <= Common.bottom(); ++Row)
                            std::memcpy(Region.scanLine(Row - Needed.top()) + 4 * qsizetype(Common.left() - Needed.left()),
                                Piece.constScanLine(Row - Place.top()) + 4 * qsizetype(Common.left() - Place.left()), size_t(Common.width()) * 4);
                    }
                auto Final = Request;
                Final.source_ = Region;
                Final.source_.setColorSpace(EnlargedColor(Source));
                Final.sourceRect_ = Needed.translated(-Origin);
                Final.originalSize_ = {};
                Final.filter_ = Filter.id_;
                const auto Offset = Needed.topLeft() - Crop.topLeft() * Scale;
                Final.sourceToOutput_ = QTransform::fromTranslate(Offset.x(), Offset.y()) * Shrink;
                const auto Rendered = ResampleImage(Final);
                return {Rendered.image_, Rendered.error_ == QLatin1String("image-render-cancelled") ? QStringLiteral("image-upscale-cancelled") : Rendered.error_, Scale};
            }
            catch (const ImageUpscaleError& Error) { return {{}, QString::fromLatin1(Error.what())}; }
            catch (const std::bad_alloc&) { return {{}, "image-upscale-memory"}; }
            catch (...) { return {{}, "image-upscale-failed"}; }
        };
        auto Result = Attempt(Options);
        if (Result.error_ == QLatin1String("image-upscale-memory") && Options.scale_ > 2) {
            ClearCache();
            auto Smaller = Options; Smaller.scale_ = 2;
            Result = Attempt(Smaller);
        }
        return Result;
    }
}
