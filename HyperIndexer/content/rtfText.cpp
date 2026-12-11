#include "stdafx.h"
#include "legacyOffice.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtCore/qt_windows.h>
#include <algorithm>
#include <map>
#include <vector>

namespace hc::index::content
{
    namespace
    {
        // \fcharset → Windows 코드 페이지(RTF 1.9.1 \fcharset 표).
        UINT CharsetPage(int Charset, UINT Default)
        {
            switch (Charset) {
            case 0: return 1252;
            case 77: return 10000;
            case 128: return 932;
            case 129: return 949;
            case 130: return 1361;
            case 134: return 936;
            case 136: return 950;
            case 161: return 1253;
            case 162: return 1254;
            case 163: return 1258;
            case 177: return 1255;
            case 178: return 1256;
            case 186: return 1257;
            case 204: return 1251;
            case 222: return 874;
            case 238: return 1250;
            case 255: return 437;
            default: return Default;
            }
        }

        bool Letter(char C) { return (C >= 'a' && C <= 'z') || (C >= 'A' && C <= 'Z'); }
        int Hex(char C)
        {
            if (C >= '0' && C <= '9') return C - '0';
            if (C >= 'a' && C <= 'f') return C - 'a' + 10;
            if (C >= 'A' && C <= 'F') return C - 'A' + 10;
            return -1;
        }

        // 본문이 아닌 대상(destination). 그룹째 건너뛴다. fldinst는 필드 명령, fldrslt(결과)는 남긴다.
        bool SkippedDestination(QByteArrayView Word)
        {
            static constexpr QByteArrayView Names[]{
                "colortbl", "stylesheet", "info", "pict", "object", "objdata", "fldinst", "themedata", "colorschememapping",
                "datastore", "latentstyles", "listtable", "listoverridetable", "rsidtbl", "generator", "xmlnstbl", "revtbl",
                "filetbl", "userprops", "nonshppict", "listtext", "pntext", "pntxta", "pntxtb", "xe", "tc", "atnid", "atnauthor",
                "bkmkstart", "bkmkend", "docvar", "template", "pgdsctbl", "mmathPr", "wgrffmtfilter", "passwordhash",
            };
            return std::find(std::begin(Names), std::end(Names), Word) != std::end(Names);
        }
    }

