#include "stdafx.h"
#include "videoDisplay.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <dcomp.h>
#include <d3d11_4.h>
#include <dxgi1_3.h>
#include <wrl/client.h>
#include "videoVS.hpp"
#include "videoPS.hpp"
extern "C"
{
#include <libavutil/hwcontext_d3d11va.h>
}
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    using Microsoft::WRL::ComPtr;
    QRect VideoArea(QSize Target, const MediaInfo &Info, const PlaybackSnapshot &State)
    {
        if (Target.isEmpty())
            return {};
        double Ratio = Info.aspect_;
        switch (State.aspect_)
        {
        case Aspect::Stretch:
            return {{0, 0}, Target};
        case Aspect::Ratio16x9:
            Ratio = 16. / 9;
            break;
        case Aspect::Ratio4x3:
            Ratio = 4. / 3;
            break;
        case Aspect::Ratio21x9:
            Ratio = 21. / 9;
            break;
        default:
            break;
        }
        QSizeF Size(qMax(1., Info.size_.height() * Ratio), Info.size_.height());
        if ((Info.rotation_ + State.rotation_) % 180)
            Size.transpose();
        if (State.fit_ == Fit::Window)
            Size.scale(Target, Qt::KeepAspectRatio);
        auto Pixels = Size.toSize().expandedTo({1, 1}).boundedTo({16384, 16384});
        return {(Target.width() - Pixels.width()) / 2, (Target.height() - Pixels.height()) / 2, Pixels.width(),
                Pixels.height()};
    }
    namespace
    {
        struct Constants
        {
            float region_[4]{};
            float source_[4] = {1, 1, 0, 0};
            float matrix_[4]{};
            float chroma_[4]{};
            float field_[4]{};
        };
        struct Texture
        {
            ComPtr<ID3D11Texture2D> image_;
            ComPtr<ID3D11ShaderResourceView> rgb_, uv_;
            QSize size_;
            DXGI_FORMAT format_ = DXGI_FORMAT_UNKNOWN;
            qint64 key_ = 0;
            bool Init(ID3D11Device *Device, QSize Size, DXGI_FORMAT Format, bool Mips = false)
            {
                if (Size == size_ && Format == format_ && rgb_)
                    return true;
                *this = {};
                D3D11_TEXTURE2D_DESC Desc{};
                Desc.Width = Size.width();
                Desc.Height = Size.height();
                Desc.Format = Format;
                Desc.ArraySize = Desc.MipLevels = Desc.SampleDesc.Count = 1;
                Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                if (Format == DXGI_FORMAT_B8G8R8A8_UNORM)
                    Desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
                if (Mips)
                {
                    Desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
                    Desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
                    Desc.MipLevels = 0;
                }
                if (FAILED(Device->CreateTexture2D(&Desc, nullptr, &image_)))
                    return false;
                D3D11_SHADER_RESOURCE_VIEW_DESC View{};
                View.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                View.Texture2D.MipLevels = Mips ? UINT(-1) : 1;
                View.Format = Format;
                if (Format == DXGI_FORMAT_P010 || Format == DXGI_FORMAT_NV12)
                {
                    View.Format = Format == DXGI_FORMAT_P010 ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
                    if (FAILED(Device->CreateShaderResourceView(image_.Get(), &View, &uv_)))
                        return false;
                    View.Format = Format == DXGI_FORMAT_P010 ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
                }
                if (FAILED(Device->CreateShaderResourceView(image_.Get(), &View, &rgb_)))
                    return false;
                size_ = Size;
                format_ = Format;
                return true;
            }
        };
        bool bt2020(const AVFrame *F)
        {
            return F->colorspace == AVCOL_SPC_BT2020_NCL || F->colorspace == AVCOL_SPC_BT2020_CL ||
                   F->color_primaries == AVCOL_PRI_BT2020;
        }
        bool bt709(const AVFrame *F)
        {
            return F->colorspace == AVCOL_SPC_BT709 || (F->colorspace == AVCOL_SPC_UNSPECIFIED && F->height > 576);
        }
    } // namespace
    struct VideoDisplay::Impl
    {
        ComPtr<ID3D11Device> device_;
        ComPtr<ID3D11DeviceContext> context_;
        ComPtr<ID3D11VideoDevice> video_;
        ComPtr<ID3D11VideoContext1> processorContext_;
        ComPtr<ID3D11VideoProcessorEnumerator> enumerator_;
        ComPtr<ID3D11VideoProcessor> processor_;
        ComPtr<ID3D11VideoProcessorOutputView> output_;
        QSize processSize_, size_;
        int fields_ = -1;
        // output_ owns a view into a particular texture, even when a later upload
        // happens to use the same dimensions and DXGI format.
        ComPtr<ID3D11Texture2D> processorTarget_;
        ComPtr<IDXGISwapChain1> chain_;
        Surface handle_;
        DeviceRef hw_;
        HRESULT present_ = S_OK;
        ComPtr<ID3D11VertexShader> vertex_;
        ComPtr<ID3D11PixelShader> pixel_;
        ComPtr<ID3D11SamplerState> sampler_;
        ComPtr<ID3D11BlendState> blend_;
        ComPtr<ID3D11Buffer> params_;
        Texture picture_, u_, v_, reduced_, pipShade_;
        int field_ = 0;
        std::vector<Texture> overlays_;
        SwsContext *sws_ = nullptr;
        ~Impl() { sws_freeContext(sws_); }
        bool process(AVFrame *F, ID3D11Texture2D *Input, QSize Size)
        {
            if (!video_ || !processorContext_ || bt2020(F))
                return false;
            auto Field = (F->flags & AV_FRAME_FLAG_INTERLACED)
                             ? ((F->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST)
                                    ? D3D11_VIDEO_FRAME_FORMAT_INTERLACED_TOP_FIELD_FIRST
                                    : D3D11_VIDEO_FRAME_FORMAT_INTERLACED_BOTTOM_FIELD_FIRST)
                             : D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
            if (!processor_ || processorTarget_.Get() != picture_.image_.Get() || processSize_ != Size ||
                fields_ != Field || picture_.format_ != DXGI_FORMAT_B8G8R8A8_UNORM)
            {
                processor_.Reset();
                output_.Reset();
                enumerator_.Reset();
                D3D11_VIDEO_PROCESSOR_CONTENT_DESC Desc{};
                Desc.InputFrameFormat = Field;
                Desc.InputWidth = Desc.OutputWidth = Size.width();
                Desc.InputHeight = Desc.OutputHeight = Size.height();
                Desc.InputFrameRate = {Field == D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE ? 60000u : 30000u, 1001};
                Desc.OutputFrameRate = {60000, 1001};
                Desc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
                if (FAILED(video_->CreateVideoProcessorEnumerator(&Desc, &enumerator_)))
                    return false;
                UINT Index = 0;
                if (Field != D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE)
                {
                    D3D11_VIDEO_PROCESSOR_CAPS Caps{};
                    enumerator_->GetVideoProcessorCaps(&Caps);
                    int Best = 0;
                    for (UINT I = 0; I < Caps.RateConversionCapsCount; ++I)
                    {
                        D3D11_VIDEO_PROCESSOR_RATE_CONVERSION_CAPS Rate{};
                        if (FAILED(enumerator_->GetVideoProcessorRateConversionCaps(I, &Rate)))
                            continue;
                        auto Mask = Rate.ProcessorCaps;
                        int Score = (Mask & D3D11_VIDEO_PROCESSOR_PROCESSOR_CAPS_DEINTERLACE_MOTION_COMPENSATION) ? 3
                                    : (Mask & D3D11_VIDEO_PROCESSOR_PROCESSOR_CAPS_DEINTERLACE_ADAPTIVE)          ? 2
                                    : (Mask & D3D11_VIDEO_PROCESSOR_PROCESSOR_CAPS_DEINTERLACE_BOB)               ? 1
                                                                                                                  : 0;
                        if (Score > Best)
                        {
                            Best = Score;
                            Index = I;
                        }
                    }
                    if (!Best)
                        return false;
                }
                D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC View{};
                View.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
                if (!picture_.Init(device_.Get(), Size, DXGI_FORMAT_B8G8R8A8_UNORM) ||
                    FAILED(video_->CreateVideoProcessorOutputView(picture_.image_.Get(), enumerator_.Get(), &View,
                                                                  &output_)) ||
                    FAILED(video_->CreateVideoProcessor(enumerator_.Get(), Index, &processor_)))
                    return false;
                processorTarget_ = picture_.image_;
                fields_ = Field;
                processSize_ = Size;
                processorContext_->VideoProcessorSetStreamAutoProcessingMode(processor_.Get(), 0, FALSE);
                processorContext_->VideoProcessorSetStreamFrameFormat(processor_.Get(), 0, Field);
                processorContext_->VideoProcessorSetOutputColorSpace1(processor_.Get(),
                                                                      DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
            }
            bool Full = F->color_range == AVCOL_RANGE_JPEG;
            auto Space =
                bt709(F)
                    ? (Full ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709)
                    : (Full ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601 : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601);
            processorContext_->VideoProcessorSetStreamColorSpace1(processor_.Get(), 0, Space);
            RECT Rect{0, 0, F->width, F->height};
            processorContext_->VideoProcessorSetStreamSourceRect(processor_.Get(), 0, TRUE, &Rect);
            D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC View{};
            View.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
            View.Texture2D.ArraySlice = UINT(uintptr_t(F->data[1]));
            ComPtr<ID3D11VideoProcessorInputView> Source;
            if (FAILED(video_->CreateVideoProcessorInputView(Input, enumerator_.Get(), &View, &Source)))
                return false;
            D3D11_VIDEO_PROCESSOR_STREAM Stream{};
            Stream.Enable = TRUE;
            Stream.InputFrameOrField = field_;
            Stream.pInputSurface = Source.Get();
            return SUCCEEDED(processorContext_->VideoProcessorBlt(processor_.Get(), output_.Get(), field_, 1, &Stream));
        }
        void matrix(const AVFrame *F, Constants &C, int Depth, int Shift, bool Separate)
        {
            bool Full = F->color_range == AVCOL_RANGE_JPEG;
            float Codes = Depth > 8 ? 65535.f : 255.f;
            float Scale = Codes / (1 << (Depth - 8 + Shift));
            float Range = Codes / float(((1 << Depth) - 1) << Shift);
            C.chroma_[3] = Separate ? 2.f : 1.f;
            C.matrix_[0] = bt2020(F) ? .2627f : bt709(F) ? .2126f : .299f;
            C.matrix_[1] = bt2020(F) ? .0593f : bt709(F) ? .0722f : .114f;
            C.matrix_[2] = Full ? 0.f : 16.f / Scale;
            C.matrix_[3] = Full ? Range : Scale / 219;
            C.chroma_[0] = 128.f / Scale;
            C.chroma_[1] = Full ? Range : Scale / 224;
        }
        bool upload(AVFrame *F, Constants &C)
        {
            QSize Size(F->width, F->height);
            C.source_[3] = F->color_trc == AVCOL_TRC_SMPTE2084      ? 1.f
                           : F->color_trc == AVCOL_TRC_ARIB_STD_B67 ? 2.f
                                                                    : 0.f;
            C.chroma_[2] = bt2020(F) ? 1.f : 0.f;
            Frame Cpu;
            if (F->format == AV_PIX_FMT_D3D11)
            {
                auto Input = reinterpret_cast<ID3D11Texture2D *>(F->data[0]);
                if (!C.source_[3] && process(F, Input, Size))
                    return true;
                D3D11_TEXTURE2D_DESC D{};
                Input->GetDesc(&D);
                if ((D.Format == DXGI_FORMAT_P010 || D.Format == DXGI_FORMAT_NV12) &&
                    picture_.Init(device_.Get(), {int(D.Width), int(D.Height)}, D.Format))
                {
                    context_->CopySubresourceRegion(picture_.image_.Get(), 0, 0, 0, 0, Input,
                                                    UINT(uintptr_t(F->data[1])), nullptr);
                    C.source_[0] = float(F->width) / D.Width;
                    C.source_[1] = float(F->height) / D.Height;
                    bool P010 = D.Format == DXGI_FORMAT_P010;
                    matrix(F, C, P010 ? 10 : 8, P010 ? 6 : 0, false);
                    if (F->flags & AV_FRAME_FLAG_INTERLACED)
                    {
                        C.field_[0] = float(D.Height);
                        C.field_[1] = float(field_ ^ !(F->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST));
                    }
                    return true;
                }
                Cpu.reset(av_frame_alloc());
                if (av_hwframe_transfer_data(Cpu.get(), F, 0) < 0 || av_frame_copy_props(Cpu.get(), F) < 0)
                    return false;
                F = Cpu.get();
            }
            auto Desc = av_pix_fmt_desc_get(AVPixelFormat(F->format));
            if (!Desc)
                return false;
            int Depth = Desc->comp[0].depth;
            if (Desc->nb_components == 3 && (Desc->flags & AV_PIX_FMT_FLAG_PLANAR) &&
                !(Desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_BE | AV_PIX_FMT_FLAG_FLOAT)) && Depth >= 8 &&
                Depth <= 16 && Desc->comp[1].plane == 1 && Desc->comp[2].plane == 2 && F->linesize[0] > 0 &&
                F->linesize[1] > 0 && F->linesize[2] > 0)
            {
                auto Format = Depth == 8 ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R16_UNORM;
                QSize Chroma(AV_CEIL_RSHIFT(F->width, Desc->log2_chroma_w),
                             AV_CEIL_RSHIFT(F->height, Desc->log2_chroma_h));
                if (!picture_.Init(device_.Get(), Size, Format) || !u_.Init(device_.Get(), Chroma, Format) ||
                    !v_.Init(device_.Get(), Chroma, Format))
                    return false;
                Texture *Planes[] = {&picture_, &u_, &v_};
                for (int I = 0; I < 3; ++I)
                    context_->UpdateSubresource(Planes[I]->image_.Get(), 0, nullptr, F->data[I], F->linesize[I], 0);
                matrix(F, C, Depth, Desc->comp[0].shift, true);
                return true;
            }
            bool Wide = Depth > 8 || C.source_[3] != 0;
            auto Target = Wide ? AV_PIX_FMT_RGBA64LE : AV_PIX_FMT_BGRA;
            sws_ = sws_getCachedContext(sws_, F->width, F->height, AVPixelFormat(F->format), F->width, F->height,
                                        Target, SWS_BILINEAR, nullptr, nullptr, nullptr);
            if (!sws_ ||
                !picture_.Init(device_.Get(), Size, Wide ? DXGI_FORMAT_R16G16B16A16_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM))
                return false;
            auto Table = sws_getCoefficients(bt2020(F) ? SWS_CS_BT2020 : bt709(F) ? SWS_CS_ITU709 : SWS_CS_ITU601);
            sws_setColorspaceDetails(sws_, Table, F->color_range == AVCOL_RANGE_JPEG, Table, 1, 0, 1 << 16, 1 << 16);
            Frame Pixels(av_frame_alloc());
            Pixels->format = Target;
            Pixels->width = F->width;
            Pixels->height = F->height;
            if (av_frame_get_buffer(Pixels.get(), 32) < 0 ||
                sws_scale(sws_, F->data, F->linesize, 0, F->height, Pixels->data, Pixels->linesize) < 0)
                return false;
            context_->UpdateSubresource(picture_.image_.Get(), 0, nullptr, Pixels->data[0], Pixels->linesize[0], 0);
            return true;
        }
        void draw(Texture &T, QRect Area, Constants C)
        {
            C.region_[0] = float(Area.x()) / size_.width();
            C.region_[1] = float(Area.y()) / size_.height();
            C.region_[2] = float(Area.width()) / size_.width();
            C.region_[3] = float(Area.height()) / size_.height();
            context_->UpdateSubresource(params_.Get(), 0, nullptr, &C, 0, 0);
            bool Planar = C.chroma_[3] == 2;
            ID3D11ShaderResourceView *Views[] = {T.rgb_.Get(), Planar ? u_.rgb_.Get() : T.uv_.Get(),
                                                 Planar ? v_.rgb_.Get() : nullptr};
            context_->PSSetShaderResources(0, 3, Views);
            context_->Draw(4, 0);
            ID3D11ShaderResourceView *Empty[3]{};
            context_->PSSetShaderResources(0, 3, Empty);
        }
        QImage readBack(ID3D11Texture2D *Target)
        {
            D3D11_TEXTURE2D_DESC D{};
            Target->GetDesc(&D);
            D.Usage = D3D11_USAGE_STAGING;
            D.BindFlags = D.MiscFlags = 0;
            D.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> Staging;
            if (FAILED(device_->CreateTexture2D(&D, nullptr, &Staging)))
                return {};
            context_->CopyResource(Staging.Get(), Target);
            D3D11_MAPPED_SUBRESOURCE Map{};
            if (FAILED(context_->Map(Staging.Get(), 0, D3D11_MAP_READ, 0, &Map)))
                return {};
            auto Image = QImage(static_cast<uchar *>(Map.pData), int(D.Width), int(D.Height), Map.RowPitch,
                                QImage::Format_RGB32).copy();
            context_->Unmap(Staging.Get(), 0);
            return Image;
        }
        // Composite the PIP shade behind the subtitles. The same 1D gradient fits every viewport.
        void shadePip()
        {
            if (!pipShade_.rgb_)
            {
                constexpr int Height = 256;
                if (!pipShade_.Init(device_.Get(), {1, Height}, DXGI_FORMAT_B8G8R8A8_UNORM))
                    return;
                QRgb Pixels[Height];
                for (int Y = 0; Y < Height; ++Y)
                {
                    const auto T = (Y + .5) / Height;
                    const auto Alpha = 46 + 112 * qMax(0., 1 - T / .34) + 143 * qMax(0., (T - .6) / .4);
                    Pixels[Y] = qRgba(0, 0, 0, qRound(Alpha));
                }
                context_->UpdateSubresource(pipShade_.image_.Get(), 0, nullptr, Pixels, sizeof(QRgb), 0);
            }
            draw(pipShade_, {{0, 0}, size_}, {});
        }
        bool render(ID3D11Texture2D *Target, AVFrame *F, QRect Area, int Rotation, const QList<SubtitleLayer> &Layers,
                    bool PipShade = false)
        {
            ComPtr<ID3D11RenderTargetView> View;
            Constants C;
            C.source_[2] = float(Rotation / 90);
            if (FAILED(device_->CreateRenderTargetView(Target, nullptr, &View)) || !upload(F, C))
                return false;
            const float Stage[] = {15.f / 255, 15.f / 255, 13.f / 255, 1};
            context_->ClearRenderTargetView(View.Get(), Stage);
            context_->OMSetRenderTargets(1, View.GetAddressOf(), nullptr);
            D3D11_VIEWPORT Viewport{0, 0, float(size_.width()), float(size_.height()), 0, 1};
            context_->RSSetViewports(1, &Viewport);
            context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            context_->VSSetShader(vertex_.Get(), nullptr, 0);
            context_->PSSetShader(pixel_.Get(), nullptr, 0);
            context_->VSSetConstantBuffers(0, 1, params_.GetAddressOf());
            context_->PSSetConstantBuffers(0, 1, params_.GetAddressOf());
            context_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
            context_->OMSetBlendState(nullptr, nullptr, UINT_MAX);
            auto Destination = Rotation % 180 ? Area.size().transposed() : Area.size();
            bool Reduce = F->width * 2 > Destination.width() * 3 || F->height * 2 > Destination.height() * 3;
            if (Reduce)
            {
                // Resolve the YUV and transfer function once. The mip chain contains only
                // the picture, so subtitles remain at output resolution even for HDR video.
                QSize Base(F->width, F->height);
                if (F->width >= 2 * Destination.width())
                    Base.setWidth((F->width + 1) / 2);
                if (F->height >= 2 * Destination.height())
                    Base.setHeight((F->height + 1) / 2);
                ComPtr<ID3D11RenderTargetView> Level;
                if (!reduced_.Init(device_.Get(), Base, DXGI_FORMAT_B8G8R8A8_UNORM, true) ||
                    FAILED(device_->CreateRenderTargetView(reduced_.image_.Get(), nullptr, &Level)))
                    return false;
                context_->OMSetRenderTargets(1, Level.GetAddressOf(), nullptr);
                D3D11_VIEWPORT Temp{0, 0, float(Base.width()), float(Base.height()), 0, 1};
                context_->RSSetViewports(1, &Temp);
                C.source_[2] = 0;
                draw(picture_, QRect(QPoint{}, size_), C);
                context_->OMSetRenderTargets(1, View.GetAddressOf(), nullptr);
                context_->RSSetViewports(1, &Viewport);
                context_->GenerateMips(reduced_.rgb_.Get());
                Constants Copy;
                Copy.source_[2] = float(Rotation / 90);
                draw(reduced_, Area, Copy);
            }
            else
                draw(picture_, Area, C);
            context_->OMSetBlendState(blend_.Get(), nullptr, UINT_MAX);
            if (PipShade)
                shadePip();
            overlays_.resize(Layers.size());
            for (int I = 0; I < Layers.size(); ++I)
            {
                const auto &Layer = Layers[I];
                auto &T = overlays_[I];
                const QImage &Image = Layer.pixels_;
                if (Image.isNull() || !T.Init(device_.Get(), Image.size(), DXGI_FORMAT_B8G8R8A8_UNORM))
                    continue;
                if (Image.cacheKey() != T.key_)
                {
                    context_->UpdateSubresource(T.image_.Get(), 0, nullptr, Image.constBits(),
                                                UINT(Image.bytesPerLine()), 0);
                    T.key_ = Image.cacheKey();
                }
                draw(T, {Area.topLeft() + Layer.origin_, Image.size()}, {});
            }
            context_->OMSetRenderTargets(0, nullptr, nullptr);
            return true;
        }
    };
    VideoDisplay::VideoDisplay() = default;
    VideoDisplay::~VideoDisplay() = default;
    bool VideoDisplay::Init(bool Warp)
    {
        if (impl_)
            return true;
        auto I = std::make_unique<Impl>();
        if (FAILED(D3D11CreateDevice(nullptr, Warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                     D3D11_CREATE_DEVICE_BGRA_SUPPORT | (Warp ? 0 : D3D11_CREATE_DEVICE_VIDEO_SUPPORT),
                                     nullptr, 0, D3D11_SDK_VERSION, &I->device_, nullptr, &I->context_)))
            return !Warp && Init(true);
        auto D = I->device_.Get();
        if (!Warp)
        {
            I->device_.As(&I->video_);
            I->context_.As(&I->processorContext_);
            ComPtr<ID3D11Multithread> Multi;
            if (SUCCEEDED(I->context_.As(&Multi)))
                Multi->SetMultithreadProtected(TRUE);
        }
        D3D11_BUFFER_DESC Buffer{};
        Buffer.ByteWidth = sizeof(Constants);
        Buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SAMPLER_DESC Sampler{};
        Sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        Sampler.AddressU = Sampler.AddressV = Sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        Sampler.MaxLOD = D3D11_FLOAT32_MAX;
        D3D11_BLEND_DESC Blend{};
        auto &B = Blend.RenderTarget[0];
        B.BlendEnable = TRUE;
        B.SrcBlend = B.SrcBlendAlpha = D3D11_BLEND_ONE;
        B.DestBlend = B.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        B.BlendOp = B.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        B.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        if (FAILED(D->CreateVertexShader(VideoVS, sizeof(VideoVS), nullptr, &I->vertex_)) ||
            FAILED(D->CreatePixelShader(VideoPS, sizeof(VideoPS), nullptr, &I->pixel_)) ||
            FAILED(D->CreateBuffer(&Buffer, nullptr, &I->params_)) ||
            FAILED(D->CreateSamplerState(&Sampler, &I->sampler_)) || FAILED(D->CreateBlendState(&Blend, &I->blend_)))
            return !Warp && Init(true);
        impl_ = std::move(I);
        return true;
    }
    AVBufferRef *VideoDisplay::Hardware()
    {
        auto &I = *impl_;
        if (!I.video_)
            return nullptr;
        if (!I.hw_)
        {
            DeviceRef Ref(av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA));
            if (!Ref)
                return nullptr;
            auto Context = reinterpret_cast<AVHWDeviceContext *>(Ref->data);
            auto Hw = static_cast<AVD3D11VADeviceContext *>(Context->hwctx);
            Hw->device = I.device_.Get();
            Hw->device->AddRef();
            if (av_hwdevice_ctx_init(Ref.get()) < 0)
                return nullptr;
            I.hw_ = std::move(Ref);
        }
        return I.hw_.get();
    }
    Surface VideoDisplay::Resize(QSize Size)
    {
        auto &I = *impl_;
        if (Size.isEmpty())
            return {};
        if (I.chain_ && I.size_ == Size)
            return I.handle_;
        I.size_ = Size;
        if (I.chain_ && SUCCEEDED(I.chain_->ResizeBuffers(0, Size.width(), Size.height(), DXGI_FORMAT_UNKNOWN, 0)))
            return I.handle_;
        I.chain_.Reset();
        HANDLE H = nullptr;
        if (FAILED(DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, nullptr, &H)))
            return {};
        I.handle_ = Surface(H, CloseHandle);
        ComPtr<IDXGIDevice> Dxgi;
        ComPtr<IDXGIAdapter> Adapter;
        ComPtr<IDXGIFactoryMedia> Factory;
        DXGI_SWAP_CHAIN_DESC1 D{};
        D.Width = Size.width();
        D.Height = Size.height();
        D.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        D.SampleDesc.Count = 1;
        D.BufferCount = 3;
        D.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        D.Scaling = DXGI_SCALING_STRETCH;
        D.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        D.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        if (FAILED(I.device_.As(&Dxgi)) || FAILED(Dxgi->GetAdapter(&Adapter)) ||
            FAILED(Adapter->GetParent(IID_PPV_ARGS(&Factory))) ||
            FAILED(Factory->CreateSwapChainForCompositionSurfaceHandle(I.device_.Get(), H, &D, nullptr, &I.chain_)))
            return {};
        return I.handle_;
    }
    bool VideoDisplay::Present(AVFrame *F, QRect Area, int Rotation, const QList<SubtitleLayer> &Layers,
                               bool PipShade, int Field, PlaybackProbe *Probe)
    {
        auto &I = *impl_;
        I.field_ = Field;
        ComPtr<ID3D11Texture2D> Buffer;
        if (!I.chain_ || FAILED(I.chain_->GetBuffer(0, IID_PPV_ARGS(&Buffer))) ||
            !I.render(Buffer.Get(), F, Area, Rotation, Layers, PipShade))
            return false;
        int Pixel = -1;
        QSize BufferSize;
        if (Probe && Probe->readPixel_)
        {
            D3D11_TEXTURE2D_DESC D{};
            Buffer->GetDesc(&D);
            BufferSize = QSize(int(D.Width), int(D.Height));
            D.Width = D.Height = 1;
            D.Usage = D3D11_USAGE_STAGING;
            D.BindFlags = D.MiscFlags = 0;
            D.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> Stage;
            if (SUCCEEDED(I.device_->CreateTexture2D(&D, nullptr, &Stage)))
            {
                UINT X = I.size_.width() / 2, Y = I.size_.height() / 2;
                D3D11_BOX Box{X, Y, 0, X + 1, Y + 1, 1};
                I.context_->CopySubresourceRegion(Stage.Get(), 0, 0, 0, 0, Buffer.Get(), 0, &Box);
                D3D11_MAPPED_SUBRESOURCE Map{};
                if (SUCCEEDED(I.context_->Map(Stage.Get(), 0, D3D11_MAP_READ, 0, &Map)))
                {
                    Pixel = static_cast<uchar *>(Map.pData)[2];
                    I.context_->Unmap(Stage.Get(), 0);
                }
            }
        }
        const auto Frame = Probe && Probe->readFrame_ ? I.readBack(Buffer.Get()) : QImage{};
        if (Probe && Probe->rejectPresents_ > 0)
        {
            --Probe->rejectPresents_;
            I.present_ = DXGI_ERROR_WAS_STILL_DRAWING;
        }
        else
            I.present_ = I.chain_->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
        if (Probe)
        {
            if (I.present_ == DXGI_ERROR_WAS_STILL_DRAWING)
                ++Probe->busy_;
            if (SUCCEEDED(I.present_))
            {
                if (F->format == AV_PIX_FMT_D3D11 && I.processor_ && I.picture_.format_ == DXGI_FORMAT_B8G8R8A8_UNORM)
                    ++Probe->vp_;
                if (Probe->presented_)
                    Probe->presented_(Area, Layers, Frame);
                Probe->pixel_ = Pixel;
                if (Probe->readPixel_)
                    Probe->presentedSize_ = BufferSize;
            }
            ++Probe->presents_;
        }
        return SUCCEEDED(I.present_);
    }
    bool VideoDisplay::Busy() const { return impl_ && impl_->present_ == DXGI_ERROR_WAS_STILL_DRAWING; }
    bool VideoDisplay::Lost() const
    {
        if (!impl_)
            return false;
        auto Error = impl_->present_;
        return Error == DXGI_ERROR_DEVICE_REMOVED || Error == DXGI_ERROR_DEVICE_RESET ||
               Error == DXGI_ERROR_DEVICE_HUNG || FAILED(impl_->device_->GetDeviceRemovedReason());
    }
    QImage VideoDisplay::Capture(AVFrame *F, QSize Size, int Rotation, const QList<SubtitleLayer> &Layers,
                                 PlaybackProbe *Probe)
    {
        auto &I = *impl_;
        if (Probe && Probe->loseExport_ > 0)
        {
            --Probe->loseExport_;
            I.present_ = DXGI_ERROR_DEVICE_REMOVED;
        }
        if (Lost())
            return {};
        I.size_ = Size;
        D3D11_TEXTURE2D_DESC D{};
        D.Width = Size.width();
        D.Height = Size.height();
        D.MipLevels = D.ArraySize = D.SampleDesc.Count = 1;
        D.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        D.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> Target;
        if (FAILED(I.device_->CreateTexture2D(&D, nullptr, &Target)) ||
            !I.render(Target.Get(), F, {{0, 0}, Size}, Rotation, Layers))
            return {};
        return I.readBack(Target.Get());
    }
} // namespace hc::video
