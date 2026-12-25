#pragma once

/// 공통 라이브러리
#include "commonLibs/remote/admin/approval.hpp"
#include "UniqueLibs/remote/peer/host/reach.hpp"
#include <QUdpSocket>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QNetworkDatagram>

namespace hc::remote::test
{
inline int gatewayChecks()
{
    for (auto Address : {"", "10.0.0.1", "100.64.0.1", "100.127.255.255", "pc.example", "2001:db8::1"})
        CHECK(!peer::Guidance(Address).isEmpty());
    CHECK(peer::Guidance("203.0.113.24").isEmpty());
    QUdpSocket Router;
    CHECK(Router.bind(QHostAddress::LocalHost, 0));
    auto Port = Router.localPort();
    auto Query = std::async(std::launch::async, [Port] { return peer::External(QHostAddress::LocalHost, {}, Port, Port); });
    CHECK(Router.waitForReadyRead(2000));
    auto Packet = Router.receiveDatagram();
    CHECK(Packet.data() == QByteArray(2, 0));
    CHECK(Router.writeDatagram(Packet.makeReply(QByteArray::fromHex("0080000000000001cb007118"))) == 12);
    CHECK(Query.get() == QHostAddress("203.0.113.24") && !Router.hasPendingDatagrams());
    return 0;
}

// A forwarded address from the code is distinct from the local endpoint.
// Neither side may bind to anything outside localhost, even on failure.
class Forwarder final : public QThread
{
public:
    explicit Forwarder(quint16 Port) : port_(Port) { start(); }
    ~Forwarder() override { quit(); wait(); }
    quint16 Port() { return ready_.tryAcquire(1, 5000) ? outside_ : 0; }
private:
    void run() override
    {
        QTcpServer Router;
        if (!Router.listen(QHostAddress::LocalHost, 0)) return;
        outside_ = Router.serverPort();
        connect(&Router, &QTcpServer::newConnection, &Router, [&] {
            auto* From = Router.nextPendingConnection();
            if (!From) return;
            auto* To = new QTcpSocket(From);
            auto Relay = [](QTcpSocket* Input, QTcpSocket* Output) {
                connect(Input, &QTcpSocket::readyRead, Output, [=] { Output->write(Input->readAll()); });
                connect(Input, &QTcpSocket::disconnected, Output, &QTcpSocket::disconnectFromHost);
            };
            Relay(From, To);
            Relay(To, From);
            To->connectToHost(QHostAddress::LocalHost, port_);
        });
        ready_.release();
        exec();
    }
    quint16 port_, outside_ = 0;
    QSemaphore ready_;
};

// Use different profiles and the real restricted receiver and client broker.
inline int registrationChecks(const QByteArray& Host, const QByteArray& Pin)
{
    QTemporaryDir A, B;
    CHECK(A.isValid() && B.isValid());
    Client Control(A.path());
    auto Call = [&](Request R) { return Control.Wait(Control.Submit(std::move(R))); };
    auto Shutdown = qScopeGuard([&] { Control.Submit({"shutdown"}).result_.waitForFinished(); });
    auto Initialize = Call({"peer.initialize"});
    CHECK(Initialize.kind_ == Kind::Response);
    auto Local = Initialize.Fields().value(1).toByteArray();
    CHECK(Local.size() == 16 && Call({"peer.initialize"}).Fields().value(1) == Local);
    admin::SigningKey Key;
    CHECK(Key.Open(QString::fromLatin1(Local.toHex()), false));
    auto Cleanup = qScopeGuard([&] { Key.Remove(); });
    auto Id = QUuid::createUuid();
    pair::Peer Self{Id.toRfc4122(), "Receiver", Pin, "user", "notify", "admin"};
    pair::Registry Registry(B.filePath("allow"));
    pair::Receiver Pairing;
    peer::Options Options;
    Options.enabled_ = true;
    Options.bind_ = "127.0.0.1";
    Options.port_ = 0;
    Options.hostPrivate_ = Host;
    Options.registry_ = &Registry;
    Options.pairing_ = &Pairing;
    Options.features_ << "fs.write";
    QSettings Config(A.filePath("peer.ini"), QSettings::IniFormat);
    Config.setValue("enabled", true);
    Config.setValue("internet", true);
    Config.setValue("port", 52023);
    Config.sync();
    std::atomic_int ReturnPort = -1;
    Options.returnPort_ = [&](const peer::Principal& Who, const QString& From, quint16 Value) {
        if (!Who.address_ && Who.peer_ == Local && From == "127.0.0.1") ReturnPort = Value;
    };
    std::atomic_int Notices = 0;
    Options.address_ = [&](const peer::Principal& Who, const QString& From, quint16 Candidate, qint64 Sequence) {
        if (!Who.address_ || Who.peer_ != Local || From != "127.0.0.1" || Candidate != 52022 || !Sequence) return false;
        ++Notices;
        return true;
    };
    QSemaphore Ready;
    quint16 Port = 0;
    Options.ready_ = [&](quint16 Value, quint32) { Port = Value; Ready.release(); };
    auto Server = std::make_unique<peer::Receiver>(Options);
    CHECK(Ready.tryAcquire(1, 8000));
    Forwarder Router(Port);
    auto Forwarded = Router.Port();
    CHECK(Forwarded && Forwarded != Port);
    auto Code = pair::Code::Generate(0xcb007118, Forwarded);
    auto Text = Code.Display();
    Pairing.Open(std::move(Code), Self, {1, {"*"}, true, false}, GetTickCount64());
    Request Register{"peer.pair", {}, 0, 30000, {{1, Text.View().toByteArray()}, {2, "127.0.0.1"}, {3, "Test"}, {4, true}, {5, true}}};
    auto Result = Call(Register);
    if (Result.kind_ == Kind::Error) qWarning() << Result.Fields().value(2);
    CHECK(Result.kind_ == Kind::Response && Result.Fields().value(1) == Id.toString(QUuid::WithoutBraces));
    auto All = peer::Computers(A.path());
    CHECK(All.size() == 1 && All[0].port_ == Forwarded && All[0].user_ == Local && Registry.Active(Local));
    CHECK(Registry.Active(Local)->peer_.admin_ == Key.Public());
    CHECK(!peer::UpdateComputerAddress(A.path(), All[0].id_, "bad", "127.0.0.1", Port));
    CHECK(peer::UpdateComputerAddress(A.path(), All[0].id_, All[0].notify_, "127.0.0.1", Port));
    CHECK(Call({"peer.notify", {}, 0, 10000, {{1, "127.0.0.1"}, {2, Port}, {3, Pin}, {4, 52022}}}).kind_ == Kind::Response);
    CHECK(Notices == 1);
    CHECK(Call(Register).kind_ == Kind::Error);
    auto Status = [&] { return Call({"peer.status", All[0].id_}); };
    CHECK(Status().Fields().value(2).toArray().contains("fs.write"));
    CHECK(ReturnPort == 52023);
    Config.setValue("internet", false);
    Config.sync();
    CHECK(Registry.Configure(*Registry.Active(Local), {2, {"*"}, false, false}, "test-settings"));
    auto Saved = pair::Registry(B.filePath("allow")).Active(Local);
    CHECK(Saved && Saved->settings_ == "test-settings");
    auto Wait = [&](int Generation) {
        QDeadlineTimer Deadline(5000);
        do {
            auto R = Status();
            if (R.Fields().value(1).toInteger() == Generation && !R.Fields().value(2).toArray().contains("fs.write")) return true;
            Sleep(50);
        } while (!Deadline.hasExpired());
        return false;
    };
    CHECK(Wait(2));
    CHECK(ReturnPort == 0);
    Server.reset();
    Options.port_ = Port;
    Server = std::make_unique<peer::Receiver>(Options);
    CHECK(Ready.tryAcquire(1, 8000) && Wait(2));
    auto Old = Status().Fields().value(4).toString();
    Server->Drain(QUuid::createUuid().toRfc4122());
    Sleep(750);
    Server.reset();
    auto Pending = Control.Submit({"peer.status", All[0].id_, 0, 1000});
    Sleep(1250);
    CHECK(!Pending.result_.isFinished());
    Server = std::make_unique<peer::Receiver>(Options);
    CHECK(Ready.tryAcquire(1, 8000));
    auto After = Control.Wait(Pending);
    CHECK(After.kind_ == Kind::Response && After.Fields().value(4).toString() != Old);
    QStringList Events;
    while (auto Event = Pending.Take()) Events << Event->Fields().value(1).toString();
    CHECK(Events.count("peer.updating") == 1 && Events.count("peer.reconnected") == 1);
    CHECK(Registry.Revoke(Local));
    CHECK(Call({"close", All[0].id_}).kind_ == Kind::Response && Status().kind_ == Kind::Error);
    return 0;
}
}
