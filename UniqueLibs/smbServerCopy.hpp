#pragma once

#include "commonLibs/storage/storage.hpp"
#include "commonLibs/storage/nativeNetworkError.hpp"
#include "commonLibs/storage/nativeNetworkPath.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <winternl.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Server-side copy between two open SMB files. The Windows SDK has no
// definitions for these control codes ([MS-SMB2] 2.2.31.1, 2.2.32.1).
// DeviceIoControl rejects them, so the requests use NtFsControlFile.
namespace hc::storage::native
{
    constexpr std::uint32_t ServerCopyChunkBytes = 1024 * 1024;
    constexpr std::uint64_t ServerCopyMaximumRequest = 16u * 1024 * 1024;

    namespace servercopy
    {
        constexpr ULONG RequestResumeKey = 0x00140078, CopyChunkWrite = 0x001480F2;
        struct Chunk { std::uint64_t sourceOffset_, targetOffset_; std::uint32_t length_, reserved_; };
        struct Request { std::byte key_[24]; std::uint32_t count_, reserved_; };
        struct Response { std::uint32_t chunks_, chunkBytes_, totalBytes_; };
        struct ResumeKeyOutput { std::byte key_[24]; std::uint32_t contextLength_; std::byte context_[4]; };
        static_assert(sizeof(Chunk) == 24 && sizeof(Request) == 32 && sizeof(Response) == 12 && sizeof(ResumeKeyOutput) == 32);

        inline NTSTATUS Control(HANDLE File, ULONG Code, const void* Input, ULONG InputBytes, void* Output, ULONG OutputBytes, ULONG_PTR& Written)
        {
            using Function = NTSTATUS(NTAPI*)(HANDLE, HANDLE, PVOID, PVOID, IO_STATUS_BLOCK*, ULONG, PVOID, ULONG, PVOID, ULONG);
            static const auto Call = reinterpret_cast<Function>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtFsControlFile"));
            IO_STATUS_BLOCK Status{}; Written = 0;
            if (!Call) return NTSTATUS(0xC00000BB);
            const auto Result = Call(File, nullptr, nullptr, nullptr, &Status, Code, const_cast<void*>(Input), InputBytes, Output, OutputBytes);
            Written = Status.Information;
            return Result;
        }
        inline DWORD DosError(NTSTATUS Status)
        {
            using Function = ULONG(NTAPI*)(NTSTATUS);
            static const auto Convert = reinterpret_cast<Function>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlNtStatusToDosError"));
            return Convert ? Convert(Status) : ERROR_GEN_FAILURE;
        }
        inline std::wstring Lower(std::wstring Text)
        {
            std::ranges::transform(Text, Text.begin(), [](wchar_t Character) { return wchar_t(towlower(Character)); });
            return Text;
        }
        // A pair of server names which refused a request keeps the ordinary copy
        // for a while. Every file would otherwise repeat two useless requests.
        class Refusals
        {
        public:
            bool Contains(const std::wstring& Source, const std::wstring& Destination)
            {
                std::lock_guard Lock(mutex_);
                const auto Found = until_.find({Source, Destination});
                if (Found == until_.end()) return false;
                if (Clock::now() < Found->second) return true;
                until_.erase(Found); return false;
            }
            void Add(const std::wstring& Source, const std::wstring& Destination)
            {
                std::lock_guard Lock(mutex_);
                if (until_.size() >= 256) until_.clear();
                until_[{Source, Destination}] = Clock::now() + std::chrono::minutes(10);
            }
        private:
            using Clock = std::chrono::steady_clock;
            std::mutex mutex_;
            std::map<std::pair<std::wstring, std::wstring>, Clock::time_point> until_;
        };
        inline Refusals& Refused() { static Refusals Value; return Value; }
    }

    // The lower-case server name in a UNC path or a mapped drive path.
    inline std::wstring ServerName(std::wstring Path)
    {
        Path = UncPath(std::move(Path));
        if (!Path.starts_with(L"\\\\")) return {};
        return servercopy::Lower(Path.substr(2, Path.find(L'\\', 2) - 2));
    }
    // The server of an open file, or nothing if the SMB client does not own it.
    // Both queries are answered by the client without a network request.
    inline std::optional<std::wstring> SmbServer(HANDLE File)
    {
        // FILE_REMOTE_PROTOCOL_INFO; product headers may target an older SDK level.
        struct alignas(8) { USHORT version_, size_; ULONG protocol_; std::byte rest_[256]; } Protocol{};
        constexpr auto RemoteProtocol = static_cast<FILE_INFO_BY_HANDLE_CLASS>(13);
        if (!GetFileInformationByHandleEx(File, RemoteProtocol, &Protocol, sizeof(Protocol))
            || Protocol.protocol_ != 0x00020000 /* WNNC_NET_LANMAN */) return {};
        alignas(FILE_NAME_INFO) std::byte Storage[sizeof(FILE_NAME_INFO) + 2 * 1024]{};
        auto* Name = reinterpret_cast<FILE_NAME_INFO*>(Storage);
        if (!GetFileInformationByHandleEx(File, FileNameInfo, Name, DWORD(sizeof(Storage))) && GetLastError() != ERROR_MORE_DATA) return {};
        // \server\share\folder\file
        const std::wstring_view Path(Name->FileName, std::min<std::size_t>(Name->FileNameLength / sizeof(wchar_t), 1024));
        const auto End = Path.find(L'\\', 1);
        if (Path.size() < 3 || Path.front() != L'\\' || End == Path.npos) return {};
        return servercopy::Lower(std::wstring(Path.substr(1, End - 1)));
    }

