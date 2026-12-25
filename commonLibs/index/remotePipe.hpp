#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QHash>
#include <QString>
#include <qt_windows.h>
#include <functional>
#include <memory>
#include <mutex>

namespace hc::index
{
inline bool RemotePipe(const QString& Name)
{
    return Name.startsWith("HyperCommander.Remote.", Qt::CaseInsensitive);
}

// Only a lease acquired on the authenticated broker channel may authorize
// an index endpoint. A saved pipe name alone never grants access.
struct PipeLease
{
    std::weak_ptr<void> owner_;
    std::function<bool(HANDLE)> verify_;
    static void Remember(const QString& Name, PipeLease Lease)
    {
        std::lock_guard Lock(mutex_);
        leases_.removeIf([](auto I) { return I.value().owner_.expired(); });
        leases_.insert(Name, std::move(Lease));
    }
    static bool Check(const QString& Name, HANDLE File)
    {
        PipeLease Lease;
        {
            std::lock_guard Lock(mutex_);
            Lease = leases_.value(Name);
        }
        auto Owner = Lease.owner_.lock();
        return Owner && Lease.verify_ && Lease.verify_(File);
    }
private:
    inline static std::mutex mutex_;
    inline static QHash<QString, PipeLease> leases_;
};
}
