#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>

namespace hc::scintilla
{
    inline constexpr std::ptrdiff_t LineScanBlockSize = 64;
    using LineEndMask = std::uint64_t (*)(const char*) noexcept;
    // Each bit denotes the final byte of one break. Data[64] is readable lookahead.
    std::uint64_t LineEndMaskSse2(const char* Data) noexcept;
    std::uint64_t LineEndMaskAvx2(const char* Data) noexcept;
    LineEndMask SelectLineEndMask() noexcept;

    inline std::uint64_t CombineLineEndMasks(std::uint64_t Cr, std::uint64_t Lf, char Next) noexcept
    {
        const auto FollowedByLf = (Lf >> 1) | (std::uint64_t(Next == '\n') << 63);
        return Lf | (Cr & ~FollowedByLf);
    }

    // Leave the final input byte to CellBuffer: it also reconciles a following LF in the document.
    template<std::size_t Capacity, class Flush>
    const char* ScanLineStarts(const char* Cursor, const char* Last, const char* Start, std::ptrdiff_t Position,
                               std::ptrdiff_t (&Positions)[Capacity], std::size_t& Count, Flush FlushPositions)
    {
        static_assert(Capacity >= LineScanBlockSize);
        const auto MaskForBlock = SelectLineEndMask();
        do {
            auto Mask = MaskForBlock(Cursor);
            if (Mask) {
                if (Capacity - Count < LineScanBlockSize) {
                    FlushPositions(Count);
                    Count = 0;
                }
                const auto Base = Position + (Cursor - Start) + 1;
                do {
                    Positions[Count++] = Base + std::countr_zero(Mask);
                    Mask &= Mask - 1;
                } while (Mask);
            }
            Cursor += LineScanBlockSize;
        } while (Last - Cursor >= LineScanBlockSize);
        // The scalar tail appends before testing for a full batch.
        if (Count == Capacity) {
            FlushPositions(Count);
            Count = 0;
        }
        return Cursor;
    }
}
