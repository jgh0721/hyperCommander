// Ported from MultiRoot-reST-CPP; see HyperEditor/src/thirdparty/scintilla-qt/LICENSE.txt.

#include <QApplication>
#include <QByteArray>
#include <QElapsedTimer>
#include <QFontDatabase>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDropEvent>
#include <QInputMethodEvent>
#include <QStringList>
#include <QTest>

#include <ScintillaEditBase.h>
#include <Scintilla.h>
#include <PlatQt.h>

#include "thirdparty/scintilla-qt/FileBackedScrapStack.h"
#include "thirdparty/scintilla-qt/PlatQtMetrics.hpp"
#if defined(_M_X64) && !defined(_M_ARM64EC)
#include "thirdparty/scintilla-qt/LineEndScan.hpp"
#include "thirdparty/scintilla-qt/BraceScan.hpp"
#include "thirdparty/scintilla-qt/ReverseSearch.hpp"
#include "thirdparty/scintilla-qt/AsciiPositions.hpp"
#endif
#include "thirdparty/scintilla-qt/PlatQtTextRendering.hpp"
#include "../../UniqueLibs/bundledFonts.hpp"
#include <QScopeGuard>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// 캐시 모드를 넓혔을 때 메모리를 얼마나 더 먹는지 보려면 프로세스 작업 집합을
// 읽어야 한다. Qt 에는 대응물이 없다.
#include <windows.h>
#include <psapi.h>

/// 폭 측정(`Surface::MeasureWidths`) 비용을 재는 계측 하네스.
///
/// `PlatQt.cpp` 의 `SurfaceImpl::MeasureWidths` 는 문자마다 `QTextLine::cursorToX`
/// 를 부른다. 그 함수는 **매 호출이 줄 시작부터 advance 를 다시 누적**하므로
/// (qtextlayout.cpp 의 prefix 합산 루프에 캐시도 증분 상태도 없다) 줄 길이에 대해
/// O(n^2) 이다. 별도 실측에서 2000줄 폭 측정 104ms 중 shaping 은 43ms 뿐이고
/// 나머지 61ms 가 이 루프였다.
///
/// 이 비용이 화면 밖까지 번지는 이유는 **자동 줄바꿈이 기본으로 켜져 있기**
/// 때문이다(`ScintillaEditorSettings.hpp` 의 `wrapMode = WrapChar`). wrap 이 켜지면
/// `Editor::WrapBlock` 이 문서 전 줄에 `LayoutLine` 을 돌린다.
///
/// 여기서는 그 전체 wrap 패스를 재서, 개선 전후를 같은 잣대로 비교할 수 있게
/// 한다. 벽시계 값이라 CI 에서 단언하지 않는다 — `MRST_PERF` 를 준 사람만 돌린다.
class ScintillaTextMetricsTest : public QObject
{
    Q_OBJECT

private slots:
    void lineEndMasksMatchScalar();
    void bulkInsertionLineStarts();
    void scrapStackMatchesOneString_data();
    void scrapStackMatchesOneString();
    void undoAcrossFileBlocks();
    void singleDeleteUndoCost();
    void largeDeleteUndoMemory();
    void textLimitsRefuseCopyAndCut();
    void textLimitsRefusePasteAndDrop();
    void braceMasksMatchScalar();
    void braceMatchAcrossGap();
    void reverseLiteralAcrossGap();
    void reverseLiteralKernels();
    void asciiPositionsMatchScalar();
    void wholeSelectionIndentBeyondSample();
    void measuredRunCacheExact();
    void monospaceWidthsAreMeasuredOnDemand();
    void measuredRunCacheBounded();
    void measuredRunCacheFontRefresh();
    void hiddenUnwrapUsesCurrentMode();
    void longMixedLineKeepsUnchangedMeasurements();
    void longMixedLineMatchesQtPositions();
    void longStyledAsciiCaretPositions();
    void                                screenLineEnd_data();
    void                                screenLineEnd();
    void                                rectangularMultiCaret_data();
    void                                rectangularMultiCaret();
    void                                positionsAgreeAcrossPaths();
    void                                fullWrapCost();
    void                                layoutCacheModeCost();
    void                                textMaskPreservesEditing();
    void                                textMaskCacheAndClipping();
    void                                textMaskCompositionAndScroll_data();
    void                                textMaskCompositionAndScroll();
    void                                textMaskCacheEviction();
    void                                backgroundFillsCoverDevicePixels_data();
    void                                backgroundFillsCoverDevicePixels();
};

void ScintillaTextMetricsTest::lineEndMasksMatchScalar()
{
#if defined(_M_X64) && !defined(_M_ARM64EC)
    using namespace hc::scintilla;
    const bool HasAvx2 = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE);
    QVERIFY(SelectLineEndMask() == (HasAvx2 ? LineEndMaskAvx2 : LineEndMaskSse2));
    const auto Check = [HasAvx2](const char* Data) {
        std::uint64_t Expected = 0;
        for (unsigned I = 0; I < 64; ++I)
            if (Data[I] == '\n' || (Data[I] == '\r' && Data[I + 1] != '\n'))
                Expected |= std::uint64_t{1} << I;
        QCOMPARE(LineEndMaskSse2(Data), Expected);
        if (HasAvx2) QCOMPARE(LineEndMaskAvx2(Data), Expected);
    };
    QByteArray Buffer(136, 'x');
    for (int I = 0; I < 64; ++I) {
        Buffer.replace(I + 3, 3, "\r\r\n");
        Check(Buffer.constData() + 3);
        Buffer.replace(I + 3, 3, "xxx");
    }
    for (const char Ch : {'\r', '\n'}) { Buffer.fill(Ch); Check(Buffer.constData() + 7); }
#else
    QSKIP("x64 SIMD kernels");
#endif
}

void ScintillaTextMetricsTest::asciiPositionsMatchScalar()
{
#if defined(_M_X64) && !defined(_M_ARM64EC)
    using namespace hc::scintilla;
    QByteArray TextBytes(80, 'A');
    std::array<unsigned char, 80> Styles{};
    for (int Split = 0; Split < 80; ++Split) {
        Styles[Split] = 1;
        QCOMPARE(GraphicStyleRun(TextBytes.constData(), Styles.data(), 0, 80), Split / 16 * 16);
        Styles[Split] = 0;
        for (unsigned char Ch : {9, 127, 128, 255}) {
            TextBytes[Split] = static_cast<char>(Ch);
            QCOMPARE(GraphicStyleRun(TextBytes.constData(), Styles.data(), 0, 80), Split / 16 * 16);
        }
        TextBytes[Split] = ' ';
        QVERIFY(IsGraphicAscii(std::string_view(TextBytes.constData(), 80)));
        QVERIFY(!IsGraphicAscii(std::string_view(TextBytes.constData(), 80), false));
        TextBytes[Split] = 'A';
    }

    for (const auto Measure : {MeasureAsciiPositionsSse2, MeasureAsciiPositionsAvx2, MeasureAsciiPositions}) {
        if (Measure == MeasureAsciiPositionsAvx2 && !IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)) continue;
        for (const int Length : {0, 1, 15, 16, 17, 31, 32, 33, 63, 64, 65, 8193}) {
            QByteArray Storage(Length + 1, ' ');
            auto* Data = Storage.data() + 1;
            for (int I = 0; I < Length; ++I) Data[I] = static_cast<char>(0x20 + I % 95);
            std::vector<double> Positions(Length + 2, -1.);
            const std::string_view Text(Data, Length);
            QVERIFY(Measure(Text, 9.37, Positions.data() + 1));
            QCOMPARE(Positions.front(), -1.);
            QCOMPARE(Positions.back(), -1.);
            for (int I = 0; I < Length; ++I) QCOMPARE(Positions[I + 1], 9.37 * (I + 1));
            const auto Expected = Positions;
            for (const int At : {0, 15, 16, 31, 32, Length - 1}) {
                if (At < 0 || At >= Length) continue;
                const char Original = Data[At];
                for (const int Byte : {0, 9, 31, 127, 128, 255}) {
                    Data[At] = static_cast<char>(Byte);
                    QVERIFY(!Measure(Text, 3., Positions.data() + 1));
                    QVERIFY(Positions == Expected);
                }
                Data[At] = Original;
            }
        }
    }
#else
    QSKIP("x64 SIMD kernels");
#endif
}

void ScintillaTextMetricsTest::wholeSelectionIndentBeyondSample()
{
    ScintillaEditBase Editor;
    Editor.send(SCI_SETUSETABS, 0);
    Editor.send(SCI_SETINDENT, 4);
    const auto Original = QByteArray("x\r\n").repeated(9999) + "last";
    const auto Indented = QByteArray("    x\r\n").repeated(9999) + "    last";
    Editor.sends(SCI_SETTEXT, 0, Original.constData());
    const auto Contents = [&] {
        QByteArray Bytes(Editor.send(SCI_GETLENGTH) + 1, Qt::Uninitialized);
        Editor.send(SCI_GETTEXT, Bytes.size(), reinterpret_cast<sptr_t>(Bytes.data()));
        Bytes.chop(1);
        return Bytes;
    };
    QTest::keyClick(&Editor, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(&Editor, Qt::Key_Tab);
    QCOMPARE(Contents(), Indented);
    QTest::keyClick(&Editor, Qt::Key_Backtab, Qt::ShiftModifier);
    QCOMPARE(Contents(), Original);
}

void ScintillaTextMetricsTest::braceMasksMatchScalar()
{
#if defined(_M_X64) && !defined(_M_ARM64EC)
    using namespace hc::scintilla;
    const bool HasAvx2 = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE);
    QVERIFY(SelectBraceMask() == (HasAvx2 ? BraceMaskAvx2 : BraceMaskSse2));
    QByteArray Text(96, 'x');
    for (int I = 0; I < Text.size(); ++I)
        Text[I] = I % 5 == 0 ? '{' : I % 3 == 0 ? '}' : 'x';
    for (int Start = 0; Start < 64; ++Start) {
        const auto* Data = Text.constData() + Start;
        std::uint32_t Expected = 0;
        for (unsigned Bit = 0; Bit < 32; ++Bit)
            if (Data[Bit] == '{' || Data[Bit] == '}') Expected |= std::uint32_t{1} << Bit;
        QCOMPARE(BraceMaskSse2(Data, '{', '}'), Expected);
        if (HasAvx2) QCOMPARE(BraceMaskAvx2(Data, '{', '}'), Expected);
    }
#else
    QSKIP("x64 SIMD kernels");
#endif
}

void ScintillaTextMetricsTest::reverseLiteralAcrossGap()
{
    ScintillaEditBase Editor;
    Editor.send(SCI_SETCODEPAGE, SC_CP_UTF8);
    const QByteArray Needle = QStringLiteral("한글").toUtf8();
    const auto Text = QByteArray(62, ' ') + Needle + " " + Needle + "x";
    const auto Find = [&](int End, int Begin, int Flags) {
        Editor.send(SCI_SETSEARCHFLAGS, Flags);
        Editor.send(SCI_SETTARGETRANGE, End, Begin);
        return Editor.sends(SCI_SEARCHINTARGET, Needle.size(), Needle.constData());
    };
    for (int Gap = 0; Gap <= Text.size(); ++Gap) {
        Editor.sends(SCI_SETTEXT, 0, Text.constData());
        Editor.sends(SCI_INSERTTEXT, Gap, "q");
        Editor.send(SCI_DELETERANGE, Gap, 1);
        QCOMPARE(Find(int(Text.size()), 0, SCFIND_MATCHCASE), 69);
        QCOMPARE(Find(int(Text.size()), 0, SCFIND_MATCHCASE | SCFIND_WHOLEWORD), 62);
        QCOMPARE(Find(68, 62, SCFIND_MATCHCASE), 62);
        QCOMPARE(Find(69, 68, SCFIND_MATCHCASE), -1);
    }
}

void ScintillaTextMetricsTest::reverseLiteralKernels()
{
#if defined(_M_X64) && !defined(_M_ARM64EC)
    using namespace hc::scintilla;
    const bool Bench = qEnvironmentVariableIsSet("HC_SEARCH_BENCH");
    const int Repeat = Bench ? 12 : 1;
    for (const auto& Needle : {QByteArray("needle"), QStringLiteral("설정").toUtf8()}) {
        for (const bool Present : {false, true}) {
            const QByteArray Unit = Needle[0] == 'n' ? QByteArray("network ") : QStringLiteral("서비스 ").toUtf8();
            const auto Chunk = Unit.repeated(32) + (Present ? Needle : Unit) + ' ';
            const auto Text = Chunk.repeated((Bench ? 1024 * 1024 : 2048) / Chunk.size() + 1);
            struct { const char* segment1; const char* segment2; size_t length1; } View{Text.data(), Text.data(), size_t(Text.size() / 2)};
            for (EndpointMask Kernel : {EndpointMask{}, EndpointMaskSse2, EndpointMaskAvx2}) {
                if (Kernel == EndpointMaskAvx2 && !IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)) continue;
                QElapsedTimer Clock;
                Clock.start();
                int Hits = 0;
                const auto Matches = [&](qsizetype At) { return std::memcmp(Text.constData() + At, Needle.constData(), Needle.size()) == 0; };
                for (int I = 0; I < Repeat; ++I) {
                    qsizetype End = Text.size();
                    while (End >= Needle.size()) {
                        qsizetype Found = -1;
                        if (Kernel) Found = FindPreviousLiteral(View, 0, End, std::string_view(Needle.constData(), Needle.size()), Kernel, Matches);
                        else {
                            for (auto At = End - Needle.size(); At >= 0; --At) {
                                if (Text[At] == Needle[0] && Matches(At)) { Found = At; break; }
                            }
                        }
                        if (Found < 0) break;
                        ++Hits;
                        End = Found;
                    }
                }
                const double Ms = Clock.nsecsElapsed() / (1e6 * Repeat);
                QCOMPARE(Hits, Repeat * Text.count(Needle));
                if (Bench) qInfo() << Needle.toHex() << Present << (Kernel == nullptr ? "scalar" : Kernel == EndpointMaskSse2 ? "SSE2" : "AVX2") << Ms << "ms";
            }
        }
    }
#else
    QSKIP("x64 SIMD kernels");
