#pragma once

/// 공통 라이브러리
#include "commonLibs/storage/storage.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QByteArray>
#include <QCache>
#include <atomic>
#include <mutex>

namespace hc::remote
{
    // A request can only address bytes of the original provider snapshot.
    inline storage::Result<QByteArray> ReadRange(storage::IContentSource &Source, qint64 Offset, int Count,
                                                 storage::OperationContext Context)
    {
        using namespace storage;
        auto Entry = Source.Describe();
        if (Offset < 0 || Count <= 0 || Count > 1024 * 1024 || quint64(Offset) > Entry.size_ ||
            quint64(Count) > Entry.size_ - Offset)
            return storage::Error{ErrorCategory::InvalidRequest, "view.range"};
        auto Stream = Source.OpenRead(Context).get();
        if (!Stream.HasValue()) return Stream.Failure();
        if (Offset)
        {
            auto Seek = Stream.Value()->Seek(Offset, Context).get();
            if (!Seek.HasValue()) return Seek.Failure();
        }
        QByteArray Bytes;
        Bytes.reserve(Count);
        while (Bytes.size() < Count)
        {
            if (auto Stop = Context.Check(Entry.id_.providerId_)) return *Stop;
            auto Part = Stream.Value()->Read(Count - Bytes.size(), Context).get();
            if (!Part.HasValue()) return Part.Failure();
            const auto &Data = Part.Value().bytes_;
            if (Data.empty() || Data.size() > size_t(Count - Bytes.size()))
                return storage::Error{ErrorCategory::StaleRevision, "content-changed"};
            Bytes.append(reinterpret_cast<const char *>(Data.data()), qsizetype(Data.size()));
        }
        auto Verified = Source.Verify(Context).get();
        if (!Verified.HasValue()) return Verified.Failure();
        return Bytes;
    }

    // One cache per open revision. Completed blocks survive a lost connection.
    class ViewRanges
    {
      public:
        using Fetch = std::function<storage::Result<QByteArray>(qint64, int, storage::OperationContext)>;
        static constexpr int Block = 128 * 1024;
        ViewRanges(qint64 Size, Fetch Read) : size_(Size), fetch_(std::move(Read)) {}
        // Include viewport responses that did not use a raw byte stream.
        void RecordPage(qint64 Count) { received_ += Count; }
        qint64 Received() const { return received_.load(); }
        qint64 Size() const { return size_; }

        // 전체 복사에는 하나의 스트림을 유지한다. 마지막 확인이 끝나야 임시본을 공개한다.
        using Sink = std::function<bool(QByteArrayView)>;
        storage::Result<storage::Unit> ReadAll(storage::IContentSource *Source, const Sink &Write,
                                                storage::OperationContext Context)
        {
            using namespace storage;
            std::shared_ptr<IReadStream> Stream;
            if (Source) {
                Context.denyConcurrentMutation_ = true;
                auto Opened = Source->OpenRead(Context).get();
                if (!Opened.HasValue()) return Opened.Failure();
                Stream = std::move(Opened.Value());
            }
            qint64 Offset = 0;
            while (Offset < size_) {
                if (auto Stop = Context.Check({})) return *Stop;
                const auto Count = int((std::min)(size_ - Offset, qint64(1024 * 1024)));
                const auto Append = [&](QByteArrayView Bytes) -> storage::Result<Unit> {
                    if (Bytes.isEmpty() || Bytes.size() > Count || (!Stream && Bytes.size() != Count))
                        return storage::Error{ErrorCategory::StaleRevision, "content-changed"};
                    if (!Write(Bytes)) return storage::Error{ErrorCategory::Unavailable, "document-scratch-space"};
                    Offset += Bytes.size();
                    received_ += Bytes.size();
                    Context.Advance();
                    if (Context.reportProgress_) Context.reportProgress_({quint64(Offset), 0, 0, quint64(size_)});
                    return Unit{};
                };
                if (Stream) {
                    auto Chunk = Stream->Read(Count, Context).get();
                    if (!Chunk.HasValue()) return Chunk.Failure();
                    const auto &Bytes = Chunk.Value().bytes_;
                    auto Written = Append({reinterpret_cast<const char *>(Bytes.data()), qsizetype(Bytes.size())});
                    if (!Written.HasValue()) return Written.Failure();
                } else {
                    auto Chunk = fetch_(Offset, Count, Context);
                    if (!Chunk.HasValue()) return Chunk.Failure();
                    auto Written = Append(Chunk.Value());
                    if (!Written.HasValue()) return Written.Failure();
                }
            }
            if (auto Stop = Context.Check({})) return *Stop;
            if (Source) return Source->Verify(Context).get();
            return Unit{};
        }

        storage::Result<QByteArray> Read(qint64 Offset, int Count, storage::OperationContext Context)
        {
            using namespace storage;
            if (Offset < 0 || Offset > size_ || Count < 0 || Count > size_ - Offset)
                return storage::Error{ErrorCategory::InvalidRequest, "view.range"};
            QByteArray Result;
            while (Count)
            {
                if (auto Stop = Context.Check({})) return *Stop;
                auto Start = Offset - Offset % Block;
                auto Length = int((std::min)(qint64(Block), size_ - Start));
                QByteArray Bytes;
                {
                    std::lock_guard Guard(mutex_);
                    if (auto *Hit = blocks_.object(Start)) Bytes = *Hit;
                }
                if (Bytes.isEmpty())
                {
                    auto Data = fetch_(Start, Length, Context);
                    if (!Data.HasValue()) return Data.Failure();
                    if (Data.Value().size() != Length) return storage::Error{ErrorCategory::StaleRevision, "content-changed"};
                    if (auto Stop = Context.Check({})) return *Stop;
                    Bytes = std::move(Data.Value());
                    received_ += Length;
                    std::lock_guard Guard(mutex_);
                    blocks_.insert(Start, new QByteArray(Bytes));
                }
                auto N = (std::min)(Count, Length - int(Offset - Start));
                Result.append(Bytes.constData() + (Offset - Start), N);
                Offset += N;
                Count -= N;
            }
            return Result;
        }

      private:
        qint64 size_;
        Fetch fetch_;
        std::atomic<qint64> received_ = 0;
        std::mutex mutex_;
        QCache<qint64, QByteArray> blocks_{32};
    };
}
