#include "stdafx.h"
#include "jobs.hpp"

/// 고유 라이브러리
#include "UniqueLibs/nativeWritableStorage.hpp"
/// 공통 라이브러리
#include "commonLibs/operations/fileOperation.hpp"
#include "commonLibs/operations/itemOutcomeStore.hpp"
#include "commonLibs/Qt/sha256.hpp"
#include "commonLibs/remote/path/location.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QSaveFile>
#include <QObject>
#include <algorithm>
#include <QDateTime>
#include <QFileInfo>
#include <QDir>
#include <QScopeGuard>
#include <QSet>
#include <filesystem>

namespace hc::remote::peer
{
namespace
{
using namespace operations;
using policy::Checked;
using policy::Resolved;
using storage::ErrorCategory;

QString leaf(const std::string& Value)
{
    return QDir::fromNativeSeparators(QString::fromStdString(Value)).section('/', -1).left(255);
}

QString plain(QString Path)
{
    if (Path.startsWith("\\\\?\\UNC\\")) return "\\\\" + Path.mid(8);
    return Path.startsWith("\\\\?\\") ? Path.mid(4) : Path;
}

QString native(const Resolved& Item)
{
    auto Path = plain(Item.actual_);
    if (!Item.object_) {
        if (!Path.endsWith('\\')) Path += '\\';
        Path += Item.leaf_;
    }
    return Path;
}

struct Values
{
    QCborArray results_;
};

// Files another PC sends for an archive wait next to that archive, in a hidden
// folder of its own. The folder goes away with this object, whoever holds it last.
struct Stage
{
    static QString Leaf(const QString& Id) { return ".hc-add-" + Id; }

