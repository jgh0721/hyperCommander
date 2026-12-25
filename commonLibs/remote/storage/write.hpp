#pragma once
#include "read.hpp"
namespace hc::remote
{
    // Capture the original bytes at open, not when saving an edited buffer.
    struct SaveBaseline
    {
        QByteArray sha256_; // binary
        uint64_t length_;
        qint64 observedUtcMs_;
        bool NeedsHash(qint64 OriginalMs, qint64 StageMs, qint64 NowMs) const
        {
            if (length_ <= 64ULL * 1024 * 1024 || OriginalMs <= 0 || StageMs <= 0 ||
                observedUtcMs_ <= 0 || NowMs < observedUtcMs_)
                return true;
            // Use the unmodified stage timestamp to estimate the remote clock.
            return OriginalMs / 1000 >= (StageMs - (NowMs - observedUtcMs_)) / 1000;
        }
    };
    std::shared_ptr<storage::IWritableStorage> MakeWriter(Endpoint Server, std::optional<SaveBaseline> Original = {});
    storage::Result<storage::Unit> SetPermissions(const Endpoint &Server, const storage::EntrySnapshot &Entry, uint32_t Mode,
                                                  storage::OperationContext Context);
} // namespace hc::remote
