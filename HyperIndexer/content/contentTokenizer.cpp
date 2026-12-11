#include "stdafx.h"
#include "contentTokenizer.hpp"

/// 고유 라이브러리
#include "UniqueLibs/koreanSearchPattern.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <algorithm>
#include <array>
#include <limits>

namespace hc::index::content
{
    namespace
    {
        constexpr char32_t Initials[] = U"ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎ";

        template<typename CharacterAt>
        void tokenizeAscii(qsizetype Size, CharacterAt At, std::vector<Occurrence>& Output)
        {
            for (qsizetype I = 0; I < Size; ++I) {
                const auto Remaining = Size - I;
                const auto A = Gram(At(I)) + 1;
                const auto B = Remaining >= 2 ? Gram(At(I + 1)) + 1 : 0;
                const auto C = Remaining >= 3 ? Gram(At(I + 2)) + 1 : 0;
                const auto Mask = uint16_t(1u << (I & 7))
                    | (Remaining > 3 ? NextCharacterBit(At(I + 3)) : uint16_t{});
                Output.push_back({(A << 42) | (B << 21) | C, uint32_t(I), uint16_t(Mask)});
            }
        }

        void tokenizeUnicode(std::span<const CodePoint> Points, std::vector<Occurrence>& Output)
        {
            for (size_t I = 0; I < Points.size(); ++I) {
                const auto Window = Points.subspan(I, std::min<size_t>(3, Points.size() - I));
                const auto Emit = [&](size_t Width) {
                    const auto Text = Window.first(Width);
                    const bool Next = I + Width < Points.size();
                    const auto PositionBit = uint16_t(1u << (I & 7));
                    const auto Mask = PositionBit | (Next ? NextCharacterBit(Points[I + Width]) : uint16_t{});
                    Output.push_back({MakeGram(Text), uint32_t(I), uint16_t(Mask)});
                    std::array<CodePoint, 3> Converted{};
                    std::transform(Text.begin(), Text.end(), Converted.begin(), InitialOf);
                    if (std::none_of(Converted.begin(), Converted.begin() + Width, IsInitial)) return;
                    const auto InitialMask = PositionBit
                        | (Next ? NextCharacterBit(InitialOf(Points[I + Width])) : uint16_t{});
                    // 초성으로만 적힌 문서도 위치를 써야 같은 질의를 본문 해제 없이 확인할 수 있다.
                    Output.push_back({MakeGram(std::span(Converted).first(Width), true), uint32_t(I), uint16_t(InitialMask)});
                };
                Emit(Window.size());
                // 두 한글 글자는 사전의 단일 키로 찾고, 다른 두 글자 조합은 접두 범위를 읽는다.
                if (Window.size() == 3 && IsHangul(Window[0]) && IsHangul(Window[1])) Emit(2);
            }
        }
    }

    bool IsHangul(char32_t Character)
    {
        return (Character >= 0xac00 && Character <= 0xd7a3)
            || (Character >= 0x3131 && Character <= 0x318e)
            || (Character >= 0x1100 && Character <= 0x11ff);
    }

    bool IsInitial(char32_t Character)
    {
        return Character <= 0xffff && quickfind::ChoseongIndex(QChar(ushort(Character))) >= 0;
    }

    char32_t InitialOf(char32_t Character)
    {
        return Character >= 0xac00 && Character <= 0xd7a3 ? Initials[(Character - 0xac00) / 588] : Character;
    }

    uint16_t NextCharacterBit(char32_t Character)
    {
        const auto Hash = uint32_t(Character) * 0x9e3779b9u;
        return uint16_t(1u << (8 + (Hash >> 29)));
    }

    Gram MakeGram(std::span<const CodePoint> Characters, bool Initial)
    {
        Q_ASSERT(!Characters.empty() && Characters.size() <= 3);
        Gram Key = Initial ? InitialGram : 0;
        for (size_t I = 0; I < Characters.size(); ++I)
            Key |= (Gram(Characters[I]) + 1) << ((2 - I) * CodePointBits);
        return Key;
    }

    Gram PrefixEnd(Gram Key, size_t PrefixCharacters)
    {
        Q_ASSERT(PrefixCharacters > 0 && PrefixCharacters <= 3);
        return Key + (Gram{1} << ((3 - PrefixCharacters) * CodePointBits));
    }

    bool HasInitialPositions(Gram Key)
    {
        // 1~2글자 질의는 키 하나 또는 접두 범위만으로 정확하다. 인접 검사에는 초성 3-gram 위치만 쓴다.
        constexpr auto ThirdCharacter = (Gram{1} << CodePointBits) - 1;
        return (Key & InitialGram) && (Key & ThirdCharacter);
    }

    void Tokenize(QStringView Normalized, std::vector<Occurrence>& Output)
    {
        Output.clear();
        if (Normalized.isEmpty() || quint64(Normalized.size()) > std::numeric_limits<uint32_t>::max()) return;
        Output.reserve(size_t(Normalized.size()));
        const auto Bytes = Normalized.toUtf8();
        if (std::none_of(Bytes.begin(), Bytes.end(), [](char Byte) { return static_cast<unsigned char>(Byte) & 0x80; })) {
            tokenizeAscii(Bytes.size(), [&](qsizetype At) { return static_cast<unsigned char>(Bytes.at(At)); }, Output);
            return;
        }
        // QStringView의 UTF-16에서 쌍을 결합한 코드포인트 번호를 마스크와 cpos 양쪽에 쓴다.
        const auto Points = Normalized.toUcs4();
        tokenizeUnicode({Points.constData(), size_t(Points.size())}, Output);
    }
}
