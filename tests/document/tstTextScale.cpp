#include "stdafx.h"

/// 모듈

/// UIs
#include "text/FindReplaceWidget.h"
#include "text/QTextView.h"

/// 기타 헤더파일
#include "text/ScintillaQtDirectBackend.h"
#include "text/TextDocumentLoader.h"
#include "text/TextMinimap.h"
#include "text/TextScale.h"
#include "text/TextSnapshotSearch.h"

/// 고유 라이브러리
#include "UniqueLibs/document/documentStorageAdapter.hpp"
#include "UniqueLibs/document/documentViewPane.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <Scintilla.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#include <QToolButton>
#include <QtTest>
#include <atomic>
#include <memory>
#include <random>
#include <thread>
#include <vector>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

using hc::document::TextSnapshot;
using Search = TextSnapshotSearch;

namespace
{
    constexpr int Regex = SCFIND_REGEXP | SCFIND_CXX11REGEX;
    using Random = std::mt19937;

    int pick(Random& Source, int Low, int High) { return std::uniform_int_distribution<int>(Low, High)(Source); }

    struct Item
    {
        qint64 start_ = 0, end_ = 0;
        int line_ = 0;
        QByteArray text_;
        bool operator==(const Item&) const = default;
    };

    QByteArray describe(const std::vector<Item>& Items)
    {
        QByteArray Result = QByteArray::number(qint64(Items.size())) + ':';
        for (std::size_t Index = 0; Index < std::min<std::size_t>(Items.size(), 12); ++Index)
            Result += ' ' + QByteArray::number(Items[Index].start_) + '-' + QByteArray::number(Items[Index].end_) + '@' + QByteArray::number(Items[Index].line_)
                + (Items[Index].text_.isEmpty() ? QByteArray() : '=' + Items[Index].text_.toHex());
        return Result;
    }

    // The editor searches the same text; its results are the reference.
    class Editor
    {
    public:
        Editor()
        {
            view_.LoadContent(QString(), QStringLiteral("sample.txt"), QStringLiteral("UTF-8"));
            backend_ = static_cast<ScintillaQtDirectBackend*>(view_.Backend());
            backend_->Send(SCI_SETMODEVENTMASK, SC_MOD_NONE); // nobody listens to this one
        }
        void SetText(const QByteArray& Text)
        {
            text_ = Text;
            backend_->Send(SCI_CLEARALL);
            backend_->Send(SCI_ADDTEXT, quintptr(Text.size()), qintptr(Text.constData()));
            backend_->Send(SCI_EMPTYUNDOBUFFER);
            QCOMPARE(qint64(backend_->Send(SCI_GETLENGTH)), qint64(Text.size()));
        }
        // SCI_SEARCHINTARGET without the match of Scintilla that ends behind the range.
        bool Find(const Search::Query& What, qint64 From, qint64 To, Item& Found)
        {
            backend_->Send(SCI_SETSTATUS, 0);
            backend_->Send(SCI_SETSEARCHFLAGS, quintptr(What.flags_));
            backend_->Send(SCI_SETTARGETRANGE, quintptr(From), To);
            Found.start_ = backend_->Send(SCI_SEARCHINTARGET, quintptr(What.text_.size()), qintptr(What.text_.constData()));
            if (backend_->Send(SCI_GETSTATUS)) failed_ = true;
            if (Found.start_ < 0) return false;
            Found.end_ = backend_->Send(SCI_GETTARGETEND);
            Found.line_ = int(backend_->Send(SCI_LINEFROMPOSITION, quintptr(Found.start_)));
            while (To < text_.size() && (uchar(text_[To]) & 0xc0) == 0x80) ++To;
            return From > To || (What.flags_ & SCFIND_REGEXP) || Found.end_ <= To;
        }
        // The loop of "replace all" in QTextView. Template is filled in by SCI_REPLACETARGETRE.
        std::vector<Item> All(const Search::Query& What, qint64 Start, qint64 End, const QByteArray* Template = nullptr)
        {
            std::vector<Item> Result;
            Item Found;
            failed_ = false;
            for (qint64 At = Start; At < End && Find(What, At, End, Found);) {
                if (Found.end_ <= Found.start_) { At = Found.start_ + 1; continue; }
                if (Template) {
                    backend_->Send(SCI_REPLACETARGETRE, quintptr(Template->size()), qintptr(Template->constData()));
                    const auto From = backend_->Send(SCI_GETTARGETSTART), To = backend_->Send(SCI_GETTARGETEND);
                    Found.text_.resize(To - From);
                    for (auto Index = From; Index < To; ++Index) Found.text_[Index - From] = char(backend_->Send(SCI_GETCHARAT, quintptr(Index)));
                    while (backend_->Send(SCI_CANUNDO)) backend_->Send(SCI_UNDO);
                }
                Result.push_back(Found);
                At = Found.end_;
            }
            return Result;
        }
        qintptr Send(unsigned Message, quintptr W = 0, qintptr L = 0) { return backend_->Send(Message, W, L); }
        bool Failed() const { return failed_; }

    private:
        QTextView view_;
        ScintillaQtDirectBackend* backend_ = nullptr;
        QByteArray text_;
        bool failed_ = false;
    };

    // Pieces cut anywhere, also inside characters and CRLF.
    TextSnapshot fragmented(const QByteArray& Text, Random& Source)
    {
        TextSnapshot Result;
        for (qsizetype At = 0; At < Text.size();) {
            const auto Size = std::min<qsizetype>(Text.size() - At, pick(Source, 1, 90));
            Result = Result.Replace(Result.Size(), 0, Text.mid(At, Size).toStdString());
            At += Size;
        }
        return Result;
    }

    // A visible editor with its find bar.
    struct Shown
    {
        std::unique_ptr<QTextView> view_ = std::make_unique<QTextView>();
        ScintillaQtDirectBackend* backend_ = nullptr;
        FindReplaceWidget* find_ = nullptr;

