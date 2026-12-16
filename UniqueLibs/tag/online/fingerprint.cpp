#include "stdafx.h"
#include "fingerprint.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "UniqueLibs/components/componentManager.hpp"
#include "UniqueLibs/media/avSupport.hpp"
#include <QScopeGuard>
#include <QFileInfo>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcFingerprint, "hc.tag.online.fingerprint")

namespace hc::tag::online
{
    QString Fingerprint(const QString& Path,int& Duration,std::stop_token Stop)
    {
        Duration=0;
        components::ComponentManager Tool(components::Id::Chromaprint);
        const auto Lease=Tool.Acquire();
        if (!Lease || !QFileInfo(Path).isFile() || Stop.stop_requested()) return {};
        QString Error;
        if (!media::LoadRuntime(Error)) return {};
        const auto Module=LoadLibraryExW(Lease.executable_.toStdWString().c_str(),nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!Module) return {};
        auto Unload=qScopeGuard([&]{FreeLibrary(Module);});
        const auto Create=reinterpret_cast<void*(*)(int)>(GetProcAddress(Module,"chromaprint_new"));
        const auto Start=reinterpret_cast<int(*)(void*,int,int)>(GetProcAddress(Module,"chromaprint_start"));
        const auto Feed=reinterpret_cast<int(*)(void*,const int16_t*,int)>(GetProcAddress(Module,"chromaprint_feed"));
        const auto Finish=reinterpret_cast<int(*)(void*)>(GetProcAddress(Module,"chromaprint_finish"));
        const auto Get=reinterpret_cast<int(*)(void*,char**)>(GetProcAddress(Module,"chromaprint_get_fingerprint"));
        const auto Free=reinterpret_cast<void(*)(void*)>(GetProcAddress(Module,"chromaprint_free"));
        const auto Dispose=reinterpret_cast<void(*)(void*)>(GetProcAddress(Module,"chromaprint_dealloc"));
        if (!Create || !Start || !Feed || !Finish || !Get || !Free || !Dispose) return {};
        media::InputFile File;
        if (File.Open(Path)<0 || File.context_->duration<=0) return {};
        Duration=int(File.context_->duration/AV_TIME_BASE);
        const AVCodec* Decoder=nullptr;
        const int Audio=av_find_best_stream(File.context_,AVMEDIA_TYPE_AUDIO,-1,-1,&Decoder,0);
        if (Audio<0 || !Decoder) return {};
        auto* C=avcodec_alloc_context3(Decoder);
        auto* Frame=av_frame_alloc();
        auto* Packet=av_packet_alloc();
        SwrContext* Resample=nullptr;
        auto* Fp=Create(1);
        auto Close=qScopeGuard([&] {
            if (Fp) Free(Fp);
            swr_free(&Resample);
            av_frame_free(&Frame);
            av_packet_free(&Packet);
            avcodec_free_context(&C);
        });
        AVChannelLayout Mono=AV_CHANNEL_LAYOUT_MONO;
        constexpr int Rate=11025;
        if (!C || !Frame || !Packet || !Fp || !Start(Fp,Rate,1) ||
            avcodec_parameters_to_context(C,File.context_->streams[Audio]->codecpar)<0 ||
            avcodec_open2(C,Decoder,nullptr)<0 || swr_alloc_set_opts2(&Resample,&Mono,AV_SAMPLE_FMT_S16,Rate,
                &C->ch_layout,C->sample_fmt,C->sample_rate,0,nullptr)<0 || swr_init(Resample)<0) return {};
        int Remaining=Rate*120;
        while (Remaining>0 && !Stop.stop_requested() && av_read_frame(File.context_,Packet)>=0) {
            if (Packet->stream_index==Audio && avcodec_send_packet(C,Packet)>=0) {
                while (Remaining>0 && avcodec_receive_frame(C,Frame)>=0) {
                    const auto Count=swr_get_out_samples(Resample,Frame->nb_samples);
                    if (Count<1 || Count>Rate*4) return {};
                    QVector<int16_t> Buffer(Count);
                    auto* Output=reinterpret_cast<uint8_t*>(Buffer.data());
                    const auto N=swr_convert(Resample,&Output,Count,Frame->extended_data,Frame->nb_samples);
                    if (N<0 || (N && !Feed(Fp,Buffer.data(),qMin(N,Remaining)))) return {};
                    Remaining-=N;
                    av_frame_unref(Frame);
                }
            }
            av_packet_unref(Packet);
        }
        char* Code=nullptr;
        if (Stop.stop_requested() || !Finish(Fp) || !Get(Fp,&Code) || !Code) return {};
        const auto Result=QString::fromLatin1(Code);
        Dispose(Code);
        return Result;
    }
}
