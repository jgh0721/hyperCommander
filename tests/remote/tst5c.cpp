#include "stdafx.h"
#include "test.hpp"
#include "loopback.hpp"
#include "harness.hpp"
#include "screen.hpp"
#include "ipc/pipe.hpp"
#include "storage/write.hpp"
#include "pluginHost/remote/shells.hpp"
#include <winsock2.h>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <future>
#include <psapi.h>
#include <thread>
using namespace hc::remote;
using namespace hc::remote::test;

namespace
{
    // Drives the shell table without a server.
    struct Fake
    {
        struct Pty
        {
            QByteArray output_, input_;
            uint32_t state_ = HC_SHELL_RUNNING, exit_ = UINT32_MAX;
        };
        std::map<uint32_t, Pty> list_;
        bool link_ = true;
        int closed_ = 0;
        static int call(void *E, HcSshShell *Q, const HcSshCallbacks *)
        {
            auto &A = *static_cast<Fake *>(E);
            if (!A.link_)
                return HC_SSH_LINK;
            if (Q->op == HC_SHELL_OPEN)
            {
                Q->id = uint32_t(A.list_.size() + 1);
                A.list_[Q->id];
                return HC_SSH_OK;
            }
            auto &P = A.list_[Q->id];
            Q->exit = P.exit_;
            Q->state = P.state_;
            Q->count = 0;
            if (Q->op == HC_SHELL_READ)
            {
                Q->count = std::min<uint32_t>(Q->data.size, uint32_t(P.output_.size()));
                memcpy(const_cast<char *>(Q->data.data), P.output_.constData(), Q->count);
                P.output_.remove(0, Q->count);
                if (!P.output_.isEmpty())
                    Q->state = HC_SHELL_RUNNING;
            }
            else if (Q->op == HC_SHELL_WRITE)
            {
                Q->count = std::min<uint32_t>(Q->data.size, 1000);
                P.input_.append(Q->data.data, Q->count);
            }
            else if (Q->op == HC_SHELL_CLOSE)
                ++A.closed_;
            return HC_SSH_OK;
        }
    };
    std::shared_ptr<Work> request(std::stop_token Client, QCborMap Args)
    {
        auto W = std::make_shared<Work>();
        W->number_ = 1;
        W->request_ = {"shell", "id", 0, 30000, Args};
        W->client_ = Client;
        W->deadline_ = QDeadlineTimer(30000);
        W->wake_ = [] {};
        return W;
    }
    QCborMap reply(const std::shared_ptr<Work> &W) { return W->replies_.isEmpty() ? QCborMap{} : W->replies_.last().Fields(); }
    QString failure(const std::shared_ptr<Work> &W)
    {
        return !W->replies_.isEmpty() && W->replies_.last().kind_ == Kind::Error ? reply(W).value(2).toString() : QString();
    }
    int unit()
    {
        Handle Wake(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        Fake Server;
        HcSshApi Api{};
        Api.shell = Fake::call;
        HcSshCallbacks C{};
        C.wake = Wake.value_;
        std::stop_source One, Two;
        ShellTable Table;
        auto Do = [&](std::stop_source &Client, QCborMap Args) {
            auto W = request(Client.get_token(), Args);
            if (Table.Handle(W, &Api, &Server, C))
                Table.Step(&Api, &Server, C);
            return W;
        };
        for (auto Bad : {QCborMap{{1, "a"}, {2, "open"}}, QCborMap{{1, "a"}, {2, "open"}, {5, 1025}, {6, 20}}})
            CHECK(failure(Do(One, Bad)) == "name.invalid");
        CHECK(reply(Do(One, {{1, "a"}, {2, "open"}, {5, 80}, {6, 20}})).value(1) == "a");
        CHECK(reply(Do(Two, {{1, "b"}, {2, "open"}, {5, 80}, {6, 20}})).value(1) == "b");
        // Neither the output nor the input of another client is reachable.
        for (auto Mode : {"read", "send", "resize", "close"})
            CHECK(failure(Do(Two, {{1, "a"}, {2, Mode}, {3, QByteArray("x")}, {5, 1}, {6, 1}})) == "link.failed");
        CHECK(Server.list_[1].input_.isEmpty() && !Server.closed_);

        // A waiting read answers with the output, and nothing beyond the window leaves the server.
        auto Read = Do(One, {{1, "a"}, {2, "read"}, {7, 20000}});
        CHECK(Read->replies_.isEmpty() && Table.Remaining() > 15000);
        Server.list_[1].output_ = QByteArray(400000, 'x');
        qint64 Total = 0;
        for (int I = 0; I < 40; ++I)
            Table.Step(&Api, &Server, C);
        CHECK(reply(Read).value(2).toInteger() == 0 && reply(Read).value(3).toByteArray().size() == 16384);
        CHECK(Server.list_[1].output_.size() == 400000 - 262144 && !Table.Again());
        CHECK(failure(Do(One, {{1, "a"}, {2, "read"}, {3, 16385}})) == "name.invalid");
        for (Total = 16384; Total < 400000;)
        {
            auto Next = Do(One, {{1, "a"}, {2, "read"}, {3, Total}});
            CHECK(reply(Next).value(2).toInteger() == Total);
            Total += reply(Next).value(3).toByteArray().size();
        }
        CHECK(Total == 400000);
        // Only the last reader waits.
        auto Old = Do(One, {{1, "a"}, {2, "read"}, {3, Total}, {7, 20000}});
        auto New = Do(One, {{1, "a"}, {2, "read"}, {3, Total}, {7, 20000}});
        CHECK(failure(Old) == "cancel" && New->replies_.isEmpty());
        New->cancel_.request_stop();
        CHECK(WaitForSingleObject(Wake.value_, 0) == WAIT_OBJECT_0);
        Table.Step(&Api, &Server, C);
        CHECK(failure(New) == "cancel");

        // Input is taken whole or not at all.
        int Accepted = 0;
        for (; failure(Do(One, {{1, "a"}, {2, "send"}, {3, QByteArray(16384, 'k')}})).isEmpty(); ++Accepted)
            CHECK(Accepted < 40);
        for (int I = 0; I < 400; ++I)
            Table.Step(&Api, &Server, C);
        CHECK(Server.list_[1].input_.size() == Accepted * 16384 && Accepted >= 16);

        // The end follows the last output and carries the code once.
        Server.list_[1].output_ = "bye";
        Server.list_[1].state_ = HC_SHELL_ENDED;
        Server.list_[1].exit_ = 7;
        Table.Step(&Api, &Server, C);
        auto Last = Do(One, {{1, "a"}, {2, "read"}, {3, Total}});
        CHECK(reply(Last).value(3).toByteArray() == "bye" && reply(Last).value(4).toBool() && reply(Last).value(5).toInteger() == 7);
        CHECK(Table.Count() == 1 && Server.closed_ == 1);
        // The shell goes with its client, and all of them go with the link.
        Two.request_stop();
        CHECK(WaitForSingleObject(Wake.value_, 0) == WAIT_OBJECT_0);
        Table.Step(&Api, &Server, C);
        CHECK(Table.Empty() && Server.closed_ == 2);
        Do(One, {{1, "c"}, {2, "open"}, {5, 80}, {6, 20}});
        auto Waiting = Do(One, {{1, "c"}, {2, "read"}, {7, 20000}});
        Server.link_ = false;
        CHECK(!Table.Step(&Api, &Server, C));
        Table.Lose();
        CHECK(failure(Waiting) == "link.failed" && Table.Empty());
        return 0;
    }

    struct Process
    {
        Handle value_;
        explicit Process(DWORD Id) : value_(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ | PROCESS_TERMINATE, FALSE, Id)) {}
        double Cpu() const
        {
            FILETIME A, B, K, U;
            GetProcessTimes(value_.value_, &A, &B, &K, &U);
            auto Ms = [](FILETIME T) { return (quint64(T.dwHighDateTime) << 32 | T.dwLowDateTime) / 1e4; };
            return Ms(K) + Ms(U);
        }
        qint64 Memory() const
        {
            PROCESS_MEMORY_COUNTERS_EX M{sizeof M};
            K32GetProcessMemoryInfo(value_.value_, reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&M), sizeof M);
            return qint64(M.PrivateUsage);
        }
    };
    // Milliseconds until the broker calls the port of a server that is gone, or -1.
    double calls(int Port, int Ms)
    {
        QElapsedTimer Clock;
        Clock.start();
        const SOCKET Listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        const auto Close = qScopeGuard([&] { closesocket(Listener); });
        sockaddr_in To{};
        To.sin_family = AF_INET;
        To.sin_port = htons(u_short(Port));
        To.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(Listener, reinterpret_cast<sockaddr *>(&To), sizeof To) || listen(Listener, 1))
        {
            printf("port %d: %d\n", Port, WSAGetLastError());
            return -1;
        }
        WSAPOLLFD Ready{Listener, POLLRDNORM, 0};
        return WSAPoll(&Ready, 1, Ms) > 0 ? Clock.nsecsElapsed() / 1e6 : -1;
    }
    // Connections that nobody uses. No shell is open and no request waits.
    int link()
    {
        WSADATA Data;
        CHECK(!WSAStartup(MAKEWORD(2, 2), &Data));
        QTemporaryDir D;
        Server Quiet, Asks, Often, Brief, End, Gate;
        CHECK(D.isValid() && Quiet.Start("shell") && Asks.Start("shell-asks") && Often.Start("shell"));
        CHECK(Brief.Start("shell-brief") && End.Start("shell") && Gate.Start("password", 0, End.port_));
        QJsonArray Items;
        QStringList Ids;
        for (auto To : {&Quiet, &Asks, &Often, &Brief, &Gate, &End})
        {
            auto Item = profiles::NewItem("link", "127.0.0.1", "test");
            Item["auth"] = QJsonArray{QJsonObject{{"kind", "password"}}};
            Item["port"] = To->port_;
            if (To == &Often)
            {
                auto Advanced = Item["advanced"].toObject();
                Advanced["keepAliveSec"] = 5;
                Item["advanced"] = Advanced;
            }
            if (To == &End)
                Item["jumpId"] = Ids.last();
            Ids << Item["id"].toString();
            Items.append(Item);
        }
        CHECK(Write(D.path(), Items));
        Harness H(D.path());
        auto Close = qScopeGuard([&] { H.Shutdown(); });
        for (int I : {0, 1, 2, 3, 5})
            CHECK(H.Run({"open", Ids[I]}).kind_ == Kind::Response);
        const Process Broker(H.Run({"status"}).Fields().value(1).toString().section('-', 0, 0).toUInt());
        CHECK(Broker.value_);
        QThread::msleep(2500);
        const auto Before = Broker.Cpu();
        QThread::msleep(5000);
        const auto Used = Broker.Cpu() - Before;
        const int Alive = Asks.Count("alive");
        printf("5 idle links: %.0f ms CPU in 5 s, %d answers to a server that asks, probes %d %d %d %d\n", Used, Alive,
               Quiet.Count("channel"), Asks.Count("channel"), Often.Count("channel"), End.Count("channel"));
        CHECK(Used <= 100 && Alive >= 20);
        // The answer to a probe must not cause the next one.
        CHECK(!Quiet.Count("channel") && !Asks.Count("channel") && !End.Count("channel") && Often.Count("channel") == 1);
        // A server that hangs up on every link is called again once, then only as often as a probe would.
        CHECK(Brief.Count("authenticated") == 2);
        QElapsedTimer Clock;
        Clock.start();
        CHECK(H.Run({"fs.stat", Ids[0], 0, 5000, {{1, "sftp://" + Ids[0] + "/file0"}}}).kind_ == Kind::Response);
        printf("first request after the pause: %.1f ms\n", Clock.nsecsElapsed() / 1e6);
        CHECK(Clock.elapsed() < 500 && Quiet.Count("authenticated") == 1);
        // The broker waits one second before it calls again.
        for (auto Dead : {&Quiet, &Gate})
        {
            Dead->process_.kill();
            CHECK(Dead->process_.waitForFinished(3000));
            const auto Ms = calls(Dead->port_, 5000);
            printf("called again %.0f ms after the server died\n", Ms);
            CHECK(Ms >= 0 && Ms < 2000);
        }
        return 0;
    }
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication App(argc, argv);
    const auto Mode = App.arguments().last();
    if (Mode == "unit")
        return unit();
    if (Mode == "link")
        return link();
    QTemporaryDir D;
    Server S, Files;
    CHECK(D.isValid() && S.Start("shell") && Files.Start("shell-refused"));
    auto item = [](Server &To) {
        auto Item = profiles::NewItem("loop", "127.0.0.1", "test");
        Item["auth"] = QJsonArray{QJsonObject{{"kind", "password"}}};
        Item["port"] = To.port_;
        return Item;
    };
    auto Item = item(S), Other = item(Files);
    // Through a gate the ancestor session belongs to a relay thread during file requests.
    Server Gate;
    if (Mode == "jump")
    {
        CHECK(Gate.Start("password", 0, S.port_));
        Other = item(Gate);
        Item["jumpId"] = Other["id"];
    }
    CHECK(Write(D.path(), {Item, Other}));
    const auto Id = Item["id"].toString();
    Harness H(D.path());
    auto Close = qScopeGuard([&] { H.Shutdown(); });
    std::shared_ptr<Client> C(&H.client_, [](Client *) {});
    auto connect = [&](QString To) { return H.Run({"open", To}).kind_ == Kind::Response; };
    CHECK(connect(Id));
    const auto Instance = H.Run({"status"}).Fields().value(1).toString();
    const Process Broker(Instance.section('-', 0, 0).toUInt());
    CHECK(Broker.value_);

    if (Mode == "idle")
    {
        Screen A(C, Id);
        CHECK(A.Ready());
        until([] { return false; }, 500);
        const auto Before = Broker.Cpu();
        until([] { return false; }, 10000);
        const auto Used = Broker.Cpu() - Before;
        printf("idle broker: %.0f ms CPU in 10 s\n", Used);
        CHECK(Used <= 50);
        // The fixture closes an idle link and an idle broker after two seconds.
        A.shell_.Send("size\r");
        CHECK(A.Shows("80x24") && S.Count("authenticated") == 1);
        CHECK(H.Run({"status"}).Fields().value(1).toString() == Instance);
        return 0;
    }
    if (Mode == "jump")
    {
        Screen A(C, Id), B(C, Id);
        CHECK(A.Ready() && B.Ready());
        QList<double> Times;
        for (int I = 0; I < 50; ++I)
            Times << A.Echo();
        print("echo through a gate", Times);
        Endpoint Host{C, Id};
        auto Read = std::async(std::launch::async, [&] {
            hc::storage::OperationContext Context;
            Context.maxReadBytes_ = 4 * 1048576;
            auto Reader = MakeReader(Host);
            auto Entry = Reader->Resolve(*Child(*Parse("sftp://" + Id + "/"), "file0"), Context).get();
            auto From = Reader->OpenRead(Entry.Value().id_, Context).get();
            for (int I = 0; I < 16; ++I)
                if (!From.HasValue() || !From.Value()->Read(4 * 1048576, Context).get().HasValue())
                    return false;
            return true;
        });
        Times.clear();
        while (Read.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            Times << B.Echo();
        CHECK(Read.get() && !Times.isEmpty());
        print("echo beside 64 MiB through a gate", Times);
        std::ranges::sort(Times);
        CHECK(Times[Times.size() * 95 / 100] <= 60);
        A.shell_.Send("\rexit 0\r");
        CHECK(until([&] { return A.ended_; }) && A.code_ == 0 && B.Echo() < 1000);
        return 0;
    }
    if (Mode == "load")
    {
        // The screen applies nothing. Only the windows on the way fill up.
        constexpr qint64 Flood = 8 * 1024 * 1024;
        Screen A(C, Id);
        CHECK(A.Ready());
        const auto Before = Broker.Memory();
        A.hold_ = true;
        A.shell_.Send("flood 8388608\r");
        until([] { return false; }, 1500);
        const auto Held = Broker.Memory() - Before;
        const auto Received = A.output_.size();
        printf("held: %lld bytes at the screen, broker %+.1f MiB\n", qint64(Received), Held / 1048576.0);
        CHECK(Received <= 262144 && Held < 6 * 1048576);
        A.hold_ = false;
        QElapsedTimer Clock;
        Clock.start();
        A.shell_.Applied(A.held_);
        const auto Start = A.output_.indexOf("flood 8388608\r\n") + 15;
        CHECK(until([&] { return A.output_.size() >= Start + Flood; }, 30000));
        printf("flood: %.0f MiB/s\n", Flood / 1048576.0 / (Clock.nsecsElapsed() / 1e9));
        CHECK(A.output_.size() == Start + Flood);
        for (qint64 I = 0; I < Flood; ++I)
            CHECK(uchar(A.output_[Start + I]) == I % 251);
        printf("after: broker %+.1f MiB\n", (Broker.Memory() - Before) / 1048576.0);
        CHECK(Broker.Memory() - Before < 6 * 1048576);

        QList<double> Quiet;
        for (int I = 0; I < 100; ++I)
            Quiet << A.Echo();
        print("quiet echo", Quiet);
        {
            // Reading one shell can take the bytes of another off the socket. None may wait for the next packet.
            std::vector<std::unique_ptr<Screen>> Many;
            for (int I = 0; I < 12; ++I)
            {
                Many.push_back(std::make_unique<Screen>(C, Id));
                CHECK(Many.back()->Ready());
            }
            QList<double> Together;
            for (int Round = 0; Round < 300; ++Round)
            {
                Clock.restart();
                for (auto &One : Many)
                    One->shell_.Send("k");
                const auto Want = Many.front()->output_.size() + 1;
                CHECK(until([&] { return std::ranges::all_of(Many, [&](auto &One) { return One->output_.size() >= Want; }); }, 5000));
                Together << Clock.nsecsElapsed() / 1e6;
            }
            print("12 shells at once", Together);
        }
        // The same connection carries both directions of a 64 MiB file.
        Endpoint Host{C, Id};
        const auto Root = *Parse("sftp://" + Id + "/");
        for (bool Upload : {false, true})
        {
            std::atomic_int Moved = 0;
            std::atomic_bool Done = false, Good = false;
            std::jthread Transfer([&] {
                const auto Finish = qScopeGuard([&] { Done = true; });
                hc::storage::OperationContext Context;
                Context.maxReadBytes_ = 4 * 1048576;
                if (Upload)
                {
                    auto Writer = MakeWriter(Host);
                    auto To = Writer->BeginWrite(*Child(Root, "upload"), {}, Context);
                    const std::vector<std::byte> Bytes(4 * 1048576, std::byte('u'));
                    for (; To.HasValue() && Moved < 64; Moved += 4)
                        if (!To.Value()->Append(Bytes, Context).HasValue())
                            return;
                    Good = To.HasValue() && To.Value()->Commit(Context).HasValue();
                    return;
                }
                auto Reader = MakeReader(Host);
                auto Entry = Reader->Resolve(*Child(Root, "file0"), Context).get();
                auto From = Entry.HasValue() ? Reader->OpenRead(Entry.Value().id_, Context).get()
                                             : hc::storage::Result<std::shared_ptr<hc::storage::IReadStream>>(Entry.Failure());
                for (; From.HasValue() && Moved < 64; Moved += 4)
                {
                    auto Chunk = From.Value()->Read(4 * 1048576, Context).get();
                    if (!Chunk.HasValue() || Chunk.Value().bytes_.size() != 4 * 1048576)
                        return;
                }
                Good = Moved == 64;
            });
            Clock.restart();
            QList<double> Busy;
            while (!Done)
                Busy << A.Echo();
            printf("%s: %d MiB, %.0f MiB/s\n", Upload ? "upload" : "download", int(Moved), Moved / (Clock.nsecsElapsed() / 1e9));
            CHECK(Good && !Busy.isEmpty());
            print(Upload ? "echo during upload" : "echo during download", Busy);
            std::ranges::sort(Busy);
            CHECK(Busy[Busy.size() * 95 / 100] <= 60);
        }
        CHECK(S.Count("authenticated") == 1);
        return 0;
    }

    {
        Screen A(C, Id, {100, 30});
        CHECK(A.Ready() && A.output_.contains("ready xterm-256color 100x30") && A.shell_.Shell().isEmpty());
        A.shell_.Send(QByteArray("안녕, 셸"));
        CHECK(A.Shows("안녕, 셸"));
        A.shell_.Resize({132, 43});
        CHECK(until([&] { return S.Count("resized 132x43") == 1; }));
        A.shell_.Send("\rsize\r");
        CHECK(A.Shows("132x43\r\n"));
        // A paste larger than one request keeps its order.
        QByteArray Paste;
        for (int I = 0; Paste.size() < 300000; ++I)
            Paste += QByteArray::number(I) + ' ';
        A.shell_.Send(Paste);
        A.shell_.Send("\r");
        CHECK(A.Shows(Paste));

        // A second program sees only its own shell on the shared connection.
        {
            auto Second = std::make_shared<Client>(D.path());
            Screen B(Second, Id);
            CHECK(B.Ready() && S.Count("authenticated") == 1);
            A.shell_.Send("private-a");
            B.shell_.Send("private-b");
            CHECK(A.Shows("private-a") && B.Shows("private-b") && !A.output_.contains("private-b") && !B.output_.contains("private-a"));
            auto Open = C->Submit({"shell", Id, 0, 10000, {{2, "open"}, {5, 80}, {6, 24}}});
            const auto Key = C->Wait(Open).Fields().value(1).toString();
            CHECK(!Key.isEmpty());
            for (auto Kind : {"read", "send", "resize", "close"})
            {
                auto F = Second->Wait(Second->Submit({"shell", Id, 0, 5000, {{1, Key}, {2, Kind}, {3, QByteArray("x")}, {5, 9}, {6, 9}}}));
                CHECK(F.kind_ == Kind::Error && F.Fields().value(2).toString() == "link.failed");
            }
            CHECK(C->Wait(C->Submit({"shell", Id, 0, 5000, {{1, Key}, {2, "close"}}})).kind_ == Kind::Response);
            CHECK(until([&] { return S.Count("shell-close") == 1; }));
            // The program dies without closing its shell.
            C->Wait(Second->Submit({"shell", Id, 0, 5000, {{2, "open"}, {5, 80}, {6, 24}}}));
            CHECK(until([&] { return S.Count("shell-open") == 4; }));
        }
        CHECK(until([&] { return S.Count("shell-close") == 3; }));
        // The list of files is served while a read waits.
        CHECK(H.Run({"fs.stat", Id, 0, 5000, {{1, "sftp://" + Id + "/file0"}}}).kind_ == Kind::Response);

        std::vector<std::unique_ptr<Screen>> Many;
        for (int I = 0; I < 15; ++I)
        {
            Many.push_back(std::make_unique<Screen>(C, Id));
            CHECK(Many.back()->Ready());
        }
        Screen Over(C, Id);
        CHECK(!Over.Ready() && Over.failed_ == "shell.limit");
        Many.back()->shell_.Send("exit 3\r");
        CHECK(until([&] { return Many.back()->ended_; }) && !Many.back()->lost_ && Many.back()->code_ == 3);
        Screen Again(C, Id);
        CHECK(Again.Ready());
        Many.clear();
        CHECK(until([&] { return S.Count("shell-close") == 18; }));

        CHECK(connect(Other["id"].toString()));
        Screen None(C, Other["id"].toString());
        CHECK(!None.Ready() && None.failed_ == "shell.refused");

        // A lost link ends every shell. The new one starts empty.
        A.shell_.Send("\rdrop\r");
        CHECK(until([&] { return A.ended_ && Again.ended_; }) && A.lost_ && Again.lost_ && !A.code_);
    }
    CHECK(connect(Id));
    Screen Next(C, Id);
    CHECK(Next.Ready());
    until([] { return false; }, 300);
    CHECK(Next.output_ == "ready xterm-256color 80x24\r\n");
    // Closed before the answer arrives.
    const int Closed = S.Count("shell-close"), Opened = S.Count("shell-open");
    {
        Screen Brief(C, Id);
    }
    CHECK(until([&] { return S.Count("shell-open") - Opened == S.Count("shell-close") - Closed; }));
    until([] { return false; }, 500);
    CHECK(S.Count("shell-open") - Opened == S.Count("shell-close") - Closed);
    // The user closes the connection.
    CHECK(H.Run({"close", Id}).kind_ == Kind::Response && until([&] { return Next.ended_; }) && Next.lost_);
    CHECK(until([&] { return S.Count("shell-close") == S.Count("shell-open") - 2; }));
    CHECK(connect(Id));
    Screen Final(C, Id);
    CHECK(Final.Ready());
    // A broker that died takes its shells along.
    CHECK(TerminateProcess(Broker.value_.value_, 1) && until([&] { return Final.ended_; }) && Final.lost_);
    return 0;
}
