#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <functional>
#include <map>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

// This boundary deliberately has no Qt, Win32, model indexes or native handles.
namespace hc::storage
{
    struct ProviderId
    {
        std::string value_;
        bool operator==(const ProviderId&) const = default;
    };

    enum class IdentityScope { Persistent, NavigationSession };
    struct ResourceRevision
    {
        std::string token_;
        bool operator==(const ResourceRevision&) const = default;
    };
    struct ResourceId
    {
        ProviderId providerId_;
        std::string key_;
        IdentityScope scope_ = IdentityScope::NavigationSession;
        std::optional<ResourceRevision> revision_;
        bool operator==(const ResourceId&) const = default;
    };

    enum class LocatorKind { Local, Shell, Smb, Archive, Plugin };
    struct ContainerHop
    {
        std::string provider_;
        std::string entry_;
        bool operator==(const ContainerHop&) const = default;
    };
    struct Locator
    {
        LocatorKind kind_ = LocatorKind::Local;
        std::string root_;
        std::vector<ContainerHop> nesting_;
        bool operator==(const Locator&) const = default;
    };
    inline bool SameArchiveContainer(const Locator& Left, const Locator& Right)
    {
        if (Left.kind_ != LocatorKind::Archive || Right.kind_ != LocatorKind::Archive || Left.root_ != Right.root_
            || Left.nesting_.empty() || Left.nesting_.size() != Right.nesting_.size()) return false;
        for (std::size_t Index = 0; Index < Left.nesting_.size(); ++Index)
            if (Left.nesting_[Index].provider_ != Right.nesting_[Index].provider_
                || (Index + 1 < Left.nesting_.size() && Left.nesting_[Index].entry_ != Right.nesting_[Index].entry_)) return false;
        return true;
    }

    enum class ErrorCategory { InvalidRequest, NotFound, AccessDenied, Unavailable, Cancelled, StaleRevision, Unsupported, BudgetExceeded, Internal };
    struct Error
    {
        ErrorCategory category_ = ErrorCategory::Internal;
        std::string code_;
        ProviderId provider_;
        std::optional<ResourceId> resource_;
        bool retryable_ = false;
        std::string userAction_;
        // Native mutation diagnostics; paths are data, never executable requests.
        std::string nativePath_;
    };
    template<class T> class Result
    {
    public:
        Result(T Value) : value_(std::move(Value)) {}
        Result(Error Failure) : value_(std::move(Failure)) {}
        bool HasValue() const { return std::holds_alternative<T>(value_); }
        T& Value() { return std::get<T>(value_); }
        const T& Value() const { return std::get<T>(value_); }
        const Error& Failure() const { return std::get<Error>(value_); }
    private:
        std::variant<T, Error> value_;
    };
    using Unit = std::monostate;
    enum class WritePhase { Writing, Prepared, BackedUp, Published, Finished, Aborted };
    struct WriteRecoveryRecord
    {
        std::string transaction_;
        Locator destination_, stage_, backup_;
        std::string stageIdentity_, originalIdentity_;
        WritePhase phase_ = WritePhase::Writing;
    };
    using WriteCheckpoint = std::function<Result<std::uint64_t>(const WriteRecoveryRecord&, std::optional<std::uint64_t>)>;
    template<class T> using Task = std::future<Result<T>>;
    template<class T> Task<T> Ready(Result<T> Value)
    {
        std::promise<Result<T>> Promise;
        Promise.set_value(std::move(Value));
        return Promise.get_future();
    }

