#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace hc::scintilla
{
    using EndpointMask = std::uint32_t (*)(const char*, const char*, char, char) noexcept;
    std::uint32_t EndpointMaskSse2(const char* First, const char* Last, char Head, char Tail) noexcept;
    std::uint32_t EndpointMaskAvx2(const char* First, const char* Last, char Head, char Tail) noexcept;
    EndpointMask SelectEndpointMask() noexcept;

    // [Begin, End) bounds the entire match. Both endpoint loads must stay on
    // their respective sides of the gap, even when the needle straddles it.
    template<class View, class Accept>
    std::ptrdiff_t FindPreviousLiteral(const View& Text, std::ptrdiff_t Begin, std::ptrdiff_t End,
        std::string_view Needle, EndpointMask GetMask, Accept Matches) noexcept
    {
        const auto Size = static_cast<std::ptrdiff_t>(Needle.size());
        const auto Gap = static_cast<std::ptrdiff_t>(Text.length1);
        auto Stop = End - Size + 1;
        while (Stop > Begin) {
            const auto LastStop = Stop + Size - 1;
            const char* First = Stop > Gap ? Text.segment2 : Text.segment1;
            const char* Last = LastStop > Gap ? Text.segment2 : Text.segment1;
            auto Low = Begin;
            if (Stop > Gap) Low = std::max(Low, Gap);
            if (LastStop > Gap) Low = std::max(Low, Gap - Size + 1);
            while (Stop - Low >= 32) {
                Stop -= 32;
                auto Mask = GetMask(First + Stop, Last + (Stop + Size - 1), Needle.front(), Needle.back());
                while (Mask) {
                    const auto Bit = 31 - std::countl_zero(Mask);
                    if (Matches(Stop + Bit)) return Stop + Bit;
                    Mask ^= std::uint32_t{1} << Bit;
                }
            }
            while (Stop > Low) {
                --Stop;
                if (First[Stop] == Needle.front() && Last[Stop + Size - 1] == Needle.back() && Matches(Stop))
                    return Stop;
            }
        }
        return -1;
    }
}
