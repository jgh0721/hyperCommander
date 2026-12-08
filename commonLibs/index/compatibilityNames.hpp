#pragma once

#include <QString>
#include <QtCore/qt_windows.h>

namespace hc::index::compat
{
    inline std::wstring WindowClass(const QString& Instance)
    {
        return (Instance.isEmpty() ? QStringLiteral("EVERYTHING_TASKBAR_NOTIFICATION") :
            QStringLiteral("EVERYTHING_TASKBAR_NOTIFICATION_(%1)").arg(Instance)).toStdWString();
    }
    inline QString PipePath(const QString& Instance)
    {
        const auto Base = QStringLiteral("\\\\.\\pipe\\Everything IPC");
        return Instance.isEmpty() ? Base : Base + " (" + Instance + ')';
    }
    struct EndpointOwner { bool present_ = false; DWORD pid_ = 0; };
    inline EndpointOwner WindowOwner(const QString& Instance)
    {
        const auto Window = FindWindowW(WindowClass(Instance).c_str(), nullptr);
        DWORD Pid = 0;
        if (Window) GetWindowThreadProcessId(Window, &Pid);
        return {Window != nullptr, Pid};
    }
    inline EndpointOwner PipeOwner(const QString& Instance)
    {
        const auto Path = PipePath(Instance).toStdWString();
        const auto Handle = CreateFileW(Path.c_str(), 0, 0, nullptr, OPEN_EXISTING,
            SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, nullptr);
        if (Handle == INVALID_HANDLE_VALUE) {
            const auto Error = GetLastError();
            return {Error == ERROR_PIPE_BUSY || Error == ERROR_ACCESS_DENIED, 0};
        }
        ULONG Pid = 0;
        GetNamedPipeServerProcessId(Handle, &Pid);
        CloseHandle(Handle);
        return {true, Pid};
    }
    inline QString OwnerImage(DWORD Pid)
    {
        const auto Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Pid);
        if (!Process) return {};
        wchar_t Buffer[32768];
        DWORD Size = DWORD(std::size(Buffer));
        const bool Known = QueryFullProcessImageNameW(Process, 0, Buffer, &Size);
        CloseHandle(Process);
        return Known ? QString::fromWCharArray(Buffer, Size) : QString{};
    }
}