    // Passwords are transient values, never part of locators, job events or journals.
    class Password final
    {
    public:
        explicit Password(std::string Value = {}) : value_(std::move(Value)) {}
        Password(Password&& Other) noexcept { value_.swap(Other.value_); }
        Password& operator=(Password&& Other) noexcept { clear(); value_.swap(Other.value_); return *this; }
        ~Password() { clear(); }
        const std::string& Value() const { return value_; }
    private:
        void clear() { volatile char* Bytes = value_.data(); for (std::size_t Index = 0; Index < value_.size(); ++Index) Bytes[Index] = 0; value_.clear(); }
        std::string value_;
    };
    class IRemovalPreparation;
    struct OperationContext;
    using PasswordPrompt = std::function<Result<Password>(const std::string& Archive, unsigned Attempt, const OperationContext& Context)>;
    enum class WorkloadIntent { Explicit, Automatic };
    struct WorkloadPolicy
    {
        WorkloadIntent intent_ = WorkloadIntent::Explicit;
        std::uint64_t automaticFileBytes_ = 256ULL * 1024 * 1024;
        std::uint64_t automaticEntries_ = 100000;
        std::size_t automaticDepth_ = 8;
        std::uint64_t automaticExpansionRatio_ = 1000;
        bool IsAutomatic() const { return intent_ == WorkloadIntent::Automatic; }
    };
    enum class ProviderInteractionKind { Password, Credentials, Volume, Conflict, WfxRequest, WfxCrypt, WfxResume };
    struct ProviderInteractionRequest
    {
        ProviderInteractionKind kind_ = ProviderInteractionKind::Password;
        std::string id_, subject_;
        unsigned attempt_ = 1;
        int type_ = 0;
        unsigned capacity_ = 0;
        std::string title_, text_, initial_, plugin_;
        // The answer goes to another computer. Passwords saved here are not offered on their own.
        bool leaves_ = false;
    };
    struct ProviderInteractionReply
    {
        bool accepted_ = false;
        Password value_;
    };
    using InteractionPrompt = std::function<Result<ProviderInteractionReply>(const ProviderInteractionRequest&, const OperationContext&)>;
    using InteractionStart = std::function<Task<ProviderInteractionReply>(const ProviderInteractionRequest&, const OperationContext&)>;
    // Execution-scoped provider resources. Never serialized or an authorization
    // grant; providers still validate the object opened for each mutation.
    class MutationScope
    {
    public:
        virtual ~MutationScope() = default;
        virtual void Clear() = 0;
    };
    // Identifies an open source file to its server. Valid while the stream which
    // issued it stays open, and only for requests on the same server session.
    struct ServerCopyKey
    {
        std::array<std::byte, 24> bytes_{};
        std::string server_;
        enum class Protocol { Smb, Sftp } protocol_ = Protocol::Smb;
    };
    struct CopyResumeSource
    {
        Locator locator_;
        ResourceRevision revision_;
    };
    // Limits the time without progress instead of the whole operation, so a large file on a slow
    // disk completes while a hung read still ends. Shared by the copies of one operation's context.
    class ProgressClock
    {
    public:
        using Clock = std::chrono::steady_clock;
        explicit ProgressClock(Clock::duration Limit) : limit_(Limit) { Advance(); }
        void Advance() { last_.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed); }
        // While the user answers a prompt no time passes. Pauses nest.
        void Pause() { pauses_.fetch_add(1); }
        void Resume() { Advance(); pauses_.fetch_sub(1); }
        bool Stalled() const
        {
            return pauses_.load() == 0
                && Clock::now().time_since_epoch().count() - last_.load(std::memory_order_relaxed) >= limit_.count();
        }
        Clock::duration Limit() const { return limit_; }
    private:
        const Clock::duration limit_;
        std::atomic<Clock::rep> last_{0};
        std::atomic<int> pauses_{0};
    };
    // Archives on a file server are read block by block and kept on this computer
    // while a book is read. Neither grants access to a path nor changes a result.
    struct ContentCachePolicy
    {
        // Folder and size of the copies on disk. Empty or zero keeps them in memory only.
        std::string directory_;
        std::uint64_t limitBytes_ = 0;
        // The archive worker serves one book and holds its file until it ends.
        bool keepOpen_ = false;
        // The reader leaves no traces on disk.
        bool privateReading_ = false;
        // Only this many bytes exist for the archive reader: a first look at an
        // archive whose directory takes long to collect.
        std::uint64_t frontBytes_ = 0;
        bool operator==(const ContentCachePolicy&) const = default;
    };
    struct OperationContext
    {
        std::string requestId_;
        std::stop_token stopToken_;
        std::chrono::steady_clock::time_point deadline_ = std::chrono::steady_clock::time_point::max();
        std::shared_ptr<ProgressClock> progressClock_;
        std::size_t maxPageItems_ = 256;
        std::size_t maxReadBytes_ = 1024 * 1024;
        // Legacy caller-requested scope, not a product-wide enumeration cap.
        std::size_t maxEnumerationEntries_ = std::numeric_limits<std::size_t>::max();
        bool denyConcurrentMutation_ = false;
        // Explicit coordinator policy; native providers keep readonly entries otherwise.
        bool allowReadOnlyRemoval_ = false;
        // Known output size reserves physical staging space, not total work.
        std::optional<std::uint64_t> expectedWriteBytes_;
        // Only native file transfers with a pinned, seekable source may reuse a stage.
        std::optional<CopyResumeSource> copyResumeSource_;
        // Files on one server may be copied by that server. Off unless the caller
        // read the user's setting; never applies to verified or paced copies.
        bool serverSideCopy_ = false;
        // The writer may expect AppendFromServer with this key. A hint only.
        std::shared_ptr<const ServerCopyKey> serverCopyKey_;
        // Applies to final payload and alternate streams at each commit.
        bool flushFileContents_ = true;
        WriteCheckpoint writeCheckpoint_;
        // An explicit retry can bind exactly one interrupted remote write.
        std::shared_ptr<const WriteRecoveryRecord> remoteResume_;
        // External helpers observe a paused job between their own bounded I/O
        // units. The scheduler installs a value-only, weakly owned query.
        std::function<bool()> pauseRequested_;
        // Set by readers of image books. Archive workers ignore it for local files.
        std::optional<ContentCachePolicy> contentCache_;
        // Coordinator-local selection session hint, never serialized or an authority grant.
        bool orderedBatchRead_ = false;
        // Coordinator-only execution hints; neither grants access to a path.
        bool directContent_ = true;
        bool nativeUpload_ = false;
        bool providerMove_ = false;
        bool workerRead_ = false;
        // A directory notification may use an alternate name. Resolve the exact
        // directory entry spelling when reconciling a native child.
        bool directoryEntryName_ = false;
        std::shared_ptr<MutationScope> mutationScope_;
        std::shared_ptr<IRemovalPreparation> removalPreparation_;
        // Local coordinator policy. One preserves sequential execution; zero
        // selects the destination's measured device policy. Never serialized.
        std::size_t fileCopyWorkers_ = 1;
        // Permanent local deletion only; zero asks the endpoint for its device
        // policy. Generic callers and remote/recycle operations stay serial.
        std::size_t fileDeleteWorkers_ = 1;
        // Whole-folder local copy/move engine. One keeps the per-item path;
        // zero selects the endpoints' device policy. Never serialized.
        std::size_t fileTransferWorkers_ = 1;
        // Experimental bounded native read/write overlap; stays off unless a
        // measured profile is selected. Two buffers, each <=8 MiB.
        bool nativeReadAhead_ = false;
        // One extra archive read may overlap an SMB write, using the shared
        // pipeline budget. Decoder order and per-file publication stay serial.
        bool archiveReadAhead_ = true;
        std::size_t nativeCopyBufferBytes_ = 1024 * 1024;
        // The producer allocates its own output; do not reserve a second payload.
        bool producingContent_ = false;
        // The selected producer creates the stage itself using create-new semantics.
        bool copyToNewStage_ = false;
        // Keep an already published file protected from writes and deletion during source removal.
        bool pinPublishedFile_ = false;
        bool freshEnumerationMetadata_ = false;
        // Mutation coordinators may yield native directory enumeration a page
        // at a time. Browsing keeps its immutable snapshot by default.
        bool incrementalEnumeration_ = false;
        bool archivePlanning_ = false;
        // Browsing may retain directory-enumeration metadata when opening an
        // individual child is denied. Such entries have no verified revision.
        // Mutation planners leave this false even when requesting fresh data.
        bool allowUnavailableChildMetadata_ = false;
        PasswordPrompt passwordPrompt_;
        // The password asked for goes to another computer, as ProviderInteractionRequest::leaves_ says for a job.
        bool passwordLeaves_ = false;
        WorkloadPolicy workload_;
        InteractionPrompt interactionPrompt_;
        // Scheduler/UI bridges return a promise-backed future immediately.
        // Its lifetime must not depend on a blocked caller or held I/O mutex.
        InteractionStart interactionStart_;
        bool providerInteractions_ = false;
        // Progress is monotonic work completed, distinct from host liveness.
        std::function<void(std::uint64_t)> progress_;
        struct Progress
        {
            std::uint64_t bytesDone_ = 0, itemsDone_ = 0, itemsTotal_ = 0;
            std::optional<std::uint64_t> bytesTotal_;
            std::string currentItem_;
            bool verifying_ = false;
            // A change made of several byte-counted stages. bytesDone_ and
            // bytesTotal_ describe the stage, work the share of all of them.
            enum class Stage { None, Inputs, Original, Rewriting, Verifying, Saving };
            Stage stage_ = Stage::None;
            std::optional<std::uint64_t> workDone_, workTotal_;
        };
        // Structured work progress for providers that know their input totals.
        std::function<void(const Progress&)> reportProgress_;
        std::size_t EnumerationLimit() const
        {
            return workload_.IsAutomatic() ? std::min(maxEnumerationEntries_,
                static_cast<std::size_t>(std::min<std::uint64_t>(workload_.automaticEntries_, std::numeric_limits<std::size_t>::max()))) : maxEnumerationEntries_;
        }
        static OperationContext WithStallLimit(std::stop_token Stop, ProgressClock::Clock::duration Limit)
        {
            OperationContext Context;
            Context.stopToken_ = std::move(Stop);
            Context.progressClock_ = std::make_shared<ProgressClock>(Limit);
            return Context;
        }
        // A unit of bounded work finished.
        void Advance() const { if (progressClock_) progressClock_->Advance(); }
        // For one provider call that cannot report progress: it gets the stall limit as its deadline.
        OperationContext Bounded() const
        {
            auto Context = *this;
            if (progressClock_)
                Context.deadline_ = std::min(deadline_, ProgressClock::Clock::now() + progressClock_->Limit());
            return Context;
        }
        std::optional<Error> Check(const ProviderId& Provider) const
        {
            if (stopToken_.stop_requested())
                return Error{ErrorCategory::Cancelled, "cancelled", Provider};
            if (std::chrono::steady_clock::now() >= deadline_ || (progressClock_ && progressClock_->Stalled()))
                return Error{ErrorCategory::Unavailable, "deadline-exceeded", Provider, {}, true, "retry"};
            return {};
        }
        // For long loops between bounded I/O units: a paused job stops working
        // here, while its cancellation and deadline stay effective.
        std::optional<Error> CheckOrWait(const ProviderId& Provider) const
        {
            while (pauseRequested_ && pauseRequested_())
            {
                if (auto Stop = Check(Provider)) return Stop;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return Check(Provider);
        }
    };

    // MSVC's std::map move constructor allocates a sentinel node and is not noexcept. A vector of
    // snapshots then deep-copies every string and hint on each reallocation (move_if_noexcept).
    // Only allocation failure can throw here, which terminates like any other out-of-memory path.
    struct EntryHints : std::map<std::string, std::string>
    {
        using Base = std::map<std::string, std::string>;
        using Base::Base;
        using Base::operator=;
        EntryHints() = default;
        EntryHints(const Base& Other) : Base(Other) {}
        EntryHints(Base&& Other) noexcept : Base(std::move(Other)) {}
        EntryHints(const EntryHints&) = default;
        EntryHints(EntryHints&& Other) noexcept : Base(std::move(static_cast<Base&>(Other))) {}
        EntryHints& operator=(const EntryHints&) = default;
        EntryHints& operator=(EntryHints&& Other) noexcept { Base::operator=(std::move(static_cast<Base&>(Other))); return *this; }
    };

    struct EntrySnapshot
    {
        ResourceId id_;
        Locator locator_;
        std::string name_;
        bool directory_ = false;
        std::uint64_t size_ = 0;
        std::uint32_t attributes_ = 0;
        // 여러 위치 결과(평면 보기 · 색인 검색)의 로컬 · SMB 항목: 위치(locator_.root_)가 그대로 항목의 파일 시스템 경로다.
        // 행마다 "filesystemPath" 힌트로 경로를 한 번 더 복사하지 않는다(300만 행에서 약 0.8 GB). FilesystemPath()로 읽는다.
        bool locatorIsPath_ = false;
        std::int64_t createdUtcMs_ = 0;
        std::int64_t modifiedUtcMs_ = 0;
        // Provider-specific presentation hints; no native pointer crosses the boundary.
        EntryHints hints_;
    };
    static_assert(std::is_nothrow_move_constructible_v<EntrySnapshot> && std::is_nothrow_move_assignable_v<EntrySnapshot>,
        "Vectors of snapshots must move, not copy, on reallocation");
    // 항목 자신의 파일 시스템 경로: 셸 항목은 "filesystemPath" 힌트, 여러 위치 결과는 위치 자체다.
    // 일반 폴더 목록의 항목은 nullptr이다(현재 폴더와 이름으로 만든다).
    inline const std::string* FilesystemPath(const EntrySnapshot& Entry)
    {
        if (const auto It = Entry.hints_.find("filesystemPath"); It != Entry.hints_.end()) return &It->second;
        return Entry.locatorIsPath_ && (Entry.locator_.kind_ == LocatorKind::Local || Entry.locator_.kind_ == LocatorKind::Smb)
            ? &Entry.locator_.root_ : nullptr;
    }
    // A bounded mutation enumeration may keep verified deletion handles in its
    // execution scope. Snapshots remain values; no handle is persisted in them.
    class IRemovalPreparation
    {
    public:
        virtual ~IRemovalPreparation() = default;
        virtual Result<EntrySnapshot> Prepare(EntrySnapshot Entry, const OperationContext& Context) = 0;
    };
    struct EntryPage
    {
        std::vector<EntrySnapshot> entries_;
        std::optional<ResourceRevision> revision_;
        bool end_ = false;
        // A fresh enumeration obtained metadata and revisions from each opened
        // child. Cached, shell and listing-only pages leave this unset.
        bool verifiedChildMetadata_ = false;
    };
    struct ReadChunk
    {
        std::vector<std::byte> bytes_;
        bool eof_ = false;
    };
    enum class ReadAccess { Unknown, Sequential, ForwardSeek, RandomAccess, Materialized };
    enum class BatchSupport { None, Emulated, Native };
    enum class ProviderConcurrency { SerializedPerModule, SerializedPerSession, IndependentReaders };
    enum class CommitSemantics { ReadOnly, BestEffort, AtomicReplace };
    struct EngineConstraints
    {
        std::optional<std::uint64_t> maxFileBytes_, maxEntries_;
        std::optional<std::size_t> maxNameBytes_;
        std::string reason_;
    };
    struct ProviderCapabilities
    {
        ReadAccess read_ = ReadAccess::Unknown;
        BatchSupport batch_ = BatchSupport::None;
        ProviderConcurrency concurrency_ = ProviderConcurrency::SerializedPerModule;
        CommitSemantics commit_ = CommitSemantics::ReadOnly;
        EngineConstraints constraints_;
    };
    struct EntryId
    {
        std::string sessionEpoch_;
        ResourceRevision containerRevision_;
        std::string token_;
        bool operator==(const EntryId&) const = default;
    };
    enum class Operation { Enumerate, Stat, OpenRead, Write };
    enum class Availability { Supported, Conditional, Unsupported };
    struct SupportDecision
    {
        Availability availability_ = Availability::Unsupported;
        std::string reason_;
        bool requiresMaterialization_ = false;
        bool requiresUserInteraction_ = false;
        std::vector<std::string> constraints_;
    };

    class IEntryCursor
    {
    public:
        virtual ~IEntryCursor() = default;
        // One outstanding Next per cursor. Pages are values owned by the caller.
        virtual Task<EntryPage> Next(std::size_t MaxItems, OperationContext Context) = 0;
    };
    class IReadStream
    {
    public:
        virtual ~IReadStream() = default;
        // One outstanding operation per stream; every OpenRead creates a new cursor.
        virtual bool CanSeek() const = 0;
        // CanSeek alone does not prove direct/random access to the source.
        virtual ReadAccess Access() const { return ReadAccess::Unknown; }
        virtual Task<ReadChunk> Read(std::size_t MaxBytes, OperationContext Context) = 0;
        virtual Task<Unit> Seek(std::uint64_t Offset, OperationContext Context) = 0;
        // A key which lets the server of this file copy it to Destination without
        // sending the bytes to this computer. No value: use Read. Never an error.
        virtual std::shared_ptr<const ServerCopyKey> RequestServerCopyKey(const Locator&, OperationContext) { return {}; }
    };
    struct PresentationColumn { std::string key_, title_, valueKey_; std::uint32_t flags_ = 0; };
    struct ProducedContent
    {
        std::string path_;
        std::shared_ptr<void> lifetime_;
    };
    struct ContentProducer
    {
        // The writer supplies a nonexistent file in its pinned private directory.
        // Success means fully validated contents; failure must never be published.
        std::function<Result<Unit>(const std::string&, OperationContext)> produce_;
        // A batch producer may instead transfer one regular file from its pinned
        // private directory on the supplied destination volume. The lease keeps
        // that directory pinned until the writer validates and adopts the file.
        std::function<Result<ProducedContent>(const std::string&, OperationContext)> take_;
        // A native copy can create the stage itself. Report the output identity
        // from its open handle, even if copying fails after the file is created.
        std::function<Result<Unit>(const std::string&, OperationContext, std::string&)> copyToNewFile_;
        // Path-based remote transfers can continue a tagged stage. A move can
        // leave that stage as the only surviving copy, even on a failed RPC.
        bool remoteDownload_ = false, nativeUpload_ = false, providerMove_ = false;
        std::optional<CopyResumeSource> resume_;
    };
    class IStorageProvider
    {
    public:
        virtual ~IStorageProvider() = default;
        // A copied mount-time schema; this accessor performs no I/O.
        virtual std::vector<PresentationColumn> Columns() const { return {}; }
        virtual ProviderId Id() const = 0;
        // Independent read sessions may be owned by different copy workers.
        virtual bool SupportsParallelReads() const { return false; }
        // Only fresh mutation enumerations qualify. Selected/cached roots still
        // require Stat, and opened content/mutation handles recheck the revision.
        virtual bool SupportsFreshEnumerationMetadata() const { return false; }
        virtual ProviderCapabilities Capabilities() const { return {}; }
        // Optional native metadata must be available from the source endpoint,
        // not merely implemented by the destination's write engine.
        struct CopyExtras { bool acl_ = false, streams_ = false; };
        virtual Task<CopyExtras> CopyExtrasAt(Locator, OperationContext) { return Ready<CopyExtras>(CopyExtras{}); }
        virtual Task<SupportDecision> Supports(Operation Request, OperationContext Context) = 0;
        virtual Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext Context) = 0;
        virtual Task<EntrySnapshot> Stat(ResourceId Resource, OperationContext Context) = 0;
        virtual Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Resource, OperationContext Context) = 0;
        // Explicit copy coordinators may prepare ordered archive reads. Ordinary
        // providers retain independent OpenRead calls and require no setup.
        virtual bool UsesOrderedReads() const { return false; }
        virtual Task<Unit> PrepareReadBatch(std::vector<EntrySnapshot>, OperationContext) { return Ready<Unit>(Unit{}); }
        virtual Task<Unit> FinishReadBatch(OperationContext) { return Ready<Unit>(Unit{}); }
        virtual Task<std::optional<ContentProducer>> PrepareContent(ResourceId, OperationContext)
        { return Ready<std::optional<ContentProducer>>(std::optional<ContentProducer>{}); }

        // Resolve a locator at a new operation boundary. Callers still compare
        // the captured revision before mutating or reading selected content.
        virtual Task<EntrySnapshot> Resolve(Locator, OperationContext)
        { return Ready<EntrySnapshot>(Error{ErrorCategory::Unsupported, "resolve-unavailable", Id()}); }
    };
    class IContentSource
    {
    public:
        virtual ~IContentSource() = default;
        virtual EntrySnapshot Describe() const = 0;
        virtual Task<std::shared_ptr<IReadStream>> OpenRead(OperationContext Context) = 0;
        virtual Task<Unit> Verify(OperationContext)
        { return Ready<Unit>(Error{ErrorCategory::Unsupported, "content-verification-unavailable"}); }
    };
    class ISelectionManifest;
    struct CommandContext
    {
        std::string tabId_;
        Locator location_;
        std::vector<ResourceId> selection_;
        std::shared_ptr<ISelectionManifest> selectionManifest_;
    };

    class IProviderRegistry
    {
    public:
        virtual ~IProviderRegistry() = default;
        virtual Result<Unit> Register(std::shared_ptr<IStorageProvider> Provider) = 0;
        virtual Result<std::shared_ptr<IStorageProvider>> Resolve(const ProviderId& Id) const = 0;
    };
    class ProviderRegistry final : public IProviderRegistry
    {
    public:
        Result<Unit> Register(std::shared_ptr<IStorageProvider> Provider) override
        {
            if (!Provider || Provider->Id().value_.empty())
                return Error{ErrorCategory::InvalidRequest, "invalid-provider"};
            std::lock_guard Lock(mutex_);
            const auto Id = Provider->Id();
            if (!providers_.emplace(Id.value_, std::move(Provider)).second)
                return Error{ErrorCategory::InvalidRequest, "duplicate-provider", Id};
            return Unit{};
        }
        Result<std::shared_ptr<IStorageProvider>> Resolve(const ProviderId& Id) const override
        {
            std::lock_guard Lock(mutex_);
            const auto It = providers_.find(Id.value_);
            if (It == providers_.end())
                return Error{ErrorCategory::NotFound, "provider-not-registered", Id};
            return It->second;
        }
    private:
        mutable std::mutex mutex_;
        std::map<std::string, std::shared_ptr<IStorageProvider>> providers_;
    };

    // Length framing preserves container boundaries, delimiters and UTF-8 bytes.
    // This is a versioned persistence format, not a display path or a stable ID.
    inline void AppendField(std::string& Output, std::string_view Field)
    {
        Output += std::to_string(Field.size()) + ":";
        Output.append(Field);
    }
    inline bool TakeField(std::string_view& Input, std::string& Output)
    {
        const auto Colon = Input.find(':');
        if (Colon == std::string_view::npos || Colon == 0 || Colon > 7)
            return false;
        std::size_t Size = 0;
        for (std::size_t Index = 0; Index < Colon; ++Index)
        {
            if (Input[Index] < '0' || Input[Index] > '9')
                return false;
            Size = Size * 10 + static_cast<std::size_t>(Input[Index] - '0');
        }
        Input.remove_prefix(Colon + 1);
        if (Size > Input.size())
            return false;
        Output.assign(Input.substr(0, Size));
        Input.remove_prefix(Size);
        return true;
    }
    inline std::string Serialize(const Locator& Value)
    {
        std::string Output = "hcl1";
        AppendField(Output, std::to_string(static_cast<int>(Value.kind_)));
        AppendField(Output, Value.root_);
        for (const auto& Hop : Value.nesting_)
        {
            AppendField(Output, Hop.provider_);
            AppendField(Output, Hop.entry_);
        }
        return Output;
    }
    inline Result<Locator> ParseLocator(std::string_view Input)
    {
        const auto Invalid = Error{ErrorCategory::InvalidRequest, "invalid-locator"};
        if (Input.size() > 1024 * 1024 || !Input.starts_with("hcl1"))
            return Invalid;
        Input.remove_prefix(4);
        std::string Kind;
        Locator Value;
        if (!TakeField(Input, Kind) || Kind.size() != 1 || Kind[0] < '0' || Kind[0] > '4'
            || !TakeField(Input, Value.root_) || Value.root_.empty())
            return Invalid;
        Value.kind_ = static_cast<LocatorKind>(Kind[0] - '0');
        while (!Input.empty())
        {
            ContainerHop Hop;
            if (Value.nesting_.size() >= 32 || !TakeField(Input, Hop.provider_) || Hop.provider_.empty()
                || !TakeField(Input, Hop.entry_) || Hop.entry_.empty())
                return Invalid;
            Value.nesting_.push_back(std::move(Hop));
        }
        if ((Value.kind_ == LocatorKind::Archive) != !Value.nesting_.empty())
            return Invalid;
        return Value;
    }
    inline std::string Serialize(const ResourceId& Value)
    {
        std::string Output = "hci1";
        AppendField(Output, Value.providerId_.value_);
        AppendField(Output, Value.key_);
        AppendField(Output, Value.scope_ == IdentityScope::Persistent ? "p" : "s");
        AppendField(Output, Value.revision_ ? "1" : "0");
        if (Value.revision_)
            AppendField(Output, Value.revision_->token_);
        return Output;
    }
    inline Result<ResourceId> ParseResourceId(std::string_view Input)
    {
        const auto Invalid = Error{ErrorCategory::InvalidRequest, "invalid-resource-id"};
        if (Input.size() > 1024 * 1024 || !Input.starts_with("hci1"))
            return Invalid;
        Input.remove_prefix(4);
        ResourceId Value;
        std::string Scope, Revision;
        if (!TakeField(Input, Value.providerId_.value_) || Value.providerId_.value_.empty()
            || !TakeField(Input, Value.key_) || Value.key_.empty() || !TakeField(Input, Scope)
            || (Scope != "p" && Scope != "s") || !TakeField(Input, Revision) || (Revision != "0" && Revision != "1"))
            return Invalid;
        Value.scope_ = Scope == "p" ? IdentityScope::Persistent : IdentityScope::NavigationSession;
        if (Revision == "1")
        {
            ResourceRevision Token;
            if (!TakeField(Input, Token.token_))
                return Invalid;
            Value.revision_ = std::move(Token);
        }
        if (!Input.empty())
            return Invalid;
        return Value;
    }
}
