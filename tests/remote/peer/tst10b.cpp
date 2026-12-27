#include "stdafx.h"
#include "../test.hpp"


/// 외부 라이브러리
#include <winsock2.h>
#include <libssh/libssh.h>
#include "../listBenchmark.hpp"
#include "UniqueLibs/remote/peer/archive/archive.hpp"
#include "commonLibs/Qt/sha256.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "HyperCommanderBuiltInPlugin/SevenZip/builtinSevenZip.hpp"
/// 모듈
#include "pluginHost/peer/peer.hpp"
#include "UniqueLibs/remote/peer/browse/browse.hpp"
#include "UniqueLibs/remote/peer/jobs/jobs.hpp"
#include "UniqueLibs/remote/storageRoute.hpp"
#include "UniqueLibs/nativeLinks.hpp"
#include <QSet>
#include "commonLibs/remote/storage/computers.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QTemporaryDir>
#include <QProcess>
#include <sddl.h>
#include <QTextStream>
#include "UniqueLibs/remote/peer/browse/wcx.hpp"
#include <QSemaphore>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPainter>
#include <QImageReader>
#include <QColorSpace>
#include <QBuffer>
#include <QPdfWriter>
#include <fpdfview.h>
#include <fpdf_text.h>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QUuid>
#include <QTcpServer>
#include <QRandomGenerator>
#include "transferChecks.hpp"
#include "indexChecks.hpp"
#include "registrationChecks.hpp"
#include "reasonChecks.hpp"
#include "shellChecks.hpp"
#include "UniqueLibs/remote/peer/compare/compare.hpp"
#include "commonLibs/remote/peer/compare/compare.hpp"
#include "HyperCompare/runtime/compareStorage.hpp"
#include "HyperCompare/runtime/session.hpp"
#include "HyperCompare/runtime/directoryPlan.hpp"
#include "HyperCompare/runtime/directoryApply.hpp"
#include "UniqueLibs/remote/peer/view/view.hpp"
#include "UniqueLibs/remote/peer/edit/edit.hpp"
#include "UniqueLibs/remote/peer/find/find.hpp"
#include "findChecks.hpp"
#include "treeChecks.hpp"

