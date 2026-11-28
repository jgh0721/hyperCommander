#include "stdafx.h"
#include "AsciiPositions.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <emmintrin.h>
#include <windows.h>

namespace hc::scintilla
{
    bool MeasureAsciiPositionsSse2(std::string_view Text, double Width, double* Positions) noexcept
    {
        const auto Graphic = [](const char* Data) {
            const auto Bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(Data));
            // Signed comparison also rejects every byte with its high bit set.
            const auto Invalid = _mm_or_si128(_mm_cmpgt_epi8(_mm_set1_epi8(0x20), Bytes),
                                                  _mm_cmpeq_epi8(Bytes, _mm_set1_epi8(0x7f)));
            return _mm_movemask_epi8(Invalid) == 0;
        };
        auto Indices = _mm_set_pd(2., 1.);
        const auto Widths = _mm_set1_pd(Width);
        return detail::MeasureGraphicRun<16, 2>(Text, Width, Positions, Graphic, [&](double* Out) {
            _mm_storeu_pd(Out, _mm_mul_pd(Indices, Widths));
            Indices = _mm_add_pd(Indices, _mm_set1_pd(2.));
        });
    }

    bool MeasureAsciiPositions(std::string_view Text, double Width, double* Positions) noexcept
    {
        if (Text.size() < 32) return MeasureAsciiPositionsSse2(Text, Width, Positions);
        static const auto Measure = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)
            ? MeasureAsciiPositionsAvx2 : MeasureAsciiPositionsSse2;
        return Measure(Text, Width, Positions);
    }
}
