#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QStringList>
#include <QByteArray>
#include <optional>

namespace hc::remote::peer
{
// Only the pinned public key and user key identifier are returned to apps.
struct Computer
{
    QString id_, name_, host_;
    quint16 port_ = 42022;
    QByteArray pin_, user_;
    bool automatic_ = false, visible_ = true;
    QByteArray notify_;
    bool operator==(const Computer&) const = default;
};

bool SaveComputer(const QString& Config, const Computer& Entry, const QByteArray& Private);
bool UpdateComputerAddress(const QString& Config, const QString& Id, const QByteArray& NotifyKey,
    const QString& Host, quint16 Port);
bool ForgetComputer(const QString& Config, const QString& Id);
// By name.
QList<Computer> Computers(const QString& Config);
}
