#pragma once
#include "archiveOperation.hpp"

namespace hc::operations
{
    struct ArchiveMoveEndpoint
    {
        storage::Locator root_;
        std::shared_ptr<storage::IStorageProvider> reader_;
        std::function<Result<std::unique_ptr<storage::IArchiveMutationSession>>(storage::OperationContext)> begin_;
        storage::ArchiveMutationLimits limits_;
    };
    struct MoveOperationRequest
    {
        std::vector<storage::EntrySnapshot> sources_;
        std::shared_ptr<storage::ISelectionManifest> selection_;
        storage::Locator selectionRoot_;
        std::shared_ptr<storage::IStorageProvider> sourceReader_;
        std::shared_ptr<storage::IWritableStorage> sourceWriter_;
        std::optional<ArchiveMoveEndpoint> sourceArchive_;
        storage::Locator destination_;
        std::shared_ptr<storage::IWritableStorage> destinationWriter_;
        std::optional<ArchiveMoveEndpoint> destinationArchive_;
        // The outcomes of a copy which already ended elsewhere, for example on the
        // PC which owns the destination archive. Only the sources of its committed
        // items are removed; sources_ and the destination are not used.
        std::shared_ptr<const std::vector<ItemOutcome>> copied_;
        ConflictPolicy conflict_ = ConflictPolicy::Ask;
        bool createParents_ = false;
        std::string destinationName_;
        std::size_t maxEntries_ = std::numeric_limits<std::size_t>::max();
        std::size_t maxDepth_ = 32;
        std::uint64_t maxBytes_ = std::numeric_limits<std::uint64_t>::max();
        std::string correlationId_;
    };
    // Copy all accepted items before removing any source. Cross-container moves
    // are not distributed transactions: a failed removal retains copied output.
    Result<JobHandle> SubmitMoveOperation(JobScheduler& Scheduler, MoveOperationRequest Request,
        storage::OperationContext Context = {});
    Result<PreparedJob> PrepareMoveOperation(MoveOperationRequest Request, storage::OperationContext Context = {});
}
