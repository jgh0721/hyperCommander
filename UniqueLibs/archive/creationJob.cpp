#include "stdafx.h"
#include "creationJob.hpp"
#include "commonLibs/operations/remotePath.hpp"
#include "commonLibs/operations/directoryPreparation.hpp"
#include "UniqueLibs/scratchSession.hpp"
#include "HyperCommanderBuiltInPlugin/SevenZip/zipxVolumes.hpp"
#include "UniqueLibs/nativeFilePath.hpp"
#include "creationSettings.hpp"
#include <QElapsedTimer>
#include <thread>
#include <QStorageInfo>
#include "UniqueLibs/nativeStorageRevision.hpp"

#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "commonLibs/storage/nativeTemporaryDirectory.hpp"

namespace hc::archive {
using namespace storage;
using namespace operations;
namespace {
class CreateTask final : public IJobTask {
public:
    CreateTask(CreateJobRequest Request, JobLanes Sources, std::optional<Password> Secret)
        : sourceLanes_(std::move(Sources)), request_(std::move(Request)), secret_(std::move(Secret)) { if (qEnvironmentVariableIsSet("HC_ARCHIVE_TIMINGS")) elapsed_.start(); }
    JobStep Advance(JobStepContext Context) override
    {
        if (request_.requestPassword_ && !secret_) {
            if (!Context.answer_) {
                JobStep Question{JobState::WaitingForUser};
                Question.interaction_ = InteractionRequest{{}, InteractionKind::Password, "archive-create-password",
                    {InteractionChoice::Confirm, InteractionChoice::Cancel}, {}, request_.value_.output_.root_};
                return Question;
            }
            if (Context.answer_->choice_ != InteractionChoice::Confirm) return JobStep{JobState::Cancelled};
            secret_.emplace(std::move(Context.answer_->value_));
            Context.answer_.reset();
            auto Text = QString::fromStdString(secret_->Value());
            const bool Valid = ValidCreationPassword(Text, request_.value_.format_);
            Text.fill(QChar::Null);
            if (!Valid) return failed({ErrorCategory::InvalidRequest, "archive-create-invalid-password"});
        }
        const auto StartPhase = phase_;
        const auto StartGroup = group_;
        const auto Start = elapsed_.isValid() ? elapsed_.nsecsElapsed() : 0;
        auto Step = advance(std::move(Context));
        if (group_ != StartGroup && separateOutputClaims() && !IsTerminal(Step.next_)) {
            Step.narrowedWrites_ = sourceLanes_.writes_;
        }
        if (elapsed_.isValid()) phaseNs_[size_t(StartPhase)] += elapsed_.nsecsElapsed() - Start;
        if (!Step.progress_) Step.progress_ = JobProgress{};
        present(*Step.progress_);
        if (Step.next_ == JobState::Completed && phase_ != Phase::RemoveSources) {
            Step.progress_->phase_ = JobPhase::Committing;
            Step.progress_->phaseItemsDone_.reset(); Step.progress_->phaseItemsTotal_.reset();
            if (!outputs_.empty()) {
                Step.progress_->source_ = Serialize(outputs_.back().source_);
                Step.progress_->destination_ = Serialize(outputs_.back().destination_);
            }
        }
        return Step;
    }
    void present(JobProgress& Progress) const
    {
        if (phase_ == Phase::RemoveSources) {
            Progress.phase_ = JobPhase::RemovingSource;
            Progress.outputCount_ = outputs_.size();
            Progress.plannedItems_ = outputs_.size() + removals_.size();
            Progress.phaseItemsDone_ = index_;
            Progress.phaseItemsTotal_ = removals_.size();
            Progress.source_ = Progress.currentItem_;
            return;
        }
        Progress.phase_ = phase_ == Phase::Build ? JobPhase::BuildingArchive : phase_ == Phase::Save ? JobPhase::SavingOutput
            : phase_ == Phase::Recheck ? JobPhase::Verifying : phase_ == Phase::Commit ? JobPhase::Committing : JobPhase::PreparingInputs;
        if (!outputs_.empty()) { Progress.outputIndex_ = group_; Progress.outputCount_ = totalOutputs_; }
        if (!outputs_.empty()) Progress.plannedItems_ = totalOutputs_;
        if (group_ < outputs_.size()) {
            const auto& Plan = outputs_[group_];
            if (!Plan.source_.root_.empty()) Progress.source_ = Serialize(Plan.source_);
            Progress.destination_ = Serialize(Plan.destination_);
            if (phase_ == Phase::PrepareInputs || phase_ == Phase::DirectoryMetadata) {
                const auto Done = phase_ == Phase::DirectoryMetadata ? Plan.entries_.size() : std::min(index_, Plan.entries_.size());
                Progress.phaseItemsDone_ = Done; Progress.phaseItemsTotal_ = Plan.entries_.size();
                if (inputBytes_.size() == Plan.entries_.size() + 1) {
                    Progress.bytesDone_ = inputBytes_[Done] + (copy_ ? Progress.currentBytes_ : 0);
                    if(inputBytes_.back())Progress.bytesTotal_=inputBytes_.back();else Progress.bytesTotal_.reset();
                }
            } else if (phase_ == Phase::Recheck) {
                Progress.phaseItemsDone_ = index_; Progress.phaseItemsTotal_ = Plan.entries_.size() + Plan.directories_.size();
            }
        }
        if (Progress.phase_ == JobPhase::SavingOutput && Progress.bytesTotal_) {
            Progress.currentBytes_ = Progress.bytesDone_; Progress.currentTotal_ = Progress.bytesTotal_;
        }
    }
    JobStep advance(JobStepContext Context)
    {
        if (const auto Stop = Context.operation_.Check({"archive-create"})) return failed(*Stop);
        if (phase_ == Phase::RemoveSources) return removeSource(Context.operation_);
        if (phase_ == Phase::Admission) {
            auto Checked = RevalidateCreator(request_.creator_, Context.operation_); if (!Checked.HasValue()) return failed(Checked.Failure());
            PlanRequest Plan{request_.sources_, request_.selection_, request_.value_.sourceRoot_, request_.value_.output_,
                request_.value_.FinalExtension(), request_.value_.composition_, request_.completedOutputs_, request_.value_.outputNames_, request_.value_.deleteSources_};
            planner_ = std::make_unique<CreationPlanner>(std::move(Plan), request_.value_.composition_.separateArchives_ && !request_.value_.deleteSources_); phase_ = Phase::Plan;
        }
        if (phase_ == Phase::Initialize && planner_ && group_ == outputs_.size()) phase_ = Phase::Plan;
        if (phase_ == Phase::Plan) {
            if (aheadFailure_) return failed(std::move(*aheadFailure_));
            auto Step = planner_->Advance(Context);
            if (Step.nextLanes_ && separateOutputClaims()) sourceLanes_ = *Step.nextLanes_;
            if (auto Ready = planner_->TakeReadyOutput()) {
                totalOutputs_ = planner_->OutputCount();
                outputs_.push_back(std::move(*Ready));
                if (outputs_.size() == totalOutputs_) planner_.reset();
            } else {
                if (Step.next_ != JobState::Completed) return Step;
                outputs_ = planner_->Take();
                totalOutputs_ = outputs_.size();
                planner_.reset();
            }
            phase_ = Phase::Initialize;
        }
        if (group_ >= outputs_.size()) return finishOutputs(JobStep{JobState::Completed});
        auto& Plan = outputs_[group_];
        if (phase_ == Phase::Initialize) {
            if (separateOutputClaims() && claimedGroup_ != group_) {
                claimedGroup_ = group_;
                JobStep Step{JobState::Preparing};
                Step.nextLanes_ = sourceLanes_;
                Step.nextLanes_->writes_.push_back(FileOperationLane(Plan.destination_));
                return Step;
            }
            if (Plan.skippedEmpty_) keepSources();
            if (Plan.entries_.empty() && Plan.skippedEmpty_) {
                auto Step = progress("출력 건너뛰기");
                Step.item_ = ItemOutcome{Serialize(Plan.destination_), ItemOutcome::Status::Skipped};
                ++group_;
                return Step;
            }
            writer_ = request_.outputWriter_;
            if (!writer_) writer_ = MakeNativeWritableStorage(Plan.destination_.kind_, MakeNativeReadProvider(Plan.destination_.kind_));
            auto Existing = writer_->Inspect(Plan.destination_, Context.operation_); if (!Existing.HasValue()) return failed(Existing.Failure());
            expected_ = {};
            if (Existing.Value()) {
                if (Existing.Value()->directory_) return failed({ErrorCategory::InvalidRequest, "archive-create-output-is-directory"});
                expected_ = {true, Existing.Value()->id_.revision_}; phase_ = Phase::Conflict;
                volumeConflict_ = false;
                JobStep Step{JobState::WaitingForUser}; Step.interaction_ = InteractionRequest{"", InteractionKind::Overwrite,
                    QObject::tr("기존 파일을 작성·검증 후 교체합니다.").toStdString(), {InteractionChoice::Replace, InteractionChoice::Skip, InteractionChoice::Cancel},
                    Existing.Value()->id_, {}, Plan.destination_.root_}; return Step;
            }
            phase_ = Phase::CreateStage;
        }
        if (phase_ == Phase::Conflict) {
            if (!Context.answer_ || Context.answer_->choice_ == InteractionChoice::Cancel) return failed({ErrorCategory::Cancelled, "archive-create-replacement-cancelled"});
            if (Context.answer_->choice_ == InteractionChoice::Skip) {
                keepSources();
                cleanStage();
                auto Step = progress("출력 건너뛰기");
                Step.item_ = ItemOutcome{Serialize(Plan.destination_), ItemOutcome::Status::Skipped};
                ++group_; phase_ = Phase::Initialize;
                return Step;
            }
            if (volumeConflict_) {
                auto Name = QString::fromStdString(Context.answer_->value_);
                if (!Name.endsWith(".zipx", Qt::CaseInsensitive)) Name += ".zipx";
                if (Context.answer_->choice_ != InteractionChoice::Rename || !IsSafeArchiveName(Name) || Name.size() <= 5)
                    return failed({ErrorCategory::InvalidRequest, "archive-create-invalid-output"});
                auto Next = Plan.destination_;
                Next.root_ = QFileInfo(QString::fromStdString(Next.root_)).dir().filePath(Name).toStdString();
                auto Valid = ValidateOutputLocation(Next, request_.sources_);
                if (!Valid.HasValue()) return failed(Valid.Failure());
                for (const auto& Other : outputs_)
                    if (QString::fromStdString(Other.destination_.root_).compare(QString::fromStdString(Next.root_), Qt::CaseInsensitive) == 0)
                        return failed({ErrorCategory::InvalidRequest, "zipx-volume-collision"});
                volumeConflict_ = false;
                Plan.destination_ = Next;
                phase_ = Phase::Initialize;
                JobStep Step{JobState::Preparing};
                Step.nextLanes_ = sourceLanes_;
                Step.nextLanes_->writes_.push_back(FileOperationLane(Next));
                return Step;
            }
            if (Context.answer_->choice_ != InteractionChoice::Replace) return failed({ErrorCategory::InvalidRequest, "archive-create-invalid-answer"});
            if (!parts_.empty()) {
                ++index_;
                phase_ = Phase::CheckParts;
                return progress("분할 파일 확인");
            }
            phase_ = Phase::CreateStage;
        }
        if (phase_ == Phase::CreateStage) {
            const bool Across = request_.outputWriter_ || RemoteFile(request_.value_.sourceRoot_);
            const auto DestinationParent = Across ? scratch::Session::Current().Path() : QFileInfo(QString::fromStdString(Plan.destination_.root_)).absolutePath();
            const auto Root = QDir::toNativeSeparators(DestinationParent.left(3)).toStdWString();
            const bool Remote = Plan.destination_.kind_ == LocatorKind::Smb || GetDriveTypeW(Root.c_str()) == DRIVE_REMOTE;
            const auto LocalTemp = Across ? DestinationParent : QDir::tempPath();
            const auto TempRoot = QDir::toNativeSeparators(LocalTemp.left(3)).toStdWString();
            const bool AutoStage = !qEnvironmentVariableIsSet("HC_ARCHIVE_LOCAL_STAGE");
            localBuild_ = Remote && (AutoStage || qEnvironmentVariableIntValue("HC_ARCHIVE_LOCAL_STAGE") == 1)
                && TempRoot.size() == 3 && TempRoot[1] == ':' && GetDriveTypeW(TempRoot.c_str()) == DRIVE_FIXED;
            // Never put a plaintext intermediate on a destination share.
            const bool PrivateStage = Across || secret_.has_value();
            if (PrivateStage) {
                if (TempRoot.size() != 3 || TempRoot[1] != ':' || GetDriveTypeW(TempRoot.c_str()) != DRIVE_FIXED)
                    return failed({ErrorCategory::Unavailable, "archive-create-staging-directory"});
                localBuild_ = true;
            }
            if (localBuild_ && AutoStage && !PrivateStage) {
                // Reserve a conservative estimate for the candidate and any staged inputs.
                auto Available = QStorageInfo(LocalTemp).bytesAvailable() - 16 * 1024 * 1024;
                for (const auto& Entry : Plan.entries_) {
                    const auto Bytes = Entry.source_.entry_.size_;
                    if (Available < 4096 || Bytes > uint64_t((Available - 4096) / 2)) { localBuild_ = false; break; }
                    Available -= qint64(Bytes * 2) + 4096;
                }
            }
            if (Across) {
                auto Free = QStorageInfo(LocalTemp).bytesAvailable();
                for (const auto& Entry : Plan.entries_) {
                    const auto Copies = (RemoteFile(Entry.source_.entry_.locator_) ? 1 : 0) + (request_.value_.volumeBytes_ ? 4 : 1);
                    if (Free < 0 || Entry.source_.entry_.size_ > uint64_t(Free / Copies)) return failed({ErrorCategory::Unavailable, "win32:112"});
                    Free -= qint64(Entry.source_.entry_.size_) * Copies;
                }
            }
            temp_ = std::make_shared<native::TemporaryDirectory>(localBuild_ ? LocalTemp : DestinationParent, ".hc-archive-");
            if (localBuild_ && !PrivateStage && !temp_->IsValid()) {
                localBuild_ = false;
                temp_ = std::make_shared<native::TemporaryDirectory>(DestinationParent, ".hc-archive-");
            }
            if (!temp_->IsValid()) return failed(temp_->Failure("archive-create-staging-directory", {"archive-create"}));
            Plan.inputPaths_.clear(); Plan.inputDirectory_.clear(); currentPaths_.clear(); activeInput_.clear();
            const auto Builtin = request_.creator_.descriptor_.kind_ == plugins::ArchiveCreatorKind::BuiltinSevenZip
                || request_.creator_.descriptor_.kind_ == plugins::ArchiveCreatorKind::BuiltinIso;
            bool AllNative = true;
            QString CommonRoot; bool NativeTree = request_.value_.composition_.includeSubdirectories_;
            for (const auto& Entry : Plan.entries_) {
                const auto& At = Entry.source_.entry_.locator_;
                const bool Native = At.nesting_.empty() && (At.kind_ == LocatorKind::Local || At.kind_ == LocatorKind::Smb);
                AllNative = AllNative && Native;
                const auto Path = QDir::cleanPath(QDir::fromNativeSeparators(QString::fromStdString(At.root_)));
                auto Root = Path;
                const auto Tail = '/' + Entry.member_;
                if (Builtin || !Native || !Path.endsWith(Tail, Qt::CaseInsensitive)) NativeTree = false;
                else {
                    Root.chop(Tail.size()); if (Root.endsWith(':')) Root += '/';
                    if (CommonRoot.isEmpty()) CommonRoot = Root;
                    else if (CommonRoot.compare(Root, Qt::CaseInsensitive)) NativeTree = false;
                }
                Plan.inputPaths_.push_back(Builtin && Native ? Path : QDir(temp_->FilePath("input")).filePath(Entry.member_));
                currentPaths_[Entry.member_.toStdString()] = Native ? At.root_ : Serialize(At);
            }
            if (!Builtin && NativeTree && !CommonRoot.isEmpty()) {
                Plan.inputDirectory_ = CommonRoot;
                for (size_t Index = 0; Index < Plan.entries_.size(); ++Index)
                    Plan.inputPaths_[Index] = QDir::fromNativeSeparators(QString::fromStdString(Plan.entries_[Index].source_.entry_.locator_.root_));
            }
            if ((Builtin && AllNative) || !Plan.inputDirectory_.isEmpty()) {
                inputBytes_.clear();
                index_ = 0;
                phase_ = Phase::Build;
                return progress("압축 생성");
            }
            bool NeedsInputDirectory = !Builtin && Plan.inputDirectory_.isEmpty();
            inputBytes_ = {0};
            for (size_t Index=0;Index<Plan.entries_.size();++Index){
                const auto& Entry=Plan.entries_[Index];
                const bool CopyInput=Plan.inputPaths_[Index]==QDir(temp_->FilePath("input")).filePath(Entry.member_);
                NeedsInputDirectory |= CopyInput;
                inputBytes_.push_back(inputBytes_.back()+(CopyInput&&!Entry.source_.entry_.directory_?Entry.source_.entry_.size_:0));
            }
            if (NeedsInputDirectory && !QDir().mkdir(temp_->FilePath("input")))
                return failed({ErrorCategory::Unavailable, "archive-create-staging-directory", {"archive-create"}, {}, false, {}, temp_->FilePath("input").toStdString()});
            index_ = 0; phase_ = Phase::PrepareInputs; return progress("입력 파일 준비");
        }
        if (phase_ == Phase::PrepareInputs) {
            if (copy_) {
                auto Inner = Context; Inner.committing_ = innerCommitting_; Inner.operation_.writeCheckpoint_ = {};
                auto Step = copy_->Advance(Inner); innerCommitting_ = Step.next_ == JobState::Committing;
                const auto Incomplete = [](const auto& Item) { return Item.status_ != ItemOutcome::Status::Completed; };
                if (Step.next_ == JobState::Failed || Step.next_ == JobState::Cancelled) return Step;
                if ((Step.item_ && Incomplete(*Step.item_)) || std::ranges::any_of(Step.items_, Incomplete))
                    return failed({ErrorCategory::Unavailable, "archive-create-sources-kept-incomplete"});
                Step.item_.reset(); Step.items_.clear(); Step.replaceItem_.reset();
                if (Step.next_ == JobState::Completed && phase_ != Phase::RemoveSources) {
                    auto Errors = copy_->Finalize(JobState::Completed); copy_.reset(); if (!Errors.empty()) return failed(Errors.front());
                    index_ += batchSize_; return progress("입력 파일 준비");
                }
                if (Step.next_ == JobState::Committing) Step.next_ = JobState::Running;
                if (Step.progress_ && index_ < Plan.entries_.size()) Step.progress_->currentItem_ = currentPaths_[Plan.entries_[index_].member_.toStdString()]; return Step;
            }
            while (index_ < Plan.entries_.size()) {
                const auto& Entry = Plan.entries_[index_]; const auto Path = QDir(temp_->FilePath("input")).filePath(Entry.member_);
                if (Plan.inputPaths_[index_] != Path) { ++index_; continue; }
                if (Entry.source_.entry_.directory_) {
                    if (!QDir().mkpath(Path)) return failed({ErrorCategory::Unavailable, "archive-create-staging-mkdir"}); ++index_; return progress("입력 파일 준비");
                }
                FileOperationRequest Copy; Copy.sources_ = {Entry.source_};
                batchSize_ = 1;
                const auto Folder = QFileInfo(Path).absolutePath();
                // 같은 폴더에 원래 이름으로 받을 파일들은 복사 엔진이 함께 읽는다.
                if (RemoteFile(Entry.source_.entry_.locator_) && QFileInfo(Path).fileName().toStdString() == Entry.source_.entry_.name_) {
                    while (batchSize_ < 256 && index_ + batchSize_ < Plan.entries_.size()) {
                        const auto& Next = Plan.entries_[index_ + batchSize_];
                        const auto File = QFileInfo(Plan.inputPaths_[index_ + batchSize_]);
                        if (Next.source_.entry_.directory_ || !RemoteFile(Next.source_.entry_.locator_) || File.absolutePath() != Folder
                            || File.fileName().toStdString() != Next.source_.entry_.name_) break;
                        Copy.sources_.push_back(Next.source_);
                        ++batchSize_;
                    }
                }
                const auto StageKind = localBuild_ ? LocatorKind::Local : Plan.destination_.kind_;
                Copy.destination_ = {StageKind, Folder.toStdString()};
                if (batchSize_ == 1) Copy.destinationName_ = QFileInfo(Path).fileName().toStdString();
                Copy.destinationWriter_ = MakeNativeWritableStorage(StageKind, MakeNativeReadProvider(StageKind));
                Copy.createParents_ = true; Copy.maxDepth_ = 1;
                auto Prepared = PrepareFileOperation(std::move(Copy), Context.operation_); if (!Prepared.HasValue()) return failed(Prepared.Failure());
                copy_ = std::move(Prepared.Value().task_); innerCommitting_ = false; return progress("입력 파일 준비");
            }
            index_ = Plan.entries_.size(); phase_ = Phase::DirectoryMetadata;
        }
        if (phase_ == Phase::DirectoryMetadata) {
            while (index_) {
                const auto& Entry = Plan.entries_[--index_]; if (!Entry.source_.entry_.directory_) continue;
                if (Plan.inputPaths_[index_] != QDir(temp_->FilePath("input")).filePath(Entry.member_)) continue;
                const auto Path = QDir::toNativeSeparators(QDir(temp_->FilePath("input")).filePath(Entry.member_));
                const auto Handle = CreateFileW(reinterpret_cast<LPCWSTR>(hc::storage::native::FilePath(Path).utf16()), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (Handle == INVALID_HANDLE_VALUE) return failed({ErrorCategory::Unavailable, "archive-create-directory-metadata-open"});
                const auto Ticks = uint64_t(Entry.source_.entry_.modifiedUtcMs_ + 11644473600000LL) * 10000; FILETIME Time{DWORD(Ticks), DWORD(Ticks >> 32)};
                const bool Saved = SetFileTime(Handle, nullptr, nullptr, &Time); CloseHandle(Handle);
                if (!Saved || !SetFileAttributesW(reinterpret_cast<LPCWSTR>(Path.utf16()), FILE_ATTRIBUTE_DIRECTORY | (Entry.source_.entry_.attributes_ & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE))))
                    return failed({ErrorCategory::Unavailable, "archive-create-directory-metadata"});
                return progress("입력 폴더 속성 보존");
            }
            phase_ = Phase::Build; return progress("압축 생성");
        }
        if (phase_ == Phase::Build) {
            // CreatePreparedArchive checks the manifest under the settings lease.
            auto Operation = Context.operation_;
            Operation.reportProgress_ = [this, Publish = Context.publishProgress_, Previous = Operation.reportProgress_,
                LastPublish = std::chrono::steady_clock::time_point{}, Verifying = false](const OperationContext::Progress& Value) mutable {
                if (Previous) Previous(Value);
                if (!Publish) return;
                const auto Now = std::chrono::steady_clock::now();
                if (Verifying == Value.verifying_ && Now - LastPublish < std::chrono::milliseconds(32)) return;
                Verifying = Value.verifying_;
                LastPublish = Now;
                JobProgress Progress;
                Progress.bytesDone_ = Value.bytesDone_; Progress.bytesTotal_ = Value.bytesTotal_;
                if (Value.itemsTotal_) { Progress.phaseItemsDone_ = Value.itemsDone_; Progress.phaseItemsTotal_ = Value.itemsTotal_; }
                if (!Value.currentItem_.empty()) {
                    const auto Found = currentPaths_.find(Value.currentItem_);
                    activeInput_ = Found == currentPaths_.end() ? Value.currentItem_ : Found->second;
                }
                Progress.currentItem_ = activeInput_; present(Progress);
                if (Value.verifying_) Progress.phase_ = JobPhase::Verifying;
                Publish(Progress);
            };
            if (Operation.passwordPrompt_) Operation.passwordPrompt_ = [Prompt = Operation.passwordPrompt_, Target = Plan.destination_.root_](const std::string&, unsigned Attempt, const OperationContext& C) { return Prompt(Target, Attempt, C); };
            if (Operation.interactionStart_) Operation.interactionStart_ = [Prompt = Operation.interactionStart_, Target = Plan.destination_.root_](ProviderInteractionRequest R, const OperationContext& C) { R.subject_ = Target; return Prompt(R, C); };
            if (Operation.interactionPrompt_) Operation.interactionPrompt_ = [Prompt = Operation.interactionPrompt_, Target = Plan.destination_.root_](ProviderInteractionRequest R, const OperationContext& C) { R.subject_ = Target; return Prompt(R, C); };
            if (!sevenZip_ && request_.creator_.descriptor_.kind_ == plugins::ArchiveCreatorKind::BuiltinSevenZip)
                sevenZip_ = plugins::MakeApprovedWcxBackend(request_.creator_.options_);
            auto Settings = request_.value_.settings_;
            if (auto* Seven = std::get_if<plugins::SevenZipCreateSettings>(&Settings); Seven && (request_.value_.selfExtracting_ || request_.value_.deleteSources_ || expected_.exists_)) Seven->verifyContents_ = true;
            if (auto* Iso = std::get_if<plugins::IsoCreateSettings>(&Settings); Iso && (request_.value_.deleteSources_ || expected_.exists_)) Iso->verifyContents_ = true;
            // Native separate outputs have disjoint plans. While the encoder
            // owns the current output, discover at most one subsequent output.
            // Join within this step so no scheduler callback outlives its owner.
            std::jthread Ahead;
            if (planner_ && planner_->CanReadAhead() && Plan.source_.kind_ == LocatorKind::Local
                && (request_.creator_.descriptor_.kind_ == plugins::ArchiveCreatorKind::BuiltinSevenZip
                    || request_.creator_.descriptor_.kind_ == plugins::ArchiveCreatorKind::BuiltinIso)) {
                auto Discovery = Context;
                Discovery.answer_.reset();
                Discovery.publishProgress_ = {};
                Discovery.operation_.reportProgress_ = {};
                Discovery.operation_.progress_ = {};
                Ahead = std::jthread([this, Discovery = std::move(Discovery)](std::stop_token End) mutable {
                    try {
                        while (!End.stop_requested() && !Discovery.pauseSignal_.stop_requested() && !planner_->HasReadyOutput()) {
                            auto Next = planner_->Advance(Discovery);
                            if (Next.error_) aheadFailure_ = std::move(*Next.error_);
                            if (Next.next_ != JobState::Preparing || Next.nextLanes_) break;
                        }
                    } catch (...) { aheadFailure_ = Error{ErrorCategory::Internal, "archive-create-prefetch"}; }
                });
            }
            auto Prepared = CreatePreparedArchive(request_.creator_, Settings, request_.value_.format_, Plan, temp_->FilePath("input"), temp_->Path(), Operation, sevenZip_, true, request_.value_.selfExtracting_, secret_ ? &*secret_ : nullptr);
            if (!Prepared.HasValue() && Prepared.Failure().code_ == "archive-create-settings-busy") {
                auto Step = progress("압축 플러그인 대기");
                Step.deferFor_ = std::chrono::milliseconds(50);
                Step.yieldSlot_ = true;
                return Step;
            }
            if (!Prepared.HasValue()) return failed(Prepared.Failure()); prepared_ = std::move(Prepared.Value());
            if (request_.outputWriter_ && request_.value_.volumeBytes_) {
                const auto Name = QString::fromUtf8(QByteArray::fromPercentEncoding(QByteArray::fromStdString(Plan.destination_.root_).split('/').last()));
                const QDir Folder(temp_->FilePath("volumes"));
                if (!IsSafeArchiveName(Name) || !QDir().mkpath(Folder.path())) return failed({ErrorCategory::Unavailable, "zipx-volume-stage"});
                auto Parts = plugins::PrepareZipxSet(prepared_.path_, {LocatorKind::Local, Folder.filePath(Name).toStdString()}, {}, request_.value_.volumeBytes_, Context.operation_);
                if (!Parts.HasValue()) return failed(Parts.Failure());
                auto Saved = Parts.Value()->Commit(Context.operation_);
                if (!Saved.HasValue()) return failed(Saved.Failure());
                auto Names = Folder.entryList(QDir::Files);
                if (!Names.removeOne(Name)) return failed({ErrorCategory::Unavailable, "zipx-volume-stage"});
                const auto Parent = DirectoryPreparation::ParentOf(Plan.destination_);
                for (const auto& Piece : Names) {
                    auto At = Parent;
                    At.root_ += "/" + RemoteComponent(Piece.toStdString());
                    parts_.push_back({Folder.filePath(Piece), std::move(At), {}});
                }
                // 마지막 조각에 있는 파일 목록은 앞 조각을 모두 올린 뒤에만 보인다.
                parts_.push_back({Folder.filePath(Name), Plan.destination_, expected_});
                index_ = 0; phase_ = Phase::CheckParts;
                return progress("분할 압축 검증 완료");
            }
            if (!request_.outputWriter_ && request_.value_.format_ == "zipx" && request_.creator_.descriptor_.kind_ == plugins::ArchiveCreatorKind::BuiltinSevenZip
                && (request_.value_.volumeBytes_ || expected_.exists_)) {
                auto Published = plugins::PrepareZipxSet(prepared_.path_, Plan.destination_, expected_, request_.value_.volumeBytes_, Context.operation_);
                if (!Published.HasValue() && Published.Failure().code_ == "zipx-volume-collision") {
                    cleanStage();
                    volumeConflict_ = true;
                    phase_ = Phase::Conflict;
                    JobStep Step{JobState::WaitingForUser};
                    Step.interaction_ = InteractionRequest{"", InteractionKind::Rename,
                        QObject::tr("같은 이름의 분할 파일이 있습니다. 다른 압축 파일 이름을 입력하거나 건너뛰세요.").toStdString(),
                        {InteractionChoice::Rename, InteractionChoice::Skip, InteractionChoice::Cancel}, {},
                        Published.Failure().nativePath_, QFileInfo(QString::fromStdString(Plan.destination_.root_)).fileName().toStdString()};
                    return Step;
                }
                if (!Published.HasValue()) return failed(Published.Failure());
                output_ = std::move(Published.Value());
                index_ = 0; phase_ = Phase::Recheck;
                return progress("분할 압축 검증 완료");
            }
            phase_ = Phase::BeginSave;
        }
        if (phase_ == Phase::CheckParts) {
            if (index_ + 1 < parts_.size()) {
                auto& Piece = parts_[index_];
                auto Existing = writer_->Inspect(Piece.target_, Context.operation_);
                if (!Existing.HasValue()) return failed(Existing.Failure());
                if (Existing.Value()) {
                    if (Existing.Value()->directory_) return failed({ErrorCategory::InvalidRequest, "archive-create-output-is-directory"});
                    Piece.expected_ = {true, Existing.Value()->id_.revision_};
                    phase_ = Phase::Conflict;
                    JobStep Step{JobState::WaitingForUser};
                    Step.interaction_ = InteractionRequest{"", InteractionKind::Overwrite,
                        QObject::tr("기존 파일을 작성·검증 후 교체합니다.").toStdString(), {InteractionChoice::Replace, InteractionChoice::Skip, InteractionChoice::Cancel},
                        Existing.Value()->id_, {}, Piece.target_.root_};
                    return Step;
                }
                ++index_;
                return progress("분할 파일 확인");
            }
            index_ = 0; phase_ = Phase::BeginSave;
        }
        if (phase_ == Phase::BeginSave) {
            const auto& File = parts_.empty() ? prepared_.path_ : parts_[part_].path_;
            const auto& Target = parts_.empty() ? Plan.destination_ : parts_[part_].target_;
            auto WriteContext = Context.operation_; WriteContext.expectedWriteBytes_ = uint64_t(QFileInfo(File).size());
            WriteContext.producingContent_ = !localBuild_;
            if (localBuild_) {
                file_ = std::make_unique<QFile>(File);
                if (!file_->open(QIODevice::ReadOnly)) return failed({ErrorCategory::Unavailable, "archive-create-prepared-open"});
                preparedBytes_ = file_->size();
                if (preparedBytes_ < 0) return failed({ErrorCategory::Unavailable, "archive-create-prepared-size"});
                WriteContext.expectedWriteBytes_ = uint64_t(preparedBytes_);
            }
            auto Session = writer_->BeginWrite(Target, parts_.empty() ? expected_ : parts_[part_].expected_, WriteContext); if (!Session.HasValue()) return failed(Session.Failure());
            output_ = std::move(Session.Value());
            if (localBuild_) { phase_ = Phase::Save; return progress("대상 볼륨에 저장"); }
            auto Adopted = output_->AdoptContent({prepared_.path_.toStdString(), temp_}, WriteContext);
            if (!Adopted.HasValue()) return failed(Adopted.Failure());
            index_ = 0; phase_ = Phase::Recheck; return progress("입력 변경 여부 확인");
        }
        if (phase_ == Phase::Save) {
            const auto Capacity = std::min({Context.operation_.maxReadBytes_, Context.operation_.nativeCopyBufferBytes_, size_t(1024 * 1024)});
            if (!Capacity) return failed({ErrorCategory::InvalidRequest, "archive-create-write-budget"});
            const auto Bytes = file_->read(qint64(Capacity));
            if (file_->error() != QFileDevice::NoError || file_->pos() > preparedBytes_) return failed({ErrorCategory::Unavailable, "archive-create-prepared-read"});
            if (Bytes.isEmpty() && !file_->atEnd()) return failed({ErrorCategory::Unavailable, "archive-create-prepared-read"});
            if (!Bytes.isEmpty()) {
                auto Written = output_->Append({reinterpret_cast<const std::byte*>(Bytes.constData()), size_t(Bytes.size())}, Context.operation_); if (!Written.HasValue()) return failed(Written.Failure());
                auto Step = progress("대상 볼륨에 저장"); Step.progress_->bytesDone_ = uint64_t(file_->pos()); Step.progress_->bytesTotal_ = uint64_t(file_->size()); return Step;
            }
            if (file_->pos() != preparedBytes_) return failed({ErrorCategory::Unavailable, "archive-create-prepared-size"});
            file_.reset(); index_ = 0; phase_ = Phase::Recheck;
        }
        if (phase_ == Phase::Recheck) {
            auto ReadContext = Context.operation_;
            ReadContext.workerRead_ = true;
            QElapsedTimer Slice;
            Slice.start();
            const auto Count = Plan.entries_.size() + Plan.directories_.size();
            for (unsigned Checked = 0; index_ < Count; ++Checked, ++index_) {
                if (Checked && (Checked == 64 || Slice.elapsed() >= 10))
                    return progress("입력 변경 여부 확인");
                if (auto Stop = ReadContext.Check({"archive-create"})) return failed(*Stop);
                // Every directory is in directories_, including omitted roots.
                if (index_ < Plan.entries_.size() && Plan.entries_[index_].source_.entry_.directory_) continue;
                const auto& Source = index_ < Plan.entries_.size() ? Plan.entries_[index_].source_
                    : Plan.directories_[index_ - Plan.entries_.size()];
                auto Fresh = Source.reader_->Stat(Source.entry_.id_, ReadContext).get();
                if (!Fresh.HasValue()) return failed(Fresh.Failure());
                if (Fresh.Value().id_ != Source.entry_.id_) return failed({ErrorCategory::StaleRevision, "archive-create-source-changed-before-commit"});
            }
            phase_ = Phase::Commit; return JobStep{JobState::Committing};
        }
        if (!Context.committing_) return failed({ErrorCategory::Internal, "archive-create-commit-boundary"});
        Context.operation_.pinPublishedFile_ = request_.value_.deleteSources_ && !keepSources_;
        auto Committed = output_->Commit(Context.operation_);
        if (!Committed.HasValue()) return failed(Committed.Failure());
        if (request_.outputWriter_ && Context.operation_.pinPublishedFile_) {
            if (Committed.Value().destinationIdentity_.empty()) return failed({ErrorCategory::Unavailable, "archive-create-published-file-unpinned"});
            published_.emplace_back(parts_.empty() ? Plan.destination_ : parts_[part_].target_, Committed.Value().destinationIdentity_);
        } else if (Context.operation_.pinPublishedFile_) {
            if (Committed.Value().destinationLease_)
                destinations_.push_back(std::move(Committed.Value().destinationLease_));
            else
                cleanup_.push_back({ErrorCategory::Unavailable, "archive-create-published-file-unpinned"});
        }
        cleanup_.insert(cleanup_.end(), Committed.Value().cleanupErrors_.begin(), Committed.Value().cleanupErrors_.end());
        if (!parts_.empty() && ++part_ < parts_.size()) {
            output_.reset();
            phase_ = Phase::BeginSave;
            return progress("다음 분할 파일 저장");
        }
        auto Step = progress("출력 생성 완료"); Step.item_ = ItemOutcome{Serialize(Plan.destination_), ItemOutcome::Status::Completed}; Step.item_->destinationCommitted_ = true;
        output_.reset(); cleanStage();
        ++group_; phase_ = Phase::Initialize;
        if (!cleanup_.empty()) {
            Step.next_ = JobState::Failed;
            Step.error_ = cleanup_.front();
        } else if (group_ == outputs_.size() && !planner_) {
            return finishOutputs(std::move(Step));
        }
        return Step;
    }
    std::vector<Error> Finalize(JobState State) override
    {
        secret_.reset(); file_.reset(); planner_.reset();
        if (copy_) { auto Errors = copy_->Finalize(State); cleanup_.insert(cleanup_.end(), Errors.begin(), Errors.end()); copy_.reset(); }
        if (output_) { auto Aborted = output_->Abort(); if (!Aborted.HasValue()) cleanup_.push_back(Aborted.Failure()); output_.reset(); }
        cleanStage();
        destinations_.clear();
        if (elapsed_.isValid()) {
            constexpr const char* Names[] = {"admission", "plan", "initialize", "conflict", "stage", "inputs", "directory-metadata", "build", "check-parts", "begin-save", "save", "recheck", "commit", "remove-sources"};
            static_assert(std::size(Names) == size_t(Phase::RemoveSources) + 1);
            for (size_t I = 0; I < std::size(Names); ++I)
                if (phaseNs_[I]) qInfo() << "archive job step entry" << Names[I] << "us" << phaseNs_[I] / 1000;
            qInfo() << "archive job finalized ms" << elapsed_.elapsed() << "state" << int(State);
        }
        return cleanup_;
    }
private:
    bool separateOutputClaims() const { return request_.value_.composition_.separateArchives_ && !request_.value_.deleteSources_; }
    JobLanes sourceLanes_;
    std::optional<size_t> claimedGroup_;
    size_t totalOutputs_ = 0;
    std::optional<Error> aheadFailure_;
    enum class Phase { Admission, Plan, Initialize, Conflict, CreateStage, PrepareInputs, DirectoryMetadata, Build, CheckParts, BeginSave, Save, Recheck, Commit, RemoveSources };

