#include "stdafx.h"
#include "mediaJob.hpp"
#include "inputRevision.hpp"

/// 고유 라이브러리
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/storageProviders.hpp"

namespace hc::media
{
using namespace operations;
using namespace storage;
namespace
{
Locator Location(const QString &Path)
{
    const auto Native = QDir::toNativeSeparators(Path);
    return {Native.startsWith(QStringLiteral("\\\\")) ? LocatorKind::Smb : LocatorKind::Local, Native.toStdString()};
}
class MediaTask final : public IJobTask
{
  public:
    explicit MediaTask(std::shared_ptr<Batch> BatchPlan) : batch_(std::move(BatchPlan))
    {
        for (size_t I = 0; I < batch_->outputs_.size(); ++I)
            if (!batch_->finished_.contains(I))
            {
                indices_.push_back(I);
                const auto &P = batch_->outputs_[I];
                if (P.kind_ == Kind::Image || P.durationUs_ <= 0)
                    knownTotal_ = false;
                else
                    totalUs_ += P.durationUs_;
            }
    }
    JobStep Advance(JobStepContext Context) override
    {
        if (index_ == indices_.size())
        {
            JobStep End{JobState::Completed};
            End.progress_ = last_;
            return End;
        }
        auto &Plan = batch_->outputs_[indices_[index_]];
        JobProgress Progress;
        Progress.plannedItems_ = indices_.size();
        Progress.itemsDone_ = index_;
        Progress.outputIndex_ = index_;
        Progress.outputCount_ = indices_.size();
        Progress.currentItem_ = QFileInfo(Plan.destination_).fileName().toStdString();
        Progress.source_ = Plan.source_.toStdString();
        Progress.destination_ = Plan.destination_.toStdString();
        Progress.phase_ = JobPhase::Converting;
        Progress.phaseItemsDone_ = position_;
        if (Plan.durationUs_ > 0)
            Progress.phaseItemsTotal_ = Plan.durationUs_;
        if (knownTotal_)
        {
            Progress.mediaTotalUs_ = totalUs_;
            Progress.mediaDoneUs_ = completedUs_ + std::min(position_, Plan.durationUs_);
        }
        Progress.mediaEncoding_ = encoding_;
        if (activeNs_ > 0)
            Progress.mediaSpeed_ = double(processedUs_ + position_) * 1000.0 / activeNs_;
        JobStep Step;
        Step.progress_ = Progress;
        auto Fail = [&](Error Problem) {
            Step.next_ = Problem.category_ == ErrorCategory::Cancelled ? JobState::Cancelled : JobState::Failed;
            Step.error_ = Problem;
            Step.item_ = ItemOutcome{Progress.destination_, ItemOutcome::Status::Failed, Problem};
            return Step;
        };
        auto Report = [&](const QString &Message) {
            return Fail(
                {ErrorCategory::Unavailable, "media-conversion", {}, {}, false, Message.toStdString(), Progress.destination_});
        };
        if (auto Stop = Context.operation_.Check({"media"}))
            return Fail(*Stop);
        auto Complete = [&](bool Skipped) {
            Step.item_ = ItemOutcome{
                Progress.destination_, Skipped ? ItemOutcome::Status::Skipped : ItemOutcome::Status::Completed, {}, !Skipped};
            if (Plan.durationUs_ > 0)
                completedUs_ += Plan.durationUs_;
            if (!Skipped)
                processedUs_ += position_;
            if (knownTotal_)
                Step.progress_->mediaDoneUs_ = completedUs_;
            batch_->finished_.insert(indices_[index_++]);
            Step.progress_->itemsDone_ = index_;
            Step.progress_->phaseItemsDone_ = 0;
            Step.progress_->phaseItemsTotal_.reset();
            last_ = *Step.progress_;
            pins_.clear();
            session_.reset();
            stage_.reset();
            writer_.reset();
            position_ = 0;
            expected_ = {};
            encoding_.clear();
            return Step;
        };
        const auto Destination = Location(Plan.destination_);
        if (session_)
        {
            if (!Context.committing_)
                return Report(QObject::tr("출력 저장 상태가 올바르지 않습니다."));
            auto Saved = session_->Commit(Context.operation_);
            if (!Saved.HasValue())
                return Fail(Saved.Failure());
            return Complete(false);
        }
        if (!writer_)
        {
            pins_.clear();
            auto Inputs = Plan.inputRevisions_;
            if (!Inputs.contains(Plan.source_))
                Inputs.insert(Plan.source_, QString{});
            const InputPin Target(Plan.destination_);
            for (auto It = Inputs.cbegin(); It != Inputs.cend(); ++It)
            {
                auto Pin = std::make_unique<InputPin>(It.key(), true);
                if (Pin->Revision().isEmpty())
                    return Report(QObject::tr("입력 파일을 열 수 없습니다. %1").arg(It.key()));
                if (!It.value().isEmpty() && Pin->Revision() != It.value())
                    return Report(QObject::tr("분석한 뒤 입력이 변경되었습니다. %1").arg(It.key()));
                if (!Target.Identity().isEmpty() && Target.Identity() == Pin->Identity())
                    return Report(QObject::tr("출력이 원본과 같은 파일입니다."));
                pins_.push_back(std::move(Pin));
            }
            writer_ = MakeNativeWritableStorage(Destination.kind_, MakeNativeReadProvider(Destination.kind_));
            auto Existing = writer_->Inspect(Destination, Context.operation_);
            if (!Existing.HasValue())
                return Fail(Existing.Failure());
            if (Existing.Value())
            {
                if (Existing.Value()->directory_)
                    return Report(QObject::tr("출력 경로가 폴더입니다."));
                expected_ = {true, Existing.Value()->id_.revision_};
                Step.next_ = JobState::WaitingForUser;
                Step.interaction_ = InteractionRequest{
                    "",
                    InteractionKind::Overwrite,
                    QObject::tr("출력 파일이 이미 있습니다.").toStdString(),
                    {InteractionChoice::Replace, InteractionChoice::Rename, InteractionChoice::Skip, InteractionChoice::Cancel},
                    Existing.Value()->id_,
                    Progress.source_,
                    Progress.destination_};
                return Step;
            }
        }
        if (Context.answer_)
        {
            const auto &Answer = *Context.answer_;
            if (Answer.choice_ == InteractionChoice::Skip)
                return Complete(true);
            if (Answer.choice_ == InteractionChoice::Rename || Answer.choice_ == InteractionChoice::RenameIncoming)
            {
                const auto Name = QString::fromStdString(Answer.value_);
                if (Name.isEmpty() || Name != SafeFileName(Name))
                    return Report(QObject::tr("올바른 파일 이름을 입력하세요."));
                const auto Path = QFileInfo(Plan.destination_).dir().filePath(Name);
                const auto Lane = FileOperationLane(Location(Path));
                for (const auto &Other : batch_->outputs_)
                {
                    if (Lane == FileOperationLane(Location(Other.source_)) ||
                        (&Other != &Plan && Lane == FileOperationLane(Location(Other.destination_))))
                        return Report(QObject::tr("입력 또는 다른 출력과 이름이 같습니다."));
                    for (const auto &S : Other.streams_)
                        if (Lane == FileOperationLane(Location(S.path_)))
                            return Report(QObject::tr("입력과 이름이 같습니다."));
                }
                if (!Context.tryReserveWrite_ || !Context.tryReserveWrite_(Lane))
                    return Report(QObject::tr("다른 작업이 출력 경로를 사용 중입니다."));
                Plan.destination_ = Path;
                writer_.reset();
                expected_ = {};
                return Step;
            }
            if (Answer.choice_ != InteractionChoice::Replace)
                return Fail({ErrorCategory::Cancelled, "media-cancelled"});
        }
        QString ErrorText;
        if (!engine_)
        {
            stage_ = std::make_shared<QTemporaryDir>(QFileInfo(Plan.destination_).dir().filePath(".hc-convert-XXXXXX"));
            if (!stage_->isValid())
                return Report(stage_->errorString());
            engine_ = OpenConversion(Plan, stage_->filePath("output"), ErrorText);
            if (!engine_)
                return Report(ErrorText);
            encoding_ = engine_->Details().toStdString();
            Step.progress_->mediaEncoding_ = encoding_;
        }
        bool Finished = false;
        QElapsedTimer Timer;
        Timer.start();
        if (!engine_->Advance(Finished, position_, ErrorText))
            return Report(ErrorText);
        activeNs_ += Timer.nsecsElapsed();
        if (Plan.kind_ != Kind::Image)
            Step.progress_->mediaSpeed_ = double(processedUs_ + position_) * 1000.0 / std::max<qint64>(1, activeNs_);
        if (knownTotal_)
            Step.progress_->mediaDoneUs_ = completedUs_ + std::min(position_, Plan.durationUs_);
        Step.progress_->phaseItemsDone_ = position_;
        if (!Finished)
            return Step;
        engine_.reset();
        const auto Path = stage_->filePath("output");
        auto WriteContext = Context.operation_;
        WriteContext.expectedWriteBytes_ = QFileInfo(Path).size();
        auto Started = writer_->BeginWrite(Destination, expected_, WriteContext);
        if (!Started.HasValue())
            return Fail(Started.Failure());
        session_ = std::move(Started.Value());
        auto Adopted = session_->AdoptContent({Path.toStdString(), stage_}, WriteContext);
        if (!Adopted.HasValue())
            return Fail(Adopted.Failure());
        Step.progress_->phase_ = JobPhase::Committing;
        Step.next_ = JobState::Committing;
        return Step;
    }
    std::vector<Error> Finalize(JobState) override
    {
        std::vector<Error> Errors;
        engine_.reset();
        pins_.clear();
        if (session_)
        {
            auto Aborted = session_->Abort();
            if (!Aborted.HasValue())
                Errors.push_back(Aborted.Failure());
            session_.reset();
        }
        if (stage_ && stage_->isValid() && !stage_->remove())
            Errors.push_back({ErrorCategory::Unavailable, "media-temp-cleanup", {}, {}, false, stage_->path().toStdString()});
        stage_.reset();
        return Errors;
    }

