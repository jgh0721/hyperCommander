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
#include "HyperCommanderBuiltInPlugin/HyperTag/backend/heifModule.hpp"
#include "HyperCommanderUpdater/updateProtocol.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include "hcTagManifest.hpp"
#include <QCoreApplication>
#include <QDir>
#include <mutex>
#include "UniqueLibs/media/avSupport.hpp"
#include <QScopeGuard>
#include <QFileInfo>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcFingerprint, "hc.tag.online.fingerprint")

namespace hc::tag::online
{
    namespace {
        // A concurrent LoadLibrary on the same basename would bypass dependency
        // selection. Serialize opening and use, including the fallback attempt.
        std::mutex EngineMutex;

        struct Api {
            EngineLibrary library_;
            using Context=void*;
            Context (*create_)(int)=nullptr;
            int (*start_)(Context,int,int)=nullptr;
            int (*feed_)(Context,const int16_t*,int)=nullptr;
            int (*finish_)(Context)=nullptr;
            int (*get_)(Context,char**)=nullptr;
            void (*free_)(Context)=nullptr;
            void (*dispose_)(void*)=nullptr;

            bool Bind()
            {
                const auto Module=reinterpret_cast<HMODULE>(library_.NativeModule());
                const auto Resolve=[&](auto& Function,const char* Name) {
                    Function=reinterpret_cast<std::remove_reference_t<decltype(Function)>>(GetProcAddress(Module,Name));
                    return Function!=nullptr;
                };
                const char* (*Version)()=nullptr;
                return Resolve(Version,"chromaprint_get_version") && QByteArray(Version()).startsWith("1.") &&
                    Resolve(create_,"chromaprint_new") && Resolve(start_,"chromaprint_start") &&
                    Resolve(feed_,"chromaprint_feed") && Resolve(finish_,"chromaprint_finish") &&
                    Resolve(get_,"chromaprint_get_fingerprint") && Resolve(free_,"chromaprint_free") &&
                    Resolve(dispose_,"chromaprint_dealloc");
            }
        };

        std::unique_ptr<Api> openEngine(const EngineApproval& Approval,FingerprintEngine& Status)
        {
            Status=FingerprintEngine::Unavailable;
            if (!Approval.path_.isEmpty()) {
                auto Selected=std::make_unique<Api>();
                if (Selected->library_.Load(Approval.path_,Approval.sha256_,&Approval) && Selected->Bind()) {
                    Status=FingerprintEngine::Replacement;
                    return Selected;
                }
            }
            const QDir Root(QCoreApplication::applicationDirPath());
            const auto Relative=QString::fromLatin1(layout::ChromaprintLibraries)+"/chromaprint.dll";
            const auto Path=Root.filePath(Relative);
            if constexpr (HC_VERIFY_CHROMAPRINT_SIGNATURE) try {
                const auto Inventory=update::ParseInventory(update::ReadBounded(
                    Root.filePath("product-inventory.json").toStdWString(),1048576));
                const auto Entry=std::find_if(Inventory.files_.begin(),Inventory.files_.end(),
                    [&](const auto& File){return File.path_==Relative.toStdString();});
                if (Entry==Inventory.files_.end() || Entry->hash_!=HcBuiltinChromaprintSha256) return {};
                update::VerifyProductFile(Path.toStdWString(),Entry->path_,Entry->hash_,Entry->size_);
            } catch (const std::exception&) { return {}; }
            // Verify the compiled post-signing pin again under the loader's leases.
            // Unsigned validation builds use their own generated pin too.
            auto Fixed=std::make_unique<Api>();
            if (!Fixed->library_.Load(Path,HcBuiltinChromaprintSha256) || !Fixed->Bind()) return {};
            Status=FingerprintEngine::Bundled;
            return Fixed;
        }
    }

    FingerprintEngine CheckFingerprintEngine(const EngineApproval& Approval)
    {
        std::lock_guard Lock(EngineMutex);
        FingerprintEngine Status;
        openEngine(Approval,Status);
        return Status;
    }

    QByteArray FingerprintResult::LookupFields() const
    {
        if (code_.isEmpty()) return {};
        return "duration="+QByteArray::number(duration_)+"&fingerprint="+code_.toUtf8().toPercentEncoding();
    }

    static QString calculate(const Api& Library,const QString& Path,int& Duration,std::stop_token Stop)
    {
        if (!QFileInfo(Path).isFile() || Stop.stop_requested()) return {};
        QString Error;
        if (!media::LoadRuntime(Error)) return {};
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
        auto* Fp=Library.create_(1);
        auto Close=qScopeGuard([&] {
            if (Fp) Library.free_(Fp);
            swr_free(&Resample);
            av_frame_free(&Frame);
            av_packet_free(&Packet);
            avcodec_free_context(&C);
        });
        AVChannelLayout Mono=AV_CHANNEL_LAYOUT_MONO;
        constexpr int Rate=11025;
        if (!C || !Frame || !Packet || !Fp || !Library.start_(Fp,Rate,1) ||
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
                    if (N<0 || (N && !Library.feed_(Fp,Buffer.data(),qMin(N,Remaining)))) return {};
                    Remaining-=N;
                    av_frame_unref(Frame);
                }
            }
            av_packet_unref(Packet);
        }
        char* Code=nullptr;
        if (Stop.stop_requested() || !Library.finish_(Fp) || !Library.get_(Fp,&Code) || !Code) return {};
        const auto Result=QString::fromLatin1(Code);
        Library.dispose_(Code);
        return Result;
    }

    FingerprintResult Fingerprint(const QString& Path,std::stop_token Stop)
    {
        FingerprintResult Result;
        std::lock_guard Lock(EngineMutex);
        if (Stop.stop_requested()) return Result;
        const auto Library=openEngine(EngineApproval::Current(TagEngine::Chromaprint),Result.engine_);
        if (Library) Result.code_=calculate(*Library,Path,Result.duration_,Stop);
        return Result;
    }
}
