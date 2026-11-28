#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <string_view>
#include <algorithm>
#include <bit>
#include <emmintrin.h>

namespace hc::scintilla
{
    // Never read across Scintilla's gap. Signed comparisons reject non-ASCII bytes too.
    template<class View>
    std::ptrdiff_t PlainAsciiRun(const View& Text, std::ptrdiff_t Start, std::ptrdiff_t End, bool StopAtControls) noexcept
    {
        const auto Gap = static_cast<std::ptrdiff_t>(Text.length1);
        const auto Limit = Start < Gap ? std::min(End, Gap) : End;
        const char* Data = Start < Gap ? Text.segment1 : Text.segment2;
        auto At = Start;
        const auto Minimum = _mm_set1_epi8(StopAtControls ? 0x20 : 0);
        for (; Limit - At >= 16; At += 16) {
            const auto Bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(Data + At));
            const auto Mask = unsigned(_mm_movemask_epi8(_mm_cmplt_epi8(Bytes, Minimum)));
            if (Mask) return At - Start + std::countr_zero(Mask);
        }
        return At - Start;
    }

    inline bool IsGraphicAscii(std::string_view Text, bool IncludeSpace = true) noexcept
    {
        const unsigned char LowerBound = IncludeSpace ? 0x20 : 0x21;
        const auto Low = _mm_set1_epi8(LowerBound);
        const auto High = _mm_set1_epi8(0x7e);
        size_t At = 0;
        for (; Text.size() - At >= 16; At += 16) {
            const auto Bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(Text.data() + At));
            if (_mm_movemask_epi8(_mm_or_si128(_mm_cmplt_epi8(Bytes, Low), _mm_cmpgt_epi8(Bytes, High)))) return false;
        }
        return std::all_of(Text.begin() + At, Text.end(), [LowerBound](unsigned char Byte) { return Byte >= LowerBound && Byte <= 0x7e; });
    }

    // Number of complete SIMD blocks with the same style and no controls or UTF-8 characters.
    inline int GraphicStyleRun(const char* Text, const unsigned char* Styles, unsigned char Style, int Length) noexcept
    {
        const auto Expected = _mm_set1_epi8(static_cast<char>(Style));
        const auto Low = _mm_set1_epi8(0x20), High = _mm_set1_epi8(0x7e);
        int At = 0;
        for (; Length - At >= 16; At += 16) {
            const auto Bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(Text + At));
            const auto Codes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(Styles + At));
            const auto Invalid = _mm_or_si128(_mm_cmplt_epi8(Bytes, Low), _mm_cmpgt_epi8(Bytes, High));
            if (_mm_movemask_epi8(_mm_andnot_si128(Invalid, _mm_cmpeq_epi8(Codes, Expected))) != 0xffff) break;
        }
        return At;
    }

    bool MeasureAsciiPositions(std::string_view Text, double Width, double* Positions) noexcept;
    bool MeasureAsciiPositionsSse2(std::string_view Text, double Width, double* Positions) noexcept;
    bool MeasureAsciiPositionsAvx2(std::string_view Text, double Width, double* Positions) noexcept;

    namespace detail
    {
        // Validate the entire run before writing. Shaped text takes the original Scintilla path.
        template<std::size_t Block, std::size_t Lanes, class IsGraphic, class Store>
        bool MeasureGraphicRun(std::string_view Text, double Width, double* Positions, IsGraphic Graphic, Store StorePositions) noexcept
        {
            std::size_t At = 0;
            for (; Text.size() - At >= Block; At += Block)
                if (!Graphic(Text.data() + At)) return false;
            for (; At < Text.size(); ++At) {
                const auto Byte = static_cast<unsigned char>(Text[At]);
                if (Byte < 0x20 || Byte > 0x7e) return false;
            }
            for (At = 0; Text.size() - At >= Lanes; At += Lanes)
                StorePositions(Positions + At);
            for (; At < Text.size(); ++At)
                Positions[At] = Width * static_cast<double>(At + 1);
            return true;
        }
    }
}
