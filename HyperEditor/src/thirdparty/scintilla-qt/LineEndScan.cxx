#include "stdafx.h"
#include "LineEndScan.hpp"
#include "BraceScan.hpp"
#include "ReverseSearch.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <emmintrin.h>
#include <windows.h>

namespace hc::scintilla
{
    std::uint32_t EndpointMaskSse2(const char* First, const char* Last, char Head, char Tail) noexcept
    {
        const auto Half = [&](int Offset) {
            const auto A = _mm_loadu_si128(reinterpret_cast<const __m128i*>(First + Offset));
            const auto B = _mm_loadu_si128(reinterpret_cast<const __m128i*>(Last + Offset));
            return std::uint32_t(_mm_movemask_epi8(_mm_and_si128(
                _mm_cmpeq_epi8(A, _mm_set1_epi8(Head)), _mm_cmpeq_epi8(B, _mm_set1_epi8(Tail)))));
        };
        return Half(0) | (Half(16) << 16);
    }

    EndpointMask SelectEndpointMask() noexcept
    {
        static const auto Scan = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) ? EndpointMaskAvx2 : EndpointMaskSse2;
        return Scan;
    }

    std::uint32_t BraceMaskSse2(const char* Data, char Brace, char Seek) noexcept
    {
        const auto Half = [Brace, Seek](const char* Start) {
            const auto Bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(Start));
            return std::uint32_t(_mm_movemask_epi8(_mm_or_si128(
                _mm_cmpeq_epi8(Bytes, _mm_set1_epi8(Brace)), _mm_cmpeq_epi8(Bytes, _mm_set1_epi8(Seek)))));
        };
        return Half(Data) | (Half(Data + 16) << 16);
    }

    BraceMask SelectBraceMask() noexcept
    {
        static const auto Scan = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) ? BraceMaskAvx2 : BraceMaskSse2;
        return Scan;
    }

    std::uint64_t LineEndMaskSse2(const char* Data) noexcept
    {
        std::uint64_t Cr = 0, Lf = 0;
        for (unsigned Offset = 0; Offset < LineScanBlockSize; Offset += 16) {
            const auto Bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(Data + Offset));
            Cr |= std::uint64_t(_mm_movemask_epi8(_mm_cmpeq_epi8(Bytes, _mm_set1_epi8('\r')))) << Offset;
            Lf |= std::uint64_t(_mm_movemask_epi8(_mm_cmpeq_epi8(Bytes, _mm_set1_epi8('\n')))) << Offset;
        }
        return CombineLineEndMasks(Cr, Lf, Data[LineScanBlockSize]);
    }

    LineEndMask SelectLineEndMask() noexcept
    {
        static const auto Scan = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE) ? LineEndMaskAvx2 : LineEndMaskSse2;
        return Scan;
    }
}
