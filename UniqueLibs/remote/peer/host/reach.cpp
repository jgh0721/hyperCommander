#include "stdafx.h"
#include "reach.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/ipc/pipe.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QDir>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QUrl>
#include <QXmlStreamReader>
#include <QtEndian>
#include <iphlpapi.h>
#include <shellapi.h>

namespace hc::remote::peer
{
Network DefaultNetwork()
{
    Network Result;
    ULONG Size = 0;
    if (GetIpForwardTable(nullptr, &Size, FALSE) != ERROR_INSUFFICIENT_BUFFER || Size > 4 * 1024 * 1024) return {};
    QByteArray Bytes(Size, 0);
    auto Table = reinterpret_cast<MIB_IPFORWARDTABLE*>(Bytes.data());
    if (GetIpForwardTable(Table, &Size, FALSE)) return {};
    DWORD Best = MAXDWORD;
    for (DWORD I = 0; I < Table->dwNumEntries; ++I) {
        const auto& Row = Table->table[I];
        if (Row.dwForwardDest || Row.dwForwardMask || !Row.dwForwardNextHop || Row.dwForwardMetric1 >= Best) continue;
        QHostAddress Router(qFromBigEndian<quint32>(&Row.dwForwardNextHop));
        auto Adapter = QNetworkInterface::interfaceFromIndex(int(Row.dwForwardIfIndex));
        for (const auto& Entry : Adapter.addressEntries()) {
            if (Entry.ip().protocol() != QAbstractSocket::IPv4Protocol || Entry.prefixLength() <= 0 ||
                !Router.isInSubnet(Entry.ip(), Entry.prefixLength())) continue;
            Result = {Entry.ip(), Router};
            Best = Row.dwForwardMetric1;
            break;
        }
    }
    if (Result.local_.isNull()) {
        for (const auto& Ip : QNetworkInterface::allAddresses()) {
            if (Ip.isLoopback() || Ip.isLinkLocal()) continue;
            Result.local_ = Ip;
            if (Ip.protocol() == QAbstractSocket::IPv4Protocol) break;
        }
    }
    return Result;
}

QString Guidance(const QString& Address)
{
    if (Address.isEmpty()) return QObject::tr("외부 주소나 DDNS 이름을 직접 입력하세요.");
    QHostAddress Ip(Address);
    if (Ip.protocol() != QAbstractSocket::IPv4Protocol)
        return QObject::tr("IPv6 주소나 DDNS 이름은 ‘PC 추가’ 창에서 직접 입력하세요.");
    auto V = Ip.toIPv4Address();
    if ((V >> 22) == (0x64400000u >> 22) || Ip.isPrivateUse() || Ip.isLoopback() || Ip.isLinkLocal())
        return QObject::tr("사설 주소 또는 통신사 공유 주소(CGNAT)입니다. 통신사에 공인 주소를 신청하거나 VPN을 사용하세요.");
    return {};
}

namespace
{
// Unicast only. Never follow an SSDP document, redirect or control URL to
// another address, resolve a hostname, or issue a port mapping request.
QByteArray fetch(const QHostAddress& Router, const QUrl& Url, const QByteArray& Service, std::stop_token Stop)
{
    if (Url.scheme() != "http" || Url.host() != Router.toString() || !Url.userInfo().isEmpty()
        || Url.port(80) <= 0 || Url.hasFragment() || Stop.stop_requested()) return {};
    QTcpSocket Socket;
    Socket.connectToHost(Router, quint16(Url.port(80)));
    if (!Socket.waitForConnected(650)) return {};
    auto Target = Url.toEncoded(QUrl::RemoveScheme | QUrl::RemoveAuthority);
    if (Target.isEmpty()) Target = "/";
    QByteArray Request = (Service.isEmpty() ? "GET " : "POST ") + Target + " HTTP/1.0\r\nHost: " +
        Url.authority().toLatin1() + "\r\nConnection: close\r\n";
    if (!Service.isEmpty()) {
        const auto Body = QByteArray("<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body>"
            "<u:GetExternalIPAddress xmlns:u=\"") + Service + "\"/></s:Body></s:Envelope>";
        Request += "Content-Type: text/xml\r\nSOAPAction: \"" + Service + "#GetExternalIPAddress\"\r\nContent-Length: "
            + QByteArray::number(Body.size()) + "\r\n\r\n" + Body;
    } else Request += "\r\n";
    if (Socket.write(Request) != Request.size()) return {};
    QDeadlineTimer Until(1200);
    QByteArray Data;
    while (!Stop.stop_requested() && !Until.hasExpired() && Data.size() <= 131072) {
        if (!Socket.bytesAvailable() && !Socket.waitForReadyRead(100) && Socket.state() == QAbstractSocket::UnconnectedState) break;
        Data += Socket.read(131073 - Data.size());
    }
    auto Start = Data.indexOf("\r\n\r\n");
    if (Data.size() > 131072 || Start < 0 || Data.mid(9, 3) != "200" || Data.contains("<!DOCTYPE")) return {};
    return Data.mid(Start + 4);
}
}

QHostAddress External(const QHostAddress& Gateway, std::stop_token Stop, quint16 NatPort, quint16 DiscoveryPort)
{
    if (Gateway.protocol() != QAbstractSocket::IPv4Protocol || !Gateway.toIPv4Address() || Stop.stop_requested()) return {};
    auto Query = [&](quint16 Port, const QByteArray& Message) {
        QUdpSocket Socket;
        if (!Socket.bind(Gateway.isLoopback() ? QHostAddress::LocalHost : QHostAddress::AnyIPv4, 0)) return QByteArray{};
        if (Socket.writeDatagram(Message, Gateway, Port) != Message.size()) return QByteArray{};
        QDeadlineTimer Until(650);
        while (!Stop.stop_requested() && !Until.hasExpired()) {
            if (!Socket.waitForReadyRead(80)) continue;
            auto Reply = Socket.receiveDatagram(8192);
            if (Reply.senderAddress() == Gateway && Reply.senderPort() == Port) return Reply.data();
        }
        return QByteArray{};
    };
    auto Answer = Query(NatPort, QByteArray(2, 0));
    if (Answer.size() == 12 && Answer.startsWith(QByteArray::fromHex("00800000")))
        return QHostAddress(qFromBigEndian<quint32>(Answer.constData() + 8));
    Answer = Query(DiscoveryPort, "M-SEARCH * HTTP/1.1\r\nHOST: " + Gateway.toString().toLatin1() +
        ":1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n");
    QUrl Location;
    for (auto Line : Answer.split('\n'))
        if (Line.toLower().startsWith("location:")) Location = QUrl::fromEncoded(Line.mid(9).trimmed());
    QXmlStreamReader Xml(fetch(Gateway, Location, {}, Stop));
    QByteArray Service;
    QUrl Control;
    while (!Xml.atEnd()) {
        Xml.readNext();
        if (Xml.isStartElement() && Xml.name() == u"service") { Service.clear(); Control.clear(); }
        else if (Xml.isStartElement() && Xml.name() == u"serviceType") Service = Xml.readElementText().toLatin1();
        else if (Xml.isStartElement() && Xml.name() == u"controlURL") Control = Location.resolved(QUrl(Xml.readElementText()));
        else if (Xml.isEndElement() && Xml.name() == u"service" && !Control.isEmpty()
            && (Service == "urn:schemas-upnp-org:service:WANIPConnection:1" ||
                Service == "urn:schemas-upnp-org:service:WANIPConnection:2" ||
                Service == "urn:schemas-upnp-org:service:WANPPPConnection:1")) {
            QXmlStreamReader Response(fetch(Gateway, Control, Service, Stop));
            while (!Response.atEnd()) {
                Response.readNext();
                if (Response.isStartElement() && Response.name() == u"NewExternalIPAddress")
                    return QHostAddress(Response.readElementText().trimmed());
            }
            break;
        }
    }
    return {};
}

bool Elevate(const QString& Arguments)
{
    auto Exe = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + "/HyperCommanderAdmin.exe").toStdWString();
    auto Params = Arguments.toStdWString();
    SHELLEXECUTEINFOW Info{sizeof Info};
    Info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    Info.lpVerb = L"runas";
    Info.lpFile = Exe.c_str();
    Info.lpParameters = Params.c_str();
    Info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&Info)) return false;
    Handle Process(Info.hProcess);
    DWORD Code = 1;
    return Process && WaitForSingleObject(Process.value_, 60000) == WAIT_OBJECT_0
        && GetExitCodeProcess(Process.value_, &Code) && !Code;
}

bool Firewall(quint16 Port, bool Internet)
{
    return Elevate(QString("--admin-firewall %1 %2").arg(Port).arg(Internet ? 1 : 0));
}
}