    void cleanStage()
    {
        parts_.clear(); part_ = 0;
        prepared_ = {};
        if (!temp_) return;
        const auto Path = temp_->Path().toStdString();
        if (!temp_->Remove()) cleanup_.push_back({ErrorCategory::Unavailable, "archive-create-staging-cleanup:" + Path});
        temp_.reset();
    }

    void keepSources()
    {
        keepSources_ = true;
        destinations_.clear();
    }

    JobStep finishOutputs(JobStep Step)
    {
        if (!request_.value_.deleteSources_ || outputs_.empty()) {
            Step.next_ = JobState::Completed;
            return Step;
        }
        if (keepSources_) {
            Step.next_ = JobState::Failed;
            Step.error_ = Error{ErrorCategory::Unavailable, "archive-create-sources-kept-incomplete"};
            return Step;
        }

        // Clear only the archived snapshot. A recursive delete would discover
        // children created after verification and remove unarchived files.
        std::set<std::string> Seen;
        const auto Add = [&](const OperationSource& Source) {
            if (Seen.insert(FileOperationPath(Source.entry_.locator_.root_)).second)
                removals_.push_back(&Source);
        };
        for (const auto& Plan : outputs_) {
            for (const auto& Entry : Plan.entries_)
                if (!Entry.source_.entry_.directory_) Add(Entry.source_);
            for (const auto& Directory : Plan.directories_) Add(Directory);
        }
        std::ranges::sort(removals_, [](const OperationSource* Left, const OperationSource* Right) {
            if (Left->entry_.directory_ != Right->entry_.directory_) return !Left->entry_.directory_;
            return Left->entry_.locator_.root_.size() > Right->entry_.locator_.root_.size();
        });
        phase_ = Phase::RemoveSources;
        index_ = 0;
        Step.next_ = JobState::Running;
        return Step;
    }

