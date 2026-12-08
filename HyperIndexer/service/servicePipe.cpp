#include "stdafx.h"
#include "servicePipe.hpp"
#include <sddl.h>
#include <utility>

namespace hc::index::service
{
    ServicePipe::~ServicePipe()
    {
        notifier_.reset();
        if (pending_ != INVALID_HANDLE_VALUE) {
            CancelIoEx(pending_, &connect_);
            DWORD Ignored = 0;
            GetOverlappedResult(pending_, &connect_, &Ignored, TRUE);
            CloseHandle(pending_);
        }
        if (connect_.hEvent) CloseHandle(connect_.hEvent);
        if (descriptor_) LocalFree(descriptor_);
    }

    bool ServicePipe::Listen(std::function<void(HANDLE)> Accept)
    {
        // Read plus FILE_WRITE_DATA. GENERIC_WRITE on a named pipe includes
        // FILE_CREATE_PIPE_INSTANCE, which must remain exclusive to the service.
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x12008b;;;IU)", SDDL_REVISION_1, &descriptor_, nullptr)) return false;
        connect_.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!connect_.hEvent) return false;
        accept_ = std::move(Accept);
        notifier_ = std::make_unique<QWinEventNotifier>(connect_.hEvent);
        QObject::connect(notifier_.get(), &QWinEventNotifier::activated, notifier_.get(), [this] { connected(); });
        return arm(true);
    }

    bool ServicePipe::arm(bool First)
    {
        SECURITY_ATTRIBUTES Security{sizeof(Security), descriptor_, FALSE};
        pending_ = CreateNamedPipeW(LR"(\\.\pipe\HyperCommander.Index)",
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (First ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, &Security);
        if (pending_ == INVALID_HANDLE_VALUE) return false;
        const HANDLE Event = connect_.hEvent;
        connect_ = {};
        connect_.hEvent = Event;
        ResetEvent(Event);
        if (ConnectNamedPipe(pending_, &connect_)) return SetEvent(Event);
        const auto Error = GetLastError();
        if (Error == ERROR_PIPE_CONNECTED) return SetEvent(Event);
        return Error == ERROR_IO_PENDING;
    }

    void ServicePipe::connected()
    {
        DWORD Bytes = 0;
        const bool Connected = GetOverlappedResult(pending_, &connect_, &Bytes, FALSE) != FALSE;
        const auto Client = std::exchange(pending_, INVALID_HANDLE_VALUE);
        // Keep one instance alive across the handoff to retain ownership of the name.
        if (!arm(false)) {
            CloseHandle(Client);
            notifier_->setEnabled(false);
            QCoreApplication::exit(ERROR_PIPE_NOT_CONNECTED);
            return;
        }
        if (Connected) accept_(Client);
        else CloseHandle(Client);
    }
}