        explicit Shown(const QByteArray& Text)
        {
            view_->resize(900, 500);
            view_->LoadContent(QString(), QStringLiteral("sample.txt"), QStringLiteral("UTF-8"), Text, {}, {}, QString::fromUtf8(Text).size());
            backend_ = static_cast<ScintillaQtDirectBackend*>(view_->Backend());
            find_ = view_->findChild<FindReplaceWidget*>();
            view_->show();
            QTest::qWait(20);
        }
        void Query(const Search::Query& What, const QByteArray& New = {})
        {
            const auto Set = [this](const char* Name, bool On) { find_->findChild<QToolButton*>(Name)->defaultAction()->setChecked(On); };
            Set("find.W", What.flags_ & SCFIND_WHOLEWORD);
            Set("find.Aa", What.flags_ & SCFIND_MATCHCASE);
            Set("find..*", What.flags_ & SCFIND_REGEXP);
            find_->findChild<QLineEdit*>("find.replacement")->setText(QString::fromUtf8(New));
            find_->SetSearchText(QString::fromUtf8(What.text_));
        }
        void Open(const Search::Query& What, const QByteArray& New = {})
        {
            view_->showFindBar(true);
            find_->setSearchInSelectionChecked(false);
            Query(What, New);
        }
        QString Label() const { return find_->findChild<QLabel*>("find.count")->text(); }
        // The worker threads are idle and their results have arrived.
        bool Settled() const
        {
            if (!QThreadPool::globalInstance()->waitForDone(5000)) return false;
            QCoreApplication::processEvents();
            return true;
        }
        QByteArray Bytes() const { return backend_->textRangeUtf8(0, backend_->documentLength()); }
        // What the editor keeps beside the text agrees with it.
        bool Consistent() const
        {
            return QByteArray::fromStdString(backend_->CaptureTextSnapshot().Bytes()) == Bytes()
                && backend_->CharacterCount() == QString::fromUtf8(Bytes()).size() && view_->lineCount() == backend_->Send(SCI_GETLINECOUNT);
        }
    };

    QByteArray randomText(Random& Source, int Size, bool LongLines, bool Broken)
    {
        static const QList<QByteArray> Words{"alpha", "Beta", "ALPHA", "가나다", "한글", "😀", "ß", "SS", "ſ", "\xe2\x84\xaa", "İ", "a", "aa", "aaaa", "_", "-", ".", " ",
            "\t", " ", "foo", "foobar", "Foo", "x1", "abab", "b", "가", "나", "é", "👨‍👩‍👧", "\xe2\x80\xa8", "\xc2\x85", "0"};
        static const QList<QByteArray> Breaks{"\n", "\r\n", "\r", "\n\n", "\r\r\n", "\n\r"};
        static const QList<QByteArray> Stray{"\x80", "\xbf\xbf\xbf\xbf\xbf", "\xea\xb0", "\xf0\x9f", "\xff", "\xc3"};
        QByteArray Result;
        while (Result.size() < Size) {
            const int Kind = pick(Source, 0, LongLines ? 400 : 12);
            if (Kind == 0) Result += Breaks[pick(Source, 0, int(Breaks.size()) - 1)];
            else if (Broken && Kind == 1) Result += Stray[pick(Source, 0, int(Stray.size()) - 1)];
            else Result += Words[pick(Source, 0, int(Words.size()) - 1)];
        }
        return Result;
    }

    QList<Search::Query> plainQueries()
    {
        QList<Search::Query> Result;
        for (const QByteArray Text : {"a", "aa", "aaa", "abab", "alpha", "ALPHA", "가", "가나", "나다한", "ss", "ß", "s", "k", "foo", "foo\r\n", "\n", "\r", "\r\nalpha", "\n\n", " ",
                 "😀", "i\xcc\x87", "nothing here", "a\xe2\x80\xa8"})
            for (int Flags : {0, SCFIND_MATCHCASE, SCFIND_WHOLEWORD, SCFIND_MATCHCASE | SCFIND_WHOLEWORD, SCFIND_WORDSTART})
                Result.append({Text, Flags});
        return Result;
    }

    QList<Search::Query> regexQueries()
    {
        QList<Search::Query> Result;
        for (const QByteArray Text : {"a+", "^\\w+", "\\w+$", "\\bfoo\\b", "\\Boo", "(a)(b)?", "a*", "^", "$", "\\b", ".", "[가-힣]+", "foo(?=bar)", "foo(?!bar)", "(\\w+)[ \\t](\\w+)", "a.*b",
                 "[^a]+", "\\s+", "(a|aa)+b", "alpha|foo", ".*", ".*?a", "^.*$", "\\W", "(.)\\1", "[[:upper:]]+", "a{2,3}", "\xf0\x9f\x98\x80", "(", "[z-a]"})
            for (int Flags : {Regex, Regex | SCFIND_MATCHCASE})
                Result.append({Text, Flags});
        return Result;
    }
}

