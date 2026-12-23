#pragma once
#include <QDir>
#include <QString>
#include <optional>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <netioapi.h>
#pragma comment(lib, "iphlpapi")
#pragma comment(lib, "ws2_32")

// Bytes moved by the adapter which routes to a file server. Other traffic on
// the adapter is included, so compare values with an idle interval in mind.
// Loopback shares have no usable counter and return no value.
class WireTraffic
{
public:
    struct Bytes { std::uint64_t sent_ = 0, received_ = 0; };
    explicit WireTraffic(const QString& Path)
    {
        const auto Native = QDir::fromNativeSeparators(Path);
        if (!Native.startsWith("//")) return;
        const auto Server = Native.section('/', 2, 2).toStdWString();
        WSADATA Data{};
        if (WSAStartup(MAKEWORD(2, 2), &Data)) return;
        ADDRINFOW Hint{}, *Found = nullptr; Hint.ai_family = AF_INET;
        if (!GetAddrInfoW(Server.c_str(), nullptr, &Hint, &Found) && Found) {
            NET_IFINDEX Index = 0;
            if (!GetBestInterfaceEx(Found->ai_addr, &Index)) {
                MIB_IF_ROW2 Row{}; Row.InterfaceIndex = Index;
                if (!GetIfEntry2(&Row) && Row.Type != IF_TYPE_SOFTWARE_LOOPBACK) index_ = Index;
            }
            FreeAddrInfoW(Found);
        }
        WSACleanup();
        before_ = read();
    }
    std::optional<Bytes> Taken() const
    {
        const auto Now = read();
        if (!Now || !before_) return {};
        return Bytes{Now->sent_ - before_->sent_, Now->received_ - before_->received_};
    }
private:
    std::optional<Bytes> read() const
    {
        if (!index_) return {};
        MIB_IF_ROW2 Row{}; Row.InterfaceIndex = *index_;
        if (GetIfEntry2(&Row)) return {};
        return Bytes{Row.OutOctets, Row.InOctets};
    }
    std::optional<NET_IFINDEX> index_;
    std::optional<Bytes> before_;
};
