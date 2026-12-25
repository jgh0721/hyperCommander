#pragma once
#include "commonLibs/storage/writableStorage.hpp"

namespace hc::storage
{
    // Only restores a missing destination from an identity-verified backup.
    // Published destinations and ambiguous artifacts are never removed/replayed.
    Result<WriteReceipt> RecoverNativeWrite(const WriteRecoveryRecord& Record);
    // Copy DACL and alternate streams onto an existing, exclusively pinned
    // native upload. The caller retains its handle and publishes the file.
    Result<Unit> CopyNativeReplacementExtras(EntrySnapshot Original, void* Upload, OperationContext Context,
        const std::function<bool()>& Progress);
    std::shared_ptr<IWritableStorage> MakeNativeWritableStorage(LocatorKind Kind,
        std::shared_ptr<IStorageProvider> Reader);
}
