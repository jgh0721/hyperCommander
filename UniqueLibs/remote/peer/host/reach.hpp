#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QHostAddress>
#include <stop_token>

namespace hc::remote::peer
{
struct Network
{
    QHostAddress local_, gateway_;
};
Network DefaultNetwork();
QString Guidance(const QString& Address);
QHostAddress External(const QHostAddress& Gateway, std::stop_token Stop, quint16 NatPort = 5351, quint16 DiscoveryPort = 1900);
bool Firewall(quint16 Port, bool Internet);
bool Elevate(const QString& Arguments);
}
