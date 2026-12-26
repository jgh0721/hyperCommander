#include "stdafx.h"
#include "imageUpscaleEngine.hpp"
/// 모듈
#include "imageOnnx.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace hc::document
{
    namespace
    {
        // waifu2x CUNet( art, 잡음 1, 2배 ). 합성곱에 여백이 없어 입력 둘레 18화소가 결과에서 빠진다.
        class Waifu2xEngine final : public ImageUpscaleEngine
        {
        public:
            static constexpr int Tile = 400, Halo = 18, Core = Tile - 2 * Halo;
            explicit Waifu2xEngine(const ImageUpscaleAdapter* Adapter)
            {
                auto& Environment = onnx::Runtime();
                // 16비트 실수는 GPU 에서 1.5배 빠르고 눈으로 구분되지 않는다( 시험 그림에서 평균 0.1/255, 최대 4/255 ).
                // 프로세서와 16비트를 못 쓰는 GPU 는 32비트를 쓴다.
                if (Adapter) {
                    if (Adapter->index_ < 0) throw ImageUpscaleError("image-upscale-no-device");
                    try { open(Environment, QStringLiteral("waifu2x-cunet-x2-fp16.onnx"), Adapter->index_); return; }
                    catch (const Ort::Exception&) {}
                }
                try { open(Environment, QStringLiteral("waifu2x-cunet-x2.onnx"), Adapter ? Adapter->index_ : -1); }
                catch (const Ort::Exception& Error) { onnx::Fail(Error, "waifu2x"); }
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
                catch (const Ort::Exception& Error) { onnx::Fail(Error, "waifu2x"); }
            }
        private:
            void open(Ort::Env& Environment, const QString& Model, int Device)
            {
                auto Options = onnx::Options(Device);
                // 입력 크기를 고정하면 그래프를 한 번만 컴파일한다.
                for (const auto& [Name, Size] : {std::pair{"batch_size", 1}, std::pair{"input_height", int(Tile)}, std::pair{"input_width", int(Tile)}})
                    Ort::ThrowOnError(Ort::GetApi().AddFreeDimensionOverrideByName(Options, Name, Size));
                const auto Path = onnx::ModelPath(Model);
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
