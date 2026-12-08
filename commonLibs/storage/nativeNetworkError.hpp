#pragma once

#include <Windows.h>
#include <charconv>
#include <string_view>

namespace hc::storage::native
{
    inline bool IsConnectionError(DWORD Code)
    {
        switch (Code) {
        case ERROR_BAD_NETPATH: case ERROR_NETWORK_BUSY: case ERROR_DEV_NOT_EXIST:
        case ERROR_UNEXP_NET_ERR: case ERROR_NETNAME_DELETED: case ERROR_BAD_NET_NAME:
        case ERROR_SEM_TIMEOUT: case ERROR_CONNECTION_UNAVAIL: case ERROR_NO_NETWORK:
        case ERROR_CONNECTION_REFUSED: case ERROR_GRACEFUL_DISCONNECT:
        case ERROR_NETWORK_UNREACHABLE: case ERROR_HOST_UNREACHABLE:
        case ERROR_CONNECTION_ABORTED: case ERROR_NOT_CONNECTED:
            return true;
        default: return false;
        }
    }
    inline bool IsConnectionError(std::string_view Text)
    {
        const auto Prefix = Text.rfind("win32:");
        if (Prefix == Text.npos || (Prefix && Text[Prefix - 1] != ':')) return false;
        DWORD Code = 0;
        const auto End = Text.data() + Text.size();
        const auto Parsed = std::from_chars(Text.data() + Prefix + 6, End, Code);
        return Parsed.ec == std::errc{} && Parsed.ptr == End && IsConnectionError(Code);
    }
}
