#include "stdafx.h"

/// 모듈
#include "UniqueLibs/document/documentSettingsDialog.hpp"
#include "UniqueLibs/document/documentShortcutRegistry.hpp"
#include "UniqueLibs/document/documentThemeAdapter.hpp"
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "UniqueLibs/document/textContextMenu.hpp"
#include "text/WordMarks.h"

/// UIs
#include "text/FindReplaceWidget.h"
#include "text/QTextView.h"
#include "text/TextMinimapWidget.h"
#include "text/TextOverviewRuler.h"

/// 기타 헤더파일
#include "core/AppSettings.h"
#include "core/ThemeManager.h"
#include "text/ScintillaQtDirectBackend.h"
#include "text/TextMinimap.h"
#include "text/TextMinimapSettings.h"

/// 고유 라이브러리
#include "UniqueLibs/bundledFonts.hpp"
#include "UniqueLibs/settings/unifiedConfig.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <Scintilla.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/MarkBar.h>
#include <fmwidgets/SegmentedControl.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractScrollArea>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGroupBox>
#include <QKeySequenceEdit>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>
#include <QtCore/private/qzipwriter_p.h>
#include <iostream>
#include <memory>

using namespace hc::document;

namespace
{
    constexpr int SameWord = WordMarkSettings::OccurrenceIndicator;
    constexpr int markId(int Slot) { return WordMarkSettings::MarkIndicator + Slot; }

    using Ranges = QList<QPair<int, int>>;

    // Times every event that the event loop delivers, for the measurement in pauses().
    class TimedApplication final : public QApplication
    {
    public:
        using QApplication::QApplication;
        qint64 longest_ = 0;
        QString where_;
        bool notify(QObject* Receiver, QEvent* Event) override
        {
            if (depth_++) { const bool Result = QApplication::notify(Receiver, Event); --depth_; return Result; }
            const QString Name = QStringLiteral("%1 event %2").arg(QLatin1String(Receiver->metaObject()->className())).arg(int(Event->type()));
            QElapsedTimer Clock; Clock.start();
            const bool Result = QApplication::notify(Receiver, Event);
            const qint64 Taken = Clock.nsecsElapsed() / 1000;
            if (Taken > longest_) { longest_ = Taken; where_ = Name; }
            --depth_;
            return Result;
        }

    private:
        int depth_ = 0;
    };

    struct Editor
    {
        std::unique_ptr<QTextView> view_;
        ScintillaQtDirectBackend* backend_ = nullptr;
        WordMarks* marks_ = nullptr;

        qintptr Send(unsigned Message, quintptr W = 0, qintptr L = 0) const { return backend_->Send(Message, W, L); }
        void Caret(qint64 Position) const { backend_->setSelectionByPos(int(Position), int(Position)); }
        void Select(qint64 Start, qint64 End) const { backend_->setSelectionByPos(int(Start), int(End)); }
        fm::ui::MarkBar* Bar() const { return view_->findChild<fm::ui::MarkBar*>(); }
        bool Settle() const { return QTest::qWaitFor([this] { return marks_->Idle(); }, 60000); }
        int Count(int Index) const { return marks_->Marks()[Index].track_.found_.Count(); }
        // The ranges that carry an indicator. Adjacent matches of one indicator join.
        Ranges Shown(int Indicator, qint64 Start = 0, qint64 End = -1) const
        {
            Ranges Result;
            if (End < 0) End = Send(SCI_GETLENGTH);
            for (qint64 At = Start; At < End; ++At) {
                if (!Send(SCI_INDICATORVALUEAT, quintptr(Indicator), qintptr(At))) continue;
                if (!Result.isEmpty() && Result.last().second == At) ++Result.last().second;
                else Result.append({int(At), int(At) + 1});
            }
            return Result;
        }
    };

    Editor open(const QString& Text, QSize Size = {900, 600}, const QString& Name = QStringLiteral("sample.txt"))
    {
        Editor Result;
        Result.view_ = std::make_unique<QTextView>();
        Result.view_->LoadContent(Text, Name, QStringLiteral("UTF-8"));
        Result.view_->resize(Size);
        Result.view_->show();
        if (!QTest::qWaitForWindowExposed(Result.view_.get()))
            qWarning("window not exposed");
        Result.backend_ = static_cast<ScintillaQtDirectBackend*>(Result.view_->Backend());
        Result.marks_ = Result.view_->Marks();
        // Without preferences the view keeps a font that is slow to paint and unreadable.
        Result.view_->setEditorFont(QFont(QStringLiteral("D2Coding"), 11));
        QCoreApplication::processEvents();
        return Result;
    }

    void store(const WordMarkSettings& Settings)
    {
        {
            AppSettings Stored;
            const auto Data = Settings.ToJson();
            for (const auto* Section : {"occurrence", "marks"}) {
                const auto Values = Data[QLatin1String(Section)].toObject();
                for (auto It = Values.begin(); It != Values.end(); ++It)
                    Stored.setValue(QStringLiteral("textView/wordMarks/%1/%2").arg(QLatin1String(Section), It.key()), It.value().toVariant());
            }
        }
        WordMarkSettingsNotifier::Instance().Notify();
    }

    void write(const QString& Path, const QByteArray& Data)
    {
        QFile File(Path);
        QVERIFY(File.open(QIODevice::WriteOnly));
        QCOMPARE(File.write(Data), Data.size());
    }

    void writeBook(const QString& Path)
    {
        QZipWriter Zip(Path);
        Zip.setCompressionPolicy(QZipWriter::NeverCompress);
        Zip.addFile("mimetype", "application/epub+zip");
        Zip.addFile("META-INF/container.xml", R"(<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container" version="1.0"><rootfiles><rootfile full-path="EPUB/content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>)");
        Zip.addFile("EPUB/content.opf", R"(<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="id">marks</dc:identifier><dc:title>Marks</dc:title><dc:language>en</dc:language><meta property="dcterms:modified">2026-12-23T00:00:00Z</meta></metadata><manifest><item id="one" href="one.xhtml" media-type="application/xhtml+xml"/><item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/></manifest><spine><itemref idref="one"/></spine></package>)");
        Zip.addFile("EPUB/nav.xhtml", R"(<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops"><head><title>Contents</title></head><body><nav epub:type="toc"><ol><li><a href="one.xhtml">First</a></li></ol></nav></body></html>)");
        Zip.addFile("EPUB/one.xhtml", "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>Chapter</title></head><body>\n<p>foo bar foo</p>\n</body></html>");
        Zip.close();
        QCOMPARE(Zip.status(), QZipWriter::NoError);
    }

    QString menuText(const QMenu& Menu)
    {
        QStringList Result;
        for (const auto* Action : Menu.actions())
            Result.append(Action->isSeparator() ? QStringLiteral("-")
                : Action->text() + QLatin1Char('|') + Action->shortcut().toString(QKeySequence::PortableText) + (Action->isEnabled() ? "" : "|off"));
        return Result.join(QLatin1Char('\n'));
    }
}

