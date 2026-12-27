#pragma once

/// 고유 라이브러리
#include "UniqueLibs/settings/openSender.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <functional>
#include <QThreadPool>

namespace hc::search
{
    class HcBridge final : public QObject, public settings::OpenSender
    {
        Q_OBJECT
    public:
        enum class Page { FileIndex, Theme, AddPc };

        explicit HcBridge(QString Config, QObject* Parent = nullptr);
        void OpenLocation(const QString& File);
        void SendToPanel(const QString& Path, bool Directory, bool NewTab = true, std::function<void()> Opened = {});
        void OpenCommander();
        void OpenSettings(Page Target);

        // 전송 중에는 UI 스레드를 기다리게 하지 않는다. 시험은 시작과 창 순서만 대체할 수 있다.
        explicit HcBridge(Target To, QObject* Parent = nullptr);

    signals:
        void completed(hc::search::HcBridge::Result Status);

    private:
        void submit(const settings::OpenRequest& Request, std::function<void()> Opened = {});
        Target target_;
        QThreadPool sender_;
    };
}
