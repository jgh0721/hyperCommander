#pragma once
#include "jobScheduler.hpp"
#include "remotePath.hpp"
#include "../storage/writableStorage.hpp"

namespace hc::operations {
// Creates only missing parents, one scheduler commit per directory. Every
// created directory has an outcome; cancellation retains completed parents.
// One task prepares a whole list: nesting one task per folder would recurse
// once per folder and overflow the worker stack.
class DirectoryPreparation final : public IJobTask {
public:
    DirectoryPreparation(storage::Locator Parent, std::shared_ptr<storage::IWritableStorage> Writer, std::unique_ptr<IJobTask> Inner,
        std::shared_ptr<const JobLanes> Base = {})
        : DirectoryPreparation(std::vector<storage::Locator>{std::move(Parent)}, std::move(Writer), std::move(Inner), std::move(Base)) {}
    DirectoryPreparation(std::vector<storage::Locator> Folders, std::shared_ptr<storage::IWritableStorage> Writer, std::unique_ptr<IJobTask> Inner,
        std::shared_ptr<const JobLanes> Base = {})
        : folders_(std::move(Folders)), writer_(std::move(Writer)), inner_(std::move(Inner)), base_(std::move(Base)) { nextFolder(); }
    JobStep Advance(JobStepContext Context) override {
        if (const auto Error = Context.operation_.Check(writer_->Id())) return failed(*Error);
        if (planning_) {
            if (missing_.size() >= 128) return failed({storage::ErrorCategory::BudgetExceeded, "directory-depth-limit"});
            const auto Entry = writer_->Inspect(current_, Context.operation_); if (!Entry.HasValue()) return failed(Entry.Failure());
            if (Entry.Value()) {
                if (!Entry.Value()->directory_ || (Entry.Value()->attributes_ & 0x400))
                    return failed({storage::ErrorCategory::InvalidRequest, "parent-is-not-directory", writer_->Id()});
                planning_ = false;
                JobStep Step{JobState::Running};
                if (missing_.empty()) nextFolder();
                else if (base_) {
                    Step.nextLanes_ = *base_;
                    Step.nextLanes_->writes_.push_back("path:" + FileOperationPath(missing_.back().root_));
                }
                return Step;
            }
            missing_.push_back(current_); const auto Parent = ParentOf(current_);
            if (Parent == current_ || Parent.root_.empty()) return failed({storage::ErrorCategory::NotFound, "directory-root-missing", writer_->Id()});
            current_ = Parent; return JobStep{JobState::Preparing};
        }
        if (!missing_.empty()) {
            const auto At = missing_.back();
            if (!Context.committing_) return JobStep{JobState::Committing};
            auto Existing = writer_->Inspect(At, Context.operation_); if (!Existing.HasValue()) return failed(Existing.Failure());
            if (!Existing.Value()) {
                const auto Made = writer_->MakeDirectory(At, Context.operation_);
                if (!Made.HasValue()) {
                    if (Made.Failure().code_ != "destination-exists") return failed(Made.Failure());
                    Existing = writer_->Inspect(At, Context.operation_);
                    if (!Existing.HasValue()) return failed(Existing.Failure());
                    if (!Existing.Value()) return failed(Made.Failure());
                }
            }
            if (Existing.Value() && (!Existing.Value()->directory_ || (Existing.Value()->attributes_ & 0x400)))
                return failed({storage::ErrorCategory::InvalidRequest, "parent-is-not-directory", writer_->Id()});
            missing_.pop_back(); ++parentOutcomes_; JobStep Step{JobState::Running};
            if (missing_.empty()) {
                if (base_) Step.narrowedWrites_ = base_->writes_;
                nextFolder();
            }
            Step.item_ = ItemOutcome{storage::Serialize(At), Existing.Value() ? ItemOutcome::Status::Skipped : ItemOutcome::Status::Completed, {}, true, false};
            return Step;
        }
        auto Step = inner_->Advance(Context);
        if (Step.progress_ && Step.progress_->plannedItems_) *Step.progress_->plannedItems_ += parentOutcomes_;
        return Step;
    }
    CompletedEffects TakeCompletedEffects() override
    {
        auto Effects = inner_->TakeCompletedEffects();
        if (Effects.progress_ && Effects.progress_->plannedItems_) *Effects.progress_->plannedItems_ += parentOutcomes_;
        return Effects;
    }
    std::vector<storage::Error> Finalize(JobState State) override { inner_->finalizeProgress_ = finalizeProgress_; return inner_->Finalize(State); }
    static storage::Locator ParentOf(storage::Locator At) {
        auto& Path = At.root_;
        if (Sftp(At)) {
            // 서버의 맨 위 폴더는 "sftp://연결/"이다. 마지막 '/'를 떼면 위치가 아니다.
            const auto Top = Path.find('/', 7);
            if (Top == std::string::npos || Path.size() == Top + 1) return At;
            while (Path.size() > Top + 1 && Path.back() == '/') Path.pop_back();
            const auto End = Path.find_last_of('/');
            Path.resize(End <= Top ? Top + 1 : End); return At;
        }
        while (Path.size() > 3 && (Path.back() == '/' || Path.back() == '\\')) Path.pop_back();
        const auto End = Path.find_last_of("/\\");
        if (End == std::string::npos || (End == 2 && Path[1] == ':')) { if (End == 2) Path.resize(3); return At; }
        Path.resize(End == 0 ? 1 : End); return At;
    }
private:
    void nextFolder()
    {
        planning_ = next_ < folders_.size();
        if (planning_) current_ = std::move(folders_[next_++]);
    }
    static JobStep failed(storage::Error Error) { JobStep Step{JobState::Failed}; Step.error_ = std::move(Error); return Step; }
    std::vector<storage::Locator> folders_; std::size_t next_ = 0;
    storage::Locator current_; std::shared_ptr<storage::IWritableStorage> writer_; std::unique_ptr<IJobTask> inner_;
    std::vector<storage::Locator> missing_; bool planning_ = false;
    std::shared_ptr<const JobLanes> base_;
    std::uint64_t parentOutcomes_ = 0;
};
}
