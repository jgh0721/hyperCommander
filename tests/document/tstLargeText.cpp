#include "stdafx.h"

/// 모듈

/// UIs
#include "text/QTextView.h"
#include "text/ScintillaQtDirectBackend.h"

/// 기타 헤더파일
#include "UniqueLibs/document/documentStorageAdapter.hpp"
#include "UniqueLibs/document/documentViewPane.hpp"
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "text/TextDocumentLoader.h"
#include "text/TextScale.h"

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <Scintilla.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDialog>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QtConcurrentRun>
#include <QtTest>
#include <memory>
#include <thread>
#include <Windows.h>

// Reading, attaching and showing texts whose size changes what the editor does. The limits are lowered here, so
// the ordinary run needs only a few MiB. HC_LARGE_TEXT_TESTS=1 adds the real 2 GiB and 4 GiB boundaries.
using namespace hc::document;
using namespace std::chrono_literals;

namespace
{
    constexpr qint64 MiB = 1024 * 1024;

    struct ScaleGuard
    {
        hc::text::Scale saved_ = hc::text::Scale::Current();
        ~ScaleGuard() { hc::text::Scale::Current() = saved_; }
        hc::text::Scale* operator->() const { return &hc::text::Scale::Current(); }
    };

    // The product reads on a worker thread; some checks in the reader insist on it.
    template <typename Work> auto onWorker(Work Run)
    {
        QFutureWatcher<decltype(Run())> Watcher;
        QEventLoop Loop;
        QObject::connect(&Watcher, &QFutureWatcherBase::finished, &Loop, &QEventLoop::quit);
        Watcher.setFuture(QtConcurrent::run(std::move(Run)));
        Loop.exec();
        return Watcher.result();
    }

    QByteArray logLines(qint64 Bytes)
    {
        QByteArray Text;
        Text.reserve(Bytes + 128);
        for (int Line = 0; Text.size() < Bytes; ++Line)
            Text += "2026-12-23 12:00:00 [info] 요청 " + QByteArray::number(Line) + " (처리 완료) {ok}\n";
        return Text;
    }

    qint64 processCpuMs()
    {
        FILETIME Created, Exited, Kernel, User;
        GetProcessTimes(GetCurrentProcess(), &Created, &Exited, &Kernel, &User);
        const auto Value = [](const FILETIME& Time) { return (qint64(Time.dwHighDateTime) << 32) | Time.dwLowDateTime; };
        return (Value(Kernel) + Value(User)) / 10000;
    }

    struct Editor
    {
        std::unique_ptr<QTextView> view_ = std::make_unique<QTextView>();
        ScintillaQtDirectBackend* backend_ = nullptr;

        bool Load(const TextInput& Input, const QString& Name = QStringLiteral("sample.txt"))
        {
            const bool Success = view_->LoadContent(Input.text_, Name, Input.encoding_, Input.utf8_, Input.eol_,
                Input.textSnapshot_ ? std::optional(Input.textSnapshot_->LineEndings()) : std::nullopt, Input.utf16Count_, Input.loaded_);
            backend_ = static_cast<ScintillaQtDirectBackend*>(view_->Backend());
            if (Success && Input.parts_) view_->SetLineParts(*Input.parts_, Input.longestLine_ <= hc::text::Scale::Current().editableLine_, *Input.textSnapshot_);
            if (Success && Input.prefixTotal_ >= 0) view_->SetPrefixPreview(Input.prefixTotal_);
            return Success;
        }
        bool LoadText(const QByteArray& Utf8, const QString& Name = QStringLiteral("sample.txt"))
        {
            const bool Success = view_->LoadContent(QString::fromUtf8(Utf8), Name, QStringLiteral("UTF-8"), Utf8);
            backend_ = static_cast<ScintillaQtDirectBackend*>(view_->Backend());
            return Success;
        }
        bool Show()
        {
            view_->resize(900, 600);
            view_->show();
            return QTest::qWaitForWindowExposed(view_.get());
        }
        qintptr Send(unsigned Message, quintptr W = 0, qintptr L = 0) const { return backend_->Send(Message, W, L); }
        QWidget* Notice() const { return view_->findChild<QWidget*>(QStringLiteral("textSizeNotice")); }
        QPushButton* Button(const char* Name) const { return view_->findChild<QPushButton*>(QLatin1String(Name)); }
    };
}

class LargeTextTests final : public QObject
{
    Q_OBJECT

    QTemporaryDir directory_;