    JobStep removeSource(OperationContext Context)
    {
        // 다른 PC의 파일은 핸들로 고정할 수 없어 삭제 직전에 게시된 버전을 다시 확인한다.
        if (!index_ && !published_.empty()) {
            const auto& [At, Token] = published_.back();
            auto Current = request_.outputWriter_->Inspect(At, Context);
            if (!Current.HasValue()) return failed(Current.Failure());
            if (!Current.Value() || !Current.Value()->id_.revision_ || Current.Value()->id_.revision_->token_ != Token)
                return failed({ErrorCategory::StaleRevision, "save.changed"});
            published_.pop_back();
            return JobStep{JobState::Running};
        }
        if (index_ == removals_.size()) return JobStep{JobState::Completed};
        const auto& Source = *removals_[index_];
        const auto Kind = Source.entry_.locator_.kind_;
        auto& Writer = removalWriters_[Kind];
        if (!Writer) Writer = RemoteFile(Source.entry_.locator_) ? request_.removalWriter_ : MakeNativeWritableStorage(Kind, Source.reader_);
        if (!Writer) return failed({ErrorCategory::AccessDenied, "save.denied"});

        Context.allowReadOnlyRemoval_ = true;
        auto Removed = Writer->Remove(Source.entry_, Context);
        const auto Location = Serialize(Source.entry_.locator_);
        JobStep Step;
        Step.progress_ = JobProgress{};
        Step.progress_->currentItem_ = Location;
        if (!Removed.HasValue()) {
            auto Error = Removed.Failure();
            Error.nativePath_ = Source.entry_.locator_.root_;
            Step.next_ = JobState::Failed;
            Step.error_ = Error;
            Step.item_ = ItemOutcome{Location, ItemOutcome::Status::Failed, std::move(Error)};
            return Step;
        }
        ++index_;
        Step.item_ = ItemOutcome{Location, ItemOutcome::Status::Completed, {}, false, true};
        if (index_ == removals_.size()) Step.next_ = JobState::Completed;
        return Step;
    }

