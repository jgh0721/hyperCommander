#include "stdafx.h"
#include "utf16AsciiPrefix.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <immintrin.h>

namespace hc::document::ascii
{
    qsizetype PrefixAvx2(QStringView Text) noexcept
    {
        return VectorPrefix<16>(Text, [](const char16_t* Data) {
            const auto Units = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(Data));
            const auto Ascii = _mm256_cmpeq_epi16(_mm256_srli_epi16(Units, 7), _mm256_setzero_si256());
            return ~std::uint32_t(_mm256_movemask_epi8(Ascii));
        });
    }
}