class TextScaleTests final : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY(config_.isValid());
        qApp->setProperty("documentViewsConfigDir", config_.path());
        editor_ = std::make_unique<Editor>();
    }
    void cleanupTestCase() { editor_.reset(); }

    // The reading functions of the snapshot against a plain string.
    void snapshotReading()
    {
        Random Source(7);
        for (int Round = 0; Round < 60; ++Round) {
            const auto Text = randomText(Source, pick(Source, 0, 900), Round % 3 == 0, Round % 2 == 0);
            const auto Snapshot = Round % 4 ? fragmented(Text, Source) : TextSnapshot(Text.toStdString());
            const std::string_view Bytes(Text.constData(), std::size_t(Text.size()));
            std::size_t Line = 0;
            for (std::size_t At = 0; At <= Bytes.size() + 1; ++At) {
                if (At && At <= Bytes.size() && (Bytes[At - 1] == '\n' || (Bytes[At - 1] == '\r' && !(At < Bytes.size() && Bytes[At] == '\n')))) ++Line;
                QCOMPARE(Snapshot.LineAt(At), Line);
                QCOMPARE(Snapshot.FindLineBreak(At), std::min(Bytes.find_first_of("\r\n", At), Bytes.size()));
                QCOMPARE(Snapshot.FindLineBreakBefore(At), At ? Bytes.find_last_of("\r\n", At - 1) : std::string_view::npos);
                const auto Piece = Snapshot.PieceAt(At);
                if (At >= Bytes.size()) QVERIFY(Piece.bytes_.empty());
                else QVERIFY(Piece.start_ <= At && At < Piece.start_ + Piece.bytes_.size() && Bytes.substr(Piece.start_, Piece.bytes_.size()) == Piece.bytes_);
            }
            for (int Part = 0; Part < 40; ++Part) {
                const auto Start = std::size_t(pick(Source, 0, int(Bytes.size()) + 3)), Count = std::size_t(pick(Source, 0, 300));
                std::string Read;
                Snapshot.ForEachRange(Start, Count, [&](std::string_view Piece) { Read += Piece; });
                QCOMPARE(Read, std::string(Start < Bytes.size() ? Bytes.substr(Start, Count) : std::string_view()));
            }
        }
    }

    void sameAsEditor_data()
    {
        QTest::addColumn<bool>("Expression");
        QTest::addColumn<bool>("LongLines");
        QTest::addColumn<bool>("Broken");
        for (const bool Expression : {false, true})
            for (const bool LongLines : {false, true})
                for (const bool Broken : {false, true})
                    QTest::addRow("%s, %s lines, %s UTF-8", Expression ? "regex" : "plain", LongLines ? "long" : "short", Broken ? "broken" : "valid")
                        << Expression << LongLines << Broken;
    }
    void sameAsEditor()
    {
        QFETCH(bool, Expression);
        QFETCH(bool, LongLines);
        QFETCH(bool, Broken);
        Random Source(1000 + Expression * 4 + LongLines * 2 + Broken);
        const auto Queries = Expression ? regexQueries() : plainQueries();
        const QList<QByteArray> Templates{"[\\1]\\2\\0", "\\n\\t\\\\\\q\\9\\", ""};
        qint64 Compared = 0;
        for (int Round = 0; Round < (Expression ? 6 : 16); ++Round) {
            const auto Text = randomText(Source, pick(Source, 200, Expression ? 1500 : 5000), LongLines, Broken);
            editor_->SetText(Text);
            const auto Snapshot = Round % 3 ? fragmented(Text, Source) : TextSnapshot(Text.toStdString());
            const auto Position = [&] {
                int At = pick(Source, 0, int(Text.size()));
                // Inside a character is fine, but a stray byte has no agreed end.
                while (Broken && At < Text.size() && (uchar(Text[At]) & 0xc0) == 0x80) ++At;
                return qint64(At);
            };
            for (const auto& Query : Queries) {
                Search Find(Snapshot, Query);
                Find.SetLimits(1LL << pick(Source, 4, 12), pick(Source, 1, 4));
                const auto Where = QStringLiteral("round %1, \"%2\", flags %3").arg(Round).arg(QString::fromUtf8(Query.text_.toPercentEncoding(" .*+?()[]{}\\^$|"))).arg(Query.flags_, 0, 16).toUtf8();

                // All matches of the text and of a part.
                for (int Part = 0; Part < 2; ++Part) {
                    qint64 Start = Part ? Position() : 0, End = Part ? Position() : Text.size();
                    if (Start > End) std::swap(Start, End);
                    const auto Expected = editor_->All(Query, Start, End);
                    std::vector<Item> Actual;
                    const auto Status = Find.ForEach(Start, End, [&](const Search::Match& Hit) { Actual.push_back({Hit.start_, Hit.end_, Hit.line_, {}}); return true; });
                    QVERIFY2(Actual == Expected, Where + "\nexpected " + describe(Expected) + "\nactual   " + describe(Actual));
                    QCOMPARE(Status == Search::Status::Failed, editor_->Failed());
                    QCOMPARE(Find.Count(Start, End).count_, qint64(Expected.size()));
                    Compared += qint64(Expected.size());
                }
                // Next and previous from random places.
                for (int Part = 0; Part < 6; ++Part) {
                    const qint64 From = Position(), To = Part % 2 ? Position() : Part % 4 ? 0 : Text.size();
                    if (From == To) continue;
                    Item Expected;
                    bool Any = editor_->Find(Query, From, To, Expected);
                    const bool Empty = Any && Expected.end_ == Expected.start_;
                    if (From < To) {
                        for (qint64 At = From; Any && Expected.end_ == Expected.start_;) {
                            At = Expected.start_ + 1;
                            Any = At < To && editor_->Find(Query, At, To, Expected);
                        }
                    } else if (Empty) {
                        continue; // the find bar can not step back from an empty match
                    }
                    const auto Result = From < To ? Find.Next(From, To) : Find.Previous(From, To);
                    const Item Actual{Result.match_.start_, Result.match_.end_, Result.match_.line_, {}};
                    const auto Line = Where + (From < To ? " next " : " previous ") + QByteArray::number(From) + ' ' + QByteArray::number(To);
                    QVERIFY2(Result.match_.Found() == Any, Line);
                    if (Any) QVERIFY2(Actual == Expected, Line + "\nexpected " + describe({Expected}) + "\nactual   " + describe({Actual}));
                }
                // Replacements.
                const auto& Template = Templates[Round % Templates.size()];
                const auto Changes = Find.ReplaceAll(0, Text.size(), Template);
                const auto Expected = editor_->All(Query, 0, Text.size(), Expression ? &Template : nullptr);
                std::vector<Item> Actual;
                for (std::size_t Index = 0; Index < Changes.ranges_.size(); ++Index) {
                    const auto Value = Changes.TextAt(Index);
                    if (!Expression) QCOMPARE(QByteArray(Value.data(), qsizetype(Value.size())), Template);
                    Actual.push_back({Changes.ranges_[Index].start_, Changes.ranges_[Index].end_, Expected.size() > Index ? Expected[Index].line_ : 0,
                        Expression ? QByteArray(Value.data(), qsizetype(Value.size())) : QByteArray()});
                }
                QVERIFY2(Actual == Expected, Where + "\nexpected " + describe(Expected) + "\nactual   " + describe(Actual));
            }
        }
        QVERIFY(Compared > 1000);
    }

    // SCI_SEARCHNEXT and SCI_SEARCHPREV start at the selection.
    void sameAsSearchCommands()
    {
        Random Source(5);
        const auto Text = randomText(Source, 4000, false, false);
        editor_->SetText(Text);
        for (const auto& Query : plainQueries()) {
            Search Find(TextSnapshot(Text.toStdString()), Query);
            Find.SetLimits(256, 4);
            for (int Round = 0; Round < 8; ++Round) {
                auto At = qint64(pick(Source, 0, int(Text.size())));
                while (At < Text.size() && (uchar(Text[At]) & 0xc0) == 0x80) ++At;
                for (const bool Forward : {true, false}) {
                    if (At == (Forward ? Text.size() : 0)) continue;
                    editor_->Send(SCI_SETEMPTYSELECTION, quintptr(At));
                    editor_->Send(SCI_SEARCHANCHOR);
                    const qint64 Expected = editor_->Send(Forward ? SCI_SEARCHNEXT : SCI_SEARCHPREV, quintptr(Query.flags_), qintptr(Query.text_.constData()));
                    const auto Actual = Forward ? Find.Next(At, Text.size()) : Find.Previous(At, 0);
                    QCOMPARE(Actual.match_.start_, Expected);
                    if (Expected >= 0) QCOMPARE(Actual.match_.end_, qint64(editor_->Send(SCI_GETSELECTIONEND)));
                }
            }
        }
    }

    // Runs that overlap themselves: where a window goes on depends on all windows before it.
    void overlappingNeedles()
    {
        const QByteArray Text = QByteArray(5001, 'a') + "b" + QByteArray(777, 'a') + "\r\n" + QByteArray("abab").repeated(900) + QByteArray("가").repeated(1001);
        editor_->SetText(Text);
        for (const QByteArray Needle : {"aa", "aaa", "aaaaaaa", "abab", "ababab", "가가", "가가가"})
            for (const int Flags : {0, SCFIND_MATCHCASE})
                for (const qint64 Bytes : {16, 64, 100, 1000}) {
                    const Search::Query Query{Needle, Flags};
                    const auto Expected = editor_->All(Query, 0, Text.size());
                    Search Find(TextSnapshot(Text.toStdString()), Query);
                    Find.SetLimits(Bytes, 4);
                    std::vector<Item> Actual;
                    Find.ForEach(0, Text.size(), [&](const Search::Match& Hit) { Actual.push_back({Hit.start_, Hit.end_, Hit.line_, {}}); return true; });
                    QVERIFY2(Actual == Expected, Needle + "\nexpected " + describe(Expected) + "\nactual   " + describe(Actual));
                }
    }

    void excludedMatches()
    {
        const QByteArray Text = QByteArray("aaa foo foo\r\n").repeated(200);
        editor_->SetText(Text);
        for (const auto& Query : QList<Search::Query>{{"aa", 0}, {"foo", SCFIND_WHOLEWORD}, {"fo+", Regex}}) {
            const auto All = editor_->All(Query, 0, Text.size());
            std::vector<Search::Range> Excluded;
            std::vector<Item> Expected;
            for (std::size_t Index = 0; Index < All.size(); ++Index) {
                if (Index % 3 == 1 || (Index > 20 && Index < 60)) Excluded.insert(Excluded.begin(), {All[Index].start_, All[Index].end_});
                else Expected.push_back(All[Index]);
            }
            Search Find(TextSnapshot(Text.toStdString()), Query, Excluded);
            Find.SetLimits(100, 4);
            std::vector<Item> Actual;
            Find.ForEach(0, Text.size(), [&](const Search::Match& Hit) { Actual.push_back({Hit.start_, Hit.end_, Hit.line_, {}}); return true; });
            QVERIFY2(Actual == Expected, describe(Expected) + '\n' + describe(Actual));
            QCOMPARE(Find.Count(0, Text.size()).count_, qint64(Expected.size()));
            qint64 At = 0;
            for (const auto& Next : Expected) {
                const auto Found = Find.Next(At, Text.size()).match_;
                QCOMPARE(Found.start_, Next.start_);
                At = Found.end_;
            }
            QVERIFY(!Find.Next(At, Text.size()).match_.Found());
            if (Query.text_ == "aa") continue; // from the end the matches of "aaa" are others
            At = Text.size();
            for (auto Last = Expected.rbegin(); Last != Expected.rend(); ++Last) {
                const auto Found = Find.Previous(At, 0).match_;
                QCOMPARE(Found.start_, Last->start_);
                At = Found.start_;
            }
            QVERIFY(!Find.Previous(At, 0).match_.Found());
        }
    }

    // One line, far longer than a window.
    void longLine()
    {
        Random Source(11);
        QByteArray Text = "start ";
        while (Text.size() < 300 * 1024) Text += pick(Source, 0, 40) ? QByteArray("word 단어 ") : QByteArray("foo42 ");
        Text += "END";
        const QByteArray Around = "before\r\n" + Text + "\r\nafter foo1";
        editor_->SetText(Around);
        for (const auto& Query : QList<Search::Query>{{"foo\\d+", Regex}, {"^start.*END$", Regex}, {"\\bEND\\b", Regex}, {"(foo)(\\d+) word", Regex}, {"foo42", SCFIND_WHOLEWORD}, {"단어 FOO", 0}}) {
            Search Find(TextSnapshot(Around.toStdString()), Query);
            Find.SetLimits(4096, 4);
            std::vector<Item> Actual;
            QCOMPARE(Find.ForEach(0, Around.size(), [&](const Search::Match& Hit) { Actual.push_back({Hit.start_, Hit.end_, Hit.line_, {}}); return Actual.size() < 40; }),
                Search::Status::Complete);
            // The editor measures the rest of the line before every match, so only the first ones are compared.
            Item Expected;
            qint64 At = 0;
            for (const auto& Found : Actual) {
                QVERIFY(editor_->Find(Query, At, Around.size(), Expected));
                QCOMPARE(Found, Expected);
                At = Found.end_;
            }
            QVERIFY(!Actual.empty());
            const auto Last = Find.Previous(Around.size(), 0);
            QVERIFY(editor_->Find(Query, Around.size(), 0, Expected));
            QCOMPARE(Last.match_.start_, Expected.start_);
            QCOMPARE(Last.match_.end_, Expected.end_);
        }
    }

    // An expression that needs too many steps ends the search at that line, as in the editor.
    void failingExpression()
    {
        const QByteArray Text = "xxy one\nxxy two\n" + QByteArray(3000, 'x') + "\nxxy three\n";
        editor_->SetText(Text);
        const Search::Query Query{"(x+x+)+y", Regex};
        const auto Expected = editor_->All(Query, 0, Text.size());
        QVERIFY(editor_->Failed());
        QCOMPARE(Expected.size(), std::size_t(2));
        Search Find(TextSnapshot(Text.toStdString()), Query);
        Find.SetLimits(16, 4);
        std::vector<Item> Actual;
        QCOMPARE(Find.ForEach(0, Text.size(), [&](const Search::Match& Hit) { Actual.push_back({Hit.start_, Hit.end_, Hit.line_, {}}); return true; }), Search::Status::Failed);
        QCOMPARE(Actual, Expected);
        QCOMPARE(Search(TextSnapshot(Text.toStdString()), {"(", Regex}).Count(0, Text.size()).status_, Search::Status::Failed);
    }

    void stopAndProgress()
    {
        const QByteArray Text = QByteArray("some line of text\n").repeated(20000);
        const TextSnapshot Snapshot(Text.toStdString());
        for (const auto& Query : QList<Search::Query>{{"nothing", 0}, {"line$", Regex}, {"text", SCFIND_MATCHCASE}, {"nothing|less", Regex}}) {
            Search Find(Snapshot, Query);
            Find.SetLimits(4096, 4);
            std::atomic<qint64> Done{0};
            QCOMPARE(Find.Count(0, Text.size(), {{}, &Done}).status_, Search::Status::Complete);
            QCOMPARE(Done.load(), qint64(Text.size()));
        }
        std::stop_source Stop;
        Search Find(Snapshot, {"line", 0});
        Find.SetLimits(4096, 4);
        qint64 Seen = 0;
        QCOMPARE(Find.ForEach(0, Text.size(), [&](const Search::Match&) { if (++Seen == 500) Stop.request_stop(); return true; }, {Stop.get_token()}), Search::Status::Cancelled);
        QVERIFY(Seen < 20000);
        QCOMPARE(Find.Next(0, Text.size(), {Stop.get_token()}).status_, Search::Status::Cancelled);
        Seen = 0;
        QCOMPARE(Find.ForEach(0, Text.size(), [&](const Search::Match&) { return ++Seen < 7; }), Search::Status::Complete);
        QCOMPARE(Seen, 7);
    }

    // A single search of the expression would take many seconds.
    void stopInsideExpression()
    {
        const std::string Line(8 * 1024 * 1024, 'x');
        const Search Find(TextSnapshot(Line), {"(x+x+)+y", Regex});
        std::stop_source Stop;
        QElapsedTimer Clock;
        std::jthread Timer([&] { std::this_thread::sleep_for(std::chrono::milliseconds(150)); Clock.start(); Stop.request_stop(); });
        const auto Result = Find.Next(0, qint64(Line.size()), {Stop.get_token()});
        const auto Elapsed = Clock.elapsed();
        QCOMPARE(Result.status_, Search::Status::Cancelled);
        QVERIFY2(Elapsed < 200, QByteArray::number(Elapsed));
    }

    // ── 찾기 창 ──

    // Short texts are searched at once, longer ones on worker threads; both select what the editor finds.
    void navigation_data()
    {
        QTest::addColumn<int>("Bytes");
        QTest::newRow("direct") << 60 * 1024;
        QTest::newRow("worker") << 3 * 1024 * 1024;
    }
    void navigation()
    {
        QFETCH(int, Bytes);
        Random Source(21);
        auto Text = randomText(Source, 40 * 1024, false, false);
        while (Text.size() < Bytes) Text += QByteArray("filler 채움 줄\r\n").repeated(3000) + randomText(Source, 3000, false, false);
        Shown View(Text);
        editor_->SetText(Text);
        for (const auto& Query : QList<Search::Query>{{"Foo", SCFIND_MATCHCASE}, {"한글", 0}, {"foo", SCFIND_WHOLEWORD}, {"fo+b", Regex}}) {
            View.Open(Query);
            qint64 Start = 0, End = 0;
            for (int Step = 0; Step < 24; ++Step) {
                // Forward from the start, back over it to the last match, and forward over the end again.
                const bool Forward = Step < 5 || Step >= 14;
                if (Forward) emit View.find_->findNext();
                else emit View.find_->findPrev();
                QTRY_VERIFY(View.Settled());
                Item Expected;
                bool Found = editor_->Find(Query, Forward ? (Step ? End : 0) : Start, Forward ? Text.size() : 0, Expected);
                if (!Found) Found = editor_->Find(Query, Forward ? 0 : Text.size(), Forward ? End : Start, Expected);
                QVERIFY(Found);
                Start = Expected.start_; End = Expected.end_;
                QCOMPARE(View.backend_->selectionStartPos(), Start);
                QCOMPARE(View.backend_->selectionEndPos(), End);
            }
            const auto Count = editor_->All(Query, 0, Text.size()).size();
            QTRY_COMPARE(std::size_t(View.view_->Minimap()->Search().Count()), Count);
            QTRY_VERIFY(View.Label().endsWith(QString::number(Count)));
        }
    }

    // A result that arrives after an edit, another query, another document or closing must change nothing.
    void lateResults()
    {
        QByteArray Text = QByteArray("some line of text\r\n").repeated(400000) + "the needle";
        const Search::Query Query{"needle", Regex};
        for (int Case = 0; Case < 5; ++Case) {
            Shown View(Text);
            View.Open(Query);
            View.backend_->setSelectionByPos(5, 5);
            emit View.find_->findNext();
            QCOMPARE(View.backend_->selectionStartPos(), 5);
            if (Case == 0) View.backend_->Send(SCI_INSERTTEXT, 100, qintptr("x"));
            else if (Case == 1) View.find_->SetSearchText("nothing like this");
            else if (Case == 2) emit View.find_->CancelRequested();
            else if (Case == 3) QVERIFY(View.view_->LoadContent(QString(), "other.txt", "UTF-8", QByteArray(Text).replace("needle", "noodle"), {}, {}, Text.size()));
            else {
                QElapsedTimer Clock;
                Clock.start();
                View.view_.reset();
                QVERIFY2(Clock.elapsed() < 200, QByteArray::number(Clock.elapsed()));
            }
            QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
            QTest::qWait(50);
            if (Case == 3) QVERIFY(View.backend_->selectionStartPos() == 0);
            else if (Case < 3) QCOMPARE(View.backend_->selectionStartPos(), 5);
        }
    }

    void progressAndCancel()
    {
        Shown View("start\n" + QByteArray(6 * 1024 * 1024, 'x'));
        auto* Cancel = View.find_->findChild<QToolButton*>("find.cancel");
        QVERIFY(Cancel && !Cancel->isVisible());
        View.Open({"(x+x+)+y", Regex});
        emit View.find_->findNext();
        QTRY_VERIFY(Cancel->isVisible());
        QVERIFY2(View.Label().contains('%'), qPrintable(View.Label()));
        QElapsedTimer Clock;
        Clock.start();
        Cancel->click();
        QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
        QVERIFY2(Clock.elapsed() < 200, QByteArray::number(Clock.elapsed()));
        QVERIFY(!Cancel->isVisible());
        QVERIFY(!View.Label().contains('%'));
    }

    void replaceAll_data()
    {
        QTest::addColumn<int>("Bytes");
        QTest::addColumn<QByteArray>("Needle");
        QTest::addColumn<int>("Flags");
        QTest::addColumn<QByteArray>("New");
        for (const int Bytes : {30 * 1024, 5 * 1024 * 1024}) {
            QTest::addRow("%d plain", Bytes) << Bytes << QByteArray("line") << 0 << QByteArray("줄😀");
            QTest::addRow("%d shorter", Bytes) << Bytes << QByteArray("한글") << SCFIND_MATCHCASE << QByteArray("");
            QTest::addRow("%d lines", Bytes) << Bytes << QByteArray("(\\w+) end") << Regex << QByteArray("\\1\\n\\1");
        }
    }
    void replaceAll()
    {
        QFETCH(int, Bytes);
        QFETCH(QByteArray, Needle);
        QFETCH(int, Flags);
        QFETCH(QByteArray, New);
        QByteArray Text = "first line\r\nMARK 한글 line end\n";
        for (int Line = 0; Text.size() < Bytes; ++Line) Text += "Line " + QByteArray::number(Line) + " 한글 text end\r\n";
        Shown View(Text);
        editor_->SetText(Text);
        const Search::Query Query{Needle, Flags};
        QByteArray Expected;
        qint64 At = 0;
        const bool Expression = Flags & SCFIND_REGEXP;
        // The editor works out one replacement at a time; doing so for a large text takes minutes, and all lines are alike.
        for (const auto& Hit : editor_->All(Query, 0, Text.size())) {
            const auto Old = Text.mid(Hit.start_, Hit.end_ - Hit.start_);
            Expected += Text.mid(At, Hit.start_ - At);
            Expected += Expression ? Old.chopped(4) + '\n' + Old.chopped(4) : New;
            At = Hit.end_;
        }
        Expected += Text.mid(At);

        const auto Mark = Text.indexOf("MARK");
        View.backend_->setSelectionByPos(Mark, Mark);
        View.backend_->Send(SCI_SETSAVEPOINT);
        View.Open(Query, New);
        QSignalSpy Changed(View.view_.get(), &QTextView::ContentChanged), Edited(View.backend_, &ITextEditorBackend::textEdited);
        emit View.find_->replaceAllRequested();
        for (int Wait = 0; Wait < 2000 && !Changed.count(); ++Wait) {
            // The text belongs to the replacement until it is done.
            if (View.backend_->isReadOnly()) {
                QTest::keyClick(View.backend_->widget(), Qt::Key_A);
                QCOMPARE(View.backend_->CaptureTextSnapshot().Size(), std::size_t(Text.size()));
            }
            QTest::qWait(1);
        }
        QCOMPARE(Changed.count(), 1);
        QCOMPARE(Edited.count(), 1);
        QVERIFY(!View.backend_->isReadOnly());
        QVERIFY(View.Bytes() == Expected);
        QVERIFY(View.Consistent());
        QVERIFY(View.backend_->isModified());
        View.view_->hideFindBar();
        QCOMPARE(View.backend_->selectionStartPos(), Expected.indexOf("MARK"));

        View.backend_->Send(SCI_UNDO);
        QVERIFY(View.Bytes() == Text);
        QVERIFY(View.Consistent());
        QVERIFY(!View.backend_->Send(SCI_CANUNDO));
        QVERIFY(!View.backend_->isModified());
        View.backend_->Send(SCI_REDO);
        QVERIFY(View.Bytes() == Expected);
        QVERIFY(View.Consistent());
    }

    void cancelReplaceAll()
    {
        const auto Text = QByteArray("one two one\n").repeated(500000);
        Shown View(Text);
        View.backend_->setSelectionByPos(24, 27);
        View.backend_->Send(SCI_SETSAVEPOINT);
        View.Open({"one", SCFIND_MATCHCASE}, "three");
        emit View.find_->replaceAllRequested();
        QTRY_VERIFY(View.backend_->documentLength() > Text.size() + 1000);
        QVERIFY(View.backend_->isReadOnly());
        QTRY_VERIFY(View.Label().contains('%'));
        QElapsedTimer Clock;
        Clock.start();
        emit View.find_->CancelRequested();
        qInfo("taken back within %lld ms", Clock.elapsed());
        QVERIFY(!View.backend_->isReadOnly());
        QVERIFY(View.Bytes() == Text);
        QVERIFY(View.Consistent());
        QVERIFY(!View.backend_->isModified());
        QVERIFY(!View.backend_->Send(SCI_CANUNDO));
        // Ctrl+Y must not bring half of the replacement back.
        QVERIFY(!View.backend_->Send(SCI_CANREDO));
        QCOMPARE(View.backend_->selectionStartPos(), 24);
        QCOMPARE(View.backend_->selectionEndPos(), 27);
        QTRY_COMPARE(View.view_->Minimap()->Search().Count(), 1000000);
        // Closing the find bar cancels as well.
        emit View.find_->replaceAllRequested();
        QTRY_VERIFY(View.backend_->documentLength() > Text.size() + 1000);
        View.view_->hideFindBar();
        QVERIFY(View.Bytes() == Text);
        // So does turning the document read-only: while matches are looked for, and while they are replaced.
        for (const bool Started : {false, true}) {
            View.Open({"one", SCFIND_MATCHCASE}, "three");
            emit View.find_->replaceAllRequested();
            if (Started) QTRY_VERIFY(View.backend_->documentLength() > Text.size() + 1000);
            View.view_->setReadOnly(true);
            QTest::qWait(300);
            QVERIFY(View.Bytes() == Text);
            QVERIFY(View.backend_->isReadOnly());
            View.view_->setReadOnly(false);
            QVERIFY(!View.backend_->isReadOnly());
        }
        // New settings leave the document closed to edits until the replacement is done.
        emit View.find_->replaceAllRequested();
        QTRY_VERIFY(View.backend_->documentLength() > Text.size() + 1000);
        View.view_->setTabWidth(View.view_->tabWidth() == 2 ? 4 : 2);
        QVERIFY(View.backend_->isReadOnly());
        View.view_->hideFindBar();
        QVERIFY(View.Bytes() == Text);
        QVERIFY(!View.backend_->isReadOnly());
        // So does another document.
        View.Open({"one", SCFIND_MATCHCASE}, "three");
        emit View.find_->replaceAllRequested();
        QTRY_VERIFY(View.backend_->documentLength() > Text.size() + 1000);
        QVERIFY(View.view_->LoadContent("short one", "other.txt", "UTF-8"));
        QTest::qWait(50);
        QCOMPARE(View.Bytes(), QByteArray("short one"));
        QVERIFY(View.Consistent());
    }

    void replaceSelectionAndExcluded()
    {
        const auto Line = QByteArray("foo bar foo\n");
        const auto Text = Line.repeated(200000);
        Shown View(Text);
        const qint64 From = Line.size() * 10, To = Line.size() * 150000;
        View.backend_->setSelectionByPos(From, To);
        View.view_->showFindBar(true, true);
        View.Query({"foo", 0}, "x");
        QVERIFY(View.find_->isSearchInSelection());
        emit View.find_->findNext();
        QTRY_VERIFY(View.Settled());
        emit View.find_->findNext();
        QTRY_VERIFY(View.Settled());
        emit View.find_->excludeRequested(); // the second match of the selection
        QSignalSpy Changed(View.view_.get(), &QTextView::ContentChanged);
        emit View.find_->replaceAllRequested();
        QTRY_COMPARE(Changed.count(), 1);
        const auto Expected = Line.repeated(10) + "x bar foo\n" + QByteArray("x bar x\n").repeated(149989) + Line.repeated(50000);
        QVERIFY(View.Bytes() == Expected);
        QCOMPARE(View.find_->selectionRangeStart(), From);
        QCOMPARE(View.find_->selectionRangeEnd(), qint64(Expected.size() - Line.size() * 50000));
    }

    // What the document pane saves is the text after a replacement and after undoing it.
    void paneSnapshot_data()
    {
        QTest::addColumn<QByteArray>("Bytes");
        QTest::addColumn<QByteArray>("After");
        const QByteArray Line = "one 두 one\r\n", New = "2 두 2\r\n";
        for (const int Lines : {40, 300000}) {
            QTest::addRow("UTF-8, %d", Lines) << Line.repeated(Lines) << New.repeated(Lines);
            QTest::addRow("UTF-8 with mark, %d", Lines) << "\xef\xbb\xbf" + Line.repeated(Lines) << "\xef\xbb\xbf" + New.repeated(Lines);
        }
        const QByteArray Korean = "one \xb5\xce \xc7\xd1\xb1\xdb \xb9\xae\xbc\xad one\r\n";
        for (const int Lines : {40, 100000}) QTest::addRow("CP949, %d", Lines) << Korean.repeated(Lines) << QByteArray(Korean).replace("one", "2").repeated(Lines);
    }
    void paneSnapshot()
    {
        QFETCH(QByteArray, Bytes);
        QFETCH(QByteArray, After);
        hc::document::TextInput Input;
        Input.path_ = config_.filePath("pane.txt");
        Input.bytes_ = Bytes;
        const auto Decoded = hc::document::DecodeTextInput(std::move(Input));
        QVERIFY(Decoded.HasValue());
        hc::document::DocumentViewPane Pane;
        QVERIFY(Pane.Load(Decoded.Value(), false));
        Pane.resize(900, 500);
        Pane.show();
        auto* View = Pane.findChild<QTextView*>();
        QVERIFY(View);
        auto* Find = View->findChild<FindReplaceWidget*>();
        const auto Saved = [&Pane] { return QByteArray::fromStdString(Pane.CaptureTextSnapshot().SerializedBytes()); };
        QVERIFY(Saved() == Bytes);
        View->showFindBar(true);
        Find->findChild<QLineEdit*>("find.replacement")->setText("2");
        Find->SetSearchText("one");
        QSignalSpy Changed(&Pane, &hc::document::DocumentViewPane::ContentChanged);
        emit Find->replaceAllRequested();
        QTRY_COMPARE(Changed.count(), 1);
        QVERIFY(Saved() == After);
        static_cast<ScintillaQtDirectBackend*>(View->Backend())->Send(SCI_UNDO);
        QVERIFY(Saved() == Bytes);
        // The call for automation returns with the finished text.
        View->replaceAll("one", "2");
        QVERIFY(Saved() == After);
        static_cast<ScintillaQtDirectBackend*>(View->Backend())->Send(SCI_UNDO);
        QVERIFY(Saved() == Bytes);
    }

    void replacementTooLarge()
    {
        auto& Scale = hc::text::Scale::Current();
        const auto Restore = qScopeGuard([&Scale, Old = Scale.maximum_] { Scale.maximum_ = Old; });
        const auto Text = QByteArray("one two\n").repeated(1000);
        Shown View(Text);
        Scale.maximum_ = Text.size() + 1500;
        View.Open({"one", 0}, "three");
        bool Told = false;
        QTimer::singleShot(0, this, [&Told] {
            if (auto* Dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) { Told = true; Dialog->reject(); }
        });
        emit View.find_->replaceAllRequested();
        QVERIFY(Told);
        QVERIFY(View.Bytes() == Text);
        QVERIFY(!View.backend_->Send(SCI_CANUNDO));
        View.Query({"one", 0}, "four"); // 1000 bytes more fit
        emit View.find_->replaceAllRequested();
        QCOMPARE(View.Bytes(), QByteArray("four two\n").repeated(1000));
    }

    // Long lines shown in parts: the real text is searched and the matches are selected where it is shown.
    void lineParts()
    {
        auto& Scale = hc::text::Scale::Current();
        const auto Restore = qScopeGuard([&Scale, Old = Scale] { Scale = Old; });
        Scale.longLine_ = 4096;
        Scale.longLinePart_ = 1024;
        const auto Source = "head needle\r\n" + QByteArray("0123 needle 한글 ").repeated(3000) + "\r\nlast needle";
        hc::text::LineParts Parts;
        const auto Loaded = hc::text::TextDocumentLoader::LoadParts(std::string_view(Source.constData(), std::size_t(Source.size())), Parts, {});
        QVERIFY(Loaded && !Parts.Empty());
        Shown View("x");
        QVERIFY(View.view_->LoadContent(QString(), "long.txt", "UTF-8", Source, {}, {}, QString::fromUtf8(Source).size(), Loaded));
        View.view_->SetLineParts(Parts, false, TextSnapshot(Source.toStdString()));
        editor_->SetText(Source);
        int Split = 0;
        for (const auto& Query : QList<Search::Query>{{"needle", 0}, {"needle 한글 0123", SCFIND_MATCHCASE}, {"needle 한글 \\d+", Regex}, {"^\\d+", Regex}}) {
            const auto Expected = editor_->All(Query, 0, Source.size());
            View.Open(Query);
            View.backend_->setSelectionByPos(0, 0);
            for (std::size_t Index = 0; Index < std::min<std::size_t>(Expected.size(), 200); ++Index) {
                emit View.find_->findNext();
                QTRY_VERIFY(View.Settled());
                const auto Start = Parts.ToDisplay(Expected[Index].start_), End = Parts.ToDisplay(Expected[Index].end_ - 1) + 1;
                QCOMPARE(View.backend_->selectionStartPos(), Start);
                QCOMPARE(View.backend_->selectionEndPos(), End);
                const auto Shown = View.backend_->textRangeUtf8(Start, End);
                Split += Shown.contains('\n');
                QCOMPARE(QByteArray::fromStdString(Parts.Strip(Shown.toStdString(), Start)), Source.mid(Expected[Index].start_, Expected[Index].end_ - Expected[Index].start_));
            }
            QTRY_COMPARE(std::size_t(View.view_->Minimap()->Search().Count()), Expected.size());
            for (const auto& Hit : View.view_->Minimap()->Search().Hits())
                QCOMPARE(Hit.line_, View.backend_->lineFromPosition(Hit.start_));
        }
        QVERIFY(Split > 0);
    }

    void prefixPreview()
    {
        Shown View(QByteArray("word\n").repeated(20));
        View.Open({"word", 0});
        QTRY_COMPARE(View.Label(), QStringLiteral("20개"));
        View.view_->hideFindBar();
        View.view_->SetPrefixPreview(1000000);
        View.Open({"word", 0});
        QTRY_VERIFY2(View.Label().contains(QStringLiteral("앞부분")) && View.Label().contains("20"), qPrintable(View.Label()));
    }

    // Time of the parts that run on the UI thread; HC_LARGE_TEXT_TESTS=1 only.
    void largeReplacement()
    {
        if (qEnvironmentVariableIntValue("HC_LARGE_TEXT_TESTS") != 1) QSKIP("HC_LARGE_TEXT_TESTS is not set");
        QByteArray Text;
        for (int Line = 0; Text.size() < 64 * 1024 * 1024; ++Line) Text += "2026-12-23 [worker] 요청 처리 완료 id=" + QByteArray::number(Line) + " Status OK elapsed 12 ms, retry status pending; end of the line here\r\n";
        Shown View(Text);
        View.Open({"status", 0}, "state");
        QSignalSpy Changed(View.view_.get(), &QTextView::ContentChanged);
        QElapsedTimer Total, Turn;
        qint64 Longest = 0;
        QTimer Beat;
        connect(&Beat, &QTimer::timeout, this, [&] { Longest = std::max(Longest, Turn.restart()); });
        Beat.start(1);
        Turn.start(); Total.start();
        emit View.find_->replaceAllRequested();
        QTRY_COMPARE_WITH_TIMEOUT(Changed.count(), 1, 60000);
        const auto Took = Total.elapsed();
        const auto After = View.Bytes();
        qInfo("64 MiB: %lld replaced in %lld ms, longest pause of the UI thread %lld ms", qint64(Text.size() - After.size()), Took, Longest);
        QVERIFY(After == QByteArray(Text).replace("Status", "state").replace("status", "state"));
        QVERIFY(View.Consistent());
        Total.restart();
        View.backend_->Send(SCI_UNDO);
        qInfo("undo %lld ms", Total.elapsed());
        QVERIFY(View.Bytes() == Text);
        QVERIFY(View.Consistent());
        // Cancelling late has the most to take back.
        emit View.find_->replaceAllRequested();
        QTRY_VERIFY_WITH_TIMEOUT(QRegularExpression(QStringLiteral("바꾸는 중 9\\d%")).match(View.Label()).hasMatch(), 60000);
        const auto Shorter = Text.size() - View.backend_->documentLength(); // one byte for each match
        QVERIFY(Shorter > 100000);
        Total.restart();
        emit View.find_->CancelRequested();
        qInfo("cancelled after %lld replacements: %lld ms", qint64(Shorter), Total.elapsed());
        QVERIFY(View.Bytes() == Text);
        QVERIFY(View.Consistent());
    }

    // Time, memory and stop delay on a large text; HC_LARGE_TEXT_TESTS=1 only.
    void largeText()
    {
        if (qEnvironmentVariableIntValue("HC_LARGE_TEXT_TESTS") != 1) QSKIP("HC_LARGE_TEXT_TESTS is not set");
        const qint64 Size = 256LL * 1024 * 1024;
        std::string Text;
        Text.reserve(std::size_t(Size) + 256);
        for (int Line = 0; qint64(Text.size()) < Size; ++Line)
            Text += "2026-12-23 21:" + std::to_string(Line % 60) + " [worker-" + std::to_string(Line % 17) + "] 요청 처리 완료 id=" + std::to_string(Line) + " Status OK elapsed 12 ms\r\n";
        Text += "the Needle is here";
        const auto Length = qint64(Text.size());
        const TextSnapshot Snapshot(std::move(Text));
        const auto Private = [] {
            PROCESS_MEMORY_COUNTERS_EX Counters{};
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&Counters), sizeof(Counters));
            return qint64(Counters.PrivateUsage);
        };
        struct Case { const char* name_; Search::Query query_; };
        for (const auto& [Name, Query] : QList<Case>{{"plain, match case", {"Needle", SCFIND_MATCHCASE}}, {"plain", {"needle", 0}}, {"whole word, many", {"status", SCFIND_WHOLEWORD}},
                 {"regex", {"need\\w+", Regex}}, {"regex, many", {"id=(\\d+)", Regex}}}) {
            for (const int Threads : {1, 4}) {
                Search Find(Snapshot, Query);
                Find.SetLimits(1024 * 1024, Threads);
                const qint64 Before = Private();
                std::atomic<qint64> Peak{Before};
                qint64 Milliseconds = 0;
                Search::CountResult Result;
                {
                    std::jthread Watch([&](std::stop_token Stop) {
                        while (!Stop.stop_requested()) {
                            Peak = std::max(Peak.load(), Private());
                            std::this_thread::sleep_for(std::chrono::milliseconds(2));
                        }
                    });
                    QElapsedTimer Clock;
                    Clock.start();
                    Result = Find.Count(0, Length);
                    Milliseconds = Clock.elapsed();
                }
                const qint64 Extra = (Peak - Before) / 1024;
                qInfo("%s, %d threads: %lld matches, %lld ms, +%lld KiB", Name, Threads, Result.count_, Milliseconds, Extra);
                QCOMPARE(Result.status_, Search::Status::Complete);
                QVERIFY(Result.count_ > 0);
                QVERIFY(Extra < 64 * 1024);
            }
            qint64 Slowest = 0;
            for (const int Delay : {5, 20, 60}) {
                std::stop_source Stop;
                std::atomic<bool> Requested{false};
                QElapsedTimer Clock;
                std::jthread Timer([&] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(Delay));
                    Clock.start();
                    Requested = true;
                    Stop.request_stop();
                });
                const auto Status = Search(Snapshot, Query).Count(0, Length, {Stop.get_token()}).status_;
                if (Requested && Status == Search::Status::Cancelled) Slowest = std::max(Slowest, Clock.elapsed());
            }
            qInfo("%s: stopped within %lld ms", Name, Slowest);
            QVERIFY(Slowest < 200);
        }
        Search Find(Snapshot, {"Status OK", 0});
        QElapsedTimer Clock;
        Clock.start();
        QVERIFY(Find.Next(Length / 2, Length).match_.Found());
        QVERIFY(Find.Previous(Length / 2, 0).match_.Found());
        qInfo("nearby next and previous: %lld us", Clock.nsecsElapsed() / 1000);
    }

private:
    QTemporaryDir config_;
    std::unique_ptr<Editor> editor_;
};

int main(int Argc, char** Argv)
{
    QApplication App(Argc, Argv);
    TextScaleTests Tests;
    return QTest::qExec(&Tests, Argc, Argv);
}
#include "tstTextScale.moc"
