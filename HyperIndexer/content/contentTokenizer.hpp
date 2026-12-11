#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QStringView>
#include <cstdint>
#include <span>
#include <vector>

namespace hc::index::content
{
    using Gram = uint64_t;
    using DocumentId = uint32_t;
    using CodePoint = uint32_t;
    inline constexpr Gram InitialGram = Gram{1} << 63;
    inline constexpr int CodePointBits = 21;

    struct Occurrence
    {
        Gram gram_;
        uint32_t position_;
        uint16_t mask_;
    };

    bool IsHangul(char32_t Character);
    bool IsInitial(char32_t Character);
    char32_t InitialOf(char32_t Character);
    uint16_t NextCharacterBit(char32_t Character);
    Gram MakeGram(std::span<const CodePoint> Characters, bool Initial = false);
    bool HasInitialPositions(Gram Key);
    Gram PrefixEnd(Gram Key, size_t PrefixCharacters);
    void Tokenize(QStringView Normalized, std::vector<Occurrence>& Output);
}
