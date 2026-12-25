#include "stdafx.h"

/// 공통 라이브러리
#include <commonLibs/remote/pair/pair.hpp>
#include "../test.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <qt_windows.h>
#include <thread>

using namespace hc::remote::pair;
namespace
{
const QByteArray Session(32, 's'), Id(16, 'i'), Next(32, 'n');
const Peer A{QByteArray(16, 'A'), "A", "Ahost", "Auser", "Anotify", "Aadmin"};
const Peer B{QByteArray(16, 'B'), "B", "Bhost", "Buser", "Bnotify", "Badmin"};
const Policy Local{1, {"D:/test"}};
const auto Text = QStringLiteral("E000-1039-1600-0G40-R40M-30E2-09KN");
Code code() { return std::move(*Code::Parse(Text)); }
QByteArray start(Initiator& Client)
{
    return Client.Start(code(), A, QByteArray(32, 'a'), Session, B.host_, 0);
}

QByteArray pipeRoundTrip(const QByteArray& Bytes)
{
    HANDLE In{}, Out{};
    if (!CreatePipe(&In, &Out, nullptr, 4096)) return {};
    QByteArray Result(Bytes.size(), 0);
    DWORD Written{}, Read{};
    bool Ok = WriteFile(Out, Bytes.constData(), DWORD(Bytes.size()), &Written, nullptr)
        && ReadFile(In, Result.data(), DWORD(Result.size()), &Read, nullptr);
    CloseHandle(In);
    CloseHandle(Out);
    return Ok && Written == Bytes.size() && Read == Written ? Result : QByteArray();
}

int unit()
{
    CHECK(Code::Parse(Text));
    auto Value = code();
    CHECK(Value.address_ == 0xc0000201 && Value.port_ == 42022);
    CHECK(Value.secret_.View().toByteArray().toHex() == "00010203040506070809");
    CHECK(Value.Display().View() == Text.toLatin1());
    CHECK(Code::Parse(u" eOOo I039-l6000g40 r40M30e2 09kn "));
    CHECK(!Code::Parse(Text.left(30)) && !Code::Parse(Text + "0") && !Code::Parse(u"U"));
    for (int I = 0; I < Text.size(); ++I) {
        if (Text[I] == '-') continue;
        auto Bad = Text;
        Bad[I] = Bad[I] == '0' ? '1' : '0';
        CHECK(!Code::Parse(Bad));
    }
    auto Generated = Code::Generate(0xffffffff, 65535);
    auto Decoded = Code::Parse(QString::fromLatin1(Generated.Display().View()));
    CHECK(Decoded && Decoded->secret_.View() == Generated.secret_.View());
    Initiator Client;
    Receiver Server;
    Server.Open(code(), B, Local, 0);
    const auto Request = start(Client);
    const auto Challenge = Server.Begin(Request, Session, Id, QByteArray(32, 'b'), "loop", 0);
    CHECK(Challenge.right(32).toHex() == "52848e52bb52b71353f0ebd56027e759c0db64bba2c8e23f22be60495f2ed0be");
    auto Proof = Client.Confirm(Challenge, 1);
    CHECK(Proof.right(32).toHex() == "b1f0760bd54f48693789f749efbf0570728b22c152508ab9e6c7f5a0c65cd4e6");
    CHECK(Client.Verified() == B && Client.Summary() == Local.Summary());
    CHECK(Client.Confirm(Challenge, 2).isEmpty());
    Secret<32> Expected;
    memcpy(Expected.Data(), Proof.constData() + Proof.size() - 32, 32);
    QRandomGenerator Rng(42);
    for (int I = 0; I < 10000; ++I) {
        auto Bad = Proof;
        Bad[Rng.bounded(int(Bad.size()))] ^= char(Rng.bounded(1, 256));
        if (I % 3 == 0) Bad.truncate(Rng.bounded(int(Bad.size())));
        if (I % 3 == 1) Bad.append(QByteArray(Rng.bounded(1, 64), char(I)));
        CHECK(!detail::VerifyProof(Bad, Expected));
    }
    CHECK(!Server.Finish(Proof, Session, 600000));
    CHECK(Server.Begin(Request, Session, Id, Next, "loop", 600000).isEmpty());
    Server.Open(code(), B, Local, 0);
    for (int I = 0; I < 5; ++I) {
        CHECK(!Server.Begin(Request, Session, Id, Next, "loop", I * 1000).isEmpty());
        Server.Abort(Session);
    }
    CHECK(Server.Begin(Request, Session, Id, Next, "loop", 5000).isEmpty());
    Server.Open(code(), B, Local, 0);
    CHECK(!Server.Finish(Proof, Session, 1));
    CHECK(!Server.Begin(Request, Next, Id, Next, "loop", 2).isEmpty());
    CHECK(!Server.Finish(Proof, Next, 3));
    CHECK(Server.Begin(Request, Next, Id, Next, "loop", 4).isEmpty());
    Server.Cancel();
    CHECK(Server.Begin(Request, Next, Id, Next, "loop", 3000).isEmpty());
    for (auto Field : {B.user_, B.host_, B.admin_, B.notify_, QByteArray(32, 'b'), QByteArray("read"), Id}) {
        Initiator Other;
        CHECK(start(Other) == Request);
        auto Bad = Challenge;
        auto Pos = Bad.indexOf(Field);
        CHECK(Pos >= 0);
        Bad[Pos] ^= 1;
        CHECK(Other.Confirm(Bad, 3).isEmpty() && !Other.Verified());
    }
    Initiator Wrong;
    CHECK(!Wrong.Start(Code::Generate(1), A, QByteArray(32, 'a'), Session, B.host_, 0).isEmpty());
    CHECK(Wrong.Confirm(Challenge, 1).isEmpty());
    Initiator Middle;
    Server.Open(code(), B, Local, 0);
    auto Forged = start(Middle);
    Forged.replace(A.user_, "other");
    CHECK(Middle.Confirm(Server.Begin(Forged, Session, Id, Next, "loop", 0), 1).isEmpty());
    return 0;
}

int loop()
{
    Receiver Server;
    Initiator Client;
    Server.Open(code(), B, Local, 0);
    auto Request = pipeRoundTrip(start(Client));
    QByteArray First, Second;
    auto Begin = [&] { return Server.Begin(Request, Session, Id, Next, "local", 0); };
    std::jthread One([&] { First = Begin(); });
    std::jthread Two([&] { Second = Begin(); });
    One.join();
    Two.join();
    CHECK(First.isEmpty() != Second.isEmpty());
    auto Proof = pipeRoundTrip(Client.Confirm(pipeRoundTrip(First + Second), 1));
    auto Record = Server.Finish(Proof, Session, 2);
    CHECK(Record && !Server.Finish(Proof, Session, 3));
    CHECK(Server.Begin(Request, Session, Id, Next, "other", 2000).isEmpty());
    QTemporaryDir Temp;
    CHECK(Temp.isValid());
    auto File = Temp.filePath("peers");
    Registry Store(File);
    CHECK(Store.Stage(*Record, 3) && !Store.Active(A.id_));
    CHECK(!Store.Authenticate(A.id_, A.user_, Session, true, 4));
    CHECK(!Store.Authenticate(A.id_, A.user_, Next, false, 4));
    CHECK(!Store.Authenticate(A.id_, B.user_, Next, true, 4));
    // No final reply is needed on the pairing transport.
    CHECK(Store.Authenticate(A.id_, A.user_, Next, true, 5));
    Registry Reload(File);
    auto Saved = Reload.Active(A.id_);
    CHECK(Saved && Saved->local_.Summary() == Local.Summary());
    auto Replacement = *Record;
    Replacement.peer_.user_[0] ^= 1;
    ++Replacement.local_.generation_;
    CHECK(Reload.Stage(Replacement, 7));
    CHECK(Reload.Active(A.id_)->peer_ == A && Registry(File).Active(A.id_)->peer_ == A);
    CHECK(!Reload.Authenticate(A.id_, Replacement.peer_.user_, Next, false, 8));
    CHECK(Reload.Authenticate(A.id_, Replacement.peer_.user_, Next, true, 9));
    CHECK(!Reload.Authenticate(A.id_, A.user_, Next, true, 9));
    CHECK(Registry(File).Active(A.id_)->local_.generation_ == Replacement.local_.generation_);
    CHECK(Reload.Revoke(A.id_) && !Reload.Active(A.id_));
    CHECK(Reload.Stage(*Record, 10) && Reload.Expire(600000));
    CHECK(!Reload.Authenticate(A.id_, A.user_, Next, true, 600000));
    CHECK(Reload.Stage(*Record, 10));
    CHECK(!Registry(File).Authenticate(A.id_, A.user_, Next, true, 12));
    return 0;
}
}

int main(int Argc, char** Argv)
{
    QCoreApplication App(Argc, Argv);
    return App.arguments().contains("unit") ? unit() : loop();
}
