#pragma once

/// 고유 라이브러리
#include "panelLocation.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QObject>
#include <functional>

namespace hc::remote
{
    class Client;
}
namespace hc::remote::panel
{
    // 보고 있는 다른 PC 폴더 하나의 변화를 그 PC가 알리게 한다. 정해진 간격으로 목록을 다시 읽지 않아도 된다.
    class PeerWatch final : public QObject
    {
      public:
        // Armed: 알림을 받을 수 있는지. Changed: 목록을 다시 읽어야 한다.
        PeerWatch(QObject *Parent, std::function<void(bool)> Armed, std::function<void()> Changed);
        ~PeerWatch() override;
        // 드라이브 목록과 압축 파일 안은 알림이 없으므로 구독하지 않는다.
        void Follow(const std::optional<Location> &At);

      private:
        void stop();
        std::function<void(bool)> armed_;
        std::function<void()> changed_;
        std::weak_ptr<Client> client_;
        QObject *subscription_ = nullptr;
        QString uri_;
        quint64 request_ = 0;
        bool refused_ = false;
    };
} // namespace hc::remote::panel