    struct ServerCopyReply
    {
        enum class Kind
        {
            Copied,      // bytes_ were written at the requested offset
            Refused,     // this pair of files needs an ordinary copy
            Limited,     // the server reported smaller limits
            SourceEnd,   // the request passed the end of the source
            Failed       // error_ applies to an ordinary copy as well
        } kind_ = Kind::Refused;
        std::uint64_t bytes_ = 0;
        // Limited only.
        std::uint32_t maximumChunks_ = 0, maximumChunkBytes_ = 0, maximumBytes_ = 0;
        DWORD error_ = ERROR_SUCCESS;
        // The server has no way to serve this pair. Access errors are not one.
        bool remember_ = false;
    };
    struct ServerCopyLimits
    {
        std::uint32_t chunks_ = 256, chunkBytes_ = ServerCopyChunkBytes;
        std::uint64_t bytes_ = ServerCopyMaximumRequest;
    };

    inline std::optional<std::array<std::byte, 24>> RequestServerCopyKey(HANDLE Source, DWORD& Error)
    {
        servercopy::ResumeKeyOutput Output{}; ULONG_PTR Written = 0;
        const auto Status = servercopy::Control(Source, servercopy::RequestResumeKey, nullptr, 0, &Output, sizeof(Output), Written);
        Error = Status < 0 ? servercopy::DosError(Status) : ERROR_SUCCESS;
        if (Status < 0 || Written < sizeof(Output.key_)) return {};
        std::array<std::byte, 24> Key; std::memcpy(Key.data(), Output.key_, Key.size());
        return Key;
    }
    // One request, at most Limits.bytes_. The destination needs write access
    // only. A started request cannot be cancelled: with a server which does not
    // answer, CancelSynchronousIo itself waits for the client's 60 s timeout and
    // would block the thread that asks for it, such as the user interface.
    inline ServerCopyReply CopyOnServer(HANDLE Destination, const std::array<std::byte, 24>& Key, std::uint64_t SourceOffset,
        std::uint64_t TargetOffset, std::uint64_t Bytes, const ServerCopyLimits& Limits)
    {
        using namespace servercopy;
        ServerCopyReply Reply;
        const auto Total = std::min({Bytes, Limits.bytes_, std::uint64_t(Limits.chunks_) * Limits.chunkBytes_});
        if (!Total) return Reply;
        const auto Count = std::uint32_t((Total + Limits.chunkBytes_ - 1) / Limits.chunkBytes_);
        std::vector<std::byte> Input(sizeof(Request) + Count * sizeof(Chunk));
        Request Header{}; std::memcpy(Header.key_, Key.data(), Key.size()); Header.count_ = Count;
        std::memcpy(Input.data(), &Header, sizeof(Header));
        for (std::uint32_t Index = 0; Index < Count; ++Index) {
            const auto Offset = std::uint64_t(Index) * Limits.chunkBytes_;
            const Chunk Item{SourceOffset + Offset, TargetOffset + Offset, std::uint32_t(std::min<std::uint64_t>(Limits.chunkBytes_, Total - Offset)), 0};
            std::memcpy(Input.data() + sizeof(Request) + Index * sizeof(Chunk), &Item, sizeof(Item));
        }
        Response Output{}; ULONG_PTR Written = 0;
        const auto Status = Control(Destination, CopyChunkWrite, Input.data(), ULONG(Input.size()), &Output, sizeof(Output), Written);
        if (Status >= 0) {
            if (Written < sizeof(Output) || !Output.totalBytes_ || Output.totalBytes_ > Total) return Reply;
            Reply.kind_ = ServerCopyReply::Kind::Copied; Reply.bytes_ = Output.totalBytes_;
            return Reply;
        }
        Reply.error_ = DosError(Status);
        if (IsConnectionError(Reply.error_)) { Reply.kind_ = ServerCopyReply::Kind::Failed; return Reply; }
        switch (std::uint32_t(Status)) {
        case 0xC000000D: // STATUS_INVALID_PARAMETER with the limits of the server
            if (Written >= sizeof(Output) && Output.chunks_ && Output.chunkBytes_ && Output.totalBytes_
                && (Output.chunks_ < Count || Output.chunkBytes_ < Limits.chunkBytes_ || Output.totalBytes_ < Total)) {
                Reply.kind_ = ServerCopyReply::Kind::Limited; Reply.maximumChunks_ = Output.chunks_;
                Reply.maximumChunkBytes_ = Output.chunkBytes_; Reply.maximumBytes_ = Output.totalBytes_;
            }
            return Reply;
        case 0xC000001F: // STATUS_INVALID_VIEW_SIZE
            Reply.kind_ = ServerCopyReply::Kind::SourceEnd; return Reply;
        case 0xC0000034: // STATUS_OBJECT_NAME_NOT_FOUND: the key belongs to another session
        case 0xC00000C3: // STATUS_INVALID_NETWORK_RESPONSE: the same refusal by Samba
        case 0xC0000010: // STATUS_INVALID_DEVICE_REQUEST
        case 0xC00000BB: // STATUS_NOT_SUPPORTED
            Reply.remember_ = true; return Reply;
        case 0xC0000120: // STATUS_CANCELLED
        case 0xC000007F: // STATUS_DISK_FULL
        case 0xC0000044: // STATUS_QUOTA_EXCEEDED
        case 0xC0000054: // STATUS_FILE_LOCK_CONFLICT
        case 0xC0000055: // STATUS_LOCK_NOT_GRANTED
            Reply.kind_ = ServerCopyReply::Kind::Failed; return Reply;
        default: return Reply;
        }
    }
}
