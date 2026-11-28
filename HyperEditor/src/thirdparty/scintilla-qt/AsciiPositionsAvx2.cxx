#include "stdafx.h"
#include "AsciiPositions.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <immintrin.h>

namespace hc::scintilla
{
    bool MeasureAsciiPositionsAvx2(std::string_view Text, double Width, double* Positions) noexcept
    {
        const auto Graphic = [](const char* Data) {
            const auto Bytes = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(Data));
            // Signed comparison also rejects every byte with its high bit set.
            const auto Invalid = _mm256_or_si256(_mm256_cmpgt_epi8(_mm256_set1_epi8(0x20), Bytes),
                                                  _mm256_cmpeq_epi8(Bytes, _mm256_set1_epi8(0x7f)));
            return _mm256_movemask_epi8(Invalid) == 0;
        };
        auto Indices = _mm256_set_pd(4., 3., 2., 1.);
        const auto Widths = _mm256_set1_pd(Width);
        return detail::MeasureGraphicRun<32, 4>(Text, Width, Positions, Graphic, [&](double* Out) {
            _mm256_storeu_pd(Out, _mm256_mul_pd(Indices, Widths));
            Indices = _mm256_add_pd(Indices, _mm256_set1_pd(4.));
        });
    }
}