  private:
    std::shared_ptr<Batch> batch_;
    std::vector<size_t> indices_;
    size_t index_ = 0;
    qint64 position_ = 0, totalUs_ = 0, completedUs_ = 0, processedUs_ = 0, activeNs_ = 0;
    JobProgress last_;
    std::string encoding_;
    bool knownTotal_ = true;
    std::vector<std::unique_ptr<InputPin>> pins_;
    std::unique_ptr<Conversion> engine_;
    std::shared_ptr<IWritableStorage> writer_;
    std::shared_ptr<QTemporaryDir> stage_;
    std::unique_ptr<IWriteSession> session_;
    DestinationExpectation expected_;
};
} // namespace

PreparedJob PrepareJob(std::shared_ptr<Batch> Plan)
{
    PreparedJob Job;
    auto &Request = Job.request_;
    Request.metadata_.label_ = QObject::tr("포맷 변환").toStdString();
    Request.metadata_.kind_ = JobKind::MediaConvert;
    for (size_t I = 0; I < Plan->outputs_.size(); ++I)
    {
        if (Plan->finished_.contains(I))
            continue;
        const auto &Out = Plan->outputs_[I];
        Request.resourceLanes_.push_back(FileOperationLane(Location(Out.destination_)));
        Request.readLanes_.push_back(FileOperationLane(Location(Out.source_)));
        if (!Out.cuePath_.isEmpty())
            Request.readLanes_.push_back(FileOperationLane(Location(Out.cuePath_)));
        for (const auto &Stream : Out.streams_)
            Request.readLanes_.push_back(FileOperationLane(Location(Stream.path_)));
        if (Request.metadata_.source_.empty())
        {
            Request.metadata_.source_ = Out.source_.toStdString();
            Request.metadata_.destination_ = Out.destination_.toStdString();
        }
    }
    Job.task_ = std::make_unique<MediaTask>(std::move(Plan));
    return Job;
}
} // namespace hc::media
