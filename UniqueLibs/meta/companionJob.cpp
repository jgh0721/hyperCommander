#include "stdafx.h"
#include "companionJob.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcCompanionJob,"hc.file.companionJob")

namespace hc::meta
{
    using namespace storage;
    using namespace operations;
    using operations::FileOperation;
    namespace
    {
        struct Child
        {
            EntrySnapshot entry_;
            std::unique_ptr<IJobTask> task_;
            std::string owner_;
            bool skip_ = false;
            int group_ = -1;
            QList<int> prerequisites_;
        };
        class CompanionTask final : public IJobTask
        {
        public:
            JobLanes lanes_;
            bool deleting_=false,filesOnly_=true;
            std::vector<Child> children_;
            JobStep Advance(JobStepContext Context) override
            {
                if (index_==children_.size()) return JobStep{JobState::Completed};
                auto& Child=children_[index_];
                if (Child.owner_.empty()) skipGroup_=Child.skip_;
                JobStep Step;
                const bool Blocked=std::ranges::any_of(Child.prerequisites_,[&](int I) { return failedGroups_.contains(I); });
                if (skipGroup_ || Blocked) {
                    Step.next_=JobState::Completed;
                    Step.item_=ItemOutcome{Serialize(Child.entry_.locator_),ItemOutcome::Status::Skipped,{},false,false,Child.entry_};
                } else {
                    if (Context.publishProgress_) Context.publishProgress_=[this,Publish=Context.publishProgress_](JobProgress Progress) {
                        adjust(Progress); Publish(Progress);
                    };
                    Step=Child.task_->Advance(std::move(Context));
                }
                // The wrapper holds the union of all claims through the last child.
                Step.narrowedWrites_.reset();
                Step.narrowedReads_.reset();
                if (Step.nextLanes_) {
                    auto& Lanes=*Step.nextLanes_;
                    Lanes.writes_.insert(Lanes.writes_.end(),lanes_.writes_.begin(),lanes_.writes_.end());
                    Lanes.reads_.insert(Lanes.reads_.end(),lanes_.reads_.begin(),lanes_.reads_.end());
                }
                if (Step.progress_) {
                    latestBytes_=Step.progress_->bytesDone_;
                    adjust(*Step.progress_);
                }
                if (Step.replaceItem_) *Step.replaceItem_+=base_;
                if (Step.next_==JobState::Failed && !Step.item_ && Step.items_.empty())
                    Step.item_=ItemOutcome{Serialize(Child.entry_.locator_),ItemOutcome::Status::Failed,Step.error_,false,false,Child.entry_};
                const auto Record=[&](ItemOutcome& Item) {
                    if (Item.status_!=ItemOutcome::Status::Completed) incomplete_=true;
                    if (Item.status_==ItemOutcome::Status::Completed && Item.sourceRemoved_ &&
                        !(Item.source_ ? Item.source_->directory_ : Child.entry_.directory_)) ++deleted_;
                    if (!Child.owner_.empty()) {
                        if (!Item.source_) Item.source_=Child.entry_;
                        Item.source_->hints_["companionOf"]=Child.owner_;
                    }
                };
                if (Step.item_) Record(*Step.item_);
                for (auto& Item:Step.items_) Record(Item);
                emitted_+=Step.items_.size()+(Step.item_ && !Step.replaceItem_ ? 1 : 0);
                if (Step.next_==JobState::Failed || Step.next_==JobState::Completed) {
                    if (Step.error_ && Step.error_->category_==ErrorCategory::Cancelled) { Step.next_=JobState::Cancelled; return Step; }
                    if (incomplete_ || Step.next_==JobState::Failed) { skipGroup_=true; failedGroups_.insert(Child.group_); }
                    finish(Child,Step.next_);
                    if (!Step.progress_) {
                        Step.progress_=JobProgress{};
                        Step.progress_->bytesDone_=latestBytes_;
                        adjust(*Step.progress_);
                    }
                    auto& Progress=*Step.progress_;
                    Progress.itemsDone_=emitted_;
                    if (deleting_) Progress.deletedFiles_=deleted_;
                    if (index_+1==children_.size()) {
                        Progress.plannedItems_=emitted_;
                        Progress.discoveredItems_=emitted_;
                        Progress.discoveredBytes_.reset();
                        if (!deleting_) Progress.bytesTotal_=Progress.bytesDone_;
                    }
                    ++index_; base_=emitted_; bytes_+=latestBytes_; latestBytes_=0; incomplete_=false;
                    Step.next_=JobState::Running;
                    Step.error_.reset();
                }
                return Step;
            }
            CompletedEffects TakeCompletedEffects() override
            {
                if (index_>=children_.size() || !children_[index_].task_) return {};
                auto Effects=children_[index_].task_->TakeCompletedEffects();
                if (Effects.progress_) adjust(*Effects.progress_);
                return Effects;
            }
            std::vector<Error> Finalize(JobState State) override
            {
                for (;index_<children_.size();++index_) finish(children_[index_],State);
                return std::move(cleanup_);
            }
        private:
            void adjust(JobProgress& Progress) const
            {
                Progress.bytesDone_+=bytes_;
                Progress.bytesTotal_.reset();
                Progress.plannedItems_.reset();
                Progress.itemsDone_=base_;
                const auto& Entry=children_[index_].entry_;
                if (Progress.currentItem_.empty()) Progress.currentItem_=Entry.name_;
                if (Progress.source_.empty()) Progress.source_=Serialize(Entry.locator_);
                if (filesOnly_) {
                    Progress.plannedItems_=children_.size();
                    Progress.discoveredItems_=children_.size();
                    Progress.discoveredFiles_=children_.size();
                    Progress.discoveredBytes_.reset();
                }
                if (deleting_) Progress.deletedFiles_=deleted_+Progress.deletedFiles_.value_or(0);
            }
            void finish(Child& Child,JobState State)
            {
                if (!Child.task_) return;
                auto Errors=Child.task_->Finalize(State);
                cleanup_.insert(cleanup_.end(),Errors.begin(),Errors.end());
                Child.task_.reset();
            }
            std::size_t index_=0,base_=0,emitted_=0;
            std::uint64_t bytes_=0,latestBytes_=0,deleted_=0;
            bool skipGroup_=false,incomplete_=false;
            std::vector<Error> cleanup_;
            QSet<int> failedGroups_;
        };
    }

