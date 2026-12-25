#include "stdafx.h"
#include "../test.hpp"

/// 외부 라이브러리
#include <winsock2.h>
#include <libssh/libssh.h>

/// 모듈
#include "pluginHost/peer/peer.hpp"
#include "UniqueLibs/remote/peer/receiver.hpp"
#include "commonLibs/remote/ipc/pipe.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <array>
#include <QTemporaryDir>
#include <QSemaphore>
#include <QScopeGuard>
#include <QRandomGenerator>
#include <QElapsedTimer>
#include "HyperCommanderBuiltInPlugin/HyperSsh/server/limits.hpp"

using namespace hc::remote;
using namespace hc::remote::peer;
namespace
{
const HcPeerApi* Api = nullptr;
quint16 Port = 0;
const QByteArray Id(16, 'a');
#define SSH(F) reinterpret_cast<decltype(&F)>(GetProcAddress(GetModuleHandleW(L"ssh.dll"), #F))

#include "key.hpp"

SOCKET dial()
{
    auto S = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in A{};
    A.sin_family = AF_INET;
    A.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    A.sin_port = htons(Port);
    if (connect(S, reinterpret_cast<sockaddr*>(&A), sizeof A)) {
        closesocket(S);
        return INVALID_SOCKET;
    }
    return S;
}

struct Pair
{
    pair::Code code_;
    pair::Peer self_;
    pair::Initiator client_;
    static int Run(void* Context, int Event, int, const char* Session, int Length, const char* Host,
        const char* Input, int Size, char* Output, int Capacity)
    {
        auto& P = *static_cast<Pair*>(Context);
        QByteArray Random(32, 0);
        for (auto& C : Random) C = char(QRandomGenerator::system()->generate());
        auto Value = Event == HcClientStart
            ? P.client_.Start(std::move(P.code_), P.self_, Random, QByteArray(Session, Length), Host, GetTickCount64())
            : P.client_.Confirm(QByteArray::fromBase64(QByteArray(Input, Size)), GetTickCount64());
        auto Bytes = Value.toBase64();
        if (Bytes.isEmpty() || Bytes.size() > Capacity) return -1;
        memcpy(Output, Bytes.constData(), Bytes.size());
        return int(Bytes.size());
    }
};

struct Client
{
    void* session_ = nullptr;
    std::array<Decoder, 16> decoders_;
    std::array<QList<Frame>, 16> queues_;
    ~Client() { Close(); }
    void Close()
    {
        if (session_) Api->release(std::exchange(session_, nullptr));
        decoders_ = {};
        queues_ = {};
    }
    bool Sign(const Key& Host, const Key& User)
    {
        session_ = Api->connect(dial(), Host.pub_.constData(), Id.toHex().constData(), User.priv_.constData(), nullptr, nullptr);
        return session_ != nullptr;
    }
    int Open(const char* Name) { return Api->open(session_, Name); }
    std::optional<Frame> Read(int I)
    {
        auto& D = decoders_.at(I);
        auto& Frames = queues_.at(I);
        while (Frames.isEmpty()) {
            char Buffer[4096];
            int N = Api->receive(session_, I, Buffer, sizeof Buffer, 2500);
            if (N <= 0 || !D.Feed({Buffer, N}, Frames)) return {};
        }
        return Frames.takeFirst();
    }
    bool Write(int I, const Frame& F)
    {
        auto B = Pack(F);
        return !B.isEmpty() && Api->send(session_, I, B.constData(), int(B.size())) == B.size();
    }
    Offer offer_{"1", "peer", "test", {"session", "update.notice", "fs.read", "fs.write", "index.query", "shell", "unknown"}};
    bool Hello(int I)
    {
        if (!Write(I, {Kind::Hello, 0, 0, 0, Encode(offer_.Fields())})) return false;
        auto R = Read(I);
        if (!R || R->kind_ != Kind::Welcome) return false;
        auto Common = Offer::Parse(R->Fields());
        if (!Common || Common->features_.contains("unknown")) return false;
        offer_ = *Common;
        return true;
    }
    bool Send(int I, quint64 Serial, QString Op, QCborMap Args = {})
    {
        Request R{Op, {}, 7, 10000, Args};
        return Write(I, {Kind::Request, Serial, 0, 0, Encode(R.Fields())});
    }
};

// Exercise forbidden requests directly with the stock libssh client. These
// calls intentionally do not go through our client's subsystem allowlist.
int denied(const Key& User, bool Authenticate)
{
    auto S = SSH(ssh_new)();
    auto Fd = dial();
    auto Cleanup = qScopeGuard([&] { SSH(ssh_disconnect)(S); SSH(ssh_free)(S); closesocket(Fd); });
    long Timeout = 3;
    bool Off = false;
    auto U = Id.toHex();
    CHECK(!SSH(ssh_options_set)(S, SSH_OPTIONS_HOST, "127.0.0.1"));
    CHECK(!SSH(ssh_options_set)(S, SSH_OPTIONS_FD, &Fd));
    CHECK(!SSH(ssh_options_set)(S, SSH_OPTIONS_USER, U.constData()));
    CHECK(!SSH(ssh_options_set)(S, SSH_OPTIONS_TIMEOUT, &Timeout));
    CHECK(!SSH(ssh_options_set)(S, SSH_OPTIONS_PROCESS_CONFIG, &Off));
    CHECK(!SSH(ssh_connect)(S));
    if (!Authenticate) {
        CHECK(SSH(ssh_userauth_password)(S, nullptr, "denied") != SSH_AUTH_SUCCESS);
        CHECK(SSH(ssh_userauth_try_publickey)(S, nullptr, User.key_) != SSH_AUTH_SUCCESS);
        auto C = SSH(ssh_channel_new)(S);
        if (C) {
            CHECK(SSH(ssh_channel_open_session)(C) != SSH_OK);
            SSH(ssh_channel_free)(C);
        }
        return 0;
    }
    CHECK(SSH(ssh_userauth_publickey)(S, nullptr, User.key_) == SSH_AUTH_SUCCESS);
    auto C = SSH(ssh_channel_new)(S);
    CHECK(C && SSH(ssh_channel_open_forward)(C, "127.0.0.1", 1, "127.0.0.1", 1) != SSH_OK);
    SSH(ssh_channel_free)(C);
    C = SSH(ssh_channel_new)(S);
    CHECK(C && !SSH(ssh_channel_open_session)(C));
    CHECK(SSH(ssh_channel_request_subsystem)(C, "sftp") != SSH_OK);
    CHECK(SSH(ssh_channel_request_subsystem)(C, "other") != SSH_OK);
    CHECK(SSH(ssh_channel_request_exec)(C, "denied") != SSH_OK);
    CHECK(SSH(ssh_channel_request_shell)(C) != SSH_OK);
    CHECK(SSH(ssh_channel_request_pty)(C) != SSH_OK);
    // auth-agent-req is fire-and-forget in libssh. Check the corresponding channel open below.
    SSH(ssh_channel_request_auth_agent)(C);
    CHECK(SSH(ssh_channel_request_x11)(C, 0, "MIT-MAGIC-COOKIE-1", "0000", 0) != SSH_OK);
    SSH(ssh_channel_free)(C);
    C = SSH(ssh_channel_new)(S);
    CHECK(C && SSH(ssh_channel_open_auth_agent)(C) != SSH_OK);
    SSH(ssh_channel_free)(C);
    return 0;
}

int unit()
{
    const ::peer::Admission Budget{100};
    CHECK(Budget.Accept(15099, 262144, 64));
    CHECK(!Budget.Accept(15100, 0, 0) && !Budget.Accept(100, 262145, 1) && !Budget.Accept(100, 64, 65));
    CHECK(admit(31, 3, 7, 1023));
    CHECK(!admit(32, 0, 0, 0) && !admit(0, 4, 0, 0) && !admit(0, 0, 8, 0) && !admit(0, 0, 0, 1024));
    CHECK(sameNetwork(0xc0000201, 0xc0000202, 24));
    CHECK(!sameNetwork(0xc0000201, 0xc0000301, 24));
    CHECK(!sameNetwork(0xc0000201, 0xc0000201, 0));
    Gate G;
    G.generation_ = 7;
    G.features_ = Features();
    // A transport success indication is not a locally verified signature.
    CHECK(!G.Check(HcOpen, 0) && !G.Check(HcSubsystem, 0, Control));
    CHECK(!G.Check(52, 0)); // SSH_MSG_USERAUTH_SUCCESS is not a channel authorization.
    CHECK(!G.Check(HcOpen, 0));
    G.verified_ = true;
    CHECK(G.Check(HcOpen, 0) && G.Check(HcSubsystem, 0, Control));
    CHECK(!G.Check(HcSubsystem, 1, Data) && !G.Check(HcSubsystem, 1, "sftp"));
    G.negotiated_ = true;
    G.channels_.insert(0, Control);
    CHECK(!G.Check(HcSubsystem, 0, Control));
    CHECK(G.Check(HcSubsystem, 1, Data) && G.Check(HcSubsystem, 2, Index) && G.Check(HcSubsystem, 3, Terminal));
    for (const auto& F : Features()) CHECK(!permits(Address, F));
    CHECK(!permits(Index, "shell") && !permits(Terminal, "fs.read") && !permits(Data, "job.submit"));
    CHECK(!permits(Control, "exec") && !permits(Control, "address.notify"));
    return 0;
}

int loop()
{
    Api = Engine();
    CHECK(Api);
    Key Host, User, Notify, Other;
    CHECK(Host.Make() && User.Make() && Notify.Make() && Other.Make());
    QTemporaryDir Temp;
    CHECK(Temp.isValid());
    pair::Registry Store(Temp.filePath("peers"));
    pair::Receiver Pairing;
    pair::Peer B{QByteArray(16, 'b'), "B", Host.pub_, "Buser", "Bnotify", "Badmin"};
    pair::Peer A{Id, "A", "Ahost", User.pub_, Notify.pub_, "Aadmin"};
    pair::Policy Policy{7, {Temp.path()}, true, false};
    QSemaphore Ready, SlowStarted;
    quint32 Pid = 0;
    std::atomic_int Count = 0, Addresses = 0;
    Options O;
    O.enabled_ = true;
    O.bind_ = "127.0.0.1";
    O.port_ = 0;
    O.hostPrivate_ = Host.priv_;
    O.registry_ = &Store;
    O.pairing_ = &Pairing;
    O.features_ << "fs.read" << "fs.write" << "index.query" << "shell";
    O.ready_ = [&](quint16 Value, quint32 Process) { Port = Value; Pid = Process; Ready.release(); };
    O.request_ = [&](const Principal& Who, const QString&, const Frame& F) {
        if (Who.peer_ == Id && Who.key_ == User.pub_ && Who.generation_ == 7 && !Who.address_) ++Count;
        if (F.kind_ == Kind::Request && F.Fields().value(1) == "index.query") {
            if (F.Fields().value(5).toMap().value(1).toByteArray() == "a")
                return Frame{Kind::Response, F.request_, 0, 0, Encode({{1, QByteArray("a")}})};
            SlowStarted.release();
            Sleep(10000);
            return Frame{Kind::Response, F.request_, 0, 0, Encode({})};
        }
        if (F.kind_ == Kind::Request)
            return Frame{Kind::Open, F.request_, 5, 0, Encode({{5, F.Fields().value(1) == "fs.read" ? "send" : "receive"}})};
        if (F.kind_ == Kind::Data) return Frame{Kind::Credit, F.request_, 5, F.seq_ + quint64(F.body_.size()),
            Encode({{1, qint64(F.body_.size())}})};
        return Frame{Kind::Response, F.request_, 0, 0, Encode({})};
    };
    int Step = 0;
    std::atomic_bool Available = false;
    O.next_ = [&](const Principal&, const QString&, quint64 Request, quint64 Stream, quint64 Offset,
        quint32 Limit) -> std::optional<Frame> {
        if (Request >= 7 && !Available.load()) {
            if (Step == 3) { Step = 2; return Frame{Kind::Response, Request, 0, 0, Encode({})}; }
            return {};
        }
        if (Request >= 7) {
            if (!Offset) return Frame{Kind::Data, Request, Stream, 0, QByteArray(1, 'a')};
            if (Available.exchange(false)) {
                Step = 3;
                return Frame{Kind::End, Request, Stream, Offset, Encode({})};
            }
        }
        if (Step == 0 && Limit >= 8192) {
            ++Step;
            return Frame{Kind::Data, Request, Stream, Offset, QByteArray(8192, 'q')};
        }
        if (Step == 1 && Limit >= 8192) {
            ++Step;
            return Frame{Kind::End, Request, Stream, Offset, Encode({})};
        }
        if (Step == 2) return Frame{Kind::Response, Request, 0, 0, Encode({})};
        return {};
    };
    O.address_ = [&](const Principal& Who, QString Source, quint16 Candidate, qint64 Seq) {
        if (Who.address_ && Who.key_ == Notify.pub_ && Source == "127.0.0.1" && Candidate == 42022 && Seq == 1)
            ++Addresses;
        return Addresses == 1;
    };
    Receiver Server(O);
    CHECK(Ready.tryAcquire(1, 8000) && Port && Pid);
    Client C;
    CHECK(!C.Sign(Host, Other));
    auto Code = pair::Code::Generate(0x7f000001, Port);
    Pair P;
    P.self_ = A;
    P.code_ = std::move(*pair::Code::Parse(QString::fromLatin1(Code.Display().View())));
    Pairing.Open(std::move(Code), B, Policy, GetTickCount64());
    C.session_ = Api->connect(dial(), nullptr, nullptr, nullptr, Pair::Run, &P);
    CHECK(C.session_ && P.client_.Verified() == B && !Store.Active(Id));
    C.Close();
    CHECK(!denied(User, false) && !Store.Active(Id));
    const bool Signed = C.Sign(Host, User);
    if (!Signed) qWarning() << "sign result" << Api->connectError() << "activated" << bool(Store.Active(Id));
    CHECK(Signed);
    CHECK(Store.Active(Id));
    CHECK(C.Open(Data) == -1);
    C.offer_.window_ = 8192;
    auto ControlId = C.Open(Control);
    CHECK(ControlId >= 0 && C.Hello(ControlId) && !C.offer_.features_.contains("shell"));
    CHECK(C.Open(Terminal) < 0 && C.Open(Address) < 0);
    int D = C.Open(Data);
    CHECK(D >= 0 && C.Hello(D));
    CHECK(C.Send(D, 1, "fs.write"));
    auto Open = C.Read(D);
    CHECK(Open && Open->kind_ == Kind::Open);
    CHECK(C.Write(D, {Kind::Data, 1, 5, 0, QByteArray(2000, 'd')}));
    auto Credit = C.Read(D);
    CHECK(Credit && Credit->kind_ == Kind::Credit && Credit->seq_ == 2000);
    CHECK(C.Write(D, {Kind::End, 1, 5, 2000, Encode({})}));
    auto Final = C.Read(D);
    CHECK(Final && Final->Final() && Count == 3);
    CHECK(C.Send(D, 3, "fs.read"));
    auto Output = C.Read(D);
    CHECK(Output && Output->kind_ == Kind::Open);
    auto Received = C.Read(D);
    CHECK(Received && Received->kind_ == Kind::Data && Received->body_ == QByteArray(8192, 'q'));
    CHECK(C.Write(D, {Kind::Credit, 3, 5, 8192, Encode({{1, 8192}})}));
    auto End = C.Read(D);
    CHECK(End && End->kind_ == Kind::End && End->seq_ == 8192);
    CHECK(C.Read(D) && Count == 4);
    CHECK(C.Send(D, 5, "fs.write") && C.Read(D));
    CHECK(C.Write(D, {Kind::Cancel, 5, 0, 0, Encode({})}));
    auto Cancelled = C.Read(D);
    CHECK(Cancelled && Cancelled->kind_ == Kind::Error && Cancelled->Fields().value(2) == "cancel");
    bool Measure = QCoreApplication::arguments().contains("latency");
    auto Median = [](QList<qint64> Values, const char* Label) {
        std::sort(Values.begin(), Values.end());
        auto Us = Values[Values.size() / 2] / 1000;
        qInfo() << Label << "median us" << Us;
        return Us;
    };
    if (Measure) {
        QList<qint64> Times;
        for (int N = 0; N < 31; ++N) {
            auto Serial = quint64(7 + 2 * N);
            CHECK(C.Send(D, Serial, "fs.read") && C.Read(D));
            QElapsedTimer T;
            T.start();
            Available = true;
            Server.Notify();
            auto Byte = C.Read(D);
            Times << T.nsecsElapsed();
            CHECK(Byte && Byte->body_ == "a");
            CHECK(C.Write(D, {Kind::Credit, Serial, 5, 1, Encode({{1, 1}})}));
            CHECK(C.Read(D) && C.Read(D));
        }
        CHECK(Median(Times, "notify") <= 10000);
    }
    int I = C.Open(Index);
    CHECK(I >= 0 && C.Hello(I));
    if (Measure) {
        QList<qint64> Times;
        for (int N = 0; N < 31; ++N) {
            QElapsedTimer Timer;
            Timer.start();
            CHECK(C.Send(I, 1 + N * 2, "index.query", {{1, QByteArray("a")}}));
            auto Reply = C.Read(I);
            Times << Timer.nsecsElapsed();
            CHECK(Reply && Reply->Fields().value(1).toByteArray() == "a");
        }
        CHECK(Median(Times, "one byte") <= 5000);
    }
    CHECK(C.Send(I, 63, "index.query") && SlowStarted.tryAcquire(1, 1000));
    CHECK(C.Send(ControlId, 1, "session") && C.Read(ControlId));
    Client Concurrent;
    CHECK(Concurrent.Sign(Host, User) && Concurrent.Open(Control) == 0 && Concurrent.Hello(0));
    CHECK(Concurrent.Send(0, 1, "session") && Concurrent.Read(0));
    if (Measure) {
        QList<qint64> Same, Other;
        for (int N = 0; N < 31; ++N) {
            QElapsedTimer T;
            T.start();
            CHECK(C.Send(ControlId, 3 + 2 * N, "session") && C.Read(ControlId));
            Same << T.nsecsElapsed();
            T.restart();
            CHECK(Concurrent.Send(0, 3 + 2 * N, "session") && Concurrent.Read(0));
            Other << T.nsecsElapsed();
        }
        CHECK(Median(Same, "other channel") <= 20000);
        CHECK(Median(Other, "other session") <= 20000);
    }
    Concurrent.Close();
    Sleep(10000);
    CHECK(C.Read(I));
    C.Close();
    CHECK(!denied(User, true));
    Client Reverse;
    CHECK(Reverse.Sign(Host, Notify));
    CHECK(Reverse.Open(Control) < 0 && Reverse.Open(Index) < 0 && Reverse.Open(Terminal) < 0 && Reverse.Open(Data) < 0);
    int AChannel = Reverse.Open(Address);
    Reverse.offer_.features_ = {"address.notify"};
    CHECK(AChannel >= 0 && Reverse.Hello(AChannel));
    CHECK(Reverse.Send(AChannel, 1, "address.notify", {{1, 1}, {2, 42022}}) && Reverse.Read(AChannel));
    // The latency mode adds 31 deferred reads and 31 one-byte queries.
    CHECK(Addresses == 1 && Count == 6 + (Measure ? 2 * 31 : 0));
    Reverse.Close();
    Client Again;
    CHECK(Again.Sign(Host, User) && Again.Open(Control) == 0 && Again.Hello(0));
    CHECK(Again.Send(0, 1, "session") && Again.Read(0));
    Server.Drain(QByteArray(16, 'u'));
    auto Notice = Again.Read(0);
    CHECK(Notice && Notice->kind_ == Kind::Draining);
    Server.Drain({});
    Server.Drain(QByteArray(16, 'v'));
    Notice = Again.Read(0);
    CHECK(Notice && Notice->kind_ == Kind::Draining && Notice->Fields().value(1).toByteArray() == QByteArray(16, 'v'));
    Server.Drain({});
    Client Bare;
    CHECK(Bare.Sign(Host, User)); // Signed but no channel, no incoming frames.
    QElapsedTimer Time;
    Time.start();
    CHECK(Store.Revoke(Id));
    CHECK(!Again.Read(0) && Time.elapsed() < 1500);
    CHECK(Bare.Open(Control) < 0 && !C.Sign(Host, User));
    const auto OldPid = Pid;
    Handle Child(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, OldPid));
    CHECK(Child && TerminateProcess(Child.value_, 2));
    CHECK(Ready.tryAcquire(1, 7000) && OldPid != Pid);
    // Four incomplete exchanges from one address are retained. A fifth
    // connection must close before even the server identification string.
    std::vector<SOCKET> Slow;
    auto Close = qScopeGuard([&] { for (auto Fd : Slow) closesocket(Fd); });
    Time.restart();
    for (int N = 0; N < 5; ++N) {
        auto Fd = dial();
        CHECK(Fd != INVALID_SOCKET);
        Slow.push_back(Fd);
        DWORD Timeout = 2000;
        CHECK(!setsockopt(Fd, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&Timeout), sizeof Timeout));
        char Banner[256];
        int Got = recv(Fd, Banner, sizeof Banner, 0);
        if (N < 4) CHECK(Got >= 4 && !memcmp(Banner, "SSH-", 4));
        else CHECK(Got == 0 || (Got < 0 && WSAGetLastError() == WSAECONNRESET));
    }
    DWORD Timeout = 18000;
    CHECK(!setsockopt(Slow[0], SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&Timeout), sizeof Timeout));
    char Tail[2048];
    while (recv(Slow[0], Tail, sizeof Tail, 0) > 0) {}
    CHECK(Time.elapsed() >= 14000 && Time.elapsed() < 17700);
    // Confirm the address failure counter also rejects subsequent connections
    // when the simultaneous connection count is back to zero.
    for (int I = 0; I < 8; ++I) CHECK(!C.Sign(Host, Other));
    Sleep(600);
    auto Fd = dial();
    CHECK(Fd != INVALID_SOCKET);
    Slow.push_back(Fd);
    Timeout = 2000;
    CHECK(!setsockopt(Fd, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&Timeout), sizeof Timeout));
    auto Got = recv(Fd, Tail, sizeof Tail, 0);
    CHECK(Got == 0 || (Got < 0 && WSAGetLastError() == WSAECONNRESET));
    Server.Stop();
    return 0;
}
}

int main(int Argc, char** Argv)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    QCoreApplication App(Argc, Argv);
    if (App.arguments().value(1) == "--remote-peer") return ListenPeer(App.arguments().value(2));
    return App.arguments().contains("loop") ? loop() : unit();
}
