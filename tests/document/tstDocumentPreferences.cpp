#include "stdafx.h"
#include "UniqueLibs/settings/appSettings.hpp"
#include "commonLibs/document/epub/epubAppearance.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../nativeTestInput.hpp"
#include <imm.h>
#include <QAbstractScrollArea>
#include <type_traits>
#include "HyperEditor/editorInstance.hpp"
#include "UniqueLibs/startupTrace.hpp"
#include "thirdparty/scintilla-qt/PlatQtMetrics.hpp"
#include "UniqueLibs/productTheme.hpp"
#include <future>
#include <iostream>
#include <QUuid>
#include "UniqueLibs/document/documentSettingsDialog.hpp"
#include "UniqueLibs/document/comicCache.hpp"
#include "tools/epub/render/readingSettings.hpp"
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "documentTabsProbe.hpp"
#include "UniqueLibs/document/imageFullscreen.hpp"
#include "text/QTextView.h"
#include "UniqueLibs/document/documentViewPane.hpp"
#include "UniqueLibs/document/markdownDocumentView.hpp"
#include "UniqueLibs/document/markdownProcessView.hpp"
#include "UniqueLibs/document/epubSourceEditor.hpp"
#include "UniqueLibs/document/epubProcessView.hpp"
#include "UniqueLibs/document/epubSourceTabs.hpp"
#include "UniqueLibs/document/epubLineShifts.hpp"
#include "text/ColumnRulerWidget.h"
#include <QClipboard>
#include <QSaveFile>
#include <QBuffer>
#include <QLockFile>
#include <QtCore/private/qzipwriter_p.h>
#include <QDoubleSpinBox>
#include <QGroupBox>
#include <QLayout>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolBar>
#include <QToolButton>
#include <QProcess>
#include <QMenu>
#include <QMenuBar>
#include <QStyleOptionSlider>
#include <fmstyle/ThemeManager.h>
#include "UniqueLibs/inputIndicatorSettings.hpp"
#include "UniqueLibs/productFont.hpp"
#include <fmstyle/PaperFluentStyle.h>
#include "thirdparty/scintilla-qt/PlatQtTextRendering.hpp"
#include "core/ExternalChangeWatcher.h"
#include "core/AppSettings.h"
#include "core/ThemeManager.h"
#include "core/ToolbarIcons.h"
#include <QWindow>
#include <QScreen>
#include "text/ITextEditorBackend.h"
#include <QApplication>
#include "UniqueLibs/document/documentShortcutRegistry.hpp"
#include "text/FindReplaceWidget.h"
#include <QTabWidget>
#include <QStackedWidget>
#include <QTreeWidget>
#include <QInputMethodEvent>
#include "text/ScintillaEditorSettings.h"
#include <QMessageBox>
#include <QAction>
#include "text/ScintillaQtDirectBackend.h"
#include "text/TextLexerRegistry.h"
#include <Scintilla.h>
#include <SciLexer.h>
#include <ILexer.h>
#include <Lexilla.h>
#include <QJsonDocument>
#include <QTableWidget>
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <qt_windows.h>
#include <QSet>
#include <QCheckBox>
#include <QComboBox>
#include <QFontComboBox>
#include <QFontInfo>
#include <QKeySequenceEdit>
#include <QListWidget>
#include <QSlider>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QtTest>
#include <QtConcurrentRun>
#include <QThreadPool>
#include <QThread>
#include <QSemaphore>
#include <QSplitter>
#include <QWidgetAction>
#include "UniqueLibs/document/documentTextCodec.hpp"
#include "UniqueLibs/document/textDocumentMetrics.hpp"
#include "commonLibs/document/epub/epubScrollRequest.hpp"
static_assert(!std::is_invocable_v<decltype(&AppSettings::value), AppSettings*, const QString&, const QVariant&>);
using namespace hc::settings;
using namespace hc::document;
namespace {
    bool WriteInputBaseline(const QString& Kind, qint64 Bytes, const QList<qint64>& Times,
        const QString& Measurement = "synchronous-handler-nanoseconds")
    {
        const auto Path = qEnvironmentVariable("HC_INPUT_BASELINE_RESULTS");
        if (Path.isEmpty()) return true;
        QJsonArray Samples; for (const auto Value : Times) Samples.append(QString::number(Value));
        const auto Record = QJsonDocument(QJsonObject{{"kind", Kind}, {"bytes", Bytes},
            {"label", qEnvironmentVariable("HC_INPUT_BASELINE_LABEL")},
            {"measurement", Measurement}, {"samples", Samples}}).toJson(QJsonDocument::Compact) + '\n';
        QFile File(Path);
        return File.open(QIODevice::WriteOnly | QIODevice::Append) && File.write(Record) == Record.size() && File.flush();
    }
}
class DocumentPreferencesTests : public QObject {
    Q_OBJECT
    static QByteArray Read(const QString& Path) { QFile File(Path); if (!File.open(QIODevice::ReadOnly)) return {}; return File.readAll(); }
    static void Write(const QString& Path, const QByteArray& Bytes) { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write(Bytes), Bytes.size()); }
    static QByteArray workspaceBook(int Paragraphs=100,bool Bom=false,int Repeat=0)
    {
        QByteArray Bytes;QBuffer Buffer(&Bytes);if(!Buffer.open(QIODevice::WriteOnly))return {};
        QZipWriter Zip(&Buffer);Zip.setCompressionPolicy(QZipWriter::NeverCompress);
        Zip.addFile("mimetype","application/epub+zip");
        Zip.addFile("META-INF/container.xml","<container xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\" version=\"1.0\"><rootfiles><rootfile full-path=\"EPUB/content.opf\" media-type=\"application/oebps-package+xml\"/></rootfiles></container>");
        Zip.addFile("EPUB/content.opf","<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" unique-identifier=\"id\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:identifier id=\"id\">workspace-test</dc:identifier><dc:title>Workspace</dc:title><dc:language>ko</dc:language><meta property=\"dcterms:modified\">2026-11-03T00:00:00Z</meta></metadata><manifest><item id=\"one\" href=\"one.xhtml\" media-type=\"application/xhtml+xml\"/><item id=\"two\" href=\"two.xhtml\" media-type=\"application/xhtml+xml\"/><item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/></manifest><spine><itemref idref=\"one\"/><itemref idref=\"two\"/></spine></package>");
        Zip.addFile("EPUB/nav.xhtml","<html xmlns=\"http://www.w3.org/1999/xhtml\" xmlns:epub=\"http://www.idpf.org/2007/ops\"><head><title>Contents</title></head><body><nav epub:type=\"toc\"><ol><li><a href=\"one.xhtml\">First</a></li><li><a href=\"two.xhtml\">Second</a></li></ol></nav></body></html>");
        QByteArray Chapter=QByteArray(Bom?"\xef\xbb\xbf":"")+"<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>Chapter</title></head><body>\n";
        for(int I=0;I<Paragraphs;++I)Chapter+="<p>workspace paragraph "+QByteArray::number(I)+" 가나다"+QByteArray(" long words for wrapping").repeated(Repeat)+" text</p>\n";
        Chapter+="</body></html>";Zip.addFile("EPUB/one.xhtml",Chapter);Zip.addFile("EPUB/two.xhtml",Chapter);Zip.close();
        return Zip.status()==QZipWriter::NoError?Bytes:QByteArray{};
    }