    JobStep failed(Error Error) { JobStep Step{JobState::Failed}; Step.error_ = std::move(Error); return Step; }
    JobStep progress(const char*) const {
        JobStep Step{JobState::Running};
        Step.progress_ = JobProgress{};
        if(group_<outputs_.size()){
            const auto& Plan=outputs_[group_];
            if(phase_==Phase::Build)Step.progress_->currentItem_=activeInput_;
            else if(phase_==Phase::Commit||phase_==Phase::Save)Step.progress_->currentItem_=Plan.destination_.root_;
            else if(phase_==Phase::Recheck&&index_&&index_<=Plan.entries_.size())Step.progress_->currentItem_=currentPaths_.at(Plan.entries_[index_-1].member_.toStdString());
            else if(index_<Plan.entries_.size())Step.progress_->currentItem_=currentPaths_.at(Plan.entries_[index_].member_.toStdString());
        }
        return Step;
    }
    QElapsedTimer elapsed_;
    std::array<qint64, size_t(Phase::RemoveSources) + 1> phaseNs_{};
    CreateJobRequest request_;
    std::optional<Password> secret_;
    Phase phase_ = Phase::Admission;
    std::unique_ptr<CreationPlanner> planner_; std::vector<OutputPlan> outputs_; size_t group_ = 0, index_ = 0;
    std::shared_ptr<native::TemporaryDirectory> temp_; std::unique_ptr<IJobTask> copy_; bool innerCommitting_ = false;
    std::shared_ptr<plugins::IArchiveBackend> sevenZip_;
    struct Part { QString path_; Locator target_; DestinationExpectation expected_; };
    std::vector<Part> parts_;
    std::vector<std::pair<Locator, std::string>> published_;
    size_t batchSize_ = 1, part_ = 0;
    bool localBuild_ = false, volumeConflict_ = false;
    qint64 preparedBytes_ = 0;
    bool keepSources_ = false;
    std::vector<std::shared_ptr<void>> destinations_;
    std::vector<const OperationSource*> removals_;
    std::map<LocatorKind, std::shared_ptr<IWritableStorage>> removalWriters_;
    std::map<std::string, std::string> currentPaths_; std::string activeInput_;
    DestinationExpectation expected_; std::shared_ptr<IWritableStorage> writer_; std::unique_ptr<IWriteSession> output_;
    PreparedArchiveOutput prepared_; std::unique_ptr<QFile> file_; std::vector<Error> cleanup_;
    std::vector<uint64_t> inputBytes_;
};
}
Result<PreparedJob> PrepareCreation(CreateJobRequest Request, OperationContext Context, std::optional<Password> Secret)
{
    auto Checked = plugins::ValidateArchiveCreateSelection(Request.creator_.descriptor_, Request.value_.creator_.identity_, Request.value_.format_); if (!Checked.HasValue()) return Checked.Failure();
    if (!Request.creator_.available_ || Request.creator_.descriptor_.id_ != Request.value_.creator_.id_) return Error{ErrorCategory::Unavailable, "archive-create-creator-unavailable"};
    if ((!Request.selection_ || !Request.selection_->Count()) && Request.sources_.empty()) return Error{ErrorCategory::InvalidRequest, "archive-create-empty-selection"};
    const auto Capability = Checked.Value();
    Checked = plugins::ValidateArchiveCreateSelection(Request.value_.creator_, Request.creator_.descriptor_.identity_, Request.value_.format_); if (!Checked.HasValue()) return Checked.Failure();
    if (Capability != Checked.Value() || Request.creator_.descriptor_.kind_ != Request.value_.creator_.kind_)
        return Error{ErrorCategory::StaleRevision, "archive-creator-identity-changed"};
    const auto Kind = Request.creator_.descriptor_.kind_;
    if ((Kind == plugins::ArchiveCreatorKind::BuiltinSevenZip && !std::holds_alternative<plugins::SevenZipCreateSettings>(Request.value_.settings_))
        || (Kind == plugins::ArchiveCreatorKind::BuiltinIso && !std::holds_alternative<plugins::IsoCreateSettings>(Request.value_.settings_))
        || ((Kind == plugins::ArchiveCreatorKind::Wcx || Kind == plugins::ArchiveCreatorKind::DopusVfs) && !std::holds_alternative<plugins::ExternalArchiveCreateSettings>(Request.value_.settings_)))
        return Error{ErrorCategory::InvalidRequest, "archive-create-settings-kind-mismatch"};
    if (const auto* Settings = std::get_if<plugins::SevenZipCreateSettings>(&Request.value_.settings_)) { auto Valid = plugins::ValidateSevenZipSettings(Request.value_.format_, *Settings); if (!Valid.HasValue()) return Valid.Failure(); }
    if (const auto* Settings = std::get_if<plugins::IsoCreateSettings>(&Request.value_.settings_)) { auto Valid = ValidateIsoSettings(*Settings); if (!Valid.HasValue()) return Valid.Failure(); }
    const auto& R = Request.value_;
    const auto* Seven = std::get_if<plugins::SevenZipCreateSettings>(&R.settings_);
    const auto* External = std::get_if<plugins::ExternalArchiveCreateSettings>(&R.settings_);
    const bool Encrypt = Seven ? Seven->encrypt_ : External && External->encrypt_;
    if (External && (((Encrypt || R.selfExtracting_) && !Capability.verifiedRepack_)
        || (External->encryptHeaders_ && (!Encrypt || R.format_ != "7z"))
        || (External->useWcxPassword_ && (!Capability.verifiedWcxPassword_ || !Encrypt || External->encryptHeaders_ || R.selfExtracting_))))
        return Error{ErrorCategory::Unsupported, "archive-create-invalid-protection"};
    if (R.volumeBytes_ && (Kind != plugins::ArchiveCreatorKind::BuiltinSevenZip || R.format_ != "zipx"
        || R.volumeBytes_ < 65536 || R.volumeBytes_ >= UINT32_MAX))
        return Error{ErrorCategory::InvalidRequest, "zipx-volume-options"};
    if (R.selfExtracting_ && (R.format_ != "7z" || (Seven && !plugins::SupportsSfxMethod(*Seven))))
        return Error{ErrorCategory::Unsupported, "archive-create-sfx-method"};
    if (!R.composition_.separateArchives_ && QFileInfo(QString::fromStdString(R.output_.root_)).suffix().compare(
            QString::fromStdString(R.FinalExtension()), Qt::CaseInsensitive))
        return Error{ErrorCategory::InvalidRequest, "archive-create-invalid-output-name"};
    if (((Secret || Request.requestPassword_) && !Encrypt) || (External && Encrypt && !Secret && !Request.requestPassword_))
        return Error{ErrorCategory::InvalidRequest, "archive-create-invalid-protection"};
    if (Secret) {
        const auto& Bytes = Secret->Value();
        auto Text = QString::fromUtf8(Bytes.data(), qsizetype(Bytes.size()));
        const bool ValidPassword = QByteArrayView(Bytes.data(), qsizetype(Bytes.size())).isValidUtf8()
            && ValidCreationPassword(Text, R.format_);
        Text.fill(QChar::Null);
        if (!ValidPassword) return Error{ErrorCategory::InvalidRequest, "archive-create-invalid-password"};
    }
    auto Valid = ValidateOutputLocation(Request.value_.output_, Request.sources_); if (!Valid.HasValue()) return Valid.Failure();
    Request.value_.composition_.omitSelectedFolderRoot_ = Request.value_.composition_.OmitSelectedFolderRoot();
    // A retried job has no live lease over previously completed outputs.
    if (!Request.completedOutputs_.empty()) Request.value_.deleteSources_ = false;
    if (RemoteFile(R.output_) != bool(Request.outputWriter_)) return Error{ErrorCategory::InvalidRequest, "archive-create-invalid-output"};
    if (RemoteFile(R.sourceRoot_)) Context.fileCopyWorkers_ = 0;
    JobRequest Job; Job.correlationId_ = Request.value_.correlationId_; Job.operation_ = Context;
    Job.deferred_ = Request.value_.schedule_ == plugins::ArchiveCreateSchedule::Queued;
    if (Request.value_.composition_.separateArchives_ && !Request.selection_) {
        std::set<QString> Names;
        for (const auto& Source : Request.sources_) {
            auto Output = SeparateArchiveOutput(Source.entry_, Request.value_.output_, Request.value_.FinalExtension(), Request.value_.outputNames_, Names);
            if (!Output.HasValue()) return Output.Failure();
            if (Request.value_.deleteSources_ && !Request.completedOutputs_.contains(Serialize(Output.Value()))) Job.resourceLanes_.push_back(FileOperationLane(Output.Value()));
        }
    } else if (!Request.selection_) Job.resourceLanes_.push_back(FileOperationLane(Request.value_.output_));
    const auto ReserveSource = [&](const Locator& At) {
        auto& Claims = Request.value_.deleteSources_ || At.kind_ == LocatorKind::Plugin ? Job.resourceLanes_ : Job.readLanes_;
        Claims.push_back(FileOperationLane(At));
    };
    if (!Request.selection_) {
        for (const auto& Source : Request.sources_) ReserveSource(Source.entry_.locator_);
    }
    Job.metadata_.destination_ = Request.value_.output_.root_; Job.metadata_.options_ = R.format_ + (R.selfExtracting_ ? " SFX" : "") + " · " + Request.value_.creator_.displayName_;
    Job.metadata_.source_ = Request.sources_.size() == 1 ? Serialize(Request.sources_.front().entry_.locator_) : Request.value_.sourceRoot_.root_;
    Job.metadata_.kind_ = Request.value_.composition_.separateArchives_ ? JobKind::ArchiveSeparate
        : Request.value_.format_ == "iso" ? JobKind::IsoCreate : JobKind::ArchiveCreate;
    JobLanes Sources;
    if (Request.value_.composition_.separateArchives_ && !Request.value_.deleteSources_) Sources = {Job.resourceLanes_, Job.readLanes_};
    auto Writer = Request.outputWriter_;
    const auto Folder = R.composition_.separateArchives_ ? R.output_ : DirectoryPreparation::ParentOf(R.output_);
    std::unique_ptr<IJobTask> Task = std::make_unique<CreateTask>(std::move(Request), std::move(Sources), std::move(Secret));
    if (Writer) Task = std::make_unique<DirectoryPreparation>(Folder, std::move(Writer), std::move(Task));
    return PreparedJob{std::move(Job), std::move(Task)};
}
CreateJobRequest RetryCreation(CreateJobRequest Request, const JobResult& Result)
{
    for (const auto& Item : Result.items_) if (Item.destinationCommitted_) Request.completedOutputs_.insert(Item.item_);
    Request.value_.schedule_ = plugins::ArchiveCreateSchedule::Immediate; Request.value_.correlationId_.clear(); return Request;
}
}
