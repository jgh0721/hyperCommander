#pragma once

/// 모듈
#include "indexSession.hpp"

namespace hc::storage { class IContentSource; }
namespace hc::remote { class Client; }

namespace hc::search
{
    struct PeerComputer {
        QString id_, name_;
        bool operator==(const PeerComputer&) const = default;
    };

    // 다른 PC에서 찾지 못한 까닭. 색인 통로는 실패했다는 것만 알려 주므로 파일 통로로 한 번 더 물어 가린다.
    enum class PeerFault { None, Offline, Updating, Version, Refused, Revoked, KeyChanged, Unknown, Denied, IndexOff,
        Service, ContentOff, Query };

    // 다시 물어도 그대로인 실패. 사용자가 무언가 바꾸기 전에는 저절로 다시 연결하지 않는다.
    inline bool Settled(PeerFault Fault)
    {
        return Fault == PeerFault::Version || Fault == PeerFault::Refused || Fault == PeerFault::Revoked
            || Fault == PeerFault::KeyChanged || Fault == PeerFault::Unknown;
    }

    // computers_와 open_만 화면 스레드에서 부른다. 둘 다 연결하지 않는다. 나머지는 작업 스레드에서 부른다.
    struct PeerAccess {
        std::function<QList<PeerComputer>()> computers_;
        std::function<OpenIndex(const QString& Pc)> open_;
        std::function<PeerFault(const QString& Pc, std::stop_token Stop)> explain_;
        std::function<std::shared_ptr<storage::IContentSource>(const QString& Uri, std::stop_token Stop)> document_;
        // HC가 이미 연결해 둔 PC의 id. 없으면 이 창에서 연결한 PC만 안다.
        std::function<QStringList()> connected_;
        int checkMs_ = 5000;

        QList<PeerComputer> Computers() const { return computers_ ? computers_() : QList<PeerComputer>{}; }
    };
    PeerAccess MakePeerAccess(QString Config, QJsonObject Tags = {}, std::shared_ptr<remote::Client> Control = {});
    // HyperViewer가 보일 수 있는 형식이면 문서 창에서 연다. 파일은 문서 창이 필요한 만큼만 받는다.
    bool OpenPeerDocument(const QString& Config, const QString& Uri);
}
