#pragma once

/// 모듈
#include "pair.hpp"

namespace hc::remote::pair
{
// Only the broker generates these keys. B supplies its own host key to the
// restricted receiver. No application RPC returns private key material.
struct Identity
{
    Peer public_;
    QByteArray host_, notify_;
    ~Identity();
    bool Save(const QString& Directory) const;
    static std::optional<Identity> Load(const QString& Directory);
};
}