    ExtractFailure ExtractRtfText(QByteArrayView Bytes, TextSink& Sink, QString& Reason)
    {
        if (!Bytes.trimmed().startsWith("{\\rtf")) {
            Reason = QStringLiteral("rtf-header");
            return ExtractFailure::Corrupt;
        }
        struct State
        {
            bool skip_ = false;     // 이 그룹의 글자는 본문이 아니다
            bool fonts_ = false;    // \fonttbl 안: \f·\fcharset으로 글꼴 코드 페이지를 모은다
            int font_ = -1;
            int unicodeSkip_ = 1;   // \ucN: \uN 뒤에서 건너뛸 대체 글자 수
        };
        // 그룹 깊이는 4,096까지만 상태를 쌓고, 그 너머는 깊이만 센다(악성 입력이 스택을 키우지 못하게).
        std::vector<State> Stack;
        qsizetype Overflow = 0;
        State Current;
        std::map<int, UINT> FontPages;
        UINT DefaultPage = 1252;
        int DefaultFont = -1, DefiningFont = -1, SkipChars = 0;
        QByteArray Pending;
        UINT PendingPage = 0;
        const auto PageNow = [&] {
            const auto Font = Current.font_ >= 0 ? Current.font_ : DefaultFont;
            const auto It = FontPages.find(Font);
            return It != FontPages.end() && It->second ? It->second : DefaultPage;
        };
        // \'hh 바이트는 모아서 한 번에 바꾼다(CP949 같은 2바이트 코드 페이지).
        const auto Flush = [&] {
            if (Pending.isEmpty()) return;
            const auto Convert = [&](UINT Page, std::wstring& Out) {
                const int Need = MultiByteToWideChar(Page, 0, Pending.constData(), int(Pending.size()), nullptr, 0);
                if (Need <= 0) return false;
                Out.resize(size_t(Need));
                return MultiByteToWideChar(Page, 0, Pending.constData(), int(Pending.size()), Out.data(), Need) == Need;
            };
            std::wstring Text;
            if (Convert(PendingPage, Text) || Convert(1252, Text)) Sink.Append(QStringView(reinterpret_cast<const char16_t*>(Text.data()), qsizetype(Text.size())));
            Pending.clear();
        };
        const auto Byte = [&](quint8 Value) {
            if (SkipChars) {
                --SkipChars;
                return;
            }
            if (Current.skip_) return;
            const auto Page = PageNow();
            if (!Pending.isEmpty() && Page != PendingPage) Flush();
            PendingPage = Page;
            Pending.append(char(Value));
        };
        const auto Unit = [&](char16_t Value) {
            Flush();
            if (!Current.skip_) Sink.Append(Value);
        };
        const auto Break = [&] {
            Flush();
            if (!Current.skip_) Sink.LineBreak();
        };

        const auto* Data = Bytes.data();
        const auto Size = Bytes.size();
        qsizetype At = 0;
        while (At < Size && !Sink.Full()) {
            const char C = Data[At];
            if (C == '{') {
                Flush();
                if (Overflow || Stack.size() >= 4096) ++Overflow;
                else Stack.push_back(Current);
                ++At;
                continue;
            }
            if (C == '}') {
                Flush();
                if (Overflow) --Overflow;
                else if (!Stack.empty()) {
                    Current = Stack.back();
                    Stack.pop_back();
                }
                ++At;
                continue;
            }
            if (C == '\r' || C == '\n') {
                ++At;
                continue;
            }
            if (C != '\\') {
                ++At;
                if (Current.fonts_ && C == ';') DefiningFont = -1;
                if (quint8(C) >= 0x80) Byte(quint8(C));
                else if (SkipChars) --SkipChars;
                else Unit(char16_t(quint8(C)));
                continue;
            }
            if (At + 1 >= Size) break;
            const char Next = Data[At + 1];
            if (Next == '\'') {
                const int High = At + 2 < Size ? Hex(Data[At + 2]) : -1, Low = At + 3 < Size ? Hex(Data[At + 3]) : -1;
                At += 4;
                if (High >= 0 && Low >= 0) Byte(quint8(High * 16 + Low));
                continue;
            }
            if (!Letter(Next)) {
                At += 2;
                switch (Next) {
                case '\\': case '{': case '}': if (SkipChars) --SkipChars; else Unit(char16_t(Next)); break;
                case '~': Unit(u' '); break;            // 줄 안 나눔 공백
                case '_': Unit(u'-'); break;            // 줄 안 나눔 하이픈
                case '*': Current.skip_ = true; break;  // 무시해도 되는 대상: 모르는 것이므로 그룹째 건너뛴다
                case '\r': case '\n': Break(); break;   // 역슬래시 + 줄바꿈 = \par
                default: break;                         // \- 선택 하이픈 등
                }
                continue;
            }
            qsizetype End = At + 1;
            while (End < Size && Letter(Data[End]) && End - At <= 32) ++End;
            const QByteArrayView Word(Data + At + 1, End - At - 1);
            bool HasValue = false, Negative = false;
            qint64 Value = 0;
            if (End < Size && Data[End] == '-') {
                Negative = true;
                ++End;
            }
            for (int Digits = 0; End < Size && Data[End] >= '0' && Data[End] <= '9' && Digits < 10; ++End, ++Digits) {
                Value = Value * 10 + (Data[End] - '0');
                HasValue = true;
            }
            if (Negative) Value = -Value;
            if (End < Size && Data[End] == ' ') ++End;
            At = End;
            if (Word == "bin") {
                // 이진 자료: 길이만큼 그대로 건너뛴다.
                At += qsizetype(std::clamp<qint64>(Value, 0, Size - At));
                continue;
            }
            if (Word == "fonttbl") {
                Current.skip_ = true;
                Current.fonts_ = true;
                continue;
            }
            if (SkippedDestination(Word)) {
                Current.skip_ = true;
                continue;
            }
            if (Word == "f" && HasValue) {
                if (Current.fonts_) DefiningFont = int(Value);
                else Current.font_ = int(Value);
                continue;
            }
            if ((Word == "fcharset" || Word == "cpg") && HasValue && Current.fonts_ && DefiningFont >= 0) {
                FontPages[DefiningFont] = Word == "cpg" ? UINT(Value) : CharsetPage(int(Value), 0);
                continue;
            }
            if (Word == "ansicpg" && HasValue && Value > 0 && IsValidCodePage(UINT(Value))) DefaultPage = UINT(Value);
            else if (Word == "deff" && HasValue) DefaultFont = int(Value);
            else if (Word == "uc" && HasValue) Current.unicodeSkip_ = int(std::clamp<qint64>(Value, 0, 8));
            else if (Word == "u" && HasValue) {
                Unit(char16_t(Value < 0 ? Value + 65536 : Value));
                SkipChars = Current.unicodeSkip_;
            } else if (Word == "par" || Word == "line" || Word == "sect" || Word == "page" || Word == "row" || Word == "softline") Break();
            else if (Word == "tab" || Word == "cell") Unit(u'\t');
            else if (Word == "emdash") Unit(u'\x2014');
            else if (Word == "endash") Unit(u'\x2013');
            else if (Word == "bullet") Unit(u'\x2022');
            else if (Word == "lquote") Unit(u'\x2018');
            else if (Word == "rquote") Unit(u'\x2019');
            else if (Word == "ldblquote") Unit(u'\x201C');
            else if (Word == "rdblquote") Unit(u'\x201D');
            else if (Word == "emspace" || Word == "enspace" || Word == "qmspace") Unit(u' ');
        }
        Flush();
        return ExtractFailure::None;
    }
}
