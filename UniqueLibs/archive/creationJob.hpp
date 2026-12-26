#pragma once
#include "creatorRegistry.hpp"

namespace hc::archive {
struct CreateJobRequest {
    plugins::ArchiveCreateRequest value_;
    CreatorRuntime creator_;
    std::vector<operations::OperationSource> sources_;
    std::shared_ptr<storage::ISelectionManifest> selection_;
    std::set<std::string> completedOutputs_;
    // Delay secret input until the job owns its lanes and has an interaction ID.
    bool requestPassword_ = false;
    std::shared_ptr<storage::IWritableStorage> outputWriter_, removalWriter_;
};
storage::Result<operations::PreparedJob> PrepareCreation(CreateJobRequest Request, storage::OperationContext Context = {},
    std::optional<storage::Password> Secret = {});
CreateJobRequest RetryCreation(CreateJobRequest Request, const operations::JobResult& Result);
}
