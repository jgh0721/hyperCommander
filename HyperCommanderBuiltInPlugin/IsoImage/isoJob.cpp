#include "isoJob.hpp"
#include <QObject>
#include "builtinIso.hpp"
#include "isoRewrite.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

namespace hc::iso {
using namespace hc::storage;
using namespace hc::operations;
namespace {
class CreateTask final : public IJobTask {
public:
    explicit CreateTask(CreateRequest Request) : request_(std::move(Request)) {}
    JobStep Advance(JobStepContext Context) override
    {
        if (const auto Failure = Context.operation_.Check({"iso"})) return failed(*Failure);
        if (phase_ == Phase::Initialize) {
            auto Reader = MakeNativeReadProvider(request_.destination_.kind_);
            writer_ = MakeNativeWritableStorage(request_.destination_.kind_, Reader);
            auto Existing = writer_->Inspect(request_.destination_, Context.operation_); if (!Existing.HasValue()) return failed(Existing.Failure());
            if (Existing.Value()) {
                if (Existing.Value()->directory_) return failed({ErrorCategory::InvalidRequest, "iso-destination-is-directory"});
                expected_ = {true, Existing.Value()->id_.revision_}; phase_ = Phase::Conflict;
                JobStep Step{JobState::WaitingForUser}; Step.interaction_ = InteractionRequest{"", InteractionKind::Overwrite,
                    QObject::tr("기존 ISO 파일을 교체합니다. 작성·검증이 끝날 때까지 원본을 보존합니다.").toStdString(), {InteractionChoice::Replace, InteractionChoice::Cancel}, Existing.Value()->id_}; return Step;
            }
            phase_ = Phase::PrepareInputs;
        }
        if (phase_ == Phase::Conflict) {
            if (!Context.answer_ || Context.answer_->choice_ != InteractionChoice::Replace) return failed({ErrorCategory::Cancelled, "iso-replacement-cancelled"});
            phase_ = Phase::PrepareInputs;
        }
        if (phase_ == Phase::PrepareInputs) {
            temp_ = std::make_unique<QTemporaryDir>(QDir::tempPath() + "/hc-iso-job-XXXXXX");
            if (!temp_->isValid() || !QDir().mkdir(temp_->filePath("input"))) return failed({ErrorCategory::Unavailable, "iso-staging-directory"});
            FileOperationRequest Copy; Copy.sources_ = request_.sources_; Copy.destination_ = {LocatorKind::Local, temp_->filePath("input").toStdString()};
            auto Reader = MakeNativeReadProvider(LocatorKind::Local); Copy.destinationWriter_ = MakeNativeWritableStorage(LocatorKind::Local, Reader);
            Copy.maxDepth_ = (std::numeric_limits<size_t>::max)(); Copy.conflict_ = ConflictPolicy::Ask;
            auto Prepared = PrepareFileOperation(std::move(Copy), Context.operation_); if (!Prepared.HasValue()) return failed(Prepared.Failure());
            copy_ = std::move(Prepared.Value().task_); phase_ = Phase::CopyInputs; return progress(QObject::tr("입력 파일 준비").toStdString());
        }
        if (phase_ == Phase::CopyInputs) {
            // Inner commits only publish temporary source copies. The outer job
            // enters its irreversible boundary only for the final ISO target.
            auto InnerContext = Context; InnerContext.committing_ = innerCommitting_;
            InnerContext.operation_.writeCheckpoint_ = {}; // Private input copies are not published destinations.
            // Individual outcomes identify both the original snapshot and its staged path.
            InnerContext.operation_.fileCopyWorkers_ = 1;
            InnerContext.operation_.fileTransferWorkers_ = 1;
            auto Step = copy_->Advance(std::move(InnerContext)); innerCommitting_ = Step.next_ == JobState::Committing;
            if (Step.item_ && Step.item_->source_) {
                const auto& Entry = *Step.item_->source_;
                copiedSources_.push_back(Entry);
                if (Step.progress_ && Step.item_->destinationCommitted_) {
                    const auto Target = ParseLocator(Step.progress_->destination_);
                    if (!Target.HasValue()) return failed(Target.Failure());
                    const auto StagePath = QDir::fromNativeSeparators(QString::fromStdString(Target.Value().root_));
                    const auto Name = QDir(temp_->filePath("input")).relativeFilePath(StagePath);
                    metadata_[Name.toStdString()] = {Entry.modifiedUtcMs_, Entry.attributes_ & 0x27u, 0x27, 1};
                }
            }
            Step.item_.reset();
            if (Step.next_ == JobState::Completed) {
                auto Errors = copy_->Finalize(JobState::Completed); copy_.reset();
                if (!Errors.empty()) { cleanup_ = Errors; return failed(Errors.front()); }
                phase_ = Phase::Collect; return progress(QObject::tr("이미지 파일 목록 확인").toStdString());
            }
            if (Step.next_ == JobState::Committing) Step.next_ = JobState::Running;
            if (Step.progress_) Step.progress_->currentItem_ = QObject::tr("입력 준비: ").toStdString() + Step.progress_->currentItem_;
            return Step;
        }
        if (phase_ == Phase::Collect) {
            const QDir Root(temp_->filePath("input"));
            if (!iterator_) iterator_ = std::make_unique<QDirIterator>(Root.path(), QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
            for (int I = 0; I < 128 && iterator_->hasNext(); ++I) {
                iterator_->next(); const auto Info = iterator_->fileInfo();
                if (Info.isSymLink()) return failed({ErrorCategory::Unsupported, "iso-source-link"});
                auto Name = Root.relativeFilePath(Info.filePath());
                if (Name != Name.normalized(QString::NormalizationForm_C)) return failed({ErrorCategory::InvalidRequest, "iso-name-requires-nfc:" + Name.toStdString()});
                for (const auto& Part : Name.split('/')) if ((request_.profile_ == 1 || request_.profile_ == 2) && Part.size() > 64) return failed({ErrorCategory::Unsupported, "iso-joliet-name-too-long:" + Name.toStdString()});
                if (Info.isDir()) Name += '/'; names_.push_back(Name.toStdString());
            }
            if (iterator_->hasNext()) return progress(QObject::tr("이미지 파일 목록 확인").toStdString());
            iterator_.reset();
            phase_ = Phase::Build; return progress(QObject::tr("ISO 작성 및 원본 내용 대조").toStdString());
        }
        if (phase_ == Phase::Build) {
            RewriteRequest Rewrite; Rewrite.profile_ = request_.profile_; Rewrite.volumeLabel_ = request_.volumeLabel_.toStdString();
            Rewrite.temporaryBase_ = temp_->path();
            for (auto Name : names_) {
                const bool Directory = Name.ends_with('/'); if (Directory) Name.pop_back();
                Rewrite.sources_.push_back({Directory ? "" : QDir(temp_->filePath("input")).filePath(QString::fromStdString(Name)).toStdString(), Name, Directory, metadata_[Name]});
            }
            auto Prepared = PrepareRewrite(std::move(Rewrite), Context.operation_).get();
            if (!Prepared.HasValue()) return failed(Prepared.Failure());
            preparedImage_ = std::move(Prepared.Value()); phase_ = Phase::Inspect; return progress(QObject::tr("작성 결과 재확인").toStdString());
        }
        if (phase_ == Phase::Inspect) {
            auto WriteContext = Context.operation_; WriteContext.expectedWriteBytes_ = uint64_t(QFileInfo(preparedImage_->Path()).size());
            auto Session = writer_->BeginWrite(request_.destination_, expected_, WriteContext); if (!Session.HasValue()) return failed(Session.Failure());
            output_ = std::move(Session.Value()); image_ = std::make_unique<QFile>(preparedImage_->Path());
            if (!image_->open(QIODevice::ReadOnly)) return failed({ErrorCategory::Unavailable, "iso-staging-open"});
            phase_ = Phase::CopyOutput; return progress(QObject::tr("대상 볼륨에 저장").toStdString());
        }
        if (phase_ == Phase::CopyOutput) {
            const auto Bytes = image_->read(1024 * 1024);
            if (Bytes.isEmpty() && !image_->atEnd()) return failed({ErrorCategory::Unavailable, "iso-staging-read"});
            if (!Bytes.isEmpty()) {
                const auto Written = output_->Append({reinterpret_cast<const std::byte*>(Bytes.constData()), size_t(Bytes.size())}, Context.operation_); if (!Written.HasValue()) return failed(Written.Failure());
                JobStep Step{JobState::Running}; Step.progress_ = JobProgress{uint64_t(image_->pos()), uint64_t(image_->size()), QObject::tr("대상 볼륨에 저장").toStdString()}; return Step;
            }
            image_.reset(); phase_ = Phase::Recheck; return progress(QObject::tr("입력 변경 여부 확인").toStdString());
        }
        if (phase_ == Phase::Recheck) {
            if (rechecked_ < copiedSources_.size()) {
                const auto& Entry = copiedSources_[rechecked_++];
                auto Reader = request_.sources_.front().reader_;
                auto Fresh = Reader->Stat(Entry.id_, Context.operation_).get();
                if (!Fresh.HasValue()) return failed(Fresh.Failure());
                if (Fresh.Value().id_ != Entry.id_) return failed({ErrorCategory::StaleRevision, "iso-source-changed-before-commit"});
                return progress(QObject::tr("입력 변경 여부 확인").toStdString());
            }
            phase_ = Phase::Commit; return JobStep{JobState::Committing};
        }
        if (!Context.committing_) return failed({ErrorCategory::Internal, "iso-commit-boundary-required"});
        auto Receipt = output_->Commit(Context.operation_); if (!Receipt.HasValue()) return failed(Receipt.Failure());
        cleanup_ = std::move(Receipt.Value().cleanupErrors_);
        JobStep Step{JobState::Completed}; Step.item_ = ItemOutcome{Serialize(request_.destination_), ItemOutcome::Status::Completed}; Step.item_->destinationCommitted_ = true;
        if (!cleanup_.empty()) { Step.next_ = JobState::Failed; Step.error_ = cleanup_.front(); } return Step;
    }
    std::vector<Error> Finalize(JobState State) override
    {
        image_.reset(); preparedImage_.reset(); iterator_.reset();
        if (copy_) { auto Errors = copy_->Finalize(State); cleanup_.insert(cleanup_.end(), Errors.begin(), Errors.end()); copy_.reset(); }
        if (output_) { auto Removed = output_->Abort(); if (!Removed.HasValue()) cleanup_.push_back(Removed.Failure()); output_.reset(); }
        if (temp_) { if (!temp_->remove()) { temp_->setAutoRemove(false); cleanup_.push_back({ErrorCategory::Unavailable, "iso-staging-cleanup:" + temp_->path().toStdString()}); } temp_.reset(); }
        return cleanup_;
    }
private:
    enum class Phase { Initialize, Conflict, PrepareInputs, CopyInputs, Collect, Build, Inspect, CopyOutput, Recheck, Commit };
    JobStep failed(Error Failure) { JobStep Step{JobState::Failed}; Step.error_ = std::move(Failure); return Step; }
    JobStep progress(std::string Text) { JobStep Step{JobState::Running}; Step.progress_ = JobProgress{0, {}, std::move(Text)}; return Step; }
    CreateRequest request_;
    Phase phase_ = Phase::Initialize;
    DestinationExpectation expected_;
    std::unique_ptr<QTemporaryDir> temp_;
    std::unique_ptr<QDirIterator> iterator_;
    std::unique_ptr<IJobTask> copy_;
    bool innerCommitting_ = false;
    std::map<std::string, HcIsoMetadata> metadata_;
    std::vector<EntrySnapshot> copiedSources_;
    size_t rechecked_ = 0;
    std::vector<std::string> names_;
    std::shared_ptr<PreparedImage> preparedImage_;
    std::shared_ptr<IWritableStorage> writer_;
    std::unique_ptr<IWriteSession> output_;
    std::unique_ptr<QFile> image_;
    std::vector<Error> cleanup_;
};
}
Result<PreparedJob> PrepareCreate(CreateRequest Request, OperationContext Context)
{
    if (Request.sources_.empty() || Request.profile_ > 3 || (Request.destination_.kind_ != LocatorKind::Local && Request.destination_.kind_ != LocatorKind::Smb)) return Error{ErrorCategory::InvalidRequest, "iso-invalid-create-request"};
    if (!QFileInfo(QString::fromStdString(Request.destination_.root_)).isAbsolute()) return Error{ErrorCategory::InvalidRequest, "iso-absolute-destination-required"};
    if (Request.volumeLabel_.isEmpty() || Request.volumeLabel_.size() > (Request.profile_ == 0 ? 32 : Request.profile_ == 3 ? 30 : 16)) return Error{ErrorCategory::InvalidRequest, "iso-volume-label-length"};
    for (const auto C : Request.volumeLabel_) if (C.unicode() < 32 || C.unicode() > 126) return Error{ErrorCategory::InvalidRequest, "iso-volume-label-ascii-required"};
    const auto Target = QDir::cleanPath(QString::fromStdString(Request.destination_.root_));
    for (const auto& Source : Request.sources_) {
        if (!Source.reader_ || Source.reader_ != Request.sources_.front().reader_) return Error{ErrorCategory::InvalidRequest, "iso-source-provider-mismatch"};
        const auto Path = QDir::cleanPath(QString::fromStdString(Source.entry_.locator_.root_));
        if (Target.compare(Path, Qt::CaseInsensitive) == 0 || (Source.entry_.directory_ && Target.startsWith(Path + '/', Qt::CaseInsensitive))) return Error{ErrorCategory::InvalidRequest, "iso-output-inside-input"};
    }
    JobRequest Job; Job.correlationId_ = Request.correlationId_; Job.operation_ = Context;
    Job.resourceLanes_.push_back(FileOperationLane(Request.destination_));
    for (const auto& Source : Request.sources_) {
        auto& Lanes = Source.entry_.locator_.kind_ == LocatorKind::Plugin ? Job.resourceLanes_ : Job.readLanes_;
        Lanes.push_back(FileOperationLane(Source.entry_.locator_));
    }
    return PreparedJob{std::move(Job), std::make_unique<CreateTask>(std::move(Request))};
}
}
