#include "stdafx.h"
#include "imageUpscaleEngine.hpp"
/// 모듈
#include "imageUpscaleRuntime.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/layout/productLayout.hpp"

/// 외부 라이브러리
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#include <dml_provider_factory.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <Windows.h>
#include <QCoreApplication>
#include <QDir>
#include <algorithm>
#include <array>
#include <cmath>
#include <thread>
#include <vector>

namespace hc::document
{
    namespace
    {
        // Windows 도 onnxruntime.dll 과 DirectML.dll 을 가지고 있다. 받아 둔 파일을 전체 경로로 먼저 올려 섞이지 않게 한다.
        // 사용자 폴더의 파일이므로 올릴 때마다 내용을 확인하고, 다 올릴 때까지 바뀌지 않게 붙잡는다.
        // 딸린 파일도 그 폴더에서 찾지 않는다. 필요한 것은 앞에서 이미 올렸고, 나머지는 Windows 의 것이다.
        // 한 번 올린 라이브러리는 내리지 않는다. 만든 스레드가 남아 있을 수 있다. 실패는 기억하지 않는다: 곧 받을 수 있다.
        Ort::Env& Runtime()
        {
            static QMutex Mutex;
            static Ort::Env* Environment = nullptr;
            const QMutexLocker Guard(&Mutex);
            if (Environment) return *Environment;
            HMODULE Module = nullptr;
            for (const auto& File : ImageUpscaleRuntime::Files()) {
                const auto Path = QDir(ImageUpscaleRuntime::Directory()).filePath(File.name_);
                const auto Lock = ImageUpscaleRuntime::Verify(Path, File);
                Module = Lock ? LoadLibraryExW(QDir::toNativeSeparators(Path).toStdWString().c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) : nullptr;
                if (!Module) throw ImageUpscaleError("image-upscale-engine-missing");
            }
            const auto Base = reinterpret_cast<const OrtApiBase*(ORT_API_CALL*)()>(GetProcAddress(Module, "OrtGetApiBase"));
            const auto* Api = Base ? Base()->GetApi(ORT_API_VERSION) : nullptr;
            if (!Api) throw ImageUpscaleError("image-upscale-failed");
            Ort::InitApi(Api);
            Environment = new Ort::Env(ORT_LOGGING_LEVEL_FATAL, "HyperCommander");
            return *Environment;
        }
        // waifu2x CUNet( art, 잡음 1, 2배 ). 합성곱에 여백이 없어 입력 둘레 18화소가 결과에서 빠진다.
        class Waifu2xEngine final : public ImageUpscaleEngine
        {
        public:
            static constexpr int Tile = 400, Halo = 18, Core = Tile - 2 * Halo;
            explicit Waifu2xEngine(const ImageUpscaleAdapter* Adapter)
            {
                auto& Environment = Runtime();
                // 16비트 실수는 GPU 에서 1.5배 빠르고 눈으로 구분되지 않는다( 시험 그림에서 평균 0.1/255, 최대 4/255 ).
                // 프로세서와 16비트를 못 쓰는 GPU 는 32비트를 쓴다.
                if (Adapter) {
                    if (Adapter->index_ < 0) throw ImageUpscaleError("image-upscale-no-device");
                    try { open(Environment, QStringLiteral("waifu2x-cunet-x2-fp16.onnx"), Adapter->index_); return; }
                    catch (const Ort::Exception&) {}
                }
                try { open(Environment, QStringLiteral("waifu2x-cunet-x2.onnx"), Adapter ? Adapter->index_ : -1); }
                catch (const Ort::Exception& Error) { fail(Error); }
            }
            int Context() const override { return Halo; }
        protected:
            QSize coreTile() const override { return {Core, Core}; }
            void run(const QImage& Input, const QRect& Part, uchar* Output, qsizetype Stride) override
            {
                constexpr size_t Plane = size_t(Tile) * Tile;
                const auto Mirror = [](int Position, int Size) {
                    if (Size == 1) return 0;
                    const int Period = 2 * (Size - 1);
                    Position = ((Position % Period) + Period) % Period;
                    return Position < Size ? Position : Period - Position;
                };
                std::array<int, Tile> Columns;
                for (int X = 0; X < Tile; ++X) Columns[size_t(X)] = 4 * Mirror(Part.x() - Halo + X, Input.width());
                for (int Y = 0; Y < Tile; ++Y) {
                    const auto* Row = Input.constScanLine(Mirror(Part.y() - Halo + Y, Input.height()));
                    auto* Red = input_.data() + size_t(Y) * Tile;
                    for (int X = 0; X < Tile; ++X) {
                        const auto* Pixel = Row + Columns[size_t(X)];
                        Red[X] = Pixel[0] / 255.f; Red[size_t(X) + Plane] = Pixel[1] / 255.f; Red[size_t(X) + 2 * Plane] = Pixel[2] / 255.f;
                    }
                }
                try {
                    const std::array<int64_t, 4> Shape{1, 3, Tile, Tile};
                    const auto Memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
                    const auto Value = Ort::Value::CreateTensor<float>(Memory, input_.data(), input_.size(), Shape.data(), Shape.size());
                    const char* In = inputName_.c_str(); const char* Out = outputName_.c_str();
                    const auto Results = session_->Run(Ort::RunOptions{nullptr}, &In, &Value, 1, &Out, 1);
                    const auto Size = Results.front().GetTensorTypeAndShapeInfo().GetShape();
                    if (Size != std::vector<int64_t>{1, 3, 2 * Core, 2 * Core}) throw ImageUpscaleError("image-upscale-failed");
                    const auto* Values = Results.front().GetTensorData<float>();
                    constexpr size_t Large = size_t(2 * Core) * (2 * Core);
                    for (int Y = 0; Y < 2 * Part.height(); ++Y) {
                        const auto* Red = Values + size_t(Y) * 2 * Core;
                        auto* To = Output + Y * Stride;
                        for (int X = 0; X < 2 * Part.width(); ++X) {
                            const auto Byte = [](float Number) { return uchar(std::clamp(Number, 0.f, 1.f) * 255.f + .5f); };
                            To[4 * X] = Byte(Red[X]); To[4 * X + 1] = Byte(Red[size_t(X) + Large]); To[4 * X + 2] = Byte(Red[size_t(X) + 2 * Large]); To[4 * X + 3] = 255;
                        }
                    }
                }
                catch (const Ort::Exception& Error) { fail(Error); }
            }
        private:
            [[noreturn]] static void fail(const Ort::Exception& Error)
            {
                const auto Text = QString::fromUtf8(Error.what());
                qWarning("waifu2x: %s", Error.what());
                if (Error.GetOrtErrorCode() == ORT_NO_SUCHFILE) throw ImageUpscaleError("image-upscale-model-missing");
                throw ImageUpscaleError(Text.contains(QLatin1String("8007000E"), Qt::CaseInsensitive) || Text.contains(QLatin1String("memory"), Qt::CaseInsensitive)
                    ? "image-upscale-memory" : "image-upscale-failed");
            }
            void open(Ort::Env& Environment, const QString& Model, int Device)
            {
                Ort::SessionOptions Options;
                Options.SetGraphOptimizationLevel(ORT_ENABLE_ALL);
                // DirectML 이 요구하는 두 가지. 프로세서에서는 스레드 수만 정한다.
                Options.DisableMemPattern();
                Options.SetExecutionMode(ORT_SEQUENTIAL);
                if (Device >= 0) {
                    const OrtDmlApi* Dml = nullptr;
                    Ort::ThrowOnError(Ort::GetApi().GetExecutionProviderApi("DML", ORT_API_VERSION, reinterpret_cast<const void**>(&Dml)));
                    Ort::ThrowOnError(Dml->SessionOptionsAppendExecutionProvider_DML(Options, Device));
                } else Options.SetIntraOpNumThreads(std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 8));
                // 입력 크기를 고정하면 그래프를 한 번만 컴파일한다.
                for (const auto& [Name, Size] : {std::pair{"batch_size", 1}, std::pair{"input_height", int(Tile)}, std::pair{"input_width", int(Tile)}})
                    Ort::ThrowOnError(Ort::GetApi().AddFreeDimensionOverrideByName(Options, Name, Size));
                const auto Path = QDir::toNativeSeparators(QDir(QCoreApplication::applicationDirPath())
                    .filePath(QLatin1String(hc::layout::ImageUpscaleModels) + QLatin1Char('/') + Model)).toStdWString();
                session_ = std::make_unique<Ort::Session>(Environment, Path.c_str(), Options);
                Ort::AllocatorWithDefaultOptions Allocator;
                inputName_ = session_->GetInputNameAllocated(0, Allocator).get();
                outputName_ = session_->GetOutputNameAllocated(0, Allocator).get();
            }
            std::unique_ptr<Ort::Session> session_;
            std::string inputName_, outputName_;
            std::vector<float> input_ = std::vector<float>(size_t(3) * Tile * Tile);
        };
    }
    std::unique_ptr<ImageUpscaleEngine> CreateWaifu2xEngine(const ImageUpscaleAdapter* Adapter) { return std::make_unique<Waifu2xEngine>(Adapter); }
}
