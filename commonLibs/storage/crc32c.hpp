#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#include <nmmintrin.h>
#endif

namespace hc::storage
{
    namespace crc32c_detail
    {
        constexpr auto table()
        {
            std::array<uint32_t, 256> Result{};
            for (uint32_t I = 0; I < Result.size(); ++I) {
                uint32_t Entry = I;
                for (int Bit = 0; Bit < 8; ++Bit)
                    Entry = (Entry >> 1) ^ (Entry & 1 ? 0x82f63b78u : 0);
                Result[I] = Entry;
            }
            return Result;
        }

        inline uint32_t software(const uint8_t* Bytes, size_t Size, uint32_t State)
        {
            static constexpr auto Table = table();
            for (size_t I = 0; I < Size; ++I) State = Table[(State ^ Bytes[I]) & 255] ^ (State >> 8);
            return State;
        }

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
        inline bool hasSse42()
        {
            int Registers[4]{};
            __cpuid(Registers, 0);
            if (Registers[0] < 1) return false;
            __cpuid(Registers, 1);
            return (Registers[2] & (1 << 20)) != 0;
        }

        inline uint32_t hardware(const uint8_t* Bytes, size_t Size, uint32_t State)
        {
#if defined(_M_X64)
            for (; Size >= sizeof(uint64_t); Size -= sizeof(uint64_t), Bytes += sizeof(uint64_t)) {
                uint64_t Word;
                std::memcpy(&Word, Bytes, sizeof(Word));
                State = uint32_t(_mm_crc32_u64(State, Word));
            }
#else
            for (; Size >= sizeof(uint32_t); Size -= sizeof(uint32_t), Bytes += sizeof(uint32_t)) {
                uint32_t Word;
                std::memcpy(&Word, Bytes, sizeof(Word));
                State = _mm_crc32_u32(State, Word);
            }
#endif
            for (size_t I = 0; I < Size; ++I) State = _mm_crc32_u8(State, Bytes[I]);
            return State;
        }
#endif
    }

    // Seed에는 앞 구간에서 반환한 값을 넘긴다. 하드웨어와 소프트웨어 출력은 같은 CRC32C다.
    inline uint32_t Crc32c(const void* Data, size_t Size, uint32_t Seed = 0)
    {
        const auto* Bytes = static_cast<const uint8_t*>(Data);
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
        static const bool Hardware = crc32c_detail::hasSse42();
        if (Hardware) return ~crc32c_detail::hardware(Bytes, Size, ~Seed);
#endif
        return ~crc32c_detail::software(Bytes, Size, ~Seed);
    }
}
