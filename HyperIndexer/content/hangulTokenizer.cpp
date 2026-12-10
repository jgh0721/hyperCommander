#include "stdafx.h"
#include "hangulTokenizer.hpp"
#include <array>
#include <QByteArrayView>

namespace hc::index
{
    namespace
    {
        constexpr char32_t Initials[] = U"ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎ";
        bool Syllable(char32_t C) { return C >= 0xac00 && C <= 0xd7a3; }
        bool Jamo(char32_t C) { return C >= 0x3131 && C <= 0x314e; }
        char32_t Initial(char32_t C)
        {
            if (Syllable(C)) return Initials[(C - 0xac00) / 588];
            if (C >= 0x1100 && C <= 0x1112) return Initials[C - 0x1100];
            return C;
        }
        char32_t BoundaryInitial(char32_t C)
        {
            return QChar::isSpace(C) || QChar::isPunct(C) ? U' ' : Initial(C);
        }
        struct Character
        {
            char32_t value_ = 0, initial_ = 0;
            int offset_ = 0;
        };

        char32_t Decode(const char* Input, int& Offset)
        {
            const auto Lead = static_cast<unsigned char>(Input[Offset++]);
            if (Lead < 0x80) return Lead;
            const int Extra = Lead < 0xe0 ? 1 : Lead < 0xf0 ? 2 : 3;
            char32_t Value = Lead & (0x7f >> (Extra + 1));
            for (int I = 0; I < Extra; ++I)
                Value = (Value << 6) | (static_cast<unsigned char>(Input[Offset++]) & 0x3f);
            return Value;
        }

        char* Encode(char* Out, char32_t Value)
        {
            if (Value >= 0x10000) {
                *Out++ = char(0xf0 | (Value >> 18));
                *Out++ = char(0x80 | ((Value >> 12) & 0x3f));
            } else if (Value >= 0x800) {
                *Out++ = char(0xe0 | (Value >> 12));
            } else if (Value >= 0x80) {
                *Out++ = char(0xc0 | (Value >> 6));
            }
            if (Value >= 0x800) *Out++ = char(0x80 | ((Value >> 6) & 0x3f));
            *Out++ = char(Value < 0x80 ? Value : 0x80 | (Value & 0x3f));
            return Out;
        }

        using Emit = int(*)(void*, int, const char*, int, int, int);
        int Tokenize(Fts5Tokenizer*, void* Target, int Flags, const char* Input, int Size, Emit Write)
        {
            if (!Size) return SQLITE_OK;
            if (!QByteArrayView(Input, Size).isValidUtf8()) return SQLITE_ERROR;
            const bool Query = Flags & FTS5_TOKENIZE_QUERY;
            bool WithInitial = false;
            if (Query) {
                for (int Offset = 0; Offset < Size && !WithInitial;)
                    WithInitial = Jamo(Decode(Input, Offset));
            }
            const auto Token = [&](const char32_t* Chars, int Count, int From, int To, bool Synonym) {
                char Bytes[12];
                auto* End = Bytes;
                for (int I = 0; I < Count; ++I) End = Encode(End, Chars[I]);
                return Write(Target, Synonym ? FTS5_TOKEN_COLOCATED : 0, Bytes, int(End - Bytes), From, To);
            };
            const auto Read = [&](int& Offset) -> Character {
                if (Offset == Size) return {0, 0, Size};
                const int Start = Offset;
                const auto Value = Decode(Input, Offset);
                return {Value, BoundaryInitial(Value), Start};
            };
            int Next = 0;
            std::array<Character, 3> Window{Read(Next), Read(Next), Read(Next)};
            int Rc = SQLITE_OK;
            if (!Query && Window[1].offset_ < Size && Syllable(Window[0].value_)) {
                const char32_t Start[]{U' ', Initial(Window[0].value_), Initial(Window[1].value_)};
                Rc = Token(Start, 3, 0, Window[2].offset_, false);
            }
            Character Previous;
            while (Window[0].offset_ < Size && Rc == SQLITE_OK) {
                const int Width = Window[2].offset_ < Size ? 3 : Window[1].offset_ < Size ? 2 : 1;
                const int From = Window[0].offset_;
                if (Query && From && Width < 3) break;
                const char32_t Cho[]{Window[0].initial_, Window[1].initial_, Window[2].initial_};
                const auto Original = [&](int End, bool Synonym) {
                    return Write(Target, Synonym ? FTS5_TOKEN_COLOCATED : 0, Input + From, End - From, From, End);
                };
                Rc = WithInitial ? Token(Cho, Width, From, Next, false) : Original(Next, false);
                if (!Query && Rc == SQLITE_OK) {
                    if (Window[0].value_ != Cho[0] || (Width >= 2 && Window[1].value_ != Cho[1])
                        || (Width == 3 && Window[2].value_ != Cho[2]))
                        Rc = Token(Cho, Width, From, Next, true);
                    const auto First = Window[0].value_, Second = Window[1].value_;
                    if (Width == 3 && Rc == SQLITE_OK && (Syllable(First) || Syllable(Second) || Jamo(First) || Jamo(Second))) {
                        const int End = Window[2].offset_;
                        Rc = Original(End, true);
                        if (Rc == SQLITE_OK && (First != Cho[0] || Second != Cho[1])) Rc = Token(Cho, 2, From, End, true);
                    }
                    if (Width == 1 && From && Rc == SQLITE_OK && Syllable(First)) {
                        const char32_t End[]{Initial(Previous.value_), Initial(First), U' '};
                        Rc = Token(End, 3, Previous.offset_, Size, false);
                    }
                }
                Previous = Window[0];
                Window = {Window[1], Window[2], Read(Next)};
            }
            return Rc;
        }
    }
    bool RegisterHangulTokenizer(sqlite3* Database)
    {
        fts5_api* Api = nullptr;
        sqlite3_stmt* Stmt = nullptr;
        if (sqlite3_prepare_v2(Database, "SELECT fts5(?1)", -1, &Stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_pointer(Stmt, 1, &Api, "fts5_api_ptr", nullptr);
        sqlite3_step(Stmt);
        sqlite3_finalize(Stmt);
        static int Stateless = 0;
        fts5_tokenizer Tokenizer{
            [](void*, const char**, int, Fts5Tokenizer** Out) { *Out = reinterpret_cast<Fts5Tokenizer*>(&Stateless); return SQLITE_OK; },
            [](Fts5Tokenizer*) {}, Tokenize
        };
        return Api && Api->xCreateTokenizer(Api, "hcko1", nullptr, &Tokenizer, nullptr) == SQLITE_OK;
    }
}
