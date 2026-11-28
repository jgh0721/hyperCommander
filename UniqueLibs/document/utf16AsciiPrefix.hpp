#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QStringView>
#include <bit>
#include <cstdint>

namespace hc::document::ascii
{
    inline qsizetype ScalarPrefix(QStringView Text) noexcept
    {
        qsizetype At = 0;
        while (At < Text.size() && Text[At].unicode() <= 0x7f) ++At;
        return At;
    }

#if defined(_M_X64) && !defined(_M_ARM64EC)
    qsizetype PrefixSse2(QStringView Text) noexcept;
    qsizetype PrefixAvx2(QStringView Text) noexcept;

    // The mask contains two set bits for each non-ASCII UTF-16 code unit.
    template<qsizetype Lanes, class Mask>
    qsizetype VectorPrefix(QStringView Text, Mask NonAsciiMask) noexcept
    {
        qsizetype At = 0;
        for (; Text.size() - At >= Lanes; At += Lanes) {
            const auto Bits = NonAsciiMask(Text.utf16() + At);
            if (Bits) return At + std::countr_zero(Bits) / 2;
        }
        return At + ScalarPrefix(Text.sliced(At));
    }
#endif
}
