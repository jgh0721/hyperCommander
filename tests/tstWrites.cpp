#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/fileBatchOperations.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/nativeStorageRevision.hpp"
#include "commonLibs/operations/fileOperation.hpp"
#include <QtTest>
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/navigationError.hpp"
#include "UniqueLibs/fileOperationErrorText.hpp"
#include "UniqueLibs/nativeFileElevation.hpp"
#include "UniqueLibs/permissionService.hpp"
#include "UniqueLibs/fileSecurityRecovery.hpp"
#include <QTemporaryDir>
#include <QFile>
#include <QDirIterator>
#include <Windows.h>
#include <Aclapi.h>
#include <sddl.h>
#include <winioctl.h>
#include <ShlObj.h>
#include <wrl/client.h>
#include <QScopeGuard>
#include <atomic>
#include <thread>

using namespace hc::storage;
using namespace hc::operations;

namespace
{
    enum class WriteFault { Remove, Append, Metadata, Commit, AppendAndCleanup, Directory, ParentCreated, Corrupt, PreserveRename, AutomaticInspect };
    class FaultSession final : public IWriteSession
    {
    public:
        FaultSession(std::unique_ptr<IWriteSession> Session, WriteFault Fault) : session_(std::move(Session)), fault_(Fault) {}
        Result<Unit> Append(std::span<const std::byte> Bytes, OperationContext Context) override
        {
            if (fault_ == WriteFault::Append || fault_ == WriteFault::AppendAndCleanup)
            {
                const auto Partial = session_->Append(Bytes.first((std::max)(std::size_t{1}, Bytes.size() / 2)), Context);
                if (!Partial.HasValue()) return Partial.Failure();
                return Error{ErrorCategory::Unavailable, "injected-disk-full"};
            }
            if (fault_ == WriteFault::Corrupt && !Bytes.empty()) {
                std::vector<std::byte> Changed(Bytes.begin(), Bytes.end()); Changed.front() ^= std::byte{1};
                return session_->Append(Changed, Context);
            }
            return session_->Append(Bytes, Context);
        }
        Result<Unit> SetMetadata(FileMetadata Metadata, OperationContext Context) override
        {
            if (fault_ == WriteFault::Metadata) return Error{ErrorCategory::AccessDenied, "injected-metadata"};
            return session_->SetMetadata(std::move(Metadata), Context);
        }
        Result<Unit> ConfigureCopy(EntrySnapshot Source, CopyOptions Options, OperationContext Context) override { return session_->ConfigureCopy(std::move(Source), Options, Context); }
        Result<Unit> RecordSourceBytes(std::span<const std::byte> Bytes, OperationContext Context) override { return session_->RecordSourceBytes(Bytes, Context); }
        Result<CopyExtraProgress> AdvanceCopyExtras(std::uint64_t Remaining, OperationContext Context) override { return session_->AdvanceCopyExtras(Remaining, Context); }
        Result<bool> VerifyContent(OperationContext Context) override { return session_->VerifyContent(Context); }
        Result<WriteReceipt> Commit(OperationContext Context) override
        {
            if (fault_ == WriteFault::Commit) return Error{ErrorCategory::Unavailable, "injected-commit"};
            return session_->Commit(Context);
        }
        Result<Unit> Abort() override
        {
            const auto Cleaned = session_->Abort();
            if (!Cleaned.HasValue()) return Cleaned.Failure();
            if (fault_ == WriteFault::AppendAndCleanup) return Error{ErrorCategory::AccessDenied, "injected-cleanup"};
            return Unit{};
        }
    private:
        std::unique_ptr<IWriteSession> session_;
        WriteFault fault_;
    };
    struct ParallelProbe
    {
        std::atomic<int> active_{0}, peak_{0}, calls_{0}, commits_{0};
        std::atomic<bool> wrongCommitThread_{false}, hold_{false};
        std::thread::id owner_ = std::this_thread::get_id();
        bool fail_ = false;
        std::string failName_;
    };
    class ParallelSession final : public IWriteSession
    {
    public:
        ParallelSession(std::unique_ptr<IWriteSession> Inner, std::shared_ptr<ParallelProbe> Probe)
            : inner_(std::move(Inner)), probe_(std::move(Probe)) {}
        Result<Unit> Append(std::span<const std::byte> Bytes, OperationContext Context) override
        {
            ++probe_->calls_; const auto Active = ++probe_->active_; auto Peak = probe_->peak_.load();
            while (Active > Peak && !probe_->peak_.compare_exchange_weak(Peak, Active)) {}
            const auto Exit = qScopeGuard([&] { --probe_->active_; });
            do {
                if (const auto Error = Context.Check({})) return *Error;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            } while (probe_->hold_);
            if (probe_->fail_ || (!probe_->failName_.empty() && probe_->failName_ == name_)) return Error{ErrorCategory::Unavailable, "parallel-disk-full"};
            return inner_->Append(Bytes, Context);
        }
        Result<Unit> SetMetadata(FileMetadata Value, OperationContext Context) override { return inner_->SetMetadata(Value, Context); }
        Result<Unit> ConfigureCopy(EntrySnapshot Source, CopyOptions Options, OperationContext Context) override { name_ = Source.name_; return inner_->ConfigureCopy(std::move(Source), Options, Context); }
        Result<Unit> RecordSourceBytes(std::span<const std::byte> Bytes, OperationContext Context) override { return inner_->RecordSourceBytes(Bytes, Context); }
        Result<CopyExtraProgress> AdvanceCopyExtras(std::uint64_t Left, OperationContext Context) override { return inner_->AdvanceCopyExtras(Left, Context); }
        Result<bool> VerifyContent(OperationContext Context) override { return inner_->VerifyContent(Context); }
        Result<WriteReceipt> Commit(OperationContext Context) override
        {
            ++probe_->commits_; if (std::this_thread::get_id() != probe_->owner_) probe_->wrongCommitThread_ = true;
            return inner_->Commit(Context);
        }
        Result<Unit> Abort() override { return inner_->Abort(); }
    private:
        std::unique_ptr<IWriteSession> inner_;
        std::shared_ptr<ParallelProbe> probe_;
        std::string name_;
    };
    class ParallelWriter final : public IWritableStorage
    {
    public:
        ParallelWriter(std::shared_ptr<IWritableStorage> Inner, std::shared_ptr<ParallelProbe> Probe)
            : inner_(std::move(Inner)), probe_(std::move(Probe)) {}
        ProviderId Id() const override { return inner_->Id(); }
        std::shared_ptr<MutationScope> CreateMutationScope() const override { return inner_->CreateMutationScope(); }
        bool SupportsParallelCopies() const override { return true; }
        CopyCapabilities CopySupport() const override { return inner_->CopySupport(); }
        Result<SupportDecision> Supports(Mutation Kind, Locator At, OperationContext Context) override { return inner_->Supports(Kind, At, Context); }
        Result<std::optional<EntrySnapshot>> Inspect(Locator At, OperationContext Context) override { return inner_->Inspect(At, Context); }
        Result<std::unique_ptr<IWriteSession>> BeginWrite(Locator At, DestinationExpectation Expected, OperationContext Context) override { return BeginCopy(At, Expected, {}, Context); }
        Result<std::unique_ptr<IWriteSession>> BeginCopy(Locator At, DestinationExpectation Expected, CopyOptions Options, OperationContext Context) override
        {
            auto Made = inner_->BeginCopy(At, Expected, Options, Context); if (!Made.HasValue()) return Made.Failure();
            return std::unique_ptr<IWriteSession>(new ParallelSession(std::move(Made.Value()), probe_));
        }
        Result<Unit> MakeDirectory(Locator At, OperationContext Context) override { return inner_->MakeDirectory(At, Context); }
        Result<Unit> Remove(EntrySnapshot Entry, OperationContext Context) override { return inner_->Remove(Entry, Context); }
        Result<Unit> Rename(EntrySnapshot Entry, Locator To, OperationContext Context) override { return inner_->Rename(Entry, To, Context); }
    private:
        std::shared_ptr<IWritableStorage> inner_;
        std::shared_ptr<ParallelProbe> probe_;
    };
    class CopySelection final : public ISelectionManifest
    {
    public:
        std::vector<EntrySnapshot> entries_;
        std::shared_ptr<IStorageProvider> reader_;
        mutable std::size_t largestPage_ = 0;
        std::uint64_t Count() const override { return entries_.size(); }
        std::shared_ptr<IStorageProvider> Provider() const override { return reader_; }
        Result<EntryPage> Read(std::uint64_t Offset, std::size_t Count, const OperationContext&) const override
        {
            largestPage_ = std::max(largestPage_, Count); EntryPage Page;
            const auto End = std::min<std::uint64_t>(entries_.size(), Offset + Count);
            Page.entries_.assign(entries_.begin() + Offset, entries_.begin() + End); Page.end_ = End == entries_.size(); return Page;
        }
    };
    class ImmediateExecutor final : public hc::commands::IExecutor
    {
    public:
        bool Post(std::function<void()> Work) override { Work(); return true; }
    };
    class FailedRemoveWriter final : public IWritableStorage
    {
    public:
        explicit FailedRemoveWriter(std::shared_ptr<IWritableStorage> Writer, WriteFault Fault = WriteFault::Remove) : writer_(std::move(Writer)), fault_(Fault) {}
        ProviderId Id() const override { return writer_->Id(); }
        Result<SupportDecision> Supports(Mutation Operation, Locator At, OperationContext Context) override { return writer_->Supports(Operation, std::move(At), Context); }
        Result<std::optional<EntrySnapshot>> Inspect(Locator At, OperationContext Context) override {
            if (fault_ == WriteFault::AutomaticInspect && At.root_.find("(3)") != std::string::npos) return Error{ErrorCategory::AccessDenied, "injected-name-inspect"};
            return writer_->Inspect(std::move(At), Context);
        }
        Result<std::unique_ptr<IWriteSession>> BeginWrite(Locator At, DestinationExpectation Expected, OperationContext Context) override
        {
            auto Session = writer_->BeginWrite(std::move(At), std::move(Expected), Context);
            if (!Session.HasValue()) return Session.Failure();
            return std::unique_ptr<IWriteSession>(new FaultSession(std::move(Session.Value()), fault_));
        }
        CopyCapabilities CopySupport() const override { return writer_->CopySupport(); }
        Result<std::unique_ptr<IWriteSession>> BeginCopy(Locator At, DestinationExpectation Expected, CopyOptions Options, OperationContext Context) override
        {
            auto Session = writer_->BeginCopy(std::move(At), std::move(Expected), Options, Context);
            if (!Session.HasValue()) return Session.Failure();
            return std::unique_ptr<IWriteSession>(new FaultSession(std::move(Session.Value()), fault_));
        }
        Result<Unit> MakeDirectory(Locator At, OperationContext Context) override
        {
            if (fault_ == WriteFault::Directory && made_++ == 1) return Error{ErrorCategory::AccessDenied, "injected-parent-create"};
            if (fault_ == WriteFault::ParentCreated && made_++ == 0) {
                const auto Other = writer_->MakeDirectory(At, Context);
                if (!Other.HasValue()) return Other.Failure();
            }
            return writer_->MakeDirectory(std::move(At), Context);
        }
        void SetRemovalError(Error Error) { removalError_ = std::move(Error); }
        Result<Unit> Remove(EntrySnapshot, OperationContext) override { return removalError_; }
        Result<Unit> Rename(EntrySnapshot Entry, Locator To, OperationContext Context) override {
            if (fault_ == WriteFault::PreserveRename) return Error{ErrorCategory::AccessDenied, "injected-preserve-denied"};
            return writer_->Rename(std::move(Entry), std::move(To), Context);
        }
    private:
        std::shared_ptr<IWritableStorage> writer_;
        WriteFault fault_; int made_ = 0;
        Error removalError_{ErrorCategory::AccessDenied, "injected-source-delete"};
    };
    class DeniedContentWriter final : public IWritableStorage
    {
    public:
        DeniedContentWriter(std::shared_ptr<IWritableStorage> Writer, QString Name = {}) : writer_(std::move(Writer)), name_(std::move(Name)) {}
        ProviderId Id() const override { return writer_->Id(); }
        Result<SupportDecision> Supports(Mutation What, Locator At, OperationContext Context) override { return writer_->Supports(What, std::move(At), Context); }
        Result<std::optional<EntrySnapshot>> Inspect(Locator At, OperationContext Context) override { return writer_->Inspect(std::move(At), Context); }
        CopyCapabilities CopySupport() const override { return writer_->CopySupport(); }
        Result<std::unique_ptr<IWriteSession>> BeginWrite(Locator At, DestinationExpectation Expected, OperationContext Context) override
        { return writer_->BeginWrite(std::move(At), std::move(Expected), Context); }
        Result<std::unique_ptr<IWriteSession>> BeginCopy(Locator At, DestinationExpectation Expected, CopyOptions Options, OperationContext Context) override
        {
            if (name_.isEmpty() || QString::fromStdString(At.root_).endsWith(name_)) return Error{ErrorCategory::AccessDenied, "fixture-copy-denied"};
            return writer_->BeginCopy(std::move(At), std::move(Expected), Options, Context);
        }
        Result<Unit> MakeDirectory(Locator At, OperationContext Context) override { return writer_->MakeDirectory(std::move(At), Context); }
        Result<Unit> Remove(EntrySnapshot Entry, OperationContext Context) override { return writer_->Remove(std::move(Entry), Context); }
        Result<Unit> Rename(EntrySnapshot Entry, Locator To, OperationContext Context) override { return writer_->Rename(std::move(Entry),std::move(To),Context); }
    private:
        std::shared_ptr<IWritableStorage> writer_;
        QString name_;
    };
    struct ElevationFixtureState
    {
        std::atomic_bool hold_{false}, cancelled_{false}, decline_{false};
        std::mutex mutex_;
        std::vector<FileElevationRequest> requests_;
        std::function<bool()> paused_;
    };
    class FixtureElevationSession final : public IFileElevationSession
    {
    public:
        FixtureElevationSession(FileElevationRequest Request, std::shared_ptr<IStorageProvider> Reader,
            std::shared_ptr<IWritableStorage> Writer, std::shared_ptr<ElevationFixtureState> State)
            : request_(std::move(Request)), reader_(std::move(Reader)), writer_(std::move(Writer)), state_(std::move(State))
        {
            if (request_.action_ == FileElevationAction::Copy) {
                FileOperationRequest Child; Child.sources_ = {{*request_.source_,reader_,{}}};
                Child.destination_ = request_.destination_;
                const auto Path = QString::fromStdString(Child.destination_.root_);
                Child.destination_.root_ = QDir::toNativeSeparators(QFileInfo(Path).absolutePath()).toStdString();
                Child.destinationName_ = QFileInfo(Path).fileName().toStdString(); Child.destinationWriter_ = writer_;
                Child.conflict_ = ConflictPolicy::Replace; Child.approvedDestination_ = request_.expected_;
                auto Prepared = PrepareFileOperation(std::move(Child));
                if (Prepared.HasValue()) child_ = std::move(Prepared.Value().task_); else status_.error_ = Prepared.Failure();
            }
        }
        Result<FileElevationStatus> Poll() override
        {
            if (state_->decline_) { status_.error_ = Error{ErrorCategory::Cancelled,"elevation-uac-declined"}; status_.finished_ = true; return status_; }
            if (status_.finished_ || state_->hold_) return status_;
            if (status_.error_) { status_.finished_=true; return status_; }
            if (child_) {
                if (status_.readyToCommit_ && !gate_) return status_;
                JobStepContext Context; Context.jobId_ = request_.jobId_; Context.committing_ = gate_;
                auto Step = child_->Advance(Context);
                if (Step.progress_) status_.bytesDone_ = Step.progress_->bytesDone_;
                if (Step.next_ == JobState::Committing) status_.readyToCommit_ = true;
                if (IsTerminal(Step.next_)) {
                    status_.finished_ = true; status_.error_ = Step.error_; status_.cleanupErrors_ = child_->Finalize(Step.next_); child_.reset();
                    if (Step.item_) { status_.destinationCommitted_ = Step.item_->destinationCommitted_; status_.sourceRemoved_ = Step.item_->sourceRemoved_; }
                    auto Output = writer_->Inspect(request_.destination_, {}); if (Output.HasValue() && Output.Value()) status_.destination_ = *Output.Value();
                }
            } else if (!gate_) status_.readyToCommit_ = true;
            else {
                auto Valid = reader_->Stat(request_.source_->id_, {}).get();
                if (!Valid.HasValue()) status_.error_ = Valid.Failure();
                else if (request_.requiresPublishedDestination_ && (!request_.publishedDestination_ || !reader_->Stat(request_.publishedDestination_->id_, {}).get().HasValue()))
                    status_.error_ = Error{ErrorCategory::StaleRevision,"elevation-published-output-changed"};
                else {
                    auto Removed = writer_->Remove(*request_.source_,{});
                    if (!Removed.HasValue()) status_.error_ = Removed.Failure(); else status_.sourceRemoved_ = true;
                }
                status_.finished_ = true;
            }
            return status_;
        }
        Result<Unit> Commit() override { if (!status_.readyToCommit_) return Error{ErrorCategory::InvalidRequest,"fixture-not-ready"}; gate_=true; return Unit{}; }
        void Cancel() override { state_->cancelled_ = true; }
        std::vector<Error> Close() override { if(child_) { auto Errors=child_->Finalize(JobState::Cancelled); child_.reset(); return Errors; } return {}; }
    private:
        FileElevationRequest request_;
        std::shared_ptr<IStorageProvider> reader_;
        std::shared_ptr<IWritableStorage> writer_;
        std::shared_ptr<ElevationFixtureState> state_;
        std::unique_ptr<IJobTask> child_;
        FileElevationStatus status_;
        bool gate_ = false;
    };
    class FixtureElevationService final : public IFileElevationService
    {
    public:
        FixtureElevationService(std::shared_ptr<IStorageProvider> Reader, std::shared_ptr<IWritableStorage> Writer)
            : reader_(std::move(Reader)), writer_(std::move(Writer)), state_(std::make_shared<ElevationFixtureState>()) {}
        bool CanExecute(const FileElevationRequest& Request) const override
        { return !Request.jobId_.empty() && Request.source_ && Request.source_->locator_.kind_ == LocatorKind::Local
            && (Request.action_ == FileElevationAction::Copy || Request.action_ == FileElevationAction::Remove); }
        Result<std::unique_ptr<IFileElevationSession>> Begin(FileElevationRequest Request, OperationContext Context) override
        {
            { std::lock_guard Lock(state_->mutex_); state_->requests_.push_back(Request); state_->paused_=Context.pauseRequested_; }
            return std::unique_ptr<IFileElevationSession>(new FixtureElevationSession(std::move(Request),reader_,writer_,state_));
        }
        std::vector<FileElevationRequest> Requests() const { std::lock_guard Lock(state_->mutex_); return state_->requests_; }
        bool Paused() const { std::function<bool()> Query; {std::lock_guard Lock(state_->mutex_); Query=state_->paused_;} return Query && Query(); }
        std::shared_ptr<ElevationFixtureState> state_;
    private:
        std::shared_ptr<IStorageProvider> reader_;
        std::shared_ptr<IWritableStorage> writer_;
    };

}

class RemoteFixtureReader final:public IStorageProvider {
public:
    RemoteFixtureReader(std::shared_ptr<IStorageProvider> Inner,LocatorKind Kind):inner_(std::move(Inner)),kind_(Kind){}
    ProviderId Id()const override{return inner_->Id();}
    Task<SupportDecision> Supports(Operation R,OperationContext C)override{return inner_->Supports(R,C);}
    Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator L,OperationContext C)override{return inner_->Enumerate(L,C);}
    Task<EntrySnapshot> Stat(ResourceId I,OperationContext C)override {
        auto R=inner_->Stat(I,C).get();if(R.HasValue())R.Value().locator_.kind_=kind_;return Ready<EntrySnapshot>(std::move(R));
    }
    Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId I,OperationContext C)override{return inner_->OpenRead(I,C);}
private:std::shared_ptr<IStorageProvider> inner_;LocatorKind kind_;
};
static OperationContext ElevationContext() {
    OperationContext C;const auto Journal=QDir(hc::settings::Paths().directory_).filePath("write-"+QUuid::createUuid().toString(QUuid::Id128)+".json");
    C.writeCheckpoint_=[Journal](const WriteRecoveryRecord& R,std::optional<std::uint64_t> Row)->Result<std::uint64_t>{
        QJsonObject Record{{"phase",int(R.phase_)},{"transaction",QString::fromStdString(R.transaction_)},{"stage",QString::fromStdString(R.stage_.root_)},{"destination",QString::fromStdString(R.destination_.root_)},{"backup",QString::fromStdString(R.backup_.root_)}};
        const auto Bytes=QJsonDocument(Record).toJson();QSaveFile File(Journal);if(!File.open(QIODevice::WriteOnly)||File.write(Bytes)!=Bytes.size()||!File.commit())return Error{ErrorCategory::Unavailable,"fixture-checkpoint-save"};return Row.value_or(0);
    };return C;
}
static hc::permissions::FileElevationLauncher FixtureLauncher(std::function<void()> Before={},bool ExitEarly=false) {
    return [Before=std::move(Before),ExitEarly](const QString&,const QString& Arguments)->Result<HANDLE>{
        if(Before)Before();const auto Exe=QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
        const auto Mode = Arguments.startsWith("--elevated-list ") ? "--directory-fixture " : Arguments.startsWith("--permission-job ") ? "--permission-fixture " : "--elevation-fixture ";
        const auto Command='"'+Exe+"\" "+(ExitEarly?QString("--elevation-fixture-exit"):QString(Mode)+Arguments.section(' ',1));
        std::wstring Writable=Command.toStdWString();STARTUPINFOW Startup{};Startup.cb=sizeof(Startup);PROCESS_INFORMATION Process{};
        if(!CreateProcessW(reinterpret_cast<LPCWSTR>(Exe.utf16()),Writable.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&Startup,&Process))return Error{ErrorCategory::Unavailable,"fixture-launch:"+std::to_string(GetLastError())};
        CloseHandle(Process.hThread);return Process.hProcess;
    };
}
class WriteTests : public QObject
{
    Q_OBJECT
private:
    std::unique_ptr<QTemporaryDir> root_;
    std::shared_ptr<IStorageProvider> reader_;
    std::shared_ptr<IWritableStorage> writer_;
    LocatorKind kind_ = LocatorKind::Local;
    Locator at(const QString& Name) const { return {kind_, QDir::toNativeSeparators(root_->filePath(Name)).toStdString()}; }
    bool write(const QString& Name, const QByteArray& Bytes)
    {
        QFile File(root_->filePath(Name));
        return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size();
    }
    QByteArray read(const QString& Name)
    {
        QFile File(root_->filePath(Name));
        if (!File.open(QIODevice::ReadOnly)) return {};
        return File.readAll();
    }
    Result<Unit> append(IWriteSession& Session, const QByteArray& Bytes, OperationContext Context = {})
    { return Session.Append({reinterpret_cast<const std::byte*>(Bytes.constData()), static_cast<std::size_t>(Bytes.size())}, Context); }
    QStringList artifacts()
    { return QDir(root_->path()).entryList({".hc-*"}, QDir::Files | QDir::Hidden | QDir::System); }
    bool makeJunction(const QString& LinkName, const QString& TargetName)
    {
        // Mount point to a local folder; no symbolic-link privilege required.
        const auto Link = QDir::toNativeSeparators(root_->filePath(LinkName)).toStdWString();
        const auto Target = QDir::toNativeSeparators(root_->filePath(TargetName)).toStdWString();
        if (!CreateDirectoryW(Link.c_str(), nullptr)) return false;
        const auto Substitute = std::wstring(L"\\??\\") + Target;
        struct JunctionData { DWORD tag_; WORD size_, reserved_, substituteOffset_, substituteLength_, printOffset_, printLength_; wchar_t paths_[1]; };
        const auto PathBytes = (Substitute.size() + Target.size() + 2) * sizeof(wchar_t);
        std::vector<std::byte> Buffer(16 + PathBytes);
        auto* Data = reinterpret_cast<JunctionData*>(Buffer.data());
        Data->tag_ = IO_REPARSE_TAG_MOUNT_POINT; Data->size_ = static_cast<WORD>(8 + PathBytes);
        Data->substituteLength_ = static_cast<WORD>(Substitute.size() * sizeof(wchar_t));
        Data->printOffset_ = Data->substituteLength_ + sizeof(wchar_t); Data->printLength_ = static_cast<WORD>(Target.size() * sizeof(wchar_t));
        memcpy(Data->paths_, Substitute.c_str(), Data->substituteLength_ + sizeof(wchar_t));
        memcpy(reinterpret_cast<std::byte*>(Data->paths_) + Data->printOffset_, Target.c_str(), Data->printLength_ + sizeof(wchar_t));
        const auto Handle = CreateFileW(Link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (Handle == INVALID_HANDLE_VALUE) return false;
        DWORD Returned = 0;
        const bool Set = DeviceIoControl(Handle, FSCTL_SET_REPARSE_POINT, Buffer.data(), static_cast<DWORD>(Buffer.size()), nullptr, 0, &Returned, nullptr);
        CloseHandle(Handle); return Set;
    }
    // Drives a scheduled job, answering each question with Answer(question).
    JobResult runJob(JobScheduler& Scheduler, JobHandle& Job, const std::function<InteractionChoice(const InteractionRequest&)>& Answer)
    {
        QElapsedTimer Timer; Timer.start();
        while (Job.completion_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready && Timer.elapsed() < 30000) {
            const auto State = Scheduler.Snapshot(Job.id_);
            if (State.HasValue() && State.Value().interaction_) {
                const auto Query = *State.Value().interaction_;
                Scheduler.Reply(Job.id_, {Query.id_, Answer(Query), {}});
            }
            QTest::qWait(5);
        }
        return Job.completion_.get();
    }
private slots:
    void errorPresentation_data() {
        using namespace hc::ui;
        QTest::addColumn<QString>("Code"); QTest::addColumn<int>("Domain"); QTest::addColumn<int>("Kind");
        const auto Row = [](const char* Code, ErrorDomain Domain, ErrorKind Kind) {
            QTest::newRow(Code) << QString::fromLatin1(Code) << int(Domain) << int(Kind);
        };
        Row("win32:5", ErrorDomain::Win32, ErrorKind::AccessDenied);
        Row("win32:32", ErrorDomain::Win32, ErrorKind::InUse);
        Row("win32:112", ErrorDomain::Win32, ErrorKind::DiskFull);
        Row("win32:2", ErrorDomain::Win32, ErrorKind::NotFound);
        Row("win32:1223", ErrorDomain::Win32, ErrorKind::Cancelled);
        Row("elevation-launch:5", ErrorDomain::Win32, ErrorKind::AccessDenied);
        Row("directory-peer:5", ErrorDomain::Win32, ErrorKind::AccessDenied);
        Row("delete-failure:win32:5", ErrorDomain::Win32, ErrorKind::AccessDenied);
        Row("file-in-use:win32:32", ErrorDomain::Win32, ErrorKind::InUse);
        Row("automatic-name-failed:win32:5", ErrorDomain::Win32, ErrorKind::AccessDenied);
        Row("native-recycle-recycle-failed-2147942405", ErrorDomain::HResult, ErrorKind::AccessDenied);
        Row("hresult:0x80070005", ErrorDomain::HResult, ErrorKind::AccessDenied);
        Row("hresult:0x80004005", ErrorDomain::HResult, ErrorKind::Unknown);
        Row("job-journal-busy", ErrorDomain::Application, ErrorKind::InUse);
        Row("archive-create-output-inside-input", ErrorDomain::Application, ErrorKind::InvalidInput);
        Row("plugin-review-required", ErrorDomain::Application, ErrorKind::AccessDenied);
        Row("future-error:5", ErrorDomain::Application, ErrorKind::Unknown);
        Row("unegg-result:5", ErrorDomain::Application, ErrorKind::Unknown);
        Row("win32:4294967296", ErrorDomain::Application, ErrorKind::Unknown);
        Row("win32:5junk", ErrorDomain::Application, ErrorKind::Unknown);
        Row("win32:4294967295", ErrorDomain::Win32, ErrorKind::Unknown);
    }
    void errorPresentation() {
        QFETCH(QString, Code); QFETCH(int, Domain); QFETCH(int, Kind);
        const auto P = hc::ui::DescribeError(Code);
        QCOMPARE(P.code_, Code); QCOMPARE(int(P.domain_), Domain); QCOMPARE(int(P.kind_), Kind);
        QVERIFY(!P.description_.isEmpty()); QVERIFY(P.description_ != Code); QVERIFY(!P.KindText().isEmpty());
        QVERIFY(P.Details().contains(Code)); QVERIFY(P.Text().contains(P.description_));
        QCOMPARE(hc::ui::FileOperationErrorText(Code.toStdString()), P.Text());
    }
    void errorPresentationContext() {
        using namespace hc::ui;
        Error E{ErrorCategory::AccessDenied, "future-provider-error", {"fixture"}}; E.nativePath_ = "D:/owned/file.txt";
        auto P = DescribeError(E, "copy"); QCOMPARE(P.kind_, ErrorKind::AccessDenied);
        QCOMPARE(P.path_, QString::fromStdString(E.nativePath_)); QCOMPARE(P.provider_, QString("fixture"));
        QVERIFY(P.Details().contains("copy")); QCOMPARE(E.code_, std::string("future-provider-error"));
        P = DescribeWin32Error(5); QCOMPARE(P.nativeCode_.value(), quint32(5)); QCOMPARE(P.kind_, ErrorKind::AccessDenied);
        const auto H = DescribeHResult(0x80070005u); QCOMPARE(H.description_, P.description_); QCOMPARE(H.domain_, ErrorDomain::HResult);
        const auto RenameCode = QString("rename-failed: Windows 5 ")+QChar(0xb7)+" D:/owned/file.txt";
        P = DescribeError(RenameCode); QCOMPARE(P.kind_, ErrorKind::AccessDenied); QCOMPARE(P.path_, QString("D:/owned/file.txt"));
        const auto Uncertain = DescribeError(QString("elevation-outcome-unknown")); QVERIFY(!Uncertain.recovery_.isEmpty());
        QVERIFY(DescribeError(QString()).Text().isEmpty());
        const auto Notice = DescribeError(QString("recovery-artifact-preserved"));
        QCOMPARE(Notice.severity_, ErrorSeverity::Information); QCOMPARE(Notice.Text(), Notice.Summary());
        Error Native{ErrorCategory::AccessDenied, "win32:5"};
        const auto Navigation = DescribeNavigationError(Native, "D:/owned");
        QVERIFY(Navigation.details_.contains(DescribeError(Native).description_)); QVERIFY(!Navigation.recovery_.isEmpty());
        QCOMPARE(DescribeDocumentError("win32:5").kind_, ErrorKind::AccessDenied);
        QCOMPARE(DescribeDocumentError("external-changed").kind_, ErrorKind::Changed);
        QCOMPARE(DescribeDocumentError("byte-limit").kind_, ErrorKind::LimitExceeded);
        SetLastError(1234); DescribeWin32Error(5); QCOMPARE(GetLastError(), DWORD(1234));
    }

    void conflictResponses_data()
    {
        QTest::addColumn<int>("Mode");
        QTest::newRow("rename-incoming") << 0;
        QTest::newRow("preserve-existing") << 1;
        QTest::newRow("replace-all") << 2;
        QTest::newRow("skip-all") << 3;
        QTest::newRow("preserved-target-on-copy-failure") << 4;
        QTest::newRow("changed-target-is-not-renamed") << 5;
        QTest::newRow("racing-backup-is-not-replaced") << 6;
        QTest::newRow("cancel-reports-preserved-target") << 7;
        QTest::newRow("parallel-replace-all") << 8;
        QTest::newRow("parallel-skip-all") << 9;
        QTest::newRow("preserve-permission-failure-never-replaces") << 10;
        QTest::newRow("name-inspection-permission-failure-never-replaces") << 11;
        QTest::newRow("parallel-preserve-failure-never-elevates-copy") << 12;
        QTest::newRow("continued-copy-failure-reports-preserved-target") << 13;
    }
    void conflictResponses()
    {
        QFETCH(int, Mode);
        const auto Prefix = QString("interaction-%1").arg(Mode);
        QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/from")));
        QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/to")));
        const auto Source = Prefix + "/from/report.txt", Target = Prefix + "/to/report.txt";
        QVERIFY(write(Source, "incoming")); QVERIFY(write(Target, "original"));
        QVERIFY(write(Prefix + "/to/report (2).txt", "occupied"));
        FileOperationRequest Request; Request.destination_ = at(Prefix + "/to"); Request.destinationWriter_ = writer_;
        auto Entry = writer_->Inspect(at(Source), {}); QVERIFY(Entry.HasValue() && Entry.Value());
        Request.sources_.push_back({*Entry.Value(), reader_, writer_});
        const bool All = Mode == 2 || Mode == 3 || Mode == 8 || Mode == 9;
        if (All || Mode == 12) {
            QVERIFY(write(Prefix + "/from/second.txt", "incoming-second")); QVERIFY(write(Prefix + "/to/second.txt", "old-second"));
            auto Second = writer_->Inspect(at(Prefix + "/from/second.txt"), {}); QVERIFY(Second.HasValue() && Second.Value());
            Request.sources_.push_back({*Second.Value(), reader_, writer_});
        }
        if (Mode == 4 || Mode == 13) Request.destinationWriter_ = std::make_shared<FailedRemoveWriter>(writer_, WriteFault::Commit);
        if (Mode == 13) Request.continueSelectedFiles_ = true;
        if (Mode == 10 || Mode == 11 || Mode == 12) {
            Request.destinationWriter_ = std::make_shared<FailedRemoveWriter>(writer_, Mode == 11 ? WriteFault::AutomaticInspect : WriteFault::PreserveRename);
            Request.elevation_ = std::make_shared<FixtureElevationService>(reader_, writer_);
        }
        OperationContext Operation; Operation.fileCopyWorkers_ = 1;
        if (Mode == 8 || Mode == 9 || Mode == 12) {
            auto Probe = std::make_shared<ParallelProbe>(); Request.destinationWriter_ = std::make_shared<ParallelWriter>(Request.destinationWriter_, Probe);
            Operation.fileCopyWorkers_ = 4;
        }
        std::stop_source Stop; Operation.stopToken_ = Stop.get_token();
        auto Prepared = PrepareFileOperation(Request, Operation); QVERIFY(Prepared.HasValue());
        JobStepContext Context; Context.operation_ = Operation; Context.jobId_ = "conflict-fixture";
        JobState State = JobState::Running; int Questions = 0; bool Injected = false;
        std::optional<Error> Error; const auto Start = std::chrono::steady_clock::now();
        while (!IsTerminal(State) && std::chrono::steady_clock::now() - Start < std::chrono::seconds(10)) {
            auto Step = Prepared.Value().task_->Advance(Context); Context.answer_.reset(); State = Step.next_; Error = Step.error_;
            if (Step.interaction_) {
                ++Questions;
                QVERIFY(!Step.interaction_->source_.empty()); QVERIFY(!Step.interaction_->destination_.empty());
                const auto Choice = Mode == 0 || Mode == 11 ? InteractionChoice::RenameIncoming
                    : Mode == 2 || Mode == 8 ? InteractionChoice::ReplaceAll
                    : Mode == 3 || Mode == 9 ? InteractionChoice::SkipAll : InteractionChoice::RenameExisting;
                QVERIFY(std::ranges::find(Step.interaction_->choices_, Choice) != Step.interaction_->choices_.end());
                if (Mode == 5) QVERIFY(write(Target, "changed-after-question"));
                Context.answer_ = InteractionAnswer{"", Choice};
            }
            if (Mode == 6 && State == JobState::Committing && !Injected) { QVERIFY(write(Prefix + "/to/report (3).txt", "racing-file")); Injected = true; }
            if (Mode == 7 && !QFileInfo::exists(root_->filePath(Target)) && QFileInfo::exists(root_->filePath(Prefix + "/to/report (3).txt"))) Stop.request_stop();
            Context.committing_ = State == JobState::Committing;
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
        QVERIFY(IsTerminal(State));
        const auto Cleanup = Prepared.Value().task_->Finalize(State);
        QCOMPARE(Questions, 1); QCOMPARE(read(Source), QByteArray("incoming")); QCOMPARE(read(Prefix + "/to/report (2).txt"), QByteArray("occupied"));
        if (Mode == 0) { QCOMPARE(State, JobState::Completed); QCOMPARE(read(Target), QByteArray("original")); QCOMPARE(read(Prefix + "/to/report (3).txt"), QByteArray("incoming")); }
        else if (Mode == 1) { QCOMPARE(State, JobState::Completed); QCOMPARE(read(Target), QByteArray("incoming")); QCOMPARE(read(Prefix + "/to/report (3).txt"), QByteArray("original")); }
        else if (All) {
            QCOMPARE(State, JobState::Completed); const bool Skip = Mode == 3 || Mode == 9;
            QCOMPARE(read(Target), Skip ? QByteArray("original") : QByteArray("incoming"));
            QCOMPARE(read(Prefix + "/to/second.txt"), Skip ? QByteArray("old-second") : QByteArray("incoming-second"));
        }
        else if (Mode == 4 || Mode == 7 || Mode == 13) {
            if (Mode == 13) QCOMPARE(State, JobState::Completed); else QVERIFY(State != JobState::Completed);
            QVERIFY(!QFileInfo::exists(root_->filePath(Target)));
            QCOMPARE(read(Prefix + "/to/report (3).txt"), QByteArray("original"));
            QVERIFY(std::ranges::any_of(Cleanup, [](const auto& E) { return E.code_ == "conflict-destination-preserved" && E.nativePath_.find("(3)") != std::string::npos; }));
        }
        else if (Mode == 5) { QVERIFY(State != JobState::Completed); QCOMPARE(read(Target), QByteArray("changed-after-question")); QVERIFY(!QFileInfo::exists(root_->filePath(Prefix + "/to/report (3).txt"))); }
        else if (Mode == 6) { QVERIFY(State != JobState::Completed); QCOMPARE(read(Target), QByteArray("original")); QCOMPARE(read(Prefix + "/to/report (3).txt"), QByteArray("racing-file")); }
        else if (Mode == 10 || Mode == 11 || Mode == 12) { QVERIFY(State != JobState::Completed); QCOMPARE(read(Target), QByteArray("original")); QVERIFY(!QFileInfo::exists(root_->filePath(Prefix + "/to/report (3).txt"))); }
        QCOMPARE(QDir(root_->filePath(Prefix + "/to")).entryList({".hc-*"}, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(), 0);
    }
    void parallelCopy_data()
    {
        QTest::addColumn<int>("Mode");
        QTest::newRow("serial-commit-parallel-transfer") << 0;
        QTest::newRow("cancel-joins-workers") << 1;
        QTest::newRow("late-destination-preserved") << 2;
        QTest::newRow("overwrite-answers") << 3;
        QTest::newRow("failed-transfer-preserves-destinations") << 4;
        QTest::newRow("verified-copy") << 5;
        QTest::newRow("byte-budget-before-writes") << 6;
        QTest::newRow("pause-before-publish") << 7;
        QTest::newRow("eight-worker-cap") << 8;
        QTest::newRow("same-name-selected-roots") << 9;
        QTest::newRow("journal-keeps-serial-path") << 10;
        QTest::newRow("throttle-keeps-serial-path") << 11;
        QTest::newRow("alternate-streams-keep-serial-path") << 12;
        QTest::newRow("deadline-joins-workers") << 13;
    }
    void parallelCopy()
    {
        QFETCH(int, Mode);
        if (kind_ != LocatorKind::Local) QSKIP("Local parallel-copy contract");
        const QString From = QString("parallel-from-%1").arg(Mode), To = QString("parallel-to-%1").arg(Mode);
        QVERIFY(QDir().mkpath(root_->filePath(From))); QVERIFY(QDir().mkpath(root_->filePath(To)));
        auto Probe = std::make_shared<ParallelProbe>(); Probe->fail_ = Mode == 4;
        Probe->hold_ = Mode == 1 || Mode == 7 || Mode == 13;
        FileOperationRequest Request; Request.destination_ = at(To);
        Request.destinationWriter_ = std::make_shared<ParallelWriter>(writer_, Probe);
        Request.copyOptions_.verify_ = Mode == 5;
        if (Mode == 4) Request.conflict_ = ConflictPolicy::Replace;
        if (Mode == 11) Request.bytesPerSecondLimit_ = 64 * 1024 * 1024;
        Request.copyOptions_.streams_ = Mode == 12;
        for (int I = 0; I < 24; ++I) {
            const auto Name = Mode == 9 ? QString("same.bin") : QString::number(I).rightJustified(2, '0') + ".bin";
            const auto SourceFolder = Mode == 9 ? From + '/' + QString::number(I) : From;
            QVERIFY(QDir().mkpath(root_->filePath(SourceFolder)));
            QVERIFY(write(SourceFolder + '/' + Name, QByteArray(4096, char(I))));
            auto Entry = reader_->Resolve(at(SourceFolder + '/' + Name), {}).get(); QVERIFY(Entry.HasValue());
            Request.sources_.push_back({Entry.Value(), reader_, {}});
            if (Mode == 3 || Mode == 4) QVERIFY(write(To + '/' + Name, "original"));
        }
        if (Mode == 6) Request.maxBytes_ = 4096;
        OperationContext Context; Context.fileCopyWorkers_ = Mode == 8 ? 100 : 4;
        Context.flushFileContents_ = false;
        std::uint64_t Checkpoints = 0;
        if (Mode == 10) Context.writeCheckpoint_ = [&](const WriteRecoveryRecord&, std::optional<std::uint64_t>) -> Result<std::uint64_t> { return ++Checkpoints; };
        std::atomic<bool> Paused{false}; Context.pauseRequested_ = [&] { return Paused.load(); };
        std::stop_source Stop; Context.stopToken_ = Stop.get_token();
        if (Mode == 13) Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        auto Prepared = PrepareFileOperation(std::move(Request), Context); QVERIFY(Prepared.HasValue());
        auto Task = std::move(Prepared.Value().task_);
        JobStepContext StepContext; StepContext.operation_ = Context;
        JobState State = JobState::Preparing; int Outcomes = 0, Skipped = 0, Questions = 0;
        bool Injected = false; std::uint64_t Previous = 0; std::string FailureCode;
        const auto Start = std::chrono::steady_clock::now();
        while (!IsTerminal(State) && std::chrono::steady_clock::now() - Start < std::chrono::seconds(10)) {
            auto Step = Task->Advance(StepContext); StepContext.answer_.reset(); State = Step.next_;
            if (Step.error_) FailureCode = Step.error_->code_;
            if (Step.progress_) { QVERIFY(Step.progress_->bytesDone_ >= Previous); Previous = Step.progress_->bytesDone_; }
            if (Step.item_) { ++Outcomes; Skipped += Step.item_->status_ == ItemOutcome::Status::Skipped; }
            if (Mode == 1 && Probe->active_ > 0) { Stop.request_stop(); Injected = true; }
            if (Mode == 7 && Probe->active_ > 0 && !Injected) {
                Paused = true; Probe->hold_ = false; std::this_thread::sleep_for(std::chrono::milliseconds(15));
                QCOMPARE(Probe->commits_.load(), 0); Paused = false; Injected = true;
            }
            if (State == JobState::Committing && Mode == 2 && !Injected) { QVERIFY(write(To + "/00.bin", "late")); Injected = true; }
            if (State == JobState::WaitingForUser) {
                ++Questions; QVERIFY(Step.interaction_);
                StepContext.answer_ = InteractionAnswer{"", Questions == 1 ? InteractionChoice::Skip : InteractionChoice::Replace};
            }
            StepContext.committing_ = State == JobState::Committing;
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
        QVERIFY(IsTerminal(State)); const auto Errors = Task->Finalize(State); QVERIFY(Errors.empty()); Task.reset();
        QCOMPARE(Probe->active_.load(), 0); QVERIFY(!Probe->wrongCommitThread_);
        if (Mode == 0 || Mode == 3 || Mode == 5 || Mode == 7 || (Mode >= 8 && Mode <= 12)) {
            QCOMPARE(State, JobState::Completed); QCOMPARE(Outcomes, 24);
            if (Mode != 3 && Mode != 9 && Mode < 10) QVERIFY(Probe->peak_ > 1);
            if (Mode >= 10) QCOMPARE(Probe->peak_.load(), 1);
            QVERIFY(Probe->peak_ <= (Mode == 8 ? 8 : 4));
            for (int I = 0; I < 24 && Mode != 9; ++I) {
                const auto Name = QString::number(I).rightJustified(2, '0') + ".bin";
                QCOMPARE(read(To + '/' + Name), Mode == 3 && I == 0 ? QByteArray("original") : QByteArray(4096, char(I)));
            }
            if (Mode == 3) { QCOMPARE(Questions, 24); QCOMPARE(Skipped, 1); }
            if (Mode == 9) { QCOMPARE(Questions, 23); QCOMPARE(Skipped, 1); QCOMPARE(read(To + "/same.bin"), QByteArray(4096, char(23))); }
            if (Mode == 10) QVERIFY(Checkpoints > 0);
        } else {
            QCOMPARE(State, JobState::Failed); QCOMPARE(Probe->commits_.load(), Mode == 2 ? 1 : 0);
            if (Mode == 2) QCOMPARE(read(To + "/00.bin"), QByteArray("late"));
            if (Mode == 4) for (int I = 0; I < 24; ++I) QCOMPARE(read(To + '/' + QString::number(I).rightJustified(2, '0') + ".bin"), QByteArray("original"));
            if (Mode == 13) QCOMPARE(FailureCode, std::string("deadline-exceeded"));
        }
        QCOMPARE(QDir(root_->filePath(To)).entryList({".hc-*"}, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(), 0);
    }
    void parallelRenameAffectsPending()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local parallel overwrite decisions");
        QVERIFY(QDir().mkpath(root_->filePath("parallel-rename/from"))); QVERIFY(QDir().mkpath(root_->filePath("parallel-rename/to")));
        auto Probe = std::make_shared<ParallelProbe>();
        FileOperationRequest Request; Request.destination_ = at("parallel-rename/to"); Request.destinationWriter_ = std::make_shared<ParallelWriter>(writer_, Probe);
        for (const auto Name : {"a", "b", "c"}) {
            const auto File = QString("parallel-rename/from/%1.bin").arg(Name); QVERIFY(write(File, QByteArray(4096, Name[0])));
            auto Entry = reader_->Resolve(at(File), {}).get(); QVERIFY(Entry.HasValue()); Request.sources_.push_back({Entry.Value(), reader_, {}});
        }
        QVERIFY(write("parallel-rename/to/a.bin", "original"));
        OperationContext Context; Context.fileCopyWorkers_ = 3; Context.flushFileContents_ = false;
        auto Prepared = PrepareFileOperation(std::move(Request), Context); QVERIFY(Prepared.HasValue());
        auto Task = std::move(Prepared.Value().task_); JobStepContext StepContext; StepContext.operation_ = Context;
        JobState State = JobState::Preparing; int Questions = 0, Completed = 0, Skipped = 0; std::uint64_t Previous = 0;
        const auto Start = std::chrono::steady_clock::now();
        while (!IsTerminal(State) && std::chrono::steady_clock::now() - Start < std::chrono::seconds(10)) {
            auto Step = Task->Advance(StepContext); State = Step.next_; StepContext.answer_.reset();
            if (Step.progress_) { QVERIFY(Step.progress_->bytesDone_ >= Previous); Previous = Step.progress_->bytesDone_; }
            if (Step.item_) { Completed += Step.item_->status_ == ItemOutcome::Status::Completed; Skipped += Step.item_->status_ == ItemOutcome::Status::Skipped; }
            if (State == JobState::WaitingForUser) {
                ++Questions;
                if (Questions == 1) {
                    QTRY_VERIFY_WITH_TIMEOUT(Probe->calls_ >= 2, 5000);
                    StepContext.answer_ = InteractionAnswer{"", InteractionChoice::Rename, "b.bin"};
                } else StepContext.answer_ = InteractionAnswer{"", InteractionChoice::Skip};
            }
            StepContext.committing_ = State == JobState::Committing; std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
        const auto Errors = Task->Finalize(State); Task.reset();
        QCOMPARE(State, JobState::Completed); QCOMPARE(Questions, 2); QCOMPARE(Completed, 2); QCOMPARE(Skipped, 1); QVERIFY(Errors.empty());
        QCOMPARE(read("parallel-rename/to/a.bin"), QByteArray("original")); QCOMPARE(read("parallel-rename/to/b.bin"), QByteArray(4096, 'a'));
        QCOMPARE(read("parallel-rename/to/c.bin"), QByteArray(4096, 'c'));
        QCOMPARE(QDir(root_->filePath("parallel-rename/to")).entryList({".hc-*"}, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(), 0);
    }
    void parallelSelection_data()
    {
        QTest::addColumn<int>("Mode");
        QTest::newRow("manifest-pages") << 0;
        QTest::newRow("stale-selected-file") << 1;
        QTest::newRow("failed-file-keeps-next-selections") << 2;
    }
    void parallelSelection()
    {
        QFETCH(int, Mode);
        if (kind_ != LocatorKind::Local) QSKIP("Local selected files");
        const auto Prefix = QString("selection-copy-%1").arg(Mode);
        QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/from"))); QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/to")));
        auto Selection = std::make_shared<CopySelection>(); Selection->reader_ = reader_;
        for (int I = 0; I < 72; ++I) {
            const auto Name = Prefix + "/from/" + QString::number(I) + ".bin";
            QVERIFY(write(Name, QByteArray(4096, char(I)))); auto Entry = reader_->Resolve(at(Name), {}).get(); QVERIFY(Entry.HasValue());
            Selection->entries_.push_back(Entry.Value());
        }
        if (Mode == 1) QVERIFY(write(Prefix + "/from/7.bin", "changed"));
        if (Mode == 2) QVERIFY(write(Prefix + "/to/7.bin", "original"));
        auto Probe = std::make_shared<ParallelProbe>(); if (Mode == 2) Probe->failName_ = "7.bin";
        FileOperationRequest Request; Request.selection_ = Selection; Request.selectionRoot_ = at(Prefix + "/from");
        Request.destination_ = at(Prefix + "/to"); Request.destinationWriter_ = std::make_shared<ParallelWriter>(writer_, Probe); Request.conflict_ = ConflictPolicy::Replace;
        OperationContext Context; Context.fileCopyWorkers_ = 4; Context.flushFileContents_ = false;
        auto Prepared = PrepareFileOperation(std::move(Request), Context); QVERIFY(Prepared.HasValue());
        auto Task = std::move(Prepared.Value().task_); JobStepContext StepContext; StepContext.operation_ = Context;
        JobState State = JobState::Preparing; int Completed = 0, Failed = 0; std::uint64_t Previous = 0;
        const auto Start = std::chrono::steady_clock::now();
        while (!IsTerminal(State) && std::chrono::steady_clock::now() - Start < std::chrono::seconds(10)) {
            auto Step = Task->Advance(StepContext); State = Step.next_;
            if (Step.item_) { Completed += Step.item_->status_ == ItemOutcome::Status::Completed; Failed += Step.item_->status_ == ItemOutcome::Status::Failed; }
            if (Step.progress_) { QVERIFY(Step.progress_->bytesDone_ >= Previous); Previous = Step.progress_->bytesDone_; }
            StepContext.committing_ = State == JobState::Committing; std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
        QCOMPARE(State, JobState::Completed); QVERIFY(Task->Finalize(State).empty()); Task.reset();
        QCOMPARE(Completed, Mode == 0 ? 72 : 71); QCOMPARE(Failed, Mode == 0 ? 0 : 1);
        QCOMPARE(Selection->largestPage_, std::size_t(256)); QVERIFY(Probe->peak_ > 1); QVERIFY(!Probe->wrongCommitThread_);
        for (int I = 0; I < 72; ++I) {
            const auto Name = Prefix + "/to/" + QString::number(I) + ".bin";
            if (I == 7 && Mode == 1) QVERIFY(!QFileInfo::exists(root_->filePath(Name)));
            else QCOMPARE(read(Name), I == 7 && Mode == 2 ? QByteArray("original") : QByteArray(4096, char(I)));
        }
        QCOMPARE(QDir(root_->filePath(Prefix + "/to")).entryList({".hc-*"}, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(), 0);
    }
    void listedTransferTotals_data()
    {
        QTest::addColumn<bool>("Move"); QTest::addColumn<bool>("Manifest");
        QTest::addColumn<int>("Files"); QTest::addColumn<QString>("Pattern"); QTest::addColumn<bool>("Streams");
        QTest::newRow("copy-file") << false << false << 1 << "*" << false;
        QTest::newRow("move-files") << true << false << 2 << "*" << false;
        QTest::newRow("copy-selection-pages") << false << true << 257 << "*" << false;
        QTest::newRow("move-selection") << true << true << 2 << "*" << false;
        QTest::newRow("filtered-selection") << false << true << 2 << "0.bin" << false;
        QTest::newRow("empty-selection-total") << false << true << 2 << "*.txt" << false;
        QTest::newRow("move-selection-streams") << true << true << 2 << "*" << true;
    }
    void copyEndpointCapabilities_data()
    {
        QTest::addColumn<bool>("SourceExtras"); QTest::addColumn<bool>("DestinationExtras");
        QTest::newRow("unsupported-source") << false << true;
        QTest::newRow("unsupported-destination") << true << false;
        QTest::newRow("supported-endpoints") << true << true;
    }
    void copyEndpointCapabilities()
    {
        QFETCH(bool, SourceExtras); QFETCH(bool, DestinationExtras);
        if (kind_ != LocatorKind::Local) QSKIP("Local ADS capability fixture required");
        class Reader final : public IStorageProvider {
        public:
            Reader(std::shared_ptr<IStorageProvider> Inner, bool Extras) : inner_(std::move(Inner)), extras_(Extras) {}
            ProviderId Id() const override { return inner_->Id(); }
            Task<SupportDecision> Supports(Operation R, OperationContext C) override { return inner_->Supports(R, C); }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator L, OperationContext C) override { return inner_->Enumerate(L, C); }
            Task<EntrySnapshot> Stat(ResourceId R, OperationContext C) override { return inner_->Stat(R, C); }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId R, OperationContext C) override { return inner_->OpenRead(R, C); }
            Task<CopyExtras> CopyExtrasAt(Locator, OperationContext) override { return Ready<CopyExtras>(CopyExtras{extras_, extras_}); }
        private:
            std::shared_ptr<IStorageProvider> inner_; bool extras_;
        };
        class Writer final : public IWritableStorage {
        public:
            Writer(std::shared_ptr<IWritableStorage> Inner, bool Extras) : inner_(std::move(Inner)), extras_(Extras) {}
            ProviderId Id() const override { return inner_->Id(); }
            CopyCapabilities CopySupport() const override { return {true, true, true, true}; }
            Result<CopyCapabilities> CopySupportAt(Locator, OperationContext) override { return CopyCapabilities{true, true, extras_, extras_}; }
            Result<SupportDecision> Supports(Mutation M, Locator L, OperationContext C) override { return inner_->Supports(M, L, C); }
            Result<std::optional<EntrySnapshot>> Inspect(Locator L, OperationContext C) override { return inner_->Inspect(L, C); }
            Result<std::unique_ptr<IWriteSession>> BeginWrite(Locator L, DestinationExpectation E, OperationContext C) override { return inner_->BeginWrite(L, E, C); }
            Result<std::unique_ptr<IWriteSession>> BeginCopy(Locator L, DestinationExpectation E, CopyOptions O, OperationContext C) override {
                used_ = O; return inner_->BeginCopy(L, E, O, C);
            }
            Result<Unit> MakeDirectory(Locator L, OperationContext C) override { return inner_->MakeDirectory(L, C); }
            Result<Unit> Remove(EntrySnapshot E, OperationContext C) override { return inner_->Remove(E, C); }
            Result<Unit> Rename(EntrySnapshot E, Locator L, OperationContext C) override { return inner_->Rename(E, L, C); }
            CopyOptions used_;
        private:
            std::shared_ptr<IWritableStorage> inner_; bool extras_;
        };
        const auto Base = QString("capabilities-%1").arg(QTest::currentDataTag());
        QVERIFY(QDir().mkpath(root_->filePath(Base + "/to"))); QVERIFY(write(Base + "/file", "main")); QVERIFY(write(Base + "/file:notes", "extra"));
        auto Source = reader_->Resolve(at(Base + "/file"), {}).get(); QVERIFY(Source.HasValue());
        auto Output = std::make_shared<Writer>(writer_, DestinationExtras);
        FileOperationRequest Request; Request.sources_ = {{Source.Value(), std::make_shared<Reader>(reader_, SourceExtras), {}}};
        Request.destination_ = at(Base + "/to"); Request.destinationWriter_ = Output; Request.copyOptions_ = {true, true, true, true};
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1); auto Started = SubmitFileOperation(Scheduler, std::move(Request)); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get(); QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "copy failed");
        QCOMPARE(Output->used_.acl_, SourceExtras && DestinationExtras); QCOMPARE(Output->used_.streams_, SourceExtras && DestinationExtras); QVERIFY(Output->used_.verify_);
        QCOMPARE(read(Base + "/to/file"), QByteArray("main")); QCOMPARE(QFileInfo::exists(root_->filePath(Base + "/to/file:notes")), SourceExtras && DestinationExtras);
        QCOMPARE(read(Base + "/file:notes"), QByteArray("extra")); QVERIFY(Result.cleanupErrors_.empty());
    }
    void manyRelativeFolders_data()
    {
        QTest::addColumn<bool>("Move");
        QTest::newRow("copy") << false;
        QTest::newRow("move") << true;
    }
    void manyRelativeFolders()
    {
        // 폴더마다 준비 작업을 한 겹씩 씌우면 작업 스레드의 스택(1 MB)을 넘긴다.
        if (kind_ != LocatorKind::Local) QSKIP("Local directory fixture.");
        QFETCH(bool, Move);
        constexpr int Folders = 600;
        const auto Base = QString("many-folders-%1").arg(QTest::currentDataTag());
        QVERIFY(QDir().mkpath(root_->filePath(Base + "/to/part7")));
        FileOperationRequest Request;
        Request.operation_ = Move ? hc::operations::FileOperation::Move : hc::operations::FileOperation::Copy;
        for (int I = 0; I < Folders; ++I) {
            const auto Folder = QString("part%1/inner").arg(I);
            QVERIFY(QDir().mkpath(root_->filePath(Base + "/from/" + Folder)));
            QVERIFY(write(Base + "/from/" + Folder + "/file.txt", QByteArray::number(I)));
            auto Entry = reader_->Resolve(at(Base + "/from/" + Folder + "/file.txt"), {}).get();
            QVERIFY(Entry.HasValue());
            OperationSource Source{Entry.Value(), reader_, Move ? writer_ : std::shared_ptr<IWritableStorage>{}};
            Source.relativeParent_ = QString(Folder).replace('/', '\\').toStdString();
            Request.sources_.push_back(std::move(Source));
        }
        Request.destination_ = at(Base + "/to");
        Request.destinationWriter_ = writer_;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        auto Started = SubmitFileOperation(Scheduler, std::move(Request));
        QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(60)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get();
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "transfer failed");
        for (int I = 0; I < Folders; ++I) {
            const auto Name = QString("part%1/inner/file.txt").arg(I);
            QCOMPARE(read(Base + "/to/" + Name), QByteArray::number(I));
            QCOMPARE(QFileInfo::exists(root_->filePath(Base + "/from/" + Name)), !Move);
        }
    }
    void listedTransferTotals()
    {
        QFETCH(bool, Move); QFETCH(bool, Manifest); QFETCH(int, Files); QFETCH(QString, Pattern); QFETCH(bool, Streams);
        if (Streams && kind_ != LocatorKind::Local) QSKIP("Local alternate stream fixture required");
        const auto Base = QString("listed-%1").arg(QTest::currentDataTag());
        QVERIFY(QDir().mkpath(root_->filePath(Base + "/from"))); QVERIFY(QDir().mkpath(root_->filePath(Base + "/to")));
        auto Selection = std::make_shared<CopySelection>(); Selection->reader_ = reader_;
        const QByteArray Payload(4097, 'P');
        for (int I = 0; I < Files; ++I) {
            const auto Name = Base + "/from/" + QString::number(I) + ".bin";
            QVERIFY(write(Name, Payload)); if (Streams) QVERIFY(write(Name + ":notes", "stream"));
            auto Entry = reader_->Resolve(at(Name), {}).get(); QVERIFY(Entry.HasValue()); Selection->entries_.push_back(Entry.Value());
        }
        FileOperationRequest Request; Request.operation_ = Move ? hc::operations::FileOperation::Move : hc::operations::FileOperation::Copy;
        Request.destination_ = at(Base + "/to"); Request.destinationWriter_ = writer_;
        Request.calculateSizeBefore_ = false; Request.includePattern_ = Pattern.toStdString(); Request.copyOptions_.streams_ = Streams; Request.copyOptions_.verify_ = true;
        if (Manifest) { Request.selection_ = Selection; Request.selectionRoot_ = at(Base + "/from"); Request.selectionWriter_ = writer_; }
        else for (const auto& Entry : Selection->entries_) Request.sources_.push_back({Entry, reader_, writer_});
        const uint64_t ExpectedFiles = Pattern == "*" ? Files : Pattern == "0.bin" ? 1 : 0;
        const uint64_t MainBytes = ExpectedFiles * Payload.size(), ExpectedBytes = MainBytes + (Streams ? ExpectedFiles * 6 : 0);
        auto Prepared = PrepareFileOperation(std::move(Request)); QVERIFY(Prepared.HasValue());
        auto Task = std::move(Prepared.Value().task_); JobStepContext Context; Context.operation_.maxReadBytes_ = 1024;
        JobState State = JobState::Preparing; JobProgress Last; bool Known = false, Partial = false; uint64_t Previous = 0;
        const auto Start = std::chrono::steady_clock::now();
        while (!IsTerminal(State) && std::chrono::steady_clock::now() - Start < std::chrono::seconds(kind_ == LocatorKind::Smb ? 120 : 30)) {
            auto Step = Task->Advance(Context); State = Step.next_; Context.committing_ = State == JobState::Committing;
            QVERIFY2(!Step.error_, Step.error_ ? Step.error_->code_.c_str() : "");
            if (!Step.progress_) continue;
            Last = *Step.progress_; QVERIFY(Last.bytesDone_ >= Previous); Previous = Last.bytesDone_;
            if (!Known && Last.bytesTotal_) { QCOMPARE(Last.bytesDone_, 0ull); Known = true; }
            if (Known) { QVERIFY(Last.bytesTotal_); QVERIFY(*Last.bytesTotal_ >= MainBytes); QVERIFY(*Last.bytesTotal_ <= ExpectedBytes); QCOMPARE(Last.plannedItems_.value_or(0), uint64_t(Files)); }
            if (Last.bytesDone_ > 0 && Last.bytesDone_ < MainBytes) { Partial = true; QVERIFY(Known); }
        }
        QCOMPARE(State, JobState::Completed); QVERIFY(Task->Finalize(State).empty()); Task.reset();
        QVERIFY(Known); QCOMPARE(Last.bytesDone_, ExpectedBytes); QCOMPARE(Last.bytesTotal_.value_or(UINT64_MAX), ExpectedBytes);
        if (ExpectedFiles) QVERIFY(Partial);
        for (int I = 0; I < Files; ++I) {
            const auto Name = QString::number(I) + ".bin";
            const bool Included = Pattern == "*" || (Pattern == "0.bin" && I == 0);
            if (Included) { QCOMPARE(read(Base + "/to/" + Name), Payload); if (Streams) QCOMPARE(read(Base + "/to/" + Name + ":notes"), QByteArray("stream")); }
            else QVERIFY(!QFileInfo::exists(root_->filePath(Base + "/to/" + Name)));
            QCOMPARE(QFileInfo::exists(root_->filePath(Base + "/from/" + Name)), !Move || !Included);
        }
    }
    void nativeEndpointCopyOptions()
    {
        QVERIFY(QDir().mkpath(root_->filePath("native-options/to")));
        QVERIFY(write("native-options/file", "main"));
        auto Input = reader_->CopyExtrasAt(at("native-options/file"), {}).get(); QVERIFY(Input.HasValue());
        auto Output = writer_->CopySupportAt(at("native-options/to/file"), {}); QVERIFY(Output.HasValue());
        if (Input.Value().streams_) QVERIFY(write("native-options/file:notes", "extra"));
        auto Source = reader_->Resolve(at("native-options/file"), {}).get(); QVERIFY(Source.HasValue());
        FileOperationRequest Request; Request.sources_ = {{Source.Value(), reader_, {}}};
        Request.destination_ = at("native-options/to"); Request.destinationWriter_ = writer_; Request.copyOptions_ = {true, true, true, true};
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1); auto Started = SubmitFileOperation(Scheduler, std::move(Request)); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get(); QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "copy failed");
        QCOMPARE(read("native-options/to/file"), QByteArray("main"));
        if (Input.Value().streams_ && Output.Value().streams_) QCOMPARE(read("native-options/to/file:notes"), QByteArray("extra"));
        QVERIFY(Result.cleanupErrors_.empty());
    }
    void parallelGlobalBudget()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local worker budget");
        QVERIFY(QDir().mkpath(root_->filePath("global-copy-from")));
        std::vector<OperationSource> Sources;
        for (int I = 0; I < 8; ++I) {
            const auto Name = "global-copy-from/" + QString::number(I) + ".bin";
            QVERIFY(write(Name, QByteArray(4096, char(I))));
            auto Entry = reader_->Resolve(at(Name), {}).get(); QVERIFY(Entry.HasValue()); Sources.push_back({Entry.Value(), reader_, {}});
        }
        auto Probe = std::make_shared<ParallelProbe>(); Probe->hold_ = true;
        OperationContext Context; Context.fileCopyWorkers_ = 8; Context.flushFileContents_ = false;
        std::stop_source Stop; Context.stopToken_ = Stop.get_token();
        std::vector<std::unique_ptr<IJobTask>> Tasks;
        for (int I = 0; I < 5; ++I) {
            const auto Folder = "global-copy-to/" + QString::number(I); QVERIFY(QDir().mkpath(root_->filePath(Folder)));
            FileOperationRequest Request; Request.sources_ = Sources; Request.destination_ = at(Folder);
            Request.destinationWriter_ = std::make_shared<ParallelWriter>(writer_, Probe);
            auto Prepared = PrepareFileOperation(std::move(Request), Context); QVERIFY(Prepared.HasValue()); Tasks.push_back(std::move(Prepared.Value().task_));
        }
        JobStepContext StepContext; StepContext.operation_ = Context;
        const auto Start = std::chrono::steady_clock::now();
        while (Probe->active_ < 32 && std::chrono::steady_clock::now() - Start < std::chrono::seconds(5)) {
            for (int I = 0; I < 4; ++I) {
                const auto Step = Tasks[I]->Advance(StepContext); QVERIFY(!IsTerminal(Step.next_));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto Active = Probe->active_.load();
        // Eight planning steps, then planning completion and a denied slot.
        for (int I = 0; I < 10; ++I) Tasks[4]->Advance(StepContext);
        const auto Peak = Probe->peak_.load(); const auto Committed = Probe->commits_.load();
        Stop.request_stop();
        std::vector<Error> Errors;
        for (auto& Task : Tasks) { auto Found = Task->Finalize(JobState::Cancelled); Errors.insert(Errors.end(), Found.begin(), Found.end()); }
        Tasks.clear();
        QCOMPARE(Active, 32); QCOMPARE(Peak, 32); QCOMPARE(Committed, 0); QCOMPARE(Probe->active_.load(), 0); QVERIFY(Errors.empty());
        for (int I = 0; I < 5; ++I) QCOMPARE(QDir(root_->filePath("global-copy-to/" + QString::number(I))).entryList(QDir::Files | QDir::Hidden).size(), 0);
    }
    void parallelSchedulerControls_data()
    {
        QTest::addColumn<bool>("DistinctOutputs");
        QTest::addColumn<bool>("Ui");
        QTest::newRow("retain-output-paths") << false << false;
        QTest::newRow("two-admitted-jobs") << true << false;
        QTest::newRow("ui-retain-output-paths") << false << true;
        QTest::newRow("ui-two-admitted-jobs") << true << true;
    }
    void parallelSchedulerControls()
    {
        QFETCH(bool, DistinctOutputs); QFETCH(bool, Ui);
        if (kind_ != LocatorKind::Local) QSKIP("Local scheduler controls");
        const auto Prefix = QString(DistinctOutputs ? "parallel-shared-%1" : "parallel-lane-%1").arg(Ui);
        QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/from")));
        QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/first"))); QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/second")));
        FileOperationRequest Request;
        for (int I = 0; I < 24; ++I) {
            const auto Name = Prefix + "/from/" + QString::number(I) + ".bin"; QVERIFY(write(Name, QByteArray(4096, char(I))));
            auto Entry = reader_->Resolve(at(Name), {}).get(); QVERIFY(Entry.HasValue()); Request.sources_.push_back({Entry.Value(), reader_, {}});
        }
        auto FirstProbe = std::make_shared<ParallelProbe>(); FirstProbe->hold_ = true;
        auto SecondProbe = std::make_shared<ParallelProbe>();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
        // Source claims are shared for copies. Hold the same output names to
        // exercise exclusion, and different output names to exercise concurrency.
        OperationContext Context; Context.fileCopyWorkers_ = 4; Context.flushFileContents_ = false;
        Context.providerInteractions_ = Ui;
        Request.destination_ = at(Prefix + (DistinctOutputs ? "/first" : "/second")); Request.destinationWriter_ = std::make_shared<ParallelWriter>(writer_, FirstProbe);
        auto First = SubmitFileOperation(Scheduler, Request, Context); QVERIFY(First.HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(FirstProbe->active_ == 4, 5000);
        Request.destination_ = at(Prefix + "/second"); Request.destinationWriter_ = std::make_shared<ParallelWriter>(writer_, SecondProbe);
        auto Second = SubmitFileOperation(Scheduler, Request, Context); QVERIFY(Second.HasValue());
        QVERIFY(Scheduler.Pause(First.Value().id_, true).HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(Scheduler.Snapshot(First.Value().id_).Value().state_ == JobState::Paused, 5000);
        FirstProbe->hold_ = false;
        QTest::qWait(20); QCOMPARE(FirstProbe->commits_.load(), 0);
        if (DistinctOutputs) QCOMPARE(Second.Value().completion_.wait_for(std::chrono::seconds(5)), std::future_status::ready);
        else { QCOMPARE(Second.Value().completion_.wait_for(std::chrono::milliseconds(20)), std::future_status::timeout); QCOMPARE(SecondProbe->calls_.load(), 0); }
        QVERIFY(Scheduler.Cancel(First.Value().id_).HasValue());
        QCOMPARE(First.Value().completion_.wait_for(std::chrono::seconds(5)), std::future_status::ready);
        const auto Cancelled = First.Value().completion_.get(); QCOMPARE(Cancelled.snapshot_.state_, JobState::Cancelled); QVERIFY(Cancelled.cleanupErrors_.empty());
        QCOMPARE(FirstProbe->active_.load(), 0); QCOMPARE(FirstProbe->commits_.load(), 0);
        QCOMPARE(Second.Value().completion_.wait_for(std::chrono::seconds(5)), std::future_status::ready);
        const auto Done = Second.Value().completion_.get(); QCOMPARE(Done.snapshot_.state_, JobState::Completed); QCOMPARE(Done.snapshot_.completedItems_, std::uint64_t(24));
        QCOMPARE(Done.snapshot_.progress_.bytesDone_, std::uint64_t(24 * 4096)); QVERIFY(Done.cleanupErrors_.empty());
        for (int I = 0; I < 24; ++I) QCOMPARE(read(Prefix + "/second/" + QString::number(I) + ".bin"), QByteArray(4096, char(I)));
        QCOMPARE(QDir(root_->filePath(Prefix + "/first")).entryList(QDir::Files | QDir::Hidden).size(), 0);
    }
    void nativeReadAhead_data()
    {
        QTest::addColumn<int>("MiB"); QTest::addColumn<int>("Mode");
        for (int MiB : {1, 4, 8}) {
            QTest::newRow(qPrintable(QString("tail-%1").arg(MiB))) << MiB << 0;
            QTest::newRow(qPrintable(QString("cancel-%1").arg(MiB))) << MiB << 1;
            QTest::newRow(qPrintable(QString("disk-full-%1").arg(MiB))) << MiB << 2;
            QTest::newRow(qPrintable(QString("verify-%1").arg(MiB))) << MiB << 3;
        }
    }
    void nativeReadAhead()
    {
        QFETCH(int, MiB); QFETCH(int, Mode);
        if (kind_ != LocatorKind::Local) QSKIP("Native pipeline contract");
        const QByteArray Content(9 * 1024 * 1024 + 37, 'p');
        QVERIFY(write("pipeline.bin", Content)); QVERIFY(QDir().mkpath(root_->filePath("pipeline-target")));
        QVERIFY(write("pipeline-target/pipeline.bin", "original"));
        auto Source = reader_->Resolve(at("pipeline.bin"), {}).get(); QVERIFY(Source.HasValue());
        auto Probe = std::make_shared<ParallelProbe>(); Probe->fail_ = Mode == 2;
        FileOperationRequest Request; Request.sources_ = {{Source.Value(), reader_, {}}};
        Request.destination_ = at("pipeline-target"); Request.conflict_ = ConflictPolicy::Replace;
        Request.destinationWriter_ = std::make_shared<ParallelWriter>(writer_, Probe); Request.copyOptions_.verify_ = Mode == 3;
        OperationContext Context; Context.directContent_ = false; Context.nativeReadAhead_ = true;
        Context.maxReadBytes_ = MiB * 1024 * 1024; Context.flushFileContents_ = false;
        Context.nativeCopyBufferBytes_ = Context.maxReadBytes_;
        std::stop_source Stop; Context.stopToken_ = Stop.get_token();
        auto Prepared = PrepareFileOperation(std::move(Request), Context); QVERIFY(Prepared.HasValue());
        auto Task = std::move(Prepared.Value().task_); JobStepContext StepContext; StepContext.operation_ = Context;
        JobState State = JobState::Preparing;
        for (int StepNo = 0; StepNo < 1000 && !IsTerminal(State); ++StepNo) {
            auto Step = Task->Advance(StepContext); State = Step.next_;
            if (Mode == 1 && Probe->calls_ > 0) Stop.request_stop();
            StepContext.committing_ = State == JobState::Committing;
        }
        QVERIFY(IsTerminal(State)); QVERIFY(Task->Finalize(State).empty()); Task.reset();
        QCOMPARE(Probe->active_.load(), 0);
        if (Mode == 0 || Mode == 3) { QCOMPARE(State, JobState::Completed); QCOMPARE(read("pipeline-target/pipeline.bin"), Content); }
        else { QCOMPARE(State, JobState::Failed); QCOMPARE(read("pipeline-target/pipeline.bin"), QByteArray("original")); }
        QVERIFY(!Probe->wrongCommitThread_);
        QCOMPARE(QDir(root_->filePath("pipeline-target")).entryList({".hc-*"}, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(), 0);
    }
    void producedContent_data()
    {
        QTest::addColumn<int>("Mode");
        QTest::newRow("success") << 0; QTest::newRow("short-output") << 1;
        QTest::newRow("late-error") << 2; QTest::newRow("cancelled-output") << 3;
        QTest::newRow("hardlink-rejected") << 4; QTest::newRow("readonly-output") << 5;
        QTest::newRow("take-success") << 6; QTest::newRow("take-short") << 7;
        QTest::newRow("take-late-error") << 8; QTest::newRow("take-cancelled") << 9;
        QTest::newRow("take-hardlink-rejected") << 10; QTest::newRow("take-readonly") << 11;
    }
    void producedContent()
    {
        QFETCH(int, Mode); const auto Scenario = Mode % 6; QTemporaryDir Directory; QVERIFY(Directory.isValid());
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        const Locator Target{LocatorKind::Local, Directory.filePath("target.bin").toStdString()};
        QFile Existing(QString::fromStdString(Target.root_)); QVERIFY(Existing.open(QIODevice::WriteOnly));
        QCOMPARE(Existing.write("prior!!"), qint64(7)); Existing.close();
        auto Before = Writer->Inspect(Target, {}); QVERIFY(Before.HasValue() && Before.Value());
        OperationContext Context; Context.expectedWriteBytes_ = 7;
        std::stop_source Stop; Context.stopToken_ = Stop.get_token();
        auto Session = Writer->BeginCopy(Target, {true, Before.Value()->id_.revision_}, {}, Context); QVERIFY(Session.HasValue());
        QVERIFY(Session.Value()->ConfigureCopy({}, {}, Context).HasValue()); QVERIFY(Session.Value()->CanProduceContent(Context));
        ContentProducer Producer;
        Producer.produce_ = [&](const std::string& Output, OperationContext) -> Result<Unit> {
            const auto Path = QString::fromStdString(Output);
            if (Scenario == 4) {
                if (!CreateHardLinkW(Path.toStdWString().c_str(), QString::fromStdString(Target.root_).toStdWString().c_str(), nullptr))
                    return Error{ErrorCategory::Unavailable, "fixture-hardlink"};
            } else {
                QFile File(Path); if (!File.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Error{ErrorCategory::Unavailable, "fixture-open"};
                if (File.write(Scenario == 1 ? QByteArray("short") : QByteArray("payload")) < 0) return Error{ErrorCategory::Unavailable, "fixture-write"};
                File.close();
                if (Scenario == 5 && !SetFileAttributesW(Path.toStdWString().c_str(), FILE_ATTRIBUTE_READONLY)) return Error{ErrorCategory::Unavailable, "fixture-readonly"};
            }
            if (Scenario == 2) return Error{ErrorCategory::Unavailable, "fixture-crc-after-write"};
            if (Scenario == 3) Stop.request_stop();
            return Unit{};
        };
        if (Mode >= 6) {
            Producer.take_ = [Generate = std::move(Producer.produce_)](const std::string& Parent, OperationContext Context) -> Result<ProducedContent> {
                auto Lease = std::make_shared<QTemporaryDir>(QDir(QString::fromStdString(Parent)).filePath("take-XXXXXX"));
                if (!Lease->isValid()) return Error{ErrorCategory::Unavailable, "fixture-lease"};
                const auto Output = Lease->filePath("payload").toStdString(); auto Generated = Generate(Output, Context);
                if (!Generated.HasValue()) return Generated.Failure();
                return ProducedContent{Output, std::move(Lease)};
            };
        }
        auto Produced = Session.Value()->ProduceContent(Producer, Context);
        const bool Success = Scenario == 0 || Scenario == 5;
        QCOMPARE(Produced.HasValue(), Success);
        if (Success) { QVERIFY(Session.Value()->AdvanceCopyExtras(UINT64_MAX, Context).HasValue()); QVERIFY(Session.Value()->Commit(Context).HasValue()); }
        QVERIFY(Session.Value()->Abort().HasValue()); Session.Value().reset();
        QVERIFY(Existing.open(QIODevice::ReadOnly)); QCOMPARE(Existing.readAll(), Success ? QByteArray("payload") : QByteArray("prior!!")); Existing.close();
        QCOMPARE(QDir(Directory.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System), QStringList{"target.bin"});
    }
    void producedContentVerificationFallback()
    {
        QTemporaryDir Directory; auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        OperationContext Context; Context.expectedWriteBytes_ = 7; CopyOptions Options; Options.verify_ = true;
        auto Session = Writer->BeginCopy({LocatorKind::Local, Directory.filePath("verified").toStdString()}, {}, Options, Context);
        QVERIFY(Session.HasValue()); QVERIFY(Session.Value()->ConfigureCopy({}, Options, Context).HasValue());
        QVERIFY(!Session.Value()->CanProduceContent(Context)); QVERIFY(Session.Value()->Abort().HasValue());
    }
    void producedContentDestinationInheritance()
    {
        QTemporaryDir Directory; QVERIFY(Directory.isValid()); const auto Parent = Directory.filePath("output"); QVERIFY(QDir().mkpath(Parent));
        const auto Path = QDir::toNativeSeparators(Parent).toStdWString();
        PSID Owner = nullptr; PSECURITY_DESCRIPTOR Original = nullptr; LPWSTR OwnerText = nullptr;
        QCOMPARE(GetNamedSecurityInfoW(Path.c_str(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION, &Owner, nullptr, nullptr, nullptr, &Original), DWORD(ERROR_SUCCESS));
        const auto FreeOriginal = qScopeGuard([&] { LocalFree(Original); });
        QVERIFY(ConvertSidToStringSidW(Owner, &OwnerText)); const auto Sid = QString::fromWCharArray(OwnerText); LocalFree(OwnerText);
        const auto Sddl = ("D:P(A;OICI;FA;;;" + Sid + ")(A;OINP;FR;;;BU)").toStdWString();
        PSECURITY_DESCRIPTOR Policy = nullptr; QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(), SDDL_REVISION_1, &Policy, nullptr));
        const auto FreePolicy = qScopeGuard([&] { LocalFree(Policy); });
        PACL Acl = nullptr; BOOL Present = FALSE, Defaulted = FALSE; QVERIFY(GetSecurityDescriptorDacl(Policy, &Present, &Acl, &Defaulted));
        QCOMPARE(SetNamedSecurityInfoW(const_cast<wchar_t*>(Path.c_str()), SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, Acl, nullptr), DWORD(ERROR_SUCCESS));
        const auto DaclText = [](const QString& At) {
            PSECURITY_DESCRIPTOR Sd = nullptr; LPWSTR Text = nullptr; QString Value;
            if (GetNamedSecurityInfoW(At.toStdWString().c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, nullptr, nullptr, &Sd) == ERROR_SUCCESS) {
                if (ConvertSecurityDescriptorToStringSecurityDescriptorW(Sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &Text, nullptr)) { Value = QString::fromWCharArray(Text); LocalFree(Text); } LocalFree(Sd);
            } return Value;
        };
        auto Reader = MakeNativeReadProvider(LocatorKind::Local); auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        OperationContext Context; Context.expectedWriteBytes_ = 7; Context.producingContent_ = true;
        auto Session = Writer->BeginCopy({LocatorKind::Local, QDir(Parent).filePath("target").toStdString()}, {}, {}, Context); QVERIFY(Session.HasValue());
        QVERIFY(Session.Value()->ConfigureCopy({}, {}, Context).HasValue());
        const auto Stages = QDir(Parent).entryList(QDir::Files | QDir::Hidden | QDir::System); QCOMPARE(Stages.size(), 1);
        const auto Expected = DaclText(QDir(Parent).filePath(Stages.front())); QVERIFY(!Expected.isEmpty());
        ContentProducer Producer; Producer.produce_ = [](const std::string& Output, OperationContext) -> Result<Unit> {
            QFile File(QString::fromStdString(Output)); if (!File.open(QIODevice::WriteOnly | QIODevice::NewOnly) || File.write("payload") != 7)
                return Error{ErrorCategory::Unavailable, "fixture-producer-write"}; return Unit{};
        };
        QVERIFY(Session.Value()->ProduceContent(Producer, Context).HasValue());
        QVERIFY(Session.Value()->AdvanceCopyExtras(UINT64_MAX, Context).HasValue()); QVERIFY(Session.Value()->Commit(Context).HasValue());
        QCOMPARE(DaclText(QDir(Parent).filePath("target")), Expected);
    }
    void producedContentCooperativeCancellation_data()
    {
        QTest::addColumn<bool>("Ui"); QTest::addColumn<bool>("Paused"); QTest::addColumn<bool>("DirectFinalize");
        QTest::newRow("scheduler") << false << false << false;
        QTest::newRow("paused-scheduler") << false << true << false;
        QTest::newRow("ui-wrapper") << true << false << false;
        QTest::newRow("paused-ui-wrapper") << true << true << false;
        QTest::newRow("direct-finalization") << false << false << true;
    }
    void producedContentCooperativeCancellation()
    {
        QFETCH(bool, Ui); QFETCH(bool, Paused); QFETCH(bool, DirectFinalize);
        struct SlowProvider final : IStorageProvider {
            std::shared_ptr<IStorageProvider> source_ = MakeNativeReadProvider(LocatorKind::Local);
            std::atomic<bool> entered_ = false, finished_ = false;
            std::atomic<bool> emergency_ = false;
            ProviderId Id() const override { return source_->Id(); }
            Task<SupportDecision> Supports(Operation Request, OperationContext Context) override { return source_->Supports(Request, Context); }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext Context) override { return source_->Enumerate(std::move(At), Context); }
            Task<EntrySnapshot> Stat(ResourceId Id, OperationContext Context) override { return source_->Stat(std::move(Id), Context); }
            Task<EntrySnapshot> Resolve(Locator At, OperationContext Context) override { return source_->Resolve(std::move(At), Context); }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Id, OperationContext Context) override { return source_->OpenRead(std::move(Id), Context); }
            Task<std::optional<ContentProducer>> PrepareContent(ResourceId, OperationContext) override {
                ContentProducer Producer;
                Producer.produce_ = [this](const std::string& Output, OperationContext Context) -> Result<Unit> {
                    QFile File(QString::fromStdString(Output));
                    if (!File.open(QIODevice::WriteOnly | QIODevice::NewOnly) || File.write(QByteArray(512, 'p')) != 512)
                        return Error{ErrorCategory::Unavailable, "fixture-producer-open"};
                    entered_ = true; if (Context.progress_) Context.progress_(512);
                    while (!Context.Check(Id()) && !emergency_) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    File.close(); finished_ = true; return Context.Check(Id()).value_or(Error{ErrorCategory::Cancelled, "fixture-emergency"});
                };
                return Ready<std::optional<ContentProducer>>(std::optional<ContentProducer>{std::move(Producer)});
            }
        };
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        const auto Source = Directory.filePath("source.bin"); QFile File(Source);
        QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write(QByteArray(2 * 1024 * 1024, 's')), qint64(2 * 1024 * 1024)); File.close();
        QVERIFY(QDir().mkpath(Directory.filePath("output")));
        QFile Old(Directory.filePath("output/source.bin")); QVERIFY(Old.open(QIODevice::WriteOnly)); QCOMPARE(Old.write("existing"), qint64(8)); Old.close();
        auto Reader = std::make_shared<SlowProvider>(); auto Entry = Reader->Resolve({LocatorKind::Local, Source.toStdString()}, {}).get(); QVERIFY(Entry.HasValue());
        FileOperationRequest Request; Request.sources_ = {{Entry.Value(), Reader, {}}};
        Request.destination_ = {LocatorKind::Local, Directory.filePath("output").toStdString()};
        Request.destinationWriter_ = MakeNativeWritableStorage(LocatorKind::Local, Reader->source_); Request.conflict_ = ConflictPolicy::Replace;
        if (DirectFinalize) {
            auto Prepared = PrepareFileOperation(Request); QVERIFY(Prepared.HasValue()); auto Task = std::move(Prepared.Value().task_);
            for (int I = 0; I < 100 && !Reader->entered_; ++I) { Task->Advance({}); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
            QVERIFY(Reader->entered_);
            auto Cleanup = std::async(std::launch::async, [&] { return Task->Finalize(JobState::Cancelled); });
            const bool Stopped = Cleanup.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
            if (!Stopped) Reader->emergency_ = true;
            QVERIFY(Cleanup.wait_for(std::chrono::seconds(5)) == std::future_status::ready); QVERIFY(Cleanup.get().empty()); Task.reset();
            QVERIFY2(Stopped, "Finalize did not cancel its owned background producer");
            QVERIFY(Old.open(QIODevice::ReadOnly)); QCOMPARE(Old.readAll(), QByteArray("existing")); return;
        }
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        OperationContext Context; Context.providerInteractions_ = Ui;
        auto Job = SubmitFileOperation(Scheduler, Request, Context); QVERIFY(Job.HasValue());
        QTRY_VERIFY(Reader->entered_.load());
        QTRY_VERIFY(Scheduler.Snapshot(Job.Value().id_).Value().progress_.bytesDone_ >= 512);
        QTRY_VERIFY(Scheduler.Snapshot(Job.Value().id_).Value().progress_.currentBytes_ >= 512);
        const auto Progress = Scheduler.Snapshot(Job.Value().id_).Value().progress_;
        QCOMPARE(Progress.currentTotal_.value_or(0), uint64_t(2 * 1024 * 1024));
        const auto CurrentSource = ParseLocator(Progress.source_); const auto CurrentDestination = ParseLocator(Progress.destination_);
        QVERIFY(CurrentSource.HasValue() && CurrentDestination.HasValue());
        QCOMPARE(CurrentSource.Value().root_, Entry.Value().locator_.root_);
        QCOMPARE(QDir::fromNativeSeparators(QString::fromStdString(CurrentDestination.Value().root_)), Directory.filePath("output/source.bin"));
        if (Paused) { QVERIFY(Scheduler.Pause(Job.Value().id_, true).HasValue()); QTRY_COMPARE(Scheduler.Snapshot(Job.Value().id_).Value().state_, JobState::Paused); }
        QVERIFY(Scheduler.Cancel(Job.Value().id_).HasValue());
        const bool Stopped = Job.Value().completion_.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
        if (!Stopped) Reader->emergency_ = true;
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto Done = Job.Value().completion_.get(); QCOMPARE(Done.snapshot_.state_, JobState::Cancelled);
        QVERIFY2(Stopped, "Cancellation was disconnected after an Advance returned");
        QVERIFY(Reader->finished_.load()); QVERIFY(Done.cleanupErrors_.empty());
        QVERIFY(Old.open(QIODevice::ReadOnly)); QCOMPARE(Old.readAll(), QByteArray("existing")); Old.close();
        QCOMPARE(QDir(Directory.filePath("output")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System), QStringList{"source.bin"});
    }
    void elevatedDirectoryListing()
    {
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        for (int Index = 0; Index < 301; ++Index) {
            QFile File(Directory.filePath(QString::number(Index) + QStringLiteral("-한글.txt")));
            QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write("abc"), 3);
        }
        QVERIFY(QDir(Directory.path()).mkdir("nested"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        int Launches = 0; HANDLE Observed = nullptr;
        const auto CloseObserved = qScopeGuard([&] { if (Observed) CloseHandle(Observed); });
        auto Session = hc::permissions::OpenElevatedDirectorySession(Directory.path(), {},
            [&, Launch = FixtureLauncher()](const QString& Exe, const QString& Args) -> Result<HANDLE> {
                ++Launches; auto Started = Launch(Exe, Args);
                if (Started.HasValue()) DuplicateHandle(GetCurrentProcess(), Started.Value(), GetCurrentProcess(), &Observed, SYNCHRONIZE, FALSE, 0);
                return Started;
            });
        QVERIFY2(Session.HasValue(), Session.HasValue() ? "" : Session.Failure().code_.c_str());
        auto Open = Session.Value()->Enumerate(Directory.path(), {}, Reader);
        QVERIFY2(Open.HasValue(), Open.HasValue() ? "" : Open.Failure().code_.c_str());
        int Count = 0; bool End = false;
        while (!End) {
            auto Page = Open.Value()->Next(17, {}).get();
            QVERIFY2(Page.HasValue(), Page.HasValue() ? "" : Page.Failure().code_.c_str());
            QVERIFY(Page.Value().entries_.size() <= 17);
            for (const auto& Entry : Page.Value().entries_) {
                auto Stat = Reader->Stat(Entry.id_, {}).get();
                QVERIFY2(Stat.HasValue(), Stat.HasValue() ? "" : Stat.Failure().code_.c_str());
                QCOMPARE(Stat.Value().locator_, Entry.locator_);
                if (!Entry.directory_) QCOMPARE(Entry.size_, 3u);
                ++Count;
            }
            End = Page.Value().end_;
        }
        QCOMPARE(Count, 302);
        QVERIFY(Observed); QCOMPARE(WaitForSingleObject(Observed, 0), DWORD(WAIT_TIMEOUT));
        auto Refreshed = Session.Value()->Enumerate(Directory.path(), {}, Reader); QVERIFY(Refreshed.HasValue());
        auto Child = Session.Value()->Enumerate(Directory.filePath("nested"), {}, Reader); QVERIFY(Child.HasValue());
        auto Empty = Child.Value()->Next(17, {}).get(); QVERIFY(Empty.HasValue()); QVERIFY(Empty.Value().end_); QVERIFY(Empty.Value().entries_.empty());
        QVERIFY(!Session.Value()->Enumerate(QFileInfo(Directory.path()).absolutePath(), {}, Reader).HasValue());
        QCOMPARE(Launches, 1);
        Session.Value().reset(); QCOMPARE(WaitForSingleObject(Observed, 2000), DWORD(WAIT_OBJECT_0));
        Open = hc::permissions::EnumerateElevatedDirectory(Directory.filePath("missing"), {}, FixtureLauncher());
        QVERIFY(!Open.HasValue()); QCOMPARE(Open.Failure().category_, ErrorCategory::NotFound);
        bool Launched = false; std::stop_source Stop; Stop.request_stop(); OperationContext Cancelled; Cancelled.stopToken_ = Stop.get_token();
        QVERIFY(!hc::permissions::EnumerateElevatedDirectory(Directory.path(), Cancelled, FixtureLauncher([&] { Launched = true; })).HasValue());
        QVERIFY(!Launched);
        QVERIFY(!hc::permissions::EnumerateElevatedDirectory("//server/share", {}, FixtureLauncher([&] { Launched = true; })).HasValue());
        QVERIFY(!Launched);
        QVERIFY(!hc::permissions::EnumerateElevatedDirectory(Directory.path(), {}, FixtureLauncher({}, true)).HasValue());
    }
    void elevatedDirectoryRealUac()
    {
        if (!qEnvironmentVariableIsSet("HC_DIRECTORY_REAL_UAC")) QSKIP("Opt-in Windows UAC listing test");
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        QFile File(Directory.filePath("read-only.txt")); QVERIFY(File.open(QIODevice::WriteOnly)); File.write("listing"); File.close();
        const auto Native = QDir::toNativeSeparators(Directory.path()).toStdWString();
        HANDLE Handle = CreateFileW(Native.c_str(), READ_CONTROL | WRITE_DAC, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr); QVERIFY(Handle != INVALID_HANDLE_VALUE);
        const auto Close = qScopeGuard([&] { CloseHandle(Handle); });
        PACL Original = nullptr; PSECURITY_DESCRIPTOR OriginalDescriptor = nullptr;
        QCOMPARE(GetSecurityInfo(Handle, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &Original, nullptr, &OriginalDescriptor), DWORD(ERROR_SUCCESS));
        const auto Restore = qScopeGuard([&] {
            SetSecurityInfo(Handle, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, Original, nullptr);
            LocalFree(OriginalDescriptor);
        });
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;BA)(A;;FA;;;SY)", SDDL_REVISION_1, &Descriptor, nullptr));
        const auto Free = qScopeGuard([&] { LocalFree(Descriptor); });
        BOOL Present = FALSE, Defaulted = FALSE; PACL Acl = nullptr; QVERIFY(GetSecurityDescriptorDacl(Descriptor, &Present, &Acl, &Defaulted));
        QCOMPARE(SetSecurityInfo(Handle, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, Acl, nullptr), DWORD(ERROR_SUCCESS));
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        if (!hc::permissions::Elevated()) QVERIFY(!Reader->Enumerate({LocatorKind::Local, Directory.path().toStdString()}, {}).get().HasValue());
        auto Session = hc::permissions::OpenElevatedDirectorySession(Directory.path(), {});
        QVERIFY2(Session.HasValue(), Session.HasValue() ? "" : Session.Failure().code_.c_str());
        auto Open = Session.Value()->Enumerate(Directory.path(), {}, Reader);
        QVERIFY2(Open.HasValue(), Open.HasValue() ? "" : Open.Failure().code_.c_str());
        auto Page = Open.Value()->Next(16, {}).get();
        QVERIFY2(Page.HasValue(), Page.HasValue() ? "" : Page.Failure().code_.c_str());
        QCOMPARE(Page.Value().entries_.size(), 1u); QCOMPARE(Page.Value().entries_.front().name_, std::string("read-only.txt"));
        auto Refreshed = Session.Value()->Enumerate(Directory.path(), {}, Reader); QVERIFY(Refreshed.HasValue());
    }
    void initTestCase()
    {
        const auto Remote = qEnvironmentVariable("HC_MUTATION_ROOT");
        if (!Remote.isEmpty())
        {
            QVERIFY(Remote.compare("\\\\DEVTESTER-QTS\\Public", Qt::CaseInsensitive) == 0
                || Remote.compare("\\\\DEVTESTER-QTB4\\Pubs", Qt::CaseInsensitive) == 0
                || native::IsRedirectedPath(Remote.toStdWString()));
            kind_ = LocatorKind::Smb;
            root_ = std::make_unique<QTemporaryDir>(QDir(Remote).filePath("hc-write-test-XXXXXX"));
        }
        else root_ = std::make_unique<QTemporaryDir>();
        QVERIFY(root_->isValid());
        reader_ = MakeNativeReadProvider(kind_);
        writer_ = MakeNativeWritableStorage(kind_, reader_);
        qInfo().noquote() << "Owned mutation fixture:" << root_->path();
    }
    void patchClearsHiddenAndPreservesArchive_data()
    {
        QTest::addColumn<bool>("SetTime");
        QTest::newRow("attributes-only") << false;
        QTest::newRow("attributes-and-time") << true;
    }
    void patchClearsHiddenAndPreservesArchive()
    {
        QFETCH(bool, SetTime);
        const auto Name = SetTime ? "attribute-and-time.txt" : "attribute-patch.txt";
        const auto Path = root_->filePath(Name);
        const auto Native = QDir::toNativeSeparators(Path).toStdWString();
        constexpr DWORD Mask = FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN;
        const auto File = CreateFileW(Native.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, Mask, nullptr);
        QVERIFY(File != INVALID_HANDLE_VALUE);
        QVERIFY(CloseHandle(File));
        const auto Entry = writer_->Inspect(at(Name), {});
        QVERIFY(Entry.HasValue() && Entry.Value());
        QCOMPARE(DWORD(Entry.Value()->attributes_) & Mask, Mask);
        MetadataPatch Patch;
        Patch.clearMask_ = FILE_ATTRIBUTE_HIDDEN;
        if (SetTime) Patch.modifiedUtcMs_ = 1735689600000LL;
        const auto Patched = writer_->PatchMetadata(*Entry.Value(), Patch, {});
        QVERIFY2(Patched.HasValue(), Patched.HasValue() ? "" : Patched.Failure().code_.c_str());
        // The SMB client can return cached attributes for several seconds after a named SET.
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            const auto After = writer_->Inspect(at(Name), {});
            return After.HasValue() && After.Value()
                && (DWORD(After.Value()->attributes_) & Mask) == FILE_ATTRIBUTE_ARCHIVE
                && (!SetTime || After.Value()->modifiedUtcMs_ == *Patch.modifiedUtcMs_);
        })(), (kind_ == LocatorKind::Smb ? 15000 : 1000));
    }
    void redirectedOperationsAndRecovery()
    {
        const auto Share = qEnvironmentVariable("HC_TEST_RDP_SHARE");
        if (Share.isEmpty()) QSKIP("Set HC_TEST_RDP_SHARE to opt in to owned RDP mutation fixtures.");
        QVERIFY(!Share.contains('/') && !Share.contains('\\'));
        QTemporaryDir Remote(QString("//tsclient/%1/hc-rdp-fileops-XXXXXX").arg(Share)), Local;
        QVERIFY(Remote.isValid() && Local.isValid());
        auto Reader = MakeNativeReadProvider(LocatorKind::Smb);
        auto Writer = MakeNativeWritableStorage(LocatorKind::Smb, Reader);
        auto LocalReader = MakeNativeReadProvider(LocatorKind::Local);
        auto LocalWriter = MakeNativeWritableStorage(LocatorKind::Local, LocalReader);
        const auto At = [&](const char* Name) { return Locator{LocatorKind::Smb, QDir::toNativeSeparators(Remote.filePath(Name)).toStdString()}; };
        const auto LocalAt = [&](const char* Name) { return Locator{LocatorKind::Local, QDir::toNativeSeparators(Local.filePath(Name)).toStdString()}; };
        auto SourceExtras = Reader->CopyExtrasAt(At("source.bin"), {}).get(); QVERIFY(SourceExtras.HasValue());
        QVERIFY(!SourceExtras.Value().acl_ && !SourceExtras.Value().streams_);
        auto DestinationSupport = Writer->CopySupportAt(At("source.bin"), {}); QVERIFY(DestinationSupport.HasValue());
        QVERIFY(DestinationSupport.Value().verify_ && !DestinationSupport.Value().acl_ && !DestinationSupport.Value().streams_);
        // A prepared stage must stay private until the coordinator commits.
        // Reach the same parent depth as a folder job to exercise final-handle
        // verification while the session releases its parent handles.
        const auto PreparedParent = Remote.filePath("copied/subfolder");
        QVERIFY(QDir().mkpath(PreparedParent));
        constexpr auto PreparedName = "copied/subfolder/prepared.bin";
        constexpr qint64 Modified = 1700000000000LL;
        const QByteArray Small("redirected copy");
        const auto SmallBytes = std::span<const std::byte>(reinterpret_cast<const std::byte*>(Small.constData()), size_t(Small.size()));
        for (const auto [Publish, ReceiptIdentity] : {std::pair{false, false}, {true, false}, {true, true}}) {
            const DWORD ExpectedAttributes = ReceiptIdentity ? FILE_ATTRIBUTE_READONLY : FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE;
            const auto Target = At(PreparedName);
            OperationContext Context; Context.flushFileContents_ = false; Context.expectedWriteBytes_ = Small.size();
            auto Staged = Writer->BeginWrite(Target, {}, Context); QVERIFY(Staged.HasValue());
            QVERIFY(Staged.Value()->Append(SmallBytes, Context).HasValue());
            QVERIFY(Staged.Value()->SetMetadata({Modified, ExpectedAttributes}, Context).HasValue());
            QVERIFY(Staged.Value()->PreparePublication(Context, ReceiptIdentity).HasValue());
            const auto Path = Remote.filePath(PreparedName);
            QVERIFY(!QFileInfo::exists(Path));
            if (!Publish) {
                QVERIFY(Staged.Value()->Abort().HasValue());
                QVERIFY(QDir(PreparedParent).entryList(QDir::Files | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot).isEmpty());
            } else {
                auto Receipt = Staged.Value()->Commit(Context);
                QVERIFY(Receipt.HasValue() && Receipt.Value().cleanupErrors_.empty());
                QFile Result(Path); QVERIFY(Result.open(QIODevice::ReadOnly)); QCOMPARE(Result.readAll(), Small); Result.close();
                const auto Native = QDir::toNativeSeparators(Path).toStdWString();
                const auto Attributes = GetFileAttributesW(Native.c_str());
                QVERIFY(Attributes != INVALID_FILE_ATTRIBUTES);
                QCOMPARE(Attributes & ExpectedAttributes, ExpectedAttributes);
                QCOMPARE(bool(Attributes & FILE_ATTRIBUTE_READONLY), ReceiptIdentity);
                const auto Published = Reader->Resolve(Target, {}).get();
                QVERIFY(Published.HasValue());
                QCOMPARE(Published.Value().modifiedUtcMs_, Modified);
                QCOMPARE(QFileInfo(Path).lastModified().toMSecsSinceEpoch(), Modified);
                if (!ReceiptIdentity) QVERIFY(QFile::remove(Path));
            }
        }
        const QByteArray Payload(2 * 1024 * 1024 + 17, 'R');
        QFile Source(Local.filePath("source.bin")); QVERIFY(Source.open(QIODevice::WriteOnly));
        QCOMPARE(Source.write(Payload), Payload.size()); Source.close();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        const auto Run = [&](hc::operations::FileOperation Operation, const EntrySnapshot& Entry,
            std::shared_ptr<IStorageProvider> Input, std::shared_ptr<IWritableStorage> InputWriter,
            const Locator& Target, std::shared_ptr<IWritableStorage> Output) -> JobResult {
            FileOperationRequest Request; Request.operation_ = Operation; Request.sources_ = {{Entry, Input, InputWriter}};
            Request.destination_ = Target; Request.destinationWriter_ = Output; Request.conflict_ = ConflictPolicy::Replace;
            Request.confirmDelete_ = false; Request.copyOptions_.verify_ = true;
            Request.copyOptions_.streams_ = true; Request.copyOptions_.acl_ = true; Request.calculateSizeBefore_ = false;
            if (native::IsRedirectedPath(Entry.locator_.root_.empty() ? std::wstring{} : QString::fromStdString(Entry.locator_.root_).toStdWString())) {
                auto Selection = std::make_shared<CopySelection>(); Selection->reader_ = Input; Selection->entries_ = {Entry};
                Request.selection_ = Selection; Request.selectionWriter_ = InputWriter;
                Request.selectionRoot_ = Entry.locator_;
                Request.selectionRoot_.root_ = QDir::toNativeSeparators(QFileInfo(QString::fromStdString(Entry.locator_.root_)).absolutePath()).toStdString();
                Request.sources_.clear();
            }
            auto Started = SubmitFileOperation(Scheduler, std::move(Request));
            if (!Started.HasValue()) { JobResult Result; Result.snapshot_.state_ = JobState::Failed; Result.snapshot_.error_ = Started.Failure(); return Result; }
            return Started.Value().completion_.get();
        };
        auto Original = LocalReader->Resolve(LocalAt("source.bin"), {}).get(); QVERIFY(Original.HasValue());
        for (int Attempt = 0; Attempt < 2; ++Attempt) {
            const auto Copied = Run(hc::operations::FileOperation::Copy, Original.Value(), LocalReader, LocalWriter, At(""), Writer);
            QVERIFY2(Copied.snapshot_.state_ == JobState::Completed, Copied.snapshot_.error_ ? Copied.snapshot_.error_->code_.c_str() : "copy failed");
            QVERIFY(Copied.cleanupErrors_.empty());
            QFile Result(Remote.filePath("source.bin")); QVERIFY(Result.open(QIODevice::ReadOnly)); QCOMPARE(Result.readAll(), Payload);
        }
        auto Snapshot = Reader->Resolve(At("source.bin"), {}).get(); QVERIFY(Snapshot.HasValue());
        for (int Attempt = 0; Attempt < 4; ++Attempt) { auto Fresh = Reader->Stat(Snapshot.Value().id_, {}).get(); QVERIFY(Fresh.HasValue()); QCOMPARE(Fresh.Value().id_, Snapshot.Value().id_); }
        MetadataPatch Patch; Patch.setMask_ = FILE_ATTRIBUTE_HIDDEN;
        QVERIFY(Writer->PatchMetadata(Snapshot.Value(), Patch, {}).HasValue());
        Snapshot = Reader->Resolve(At("source.bin"), {}).get(); QVERIFY(Snapshot.HasValue());
        Patch.setMask_ = 0; Patch.clearMask_ = FILE_ATTRIBUTE_HIDDEN;
        QVERIFY(Writer->PatchMetadata(Snapshot.Value(), Patch, {}).HasValue());
        Snapshot = Reader->Resolve(At("source.bin"), {}).get(); QVERIFY(Snapshot.HasValue());
        QVERIFY(Writer->Rename(Snapshot.Value(), At("renamed-with-longer-name.bin"), {}).HasValue());
        auto Renamed = Reader->Resolve(At("renamed-with-longer-name.bin"), {}).get(); QVERIFY(Renamed.HasValue());
        const auto Returned = Run(hc::operations::FileOperation::Copy, Renamed.Value(), Reader, Writer, LocalAt(""), LocalWriter);
        QCOMPARE(Returned.snapshot_.state_, JobState::Completed);
        QCOMPARE(Returned.snapshot_.progress_.bytesTotal_.value_or(0), uint64_t(Payload.size()));
        QCOMPARE(Returned.snapshot_.progress_.plannedItems_.value_or(0), 1ull);
        QVERIFY(Writer->Remove(Renamed.Value(), {}).HasValue());
        const auto Moved = Run(hc::operations::FileOperation::Move, Original.Value(), LocalReader, LocalWriter, At(""), Writer);
        QVERIFY2(Moved.snapshot_.state_ == JobState::Completed, Moved.snapshot_.error_ ? Moved.snapshot_.error_->code_.c_str() : "move failed");
        QVERIFY(!QFileInfo::exists(Local.filePath("source.bin")));
        auto RemoteSource = Reader->Resolve(At("source.bin"), {}).get(); QVERIFY(RemoteSource.HasValue());
        const auto Back = Run(hc::operations::FileOperation::Move, RemoteSource.Value(), Reader, Writer, LocalAt(""), LocalWriter);
        QCOMPARE(Back.snapshot_.state_, JobState::Completed); QVERIFY(!QFileInfo::exists(Remote.filePath("source.bin")));
        WriteRecoveryRecord Record;
        OperationContext Context; Context.expectedWriteBytes_ = 7;
        Context.writeCheckpoint_ = [&](const WriteRecoveryRecord& Value, std::optional<uint64_t>) -> Result<uint64_t> { Record = Value; return uint64_t(0); };
        auto Session = Writer->BeginWrite(At("recovered.bin"), {}, Context); QVERIFY(Session.HasValue());
        const QByteArray Bytes("recover");
        QVERIFY(Session.Value()->Append({reinterpret_cast<const std::byte*>(Bytes.data()), size_t(Bytes.size())}, Context).HasValue());
        auto Receipt = Session.Value()->Commit(Context); QVERIFY(Receipt.HasValue()); QVERIFY(Receipt.Value().cleanupErrors_.empty()); Session.Value().reset();
        QVERIFY(Record.stageIdentity_.starts_with("sha256:"));
        auto Recovered = RecoverNativeWrite(Record); QVERIFY2(Recovered.HasValue(), Recovered.HasValue() ? "" : Recovered.Failure().code_.c_str());
        QVERIFY(Recovered.Value().destinationCommitted_);
        auto Legacy = Record; Legacy.stageIdentity_ = "synthetic-old-handle";
        auto RejectedLegacy = RecoverNativeWrite(Legacy); QVERIFY(!RejectedLegacy.HasValue());
        QCOMPARE(RejectedLegacy.Failure().code_, std::string("write-recovery-unstable-legacy-identity"));
        auto Existing = Writer->Inspect(At("recovered.bin"), {}); QVERIFY(Existing.HasValue() && Existing.Value());
        auto Interrupted = Context;
        Interrupted.writeCheckpoint_ = [&](const WriteRecoveryRecord& Value, std::optional<uint64_t>) -> Result<uint64_t> {
            Record = Value;
            if (Value.phase_ == WritePhase::BackedUp) return Error{ErrorCategory::Unavailable, "injected-rdp-checkpoint"};
            return uint64_t(0);
        };
        auto Replacement = Writer->BeginWrite(At("recovered.bin"), {true, Existing.Value()->id_.revision_}, Interrupted); QVERIFY(Replacement.HasValue());
        const QByteArray NewBytes("replace");
        QVERIFY(Replacement.Value()->Append({reinterpret_cast<const std::byte*>(NewBytes.data()), size_t(NewBytes.size())}, Interrupted).HasValue());
        const auto InterruptedCommit = Replacement.Value()->Commit(Interrupted); QVERIFY(!InterruptedCommit.HasValue());
        QCOMPARE(InterruptedCommit.Failure().code_, std::string("injected-rdp-checkpoint"));
        QVERIFY(Record.originalIdentity_.starts_with("sha256:"));
        const auto Aborted = Replacement.Value()->Abort();
        QVERIFY2(Aborted.HasValue(), Aborted.HasValue() ? "" : (Aborted.Failure().code_ + ":" + Aborted.Failure().userAction_).c_str()); Replacement.Value().reset();
        QFile Restored(Remote.filePath("recovered.bin")); QVERIFY(Restored.open(QIODevice::ReadOnly)); QCOMPARE(Restored.readAll(), Bytes); Restored.close();
        Recovered = RecoverNativeWrite(Record); QVERIFY(Recovered.HasValue()); QVERIFY(!Recovered.Value().destinationCommitted_);
        Existing = Writer->Inspect(At("recovered.bin"), {}); QVERIFY(Existing.HasValue() && Existing.Value());
        Replacement = Writer->BeginWrite(At("recovered.bin"), {true, Existing.Value()->id_.revision_}, Context); QVERIFY(Replacement.HasValue());
        QVERIFY(Replacement.Value()->Append({reinterpret_cast<const std::byte*>(NewBytes.data()), size_t(NewBytes.size())}, Context).HasValue());
        Receipt = Replacement.Value()->Commit(Context); QVERIFY(Receipt.HasValue()); QVERIFY(Receipt.Value().cleanupErrors_.empty()); Replacement.Value().reset();
        Recovered = RecoverNativeWrite(Record); QVERIFY(Recovered.HasValue()); QVERIFY(Recovered.Value().destinationCommitted_);
        QFile Changed(Remote.filePath("recovered.bin")); QVERIFY(Changed.open(QIODevice::WriteOnly | QIODevice::Truncate)); QCOMPARE(Changed.write("changed"), 7); Changed.close();
        QVERIFY(!RecoverNativeWrite(Record).HasValue());
        auto ToDelete = Reader->Resolve(At("recovered.bin"), {}).get(); QVERIFY(ToDelete.HasValue()); QVERIFY(Writer->Remove(ToDelete.Value(), {}).HasValue());
        QFile PreparedInput(Remote.filePath("prepared.bin")); QVERIFY(PreparedInput.open(QIODevice::WriteOnly));
        QCOMPARE(PreparedInput.write("adopted"), 7); PreparedInput.close();
        auto Adopted = Writer->BeginWrite(At("adopted.bin"), {}, Context); QVERIFY(Adopted.HasValue());
        ProducedContent Content{At("prepared.bin").root_, std::make_shared<int>(1)};
        auto Taken = Adopted.Value()->AdoptContent(std::move(Content), Context);
        QVERIFY2(Taken.HasValue(), Taken.HasValue() ? "" : Taken.Failure().code_.c_str());
        auto Published = Adopted.Value()->Commit(Context); QVERIFY2(Published.HasValue(), Published.HasValue() ? "" : Published.Failure().code_.c_str());
        QVERIFY(Published.Value().cleanupErrors_.empty()); Adopted.Value().reset();
        QFile AdoptedBytes(Remote.filePath("adopted.bin")); QVERIFY(AdoptedBytes.open(QIODevice::ReadOnly)); QCOMPARE(AdoptedBytes.readAll(), QByteArray("adopted")); AdoptedBytes.close();
        // All original writer handles have closed and several remote operations
        // have now completed. Check the read-only copy for a deferred time update.
        const auto Delayed = Reader->Resolve(At(PreparedName), {}).get();
        QVERIFY(Delayed.HasValue());
        QCOMPARE(Delayed.Value().modifiedUtcMs_, Modified);
        QVERIFY(Delayed.Value().attributes_ & FILE_ATTRIBUTE_READONLY);
        const auto DelayedPath = Remote.filePath(PreparedName);
        QCOMPARE(QFileInfo(DelayedPath).lastModified().toMSecsSinceEpoch(), Modified);
        QVERIFY(SetFileAttributesW(QDir::toNativeSeparators(DelayedPath).toStdWString().c_str(), FILE_ATTRIBUTE_NORMAL));
        QVERIFY(QFile::remove(DelayedPath));
        QVERIFY(QDir().rmdir(PreparedParent));
        QVERIFY(QDir(Remote.path()).rmdir("copied"));
        QVERIFY(Remote.remove());
    }
    void smbReadSourceCopiesToLocal_data()
    {
        QTest::addColumn<bool>("Verify");
        QTest::newRow("metadata") << false;
        QTest::newRow("metadata-sha256") << true;
    }
    void smbReadSourceCopiesToLocal()
    {
        QFETCH(bool, Verify);
        const auto SourcePath = qEnvironmentVariable("HC_SMB_READ_SOURCE");
        if (SourcePath.isEmpty()) QSKIP("Set HC_SMB_READ_SOURCE to opt in to a read-only SMB source copy.");
        QVERIFY(SourcePath.startsWith("\\\\"));
        // The remote path is only read. All output and staging artifacts belong
        // to this local temporary directory; never reuse HC_MUTATION_ROOT here.
        QTemporaryDir Destination; QVERIFY(Destination.isValid());
        QVERIFY(!Destination.path().startsWith("//") && !Destination.path().startsWith("\\\\"));
        auto SourceReader = MakeNativeReadProvider(LocatorKind::Smb);
        auto Source = SourceReader->Resolve({LocatorKind::Smb, QDir::toNativeSeparators(SourcePath).toStdString()}, {}).get();
        QVERIFY2(Source.HasValue(), Source.HasValue() ? "" : Source.Failure().code_.c_str());
        QVERIFY(!Source.Value().directory_);
        auto LocalReader = MakeNativeReadProvider(LocatorKind::Local);
        auto LocalWriter = MakeNativeWritableStorage(LocatorKind::Local, LocalReader);
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        FileOperationRequest Request;
        Request.sources_ = {{Source.Value(), SourceReader, {}}};
        Request.destination_ = {LocatorKind::Local, QDir::toNativeSeparators(Destination.path()).toStdString()};
        Request.destinationWriter_ = LocalWriter;
        Request.copyOptions_.verify_ = Verify;
        auto Submitted = SubmitFileOperation(Scheduler, Request); QVERIFY(Submitted.HasValue());
        const auto Ready = Submitted.Value().completion_.wait_for(std::chrono::minutes(10));
        if (Ready != std::future_status::ready) Scheduler.Cancel(Submitted.Value().id_);
        QVERIFY(Ready == std::future_status::ready);
        const auto& Outcome = Submitted.Value().completion_.get();
        QVERIFY2(Outcome.snapshot_.state_ == JobState::Completed,
            Outcome.snapshot_.error_ ? Outcome.snapshot_.error_->code_.c_str() : "SMB copy did not complete");
        QCOMPARE(Outcome.snapshot_.completedItems_, 1u);
        QCOMPARE(Outcome.snapshot_.progress_.bytesDone_, Source.Value().size_);
        QCOMPARE(std::uint64_t(QFileInfo(Destination.filePath(QString::fromStdString(Source.Value().name_))).size()), Source.Value().size_);
        QVERIFY(QDir(Destination.path()).entryList({".hc-*"}, QDir::Files | QDir::Hidden | QDir::System).isEmpty());
        qInfo() << "Read-only SMB source copied to owned local output:" << SourcePath << "bytes:" << Source.Value().size_ << "SHA-256:" << Verify;
    }
    void deletePreparationElevation_data()
    {
        QTest::addColumn<bool>("Streaming"); QTest::addColumn<bool>("ListingOnly"); QTest::addColumn<int>("Choice");
        for (bool Streaming : {false, true}) for (bool ListingOnly : {false, true}) for (int Choice = 0; Choice < 4; ++Choice)
            QTest::newRow(qPrintable(QString("stream-%1-listing-%2-choice-%3").arg(Streaming).arg(ListingOnly).arg(Choice))) << Streaming << ListingOnly << Choice;
    }
    void deletePreparationElevation()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local elevation fixture.");
        QFETCH(bool, Streaming); QFETCH(bool, ListingOnly); QFETCH(int, Choice);
        class DeniedReader final : public IStorageProvider {
        public:
            explicit DeniedReader(std::shared_ptr<IStorageProvider> Inner) : inner_(std::move(Inner)) {}
            ProviderId Id() const override { return inner_->Id(); }
            Task<SupportDecision> Supports(Operation Op, OperationContext C) override { return inner_->Supports(Op, C); }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext C) override { return inner_->Enumerate(At, C); }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Id, OperationContext C) override { return inner_->OpenRead(Id, C); }
            Task<EntrySnapshot> Stat(ResourceId Id, OperationContext C) override {
                if (deny_ && (Id.key_.ends_with("b.txt") || Id.key_.ends_with("c.txt"))) return Ready<EntrySnapshot>(Error{ErrorCategory::AccessDenied, "win32:5"});
                return inner_->Stat(Id, C);
            }
            bool deny_ = true;
        private: std::shared_ptr<IStorageProvider> inner_;
        };
        const auto Folder = QString("delete-elevation-%1-%2-%3").arg(Streaming).arg(ListingOnly).arg(Choice);
        QVERIFY(writer_->MakeDirectory(at(Folder), {}).HasValue());
        auto Denied = std::make_shared<DeniedReader>(reader_); auto Service = std::make_shared<FixtureElevationService>(reader_, writer_);
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete; Request.elevation_ = Service;
        Request.deleteWhileListing_ = Streaming; Request.confirmDelete_ = true; Request.fileLockInteractions_ = true;
        for (const auto* Name : {"a.txt", "b.txt", "c.txt", "d.txt"}) {
            QVERIFY(write(Folder + '/' + Name, "owned payload"));
            auto Source = writer_->Inspect(at(Folder + '/' + Name), {}); QVERIFY(Source.HasValue() && Source.Value());
            auto Entry = *Source.Value();
            if (ListingOnly) {
                WIN32_FILE_ATTRIBUTE_DATA Data{}; const auto Native = hc::filetools::NativePath(QString::fromStdString(Entry.locator_.root_));
                QVERIFY(GetFileAttributesExW(reinterpret_cast<LPCWSTR>(Native.utf16()), GetFileExInfoStandard, &Data));
                Entry.hints_["nativeListingRevision"] = native::ListingRevision(Data).token_; Entry.id_.revision_.reset();
            }
            Request.sources_.push_back({Entry, Denied, writer_});
        }
        auto Prepared = PrepareFileOperation(Request); QVERIFY(Prepared.HasValue());
        JobStepContext Context; Context.jobId_ = "delete-preparation-elevation"; Context.committing_ = true;
        int Questions = 0, Confirmations = 0, Outcomes = 0; bool Completed = false;
        for (int I = 0; I < 1000 && !Completed; ++I) {
            const auto Step = Prepared.Value().task_->Advance(Context); Context.answer_.reset();
            QVERIFY2(Step.next_ != JobState::Failed, Step.error_ ? Step.error_->code_.c_str() : "delete failed");
            if (Step.interaction_) {
                auto Answer = InteractionChoice::Confirm;
                if (Step.interaction_->kind_ == InteractionKind::DeleteConfirmation) ++Confirmations;
                else {
                    QCOMPARE(Step.interaction_->kind_, InteractionKind::Elevation); ++Questions;
                    for (const auto Expected : {InteractionChoice::Elevate, InteractionChoice::ElevateAll, InteractionChoice::Retry, InteractionChoice::SkipAll})
                        QVERIFY(std::ranges::find(Step.interaction_->choices_, Expected) != Step.interaction_->choices_.end());
                    Answer = Choice == 0 ? InteractionChoice::Elevate : Choice == 1 ? InteractionChoice::ElevateAll : Choice == 2 ? InteractionChoice::Retry : InteractionChoice::SkipAll;
                    if (Choice == 2) Denied->deny_ = false;
                }
                Context.answer_ = InteractionAnswer{"", Answer};
            }
            if (Step.item_) ++Outcomes;
            Completed = Step.next_ == JobState::Completed;
        }
        QVERIFY(Completed); QCOMPARE(Confirmations, 1); QCOMPARE(Questions, Choice == 0 ? 2 : 1); QCOMPARE(Outcomes, 4);
        const auto Requests = Service->Requests(); QCOMPARE(Requests.size(), Choice <= 1 ? 2u : 0u);
        for (const auto& Elevated : Requests) { QCOMPARE(Elevated.action_, FileElevationAction::Remove); QVERIFY(Elevated.source_->id_.revision_); }
        for (const auto* Name : {"a.txt", "b.txt", "c.txt", "d.txt"})
            QCOMPARE(QFileInfo::exists(root_->filePath(Folder + '/' + Name)), Choice == 3 && (QString(Name) == "b.txt" || QString(Name) == "c.txt"));
        QVERIFY(Prepared.Value().task_->Finalize(JobState::Completed).empty());
    }
    void deleteDirectoryPreparationElevation_data()
    {
        QTest::addColumn<bool>("Streaming"); QTest::addColumn<bool>("Nested"); QTest::addColumn<int>("Denial"); QTest::addColumn<int>("Choice");
        for (bool Streaming : {false, true}) for (bool Nested : {false, true})
            for (int Denial = 0; Denial < 4; ++Denial) for (int Choice = 0; Choice < 4; ++Choice)
                QTest::newRow(qPrintable(QString("stream-%1-nested-%2-denial-%3-choice-%4").arg(Streaming).arg(Nested).arg(Denial).arg(Choice))) << Streaming << Nested << Denial << Choice;
    }
    void deleteDirectoryPreparationElevation()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local directory elevation fixture.");
        QFETCH(bool, Streaming); QFETCH(bool, Nested); QFETCH(int, Denial); QFETCH(int, Choice);
        class DeniedCursor final : public IEntryCursor {
        public:
            DeniedCursor(std::unique_ptr<IEntryCursor> Inner, bool Partial) : inner_(std::move(Inner)), partial_(Partial) {}
            Task<EntryPage> Next(std::size_t, OperationContext C) override {
                if (partial_) { partial_ = false; auto Page = inner_->Next(1, C).get(); if (Page.HasValue()) Page.Value().end_ = false; return Ready<EntryPage>(std::move(Page)); }
                return Ready<EntryPage>(Error{ErrorCategory::AccessDenied, "win32:5"});
            }
        private: std::unique_ptr<IEntryCursor> inner_; bool partial_;
        };
        class DeniedReader final : public IStorageProvider {
        public:
            DeniedReader(std::shared_ptr<IStorageProvider> Inner, int Denial) : inner_(std::move(Inner)), denial_(Denial) {}
            ProviderId Id() const override { return inner_->Id(); }
            Task<SupportDecision> Supports(Operation Op, OperationContext C) override { return inner_->Supports(Op, C); }
            Task<EntrySnapshot> Stat(ResourceId Id, OperationContext C) override {
                if (deny_ && denial_ == 0 && (Id.key_.ends_with("blocked-a") || Id.key_.ends_with("blocked-b"))) return Ready<EntrySnapshot>(Error{ErrorCategory::AccessDenied, "win32:5"});
                return inner_->Stat(Id, C);
            }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext C) override {
                const bool Blocked = deny_ && denial_ != 0 && (At.root_.ends_with("blocked-a") || At.root_.ends_with("blocked-b"));
                if (Blocked && denial_ == 1) return Ready<std::unique_ptr<IEntryCursor>>(Error{ErrorCategory::AccessDenied, "win32:5"});
                auto Cursor = inner_->Enumerate(At, C).get();
                if (!Blocked || !Cursor.HasValue()) return Ready<std::unique_ptr<IEntryCursor>>(std::move(Cursor));
                return Ready<std::unique_ptr<IEntryCursor>>(std::unique_ptr<IEntryCursor>(new DeniedCursor(std::move(Cursor.Value()), denial_ == 3)));
            }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Id, OperationContext C) override { return inner_->OpenRead(Id, C); }
            bool deny_ = true;
        private: std::shared_ptr<IStorageProvider> inner_; int denial_;
        };
        const auto Folder = QString("directory-elevation-%1-%2-%3-%4").arg(Streaming).arg(Nested).arg(Denial).arg(Choice);
        QVERIFY(QDir().mkpath(root_->filePath(Folder)));
        auto Denied = std::make_shared<DeniedReader>(reader_, Denial); std::atomic_int Launches = 0;
        auto Service = hc::permissions::MakeFileElevationService(FixtureLauncher([&] { ++Launches; }));
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete; Request.elevation_ = Service;
        Request.deleteWhileListing_ = Streaming; Request.confirmDelete_ = true; Request.fileLockInteractions_ = true;
        for (const auto* Name : {"blocked-a", "blocked-b", "normal"}) {
            const auto Base = Folder + "/selected/" + Name; QVERIFY(QDir().mkpath(root_->filePath(Base + "/nested")));
            QVERIFY(write(Base + "/first.txt", "first")); QVERIFY(write(Base + "/nested/last.txt", "last"));
            auto Entry = writer_->Inspect(at(Base), {}); QVERIFY(Entry.HasValue() && Entry.Value());
            if (Denial == 0) {
                WIN32_FILE_ATTRIBUTE_DATA Data{}; const auto Native = hc::filetools::NativePath(root_->filePath(Base));
                QVERIFY(GetFileAttributesExW(reinterpret_cast<LPCWSTR>(Native.utf16()), GetFileExInfoStandard, &Data));
                Entry.Value()->hints_["nativeListingRevision"] = native::ListingRevision(Data).token_; Entry.Value()->id_.revision_.reset();
            }
            if (!Nested) Request.sources_.push_back({*Entry.Value(), Denied, writer_});
        }
        QVERIFY(write(Folder + "/outside.txt", "keep outside selected roots"));
        if (Nested) {
            auto Parent = writer_->Inspect(at(Folder + "/selected"), {}); QVERIFY(Parent.HasValue() && Parent.Value());
            Request.sources_.push_back({*Parent.Value(), Denied, writer_});
        }
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Job = SubmitFileOperation(Scheduler, Request); QVERIFY(Job.HasValue());
        int Questions = 0, Confirmations = 0; QElapsedTimer Timer; Timer.start();
        while (Job.Value().completion_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready && Timer.elapsed() < 30000) {
            const auto State = Scheduler.Snapshot(Job.Value().id_); QVERIFY(State.HasValue());
            if (State.Value().interaction_) {
                const auto& Query = *State.Value().interaction_; auto Answer = InteractionChoice::Confirm;
                if (Query.kind_ == InteractionKind::DeleteConfirmation) ++Confirmations;
                else {
                    QCOMPARE(Query.kind_, InteractionKind::Elevation); ++Questions;
                    for (const auto Expected : {InteractionChoice::Elevate, InteractionChoice::ElevateAll, InteractionChoice::Retry, InteractionChoice::SkipAll})
                        QVERIFY(std::ranges::find(Query.choices_, Expected) != Query.choices_.end());
                    Answer = Choice == 0 ? InteractionChoice::Elevate : Choice == 1 ? InteractionChoice::ElevateAll : Choice == 2 ? InteractionChoice::Retry : InteractionChoice::SkipAll;
                    if (Choice == 2) Denied->deny_ = false;
                }
                QVERIFY(Scheduler.Reply(Job.Value().id_, {Query.id_, Answer, {}}).HasValue());
            }
            QTest::qWait(10);
        }
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready);
        const auto& Result = Job.Value().completion_.get();
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "directory delete failed");
        QCOMPARE(Confirmations, 1); QCOMPARE(Questions, Choice == 0 ? 2 : 1); QCOMPARE(Launches.load(), Choice <= 1 ? 2 : 0);
        for (const auto* Name : {"blocked-a", "blocked-b", "normal"})
            QCOMPARE(QFileInfo::exists(root_->filePath(Folder + "/selected/" + Name)), Choice == 3 && QString(Name) != "normal");
        QVERIFY(QFileInfo::exists(root_->filePath(Folder + "/outside.txt"))); QVERIFY(Result.cleanupErrors_.empty());
    }
    void deleteDirectoryHelperGuards_data()
    {
        QTest::addColumn<int>("Guard");
        QTest::newRow("entry-budget") << 0; QTest::newRow("depth-budget") << 1; QTest::newRow("replaced-root") << 2;
    }
    void deleteDirectoryHelperGuards()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local directory helper fixture.");
        QFETCH(int, Guard); const auto Folder = QString("directory-helper-guard-%1").arg(Guard);
        QVERIFY(QDir().mkpath(root_->filePath(Folder + "/nested"))); QVERIFY(write(Folder + "/nested/keep.txt", "keep"));
        auto Entry = writer_->Inspect(at(Folder), {}); QVERIFY(Entry.HasValue() && Entry.Value());
        FileElevationRequest Request; Request.action_ = FileElevationAction::Remove; Request.source_ = *Entry.Value();
        Request.destination_ = Entry.Value()->locator_; Request.recursiveRemoval_ = true;
        if (Guard == 0) Request.maxEntries_ = 1;
        if (Guard == 1) Request.maxDepth_ = 0;
        bool Replaced = false;
        auto Service = hc::permissions::MakeFileElevationService(FixtureLauncher([&] {
            if (Guard == 2) { Replaced = QDir().rename(root_->filePath(Folder), root_->filePath(Folder + "-original")); QDir().mkpath(root_->filePath(Folder + "/nested")); write(Folder + "/nested/keep.txt", "replacement"); }
        }));
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); JobRequest Options;
        auto Job = Scheduler.Submit(Options, std::make_unique<FileElevationJob>(Request, Service)); QVERIFY(Job.HasValue());
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(15)) == std::future_status::ready);
        const auto& Result = Job.Value().completion_.get(); QCOMPARE(Result.snapshot_.state_, JobState::Failed);
        QVERIFY(QFileInfo::exists(root_->filePath(Folder + "/nested/keep.txt")));
        if (Guard == 2) { QVERIFY(Replaced); QVERIFY(QFileInfo::exists(root_->filePath(Folder + "-original/nested/keep.txt"))); }
        QVERIFY(Result.snapshot_.error_);
        QVERIFY2(Result.snapshot_.error_->category_ == (Guard == 2 ? ErrorCategory::StaleRevision : ErrorCategory::BudgetExceeded),
                 Result.snapshot_.error_->code_.c_str());
        QVERIFY(Result.cleanupErrors_.empty());
    }
    void deleteProtectedMetadataHelper_data()
    {
        QTest::addColumn<bool>("Directory"); QTest::addColumn<bool>("Change");
        for (bool Directory : {false, true}) for (bool Change : {false, true})
            QTest::newRow(qPrintable(QString("directory-%1-change-%2").arg(Directory).arg(Change))) << Directory << Change;
    }
    void deleteProtectedMetadataHelper()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local protected fixture.");
        QFETCH(bool, Directory); QFETCH(bool, Change);
        // The validation shell may enable backup privilege. Disable it in this
        // test process so FILE_READ_ATTRIBUTES really observes the owned ACL.
        HANDLE TokenRaw = nullptr; QVERIFY(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES, &TokenRaw));
        hc::filetools::Handle Token(TokenRaw); TOKEN_PRIVILEGES Disabled{}, Previous{}; DWORD PreviousSize = sizeof(Previous);
        Disabled.PrivilegeCount = 1; QVERIFY(LookupPrivilegeValueW(nullptr, SE_BACKUP_NAME, &Disabled.Privileges[0].Luid));
        QVERIFY(AdjustTokenPrivileges(Token.value_, FALSE, &Disabled, sizeof(Previous), &Previous, &PreviousSize));
        const auto RestorePrivilege = qScopeGuard([&] { AdjustTokenPrivileges(Token.value_, FALSE, &Previous, 0, nullptr, nullptr); });
        const auto Name = QString("delete-protected-%1-%2").arg(Directory).arg(Change);
        if (Directory) {
            QVERIFY(QDir().mkpath(root_->filePath(Name + "/nested")));
            QVERIFY(write(Name + "/nested/owned.txt", "owned source"));
            // Restrict the root only. Changing an inherited parent ACL otherwise
            // strips the children's inherited access during this owned fixture.
            for (const auto& Child : {Name + "/nested/owned.txt", Name + "/nested"}) {
                const auto NativeChild = hc::filetools::NativePath(root_->filePath(Child));
                hc::filetools::Handle Pin(CreateFileW(reinterpret_cast<LPCWSTR>(NativeChild.utf16()), READ_CONTROL | WRITE_DAC,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
                QVERIFY(Pin.value_ != INVALID_HANDLE_VALUE);
                PACL Dacl = nullptr; PSECURITY_DESCRIPTOR Sd = nullptr;
                QCOMPARE(GetSecurityInfo(Pin.value_, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &Dacl, nullptr, &Sd), DWORD(ERROR_SUCCESS));
                const auto Free = qScopeGuard([&] { LocalFree(Sd); });
                QCOMPARE(SetSecurityInfo(Pin.value_, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                    nullptr, nullptr, Dacl, nullptr), DWORD(ERROR_SUCCESS));
            }
        } else QVERIFY(write(Name, "owned source"));
        auto Source = writer_->Inspect(at(Name), {}); QVERIFY(Source.HasValue() && Source.Value()); auto Entry = *Source.Value();
        const auto Native = hc::filetools::NativePath(root_->filePath(Name)); WIN32_FILE_ATTRIBUTE_DATA Data{};
        QVERIFY(GetFileAttributesExW(reinterpret_cast<LPCWSTR>(Native.utf16()), GetFileExInfoStandard, &Data));
        Entry.id_.revision_ = native::ListingRevision(Data);
        hc::filetools::Handle Protected(CreateFileW(reinterpret_cast<LPCWSTR>(Native.utf16()), READ_CONTROL | WRITE_DAC | WRITE_OWNER,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        QVERIFY(Protected.value_ != INVALID_HANDLE_VALUE); DWORD Code = 0;
        const auto Original = hc::permissions::security::Descriptor(Protected.value_, Code); QCOMPARE(Code, DWORD(ERROR_SUCCESS));
        const auto Restore = qScopeGuard([&] { if (Protected.value_ != INVALID_HANDLE_VALUE) hc::permissions::security::Restore(Protected.value_, Original); });
        PSECURITY_DESCRIPTOR Sd = nullptr;
        QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(D;;FA;;;WD)", SDDL_REVISION_1, &Sd, nullptr));
        const auto Free = qScopeGuard([&] { LocalFree(Sd); }); PACL Dacl = nullptr; BOOL Present = FALSE, Default = FALSE;
        QVERIFY(GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Default));
        QCOMPARE(SetSecurityInfo(Protected.value_, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, Dacl, nullptr), DWORD(ERROR_SUCCESS));
        auto Denied = writer_->Inspect(at(Name), {});
        if (Denied.HasValue()) {
            DWORD AclCode = 0; qInfo() << "Protected ACL:" << hc::permissions::security::Descriptor(Protected.value_, AclCode) << "code:" << AclCode;
            hc::filetools::Handle Probe(CreateFileW(reinterpret_cast<LPCWSTR>(Native.utf16()), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            qInfo() << "Direct metadata open succeeded:" << (Probe.value_ != INVALID_HANDLE_VALUE) << "error:" << GetLastError();
            // Attribute access can be granted by the parent/validation token
            // despite this owned file ACL. Keep a provider/native discrepancy
            // as a failure, but do not claim to test denial when Win32 allows it.
            if (Probe.value_ != INVALID_HANDLE_VALUE) QSKIP("Owned ACL does not deny FILE_READ_ATTRIBUTES for this filesystem/token.");
        }
        QVERIFY(!Denied.HasValue()); QCOMPARE(Denied.Failure().category_, ErrorCategory::AccessDenied);
        OperationContext ListingContext; ListingContext.freshEnumerationMetadata_ = true;
        ListingContext.allowUnavailableChildMetadata_ = true; ListingContext.incrementalEnumeration_ = true;
        auto Cursor = reader_->Enumerate(at(""), ListingContext).get(); QVERIFY(Cursor.HasValue()); bool Found = false;
        for (bool End = false; !End;) {
            auto Page = Cursor.Value()->Next(16, ListingContext).get(); QVERIFY(Page.HasValue()); End = Page.Value().end_;
            for (const auto& Listed : Page.Value().entries_) if (Listed.name_ == Name.toStdString()) { Entry = Listed; Found = true; }
        }
        Cursor.Value().reset(); QVERIFY(Found); QVERIFY(!Entry.id_.revision_); QVERIFY(Entry.hints_.contains("nativeListingRevision"));
        int Launches = 0; DWORD RestoreCode = ERROR_SUCCESS; bool Replaced = false;
        auto Launch = FixtureLauncher([&] {
            ++Launches; RestoreCode = hc::permissions::security::Restore(Protected.value_, Original);
            if (Change && Directory) {
                Replaced = QDir().rename(root_->filePath(Name), root_->filePath(Name + "-original"));
                if (Replaced) { QDir().mkpath(root_->filePath(Name)); write(Name + "/replacement.txt", "replacement"); }
            } else if (Change) write(Name, "changed while awaiting UAC");
        });
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete; Request.sources_ = {{Entry, reader_, writer_}};
        Request.confirmDelete_ = false; Request.fileLockInteractions_ = true; Request.elevation_ = hc::permissions::MakeFileElevationService(Launch);
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Job = SubmitFileOperation(Scheduler, Request); QVERIFY(Job.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Job.Value().id_).Value().state_, JobState::WaitingForUser);
        const auto Question = Scheduler.Snapshot(Job.Value().id_).Value().interaction_; QVERIFY(Question); QCOMPARE(Question->kind_, InteractionKind::Elevation);
        QVERIFY(Scheduler.Reply(Job.Value().id_, {Question->id_, InteractionChoice::ElevateAll, {}}).HasValue());
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(10)) == std::future_status::ready);
        const auto& Result = Job.Value().completion_.get(); QCOMPARE(Launches, 1); QCOMPARE(RestoreCode, DWORD(ERROR_SUCCESS));
        QVERIFY2(Result.snapshot_.state_ == (Change ? JobState::Failed : JobState::Completed), Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "unexpected helper result");
        // The fixture's ACL handle also shares delete; release it so Windows
        // can complete an already successful delete disposition.
        CloseHandle(Protected.value_); Protected.value_ = INVALID_HANDLE_VALUE;
        QCOMPARE(QFileInfo::exists(root_->filePath(Name)), Change); QVERIFY(Result.cleanupErrors_.empty());
        if (Directory && Change) { QVERIFY(Replaced); QVERIFY(QFileInfo::exists(root_->filePath(Name + "-original/nested/owned.txt"))); }
    }
    void r10CopyElevationPreservesCompletedItems()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Elevation is intentionally local-only.");
        QVERIFY(writer_->MakeDirectory(at("r10-copy-src"),{}).HasValue()); QVERIFY(writer_->MakeDirectory(at("r10-copy-dst"),{}).HasValue());
        QVERIFY(write("r10-copy-src/a.txt","alpha")); QVERIFY(write("r10-copy-src/b.txt","beta"));
        auto Service = std::make_shared<FixtureElevationService>(reader_,writer_);
        FileOperationRequest Request; Request.destination_ = at("r10-copy-dst");
        Request.destinationWriter_ = std::make_shared<DeniedContentWriter>(writer_,"b.txt"); Request.elevation_ = Service;
        for (const auto& Name : {"a.txt","b.txt"}) { auto Source=writer_->Inspect(at(QString("r10-copy-src/")+Name),{}); QVERIFY(Source.HasValue()&&Source.Value()); Request.sources_.push_back({*Source.Value(),reader_,{}}); }
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Started=SubmitFileOperation(Scheduler,Request); QVERIFY(Started.HasValue()); const auto Id=Started.Value().id_;
        QTRY_COMPARE(Scheduler.Snapshot(Id).Value().state_,JobState::WaitingForUser);
        QCOMPARE(read("r10-copy-dst/a.txt"),QByteArray("alpha")); QVERIFY(!QFileInfo::exists(root_->filePath("r10-copy-dst/b.txt")));
        // A completed item may change independently; it must never be copied again.
        QVERIFY(write("r10-copy-src/a.txt","changed after completion"));
        auto Question=Scheduler.Snapshot(Id).Value().interaction_; QVERIFY(Question); QCOMPARE(Question->kind_,InteractionKind::Elevation);
        QVERIFY(Scheduler.Reply(Id,{Question->id_,InteractionChoice::Elevate,{}}).HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(4))==std::future_status::ready);
        const auto& Result=Started.Value().completion_.get(); QVERIFY2(Result.snapshot_.state_==JobState::Completed,Result.snapshot_.error_?Result.snapshot_.error_->code_.c_str():"copy not completed");
        QCOMPARE(Result.snapshot_.completedItems_,2u); QCOMPARE(Result.snapshot_.progress_.bytesDone_,9u);
        QCOMPARE(read("r10-copy-dst/a.txt"),QByteArray("alpha")); QCOMPARE(read("r10-copy-dst/b.txt"),QByteArray("beta"));
        const auto Requests=Service->Requests(); QCOMPARE(Requests.size(),1u); QCOMPARE(Requests.front().jobId_,Id); QCOMPARE(Requests.front().source_->name_,std::string("b.txt"));
        QVERIFY(Result.cleanupErrors_.empty());
    }
    void r10MoveElevatesRemovalAndReplacesPartialOutcomes()
    {
        if(kind_!=LocatorKind::Local)QSKIP("Elevation is intentionally local-only.");
        QVERIFY(writer_->MakeDirectory(at("r10-move-src"),{}).HasValue()); QVERIFY(writer_->MakeDirectory(at("r10-move-dst"),{}).HasValue());
        QVERIFY(write("r10-move-src/a.txt","alpha")); QVERIFY(write("r10-move-src/b.txt","beta"));
        auto Service=std::make_shared<FixtureElevationService>(reader_,writer_);
        FileOperationRequest Request; Request.operation_=hc::operations::FileOperation::Move; Request.destination_=at("r10-move-dst"); Request.destinationWriter_=writer_; Request.elevation_=Service;
        auto Denied=std::make_shared<FailedRemoveWriter>(writer_);
        for(const auto& Name:{"a.txt","b.txt"}) {auto Source=writer_->Inspect(at(QString("r10-move-src/")+Name),{});QVERIFY(Source.HasValue()&&Source.Value());Request.sources_.push_back({*Source.Value(),reader_,Denied});}
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Started=SubmitFileOperation(Scheduler,Request);QVERIFY(Started.HasValue());const auto Id=Started.Value().id_;
        QTRY_COMPARE(Scheduler.Snapshot(Id).Value().state_,JobState::WaitingForUser);
        QCOMPARE(Scheduler.Snapshot(Id).Value().failedItems_,1u); QCOMPARE(read("r10-move-dst/a.txt"),QByteArray("alpha")); QCOMPARE(read("r10-move-src/a.txt"),QByteArray("alpha"));
        auto Question=Scheduler.Snapshot(Id).Value().interaction_;QVERIFY(Question);QVERIFY(Scheduler.Reply(Id,{Question->id_,InteractionChoice::ElevateAll,{}}).HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(4))==std::future_status::ready);
        const auto& Result=Started.Value().completion_.get();QVERIFY2(Result.snapshot_.state_==JobState::Completed,Result.snapshot_.error_?Result.snapshot_.error_->code_.c_str():"move not completed");
        QCOMPARE(Result.items_.size(),2u);QCOMPARE(Result.snapshot_.failedItems_,0u);QCOMPARE(Result.snapshot_.completedItems_,2u);
        const auto Requests=Service->Requests();QCOMPARE(Requests.size(),2u);
        for(const auto& R:Requests){QCOMPARE(R.action_,FileElevationAction::Remove);QVERIFY(R.requiresPublishedDestination_&&R.publishedDestination_);QCOMPARE(R.jobId_,Id);}
        for(const auto& Item:Result.items_){QVERIFY(Item.destinationCommitted_&&Item.sourceRemoved_);QCOMPARE(Item.status_,ItemOutcome::Status::Completed);}
        QVERIFY(!QFileInfo::exists(root_->filePath("r10-move-src/a.txt")));QVERIFY(!QFileInfo::exists(root_->filePath("r10-move-src/b.txt")));
    }
    void r10PermissionCopyOnlyPreservesSource()
    {
        if(kind_!=LocatorKind::Local)QSKIP("Elevation is intentionally local-only.");
        QVERIFY(write("r10-keep.txt","keep"));QVERIFY(writer_->MakeDirectory(at("r10-keep-dst"),{}).HasValue());
        auto Source=writer_->Inspect(at("r10-keep.txt"),{});QVERIFY(Source.HasValue()&&Source.Value());
        auto Service=std::make_shared<FixtureElevationService>(reader_,writer_);FileOperationRequest Request;Request.operation_=hc::operations::FileOperation::Move;
        Request.sources_={{*Source.Value(),reader_,std::make_shared<FailedRemoveWriter>(writer_)}};Request.destination_=at("r10-keep-dst");Request.destinationWriter_=writer_;Request.elevation_=Service;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());auto Started=SubmitFileOperation(Scheduler,Request);QVERIFY(Started.HasValue());const auto Id=Started.Value().id_;
        QTRY_COMPARE(Scheduler.Snapshot(Id).Value().state_,JobState::WaitingForUser);const auto Q=Scheduler.Snapshot(Id).Value().interaction_;QVERIFY(Q);
        QVERIFY(Scheduler.Reply(Id,{Q->id_,InteractionChoice::CopyOnly,{}}).HasValue());QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(4))==std::future_status::ready);
        const auto& Result=Started.Value().completion_.get();QCOMPARE(Result.snapshot_.state_,JobState::Completed);QCOMPARE(Result.snapshot_.failedItems_,0u);
        QCOMPARE(read("r10-keep.txt"),QByteArray("keep"));QCOMPARE(read("r10-keep-dst/r10-keep.txt"),QByteArray("keep"));
        QCOMPARE(Result.items_.size(),1u);QVERIFY(Result.items_.front().destinationCommitted_&&!Result.items_.front().sourceRemoved_);QVERIFY(Service->Requests().empty());
    }
    void r10ApprovalDoesNotCrossJobsAndCancellationClosesHelper()
    {
        if(kind_!=LocatorKind::Local)QSKIP("Elevation is intentionally local-only.");
        QVERIFY(write("r10-cancel.txt","cancel"));QVERIFY(writer_->MakeDirectory(at("r10-cancel-dst"),{}).HasValue());
        auto Source=writer_->Inspect(at("r10-cancel.txt"),{});QVERIFY(Source.HasValue()&&Source.Value());
        auto Service=std::make_shared<FixtureElevationService>(reader_,writer_);Service->state_->hold_=true;
        FileOperationRequest Request;Request.sources_={{*Source.Value(),reader_,{}}};Request.destination_=at("r10-cancel-dst");Request.destinationWriter_=std::make_shared<DeniedContentWriter>(writer_);Request.elevation_=Service;Request.elevationApproval_=std::make_shared<FileElevationApproval>();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());auto First=SubmitFileOperation(Scheduler,Request);QVERIFY(First.HasValue());const auto Id=First.Value().id_;
        QTRY_COMPARE(Scheduler.Snapshot(Id).Value().state_,JobState::WaitingForUser);const auto Q=Scheduler.Snapshot(Id).Value().interaction_;QVERIFY(Q);
        QVERIFY(Scheduler.Reply(Id,{Q->id_,InteractionChoice::ElevateAll,{}}).HasValue());QTRY_COMPARE(Service->Requests().size(),1u);
        QVERIFY(Scheduler.Pause(Id,true).HasValue());QTRY_VERIFY(Service->Paused());QVERIFY(Scheduler.Pause(Id,false).HasValue());QTRY_VERIFY(!Service->Paused());
        QVERIFY(Scheduler.Cancel(Id).HasValue());QVERIFY(First.Value().completion_.wait_for(std::chrono::seconds(4))==std::future_status::ready);QCOMPARE(First.Value().completion_.get().snapshot_.state_,JobState::Cancelled);QVERIFY(Service->state_->cancelled_);
        QVERIFY(!QFileInfo::exists(root_->filePath("r10-cancel-dst/r10-cancel.txt")));QCOMPARE(read("r10-cancel.txt"),QByteArray("cancel"));
        auto Second=SubmitFileOperation(Scheduler,Request);QVERIFY(Second.HasValue());QTRY_COMPARE(Scheduler.Snapshot(Second.Value().id_).Value().state_,JobState::WaitingForUser);
        QCOMPARE(Service->Requests().size(),1u);QVERIFY(Scheduler.Cancel(Second.Value().id_).HasValue());
    }
    void r10NativeHelperCopyAndProviderStreams_data() {
        QTest::addColumn<int>("Kind");QTest::addColumn<bool>("Recovery");
        for(bool Recovery:{false,true})for(auto Kind:{LocatorKind::Local,LocatorKind::Smb,LocatorKind::Plugin})
            QTest::newRow(qPrintable(QString("%1-recovery-%2").arg(int(Kind)).arg(Recovery)))<<int(Kind)<<Recovery;
    }
    void r10NativeHelperCopyAndProviderStreams() {
        if(kind_!=LocatorKind::Local)QSKIP("Local fixture required.");QFETCH(int,Kind);QFETCH(bool,Recovery);
        const auto Suffix=QString::number(Kind)+"-"+QString::number(Recovery);const auto Name="r10-native-"+Suffix+".bin",Folder="r10-native-dst-"+Suffix;
        QByteArray Data(2*1024*1024+17,'x');Data[8]='\0';QVERIFY(write(Name,Data));QVERIFY(writer_->MakeDirectory(at(Folder),{}).HasValue());
        auto Source=writer_->Inspect(at(Name),{});QVERIFY(Source.HasValue()&&Source.Value());
        std::shared_ptr<IStorageProvider> Input=reader_;auto Entry=*Source.Value();
        if(Kind!=int(LocatorKind::Local)){Entry.locator_.kind_=LocatorKind(Kind);Input=std::make_shared<RemoteFixtureReader>(reader_,LocatorKind(Kind));}
        const bool RealUac=qEnvironmentVariableIntValue("HC_R10_REAL_UAC")==1;
        hc::filetools::Handle ProtectedFolder(INVALID_HANDLE_VALUE);
        QString OriginalFolder;
        const auto RestoreFolder=qScopeGuard([&]{if(ProtectedFolder.value_!=INVALID_HANDLE_VALUE&&!OriginalFolder.isEmpty())hc::permissions::security::Restore(ProtectedFolder.value_,OriginalFolder);});
        if(RealUac) {
            const auto Native=hc::filetools::NativePath(root_->filePath(Folder));
            ProtectedFolder.value_=CreateFileW(reinterpret_cast<LPCWSTR>(Native.utf16()),READ_CONTROL|WRITE_DAC|WRITE_OWNER,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
            QVERIFY(ProtectedFolder.value_!=INVALID_HANDLE_VALUE);DWORD Code=0;OriginalFolder=hc::permissions::security::Descriptor(ProtectedFolder.value_,Code);QCOMPARE(Code,DWORD(ERROR_SUCCESS));
            PSECURITY_DESCRIPTOR OriginalSd=nullptr;PSID Owner=nullptr;BOOL Default=FALSE;LPWSTR OwnerText=nullptr;
            QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(reinterpret_cast<LPCWSTR>(OriginalFolder.utf16()),SDDL_REVISION_1,&OriginalSd,nullptr));
            QVERIFY(GetSecurityDescriptorOwner(OriginalSd,&Owner,&Default));QVERIFY(ConvertSidToStringSidW(Owner,&OwnerText));
            const auto Sddl="D:P(A;;FA;;;BA)(A;;FA;;;SY)(A;;FR;;;"+QString::fromWCharArray(OwnerText)+")";LocalFree(OwnerText);LocalFree(OriginalSd);
            PSECURITY_DESCRIPTOR Restricted=nullptr;QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(reinterpret_cast<LPCWSTR>(Sddl.utf16()),SDDL_REVISION_1,&Restricted,nullptr));
            const auto RestrictedCleanup=qScopeGuard([&]{LocalFree(Restricted);});
            PACL RestrictedDacl=nullptr;BOOL Present=FALSE;QVERIFY(GetSecurityDescriptorDacl(Restricted,&Present,&RestrictedDacl,&Default));
            QCOMPARE(SetSecurityInfo(ProtectedFolder.value_,SE_FILE_OBJECT,DACL_SECURITY_INFORMATION|PROTECTED_DACL_SECURITY_INFORMATION,nullptr,nullptr,RestrictedDacl,nullptr),DWORD(ERROR_SUCCESS));
            const auto Probe=hc::filetools::NativePath(root_->filePath(Folder+"/must-be-denied.tmp"));
            hc::filetools::Handle Denied(CreateFileW(reinterpret_cast<LPCWSTR>(Probe.utf16()),GENERIC_WRITE,0,nullptr,CREATE_NEW,0,nullptr));
            QVERIFY(Denied.value_==INVALID_HANDLE_VALUE);QCOMPARE(GetLastError(),DWORD(ERROR_ACCESS_DENIED));
        }
        auto Service=hc::permissions::MakeFileElevationService(RealUac?hc::permissions::FileElevationLauncher{}:FixtureLauncher());
        FileOperationRequest Request;Request.sources_={{Entry,Input,{}}};Request.destination_=at(Folder);Request.destinationWriter_=RealUac?writer_:std::make_shared<DeniedContentWriter>(writer_);Request.copyOptions_.verify_=true;Request.elevation_=Service;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());auto Context=ElevationContext();if(!Recovery)Context.writeCheckpoint_={};
        auto Job=SubmitFileOperation(Scheduler,Request,Context);QVERIFY(Job.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Job.Value().id_).Value().state_,JobState::WaitingForUser);
        const auto Question=Scheduler.Snapshot(Job.Value().id_).Value().interaction_;QVERIFY(Question);
        QVERIFY(Scheduler.Reply(Job.Value().id_,{Question->id_,InteractionChoice::Elevate,{}}).HasValue());
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(RealUac?180:15))==std::future_status::ready);
        const auto& Result=Job.Value().completion_.get();QVERIFY2(Result.snapshot_.state_==JobState::Completed,Result.snapshot_.error_?Result.snapshot_.error_->code_.c_str():"cleanup failure");
        QCOMPARE(read(Folder+'/'+Name),Data);QCOMPARE(Result.snapshot_.progress_.bytesDone_,std::uint64_t(Data.size()));QVERIFY(Result.cleanupErrors_.empty());
    }
    void r10NativeHelperRejectsChangedAndDeadRequests_data() {
        QTest::addColumn<int>("Change");QTest::newRow("source")<<0;QTest::newRow("destination")<<1;QTest::newRow("helper-exit")<<2;
    }
    void r10NativeHelperRejectsChangedAndDeadRequests() {
        if(kind_!=LocatorKind::Local)QSKIP("Local fixture required.");QFETCH(int,Change);
        const auto Name="r10-revalidate-"+QString::number(Change)+".txt",Folder="r10-revalidate-dst-"+QString::number(Change);
        QVERIFY(write(Name,"original"));QVERIFY(writer_->MakeDirectory(at(Folder),{}).HasValue());auto Source=writer_->Inspect(at(Name),{});QVERIFY(Source.HasValue()&&Source.Value());
        const auto Before=[&,Change]{if(Change==0){QFile F(root_->filePath(Name));if(F.open(QIODevice::WriteOnly))F.write("changed while awaiting UAC");}else if(Change==1){QFile F(root_->filePath(Folder+'/'+Name));if(F.open(QIODevice::WriteOnly))F.write("concurrent target");}};
        auto Service=hc::permissions::MakeFileElevationService(FixtureLauncher(Before,Change==2));
        FileElevationRequest Request;Request.source_=*Source.Value();Request.destination_=at(Folder+'/'+Name);Request.sourceReader_=reader_;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());JobRequest Options;Options.operation_=ElevationContext();auto Job=Scheduler.Submit(Options,std::make_unique<FileElevationJob>(Request,Service));QVERIFY(Job.HasValue());
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(10))==std::future_status::ready);const auto& Result=Job.Value().completion_.get();QCOMPARE(Result.snapshot_.state_,JobState::Failed);
        QVERIFY(Result.snapshot_.error_);if(Change!=2)QVERIFY2(Result.snapshot_.error_->category_==ErrorCategory::StaleRevision,Result.snapshot_.error_->code_.c_str());
        if(Change==1)QCOMPARE(read(Folder+'/'+Name),QByteArray("concurrent target"));else QVERIFY(!QFileInfo::exists(root_->filePath(Folder+'/'+Name)));
    }
    void r10NativeCancellationDuringLaunchCannotPublish() {
        if(kind_!=LocatorKind::Local)QSKIP("Local fixture required.");QVERIFY(write("r10-late.txt","late approval"));QVERIFY(writer_->MakeDirectory(at("r10-late-dst"),{}).HasValue());
        auto Source=writer_->Inspect(at("r10-late.txt"),{});QVERIFY(Source.HasValue()&&Source.Value());std::atomic<bool> Started=false,Release=false;
        auto Service=hc::permissions::MakeFileElevationService(FixtureLauncher([&]{Started=true;while(!Release)std::this_thread::sleep_for(std::chrono::milliseconds(10));}));
        FileElevationRequest Request;Request.source_=*Source.Value();Request.sourceReader_=reader_;Request.destination_=at("r10-late-dst/r10-late.txt");
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());JobRequest Options;Options.operation_=ElevationContext();auto Job=Scheduler.Submit(Options,std::make_unique<FileElevationJob>(Request,Service));QVERIFY(Job.HasValue());QTRY_VERIFY(Started);
        QVERIFY(Scheduler.Cancel(Job.Value().id_).HasValue());Release=true;QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(6))==std::future_status::ready);
        QCOMPARE(Job.Value().completion_.get().snapshot_.state_,JobState::Cancelled);QTest::qWait(300);QVERIFY(!QFileInfo::exists(root_->filePath("r10-late-dst/r10-late.txt")));
    }
    void r10RemoteMoveOffersCopyOnlyWithoutLocalElevation() {
        if(kind_!=LocatorKind::Local)QSKIP("Local fixture required.");QVERIFY(write("r10-remote-move.txt","remote data"));QVERIFY(writer_->MakeDirectory(at("r10-remote-move-dst"),{}).HasValue());
        auto Source=writer_->Inspect(at("r10-remote-move.txt"),{});QVERIFY(Source.HasValue()&&Source.Value());auto Entry=*Source.Value();Entry.locator_.kind_=LocatorKind::Smb;
        FileOperationRequest Request;Request.operation_=hc::operations::FileOperation::Move;Request.sources_={{Entry,std::make_shared<RemoteFixtureReader>(reader_,LocatorKind::Smb),std::make_shared<FailedRemoveWriter>(writer_)}};Request.destination_=at("r10-remote-move-dst");Request.destinationWriter_=writer_;Request.elevation_=hc::permissions::MakeFileElevationService(FixtureLauncher());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());auto Job=SubmitFileOperation(Scheduler,Request);QVERIFY(Job.HasValue());QTRY_COMPARE(Scheduler.Snapshot(Job.Value().id_).Value().state_,JobState::WaitingForUser);
        const auto Question=Scheduler.Snapshot(Job.Value().id_).Value().interaction_;QVERIFY(Question);QVERIFY(std::find(Question->choices_.begin(),Question->choices_.end(),InteractionChoice::Elevate)==Question->choices_.end());
        QVERIFY(Scheduler.Reply(Job.Value().id_,{Question->id_,InteractionChoice::CopyOnly,{}}).HasValue());QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(4))==std::future_status::ready);QCOMPARE(Job.Value().completion_.get().snapshot_.state_,JobState::Completed);
        QCOMPARE(read("r10-remote-move.txt"),QByteArray("remote data"));QCOMPARE(read("r10-remote-move-dst/r10-remote-move.txt"),QByteArray("remote data"));
    }
    void r10LiveSmbToLocalElevationTransport() {
        const auto Remote=qEnvironmentVariable("HC_SMB_READ_SOURCE");if(Remote.isEmpty())QSKIP("Explicit read-only live SMB source required; UAC itself is not part of this fixture.");
        if(kind_!=LocatorKind::Local)QSKIP("Local destination required.");auto Reader=MakeNativeReadProvider(LocatorKind::Smb);
        auto Resolved=Reader->Resolve({LocatorKind::Smb,Remote.toStdString()},{}).get();QVERIFY(Resolved.HasValue());auto Source=Reader->Stat(Resolved.Value().id_,{}).get();QVERIFY(Source.HasValue());
        FileElevationRequest Request;Request.source_=Source.Value();Request.sourceReader_=Reader;Request.destination_=at("r10-live-smb-copy.mp4");Request.copyOptions_.verify_=true;
        JobRequest Options;Options.operation_=ElevationContext();JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());auto Job=Scheduler.Submit(Options,std::make_unique<FileElevationJob>(Request,hc::permissions::MakeFileElevationService(FixtureLauncher())));QVERIFY(Job.HasValue());
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::minutes(10))==std::future_status::ready);const auto& Result=Job.Value().completion_.get();QVERIFY2(Result.snapshot_.state_==JobState::Completed,Result.snapshot_.error_?Result.snapshot_.error_->code_.c_str():"cleanup failure");
        QCOMPARE(std::uint64_t(QFileInfo(root_->filePath("r10-live-smb-copy.mp4")).size()),Source.Value().size_);QVERIFY(Result.cleanupErrors_.empty());
    }
    void r10NativeJournalFailureLeavesExistingDestination() {
        if(kind_!=LocatorKind::Local)QSKIP("Local fixture required.");QVERIFY(write("r10-journal-src.txt","new bytes"));QVERIFY(write("r10-journal-dst.txt","existing target"));
        auto Source=writer_->Inspect(at("r10-journal-src.txt"),{}),Destination=writer_->Inspect(at("r10-journal-dst.txt"),{});QVERIFY(Source.HasValue()&&Source.Value()&&Destination.HasValue()&&Destination.Value());
        FileElevationRequest Request;Request.source_=*Source.Value();Request.destination_=at("r10-journal-dst.txt");Request.expected_={true,Destination.Value()->id_.revision_};
        JobRequest Options;Options.operation_=ElevationContext();const auto Save=Options.operation_.writeCheckpoint_;
        Options.operation_.writeCheckpoint_=[Save](const WriteRecoveryRecord& Record,std::optional<std::uint64_t> Row)->Result<std::uint64_t>{if(Record.phase_==WritePhase::Prepared)return Error{ErrorCategory::Unavailable,"fixture-journal-denied"};return Save(Record,Row);};
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());auto Job=Scheduler.Submit(Options,std::make_unique<FileElevationJob>(Request,hc::permissions::MakeFileElevationService(FixtureLauncher())));QVERIFY(Job.HasValue());
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(8))==std::future_status::ready);QCOMPARE(Job.Value().completion_.get().snapshot_.state_,JobState::Failed);
        QCOMPARE(read("r10-journal-dst.txt"),QByteArray("existing target"));QCOMPARE(read("r10-journal-src.txt"),QByteArray("new bytes"));QVERIFY(artifacts().isEmpty());
    }
    void longPathElevationTransport() {
        if (kind_ != LocatorKind::Local) QSKIP("Local owned fixture required.");
        QString Name = "long-pipe";
        for (int I = 0; I < 80; ++I) Name += '/' + QString(80, QChar(0xAC00)) + QString::number(I);
        const auto Folder = root_->filePath(Name);
        QVERIFY(QDir().mkpath(Folder));
        qsizetype MaxArguments = 0;
        auto Launch = [&, Fixture = FixtureLauncher()](const QString& Exe, const QString& Args) -> Result<HANDLE> {
            MaxArguments = std::max(MaxArguments, Args.size());
            return Fixture(Exe, Args);
        };
        const auto Legacy = hc::permissions::Request("mkdir", Folder, "legacy-child");
        QVERIFY(QJsonDocument(Legacy).toJson(QJsonDocument::Compact).toBase64().size() > 24000);
        const auto Created = hc::permissions::LaunchPermissionRequest(Legacy, Launch);
        QVERIFY(Created.started_); QCOMPARE(Created.code_, DWORD(ERROR_SUCCESS));
        QVERIFY(QFileInfo(Folder + "/legacy-child").isDir());
        auto Cursor = hc::permissions::EnumerateElevatedDirectory(Folder, {}, Launch);
        QVERIFY(Cursor.HasValue());
        FileElevationRequest Request; Request.action_ = FileElevationAction::MakeDirectory;
        Request.destination_ = at(Name + "/async-child");
        JobRequest Options; Options.operation_ = ElevationContext();
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Job = Scheduler.Submit(Options, std::make_unique<FileElevationJob>(Request, hc::permissions::MakeFileElevationService(Launch)));
        QVERIFY(Job.HasValue());
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(30)) == std::future_status::ready);
        const auto Result = Job.Value().completion_.get();
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "not complete");
        QVERIFY(QFileInfo(Folder + "/async-child").isDir());
        QVERIFY(MaxArguments < 2048);
    }
    void r10NativeOtherActions_data() {
        QTest::addColumn<int>("Action");for(auto A:{FileElevationAction::MakeDirectory,FileElevationAction::CreateContent,FileElevationAction::Rename,FileElevationAction::Remove})QTest::newRow(std::to_string(int(A)).c_str())<<int(A);
    }
    void r10NativeOtherActions() {
        if(kind_!=LocatorKind::Local)QSKIP("Local fixture required.");QFETCH(int,Action);const auto Name="r10-action-"+QString::number(Action);
        FileElevationRequest Request;Request.action_=FileElevationAction(Action);Request.destination_=at(Name);
        if(Request.action_==FileElevationAction::CreateContent)Request.content_={std::byte{'a'},std::byte{'b'}};
        if(Request.action_==FileElevationAction::Rename||Request.action_==FileElevationAction::Remove){QVERIFY(write(Name+"-src","original"));auto Source=writer_->Inspect(at(Name+"-src"),{});QVERIFY(Source.HasValue()&&Source.Value());Request.source_=*Source.Value();if(Request.action_==FileElevationAction::Remove)Request.destination_=Request.source_->locator_;}
        JobRequest Options;Options.operation_=ElevationContext();JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Job=Scheduler.Submit(Options,std::make_unique<FileElevationJob>(Request,hc::permissions::MakeFileElevationService(FixtureLauncher())));QVERIFY(Job.HasValue());
        QVERIFY(Job.Value().completion_.wait_for(std::chrono::seconds(8))==std::future_status::ready);const auto& Result=Job.Value().completion_.get();QVERIFY2(Result.snapshot_.state_==JobState::Completed,Result.snapshot_.error_?Result.snapshot_.error_->code_.c_str():"cleanup failure");
        if(Request.action_==FileElevationAction::MakeDirectory)QVERIFY(QFileInfo(root_->filePath(Name)).isDir());
        else if(Request.action_==FileElevationAction::CreateContent)QCOMPARE(read(Name),QByteArray("ab"));
        else if(Request.action_==FileElevationAction::Rename){QCOMPARE(read(Name),QByteArray("original"));QVERIFY(!QFileInfo::exists(root_->filePath(Name+"-src")));}
        else QVERIFY(!QFileInfo::exists(root_->filePath(Name+"-src")));
    }
    void r10SecurityBackupAndRestore() {
        if(kind_!=LocatorKind::Local)QSKIP("Local fixture required.");QVERIFY(write("r10-security.txt","security fixture"));const auto Path=root_->filePath("r10-security.txt");
        const auto Native=hc::filetools::NativePath(Path);hc::filetools::Handle File(CreateFileW(reinterpret_cast<LPCWSTR>(Native.utf16()),READ_CONTROL,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr));
        DWORD Code=0;const auto Original=hc::permissions::security::Descriptor(File.value_,Code);QCOMPARE(Code,DWORD(ERROR_SUCCESS));
        const bool RealUac=qEnvironmentVariableIntValue("HC_R10_REAL_UAC")==1;
        const auto Execute=[&](FileElevationRequest Request) {JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());JobRequest Options;Options.operation_=ElevationContext();auto Job=Scheduler.Submit(Options,std::make_unique<FileElevationJob>(Request,hc::permissions::MakeFileElevationService(RealUac?hc::permissions::FileElevationLauncher{}:FixtureLauncher())));if(!Job.HasValue())return JobResult{};if(Job.Value().completion_.wait_for(std::chrono::seconds(RealUac?180:10))!=std::future_status::ready)return JobResult{};return Job.Value().completion_.get();};
        auto Source=writer_->Inspect(at("r10-security.txt"),{});QVERIFY(Source.HasValue()&&Source.Value());FileElevationRequest Request;Request.source_=*Source.Value();Request.destination_=at("r10-security.txt");Request.action_=FileElevationAction::SecurityChange;Request.grantAccess_=true;
        const auto Changed=Execute(Request);
        if(Changed.snapshot_.error_&&Changed.snapshot_.error_->code_=="security-change:1314")QSKIP("Actual security changes require SeRestorePrivilege; UAC account approval remains manual acceptance.");
        QVERIFY2(Changed.snapshot_.state_==JobState::Completed,Changed.snapshot_.error_?Changed.snapshot_.error_->code_.c_str():"no result");QVERIFY(!Changed.items_.empty());
        QVERIFY(Changed.items_.front().source_);const auto Backup=QJsonDocument::fromJson(QByteArray::fromStdString(Changed.items_.front().source_->hints_.at("securityBackup"))).object();QCOMPARE(Backup["state"].toString(),QString("applied"));
        QVERIFY(QFileInfo::exists(Backup["backupPath"].toString()));
        QFile OriginalBackup(Backup["backupPath"].toString());QVERIFY(OriginalBackup.open(QIODevice::ReadOnly));const auto BackupBytes=OriginalBackup.readAll();OriginalBackup.close();
        QCOMPARE(QJsonDocument::fromJson(BackupBytes).object()["state"].toString(),QString("prepared"));QVERIFY(QFileInfo::exists(Backup["statusPath"].toString()));
        Request.action_=FileElevationAction::SecurityRestore;Request.grantAccess_=false;Request.backupPath_=Backup["backupPath"].toString().toStdString();Request.backupIdentity_=Backup["backupIdentity"].toString().toStdString();Request.securityDigest_=Backup["appliedDigest"].toString().toStdString();
        const auto Restored=Execute(Request);QVERIFY2(Restored.snapshot_.state_==JobState::Completed,Restored.snapshot_.error_?Restored.snapshot_.error_->code_.c_str():"no result");
        QVERIFY(OriginalBackup.open(QIODevice::ReadOnly));QCOMPARE(OriginalBackup.readAll(),BackupBytes);OriginalBackup.close();
        // The documented file API converts legacy inheritance to AI. Compare
        // every owner/group/ACE/protection bit, allowing only that marker.
        const auto Normalize=[](QString Descriptor){return Descriptor.replace("D:PAI","D:P").replace("D:AI","D:");};
        QCOMPARE(Normalize(hc::permissions::security::Descriptor(File.value_,Code)),Normalize(Original));QCOMPARE(Code,DWORD(ERROR_SUCCESS));
    }
    void r10ApprovalExpiresAndBindsScope()
    {
        auto Now=std::chrono::steady_clock::now(); FileElevationApproval Approval([&Now] { return Now; });
        Approval.Choose("job-one","selected-root",InteractionChoice::Elevate);
        QVERIFY(Approval.Decision("job-one","selected-root"));
        QVERIFY(!Approval.Decision("job-two","selected-root")); QVERIFY(!Approval.Decision("job-one","other-root"));
        Now+=std::chrono::minutes(2); QVERIFY(!Approval.Decision("job-one","selected-root"));
    }
    void r10ApprovalRevalidatesSourceAndDestination_data()
    {
        QTest::addColumn<bool>("DestinationChanged");QTest::newRow("source-changed")<<false;QTest::newRow("destination-appeared")<<true;
    }
    void r10ApprovalRevalidatesSourceAndDestination()
    {
        if(kind_!=LocatorKind::Local)QSKIP("Elevation is intentionally local-only.");QFETCH(bool,DestinationChanged);
        QVERIFY(write("r10-change.txt","original"));if (!QFileInfo::exists(root_->filePath("r10-change-dst"))) QVERIFY(writer_->MakeDirectory(at("r10-change-dst"),{}).HasValue());
        auto Source=writer_->Inspect(at("r10-change.txt"),{});QVERIFY(Source.HasValue()&&Source.Value());
        auto Service=std::make_shared<FixtureElevationService>(reader_,writer_);FileOperationRequest Request;Request.sources_={{*Source.Value(),reader_,{}}};Request.destination_=at("r10-change-dst");Request.destinationWriter_=std::make_shared<DeniedContentWriter>(writer_);Request.elevation_=Service;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());auto Started=SubmitFileOperation(Scheduler,Request);QVERIFY(Started.HasValue());const auto Id=Started.Value().id_;
        QTRY_COMPARE(Scheduler.Snapshot(Id).Value().state_,JobState::WaitingForUser);
        if(DestinationChanged)QVERIFY(write("r10-change-dst/r10-change.txt","concurrent destination"));else QVERIFY(write("r10-change.txt","changed before approval"));
        const auto Q=Scheduler.Snapshot(Id).Value().interaction_;QVERIFY(Q);QVERIFY(Scheduler.Reply(Id,{Q->id_,InteractionChoice::Elevate,{}}).HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(4))==std::future_status::ready);const auto& Result=Started.Value().completion_.get();QCOMPARE(Result.snapshot_.state_,JobState::Failed);QVERIFY(Result.snapshot_.error_);QCOMPARE(Result.snapshot_.error_->category_,ErrorCategory::StaleRevision);
        if(DestinationChanged)QCOMPARE(read("r10-change-dst/r10-change.txt"),QByteArray("concurrent destination"));else QVERIFY(!QFileInfo::exists(root_->filePath("r10-change-dst/r10-change.txt")));
        QFile::remove(root_->filePath("r10-change-dst/r10-change.txt"));
    }
    void createAndRenameConflictPrompts_data()
    {
        QTest::addColumn<int>("Mode");
        QTest::newRow("new-file") << 0; QTest::newRow("new-folder") << 1; QTest::newRow("rename") << 2;
    }
    void createAndRenameConflictPrompts()
    {
        QFETCH(int, Mode);
        const auto Prefix = QString("name-request-%1").arg(Mode); QVERIFY(QDir().mkpath(root_->filePath(Prefix)));
        const auto Existing = Prefix + "/existing.txt", New = Prefix + "/new.txt";
        if (Mode == 1) QVERIFY(QDir().mkdir(root_->filePath(Existing))); else QVERIFY(write(Existing, "existing"));
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); Result<PreparedJob> Work = Error{};
        if (Mode == 0) Work = hc::filetools::PrepareCreate(writer_, at(Prefix), "existing.txt", 0, false, {}, {}, true);
        else {
            FileOperationRequest Request; Request.operation_ = Mode == 1 ? hc::operations::FileOperation::MakeDirectory : hc::operations::FileOperation::Rename;
            Request.fileLockInteractions_ = true; Request.destination_ = at(Existing); Request.destinationWriter_ = writer_;
            if (Mode == 2) { QVERIFY(write(Prefix + "/source.txt", "source")); auto Source = writer_->Inspect(at(Prefix + "/source.txt"), {}); QVERIFY(Source.HasValue() && Source.Value()); Request.sources_ = {{*Source.Value(), reader_, writer_}}; }
            Work = PrepareFileOperation(std::move(Request));
        }
        QVERIFY(Work.HasValue()); auto Started = Scheduler.Submit(std::move(Work.Value().request_), std::move(Work.Value().task_)); QVERIFY(Started.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Started.Value().id_).Value().state_, JobState::WaitingForUser);
        const auto Query = *Scheduler.Snapshot(Started.Value().id_).Value().interaction_; QCOMPARE(Query.kind_, InteractionKind::Rename);
        QVERIFY(!Query.destination_.empty()); QVERIFY(std::ranges::find(Query.choices_, InteractionChoice::Replace) == Query.choices_.end());
        QVERIFY(Scheduler.Reply(Started.Value().id_, {Query.id_, InteractionChoice::Rename, "new.txt"}).HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(Started.Value().completion_.get().snapshot_.state_, JobState::Completed);
        if (Mode == 1) { QVERIFY(QFileInfo(root_->filePath(Existing)).isDir()); QVERIFY(QFileInfo(root_->filePath(New)).isDir()); }
        else { QCOMPARE(read(Existing), QByteArray("existing")); QVERIFY(QFileInfo::exists(root_->filePath(New))); QCOMPARE(read(New), Mode == 2 ? QByteArray("source") : QByteArray()); }
        if (Mode == 2) QVERIFY(!QFileInfo::exists(root_->filePath(Prefix + "/source.txt")));
    }
    void r9CreateTemplatesThroughScheduler()
    {
        using namespace hc::filetools;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        const Locator Parent{kind_,root_->path().toStdString()};
        QCOMPARE(FileOperationLane({LocatorKind::Local,"C:/folder"}), std::string(R"(path:c:\folder)"));
        QCOMPARE(FileOperationLane({LocatorKind::Smb,"//SERVER/SHARE/folder"}), std::string(R"(path:\\server\share\folder)"));
        for (int Type = 0; Type < 8; ++Type) {
            const auto Name = "r9_" + QString::number(Type) + ".txt";
            auto Prepared = PrepareCreate(writer_, Parent, Name, Type, true); QVERIFY(Prepared.HasValue());
            auto Started = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Started.HasValue());
            QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(4)) == std::future_status::ready);
            const auto Result = Started.Value().completion_.get(); QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "missing error"); QCOMPARE(Result.snapshot_.state_,JobState::Completed); QCOMPARE(Result.items_.size(),std::size_t(1)); QVERIFY(Result.items_[0].destinationCommitted_);
            const auto Expected = (Type ? QByteArray::fromHex("efbbbf") : QByteArray()) + Templates()[Type].text_.toUtf8(); QCOMPARE(read(Name), Expected);
            Prepared = PrepareCreate(writer_, Parent, Name, Type, false); QVERIFY(Prepared.HasValue());
            Started = Scheduler.Submit(std::move(Prepared.Value().request_), std::move(Prepared.Value().task_)); QVERIFY(Started.HasValue());
            QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(4)) == std::future_status::ready); QCOMPARE(Started.Value().completion_.get().snapshot_.state_,JobState::Failed); QCOMPARE(read(Name), Expected);
        }
        QVERIFY(!PrepareCreate(writer_, Parent, "../escape",0,false).HasValue()); QVERIFY(!PrepareCreate(writer_, Parent,"bad.txt",8,false).HasValue()); QVERIFY(!PrepareCreate({},Parent,"bad.txt",0,false).HasValue());
    }
    void r9CreateCancellationAndWriteFailure()
    {
        using namespace hc::filetools;
        const Locator Parent{kind_,root_->path().toStdString()};
        auto Prepared = PrepareCreate(writer_,Parent,"r9-cancel.txt",6,true); QVERIFY(Prepared.HasValue());
        JobStepContext Context;
        for (int I = 0; I < 3; ++I) QCOMPARE(Prepared.Value().task_->Advance(Context).next_,JobState::Running);
        QVERIFY(!QFileInfo::exists(root_->filePath("r9-cancel.txt"))); QVERIFY(Prepared.Value().task_->Finalize(JobState::Cancelled).empty()); QVERIFY(artifacts().isEmpty());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        for (const auto Fault : {WriteFault::Append,WriteFault::Commit}) {
            Prepared = PrepareCreate(std::make_shared<FailedRemoveWriter>(writer_,Fault),Parent,"r9-failure.txt",6,true); QVERIFY(Prepared.HasValue());
            auto Started = Scheduler.Submit(std::move(Prepared.Value().request_),std::move(Prepared.Value().task_)); QVERIFY(Started.HasValue());
            QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(4)) == std::future_status::ready); QCOMPARE(Started.Value().completion_.get().snapshot_.state_,JobState::Failed);
            QVERIFY(!QFileInfo::exists(root_->filePath("r9-failure.txt"))); QVERIFY(artifacts().isEmpty());
        }
        Prepared = PrepareCreate(writer_,Parent,"r9-deferred.txt",0,false); QVERIFY(Prepared.HasValue()); Prepared.Value().request_.deferred_ = true;
        auto Started = Scheduler.Submit(std::move(Prepared.Value().request_),std::move(Prepared.Value().task_)); QVERIFY(Started.HasValue()); QVERIFY(Scheduler.Cancel(Started.Value().id_).HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(4)) == std::future_status::ready); QCOMPARE(Started.Value().completion_.get().snapshot_.state_,JobState::Cancelled); QVERIFY(!QFileInfo::exists(root_->filePath("r9-deferred.txt")));
    }
    void r8RecursiveFilterAndMove()
    {
        QVERIFY(QDir().mkpath(root_->filePath("r8-tree/empty"))); QVERIFY(QDir().mkpath(root_->filePath("r8-target")));
        QVERIFY(write("r8-tree/한글.TXT", "included")); QVERIFY(write("r8-tree/keep.bin", "excluded"));
        auto Entry = reader_->Resolve(at("r8-tree"), {}).get(); QVERIFY(Entry.HasValue());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        FileOperationRequest Request; Request.sources_ = {{Entry.Value(), reader_, writer_}}; Request.destination_ = at("r8-target"); Request.destinationWriter_ = writer_;
        Request.includePattern_ = "??.txt"; Request.copyOptions_.verify_ = true;
        auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        auto Result = Started.Value().completion_.get(); QCOMPARE(Result.snapshot_.state_, JobState::Completed); QCOMPARE(Result.snapshot_.skippedItems_, uint64_t(1));
        QCOMPARE(read("r8-target/r8-tree/한글.TXT"), QByteArray("included")); QVERIFY(QDir(root_->filePath("r8-target/r8-tree/empty")).exists());
        QVERIFY(!QFile::exists(root_->filePath("r8-target/r8-tree/keep.bin")));
        QVERIFY(QDir().mkpath(root_->filePath("r8-moved"))); Request.operation_ = hc::operations::FileOperation::Move; Request.destination_ = at("r8-moved"); Request.includePattern_ = "*.TXT;*.log";
        Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        Result = Started.Value().completion_.get(); QCOMPARE(Result.snapshot_.state_, JobState::Completed);
        QVERIFY(!QFile::exists(root_->filePath("r8-tree/한글.TXT"))); QCOMPARE(read("r8-tree/keep.bin"), QByteArray("excluded"));
        QVERIFY(QDir(root_->filePath("r8-tree")).exists()); QCOMPARE(read("r8-moved/r8-tree/한글.TXT"), QByteArray("included"));
    }
    void r8HashMismatchPreservesMove()
    {
        QVERIFY(write("r8-hash.txt", "immutable source")); QVERIFY(QDir().mkpath(root_->filePath("r8-hash-target"))); QVERIFY(write("r8-hash-target/r8-hash.txt", "old target"));
        auto Entry = reader_->Resolve(at("r8-hash.txt"), {}).get(); QVERIFY(Entry.HasValue());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Move; Request.sources_ = {{Entry.Value(), reader_, writer_}};
        Request.destination_ = at("r8-hash-target"); Request.destinationWriter_ = std::make_shared<FailedRemoveWriter>(writer_, WriteFault::Corrupt); Request.conflict_ = ConflictPolicy::Replace; Request.copyOptions_.verify_ = true;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get(); QCOMPARE(Result.snapshot_.state_, JobState::Failed); QCOMPARE(Result.snapshot_.error_->code_, std::string("copy-hash-mismatch"));
        QVERIFY(!Result.items_.front().destinationCommitted_ && !Result.items_.front().sourceRemoved_);
        QCOMPARE(read("r8-hash.txt"), QByteArray("immutable source")); QCOMPARE(read("r8-hash-target/r8-hash.txt"), QByteArray("old target"));
        QVERIFY(QDir(root_->filePath("r8-hash-target")).entryList({".hc-*"}, QDir::Files | QDir::Hidden).isEmpty());
    }
    void r8NativeStreamsAndDacl()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local NTFS fixture required");
        QVERIFY(write("r8-extras.txt", "main content")); QVERIFY(write("r8-extras.txt:notes", QByteArray(8193, 'a'))); QVERIFY(write("r8-extras.txt:한글", "unicode stream"));
        const auto Path = QDir::toNativeSeparators(root_->filePath("r8-extras.txt")).toStdWString();
        PACL Dacl = nullptr; PSECURITY_DESCRIPTOR Descriptor = nullptr;
        QCOMPARE(GetNamedSecurityInfoW(Path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &Dacl, nullptr, &Descriptor), DWORD(ERROR_SUCCESS));
        const auto Free = qScopeGuard([&] { LocalFree(Descriptor); });
        QCOMPARE(SetNamedSecurityInfoW(const_cast<wchar_t*>(Path.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, Dacl, nullptr), DWORD(ERROR_SUCCESS));
        const auto DaclText = [](const std::wstring& At) { PSECURITY_DESCRIPTOR Sd = nullptr; LPWSTR Text = nullptr; QString Value;
            if (GetNamedSecurityInfoW(At.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, nullptr, nullptr, &Sd) == ERROR_SUCCESS) {
                if (ConvertSecurityDescriptorToStringSecurityDescriptorW(Sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &Text, nullptr)) { Value = QString::fromWCharArray(Text); LocalFree(Text); } LocalFree(Sd); } return Value; };
        const auto ExpectedDacl = DaclText(Path); QVERIFY(!ExpectedDacl.isEmpty());
        QVERIFY(QDir().mkpath(root_->filePath("r8-extras-target"))); auto Entry = reader_->Resolve(at("r8-extras.txt"), {}).get(); QVERIFY(Entry.HasValue());
        FileOperationRequest Request; Request.sources_ = {{Entry.Value(), reader_, writer_}}; Request.destination_ = at("r8-extras-target"); Request.destinationWriter_ = writer_; Request.copyOptions_ = {true, true, true, true};
        OperationContext Context; Context.maxReadBytes_ = 1024;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Started = SubmitFileOperation(Scheduler, Request, Context); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get(); QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "copy incomplete");
        QCOMPARE(read("r8-extras-target/r8-extras.txt"), QByteArray("main content")); QCOMPARE(read("r8-extras-target/r8-extras.txt:notes"), QByteArray(8193, 'a')); QCOMPARE(read("r8-extras-target/r8-extras.txt:한글"), QByteArray("unicode stream"));
        QCOMPARE(DaclText(QDir::toNativeSeparators(root_->filePath("r8-extras-target/r8-extras.txt")).toStdWString()), ExpectedDacl);
        QCOMPARE(Result.snapshot_.progress_.bytesDone_, uint64_t(12 + 8193 + 14)); QCOMPARE(Result.snapshot_.progress_.bytesTotal_.value_or(0), uint64_t(12 + 8193 + 14));
    }
    void r8CopyPolicyValidationAndMetadata()
    {
        QVERIFY(!IsValidCopyPattern("*.txt;")); QVERIFY(!IsValidCopyPattern("../*")); QVERIFY(!IsValidCopyPattern(std::string("*\0*", 3))); QVERIFY(IsValidCopyPattern("*.txt; *.bin"));
        QVERIFY(write("r8-policy.txt", "policy")); auto Source = reader_->Resolve(at("r8-policy.txt"), {}).get(); QVERIFY(Source.HasValue());
        const auto Path = QDir::toNativeSeparators(root_->filePath("r8-policy.txt")).toStdWString();
        HANDLE File = CreateFileW(Path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr); QVERIFY(File != INVALID_HANDLE_VALUE);
        const uint64_t Value = (1700000000000LL + 11644473600000LL) * 10000; FILETIME Time{DWORD(Value), DWORD(Value >> 32)};
        QVERIFY(SetFileTime(File, nullptr, nullptr, &Time)); CloseHandle(File); Source = reader_->Resolve(at("r8-policy.txt"), {}).get(); QVERIFY(Source.HasValue());
        QVERIFY(QDir().mkpath(root_->filePath("r8-policy-target"))); FileOperationRequest Request; Request.sources_ = {{Source.Value(), reader_, writer_}}; Request.destination_ = at("r8-policy-target"); Request.destinationWriter_ = writer_; Request.copyOptions_.metadata_ = false;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        QCOMPARE(Started.Value().completion_.get().snapshot_.state_, JobState::Completed); auto Target = writer_->Inspect(at("r8-policy-target/r8-policy.txt"), {}); QVERIFY(Target.HasValue() && Target.Value()); QVERIFY(Target.Value()->modifiedUtcMs_ != Source.Value().modifiedUtcMs_);
        class Unsupported final : public IWritableStorage { public: ProviderId Id() const override { return {"unsupported"}; }
            Result<SupportDecision> Supports(Mutation, Locator, OperationContext) override { return SupportDecision{}; }
            Result<std::optional<EntrySnapshot>> Inspect(Locator, OperationContext) override { return std::optional<EntrySnapshot>{}; }
            Result<std::unique_ptr<IWriteSession>> BeginWrite(Locator, DestinationExpectation, OperationContext) override { return Error{ErrorCategory::Unsupported, "unavailable"}; }
            Result<Unit> MakeDirectory(Locator, OperationContext) override { return Error{ErrorCategory::Unsupported, "unavailable"}; }
            Result<Unit> Remove(EntrySnapshot, OperationContext) override { return Error{ErrorCategory::Unsupported, "unavailable"}; }
            Result<Unit> Rename(EntrySnapshot, Locator, OperationContext) override { return Error{ErrorCategory::Unsupported, "unavailable"}; } };
        Request.destinationWriter_ = std::make_shared<Unsupported>(); Request.copyOptions_.verify_ = true;
        auto Prepared = PrepareFileOperation(Request); QVERIFY(!Prepared.HasValue()); QCOMPARE(Prepared.Failure().code_, std::string("copy-options-unavailable"));
        Request.destinationWriter_ = writer_; Request.includePattern_ = "*.txt;"; Prepared = PrepareFileOperation(Request); QVERIFY(!Prepared.HasValue()); QCOMPARE(Prepared.Failure().code_, std::string("invalid-copy-options"));
        Request.includePattern_ = "*"; Request.bytesPerSecondLimit_ = (1ull << 40) + 1; QVERIFY(!PrepareFileOperation(Request).HasValue());
    }
    void r8AdsBudgetFailurePreservesSource()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local NTFS fixture required");
        QVERIFY(write("r8-ads-budget.txt", "main")); QVERIFY(write("r8-ads-budget.txt:large", QByteArray(2048, 'b'))); QVERIFY(QDir().mkpath(root_->filePath("r8-ads-budget-target")));
        auto Source = reader_->Resolve(at("r8-ads-budget.txt"), {}).get(); QVERIFY(Source.HasValue());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Move; Request.sources_ = {{Source.Value(), reader_, writer_}}; Request.destination_ = at("r8-ads-budget-target"); Request.destinationWriter_ = writer_; Request.copyOptions_.streams_ = true; Request.maxBytes_ = 1024;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get(); QCOMPARE(Result.snapshot_.state_, JobState::Failed); QCOMPARE(Result.snapshot_.error_->code_, std::string("copy-ads-byte-budget"));
        QCOMPARE(read("r8-ads-budget.txt:large"), QByteArray(2048, 'b')); QVERIFY(!QFile::exists(root_->filePath("r8-ads-budget-target/r8-ads-budget.txt"))); QVERIFY(Result.cleanupErrors_.empty());
    }
    void r8AdsHashDetectsStageCorruption()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local NTFS fixture required");
        QVERIFY(write("r8-ads-corrupt.txt", "main")); QVERIFY(write("r8-ads-corrupt.txt:notes", "original stream"));
        auto Source = reader_->Resolve(at("r8-ads-corrupt.txt"), {}).get(); QVERIFY(Source.HasValue());
        OperationContext Context; Context.maxReadBytes_ = 1024; Locator Stage;
        Context.writeCheckpoint_ = [&](const WriteRecoveryRecord& Record, std::optional<std::size_t>) -> Result<std::size_t> { Stage = Record.stage_; return std::size_t{0}; };
        auto Session = writer_->BeginCopy(at("r8-ads-corrupt-output.txt"), {}, {true, true, false, true}, Context); QVERIFY(Session.HasValue());
        QVERIFY(Session.Value()->ConfigureCopy(Source.Value(), {true, true, false, true}, Context).HasValue());
        const QByteArray Main("main"); QVERIFY(Session.Value()->RecordSourceBytes({reinterpret_cast<const std::byte*>(Main.constData()), std::size_t(Main.size())}, Context).HasValue()); QVERIFY(append(*Session.Value(), Main, Context).HasValue());
        bool Done = false; for (int I = 0; I < 32 && !Done; ++I) { auto Step = Session.Value()->AdvanceCopyExtras(1024, Context); QVERIFY(Step.HasValue()); Done = Step.Value().done_; } QVERIFY(Done);
        const auto Stream = QString::fromStdString(Stage.root_).toStdWString() + L":notes";
        HANDLE File = CreateFileW(Stream.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr); QVERIFY(File != INVALID_HANDLE_VALUE);
        DWORD Written = 0; const bool Corrupted = WriteFile(File, "X", 1, &Written, nullptr); CloseHandle(File); QVERIFY(Corrupted && Written == 1);
        std::optional<Error> Failure; for (int I = 0; I < 32 && !Failure; ++I) { auto Step = Session.Value()->VerifyContent(Context); if (!Step.HasValue()) Failure = Step.Failure(); else QVERIFY(!Step.Value()); }
        QVERIFY(Failure); QCOMPARE(Failure->code_, std::string("copy-ads-hash-mismatch")); QVERIFY(Session.Value()->Abort().HasValue());
        QCOMPARE(read("r8-ads-corrupt.txt:notes"), QByteArray("original stream")); QVERIFY(!QFile::exists(root_->filePath("r8-ads-corrupt-output.txt"))); QVERIFY(artifacts().isEmpty());
    }
    void r8HardLinksCopyAsIndependentFiles()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local NTFS fixture required");
        QVERIFY(write("r8-hard-original.txt", "hardlink content"));
        const auto Original = QDir::toNativeSeparators(root_->filePath("r8-hard-original.txt")).toStdWString(), Link = QDir::toNativeSeparators(root_->filePath("r8-hard-link.txt")).toStdWString();
        QVERIFY(CreateHardLinkW(Link.c_str(), Original.c_str(), nullptr)); QVERIFY(QDir().mkdir(root_->filePath("r8-hard-target")));
        auto A = reader_->Resolve(at("r8-hard-original.txt"), {}).get(), B = reader_->Resolve(at("r8-hard-link.txt"), {}).get(); QVERIFY(A.HasValue() && B.HasValue());
        FileOperationRequest Request; Request.sources_ = {{A.Value(), reader_, writer_}, {B.Value(), reader_, writer_}}; Request.destination_ = at("r8-hard-target"); Request.destinationWriter_ = writer_; Request.copyOptions_.verify_ = true;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(3)) == std::future_status::ready); QCOMPARE(Started.Value().completion_.get().snapshot_.state_, JobState::Completed);
        QCOMPARE(read("r8-hard-target/r8-hard-link.txt"), QByteArray("hardlink content")); QVERIFY(write("r8-hard-target/r8-hard-original.txt", "changed target")); QCOMPARE(read("r8-hard-target/r8-hard-link.txt"), QByteArray("hardlink content")); QCOMPARE(read("r8-hard-original.txt"), QByteArray("hardlink content"));
    }
    void r8SymbolicLinkFailsBeforeCopy()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local symbolic link fixture required");
        QVERIFY(write("r8-symlink-original.txt", "symlink content"));
        const auto Original = QDir::toNativeSeparators(root_->filePath("r8-symlink-original.txt")).toStdWString(), Link = QDir::toNativeSeparators(root_->filePath("r8-symlink.txt")).toStdWString();
        if (!CreateSymbolicLinkW(Link.c_str(), Original.c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) { QVERIFY(GetLastError() == ERROR_PRIVILEGE_NOT_HELD); QSKIP("Windows developer mode or symbolic-link privilege unavailable"); }
        QVERIFY(QDir().mkdir(root_->filePath("r8-symlink-target"))); auto Source = reader_->Resolve(at("r8-symlink.txt"), {}).get(); QVERIFY(Source.HasValue());
        FileOperationRequest Request; Request.sources_ = {{Source.Value(), reader_, writer_}}; Request.destination_ = at("r8-symlink-target"); Request.destinationWriter_ = writer_;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get(); QCOMPARE(Result.snapshot_.state_, JobState::Failed); QCOMPARE(Result.snapshot_.error_->code_, std::string("reparse-entry-denied"));
        QCOMPARE(read("r8-symlink-original.txt"), QByteArray("symlink content")); QVERIFY(!QFile::exists(root_->filePath("r8-symlink-target/r8-symlink.txt"))); QVERIFY(artifacts().isEmpty());
    }
    void renameNativeLink_data()
    {
        QTest::addColumn<int>("LinkKind");
        QTest::newRow("file-symlink") << 0;
        QTest::newRow("directory-symlink") << 1;
        QTest::newRow("dangling-symlink") << 2;
        QTest::newRow("junction") << 3;
    }
    void renameNativeLink()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local link fixture required");
        QFETCH(int, LinkKind);
        const auto Folder = QStringLiteral("rename-link-%1/").arg(LinkKind);
        QVERIFY(QDir().mkpath(root_->filePath(Folder)));
        const auto Target = Folder + "target";
        const auto Link = Folder + "link";
        const auto OccupiedName = Folder + "occupied";
        const auto RenamedName = Folder + "renamed";
        const auto CaseOnlyName = Folder + "RENAMED";
        const bool Directory = LinkKind == 1 || LinkKind == 3;
        const auto CleanupLinks = qScopeGuard([&] {
            // Qt's recursive cleanup cannot remove every dangling Windows link.
            for (const auto& Name : {Link, OccupiedName, RenamedName, CaseOnlyName}) {
                const auto Path = QDir::toNativeSeparators(root_->filePath(Name)).toStdWString();
                if (Directory) RemoveDirectoryW(Path.c_str());
                else DeleteFileW(Path.c_str());
            }
        });
        if (Directory) {
            QVERIFY(QDir().mkdir(root_->filePath(Target)));
            QVERIFY(write(Target + "/marker.txt", "target content"));
        } else if (LinkKind == 0) {
            QVERIFY(write(Target, "target content"));
        }
        const auto MakeLink = [&] (const QString& Name) -> bool {
            if (LinkKind == 3) return makeJunction(Name, Target);
            const auto Path = QDir::toNativeSeparators(root_->filePath(Name)).toStdWString();
            return CreateSymbolicLinkW(Path.c_str(), L"target", SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
                | (Directory ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0));
        };
        if (!MakeLink(Link)) {
            QVERIFY(LinkKind != 3 && GetLastError() == ERROR_PRIVILEGE_NOT_HELD);
            QSKIP("Windows developer mode or symbolic-link privilege unavailable");
        }
        QVERIFY(MakeLink(OccupiedName));
        const auto Source = reader_->Resolve(at(Link), {}).get();
        QVERIFY(Source.HasValue());
        QVERIFY(Source.Value().attributes_ & FILE_ATTRIBUTE_REPARSE_POINT);
        FileOperationRequest Request;
        Request.operation_ = hc::operations::FileOperation::Rename;
        Request.sources_ = {{Source.Value(), reader_, writer_}};
        Request.destination_ = at(OccupiedName);
        Request.destinationWriter_ = writer_;
        Request.fileLockInteractions_ = true;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Started = SubmitFileOperation(Scheduler, Request);
        QVERIFY(Started.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Started.Value().id_).Value().state_, JobState::WaitingForUser);
        auto Interaction = Scheduler.Snapshot(Started.Value().id_).Value().interaction_;
        QVERIFY(Interaction);
        QCOMPARE(Interaction->reason_, std::string("destination-exists"));
        QVERIFY(Scheduler.Reply(Started.Value().id_, {Interaction->id_, InteractionChoice::Rename, "renamed"}).HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        QCOMPARE(Started.Value().completion_.get().snapshot_.state_, JobState::Completed);
        QVERIFY(!reader_->Resolve(at(Link), {}).get().HasValue());
        const auto Renamed = reader_->Resolve(at(RenamedName), {}).get();
        QVERIFY(Renamed.HasValue());
        QCOMPARE(Renamed.Value().directory_, Directory);
        QVERIFY(Renamed.Value().attributes_ & FILE_ATTRIBUTE_REPARSE_POINT);
        const auto Occupied = reader_->Resolve(at(OccupiedName), {}).get();
        QVERIFY(Occupied.HasValue());
        QVERIFY(Occupied.Value().attributes_ & FILE_ATTRIBUTE_REPARSE_POINT);
        if (LinkKind == 2) {
            QVERIFY(!QFileInfo::exists(root_->filePath(Target)));
        } else {
            QCOMPARE(read(Directory ? Target + "/marker.txt" : Target), QByteArray("target content"));
            QCOMPARE(read(Directory ? RenamedName + "/marker.txt" : RenamedName), QByteArray("target content"));
        }
        Request.sources_.front().entry_ = Renamed.Value();
        Request.destination_ = at(CaseOnlyName);
        auto CaseOnly = SubmitFileOperation(Scheduler, Request);
        QVERIFY(CaseOnly.HasValue());
        QVERIFY(CaseOnly.Value().completion_.wait_for(std::chrono::seconds(3)) == std::future_status::ready);
        QCOMPARE(CaseOnly.Value().completion_.get().snapshot_.state_, JobState::Completed);
        OperationContext Listing;
        Listing.directoryEntryName_ = true;
        const auto RenamedCase = reader_->Resolve(Request.destination_, Listing).get();
        QVERIFY(RenamedCase.HasValue());
        QCOMPARE(RenamedCase.Value().name_, std::string("RENAMED"));
    }
    void r8PacingReleasesWorkerAndCancels()
    {
        QVERIFY(write("r8-paced.txt", QByteArray(32768, 'p'))); QVERIFY(QDir().mkpath(root_->filePath("r8-paced-target")));
        auto Entry = reader_->Resolve(at("r8-paced.txt"), {}).get(); QVERIFY(Entry.HasValue());
        FileOperationRequest Request; Request.sources_ = {{Entry.Value(), reader_, writer_}}; Request.destination_ = at("r8-paced-target"); Request.destinationWriter_ = writer_; Request.bytesPerSecondLimit_ = 16384;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1); QElapsedTimer Clock; Clock.start();
        auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(6)) == std::future_status::ready);
        QCOMPARE(Started.Value().completion_.get().snapshot_.state_, JobState::Completed); QVERIFY(Clock.elapsed() >= 1900);
        QVERIFY(write("r8-paced-cancel.txt", QByteArray(65536, 'q'))); Entry = reader_->Resolve(at("r8-paced-cancel.txt"), {}).get(); QVERIFY(Entry.HasValue()); Request.sources_ = {{Entry.Value(), reader_, writer_}};
        Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); QTRY_VERIFY(Scheduler.Snapshot(Started.Value().id_).Value().progress_.bytesDone_ > 0);
        class Probe final : public IJobTask { public: JobStep Advance(JobStepContext) override { return JobStep{JobState::Completed}; } std::vector<Error> Finalize(JobState) override { return {}; } };
        auto Other = Scheduler.Submit({}, std::make_unique<Probe>()); QVERIFY(Other.HasValue());
        // A paced job retains its global admission slot. Pause releases admission;
        // the same worker must then execute another task without a blocking sleep.
        QVERIFY(Scheduler.Pause(Started.Value().id_, true).HasValue());
        QVERIFY(Other.Value().completion_.wait_for(std::chrono::seconds(1)) == std::future_status::ready); QCOMPARE(Other.Value().completion_.get().snapshot_.state_, JobState::Completed);
        QVERIFY(Scheduler.Cancel(Started.Value().id_).HasValue()); QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(1)) == std::future_status::ready);
        QCOMPARE(Started.Value().completion_.get().snapshot_.state_, JobState::Cancelled); QVERIFY(!QFile::exists(root_->filePath("r8-paced-target/r8-paced-cancel.txt"))); QCOMPARE(read("r8-paced-cancel.txt"), QByteArray(65536, 'q'));
    }
    void stagedCommitAndMetadata()
    {
        auto Session = writer_->BeginWrite(at("한글 staged.txt"), {}, {});
        QVERIFY2(Session.HasValue(), Session.HasValue() ? "" : Session.Failure().code_.c_str());
        QVERIFY(append(*Session.Value(), "first ").HasValue());
        QVERIFY(append(*Session.Value(), "second").HasValue());
        QVERIFY(!QFileInfo::exists(root_->filePath("한글 staged.txt")));
        QVERIFY(Session.Value()->SetMetadata({1700000000123LL, FILE_ATTRIBUTE_ARCHIVE}, {}).HasValue());
        auto Result = Session.Value()->Commit({});
        QVERIFY2(Result.HasValue(), Result.HasValue() ? "" : Result.Failure().code_.c_str());
        QVERIFY(Result.Value().cleanupErrors_.empty());
        QCOMPARE(read("한글 staged.txt"), QByteArray("first second"));
        auto Entry = writer_->Inspect(at("한글 staged.txt"), {});
        QVERIFY(Entry.HasValue() && Entry.Value());
        QCOMPARE(Entry.Value()->modifiedUtcMs_, 1700000000123LL);
        auto Stream = reader_->OpenRead(Entry.Value()->id_, {}).get();
        QVERIFY(Stream.HasValue());
        auto Bytes = Stream.Value()->Read(64, {}).get();
        QVERIFY(Bytes.HasValue());
        QCOMPARE(Bytes.Value().bytes_.size(), std::size_t{12});
        QVERIFY(Session.Value()->Abort().HasValue());
        QCOMPARE(read("한글 staged.txt"), QByteArray("first second"));
        QVERIFY(artifacts().isEmpty());
    }
    void destinationAttributesAreVerified()
    {
        constexpr DWORD Mask = FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_READONLY;
        for (const auto& Name : {QString("ordinary-attributes.txt"), QString(".dot-attributes.txt")})
        {
            for (const DWORD Attributes : {DWORD(FILE_ATTRIBUTE_ARCHIVE), DWORD(FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN),
                DWORD(FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_READONLY)})
            {
                const auto Path = QDir::toNativeSeparators(root_->filePath(Name)).toStdWString();
                const auto Remove = qScopeGuard([&] { SetFileAttributesW(Path.c_str(), FILE_ATTRIBUTE_NORMAL); QFile::remove(QString::fromStdWString(Path)); });
                auto Session = writer_->BeginWrite(at(Name), {}, {});
                QVERIFY2(Session.HasValue(), Session.HasValue() ? "" : Session.Failure().code_.c_str());
                QVERIFY(append(*Session.Value(), "attribute fixture").HasValue());
                QVERIFY(Session.Value()->SetMetadata({1700000000123LL, Attributes}, {}).HasValue());
                auto Receipt = Session.Value()->Commit({});
                QVERIFY2(Receipt.HasValue(), Receipt.HasValue() ? "" : Receipt.Failure().code_.c_str());
                QCOMPARE(read(Name), QByteArray("attribute fixture"));
                const auto Actual = GetFileAttributesW(Path.c_str());
                QVERIFY(Actual != INVALID_FILE_ATTRIBUTES);
                const auto Difference = (Actual ^ Attributes) & Mask;
                qInfo() << Name << "requested" << Attributes << "actual" << Actual;
                if (kind_ == LocatorKind::Local) QCOMPARE(Difference, DWORD(0));
                if (!Difference) QVERIFY(Receipt.Value().cleanupErrors_.empty());
                else
                {
                    QCOMPARE(Receipt.Value().cleanupErrors_.size(), std::size_t(1));
                    QCOMPARE(Receipt.Value().cleanupErrors_.front().code_, Difference == FILE_ATTRIBUTE_HIDDEN && (Actual & FILE_ATTRIBUTE_HIDDEN)
                        ? std::string("destination-added-hidden-attribute") : std::string("destination-attributes-mismatch"));
                }
                QVERIFY(Session.Value()->Abort().HasValue());
                QCOMPARE(read(Name), QByteArray("attribute fixture"));
                QVERIFY(artifacts().isEmpty());
            }
        }
    }
    void coordinatorDotFileMetadata()
    {
        auto LocalReader = MakeNativeReadProvider(LocatorKind::Local);
        auto LocalWriter = MakeNativeWritableStorage(LocatorKind::Local, LocalReader);
        for (const auto Operation : {hc::operations::FileOperation::Copy, hc::operations::FileOperation::Move})
        {
            QTemporaryDir SourceRoot; QVERIFY(SourceRoot.isValid());
            const auto Name = Operation == hc::operations::FileOperation::Copy ? ".copy-attributes.txt" : ".move-attributes.txt";
            const auto SourcePath = QDir::toNativeSeparators(SourceRoot.filePath(Name));
            { QFile File(SourcePath); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write("dot file fixture"), 16); }
            QVERIFY(SetFileAttributesW(SourcePath.toStdWString().c_str(), FILE_ATTRIBUTE_ARCHIVE));
            auto Source = LocalWriter->Inspect({LocatorKind::Local, SourcePath.toStdString()}, {});
            QVERIFY(Source.HasValue() && Source.Value());
            QCOMPARE(Source.Value()->attributes_, std::uint32_t(FILE_ATTRIBUTE_ARCHIVE));
            JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
            FileOperationRequest Request;
            Request.operation_ = Operation;
            Request.sources_ = {{*Source.Value(), LocalReader, LocalWriter}};
            Request.destination_ = at(""); Request.destinationWriter_ = writer_;
            auto Submitted = SubmitFileOperation(Scheduler, Request); QVERIFY(Submitted.HasValue());
            QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(15)) == std::future_status::ready);
            const auto& Result = Submitted.Value().completion_.get();
            QCOMPARE(read(Name), QByteArray("dot file fixture"));
            const auto Actual = GetFileAttributesW(QDir::toNativeSeparators(root_->filePath(Name)).toStdWString().c_str());
            QVERIFY(Actual != INVALID_FILE_ATTRIBUTES);
            QCOMPARE(Result.items_.size(), std::size_t(1));
            QVERIFY(Result.items_.front().destinationCommitted_);
            if (Actual & FILE_ATTRIBUTE_HIDDEN)
            {
                QCOMPARE(Result.snapshot_.state_, JobState::Failed);
                QVERIFY(Result.snapshot_.error_);
                QVERIFY(Result.items_.front().error_);
                QCOMPARE(Result.items_.front().error_->code_, std::string("destination-added-hidden-attribute"));
                QVERIFY(QFileInfo::exists(SourcePath));
                QVERIFY(!Result.items_.front().sourceRemoved_);
            }
            else
            {
                QCOMPARE(Result.snapshot_.state_, JobState::Completed);
                QCOMPARE(QFileInfo::exists(SourcePath), Operation == hc::operations::FileOperation::Copy);
            }
        }
    }
    void overwriteRevalidatesDestination()
    {
        QVERIFY(write("replace.txt", "original"));
        const auto Old = writer_->Inspect(at("replace.txt"), {});
        QVERIFY(Old.HasValue() && Old.Value());
        auto Session = writer_->BeginWrite(at("replace.txt"), {true, Old.Value()->id_.revision_}, {});
        QVERIFY(Session.HasValue());
        QVERIFY(append(*Session.Value(), "replacement").HasValue());
        QCOMPARE(read("replace.txt"), QByteArray("original"));
        auto Committed = Session.Value()->Commit({});
        QVERIFY2(Committed.HasValue(), Committed.HasValue() ? "" : Committed.Failure().code_.c_str());
        QVERIFY(Committed.Value().cleanupErrors_.empty());
        QCOMPARE(read("replace.txt"), QByteArray("replacement"));
        QVERIFY(artifacts().isEmpty());

        auto Stale = writer_->BeginWrite(at("replace.txt"), {true, Old.Value()->id_.revision_}, {});
        QVERIFY(Stale.HasValue());
        QVERIFY(append(*Stale.Value(), "must not win").HasValue());
        auto Rejected = Stale.Value()->Commit({});
        QVERIFY(!Rejected.HasValue());
        QCOMPARE(Rejected.Failure().category_, ErrorCategory::StaleRevision);
        QVERIFY(Stale.Value()->Abort().HasValue());
        QCOMPARE(read("replace.txt"), QByteArray("replacement"));
        QVERIFY(artifacts().isEmpty());
    }
    void newDestinationCannotReplaceConcurrentFile()
    {
        auto Session = writer_->BeginWrite(at("race.txt"), {}, {});
        QVERIFY(Session.HasValue());
        QVERIFY(append(*Session.Value(), "stage").HasValue());
        QVERIFY(write("race.txt", "concurrent"));
        QVERIFY(!Session.Value()->Commit({}).HasValue());
        QVERIFY(Session.Value()->Abort().HasValue());
        QCOMPARE(read("race.txt"), QByteArray("concurrent"));
        QVERIFY(artifacts().isEmpty());
    }
    void cancelAndAbortLeaveNoStage()
    {
        auto Session = writer_->BeginWrite(at("cancel.txt"), {}, {});
        QVERIFY(Session.HasValue());
        QVERIFY(append(*Session.Value(), "partial").HasValue());
        std::stop_source Stop;
        Stop.request_stop();
        OperationContext Context;
        Context.stopToken_ = Stop.get_token();
        QCOMPARE(append(*Session.Value(), "more", Context).Failure().category_, ErrorCategory::Cancelled);
        QCOMPARE(Session.Value()->Commit(Context).Failure().category_, ErrorCategory::Cancelled);
        QVERIFY(Session.Value()->Abort().HasValue());
        QVERIFY(Session.Value()->Abort().HasValue());
        QVERIFY(!QFileInfo::exists(root_->filePath("cancel.txt")));
        QVERIFY(artifacts().isEmpty());
        auto Empty = writer_->BeginWrite(at("empty.txt"), {}, {});
        QVERIFY(Empty.HasValue());
        QVERIFY(Empty.Value()->Commit({}).HasValue());
        QVERIFY(QFileInfo::exists(root_->filePath("empty.txt")));
        QCOMPARE(QFileInfo(root_->filePath("empty.txt")).size(), 0);
    }
    void mkdirRenameRemoveAndStaleSource()
    {
        QVERIFY(writer_->MakeDirectory(at("directory"), {}).HasValue());
        QVERIFY(!writer_->MakeDirectory(at("directory"), {}).HasValue());
        QVERIFY(write("directory/source.txt", "source"));
        auto Source = writer_->Inspect(at("directory/source.txt"), {});
        QVERIFY(Source.HasValue() && Source.Value());
        QVERIFY(writer_->Rename(*Source.Value(), at("directory/renamed.txt"), {}).HasValue());
        QVERIFY(!QFileInfo::exists(root_->filePath("directory/source.txt")));
        QCOMPARE(read("directory/renamed.txt"), QByteArray("source"));
        auto Renamed = writer_->Inspect(at("directory/renamed.txt"), {});
        QVERIFY(Renamed.HasValue() && Renamed.Value());
        QVERIFY(write("directory/renamed.txt", "changed source"));
        QCOMPARE(writer_->Remove(*Renamed.Value(), {}).Failure().category_, ErrorCategory::StaleRevision);
        auto Directory = writer_->Inspect(at("directory"), {});
        QVERIFY(Directory.HasValue() && Directory.Value());
        QVERIFY(!writer_->Remove(*Directory.Value(), {}).HasValue());
        Renamed = writer_->Inspect(at("directory/renamed.txt"), {});
        QVERIFY(writer_->Remove(*Renamed.Value(), {}).HasValue());
        Directory = writer_->Inspect(at("directory"), {});
        QVERIFY(writer_->Remove(*Directory.Value(), {}).HasValue());
        QVERIFY(!QFileInfo::exists(root_->filePath("directory")));
    }
    void replacedDirectoryAndConcurrentSourceWritesAreRejected()
    {
        QVERIFY(writer_->MakeDirectory(at("identity"), {}).HasValue());
        auto Original = writer_->Inspect(at("identity"), {});
        QVERIFY(Original.HasValue() && Original.Value());
        QVERIFY(writer_->Rename(*Original.Value(), at("identity-old"), {}).HasValue());
        QVERIFY(writer_->MakeDirectory(at("identity"), {}).HasValue());
        QCOMPARE(writer_->Remove(*Original.Value(), {}).Failure().category_, ErrorCategory::StaleRevision);
        QVERIFY(QFileInfo::exists(root_->filePath("identity")));
        QVERIFY(write("locked.txt", "stable bytes"));
        auto File = writer_->Inspect(at("locked.txt"), {});
        QVERIFY(File.HasValue() && File.Value());
        OperationContext Context; Context.denyConcurrentMutation_ = true;
        auto Stream = reader_->OpenRead(File.Value()->id_, Context).get();
        QVERIFY(Stream.HasValue());
        QVERIFY(!write("locked.txt", "torn bytes"));
        Stream.Value().reset();
        QCOMPARE(read("locked.txt"), QByteArray("stable bytes"));
        QVERIFY(write("locked.txt", "after close"));
    }
    void invalidNamesAndRootMutations()
    {
        for (const auto& Name : {"../escape", "CON.txt", "bad:stream", "trailing.", "trailing ", "a/../b", "a//b", "bad*name"})
            QVERIFY2(!writer_->BeginWrite(at(Name), {}, {}).HasValue(), Name);
        Locator Invalid{kind_, "relative.txt"};
        QVERIFY(!writer_->BeginWrite(Invalid, {}, {}).HasValue());
        auto Missing = writer_->Inspect(at("missing.txt"), {});
        QVERIFY(Missing.HasValue() && !Missing.Value());
        QVERIFY(artifacts().isEmpty());
    }
    void pinnedParentCannotBeRenamed()
    {
        QVERIFY(writer_->MakeDirectory(at("pinned"), {}).HasValue());
        auto Session = writer_->BeginWrite(at("pinned/file.txt"), {}, {});
        QVERIFY(Session.HasValue());
        const auto From = QDir::toNativeSeparators(root_->filePath("pinned")).toStdWString();
        const auto To = QDir::toNativeSeparators(root_->filePath("pinned-moved")).toStdWString();
        QVERIFY(!MoveFileExW(From.c_str(), To.c_str(), 0));
        QVERIFY(Session.Value()->Abort().HasValue());
        QVERIFY(MoveFileExW(From.c_str(), To.c_str(), 0));
    }
    void junctionTraversalIsRejected()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local NTFS junction fixture; SMB reparse support depends on server");
        QVERIFY(writer_->MakeDirectory(at("junction-target"), {}).HasValue());
        QVERIFY(writer_->MakeDirectory(at("junction"), {}).HasValue());
        QVERIFY(write("junction-target/sentinel.txt", "preserve"));
        const auto Link = QDir::toNativeSeparators(root_->filePath("junction")).toStdWString();
        const auto Target = QDir::toNativeSeparators(root_->filePath("junction-target")).toStdWString();
        const auto Substitute = std::wstring(L"\\??\\") + Target;
        struct JunctionData
        {
            DWORD tag_;
            WORD size_, reserved_, substituteOffset_, substituteLength_, printOffset_, printLength_;
            wchar_t paths_[1];
        };
        const auto PathBytes = (Substitute.size() + Target.size() + 2) * sizeof(wchar_t);
        std::vector<std::byte> Buffer(16 + PathBytes);
        auto* Data = reinterpret_cast<JunctionData*>(Buffer.data());
        Data->tag_ = IO_REPARSE_TAG_MOUNT_POINT;
        Data->size_ = static_cast<WORD>(8 + PathBytes);
        Data->substituteLength_ = static_cast<WORD>(Substitute.size() * sizeof(wchar_t));
        Data->printOffset_ = Data->substituteLength_ + sizeof(wchar_t);
        Data->printLength_ = static_cast<WORD>(Target.size() * sizeof(wchar_t));
        memcpy(Data->paths_, Substitute.c_str(), Data->substituteLength_ + sizeof(wchar_t));
        memcpy(reinterpret_cast<std::byte*>(Data->paths_) + Data->printOffset_, Target.c_str(), Data->printLength_ + sizeof(wchar_t));
        const auto Handle = CreateFileW(Link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        QVERIFY(Handle != INVALID_HANDLE_VALUE);
        DWORD Returned = 0;
        const bool Set = DeviceIoControl(Handle, FSCTL_SET_REPARSE_POINT, Buffer.data(), static_cast<DWORD>(Buffer.size()), nullptr, 0, &Returned, nullptr);
        CloseHandle(Handle);
        QVERIFY(Set);
        const auto Cleanup = qScopeGuard([&] { RemoveDirectoryW(Link.c_str()); });
        auto Blocked = writer_->BeginWrite(at("junction/escaped.txt"), {}, {});
        QVERIFY(!Blocked.HasValue());
        QCOMPARE(Blocked.Failure().code_, std::string("reparse-parent-denied"));
        QVERIFY(!writer_->Inspect(at("junction"), {}).HasValue());
        auto Junction = reader_->Resolve(at("junction"), {}).get(); QVERIFY(Junction.HasValue());
        for (const auto Mode : {DeleteMode::Permanent, DeleteMode::Recycle}) for (const bool Streaming : {false, true}) {
            if (GetFileAttributesW(Link.c_str()) == INVALID_FILE_ATTRIBUTES) QVERIFY(makeJunction("junction", "junction-target"));
            Junction = reader_->Resolve(at("junction"), {}).get(); QVERIFY(Junction.HasValue());
            FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete;
            Request.sources_ = {{Junction.Value(), reader_, writer_}}; Request.deleteMode_ = Mode;
            Request.deleteWhileListing_ = Streaming; Request.confirmDelete_ = false;
            JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Job = SubmitFileOperation(Scheduler, Request); QVERIFY(Job.HasValue());
            const auto Done = Job.Value().completion_.get();
            QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "junction deletion failed");
            QCOMPARE(GetFileAttributesW(Link.c_str()), DWORD(INVALID_FILE_ATTRIBUTES));
            QCOMPARE(read("junction-target/sentinel.txt"), QByteArray("preserve"));
            if (Mode == DeleteMode::Recycle) {
                // Restore the test-owned item before unlinking it so the Shell
                // also removes its recycle-bin bookkeeping.
                const auto Marker = Done.items_.front().item_.find("\nrecycle: "); QVERIFY(Marker != std::string::npos);
                const auto Recycled = ParseLocator(std::string_view(Done.items_.front().item_).substr(Marker + 10)); QVERIFY(Recycled.HasValue());
                const auto Com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); QVERIFY(SUCCEEDED(Com));
                const auto Apartment = qScopeGuard([] { CoUninitialize(); });
                using Microsoft::WRL::ComPtr;
                ComPtr<IShellItem> Item, Parent, Destination, Restored; ComPtr<ITransferSource> Transfer;
                auto Hr = SHCreateItemFromParsingName(QString::fromStdString(Recycled.Value().root_).toStdWString().c_str(), nullptr, IID_PPV_ARGS(&Item));
                if (SUCCEEDED(Hr)) Hr = Item->GetParent(&Parent);
                if (SUCCEEDED(Hr)) Hr = Parent->BindToHandler(nullptr, BHID_Transfer, IID_PPV_ARGS(&Transfer));
                if (SUCCEEDED(Hr)) Hr = SHCreateItemFromParsingName(QDir::toNativeSeparators(root_->path()).toStdWString().c_str(), nullptr, IID_PPV_ARGS(&Destination));
                if (SUCCEEDED(Hr)) Hr = Transfer->MoveItem(Item.Get(), Destination.Get(), L"junction", TSF_NORMAL, &Restored);
                QVERIFY(SUCCEEDED(Hr)); QVERIFY(RemoveDirectoryW(Link.c_str()));
            }
        }
        QCOMPARE(read("junction-target/sentinel.txt"), QByteArray("preserve"));
        QVERIFY(!QFileInfo::exists(root_->filePath("junction-target/escaped.txt")));
    }
    void longPaths()
    {
        QString Path;
        for (int Index = 0; Index < 5; ++Index)
        {
            Path += (Path.isEmpty() ? "" : "/") + QString(55, QChar('a' + Index));
            QVERIFY(writer_->MakeDirectory(at(Path), {}).HasValue());
        }
        auto Session = writer_->BeginWrite(at(Path + "/long.txt"), {}, {});
        QVERIFY(Session.HasValue());
        QVERIFY(append(*Session.Value(), "long-path-data").HasValue());
        QVERIFY(Session.Value()->Commit({}).HasValue());
        auto Entry = writer_->Inspect(at(Path + "/long.txt"), {});
        QVERIFY(Entry.HasValue() && Entry.Value());
        QVERIFY(writer_->Remove(*Entry.Value(), {}).HasValue());
        for (int Index = 0; Index < 5; ++Index)
        {
            Entry = writer_->Inspect(at(Path), {});
            QVERIFY(Entry.HasValue() && Entry.Value());
            QVERIFY(writer_->Remove(*Entry.Value(), {}).HasValue());
            Path = Path.left(Path.lastIndexOf('/'));
        }
    }
    void sameVolumeMoveKeepsIdentity_data()
    {
        QTest::addColumn<bool>("Directory"); QTest::addColumn<bool>("Prescan");
        for (const bool Directory : {false, true}) for (const bool Prescan : {false, true})
            QTest::newRow(qPrintable(QString("%1-%2").arg(Directory).arg(Prescan))) << Directory << Prescan;
    }
    void sameVolumeMoveKeepsIdentity()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local volume identity fixture required.");
        QFETCH(bool, Directory); QFETCH(bool, Prescan);
        const auto Prefix = QString("rename-move-%1-%2").arg(Directory).arg(Prescan);
        QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/target")));
        const auto SourceName = Prefix + "/source";
        if (Directory) QVERIFY(QDir().mkpath(root_->filePath(SourceName + "/a/b/c")));
        QVERIFY(write(SourceName + (Directory ? "/a/b/c/data.txt" : ""), "identity-preserved"));
        const auto Identity = [&](const QString& Name) {
            const auto Path = QDir::toNativeSeparators(root_->filePath(Name)).toStdWString();
            HANDLE File = CreateFileW(Path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (File == INVALID_HANDLE_VALUE) return QByteArray{};
            FILE_ID_INFO Info{}; const bool Ok = GetFileInformationByHandleEx(File, FileIdInfo, &Info, sizeof(Info)); CloseHandle(File);
            return Ok ? QByteArray(reinterpret_cast<const char*>(&Info), sizeof(Info)) : QByteArray{};
        };
        const auto Before = Identity(SourceName); QVERIFY(!Before.isEmpty());
        const auto Source = writer_->Inspect(at(SourceName), {}); QVERIFY(Source.HasValue() && Source.Value());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Move;
        Request.calculateSizeBefore_ = Prescan; Request.maxDepth_ = 1;
        Request.sources_ = {{*Source.Value(), reader_, writer_}}; Request.destination_ = at(Prefix + "/target"); Request.destinationWriter_ = writer_;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        QElapsedTimer Clock; Clock.start(); const auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get();
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "rename move failed");
        QCOMPARE(Result.items_.size(), std::size_t(1)); QVERIFY(Result.items_.front().sourceRemoved_ && Result.items_.front().destinationCommitted_);
        if (Prescan) QCOMPARE(Result.snapshot_.progress_.phase_, JobPhase::ApplyingNames);
        QCOMPARE(Identity(Prefix + "/target/source"), Before);
        QVERIFY(!QFileInfo::exists(root_->filePath(SourceName)));
        QCOMPARE(read(Prefix + "/target/source" + (Directory ? "/a/b/c/data.txt" : "")), QByteArray("identity-preserved"));
        qInfo() << "Same-volume move, directory=" << Directory << "prescan=" << Prescan << "elapsed ms=" << Clock.elapsed();
    }
    void sameVolumeRenameBeforeMergePlanning()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local volume identity fixture required.");
        const QString From = "rename-before-merge/source", To = "rename-before-merge/target";
        QVERIFY(QDir().mkpath(root_->filePath(From + "/whole/nested")));
        QVERIFY(QDir().mkpath(root_->filePath(From + "/merge")));
        QVERIFY(QDir().mkpath(root_->filePath(To + "/merge")));
        QVERIFY(write(From + "/whole/nested/a", "whole"));
        QVERIFY(write(From + "/merge/b", "replacement"));
        QVERIFY(write(To + "/merge/b", "old"));
        FileOperationRequest Request;
        Request.operation_ = hc::operations::FileOperation::Move;
        Request.calculateSizeBefore_ = true;
        Request.conflict_ = ConflictPolicy::Replace;
        Request.destination_ = at(To); Request.destinationWriter_ = writer_;
        for (const auto Name : {"/whole", "/merge"}) {
            const auto Source = writer_->Inspect(at(From + Name), {});
            QVERIFY(Source.HasValue() && Source.Value());
            Request.sources_.push_back({*Source.Value(), reader_, writer_});
        }
        JobStepContext Context; Context.operation_.fileTransferWorkers_ = 1;
        auto Prepared = PrepareFileOperation(std::move(Request), Context.operation_); QVERIFY(Prepared.HasValue());
        bool EarlyRename = false, Complete = false;
        for (int Index = 0; Index < 200; ++Index) {
            const auto Step = Prepared.Value().task_->Advance(Context);
            QVERIFY2(!Step.error_, Step.error_ ? Step.error_->code_.c_str() : "");
            Context.committing_ = Step.next_ == JobState::Committing;
            if (Step.item_ && Step.item_->sourceRemoved_ && !EarlyRename) {
                QVERIFY(Step.progress_ && !Step.progress_->bytesTotal_);
                QCOMPARE(read(To + "/whole/nested/a"), QByteArray("whole"));
                QCOMPARE(read(To + "/merge/b"), QByteArray("old"));
                EarlyRename = true;
            }
            if (Step.next_ == JobState::Completed) { Complete = true; break; }
        }
        QVERIFY(EarlyRename && Complete);
        QVERIFY(Prepared.Value().task_->Finalize(JobState::Completed).empty());
        QCOMPARE(read(To + "/merge/b"), QByteArray("replacement"));
        QVERIFY(!QFileInfo::exists(root_->filePath(From + "/whole")));
        QVERIFY(!QFileInfo::exists(root_->filePath(From + "/merge")));
    }
    void sameVolumeMoveElevationKeepsRenameAction_data()
    {
        QTest::addColumn<bool>("Directory"); QTest::newRow("file") << false; QTest::newRow("directory") << true;
    }
    void sameVolumeMoveElevationKeepsRenameAction()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local volume fixture required.");
        QFETCH(bool, Directory);
        class DeniedRename final : public IWritableStorage {
        public:
            explicit DeniedRename(std::shared_ptr<IWritableStorage> Inner) : inner_(std::move(Inner)) {}
            ProviderId Id() const override { return inner_->Id(); }
            Result<SupportDecision> Supports(Mutation Kind, Locator At, OperationContext Context) override { return inner_->Supports(Kind, At, Context); }
            Result<std::optional<EntrySnapshot>> Inspect(Locator At, OperationContext Context) override { return inner_->Inspect(At, Context); }
            Result<std::unique_ptr<IWriteSession>> BeginWrite(Locator At, DestinationExpectation Expected, OperationContext Context) override { return inner_->BeginWrite(At, Expected, Context); }
            Result<Unit> MakeDirectory(Locator At, OperationContext Context) override { return inner_->MakeDirectory(At, Context); }
            Result<Unit> Remove(EntrySnapshot Entry, OperationContext Context) override { return inner_->Remove(Entry, Context); }
            Result<bool> CanRenameTo(Locator From, Locator To, OperationContext Context) override { return inner_->CanRenameTo(From, To, Context); }
            Result<Unit> Rename(EntrySnapshot, Locator, OperationContext) override { return Error{ErrorCategory::AccessDenied, "injected-rename-denied"}; }
        private: std::shared_ptr<IWritableStorage> inner_;
        };
        class Approval final : public IFileElevationService {
        public:
            bool CanExecute(const FileElevationRequest& Request) const override { action_ = Request.action_; return false; }
            Result<std::unique_ptr<IFileElevationSession>> Begin(FileElevationRequest, OperationContext) override { return Error{ErrorCategory::Unsupported, "unexpected-helper"}; }
            mutable std::optional<FileElevationAction> action_;
        };
        const auto Prefix = QString("rename-elevation-%1").arg(Directory);
        QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/target")));
        if (Directory) QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/source")));
        QVERIFY(write(Prefix + "/source" + (Directory ? "/payload" : ""), "keep source"));
        const auto Source = writer_->Inspect(at(Prefix + "/source"), {}); QVERIFY(Source.HasValue() && Source.Value());
        const auto Service = std::make_shared<Approval>(); FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Move;
        Request.sources_ = {{*Source.Value(), reader_, std::make_shared<DeniedRename>(writer_)}};
        Request.destination_ = at(Prefix + "/target"); Request.destinationWriter_ = writer_; Request.elevation_ = Service;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        const auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(Started.Value().completion_.get().snapshot_.state_, JobState::Failed);
        QVERIFY(Service->action_); QCOMPARE(*Service->action_, FileElevationAction::Rename);
        QCOMPARE(read(Prefix + "/source" + (Directory ? "/payload" : "")), QByteArray("keep source"));
        QVERIFY(!QFileInfo::exists(root_->filePath(Prefix + "/target/source")));
    }
    void flattenedFilteredExtraction_data()
    {
        QTest::addColumn<bool>("Paths"); QTest::addColumn<bool>("Prescan");
        QTest::newRow("paths") << true << true;
        QTest::newRow("flat") << false << true;
        QTest::newRow("paths-stream") << true << false;
        QTest::newRow("flat-stream") << false << false;
    }
    void flattenedFilteredExtraction()
    {
        QFETCH(bool, Paths); QFETCH(bool, Prescan);
        const auto Prefix = QString("extract-paths-%1-%2").arg(Paths).arg(Prescan);
        QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/input/sub/deep")));
        QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/output")));
        QVERIFY(write(Prefix + "/input/sub/deep/a.txt", "text")); QVERIFY(write(Prefix + "/input/sub/README", "no extension"));
        QVERIFY(write(Prefix + "/input/sub/b.bin", "excluded"));
        const auto Source = writer_->Inspect(at(Prefix + "/input"), {}); QVERIFY(Source.HasValue() && Source.Value());
        FileOperationRequest Request; Request.sources_ = {{*Source.Value(), reader_, {}}};
        Request.destination_ = at(Prefix + "/output"); Request.destinationWriter_ = writer_;
        Request.calculateSizeBefore_ = Prescan; Request.preservePaths_ = Paths; Request.includePattern_ = "*.txt;README";
        const auto Base = Prefix + "/output/" + (Paths ? "input/sub/" : "");
        QVERIFY(QDir().mkpath(root_->filePath(Base)));
        QVERIFY(write(Base + "README", "existing"));
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
        const auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue());
        const auto Snapshot = [&] { return Scheduler.Snapshot(Started.Value().id_).Value(); };
        QTRY_COMPARE(Snapshot().state_, JobState::WaitingForUser);
        FileOperationRequest Rename; Rename.operation_ = hc::operations::FileOperation::Rename;
        Rename.destinationWriter_ = writer_;
        QVERIFY(write(Base + "untouched", "other file"));
        const auto Sibling = writer_->Inspect(at(Base + "untouched"), {});
        QVERIFY(Sibling.HasValue() && Sibling.Value());
        Rename.sources_ = {{*Sibling.Value(), reader_, writer_}};
        Rename.destination_ = at(Base + "b.bin");
        auto Independent = SubmitFileOperation(Scheduler, Rename);
        QVERIFY(Independent.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Independent.Value().id_).Value().state_, JobState::Completed);
        QCOMPARE(read(Base + "b.bin"), QByteArray("other file"));
        const auto Excluded = writer_->Inspect(at(Base + "b.bin"), {});
        QVERIFY(Excluded.HasValue() && Excluded.Value());
        Rename.sources_ = {{*Excluded.Value(), reader_, writer_}};
        Rename.destination_ = at(Base + "README");
        auto Overlap = SubmitFileOperation(Scheduler, Rename);
        QVERIFY(Overlap.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Overlap.Value().id_).Value().wait_.jobId_, Started.Value().id_);
        QVERIFY(Scheduler.Cancel(Overlap.Value().id_).HasValue());
        QVERIFY(Scheduler.Reply(Started.Value().id_, {Snapshot().interaction_->id_, InteractionChoice::Replace}).HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get();
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "filtered extraction failed");
        QCOMPARE(read(Prefix + "/output/" + (Paths ? "input/sub/deep/" : "") + "a.txt"), QByteArray("text"));
        QCOMPARE(read(Prefix + "/output/" + (Paths ? "input/sub/" : "") + "README"), QByteArray("no extension"));
        QCOMPARE(read(Base + "b.bin"), QByteArray("other file"));
        QCOMPARE(QFileInfo::exists(root_->filePath(Prefix + "/output/input")), Paths);
        QCOMPARE(read(Prefix + "/input/sub/b.bin"), QByteArray("excluded"));
    }
    void nestedDirectoryPlanAndNamedMove()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::MakeDirectory; Request.createParents_ = true;
        Request.destination_ = at("r6-parent/inner/final"); Request.destinationWriter_ = writer_;
        auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get(); QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "nested mkdir failed");
        QVERIFY(QFileInfo(root_->filePath("r6-parent/inner/final")).isDir()); QCOMPARE(Result.snapshot_.completedItems_, 3ULL); QCOMPARE(Result.snapshot_.progress_.plannedItems_.value_or(0), 3ULL);
        Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(Started.Value().completion_.get().snapshot_.state_, JobState::Completed);
        QVERIFY(write("r6-parent/block", "keep")); Request.destination_ = at("r6-parent/block/child"); Started = SubmitFileOperation(Scheduler, Request);
        QVERIFY(Started.HasValue()); QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(Started.Value().completion_.get().snapshot_.state_, JobState::Failed); QCOMPARE(read("r6-parent/block"), QByteArray("keep"));
        QVERIFY(write("r6-move.txt", "move payload")); const auto Entry = writer_->Inspect(at("r6-move.txt"), {}); QVERIFY(Entry.HasValue() && Entry.Value());
        Request.operation_ = hc::operations::FileOperation::Move; Request.sources_ = {{*Entry.Value(), reader_, writer_}}; Request.destination_ = at("r6-destination/new"); Request.destinationName_ = "renamed.txt";
        Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto Moved = Started.Value().completion_.get(); QVERIFY2(Moved.snapshot_.state_ == JobState::Completed, Moved.snapshot_.error_ ? Moved.snapshot_.error_->code_.c_str() : "named move failed");
        QVERIFY(!QFileInfo::exists(root_->filePath("r6-move.txt"))); QCOMPARE(read("r6-destination/new/renamed.txt"), QByteArray("move payload"));
        Request.destinationName_ = "../escape"; QVERIFY(!PrepareFileOperation(Request).HasValue());
    }
    void parentCreatedByAnotherJobIsReused()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        FileOperationRequest Request;
        Request.operation_ = hc::operations::FileOperation::MakeDirectory;
        Request.createParents_ = true;
        Request.destination_ = at("shared-parent/child");
        Request.destinationWriter_ = std::make_shared<FailedRemoveWriter>(writer_, WriteFault::ParentCreated);
        auto Started = SubmitFileOperation(Scheduler, Request);
        QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get();
        QCOMPARE(Result.snapshot_.state_, JobState::Completed);
        QCOMPARE(Result.snapshot_.completedItems_, 1ULL);
        QCOMPARE(Result.snapshot_.skippedItems_, 1ULL);
        QVERIFY(QFileInfo(root_->filePath("shared-parent/child")).isDir());
    }
    void partialDirectoryFailureAndCancel()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); FileOperationRequest Request;
        Request.operation_ = hc::operations::FileOperation::MakeDirectory; Request.createParents_ = true;
        Request.destination_ = at("r6-partial/inner/final"); Request.destinationWriter_ = std::make_shared<FailedRemoveWriter>(writer_, WriteFault::Directory);
        auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get(); QCOMPARE(Result.snapshot_.state_, JobState::Failed); QCOMPARE(Result.snapshot_.completedItems_, 1ULL);
        QVERIFY(QFileInfo(root_->filePath("r6-partial")).isDir()); QVERIFY(!QFileInfo::exists(root_->filePath("r6-partial/inner")));
        Request.destination_ = at("r6-cancel/inner/final"); Request.destinationWriter_ = writer_; const auto Prepared = PrepareFileOperation(Request); QVERIFY(Prepared.HasValue());
        auto& Task = *Prepared.Value().task_; std::stop_source Stop; JobStepContext Context; Context.operation_.stopToken_ = Stop.get_token();
        bool Created = false;
        for (int I = 0; I < 20; ++I) { const auto Step = Task.Advance(Context); Context.committing_ = Step.next_ == JobState::Committing;
            if (Step.item_) { Created = true; Stop.request_stop(); break; } }
        QVERIFY(Created); const auto Cancel = Task.Advance(Context); QVERIFY(Cancel.error_); QCOMPARE(Cancel.error_->category_, ErrorCategory::Cancelled);
        QVERIFY(Task.Finalize(JobState::Cancelled).empty()); QVERIFY(QFileInfo(root_->filePath("r6-cancel")).isDir()); QVERIFY(!QFileInfo::exists(root_->filePath("r6-cancel/inner")));
    }
    void readonlyDeletePoliciesAndCancellation()
    {
        QVERIFY(write("r6-readonly-a.txt", "a")); QVERIFY(write("r6-readonly-b.txt", "b"));
        const auto A = root_->filePath("r6-readonly-a.txt"), B = root_->filePath("r6-readonly-b.txt");
        QVERIFY(SetFileAttributesW(A.toStdWString().c_str(), FILE_ATTRIBUTE_READONLY)); QVERIFY(SetFileAttributesW(B.toStdWString().c_str(), FILE_ATTRIBUTE_READONLY));
        const auto Clean = qScopeGuard([&] { SetFileAttributesW(A.toStdWString().c_str(), FILE_ATTRIBUTE_NORMAL); SetFileAttributesW(B.toStdWString().c_str(), FILE_ATTRIBUTE_NORMAL); });
        const auto EA = writer_->Inspect(at("r6-readonly-a.txt"), {}), EB = writer_->Inspect(at("r6-readonly-b.txt"), {}); QVERIFY(EA.HasValue() && EA.Value() && EB.HasValue() && EB.Value());
        QVERIFY(!writer_->Remove(*EA.Value(), {}).HasValue());
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete; Request.confirmDelete_ = false;
        Request.sources_ = {{*EA.Value(), reader_, writer_}, {*EB.Value(), reader_, writer_}}; Request.readOnly_ = ReadOnlyPolicy::Skip;
        auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(Started.Value().completion_.get().snapshot_.skippedItems_, 2ULL); QVERIFY(QFileInfo::exists(A) && QFileInfo::exists(B));
        Request.readOnly_ = ReadOnlyPolicy::Ask; Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Started.Value().id_).Value().state_, JobState::WaitingForUser); QVERIFY(Scheduler.Cancel(Started.Value().id_).HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready); QCOMPARE(Started.Value().completion_.get().snapshot_.state_, JobState::Cancelled); QVERIFY(QFileInfo::exists(A) && QFileInfo::exists(B));
        Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); QTRY_COMPARE(Scheduler.Snapshot(Started.Value().id_).Value().state_, JobState::WaitingForUser);
        const auto Question = *Scheduler.Snapshot(Started.Value().id_).Value().interaction_; QCOMPARE(Question.kind_, InteractionKind::ReadOnlyRemoval);
        QVERIFY(Scheduler.Reply(Started.Value().id_, {Question.id_, InteractionChoice::ConfirmAll}).HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready); const auto Removed = Started.Value().completion_.get();
        QVERIFY2(Removed.snapshot_.state_ == JobState::Completed, Removed.snapshot_.error_ ? Removed.snapshot_.error_->code_.c_str() : "readonly deletion failed"); QVERIFY(!QFileInfo::exists(A) && !QFileInfo::exists(B));
    }
    void operationalErrorsOfferElevation_data()
    {
        QTest::addColumn<int>("Category"); QTest::addColumn<QString>("Code");
        QTest::newRow("unsupported") << int(ErrorCategory::Unsupported) << QString("injected-unsupported");
        QTest::newRow("unavailable") << int(ErrorCategory::Unavailable) << QString("injected-unavailable");
        QTest::newRow("stale") << int(ErrorCategory::StaleRevision) << QString("injected-stale");
        QTest::newRow("in-use") << int(ErrorCategory::Unavailable) << QString("win32:32");
    }
    void operationalErrorsOfferElevation()
    {
        if (kind_ != LocatorKind::Local) QSKIP("The administrator helper operates on local paths");
        QFETCH(int, Category); QFETCH(QString, Code);
        QVERIFY(write("manual-elevation.txt", "payload"));
        const auto Source = writer_->Inspect(at("manual-elevation.txt"), {}); QVERIFY(Source.HasValue() && Source.Value());
        auto Fault = std::make_shared<FailedRemoveWriter>(writer_); Fault->SetRemovalError({ErrorCategory(Category), Code.toStdString()});
        auto Elevation = std::make_shared<FixtureElevationService>(reader_, writer_);
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete; Request.confirmDelete_ = false;
        Request.fileLockInteractions_ = true; Request.elevation_ = Elevation; Request.sources_ = {{*Source.Value(), reader_, Fault}};
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Job = SubmitFileOperation(Scheduler, Request); QVERIFY(Job.HasValue());
        int Questions = 0; std::string Unexpected;
        const auto Done = runJob(Scheduler, Job.Value(), [&](const InteractionRequest& Query) {
            ++Questions;
            if (std::ranges::find(Query.choices_, InteractionChoice::Elevate) != Query.choices_.end()) return InteractionChoice::Elevate;
            Unexpected = Query.reason_; return InteractionChoice::Cancel;
        });
        QVERIFY2(Unexpected.empty(), Unexpected.c_str());
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "manual elevation failed");
        QCOMPARE(Questions, 1); QCOMPARE(Elevation->Requests().size(), size_t(1)); QVERIFY(!QFileInfo::exists(root_->filePath("manual-elevation.txt")));
    }
    void gitReadonlyConfirmAll()
    {
        const QString Name = "readonly-git/.git";
        QVERIFY(QDir().mkpath(root_->filePath(Name + "/objects/ab")));
        for (int Index = 0; Index < 3; ++Index) {
            const auto File = Name + "/objects/ab/hash" + QString::number(Index);
            QVERIFY(write(File, "git object"));
            QVERIFY(SetFileAttributesW(QDir::toNativeSeparators(root_->filePath(File)).toStdWString().c_str(), FILE_ATTRIBUTE_READONLY));
        }
        auto Source = writer_->Inspect(at(Name), {}); QVERIFY(Source.HasValue() && Source.Value());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete;
        Request.confirmDelete_ = false; Request.fileLockInteractions_ = true; Request.sources_ = {{*Source.Value(), reader_, writer_}};
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Job = SubmitFileOperation(Scheduler, Request); QVERIFY(Job.HasValue());
        int Questions = 0; std::string Unexpected;
        const auto Done = runJob(Scheduler, Job.Value(), [&](const InteractionRequest& Query) {
            if (Query.kind_ == InteractionKind::ReadOnlyRemoval) { ++Questions; return InteractionChoice::ConfirmAll; }
            Unexpected = Query.reason_; return InteractionChoice::Cancel;
        });
        QVERIFY2(Unexpected.empty(), Unexpected.c_str());
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "readonly git deletion failed");
        QCOMPARE(Questions, 1); QVERIFY(!QFileInfo::exists(root_->filePath(Name)));
    }
    void streamedMoveTotals_data()
    {
        QTest::addColumn<bool>("Manifest"); QTest::addColumn<bool>("Move");
        QTest::newRow("direct") << false << true; QTest::newRow("selection") << true << true;
        QTest::newRow("copy-direct") << false << false; QTest::newRow("copy-selection") << true << false;
    }
    void streamedMoveTotals()
    {
        QFETCH(bool, Manifest); QFETCH(bool, Move);
        const auto From = QString("move-totals-source-%1-%2").arg(Manifest).arg(Move), To = QString("move-totals-destination-%1-%2").arg(Manifest).arg(Move);
        QVERIFY(QDir().mkpath(root_->filePath(From + "/sub")));
        QVERIFY(QDir().mkpath(root_->filePath(To)));
        QVERIFY(write(From + "/sub/a.bin", QByteArray(128 * 1024, 'a')));
        QVERIFY(write(From + "/b.bin", QByteArray(256 * 1024, 'b')));
        const auto Source = reader_->Resolve(at(From), {}).get(); QVERIFY(Source.HasValue());
        FileOperationRequest Request; Request.operation_ = Move ? hc::operations::FileOperation::Move : hc::operations::FileOperation::Copy; Request.calculateSizeBefore_ = true;
        Request.sources_ = {{Source.Value(), reader_, writer_}}; Request.destination_ = at(To); Request.destinationWriter_ = writer_;
        if (Manifest) {
            auto Selection = std::make_shared<CopySelection>(); Selection->reader_ = reader_; Selection->entries_ = {Source.Value()};
            Request.selection_ = Selection; Request.selectionRoot_ = {kind_, QDir::toNativeSeparators(root_->path()).toStdString()}; Request.selectionWriter_ = writer_; Request.sources_.clear();
        }
        OperationContext Context; Context.fileTransferWorkers_ = 1;
        const auto Prepared = PrepareFileOperation(Request, Context); QVERIFY(Prepared.HasValue());
        JobStepContext StepContext; StepContext.operation_ = Context; bool SawTotal = false, Complete = false;
        for (int StepIndex = 0; StepIndex < 200; ++StepIndex) {
            const auto Step = Prepared.Value().task_->Advance(StepContext); StepContext.committing_ = Step.next_ == JobState::Committing;
            QVERIFY2(!Step.error_, Step.error_ ? Step.error_->code_.c_str() : "");
            if (Step.progress_ && Step.progress_->bytesTotal_ && *Step.progress_->bytesTotal_ == 384 * 1024) SawTotal = true;
            if (Step.next_ == JobState::Completed) { Complete = true; break; }
        }
        QVERIFY(Complete); if (kind_ == LocatorKind::Smb || !Move) QVERIFY(SawTotal);
        QVERIFY(Prepared.Value().task_->Finalize(JobState::Completed).empty());
        QCOMPARE(read(To + '/' + From + "/sub/a.bin"), QByteArray(128 * 1024, 'a'));
        QCOMPARE(QFileInfo::exists(root_->filePath(From + "/sub/a.bin")), !Move);
    }
    void recycleAndShellRestore()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Recycle is local fixed volume only");
        using Microsoft::WRL::ComPtr;
        const auto Com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); QVERIFY(SUCCEEDED(Com)); const auto Apartment = qScopeGuard([] { CoUninitialize(); });
        const auto Name = "r6-recycle-" + QUuid::createUuid().toString(QUuid::Id128) + ".txt"; QVERIFY(write(Name, "recycle payload"));
        const auto Entry = writer_->Inspect(at(Name), {}); QVERIFY(Entry.HasValue() && Entry.Value());
        std::stop_source Stop; Stop.request_stop(); OperationContext Cancelled; Cancelled.stopToken_ = Stop.get_token(); QVERIFY(!writer_->Recycle(*Entry.Value(), Cancelled).HasValue()); QVERIFY(QFileInfo::exists(root_->filePath(Name)));
        const auto Recycled = writer_->Recycle(*Entry.Value(), {}); QVERIFY2(Recycled.HasValue(), Recycled.HasValue() ? "" : Recycled.Failure().code_.c_str());
        QVERIFY(!QFileInfo::exists(root_->filePath(Name))); QVERIFY(QFileInfo::exists(QString::fromStdString(Recycled.Value().destination_.root_)));
        ComPtr<IShellItem> Item, Parent, Destination, Restored; ComPtr<ITransferSource> Transfer;
        auto Hr = SHCreateItemFromParsingName(QString::fromStdString(Recycled.Value().destination_.root_).toStdWString().c_str(), nullptr, IID_PPV_ARGS(&Item));
        if (SUCCEEDED(Hr)) Hr = Item->GetParent(&Parent); if (SUCCEEDED(Hr)) Hr = Parent->BindToHandler(nullptr, BHID_Transfer, IID_PPV_ARGS(&Transfer));
        if (SUCCEEDED(Hr)) Hr = SHCreateItemFromParsingName(QDir::toNativeSeparators(root_->path()).toStdWString().c_str(), nullptr, IID_PPV_ARGS(&Destination));
        if (SUCCEEDED(Hr)) Hr = Transfer->MoveItem(Item.Get(), Destination.Get(), Name.toStdWString().c_str(), TSF_NORMAL, &Restored);
        QVERIFY2(SUCCEEDED(Hr), qPrintable(QString("Shell restore HRESULT %1").arg(quint32(Hr), 8, 16, QLatin1Char('0')))); QCOMPARE(read(Name), QByteArray("recycle payload"));
    }
    void streamingBeginsBeforeWholeTreeScan()
    {
        class CountingProvider final : public IStorageProvider {
        public:
            explicit CountingProvider(std::shared_ptr<IStorageProvider> Reader) : reader_(std::move(Reader)) {}
            ProviderId Id() const override { return reader_->Id(); }
            Task<SupportDecision> Supports(Operation Op, OperationContext Context) override { return reader_->Supports(Op, Context); }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext Context) override { ++enumerations_; return reader_->Enumerate(At, Context); }
            Task<EntrySnapshot> Stat(ResourceId Id, OperationContext Context) override { return reader_->Stat(Id, Context); }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Id, OperationContext Context) override { return reader_->OpenRead(Id, Context); }
            int enumerations_ = 0;
        private:
            std::shared_ptr<IStorageProvider> reader_;
        };
        QVERIFY(writer_->MakeDirectory(at("scan-source"), {}).HasValue());
        QVERIFY(writer_->MakeDirectory(at("scan-source/nested"), {}).HasValue());
        QVERIFY(write("scan-source/nested/payload", "payload"));
        const auto Source = writer_->Inspect(at("scan-source"), {}); QVERIFY(Source.HasValue() && Source.Value());
        for (const bool Prescan : {true, false}) {
            const auto Destination = Prescan ? QString("scan-eager") : QString("scan-stream");
            QVERIFY(writer_->MakeDirectory(at(Destination), {}).HasValue());
            auto Reader = std::make_shared<CountingProvider>(reader_);
            FileOperationRequest Request; Request.calculateSizeBefore_ = Prescan;
            Request.sources_ = {{*Source.Value(), Reader, {}}}; Request.destination_ = at(Destination); Request.destinationWriter_ = writer_;
            auto Prepared = PrepareFileOperation(Request); QVERIFY(Prepared.HasValue());
            bool Created = false; JobStepContext Context; Context.jobId_ = "scan-test"; Context.committing_ = true;
            for (int StepIndex = 0; StepIndex < 100 && !Created; ++StepIndex) {
                const auto Step = Prepared.Value().task_->Advance(Context);
                QVERIFY2(Step.next_ != JobState::Failed, Step.error_ ? Step.error_->code_.c_str() : "unexpected failure");
                Created = QFileInfo::exists(root_->filePath(Destination + "/scan-source"));
            }
            QVERIFY(Created); QCOMPARE(Reader->enumerations_, Prescan ? 2 : 1);
            QVERIFY(Prepared.Value().task_->Finalize(JobState::Cancelled).empty());
        }
    }
    void localMutationScopeKeepsAncestorsAndReleasesDirectories()
    {
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        const auto Folder = Directory.filePath("pinned"); QVERIFY(QDir().mkdir(Folder));
        for (const auto Name : {"first", "second"}) {
            QFile File(QDir(Folder).filePath(Name)); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write("data"), qint64(4));
        }
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        OperationContext Context; Context.mutationScope_ = Writer->CreateMutationScope(); QVERIFY(Context.mutationScope_);
        auto First = Reader->Resolve({LocatorKind::Local, QDir(Folder).filePath("first").toStdString()}, {}).get(); QVERIFY(First.HasValue());
        QVERIFY(Writer->Remove(First.Value(), Context).HasValue());
        const auto From = QDir::toNativeSeparators(Folder).toStdWString();
        const auto To = QDir::toNativeSeparators(Directory.filePath("renamed")).toStdWString();
        QVERIFY(!MoveFileW(From.c_str(), To.c_str())); // the cached parent cannot be replaced
        const auto Sibling = QDir::toNativeSeparators(QDir(Folder).filePath("second")).toStdWString();
        const auto RenamedSibling = QDir::toNativeSeparators(QDir(Folder).filePath("sibling")).toStdWString();
        QVERIFY(MoveFileW(Sibling.c_str(), RenamedSibling.c_str()));
        QVERIFY(MoveFileW(RenamedSibling.c_str(), Sibling.c_str()));
        auto Second = Reader->Resolve({LocatorKind::Local, QDir(Folder).filePath("second").toStdString()}, {}).get(); QVERIFY(Second.HasValue());
        QVERIFY(Writer->Remove(Second.Value(), Context).HasValue());
        auto Parent = Reader->Resolve({LocatorKind::Local, Folder.toStdString()}, {}).get(); QVERIFY(Parent.HasValue());
        const auto Renamed = Writer->Rename(Parent.Value(), {LocatorKind::Local, Directory.filePath("renamed").toStdString()}, Context);
        QVERIFY2(Renamed.HasValue(), Renamed.HasValue() ? "" : Renamed.Failure().code_.c_str());
        Parent = Reader->Resolve({LocatorKind::Local, Directory.filePath("renamed").toStdString()}, {}).get(); QVERIFY(Parent.HasValue());
        QVERIFY(Writer->Remove(Parent.Value(), Context).HasValue());
        Context.mutationScope_->Clear();
        QVERIFY(!QFileInfo::exists(Folder)); QVERIFY(!QFileInfo::exists(Directory.filePath("renamed")));
    }
    void freshMutationMetadataStillRejectsReplacement()
    {
        // A selected entry keeps its revision check. Descendants of a selected
        // folder are removed as listed (treeRemoval* tests).
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        const auto Folder = Directory.filePath("source"); QVERIFY(QDir().mkdir(Folder));
        const auto Path = QDir(Folder).filePath("file");
        { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write("old"), qint64(3)); }
        auto Reader = MakeNativeReadProvider(LocatorKind::Local); auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        auto Source = Reader->Resolve({LocatorKind::Local, Path.toStdString()}, {}).get(); QVERIFY(Source.HasValue());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete; Request.confirmDelete_ = false;
        Request.sources_ = {{Source.Value(), Reader, Writer}};
        auto Prepared = PrepareFileOperation(Request); QVERIFY(Prepared.HasValue());
        JobStepContext Context; Context.committing_ = true;
        bool Replaced = false, Rejected = false;
        for (int Advance = 0; Advance < 100; ++Advance) {
            auto Step = Prepared.Value().task_->Advance(Context);
            if (!Replaced && Step.progress_ && Step.progress_->currentItem_ == "file") {
                if (!QFile::rename(Path, Path + ".original")) {
                    const auto Native = QDir::toNativeSeparators(Path).toStdWString();
                    const auto WriteHandle = CreateFileW(Native.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                    QVERIFY(WriteHandle == INVALID_HANDLE_VALUE); QCOMPARE(GetLastError(), DWORD(ERROR_SHARING_VIOLATION));
                    // Prepared native deletion keeps the captured object pinned.
                    // Cancellation must release it without deleting the source.
                    QVERIFY(Prepared.Value().task_->Finalize(JobState::Cancelled).empty());
                    QVERIFY(QFile::rename(Path, Path + ".original"));
                    QVERIFY(QFile::rename(Path + ".original", Path));
                    return;
                }
                QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write("new"), qint64(3)); File.close();
                Replaced = true;
            }
            if (Step.error_ && Step.error_->category_ == ErrorCategory::StaleRevision) Rejected = true;
            if (IsTerminal(Step.next_)) break;
        }
        QVERIFY(Replaced); QVERIFY(Rejected); QVERIFY(QFileInfo::exists(Path));
        QVERIFY(Prepared.Value().task_->Finalize(JobState::Failed).empty());
    }
    void preparedDeletionDetectsMetadataEdits()
    {
        // Selected entries only; see freshMutationMetadataStillRejectsReplacement.
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        const auto Folder = Directory.filePath("source"); QVERIFY(QDir().mkdir(Folder));
        const auto Path = QDir(Folder).filePath("file");
        { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write("data"), qint64(4)); }
        auto Reader = MakeNativeReadProvider(LocatorKind::Local); auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        auto Source = Reader->Resolve({LocatorKind::Local, Path.toStdString()}, {}).get(); QVERIFY(Source.HasValue());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete; Request.confirmDelete_ = false;
        Request.sources_ = {{Source.Value(), Reader, Writer}};
        auto Prepared = PrepareFileOperation(Request); QVERIFY(Prepared.HasValue());
        JobStepContext Context; Context.committing_ = true; bool Changed = false, Rejected = false;
        for (int Advance = 0; Advance < 100; ++Advance) {
            auto Step = Prepared.Value().task_->Advance(Context);
            if (!Changed && Step.progress_ && Step.progress_->currentItem_ == "file") {
                const auto Native = QDir::toNativeSeparators(Path).toStdWString();
                const auto Handle = CreateFileW(Native.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (Handle == INVALID_HANDLE_VALUE) {
                    QCOMPARE(GetLastError(), DWORD(ERROR_SHARING_VIOLATION));
                    QVERIFY(Prepared.Value().task_->Finalize(JobState::Cancelled).empty()); return;
                }
                FILETIME Time{}; GetSystemTimeAsFileTime(&Time);
                ULARGE_INTEGER Future{}; Future.HighPart = Time.dwHighDateTime; Future.LowPart = Time.dwLowDateTime; Future.QuadPart += 10000000;
                Time.dwHighDateTime = Future.HighPart; Time.dwLowDateTime = Future.LowPart;
                const auto Written = SetFileTime(Handle, nullptr, nullptr, &Time); CloseHandle(Handle); QVERIFY(Written);
                Changed = true;
            }
            if (Step.error_ && Step.error_->category_ == ErrorCategory::StaleRevision) Rejected = true;
            if (IsTerminal(Step.next_)) break;
        }
        QVERIFY(Changed); QVERIFY(Rejected); QVERIFY(QFileInfo::exists(Path));
        QVERIFY(Prepared.Value().task_->Finalize(JobState::Failed).empty());
    }
    void preparedDeletionHonorsReadonlyApproval()
    {
        // Readonly inside a selected folder: treeRemovalAsksForReadonlyAndLinks.
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        const auto Folder = Directory.filePath("source"); QVERIFY(QDir().mkdir(Folder));
        const auto Path = QDir(Folder).filePath("file");
        { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write("data"), qint64(4)); }
        auto Reader = MakeNativeReadProvider(LocatorKind::Local); auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        auto Source = Reader->Resolve({LocatorKind::Local, Path.toStdString()}, {}).get(); QVERIFY(Source.HasValue());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete; Request.confirmDelete_ = false;
        Request.readOnly_ = ReadOnlyPolicy::Allow; Request.sources_ = {{Source.Value(), Reader, Writer}};
        auto Prepared = PrepareFileOperation(Request); QVERIFY(Prepared.HasValue());
        JobStepContext Context; Context.committing_ = true; bool Changed = false, Completed = false;
        for (int Advance = 0; Advance < 100; ++Advance) {
            auto Step = Prepared.Value().task_->Advance(Context);
            if (!Changed && Step.progress_ && Step.progress_->currentItem_ == "file") {
                const auto Native = QDir::toNativeSeparators(Path).toStdWString();
                QVERIFY(SetFileAttributesW(Native.c_str(), FILE_ATTRIBUTE_READONLY)); Changed = true;
            }
            if (IsTerminal(Step.next_)) { Completed = Step.next_ == JobState::Completed; break; }
        }
        QVERIFY(Changed); QVERIFY(Completed); QVERIFY(!QFileInfo::exists(Path));
        QVERIFY(Prepared.Value().task_->Finalize(JobState::Completed).empty());
    }
    void directoryRemovalKeepsUnrelatedCachedParents()
    {
        QTemporaryDir Directory; QVERIFY(Directory.isValid());
        auto Reader = MakeNativeReadProvider(LocatorKind::Local); auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
        OperationContext Context; Context.mutationScope_ = Writer->CreateMutationScope();
        for (const auto Name : {"first", "second"}) {
            const auto Folder = Directory.filePath(Name); QVERIFY(QDir().mkdir(Folder));
            const auto Path = QDir(Folder).filePath("file");
            { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write("data"), qint64(4)); }
            auto Entry = Reader->Resolve({LocatorKind::Local, Path.toStdString()}, {}).get(); QVERIFY(Entry.HasValue());
            QVERIFY(Writer->Remove(Entry.Value(), Context).HasValue());
        }
        auto First = Reader->Resolve({LocatorKind::Local, Directory.filePath("first").toStdString()}, {}).get(); QVERIFY(First.HasValue());
        QVERIFY(Writer->Remove(First.Value(), Context).HasValue());
        const auto From = QDir::toNativeSeparators(Directory.filePath("second")).toStdWString();
        const auto To = QDir::toNativeSeparators(Directory.filePath("renamed")).toStdWString();
        QVERIFY(!MoveFileW(From.c_str(), To.c_str())); // the unrelated cache entry remains pinned
        Context.mutationScope_->Clear(); QVERIFY(MoveFileW(From.c_str(), To.c_str()));
    }
    void deleteWhileListing_data()
    {
        QTest::addColumn<bool>("Streaming"); QTest::addColumn<bool>("Prescan"); QTest::addColumn<bool>("Cancel");
        for (const bool Streaming : {false, true}) for (const bool Prescan : {false, true}) for (const bool Cancel : {false, true})
            QTest::newRow(qPrintable(QString("stream-%1-size-%2-cancel-%3").arg(Streaming).arg(Prescan).arg(Cancel))) << Streaming << Prescan << Cancel;
    }
    void deleteWhileListing()
    {
        QFETCH(bool, Streaming); QFETCH(bool, Prescan); QFETCH(bool, Cancel);
        struct Probe { int opened_ = 0, exhausted_ = 0, alive_ = 0; };
        class Cursor final : public IEntryCursor {
        public:
            Cursor(std::unique_ptr<IEntryCursor> Inner, std::shared_ptr<Probe> Probe) : inner_(std::move(Inner)), probe_(std::move(Probe)) { ++probe_->opened_; ++probe_->alive_; }
            ~Cursor() override { --probe_->alive_; }
            Task<EntryPage> Next(size_t Count, OperationContext Context) override {
                return std::async(std::launch::deferred, [this, Count, Context]() -> Result<EntryPage> {
                    auto Page = inner_->Next(Count, Context).get();
                    if (Page.HasValue() && Page.Value().end_ && !ended_) { ended_ = true; ++probe_->exhausted_; }
                    return Page;
                });
            }
        private: std::unique_ptr<IEntryCursor> inner_; std::shared_ptr<Probe> probe_; bool ended_ = false;
        };
        class Provider final : public IStorageProvider {
        public:
            Provider(std::shared_ptr<IStorageProvider> Inner, std::shared_ptr<Probe> Probe) : inner_(std::move(Inner)), probe_(std::move(Probe)) {}
            ProviderId Id() const override { return inner_->Id(); }
            Task<SupportDecision> Supports(Operation Op, OperationContext C) override { return inner_->Supports(Op, C); }
            Task<EntrySnapshot> Stat(ResourceId Id, OperationContext C) override { return inner_->Stat(Id, C); }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Id, OperationContext C) override { return inner_->OpenRead(Id, C); }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext C) override {
                return std::async(std::launch::deferred, [this, At, C]() -> Result<std::unique_ptr<IEntryCursor>> {
                    auto Inner = inner_->Enumerate(At, C).get(); if (!Inner.HasValue()) return Inner.Failure();
                    return std::unique_ptr<IEntryCursor>(new Cursor(std::move(Inner.Value()), probe_));
                });
            }
        private: std::shared_ptr<IStorageProvider> inner_; std::shared_ptr<Probe> probe_;
        };
        const auto Prefix = QString("delete-%1-%2-%3").arg(Streaming).arg(Prescan).arg(Cancel);
        QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/nested")));
        for (const auto* Name : {"a", "b", "nested/c"}) QVERIFY(write(Prefix + "/" + Name, "payload"));
        auto Source = writer_->Inspect(at(Prefix), {}); QVERIFY(Source.HasValue() && Source.Value());
        auto Probe = std::make_shared<struct Probe>(); auto Reader = std::make_shared<Provider>(reader_, Probe);
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete;
        Request.deleteWhileListing_ = Streaming; Request.calculateSizeBefore_ = Prescan; Request.confirmDelete_ = true;
        Request.sources_ = {{*Source.Value(), Reader, writer_}};
        // Duplicate and ancestor selections are rejected before any mutation.
        auto Duplicate = Request; Duplicate.deleteWhileListing_ = true; Duplicate.sources_.push_back(Duplicate.sources_.front());
        QVERIFY(!PrepareFileOperation(Duplicate).HasValue());
        auto Child = writer_->Inspect(at(Prefix + "/a"), {}); QVERIFY(Child.HasValue() && Child.Value());
        Duplicate.sources_.back() = {*Child.Value(), Reader, writer_}; QVERIFY(!PrepareFileOperation(Duplicate).HasValue());
        auto Prepared = PrepareFileOperation(Request); QVERIFY(Prepared.HasValue());
        JobStepContext Context; Context.jobId_ = "delete-listing"; Context.committing_ = true; Context.operation_.maxPageItems_ = 1;
        std::stop_source Stop; Context.operation_.stopToken_ = Stop.get_token();
        bool Confirmed = false, Removed = false, Completed = false; JobProgress Last;
        for (int I = 0; I < 1000 && !Completed; ++I) {
            auto Step = Prepared.Value().task_->Advance(Context); Context.answer_.reset();
            if (Step.progress_) Last = *Step.progress_;
            if (Step.next_ == JobState::WaitingForUser) {
                QVERIFY(!Confirmed); QCOMPARE(Step.interaction_->kind_, InteractionKind::DeleteConfirmation);
                QVERIFY(QFileInfo::exists(root_->filePath(Prefix + "/a")));
                QVERIFY(QFileInfo::exists(root_->filePath(Prefix + "/nested/c")));
                if (Streaming) QCOMPARE(Probe->opened_, 0);
                Context.answer_ = InteractionAnswer{"", InteractionChoice::Confirm}; Confirmed = true;
            }
            QVERIFY2(Step.next_ != JobState::Failed, Step.error_ ? Step.error_->code_.c_str() : "delete failed");
            if (Step.item_ && Step.item_->sourceRemoved_ && Step.item_->source_ && !Step.item_->source_->directory_ && !Removed) {
                Removed = true; QVERIFY(Confirmed);
                QCOMPARE(Probe->opened_ > Probe->exhausted_, Streaming);
                if (Streaming) QVERIFY(!Last.plannedItems_);
                if (Cancel) {
                    Stop.request_stop(); auto Cancelled = Prepared.Value().task_->Advance(Context);
                    QCOMPARE(Cancelled.next_, JobState::Failed); QCOMPARE(Cancelled.error_->category_, ErrorCategory::Cancelled);
                    QVERIFY(Prepared.Value().task_->Finalize(JobState::Cancelled).empty()); QCOMPARE(Probe->alive_, 0);
                    QCOMPARE(QDir(root_->filePath(Prefix)).entryList(QDir::Files).size() + QDir(root_->filePath(Prefix + "/nested")).entryList(QDir::Files).size(), 2);
                    return;
                }
            }
            Completed = Step.next_ == JobState::Completed;
        }
        QVERIFY(Confirmed && Removed && Completed); QVERIFY(!QFileInfo::exists(root_->filePath(Prefix)));
        QCOMPARE(Last.deletedFiles_.value_or(99), 3ull); QCOMPARE(Last.discoveredFiles_.value_or(99), 3ull);
        QCOMPARE(Last.discoveredItems_.value_or(99), 5ull); QCOMPARE(Last.plannedItems_.value_or(99), 5ull);
        QVERIFY(Prepared.Value().task_->Finalize(JobState::Completed).empty()); QCOMPARE(Probe->alive_, 0);
    }
    void deleteLongPathAndSkipFailures_data()
    {
        QTest::addColumn<bool>("Streaming");
        QTest::newRow("prescan") << false; QTest::newRow("streaming") << true;
    }
    void deleteLongPathAndSkipFailures()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local long path and failure fixture.");
        QFETCH(bool, Streaming);
        for (const int Failure : {0, 1, 2}) {
            const auto Base = QString("delete-recovery-%1-%2").arg(Streaming).arg(Failure);
            QVERIFY(writer_->MakeDirectory(at(Base), {}).HasValue());
            auto Deep = Base;
            for (int I = 0; I < 5; ++I) {
                Deep += "/" + QString(55, QChar('a' + I));
                QVERIFY(writer_->MakeDirectory(at(Deep), {}).HasValue());
            }
            QVERIFY(write(Deep + "/payload.txt", "long path"));
            QVERIFY(write(Base + "/remaining.txt", "remove me"));
            QVERIFY(write(Base + "/problem.txt", "keep me"));
            auto Problem = writer_->Inspect(at(Base + "/problem.txt"), {});
            auto Good = writer_->Inspect(at(Base), {});
            QVERIFY(Problem.HasValue() && Problem.Value()); QVERIFY(Good.HasValue() && Good.Value());
            FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete;
            Request.confirmDelete_ = false; Request.deleteWhileListing_ = Streaming; Request.fileLockInteractions_ = true;
            if (Failure) Request.sources_.push_back({*Problem.Value(), reader_, Failure == 1 ? std::make_shared<FailedRemoveWriter>(writer_) : writer_});
            // Use a separate healthy tree: overlapping source selection is rejected.
            if (Failure) {
                auto Long = writer_->Inspect(at(Base + "/" + QString(55, 'a')), {}); QVERIFY(Long.HasValue() && Long.Value());
                Request.sources_.push_back({*Long.Value(), reader_, writer_});
                auto Remaining = writer_->Inspect(at(Base + "/remaining.txt"), {}); QVERIFY(Remaining.HasValue() && Remaining.Value());
                Request.sources_.push_back({*Remaining.Value(), reader_, writer_});
            } else Request.sources_ = {{*Good.Value(), reader_, writer_}};
            auto Prepared = PrepareFileOperation(Request); QVERIFY(Prepared.HasValue());
            if (Failure == 2) QVERIFY(writer_->Remove(*Problem.Value(), {}).HasValue());
            JobStepContext Context; Context.committing_ = true; Context.operation_.maxPageItems_ = 2;
            bool Completed = false; int Questions = 0, Skipped = 0;
            for (int I = 0; I < 1000 && !Completed; ++I) {
                const auto Step = Prepared.Value().task_->Advance(Context); Context.answer_.reset();
                QVERIFY2(Step.next_ != JobState::Failed, Step.error_ ? Step.error_->code_.c_str() : "delete failed");
                if (Step.interaction_) {
                    ++Questions; QCOMPARE(Step.interaction_->kind_, InteractionKind::RetryFailure);
                    QVERIFY(std::ranges::find(Step.interaction_->choices_, InteractionChoice::SkipAll) != Step.interaction_->choices_.end());
                    Context.answer_ = InteractionAnswer{"", InteractionChoice::SkipAll};
                }
                if (Step.item_ && Step.item_->status_ == ItemOutcome::Status::Skipped) ++Skipped;
                Completed = Step.next_ == JobState::Completed;
            }
            QVERIFY(Completed); QCOMPARE(Questions, Failure ? 1 : 0); QCOMPARE(Skipped, Failure ? 1 : 0);
            auto Payload = writer_->Inspect(at(Deep + "/payload.txt"), {}); QVERIFY(Payload.HasValue() && !Payload.Value());
            QVERIFY(!QFileInfo::exists(root_->filePath(Base + "/remaining.txt")));
            QCOMPARE(QFileInfo::exists(root_->filePath(Base + "/problem.txt")), Failure == 1);
            QVERIFY(Prepared.Value().task_->Finalize(JobState::Completed).empty());
        }
    }
    void deleteDirectoryAfterCreationTimeChange_data()
    {
        QTest::addColumn<bool>("Streaming");
        QTest::newRow("prescan") << false; QTest::newRow("streaming") << true;
    }
    void deleteDirectoryAfterCreationTimeChange()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local deterministic timestamp fixture.");
        QFETCH(bool, Streaming);
        const QString Name = Streaming ? "delete-time-streaming" : "delete-time-prescan";
        QVERIFY(QDir().mkpath(root_->filePath(Name)));
        for (int I = 0; I < 37; ++I) QVERIFY(write(Name + "/" + QString::number(I), "payload"));
        auto Source = writer_->Inspect(at(Name), {}); QVERIFY(Source.HasValue() && Source.Value());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete;
        Request.sources_ = {{*Source.Value(), reader_, writer_}}; Request.confirmDelete_ = false;
        Request.deleteWhileListing_ = Streaming; Request.calculateSizeBefore_ = !Streaming;
        auto Prepared = PrepareFileOperation(Request); QVERIFY(Prepared.HasValue());
        bool Changed = false, Completed = false; JobStepContext Context; Context.committing_ = true;
        const auto FileRemoved = [](const ItemOutcome& Item) { return Item.sourceRemoved_ && Item.source_ && !Item.source_->directory_; };
        for (int I = 0; I < 1000 && !Completed; ++I) {
            const auto Step = Prepared.Value().task_->Advance(Context);
            QVERIFY2(Step.next_ != JobState::Failed, Step.error_ ? Step.error_->code_.c_str() : "delete failed");
            // The local tree engine may finish this small folder in one step;
            // treeRemovalKeepsAncestorsOfDeferredEntries covers its kept root.
            if (!Changed && (Step.item_ ? FileRemoved(*Step.item_) : std::ranges::any_of(Step.items_, FileRemoved))
                && !QFileInfo::exists(root_->filePath(Name))) Changed = true;
            if (!Changed && (Step.item_ ? FileRemoved(*Step.item_) : std::ranges::any_of(Step.items_, FileRemoved))) {
                const auto Native = QDir::toNativeSeparators(root_->filePath(Name)).toStdWString();
                const auto Handle = CreateFileW(Native.c_str(), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
                QVERIFY(Handle != INVALID_HANDLE_VALUE); const auto Close = qScopeGuard([&] { CloseHandle(Handle); });
                BY_HANDLE_FILE_INFORMATION Info{}; QVERIFY(GetFileInformationByHandle(Handle, &Info));
                const auto Ticks = ((std::uint64_t(Info.ftCreationTime.dwHighDateTime) << 32) | Info.ftCreationTime.dwLowDateTime) + 10000000;
                const FILETIME Time{DWORD(Ticks), DWORD(Ticks >> 32)}; QVERIFY(SetFileTime(Handle, &Time, nullptr, nullptr)); Changed = true;
            }
            Completed = Step.next_ == JobState::Completed;
        }
        QVERIFY(Changed && Completed); QVERIFY(!QFileInfo::exists(root_->filePath(Name)));
        QVERIFY(Prepared.Value().task_->Finalize(JobState::Completed).empty());
    }
    void treeRemovalAsksForReadonlyAndLinks()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local tree removal fixture.");
        // Descendants are removed as listed, but readonly entries still ask and
        // a link is never followed: its target keeps every file.
        const QString Name = "tree-readonly-link";
        QVERIFY(QDir().mkpath(root_->filePath(Name + "/sub/deep"))); QVERIFY(QDir().mkpath(root_->filePath(Name + "-outside")));
        for (const auto* File : {"/a.txt", "/sub/b.txt", "/sub/deep/c.txt", "/ro.txt"}) QVERIFY(write(Name + File, "payload"));
        QVERIFY(write(Name + "-outside/keep.txt", "keep"));
        const auto ReadOnly = QDir::toNativeSeparators(root_->filePath(Name + "/ro.txt")).toStdWString();
        QVERIFY(SetFileAttributesW(ReadOnly.c_str(), FILE_ATTRIBUTE_READONLY));
        const auto Clear = qScopeGuard([&] { SetFileAttributesW(ReadOnly.c_str(), FILE_ATTRIBUTE_NORMAL); });
        QVERIFY(makeJunction(Name + "/link", Name + "-outside"));
        const auto Unlink = qScopeGuard([&] { RemoveDirectoryW(QDir::toNativeSeparators(root_->filePath(Name + "/link")).toStdWString().c_str()); });
        auto Source = writer_->Inspect(at(Name), {}); QVERIFY(Source.HasValue() && Source.Value());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete; Request.confirmDelete_ = false;
        Request.fileLockInteractions_ = true; Request.sources_ = {{*Source.Value(), reader_, writer_}};
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Job = SubmitFileOperation(Scheduler, Request); QVERIFY(Job.HasValue());
        int ReadOnlyQuestions = 0, LinkQuestions = 0; std::string Unexpected;
        const auto Done = runJob(Scheduler, Job.Value(), [&](const InteractionRequest& Query) {
            if (Query.kind_ == InteractionKind::ReadOnlyRemoval) { ++ReadOnlyQuestions; return InteractionChoice::ConfirmAll; }
            if (Query.reason_ == "delete-failure:reparse-entry-denied") ++LinkQuestions; else Unexpected = Query.reason_;
            return InteractionChoice::Skip;
        });
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "tree removal failed");
        QVERIFY2(Unexpected.empty(), Unexpected.c_str());
        QCOMPARE(ReadOnlyQuestions, 1); QCOMPARE(LinkQuestions, 0);
        for (const auto* Removed : {"/a.txt", "/sub", "/ro.txt"}) QVERIFY(!QFileInfo::exists(root_->filePath(Name + Removed)));
        QVERIFY(!QFileInfo::exists(root_->filePath(Name))); // only the link was removed; its target remains
        QCOMPARE(read(Name + "-outside/keep.txt"), QByteArray("keep"));
        QCOMPARE(Done.snapshot_.progress_.deletedFiles_.value_or(0), 4ull);
    }
    void treeRemovalUnlinksSharedOpenFiles()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local tree removal fixture.");
        // An indexer-style reader that allows deletion must not leave a
        // delete-pending name behind, or the parent could not be removed.
        const QString Name = "tree-shared-open";
        QVERIFY(QDir().mkpath(root_->filePath(Name + "/inner"))); QVERIFY(write(Name + "/inner/held.txt", "held"));
        const auto Native = QDir::toNativeSeparators(root_->filePath(Name + "/inner/held.txt")).toStdWString();
        const auto Held = CreateFileW(Native.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(Held != INVALID_HANDLE_VALUE); const auto Close = qScopeGuard([&] { CloseHandle(Held); });
        auto Source = writer_->Inspect(at(Name), {}); QVERIFY(Source.HasValue() && Source.Value());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete; Request.confirmDelete_ = false;
        Request.fileLockInteractions_ = true; Request.sources_ = {{*Source.Value(), reader_, writer_}};
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Job = SubmitFileOperation(Scheduler, Request); QVERIFY(Job.HasValue());
        int Questions = 0;
        const auto Done = runJob(Scheduler, Job.Value(), [&](const InteractionRequest&) { ++Questions; return InteractionChoice::Cancel; });
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "shared-open removal failed");
        QCOMPARE(Questions, 0); QVERIFY(!QFileInfo::exists(root_->filePath(Name)));
    }
    void treeRemovalKeepsAncestorsOfDeferredEntries()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local tree removal fixture.");
        const QString Name = "tree-locked";
        QVERIFY(QDir().mkpath(root_->filePath(Name + "/sub")));
        for (int I = 0; I < 40; ++I) QVERIFY(write(Name + "/" + QString::number(I) + ".txt", "payload"));
        QVERIFY(write(Name + "/sub/locked.txt", "locked"));
        const auto Native = QDir::toNativeSeparators(root_->filePath(Name + "/sub/locked.txt")).toStdWString();
        HANDLE Locked = CreateFileW(Native.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(Locked != INVALID_HANDLE_VALUE); const auto Close = qScopeGuard([&] { if (Locked != INVALID_HANDLE_VALUE) CloseHandle(Locked); });
        auto Source = writer_->Inspect(at(Name), {}); QVERIFY(Source.HasValue() && Source.Value());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete; Request.confirmDelete_ = false;
        Request.fileLockInteractions_ = true; Request.sources_ = {{*Source.Value(), reader_, writer_}};
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Job = SubmitFileOperation(Scheduler, Request); QVERIFY(Job.HasValue());
        int Questions = 0; bool Kept = false;
        const auto Done = runJob(Scheduler, Job.Value(), [&](const InteractionRequest& Query) {
            ++Questions;
            if (!Query.reason_.starts_with("file-in-use:")) return InteractionChoice::Cancel;
            // Every other file is gone; the locked one keeps its ancestors.
            Kept = QDir(root_->filePath(Name)).entryList(QDir::Files).isEmpty() && QFileInfo::exists(root_->filePath(Name + "/sub/locked.txt"));
            // A tunneled creation time must not invalidate the kept root.
            const auto Folder = QDir::toNativeSeparators(root_->filePath(Name)).toStdWString();
            const auto Handle = CreateFileW(Folder.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (Handle != INVALID_HANDLE_VALUE) {
                FILETIME Time{}; GetSystemTimeAsFileTime(&Time); SetFileTime(Handle, &Time, nullptr, nullptr); CloseHandle(Handle);
            }
            CloseHandle(Locked); Locked = INVALID_HANDLE_VALUE;
            return InteractionChoice::Retry;
        });
        QVERIFY2(Done.snapshot_.state_ == JobState::Completed, Done.snapshot_.error_ ? Done.snapshot_.error_->code_.c_str() : "locked tree removal failed");
        QCOMPARE(Questions, 1); QVERIFY(Kept); QVERIFY(!QFileInfo::exists(root_->filePath(Name)));
        QCOMPARE(Done.snapshot_.progress_.deletedFiles_.value_or(0), 41ull);
        const auto Removed = std::ranges::count_if(Done.items_, [](const ItemOutcome& Item) { return Item.sourceRemoved_; });
        QCOMPARE(Removed, 43); // 41 files, the kept subfolder and the root
    }
    void treeRemovalCancellationRecordsRemovedFiles()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local tree removal fixture.");
        const QString Name = "tree-cancel";
        constexpr int Folders = 40, Files = 100;
        for (int D = 0; D < Folders; ++D) {
            QVERIFY(QDir().mkpath(root_->filePath(Name + "/" + QString::number(D))));
            for (int F = 0; F < Files; ++F) QVERIFY(write(Name + "/" + QString::number(D) + "/" + QString::number(F), "x"));
        }
        auto Source = writer_->Inspect(at(Name), {}); QVERIFY(Source.HasValue() && Source.Value());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete; Request.confirmDelete_ = false;
        Request.sources_ = {{*Source.Value(), reader_, writer_}};
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>()); auto Job = SubmitFileOperation(Scheduler, Request); QVERIFY(Job.HasValue());
        QElapsedTimer Timer; Timer.start();
        while (Job.Value().completion_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready && Timer.elapsed() < 20000) {
            const auto State = Scheduler.Snapshot(Job.Value().id_);
            if (State.HasValue() && State.Value().progress_.deletedFiles_.value_or(0) > 0) { Scheduler.Cancel(Job.Value().id_); break; }
            std::this_thread::yield();
        }
        const auto Done = Job.Value().completion_.get();
        QVERIFY(Done.snapshot_.state_ == JobState::Cancelled || Done.snapshot_.state_ == JobState::Completed);
        int Left = 0;
        for (QDirIterator It(root_->filePath(Name), QDir::Files, QDirIterator::Subdirectories); It.hasNext(); It.next()) ++Left;
        const auto Deleted = std::uint64_t(Folders * Files - Left);
        // Removals that finished after the last step still reach the ledger.
        const auto Recorded = std::ranges::count_if(Done.items_, [](const ItemOutcome& Item) { return Item.sourceRemoved_ && Item.source_ && !Item.source_->directory_; });
        QCOMPARE(std::uint64_t(Recorded), Deleted);
        QCOMPARE(Done.snapshot_.progress_.deletedFiles_.value_or(0), Deleted);
    }
    void nativeDeleteEnumerationYieldsBeforeFolderEnd()
    {
        const auto Prefix = QString("native-delete-pages"); QVERIFY(QDir().mkpath(root_->filePath(Prefix)));
        for (int I = 0; I < 8; ++I) QVERIFY(write(Prefix + "/" + QString::number(I), "payload"));
        OperationContext Context; Context.freshEnumerationMetadata_ = true; Context.incrementalEnumeration_ = true;
        Context.maxPageItems_ = 1; Context.maxEnumerationEntries_ = 2;
        auto Cursor = reader_->Enumerate(at(Prefix), Context).get(); QVERIFY(Cursor.HasValue());
        for (int I = 0; I < 2; ++I) { auto Page = Cursor.Value()->Next(1, Context).get(); QVERIFY(Page.HasValue()); QCOMPARE(Page.Value().entries_.size(), size_t(1)); QVERIFY(!Page.Value().end_); }
        auto Budget = Cursor.Value()->Next(1, Context).get(); QVERIFY(!Budget.HasValue()); QCOMPARE(Budget.Failure().category_, ErrorCategory::BudgetExceeded);
        std::stop_source Stop; Context.stopToken_ = Stop.get_token(); Stop.request_stop();
        auto Cancelled = Cursor.Value()->Next(1, Context).get(); QVERIFY(!Cancelled.HasValue()); QCOMPARE(Cancelled.Failure().category_, ErrorCategory::Cancelled);
        QCOMPARE(QDir(root_->filePath(Prefix)).entryList(QDir::Files).size(), 8);
    }
    void incrementalRecycleKeepsSelectedRootsAtomic()
    {
        class Provider final : public IStorageProvider {
        public:
            explicit Provider(std::shared_ptr<IStorageProvider> Reader) : reader_(std::move(Reader)) {}
            ProviderId Id() const override { return reader_->Id(); }
            Task<SupportDecision> Supports(Operation Op, OperationContext C) override { return reader_->Supports(Op, C); }
            Task<EntrySnapshot> Stat(ResourceId Id, OperationContext C) override { return reader_->Stat(Id, C); }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Id, OperationContext C) override { return reader_->OpenRead(Id, C); }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext C) override { paths_.push_back(At.root_); return reader_->Enumerate(At, C); }
            std::vector<std::string> paths_;
        private: std::shared_ptr<IStorageProvider> reader_;
        };
        class Bin final : public IWritableStorage {
        public:
            Bin(std::shared_ptr<IWritableStorage> Writer, Locator At) : writer_(std::move(Writer)), at_(std::move(At)) {}
            ProviderId Id() const override { return writer_->Id(); }
            Result<SupportDecision> Supports(Mutation M, Locator At, OperationContext C) override { return writer_->Supports(M, At, C); }
            Result<std::optional<EntrySnapshot>> Inspect(Locator At, OperationContext C) override { return writer_->Inspect(At, C); }
            Result<std::unique_ptr<IWriteSession>> BeginWrite(Locator At, DestinationExpectation E, OperationContext C) override { return writer_->BeginWrite(At, E, C); }
            Result<Unit> MakeDirectory(Locator At, OperationContext C) override { return writer_->MakeDirectory(At, C); }
            Result<Unit> Remove(EntrySnapshot, OperationContext) override { ++removes_; return Error{ErrorCategory::Internal, "permanent-fallback-forbidden"}; }
            Result<Unit> Rename(EntrySnapshot E, Locator At, OperationContext C) override { return writer_->Rename(E, At, C); }
            Result<WriteReceipt> Recycle(EntrySnapshot E, OperationContext C) override {
                ++recycles_; auto To = at_; To.root_ += "\\" + E.name_;
                auto Moved = writer_->Rename(E, To, C); if (!Moved.HasValue()) return Moved.Failure(); return WriteReceipt{To};
            }
            int removes_ = 0, recycles_ = 0;
        private: std::shared_ptr<IWritableStorage> writer_; Locator at_;
        };
        for (const bool Streaming : {false, true}) {
            const auto Prefix = QString("recycle-listing-%1").arg(Streaming);
            QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/a/nested"))); QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/b")));
            QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/bin")));
            for (const auto* Name : {"a/one", "a/nested/two", "b/three"}) QVERIFY(write(Prefix + "/" + Name, "payload"));
            const auto ReadOnly = root_->filePath(Prefix + "/b/three").toStdWString(); QVERIFY(SetFileAttributesW(ReadOnly.c_str(), FILE_ATTRIBUTE_READONLY));
            const auto Clear = qScopeGuard([&] { SetFileAttributesW(ReadOnly.c_str(), FILE_ATTRIBUTE_NORMAL); });
            auto Reader = std::make_shared<Provider>(reader_); auto Writer = std::make_shared<Bin>(writer_, at(Prefix + "/bin"));
            FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Delete; Request.deleteMode_ = DeleteMode::Recycle;
            Request.confirmDelete_ = false; Request.deleteWhileListing_ = Streaming; Request.readOnly_ = ReadOnlyPolicy::Skip;
            for (const auto* Name : {"a", "b"}) { auto E = writer_->Inspect(at(Prefix + "/" + Name), {}); QVERIFY(E.HasValue() && E.Value()); Request.sources_.push_back({*E.Value(), Reader, Writer}); }
            auto Prepared = PrepareFileOperation(Request); QVERIFY(Prepared.HasValue()); JobStepContext C; C.committing_ = true; C.operation_.maxPageItems_ = 1;
            bool First = false, Completed = false; JobProgress Last;
            for (int I = 0; I < 1000 && !Completed; ++I) {
                auto Step = Prepared.Value().task_->Advance(C); if (Step.progress_) Last = *Step.progress_;
                QVERIFY2(Step.next_ != JobState::Failed, Step.error_ ? Step.error_->code_.c_str() : "recycle failed");
                if (Writer->recycles_ && !First) {
                    First = true; QCOMPARE(Reader->paths_.size(), Streaming ? size_t(2) : size_t(3));
                    QVERIFY(QFileInfo::exists(root_->filePath(Prefix + "/bin/a/nested/two")));
                    QVERIFY(QFileInfo::exists(root_->filePath(Prefix + "/b/three")));
                    if (Streaming) QVERIFY(!Last.plannedItems_);
                }
                Completed = Step.next_ == JobState::Completed;
            }
            QVERIFY(First && Completed); QCOMPARE(Writer->recycles_, 1); QCOMPARE(Writer->removes_, 0);
            QCOMPARE(Last.discoveredFiles_.value_or(99), 3ull); QCOMPARE(Last.deletedFiles_.value_or(99), 2ull);
            QCOMPARE(Last.plannedItems_.value_or(99), 2ull); QVERIFY(Prepared.Value().task_->Finalize(JobState::Completed).empty());
        }
    }
    void moveDirectorySharingConflict_data()
    {
        QTest::addColumn<bool>("Prescan"); QTest::addColumn<QString>("Action");
        for (const bool Prescan : {true, false})
            for (const auto* Action : {"release", "persistent", "cancel", "replace", "new-child"})
                QTest::newRow(qPrintable(QString("%1-%2").arg(Prescan ? "prescan" : "streaming", Action))) << Prescan << QString(Action);
    }
    // Exercise the copy/delete fallback independently from same-volume renames.
    void moveDirectorySharingConflict()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Native local handle-sharing fixture required.");
        QFETCH(bool, Prescan); QFETCH(QString, Action);
        const auto Prefix = QString("sharing-%1-%2").arg(Prescan).arg(Action);
        const auto SourceName = Prefix + "/source", TargetName = Prefix + "/target";
        QVERIFY(QDir().mkpath(root_->filePath(SourceName + "/empty")));
        QVERIFY(QDir().mkpath(root_->filePath(TargetName)));
        QVERIFY(write(SourceName + "/payload.txt", "move payload"));
        const auto Source = writer_->Inspect(at(SourceName), {}); QVERIFY(Source.HasValue() && Source.Value());
        const auto Native = QDir::toNativeSeparators(root_->filePath(SourceName)).toStdWString();
        HANDLE Lock = CreateFileW(Native.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        QVERIFY(Lock != INVALID_HANDLE_VALUE);
        const auto Unlock = qScopeGuard([&] { if (Lock != INVALID_HANDLE_VALUE) CloseHandle(Lock); });
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Move;
        Request.calculateSizeBefore_ = Prescan; Request.copyOptions_.verify_ = true; Request.sources_ = {{*Source.Value(), reader_, writer_}};
        Request.destination_ = at(TargetName); Request.destinationWriter_ = writer_;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        const auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); const auto Id = Started.Value().id_;
        QTRY_COMPARE_WITH_TIMEOUT(Scheduler.Snapshot(Id).Value().failedItems_, 1ULL, 1000);
        QCOMPARE(read(TargetName + "/source/payload.txt"), QByteArray("move payload"));
        QVERIFY(!QFileInfo::exists(root_->filePath(SourceName + "/payload.txt")));
        QVERIFY(QDir(root_->filePath(TargetName + "/source/empty")).exists());
        if (Action != "persistent") {
            QVERIFY(Scheduler.Pause(Id, true).HasValue());
            QTRY_COMPARE(Scheduler.Snapshot(Id).Value().state_, JobState::Paused);
            if (Action == "cancel") QVERIFY(Scheduler.Cancel(Id).HasValue());
            else {
                CloseHandle(Lock); Lock = INVALID_HANDLE_VALUE;
                if (Action == "replace") {
                    QVERIFY(QDir().rename(root_->filePath(SourceName), root_->filePath(Prefix + "/original")));
                    QVERIFY(QDir().mkpath(root_->filePath(SourceName)));
                }
                if (Action == "new-child") QVERIFY(write(SourceName + "/late.txt", "keep me"));
                QVERIFY(QFileInfo::exists(root_->filePath(SourceName)));
                QCOMPARE(Scheduler.Snapshot(Id).Value().state_, JobState::Paused);
                QVERIFY(Scheduler.Pause(Id, false).HasValue());
            }
        }
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(4)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get();
        QCOMPARE(Result.items_.size(), std::size_t(3));
        const auto Folder = std::ranges::find_if(Result.items_, [&](const auto& Item) {
            return Item.source_ && Item.source_->id_ == Source.Value()->id_;
        });
        QVERIFY(Folder != Result.items_.end()); QVERIFY(Folder->destinationCommitted_);
        if (Action == "release") {
            QCOMPARE(Result.snapshot_.state_, JobState::Completed); QCOMPARE(Result.snapshot_.failedItems_, 0ULL);
            QVERIFY(Folder->sourceRemoved_); QVERIFY(!QFileInfo::exists(root_->filePath(SourceName)));
        } else {
            QCOMPARE(Result.snapshot_.state_, Action == "cancel" ? JobState::Cancelled : JobState::Failed);
            QVERIFY(!Folder->sourceRemoved_); QVERIFY(QFileInfo::exists(root_->filePath(SourceName)));
            QVERIFY(Folder->error_);
            QCOMPARE(Folder->error_->code_, Action == "replace" ? std::string("revision-changed")
                : Action == "new-child" ? std::string("win32:145") : std::string("win32:32"));
            if (Action == "new-child") QCOMPARE(read(SourceName + "/late.txt"), QByteArray("keep me"));
        }
        QCOMPARE(read(TargetName + "/source/payload.txt"), QByteArray("move payload"));
    }
    void readonlyMovePolicies_data()
    {
        QTest::addColumn<bool>("Directory"); QTest::addColumn<int>("Policy");
        QTest::addColumn<bool>("ConfirmAll");
        for (const bool Directory : {false, true}) {
            for (const auto Policy : {ReadOnlyPolicy::Ask, ReadOnlyPolicy::Allow, ReadOnlyPolicy::Skip})
                QTest::newRow(qPrintable(QString("%1-%2").arg(Directory ? "directory" : "file").arg(int(Policy)))) << Directory << int(Policy) << false;
            QTest::newRow(Directory ? "directory-confirm-all" : "file-confirm-all") << Directory << int(ReadOnlyPolicy::Ask) << true;
        }
    }
    void readonlyMovePolicies()
    {
        QFETCH(bool, Directory); QFETCH(int, Policy); QFETCH(bool, ConfirmAll);
        const auto Prefix = QString("readonly-move-%1-%2-%3").arg(Directory).arg(Policy).arg(ConfirmAll);
        QVERIFY(QDir().mkpath(root_->filePath(Prefix + "/target")));
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Move;
        Request.copyOptions_.verify_ = true; Request.readOnly_ = ReadOnlyPolicy(Policy); Request.destination_ = at(Prefix + "/target"); Request.destinationWriter_ = writer_;
        std::vector<std::wstring> Paths;
        const auto Restore = qScopeGuard([&] { for (const auto& Path : Paths) {
            const auto Attr = GetFileAttributesW(Path.c_str());
            if (Attr != INVALID_FILE_ATTRIBUTES) SetFileAttributesW(Path.c_str(), Attr & ~FILE_ATTRIBUTE_READONLY);
        } });
        for (const auto* Name : {"a", "b"}) {
            const auto SourceName = Prefix + '/' + Name;
            if (Directory) { QVERIFY(QDir().mkpath(root_->filePath(SourceName))); QVERIFY(write(SourceName + "/payload", "data")); }
            else QVERIFY(write(SourceName, "data"));
            const auto Native = QDir::toNativeSeparators(root_->filePath(SourceName)).toStdWString(); Paths.push_back(Native);
            Paths.push_back(QDir::toNativeSeparators(root_->filePath(Prefix + "/target/" + Name)).toStdWString());
            QVERIFY(SetFileAttributesW(Native.c_str(), GetFileAttributesW(Native.c_str()) | FILE_ATTRIBUTE_READONLY));
            const auto Entry = writer_->Inspect(at(SourceName), {}); QVERIFY(Entry.HasValue() && Entry.Value());
            Request.sources_.push_back({*Entry.Value(), reader_, writer_});
        }
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        const auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); const auto Id = Started.Value().id_;
        if (ReadOnlyPolicy(Policy) == ReadOnlyPolicy::Ask) {
            for (int I = 0; I < (ConfirmAll ? 1 : 2); ++I) {
                QTRY_COMPARE(Scheduler.Snapshot(Id).Value().state_, JobState::WaitingForUser);
                const auto Question = Scheduler.Snapshot(Id).Value().interaction_; QVERIFY(Question);
                QCOMPARE(Question->kind_, InteractionKind::ReadOnlyRemoval);
                QVERIFY(Scheduler.Reply(Id, {Question->id_, ConfirmAll ? InteractionChoice::ConfirmAll : InteractionChoice::Confirm}).HasValue());
                if (!ConfirmAll && I == 0) QTRY_VERIFY(!Scheduler.Snapshot(Id).Value().interaction_ || Scheduler.Snapshot(Id).Value().interaction_->id_ != Question->id_);
            }
        }
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(4)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get();
        QCOMPARE(Result.snapshot_.state_, JobState::Completed);
        QCOMPARE(Result.snapshot_.skippedItems_, ReadOnlyPolicy(Policy) == ReadOnlyPolicy::Skip ? 2ULL : 0ULL);
        for (const auto* Name : {"a", "b"}) {
            const auto SourceName = Prefix + '/' + Name, DestinationName = Prefix + "/target/" + Name;
            QCOMPARE(QFileInfo::exists(root_->filePath(SourceName)), ReadOnlyPolicy(Policy) == ReadOnlyPolicy::Skip);
            if (ReadOnlyPolicy(Policy) != ReadOnlyPolicy::Skip || Directory)
                QCOMPARE(read(DestinationName + (Directory ? "/payload" : "")), QByteArray("data"));
        }
    }
    void directoryMoveElevationRetainsCommittedDestination()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Elevation is intentionally local-only.");
        QVERIFY(QDir().mkpath(root_->filePath("move-elevation/source")));
        QVERIFY(QDir().mkpath(root_->filePath("move-elevation/target")));
        const auto Source = writer_->Inspect(at("move-elevation/source"), {}); QVERIFY(Source.HasValue() && Source.Value());
        auto Service = std::make_shared<FixtureElevationService>(reader_, writer_);
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Move;
        Request.sources_ = {{*Source.Value(), reader_, std::make_shared<FailedRemoveWriter>(writer_)}};
        Request.destination_ = at("move-elevation/target"); Request.destinationWriter_ = writer_; Request.elevation_ = Service;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        const auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue()); const auto Id = Started.Value().id_;
        QTRY_COMPARE(Scheduler.Snapshot(Id).Value().state_, JobState::WaitingForUser);
        const auto Question = Scheduler.Snapshot(Id).Value().interaction_; QVERIFY(Question);
        QCOMPARE(Question->kind_, InteractionKind::Elevation);
        QVERIFY(Scheduler.Reply(Id, {Question->id_, InteractionChoice::Elevate}).HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(4)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get();
        QCOMPARE(Result.snapshot_.state_, JobState::Completed); QCOMPARE(Result.snapshot_.failedItems_, 0ULL);
        QCOMPARE(Result.items_.size(), std::size_t(1));
        QVERIFY(Result.items_.front().destinationCommitted_ && Result.items_.front().sourceRemoved_);
        const auto Requests = Service->Requests(); QCOMPARE(Requests.size(), std::size_t(1));
        QCOMPARE(Requests.front().action_, FileElevationAction::Remove);
        QVERIFY(!Requests.front().requiresPublishedDestination_);
        QVERIFY(!QFileInfo::exists(root_->filePath("move-elevation/source")));
        QVERIFY(QDir(root_->filePath("move-elevation/target/source")).exists());
    }
    void moveWithStreamsReleasesSource()
    {
        if (kind_ != LocatorKind::Local) QSKIP("Local NTFS alternate stream fixture required.");
        QVERIFY(QDir().mkpath(root_->filePath("move-streams-target")));
        QVERIFY(write("move-streams.txt", "main")); QVERIFY(write("move-streams.txt:notes", "alternate"));
        const auto Source = writer_->Inspect(at("move-streams.txt"), {}); QVERIFY(Source.HasValue() && Source.Value());
        FileOperationRequest Request; Request.operation_ = hc::operations::FileOperation::Move;
        Request.sources_ = {{*Source.Value(), reader_, writer_}}; Request.destination_ = at("move-streams-target"); Request.destinationWriter_ = writer_;
        Request.copyOptions_.streams_ = true; Request.copyOptions_.verify_ = true;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 1);
        const auto Started = SubmitFileOperation(Scheduler, Request); QVERIFY(Started.HasValue());
        QVERIFY(Started.Value().completion_.wait_for(std::chrono::seconds(4)) == std::future_status::ready);
        const auto Result = Started.Value().completion_.get();
        QVERIFY2(Result.snapshot_.state_ == JobState::Completed, Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "move failed");
        QVERIFY(!QFileInfo::exists(root_->filePath("move-streams.txt")));
        QCOMPARE(read("move-streams-target/move-streams.txt"), QByteArray("main"));
        QCOMPARE(read("move-streams-target/move-streams.txt:notes"), QByteArray("alternate"));
        QCOMPARE(Result.snapshot_.progress_.bytesDone_, uint64_t(4 + 9));
        QCOMPARE(Result.snapshot_.progress_.bytesTotal_.value_or(0), uint64_t(4 + 9));
    }
    void coordinatorCopyMoveAndConfirmedDeleteTree_data()
    {
        QTest::addColumn<bool>("Prescan"); QTest::newRow("prescan") << true; QTest::newRow("streaming") << false;
    }
    void coordinatorCopyMoveAndConfirmedDeleteTree()
    {
        QFETCH(bool, Prescan);
        auto OriginalRoot = std::move(root_);
        const auto Restore = qScopeGuard([&] { root_ = std::move(OriginalRoot); });
        root_ = std::make_unique<QTemporaryDir>(OriginalRoot->filePath("plan-XXXXXX")); QVERIFY(root_->isValid());
        QVERIFY(writer_->MakeDirectory(at("tree-source"), {}).HasValue());
        QVERIFY(writer_->MakeDirectory(at("tree-source/inner"), {}).HasValue());
        QVERIFY(writer_->MakeDirectory(at("tree-copy"), {}).HasValue());
        QVERIFY(writer_->MakeDirectory(at("tree-move"), {}).HasValue());
        QVERIFY(write("tree-source/a.txt", "alpha"));
        QVERIFY(write("tree-source/inner/b.txt", "beta"));
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        FileOperationRequest Request;
        auto Source = writer_->Inspect(at("tree-source"), {});
        QVERIFY(Source.HasValue() && Source.Value());
        Request.sources_ = {{*Source.Value(), reader_, writer_}};
        Request.destination_ = at("tree-copy");
        Request.calculateSizeBefore_ = Prescan;
        Request.destinationWriter_ = writer_;
        auto Submitted = SubmitFileOperation(Scheduler, Request);
        QVERIFY(Submitted.HasValue());
        QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto& Copied = Submitted.Value().completion_.get();
        if (Copied.snapshot_.error_ && Copied.snapshot_.error_->resource_)
        {
            auto Resource = *Copied.snapshot_.error_->resource_;
            const auto ExpectedRevision = Resource.revision_;
            Resource.revision_.reset();
            const auto Fresh = reader_->Stat(Resource, {}).get();
            qInfo().noquote() << "Copy failure resource:" << QString::fromStdString(Resource.key_)
                << "expected:" << (ExpectedRevision ? QString::fromStdString(ExpectedRevision->token_) : QString())
                << "fresh:" << (Fresh.HasValue() && Fresh.Value().id_.revision_ ? QString::fromStdString(Fresh.Value().id_.revision_->token_) : QString())
                << "items:" << Copied.items_.size() << "current:" << QString::fromStdString(Copied.snapshot_.progress_.currentItem_);
        }
        QVERIFY2(Copied.snapshot_.state_ == JobState::Completed, Copied.snapshot_.error_ ? Copied.snapshot_.error_->code_.c_str() : "copy did not complete");
        QCOMPARE(read("tree-copy/tree-source/a.txt"), QByteArray("alpha"));
        QCOMPARE(read("tree-copy/tree-source/inner/b.txt"), QByteArray("beta"));
        QCOMPARE(Copied.snapshot_.progress_.bytesDone_, 9u);
        if (Prescan) QCOMPARE(Copied.snapshot_.progress_.plannedItems_.value_or(0), Copied.snapshot_.completedItems_);
        else QCOMPARE(Copied.snapshot_.progress_.bytesTotal_.value_or(0), 9ull);
        Request.operation_ = hc::operations::FileOperation::Move;
        Source = writer_->Inspect(at("tree-copy/tree-source"), {});
        Request.sources_ = {{*Source.Value(), reader_, writer_}};
        Request.destination_ = at("tree-move");
        Submitted = SubmitFileOperation(Scheduler, Request);
        QVERIFY(Submitted.HasValue());
        QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto& Moved = Submitted.Value().completion_.get();
        if (Moved.snapshot_.error_ && Moved.snapshot_.error_->resource_)
        {
            auto Resource = *Moved.snapshot_.error_->resource_;
            const auto ExpectedRevision = Resource.revision_;
            Resource.revision_.reset();
            const auto Fresh = reader_->Stat(Resource, {}).get();
            qInfo().noquote() << "Move failure resource:" << QString::fromStdString(Resource.key_)
                << "expected:" << (ExpectedRevision ? QString::fromStdString(ExpectedRevision->token_) : QString())
                << "fresh:" << (Fresh.HasValue() && Fresh.Value().id_.revision_ ? QString::fromStdString(Fresh.Value().id_.revision_->token_) : QString())
                << "items:" << Moved.items_.size() << "committed:" << (!Moved.items_.empty() && Moved.items_.back().destinationCommitted_);
        }
        QVERIFY2(Moved.snapshot_.state_ == JobState::Completed, Moved.snapshot_.error_ ? Moved.snapshot_.error_->code_.c_str() : "move did not complete");
        if (Prescan) QCOMPARE(Moved.snapshot_.progress_.plannedItems_.value_or(0), Moved.snapshot_.completedItems_);
        QVERIFY(!QFileInfo::exists(root_->filePath("tree-copy/tree-source")));
        QCOMPARE(read("tree-move/tree-source/inner/b.txt"), QByteArray("beta"));
        Request.operation_ = hc::operations::FileOperation::Delete;
        Source = writer_->Inspect(at("tree-move/tree-source"), {});
        Request.sources_ = {{*Source.Value(), reader_, writer_}};
        Request.confirmDelete_ = Prescan;
        Submitted = SubmitFileOperation(Scheduler, Request);
        QVERIFY(Submitted.HasValue());
        if (Prescan) {
            QTRY_COMPARE(Scheduler.Snapshot(Submitted.Value().id_).Value().state_, JobState::WaitingForUser);
            QVERIFY(QFileInfo::exists(root_->filePath("tree-move/tree-source/a.txt")));
            auto Prompt = *Scheduler.Snapshot(Submitted.Value().id_).Value().interaction_;
            QCOMPARE(Prompt.kind_, InteractionKind::DeleteConfirmation);
            QVERIFY(Scheduler.Reply(Submitted.Value().id_, {Prompt.id_, InteractionChoice::Confirm}).HasValue());
        }
        QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto& Deleted = Submitted.Value().completion_.get();
        QVERIFY2(Deleted.snapshot_.state_ == JobState::Completed, Deleted.snapshot_.error_ ? Deleted.snapshot_.error_->code_.c_str() : "delete did not complete");
        QVERIFY(!QFileInfo::exists(root_->filePath("tree-move/tree-source")));
        QVERIFY(artifacts().isEmpty());
    }
    void coordinatorMkdirRenameAndPreflightBudget()
    {
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        FileOperationRequest Request;
        Request.operation_ = hc::operations::FileOperation::MakeDirectory;
        Request.destination_ = at("coordinator-directory"); Request.destinationWriter_ = writer_;
        auto Submitted = SubmitFileOperation(Scheduler, Request);
        QVERIFY(Submitted.HasValue());
        QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(Submitted.Value().completion_.get().snapshot_.state_, JobState::Completed);
        QVERIFY(write("coordinator-directory/from.txt", "rename payload"));
        auto Source = writer_->Inspect(at("coordinator-directory/from.txt"), {});
        QVERIFY(Source.HasValue() && Source.Value());
        Request.operation_ = hc::operations::FileOperation::Rename;
        Request.sources_ = {{*Source.Value(), reader_, writer_}};
        Request.destination_ = at("coordinator-directory/to.txt");
        Submitted = SubmitFileOperation(Scheduler, Request);
        QVERIFY(Submitted.HasValue());
        QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(Submitted.Value().completion_.get().snapshot_.state_, JobState::Completed);
        QCOMPARE(read("coordinator-directory/to.txt"), QByteArray("rename payload"));
        QVERIFY(!QFileInfo::exists(root_->filePath("coordinator-directory/from.txt")));
        Source = writer_->Inspect(at("coordinator-directory/to.txt"), {});
        Request.operation_ = hc::operations::FileOperation::Copy;
        Request.sources_ = {{*Source.Value(), reader_, writer_}};
        Request.destination_ = at(""); Request.maxBytes_ = 2;
        Submitted = SubmitFileOperation(Scheduler, Request);
        QVERIFY(Submitted.HasValue());
        QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(Submitted.Value().completion_.get().snapshot_.error_->category_, ErrorCategory::BudgetExceeded);
        QVERIFY(!QFileInfo::exists(root_->filePath("to.txt")));
    }
    void coordinatorConflictRenameAndCancel()
    {
        QVERIFY(writer_->MakeDirectory(at("conflict-target"), {}).HasValue());
        QVERIFY(write("conflict-source.txt", "new contents"));
        QVERIFY(write("conflict-target/conflict-source.txt", "old contents"));
        auto Hub = std::make_shared<hc::commands::EventHub>();
        JobScheduler Scheduler(Hub, 1);
        FileOperationRequest Request;
        auto Source = writer_->Inspect(at("conflict-source.txt"), {});
        QVERIFY(Source.HasValue() && Source.Value());
        Request.sources_ = {{*Source.Value(), reader_, writer_}};
        Request.destination_ = at("conflict-target");
        Request.destinationWriter_ = writer_;
        auto Submitted = SubmitFileOperation(Scheduler, Request);
        QVERIFY(Submitted.HasValue());
        QTRY_COMPARE(Scheduler.Snapshot(Submitted.Value().id_).Value().state_, JobState::WaitingForUser);
        const auto Prompt = *Scheduler.Snapshot(Submitted.Value().id_).Value().interaction_;
        QVERIFY(Scheduler.Reply(Submitted.Value().id_, {Prompt.id_, InteractionChoice::Rename, "chosen.txt"}).HasValue());
        QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(Submitted.Value().completion_.get().snapshot_.state_, JobState::Completed);
        QCOMPARE(read("conflict-target/chosen.txt"), QByteArray("new contents"));
        QCOMPARE(read("conflict-target/conflict-source.txt"), QByteArray("old contents"));

        std::atomic<bool> Cancelled{false};
        auto Subscription = Hub->Subscribe("job.progress", std::make_shared<ImmediateExecutor>(), [&](const auto& Event) {
            if (std::get<std::int64_t>(Event.payload_.at("bytes")) > 0 && !Cancelled.exchange(true)) Scheduler.Cancel(Event.causationId_);
        });
        Request.conflict_ = ConflictPolicy::Replace;
        OperationContext Context;
        Context.maxReadBytes_ = 2;
        Submitted = SubmitFileOperation(Scheduler, Request, Context);
        QVERIFY(Submitted.HasValue());
        QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(Submitted.Value().completion_.get().snapshot_.state_, JobState::Cancelled);
        QVERIFY(Cancelled.load());
        QCOMPARE(read("conflict-target/conflict-source.txt"), QByteArray("old contents"));
        QCOMPARE(read("conflict-source.txt"), QByteArray("new contents"));
        QVERIFY(QDir(root_->filePath("conflict-target")).entryList({".hc-*"}, QDir::Files | QDir::Hidden).isEmpty());
    }
    void coordinatorPreservesCommittedCopyWhenSourceDeleteFails()
    {
        QVERIFY(writer_->MakeDirectory(at("partial-target"), {}).HasValue());
        QVERIFY(write("partial-source.txt", "preserve both"));
        auto Source = writer_->Inspect(at("partial-source.txt"), {});
        QVERIFY(Source.HasValue() && Source.Value());
        FileOperationRequest Request;
        Request.operation_ = hc::operations::FileOperation::Move;
        Request.sources_ = {{*Source.Value(), reader_, std::make_shared<FailedRemoveWriter>(writer_)}};
        Request.destination_ = at("partial-target"); Request.destinationWriter_ = writer_;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Submitted = SubmitFileOperation(Scheduler, Request);
        QVERIFY(Submitted.HasValue());
        QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        const auto& Result = Submitted.Value().completion_.get();
        QCOMPARE(Result.snapshot_.state_, JobState::Failed);
        QCOMPARE(Result.snapshot_.error_->code_, std::string("injected-source-delete"));
        QVERIFY(Result.items_.at(0).destinationCommitted_);
        QVERIFY(!Result.items_.at(0).sourceRemoved_);
        QCOMPARE(read("partial-source.txt"), QByteArray("preserve both"));
        QCOMPARE(read("partial-target/partial-source.txt"), QByteArray("preserve both"));
        Request.destination_ = at("");
        QVERIFY(!SubmitFileOperation(Scheduler, Request).HasValue());
    }
    void coordinatorFaultMatrixPreservesExistingDestination()
    {
        QVERIFY(writer_->MakeDirectory(at("fault-target"), {}).HasValue());
        QVERIFY(write("fault-source.txt", "immutable original source"));
        auto Source = writer_->Inspect(at("fault-source.txt"), {});
        QVERIFY(Source.HasValue() && Source.Value());
        for (const auto Fault : {WriteFault::Append, WriteFault::Metadata, WriteFault::Commit, WriteFault::AppendAndCleanup})
        {
            QVERIFY(write("fault-target/fault-source.txt", "existing destination"));
            FileOperationRequest Request;
            Request.sources_ = {{*Source.Value(), reader_, writer_}};
            Request.destination_ = at("fault-target");
            Request.destinationWriter_ = std::make_shared<FailedRemoveWriter>(writer_, Fault);
            Request.conflict_ = ConflictPolicy::Replace;
            JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
            auto Submitted = SubmitFileOperation(Scheduler, Request);
            QVERIFY(Submitted.HasValue());
            QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
            const auto& Result = Submitted.Value().completion_.get();
            QCOMPARE(Result.snapshot_.state_, JobState::Failed);
            QCOMPARE(Result.cleanupErrors_.empty(), Fault != WriteFault::AppendAndCleanup);
            QCOMPARE(read("fault-source.txt"), QByteArray("immutable original source"));
            QCOMPARE(read("fault-target/fault-source.txt"), QByteArray("existing destination"));
            QVERIFY(QDir(root_->filePath("fault-target")).entryList({".hc-*"}, QDir::Files | QDir::Hidden).isEmpty());
        }
    }
    void crossProviderLocalToSmbAndBack()
    {
        if (kind_ != LocatorKind::Smb) QSKIP("Run explicitly against DEVTESTER-QTS for cross-provider validation");
        QTemporaryDir Local;
        QVERIFY(Local.isValid());
        auto LocalReader = MakeNativeReadProvider(LocatorKind::Local);
        auto LocalWriter = MakeNativeWritableStorage(LocatorKind::Local, LocalReader);
        const auto LocalAt = [&](const QString& Name) { return Locator{LocatorKind::Local, QDir::toNativeSeparators(Local.filePath(Name)).toStdString()}; };
        QByteArray Payload(65536, '\0');
        for (qsizetype Index = 0; Index < Payload.size(); ++Index) Payload[Index] = static_cast<char>(Index % 251);
        QFile SourceFile(Local.filePath("cross.bin"));
        QVERIFY(SourceFile.open(QIODevice::WriteOnly));
        QCOMPARE(SourceFile.write(Payload), Payload.size());
        SourceFile.close();
        auto Source = LocalWriter->Inspect(LocalAt("cross.bin"), {});
        QVERIFY(Source.HasValue() && Source.Value());
        FileOperationRequest Request;
        Request.sources_ = {{*Source.Value(), LocalReader, LocalWriter}};
        Request.destination_ = at(""); Request.destinationWriter_ = writer_;
        JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>());
        auto Submitted = SubmitFileOperation(Scheduler, Request);
        QVERIFY(Submitted.HasValue());
        QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(Submitted.Value().completion_.get().snapshot_.state_, JobState::Completed);
        QCOMPARE(read("cross.bin"), Payload);
        QVERIFY(LocalWriter->MakeDirectory(LocalAt("returned"), {}).HasValue());
        Source = writer_->Inspect(at("cross.bin"), {});
        QVERIFY(Source.HasValue() && Source.Value());
        Request.operation_ = hc::operations::FileOperation::Move;
        Request.sources_ = {{*Source.Value(), reader_, writer_}};
        Request.destination_ = LocalAt("returned"); Request.destinationWriter_ = LocalWriter;
        Submitted = SubmitFileOperation(Scheduler, Request);
        QVERIFY(Submitted.HasValue());
        QVERIFY(Submitted.Value().completion_.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        QCOMPARE(Submitted.Value().completion_.get().snapshot_.state_, JobState::Completed);
        QVERIFY(!QFileInfo::exists(root_->filePath("cross.bin")));
        QFile Returned(Local.filePath("returned/cross.bin"));
        QVERIFY(Returned.open(QIODevice::ReadOnly));
        QCOMPARE(Returned.readAll(), Payload);
    }
    void cleanupTestCase()
    {
        QVERIFY(artifacts().isEmpty());
        writer_.reset();
        reader_.reset();
        QVERIFY(root_->remove());
    }
};
int main(int Argc,char** Argv) {
    QTemporaryDir Config(QDir(QFileInfo(QString::fromLocal8Bit(Argv[0])).absolutePath()).filePath("r10-test-settings-XXXXXX"));
    if(!Config.isValid())return 2;
    std::vector<QByteArray> Args;for(int I=0;I<Argc;++I)Args.emplace_back(Argv[I]);Args.emplace_back("--config-dir="+Config.path().toUtf8());
    std::vector<char*> Raw;for(auto& A:Args)Raw.push_back(A.data());int AppArgc=int(Raw.size());Raw.push_back(nullptr);
    QCoreApplication App(AppArgc,Raw.data());QStandardPaths::setTestModeEnabled(true);
    if(Argc==2&&QString::fromLocal8Bit(Argv[1])=="--elevation-fixture-exit")return 0;
    if (Argc == 3 && QString::fromLocal8Bit(Argv[1]) == "--permission-fixture") {
        const auto Bytes = QByteArray::fromBase64(QByteArray(Argv[2]), QByteArray::Base64UrlEncoding);
        return int(hc::permissions::ExecutePermissionElevation(QJsonDocument::fromJson(Bytes).object()));
    }
    if(Argc==3&&QString::fromLocal8Bit(Argv[1])=="--directory-fixture") {
        const auto Bytes = QByteArray::fromBase64(QByteArray(Argv[2]), QByteArray::Base64UrlEncoding);
        return int(hc::permissions::ExecuteDirectoryElevation(QJsonDocument::fromJson(Bytes).object()));
    }
    if(Argc==3&&QString::fromLocal8Bit(Argv[1])=="--elevation-fixture") {
        // Test executable only: the production administrator main always checks
        // TokenElevation and has no fixture mode. All targets here are test owned.
        const auto Bytes=QByteArray::fromBase64(QByteArray(Argv[2]),QByteArray::Base64UrlEncoding);
        return int(hc::permissions::ExecuteFileElevation(QJsonDocument::fromJson(Bytes).object()));
    }
    WriteTests Tests;return QTest::qExec(&Tests,Argc,Argv);
}
#include "tstWrites.moc"