class WordMarksTests final : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY(config_.isValid());
        qApp->setProperty("documentViewsConfigDir", config_.path());
    }

    void init() { store(WordMarkSettings::FromJson({})); }

    // ── 설정 ──

    void settingsFallBackOneByOne()
    {
        const auto Defaults = WordMarkSettings::FromJson({});
        QVERIFY(Defaults.occurrence_ && !Defaults.selectionOnly_ && Defaults.occurrenceCase_ && Defaults.occurrenceWord_);
        QVERIFY(Defaults.markCase_ && !Defaults.markWord_ && Defaults.markMap_ && Defaults.markBar_);
        QVERIFY(!Defaults.occurrenceColor_.isValid());
        QCOMPARE(Defaults.colors_[0], QColor(0xE8, 0xB1, 0x00));
        QCOMPARE(Defaults.colors_[4], QColor(0x9A, 0x5B, 0xE0));
        QVERIFY(WordMarkSettings::FromJson(Defaults.ToJson()) == Defaults);
        const auto Broken = WordMarkSettings::FromJson({{"occurrence", QJsonObject{{"enabled", "no"}, {"shape", "star"}, {"color", "nothing"}, {"case", false}}},
            {"marks", QJsonObject{{"color2", "#zzz"}, {"color3", "#112233"}, {"bar", 3}, {"shape", "underline"}}}});
        QVERIFY(Broken.occurrence_ && !Broken.occurrenceCase_ && Broken.markBar_);
        QCOMPARE(Broken.occurrenceShape_, WordMarkSettings::Shape::Both);
        QCOMPARE(Broken.markShape_, WordMarkSettings::Shape::Underline);
        QVERIFY(!Broken.occurrenceColor_.isValid());
        QCOMPARE(Broken.colors_[1], Defaults.colors_[1]);
        QCOMPARE(Broken.colors_[2], QColor(0x11, 0x22, 0x33));
        QVERIFY(WordMarkSettings::FromJson(Broken.ToJson()) == Broken);
    }

    void indicatorStyles()
    {
        auto E = open("foo foo");
        QCOMPARE(E.Send(SCI_INDICGETSTYLE, markId(0)), qintptr(INDIC_STRAIGHTBOX));
        const bool Dark = ThemeManager::instance().currentTheme() == ThemeManager::Dark;
        QCOMPARE(E.Send(SCI_INDICGETALPHA, markId(0)), qintptr(Dark ? 56 : 64));
        QCOMPARE(E.Send(SCI_INDICGETOUTLINEALPHA, markId(0)), qintptr(210));
        QCOMPARE(E.Send(SCI_INDICGETUNDER, markId(0)), qintptr(1));
        auto Settings = WordMarkSettings::Load();
        Settings.markShape_ = WordMarkSettings::Shape::Underline;
        Settings.occurrenceShape_ = WordMarkSettings::Shape::Frame;
        Settings.colors_[0] = QColor(1, 2, 3);
        store(Settings);
        QCOMPARE(E.Send(SCI_INDICGETSTYLE, markId(0)), qintptr(INDIC_PLAIN));
        QCOMPARE(E.Send(SCI_INDICGETFORE, markId(0)), qintptr(0x030201));
        QCOMPARE(E.Send(SCI_INDICGETALPHA, SameWord), qintptr(0));
        QCOMPARE(E.Send(SCI_INDICGETOUTLINEALPHA, SameWord), qintptr(Dark ? 150 : 135));
        const auto Ink = E.Send(SCI_INDICGETFORE, SameWord);
        const auto Before = ThemeManager::instance().currentTheme();
        const auto Restore = qScopeGuard([Before] { ThemeManager::instance().setTheme(Before); });
        ThemeManager::instance().setTheme(Before == ThemeManager::Dark ? ThemeManager::Light : ThemeManager::Dark);
        E.view_->setTheme(Before == ThemeManager::Dark ? QBaseView::Light : QBaseView::Dark);
        QVERIFY(E.Send(SCI_INDICGETFORE, SameWord) != Ink);
    }

    // ── 같은 단어 강조 ──

    void sameWordFollowsCaret()
    {
        auto E = open("foo bar foo\nfood Foo foo bar\nlast");
        QTest::qWait(400);
        QVERIFY(E.Shown(SameWord).isEmpty()); // nothing until the caret moves
        E.Caret(1);
        QTRY_COMPARE(E.Shown(SameWord), (Ranges{{0, 3}, {8, 11}, {21, 24}}));
        QCOMPARE(E.marks_->OccurrenceText(), QString("foo"));
        E.Caret(5);
        QVERIFY(E.marks_->OccurrenceText().isEmpty()); // the old word goes at once
        QTRY_COMPARE(E.Shown(SameWord), (Ranges{{4, 7}, {25, 28}}));
        E.Caret(31); // "last" occurs once
        QVERIFY(E.Settle());
        QVERIFY(E.Shown(SameWord).isEmpty());
        // Part of a word drops the whole-word rule.
        E.Select(12, 15);
        QTRY_COMPARE(E.Shown(SameWord), (Ranges{{0, 3}, {8, 11}, {12, 15}, {21, 24}}));
        E.Select(0, 20); // two lines are no target
        QVERIFY(E.Settle());
        QVERIFY(E.Shown(SameWord).isEmpty());
        QVERIFY(E.marks_->Target().isEmpty());
    }

    void sameWordSettings()
    {
        auto E = open("foo Foo food\nfoo");
        E.Caret(1);
        QTRY_COMPARE(E.Shown(SameWord), (Ranges{{0, 3}, {13, 16}}));
        auto Settings = WordMarkSettings::Load();
        Settings.occurrenceCase_ = false;
        store(Settings);
        QTRY_COMPARE(E.Shown(SameWord), (Ranges{{0, 3}, {4, 7}, {13, 16}}));
        Settings.occurrenceWord_ = false;
        store(Settings);
        QTRY_COMPARE(E.Shown(SameWord), (Ranges{{0, 3}, {4, 7}, {8, 11}, {13, 16}}));
        Settings.selectionOnly_ = true;
        store(Settings);
        QTRY_VERIFY(E.Shown(SameWord).isEmpty());
        E.Select(0, 3);
        QTRY_COMPARE(E.Shown(SameWord).size(), 4);
        Settings.occurrence_ = false;
        store(Settings);
        QTRY_VERIFY(E.Shown(SameWord).isEmpty());
        E.Select(4, 7);
        QTest::qWait(350);
        QVERIFY(E.Shown(SameWord).isEmpty());
    }

    void toggleReachesEveryEditor()
    {
        auto A = open("one two one"), B = open("two one two");
        A.Caret(1);
        B.Caret(1);
        QTRY_COMPARE(A.Shown(SameWord).size(), 2);
        QTRY_COMPARE(B.Shown(SameWord).size(), 2);
        A.view_->findChild<QAction*>("text.occurrence")->trigger();
        QTRY_VERIFY(A.Shown(SameWord).isEmpty());
        QTRY_VERIFY(B.Shown(SameWord).isEmpty());
        QVERIFY(!WordMarkSettings::Load().occurrence_);
        auto C = open("two two"); // a new document shows the word at the caret when the user asks for it
        WordMarks::ToggleOccurrence();
        QTRY_COMPARE(A.Shown(SameWord).size(), 2);
        QTRY_COMPARE(C.Shown(SameWord).size(), 2);
    }

    void koreanText()
    {
        // 한글 is 6 bytes; "한글은" is another word.
        auto E = open(QStringLiteral("한글 시험 한글은 한글"));
        E.Caret(3);
        QTRY_COMPARE(E.Shown(SameWord), (Ranges{{0, 6}, {24, 30}}));
        E.marks_->Toggle(1);
        QCOMPARE(E.marks_->Marks().size(), 1);
        QCOMPARE(E.marks_->Marks()[0].text_, QStringLiteral("한글"));
        QCOMPARE(E.Count(0), 3); // marks match inside words by default
        QCOMPARE(E.Shown(markId(1)), (Ranges{{0, 6}, {14, 20}, {24, 30}}));
        QVERIFY(E.Shown(SameWord).isEmpty()); // a marked word is not grey as well
    }

    // ── 색 표시 ──

    void marksToggleAndChangeColour()
    {
        auto E = open("foo bar foo\nbar baz foo");
        E.Caret(1);
        E.marks_->Toggle(2);
        QCOMPARE(E.Shown(markId(2)), (Ranges{{0, 3}, {8, 11}, {20, 23}})); // with the key press, no waiting
        E.Caret(5);
        E.marks_->Toggle(0);
        QCOMPARE(E.marks_->Marks().size(), 2);
        QCOMPARE(E.marks_->Marks()[0].text_, QString("bar")); // ordered by number
        E.marks_->Toggle(4); // another number changes the colour
        QCOMPARE(E.marks_->Marks()[1].text_, QString("bar"));
        QCOMPARE(E.marks_->Marks()[1].slot_, 4);
        QVERIFY(E.Shown(markId(0)).isEmpty());
        QCOMPARE(E.Shown(markId(4)).size(), 2);
        E.marks_->Toggle(4); // the same number removes it
        QCOMPARE(E.marks_->Marks().size(), 1);
        QVERIFY(E.Shown(markId(4)).isEmpty());
        QTRY_COMPARE(E.Shown(SameWord).size(), 2); // the grey highlight is back
        E.Caret(1);
        E.marks_->ClearWord();
        QVERIFY(E.marks_->Marks().isEmpty());
        QVERIFY(E.Shown(markId(2)).isEmpty());
        E.marks_->Toggle(0);
        E.Caret(17);
        E.marks_->Toggle(1);
        E.view_->findChild<QAction*>("text.markClearAll")->trigger();
        QVERIFY(E.marks_->Marks().isEmpty());
        E.Select(0, 0);
        E.Caret(E.Send(SCI_GETLENGTH));
        E.marks_->Toggle(-1);
        E.marks_->Toggle(5);
        QVERIFY(E.marks_->Marks().isEmpty());
        QVERIFY(!E.view_->isModified());
    }

    void overlappingMarksKeepBothColours()
    {
        auto E = open("foobar foo bar\nfoobar foobar");
        E.Select(0, 3);
        E.marks_->Toggle(0);
        E.Select(0, 6);
        E.marks_->Toggle(1);
        QCOMPARE(E.Shown(markId(0)), (Ranges{{0, 3}, {7, 10}, {15, 18}, {22, 25}}));
        QCOMPARE(E.Shown(markId(1)), (Ranges{{0, 6}, {15, 21}, {22, 28}}));
        // Grey keeps away from coloured text.
        E.Select(3, 6);
        QTRY_COMPARE(E.Shown(SameWord), (Ranges{{11, 14}}));
    }

    void markSettings()
    {
        auto E = open("foo Foo food\nfoo");
        E.Caret(1);
        E.marks_->Toggle(0);
        QCOMPARE(E.Count(0), 3);
        auto Settings = WordMarkSettings::Load();
        Settings.markWord_ = true;
        store(Settings);
        QTRY_COMPARE(E.Count(0), 2);
        Settings.markCase_ = false;
        store(Settings);
        QTRY_COMPARE(E.Count(0), 3);
        QTRY_COMPARE(E.Shown(markId(0)), (Ranges{{0, 3}, {4, 7}, {13, 16}}));
        // With case ignored "Foo" is the same mark.
        E.Caret(5);
        E.marks_->Toggle(0);
        QVERIFY(E.marks_->Marks().isEmpty());
        // Part of a word is marked everywhere, also with the whole-word rule.
        E.Select(8, 10);
        E.marks_->Toggle(3);
        QCOMPARE(E.Count(0), 4);
        QVERIFY(E.Bar()->isVisible());
        Settings.markBar_ = false;
        store(Settings);
        QVERIFY(!E.Bar()->isVisible());
    }

    void editsMoveAndRecount()
    {
        auto E = open("foo\nbar\nfoo\nfoo");
        E.Caret(1);
        E.marks_->Toggle(0);
        QCOMPARE(E.Count(0), 3);
        const auto Lines = [&] {
            QList<int> Result;
            for (const auto& Hit : E.marks_->Marks()[0].track_.found_.Hits()) Result.append(Hit.line_);
            return Result;
        };
        QCOMPARE(Lines(), (QList<int>{0, 2, 3}));
        E.Send(SCI_INSERTTEXT, 4, qintptr("new\nfoo\n"));
        QCOMPARE(Lines(), (QList<int>{0, 4, 5})); // known positions move at once
        QCOMPARE(E.marks_->Marks()[0].track_.found_.Hits()[1].start_, qint64(16));
        QTRY_COMPARE(E.Count(0), 4);
        QTRY_COMPARE(E.Shown(markId(0)), (Ranges{{0, 3}, {8, 11}, {16, 19}, {20, 23}}));
        E.Send(SCI_UNDO);
        QCOMPARE(Lines(), (QList<int>{0, 2, 3})); // the inserted one is gone with its text
        QTRY_COMPARE(E.Shown(markId(0)), (Ranges{{0, 3}, {8, 11}, {12, 15}}));
        E.Send(SCI_DELETERANGE, 0, 8);
        QCOMPARE(Lines(), (QList<int>{0, 1}));
        QTRY_COMPARE(E.Shown(markId(0)), (Ranges{{0, 3}, {4, 7}}));
        E.Send(SCI_INSERTTEXT, 1, qintptr("x")); // breaks the first one
        QCOMPARE(E.Count(0), 1);
        QTRY_COMPARE(E.Shown(markId(0)), (Ranges{{5, 8}}));
        E.Send(SCI_CLEARALL);
        QTRY_COMPARE(E.Count(0), 0);
        QCOMPARE(E.marks_->Marks().size(), 1);
        E.Send(SCI_UNDO);
        QTRY_COMPARE(E.Count(0), 1);
    }

    void documentChangesKeepTheList()
    {
        auto E = open("foo bar foo");
        E.Caret(1);
        E.marks_->Toggle(0);
        QCOMPARE(E.Count(0), 2);
        E.view_->LoadContent("bar foo foo foo", "other.txt", "UTF-8");
        QTRY_COMPARE(E.Count(0), 3);
        QTRY_COMPARE(E.Shown(markId(0)), (Ranges{{4, 7}, {8, 11}, {12, 15}}));
        // Another document and back, like the resources of an EPUB.
        const auto First = E.Send(SCI_GETDOCPOINTER);
        E.Send(SCI_ADDREFDOCUMENT, 0, First);
        const auto Second = E.Send(SCI_CREATEDOCUMENT, 0, SC_DOCUMENTOPTION_DEFAULT);
        E.backend_->AttachDocument(Second);
        QTRY_COMPARE(E.Count(0), 0);
        E.Send(SCI_ADDTEXT, 7, qintptr("foo foo"));
        QTRY_COMPARE(E.Count(0), 2);
        E.marks_->Toggle(0);
        QVERIFY(E.marks_->Marks().isEmpty());
        E.backend_->AttachDocument(First);
        QVERIFY(E.Settle());
        QVERIFY(E.Shown(markId(0)).isEmpty()); // no left-over from the last visit
        E.Send(SCI_RELEASEDOCUMENT, 0, First);
        E.Send(SCI_RELEASEDOCUMENT, 0, Second);
    }

    void goToNextWraps()
    {
        auto E = open("foo bar foo\n" + QString("line\n").repeated(200) + "foo", {900, 400});
        E.Caret(1);
        E.marks_->Toggle(0);
        const auto Selected = [&] { return QPair<int, int>(int(E.Send(SCI_GETSELECTIONSTART)), int(E.Send(SCI_GETSELECTIONEND))); };
        E.marks_->GoToNext(0);
        QCOMPARE(Selected(), qMakePair(8, 11));
        E.marks_->GoToNext(0);
        QCOMPARE(Selected(), qMakePair(1012, 1015));
        QVERIFY(E.Send(SCI_GETFIRSTVISIBLELINE) > 100);
        QTRY_COMPARE(E.Shown(markId(0), 1000), (Ranges{{1012, 1015}}));
        E.marks_->GoToNext(0);
        QCOMPARE(Selected(), qMakePair(0, 3));
        QVERIFY(E.backend_->widget()->hasFocus() || !E.view_->isActiveWindow());
        E.marks_->GoToNext(7); // out of range
        QCOMPARE(Selected(), qMakePair(0, 3));
    }

    void barListsMarks()
    {
        auto E = open("foo bar foo\nbar baz foo");
        QVERIFY(!E.Bar()); // made with the first mark
        E.Caret(1);
        E.marks_->Toggle(2);
        QVERIFY(E.Bar() && E.Bar()->isVisible());
        QCOMPARE(E.Bar()->items().size(), 1);
        QCOMPARE(E.Bar()->items()[0].text, QString("foo"));
        QCOMPARE(E.Bar()->items()[0].count, qint64(3));
        QCOMPARE(E.Bar()->items()[0].number, 3);
        emit E.Bar()->activated(0);
        QCOMPARE(E.Send(SCI_GETSELECTIONSTART), qintptr(8));
        emit E.Bar()->removeRequested(0);
        QVERIFY(E.marks_->Marks().isEmpty());
        QVERIFY(!E.Bar()->isVisible());
        // Quick view keeps the colours and leaves the bar out.
        E.view_->setProperty("hc.compactPreview", true);
        E.marks_->Toggle(0);
        QCOMPARE(E.Shown(markId(0)).size(), 3);
        QVERIFY(!E.Bar()->isVisible());
    }

    // Position sync follows the cursor signals: painting the marks of the next page must not look like a caret move.
    void scrollingSendsNoCursorSignals()
    {
        auto E = open(QString("word other\n").repeated(2000));
        E.Caret(1);
        E.marks_->Toggle(0);
        E.Caret(6);
        QTRY_VERIFY(!E.Shown(SameWord, 0, 200).isEmpty());
        QVERIFY(E.Settle());
        QTest::qWait(100);
        QSignalSpy Cursor(E.backend_, &ITextEditorBackend::cursorPositionChanged), Selection(E.backend_, &ITextEditorBackend::selectionChanged);
        for (const int Line : {300, 900, 1500}) {
            E.Send(SCI_SETFIRSTVISIBLELINE, Line);
            const int At = Line * 11;
            QTRY_VERIFY(!E.Shown(markId(0), At, At + 100).isEmpty() && !E.Shown(SameWord, At, At + 100).isEmpty());
            QTest::qWait(60);
        }
        QCOMPARE(Cursor.count(), 0);
        QCOMPARE(Selection.count(), 0);
        E.Caret(20);
        QTRY_VERIFY(Cursor.count() > 0 && Selection.count() > 0);
        Cursor.clear();
        E.Send(SCI_INSERTTEXT, 0, qintptr("x"));
        QTRY_VERIFY(Cursor.count() > 0);
    }

    void findBarHidesGreyOnly()
    {
        auto E = open("foo bar foo bar foo");
        E.Caret(5);
        E.marks_->Toggle(0);
        E.Caret(1);
        QTRY_COMPARE(E.Shown(SameWord).size(), 3);
        E.view_->showFindBar(false);
        QVERIFY(E.view_->IsFindBarVisible());
        QTRY_VERIFY(E.Shown(SameWord).isEmpty());
        QCOMPARE(E.Shown(markId(0)).size(), 2);
        E.view_->hideFindBar();
        QTRY_COMPARE(E.Shown(SameWord).size(), 3);
    }

    // ── 큰 문서 ──

    void denseMarks()
    {
        // 30000 matches; only 10000 positions are stored.
        auto E = open(QString("ab cd\n").repeated(30000));
        E.Caret(0);
        E.marks_->Toggle(0);
        QVERIFY(E.Settle());
        QCOMPARE(E.Count(0), 30000);
        QVERIFY(E.marks_->Marks()[0].track_.found_.Truncated());
        E.Caret(150001);
        E.Send(SCI_SCROLLCARET);
        QTRY_COMPARE(E.Shown(markId(0), 150000, 150012), (Ranges{{150000, 150002}, {150006, 150008}}));
        E.marks_->GoToNext(0);
        QCOMPARE(E.Send(SCI_GETSELECTIONSTART), qintptr(150006));
        E.Caret(E.Send(SCI_GETLENGTH));
        E.marks_->GoToNext(0);
        QCOMPARE(E.Send(SCI_GETSELECTIONSTART), qintptr(0));
    }

    void nextMatchBeyondStoredPositions()
    {
        // The stored positions end in the first part; the next match is megabytes away.
        auto E = open(QString("ab\n").repeated(12000) + QString("filler text\n").repeated(250000) + "ab");
        E.Caret(0);
        E.marks_->Toggle(0);
        QVERIFY(E.Settle());
        QCOMPARE(E.Count(0), 12001);
        E.Caret(36000 - 1);
        E.marks_->GoToNext(0);
        QCOMPARE(E.Send(SCI_GETSELECTIONSTART), qintptr(36000 + 3000000));
    }

    void longLinesAndWords()
    {
        auto E = open(QString("key=value; ").repeated(200000)); // one line of 2.2 MB
        E.Caret(1);
        QTRY_VERIFY(E.Shown(SameWord, 0, 2000).size() > 50);
        E.marks_->Toggle(0);
        QVERIFY(E.Settle());
        QCOMPARE(E.Count(0), 200000);
        auto Endless = open(QString("x").repeated(3000000));
        Endless.Caret(1500000);
        QVERIFY(Endless.marks_->Target().isEmpty());
        QVERIFY(Endless.Settle());
        Endless.marks_->Toggle(0);
        QVERIFY(Endless.marks_->Marks().isEmpty());
        // A word that ends inside the checked window still counts.
        auto Text = open(QStringLiteral("가").repeated(400) + QStringLiteral("。") + QStringLiteral("나다") + QStringLiteral("、") + QStringLiteral("라").repeated(400));
        Text.Caret(400 * 3 + 3 + 3);
        QCOMPARE(Text.marks_->Target(), QStringLiteral("나다"));
    }

    void largeDocumentsHighlightTheScreen()
    {
        const QString Block = QString("alpha beta\n").repeated(1000);
        auto E = open(Block.repeated(int(WordMarks::OccurrenceBytes / Block.size()) + 1));
        QVERIFY(E.Send(SCI_GETLENGTH) > WordMarks::OccurrenceBytes);
        E.Caret(1);
        QTRY_VERIFY(E.Shown(SameWord, 0, 200).size() > 10);
        QVERIFY(E.marks_->Layers().isEmpty()); // no minimap marks for the grey word
        E.Send(SCI_SETFIRSTVISIBLELINE, 100000);
        QTRY_VERIFY(E.Shown(SameWord, 1100000, 1100200).size() > 10);
        E.Caret(7);
        E.marks_->Toggle(0);
        QVERIFY(E.Settle());
        QCOMPARE(E.Count(0), int(E.Send(SCI_GETLENGTH) / 11));
        QCOMPARE(E.marks_->Layers().size(), 1);
    }

    // Set HC_WORD_MARKS_MIB to measure: the longest pause of the event loop while five words are marked, and typing.
    void pauses()
    {
        const int MiB = qEnvironmentVariableIntValue("HC_WORD_MARKS_MIB");
        if (MiB <= 0) QSKIP("HC_WORD_MARKS_MIB is not set");
        QByteArray Block;
        for (int Index = 0; Block.size() < 1024 * 1024; ++Index)
            Block += "2026-12-23 10:00:00 INFO worker-" + QByteArray::number(Index % 7) + " offset=" + QByteArray::number(Index * 4096) + " done retry=" + QByteArray::number(Index % 3) + "\n";
        auto E = open("");
        E.Send(SCI_SETUNDOCOLLECTION, 0);
        E.Send(SCI_ALLOCATE, quintptr(Block.size()) * MiB + 1024);
        for (int Index = 0; Index < MiB; ++Index) E.Send(SCI_APPENDTEXT, Block.size(), qintptr(Block.constData()));
        E.Send(SCI_SETUNDOCOLLECTION, 1);
        QVERIFY(E.Settle());
        auto& App = static_cast<TimedApplication&>(*qApp);
        const auto Spin = [&](auto Done) {
            QElapsedTimer Total; Total.start();
            while (!Done() && Total.elapsed() < 300000) QCoreApplication::processEvents(QEventLoop::AllEvents);
            return Total.elapsed();
        };
        // Everything the editor does once for a new document is over before the measurement.
        QTest::qWait(1500);
        E.Send(SCI_SETFIRSTVISIBLELINE, 40);
        QTest::qWait(500);
        E.Send(SCI_SETFIRSTVISIBLELINE, 0);
        QTest::qWait(500);
        std::cout << "before: longest event " << App.longest_ << " us in " << App.where_.toStdString() << std::endl;
        const auto Paint = [&](const char* Title) {
            auto* Map = E.view_->Minimap();
            for (const auto& [Name, Widget] : {std::pair<const char*, QWidget*>{"view", E.view_.get()}, {"text", static_cast<QAbstractScrollArea*>(E.backend_->widget())->viewport()}, {"minimap", Map->Column()}, {"scroll bar", Map->Ruler()}}) {
                qint64 Best = 1 << 30, Worst = 0;
                for (int Index = 0; Index < 5; ++Index) {
                    QElapsedTimer Clock; Clock.start();
                    Widget->repaint();
                    Best = qMin(Best, Clock.nsecsElapsed() / 1000);
                    Worst = qMax(Worst, Clock.nsecsElapsed() / 1000);
                }
                std::cout << "paint " << Title << ' ' << Name << ": " << Best << " to " << Worst << " us" << std::endl;
            }
        };
        const auto Type = [&](const char* Title) {
            QList<qint64> Keys;
            E.Caret(E.Send(SCI_POSITIONFROMLINE, quintptr(E.Send(SCI_GETLINECOUNT) / 2)));
            E.Send(SCI_SCROLLCARET);
            QCoreApplication::processEvents();
            for (int Index = 0; Index < 40; ++Index) {
                QElapsedTimer Turn; Turn.start();
                E.Send(SCI_REPLACESEL, 0, qintptr("a"));
                QCoreApplication::processEvents();
                Keys.append(Turn.nsecsElapsed() / 1000);
            }
            std::sort(Keys.begin(), Keys.end());
            std::cout << "typing " << Title << ": median " << Keys[Keys.size() / 2] << " us, longest " << Keys.last() << " us" << std::endl;
            return Keys[Keys.size() / 2];
        };
        const auto Plain = Type("plain");
        QVERIFY(Spin([&] { return E.marks_->Idle(); }) < 300000);
        Paint("plain");
        qint64 Longest = 0;
        const auto Press = [&](qint64 Position, int Slot) {
            E.Caret(Position);
            QElapsedTimer Turn; Turn.start();
            E.marks_->Toggle(Slot);
            const qint64 Taken = Turn.nsecsElapsed() / 1000;
            std::cout << "toggle " << Slot + 1 << ' ' << E.marks_->Target().toStdString() << ' ' << Taken << " us" << std::endl;
            Longest = qMax(Longest, Taken);
        };
        for (const auto& [Position, Slot] : {std::pair{21, 0}, {26, 1}, {35, 2}, {46, 3}, {51, 4}}) Press(Position, Slot);
        App.longest_ = 0;
        const auto Search = Spin([&] { return E.marks_->Idle(); });
        std::cout << MiB << " MiB, five marks: " << Search << " ms, longest key " << Longest << " us, longest event " << App.longest_ << " us in "
                  << App.where_.toStdString() << std::endl;
        for (int Index = 0; Index < E.marks_->Marks().size(); ++Index) std::cout << E.marks_->Marks()[Index].text_.toStdString() << '=' << E.Count(Index) << ' ';
        std::cout << std::endl;
        Paint("marked");
        QCOMPARE_LT(Longest, 50000);
        QCOMPARE_LT(App.longest_, 50000);
        QCOMPARE_LT(Type("marked"), Plain + 8000);
        App.longest_ = 0;
        const auto Again = Spin([&] { return E.marks_->Idle(); });
        std::cout << "after typing: " << Again << " ms, longest event " << App.longest_ << " us in " << App.where_.toStdString() << std::endl;
    }

    // ── 미니맵 · 스크롤 막대 ──

    void minimapAndScrollBar()
    {
        QStringList Lines;
        for (int Index = 0; Index < 300; ++Index) Lines << (Index % 50 == 10 ? QString("needle here") : QString("plain text"));
        auto E = open(Lines.join('\n'));
        auto* Map = E.view_->Minimap();
        QTRY_VERIFY(Map->Column()->isVisible() && Map->Ruler()->isVisible());
        const auto Close = [](const QColor& A, const QColor& B, int Distance) {
            return qAbs(A.red() - B.red()) + qAbs(A.green() - B.green()) + qAbs(A.blue() - B.blue()) <= Distance;
        };
        const auto Pixels = [&](QWidget* Widget, const QColor& Color, int Distance) {
            const auto Image = Widget->grab().toImage().convertToFormat(QImage::Format_RGB32);
            int Result = 0;
            for (int Y = 0; Y < Image.height(); ++Y) for (int X = 0; X < Image.width(); ++X) Result += Close(Image.pixelColor(X, Y), Color, Distance);
            return Result;
        };
        const QColor Violet = WordMarkSettings::Load().colors_[4];
        QCOMPARE(Pixels(Map->Ruler(), Violet, 12), 0);
        const int Before = Pixels(Map->Column(), Violet, 120);
        E.Caret(E.Send(SCI_POSITIONFROMLINE, 10) + 1);
        E.marks_->Toggle(4);
        QCOMPARE(E.Count(0), 6);
        QCOMPARE(E.marks_->Layers().size(), 1);
        // Many marks still get their own columns: the violet is on the word, not in the lane at the right edge.
        E.Caret(0); // the caret line would cover a mark
        QCOMPARE_GE(Pixels(Map->Ruler(), Violet, 12), 6 * 2 * 2); // two rows each, in the lane of the search
        QCOMPARE_GT(Pixels(Map->Column(), Violet, 120), Before + 20);
        auto Settings = WordMarkSettings::Load();
        Settings.markMap_ = false;
        store(Settings);
        QVERIFY(E.marks_->Layers().isEmpty());
        QCOMPARE(Pixels(Map->Ruler(), Violet, 12), 0);
        E.Caret(2);
        QTRY_COMPARE(E.marks_->Layers().size(), 1);
        Settings.occurrenceMap_ = false;
        store(Settings);
        QVERIFY(E.marks_->Layers().isEmpty());
    }

    // ── 명령 · 메뉴 ──

    void defaultShortcuts()
    {
        QVERIFY2(DocumentShortcutRegistry::Validate({}).isEmpty(), qPrintable(DocumentShortcutRegistry::Validate({})));
        QVERIFY(DocumentShortcutRegistry::Issues({}).isEmpty());
        QStringList Keys;
        for (const auto& Command : DocumentShortcutRegistry::Commands())
            if (Command.id_ == "text.occurrence" || Command.id_.startsWith("text.mark")) Keys << Command.id_ + "=" + Command.key_;
        QCOMPARE(Keys.join(' '), QString("text.occurrence=Ctrl+Alt+H text.mark1=Ctrl+Alt+1 text.mark2=Ctrl+Alt+2 text.mark3=Ctrl+Alt+3 "
                                         "text.mark4=Ctrl+Alt+4 text.mark5=Ctrl+Alt+5 text.markClearWord=Ctrl+Alt+0 text.markClearAll=Ctrl+Alt+-"));
    }

    void contextMenu()
    {
        auto E = open("foo bar foo");
        const auto Marks = [&] {
            QMenu Menu;
            FillTextContextMenu(Menu, E.view_.get());
            auto* Colours = Menu.findChild<QMenu*>("wordMarkMenu");
            return Colours ? menuText(*Colours) : QString();
        };
        E.Caret(1);
        QCOMPARE(Marks(), QStringLiteral("1번 색으로 표시|Ctrl+Alt+1\n2번 색으로 표시|Ctrl+Alt+2\n3번 색으로 표시|Ctrl+Alt+3\n4번 색으로 표시|Ctrl+Alt+4\n"
                                         "5번 색으로 표시|Ctrl+Alt+5\n-\n이 단어 표시 지우기|Ctrl+Alt+0|off\n모든 표시 지우기|Ctrl+Alt+-|off"));
        QMenu Menu;
        FillTextContextMenu(Menu, E.view_.get());
        auto* Colours = Menu.findChild<QMenu*>("wordMarkMenu");
        QVERIFY(!Colours->actions()[1]->icon().isNull());
        Colours->actions()[1]->trigger();
        QCOMPARE(E.Shown(markId(1)).size(), 2);
        QVERIFY(!Marks().contains("|off"));
        E.Caret(5);
        QVERIFY(Marks().contains(QStringLiteral("이 단어 표시 지우기|Ctrl+Alt+0|off")));
        E.view_->LoadContent("", "empty.txt", "UTF-8");
        QVERIFY(Marks().startsWith(QStringLiteral("1번 색으로 표시|Ctrl+Alt+1|off")));
    }

    void workspaceCommands()
    {
        write(config_.filePath("sample.txt"), "foo bar foo\r\nbar\r\n");
        DocumentWorkspaceWidget Window(config_.filePath("recovery"));
        Window.resize(1000, 700);
        Window.show();
        QVERIFY(!Window.Handle({{"action", "open"}, {"path", config_.filePath("sample.txt")}})["documentId"].toString().isEmpty());
        QTRY_VERIFY(Window.IsIdle());
        auto* Text = Window.findChild<QTextView*>();
        QVERIFY(Text && Text->Marks());
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text->Backend());
        Backend->setSelectionByPos(1, 1);
        const auto Command = [&](const char* Id) { return Window.findChild<QAction*>(QLatin1String(Id), Qt::FindDirectChildrenOnly); };
        QCOMPARE(Command("text.mark3")->shortcut(), QKeySequence("Ctrl+Alt+3"));
        QCOMPARE(Command("text.markClearAll")->shortcut(), QKeySequence("Ctrl+Alt+-"));
        Command("text.mark3")->trigger();
        QCOMPARE(Text->Marks()->Marks().size(), 1);
        QCOMPARE(Text->Marks()->Marks()[0].slot_, 2);
        auto* Edit = Window.findChild<QMenu*>("documentEditMenu");
        auto* Colours = Edit ? Edit->findChild<QMenu*>("wordMarkMenu") : nullptr;
        QVERIFY(Colours && Edit->actions().contains(Colours->menuAction()));
        emit Colours->aboutToShow();
        QCOMPARE(Colours->actions().size(), 8);
        QCOMPARE(Colours->actions()[0]->shortcut(), QKeySequence("Ctrl+Alt+1"));
        Colours->actions()[6]->trigger();
        QVERIFY(Text->Marks()->Marks().isEmpty());
        // Changed keys reach the command and the menu.
        {
            AppSettings Stored;
            Stored.setValue("shortcuts/bindings/text.mark1", "Ctrl+Alt+F9");
        }
        const auto Restore = qScopeGuard([] { AppSettings().remove("shortcuts/bindings"); });
        QTRY_COMPARE(Command("text.mark1")->shortcut(), QKeySequence("Ctrl+Alt+F9"));
        emit Colours->aboutToShow();
        QCOMPARE(Colours->actions()[0]->shortcut(), QKeySequence("Ctrl+Alt+F9"));
        // The setting is written once and every editor follows.
        QVERIFY(WordMarkSettings::Load().occurrence_);
        Command("text.occurrence")->trigger();
        QVERIFY(!WordMarkSettings::Load().occurrence_);
        QVERIFY(!Text->Marks()->Settings().occurrence_);
    }

    void everyEditorTakesTheKeys_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<bool>("hosted");
        for (const char* Name : {"keys.txt", "keys.md", "keys.rst", "keys.epub"}) {
            QTest::newRow(qPrintable(QStringLiteral("editor %1").arg(Name))) << Name << false;
            if (qstrcmp(Name, "keys.epub")) // HyperViewer reads books and does not edit them
                QTest::newRow(qPrintable(QStringLiteral("viewer %1").arg(Name))) << Name << true;
        }
    }
    // Real key presses need the active window: skipped where the platform does not give it.
    void everyEditorTakesTheKeys()
    {
        QFETCH(QString, name);
        QFETCH(bool, hosted);
        const auto Path = config_.filePath(name);
        const auto Kind = QFileInfo(name).suffix();
        if (Kind == "epub") writeBook(Path);
        else write(Path, "foo bar foo\r\nbar\r\n");
        const auto OldBooks = qApp->property("epubWorkspaceDirectory");
        qApp->setProperty("epubWorkspaceDirectory", config_.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("epubWorkspaceDirectory", OldBooks); });
        DocumentWorkspaceWidget Window(config_.filePath("recovery-keys"), hosted);
        Window.resize(1000, 700);
        Window.show();
        const auto Id = Window.Handle({{"action", "open"}, {"path", Path}})["documentId"].toString();
        QVERIFY(!Id.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(), 15000);
        if (Kind == "md") Window.findChild<QAction*>("markdown.source", Qt::FindDirectChildrenOnly)->trigger();
        if (Kind == "rst") Window.findChild<QAction*>("rst.source", Qt::FindDirectChildrenOnly)->trigger();
        if (Kind == "epub") {
            const auto Reply = Window.Handle({{"action", "epub.edit.begin"}, {"documentId", Id}});
            QVERIFY2(!Reply.contains("error"), qPrintable(Reply["error"].toString()));
        }
        QTextView* Text = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            for (auto* View : Window.findChildren<QTextView*>())
                if (View->isVisible() && View->Marks() && View->Content().contains("foo bar foo")) Text = View;
            return Text != nullptr;
        }(), 15000);
        // HyperViewer opens the preview, where the text commands are off; they follow the change to the source.
        QElapsedTimer Clock;
        Clock.start();
        QTRY_VERIFY(Window.findChild<QAction*>("text.mark2", Qt::FindDirectChildrenOnly)->isEnabled());
        qInfo() << "text commands enabled after" << Clock.elapsed() << "ms";
        Window.activateWindow();
        if (!QTest::qWaitForWindowActive(&Window, 2000)) QSKIP("The window cannot be activated here");
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text->Backend());
        const auto Before = Text->Content();
        const int At = int(Before.indexOf("foo bar foo")) + 1;
        Backend->widget()->setFocus();
        Backend->setSelectionByPos(At, At);
        const auto Press = [&](Qt::Key Key) { QTest::keyClick(Window.windowHandle(), Key, Qt::ControlModifier | Qt::AltModifier); };
        Press(Qt::Key_2);
        QTRY_COMPARE(Text->Marks()->Marks().size(), 1);
        QCOMPARE(Text->Marks()->Marks()[0].text_, QString("foo"));
        QCOMPARE(Text->Marks()->Marks()[0].slot_, 1);
        QTRY_COMPARE(Text->Marks()->Marks()[0].track_.found_.Count(), 2);
        Press(Qt::Key_0);
        QTRY_COMPARE(Text->Marks()->Marks().size(), 0);
        Press(Qt::Key_1);
        QTRY_COMPARE(Text->Marks()->Marks().size(), 1);
        Press(Qt::Key_Minus);
        QTRY_COMPARE(Text->Marks()->Marks().size(), 0);
        QTRY_COMPARE(Text->Marks()->OccurrenceText(), QString("foo"));
        Press(Qt::Key_H);
        QTRY_VERIFY(!Text->Marks()->Settings().occurrence_);
        QVERIFY(Text->Marks()->OccurrenceText().isEmpty());
        QCOMPARE(Text->Content(), Before); // no key reached the text
    }

    // ── 설정 화면 ──

    void settingsPage()
    {
        QTemporaryDir Folder;
        qApp->setProperty("documentViewsConfigDir", Folder.path());
        const auto Restore = qScopeGuard([this] { qApp->setProperty("documentViewsConfigDir", config_.path()); });
        const auto Path = hc::settings::UnifiedConfig::FileName(Folder.path());
        const auto Stored = [&] {
            QJsonObject Data;
            QString Error;
            hc::settings::UnifiedConfig::Load(Path, Data, Error);
            return hc::settings::UnifiedConfig::Value(Data, {"documentViews", "textView", "wordMarks"});
        };
        DocumentSettingsDialog Dialog(Path, {});
        Dialog.resize(981, 680);
        auto* Tabs = Dialog.findChild<QTabWidget*>("textViewerTabs");
        QCOMPARE(Tabs->tabText(5), QStringLiteral("단어 강조"));
        Dialog.findChild<QListWidget*>("settingsCategories")->setCurrentRow(2);
        Tabs->setCurrentIndex(5);
        Dialog.show();
        QCoreApplication::processEvents();
        auto* Page = Dialog.findChild<QWidget*>("wordMarkPage");
        QVERIFY(Page && Page->isVisible() && Dialog.findChild<QWidget*>("wordMark/preview"));
        QVERIFY(Dialog.Apply());
        QVERIFY(Stored().isUndefined()); // untouched values are not written
        auto* Same = Dialog.findChild<QCheckBox*>("wordMark/occurrence");
        auto* Target = Dialog.findChild<QComboBox*>("wordMark/target");
        auto* Shape = Dialog.findChild<QComboBox*>("wordMark/markShape");
        auto* Bar = Dialog.findChild<QCheckBox*>("wordMark/markBar");
        QVERIFY(Same->isChecked() && Bar->isChecked() && Target->currentIndex() == 0 && Shape->currentIndex() == 0);
        Target->setCurrentIndex(1);
        Shape->setCurrentIndex(3);
        Bar->setChecked(false);
        QVERIFY(Dialog.Apply());
        const auto Now = WordMarkSettings::Load();
        QVERIFY(Now.occurrence_ && Now.selectionOnly_ && !Now.markBar_);
        QCOMPARE(Now.markShape_, WordMarkSettings::Shape::Underline);
        Same->setChecked(false);
        QVERIFY(!Target->isEnabled() && Shape->isEnabled());
        Dialog.reject(); // not applied
        QVERIFY(WordMarkSettings::Load().occurrence_);
        // The shortcut changes the stored value; a new dialog shows it.
        WordMarks::ToggleOccurrence();
        DocumentSettingsDialog Again(Path, {});
        QVERIFY(!Again.findChild<QCheckBox*>("wordMark/occurrence")->isChecked());
        QCOMPARE(Again.findChild<QComboBox*>("wordMark/target")->currentIndex(), 1);
        Again.findChild<QListWidget*>("settingsCategories")->setCurrentRow(2);
        Again.findChild<QTabWidget*>("textViewerTabs")->setCurrentIndex(5);
        Again.findChild<QPushButton*>("settingsDefaults")->click();
        QVERIFY(Again.findChild<QCheckBox*>("wordMark/occurrence")->isChecked());
        QVERIFY(Again.Apply());
        QVERIFY(WordMarkSettings::Load() == WordMarkSettings::FromJson({}));
    }

    void settingsPagesFitTheDialog()
    {
        QTemporaryDir Folder;
        qApp->setProperty("documentViewsConfigDir", Folder.path());
        const auto Restore = qScopeGuard([this] { qApp->setProperty("documentViewsConfigDir", config_.path()); });
        const auto Shots = qEnvironmentVariable("HC_WORD_MARKS_SCREENSHOT_DIR");
        if (!Shots.isEmpty()) QVERIFY(QDir().mkpath(Shots));
        DocumentSettingsDialog Dialog(hc::settings::UnifiedConfig::FileName(Folder.path()), {});
        Dialog.resize(981, 680);
        Dialog.show();
        Dialog.findChild<QListWidget*>("settingsCategories")->setCurrentRow(2);
        auto* Tabs = Dialog.findChild<QTabWidget*>("textViewerTabs");
        Tabs->setCurrentIndex(5);
        QTest::qWait(200);
        auto* Scroll = qobject_cast<QScrollArea*>(Tabs->widget(5));
        QVERIFY(Scroll);
        QCOMPARE(Scroll->verticalScrollBar()->maximum(), 0);
        QCOMPARE(Scroll->horizontalScrollBar()->maximum(), 0);
        if (!Shots.isEmpty()) QVERIFY(Dialog.grab().save(QDir(Shots).filePath("settings.png")));
        // A long description wraps in the shortcut list.
        Dialog.ShowPage("shortcuts");
        auto* Search = Dialog.findChild<QLineEdit*>("shortcutSearch");
        QVERIFY(Search);
        for (const auto* Word : {"접기", "색 표시", "같은 단어"}) {
            Search->setText(QString::fromUtf8(Word));
            QTest::qWait(200);
            auto* List = Dialog.findChild<QWidget*>("shortcutRow/text.mark1");
            for (auto* Parent = List->parentWidget(); Parent; Parent = Parent->parentWidget())
                if (auto* Area = qobject_cast<QScrollArea*>(Parent)) { QCOMPARE(Area->horizontalScrollBar()->maximum(), 0); break; }
            if (!Shots.isEmpty()) QVERIFY(Dialog.grab().save(QDir(Shots).filePath(QStringLiteral("shortcuts-%1.png").arg(QString::fromUtf8(Word)))));
        }
    }

    // The caret page in the default dialog: no scroll bar, a preview that stays put, one card per side.
    void caretSettingsPageFitsTheDialog()
    {
        QTemporaryDir Temp;
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([this] { qApp->setProperty("documentViewsConfigDir", config_.path()); });
        const auto Shots = qEnvironmentVariable("HC_CARET_SCREENSHOT_DIR");
        if (!Shots.isEmpty()) QVERIFY(QDir().mkpath(Shots));
        DocumentSettingsDialog Dialog(hc::settings::UnifiedConfig::FileName(Temp.path()), {});
        Dialog.resize(981, 680);
        Dialog.show();
        Dialog.findChild<QListWidget*>("settingsCategories")->setCurrentRow(2);
        auto* Tabs = Dialog.findChild<QTabWidget*>("textViewerTabs");
        Tabs->setCurrentIndex(2);
        QTest::qWait(100);
        auto* Scroll = qobject_cast<QScrollArea*>(Tabs->widget(2));
        auto* Preview = Dialog.findChild<QWidget*>("caretPreview");
        QVERIFY(Scroll && Preview && Preview->isVisible());
        const auto Place = [&] { return QRect(Preview->mapTo(&Dialog, QPoint()), Preview->size()); };
        const auto First = Place();
        const QString Key = "documentViews/textView/caret";
        const auto Combo = [&](const char* Name) { return Dialog.findChild<QComboBox*>(Key + Name); };
        const auto Check = [&](const char* Name) { return Dialog.findChild<QCheckBox*>(Name[0] == '/' ? QStringLiteral("caret%1").arg(Name) : Key + Name); };
        const auto Verify = [&](const char* Name) {
            QTest::qWait(30);
            if (!Shots.isEmpty()) QVERIFY(Dialog.grab().save(QDir(Shots).filePath(QStringLiteral("caret-%1.png").arg(Name))));
            QCOMPARE(Scroll->verticalScrollBar()->maximum(), 0);
            QCOMPARE(Scroll->horizontalScrollBar()->maximum(), 0);
            QCOMPARE(Place(), First);
        };
        Verify("default");
        // Two cards of the same height, the preview across the page below them.
        const auto Cards = Dialog.findChild<QWidget*>("caretPage")->findChildren<QGroupBox*>();
        QCOMPARE(Cards.size(), 3);
        QCOMPARE(Cards[0]->height(), Cards[1]->height());
        QCOMPARE(Cards[0]->y(), Cards[1]->y());
        QVERIFY(Cards[2]->y() > Cards[0]->geometry().bottom() && Cards[2]->width() > Cards[0]->width() + Cards[1]->width());

        Combo("Insert")->setCurrentIndex(2);
        Combo("Overwrite")->setCurrentIndex(0);
        Combo("Hangul")->setCurrentIndex(1);
        Check("/korean")->setChecked(true);
        Check("/selection")->setChecked(true);
        Dialog.findChild<QComboBox*>("caret/theme")->setCurrentIndex(1);
        Verify("block-dark");
        for (int Style = 0; Style < 4; ++Style) {
            Combo("Hangul")->setCurrentIndex(Style);
            Combo("Language")->setCurrentIndex(Style);
            Verify(QByteArray("ime-" + QByteArray::number(Style + 1)).constData());
        }

        // Hiding the editor's caret leaves the input fields' settings usable.
        Check("Hidden")->setChecked(true);
        QVERIFY(!Dialog.findChild<QWidget*>("caret/shapeInsert")->isEnabled() && !Dialog.findChild<QWidget*>("caret/shapeOverwrite")->isEnabled());
        QVERIFY(!Check("After")->isEnabled());
        QVERIFY(Combo("Hangul")->isEnabled() && Combo("Language")->isEnabled());
        Verify("hidden");
        const char* const Programs[] = {"InputCommander", "InputSearch", "InputDocument", "InputCompare"};
        for (const auto* Name : Programs) { QVERIFY(Check(Name)->isChecked()); Check(Name)->setChecked(false); }
        QVERIFY(!Combo("Hangul")->isEnabled() && !Combo("Language")->isEnabled());
        Verify("off");
        Check("Hidden")->setChecked(false);
        QVERIFY(Combo("Hangul")->isEnabled());

        // The joined buttons and the stored value are one setting.
        auto* Segments = Dialog.findChild<fm::ui::SegmentedControl*>("caret/shapeInsert");
        QVERIFY(Segments);
        Segments->button(1)->click();
        QCOMPARE(Combo("Insert")->currentData().toInt(), 2);
        QVERIFY(Dialog.findChild<QSpinBox*>(Key + "InsertBar")->isVisible() && !Dialog.findChild<QSpinBox*>(Key + "InsertLine")->isVisible());
        Combo("Insert")->setCurrentIndex(0);
        QVERIFY(Segments->button(0)->isChecked());
    }

    void captures()
    {
        const auto Shots = qEnvironmentVariable("HC_WORD_MARKS_SCREENSHOT_DIR");
        if (Shots.isEmpty()) QSKIP("HC_WORD_MARKS_SCREENSHOT_DIR is not set");
        QVERIFY(QDir().mkpath(Shots));
        QStringList Lines;
        for (int Index = 0; Index < 120; ++Index)
            Lines << QStringLiteral("2026-12-23 10:%1:00 %2 worker-%3 offset=%4 %5").arg(Index % 60, 2, 10, QLatin1Char('0'))
                         .arg(Index % 9 == 4 ? "ERROR" : Index % 4 ? "INFO " : "WARN ").arg(Index % 3 + 1).arg(4096 * (Index + 1)).arg(Index % 5 ? "done" : "retry");
        write(config_.filePath("server.log"), Lines.join('\n').toUtf8());
        DocumentWorkspaceWidget Window(config_.filePath("recovery-captures"));
        Window.resize(1100, 640);
        Window.show();
        Window.Handle({{"action", "open"}, {"path", config_.filePath("server.log")}});
        QTRY_VERIFY(Window.IsIdle());
        auto* Text = Window.findChild<QTextView*>();
        QVERIFY(Text && Text->Marks());
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text->Backend());
        const auto Mark = [&](const char* Word, int Slot) {
            const int At = int(Text->Content().indexOf(QLatin1String(Word)));
            Backend->setSelectionByPos(At, At + int(qstrlen(Word)));
            Text->Marks()->Toggle(Slot);
        };
        Mark("WARN", 0); Mark("done", 1); Mark("worker-1", 2); Mark("ERROR", 3);
        const int Caret = int(Text->Content().indexOf("offset")) + 2;
        Backend->setSelectionByPos(Caret, Caret);
        QTRY_VERIFY(Text->Marks()->Idle());
        QTest::qWait(300);
        const QString Theme = ThemeManager::instance().currentTheme() == ThemeManager::Dark ? "dark" : "light";
        QVERIFY(Window.grab().save(QDir(Shots).filePath(QStringLiteral("editor-%1.png").arg(Theme))));
        auto* Colours = Window.findChild<QMenu*>("documentEditMenu")->findChild<QMenu*>("wordMarkMenu");
        emit Colours->aboutToShow();
        Colours->adjustSize();
        QVERIFY(Colours->grab().save(QDir(Shots).filePath(QStringLiteral("menu-%1.png").arg(Theme))));
    }

private:
    QTemporaryDir config_;
};

int main(int Argc, char** Argv)
{
    TimedApplication App(Argc, Argv);
    App.setAttribute(Qt::AA_Use96Dpi, true);
    hc::fonts::RegisterBundledFonts();
    DocumentThemeAdapter::Install(App);
    const bool Dark = qEnvironmentVariableIntValue("HC_WORD_MARKS_DARK") != 0;
    fm::style::ThemeManager::instance().setScheme(Dark ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light);
    ThemeManager::instance().setTheme(Dark ? ThemeManager::Dark : ThemeManager::Light);
    WordMarksTests Tests;
    return QTest::qExec(&Tests, Argc, Argv);
}

#include "tstWordMarks.moc"
