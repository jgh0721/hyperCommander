#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <qt_windows.h>
#include <QHash>

namespace hc::remote::admin
{
// Only SYSTEM may create instances. Interactive clients also need attribute
// access when opening an existing instance through CreateFileW.
inline constexpr wchar_t PipeSecurity[] = L"D:P(A;;GA;;;SY)(A;;0x100083;;;IU)";
inline constexpr DWORD ClientAccess = FILE_READ_DATA | FILE_WRITE_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE;
static_assert(!(ClientAccess & FILE_CREATE_PIPE_INSTANCE));

inline bool ServerMatches(HANDLE Pipe, ULONG ExpectedPid, ULONG ExpectedSession = 0)
{
    ULONG Pid{}, Session{};
    return GetNamedPipeServerProcessId(Pipe, &Pid) && Pid && (!ExpectedPid || Pid == ExpectedPid)
        && GetNamedPipeServerSessionId(Pipe, &Session) && Session == ExpectedSession;
}

// The single service request loop owns this counter. Emit the first denial,
// then one count per reason after a minute of repeated denials.
class Denials final
{
public:
    int Record(int Reason, quint64 Now)
    {
        auto& State = entries_[Reason];
        if (State.count_ < INT_MAX) ++State.count_;
        if (Now < State.next_) return 0;
        State.next_ = Now + 60000;
        return std::exchange(State.count_, 0);
    }
private:
    struct Entry { quint64 next_ = 0; int count_ = 0; };
    QHash<int, Entry> entries_;
};
}