    static void Clear(const std::wstring& Folder)
    {
        std::vector<std::wstring> Names;
        std::error_code Code;
        for (std::filesystem::directory_iterator At(Folder, Code), End; !Code && At != End; At.increment(Code))
            Names.push_back(At->path().native());
        for (const auto& Name : Names) {
            const auto Attributes = GetFileAttributesW(Name.c_str());
            if (Attributes == INVALID_FILE_ATTRIBUTES) continue;
            if (Attributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(Name.c_str(), Attributes & ~FILE_ATTRIBUTE_READONLY);
            // A link is removed itself. What it points to is not part of the folder.
            if ((Attributes & FILE_ATTRIBUTE_DIRECTORY) && !(Attributes & FILE_ATTRIBUTE_REPARSE_POINT)) Clear(Name);
            if (Attributes & FILE_ATTRIBUTE_DIRECTORY) RemoveDirectoryW(Name.c_str());
            else DeleteFileW(Name.c_str());
        }
    }

    // False keeps the record, and the next start tries again.
    static bool Discard(const QString& Path, const QByteArray& Id)
    {
        const auto Name = Path.toStdWString();
        // Fails while anything else, such as another HC, still uses the folder.
        Handle Folder(CreateFileW(Name.c_str(), DELETE | FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!Folder) return GetLastError() == ERROR_FILE_NOT_FOUND;
        if (paths::identity(Folder.value_, nullptr, true) != Id) return true;
        for (int Try = 0; Try < 3; ++Try) {
            Clear(Name);
            FILE_DISPOSITION_INFO Delete{TRUE};
            if (SetFileInformationByHandle(Folder.value_, FileDispositionInfo, &Delete, sizeof Delete)) return true;
        }
        return false;
    }

    // Folders left by a process that ended without cleaning up.
    static void Sweep(const QDir& Records)
    {
        for (const auto& Name : Records.entryList({"*.hc-stage"}, QDir::Files | QDir::NoSymLinks)) {
            QFile File(Records.filePath(Name));
            if (!File.open(QIODevice::ReadOnly) || File.size() > 1024 * 1024) continue;
            const auto M = Decode(File.readAll());
            const bool Old = QFileInfo(File).lastModified().daysTo(QDateTime::currentDateTime()) > 30;
            File.close();
            const auto Id = Name.chopped(9);
            const auto Path = M ? M->value(1).toString() : QString();
            const bool Known = ValidId(Id) && Path.startsWith("\\\\?\\") && Path.endsWith('\\' + Leaf(Id));
            if (!Known || Discard(Path, M->value(2).toByteArray()) || Old) File.remove();
        }
    }

    ~Stage()
    {
        folder_ = Handle();
        if (path_.isEmpty() || Discard(path_, id_)) QFile::remove(file_);
    }

    Principal owner_;
    QString path_, file_;
    QByteArray id_;
    Handle folder_; // keeps the folder from being renamed or deleted
    ULONGLONG alone_ = GetTickCount64(); // since its owner had no connection
};

struct Measure final : IJobTask
{
    std::shared_ptr<policy::Authority> auth_;
    Principal who_;
    std::shared_ptr<Values> values_;
    QList<Path> remaining_;
    std::optional<Resolved> current_;
    std::unique_ptr<storage::IEntryCursor> cursor_;
    Path at_;
    bool hash_ = false;
    crypto::Sha256 digest_;
    JobProgress progress_;
    JobStep Advance(JobStepContext Context) override
    {
        auto Failure = [] {
            JobStep Step{JobState::Failed};
            Step.error_ = storage::Error{ErrorCategory::AccessDenied, "peer.scope"};
            return Step;
        };
        if (!current_) {
            if (remaining_.isEmpty()) return JobStep{JobState::Completed, progress_};
            at_ = remaining_.takeLast();
            if (!at_.hops_.isEmpty()) return Failure();
            current_ = auth_->Resolve(who_, at_, policy::Intent::Read);
            if (!current_) return Failure();
            progress_.currentItem_ = current_->leaf_.toStdString();
            if (current_->directory_) {
                if (hash_) return Failure();
                cursor_ = storage::NativeDirectoryCursor(current_->object_, {storage::LocatorKind::Local, native(*current_).toStdString()});
                if (!cursor_) return Failure();
            }
        }
        if (current_->stop_.stop_requested()) return JobStep{JobState::Cancelled};
        if (cursor_) {
            auto Page = cursor_->Next(128, Context.operation_).get();
            if (!Page.HasValue()) return Failure();
            for (const auto& E : Page.Value().entries_) {
                if (E.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) continue;
                if (!E.directory_) progress_.bytesDone_ += E.size_;
                else {
                    auto Child = at_;
                    Child.expected_.clear();
                    Child.segments_ << QString::fromStdString(E.name_);
                    if (remaining_.size() >= 65536 || Child.segments_.size() > 128) return Failure();
                    remaining_ << Child;
                }
            }
            if (!Page.Value().end_) return JobStep{JobState::Running, progress_};
            cursor_.reset();
        } else if (hash_) {
            QByteArray Block(1024 * 1024, Qt::Uninitialized);
            DWORD N{};
            if (!ReadFile(current_->object_, Block.data(), DWORD(Block.size()), &N, nullptr)) return Failure();
            if (N) {
                digest_.AddData(QByteArrayView(Block.constData(), N));
                progress_.bytesDone_ += N;
                return JobStep{JobState::Running, progress_};
            }
            QByteArray Rev;
            if (paths::identity(current_->object_, &Rev, true) != current_->id_ || Rev != current_->revision_) return Failure();
            values_->results_.append(QCborArray{current_->leaf_, digest_.Result().toHex()});
            digest_.Reset();
        } else {
            LARGE_INTEGER Size{};
            if (!GetFileSizeEx(current_->object_, &Size)) return Failure();
            progress_.bytesDone_ += Size.QuadPart;
        }
        current_.reset();
        return JobStep{JobState::Running, progress_, ItemOutcome{progress_.currentItem_}};
    }
    std::vector<storage::Error> Finalize(JobState) override { return {}; }
};

// Keep the approved root and parent handles alive until the native engine
// has completed cleanup, including a cancelled or never-started job.
struct BoundTask final : IJobTask
{
    Checked checked_;
    std::shared_ptr<Stage> stage_;
    std::unique_ptr<IJobTask> inner_;
    std::optional<storage::Password> password_;
    std::string subject_;
    bool awaiting_ = false;
    JobStep Advance(JobStepContext C) override
    {
        if (checked_.stop_.stop_requested()) return JobStep{JobState::Cancelled};
        if (checked_.spec_.op_ != "extract") return inner_->Advance(std::move(C));
        // A header and its data stream can prompt separately. Only reuse an
        // answer in this live task for the same archive, never for a retry.
        if (awaiting_ && C.answer_ && C.answer_->choice_ == InteractionChoice::Confirm)
            password_.emplace(C.answer_->value_);
        awaiting_ = false;
        auto Step = inner_->Advance(C);
        if (Step.interaction_ && Step.interaction_->kind_ == InteractionKind::Password) {
            const auto& Q = *Step.interaction_;
            if (password_ && subject_ == Q.source_ && Q.passwordAttempt_ <= 1) {
                C.answer_ = InteractionAnswer{Q.id_, InteractionChoice::Confirm, password_->Value()};
                return inner_->Advance(std::move(C));
            }
            password_.reset();
            subject_ = Q.source_;
            awaiting_ = true;
        }
        return Step;
    }
    CompletedEffects TakeCompletedEffects() override { return inner_->TakeCompletedEffects(); }
    std::vector<storage::Error> Finalize(JobState S) override
    {
        inner_->finalizeProgress_ = finalizeProgress_;
        auto Result = inner_->Finalize(S);
        inner_.reset();
        password_.reset();
        checked_ = {};
        stage_.reset();
        return Result;
    }
};

std::optional<PreparedJob> prepare(const Principal& Who, const std::shared_ptr<policy::Authority>& Auth,
    const JobSpec& Spec, const QString& Name, std::shared_ptr<Values> Output, remote::Error& Failure, const Jobs::ArchiveFactory& Archives,
    std::shared_ptr<Stage> Folder)
{
    auto Native = [&](const storage::Error& E) -> std::optional<PreparedJob> {
        auto Code = QString::fromStdString(E.code_);
        if (Code.startsWith("win32:")) Failure = policy::FileError(Code.mid(6).toUInt());
        else if (Code == "archive-password-required") Failure = {E.category_, Code, true};
        else if (E.category_ == ErrorCategory::AccessDenied) Failure = policy::FileError(ERROR_ACCESS_DENIED);
        else if (E.category_ == ErrorCategory::NotFound) Failure = policy::FileError(ERROR_FILE_NOT_FOUND);
        else if (E.category_ == ErrorCategory::StaleRevision) Failure = policy::FileError(ERROR_REVISION_MISMATCH);
        else Failure = {E.category_, "file.failed"};
        return {};
    };
    DWORD Code{};
    auto Bound = Auth->Check(Who, Spec, &Code);
    if (!Bound) Failure = policy::FileError(Code);
    if (!Bound || Bound->stop_.stop_requested()) return {};
    if (Folder) Bound->stage_ = plain(Folder->path_);
    auto Op = Spec.op_;
    PreparedJob Job;
    if (Op == "createArchive" || Op == "extract" || Op == "addArchive" || Op == "removeArchive") {
        if (!Archives) return {};
        auto Prepared = Archives(Who, Auth, *Bound);
        if (!Prepared.HasValue()) return Native(Prepared.Failure());
        Job = std::move(Prepared.Value());
    } else if (Op == "size" || Op == "hash") {
        auto Task = std::make_unique<Measure>();
        Task->auth_ = Auth;
        Task->who_ = Who;
        Task->hash_ = Op == "hash";
        Task->values_ = Output;
        Task->remaining_ = Spec.sources_;
        for (qsizetype I = 0; I < Task->remaining_.size(); ++I) {
            Task->remaining_[I].expected_ = Bound->sources_[I].Expected();
            Job.request_.readLanes_.push_back(FileOperationLane({storage::LocatorKind::Local, native(Bound->sources_[I]).toStdString()}));
        }
        Job.task_ = std::move(Task);
    } else {
        auto Reader = storage::MakeNativeReadProvider(storage::LocatorKind::Local);
        auto Writer = storage::MakeNativeWritableStorage(storage::LocatorKind::Local, Reader);
        FileOperationRequest R;
        R.operation_ = Op == "copy" ? FileOperation::Copy : Op == "move" ? FileOperation::Move
            : Op == "rename" ? FileOperation::Rename : Op == "mkdir" ? FileOperation::MakeDirectory : FileOperation::Delete;
        R.deleteMode_ = Op == "recycle" ? DeleteMode::Recycle : DeleteMode::Permanent;
        R.confirmDelete_ = false;
        R.copyOptions_ = {Spec.options_.value(8).toBool(true), Spec.options_.value(9).toBool(), false, false};
        R.includePattern_ = Spec.options_.value(13).toString("*").toStdString();
        R.destinationName_ = Spec.options_.value(15).toString().toStdString();
        auto Conflict = Spec.options_.value(6).toString();
        R.conflict_ = Conflict == "skip" ? ConflictPolicy::Skip : Conflict == "replace" ? ConflictPolicy::Replace
            : Conflict == "number" ? ConflictPolicy::Number : ConflictPolicy::Ask;
        for (auto& Source : Bound->sources_) {
            if (!Source.hops_.isEmpty()) return {};
            storage::Locator At{storage::LocatorKind::Local, native(Source).toStdString()};
            auto Item = Reader->Resolve(At, {}).get();
            if (!Item.HasValue()) return Native(Item.Failure());
            if (!Item.Value().id_.revision_) return Native({ErrorCategory::StaleRevision, "revision"});
            R.sources_.push_back({Item.Value(), Reader, Writer});
            // The mutation provider reopens for DELETE and compares the
            // captured revision. Keep the parent pinned across this handoff.
            if (Op != "copy") {
                if (Source.held_.empty()) return {};
                Source.held_.pop_back();
                Source.object_ = nullptr;
            }
        }
        if (Bound->destination_) {
            R.destination_ = {storage::LocatorKind::Local, native(*Bound->destination_).toStdString()};
            R.destinationWriter_ = Writer;
        }
        auto Prepared = PrepareFileOperation(std::move(R));
        if (!Prepared.HasValue()) return Native(Prepared.Failure());
        Job = std::move(Prepared.Value());
    }
    Job.request_.correlationId_ = ("hc-peer-" + QString::fromLatin1(Who.peer_.toHex()) + "-" + Spec.operationId_).toStdString();
    const QHash<QString, QString> Labels{{"copy", QObject::tr("복사")}, {"move", QObject::tr("이동")},
        {"delete", QObject::tr("영구 삭제")}, {"recycle", QObject::tr("휴지통으로 이동")},
        {"rename", QObject::tr("이름 변경")}, {"mkdir", QObject::tr("새 폴더")},
        {"createArchive", QObject::tr("압축")}, {"extract", QObject::tr("압축 해제")},
        {"addArchive", QObject::tr("압축 파일에 추가")}, {"removeArchive", QObject::tr("압축 파일에서 삭제")},
        {"size", QObject::tr("크기 계산")}, {"hash", QObject::tr("해시 계산")}};
    auto Subject = Spec.sources_.isEmpty() ? Bound->destination_->leaf_ : Bound->sources_.front().leaf_;
    if (Spec.sources_.size() > 1) Subject = QObject::tr("%1 외 %2개").arg(Subject).arg(Spec.sources_.size() - 1);
    Job.request_.metadata_.label_ = QObject::tr("%1 · %2").arg(Labels.value(Op), Subject).toStdString();
    Job.request_.metadata_.requestedBy_ = Name.toStdString();
    auto& Context = Job.request_.operation_;
    Context.stopToken_ = Bound->stop_;
    // The same speed as a copy started on this PC. Zero leaves the number of workers to the drive.
    if (Op == "copy" || Op == "move" || Op == "extract") Context.flushFileContents_ = Spec.options_.value(16).toBool();
    if (Op == "copy") Context.fileCopyWorkers_ = 0;
    if (Op == "copy" || Op == "move") Context.fileTransferWorkers_ = 0;
    if (Op == "delete") Context.fileDeleteWorkers_ = 0;
    // Repacking a protected archive needs its password. The question goes to the other PC.
    Context.providerInteractions_ = Op == "addArchive" || Op == "removeArchive";
    auto Wrapper = std::make_unique<BoundTask>();
    Wrapper->checked_ = std::move(*Bound);
    Wrapper->stage_ = std::move(Folder);
    Wrapper->inner_ = std::move(Job.task_);
    Job.task_ = std::move(Wrapper);
    return Job;
}

QCborMap project(const JobSnapshot& V)
{
    auto& P = V.progress_;
    QCborMap M{{1, QString::fromStdString(V.id_)}, {3, int(V.state_)}, {4, int(P.phase_)}, {5, qint64(P.bytesDone_)},
        {6, P.bytesTotal_ ? qint64(*P.bytesTotal_) : -1}, {7, qint64(V.bytesPerSecond_)},
        {8, int(V.wait_.reason_)}, {9, leaf(P.currentItem_)}, {11, qint64(V.completedItems_)},
        {12, qint64(V.skippedItems_)}, {13, qint64(V.failedItems_)}};
    if (V.error_) M.insert(14, QString::fromStdString(V.error_->code_));
    if (V.interaction_) {
        auto& Q = *V.interaction_;
        QCborArray Choices;
        for (auto C : Q.choices_)
            if (C != InteractionChoice::Elevate && C != InteractionChoice::ElevateAll) Choices.append(int(C));
        QCborMap Question{{1, QString::fromStdString(Q.id_)}, {2, int(Q.kind_)}, {3, Choices},
            {4, leaf(Q.source_)}, {5, leaf(Q.destination_)}};
        if (Q.resource_.has_value() && Q.resource_->revision_)
            Question.insert(6, crypto::Sha256::Hash(QByteArray::fromStdString(Q.resource_->revision_->token_)));
        if (Q.kind_ == InteractionKind::Elevation || std::ranges::any_of(Q.choices_, [](auto C) {
            return C == InteractionChoice::Elevate || C == InteractionChoice::ElevateAll;
        })) Question.insert(7, "admin.required");
        if (Q.kind_ == InteractionKind::Password) Question.insert(8, int(Q.passwordAttempt_));
        M.insert(10, Question);
    }
    return M;
}
struct Record
{
    QByteArray peer_, key_, digest_;
    QString operation_, file_;
    QString stage_; // results name their place in this folder
    qint64 generation_ = 0, sequence_ = 0, completed_ = 0;
    bool acknowledged_ = false;
    std::optional<JobHandle> handle_;
    std::shared_ptr<Values> output_ = std::make_shared<Values>();
    QCborMap last_;
    ULONGLONG next_ = 0;
    std::unique_ptr<std::stop_callback<std::function<void()>>> revoked_;

    bool Save() const
    {
        auto Bytes = Encode({{1, peer_}, {2, key_}, {3, generation_}, {4, operation_}, {5, digest_},
            {6, last_}, {7, completed_}, {8, acknowledged_}});
        // A virus check can hold the file that was written a moment ago. A failure here cancels the job.
        for (int Try = 0; !Bytes.isEmpty() && Try < 10; ++Try) {
            if (Try) Sleep(20);
            QSaveFile File(file_);
            if (File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size() && File.commit()) return true;
        }
        return false;
    }

    bool Owns(const Principal& Who) const
    {
        return Who.peer_ == peer_ && key_ == Who.key_ && generation_ == Who.generation_;
    }

    QCborArray Page(qint64 Offset) const
    {
        QCborArray Results;
        if (!handle_ || handle_->completion_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return Results;
        const auto& Job = handle_->completion_.get();
        auto Add = [&](const ItemOutcome& Item) {
            QCborArray Row{leaf(Item.item_), int(Item.status_), Item.destinationCommitted_, Item.sourceRemoved_,
                Item.error_ ? QString::fromStdString(Item.error_->code_) : QString()};
            if (!stage_.isEmpty()) {
                const auto At = storage::ParseLocator(Item.item_);
                const auto Path = At.HasValue() ? QString::fromStdString(At.Value().root_) : QString();
                const bool Inside = Path.startsWith(stage_ + '\\') && Path.size() - stage_.size() <= 2048;
                Row.append(Inside ? QDir::fromNativeSeparators(Path.mid(stage_.size() + 1)) : QString());
            }
            Results.append(Row);
        };
        if (Job.outcomes_) {
            auto Page = Job.outcomes_->Read(Offset, 128);
            if (Page.HasValue()) for (const auto& Item : Page.Value().items_) Add(Item);
        } else for (auto I = size_t(Offset); I < Job.items_.size() && Results.size() < 128; ++I) Add(Job.items_[I]);
        return Results;
    }

    void Refresh(JobScheduler& Scheduler)
    {
        if (!handle_ || completed_) return;
        auto Now = GetTickCount64();
        auto Current = Scheduler.Snapshot(handle_->id_);
        bool Done = handle_->completion_.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
        if (!Done && (!Current.HasValue() || IsTerminal(Current.Value().state_))) return;
        const auto& Snapshot = Done ? handle_->completion_.get().snapshot_ : Current.Value();
        if (!Done && !Snapshot.interaction_ && !last_.contains(10) && Now < next_) return;
        auto Map = project(Snapshot);
        if (Done) {
            completed_ = QDateTime::currentSecsSinceEpoch();
            Map.insert(15, Page(0));
            QCborArray Batch;
            for (auto V : output_->results_) {
                if (Batch.size() == 128) break;
                Batch.append(V);
            }
            Map.insert(16, Batch);
        }
        Map.insert(2, sequence_);
        if (Map == last_) {
            if (Done && !Save()) completed_ = 0;
            return;
        }
        Map.insert(2, ++sequence_);
        last_ = Map;
        next_ = Now + 250;
        if (Done && !Save()) completed_ = 0;
    }
};
}

struct Jobs::State
{
    operations::JobScheduler& scheduler_;
    pair::Registry& registry_;
    Lookup find_;
    ArchiveFactory archives_;
    QString directory_;
    std::mutex mutex_;
    QHash<QString, std::shared_ptr<Record>> operations_, ids_;
    QHash<QByteArray, std::shared_ptr<Batches>> batches_;
    QHash<QString, std::shared_ptr<Stage>> stages_;
    QHash<QByteArray, QSet<QByteArray>> sessions_;
    struct Delivery final : commands::IExecutor
    {
        bool Post(std::function<void()> Work) override { Work(); return true; }
    };
    using Wake = std::stop_callback<std::function<void()>>;
    struct Waiter
    {
        Principal who_;
        quint64 request_ = 0;
        std::shared_ptr<Record> record_;
        std::shared_ptr<policy::Authority> auth_;
        qint64 sequence_;
        QDeadlineTimer deadline_;
        std::stop_token stop_;
        Options::Finish finish_;
        std::shared_ptr<Wake> interrupt_;
    };
    QList<Waiter> waiting_;
    std::shared_ptr<Handle> event_ = std::make_shared<Handle>(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    commands::EventSubscription notifications_;
    std::jthread observer_;

    void Prune()
    {
        auto Now = QDateTime::currentSecsSinceEpoch();
        QList<std::shared_ptr<Record>> History;
        for (auto& E : std::as_const(operations_)) if (!E->acknowledged_ && E->completed_) History << E;
        std::sort(History.begin(), History.end(), [](const auto& A, const auto& B) { return A->completed_ > B->completed_; });
        for (auto I = operations_.begin(); I != operations_.end();) {
            const auto& E = I.value();
            if (E->completed_ && (Now - E->completed_ > (E->acknowledged_ ? 30 : 90) * 86400
                || (!E->acknowledged_ && History.size() > 1000 && History.indexOf(E) >= 1000))
                && QFile::remove(E->file_)) {
                ids_.remove(E->last_.value(1).toString());
                I = operations_.erase(I);
            } else ++I;
        }
    }

    void Observe(std::stop_token Stop)
    {
        std::stop_callback Exit(Stop, [Event = event_] { SetEvent(Event->value_); });
        DWORD Timeout = INFINITE;
        while (!Stop.stop_requested()) {
            WaitForSingleObject(event_->value_, Timeout);
            if (Stop.stop_requested()) break;
            Timeout = INFINITE;
            std::unique_lock Guard(mutex_);
            bool Completed = false;
            for (auto& E : std::as_const(operations_)) {
                if (!E->handle_ || E->completed_) continue;
                E->Refresh(scheduler_);
                if (E->completed_) Completed = true;
                else Timeout = 250;
            }
            QList<std::pair<Options::Finish, Frame>> Ready;
            for (auto I = waiting_.begin(); I != waiting_.end();) {
                auto& E = *I->record_;
                bool Cancelled = I->stop_.stop_requested();
                bool Allowed = I->auth_->Allows(I->who_, policy::Right::Read);
                if (!Cancelled && Allowed && !E.completed_ && I->sequence_ == E.sequence_ && !I->deadline_.hasExpired()) {
                    Timeout = std::min(Timeout, DWORD(std::max<qint64>(0, I->deadline_.remainingTime())));
                    ++I;
                    continue;
                }
                Frame Reply{Kind::Response, I->request_, 0, 0, Encode(E.last_)};
                if (Cancelled || !Allowed)
                    Reply = Frame{Kind::Error, I->request_, 0, 0, Encode(policy::FileError(Cancelled ? ERROR_OPERATION_ABORTED : 0).Fields())};
                else if (E.sequence_ == I->sequence_ && !E.completed_)
                    Reply.body_ = Encode({{1, E.last_.value(1)}, {2, E.sequence_}});
                Ready.emplaceBack(I->finish_, std::move(Reply));
                I = waiting_.erase(I);
            }
            if (Completed) Prune();
            // The other PC may come back and go on sending. After that the folder is only a leftover.
            std::vector<std::shared_ptr<Stage>> Left;
            stages_.removeIf([&](auto I) {
                const auto& E = *I.value();
                if (!sessions_.value(E.owner_.peer_).isEmpty() || GetTickCount64() - E.alone_ < 600000) return false;
                Left.push_back(I.value());
                return true;
            });
            if (!stages_.isEmpty()) Timeout = std::min<DWORD>(Timeout, 60000);
            Guard.unlock();
            Left.clear();
            for (auto& [Finish, Reply] : Ready) Finish(std::move(Reply));
        }
    }

    bool Wait(const Principal& Who, const Request& R, quint64 Id, std::stop_token Stop, Options::Finish Finish)
    {
        auto Auth = find_(Who);
        if (!Auth || Who.generation_ != R.generation_ || !Auth->Allows(Who, policy::Right::Read)) return false;
        std::lock_guard Lock(mutex_);
        auto E = ids_.value(R.args_.value(1).toString());
        if (!E || !E->Owns(Who) || !observer_.joinable()) return false;
        auto Notify = [Event = event_] { SetEvent(Event->value_); };
        waiting_.append({Who, Id, E, Auth, R.args_.value(3).toInteger(-1),
            QDeadlineTimer(std::clamp(R.timeoutMs_ - 1000, 1, 20000)), Stop, std::move(Finish),
            std::make_shared<Wake>(Stop, Notify)});
        Notify();
        return true;
    }


    State(operations::JobScheduler& Scheduler, pair::Registry& Store, QString Directory, Lookup Find)
        : scheduler_(Scheduler), registry_(Store), find_(std::move(Find)), directory_(std::move(Directory))
    {
        if (directory_.isEmpty() || !QDir().mkpath(directory_)) return;
        QDir Folder(directory_);
        Stage::Sweep(Folder);
        for (auto Name : Folder.entryList({"*.hc-result"}, QDir::Files | QDir::NoSymLinks)) {
            QFile File(Folder.filePath(Name));
            if (!File.open(QIODevice::ReadOnly) || File.size() > MaxBody) continue;
            auto M = Decode(File.readAll());
            if (!M) continue;
            auto R = std::make_shared<Record>();
            R->peer_ = M->value(1).toByteArray();
            R->key_ = M->value(2).toByteArray();
            R->generation_ = M->value(3).toInteger();
            R->operation_ = M->value(4).toString();
            R->digest_ = M->value(5).toByteArray();
            R->last_ = M->value(6).toMap();
            R->completed_ = M->value(7).toInteger();
            R->sequence_ = R->last_.value(2).toInteger();
            R->acknowledged_ = M->value(8).toBool();
            R->file_ = File.fileName();
            auto Token = QString::fromLatin1(R->peer_.toHex()) + "-" + R->operation_;
            if (!ValidId(R->operation_) || Name != Token + ".hc-result") continue;
            if (R->acknowledged_ && R->completed_ && R->completed_ < QDateTime::currentSecsSinceEpoch() - 30 * 86400) {
                File.remove();
                continue;
            }
            if (!R->completed_) {
                // A crash may have happened after publication. Never rerun it.
                R->last_.remove(10);
                R->last_.insert(2, ++R->sequence_);
                R->last_.insert(3, int(JobState::Failed));
                R->last_.insert(14, "save.publication-unconfirmed");
            }
            operations_.insert(Token, R);
            ids_.insert(R->last_.value(1).toString(), R);
        }
        Prune();
        if (!*event_) return;
        auto Subscription = Scheduler.Events()->Subscribe({}, std::make_shared<Delivery>(),
            [Event = event_](const commands::EventEnvelope& E) {
                if (E.producer_ == "operation-scheduler" && E.correlationId_.starts_with("hc-peer-"))
                    SetEvent(Event->value_);
            });
        if (Subscription.HasValue()) notifications_ = std::move(Subscription.Value());
        observer_ = std::jthread([this](std::stop_token Stop) { Observe(Stop); });
    }

    void Connect(const Principal& Who, bool Open)
    {
        std::lock_guard Lock(mutex_);
        auto& Sessions = sessions_[Who.peer_];
        if (Open) { Sessions.insert(Who.session_); return; }
        Sessions.remove(Who.session_);
        if (!Sessions.isEmpty()) return;
        sessions_.remove(Who.peer_);
        for (auto& E : stages_) if (E->owner_.peer_ == Who.peer_) E->alone_ = GetTickCount64();
        SetEvent(event_->value_);
    }

    std::shared_ptr<Stage> Folder(const Principal& Who, const QString& Id) const
    {
        const auto E = stages_.value(Id);
        return E && E->owner_.peer_ == Who.peer_ && E->owner_.key_ == Who.key_ && E->owner_.generation_ == Who.generation_ ? E : nullptr;
    }

    // Opens or closes the folder that receives files for one archive. The caller
    // chooses the number, so repeating a request after a lost answer is harmless.
    std::optional<QCborMap> Prepare(const Principal& Who, const Request& R, const policy::Authority& Auth, remote::Error& Failure)
    {
        const auto Id = R.args_.value(3).toString();
        const auto Action = R.args_.value(2).toString();
        if (!ValidId(Id) || R.args_.size() != 3 || (Action != "open" && Action != "close") || !observer_.joinable()) return {};
        const auto Answer = QCborMap{{1, Stage::Leaf(Id)}};
        std::shared_ptr<Stage> Made;
        {
            std::lock_guard Lock(mutex_);
            const bool Used = stages_.contains(Id);
            Made = Folder(Who, Id);
            if (Used && !Made) return {};
            if (Action == "close") stages_.remove(Id);
            else if (!Made && stages_.size() >= 64) { Failure = {ErrorCategory::BudgetExceeded, "limit"}; return {}; }
        }
        if (Made || Action == "close") return Answer;
        const auto At = Path::Parse(R.args_.value(1).toMap());
        DWORD Code{};
        auto Archive = At ? Auth.Resolve(Who, *At, policy::Intent::Publish, &Code) : std::nullopt;
        if (!Archive || Archive->directory_) { Failure = policy::FileError(Code); return {}; }
        Made = std::make_shared<Stage>();
        Made->owner_ = Who;
        Made->folder_ = paths::relative(Archive->parent_, Stage::Leaf(Id), FILE_LIST_DIRECTORY | FILE_WRITE_ATTRIBUTES,
            true, true, nullptr, true, false, false, &Code);
        if (!Made->folder_) { Failure = policy::FileError(Code); return {}; }
        FILE_BASIC_INFO Hidden{};
        Hidden.FileAttributes = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN;
        SetFileInformationByHandle(Made->folder_.value_, FileBasicInfo, &Hidden, sizeof Hidden);
        wchar_t Name[32768];
        const auto Size = GetFinalPathNameByHandleW(Made->folder_.value_, Name, DWORD(std::size(Name)), FILE_NAME_NORMALIZED);
        if (Size && Size < std::size(Name)) Made->path_ = QString::fromWCharArray(Name, Size);
        Made->id_ = paths::identity(Made->folder_.value_, nullptr, true);
        Made->file_ = QDir(directory_).filePath(Id + ".hc-stage");
        QSaveFile File(Made->file_);
        const auto Bytes = Encode({{1, Made->path_}, {2, Made->id_}});
        if (Made->path_.isEmpty() || Made->id_.isEmpty() || !File.open(QIODevice::WriteOnly) || File.write(Bytes) != Bytes.size() || !File.commit()) {
            Failure = {ErrorCategory::Unavailable, "job.history"};
            return {};
        }
        std::lock_guard Lock(mutex_);
        stages_.insert(Id, Made);
        SetEvent(event_->value_);
        return Answer;
    }

    std::optional<QCborMap> Submit(const Principal& Who, const Request& R, std::shared_ptr<policy::Authority> Auth, remote::Error& Failure)
    {
        if (!ValidId(R.operationId_) || !observer_.joinable()) return {};
        auto Token = QString::fromLatin1(Who.peer_.toHex()) + "-" + R.operationId_;
        auto Body = R.args_.value(1).toByteArray();
        std::optional<JobSpec> Spec;
        if (R.args_.size() == 1) Spec = JobSpec::Parse(Body);
        else {
            std::lock_guard Guard(mutex_);
            auto Key = Who.session_ + R.operationId_.toLatin1();
            if (R.args_.size() == 2 && R.args_.contains(2)) {
                auto Number = R.args_.value(2).toInteger(-1);
                if (Number < 0 || Number >= 256 || (!batches_.contains(Key) && batches_.size() >= 8)) return {};
                auto& Batch = batches_[Key];
                if (!Batch) Batch = std::make_shared<Batches>();
                if (!Batch->Append(int(Number), Body)) { batches_.remove(Key); return {}; }
                return QCborMap{{1, Number}};
            }
            auto Batch = batches_.take(Key);
            auto Count = R.args_.value(3).toInteger();
            if (!Batch || Count < 1 || Count > 16384 || R.args_.size() != 3) return {};
            Spec = Batch->Finish(Body, int(Count), R.args_.value(4).toByteArray());
        }
        if (!Spec || R.operationId_ != Spec->operationId_) return {};
        auto Existing = [&](const std::shared_ptr<Record>& E) -> std::optional<QCborMap> {
            if (!E || !E->Owns(Who) || E->digest_ != Spec->digest_) return {};
            E->Refresh(scheduler_);
            return E->last_;
        };
        const auto Number = Spec->options_.value(17).toString();
        std::shared_ptr<Stage> Sent;
        {
            std::lock_guard Lock(mutex_);
            if (operations_.contains(Token)) return Existing(operations_.value(Token));
            if (!Number.isEmpty() && !(Sent = Folder(Who, Number))) {
                Failure = {ErrorCategory::NotFound, "peer.stage-missing"};
                return {};
            }
        }
        auto Identity = registry_.Active(Who.peer_);
        if (!Identity || Identity->peer_.user_ != Who.key_ || Identity->local_.generation_ != Who.generation_) return {};
        auto E = std::make_shared<Record>();
        auto Job = prepare(Who, Auth, *Spec, Identity->peer_.name_, E->output_, Failure, archives_, Sent);
        if (!Job) return {};
        auto Stop = Job->request_.operation_.stopToken_;
        std::lock_guard Lock(mutex_);
        if (operations_.contains(Token)) return Existing(operations_.value(Token));
        if (Stop.stop_requested()) return {};
        E->operation_ = Spec->operationId_;
        E->digest_ = Spec->digest_;
        E->peer_ = Who.peer_;
        E->key_ = Who.key_;
        E->generation_ = Who.generation_;
        E->file_ = QDir(directory_).filePath(Token + ".hc-result");
        if (Sent) E->stage_ = plain(Sent->path_);
        E->last_ = {{1, Spec->operationId_}, {2, 0}, {3, int(JobState::Queued)}};
        if (QFileInfo::exists(E->file_) || !E->Save()) return {};
        auto Handle = scheduler_.Submit(std::move(Job->request_), std::move(Job->task_));
        if (!Handle.HasValue()) {
            Failure = {Handle.Failure().category_, "job.unavailable"};
            QFile::remove(E->file_);
            return {};
        }
        E->handle_ = Handle.Value();
        stages_.remove(Number);
        SetEvent(event_->value_);
        auto Id = E->handle_->id_;
        E->last_.insert(1, QString::fromStdString(Id));
        operations_.insert(Token, E);
        ids_.insert(QString::fromStdString(Id), E);
        E->revoked_ = std::make_unique<std::stop_callback<std::function<void()>>>(Stop,
            [Scheduler = &scheduler_, Id] { Scheduler->Cancel(Id); });
        E->Refresh(scheduler_);
        if (!E->Save()) { scheduler_.Cancel(Id); Failure = {ErrorCategory::Unavailable, "job.history"}; return {}; }
        return E->last_;
    }

    std::optional<QCborMap> Run(const Principal& Who, const Request& R, remote::Error* Reason = nullptr)
    {
        auto Failure = policy::FileError(0);
        auto Auth = find_(Who);
        if (!Auth || R.generation_ != Who.generation_ || !Auth->Allows(Who, policy::Right::Read)) return {};
        if (R.op_ == "job.submit") {
            auto Result = Submit(Who, R, Auth, Failure);
            if (!Result && Reason) *Reason = Failure;
            return Result;
        }
        if (R.op_ == "job.stage") {
            auto Result = Prepare(Who, R, *Auth, Failure);
            if (!Result && Reason) *Reason = Failure;
            return Result;
        }
        if (R.op_ != "job.follow") return {};
        auto& M = R.args_;
        auto Job = M.value(1).toString(), Action = M.value(2).toString();
        std::lock_guard Lock(mutex_);
        auto E = ids_.value(Job);
        if (!E || !E->Owns(Who)) return {};
        auto Id = Job.toStdString();
        if (Action == "ack") {
            if (!E->completed_ || M.value(3).toInteger(-1) != E->sequence_) return {};
            E->acknowledged_ = true;
            if (!E->Save()) { E->acknowledged_ = false; return {}; }
            return QCborMap{{1, Job}, {2, E->sequence_}};
        }
        if (Action == "get") {
            E->Refresh(scheduler_);
            if (!M.contains(4) && M.contains(3) && M.value(3).toInteger(-1) == E->sequence_) return QCborMap{{1, Job}, {2, E->sequence_}};
            auto Offset = M.value(4).toInteger(0);
            if (Offset < 0 || Offset > INT_MAX) return {};
            auto Result = E->last_;
            if (Offset && (!E->completed_ || !E->handle_)) return {};
            if (Offset) {
                Result.insert(15, E->Page(Offset));
                QCborArray Page;
                for (auto I = Offset; I < E->output_->results_.size() && Page.size() < 128; ++I) Page.append(E->output_->results_[I]);
                Result.insert(16, Page);
            }
            return Result;
        }
        if (!E->handle_ || E->completed_) return {};
        if (Action == "password" || Action == "reply") {
            auto State = scheduler_.Snapshot(Id);
            if (!State.HasValue() || !State.Value().interaction_) return {};
            auto& Question = *State.Value().interaction_;
            if (Question.id_ != M.value(3).toString().toStdString()) return {};
            if (Action == "password") {
                auto Secret = M.value(4).toByteArray();
                auto Wipe = qScopeGuard([&] { Frame::Wipe(Secret); });
                if (Question.kind_ != InteractionKind::Password || M.size() != 4 || Secret.isEmpty()
                    || Secret.size() > MaxSecret || !Secret.isValidUtf8() || Secret.contains('\0')) return {};
                if (!scheduler_.Reply(Id, {Question.id_, InteractionChoice::Confirm, Secret.toStdString()}).HasValue()) return {};
                E->Refresh(scheduler_);
                return E->last_;
            }
            if (Question.kind_ == InteractionKind::Password && M.value(4) != int(InteractionChoice::Cancel)) return {};
            auto Choice = M.value(4).toInteger(-1);
            auto Value = M.value(5).toString();
            if (Choice < 0 || Choice > int(InteractionChoice::RenameExisting) || Choice == int(InteractionChoice::Elevate)
                || Choice == int(InteractionChoice::ElevateAll) || (Choice == int(InteractionChoice::Rename)
                ? !paths::component(Value) : !Value.isEmpty())) return {};
            if (!scheduler_.Reply(Id, {M.value(3).toString().toStdString(), InteractionChoice(Choice), Value.toStdString()}).HasValue())
                return {};
        } else if (Action == "pause" || Action == "resume") {
            if (!scheduler_.Pause(Id, Action == "pause").HasValue()) return {};
        } else if (Action != "cancel" || !scheduler_.Cancel(Id).HasValue()) return {};
        E->Refresh(scheduler_);
        return E->last_;
    }
};

QList<QPair<QByteArray, operations::JobSnapshot>> Jobs::Active() const
{
    QList<QPair<QByteArray, operations::JobSnapshot>> Result;
    std::lock_guard Guard(state_->mutex_);
    for (const auto& R : std::as_const(state_->ids_)) {
        if (!R->handle_ || R->completed_) continue;
        auto S = state_->scheduler_.Snapshot(R->handle_->id_);
        if (S.HasValue() && !operations::IsTerminal(S.Value().state_))
            Result.append({R->peer_, S.Value()});
    }
    return Result;
}

Jobs::Jobs(operations::JobScheduler& Scheduler, pair::Registry& Store, QString Directory, Lookup Find)
    : state_(std::make_shared<State>(Scheduler, Store, std::move(Directory), std::move(Find))) {}

std::optional<QCborMap> Jobs::Call(const Principal& Who, const Request& Operation)
{
    return state_->Run(Who, Operation);
}

void Jobs::Reconcile(const std::vector<operations::JobResult>& Recovered)
{
    std::lock_guard Guard(state_->mutex_);
    for (const auto& Job : Recovered) {
        const auto& Snapshot = Job.snapshot_;
        auto Correlation = QString::fromStdString(Snapshot.correlationId_);
        if (!Correlation.startsWith("hc-peer-") || !IsTerminal(Snapshot.state_)) continue;
        auto E = state_->operations_.value(Correlation.mid(8));
        if (!E || E->handle_ || Snapshot.id_.empty()) continue;
        auto Old = E->last_.value(1).toString();
        auto Id = QString::fromStdString(Snapshot.id_);
        if (Old != E->operation_ && Old != Id) continue;
        std::promise<JobResult> Result;
        E->handle_ = JobHandle{Snapshot.id_, Result.get_future().share()};
        Result.set_value(Job);
        state_->ids_.remove(Old);
        state_->ids_.insert(Id, E);
        if (!E->completed_) E->Refresh(state_->scheduler_);
    }
}

void Jobs::SetArchives(ArchiveFactory Factory) { state_->archives_ = std::move(Factory); }

void Jobs::Bind(Options& Config)
{
    Config.features_ << "job.submit" << "job.follow" << "job.stage";
    Config.connected_ = [S = state_, Previous = Config.connected_](const Principal& Who, const QString& Address, bool New) {
        S->Connect(Who, true);
        if (Previous) Previous(Who, Address, New);
    };
    Config.defer_ = [S = state_, Previous = Config.defer_](const Principal& Who, const Frame& F,
        std::stop_token Stop, Options::Publish Emit, Options::Finish Finish) {
        auto R = Request::Parse(F.Fields());
        if (R && R->op_ == "job.follow" && R->args_.value(2) == "wait")
            return S->Wait(Who, *R, F.request_, Stop, std::move(Finish));
        return Previous && Previous(Who, F, Stop, Emit, Finish);
    };
    Config.execute_ = [S = state_, Previous = Config.execute_](const Principal& Who, const QString& Channel,
        const Frame& F, std::stop_token Stop, const Options::Publish& Emit) {
        auto R = F.kind_ == Kind::Request ? Request::Parse(F.Fields()) : std::nullopt;
        if (R && (R->op_ == "job.submit" || R->op_ == "job.follow" || R->op_ == "job.stage")) {
            auto Reason = policy::FileError(0);
            if (auto Values = S->Run(Who, *R, &Reason)) return Frame{Kind::Response, F.request_, 0, 0, Encode(*Values)};
            return Frame{Kind::Error, F.request_, 0, 0, Encode(Reason.Fields())};
        } else if (Previous) return Previous(Who, Channel, F, Stop, Emit);
        return Frame{Kind::Error, F.request_, 0, 0, Encode(remote::Error{ErrorCategory::AccessDenied, "peer.scope"}.Fields())};
    };
    Config.closed_ = [S = state_, Previous = Config.closed_](const Principal& Who) {
        if (Previous) Previous(Who);
        S->Connect(Who, false);
        std::lock_guard Guard(S->mutex_);
        S->batches_.removeIf([&](auto I) { return I.key().startsWith(Who.session_); });
    };
}
}
