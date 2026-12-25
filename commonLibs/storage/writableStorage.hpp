#pragma once
#include "storage.hpp"
#include <span>

namespace hc::storage
{
    enum class Mutation { CreateContent, MakeDirectory, Remove, Rename, Recycle };
    struct DestinationExpectation
    {
        // Missing destination is an expectation too: never replace a file that
        // appeared after the user's conflict decision.
        bool exists_ = false;
        std::optional<ResourceRevision> revision_;
    };
    struct CopyOptions
    {
        bool metadata_ = true, verify_ = false, acl_ = false, streams_ = false;
    };
    struct CopyCapabilities
    {
        bool metadata_ = true, verify_ = false, acl_ = false, streams_ = false;
    };
    struct CopyExtraProgress { bool done_ = true; std::uint64_t bytes_ = 0; };
    // Not supported: nothing was written, continue with Append at the same offset.
    struct ServerCopyStep { bool supported_ = false; std::uint64_t bytes_ = 0; };
    struct WrittenBytes { std::uint64_t offset_ = 0; std::vector<std::byte> bytes_; };
    struct CopyResumeProgress { bool done_ = true; std::uint64_t matchedBytes_ = 0; };
    struct FileMetadata
    {
        std::optional<std::int64_t> modifiedUtcMs_;
        std::optional<std::uint32_t> attributes_;
        // Optional exact FILETIME when replacing a native file in place.
        std::optional<std::int64_t> creationTicks_;
    };
    struct MetadataPatch
    {
        std::uint32_t setMask_ = 0, clearMask_ = 0;
        std::optional<std::int64_t> modifiedUtcMs_;
        bool Valid() const { return !(setMask_ & clearMask_) && !((setMask_ | clearMask_) & ~0x27u)
            && (!modifiedUtcMs_ || (*modifiedUtcMs_ >= -11644473599999LL && *modifiedUtcMs_ <= 910692730085477LL)); }
        bool Empty() const { return !setMask_ && !clearMask_ && !modifiedUtcMs_; }
    };
    struct WriteReceipt
    {
        Locator destination_;
        std::vector<Error> cleanupErrors_;
        std::vector<Locator> preservedArtifacts_;
        std::string transaction_, destinationIdentity_;
        bool destinationCommitted_ = true;
        std::shared_ptr<void> destinationLease_;
        std::vector<Error> warnings_;
    };
    struct RenameReplacement
    {
        bool supported_ = false;
        // The destination already has its new contents; only the backup remains.
        std::vector<Error> cleanupErrors_;
        std::vector<Locator> preservedArtifacts_;
    };
    class IWriteSession
    {
    public:
        virtual ~IWriteSession() = default;
        // These bounded operations execute on the scheduler worker. A session
        // has one owner and one outstanding call, never concurrent Append/Abort.
        virtual Result<Unit> Append(std::span<const std::byte> Bytes, OperationContext Context) = 0;
        // The server appends at most Bytes from the file behind Key. One bounded
        // request; the caller repeats it. SourceOffset is independent of the
        // stage offset, so parts of the source can be assembled in any order.
        virtual Result<ServerCopyStep> AppendFromServer(const ServerCopyKey&, std::uint64_t /*sourceOffset*/, std::uint64_t /*bytes*/, OperationContext)
        { return ServerCopyStep{}; }
        // Reads these parts of the stage back from its volume and compares them.
        virtual Result<bool> CheckWritten(const std::vector<WrittenBytes>&, OperationContext)
        { return Error{ErrorCategory::Unsupported, "stage-read-unavailable"}; }
        // Reopened sources start at zero. Compare the entire acknowledged
        // prefix in bounded steps before allowing a single subsequent write.
        virtual Result<CopyResumeProgress> AdvanceReconnect(IReadStream& Source, std::uint64_t At,
            std::uint64_t End, OperationContext Context)
        {
            if (At > End) return Error{ErrorCategory::InvalidRequest, "copy-resume-offset"};
            if (At == End) return CopyResumeProgress{true, End};
            auto Part = Source.Read(std::size_t(std::min<std::uint64_t>(End - At, 1024 * 1024)), Context).get();
            if (!Part.HasValue()) return Part.Failure();
            auto Count = Part.Value().bytes_.size();
            if (!Count || Count > End - At) return Error{ErrorCategory::StaleRevision, "copy-resume-size"};
            std::vector<WrittenBytes> Bytes;
            Bytes.push_back({At, std::move(Part.Value().bytes_)});
            auto Same = CheckWritten(Bytes, Context);
            if (!Same.HasValue()) return Same.Failure();
            if (!Same.Value()) return Error{ErrorCategory::StaleRevision, "copy-resume-mismatch"};
            return CopyResumeProgress{At + Count == End, At + Count};
        }
        virtual bool CanProduceContent(OperationContext) const { return false; }
        // Exclusive producer worker; the coordinator joins before any other call.
        virtual Result<Unit> ProduceContent(ContentProducer, OperationContext)
        { return Error{ErrorCategory::Unsupported, "produced-content-unavailable"}; }
        // Adopt a validated result on the destination volume without copying its payload.
        virtual Result<Unit> AdoptContent(ProducedContent, OperationContext)
        { return Error{ErrorCategory::Unsupported, "content-adoption-unavailable"}; }
        virtual Result<Unit> SetMetadata(FileMetadata Metadata, OperationContext Context) = 0;
        // Source identity is immutable. Each extra/verification advance is bounded.
        virtual Result<Unit> ConfigureCopy(EntrySnapshot, CopyOptions Options, OperationContext)
        { return Options.acl_ || Options.streams_ ? Result<Unit>(Error{ErrorCategory::Unsupported, "copy-extras-unavailable"}) : Result<Unit>(Unit{}); }
        // Pending while checking a stage. On completion the source cursor and
        // the stage are positioned at the returned byte offset.
        virtual Result<CopyResumeProgress> AdvanceCopyResume(IReadStream&, OperationContext)
        { return CopyResumeProgress{}; }
        virtual Result<Unit> RecordSourceBytes(std::span<const std::byte>, OperationContext)
        { return Error{ErrorCategory::Unsupported, "copy-verification-unavailable"}; }
        // The digest of bytes supplied to RecordSourceBytes, in lowercase hex.
        virtual Result<std::string> RecordedSourceSha256() const
        { return Error{ErrorCategory::Unsupported, "copy-verification-unavailable"}; }
        virtual Result<CopyExtraProgress> AdvanceCopyExtras(std::uint64_t, OperationContext) { return CopyExtraProgress{}; }
        virtual Result<bool> VerifyContent(OperationContext) { return Error{ErrorCategory::Unsupported, "copy-verification-unavailable"}; }
        virtual Result<WriteReceipt> Commit(OperationContext Context) = 0;
        // Idempotent, uncancelled cleanup. Never delete committed destination or
        // a backup that cannot safely be restored; report its recovery locator.
        virtual Result<Unit> Abort() = 0;
        // Optional parallel copy preparation after the last write and verification.
        // Only Commit or Abort follows. The destination name must remain untouched.
        // Callers that only consume completion/cleanup may omit the receipt identity.
        // Recovery journals must always keep their identities.
        virtual Result<Unit> PreparePublication(OperationContext, bool /*requireReceiptIdentity*/ = true) { return Unit{}; }
    };
    // Bulk local deletion of one already verified directory tree. The selected
    // root keeps its revision check; descendants are removed as they are listed
    // and never through links (reparse entries are returned untouched).
    // Anything that needs a decision (readonly, locks, access, depth) returns to
    // the coordinator's verified per-item path, with every ancestor it keeps.
    struct TreeRemovalOptions
    {
        std::size_t workers_ = 1;   // directories processed concurrently
        std::size_t maxDepth_ = 32; // relative to the root; its children are 1
        bool allowReadOnly_ = false;
    };
    struct TreeRemovalEntry
    {
        EntrySnapshot entry_;
        std::size_t depth_ = 0;     // relative to the root
    };
    struct TreeRemovalBatch
    {
        std::vector<EntrySnapshot> removed_;
        // Only with finished_: entries for the per-item path and directories
        // kept because a descendant remains (ancestors first, with revisions).
        std::vector<TreeRemovalEntry> deferred_, remaining_;
        bool finished_ = false;
    };
    class ITreeRemoval
    {
    public:
        virtual ~ITreeRemoval() = default;
        // Waits at most Wait for MaxItems removals or for completion.
        virtual Result<TreeRemovalBatch> Collect(std::size_t MaxItems, std::chrono::milliseconds Wait) = 0;
        // Stops scheduling work, joins it and releases every handle. Removals
        // completed before the stop remain collectable.
        virtual void Release() = 0;
    };
    // Bulk copy or move of one already verified directory tree. Local trees
    // support all modes. A fresh redirected destination supports ordinary copies
    // from a local source when its directory sharing checks succeed.
    // Copy and cross-volume move create a
    // destination root that must not exist yet and write each file directly to
    // its final name: a file interrupted by cancellation or failure is removed,
    // completed files stay. Merge renames the children of the source into an
    // existing destination folder on the same volume. Descendants are handled as
    // listed and never through links. Anything that needs a decision (conflict,
    // lock, access, readonly source of a move, link, depth) returns to the
    // coordinator's verified per-item path, with every source folder it keeps.
    enum class TreeTransferMode { Copy, Move, Merge };
    struct TreeTransferOptions
    {
        TreeTransferMode mode_ = TreeTransferMode::Copy;
        std::size_t workers_ = 1;     // folders and file groups processed concurrently
        std::size_t maxDepth_ = 32;   // relative to the root; its children are 1
        bool allowReadOnly_ = false;  // move/merge: remove readonly sources
        bool countFirst_ = false;     // list the tree once for totals before copying
    };
    struct TreeTransferEntry
    {
        EntrySnapshot entry_;         // source entry; no revision for deferred ones
        Locator destination_;
        std::size_t depth_ = 0;       // relative to the root
    };
    struct TreeTransferBatch
    {
        // Copied (copy) or moved and removed (move/merge), folders included.
        std::vector<TreeTransferEntry> done_;
        // Only with finished_: entries for the per-item path, and source folders
        // kept because a descendant remains (ancestors first, with revisions).
        std::vector<TreeTransferEntry> deferred_, remaining_;
        // Completed bytes including the file being copied now.
        std::uint64_t bytes_ = 0;
        // Present once the optional first listing finished.
        std::optional<std::uint64_t> countedBytes_, countedItems_;
        bool finished_ = false;
        // Children queued by the live directory walk, excluding the selected root.
        std::uint64_t listedItems_ = 0, listedBytes_ = 0;
    };
    class ITreeTransfer
    {
    public:
        virtual ~ITreeTransfer() = default;
        // Waits at most Wait for MaxItems results or for completion.
        virtual Result<TreeTransferBatch> Collect(std::size_t MaxItems, std::chrono::milliseconds Wait) = 0;
        // Stops scheduling work, removes files left incomplete, joins the
        // workers and releases every handle. Completed results remain collectable.
        virtual void Release() = 0;
    };
    class IWritableStorage
    {
    public:
        virtual ~IWritableStorage() = default;
        virtual ProviderId Id() const = 0;
        virtual std::shared_ptr<MutationScope> CreateMutationScope() const { return {}; }
        virtual Result<SupportDecision> Supports(Mutation Operation, Locator At, OperationContext Context) = 0;
        virtual Result<std::optional<EntrySnapshot>> Inspect(Locator At, OperationContext Context) = 0;
        // Existing object only: never opens a content-write session or replaces data.
        virtual Result<Unit> PatchMetadata(EntrySnapshot, MetadataPatch, OperationContext)
        { return Error{ErrorCategory::Unsupported, "metadata-patch-unavailable", Id()}; }
        virtual Result<std::unique_ptr<IWriteSession>> BeginWrite(Locator At, DestinationExpectation Expected, OperationContext Context) = 0;
        virtual CopyCapabilities CopySupport() const { return {}; }
        // Engine support above is path independent. Endpoint support may differ
        // across local volumes, SMB shares and redirected RDP drives.
        virtual Result<CopyCapabilities> CopySupportAt(Locator, OperationContext) { return CopySupport(); }
        virtual bool SupportsParallelCopies() const { return false; }
        virtual bool SupportsParallelRemovals() const { return false; }
        // Removals inside one directory serialize in the filesystem. Workers
        // then share directories, never one directory's files.
        virtual bool SerializesDirectoryRemovals() const { return false; }
        virtual std::size_t PreferredDeleteWorkers(Locator) const { return 1; }
        // Only for a reader whose enumeration this writer can replace; wrapped
        // or foreign readers keep their own listing and per-item verification.
        virtual bool SupportsTreeRemoval(const IStorageProvider&, const Locator&) const { return false; }
        virtual Result<std::unique_ptr<ITreeRemoval>> BeginTreeRemoval(EntrySnapshot, TreeRemovalOptions, OperationContext)
        { return Error{ErrorCategory::Unsupported, "tree-removal-unavailable", Id()}; }
        virtual std::size_t PreferredCopyWorkers(Locator, Locator) const { return 1; }
        // Called after the destination writer exclusively created a selected root.
        virtual bool SupportsSourceReadAhead(const IStorageProvider&, const Locator&, const Locator&) const { return false; }
        // Only for a source listed by this writer's own reader and a destination
        // this engine writes like Destination itself would (same native kind).
        virtual bool SupportsTreeTransfer(const IStorageProvider&, const Locator&, const IWritableStorage&, const Locator&) const { return false; }
        virtual std::size_t PreferredTreeTransferWorkers(Locator, Locator) const { return 1; }
        virtual Result<std::unique_ptr<ITreeTransfer>> BeginTreeTransfer(EntrySnapshot, Locator, TreeTransferOptions, OperationContext)
        { return Error{ErrorCategory::Unsupported, "tree-transfer-unavailable", Id()}; }
        virtual bool CanProduceContent(OperationContext) const { return false; }
        virtual bool SupportsNativeUpload() const { return false; }
        virtual bool HasCopyResumeCandidate(const Locator&, const OperationContext&) const { return false; }
        virtual Result<std::unique_ptr<IWriteSession>> BeginCopy(Locator At, DestinationExpectation Expected, CopyOptions Options, OperationContext Context)
        {
            if (Options.verify_ || Options.acl_ || Options.streams_) return Error{ErrorCategory::Unsupported, "copy-options-unavailable", Id()};
            return BeginWrite(std::move(At), std::move(Expected), Context);
        }
        virtual Result<Unit> MakeDirectory(Locator At, OperationContext Context) = 0;
        // Remove is one file or one empty directory; recursive traversal and
        // source-after-destination ordering belong to the coordinator.
        virtual Result<Unit> Remove(EntrySnapshot Entry, OperationContext Context) = 0;
        // Planning only: a later Rename still validates source identity and refuses replacement.
        virtual Result<bool> CanRenameTo(Locator, Locator, OperationContext) { return false; }
        // Give an existing destination file the name of a source on the same volume:
        // back the destination up, rename the source, delete the backup. A failure
        // restores the destination. Not supported: both files are unchanged.
        virtual Result<RenameReplacement> ReplaceByRename(EntrySnapshot, Locator, DestinationExpectation, OperationContext) { return RenameReplacement{}; }
        // Detect occupied names for a non-replacing rename, including links on native storage.
        virtual Result<std::optional<EntrySnapshot>> InspectRenameTarget(Locator At, OperationContext Context)
        { return Inspect(std::move(At), Context); }
        virtual Result<Unit> Rename(EntrySnapshot Entry, Locator To, OperationContext Context) = 0;
        // Providers must recycle or fail. Permanent removal is never a fallback.
        virtual Result<WriteReceipt> Recycle(EntrySnapshot, OperationContext) { return Error{ErrorCategory::Unsupported, "recycle-not-supported", Id()}; }
    };
}
