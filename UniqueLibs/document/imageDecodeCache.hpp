#pragma once
#include "imagePerformance.hpp"
#include <QBuffer>
#include <QCache>
#include "../../commonLibs/Qt/sha256.hpp"
#include <QFile>
#include <QImageReader>
#include <QMutex>
#include <QMutexLocker>
#include <QHash>
#include <QWaitCondition>
#include <QScopeGuard>
#include <atomic>
#include "imageJpegStructure.hpp"
#include "imageResolution.hpp"
#include "imagePartialDecoder.hpp"
#include <QtConcurrent>
#include <optional>
#include <memory>
#include <stop_token>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <io.h>
namespace hc::document
{
    struct CachedImageInput { QByteArray bytes_,hash_,signature_;QImage image_;QSize originalSize_; };
    class ImageDecodeCache
    {
        struct PrefetchJob
        {
            std::atomic_bool claimed_{false};
            std::atomic_uint foreground_{0}, previews_{0};
            using Publish = std::function<void(QImage)>;
            QImage preview_; // Protected by State::mutex_, never stored in items_.
            std::function<void(std::stop_token,std::chrono::steady_clock::time_point,const Publish&)> work_;
        };
        struct State
        {
            QMutex mutex_;
            QCache<QString,CachedImageInput> items_{256*1024};
            QHash<QString,std::shared_ptr<PrefetchJob>> pending_;
            QWaitCondition finished_;
        };
        static std::shared_ptr<State> state(){static auto Value=std::make_shared<State>();return Value;}
      public:
        static QByteArray Signature(QFile& File)
        {
            if(File.handle()<0)return {};
            const auto Handle=reinterpret_cast<HANDLE>(_get_osfhandle(File.handle()));
            BY_HANDLE_FILE_INFORMATION Info{};FILE_BASIC_INFO Basic{};
            if(Handle==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(Handle,&Info)||
                !GetFileInformationByHandleEx(Handle,FileBasicInfo,&Basic,sizeof(Basic))||!Basic.ChangeTime.QuadPart||
                (!Info.nFileIndexHigh&&!Info.nFileIndexLow))return {};
            // ChangeTime also detects an overwrite whose size and LastWriteTime
            // were restored. A missing reliable revision disables reuse, not loading.
            return QByteArray::number(Info.dwVolumeSerialNumber)+":"+QByteArray::number(Info.nFileIndexHigh)+":"+
                QByteArray::number(Info.nFileIndexLow)+":"+QByteArray::number(Basic.ChangeTime.QuadPart)+":"+
                QByteArray::number(Basic.LastWriteTime.QuadPart)+":"+QByteArray::number(Info.nFileSizeHigh)+":"+QByteArray::number(Info.nFileSizeLow);
        }
        static std::optional<CachedImageInput> Find(const QString& Path)
        {
            const auto S=state();{QMutexLocker Guard(&S->mutex_);const auto* Item=S->items_.object(Path);if(!Item||Item->signature_.isEmpty())return {};}
            QFile File(Path);if(!File.open(QIODevice::ReadOnly))return {};
            const auto Revision=Signature(File);if(Revision.isEmpty())return {};
            QMutexLocker Guard(&S->mutex_);const auto* Item=S->items_.object(Path);
            if(!Item||Item->signature_.isEmpty())return {};
            if(Item->signature_!=Revision){S->items_.remove(Path);return {};}
            ImageTraceSpan Trace("image.cache-hit",Path);return *Item;
        }
        // An explicit open can execute a queued job itself, even when the
        // speculative pool is saturated. Running jobs keep one decoder.
        static std::optional<CachedImageInput> JoinPrefetch(const QString& Path, std::stop_token Stop,
            std::chrono::steady_clock::time_point Deadline, const PrefetchJob::Publish& Preview = {})
        {
            const auto S=state();
            std::shared_ptr<PrefetchJob> Job;
            {
                QMutexLocker Guard(&S->mutex_);
                Job=S->pending_.value(Path);
                if (Stop.stop_requested() || std::chrono::steady_clock::now() >= Deadline) return {};
                if(!Job){Guard.unlock();return Find(Path); }
                ++Job->foreground_;
                if (Preview) ++Job->previews_;
            }
            // Do not keep a cancelled navigation alive on a slow share. Other
            // waiters may still need the same job or its progressive frames.
            const auto Release = qScopeGuard([&] {
                if (Preview) --Job->previews_;
                --Job->foreground_;
            });
            if (!Job->claimed_.exchange(true)) Job->work_(Stop,Deadline,Preview);
            else {
                QMutexLocker Guard(&S->mutex_);
                // A running SMB read can outlive the caller. Deliver only on the
                // waiting thread, without retaining its callback in the job.
                qint64 Last = 0;
                while (S->pending_.value(Path)==Job && !Stop.stop_requested()
                    && std::chrono::steady_clock::now()<Deadline) {
                    if (Preview && !Job->preview_.isNull() && Job->preview_.cacheKey() != Last) {
                        auto Image = Job->preview_;
                        Last = Image.cacheKey();
                        Guard.unlock();
                        Preview(std::move(Image));
                        Guard.relock();
                    } else S->finished_.wait(&S->mutex_,20);
                }
            }
            if (Stop.stop_requested() || std::chrono::steady_clock::now() >= Deadline) return {};
            return Find(Path);
        }
        static void Remember(const QString& Path,CachedImageInput Input)
        {
            if(Input.image_.isNull())return;
            const auto Cost=(Input.image_.sizeInBytes()+Input.bytes_.size()+1023)/1024;
            const auto S=state();QMutexLocker Guard(&S->mutex_);
            if(Cost>S->items_.maxCost())return;
            S->items_.insert(Path,new CachedImageInput(std::move(Input)),int(Cost));
        }
        static void Clear(){const auto S=state();QMutexLocker Guard(&S->mutex_);S->items_.clear();}
        static QImage FindDecoded(const QString& Path,const QByteArray& Digest)
        {
            const auto S=state();QMutexLocker Guard(&S->mutex_);const auto* Item=S->items_.object(Path);
            if(!Item||Item->hash_!=Digest||Item->originalSize_.isValid())return {};
            ImageTraceSpan Trace("image.cache-hash-hit",Path);return Item->image_;
        }
        static int CostKiB(){const auto S=state();QMutexLocker Guard(&S->mutex_);return S->items_.totalCost();}
        static void Prefetch(const QStringList& Paths,std::stop_token Stop,QThreadPool* Pool,QSize Bounds={})
        {
            const auto S=state();
            for(const auto& Path:Paths){
                auto Job=std::make_shared<PrefetchJob>();
                Job->work_=[Path,S,Stop,Bounds,Owner=Job.get()](std::stop_token ExplicitStop,std::chrono::steady_clock::time_point Deadline, const PrefetchJob::Publish& Direct){
                    const auto Cancelled=[&]{return ExplicitStop.stop_requested() || std::chrono::steady_clock::now()>=Deadline || (Stop.stop_requested() && !Owner->foreground_.load());};
                    try{
                        if(!Cancelled()){
                            ImageTraceSpan Trace("image.prefetch",Path);QFile File(Path);
                            if(File.open(QIODevice::ReadOnly)){
                                CachedImageInput Input;Input.signature_=Signature(File);
                                // This is a speculative cache budget; explicit opens
                                // retain their existing unrestricted image path.
                                if(!Input.signature_.isEmpty()&&File.size()<=64*1024*1024){
                                    hc::crypto::Sha256 Hash;
                                    ImagePartialDecoder Decoder(Bounds.isEmpty() ? QSize(1024,1024) : Bounds.boundedTo({4096,4096}));
                                    const auto Publish = [&](QImage Image) {
                                        {
                                            QMutexLocker Guard(&S->mutex_);
                                            Owner->preview_ = Image;
                                            S->finished_.wakeAll();
                                        }
                                        if (Direct) Direct(std::move(Image));
                                    };
                                    while(!File.atEnd()&&!Cancelled()){
                                        const auto Chunk=File.read(256*1024);if(Chunk.isEmpty())break;Hash.AddData(Chunk);Input.bytes_+=Chunk;
                                        if (Owner->previews_.load() && !File.atEnd() && !Cancelled())
                                            Decoder.Update(Input.bytes_, Publish);
                                    }
                                    if(!Cancelled()&&File.atEnd()&&File.error()==QFileDevice::NoError){
                                        const bool Stable=Signature(File)==Input.signature_;File.close();
                                        if(Stable){
                                            Input.hash_=Hash.Result();QBuffer Buffer(&Input.bytes_);Buffer.open(QIODevice::ReadOnly);QImageReader Reader(&Buffer);Reader.setAutoTransform(true);
                                            const auto Size=Reader.size();
                                            const auto Original=Reader.effectiveSize();
                                            const bool Reduced=CanDeferOriginal(Reader.format().toLower()) && SetPreviewScale(Reader,Bounds*DisplayDecodeReserve);
                                            const auto Output=Reduced ? Reader.scaledSize() : Size;
                                            if(!Output.isEmpty()&&quint64(Output.width())*quint64(Output.height())<=(256ULL*1024*1024)/8){
                                                Input.image_=Reader.read();if(Reduced && Input.image_.size()!=Original)Input.originalSize_=Original;
                                                QFile Verify(Path);
                                                if(Input.bytes_.startsWith(QByteArray("\xff\xd8",2)) && !HasCompleteJpeg(Input.bytes_))Input.image_={};
                                                if(!Cancelled()&&Verify.open(QIODevice::ReadOnly)&&Signature(Verify)==Input.signature_)Remember(Path,std::move(Input));
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }catch(...){ /* Speculative work must never interrupt an explicit open. */ }
                    QMutexLocker Guard(&S->mutex_);S->pending_.remove(Path);S->finished_.wakeAll();
                };
                {
                    QMutexLocker Guard(&S->mutex_);
                    if(S->pending_.size()>=2)break;
                    if(S->pending_.contains(Path)||S->items_.contains(Path))continue;
                    S->pending_.insert(Path,Job);
                }
                Pool->start([Job]{if(!Job->claimed_.exchange(true))Job->work_({},std::chrono::steady_clock::time_point::max(),{});},-1);
            }
        }
    };
}
