#include "stdafx.h"
#include "test.hpp"
#include "pluginHost/remote/broker.hpp"
#include "client/client.hpp"
#include "ipc/pipe.hpp"
#include "ipc/identity.hpp"
#include <QTemporaryDir>
#include <QProcess>
#include <QThread>
#include <QElapsedTimer>
using namespace hc::remote;
int main(int argc, char **argv)
{
    QCoreApplication App(argc, argv);
    QTemporaryDir Temp;
    CHECK(Temp.isValid());
    if (App.arguments().last() == "unit")
    {
        IdleTimer Session, Broker;
        CHECK(!Session.Expired(0, false, 600000) && !Session.Expired(599999, false, 600000) &&
              Session.Expired(600000, false, 600000));
        CHECK(!Broker.Expired(0, false, 30000) && !Broker.Expired(29999, true, 30000) &&
              !Broker.Expired(30000, false, 30000) && Broker.Expired(60000, false, 30000));
        return 0;
    }
    if (argc == 3)
    {
        Client C(App.arguments()[2]);
        auto F = C.Wait(C.Submit({"status"}));
        CHECK(F.kind_ == Kind::Response);
        printf("%s", F.Fields().value(1).toString().toLatin1().constData());
        return 0;
    }
    auto S = Scope::Current(Temp.path());
    CHECK(S);
    {
        QTemporaryDir StartDir;
        CHECK(StartDir.isValid());
        std::vector<std::future<QString>> Racers;
        std::atomic<int> Ready{};
        for (int I = 0; I < 16; ++I)
            Racers.emplace_back(std::async(std::launch::async, [&] {
                Client Other(StartDir.path());
                ++Ready;
                while (Ready < 16)
                    QThread::msleep(1);
                return Other.Wait(Other.Submit({"status"})).Fields().value(1).toString();
            }));
        auto Common = Racers.front().get();
        CHECK(!Common.isEmpty());
        for (int I = 1; I < 16; ++I)
            CHECK(Racers[I].get() == Common);
        Client End(StartDir.path());
        CHECK(End.Wait(End.Submit({"shutdown"})).kind_ == Kind::Response);
    }
    QProcess First;
    First.start(App.applicationFilePath(), {"start", Temp.path()});
    CHECK(First.waitForFinished(20000) && First.exitCode() == 0);
    auto Id = QString::fromLatin1(First.readAllStandardOutput());
    CHECK(!Id.isEmpty());
    std::vector<std::future<QString>> Many;
    for (int I = 0; I < 16; ++I)
        Many.emplace_back(std::async(std::launch::async, [&] {
            Client Other(Temp.path());
            auto F = Other.Wait(Other.Submit({"status"}));
            return F.Fields().value(1).toString();
        }));
    for (auto &R : Many)
        CHECK(R.get() == Id);
    Client C(Temp.path());
    auto T = C.Submit({"status"});
    auto Reply = C.Wait(T);
    CHECK(Reply.kind_ == Kind::Response && Reply.Fields().value(1).toString() == Id);
    auto Long = C.Submit({"wait"});
    auto Short = C.Submit({"wait", {}, 0, 60});
    auto Timed = C.Wait(Short);
    QThread::msleep(100);
    bool Isolated = Timed.kind_ == Kind::Error && C.Generation() == 1 && !Long.result_.isFinished();
    C.Cancel(Long.id_);
    C.Wait(Long);
    QList<qint64> Times;
    for (int I = 0; I < 31; ++I)
    {
        QElapsedTimer Clock;
        Clock.start();
        CHECK(C.Wait(C.Submit({"status"})).kind_ == Kind::Response);
        Times << Clock.nsecsElapsed();
    }
    std::sort(Times.begin(), Times.end());
    qInfo() << "median ns" << Times[15] << "isolated" << Isolated;
    CHECK(Isolated && Times[15] <= 1000000);
    auto Before = C.Wait(C.Submit({"status"})).Fields().value(2).toInteger(-1);
    QThread::msleep(5000);
    auto After = C.Wait(C.Submit({"status"})).Fields().value(2).toInteger(-1);
    qInfo() << "broker waits in 5 s (including request)" << After - Before;
    CHECK(Before >= 0 && After > Before && After - Before <= 10);
    auto Wait = C.Submit({"wait"});
    C.Cancel(Wait.id_);
    C.Cancel(Wait.id_);
    auto Cancelled = C.Wait(Wait);
    CHECK(Cancelled.kind_ == Kind::Error && Cancelled.Fields().value(2).toString() == "cancel" && !C.Pending());
    for (int I = 0; I < 3; ++I)
    {
        auto Pending = C.Submit({"wait"});
        auto Pid = Id.section('-', 0, 0).toUInt();
        CHECK(Pid);
        Handle Process(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Pid));
        CHECK(Process);
        CHECK(hc::ipc::Image(Process.value_)
                  .compare(App.applicationDirPath() + "/hc_remote_test_host.exe", Qt::CaseInsensitive) == 0);
        CHECK(TerminateProcess(Process.value_, 77) && WaitForSingleObject(Process.value_, 5000) == WAIT_OBJECT_0);
        for (int J = 0; J < 500 && C.Generation() == I + 1; ++J)
            QThread::msleep(10);
        CHECK(C.Generation() == I + 2 && !C.Pending() && C.Wait(Pending).kind_ == Kind::Error);
        auto F = C.Wait(C.Submit({"status"}));
        CHECK(F.kind_ == Kind::Response);
        Id = F.Fields().value(1).toString();
    }
    // The end of the program. A tab may still hold the client, but nothing may keep waiting.
    {
        Client Last(Temp.path());
        CHECK(Last.Wait(Last.Submit({"status"})).kind_ == Kind::Response);
        auto Open = Last.Submit({"wait"});
        QElapsedTimer Ended;
        Ended.start();
        Last.Stop();
        CHECK(Last.Wait(Open).kind_ == Kind::Error && Last.Wait(Last.Submit({"status"})).kind_ == Kind::Error);
        CHECK(Ended.elapsed() < 2000 && !Last.Pending());
    }
    Handle Gate(CreateEventW(nullptr, TRUE, TRUE, S->Gate().toStdWString().c_str()));
    CHECK(Gate && !S->Ready());
    QTemporaryDir Denied;
    auto Scoped = Scope::Current(Denied.path());
    CHECK(Scoped);
    Handle Deny(CreateEventW(nullptr, TRUE, TRUE, Scoped->Gate().toStdWString().c_str()));
    CHECK(!StopBrokerForUpdate(Denied.path()));
    Client Blocked(Denied.path());
    for (int I = 0; I < 3; ++I)
        CHECK(Blocked.Wait(Blocked.Submit({"status"})).kind_ == Kind::Error);
    Deny = Handle();
    CHECK(StopBrokerForUpdate(Denied.path()));
    CHECK(Blocked.Wait(Blocked.Submit({"status"})).kind_ == Kind::Error);
    Blocked.Retry();
    CHECK(Blocked.Wait(Blocked.Submit({"status"})).kind_ == Kind::Response);
    CHECK(StopBrokerForUpdate(Denied.path()));
    CHECK(StopBrokerForUpdate(Denied.path()));
    QThread::msleep(250);
    CHECK(Blocked.Wait(Blocked.Submit({"status"})).kind_ == Kind::Response);
    CHECK(Blocked.Wait(Blocked.Submit({"shutdown"})).kind_ == Kind::Response);
    return 0;
}
