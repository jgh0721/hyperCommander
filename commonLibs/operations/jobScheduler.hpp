#pragma once
#include "../commands/commandBus.hpp"
#include <thread>

namespace hc::operations
{
    class IItemOutcomeStore;
    using storage::Error;
    using storage::Result;
    enum class JobState { Queued, Preparing, Running, WaitingForUser, Paused, Committing, Completed, Failed, Cancelled };
    bool IsTerminal(JobState State);
    const char* StateName(JobState State);
    // Logical absolute paths; no filesystem access on the submitting/UI thread.
    std::string FileOperationPath(std::string Path);
    enum class InteractionKind { Overwrite, Rename, Elevation, Password, DeleteConfirmation, RetryFailure, ReadOnlyRemoval, Provider };
    enum class InteractionChoice { Replace, Skip, Rename, Retry, Elevate, Confirm, Cancel, ConfirmAll, ElevateAll, SkipAll, CopyOnly,
        ReplaceAll, RenameIncoming, RenameExisting, RenameIncomingAll };
    struct InteractionRequest
    {
        std::string id_;
        InteractionKind kind_ = InteractionKind::Overwrite;
        std::string reason_;
        std::vector<InteractionChoice> choices_;
        std::optional<storage::ResourceId> resource_;
        std::string source_, destination_;
        unsigned passwordAttempt_ = 1;
        std::shared_ptr<const storage::ProviderInteractionRequest> provider_;
        // The password goes to another computer: the user gives it, no saved one is sent.
        bool passwordLeaves_ = false;
    };
    struct InteractionAnswer
    {
        std::string requestId_;
        InteractionChoice choice_ = InteractionChoice::Cancel;
        // Password replies stay in the task channel, never in event payloads.
        std::string value_;
    };
    enum class JobKind { Unknown, Copy, Move, Delete, Recycle, Extract, ArchiveCreate, ArchiveSeparate, IsoCreate,
        ArchiveAdd, ArchiveMove, ArchiveDelete, ArchiveRename, ArchiveMakeDirectory, Rename, BatchRename,
        RenameUndo, RenameRedo, RenameResume, RenameRestore, MakeFile, MakeDirectory, SecurityChange, SecurityRestore, MakeLink, MediaConvert,
        ComicInfoSave, ComicInfoUndo, RecycleRestore, RecycleEmpty };
    enum class JobPhase { None, Preparing, Copying, Verifying, RemovingSource, PreparingInputs, BuildingArchive,
        SavingOutput, RewritingArchive, Committing, Inspecting, TemporaryNames, ApplyingNames, RestoringNames,
        Creating, BackingUpSecurity, ApplyingSecurity, RestoringSecurity, Deleting, Converting,
        PreparingArchiveInputs, ReadingArchive };
    struct JobProgress
    {
        std::uint64_t bytesDone_ = 0;
        std::optional<std::uint64_t> bytesTotal_;
        std::string currentItem_;
        std::uint64_t currentBytes_ = 0;
        std::optional<std::uint64_t> currentTotal_, plannedItems_;
        // Confirmed discovery is a lower bound until plannedItems_ is present.
        // Deleted files exclude skipped items and directory-removal operations.
        std::optional<std::uint64_t> discoveredItems_, discoveredFiles_, deletedFiles_, discoveredBytes_;
        // Current paths and phase describe the actual bounded operation, not the selected root.
        std::string source_, destination_;
        JobPhase phase_ = JobPhase::None;
        std::optional<std::uint64_t> itemsDone_, outputIndex_, outputCount_;
        std::uint32_t activeFiles_ = 0;
        std::optional<std::uint64_t> phaseItemsDone_, phaseItemsTotal_;
        std::optional<std::uint64_t> mediaDoneUs_, mediaTotalUs_;
        double mediaSpeed_ = 0;
        std::string mediaEncoding_;
        bool noTransferProgress_ = false;
        // One unit for a job of several stages. Never decreases within a job;
        // bytesDone_ and bytesTotal_ then describe the current stage only.
        std::optional<std::uint64_t> workDone_, workTotal_;
    };
    struct ItemOutcome
    {
        enum class Status { Completed, Skipped, Failed };
        std::string item_;
        Status status_ = Status::Completed;
        std::optional<Error> error_;
        bool destinationCommitted_ = false;
        bool sourceRemoved_ = false;
        // Immutable identity actually copied; a later move cleanup must never
        // resolve a changed path and delete its replacement.
        std::optional<storage::EntrySnapshot> source_;
    };
    struct JobMetadata
    {
        // Display-only policy summary. Never serialize credentials or callbacks.
        std::string label_, source_, destination_, options_, retryOf_;
        JobKind kind_ = JobKind::Unknown;
        std::string requestedBy_; // display name of the submitting PC, when remote
    };
    enum class JobControl { Start, Pause, Resume, Cancel, ForcePathWait };
    enum class JobWaitReason { None, BackgroundLimit, Resource };
    struct JobWait
    {
        JobWaitReason reason_ = JobWaitReason::None;
        std::string jobId_, resource_;
        bool operator==(const JobWait&) const = default;
        bool IsPathConflict() const;
    };
    struct JobSnapshot
    {
        std::string id_;
        std::string correlationId_;
        JobState state_ = JobState::Queued;
        JobProgress progress_;
        std::uint64_t completedItems_ = 0;
        std::uint64_t skippedItems_ = 0;
        std::uint64_t failedItems_ = 0;
        std::uint32_t retryAttempt_ = 0;
        bool pauseRequested_ = false;
        bool cancelRequested_ = false;
        std::optional<InteractionRequest> interaction_;
        std::optional<Error> error_;
        std::chrono::steady_clock::time_point submitted_;
        std::chrono::steady_clock::time_point updated_;
        double bytesPerSecond_ = 0;
        bool deferred_ = false;
        bool foreground_ = false;
        std::uint64_t queueOrder_ = 0;
        std::int64_t submittedUtcMs_ = 0;
        JobMetadata metadata_;
        std::string retriedAs_;
        JobWait wait_;
        // Runs in another process or PC. Nonzero lostUtcMs_: its last known state is from that time.
        bool external_ = false;
        std::int64_t lostUtcMs_ = 0;
    };
    bool CanForcePathWait(const JobSnapshot& Snapshot);
    struct JobResult
    {
        JobSnapshot snapshot_;
        std::vector<ItemOutcome> items_;
        std::vector<Error> cleanupErrors_;
        // items_ is a bounded compatibility preview when this store is present.
        std::shared_ptr<IItemOutcomeStore> outcomes_;
        std::shared_ptr<IItemOutcomeStore> writes_;
    };
    struct JobHandle
    {
        std::string id_;
        std::shared_future<JobResult> completion_;
    };
    struct JobRequest
    {
        std::string correlationId_;
        bool deferred_ = false;
        bool foreground_ = false;
        JobMetadata metadata_;
        // Acquire all lanes together and retain them across pause/interaction.
        std::vector<std::string> resourceLanes_;
        // Readers may overlap on native paths. Writers and opaque lanes retain exclusivity.
        std::vector<std::string> readLanes_;
        storage::OperationContext operation_;
        std::size_t maxItemResults_ = std::numeric_limits<std::size_t>::max();
        std::uint32_t maxRetries_ = 3;
        std::chrono::milliseconds initialRetryDelay_{50};
        std::chrono::milliseconds maximumRetryDelay_{2000};
    };
    struct JobStepContext
    {
        std::string jobId_;
        storage::OperationContext operation_;
        std::optional<InteractionAnswer> answer_;
        std::uint32_t retryAttempt_ = 0;
        bool committing_ = false;
        // Publish while a provider call is still running on its continuation.
        std::function<void(const JobProgress&)> publishProgress_;
        // Immediately reserve an additional write path before an operation changes
        // its planned target. A rejected claim never waits while holding other paths.
        std::function<bool(std::string)> tryReserveWrite_;
        // Each resume starts a new pause notification period.
        std::stop_token pauseSignal_;
    };
    struct JobLanes
    {
        std::vector<std::string> writes_, reads_;
    };
    struct JobStep
    {
        JobState next_ = JobState::Running;
        std::optional<JobProgress> progress_;
        std::optional<ItemOutcome> item_;
        std::optional<InteractionRequest> interaction_;
        std::optional<Error> error_;
        bool retry_ = false;
        // Cooperative pacing: retain lanes, release the worker, honour cancel/pause.
        std::chrono::milliseconds deferFor_{0};
        // Replace a previously emitted outcome without counting the item twice.
        // Used when destination commit and source removal are separate phases.
        std::optional<std::size_t> replaceItem_;
        // Bounded completed effects from one commit (for example parallel
        // deletion). Mutually exclusive with item_/replaceItem_; <=128 rows.
        std::vector<ItemOutcome> items_;
        // Refine already-held path claims after planning. New paths must be
        // covered by an existing claim with the same access mode.
        std::optional<std::vector<std::string>> narrowedWrites_, narrowedReads_;
        // At a phase boundary, release the previous claims and acquire this
        // entire set before advancing again. The task must close any handles
        // or I/O that require the old claims before requesting the change.
        std::optional<JobLanes> nextLanes_;
        // An external provider is busy. Keep path claims but admit other jobs during the delay.
        bool yieldSlot_ = false;
    };
    // Effects that task-owned background work completed after its last step.
    struct CompletedEffects
    {
        std::vector<ItemOutcome> items_;
        std::optional<JobProgress> progress_;
    };
    class IJobTask
    {
    public:
        virtual ~IJobTask() = default;
        // One bounded I/O unit per call; keep continuation state in this object.
        // Return WaitingForUser to release the worker instead of waiting in it.
        virtual JobStep Advance(JobStepContext Context) = 0;
        // Called once before Finalize on every terminal transition, including a
        // cancellation that skips Advance. Stop that work first, then return
        // every completed effect so the result ledger never omits one.
        virtual CompletedEffects TakeCompletedEffects() { return {}; }
        // Set by the owner before Finalize. A task which restores many items
        // there can report how far it is; wrappers hand it to the inner task.
        std::function<void(const JobProgress&)> finalizeProgress_;
        // Called once, including for never-started and failed tasks, outside locks.
        // Cleanup must not inherit user cancellation; report every failed cleanup.
        virtual std::vector<Error> Finalize(JobState State) = 0;
    };
    // Work this process only observes. The other side owns execution and state;
    // a request changes nothing here until that side reports the result.
    class IExternalJob
    {
    public:
        virtual ~IExternalJob() = default;
        // Called outside scheduler locks, on the requesting thread. Must not block.
        virtual void Control(JobControl Action) = 0;
        virtual void Reply(InteractionAnswer Answer) = 0;
    };
    struct PreparedJob
    {
        JobRequest request_;
        std::unique_ptr<IJobTask> task_;
    };
    inline JobLanes TakeJobLanes(JobRequest& Request)
    {
        return {std::move(Request.resourceLanes_), std::move(Request.readLanes_)};
    }
    class IJobJournal
    {
    public:
        virtual ~IJobJournal() = default;
        // Synchronous worker checkpoint, before task side effects and before
        // publishing completion. No passwords or interaction answers are passed.
        virtual Result<storage::Unit> Checkpoint(const JobResult& Result) = 0;
        virtual Result<std::vector<JobResult>> Recover() = 0;
        virtual Result<storage::Unit> Forget(const std::string& Id) = 0;
        virtual Result<std::shared_ptr<IItemOutcomeStore>> OpenItems(const std::string&)
        { return std::shared_ptr<IItemOutcomeStore>{}; }
        virtual Result<std::shared_ptr<IItemOutcomeStore>> OpenWrites(const std::string&)
        { return std::shared_ptr<IItemOutcomeStore>{}; }
    };
    class IJobQuestions
    {
    public:
        virtual ~IJobQuestions() = default;
        virtual Result<storage::Unit> Asked(const std::string& Id, const InteractionRequest& Prompt, const JobMetadata& Metadata) = 0;
        virtual Result<storage::Unit> Resume(const std::string& Id) = 0;
        virtual void Finished(const std::string& Id) = 0;
    };
    class JobScheduler
    {
    public:
        explicit JobScheduler(std::shared_ptr<commands::EventHub> Events, std::size_t WorkerCount = 2, std::size_t MaxRetainedJobs = 1024,
            std::shared_ptr<IJobJournal> Journal = {}, std::shared_ptr<IJobQuestions> Questions = {});
        ~JobScheduler();
        JobScheduler(const JobScheduler&) = delete;
        JobScheduler& operator=(const JobScheduler&) = delete;
        std::shared_ptr<void> TryReadPath(std::string Path);
        // Subscribe to scheduler events without polling idle jobs.
        std::shared_ptr<commands::EventHub> Events() const;
        std::vector<JobHandle> Handles() const;
        Result<JobHandle> Submit(JobRequest Request, std::unique_ptr<IJobTask> Task);
        // External jobs hold no worker, path claim or background slot, and Shutdown leaves them running.
        Result<JobHandle> Attach(JobRequest Request, std::shared_ptr<IExternalJob> Owner);
        Result<storage::Unit> Report(const std::string& Id, const std::function<void(JobSnapshot&)>& Update);
        Result<storage::Unit> Complete(const std::string& Id, JobState State, std::vector<ItemOutcome> Items = {}, std::optional<Error> Failure = {});
        Result<JobSnapshot> Snapshot(const std::string& Id) const;
        std::vector<JobSnapshot> Snapshots() const;
        Result<storage::Unit> Cancel(const std::string& Id);
        Result<storage::Unit> Pause(const std::string& Id, bool Paused);
        Result<storage::Unit> Reply(const std::string& Id, InteractionAnswer Answer);
        Result<storage::Unit> Forget(const std::string& Id);
        // Validate the entire batch under one lock before changing any member.
        Result<storage::Unit> Control(const std::vector<std::string>& Ids, JobControl Control);
        Result<storage::Unit> ReorderQueued(const std::vector<std::string>& Ids);
        Result<storage::Unit> SetConcurrencyLimit(std::size_t Limit);
        std::size_t ConcurrencyLimit() const;
        std::size_t BackgroundJobsInUse() const;
        Result<storage::Unit> SetLaneLimit(std::string Lane, std::size_t Limit);
        // Foreground work bypasses the background limit, but retains path exclusion.
        Result<storage::Unit> SetForeground(const std::string& Id, bool Foreground);
        std::uint64_t DroppedNotifications() const;
        // Owner-thread lifetime operation; do not race destruction with API calls.
        void Shutdown();
    private:
        struct State;
        Result<JobHandle> add(JobRequest Request, std::unique_ptr<IJobTask> Task, std::shared_ptr<IExternalJob> Owner);
        static void run(const std::shared_ptr<State>& Shared);
        static void flushEvents(const std::shared_ptr<State>& Shared);
        std::shared_ptr<State> state_;
        std::vector<std::jthread> workers_;
        std::thread::id owner_ = std::this_thread::get_id();
    };
}
