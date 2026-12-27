#include "stdafx.h"
#include "videoSound.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    using Microsoft::WRL::ComPtr;

    float LimitedSample(float Sample, int Volume)
    {
        float Value = Sample * (Volume * .01f);
        if (!std::isfinite(Value))
            return 0;
        if (Volume <= 100 || std::abs(Value) <= .85f)
            return std::clamp(Value, -1.f, 1.f);
        return std::copysign(.85f + .15f * std::tanh((std::abs(Value) - .85f) / .15f), Value);
    }
    namespace
    {
        ComPtr<IMMDevice> endpoint(IMMDeviceEnumerator *Devices, const QString &Id)
        {
            ComPtr<IMMDevice> Result;
            DWORD State = 0;
            if (!Id.isEmpty() && SUCCEEDED(Devices->GetDevice(Id.toStdWString().c_str(), &Result)) &&
                SUCCEEDED(Result->GetState(&State)) && State == DEVICE_STATE_ACTIVE)
                return Result;
            Devices->GetDefaultAudioEndpoint(eRender, eConsole, &Result);
            return Result;
        }
        QString deviceId(IMMDevice *Device)
        {
            LPWSTR Id = nullptr;
            if (!Device || FAILED(Device->GetId(&Id)))
                return {};
            auto Result = QString::fromWCharArray(Id);
            CoTaskMemFree(Id);
            return Result;
        }
    } // namespace
    struct VideoSound::Impl
    {
        ComPtr<IMMDeviceEnumerator> devices_;
        ComPtr<IAudioClient> client_;
        ComPtr<IAudioRenderClient> render_;
        ComPtr<IAudioClock> clock_;
        QString id_;
        HANDLE event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        UINT32 capacity_ = 0;
        UINT64 frequency_ = 0;
        int channels_ = 0, sampleRate_ = 0, track_ = -1;
        bool started_ = false;
        VideoInput *file_ = nullptr;
        Decoder decoder_;
        Graph filters_;
        AVFilterContext *source_ = nullptr, *sink_ = nullptr;
        std::deque<Frame> samples_;
        int first_ = 0;
        qint64 queued_ = 0, written_ = 0, start_ = 0, delay_ = 0, lastSample_ = 0;
        double rate_ = 1;
        ~Impl()
        {
            if (client_)
                client_->Stop();
            clock_.Reset();
            render_.Reset();
            client_.Reset();
            CloseHandle(event_);
        }
        bool init(AVFrame *F)
        {
            filters_.reset(avfilter_graph_alloc());
            if (!filters_ || F->sample_rate <= 0)
                return false;
            filters_->nb_threads = 1;
            AVChannelLayout Layout{};
            av_channel_layout_default(&Layout, F->ch_layout.nb_channels);
            char Name[128]{};
            av_channel_layout_describe(F->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC ? &Layout : &F->ch_layout, Name,
                                       sizeof(Name));
            av_channel_layout_uninit(&Layout);
            auto Args = QString("time_base=1/%1:sample_rate=%1:sample_fmt=%2:channel_layout=%3")
                            .arg(F->sample_rate)
                            .arg(QString::fromLatin1(av_get_sample_fmt_name(AVSampleFormat(F->format))),
                                 QString::fromLatin1(Name))
                            .toLatin1();
            av_channel_layout_default(&Layout, channels_);
            av_channel_layout_describe(&Layout, Name, sizeof(Name));
            av_channel_layout_uninit(&Layout);
            auto Format = QString("sample_rates=%1:sample_fmts=flt:channel_layouts=%2")
                              .arg(sampleRate_)
                              .arg(QString::fromLatin1(Name))
                              .toLatin1();
            AVFilterContext *Convert = nullptr, *Tempo = nullptr;
            auto Create = [&](AVFilterContext **Context, const char *Filter, const char *Options)
            {
                auto Type = avfilter_get_by_name(Filter);
                return Type &&
                       avfilter_graph_create_filter(Context, Type, Filter, Options, nullptr, filters_.get()) >= 0;
            };
            if (!Create(&source_, "abuffer", Args.constData()) || !Create(&Convert, "aformat", Format.constData()) ||
                !Create(&sink_, "abuffersink", nullptr) || avfilter_link(source_, 0, Convert, 0) < 0)
                return false;
            if (rate_ != 1.)
            {
                if (!Create(&Tempo, "atempo", QByteArray::number(rate_).constData()) ||
                    avfilter_link(Convert, 0, Tempo, 0) < 0)
                    return false;
                Convert = Tempo;
            }
            return avfilter_link(Convert, 0, sink_, 0) >= 0 && avfilter_graph_config(filters_.get(), nullptr) >= 0;
        }
        bool convert(AVFrame *F)
        {
            if (!filters_ && (!F || !init(F)))
                return !F;
            if (F && F->best_effort_timestamp != AV_NOPTS_VALUE)
            {
                auto Pts = file_->Ms(track_, F->best_effort_timestamp);
                F->pts = av_rescale(Pts, F->sample_rate, 1000);
            }
            if (av_buffersrc_add_frame_flags(source_, F, 0) < 0)
                return false;
            for (;;)
            {
                Frame Out(av_frame_alloc());
                int Code = av_buffersink_get_frame(sink_, Out.get());
                if (Code == AVERROR_EOF || Code == AVERROR(EAGAIN))
                    return true;
                if (Code < 0)
                    return false;
                // atempo rebases output timestamps on the first input PTS. Keep that origin
                // in media time when converting to the device's sample timeline.
                if (Out->pts == AV_NOPTS_VALUE)
                    Out->pts = written_ + queued_;
                else
                {
                    auto At = av_rescale_q(Out->pts, av_buffersink_get_time_base(sink_), {1, sampleRate_});
                    if (!origin_)
                        origin_ = At;
                    Out->pts = At - *origin_ + qRound64((*origin_ + (delay_ - start_) * sampleRate_ / 1000.) / rate_);
                }
                if (Out->pts + Out->nb_samples <= written_)
                    continue;
                queued_ += Out->nb_samples;
                samples_.push_back(std::move(Out));
            }
        }
        std::optional<qint64> origin_;
    };
    VideoSound::VideoSound() = default;
    VideoSound::~VideoSound() = default;
    bool VideoSound::Open(VideoInput &File, int Track, bool NoDevice, const QString &Endpoint)
    {
        impl_.reset();
        if (Track < 0 || NoDevice)
            return false;
        auto I = std::make_unique<Impl>();
        I->file_ = &File;
        I->track_ = Track;
        I->decoder_ = File.Decode(Track);
        ComPtr<IMMDevice> Device;
        WAVEFORMATEX *Mix = nullptr;
        if (!I->decoder_ ||
            FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&I->devices_))) ||
            !(Device = endpoint(I->devices_.Get(), Endpoint)) ||
            FAILED(Device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void **>(I->client_.GetAddressOf()))) ||
            FAILED(I->client_->GetMixFormat(&Mix)))
            return false;
        I->id_ = deviceId(Device.Get());
        I->channels_ = Mix->nChannels;
        I->sampleRate_ = Mix->nSamplesPerSec;
        bool Float = Mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
                     (Mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
                      reinterpret_cast<WAVEFORMATEXTENSIBLE *>(Mix)->SubFormat.Data1 == WAVE_FORMAT_IEEE_FLOAT);
        auto Status = I->client_->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 1000000, 0,
                                             Mix, nullptr);
        CoTaskMemFree(Mix);
        if (!Float || FAILED(Status) || FAILED(I->client_->SetEventHandle(I->event_)) ||
            FAILED(I->client_->GetBufferSize(&I->capacity_)) ||
            FAILED(I->client_->GetService(IID_PPV_ARGS(&I->render_))) ||
            FAILED(I->client_->GetService(IID_PPV_ARGS(&I->clock_))) ||
            FAILED(I->clock_->GetFrequency(&I->frequency_)) || !I->frequency_)
            return false;
        impl_ = std::move(I);
        return true;
    }
    bool VideoSound::Ready() const
    {
        return impl_ && impl_->client_;
    }
    bool VideoSound::OpenOffline(VideoInput &File, int Track, int Channels, int SampleRate)
    {
        auto I = std::make_unique<Impl>();
        I->file_ = &File;
        I->track_ = Track;
        I->channels_ = Channels;
        I->sampleRate_ = SampleRate;
        I->capacity_ = SampleRate / 10;
        I->decoder_ = File.Decode(Track);
        if (!I->decoder_)
            return false;
        impl_ = std::move(I);
        return true;
    }
    bool VideoSound::NeedsSamples() const
    {
        // The device buffer is in real time. Four video frames at 60 fps and 2x cover only
        // 33 ms, and atempo itself also needs input before it can return its first sample.
        if (!impl_)
            return false;
        if (impl_->samples_.empty())
            return true;
        const auto &Last = impl_->samples_.back();
        return Last->pts + Last->nb_samples - impl_->written_ < impl_->capacity_ + impl_->sampleRate_ / 20;
    }
    qint64 VideoSound::QueuedSamples() const
    {
        return impl_ ? impl_->queued_ : 0;
    }
    qint64 VideoSound::LastSampleMs() const
    {
        const auto &I = *impl_;
        return I.lastSample_ ? I.start_ + qRound64(I.lastSample_ * 1000. * I.rate_ / I.sampleRate_) : 0;
    }
    HANDLE VideoSound::Event() const
    {
        return impl_ ? impl_->event_ : nullptr;
    }
    void VideoSound::Pause()
    {
        if (impl_ && impl_->started_)
        {
            impl_->client_->Stop();
            impl_->started_ = false;
        }
    }
    void VideoSound::Reset(qint64 Position, double Rate, qint64 Delay)
    {
        if (!impl_)
            return;
        Pause();
        auto &I = *impl_;
        if (I.client_)
            I.client_->Reset();
        avcodec_flush_buffers(I.decoder_.get());
        I.filters_.reset();
        I.samples_.clear();
        I.first_ = 0;
        I.lastSample_ = I.queued_ = I.written_ = 0;
        I.origin_.reset();
        I.start_ = Position;
        I.rate_ = Rate;
        I.delay_ = Delay;
    }
    bool VideoSound::Feed(AVPacket *Packet)
    {
        if (!impl_)
            return true;
        auto &I = *impl_;
        auto Sent = avcodec_send_packet(I.decoder_.get(), Packet);
        if (Sent < 0)
            return Sent == AVERROR_INVALIDDATA;
        for (;;)
        {
            Frame F(av_frame_alloc());
            auto Code = avcodec_receive_frame(I.decoder_.get(), F.get());
            if (Code == AVERROR_EOF)
                return I.convert(nullptr);
            if (Code == AVERROR(EAGAIN))
                return true;
            if (Code == AVERROR_INVALIDDATA)
                return true;
            if (Code < 0 || !I.convert(F.get()))
                return false;
        }
    }
    bool VideoSound::DefaultChanged(const QString &Endpoint) const
    {
        return !Ready() || deviceId(endpoint(impl_->devices_.Get(), Endpoint).Get()) != impl_->id_;
    }
    std::optional<qint64> VideoSound::Position() const
    {
        UINT64 Pos = 0;
        if (!Ready() || !impl_->started_ || FAILED(impl_->clock_->GetPosition(&Pos, nullptr)))
            return {};
        return impl_->start_ + qRound64(Pos * 1000. * impl_->rate_ / impl_->frequency_);
    }
    bool VideoSound::Pump(const PlaybackSnapshot &State, PlaybackProbe *Probe, bool Drained)
    {
        if (!Ready())
            return true;
        auto &I = *impl_;
        UINT32 Padding = 0;
        if (FAILED(I.client_->GetCurrentPadding(&Padding)) || Padding > I.capacity_)
            return false;
        auto Count = I.capacity_ - Padding;
        if (!Count)
            return true;
        BYTE *Bytes = nullptr;
        if (FAILED(I.render_->GetBuffer(Count, &Bytes)))
            return false;
        auto Dest = reinterpret_cast<float *>(Bytes);
        std::fill_n(Dest, Count * I.channels_, 0.f);
        int Done = 0;
        while (Done < int(Count) && !I.samples_.empty())
        {
            auto &F = *I.samples_.front();
            auto Gap = F.pts + I.first_ - (I.written_ + Done);
            if (Gap > 0)
            {
                Done += int(qMin<qint64>(Count - Done, Gap));
                continue;
            }
            auto Skip = int(qMin<qint64>(-Gap, F.nb_samples - I.first_));
            I.first_ += Skip;
            int N = qMin(int(Count) - Done, F.nb_samples - I.first_);
            auto Source = reinterpret_cast<float *>(F.data[0]) + I.first_ * I.channels_;
            if (Probe && N)
            {
                auto At = I.start_ + qRound64((I.written_ + Done) * 1000. * I.rate_ / I.sampleRate_);
                Probe->lastSample_ = At + qRound64(N * 1000. * I.rate_ / I.sampleRate_);
                if (Probe->marker_ < 0)
                {
                    auto End = Source + N * I.channels_;
                    auto First = std::find_if(Source, End, [](float Sample) { return std::abs(Sample) > .05f; });
                    if (First != End)
                        Probe->marker_ =
                            At + qRound64((First - Source) / I.channels_ * 1000. * I.rate_ / I.sampleRate_);
                }
            }
            if (!State.muted_)
                for (int J = 0; J < N * I.channels_; ++J)
                    Dest[Done * I.channels_ + J] = LimitedSample(Source[J], State.volume_);
            Done += N;
            if (N)
                I.lastSample_ = I.written_ + Done;
            I.first_ += N;
            I.queued_ -= Skip + N;
            if (I.first_ == F.nb_samples)
            {
                I.samples_.pop_front();
                I.first_ = 0;
            }
        }
        if (Probe && !Drained && ((I.started_ && !Padding) || Done < int(Count)))
            ++Probe->gaps_;
        I.written_ += Count;
        if (FAILED(I.render_->ReleaseBuffer(Count, 0)))
            return false;
        if (!I.started_ && FAILED(I.client_->Start()))
            return false;
        I.started_ = true;
        return true;
    }
} // namespace hc::video
