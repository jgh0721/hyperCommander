#include "stdafx.h"
#include "LineEndScan.hpp"
#include "BraceScan.hpp"
#include "ReverseSearch.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <immintrin.h>

namespace hc::scintilla
{
    std::uint32_t EndpointMaskAvx2(const char* First, const char* Last, char Head, char Tail) noexcept
    {
        const auto A = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(First));
        const auto B = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(Last));
        return std::uint32_t(_mm256_movemask_epi8(_mm256_and_si256(
            _mm256_cmpeq_epi8(A, _mm256_set1_epi8(Head)), _mm256_cmpeq_epi8(B, _mm256_set1_epi8(Tail)))));
    }

    std::uint32_t BraceMaskAvx2(const char* Data, char Brace, char Seek) noexcept
    {
        const auto Bytes = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(Data));
        return std::uint32_t(_mm256_movemask_epi8(_mm256_or_si256(
            _mm256_cmpeq_epi8(Bytes, _mm256_set1_epi8(Brace)), _mm256_cmpeq_epi8(Bytes, _mm256_set1_epi8(Seek)))));
    }

    std::uint64_t LineEndMaskAvx2(const char* Data) noexcept
    {
        std::uint64_t Cr = 0, Lf = 0;
        for (unsigned Offset = 0; Offset < LineScanBlockSize; Offset += 32) {
            const auto Bytes = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(Data + Offset));
            // movemask returns signed int, including when the last byte matches.
            Cr |= std::uint64_t(std::uint32_t(_mm256_movemask_epi8(_mm256_cmpeq_epi8(Bytes, _mm256_set1_epi8('\r'))))) << Offset;
            Lf |= std::uint64_t(std::uint32_t(_mm256_movemask_epi8(_mm256_cmpeq_epi8(Bytes, _mm256_set1_epi8('\n'))))) << Offset;
        }
        return CombineLineEndMasks(Cr, Lf, Data[LineScanBlockSize]);
    }
}
