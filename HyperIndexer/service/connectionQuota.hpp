#pragma once
#include <QByteArray>
#include <QHash>
#include <QScopeGuard>
#include <mutex>
#include <QtCore/qt_windows.h>

namespace hc::index::service
{
    // Admission runs before the first read, including for peers that never send a frame.
    // Charge the process that opened the pipe. Per-request authorization still uses the pipe token.
    class ConnectionQuota
    {
    public:
        QByteArray Acquire(HANDLE Pipe, int Limit)
        {
            ULONG Pid = 0;
            if (!GetNamedPipeClientProcessId(Pipe, &Pid)) return {};
            const auto Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Pid);
            if (!Process) return {};
            const auto CloseProcess = qScopeGuard([&] { CloseHandle(Process); });
            HANDLE Token = nullptr;
            if (!OpenProcessToken(Process, TOKEN_QUERY, &Token)) return {};
            const auto CloseToken = qScopeGuard([&] { CloseHandle(Token); });
            alignas(TOKEN_USER) BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
            DWORD Size = 0;
            if (!GetTokenInformation(Token, TokenUser, Buffer, sizeof(Buffer), &Size)) return {};
            const auto Sid = reinterpret_cast<TOKEN_USER*>(Buffer)->User.Sid;
            if (!IsValidSid(Sid)) return {};
            QByteArray Key(static_cast<const char*>(Sid), GetLengthSid(Sid));
            std::lock_guard Lock(mutex_);
            auto& Used = counts_[Key];
            if (Used >= Limit) return {};
            ++Used;
            return Key;
        }
        void Release(const QByteArray& Key)
        {
            if (Key.isEmpty()) return;
            std::lock_guard Lock(mutex_);
            auto It = counts_.find(Key);
            if (It != counts_.end() && --It.value() == 0) counts_.erase(It);
        }
    private:
        std::mutex mutex_;
        QHash<QByteArray, int> counts_;
    };
}
