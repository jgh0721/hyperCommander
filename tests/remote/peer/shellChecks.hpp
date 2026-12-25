#pragma once

/// 모듈
#include "UniqueLibs/remote/peer/host/shell.hpp"
#include "../screen.hpp"
#include <tlhelp32.h>

namespace hc::remote::test
{
// Consoles that this process, the PC with the shells, still runs.
inline int consoles()
{
    Handle Snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W Entry{sizeof Entry};
    int Count = 0;
    for (BOOL More = Process32FirstW(Snapshot.value_, &Entry); More; More = Process32NextW(Snapshot.value_, &Entry))
        Count += Entry.th32ParentProcessID == GetCurrentProcessId() && !_wcsicmp(Entry.szExeFile, L"cmd.exe");
    return Count;
}

// A build that the other PC runs without a screen.
struct Build
{
    ShellSession job_;
    QByteArray output_;
    QString failed_;
    bool ended_ = false, lost_ = false;
    std::optional<int> code_;
    Build(std::shared_ptr<Client> C, QString Id, QString Project, QString Builder, QString Output) : job_(C, Id)
    {
        QObject::connect(&job_, &ShellSession::Failed, [this](QString Code) { failed_ = Code; });
        QObject::connect(&job_, &ShellSession::Ended, [this](bool Lost, std::optional<int> Code) {
            ended_ = true;
            lost_ = Lost;
            code_ = Code;
        });
        QObject::connect(&job_, &ShellSession::Output, [this](QByteArray Bytes) {
            output_ += Bytes;
            job_.Applied(Bytes.size());
        });
        job_.Build(Project, Builder, Output);
    }
    bool Done(int Ms = 15000) { return until([&] { return ended_ || !failed_.isEmpty(); }, Ms); }
};

// A small program stands in for Python. HC_TEST_REAL_SPHINX=1 uses the environment of this user instead.
inline int buildChecks(const std::shared_ptr<Client>& Connection, const QString& Pc, const QString& Dir, peer::Receiver& Receiver, const QByteArray& Peer)
{
    QTemporaryDir Runtime;
    const auto Old = qgetenv("HC_RST_RUNTIME_DIR");
    const auto Restore = qScopeGuard([&] { qputenv("HC_RST_RUNTIME_DIR", Old); });
    qputenv("HC_RST_RUNTIME_DIR", Runtime.path().toUtf8());
    const auto Project = Dir + "/문서 폴더", Output = Project + "/_build/한글 결과";
    CHECK(QDir().mkpath(Project));
    const auto Refused = [&](QString Builder, QString Where, QString To) {
        Build One(Connection, Pc, Where, Builder, To);
        return One.Done() ? One.failed_ : QString("none");
    };
    CHECK(Refused("html", Project, Output) == "build.project");
    const auto Write = [](const QString& Name, const QByteArray& Text) {
        QFile File(Name);
        return File.open(QIODevice::WriteOnly) && File.write(Text) == Text.size();
    };
    CHECK(Write(Project + "/conf.py", "project = 'x'\n"));
    CHECK(Refused("html", Project, Output) == "build.python" && !QFileInfo::exists(Output));
    const auto Python = Runtime.filePath(".venv/Scripts/python.exe");
    CHECK(QDir().mkpath(QFileInfo(Python).path()) && Write(Runtime.filePath("ready.marker"), "x")
        && QFile::copy(QCoreApplication::applicationDirPath() + "/hc_remote_build_tool.exe", Python));
    // Names that could become an option or another command never start.
    for (const auto& Name : {"", "-D", "html -W", "html&calc", "..\\x"}) CHECK(Refused(Name, Project, Output) == "peer.scope");
    CHECK(Refused("html", "relative", Output) == "peer.scope" && Refused("html", Project, "relative") == "peer.scope");
    CHECK(Write(Dir + "/taken", "x") && Refused("html", Project, Dir + "/taken/below") == "build.output");

    Build Good(Connection, Pc, Project, "text", Output);
    CHECK(Good.Done() && Good.ended_ && !Good.lost_ && Good.code_ == 0);
    CHECK(Good.output_ == ("args|-X|utf8|-m|sphinx|-b|text|" + Project + "|" + Output + "\nfolder|" + QDir::toNativeSeparators(Project)
        + "\ninput closed\nunbuffered|1\n").toUtf8());
    Build Make(Connection, Pc, Project, "latexpdf", Output);
    CHECK(Make.Done() && Make.output_.contains("|-M|latexpdf|"));
    Build Bad(Connection, Pc, Project, "man", Output);
    CHECK(Bad.Done() && !Bad.lost_ && Bad.code_ == 3 && Bad.output_.endsWith("error on the other channel\n"));

    // The link breaks during the build. It goes on, and no line is lost or repeated.
    Build Slow(Connection, Pc, Project, "epub", Output);
    CHECK(until([&] { return Slow.output_.contains("line-10."); }));
    Receiver.Disconnect(Peer);
    CHECK(Slow.Done(30000) && !Slow.lost_ && Slow.code_ == 0);
    for (int I = 1; I <= 60; ++I) CHECK(Slow.output_.count("line-" + QByteArray::number(I) + ".") == 1);

    // Closing the window stops the build and everything that it started.
    const auto Running = [&] {
        Handle Snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
        PROCESSENTRY32W Entry{sizeof Entry};
        int Count = 0;
        for (BOOL More = Process32FirstW(Snapshot.value_, &Entry); More; More = Process32NextW(Snapshot.value_, &Entry))
            if (!_wcsicmp(Entry.szExeFile, L"python.exe")) {
                Handle One(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Entry.th32ProcessID));
                wchar_t Path[1024];
                DWORD Size = 1024;
                Count += One && QueryFullProcessImageNameW(One.value_, 0, Path, &Size)
                    && !QDir::fromNativeSeparators(QString::fromWCharArray(Path)).compare(QFileInfo(Python).canonicalFilePath(), Qt::CaseInsensitive);
            }
        return Count;
    };
    {
        Build Stopped(Connection, Pc, Project, "singlehtml", Output);
        CHECK(until([&] { return Stopped.output_.contains("child started"); }) && Running() == 2);
    }
    CHECK(until([&] { return !Running(); }, 5000));