    Result<QList<filetools::RenameRow>> companionRows(const CompanionPlan& Plan,const QList<filetools::RenameRow>& Originals)
    {
        QList<filetools::RenameRow> Rows;
        for (const auto& Group:Plan.groups_) {
            if (Group.skip_) continue;
            auto Row=Originals.at(Group.primary_.index_);
            Row.target_=Group.primary_.target_;
            Rows.append(Row);
            for (const auto& Item:Group.members_) {
                if (Item.path_==Item.target_) continue;
                auto Source=Item.selected_>=0 ? Originals.at(Item.selected_).source_ : filetools::Inspect(Item.path_);
                if (Source.identity_.isEmpty() || Source.identity_!=Item.identity_ || Source.directory_ || Source.attributes_&FILE_ATTRIBUTE_REPARSE_POINT)
                    return Error{ErrorCategory::StaleRevision,"companion-source-changed"};
                auto Extra=Item.selected_>=0 ? Originals.at(Item.selected_) : filetools::RenameRow{Source,Item.target_,{}};
                Extra.target_=Item.target_;
                Rows.append(Extra);
            }
        }
        if (Rows.isEmpty()) return Error{ErrorCategory::Cancelled,"companion-skipped"};
        return Rows;
    }

    Result<PreparedJob> prepareCompanions(FileOperationRequest Request,const std::vector<OperationSource>& Sources,
        const CompanionPlan& Plan,CompanionConflict Policy,const OperationContext& Context,const QString& RenameDirectory)
    {
        if (Request.operation_==FileOperation::Rename) {
            if (Sources.size()!=1 || RenameDirectory.isEmpty()) return Error{ErrorCategory::InvalidRequest,"companion-rename-count"};
            const auto& Source=Sources.front();
            auto Fresh=Source.reader_->Resolve(Source.entry_.locator_,Context).get();
            if (!Fresh.HasValue() || Fresh.Value().id_!=Source.entry_.id_) return Error{ErrorCategory::StaleRevision,"companion-source-changed"};
            const auto Entry=filetools::Inspect(QString::fromStdString(Source.entry_.locator_.root_));
            auto Rows=companionRows(Plan,{{Entry,QString::fromStdString(Request.destination_.root_),{}}});
            if (!Rows.HasValue()) return Rows.Failure();
            auto Prepared=filetools::PrepareBatchRename(RenameDirectory,std::move(Rows.Value()));
            // The journal has its own record ID. Preserve the initiating command's
            // correlation as well so the inline editor receives the completion.
            if (Prepared.HasValue()) Prepared.Value().request_.correlationId_=Request.correlationId_;
            return Prepared;
        }
        Request.selection_.reset();
        Request.sources_.clear();
        Request.confirmDelete_=false; // The expanded confirmation includes permanent versus recycle.
        auto Task=std::make_unique<CompanionTask>();
        JobRequest Job;
        Job.operation_=Context;
        Job.correlationId_=Request.correlationId_;
        Job.maxItemResults_=Request.maxEntries_;
        for (const auto& Group:Plan.groups_) {
            const auto& Main=Sources.at(Group.primary_.index_);
            for (int I=-1;I<Group.members_.size();++I) {
                if (auto Error=Context.Check({})) return *Error;
                auto Source=Main;
                QString Target=Group.primary_.target_;
                if (I>=0) {
                    const auto& Item=Group.members_[I];
                    Target=Item.target_;
                    if (Item.selected_>=0) Source=Sources.at(Item.selected_);
                    else if (!Group.skip_) {
                        auto At=Main.entry_.locator_;
                        At.root_=QDir::toNativeSeparators(Item.path_).toStdString();
                        auto Entry=Main.reader_->Resolve(At,Context).get();
                        if (!Entry.HasValue()) return Entry.Failure();
                        if (filetools::Inspect(Item.path_).identity_!=Item.identity_ || Entry.Value().directory_ || Entry.Value().attributes_&FILE_ATTRIBUTE_REPARSE_POINT)
                            return Error{ErrorCategory::StaleRevision,"companion-source-changed"};
                        Source.entry_=std::move(Entry.Value());
                    } else {
                        Source.entry_.locator_.root_=Item.path_.toStdString();
                        Source.entry_.name_=QFileInfo(Item.path_).fileName().toStdString();
                    }
                }
                Child ChildJob{Source.entry_,{},I<0 ? std::string{} : Main.entry_.locator_.root_,Group.skip_};
                ChildJob.group_=Group.primary_.index_;
                if (I>=0) ChildJob.prerequisites_=Group.members_[I].prerequisites_;
                if (!Group.skip_) {
                    auto Part=Request;
                    Part.sources_={Source};
                    if (I>=0) Part.includePattern_="*";
                    if (!Target.isEmpty()) {
                        const auto Name=QFileInfo(Target).fileName().toStdString();
                        Part.destinationName_=Name==Source.entry_.name_ ? "" : Name;
                    }
                    if (!Group.members_.isEmpty()) Part.conflict_=Policy==CompanionConflict::Replace ? ConflictPolicy::Replace : ConflictPolicy::Skip;
                    auto JobPart=PrepareFileOperation(std::move(Part),Context);
                    if (!JobPart.HasValue()) return JobPart.Failure();
                    auto Claims=TakeJobLanes(JobPart.Value().request_);
                    Job.resourceLanes_.insert(Job.resourceLanes_.end(),Claims.writes_.begin(),Claims.writes_.end());
                    Job.readLanes_.insert(Job.readLanes_.end(),Claims.reads_.begin(),Claims.reads_.end());
                    ChildJob.task_=std::move(JobPart.Value().task_);
                }
                Task->children_.push_back(std::move(ChildJob));
            }
        }
        if (Task->children_.size()>Request.maxEntries_) return Error{ErrorCategory::BudgetExceeded,"companion-limit"};
        Task->lanes_={Job.resourceLanes_,Job.readLanes_};
        Task->deleting_=Request.operation_==FileOperation::Delete;
        Task->filesOnly_=std::ranges::none_of(Task->children_,[](const auto& Child) { return Child.entry_.directory_; });
        return PreparedJob{std::move(Job),std::move(Task)};
    }
}
