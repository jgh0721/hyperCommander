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

// Windows opens these files only for the account and PC that wrote them, so a folder
// copied from another PC brings an identity that can never be used here.
bool Foreign(const QString& Directory);
// Renames such an identity along with the access settings of that PC, so that this PC can
// start anew. Two PCs may share one folder, so only a change made by the user leads here,
// never a mere start. Hold pc.identity.lock.
bool SetAsideForeign(const QString& Directory);
}
