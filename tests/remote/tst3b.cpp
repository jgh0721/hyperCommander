#include "stdafx.h"
#include "test.hpp"
#include "loopback.hpp"
#include "harness.hpp"
#include "storage/write.hpp"
#include "pluginHost/remote/files.hpp"
#include "UniqueLibs/remote/renameBatch.hpp"
#include <QTemporaryDir>
#include <QScopeGuard>

using namespace hc::remote;
using namespace hc::remote::test;
using namespace hc::storage;
// Names in a batch may depend on each other. Each file is recognized by its size.
static int renameCases(const Endpoint &Host, const std::shared_ptr<IWritableStorage> &Writer, const Location &Root)
{
    using namespace hc::operations;
    const auto At = [&](const QByteArray &Name) { return *Child(Root, Name); };
    const auto Size = [&](const QByteArray &Name) -> qint64 {
        const auto Entry = Host.Stat(At(Name), {});
        return Entry.HasValue() ? qint64(Entry.Value().size_) : -1;
    };
    const QList<QByteArray> Names{"r1", "r2", "r3"};
    for (int I = 0; I < 3; ++I)
    {
        auto Made = Writer->BeginWrite(At(Names[I]), {}, {});
        CHECK(Made.HasValue() && Made.Value()->Append(std::vector<std::byte>(I + 1), {}).HasValue()
              && Made.Value()->Commit({}).HasValue());
    }
    const auto Run = [&](const QList<std::pair<QByteArray, QByteArray>> &Moves, int Steps = 100) {
        panel::RenameBatch Batch;
        Batch.writer_ = Writer;
        for (const auto &[From, To] : Moves)
            Batch.moves_.emplace_back(Host.Stat(At(From), {}).Value(), At(To));
        JobStep Last;
        do
            Last = Batch.Advance({});
        while (--Steps && Last.next_ == JobStep{}.next_);
        const auto Left = Batch.Finalize(Last.next_);
        if (!Left.empty())
            qWarning() << "rename finalize" << Left.front().code_;
        return Left.empty() ? Last.next_ : JobState::Failed;
    };
    // A chain moves from its free end, whichever order the user chose.
    CHECK(Run({{"r1", "r2"}, {"r2", "r3"}, {"r3", "r4"}}) == JobState::Completed);
    CHECK(Size("r1") < 0 && Size("r2") == 1 && Size("r3") == 2 && Size("r4") == 3);
    CHECK(Run({{"r3", "r2"}, {"r4", "r3"}, {"r2", "r1"}}) == JobState::Completed);
    CHECK(Size("r1") == 1 && Size("r2") == 2 && Size("r3") == 3 && Size("r4") < 0);
    // A ring and a swap in one batch with an independent name.
    CHECK(Run({{"r1", "r2"}, {"r2", "r3"}, {"r3", "r1"}}) == JobState::Completed);
    CHECK(Size("r1") == 3 && Size("r2") == 1 && Size("r3") == 2);
    CHECK(Run({{"r1", "r2"}, {"r3", "r5"}, {"r2", "r1"}}) == JobState::Completed);
    CHECK(Size("r1") == 1 && Size("r2") == 3 && Size("r5") == 2);
    // Stopping right after the first step gives the parked file its own name back.
    CHECK(Run({{"r1", "r2"}, {"r2", "r1"}}, 1) != JobState::Failed);
    CHECK(Size("r1") == 1 && Size("r2") == 3);
    // A target used by a file outside the batch is never replaced.
    CHECK(Run({{"r1", "r2"}, {"r2", "r5"}}) == JobState::Failed);
    CHECK(Size("r1") == 1 && Size("r2") == 3 && Size("r5") == 2);
    for (const auto *Name : {"r1", "r2", "r5"})
        CHECK(Writer->Remove(Host.Stat(At(Name), {}).Value(), {}).HasValue());
    return 0;
}
// Exercise policy, request validation and yielding without running a shell.
static int commandCases()
{
    struct Simulator
    {
        HcSftpEntry entry_{};
        QList<QByteArray> commands_;
        QByteArray shell_ = "/bin/sh", output_;
        int serviced_ = 0;
        bool lost_ = false;
    } S;
    S.entry_.type = 1;
    HcSshApi Api{};
    Api.file = [](void *P, HcSftpRequest *Q, const HcSshCallbacks *) -> int {
        if (Q->op != HC_SFTP_STAT)
            return 8;
        Q->entry(Q->context, &static_cast<Simulator *>(P)->entry_);
        return 0;
    };
    Api.exec = [](void *P, HcSshBytes Cmd, const HcSshCallbacks *C, HcSshBytes *Out, uint32_t *Code) -> int {
        auto &S = *static_cast<Simulator *>(P);
        S.commands_ << FileRequest::copy(Cmd);
        auto &Text = S.commands_.last();
        C->serviceFiles(C->serviceContext);
        if (Text.contains("; cp ") && S.lost_)
            return HC_SSH_LINK;
        S.output_ = Text.startsWith("printf") ? S.shell_
                    : Text.contains("; cp ")  ? QByteArray("hc-ok")
                    : Text.contains("wc -l")  ? QByteArray(" 137\n")
                                              : QByteArray(64, 'a');
        *Out = FileRequest::view(S.output_);
        *Code = 0;
        return 0;
    };
    auto Id = profiles::NewId(), Epoch = profiles::NewId();
    auto Root = *Parse("sftp://" + Id + "/");
    const QByteArray Name = "- a'한글\n$( )";
    auto Source = Uri(*Child(Root, Name)), Stage = Uri(*Child(Root, ".x.hc-part"));
    QMap<QString, QPair<QByteArray, quint64>> D, F;
    F["handle"] = {"/.x.hc-part", 1};
    Work W;
    W.number_ = 1;
    W.wake_ = [] {};
    W.request_ = {"fs.copy", Id, 0, 150, {{1, Stage}, {2, Epoch}, {3, Source}, {4, "handle"}}, profiles::NewId()};
    W.Queued(true);
    CHECK(W.Remaining() > 60000);
    W.Queued(false);
    CHECK(W.Remaining() <= 150 && W.Remaining() > 0);
    W.request_.timeoutMs_ = 5000;
    W.TransferProgress();
    CHECK(W.Remaining() > 4000);
    FileRequest R{W, Epoch, D, F, true, true, false};
    HcSshCallbacks C{};
    W.request_.args_.insert(5, R.revision(S.entry_, Source));
    R.yield_ = [&](bool InCommand) {
        if (InCommand)
            ++S.serviced_;
    };
    CHECK(R.Run(&Api, &S, C) && W.replies_.last().kind_ == Kind::Response);
    CHECK(S.serviced_ == 2 && S.commands_.last() == Interruptible("cp -- " + Quote("/" + Name) + " '/.x.hc-part'", "printf '%s' hc-ok"));
    S.lost_ = true;
    CHECK(!R.Run(&Api, &S, C) && W.replies_.last().Fields().value(2).toString() == "copy.uncertain");
    W.request_.op_ = "fs.hash";
    W.request_.args_ = {{1, Source}, {5, R.revision(S.entry_, Source)}, {6, 67108864}};
    CHECK(R.Run(&Api, &S, C) && W.replies_.last().kind_ == Kind::Response);
    CHECK(S.commands_.last() == Interruptible("head -c 67108864 < " + Quote("/" + Name) + " | sha256sum"));
    S.entry_.length = 3ULL << 30;
    W.request_.op_ = "view.lines";
    W.request_.args_ = {{1, Source}, {3, qint64(3000000000)}, {5, R.revision(S.entry_, Source)}};
    CHECK(R.Run(&Api, &S, C) && W.replies_.last().kind_ == Kind::Response);
    CHECK(W.replies_.last().Fields().value(1).toInteger() == 137);
    CHECK(S.commands_.last().contains("head -c 3000000000 < " + Quote("/" + Name)) && S.commands_.last().contains("wc -l"));
    R.allowExec_ = false;
    S.commands_.clear();
    CHECK(R.Run(&Api, &S, C) && W.replies_.last().kind_ == Kind::Error && S.commands_.empty());
    R.allowExec_ = true;
    ++S.entry_.mtime;
    CHECK(R.Run(&Api, &S, C) && W.replies_.last().kind_ == Kind::Error && S.commands_.empty());
    --S.entry_.mtime;
    S.shell_ = "cmd.exe";
    S.commands_.clear();
    CHECK(R.Run(&Api, &S, C) && W.replies_.last().kind_ == Kind::Error && S.commands_.size() == 1);
    R.windows_ = true;
    S.commands_.clear();
    CHECK(R.Run(&Api, &S, C) && W.replies_.last().kind_ == Kind::Error && S.commands_.empty());
    return 0;
}
int main(int argc, char **argv)
{
    QCoreApplication App(argc, argv);
    if (App.arguments().last() == "unit")
    {
        CHECK(PosixShell("/bin/sh") && PosixShell("-bash") && !PosixShell("cmd.exe") && !PosixShell("powershell.exe"));
        CHECK(Quote("/- '한글\n$( )") == "'/- '\\''한글\n$( )'");
        CHECK(Quote("-option").isEmpty());
        CHECK(commandCases() == 0);
        SaveBaseline B{{}, 64ULL * 1024 * 1024, 100000};
        CHECK(B.NeedsHash(1000, 201000, 101000));
        ++B.length_;
        CHECK(!B.NeedsHash(199000, 201000, 101000));
        CHECK(B.NeedsHash(200000, 201000, 101000));
        CHECK(B.NeedsHash(201000, 201000, 101000));
        CHECK(B.NeedsHash(1000, 0, 101000));
        return 0;
    }
    QTemporaryDir D;
    Server S;
    CHECK(D.isValid() && S.Start("resume"));
    auto Item = profiles::NewItem("loop", "127.0.0.1", "test");
    Item["auth"] = QJsonArray{QJsonObject{{"kind", "password"}}};
    auto Options = Item["advanced"].toObject();
    Options["allowExec"] = false;
    Item["advanced"] = Options;
    Item["port"] = S.port_;
    CHECK(Write(D.path(), {Item}));
    auto Id = Item["id"].toString();
    Harness H(D.path());
    auto Close = qScopeGuard([&] { H.Shutdown(); });
    Endpoint Host{std::shared_ptr<Client>(&H.client_, [](Client *) {}), Id};
    Host.answer_ = [&](auto No, const auto &Fields) { return H.AnswerPrompt(No, Fields); };
    auto Writer = MakeWriter(Host);
    auto Root = *Parse("sftp://" + Id + "/");
    auto File = [&](QByteArray Name) { return *Child(Root, Name); };
    auto Target = File("out");
    std::vector<std::byte> Data(3500001);
    for (size_t I = 0; I < Data.size(); ++I)
        Data[I] = std::byte(I % 251);
    auto Start = Writer->BeginCopy(Target, {}, CopyOptions{true, true}, {});
    if (!Start.HasValue())
        qWarning() << Start.Failure().code_;
    CHECK(Start.HasValue());
    auto &W = *Start.Value();
    CHECK(W.Append(Data, {}).HasValue() && W.RecordSourceBytes(Data, {}).HasValue());
    for (;;)
    {
        auto V = W.VerifyContent({});
        if (!V.HasValue())
            qWarning() << V.Failure().code_;
        CHECK(V.HasValue());
        if (V.Value())
            break;
    }
    CHECK(W.SetMetadata({1234000}, {}).HasValue());
    auto Posted = W.Commit({});
    if (!Posted.HasValue())
        qWarning() << Posted.Failure().code_;
    CHECK(Posted.HasValue());
    CHECK(Host.Stat(File(".out.hc-part"), {}).Value().size_ == 8);
    auto E = Host.Stat(Target, {});
    CHECK(E.HasValue() && E.Value().size_ == Data.size() && E.Value().modifiedUtcMs_ == 1234000);
    auto ServerOutput = Writer->BeginCopy(File("copy"), {}, {}, {});
    CHECK(ServerOutput.HasValue());
    CHECK(ServerOutput.Value()->ConfigureCopy(E.Value(), {}, {}).HasValue());
    ServerCopyKey Key{};
    Key.server_ = Host.Id().value_;
    CHECK(!ServerOutput.Value()->AppendFromServer(Key, 0, Data.size(), {}).Value().supported_);
    Key.protocol_ = ServerCopyKey::Protocol::Sftp;
    auto Copied = ServerOutput.Value()->AppendFromServer(Key, 0, Data.size(), {});
    CHECK(Copied.HasValue() && Copied.Value().supported_ && Copied.Value().bytes_ == Data.size());
    CHECK(ServerOutput.Value()->Commit({}).HasValue());
    auto Clash = Writer->BeginWrite(Target, {}, {});
    CHECK(Clash.HasValue() && !Clash.Value()->Commit({}).HasValue() && Clash.Value()->Abort().HasValue());
    CHECK(E.Value().hints_.at("posix.mode") == std::to_string(0100644));
    CHECK(SetPermissions(Host, E.Value(), 0755, {}).HasValue());
    CHECK(!Writer->Remove(E.Value(), {}).HasValue());
    auto Current = Host.Stat(Target, {});
    CHECK(Current.HasValue() && Current.Value().hints_.at("posix.mode") == std::to_string(0100755));
    auto Replace = Writer->BeginWrite(Target, {true, Current.Value().id_.revision_}, {});
    CHECK(Replace.HasValue() && Replace.Value()->Commit({}).HasValue());
    CHECK(Host.Stat(Target, {}).Value().hints_.at("posix.mode") == std::to_string(0100755));
    auto Link = Host.Stat(File("script-link"), {});
    CHECK(Link.HasValue());
    auto Linked = MakeReader(Host)->OpenRead(Link.Value().id_, {}).get();
    CHECK(Linked.HasValue() && Linked.Value()->Read(16, {}).get().Value().eof_);
    auto Edit = Writer->BeginWrite(File("script-link"), {true, Link.Value().id_.revision_}, {});
    CHECK(Edit.HasValue() && Edit.Value()->Append(Data, {}).HasValue() && Edit.Value()->Commit({}).HasValue());
    CHECK(Host.Stat(File("script-link"), {}).Value().attributes_ & 0x400);
    CHECK(Host.Stat(Target, {}).Value().size_ == Data.size());
    auto Name = File("- '한글\n$( )");
    CHECK(Writer->Rename(Host.Stat(Target, {}).Value(), Name, {}).HasValue());
    CHECK(Writer->Remove(Host.Stat(Name, {}).Value(), {}).HasValue());
    CHECK(Writer->MakeDirectory(File("dir"), {}).HasValue());
    CHECK(Writer->Remove(Host.Stat(File("dir"), {}).Value(), {}).HasValue());
    CHECK(Writer->Remove(Host.Stat(File("link"), {}).Value(), {}).HasValue());
    CHECK(Host.Stat(File("file0"), {}).HasValue());
    if (const auto Code = renameCases(Host, Writer, Root))
        return Code;
    auto Denied = Writer->BeginWrite(File("denied"), {}, {});
    CHECK(!Denied.HasValue() && Denied.Failure().category_ == ErrorCategory::AccessDenied);
    auto Full = Writer->BeginWrite(File("full"), {}, {});
    CHECK(Full.HasValue() && !Full.Value()->Append(Data, {}).HasValue());
    CHECK(Full.Value()->Abort().HasValue());
    auto Lost = Writer->BeginWrite(File("lost"), {}, {});
    CHECK(Lost.HasValue());
    auto Unknown = Lost.Value()->Commit({});
    CHECK(!Unknown.HasValue() && Unknown.Failure().code_ == "save.publication-unconfirmed");
    CHECK(Host.Stat(File("lost"), {}).HasValue());
    // The server waits for its disk only while the delayed write setting is off.
    for (const bool Flush : {true, false})
    {
        OperationContext Context;
        Context.flushFileContents_ = Flush;
        auto Small = Writer->BeginWrite(File(Flush ? "flush-now" : "flush-later"), {}, Context);
        CHECK(Small.HasValue() && Small.Value()->Append(std::span(Data).first(64), Context).HasValue() && Small.Value()->Commit(Context).HasValue());
        CHECK(S.Count("flushed") == 1);
    }
    return 0;
}
