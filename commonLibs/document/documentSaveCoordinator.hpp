#pragma once
#include "commonLibs/storage/writableStorage.hpp"
#include <functional>

namespace hc::document
{
    using DocumentWriteChunk = std::function<bool(std::span<const std::byte>)>;
    using DocumentWriteSource = std::function<bool(const DocumentWriteChunk&)>;
    storage::Result<storage::WriteReceipt> SaveDocumentStream(storage::IWritableStorage& Writer,
        storage::Locator Destination, storage::DestinationExpectation Expected,
        std::uint64_t TotalBytes, const DocumentWriteSource& Source, storage::OperationContext Context = {},
        std::string* VerifiedSha256 = nullptr);

    // Worker-side, one transaction per invocation. No Qt/Win32/UI dependency.
    storage::Result<storage::WriteReceipt> SaveDocumentBytes(storage::IWritableStorage& Writer,
        storage::Locator Destination, storage::DestinationExpectation Expected,
        std::span<const std::byte> Bytes, storage::OperationContext Context = {});
}
