#include "jobScheduler.hpp"
#include "remotePath.hpp"
#include <condition_variable>
#include "itemOutcomeStore.hpp"
#include "writeRecovery.hpp"
#include <stdexcept>
#include <random>
#include <set>
#include "providerInteractionTask.hpp"
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace hc::operations
{
    using storage::ErrorCategory;

    std::string FileOperationPath(std::string Path)
    {
        if (Path.empty() || Path.size() > 131072 || Path.find('\0') != std::string::npos) return {};
        if (Path.starts_with(R"(sftp:\\)") || Path.starts_with(R"(hc:\\)") || Path.starts_with("sftp://") || Path.starts_with("hc://"))
            return RemoteKey(std::move(Path));
        std::replace(Path.begin(), Path.end(), '/', '\\');
        for (auto& Letter : Path) if (Letter >= 'A' && Letter <= 'Z') Letter += 'a' - 'A';
        if (Path.starts_with(R"(\\?\unc\)")) Path = R"(\\)" + Path.substr(8);
        else if (Path.starts_with(R"(\\?\)")) Path.erase(0, 4);
#if defined(_WIN32)
        // Windows case matching includes non-ASCII names. Keep the core API UTF-8.
        const auto Count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Path.data(), int(Path.size()), nullptr, 0);
        if (!Count) return {};
        std::wstring Wide(Count, L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Path.data(), int(Path.size()), Wide.data(), Count);
        const auto FoldedCount = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, Wide.data(), Count, nullptr, 0, nullptr, nullptr, 0);
        if (!FoldedCount) return {};
        std::wstring Folded(FoldedCount, L'\0');
        LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, Wide.data(), Count, Folded.data(), FoldedCount, nullptr, nullptr, 0);
        const auto Bytes = WideCharToMultiByte(CP_UTF8, 0, Folded.data(), FoldedCount, nullptr, 0, nullptr, nullptr);
        if (!Bytes) return {};
        Path.resize(Bytes); WideCharToMultiByte(CP_UTF8, 0, Folded.data(), FoldedCount, Path.data(), Bytes, nullptr, nullptr);
        for (auto& Letter : Path) if (Letter >= 'A' && Letter <= 'Z') Letter += 'a' - 'A';
