#pragma once
#include "commonLibs/remote/ipc/pipe.hpp"
#include <QtEndian>

namespace hc::remote
{
    // SSH_AGENTC_REQUEST_IDENTITIES. No private or public material is returned to
    // callers.
    inline int AgentCount(std::stop_token Stop, int &Count)
    {
        Count = 0;
        Handle Pipe(CreateFileW(LR"(\\.\pipe\openssh-ssh-agent)", GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
        if (!Pipe)
            return GetLastError() == ERROR_PIPE_BUSY ? 2 : 0;
        Handle Ready(CreateEventW(nullptr, TRUE, FALSE, nullptr)), Cancel(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!Ready || !Cancel)
            return 2;
        std::stop_callback Callback(Stop, [&] { SetEvent(Cancel.value_); });
        HANDLE Wait[]{Cancel.value_, Ready.value_};
        QDeadlineTimer Deadline(5000);
        auto Io = [&](bool Write, char *Data, DWORD Size) {
            while (Size && !Stop.stop_requested())
            {
                OVERLAPPED O{};
                O.hEvent = Ready.value_;
                ResetEvent(O.hEvent);
                DWORD Done = 0;
                if (!(Write ? WriteFile(Pipe.value_, Data, Size, &Done, &O) : ReadFile(Pipe.value_, Data, Size, &Done, &O)))
                {
                    if (GetLastError() != ERROR_IO_PENDING)
                        return false;
                    if (WaitForMultipleObjects(2, Wait, FALSE, DWORD(Deadline.remainingTime())) != WAIT_OBJECT_0 + 1)
                    {
                        CancelIoEx(Pipe.value_, &O);
                        GetOverlappedResult(Pipe.value_, &O, &Done, TRUE);
                        return false;
                    }
                    if (!GetOverlappedResult(Pipe.value_, &O, &Done, FALSE))
                        return false;
                }
                if (!Done)
                    return false;
                Data += Done;
                Size -= Done;
            }
            return !Size;
        };
        char Header[]{0, 0, 0, 1, 11};
        if (!Io(true, Header, 5) || !Io(false, Header, 4))
            return 2;
        auto N = qFromBigEndian<quint32>(Header);
        if (N < 5 || N > 1048576)
            return 2;
        QByteArray Reply(N, Qt::Uninitialized);
        if (!Io(false, Reply.data(), N) || Reply[0] != 12)
            return 2;
        auto Keys = qFromBigEndian<quint32>(Reply.constData() + 1);
        if (Keys > 4096)
            return 2;
        quint32 Pos = 5;
        for (quint32 I = 0; I < Keys * 2; ++I)
        {
            if (N - Pos < 4)
                return 2;
            auto Len = qFromBigEndian<quint32>(Reply.constData() + Pos);
            Pos += 4;
            if (Len > N - Pos)
                return 2;
            Pos += Len;
        }
        if (Pos != N)
            return 2;
        Count = int(Keys);
        return 1;
    }
} // namespace hc::remote