#endif
}

void ScintillaTextMetricsTest::braceMatchAcrossGap()
{
    ScintillaEditBase Editor;
    Editor.send(SCI_SETCODEPAGE, SC_CP_UTF8);
    for (const int Gap : {1, 31, 32, 33, 63, 64, 95, 126}) {
        QByteArray Text(129, 'x');
        Text[0] = '('; Text[31] = '('; Text[64] = ')'; Text[96] = ')'; Text[128] = ')';
        Text.replace(40, 3, QStringLiteral("한").toUtf8());
        Editor.sends(SCI_SETTEXT, 0, Text.constData());
        Editor.sends(SCI_INSERTTEXT, Gap, "q");
        Editor.send(SCI_DELETERANGE, Gap, 1);
        QCOMPARE(Editor.send(SCI_GETGAPPOSITION), Gap);
        // The close at 64 has a different lexer style and must not change nesting.
        Editor.send(SCI_STARTSTYLING, 0);
        Editor.send(SCI_SETSTYLING, 64, 1);
        Editor.send(SCI_SETSTYLING, 1, 2);
        Editor.send(SCI_SETSTYLING, 64, 1);
        QCOMPARE(Editor.send(SCI_BRACEMATCH, 0), 128);
        QCOMPARE(Editor.send(SCI_BRACEMATCH, 128), 0);
        QCOMPARE(Editor.send(SCI_BRACEMATCH, 31), 96);
        QCOMPARE(Editor.send(SCI_BRACEMATCH, 64), -1);
        QCOMPARE(Editor.send(SCI_BRACEMATCHNEXT, 0, 32), 96);
        QCOMPARE(Editor.send(SCI_BRACEMATCHNEXT, 128, 95), 31);
        QCOMPARE(Editor.send(SCI_BRACEMATCHNEXT, 0, Text.size()), -1);
        QCOMPARE(Editor.send(SCI_BRACEMATCHNEXT, 128, -1), -1);
    }
    // 0x7B is a valid Shift_JIS trail byte and also ASCII '{'.
    Editor.send(SCI_SETCODEPAGE, 932);
    const auto Dbcs = "{" + QByteArray(62, 'a') + QByteArray::fromHex("817b") + QByteArray(65, 'b') + "}";
    Editor.sends(SCI_SETTEXT, 0, Dbcs.constData());
    QCOMPARE(Editor.send(SCI_BRACEMATCH, 0), Dbcs.size() - 1);
    QCOMPARE(Editor.send(SCI_BRACEMATCH, Dbcs.size() - 1), 0);
}

void ScintillaTextMetricsTest::bulkInsertionLineStarts()
{
    ScintillaEditBase Editor;
    const auto Check = [&](const QByteArray& Text) {
        sptr_t Line = 0;
        QCOMPARE(Editor.send(SCI_POSITIONFROMLINE, Line++), 0);
        for (qsizetype I = 0; I < Text.size(); ++I) {
            if (Text[I] == '\r' && I + 1 < Text.size() && Text[I + 1] == '\n') ++I;
            else if (Text[I] != '\n' && Text[I] != '\r') continue;
            QCOMPARE(Editor.send(SCI_POSITIONFROMLINE, Line++), I + 1);
        }
        QCOMPARE(Editor.send(SCI_GETLINECOUNT), Line);
    };
    const QByteArray Original("before\r\nafter");
    for (const int Size : {63, 64, 65, 127, 128, 129, 257, 4097}) {
        for (const char Fill : {'x', '\n', '\r'}) {
            QByteArray Insert(Size, Fill);
            Insert.front() = '\n';
            for (int At = 15; At + 1 < Size; At += 16) {
                Insert[At] = '\r'; Insert[At + 1] = '\n';
            }
            Insert.back() = '\r';
            Editor.sends(SCI_SETTEXT, 0, Original.constData());
            Editor.send(SCI_EMPTYUNDOBUFFER);
            Editor.sends(SCI_INSERTTEXT, 7, Insert.constData());
            auto Expected = Original; Expected.insert(7, Insert);
            Check(Expected);
            Editor.send(SCI_UNDO); Check(Original);
            Editor.send(SCI_REDO); Check(Expected);
            if (QTest::currentTestFailed()) return;
        }
    }
}

namespace {
QByteArray Content(const ScintillaEditBase& Editor)
{
    const auto Length = Editor.send(SCI_GETLENGTH);
    return QByteArray(reinterpret_cast<const char*>(Editor.send(SCI_GETCHARACTERPOINTER)), Length);
}
QByteArray ContentHash(const ScintillaEditBase& Editor)
{
    const auto Length = Editor.send(SCI_GETLENGTH);
    return QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char*>(Editor.send(SCI_GETCHARACTERPOINTER)), Length),
        QCryptographicHash::Sha256);
}
quint64 PrivateBytes()
{
    PROCESS_MEMORY_COUNTERS_EX Memory{}; Memory.cb = sizeof(Memory);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&Memory), sizeof(Memory));
    return Memory.PrivateUsage;
}
}

void ScintillaTextMetricsTest::scrapStackMatchesOneString_data()
{
    QTest::addColumn<int>("Limit");
    QTest::newRow("a few bytes in memory") << 16;
    QTest::newRow("a page in memory") << 4096;
}
void ScintillaTextMetricsTest::scrapStackMatchesOneString()
{
    // Undo, redo and new changes after an undo, compared with the one string upstream keeps.
    QFETCH(int, Limit);
    Scintilla::Internal::ScrapStack Stack(Limit);
    std::string Model;
    std::vector<size_t> Lengths;
    size_t Done = 0, Position = 0, MostBlocks = 0;
    std::mt19937 Random(20261223);
    for (int Step = 0; Step < 6000; ++Step) {
        // Longer phases of undoing also leave whole blocks behind the current position.
        const auto Choice = Random() % (Step / 500 % 2 ? 6 : 4);
        if (Choice < 2) {
            std::string Text(Random() % 9 ? Random() % 8 : Random() % (Limit * 3), char('a' + Step % 26));
            Model.resize(Position); Lengths.resize(Done);
            const auto* Stored = Stack.Push(Text.data(), Text.size());
            QVERIFY(std::equal(Text.begin(), Text.end(), Stored));
            Model += Text; Lengths.push_back(Text.size()); ++Done; Position += Text.size();
            MostBlocks = std::max<size_t>(MostBlocks, Stack.Blocks());
        } else if (Choice != 3) {
            if (!Done) continue;
            const auto Length = Lengths[--Done];
            QVERIFY(!Length || !std::memcmp(Stack.TextBefore(Length), Model.data() + Position - Length, Length));
            Stack.MoveBack(Length); Position -= Length;
        } else {
            if (Done == Lengths.size()) continue;
            const auto Length = Lengths[Done++];
            QVERIFY(!Length || !std::memcmp(Stack.CurrentText(), Model.data() + Position, Length));
            Stack.MoveForward(Length); Position += Length;
        }
        if (Step % 100) continue;
        size_t At = 0;
        for (const auto Length : Lengths) {
            QVERIFY(!Length || !std::memcmp(Stack.TextAt(At), Model.data() + At, Length));
            At += Length;
        }
    }
    QVERIFY(MostBlocks > 1);
    Stack.Clear();
    QCOMPARE(Stack.Blocks(), size_t(0));
    QCOMPARE(std::string(Stack.Push("new", 3), 3), std::string("new"));
}

void ScintillaTextMetricsTest::undoAcrossFileBlocks()
{
    ScintillaEditBase Editor;
    QByteArray Part;
    while (Part.size() < 6 * 1024 * 1024) Part += "line " + QByteArray::number(Part.size()) + "\n";
    Editor.send(SCI_SETUNDOCOLLECTION, 0);
    for (int I = 0; I < 8; ++I) Editor.send(SCI_APPENDTEXT, Part.size(), reinterpret_cast<sptr_t>(Part.constData()));
    Editor.send(SCI_SETUNDOCOLLECTION, 1); Editor.send(SCI_EMPTYUNDOBUFFER);
    const auto Original = ContentHash(Editor);
    const auto Lines = Editor.send(SCI_GETLINECOUNT);
    // 48 MiB: the first pieces stay in memory, the others go to files.
    QList<QByteArray> States{Original};
    for (int I = 0; I < 7; ++I) { Editor.send(SCI_DELETERANGE, 1000 + I, Part.size()); States.append(ContentHash(Editor)); }
    Editor.send(SCI_DELETERANGE, 0, Editor.send(SCI_GETLENGTH)); States.append(ContentHash(Editor));
    for (int Round = 0; Round < 2; ++Round) {
        for (qsizetype I = States.size() - 2; I >= 0; --I) { Editor.send(SCI_UNDO); QCOMPARE(ContentHash(Editor), States[I]); }
        QVERIFY(!Editor.send(SCI_CANUNDO)); QCOMPARE(Editor.send(SCI_GETLINECOUNT), Lines);
        for (qsizetype I = 1; I < States.size(); ++I) { Editor.send(SCI_REDO); QCOMPARE(ContentHash(Editor), States[I]); }
        QVERIFY(!Editor.send(SCI_CANREDO));
    }
    // A new change drops the redo text that follows it.
    for (int I = 0; I < 6; ++I) Editor.send(SCI_UNDO);
    QCOMPARE(ContentHash(Editor), States[2]);
    Editor.send(SCI_DELETERANGE, 5, 3); QVERIFY(!Editor.send(SCI_CANREDO));
    for (int I = 0; I < 3; ++I) Editor.send(SCI_UNDO);
    QCOMPARE(ContentHash(Editor), Original);
}

void ScintillaTextMetricsTest::singleDeleteUndoCost()
{
    if (!qEnvironmentVariableIntValue("HC_LARGE_TEXT_TESTS")) QSKIP("Set HC_LARGE_TEXT_TESTS=1 to measure.");
    constexpr int Count = 1000000;
    using Clock = std::chrono::steady_clock;
    const auto Milliseconds = [](Clock::duration Time) { return std::chrono::duration<double, std::milli>(Time).count(); };
    for (int Round = 0; Round < 3; ++Round) {
        auto Started = Clock::now();
        std::string One; size_t Sum = 0;
        for (int I = 0; I < Count; ++I) { One.append("x", 1); Sum += size_t(*(One.data() + One.size() - 1)); }
        const auto Reference = Clock::now() - Started;
        Started = Clock::now();
        Scintilla::Internal::ScrapStack Stack;
        for (int I = 0; I < Count; ++I) Sum += size_t(*Stack.Push("x", 1));
        const auto Current = Clock::now() - Started; Started = Clock::now();
        for (int I = 0; I < Count; ++I) { Sum += size_t(*Stack.TextBefore(1)); Stack.MoveBack(1); }
        const auto Undone = Clock::now() - Started;
        QCOMPARE(Sum, size_t(3 * Count) * 'x');
        qInfo("text of %d deletions: one string %.1f ms, blocks %.1f ms, their undo %.1f ms", Count,
            Milliseconds(Reference), Milliseconds(Current), Milliseconds(Undone));
    }
    // The editor's own work per deletion is far larger.
    constexpr int Edits = Count / 20;
    ScintillaEditBase Editor;
    // Short lines: undo lays out the line of the caret again.
    QByteArray Text(Edits + 10, 'x');
    for (qsizetype I = 79; I < Text.size(); I += 80) Text[I] = '\n';
    Editor.sends(SCI_SETTEXT, 0, Text.constData()); Editor.send(SCI_EMPTYUNDOBUFFER);
    auto Started = Clock::now();
    // From alternating places, so that the actions do not join.
    for (int I = 0; I < Edits; ++I) Editor.send(SCI_DELETERANGE, I % 2 ? 0 : 5, 1);
    const auto Deleted = Clock::now() - Started; Started = Clock::now();
    while (Editor.send(SCI_CANUNDO)) Editor.send(SCI_UNDO);
    qInfo("editor: %d deletions %.0f ms, undo %.0f ms", Edits, Milliseconds(Deleted), Milliseconds(Clock::now() - Started));
    QCOMPARE(Content(Editor), Text);
}

void ScintillaTextMetricsTest::largeDeleteUndoMemory()
{
    if (!qEnvironmentVariableIntValue("HC_LARGE_TEXT_TESTS")) QSKIP("Set HC_LARGE_TEXT_TESTS=1 to measure.");
    ScintillaEditBase Editor;
    const auto Document = Editor.send(SCI_CREATEDOCUMENT, 0, SC_DOCUMENTOPTION_STYLES_NONE | SC_DOCUMENTOPTION_TEXT_LARGE);
    Editor.send(SCI_SETDOCPOINTER, 0, Document); Editor.send(SCI_RELEASEDOCUMENT, 0, Document);
    QByteArray Part;
    while (Part.size() < 16 * 1024 * 1024) Part += QByteArray(90, 'a') + QByteArray::number(Part.size()) + "\n";
    Editor.send(SCI_SETUNDOCOLLECTION, 0);
    Editor.send(SCI_ALLOCATE, 64 * Part.size() + 1024);
    for (int I = 0; I < 64; ++I) Editor.send(SCI_APPENDTEXT, Part.size(), reinterpret_cast<sptr_t>(Part.constData()));
    Editor.send(SCI_SETUNDOCOLLECTION, 1); Editor.send(SCI_EMPTYUNDOBUFFER);
    const auto Original = ContentHash(Editor);
    const auto Length = Editor.send(SCI_GETLENGTH);
    QVERIFY(Length >= 1024LL * 1024 * 1024);
    const auto Base = PrivateBytes();
    std::atomic<quint64> Peak = Base; std::atomic<bool> Stop = false;
    std::thread Sampler([&] { while (!Stop) { Peak = std::max<quint64>(Peak, PrivateBytes()); std::this_thread::sleep_for(std::chrono::milliseconds(1)); } });
    QElapsedTimer Timer; Timer.start();
    Editor.send(SCI_CLEARALL); const auto Deleted = Timer.restart(); const auto AfterDelete = PrivateBytes();
    const bool Empty = Editor.send(SCI_GETLENGTH) == 0;
    Editor.send(SCI_UNDO); const auto Undone = Timer.elapsed(); const auto AfterUndo = PrivateBytes();
    Stop = true; Sampler.join();
    const auto Mib = [&](quint64 Value) { return (double(Value) - double(Base)) / (1024 * 1024); };
    qInfo("%lld bytes: delete %lld ms, undo %lld ms; private memory after delete %+.1f MiB, after undo %+.1f MiB, peak %+.1f MiB",
        Length, Deleted, Undone, Mib(AfterDelete), Mib(AfterUndo), Mib(Peak));
    QVERIFY(Empty); QCOMPARE(Editor.send(SCI_GETLENGTH), Length); QCOMPARE(ContentHash(Editor), Original);
    QVERIFY(Mib(Peak) < 256);
}