#endif
        std::string Root;
        std::size_t Start = 0;
        if (Path.size() == 2 && Path[1] == ':') return Path; // Already-normalized volume root.
        if (Path.size() >= 3 && Path[1] == ':' && Path[2] == '\\') { Root = Path.substr(0, 2); Start = 3; }
        else if (Path.starts_with(R"(\\)")) {
            const auto Server = Path.find('\\', 2);
            if (Server == std::string::npos || Server == 2) return {};
            const auto Share = Path.find('\\', Server + 1);
            Root = Path.substr(0, Share);
            if (Root.size() == Server + 1) return {};
            Start = Share == std::string::npos ? Path.size() : Share + 1;
        } else return {};
        std::vector<std::string> Parts;
        while (Start < Path.size()) {
            const auto End = Path.find('\\', Start); const auto Part = Path.substr(Start, End - Start);
            if (Part == "..") { if (!Parts.empty()) Parts.pop_back(); }
            else if (!Part.empty() && Part != ".") Parts.push_back(Part);
            if (End == std::string::npos) break;
            Start = End + 1;
        }
        for (const auto& Part : Parts) Root += '\\' + Part;
        return Root;
    }
    bool IsTerminal(JobState State) { return State == JobState::Completed || State == JobState::Failed || State == JobState::Cancelled; }
    const char* StateName(JobState State)
    {
        switch (State)
        {
        case JobState::Queued: return "queued";
        case JobState::Preparing: return "preparing";
        case JobState::Running: return "running";
        case JobState::WaitingForUser: return "waiting-for-user";
        case JobState::Paused: return "paused";
        case JobState::Committing: return "committing";
        case JobState::Completed: return "completed";
        case JobState::Failed: return "failed";
        case JobState::Cancelled: return "cancelled";
        }
        return "invalid";
    }
    namespace
    {
        bool IsPathLane(std::string_view Lane) { return Lane.starts_with("path:") || Lane.starts_with("digits:"); }
        struct Job
        {
            JobRequest request_;
            std::unique_ptr<IJobTask> task_;
            std::shared_ptr<IExternalJob> external_;
            JobResult result_;
            std::stop_source stop_, pauseSignal_;
            std::unique_ptr<std::stop_callback<std::function<void()>>> externalStop_;
            std::promise<JobResult> promise_;
            std::shared_future<JobResult> future_ = promise_.get_future().share();
            std::optional<InteractionAnswer> answer_;
            JobState resume_ = JobState::Preparing;
            bool executing_ = false;
            bool lanesHeld_ = false;
            bool commitEntered_ = false;
            bool itemsOpened_ = false;
            bool admitted_ = false;
            bool receiptSaved_ = false;
            bool forcePathWait_ = false;
            std::uint64_t interactionSequence_ = 0;
            std::chrono::steady_clock::time_point readyAt_{};
        };
        Error Missing() { return {ErrorCategory::NotFound, "job-not-found"}; }
        Error Closed() { return {ErrorCategory::InvalidRequest, "job-terminal"}; }
        Result<storage::Unit> NormalizeLanes(std::vector<std::string>& Lanes, bool ReadOnly = false)
        {
            for (auto& Lane : Lanes) {
                const bool Prefix = Lane.starts_with("digits:");
                const bool PathLane = Lane.starts_with("path:");
                if (Lane.empty() || Lane.size() > (Prefix || PathLane ? 131079 : 1024)
                    || (ReadOnly && !PathLane && !Prefix) || (Prefix && !ReadOnly))
                    return Error{ErrorCategory::InvalidRequest, "invalid-resource-lane"};
                if (PathLane || Prefix) {
                    auto Path = FileOperationPath(Lane.substr(Prefix ? 7 : 5));
                    if (Path.empty()) return Error{ErrorCategory::InvalidRequest, "invalid-resource-path"};
                    Lane = (Prefix ? "digits:" : "path:") + Path;
                }
            }
            std::sort(Lanes.begin(), Lanes.end());
            Lanes.erase(std::unique(Lanes.begin(), Lanes.end()), Lanes.end());
            return storage::Unit{};
        }
        std::int64_t Number(std::uint64_t Value) { return static_cast<std::int64_t>(std::min(Value, static_cast<std::uint64_t>(INT64_MAX))); }
    }
    bool JobWait::IsPathConflict() const { return reason_ == JobWaitReason::Resource && IsPathLane(resource_); }
    bool CanForcePathWait(const JobSnapshot& Snapshot)
    {
        return !IsTerminal(Snapshot.state_) && Snapshot.state_ != JobState::Paused && Snapshot.state_ != JobState::WaitingForUser
            && !Snapshot.deferred_ && !Snapshot.pauseRequested_ && !Snapshot.cancelRequested_
            && !Snapshot.wait_.jobId_.empty() && Snapshot.wait_.IsPathConflict();
    }
    namespace
    {
        JobResult JournalRecord(const JobResult& Value)
        {
            JobResult Record;
            Record.snapshot_ = Value.snapshot_; Record.cleanupErrors_ = Value.cleanupErrors_;
            Record.outcomes_ = Value.outcomes_; Record.writes_ = Value.writes_;
            // An outcome ledger is authoritative. The first 200 UI preview rows
            // are neither encoded nor read by the journal; copying all of them
            // before every tiny task step costs millions of path allocations.
            if (!Record.outcomes_) Record.items_ = Value.items_;
            return Record;
        }
    }
    struct JobScheduler::State
    {
        std::mutex mutex_;
        std::condition_variable changed_;
        std::map<std::string, std::shared_ptr<Job>> jobs_;
        // Retained history must not be copied/scanned into each scheduling turn.
        std::map<std::string, std::shared_ptr<Job>> activeJobs_;
        std::map<std::string, std::size_t> laneLimits_;
        using Claims = std::map<std::string, std::set<Job*>>;
        Claims writers_, readers_;
        std::shared_ptr<commands::EventHub> events_;
        std::shared_ptr<IJobJournal> journal_;
        std::shared_ptr<IJobQuestions> questions_;
        std::deque<commands::EventEnvelope> notifications_;
        bool draining_ = false;
        bool stopping_ = false;
        std::size_t maxJobs_ = 1024;
        std::string lastPicked_;
        std::uint64_t dropped_ = 0, nextOrder_ = 0;
        std::size_t concurrencyLimit_ = 2, workerCount_ = 2, admitted_ = 0;

        void notify(Job& Value, const std::string& EventId, bool Progress = false)
        {
            auto& Snapshot = Value.result_.snapshot_;
            Snapshot.updated_ = std::chrono::steady_clock::now();
            Snapshot.cancelRequested_ |= Value.stop_.stop_requested();
            if (!Snapshot.external_) {
                const auto Elapsed = std::chrono::duration<double>(Snapshot.updated_ - Snapshot.submitted_).count();
                Snapshot.bytesPerSecond_ = Elapsed > 0 ? Snapshot.progress_.bytesDone_ / Elapsed : 0;
            }
            commands::EventEnvelope Event;
            Event.id_ = EventId;
            Event.producer_ = "operation-scheduler";
            Event.correlationId_ = Snapshot.correlationId_;
            Event.causationId_ = Snapshot.id_;
            Event.progress_ = Progress;
            Event.payload_ = {{"job", Snapshot.id_}, {"state", std::string(StateName(Snapshot.state_))},
                {"bytes", Number(Snapshot.progress_.bytesDone_)}, {"completed", Number(Snapshot.completedItems_)},
                {"skipped", Number(Snapshot.skippedItems_)}, {"failed", Number(Snapshot.failedItems_)},
                {"code", Snapshot.error_ ? Snapshot.error_->code_ : std::string{}}};
            if (Snapshot.interaction_) Event.payload_["interaction"] = Snapshot.interaction_->id_;
            // Observations are bounded; snapshots and completion are authoritative.
            if (notifications_.size() == 4096) { notifications_.pop_front(); ++dropped_; }
            notifications_.push_back(std::move(Event));
        }
        void transition(Job& Value, JobState Next)
        {
            if (Value.result_.snapshot_.state_ == Next) return;
            Value.result_.snapshot_.state_ = Next;
            if (IsTerminal(Next)) activeJobs_.erase(Value.result_.snapshot_.id_);
            if (Next == JobState::Paused || Next == JobState::WaitingForUser || IsTerminal(Next)) releaseSlot(Value);
            notify(Value, IsTerminal(Next) ? "job." + std::string(StateName(Next)) : "job.changed");
        }
        void releaseSlot(Job& Value)
        {
            if (!Value.admitted_) return;
            Value.admitted_ = false;
            if (!Value.result_.snapshot_.foreground_) --admitted_;
        }
        void setWait(Job& Value, JobWait Wait = {})
        {
            auto& Current = Value.result_.snapshot_.wait_;
            if (Current == Wait) return;
            Current = std::move(Wait);
            notify(Value, "job.changed");
        }
        static Job* blocker(const Claims& Occupied, const std::string& Lane, std::size_t Limit, Job* Self, bool IgnoreForced = false)
        {
            const auto Blocks = [Self, IgnoreForced](Job* Owner) { return Owner != Self && !(IgnoreForced && Owner->forcePathWait_); };
            const auto Other = [&](const auto& Owners) -> Job* {
                const auto Found = std::ranges::find_if(Owners, Blocks);
                return Found == Owners.end() ? nullptr : *Found;
            };
            const auto Exact = Occupied.find(Lane);
            if (Exact != Occupied.end() && Exact->second.size() - Exact->second.count(Self) >= Limit
                && (!IgnoreForced || static_cast<std::size_t>(std::ranges::count_if(Exact->second, Blocks)) >= Limit))
                return Other(Exact->second);
            // A filename prefix covers numbered archive companions, including files
            // first created after the archive was opened.
            const bool PrefixRead = Lane.starts_with("digits:");
            if (!PrefixRead && !Lane.starts_with("path:")) return nullptr;
            const auto PrefixPath = PrefixRead ? "path:" + Lane.substr(7) : std::string{};
            const auto& Path = PrefixRead ? PrefixPath : Lane;
            if (!PrefixRead) {
                for (auto It = Occupied.lower_bound("digits:"); It != Occupied.end() && It->first.starts_with("digits:"); ++It) {
                    const std::string_view Prefix(It->first.data() + 7, It->first.size() - 7);
                    const auto Name = std::string_view(Path).substr(5);
                    if ((Name.starts_with(Prefix) && Name.size() > Prefix.size()
                        && Name[Prefix.size()] >= '0' && Name[Prefix.size()] <= '9') || (Prefix.starts_with(Name) && Prefix.size() > Name.size() && Prefix[Name.size()] == '\\'))
                        if (auto* Owner = Other(It->second)) return Owner;
                }
            }
            // Only visit ancestors and the contiguous range of descendants.
            const auto Prefix = PrefixRead ? Path : Path + '\\';
            for (auto Child = Occupied.lower_bound(PrefixRead ? Prefix + '0' : Prefix); Child != Occupied.end() && Child->first.starts_with(Prefix); ++Child) {
                if (PrefixRead && Child->first[Prefix.size()] > '9') break;
                if (auto* Owner = Other(Child->second)) return Owner;
            }
            for (auto End = Path.find('\\', 5); End != std::string::npos; End = Path.find('\\', End + 1)) {
                const auto Parent = Occupied.find(Path.substr(0, End));
                if (Parent != Occupied.end())
                    if (auto* Owner = Other(Parent->second)) return Owner;
            }
            return nullptr;
        }
        bool acquire(Job& Value)
        {
            if (Value.lanesHeld_) return true;
            for (const auto& Lane : Value.request_.resourceLanes_) {
                if (Value.forcePathWait_ && IsPathLane(Lane)) continue;
                const auto Limit = laneLimits_.contains(Lane) ? laneLimits_.at(Lane) : 1;
                auto* Owner = blocker(writers_, Lane, Limit, nullptr);
                if (!Owner) Owner = blocker(readers_, Lane, 1, nullptr);
                if (Owner) { setWait(Value, {JobWaitReason::Resource, Owner->result_.snapshot_.id_, Lane}); return false; }
            }
            if (!Value.forcePathWait_) for (const auto& Lane : Value.request_.readLanes_) {
                if (auto* Owner = blocker(writers_, Lane, 1, nullptr)) {
                    setWait(Value, {JobWaitReason::Resource, Owner->result_.snapshot_.id_, Lane}); return false;
                }
            }
            // Even a forced job blocks ordinary jobs from acquiring overlapping paths.
            for (const auto& Lane : Value.request_.resourceLanes_) writers_[Lane].insert(&Value);
            for (const auto& Lane : Value.request_.readLanes_) readers_[Lane].insert(&Value);
            Value.lanesHeld_ = true;
            return true;
        }
        bool tryReserveWrite(Job& Value, std::string Lane)
        {
            if (!Value.lanesHeld_) return false;
            auto& Lanes = Value.request_.resourceLanes_;
            if (std::ranges::find(Lanes, Lane) != Lanes.end()) return true;
            if (blocker(writers_, Lane, 1, &Value) || blocker(readers_, Lane, 1, &Value)) return false;
            Lanes.push_back(std::move(Lane));
            writers_[Lanes.back()].insert(&Value);
            return true;
        }
        bool narrowPaths(Job& Value, std::optional<std::vector<std::string>> Writes, std::optional<std::vector<std::string>> Reads)
        {
            const auto Covered = [](const auto& Previous, const auto& Next) {
                return !Next || std::ranges::all_of(*Next, [&](const auto& Lane) {
                    if (std::ranges::find(Previous, Lane) != Previous.end()) return true;
                    if (!Lane.starts_with("path:")) return false;
                    for (auto End = Lane.find_last_of('\\'); End != std::string::npos && End >= 5; End = Lane.rfind('\\', End - 1))
                        if (std::ranges::find(Previous, Lane.substr(0, End)) != Previous.end()) return true;
                    return false;
                });
            };
            if (!Value.lanesHeld_ || !Covered(Value.request_.resourceLanes_, Writes) || !Covered(Value.request_.readLanes_, Reads)) return false;
            if (Writes) for (const auto& Lane : *Writes) {
                const bool Path = IsPathLane(Lane);
                if (Path && Value.forcePathWait_) continue;
                const auto Limit = laneLimits_.contains(Lane) ? laneLimits_.at(Lane) : 1;
                // A forced job can overlap a claim we already hold. Refining that claim
                // cannot introduce an overlap with it that did not already exist.
                if (blocker(writers_, Lane, Limit, &Value, Path) || blocker(readers_, Lane, 1, &Value, Path)) return false;
            }
            release(Value);
            if (Writes) Value.request_.resourceLanes_ = std::move(*Writes);
            if (Reads) Value.request_.readLanes_ = std::move(*Reads);
            for (const auto& Lane : Value.request_.resourceLanes_) writers_[Lane].insert(&Value);
            for (const auto& Lane : Value.request_.readLanes_) readers_[Lane].insert(&Value);
            Value.lanesHeld_ = true;
            return true;
        }
        void release(Job& Value)
        {
            if (!Value.lanesHeld_) return;
            const auto Release = [&](Claims& Occupied, const auto& Lanes) {
                for (const auto& Lane : Lanes) {
                    auto Entry = Occupied.find(Lane);
                    Entry->second.erase(&Value);
                    if (Entry->second.empty()) Occupied.erase(Entry);
                }
            };
            Release(writers_, Value.request_.resourceLanes_);
            Release(readers_, Value.request_.readLanes_);
            Value.lanesHeld_ = false;
        }
    };

    std::shared_ptr<commands::EventHub> JobScheduler::Events() const { return state_->events_; }

    JobScheduler::JobScheduler(std::shared_ptr<commands::EventHub> Events, std::size_t WorkerCount, std::size_t MaxRetainedJobs, std::shared_ptr<IJobJournal> Journal, std::shared_ptr<IJobQuestions> Questions)
        : state_(std::make_shared<State>())
    {
        if (!Events || !WorkerCount || WorkerCount > 64 || !MaxRetainedJobs || MaxRetainedJobs > 65536)
            throw std::invalid_argument("invalid-scheduler-options");
        state_->events_ = std::move(Events);
        state_->journal_ = std::move(Journal);
        state_->questions_ = std::move(Questions);
        state_->maxJobs_ = MaxRetainedJobs;
        state_->concurrencyLimit_ = state_->workerCount_ = WorkerCount;
        try { for (std::size_t Index = 0; Index < WorkerCount; ++Index) workers_.emplace_back([Shared = state_] { run(Shared); }); }
        catch (...) { Shutdown(); throw; }
    }
    JobScheduler::~JobScheduler() { Shutdown(); }

    std::shared_ptr<void> JobScheduler::TryReadPath(std::string Path)
    {
        auto Reader = std::make_shared<Job>();
        Reader->request_.readLanes_ = {"path:" + Path};
        if (!NormalizeLanes(Reader->request_.readLanes_, true).HasValue()) return {};
        Reader->result_.snapshot_.id_ = "playback";
        {
            std::lock_guard Lock(state_->mutex_);
            if (state_->stopping_ || State::blocker(state_->writers_, Reader->request_.readLanes_.front(), 1, nullptr)) return {};
            state_->readers_[Reader->request_.readLanes_.front()].insert(Reader.get());
            Reader->lanesHeld_ = true;
        }
        return std::shared_ptr<void>(Reader.get(), [Shared = state_, Reader](void*) {
            std::lock_guard Lock(Shared->mutex_);
            Shared->release(*Reader);
            Shared->changed_.notify_all();
        });
    }

    std::vector<JobHandle> JobScheduler::Handles() const
    {
        std::lock_guard Lock(state_->mutex_);
        std::vector<JobHandle> Handles;
        for (const auto& [Id, Value] : state_->jobs_) Handles.push_back({Id, Value->future_});
        return Handles;
    }

    Result<JobHandle> JobScheduler::Submit(JobRequest Request, std::unique_ptr<IJobTask> Task)
    {
        if (!Task || !Request.maxItemResults_ || Request.maxRetries_ > 16
            || Request.initialRetryDelay_.count() < 1 || Request.maximumRetryDelay_ < Request.initialRetryDelay_
            || Request.maximumRetryDelay_ > std::chrono::minutes(1))
            return Error{ErrorCategory::InvalidRequest, "invalid-job-request"};
        return add(std::move(Request), std::move(Task), {});
    }
    Result<JobHandle> JobScheduler::Attach(JobRequest Request, std::shared_ptr<IExternalJob> Owner)
    {
        if (!Owner || !Request.resourceLanes_.empty() || !Request.readLanes_.empty())
            return Error{ErrorCategory::InvalidRequest, "invalid-job-request"};
        return add(std::move(Request), {}, std::move(Owner));
    }
    Result<storage::Unit> JobScheduler::Report(const std::string& Id, const std::function<void(JobSnapshot&)>& Update)
    {
        {
            std::lock_guard Lock(state_->mutex_);
            const auto Found = state_->jobs_.find(Id);
            if (Found == state_->jobs_.end()) return Missing();
            auto& Value = *Found->second;
            auto& Snapshot = Value.result_.snapshot_;
            if (!Value.external_ || IsTerminal(Snapshot.state_)) return Closed();
            Update(Snapshot);
            Snapshot.id_ = Id; Snapshot.external_ = true;
            // Ending needs Complete, which also records the result.
            if (IsTerminal(Snapshot.state_)) Snapshot.state_ = JobState::Running;
            state_->notify(Value, "job.changed");
        }
        flushEvents(state_); return storage::Unit{};
    }
    Result<storage::Unit> JobScheduler::Complete(const std::string& Id, JobState State, std::vector<ItemOutcome> Items, std::optional<Error> Failure)
    {
        if (!IsTerminal(State)) return Error{ErrorCategory::InvalidRequest, "invalid-task-transition"};
        std::shared_ptr<Job> Value;
        {
            std::lock_guard Lock(state_->mutex_);
            const auto Found = state_->jobs_.find(Id);
            if (Found == state_->jobs_.end()) return Missing();
            Value = Found->second;
            if (!Value->external_ || Value->executing_ || IsTerminal(Value->result_.snapshot_.state_)) return Closed();
            Value->executing_ = true;
        }
        std::vector<Error> Cleanup;
        const auto Record = [&](auto Step) {
            try { auto Saved = Step(); if (!Saved.HasValue()) Cleanup.push_back(Saved.Failure()); }
            catch (...) { Cleanup.push_back({ErrorCategory::Unavailable, "job-journal-exception"}); }
        };
        std::shared_ptr<IItemOutcomeStore> Outcomes;
        if (state_->journal_ && !Items.empty()) Record([&]() -> Result<storage::Unit> {
            auto Opened = state_->journal_->OpenItems(Id);
            if (!Opened.HasValue()) return Opened.Failure();
            Outcomes = Opened.Value();
            if (Outcomes) {
                for (const auto& Item : Items)
                    if (auto Saved = Outcomes->Append(Item); !Saved.HasValue()) return Saved.Failure();
                return Outcomes->Flush();
            }
            return storage::Unit{};
        });
        if (Outcomes && Items.size() > 200) Items.resize(200);
        JobResult Checkpoint;
        {
            std::lock_guard Lock(state_->mutex_);
            auto& Snapshot = Value->result_.snapshot_;
            Value->result_.items_ = std::move(Items);
            Value->result_.outcomes_ = std::move(Outcomes);
            Snapshot.error_ = std::move(Failure);
            if (State == JobState::Failed && !Snapshot.error_)
                Snapshot.error_ = Error{ErrorCategory::Unavailable, Snapshot.failedItems_ ? "partial-failure" : "job-failed"};
            Snapshot.interaction_.reset(); Snapshot.wait_ = {}; Snapshot.lostUtcMs_ = 0;
            Snapshot.deferred_ = Snapshot.pauseRequested_ = false;
            Checkpoint = JournalRecord(Value->result_);
        }
        Checkpoint.snapshot_.state_ = State;
        // The work itself already ended elsewhere; a local record failure cannot turn it into a failed job.
        if (state_->journal_) Record([&] { return state_->journal_->Checkpoint(Checkpoint); });
        {
            std::lock_guard Lock(state_->mutex_);
            Value->result_.cleanupErrors_ = std::move(Cleanup);
            state_->transition(*Value, State);
            Value->promise_.set_value(Value->result_);
            Value->external_.reset();
            Value->executing_ = false;
        }
        flushEvents(state_); return storage::Unit{};
    }
    Result<JobHandle> JobScheduler::add(JobRequest Request, std::unique_ptr<IJobTask> Task, std::shared_ptr<IExternalJob> Owner)
    {
        for (const auto* Value : {&Request.metadata_.label_, &Request.metadata_.source_, &Request.metadata_.destination_, &Request.metadata_.options_, &Request.metadata_.retryOf_, &Request.metadata_.requestedBy_})
            if (Value->size() > 65536) return Error{ErrorCategory::InvalidRequest, "job-metadata-budget"};
        if (const auto Valid = NormalizeLanes(Request.resourceLanes_); !Valid.HasValue()) return Valid.Failure();
        if (const auto Valid = NormalizeLanes(Request.readLanes_, true); !Valid.HasValue()) return Valid.Failure();
        auto Value = std::make_shared<Job>();
        if (Task && Request.operation_.providerInteractions_ && !Request.operation_.interactionStart_)
            Task = std::make_unique<ProviderInteractionTask>(std::move(Task));
        Value->request_ = std::move(Request);
        Value->task_ = std::move(Task);
        Value->external_ = std::move(Owner);
        static std::atomic<std::uint64_t> NextId{0};
        auto& Snapshot = Value->result_.snapshot_;
        static const std::string Session = [] { std::random_device Random; return std::to_string(Random()) + "-" + std::to_string(Random()); }();
        Snapshot.id_ = "hc-job-" + Session + "-" + std::to_string(++NextId);
        Snapshot.correlationId_ = Value->request_.correlationId_.empty() ? Snapshot.id_ : Value->request_.correlationId_;
        Snapshot.submitted_ = std::chrono::steady_clock::now();
        Snapshot.submittedUtcMs_ = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        Snapshot.deferred_ = Value->request_.deferred_;
        Snapshot.foreground_ = Value->request_.foreground_;
        Snapshot.metadata_ = Value->request_.metadata_;
        Snapshot.external_ = Value->external_ != nullptr;
        Value->externalStop_ = std::make_unique<std::stop_callback<std::function<void()>>>(Value->request_.operation_.stopToken_, [Stop = Value->stop_]() mutable { Stop.request_stop(); });
        {
            std::lock_guard Lock(state_->mutex_);
            if (state_->stopping_) return Error{ErrorCategory::Unavailable, "scheduler-closed"};
            if (state_->jobs_.size() >= state_->maxJobs_) return Error{ErrorCategory::BudgetExceeded, "job-history-full"};
            if (!Snapshot.metadata_.retryOf_.empty()) {
                const auto Parent = state_->jobs_.find(Snapshot.metadata_.retryOf_);
                if (Parent == state_->jobs_.end()) return Missing();
                auto& Previous = Parent->second->result_.snapshot_;
                if (Parent->second->executing_ || !IsTerminal(Previous.state_) || Previous.state_ == JobState::Completed || !Previous.retriedAs_.empty())
                    return Error{ErrorCategory::InvalidRequest, "job-retry-already-submitted-or-ineligible"};
                Previous.retriedAs_ = Snapshot.id_;
                state_->notify(*Parent->second, "job.changed");
            }
            Snapshot.queueOrder_ = ++state_->nextOrder_;
            state_->jobs_.emplace(Snapshot.id_, Value);
            if (!Value->external_) try { state_->activeJobs_.emplace(Snapshot.id_, Value); }
            catch (...) { state_->jobs_.erase(Snapshot.id_); throw; }
            state_->notify(*Value, "job.changed");
        }
        state_->changed_.notify_all();
        flushEvents(state_);
        return JobHandle{Snapshot.id_, Value->future_};
    }
    Result<JobSnapshot> JobScheduler::Snapshot(const std::string& Id) const
    {
        std::lock_guard Lock(state_->mutex_);
        const auto Found = state_->jobs_.find(Id);
        return Found == state_->jobs_.end() ? Result<JobSnapshot>(Missing()) : Result<JobSnapshot>(Found->second->result_.snapshot_);
    }
    std::vector<JobSnapshot> JobScheduler::Snapshots() const
    {
        std::lock_guard Lock(state_->mutex_);
        std::vector<JobSnapshot> Values;
        for (const auto& [Id, Value] : state_->jobs_) Values.push_back(Value->result_.snapshot_);
        return Values;
    }
    Result<storage::Unit> JobScheduler::Cancel(const std::string& Id) { return Control({Id}, JobControl::Cancel); }
    Result<storage::Unit> JobScheduler::Pause(const std::string& Id, bool Paused) { return Control({Id}, Paused ? JobControl::Pause : JobControl::Resume); }
    Result<storage::Unit> JobScheduler::Control(const std::vector<std::string>& Ids, JobControl Control)
    {
        if (Ids.empty() || Ids.size() > 65536 || Control < JobControl::Start || Control > JobControl::ForcePathWait)
            return Error{ErrorCategory::InvalidRequest, "invalid-job-batch"};
        std::vector<std::shared_ptr<Job>> Values;
        std::vector<std::shared_ptr<IExternalJob>> Owners;
        std::vector<std::stop_source> PauseSignals;
        {
            std::lock_guard Lock(state_->mutex_);
            std::set<std::string> Seen;
            for (const auto& Id : Ids) {
                const auto Found = state_->jobs_.find(Id);
                if (Found == state_->jobs_.end()) return Missing();
                if (!Seen.insert(Id).second) return Error{ErrorCategory::InvalidRequest, "duplicate-job-id"};
                const auto& Snapshot = Found->second->result_.snapshot_;
                if (IsTerminal(Snapshot.state_) || Snapshot.cancelRequested_) return Closed();
                if (Control == JobControl::Start && !Snapshot.deferred_) return Error{ErrorCategory::InvalidRequest, "job-not-deferred"};
                if (Control == JobControl::ForcePathWait && !CanForcePathWait(Snapshot)) return Error{ErrorCategory::InvalidRequest, "job-not-waiting-for-path"};
                Values.push_back(Found->second);
            }
            for (const auto& Value : Values) {
                auto& Snapshot = Value->result_.snapshot_;
                if (Control == JobControl::Cancel) Snapshot.cancelRequested_ = true;
                else if (Control == JobControl::Start) Snapshot.deferred_ = false;
                else if (Control == JobControl::ForcePathWait) {
                    Value->forcePathWait_ = true;
                    state_->setWait(*Value);
                    continue;
                }
                else {
                    const bool Pause = Control == JobControl::Pause;
                    if (Pause && !Snapshot.pauseRequested_) PauseSignals.push_back(Value->pauseSignal_);
                    if (!Pause && Snapshot.pauseRequested_) Value->pauseSignal_ = std::stop_source{};
                    Snapshot.pauseRequested_ = Pause;
                    if (Value->external_) { /* its owner reports the new state */ }
                    else if (!Snapshot.pauseRequested_ && Snapshot.state_ == JobState::Paused) state_->transition(*Value, Value->resume_);
                }
                if (Value->external_) Owners.push_back(Value->external_);
                state_->notify(*Value, "job.changed");
            }
        }
        for (const auto& Owner : Owners) Owner->Control(Control);
        // Stop callbacks can call scheduler APIs: never invoke them inside its lock.
        for (auto& Signal : PauseSignals) Signal.request_stop();
        if (Control == JobControl::Cancel) for (const auto& Value : Values) Value->stop_.request_stop();
        state_->changed_.notify_all(); flushEvents(state_); return storage::Unit{};
    }
    Result<storage::Unit> JobScheduler::ReorderQueued(const std::vector<std::string>& Ids)
    {
        std::lock_guard Lock(state_->mutex_);
        std::vector<std::shared_ptr<Job>> Values;
        for (const auto& [Id, Value] : state_->jobs_) if (Value->result_.snapshot_.deferred_) Values.push_back(Value);
        if (Ids.size() != Values.size()) return Error{ErrorCategory::InvalidRequest, "queue-members-changed"};
        std::set<std::string> Seen;
        for (const auto& Id : Ids) {
            const auto Found = state_->jobs_.find(Id);
            if (Found == state_->jobs_.end() || !Found->second->result_.snapshot_.deferred_
                || Found->second->result_.snapshot_.cancelRequested_ || !Seen.insert(Id).second)
                return Error{ErrorCategory::InvalidRequest, "queue-members-changed"};
        }
        for (const auto& Id : Ids) { auto& Value = *state_->jobs_.at(Id); Value.receiptSaved_ = false; Value.result_.snapshot_.queueOrder_ = ++state_->nextOrder_; state_->notify(Value, "job.changed"); }
        state_->changed_.notify_all(); return storage::Unit{};
    }
    Result<storage::Unit> JobScheduler::SetConcurrencyLimit(std::size_t Limit)
    {
        { std::lock_guard Lock(state_->mutex_);
            if (!Limit || Limit > state_->workerCount_) return Error{ErrorCategory::InvalidRequest, "invalid-concurrency-limit"};
            // Lowering the limit drains existing work; it never interrupts a commit.
            state_->concurrencyLimit_ = Limit;
        }
        state_->changed_.notify_all(); return storage::Unit{};
    }
    std::size_t JobScheduler::ConcurrencyLimit() const { std::lock_guard Lock(state_->mutex_); return state_->concurrencyLimit_; }
    std::size_t JobScheduler::BackgroundJobsInUse() const { std::lock_guard Lock(state_->mutex_); return state_->admitted_; }
    Result<storage::Unit> JobScheduler::Reply(const std::string& Id, InteractionAnswer Answer)
    {
        bool Cancelled = false;
        std::shared_ptr<IExternalJob> Owner;
        {
            std::lock_guard Lock(state_->mutex_);
            const auto Found = state_->jobs_.find(Id);
            if (Found == state_->jobs_.end()) return Missing();
            auto& Value = *Found->second;
            auto& Snapshot = Value.result_.snapshot_;
            const auto Prompt = Snapshot.interaction_;
            if (Snapshot.state_ != JobState::WaitingForUser || !Prompt || Prompt->id_ != Answer.requestId_
                || Value.executing_ || Snapshot.cancelRequested_ || Value.stop_.stop_requested()
                || std::chrono::steady_clock::now() >= Value.request_.operation_.deadline_)
                return Error{ErrorCategory::StaleRevision, "interaction-expired"};
            if (Answer.value_.size() > 65536 || std::find(Prompt->choices_.begin(), Prompt->choices_.end(), Answer.choice_) == Prompt->choices_.end())
                return Error{ErrorCategory::InvalidRequest, "interaction-answer"};
            Cancelled = Answer.choice_ == InteractionChoice::Cancel;
            if (Cancelled) Snapshot.cancelRequested_ = true;
            Snapshot.interaction_.reset();
            Owner = Value.external_;
            if (Owner) state_->transition(Value, JobState::Running);
            else {
                // Approval belongs to the job, including later continuation tasks.
                if (Prompt->kind_ == InteractionKind::ReadOnlyRemoval && Answer.choice_ == InteractionChoice::ConfirmAll)
                    Value.request_.operation_.allowReadOnlyRemoval_ = true;
                Value.answer_ = std::move(Answer);
                state_->transition(Value, Value.resume_);
            }
        }
        if (Owner) {
            if (Cancelled) Owner->Control(JobControl::Cancel);
            else Owner->Reply(std::move(Answer));
        }
        else if (Cancelled) Cancel(Id);
        state_->changed_.notify_all();
        flushEvents(state_);
        return storage::Unit{};
    }
    Result<storage::Unit> JobScheduler::Forget(const std::string& Id)
    {
        std::shared_ptr<Job> Removed;
        {
            std::lock_guard Lock(state_->mutex_);
            const auto Found = state_->jobs_.find(Id);
            if (Found == state_->jobs_.end()) return Missing();
            if (!IsTerminal(Found->second->result_.snapshot_.state_) || Found->second->executing_)
                return Error{ErrorCategory::InvalidRequest, "job-active"};
            Removed = std::move(Found->second);
            state_->activeJobs_.erase(Id);
            state_->jobs_.erase(Found);
        }
        return storage::Unit{};
    }
    Result<storage::Unit> JobScheduler::SetForeground(const std::string& Id, bool Foreground)
    {
        {
            std::lock_guard Lock(state_->mutex_);
            const auto Found = state_->jobs_.find(Id); if (Found == state_->jobs_.end()) return Missing();
            auto& Value = *Found->second; auto& Snapshot = Value.result_.snapshot_;
            if (IsTerminal(Snapshot.state_)) return Closed();
            if (Snapshot.foreground_ == Foreground) return storage::Unit{};
            if (!Foreground && !Value.external_ && state_->admitted_ >= state_->concurrencyLimit_)
                return Error{ErrorCategory::Unavailable, "background-concurrency-full"};
            if (Value.admitted_) { if (Foreground) --state_->admitted_; else ++state_->admitted_; }
            Snapshot.foreground_ = Value.request_.foreground_ = Foreground;
            state_->notify(Value, "job.changed");
        }
        state_->changed_.notify_all(); flushEvents(state_); return storage::Unit{};
    }
    Result<storage::Unit> JobScheduler::SetLaneLimit(std::string Lane, std::size_t Limit)
    {
        if (Lane.empty() || Lane.size() > 1024 || !Limit || Limit > 64) return Error{ErrorCategory::InvalidRequest, "invalid-lane-limit"};
        { std::lock_guard Lock(state_->mutex_); state_->laneLimits_[std::move(Lane)] = Limit; }
        state_->changed_.notify_all();
        return storage::Unit{};
    }
    std::uint64_t JobScheduler::DroppedNotifications() const { std::lock_guard Lock(state_->mutex_); return state_->dropped_; }

    void JobScheduler::flushEvents(const std::shared_ptr<State>& Shared)
    {
        std::unique_lock Lock(Shared->mutex_);
        if (Shared->draining_) return;
        Shared->draining_ = true;
        while (!Shared->notifications_.empty())
        {
            auto Event = std::move(Shared->notifications_.front());
            Shared->notifications_.pop_front();
            Lock.unlock();
            std::size_t Rejected = 0;
            try { Rejected = Shared->events_->Publish(std::move(Event)).rejected_; }
            catch (...) { Rejected = 1; }
            Lock.lock();
            Shared->dropped_ += Rejected;
        }
        Shared->draining_ = false;
    }

    void JobScheduler::run(const std::shared_ptr<State>& Shared)
    {
        for (;;)
        {
            std::shared_ptr<Job> Value;
            JobStepContext Context;
            std::optional<Error> Abort;
            bool ReceiptOnly = false;
            {
                std::unique_lock Lock(Shared->mutex_);
                auto Position = Shared->activeJobs_.upper_bound(Shared->lastPicked_);
                std::vector<std::shared_ptr<Job>> Candidates, Queued;
                for (std::size_t Index = 0; Index < Shared->activeJobs_.size(); ++Index) {
                    if (Position == Shared->activeJobs_.end()) Position = Shared->activeJobs_.begin();
                    const auto Candidate = (Position++)->second;
                    (Candidate->result_.snapshot_.state_ == JobState::Queued ? Queued : Candidates).push_back(Candidate);
                }
                std::sort(Queued.begin(), Queued.end(), [](const auto& A, const auto& B) { return A->result_.snapshot_.queueOrder_ < B->result_.snapshot_.queueOrder_; });
                Candidates.insert(Candidates.end(), Queued.begin(), Queued.end());
                bool Active = false;
                const auto Now = std::chrono::steady_clock::now();
                // Wake for the earliest cooperative delay instead of the poll
                // interval. A 1-10 ms deferFor_ otherwise cost the full 25 ms:
                // about 30 ms per file over 1 MiB and a throttled copy coordinator.
                auto Wake = Now + std::chrono::milliseconds(25);
                for (const auto& Candidate : Candidates)
                {
                    auto& Snapshot = Candidate->result_.snapshot_;
                    if (IsTerminal(Snapshot.state_)) continue;
                    Active = true;
                    if (Candidate->executing_) continue;
                    const bool Committing = Snapshot.state_ == JobState::Committing && Candidate->commitEntered_;
                    if (!Committing)
                    {
                        if (Snapshot.cancelRequested_ || Candidate->stop_.stop_requested()) Abort = Error{ErrorCategory::Cancelled, "cancelled"};
                        else if (Now >= Candidate->request_.operation_.deadline_) Abort = Error{ErrorCategory::Unavailable, "deadline-exceeded"};
                    }
                    if (!Abort)
                    {
                        if (Snapshot.deferred_ && (!Shared->journal_ || Candidate->receiptSaved_)) continue;
                        if (Snapshot.state_ == JobState::WaitingForUser) continue;
                        if (Snapshot.pauseRequested_ && !Committing)
                        {
                            Shared->setWait(*Candidate);
                            if (Snapshot.state_ != JobState::Paused) { Candidate->resume_ = Snapshot.state_; Shared->transition(*Candidate, JobState::Paused); }
                            continue;
                        }
                        if (!Snapshot.deferred_) {
                            if (!Snapshot.foreground_ && !Candidate->admitted_ && Shared->admitted_ >= Shared->concurrencyLimit_) {
                                Shared->setWait(*Candidate, {JobWaitReason::BackgroundLimit}); continue;
                            }
                            if (Candidate->readyAt_ > Now) { Wake = std::min(Wake, Candidate->readyAt_); continue; }
                            if (!Shared->acquire(*Candidate)) continue;
                            if (!Candidate->admitted_) { Candidate->admitted_ = true; if (!Snapshot.foreground_) ++Shared->admitted_; }
                        }
                    }
                    Shared->setWait(*Candidate);
                    Value = Candidate;
                    ReceiptOnly = Snapshot.deferred_;
                    Value->executing_ = true;
                    Shared->lastPicked_ = Snapshot.id_;
                    if (!Snapshot.deferred_ && Snapshot.state_ == JobState::Queued) Shared->transition(*Value, JobState::Preparing);
                    // Claim the commit boundary under the same lock as Cancel
                    // and Pause. A paused commit has not entered that boundary.
                    const bool EnteringCommit = Snapshot.state_ == JobState::Committing;
                    if (EnteringCommit && !Abort) Value->commitEntered_ = true;
                    Context.jobId_ = Snapshot.id_;
                    Context.pauseSignal_ = Value->pauseSignal_.get_token();
                    Context.operation_ = Value->request_.operation_;
                    Context.operation_.pauseRequested_ = [WeakState = std::weak_ptr<State>(Shared), WeakJob = std::weak_ptr<Job>(Value)] {
                        const auto Owner = WeakState.lock(); const auto Job = WeakJob.lock();
                        if (!Owner || !Job) return false;
                        std::lock_guard Lock(Owner->mutex_); return Job->result_.snapshot_.pauseRequested_;
                    };
                    Context.operation_.stopToken_ = EnteringCommit ? std::stop_token{} : Value->stop_.get_token();
                    if (EnteringCommit) Context.operation_.deadline_ = std::chrono::steady_clock::time_point::max();
                    Context.committing_ = EnteringCommit;
                    Context.tryReserveWrite_ = [WeakState = std::weak_ptr<State>(Shared), WeakJob = std::weak_ptr<Job>(Value)](std::string Lane) {
                        const auto Owner = WeakState.lock(); const auto Job = WeakJob.lock();
                        if (!Owner || !Job) return false;
                        std::vector<std::string> Lanes{std::move(Lane)};
                        if (!NormalizeLanes(Lanes).HasValue()) return false;
                        std::lock_guard Lock(Owner->mutex_);
                        return Owner->tryReserveWrite(*Job, std::move(Lanes.front()));
                    };
                    Context.retryAttempt_ = Snapshot.retryAttempt_;
                    Context.answer_ = std::move(Value->answer_);
                    Value->answer_.reset();
                    break;
                }
                if (!Value)
                {
                    if (Shared->stopping_ && !Active) return;
                    Lock.unlock(); flushEvents(Shared); Lock.lock();
                    // Poll external stop tokens and deadlines even while all jobs await UI.
                    Shared->changed_.wait_until(Lock, Wake);
                    continue;
                }
            }
            flushEvents(Shared);
            if (!Abort && ReceiptOnly) {
                JobResult Receipt;
                { std::lock_guard Lock(Shared->mutex_); Receipt = JournalRecord(Value->result_); }
                try { auto Saved = Shared->journal_->Checkpoint(Receipt); if (!Saved.HasValue()) Abort = Saved.Failure(); }
                catch (...) { Abort = Error{ErrorCategory::Unavailable, "job-journal-exception"}; }
                if (!Abort) {
                    std::lock_guard Lock(Shared->mutex_); Value->receiptSaved_ = Receipt.snapshot_.queueOrder_ == Value->result_.snapshot_.queueOrder_; Value->executing_ = false;
                    Shared->changed_.notify_all(); continue;
                }
            }
            JobStep Step;
            if (!Abort && Shared->journal_)
            {
                if (!Value->itemsOpened_) {
                    try {
                        auto Opened = Shared->journal_->OpenItems(Value->result_.snapshot_.id_);
                        if (!Opened.HasValue()) Abort = Opened.Failure();
                        else {
                            Value->result_.outcomes_ = std::move(Opened.Value());
                            auto Writes = Shared->journal_->OpenWrites(Value->result_.snapshot_.id_);
                            if (!Writes.HasValue()) Abort = Writes.Failure();
                            else Value->result_.writes_ = std::move(Writes.Value());
                        }
                    } catch (...) { Abort = Error{ErrorCategory::Unavailable, "job-outcomes-open-exception"}; }
                    Value->itemsOpened_ = true;
                }
                JobResult Checkpoint;
                { std::lock_guard Lock(Shared->mutex_); Checkpoint = JournalRecord(Value->result_); }
                try { auto Saved = Shared->journal_->Checkpoint(Checkpoint); if (!Saved.HasValue()) Abort = Saved.Failure(); }
                catch (...) { Abort = Error{ErrorCategory::Unavailable, "job-journal-exception"}; }
            }
            if (Abort) { Step.next_ = Abort->category_ == ErrorCategory::Cancelled ? JobState::Cancelled : JobState::Failed; Step.error_ = Abort; }
            else
            {
                if (Value->result_.writes_) Context.operation_.writeCheckpoint_ = [Store = Value->result_.writes_](
                    const storage::WriteRecoveryRecord& Record, std::optional<uint64_t> Row) -> Result<uint64_t> {
                    const auto Item = EncodeWriteRecovery(Record);
                    if (!Row) return Store->Append(Item);
                    auto Updated = Store->Replace(*Row, Item); if (!Updated.HasValue()) return Updated.Failure();
                    return *Row;
                };
                try {
                    const auto& Id = Value->result_.snapshot_.id_;
                    if (Shared->questions_ && Context.answer_) {
                        auto Check = Shared->questions_->Resume(Id);
                        if (!Check.HasValue()) Abort = Check.Failure();
                    }
                    if (Abort) { Step.next_ = JobState::Failed; Step.error_ = Abort; }
                    else Step = Value->task_->Advance(std::move(Context));
                    if (Shared->questions_ && Step.next_ == JobState::WaitingForUser && Step.interaction_) {
                        auto Held = Shared->questions_->Asked(Id, *Step.interaction_, Value->request_.metadata_);
                        if (!Held.HasValue()) { Step = JobStep{JobState::Failed}; Step.error_ = Held.Failure(); }
                    }
                }
                catch (...) { Step.next_ = JobState::Failed; Step.error_ = Error{ErrorCategory::Internal, "job-task-exception"}; }
            }
            JobState Terminal = JobState::Running;
            if (Step.nextLanes_ && ((Step.next_ != JobState::Preparing && Step.next_ != JobState::Running)
                || Step.retry_ || Step.interaction_ || Step.narrowedReads_ || Step.narrowedWrites_
                || !NormalizeLanes(Step.nextLanes_->writes_).HasValue()
                || !NormalizeLanes(Step.nextLanes_->reads_, true).HasValue())) {
                Step = JobStep{JobState::Failed}; Step.error_ = Error{ErrorCategory::Internal, "invalid-next-job-paths"};
            }
            if ((Step.narrowedWrites_ && !NormalizeLanes(*Step.narrowedWrites_).HasValue())
                || (Step.narrowedReads_ && !NormalizeLanes(*Step.narrowedReads_, true).HasValue())) {
                Step = JobStep{JobState::Failed}; Step.error_ = Error{ErrorCategory::Internal, "invalid-refined-paths"};
            }
            // Disk writes and replacement reads must never hold the scheduler
            // mutex: cancellation and unrelated lanes stay responsive.
            if (!Step.items_.empty() && (Step.item_ || Step.replaceItem_ || Step.retry_ || Step.items_.size() > 128)) {
                Step = JobStep{JobState::Failed}; Step.error_ = Error{ErrorCategory::Internal, "invalid-item-result-batch"};
            }
            if (Value->result_.outcomes_ && !Step.items_.empty()) {
                auto& Store = Value->result_.outcomes_;
                std::optional<Error> Failure;
                for (const auto& Item : Step.items_) {
                    try {
                        if (Store->Count() >= Value->request_.maxItemResults_) Failure = Error{ErrorCategory::BudgetExceeded, "item-result-budget"};
                        else { auto Saved = Store->Append(Item); if (!Saved.HasValue()) Failure = Saved.Failure(); }
                    } catch (...) { Failure = Error{ErrorCategory::Unavailable, "job-outcome-write-exception"}; }
                    if (Failure) break;
                }
                // Effects already occurred: retain counts/preview on persistence
                // failure, and fail the job rather than reporting successful save.
                if (Failure) { Step.next_ = JobState::Failed; Step.error_ = *Failure; }
            }
            std::optional<ItemOutcome> PreviousItem;
            if (Value->result_.outcomes_ && (Step.item_ || Step.replaceItem_)) {
                auto& Store = Value->result_.outcomes_;
                std::optional<Error> Failure;
                try {
                    if (Step.retry_) Failure = Error{ErrorCategory::Internal, "invalid-retry-result"};
                    else if (Step.replaceItem_) {
                        auto Old = Store->Read(*Step.replaceItem_, 1);
                        if (!Old.HasValue()) Failure = Old.Failure();
                        else if (!Step.item_ || Old.Value().items_.size() != 1
                            || Old.Value().items_[0].item_ != Step.item_->item_
                            || (Old.Value().items_[0].destinationCommitted_ && !Step.item_->destinationCommitted_)
                            || (Old.Value().items_[0].sourceRemoved_ && !Step.item_->sourceRemoved_))
                            Failure = Error{ErrorCategory::Internal, "invalid-item-result-update"};
                        else {
                            PreviousItem = Old.Value().items_[0];
                            auto Saved = Store->Replace(*Step.replaceItem_, *Step.item_); if (!Saved.HasValue()) Failure = Saved.Failure();
                        }
                    } else if (Store->Count() >= Value->request_.maxItemResults_)
                        Failure = Error{ErrorCategory::BudgetExceeded, "item-result-budget"};
                    else { auto Saved = Store->Append(*Step.item_); if (!Saved.HasValue()) Failure = Saved.Failure(); }
                } catch (...) { Failure = Error{ErrorCategory::Unavailable, "job-outcome-write-exception"}; }
                if (Failure) { Step = JobStep{JobState::Failed}; Step.error_ = *Failure; }
            }
            {
                std::lock_guard Lock(Shared->mutex_);
                auto& Snapshot = Value->result_.snapshot_;
                // Retry describes an unfinished step, not another outcome for an
                // already accounted item or an outstanding user interaction.
                if (Step.retry_ && (Step.item_ || Step.interaction_ || Step.replaceItem_))
                {
                    Step = JobStep{JobState::Failed};
                    Step.error_ = Error{ErrorCategory::Internal, "invalid-retry-result"};
                }
                if (Step.progress_) { Snapshot.progress_ = std::move(*Step.progress_); Shared->notify(*Value, "job.progress", true); }
                if (!Value->result_.outcomes_ && Step.replaceItem_ && (!Step.item_ || *Step.replaceItem_ >= Value->result_.items_.size()
                    || Value->result_.items_[*Step.replaceItem_].item_ != Step.item_->item_
                    || (Value->result_.items_[*Step.replaceItem_].destinationCommitted_ && !Step.item_->destinationCommitted_)
                    || (Value->result_.items_[*Step.replaceItem_].sourceRemoved_ && !Step.item_->sourceRemoved_)))
                {
                    Step = JobStep{JobState::Failed};
                    Step.error_ = Error{ErrorCategory::Internal, "invalid-item-result-update"};
                }
                const auto AccountItem = [&](ItemOutcome& Item) {
                    if (!Value->result_.outcomes_ && !Step.replaceItem_ && Value->result_.items_.size() == Value->request_.maxItemResults_)
                    { Step.next_ = JobState::Failed; Step.error_ = Error{ErrorCategory::BudgetExceeded, "item-result-budget"}; Step.retry_ = false; }
                    else
                    {
                        if (Step.replaceItem_)
                        {
                            switch (PreviousItem ? PreviousItem->status_ : Value->result_.items_[*Step.replaceItem_].status_)
                            {
                            case ItemOutcome::Status::Completed: --Snapshot.completedItems_; break;
                            case ItemOutcome::Status::Skipped: --Snapshot.skippedItems_; break;
                            case ItemOutcome::Status::Failed: --Snapshot.failedItems_; break;
                            }
                        }
                        switch (Item.status_)
                        {
                        case ItemOutcome::Status::Completed: ++Snapshot.completedItems_; break;
                        case ItemOutcome::Status::Skipped: ++Snapshot.skippedItems_; break;
                        case ItemOutcome::Status::Failed: ++Snapshot.failedItems_; break;
                        }
                        if (Step.replaceItem_) {
                            if (*Step.replaceItem_ < Value->result_.items_.size()) Value->result_.items_[*Step.replaceItem_] = std::move(Item);
                        } else if (!Value->result_.outcomes_ || Value->result_.items_.size() < 200)
                            Value->result_.items_.push_back(std::move(Item));
                    }
                };
                if (Step.item_) AccountItem(*Step.item_);
                for (auto& Item : Step.items_) AccountItem(Item);
                if (Step.retry_)
                {
                    if (Snapshot.state_ != JobState::Committing && Step.error_ && Step.error_->retryable_ && Snapshot.retryAttempt_ < Value->request_.maxRetries_)
                    {
                        const auto Delay = std::min(Value->request_.maximumRetryDelay_, Value->request_.initialRetryDelay_ * (1 << Snapshot.retryAttempt_));
                        Value->readyAt_ = std::chrono::steady_clock::now() + Delay;
                        ++Snapshot.retryAttempt_;
                        Snapshot.error_ = Step.error_;
                        Value->executing_ = false;
                        Shared->notify(*Value, "job.retry");
                        Shared->changed_.notify_all();
                        continue;
                    }
                    Step.next_ = JobState::Failed;
                    if (!Step.error_) Step.error_ = Error{ErrorCategory::Internal, "invalid-retry"};
                }
                else Snapshot.retryAttempt_ = 0;
                if (Step.deferFor_.count() < 0 || Step.deferFor_ > std::chrono::hours(24)
                    || (Step.deferFor_.count() && (Step.next_ != JobState::Running || Step.interaction_))) {
                    Step.next_ = JobState::Failed; Step.error_ = Error{ErrorCategory::Internal, "invalid-task-delay"};
                }
                Value->readyAt_ = std::chrono::steady_clock::now() + Step.deferFor_;
                if (Step.yieldSlot_ && Step.deferFor_.count() > 0) Shared->releaseSlot(*Value);
                Snapshot.error_ = Step.error_;
                // A cooperative worker may observe cancellation during this
                // Advance, before the scheduler gets another admission turn.
                if (Step.next_ == JobState::Failed && Snapshot.state_ != JobState::Committing
                    && Snapshot.error_ && Snapshot.error_->category_ == ErrorCategory::Cancelled)
                    Step.next_ = JobState::Cancelled;
                // Entering commit is a safe point. Cancellation received while
                // preparing must win before a task gains the uncancellable phase.
                if (Step.next_ == JobState::Committing && Snapshot.state_ != JobState::Committing)
                {
                    if (Snapshot.cancelRequested_ || Value->stop_.stop_requested())
                    { Step.next_ = JobState::Cancelled; Snapshot.error_ = Error{ErrorCategory::Cancelled, "cancelled"}; }
                    else if (std::chrono::steady_clock::now() >= Value->request_.operation_.deadline_)
                    { Step.next_ = JobState::Failed; Snapshot.error_ = Error{ErrorCategory::Unavailable, "deadline-exceeded"}; }
                }
                if (Snapshot.state_ == JobState::Committing && Step.next_ == JobState::WaitingForUser)
                { Step.next_ = JobState::Failed; Snapshot.error_ = Error{ErrorCategory::Internal, "interaction-during-commit"}; }
                if (Step.next_ == JobState::WaitingForUser)
                {
                    if (!Step.interaction_ || Step.interaction_->choices_.empty() || Step.interaction_->choices_.size() > 16)
                    { Step.next_ = JobState::Failed; Snapshot.error_ = Error{ErrorCategory::Internal, "invalid-interaction"}; }
                    else
                    {
                        Step.interaction_->id_ = Snapshot.id_ + ":" + std::to_string(++Value->interactionSequence_);
                        Snapshot.interaction_ = std::move(Step.interaction_);
                        Value->resume_ = JobState::Running;
                    }
                }
                if (Step.next_ == JobState::Queued || Step.next_ == JobState::Paused || std::string_view(StateName(Step.next_)) == "invalid")
                { Step.next_ = JobState::Failed; Snapshot.error_ = Error{ErrorCategory::Internal, "invalid-task-transition"}; }
                if (Step.next_ == JobState::Completed && Snapshot.failedItems_)
                { Step.next_ = JobState::Failed; Snapshot.error_ = Error{ErrorCategory::Unavailable, "partial-failure"}; }
                if (Step.next_ == JobState::Failed && !Snapshot.error_) Snapshot.error_ = Error{ErrorCategory::Internal, "job-failed"};
                if (IsTerminal(Step.next_)) Terminal = Step.next_;
                else
                {
                    if ((Step.narrowedWrites_ || Step.narrowedReads_)
                        && !Shared->narrowPaths(*Value, std::move(Step.narrowedWrites_), std::move(Step.narrowedReads_))) {
                        Snapshot.error_ = Error{ErrorCategory::Internal, "invalid-refined-paths"};
                        Terminal = JobState::Failed;
                    }
                }
                if (!IsTerminal(Terminal))
                {
                    if (Step.nextLanes_) {
                        Shared->release(*Value);
                        Value->request_.resourceLanes_ = std::move(Step.nextLanes_->writes_);
                        Value->request_.readLanes_ = std::move(Step.nextLanes_->reads_);
                        if (Snapshot.pauseRequested_ || Snapshot.cancelRequested_ || !Shared->acquire(*Value))
                            Shared->releaseSlot(*Value);
                    }
                    if (Step.next_ == JobState::Committing && Snapshot.state_ != JobState::Committing && Snapshot.pauseRequested_)
                    { Value->resume_ = Step.next_; Shared->transition(*Value, JobState::Paused); }
                    else Shared->transition(*Value, Step.next_);
                    if (Step.next_ != JobState::Committing) Value->commitEntered_ = false;
                    Value->executing_ = false;
                }
            }
            if (IsTerminal(Terminal))
            {
                std::vector<Error> Cleanup;
                // Background work may finish effects after the last step, and a
                // cancellation can end the job without another Advance. Record
                // them before cleanup; the effects already happened.
                CompletedEffects Late;
                try { Late = Value->task_->TakeCompletedEffects(); }
                catch (...) { Cleanup.push_back({ErrorCategory::Internal, "completed-effects-exception"}); }
                if (Value->result_.outcomes_) for (const auto& Item : Late.items_) {
                    try {
                        auto Saved = Value->result_.outcomes_->Append(Item);
                        if (!Saved.HasValue()) { Cleanup.push_back(Saved.Failure()); break; }
                    } catch (...) { Cleanup.push_back({ErrorCategory::Unavailable, "job-outcome-write-exception"}); break; }
                }
                if (!Late.items_.empty() || Late.progress_) {
                    std::lock_guard Lock(Shared->mutex_);
                    auto& Snapshot = Value->result_.snapshot_;
                    if (Late.progress_) Snapshot.progress_ = std::move(*Late.progress_);
                    for (auto& Item : Late.items_) {
                        switch (Item.status_)
                        {
                        case ItemOutcome::Status::Completed: ++Snapshot.completedItems_; break;
                        case ItemOutcome::Status::Skipped: ++Snapshot.skippedItems_; break;
                        case ItemOutcome::Status::Failed: ++Snapshot.failedItems_; break;
                        }
                        if (!Value->result_.outcomes_ || Value->result_.items_.size() < 200) Value->result_.items_.push_back(std::move(Item));
                    }
                }
                try {
                    Value->task_->finalizeProgress_ = [&](const JobProgress& Progress) {
                        std::lock_guard Lock(Shared->mutex_); Value->result_.snapshot_.progress_ = Progress;
                    };
                    auto Finalized = Value->task_->Finalize(Terminal); Cleanup.insert(Cleanup.end(), Finalized.begin(), Finalized.end()); }
                catch (...) { Cleanup.push_back({ErrorCategory::Internal, "cleanup-exception"}); }
                if (Value->result_.outcomes_) {
                    try {
                        auto Flushed = Value->result_.outcomes_->Flush();
                        if (!Flushed.HasValue()) Cleanup.push_back(Flushed.Failure());
                    } catch (...) { Cleanup.push_back({ErrorCategory::Unavailable, "job-outcome-flush-exception"}); }
                }
                // History retains value results, never live provider/task handles.
                Value->task_.reset();
                if (Shared->questions_) Shared->questions_->Finished(Value->result_.snapshot_.id_);
                if (Shared->journal_)
                {
                    JobResult Checkpoint;
                    { std::lock_guard Lock(Shared->mutex_); Checkpoint = JournalRecord(Value->result_); }
                    Checkpoint.snapshot_.state_ = Cleanup.empty() ? Terminal : JobState::Failed;
                    Checkpoint.cleanupErrors_ = Cleanup;
                    if (!Cleanup.empty() && !Checkpoint.snapshot_.error_) Checkpoint.snapshot_.error_ = Error{ErrorCategory::Unavailable, "cleanup-incomplete"};
                    try { auto Saved = Shared->journal_->Checkpoint(Checkpoint); if (!Saved.HasValue()) Cleanup.push_back(Saved.Failure()); }
                    catch (...) { Cleanup.push_back({ErrorCategory::Unavailable, "job-journal-exception"}); }
                }
                {
                    std::lock_guard Lock(Shared->mutex_);
                    Value->result_.cleanupErrors_ = std::move(Cleanup);
                    if (!Value->result_.cleanupErrors_.empty())
                    { Terminal = JobState::Failed; if (!Value->result_.snapshot_.error_) Value->result_.snapshot_.error_ = Error{ErrorCategory::Unavailable, "cleanup-incomplete"}; }
                    Value->result_.snapshot_.interaction_.reset();
                    Value->result_.snapshot_.deferred_ = false;
                    Shared->release(*Value);
                    Shared->transition(*Value, Terminal);
                    Value->promise_.set_value(Value->result_);
                    Value->executing_ = false;
                }
            }
            Shared->changed_.notify_all();
            flushEvents(Shared);
        }
    }
    void JobScheduler::Shutdown()
    {
        // Joining from a worker (including an inline observer) can wait for the
        // caller's own unfinished task. Lifetime belongs to the creating thread.
        if (std::this_thread::get_id() != owner_) throw std::logic_error("scheduler-owner-thread-required");
        std::vector<std::shared_ptr<Job>> Pending;
        {
            std::lock_guard Lock(state_->mutex_);
            state_->stopping_ = true;
            for (const auto& [Id, Value] : state_->jobs_) if (!Value->external_ && !IsTerminal(Value->result_.snapshot_.state_))
            { Value->result_.snapshot_.cancelRequested_ = true; Pending.push_back(Value); }
        }
        for (const auto& Value : Pending) Value->stop_.request_stop();
        state_->changed_.notify_all();
        for (auto& Worker : workers_)
        {
            if (!Worker.joinable()) continue;
            Worker.join();
        }
        workers_.clear();
        flushEvents(state_);
    }
}
