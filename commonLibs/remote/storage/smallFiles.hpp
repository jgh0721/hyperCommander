#pragma once
#include "../../storage/writableStorage.hpp"

namespace hc::remote
{
    // Preparation may overlap. Only the job coordinator publishes a file.
    struct SmallFile
    {
        storage::Locator path_;
        storage::ResourceId source_;
        std::vector<std::byte> data_;
        std::optional<int64_t> time_;
        std::unique_ptr<storage::IWriteSession> stage_;
        std::shared_ptr<storage::IReadStream> stream_;
        std::optional<storage::EntrySnapshot> existing_;
        bool ready_ = false;
    };
    struct ISftpFiles
    {
        virtual ~ISftpFiles() = default;
        virtual size_t Parallel(const storage::Locator &Parent, storage::OperationContext Context) = 0;
        // Returns the group width, a lower handle limit or zero if unavailable.
        virtual size_t Prepare(std::span<SmallFile> Files, bool Upload, storage::OperationContext Context) = 0;
    };
}
