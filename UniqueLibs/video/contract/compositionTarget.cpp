#include "stdafx.h"
#include "compositionTarget.hpp"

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
#include <wrl/client.h>
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    using Microsoft::WRL::ComPtr;
    struct CompositionTarget::Impl
    {
        Surface surface_;
        ComPtr<IDCompositionDevice> device_;
        ComPtr<IDCompositionTarget> target_;
        ComPtr<IDCompositionVisual> visual_;
        ComPtr<IUnknown> content_;
    };
    CompositionTarget::CompositionTarget() = default;
    CompositionTarget::~CompositionTarget()
    {
        Detach();
    }
    void CompositionTarget::Detach()
    {
        if (!impl_)
            return;
        impl_->target_->SetRoot(nullptr);
        impl_->device_->Commit();
        impl_.reset();
    }
    bool CompositionTarget::Attach(void *Window, Surface Handle)
    {
        Detach();
        if (!Window || !Handle)
            return false;
        auto I = std::make_unique<Impl>();
        I->surface_ = std::move(Handle);
        if (FAILED(DCompositionCreateDevice(nullptr, IID_PPV_ARGS(&I->device_))) ||
            FAILED(I->device_->CreateTargetForHwnd(static_cast<HWND>(Window), TRUE, &I->target_)) ||
            FAILED(I->device_->CreateVisual(&I->visual_)) ||
            FAILED(I->device_->CreateSurfaceFromHandle(I->surface_.get(), &I->content_)) ||
            FAILED(I->visual_->SetContent(I->content_.Get())) || FAILED(I->target_->SetRoot(I->visual_.Get())) ||
            FAILED(I->device_->Commit()))
            return false;
        impl_ = std::move(I);
        return true;
    }
} // namespace hc::video
