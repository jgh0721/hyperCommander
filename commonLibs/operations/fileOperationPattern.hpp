#pragma once
#include <string>

namespace hc::operations::pattern
{
    inline std::u32string Scalars(const std::string& Text)
    {
        std::u32string Result;
        for (std::size_t I = 0; I < Text.size();) {
            const auto First = static_cast<unsigned char>(Text[I++]); char32_t Value = First;
            int More = First < 0x80 ? 0 : First < 0xe0 ? 1 : First < 0xf0 ? 2 : 3;
            if (More) Value &= (1u << (6 - More)) - 1;
            while (More-- && I < Text.size()) Value = (Value << 6) | (static_cast<unsigned char>(Text[I++]) & 63);
            if (Value >= U'A' && Value <= U'Z') Value += U'a' - U'A';
            Result += Value;
        }
        return Result;
    }
    inline bool Matches(const std::string& Name, const std::string& Patterns)
    {
        if (Patterns == "*" || Patterns == "*.*") return true;
        const auto Text = Scalars(Name);
        for (std::size_t Begin = 0; Begin < Patterns.size();) {
            const auto End = Patterns.find(';', Begin);
            auto Part = Patterns.substr(Begin, End == std::string::npos ? End : End - Begin);
            const auto First = Part.find_first_not_of(' '), Last = Part.find_last_not_of(' ');
            Part = First == std::string::npos ? "" : Part.substr(First, Last - First + 1);
            const auto Mask = Scalars(Part == "*.*" ? "*" : Part);
            std::size_t N = 0, M = 0, Star = std::u32string::npos, Retry = 0;
            while (N < Text.size()) {
                if (M < Mask.size() && (Mask[M] == U'?' || Mask[M] == Text[N])) { ++M; ++N; }
                else if (M < Mask.size() && Mask[M] == U'*') { Star = M++; Retry = N; }
                else if (Star != std::u32string::npos) { M = Star + 1; N = ++Retry; }
                else break;
            }
            while (M < Mask.size() && Mask[M] == U'*') ++M;
            if (N == Text.size() && M == Mask.size()) return true;
            if (End == std::string::npos) break;
            Begin = End + 1;
        }
        return false;
    }
}
