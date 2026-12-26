#include "stdafx.h"
#include "imageUpscaleEngine.hpp"
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <QHash>
#include <algorithm>
#include <array>
#include <cstring>
#include <vector>
// cmake/ImageUpscale.cmake 이 externalLibs/imageUpscale/anime4kX2.hlsl 에서 만든다.
#include "anime4kX2Layers.hpp"

namespace hc::document
{
    using Microsoft::WRL::ComPtr;
    namespace
    {
        void Check(HRESULT Result)
        {
            if (SUCCEEDED(Result)) return;
            throw ImageUpscaleError(Result == E_OUTOFMEMORY || Result == HRESULT_FROM_WIN32(ERROR_COMMITMENT_LIMIT) ? "image-upscale-memory" : "image-upscale-failed");
        }
        // Anime4K v4.0.1 Upscale_CNN_x2_VL. 화소 하나가 읽는 이웃은 3x3 일곱 층과 마지막 보간을 더해 8화소다.
        class Anime4kEngine final : public ImageUpscaleEngine
        {
        public:
            static constexpr int Tile = 768, Halo = 8, Layers = 8;
            explicit Anime4kEngine(IDXGIAdapter1* Adapter)
            {
                const D3D_FEATURE_LEVEL Level = D3D_FEATURE_LEVEL_11_0;
                const auto Result = D3D11CreateDevice(Adapter, Adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_WARP, nullptr,
                    D3D11_CREATE_DEVICE_DISABLE_GPU_TIMEOUT, &Level, 1, D3D11_SDK_VERSION, &device_, nullptr, &context_);
                if (Result == DXGI_ERROR_UNSUPPORTED || Result == E_INVALIDARG) throw ImageUpscaleError("image-upscale-no-device");
                Check(Result);
                for (const auto Format : {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R8G8B8A8_UNORM}) {
                    D3D11_FEATURE_DATA_FORMAT_SUPPORT2 Support{Format, 0};
                    if (FAILED(device_->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &Support, sizeof Support))
                        || !(Support.OutFormatSupport2 & D3D11_FORMAT_SUPPORT2_UAV_TYPED_STORE)) throw ImageUpscaleError("image-upscale-no-device");
                }
                for (int I = 0; I < Layers; ++I)
                    Check(device_->CreateComputeShader(Anime4kLayers[I].bytes_, Anime4kLayers[I].size_, nullptr, &shaders_[size_t(I)]));
                input_ = texture(Tile, DXGI_FORMAT_R8G8B8A8_UNORM, false);
                for (auto& Texture : features_) Texture = texture(Tile, DXGI_FORMAT_R16G16B16A16_FLOAT, true);
                output_ = texture(2 * Tile, DXGI_FORMAT_R8G8B8A8_UNORM, true);
                D3D11_TEXTURE2D_DESC Copy{UINT(2 * Tile), UINT(2 * Tile), 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
                Check(device_->CreateTexture2D(&Copy, nullptr, &staging_));
                D3D11_BUFFER_DESC Constants{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
                Check(device_->CreateBuffer(&Constants, nullptr, &constants_));
            }
            int Context() const override { return Halo; }
        protected:
            QSize coreTile() const override { return {Tile - 2 * Halo, Tile - 2 * Halo}; }
            void run(const QImage& Input, const QRect& Core, uchar* Output, qsizetype Stride) override
            {
                const auto Area = Core.adjusted(-Halo, -Halo, Halo, Halo).intersected(Input.rect());
                const D3D11_BOX Box{0, 0, 0, UINT(Area.width()), UINT(Area.height()), 1};
                context_->UpdateSubresource(input_.texture_.Get(), 0, &Box, Input.constScanLine(Area.y()) + 4 * qsizetype(Area.x()), UINT(Input.bytesPerLine()), 0);
                const std::array<int, 4> Size{Area.width(), Area.height(), 0, 0};
                context_->UpdateSubresource(constants_.Get(), 0, nullptr, Size.data(), 0, 0);
                context_->CSSetConstantBuffers(0, 1, constants_.GetAddressOf());
                for (int Layer = 0; Layer < Layers; ++Layer) {
                    std::array<ID3D11ShaderResourceView*, 15> Reads{};
                    std::array<ID3D11UnorderedAccessView*, 2> Writes{};
                    if (Layer == 0) Reads[0] = input_.read_.Get();
                    else if (Layer < Layers - 1) { Reads[0] = features_[size_t(2 * Layer - 2)].read_.Get(); Reads[1] = features_[size_t(2 * Layer - 1)].read_.Get(); }
                    else {
                        for (size_t I = 0; I < features_.size(); ++I) Reads[I] = features_[I].read_.Get();
                        Reads[features_.size()] = input_.read_.Get();
                    }
                    if (Layer < Layers - 1) { Writes[0] = features_[size_t(2 * Layer)].write_.Get(); Writes[1] = features_[size_t(2 * Layer + 1)].write_.Get(); }
                    else Writes[0] = output_.write_.Get();
                    context_->CSSetShader(shaders_[size_t(Layer)].Get(), nullptr, 0);
                    context_->CSSetUnorderedAccessViews(0, UINT(Writes.size()), Writes.data(), nullptr);
                    context_->CSSetShaderResources(0, UINT(Reads.size()), Reads.data());
                    context_->Dispatch(UINT(Area.width() + 7) / 8, UINT(Area.height() + 7) / 8, 1);
                    // 다음 층이 이 결과를 읽을 수 있게 떼어 낸다.
                    Reads.fill(nullptr); Writes.fill(nullptr);
                    context_->CSSetShaderResources(0, UINT(Reads.size()), Reads.data());
                    context_->CSSetUnorderedAccessViews(0, UINT(Writes.size()), Writes.data(), nullptr);
                }
                const auto Offset = 2 * (Core.topLeft() - Area.topLeft());
                const D3D11_BOX Part{UINT(Offset.x()), UINT(Offset.y()), 0, UINT(Offset.x() + 2 * Core.width()), UINT(Offset.y() + 2 * Core.height()), 1};
                context_->CopySubresourceRegion(staging_.Get(), 0, 0, 0, 0, output_.texture_.Get(), 0, &Part);
                D3D11_MAPPED_SUBRESOURCE Mapped{};
                const auto Result = context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &Mapped);
                Check(Result);
                for (int Y = 0; Y < 2 * Core.height(); ++Y)
                    std::memcpy(Output + Y * Stride, static_cast<const uchar*>(Mapped.pData) + qsizetype(Y) * Mapped.RowPitch, size_t(Core.width()) * 8);
                context_->Unmap(staging_.Get(), 0);
                // 드라이버가 다시 시작되면 결과가 비어 있을 수 있다.
                Check(device_->GetDeviceRemovedReason());
            }
        private:
            struct Texture { ComPtr<ID3D11Texture2D> texture_; ComPtr<ID3D11ShaderResourceView> read_; ComPtr<ID3D11UnorderedAccessView> write_; };
            Texture texture(int Side, DXGI_FORMAT Format, bool Writable)
            {
                Texture Result;
                const D3D11_TEXTURE2D_DESC Description{UINT(Side), UINT(Side), 1, 1, Format, {1, 0}, D3D11_USAGE_DEFAULT,
                    UINT(D3D11_BIND_SHADER_RESOURCE | (Writable ? D3D11_BIND_UNORDERED_ACCESS : 0)), 0, 0};
                Check(device_->CreateTexture2D(&Description, nullptr, &Result.texture_));
                Check(device_->CreateShaderResourceView(Result.texture_.Get(), nullptr, &Result.read_));
                if (Writable) Check(device_->CreateUnorderedAccessView(Result.texture_.Get(), nullptr, &Result.write_));
                return Result;
            }
            ComPtr<ID3D11Device> device_;
            ComPtr<ID3D11DeviceContext> context_;
            std::array<ComPtr<ID3D11ComputeShader>, Layers> shaders_;
            Texture input_, output_;
            std::array<Texture, 14> features_;
            ComPtr<ID3D11Texture2D> staging_;
            ComPtr<ID3D11Buffer> constants_;
        };
    }
    QList<ImageUpscaleAdapter> ImageUpscaleAdapters()
    {
        QList<ImageUpscaleAdapter> Result;
        // 시험용: 그래픽 카드가 없는 컴퓨터처럼 동작한다.
        if (qEnvironmentVariable("HC_IMAGE_UPSCALE_DEVICE") == QLatin1String("none")) return Result;
        ComPtr<IDXGIFactory6> Factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&Factory)))) return Result;
        ComPtr<IDXGIAdapter1> Adapter;
        // DirectML 은 어댑터를 IDXGIFactory::EnumAdapters 의 차례로 가리킨다.
        std::vector<LUID> Order;
        for (UINT I = 0; Factory->EnumAdapters1(I, Adapter.ReleaseAndGetAddressOf()) == S_OK; ++I) {
            DXGI_ADAPTER_DESC1 Description{};
            Adapter->GetDesc1(&Description);
            Order.push_back(Description.AdapterLuid);
        }
        QHash<QString, int> Same;
        for (UINT I = 0; Factory->EnumAdapterByGpuPreference(I, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(Adapter.ReleaseAndGetAddressOf())) == S_OK; ++I) {
            DXGI_ADAPTER_DESC1 Description{};
            if (FAILED(Adapter->GetDesc1(&Description)) || Description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            const auto At = std::find_if(Order.cbegin(), Order.cend(), [&](const LUID& Luid) {
                return Luid.LowPart == Description.AdapterLuid.LowPart && Luid.HighPart == Description.AdapterLuid.HighPart;
            });
            const auto Id = QStringLiteral("%1:%2").arg(Description.VendorId, 4, 16, QLatin1Char('0')).arg(Description.DeviceId, 4, 16, QLatin1Char('0'));
            const int Number = Same[Id]++;
            Result.append({Number ? Id + QLatin1Char(':') + QString::number(Number) : Id, QString::fromWCharArray(Description.Description),
                At == Order.cend() ? -1 : int(At - Order.cbegin()), std::shared_ptr<IDXGIAdapter1>(Adapter.Detach(), [](IDXGIAdapter1* Value) { Value->Release(); })});
        }
        return Result;
    }
    std::unique_ptr<ImageUpscaleEngine> CreateAnime4kEngine(const ImageUpscaleAdapter* Adapter)
    {
        return std::make_unique<Anime4kEngine>(Adapter ? Adapter->adapter_.get() : nullptr);
    }
}
