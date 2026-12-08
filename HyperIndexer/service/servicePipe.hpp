#pragma once
#include <QWinEventNotifier>
#include <QtCore/qt_windows.h>
#include <functional>
#include <memory>

namespace hc::index::service
{
    class ServicePipe final
    {
    public:
        ~ServicePipe();
        bool Listen(std::function<void(HANDLE)> Accept);
    private:
        bool arm(bool First);
        void connected();
        HANDLE pending_ = INVALID_HANDLE_VALUE;
        OVERLAPPED connect_{};
        PSECURITY_DESCRIPTOR descriptor_ = nullptr;
        std::unique_ptr<QWinEventNotifier> notifier_;
        std::function<void(HANDLE)> accept_;
    };
}
