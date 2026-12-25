#pragma once

/// 플랫폼/프레임워크 헤더파일
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

/// The folder that holds local copies of files read from a file server. Every
/// copy is one sparse file, so its size on disk is what has been read so far.
namespace hc::storage::native
{
    inline constexpr wchar_t ContentCacheSuffix[] = L".hcblocks";

    struct ContentCacheEntry
    {
        std::wstring path_;
        std::uint64_t bytes_ = 0;
        /// Last use, as file time ticks.
        std::uint64_t used_ = 0;
    };

    /// Only files this cache has made. Anything else in the folder is left alone.
    inline std::vector<ContentCacheEntry> ContentCacheEntries(const std::wstring& Directory)
    {
        std::vector<ContentCacheEntry> Out;
        if (Directory.empty()) return Out;
        WIN32_FIND_DATAW Found{};
        const auto Search = FindFirstFileExW((Directory + L"\\*" + ContentCacheSuffix).c_str(), FindExInfoBasic, &Found,
            FindExSearchNameMatch, nullptr, 0);
        if (Search == INVALID_HANDLE_VALUE) return Out;
        do {
            const std::wstring Name = Found.cFileName;
            if ((Found.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) || !Name.ends_with(ContentCacheSuffix)) continue;
            ContentCacheEntry Entry;
            Entry.path_ = Directory + L"\\" + Name;
            DWORD High = 0;
            SetLastError(NO_ERROR);
            const auto Low = GetCompressedFileSizeW(Entry.path_.c_str(), &High);
            if (Low == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) continue;
            Entry.bytes_ = (std::uint64_t(High) << 32) | Low;
            Entry.used_ = (std::uint64_t(Found.ftLastWriteTime.dwHighDateTime) << 32) | Found.ftLastWriteTime.dwLowDateTime;
            Out.push_back(std::move(Entry));
        } while (FindNextFileW(Search, &Found));
        FindClose(Search);
        return Out;
    }

    inline std::uint64_t ContentCacheBytes(const std::wstring& Directory)
    {
        std::uint64_t Total = 0;
        for (const auto& Entry : ContentCacheEntries(Directory)) Total += Entry.bytes_;
        return Total;
    }

    /// Removes the copies used longest ago until the rest fits into Limit bytes.
    /// A copy that some program still reads cannot be deleted and stays.
    /// The file system counts new blocks of a sparse file only when it writes them
    /// out, so the writer of the copy Keep tells how many it holds: KeepBytes.
    /// Returns the bytes that remain.
    inline std::uint64_t TrimContentCache(const std::wstring& Directory, std::uint64_t Limit, const std::wstring& Keep = {}, std::uint64_t KeepBytes = 0)
    {
        auto Entries = ContentCacheEntries(Directory);
        for (auto& Entry : Entries)
            if (!Keep.empty() && _wcsicmp(Entry.path_.c_str(), Keep.c_str()) == 0) Entry.bytes_ = std::max(Entry.bytes_, KeepBytes);
        std::ranges::sort(Entries, {}, &ContentCacheEntry::used_);
        std::uint64_t Total = 0;
        for (const auto& Entry : Entries) Total += Entry.bytes_;
        for (const auto& Entry : Entries) {
            // Without a limit left, copies whose size is not known yet go as well.
            if (Limit && Total <= Limit) break;
            if (!Keep.empty() && _wcsicmp(Entry.path_.c_str(), Keep.c_str()) == 0) continue;
            if (DeleteFileW(Entry.path_.c_str())) Total -= Entry.bytes_;
        }
        return Total;
    }
}
