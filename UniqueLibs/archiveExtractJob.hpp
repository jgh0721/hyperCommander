#pragma once
#include "commonLibs/operations/fileOperation.hpp"
#include <functional>

namespace hc::operations {
struct ExtractRequest {
    std::vector<OperationSource> archives_;
    std::shared_ptr<storage::ISelectionManifest> selection_;
    storage::Locator sourceRoot_, destination_;
    std::shared_ptr<storage::IWritableStorage> writer_;
    // Factory captures the configured plugin priority and approvals on the UI
    // thread. Each returned provider performs mounting only on the job worker.
    std::function<std::vector<std::shared_ptr<storage::IStorageProvider>>(const storage::EntrySnapshot&)> readers_;
    bool separateFolders_ = true;
    bool preservePaths_ = true;
    std::string includePattern_ = "*.*";
    ConflictPolicy conflict_ = ConflictPolicy::Ask;
    std::shared_ptr<IFileElevationService> elevation_;
    // Exact member names per outer archive. Empty means the entire archive.
    std::map<std::string, std::vector<std::string>> members_;
    storage::PasswordPrompt saved_;
    bool preserveTime_ = true;
    std::string destinationName_;
    bool verify_ = false;
    std::uint64_t bytesPerSecondLimit_ = 0;
};
// Saved is tried before the user is asked. An empty Saved changes nothing.
void AnswerArchivePasswords(storage::OperationContext& Context, const storage::PasswordPrompt& Saved);
storage::Result<PreparedJob> PrepareExtract(ExtractRequest Request, storage::OperationContext Context = {});
}
