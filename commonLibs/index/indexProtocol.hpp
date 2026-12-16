#pragma once

#include <bit>
#include <cstdint>
#include <type_traits>

namespace hc::index
{
    enum class Message : std::uint16_t
    {
        Hello = 1, Stats, Ping, Query, Page, Cancel, Close, Subscribe, Unsubscribe,
        Folder, GetConfig, SetConfig, Shutdown, FolderBatch, RebuildVolume, RefreshContent,
        // 서비스 모드 SDK2 중계. 서비스가 띄운 evbridge만 보낼 수 있고, 응답은 Partial 프레임 여러 개 뒤 Final로 끝난다.
        RelaySdk2, PropsQuery, PropsPage, PropsSubscribe
    };

    enum Flag : std::uint16_t
    {
        Final = 1, Partial = 2, Cancelled = 4, Deadline = 8, Error = 16
    };

    inline constexpr std::uint32_t ProtocolVersion = 1;
    inline constexpr std::uint32_t MaxPayload = 1024 * 1024;

    // The length counts bytes after the fixed header. All integers are little endian.
    struct FrameHeader
    {
        std::uint32_t length_;
        Message type_;
        std::uint16_t flags_;
        std::uint32_t requestId_;
    };

    static_assert(std::endian::native == std::endian::little);
    static_assert(sizeof(FrameHeader) == 12 && std::is_trivially_copyable_v<FrameHeader>);

    inline bool ValidRequest(const FrameHeader& Header)
    {
        return Header.length_ <= MaxPayload && Header.requestId_ != 0 && Header.flags_ == 0
            && Header.type_ >= Message::Hello && Header.type_ <= Message::PropsSubscribe;
    }
}