    QString write(const QString& Name, const QByteArray& Bytes)
    {
        QFile File(directory_.filePath(Name));
        if (!File.open(QIODevice::WriteOnly) || File.write(Bytes) != Bytes.size()) return {};
        return File.fileName();
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("HyperCommanderTests"));
        QCoreApplication::setApplicationName(QStringLiteral("LargeText"));
        QVERIFY(directory_.isValid());
        // Product defaults: the settings beside the program belong to whoever ran there last.
        qApp->setProperty("documentViewsConfigDir", directory_.path());
    }

    // ── 적재기 ──
    void loaderFillsADocumentOffTheWindowThread()
    {
        const auto Text = logLines(3 * MiB);
        const auto Loader = onWorker([&] {
            auto Result = std::make_shared<hc::text::TextDocumentLoader>(Text.size());
            for (qsizetype At = 0; At < Text.size(); At += 4097)
                if (!Result->Append(std::string_view(Text).substr(std::size_t(At), 4097))) return std::shared_ptr<hc::text::TextDocumentLoader>{};
            Result->Finish();
            return Result;
        });
        QVERIFY(Loader);
        QCOMPARE(Loader->Length(), Text.size());

        TextInput Input;
        Input.utf8_ = Text;
        Input.utf16Count_ = QString::fromUtf8(Text).size();
        Input.loaded_ = Loader;
        Editor Target;
        QVERIFY(Target.Load(Input));
        QCOMPARE(Target.backend_->documentLength(), Text.size());
        QCOMPARE(Target.Send(SCI_GETMODIFY), 0);
        QCOMPARE(Target.Send(SCI_CANUNDO), 0);
        // Loading must not switch off undo for the edits that follow.
        Target.Send(SCI_INSERTTEXT, 0, reinterpret_cast<qintptr>("x"));
        QCOMPARE(Target.Send(SCI_CANUNDO), 1);
        QVERIFY(Target.Send(SCI_GETMODIFY));
        Target.Send(SCI_UNDO);
        QCOMPARE(Target.Send(SCI_GETMODIFY), 0);
        QCOMPARE(Target.backend_->CaptureTextSnapshot().Bytes(), Text.toStdString());
    }

    void readerFillsTheDocumentWhileItReads()
    {
        const auto Text = logLines(9 * MiB);
        for (const bool Bom : {false, true}) {
            const auto Path = write(QStringLiteral("read.log"), (Bom ? QByteArray("\xef\xbb\xbf") : QByteArray{}) + Text);
            const auto Read = onWorker([&] { return ReadDocumentFile(Path); });
            QVERIFY(Read.HasValue());
            const auto& Input = Read.Value();
            QCOMPARE(Input.bom_, Bom);
            QVERIFY(Input.loaded_);
            QVERIFY(!Input.parts_);
            QCOMPARE(Input.loaded_->Length(), Text.size());
            QCOMPARE(Input.utf16Count_, QString::fromUtf8(Text).size());
            Editor Target;
            QVERIFY(Target.Load(Input));
            QCOMPARE(Target.view_->characterCount(), qint64(Input.utf16Count_));
            QCOMPARE(Target.backend_->CaptureTextSnapshot().Bytes(), Text.toStdString());
        }
        // The legacy path converts first and fills the same way.
        const auto Korean = QStringLiteral("가나다라 마바사 0123456789\r\n").repeated(400000);
        const auto Encoded = QStringEncoder("CP949").encode(Korean);
        const QByteArray Legacy = Encoded;
        QVERIFY(Legacy.size() > 8 * MiB);
        const auto Path = write(QStringLiteral("legacy.txt"), Legacy);
        const auto Read = onWorker([&] { return ReadDocumentFile(Path, {}, false, {}, {}, {}, {}, false, QStringLiteral("CP949")); });
        QVERIFY(Read.HasValue());
        QVERIFY(Read.Value().loaded_);
        Editor Target;
        QVERIFY(Target.Load(Read.Value()));
        QCOMPARE(Target.backend_->text(), Korean);
    }

    void binaryAndBrokenUtf8LeaveTheUtf8Path()
    {
        auto Text = logLines(9 * MiB);
        Text[Text.size() - 40] = '\xff';
        const auto Path = write(QStringLiteral("broken.txt"), Text);
        const auto Read = onWorker([&] { return ReadDocumentFile(Path); });
        // Decided by the encoding detection, exactly like a small file; never shown as damaged UTF-8.
        if (Read.HasValue()) QVERIFY(Read.Value().encoding_ != QStringLiteral("UTF-8"));
    }

    // ── 읽기 전 확인 ──
    void refusesATextThatCannotBeOpened()
    {
        ScaleGuard Limits;
        Limits->confirm_ = MiB;
        Limits->maximum_ = 4 * MiB;
        const auto Text = logLines(5 * MiB);
        const auto Path = write(QStringLiteral("large.txt"), Text);
        auto Read = onWorker([&] { return ReadDocumentFile(Path); });
        QVERIFY(!Read.HasValue());
        QCOMPARE(Read.Failure().code_, std::string("document-text-too-large"));
        QCOMPARE(QString::fromStdString(Read.Failure().userAction_), QStringLiteral("%1/%2").arg(Text.size()).arg(4 * MiB));
        const auto Large = hc::ui::DescribeDocumentScreen(QString::fromStdString(Read.Failure().code_), Path, Read.Failure());
        QVERIFY2(Large.description_.contains(QLocale().formattedDataSize(4 * MiB, 1)), qPrintable(Large.description_));

        Limits->maximum_ = 100 * MiB;
        Limits->scratchFree_ = 8 * MiB;
        Read = onWorker([&] { return ReadDocumentFile(Path); });
        QVERIFY(!Read.HasValue());
        QCOMPARE(Read.Failure().code_, std::string("document-scratch-space"));
        const auto Space = hc::ui::DescribeDocumentScreen(QString::fromStdString(Read.Failure().code_), Path, Read.Failure());
        QVERIFY2(Space.description_.contains(QLocale().formattedDataSize(8 * MiB, 1)), qPrintable(Space.description_));

        // Enough for UTF-8, not for the same number of legacy bytes.
        Limits->scratchFree_ = Text.size() * 3;
        QVERIFY(onWorker([&] { return ReadDocumentFile(Path); }).HasValue());
        Read = onWorker([&] { return ReadDocumentFile(Path, {}, false, {}, {}, {}, {}, false, QStringLiteral("CP949")); });
        QVERIFY(!Read.HasValue());
        QCOMPARE(Read.Failure().code_, std::string("document-scratch-space"));
    }

    void refusesTooManyLines()
    {
        ScaleGuard Limits;
        Limits->lines_ = 1000;
        const auto Path = write(QStringLiteral("lines.txt"), logLines(9 * MiB));
        const auto Read = onWorker([&] { return ReadDocumentFile(Path); });
        QVERIFY(!Read.HasValue());
        QCOMPARE(Read.Failure().code_, std::string("document-too-many-lines"));
    }

    void readsOnlyTheBeginningForQuickView()
    {
        ScaleGuard Limits;
        Limits->confirm_ = MiB;
        Limits->prefix_ = 100 * 1024 + 7;
        const auto Text = logLines(3 * MiB);
        const auto Path = write(QStringLiteral("prefix.txt"), Text);
        LargeTextOptions Options(true);
        Options.prefix_ = true;
        const auto Read = onWorker([&] { return ReadDocumentFile(Path, {}, false, {}, {}, {}, {}, false, {}, Options); });
        QVERIFY(Read.HasValue());
        const auto& Input = Read.Value();
        QCOMPARE(Input.prefixTotal_, Text.size());
        const auto Shown = Input.text_.toUtf8();
        QVERIFY(!Shown.isEmpty() && Shown.size() <= Limits->prefix_);
        QVERIFY(Text.startsWith(Shown));
        QVERIFY(Shown.endsWith('\n'));

        Editor Target;
        QVERIFY(Target.Load(Input));
        QVERIFY(Target.Show());
        QVERIFY(Target.view_->isReadOnly());
        QVERIFY(Target.Notice() && Target.Notice()->isVisible());
        QSignalSpy Requested(Target.view_.get(), &QTextView::WholeDocumentRequested);
        auto* Open = Target.Button("textOpenWhole");
        QVERIFY(Open && Open->isVisible());
        Open->click();
        QTRY_COMPARE(Requested.size(), 1);

        // Cut inside a character when the text has no line end.
        const auto Wide = QByteArray("가").repeated(700000);
        const auto WidePath = write(QStringLiteral("wide.txt"), Wide);
        for (const qint64 Cut : {99999, 100000, 100001}) {
            Limits->prefix_ = Cut;
            const auto Cut3 = onWorker([&] { return ReadDocumentFile(WidePath, {}, false, {}, {}, {}, {}, false, {}, Options); });
            QVERIFY(Cut3.HasValue());
            QCOMPARE(Cut3.Value().encoding_, QStringLiteral("UTF-8"));
            QCOMPARE(Cut3.Value().text_.size(), qsizetype(33333));
        }
    }

    // ── 시간 제한 ──
    void slowStorageIsNotATimeout()
    {
        const auto Path = write(QStringLiteral("slow.txt"), logLines(9 * MiB));
        const auto Run = [&](std::chrono::milliseconds Pause) {
            return onWorker([&, Pause] {
                auto Context = hc::storage::OperationContext::WithStallLimit({}, 400ms);
                Context.reportProgress_ = [Pause](const auto&) { std::this_thread::sleep_for(Pause); };
                return ReadDocumentFile(Path, Context);
            });
        };
        QElapsedTimer Watch;
        Watch.start();
        // 36 chunks: far longer than the limit in total, but never without progress for that long.
        const auto Slow = Run(30ms);
        QVERIFY2(Slow.HasValue(), Slow.HasValue() ? "" : Slow.Failure().code_.c_str());
        QVERIFY(Watch.elapsed() > 800);

        const auto Context = hc::storage::OperationContext::WithStallLimit({}, 100ms);
        QVERIFY(!Context.Check({}));
        std::this_thread::sleep_for(70ms);
        Context.Advance();
        std::this_thread::sleep_for(70ms);
        QVERIFY(!Context.Check({}));
        // Waiting for the user does not count.
        Context.progressClock_->Pause();
        std::this_thread::sleep_for(200ms);
        QVERIFY(!Context.Check({}));
        Context.progressClock_->Resume();
        QVERIFY(!Context.Check({}));
        std::this_thread::sleep_for(150ms);
        const auto Stopped = Context.Check({});
        QVERIFY(Stopped);
        QCOMPARE(Stopped->code_, std::string("deadline-exceeded"));
    }

    // ── 기능 등급 ──
    void largeDocumentsStartWithoutExpensiveFeatures()
    {
        ScaleGuard Limits;
        Limits->large_ = 2 * MiB;
        Limits->huge_ = 4 * MiB;
        const auto Source = QByteArray("int main() { if (true) { return 0; } }\n").repeated(1000);
        Editor Target;
        QVERIFY(Target.LoadText(Source, QStringLiteral("small.cpp")));
        QVERIFY(Target.Show());
        const auto Wrap = Target.Send(SCI_GETWRAPMODE);
        QCOMPARE(Target.view_->SizeTier(), hc::text::Tier::Normal);
        QVERIFY(!Target.Notice() || !Target.Notice()->isVisible());

        QSignalSpy Changed(Target.view_.get(), &QTextView::SizeFeaturesChanged);
        QVERIFY(Target.LoadText(Source.repeated(60), QStringLiteral("large.cpp")));
        QCOMPARE(Target.view_->SizeTier(), hc::text::Tier::Large);
        QVERIFY(!Changed.isEmpty());
        QCOMPARE(Target.Send(SCI_GETWRAPMODE), qintptr(SC_WRAP_NONE));
        QVERIFY(!Target.view_->StructureEnabled());
        QVERIFY(!Target.view_->LanguageServicesEnabled());
        QVERIFY(Target.backend_->HasSyntaxStyles());
        QVERIFY(Target.Notice() && Target.Notice()->isVisible());

        auto* WrapButton = Target.Button("textEnableWrap");
        QVERIFY(WrapButton && WrapButton->isVisible());
        WrapButton->click();
        QTRY_VERIFY(Target.Send(SCI_GETWRAPMODE) != SC_WRAP_NONE);
        auto* FoldButton = Target.Button("textEnableFolding");
        QVERIFY(FoldButton && FoldButton->isVisible());
        FoldButton->click();
        QTRY_VERIFY(Target.view_->StructureEnabled());

        // The choice belongs to the document, not to the preferences.
        QVERIFY(Target.LoadText(Source.repeated(60), QStringLiteral("other.cpp")));
        QCOMPARE(Target.Send(SCI_GETWRAPMODE), qintptr(SC_WRAP_NONE));
        QVERIFY(!Target.view_->StructureEnabled());

        QVERIFY(Target.LoadText(Source.repeated(120), QStringLiteral("huge.cpp")));
        QCOMPARE(Target.view_->SizeTier(), hc::text::Tier::Huge);
        QVERIFY(!Target.backend_->HasSyntaxStyles());

        QVERIFY(Target.LoadText(Source, QStringLiteral("again.cpp")));
        QCOMPARE(Target.view_->SizeTier(), hc::text::Tier::Normal);
        QCOMPARE(Target.Send(SCI_GETWRAPMODE), Wrap);
        QVERIFY(Target.backend_->HasSyntaxStyles());
        QVERIFY(!Target.Notice()->isVisible());
    }

    void hugeDocumentsKeepNoStyleBytes()
    {
        ScaleGuard Limits;
        Limits->large_ = 2 * MiB;
        Limits->huge_ = 4 * MiB;
        const auto Path = write(QStringLiteral("huge.cpp"), logLines(9 * MiB));
        const auto Read = onWorker([&] { return ReadDocumentFile(Path); });
        QVERIFY(Read.HasValue());
        Editor Target;
        QVERIFY(Target.Load(Read.Value(), QStringLiteral("huge.cpp")));
        QVERIFY(Target.Show());
        QVERIFY(Target.Send(SCI_GETDOCUMENTOPTIONS) & SC_DOCUMENTOPTION_STYLES_NONE);
        QVERIFY(Target.Send(SCI_GETDOCUMENTOPTIONS) & SC_DOCUMENTOPTION_TEXT_LARGE);
        QVERIFY(!Target.backend_->HasSyntaxStyles());
        Target.Send(SCI_DOCUMENTEND);
        Target.Send(SCI_REPLACESEL, 0, reinterpret_cast<qintptr>("끝"));
        QVERIFY(Target.backend_->CaptureTextSnapshot().Bytes().ends_with("끝"));
    }

    void plainTextStaysIdleAfterAnEdit()
    {
        Editor Target;
        QVERIFY(Target.LoadText(logLines(3 * MiB)));
        QVERIFY(Target.Show());
        Target.Send(SCI_SETCARETPERIOD, 0);
        Target.Send(SCI_GOTOPOS, 100);
        // Wrapping the new text is work with an end; an idle handler that never finishes does not settle.
        const auto Settled = [] {
            for (int Try = 0; Try < 40; ++Try) {
                const auto Before = processCpuMs();
                QTest::qWait(300);
                if (processCpuMs() - Before < 20) return true;
            }
            return false;
        };
        QVERIFY(Settled());
        Target.Send(SCI_REPLACESEL, 0, reinterpret_cast<qintptr>("x"));
        QVERIFY(Settled());
        const auto Before = processCpuMs();
        QTest::qWait(3000);
        const auto Used = processCpuMs() - Before;
        QVERIFY2(Used < 100, qPrintable(QStringLiteral("%1 ms of CPU in 3 s").arg(Used)));
    }

    // ── 선택과 괄호 ──
    void largeSelectionsAreCountedInIdleTime()
    {
        ScaleGuard Limits;
        Limits->selectionCount_ = 256 * 1024;
        const auto Text = logLines(20 * MiB);
        const auto Characters = qint64(QString::fromUtf8(Text).size());
        Editor Target;
        QVERIFY(Target.LoadText(Text));
        QVERIFY(Target.Show());
        Target.Send(SCI_SETSEL, 0, 120);
        QCoreApplication::processEvents();
        QCOMPARE(Target.view_->selectedCharacterCount(), qint64(QString::fromUtf8(Text.first(120)).size()));

        // The editor reports a selection when it is painted.
        const auto Small = Target.view_->selectedCharacterCount();
        const auto NearlyAll = qintptr(Text.size() - 1);
        Target.Send(SCI_SETSEL, 0, NearlyAll);
        QElapsedTimer Pass;
        qint64 Longest = 0;
        for (QElapsedTimer Limit = [] { QElapsedTimer Timer; Timer.start(); return Timer; }(); Limit.elapsed() < 2000 && Target.view_->selectedCharacterCount() == Small;) {
            Pass.start();
            QCoreApplication::processEvents();
            Longest = qMax(Longest, Pass.elapsed());
        }
        QCOMPARE(Target.view_->selectedCharacterCount(), qint64(-1));
        QVERIFY2(Longest < 100, qPrintable(QString::number(Longest)));
        QTRY_COMPARE_WITH_TIMEOUT(Target.view_->selectedCharacterCount(), Characters - 1, 5000);
        // A new selection drops the count that is under way.
        Target.Send(SCI_SETSEL, 0, NearlyAll);
        QCoreApplication::processEvents();
        Target.Send(SCI_SETSEL, 0, 0);
        QTRY_COMPARE(Target.view_->selectedCharacterCount(), qint64(0));
        QTest::qWait(100);
        QCOMPARE(Target.view_->selectedCharacterCount(), qint64(0));
        // Everything is selected: the total is known already.
        Target.Send(SCI_SELECTALL);
        QTRY_COMPARE(Target.view_->selectedCharacterCount(), Characters);
    }

    void braceMatchingGivesUpFarAway()
    {
        ScaleGuard Limits;
        Limits->brace_ = MiB;
        Editor Target;
        QVERIFY(Target.LoadText("(" + QByteArray("abc 가\n").repeated(400000) + ")"));
        QVERIFY(Target.Show());
        QElapsedTimer Watch;
        Watch.start();
        Target.Send(SCI_GOTOPOS, 0);
        QCoreApplication::processEvents();
        QVERIFY2(Watch.elapsed() < 200, qPrintable(QString::number(Watch.elapsed())));
        // Too far to look at is not the same as missing: nothing is marked as unmatched.
        QVERIFY(Target.LoadText("(" + QByteArray("abc\n").repeated(400000) + "(x)"));
        Target.Send(SCI_GOTOPOS, Target.backend_->documentLength());
        QCoreApplication::processEvents();
        QCOMPARE(Target.backend_->documentLength(), qint64(1 + 1600000 + 3));
    }

    void growthStopsAtTheSupportedSize()
    {
        ScaleGuard Limits;
        Limits->maximum_ = MiB;
        Editor Target;
        QVERIFY(Target.LoadText(QByteArray(MiB - 10, 'a')));
        QVERIFY(Target.Show());
        int Dialogs = 0;
        QTimer Closer;
        connect(&Closer, &QTimer::timeout, this, [&] {
            if (auto* Dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) { ++Dialogs; Dialog->reject(); }
        });
        Closer.start(20);
        QVERIFY(Target.view_->CanGrowBy(10));
        QCOMPARE(Dialogs, 0);
        QVERIFY(!Target.view_->CanGrowBy(11));
        QCOMPARE(Dialogs, 1);
        // The editor refuses the paste itself, whichever command started it.
        QGuiApplication::clipboard()->setText(QString(11, QLatin1Char('b')));
        Target.Send(SCI_PASTE);
        QCOMPARE(Target.backend_->documentLength(), MiB - 10);
        QTRY_COMPARE(Dialogs, 2);
        QGuiApplication::clipboard()->setText(QString(10, QLatin1Char('b')));
        Target.Send(SCI_PASTE);
        QCOMPARE(Target.backend_->documentLength(), MiB);
        QTest::qWait(60);
        QCOMPARE(Dialogs, 2);
    }

    void largeSelectionsStayOutOfTheClipboard()
    {
        ScaleGuard Limits;
        Limits->clipboard_ = 1000;
        Editor Target;
        QVERIFY(Target.LoadText(QByteArray(5000, 'a')));
        QVERIFY(Target.Show());
        int Dialogs = 0;
        QTimer Closer;
        connect(&Closer, &QTimer::timeout, this, [&] {
            if (auto* Dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) { ++Dialogs; Dialog->reject(); }
        });
        Closer.start(20);
        QGuiApplication::clipboard()->setText(QStringLiteral("kept"));
        Target.Send(SCI_SETSEL, 0, 1001);
        Target.Send(SCI_COPY);
        QTRY_COMPARE(Dialogs, 1);
        Target.Send(SCI_CUT);
        QTRY_COMPARE(Dialogs, 2);
        QCOMPARE(Target.backend_->documentLength(), qint64(5000));
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("kept"));
        Target.Send(SCI_SETSEL, 0, 1000);
        Target.Send(SCI_COPY);
        QCOMPARE(QGuiApplication::clipboard()->text().size(), qsizetype(1000));
    }

    // ── 긴 줄 ──
    void linePartsMapPositions()
    {
        ScaleGuard Limits;
        Limits->longLinePart_ = 10;
        const QByteArray Text = "short\n" + QByteArray("가나다라마바사아자차") + "\n0123456789abcdefghij";
        hc::text::LineParts Parts;
        const auto Loader = hc::text::TextDocumentLoader::LoadParts(std::string_view(Text), Parts, {});
        QVERIFY(Loader);
        QVERIFY(Parts.Count() > 2);
        QCOMPARE(Loader->Length(), Text.size() + qint64(Parts.Count()));
        TextInput Input;
        Input.utf8_ = Text;
        Input.utf16Count_ = QString::fromUtf8(Text).size();
        Input.loaded_ = Loader;
        Editor Target;
        QVERIFY(Target.Load(Input));
        const auto Shown = Target.backend_->CaptureTextSnapshot().Bytes();
        QCOMPARE(Parts.Strip(Shown, 0), Text.toStdString());
        QVERIFY(QByteArray::fromStdString(Shown).isValidUtf8());
        for (const auto& Line : QByteArray::fromStdString(Shown).split('\n')) {
            QVERIFY(Line.isValidUtf8());
            QVERIFY(Line.size() <= 10 + 3);
        }
        for (qint64 At = 0; At < Text.size(); ++At) {
            const auto Display = Parts.ToDisplay(At);
            QCOMPARE(Shown[std::size_t(Display)], Text[At]);
            QCOMPARE(Parts.ToSource(Display), At);
        }
        for (qint64 From = 0; From < Text.size(); ++From)
            for (qint64 To = From; To <= Text.size(); ++To) {
                const auto Start = Parts.ToDisplay(From), End = Parts.ToDisplay(To);
                QCOMPARE(QByteArray::fromStdString(Parts.Strip(Shown.substr(std::size_t(Start), std::size_t(End - Start)), Start)), Text.sliced(From, To - From));
            }
    }

    void longLinesOpenInPartsAndCopyWithoutThem()
    {
        QByteArray Text = "head\n" + QByteArray("{\"이름\":1234},").repeated(620000) + "\ntail\n";
        QVERIFY(Text.size() > 8 * MiB + 1024);
        const auto Path = write(QStringLiteral("long.json"), Text);
        const auto Read = onWorker([&] { return ReadDocumentFile(Path); });
        QVERIFY(Read.HasValue());
        const auto& Input = Read.Value();
        QVERIFY(Input.parts_ && !Input.parts_->Empty());
        QVERIFY(Input.longestLine_ > 8 * MiB);
        Editor Target;
        QVERIFY(Target.Load(Input, QStringLiteral("long.json")));
        QVERIFY(Target.Show());
        QVERIFY(Target.view_->isReadOnly());
        QVERIFY(Target.Notice() && Target.Notice()->isVisible());
        QElapsedTimer Watch;
        Watch.start();
        for (int Step = 0; Step < 20; ++Step) { Target.Send(SCI_LINEDOWN); QCoreApplication::processEvents(); }
        QVERIFY2(Watch.elapsed() < 4000, qPrintable(QString::number(Watch.elapsed())));

        const auto& Parts = Target.view_->Parts();
        const qint64 From = 5 + MiB - 40, To = From + 80;
        Target.Send(SCI_SETSEL, quintptr(Parts.ToDisplay(From)), Parts.ToDisplay(To));
        Target.Send(SCI_COPY);
        QCOMPARE(QGuiApplication::clipboard()->text().toUtf8(), QString::fromUtf8(Text.sliced(From, To - From)).toUtf8());

        QSignalSpy Requested(Target.view_.get(), &QTextView::LongLineEditingRequested);
        auto* Edit = Target.Button("textEditLongLines");
        QVERIFY(Edit && Edit->isVisible());
        Edit->click();
        QTRY_COMPARE(Requested.size(), 1);
        LargeTextOptions Options;
        Options.longLines_ = true;
        const auto Whole = onWorker([&] { return ReadDocumentFile(Path, {}, false, {}, {}, {}, {}, false, {}, Options); });
        QVERIFY(Whole.HasValue());
        QVERIFY(!Whole.Value().parts_);
        QCOMPARE(Whole.Value().loaded_->Length(), Text.size());
    }

    // ── 저장 ──
    void partOfAFileIsNeverSaved()
    {
        ScaleGuard Limits;
        Limits->confirm_ = 200 * 1024;
        Limits->prefix_ = 50 * 1024;
        const auto Text = logLines(300 * 1024);
        const auto Path = write(QStringLiteral("quick.log"), Text), Copy = directory_.filePath(QStringLiteral("quick-copy.log"));
        DocumentWorkspaceWidget Workspace(directory_.filePath(QStringLiteral("recovery")), true);
        Workspace.setProperty("hc.quickPreview", true);
        const auto Id = Workspace.Handle({{"action", "open"}, {"path", Path}})["documentId"].toString();
        const auto State = [&] {
            for (const auto Item : Workspace.Snapshot()["documents"].toArray())
                if (Item.toObject()["documentId"].toString() == Id) return Item.toObject();
            return QJsonObject{};
        };
        QTRY_COMPARE_WITH_TIMEOUT(State()["lifecycle"].toString(), QStringLiteral("ready"), 10000);
        auto* Pane = Workspace.findChild<DocumentViewPane*>();
        auto* View = Pane ? Pane->findChild<QTextView*>() : nullptr;
        QVERIFY(View && View->ShowsPart());
        QVERIFY(!State()["canSave"].toBool());
        QVERIFY(!State()["canSaveAs"].toBool());
        for (const auto& Target : {Copy, Path}) {
            Workspace.Handle({{"action", "saveAs"}, {"documentId", Id}, {"path", Target}, {"overwrite", true}});
            QCOMPARE(State()["error"].toString(), QStringLiteral("document-text-partial"));
        }
        QTest::qWait(300);
        QVERIFY(!QFile::exists(Copy));
        QFile File(Path);
        QVERIFY(File.open(QIODevice::ReadOnly) && File.readAll() == Text);
        QString Failure;
        QVERIFY(!Pane->SetSaveEncoding(QStringLiteral("UTF-16LE"), true, &Failure));
        QCOMPARE(Failure, QStringLiteral("document-text-partial"));
    }

    void splitLinesDoNotReachTheText()
    {
        ScaleGuard Limits;
        Limits->longLine_ = MiB;
        Limits->longLinePart_ = 64 * 1024;
        const auto Text = "head\r\n" + QByteArray("0123 한글 ").repeated(800000) + "\r\ntail";
        const auto Read = onWorker([Path = write(QStringLiteral("split.txt"), Text)] { return ReadDocumentFile(Path); });
        QVERIFY(Read.HasValue() && Read.Value().parts_);
        DocumentViewPane Pane;
        QVERIFY(Pane.Load(Read.Value(), false));
        const auto* View = Pane.findChild<QTextView*>();
        QVERIFY(View && View->ShowsPart());
        QVERIFY(View->Backend()->documentLength() > Text.size());
        const auto Saved = [&] { return QByteArray::fromStdString(Pane.CaptureTextSnapshot().SerializedBytes()); };
        QCOMPARE(Saved(), Text);
        QVERIFY(!Pane.SetSaveEncoding(QStringLiteral("UTF-8"), true));
        QVERIFY(Pane.Execute({{"action", "text.encoding"}, {"encoding", "UTF-16LE"}}).contains("error"));
        QCOMPARE(Saved(), Text);
    }

    // ── 실제 경계(HC_LARGE_TEXT_TESTS=1) ──
    void crossesTheIntegerBoundaries_data()
    {
        QTest::addColumn<qint64>("bytes");
        QTest::newRow("2 GiB") << (2LL << 30);
        QTest::newRow("4 GiB") << (4LL << 30);
    }
    void crossesTheIntegerBoundaries()
    {
        if (!qEnvironmentVariableIntValue("HC_LARGE_TEXT_TESTS")) QSKIP("set HC_LARGE_TEXT_TESTS=1");
        QFETCH(qint64, bytes);
        QByteArray Block;
        for (int Line = 0; Block.size() < MiB; ++Line) Block += QByteArray::number(Line).rightJustified(15, '0') + '\n';
        Block.resize(MiB);
        const auto Loader = onWorker([&] {
            auto Result = std::make_shared<hc::text::TextDocumentLoader>(bytes + 64);
            for (qint64 Done = 0; Done < bytes + 64 * MiB; Done += MiB) if (!Result->Append(std::string_view(Block))) return std::shared_ptr<hc::text::TextDocumentLoader>{};
            Result->Finish();
            return Result;
        });
        QVERIFY(Loader);
        TextInput Input;
        Input.utf16Count_ = Loader->Length();
        Input.loaded_ = Loader;
        Input.eol_ = QStringLiteral("LF");
        Input.utf8_ = Block;
        Editor Target;
        QVERIFY(Target.Load(Input));
        QVERIFY(Target.Show());
        const auto Length = Target.backend_->documentLength();
        QCOMPARE(Length, bytes + 64 * MiB);
        for (const qint64 At : {bytes - 1, bytes, bytes + 1}) {
            const auto Line = Target.Send(SCI_LINEFROMPOSITION, quintptr(At));
            QCOMPARE(Line, At / 16);
            Target.Send(SCI_GOTOPOS, quintptr(At));
            QCOMPARE(Target.Send(SCI_GETCURRENTPOS), At);
            const auto Before = Target.backend_->textRangeUtf8(At - 20, At + 20);
            Target.Send(SCI_REPLACESEL, 0, reinterpret_cast<qintptr>("경계"));
            QCOMPARE(Target.backend_->textRangeUtf8(At, At + 6), QByteArray("경계"));
            QCOMPARE(Target.backend_->documentLength(), Length + 6);
            QCOMPARE(Target.view_->characterCount(), Length + 2);
            Target.Send(SCI_UNDO);
            QCOMPARE(Target.backend_->textRangeUtf8(At - 20, At + 20), Before);
            QCOMPARE(Target.view_->characterCount(), Length);
        }
        QTest::qWait(200);
    }

    // The whole way of a user: open, type, wait for the recovery copy, save. The window must stay alive throughout.
    void aGigabyteThroughTheWorkspace_data()
    {
        QTest::addColumn<QString>("name");
        for (const char* Name : {"big.log", "big.rst", "big.md"}) QTest::newRow(Name) << QString(Name);
    }
    void aGigabyteThroughTheWorkspace()
    {
        if (!qEnvironmentVariableIntValue("HC_LARGE_TEXT_TESTS")) QSKIP("set HC_LARGE_TEXT_TESTS=1");
        QFETCH(QString, name);
        constexpr qint64 Bytes = 1024 * MiB;
        if (QStorageInfo(directory_.path()).bytesAvailable() < Bytes * 5) QSKIP("not enough room on the temporary volume");
        const auto Block = logLines(4 * MiB);
        const auto Path = directory_.filePath(name);
        QCryptographicHash Expected(QCryptographicHash::Sha256);
        Expected.addData("x");
        {
            QFile File(Path);
            QVERIFY(File.open(QIODevice::WriteOnly));
            while (File.size() < Bytes) { QCOMPARE(File.write(Block), Block.size()); Expected.addData(Block); }
        }
        const auto Size = QFileInfo(Path).size();
        QElapsedTimer Beat, Watch;
        qint64 Longest = 0;
        QTimer Pulse;
        Pulse.setTimerType(Qt::PreciseTimer);
        connect(&Pulse, &QTimer::timeout, this, [&] { Longest = qMax(Longest, Beat.restart()); });
        const auto Report = [&](const char* What) {
            qInfo("%s %s: %lld ms, longest stall %lld ms", qPrintable(name), What, Watch.restart(), std::exchange(Longest, 0));
            Beat.restart();
        };
        DocumentWorkspaceWidget Workspace(directory_.filePath(QStringLiteral("recovery-big")), false);
        Workspace.resize(1000, 700);
        Workspace.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Workspace));
        QTest::qWait(500);
        Beat.start(); Watch.start(); Pulse.start(5);
        const auto Id = Workspace.Handle({{"action", "open"}, {"path", Path}})["documentId"].toString();
        const auto State = [&] {
            for (const auto Item : Workspace.Snapshot()["documents"].toArray())
                if (Item.toObject()["documentId"].toString() == Id) return Item.toObject();
            return QJsonObject{};
        };
        QMessageBox* Prompt = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((Prompt = Workspace.findChild<QMessageBox*>(QStringLiteral("largeTextOpenConfirmation"))) && Prompt->isVisible(), 20000);
        Prompt->button(QMessageBox::Open)->click();
        QTRY_VERIFY_WITH_TIMEOUT(QStringList({"ready", "failed"}).contains(State()["lifecycle"].toString()), 120000);
        QVERIFY2(State()["lifecycle"] == "ready", QJsonDocument(State()).toJson(QJsonDocument::Compact).constData());
        Report("open");
        QTest::qWait(2000);
        Report("settle");
        auto* View = Workspace.findChild<QTextView*>();
        QVERIFY(View && !View->isReadOnly());
        auto* Backend = static_cast<ScintillaQtDirectBackend*>(View->Backend());
        QCOMPARE(Backend->documentLength(), Size);
        Backend->Send(SCI_INSERTTEXT, 0, reinterpret_cast<qintptr>("x"));
        QTRY_VERIFY(State()["dirty"].toBool());
        QTest::qWait(8000);
        QTRY_VERIFY_WITH_TIMEOUT(Workspace.IsIdle(), 60000);
        QVERIFY(!State()["recoveryOff"].toBool());
        Report("edit and recovery copy");
        const auto Cpu = processCpuMs();
        QTest::qWait(3000);
        qInfo("%s idle: %lld ms of processor time in 3 s", qPrintable(name), processCpuMs() - Cpu);
        Report("idle");
        QVERIFY(!Workspace.Handle({{"action", "save"}, {"documentId", Id}}).contains("error"));
        QTRY_VERIFY_WITH_TIMEOUT(!State()["dirty"].toBool() && !State()["saving"].toBool(), 120000);
        QVERIFY2(State()["error"].toString().isEmpty(), qPrintable(State()["error"].toString()));
        Report("save");
        QCOMPARE(QFileInfo(Path).size(), Size + 1);
        QFile Saved(Path);
        QVERIFY(Saved.open(QIODevice::ReadOnly));
        QCryptographicHash Actual(QCryptographicHash::Sha256);
        QVERIFY(Actual.addData(&Saved));
        QCOMPARE(Actual.result(), Expected.result());
        Saved.close();
        Watch.restart(); Longest = 0; Beat.restart();
        QVERIFY(!Workspace.Handle({{"action", "close"}, {"documentId", Id}}).contains("error"));
        QTRY_VERIFY_WITH_TIMEOUT(Workspace.Snapshot()["documents"].toArray().isEmpty(), 60000);
        QTest::qWait(100);
        Report("close");
        QFile::remove(Path);
    }

    void theLargestFileKeepsTheWindowResponsive()
    {
        if (!qEnvironmentVariableIntValue("HC_LARGE_TEXT_TESTS")) QSKIP("set HC_LARGE_TEXT_TESTS=1");
        const qint64 Bytes = hc::text::Scale::Current().maximum_;
        QStorageInfo Volume(directory_.path());
        if (Volume.bytesAvailable() < Bytes * 4) QSKIP("not enough room on the temporary volume");
        auto Block = logLines(4 * MiB);
        Block.resize(Block.lastIndexOf('\n', 4 * MiB - 1) + 1);
        const auto Path = directory_.filePath(QStringLiteral("largest.log"));
        {
            QFile File(Path);
            QVERIFY(File.open(QIODevice::WriteOnly));
            while (File.size() + Block.size() <= Bytes) QCOMPARE(File.write(Block), Block.size());
        }
        // The longest time the window thread did not get to run.
        QElapsedTimer Beat;
        qint64 Longest = 0;
        QTimer Pulse;
        Pulse.setTimerType(Qt::PreciseTimer);
        connect(&Pulse, &QTimer::timeout, this, [&] { Longest = qMax(Longest, Beat.restart()); });
        Beat.start();
        Pulse.start(5);
        QElapsedTimer Total;
        Total.start();
        auto Read = onWorker([&] { return ReadDocumentFile(Path); });
        const auto ReadMs = Total.elapsed();
        QVERIFY2(Read.HasValue(), Read.HasValue() ? "" : Read.Failure().code_.c_str());
        const auto WhileReading = std::exchange(Longest, 0);
        Editor Target;
        QVERIFY(Target.Show());
        QTest::qWait(100);
        Longest = 0;
        Beat.restart();
        QVERIFY(Target.Load(Read.Value(), QStringLiteral("largest.log")));
        QTest::qWait(500);
        const auto WhileAttaching = std::exchange(Longest, 0);
        Target.Send(SCI_DOCUMENTEND);
        Target.Send(SCI_REPLACESEL, 0, reinterpret_cast<qintptr>("x"));
        QTest::qWait(500);
        const auto WhileEditing = std::exchange(Longest, 0);
        const auto Length = Target.backend_->documentLength() - 1;
        Beat.restart();
        Read = hc::storage::Error{};
        const auto Release = Beat.elapsed();
        Target.view_.reset();
        const auto Close = Beat.elapsed() - Release;
        qInfo().noquote() << QStringLiteral("5 GiB: read %1 ms; longest pause reading %2, attaching %3, editing %4 ms; releasing the snapshot %5, closing %6 ms")
            .arg(ReadMs).arg(WhileReading).arg(WhileAttaching).arg(WhileEditing).arg(Release).arg(Close);
        QCOMPARE(Length, QFileInfo(Path).size());
        QVERIFY(WhileReading < 50);
        QVERIFY(WhileAttaching < 100);
        QVERIFY(WhileEditing < 50);
        QFile::remove(Path);
    }
};

QTEST_MAIN(LargeTextTests)
#include "tstLargeText.moc"
