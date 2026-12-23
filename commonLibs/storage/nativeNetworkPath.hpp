#pragma once

#include "storage.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <winnetwk.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <iterator>
#include <string>
#include <string_view>

#pragma comment(lib, "mpr")

namespace hc::storage::native
{
    struct DriveConnection
    {
        bool remote_ = false;
        // A drive of a remote desktop client. It is not an SMB server share.
        bool redirected_ = false;
        // The share behind the letter, such as \\server\share. Empty if unknown.
        std::wstring root_;
    };
    inline DriveConnection ReadDriveConnection(wchar_t Letter)
    {
        DriveConnection Value;
        const wchar_t Root[]{Letter, L':', L'\\', L'\0'}, Drive[]{Letter, L':', L'\0'};
        Value.remote_ = GetDriveTypeW(Root) == DRIVE_REMOTE;
        if (!Value.remote_) return Value;
        wchar_t Text[1024]{};
        if (QueryDosDeviceW(Drive, Text, DWORD(std::size(Text)))) {
            std::wstring Device(Text);
            // A letter made by subst names a UNC folder directly.
            if (Device.starts_with(L"\\??\\UNC\\")) Value.root_ = L"\\\\" + Device.substr(8);
            std::ranges::transform(Device, Device.begin(), [](wchar_t Character) { return wchar_t(towlower(Character)); });
            Value.redirected_ = Device.starts_with(L"\\device\\rdpdr\\") || Device.find(L"\\tsclient\\") != std::wstring::npos;
        }
        if (Value.root_.empty()) {
            DWORD Length = DWORD(std::size(Text)); Text[0] = 0;
            if (WNetGetConnectionW(Drive, Text, &Length) == NO_ERROR) Value.root_ = Text;
        }
        while (Value.root_.ends_with(L'\\')) Value.root_.pop_back();
        if (!Value.root_.starts_with(L"\\\\")) Value.root_.clear();
        return Value;
    }
    // Transfers ask for every item. A mapping changes rarely, so each thread
    // keeps the answer for a second. Policy only: identity checks never use it.
    inline const DriveConnection& ConnectedDrive(wchar_t Letter)
    {
        struct Cached { std::chrono::steady_clock::time_point at_{}; bool known_ = false; DriveConnection value_; };
        static thread_local std::array<Cached, 26> Drives;
        static const DriveConnection None;
        const auto Index = Letter >= L'a' && Letter <= L'z' ? Letter - L'a' : Letter >= L'A' && Letter <= L'Z' ? Letter - L'A' : -1;
        if (Index < 0) return None;
        auto& Slot = Drives[std::size_t(Index)];
        const auto Now = std::chrono::steady_clock::now();
        if (!Slot.known_ || Now - Slot.at_ >= std::chrono::seconds(1)) Slot = {Now, true, ReadDriveConnection(Letter)};
        return Slot.value_;
    }
    inline bool NetworkLocation(const Locator& At)
    {
        if (At.kind_ == LocatorKind::Smb) return true;
        auto Path = std::string_view(At.root_);
        if (Path.starts_with("\\\\?\\")) {
            Path.remove_prefix(4);
            if (Path.starts_with("UNC\\") || Path.starts_with("unc\\")) return true;
        }
        if (Path.starts_with("\\\\") || Path.starts_with("//")) return true;
        return Path.size() >= 2 && Path[1] == ':' && ConnectedDrive(wchar_t(Path[0])).remote_;
    }
    // Locations which use the transfer limits of a file server. The drive
    // letters of a remote desktop client keep the limits of a local drive.
    inline bool ServerLocation(const Locator& At)
    {
        if (At.kind_ == LocatorKind::Smb) return true;
        auto Path = std::string_view(At.root_);
        if (Path.starts_with("\\\\?\\")) Path.remove_prefix(4);
        if (Path.size() >= 2 && Path[1] == ':') {
            const auto& Drive = ConnectedDrive(wchar_t(Path[0]));
            return Drive.remote_ && !Drive.redirected_;
        }
        return NetworkLocation(At);
    }
    // One spelling for a share: extended prefixes are removed and a mapped
    // letter becomes its share. Local paths keep their drive letter.
    inline std::wstring UncPath(std::wstring Path)
    {
        std::ranges::replace(Path, L'/', L'\\');
        if (Path.starts_with(L"\\\\?\\UNC\\") || Path.starts_with(L"\\\\?\\unc\\")) return L"\\\\" + Path.substr(8);
        if (Path.starts_with(L"\\\\?\\")) Path.erase(0, 4);
        if (Path.size() >= 2 && Path[1] == L':') {
            const auto& Drive = ConnectedDrive(Path[0]);
            if (Drive.remote_ && !Drive.root_.empty()) return Drive.root_ + Path.substr(2);
        }
        return Path;
    }
}
