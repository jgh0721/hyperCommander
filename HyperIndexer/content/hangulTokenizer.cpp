#include "stdafx.h"
#include "hangulTokenizer.hpp"
#include <array>
#include <QList>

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
        using Emit = int(*)(void*, int, const char*, int, int, int);
        int Tokenize(Fts5Tokenizer*, void* Target, int Flags, const char* Input, int Size, Emit Write)
        {
            const auto Text = QString::fromUtf8(Input, Size).toStdU32String();
            const qsizetype Count = qsizetype(Text.size());
            if (Count == 0) return SQLITE_OK;
            QList<int> Offsets;
            Offsets.reserve(Count + 1);
            int Offset = 0;
            for (const auto C : Text) {
                Offsets.append(Offset);
                Offset += C < 0x80 ? 1 : C < 0x800 ? 2 : C < 0x10000 ? 3 : 4;
            }
            if (Offset != Size) return SQLITE_ERROR;
            Offsets.append(Size);
            const auto Token = [&](const char32_t* Chars, int N, qsizetype From, qsizetype To, bool Synonym) {
                const auto Bytes = QString::fromUcs4(Chars, N).toUtf8();
                return Write(Target, Synonym ? FTS5_TOKEN_COLOCATED : 0, Bytes.constData(), int(Bytes.size()), Offsets[From], Offsets[To]);
            };
            const bool Query = Flags & FTS5_TOKENIZE_QUERY;
            const bool WithInitial = Query && std::any_of(Text.begin(), Text.end(), Jamo);
            int Rc = SQLITE_OK;
            if (!Query && Count >= 2 && Syllable(Text.front())) {
                const char32_t Start[]{U' ', Initial(Text[0]), Initial(Text[1])};
                Rc = Token(Start, 3, 0, 2, false);
            }
            for (qsizetype I = 0; I < Count && Rc == SQLITE_OK; ++I) {
                const int Width = int(std::min<qsizetype>(3, Count - I));
                if (Query && I && Width < 3) break;
                const auto* Source = Text.data() + I;
                std::array<char32_t, 3> Cho{};
                std::transform(Source, Source + Width, Cho.begin(), BoundaryInitial);
                if (Query) {
                    Rc = Token(WithInitial ? Cho.data() : Source, Width, I, I + Width, false);
                    continue;
                }
                Rc = Token(Source, Width, I, I + Width, false);
                if (Rc == SQLITE_OK && !std::equal(Source, Source + Width, Cho.begin()))
                    Rc = Token(Cho.data(), Width, I, I + Width, true);
                if (Width == 3 && Rc == SQLITE_OK && (Syllable(Source[0]) || Syllable(Source[1]) || Jamo(Source[0]) || Jamo(Source[1]))) {
                    Rc = Token(Source, 2, I, I + 2, true);
                    if (Rc == SQLITE_OK && (Source[0] != Cho[0] || Source[1] != Cho[1])) Rc = Token(Cho.data(), 2, I, I + 2, true);
                }
            }
            if (!Query && Rc == SQLITE_OK && Count >= 2 && Syllable(Text.back())) {
                const char32_t End[]{Initial(Text[Count - 2]), Initial(Text.back()), U' '};
                Rc = Token(End, 3, Count - 2, Count, false);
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
