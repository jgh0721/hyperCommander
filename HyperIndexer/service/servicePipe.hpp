#pragma once
#include <QWinEventNotifier>
#include <QtCore/qt_windows.h>
#include <functional>
#include <QString>
#include <memory>

namespace hc::index::service
{
    class ServicePipe final
    {
    public:
        explicit ServicePipe(const QString& Name = QStringLiteral("HyperCommander.Index"))
            : name_((QStringLiteral("\\\\.\\pipe\\") + Name).toStdWString()) {}
        ~ServicePipe();
        bool Listen(std::function<void(HANDLE)> Accept);
    private:
        bool arm(bool First);
        void connected();
        const std::wstring name_;
        HANDLE pending_ = INVALID_HANDLE_VALUE;
        OVERLAPPED connect_{};
        PSECURITY_DESCRIPTOR descriptor_ = nullptr;
        std::unique_ptr<QWinEventNotifier> notifier_;
        std::function<void(HANDLE)> accept_;
    };
}