private slots:
    void immutableTextSnapshotsFollowEdits()
    {
        using hc::document::TextSnapshot;
        std::string Expected(4 * 1024 * 1024, 'a');
        TextSnapshot Current(Expected);
        const auto Original = Current;
        quint32 Random = 17;
        for (int Step = 0; Step < 1000; ++Step) {
            Random = Random * 1664525u + 1013904223u;
            const auto Position = Random % Expected.size();
            const auto Removed = qMin(std::size_t(Step % 23), Expected.size() - Position);
            const auto Inserted = std::to_string(Step) + "\r\n";
            Current = Current.Replace(Position, Removed, Inserted);
            Expected.replace(Position, Removed, Inserted);
            QCOMPARE(Current.Size(), Expected.size());
            QVERIFY(Current.Depth() < 32);
            if (Step % 97 == 0) QCOMPARE(Current.Bytes(), Expected);
        }
        QCOMPARE(Current.Bytes(), Expected);
        QCOMPARE(Original.Bytes(), std::string(4 * 1024 * 1024, 'a'));
        QVERIFY(!Current.MayEqual(Original));
        const auto Rebuilt = Current.Replace(0, Current.Size(), Original.Bytes());
        QVERIFY(Rebuilt.MayEqual(Original));
        QCOMPARE(Rebuilt.Bytes(), Original.Bytes());

        QTextView View;
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(View.Backend());
        Backend->SetTextUtf8("first\r\nsecond");
        const auto Before = Backend->CaptureTextSnapshot();
        Backend->Send(SCI_GOTOPOS, 5);
        Backend->replace(QString::fromUtf8("\xed\x95\x9c\xf0\x9f\x98\x8a"));
        QCOMPARE(Backend->CaptureTextSnapshot().Bytes(), View.Content().toUtf8().toStdString());
        Backend->Send(SCI_UNDO);
        QCOMPARE(Backend->CaptureTextSnapshot().Bytes(), Before.Bytes());
        Backend->SetTextUtf8("replacement");
        QCOMPARE(Backend->CaptureTextSnapshot().Bytes(), std::string("replacement"));
        QCOMPARE(Before.Bytes(), std::string("first\r\nsecond"));
    }
    void rstFoldsRejectObsoleteSnapshot()
    {
        QTextView View;
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(View.Backend());
        const auto Old = QByteArray("Title\n=====\n\nbody\n\n").repeated(2000);
        Backend->SetTextUtf8(Old);
        QVERIFY(Backend->applyLanguage("reStructuredText"));
        QTest::qWait(210); // starts the idle fold job / bounded application
        const auto Latest = QByteArray("Section\n-------\n\n.. note::\n\n    body\n\n").repeated(1000);
        Backend->SetTextUtf8(Latest);
        const auto Folds = hc::rst::syntax::computeFoldLevels(Latest.toStdString());
        const auto Matches = [&] {
            for (int Line = 0; Line < int(Folds.size()); ++Line) {
                const auto& Fold = Folds[Line];
                const int Expected = (SC_FOLDLEVELBASE + qBound(0, Fold.level, 0x3ff))
                    | (Fold.header ? SC_FOLDLEVELHEADERFLAG : 0) | (Fold.blank ? SC_FOLDLEVELWHITEFLAG : 0);
                if (Backend->Send(SCI_GETFOLDLEVEL, Line) != Expected) return false;
            }
            return true;
        };
        QTRY_VERIFY_WITH_TIMEOUT(Matches(), 5000);
        QCOMPARE(Backend->CaptureTextSnapshot().Bytes(), Latest.toStdString());
    }
    void snapshotLineEndingsOnOpen()
    {
        QTemporaryDir Temp;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        ::AppSettings().setValue("textView/defaultLineEnding", "CR");
        struct Example { QByteArray bytes_; QString status_; QTextView::LineEnding enter_; };
        for (const auto& Sample : QList<Example>{
            {{}, "LF", QTextView::CR}, {"no breaks", "LF", QTextView::CR},
            {"one\ntwo", "LF", QTextView::LF}, {"one\rtwo", "CR", QTextView::CR},
            {"one\ntwo\rthree", "MIXED", QTextView::CR},
            {QByteArray(4095, 'x') + "\r\n" + QByteArray(4096, 'y'), "CRLF", QTextView::CRLF},
            {"one\ntwo\rthree\r\n", "MIXED", QTextView::CRLF}}) {
            TextInput Input; Input.bytes_ = Sample.bytes_; Input.path_ = Temp.filePath("eol.txt");
            auto Decoded = DecodeTextInput(std::move(Input)); QVERIFY(Decoded.HasValue());
            QCOMPARE(Decoded.Value().eol_, Sample.status_);
            DocumentViewPane Pane; QVERIFY(Pane.Load(Decoded.Value(), false));
            auto* View = Pane.findChild<QTextView*>(); QVERIFY(View);
            QCOMPARE(View->detectedLineEnding(), Sample.enter_);
            const auto Snapshot = Pane.CaptureTextSnapshot();
            QCOMPARE(Snapshot.SerializedBytes(), Sample.bytes_.toStdString());
            const auto Stats = CountLineEndings(Snapshot);
            const auto Expected = CountLineEndings(QByteArrayView(Sample.bytes_));
            QCOMPARE(Stats.crlf_, Expected.crlf_);
            QCOMPARE(Stats.lf_, Expected.lf_);
            QCOMPARE(Stats.cr_, Expected.cr_);
            if (Sample.bytes_.size() > 4096) {
                const auto Split = Snapshot.Replace(4096, 0, "x");
                const auto After = CountLineEndings(Split);
                QCOMPARE(After.crlf_, 0);
                QCOMPARE(After.lf_, 1);
                QCOMPARE(After.cr_, 1);
                QCOMPARE(CountLineEndings(Split.Replace(4096, 1, "")).crlf_, 1);
            }
        }
    }
    void indentPickerReadsFirstTwoThousandLines()
    {
        QTemporaryDir Temp;
        TextInput Input; Input.path_ = Temp.filePath("indent.txt");
        Input.text_ = QStringLiteral("  한글\r\n").repeated(1999) + QStringLiteral("\t마지막\r\t제외\n");
        DocumentViewPane Pane; QVERIFY(Pane.Load(Input, false));
        QWidget Anchor;
        Pane.OpenStatusPicker("indent", &Anchor);
        const auto Notes = Anchor.findChildren<QLabel*>();
        QVERIFY(std::any_of(Notes.begin(), Notes.end(), [](const QLabel* Label) {
            return Label->text().contains(QStringLiteral("탭 들여쓰기 1줄 · 공백 들여쓰기 1999줄"));
        }));
    }
    void encodingPickerUsesCurrentText()
    {
        QTemporaryDir Temp;
        TextInput Input; Input.path_ = Temp.filePath("encoding.txt");
        Input.encoding_ = "UTF-8";
        Input.text_ = QStringLiteral("한글🙂🙂");
        DocumentViewPane Pane; QVERIFY(Pane.Load(Input, false));
        auto* View = Pane.findChild<QTextView*>(); QVERIFY(View);
        const auto Cp949Note = [&]() -> QString {
            QWidget Anchor;
            Pane.OpenStatusPicker("encoding", &Anchor);
            for (auto* List : Anchor.findChildren<QListWidget*>()) {
                if (List->count() != SaveEncodings().size()) continue;
                for (int I = 0; I < List->count(); ++I) {
                    auto* Item = List->item(I);
                    if (Item->text().contains("CP949"))
                        return Item->data(Qt::AccessibleTextRole).toString();
                }
            }
            return {};
        };
        QVERIFY(Cp949Note().contains(QStringLiteral("표현 불가 2자")));
        View->Backend()->setText(QStringLiteral("한글"));
        const auto Note = Cp949Note();
        QVERIFY(Note.contains("CP949"));
        QVERIFY(!Note.contains(QStringLiteral("표현 불가")));
    }
    void encodingCandidateScanCost()
    {
        if (!qEnvironmentVariableIsSet("MRST_PERF")) QSKIP("opt-in encoding benchmark");
        QTemporaryDir Temp;
        TextInput Input; Input.path_ = Temp.filePath("encoding-cost.txt"); Input.encoding_ = "UTF-8";
        const auto Candidates = SaveEncodings();
        for (const bool Lossy : {false, true}) {
            Input.text_ = QStringLiteral("abcdefghijklmn\r\n").repeated(65536);
            if (Lossy) Input.text_.append(QStringLiteral("🙂"));
            DocumentViewPane Pane; QVERIFY(Pane.Load(Input, false));
            auto* View = Pane.findChild<QTextView*>(); QVERIFY(View);
            QList<qint64> Previous, Shared, Legacy;
            for (int Run = 0; Run < 6; ++Run) {
                for (int Step = 0; Step < 2; ++Step) {
                    const bool Reuse = (Step + Run) % 2;
                    QElapsedTimer Timer; Timer.start();
                    const auto Content = Reuse ? View->Content() : QString{};
                    qsizetype Missing = 0;
                    for (const auto& Info : Candidates) {
                        QElapsedTimer Conversion; Conversion.start();
                        Missing += FindUnrepresentable(Reuse ? Content : View->Content(), Info.name_).count_;
                        if (Reuse && Run && Info.name_ == "CP949") Legacy.append(Conversion.nsecsElapsed());
                    }
                    const auto Ns = Timer.nsecsElapsed();
                    QCOMPARE(Missing, Lossy ? 1 : 0);
                    if (Run) (Reuse ? Shared : Previous).append(Ns);
                }
            }
            const auto MedianMs = [](QList<qint64> Times) {
                std::sort(Times.begin(), Times.end());
                return Times[Times.size() / 2] / 1.e6;
            };
            qInfo() << "Encoding candidates (ms), lossy:" << Lossy << "per-candidate read:" << MedianMs(Previous)
                    << "shared read:" << MedianMs(Shared) << "CP949 within shared:" << MedianMs(Legacy);
        }
    }
    void incrementalEncodingMatchesWholeDocument()
    {
        QTemporaryDir Temp;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Mixed = QString::fromUtf8("ASCII\r\n\xed\x95\x9c\xea\xb8\x80 \xf0\x9f\x98\x8a e\xcc\x81\n").repeated(1500);
        for (const QString Encoding : {"UTF-8", "UTF-16LE", "UTF-16BE", "CP949", "Shift_JIS", "GB18030", "ISO-8859-1"}) {
            TextInput Input; Input.path_ = Temp.filePath("encoding.txt"); Input.encoding_ = Encoding;
            Input.text_ = Mixed; Input.bytes_ = Mixed.toUtf8(); Input.bom_ = Encoding.startsWith("UTF-");
            if (const auto Encoded = EncodeDocumentText(Mixed, Encoding, Input.bom_); Encoded.HasValue())
                Input.bytes_ = Encoded.Value();
            DocumentViewPane Pane; QVERIFY(Pane.Load(Input, false));
            auto* View = Pane.findChild<QTextView*>(); QVERIFY(View);
            auto* Backend = static_cast<ScintillaQtDirectBackend*>(View->Backend());
            const auto Frozen = Pane.CaptureTextSnapshot();
            const auto Check = [&] {
                const auto Source = View->Content(); const auto Expected = EncodeDocumentText(Source, Encoding, Input.bom_);
                const auto Snapshot = Pane.CaptureTextSnapshot();
                const auto Stats = CountLineEndings(Snapshot);
                const auto ExpectedStats = CountLineEndings(QStringView(Source));
                QCOMPARE(Stats.crlf_, ExpectedStats.crlf_);
                QCOMPARE(Stats.lf_, ExpectedStats.lf_);
                QCOMPARE(Stats.cr_, ExpectedStats.cr_);
                QCOMPARE(Snapshot.Bytes(), Source.toUtf8().toStdString());
                QCOMPARE(Snapshot.SerializedBytes(), (Expected.HasValue() ? Expected.Value() : Source.toUtf8()).toStdString());
                QCOMPARE(Snapshot.SerializationError(), Expected.HasValue() ? std::string{} : Expected.Failure().code_);
                QCOMPARE(Snapshot.SerializedSize(), Snapshot.SerializedBytes().size());
            };
            Check(); if (QTest::currentTestFailed()) return;
            for (int At = 0; At < 30; ++At) {
                Backend->Send(SCI_GOTOPOS, Backend->Send(SCI_POSITIONFROMLINE, At * 3));
                Backend->replace(QString::fromUtf8("\xea\xb0\x80\r\n"));
                Check(); if (QTest::currentTestFailed()) return;
            }
            QCOMPARE(Frozen.Bytes(), Mixed.toUtf8().toStdString());
            Backend->Send(SCI_SELECTALL); Backend->replace("plain\r\ntext\n");
            Check(); if (QTest::currentTestFailed()) return;
            QCOMPARE(Pane.CaptureTextSnapshot().LineEndings(), 5u);
            QVERIFY(Pane.CaptureTextSnapshot().SerializationError().empty());
            Backend->Send(SCI_SELECTALL); Backend->replace("");
            Check(); if (QTest::currentTestFailed()) return;
        }
    }
    void rstFoldPublicationKeepsViewport_data()
    {
        QTest::addColumn<bool>("Wrap");
        QTest::addColumn<bool>("Above");
        QTest::newRow("wrapped-below") << true << false;
        QTest::newRow("unwrapped-below") << false << false;
        QTest::newRow("wrapped-above") << true << true;
        QTest::newRow("unwrapped-above") << false << true;
    }
    void rstFoldPublicationKeepsViewport()
    {
        QFETCH(bool, Wrap);
        QFETCH(bool, Above);
        QTextView View; View.resize(540, 360); View.show();
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(View.Backend());
        QByteArray Source;
        for (int At = 0; At < 500; ++At) Source += "Title\n=====\n\n" + QByteArray("wrapped body text ").repeated(18) + "\n\n";
        Backend->SetTextUtf8(Source); View.SetWordWrapMode(Wrap ? 2 : 0);
        QVERIFY(Backend->applyLanguage("reStructuredText"));
        QTRY_VERIFY(Backend->Send(SCI_GETFOLDLEVEL, 1) & SC_FOLDLEVELHEADERFLAG);
        Backend->Send(SCI_FOLDLINE, 1, SC_FOLDACTION_CONTRACT);
        Backend->Send(SCI_FOLDLINE, 11, SC_FOLDACTION_CONTRACT);
        QVERIFY(!Backend->Send(SCI_GETLINEVISIBLE, 3));
        const auto Position = Backend->Send(SCI_POSITIONFROMLINE, 103);
        Backend->Send(SCI_SETSEL, Position + 3, Position + 7);
        QTest::qWait(400); // finish initial wrapping before taking the viewport anchor
        Backend->Send(SCI_SETFIRSTVISIBLELINE, Backend->Send(SCI_VISIBLEFROMDOCLINE, 103) + (Wrap ? 1 : 0));
        if (!Wrap) Backend->Send(SCI_SETXOFFSET, 70);
        const auto Top = Backend->Send(SCI_GETFIRSTVISIBLELINE);
        const auto Line = Backend->Send(SCI_DOCLINEFROMVISIBLE, Top);
        const auto SubLine = Top - Backend->Send(SCI_VISIBLEFROMDOCLINE, Line);
        const auto Height = Backend->Send(SCI_TEXTHEIGHT, Line);
        const auto Y = Backend->Send(SCI_POINTYFROMPOSITION, 0, Position + 3);
        const auto Anchor = Backend->Send(SCI_GETANCHOR), Caret = Backend->Send(SCI_GETCURRENTPOS);
        const auto Offset = Backend->Send(SCI_GETXOFFSET);
        // Change fold metadata far below the viewport without moving the caret.
        const auto Edit = Backend->Send(SCI_POSITIONFROMLINE, Above ? 1 : 2003);
        Backend->Send(SCI_SETTARGETSTART, Edit); Backend->Send(SCI_SETTARGETEND, Edit + (Above ? 5 : 0));
        Backend->Send(SCI_REPLACETARGET, Above ? 5 : 4, reinterpret_cast<qintptr>(Above ? "plain" : "    "));
        const auto Expected = hc::rst::syntax::computeFoldLevels(Backend->CaptureTextSnapshot().Bytes());
        for (int Tick = 0; Tick < 120; ++Tick) {
            QTest::qWait(5);
            const auto Now = Backend->Send(SCI_GETFIRSTVISIBLELINE);
            QCOMPARE(Backend->Send(SCI_DOCLINEFROMVISIBLE, Now), Line);
            QCOMPARE(Now - Backend->Send(SCI_VISIBLEFROMDOCLINE, Line), SubLine);
            QCOMPARE(Backend->Send(SCI_TEXTHEIGHT, Line), Height);
            QCOMPARE(Backend->Send(SCI_POINTYFROMPOSITION, 0, Position + 3), Y);
            QCOMPARE(Backend->Send(SCI_GETANCHOR), Anchor); QCOMPARE(Backend->Send(SCI_GETCURRENTPOS), Caret);
            QCOMPARE(Backend->Send(SCI_GETXOFFSET), Offset);
            if (!Above) {
                QVERIFY(!Backend->Send(SCI_GETFOLDEXPANDED, 1));
                QVERIFY(!Backend->Send(SCI_GETLINEVISIBLE, 3));
            }
            QVERIFY(!Backend->Send(SCI_GETFOLDEXPANDED, 11));
        }
        // Require publication to have completed; a never-applied result must not pass stability checks.
        QTRY_COMPARE(Backend->Send(SCI_GETFOLDLEVEL, 2003) & SC_FOLDLEVELNUMBERMASK,
            SC_FOLDLEVELBASE + Expected[2003].level);
        if (Above) {
            QTRY_VERIFY(!(Backend->Send(SCI_GETFOLDLEVEL, 1) & SC_FOLDLEVELHEADERFLAG));
            QVERIFY(Backend->Send(SCI_GETLINEVISIBLE, 3));
        }
    }
    void textLayoutKeepsViewport_data()
    {
        QTest::addColumn<QString>("Language"); QTest::addColumn<int>("Wrap");
        QTest::newRow("markdown-wrapped") << QString("Markdown") << 2;
        QTest::newRow("markdown-unwrapped") << QString("Markdown") << 0;
        QTest::newRow("text-wrapped") << QString{} << 2;
        QTest::newRow("text-unwrapped") << QString{} << 0;
    }
    void textLayoutKeepsViewport()
    {
        QFETCH(QString, Language); QFETCH(int, Wrap);
        QTextView View; View.resize(540, 360); View.show();
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(View.Backend());
        const auto Source = (QByteArray("# Heading\n\n") + QByteArray("wrapped body text ").repeated(18) + "\n\n").repeated(500);
        Backend->SetTextUtf8(Source); View.SetWordWrapMode(Wrap);
        if (!Language.isEmpty()) QVERIFY(Backend->applyLanguage(Language));
        Backend->Send(SCI_COLOURISE, 0, -1);
        const auto Position = Backend->Send(SCI_POSITIONFROMLINE, 102);
        Backend->Send(SCI_SETSEL, Position + 3, Position + 7);
        QTest::qWait(400);
        Backend->Send(SCI_SETFIRSTVISIBLELINE, Backend->Send(SCI_VISIBLEFROMDOCLINE, 102) + (Wrap ? 1 : 0));
        if (!Wrap) Backend->Send(SCI_SETXOFFSET, 70);
        const auto Top = Backend->Send(SCI_GETFIRSTVISIBLELINE);
        const auto Height = Backend->Send(SCI_TEXTHEIGHT, 102);
        const auto Y = Backend->Send(SCI_POINTYFROMPOSITION, 0, Position + 3);
        const auto Offset = Backend->Send(SCI_GETXOFFSET);
        const auto Edit = Backend->Send(SCI_POSITIONFROMLINE, 1802);
        Backend->Send(SCI_SETTARGETSTART, Edit); Backend->Send(SCI_SETTARGETEND, Edit);
        Backend->Send(SCI_REPLACETARGET, 4, reinterpret_cast<qintptr>("    "));
        for (int Tick = 0; Tick < 120; ++Tick) {
            QTest::qWait(5);
            QCOMPARE(Backend->Send(SCI_GETFIRSTVISIBLELINE), Top);
            QCOMPARE(Backend->Send(SCI_TEXTHEIGHT, 102), Height);
            QCOMPARE(Backend->Send(SCI_POINTYFROMPOSITION, 0, Position + 3), Y);
            QCOMPARE(Backend->Send(SCI_GETANCHOR), Position + 3);
            QCOMPARE(Backend->Send(SCI_GETCURRENTPOS), Position + 7);
            QCOMPARE(Backend->Send(SCI_GETXOFFSET), Offset);
        }
    }
    void markdownRendererErrorKeepsSourceGeometry_data()
    {
        QTest::addColumn<QString>("Mode");
        QTest::newRow("source") << QString("source");
        QTest::newRow("split") << QString("split");
    }
    void markdownRendererErrorKeepsSourceGeometry()
    {
        QFETCH(QString, Mode);
        QTemporaryDir Temp; QVERIFY(Temp.isValid());
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        auto* Source = new QTextView;
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Source->Backend());
        Backend->SetTextUtf8(QByteArray("# Heading\n\nBody text\n").repeated(100));
        MarkdownDocumentView View(Source, Temp.filePath("layout.md"), true);
        View.resize(900, 650); View.show(); QVERIFY(View.Run("markdown." + Mode));
        QTest::qWait(150);
        Backend->Send(SCI_GOTOPOS, 20); Backend->Send(SCI_SETFIRSTVISIBLELINE, 1);
        const auto Geometry = Source->geometry(), WindowGeometry = View.geometry();
        const auto Top = Backend->Send(SCI_GETFIRSTVISIBLELINE), Height = Backend->Send(SCI_TEXTHEIGHT, 1);
        auto* Process = View.findChild<MarkdownProcessView*>(); QVERIFY(Process);
        auto* Message = View.findChild<QLabel*>("markdownRenderError"); QVERIFY(Message);
        const auto Error = QString("Renderer unavailable. Details remain inside the preview.\n").repeated(80);
        Process->Reported({{"type", "error"}, {"message", Error}});
        QTest::qWait(50);
        QCOMPARE(Message->text(), Error);
        QCOMPARE(Source->geometry(), Geometry); QCOMPARE(View.geometry(), WindowGeometry);
        QCOMPARE(Backend->Send(SCI_GETFIRSTVISIBLELINE), Top); QCOMPARE(Backend->Send(SCI_TEXTHEIGHT, 1), Height);
        View.Refresh(true); QTest::qWait(50);
        QCOMPARE(Source->geometry(), Geometry); QCOMPARE(View.geometry(), WindowGeometry);
        QCOMPARE(Backend->Send(SCI_GETFIRSTVISIBLELINE), Top);
    }
    void previewSplitterDrag_data()
    {
        QTest::addColumn<QString>("Format");
        QTest::newRow("markdown-viewer") << QString("viewer");
        QTest::newRow("markdown-editor") << QString("editor");
        QTest::newRow("epub-horizontal") << QString("horizontal");
        QTest::newRow("epub-vertical") << QString("vertical");
    }
    void previewSplitterDrag()
    {
        QFETCH(QString, Format);
        QTemporaryDir Temp;
        const auto OldConfig = qApp->property("documentViewsConfigDir"), OldWorkspace = qApp->property("epubWorkspaceDirectory");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        qApp->setProperty("epubWorkspaceDirectory", Temp.path());
        const auto Restore = qScopeGuard([&] {
            qApp->setProperty("documentViewsConfigDir", OldConfig);
            qApp->setProperty("epubWorkspaceDirectory", OldWorkspace);
        });
        const bool Markdown = Format == "viewer" || Format == "editor";
        // Exercise layouts persisted by older versions, which explicitly enabled live resizing.
        const auto SaveOldLayout = [](const QString& Key, Qt::Orientation Orientation, int Count) {
            QSplitter Old(Orientation);
            for(int I = 0; I < Count; ++I) Old.addWidget(new QWidget);
            Old.setSizes(QList<int>(Count, 240));
            Old.setOpaqueResize(true);
            ::AppSettings Settings;
            Settings.setValue(Key, QString::fromLatin1(Old.saveState().toBase64()));
        };
        if(Markdown) SaveOldLayout("markdown/layout/" + Format, Qt::Horizontal, 3);
        else {
            SaveOldLayout("epubEditor/layout/outer", Qt::Horizontal, 2);
            SaveOldLayout("epubEditor/layout/work", Qt::Vertical, 2);
            SaveOldLayout("epubEditor/layout/main", Format == "vertical" ? Qt::Vertical : Qt::Horizontal, 2);
        }
        std::unique_ptr<QWidget> Window;
        if(Markdown) {
            auto Pane = std::make_unique<DocumentViewPane>();
            TextInput Input; Input.path_ = Temp.filePath("split.md"); Input.text_ = "# Splitter\n\nPreview remains visible while dragging.\n";
            Input.bytes_ = Input.text_.toUtf8(); Input.encoding_ = "UTF-8"; Input.eol_ = "LF";
            QVERIFY(Pane->Load(Input, true, Format == "editor"));
            QVERIFY(Pane->RunViewCommand("markdown.split"));
            Window = std::move(Pane);
        } else {
            auto Editor = std::make_unique<EpubSourceEditor>(workspaceBook(), Temp.filePath("split.epub"));
            Editor->SetRecoveryEnabled(false);
            Editor->findChild<QAction*>("epubAutoPreview")->setChecked(false);
            Editor->ConfigurePreview({});
            QTRY_VERIFY_WITH_TIMEOUT(Editor->IsReady(), 15000);
            QVERIFY(Editor->Execute({{"action", "epub.edit.layout"}, {"orientation", Format},
                {"tree", true}, {"problems", true}, {"preview", true}})["accepted"].toBool());
            Window = std::move(Editor);
        }
        Window->resize(1280, 900); Window->show();
        QVERIFY(QTest::qWaitForWindowExposed(Window.get()));
        QTest::qWait(250);
        if(Markdown) {
            const auto* View = Window->findChild<MarkdownDocumentView*>();
            QTRY_VERIFY_WITH_TIMEOUT(View->State()["renderedRevision"].toInteger(-2)
                == View->State()["revision"].toInteger(-1), 30000);
        }
        const auto Splitters = Markdown ? Window->findChild<MarkdownDocumentView*>()->findChildren<QSplitter*>()
                                       : Window->findChildren<QSplitter*>();
        QVERIFY(!Splitters.isEmpty());
        int Drags = 0;
        for(auto* Splitter : Splitters) {
            for(int I = 1; I < Splitter->count(); ++I) {
                auto* Handle = Splitter->handle(I);
                if(!Handle->isVisible() || !Splitter->widget(I - 1)->isVisible() || !Splitter->widget(I)->isVisible()) continue;
                QList<QRect> Before;
                for(int J = 0; J < Splitter->count(); ++J) Before.append(Splitter->widget(J)->geometry());
                QSignalSpy Moved(Splitter, &QSplitter::splitterMoved);
                const auto Start = Handle->rect().center();
                QTest::mousePress(Handle, Qt::LeftButton, Qt::NoModifier, Start);
                QPoint End;
                for(int Step = 1; Step <= 6; ++Step) {
                    End = Start + (Splitter->orientation() == Qt::Horizontal ? QPoint(10 * Step, 0) : QPoint(0, 10 * Step));
                    QMouseEvent Move(QEvent::MouseMove, End, Handle->mapToGlobal(End), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(Handle, &Move);
                    QTest::qWait(20);
                    for(int J = 0; J < Splitter->count(); ++J) QCOMPARE(Splitter->widget(J)->geometry(), Before[J]);
                    QCOMPARE(Moved.count(), 0);
                }
                QTest::mouseRelease(Handle, Qt::LeftButton, Qt::NoModifier, End);
                QCOMPARE(Moved.count(), 1);
                QVERIFY(Splitter->widget(I - 1)->geometry() != Before[I - 1]);
                ++Drags;
            }
        }
        QVERIFY(Drags > 0);
    }
    void hostedChromeFollowsProductFont()
    {
        QTemporaryDir Temp; QVERIFY(Temp.isValid());
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        auto& Theme = fm::style::ThemeManager::instance();
        const auto Before = Theme.uiFontPx();
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); Theme.setUiFontPx(Before); });
        const auto Save = [&](QString Family, int Size, bool Viewer = false, const QJsonObject& Chrome = {}) {
            QJsonObject Dialog{{"family", Family}}, Menu{{"family", "Tahoma"}};
            hc::defaults::SetFontSize(Dialog, Size);
            hc::defaults::SetFontSize(Menu, Size == 15 ? 16 : 19);
            QJsonObject Fonts{{"dialog", Dialog}, {"menu", Menu},
                {"areas", QJsonObject{{"documentChrome", !Chrome.isEmpty() ? "custom" : Viewer ? "viewer" : "screen"}}}};
            if (!Chrome.isEmpty()) Fonts["documentChrome"] = Chrome;
            const QJsonObject Product{{"schemaVersion", 1}, {"appearance", QJsonObject{{"fonts", Fonts}}}};
            // 실제 설정과 같은 원자 교체로 디렉터리 감시를 깨운다. screen과 viewer는 길이가 같다.
            QSaveFile File(Temp.filePath("HyperCommander.json"));
            QVERIFY(File.open(QIODevice::WriteOnly));
            const auto Data = QJsonDocument(Product).toJson();
            QCOMPARE(File.write(Data), Data.size());
            QVERIFY(File.commit());
        };
        Save("Malgun Gothic", 15);
        const auto Path = Temp.filePath("sample.txt");
        Write(Path, "sample");
        const auto AppFont = QApplication::font();
        DocumentWorkspaceWidget Window(Temp.filePath("recovery"), true);
        Window.show();
        QCOMPARE(Window.font().pointSizeF(), 15 * 0.75);
        QCOMPARE(Window.font().family(), QString("Malgun Gothic"));
        QVERIFY(!Window.Handle({{"action", "open"}, {"path", Path}}).contains("error"));
        QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(), 15000);
        auto* Text = Window.findChild<QTextView*>(); QVERIFY(Text);
        const auto Body = Text->editorFont();
        auto* Status = Window.findChild<QWidget*>("documentStatusBar"); QVERIFY(Status);
        QCOMPARE(Status->font().pointSizeF(), 9.0);
        QMenu Popup(&Window); Popup.ensurePolished();
        QCOMPARE(Popup.font().pointSizeF(), 16 * 0.75);
        Save("Segoe UI", 22);
        QTRY_COMPARE_WITH_TIMEOUT(Window.font().pointSizeF(), 22 * 0.75, 5000);
        QCOMPARE(Window.font().family(), QString("Segoe UI"));
        auto* Menu = Window.findChild<QMenuBar*>("mainMenu"); QVERIFY(Menu);
        QCOMPARE(Menu->font().pointSizeF(), 19 * 0.75);
        QCOMPARE(Menu->font().family(), QString("Tahoma"));
        QCOMPARE(Popup.font(), Menu->font());
        QMenu Later(&Window); Later.ensurePolished();
        QCOMPARE(Later.font().pointSizeF(), 19 * 0.75);
        QCOMPARE(Status->font().pointSizeF(), 12 * 0.75 * 22 / 15);
        QCOMPARE(Theme.uiFontPx(), 22);
        Save("Segoe UI", 22, true);
        QTRY_COMPARE_WITH_TIMEOUT(Theme.uiFontPx(), 15, 5000);
        QCOMPARE(Window.font().family(), AppFont.family());
        QCOMPARE(Window.font().pointSizeF(), AppFont.pointSizeF());
        QCOMPARE(Menu->font().pointSizeF(), 19 * 0.75);
        Save("Segoe UI", 22);
        QTRY_COMPARE_WITH_TIMEOUT(Window.font().pointSizeF(), 22 * 0.75, 5000);
        // 문서 화면 틀을 직접 지정하면 화면 글꼴 대신 그 글꼴 · 크기를 쓴다.
        Save("Segoe UI", 22, false, QJsonObject{{"family", "Tahoma"}, {"pixelSize", 17}, {"pointSize", 13}});
        QTRY_COMPARE_WITH_TIMEOUT(Window.font().pointSizeF(), 17 * 0.75, 5000);
        QCOMPARE(Window.font().family(), QString("Tahoma"));
        QCOMPARE(Theme.uiFontPx(), 17);
        Save("Segoe UI", 22);
        QTRY_COMPARE_WITH_TIMEOUT(Window.font().pointSizeF(), 22 * 0.75, 5000);
        QCOMPARE(Text->editorFont(), Body);
        QCOMPARE(QApplication::font(), AppFont);
        const auto Appearance = hc::document::epubui::EditorAppearance();
        QVERIFY(!Appearance.contains("font"));
        QVERIFY(hc::document::epubui::ApplyAppearance(Appearance));
        QCOMPARE(QApplication::font(), AppFont);
    }

    void smallTextStartupAcceptsInputAndSaves()
    {
        QTemporaryDir Temp;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Path = Temp.filePath("startup.txt");
        Write(Path, "hello\r\n");
        DocumentWorkspaceWidget Window(Temp.path() + "/recovery");
        Window.SetClosePrompt([](const QString&) { return int(QMessageBox::Discard); });
        Window.show();
        QVERIFY(!Window.Handle({{"action", "open"}, {"path", Path}}).contains("error"));
        QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(), 15000);
        auto* Text = Window.findChild<QTextView*>(); QVERIFY(Text);
        QCOMPARE(QFontInfo(Text->editorFont()).family(), QString("D2Coding ligature"));
        auto* Pane = Window.findChild<DocumentViewPane*>(); QVERIFY(Pane);
        auto* Input = Pane->InputWidget(); QVERIFY(Input);
        Input->setFocus();
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text->Backend());
        Backend->Send(SCI_DOCUMENTEND);
        QTest::keyClicks(Input, "startup-input");
        QVERIFY(Text->Content().endsWith("startup-input"));
        Window.findChild<QAction*>("saveDocument")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(), 15000);
        QTRY_VERIFY(Read(Path).endsWith("startup-input"));
        QTRY_VERIFY_WITH_TIMEOUT(Window.RequestClose(), 15000);
    }
    void toolbarIconsRenderAtRequestedScale()
    {
        QTemporaryDir Temp;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        DocumentWorkspaceWidget Workspace(Temp.path() + "/recovery");
        auto Icon = ToolbarIcons::iconByName("save");
        QVERIFY(!Icon.isNull());
        for (const qreal Scale : {1.0, 1.5, 2.0}) {
            for (auto Mode : {QIcon::Normal, QIcon::Active, QIcon::Disabled}) {
                for (auto State : {QIcon::Off, QIcon::On}) {
                    const auto Pixmap = Icon.pixmap(QSize(24, 24), Scale, Mode, State);
                    QVERIFY(!Pixmap.isNull());
                    QCOMPARE(Pixmap.size(), QSize(qRound(24 * Scale), qRound(24 * Scale)));
                    QCOMPARE(Pixmap.devicePixelRatio(), Scale);
                    const auto Image = Pixmap.toImage();
                    bool Painted = false;
                    for (int Y = 0; Y < Image.height() && !Painted; ++Y)
                        for (int X = 0; X < Image.width(); ++X)
                            if (qAlpha(Image.pixel(X, Y))) { Painted = true; break; }
                    QVERIFY(Painted);
                }
            }
        }
        QVERIFY(Icon.pixmap(QSize(24, 24), QIcon::Normal).toImage()
            != Icon.pixmap(QSize(24, 24), QIcon::Disabled).toImage());
    }
    void windowSizePersistence_data()
    {
        QTest::addColumn<bool>("Hosted");
        QTest::newRow("viewer") << true;
        QTest::newRow("editor") << false;
    }
    void windowSizePersistence()
    {
        QFETCH(bool, Hosted);
        QTemporaryDir Temp; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Path = Temp.filePath(Hosted ? "HyperViewer.json" : "HyperEditor.json");
        Write(Path, R"({"schemaVersion":2,"sentinel":"keep","window":{"other":"keep"}})");
        JsonStore Stale(Path, hc::defaults::edit::DefaultDocument(), nullptr,
            Hosted ? JsonStore::Scope::Standalone : JsonStore::Scope::Product);
        QSize Changed;
        {
            DocumentWorkspaceWidget Window(Temp.filePath("recovery"), Hosted);
            const auto ExpectedDpr = qEnvironmentVariable("HC_UI_EXPECT_DPR");
            if (!ExpectedDpr.isEmpty()) QCOMPARE(Window.devicePixelRatioF(), ExpectedDpr.toDouble());
            QCOMPARE(hc::defaults::edit::WindowSize, QSize(1000, 900));
            QCOMPARE(Window.size(), hc::defaults::edit::WindowSize.boundedTo(Window.screen()->availableGeometry().size()));
            Window.show(); QVERIFY(QTest::qWaitForWindowExposed(&Window));
            Window.resize(760, 520); Changed = Window.size();
            const auto SavedSize = [&] {
                const auto Saved = QJsonDocument::fromJson(Read(Path)).object()["window"].toObject();
                return QSize(Saved["width"].toInt(), Saved["height"].toInt());
            };
            QTRY_COMPARE(SavedSize(), Changed);
            if (!Hosted) {
                auto Root = Stale.Object(); Root["appearance"] = QJsonObject{{"sentinel", "new"}};
                QVERIFY(Stale.Replace(Root)); QCOMPARE(SavedSize(), Changed);
            }
            Window.showMaximized(); QTest::qWait(400); QCOMPARE(SavedSize(), Changed);
            Window.showFullScreen(); QTest::qWait(400); QCOMPARE(SavedSize(), Changed);
            Window.showNormal(); QTRY_COMPARE(Window.size(), Changed);
            // Legacy image geometry must not replace the common remembered window size.
            ::AppSettings Settings; Settings.setValue("imageView/normalGeometry", QVariantList{0, 0, 500, 400});
            Settings.setValue("imageView/normalMaximized", false); Settings.setValue("imageView/fullscreen", false);
            Window.findChild<ImageFullscreen*>("imageFullscreen")->Restore(); QCOMPARE(Window.size(), Changed);
            Window.resize(740, 500); Changed = Window.size(); Window.hide();
            QCOMPARE(SavedSize(), Changed); // Closing before the debounce expires still saves.
            if (Hosted) {
                auto Root = QJsonDocument::fromJson(Read(Path)).object(); auto Geometry = Root["window"].toObject();
                Geometry["width"] = 720; Root["window"] = Geometry;
                Write(Path, QJsonDocument(Root).toJson());
                Window.RestoreWindowSize(); Changed = QSize(720, Changed.height());
                QCOMPARE(Window.size(), Changed); // A prepared viewer reads the newest saved size.
            }
        }
        const auto Saved = QJsonDocument::fromJson(Read(Path)).object();
        QCOMPARE(Saved["sentinel"].toString(), QString("keep"));
        QCOMPARE(Saved["window"].toObject()["other"].toString(), QString("keep"));
        DocumentWorkspaceWidget Reopened(Temp.filePath("recovery"), Hosted);
        QCOMPARE(Reopened.size(), Changed);
        if (Hosted) QVERIFY(!QJsonDocument::fromJson(Read(Temp.filePath("HyperEditor.json"))).object().contains("window"));
        else QVERIFY(!QFileInfo::exists(Temp.filePath("HyperViewer.json")));
    }
    void invalidWindowSize_data()
    {
        QTest::addColumn<QByteArray>("Saved");
        QTest::newRow("negative") << QByteArray(R"({"width":-1,"height":700})");
        QTest::newRow("zero") << QByteArray(R"({"width":1000,"height":0})");
        QTest::newRow("wrong-type") << QByteArray(R"({"width":"1000","height":900})");
        QTest::newRow("missing-height") << QByteArray(R"({"width":1000})");
        QTest::newRow("oversized") << QByteArray(R"({"width":100000,"height":100000})");
    }
    void imageWindowPositionFitsWorkArea()
    {
        QTemporaryDir Temp; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        DocumentWorkspaceWidget Window(Temp.filePath("recovery"));
        Window.resize(600, 400);
        Window.show(); QVERIFY(QTest::qWaitForWindowExposed(&Window));
        const auto Area = Window.screen()->availableGeometry();
        const auto Size = Window.size();
        const auto TopLeft = Area.topLeft() - QPoint(20, 20);
        QVERIFY(Area.contains(QRect(TopLeft, Size).center()));
        ::AppSettings Settings;
        Settings.setValue("imageView/normalGeometry", QVariantList{TopLeft.x(), TopLeft.y(), 500, 350});
        Settings.setValue("imageView/normalMaximized", false);
        Settings.setValue("imageView/fullscreen", false);
        Settings.sync(); QCOMPARE(Settings.status(), QSettings::NoError);
        Window.findChild<ImageFullscreen*>("imageFullscreen")->Restore();
        QTRY_VERIFY(Area.contains(Window.frameGeometry()));
        QCOMPARE(Window.frameGeometry().topLeft(), Area.topLeft());
        QCOMPARE(Window.size(), Size);
    }
    void hwpEditorWindowSize()
    {
        QTemporaryDir Temp; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Path = Temp.filePath("HyperEditor.json");
        QSize Changed;
        {
            HwpOpenWindow Window(Temp.filePath("sample.hwp"), Temp.filePath("cache"), {}, {}, true);
            QCOMPARE(Window.size(), hc::defaults::edit::WindowSize.boundedTo(Window.screen()->availableGeometry().size()));
            QVERIFY(!QFileInfo::exists(Path));
            Window.show(); QVERIFY(QTest::qWaitForWindowExposed(&Window));
            Window.resize(760, 520); Changed = Window.size(); Window.hide();
            const auto Saved = QJsonDocument::fromJson(Read(Path)).object()["window"].toObject();
            QCOMPARE(QSize(Saved["width"].toInt(), Saved["height"].toInt()), Changed);
        }
        HwpOpenWindow Reopened(Temp.filePath("sample.hwp"), Temp.filePath("cache"), {}, {}, true);
        QCOMPARE(Reopened.size(), Changed);
        QVERIFY(!QFileInfo::exists(Temp.filePath("HyperViewer.json")));
    }
    void invalidWindowSize()
    {
        QFETCH(QByteArray, Saved);
        QTemporaryDir Temp; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        for (const bool Hosted : {false, true}) {
            const auto Path = Temp.filePath(Hosted ? "HyperViewer.json" : "HyperEditor.json");
            const auto Bytes = QByteArray("{\"schemaVersion\":2,\"window\":") + Saved + "}";
            Write(Path, Bytes);
            DocumentWorkspaceWidget Window(Temp.filePath("recovery"), Hosted);
            const auto Available = Window.screen()->availableGeometry().size();
            QCOMPARE(Window.size(), Saved.contains("100000") ? Available : hc::defaults::edit::WindowSize.boundedTo(Available));
            QCOMPARE(Read(Path), Bytes);
        }
    }
    void screenLineHome_data()
    {
        QTest::addColumn<int>("WrapMode");
        QTest::addColumn<bool>("ReadOnly");
        QTest::addColumn<QString>("Unit");
        for (const int Wrap : {SC_WRAP_NONE, SC_WRAP_WORD, SC_WRAP_CHAR, SC_WRAP_WHITESPACE})
            for (const bool ReadOnly : {false, true})
                for (const QString& Unit : {QStringLiteral("runtime을  "), QStringLiteral("한글문장끝"), QStringLiteral("abc\tdef ")})
                    QTest::newRow(qPrintable(QString("%1-%2-%3").arg(Wrap).arg(ReadOnly).arg(Unit))) << Wrap << ReadOnly << Unit;
    }
    void screenLineHome()
    {
        QFETCH(int, WrapMode);
        QFETCH(bool, ReadOnly);
        QFETCH(QString, Unit);
        QWidget Host;
        ScintillaQtDirectBackend Backend(&Host);
        auto* Input = Backend.widget();
        Input->resize(320, 700);
        const QString Line = QStringLiteral("    ") + Unit.repeated(12);
        const QByteArray Bytes = Line.toUtf8();
        Backend.setText(Line + QStringLiteral("\r\nnext\r\n"));
        Backend.Send(SCI_SETWRAPMODE, WrapMode);
        Backend.setReadOnly(ReadOnly);
        Host.show();
        Input->show();
        Input->setFocus();
        QCoreApplication::processEvents();

        // Discover real screen rows without issuing the Home command under test.
        QList<qintptr> Starts{0};
        auto LastY = Backend.Send(SCI_POINTYFROMPOSITION, 0, 0);
        for (auto Pos = Backend.Send(SCI_POSITIONAFTER, 0); Pos < Bytes.size(); Pos = Backend.Send(SCI_POSITIONAFTER, Pos))
        {
            const auto Y = Backend.Send(SCI_POINTYFROMPOSITION, 0, Pos);
            if (Y != LastY) Starts.append(Pos);
            LastY = Y;
        }
        QVERIFY(WrapMode == SC_WRAP_NONE || Starts.size() > 1);
        for (qsizetype Row = 0; Row < Starts.size(); ++Row)
        {
            const auto Start = Starts[Row];
            const qintptr End = Row + 1 < Starts.size() ? Starts[Row + 1] : Bytes.size();
            Backend.Send(SCI_GOTOPOS, Start);
            const auto Y = Backend.Send(SCI_POINTYFROMPOSITION, 0, Start);
            QTest::keyClick(Input, Qt::Key_End);
            QCOMPARE(Backend.Send(SCI_GETCURRENTPOS), End);
            QCOMPARE(Backend.Send(SCI_POINTYFROMPOSITION, 0, End), Y);
            QTest::keyClick(Input, Qt::Key_Home);
            QCOMPARE(Backend.Send(SCI_GETCURRENTPOS), Start);
            QCOMPARE(Backend.Send(SCI_GETANCHOR), Start);
            QCOMPARE(Backend.Send(SCI_POINTYFROMPOSITION, 0, Start), Y);
            QTest::keyClick(Input, Qt::Key_Home);
            QCOMPARE(Backend.Send(SCI_GETCURRENTPOS), Start);

            // A freshly positioned caret inside the row must behave the same.
            const auto Inside = Backend.Send(SCI_POSITIONBEFORE, End);
            Backend.Send(SCI_GOTOPOS, Inside);
            QTest::keyClick(Input, Qt::Key_Home);
            QCOMPARE(Backend.Send(SCI_GETCURRENTPOS), Start);

            Backend.Send(SCI_GOTOPOS, Start);
            QTest::keyClick(Input, Qt::Key_End);
            QTest::keyClick(Input, Qt::Key_Home, Qt::ShiftModifier);
            QCOMPARE(Backend.Send(SCI_GETCURRENTPOS), Start);
            QCOMPARE(Backend.Send(SCI_GETANCHOR), End);
            QCOMPARE(Backend.Send(SCI_GETSELECTIONSTART), Start);
            QCOMPARE(Backend.Send(SCI_GETSELECTIONEND), End);
            QTest::keyClick(Input, Qt::Key_Home, Qt::ShiftModifier);
            QCOMPARE(Backend.Send(SCI_GETCURRENTPOS), Start);
            QCOMPARE(Backend.Send(SCI_GETANCHOR), End);

            // Preserve an anchor outside the current display row.
            Backend.Send(SCI_SETSEL, Backend.Send(SCI_GETLENGTH), Inside);
            QTest::keyClick(Input, Qt::Key_Home, Qt::ShiftModifier);
            QCOMPARE(Backend.Send(SCI_GETCURRENTPOS), Start);
            QCOMPARE(Backend.Send(SCI_GETANCHOR), Backend.Send(SCI_GETLENGTH));
        }
        QTest::keyClick(Input, Qt::Key_End, Qt::ControlModifier);
        QCOMPARE(Backend.Send(SCI_GETCURRENTPOS), Backend.Send(SCI_GETLENGTH));
        QTest::keyClick(Input, Qt::Key_Home, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(Backend.Send(SCI_GETCURRENTPOS), qintptr(0));
        QCOMPARE(Backend.Send(SCI_GETANCHOR), Backend.Send(SCI_GETLENGTH));
        QTest::keyClick(Input, Qt::Key_Home, Qt::ControlModifier);
        QCOMPARE(Backend.Send(SCI_GETCURRENTPOS), qintptr(0));
        QCOMPARE(Backend.Send(SCI_GETANCHOR), qintptr(0));
        QCOMPARE(Backend.text(), Line + QStringLiteral("\r\nnext\r\n"));
    }
    void rulerMenuFollowsVisibilityPreference_data()
    {
        QTest::addColumn<bool>("Hosted");
        QTest::addColumn<int>("Stored");
        for (const bool Hosted : {false, true}) {
            const auto Prefix = Hosted ? QByteArray("viewer-") : QByteArray("editor-");
            QTest::newRow((Prefix + "default").constData()) << Hosted << -1;
            QTest::newRow((Prefix + "off").constData()) << Hosted << 0;
            QTest::newRow((Prefix + "on").constData()) << Hosted << 1;
        }
    }
    void rulerMenuFollowsVisibilityPreference()
    {
        QFETCH(bool, Hosted);
        QFETCH(int, Stored);
        QTemporaryDir Temp;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        if (Stored >= 0) { ::AppSettings Settings; Settings.setValue("textView/showRuler", bool(Stored)); }
        const bool Expected = Stored != 0;
        const auto Path = Temp.filePath("ruler.txt");
        Write(Path, "ruler\r\n");
        DocumentWorkspaceWidget Window(Temp.filePath("recovery"), Hosted);
        QVERIFY(!Window.Handle({{"action", "open"}, {"path", Path}}).contains("error"));
        QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(), 15000);
        auto* Text = Window.findChild<QTextView*>(); QVERIFY(Text);
        auto* Pane = Window.findChild<DocumentViewPane*>(); QVERIFY(Pane);
        auto* Ruler = Text->findChild<QWidget*>("columnRuler"); QVERIFY(Ruler);
        QAction* Action = nullptr;
        for (auto* Item : Pane->Contribution().viewActions_)
            if (Item->text() == QStringLiteral("눈금자")) Action = Item;
        QVERIFY(Action); QVERIFY(Action->isCheckable());
        // Chrome is built before the workspace is shown; ancestor visibility must not clear the check.
        QVERIFY(!Window.isVisible());
        QCOMPARE(Text->isRulerVisible(), Expected);
        QCOMPARE(Action->isChecked(), Expected);
        Window.show(); QVERIFY(QTest::qWaitForWindowExposed(&Window));
        QTRY_COMPARE(Ruler->isVisible(), Expected);
        QCOMPARE(Action->isChecked(), Expected);
        for (const bool On : {!Expected, Expected}) {
            Action->trigger();
            QCOMPARE(Ruler->isVisible(), On);
            QCOMPARE(Action->isChecked(), On);
            ::AppSettings Settings; QCOMPARE(Settings.value("textView/showRuler").toBool(), On);
        }
        Window.hide();
        for (const bool On : {!Expected, Expected}) {
            { ::AppSettings Settings; Settings.setValue("textView/showRuler", On); }
            Text->ReloadPreferences();
            QCOMPARE(Text->isRulerVisible(), On);
            QCOMPARE(Action->isChecked(), On);
        }
        Window.show();
        QTRY_COMPARE(Ruler->isVisible(), Expected);
        Text->setRulerVisible(!Expected);
        QCOMPARE(Ruler->isVisible(), !Expected);
        QCOMPARE(Action->isChecked(), !Expected);
        QTRY_VERIFY_WITH_TIMEOUT(Window.RequestClose(), 15000);
    }
    void productDefaultsPreserveStoredValues()
    {
        QTemporaryDir Temp; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Path = UnifiedConfig::FileName(Temp.path());
        {
            ::AppSettings Settings;
            QCOMPARE(Settings.value("textView/fontSize").toInt(), 16);
            QVERIFY(Settings.value("textView/showCodeFolding").toBool());
            QCOMPARE(Settings.value("markdown/viewerMode").toString(), QString("preview"));
            QCOMPARE(Settings.value("markdown/editorMode").toString(), QString("split"));
            QVERIFY(!Settings.contains("textView/wordWrapMode"));
            QVERIFY(!Settings.value("extension/unknown").isValid());
        }
        QVERIFY(!QFileInfo::exists(Path));
        {
            ::AppSettings Settings;
            Settings.setValue("textView/fontSize", 19);
            Settings.setValue("textView/showCodeFolding", false);
            Settings.setValue("markdown/viewerMode", "source");
            Settings.setValue("extension/unknown", 7);
        }
        const auto Before = Read(Path);
        {
            ::AppSettings Settings;
            QCOMPARE(Settings.value("textView/fontSize").toInt(), 19);
            QVERIFY(!Settings.value("textView/showCodeFolding").toBool());
            QCOMPARE(Settings.value("markdown/viewerMode").toString(), QString("source"));
            QCOMPARE(Settings.value("extension/unknown").toInt(), 7);
        }
        QCOMPARE(Read(Path), Before);
        QCOMPARE(DocumentShortcutRegistry::Bindings({{"file.save", ""}})["file.save"].toString(), QString());
        DocumentSettingsDialog Dialog(Path, {});
        QCOMPARE(Dialog.findChild<QSpinBox*>("documentViews/textView/fontSize")->value(), 19);
        QVERIFY(!Dialog.findChild<QCheckBox*>("documentViews/textView/showCodeFolding")->isChecked());
        QCOMPARE(Read(Path), Before);
    }
    void completeLexerCatalogAndDetection()
    {
        const auto& Registry = TextLexerRegistry::instance();
        QVERIFY(Registry.loadedFromJson()); QSet<QString> Keys;
        for (const auto& Name : Registry.displayNames()) Keys.insert(Registry.lexerKeyForDisplayName(Name));
        for (int Index = 0; Index < GetLexerCount(); ++Index) {
            char Name[128]{}; GetLexerName(Index, Name, sizeof(Name));
            QVERIFY2(Keys.contains(QString::fromLatin1(Name)) || QByteArray(Name) == "null", Name);
        }
        QWidget Host; ScintillaQtDirectBackend Backend(&Host);
        for (const auto& Name : Registry.displayNames()) QVERIFY2(Backend.applyLanguage(Name), qPrintable(Name));
        const QList<QPair<QString, QString>> Samples{
            {"build.CMD", "batch"}, {"build.bat", "batch"}, {"test.pyw", "python"}, {"test.rs", "rust"},
            {"app.go", "cpp"}, {"site.php", "phpscript"}, {"Gemfile", "ruby"}, {"settings.ini", "props"},
            {"settings.toml", "toml"}, {"test.md", "markdown"}, {"test.ps1", "powershell"}, {"test.nim", "nim"},
            {"CMakeLists.txt", "cmake"}, {"Makefile", "makefile"}, {".bashrc", "bash"}, {"test.vcxproj", "xml"},
            {"test.zig", "zig"}, {"test.unknown-extension", "none"}
        };
        for (const auto& [Path, Lexer] : Samples)
            QCOMPARE(Registry.lexerKeyForDisplayName(Registry.languageForFileName(Path)), Lexer);
        qInfo() << "Lexilla catalog:" << GetLexerCount() << "lexers," << Registry.displayNames().size() << "language entries";
    }
    void additionalLexerStyles_data()
    {
        QTest::addColumn<QString>("Language"); QTest::addColumn<QByteArray>("Source"); QTest::addColumn<QByteArray>("Keyword"); QTest::addColumn<int>("Style");
        QTest::newRow("yaml") << QString("YAML") << QByteArray("ready: true\n") << QByteArray("true") << SCE_YAML_KEYWORD;
        QTest::newRow("powershell") << QString("Powershell") << QByteArray("function Example { return 42 }\n") << QByteArray("function") << SCE_POWERSHELL_KEYWORD;
        QTest::newRow("rust") << QString("Rust") << QByteArray("fn main() { let x = 42; }\n") << QByteArray("fn") << SCE_RUST_WORD;
        QTest::newRow("php") << QString("PHP") << QByteArray("echo \"sample\";\n") << QByteArray("echo") << SCE_HPHP_WORD;
        QTest::newRow("lua") << QString("Lua") << QByteArray("local answer = 42\n") << QByteArray("local") << SCE_LUA_WORD;
    }
    void additionalLexerStyles()
    {
        QFETCH(QString, Language); QFETCH(QByteArray, Source); QFETCH(QByteArray, Keyword); QFETCH(int, Style);
        QWidget Host; ScintillaQtDirectBackend Backend(&Host); Backend.setText(QString::fromUtf8(Source));
        QVERIFY(Backend.applyLanguage(Language)); Backend.Send(SCI_COLOURISE, 0, -1);
        QCOMPARE(Backend.Send(SCI_GETSTYLEAT, Source.indexOf(Keyword)), qintptr(Style));
        QVERIFY(Backend.Send(SCI_STYLEGETFORE, Style) != Backend.Send(SCI_STYLEGETFORE, STYLE_DEFAULT));
    }
    void batchHighlightingAndLanguageSwitch()
    {
        QWidget Host; ScintillaQtDirectBackend Backend(&Host);
        const QByteArray Source("@echo off\r\nrem Build script\r\nSET Tools=%~dp0Tools\r\nif exist \"%Tools%\" echo Ready\r\n");
        Backend.setText(QString::fromUtf8(Source)); QVERIFY(Backend.applyLanguage("Batch")); Backend.Send(SCI_COLOURISE, 0, -1);
        QCOMPARE(Backend.Send(SCI_GETLEXER), qintptr(SCLEX_BATCH));
        QCOMPARE(Backend.Send(SCI_GETSTYLEAT, Source.indexOf("SET")), qintptr(SCE_BAT_WORD));
        QCOMPARE(Backend.Send(SCI_GETSTYLEAT, Source.indexOf("rem")), qintptr(SCE_BAT_COMMENT));
        QCOMPARE(Backend.Send(SCI_GETSTYLEAT, Source.indexOf("%~dp0")), qintptr(SCE_BAT_IDENTIFIER));
        const auto Fore = Backend.Send(SCI_STYLEGETFORE, STYLE_DEFAULT);
        QVERIFY(Backend.Send(SCI_STYLEGETFORE, SCE_BAT_WORD) != Fore);
        QVERIFY(Backend.Send(SCI_STYLEGETFORE, SCE_BAT_COMMENT) != Fore);
        QVERIFY(Backend.Send(SCI_STYLEGETFORE, SCE_BAT_IDENTIFIER) != Fore);
        QVERIFY(Backend.applyLanguage("C++")); QVERIFY(Backend.applyLanguage("Batch"));
        QVERIFY(Backend.Send(SCI_STYLEGETFORE, SCE_BAT_COMMENT) != Fore);
        QVERIFY(Backend.applyLanguage("None"));
        QCOMPARE(Backend.Send(SCI_STYLEGETFORE, SCE_BAT_WORD), Backend.Send(SCI_STYLEGETFORE, STYLE_DEFAULT));
        QCOMPARE(Backend.Send(SCI_GETSTYLEAT, Source.indexOf("SET")), qintptr(0));
        QTextView Text; auto* Toolbar = Text.createToolBar();
        Text.LoadContent(QString::fromUtf8(Source), "compile.CMD", "UTF-8");
        QCOMPARE(Text.currentLanguage(), QString("Batch"));
        // The language is a status bar picker and a 텍스트(X) submenu, not a toolbar combo (editor chrome plan).
        QVERIFY(!Toolbar->findChild<QComboBox*>("textLanguage"));
        Text.setLanguage("Python"); QCOMPARE(Text.currentLanguage(), QString("Python"));
    }
    void textColorsFollowWorkspace()
    {
        QTemporaryDir Temp;
        auto& Theme = fm::style::ThemeManager::instance();
        const auto OldScheme = Theme.scheme();
        const auto Restore = qScopeGuard([&] { Theme.setScheme(OldScheme); });
        Theme.setScheme(fm::style::ThemeManager::Scheme::Light);
        const auto Path = UnifiedConfig::FileName(Temp.path());
        DocumentSettingsDialog Dialog(Path, {});
        auto* Mode = Dialog.findChild<QComboBox*>("textColorTheme");
        QVERIFY(Mode); QCOMPARE(Mode->currentData().toString(), QString("product"));
        Dialog.findChild<QLineEdit*>("textColor/text.background")->setText("#123456");
        Theme.setScheme(fm::style::ThemeManager::Scheme::Dark);
        auto* Background = Dialog.findChild<QLineEdit*>("textColor/text.background");
        QVERIFY(Background); QVERIFY(Background->text().isEmpty());
        Background->setText("#654321");
        QVERIFY(Dialog.Apply());
        const auto Config = QJsonDocument::fromJson(Read(Path)).object();
        QCOMPARE(UnifiedConfig::Value(Config, {"documentViews", "textView", "colors", "light", "text.background"}).toString(), QString("#123456"));
        QCOMPARE(UnifiedConfig::Value(Config, {"documentViews", "textView", "colors", "dark", "text.background"}).toString(), QString("#654321"));
        QVERIFY(UnifiedConfig::Value(Config, {"documentViews", "textView", "colors", "product"}).isUndefined());
        Theme.setScheme(fm::style::ThemeManager::Scheme::Light);
        QCOMPARE(Dialog.findChild<QLineEdit*>("textColor/text.background")->text(), QString("#123456"));
    }
    void textColorTabsAndPersistence()
    {
        QTemporaryDir Temp; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); ThemeManager::instance().ReloadColorOverrides(); });
        const auto Path = UnifiedConfig::FileName(Temp.path());
        Write(Path, QJsonDocument(QJsonObject{{"schemaVersion", 2}}).toJson()); const auto Before = Read(Path);
        DocumentSettingsDialog Dialog(Path, {});
        auto* Tabs = Dialog.findChild<QTabWidget*>("textViewerTabs"); QVERIFY(Tabs); QCOMPARE(Tabs->count(), 6);
        QCOMPARE(Tabs->tabText(0), QString::fromUtf8("공통")); QCOMPARE(Tabs->tabText(1), QString::fromUtf8("색상"));
        Dialog.findChild<QListWidget*>("settingsCategories")->setCurrentRow(2); Tabs->setCurrentIndex(1);
        auto* Mode = Dialog.findChild<QComboBox*>("textColorTheme"); auto* Language = Dialog.findChild<QComboBox*>("textColorLanguage");
        Mode->setCurrentIndex(Mode->findData("dark")); Language->setCurrentIndex(Language->findData("Batch"));
        auto* Keyword = Dialog.findChild<QLineEdit*>("textColor/text.lexer.batch.keyword"); QVERIFY(Keyword); Keyword->setText("#123456");
        Language->setCurrentIndex(0);
        auto* Background = Dialog.findChild<QLineEdit*>("textColor/text.background"); QVERIFY(Background); Background->setText("#101820");
        QCOMPARE(Read(Path), Before); QVERIFY(Dialog.Apply());
        const auto Config = QJsonDocument::fromJson(Read(Path)).object();
        QCOMPARE(UnifiedConfig::Value(Config, {"documentViews", "textView", "colors", "dark", "text.lexer.batch.keyword"}).toString(), QString("#123456"));
        QVERIFY(UnifiedConfig::Value(Config, {"documentViews", "textView", "colors", "light", "text.lexer.batch.keyword"}).isUndefined());
        ThemeManager::instance().ReloadColorOverrides(); const auto OldTheme = ThemeManager::instance().currentTheme();
        const auto ThemeRestore = qScopeGuard([&] { ThemeManager::instance().setTheme(OldTheme); });
        ThemeManager::instance().setTheme(ThemeManager::Dark);
        QCOMPARE(ThemeManager::instance().color("text.background"), QColor("#101820"));
        QWidget Host; ScintillaQtDirectBackend Backend(&Host); QVERIFY(Backend.applyLanguage("Batch"));
        QCOMPARE(Backend.Send(SCI_STYLEGETFORE, SCE_BAT_WORD), qintptr(0x563412));
        const auto Capture = qEnvironmentVariable("HC_TEXT_COLORS_CAPTURE");
        if (!Capture.isEmpty()) {
            Dialog.show(); QVERIFY(QTest::qWaitForWindowExposed(&Dialog)); QDir().mkpath(Capture);
            QVERIFY(Dialog.grab().save(Capture + "/text-colors-common.png"));
            Language->setCurrentIndex(Language->findData("Batch")); QCoreApplication::processEvents();
            QVERIFY(Dialog.grab().save(Capture + "/text-colors-batch.png"));
        }
        Mode->setCurrentIndex(Mode->findData("dark")); Language->setCurrentIndex(Language->findData("Batch"));
        Dialog.findChild<QLineEdit*>("textColor/text.lexer.batch.keyword")->clear(); QVERIFY(Dialog.Apply());
        ThemeManager::instance().ReloadColorOverrides(); QVERIFY(!ThemeManager::instance().hasColorOverride("text.lexer.batch.keyword"));
        Language->setCurrentIndex(0); Dialog.findChild<QLineEdit*>("textColor/text.background")->setText("#zzzzzz"); QVERIFY(!Dialog.Apply());
    }
    void textSelectionRemainsReadable_data()
    {
        QTest::addColumn<bool>("Hosted"); QTest::addColumn<QString>("Extension");
        for (bool Hosted : {true, false}) for (const auto& Extension : {QString("txt"), QString("cmd"), QString("cpp")})
            QTest::newRow(qPrintable(QString("%1-%2").arg(Hosted ? "viewer" : "editor", Extension))) << Hosted << Extension;
    }
    void textSelectionRemainsReadable()
    {
        QFETCH(bool, Hosted); QFETCH(QString, Extension);
        QTemporaryDir Temp; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        auto& Theme = fm::style::ThemeManager::instance(); const auto OldScheme = Theme.scheme();
        const auto OldMask = mrst::scintilla::textMaskState().enabled;
        const auto OldGamma = mrst::scintilla::textMaskState().gamma;
        const auto OldStrength = mrst::scintilla::textMaskState().strength;
        const auto Restore = qScopeGuard([&] {
            Theme.setScheme(OldScheme); qApp->setProperty("documentViewsConfigDir", Previous);
            mrst::scintilla::setTextMask(OldMask, OldGamma, OldStrength);
        });
        const QByteArray Content = QString::fromUtf8("ECHO Approve Subnet Route at Admin Console!!! 한글\n\n// Selected comment MMMM 한글\n").toUtf8();
        const auto Path = Temp.filePath("selection." + Extension); Write(Path, Content);
        DocumentWorkspaceWidget Window(Temp.filePath("recovery"), Hosted);
        QVERIFY(!Window.Handle({{"action", "open"}, {"path", Path}}).contains("error")); QTRY_VERIFY(Window.IsIdle());
        auto* Text = Window.findChild<QTextView*>(); QVERIFY(Text);
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text->Backend());
        auto* Surface = Backend->scrollArea()->viewport();
        Window.resize(1000, 550); Window.show(); QVERIFY(QTest::qWaitForWindowExposed(&Window));
        qInfo() << "Selection rendering DPR:" << Surface->devicePixelRatioF();
        Backend->Send(SCI_SETCARETSTYLE, CARETSTYLE_INVISIBLE); Backend->Send(SCI_SETCARETPERIOD, 0);
        const int ThirdLine = int(Content.indexOf("//"));
        for (const auto& Mode : {QString("dark"), QString("light"), QString("dark")}) {
            QVERIFY(Window.ApplyChromeSettings({{"schemaVersion", 1}, {"themeMode", Mode}}));
            Backend->Send(SCI_SETSEL, 0, Content.indexOf('\n'));
            Backend->Send(SCI_ADDSELECTION, Content.size() - 1, ThirdLine);
            auto MatchColor = Theme.colors()[fm::style::Token::Warn]; MatchColor.setAlpha(110);
            Backend->setIndicatorStyle(21, INDIC_ROUNDBOX, MatchColor);
            Backend->applyIndicator(21, 0, Content.indexOf('\n'));
            for (bool Mask : {false, true}) for (bool Focus : {true, false}) {
                mrst::scintilla::setTextMask(Mask, 1.2, 1.1); Backend->Send(SCI_SETFOCUS, Focus);
                Surface->update(); QCoreApplication::processEvents();
                const auto Image = Surface->grab().toImage(); const auto Dpr = Image.devicePixelRatio();
                const auto Background = ThemeManager::instance().color("text.selection");
                for (int Start : {0, ThirdLine}) {
                    const int X = Backend->Send(SCI_POINTXFROMPOSITION, 0, Start);
                    const int Y = Backend->Send(SCI_POINTYFROMPOSITION, 0, Start);
                    const int End = Backend->Send(SCI_POINTXFROMPOSITION, 0, Content.indexOf('\n', Start));
                    const int Height = Backend->Send(SCI_TEXTHEIGHT, Backend->Send(SCI_LINEFROMPOSITION, Start));
                    const auto Rect = QRect(qCeil((X + 2) * Dpr), qCeil((Y + 2) * Dpr),
                        qFloor((End - X - 4) * Dpr), qFloor((Height - 4) * Dpr)).intersected(Image.rect());
                    int Ink = 0;
                    for (int Row = Rect.top(); Row <= Rect.bottom(); ++Row)
                        for (int Col = Rect.left(); Col <= Rect.right(); ++Col)
                            if (fm::style::contrastRatio(Image.pixelColor(Col, Row), Background) >= 4.5) ++Ink;
                    const auto Capture = qEnvironmentVariable("HC_DOCUMENT_UI_CAPTURE");
                    if (!Capture.isEmpty()) {
                        QDir().mkpath(Capture);
                        QVERIFY(Window.grab().save(Capture + QString("/selection-%1-%2-%3-mask%4-focus%5.png")
                            .arg(Hosted ? "viewer" : "editor", Extension, Mode).arg(Mask).arg(Focus)));
                    }
                    QVERIFY2(Ink > 100, qPrintable(QString("%1 line=%2 mask=%3 focus=%4 readable pixels=%5")
                        .arg(Mode).arg(Start).arg(Mask).arg(Focus).arg(Ink)));
                }
                QCOMPARE(Backend->Send(SCI_GETSELECTIONLAYER), qintptr(SC_LAYER_UNDER_TEXT));
                QVERIFY(Backend->Send(SCI_INDICGETUNDER, 21));
                QCOMPARE(Backend->Send(SCI_GETSELECTIONS), qintptr(2));
                QCOMPARE(Text->Content().toUtf8(), Content); QVERIFY(!Text->isModified());
            }
            Text->ReloadPreferences();
        }
    }
    void textThemeColorContrast()
    {
        fm::style::ThemeManager::instance().setDesign(hc::theme::ProductDesign);
        for (const auto Mode : {ThemeManager::Light, ThemeManager::Dark}) {
            const auto Colors = ThemeManager::defaultColors(Mode);
            for (const auto& Pair : {qMakePair("text.foreground", "text.background"),
                    qMakePair("text.selectionForeground", "text.selection"),
                    qMakePair("text.marginForeground", "text.marginBackground"), qMakePair("text.caret", "text.background")}) {
                const auto Ratio = fm::style::contrastRatio(Colors[Pair.first], Colors[Pair.second]);
                QVERIFY2(Ratio >= 4.5, qPrintable(QString("%1 %2/%3=%4").arg(Mode).arg(Pair.first, Pair.second).arg(Ratio)));
            }
            // The current line has no fill. Its number sits on the margin background under the cell tint.
            const auto Over = [](const QColor& Top, const QColor& Bottom) {
                const qreal A = Top.alphaF();
                return QColor::fromRgbF(Top.redF() * A + Bottom.redF() * (1 - A), Top.greenF() * A + Bottom.greenF() * (1 - A),
                    Top.blueF() * A + Bottom.blueF() * (1 - A));
            };
            QVERIFY(!Colors.contains("text.currentLine"));
            for (const auto& Pair : {qMakePair("text.currentLineNumber", "text.currentLineGutter"),
                    qMakePair("text.currentLineNumberInactive", "text.currentLineGutterInactive")}) {
                const auto Ratio = fm::style::contrastRatio(Colors[Pair.first], Over(Colors[Pair.second], Colors["text.marginBackground"]));
                QVERIFY2(Ratio >= 4.5, qPrintable(QString("%1 %2/%3=%4").arg(Mode).arg(Pair.first, Pair.second).arg(Ratio)));
            }
            for (auto It = Colors.cbegin(); It != Colors.cend(); ++It) {
                if (!It.key().startsWith("text.lexer.")) continue;
                const auto Ratio = fm::style::contrastRatio(It.value(), Colors["text.background"]);
                QVERIFY2(Ratio >= 4.5, qPrintable(QString("%1 %2/text.background=%3").arg(Mode).arg(It.key()).arg(Ratio)));
            }
        }
    }
    void loadingImagePreviewPreservesDocumentAndClearsOnLoad() {
        DocumentViewPane Pane;TextInput Text;Text.path_="preview.txt";Text.text_="keep me";Text.bytes_="keep me";
        QVERIFY(Pane.Load(Text,false));Pane.SetReadOnly(true);const auto Before=Pane.Content();
        Pane.resize(400,300);Pane.show();QImage Image(100,120,QImage::Format_RGB32);Image.fill(Qt::red);
        Pane.ShowLoadingPreview(Image);auto* Preview=Pane.findChild<QWidget*>("documentLoadingPreview");
        QVERIFY(Preview);QVERIFY(!Preview->isHidden());QVERIFY(Pane.IsReadOnly());QCOMPARE(Pane.Content(),Before);
        Pane.resize(500,350);QCOMPARE(Preview->size(),Pane.size());
        Pane.Cancel();QVERIFY(Preview->isHidden());Pane.ShowLoadingPreview(Image);
        QVERIFY(Pane.Load(Text,false));QVERIFY(Preview->isHidden());QCOMPARE(Pane.Content(),Before);
    }

    void editorInstanceForwardsAndIsolatesSettings() {
        const auto Scope=QUuid::createUuid().toByteArray();EditorInstance Primary;QStringList Received;
        QCOMPARE(Primary.Start(Scope,{}),EditorInstance::Primary);
        Primary.SetOpenHandler([&](QStringList Files){Received=Files;});
        const auto Path=QDir::temp().absoluteFilePath("editor-instance.txt");
        auto Client=std::async(std::launch::async,[=]{EditorInstance Secondary;return Secondary.Start(Scope,{Path});});
        QTRY_VERIFY_WITH_TIMEOUT(Client.wait_for(std::chrono::milliseconds(0))==std::future_status::ready,15000);
        QCOMPARE(Client.get(),EditorInstance::Forwarded);QTRY_COMPARE(Received,QStringList{Path});
        EditorInstance Other;QCOMPARE(Other.Start(Scope+"other-settings",{}),EditorInstance::Primary);
    }

    void deferredCppStylingPreservesMultilineState() {
        const QByteArray Unit("/* comment\nstill comment */\nint value = 3;\n");
        const auto Bytes=Unit.repeated(2048);QTextView View;View.resize(700,400);
        View.LoadContent(QString::fromUtf8(Bytes),"large.cpp","UTF-8",Bytes,"LF");View.show();
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(View.Backend());QVERIFY(Backend);
        QTRY_COMPARE(Backend->Send(SCI_GETSTYLEAT,Bytes.indexOf("still")),qintptr(1));
        Backend->setCursorPosition(6143,0);Backend->scrollRangeToView(Bytes.size()-2,Bytes.size()-2);
        QTRY_COMPARE_WITH_TIMEOUT(Backend->Send(SCI_GETSTYLEAT,Bytes.lastIndexOf("int")),qintptr(5),10000);
        auto Settings=ScintillaEditorSettings::standard();Settings.tabWidth=7;Backend->applySettings(Settings);
        QCOMPARE(Backend->Send(SCI_GETSTYLEAT,Bytes.lastIndexOf("int")),qintptr(5));
        QCOMPARE(View.Content().toUtf8(),Bytes);QVERIFY(!View.isModified());
    }

    void epubGlobalSettingsApplyAndCancel() {
        QTemporaryDir Temp;const auto Path=Temp.filePath("HyperEditor.json");
        using hc::epub::poc::ReadingSettings;using hc::epub::poc::ReadingStore;
        {DocumentSettingsDialog Dialog(Path,{});auto* Panel=Dialog.findChild<ReadingSettings*>("epubGlobalSettings");QVERIFY(Panel);QTRY_VERIFY(!Panel->IsBusy());
            QVERIFY(Panel->Execute("preview",{{"line",2.4},{"layout","paginated"}},true));QVERIFY(Dialog.Apply());
            QVERIFY(Panel->Execute("preview",{{"line",2.8}},true));Dialog.reject();}
        const auto Stored=ReadingStore::Load(Temp.filePath("epub-reading.json"),QString(64,'a'));QVERIFY(Stored.error.isEmpty());QCOMPARE(Stored.global["line"].toDouble(),2.4);QVERIFY(Stored.book.isEmpty());
    }
    void epubSourceStartsWithTextFont() {
        QTemporaryDir Temp;qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([]{qApp->setProperty("documentViewsConfigDir",QVariant());});
        {::AppSettings Settings;Settings.setValue("textView/fontFamily","Consolas");Settings.setValue("textView/fontSize",19);}
        // The editor opens before any settings Apply, so only its own construction can deliver the font.
        EpubSourceEditor Editor({},Temp.filePath("book.epub"));Editor.SetRecoveryEnabled(false);
        const auto Font=Editor.SourceView()->editorFont();QCOMPARE(Font.family(),QString("Consolas"));QCOMPARE(Font.pointSize(),19);
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(Editor.SourceView()->Backend());QCOMPARE(Backend->Send(SCI_STYLEGETSIZE,STYLE_DEFAULT),qintptr(19));
    }
    void fractionalViewportRoundTrip_data() {
        QTest::addColumn<int>("Wrap");QTest::addColumn<int>("Extra");QTest::addColumn<bool>("Fold");
        for(int Wrap:{0,1})for(int Extra:{0,8})QTest::newRow(qPrintable(QString("wrap%1-extra%2").arg(Wrap).arg(Extra)))<<Wrap<<Extra<<false;
        QTest::newRow("folded")<<0<<0<<true;
    }
    void fractionalViewportRoundTrip() {
        QFETCH(int,Wrap);QFETCH(int,Extra);QFETCH(bool,Fold);
        QTemporaryDir Temp;qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([]{qApp->setProperty("documentViewsConfigDir",QVariant());});
        // 30 groups of ten lines; every third paragraph wraps into several rows when wrapping is on.
        QString Text="<doc>\n";for(int G=0;G<30;++G){Text+=QString("<g n=\"%1\">\n").arg(G);for(int P=0;P<8;++P)Text+="<p>"+QString(P%3==0?400:40,QChar('a'+P))+"</p>\n";Text+="</g>\n";}Text+="</doc>\n";
        QTextView View;View.LoadContent(Text,Temp.filePath("rows.xml"),"UTF-8");View.resize(600,400);View.show();QVERIFY(QTest::qWaitForWindowExposed(&View));
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(View.Backend());
        // Earlier tests can leave a tiny application font; a fixed editor font keeps every target reachable.
        QFont Font("Consolas");Font.setPointSize(12);Backend->setEditorFont(Font);
        View.SetWordWrapMode(Wrap);Backend->Send(SCI_SETEXTRAASCENT,Extra);Backend->Send(SCI_SETEXTRADESCENT,Extra);
        // XML tags fold only with fold.html; the product leaves it off, the fold geometry is what matters here.
        if(Fold){Backend->Send(SCI_SETPROPERTY,reinterpret_cast<quintptr>("fold.html"),reinterpret_cast<qintptr>("1"));Backend->Send(SCI_COLOURISE,0,-1);Backend->Send(SCI_FOLDLINE,121,SC_FOLDACTION_CONTRACT);QVERIFY(!Backend->Send(SCI_GETLINEVISIBLE,125));}
        // Styling and layout continue at idle after loading; measure the settled view.
        QTest::qWait(300);
        for(const double Line:Fold?QList<double>{126.3}:QList<double>{37.0,120.25,180.6})for(const double Ratio:{0.25,0.5}) {
            Backend->scrollFractionalLineToViewportRatio(Line,Ratio);QCoreApplication::processEvents();
            // SCI_LINESCROLL moves whole display rows, so a line's fraction lands within half a row.
            const int Target=Fold?122:int(Line);const auto Rows=qMax<qintptr>(1,Backend->Send(SCI_WRAPCOUNT,Target-1));
            const double Expected=Fold?122.0:Line,Read=Backend->fractionalLineAtViewportRatio(Ratio);
            QVERIFY2(qAbs(Read-Expected)<=0.5/Rows+0.02,qPrintable(QString("line %1 ratio %2 rows %3 read %4 viewport %5 row %6 first %7 onscreen %8 lines %9")
                .arg(Line).arg(Ratio).arg(Rows).arg(Read).arg(Backend->scrollArea()->viewport()->height()).arg(Backend->textHeight(Target-1)).arg(Backend->Send(SCI_GETFIRSTVISIBLELINE)).arg(Backend->Send(SCI_LINESONSCREEN)).arg(Backend->lineCount())));
        }
    }
    void lineShiftMapping() {
        // Three lines inserted after 0-based line 9 (editor lines 11-13 are new), then two removed after line 19.
        const QList<LineShift> Shifts{{9,3},{19,-2}};
        QCOMPARE(ToRevisionLine(5.5,Shifts),5.5);QCOMPARE(ToRevisionLine(12.0,Shifts),10.0);
        QCOMPARE(ToRevisionLine(15.25,Shifts),12.25);QCOMPARE(ToRevisionLine(25.5,Shifts),24.5);
        for(const double Line:{5.5,15.25,25.5,40.0})QCOMPARE(FromRevisionLine(ToRevisionLine(Line,Shifts),Shifts),Line);
        // A removed line lands on the line that absorbed it.
        QCOMPARE(FromRevisionLine(22.0,{{19,-2}}),20.0);QCOMPARE(ToRevisionLine(7.0,{}),7.0);
    }
    void viewportAndLineShiftSignals() {
        QTemporaryDir Temp;qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([]{qApp->setProperty("documentViewsConfigDir",QVariant());});
        QString Text;for(int I=1;I<=200;++I)Text+=QString("line %1\n").arg(I);
        QTextView View;View.LoadContent(Text,Temp.filePath("lines.txt"),"UTF-8");View.resize(600,400);View.show();QVERIFY(QTest::qWaitForWindowExposed(&View));
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(View.Backend());
        QSignalSpy Scrolled(Backend,&ITextEditorBackend::viewportScrolled),Shifted(Backend,&ITextEditorBackend::linesShifted);
        Backend->Send(SCI_LINESCROLL,0,20);QTRY_VERIFY(Scrolled.count()>0);
        Scrolled.clear();View.resize(600,300);QTRY_VERIFY(Scrolled.count()>0);
        Scrolled.clear();View.SetWordWrapMode(View.WordWrapMode()?0:1);QTRY_VERIFY(Scrolled.count()>0);
        Scrolled.clear();Backend->FoldAll(true);QVERIFY(Scrolled.count()>0);
        Backend->Send(SCI_INSERTTEXT,Backend->Send(SCI_POSITIONFROMLINE,9),reinterpret_cast<qintptr>("a\nb\n"));
        QCOMPARE(Shifted.count(),1);QCOMPARE(Shifted.last().at(0).toInt(),9);QCOMPARE(Shifted.last().at(1).toInt(),2);
        Backend->Send(SCI_UNDO);QCOMPARE(Shifted.count(),2);QCOMPARE(Shifted.last().at(0).toInt(),9);QCOMPARE(Shifted.last().at(1).toInt(),-2);
    }
    void scrollingKeepsCursorAndSelectionSignalsQuiet() {
        QTemporaryDir Temp;qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([]{qApp->setProperty("documentViewsConfigDir",QVariant());});
        QString Text;for(int I=1;I<=200;++I)Text+=QString("line %1\n").arg(I);
        QTextView View;View.LoadContent(Text,Temp.filePath("scroll.txt"),"UTF-8");View.resize(600,400);View.show();QVERIFY(QTest::qWaitForWindowExposed(&View));
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(View.Backend());auto* Input=Backend->widget();
        Backend->Send(SCI_GOTOLINE,80);Backend->Send(SCI_SETFIRSTVISIBLELINE,70);Input->setFocus();QTest::qWait(300);
        const auto Position=Backend->Send(SCI_GETCURRENTPOS),Anchor=Backend->Send(SCI_GETANCHOR);
        QSignalSpy Cursor(Backend,&ITextEditorBackend::cursorPositionChanged),Selection(Backend,&ITextEditorBackend::selectionChanged),Scrolled(Backend,&ITextEditorBackend::viewportScrolled);
        for(const auto Key:{Qt::Key_Down,Qt::Key_Down,Qt::Key_Up}) {
            const int Before=Backend->firstVisibleLine();QTest::keyClick(Input,Key,Qt::ControlModifier);
            QTRY_VERIFY(Backend->firstVisibleLine()!=Before);QTest::qWait(80);
            QCOMPARE(Backend->Send(SCI_GETCURRENTPOS),Position);QCOMPARE(Backend->Send(SCI_GETANCHOR),Anchor);
            QCOMPARE(Cursor.count(),0);QCOMPARE(Selection.count(),0);
        }
        QVERIFY(Scrolled.count()>0);
        // Actual caret/selection changes still notify position-sync and selection consumers.
        QTest::keyClick(Input,Qt::Key_Right,Qt::ShiftModifier);QTRY_VERIFY(Cursor.count()>0);QTRY_VERIFY(Selection.count()>0);
    }
    void searchHighlightSettings()
    {
        QTemporaryDir Temp;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Path = UnifiedConfig::FileName(Temp.path());
        Write(Path, R"({"schemaVersion":2})");
        DocumentSettingsDialog Dialog(Path, {});
        Dialog.ShowPage("text");
        auto* Tabs = Dialog.findChild<QTabWidget*>("textViewerTabs");
        QVERIFY(Tabs);
        QCOMPARE(Tabs->tabText(4),QStringLiteral("검색 강조"));
        Tabs->setCurrentIndex(4);
        Dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Dialog));
        auto* Active = Dialog.findChild<QComboBox*>("searchHighlight/active");
        auto* Other = Dialog.findChild<QComboBox*>("searchHighlight/other");
        auto* Width = Dialog.findChild<QSlider*>("searchHighlight/width");
        auto* Marks = Dialog.findChild<QCheckBox*>("searchHighlight/minimap");
        auto* Number = Dialog.findChild<QCheckBox*>("searchHighlight/number");
        QVERIFY(Active && Other && Width && Marks && Number);
        QVERIFY(Dialog.findChild<QWidget*>("searchHighlight/preview"));
        const auto Capture = qEnvironmentVariable("HC_DOCUMENT_UI_CAPTURE");
        if (!Capture.isEmpty()) QVERIFY(Dialog.grab().save(Capture + "/find-settings.png"));
        QCOMPARE(Active->currentIndex(),0);
        QCOMPARE(Other->currentIndex(),2);
        QCOMPARE(Width->value(),2);
        QVERIFY(Marks->isChecked() && Number->isChecked());
        Active->setCurrentIndex(3);
        Other->setCurrentIndex(4);
        Width->setValue(3);
        Number->setChecked(false);
        Marks->setChecked(false);
        QVERIFY(!Dialog.findChild<QCheckBox*>("documentViews/textView/minimap/layers/search")->isChecked());
        QVERIFY(Dialog.Apply());
        const auto Text = QJsonDocument::fromJson(Read(Path)).object()["documentViews"].toObject()["textView"].toObject();
        const auto Style = Text["searchHighlight"].toObject();
        QCOMPARE(Style["active"].toInt(),3);
        QCOMPARE(Style["other"].toInt(),4);
        QCOMPARE(Style["width"].toInt(),3);
        QVERIFY(!Style["number"].toBool(true));
        DocumentSettingsDialog Again(Path,{});
        QCOMPARE(Again.findChild<QSlider*>("searchHighlight/width")->value(),3);
        QVERIFY(!Again.findChild<QCheckBox*>("searchHighlight/minimap")->isChecked());
        QTextView View;
        View.LoadContent("word word","word.txt","UTF-8");
        View.show();
        View.showFindBar();
        auto* Search = View.findChild<FindReplaceWidget*>();
        Search->SetSearchText("word");
        Search->findNext();
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(View.Backend());
        QCOMPARE(Backend->Send(SCI_INDICGETSTYLE,21), INDIC_PLAIN);
        QCOMPARE(Backend->Send(SCI_INDICGETSTROKEWIDTH,21),300);
        QCOMPARE(Backend->Send(SCI_INDICGETSTYLE,15),INDIC_HIDDEN);
    }

    void currentLineSettingsAndMigration()
    {
        QTemporaryDir Temp;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Path = UnifiedConfig::FileName(Temp.path());
        Write(Path, R"({"schemaVersion":2,"documentViews":{"textView":{"highlightCurrentLine":false}}})");
        const auto Saved = [&] {
            return QJsonDocument::fromJson(Read(Path)).object()["documentViews"].toObject()["textView"].toObject();
        };
        DocumentSettingsDialog Dialog(Path, {});
        Dialog.findChild<QListWidget*>("settingsCategories")->setCurrentRow(2);
        auto* Tabs = Dialog.findChild<QTabWidget*>("textViewerTabs");
        QCOMPARE(Tabs->tabText(3), QStringLiteral("현재 줄 강조"));
        Tabs->setCurrentIndex(3);
        Dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Dialog));
        QVERIFY(!Dialog.findChild<QCheckBox*>("documentViews/textView/highlightCurrentLine"));
        auto* Enabled = Dialog.findChild<QCheckBox*>("documentViews/textView/currentLineStyle/enabled");
        auto* Preset = Dialog.findChild<QComboBox*>("currentLine/preset");
        QVERIFY(Enabled && Preset && !Enabled->isChecked() && !Preset->isEnabled());
        QCOMPARE(Preset->currentIndex(), CurrentLineStyle::Custom);
        QCOMPARE(Dialog.findChild<QComboBox*>("currentLine/theme")->currentIndex(), 1);
        QVERIFY(!Dialog.findChild<QCheckBox*>("currentLine/focused")->isChecked());
        QVERIFY(Dialog.findChild<QWidget*>("currentLine/preview"));
        // 처음 열 때 예제가 가로로 밀려 있지 않다(배치 전 폭에서 커서를 보이게 하던 스크롤).
        auto* PreviewArea = qobject_cast<QAbstractScrollArea*>(Dialog.findChild<QWidget*>("currentLine/preview")); QVERIFY(PreviewArea);
        QTRY_COMPARE(PreviewArea->horizontalScrollBar()->value(), 0);
        QTest::qWait(100); QCOMPARE(PreviewArea->horizontalScrollBar()->value(), 0);
        QVERIFY(Dialog.Apply());
        QVERIFY(!Saved().contains("highlightCurrentLine"));
        QCOMPARE(Saved()["currentLineStyle"].toObject()["enabled"].toBool(true), false);
        Enabled->setChecked(true);
        QCOMPARE(Preset->count(), CurrentLineStyle::Custom + 1);
        for (int I = 0; I < CurrentLineStyle::Custom; ++I) {
            Preset->setCurrentIndex(I);
            QCOMPARE(CurrentLineStyle::FromText({{"currentLineStyle", CurrentLineStyle::Preset(I).Save()}}).preset_, I);
        }
        Preset->setCurrentIndex(5);
        auto* Strength = Dialog.findChild<QSlider*>("currentLine/strength");
        QVERIFY(Strength && Strength->isEnabled());
        Strength->setValue(77);
        QCOMPARE(Preset->currentIndex(), CurrentLineStyle::Custom);
        QVERIFY(Dialog.Apply());
        const auto Style = CurrentLineStyle::FromText(Saved());
        QVERIFY(Style.enabled_);
        QCOMPARE(Style.edgeDark_, 77);
        QCOMPARE(Style.edgeLight_, 77);
        QCOMPARE(Style.fill_, int(CurrentLineStyle::Alternate));
        DocumentSettingsDialog Again(Path, {});
        QCOMPARE(Again.findChild<QSlider*>("currentLine/strength")->value(), 77);
        QTextView View;
        View.LoadContent("A\nB\n", Temp.filePath("sample.txt"), "UTF-8");
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(View.Backend());
        QVERIFY(Backend->Send(SCI_GETCARETLINEVISIBLE));
        Enabled->setChecked(false);
        QVERIFY(Dialog.Apply());
        View.ReloadPreferences();
        QVERIFY(!Backend->Send(SCI_GETCARETLINEVISIBLE));
        QVERIFY(!Saved().contains("highlightCurrentLine"));

        Dialog.findChild<QPushButton*>("settingsDefaults")->click();
        QVERIFY(Enabled->isChecked());
        QCOMPARE(Preset->currentIndex(), CurrentLineStyle::Custom);
        QCOMPARE(Strength->value(), 46);
        QVERIFY(Dialog.Apply());
        const auto Defaults = CurrentLineStyle::FromText({});
        QCOMPARE(CurrentLineStyle::FromText(Saved()).Save(), Defaults.Save());
        QVERIFY(Defaults.enabled_ && !Defaults.ruler_ && !Defaults.separator_);
        QCOMPARE(Defaults.fill_, int(CurrentLineStyle::Accent));
        QCOMPARE(Defaults.shape_, int(CurrentLineStyle::Fade));
        QCOMPARE(Defaults.fillLight_, 5.);
        QCOMPARE(Defaults.fillDark_, 5.);
        QCOMPARE(Defaults.edge_, int(CurrentLineStyle::Rules));
        QCOMPARE(Defaults.edgeLight_, 46);
        QCOMPARE(Defaults.edgeDark_, 46);
        QCOMPARE(Defaults.bar_, 2);
        QCOMPARE(Defaults.gutter_, int(CurrentLineStyle::Highlight));
        QCOMPARE(Defaults.number_, int(CurrentLineStyle::Highlight));
        QCOMPARE(Defaults.inactive_, int(CurrentLineStyle::Muted));
    }

    void currentLineStylesPaint()
    {
        QTextView View;
        View.LoadContent("first\nfirst\nthird\n", "styles.txt", "UTF-8");
        View.resize(600, 400);
        View.show();
        QVERIFY(QTest::qWaitForWindowExposed(&View));
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(View.Backend());
        auto* Viewport = Backend->scrollArea()->viewport();
        auto Settings = ScintillaEditorSettings::standard();
        auto& Style = Settings.currentLineStyle_;
        Backend->SetPreviewFocus(true);
        Backend->Send(SCI_GOTOLINE, 1);
        const int Row = Backend->textHeight(0);
        const auto Sample = [&](int Y) {
            const auto Image = Viewport->grab().toImage();
            const auto Dpr = Image.devicePixelRatio();
            return Image.pixelColor(qFloor(400 * Dpr), qFloor((Y + .5) * Dpr));
        };
        Style.enabled_ = false;
        Backend->applySettings(Settings);
        const auto Base = Sample(Row + Row/2);
        Style = CurrentLineStyle::Preset(5);
        Style.inactive_ = CurrentLineStyle::Hide;
        Backend->applySettings(Settings);
        Backend->SetCurrentLineColors({Qt::red, Qt::green, Qt::blue, Qt::gray, Qt::gray, Qt::gray, Qt::magenta, Qt::blue});
        QCOMPARE(Sample(Row + Row/2), QColor(Qt::magenta));
        Backend->SetPreviewFocus(false);
        QCOMPARE(Sample(Row + Row/2), Base);
        Backend->SetPreviewFocus(true);
        Style = CurrentLineStyle::Preset(6);
        Backend->applySettings(Settings);
        QCOMPARE(Sample(Row + Row/2), Base);
        QVERIFY(Sample(2*Row - 1) != Base);
        Style = CurrentLineStyle::Preset(12);
        Backend->applySettings(Settings);
        QCOMPARE(Sample(Row + Row/2), Base);
        // The veil uses the background color, so compare identical glyphs, not empty space.
        const auto Ink = [&] {
            const auto Image = Viewport->grab().toImage();
            const auto Dpr = Image.devicePixelRatio();
            const int Left = qRound(Backend->leftMarginWidth() * Dpr);
            const int Height = qRound(Row * Dpr);
            const auto Contrast = [&](int Y) {
                int Peak = 0;
                for (int X = Left + 3; X < Left + 100; ++X)
                    for (int I = Y; I < Y + Height; ++I)
                        Peak = qMax(Peak, qAbs(qGray(Image.pixel(X, I)) - qGray(Base.rgb())));
                return Peak;
            };
            return Contrast(0) - Contrast(Height);
        };
        QVERIFY(Ink() < 0);
        Backend->Send(SCI_GOTOLINE, 0);
        QCOMPARE(Sample(Row/2), Base);
        QVERIFY(Ink() > 0);
        QVERIFY(!Backend->Send(SCI_GETMODIFY));
    }

    void currentLineBarStaysInsideTextArea()
    {
        QTextView View;
        View.LoadContent("heading\nbody text\n", "history.txt", "UTF-8");
        View.resize(600, 400);
        View.show();
        QVERIFY(QTest::qWaitForWindowExposed(&View));
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(View.Backend());
        auto* Viewport = Backend->scrollArea()->viewport();

        auto Settings = ScintillaEditorSettings::standard();
        Settings.changeHistoryMode = ScintillaEditorSettings::ChangeHistoryMarkers;
        auto& Style = Settings.currentLineStyle_;
        Style = CurrentLineStyle{};
        Style.bar_ = 0;
        Style.inactive_ = CurrentLineStyle::Hide;
        Backend->applySettings(Settings);
        Backend->SetPreviewFocus(true);
        const QColor Bar = Qt::magenta;
        Backend->SetCurrentLineColors({.accent = Bar});

        const auto Start = Backend->positionFromLine(1);
        Backend->Send(SCI_INSERTTEXT, Start, reinterpret_cast<qintptr>("saved "));
        Backend->Send(SCI_SETSAVEPOINT);
        Backend->Send(SCI_GOTOLINE, 1);
        QVERIFY(Backend->Send(SCI_MARKERGET, 1) & (1u << SC_MARKNUM_HISTORY_SAVED));

        const int HistoryWidth = int(Backend->Send(SCI_GETMARGINWIDTHN, 2));
        QVERIFY(HistoryWidth > 0);
        const int Padding = int(Backend->Send(SCI_GETMARGINLEFT));
        const int TextLeft = Backend->leftMarginWidth() - Padding;
        const auto TextStart = Backend->pointFromPosition(Start);
        const int Middle = TextStart.y() + Backend->textHeight(1) / 2;
        const auto At = [Middle](const QImage& Image, int X) {
            const auto Dpr = Image.devicePixelRatio();
            return Image.pixelColor(qFloor((X + .5) * Dpr), qFloor((Middle + .5) * Dpr));
        };
        const auto Original = Viewport->grab().toImage();

        for (const int Width : {2, 3, 4}) {
            Style.bar_ = Width;
            Backend->applySettings(Settings);
            QCOMPARE(Backend->leftMarginWidth(), TextLeft + Padding + Width);
            QCOMPARE(Backend->pointFromPosition(Start).x(), TextStart.x() + Width);
            const auto Image = Viewport->grab().toImage();
            for (int X = TextLeft - HistoryWidth; X < TextLeft; ++X)
                QCOMPARE(At(Image, X), At(Original, X));
            for (int X = TextLeft; X < TextLeft + Width; ++X)
                QCOMPARE(At(Image, X), Bar);
        }

        Backend->SetPreviewFocus(false);
        QCOMPARE(Backend->pointFromPosition(Start).x(), TextStart.x() + Style.bar_);
        QVERIFY(At(Viewport->grab().toImage(), TextLeft) != Bar);
        Style.enabled_ = false;
        Backend->applySettings(Settings);
        QCOMPARE(Backend->leftMarginWidth(), TextLeft + Padding);
    }

    void currentLineMarksRulesAndNumberCell() {
        QTemporaryDir Temp;qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([]{qApp->setProperty("documentViewsConfigDir",QVariant());});
        QString Text;for(int I=1;I<=60;++I)Text+=QString("line %1\n").arg(I);
        QTextView View;View.LoadContent(Text,Temp.filePath("current.txt"),"UTF-8");View.resize(600,400);View.show();QVERIFY(QTest::qWaitForWindowExposed(&View));
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(View.Backend());QVERIFY(Backend);
        auto* Viewport=Backend->scrollArea()->viewport();
        // Exercise the original unfilled rules preset independently of the factory style.
        auto Original = ScintillaEditorSettings::standard();
        Original.currentLineStyle_ = CurrentLineStyle::Preset(0);
        Backend->applySettings(Original);
        // Earlier tests can leave a tiny text font or a zoom behind; the number glyph check needs a readable size.
        // setEditorFont() reapplies the theme, so the test colors follow it.
        Backend->setEditorFont(QFont("Consolas",12));Backend->Send(SCI_SETZOOM,0);
        if(const auto Capture=qEnvironmentVariable("HC_DOCUMENT_UI_CAPTURE");!Capture.isEmpty()){
            // Theme colors for review; both focus states.
            QDir().mkpath(Capture);Backend->Send(SCI_GOTOLINE,4);
            Backend->widget()->activateWindow();Backend->widget()->setFocus();QTest::qWaitForWindowActive(&View);
            QVERIFY(Viewport->grab().save(Capture+"/current-line-theme-active.png"));
            Backend->widget()->clearFocus();QVERIFY(Viewport->grab().save(Capture+"/current-line-theme-inactive.png"));
        }
        // Opaque test colors make the pixels exact; the theme values are translucent.
        const QColor Frame(255,0,0),Gutter(0,0,255),Number(0,255,0),FrameOff(255,0,255),GutterOff(0,255,255),NumberOff(255,255,0);
        Backend->SetCurrentLineColors({Frame,Gutter,Number,FrameOff,GutterOff,NumberOff});
        Backend->widget()->clearFocus();QTRY_VERIFY(!Backend->widget()->hasFocus());
        const int TextLeft=Backend->leftMarginWidth()-int(Backend->Send(SCI_GETMARGINLEFT));
        const int NumberWidth=int(Backend->Send(SCI_GETMARGINWIDTHN,0));QVERIFY(NumberWidth>0);
        // Samples the device pixel whose centre lies in the logical pixel (X, Y).
        const auto At=[](const QImage& Image,int X,int Y){const qreal Dpr=Image.devicePixelRatio();
            return Image.pixelColor(qFloor((X+.5)*Dpr),qFloor((Y+.5)*Dpr));};
        const auto Top=[&](int Line){return int(Backend->Send(SCI_POINTYFROMPOSITION,0,Backend->Send(SCI_POSITIONFROMLINE,Line)));};
        const int Row=Backend->textHeight(0);QVERIFY(Row>2);
        const auto HasNumber=[&](const QImage& Image,int Y,const QColor& Ink){
            for(int X=0;X<NumberWidth;++X)for(int Dy=0;Dy<Row;++Dy){const auto C=At(Image,X,Y+Dy);
                if(qAbs(C.red()-Ink.red())<60&&qAbs(C.green()-Ink.green())<60&&qAbs(C.blue()-Ink.blue())<60)return true;}
            return false;};

        Backend->Send(SCI_GOTOLINE,4);
        auto Image=Viewport->grab().toImage();const int Y4=Top(4);
        if(const auto Capture=qEnvironmentVariable("HC_DOCUMENT_UI_CAPTURE");!Capture.isEmpty()){
            QDir().mkpath(Capture);QVERIFY(Image.save(Capture+"/current-line-inactive.png"));}
        QCOMPARE(At(Image,TextLeft+200,Y4),FrameOff);QCOMPARE(At(Image,TextLeft+200,Y4+Row-1),FrameOff);
        QCOMPARE(At(Image,1,Y4+1),GutterOff);QVERIFY(HasNumber(Image,Y4,NumberOff));
        // No fill: the middle of the line keeps the body background.
        const QColor Body=At(Image,TextLeft+200,Top(1)+Row/2);
        QCOMPARE(At(Image,TextLeft+200,Y4+Row/2),Body);

        // Moving the caret moves the marking; the previous line returns to the plain margin and body.
        Backend->Send(SCI_GOTOLINE,9);
        Image=Viewport->grab().toImage();const int Y9=Top(9);
        QCOMPARE(At(Image,TextLeft+200,Y9),FrameOff);QCOMPARE(At(Image,1,Y9+1),GutterOff);
        QCOMPARE(At(Image,TextLeft+200,Y4),Body);QVERIFY(At(Image,1,Y4+1)!=GutterOff);

        // Focus switches to the active colors.
        Backend->widget()->activateWindow();Backend->widget()->setFocus();
        if(QTest::qWaitForWindowActive(&View)&&Backend->widget()->hasFocus()){
            Image=Viewport->grab().toImage();
            QCOMPARE(At(Image,TextLeft+200,Y9),Frame);QCOMPARE(At(Image,1,Y9+1),Gutter);QVERIFY(HasNumber(Image,Y9,Number));
        }

        // Turning the option off removes the marking.
        auto Settings=ScintillaEditorSettings::standard();Settings.currentLineStyle_.enabled_=false;Backend->applySettings(Settings);
        Image=Viewport->grab().toImage();
        QCOMPARE(At(Image,TextLeft+200,Y9),Body);QVERIFY(At(Image,1,Y9+1)!=Gutter&&At(Image,1,Y9+1)!=GutterOff);
        QCOMPARE(Backend->Send(SCI_GETCARETLINEVISIBLE),qintptr(0));
    }
    void epubShortcutScope() {
        QCOMPARE(DocumentShortcutRegistry::NormalizeNavigationKeys(QKeySequence("Num+PgUp")),QKeySequence("PgUp"));
        QCOMPARE(DocumentShortcutRegistry::NormalizeNavigationKeys(QKeySequence("Num+PgDown")),QKeySequence("PgDown"));
        QVERIFY(DocumentShortcutRegistry::Validate({{"epub.previous","Num+PgUp"}}).isEmpty());
        QVERIFY(!DocumentShortcutRegistry::Validate({{"epub.next","Num+PgUp"}}).isEmpty());
        using hc::document::DocumentShortcutRegistry;
        QVERIFY(DocumentShortcutRegistry::Validate({}).isEmpty());
        QVERIFY(DocumentShortcutRegistry::Validate({{"epub.next","Ctrl+Alt+N"}}).isEmpty());
        QVERIFY(!DocumentShortcutRegistry::Validate({{"epub.next","PgUp"}}).isEmpty());
        QVERIFY(!DocumentShortcutRegistry::Validate({{"epub.next","Tab"}}).isEmpty());
        QVERIFY(!DocumentShortcutRegistry::Validate({{"epub.next","Ctrl+S"}}).isEmpty());
    }
    void workspaceScrollbarsAndIcons_data()
    {
        QTest::addColumn<bool>("hosted"); QTest::addColumn<QString>("mode");
        for (bool Hosted : {true, false}) for (const auto& Mode : {QString("light"), QString("dark")})
            QTest::newRow(qPrintable(QString("%1-%2").arg(Hosted ? "viewer" : "editor", Mode))) << Hosted << Mode;
    }
    void workspaceScrollbarsAndIcons()
    {
        QFETCH(bool, hosted); QFETCH(QString, mode);
        QTemporaryDir Temp; qApp->setProperty("documentViewsConfigDir", Temp.path());
        auto& Theme = fm::style::ThemeManager::instance(); const auto OldScheme = Theme.scheme();
        const auto Restore = qScopeGuard([&] { Theme.setScheme(OldScheme); qApp->setProperty("documentViewsConfigDir", QVariant()); });
        const auto* ApplicationStyle = qApp->style(); const auto ApplicationSheet = qApp->styleSheet();
        DocumentWorkspaceWidget Window(Temp.filePath("recovery"), hosted);
        QVERIFY(Window.ApplyChromeSettings({{"schemaVersion", 1}, {"themeMode", mode}}));
        if (hosted && !Theme.isInstalled()) { QCOMPARE(qApp->style(), ApplicationStyle); QCOMPARE(qApp->styleSheet(), ApplicationSheet); }
        auto* Toolbar = Window.findChild<QToolBar*>("mainToolbar"); QVERIFY(Toolbar);
        for (auto* Action : Toolbar->actions()) {
            if (Action->isSeparator()) continue;  // the prototype groups the common actions with separators
            // 편집기 도구 막대 오른쪽 끝의 늘이개 · 창 배치 고르개는 위젯 자리(QWidgetAction)라 그림이 없다(1be38d56)
            if (qobject_cast<QWidgetAction*>(Action)) continue;
            QVERIFY2(!Action->icon().isNull(), qPrintable(Action->objectName()));
            // 체크 · 라디오 항목은 메뉴에서 그림을 숨긴다(시안 12차) — 도구 막대 그림은 그대로
            QCOMPARE(Action->isIconVisibleInMenu(), !Action->isCheckable()); QVERIFY(!Action->text().isEmpty());
        }
        const QByteArray Content = (QByteArray(600, 'W') + "\r\n").repeated(120);
        const auto Path = Temp.filePath("scroll.txt"); Write(Path, Content);
        QVERIFY(!Window.Handle({{"action", "open"}, {"path", Path}}).contains("error")); QTRY_VERIFY(Window.IsIdle());
        auto* Text = Window.findChild<QTextView*>(); QVERIFY(Text); Text->SetWordWrapMode(0);
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text->Backend());
        Backend->Send(SCI_SETCARETSTYLE, CARETSTYLE_INVISIBLE); Backend->Send(SCI_SETCARETPERIOD, 0);
        auto* Area = Backend->scrollArea(); QVERIFY(Area);
        Window.resize(800, 550); Window.show(); QVERIFY(QTest::qWaitForWindowExposed(&Window));
        for (auto* Bar : {Area->horizontalScrollBar(), Area->verticalScrollBar()}) {
            QTRY_VERIFY(Bar->isVisible()); QVERIFY(Bar->maximum() > 0);
            QVERIFY(qobject_cast<fm::style::PaperFluentStyle*>(Bar->style()));
            QCOMPARE(Bar->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, Bar), 12);  // Paper Fluent 12 px 트랙
            QCOMPARE(Bar->style()->styleHint(QStyle::SH_ScrollBar_Transient, nullptr, Bar), 0);
            Bar->setValue(Bar->maximum() / 2); QVERIFY(Bar->value() > 0);
            QStyleOptionSlider Option; Option.initFrom(Bar); Option.rect = Bar->rect(); Option.orientation = Bar->orientation();
            Option.minimum = Bar->minimum(); Option.maximum = Bar->maximum(); Option.pageStep = Bar->pageStep(); Option.sliderPosition = Bar->value();
            const auto Slider = Bar->style()->subControlRect(QStyle::CC_ScrollBar, &Option, QStyle::SC_ScrollBarSlider, Bar);
            QVERIFY(Bar->rect().contains(Slider)); QVERIFY(Slider.width() > 5 && Slider.height() > 5);
        }
        // 테마를 바꾸면 RefreshWorkspaceIcons 가 다시 돈다 — 문서가 만든 체크 항목에도 그림이 달리지만 메뉴에는 보이지 않아야 한다
        { const auto Scheme = Theme.scheme(); Theme.setScheme(Scheme == fm::style::ThemeManager::Scheme::Dark ? fm::style::ThemeManager::Scheme::Light : fm::style::ThemeManager::Scheme::Dark); Theme.setScheme(Scheme); }
        auto* MainMenu = Window.findChild<QMenuBar*>("mainMenu"); QVERIFY(MainMenu);
        for (auto* Menu : MainMenu->findChildren<QMenu*>()) {
            if (Menu->title().isEmpty()) continue; // QMenuBar's internal overflow popup contains top-level menu titles.
            for (auto* Action : Menu->actions()) {
                if (Action->isSeparator()) continue;
                if (Action->isCheckable()) { QVERIFY2(Action->icon().isNull() || !Action->isIconVisibleInMenu(), qPrintable(Menu->title() + ": " + Action->text())); continue; }
                QVERIFY2(!Action->icon().isNull(), qPrintable(Menu->title() + ": " + Action->text()));
                QVERIFY2(Action->isIconVisibleInMenu(), qPrintable(Action->text()));
            }
        }
        QVERIFY(!Area->testAttribute(Qt::WA_OpaquePaintEvent));
        QVERIFY(!Area->testAttribute(Qt::WA_NoSystemBackground));
        QVERIFY(Area->viewport()->testAttribute(Qt::WA_OpaquePaintEvent));
        QCOMPARE(Text->Content().toUtf8(), Content);
        QTest::qWait(100); const auto Scrolled = Area->grab().toImage();
        Area->viewport()->repaint(); QCOMPARE(Area->grab().toImage(), Scrolled);
        const auto Capture = qEnvironmentVariable("HC_DOCUMENT_UI_CAPTURE");
        if (!Capture.isEmpty()) {
            QDir().mkpath(Capture); const auto Prefix = (hosted ? QString("viewer-") : QString("editor-")) + mode;
            QVERIFY(Window.grab().save(Capture + "/scroll-" + Prefix + ".png"));
            int MenuIndex = 0;
            for (auto* Top : MainMenu->actions()) if (auto* Menu = Top->menu()) {
                Menu->ensurePolished(); Menu->adjustSize();
                QVERIFY(Menu->grab().save(Capture + "/menu-" + Prefix + '-' + QString::number(MenuIndex++) + ".png"));
            }
        }
    }
    void textThemeSwitchPreservesAllStyles_data()
    {
        QTest::addColumn<bool>("Hosted");
        QTest::newRow("viewer") << true;
        QTest::newRow("editor") << false;
    }
    void textThemeSwitchPreservesAllStyles()
    {
        QFETCH(bool, Hosted);
        QTemporaryDir Temp; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        auto& Theme = fm::style::ThemeManager::instance(); const auto OldScheme = Theme.scheme();
        const auto Restore = qScopeGuard([&] { Theme.setScheme(OldScheme); qApp->setProperty("documentViewsConfigDir", Previous); });
        DocumentWorkspaceWidget Window(Temp.filePath("recovery"), Hosted);
        Window.resize(900, 600); Window.show(); QVERIFY(QTest::qWaitForWindowExposed(&Window));
        QList<QTextView*> Views;
        for (int Index = 0; Index < 2; ++Index) {
            const auto Path = Temp.filePath(QString("theme-%1.cpp").arg(Index));
            Write(Path, "// Theme transition return\nint main() {\n    return 42;\n}\n");
            QVERIFY(!Window.Handle({{"action", "open"}, {"path", Path}}).contains("error"));
            QTRY_VERIFY(Window.IsIdle());
        }
        Views = Window.findChildren<QTextView*>(); QCOMPARE(Views.size(), 2);
        for (auto* Text : Views) {
            Text->showFindBar(false);
            auto* Search = Text->findChild<FindReplaceWidget*>(); QVERIFY(Search);
            Search->SetSearchText("return"); Search->findNext(); Search->excludeRequested(); Search->findNext();
        }
        const auto SciColor = [](QColor Color) { return Color.red() | (Color.green() << 8) | (Color.blue() << 16); };
        for (const auto& Mode : {QString("light"), QString("dark"), QString("light"), QString("dark")}) {
            QVERIFY(Window.ApplyChromeSettings({{"schemaVersion", 1}, {"themeMode", Mode}}));
            for (auto* Text : Views) {
                const auto Original = Text->Content();
                const auto Check = [&] {
                    auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text->Backend());
                    QCOMPARE(Text->currentTheme(), Mode == "dark" ? QBaseView::Dark : QBaseView::Light);
                    const auto& Colors = ThemeManager::instance();
                    const auto ExpectedPalette = Theme.colors().toPalette();
                    QCOMPARE(Text->palette().color(QPalette::Window), ExpectedPalette.color(QPalette::Window));
                    auto* Ruler = Text->findChild<QWidget*>("columnRuler"); QVERIFY(Ruler);
                    QCOMPARE(Ruler->palette().color(QPalette::Window), ExpectedPalette.color(QPalette::Window));
                    auto* Search = Text->findChild<FindReplaceWidget*>(); QVERIFY(Search);
                    QCOMPARE(Search->palette().color(QPalette::Text), ExpectedPalette.color(QPalette::Text));
                    for (const auto* Id : {"find.W","find.Aa"}) {
                        auto* Button = Search->findChild<QToolButton*>(Id);
                        QVERIFY(Button && Button->isCheckable());
                        QCOMPARE(Button->palette().color(QPalette::Text), ExpectedPalette.color(QPalette::Text));
                    }
                    QCOMPARE(Backend->Send(SCI_INDICGETFORE, 21), SciColor(QColor("#ffcf62")));
                    QCOMPARE(Backend->Send(SCI_STYLEGETBACK, STYLE_DEFAULT), SciColor(Colors.color("text.background")));
                    QCOMPARE(Backend->Send(SCI_STYLEGETBACK, STYLE_LINENUMBER), SciColor(Colors.color("text.marginBackground")));
                    QCOMPARE(Backend->Send(SCI_STYLEGETFORE, STYLE_LINENUMBER), SciColor(Colors.color("text.marginForeground")));
                    QCOMPARE(Backend->Send(SCI_STYLEGETFORE, STYLE_INDENTGUIDE), SciColor(Colors.color("text.indentGuide")));
                    QCOMPARE(Backend->Send(SCI_STYLEGETFORE, 5), SciColor(Colors.color("text.lexer.keyword")));
                    QCOMPARE(Backend->Send(SCI_GETCARETFORE), SciColor(Colors.color("text.caret")));
                    QCOMPARE(Backend->Send(SCI_GETADDITIONALCARETFORE), SciColor(Colors.color("text.caret")));
                    for (const auto& Indicator : {qMakePair(20, fm::style::Token::DangerBg),
                            qMakePair(22, fm::style::Token::Fg3),
                            qMakePair(23, fm::style::Token::DangerLine)}) {
                        QCOMPARE(Backend->Send(SCI_INDICGETFORE, Indicator.first), SciColor(Theme.colors()[Indicator.second]));
                        QVERIFY(Backend->Send(SCI_INDICGETUNDER, Indicator.first));
                    }
                    QVERIFY(Backend->Send(SCI_INDICATORVALUEAT, 20, Original.indexOf("return")));
                    QCOMPARE(Text->Content(), Original); QVERIFY(!Text->isModified());
                };
                Check(); if (QTest::currentTestFailed()) return;
                // Preference reload and direct font changes both used to erase gutter/syntax colors.
                Text->ReloadPreferences(); Check(); if (QTest::currentTestFailed()) return;
                auto Font = Text->editorFont(); Font.setPointSize(13); Text->Backend()->setEditorFont(Font);
                Check(); if (QTest::currentTestFailed()) return;
            }
            const auto Capture = qEnvironmentVariable("HC_DOCUMENT_UI_CAPTURE");
            if (!Capture.isEmpty()) {
                QDir().mkpath(Capture); QTest::qWait(30);
                QVERIFY(Window.grab().save(Capture + "/text-switch-" + (Hosted ? "viewer-" : "editor-") + Mode + ".png"));
            }
        }
    }
    void renderingSettingsApplyWithoutContentChanges()
    {
        QTemporaryDir Temp; qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([] { qApp->setProperty("documentViewsConfigDir", QVariant()); mrst::scintilla::setTextMask(false, 1.2, 1.1); });
        QTextView View; View.LoadContent(QString::fromUtf8("한글 Á 😀\r\nline"), "render.txt", "UTF-8");
        View.ReplaceContent(QString::fromUtf8("edited 한글 😀")); const auto Before = View.Content();
        const auto Undo = static_cast<ScintillaQtDirectBackend*>(View.Backend())->Send(SCI_CANUNDO);
        DocumentSettingsDialog Dialog(UnifiedConfig::FileName(Temp.path()), {});
        Dialog.findChild<QCheckBox*>("documentViews/textView/mask/enabled")->setChecked(true);
        Dialog.findChild<QDoubleSpinBox*>("documentViews/textView/mask/gamma")->setValue(1.55);
        Dialog.findChild<QDoubleSpinBox*>("documentViews/textView/mask/strength")->setValue(1.35);
        QVERIFY(Dialog.Apply()); View.ReloadPreferences();
        const auto& State = mrst::scintilla::textMaskState();
        QVERIFY(State.enabled); QCOMPARE(State.gamma, 1.55); QCOMPARE(State.strength, 1.35);
        QCOMPARE(View.Content(), Before); QCOMPARE(static_cast<ScintillaQtDirectBackend*>(View.Backend())->Send(SCI_CANUNDO), Undo);
        { ::AppSettings Settings; Settings.setValue("textView/mask/gamma", "invalid"); Settings.setValue("textView/mask/strength", 100.0); }
        View.ReloadPreferences(); QCOMPARE(State.gamma, 1.2); QCOMPARE(State.strength, 1.1);
        QCOMPARE(View.Content(), Before);
    }

    void recoveryPreferenceKeepsHostReplacementSafe()
    {
        QTemporaryDir Temp; qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([] { qApp->setProperty("documentViewsConfigDir", QVariant()); });
        { ::AppSettings Settings; Settings.setValue("textView/recoveryEnabled", false); }
        const auto Root = Temp.filePath("recovery");
        Write(Temp.filePath("one.txt"), "original"); Write(Temp.filePath("two.txt"), "next");
        DocumentWorkspaceWidget Window(Root, true);
        const auto Id = Window.Handle({{"action", "openHost"}, {"path", Temp.filePath("one.txt")}})["documentId"].toString(); QTRY_VERIFY(Window.IsIdle());
        Window.Handle({{"action", "replaceText"}, {"documentId", Id}, {"text", "unsaved"}});
        Window.Checkpoint(); QTest::qWait(600); QVERIFY(!QFile::exists(Root + "/" + Id + ".json"));
        Window.Handle({{"action", "openHost"}, {"path", Temp.filePath("two.txt")}});
        QTRY_VERIFY(QFile::exists(Root + "/" + Id + ".json")); QTRY_VERIFY(Window.IsIdle());
        DocumentRecoveryStore Recovery(Root); const auto Record = Recovery.Read((Root + "/" + Id + ".json").toStdString());
        QVERIFY(Record.HasValue()); QCOMPARE(QByteArray::fromStdString(Record.Value().bytes_), QByteArray("unsaved"));
        QCOMPARE(Read(Temp.filePath("one.txt")), QByteArray("original"));
    }
    void externalWatcherStabilityAndSelfWrite()
    {
        QTemporaryDir Temp; const auto Path = Temp.filePath("watched.txt"); Write(Path, "one");
        mrst::ExternalChangeWatcher Watcher; Watcher.setDetection(mrst::ExternalChangeWatcher::Detection::Poll);
        Watcher.setSettleInterval(20); Watcher.setWatchedFiles({Path});
        QSignalSpy Changed(&Watcher, &mrst::ExternalChangeWatcher::sigFileChanged);
        QSignalSpy Vanished(&Watcher, &mrst::ExternalChangeWatcher::sigFileVanished);
        Write(Path, "changed length"); Watcher.recheckAll(); QTRY_COMPARE(Changed.count(), 1);
        Watcher.beginSelfWrite(Path); Write(Path, "own save"); Watcher.recheckAll(); QTest::qWait(80); QCOMPARE(Changed.count(), 1);
        Watcher.endSelfWrite(Path); Watcher.recheckAll(); QTest::qWait(80); QCOMPARE(Changed.count(), 1);
        QVERIFY(QFile::remove(Path)); Watcher.recheckAll(); QTRY_COMPARE(Vanished.count(), 1);
        Write(Path, "recreated"); Watcher.recheckAll(); QTRY_COMPARE(Changed.count(), 2);
        Watcher.setAction(mrst::ExternalChangeWatcher::Action::Ignore); Write(Path, "ignored changes"); Watcher.recheckAll(); QTest::qWait(80); QCOMPARE(Changed.count(), 2);
        Watcher.setAction(mrst::ExternalChangeWatcher::Action::Reload);
        Watcher.beginSelfWrite(Path); Write(Path, "conflicting other writer"); Watcher.endSelfWrite(Path, false);
        QTRY_COMPARE(Changed.count(), 3);
        Watcher.setDetection(mrst::ExternalChangeWatcher::Detection::Notify);
        QSaveFile Atomic(Path); QVERIFY(Atomic.open(QIODevice::WriteOnly)); Atomic.write("atomic external replacement"); QVERIFY(Atomic.commit());
        QTRY_COMPARE(Changed.count(), 4);
        Watcher.setWatchedFiles({}); QVERIFY(Watcher.watchedFiles().isEmpty());
    }
    void newDocumentPolicyAndExistingBytes()
    {
        QTemporaryDir Temp; qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([] { qApp->setProperty("documentViewsConfigDir", QVariant()); });
        { ::AppSettings Settings; Settings.setValue("textView/saveEncoding", "UTF-16BE"); Settings.setValue("textView/saveBomMode", 1); Settings.setValue("textView/defaultLineEnding", "CR"); Settings.setValue("textView/recoveryEnabled", false); }
        DocumentWorkspaceWidget Window(Temp.filePath("recovery"));
        const auto Id = Window.Handle({{"action", "new"}})["documentId"].toString(); QTRY_VERIFY(Window.IsIdle());
        auto* Text = Window.findChild<QTextView*>(); QVERIFY(Text);
        QCOMPARE(static_cast<ScintillaQtDirectBackend*>(Text->Backend())->Send(SCI_GETEOLMODE), qintptr(SC_EOL_CR));
        Window.Handle({{"action", "replaceText"}, {"documentId", Id}, {"text", "A\rB"}});
        Window.Handle({{"action", "saveAs"}, {"documentId", Id}, {"path", Temp.filePath("new.txt")}}); QTRY_VERIFY(Window.IsIdle());
        QCOMPARE(Read(Temp.filePath("new.txt")), QByteArray::fromHex("feff0041000d0042"));
        const QByteArray Original("existing\r\nline\n"); Write(Temp.filePath("old.txt"), Original);
        Window.Handle({{"action", "open"}, {"path", Temp.filePath("old.txt")}}); QTRY_VERIFY(Window.IsIdle());
        test::DocumentTabs Tabs(&Window); auto* Pane = Tabs.currentWidget()->findChild<QTextView*>(); QVERIFY(Pane);
        QCOMPARE(Pane->Content().toUtf8(), Original);
        auto* Document = qobject_cast<DocumentViewPane*>(Tabs.currentWidget()); QVERIFY(Document);
        QCOMPARE(Document->Content(), Original);
    }
    void externalReloadProtectsDirtyDocument()
    {
        QTemporaryDir Temp; qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([] { qApp->setProperty("documentViewsConfigDir", QVariant()); });
        const auto Path = Temp.filePath("source.txt"); Write(Path, "before");
        DocumentWorkspaceWidget Window(Temp.filePath("recovery"));
        const auto Id = Window.Handle({{"action", "open"}, {"path", Path}})["documentId"].toString(); QTRY_VERIFY(Window.IsIdle());
        auto* Watcher = Window.findChild<mrst::ExternalChangeWatcher*>(); QVERIFY(Watcher); Watcher->setSettleInterval(20);
        Write(Path, "external replacement"); Watcher->recheckAll();
        QTRY_COMPARE(Window.findChild<QTextView*>()->Content(), QString("external replacement"));
        Window.Handle({{"action", "replaceText"}, {"documentId", Id}, {"text", "my edits"}});
        Write(Path, "another external write"); Watcher->recheckAll();
        QTRY_VERIFY(Window.findChild<QMessageBox*>("externalChangePrompt"));
        QCOMPARE(Window.findChild<QTextView*>()->Content(), QString("my edits"));
        auto* Prompt = Window.findChild<QMessageBox*>("externalChangePrompt");
        // An edit after the question invalidates its consent to discard.
        Window.Handle({{"action", "replaceText"}, {"documentId", Id}, {"text", "newer edits"}});
        Prompt->done(QMessageBox::Yes); QTest::qWait(80);
        QCOMPARE(Window.findChild<QTextView*>()->Content(), QString("newer edits"));
    }

    void migrationAndTypePreservation()
    {
        QTemporaryDir Temp;
        const QByteArray Settings("{\"schemaVersion\":1,\"general\":{\"future\":42}}");
        const QByteArray Workspace("{\"schemaVersion\":1,\"workspace\":{\"version\":9,\"future\":true},\"unknown\":17}");
        Write(Temp.filePath("settings.json"), Settings); Write(Temp.filePath("workspace.json"), Workspace);
        { QSettings Ini(Temp.filePath("document-views.ini"), QSettings::IniFormat); Ini.setValue("textView/tabWidth", 8); Ini.setValue("theme/overrides", QByteArray("{\"x\":1}")); Ini.sync(); }
        const auto IniBytes = Read(Temp.filePath("document-views.ini")); QJsonObject Root; QString Error;
        QVERIFY2(UnifiedConfig::Load(UnifiedConfig::FileName(Temp.path()), Root, Error), qPrintable(Error));
        QCOMPARE(Root["schemaVersion"].toInt(), 2); QCOMPARE(Root["workspace"].toObject()["version"].toInt(), 9);
        QVERIFY(!Root["workspace"].toObject().contains("workspace")); QCOMPARE(Root["legacyWorkspace"].toObject()["unknown"].toInt(), 17);
        QCOMPARE(UnifiedConfig::Decode(UnifiedConfig::Value(Root, {"documentViews", "theme", "overrides"})).toByteArray(), QByteArray("{\"x\":1}"));
        QCOMPARE(Read(Temp.filePath("settings.json")), Settings); QCOMPARE(Read(Temp.filePath("workspace.json")), Workspace); QCOMPARE(Read(Temp.filePath("document-views.ini")), IniBytes);
        Write(Temp.filePath("settings.json"), "broken"); QJsonObject Again;
        QVERIFY(UnifiedConfig::Load(UnifiedConfig::FileName(Temp.path()), Again, Error)); QCOMPARE(Again, Root);
    }
    void independentWritesAndConflict()
    {
        QTemporaryDir Temp; const auto Path = UnifiedConfig::FileName(Temp.path()); QString Error;
        QJsonObject Base, Saved; QVERIFY(UnifiedConfig::Load(Path, Base, Error));
        auto A = Base; UnifiedConfig::Set(A, {"documentViews", "textView", "tabWidth"}, 8);
        auto B = Base; UnifiedConfig::Set(B, {"workspace", "future"}, 123);
        QVERIFY(UnifiedConfig::Save(Path, Base, A, Saved, Error)); QVERIFY(UnifiedConfig::Save(Path, Base, B, Saved, Error));
        QCOMPARE(UnifiedConfig::Value(Saved, {"documentViews", "textView", "tabWidth"}).toInt(), 8);
        QCOMPARE(Saved["workspace"].toObject()["future"].toInt(), 123);
        auto Conflicting = Base; UnifiedConfig::Set(Conflicting, {"documentViews", "textView", "tabWidth"}, 2);
        const auto Bytes = Read(Path); QVERIFY(!UnifiedConfig::Save(Path, Base, Conflicting, Saved, Error)); QVERIFY(Error.startsWith("conflict:")); QCOMPARE(Read(Path), Bytes);
        QVERIFY(UnifiedConfig::Save(Path, Base, Conflicting, Saved, Error, true)); QCOMPARE(Saved["workspace"].toObject()["future"].toInt(), 123);
        QLockFile Lock(Path + ".lock"); QVERIFY(Lock.tryLock()); QVERIFY(!UnifiedConfig::Save(Path, Saved, Saved, Base, Error)); QCOMPARE(Error, QString("file-locked"));
    }
    void commanderAndDocumentProfilesStaySeparate()
    {
        QTemporaryDir Temp;
        Repository Commander(Temp.path());
        QVERIFY(Commander.Put(Section::General, QJsonObject{{"sizeInHeader", "adaptive2"}}));
        const auto Original = Read(Commander.FileName());
        QJsonObject Base, Saved; QString Error;
        const auto Path = UnifiedConfig::FileName(Temp.path());
        QVERIFY(UnifiedConfig::Load(Path, Base, Error));
        auto Next = Base; UnifiedConfig::Set(Next, {"documentViews", "textView", "tabWidth"}, 7);
        QVERIFY(UnifiedConfig::Save(Path, Base, Next, Saved, Error));
        QCOMPARE(Read(Commander.FileName()), Original);
        Repository Restart(Temp.path()); QCOMPARE(Restart.Object()["schemaVersion"].toInt(), 1);
        QCOMPARE(Restart.Read(Section::General).toObject()["sizeInHeader"].toString(), QString("adaptive2"));
        QCOMPARE(ConfigPaths::Resolve({"app"}, "D:/bin", "D:/legacy").directory_, QString("D:/bin"));
        QCOMPARE(ConfigPaths::Resolve({"app", "--portable"}, "D:/bin", "D:/legacy").directory_, QString("D:/bin"));
    }
    void repeatedLoadsFollowEveryWrite()
    {
        QTemporaryDir Temp; const auto Path = UnifiedConfig::FileName(Temp.path());
        QJsonObject Base, Saved, Read; QString Error;
        QVERIFY(UnifiedConfig::Load(Path, Base, Error));
        const QStringList Width{"documentViews", "textView", "tabWidth"};
        for (int I = 1; I < 20; ++I) {
            auto Next = Base; UnifiedConfig::Set(Next, Width, I);
            QVERIFY2(UnifiedConfig::Save(Path, Base, Next, Saved, Error), qPrintable(Error)); Base = Saved;
            QVERIFY(UnifiedConfig::Load(Path, Read, Error)); QCOMPARE(UnifiedConfig::Value(Read, Width).toInt(), I);
            // A caller's own copy does not reach the shared document.
            UnifiedConfig::Set(Read, Width, -1);
            QVERIFY(UnifiedConfig::Load(Path, Read, Error)); QCOMPARE(UnifiedConfig::Value(Read, Width).toInt(), I);
        }
        // Kept from here on. Another program's file, also with the same size, and a removed file.
        QTest::qWait(150); QVERIFY(UnifiedConfig::Load(Path, Read, Error)); QCOMPARE(UnifiedConfig::Value(Read, Width).toInt(), 19);
        auto Bytes = [&] { QFile File(Path); return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray{}; }();
        QVERIFY(Bytes.contains("\"tabWidth\": 19")); Bytes.replace("\"tabWidth\": 19", "\"tabWidth\": 14");
        { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly | QIODevice::Truncate)); QCOMPARE(File.write(Bytes), Bytes.size()); }
        QVERIFY(UnifiedConfig::Load(Path, Read, Error)); QCOMPARE(UnifiedConfig::Value(Read, Width).toInt(), 14);
        QTest::qWait(150); QVERIFY(UnifiedConfig::Load(Path, Read, Error));
        { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly | QIODevice::Truncate)); QCOMPARE(File.write("{"), 1); }
        QVERIFY(!UnifiedConfig::Load(Path, Read, Error)); QVERIFY(Error.contains("invalid-json"));
        QVERIFY(QFile::remove(Path));
        QVERIFY(UnifiedConfig::Load(Path, Read, Error)); QVERIFY(UnifiedConfig::Value(Read, Width).toInt() != 14);
    }
    void invalidAndFutureFilesArePreserved()
    {
        for (const auto& Bytes : {QByteArray("broken"), QByteArray("{\"schemaVersion\":99}")}) {
            QTemporaryDir Temp; const auto Path = UnifiedConfig::FileName(Temp.path()); Write(Path, Bytes);
            QJsonObject Root, Saved; QString Error; QVERIFY(!UnifiedConfig::Load(Path, Root, Error));
            QVERIFY(!UnifiedConfig::Save(Path, {}, {{"schemaVersion", 2}}, Saved, Error)); QCOMPARE(Read(Path), Bytes);
        }
    }
    void paths()
    {
        QCOMPARE(ConfigPaths::Resolve({"app"}, "D:/bin", "D:/user", true).directory_, QString("D:/bin"));
        QCOMPARE(ConfigPaths::Resolve({"app", "--portable"}, "D:/bin", {}, true).directory_, QString("D:/bin"));
        QCOMPARE(ConfigPaths::Resolve({"app", "--config-dir=D:/custom"}, "D:/bin").directory_, QString("D:/custom"));
        QCOMPARE(ConfigPaths::Resolve({"app", "--", "--config-dir=D:/other"}, "D:/bin", {}, true).directory_, QString("D:/bin"));
        QVERIFY(!ConfigPaths::Resolve({"app", "--config-dir="}, "D:/bin").error_.isEmpty());
        QVERIFY(!ConfigPaths::Resolve({"app", "--config-dir", "D:/a", "--config-dir=D:/b"}, "D:/bin").error_.isEmpty());
    }
    void epubEditorExecutableStartup_data()
    {
        QTest::addColumn<QString>("Book");
        QTest::newRow("fixture")<<QString{};
        const auto Reported=qEnvironmentVariable("HC_EPUB_STARTUP_BOOK");
        if(!Reported.isEmpty())QTest::newRow("reported-book")<<Reported;
    }
    void epubEditorExecutableStartup()
    {
        const auto Executable=qEnvironmentVariable("HC_EPUB_STARTUP_EXECUTABLE");
        if(Executable.isEmpty())QSKIP("Set HC_EPUB_STARTUP_EXECUTABLE to test the actual product binary");
        QFETCH(QString,Book);QTemporaryDir Temp;
        const auto Path=Temp.filePath("startup.epub");Write(Path,Book.isEmpty()?workspaceBook():Read(Book));
        QVERIFY(QFileInfo(Path).size()>0);
        QProcess Editor;Editor.setProgram(Executable);Editor.setArguments({"--config-dir",Temp.path(),"--epub-edit",Path});
        const auto Stop=qScopeGuard([&]{if(Editor.state()!=QProcess::NotRunning){Editor.kill();Editor.waitForFinished(5000);}});
        Editor.start();QVERIFY2(Editor.waitForStarted(10000),qPrintable(Editor.errorString()));
        const auto Workspace=Temp.filePath("HyperEditor.epub-workspace.json");
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(Workspace) || Editor.state()==QProcess::NotRunning,30000);
        QVERIFY2(Editor.state()!=QProcess::NotRunning,Editor.readAllStandardError().constData());
        const auto State=QJsonDocument::fromJson(Read(Workspace)).object();QVERIFY(!State["documents"].toObject().isEmpty());
        bool SourceReady=false;for(const auto& Entry:State["documents"].toObject())SourceReady|=!Entry.toObject()["activeResource"].toString().isEmpty();
        QVERIFY(SourceReady);QTest::qWait(2000);QVERIFY(Editor.state()!=QProcess::NotRunning);
        Editor.terminate();QTRY_VERIFY_WITH_TIMEOUT(Editor.state()==QProcess::NotRunning,30000);
        QCOMPARE(Editor.exitStatus(),QProcess::NormalExit);QCOMPARE(Editor.exitCode(),0);
    }
    void epubChapterTabsAndPreviewHeader()
    {
        QTemporaryDir Temp;const auto OldConfig=qApp->property("documentViewsConfigDir"),OldWorkspace=qApp->property("epubWorkspaceDirectory");
        qApp->setProperty("documentViewsConfigDir",Temp.path());qApp->setProperty("epubWorkspaceDirectory",Temp.path());
        auto& Theme=fm::style::ThemeManager::instance();const auto OldScheme=Theme.scheme();
        const auto Restore=qScopeGuard([&]{Theme.setScheme(OldScheme);qApp->setProperty("documentViewsConfigDir",OldConfig);qApp->setProperty("epubWorkspaceDirectory",OldWorkspace);});
        if(!Theme.isInstalled())Theme.install(*qApp);
        EpubSourceEditor Editor(workspaceBook(),Temp.filePath("tabs.epub"));Editor.SetRecoveryEnabled(false);
        Editor.findChild<QAction*>("epubAutoPreview")->setChecked(false);Editor.ConfigurePreview({});Editor.resize(1280,650);Editor.show();
        QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),15000);
        QVERIFY(Editor.Execute({{"action","epub.edit.layout"},{"orientation","horizontal"},{"tree",false},{"problems",false},{"preview",true}})["accepted"].toBool());
        auto* Tabs=static_cast<EpubSourceTabs*>(Editor.findChild<QTabBar*>("epubSourceTabs"));QVERIFY(Tabs);
        QCOMPARE(Tabs->tabText(0),QString("First\none.xhtml"));
        const auto Select=[&](const QString& Path){return Editor.Execute({{"action","epub.edit.select"},{"resource",Path}})["accepted"].toBool();};
        const auto Resource=[&]{for(const auto& Field:Editor.StatusFields())if(Field.id_=="resource")return Field.text_;return QString{};};
        QCOMPARE(Resource(),QString("one.xhtml(First)"));
        QVERIFY(Select("EPUB/two.xhtml"));QCOMPARE(Tabs->tabText(Tabs->currentIndex()),QString("Second\ntwo.xhtml"));
        QVERIFY(Select("EPUB/nav.xhtml"));QCOMPARE(Tabs->tabText(Tabs->currentIndex()),QString("nav.xhtml"));QCOMPARE(Resource(),QString("nav.xhtml"));
        auto* Header=Editor.findChild<QWidget*>("epubPreviewHeader");auto* Title=Editor.findChild<QLabel*>("epubPreviewTitle");
        auto* Frame=Editor.findChild<QWidget*>("epubPreviewFrame");QVERIFY(Header && Title && Frame);
        const auto Aligned=[&]{return qAbs(Tabs->mapTo(&Editor,Tabs->PrimaryTextRect(Tabs->currentIndex()).center()).y()-Title->mapTo(&Editor,Title->rect().center()).y())<=1
            && Frame->mapTo(&Editor,QPoint{}).y()==Editor.SourceInput()->mapTo(&Editor,QPoint{}).y();};
        const auto Geometry=[&]{return QString("tabTitle=%1 previewTitle=%2 sourceBody=%3 previewBody=%4 headerHeight=%5 controlsHeight=%6")
            .arg(Tabs->mapTo(&Editor,Tabs->PrimaryTextRect(Tabs->currentIndex()).center()).y()).arg(Title->mapTo(&Editor,Title->rect().center()).y())
            .arg(Editor.SourceInput()->mapTo(&Editor,QPoint{}).y()).arg(Frame->mapTo(&Editor,QPoint{}).y()).arg(Header->height()).arg(Header->findChild<QWidget*>("epubPreviewControls")->height());};
        QColor PreviousLine;
        for(const auto Scheme:{fm::style::ThemeManager::Scheme::Light,fm::style::ThemeManager::Scheme::Dark}) {
            Theme.setScheme(Scheme);
            for(const auto& Path:{QString("EPUB/one.xhtml"),QString("EPUB/nav.xhtml")}) {
                QVERIFY(Select(Path));QTRY_VERIFY2(Aligned(),qPrintable(Geometry()));
                for(const bool Ruler:{false,true}){Editor.SourceView()->setRulerVisible(Ruler);QTRY_VERIFY2(Aligned(),qPrintable(Geometry()));}
                const auto Shot=Header->grab().toImage();const auto Expected=Theme.colors()[fm::style::Token::Line];
                QCOMPARE(Shot.pixelColor(Shot.width()/2,Shot.height()-1).rgb(),Expected.rgb());
                const auto Output=qEnvironmentVariable("HC_UI_LOCAL_ROOT");if(!Output.isEmpty())QVERIFY(Editor.grab(QRect(0,0,Editor.width(),130)).save(Output+QString("/epub-header-%1-%2.png").arg(Scheme==fm::style::ThemeManager::Scheme::Light?"light":"dark",Path.endsWith("nav.xhtml")?"filename":"chapter")));
            }
            const auto Line=Theme.colors()[fm::style::Token::Line];if(PreviousLine.isValid())QVERIFY(PreviousLine!=Line);PreviousLine=Line;
        }
        QVERIFY(Select("EPUB/one.xhtml"));
        QVERIFY(Editor.Execute({{"action","epub.edit.layout"},{"tree",true}})["accepted"].toBool());
        auto* Hide=Editor.findChild<QToolButton*>("epubResourceHide");auto* TreeToggle=Editor.findChild<QAction*>("epubToggleTree");QVERIFY(Hide && TreeToggle);
        QVERIFY(Hide->isVisible());Hide->click();QVERIFY(!TreeToggle->isChecked());QVERIFY(Editor.findChild<QWidget*>("epubResourcePane")->isHidden());
        TreeToggle->trigger();QVERIFY(TreeToggle->isChecked());QVERIFY(!Editor.findChild<QWidget*>("epubResourcePane")->isHidden());
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(Editor.SourceView()->Backend());Backend->replace(" ");
        QVERIFY(Tabs->tabText(Tabs->currentIndex()).startsWith(QString("First ●\n")));QCOMPARE(Resource(),QString("one.xhtml(First)"));
        const auto Small=Tabs->FilenameFont();QVERIFY((Small.pixelSize()>0?Small.pixelSize():Small.pointSizeF())<(Tabs->font().pixelSize()>0?Tabs->font().pixelSize():Tabs->font().pointSizeF()));
        QVERIFY(Editor.Execute({{"action","epub.edit.layout"},{"orientation","vertical"}})["accepted"].toBool());
        QTRY_VERIFY(Header->height()<=Header->findChild<QWidget*>("epubPreviewControls")->height()+5);
    }
    void epubFlushKeepsPreviewEpoch()
    {
        // flush() on save and on chapter switches moves the draft into the model; the content
        // identity stays. Opening a new preview epoch for it retired the preview in flight and
        // started another helper process, which stalled typing while it started and closed.
        QTemporaryDir Temp;const auto OldConfig=qApp->property("documentViewsConfigDir"),OldWorkspace=qApp->property("epubWorkspaceDirectory");
        qApp->setProperty("documentViewsConfigDir",Temp.path());qApp->setProperty("epubWorkspaceDirectory",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",OldConfig);qApp->setProperty("epubWorkspaceDirectory",OldWorkspace);});
        EpubSourceEditor Editor(workspaceBook(),Temp.filePath("flush.epub"));Editor.SetRecoveryEnabled(false);
        Editor.findChild<QAction*>("epubAutoPreview")->setChecked(false);Editor.ConfigurePreview({});Editor.resize(1280,650);Editor.show();
        QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),15000);
        const auto Epoch=[&]{return Editor.Snapshot()["preview"].toObject()["epoch"].toInteger(-1);};
        const auto Select=[&](const QString& Path){return Editor.Execute({{"action","epub.edit.select"},{"resource",Path}})["accepted"].toBool();};
        QVERIFY(Select("EPUB/one.xhtml"));
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(Editor.SourceView()->Backend());
        const auto Before=Epoch();QVERIFY(Before>=0);
        Backend->replace(" ");QCOMPARE(Epoch(),Before+1);
        const auto Token=Editor.Token();
        QSignalSpy Flushed(&Editor,&EpubSourceEditor::Changed);
        QVERIFY(Select("EPUB/two.xhtml"));
        QVERIFY(Flushed.count()>0);QCOMPARE(Editor.Token(),Token);QCOMPARE(Epoch(),Before+1);
        Backend->replace(" ");QCOMPARE(Epoch(),Before+2);
    }
    void epubProxyBelongsToParkingThread()
    {
        // A helper's surface is a child of its proxy, and Windows joins the helper's input queue
        // with the proxy owner's. A proxy owned by the GUI thread held the editor's keys while a
        // helper started (WebEngine initialisation) and while a retired one closed.
        WebProcessRuntime Runtime;Runtime.kind_=WebProcessKind::EpubReadOnly;
        {
            EpubProcessView View(Runtime,{0,0,20000});View.resize(320,240);View.show();
            QVERIFY(View.Load(workspaceBook()));
            QCOMPARE(View.ViewState()["proxyOwner"].toString(),QString("parking"));
            // No pinned runtime: the launch fails and the proxy is destroyed on its own thread.
            QTRY_VERIFY_WITH_TIMEOUT(View.ViewState()["retired"].toBool(),15000);
            QCOMPARE(View.ViewState()["proxyOwner"].toString(),QString("none"));
        }
        QTRY_VERIFY_WITH_TIMEOUT(EpubProcessView::IsDrained(),15000);
    }
    void epubWrapMenuFollowsSourceSettings()
    {
        QTemporaryDir Temp;
        const auto OldConfig=qApp->property("documentViewsConfigDir"),OldWorkspace=qApp->property("epubWorkspaceDirectory");
        qApp->setProperty("documentViewsConfigDir",Temp.path());qApp->setProperty("epubWorkspaceDirectory",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",OldConfig);qApp->setProperty("epubWorkspaceDirectory",OldWorkspace);});
        {::AppSettings Settings;Settings.setValue("textView/wordWrapMode",2);}
        TextInput Input;Input.viewId_="epub";Input.path_=Temp.filePath("wrap.epub");Input.bytes_=workspaceBook();
        DocumentViewPane Pane;Pane.ConfigureEpub({},true);
        // No renderer is needed to exercise the source editor and its workspace menu contribution.
        Pane.Load(Input,false);QVERIFY(Pane.Execute({{"action","epub.edit.begin"}})["accepted"].toBool());
        auto* Editor=Pane.EpubEditor();QVERIFY(Editor);Editor->SetRecoveryEnabled(false);
        QTRY_VERIFY_WITH_TIMEOUT(Editor->IsReady(),15000);
        auto* Source=Editor->SourceView();QVERIFY(Source);QCOMPARE(Source->WordWrapMode(),2);
        QAction* Wrap=nullptr;for(auto* Item:Pane.Contribution().viewActions_)if(Item->objectName()=="epubView.wrap")Wrap=Item;
        QVERIFY(Wrap);QVERIFY(Wrap->isVisible());QVERIFY(Wrap->isChecked());
        Wrap->trigger();QVERIFY(!Source->isWordWrapEnabled());QVERIFY(!Wrap->isChecked());
        Source->setWordWrap(true);QVERIFY(Wrap->isChecked());QCOMPARE(Source->WordWrapMode(),2);
        Source->setWordWrap(false);QVERIFY(!Wrap->isChecked());
        {::AppSettings Settings;Settings.setValue("textView/wordWrapMode",1);}
        Source->ReloadPreferences();QVERIFY(Wrap->isChecked());
        QVERIFY(Editor->Execute({{"action","epub.edit.select"},{"resource","EPUB/two.xhtml"}})["accepted"].toBool());
        QVERIFY(Wrap->isChecked());
        const auto Content=Source->Content();QVERIFY(!Source->isModified());
        QVERIFY(Pane.Execute({{"action","epub.edit.source-visible"},{"visible",false}})["accepted"].toBool());QVERIFY(!Wrap->isVisible());
        QVERIFY(Pane.Execute({{"action","epub.edit.source-visible"},{"visible",true}})["accepted"].toBool());QVERIFY(Wrap->isVisible());QVERIFY(Wrap->isChecked());
        QCOMPARE(Source->Content(),Content);QVERIFY(!Source->isModified());
        auto* Bar=Pane.PrimaryToolbar();QVERIFY(Bar);
        for(const auto* Name:{"epubToggleTree","epubTogglePreview","epubToggleProblems"}) {
            auto* Item=Editor->findChild<QAction*>(Name);QVERIFY(Item);QVERIFY(!Bar->actions().contains(Item));
        }
        QVERIFY(!Editor->findChild<QAction*>("epubLayoutMenuAction"));
        auto* Header=Editor->findChild<QWidget*>("epubPreviewHeader");QVERIFY(Header);
        const auto Buttons=Header->findChildren<QToolButton*>();QCOMPARE(Buttons.size(),1);
        QCOMPARE(Buttons.first()->defaultAction(),Editor->findChild<QAction*>("epubPreviewRefresh"));
        for(const auto* Title:{"배치","패널","미리보기"}) {
            QMenu* Menu=nullptr;for(auto* Item:Pane.Contribution().viewActions_)if(Item->text()==QString::fromUtf8(Title))Menu=Item->menu();
            QVERIFY(Menu);emit Menu->aboutToShow();QVERIFY(!Menu->actions().isEmpty());
        }
    }
    void epubEditingWorkspaceRoundTrip()
    {
        const auto Bytes=workspaceBook();QVERIFY(!Bytes.isEmpty());QTemporaryDir Temp;
        const auto OldWorkspace=qApp->property("epubWorkspaceDirectory"),OldConfig=qApp->property("documentViewsConfigDir");
        qApp->setProperty("epubWorkspaceDirectory",Temp.path());qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("epubWorkspaceDirectory",OldWorkspace);qApp->setProperty("documentViewsConfigDir",OldConfig);});
        const auto Path=Temp.filePath("book.epub"),Json=Temp.filePath("HyperEditor.epub-workspace.json");Write(Path,Bytes);
        QStringList Tabs;QString Current;int Position=0,Anchor=0,Scroll=0,FirstPosition=0,FirstAnchor=0;
        {
            EpubSourceEditor Editor(Bytes,Path);Editor.SetRecoveryEnabled(false);Editor.resize(850,650);Editor.show();QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),15000);
            const auto Select=[&](const QString& Resource){return Editor.Execute({{"action","epub.edit.select"},{"resource",Resource}})["accepted"].toBool();};
            QVERIFY(Select("EPUB/one.xhtml"));QCoreApplication::processEvents();auto* Backend=static_cast<ScintillaQtDirectBackend*>(Editor.SourceView()->Backend());
            FirstAnchor=int(Backend->Send(SCI_POSITIONFROMLINE,20))+3;FirstPosition=FirstAnchor+5;Backend->Send(SCI_SETSEL,FirstAnchor,FirstPosition);Backend->Send(SCI_SETFIRSTVISIBLELINE,4);
            QVERIFY(Select("EPUB/two.xhtml"));QCoreApplication::processEvents();Anchor=int(Backend->Send(SCI_POSITIONFROMLINE,30))+3;Position=Anchor+5;Backend->Send(SCI_SETSEL,Anchor,Position);Backend->Send(SCI_SETFIRSTVISIBLELINE,8);
            Scroll=int(Backend->Send(SCI_GETFIRSTVISIBLELINE));
            for(const auto& Value:Editor.Snapshot()["tabs"].toArray())Tabs.append(Value.toString());Current=Editor.Snapshot()["current"].toString();
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(Json),5000);
        }
        const auto Saved=QJsonDocument::fromJson(Read(Json)).object();QCOMPARE(Saved["documents"].toObject().size(),1);
        {
            EpubSourceEditor Editor(Bytes,Path);Editor.SetRecoveryEnabled(false);Editor.resize(850,650);Editor.show();QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),15000);
            QCOMPARE(Editor.Snapshot()["current"].toString(),Current);QCOMPARE(Editor.Snapshot()["tabs"].toArray(),QJsonArray::fromStringList(Tabs));
            auto* Backend=static_cast<ScintillaQtDirectBackend*>(Editor.SourceView()->Backend());
            QCOMPARE(Backend->Send(SCI_GETCURRENTPOS),qintptr(Position));QCOMPARE(Backend->Send(SCI_GETANCHOR),qintptr(Anchor));
            QTRY_COMPARE(Backend->Send(SCI_GETFIRSTVISIBLELINE),qintptr(Scroll));
            QVERIFY(Editor.Execute({{"action","epub.edit.select"},{"resource","EPUB/one.xhtml"}})["accepted"].toBool());
            QCOMPARE(Backend->Send(SCI_GETCURRENTPOS),qintptr(FirstPosition));QCOMPARE(Backend->Send(SCI_GETANCHOR),qintptr(FirstAnchor));
        }
        const auto Other=Temp.filePath("other.epub");Write(Other,Bytes);
        {EpubSourceEditor Editor(Bytes,Other);Editor.SetRecoveryEnabled(false);QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),15000);}
        QTRY_COMPARE_WITH_TIMEOUT(QJsonDocument::fromJson(Read(Json)).object()["documents"].toObject().size(),2,5000);
        Write(Json,"{broken");
        {EpubSourceEditor Editor(Bytes,Path);Editor.SetRecoveryEnabled(false);QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),15000);QVERIFY(!Editor.Snapshot()["workspaceError"].toString().isEmpty());
            QTest::qWait(850);QTRY_VERIFY_WITH_TIMEOUT(!Editor.Snapshot()["workspaceSaving"].toBool(),5000);}
        QCOMPARE(Read(Json),QByteArray("{broken"));
    }
    void fileWatcherSlowProbeDuringSave_data()
    {
        QTest::addColumn<bool>("Poll");QTest::newRow("settle")<<false;QTest::newRow("poll")<<true;
    }
    void fileWatcherSlowProbeDuringSave()
    {
        QFETCH(bool,Poll);QTemporaryDir Temp;const auto Path=Temp.filePath("watched.md");Write(Path,"before");
        const auto Gate=std::make_shared<QSemaphore>();const auto Entered=std::make_shared<std::atomic_bool>(false),WrongThread=std::make_shared<std::atomic_bool>(false);
        const auto Calls=std::make_shared<std::atomic_int>(0);auto* Owner=QThread::currentThread();
        const auto Release=qScopeGuard([&]{Gate->release();});
        mrst::ExternalChangeWatcher Watcher(nullptr,[Gate,Entered,WrongThread,Calls,Owner](const QString& File){
            const auto Value=mrst::ExternalChangeWatcher::fingerprintOf(File);const int Count=++*Calls;
            if(QThread::currentThread()==Owner){WrongThread->store(true);return Value;}
            if(Count==1){Entered->store(true);Gate->acquire();}return Value;
        });
        Watcher.setAction(mrst::ExternalChangeWatcher::Action::Reload);Watcher.setDetection(mrst::ExternalChangeWatcher::Detection::Poll);
        Watcher.setPollSeconds(1);Watcher.setSettleInterval(10);Watcher.setWatchedFiles({Path});
        QSignalSpy Changed(&Watcher,&mrst::ExternalChangeWatcher::sigFileChanged),Vanished(&Watcher,&mrst::ExternalChangeWatcher::sigFileVanished);
        if(!Poll)Watcher.recheckAll();QTRY_VERIFY_WITH_TIMEOUT(Entered->load() || WrongThread->load(),2500);QVERIFY(!WrongThread->load());
        int Ticks=0;QTimer Heartbeat;Heartbeat.setInterval(5);connect(&Heartbeat,&QTimer::timeout,[&]{++Ticks;});Heartbeat.start();
        QLineEdit Input;QTest::keyClicks(&Input,"typing during slow metadata");QCOMPARE(Input.text(),QString("typing during slow metadata"));
        Watcher.beginSelfWrite(Path);Write(Path,"own committed save");Watcher.endSelfWrite(Path,mrst::ExternalChangeWatcher::fingerprintOf(Path));
        QTest::qWait(100);QVERIFY(Ticks>=5);Gate->release();QTest::qWait(200);
        QCOMPARE(Changed.count(),0);QCOMPARE(Vanished.count(),0);QCOMPARE(Calls->load(),1);
        Write(Path,"subsequent external modification");if(!Poll)Watcher.recheckAll();QTRY_COMPARE_WITH_TIMEOUT(Changed.count(),1,5000);
        QCOMPARE(Vanished.count(),0);QVERIFY(!WrongThread->load());
        qInfo()<<"File watcher slow-probe regression: poll="<<Poll<<" heartbeatTicks="<<Ticks;
    }
    void fileWatcherCanCloseFromChangeSignal()
    {
        QTemporaryDir Temp;const auto Path=Temp.filePath("close.md");Write(Path,"before");
        auto Watcher=std::make_unique<mrst::ExternalChangeWatcher>();Watcher->setAction(mrst::ExternalChangeWatcher::Action::Reload);
        Watcher->setDetection(mrst::ExternalChangeWatcher::Detection::Poll);Watcher->setSettleInterval(10);Watcher->setWatchedFiles({Path});
        QObject Context;connect(Watcher.get(),&mrst::ExternalChangeWatcher::sigFileChanged,&Context,[&]{Watcher.reset();});
        Write(Path,"external modification");Watcher->recheckAll();QTRY_VERIFY_WITH_TIMEOUT(!Watcher,5000);
    }
    void textSaveUsesProvidedSnapshot_data()
    {
        QTest::addColumn<QString>("Encoding");QTest::addColumn<bool>("Bom");QTest::addColumn<bool>("Empty");
        QTest::newRow("markdown-utf8")<<QString("UTF-8")<<false<<false;
        QTest::newRow("markdown-utf8-bom")<<QString("UTF-8")<<true<<false;
        QTest::newRow("markdown-utf16")<<QString("UTF-16LE")<<true<<false;
        QTest::newRow("markdown-cp949")<<QString("CP949")<<false<<false;
        QTest::newRow("markdown-empty")<<QString("UTF-8")<<false<<true;
    }
    void textSaveUsesProvidedSnapshot()
    {
        QFETCH(QString,Encoding);QFETCH(bool,Bom);QFETCH(bool,Empty);QTemporaryDir Temp;
        const auto OldConfig=qApp->property("documentViewsConfigDir");qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",OldConfig);});
        ::AppSettings Settings;Settings.setValue("markdown/editorMode","source");Settings.setValue("markdown/autoPreview",false);Settings.sync();
        TextInput Input;Input.path_=Temp.filePath("snapshot.md");Input.text_=Empty?QString{}:QStringLiteral("한글 원본\r\n");Input.encoding_=Encoding;Input.bom_=Bom;Input.eol_="CRLF";
        const auto Encoded=EncodeDocumentText(Input.text_,Encoding,Bom);QVERIFY(Encoded.HasValue());Input.bytes_=Encoded.Value();
        DocumentViewPane Pane;QVERIFY(Pane.Load(Input,true,true));auto* Source=Pane.findChild<QTextView*>();QVERIFY(Source);
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(Source->Backend());const auto Frozen=Pane.SessionContent();
        Backend->Send(SCI_GOTOPOS,Backend->Send(SCI_GETLENGTH));Backend->replace(QStringLiteral("후속 변경\r\n"));
        const auto Live=Source->Content();const auto Position=Backend->Send(SCI_GETCURRENTPOS),Document=Backend->Send(SCI_GETDOCPOINTER);
        auto Encoder=Pane.CaptureSave(Input.path_,false,Frozen);
        auto Work=QtConcurrent::run([Encoder]{return Encoder(hc::storage::OperationContext{});});QTRY_VERIFY_WITH_TIMEOUT(Work.isFinished(),15000);
        QVERIFY(Work.result().HasValue());QCOMPARE(Work.result().Value(),Frozen);
        Pane.CommitSaved(Input.path_,Frozen,Frozen,QCryptographicHash::hash(Frozen,QCryptographicHash::Sha256),false);
        QCOMPARE(Source->Content(),Live);QVERIFY(Source->isModified());QCOMPARE(Backend->Send(SCI_GETCURRENTPOS),Position);QCOMPARE(Backend->Send(SCI_GETDOCPOINTER),Document);
        const auto Latest=Pane.SessionContent();Pane.CommitSaved(Input.path_,Latest,Latest,QCryptographicHash::hash(Latest,QCryptographicHash::Sha256),true);
        QVERIFY(!Source->isModified());QVERIFY(Backend->Send(SCI_CANUNDO));
        if(Encoding=="CP949"){
            Backend->replace(QStringLiteral("😀"));const auto Unrepresentable=Pane.SerializeSession();QVERIFY(Unrepresentable.error_.has_value());
            auto Rejected=Pane.CaptureSave(Input.path_,false,Unrepresentable.bytes_,Unrepresentable.error_);
            auto Failure=QtConcurrent::run([Rejected]{return Rejected(hc::storage::OperationContext{});});QTRY_VERIFY_WITH_TIMEOUT(Failure.isFinished(),15000);
            QVERIFY(!Failure.result().HasValue());QCOMPARE(Failure.result().Failure().code_,std::string("document-encoding-unrepresentable"));QVERIFY(Source->isModified());
        }
    }
    void textSaveKeepsSessionAfterRejectedEdit_data()
    {
        QTest::addColumn<QString>("Encoding");QTest::addColumn<QString>("Before");QTest::addColumn<QString>("Oversize");QTest::addColumn<bool>("Saves");
        // The session holds UTF-8 fallback bytes; the oversize text is representable.
        QTest::newRow("cp949-fallback-kept")<<QString("CP949")<<QStringLiteral("😀")<<QString("a")<<false;
        // The session holds valid CP949; the oversize text is not representable.
        QTest::newRow("cp949-valid-kept")<<QString("CP949")<<QStringLiteral("추가 ")<<QStringLiteral("😀")<<true;
        // Select-all replacement: its deletion reaches the session before the insertion is rejected.
        QTest::newRow("utf8-replace-all")<<QString("UTF-8")<<QString()<<QString("a")<<false;
    }
    void textSaveKeepsSessionAfterRejectedEdit()
    {
        // An oversize edit is undone without reaching the session. The session text and
        // its encoding verdict must stay those of the restored content.
        QFETCH(QString,Encoding);QFETCH(QString,Before);QFETCH(QString,Oversize);QFETCH(bool,Saves);
        QTemporaryDir Temp;const auto OldConfig=qApp->property("documentViewsConfigDir");qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto RestoreConfig=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",OldConfig);});
        ::AppSettings Settings;Settings.setValue("markdown/autoPreview",false);Settings.sync();
        const auto Original=EncodeDocumentText(QStringLiteral("한글 원본\r\n"),Encoding,false);QVERIFY(Original.HasValue());
        const auto Path=Temp.filePath("legacy.txt");Write(Path,Original.Value());
        DocumentWorkspaceWidget Window(Temp.filePath("recovery"));Window.SetClosePrompt([](const QString&){return int(QMessageBox::Discard);});
        const auto Id=Window.Handle({{"action","open"},{"path",Path}})["documentId"].toString();QVERIFY(!Id.isEmpty());QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(),15000);
        auto* Source=Window.findChild<QTextView*>();QVERIFY(Source);auto* Backend=static_cast<ScintillaQtDirectBackend*>(Source->Backend());
        const auto State=[&]{for(const auto& Value:Window.Snapshot()["documents"].toArray())if(Value.toObject()["documentId"].toString()==Id)return Value.toObject();return QJsonObject{};};
        if(!Before.isEmpty()){Backend->Send(SCI_GOTOPOS,0);Backend->replace(Before);}
        const auto Kept=Source->Content();
        // Larger than TextByteLimit in every encoding of the row.
        QString Large(17*1024*1024,QChar('a'));if(Oversize!="a")Large.replace(0,Oversize.size(),Oversize);
        Backend->Send(SCI_SELECTALL);Backend->replace(Large);
        QCOMPARE(State()["error"].toString(),QString("p0-text-byte-limit"));
        // The editor rejects the edit after its change notification returns.
        QTRY_COMPARE_WITH_TIMEOUT(Source->Content(),Kept,10000);
        Window.findChild<QAction*>("saveDocument")->trigger();QTRY_VERIFY_WITH_TIMEOUT(!State()["saving"].toBool(),30000);
        if(Saves){
            const auto Expected=EncodeDocumentText(Kept,Encoding,false);QVERIFY(Expected.HasValue());
            QVERIFY2(State()["error"].toString().isEmpty(),qPrintable(State()["error"].toString()));QCOMPARE(Read(Path),Expected.Value());
        } else {
            // Either nothing to save (restored text equals the file) or an encoding refusal; the file never changes.
            QCOMPARE(Read(Path),Original.Value());
            if(Before==QStringLiteral("😀"))QCOMPARE(State()["error"].toString(),QString("document-encoding-unrepresentable"));
        }
        QTRY_VERIFY_WITH_TIMEOUT(Window.RequestClose(),15000);
    }
    void markdownQueuedSavePreservesTyping()
    {
        QTemporaryDir Temp;const auto OldConfig=qApp->property("documentViewsConfigDir");qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto RestoreConfig=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",OldConfig);});
        ::AppSettings Settings;Settings.setValue("markdown/editorMode","source");Settings.setValue("markdown/autoPreview",false);Settings.sync();
        const auto Path=Temp.filePath("queued.md");Write(Path,"initial\n");DocumentWorkspaceWidget Window(Temp.filePath("recovery"));
        Window.SetClosePrompt([](const QString&){return int(QMessageBox::Discard);});
        const auto Id=Window.Handle({{"action","open"},{"path",Path}})["documentId"].toString();QVERIFY(!Id.isEmpty());QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(),15000);
        auto* Source=Window.findChild<QTextView*>();QVERIFY(Source);auto* Backend=static_cast<ScintillaQtDirectBackend*>(Source->Backend());
        const auto State=[&]{for(const auto& Value:Window.Snapshot()["documents"].toArray())if(Value.toObject()["documentId"].toString()==Id)return Value.toObject();return QJsonObject{};};
        Backend->Send(SCI_GOTOPOS,Backend->Send(SCI_GETLENGTH));Backend->replace("first\n");
        auto* Pool=QThreadPool::globalInstance();const int Threads=Pool->maxThreadCount();Pool->setMaxThreadCount(1);
        const auto Gate=std::make_shared<QSemaphore>();const auto Entered=std::make_shared<std::atomic_bool>(false);
        auto Blocker=QtConcurrent::run([Gate,Entered]{Entered->store(true);Gate->acquire();});
        const auto RestorePool=qScopeGuard([&]{Gate->release();Blocker.waitForFinished();Pool->setMaxThreadCount(Threads);});QTRY_VERIFY_WITH_TIMEOUT(Entered->load(),15000);
        Window.findChild<QAction*>("saveDocument")->trigger();QVERIFY(State()["saving"].toBool());
        Backend->replace("latest requested\n");const auto Saved=Source->Content();Window.findChild<QAction*>("saveDocument")->trigger();QVERIFY(State()["saveQueued"].toBool());
        Backend->Send(SCI_BEGINUNDOACTION);Backend->replace("unsaved typing\n");Backend->Send(SCI_ENDUNDOACTION);const auto Live=Source->Content();
        const auto Document=Backend->Send(SCI_GETDOCPOINTER),Position=Backend->Send(SCI_GETCURRENTPOS);
        Gate->release();QTRY_VERIFY_WITH_TIMEOUT(!State()["saving"].toBool(),30000);QVERIFY2(State()["error"].toString().isEmpty(),qPrintable(State()["error"].toString()));
        QCOMPARE(Read(Path),Saved.toUtf8());QCOMPARE(Source->Content(),Live);QVERIFY(State()["dirty"].toBool());
        QCOMPARE(Backend->Send(SCI_GETDOCPOINTER),Document);QCOMPARE(Backend->Send(SCI_GETCURRENTPOS),Position);
        Backend->Send(SCI_UNDO);QCOMPARE(Source->Content(),Saved);QVERIFY(!State()["dirty"].toBool());Backend->Send(SCI_REDO);QCOMPARE(Source->Content(),Live);
        Window.Checkpoint();QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(),15000);QTRY_VERIFY_WITH_TIMEOUT(Window.RequestClose(),15000);
    }
    void epubContextHintsFollowCaret()
    {
        QTemporaryDir Temp;const auto Old=qApp->property("epubWorkspaceDirectory");qApp->setProperty("epubWorkspaceDirectory",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("epubWorkspaceDirectory",Old);});
        EpubSourceEditor Editor(workspaceBook(100),Temp.filePath("hints.epub"));Editor.SetRecoveryEnabled(false);
        QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),30000);
        Editor.resize(1100,720);Editor.show();QTest::qWait(100);
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(Editor.SourceView()->Backend());
        const auto Original=Editor.SourceView()->Content().toUtf8();const auto Position=Original.indexOf("</p>");QVERIFY(Position>=0);
        Backend->Send(SCI_GOTOPOS,Position);Backend->replace("<img src=\"missing.png\"/>");Backend->Send(SCI_GOTOPOS,Position+5);
        auto* Fix=Editor.findChild<QAction*>("epubQuickFix");QVERIFY(Fix);
        const auto Reads=[&]{return Editor.Snapshot()["sourceCache"].toObject()["reads"].toInteger();};const auto Before=Reads();
        QTRY_VERIFY_WITH_TIMEOUT(Fix->isEnabled(),5000);QCOMPARE(Reads(),Before);
        // Move twice before a pending analysis completes. Only the final caret's hint applies.
        Backend->Send(SCI_GOTOPOS,Position+6);Backend->Send(SCI_GOTOPOS,Position-1);
        QTRY_VERIFY_WITH_TIMEOUT(!Fix->isEnabled(),5000);QTest::qWait(300);QVERIFY(!Fix->isEnabled());QCOMPARE(Reads(),Before);
        Backend->Send(SCI_GOTOPOS,Position+5);QTRY_VERIFY_WITH_TIMEOUT(Fix->isEnabled(),5000);
        Backend->replace("alt=\"present\" ");QTRY_VERIFY_WITH_TIMEOUT(!Fix->isEnabled(),5000);QTest::qWait(300);QVERIFY(!Fix->isEnabled());QCOMPARE(Reads(),Before);
    }
    void epubIdentityTypingAndSavedUndo()
    {
        QTemporaryDir Temp;
        const auto OldConfig=qApp->property("documentViewsConfigDir"),OldWorkspace=qApp->property("epubWorkspaceDirectory");
        qApp->setProperty("documentViewsConfigDir",Temp.path());qApp->setProperty("epubWorkspaceDirectory",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",OldConfig);qApp->setProperty("epubWorkspaceDirectory",OldWorkspace);});
        EpubSourceEditor Editor(workspaceBook(20000),Temp.filePath("identity.epub"));Editor.SetRecoveryEnabled(false);
        QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),30000);
        Editor.ApplyValidationSettings({{"requireEpubCheck",false}});
        auto* Source=Editor.SourceView();auto* Backend=static_cast<ScintillaQtDirectBackend*>(Source->Backend());
        const auto Original=Source->Content().toUtf8();const auto Position=Original.lastIndexOf("</p>");QVERIFY(Position>=0);
        const auto ReadCount=[&]{return Editor.Snapshot()["sourceCache"].toObject()["reads"].toInteger();};
        const auto Before=ReadCount();Backend->Send(SCI_GOTOPOS,Position);Backend->Send(SCI_BEGINUNDOACTION);
        for(int Index=0;Index<100;++Index){Backend->replace("x");(void)Editor.SessionIdentity();}
        Backend->Send(SCI_ENDUNDOACTION);
        QCOMPARE(ReadCount(),Before);QVERIFY(Editor.IsModified());
        const auto SavedContent="epub:"+Editor.SessionIdentity().toHex();
        auto Encoder=Editor.CaptureSave(Temp.filePath("saved.epub"),false);
        QCOMPARE(ReadCount(),Before);
        Backend->Send(SCI_BEGINUNDOACTION);Backend->replace("newer");Backend->Send(SCI_ENDUNDOACTION);
        auto Work=QtConcurrent::run([Encoder]{return Encoder(hc::storage::OperationContext{});});
        QTRY_VERIFY_WITH_TIMEOUT(Work.isFinished(),30000);QVERIFY(Work.result().HasValue());
        const auto Bytes=Work.result().Value();epub::EditModel Saved;QVERIFY(Saved.Load(Bytes));
        auto Expected=Original;Expected.insert(Position,QByteArray(100,'x'));
        QCOMPARE(Saved.Read(Editor.Snapshot()["current"].toString()),Expected);
        Editor.CommitSaved(Temp.filePath("saved.epub"),SavedContent,QCryptographicHash::hash(Bytes,QCryptographicHash::Sha256));
        QVERIFY(Editor.IsModified());QVERIFY("epub:"+Editor.SessionIdentity().toHex()!=SavedContent);
        Backend->Send(SCI_UNDO);QTRY_VERIFY_WITH_TIMEOUT(!Editor.IsModified(),15000);
        QCOMPARE("epub:"+Editor.SessionIdentity().toHex(),SavedContent);
        Backend->Send(SCI_UNDO);QTRY_VERIFY_WITH_TIMEOUT(Editor.IsModified(),15000);
        Backend->Send(SCI_REDO);QTRY_VERIFY_WITH_TIMEOUT(!Editor.IsModified(),15000);
        // A session ticket can carry the conservative revision identity while the
        // worker proves that undo/redo reached the saved bytes before capture.
        const auto PendingContent="epub:"+Editor.RevisionToken().toHex();
        QVERIFY(PendingContent!="epub:"+Editor.SessionIdentity().toHex());
        auto Again=Editor.CaptureSave(Temp.filePath("again.epub"),true);
        auto SavedAgain=QtConcurrent::run([Again]{return Again(hc::storage::OperationContext{});});
        QTRY_VERIFY_WITH_TIMEOUT(SavedAgain.isFinished(),30000);QVERIFY(SavedAgain.result().HasValue());
        Editor.CommitSaved(Temp.filePath("again.epub"),PendingContent,QCryptographicHash::hash(SavedAgain.result().Value(),QCryptographicHash::Sha256));
        QVERIFY(!Editor.IsModified());QCOMPARE("epub:"+Editor.SessionIdentity().toHex(),PendingContent);
    }
    void epubWorkspaceNativeKeyboard()
    {
        if(!qEnvironmentVariableIsSet("HC_INPUT_EPUB_NATIVE"))QSKIP("Native EPUB VM test is opt-in");
        QVERIFY(qEnvironmentVariableIsSet("HC_INPUT_NATIVE_VM"));
        QTemporaryDir Temp;QVERIFY(Temp.isValid());
        const auto Previous=qApp->property("documentViewsConfigDir"),PreviousWorkspace=qApp->property("epubWorkspaceDirectory");
        qApp->setProperty("documentViewsConfigDir",Temp.path());qApp->setProperty("epubWorkspaceDirectory",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",Previous);qApp->setProperty("epubWorkspaceDirectory",PreviousWorkspace);});
        ::AppSettings Settings;Settings.setValue("epubEditor/requireEpubCheck",false);Settings.sync();
        const auto Path=Temp.filePath("workspace.epub"),Saved=Temp.filePath("saved.epub");
        QVERIFY(QFile::copy(qEnvironmentVariable("HC_INPUT_EPUB"),Path));
        DocumentWorkspaceWidget Window(Temp.filePath("recovery"),false);Window.resize(1200,850);
        Window.SetClosePrompt([](const QString&){return int(QMessageBox::Discard);});
        Window.ConfigureEpub(MakeProductEpubRuntime(qEnvironmentVariable("HC_INPUT_EPUB_RUNTIME",QCoreApplication::applicationDirPath())));
        Window.show();QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Window.winId())));
        const auto Opened=Window.OpenForEpubEdit(Path,{},-1,qEnvironmentVariable("HC_INPUT_EPUB_RESOURCE"));
        const auto Id=Opened["documentId"].toString();QVERIFY(!Id.isEmpty());
        EpubSourceEditor* Editor=nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((Editor=Window.findChild<EpubSourceEditor*>()) && Editor->IsReady(),30000);
        QTRY_COMPARE_WITH_TIMEOUT(Editor->Snapshot()["current"].toString(),qEnvironmentVariable("HC_INPUT_EPUB_RESOURCE"),30000);
        Editor->SetRecoveryEnabled(false);Editor->ApplyValidationSettings({{"requireEpubCheck",false}});
        auto* Pane=Window.findChild<DocumentViewPane*>();QVERIFY(Pane);
        auto* Source=Editor->SourceView();auto* Backend=static_cast<ScintillaQtDirectBackend*>(Source->Backend());
        const auto Original=Source->Content().toUtf8();const int Position=Original.lastIndexOf("</p>");QVERIFY(Position>=0);
        Backend->Send(SCI_SETEMPTYSELECTION,Position);
        const auto Key=[](WORD Code,WORD Modifier=0){INPUT Keys[4]{};int Count=0;
            const auto Add=[&](WORD Value,bool Up){auto& Input=Keys[Count++];Input.type=INPUT_KEYBOARD;Input.ki.wVk=Value;Input.ki.dwFlags=Up?KEYEVENTF_KEYUP:0;};
            if(Modifier)Add(Modifier,false);Add(Code,false);Add(Code,true);if(Modifier)Add(Modifier,true);
            return SendInput(Count,Keys,sizeof(INPUT))==UINT(Count);};
        QTRY_VERIFY_WITH_TIMEOUT(NativeFocusReaches(Backend->widget()),10000);
        for(int Index=0;Index<100;++Index){
            if(Index%20==10){
                QVERIFY(Pane->Execute({{"action","epub.edit.source-visible"},{"visible",false}})["accepted"].toBool());
                QTRY_VERIFY2_WITH_TIMEOUT(Editor->PreviewView() && Editor->PreviewView()->IsLoaded(),qPrintable(QString::fromUtf8(QJsonDocument(Editor->Snapshot()).toJson(QJsonDocument::Compact))),30000);
                QVERIFY(Editor->PreviewView()->FocusInput());
                QVERIFY(Pane->Execute({{"action","epub.edit.source-visible"},{"visible",true}})["accepted"].toBool());
                QTRY_VERIFY_WITH_TIMEOUT(NativeFocusReaches(Backend->widget()),5000);
            }
            if(Index%25==15){QWidget Other;Other.resize(200,100);Other.show();
                QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Other.winId())));
                QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Window.winId())));
                QTRY_VERIFY_WITH_TIMEOUT(NativeFocusReaches(Backend->widget()),5000);}
            if(Index==25)Window.Handle({{"action","saveAs"},{"documentId",Id},{"path",Saved}});
            QVERIFY(Key('X'));QTRY_COMPARE_WITH_TIMEOUT(Backend->Send(SCI_GETLENGTH),qintptr(Original.size()+Index+1),5000);
        }
        QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(),60000);
        QVERIFY(QFileInfo::exists(Saved));QVERIFY(Key('S',VK_CONTROL));
        QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle() && !Editor->IsModified(),60000);
        auto Expected=Original;Expected.insert(Position,QByteArray(100,'x'));
        QCOMPARE(Source->Content().toUtf8(),Expected);
        epub::EditModel Reopened;QVERIFY(Reopened.Load(Read(Saved)));
        QCOMPARE(Reopened.Read(Editor->Snapshot()["current"].toString()),Expected);
        Window.RequestClose();QTRY_VERIFY_WITH_TIMEOUT(Window.Snapshot()["documents"].toArray().isEmpty(),30000);
    }
    void epubInputSerializationBaseline()
    {
        const bool Native = qEnvironmentVariableIsSet("HC_INPUT_EPUB_NATIVE");
        if (Native) QVERIFY(qEnvironmentVariableIsSet("HC_INPUT_NATIVE_VM"));
        const int Samples = Native ? 1000 : 30;
        const auto Path = qEnvironmentVariable("HC_INPUT_EPUB");
        if (Path.isEmpty()) QSKIP("Set HC_INPUT_EPUB to an isolated VM corpus copy");
        QTemporaryDir Temp; QVERIFY(Temp.isValid());
        const auto Previous = qApp->property("documentViewsConfigDir");
        const auto PreviousWorkspace = qApp->property("epubWorkspaceDirectory");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        qApp->setProperty("epubWorkspaceDirectory", Temp.path());
        const auto Restore = qScopeGuard([&] {
            qApp->setProperty("documentViewsConfigDir", Previous);
            qApp->setProperty("epubWorkspaceDirectory", PreviousWorkspace);
        });
        const auto Book = Read(Path); QVERIFY(!Book.isEmpty());
        EpubSourceEditor Editor(Book, Path); Editor.SetRecoveryEnabled(false);
        QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(), 30000);
        const auto Resource = qEnvironmentVariable("HC_INPUT_EPUB_RESOURCE");
        if (!Resource.isEmpty()) QVERIFY(Editor.Execute({{"action", "epub.edit.select"}, {"resource", Resource}})["accepted"].toBool());
        auto* Source = Editor.SourceView(); QVERIFY(Source);
        const int WrapMode = qBound(0, qEnvironmentVariableIntValue("HC_INPUT_WRAP_MODE"), 3);
        Source->SetWordWrapMode(WrapMode);
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Source->Backend());
        if (qEnvironmentVariableIsSet("HC_INPUT_NO_LEXER")) Backend->applyLanguage("None");
        const auto Original = Source->Content().toUtf8();
        const bool Visible = Native || qEnvironmentVariableIsSet("HC_INPUT_VISIBLE");
        if (Visible) { Editor.resize(1100, 720); Editor.show(); QTest::qWait(200); QVERIFY(Source->isVisible()); }
        const auto Position = qEnvironmentVariableIsSet("HC_INPUT_MIDDLE")
            ? Original.indexOf("</p>", Original.size() / 2) : Original.lastIndexOf("</p>");
        QVERIFY2(Position >= 0, "Corpus initial resource must contain a paragraph");
        qInfo() << "baseline-wrap" << Backend->Send(SCI_GETWRAPMODE) << "visible" << Source->isVisible();
        QCOMPARE(Backend->Send(SCI_GETWRAPMODE), qintptr(WrapMode));
        QTimer PreviewProbe;PreviewProbe.setInterval(10);
        connect(&PreviewProbe,&QTimer::timeout,&Editor,[&]{
            for(auto* View:Editor.findChildren<EpubProcessView*>())if(!View->property("inputFailureProbe").toBool()){
                View->setProperty("inputFailureProbe",true);
                connect(View,&EpubProcessView::Failed,&Editor,[View](const QString& Error){qInfo()<<"epub-input-renderer-failure"<<Error<<View->ViewState();});
            }
        });
        const bool Preview = qEnvironmentVariableIsSet("HC_INPUT_EPUB_PREVIEW");
        if (Preview) {
            PreviewProbe.start();
            QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Editor.winId())));Backend->widget()->setFocus();
            Editor.ConfigurePreview(MakeProductEpubRuntime(qEnvironmentVariable("HC_INPUT_EPUB_RUNTIME",QCoreApplication::applicationDirPath())));
            Editor.findChild<QAction*>("epubAutoPreview")->setChecked(true);
            QTRY_VERIFY_WITH_TIMEOUT((Editor.PreviewView() && Editor.PreviewView()->IsLoaded()) || !Editor.Snapshot()["preview"].toObject()["error"].toString().isEmpty(),60000);
            QVERIFY2(Editor.PreviewView() && Editor.PreviewView()->IsLoaded(),qPrintable(Editor.Snapshot()["preview"].toObject()["error"].toString()));
            PreviewProbe.stop();Editor.SetSourceVisible(true); QTest::qWait(200);
        }
        const auto OriginalToken = Editor.Token();
        Backend->Send(SCI_GOTOPOS, Position);
        struct PaintCounter final : QObject {
            ScintillaQtDirectBackend* backend_ = nullptr; qintptr length_ = -1;
            bool eventFilter(QObject*, QEvent* Event) override {
                if (Event->type() == QEvent::Paint) length_ = backend_->Send(SCI_GETLENGTH);
                return false;
            }
        } Paints;
        Paints.backend_ = Backend;
        const auto OriginalLength = Backend->Send(SCI_GETLENGTH);
        if (Native) {
            Backend->scrollArea()->viewport()->installEventFilter(&Paints);
            Backend->Send(SCI_SCROLLCARET);
            QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Editor.winId())));
            Backend->widget()->setFocus(); QTest::qWait(100); QVERIFY(NativeFocusReaches(Backend->widget()));
        }
        QList<qint64> Times; QElapsedTimer Clock;
        QWidget Other; Other.resize(220,120);
        qInfo()<<"epub-geometry-before"<<Source->geometry();
        for(auto* Widget:Editor.findChildren<QWidget*>())if(Widget->objectName()=="epubSourceTabs")qInfo()<<"epub-tabs-before"<<Widget->isVisible()<<Widget->geometry()<<Widget->sizeHint();
        const auto SourceGeometry=Source->geometry();
        const auto LineHeight=Backend->Send(SCI_TEXTHEIGHT,Backend->Send(SCI_LINEFROMPOSITION,Position));
        mrst::scintilla::measureWidthsCallCount() = 0;
        struct SaveResult {QByteArray bytes_,hash_;QString error_;};
        QFutureWatcher<SaveResult> SaveWorker; bool Saving=false; QString SaveError;
        QByteArray SaveContent, SavedExpected, SavedBytes; int Saves=0;
        const auto SavedPath=Temp.filePath("native-saved.epub");
        connect(&SaveWorker,&QFutureWatcherBase::finished,&Editor,[&] {
            const auto Result=SaveWorker.result();Saving=false;
            if(!Result.error_.isEmpty()){SaveError=Result.error_;return;}
            SavedBytes=Result.bytes_;Editor.CommitSaved(SavedPath,SaveContent,Result.hash_);
        });
        const auto FinishSave=qScopeGuard([&]{SaveWorker.waitForFinished();});
        const auto StartSave=[&](int Inserted) {
            if(Saving)return;
            SaveContent="epub:"+Editor.SessionIdentity().toHex();SavedExpected=Original;
            SavedExpected.insert(Position,QByteArray(Inserted,'x'));Saving=true;++Saves;
            auto Encoder=Editor.CaptureSave(SavedPath,true);
            SaveWorker.setFuture(QtConcurrent::run([Encoder,SavedPath] {
                SaveResult Result;const auto Export=Encoder(hc::storage::OperationContext{});
                if(!Export.HasValue()){Result.error_=QString::fromStdString(Export.Failure().code_);return Result;}
                Result.bytes_=Export.Value();Result.hash_=QCryptographicHash::hash(Result.bytes_,QCryptographicHash::Sha256);
                QSaveFile File(SavedPath);
                if(!File.open(QIODevice::WriteOnly)||File.write(Result.bytes_)!=Result.bytes_.size()||!File.commit())Result.error_="native-epub-save-write";
                return Result;
            }));
        };
        const bool SaveDuringInput=qEnvironmentVariableIsSet("HC_INPUT_EPUB_SAVE");
        Editor.ApplyValidationSettings({{"requireEpubCheck",false}});
        Backend->Send(SCI_BEGINUNDOACTION);
        for (int Index = 0; Index < Samples; ++Index) {
            if (Native && Index % 100 == 0) QTest::qWait(250);
            if (Native && Index % 200 == 100) {
                Other.show(); QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Other.winId())));
                QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Editor.winId())));
                Backend->widget()->setFocus(); Other.hide(); QVERIFY(NativeFocusReaches(Backend->widget()));
            }
            if(Preview && Native && Index % 200 == 150) {
                Editor.SetSourceVisible(false);QTest::qWait(100);
                QVERIFY(Editor.PreviewView() && Editor.PreviewView()->FocusInput());QTest::qWait(100);
                Editor.SetSourceVisible(true);
                QTRY_VERIFY_WITH_TIMEOUT(NativeFocusReaches(Backend->widget()),5000);
            }
            if(SaveDuringInput && Index % 200 == 50)StartSave(Index);
            QVERIFY2(SaveError.isEmpty(),qPrintable(SaveError));
            Clock.start(); { hc::startup::Span Trace("input.detail.replace");
                if (Native) {
                    QVERIFY(GetForegroundWindow() == reinterpret_cast<HWND>(Editor.winId()));
                    QVERIFY(NativeFocusReaches(Backend->widget()));
                    INPUT Keys[2]{}; Keys[0].type = Keys[1].type = INPUT_KEYBOARD;
                    Keys[0].ki.wScan = Keys[1].ki.wScan = L'x';
                    Keys[0].ki.dwFlags = KEYEVENTF_UNICODE; Keys[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
                    QCOMPARE(SendInput(2, Keys, sizeof(INPUT)), UINT(2));
                    while (Paints.length_ != OriginalLength + Index + 1 && Clock.elapsed() < 5000) {
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 2); QTest::qWait(1);
                    }
                    QCOMPARE(Paints.length_, OriginalLength + Index + 1);
                } else if (qEnvironmentVariableIsSet("HC_INPUT_NO_LAYOUT")) {
                    const auto At = Backend->Send(SCI_GETCURRENTPOS);
                    Backend->Send(SCI_SETTARGETRANGE, At, At);
                    Backend->Send(SCI_REPLACETARGET, 1, reinterpret_cast<qintptr>("x"));
                    Backend->Send(SCI_SETEMPTYSELECTION, At + 1);
                } else Backend->replace("x");
            } (void)Editor.SessionIdentity();
            Times.append(Clock.nsecsElapsed());
            if (Native) {
                if(Source->geometry()!=SourceGeometry){
                    qInfo()<<"epub-geometry-change index"<<Index<<"window"<<Editor.geometry()<<"source"<<Source->geometry();
                    for(auto* Widget:Editor.findChildren<QWidget*>())if(Widget->isVisible() && (Widget->parentWidget()==&Editor || Widget->objectName().startsWith("epub")))qInfo()<<Widget->objectName()<<Widget->geometry()<<Widget->minimumSizeHint();
                    Editor.grab().save(QDir::currentPath()+"/epub-geometry.png");
                }
                QCOMPARE(Source->geometry(),SourceGeometry);
                QCOMPARE(Backend->Send(SCI_TEXTHEIGHT,Backend->Send(SCI_LINEFROMPOSITION,Backend->Send(SCI_GETCURRENTPOS))),LineHeight);
            }
            if (Visible && !Native) {
                QTest::qWait(Index % 10 == 9 ? 800 : 10);
            }
        }
        Backend->Send(SCI_ENDUNDOACTION);
        if(SaveDuringInput) {
            QTRY_VERIFY_WITH_TIMEOUT(!Saving,60000);QVERIFY2(SaveError.isEmpty(),qPrintable(SaveError));
            StartSave(Samples);QTRY_VERIFY_WITH_TIMEOUT(!Saving,60000);QVERIFY2(SaveError.isEmpty(),qPrintable(SaveError));
            QCOMPARE(Read(SavedPath),SavedBytes);epub::EditModel Reopened;QVERIFY(Reopened.Load(SavedBytes));
            QCOMPARE(Reopened.Read(Editor.Snapshot()["current"].toString()),SavedExpected);
            QTRY_VERIFY_WITH_TIMEOUT(!Editor.IsModified(),15000);QVERIFY(Saves>=2);
            qInfo()<<"native-epub saves"<<Saves<<"preview"<<Preview;
        }
        auto Expected = Original; Expected.insert(Position, QByteArray(Samples, 'x'));
        QCOMPARE(Source->Content().toUtf8(), Expected); QVERIFY(Editor.Token() != OriginalToken);
        Backend->Send(SCI_UNDO);
        QCOMPARE(Source->Content().toUtf8(), Original); QCOMPARE(Editor.Token(), OriginalToken);
        qInfo() << "measure-cache hits" << mrst::scintilla::measuredRunCacheHits() << "cost" << mrst::scintilla::measuredRunCacheCost();
        QVERIFY(WriteInputBaseline(Native ? "native-paint-epub" : "epub", Original.size(), Times,
            Native ? "sendinput-through-qt-paint-nanoseconds" : "synchronous-handler-nanoseconds"));
        std::sort(Times.begin(), Times.end());
        qInfo() << "epub-input-baseline book-bytes" << Book.size() << "resource-bytes" << Original.size()
                << "samples" << Times.size() << "p50-us" << Times[(Samples - 1) / 2] / 1000
                << "max-us" << Times.last() / 1000;
        if (Native) qInfo() << "native-epub-p99-us" << Times[989] / 1000;
        if(Preview){Editor.RequestPreviewClose();QTRY_VERIFY_WITH_TIMEOUT(Editor.IsPreviewClosed(),30000);}
    }
    void inputSerializationBaseline_data()
    {
        QTest::addColumn<QString>("Extension");
        QTest::addColumn<int>("Bytes");
        for (const auto& Extension : {QString("txt"), QString("md"), QString("rst")})
            for (const int Bytes : {16 * 1024, 1024 * 1024, 4 * 1024 * 1024})
                QTest::newRow(qPrintable(Extension + "-" + QString::number(Bytes))) << Extension << Bytes;
    }
    void inputSerializationBaseline()
    {
        // Measure the complete workspace change handler, not CaptureSave after its
        // expensive SessionContent call. This is synchronous handling time, not
        // native key-to-paint latency; no performance threshold hides that distinction.
        QFETCH(QString, Extension); QFETCH(int, Bytes);
        QTemporaryDir Temp; QVERIFY(Temp.isValid());
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        ::AppSettings Settings;
        Settings.setValue("markdown/editorMode", "source");
        Settings.setValue("markdown/autoPreview", false); Settings.sync();
        const auto Path = Temp.filePath("baseline." + Extension);
        QByteArray Original; const QByteArray Line("Heading\n=======\n\nplain text line\n");
        while (Original.size() < Bytes) Original += Line;
        Write(Path, Original);
        DocumentWorkspaceWidget Window(Temp.filePath("recovery"));
        Window.SetClosePrompt([](const QString&) { return int(QMessageBox::Discard); });
        const auto Id = Window.Handle({{"action", "open"}, {"path", Path}})["documentId"].toString();
        QVERIFY(!Id.isEmpty()); QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(), 30000);
        auto* Source = Window.findChild<QTextView*>(); QVERIFY(Source);
        Source->setWordWrap(false);
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Source->Backend());
        QList<qint64> Durations; QElapsedTimer Clock;
        for (int Index = 0; Index < 30; ++Index) {
            Backend->Send(SCI_GOTOPOS, Backend->Send(SCI_GETLENGTH));
            Clock.start(); Backend->replace("x"); Durations.append(Clock.nsecsElapsed());
            if (Index % 10 == 9) QTest::qWait(750); // Fold/recovery/idle callbacks may run.
        }
        QCOMPARE(Source->Content().toUtf8(), Original + QByteArray(30, 'x'));
        QVERIFY(WriteInputBaseline(Extension, Original.size(), Durations));
        std::sort(Durations.begin(), Durations.end());
        qInfo() << "input-baseline" << Extension << "bytes" << Original.size()
                << "samples" << Durations.size() << "handling-p50-us" << Durations[14] / 1000
                << "handling-max-us" << Durations.last() / 1000;
        Window.findChild<QAction*>("saveDocument")->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(), 30000);
        QCOMPARE(Read(Path), Original + QByteArray(30, 'x'));
        QTRY_VERIFY_WITH_TIMEOUT(Window.RequestClose(), 15000);
    }
    void nativeInputDuringIdleFocusAndSave_data()
    {
        QTest::addColumn<QString>("Extension");
        for (const QString Extension : {"txt", "md", "rst"})
            QTest::newRow(qPrintable(Extension)) << Extension;
    }
    void nativeInputDuringIdleFocusAndSave()
    {
        // Opt in on the guest. Never send a key without verifying foreground and focus.
        if (!qEnvironmentVariableIsSet("HC_INPUT_NATIVE_VM")) QSKIP("Native input is enabled only in the isolated VM run");
        QFETCH(QString, Extension);
        QTemporaryDir Temp; QVERIFY(Temp.isValid());
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        ::AppSettings Settings; Settings.setValue("markdown/editorMode", "source");
        Settings.setValue("markdown/autoPreview", false); Settings.sync();
        const auto Path = Temp.filePath("native." + Extension);
        QByteArray Original;
        while (Original.size() < 4 * 1024 * 1024) Original += "Heading\n=======\n\nplain text line\n";
        Write(Path, Original);
        DocumentWorkspaceWidget Window(Temp.filePath("recovery")); Window.resize(900, 650); Window.show();
        Window.SetClosePrompt([](const QString&) { return int(QMessageBox::Discard); });
        QVERIFY(!Window.Handle({{"action", "open"}, {"path", Path}})["documentId"].toString().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(), 30000);
        auto* Source = Window.findChild<QTextView*>(); QVERIFY(Source); Source->setWordWrap(false);
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Source->Backend());
        auto* Input = Backend->widget(); QVERIFY(Input);
        auto* Area = qobject_cast<QAbstractScrollArea*>(Input); QVERIFY(Area);
        struct PaintCounter final : QObject {
            ScintillaQtDirectBackend* backend_ = nullptr;
            qintptr paintedLength_ = -1;
            bool eventFilter(QObject*, QEvent* Event) override {
                if (Event->type() == QEvent::Paint) paintedLength_ = backend_->Send(SCI_GETLENGTH);
                return false;
            }
        } Paints;
        Paints.backend_ = Backend;
        Area->viewport()->installEventFilter(&Paints);
        Backend->Send(SCI_GOTOPOS, Backend->Send(SCI_GETLENGTH)); Backend->Send(SCI_SCROLLCARET);
        QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Window.winId())));
        Input->setFocus(); QTest::qWait(100); QVERIFY(NativeFocusReaches(Input));
        const auto Geometry = Source->geometry();
        const auto LineHeight = Backend->Send(SCI_TEXTHEIGHT, Backend->Send(SCI_LINEFROMPOSITION, Backend->Send(SCI_GETCURRENTPOS)));
        QList<qint64> Durations; QElapsedTimer Clock;
        QWidget Other; Other.resize(200, 100);
        for (int Index = 0; Index < 1000; ++Index) {
            if (Index % 100 == 0) QTest::qWait(250);
            if (Index % 200 == 100) {
                Other.show(); QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Other.winId())));
                QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Window.winId())));
                Input->setFocus(); QVERIFY(NativeFocusReaches(Input)); Other.hide();
            }
            if (Index % 100 == 50) Window.findChild<QAction*>("saveDocument")->trigger();
            QVERIFY(GetForegroundWindow() == reinterpret_cast<HWND>(Window.winId()));
            QVERIFY(NativeFocusReaches(Input));
            INPUT Keys[2]{}; Keys[0].type = Keys[1].type = INPUT_KEYBOARD;
            Keys[0].ki.wScan = Keys[1].ki.wScan = L'x';
            Keys[0].ki.dwFlags = KEYEVENTF_UNICODE; Keys[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            Clock.start(); QCOMPARE(SendInput(2, Keys, sizeof(INPUT)), UINT(2));
            while ((Backend->Send(SCI_GETLENGTH) != Original.size() + Index + 1 || Paints.paintedLength_ != Original.size() + Index + 1)
                && Clock.elapsed() < 5000) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 2); QTest::qWait(1);
            }
            Durations.append(Clock.nsecsElapsed());
            QCOMPARE(Backend->Send(SCI_GETLENGTH), Original.size() + Index + 1);
            QCOMPARE(Paints.paintedLength_, Original.size() + Index + 1);
            QCOMPARE(Source->geometry(), Geometry);
            QCOMPARE(Backend->Send(SCI_TEXTHEIGHT, Backend->Send(SCI_LINEFROMPOSITION, Backend->Send(SCI_GETCURRENTPOS))), LineHeight);
        }
        QVERIFY(WriteInputBaseline("native-paint-" + Extension, Original.size(), Durations, "sendinput-through-qt-paint-nanoseconds"));
        std::sort(Durations.begin(), Durations.end());
        qInfo() << "native-input-paint" << Extension << "samples" << Durations.size()
            << "p50-us" << Durations[499] / 1000 << "p99-us" << Durations[989] / 1000 << "max-us" << Durations.last() / 1000;
        Window.findChild<QAction*>("saveDocument")->trigger(); QTRY_VERIFY_WITH_TIMEOUT(Window.IsIdle(), 30000);
        QCOMPARE(Read(Path), Original + QByteArray(1000, 'x'));
        QTRY_VERIFY_WITH_TIMEOUT(Window.RequestClose(), 15000);
    }
    void markdownLargeSaveCapture()
    {
        QTemporaryDir Temp;const auto OldConfig=qApp->property("documentViewsConfigDir");qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",OldConfig);});
        ::AppSettings Settings;Settings.setValue("markdown/editorMode","source");Settings.setValue("markdown/autoPreview",false);Settings.sync();
        TextInput Input;Input.path_=Temp.filePath("large.md");Input.text_=QStringLiteral("Markdown line 가😀 text\n").repeated(160000);Input.bytes_=Input.text_.toUtf8();Input.encoding_="UTF-8";Input.eol_="LF";
        DocumentViewPane Pane;QVERIFY(Pane.Load(Input,true,true));QVERIFY(Pane.IsMarkdown());
        auto* Source=Pane.findChild<QTextView*>();QVERIFY(Source);Source->setWordWrap(false);
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(Source->Backend());Backend->Send(SCI_GOTOPOS,Backend->Send(SCI_GETLENGTH));Backend->replace("changed");
        const auto Frozen=Pane.SessionContent();const auto Document=Backend->Send(SCI_GETDOCPOINTER),Position=Backend->Send(SCI_GETCURRENTPOS);
        QElapsedTimer Clock;Clock.start();auto Encoder=Pane.CaptureSave(Input.path_,false,Frozen);const auto CaptureMs=Clock.elapsed();
        auto Work=QtConcurrent::run([Encoder]{return Encoder(hc::storage::OperationContext{});});QTRY_VERIFY_WITH_TIMEOUT(Work.isFinished(),15000);
        QVERIFY(Work.result().HasValue());QCOMPARE(Work.result().Value(),Frozen);
        const auto Hash=QCryptographicHash::hash(Frozen,QCryptographicHash::Sha256);Clock.restart();Pane.CommitSaved(Input.path_,Frozen,Frozen,Hash,true);const auto CompletionMs=Clock.elapsed();
        QCOMPARE(Backend->Send(SCI_GETDOCPOINTER),Document);QCOMPARE(Backend->Send(SCI_GETCURRENTPOS),Position);QVERIFY(Backend->Send(SCI_CANUNDO));QVERIFY(!Source->isModified());
        qInfo()<<"Markdown large-source save: sourceBytes="<<Frozen.size()<<" captureMs="<<CaptureMs<<" completionMs="<<CompletionMs;
    }
    void epubSourceScrollRequestValidation()
    {
        // The editor and the sandboxed preview helper accept the same request shape: the five
        // required fields, and optionally a screen offset and a bounded source-map anchor.
        using hc::document::epub::ValidSourceScrollRequest;
        const QJsonObject Base{{"chapter",2},{"line",14.5},{"ratio",.4},{"end",false},{"serial",9}};
        const QJsonObject Anchor{{"path",QJsonArray{1,0,3}},{"child",2},{"offset",17}};
        QVERIFY(ValidSourceScrollRequest(Base));
        auto Full=Base;Full["viewOffset"]=240.5;Full["anchor"]=Anchor;QVERIFY(ValidSourceScrollRequest(Full));
        auto Offset=Base;Offset["viewOffset"]=-12;QVERIFY(ValidSourceScrollRequest(Offset));
        const auto Rejected=[&](const QString& Key,const QJsonValue& Value){auto Request=Full;Request[Key]=Value;return !ValidSourceScrollRequest(Request);};
        QVERIFY(Rejected("viewOffset","240"));QVERIFY(Rejected("viewOffset",1e9));QVERIFY(Rejected("anchor",QJsonArray{}));QVERIFY(Rejected("line",0.5));QVERIFY(Rejected("ratio",1.5));
        auto Extra=Full;Extra["reveal"]="none";QVERIFY(!ValidSourceScrollRequest(Extra));
        for(const auto& Bad:{QJsonObject{{"path",QJsonArray{1,-1}},{"child",0},{"offset",0}},QJsonObject{{"path",QJsonArray{1.5}},{"child",0},{"offset",0}},
                             QJsonObject{{"path",QJsonArray{}},{"child",-2},{"offset",0}},QJsonObject{{"path",QJsonArray{}},{"child",0},{"offset",3*1024*1024}},
                             QJsonObject{{"path",QJsonArray{}},{"child",0}},QJsonObject{{"path",QJsonArray{}},{"child",0},{"offset",0},{"extra",1}}})
            QVERIFY2(Rejected("anchor",Bad),qPrintable(QString::fromUtf8(QJsonDocument(Bad).toJson(QJsonDocument::Compact))));
        QJsonArray Deep;for(int I=0;I<129;++I)Deep.append(0);QVERIFY(Rejected("anchor",QJsonObject{{"path",Deep},{"child",0},{"offset",0}}));
    }
    void epubSourceBomPositionsUseDecodedText()
    {
        // Positions shared with search, drafts and sessions are UTF-16 units of the
        // decoded text. Qt drops a leading BOM when decoding; the buffer keeps it.
        QCOMPARE(QString::fromUtf8(QByteArray("\xef\xbb\xbf" "a")).size(),qsizetype(1));
        QTemporaryDir Temp;const auto OldWorkspace=qApp->property("epubWorkspaceDirectory"),OldConfig=qApp->property("documentViewsConfigDir");
        qApp->setProperty("epubWorkspaceDirectory",Temp.path());qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("epubWorkspaceDirectory",OldWorkspace);qApp->setProperty("documentViewsConfigDir",OldConfig);});
        const auto Bytes=workspaceBook(100,true);QVERIFY(!Bytes.isEmpty());
        const auto Path=Temp.filePath("bom.epub"),Json=Temp.filePath("HyperEditor.epub-workspace.json");Write(Path,Bytes);
        const auto Raw=[](ScintillaQtDirectBackend* Backend){const auto Length=Backend->Send(SCI_GETLENGTH);QByteArray Text(Length+1,Qt::Uninitialized);
            Backend->Send(SCI_GETTEXT,quintptr(Length+1),reinterpret_cast<qintptr>(Text.data()));Text.resize(Length);return Text;};
        const QByteArray Needle("workspace paragraph 7 ");qintptr Caret=-1;
        {
            EpubSourceEditor Editor(Bytes,Path);Editor.SetRecoveryEnabled(false);QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),15000);
            auto* Backend=static_cast<ScintillaQtDirectBackend*>(Editor.SourceView()->Backend());const auto Source=Raw(Backend);
            QVERIFY(Source.startsWith("\xef\xbb\xbf"));const auto Text=QString::fromUtf8(Source);
            const auto At=Source.indexOf(Needle);QVERIFY(At>0);Backend->Send(SCI_SETSEL,At,At+Needle.size());
            auto State=Editor.Execute({{"action","epub.edit.source-state"}});
            QCOMPARE(Text.mid(State["anchor"].toInt(),State["position"].toInt()-State["anchor"].toInt()),QString::fromUtf8(Needle));
            for(const qintptr Inside:{0,1,3}){Backend->Send(SCI_GOTOPOS,Inside);QCOMPARE(Editor.Execute({{"action","epub.edit.source-state"}})["position"].toInt(),0);}
            // A search result is an offset into the decoded text.
            const auto Hit=Text.indexOf("workspace paragraph 9 ");QVERIFY(Hit>0);
            Editor.SelectSearchRange(Editor.Snapshot()["current"].toString(),Hit,22);QCOMPARE(Editor.SourceView()->Backend()->selectedText(),QString("workspace paragraph 9 "));
            Caret=At+Needle.size();Backend->Send(SCI_GOTOPOS,Caret);
            QTest::qWait(850);QTRY_VERIFY_WITH_TIMEOUT(!Editor.Snapshot()["workspaceSaving"].toBool(),5000);
        }
        const auto Reopen=[&]{
            EpubSourceEditor Editor(Bytes,Path);Editor.SetRecoveryEnabled(false);
            if(!QTest::qWaitFor([&]{return Editor.IsReady();},15000))return qintptr(-2);
            const auto Position=static_cast<ScintillaQtDirectBackend*>(Editor.SourceView()->Backend())->Send(SCI_GETCURRENTPOS);
            // Let the restored position's session write finish before the file is read or edited.
            QTest::qWait(850);if(!QTest::qWaitFor([&]{return !Editor.Snapshot()["workspaceSaving"].toBool();},5000))return qintptr(-3);
            return Position;
        };
        QCOMPARE(Reopen(),Caret);
        // A session written before positionUnits counted the BOM as one unit.
        auto Root=QJsonDocument::fromJson(Read(Json)).object();auto Documents=Root["documents"].toObject();QCOMPARE(Documents.size(),1);
        auto Document=Documents.begin()->toObject();QCOMPARE(Document["positionUnits"].toString(),QString("text"));Document.remove("positionUnits");
        auto Tabs=Document["tabs"].toArray();auto Tab=Tabs[0].toObject();Tab["position"]=Tab["position"].toInt()+1;Tab["anchor"]=Tab["anchor"].toInt()+1;Tabs[0]=Tab;
        Document["tabs"]=Tabs;Documents[Documents.begin().key()]=Document;Root["documents"]=Documents;Write(Json,QJsonDocument(Root).toJson());
        QCOMPARE(Reopen(),Caret);
    }
    void epubWorkspaceRestoresTopAcrossWidth()
    {
        // The saved top is a document line and wrapped row, so a narrower window that
        // wraps every line into more rows still opens at the same text.
        QTemporaryDir Temp;const auto OldWorkspace=qApp->property("epubWorkspaceDirectory"),OldConfig=qApp->property("documentViewsConfigDir");
        qApp->setProperty("epubWorkspaceDirectory",Temp.path());qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("epubWorkspaceDirectory",OldWorkspace);qApp->setProperty("documentViewsConfigDir",OldConfig);});
        const auto Bytes=workspaceBook(120,false,12);QVERIFY(!Bytes.isEmpty());const auto Path=Temp.filePath("wide.epub");Write(Path,Bytes);
        const auto TopLine=[](ScintillaQtDirectBackend* Backend){return int(Backend->Send(SCI_DOCLINEFROMVISIBLE,quintptr(Backend->Send(SCI_GETFIRSTVISIBLELINE))));};
        int Line=-1;
        {
            EpubSourceEditor Editor(Bytes,Path);Editor.SetRecoveryEnabled(false);Editor.resize(850,650);Editor.show();QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),15000);
            Editor.SourceView()->setWordWrap(true);QTest::qWait(300);
            auto* Backend=static_cast<ScintillaQtDirectBackend*>(Editor.SourceView()->Backend());const auto Text=Editor.SourceView()->Content();
            Line=int(Backend->Send(SCI_LINEFROMPOSITION,quintptr(Text.left(Text.indexOf("workspace paragraph 60 ")).toUtf8().size())));
            QVERIFY(Line>60);QVERIFY(Backend->Send(SCI_WRAPCOUNT,quintptr(Line))>=2);
            // Rows above are wrapped too: a display row number would point at an earlier line elsewhere.
            QVERIFY(Backend->Send(SCI_VISIBLEFROMDOCLINE,quintptr(Line))>Line+30);
            Backend->Send(SCI_SCROLLVERTICAL,quintptr(Line),1);QTest::qWait(100);QCOMPARE(TopLine(Backend),Line);
            Backend->Send(SCI_SETEMPTYSELECTION,quintptr(Backend->Send(SCI_GETLINEENDPOSITION,quintptr(Line))));QTest::qWait(100);QCOMPARE(TopLine(Backend),Line);
            QTest::qWait(850);QTRY_VERIFY_WITH_TIMEOUT(!Editor.Snapshot()["workspaceSaving"].toBool(),5000);
        }
        {
            EpubSourceEditor Editor(Bytes,Path);Editor.SetRecoveryEnabled(false);Editor.resize(600,650);Editor.show();QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),15000);
            QVERIFY(Editor.SourceView()->isWordWrapEnabled());auto* Backend=static_cast<ScintillaQtDirectBackend*>(Editor.SourceView()->Backend());
            QTRY_COMPARE_WITH_TIMEOUT(TopLine(Backend),Line,3000);
            // Idle wrapping of the rows above must not move the restored top.
            QTest::qWait(800);QCOMPARE(TopLine(Backend),Line);
            QTest::qWait(850);QTRY_VERIFY_WITH_TIMEOUT(!Editor.Snapshot()["workspaceSaving"].toBool(),5000);
        }
    }
    void epubResourceSwitchKeepsUiResponsive()
    {
        // Restoring a resource's top must not wrap the whole buffer on the UI thread.
        QTemporaryDir Temp;const auto OldWorkspace=qApp->property("epubWorkspaceDirectory"),OldConfig=qApp->property("documentViewsConfigDir");
        qApp->setProperty("epubWorkspaceDirectory",Temp.path());qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("epubWorkspaceDirectory",OldWorkspace);qApp->setProperty("documentViewsConfigDir",OldConfig);});
        const auto Bytes=workspaceBook(5000,false,12);QVERIFY(!Bytes.isEmpty());const auto Path=Temp.filePath("large-wrapped.epub");Write(Path,Bytes);
        EpubSourceEditor Editor(Bytes,Path);Editor.SetRecoveryEnabled(false);Editor.resize(850,650);Editor.show();QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),30000);
        Editor.SourceView()->setWordWrap(true);QTest::qWait(300);
        const auto First=Editor.Snapshot()["current"].toString(),Second=First.endsWith("one.xhtml")?QString("EPUB/two.xhtml"):QString("EPUB/one.xhtml");
        QVERIFY(Editor.Execute({{"action","epub.edit.select"},{"resource",Second}})["accepted"].toBool());QTest::qWait(300);
        QElapsedTimer Clock;Clock.start();qint64 Previous=0,LargestGap=0;
        QTimer Heartbeat;Heartbeat.setInterval(5);connect(&Heartbeat,&QTimer::timeout,[&]{const auto Now=Clock.elapsed();LargestGap=qMax(LargestGap,Now-Previous);Previous=Now;});Heartbeat.start();
        for(int Round=0;Round<4;++Round){
            QVERIFY(Editor.Execute({{"action","epub.edit.select"},{"resource",Round%2?Second:First}})["accepted"].toBool());QTest::qWait(150);
        }
        Heartbeat.stop();
        const double Scale=qEnvironmentVariableIsSet("HC_PERF_THRESHOLD_SCALE")?qEnvironmentVariable("HC_PERF_THRESHOLD_SCALE").toDouble():1.0;
        qInfo()<<"EPUB wrapped resource switch: sourceBytes="<<Bytes.size()<<" maximumUiGapMs="<<LargestGap;
        QVERIFY2(LargestGap<qint64(250*Scale),qPrintable(QString("UI gap %1 ms").arg(LargestGap)));
        QTest::qWait(850);QTRY_VERIFY_WITH_TIMEOUT(!Editor.Snapshot()["workspaceSaving"].toBool(),5000);
    }
    void epubSourcePositionCacheKeepsUnicodeOffsets()
    {
        QTemporaryDir Temp;const auto OldWorkspace=qApp->property("epubWorkspaceDirectory"),OldConfig=qApp->property("documentViewsConfigDir");
        qApp->setProperty("epubWorkspaceDirectory",Temp.path());qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("epubWorkspaceDirectory",OldWorkspace);qApp->setProperty("documentViewsConfigDir",OldConfig);});
        const auto Bytes=workspaceBook();const auto Path=Temp.filePath("unicode.epub");Write(Path,Bytes);
        EpubSourceEditor Editor(Bytes,Path);Editor.SetRecoveryEnabled(false);QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),15000);
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(Editor.SourceView()->Backend());
        const auto Text=QStringLiteral("<html><head><title>위치</title></head><body><p>가😀é 끝</p></body></html>").toUtf8();Backend->SetTextUtf8(Text);
        const auto Emoji=Text.indexOf(QStringLiteral("😀").toUtf8());QVERIFY(Emoji>0);
        const auto Check=[&]{const auto Source=Editor.SourceView()->Content().toUtf8();const auto State=Editor.Execute({{"action","epub.edit.source-state"}});
            return State["position"].toInt()==QString::fromUtf8(Source.first(Backend->Send(SCI_GETCURRENTPOS))).size()
                && State["anchor"].toInt()==QString::fromUtf8(Source.first(Backend->Send(SCI_GETANCHOR))).size();};
        for(const qintptr Position:{qintptr(Emoji),qintptr(Emoji+4),qintptr(Text.size()),qintptr(Emoji+4),qintptr(Emoji),qintptr(0)}){
            Backend->Send(SCI_SETSEL,Emoji,Position);QVERIFY(Check());QVERIFY(Check());
        }
        Backend->Send(SCI_GOTOPOS,Emoji);Backend->replace(QStringLiteral("한😀"));QVERIFY(Check());
        Backend->Send(SCI_UNDO);QVERIFY(Check());Backend->Send(SCI_REDO);QVERIFY(Check());
        const auto Resource=Editor.Snapshot()["current"].toString();QVERIFY(Editor.Execute({{"action","epub.edit.select"},{"resource","EPUB/two.xhtml"}})["accepted"].toBool());
        Backend->Send(SCI_GOTOPOS,Backend->Send(SCI_GETLENGTH));QVERIFY(Check());
        QVERIFY(Editor.Execute({{"action","epub.edit.select"},{"resource",Resource}})["accepted"].toBool());QVERIFY(Check());
        QTest::qWait(850);QTRY_VERIFY_WITH_TIMEOUT(!Editor.Snapshot()["workspaceSaving"].toBool(),5000);
    }
    void epubWorkspaceLargeSourceCapture()
    {
        const auto Bytes=workspaceBook(30000);QVERIFY(!Bytes.isEmpty());QTemporaryDir Temp;
        const auto OldWorkspace=qApp->property("epubWorkspaceDirectory"),OldConfig=qApp->property("documentViewsConfigDir");
        qApp->setProperty("epubWorkspaceDirectory",Temp.path());qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("epubWorkspaceDirectory",OldWorkspace);qApp->setProperty("documentViewsConfigDir",OldConfig);});
        const auto Path=Temp.filePath("large.epub"),Json=Temp.filePath("HyperEditor.epub-workspace.json");Write(Path,Bytes);
        EpubSourceEditor Editor(Bytes,Path);Editor.SetRecoveryEnabled(false);
        QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),30000);Editor.SourceView()->setWordWrap(false);
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(Editor.SourceView()->Backend());
        QTest::qWait(1100);QTRY_VERIFY_WITH_TIMEOUT(!Editor.Snapshot()["workspaceSaving"].toBool(),5000);
        const auto Position=Backend->Send(SCI_GETLENGTH)-15;Backend->Send(SCI_GOTOPOS,Position);
        QElapsedTimer Clock;Clock.start();qint64 Previous=0,LargestGap=0;
        QTimer Heartbeat;Heartbeat.setInterval(5);connect(&Heartbeat,&QTimer::timeout,[&]{const auto Now=Clock.elapsed();LargestGap=qMax(LargestGap,Now-Previous);Previous=Now;});Heartbeat.start();
        QTest::qWait(1100);Heartbeat.stop();QTRY_VERIFY_WITH_TIMEOUT(!Editor.Snapshot()["workspaceSaving"].toBool(),5000);
        const auto Root=QJsonDocument::fromJson(Read(Json)).object(),Documents=Root["documents"].toObject();
        const auto Key=QDir::fromNativeSeparators(QFileInfo(Path).canonicalFilePath()).toCaseFolded();
        const auto Tab=Documents[Key].toObject()["tabs"].toArray().first().toObject();
        const auto Source=Editor.SourceView()->Content().toUtf8();
        QCOMPARE(Tab["position"].toInt(),QString::fromUtf8(Source.first(Position)).size());
        QCOMPARE(Tab["anchor"].toInt(),Tab["position"].toInt());
        qInfo()<<"EPUB large-source session capture: sourceBytes="<<Source.size()<<" maximumUiGapMs="<<LargestGap;
        // Loose bounds for slow machines; HC_PERF_THRESHOLD_SCALE widens them further.
        const double Scale=qEnvironmentVariableIsSet("HC_PERF_THRESHOLD_SCALE")?qEnvironmentVariable("HC_PERF_THRESHOLD_SCALE").toDouble():1.0;
        QVERIFY2(LargestGap<qint64(250*Scale),qPrintable(QString("session capture paused the UI for %1 ms").arg(LargestGap)));
        Editor.SetRecoveryEnabled(true);Backend->Send(SCI_GOTOPOS,Source.lastIndexOf(" text</p>")+5);Backend->replace(QStringLiteral("😀"));
        const auto Cursor=Backend->Send(SCI_GETCURRENTPOS);Clock.restart();Editor.Checkpoint();const auto DraftCaptureMs=Clock.elapsed();
        QTRY_VERIFY2_WITH_TIMEOUT(Editor.Snapshot()["recoverySaved"].toBool(),qPrintable(Editor.Snapshot()["recoveryError"].toString()),15000);
        const auto Recovery=epub::DraftStore::Read(Editor.RecoveryDirectory(),Editor.Snapshot()["recoveryPath"].toString());QVERIFY2(Recovery,qPrintable(Recovery.error_));
        const auto Live=Editor.SourceView()->Content().toUtf8();QCOMPARE(Recovery.snapshot_.cursor_,QString::fromUtf8(Live.first(Cursor)).size());
        qInfo()<<"EPUB large-source recovery captureMs="<<DraftCaptureMs;
        QVERIFY2(DraftCaptureMs<qint64(50*Scale),qPrintable(QString("draft capture took %1 ms").arg(DraftCaptureMs)));
        QTest::qWait(850);QTRY_VERIFY_WITH_TIMEOUT(!Editor.Snapshot()["workspaceSaving"].toBool(),5000);
    }
    void epubSaveCaptureSettingsInWorker()
    {
        const auto Bytes=workspaceBook();QTemporaryDir Temp;
        const auto OldWorkspace=qApp->property("epubWorkspaceDirectory"),OldConfig=qApp->property("documentViewsConfigDir");
        qApp->setProperty("epubWorkspaceDirectory",Temp.path());qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("epubWorkspaceDirectory",OldWorkspace);qApp->setProperty("documentViewsConfigDir",OldConfig);});
        const auto Path=Temp.filePath("book.epub");Write(Path,Bytes);
        EpubSourceEditor Editor(Bytes,Path);Editor.SetRecoveryEnabled(false);QTRY_VERIFY_WITH_TIMEOUT(Editor.IsReady(),15000);
        QJsonObject Root{{"schemaVersion",2},{"documentViews",QJsonObject{{"epubEditor",QJsonObject{{"requireEpubCheck",true},{"javaPath",Temp.filePath("missing-java.exe")},{"epubcheckJar",Temp.filePath("missing.jar")}}}}},{"padding",QString(6*1024*1024,QChar('x'))}};
        Write(UnifiedConfig::FileName(Temp.path()),QJsonDocument(Root).toJson(QJsonDocument::Compact));
        QSignalSpy State(&Editor,&EpubSourceEditor::StateChanged);QElapsedTimer Clock;Clock.start();
        auto Encoder=Editor.CaptureSave(Path,true);const auto CaptureMs=Clock.elapsed();
        qInfo()<<"EPUB save capture with large settings: captureMs="<<CaptureMs<<" synchronousStateChanges="<<State.count();
        QCOMPARE(State.count(),0);
        auto Work=QtConcurrent::run([Encoder]{return Encoder(hc::storage::OperationContext{});});
        QTRY_VERIFY_WITH_TIMEOUT(Work.isFinished(),15000);const auto Result=Work.result();
        QVERIFY(!Result.HasValue());QCOMPARE(Result.Failure().code_,std::string("epubcheck-configure-java-and-epubcheck"));
        // A settings change after capture is also read by the encoder's worker.
        auto Other=Editor.CaptureSave(Path,true);Root["documentViews"]=QJsonObject{{"epubEditor",QJsonObject{{"requireEpubCheck",false}}}};
        Write(UnifiedConfig::FileName(Temp.path()),QJsonDocument(Root).toJson(QJsonDocument::Compact));
        auto Allowed=QtConcurrent::run([Other]{return Other(hc::storage::OperationContext{});});
        QTRY_VERIFY_WITH_TIMEOUT(Allowed.isFinished(),15000);QVERIFY(Allowed.result().HasValue());
        // The editor's verdict policy follows the file once a save completes or fails,
        // read off the GUI thread; capture itself still emits nothing.
        const auto Required=[&]{return Editor.Snapshot()["standardValidation"].toObject()["required"].toBool();};
        const auto Hash=QCryptographicHash::hash(Bytes,QCryptographicHash::Sha256),Content="epub:"+Editor.Token().toHex();
        Editor.CommitSaved(Path,Content,Hash);QTRY_VERIFY_WITH_TIMEOUT(!Required(),5000);
        Root["documentViews"]=QJsonObject{{"epubEditor",QJsonObject{{"requireEpubCheck",true}}}};
        Write(UnifiedConfig::FileName(Temp.path()),QJsonDocument(Root).toJson(QJsonDocument::Compact));
        Editor.ReportSaveFailure(Content,"test-failure");QTRY_VERIFY_WITH_TIMEOUT(Required(),5000);
    }
    void epubWorkspaceLockRetryKeepsFinalSnapshot()
    {
        // A held session lock delays the write; the batch, including a closed editor's
        // final position and a Save As predecessor, is retried rather than dropped.
        const auto Bytes=workspaceBook();QVERIFY(!Bytes.isEmpty());QTemporaryDir Temp;QVERIFY(Temp.isValid());
        const auto OldWorkspace=qApp->property("epubWorkspaceDirectory"),OldConfig=qApp->property("documentViewsConfigDir"),OldLock=qApp->property("epubWorkspaceLockTimeoutMs");
        qApp->setProperty("epubWorkspaceDirectory",QVariant{});qApp->setProperty("documentViewsConfigDir",Temp.path());qApp->setProperty("epubWorkspaceLockTimeoutMs",400);
        const auto Restore=qScopeGuard([&]{qApp->setProperty("epubWorkspaceDirectory",OldWorkspace);qApp->setProperty("documentViewsConfigDir",OldConfig);qApp->setProperty("epubWorkspaceLockTimeoutMs",OldLock);});
        const auto Path=Temp.filePath("book.epub"),SavedAs=Temp.filePath("saved-as.epub"),Json=Temp.filePath("HyperEditor.epub-workspace.json");
        Write(Path,Bytes);Write(SavedAs,Bytes);
        auto Editor=std::make_unique<EpubSourceEditor>(Bytes,Path);Editor->SetRecoveryEnabled(false);QTRY_VERIFY_WITH_TIMEOUT(Editor->IsReady(),15000);
        QTest::qWait(850);QTRY_VERIFY_WITH_TIMEOUT(!Editor->Snapshot()["workspaceSaving"].toBool(),5000);
        QLockFile Lock(Json+".lock");QVERIFY(Lock.tryLock(0));
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(Editor->SourceView()->Backend());Backend->Send(SCI_GOTOPOS,40);
        Editor->CommitSaved(SavedAs,"epub:"+Editor->Token().toHex(),QCryptographicHash::hash(Bytes,QCryptographicHash::Sha256));
        Backend->Send(SCI_GOTOPOS,77);Editor.reset();
        // The first attempt times out at 400 ms with the lock still held.
        QTest::qWait(550);Lock.unlock();
        EpubSourceEditor Reopened(Bytes,SavedAs);Reopened.SetRecoveryEnabled(false);QTRY_VERIFY_WITH_TIMEOUT(Reopened.IsReady(),15000);
        QCOMPARE(static_cast<ScintillaQtDirectBackend*>(Reopened.SourceView()->Backend())->Send(SCI_GETCURRENTPOS),qintptr(77));
        const auto Documents=QJsonDocument::fromJson(Read(Json)).object()["documents"].toObject();
        const auto OldKey=QDir::fromNativeSeparators(QFileInfo(Path).canonicalFilePath()).toCaseFolded();
        QCOMPARE(Documents[OldKey].toObject()["tabs"].toArray().first().toObject()["position"].toInt(),40);
        QTest::qWait(850);QTRY_VERIFY_WITH_TIMEOUT(!Reopened.Snapshot()["workspaceSaving"].toBool(),5000);
    }
    void epubWorkspaceInputDuringSave()
    {
        const auto Bytes=workspaceBook();QVERIFY(!Bytes.isEmpty());QTemporaryDir Temp;QVERIFY(Temp.isValid());
        const auto OldWorkspace=qApp->property("epubWorkspaceDirectory"),OldConfig=qApp->property("documentViewsConfigDir");
        qApp->setProperty("epubWorkspaceDirectory",QVariant{});qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("epubWorkspaceDirectory",OldWorkspace);qApp->setProperty("documentViewsConfigDir",OldConfig);});
        const auto Path=Temp.filePath("book.epub"),Other=Temp.filePath("other.epub"),SavedAs=Temp.filePath("saved-as.epub");
        const auto Json=Temp.filePath("HyperEditor.epub-workspace.json");Write(Path,Bytes);Write(Other,Bytes);Write(SavedAs,Bytes);
        auto Editor=std::make_unique<EpubSourceEditor>(Bytes,Path);Editor->SetRecoveryEnabled(false);Editor->resize(850,650);Editor->show();
        EpubSourceEditor OtherEditor(Bytes,Other);OtherEditor.SetRecoveryEnabled(false);
        QTRY_VERIFY_WITH_TIMEOUT(Editor->IsReady() && OtherEditor.IsReady(),15000);
        QCOMPARE(Editor->Snapshot()["workspaceFile"].toString(),Json);
        QTRY_COMPARE_WITH_TIMEOUT(QJsonDocument::fromJson(Read(Json)).object()["documents"].toObject().size(),2,5000);
        QTRY_VERIFY(!Editor->Snapshot()["workspaceSaving"].toBool() && !OtherEditor.Snapshot()["workspaceSaving"].toBool());
        QLockFile Lock(Json+".lock");QVERIFY(Lock.tryLock(0));
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(Editor->SourceView()->Backend());Backend->Send(SCI_GOTOPOS,10);
        QTRY_VERIFY_WITH_TIMEOUT(Editor->Snapshot()["workspaceSaving"].toBool(),2500);
        int Ticks=0;QTimer Heartbeat;Heartbeat.setInterval(10);connect(&Heartbeat,&QTimer::timeout,[&]{++Ticks;});Heartbeat.start();
        QElapsedTimer Clock;Clock.start();const auto Length=Backend->Send(SCI_GETLENGTH);
        QTest::keyClicks(Editor->SourceInput(),"queued-input");QCOMPARE(Backend->Send(SCI_GETLENGTH),Length+12);const auto InputMs=Clock.elapsed();
        QTest::qWait(250);QVERIFY(Ticks>=10);QVERIFY(Clock.elapsed()<1000);
        // Queue a changed position behind the blocked write, then switch the book path.
        Backend->Send(SCI_GOTOPOS,40);QTest::qWait(850);
        Editor->CommitSaved(SavedAs,"epub:"+Editor->Token().toHex(),QCryptographicHash::hash(Bytes,QCryptographicHash::Sha256));
        Backend->Send(SCI_GOTOPOS,77);Clock.restart();Editor.reset();const auto CloseMs=Clock.elapsed();QVERIFY(CloseMs<1000);
        Lock.unlock();
        // Opening immediately after close must observe its final queued snapshot.
        EpubSourceEditor Reopened(Bytes,SavedAs);Reopened.SetRecoveryEnabled(false);QTRY_VERIFY_WITH_TIMEOUT(Reopened.IsReady(),15000);
        auto* ReopenedBackend=static_cast<ScintillaQtDirectBackend*>(Reopened.SourceView()->Backend());QCOMPARE(ReopenedBackend->Send(SCI_GETCURRENTPOS),qintptr(77));
        const auto Documents=QJsonDocument::fromJson(Read(Json)).object()["documents"].toObject();QCOMPARE(Documents.size(),3);
        const auto OldKey=QDir::fromNativeSeparators(QFileInfo(Path).canonicalFilePath()).toCaseFolded();
        QCOMPARE(Documents[OldKey].toObject()["tabs"].toArray().first().toObject()["position"].toInt(),40);
        qInfo()<<"EPUB session held-lock regression: inputMs="<<InputMs<<" closeMs="<<CloseMs<<" heartbeatTicks="<<Ticks<<" finalPositions=40,77 books=3";
        // Complete the reopened editor's initial timer before temporary directory cleanup.
        QTest::qWait(850);QTRY_VERIFY_WITH_TIMEOUT(!Reopened.Snapshot()["workspaceSaving"].toBool(),5000);
    }
    void settingsCategoryLayout()
    {
        QTemporaryDir Temp;
        DocumentSettingsDialog Dialog(Temp.filePath("HyperEditor.json"), {});
        auto* Categories = Dialog.findChild<QListWidget*>("settingsCategories");
        QVERIFY(Categories);
        auto* Pages = Dialog.findChild<QStackedWidget*>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(Pages);
        QCOMPARE(Pages->count(), Categories->count());
        Dialog.show();
        const QList<int> TabCounts{0, 0, 2, 0, 0, 0, 3, 0, 0, 6};
        QCOMPARE(Categories->count(), TabCounts.size());
        for (int Row = 0; Row < Categories->count(); ++Row) {
            Categories->setCurrentRow(Row);
            auto* Category = Pages->currentWidget();
            QCOMPARE(Category, Pages->widget(Row));
            auto* Layout = Category->layout();
            QVERIFY(Layout);
            QCOMPARE(Layout->count(), 2);
            auto* Header = Layout->itemAt(0)->widget();
            QVERIFY(Header);
            QCOMPARE(Header->property("title").toString(), Categories->currentItem()->text());
            auto* Body = Layout->itemAt(1)->widget();
            const int TabCount = TabCounts.at(Row);
            if (TabCount) {
                auto* Tabs = qobject_cast<QTabWidget*>(Body);
                QVERIFY(Tabs);
                QCOMPARE(Tabs->count(), TabCount);
                for (int Index = 0; Index < Tabs->count(); ++Index) {
                    Tabs->setCurrentIndex(Index);
                    auto* Scroll = qobject_cast<QScrollArea*>(Tabs->currentWidget());
                    QVERIFY(Scroll);
                    if (Row == 2 && Index == 0) {
                        QTRY_VERIFY(Scroll->verticalScrollBar()->maximum() > 0);
                        const QPoint HeaderPosition = Header->mapTo(&Dialog, QPoint());
                        const QPoint TabsPosition = Tabs->mapTo(&Dialog, QPoint());
                        Scroll->verticalScrollBar()->setValue(Scroll->verticalScrollBar()->maximum());
                        QVERIFY(Header->isVisible());
                        QCOMPARE(Header->mapTo(&Dialog, QPoint()), HeaderPosition);
                        QCOMPARE(Tabs->mapTo(&Dialog, QPoint()), TabsPosition);
                    }
                }
            } else {
                QVERIFY(qobject_cast<QScrollArea*>(Body));
            }
        }
    }
    void watermarkDefaults()
    {
        QTemporaryDir Root;
        DocumentSettingsDialog Dialog(Root.filePath("prefs.json"), {}, nullptr, "image");
        const QString Prefix = "documentViews/imageView/watermark/";
        auto *Mode = Dialog.findChild<QComboBox *>(Prefix + "policy");
        auto *Scope = Dialog.findChild<QComboBox *>(Prefix + "defaultScope");
        auto *Strength = Dialog.findChild<QSpinBox *>(Prefix + "defaultStrength");
        auto *Show = Dialog.findChild<QCheckBox *>(Prefix + "showTool");
        auto *Fill = Dialog.findChild<QCheckBox *>(Prefix + "aiFill");
        auto *Status = Dialog.findChild<QLabel *>("watermarkModelStatus");
        QVERIFY(Mode && Scope && Strength && Show && Fill && Status);
        QVERIFY(!Status->text().isEmpty());
        QVERIFY(Dialog.findChild<QPushButton *>("watermarkModelRetry"));
        QVERIFY(Fill->isChecked());
        Fill->setChecked(false);
        QVERIFY(Dialog.Apply());
        {
            DocumentSettingsDialog Again(Root.filePath("prefs.json"), {}, nullptr, "image");
            QVERIFY(!Again.findChild<QCheckBox *>(Prefix + "aiFill")->isChecked());
        }
        QCOMPARE(Mode->currentData().toInt(), 3);
        QCOMPARE(Scope->currentData().toInt(), 1);
        QCOMPARE(Mode->count(), 4);
        QCOMPARE(Mode->currentText(), QStringLiteral("자동 보정 · 반복 로고 포함"));
        Mode->setCurrentIndex(1);
        Scope->setCurrentIndex(0);
        Strength->setValue(10);
        Show->setChecked(false);
        Dialog.findChild<QPushButton *>("settingsDefaults")->click();
        QCOMPARE(Mode->currentData().toInt(), 3);
        QCOMPARE(Scope->currentData().toInt(), 1);
        QCOMPARE(Strength->value(), 90);
        QVERIFY(Show->isChecked());
        QVERIFY(Fill->isChecked());
        for (const auto *Id : {"Toggle", "Review", "Exclude", "Undo"})
        {
            const auto *Field =
                Dialog.findChild<QKeySequenceEdit *>("documentViews/shortcuts/bindings/image.watermark" + QString(Id));
            QVERIFY(Field && Field->keySequence().isEmpty());
        }
        const auto Conflict = DocumentShortcutRegistry::Validate({{"image.watermarkToggle", "Ctrl+D"}});
        QVERIFY(!Conflict.isEmpty());
    }
    void comicCacheSettings()
    {
        QTemporaryDir Temp, Cache;
        const auto Previous = qgetenv("HC_COMIC_CACHE_DIR");
        qputenv("HC_COMIC_CACHE_DIR", Cache.path().toUtf8());
        const auto Restore = qScopeGuard([&] { if (Previous.isNull()) qunsetenv("HC_COMIC_CACHE_DIR"); else qputenv("HC_COMIC_CACHE_DIR", Previous); });
        const auto Put = [&](const QString& Name, qsizetype Size) { QFile File(Cache.filePath(Name)); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write(QByteArray(Size, 'x')), Size); };
        const auto Copies = [&] { return QDir(Cache.path()).entryList({"*.hcblocks"}, QDir::Files).size(); };
        const auto Config = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto RestoreConfig = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Config); });
        const auto Path = Temp.filePath("HyperEditor.json");
        QCOMPARE(hc::document::ComicCacheLimit(), 2048ull * 1024 * 1024);
        Put("a.hcblocks", 300000); Put("b.hcblocks", 300000); Put("note.txt", 10);
        DocumentSettingsDialog Dialog(Path, {});
        Dialog.ShowPage("image");
        auto* Limit = Dialog.findChild<QComboBox*>("documentViews/imageView/comic/cacheMegabytes"); QVERIFY(Limit);
        QCOMPARE(Limit->currentText(), QStringLiteral("2 GB")); QCOMPARE(Limit->count(), 7);
        auto* Clear = Dialog.findChild<QPushButton*>("comicCacheClear"); auto* Usage = Dialog.findChild<QLabel*>("comicCacheUsage"); QVERIFY(Clear && Usage);
        QTRY_VERIFY(!Usage->text().isEmpty()); QVERIFY(Clear->isEnabled());
        // The book that is being read cannot be removed.
        {
            const auto Open = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(Cache.filePath("a.hcblocks")).utf16()), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            QVERIFY(Open != INVALID_HANDLE_VALUE); Clear->click(); QCOMPARE(Copies(), 1); QVERIFY(Usage->text().contains(QStringLiteral("열려 있는"))); CloseHandle(Open);
        }
        Clear->click(); QCOMPARE(Copies(), 0); QVERIFY(!Clear->isEnabled()); QVERIFY(QFile::exists(Cache.filePath("note.txt")));
        // Switching it off removes what is there, when the setting is applied and not before.
        Put("c.hcblocks", 300000); Limit->setCurrentIndex(Limit->findData(0)); QCOMPARE(Limit->currentText(), QStringLiteral("사용 안 함")); QCOMPARE(Copies(), 1);
        QVERIFY(Dialog.Apply()); QCOMPARE(Copies(), 0); QCOMPARE(hc::document::ComicCacheLimit(), 0ull);
        QVERIFY(hc::document::ComicCachePolicy().directory_.empty() && hc::document::ComicCachePolicy().keepOpen_);
        // A larger limit removes nothing.
        Put("d.hcblocks", 300000); Limit->setCurrentIndex(Limit->findData(4096)); QVERIFY(Dialog.Apply()); QCOMPARE(Copies(), 1);
        QCOMPARE(hc::document::ComicCacheLimit(), 4096ull * 1024 * 1024); QVERIFY(!hc::document::ComicCachePolicy().directory_.empty());
    }
    void comicSettingsAndShortcutCatalog()
    {
        QTemporaryDir Temp; const auto Path=Temp.filePath("HyperEditor.json");
        const QString Key="documentViews/imageView/comic/coverAlone";
        const QString DirectionKey="documentViews/imageView/comic/rtl";
        {DocumentSettingsDialog Dialog(Path,{});
            Dialog.ShowPage("image");
            auto* Direction = Dialog.findChild<QComboBox*>(DirectionKey);
            QVERIFY(Direction);
            QCOMPARE(Direction->currentText(), QStringLiteral("왼쪽←오른쪽"));
            QVERIFY(Direction->currentData().toBool());
            Direction->setCurrentIndex(Direction->findData(false));
            auto* CoverCard = Dialog.findChild<QCheckBox*>(Key);
            QVERIFY(CoverCard);
            auto* Group = CoverCard->parentWidget();
            while (Group && !qobject_cast<QGroupBox*>(Group)) Group = Group->parentWidget();
            QVERIFY(Group);
            QCOMPARE(qobject_cast<QGroupBox*>(Group)->title(), QString("코믹"));
            auto* Cover=Dialog.findChild<QCheckBox*>(Key);QVERIFY(Cover);QVERIFY(!Cover->isChecked());
            Cover->setChecked(false);QVERIFY(Dialog.Apply());}
        const auto Saved=Read(Path);
        {DocumentSettingsDialog Dialog(Path,{});auto* Cover=Dialog.findChild<QCheckBox*>(Key);QVERIFY(!Cover->isChecked());Cover->setChecked(true);Dialog.reject();}
        QCOMPARE(Read(Path),Saved);
        DocumentSettingsDialog Dialog(Path, {}, nullptr, "image");
        QCOMPARE(Dialog.findChild<QComboBox*>(DirectionKey)->currentText(), QStringLiteral("왼쪽→오른쪽"));
        for(const auto* Id:{"image.volumePrevious","image.volumeNext","image.fullscreen","image.fullscreenAlternate","image.animation","image.previousSpace","image.basicFitWidth","image.slideshow","image.singlePage","image.pageList","image.retryPage"})
            QVERIFY(Dialog.findChild<QKeySequenceEdit*>("documentViews/shortcuts/bindings/"+QString(Id)));
        Dialog.ShowPage("shortcuts");
        auto* Scopes = Dialog.findChild<QListWidget*>("shortcutScopes");
        QVERIFY(Scopes);
        const auto Image = Scopes->findItems(QStringLiteral("이미지 뷰어"), Qt::MatchStartsWith);
        QCOMPARE(Image.size(), 1);
        QCOMPARE(Scopes->currentItem(), Image.first());
        Scopes->setCurrentRow(0);
        Dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Dialog));
        QVERIFY(Scopes->viewport()->rect().contains(Scopes->visualItemRect(Image.first()).center()));
        QTest::mouseClick(Scopes->viewport(), Qt::LeftButton, Qt::NoModifier, Scopes->visualItemRect(Image.first()).center());
        QCOMPARE(Scopes->currentItem(), Image.first());
        if (const auto Capture = qEnvironmentVariable("HC_UI_ARTIFACT_DIR"); !Capture.isEmpty()) {
            QVERIFY(QDir().mkpath(Capture));
            QVERIFY(Dialog.grab().save(QDir(Capture).filePath("viewer-image-shortcuts.png")));
        }
        for (const auto* Id : {"image.fullscreen", "image.basicFitWidth", "image.volumeNext"}) {
            auto* Field = Dialog.findChild<QKeySequenceEdit*>("documentViews/shortcuts/bindings/" + QString(Id));
            QVERIFY(Field && Field->isVisibleTo(&Dialog));
            QCOMPARE(Field->keySequence(), QKeySequence(hc::defaults::edit::Shortcut(Id)));
        }
        QCOMPARE(DocumentShortcutRegistry::ScopeOf("image.volumeNext"),QString("image.comic"));
        QVERIFY(DocumentShortcutRegistry::CoActive("image","image.comic"));
        QVERIFY(DocumentShortcutRegistry::CoActive("image","image.basic"));
        QVERIFY(!DocumentShortcutRegistry::CoActive("image.basic","image.comic"));
        const auto Defaults = DocumentShortcutRegistry::Bindings({});
        QCOMPARE(Defaults["image.fullscreen"].toString(), QString("F11"));
        QCOMPARE(Defaults["image.fullscreenAlternate"].toString(), QString("Alt+Enter"));
        auto Assigned = Defaults;
        Assigned["image.fullscreenAlternate"] = "Alt+Return";
        Assigned["image.pageList"] = "Alt+Enter";
        QVERIFY(!DocumentShortcutRegistry::Validate(Assigned).isEmpty());
        Assigned["image.fullscreenAlternate"] = "";
        QVERIFY(DocumentShortcutRegistry::Validate(Assigned).isEmpty());
        const auto Legacy = DocumentShortcutRegistry::Bindings({{"image.previous", "Alt+Return, X"}});
        QVERIFY(Legacy["image.fullscreenAlternate"].toString().isEmpty());
        QCOMPARE(Legacy["image.previous"].toString(), QString("Alt+Return, X"));
        QVERIFY(!DocumentShortcutRegistry::Validate({{"image.volumeNext","Space"}}).isEmpty());
        QVERIFY(DocumentShortcutRegistry::Validate({{"image.volumeNext","Ctrl+Alt+N"}}).isEmpty());
    }
    void shortcutValidationAndAliases()
    {
        QVERIFY(DocumentShortcutRegistry::Validate({}).isEmpty());
        QVERIFY(!DocumentShortcutRegistry::Validate({{"text.find", "Ctrl+Space"}}).isEmpty());
        QVERIFY(!DocumentShortcutRegistry::Validate({{"text.find", "Ctrl+K"}, {"text.replace", "Ctrl+K, Ctrl+F"}}).isEmpty());
        QVERIFY(!DocumentShortcutRegistry::Validate({{"text.find", "Ctrl+Shift+Z"}}).isEmpty());
        QVERIFY(!DocumentShortcutRegistry::Validate({{"text.find", 7}}).isEmpty());
        const auto Values = DocumentShortcutRegistry::Bindings({{"file.open", "Ctrl+Alt+O"}, {"text.new", "Ctrl+Alt+N"}, {"future.command", "F10"}});
        QCOMPARE(Values["file.openWorkspace"].toString(), QString("Ctrl+Alt+O"));
        QCOMPARE(Values["file.new"].toString(), QString("Ctrl+Alt+N"));
        QCOMPARE(Values["future.command"].toString(), QString("F10"));
    }
    void shortcutScopes()
    {
        // Scopes that never share a focus position may reuse a key; those that do may not.
        QVERIFY(DocumentShortcutRegistry::CoActive("epub-edit", "text")); QVERIFY(!DocumentShortcutRegistry::CoActive("epub", "text"));
        QVERIFY(!DocumentShortcutRegistry::CoActive("epub-edit.tree", "epub-edit.source")); QVERIFY(!DocumentShortcutRegistry::CoActive("image", "pdf"));
        QVERIFY(DocumentShortcutRegistry::Validate({{"epubTree.rename", "Ctrl+Shift+R"}, {"epubSource.openLink", "Ctrl+Shift+R"}}).isEmpty());
        QVERIFY(DocumentShortcutRegistry::Validate({{"text.find", "Ctrl+K"}, {"epub.focus-search", "Ctrl+K"}}).isEmpty());
        QVERIFY(!DocumentShortcutRegistry::Validate({{"epubEdit.apply", "Ctrl+F"}}).isEmpty());
        const auto Issues = DocumentShortcutRegistry::Issues({{"epubEdit.filter", "Ctrl+P"}});
        QCOMPARE(Issues.size(), 1); QCOMPARE(Issues.first().id_, QString("epubEdit.filter")); QCOMPARE(Issues.first().other_, QString("file.print"));
        // Input scopes keep editing keys and an unmodified Enter; a modified Enter is free. Trees and viewers may use movement keys.
        QVERIFY(!DocumentShortcutRegistry::Validate({{"epubEdit.apply", "Delete"}}).isEmpty());
        QVERIFY(!DocumentShortcutRegistry::Validate({{"epubSource.quickFix", "Return"}}).isEmpty());
        QVERIFY(DocumentShortcutRegistry::Validate({{"epubSource.quickFix", "Ctrl+Alt+Return"}}).isEmpty());
        QVERIFY(!DocumentShortcutRegistry::Validate({{"epubTree.rename", "Return"}}).isEmpty());
        QVERIFY(DocumentShortcutRegistry::Validate({{"image.next", "N"}, {"pdf.pageNext", "N"}}).isEmpty());
        QCOMPARE(DocumentShortcutRegistry::NormalizeNavigationKeys(QKeySequence("Ctrl+Return")), QKeySequence("Ctrl+Enter"));
        for (const auto& Command : DocumentShortcutRegistry::Commands()) QVERIFY2(!DocumentShortcutRegistry::ScopeLabel(Command.scope_).isEmpty(), qPrintable(Command.id_));
    }
    void shortcutsRouteAcrossViewsAndSearchFields()
    {
        QTemporaryDir Temp; qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([] { qApp->setProperty("documentViewsConfigDir", QVariant()); });
        DocumentWorkspaceWidget Window(Temp.filePath("recovery")); Window.SetClosePrompt([](const QString&) { return int(QMessageBox::Discard); }); Window.show();
        const auto First = Window.Handle({{"action", "new"}})["documentId"].toString(); QVERIFY(!First.isEmpty()); QTRY_VERIFY(Window.IsIdle());
        auto* Text = Window.findChild<QTextView*>(); QVERIFY(Text);
        auto* Input = Text->Backend()->widget(); Window.activateWindow(); Input->setFocus(); QTest::qWait(100);
        QInputMethodEvent Ime; Ime.setCommitString(QString::fromUtf8("한글")); QApplication::sendEvent(Input, &Ime);
        QTRY_COMPARE(Text->Content(), QString::fromUtf8("한글"));
        QJsonObject Base, Saved; QString Error; const auto Path = UnifiedConfig::FileName(Temp.path()); QVERIFY(UnifiedConfig::Load(Path, Base, Error));
        auto Next = Base;
        const QJsonObject Bindings{{"text.find", "Ctrl+K, Ctrl+F"}, {"text.findNext", "Ctrl+Alt+N"}, {"text.wordWrap", ""},
            {"tab.next", "Ctrl+Alt+J"}, {"edit.copy", "Ctrl+Alt+C"}, {"app.settings", "Ctrl+Alt+I"}};
        UnifiedConfig::Set(Next, {"documentViews", "shortcuts", "bindings"}, Bindings);
        QVERIFY2(UnifiedConfig::Save(Path, Base, Next, Saved, Error), qPrintable(Error));
        auto* FindAction = Window.findChild<QAction*>("text.find"); QVERIFY(FindAction);
        QTRY_COMPARE(FindAction->shortcut(), QKeySequence("Ctrl+K, Ctrl+F"));
        QSignalSpy Find(Text->findChild<QAction*>("text.find"), &QAction::triggered);
        QTest::keyClick(Input, Qt::Key_F, Qt::ControlModifier); QCOMPARE(Find.count(), 0);
        QTest::keyClick(Input, Qt::Key_K, Qt::ControlModifier); QTest::keyClick(Input, Qt::Key_F, Qt::ControlModifier); QTRY_COMPARE(Find.count(), 1);
        auto* Search = Text->findChild<FindReplaceWidget*>(); QVERIFY(Search && Search->isVisible());
        auto* SearchInput = qobject_cast<QLineEdit*>(QApplication::focusWidget()); QVERIFY(SearchInput);
        QSignalSpy NextFound(Search, &FindReplaceWidget::findNext);
        QTest::keyClick(SearchInput, Qt::Key_F3); QCOMPARE(NextFound.count(), 0);
        QSignalSpy LocalNext(Text->findChild<QAction*>("text.findNext"), &QAction::triggered);
        QTest::keyClick(SearchInput, Qt::Key_N, Qt::ControlModifier | Qt::AltModifier); QTRY_COMPARE(LocalNext.count(), 1);
        Text->hideFindBar(); Input->setFocus();
        const auto Content = Text->Content(); QTest::keyClick(Input, Qt::Key_I, Qt::ControlModifier); QCOMPARE(Text->Content(), Content);
        const auto Wrap = Text->isWordWrapEnabled(); QTest::keyClick(Input, Qt::Key_Z, Qt::AltModifier); QCOMPARE(Text->isWordWrapEnabled(), Wrap);
        Text->Backend()->setCursorPosition(0, 0);
        QTest::keyClick(Input, Qt::Key_Tab); QVERIFY(Text->Content().size() > Content.size()); // Ctrl+I retirement must not retire Tab.
        Window.Handle({{"action", "saveAs"}, {"documentId", First}, {"path", Temp.filePath("saved.txt")}}); QTRY_VERIFY(Window.IsIdle());
        QCOMPARE(Read(Temp.filePath("saved.txt")), QByteArray::fromHex("efbbbf") + Text->Content().toUtf8());
        const auto Second = Window.Handle({{"action", "new"}})["documentId"].toString(); QTRY_VERIFY(Window.IsIdle());
        test::DocumentTabs Tabs(&Window); QCOMPARE(Tabs.count(), 2);
        auto* OtherText = Tabs.currentWidget()->findChild<QTextView*>(); QVERIFY(OtherText && OtherText != Text);
        auto* OtherInput = OtherText->Backend()->widget(); OtherInput->setFocus();
        QSignalSpy OtherFind(OtherText->findChild<QAction*>("text.find"), &QAction::triggered);
        QTest::keyClick(OtherInput, Qt::Key_K, Qt::ControlModifier); QTest::keyClick(OtherInput, Qt::Key_F, Qt::ControlModifier); QTRY_COMPARE(OtherFind.count(), 1); QCOMPARE(Find.count(), 1);
        OtherText->hideFindBar(); OtherInput->setFocus(); const int BeforeTab = Tabs.currentIndex();
        QTest::keyClick(OtherInput, Qt::Key_Tab, Qt::ControlModifier); QCOMPARE(Tabs.currentIndex(), BeforeTab);
        QTest::keyClick(OtherInput, Qt::Key_J, Qt::ControlModifier | Qt::AltModifier); QTRY_VERIFY(Tabs.currentIndex() != BeforeTab);
        Input->setFocus(); Window.SetClipboardBroker(true); Text->Backend()->setSelectionByPos(0, 2);
        QTest::keyClick(Input, Qt::Key_C, Qt::ControlModifier); QVERIFY(Window.Snapshot()["clipboard"].toObject().isEmpty());
        QTest::keyClick(Input, Qt::Key_C, Qt::ControlModifier | Qt::AltModifier); QTRY_VERIFY(!Window.Snapshot()["clipboard"].toObject().isEmpty());
        Text->setReadOnly(true); const auto ReadOnlyText = Text->Content(); QTest::keyClick(Input, Qt::Key_X, Qt::ControlModifier); QCOMPARE(Text->Content(), ReadOnlyText);
        QVERIFY(!Second.isEmpty());
    }
    void caretShapePixels()
    {
        QTemporaryDir Temp;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        QTextView Text;
        Text.LoadContent("A B", "caret.txt", "UTF-8");
        Text.resize(550, 300);
        Text.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Text));
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text.Backend());
        auto* Viewport = Backend->scrollArea()->viewport();
        Backend->setEditorFont(QFont("Consolas", 16));
        ScintillaEditorSettings Settings;
        Settings.caret_.language_ = ScintillaEditorSettings::CaretOptions::Off;
        Settings.caret_.insert_.shape_ = ScintillaEditorSettings::CaretOptions::Bar;
        Settings.caret_.insert_.bar_ = 4;
        Settings.caret_.overwrite_.shape_ = ScintillaEditorSettings::CaretOptions::Line;
        Settings.caret_.overwrite_.line_ = 2;
        Settings.currentLineStyle_.enabled_ = false;
        Backend->applySettings(Settings);
        Backend->widget()->setFocus();
        Backend->Send(SCI_SETFOCUS, 1);
        Backend->Send(SCI_SETCARETPERIOD, 0);
        Backend->Send(SCI_SETCARETFORE, 0xff00ff);
        Backend->Send(SCI_GOTOPOS, 1);
        const auto Bounds = [&] {
            const auto Image = Viewport->grab().toImage();
            QRect Area;
            for (int Y = 0; Y < Image.height(); ++Y)
                for (int X = 0; X < Image.width(); ++X)
                    if (Image.pixelColor(X,Y) == QColor(255,0,255)) Area |= QRect(X,Y,1,1);
            return Area.size() / Image.devicePixelRatio();
        };
        const auto Bar = Bounds();
        QCOMPARE(Bar.height(), 4);
        QVERIFY(Bar.width() > Bar.height());
        Backend->Send(SCI_SETOVERTYPE, 1);
        const auto Line = Bounds();
        QCOMPARE(Line.width(), 2);
        QVERIFY(Line.height() > Line.width());

        Backend->Send(SCI_SETOVERTYPE, 0);
        Text.activateWindow();
        Backend->widget()->setFocus();
        QTRY_VERIFY(Backend->widget()->hasFocus());
        auto* Tag = Backend->widget()->findChild<QLabel*>("caretLanguageTag");
        QVERIFY(Tag);
        for (int Mode = 1; Mode <= 4; ++Mode) {
            Settings.caret_.language_ = Mode;
            Backend->applySettings(Settings);
            Backend->Send(SCI_GOTOPOS, 1);
            QInputMethodEvent Preedit(QStringLiteral("히"), {});
            QApplication::sendEvent(Backend->widget(), &Preedit);
            QCOMPARE(Tag->isVisible(), Mode == 1 || Mode == 3);
            if (Tag->isVisible()) QCOMPARE(Tag->text(), QStringLiteral("가"));
            QInputMethodEvent End;
            if (Mode == 4) End.setCommitString(QStringLiteral("히"));
            QApplication::sendEvent(Backend->widget(), &End);
        }
        QCOMPARE(Text.Content(), QStringLiteral("A히 B"));

        Settings.caret_.language_ = ScintillaEditorSettings::CaretOptions::ColorAndTag;
        Backend->applySettings(Settings);
        const bool NativeTagVisible = Tag->isVisible();
        const auto NativeTagText = Tag->text();
        const auto NativeCaretColor = Backend->Send(SCI_GETCARETFORE);
        QLineEdit OtherField(&Text);
        QLineEdit OtherWindow;
        OtherField.show();
        for (auto* Target : {&OtherField, &OtherWindow}) {
            QInputMethodEvent Preedit(QStringLiteral("히"), {});
            QApplication::sendEvent(Backend->widget(), &Preedit);
            QCOMPARE(Tag->text(), QStringLiteral("가"));

            // Move focus while the editor has a preedit and has received no commit/cancel.
            Target->show();
            Target->window()->activateWindow();
            Target->setFocus();
            QTRY_VERIFY(Target->hasFocus());
            QVERIFY(Tag->isHidden());

            Text.activateWindow();
            Backend->widget()->setFocus();
            QTRY_VERIFY(Backend->widget()->hasFocus());
            QTRY_COMPARE(Tag->isVisible(), NativeTagVisible);
            if (NativeTagVisible) QTRY_COMPARE(Tag->text(), NativeTagText);
            QTRY_COMPARE(Backend->Send(SCI_GETCARETFORE), NativeCaretColor);

            QInputMethodEvent End;
            QApplication::sendEvent(Backend->widget(), &End);
            QCOMPARE(Text.Content(), QStringLiteral("A히 B"));
        }
    }
    void caretLanguageWithNativeFocus()
    {
        if (!qEnvironmentVariableIsSet("HC_INPUT_NATIVE_VM")) QSKIP("Requires an interactive Windows VM");
        const auto PreviousLayout = GetKeyboardLayout(0);
        const auto RestoreLayout = qScopeGuard([&] { ActivateKeyboardLayout(PreviousLayout, 0); });
        QTextView Text;
        Text.resize(600, 320);
        Text.LoadContent("AB", "sample.txt", "UTF-8");
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text.Backend());
        auto* Input = Backend->widget();
        // The workspace can focus its native shell and route keys to a native Qt editor child.
        Input->setAttribute(Qt::WA_NativeWindow);
        Text.show();
        const auto Shell = reinterpret_cast<HWND>(Text.winId());
        QVERIFY(Shell != reinterpret_cast<HWND>(Input->winId()));
        QVERIFY(ActivateTestWindow(Shell));
        Input->setFocus();
        SetFocus(Shell);
        QTRY_VERIFY(Input->hasFocus() && GetFocus() == Shell);
        QVERIFY(NativeFocusReaches(Input));

        ScintillaEditorSettings Settings;
        Settings.caret_.language_ = ScintillaEditorSettings::CaretOptions::ColorAndTag;
        Backend->applySettings(Settings);
        Backend->Send(SCI_GOTOPOS, 2);
        auto* Tag = Input->findChild<QLabel*>("caretLanguageTag");
        QVERIFY(Tag);

        const auto English = LoadKeyboardLayoutW(L"00000409", KLF_NOTELLSHELL);
        QVERIFY(English && ActivateKeyboardLayout(English, 0));
        QTRY_VERIFY(Tag->isVisible());
        QCOMPARE(Tag->text(), QStringLiteral("A"));

        const auto Korean = LoadKeyboardLayoutW(L"00000412", KLF_NOTELLSHELL);
        QVERIFY(Korean && ActivateKeyboardLayout(Korean, 0));
        QTRY_COMPARE(PRIMARYLANGID(LOWORD(reinterpret_cast<quintptr>(GetKeyboardLayout(0)))), LANG_KOREAN);
        const auto Context = ImmGetContext(Shell);
        QVERIFY(Context);
        const auto ReleaseContext = qScopeGuard([&] { ImmReleaseContext(Shell, Context); });
        const bool WasOpen = ImmGetOpenStatus(Context);
        DWORD PreviousConversion = 0, PreviousSentence = 0;
        QVERIFY(ImmGetConversionStatus(Context, &PreviousConversion, &PreviousSentence));
        const auto RestoreConversion = qScopeGuard([&] {
            ImmSetOpenStatus(Context, WasOpen);
            ImmSetConversionStatus(Context, PreviousConversion, PreviousSentence);
        });
        const auto Key = [&](WORD Code) {
            if (GetForegroundWindow() != Shell || !NativeFocusReaches(Input)) return false;
            INPUT Events[2]{};
            Events[0].type = Events[1].type = INPUT_KEYBOARD;
            Events[0].ki.wVk = Events[1].ki.wVk = Code;
            Events[1].ki.dwFlags = KEYEVENTF_KEYUP;
            return SendInput(2, Events, sizeof(INPUT)) == 2;
        };
        // Give the newly activated Windows keyboard layout a key it can process in either mode.
        QVERIFY(Key(VK_SPACE));
        QTRY_COMPARE(Text.Content(), QStringLiteral("AB "));
        QTest::qWait(200);
        if (Tag->text() == QStringLiteral("가")) QVERIFY(Key(VK_HANGUL));
        QTRY_COMPARE(Tag->text(), QStringLiteral("A"));
        QVERIFY(Tag->isVisible());
        QVERIFY(Key('F'));
        QTRY_COMPARE(Text.Content(), QStringLiteral("AB f"));

        QVERIFY(Key(VK_HANGUL));
        QTRY_COMPARE(Tag->text(), QStringLiteral("가"));
        QVERIFY(Tag->isVisible());
        // The Korean two-set keyboard composes 한 from G, K, S.
        const WORD KoreanKeys[] = {'G', 'K', 'S', VK_SPACE};
        for (const auto Code : KoreanKeys) {
            QVERIFY(Key(Code));
            QTest::qWait(50);
        }
        QTRY_COMPARE(Text.Content(), QStringLiteral("AB f한 "));
        QTest::qWait(350);
        QVERIFY(Tag->isVisible());
        QCOMPARE(Tag->text(), QStringLiteral("가"));

        QVERIFY(Key(VK_HANGUL));
        QTRY_COMPARE(Tag->text(), QStringLiteral("A"));
        QVERIFY(Tag->isVisible());
        QVERIFY(Key('F'));
        QTRY_COMPARE(Text.Content(), QStringLiteral("AB f한 f"));
    }

    void caretSettingsAndHangul()
    {
        QTemporaryDir Temp;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Path = UnifiedConfig::FileName(Temp.path());
        DocumentSettingsDialog Dialog(Path, {});
        Dialog.findChild<QListWidget*>("settingsCategories")->setCurrentRow(2);
        auto* Tabs = Dialog.findChild<QTabWidget*>("textViewerTabs");
        Tabs->setCurrentIndex(2);
        QCOMPARE(Tabs->tabText(2), QStringLiteral("캐럿 설정"));
        const QString Key = "documentViews/textView/caret";
        auto* Insert = Dialog.findChild<QComboBox*>(Key+"Insert");
        auto* Overwrite = Dialog.findChild<QComboBox*>(Key+"Overwrite");
        auto* Ime = Dialog.findChild<QComboBox*>(Key+"Hangul");
        auto* Lang = Dialog.findChild<QComboBox*>(Key+"Language");
        auto* Hide = Dialog.findChild<QCheckBox*>(Key+"Hidden");
        auto* After = Dialog.findChild<QCheckBox*>(Key+"After");
        auto* Width = Dialog.findChild<QSpinBox*>(Key+"InsertBar");
        QVERIFY(Insert && Overwrite && Ime && Lang && Hide && After && Width);
        QCOMPARE(Insert->currentData().toInt(), 1);
        QCOMPARE(Overwrite->currentData().toInt(), 2);
        QCOMPARE(Ime->currentData().toInt(), 1);
        QCOMPARE(Lang->currentData().toInt(), 1);
        QVERIFY(!Hide->isChecked() && !After->isEnabled());
        Dialog.show();
        QCoreApplication::processEvents();
        const auto Capture = qEnvironmentVariable("HC_CARET_CAPTURE");
        if (!Capture.isEmpty()) QVERIFY(Dialog.grab().save(Capture));
        QTextView Text;
        Text.LoadContent("AB", "sample.txt", "UTF-8");
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text.Backend());
        auto* Input = Backend->widget();
        QCOMPARE(Input->property("hc.insertThickness").toInt(), 1);
        QCOMPARE(Input->property("hc.overwriteThickness").toInt(), 2);
        for (int Ins = 1; Ins <= 3; ++Ins) {
            for (int Ovr = 1; Ovr <= 3; ++Ovr) {
                Insert->setCurrentIndex(Ins-1);
                Overwrite->setCurrentIndex(Ovr-1);
                QCOMPARE(After->isEnabled(), Ins == 3 || Ovr == 3);
                QVERIFY(Dialog.Apply());
                Text.ReloadPreferences();
                QCOMPARE(Input->property("hc.insertShape").toInt(), Ins);
                QCOMPARE(Input->property("hc.overwriteShape").toInt(), Ovr);
                QCOMPARE(Backend->Send(SCI_GETCARETSTYLE), qintptr((Ins == 3 ? 2 : 1) | (Ovr == 3 ? 16 : 0)));
            }
        }
        Insert->setCurrentIndex(1);
        Overwrite->setCurrentIndex(0);
        Width->setValue(4);
        Hide->setChecked(true);
        QVERIFY(Dialog.Apply());
        Text.ReloadPreferences();
        QCOMPARE(Backend->Send(SCI_GETCARETSTYLE), qintptr(CARETSTYLE_INVISIBLE));
        DocumentSettingsDialog Reopened(Path, {});
        QCOMPARE(Reopened.findChild<QSpinBox*>(Key+"InsertBar")->value(), 4);
        QVERIFY(Reopened.findChild<QCheckBox*>(Key+"Hidden")->isChecked());
        Hide->setChecked(false);
        QVERIFY(Dialog.Apply());
        Text.ReloadPreferences();
        QCOMPARE(Input->property("hc.insertThickness").toInt(), 4);
        QCOMPARE(Input->property("hc.overwriteThickness").toInt(), 1);
        for (int Mode = 0; Mode <= 1; ++Mode) {
            Backend->Send(SCI_SETOVERTYPE, Mode);
            Backend->Send(SCI_GOTOPOS, 1);
            QTest::keyClicks(Input, "x");
            QCOMPARE(Text.Content(), Mode ? QString("Ax") : QString("AxB"));
            Backend->Send(SCI_UNDO);
            QCOMPARE(Text.Content(), QString("AB"));
        }
        Backend->Send(SCI_SETOVERTYPE, 0);
        Dialog.findChild<QPushButton*>("settingsDefaults")->click();
        QCOMPARE(Width->value(), 2);
        QCOMPARE(Insert->currentData().toInt(), 1);
        for (int Style = 1; Style <= 4; ++Style) {
            Ime->setCurrentIndex(Style-1);
            QVERIFY(Dialog.Apply());
            Text.ReloadPreferences();
            Backend->Send(SCI_GOTOPOS, 1);
            QInputMethodEvent Preedit(QStringLiteral("히"), {});
            QApplication::sendEvent(Input, &Preedit);
            QVERIFY(Input->property("hc.composing").toBool());
            QCOMPARE(Backend->Send(SCI_GETCURRENTPOS), qintptr(Style == 2 ? 1 : 4));
            QCOMPARE(Backend->Send(SCI_INDICATORVALUEAT, INDIC_IME_MAX, 1), qintptr(Style == 1 || Style == 3));
            QInputMethodEvent Cancel;
            QApplication::sendEvent(Input, &Cancel);
            QVERIFY(!Input->property("hc.composing").toBool());
            QCOMPARE(Text.Content(), QString("AB"));
        }
    }
    // A switch per program, stored next to the caret settings and picked up by a running program.
    void caretInputFieldSwitches()
    {
        QTemporaryDir Temp;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Path = UnifiedConfig::FileName(Temp.path());
        using Indicator = hc::ui::InputIndicatorSettings;
        const Indicator Commander(Temp.path(), Indicator::Commander), Compare(Temp.path(), Indicator::Compare);
        DocumentSettingsDialog Dialog(Path, {});
        const QString Key = "documentViews/textView/caret";
        const auto Stored = [&](const char* Name) {
            QJsonObject Data;
            QString Error;
            UnifiedConfig::Load(Path, Data, Error);
            return UnifiedConfig::Value(Data, {"documentViews", "textView", QString("caret") + Name});
        };
        QVERIFY(Dialog.Apply());
        QVERIFY(Stored("InputCommander").isUndefined()); // untouched values are not written
        Dialog.findChild<QCheckBox*>(Key + "InputCommander")->setChecked(false);
        Dialog.findChild<QComboBox*>(Key + "Language")->setCurrentIndex(2);
        QVERIFY(Dialog.Apply());
        QCOMPARE(Stored("InputCommander"), QJsonValue(false));
        QTRY_VERIFY(!Commander.Indicator().options().enabled);
        QTRY_COMPARE(Compare.Indicator().options().language, 3);
        QVERIFY(Compare.Indicator().options().enabled);

        DocumentSettingsDialog Again(Path, {});
        QVERIFY(!Again.findChild<QCheckBox*>(Key + "InputCommander")->isChecked());
        QVERIFY(Again.findChild<QCheckBox*>(Key + "InputSearch")->isChecked());
        Again.findChild<QListWidget*>("settingsCategories")->setCurrentRow(2);
        Again.findChild<QTabWidget*>("textViewerTabs")->setCurrentIndex(2);
        Again.findChild<QPushButton*>("settingsDefaults")->click();
        QVERIFY(Again.findChild<QCheckBox*>(Key + "InputCommander")->isChecked());
        QVERIFY(Again.Apply());
        QTRY_VERIFY(Commander.Indicator().options().enabled);
        QTRY_COMPARE(Compare.Indicator().options().language, 1);
    }
    void wrapModesLegacyAndLastMode()
    {
        QTemporaryDir Temp; qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([] { qApp->setProperty("documentViewsConfigDir", QVariant()); });
        const auto Path = UnifiedConfig::FileName(Temp.path());
        QTextView Text; Text.LoadContent("one two three\n", "sample.txt", "UTF-8");
        QCOMPARE(Text.WordWrapMode(), 2);
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text.Backend());
        Backend->setCursorPosition(0, 0); Backend->replace("X");
        const auto Content = Text.Content(); QSignalSpy Changed(Backend, &ITextEditorBackend::textChanged);
        for (int Mode = 0; Mode <= 3; ++Mode) {
            Text.SetWordWrapMode(Mode); QCOMPARE(Backend->Send(SCI_GETWRAPMODE), Mode);
            QCOMPARE(Text.Content(), Content); QVERIFY(Backend->Send(SCI_CANUNDO));
        }
        Text.setWordWrap(false); QCOMPARE(Text.WordWrapMode(), 0);
        Text.setWordWrap(true); QCOMPARE(Text.WordWrapMode(), 3); QCOMPARE(Changed.count(), 0);
        Backend->Send(SCI_UNDO); QCOMPARE(Text.Content(), QString("one two three\n"));
        QJsonObject Base, Saved; QString Error; QVERIFY(UnifiedConfig::Load(Path, Base, Error));
        auto Next = Base; UnifiedConfig::Set(Next, {"documentViews", "textView"}, QJsonObject{{"wordWrap", false}});
        QVERIFY(UnifiedConfig::Save(Path, Base, Next, Saved, Error)); Text.ReloadPreferences(); QCOMPARE(Text.WordWrapMode(), 0);
        Base = Saved; Next = Base; UnifiedConfig::Set(Next, {"documentViews", "textView", "wordWrap"}, true);
        QVERIFY(UnifiedConfig::Save(Path, Base, Next, Saved, Error)); Text.ReloadPreferences(); QCOMPARE(Text.WordWrapMode(), 1);
        DocumentSettingsDialog Dialog(Path, {});
        Dialog.findChild<QComboBox*>("documentViews/textView/wordWrapMode")->setCurrentIndex(3);
        Dialog.findChild<QComboBox*>("documentViews/textView/wrapVisualFlags")->setCurrentIndex(7);
        Dialog.findChild<QComboBox*>("documentViews/textView/wrapIndentMode")->setCurrentIndex(3);
        Dialog.findChild<QSpinBox*>("documentViews/textView/rulerFontSize")->setValue(14);
        QVERIFY(Dialog.Apply()); Text.ReloadPreferences();
        QCOMPARE(Backend->Send(SCI_GETWRAPMODE), 3); QCOMPARE(Backend->Send(SCI_GETWRAPVISUALFLAGS), 7);
        QCOMPARE(Backend->Send(SCI_GETWRAPINDENTMODE), 3);
        QCOMPARE(Text.findChild<QWidget*>("columnRuler")->font().pointSize(), 14);
        QCOMPARE(Text.Content(), QString("one two three\n"));
    }
    void unicodeMetricsSearchAndMultipleCarets()
    {
        QTemporaryDir Temp; qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([] { qApp->setProperty("documentViewsConfigDir", QVariant()); });
        QTextView Text; const auto Original = QString::fromUtf8("한글 😀 é\r\nsecond\r\n");
        Text.LoadContent(Original, "sample.txt", "UTF-8"); Text.show();
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text.Backend());
        QCOMPARE(Text.characterCount(), Original.size());
        Backend->setCursorPosition(0, 1); const auto Position = Backend->currentPos();
        QCOMPARE(Backend->WordAtCaret(), QString::fromUtf8("한글")); QCOMPARE(Backend->currentPos(), Position);
        Text.showFindBar(false); QCOMPARE(Text.findChild<FindReplaceWidget*>()->searchText(), QString::fromUtf8("한글")); Text.hideFindBar();
        Backend->setText("a\nb\n"); QCOMPARE(Text.characterCount(), 4);
        Backend->Send(SCI_SETSELECTION, 1, 1); Backend->Send(SCI_ADDSELECTION, 3, 3);
        QInputMethodEvent Ime; Ime.setCommitString(QString::fromUtf8("한😀")); QApplication::sendEvent(Backend->widget(), &Ime);
        QCOMPARE(Text.Content(), QString::fromUtf8("a한😀\nb한😀\n")); QCOMPARE(Text.characterCount(), Text.Content().size());
        QApplication::clipboard()->setText("!"); Backend->Send(SCI_PASTE);
        QCOMPARE(Text.Content(), QString::fromUtf8("a한😀!\nb한😀!\n")); QCOMPARE(Text.characterCount(), Text.Content().size());
        Backend->Send(SCI_UNDO); QCOMPARE(Text.Content(), QString::fromUtf8("a한😀\nb한😀\n")); QCOMPARE(Text.characterCount(), Text.Content().size());
        Backend->Send(SCI_REDO); QCOMPARE(Text.characterCount(), Text.Content().size());
        Backend->clear(); QCOMPARE(Text.characterCount(), 0);
        Backend->setText(Original); Backend->setSelectionRange(0, 0, 0, 5); QCOMPARE(Text.selectedCharacterCount(), 5);
        QCOMPARE(Text.characterCount(), Original.size());
    }
    void foldAndDisplayChangesAreNotEdits()
    {
        QTemporaryDir Temp; qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([] { qApp->setProperty("documentViewsConfigDir", QVariant()); });
        QTextView Text; Text.LoadContent("int main() {\n    if (true) {\n        return 1;\n    }\n}\n", "sample.cpp", "UTF-8");
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text.Backend()); QVERIFY(Backend->applyLanguage("C++"));
        QSignalSpy Changed(Backend, &ITextEditorBackend::textChanged); const auto Content = Text.Content();
        Backend->Send(SCI_MARKERADD, 0, 1); Backend->Send(SCI_SETFOLDLEVEL, 0, SC_FOLDLEVELBASE | SC_FOLDLEVELHEADERFLAG);
        Text.FoldAll(true); QVERIFY(!Backend->Send(SCI_GETLINEVISIBLE, 1));
        Text.FoldAll(false); QVERIFY(Backend->Send(SCI_GETLINEVISIBLE, 1));
        QCOMPARE(Changed.count(), 0); QCOMPARE(Text.Content(), Content); QVERIFY(!Text.isModified());
        QVERIFY(DocumentShortcutRegistry::Validate({}).isEmpty());
    }
    void brokerMultipleSelectionsAndStaleReply()
    {
        QTemporaryDir Temp; qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([] { qApp->setProperty("documentViewsConfigDir", QVariant()); });
        Write(Temp.filePath("sample.txt"), "one\ntwo\n");
        DocumentWorkspaceWidget Window(Temp.filePath("recovery")); Window.SetClipboardBroker(true);
        const auto Id = Window.Handle({{"action", "open"}, {"path", Temp.filePath("sample.txt")}})["documentId"].toString(); QTRY_VERIFY(Window.IsIdle());
        auto* Text = Window.findChild<QTextView*>(); auto* Backend = static_cast<ScintillaQtDirectBackend*>(Text->Backend());
        Backend->Send(SCI_SETSELECTION, 3, 0); Backend->Send(SCI_ADDSELECTION, 7, 4);
        Window.Handle({{"action", "clipboard"}, {"documentId", Id}, {"mode", "paste"}});
        QJsonValue Token = Window.Snapshot()["clipboard"].toObject()["token"];
        Window.Handle({{"action", "clipboardResult"}, {"token", Token}, {"accepted", true}, {"text", "X"}});
        QCOMPARE(Text->Content(), QString("X\nX\n")); Backend->Send(SCI_UNDO); QCOMPARE(Text->Content(), QString("one\ntwo\n"));
        Backend->Send(SCI_SETSELECTION, 3, 0); Backend->Send(SCI_ADDSELECTION, 7, 4);
        Window.Handle({{"action", "clipboard"}, {"documentId", Id}, {"mode", "cut"}});
        auto Clipboard = Window.Snapshot()["clipboard"].toObject(); QCOMPARE(Clipboard["text"].toString(), QString("one\r\ntwo"));
        Window.Handle({{"action", "clipboardResult"}, {"token", Clipboard["token"]}, {"accepted", true}});
        QCOMPARE(Text->Content(), QString("\n\n")); Backend->Send(SCI_UNDO);
        Window.Handle({{"action", "clipboard"}, {"documentId", Id}, {"mode", "paste"}}); Token = Window.Snapshot()["clipboard"].toObject()["token"];
        Backend->setCursorPosition(0, 0); Backend->replace("new"); const auto Before = Text->Content();
        Window.Handle({{"action", "clipboardResult"}, {"token", Token}, {"accepted", true}, {"text", "stale"}}); QCOMPARE(Text->Content(), Before);
    }
    void hostedSettingsAreVisibleAndNonBlocking()
    {
        QTemporaryDir Temp; qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([] { qApp->setProperty("documentViewsConfigDir", QVariant()); });
        auto* Window = new DocumentWorkspaceWidget(Temp.filePath("recovery"), true); Window->show();
        auto* Action = Window->findChild<QAction*>("documentPreferences"); QVERIFY(Action);
        Action->trigger();
        QPointer<DocumentSettingsDialog> Dialog;
        for (auto* Widget : QApplication::topLevelWidgets()) if (auto* Settings = qobject_cast<DocumentSettingsDialog*>(Widget)) Dialog = Settings;
        QVERIFY(Dialog); QVERIFY(Dialog->isVisible()); QVERIFY(!Dialog->parentWidget()); QCOMPARE(Dialog->windowModality(), Qt::NonModal);
        QVERIFY(!QApplication::activeModalWidget()); QVERIFY(Window->isEnabled());
        // 부모 없는 창도 작업 공간과 같은 지역 테마(제품 스타일 · 글꼴)로 그린다 — 호스트 앱 스타일이면 탭이 HC 보다 낮았다.
        QVERIFY(Dialog->findChild<QObject*>("documentLocalTheme", Qt::FindDirectChildrenOnly));
        QVERIFY(Dialog->style() != QApplication::style());
        auto* Tabs = Dialog->findChild<QTabWidget*>("textViewerTabs"); QVERIFY(Tabs);
        QCOMPARE(Tabs->tabBar()->style(), Dialog->style());
        QCOMPARE(Dialog->font().family(), Window->font().family());
        Action->trigger(); QVERIFY(Dialog->isVisible()); Dialog->reject(); QTRY_VERIFY(Dialog.isNull());
        Action->trigger(); for (auto* Widget : QApplication::topLevelWidgets()) if (auto* Settings = qobject_cast<DocumentSettingsDialog*>(Widget)) Dialog = Settings;
        QVERIFY(Dialog); delete Window; QVERIFY(Dialog.isNull());
    }
    void settingsPagesFitDefaultWidth()
    {
        // 기본 크기에서 어느 페이지 · 탭도 가로로 잘리지 않는다(단축키 페이지 · EPUB 탭 일곱 개). 격리 호스트처럼 창을 만든 뒤
        // 제품 화면 글꼴(15 px)을 걸어도 같다. EPUB 탭은 줄임표 · 넘김 단추 없이 모두 보인다.
        QTemporaryDir Temp; qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([] { qApp->setProperty("documentViewsConfigDir", QVariant()); });
        const auto Nested = [](QWidget* Widget, QWidget* Root) {
            for (auto* Up = Widget->parentWidget(); Up && Up != Root; Up = Up->parentWidget()) if (qobject_cast<QScrollArea*>(Up)) return true;
            return false;
        };
        for (const int Px : {13, 15}) {
            DocumentSettingsDialog Dialog(UnifiedConfig::FileName(Temp.path()), {});
            QFont Font(QStringLiteral("Malgun Gothic")); Font.setPixelSize(Px); Dialog.setFont(Font);
            Dialog.show(); QVERIFY(QTest::qWaitForWindowExposed(&Dialog));
            QVERIFY(Dialog.width() >= 900);
            auto* List = Dialog.findChild<QListWidget*>("settingsCategories"); QVERIFY(List);
            const auto Check = [&](const QString& Where) {
                QCoreApplication::processEvents(); QCoreApplication::processEvents();
                for (auto* Scroll : Dialog.findChildren<QScrollArea*>()) {
                    if (!Scroll->isVisible() || !Scroll->widget() || Nested(Scroll, &Dialog)) continue;
                    QVERIFY2(Scroll->horizontalScrollBar()->maximum() == 0,
                        qPrintable(QString("%1 px · %2 · %3 px 넘침").arg(Px).arg(Where).arg(Scroll->horizontalScrollBar()->maximum())));
                }
            };
            for (int Row = 0; Row < List->count(); ++Row) {
                List->setCurrentRow(Row);
                Check(List->item(Row)->text());
                for (auto* Tabs : Dialog.findChildren<QTabWidget*>()) {
                    if (!Tabs->isVisible() || Nested(Tabs, &Dialog)) continue;
                    for (int Index = 0; Index < Tabs->count(); ++Index) { Tabs->setCurrentIndex(Index); Check(List->item(Row)->text() + " › " + Tabs->tabText(Index)); }
                }
            }
            auto* Reading = Dialog.findChild<QWidget*>("epubGlobalSettings")->findChild<QTabWidget*>(); QVERIFY(Reading);
            QVERIFY(!Reading->usesScrollButtons()); QCOMPARE(Reading->elideMode(), Qt::ElideNone);
            Dialog.ShowPage("epub"); QCoreApplication::processEvents();
            QVERIFY(Reading->tabBar()->tabRect(Reading->count() - 1).right() < Reading->tabBar()->width());
        }
    }
    void reStructuredTextSettingsPage()
    {
        // 시안 ⑤: 마크다운 아래 reStructuredText 페이지, 탭 셋( 보기 · 미리보기 / 자동완성 · 언어 서버 / Python 환경 ).
        QTemporaryDir Temp, Runtime; qApp->setProperty("documentViewsConfigDir", Temp.path());
        qputenv("HC_RST_RUNTIME_DIR", Runtime.path().toUtf8());
        const auto Restore = qScopeGuard([] { qApp->setProperty("documentViewsConfigDir", QVariant()); qunsetenv("HC_RST_RUNTIME_DIR"); });
        const auto Path = UnifiedConfig::FileName(Temp.path());
        DocumentSettingsDialog Dialog(Path, {});
        auto* List = Dialog.findChild<QListWidget*>("settingsCategories"); QVERIFY(List);
        QCOMPARE(List->count(), 10); QCOMPARE(List->item(5)->text(), QObject::tr("마크다운")); QCOMPARE(List->item(6)->text(), QString("reStructuredText"));
        Dialog.ShowPage("rst"); QCOMPARE(List->currentRow(), 6);
        Dialog.ShowPage("image"); QCOMPARE(List->currentRow(), 7);
        Dialog.ShowPage("rst");
        auto* Tabs = Dialog.findChild<QTabWidget*>("rstSettingsTabs"); QVERIFY(Tabs); QCOMPARE(Tabs->count(), 3);
        // 기본값.
        auto* Sync = Dialog.findChild<QCheckBox*>("documentViews/rst/scrollSync"); QVERIFY(Sync); QVERIFY(Sync->isChecked());
        auto* Delay = Dialog.findChild<QSpinBox*>("documentViews/rst/debounceMs"); QVERIFY(Delay); QCOMPARE(Delay->value(), 600);
        auto* Depth = Dialog.findChild<QSpinBox*>("documentViews/rst/outlineDepth"); QVERIFY(Depth); QCOMPARE(Depth->value(), 3);
        auto* Acquire = Dialog.findChild<QComboBox*>("documentViews/rst/python/uvAcquire"); QVERIFY(Acquire); QCOMPARE(Acquire->currentData().toString(), QString("ask"));
        auto* Build = Dialog.findChild<QLineEdit*>("documentViews/rst/buildDirName"); QVERIFY(Build); QCOMPARE(Build->text(), QString("_build/hypereditor"));
        auto* Server = Dialog.findChild<QCheckBox*>("documentViews/rst/languageServer"); QVERIFY(Server); QVERIFY(Server->isChecked());
        auto* Editor = Dialog.findChild<QComboBox*>("documentViews/rst/editorMode"); QVERIFY(Editor); QCOMPARE(Editor->currentData().toString(), QString("split"));
        // 직접 지정한 uv 를 켜야 경로를 넣을 수 있다.
        auto* UseUv = Dialog.findChild<QCheckBox*>("documentViews/rst/python/useExternalUv"); QVERIFY(UseUv); QVERIFY(!UseUv->isChecked());
        auto* UvPath = Dialog.findChild<QLineEdit*>("documentViews/rst/python/externalUvPath"); QVERIFY(UvPath);
        QTRY_VERIFY(!UvPath->isEnabled()); UseUv->setChecked(true); QVERIFY(UvPath->isEnabled()); UseUv->setChecked(false);
        // Python 환경: 구성되지 않은 빈 폴더를 본다. 설정창을 여는 것만으로 그 폴더에 파일이 생기지 않는다.
        auto* Folder = Dialog.findChild<QLabel*>("rstEnvFolder"); QVERIFY(Folder);
        QTRY_COMPARE(QDir::cleanPath(QDir::fromNativeSeparators(Folder->text())), QDir::cleanPath(Runtime.path()));
        QVERIFY(Dialog.findChild<QPushButton*>("rstEnvConfigure")); QVERIFY(Dialog.findChild<QPushButton*>("rstEnvRemove"));
        QVERIFY(QDir(Runtime.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty());
        // 적용하면 파일에 적힌다.
        Sync->setChecked(false); Delay->setValue(900); Acquire->setCurrentIndex(Acquire->findData("never")); Build->setText("_build/preview");
        QVERIFY(Dialog.Apply());
        {
            ::AppSettings Stored;
            QCOMPARE(Stored.value("rst/scrollSync").toBool(), false); QCOMPARE(Stored.value("rst/debounceMs").toInt(), 900);
            QCOMPARE(Stored.value("rst/python/uvAcquire").toString(), QString("never")); QCOMPARE(Stored.value("rst/buildDirName").toString(), QString("_build/preview"));
        }
        // [기본값]은 이 페이지의 값만 되돌린다.
        Dialog.findChild<QSpinBox*>("documentViews/textView/tabWidth")->setValue(7);
        auto* Buttons = Dialog.findChild<QDialogButtonBox*>("settingsButtons"); QVERIFY(Buttons);
        auto* Defaults = Dialog.findChild<QPushButton*>("settingsDefaults"); QVERIFY(Defaults);
        Defaults->click();
        QVERIFY(Sync->isChecked()); QCOMPARE(Delay->value(), 600); QCOMPARE(Acquire->currentData().toString(), QString("ask")); QCOMPARE(Build->text(), QString("_build/hypereditor"));
        QCOMPARE(Dialog.findChild<QSpinBox*>("documentViews/textView/tabWidth")->value(), 7);
        // Ctrl+N 동작에 reStructuredText 문서 바로 만들기.
        auto* NewAction = Dialog.findChild<QComboBox*>("documentViews/common/newDocumentAction"); QVERIFY(NewAction); QVERIFY(NewAction->findData("rst") >= 0);
        // Captures for review against the prototype: set HC_PREFERENCES_SCREENSHOT_DIR to a folder.
        if (const auto Shots = qEnvironmentVariable("HC_PREFERENCES_SCREENSHOT_DIR"); !Shots.isEmpty()) {
            QDir().mkpath(Shots); Dialog.resize(1000, 900); Dialog.show(); Dialog.ShowPage("rst");
            for (int Tab = 0; Tab < Tabs->count(); ++Tab) {
                Tabs->setCurrentIndex(Tab); QTest::qWait(150);
                QVERIFY(Dialog.grab().save(QDir(Shots).filePath(QString("rst-%1.png").arg(Tab))));
            }
        }
    }
    void dialogCancelApplyAndLiveDocuments()
    {
        QTemporaryDir Temp; qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([] { qApp->setProperty("documentViewsConfigDir", QVariant()); });
        const auto Path = UnifiedConfig::FileName(Temp.path());
        Write(Temp.filePath("sample.txt"), "base\r\ntext\r\n");
        DocumentWorkspaceWidget Window(Temp.filePath("recovery")); Window.show();
        const auto Id = Window.Handle({{"action", "open"}, {"path", Temp.filePath("sample.txt")}})["documentId"].toString(); QVERIFY(!Id.isEmpty());
        QTRY_VERIFY(Window.IsIdle()); auto* Text = Window.findChild<QTextView*>(); QVERIFY(Text);
        Window.Handle({{"action", "replaceText"}, {"documentId", Id}, {"text", "edited\r\ntext\r\n"}});
        const auto Content = Text->Content(); const auto Before = Read(Path);
        { DocumentSettingsDialog Dialog(Path, Window.findChildren<QAction*>()); QCOMPARE(Dialog.findChild<QListWidget*>("settingsCategories")->count(), 10);
          // 탐색기 · 워크스페이스(설계 8.2)는 8, 마지막 범주 SQLite(설계 261113 4.5)는 9.
          Dialog.ShowPage("explorer"); QCOMPARE(Dialog.findChild<QListWidget*>("settingsCategories")->currentRow(), 8);
          Dialog.ShowPage("sqlite"); QCOMPARE(Dialog.findChild<QListWidget*>("settingsCategories")->currentRow(), 9);
          QVERIFY(Dialog.findChild<QComboBox*>("documentViews/sqlite/font/grid")); QVERIFY(Dialog.findChild<QTabWidget*>("sqliteSettingsTabs"));
          // 시안 순서: 편집기 · 글꼴 · 실행 · 기록 · … · 암호화 (SEE). 실행 탭의 행 제한 기본값은 1,000(0 = 모두).
          { auto* Tabs = Dialog.findChild<QTabWidget*>("sqliteSettingsTabs"); QCOMPARE(Tabs->tabText(0), QString("편집기")); QCOMPARE(Tabs->tabText(1), QString("글꼴"));
            QCOMPARE(Tabs->tabText(2), QString("실행 · 기록")); QCOMPARE(Tabs->tabText(Tabs->count() - 1), QString("암호화 (SEE)"));
            auto* Limit = Dialog.findChild<QSpinBox*>("documentViews/sqlite/run/rowLimit"); QVERIFY(Limit); QCOMPARE(Limit->value(), 1000);
            QVERIFY(Dialog.findChild<QCheckBox*>("documentViews/sqlite/run/confirmUnboundedWrite")->isChecked());
            QCOMPARE(Dialog.findChild<QComboBox*>("documentViews/sqlite/run/currentScope")->currentData().toString(), QString("selection"));
            // 암호화 (SEE): ‘SEE 설정’ · ‘비밀번호 관리’ 세그먼트(설계 4.5 · 8.3). ShowPage("sqlite-keys") 는 비밀번호 관리를 연다.
            QCOMPARE(Dialog.findChild<QComboBox*>("documentViews/sqlite/see/keyFormat")->currentData().toString(), QString("textkey"));
            QVERIFY(Dialog.findChild<QCheckBox*>("documentViews/sqlite/see/trySavedKeys")->isChecked());
            QVERIFY(!Dialog.findChild<QCheckBox*>("documentViews/sqlite/see/saveByDefault")->isChecked());
            QVERIFY(Dialog.findChild<QCheckBox*>("documentViews/sqlite/quickView/useSavedKeys")->isChecked());
            auto* SeeStack = Dialog.findChild<QStackedWidget*>("sqliteSeeStack"); QVERIFY(SeeStack); QCOMPARE(SeeStack->currentIndex(), 0);
            Dialog.ShowPage("explorer"); Dialog.ShowPage("sqlite-keys");
            QCOMPARE(Dialog.findChild<QListWidget*>("settingsCategories")->currentRow(), 9); QCOMPARE(Tabs->currentIndex(), Tabs->count() - 1);
            QCOMPARE(SeeStack->currentIndex(), 1); QVERIFY(Dialog.findChild<QTreeWidget*>("sqliteKeysList"));
            QVERIFY(Dialog.findChild<QLabel*>("sqliteKeysTitle")->text().startsWith(QString("저장한 키"))); }
          Dialog.ShowPage("explorer");
          QVERIFY(Dialog.findChild<QCheckBox*>("documentViews/explorer/autoReveal")); QVERIFY(Dialog.findChild<QComboBox*>("documentViews/workspace/stateLocation"));
          QVERIFY(Dialog.findChild<QListWidget*>("workspaceAncestorChoices"));
          Dialog.findChild<QSpinBox*>("documentViews/textView/tabWidth")->setValue(7); Dialog.reject(); }
        QCOMPARE(Read(Path), Before);
        DocumentSettingsDialog Dialog(Path, Window.findChildren<QAction*>());
        Dialog.findChild<QSpinBox*>("documentViews/textView/tabWidth")->setValue(7);
        Dialog.findChild<QFontComboBox*>("documentViews/textView/fontFamily")->setCurrentFont(QFont("Consolas"));
        Dialog.findChild<QSpinBox*>("documentViews/textView/fontSize")->setValue(15);
        { auto* Mode = Dialog.findChild<QComboBox*>("appearance/documentWorkspace/themeMode"); Mode->setCurrentIndex(Mode->findData("dark")); }
        QVERIFY(Dialog.Apply()); QTRY_COMPARE(Text->tabWidth(), 7); QCOMPARE(Text->Content(), Content); QVERIFY(static_cast<ScintillaQtDirectBackend*>(Text->Backend())->Send(SCI_CANUNDO));
        QCOMPARE(Text->editorFont().pointSize(), 15);
        QTRY_COMPARE(Window.ChromeSettings()["themeMode"].toString(), QString("dark"));
        Window.ApplyChromeSettings({{"schemaVersion", 1}, {"themeMode", "dark"}}); QCOMPARE(Text->editorFont().pointSize(), 15);
        auto* Key = Dialog.findChild<QKeySequenceEdit*>("documentViews/shortcuts/bindings/file.save"); QVERIFY(Key);
        Key->setKeySequence(QKeySequence("Ctrl+O")); QVERIFY(!Dialog.Apply());
        Key->setKeySequence(QKeySequence()); QVERIFY(Dialog.Apply());
        QTRY_VERIFY(Window.findChild<QAction*>("saveDocument")->shortcut().isEmpty());
        Key->setKeySequence(QKeySequence("Ctrl+Alt+S")); QVERIFY(Dialog.Apply());
        auto* SaveAction = Window.findChild<QAction*>("saveDocument");
        QTRY_COMPARE(SaveAction->shortcut(), QKeySequence("Ctrl+Alt+S"));
        QSignalSpy Saved(SaveAction, &QAction::triggered);
        Window.activateWindow(); Text->Backend()->widget()->setFocus(); QTest::qWait(100);
        QTest::keyClick(Text->Backend()->widget(), Qt::Key_S, Qt::ControlModifier); QCOMPARE(Saved.count(), 0);
        QTest::keyClick(Text->Backend()->widget(), Qt::Key_S, Qt::ControlModifier | Qt::AltModifier); QTRY_COMPARE(Saved.count(), 1);
        QTRY_VERIFY(Window.IsIdle()); QCOMPARE(Read(Temp.filePath("sample.txt")), Content.toUtf8());
        QVERIFY(!QFileInfo::exists(Temp.filePath("document-views.ini")));
        const auto Screenshots = qEnvironmentVariable("HC_PREFERENCES_SCREENSHOT_DIR");
        if (!Screenshots.isEmpty()) {
            QDir().mkpath(Screenshots); Dialog.show();
            for (int Page = 0; Page < 3; ++Page) {
                Dialog.findChild<QListWidget*>("settingsCategories")->setCurrentRow(Page); QTest::qWait(100);
                QVERIFY(Dialog.grab().save(QDir(Screenshots).filePath(QString("page-%1.png").arg(Page))));
                if (Page == 1) for (auto* Scroll : Dialog.findChildren<QScrollArea*>()) if (Scroll->isVisible()) {
                    Scroll->verticalScrollBar()->setValue(Scroll->verticalScrollBar()->maximum()); QTest::qWait(50);
                    QVERIFY(Dialog.grab().save(QDir(Screenshots).filePath("page-1-bottom.png")));
                }
            }
        }
    }
};
int main(int Argc, char** Argv)
{
    QApplication App(Argc, Argv); App.setAttribute(Qt::AA_Use96Dpi, true);
    if (App.arguments().contains("--probe-dpr")) {
        std::cout << App.primaryScreen()->devicePixelRatio() << std::endl; return 0;
    }
    DocumentPreferencesTests Tests; const int Result = QTest::qExec(&Tests, Argc, Argv);
    hc::startup::Flush(); return Result;
}
#include "tstDocumentPreferences.moc"
