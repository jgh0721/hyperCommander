#include "moveOperation.hpp"
#include <set>
#include "selectionPlan.hpp"

namespace hc::operations
{
    using namespace storage;
    namespace
    {
        std::string PathKey(const Locator& At)
        {
            auto Path = At.kind_ == LocatorKind::Archive && !At.nesting_.empty() ? At.nesting_.back().entry_ : At.root_;
            std::replace(Path.begin(), Path.end(), '\\', '/');
            if (Path.starts_with("//?/UNC/")) Path = "//" + Path.substr(8);
            else if (Path.starts_with("//?/")) Path.erase(0, 4);
            for (auto& Letter : Path) if (Letter >= 'A' && Letter <= 'Z') Letter += 'a' - 'A';
            while (Path.size() > 1 && Path.ends_with('/')) Path.pop_back();
            return Path;
        }
        bool Within(const std::string& Path, const std::string& Root)
        { return Path == Root || Path.starts_with(Root + "/"); }
        bool AncestorIn(const std::string& Path, const std::set<std::string>& Paths)
        {
            auto End = Path.find_last_of('/');
            while (End != std::string::npos && End > 0)
            {
                if (Paths.contains(Path.substr(0, End))) return true;
                End = Path.find_last_of('/', End - 1);
            }
            return false;
        }
        class CopiedTask final : public IJobTask
        {
        public:
            explicit CopiedTask(std::shared_ptr<const std::vector<ItemOutcome>> Items) : items_(std::move(Items)) {}
            JobStep Advance(JobStepContext) override
            {
                JobStep Step{JobState::Running};
                const auto End = std::min(items_->size(), next_ + 128);
                Step.items_.assign(items_->begin() + std::ptrdiff_t(next_), items_->begin() + std::ptrdiff_t(End));
                next_ = End;
                if (next_ == items_->size()) Step.next_ = JobState::Completed;
                return Step;
            }
            std::vector<Error> Finalize(JobState) override { return {}; }
        private:
            std::shared_ptr<const std::vector<ItemOutcome>> items_;
            std::size_t next_ = 0;
        };
        class MoveTask final : public IJobTask
        {
            struct Copied { ItemOutcome outcome_; std::size_t index_; bool preserveDirectory_ = false; std::string destination_; };
        public:
            MoveTask(MoveOperationRequest Request, std::unique_ptr<IJobTask> Copy) : request_(std::move(Request)), copy_(std::move(Copy)) {}
            JobStep Advance(JobStepContext Context) override
            {
                if (const auto Failure = Context.operation_.Check({})) return failed(*Failure);
                if (phase_ == Phase::Copy)
                {
                    if (Context.publishProgress_)
                        Context.publishProgress_ = [this, Publish = Context.publishProgress_](JobProgress Progress) { shareBar(Progress); Publish(Progress); };
                    auto Step = copy_->Advance(Context);
                    if (Step.progress_) { shareBar(*Step.progress_); copiedProgress_ = *Step.progress_; }
                    const auto Keep = [&](const ItemOutcome& Item, std::string Destination) {
                        if (Item.source_)
                        {
                            if (Item.status_ == ItemOutcome::Status::Completed && Item.destinationCommitted_)
                                copied_.push_back({Item, emitted_, false, std::move(Destination)});
                            else preserveParents(Item.source_->locator_);
                        }
                        ++emitted_;
                    };
                    if (Step.item_) Keep(*Step.item_, Step.progress_ ? Step.progress_->destination_ : std::string{});
                    // Only the last of several results has its destination in the progress.
                    for (const auto& Item : Step.items_) Keep(Item, {});
                    if (Step.next_ == JobState::Completed)
                    {
                        // Preserve this step's committed outcome even when a
                        // provider throws while finalizing the inner copy task.
                        try { cleanup_ = copy_->Finalize(JobState::Completed); }
                        catch (...) { cleanup_.push_back({ErrorCategory::Internal, "copy-finalize-exception"}); }
                        copy_.reset();
                        if (!cleanup_.empty()) { Step.next_ = JobState::Failed; Step.error_ = cleanup_.front(); return Step; }
                        // Leave the destination commit boundary. Cancellation
                        // here retains every already-published copy outcome.
                        phase_ = Phase::PlanRemoval; Step.next_ = JobState::Running;
                    }
                    return Step;
                }
                if (phase_ == Phase::PlanRemoval) { report(Context); return planRemoval(Context.operation_); }
                if (phase_ == Phase::PreservedReport) return reportNative(false, true);
                if (phase_ == Phase::NativeCheck)
                {
                    if (index_ == copied_.size()) return JobStep{JobState::Completed};
                    if (copied_[index_].preserveDirectory_) return reportNative(false, true);
                    auto Fresh = request_.sourceReader_->Stat(copied_[index_].outcome_.source_->id_, Context.operation_).get();
                    if (!Fresh.HasValue()) return removalFailure(Fresh.Failure());
                    if (Fresh.Value().id_ != copied_[index_].outcome_.source_->id_
                        || Fresh.Value().locator_ != copied_[index_].outcome_.source_->locator_)
                        return removalFailure({ErrorCategory::StaleRevision, "move-source-changed"});
                    phase_ = Phase::NativeRemove;
                    return JobStep{JobState::Committing};
                }
                if (!Context.committing_) return failed({ErrorCategory::Internal, "move-commit-boundary-required"});
                if (phase_ == Phase::NativeRemove)
                {
                    const auto Removed = request_.sourceWriter_->Remove(*copied_[index_].outcome_.source_, Context.operation_);
                    if (!Removed.HasValue()) return removalFailure(Removed.Failure());
                    return reportNative(true, false);
                }
                if (phase_ == Phase::ArchiveCommit)
                {
                    const auto Receipt = removal_->Commit(Context.operation_);
                    if (!Receipt.HasValue()) return failed(Receipt.Failure());
                    cleanup_.insert(cleanup_.end(), Receipt.Value().cleanupErrors_.begin(), Receipt.Value().cleanupErrors_.end());
                    phase_ = Phase::ArchiveReport;
                }
                // The source archive was committed as a unit. Publish every
                // removal outcome before honoring a late cancellation.
                auto Step = update(copied_[index_]);
                Step.item_->sourceRemoved_ = !copied_[index_].preserveDirectory_;
                if (copied_[index_].preserveDirectory_) Step.item_->status_ = ItemOutcome::Status::Skipped;
                ++index_;
                Step.next_ = index_ < copied_.size() ? JobState::Committing : cleanup_.empty() ? JobState::Completed : JobState::Failed;
                if (!cleanup_.empty()) Step.error_ = cleanup_.front();
                return Step;
            }
            std::vector<Error> Finalize(JobState State) override
            {
                if (copy_) { auto Errors = copy_->Finalize(State); cleanup_.insert(cleanup_.end(), Errors.begin(), Errors.end()); copy_.reset(); }
                if (removal_) { auto Errors = removal_->Abort(); cleanup_.insert(cleanup_.end(), Errors.begin(), Errors.end()); removal_.reset(); }
                return cleanup_;
            }
        private:
            enum class Phase { Copy, PlanRemoval, NativeCheck, NativeRemove, ArchiveCommit, ArchiveReport, PreservedReport };
            static JobStep failed(Error Failure) { JobStep Step{JobState::Failed}; Step.error_ = std::move(Failure); return Step; }
            JobStep update(const Copied& Item)
            {
                JobStep Step{JobState::Running}; Step.item_ = Item.outcome_; Step.replaceItem_ = Item.index_;
                Step.progress_ = copiedProgress_; Step.progress_->phase_ = JobPhase::RemovingSource;
                if (Item.outcome_.source_) Step.progress_->source_ = Serialize(Item.outcome_.source_->locator_);
                Step.progress_->destination_ = Item.destination_.empty() ? copiedProgress_.destination_ : Item.destination_; return Step;
            }
            // Removing the items from an archive rewrites it. That is the second
            // half of the bar.
            void shareBar(JobProgress& Progress) const
            {
                if (!request_.sourceArchive_) return;
                if (!Progress.workTotal_ && Progress.bytesTotal_.value_or(0)) { Progress.workDone_ = Progress.bytesDone_; Progress.workTotal_ = Progress.bytesTotal_; }
                if (Progress.workTotal_) *Progress.workTotal_ *= 2;
            }
            void report(JobStepContext& Context) const
            {
                if (!Context.publishProgress_ || !request_.sourceArchive_) return;
                Context.operation_.reportProgress_ = [Base = copiedProgress_, Publish = Context.publishProgress_](const OperationContext::Progress& Value) {
                    auto Shown = Base; Shown.phase_ = JobPhase::RemovingSource;
                    Shown.bytesDone_ = Value.bytesDone_; Shown.bytesTotal_ = Value.bytesTotal_;
                    if (Value.workTotal_.value_or(0) && !Base.workTotal_)
                    { Shown.workDone_ = Value.workDone_; Shown.workTotal_ = Value.workTotal_; }
                    else if (Value.workTotal_.value_or(0))
                    {
                        const auto Half = Base.workTotal_ ? *Base.workTotal_ / 2 : *Value.workTotal_;
                        Shown.workTotal_ = Half * 2;
                        Shown.workDone_ = Half + std::uint64_t(double(Half) * double(Value.workDone_.value_or(0)) / double(*Value.workTotal_));
                    }
                    Publish(Shown);
                };
            }
            JobStep removalFailure(Error Failure)
            {
                auto Step = update(copied_[index_]); Step.next_ = JobState::Failed; Step.error_ = Failure;
                Step.item_->status_ = ItemOutcome::Status::Failed; Step.item_->error_ = std::move(Failure); return Step;
            }
            JobStep reportNative(bool Removed, bool Skipped)
            {
                auto Step = update(copied_[index_]); Step.item_->sourceRemoved_ = Removed;
                if (Skipped) Step.item_->status_ = ItemOutcome::Status::Skipped;
                ++index_; if (phase_ != Phase::PreservedReport) phase_ = Phase::NativeCheck;
                if (index_ == copied_.size()) Step.next_ = JobState::Completed;
                return Step;
            }
            void preserveParents(const Locator& At)
            {
                auto Path = PathKey(At); auto End = Path.find_last_of('/');
                while (End != std::string::npos && End > 0)
                { preserved_.insert(Path.substr(0, End)); End = Path.find_last_of('/', End - 1); }
            }
            JobStep planRemoval(OperationContext Context)
            {
                if (copied_.empty()) return JobStep{JobState::Completed};
                for (auto& Item : copied_) Item.preserveDirectory_ = Item.outcome_.source_->directory_ && preserved_.contains(PathKey(Item.outcome_.source_->locator_));
                if (!request_.sourceArchive_)
                {
                    // Files first, then deepest directories. Native Remove
                    // refuses nonempty directories, including newly-added files.
                    std::stable_sort(copied_.begin(), copied_.end(), [](const auto& A, const auto& B) {
                        if (A.outcome_.source_->directory_ != B.outcome_.source_->directory_) return !A.outcome_.source_->directory_;
                        return PathKey(A.outcome_.source_->locator_).size() > PathKey(B.outcome_.source_->locator_).size();
                    });
                    phase_ = Phase::NativeCheck; return JobStep{JobState::Running};
                }
                std::stable_sort(copied_.begin(), copied_.end(), [](const auto& A, const auto& B) {
                    return PathKey(A.outcome_.source_->locator_).size() < PathKey(B.outcome_.source_->locator_).size();
                });
                std::vector<ArchiveChange> Changes;
                std::set<std::string> RemovedDirectories;
                for (const auto& Item : copied_)
                {
                    const auto& Entry = *Item.outcome_.source_;
                    const auto Key = PathKey(Entry.locator_);
                    if (Item.preserveDirectory_ || AncestorIn(Key, RemovedDirectories)) continue;
                    Changes.push_back({ArchiveChangeKind::Remove, Entry.locator_.nesting_.back().entry_, {}, {}, Entry.id_});
                    if (Entry.directory_) RemovedDirectories.insert(Key);
                }
                if (Changes.empty()) { phase_ = Phase::PreservedReport; return JobStep{JobState::Running}; }
                auto Opened = request_.sourceArchive_->begin_(Context); if (!Opened.HasValue()) return failed(Opened.Failure());
                removal_ = std::move(Opened.Value()); if (!removal_) return failed({ErrorCategory::Internal, "move-removal-session-required"});
                const auto Prepared = removal_->Prepare(std::move(Changes), Context); if (!Prepared.HasValue()) return failed(Prepared.Failure());
                phase_ = Phase::ArchiveCommit; return JobStep{JobState::Committing};
            }
            MoveOperationRequest request_;
            std::unique_ptr<IJobTask> copy_;
            JobProgress copiedProgress_;
            std::unique_ptr<IArchiveMutationSession> removal_;
            std::vector<Copied> copied_;
            std::set<std::string> preserved_;
            std::vector<Error> cleanup_;
            Phase phase_ = Phase::Copy;
            std::size_t emitted_ = 0, index_ = 0;
        };
    }
    Result<PreparedJob> PrepareMoveOperation(MoveOperationRequest Request, OperationContext Context)
    {
        if (RequiresGroupResolution(Request.conflict_))
            return Error{ErrorCategory::InvalidRequest,"rule-conflict"};
        const auto ValidEndpoint = [](const ArchiveMoveEndpoint& Endpoint) {
            return Endpoint.reader_ && Endpoint.begin_ && Endpoint.root_.kind_ == LocatorKind::Archive && !Endpoint.root_.root_.empty()
                && !Endpoint.root_.nesting_.empty() && Endpoint.root_.nesting_.size() <= 8 && Endpoint.root_.nesting_.back().entry_ == "/";
        };
        if (Request.copied_)
        {
            const auto Foreign = [&](const ItemOutcome& Item) {
                return Item.source_ && (Item.source_->id_.providerId_ != Request.sourceReader_->Id()
                    || (Request.sourceArchive_ && !SameArchiveContainer(Item.source_->locator_, Request.sourceArchive_->root_)));
            };
            if (!Request.sourceReader_ || Request.copied_->empty()
                || (Request.sourceArchive_ ? !ValidEndpoint(*Request.sourceArchive_) || Request.sourceArchive_->reader_ != Request.sourceReader_ : !Request.sourceWriter_)
                || std::ranges::any_of(*Request.copied_, Foreign))
                return Error{ErrorCategory::InvalidRequest, "invalid-move-operation"};
            JobRequest Job; Job.operation_ = Context; Job.correlationId_ = Request.correlationId_;
            auto Items = Request.copied_;
            return PreparedJob{std::move(Job), std::make_unique<MoveTask>(std::move(Request), std::make_unique<CopiedTask>(std::move(Items)))};
        }
        if (Request.selection_) {
            if (!Request.sources_.empty() || !Request.sourceReader_ || Request.selection_->Provider() != Request.sourceReader_
                || !Request.selection_->Count() || Request.selection_->Count() > Request.maxEntries_ || Request.selectionRoot_.root_.empty()
                || (Request.selectionRoot_.kind_ == LocatorKind::Archive && Request.selectionRoot_.nesting_.empty()))
                return Error{ErrorCategory::InvalidRequest, "invalid-move-selection"};
            JobRequest Job; Job.operation_ = Context; Job.correlationId_ = Request.correlationId_; Job.maxItemResults_ = Request.maxEntries_;
            auto Selection = Request.selection_; auto Root = Request.selectionRoot_; auto Limit = Request.maxEntries_; Request.selection_.reset();
            return PreparedJob{std::move(Job), std::make_unique<SelectionPlan>(Selection, Root,
                [Request = std::move(Request)](std::vector<EntrySnapshot> Entries, OperationContext Operation) mutable -> Result<PreparedJob> {
                    Request.sources_ = std::move(Entries); return PrepareMoveOperation(std::move(Request), Operation);
                }, Limit)};
        }
        if (!Request.sourceReader_ || Request.sources_.empty() || !Request.maxEntries_
            || Request.sources_.size() > Request.maxEntries_ || !Request.maxDepth_ || Request.maxDepth_ > 32 || !Request.maxBytes_
            || (Request.sourceArchive_ ? !ValidEndpoint(*Request.sourceArchive_) || Request.sourceArchive_->reader_ != Request.sourceReader_ : !Request.sourceWriter_)
            || (Request.destinationArchive_ ? !ValidEndpoint(*Request.destinationArchive_) || Request.destination_.kind_ != LocatorKind::Archive
                || !SameArchiveContainer(Request.destination_, Request.destinationArchive_->root_) : !Request.destinationWriter_
                || (Request.destination_.kind_ != LocatorKind::Local && Request.destination_.kind_ != LocatorKind::Smb && Request.destination_.kind_ != LocatorKind::Plugin)))
            return Error{ErrorCategory::InvalidRequest, "invalid-move-operation"};
        const bool SharedOuter = Request.sourceArchive_ && Request.destinationArchive_
            && PathKey({LocatorKind::Local, Request.sourceArchive_->root_.root_}) == PathKey({LocatorKind::Local, Request.destinationArchive_->root_.root_});
        if (SharedOuter && SameArchiveContainer(Request.sourceArchive_->root_, Request.destinationArchive_->root_))
            return Error{ErrorCategory::InvalidRequest, "use-in-container-move"};
        std::vector<OperationSource> Sources;
        for (const auto& Entry : Request.sources_)
        {
            if (Entry.id_.providerId_ != Request.sourceReader_->Id()
                || (Request.sourceArchive_ ? !SameArchiveContainer(Entry.locator_, Request.sourceArchive_->root_)
                    : Entry.locator_.kind_ != LocatorKind::Local && Entry.locator_.kind_ != LocatorKind::Smb && Entry.locator_.kind_ != LocatorKind::Plugin))
                return Error{ErrorCategory::InvalidRequest, "invalid-move-source"};
            if (!Request.sourceArchive_ && Request.destinationArchive_)
            {
                const auto Destination = PathKey({LocatorKind::Local, Request.destination_.root_});
                if (Within(Destination, PathKey(Entry.locator_))) return Error{ErrorCategory::InvalidRequest, "destination-inside-source"};
            }
            Sources.push_back({Entry, Request.sourceReader_, Request.sourceWriter_});
        }
        if (SharedOuter)
        {
            // Never remove/replace an archive which contains the other branch.
            // This also covers a selected directory containing that archive.
            const auto& SourceRoot = Request.sourceArchive_->root_;
            const auto& TargetRoot = Request.destinationArchive_->root_;
            const auto Encloses = [](const Locator& Ancestor, const Locator& Descendant) {
                if (Ancestor.nesting_.size() >= Descendant.nesting_.size()) return false;
                auto Prefix = Descendant; Prefix.nesting_.resize(Ancestor.nesting_.size()); Prefix.nesting_.back().entry_ = "/";
                return SameArchiveContainer(Ancestor, Prefix);
            };
            for (const auto& Entry : Request.sources_)
            {
                if (Encloses(SourceRoot, TargetRoot) && Within(TargetRoot.nesting_[SourceRoot.nesting_.size() - 1].entry_, Entry.locator_.nesting_.back().entry_))
                    return Error{ErrorCategory::InvalidRequest, "destination-inside-source"};
                if (Encloses(TargetRoot, SourceRoot))
                {
                    auto Path = Request.destination_.nesting_.back().entry_; if (!Path.ends_with('/')) Path += '/'; Path += Entry.name_;
                    const auto& Container = SourceRoot.nesting_[TargetRoot.nesting_.size() - 1].entry_;
                    if (Within(Container, Path) || Within(Path, Container)) return Error{ErrorCategory::InvalidRequest, "move-destination-overlaps-container"};
                }
            }
        }
        Result<PreparedJob> Copy = Error{ErrorCategory::Internal, "move-copy-required"};
        if (Request.destinationArchive_)
        {
            ArchiveOperationRequest Archive;
            Archive.archive_ = Request.destinationArchive_->root_; Archive.reader_ = Request.destinationArchive_->reader_; Archive.begin_ = Request.destinationArchive_->begin_;
            Archive.destination_ = Request.destination_; Archive.sources_ = std::move(Sources); Archive.conflict_ = Request.conflict_; Archive.correlationId_ = Request.correlationId_;
            Archive.limits_ = Request.destinationArchive_->limits_;
            Archive.limits_.maxEntries_ = Request.maxEntries_; Archive.limits_.maxDepth_ = Request.maxDepth_; Archive.limits_.maxInputBytes_ = Request.maxBytes_;
            if (SharedOuter) Archive.beginRemoval_ = Request.sourceArchive_->begin_;
            else Archive.reopen_ = Request.destinationArchive_->reopen_;
            Copy = PrepareArchiveOperation(std::move(Archive), Context);
        }
        else
        {
            FileOperationRequest Native;
            Native.createParents_ = Request.createParents_; Native.destinationName_ = Request.destinationName_;
            Native.sources_ = std::move(Sources); Native.destination_ = Request.destination_; Native.destinationWriter_ = Request.destinationWriter_;
            Native.conflict_ = Request.conflict_; Native.maxEntries_ = Request.maxEntries_; Native.maxDepth_ = Request.maxDepth_; Native.maxBytes_ = Request.maxBytes_; Native.correlationId_ = Request.correlationId_;
            Copy = PrepareFileOperation(std::move(Native), Context);
        }
        if (!Copy.HasValue()) return Copy.Failure();
        // The destination write is followed by removal, so source claims are exclusive.
        auto& Claims = Copy.Value().request_;
        Claims.resourceLanes_.insert(Claims.resourceLanes_.end(),
            std::make_move_iterator(Claims.readLanes_.begin()), std::make_move_iterator(Claims.readLanes_.end()));
        Claims.readLanes_.clear();
        if (SharedOuter) return std::move(Copy.Value());
        return PreparedJob{std::move(Copy.Value().request_), std::make_unique<MoveTask>(std::move(Request), std::move(Copy.Value().task_))};
    }
    Result<JobHandle> SubmitMoveOperation(JobScheduler& Scheduler, MoveOperationRequest Request, OperationContext Context)
    {
        auto Prepared = PrepareMoveOperation(std::move(Request), Context); if (!Prepared.HasValue()) return Prepared.Failure();
        return Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_));
    }
}
