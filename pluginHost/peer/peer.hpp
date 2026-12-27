#pragma once

/// 공통 라이브러리
#include "commonLibs/remote/client/client.hpp"
#include "HyperCommanderBuiltInPlugin/HyperSsh/server/peer.h"

namespace hc::remote::peer
{
inline constexpr auto Control = "hc-control-v1", Data = "hc-data-v1", Index = "hc-index-v1",
    Terminal = "hc-terminal-v1", Address = "hc-address-v1";

inline bool permits(const QString& Channel, const QString& Op)
{
    if (Channel == Address) return Op == "address.notify";
    if (Channel == Terminal) return Op == "shell" || Op == "shell.resume" || Op == "shell.build";
    if (Channel == Index) return Op == "index.query" || Op == "index.snippet" || Op == "index.tags";
    if (Channel == Data) return Op == "fs.read" || Op == "fs.write" || Op == "edit.patch" || Op == "view.lines"
        || Op == "view.tile" || Op == "view.pdf";
    return Channel == Control && (Op == "fs.list" || Op == "fs.stat" || Op == "fs.unlock" || Op == "fs.rename" || Op == "fs.attrs"
        || Op == "fs.watch" || Op == "fs.hash" || Op == "fs.copy" || Op == "fs.find" || Op == "job.submit" || Op == "job.follow" || Op == "job.stage"
        || Op == "compare" || Op == "admin.approve" || Op == "update.notice" || Op == "session");
}

inline bool allowed(const QString& Channel, const QStringList& Features)
{
    for (const auto& F : Features) if (permits(Channel, F)) return true;
    return false;
}

inline bool sameNetwork(quint32 Local, quint32 Remote, int Prefix)
{
    if (Prefix < 1 || Prefix > 32) return false;
    return ((Local ^ Remote) >> (32 - Prefix)) == 0;
}

inline bool admit(size_t Total, size_t FromAddress, int Failures, qsizetype RateEntries)
{
    return Total < 32 && FromAddress < 4 && Failures < 8 && RateEntries < 1024;
}

class Gate
{
public:
    bool Check(int Event, int Channel, QString Name = {}) const
    {
        if (!verified_ || generation_ < 1 || Channel < 0 || Channel >= 16) return false;
        if (Event == HcOpen) return true;
        if (Event != HcSubsystem || channels_.contains(Channel)) return false;
        if (address_) return Name == Address && channels_.isEmpty();
        return Name != Address && (Name == Control ? channels_.isEmpty() : negotiated_)
            && allowed(Name, features_);
    }

    bool verified_ = false, address_ = false, negotiated_ = false;
    qint64 generation_ = 0;
    QStringList features_;
    QHash<int, QString> channels_;
};

const HcPeerApi* Engine();
int ListenPeer(const QString& Argument);
}