void ScintillaTextMetricsTest::textLimitsRefuseCopyAndCut()
{
    ScintillaEditBase Editor; Editor.resize(400, 200); Editor.show();
    QList<std::pair<bool, qint64>> Refused;
    connect(&Editor, &ScintillaEditBase::textLimitExceeded, this, [&](bool Paste, qint64 Bytes) { Refused.append({Paste, Bytes}); });
    const QByteArray Original("0123456789");
    Editor.sends(SCI_SETTEXT, 0, Original.constData()); Editor.send(SCI_EMPTYUNDOBUFFER);
    auto* Clipboard = QApplication::clipboard();
    // Without limits everything is copied.
    Editor.send(SCI_SELECTALL); Editor.send(SCI_COPY); QCOMPARE(Clipboard->text(), QString::fromLatin1(Original));
    Editor.SetTextLimits(4, -1);
    Clipboard->setText("old");
    Editor.send(SCI_SETSEL, 0, 5);
    const std::pair<bool, qint64> Selection(false, 5), Line(false, 10);
    for (const unsigned Message : {SCI_COPY, SCI_CUT, SCI_COPYALLOWLINE, SCI_CUTALLOWLINE}) {
        Refused.clear(); Editor.send(Message);
        QCOMPARE(Refused, (QList<std::pair<bool, qint64>>{Selection}));
    }
    Refused.clear(); Editor.send(SCI_COPYRANGE, 0, 5); QCOMPARE(Refused.size(), 1);
    // Without a selection the last two take the whole line of the caret.
    Editor.send(SCI_SETSEL, 5, 5);
    for (const unsigned Message : {SCI_COPYALLOWLINE, SCI_CUTALLOWLINE}) {
        Refused.clear(); Editor.send(Message);
        QCOMPARE(Refused, (QList<std::pair<bool, qint64>>{Line}));
    }
    // Several selections count together.
    Editor.send(SCI_SETMULTIPLESELECTION, 1);
    Editor.send(SCI_SETSELECTION, 3, 0); Editor.send(SCI_ADDSELECTION, 8, 5);
    Refused.clear(); Editor.send(SCI_CUT); QCOMPARE(Refused.size(), 1); QCOMPARE(Refused.front().second, qint64(6));
    // Dragging the selection would copy it too.
    Editor.send(SCI_SETSEL, 0, 6); QApplication::processEvents();
    const QPoint Start(int(Editor.send(SCI_POINTXFROMPOSITION, 0, 3)), int(Editor.send(SCI_POINTYFROMPOSITION, 0, 3)) + 4);
    Refused.clear();
    QTest::mousePress(Editor.viewport(), Qt::LeftButton, {}, Start);
    for (const int Distance : {30, 60}) {
        QMouseEvent Move(QEvent::MouseMove, Start + QPoint(Distance, 0), Editor.viewport()->mapToGlobal(Start + QPoint(Distance, 0)),
            Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(Editor.viewport(), &Move);
    }
    QTest::mouseRelease(Editor.viewport(), Qt::LeftButton, {}, Start + QPoint(60, 0));
    QCOMPARE(Refused.size(), 1); QCOMPARE(Editor.send(SCI_GETSELECTIONEND) - Editor.send(SCI_GETSELECTIONSTART), 6);
    QCOMPARE(Clipboard->text(), QString("old")); QCOMPARE(Content(Editor), Original); QVERIFY(!Editor.send(SCI_CANUNDO));
    // At the limit both still work.
    Refused.clear(); Editor.send(SCI_SETSEL, 0, 4); Editor.send(SCI_COPY); QCOMPARE(Clipboard->text(), QString("0123"));
    Editor.send(SCI_SETSEL, 6, 10); Editor.send(SCI_CUT); QCOMPARE(Clipboard->text(), QString("6789"));
    QCOMPARE(Content(Editor), QByteArray("012345")); QVERIFY(Refused.isEmpty());
}

void ScintillaTextMetricsTest::textLimitsRefusePasteAndDrop()
{
    ScintillaEditBase Editor; Editor.resize(400, 200); Editor.show();
    QList<std::pair<bool, qint64>> Refused;
    connect(&Editor, &ScintillaEditBase::textLimitExceeded, this, [&](bool Paste, qint64 Bytes) { Refused.append({Paste, Bytes}); });
    Editor.send(SCI_SETCODEPAGE, SC_CP_UTF8); Editor.send(SCI_SETEOLMODE, SC_EOL_CRLF);
    const QByteArray Original("0123456789");
    Editor.sends(SCI_SETTEXT, 0, Original.constData()); Editor.send(SCI_EMPTYUNDOBUFFER);
    auto* Clipboard = QApplication::clipboard();
    Editor.SetTextLimits(-1, 12);
    const auto Refuses = [&](qint64 Bytes) {
        Refused.clear(); Editor.send(SCI_PASTE);
        return Refused == QList<std::pair<bool, qint64>>{{true, Bytes}} && Content(Editor) == Original && !Editor.send(SCI_CANUNDO);
    };
    Editor.send(SCI_SETSEL, 10, 10);
    Clipboard->setText("abc"); QVERIFY(Refuses(13));
    // Bytes count, not characters, and line ends as they are inserted.
    Clipboard->setText(QString::fromUtf8("\xea\xb0\x80")); QVERIFY(Refuses(13));
    Clipboard->setText("\n\n"); QVERIFY(Refuses(14));
    Editor.send(SCI_SETMULTIPLESELECTION, 1); Editor.send(SCI_SETMULTIPASTE, SC_MULTIPASTE_EACH);
    Editor.send(SCI_SETSELECTION, 1, 1); Editor.send(SCI_ADDSELECTION, 5, 5);
    Clipboard->setText("ab"); QVERIFY(Refuses(14));
    Editor.send(SCI_SETMULTIPASTE, SC_MULTIPASTE_ONCE); Editor.send(SCI_SETSEL, 10, 10);
    // The drag source learns that nothing was dropped, so a move does not delete its text.
    QMimeData Data; Data.setText("dropped");
    QDragEnterEvent Enter(QPoint(5, 5), Qt::CopyAction | Qt::MoveAction, &Data, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(Editor.viewport(), &Enter); QVERIFY(Enter.isAccepted());
    QDropEvent Drop(QPointF(5, 5), Qt::CopyAction | Qt::MoveAction, &Data, Qt::LeftButton, Qt::NoModifier);
    Refused.clear(); QApplication::sendEvent(Editor.viewport(), &Drop);
    QCOMPARE(Refused, (QList<std::pair<bool, qint64>>{{true, 17}}));
    QCOMPARE(Drop.dropAction(), Qt::IgnoreAction); QCOMPARE(Content(Editor), Original);
    // The replaced selection makes room.
    Refused.clear(); Editor.send(SCI_SETSEL, 9, 10); Clipboard->setText("abc"); Editor.send(SCI_PASTE);
    QCOMPARE(Content(Editor), QByteArray("012345678abc")); QVERIFY(Refused.isEmpty());
    Editor.send(SCI_UNDO); QCOMPARE(Content(Editor), Original);
    Editor.SetTextLimits(-1, -1); Editor.send(SCI_SETSEL, 10, 10); Editor.send(SCI_PASTE);
    QCOMPARE(Content(Editor), QByteArray("0123456789abc")); QVERIFY(Refused.isEmpty());
}

void ScintillaTextMetricsTest::measuredRunCacheExact()
{
    using namespace Scintilla;
    using namespace Scintilla::Internal;
    using namespace mrst::scintilla;
    const bool Fast = monospaceFastPathEnabled();
    const auto Restore = qScopeGuard([Fast] {
        setMonospaceFastPathEnabled(Fast); setMeasuredRunCacheEnabled(true); clearMeasuredRunCache();
    });
    setMonospaceFastPathEnabled(false); clearMeasuredRunCache();
    const QStringList Samples{
        QStringLiteral("ASCII office ffi => != <=> repeated text with spaces                 "),
        QStringLiteral("한글과 English 결합 e\u0301 한글 \u1100\u1161\u11A8 emoji \U0001F60A soft\u00adhyphen ").repeated(2),
        QStringLiteral("Arabic العربية Hebrew עברית and Latin text with trailing spaces    ")
    };
    for (const auto* Family : {"Arial", "Consolas", "D2Coding ligature"}) {
        const auto Font = Font::Allocate(FontParameters(Family, 17, FontWeight::Normal,
            false, FontQuality::QualityAntialiased, Technology::Default, CharacterSet::Ansi, "en", FontStretch::Normal));
        for (const int Dpi : {96, 144, 192}) {
            QImage Device(400, 200, QImage::Format_ARGB32_Premultiplied);
            Device.setDotsPerMeterX(qRound(Dpi / 0.0254)); Device.setDotsPerMeterY(qRound(Dpi / 0.0254));
            Device.setDevicePixelRatio(Dpi / 96.0);
            SurfaceImpl Surface; Surface.Init(&Device, nullptr); Surface.SetMode(SurfaceMode(SC_CP_UTF8, false));
            for (const auto& Sample : Samples) {
                const auto Bytes = Sample.toUtf8(); const std::string_view Text(Bytes.constData(), Bytes.size());
                std::vector<XYPOSITION> Expected(Bytes.size()), First(Bytes.size()), Cached(Bytes.size());
                setMeasuredRunCacheEnabled(false);
                Surface.MeasureWidthsUTF8(Font.get(), Text, Expected.data());
                setMeasuredRunCacheEnabled(true);
                const auto Hits = measuredRunCacheHits();
                Surface.MeasureWidthsUTF8(Font.get(), Text, First.data());
                QCOMPARE(measuredRunCacheHits(), Hits); // New font/DPI/text must miss.
                Surface.MeasureWidthsUTF8(Font.get(), Text, Cached.data());
                QCOMPARE(measuredRunCacheHits(), Hits + 1);
                QVERIFY(Expected == First); QVERIFY(Expected == Cached);
                Surface.MeasureWidths(Font.get(), Text, Cached.data());
                QVERIFY(Expected == Cached); // Both UTF-8 entry points agree.
            }
            Surface.Release();
        }
    }
}

void ScintillaTextMetricsTest::monospaceWidthsAreMeasuredOnDemand()
{
    using namespace Scintilla;
    using namespace Scintilla::Internal;
    using namespace mrst::scintilla;
    const bool Fast = monospaceFastPathEnabled();
    const auto Restore = qScopeGuard([Fast] {
        setMonospaceFastPathEnabled(Fast); setMeasuredRunCacheEnabled(true); clearMeasuredRunCache();
    });
    setMeasuredRunCacheEnabled(false);
    // 코딩 폰트에는 없는 한자가 많다. 문서에 없는 글자까지 재면 Qt 가 시스템 폰트를 전부 읽는다.
    const std::vector<std::pair<QString, unsigned long long>> Steps{
        {QStringLiteral("plain ascii only"), 1}, {QStringLiteral("return 0;"), 0},
        {QStringLiteral("한글 and ascii"), 1}, {QStringLiteral("ㄱㄴ 다시 한글"), 0},
        {QStringLiteral("漢字 and 한글"), 1}, {QStringLiteral("人口 100"), 0}};
    hc::fonts::RegisterBundledFonts("D2Coding ligature");
    int Compared = 0;
    for (const auto* Family : {"Consolas", "D2Coding ligature"}) {
        if (!QFontDatabase::hasFamily(Family)) continue;
        ++Compared;
        const auto Font = Font::Allocate(FontParameters(Family, 17, FontWeight::Normal,
            false, FontQuality::QualityAntialiased, Technology::Default, CharacterSet::Ansi, "en", FontStretch::Normal));
        QImage Device(400, 200, QImage::Format_ARGB32_Premultiplied);
        SurfaceImpl Surface; Surface.Init(&Device, nullptr); Surface.SetMode(SurfaceMode(SC_CP_UTF8, false));
        for (const auto& [Sample, Probes] : Steps) {
            const auto Bytes = Sample.toUtf8(); const std::string_view Text(Bytes.constData(), Bytes.size());
            std::vector<XYPOSITION> Expected(Bytes.size()), Actual(Bytes.size());
            setMonospaceFastPathEnabled(false); Surface.MeasureWidthsUTF8(Font.get(), Text, Expected.data());
            setMonospaceFastPathEnabled(true); const auto Before = monospaceWidthProbeCount();
            Surface.MeasureWidthsUTF8(Font.get(), Text, Actual.data());
            QVERIFY2(monospaceWidthProbeCount() - Before == Probes, qPrintable(QString("%1: %2").arg(Family, Sample)));
            for (size_t At = 0; At < Expected.size(); ++At)
                QVERIFY2(qAbs(Expected[At] - Actual[At]) < 0.1, qPrintable(QString("%1: %2 byte %3").arg(Family, Sample).arg(At)));
        }
        Surface.Release();
    }
    if (!Compared) QSKIP("비교할 등폭 글꼴이 없습니다.");
}

void ScintillaTextMetricsTest::longStyledAsciiCaretPositions()
{
    const QByteArray Token("int value = 42; ");
    const QByteArray Text = Token.repeated(768);
    QByteArray Styles(Text.size(), '\0');
    for (qsizetype Offset = 0; Offset < Text.size(); Offset += Token.size())
        std::fill_n(Styles.data() + Offset, 3, char(1));
    Styles[Text.size() - 2] = char(2);

    for (int Variant = 0; Variant < 3; ++Variant) {
        ScintillaEditBase Candidate;
        ScintillaEditBase Reference;
        // An unused printable representation forces the reference through normal segment layout.
        Reference.sends(SCI_SETREPRESENTATION, reinterpret_cast<uptr_t>("~"), "tilde");
        for (auto *Editor : {&Candidate, &Reference}) {
            Editor->sends(SCI_STYLESETFONT, STYLE_DEFAULT, "Consolas");
            Editor->send(SCI_STYLESETCHECKMONOSPACED, STYLE_DEFAULT, 1);
            Editor->send(SCI_STYLECLEARALL);
            Editor->send(SCI_STYLESETFORE, 1, 0x800000);
            if (Variant == 1)
                Editor->send(SCI_STYLESETSIZE, 2, 24);
            if (Variant == 2)
                Editor->send(SCI_STYLESETVISIBLE, 2, 0);
            Editor->send(SCI_SETWRAPMODE, SC_WRAP_NONE);
            Editor->sends(SCI_SETTEXT, 0, Text.constData());
            Editor->send(SCI_STARTSTYLING, 0);
            Editor->sends(SCI_SETSTYLINGEX, Styles.size(), Styles.constData());
        }
        const auto ComparePositions = [&] {
            const auto Length = Reference.send(SCI_GETLENGTH);
            QCOMPARE(Candidate.send(SCI_GETLENGTH), Length);
            for (const sptr_t At : std::vector<sptr_t>{0, 3, 16, 8191, 8192, Length - 2, Length - 1, Length})
                QCOMPARE(Candidate.send(SCI_POINTXFROMPOSITION, 0, At), Reference.send(SCI_POINTXFROMPOSITION, 0, At));
        };
        ComparePositions();
        for (auto *Editor : {&Candidate, &Reference}) {
            Editor->send(SCI_GOTOPOS, 8192);
            Editor->sends(SCI_REPLACESEL, 0, "x");
        }
        ComparePositions();
        Candidate.send(SCI_UNDO);
        Reference.send(SCI_UNDO);
        ComparePositions();
    }
}

void ScintillaTextMetricsTest::longMixedLineMatchesQtPositions()
{
    using namespace Scintilla;
    using namespace Scintilla::Internal;
    using namespace mrst::scintilla;
    const bool Fast = monospaceFastPathEnabled();
    const auto Restore = qScopeGuard([Fast] {
        setMonospaceFastPathEnabled(Fast); setMeasuredRunCacheEnabled(true); clearMeasuredRunCache();
    });
    const auto Text = (QStringLiteral("0123456789abcdef").repeated(4)
        + QStringLiteral(" e\u0301 한글 \U0001F60A emoji fi -> end ")).repeated(32).toUtf8();
    for (const auto* Family : {"Consolas", "Arial"}) {
        ScintillaEditBase Editor;
        Editor.resize(1100, 720);
        Editor.send(SCI_SETCODEPAGE, SC_CP_UTF8);
        Editor.send(SCI_SETFONTQUALITY, SC_EFF_QUALITY_ANTIALIASED);
        Editor.sends(SCI_STYLESETFONT, STYLE_DEFAULT, Family);
        Editor.send(SCI_STYLESETSIZE, STYLE_DEFAULT, 17);
        Editor.send(SCI_STYLESETCHECKMONOSPACED, STYLE_DEFAULT, 1);
        Editor.send(SCI_STYLECLEARALL);
        Editor.send(SCI_SETWRAPMODE, SC_WRAP_NONE);
        Editor.sends(SCI_SETTEXT, 0, Text.constData());
        const auto Font = Font::Allocate(FontParameters(Family, 17, FontWeight::Normal,
            false, FontQuality::QualityAntialiased, Technology::Default, CharacterSet::Ansi, "en", FontStretch::Normal));
        SurfaceImpl Surface; Surface.Init(static_cast<QPaintDevice*>(Editor.viewport()), nullptr);
        std::vector<XYPOSITION> Expected(Text.size());
        setMonospaceFastPathEnabled(false); setMeasuredRunCacheEnabled(false);
        Surface.MeasureWidthsUTF8(Font.get(), std::string_view(Text.constData(), Text.size()), Expected.data());
        Surface.Release();
        setMonospaceFastPathEnabled(true); setMeasuredRunCacheEnabled(true);
        const auto Origin = Editor.send(SCI_POINTXFROMPOSITION, 0, 0);
        for (sptr_t At = Editor.send(SCI_POSITIONAFTER, 0); At <= Text.size();) {
            const auto X = Editor.send(SCI_POINTXFROMPOSITION, 0, At) - Origin;
            QVERIFY2(qAbs(double(X) - Expected[At - 1]) < 1.1,
                qPrintable(QString("%1 byte %2: editor %3, Qt %4").arg(Family).arg(At).arg(X).arg(Expected[At - 1])));
            if (At == Text.size()) break;
            At = Editor.send(SCI_POSITIONAFTER, At);
        }
    }
}

void ScintillaTextMetricsTest::longMixedLineKeepsUnchangedMeasurements()
{
    using namespace mrst::scintilla;
    clearMeasuredRunCache();
    const auto Restore = qScopeGuard([] { clearMeasuredRunCache(); });
    ScintillaEditBase Editor;
    Editor.resize(1100, 720);
    Editor.send(SCI_SETCODEPAGE, SC_CP_UTF8);
    Editor.sends(SCI_STYLESETFONT, STYLE_DEFAULT, "Consolas");
    Editor.send(SCI_STYLESETSIZE, STYLE_DEFAULT, 17);
    Editor.send(SCI_STYLESETCHECKMONOSPACED, STYLE_DEFAULT, 1);
    Editor.send(SCI_STYLECLEARALL);
    Editor.send(SCI_SETWRAPMODE, SC_WRAP_NONE);
    QByteArray Text;
    const auto Suffix = QStringLiteral(" 한글 e\u0301 emoji \U0001F60A fi ->.</p>").toUtf8();
    for (int Index = 0; Index < 10000; ++Index)
        Text += "<p>" + QCryptographicHash::hash(QByteArray::number(Index), QCryptographicHash::Sha256).toHex() + Suffix;
    Editor.sends(SCI_SETTEXT, 0, Text.constData());
    const auto At = Text.indexOf("</p>", Text.size() / 2);
    Editor.send(SCI_GOTOPOS, At);
    unsigned long long Most = 0;
    for (int Index = 0; Index < 30; ++Index) {
        const auto Before = measuredRunShapeCount();
        Editor.sends(SCI_REPLACESEL, 0, "x");
        Most = qMax(Most, measuredRunShapeCount() - Before);
    }
    qInfo() << "long-line maximum newly shaped runs per edit" << Most;
    // An edit near the middle must not reshape thousands of unchanged suffix runs.
    QVERIFY2(Most <= 32, "Unchanged suffix partition shifted after a local edit");
}

void ScintillaTextMetricsTest::hiddenUnwrapUsesCurrentMode()
{
    ScintillaEditBase Editor;
    Editor.resize(240, 180);
    Editor.send(SCI_SETCODEPAGE, SC_CP_UTF8);
    Editor.sends(SCI_STYLESETFONT, STYLE_DEFAULT, "Consolas");
    Editor.send(SCI_STYLESETSIZE, STYLE_DEFAULT, 12);
    Editor.send(SCI_STYLESETCHECKMONOSPACED, STYLE_DEFAULT, 1);
    Editor.send(SCI_STYLECLEARALL);
    Editor.send(SCI_SETWRAPMODE, SC_WRAP_WORD);
    const QByteArray Text = QByteArray("long source line with spaces ").repeated(100);
    const auto Document = Text + "\ntrailer";
    Editor.sends(SCI_SETTEXT, 0, Document.constData());
    Editor.show(); QTest::qWait(100);
    const auto YStart = Editor.send(SCI_POINTYFROMPOSITION, 0, 0);
    QVERIFY(Editor.send(SCI_POINTYFROMPOSITION, 0, Text.size()) > YStart);
    Editor.hide();
    Editor.send(SCI_SETWRAPMODE, SC_WRAP_NONE);
    QCOMPARE(Editor.send(SCI_WRAPCOUNT, 0), sptr_t(1));
    // No paint/event-loop turn may be required for a hidden pane's caret geometry.
    QCOMPARE(Editor.send(SCI_POINTYFROMPOSITION, 0, Text.size()), YStart);
    QVERIFY(Editor.send(SCI_POINTXFROMPOSITION, 0, Text.size()) > Editor.width() * 4);
    QCOMPARE(Editor.send(SCI_POINTYFROMPOSITION, 0, Text.size() + 1), YStart + Editor.send(SCI_TEXTHEIGHT, 0));
}

void ScintillaTextMetricsTest::measuredRunCacheFontRefresh()
{
    using namespace Scintilla;
    using namespace Scintilla::Internal;
    using namespace mrst::scintilla;
    const bool Fast = monospaceFastPathEnabled();
    const auto Restore = qScopeGuard([Fast] { setMonospaceFastPathEnabled(Fast); clearMeasuredRunCache(); });
    setMonospaceFastPathEnabled(false); clearMeasuredRunCache();
    QImage Device(400, 200, QImage::Format_ARGB32_Premultiplied);
    SurfaceImpl Surface; Surface.Init(&Device, nullptr);
    const FontParameters Parameters("Arial", 17, FontWeight::Normal,
        false, FontQuality::QualityAntialiased, Technology::Default, CharacterSet::Ansi, "en", FontStretch::Normal);
    const QByteArray Bytes("same font after idle styling: office ffi -> = combining and spaces   ");
    const std::string_view Text(Bytes.constData(), Bytes.size());
    std::vector<XYPOSITION> Expected(Bytes.size()), Actual(Bytes.size());
    { const auto Font = Font::Allocate(Parameters); Surface.MeasureWidthsUTF8(Font.get(), Text, Expected.data()); }
    const auto Font = Font::Allocate(Parameters);
    Surface.MeasureWidthsUTF8(Font.get(), Text, Actual.data());
    QCOMPARE(measuredRunCacheHits(), 1ULL); QVERIFY(Expected == Actual);
    QVERIFY(QMetaObject::invokeMethod(qApp, "fontDatabaseChanged", Qt::DirectConnection));
    QCOMPARE(measuredRunCacheCost(), qsizetype(0));
    Surface.MeasureWidthsUTF8(Font.get(), Text, Actual.data());
    QCOMPARE(measuredRunCacheHits(), 1ULL); QVERIFY(Expected == Actual);
    Surface.Release();
}

void ScintillaTextMetricsTest::measuredRunCacheBounded()
{
    using namespace Scintilla;
    using namespace Scintilla::Internal;
    using namespace mrst::scintilla;
    const bool Fast = monospaceFastPathEnabled();
    const auto Restore = qScopeGuard([Fast] {
        setMonospaceFastPathEnabled(Fast); clearMeasuredRunCache();
    });
    setMonospaceFastPathEnabled(false); clearMeasuredRunCache();
    QImage Device(400, 200, QImage::Format_ARGB32_Premultiplied);
    SurfaceImpl Surface; Surface.Init(&Device, nullptr);
    const auto Font = Font::Allocate(FontParameters("Arial", 12, FontWeight::Normal,
        false, FontQuality::QualityAntialiased, Technology::Default, CharacterSet::Ansi, "en", FontStretch::Normal));
    std::vector<XYPOSITION> Positions(96);
    QByteArray First;
    for (int Index = 0; Index < 60000; ++Index) {
        const auto Bytes = QByteArray::number(Index).leftJustified(96, 'a');
        if (Index == 0) First = Bytes;
        Surface.MeasureWidthsUTF8(Font.get(), std::string_view(Bytes.constData(), Bytes.size()), Positions.data());
    }
    QVERIFY(measuredRunCacheCost() <= 32 * 1024 * 1024);
    QVERIFY(measuredRunCacheCost() > 24 * 1024 * 1024);
    const auto Hits = measuredRunCacheHits();
    Surface.MeasureWidthsUTF8(Font.get(), std::string_view(First.constData(), First.size()), Positions.data());
    QCOMPARE(measuredRunCacheHits(), Hits); // Oldest run was evicted.
    Surface.Release();
}

void ScintillaTextMetricsTest::backgroundFillsCoverDevicePixels_data()
{
    QTest::addColumn<double>("Dpr");
    QTest::addColumn<bool>("Dark");
    QTest::addColumn<bool>("Translucent");
    for (const double Dpr : {1.0, 1.25, 1.5, 1.75, 2.0})
        for (const bool Dark : {false, true})
            for (const bool Translucent : {false, true})
                QTest::newRow(qPrintable(QString("%1-%2-%3").arg(Dpr)
                    .arg(Dark ? "dark" : "light").arg(Translucent ? "alpha" : "opaque")))
                    << Dpr << Dark << Translucent;
}

void ScintillaTextMetricsTest::backgroundFillsCoverDevicePixels()
{
    using namespace Scintilla::Internal;
    QFETCH(double, Dpr);
    QFETCH(bool, Dark);
    QFETCH(bool, Translucent);
    const QColor Background(Dark ? 32 : 255, Dark ? 32 : 255, Dark ? 32 : 255, Translucent ? 128 : 255);
    const Fill BackgroundFill(ColourRGBA(Background.red(), Background.green(), Background.blue(), Background.alpha()));
    // These odd logical dimensions put shared edges between device pixels at
    // fractional scaling. Old frame contents must not leak through the seams.
    constexpr int Width = 4 * 73;
    constexpr int Height = 8 * 21;
    QImage Initial(QSize(qRound(Width * Dpr), qRound(Height * Dpr)), QImage::Format_ARGB32_Premultiplied);
    Initial.setDevicePixelRatio(Dpr);
    Initial.fill(QColor(173, 37, 83));
    QImage Expected = Initial;
    {
        QPainter Painter(&Expected);
        Painter.fillRect(QRectF(0, 0, Width, Height), Background);
    }
    for (const bool Aligned : {false, true}) {
        QImage Actual = Initial;
        QPainter Painter(&Actual);
        SurfaceImpl Surface;
        Surface.Init(&Actual, nullptr);
        Surface.GetPainter();
        const auto Hints = Painter.renderHints();
        QVERIFY(Hints.testFlag(QPainter::Antialiasing));
        QVERIFY(Hints.testFlag(QPainter::TextAntialiasing));
        for (int Row = 0; Row < 8; ++Row)
            for (int Column = 0; Column < 4; ++Column) {
                const PRectangle Rect(Column * 73, Row * 21, (Column + 1) * 73, (Row + 1) * 21);
                if (Aligned) Surface.FillRectangleAligned(Rect, BackgroundFill);
                else Surface.FillRectangle(Rect, BackgroundFill);
            }
        QCOMPARE(Painter.renderHints(), Hints);
        Surface.Release();
        Painter.end();
        QCOMPARE(Actual, Expected);
    }
}
void ScintillaTextMetricsTest::textMaskCompositionAndScroll_data()
{
    QTest::addColumn<bool>("dark");
    QTest::addColumn<bool>("buffered");
    for (bool dark : {false, true})
        for (bool buffered : {false, true})
            QTest::newRow(qPrintable(QString("%1-%2").arg(dark ? "dark" : "light")
                .arg(buffered ? "buffered" : "direct"))) << dark << buffered;
}

void ScintillaTextMetricsTest::textMaskCompositionAndScroll()
{
    using namespace mrst::scintilla;
    QFETCH(bool, dark);
    QFETCH(bool, buffered);
    const auto restore = qScopeGuard([] { setTextMask(false, 1.2, 1.1); });
    ScintillaEditBase editor;
    editor.setAttribute(Qt::WA_DontShowOnScreen);
    editor.resize(650, 300);
    editor.send(SCI_SETCODEPAGE, SC_CP_UTF8);
    editor.send(SCI_SETBUFFEREDDRAW, buffered);
    editor.send(SCI_SETCARETSTYLE, CARETSTYLE_INVISIBLE);
    editor.send(SCI_SETCARETPERIOD, 0);
    editor.send(SCI_SETWRAPMODE, SC_WRAP_NONE);
    editor.sends(SCI_STYLESETFONT, STYLE_DEFAULT, "Consolas");
    editor.send(SCI_STYLESETSIZE, STYLE_DEFAULT, 13);
    editor.send(SCI_STYLESETFORE, STYLE_DEFAULT, dark ? 0xdddddd : 0x202020);
    editor.send(SCI_STYLESETBACK, STYLE_DEFAULT, dark ? 0x202020 : 0xffffff);
    editor.send(SCI_STYLECLEARALL);
    editor.send(SCI_STYLESETITALIC, 1, 1);
    editor.send(SCI_STYLESETBOLD, 2, 1);
    editor.send(SCI_STYLESETFORE, 1, 0x2090c0);
    editor.send(SCI_STYLESETFORE, 2, 0x90c040);
    editor.send(SCI_STYLESETBACK, 2, dark ? 0x303040 : 0xe0e0f0);
    const QByteArray line = QString::fromUtf8(".. note:: **Bold** *italic* ``code`` 한글 é 😀 0123456789\n").toUtf8();
    const QByteArray document = line.repeated(160);
    editor.sends(SCI_SETTEXT, 0, document.constData());
    editor.send(SCI_STARTSTYLING, 0);
    for (int i = 0; i < 160; ++i)
        editor.send(SCI_SETSTYLING, line.size(), i % 3);
    editor.send(SCI_SETSEL, 10, 26);
    editor.show();
    QApplication::processEvents();
    setTextMask(true, 1.2, 1.1);
    const QImage first = editor.viewport()->grab().toImage();
    for (int i = 0; i < 80; ++i) {
        editor.send(SCI_SETFIRSTVISIBLELINE, (i * 7) % 130);
        editor.viewport()->repaint(QRect(0, 0, 200, 80));
        QVERIFY(!editor.viewport()->grab().isNull());
    }
    editor.send(SCI_SETFIRSTVISIBLELINE, 0);
    QCOMPARE(editor.viewport()->grab().toImage(), first);
    QCOMPARE(editor.send(SCI_GETSELECTIONSTART), sptr_t(10));
    QCOMPARE(editor.send(SCI_GETSELECTIONEND), sptr_t(26));
    editor.send(SCI_SETSEL, 0, 0);
    const auto content = [&] {
        QByteArray bytes(editor.send(SCI_GETLENGTH) + 1, '\0');
        editor.send(SCI_GETTEXT, bytes.size(), reinterpret_cast<sptr_t>(bytes.data()));
        bytes.chop(1);
        return bytes;
    };
    const auto caretRect = [&] {
        QInputMethodQueryEvent query(Qt::ImCursorRectangle);
        QApplication::sendEvent(&editor, &query);
        return query.value(Qt::ImCursorRectangle).toRectF();
    };
    for (const auto& preedit : {QString::fromUtf8("ㅎ"), QString::fromUtf8("하"), QString::fromUtf8("한")}) {
        QInputMethodEvent composition(preedit, {{QInputMethodEvent::Cursor, int(preedit.size()), 1, {}}});
        QApplication::sendEvent(&editor, &composition);
        QCOMPARE(content(), preedit.toUtf8() + document);
        setTextMask(false, 1.2, 1.1);
        const auto plain = editor.viewport()->grab().toImage();
        const auto rectangle = caretRect();
        const auto position = editor.send(SCI_GETCURRENTPOS);
        setTextMask(true, 1.2, 1.1);
        QVERIFY(editor.viewport()->grab().toImage() != plain);
        QCOMPARE(caretRect(), rectangle);
        QCOMPARE(editor.send(SCI_GETCURRENTPOS), position);
        setTextMask(false, 1.2, 1.1);
        QCOMPARE(editor.viewport()->grab().toImage(), plain);
    }
    setTextMask(true, 1.2, 1.1);
    QInputMethodEvent cancel;
    QApplication::sendEvent(&editor, &cancel);
    QCOMPARE(content(), document);
    QInputMethodEvent composition(QString::fromUtf8("한"), {});
    QApplication::sendEvent(&editor, &composition);
    QInputMethodEvent commit;
    commit.setCommitString(QString::fromUtf8("한"));
    QApplication::sendEvent(&editor, &commit);
    QCOMPARE(content(), QString::fromUtf8("한").toUtf8() + document);
    editor.send(SCI_UNDO);
    QCOMPARE(content(), document);
}

void ScintillaTextMetricsTest::textMaskCacheEviction()
{
    using namespace mrst::scintilla;
    const auto restore = qScopeGuard([] { setTextMask(false, 1.2, 1.1); });
    setTextMask(false, 1.2, 1.1);
    setTextMask(true, 1.2, 1.1);
    const auto paint = [](int id) {
        QImage image(1100, 100, QImage::Format_ARGB32_Premultiplied);
        image.fill(QColor(24, 24, 24));
        QPainter painter(&image);
        QFont font("Consolas", 20);
        font.setBold(id % 2);
        painter.setFont(font);
        painter.setPen(QColor::fromHsv(id % 360, 120, 230));
        drawTextWithMask(painter, QPointF(5, 55), QString("%1 ABCDEFGHIJKLMNOPQRSTUVWXYZ 한글 0123456789").arg(id));
        return image;
    };
    const auto original = paint(0);
    const auto originalKey = textMaskState().cache.keys().first();
    // Exceed the cache budget many times with distinct colours, fonts and text.
    for (int i = 1; i <= 240; ++i) {
        QVERIFY(!paint(i).isNull());
        QVERIFY(textMaskState().cache.totalCost() <= 4096);
    }
    QVERIFY(!textMaskState().cache.contains(originalKey));
    QCOMPARE(paint(0), original);
    setTextMask(true, 1.8, 1.4);
    QVERIFY(paint(0) != original);
    setTextMask(true, 1.2, 1.1);
    QCOMPARE(paint(0), original);
}

void ScintillaTextMetricsTest::textMaskPreservesEditing()
{
    using namespace mrst::scintilla;
    const auto restore = qScopeGuard([] { setTextMask(false, 1.2, 1.1); });
    setTextMask(false, 1.2, 1.1);
    ScintillaEditBase editor;
    editor.setAttribute(Qt::WA_DontShowOnScreen);
    editor.resize(640, 320);
    editor.send(SCI_SETCODEPAGE, SC_CP_UTF8);
    editor.sends(SCI_STYLESETFONT, STYLE_DEFAULT, "Consolas");
    editor.send(SCI_STYLESETSIZE, STYLE_DEFAULT, 13);
    editor.send(SCI_STYLECLEARALL);
    editor.send(SCI_SETCARETSTYLE, CARETSTYLE_INVISIBLE);
    editor.send(SCI_SETWRAPMODE, SC_WRAP_CHAR);
    editor.send(SCI_SETBUFFEREDDRAW, 1);
    const QByteArray text = QString::fromUtf8("Text 한글 é 😀 italic sample\nSecond line\nThird line").toUtf8();
    editor.sends(SCI_SETTEXT, 0, text.constData());
    editor.send(SCI_SETSEL, 5, 11);
    editor.show();
    QApplication::processEvents();
    const auto positions = [&] {
        QList<sptr_t> result;
        for (int pos = 0; pos < text.size(); ++pos) {
            if ((static_cast<unsigned char>(text[pos]) & 0xc0) == 0x80) continue;
            result << editor.send(SCI_POINTXFROMPOSITION, 0, pos)
                   << editor.send(SCI_POINTYFROMPOSITION, 0, pos);
        }
        return result;
    };
    const auto originalPositions = positions();
    const QImage original = editor.viewport()->grab().toImage();
    setTextMask(true, 1.2, 1.1);
    editor.viewport()->update();
    QApplication::processEvents();
    const QImage corrected = editor.viewport()->grab().toImage();
    QVERIFY(corrected != original);
    QCOMPARE(positions(), originalPositions);
    QCOMPARE(editor.send(SCI_GETSELECTIONSTART), sptr_t(5));
    QCOMPARE(editor.send(SCI_GETSELECTIONEND), sptr_t(11));
    QCOMPARE(editor.viewport()->grab().toImage(), corrected); // Cached paint.
    setTextMask(false, 1.2, 1.1);
    editor.viewport()->update();
    QApplication::processEvents();
    QCOMPARE(editor.viewport()->grab().toImage(), original);
    setTextMask(true, 1.2, 1.1);
    QInputMethodEvent commit;
    commit.setCommitString(QString::fromUtf8("입력"));
    editor.send(SCI_BEGINUNDOACTION);
    QApplication::sendEvent(&editor, &commit);
    editor.send(SCI_ENDUNDOACTION);
    QByteArray actual(editor.send(SCI_GETLENGTH) + 1, '\0');
    editor.send(SCI_GETTEXT, actual.size(), reinterpret_cast<sptr_t>(actual.data()));
    actual.chop(1);
    QCOMPARE(actual, text.left(5) + QString::fromUtf8("입력").toUtf8() + text.mid(11));
    editor.send(SCI_UNDO);
    QCOMPARE(editor.send(SCI_GETLENGTH), sptr_t(text.size()));
}

void ScintillaTextMetricsTest::textMaskCacheAndClipping()
{
    using namespace mrst::scintilla;
    const auto restore = qScopeGuard([] { setTextMask(false, 1.2, 1.1); });
    for (const double dpr : {1.0, 1.5}) {
        const auto paint = [&](bool clip) {
            QImage image(QSize(480 * dpr, 100 * dpr), QImage::Format_ARGB32_Premultiplied);
            image.setDevicePixelRatio(dpr);
            image.fill(Qt::white);
            QPainter painter(&image);
            QFont font("Consolas", 18);
            font.setItalic(true);
            painter.setFont(font);
            painter.setPen(QColor(30, 70, 160));
            if (clip) painter.setClipRect(QRectF(20, 10, 150, 60));
            drawTextWithMask(painter, QPointF(5, 45), QString::fromUtf8("italic 한글 é 😀"));
            return image;
        };
        setTextMask(true, 1.2, 1.1);
        const auto first = paint(false);
        QVERIFY(textMaskState().cache.totalCost() > 0);
        QCOMPARE(paint(false), first);
        const auto clipped = paint(true);
        const QRect clipPixels(20 * dpr, 10 * dpr, 150 * dpr, 60 * dpr);
        for (int y = 0; y < clipped.height(); ++y)
            for (int x = 0; x < clipped.width(); ++x)
                QCOMPARE(clipped.pixel(x, y), clipPixels.contains(x, y) ? first.pixel(x, y) : qRgb(255, 255, 255));
        setTextMask(true, 2.0, 1.4);
        QCOMPARE(textMaskState().cache.totalCost(), 0);
        QVERIFY(paint(false) != first);
        QVERIFY(textMaskState().cache.totalCost() <= 4096);
    }
}

void ScintillaTextMetricsTest::rectangularMultiCaret_data()
{
    QTest::addColumn<int>( "wrapMode" );
    QTest::addColumn<bool>( "upward" );
    QTest::newRow( "down" ) << SC_WRAP_NONE << false;
    QTest::newRow( "up" ) << SC_WRAP_NONE << true;
    QTest::newRow( "wrap-down" ) << SC_WRAP_CHAR << false;
    QTest::newRow( "wrap-up" ) << SC_WRAP_CHAR << true;
}

void ScintillaTextMetricsTest::rectangularMultiCaret()
{
    QFETCH( int, wrapMode );
    QFETCH( bool, upward );
    ScintillaEditBase editor;
    editor.resize( 640, 400 );
    editor.send( SCI_SETCODEPAGE, SC_CP_UTF8 );
    editor.send( SCI_SETWRAPMODE, wrapMode );
    editor.send( SCI_SETMULTIPLESELECTION, 1 );
    editor.send( SCI_SETADDITIONALSELECTIONTYPING, 1 );
    editor.send( SCI_SETMULTIPASTE, SC_MULTIPASTE_EACH );
    editor.send( SCI_SETVIRTUALSPACEOPTIONS, SCVS_RECTANGULARSELECTION );
    editor.show();
    editor.setFocus();
    QApplication::processEvents();
    const auto contents = [&] {
        QByteArray bytes( editor.send( SCI_GETLENGTH ) + 1, '\0' );
        editor.send( SCI_GETTEXT, bytes.size(), reinterpret_cast<sptr_t>( bytes.data() ) );
        bytes.chop( 1 );
        return bytes;
    };
    const auto reset = [&]( const QByteArray& text, int column ) {
        editor.sends( SCI_SETTEXT, 0, text.constData() );
        editor.send( SCI_EMPTYUNDOBUFFER );
        editor.send( SCI_GOTOPOS, editor.send( SCI_POSITIONFROMLINE, upward ? 2 : 0 ) + column );
        QApplication::processEvents();
        editor.send( SCI_CHOOSECARETX );
    };
    const auto extendRows = [&] {
        for( int i = 0; i < 2; ++i )
            QTest::keyClick( &editor, upward ? Qt::Key_Up : Qt::Key_Down, Qt::AltModifier | Qt::ShiftModifier );
    };
    const QByteArray original = "abcd\r\nabcd\r\nabcd";
    reset( original, 1 );
    extendRows();
    QCOMPARE( editor.send( SCI_GETSELECTIONS ), sptr_t( 3 ) );
    QVERIFY( editor.send( SCI_SELECTIONISRECTANGLE ) );
    QTest::keyClicks( &editor, "XY" );
    QCOMPARE( contents(), QByteArray( "aXYbcd\r\naXYbcd\r\naXYbcd" ) );
    QCOMPARE( editor.send( SCI_GETSELECTIONS ), sptr_t( 3 ) );
    QTest::keyClick( &editor, Qt::Key_Backspace );
    QCOMPARE( contents(), QByteArray( "aXbcd\r\naXbcd\r\naXbcd" ) );
    QTest::keyClick( &editor, Qt::Key_Delete );
    QCOMPARE( contents(), QByteArray( "aXcd\r\naXcd\r\naXcd" ) );

    // Both horizontal directions form rectangles and replace every row.
    for( const bool leftward : { false, true } )
    {
        reset( original, leftward ? 3 : 1 );
        extendRows();
        for( int i = 0; i < 2; ++i )
            QTest::keyClick( &editor, leftward ? Qt::Key_Left : Qt::Key_Right,
                             Qt::AltModifier | Qt::ShiftModifier );
        QCOMPARE( editor.send( SCI_GETSELECTIONS ), sptr_t( 3 ) );
        for( int i = 0; i < 3; ++i )
            QCOMPARE( editor.send( SCI_GETSELECTIONNEND, i ) - editor.send( SCI_GETSELECTIONNSTART, i ), sptr_t( 2 ) );
        QTest::keyClicks( &editor, "Z" );
        QCOMPARE( contents(), QByteArray( "aZd\r\naZd\r\naZd" ) );
        editor.send( SCI_UNDO );
        QCOMPARE( contents(), original );
        editor.send( SCI_REDO );
        QCOMPARE( contents(), QByteArray( "aZd\r\naZd\r\naZd" ) );
    }

    // Short and empty lines keep the selected column through virtual space.
    reset( "abcd\r\n\r\nabcd", 3 );
    extendRows();
    const int padding = static_cast<int>( editor.send( SCI_GETSELECTIONNCARETVIRTUALSPACE, 1 ) );
    QVERIFY( padding > 0 ); // Spaces align to the rendered X, also with proportional fonts.
    QTest::keyClicks( &editor, "X" );
    QCOMPARE( contents(), QByteArray( "abcXd\r\n" ) + QByteArray( padding, ' ' ) + "X\r\nabcXd" );
    editor.send( SCI_UNDO );
    QCOMPARE( contents(), QByteArray( "abcd\r\n\r\nabcd" ) );

    // IME composition and commitment must reach all carets, including Korean.
    reset( original, 1 );
    extendRows();
    QInputMethodEvent compose( QStringLiteral( "ㅎ" ), {} );
    QApplication::sendEvent( &editor, &compose );
    QInputMethodEvent commit;
    commit.setCommitString( QStringLiteral( "한" ) );
    QApplication::sendEvent( &editor, &commit );
    QCOMPARE( contents(), QStringLiteral( "a한bcd\r\na한bcd\r\na한bcd" ).toUtf8() );
    QTest::keyClick( &editor, Qt::Key_Backspace );
    QCOMPARE( contents(), original );

    reset( original, 1 );
    extendRows();
    const QString previousClipboard = QApplication::clipboard()->text();
    QApplication::clipboard()->setText( QStringLiteral( "PQ" ) );
    QTest::keyClick( &editor, Qt::Key_V, Qt::ControlModifier );
    QApplication::clipboard()->setText( previousClipboard );
    QCOMPARE( contents(), QByteArray( "aPQbcd\r\naPQbcd\r\naPQbcd" ) );

    // A normal click returns to ordinary single-caret typing.
    const QPoint clickAt( static_cast<int>( editor.send( SCI_POINTXFROMPOSITION, 0, 1 ) ),
                          static_cast<int>( editor.send( SCI_POINTYFROMPOSITION, 0, 1 ) ) + 4 );
    QTest::mouseClick( editor.viewport(), Qt::LeftButton, Qt::NoModifier, clickAt );
    QCOMPARE( editor.send( SCI_GETSELECTIONS ), sptr_t( 1 ) );
    QTest::keyClicks( &editor, "!" );
    QCOMPARE( contents().count( '!' ), 1 );
}

void ScintillaTextMetricsTest::screenLineEnd_data()
{
    QTest::addColumn<int>("wrapMode");
    QTest::addColumn<QString>("unit");
    for( const int mode : { SC_WRAP_NONE, SC_WRAP_WORD, SC_WRAP_CHAR, SC_WRAP_WHITESPACE } )
    {
        for( const QString& unit : { QStringLiteral("runtime을  "), QStringLiteral("runtime을\t"),
                                    QStringLiteral("한글문장끝"), QStringLiteral("abcdefghijk") } )
        {
            const QByteArray name = QByteArray::number(mode) + '-' + unit.toUtf8();
            QTest::newRow(name.constData()) << mode << unit;
        }
    }
}

void ScintillaTextMetricsTest::screenLineEnd()
{
    QFETCH(int, wrapMode);
    QFETCH(QString, unit);
    ScintillaEditBase editor;
    editor.resize(320, 700);
    editor.send(SCI_SETCODEPAGE, SC_CP_UTF8);
    editor.send(SCI_SETWRAPMODE, wrapMode);
    editor.send(SCI_SETWRAPVISUALFLAGS, SC_WRAPVISUALFLAG_END);
    editor.send(SCI_ASSIGNCMDKEY, SCK_END, SCI_LINEENDDISPLAY);
    editor.send(SCI_ASSIGNCMDKEY, SCK_END | (SCMOD_SHIFT << 16), SCI_LINEENDDISPLAYEXTEND);
    editor.send(SCI_SETCARETFORE, 0x00ff00);
    editor.send(SCI_SETCARETWIDTH, 2);
    editor.send(SCI_SETCARETPERIOD, 0);
    const QByteArray line = unit.repeated(12).toUtf8();
    const QByteArray text = line + "\r\nnext\r\n";
    editor.sends(SCI_SETTEXT, 0, text.constData());
    editor.show();
    editor.setFocus();
    QApplication::processEvents();
    editor.send(SCI_SETFOCUS, 1);

    // Discover actual rendered boundaries, including UTF-8 character widths.
    std::vector<sptr_t> starts { 0 };
    sptr_t lastY = editor.send(SCI_POINTYFROMPOSITION, 0, 0);
    for( sptr_t pos = editor.send(SCI_POSITIONAFTER, 0); pos < line.size();
         pos = editor.send(SCI_POSITIONAFTER, pos) )
    {
        const sptr_t y = editor.send(SCI_POINTYFROMPOSITION, 0, pos);
        if( y != lastY )
            starts.push_back(pos);
        lastY = y;
    }
    QVERIFY(wrapMode == SC_WRAP_NONE || starts.size() > 1);
    for( size_t row = 0; row < starts.size(); ++row )
    {
        const sptr_t start = starts[row];
        const sptr_t end = row + 1 < starts.size() ? starts[row + 1] : line.size();
        editor.send(SCI_GOTOPOS, start);
        const sptr_t y = editor.send(SCI_POINTYFROMPOSITION, 0, start);
        QTest::keyClick(&editor, Qt::Key_End);
        QCOMPARE(editor.send(SCI_GETCURRENTPOS), end);
        QCOMPARE(editor.send(SCI_GETANCHOR), end);
        QCOMPARE(editor.send(SCI_POINTYFROMPOSITION, 0, end), y);
        if( wrapMode != SC_WRAP_NONE )
        {
            const int x = static_cast<int>(editor.send(SCI_POINTXFROMPOSITION, 0, end));
            const int height = static_cast<int>(editor.send(SCI_TEXTHEIGHT, 0));
            const QImage frame = editor.viewport()->grab().toImage();
            const qreal scale = frame.devicePixelRatio();
            bool caretPainted = false;
            for( int py = qMax(0, qFloor(y * scale));
                 py < qCeil((y + height) * scale) && py < frame.height(); ++py )
                for( int px = qMax(0, qFloor((x - 1) * scale));
                     px <= qCeil((x + 2) * scale) && px < frame.width(); ++px )
                    caretPainted |= frame.pixelColor(px, py) == QColor(0, 255, 0);
            QVERIFY2(caretPainted, "Caret must be painted after the final character on the same screen row");
        }
        QTest::keyClick(&editor, Qt::Key_End);
        QCOMPARE(editor.send(SCI_GETCURRENTPOS), end);
        QCOMPARE(editor.send(SCI_POINTYFROMPOSITION, 0, end), y);

        editor.send(SCI_GOTOPOS, start);
        QTest::keyClick(&editor, Qt::Key_End, Qt::ShiftModifier);
        QCOMPARE(editor.send(SCI_GETCURRENTPOS), end);
        QCOMPARE(editor.send(SCI_GETANCHOR), start);
        QCOMPARE(editor.send(SCI_POINTYFROMPOSITION, 0, end), y);
        QByteArray selected(static_cast<qsizetype>(end - start + 1), '\0');
        editor.send(SCI_GETSELTEXT, 0, reinterpret_cast<sptr_t>(selected.data()));
        selected.chop(1);
        QCOMPARE(selected, line.mid(start, end - start));
        QTest::keyClick(&editor, Qt::Key_End, Qt::ShiftModifier);
        QCOMPARE(editor.send(SCI_GETCURRENTPOS), end);
        QCOMPARE(editor.send(SCI_GETANCHOR), start);

        editor.send(SCI_SETSEL, line.size(), start);
        QTest::keyClick(&editor, Qt::Key_End, Qt::ShiftModifier);
        QCOMPARE(editor.send(SCI_GETCURRENTPOS), end);
        QCOMPARE(editor.send(SCI_GETANCHOR), sptr_t(line.size()));

        if( row + 1 < starts.size() )
        {
            editor.send(SCI_GOTOPOS, start);
            QTest::keyClick(&editor, Qt::Key_End);
            QTest::keyClick(&editor, Qt::Key_Right);
            QCOMPARE(editor.send(SCI_GETCURRENTPOS), end);
            QVERIFY(editor.send(SCI_POINTYFROMPOSITION, 0, end) > y);
            QTest::keyClick(&editor, Qt::Key_Right);
            QCOMPARE(editor.send(SCI_GETCURRENTPOS), editor.send(SCI_POSITIONAFTER, end));
        }

        editor.send(SCI_GOTOPOS, start);
        QTest::keyClick(&editor, Qt::Key_End);
        QTest::keyClick(&editor, Qt::Key_Left);
        QCOMPARE(editor.send(SCI_GETCURRENTPOS), editor.send(SCI_POSITIONBEFORE, end));
        editor.send(SCI_GOTOPOS, start);
        QTest::keyClick(&editor, Qt::Key_End);
        QTest::keyClicks(&editor, "X");
        QCOMPARE(editor.send(SCI_GETCHARAT, end), sptr_t('X'));
        editor.send(SCI_UNDO);
    }
    // Preserve the preferred X across wrapped rows, including their final
    // whitespace. Cover repeated movement, both directions, and selection.
    QApplication::processEvents(); // Settle the wrap layout after undoing insertion.
    auto visualStarts = starts;
    visualStarts.push_back(line.size() + 2);
    visualStarts.push_back(text.size());
    std::vector<sptr_t> rowYs;
    for( const sptr_t start : visualStarts )
    {
        editor.send(SCI_GOTOPOS, start);
        rowYs.push_back(editor.send(SCI_POINTYFROMPOSITION, 0, start));
    }
    for( int source = 0; source < static_cast<int>(visualStarts.size()); ++source )
    {
        for( const int direction : { -1, 1 } )
        {
            for( const auto modifier : { Qt::NoModifier, Qt::ShiftModifier } )
            {
                editor.send(SCI_GOTOPOS, visualStarts[source]);
                QTest::keyClick(&editor, Qt::Key_End);
                const sptr_t anchor = editor.send(SCI_GETCURRENTPOS);
                const sptr_t preferredX = editor.send(SCI_POINTXFROMPOSITION, 0, anchor);
                for( int target = source + direction;
                     target >= 0 && target < static_cast<int>(visualStarts.size()); target += direction )
                {
                    const sptr_t expected = editor.send(SCI_POSITIONFROMPOINT, preferredX, rowYs[target]);
                    QTest::keyClick(&editor, direction > 0 ? Qt::Key_Down : Qt::Key_Up, modifier);
                    if( editor.send(SCI_GETCURRENTPOS) != expected )
                        qWarning() << "Vertical move" << source << target << direction << modifier
                                   << "anchor/x/y" << anchor << preferredX << rowYs[target]
                                   << "actual y" << editor.send(SCI_POINTYFROMPOSITION, 0, editor.send(SCI_GETCURRENTPOS))
                                   << "row starts" << visualStarts << "row ys" << rowYs;
                    QCOMPARE(editor.send(SCI_GETCURRENTPOS), expected);
                    QCOMPARE(editor.send(SCI_POINTYFROMPOSITION, 0, expected), rowYs[target]);
                    QCOMPARE(editor.send(SCI_GETANCHOR), modifier == Qt::ShiftModifier ? anchor : expected);
                }
            }
        }
    }
    editor.send(SCI_GOTOPOS, 0);
    QTest::keyClick(&editor, Qt::Key_End, Qt::ControlModifier);
    QCOMPARE(editor.send(SCI_GETCURRENTPOS), sptr_t(text.size()));
    QTest::keyClick(&editor, Qt::Key_End);
    QCOMPARE(editor.send(SCI_GETCURRENTPOS), sptr_t(text.size()));
}

namespace {

constexpr int kFixtureLines = 2000;
constexpr int kRepeat       = 5;
constexpr int kPointSize    = 11;
constexpr int kViewWidth    = 900;
constexpr int kViewHeight   = 600;

/// 픽스처. 파일로 커밋하지 않고 여기서 만든다 — 릴리스 ZIP 에 파일이 늘면
/// `PackageRelease.cmake` 의 목록 검증까지 따라 고쳐야 한다.
enum class Corpus
{
    AsciiReST,   ///< 코어 지름길(ASCII 전용 세그먼트)이 잡는 쪽
    Hangul,      ///< 전각 CJK 지름길이 잡는 쪽
    Mixed,       ///< 한 줄 안에서 갈리는 쪽
    Realistic,   ///< 실제 한국어 기술문서 — ※ ○ → ℃ 같은 기호가 섞인다
};

QByteArray buildCorpus( const Corpus corpus )
{
    static const char* asciiTpl[] = {
        "``ScintillaQtDirectBackend::applySettings`` sends the wrap messages only",
        ".. note:: The position cache stores segments shorter than 30 bytes only.",
        "   * :ref:`text-view-settings` -- see also :doc:`../guide/editor`",
        "+------------------+---------------------+------------------------+",
        "The quick brown fox jumps over the lazy dog while measuring widths.",
        "int width = compute(a, b) + (c * d) - e / f;  /* mixed punctuation */",
    };
    static const char* hangulTpl[] = {
        "이 문단은 폭 측정 비용을 재기 위한 한국어 산문이다. 세그먼트가 길어진다.",
        "자동 줄바꿈이 켜져 있으면 화면 밖 줄까지 폭을 재야 하므로 비용이 번진다.",
        "위치 캐시는 삼십 바이트 미만만 저장하므로 긴 문단은 매번 다시 측정된다.",
        "한글은 아스키가 아니어서 등폭 지름길이 잡아 주지 못하는 구간에 들어간다.",
        "문서를 열 때와 창 크기를 바꿀 때 이 비용이 한꺼번에 몰려서 나타난다.",
        "측정과 그리기가 같은 값을 써야 캐럿과 선택 범위가 어긋나지 않는다.",
    };
    static const char* mixedTpl[] = {
        "``wrapMode`` 값이 WrapChar 이므로 줄바꿈이 기본으로 켜져 있다.",
        "위치 캐시(:cpp:class:`PositionCache`)는 30 바이트 미만만 담는다.",
        "`Editor::WrapBlock` 이 문서 전 줄에 ``LayoutLine`` 을 돌린다.",
        "폰트가 등폭이면 ``monospaceASCII`` 판정이 참이 되어 곱셈으로 끝난다.",
        "reST 의 :ref:`참조` 와 한글 산문이 한 줄에 섞이면 런이 갈린다.",
        "``QTextLine::cursorToX`` 는 매번 줄 처음부터 다시 누적한다 — O(n^2).",
    };

    // 한글 자판에서 초성 + 한자키로 넣는 기호들. 유니코드로는 흩어져 있고
    // (※ U+203B, ○ U+25CB, → U+2192, ℃ U+2103, 「」 U+300C/D, ± U+00B1)
    // 동아시아 폭이 Ambiguous 라 폰트마다 반각/전각이 갈린다. 실제 한국어
    // 기술문서에는 흔하다.
    static const char* realisticTpl[] = {
        "※ 주의: 이 값을 바꾸면 기존 백업이 고아가 된다 (0.4.0 에서 실측).",
        "○ 입력 범위는 −40 ℃ ~ +85 ℃ 이며, 오차는 ±0.5 ℃ 이내여야 한다.",
        "「설정」 → 「편집기」 → 「글꼴」 에서 고른다. 기본값은 ``Consolas`` 다.",
        "· 항목 ① 은 필수, ② 와 ③ 은 선택이다. ※ ①~③ 은 배타적이지 않다.",
        "면적 ㎡ 와 부피 ㎥ 단위를 쓴다. 1 ㎢ = 1,000,000 ㎡ 이다.",
        "『참고 문헌』 § 3.2 “측정 방법” 을 볼 것 — 오차 ≤ 0.1 % 로 맞춘다.",
    };

    const char* const* tpl  = asciiTpl;
    if( corpus == Corpus::Hangul )
        tpl = hangulTpl;
    else if( corpus == Corpus::Mixed )
        tpl = mixedTpl;
    else if( corpus == Corpus::Realistic )
        tpl = realisticTpl;

    QByteArray text;
    text.reserve( kFixtureLines * 128 );
    for( int i = 0; i < kFixtureLines; ++i )
    {
        text += tpl[ i % 6 ];
        text += QByteArray( " (" ) + QByteArray::number( i ) + ')';
        if( i + 1 < kFixtureLines )
            text += '\n';
    }
    return text;
}

QString corpusName( const Corpus corpus )
{
    switch( corpus )
    {
        case Corpus::AsciiReST: return QStringLiteral( "ASCII" );
        case Corpus::Hangul:    return QStringLiteral( "한글" );
        case Corpus::Mixed:     return QStringLiteral( "혼합" );
        case Corpus::Realistic: return QStringLiteral( "실전" );
    }
    return QStringLiteral( "?" );
}

double median( std::vector< double > values )
{
    if( values.empty() )
        return 0.0;
    std::sort( values.begin(), values.end() );
    return values[ values.size() / 2 ];
}

struct Knobs
{
    bool checkMonospaced = false;
    int  layoutCache     = SC_CACHE_PAGE;
    int  positionCache   = 1024;   ///< Scintilla 기본값
    /// ASCII 연속 구간을 별도 스타일로 칠한다. 렉서가 마크업을 다르게 칠하는
    /// 상황을 흉내내려는 것이다 — 등폭 지름길은 **세그먼트** 단위로 걸리고,
    /// 세그먼트는 BreakFinder 가 스타일 경계에서 자른다. 스타일이 하나뿐이면
    /// 줄 하나가 세그먼트 하나여서, 한글이 한 글자만 있어도 그 줄이 통째로
    /// 탈락한다. 실제 문서는 그렇지 않다.
    bool styleAsciiRuns  = false;
};

/// ASCII / 비ASCII 가 바뀌는 지점마다 스타일을 갈아 준다.
///
/// 이것은 렉서 커버리지의 **상한**이다. 실제 reST 렉서는 ``literal`` 이나
/// :ref: 같은 토큰에만 다른 스타일을 주지 산문 속 영단어까지 갈라 주지는
/// 않는다. 즉 실제 값은 이 열과 스타일 없는 열 사이 어딘가에 있다.
void styleAsciiRunsIn( ScintillaEditBase& editor, const QByteArray& text )
{
    editor.send( SCI_STARTSTYLING, 0 );
    const char* const data  = text.constData();
    const int         total = text.size();
    int               i     = 0;
    while( i < total )
    {
        const auto graphicAscii = []( const char c ) {
            const unsigned char u = static_cast< unsigned char >( c );
            return u >= 0x20 && u <= 0x7E;
        };
        const bool ascii = graphicAscii( data[ i ] );
        int        j     = i;
        while( j < total && graphicAscii( data[ j ] ) == ascii )
            ++j;
        editor.send( SCI_SETSTYLING, j - i, ascii ? 1 : 0 );
        i = j;
    }
}

struct Sample
{
    double             ms    = 0;
    unsigned long long calls = 0;   ///< 그 사이 Surface::MeasureWidths 가 불린 횟수
};

/// 문서 전체를 wrap 하는 데 드는 시간(ms)과 플랫폼 측정 호출 횟수.
///
/// `SCI_VISIBLEFROMDOCLINE` 은 `pcs->DisplayFromDoc()` 만 부르고 wrap 을 강제하지
/// **않는다**. 전체 wrap 을 끌어내는 것은 `SCI_ENSUREVISIBLE` 이다 —
/// `Editor::EnsureLineVisible` 이 "In case in need of wrapping to ensure
/// DisplayFromDoc works" 주석과 함께 `WrapLines(WrapScope::wsAll)` 을 부른다.
Sample measureFullWrapMs( ScintillaEditBase& editor,
                          const QString&     fontFamily,
                          const QByteArray&  text,
                          const int          lineCount,
                          const Knobs&       knobs )
{
    const QByteArray family = fontFamily.toUtf8();

    std::vector< double > samples;
    samples.reserve( kRepeat );
    unsigned long long lastCalls = 0;
    for( int round = 0; round < kRepeat; ++round )
    {
        // 매 회차마다 캐시를 비운다. SCI_SETTEXT 가 줄 레이아웃 캐시를 무효화하고,
        // 위치 캐시는 크기를 다시 넣으면 벡터가 재할당되며 비워진다.
        editor.send( SCI_SETWRAPMODE, SC_WRAP_NONE );
        editor.send( SCI_SETLAYOUTCACHE, knobs.layoutCache );
        editor.send( SCI_SETPOSITIONCACHE, knobs.positionCache );

        editor.send( SCI_STYLESETCHECKMONOSPACED, STYLE_DEFAULT, knobs.checkMonospaced ? 1 : 0 );
        editor.sends( SCI_STYLESETFONT, STYLE_DEFAULT, family.constData() );
        editor.send( SCI_STYLESETSIZE, STYLE_DEFAULT, kPointSize );
        editor.send( SCI_STYLECLEARALL );

        editor.sends( SCI_SETTEXT, 0, text.constData() );
        if( knobs.styleAsciiRuns )
            styleAsciiRunsIn( editor, text );
        // 첫 화면 레이아웃과 등폭 프로브를 먼저 소진시켜 측정에서 뺀다.
        editor.send( SCI_ENSUREVISIBLE, 0 );

        // 등폭 지름길이 실제로 걸렸는지는 시간이 아니라 이 숫자가 말해 준다.
        // Scintilla 가 판정 결과를 알려주지 않으므로 플랫폼 계층에서 세는 수밖에
        // 없다 (PlatQtMetrics.hpp 의 설명 참고).
        auto&                    counter = mrst::scintilla::measureWidthsCallCount();
        const unsigned long long before  = counter.load( std::memory_order_relaxed );

        QElapsedTimer timer;
        timer.start();
        editor.send( SCI_SETWRAPMODE, SC_WRAP_CHAR );
        editor.send( SCI_ENSUREVISIBLE, lineCount - 1 );
        samples.push_back( timer.nsecsElapsed() / 1e6 );

        lastCalls = counter.load( std::memory_order_relaxed ) - before;
    }
    return { median( std::move( samples ) ), lastCalls };
}

/// 한 줄 문서를 넣고 모든 문서 위치의 화면 x 를 모은다.
///
/// `optimised` 가 참이면 운영 설정(코어의 ASCII 지름길 + 우리 전각 CJK 지름길),
/// 거짓이면 둘 다 끈 순수 폴백이다. 두 결과가 같아야 한다.
QList< int > collectPositions( ScintillaEditBase& editor,
                               const QString&     fontFamily,
                               const QByteArray&  line,
                               const bool         optimised )
{
    mrst::scintilla::setMonospaceFastPathEnabled( optimised );

    // 캐시가 앞선 회차의 값을 돌려주면 두 경로를 견주는 의미가 없어진다.
    editor.send( SCI_SETLAYOUTCACHE, SC_CACHE_NONE );
    editor.send( SCI_SETPOSITIONCACHE, 0 );
    editor.send( SCI_SETWRAPMODE, SC_WRAP_NONE );

    const QByteArray family = fontFamily.toUtf8();
    editor.send( SCI_STYLESETCHECKMONOSPACED, STYLE_DEFAULT, optimised ? 1 : 0 );
    editor.sends( SCI_STYLESETFONT, STYLE_DEFAULT, family.constData() );
    editor.send( SCI_STYLESETSIZE, STYLE_DEFAULT, kPointSize );
    editor.send( SCI_STYLECLEARALL );

    editor.sends( SCI_SETTEXT, 0, line.constData() );
    editor.send( SCI_GOTOPOS, 0 );

    QList< int > xs;
    const int    len = static_cast< int >( editor.send( SCI_GETLENGTH ) );
    xs.reserve( len + 1 );
    for( int p = 0; p <= len; ++p )
        xs << static_cast< int >( editor.send( SCI_POINTXFROMPOSITION, 0, p ) );
    return xs;
}

}  // namespace

/// 지름길이 사용자가 보는 것을 바꾸지 않는지 지킨다.
///
/// 폭 계산이 틀리면 캐럿이 글자 사이에 어긋나 앉고, 선택 범위가 밀리고, 세로
/// 눈금자가 글자와 안 맞는다. 그런데 그 증상은 "이 파일에서만 한 픽셀 이상하다"
/// 처럼 나타나서 눈으로 원인을 짚기가 몹시 어렵다. 그래서 최적화를 켠 결과와
/// 끈 결과를 직접 견준다 — 이것이 이 최적화의 유일한 안전장치다.
///
/// 특히 다음을 노린다.
///   - 전각 CJK 지름길이 쓰는 폭이 실제 shaping 결과와 같은가
///   - 안전 범위 밖 문자(※ ○ → ℃ 같은 초성+한자 기호)에서 제대로 폴백하는가
///   - 커닝이 있는 폰트가 등폭 프로브를 통과해 버리지 않는가
void ScintillaTextMetricsTest::positionsAgreeAcrossPaths()
{
    struct Case
    {
        const char* name;
        const char* utf8;
    };
    static const Case cases[] = {
        { "ASCII",          "if (a->b) { x = 1; }  // trailing comment" },
        { "한글",            "이 문단은 한국어 산문이다. 폭 측정을 검증한다." },
        { "한영 혼합",        "reST 에서 ``literal`` 과 한글이 한 줄에 섞인 경우" },
        { "특수문자",         "※ 참고: ○ → ℃ 「인용」 ‘따옴표’ … ― ± × ÷ ≠ ㎡" },
        { "한자",            "漢字 混用 文書 測定 結果" },
        { "호환 자모",        "ㄱㄴㄷㄹㅁㅂㅅㅇㅈㅊㅋㅌㅍㅎ ㅏㅑㅓㅕㅗㅛㅜㅠㅡㅣ" },
        { "조합 자모",        "\xE1\x84\x80\xE1\x85\xA1\xE1\x86\xA8 조합형 자모" },
        { "리가처",           "-> => != <=> fi fl ffi === !== >>=" },
        { "결합 문자",        "e\xCC\x81 cafe\xCC\x81 nai\xCC\x88ve" },
        { "soft hyphen",    "soft\xC2\xAD" "hyphen\xC2\xAD" "test" },
        { "이모지",           "emoji \xF0\x9F\x98\x8A \xF0\x9F\x94\xA5 done" },
        { "후행 공백",        "trailing spaces   " },
        { "탭",              "\tindented\twith\ttabs" },
        { "전각 기호",        "＄％＆＊ ！？ ，．" },
        { "가나",            "ひらがな カタカナ ｶﾀｶﾅ" },
    };

    QStringList fonts;
    for( const QString& candidate : { QStringLiteral( "Consolas" ),
                                      QStringLiteral( "Arial" ),
                                      QStringLiteral( "맑은 고딕" ),
                                      QStringLiteral( "Cascadia Code" ),
                                      QStringLiteral( "나눔고딕코딩" ),
                                      QStringLiteral( "Sarasa Mono K" ) } )
    {
        if( QFontDatabase::families().contains( candidate ) )
            fonts << candidate;
    }
    if( fonts.isEmpty() )
        QSKIP( "검증에 쓸 폰트가 하나도 설치되어 있지 않다" );

    ScintillaEditBase editor;
    editor.resize( kViewWidth, kViewHeight );
    editor.show();
    QApplication::processEvents();
    editor.send( SCI_SETCODEPAGE, SC_CP_UTF8 );
    editor.send( SCI_SETMARGINWIDTHN, 0, 0 );
    editor.send( SCI_SETMARGINWIDTHN, 1, 0 );
    editor.send( SCI_SETMARGINWIDTHN, 2, 0 );

    QStringList problems;
    for( const QString& font : std::as_const( fonts ) )
    {
        for( const Case& c : cases )
        {
            const QByteArray   line = QByteArray( c.utf8 );
            const QList< int > fast = collectPositions( editor, font, line, true );
            const QList< int > slow = collectPositions( editor, font, line, false );

            if( fast.size() != slow.size() )
            {
                problems << QStringLiteral( "  [%1 / %2] 위치 개수가 다르다 (%3 vs %4)" )
                                .arg( font, QString::fromUtf8( c.name ) )
                                .arg( fast.size() )
                                .arg( slow.size() );
                continue;
            }

            for( int i = 0; i < fast.size(); ++i )
            {
                if( fast[ i ] != slow[ i ] )
                {
                    problems << QStringLiteral(
                                    "  [%1 / %2] 바이트 %3 의 x 가 다르다: 지름길 %4 px, 폴백 %5 px" )
                                    .arg( font, QString::fromUtf8( c.name ) )
                                    .arg( i )
                                    .arg( fast[ i ] )
                                    .arg( slow[ i ] );
                    break;
                }
            }

            for( int i = 1; i < fast.size(); ++i )
            {
                if( fast[ i ] < fast[ i - 1 ] )
                {
                    problems << QStringLiteral(
                                    "  [%1 / %2] x 가 뒤로 간다 (바이트 %3: %4 → %5)."
                                    " 이러면 캐럿 이분탐색이 엉킨다" )
                                    .arg( font, QString::fromUtf8( c.name ) )
                                    .arg( i )
                                    .arg( fast[ i - 1 ] )
                                    .arg( fast[ i ] );
                    break;
                }
            }
        }
    }

    // 다음 테스트가 영향을 받지 않도록 되돌린다.
    mrst::scintilla::setMonospaceFastPathEnabled( true );

    if( !problems.isEmpty() )
        QFAIL( qPrintable( QStringLiteral(
                               "등폭 지름길이 폴백과 다른 문자 위치를 낸다 (%1건).\n"
                               "그대로 두면 캐럿이 글자 사이에 어긋나 앉고 선택 범위가 밀린다.\n%2" )
                               .arg( problems.size() )
                               .arg( problems.join( QLatin1Char( '\n' ) ) ) ) );
}

void ScintillaTextMetricsTest::fullWrapCost()
{
    if( qgetenv( "MRST_PERF" ).trimmed().isEmpty() )
        QSKIP( "성능 계측은 MRST_PERF=1 일 때만 돈다 (벽시계 값이라 CI 에서 단언하지 않는다)" );

    // 등폭 / 비례 두 가지를 본다. 비례 폰트 열은 등폭 지름길이 원리적으로 못 돕는
    // 구간이라, 플랫폼 계층을 고쳐야 하는지 판단하는 잣대가 된다.
    QStringList fonts;
    for( const QString& candidate : { QStringLiteral( "Consolas" ),
                                      QStringLiteral( "Arial" ),
                                      QStringLiteral( "Cascadia Code" ) } )
    {
        if( QFontDatabase::families().contains( candidate ) )
            fonts << candidate;
    }
    if( fonts.isEmpty() )
        QSKIP( "측정에 쓸 폰트가 하나도 설치되어 있지 않다" );

    ScintillaEditBase editor;
    editor.resize( kViewWidth, kViewHeight );
    editor.show();
    QApplication::processEvents();
    editor.send( SCI_SETCODEPAGE, SC_CP_UTF8 );
    editor.send( SCI_SETMARGINWIDTHN, 0, 0 );
    editor.send( SCI_SETMARGINWIDTHN, 1, 0 );
    editor.send( SCI_SETMARGINWIDTHN, 2, 0 );

    qInfo().noquote() << QStringLiteral( "\n전체 wrap 비용 (%1줄, %2x%3, %4pt, %5회 중앙값)" )
                             .arg( kFixtureLines ).arg( kViewWidth ).arg( kViewHeight )
                             .arg( kPointSize ).arg( kRepeat );
    qInfo().noquote() << QStringLiteral( "괄호 안은 그 사이 Surface::MeasureWidths 가 불린 횟수 —"
                                         " 0 이면 등폭 지름길이 전부 먹었다는 뜻이다.\n"
                                         "'스타일' 열은 ASCII 런마다 스타일을 갈아 준 것으로,"
                                         " 렉서가 마크업을 다르게 칠하는 상황의 상한이다." );
    qInfo().noquote() << QStringLiteral( "%1 %2 %3 %4 %5 %6" )
                             .arg( QStringLiteral( "폰트" ), -16 )
                             .arg( QStringLiteral( "말뭉치" ), -8 )
                             .arg( QStringLiteral( "기본" ), 20 )
                             .arg( QStringLiteral( "등폭만" ), 20 )
                             .arg( QStringLiteral( "스타일만" ), 20 )
                             .arg( QStringLiteral( "등폭+스타일" ), 20 );

    const auto cell = []( const Sample& s ) {
        return QStringLiteral( "%1 (%2)" )
            .arg( QString::number( s.ms, 'f', 1 ) )
            .arg( s.calls );
    };

    for( const QString& font : std::as_const( fonts ) )
    {
        for( const Corpus corpus :
             { Corpus::AsciiReST, Corpus::Hangul, Corpus::Mixed, Corpus::Realistic } )
        {
            const QByteArray text = buildCorpus( corpus );

            const Sample plain = measureFullWrapMs( editor, font, text, kFixtureLines, Knobs{} );

            Knobs mono;
            mono.checkMonospaced = true;
            const Sample withFastPath = measureFullWrapMs( editor, font, text, kFixtureLines, mono );

            // 스타일만 갈라 본다. 세그먼트가 잘게 나뉘는 것만으로도 위치 캐시의
            // 30바이트 문턱을 넘어서므로, 지름길과 무관한 이득이 여기 섞여 있다.
            // 그걸 분리해야 등폭 지름길의 순효과를 말할 수 있다.
            Knobs styledOnly;
            styledOnly.styleAsciiRuns = true;
            const Sample withStylesOnly = measureFullWrapMs( editor, font, text, kFixtureLines, styledOnly );

            // 렉서가 스타일을 갈라 놓았을 때 ASCII 세그먼트가 지름길을 타는지 본다.
            // 이게 한글이 섞인 실제 문서에서 지름길이 얼마나 먹히는지의 상한이다.
            Knobs monoStyled          = mono;
            monoStyled.styleAsciiRuns = true;
            const Sample withStyles = measureFullWrapMs( editor, font, text, kFixtureLines, monoStyled );

            qInfo().noquote() << QStringLiteral( "%1 %2 %3 %4 %5 %6" )
                                     .arg( font, -16 )
                                     .arg( corpusName( corpus ), -8 )
                                     .arg( cell( plain ), 20 )
                                     .arg( cell( withFastPath ), 20 )
                                     .arg( cell( withStylesOnly ), 20 )
                                     .arg( cell( withStyles ), 20 );
        }
    }

    // 단언은 하나뿐이다 — 측정이 실제로 일어났는지. 벽시계 임계값을 넣으면
    // 빌드 기계가 바쁜 날 빨간불이 뜨고, 그 빨간불은 아무도 고치지 않는다.
    QVERIFY( editor.send( SCI_GETLINECOUNT ) >= kFixtureLines );
}

/// 줄 레이아웃 캐시를 문서 전체로 넓히는 것이 값을 하는지 잰다.
///
/// `SC_CACHE_PAGE` 에서는 `SignificantLines::LineMayCache` 가 화면 밖 줄을 걸러서,
/// 전체 wrap 패스가 **아무것도 캐시하지 않고** llTemporary 를 재사용한다. 그래서
/// 창 크기가 바뀌어 다시 wrap 할 때마다 처음부터 다 계산한다. `SC_CACHE_DOCUMENT`
/// 는 그걸 남기지만 대가로 줄 수에 비례하는 메모리를 먹는다.
///
/// 폭 측정 자체가 싸진 뒤로는 이 교환의 무게가 달라졌을 수 있어 다시 잰다.
void ScintillaTextMetricsTest::layoutCacheModeCost()
{
    if( qgetenv( "MRST_PERF" ).trimmed().isEmpty() )
        QSKIP( "성능 계측은 MRST_PERF=1 일 때만 돈다" );
    if( !QFontDatabase::families().contains( QStringLiteral( "Consolas" ) ) )
        QSKIP( "Consolas 가 없다" );

    const QByteArray text = buildCorpus( Corpus::Realistic );

    qInfo().noquote() << QStringLiteral( "\n줄 레이아웃 캐시 모드 (%1줄, 실전 말뭉치, Consolas %2pt)" )
                             .arg( kFixtureLines ).arg( kPointSize );
    qInfo().noquote() << QStringLiteral( "%1 %2 %3 %4" )
                             .arg( QStringLiteral( "모드" ), -14 )
                             .arg( QStringLiteral( "첫 wrap" ), 12 )
                             .arg( QStringLiteral( "재-wrap" ), 12 )
                             .arg( QStringLiteral( "작업집합 증가" ), 16 );

    for( const auto& mode : { std::pair< int, const char* >{ SC_CACHE_PAGE, "PAGE" },
                              std::pair< int, const char* >{ SC_CACHE_DOCUMENT, "DOCUMENT" } } )
    {
        ScintillaEditBase editor;
        editor.resize( kViewWidth, kViewHeight );
        editor.show();
        QApplication::processEvents();
        editor.send( SCI_SETCODEPAGE, SC_CP_UTF8 );
        editor.send( SCI_SETMARGINWIDTHN, 0, 0 );
        editor.send( SCI_SETMARGINWIDTHN, 1, 0 );
        editor.send( SCI_SETMARGINWIDTHN, 2, 0 );
        editor.send( SCI_SETLAYOUTCACHE, mode.first );
        editor.send( SCI_STYLESETCHECKMONOSPACED, STYLE_DEFAULT, 1 );
        editor.sends( SCI_STYLESETFONT, STYLE_DEFAULT, "Consolas" );
        editor.send( SCI_STYLESETSIZE, STYLE_DEFAULT, kPointSize );
        editor.send( SCI_STYLECLEARALL );

        PROCESS_MEMORY_COUNTERS before{};
        before.cb = sizeof( before );
        GetProcessMemoryInfo( GetCurrentProcess(), &before, sizeof( before ) );

        editor.send( SCI_SETWRAPMODE, SC_WRAP_NONE );
        editor.sends( SCI_SETTEXT, 0, text.constData() );
        editor.send( SCI_ENSUREVISIBLE, 0 );

        QElapsedTimer timer;
        timer.start();
        editor.send( SCI_SETWRAPMODE, SC_WRAP_CHAR );
        editor.send( SCI_ENSUREVISIBLE, kFixtureLines - 1 );
        const double firstMs = timer.nsecsElapsed() / 1e6;

        // 텍스트는 그대로 두고 wrap 만 다시 시킨다. 창 크기를 바꿨을 때와 같은 일이
        // 벌어지는데, 캐시가 살아 있으면 여기서 값을 한다.
        std::vector< double > again;
        for( int round = 0; round < kRepeat; ++round )
        {
            editor.send( SCI_SETWRAPMODE, SC_WRAP_NONE );
            timer.restart();
            editor.send( SCI_SETWRAPMODE, SC_WRAP_CHAR );
            editor.send( SCI_ENSUREVISIBLE, kFixtureLines - 1 );
            again.push_back( timer.nsecsElapsed() / 1e6 );
        }

        PROCESS_MEMORY_COUNTERS after{};
        after.cb = sizeof( after );
        GetProcessMemoryInfo( GetCurrentProcess(), &after, sizeof( after ) );
        const double grewMiB =
            ( double( after.WorkingSetSize ) - double( before.WorkingSetSize ) ) / ( 1024.0 * 1024.0 );

        qInfo().noquote() << QStringLiteral( "%1 %2 %3 %4" )
                                 .arg( QString::fromLatin1( mode.second ), -14 )
                                 .arg( QString::number( firstMs, 'f', 1 ), 12 )
                                 .arg( QString::number( median( again ), 'f', 1 ), 12 )
                                 .arg( QStringLiteral( "%1 MiB" ).arg( grewMiB, 0, 'f', 1 ), 16 );
    }

    QVERIFY( true );
}

QTEST_MAIN(ScintillaTextMetricsTest)

#include "tstScintillaPlatform.moc"
