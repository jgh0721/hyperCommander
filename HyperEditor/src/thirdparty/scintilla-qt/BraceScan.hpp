#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>

namespace hc::scintilla
{
    using BraceMask = std::uint32_t (*)(const char*, char, char) noexcept;
    std::uint32_t BraceMaskSse2(const char* Data, char Brace, char Seek) noexcept;
    std::uint32_t BraceMaskAvx2(const char* Data, char Brace, char Seek) noexcept;
    BraceMask SelectBraceMask() noexcept;

    // SplitView indexes both segments by absolute document position. Keep each load on one side of the gap.
    template<bool Forward, class View, class Accept>
    std::ptrdiff_t FindBrace(const View& Text, std::ptrdiff_t Position, char Brace, char Seek, Accept Matches) noexcept
    {
        constexpr std::ptrdiff_t Width = 32;
        const auto Gap = static_cast<std::ptrdiff_t>(Text.length1);
        const auto Length = static_cast<std::ptrdiff_t>(Text.length);
        const auto GetMask = SelectBraceMask();
        while (Position >= 0 && Position < Length) {
            const bool Left = Position < Gap;
            const char* Data = Left ? Text.segment1 : Text.segment2;
            const auto End = Forward ? (Left ? Gap : Length) : (Left ? -1 : Gap - 1);
            auto Remaining = Forward ? End - Position : Position - End;
            while (Remaining >= Width) {
                const auto Base = Forward ? Position : Position - (Width - 1);
                auto Mask = GetMask(Data + Base, Brace, Seek);
                while (Mask) {
                    const auto Bit = Forward ? std::countr_zero(Mask) : 31 - std::countl_zero(Mask);
                    const auto At = Base + Bit;
                    if (Matches(At, Data[At])) return At;
                    Mask ^= std::uint32_t{1} << Bit;
                }
                Position += Forward ? Width : -Width;
                Remaining -= Width;
            }
            while (Position != End) {
                const char Byte = Data[Position];
                if ((Byte == Brace || Byte == Seek) && Matches(Position, Byte)) return Position;
                Position += Forward ? 1 : -1;
            }
        }
        return -1;
    }
}