using namespace hc::remote;
using namespace hc::remote::peer;
namespace
{
#define SSH(F) reinterpret_cast<decltype(&F)>(GetProcAddress(GetModuleHandleW(L"ssh.dll"), #F))
#include "key.hpp"

// VM pair test. Only public keys cross the consoles. The coordinator may
// forward an isolated VM's loopback port over an existing test connection.
int remoteJob(const std::shared_ptr<hc::remote::Client>& Connection, const QString& B, bool Reconnect)
{
    auto Call = [&](Request R) { return Connection->Wait(Connection->Submit(std::move(R))); };
    auto Status = [&] { return Call({"peer.status", B}).Fields().value(3).toInteger(-1); };
    auto Before = Status();
    auto Operation = QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto Body = Encode({{1, 1}, {2, Operation}, {3, "copy"}, {4, QCborArray{Path{0, {"report.txt"}}.Fields()}},
        {5, Path{0, {"out"}}.Fields()}, {9, true}});
    Request Start{"job.submit", B, 0, 30000, {{1, Body}}, Operation};
    auto Result = Call(Start);
    CHECK(Result.kind_ == Kind::Response && Before >= 0);
    auto Job = Result.Fields().value(1).toString();
    CHECK(!Job.isEmpty());
    auto FirstConnection = Call({"peer.status", B}).Fields().value(4).toString();
    qint64 FirstBytes = 0;
    if (Reconnect) {
        FirstBytes = Status() - Before;
        CHECK(FirstBytes > 0 && Call({"close", B}).kind_ == Kind::Response);
        auto Second = Call({"peer.status", B});
        CHECK(Second.kind_ == Kind::Response && FirstConnection != Second.Fields().value(4).toString());
        Before = 0;
        Result = Call(Start);
        CHECK(Result.kind_ == Kind::Response && Result.Fields().value(1).toString() == Job);
    }
    QDeadlineTimer End(900000);
    qint64 Last = -1;
    while (!End.hasExpired() && Result.Fields().value(3).toInteger() < int(hc::operations::JobState::Completed)) {
        Last = Result.Fields().value(2).toInteger(Last);
        Result = Call({"job.follow", B, 0, 30000, {{1, Job}, {2, "wait"}, {3, Last}}});
        CHECK(Result.kind_ == Kind::Response);
    }
    auto After = Status();
    CHECK(After > Before);
    auto Bytes = FirstBytes + After - Before;
    qInfo() << "encrypted SSH bytes" << Bytes << "job" << Job << "state" << Result.Fields().value(3);
    CHECK(Result.Fields().value(3).toInteger() == int(hc::operations::JobState::Completed));
    CHECK(Bytes <= 1000000);
    return 0;
}

int vmClient()
{
    CHECK(Engine());
    QTemporaryDir T;
    Key User;
    CHECK(T.isValid() && User.Make());
    QTextStream Input(stdin), Output(stdout);
    Output << "A public key " << User.pub_ << Qt::endl;
    Output << "Paste B public key, then the forwarded local port on the next line." << Qt::endl;
    auto Pin = Input.readLine().trimmed().toLatin1();
    auto Port = Input.readLine().trimmed().toUShort();
    auto B = QUuid::createUuid().toString(QUuid::WithoutBraces);
    CHECK(Port && SaveComputer(T.path(), {B, "VM", "127.0.0.1", Port, Pin, QByteArray(16, 'A')}, User.priv_));
    auto Connection = std::make_shared<hc::remote::Client>(T.path());
    auto Shutdown = qScopeGuard([&] { Connection->Submit({"shutdown"}).result_.waitForFinished(); });
    const auto Args = QCoreApplication::arguments();
    if (Args.value(2) == "compare") {
        Output << "Paste the B test directory." << Qt::endl;
        auto Dir = Input.readLine().trimmed();
        auto Root = Parse("hc://" + B + "/" + Dir);
        CHECK(Root && !Dir.isEmpty());
        Endpoint E{Connection, B};
        E.peer_ = true;
        hc::remote::test::TransferProbe Probe;
        hc::operations::JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
        return hc::remote::test::transferChecks("compare", *Root, Dir, E, Probe, Scheduler, {}, {}, Args.value(3));
    }
    return remoteJob(Connection, B, true);
}

int run(bool Unit)
{
    CHECK(Engine());
    QTemporaryDir T;
    Key Host, User;
    CHECK(T.isValid() && Host.Make() && User.Make());
    auto Args = QCoreApplication::arguments();
    if (Args.value(1) == "gateway") return hc::remote::test::gatewayChecks();
    if (Args.value(1) == "register") return hc::remote::test::registrationChecks(Host.priv_, Host.pub_);
    if (Args.value(1) == "reason") return hc::remote::test::reasonChecks(Host.priv_, Host.pub_);
    if (Args.value(1) == "foreign") return hc::remote::test::foreignChecks(Args.value(2));
    if (Args.value(1) == "shell")
        return hc::remote::test::shellChecks(Host.priv_, Host.pub_, User.priv_, User.pub_, Args.value(2) != "denied");
    auto ServerOnly = Args.value(1) == "vm-server";
    auto Volume = Args.value(1) == "volume" ? Args.value(2) : T.path();
    CHECK(!Volume.isEmpty() && QDir(Volume).isAbsolute() && QDir(Volume).exists());
    std::optional<QTemporaryDir> IndexRoot;
    if (Args.value(1) == "index" || Args.value(1) == "merge") {
        IndexRoot.emplace(QDir::current().filePath("hc-index-fixture-XXXXXX"));
        CHECK(IndexRoot->isValid());
        Volume = IndexRoot->path();
    }
    QTemporaryDir Shared(QDir(Volume).filePath("hc-peer-XXXXXX"));
    CHECK(Shared.isValid());
    auto Dir = Shared.path();
    auto A = QUuid::createUuid().toRfc4122();
    auto B = QUuid::createUuid().toString(QUuid::WithoutBraces);
    Computer Pc{B, Args.contains("save-ui") || Args.contains("tree") || Args.contains("sphinx") ? "작업실 PC" : "PC", "127.0.0.1", 42022, Host.pub_, A};
    if (!ServerOnly) {
        CHECK(SaveComputer(T.path(), Pc, User.priv_));
        CHECK(Computers(T.path()).size() == 1 && Computers(T.path()).first() == Pc);
        QFile Saved(T.filePath(B + ".hc-peer"));
        CHECK(Saved.open(QIODevice::ReadOnly) && !Saved.readAll().contains(User.priv_));
        Saved.close();
    }
    if (Unit) {
        CHECK(ForgetComputer(T.path(), B) && Computers(T.path()).isEmpty());
        return 0;
    }
    QTextStream Input(stdin), Output(stdout);
    if (ServerOnly) {
        A = QByteArray(16, 'A');
        Output << "Paste A public key" << Qt::endl;
        User.pub_ = Input.readLine().trimmed().toLatin1();
        CHECK(!User.pub_.isEmpty() && User.pub_.size() < 4096);
        if (!Args.contains("compare")) {
            QFile File(Dir + "/report.txt");
            CHECK(File.open(QIODevice::WriteOnly | QIODevice::NewOnly) && File.resize(10000000000LL));
        }
        CHECK(QDir().mkdir(Dir + "/out"));
    }
    hc::remote::test::TreeServer Tree{B, QDir::fromNativeSeparators(Dir), T.path()};
    QStringList Shares{Dir};
    if (Args.value(1) == "tree") {
        CHECK(Tree.Fill(!qEnvironmentVariableIsEmpty("HC_H2_MATRIX")));
        Shares = {Dir + "/C", Dir + "/D"};
    }
    QList<policy::Root> Roots;
    for (const auto& Path : Shares) Roots << *policy::Root::Capture(Path);
    const bool Terminal = Args.value(1) == "sphinx" && !Args.contains("refused");
    pair::Registry Store(T.filePath("allow"));
    pair::Pending P{{A, "Client", "host", User.pub_, "notify", "admin"}, {7, Shares, true, Terminal}, QByteArray(32, 'X'), 60000};
    CHECK(Store.Stage(P, 0) && Store.Authenticate(A, User.pub_, QByteArray(32, 'Y'), true, 1));
    auto Auth = std::make_shared<policy::Authority>(Store);
    CHECK(Auth->Install({A, User.pub_, 7, Roots, true, Args.contains("archive") || Args.value(1) == "folders", false, Terminal, {"7z", "zip"}}));
    hc::operations::JobScheduler Scheduler(std::make_shared<hc::commands::EventHub>(), 2);
    Options O;
    QSemaphore Ready;
    O.enabled_ = true;
    O.bind_ = "127.0.0.1";
    O.port_ = 0;
    O.registry_ = &Store;
    O.hostPrivate_ = Host.priv_;
    O.ready_ = [&](quint16 Port, quint32) { Pc.port_ = Port; Ready.release(); };
    QSemaphore Slow, Stopped;
    const bool Packs = Args.contains("archive");
    hc::settings::Repository Settings(T.filePath("settings"));
    ArchiveCatalog Catalog;
    if (Packs) {
        Catalog.creators_ = hc::archive::CreatorCatalog(Settings);
        Catalog.select_ = [](const QString&, bool) { return hc::plugins::BuiltinSevenZipOptions(); };
    }
    Browse Files([&](const Principal&) { return Auth; },
        Packs ? ListArchives(Catalog) : [&](const Principal&, const policy::Authority&, const policy::Resolved&, const QStringList&, hc::storage::OperationContext C)
            -> std::unique_ptr<hc::storage::IEntryCursor> {
            Slow.release();
            for (int I = 0; I < 500 && !C.stopToken_.stop_requested(); ++I) Sleep(10);
            if (C.stopToken_.stop_requested()) Stopped.release();
            return {};
        });
    Files.Bind(O);
    Jobs Tasks(Scheduler, Store, T.filePath("history"), [Auth](const Principal&) { return Auth; });
    if (Packs) EnableArchives(Tasks, Files, Catalog);
    Tasks.Bind(O);
    const auto Mode = Args.value(1);
    auto IndexPipe = "hc-index-test-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (Mode == "folders" && !Args.contains("legacy")) CHECK(EnableCompare(O, [Auth](const Principal&) { return Auth; }));
    std::atomic_int DelayProgress{0};
    QSemaphore CanceledCompare;
    std::atomic_bool TooFrequent{false};
    if (Mode == "folders" && Args.contains("many-compare")) {
        O.execute_ = [Previous = O.execute_, &DelayProgress, &CanceledCompare, &TooFrequent](const Principal &Who, const QString &Channel,
            const Frame &Message, std::stop_token Stop, const Options::Publish &Emit) {
            const auto Request = hc::remote::Request::Parse(Message.Fields());
            if (!Request || Request->op_ != "compare") return Previous(Who, Channel, Message, Stop, Emit);
            const auto Observe = qScopeGuard([&] { if (Stop.stop_requested()) CanceledCompare.release(); });
            auto Last = std::chrono::steady_clock::time_point{};
            return Previous(Who, Channel, Message, Stop, [&](QCborMap Event) {
                if (!Event.contains(5)) {
                    const auto Now = std::chrono::steady_clock::now();
                    if (Now - Last < std::chrono::milliseconds(250)) TooFrequent = true;
                    Last = Now;
                }
                const int Delay = DelayProgress.load();
                if (Delay > 0) QThread::msleep(Delay);
                return !Stop.stop_requested() && Emit(std::move(Event));
            });
        };
    }
    if (Mode == "index" || Mode == "merge") EnableIndex(O, [Auth](const Principal&) { return Auth; }, IndexPipe);
    if ((Mode == "find" || Mode == "tree" || Mode == "sphinx") && !Args.contains("old")) EnableFind(O, [Auth](const Principal&) { return Auth; });
    if (Mode == "tree") {
        EnableEdit(O, [Auth](const Principal&) { return Auth; });
        EnableView(O, [Auth](const Principal&) { return Auth; });
        Tree.Attach(O);
    }
    Shells Consoles;
    QTemporaryDir Runtime;
    if (Mode == "sphinx") {
        EnableEdit(O, [Auth](const Principal&) { return Auth; });
        EnableView(O, [Auth](const Principal&) { return Auth; });
        Consoles.Bind(O, [Auth](const Principal&) { return Auth; });
        const auto Python = Runtime.filePath(".venv/Scripts/python.exe");
        qputenv("HC_RST_RUNTIME_DIR", Runtime.path().toUtf8());
        CHECK(QDir().mkpath(QFileInfo(Python).path()) && Tree.Write(Runtime.filePath("ready.marker"), "x")
            && QFile::copy(QCoreApplication::applicationDirPath() + "/hc_remote_build_tool.exe", Python));
        const auto Work = Dir + QStringLiteral("/작업/");
        CHECK(Tree.Write(Work + QStringLiteral("문서 폴더/conf.py"), "project = 'x'\n") && Tree.Write(Work + QStringLiteral("문서 폴더/index.rst"), "Title\n=====\n\nBody\n")
            && Tree.Write(Work + QStringLiteral("다른 폴더/not conf.py"), "x\n"));
    }
    std::atomic<qint64> RawReads{}, Sent{}, Received{}, Lost{};
    if (Mode == "text" || Mode == "render" || Mode == "patch" || Mode == "save-ui") {
        EnableEdit(O, [Auth](const Principal&) { return Auth; });
        EnableView(O, [Auth](const Principal&) { return Auth; });
        O.execute_ = [&, Previous = O.execute_](const Principal& Who, const QString& Channel,
            const Frame& F, std::stop_token Stop, const Options::Publish& Emit) {
            auto R = Request::Parse(F.Fields());
            if (R && R->op_ == "edit.patch" && Mode == "save-ui") {
                auto Target = R->args_.value(1).toString();
                auto Reject = [&](hc::storage::ErrorCategory Category, QString Code) {
                    return Frame{Kind::Error, F.request_, 0, 0, Encode(Error{Category, Code}.Fields())};
                };
                if (Target.endsWith("/denied.txt")) return Reject(hc::storage::ErrorCategory::AccessDenied, "peer.scope");
                if (Target.endsWith("/conflict.txt")) return Reject(hc::storage::ErrorCategory::StaleRevision, "save.changed");
                if (Target.endsWith("/retry.txt")) return Reject(hc::storage::ErrorCategory::Unavailable, "peer.lost");
                Sleep(300);
            }
            auto Answer = Previous(Who, Channel, F, Stop, Emit);
            if (R && R->op_ == "edit.patch" && Answer.kind_ == Kind::Response && R->args_.value(5).toInteger() == 100000000) {
                if (Lost.load()) {
                    if (R->args_.value(4).toArray().size() != 2 || F.body_.size() >= 4096) ++Lost;
                    qInfo() << "two distant changes request/reply bytes" << F.body_.size() << Answer.body_.size();
                    return Answer;
                }
                ++Lost;
                Answer = {Kind::Error, F.request_, 0, 0, Encode(Error{hc::storage::ErrorCategory::Unavailable, "peer.lost"}.Fields())};
            }
            if (R && R->op_ == "fs.read" && !R->args_.value(1).toString().endsWith("/small.docx")
                && !R->args_.value(1).toString().endsWith("/source.docx")) ++RawReads;
            if (R && (R->op_.startsWith("view.") || R->op_ == "edit.patch")) {
                Sent += F.body_.size();
                Received += Answer.body_.size();
            }
            return Answer;
        };
    }
    auto Probe = std::make_shared<hc::remote::test::TransferProbe>();
    const bool Transfer = QStringList{"break-up", "break-down", "cancel-up", "cancel-down", "source", "corrupt", "corrupt-head",
        "speed", "small", "sparse", "relay", "compare"}.contains(Mode);
    Probe->write_ = Mode.endsWith("up") || Mode.startsWith("corrupt");
    if (Transfer) Probe->Attach(O);
    auto Instance = std::make_unique<Receiver>(O);
    CHECK(Ready.tryAcquire(1, 8000));
    if (ServerOnly) {
        Output << "B public key " << Host.pub_ << Qt::endl << "B loopback port " << Pc.port_ << Qt::endl;
        if (Args.contains("compare")) Output << "B test directory " << Dir << Qt::endl;
        Output << "Press Enter after the client completes" << Qt::endl;
        Input.readLine();
        if (Args.contains("compare")) return 0;
        CHECK(Scheduler.Handles().size() == 1 && QFileInfo(Dir + "/out/report.txt").size() == 10000000000LL);
        return 0;
    }
    CHECK(SaveComputer(T.path(), Pc, User.priv_));
    auto Connection = std::make_shared<hc::remote::Client>(T.path());
    auto Shutdown = qScopeGuard([&] { Connection->Submit({"shutdown"}).result_.waitForFinished(); });
    if (Mode == "sphinx")
        return Tree.Run(QStringList{"peer-build", T.path(), B, QDir::fromNativeSeparators(Dir), "--config-dir", T.path()} + Args.mid(2), [](const QString&) { return false; });
    if (Mode == "tree") {
        // 꺼져 있는 PC. 듣는 프로그램이 없는 자기 PC 의 포트를 적는다.
        QTcpServer Closed;
        CHECK(Closed.listen(QHostAddress::LocalHost));
        const auto Port = Closed.serverPort();
        Closed.close();
        CHECK(SaveComputer(T.path(), {QUuid::createUuid().toString(QUuid::WithoutBraces), "노트북", "127.0.0.1", Port, Host.pub_, A}, User.priv_));
        return Tree.Run({"peer-tree", T.path(), B, QDir::fromNativeSeparators(Dir), "--config-dir", T.path()}, [&](const QString& Word) {
            if (Word == "down") {
                Instance->Drain(QUuid::createUuid().toRfc4122());
                Sleep(500);
                Instance.reset();
                return true;
            }
            if (Word == "up") {
                O.port_ = Pc.port_;
                Instance = std::make_unique<Receiver>(O);
                return Ready.tryAcquire(1, 8000);
            }
            if (Word == "view") {
                const auto Now = Store.Active(A);
                return Now && Store.Configure(*Now, {8, Shares, false, false}, "view") && Auth->Install({A, User.pub_, 8, Roots, false, false, false, false, {}});
            }
            return false;
        });
    }
    Endpoint E{Connection, B};
    E.peer_ = true;
    auto Drives = E.Call("fs.list", {{1, "hc://" + B + "/"}}, {});
    CHECK(Drives.HasValue() && Drives.Value().rows_.size() == 1);
    auto Root = Parse("hc://" + B + "/" + Dir);
    CHECK(Root && E.Owns(*Root));
    if (Mode == "folders") {
        for (auto Name : {"a", "b"}) {
            const auto Folder = Dir + "/" + Name;
            CHECK(QDir().mkpath(Folder));
            QFile File(Folder + "/-한 글");
            CHECK(File.open(QIODevice::WriteOnly) && File.write(QByteArray(1024 * 1024, 'x')) == 1024 * 1024);
            QFile Other(Folder + "/diff");
            CHECK(Other.open(QIODevice::WriteOnly) && Other.write(Name) == 1);
        }
        auto Left = "hc://" + B + "/" + Dir + "/a";
        auto Right = "hc://" + B + "/" + Dir + "/b";
        if (qEnvironmentVariableIsSet("HC_COMPARE_SHOTS")) {
            return QProcess::execute(QCoreApplication::applicationDirPath() + "/hc_remote_7_tests.exe",
                {"capture-pc", T.path(), Left, Right});
        }
        hc::compare::InitializeCompareStorage(T.path());
        hc::compare::Request Folders;
        Folders.mode_ = "directory";
        Folders.file1_ = Left;
        Folders.file2_ = Right;
        auto Cancel = std::make_shared<std::atomic_bool>(false);
        auto MatchLocal = [&](const hc::compare::Request &Remote) {
            auto Local = Remote;
            Local.file1_ = Dir + "/a";
            Local.file2_ = Dir + "/b";
            const auto Expected = hc::compare::Execute(Local, Cancel, false);
            const auto Actual = hc::compare::Execute(Remote, Cancel, false);
            qInfo() << "peer parity" << Expected.entries_.size() << Actual.entries_.size() << Actual.error_;
            if (Actual.exitCode_ != Expected.exitCode_ || Actual.receivedBytes_ || Actual.entries_.size() != Expected.entries_.size()) return false;
            for (int I = 0; I < Expected.entries_.size(); ++I)
                if (Actual.entries_[I].path_ != Expected.entries_[I].path_ || Actual.entries_[I].Status() != Expected.entries_[I].Status()) return false;
            return true;
        };
        if (Args.contains("legacy")) {
            CHECK(MatchLocal(Folders));
            return 0;
        }
        auto Filter = Folders;
        Filter.directory_.exclude_ = {"diff"};
        CHECK(MatchLocal(Filter));
        Filter.directory_.exclude_.clear();
        Filter.inputEncodings_[0] = "UTF-8";
        Filter.directory_.level_ = "text";
        CHECK(MatchLocal(Filter));
        if (Args.contains("peer-links")) {
            const auto Link = Dir + "/b/link";
            CHECK(!hc::links::Create(Dir + "/a", Link, hc::links::Kind::Junction));
            auto RemoveLink = qScopeGuard([&] { QDir().rmdir(Link); });
            CHECK(MatchLocal(Folders));
            const auto Block = Dir + "/a/blocked";
            CHECK(QDir().mkpath(Block));
            const auto Native = QDir::toNativeSeparators(Block).toStdWString();
            DWORD Size = 0;
            GetFileSecurityW(Native.c_str(), DACL_SECURITY_INFORMATION, nullptr, 0, &Size);
            QByteArray Original(Size, Qt::Uninitialized);
            CHECK(Size && GetFileSecurityW(Native.c_str(), DACL_SECURITY_INFORMATION, Original.data(), Size, &Size));
            PSECURITY_DESCRIPTOR Denied = nullptr;
            CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(D;;0x1;;;WD)(A;;FA;;;WD)", SDDL_REVISION_1, &Denied, nullptr));
            auto Restore = qScopeGuard([&] {
                SetFileSecurityW(Native.c_str(), DACL_SECURITY_INFORMATION, Original.data());
                LocalFree(Denied);
            });
            CHECK(SetFileSecurityW(Native.c_str(), DACL_SECURITY_INFORMATION, Denied));
            CHECK(MatchLocal(Folders));
            return 0;
        }
        if (Args.contains("many-compare")) {
            for (int I = 0; I < 30000; ++I) {
                QFile File(Dir + "/a/file-" + QString::number(I));
                CHECK(File.open(QIODevice::WriteOnly | QIODevice::NewOnly));
            }
            CHECK(MatchLocal(Folders));
            const QCborMap Arguments{{1, Left}, {2, Right}, {3, "bytes"}};
            DelayProgress = 8;
            QElapsedTimer Time;
            Time.start();
            auto Compare = Connection->Submit({"compare", B, 0, 2000, Arguments});
            int Events = 0, Notifications = 0;
            while (Compare.WaitEvent()) if (auto F = Compare.Take(); F && F->Fields().value(1) == "fs.progress") {
                ++Events;
                if (!F->Fields().contains(5)) ++Notifications;
            }
            qInfo() << "peer events" << Events << "numeric" << Notifications << "elapsed" << Time.elapsed();
            CHECK(!TooFrequent && Notifications > 0);
            CHECK(Events > 30 && Time.elapsed() > 2000 && Compare.result_.result().kind_ == Kind::Response);
            DelayProgress = 1200;
            auto Stalled = Connection->Submit({"compare", B, 0, 900, Arguments});
            CHECK(Stalled.result_.result().kind_ == Kind::Error);
            CHECK(CanceledCompare.tryAcquire(1, 5000));
            DelayProgress = 0;
            auto Stop = Connection->Submit({"compare", B, 0, 30000, Arguments});
            CHECK(Stop.WaitEvent());
            Connection->Cancel(Stop.id_);
            CHECK(Stop.result_.result().kind_ == Kind::Error);
            CHECK(CanceledCompare.tryAcquire(1, 5000));
            auto Lost = Connection->Submit({"compare", B, 0, 30000, Arguments});
            CHECK(Lost.WaitEvent());
            Auth->Revoke();
            CHECK(Lost.result_.result().kind_ == Kind::Error);
            return 0;
        }
        auto Before = Connection->Wait(Connection->Submit({"peer.status", B})).Fields().value(3).toInteger();
        auto Reply = E.Call("compare", {{1, Left}, {2, Right}, {3, "bytes"}}, {});
        if (!Reply.HasValue()) qWarning() << Reply.Failure().code_;
        CHECK(Reply.HasValue());
        auto Rows = hc::remote::peer::compare::Rows(Reply.Value().fields_);
        CHECK(Rows && Rows->size() == 2 && Rows->first().toArray().first() == "Equal" && Rows->last().toArray().first() == "Different");
        auto Result = hc::compare::Execute(Folders, std::make_shared<std::atomic_bool>(false), false);
        if (Result.exitCode_ != 1) qWarning() << Result.error_;
        CHECK(Result.exitCode_ == 1 && Result.entries_.size() == 2 && !Result.receivedBytes_ && Result.serverHashes_ == 4);
        auto After = Connection->Wait(Connection->Submit({"peer.status", B})).Fields().value(3).toInteger();
        qInfo() << "comparison wire bytes" << After - Before;
        CHECK(After > Before && After - Before < 65536);
        CHECK(!E.Call("compare", {{1, Left}, {2, Right}, {3, "bytes"}, {4, "other.exe"}}, {}).HasValue());
        CHECK(!E.Call("compare", {{1, Left}, {2, "hc://" + B + "/" + T.path()}, {3, "bytes"}}, {}).HasValue());
        Folders.file1_ = Dir + "/a";
        auto Mixed = hc::compare::Execute(Folders, Cancel, false);
        qInfo() << Mixed.error_ << Mixed.serverHashes_ << Mixed.receivedBytes_;
        CHECK(Mixed.exitCode_ == 1 && Mixed.serverHashes_ == 2 && !Mixed.receivedBytes_);
        Folders.directory_.level_ = "text";
        auto Text = hc::compare::Execute(Folders, Cancel, false);
        CHECK(Text.exitCode_ == 1 && Text.serverHashes_ == 2 && !Text.receivedBytes_);
        Folders.directory_.level_ = "bytes";
        Folders.file1_ = Left;
        try {
            const auto Plan = hc::compare::MakeDirectoryTransferPlan(Folders, Result, 0, QString("diff"), {});
            hc::compare::Request Apply;
            Apply.mode_ = "apply";
            Apply.headless_ = true;
            Apply.applyPlan_ = T.filePath("local.json");
            hc::compare::SaveDirectoryPlan(Plan, Apply.applyPlan_, Result, {});
            auto Applied = hc::compare::Execute(Apply, Cancel, true);
            if (Applied.exitCode_) qWarning() << Applied.error_;
            CHECK(Applied.exitCode_ == 0 && Scheduler.Handles().size() == 1);
            const auto Equal = hc::compare::Execute(Folders, Cancel, false);
            CHECK(Equal.exitCode_ == 0);
            const auto Removed = hc::compare::DeleteDirectoryEntries(Folders, Equal, 1, {"diff"}, false, {});
            if (Removed.exitCode_) qWarning() << Removed.error_;
            CHECK(Removed.exitCode_ == 0 && Scheduler.Handles().size() == 2);
            CHECK(!QFileInfo::exists(Dir + "/b/diff") && QFileInfo::exists(Dir + "/a/diff"));
            Folders.file1_ = Dir + "/a";
            for (int Side : {0, 1}) {
                if (Side) CHECK(QFile::remove(Dir + "/a/diff"));
                auto Missing = hc::compare::Execute(Folders, Cancel, false);
                CHECK(Missing.exitCode_ == 1 && !Missing.receivedBytes_);
                auto Transfer = hc::compare::MakeDirectoryTransferPlan(Folders, Missing, Side, QString("diff"), {});
                Apply.applyPlan_ = T.filePath(Side ? "from-peer.json" : "to-peer.json");
                hc::compare::SaveDirectoryPlan(Transfer, Apply.applyPlan_, Missing, {});
                auto Copied = hc::compare::Execute(Apply, Cancel, true);
                if (Copied.exitCode_) qWarning() << Copied.error_;
                CHECK(!Copied.exitCode_ && !hc::compare::Execute(Folders, Cancel, false).exitCode_);
            }
        } catch (const hc::compare::Failure &Error) { qWarning() << Error.what(); return 1; }
        Auth->Revoke();
        CHECK(!E.Call("compare", {{1, Left}, {2, Right}, {3, "bytes"}}, {}).HasValue());
        return 0;
    }
    auto Capture = [&](QString Command, QString Name, QString ShotName) {
        const auto Folder = qEnvironmentVariable("HC_H2_MATRIX");
        auto Run = [&](int Scale, const QString& Theme) {
            QProcess Viewer;
            Viewer.setProcessChannelMode(QProcess::ForwardedChannels);
            auto Environment = QProcessEnvironment::systemEnvironment();
            if (!Folder.isEmpty()) {
                Environment.insert("QT_SCALE_FACTOR", QString::number(Scale / 100.));
                Environment.insert("HC_H1_THEME", Theme);
                Environment.insert("HC_H2_SHOT", QString("%1/%2-%3-%4.png").arg(Folder, ShotName, Theme).arg(Scale));
            }
            Viewer.setProcessEnvironment(Environment);
            Viewer.start(QCoreApplication::applicationDirPath() + "/hc_remote_6a_tests.exe",
                {Command, T.path(), Name, "--config-dir", T.path()});
            return Viewer.waitForFinished(45000) && Viewer.exitCode() == 0;
        };
        if (Folder.isEmpty()) return Run(100, "light");
        for (auto Scale : {100, 125, 150, 200}) for (auto Theme : {"light", "dark"})
            if (!Run(Scale, Theme)) return false;
        return true;
    };
    if (Mode == "find") return hc::remote::test::findChecks(Connection, B, Dir, T.path(), Auth, Args.contains("old"));
    if (Mode == "save-ui") {
        for (auto Name : {"denied.txt", "conflict.txt", "retry.txt", "notes.txt"}) {
            QFile File(Dir + "/" + Name);
            CHECK(File.open(QIODevice::WriteOnly) && File.write("original\r\n") == 10);
        }
        CHECK(Capture("peer-ui", Uri(*Root), "Editor"));
        QFile Saved(Dir + "/notes.txt");
        CHECK(Saved.open(QIODevice::ReadOnly));
        auto Data = Saved.readAll();
        CHECK(Data.startsWith("first") && !Data.contains("second"));
        return 0;
    }
    if (Mode == "patch") {
        const auto Name = Uri(*Root) + "/edit.txt";
        QFile File(Dir + "/edit.txt");
        CHECK(File.open(QIODevice::WriteOnly) && File.write("alpha\r\n") == 7);
        File.close();
        const auto Base = hc::crypto::Sha256::Hash("alpha\r\n");
        const auto Wanted = hc::crypto::Sha256::Hash("alpha!\r\n");
        auto Patch = [&](QCborArray Parts, qint64 Total, QByteArray Before, QByteArray After) {
            return E.Call("edit.patch", {{1, Name}, {3, Before}, {4, Parts}, {5, Total}, {6, After}}, {}, true);
        };
        auto Range = [](qint64 At, qint64 Removed, QByteArray Added) {
            return QCborMap{{1, At}, {2, Removed}, {3, Added}};
        };
        auto Good = Range(5, 0, "!");
        QTemporaryDir External;
        CHECK(External.isValid());
        QFile Other(External.filePath("edit.txt"));
        CHECK(Other.open(QIODevice::WriteOnly) && Other.write("alpha\r\n") == 7);
        Other.close();
        const auto Link = Dir + "/offsite";
        CHECK(!hc::links::Create(External.path(), Link, hc::links::Kind::Junction));
        auto Refused = E.Call("edit.patch", {{1, Uri(*Root) + "/offsite/edit.txt"}, {3, Base},
            {4, QCborArray{Good}}, {5, 8}, {6, Wanted}}, {}, true);
        CHECK(!Refused.HasValue());
        CHECK(RemoveDirectoryW(reinterpret_cast<LPCWSTR>(Link.utf16())));
        CHECK(Other.open(QIODevice::ReadOnly) && Other.readAll() == "alpha\r\n");
        CHECK(!Patch({Range(-1, 0, "!")}, 8, Base, Wanted).HasValue());
        CHECK(!Patch({Range(5, -1, "!")}, 8, Base, Wanted).HasValue());
        CHECK(!Patch({Range(INT64_MAX, 1, "!")}, 8, Base, Wanted).HasValue());
        CHECK(!Patch({Range(1, 4, ""), Range(3, 1, "!")}, 3, Base, Wanted).HasValue());
        CHECK(!Patch({Good}, 8, Wanted, Base).HasValue());
        CHECK(!Patch({Good}, 8, Base, Base).HasValue());
        CHECK(!Patch({Good}, INT64_MAX, Base, Wanted).HasValue());
        CHECK(File.open(QIODevice::ReadOnly) && File.readAll() == "alpha\r\n");
        File.close();
        QFile Extra(File.fileName() + ":note");
        CHECK(Extra.open(QIODevice::WriteOnly) && Extra.write("retained") == 8);
        Extra.close();
        auto Result = Patch({Good}, 8, Base, Wanted);
        if (!Result.HasValue()) qWarning() << Result.Failure().code_;
        CHECK(Result.HasValue() && Result.Value().fields_.value(1).toByteArray() == Wanted);
        CHECK(File.open(QIODevice::ReadOnly) && File.readAll() == "alpha!\r\n");
        File.close();
        CHECK(Extra.open(QIODevice::ReadOnly) && Extra.readAll() == "retained");
        Extra.close();
        CHECK(!Patch({Good}, 8, Base, Wanted).HasValue());
        const auto Ticket = QUuid::createUuid().toRfc4122();
        QByteArray Added(512 * 1024, 'q');
        auto Digest = hc::crypto::Sha256::Hash(Added + Added);
        for (int I = 0; I < 2; ++I) {
            auto Reply = E.Call("edit.patch", {{1, Name}, {3, Wanted}, {4, QCborArray{Range(0, 8, Added)}},
                {5, 2 * Added.size()}, {6, Digest}, {7, Ticket}, {8, I * Added.size()}, {9, 2 * Added.size()}}, {}, true);
            CHECK(Reply.HasValue());
            CHECK(File.open(QIODevice::ReadOnly) && File.readAll() == (I ? Added + Added : QByteArray("alpha!\r\n")));
            File.close();
        }
        CHECK(File.open(QIODevice::WriteOnly));
        auto Row = QByteArray("log").leftJustified(98, ' ') + "\r\n";
        auto Chunk = Row.repeated(10000);
        for (int I = 0; I < 100; ++I) CHECK(File.write(Chunk) == Chunk.size());
        File.close();
        Sent = Received = 0;
        CHECK(Capture("peer-patch", Name, "Editor"));
        CHECK(File.open(QIODevice::ReadOnly) && File.size() == 100000000 && File.seek(50000000));
        CHECK(File.read(3) == "new" && File.seek(100) && File.read(3) == "one");
        CHECK(File.seek(50000100) && File.read(3) == "two");
        CHECK(Sent > 0 && Sent < 4096 && Lost == 1);
        qInfo() << "100 MB edit.patch request/reply bytes" << Sent.load() << Received.load();
        return 0;
    }
    if (Mode == "render") {
        const auto Png = Dir + "/alpha.png", Pdf = Dir + "/page.pdf";
        QImage Image(621, 485, QImage::Format_RGBA8888);
        Image.fill(Qt::transparent);
        {
            QPainter Art(&Image);
            Art.setRenderHint(QPainter::Antialiasing);
            QLinearGradient Sky(0, 0, 0, Image.height());
            Sky.setColorAt(0, QColor(18, 51, 87));
            Sky.setColorAt(1, QColor(255, 174, 117));
            Art.fillRect(Image.rect(), Sky);
            Art.setPen(Qt::NoPen);
            Art.setBrush(QColor(255, 224, 170));
            Art.drawEllipse(QPoint(422, 194), 64, 64);
            Art.setBrush(QColor(61, 69, 86));
            Art.drawPolygon(QPolygon{{0, 304}, {183, 159}, {438, 342}, {620, 212}, {621, 485}, {0, 485}});
            Art.setBrush(QColor(24, 43, 62));
            Art.drawPolygon(QPolygon{{0, 422}, {389, 279}, {621, 392}, {621, 485}, {0, 485}});
            Art.setCompositionMode(QPainter::CompositionMode_Clear);
            Art.fillRect(QRect(450, 230, 10, 10), Qt::transparent);
        }
        Image.setPixelColor(451, 231, QColor(33, 87, 123, 127));
        CHECK(Image.save(Png));
        {
            QPdfWriter Writer(Pdf);
            Writer.setResolution(72);
            QPainter Paint(&Writer);
            Paint.setFont(QFont("Consolas", 24));
            Paint.drawText(QPoint(50, 65), QStringLiteral("alpha"));
            CHECK(Writer.newPage());
            Paint.drawText(QPoint(50, 65), QStringLiteral("beta"));
        }
        auto Tile = [&](const QString& File, int W, int H, int X, int Y, int Page, int DX, int DY) {
            auto Name = Uri(*Root) + "/" + QFileInfo(File).fileName();
            auto S = E.Stat(*Parse(Name), {});
            auto Token = S.HasValue() ? QByteArray::fromStdString(S.Value().id_.revision_->token_) : QByteArray{};
            return E.Call(File.endsWith(".pdf") ? "view.pdf" : "view.tile",
                {{1, Name}, {3, W}, {4, H}, {5, Token}, {6, X}, {7, Y}, {8, Page}, {9, DX}, {10, DY}}, {});
        };
        auto Part = Tile(Png, 621, 485, 450, 230, 0, 10, 10);
        if (!Part.HasValue()) qWarning() << Part.Failure().code_;
        CHECK(Part.HasValue());
        auto Data = Part.Value().fields_.value(6).toByteArray();
        CHECK(Data.size() == 400);
        QImage Local(Png);
        QImage Copy(reinterpret_cast<const uchar*>(Data.constData()), 10, 10, QImage::Format_RGBA8888);
        CHECK(Copy == Local.copy(450, 230, 10, 10).convertToFormat(QImage::Format_RGBA8888));
        // Compare the first frame in the oriented, colour-managed local coordinate space.
        const auto Jpeg = Dir + "/rotated.jpg", Profile = Dir + "/profile.png", Gif = Dir + "/first.gif";
        QByteArray Bytes;
        QBuffer Buffer(&Bytes);
        CHECK(Buffer.open(QIODevice::WriteOnly) && Image.save(&Buffer, "JPEG"));
        Buffer.close();
        Bytes.insert(2, QByteArray::fromHex("ffe1002245786966000049492a0008000000010012010300010000000600000000000000"));
        QFile Rotated(Jpeg);
        CHECK(Rotated.open(QIODevice::WriteOnly) && Rotated.write(Bytes) == Bytes.size());
        Rotated.close();
        auto Tagged = Image;
        Tagged.setColorSpace(QColorSpace::DisplayP3);
        CHECK(Tagged.save(Profile));
        QFile Animation(Gif);
        auto Frames = QByteArray::fromHex("47494638396101000100800000ff00000000ff"
            "21f90400050000002c0000000001000100000202440100"
            "21f90400050000002c00000000010001000002024c01003b");
        CHECK(Animation.open(QIODevice::WriteOnly) && Animation.write(Frames) == Frames.size());
        Animation.close();
        for (const auto& Path : {Jpeg, Profile, Gif}) {
            QImageReader Reader(Path);
            Reader.setAutoTransform(true);
            auto Pixel = Reader.read();
            CHECK(!Pixel.isNull());
            if (Path == Gif) CHECK(Pixel.pixelColor(0, 0) == Qt::red && Reader.read().pixelColor(0, 0) == Qt::blue);
            if (Path == Jpeg) CHECK(Pixel.size() == QSize(485, 621));
            if (Path == Profile) CHECK(Pixel.colorSpace().isValid());
            if (Pixel.colorSpace().isValid()) Pixel.convertToColorSpace(QColorSpace::SRgb);
            auto Rendered = Tile(Path, Pixel.width(), Pixel.height(), 0, 0, 0, 1, 1);
            CHECK(Rendered.HasValue() && Rendered.Value().fields_.value(1).toInteger() == Pixel.width());
            auto Color = Rendered.Value().fields_.value(6).toByteArray();
            auto First = Pixel.convertToFormat(QImage::Format_RGBA8888);
            CHECK(Color.size() == 4 && memcmp(Color.constData(), First.constBits(), 4) == 0);
        }
        CHECK(!Tile(Png, 621, 485, -1, 230, 0, 10, 10).HasValue());
        CHECK(!Tile(Png, 621, 485, 620, 230, 0, 10, 10).HasValue());
        CHECK(!Tile(Png, INT_MAX, 485, 0, 0, 0, 1, 1).HasValue());
        CHECK(!Tile(Pdf, 0, 0, 0, 0, 2, 0, 0).HasValue());
        auto Page = Tile(Pdf, 0, 0, 0, 0, 1, 0, 0);
        CHECK(Page.HasValue() && Page.Value().fields_.value(3).toInteger() == 2);
        auto Glyphs = Page.Value().fields_.value(7).toByteArray();
        CHECK(Glyphs.size() >= 80 && Glyphs[0] == 'b' && Glyphs[20] == 'e');
        {
            QFile Input(Pdf);
            CHECK(Input.open(QIODevice::ReadOnly));
            const auto Bytes = Input.readAll();
            FPDF_InitLibrary();
            auto LocalDoc = FPDF_LoadMemDocument64(Bytes.constData(), Bytes.size(), nullptr);
            auto LocalPage = FPDF_LoadPage(LocalDoc, 1);
            auto LocalText = FPDFText_LoadPage(LocalPage);
            CHECK(LocalText && FPDFText_CountChars(LocalText) * 20 == Glyphs.size());
            for (int I = 0; I < FPDFText_CountChars(LocalText); ++I) {
                qint32 G[5]{};
                memcpy(G, Glyphs.data() + I * 20, 20);
                CHECK(G[0] == FPDFText_GetUnicode(LocalText, I));
                double L{}, R{}, B{}, T{};
                CHECK(FPDFText_GetCharBox(LocalText, I, &L, &R, &B, &T));
                auto W = int(std::ceil(FPDF_GetPageWidthF(LocalPage))) * 1000;
                auto H = int(std::ceil(FPDF_GetPageHeightF(LocalPage))) * 1000;
                int X{}, Y{};
                CHECK(FPDF_PageToDevice(LocalPage, 0, 0, W, H, 0, L, T, &X, &Y) && X == G[1] && Y == G[2]);
                CHECK(FPDF_PageToDevice(LocalPage, 0, 0, W, H, 0, R, B, &X, &Y) && X == G[3] && Y == G[4]);
            }
            FPDFText_ClosePage(LocalText);
            FPDF_ClosePage(LocalPage);
            FPDF_CloseDocument(LocalDoc);
            FPDF_DestroyLibrary();
        }
        auto Picture = Tile(Pdf, 600, 800, 0, 0, 1, 300, 250);
        CHECK(Picture.HasValue() && Picture.Value().fields_.value(6).toByteArray().size() == 300000);
        for (auto Suffix : {"docx", "hwpx", "epub"}) {
            QFile Original(Dir + "/source." + Suffix);
            CHECK(Original.open(QIODevice::WriteOnly) && Original.resize(20000001));
        }
        QFile Small(Dir + "/small.docx");
        CHECK(Small.open(QIODevice::WriteOnly) && Small.write("test") == 4);
        Small.close();
        CHECK(Capture("peer-render", Uri(*Root), "Photo"));
        QImage Huge(33000, 1, QImage::Format_RGB32);
        Huge.fill(Qt::black);
        CHECK(Huge.save(Png));
        CHECK(!Tile(Png, 0, 0, 0, 0, 0, 0, 0).HasValue());
        QFile Bad(Png);
        CHECK(Bad.open(QIODevice::WriteOnly) && Bad.write("broken") == 6);
        Bad.close();
        CHECK(!Tile(Png, 0, 0, 0, 0, 0, 0, 0).HasValue());
        CHECK(RawReads == 0);
        qInfo() << "tile+pdf request/reply bytes" << Sent.load() << Received.load();
        return 0;
    }
    if (Mode == "text") {
        const auto Name = Uri(*Root) + "/large.log";
        QFile File(Dir + "/large.log");
        const qint64 End = 3LL << 30;
        const auto Tail = QStringLiteral("마지막🌱\r\n끝").toUtf8();
        CHECK(File.open(QIODevice::ReadWrite));
        const auto Row = QByteArray("2026-12-25 INFO build completed on PC").leftJustified(62, ' ') + "\r\n";
        auto Block = Row.repeated(65536);
        const auto First = QByteArray("\xef\xbb\xbf") + Block.mid(3);
        CHECK(File.write(First) == First.size());
        for (qint64 Pos = First.size(); Pos < End; Pos += Block.size()) CHECK(File.write(Block) == Block.size());
        CHECK(File.write(Tail) == Tail.size());
        File.close();
        auto Stat = E.Stat(*Parse(Name), {});
        CHECK(Stat.HasValue());
        auto Token = QByteArray::fromStdString(Stat.Value().id_.revision_->token_);
        auto Page = [&](qint64 At, const QString& Pattern = {}) {
            return E.Call("view.lines", {{1, Name}, {3, At}, {5, Token}, {6, Pattern}}, {});
        };
        auto Last = Page(End + Tail.size());
        if (!Last.HasValue()) qWarning() << Last.Failure().code_;
        CHECK(Last.HasValue());
        auto M = Last.Value().fields_;
        CHECK(M.value(3) == "UTF-8" && M.value(2).toByteArray().endsWith(Tail));
        CHECK(M.value(4).toInteger() + M.value(2).toByteArray().count('\n') == End / 64 + 1);
        CHECK(M.value(2).toByteArray().size() <= 131072 && RawReads == 0);
        auto Found = Page(End - 1, "마지막");
        CHECK(Found.HasValue() && Found.Value().fields_.value(5).toInteger() == End);
        CHECK(!Page(-1).HasValue() && !Page(INT64_MAX).HasValue());
        CHECK(!E.Call("view.lines", {{1, "hc://" + B + "/C:/outside.txt"}, {3, 0}, {5, Token}}, {}).HasValue());
        QTemporaryDir External;
        CHECK(External.isValid());
        QFile Offsite(External.filePath("file.log"));
        CHECK(Offsite.open(QIODevice::WriteOnly) && Offsite.write("offsite") == 7);
        Offsite.close();
        const auto Link = Dir + "/offsite";
        CHECK(!hc::links::Create(External.path(), Link, hc::links::Kind::Junction));
        auto Rejected = E.Call("view.lines", {{1, Uri(*Root) + "/offsite/file.log"}, {3, 0}, {5, Token}}, {});
        CHECK(!Rejected.HasValue() && Rejected.Failure().category_ == hc::storage::ErrorCategory::AccessDenied);
        CHECK(RemoveDirectoryW(reinterpret_cast<LPCWSTR>(Link.utf16())));
        CHECK(Capture("peer", Name, "Viewer") && RawReads == 0);
        CHECK(File.open(QIODevice::Append) && File.write("!") == 1);
        File.close();
        CHECK(!Page(0).HasValue());
        // Put a surrogate pair and CRLF on opposite sides of byte windows.
        for (bool Big : {false, true}) {
            auto Text = QString(QChar::ByteOrderMark) + QString(65534, 'A') + QStringLiteral("🌱\r\n다음");
            QByteArray Bytes;
            for (auto Ch : Text) {
                auto Unit = Ch.unicode();
                Bytes.append(char(Big ? Unit >> 8 : Unit)).append(char(Big ? Unit : Unit >> 8));
            }
            CHECK(File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size());
            File.close();
            auto Fresh = E.Stat(*Parse(Name), {});
            CHECK(Fresh.HasValue());
            Token = QByteArray::fromStdString(Fresh.Value().id_.revision_->token_);
            auto Part = Page(0);
            CHECK(Part.HasValue() && Part.Value().fields_.value(2).toByteArray() == Bytes.left(131070));
            auto Hit = Page(131070, "다음");
            CHECK(Hit.HasValue() && Hit.Value().fields_.value(5).toInteger() == Bytes.size() - 4);
        }
        Auth->Revoke();
        CHECK(!Page(0).HasValue());
        qInfo() << "3 GiB view.lines request/reply bytes" << Sent.load() << Received.load() << "fs.read" << RawReads.load();
        return 0;
    }
    if (Mode == "index" || Mode == "merge") {
        return hc::remote::test::indexChecks(Connection, B, T.path(), IndexPipe, IndexRoot->path(), Dir, Auth, O,
            {A, User.pub_, QByteArray(32, 'T'), 7}, Mode == "merge");
    }
    if (Transfer) {
        auto Restart = [&] {
            Instance.reset();
            if (Mode == "source" || Mode.startsWith("corrupt")) {
                QFile Data(Dir + (Mode == "source" ? "/data.bin" : "/.data.bin.hc-part"));
                if (!Data.open(QIODevice::ReadWrite) || Data.size() < 1 || !Data.seek(Mode == "corrupt-head" ? 0 : Data.size() - 1)) return false;
                auto Byte = Data.read(1);
                if (Byte.size() != 1 || !Data.seek(Mode == "corrupt-head" ? 0 : Data.size() - 1) || !Data.putChar(char(Byte[0] ^ 1))) return false;
            }
            Probe->restarted_ = true;
            O.port_ = Pc.port_;
            Instance = std::make_unique<Receiver>(O);
            return Ready.tryAcquire(1, 8000);
        };
        Key OtherKey;
        auto Foreign = Pc;
        std::unique_ptr<Receiver> Other;
        std::optional<Endpoint> Second;
        if (Mode == "relay") {
            CHECK(OtherKey.Make());
            Foreign.id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
            Foreign.pin_ = OtherKey.pub_;
            Options Extra = O;
            Extra.hostPrivate_ = OtherKey.priv_;
            Extra.ready_ = [&](quint16 Port, quint32) { Foreign.port_ = Port; Ready.release(); };
            Other = std::make_unique<Receiver>(Extra);
            CHECK(Ready.tryAcquire(1, 8000) && SaveComputer(T.path(), Foreign, User.priv_));
            Second = E;
            Second->id_ = Foreign.id_;
        }
        return hc::remote::test::transferChecks(Mode, *Root, Dir, E, *Probe, Scheduler, Restart, Second, Args.value(2));
    }
    if (Args.contains("ownership")) {
        // Manage-only peers can remove their own stages. Keep the oldest
        // stage open while the closed entries fill the retention limit.
        QString First, Key, Epoch;
        for (int I = 0; I < 130; ++I) {
            auto Name = Uri(*Child(*Root, QByteArray::number(I) + ".hc-part"));
            auto Open = E.Call("fs.write", {{1, Name}, {3, 1}}, {}, true);
            CHECK(Open.HasValue());
            auto Fields = Open.Value().fields_;
            Epoch = Fields.value(1).toString();
            if (!I) {
                First = Name;
                Key = Fields.value(2).toString();
            } else CHECK(E.Call("fs.write", {{1, Name}, {2, Epoch}, {3, 6}, {4, Fields.value(2)}}, {}, true).HasValue());
        }
        CHECK(E.Call("fs.write", {{1, First}, {2, Epoch}, {3, 6}, {4, Key}}, {}, true).HasValue());
        auto Remove = [&](QString Name) {
            auto Stat = E.Call("fs.stat", {{1, Name}}, {});
            return Stat.HasValue() && E.Call("fs.write", {{1, Name}, {3, 5},
                {5, Stat.Value().fields_.value(2).toMap().value(11)}}, {}, true).HasValue();
        };
        CHECK(Remove(First) && !QFileInfo::exists(Dir + "/0.hc-part"));
        CHECK(!Remove(Uri(*Child(*Root, "1.hc-part"))) && QFileInfo::exists(Dir + "/1.hc-part"));
        CHECK(Remove(Uri(*Child(*Root, "129.hc-part"))));
        return 0;
    }
    if (QCoreApplication::arguments().contains("benchmark")) {
        for (int I = 0; I < 100000; ++I) {
            QFile File(Dir + "/" + QString::number(I));
            CHECK(File.open(QIODevice::NewOnly | QIODevice::WriteOnly));
            if (!I) CHECK(File.write(QByteArray(64, 1)) == 64);
        }
        for (bool Local : {true}) {
            auto Reader = Local ? hc::storage::MakeNativeReadProvider(hc::storage::LocatorKind::Local) : MakeReader(E);
            Location At = Local ? Location{hc::storage::LocatorKind::Local, Dir.toStdString()} : *Root;
            QElapsedTimer Time;
            Time.start();
            auto Cursor = Reader->Enumerate(At, {}).get();
            CHECK(Cursor.HasValue());
            int N = 0;
            qint64 First = 0;
            for (;;) {
                auto Page = Cursor.Value()->Next(256, {}).get();
                CHECK(Page.HasValue());
                if (!N) First = Time.nsecsElapsed();
                N += int(Page.Value().entries_.size());
                if (Page.Value().end_) break;
            }
            qInfo() << "local" << Local << "rows" << N << "first us" << First / 1000 << "total ms" << Time.elapsed();
            CHECK(N == 100000);
        }
        return hc::remote::test::listBenchmark(E, *Root, *Child(*Root, "0"));
    }
    QFile F(Dir + "/report.txt");
    CHECK(F.open(QIODevice::WriteOnly) && F.write("hello") == 5);
    F.close();
    auto Reader = MakeReader(E);
    if (Args.contains("archive")) {
        CHECK(QDir().mkdir(Dir + "/out"));
        auto Call = [&](Request R) { return Connection->Wait(Connection->Submit(std::move(R))); };
        auto Status = [&] { return Call({"peer.status", B}).Fields().value(3).toInteger(-1); };
        auto Before = Status();
        auto Start = [&](QString Op, Path Input, Path Output, QCborMap Options = {}) {
            auto Id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            Options.insert(1, 1);
            Options.insert(2, Id);
            Options.insert(3, Op);
            Options.insert(4, QCborArray{Input.Fields()});
            if (Output.root_ >= 0) Options.insert(5, Output.Fields());
            return Call({"job.submit", B, 0, 30000, {{1, Encode(Options)}}, Id});
        };
        auto Archive = Path{0, {"test.7z"}};
        auto Source = Path{0, {"report.txt"}};
        CHECK(Start("createArchive", Source, Archive, {{10, "unapproved"}}).kind_ == Kind::Error);
        const auto Size = Args.value(2).toLongLong();
        CHECK(Size >= 0 && Size <= 10000000000LL);
        using namespace hc::operations;
        qint64 Traffic = 0;
        int Questions = 0;
        auto Finish = [&](Frame R, bool Reconnect, bool Cancel = false) {
            if (R.kind_ != Kind::Response) qWarning() << R.Fields().value(2);
            CHECK(R.kind_ == Kind::Response);
            const auto Job = R.Fields().value(1).toString();
            CHECK(!Job.isEmpty());
            QDeadlineTimer Limit(Size ? 1800000 : 45000);
            Questions = 0;
            while (!Limit.hasExpired()) {
                auto M = R.Fields();
                if (M.value(3).toInteger() >= int(JobState::Completed)) {
                    qInfo() << "archive state" << M.value(3) << "error" << M.value(14) << "questions" << Questions;
                    CHECK(M.value(3).toInteger() == int(Cancel ? JobState::Cancelled : JobState::Completed));
                    CHECK(!Reconnect);
                    return 0;
                }
                auto Q = M.value(10).toMap();
                if (!Q.isEmpty()) {
                    CHECK(++Questions < 10);
                    auto Type = InteractionKind(Q.value(2).toInteger());
                    CHECK(Type == InteractionKind::Password || Type == InteractionKind::Overwrite);
                    if (Reconnect) {
                        Traffic += Status() - Before;
                        CHECK(Call({"close", B}).kind_ == Kind::Response);
                        Before = 0;
                        auto Again = Call({"job.follow", B, 0, 30000, {{1, Job}, {2, "get"}}});
                        CHECK(Again.Fields().value(10).toMap() == Q);
                        Reconnect = false;
                    }
                    QCborMap Answer{{1, Job}, {2, "reply"}, {3, Q.value(1)}, {4, int(InteractionChoice::Replace)}};
                    if (Cancel) Answer.insert(4, int(InteractionChoice::Cancel));
                    else if (Type == InteractionKind::Password) {
                        Answer.insert(2, "password");
                        Answer.insert(4, QByteArray("test-only-fixture"));
                    }
                    R = Call({"job.follow", B, 0, 30000, Answer});
                    CHECK(Call({"job.follow", B, 0, 30000, Answer}).kind_ == Kind::Error);
                } else {
                    R = Call({"job.follow", B, 0, 30000, {{1, Job}, {2, "wait"}, {3, M.value(2)}}});
                }
                CHECK(R.kind_ == Kind::Response);
            }
            return 1;
        };
        auto Out = Path{0, {"out"}};
        if (Size) {
            CHECK(F.resize(Size));
            CHECK(!Finish(Start("createArchive", Source, Archive, {{10, "7z"}, {14, QCborMap{{1, 1}}}}), false));
            Before = Status();
            auto R = Start("extract", Archive, Out);
            CHECK(R.kind_ == Kind::Response);
            auto Job = R.Fields().value(1).toString();
            Traffic = Status() - Before;
            CHECK(Call({"close", B}).kind_ == Kind::Response);
            auto Handles = Scheduler.Handles();
            auto Active = std::ranges::find_if(Handles, [&](const auto& H) { return H.id_ == Job.toStdString(); });
            CHECK(Active != Handles.end() && Active->completion_.wait_for(std::chrono::minutes(30)) == std::future_status::ready);
            auto Done = Call({"job.follow", B, 0, 30000, {{1, Job}, {2, "get"}}});
            CHECK(Done.Fields().value(1) == Job && Done.Fields().value(3) == int(JobState::Completed));
            Traffic += Status();
            QFile Copy(Dir + "/out/report.txt");
            hc::crypto::Sha256 InputHash, OutputHash;
            CHECK(F.open(QIODevice::ReadOnly) && Copy.open(QIODevice::ReadOnly) && Copy.size() == Size);
            CHECK(InputHash.AddData(&F) && OutputHash.AddData(&Copy) && InputHash.Result() == OutputHash.Result());
            qInfo() << "extract" << Size << "SSH bytes" << Traffic << "items" << Done.Fields().value(11)
                << "SHA-256" << OutputHash.Result().toHex();
            CHECK(Traffic > 0 && Traffic <= 1000000);
            return 0;
        }
        auto Result = Start("createArchive", Source, Archive, {{10, "7z"}, {14, QCborMap{{1, 1}, {8, true}, {9, true}}}});
        CHECK(!Finish(Result, true));
        CHECK(!Finish(Start("extract", Archive, Out), true));
        QFile Extracted(Dir + "/out/report.txt");
        CHECK(Extracted.open(QIODevice::ReadOnly) && Extracted.readAll() == "hello");
        Extracted.close();
        auto Plain = Path{0, {"plain.zip"}};
        CHECK(!Finish(Start("createArchive", Source, Plain, {{10, "zip"}}), false));
        QFile Extra(Dir + "/extra.txt");
        CHECK(Extra.open(QIODevice::WriteOnly) && Extra.write("extra") == 5);
        Extra.close();
        CHECK(!Finish(Start("addArchive", Path{0, {"extra.txt"}}, Plain), false));
        CHECK(!Finish(Start("extract", Plain, Out), true));
        CHECK(QFileInfo(Dir + "/out/extra.txt").size() == 5);
        CHECK(!Finish(Start("extract", Plain, Out), false, true));
        auto Selected = Plain;
        Selected.hops_ << "report.txt";
        CHECK(!Finish(Start("extract", Selected, Out, {{12, true}}), false));
        CHECK(QFileInfo(Dir + "/out/plain/report.txt").size() == 5 && !QFileInfo::exists(Dir + "/out/plain/extra.txt"));
        auto Removal = Plain;
        Removal.hops_ << "extra.txt";
        CHECK(!Finish(Start("removeArchive", Removal, {}), false));
        CHECK(!Reader->Resolve(*Parse(Uri(*Root) + "/plain.zip!/extra.txt"), {}).get().HasValue());
        {
            // Changing one of several packed files needs the password of the archive.
            CHECK(QDir().mkdir(Dir + "/pair"));
            for (const auto* Name : {"a.txt", "b.txt"}) {
                QFile Member(Dir + "/pair/" + Name);
                CHECK(Member.open(QIODevice::WriteOnly) && Member.write(Name) == 5);
            }
            const auto Locked = Path{0, {"locked.7z"}};
            const auto Holds = [&](const char* Member) { return Reader->Resolve(*Parse(Uri(*Root) + "/locked.7z!/pair/" + Member), {}).get().HasValue(); };
            CHECK(!Finish(Start("createArchive", Path{0, {"pair"}}, Locked, {{10, "7z"}, {14, QCborMap{{1, 1}, {8, true}, {9, false}}}}), false));
            CHECK(Holds("a.txt") && Holds("b.txt"));
            CHECK(!Finish(Start("addArchive", Path{0, {"pair"}}, Locked, {{6, "replace"}}), false));
            auto Member = Locked;
            Member.hops_ << "pair/a.txt";
            CHECK(!Finish(Start("removeArchive", Member, {}), true));
            CHECK(!Holds("a.txt") && Holds("b.txt"));
            CHECK(!Finish(Start("extract", Locked, Out, {{6, "replace"}}), false));
            QFile Rest(Dir + "/out/pair/b.txt");
            CHECK(Rest.open(QIODevice::ReadOnly) && Rest.readAll() == "b.txt");
        }
        {
            // test.7z hides even its names. The listing asks once and the answer lasts as long as the connection.
            using namespace hc::storage;
            const auto Uri7z = Uri(*Root) + "/test.7z";
            auto Top = *Parse(Uri7z);
            Top.kind_ = LocatorKind::Archive;
            Top.nesting_ = {{"wcx", "/"}};
            QStringList Answers, Asked;
            QList<unsigned> Attempts;
            bool Leaves = true;
            auto Door = E;
            Door.password_ = [&](const std::string& Name, unsigned Attempt, const OperationContext& Context) -> hc::storage::Result<Password> {
                Asked << QString::fromStdString(Name);
                Attempts << Attempt;
                Leaves = Leaves && Context.passwordLeaves_;
                if (Answers.isEmpty()) return hc::storage::Error{ErrorCategory::Cancelled, "archive-password-cancelled", {"wcx"}};
                return Password(Answers.takeFirst().toStdString());
            };
            const auto Names = [&](const Endpoint& Server, OperationContext Context = {}) {
                auto Cursor = MakeReader(Server)->Enumerate(Top, Context).get();
                if (!Cursor.HasValue()) return QString::fromStdString(Cursor.Failure().code_);
                QStringList Rows;
                for (;;) {
                    auto Page = Cursor.Value()->Next(256, Context).get();
                    if (!Page.HasValue()) return QString::fromStdString(Page.Failure().code_);
                    for (const auto& Entry : Page.Value().entries_) Rows << QString::fromStdString(Entry.name_);
                    if (Page.Value().end_) return Rows.join('|');
                }
            };
            const auto First = Names(E);
            if (First != "archive-password-required") qWarning() << "listing without a password" << First;
            CHECK(First == "archive-password-required");
            OperationContext Automatic;
            Automatic.workload_.intent_ = WorkloadIntent::Automatic;
            CHECK(Names(Door, Automatic) == "archive-password-required" && Asked.isEmpty());
            CHECK(Names(Door) == "archive-password-cancelled" && Asked.size() == 1);
            Answers << "wrong" << "test-only-fixture";
            CHECK(Names(Door) == "report.txt" && Answers.isEmpty());
            CHECK(Asked == QStringList(3, Uri7z) && Attempts == (QList<unsigned>{1, 1, 2}) && Leaves);
            // The same connection knows it now, also for a reader that never asks.
            CHECK(Names(E) == "report.txt" && Names(Door) == "report.txt" && Asked.size() == 3);
            const auto Inside = *Parse(Uri7z + "!/report.txt");
            const auto Read = [&](const Endpoint& Server) {
                auto Entry = MakeReader(Server)->Resolve(Inside, {}).get();
                if (!Entry.HasValue()) return QByteArray(Entry.Failure().code_.c_str());
                auto Stream = MakeReader(Server)->OpenRead(Entry.Value().id_, {}).get();
                if (!Stream.HasValue()) return QByteArray(Stream.Failure().code_.c_str());
                auto Part = Stream.Value()->Read(64, {}).get();
                if (!Part.HasValue()) return QByteArray(Part.Failure().code_.c_str());
                return QByteArray(reinterpret_cast<const char*>(Part.Value().bytes_.data()), qsizetype(Part.Value().bytes_.size()));
            };
            CHECK(Read(E) == "hello");
            // Changing it needs no question either. It stays locked.
            CHECK(!Finish(Start("addArchive", Path{0, {"extra.txt"}}, Archive), false) && !Questions);
            CHECK(Names(E) == "extra.txt|report.txt" || Names(E) == "report.txt|extra.txt");
            auto Gone = Archive;
            Gone.hops_ << "extra.txt";
            CHECK(!Finish(Start("removeArchive", Gone, {}), false) && !Questions);
            CHECK(Names(E) == "report.txt");
            // An empty password takes it back. A wrong one opens nothing.
            CHECK(E.Call("fs.unlock", {{1, Uri7z}, {2, QByteArray()}}, {}).HasValue() && Names(E) == "archive-password-required");
            CHECK(E.Call("fs.unlock", {{1, Uri7z}, {2, QByteArray("wrong")}}, {}).HasValue() && Names(E) == "archive-password-required");
            for (const auto& Bad : QList<QCborMap>{{{1, Uri7z}}, {{1, Uri7z}, {2, "text"}}, {{1, Uri7z}, {2, QByteArray("a\0b", 3)}},
                {{1, Uri7z}, {2, QByteArray(20000, 'a')}}, {{1, Uri(*Root) + "/pair"}, {2, QByteArray("x")}}, {{1, Uri(*Root) + "/none.7z"}, {2, QByteArray("x")}},
                {{1, "hc://" + B + "/Z:/x.7z"}, {2, QByteArray("x")}}})
                CHECK(!E.Call("fs.unlock", Bad, {}).HasValue());
            // A job that reads it asks in its own window.
            Asked.clear();
            OperationContext Job;
            int Windows = 0;
            Job.interactionPrompt_ = [&](const ProviderInteractionRequest& Query, const OperationContext&) -> hc::storage::Result<ProviderInteractionReply> {
                Windows += Query.kind_ == ProviderInteractionKind::Password && Query.leaves_ && Query.subject_ == Uri7z.toStdString();
                return ProviderInteractionReply{true, Password("test-only-fixture")};
            };
            CHECK(Names(Door, Job) == "report.txt" && Windows == 1 && Asked.isEmpty());
            // A new connection has to be told again.
            Traffic += Status() - Before;
            CHECK(Call({"close", B}).kind_ == Kind::Response);
            Before = 0;
            CHECK(Names(E) == "archive-password-required" && Read(E) == "archive-password-required");
            Answers << "test-only-fixture";
            CHECK(Read(Door) == "hello" && Asked == QStringList(Uri7z));
        }
        QTemporaryDir Outside;
        CHECK(Outside.isValid() && !hc::links::Create(Outside.path(), Dir + "/outside", hc::links::Kind::Junction));
        CHECK(Start("extract", Plain, Path{0, {"outside"}}).kind_ == Kind::Error);
        CHECK(QDir().rmdir(Dir + "/outside"));
        CHECK(QDir().mkdir(Dir + "/link"));
        QFile Evil(Dir + "/link/evil.txt");
        CHECK(Evil.open(QIODevice::WriteOnly) && Evil.write("inside") == 6);
        Evil.close();
        auto Nested = Path{0, {"nested.zip"}};
        CHECK(!Finish(Start("createArchive", Path{0, {"link"}}, Nested, {{10, "zip"}}), false));
        CHECK(Reader->Resolve(*Parse(Uri(*Root) + "/nested.zip!/link/evil.txt"), {}).get().HasValue());
        auto Blocked = [&](Frame R) {
            if (R.kind_ == Kind::Error) return 0;
            auto Job = R.Fields().value(1).toString();
            QDeadlineTimer Limit(10000);
            while (!Limit.hasExpired()) {
                auto State = R.Fields().value(3).toInteger();
                if (State >= int(JobState::Completed)) return State == int(JobState::Completed) ? 1 : 0;
                auto Q = R.Fields().value(10).toMap();
                QCborMap Ask{{1, Job}, {2, "wait"}, {3, R.Fields().value(2)}};
                if (!Q.isEmpty()) Ask = {{1, Job}, {2, "reply"}, {3, Q.value(1)}, {4, int(InteractionChoice::Cancel)}};
                R = Call({"job.follow", B, 0, 30000, Ask});
                CHECK(R.kind_ == Kind::Response);
            }
            return 1;
        };
        CHECK(!hc::links::Create(Outside.path(), Dir + "/out/link", hc::links::Kind::Junction));
        auto ExtractResult = Blocked(Start("extract", Nested, Out, {{6, "replace"}}));
        CHECK(QDir().rmdir(Dir + "/out/link"));
        CHECK(QDir(Outside.path()).isEmpty() && !ExtractResult);
        CHECK(QDir().mkdir(Dir + "/folder"));
        QFile Private(Outside.filePath("private.txt"));
        CHECK(Private.open(QIODevice::WriteOnly) && Private.write("outside") == 7);
        Private.close();
        CHECK(!hc::links::Create(Outside.path(), Dir + "/folder/link", hc::links::Kind::Junction));
        auto AddResult = Blocked(Start("addArchive", Path{0, {"folder"}}, Plain));
        CHECK(QDir().rmdir(Dir + "/folder/link"));
        CHECK(!Reader->Resolve(*Parse(Uri(*Root) + "/plain.zip!/folder/link/private.txt"), {}).get().HasValue());
        CHECK(!AddResult);
        {
            // Files of another PC wait in a folder next to the archive until they are part of it.
            const auto Number = [] { return QUuid::createUuid().toString(QUuid::WithoutBraces); };
            const auto Stage = [&](const QString& Id, const char* Action, Path At) {
                return Call({"job.stage", B, 0, 30000, {{1, At.Fields()}, {2, Action}, {3, Id}}});
            };
            const auto Add = [&](QCborArray From, Path To, QCborMap Options) {
                const auto Id = Number();
                Options.insert(1, 1);
                Options.insert(2, Id);
                Options.insert(3, "addArchive");
                if (!From.isEmpty()) Options.insert(4, From);
                Options.insert(5, To.Fields());
                auto R = Call({"job.submit", B, 0, 30000, {{1, Encode(Options)}}, Id});
                QDeadlineTimer Limit(20000);
                while (R.kind_ == Kind::Response && R.Fields().value(3).toInteger() < int(JobState::Completed) && !Limit.hasExpired())
                    R = Call({"job.follow", B, 0, 30000, {{1, R.Fields().value(1)}, {2, "wait"}, {3, R.Fields().value(2)}}});
                return R;
            };
            const auto State = [](const Frame& R) { return R.kind_ == Kind::Response ? JobState(R.Fields().value(3).toInteger()) : JobState::Failed; };
            const auto Holds = [&](const char* Member) { return Reader->Resolve(*Parse(Uri(*Root) + "/plain.zip!/" + Member), {}).get().HasValue(); };
            const auto Left = [&] {
                return QDir(Dir).entryList({".hc-add-*"}, QDir::Dirs | QDir::Hidden).size() + QDir(T.filePath("history")).entryList({"*.hc-stage"}).size();
            };
            auto Writer = MakeWriter(E);
            const auto Put = [&](Location At, QByteArray Data) {
                auto File = Writer->BeginWrite(At, {}, {});
                return File.HasValue() && File.Value()->Append(std::as_bytes(std::span(Data.constData(), size_t(Data.size()))), {}).HasValue()
                    && File.Value()->Commit({}).HasValue();
            };
            const auto Id = Number();
            const auto Opened = Stage(Id, "open", Plain);
            const auto Leaf = Opened.Fields().value(1).toString();
            CHECK(Opened.kind_ == Kind::Response && Leaf == ".hc-add-" + Id && QFileInfo(Dir + '/' + Leaf).isDir());
            CHECK(GetFileAttributesW(reinterpret_cast<LPCWSTR>((Dir + '/' + Leaf).utf16())) & FILE_ATTRIBUTE_HIDDEN);
            CHECK(Stage(Id, "open", Plain).Fields().value(1) == Leaf && Left() == 2);
            for (const auto* Bad : {"", "..", "a/b"}) CHECK(Stage(Bad, "open", Plain).kind_ == Kind::Error);
            CHECK(Stage(Number(), "list", Plain).kind_ == Kind::Error && Stage(Number(), "open", Path{9, {"x.zip"}}).kind_ == Kind::Error);
            const auto Folder = *Child(*Root, Leaf.toUtf8());
            CHECK(Put(*Child(Folder, "sent.txt"), "sent") && Writer->MakeDirectory(*Child(Folder, "sub"), {}).HasValue()
                && Put(*Child(*Child(Folder, "sub"), "deep.txt"), "deep"));
            // The folder is in use. It can neither be renamed away nor be deleted.
            CHECK(!QDir().rename(Dir + '/' + Leaf, Dir + "/moved"));
            const auto Added = Add({}, Plain, {{17, Id}});
            CHECK(State(Added) == JobState::Completed && Holds("sent.txt") && Holds("sub/deep.txt"));
            QStringList Places;
            for (const auto& Row : Added.Fields().value(15).toArray()) Places << Row.toArray().at(5).toString();
            CHECK(Places.contains("sent.txt") && Places.contains("sub/deep.txt"));
            for (int I = 0; I < 50 && Left(); ++I) QThread::msleep(20);
            CHECK(!Left());
            const auto Gone = Add({}, Plain, {{17, Id}});
            CHECK(Gone.kind_ == Kind::Error && Gone.Fields().value(2) == "peer.stage-missing");
            const auto Unused = Number();
            CHECK(Stage(Unused, "open", Plain).kind_ == Kind::Response && Put(*Child(*Child(*Root, (".hc-add-" + Unused).toUtf8()), "x"), "x"));
            CHECK(Stage(Unused, "close", Plain).kind_ == Kind::Response && !Left());
            // Files and members of the same PC need no such folder.
            auto Sub = Plain;
            Sub.hops_ << "sub";
            CHECK(Extra.open(QIODevice::WriteOnly) && Extra.write("extra") == 5);
            Extra.close();
            CHECK(State(Add({Path{0, {"extra.txt"}}.Fields()}, Sub, {})) == JobState::Completed && Holds("sub/extra.txt") && Extra.exists());
            CHECK(State(Add({Path{0, {"extra.txt"}}.Fields()}, Plain, {{18, true}})) == JobState::Completed && Holds("extra.txt") && !Extra.exists());
            auto Inner = Plain;
            Inner.hops_ << "sent.txt";
            CHECK(State(Add({Inner.Fields()}, Sub, {{18, true}})) == JobState::Completed && Holds("sub/sent.txt") && !Holds("sent.txt"));
            auto Foreign = Nested;
            Foreign.hops_ << "link/evil.txt";
            CHECK(State(Add({Foreign.Fields()}, Sub, {})) == JobState::Completed && Holds("sub/evil.txt"));
            CHECK(State(Add({Foreign.Fields()}, Sub, {{18, true}})) != JobState::Completed);
            CHECK(Reader->Resolve(*Parse(Uri(*Root) + "/nested.zip!/link/evil.txt"), {}).get().HasValue());
        }
        Traffic += Status() - Before;
        qInfo() << "encrypted SSH bytes for archive jobs" << Traffic;
        CHECK(Traffic > 0 && Traffic <= 1000000);
        for (auto FileName : QDir(T.filePath("history")).entryList({"*.hc-result"})) {
            QFile History(T.filePath("history/" + FileName));
            CHECK(History.open(QIODevice::ReadOnly) && !History.readAll().contains("test-only-fixture"));
        }
        auto Member = Parse(Uri(*Root) + "/plain.zip!/report.txt");
        CHECK(Member);
        auto Entry = Reader->Resolve(*Member, {}).get();
        CHECK(Entry.HasValue());
        auto Stream = Reader->OpenRead(Entry.Value().id_, {}).get();
        CHECK(Stream.HasValue());
        auto Bytes = Stream.Value()->Read(5, {}).get();
        CHECK(Bytes.HasValue() && Bytes.Value().bytes_.size() == 5 && !memcmp(Bytes.Value().bytes_.data(), "hello", 5));
        Auth->Revoke();
        CHECK(!Reader->Resolve(*Member, {}).get().HasValue());
        return 0;
    }
    if (Args.contains("transfer")) {
        auto Writer = MakeWriter(E);
        auto Target = *Child(*Root, "transfer.bin");
        hc::storage::OperationContext Context;
        Context.maxReadBytes_ = FileWindow;
        std::vector<std::byte> Block(FileWindow, std::byte{42});
        constexpr int Iterations = (1 << 30) / FileWindow;
        QElapsedTimer Time;
        Time.start();
        auto OutputFile = Writer->BeginWrite(Target, {}, Context);
        CHECK(OutputFile.HasValue());
        for (int N = 0; N < Iterations; ++N)
            CHECK(OutputFile.Value()->Append(Block, Context).HasValue());
        CHECK(OutputFile.Value()->Commit(Context).HasValue());
        qInfo() << "write MiB/s" << 1024000.0 / Time.restart();
        auto Item = Reader->Resolve(Target, Context).get();
        CHECK(Item.HasValue() && Item.Value().size_ == 1 << 30);
        auto InputFile = Reader->OpenRead(Item.Value().id_, Context).get();
        CHECK(InputFile.HasValue());
        for (int N = 0; N < Iterations; ++N) {
            auto Chunk = InputFile.Value()->Read(FileWindow, Context).get();
            CHECK(Chunk.HasValue() && Chunk.Value().bytes_ == Block);
        }
        qInfo() << "read MiB/s" << 1024000.0 / Time.elapsed();
        // Measure the cost of walking the authorized root per read without
        // changing the data transfer or retaining access across requests.
        Principal Caller{A, User.pub_, QByteArray(32, 'Z'), 7};
        Time.restart();
        for (int N = 0; N < Iterations; ++N)
            CHECK(Auth->Resolve(Caller, Path{0, {"transfer.bin"}}, policy::Intent::Read));
        qInfo() << "root resolves" << Iterations << "total us" << Time.nsecsElapsed() / 1000;
        return 0;
    }
    if (QCoreApplication::arguments().contains("job")) {
        const bool Decimal = Args.value(2) == "10000000000";
        const auto GiB = Decimal ? 10 : Args.value(2, "0").toInt();
        CHECK(GiB >= 0 && GiB <= 10);
        if (GiB) CHECK(F.resize(Decimal ? 10000000000LL : qint64(GiB) << 30));
        CHECK(QDir().mkdir(Dir + "/out"));
        CHECK(!remoteJob(Connection, B, GiB != 0));
        CHECK(Scheduler.Handles().size() == 1 && QFileInfo(Dir + "/out/report.txt").size() == F.size());
        if (Decimal) {
            auto Hash = hc::remote::test::digest(F.fileName());
            CHECK(Hash.size() == 32 && Hash == hc::remote::test::digest(Dir + "/out/report.txt"));
            qInfo() << "copy" << F.size() << "SHA-256" << Hash.toHex();
        }
        return 0;
    }
    auto Details = E.Drive(*Root, {});
    CHECK(Details.HasValue() && Details.Value().hints_.contains("bytesFree"));
    auto DriveCursor = Reader->Enumerate(*Parse("hc://" + B + "/"), {}).get();
    CHECK(DriveCursor.HasValue());
    auto Allowed = DriveCursor.Value()->Next(32, {}).get();
    CHECK(Allowed.HasValue() && Allowed.Value().entries_.size() == 1 && Allowed.Value().entries_.front().locator_ == *Root);
    auto Blocked = Connection->Submit({"fs.list", B, 0, 10000, {{1, Uri(*Child(*Root, "report.txt"))}, {5, true}}});
    CHECK(Slow.tryAcquire(1, 3000));
    CHECK(E.Stat(*Root, {}).HasValue());
    Connection->Cancel(Blocked.id_);
    CHECK(Stopped.tryAcquire(1, 3000) && Connection->Wait(Blocked).kind_ == Kind::Error);
    auto List = Reader->Enumerate(*Root, {}).get();
    CHECK(List.HasValue());
    auto Rows = List.Value()->Next(256, {}).get();
    CHECK(Rows.HasValue() && Rows.Value().entries_.size() == 1);
    auto Row = Rows.Value().entries_.front();
    CHECK(Row.name_ == "report.txt" && Row.size_ == 5 && Row.modifiedUtcMs_ > 0);
    auto Stream = Reader->OpenRead(Row.id_, {}).get();
    CHECK(Stream.HasValue());
    auto Part = Stream.Value()->Read(5, {}).get();
    CHECK(Part.HasValue() && Part.Value().bytes_.size() == 5 && !memcmp(Part.Value().bytes_.data(), "hello", 5));
    CHECK(!E.Stat(*Parent(*Root), {}).HasValue());
    auto Writer = MakeWriter(E);
    auto To = *Child(*Root, "copy.txt");
    auto Out = Writer->BeginWrite(To, {}, {});
    CHECK(Out.HasValue() && Out.Value()->Append(Part.Value().bytes_, {}).HasValue());
    CHECK(Out.Value()->Commit({}).HasValue());
    QFile Copy(Dir + "/copy.txt");
    CHECK(Copy.open(QIODevice::ReadOnly) && Copy.readAll() == "hello");
    Copy.close();
    {
        hc::storage::OperationContext Strict;
        Strict.denyConcurrentMutation_ = true;
        auto Pinned = Reader->OpenRead(Row.id_, Strict).get();
        CHECK(Pinned.HasValue());
        auto Read = Pinned.Value()->Read(5, Strict).get();
        CHECK(Read.HasValue() && Read.Value().bytes_.size() == 5);
        CHECK(!F.open(QIODevice::Append));
    }
    // Wait for the close request on the shared channel before writing.
    CHECK(E.Stat(Row.locator_, {}).HasValue());
    auto Growing = Reader->OpenRead(Row.id_, {}).get();
    CHECK(Growing.HasValue());
    CHECK(F.open(QIODevice::Append) && F.write("more") == 4 && F.flush());
    auto Live = Growing.Value()->Read(5, {}).get();
    CHECK(Live.HasValue() && Live.Value().bytes_.size() == 5);
    F.close();
    CHECK(F.resize(2));
    CHECK(Growing.Value()->Seek(0, {}).get().HasValue());
    auto Short = Growing.Value()->Read(5, {}).get();
    CHECK(Short.HasValue() && Short.Value().eof_ && Short.Value().bytes_.size() == 2);
    auto Stale = E.Call("fs.read", {{1, Uri(Row.locator_)}, {3, 0}, {4, 5}, {7, true},
        {5, QByteArray::fromStdString(Row.id_.revision_->token_)}}, {});
    CHECK(!Stale.HasValue() && Stale.Failure().code_ == "save.changed");
    CHECK(Growing.Value()->Seek(4, {}).get().HasValue());
    auto Empty = Growing.Value()->Read(1, {}).get();
    CHECK(Empty.HasValue() && Empty.Value().bytes_.empty() && Empty.Value().eof_);
    CHECK(F.resize(5));
    auto Current = E.Stat(Row.locator_, {});
    CHECK(Current.HasValue());
    Row = Current.Value();
    auto DirectoryRead = E.Call("fs.read", {{1, Uri(*Root)}, {3, 0}, {4, 1}}, {});
    CHECK(!DirectoryRead.HasValue() && DirectoryRead.Failure().code_ == "file.directory");
    auto Missing = E.Stat(*Child(*Root, "missing"), {});
    CHECK(!Missing.HasValue() && Missing.Failure().category_ == hc::storage::ErrorCategory::NotFound);
    CHECK(QDir().mkdir(Dir + "/dest"));
    if (!Args.contains("volume")) {
        CHECK(!hc::links::Create(Dir + "/dest", Dir + "/link", hc::links::Kind::Junction));
        auto Link = E.Stat(*Child(*Root, "link"), {});
        if (!Link.HasValue()) qWarning() << "junction stat failed" << Link.Failure().code_.c_str();
        CHECK(Link.HasValue());
        CHECK(Link.Value().directory_ && (Link.Value().attributes_ & FILE_ATTRIBUTE_REPARSE_POINT));
        CHECK(Link.Value().hints_.contains("linkCanonical"));
        CHECK(QString::fromStdString(Link.Value().hints_.at("linkCanonical")).endsWith("/dest"));
        CHECK(QDir().rmdir(Dir + "/link"));
    }
    if (!Args.contains("volume")) {
        QFile Extra(Copy.fileName() + ":comment");
        CHECK(Extra.open(QIODevice::WriteOnly) && Extra.write("extra") == 5);
        Extra.close();
        auto Native = Copy.fileName().toStdWString();
        CHECK(SetFileAttributesW(Native.c_str(), FILE_ATTRIBUTE_HIDDEN));
        auto Dacl = [&](bool CompareCopy = false) {
            DWORD Bytes{};
            GetFileSecurityW(Native.c_str(), DACL_SECURITY_INFORMATION, nullptr, 0, &Bytes);
            QByteArray Security(Bytes, Qt::Uninitialized);
            if (!Bytes || !GetFileSecurityW(Native.c_str(), DACL_SECURITY_INFORMATION, Security.data(), Bytes, &Bytes))
                return QByteArray();
            // Compare the explicit and inherited ACEs in order. A self-relative
            // descriptor also includes offsets, padding and inheritance bookkeeping.
            BOOL Present{}, Defaulted{};
            PACL Acl{};
            SECURITY_DESCRIPTOR_CONTROL Control{};
            DWORD Revision{};
            if (!GetSecurityDescriptorControl(Security.data(), &Control, &Revision)
                || !GetSecurityDescriptorDacl(Security.data(), &Present, &Acl, &Defaulted)
                || !Present || !Acl || !IsValidAcl(Acl)) return QByteArray();
            QByteArray Entries(1, char((Control & SE_DACL_PROTECTED) != 0));
            for (DWORD I = 0; I < Acl->AceCount; ++I) {
                void* Ace{};
                if (!GetAce(Acl, I, &Ace)) return QByteArray();
                if (CompareCopy) static_cast<ACE_HEADER*>(Ace)->AceFlags &= ~INHERITED_ACE;
                Entries.append(static_cast<const char*>(Ace), static_cast<ACE_HEADER*>(Ace)->AceSize);
            }
            return Entries;
        };
        auto BeforeAcl = Dacl();
        CHECK(!BeforeAcl.isEmpty());
        FILETIME Created{};
        {
            Handle Before(CreateFileW(Native.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
            CHECK(Before && GetFileTime(Before.value_, &Created, nullptr, nullptr));
        }
        auto OldItem = E.Stat(To, {});
        CHECK(OldItem.HasValue());
        auto Changed = Part.Value().bytes_;
        Changed.front() = std::byte{'H'};
        Changed.resize(2 * 1024 * 1024, std::byte{27});
        auto NewContent = Writer->BeginWrite(To, {true, OldItem.Value().id_.revision_}, {});
        CHECK(NewContent.HasValue() && NewContent.Value()->Append(Changed, {}).HasValue());
        IO_COUNTERS BeforePublish{}, AfterPublish{};
        CHECK(GetProcessIoCounters(GetCurrentProcess(), &BeforePublish));
        auto Published = NewContent.Value()->Commit({});
        if (!Published.HasValue()) qWarning() << "publish failed" << Published.Failure().code_.c_str();
        CHECK(Published.HasValue());
        CHECK(GetProcessIoCounters(GetCurrentProcess(), &AfterPublish));
        auto Written = AfterPublish.WriteTransferCount - BeforePublish.WriteTransferCount;
        qInfo() << "B bytes written during publication including IPC" << Written;
        CHECK(Written < Changed.size() / 2);
        CHECK(Copy.open(QIODevice::ReadOnly) && Copy.size() == Changed.size() && Copy.read(5) == "Hello");
        Copy.close();
        CHECK(Extra.open(QIODevice::ReadOnly) && Extra.readAll() == "extra");
        Extra.close();
        CHECK(GetFileAttributesW(Native.c_str()) & FILE_ATTRIBUTE_HIDDEN);
        auto PeerAcl = Dacl();
        auto PeerGrants = Dacl(true);
        auto LocalReader = hc::storage::MakeNativeReadProvider(hc::storage::LocatorKind::Local);
        auto LocalWriter = hc::storage::MakeNativeWritableStorage(hc::storage::LocatorKind::Local, LocalReader);
        Location Reference{hc::storage::LocatorKind::Local, (Dir + "/reference").toStdString()};
        auto Base = LocalWriter->Inspect({hc::storage::LocatorKind::Local, Copy.fileName().toStdString()}, {});
        CHECK(Base.HasValue() && Base.Value());
        hc::storage::CopyOptions Options{true, false, true, true};
        auto Local = LocalWriter->BeginCopy(Reference, {}, Options, {});
        CHECK(Local.HasValue() && Local.Value()->ConfigureCopy(*Base.Value(), Options, {}).HasValue());
        hc::storage::OperationContext LocalContext;
        LocalContext.nativeCopyBufferBytes_ = LocalContext.maxReadBytes_ = Changed.size();
        CHECK(Local.Value()->Append(Changed, LocalContext).HasValue());
        for (;;) {
            auto Step = Local.Value()->AdvanceCopyExtras(UINT64_MAX, {});
            CHECK(Step.HasValue());
            if (Step.Value().done_) break;
        }
        ULARGE_INTEGER Stamp{};
        Stamp.LowPart = Created.dwLowDateTime;
        Stamp.HighPart = Created.dwHighDateTime;
        CHECK(Local.Value()->SetMetadata({{}, FILE_ATTRIBUTE_HIDDEN, qint64(Stamp.QuadPart)}, {}).HasValue());
        CHECK(Local.Value()->Commit({}).HasValue());
        auto SavedPath = Native;
        Native = (Dir + "/reference").toStdWString();
        // A native copy to a new name may reapply inheritance. Compare
        // its grants, and require the replacement itself to retain every flag.
        auto LocalAcl = Dacl(true);
        CHECK(PeerGrants == LocalAcl && (GetFileAttributesW(Native.c_str()) & FILE_ATTRIBUTE_HIDDEN));
        CHECK(PeerAcl == BeforeAcl);
        QFile ReferenceStream(Dir + "/reference:comment");
        CHECK(ReferenceStream.open(QIODevice::ReadOnly) && ReferenceStream.readAll() == "extra");
        Native = SavedPath;
        Handle After(CreateFileW(Native.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
        FILETIME Kept{};
        CHECK(After && GetFileTime(After.value_, &Kept, nullptr, nullptr) && !CompareFileTime(&Created, &Kept));
        After = Handle();
        ReferenceStream.close();
        Local.Value().reset();
        NewContent.Value().reset();
        // Keep a protected DACL protected on the next replacement as well.
        DWORD Needed{};
        GetFileSecurityW(Native.c_str(), DACL_SECURITY_INFORMATION, nullptr, 0, &Needed);
        QByteArray Security(Needed, Qt::Uninitialized);
        CHECK(Needed && GetFileSecurityW(Native.c_str(), DACL_SECURITY_INFORMATION, Security.data(), Needed, &Needed));
        CHECK(SetSecurityDescriptorControl(Security.data(), SE_DACL_PROTECTED, SE_DACL_PROTECTED));
        CHECK(SetFileSecurityW(Native.c_str(), DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, Security.data()));
        auto ProtectedAcl = Dacl();
        CHECK(!ProtectedAcl.isEmpty() && ProtectedAcl[0] == 1);
        auto ProtectedItem = E.Stat(To, {});
        CHECK(ProtectedItem.HasValue());
        auto Again = Writer->BeginWrite(To, {true, ProtectedItem.Value().id_.revision_}, {});
        CHECK(Again.HasValue());
        CHECK(Again.Value()->Append(Changed, {}).HasValue());
        auto Replaced = Again.Value()->Commit({});
        if (!Replaced.HasValue()) qWarning() << "protected replacement" << Replaced.Failure().code_.c_str();
        CHECK(Replaced.HasValue());
        CHECK(Dacl() == ProtectedAcl);
    }
    // A folder shown in a list is the same folder after a file appears in it.
    {
        CHECK(QDir().mkdir(Dir + "/listed"));
        Sleep(50);
        QFile Late(Dir + "/listed/late.txt");
        CHECK(Late.open(QIODevice::WriteOnly));
        Late.close();
        auto Listed = Reader->Enumerate(*Root, {}).get();
        CHECK(Listed.HasValue());
        auto Page = Listed.Value()->Next(256, {}).get();
        CHECK(Page.HasValue());
        const auto& Entries = Page.Value().entries_;
        const auto Folder = std::ranges::find(Entries, "listed", &hc::storage::EntrySnapshot::name_);
        CHECK(Folder != Entries.end() && Folder->id_.revision_);
        CHECK(E.Call("fs.rename", {{1, Uri(Folder->locator_)}, {3, Uri(*Child(*Root, "moved"))},
            {5, QByteArray::fromStdString(Folder->id_.revision_->token_)}}, {}, true).HasValue());
        CHECK(QDir(Dir + "/moved").removeRecursively());
    }
    // One full subscription mailbox must not keep an independent watch
    // from seeing the change. After space returns send exactly one refresh.
    {
        struct Events {
            QSemaphore armed_, full_, received_, refreshed_, done_;
            std::atomic_bool accept_ = false;
        };
        auto Signals = std::make_shared<Events>();
        std::stop_source End;
        Principal Caller{A, User.pub_, QByteArray(32, 'Z'), 7};
        Request Watch{"fs.watch", {}, 7, 10000, {{1, Uri(*Root)}}};
        for (int I = 0; I < 2; ++I) {
            auto Emit = [Signals, I](QCborMap M) {
                if (M.value(1) == "fs.watch") Signals->armed_.release();
                else if (I) Signals->received_.release();
                else if (!Signals->accept_) { Signals->full_.release(); return false; }
                else if (M.value(4).toBool()) Signals->refreshed_.release();
                return true;
            };
            auto Finish = [Signals](Frame) { Signals->done_.release(); return true; };
            CHECK(O.defer_(Caller, {Kind::Request, quint64(1 + 2 * I), 0, 0, Encode(Watch.Fields())},
                End.get_token(), Emit, Finish));
        }
        CHECK(Signals->armed_.tryAcquire(2, 3000));
        QFile NewItem(Dir + "/notification");
        CHECK(NewItem.open(QIODevice::NewOnly | QIODevice::WriteOnly));
        NewItem.close();
        CHECK(Signals->full_.tryAcquire(1, 2000) && Signals->received_.tryAcquire(1, 2000));
        Signals->accept_ = true;
        CHECK(Signals->refreshed_.tryAcquire(1, 2000));
        End.request_stop();
        CHECK(Signals->done_.tryAcquire(2, 2000));
    }
    auto NextEvent = [](Ticket& T, QString Name) {
        QDeadlineTimer End(10000);
        while (!End.hasExpired() && !T.result_.isFinished()) {
            if (auto Event = T.Take()) {
                if (Event->Fields().value(1) == Name) return Event->Fields();
            } else Sleep(10);
        }
        return QCborMap{};
    };
    QList<Ticket> Watches;
    for (int I = 0; I < 40; ++I)
        Watches << Connection->Submit({"fs.watch", B, 0, 15000, {{1, Uri(*Root)}}});
    for (auto& Watch : Watches) CHECK(!NextEvent(Watch, "fs.watch").isEmpty());
    QList<qint64> Lists, Reads;
    bool Stress = Args.contains("watches");
    for (int I = 0; I < (Stress ? 31 : 1); ++I) {
        QElapsedTimer Time;
        Time.start();
        CHECK(E.Call("fs.list", {{1, Uri(*Root)}}, {}).HasValue());
        Lists << Time.nsecsElapsed();
        Time.restart();
        CHECK(E.Call("fs.read", {{1, Uri(Row.locator_)}, {3, 0}, {4, 5},
            {5, QByteArray::fromStdString(Row.id_.revision_->token_)}}, {}).HasValue());
        Reads << Time.nsecsElapsed();
    }
    if (Stress) {
        std::sort(Lists.begin(), Lists.end());
        std::sort(Reads.begin(), Reads.end());
        qInfo() << "40 watches, median us list/read" << Lists[15] / 1000 << Reads[15] / 1000;
    }
    auto Pending = Watches.takeFirst();
    CHECK(Copy.rename(Dir + "/changed.txt"));
    // Windows can report the old and the new name in two batches.
    for (bool Came = false, Gone = false; !Came || !Gone;) {
        const auto Changes = NextEvent(Pending, "fs.changed");
        CHECK(!Changes.isEmpty());
        Came |= Changes.value(2).toArray().contains("changed.txt");
        Gone |= Changes.value(3).toArray().contains("copy.txt");
    }
    if (Stress) {
        QSet<QString> Gone;
        for (int I = 0; I < 1000; ++I) {
            auto Name = QString::number(I);
            QFile File(Dir + "/" + Name);
            CHECK(File.open(QIODevice::NewOnly | QIODevice::WriteOnly));
            if (!I) CHECK(File.write(QByteArray(64, 1)) == 64);
            File.close();
            CHECK(File.rename(Dir + "/" + Name + ".new") && File.remove());
            Gone << Name << Name + ".new";
        }
        while (!Gone.isEmpty()) {
            auto Change = NextEvent(Pending, "fs.changed");
            CHECK(!Change.isEmpty());
            if (Change.value(4).toBool()) { qInfo() << "watch overflow, refresh requested"; break; }
            for (auto V : Change.value(3).toArray()) Gone.remove(V.toString());
        }
    }
    for (auto& Watch : Watches) Connection->Cancel(Watch.id_);
    for (auto& Watch : Watches) CHECK(Connection->Wait(Watch).kind_ == Kind::Error);
    auto Old = Connection->Wait(Connection->Submit({"peer.status", B})).Fields().value(4).toString();
    CHECK(!Old.isEmpty());
    Instance->Drain(QByteArray(16, 'u'));
    Sleep(500);
    Instance->Drain({});
    CHECK(!NextEvent(Pending, "fs.watch").isEmpty());
    CHECK(NextEvent(Pending, "fs.changed").value(4).toBool());
    Connection->Cancel(Pending.id_);
    CHECK(Connection->Wait(Pending).kind_ == Kind::Error);
    auto New = Connection->Wait(Connection->Submit({"peer.status", B})).Fields().value(4).toString();
    CHECK(!New.isEmpty() && Old != New);
    CHECK(Connection->Wait(Connection->Submit({"close", B})).kind_ == Kind::Response);
    Pc.pin_ = User.pub_;
    CHECK(SaveComputer(T.path(), Pc, User.priv_));
    auto WrongKey = Connection->Wait(Connection->Submit({"peer.status", B}));
    CHECK(WrongKey.kind_ == Kind::Error && WrongKey.Fields().value(2) == "peer.key-changed");
    CHECK(ForgetComputer(T.path(), B));
    auto Unknown = Connection->Wait(Connection->Submit({"peer.status", B}));
    CHECK(Unknown.kind_ == Kind::Error && Unknown.Fields().value(2) == "peer.unknown");
    return 0;
}
}
#include "panelServer.hpp"

int main(int Argc, char** Argv)
{
    if (Argc > 1 && QByteArray(Argv[1]) == "render") {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        QGuiApplication App(Argc, Argv);
        return run(false);
    }
    QCoreApplication App(Argc, Argv);
    if (App.arguments().value(1) == "--remote-peer") return ListenPeer(App.arguments().value(2));
    if (App.arguments().value(1) == "vm-client") return vmClient();
    if (App.arguments().value(1) == "panel-server") return hc::remote::test::PanelServer().Run();
    return run(App.arguments().contains("unit"));
}
