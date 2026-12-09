#pragma once
#include "fileOperation.hpp"
#include "../storage/archiveMutation.hpp"

namespace hc::operations
{
    struct ArchiveOperationRequest
    {
        // Move is currently an in-container move, committed with the same batch.
        FileOperation operation_ = FileOperation::Copy;
        storage::Locator archive_;
        // Copy: directory; rename/mkdir: complete internal destination.
        storage::Locator destination_;
        std::shared_ptr<storage::IStorageProvider> reader_;
        std::vector<OperationSource> sources_;
        std::shared_ptr<storage::ISelectionManifest> selection_;
        storage::Locator selectionRoot_;
        std::function<Result<std::unique_ptr<storage::IArchiveMutationSession>>(storage::OperationContext)> begin_;
        // Copy planning with atomic removal in a sibling/ancestor container.
        // Supplied only by the shared-outer-archive move coordinator.
        std::function<Result<std::unique_ptr<storage::IArchiveMutationSession>>(storage::OperationContext)> beginRemoval_;
        ConflictPolicy conflict_ = ConflictPolicy::Ask;
        bool confirmDelete_ = true;
        storage::ArchiveMutationLimits limits_;
        std::string correlationId_;
        // For a batch Rename, destination_ is the shared parent and names
        // correspond to sources_ in preview order.
        std::vector<std::string> renameNames_;
    };
    Result<PreparedJob> PrepareArchiveOperation(ArchiveOperationRequest Request, storage::OperationContext Context = {});
    Result<JobHandle> SubmitArchiveOperation(JobScheduler& Scheduler, ArchiveOperationRequest Request,
        storage::OperationContext Context = {});
}
