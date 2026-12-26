#include "stdafx.h"
#include "test.hpp"
#include "loopback.hpp"
#include "harness.hpp"
#include "UniqueLibs/remote/storageRoute.hpp"
#include "commonLibs/operations/fileOperation.hpp"
#include "commonLibs/operations/directoryPreparation.hpp"
#include "commonLibs/operations/writeRecovery.hpp"
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QDir>
#include <QFile>

using namespace hc::remote;
using namespace hc::remote::test;
using namespace hc::storage;
using namespace hc::operations;
using namespace std::chrono_literals;

int main(int argc, char **argv)
{
    QCoreApplication App(argc, argv);
    JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
    if (App.arguments().last() == "unit")
    {
        Locator A{LocatorKind::Plugin, "sftp://id/f/X"}, B{LocatorKind::Plugin, "sftp://id/f/x"};
        CHECK(FileOperationLane(A) != FileOperationLane(B));
        CHECK(FileOperationLane(A) == "path:" + FileOperationPath(A.root_));
        CHECK(FileOperationLane(A) != FileOperationLane({LocatorKind::Plugin, "sftp://id2/f/X"}));
        CHECK(FileOperationLane(A) != FileOperationLane({LocatorKind::Plugin, "hc://id/f/X"}));
        CHECK(RemoteComponent(" a%") == "%20a%25");
        for (auto Bad : {"CON", "aux.txt", "lpt1", "a:b", "a/b", "a\\b", "a ", "a.", "a*", "x\nz", "NUL.csv"})
            CHECK(!WindowsLeaf(Bad));
        CHECK(WindowsLeaf("- 한글 ' $()"));
        // Names of a server that Windows cannot hold still keep their extension and volume number.
        for (auto [From, To] : std::initializer_list<std::pair<const char *, const char *>>{{"a.7z", "a.7z"}, {"10:30.7z.001", "10_30.7z.001"},
                 {"a\\b?.zip", "a_b_.zip"}, {"CON", "_CON"}, {"nul.zip", "_nul.zip"}, {"x. .", "x"}, {"..", "_"}, {"", "_"}})
            CHECK(WindowsName(From) == To && WindowsLeaf(WindowsName(From)));
        for (auto [From, To] : std::initializer_list<std::pair<const char *, const char *>>{{"sftp://id/a/b", "sftp://id/a"}, {"sftp://id/a/b/", "sftp://id/a"},
                 {"sftp://id/a", "sftp://id/"}, {"sftp://id/", "sftp://id/"}, {"sftp://id", "sftp://id"}})
            CHECK(DirectoryPreparation::ParentOf({LocatorKind::Plugin, From}).root_ == To);
        CHECK(DirectoryPreparation::ParentOf({LocatorKind::Local, "C:\\a"}).root_ == "C:\\");
        auto Hold = Scheduler.TryReadPath(A.root_);
        CHECK(Hold);
        CHECK(FileOperationPath(A.root_).starts_with(FileOperationPath("sftp://id/f") + "\\"));
        return 0;
    }
    QTemporaryDir D;
    Server S;
    CHECK(D.isValid() && S.Start("resume"));
    auto Item = profiles::NewItem("loop", "127.0.0.1", "test");
    Item["auth"] = QJsonArray{QJsonObject{{"kind", "password"}}};
    auto Options = Item["advanced"].toObject();
    Options["allowExec"] = false;
    Options["parallel"] = 3;
    Item["advanced"] = Options;
    Item["port"] = S.port_;
    CHECK(Write(D.path(), {Item}));
    auto Id = Item["id"].toString();
    Harness H(D.path());
    auto Close = qScopeGuard([&] { H.Shutdown(); });
    Endpoint Host{std::shared_ptr<Client>(&H.client_, [](Client *) {}), Id};
    Host.answer_ = [&](auto No, const auto &Fields) { return H.AnswerPrompt(No, Fields); };
    Bindings Bind;
    Bind.endpoint_ = [&](QString) { return Host; };
    auto Root = *Parse("sftp://" + Id + "/");
    auto Remote = [&](QByteArray Name) { return *Child(Root, Name); };
    auto Local = [&](QString Name) {
        return Location{LocatorKind::Local, QDir::toNativeSeparators(D.filePath(Name)).toStdString()};
    };
    auto Dir = Location{LocatorKind::Local, QDir::toNativeSeparators(D.path()).toStdString()};
    auto Input = Local("source.bin");
    QByteArray Data(2097152 + 21771, Qt::Uninitialized);
    for (qsizetype I = 0; I < Data.size(); ++I)
        Data[I] = char(I % 251);
    QFile In(D.filePath("source.bin"));
    CHECK(In.open(QIODevice::WriteOnly) && In.write(Data) == Data.size());
    In.close();
    auto Route = [&](Location At) { return ResolveStorage(At, Intent::Write, {}, Bind).Value(); };
    auto Source = [&](Location At) {
        auto R = Route(At);
        auto E = R.reader_->Resolve(At, {}).get();
        if (!E.HasValue())
            qWarning() << "resolve" << At.root_ << E.Failure().code_;
        return OperationSource{E.Value(), R.reader_, R.writer_};
    };
    auto Run = [&](FileOperationRequest R, OperationContext C = {}) -> std::string {
        auto Hdl = SubmitFileOperation(Scheduler, std::move(R), C);
        if (!Hdl.HasValue())
            return Hdl.Failure().code_;
        if (Hdl.Value().completion_.wait_for(12s) != std::future_status::ready)
        {
            Scheduler.Cancel(Hdl.Value().id_);
            return "timeout";
        }
        auto Result = Hdl.Value().completion_.get();
        if (Result.snapshot_.state_ == JobState::Completed)
            return {};
        auto Code = Result.snapshot_.error_ ? Result.snapshot_.error_->code_ : StateName(Result.snapshot_.state_);
        qWarning() << "job" << Code;
        return Code;
    };
    auto Request = [&](Location From, Location To, std::string Name,
                       hc::operations::FileOperation Op = hc::operations::FileOperation::Copy) {
        FileOperationRequest R;
        R.operation_ = Op;
        R.sources_ = {Source(From)};
        R.destination_ = To;
        R.destinationWriter_ = Route(To).writer_;
        R.destinationName_ = Name;
        R.copyOptions_.verify_ = true;
        R.confirmDelete_ = false;
        return R;
    };
    auto ReplaceOwner = Request(Input, Root, "owned");
    ReplaceOwner.conflict_ = ConflictPolicy::Replace;
    auto Submitted = SubmitFileOperation(Scheduler, ReplaceOwner, {});
    CHECK(Submitted.HasValue() && Submitted.Value().completion_.wait_for(6s) == std::future_status::ready);
    const auto &Replaced = Submitted.Value().completion_.get();
    CHECK(Replaced.snapshot_.state_ == JobState::Completed && Replaced.cleanupErrors_.empty());
    CHECK(Replaced.items_.size() == 1 && Replaced.items_[0].error_ &&
          Replaced.items_[0].error_->code_ == "save.owner-changed" && Replaced.items_[0].destinationCommitted_);
    CHECK(Run(Request(Input, Root, "origin")).empty());
    CHECK(Run(Request(Remote("origin"), Dir, "download.bin")).empty());
    QFile Out(D.filePath("download.bin"));
    CHECK(Out.open(QIODevice::ReadOnly) && Out.readAll() == Data);
    Out.close();
    auto Copy = Request(Remote("origin"), Root, "dup");
    Copy.copyOptions_.verify_ = false;
    CHECK(Run(Copy).empty());
    CHECK(Run(Request(Remote("dup"), Root, "renamed", hc::operations::FileOperation::Move)).empty());
    CHECK(!Host.Stat(Remote("dup"), {}).HasValue() && Host.Stat(Remote("renamed"), {}).HasValue());
    CHECK(Run(Request(Remote("renamed"), Root, {}, hc::operations::FileOperation::Delete)).empty());
    CHECK(!Host.Stat(Remote("renamed"), {}).HasValue());
    for (auto Name : {"Alpha", "alpha", "NUL.txt", "download"})
        CHECK(Run(Request(Input, Root, Name)).empty());
    auto Clash = Request(Remote("Alpha"), Dir, {});
    Clash.sources_.push_back(Source(Remote("alpha")));
    CHECK(Run(Clash) == "windows-name-collision" && !QFile::exists(D.filePath("alpha")));
    CHECK(Run(Request(Remote("NUL.txt"), Dir, {})) == "windows-name-invalid");
    auto Interactive = Request(Remote("NUL.txt"), Dir, {});
    Interactive.fileLockInteractions_ = true;
    auto Pending = SubmitFileOperation(Scheduler, Interactive, {});
    CHECK(Pending.HasValue());
    const auto &Ticket = Pending.Value();
    auto WaitUntil = std::chrono::steady_clock::now() + 3s;
    for (;;)
    {
        auto State = Scheduler.Snapshot(Ticket.id_);
        CHECK(State.HasValue());
        if (State.Value().interaction_)
        {
            const auto &Prompt = *State.Value().interaction_;
            CHECK(Prompt.reason_ == "windows-name-invalid");
            CHECK(Scheduler.Reply(Ticket.id_, {Prompt.id_, InteractionChoice::Rename, "valid.txt"}).HasValue());
            break;
        }
        CHECK(std::chrono::steady_clock::now() < WaitUntil);
        std::this_thread::sleep_for(10ms);
    }
    CHECK(Ticket.completion_.wait_for(4s) == std::future_status::ready);
    CHECK(Ticket.completion_.get().snapshot_.state_ == JobState::Completed && QFile::exists(D.filePath("valid.txt")));

    auto Throttled = Request(Input, Root, "cancelled");
    Throttled.bytesPerSecondLimit_ = 524288;
    auto Work = SubmitFileOperation(Scheduler, Throttled, {});
    CHECK(Work.HasValue());
    const auto &Running = Work.Value();
    WaitUntil = std::chrono::steady_clock::now() + 4s;
    for (;;)
    {
        auto E = Host.Stat(Remote(".cancelled.hc-part"), {});
        if (E.HasValue() && E.Value().size_ > 0)
            break;
        CHECK(std::chrono::steady_clock::now() < WaitUntil);
        std::this_thread::sleep_for(20ms);
    }
    CHECK(!Scheduler.TryReadPath(Remote("cancelled").root_));
    CHECK(!Scheduler.TryReadPath(Root.root_));
    CHECK(Scheduler.TryReadPath(Remote("Cancelled").root_));
    CHECK(Scheduler.Cancel(Running.id_).HasValue());
    CHECK(Running.completion_.wait_for(4s) == std::future_status::ready);
    CHECK(Running.completion_.get().snapshot_.state_ == JobState::Cancelled);
    CHECK(!Host.Stat(Remote(".cancelled.hc-part"), {}).HasValue() && !Host.Stat(Remote("cancelled"), {}).HasValue());
    // Retain a real interrupted row across an SSH session teardown.
    auto Replay = Request(Input, Root, "recover");
    auto Original = Replay.sources_.front().entry_;
    OperationContext C;
    C.copyResumeSource_ = CopyResumeSource{Original.locator_, *Original.id_.revision_};
    WriteRecoveryRecord Last;
    C.writeCheckpoint_ = [&](const WriteRecoveryRecord &R, std::optional<uint64_t>) -> hc::storage::Result<uint64_t> {
        Last = DecodeWriteRecovery(EncodeWriteRecovery(R)).Value();
        return uint64_t(0);
    };
    auto Started = Replay.destinationWriter_->BeginCopy(Remote("recover"), {}, Replay.copyOptions_, C);
    CHECK(Started.HasValue());
    CHECK(Started.Value()->ConfigureCopy(Original, Replay.copyOptions_, C).HasValue());
    CHECK(Started.Value()->Append({reinterpret_cast<const std::byte *>(Data.constData()), 123456}, C).HasValue());
    CHECK(Started.Value()->SetMetadata({}, C).HasValue());
    CHECK(Last.phase_ == WritePhase::Writing);
    Started.Value().reset();
    for (auto Name : {"zero", "middle", "last"})
    {
        qInfo() << "drop" << Name;
        CHECK(Run(Request(Input, Root, Name)).empty());
        CHECK(Host.Stat(Remote(Name), {}).Value().size_ == Data.size());
    }
    C.remoteResume_ = std::make_shared<WriteRecoveryRecord>(Last);
    CHECK(Run(Replay, C).empty());
    CHECK(Last.phase_ == WritePhase::Finished);
    CHECK(Run(Request(Remote("download"), Dir, "received.bin", hc::operations::FileOperation::Move)).empty());
    QFile Received(D.filePath("received.bin"));
    CHECK(Received.open(QIODevice::ReadOnly) && Received.readAll() == Data && !Host.Stat(Remote("download"), {}).HasValue());
    CHECK(Run(Request(Input, Root, "changed")).empty());
    CHECK(In.exists() && Host.Stat(Remote("changed"), {}).HasValue());
    CHECK(Host.Stat(Remote(".changed.hc-part"), {}).HasValue());
    QFile Large(D.filePath("large.bin"));
    CHECK(Large.open(QIODevice::WriteOnly) && Large.resize(65 * 1024 * 1024));
    Large.close();
    auto Bounded = Request(Local("large.bin"), Root, "bounded");
    Bounded.copyOptions_.verify_ = false;
    CHECK(Run(Bounded).empty());
    CHECK(Host.Stat(Remote("bounded"), {}).Value().size_ == 65 * 1024 * 1024);
    auto Back = Request(Remote("bounded"), Dir, "bounded.bin");
    CHECK(Run(Back).empty());
    CHECK(QFileInfo(D.filePath("bounded.bin")).size() == 65 * 1024 * 1024);
    CHECK(S.Count("too-many-bytes") == 0);
    CHECK(!Run(Request(Input, Root, "lost", hc::operations::FileOperation::Move)).empty());
    CHECK(In.exists() && Host.Stat(Remote("lost"), {}).HasValue());
    CHECK(S.Count("sftp-drop") == 8);
    // 첫 묶음을 쓰다가 연결이 끊겨도 원본과 이전 임시 파일을 보존한다.
    FileOperationRequest Group;
    Group.destination_ = Root;
    Group.destinationWriter_ = Route(Root).writer_;
    auto Seed = [&](QString Prefix) {
        Group.sources_.clear();
        for (int I = 0; I < 6; ++I)
        {
            auto Name = Prefix + QString::number(I);
            QFile SourceFile(D.filePath(Name));
            if (!SourceFile.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
                SourceFile.write(QByteArray(4096, char(I))) != 4096) return false;
            SourceFile.close();
            Group.sources_.push_back(Source(Local(Name)));
        }
        return true;
    };
    CHECK(Seed("group-"));
    CHECK(Run(Group).empty());
    CHECK(S.Count("group-open-3") == 1 && S.Count("sftp-drop") == 9);
    CHECK(S.Count("cleaned-group") == 3);
    FileOperationRequest BackGroup;
    CHECK(QDir(D.path()).mkdir("returned"));
    BackGroup.destination_ = Local("returned");
    BackGroup.destinationWriter_ = Route(BackGroup.destination_).writer_;
    for (int I = 0; I < 6; ++I)
        BackGroup.sources_.push_back(Source(Remote("group-" + QByteArray::number(I))));
    CHECK(Run(BackGroup).empty() && S.Count("group-read-3") == 2);
    for (int I = 0; I < 6; ++I)
    {
        QFile OriginalFile(D.filePath(QString("group-%1").arg(I)));
        QFile Returned(D.filePath(QString("returned/group-%1").arg(I)));
        CHECK(OriginalFile.open(QIODevice::ReadOnly) && Returned.open(QIODevice::ReadOnly));
        CHECK(OriginalFile.readAll() == QByteArray(4096, char(I)) && Returned.readAll() == QByteArray(4096, char(I)));
    }
    CHECK(Seed("group-ok-") && Run(Group).empty());
    CHECK(S.Count("group-published") == 6);
    Group.conflict_ = ConflictPolicy::Skip;
    CHECK(Run(Group).empty() && S.Count("group-published") == 6);
    auto ExistingGroup = Group.sources_;
    CHECK(Seed("group-ok-mixed-"));
    Group.sources_[0] = ExistingGroup[0];
    Group.sources_[3] = ExistingGroup[3];
    CHECK(Run(Group).empty() && S.Count("group-published") == 10);
    Group.conflict_ = ConflictPolicy::Ask;
    CHECK(Seed("group-ok-partial-") && Run(Group).empty());
    CHECK(S.Count("group-published") == 14 && S.Count("cleaned-unknown") == 1);
    CHECK(Seed("group-limit-") && Run(Group).empty());
    CHECK(S.Count("group-limit") == 2);
    CHECK(Seed("group-race-") && Run(Group) == "save.changed");
    auto Added = Host.Stat(Remote("group-race-0"), {});
    CHECK(Added.HasValue() && Added.Value().size_ == 5);
    CHECK(!Host.Stat(Remote("group-race-1"), {}).HasValue());
    CHECK(Seed("group-lost-") && Run(Group) == "save.publication-unconfirmed");
    CHECK(Host.Stat(Remote("group-lost-0"), {}).HasValue());
    CHECK(Host.Stat(Remote("group-lost-1"), {}).HasValue());
    CHECK(!Host.Stat(Remote("group-lost-2"), {}).HasValue());
    auto AtBoundary = [&](FileOperationRequest Copy, QByteArray Event, bool Offline) {
        OperationContext C;
        C.flushFileContents_ = true;
        auto Ticket = SubmitFileOperation(Scheduler, std::move(Copy), C);
        if (!Ticket.HasValue()) return false;
        auto& Handle = Ticket.Value();
        auto Until = std::chrono::steady_clock::now() + 12s;
        while (!S.Count(Event))
            if (Handle.completion_.wait_for(0s) == std::future_status::ready || std::chrono::steady_clock::now() >= Until)
                return false;
        qInfo() << "cancel at" << Event;
        if (!Scheduler.Cancel(Handle.id_).HasValue()) return false;
        if (Offline) S.Stop();
        else if (S.process_.write("\n") != 1 || !S.process_.waitForBytesWritten(3000)) return false;
        if (Handle.completion_.wait_for(15s) != std::future_status::ready) {
            qWarning() << "cleanup timeout" << Event;
            return false;
        }
        const auto& Result = Handle.completion_.get();
        qInfo() << Event << StateName(Result.snapshot_.state_) << (Result.snapshot_.error_ ? Result.snapshot_.error_->code_.c_str() : "-");
        for (const auto& Error : Result.cleanupErrors_) qInfo() << "cleanup" << Error.code_.c_str();
        if (Offline) return !Result.cleanupErrors_.empty();
        auto Missing = [&](QByteArray Name) {
            auto E = Host.Stat(Remote(Name), {});
            return !E.HasValue() && E.Failure().category_ == ErrorCategory::NotFound;
        };
        return Result.snapshot_.state_ == JobState::Cancelled && Result.cleanupErrors_.empty()
            && Missing(Event) && Missing("." + Event + ".hc-part");
    };
    auto Block = Request(Local("group-0"), Root, "cancel-block");
    Block.copyOptions_.verify_ = false;
    auto Flush = Block;
    Flush.destinationName_ = "cancel-fsync";
    bool FlushOk = AtBoundary(Flush, "cancel-fsync", false);
    bool BlockOk = AtBoundary(Block, "cancel-block", false);
    CHECK(Seed("group-cancel-") && AtBoundary(Group, "cancel-disconnected", true));
    CHECK(BlockOk && FlushOk);
    return 0;
}