    if (qEnvironmentVariableIsSet("HC_TEST_REAL_SPHINX")) {
        qunsetenv("HC_RST_RUNTIME_DIR");
        CHECK(Write(Project + "/index.rst", QString("제목\n====\n\n본문\n").toUtf8()));
        Build Real(Connection, Pc, Project, "html", Output);
        CHECK(Real.Done(40000));
        printf("%s\nexit %d %s\n", Real.output_.constData(), Real.code_.value_or(-1), qPrintable(Real.failed_));
        CHECK(Real.code_ == 0 && QFileInfo(Output + "/index.html").size() > 1000);
    }
    return 0;
}

// The real receiver, client broker and console host. Everything stays on localhost.
inline int shellChecks(const QByteArray& Host, const QByteArray& Pin, const QByteArray& User, const QByteArray& Public, bool Allowed)
{
    QTemporaryDir T, Shared;
    CHECK(T.isValid() && Shared.isValid());
    const auto Dir = QFileInfo(Shared.path()).canonicalFilePath();
    const auto A = QUuid::createUuid().toRfc4122();
    const auto B = QUuid::createUuid().toString(QUuid::WithoutBraces);
    pair::Registry Store(T.filePath("allow"));
    pair::Pending P{{A, "Client", "host", Public, "notify", "admin"}, {7, {Dir}, true, Allowed}, QByteArray(32, 'X'), 60000};
    CHECK(Store.Stage(P, 0) && Store.Authenticate(A, Public, QByteArray(32, 'Y'), true, 1));
    auto Auth = std::make_shared<peer::policy::Authority>(Store);
    peer::policy::Grant Grant{A, Public, 7, {*peer::policy::Root::Capture(Dir)}, true};
    Grant.terminal_ = Allowed;
    CHECK(Auth->Install(Grant));
    peer::Lookup Find = [Auth](const peer::Principal&) { return Auth; };
    peer::Options O;
    QSemaphore Ready;
    quint16 Port = 0;
    O.enabled_ = true;
    O.bind_ = "127.0.0.1";
    O.port_ = 0;
    O.registry_ = &Store;
    O.hostPrivate_ = Host;
    O.ready_ = [&](quint16 Value, quint32) { Port = Value; Ready.release(); };
    peer::Browse Files(Find);
    Files.Bind(O);
    peer::Shells Consoles;
    Consoles.Bind(O, Find);
    auto Receiver = std::make_unique<peer::Receiver>(O);
    CHECK(Ready.tryAcquire(1, 8000) && peer::SaveComputer(T.path(), {B, "PC", "127.0.0.1", Port, Pin, A}, User));
    auto Connection = std::make_shared<Client>(T.path());
    auto Shutdown = qScopeGuard([&] { Connection->Submit({"shutdown"}).result_.waitForFinished(); });
    auto Call = [&](QCborMap Args, QString Op = "shell") { return Connection->Wait(Connection->Submit({Op, B, 0, 10000, Args})); };
    auto Code = [](const Frame& F) { return F.kind_ == Kind::Error ? F.Fields().value(2).toString() : QString(); };

    Screen Shell(Connection, B, {100, 30}, Dir, "cmd");
    if (!Allowed) {
        CHECK(!Shell.Ready(">") && Shell.failed_ == "shell.unavailable" && !consoles());
        Build Refused(Connection, B, Dir, "html", Dir + "/out");
        CHECK(Refused.Done() && Refused.failed_ == "shell.unavailable" && !QFileInfo::exists(Dir + "/out"));
        return 0;
    }
    CHECK(Shell.Ready(">") && Shell.shell_.Shell() == "cmd" && consoles() == 1);
    Shell.shell_.Send(QByteArray("echo 한글-%CD:~0,2%-끝\r"));
    CHECK(Shell.Shows(("한글-" + Dir.left(2) + "-끝").toUtf8()));
    Shell.shell_.Resize({132, 43});
    Shell.shell_.Send("mode con\r");
    CHECK(Shell.Shows("132"));

    // The reader waits. Files, keys and a second reader do not wait for it.
    until([] { return false; }, 300);
    QElapsedTimer Clock;
    Clock.start();
    for (int I = 0; I < 10; ++I) CHECK(Call({{1, "hc://" + B + "/" + Dir}}, "fs.stat").kind_ == Kind::Response);
    printf("10 fs.stat beside a waiting read: %lld ms\n", Clock.elapsed());
    CHECK(Clock.elapsed() < 2000);
    QList<double> Times;
    for (int I = 0; I < 60; ++I) Times << Shell.Echo();
    print("PC echo", Times);
    std::ranges::sort(Times);
    CHECK(Times[Times.size() * 95 / 100] <= 60);
    // Keys keep their pace beside a 64 MiB file on the same link.
    {
        QFile File(Dir + "/large");
        CHECK(File.open(QIODevice::WriteOnly) && File.resize(64 << 20));
        File.close();
        std::atomic_bool Done = false, Good = false;
        std::jthread Transfer([&] {
            const auto Finish = qScopeGuard([&] { Done = true; });
            Endpoint E{Connection, B};
            E.peer_ = true;
            storage::OperationContext Context;
            Context.maxReadBytes_ = 4 << 20;
            auto Reader = MakeReader(E);
            auto Entry = Reader->Resolve(*Parse("hc://" + B + "/" + Dir + "/large"), Context).get();
            if (!Entry.HasValue()) return;
            auto From = Reader->OpenRead(Entry.Value().id_, Context).get();
            for (int I = 0; I < 16; ++I) {
                if (!From.HasValue()) return;
                auto Chunk = From.Value()->Read(4 << 20, Context).get();
                if (!Chunk.HasValue() || Chunk.Value().bytes_.size() != 4 << 20) return;
            }
            Good = true;
        });
        Clock.restart();
        Times.clear();
        while (!Done) Times << Shell.Echo();
        printf("PC download: %.0f MiB/s\n", 64e9 / Clock.nsecsElapsed());
        CHECK(Good && !Times.isEmpty());
        print("PC echo during download", Times);
        std::ranges::sort(Times);
        CHECK(Times[Times.size() * 95 / 100] <= 60);
    }
    Shell.shell_.Send("\r");

    // The link breaks in the middle of the output. The shell keeps running and nothing is lost or repeated.
    Shell.output_.clear();
    Shell.shell_.Send("for /l %i in (1,1,60) do @(echo line-%i. & ping -n 1 -w 1 127.0.0.1 >nul)\r");
    CHECK(Shell.Shows("line-10."));
    Receiver->Disconnect(A);
    CHECK(Shell.Shows("line-60.") && !Shell.ended_ && consoles() == 1);
    // cmd repeats the running command in the window title.
    static const QRegularExpression Title("\x1b\\]0;[^\x07]*\x07");
    const auto Lines = QString::fromUtf8(Shell.output_).remove(Title);
    for (int I = 1; I <= 60; ++I) CHECK(Lines.count("line-" + QString::number(I) + ".") == 1);
    Shell.shell_.Send("echo again-%PROCESSOR_LEVEL%-\r");
    CHECK(until([&] { return Shell.output_.count("again-") >= 2; }));

    // The broker of this computer dies. A new one finds the shell again.
    {
        const auto Status = Connection->Wait(Connection->Submit({"status"})).Fields().value(1).toString();
        Handle Broker(OpenProcess(PROCESS_TERMINATE, FALSE, Status.section('-', 0, 0).toUInt()));
        CHECK(Broker && TerminateProcess(Broker.value_, 1));
        until([] { return false; }, 100);
        Shell.shell_.Send("lost");
        CHECK(until([&] {
            if (!Shell.output_.contains("back-1")) Shell.shell_.Send("echo back-%NUMBER_OF_PROCESSORS:~0,0%1\r");
            until([] { return false; }, 200);
            return Shell.output_.contains("back-1") || Shell.ended_;
        }) && !Shell.ended_ && consoles() == 1);
    }

    // A second program on this computer has its own shells. They end with it.
    const auto Open = Call({{2, "open"}, {3, "cmd"}, {5, 80}, {6, 24}});
    const auto Id = Open.Fields().value(1).toString();
    CHECK(Open.kind_ == Kind::Response && !Id.isEmpty() && consoles() == 2);
    {
        auto Second = std::make_shared<Client>(T.path());
        for (auto Mode : {"read", "send", "resize", "close"}) {
            auto F = Second->Wait(Second->Submit({"shell", B, 0, 5000, {{1, Id}, {2, Mode}, {3, QByteArray("x")}, {5, 9}, {6, 9}}}));
            CHECK(Code(F) == "link.failed");
        }
        CHECK(Code(Second->Wait(Second->Submit({"shell.resume", B, 0, 5000, {{1, Id}, {3, 0}}}))) == "link.failed");
        CHECK(Second->Wait(Second->Submit({"shell", B, 0, 10000, {{2, "open"}, {3, "cmd"}, {5, 80}, {6, 24}}})).kind_ == Kind::Response);
        CHECK(consoles() == 3);
    }
    CHECK(until([] { return consoles() == 2; }));

    // An answer without output comes after the requested time only.
    until([] { return false; }, 500);
    qint64 Position = 0;
    for (;;) {
        auto F = Call({{1, Id}, {2, "read"}, {3, Position}});
        CHECK(F.kind_ == Kind::Response && !F.Fields().value(4).toBool());
        const auto Size = F.Fields().value(3).toByteArray().size();
        if (!Size) break;
        Position += Size;
    }
    Clock.restart();
    auto Empty = Call({{1, Id}, {2, "read"}, {3, Position}, {7, 700}});
    CHECK(Empty.kind_ == Kind::Response && Empty.Fields().value(3).toByteArray().isEmpty() && Clock.elapsed() >= 650);
    // Only the newest reader waits, and a cancelled one leaves no trace.
    const Request Read{"shell", B, 0, 30000, {{1, Id}, {2, "read"}, {3, Position}, {7, 20000}}};
    auto Old = Connection->Submit(Read);
    until([] { return false; }, 200);
    auto New = Connection->Submit(Read);
    CHECK(until([&] { return Old.result_.isFinished(); }, 3000) && Code(Old.result_.result()) == "cancel");
    Connection->Cancel(New.id_);
    CHECK(until([&] { return New.result_.isFinished(); }, 3000) && Code(New.result_.result()) == "cancel");
    CHECK(Call({{1, Id}, {2, "close"}}).kind_ == Kind::Response && until([] { return consoles() == 1; }));

    CHECK(!buildChecks(Connection, B, Dir, *Receiver, A));
    std::vector<std::unique_ptr<Screen>> Many;
    for (int I = 0; I < 15; ++I) Many.push_back(std::make_unique<Screen>(Connection, B, QSize(80, 24), Dir, "cmd"));
    for (auto& One : Many) CHECK(One->Ready(">"));
    Screen Over(Connection, B, {80, 24}, Dir, "cmd");
    CHECK(!Over.Ready(">") && Over.failed_ == "shell.limit");
    Many.clear();
    CHECK(until([] { return consoles() == 1; }));
    Shell.shell_.Send("exit 5\r");
    CHECK(until([&] { return Shell.ended_; }) && !Shell.lost_ && Shell.code_ == 5);

    // Closed while the link is down. The other PC learns it after the reconnect.
    {
        Screen Brief(Connection, B, {80, 24}, Dir, "cmd");
        CHECK(Brief.Ready(">") && consoles() == 1);
        Receiver->Disconnect(A);
        until([] { return false; }, 50);
    }
    until([] { return false; }, 1500);
    CHECK(Call({{1, "hc://" + B + "/" + Dir}}, "fs.stat").kind_ == Kind::Response && until([] { return !consoles(); }, 5000));

    // The other PC stops accepting this computer.
    Screen Last(Connection, B, {80, 24}, Dir, "cmd");
    CHECK(Last.Ready(">"));
    Consoles.Stop();
    CHECK(until([&] { return Last.ended_; }) && Last.lost_ && until([] { return !consoles(); }));
    return 0;
}
}
