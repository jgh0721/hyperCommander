#include "stdafx.h"
#include <winsock2.h>
#include "peer.hpp"

/// 모듈
#include "../peer/peer.hpp"
#include "HyperCommanderBuiltInPlugin/HyperSsh/api.h"
#include "HyperCommanderBuiltInPlugin/HyperSsh/network.hpp"
#include "greeting.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/pair/identity.hpp"
#include "commonLibs/remote/admin/approval.hpp"
#include "commonLibs/remote/storage/computers.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QDir>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QNetworkInterface>
#include <QtNetwork/QNetworkDatagram>
#include <QtNetwork/QUdpSocket>
#include <QLockFile>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QSysInfo>
#include <QUuid>
#include <mutex>

namespace hc::remote::peer
{
namespace
{
bool generate(const HcPeerApi& Api, QByteArray& Public, QByteArray& Secret)
{
    Secret = QByteArray(16384, 0);
    Public = QByteArray(4096, 0);
    if (!Api.generate(Secret.data(), int(Secret.size()), Public.data(), int(Public.size()))) return false;
    Secret.truncate(Secret.indexOf('\0'));
    Public.truncate(Public.indexOf('\0'));
    return !Secret.isEmpty() && !Public.isEmpty();
}

std::optional<pair::Identity> identity(const QString& Config, const HcPeerApi& Api)
{
    QLockFile Lock(QDir(Config).filePath("pc.identity.lock"));
    if (!Lock.tryLock(2000)) return {};
    if (QFile::exists(QDir(Config).filePath("pc.identity"))) {
        auto Own = pair::Identity::Load(Config);
        // One made on another PC never opens here. This PC gets its own instead.
        if (Own || !pair::SetAsideForeign(Config)) return Own;
    }
    pair::Identity Result;
    auto& Self = Result.public_;
    Self.id_ = QUuid::createUuid().toRfc4122();
    Self.name_ = QSysInfo::machineHostName().left(128);
    QByteArray Unused;
    auto Wipe = qScopeGuard([&] { Frame::Wipe(Unused); });
    if (!generate(Api, Self.host_, Result.host_) || !generate(Api, Self.notify_, Result.notify_)
        || !generate(Api, Self.user_, Unused)) return {};
    admin::SigningKey Key;
    if (!Key.Open(QString::fromLatin1(Self.id_.toHex()), true)) return {};
    Self.admin_ = Key.Public();
    if (Self.admin_.size() != 72 || !Result.Save(Config)) {
        Key.Remove();
        return {};
    }
    return Result;
}

struct Attempt
{
    pair::Code code_;
    pair::Peer self_;
    pair::Initiator initiator_;
    // Why the exchange ends if it goes no further than the last step reached.
    QString failure_ = "peer.version";
    static int Exchange(void* User, int Event, int, const char* Session, int Length, const char* Host,
        const char* Input, int Size, char* Output, int Capacity)
    {
        auto& A = *static_cast<Attempt*>(User);
        QByteArray Bytes;
        if (Event == HcClientStart) {
            if (A.self_.host_ == Host) {
                A.failure_ = "peer.self";
                return -1;
            }
            A.failure_ = "peer.expired";
            QByteArray Random(32, 0);
            for (auto& C : Random) C = char(QRandomGenerator::system()->generate());
            Bytes = A.initiator_.Start(std::move(A.code_), A.self_, Random, QByteArray(Session, Length), Host, GetTickCount64());
        } else if (Event == HcClientConfirm) {
            A.failure_ = "peer.code";
            const QByteArray Encoded(Input, Size);
            auto Data = QByteArray::fromBase64(Encoded, QByteArray::AbortOnBase64DecodingErrors);
            if (Data.isEmpty() || Data.toBase64() != Encoded) return -1;
            Bytes = A.initiator_.Confirm(Data, GetTickCount64());
        }
        auto Packet = Bytes.toBase64();
        if (Packet.isEmpty() || Packet.size() > Capacity) return -1;
        memcpy(Output, Packet.constData(), Packet.size());
        return int(Packet.size());
    }
};

// The datagram is only a routing hint. It contains no part of the secret.
// The SSH exchange still authenticates both ends before any key is stored.
QString nearby(const pair::Code& Code)
{
    QHostAddress Target(Code.address_);
    if (!Code.address_ || Target.isLoopback() || Target.isPrivateUse() || Target.isLinkLocal()) return {};
    QUdpSocket Socket;
    if (!Socket.bind(QHostAddress::AnyIPv4, 0)) return {};
    auto Probe = "HC-LAN-1" + QUuid::createUuid().toRfc4122();
    auto Expected = Probe + Target.toString().toLatin1();
    for (const auto& Net : QNetworkInterface::allInterfaces()) {
        if (!Net.flags().testFlag(QNetworkInterface::IsUp) || Net.flags().testFlag(QNetworkInterface::IsLoopBack)) continue;
        for (const auto& E : Net.addressEntries())
            if (!E.broadcast().isNull() && E.prefixLength() > 0) Socket.writeDatagram(Probe, E.broadcast(), Code.port_);
    }
    QDeadlineTimer End(300);
    while (!End.hasExpired() && Socket.waitForReadyRead(int(End.remainingTime()))) {
        auto Answer = Socket.receiveDatagram(128);
        if (Answer.data() != Expected || Answer.senderPort() != Code.port_) continue;
        for (const auto& Net : QNetworkInterface::allInterfaces())
            for (const auto& E : Net.addressEntries())
                if (E.prefixLength() > 0 && Answer.senderAddress().isInSubnet(E.ip(), E.prefixLength()))
                    return Answer.senderAddress().toString();
    }
    return {};
}

bool announce(const HcPeerApi& Api, void* Session, Work& W)
{
    int Index = Api.open(Session, Address);
    if (Index < 0) return false;
    auto Exchange = [&](Frame F) -> std::optional<Frame> {
        auto Packet = Pack(F);
        if (Packet.isEmpty() || Api.send(Session, Index, Packet.constData(), int(Packet.size())) != Packet.size()) return {};
        Decoder D;
        QList<Frame> Inbox;
        while (!W.Cancelled()) {
            char Bytes[16384];
            int N = Api.receive(Session, Index, Bytes, sizeof Bytes, 100);
            if (N < 0 || (N && !D.Feed({Bytes, N}, Inbox))) return {};
            if (!Inbox.isEmpty()) return Inbox.first();
        }
        return {};
    };
    Offer Local{"1", "peer", "broker", {"address.notify"}, {"address.notify"}};
    auto Welcome = Exchange({Kind::Hello, 0, 0, 0, Encode(Local.Fields())});
    if (!Welcome || Welcome->kind_ != Kind::Welcome) return false;
    auto Remote = Offer::Parse(Welcome->Fields());
    if (!Remote || Remote->features_ != QStringList{"address.notify"}) return false;
    Request R{"address.notify", {}, Remote->instance_.section('-', 0, 0).toLongLong(), 5000,
        {{1, QDateTime::currentMSecsSinceEpoch()}, {2, W.request_.args_.value(4)}}};
    auto Reply = Exchange({Kind::Request, 1, 0, 0, Encode(R.Fields())});
    return Reply && Reply->kind_ == Kind::Response && Reply->request_ == 1;
}

// Empty on success. Otherwise it names the step that failed.
QString connect(const HcPeerApi& Api, Work& W, const Computer& Pc, const QByteArray& Secret, Attempt* Pair)
{
    Socket S;
    HcSshCallbacks C{};
    C.context = &W;
    C.cancelled = [](void* V) -> int { return static_cast<Work*>(V)->Cancelled(); };
    C.remaining = [](void* V) -> int { return static_cast<Work*>(V)->Remaining(); };
    std::stop_callback Cancel(W.cancel_.get_token(), [&] { SetEvent(S.event_); });
    C.wake = S.event_;
    std::string Ip;
    bool Found = false;
    if (!dial(S, Pc.host_.toStdString(), Pc.port_, Ip, &C, &Found) || W.Cancelled())
        return Found ? "peer.offline" : "peer.name";
    switch (Greet(S.fd_, C)) {
    case Greeting::Ready: break;
    case Greeting::Refused: return "peer.refused";
    case Greeting::Closed: return "peer.dropped";
    case Greeting::Silent: return "peer.version";
    }
    u_long Blocking = 0;
    if (ioctlsocket(S.fd_, FIONBIO, &Blocking)) return "peer.offline";
    auto Fd = std::exchange(S.fd_, INVALID_SOCKET);
    auto Session = Pair ? Api.connect(Fd, nullptr, nullptr, nullptr, Attempt::Exchange, Pair)
        : Api.connect(Fd, Pc.pin_.constData(), Pc.user_.toHex().constData(), Secret.constData(), nullptr, nullptr);
    if (!Session) return Pair ? Pair->failure_ : Api.connectError() == HcRevoked ? "peer.revoked" : "peer.offline";
    bool Ok = W.request_.op_ != "peer.notify" || announce(Api, Session, W);
    Api.release(Session);
    return Ok && !W.Cancelled() ? QString() : "peer.offline";
}
}

void Register(const QString& Config, Work& W)
{
    auto& R = W.request_;
    if (!R.id_.isEmpty() || W.Cancelled()) return W.Fail("peer.invalid");
    auto Api = Engine();
    if (!Api) return W.Fail("peer.engine");
    auto Keys = identity(Config, *Api);
    if (!Keys) return W.Fail("peer.identity");
    if (R.op_ == "peer.initialize" && R.args_.isEmpty()) return W.Reply({{1, Keys->public_.id_}});
    if (R.op_ == "peer.notify") {
        auto Port = R.args_.value(2).toInteger(), Local = R.args_.value(4).toInteger();
        QHostAddress Host(R.args_.value(1).toString());
        auto Pin = R.args_.value(3).toByteArray();
        if (Host.isNull() || Host.isMulticast() || Port < 1 || Port > 65535 || Local < 1 || Local > 65535 ||
            Pin.isEmpty() || Pin.contains('\0')) return W.Fail("peer.invalid");
        Computer Pc{{}, {}, Host.toString(), quint16(Port), Pin, Keys->public_.id_};
        if (!connect(*Api, W, Pc, Keys->notify_, nullptr).isEmpty()) return W.Fail("peer.offline");
        return W.Reply({});
    }
    if (R.op_ != "peer.pair" || R.args_.size() != 5 || !R.args_.value(1).isByteArray() ||
        !R.args_.value(2).isString() || !R.args_.value(3).isString() || !R.args_.value(4).isBool() ||
        !R.args_.value(5).isBool()) return W.Fail("peer.invalid");
    auto Text = R.args_.take(1).toByteArray();
    auto Code = pair::Code::Parse(QString::fromLatin1(Text));
    Frame::Wipe(Text);
    if (!Code) return W.Fail("peer.code");
    auto Host = R.args_.value(2).toString().trimmed();
    if (Host.isEmpty() && Code->address_) {
        Host = nearby(*Code);
    }
    if (Host.isEmpty() && Code->address_) {
        auto Ip = Code->address_;
        Host = QString("%1.%2.%3.%4").arg(Ip >> 24).arg((Ip >> 16) & 255).arg((Ip >> 8) & 255).arg(Ip & 255);
    }
    auto Name = R.args_.value(3).toString().trimmed();
    if (Host.isEmpty() || Host.size() > 255 || Host.contains(QChar::Null) || Name.size() > 128
        || Name.contains(QChar::Null)) return W.Fail("peer.invalid");
    Computer Pc{{}, Name, Host, Code->port_, {}, Keys->public_.id_};
    Pc.automatic_ = R.args_.value(4).toBool();
    Pc.visible_ = R.args_.value(5).toBool();
    Attempt A{std::move(*Code), Keys->public_};
    QByteArray Secret;
    auto Wipe = qScopeGuard([&] { Frame::Wipe(Secret); });
    if (!generate(*Api, A.self_.user_, Secret)) return W.Fail("peer.identity");
    const auto Failure = connect(*Api, W, Pc, Secret, &A);
    auto Remote = A.initiator_.Verified();
    if (!Remote || W.Cancelled()) return W.Fail(Failure.isEmpty() ? "peer.offline" : Failure);
    Pc.pin_ = Remote->host_;
    Pc.notify_ = Remote->notify_;
    Pc.id_ = QUuid::fromRfc4122(Remote->id_).toString(QUuid::WithoutBraces);
    if (Pc.name_.isEmpty()) Pc.name_ = Remote->name_;
    // A verified handshake alone is not a registration. The second
    // transport must authenticate with the newly minted private key.
    if (!connect(*Api, W, Pc, Secret, nullptr).isEmpty()) return W.Fail("peer.revoked");
    if (!SaveComputer(Config, Pc, Secret)) return W.Fail("peer.storage");
    W.Reply({{1, Pc.id_}});
}
}
