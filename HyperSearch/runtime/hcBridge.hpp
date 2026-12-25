#pragma once

/// 고유 라이브러리
#include "UniqueLibs/settings/openRequest.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <functional>
#include <QThreadPool>

namespace hc::search
{
    class HcBridge final : public QObject
    {
        Q_OBJECT
    public:
        enum class Result { Accepted, AlreadyAccepted, Rejected, Timeout, Unavailable };
        Q_ENUM(Result)
        enum class Page { FileIndex, Theme, AddPc };

        explicit HcBridge(QString Config, QObject* Parent = nullptr);
        void OpenLocation(const QString& File);
        void SendToPanel(const QString& Path, bool Directory, bool NewTab = true, std::function<void()> Opened = {});
        void OpenCommander();
        void OpenSettings(Page Target);

        // 전송 중에는 UI 스레드를 기다리게 하지 않는다. 시험은 시작과 창 순서만 대체할 수 있다.
        struct Target {
            QString root_, config_;
            std::function<DWORD(const QString&)> first_;
            std::function<bool(const QString&, const QStringList&, const QString&)> start_;
        };
        explicit HcBridge(Target To, QObject* Parent = nullptr);
        struct Candidate {
            DWORD pid_;
            bool main_, visible_;
        };
        static DWORD Choose(const QList<Candidate>& Windows);
        static DWORD FirstWindow(const QString& Scope);
        static Result Deliver(const Target& To, const settings::OpenRequest& Request, int TimeoutMs = 10000);

    signals:
        void completed(hc::search::HcBridge::Result Status);

    private:
        void submit(const settings::OpenRequest& Request, std::function<void()> Opened = {});
        Target target_;
        QThreadPool sender_;
    };
}
