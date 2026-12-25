#include "stdafx.h"
#include "HyperCommanderAdmin/service/runtime/service.hpp"
#include "../test.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QTemporaryDir>
#include <QFile>
#include <QUuid>

using namespace hc::remote;
using namespace hc::remote::admin;
int main(int Argc, char** Argv)
{
    QCoreApplication App(Argc, Argv);
    QTemporaryDir Temp;
    CHECK(Temp.isValid());
    Policy P{{QByteArray(16, 'a'), QByteArray(16, 'b'), QByteArray(16, 'i'), "SID", {}, QByteArray(72, 'k'), 1},
        Temp.path(), Temp.path(), RootId(Temp.path()), 0x52};
    CHECK(!P.rootId_.isEmpty());
    CHECK(Policy::Parse(P.EncodePolicy()));
    Job Request{QByteArray(16, 'j'), QByteArray(16, 'o'), 4, {{{}, {"safe"}}}};
    if (App.arguments().contains("unit")) {
        for (int Op = -1; Op < 257; ++Op) CHECK(Allowed(Op) == (Op >= 0 && Op <= 8));
        for (auto Part : {"..", ".", "NUL", "COM1.txt", "folder~1", "a:b", "a/", "\\\\?\\C:", "trailing ", "a.", "C:", "\\x"}) {
            Request.items_[0].target_ = {Part};
            if (Inspect(P, Request, false)) {
                qCritical() << "Unexpected component" << Part;
                return 1;
            }
        }
        P.actions_ |= 1 << 10;
        CHECK(P.EncodePolicy().isEmpty());
        return 0;
    }
    auto PipeId = (QStringLiteral("\\\\.\\pipe\\hc-test-") + QUuid::createUuid().toString()).toStdWString();
    Handle Server(CreateNamedPipeW(PipeId.c_str(), PIPE_ACCESS_DUPLEX, PIPE_REJECT_REMOTE_CLIENTS, 1, 4096, 4096, 0, nullptr));
    Handle Local(CreateFileW(PipeId.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr));
    CHECK(Server && Local);
    DWORD Session{}, Pid = GetCurrentProcessId();
    CHECK(ProcessIdToSessionId(Pid, &Session));
    CHECK(MatchCaller(Server.value_, GetCurrentProcess(), Pid, Session));
    CHECK(!MatchCaller(Server.value_, GetCurrentProcess(), Pid + 1, Session));
    CHECK(!MatchCaller(Server.value_, GetCurrentProcess(), Pid, Session + 1));
    CHECK(Inspect(P, Request, false) && Inspect(P, Request, true));
    CHECK(!Inspect(P, Request, true));
    Job SameName = Request;
    SameName.items_ = {{{}, {"SAFE"}}};
    CHECK(!Inspect(P, SameName, false));
    auto Root = Temp.filePath("safe");
    auto Victim = Root + "/victim";
    QFile Test(Victim);
    CHECK(Test.open(QIODevice::WriteOnly));
    Test.close();
    Request.action_ = 1;
    Request.items_ = {Item{{"safe", "victim"}}};
    CHECK(Inspect(P, Request, false));
    CHECK(QFile::rename(Victim, Victim + ".old"));
    CHECK(Test.open(QIODevice::WriteOnly));
    Test.close();
    CHECK(!Inspect(P, Request, true) && Test.exists());
    auto Link = Victim + ".alias";
    CHECK(CreateHardLinkW(Link.toStdWString().c_str(), Victim.toStdWString().c_str(), nullptr));
    Request.items_ = {Item{{"safe", "victim"}}};
    CHECK(!Inspect(P, Request, false));
    CHECK(QFile::remove(Link));
    CHECK(Inspect(P, Request, false) && Inspect(P, Request, true));
    CHECK(!Test.exists());
    Request.items_ = {Item{{"safe", "victim.old"}}};
    P.actions_ = 511;
    P.additional_.append({Root, RootId(Root)});
    CHECK(Policy::Parse(P.EncodePolicy())->additional_ == P.additional_);
    Job Work = Request;
    auto Run = [&](int Action, Item I) {
        Work.action_ = Action;
        Work.items_ = {I};
        return Inspect(P, Work, false) && Inspect(P, Work, true);
    };
    Item Create{{}, {"content"}};
    Create.payload_ = QByteArray(8000, 'x');
    CHECK(Run(5, Create));
    Item Copy{{"content"}, {"copy"}};
    Copy.targetRoot_ = 1;
    CHECK(Run(0, Copy));
    CHECK(QFileInfo(Root + "/copy").size() == 8000);
    Copy.options_ = Replace;
    CHECK(Run(0, Copy));
    Copy.options_ = Move;
    Copy.target_ = {"moved"};
    P.actions_ &= ~(1 << 1);
    Work.items_ = {Copy};
    CHECK(!Inspect(P, Work, false));
    P.actions_ |= 1 << 1;
    CHECK(Run(0, Copy));
    CHECK(!QFile::exists(Temp.filePath("content")));
    CHECK(Run(3, Item{{"safe", "moved"}, {"renamed"}}));
    Item Patch{{"renamed"}};
    Patch.payload_ = Encode({{1, 32}, {2, 0}});
    CHECK(Run(8, Patch));
    Item Folder{{"safe"}};
    Folder.options_ = Tree;
    Work.action_ = 1;
    Work.items_ = {Folder};
    CHECK(Inspect(P, Work, false));
    CHECK(!Inspect(P, Work, true, [](int, qint64, int, const QByteArray&) { return false; }));
    CHECK(QFile::exists(Root + "/copy"));
    CHECK(CreateHardLinkW((Root + "/escape").toStdWString().c_str(), Temp.filePath("renamed").toStdWString().c_str(), nullptr));
    CHECK(!Run(1, Folder));
    CHECK(QFile::remove(Root + "/escape"));
    CHECK(Run(1, Folder));
    CHECK(!QFile::exists(Root));
    Request.items_ = {Item{{"renamed"}}};
    P.rootId_[0] ^= 1;
    CHECK(!Inspect(P, Request, false));
    return 0;
}
