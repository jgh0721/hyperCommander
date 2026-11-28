#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <string_view>

namespace hc::scintilla
{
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
