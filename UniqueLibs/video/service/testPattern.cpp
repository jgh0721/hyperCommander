#include "stdafx.h"
#include "testPattern.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <qt_windows.h>
#include <dcomp.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <wrl/client.h>
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    using Microsoft::WRL::ComPtr;
    struct TestPattern::Impl
    {
        Surface handle_;
        ComPtr<ID3D11Device> device_;
        ComPtr<ID3D11DeviceContext> context_;
        ComPtr<IDXGISwapChain1> chain_;
        QSize size_;
    };
    TestPattern::TestPattern() = default;
    TestPattern::~TestPattern() = default;
    Surface TestPattern::Create(QSize Size, bool Warp)
    {
        if (Size.isEmpty())
        {
            impl_.reset();
            return {};
        }
        Size = Size.boundedTo({4096, 4096});
        if (impl_ && impl_->size_ == Size)
            return impl_->handle_;
        if (impl_ && SUCCEEDED(impl_->chain_->ResizeBuffers(0, Size.width(), Size.height(), DXGI_FORMAT_UNKNOWN, 0)))
        {
            impl_->size_ = Size;
            return impl_->handle_;
        }
        auto I = std::make_unique<Impl>();
        HANDLE H = nullptr;
        if (FAILED(DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, nullptr, &H)))
            return {};
        I->handle_ = Surface(H, CloseHandle);
        if (FAILED(D3D11CreateDevice(nullptr, Warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                     D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &I->device_,
                                     nullptr, &I->context_)))
            return Warp ? Surface{} : Create(Size, true);
        ComPtr<IDXGIDevice> Dxgi;
        ComPtr<IDXGIAdapter> Adapter;
        ComPtr<IDXGIFactoryMedia> Factory;
        DXGI_SWAP_CHAIN_DESC1 D{};
        D.Width = Size.width();
        D.Height = Size.height();
        D.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        D.SampleDesc.Count = 1;
        D.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        D.BufferCount = 2;
        D.Scaling = DXGI_SCALING_STRETCH;
        D.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        D.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        if (FAILED(I->device_.As(&Dxgi)) || FAILED(Dxgi->GetAdapter(&Adapter)) ||
            FAILED(Adapter->GetParent(IID_PPV_ARGS(&Factory))) ||
            FAILED(Factory->CreateSwapChainForCompositionSurfaceHandle(I->device_.Get(), H, &D, nullptr, &I->chain_)))
            return {};
        I->size_ = Size;
        impl_ = std::move(I);
        return impl_->handle_;
    }
    QImage TestPattern::Draw(qint64 Frame)
    {
        if (!impl_)
            return {};
        auto &I = *impl_;
        QImage Image(I.size_, QImage::Format_ARGB32);
        if (Image.isNull())
            return {};
        QPainter Painter(&Image);
        constexpr Qt::GlobalColor Bars[]{Qt::red, Qt::green, Qt::blue, Qt::yellow};
        for (int N = 0; N < 4; ++N)
            Painter.fillRect(N * Image.width() / 4, 0, Image.width() / 4 + 1, Image.height(), Bars[N]);
        Painter.setPen(Qt::white);
        Painter.drawText(Image.rect(), Qt::AlignCenter, QString::number(Frame));
        Painter.end();
        ComPtr<ID3D11Texture2D> Buffer;
        if (FAILED(I.chain_->GetBuffer(0, IID_PPV_ARGS(&Buffer))))
            return {};
        I.context_->UpdateSubresource(Buffer.Get(), 0, nullptr, Image.constBits(), UINT(Image.bytesPerLine()), 0);
        if (FAILED(I.chain_->Present(0, DXGI_PRESENT_DO_NOT_WAIT)))
            return {};
        return Image;
    }
} // namespace hc::video
