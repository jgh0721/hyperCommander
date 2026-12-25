#pragma once
#include <stdint.h>

namespace peer
{
struct Admission
{
    uint64_t started_;
    static constexpr uint64_t Timeout = 15000;
    static constexpr uint64_t Bytes = 256 * 1024;
    static constexpr uint64_t Packets = 64;

    bool Accept(uint64_t Now, uint64_t Received, uint64_t Count) const
    {
        return Now - started_ < Timeout && Received <= Bytes && Count <= Packets;
    }
};
}
