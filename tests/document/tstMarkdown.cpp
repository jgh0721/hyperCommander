#include "stdafx.h"
#include <QtCore/private/qzipwriter_p.h>
#include "UniqueLibs/document/documentViewPane.hpp"
#include "UniqueLibs/document/markdownDocumentView.hpp"
#include "UniqueLibs/document/rstDocumentView.hpp"
#include "UniqueLibs/document/rst/pythonEnvManager.hpp"
#include "UniqueLibs/document/markdownProcessView.hpp"
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "UniqueLibs/document/documentSettingsDialog.hpp"
#include "text/QTextView.h"
#include "text/ScintillaQtDirectBackend.h"
#include <Scintilla.h>
#include <QtTest>
#include <QScopeGuard>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "tests/nativeTestInput.hpp"
#include "markdownPreviewState.hpp"
#include <QProcess>
#include <QLocalServer>
#include <QLocalSocket>
#include <QUuid>
#include <QLabel>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QCheckBox>
#include <QComboBox>
#include <QSpinBox>
#include <QFile>
#include <QListWidget>
#include <QFontComboBox>
#include <QScreen>
#include <QJsonDocument>
#include <QJsonArray>
#include <QRegularExpression>
#include <QAbstractScrollArea>
#include <QMenu>
#include <QSplitter>
#include <QToolBar>
#include <QToolButton>
#include <QClipboard>
#include <QTimer>
#include <QApplication>
#include <functional>
#include <random>
#include <algorithm>
#include <limits>
#include <iostream>
#include <qt_windows.h>
#include "UniqueLibs/document/documentShortcutRegistry.hpp"
#include "core/AppSettings.h"
using namespace hc::document;
// D4: the anchor's text and its rendered copy sit at the same screen height whenever both are
// shown. Every word of a test paragraph is a unique token, so a source row and its
// rendered line are matched by text, not by the mapping under test.
struct SyncProbe
{
    MarkdownDocumentView *md_ = nullptr;
    QTextView *text_ = nullptr;
    ScintillaQtDirectBackend *backend_ = nullptr;
    QWidget *viewport_ = nullptr;
    MarkdownProcessView *preview_ = nullptr;
    int id_ = 0;
    QString failure_;
    QList<double> gaps_;
    explicit SyncProbe(QWidget &Pane)
        : md_(Pane.findChild<MarkdownDocumentView *>()), text_(Pane.findChild<QTextView *>()),
          backend_(text_ ? static_cast<ScintillaQtDirectBackend *>(text_->Backend()) : nullptr),
          viewport_(backend_ ? backend_->scrollArea()->viewport() : nullptr), preview_(Pane.findChild<MarkdownProcessView *>()) {}
    bool valid() const { return md_ && text_ && backend_ && viewport_ && preview_; }
    QJsonObject measure(QJsonObject Request)
    {
        Request["id"] = ++id_; md_->RequestDiagnostics(Request);
        if (!QTest::qWaitFor([&] { return md_->State()["diagnostics"].toObject()["id"].toInt() == id_; }, 3000)) return {};
        return md_->State()["diagnostics"].toObject();
    }
    static QString tokenParagraph(int N)
    {
        QStringList Words{QString("Paragraph %1").arg(N)};
        // Every word is a token, so the token holding the anchor character is the measured one.
        for (int W = 0; W < 60; ++W) Words.append(QString("q%1t%2").arg(N).arg(W));
        return Words.join(' ');
    }
    bool synced()
    {
        const auto State = md_->State(), Source = State["sourceAnchor"].toObject(), View = State["previewScroll"].toObject();
        if (View["appliedSerial"].toInteger() != State["scrollRequests"].toInteger()) { failure_ = "request pending"; return false; }
        if (Source["top"].toBool()) { failure_ = "top"; return View["offset"].toDouble() <= 1; }
        if (Source["end"].toBool()) { failure_ = "end"; return View["bottom"].toBool(); }
        // Measure only once the preview has applied the current anchor; an edit's line shift
        // changes the line number the preview sees, never the column or the screen offset.
        const auto Applied = View["appliedAnchor"].toObject();
        if ((State["lineShifts"].toInt() == 0 && Applied["line"].toDouble() != Source["line"].toDouble())
            || Applied["column"].toInt(-1) != Source["column"].toInt() || qAbs(Applied["offset"].toDouble() - Source["offset"].toDouble()) > .5) {
            failure_ = "anchor not applied yet"; return false;
        }
        const int Line = Source["line"].toInt() - 1; const auto Start = backend_->Send(SCI_POSITIONFROMLINE, quintptr(Line));
        const auto At = backend_->Send(SCI_POSITIONRELATIVECODEUNITS, quintptr(Start), Source["column"].toInt());
        const auto RowY = backend_->Send(SCI_POINTYFROMPOSITION, 0, At);
        if (RowY < 0 || RowY >= viewport_->height()) { failure_ = "anchor row hidden"; return false; }
        const double SourceY = viewport_->mapToGlobal(QPoint(0, int(RowY))).y(), PreviewTop = preview_->mapToGlobal(QPoint(0, 0)).y();
        const auto LineText = text_->Content().section('\n', Line, Line);
        if (LineText.startsWith("![")) {
            // An image line: the rendered image is shown around the row's height.
            const auto Box = measure({{"images", QJsonArray{"tall.png"}}})["images"].toObject()["tall.png"].toObject();
            if (Box.isEmpty() || !Box["visible"].toBool()) { failure_ = "image hidden"; return false; }
            const double Top = PreviewTop + Box["top"].toDouble(), Bottom = PreviewTop + Box["bottom"].toDouble();
            failure_ = QString("image %1..%2 row %3").arg(Top).arg(Bottom).arg(SourceY);
            return Bottom - Top > preview_->height() ? qAbs(Top - SourceY) <= 26 : SourceY >= Top - 2 && SourceY <= Bottom + 2;
        }
        static const QRegularExpression TokenPattern("q\\d+t\\d+");
        // The token holding the anchor character, else the nearest one on its row. Character wrap
        // can start that token on the previous row; it is still the anchor's text. A space at a
        // soft wrap hangs at the end of the previous rendered line, so the token before it wins ties.
        QString Token; qintptr Best = std::numeric_limits<qintptr>::max();
        for (auto Match = TokenPattern.globalMatch(LineText); Match.hasNext();) {
            const auto M = Match.next(); const auto Position = Start + qintptr(M.capturedStart()), End = Position + M.capturedLength();
            const bool Holds = Position <= At && At < End;
            if (!Holds && backend_->Send(SCI_POINTYFROMPOSITION, 0, Position) != RowY) continue;
            const qintptr Distance = Holds ? 0 : At >= End ? (At - End) * 2 : (Position - At) * 2 + 1;
            if (Distance < Best) { Token = M.captured(); Best = Distance; }
        }
        if (Token.isEmpty()) return true;   // nothing on this row to compare
        const auto Box = measure({{"tokens", QJsonArray{Token}}})["tokens"].toObject()[Token].toObject();
        if (Box.isEmpty() || !Box["visible"].toBool()) { failure_ = QString("token %1 hidden").arg(Token); return false; }
        if (View["appliedAnchor"].toObject()["clamped"].toBool()) return true;
        const double Gap = qAbs(PreviewTop + Box["top"].toDouble() - SourceY), Tolerance = qMax(20.0, Box["height"].toDouble() * 1.4);
        failure_ = QString("token %1 gap %2 > %3").arg(Token).arg(Gap).arg(Tolerance);
        if (Gap > Tolerance) return false;
        if (Gap > 8 && qEnvironmentVariableIsSet("HC_SYNC_TRACE")) qInfo().noquote() << "sync gap" << Gap << "token" << Token << "anchor" << QString::fromUtf8(QJsonDocument(Source).toJson(QJsonDocument::Compact)) << "row" << RowY << "tokenTop" << Box["top"].toDouble() << "applied" << QString::fromUtf8(QJsonDocument(View["appliedAnchor"].toObject()).toJson(QJsonDocument::Compact));
        gaps_.append(Gap); return true;
    }
    // Preview-driven: the preview's reference character sits at its source row's height.
    bool previewSynced()
    {
        const auto View = md_->State()["previewScroll"].toObject();
        if (!View["column"].isDouble()) { failure_ = "preview reference has no character"; return false; }
        const int Line = int(View["line"].toDouble()) - 1; const auto Start = backend_->Send(SCI_POSITIONFROMLINE, quintptr(Line));
        const auto At = backend_->Send(SCI_POSITIONRELATIVECODEUNITS, quintptr(Start), View["column"].toInt());
        const double SourceY = viewport_->mapToGlobal(QPoint(0, int(backend_->Send(SCI_POINTYFROMPOSITION, 0, At)))).y();
        const double PreviewY = preview_->mapToGlobal(QPoint(0, 0)).y() + View["anchorOffset"].toDouble();
        const auto Row = double(backend_->Send(SCI_TEXTHEIGHT, quintptr(Line)));
        failure_ = QString("preview reference %1 source row %2 > %3").arg(PreviewY).arg(SourceY).arg(Row);
        if (qAbs(SourceY - PreviewY) > Row) return false;
        gaps_.append(qAbs(SourceY - PreviewY)); return true;
    }
    bool check(const QString &Where)
    {
        if (QTest::qWaitFor([&] { return synced(); }, 5000)) return true;
        qWarning().noquote() << Where << failure_ << QString::fromUtf8(QJsonDocument(md_->State()).toJson(QJsonDocument::Compact)).left(1500);
        return false;
    }
    void summary(const QString &Name)
    {
        auto Sorted = gaps_; std::sort(Sorted.begin(), Sorted.end());
        if (!Sorted.isEmpty())
            qInfo().noquote() << QString("%1 sync accuracy: samples=%2 medianPx=%3 p95Px=%4 maxPx=%5").arg(Name).arg(Sorted.size())
                .arg(Sorted[Sorted.size() / 2], 0, 'f', 1).arg(Sorted[qMin(Sorted.size() - 1, int(Sorted.size() * .95))], 0, 'f', 1).arg(Sorted.last(), 0, 'f', 1);
    }
};
// Physical-pixel input to the native preview window, which belongs to another process.
static QRect nativeRect(QWidget *Widget)
{
    RECT Rect{}; GetWindowRect(reinterpret_cast<HWND>(Widget->winId()), &Rect);
    return QRect(QPoint(Rect.left, Rect.top), QPoint(Rect.right - 1, Rect.bottom - 1));
}
static void sendMouse(DWORD Flags, int Data = 0)
{
    INPUT Input{}; Input.type = INPUT_MOUSE; Input.mi.dwFlags = Flags; Input.mi.mouseData = DWORD(Data); SendInput(1, &Input, sizeof(INPUT));
}
// Context menus run their own event loop: Inspect sees the next popup menu, which is then closed.
static void onNextMenu(std::function<void(QMenu *)> Inspect)
{
    auto *Poll = new QTimer(qApp);
    Poll->setInterval(50);
    QObject::connect(Poll, &QTimer::timeout, qApp, [Poll, Inspect = std::move(Inspect), Tries = 0]() mutable {
        auto *Menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!Menu && ++Tries < 200)
            return;
        Poll->stop();
        Poll->deleteLater();
        if (Menu)
        {
            Inspect(Menu);
            Menu->close();
        }
    });
    Poll->start();
}
    // A split view whose preview shows token paragraphs, with the source focused.
    struct SyncFixture
    {
        QTemporaryDir temp_;
        std::unique_ptr<DocumentViewPane> pane_;
        TextInput input_;
        bool open(int Paragraphs, const QSize &Size = {1300, 850})
        {
            AppSettings Settings;Settings.setValue("markdown/scrollSync",true);Settings.setValue("markdown/autoPreview",true);Settings.sync();
            input_.path_=temp_.filePath("sync.md");input_.encoding_="UTF-8";input_.eol_="LF";input_.text_="# Sync\n\n";
            for(int N=0;N<Paragraphs;++N)input_.text_+=SyncProbe::tokenParagraph(N)+"\n\n";
            input_.bytes_=input_.text_.toUtf8();pane_=std::make_unique<DocumentViewPane>();pane_->resize(Size);
            if(!pane_->Load(input_,true,true))return false;pane_->show();pane_->activateWindow();
            if(!ActivateTestWindow(reinterpret_cast<HWND>(pane_->winId())) || !QTest::qWaitForWindowActive(pane_.get()))return false;
            if(!pane_->RunViewCommand("markdown.split"))return false;pane_->Focus();
            auto* Md=pane_->findChild<MarkdownDocumentView*>();
            return Md && QTest::qWaitFor([&]{return Md->State()["renderedRevision"].toInteger()==Md->State()["revision"].toInteger();},30000);
        }
    };
// Speaks to a preview helper as MarkdownProcessView does, without putting its window anywhere.
struct HelperClient
{
    QLocalServer server_;
    QProcess process_;
    QPointer<QLocalSocket> socket_;
    QString token_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QByteArray input_;
    QList<QJsonObject> received_;
    ~HelperClient()
    {
        process_.kill();
        process_.waitForFinished();
    }
    bool start(const QStringList &Arguments)
    {
        if (!server_.listen("hc-markdown-test-" + token_))
            return false;
        process_.start(QCoreApplication::applicationDirPath() + "/hc-markdown-render.exe", QStringList{server_.serverName(), token_} + Arguments);
        if (!QTest::qWaitFor([&] { return server_.hasPendingConnections(); }, 20000))
            return false;
        socket_ = server_.nextPendingConnection();
        return socket_;
    }
    void send(const QJsonObject &Message)
    {
        socket_->write(QJsonDocument(Message).toJson(QJsonDocument::Compact) + '\n');
        socket_->flush();
    }
    // The next message that fits; earlier ones are dropped.
    QJsonObject next(const std::function<bool(const QJsonObject &)> &Fits)
    {
        QJsonObject Found;
        (void)QTest::qWaitFor([&] {
            input_ += socket_->readAll();
            for (qsizetype End; Found.isEmpty() && (End = input_.indexOf('\n')) >= 0; input_.remove(0, End + 1))
                if (const auto Message = QJsonDocument::fromJson(input_.first(End)).object(); Fits(Message))
                    Found = Message;
            return !Found.isEmpty();
        }, 20000);
        return Found;
    }
    QJsonObject next(const QString &Type)
    {
        return next([&](const QJsonObject &Message) { return Message["type"] == Type; });
    }
    bool render(const QString &Path, const QString &Text)
    {
        send({{"type", "render"}, {"revision", ++revision_}, {"path", Path}, {"resourcePath", Path}, {"text", Text},
              {"baseUrl", QUrl::fromLocalFile(QFileInfo(Path).absolutePath() + "/").toString()},
              {"options", QJsonObject{{"math", true}, {"mermaid", true}, {"codeHighlight", true}, {"inlineDollar", true}}}});
        return next("rendered")["revision"].toInteger() == revision_;
    }
    QJsonObject measure(const QJsonArray &Images = {})
    {
        send({{"type", "diagnostics"}, {"id", ++id_}, {"images", Images}});
        return next([&](const QJsonObject &Message) { return Message["type"] == "diagnostics" && Message["id"].toInt() == id_; });
    }
    qint64 revision_ = 0;
    int id_ = 0;
};
// The process whose window fills the preview, 0 when it has none there.
qint64 shownBy(DocumentViewPane &In)
{
    auto *Preview = In.findChild<MarkdownProcessView *>();
    const auto Child = Preview ? GetWindow(reinterpret_cast<HWND>(Preview->winId()), GW_CHILD) : nullptr;
    DWORD Id = 0;
    if (Child && IsWindowVisible(Child)) GetWindowThreadProcessId(Child, &Id);
    return qint64(Id);
}
class MarkdownTests final : public QObject
{
    Q_OBJECT
    QTemporaryDir config_;
    TextInput input()
    {
        TextInput I;
        I.path_ = config_.filePath("guide.md");
        I.text_ = "# 제목\n\n## 반복\n\n본문 $x^2$\n\n## 반복\n\n```mermaid\ngraph LR\n A-->B\n```\n\n```cpp\nint "
                  "main() {}\n```\n\n```text\n# 제목 아님\n```\n";
        I.bytes_ = I.text_.toUtf8();
        I.encoding_ = "UTF-8";
        I.eol_ = "LF";
        return I;
    }
  private slots:
    void initTestCase()
    {
        QVERIFY(config_.isValid());
        qApp->setProperty("documentViewsConfigDir", config_.path());
        QVERIFY2(DocumentShortcutRegistry::Validate({}).isEmpty(), qPrintable(DocumentShortcutRegistry::Validate({})));
    }
    void htmlResources_data()
    {
        QTest::addColumn<bool>("Archive");
        QTest::newRow("local") << false;
        QTest::newRow("archive") << true;
    }
    void htmlResources()
    {
        QFETCH(bool, Archive);
        QTemporaryDir Temp;
        auto I = input();
        I.path_ = Temp.filePath("guide.html");
        I.text_ = "<link rel='stylesheet' href='style.css'><h1>Assets</h1><img src='image.svg'>";
        I.bytes_ = I.text_.toUtf8();
        const QByteArray Css = "body { color: rgb(12, 34, 56); }";
        const QByteArray Svg = "<svg xmlns='http://www.w3.org/2000/svg' width='17' height='7'></svg>";
        DocumentViewPane Pane;
        if (Archive) {
            const auto Path = Temp.filePath("book.zip");
            QZipWriter Zip(Path);
            Zip.addFile("docs/guide.html", I.bytes_);
            Zip.addFile("docs/style.css", Css);
            Zip.addFile("docs/image.svg", Svg);
            Zip.close();
            QCOMPARE(Zip.status(), QZipWriter::NoError);
            Pane.SetReadingSource(Path, "docs/guide.html");
        } else {
            QFile Document(I.path_);
            QVERIFY(Document.open(QIODevice::WriteOnly));
            QCOMPARE(Document.write(I.bytes_), I.bytes_.size());
            QFile Style(Temp.filePath("style.css")), Image(Temp.filePath("image.svg"));
            QVERIFY(Style.open(QIODevice::WriteOnly) && Image.open(QIODevice::WriteOnly));
            QCOMPARE(Style.write(Css), Css.size());
            QCOMPARE(Image.write(Svg), Svg.size());
        }
        QVERIFY(Pane.Load(I, true, false));
        Pane.show();
        SyncProbe Probe(Pane);
        QTRY_COMPARE_WITH_TIMEOUT(Probe.md_->Headings().size(), 1, 30000);
        QJsonObject Page;
        QTRY_VERIFY_WITH_TIMEOUT((Page = Probe.measure({})["page"].toObject())["imageWidth"].toInt() == 17, 15000);
        QCOMPARE(Page["color"].toString(), QStringLiteral("rgb(12, 34, 56)"));
    }
    void htmlStaysInItsPreview()
    {
        // The next page keeps the window too, whether its renderer is new or the one of the page before.
        QTemporaryDir Temp;
        auto Next = input();
        Next.path_ = Temp.filePath("page.html");
        QWidget Window;
        Window.resize(1100, 800);
        auto *Pane = new DocumentViewPane(&Window);
        Pane->resize(Window.size());
        Window.show();
        for (const auto Title : {"First", "Second", "Third"})
        {
            Next.text_ = QStringLiteral("<h1>%1</h1>").arg(Title);
            Next.bytes_ = Next.text_.toUtf8();
            QVERIFY(Pane->Load(Next, true, false));
            auto *Md = Pane->findChild<MarkdownDocumentView *>();
            QVERIFY(Md && Md->IsHtml() && !Md->SourceVisible());
            QTRY_COMPARE_WITH_TIMEOUT(Md->Headings().value(0).first, QString(Title), 30000);
            QTest::qWait(300);
            QVERIFY2(shownBy(*Pane) != 0, Title);
        }
    }
    void htmlPreviewAndEdit()
    {
        QTemporaryDir Temp;
        TextInput I = input();
        I.path_ = Temp.filePath("원본.HTM");
        I.text_ = "<meta charset=windows-1252><h1>원본</h1>\n<script>document.querySelector('h1').remove()</script>";
        I.bytes_ = I.text_.toUtf8();
        DocumentViewPane Pane;
        Pane.resize(1200, 800);
        QVERIFY(Pane.Load(I, true, true));
        Pane.show();
        auto *Md = Pane.findChild<MarkdownDocumentView *>();
        QVERIFY(Md && Md->IsHtml());
        QVERIFY(Pane.RunViewCommand("markdown.split"));
        QTRY_COMPARE_WITH_TIMEOUT(Md->Headings().size(), 1, 30000);
        QCOMPARE(Md->Headings().first().first, QStringLiteral("원본"));
        SyncProbe Probe(Pane);
        Probe.backend_->Send(SCI_APPENDTEXT, 14, reinterpret_cast<qintptr>("\n<h2>Edit</h2>"));
        QTRY_COMPARE_WITH_TIMEOUT(Md->Headings().size(), 2, 30000);
        QCOMPARE(Md->Headings().last().first, QStringLiteral("Edit"));
        QCOMPARE(Md->Headings().last().second, 3);
        DocumentViewPane Reader;
        QVERIFY(Reader.Load(I, true, false));
        QVERIFY(!Reader.findChild<MarkdownDocumentView *>()->SourceVisible());
        SyncProbe ReaderProbe(Reader);
        ReaderProbe.text_->setReadOnly(false);
        ReaderProbe.text_->ReloadPreferences();
        QCOMPARE(ReaderProbe.backend_->Send(SCI_GETREADONLY), 1);
    }
    void syncSettingMigration_data()
    {
        QTest::addColumn<bool>("Position");QTest::addColumn<bool>("Scroll");QTest::addColumn<bool>("Expected");
        QTest::newRow("both-on")<<true<<true<<true;
        QTest::newRow("position-only")<<true<<false<<false;
        // Scroll sync without position sync never ran; it migrates as off.
        QTest::newRow("scroll-only")<<false<<true<<false;
        QTest::newRow("both-off")<<false<<false<<false;
    }
    void syncSettingMigration()
    {
        QFETCH(bool,Position);QFETCH(bool,Scroll);QFETCH(bool,Expected);
        QTemporaryDir Temp;qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",config_.path());});
        {AppSettings S;S.setValue("markdown/positionSync",Position);S.setValue("markdown/scrollSync",Scroll);S.sync();}
        for(int Run=0;Run<2;++Run){
            DocumentViewPane Pane;TextInput I=input();I.path_=Temp.filePath("guide.md");QVERIFY(Pane.Load(I,true,true));
            auto* Md=Pane.findChild<MarkdownDocumentView*>();QVERIFY(Md);
            QCOMPARE(Md->State()["scrollSync"].toBool(),Expected);QVERIFY(!Md->State().contains("positionSync"));
            AppSettings S;QVERIFY(!S.contains("markdown/positionSync"));QCOMPARE(S.value("markdown/scrollSync").toBool(),Expected);
        }
    }
    void sourceModeDefersPreview()
    {
        QTemporaryDir Temp;
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Restore = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", config_.path()); });
        AppSettings Settings;
        Settings.setValue("markdown/editorMode", QStringLiteral("source"));
        Settings.sync();

        DocumentViewPane Pane;
        auto Input = input();
        Input.path_ = Temp.filePath("guide.md");
        QVERIFY(Pane.Load(Input, true, true));
        Pane.resize(1100, 800);
        Pane.show();
        auto* Markdown = Pane.findChild<MarkdownDocumentView*>();
        QVERIFY(Markdown);
        QTest::qWait(100);
        QCOMPARE(Markdown->State()["mode"].toString(), QStringLiteral("source"));
        QVERIFY(Markdown->State()["requestedRevision"].toInteger(-1) < 0);

        QVERIFY(Pane.RunViewCommand("markdown.split"));
        QTRY_VERIFY_WITH_TIMEOUT(hc::tests::MarkdownRendered(Markdown->State()), 15000);
    }
    void rendererRecovery()
    {
        // Only this pane's renderer may be running: the one that is ended below.
        MarkdownProcessView::ReleaseIdle();
        DocumentViewPane Pane;
        Pane.resize(1100, 800);
        auto Input = input();
        Input.path_ = config_.filePath("문서 #1 (preview).md");
        QVERIFY(Pane.Load(Input, true, false));
        Pane.show();
        SyncProbe Probe(Pane);
        QVERIFY(Probe.valid());
        auto *Md = Probe.md_;
        const auto Ready = [&] { return hc::tests::MarkdownRendered(Md->State()); };
        QTRY_VERIFY_WITH_TIMEOUT(Ready(), 15000);
        const auto Original = Pane.Content();
        const auto Renderer = []() -> QProcess * {
            for (auto *Process : qApp->findChildren<QProcess *>(Qt::FindDirectChildrenOnly))
                if (Process->state() == QProcess::Running && QFileInfo(Process->program()).fileName() == "hc-markdown-render.exe")
                    return Process;
            return nullptr;
        };
        QVERIFY(Renderer());
        const auto First = Renderer()->processId();
        const auto Revision = Md->State()["revision"].toInteger();
        Renderer()->kill();
        QTRY_VERIFY_WITH_TIMEOUT(Renderer() && Renderer()->processId() != First
            && Md->State()["revision"].toInteger() > Revision && Ready(), 30000);
        Renderer()->kill();
        QTRY_COMPARE_WITH_TIMEOUT(Md->State()["mode"].toString(), QString("source"), 5000);
        QVERIFY(!Renderer());
        QCOMPARE(Pane.Content(), Original);
        QCOMPARE(Md->State()["renderedRevision"].toInteger(), -1);
        QVERIFY(Md->State()["blocks"].toObject().isEmpty());
        auto *Reason = Md->findChild<QLabel *>("markdownRenderError");
        QVERIFY(Reason && Reason->isVisible() && !Reason->text().isEmpty());
        QVERIFY(Pane.RunViewCommand("markdown.refresh"));
        QTRY_VERIFY_WITH_TIMEOUT(Ready(), 15000);
        QVERIFY(!Reason->isVisible());
    }
    void rendererTimeout()
    {
        DocumentViewPane Pane;
        Pane.resize(1100, 800);
        QVERIFY(Pane.Load(input(), true, false));
        Pane.show();
        SyncProbe Probe(Pane);
        QVERIFY(Probe.valid());
        // The helper can attach successfully yet never deliver the requested revision.
        const QSignalBlocker NoReports(Probe.preview_);
        auto *Md = Probe.md_;
        QTRY_VERIFY_WITH_TIMEOUT(Md->State()["requestedRevision"].toInteger() > 0, 3000);
        const auto First = Md->State()["requestedRevision"].toInteger();
        QVERIFY(Md->State()["pending"].toBool());
        QTRY_VERIFY_WITH_TIMEOUT(Md->State()["requestedRevision"].toInteger() > First, 25000);
        QVERIFY(Md->State()["pending"].toBool());
        QTRY_COMPARE_WITH_TIMEOUT(Md->State()["mode"].toString(), QString("source"), 25000);
        QVERIFY(!Md->State()["pending"].toBool());
        QVERIFY(!Md->State()["error"].toString().isEmpty());
    }
    void resetForgetsDocument_data()
    {
        QTest::addColumn<bool>("Html");
        QTest::newRow("markdown") << false;
        QTest::newRow("html") << true;
    }
    void resetForgetsDocument()
    {
        // A renderer kept for the next document must not show the previous one or read its folder, not even
        // from Chromium's memory cache, which answers without asking the resource policy.
        QFETCH(bool, Html);
        QTemporaryDir Temp;
        const auto Folder = QFileInfo(Temp.path()).canonicalFilePath();
        QImage Picture(37, 21, QImage::Format_RGB32);
        Picture.fill(Qt::red);
        for (const auto Name : {"first", "second"})
        {
            QVERIFY(QDir(Folder).mkdir(Name));
            QVERIFY(Picture.save(Folder + '/' + Name + "/own.png"));
        }
        const auto Text = [&](const QString &Images) {
            return Html ? "<h1>Title</h1><img src='" + Images + "'>" : "# Title\n\n![](" + Images + ")\n";
        };
        const auto Path = [&](const char *Name) { return Folder + '/' + Name + (Html ? "/page.html" : "/page.md"); };
        // An HTML page's folder is taken from the file itself.
        for (const auto Name : {"first", "second"})
        {
            QFile Page(Path(Name));
            QVERIFY(Page.open(QIODevice::WriteOnly));
        }
        HelperClient Helper;
        QVERIFY(Helper.start(Html ? QStringList{"--html"} : QStringList{}));
        const auto Ready = Helper.next("ready");
        QCOMPARE(Ready["token"].toString(), Helper.token_);
        // Chromium slows the timers of a page that is not shown.
        Helper.send({{"type", "attached"}});
        const auto Shown = [&](const QString &Image) {
            const auto Result = Helper.measure({Image});
            return Html ? Result["page"].toObject()["imageWidth"].toInt() == 37 : Result["images"].toObject()[Image].toObject()["loaded"].toBool();
        };
        QVERIFY(Helper.render(Path("first"), Text("own.png")));
        QTRY_VERIFY(Shown("own.png"));
        const auto Width = Helper.measure()["viewportWidth"].toInt();
        Helper.send({{"type", "zoom"}, {"value", 2.0}});

        Helper.send({{"type", "reset"}, {"session", 1}});
        const auto Again = Helper.next("ready");
        QCOMPARE(Again["token"].toString(), Helper.token_);
        QCOMPARE(Again["session"].toInt(), 1);
        Helper.send({{"type", "attached"}});
        if (!Html)
        {
            // Nothing is shown and the zoom is the page's own again.
            const auto Empty = Helper.measure({"own.png"});
            QVERIFY(Empty["images"].toObject().isEmpty());
            QCOMPARE(Empty["viewportWidth"].toInt(), Width);
        }
        QVERIFY(Helper.render(Path("second"), Text("../first/own.png")));
        QTest::qWait(300);
        QVERIFY(!Shown("../first/own.png"));
        QVERIFY(Helper.render(Path("second"), Text("own.png")));
        QTRY_VERIFY(Shown("own.png"));
    }
    void librariesLoadWhenNeeded()
    {
        HelperClient Helper;
        QVERIFY(Helper.start({}));
        QVERIFY(!Helper.next("ready").isEmpty());
        Helper.send({{"type", "attached"}});
        const auto Path = config_.filePath("libraries.md");
        const auto Loaded = [&] {
            QStringList Names;
            for (const auto &Name : Helper.measure()["libraries"].toArray()) Names.append(Name.toString());
            Names.sort();
            return Names;
        };
        QVERIFY(Helper.render(Path, "# Plain\n\nText with 5 $ and `code`.\n\n    indented\n"));
        QCOMPARE(Loaded(), QStringList{});
        QVERIFY(Helper.render(Path, "# Math\n\n$x^2$\n"));
        QCOMPARE(Loaded(), QStringList{"katex"});
        QVERIFY(Helper.render(Path, "# Code\n\n```cpp\nint main() {}\n```\n"));
        QCOMPARE(Loaded(), QStringList({"highlight", "katex"}));
        QVERIFY(Helper.render(Path, "# Diagram\n\n```mermaid\ngraph LR\n A-->B\n```\n"));
        QCOMPARE(Loaded(), QStringList({"highlight", "katex", "mermaid"}));
    }
    void rendererServesNextDocument()
    {
        MarkdownProcessView::ReleaseIdle();
        const auto Restore = qScopeGuard([] { MarkdownProcessView::ReleaseIdle(); MarkdownProcessView::SetIdleLifetime(60000); });
        const auto Renderers = [] {
            QList<qint64> Ids;
            for (auto *Process : qApp->findChildren<QProcess *>(Qt::FindDirectChildrenOnly))
                if (Process->state() != QProcess::NotRunning && QFileInfo(Process->program()).fileName() == "hc-markdown-render.exe")
                    Ids.append(Process->processId());
            return Ids;
        };
        // As in the viewer, the window stays when a document goes.
        QWidget Window;
        Window.resize(1100, 800);
        auto *Pane = new DocumentViewPane(&Window);
        Pane->resize(Window.size());
        // Nothing runs before a Markdown document is opened.
        QVERIFY(Renderers().isEmpty());
        QVERIFY(Pane->Load(input(), true, false));
        Window.show();
        const auto Rendered = [&] {
            auto *Md = Pane->findChild<MarkdownDocumentView *>();
            return Md && hc::tests::MarkdownRendered(Md->State());
        };
        QTRY_VERIFY_WITH_TIMEOUT(Rendered(), 30000);
        QCOMPARE(Renderers().size(), 1);
        const auto First = Renderers().constFirst();
        QTRY_COMPARE(shownBy(*Pane), First);
        Pane->findChild<MarkdownDocumentView *>()->SetPreviewZoom(150);

        auto Next = input();
        Next.path_ = config_.filePath("next.md");
        Next.text_ = "# Next\n\n" + SyncProbe::tokenParagraph(7) + '\n';
        Next.bytes_ = Next.text_.toUtf8();
        QVERIFY(Pane->Load(Next, true, false));
        QTRY_VERIFY_WITH_TIMEOUT(Rendered(), 30000);
        QCOMPARE(Renderers(), QList<qint64>{First});
        QTRY_COMPARE(shownBy(*Pane), First);
        SyncProbe Probe(*Pane);
        QCOMPARE(Probe.md_->Headings().size(), 1);
        QCOMPARE(Probe.md_->Headings().constFirst().first, QStringLiteral("Next"));
        const auto Token = Probe.measure({{"tokens", QJsonArray{"q7t3"}}})["tokens"].toObject()["q7t3"].toObject();
        QVERIFY(Token["visible"].toBool());

        // A second document at the same time has its own renderer. Only one waits afterwards, and not for long.
        QWidget Second;
        Second.resize(900, 700);
        auto *Other = new DocumentViewPane(&Second);
        Other->resize(Second.size());
        QVERIFY(Other->Load(input(), true, false));
        Second.show();
        QTRY_VERIFY_WITH_TIMEOUT(hc::tests::MarkdownRendered(Other->findChild<MarkdownDocumentView *>()->State()), 30000);
        QCOMPARE(Renderers().size(), 2);
        QTRY_VERIFY(shownBy(*Other) != 0 && shownBy(*Other) != First);
        QCOMPARE(shownBy(*Pane), First);
        MarkdownProcessView::SetIdleLifetime(3000);
        delete Pane;
        QCOMPARE(MarkdownProcessView::IdleProcessId(), First);
        delete Other;
        QVERIFY(MarkdownProcessView::IdleProcessId() != 0 && MarkdownProcessView::IdleProcessId() != First);
        QTRY_COMPARE(Renderers().size(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(Renderers().isEmpty(), 10000);
        QCOMPARE(MarkdownProcessView::IdleProcessId(), 0);
    }
    void largeMarkdownShowsSource()
    {
        DocumentViewPane Pane;
        auto Input = input();
        Input.text_ = QString(8 * 1024 * 1024 + 1, 'x');
        Input.bytes_ = Input.text_.toUtf8();
        QVERIFY(Pane.Load(Input, true, false));
        Pane.show();
        auto *Md = Pane.findChild<MarkdownDocumentView *>();
        QVERIFY(Md);
        QTRY_COMPARE(Md->State()["mode"].toString(), QString("source"));
        QVERIFY(!Md->State()["error"].toString().isEmpty());
        QVERIFY(Md->State()["requestedRevision"].toInteger() < 0);
        QCOMPARE(Pane.Content().size(), Input.text_.size());
    }
    void readerAndSource()
    {
        DocumentViewPane Pane;
        Pane.resize(1100, 800);
        QVERIFY(Pane.Load(input(), true, false));
        Pane.show();
        auto *Md = Pane.findChild<MarkdownDocumentView *>();
        QVERIFY(Md);
        QVERIFY(!Md->SourceVisible());
        QTRY_VERIFY2_WITH_TIMEOUT(hc::tests::MarkdownRendered(Md->State()),
                                 qPrintable(QString::fromUtf8(QJsonDocument(Md->State()).toJson(QJsonDocument::Compact))),
                                 15000);
        QCOMPARE(Md->State()["problems"].toInt(), 0);
        auto *Tree = Md->findChild<QTreeWidget *>();
        QCOMPARE(Tree->topLevelItemCount(), 1);
        QCOMPARE(Tree->topLevelItem(0)->childCount(), 2);
        const auto Original = Pane.Content();
        QVERIFY(Pane.RunViewCommand("markdown.toggleSource"));
        QVERIFY(Md->SourceVisible());
        QCOMPARE(Pane.Content(), Original);
        QVERIFY(Pane.RunViewCommand("markdown.toggleSource"));
        for (const auto &F : Pane.StatusFields())
            QVERIFY(F.id_ != "position" && F.id_ != "encoding");
        Pane.raise();
        Pane.activateWindow();
        QTest::qWait(500);
        Pane.screen()
            ->grabWindow(0, Pane.mapToGlobal(QPoint()).x(), Pane.mapToGlobal(QPoint()).y(), Pane.width(), Pane.height())
            .save(QDir::currentPath() + "/_build/markdown-implementation/viewer.png");
    }
    void previewAlignment()
    {
        DocumentViewPane Pane;
        Pane.resize(1100, 700);
        QVERIFY(Pane.Load(input(), true, true));
        Pane.show();
        auto *Text = Pane.findChild<QTextView *>();
        auto *Preview = Pane.findChild<QWidget *>("markdownPreview");
        QVERIFY(Text && Preview);
        for (const bool Ruler : {true, false, true})
        {
            Text->setRulerVisible(Ruler);
            QTRY_COMPARE(Preview->mapToGlobal(QPoint{}).y(), Text->Backend()->widget()->mapToGlobal(QPoint{}).y());
        }
        QVERIFY(Pane.RunViewCommand("markdown.preview"));
        QTRY_COMPARE(Preview->geometry().top(), 0);
    }
    void newMarkdownSplitAndMenu()
    {
        QSplitter Saved;
        Saved.addWidget(new QWidget);
        Saved.addWidget(new QWidget);
        Saved.setSizes({600, 400});
        AppSettings Settings;
        const auto Previous = Settings.value("markdown/layout/editor");
        const auto Restore = qScopeGuard([&] { Settings.setValue("markdown/layout/editor", Previous); Settings.sync(); });
        Settings.setValue("markdown/layout/editor", QString::fromLatin1(Saved.saveState().toBase64()));
        Settings.sync();
        DocumentViewPane Pane;
        Pane.resize(1280, 800);
        auto Input = input();
        Input.text_.clear();
        Input.bytes_.clear();
        QVERIFY(Pane.Load(Input, true, true));
        auto *Md = Pane.findChild<MarkdownDocumentView *>();
        QVERIFY(Md);
        Pane.TakeToolPanels();
        Pane.show();
        auto *Split = Md->findChild<QSplitter *>(QString(), Qt::FindDirectChildrenOnly);
        QVERIFY(Split);
        QCOMPARE(Split->count(), 2);
        QTRY_VERIFY(Split->sizes()[1] > Split->width() / 3 && Split->sizes()[1] < Split->width() / 2);
        for (const auto &Pair : {std::pair{"source", "source"}, std::pair{"preview", "preview"},
                                 std::pair{"split", "split"}, std::pair{"toggleToc", "outline"}, std::pair{"syncScroll", "sync"}})
        {
            auto *Own = Md->Toolbar()->findChild<QAction *>(QString("markdown.") + Pair.first);
            auto *Menu = Pane.findChild<QAction *>(QString("markdownView.") + Pair.second);
            QVERIFY(Own && Menu);
            Own->trigger();
            QCOMPARE(Menu->isChecked(), Own->isChecked());
            Menu->trigger();
            QCOMPARE(Menu->isChecked(), Own->isChecked());
        }
    }
    void splitAndSync()
    {
        DocumentViewPane Pane;
        Pane.resize(1280, 850);
        QVERIFY(Pane.Load(input(), true, true));
        Pane.show();
        auto *Md = Pane.findChild<MarkdownDocumentView *>();
        QCOMPARE(Md->State()["mode"].toString(), QString("split"));
        QVERIFY(!Md->CanRun("markdown.positionSync"));
        QVERIFY(Md->CanRun("markdown.syncScroll"));
        QVERIFY(Pane.RunViewCommand("markdown.syncScroll"));
        QVERIFY(!Md->State()["scrollSync"].toBool());
        QTRY_VERIFY2_WITH_TIMEOUT(Md->State()["renderedRevision"].toInteger(-2) == Md->State()["revision"].toInteger(-1),
                                 qPrintable(QString::fromUtf8(QJsonDocument(Md->State()).toJson(QJsonDocument::Compact))),
                                 30000);
        Pane.raise();
        Pane.activateWindow();
        QTest::qWait(500);
        Pane.screen()
            ->grabWindow(0, Pane.mapToGlobal(QPoint()).x(), Pane.mapToGlobal(QPoint()).y(), Pane.width(), Pane.height())
            .save(QDir::currentPath() + "/_build/markdown-implementation/editor.png");
        auto *Text = Pane.findChild<QTextView *>();
        QVERIFY(Text);
        const auto Original = Pane.Content();
        Text->ReplaceContent("# 수정\n\n$$invalid\\unknown$$\n");
        QTRY_VERIFY2_WITH_TIMEOUT(Md->State()["renderedRevision"].toInteger(-2) == Md->State()["revision"].toInteger(-1),
                                 qPrintable(QString::fromUtf8(QJsonDocument(Md->State()).toJson(QJsonDocument::Compact))),
                                 30000);
        QVERIFY(Md->State()["problems"].toInt() > 0);
        QCOMPARE(Md->RenderProblemCount(), Md->State()["problems"].toInt());
        bool ProblemField = false;
        for (const auto &F : Md->StatusFields())
            ProblemField = ProblemField || (F.id_ == "render" && F.text_ == QStringLiteral("렌더링 문제 %1건").arg(Md->RenderProblemCount()));
        QVERIFY(ProblemField);
        QVERIFY(Pane.Content() != Original);
        QVERIFY(Pane.RunViewCommand("markdown.preview"));
        QVERIFY(Pane.Content().contains("# "));
        QVERIFY(!Pane.Content().contains("<html"));
        Pane.grab().save(config_.filePath("editor.png"));
    }
    // Plan 8.2: one toolbar row, picker status fields with their data, and the Korean context menus.
    void chromeToolbarStatusAndMenus()
    {
        DocumentViewPane Pane;
        Pane.resize(1100, 800);
        QVERIFY(Pane.Load(input(), true, true));
        Pane.show();
        auto *Md = Pane.findChild<MarkdownDocumentView *>();
        QVERIFY(Md);
        QVERIFY(Pane.RunViewCommand("markdown.split"));
        auto *Bar = Md->Toolbar();
        QCOMPARE(Bar->objectName(), QString("markdownToolbar"));
        const auto Find = [Bar](std::initializer_list<const char *> Names) -> QAction * {
            for (auto *A : Bar->actions())
                for (const auto *Name : Names)
                    if (A->objectName() == QLatin1String(Name))
                        return A;
            return nullptr;
        };
        for (const auto *Id : {"markdown.preview", "markdown.source", "markdown.split", "markdown.toggleToc", "markdown.syncScroll",
                               "markdown.zoomOut", "markdown.zoomIn", "markdown.refresh", "markdown.find"})
            QVERIFY2(Find({Id}), Id);
        // The text editor's replace, wrap and whitespace join the row; its own bar stays hidden.
        auto *Replace = Find({"textToolbar.replace", "text.replaceBar"});
        auto *Wrap = Find({"textToolbar.wordWrap", "text.wordWrap"});
        auto *Whitespace = Find({"textToolbar.whitespace", "text.whitespace"});
        QVERIFY(Replace && Wrap && Whitespace);
        QVERIFY(!Find({"textToolbar.find", "text.find", "text.readOnly"}));
        QToolBar *SourceBar = nullptr;
        for (auto *Other : Pane.findChildren<QToolBar *>())
            if (Other != Bar && Other->findChild<QAction *>("text.readOnly", Qt::FindDirectChildrenOnly))
                SourceBar = Other;
        QVERIFY(SourceBar && !SourceBar->isVisible());
        QVERIFY(Replace->isVisible() && Wrap->isVisible() && Whitespace->isVisible());
        QVERIFY(Pane.RunViewCommand("markdown.preview"));
        QVERIFY(!Replace->isVisible() && !Wrap->isVisible() && !Whitespace->isVisible());
        QTRY_VERIFY2_WITH_TIMEOUT(Md->State()["renderedRevision"].toInteger(-2) == Md->State()["revision"].toInteger(-1),
                                 qPrintable(QString::fromUtf8(QJsonDocument(Md->State()).toJson(QJsonDocument::Compact))),
                                 30000);

        // Status fields: heading · zoom · render are pickers; the zoom starts the right-aligned group.
        const auto Field = [Md](const char *Id) {
            for (const auto &F : Md->StatusFields())
                if (F.id_ == QLatin1String(Id))
                    return F;
            return DocumentStatusField{};
        };
        QVERIFY(Field("heading").picker_);
        QVERIFY(Field("heading").text_.endsWith(" %"));
        QVERIFY(Field("mdzoom").picker_ && Field("mdzoom").trailing_);
        QCOMPARE(Field("mdzoom").text_, QStringLiteral("미리보기 100 %"));
        QVERIFY(Field("render").picker_);
        QCOMPARE(Field("render").text_, QStringLiteral("렌더링 최신"));
        QVERIFY(!Field("markdown.viewMode").id_.isEmpty());
        QCOMPARE(Md->RenderProblemCount(), 0);
        QVERIFY(Md->RenderedAt().isValid());

        // Zoom: direct value, command with a value, reset, bounds.
        Md->SetPreviewZoom(125);
        QCOMPARE(Md->PreviewZoomPercent(), 125);
        QCOMPARE(Field("mdzoom").text_, QStringLiteral("미리보기 125 %"));
        QVERIFY(Md->Run("markdown.zoomReset"));
        QCOMPARE(Md->PreviewZoomPercent(), 100);
        QVERIFY(Md->CanRun("markdown.zoomSet"));
        QVERIFY(Md->Run("markdown.zoomSet", 150));
        QCOMPARE(Md->State()["zoom"].toInt(), 150);
        Md->SetPreviewZoom(1000);
        QCOMPARE(Md->PreviewZoomPercent(), MarkdownDocumentView::MaxZoomPercent);
        QVERIFY(Md->Run("markdown.zoomReset"));

        // Headings: outline order, source lines and depth.
        const auto Headings = Md->Headings();
        QCOMPARE(Headings.size(), 3);
        QCOMPARE(Headings[0].first, QStringLiteral("제목"));
        QCOMPARE(Headings[0].second, 1);
        QCOMPARE(Headings[1].second, 3);
        QCOMPARE(Headings[2].second, 7);
        QCOMPARE(Md->HeadingDepth(0), 0);
        QCOMPARE(Md->HeadingDepth(2), 1);
        Md->GoToHeading(2);
        QCOMPARE(Md->CurrentHeadingIndex(), 2);

        // Preview menu: the renderer's report opens the host's Korean menu.
        auto *Preview = Md->findChild<MarkdownProcessView *>();
        QVERIFY(Preview);
        QStringList Labels;
        onNextMenu([&](QMenu *Menu) {
            for (auto *A : Menu->actions())
                if (!A->isSeparator())
                    Labels << A->text();
        });
        emit Preview->Reported({{"type", "context"}, {"x", 30}, {"y", 30}, {"selection", ""}, {"link", "https://example.com/"},
                                {"fragment", ""}, {"line", 1}, {"column", 0}});
        QTRY_VERIFY(!Labels.isEmpty());
        QCOMPARE(Labels, (QStringList{QStringLiteral("복사"), QStringLiteral("전체 선택"), QStringLiteral("소스에서 이 위치 보기"),
                                      QStringLiteral("링크 열기"), QStringLiteral("링크 주소 복사"), QStringLiteral("미리보기 확대"),
                                      QStringLiteral("미리보기 축소"), QStringLiteral("미리보기 원래 크기"), QStringLiteral("미리보기 갱신"),
                                      QStringLiteral("개요"), QStringLiteral("스크롤 동기화")}));

        // Outline menu, and its copy item.
        // The toolbar (and its actions) lives in the pane's layout, outside the Markdown view.
        auto *Toc = Md->Toolbar()->findChild<QAction *>("markdown.toggleToc");
        auto *Tree = Md->findChild<QTreeWidget *>();
        QVERIFY(Toc && Tree);
        const bool TocShown = Toc->isChecked();
        if (!TocShown)
            Toc->trigger();
        QTRY_VERIFY(Tree->isVisible());
        QStringList OutlineLabels;
        onNextMenu([&](QMenu *Menu) {
            for (auto *A : Menu->actions())
            {
                if (A->isSeparator())
                    continue;
                OutlineLabels << A->text();
                if (A->text() == QStringLiteral("제목 텍스트 복사"))
                    A->trigger();
            }
        });
        emit Tree->customContextMenuRequested(Tree->visualItemRect(Tree->topLevelItem(0)).center());
        QTRY_VERIFY(!OutlineLabels.isEmpty());
        QCOMPARE(OutlineLabels, (QStringList{QStringLiteral("이 제목으로 이동"), QStringLiteral("모두 펼치기"), QStringLiteral("모두 접기"),
                                             QStringLiteral("제목 텍스트 복사")}));
        QTRY_COMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("제목"));
        if (!TocShown)
            Toc->trigger();

        // Source menu's "미리보기에서 이 위치 보기" shows the preview beside a source-only view.
        QVERIFY(Pane.RunViewCommand("markdown.source"));
        QVERIFY(!Preview->isVisible());
        Md->ShowSourceLineInPreview();
        QCOMPARE(Md->State()["mode"].toString(), QString("split"));
        QTRY_VERIFY(Preview->isVisible());
    }
    void previewFocus() {
        DocumentViewPane Pane;Pane.resize(1100,800);QVERIFY(Pane.Load(input(),true,true));Pane.show();Pane.activateWindow();
        QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Pane.winId())));QVERIFY(QTest::qWaitForWindowActive(&Pane));auto* Md=Pane.findChild<MarkdownDocumentView*>();QVERIFY(Md);
        auto* Input=Pane.InputWidget();QVERIFY(Input);Input->setFocus();
        for(int Pass=0;Pass<3;++Pass) {
            Md->Refresh(true);
            QTRY_COMPARE_WITH_TIMEOUT(Md->State()["renderedRevision"].toInteger(-2),Md->State()["revision"].toInteger(-1),30000);
            QTRY_VERIFY(Input->hasFocus());
            QTRY_COMPARE(GetFocus(),reinterpret_cast<HWND>(Input->effectiveWinId()));
        }
    }
    void previewStartupKeyboard()
    {
        TextInput I=input();I.text_="# Keyboard\n\n";
        for(int N=0;N<200;++N)I.text_+=QString("Paragraph %1 with enough text to scroll.\n\n").arg(N);
        I.bytes_=I.text_.toUtf8();
        DocumentViewPane Pane;Pane.resize(1100,800);QVERIFY(Pane.Load(I,true,false));Pane.show();Pane.activateWindow();
        QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Pane.winId())));QVERIFY(QTest::qWaitForWindowActive(&Pane));Pane.Focus();
        auto* Preview=Pane.findChild<MarkdownProcessView*>();auto* Md=Pane.findChild<MarkdownDocumentView*>();QVERIFY(Preview && Md);
        QTRY_VERIFY_WITH_TIMEOUT(Preview->HasFocus(),30000);
        const auto Key=[](WORD Code) {INPUT Events[2]{};for(auto& E:Events){E.type=INPUT_KEYBOARD;E.ki.wVk=Code;E.ki.dwFlags=KEYEVENTF_EXTENDEDKEY;}Events[1].ki.dwFlags|=KEYEVENTF_KEYUP;return SendInput(2,Events,sizeof(INPUT));};
        QTest::qWait(500);QCOMPARE(Key(VK_NEXT),UINT(2));
        QTRY_VERIFY_WITH_TIMEOUT(Md->State()["previewScroll"].toObject()["progress"].toInt()>0,5000);
        QSignalSpy Escape(&Pane,&DocumentViewPane::EscapeRequested);QCOMPARE(Key(VK_ESCAPE),UINT(2));QTRY_COMPARE(Escape.count(),1);
        QVERIFY(Pane.RunViewCommand("markdown.toggleSource"));QVERIFY(Md->SourceVisible());QTRY_VERIFY(Pane.InputWidget()->hasFocus());
        QVERIFY(Pane.RunViewCommand("markdown.toggleSource"));QTRY_VERIFY(Preview->HasFocus());
    }
    void continuousScrollSync_data()
    {
        QTest::addColumn<bool>("TallImage");QTest::addColumn<bool>("SourceWrap");QTest::addColumn<bool>("PreviewWrap");
        QTest::newRow("paragraphs")<<false<<true<<true;
        for(bool SourceWrap:{false,true})for(bool PreviewWrap:{false,true})
            QTest::newRow(qPrintable(QString("image-source%1-preview%2").arg(SourceWrap).arg(PreviewWrap)))<<true<<SourceWrap<<PreviewWrap;
    }
    void continuousScrollSync()
    {
        QFETCH(bool,TallImage);QFETCH(bool,SourceWrap);QFETCH(bool,PreviewWrap);QTemporaryDir Temp;int ImageLine=0;
        AppSettings Settings;Settings.setValue("markdown/scrollSync",true);Settings.sync();
        TextInput I=input();I.path_=Temp.filePath("guide.md");I.text_="# Scroll\n\n";
        QImage Image(420,1400,QImage::Format_RGB32);Image.fill(QColor("#6688aa"));QVERIFY(Image.save(Temp.filePath("tall.png")));
        for(int N=0;N<180;++N) {
            if(TallImage && N==45){ImageLine=I.text_.count('\n')+1;I.text_+="![Tall image](tall.png)\n\n";}
            const auto Paragraph=SyncProbe::tokenParagraph(N);
            I.text_+=PreviewWrap?Paragraph+"\n\n":QString(3,QChar(96))+"text\n"+Paragraph+"\n"+QString(3,QChar(96))+"\n\n";
        }
        I.bytes_=I.text_.toUtf8();DocumentViewPane Pane;Pane.resize(1300,850);QVERIFY(Pane.Load(I,true,true));Pane.show();Pane.activateWindow();
        QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Pane.winId())));QVERIFY(QTest::qWaitForWindowActive(&Pane));auto* Md=Pane.findChild<MarkdownDocumentView*>();QVERIFY(Md);
        QVERIFY(Pane.RunViewCommand("markdown.split"));Pane.Focus();
        SyncProbe Probe(Pane);QVERIFY(Probe.valid());auto* Text=Probe.text_;auto* Backend=Probe.backend_;
        Text->setWordWrap(SourceWrap);QTest::qWait(300);QCOMPARE(Backend->Send(SCI_GETWRAPMODE)!=SC_WRAP_NONE,SourceWrap);
        QTRY_COMPARE_WITH_TIMEOUT(Md->State()["renderedRevision"].toInteger(),Md->State()["revision"].toInteger(),30000);
        QCOMPARE(Probe.measure({{"textRows",true}})["textRows"].toInt()>1,PreviewWrap);
        for(const double Line:{double(ImageLine?ImageLine:90)-20.2,double(ImageLine?ImageLine:90)-4.4,double(ImageLine?ImageLine:90)+.1,double(ImageLine?ImageLine:90)+.6,double(ImageLine?ImageLine:90)+20.4}){
            Backend->scrollFractionalLineToViewportRatio(Line,.5);QVERIFY(Probe.check(QString("scroll %1").arg(Line)));
        }
        const auto Paragraph50=I.text_.indexOf("Paragraph 50 ");QVERIFY(Paragraph50>0);
        Backend->Send(SCI_GOTOPOS,I.text_.left(Paragraph50).toUtf8().size());Pane.Focus();
        QVERIFY(Probe.check("caret at paragraph 50"));
        QTRY_VERIFY_WITH_TIMEOUT(Md->State()["previewScroll"].toObject()["position"].toObject()["visible"].toBool(),5000);
        QCOMPARE(Md->State()["previewScroll"].toObject()["position"].toObject()["line"].toInt(),Text->currentLine());
        // D5: horizontal moves keep the caret's character aligned. The preview moves only when that
        // character's rendered line changes, at most once per key, and never back and forth.
        const auto CaretLine=Backend->Send(SCI_LINEFROMPOSITION,Backend->Send(SCI_GETCURRENTPOS));
        const auto RowStart=Backend->Send(SCI_POSITIONFROMLINE,CaretLine),LineEnd=Backend->Send(SCI_GETLINEENDPOSITION,CaretLine);
        auto Boundary=LineEnd;
        if(SourceWrap) {
            const auto FirstY=Backend->Send(SCI_POINTYFROMPOSITION,0,RowStart);
            for(auto Pos=Backend->Send(SCI_POSITIONAFTER,RowStart);Pos<LineEnd;Pos=Backend->Send(SCI_POSITIONAFTER,Pos))
                if(Backend->Send(SCI_POINTYFROMPOSITION,0,Pos)>FirstY){Boundary=Pos;break;}
            QVERIFY(Boundary<LineEnd);
        }
        QList<qintptr> Bases{RowStart};
        if(SourceWrap)Bases.append(Backend->Send(SCI_POSITIONBEFORE,Backend->Send(SCI_POSITIONBEFORE,Boundary)));
        Bases.append(Backend->Send(SCI_POSITIONBEFORE,Backend->Send(SCI_POSITIONBEFORE,LineEnd)));
        int Crossings=0;
        const auto Where=[&]{const auto A=Md->State()["sourceAnchor"].toObject();return std::pair{A["line"].toInt(),A["column"].toInt()};};
        for(const auto Base:Bases) {
            Backend->Send(SCI_GOTOPOS,Base);
            QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Pane.winId())));
            Backend->widget()->setFocus();SetFocus(reinterpret_cast<HWND>(Backend->widget()->effectiveWinId()));QTRY_VERIFY(Backend->widget()->hasFocus());
            QVERIFY(Probe.check(QString("base %1").arg(Base)));
            for(int Step=0;Step<8;++Step) {
                const bool Right=Step<4;const auto BeforePos=Backend->Send(SCI_GETCURRENTPOS),BeforeLine=Backend->Send(SCI_LINEFROMPOSITION,BeforePos);
                const auto BeforeRow=Backend->Send(SCI_POINTYFROMPOSITION,0,BeforePos);const auto BeforeAnchor=Where();
                const auto BeforeRequests=Md->State()["scrollRequests"].toInteger();
                QTest::keyClick(Backend->widget(),Right?Qt::Key_Right:Qt::Key_Left);
                const auto AfterPos=Backend->Send(SCI_GETCURRENTPOS);
                QVERIFY2(AfterPos!=BeforePos,qPrintable(QString("base %1 step %2 position %3 focus %4").arg(Base).arg(Step).arg(BeforePos).arg(Backend->widget()->hasFocus())));
                QVERIFY(Probe.check(QString("base %1 step %2").arg(Base).arg(Step)));
                QVERIFY2(Md->State()["scrollRequests"].toInteger()-BeforeRequests<=1,"One key sent several scroll requests");
                const auto AfterAnchor=Where();
                QVERIFY2(Right?AfterAnchor>=BeforeAnchor:AfterAnchor<=BeforeAnchor,"The anchor moved against the caret");
                if(Backend->Send(SCI_LINEFROMPOSITION,AfterPos)!=BeforeLine || Backend->Send(SCI_POINTYFROMPOSITION,0,AfterPos)!=BeforeRow)++Crossings;
            }
        }
        QVERIFY(Crossings>0);
        Backend->Send(SCI_GOTOPOS,I.text_.left(Paragraph50).toUtf8().size());Pane.Focus();QVERIFY(Probe.check("caret back at paragraph 50"));
        for(int Step=0;Step<24;++Step){
            QTest::keyClick(Pane.InputWidget(),Step<12?Qt::Key_Down:Qt::Key_Up,Step%3==0?Qt::ControlModifier:Qt::NoModifier);
            QVERIFY(Probe.check(QString("vertical step %1").arg(Step)));
        }
        // W9-3: a width change reflows both panes; the preview re-applies the anchor by itself.
        Pane.resize(1050,850);QVERIFY(Probe.check("narrower window"));Pane.resize(1300,850);QVERIFY(Probe.check("wider window"));
        if(TallImage) {
            const auto Start=Backend->Send(SCI_POSITIONFROMLINE,ImageLine-1),End=Backend->Send(SCI_GETLINEENDPOSITION,ImageLine-1);
            Backend->Send(SCI_GOTOPOS,Start+(End-Start)/2);
            Backend->scrollFractionalLineToViewportRatio(ImageLine+.4,.5);QVERIFY(Probe.check("image line"));QTest::qWait(400);
            const auto Offset=Md->State()["previewScroll"].toObject()["offset"].toDouble();
            for(int Pass=0;Pass<3;++Pass) {
                Md->Refresh(true);QTRY_COMPARE_WITH_TIMEOUT(Md->State()["renderedRevision"].toInteger(),Md->State()["revision"].toInteger(),30000);
                for(int Sample=0;Sample<12;++Sample){QTest::qWait(50);QVERIFY2(qAbs(Md->State()["previewScroll"].toObject()["offset"].toDouble()-Offset)<2,qPrintable(QString("refresh %1 sample %2: %3 -> %4 source %5").arg(Pass).arg(Sample).arg(Offset).arg(Md->State()["previewScroll"].toObject()["offset"].toDouble()).arg(QString::fromUtf8(QJsonDocument(Md->State()["sourceAnchor"].toObject()).toJson(QJsonDocument::Compact)))));}
            }
        }
        // W9-5: nothing is computed while the editor is idle.
        QTest::qWait(300);const auto Syncs=Md->State()["anchorSyncs"].toInteger();QTest::qWait(1000);QCOMPARE(Md->State()["anchorSyncs"].toInteger(),Syncs);
        Probe.summary(QString("Markdown %1").arg(QTest::currentDataTag()));
    }
    void previewWheelWithoutFocusMovesSource()
    {
        // D2: the pointer scrolls the preview under it while the source keeps the focus; the
        // source follows and the preview does not jump back.
        SyncFixture F;QVERIFY(F.open(220));SyncProbe Probe(*F.pane_);QVERIFY(Probe.valid());
        auto* Md=Probe.md_;auto* Backend=Probe.backend_;QTRY_VERIFY(Backend->widget()->hasFocus());
        QVERIFY(Probe.check("initial"));const int Top=Backend->firstVisibleLine();
        const auto Rect=nativeRect(Probe.preview_);QVERIFY(Rect.isValid());SetCursorPos(Rect.center().x(),Rect.center().y());QTest::qWait(100);
        for(int Notch=0;Notch<6;++Notch){sendMouse(MOUSEEVENTF_WHEEL,-WHEEL_DELTA);QTest::qWait(60);}
        QTRY_VERIFY_WITH_TIMEOUT(Backend->firstVisibleLine()>Top,5000);
        QVERIFY(Backend->widget()->hasFocus());QVERIFY(!Md->State()["previewScroll"].toObject()["top"].toBool());
        QTest::qWait(400);const auto Offset=Md->State()["previewScroll"].toObject()["offset"].toDouble();
        // The source's own echo must not move the preview the user placed.
        QTest::qWait(1000);QVERIFY(qAbs(Md->State()["previewScroll"].toObject()["offset"].toDouble()-Offset)<2);
        QVERIFY2(Probe.previewSynced(),qPrintable(Probe.failure_));
        Probe.summary("Markdown preview wheel");
    }
    void previewScrollWithoutPageInputKeepsSync()
    {
        // Scrollbar drags and presses deliver no page input events. A preview scroll that no
        // request, input or layout change explains counts as the user's, so the source follows.
        // Find-in-page scrolls the same way and is driven here without synthetic hit testing.
        SyncFixture F;QVERIFY(F.open(400));SyncProbe Probe(*F.pane_);QVERIFY(Probe.valid());
        auto* Backend=Probe.backend_;QVERIFY(Probe.check("initial"));const int Top=Backend->firstVisibleLine();
        QTest::qWait(400);Probe.preview_->Send({{"type","find"},{"text","q300t30"}});
        QTRY_VERIFY_WITH_TIMEOUT(Probe.md_->State()["previewScroll"].toObject()["intent"].toString()=="scrollbar",5000);
        QTRY_VERIFY_WITH_TIMEOUT(Backend->firstVisibleLine()>Top+100,5000);
        QVERIFY2(QTest::qWaitFor([&]{return Probe.previewSynced();},3000),qPrintable(Probe.failure_));
        Probe.summary("Markdown scroll without page input");
    }
    void caretMoveKeepsSourceWithWholePreviewInView()
    {
        // The source scrolls while the preview shows its whole page: consecutive lines join into one
        // paragraph there. A caret move tells the preview the caret's line, and the preview answers with
        // its position. That answer is not the user's scroll. Taken for one, it said "top" and the source
        // jumped to its first line on the first key after a pause, leaving the caret below the visible rows.
        AppSettings Settings;Settings.setValue("markdown/scrollSync",true);Settings.setValue("markdown/autoPreview",true);Settings.sync();
        SyncFixture F;
        {
            F.input_.path_=F.temp_.filePath("short.md");F.input_.encoding_="UTF-8";F.input_.eol_="LF";F.input_.text_="# Short\n\n";
            for(int N=0;N<90;++N)F.input_.text_+=QString("word%1\n").arg(N);
            F.input_.bytes_=F.input_.text_.toUtf8();F.pane_=std::make_unique<DocumentViewPane>();F.pane_->resize(1300,700);
            QVERIFY(F.pane_->Load(F.input_,true,true));F.pane_->show();F.pane_->activateWindow();
            QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(F.pane_->winId())));QVERIFY(QTest::qWaitForWindowActive(F.pane_.get()));
            QVERIFY(F.pane_->RunViewCommand("markdown.split"));F.pane_->Focus();
        }
        SyncProbe Probe(*F.pane_);QVERIFY(Probe.valid());auto* Md=Probe.md_;auto* Backend=Probe.backend_;
        QTRY_VERIFY_WITH_TIMEOUT(Md->State()["renderedRevision"].toInteger()>0
            && Md->State()["renderedRevision"].toInteger()==Md->State()["revision"].toInteger(),30000);
        QTRY_VERIFY(Backend->widget()->hasFocus());
        const auto CaretShown=[&]{
            const auto Y=Backend->Send(SCI_POINTYFROMPOSITION,0,Backend->Send(SCI_GETCURRENTPOS));
            return Y>=0 && Y+Backend->textHeight(0)<=Probe.viewport_->height();
        };
        Backend->Send(SCI_DOCUMENTEND);
        QTRY_VERIFY_WITH_TIMEOUT(Backend->firstVisibleLine()>0 && CaretShown(),5000);
        QTRY_VERIFY_WITH_TIMEOUT(Md->State()["previewScroll"].toObject()["top"].toBool()
            && Md->State()["previewScroll"].toObject()["bottom"].toBool(),5000);
        for(int Step=0;Step<4;++Step){
            // Each key comes after the preview's own guards (300 ms after a request, 500 ms after input) ran out.
            QTest::qWait(700);const int Top=Backend->firstVisibleLine();
            QTest::keyClick(Backend->widget(),Qt::Key_Up);QTest::qWait(500);
            const auto Where=QString("step %1: first visible %2 -> %3, line %4, preview %5").arg(Step).arg(Top).arg(Backend->firstVisibleLine())
                .arg(Probe.text_->currentLine()+1).arg(QString::fromUtf8(QJsonDocument(Md->State()["previewScroll"].toObject()).toJson(QJsonDocument::Compact)).left(400));
            QVERIFY2(Backend->firstVisibleLine()==Top,qPrintable(Where));QVERIFY2(CaretShown(),qPrintable(Where));
        }
    }
    void previewAnchorTableIsCached()
    {
        // W5: scrolling measures one block per frame; the block table is built per layout.
        SyncFixture F;QVERIFY(F.open(2500));SyncProbe Probe(*F.pane_);QVERIFY(Probe.valid());auto* Md=Probe.md_;
        Md->Run("markdown.focusOtherPane");QTRY_VERIFY_WITH_TIMEOUT(Probe.preview_->HasFocus(),10000);
        const auto Builds=Md->State()["previewScroll"].toObject()["anchorBuilds"].toInteger();
        INPUT Events[2]{};for(auto& E:Events){E.type=INPUT_KEYBOARD;E.ki.wVk=VK_NEXT;E.ki.dwFlags=KEYEVENTF_EXTENDEDKEY;}Events[1].ki.dwFlags|=KEYEVENTF_KEYUP;
        for(int Page=0;Page<20;++Page){QCOMPARE(SendInput(2,Events,sizeof(INPUT)),UINT(2));QTest::qWait(60);}
        QTRY_VERIFY_WITH_TIMEOUT(Md->State()["previewScroll"].toObject()["progress"].toInt()>0,5000);QTest::qWait(300);
        const auto View=Md->State()["previewScroll"].toObject();
        qInfo()<<"Markdown preview scroll: anchorBuilds"<<View["anchorBuilds"].toInteger()-Builds<<"alignments"<<View["alignments"].toInteger()<<"lastBuildMs"<<View["anchorMs"].toDouble();
        QVERIFY(View["anchorBuilds"].toInteger()-Builds<=1);
    }
    void editsKeepSyncBeforeRender()
    {
        // W9-4: with automatic preview off the preview keeps an older revision. Line edits are
        // mapped onto it, so the caret's text stays aligned until the next render.
        AppSettings Settings;Settings.setValue("markdown/autoPreview",false);Settings.sync();
        const auto Restore=qScopeGuard([]{AppSettings S;S.setValue("markdown/autoPreview",true);S.sync();});
        SyncFixture F;
        {
            F.input_.path_=F.temp_.filePath("edit.md");F.input_.encoding_="UTF-8";F.input_.eol_="LF";F.input_.text_="# Edit\n\n";
            for(int N=0;N<160;++N)F.input_.text_+=SyncProbe::tokenParagraph(N)+"\n\n";
            F.input_.bytes_=F.input_.text_.toUtf8();F.pane_=std::make_unique<DocumentViewPane>();F.pane_->resize(1300,850);
            QVERIFY(F.pane_->Load(F.input_,true,true));F.pane_->show();F.pane_->activateWindow();
            QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(F.pane_->winId())));QVERIFY(QTest::qWaitForWindowActive(F.pane_.get()));
            QVERIFY(F.pane_->RunViewCommand("markdown.split"));F.pane_->Focus();
        }
        SyncProbe Probe(*F.pane_);QVERIFY(Probe.valid());auto* Md=Probe.md_;auto* Backend=Probe.backend_;
        QTRY_COMPARE_WITH_TIMEOUT(Md->State()["renderedRevision"].toInteger(),Md->State()["requestedRevision"].toInteger(),30000);
        QTRY_VERIFY_WITH_TIMEOUT(Md->State()["renderedRevision"].toInteger()>0,30000);
        Backend->Send(SCI_GOTOPOS,0);Backend->replace(QString(12,QChar('\n')));
        QVERIFY(Md->State()["revision"].toInteger()>Md->State()["requestedRevision"].toInteger());QVERIFY(Md->State()["lineShifts"].toInt()>0);
        const auto Text=Probe.text_->Content();const auto At=Text.indexOf("Paragraph 70 ");QVERIFY(At>0);
        Backend->Send(SCI_GOTOPOS,Text.left(At).toUtf8().size());Backend->Send(SCI_SCROLLCARET);
        QVERIFY(Probe.check("caret after an unrendered edit"));
        QTest::keyClick(Backend->widget(),Qt::Key_Down);QVERIFY(Probe.check("next row after an unrendered edit"));
    }
    void unchangedInputIsNotRenderedAgain()
    {
        // A render replaces the whole page and keeps the helper's GUI thread busy, and that thread
        // shares its input queue with the editor. Reloads with unchanged options and an edit undone
        // back to the rendered text send nothing; real edits and the explicit refresh still render.
        {AppSettings S;S.setValue("markdown/autoPreview",true);S.sync();}
        DocumentViewPane Pane;Pane.resize(1100,800);
        QVERIFY(Pane.Load(input(),true,true));Pane.show();QVERIFY(Pane.RunViewCommand("markdown.split"));
        auto* Md=Pane.findChild<MarkdownDocumentView*>();QVERIFY(Md);
        const auto Settled=[&]{return Md->State()["renderedRevision"].toInteger(-2)==Md->State()["revision"].toInteger(-1);};
        const auto Requested=[&]{return Md->State()["requestedRevision"].toInteger();};
        QTRY_VERIFY_WITH_TIMEOUT(Settled(),30000);
        const auto First=Requested();
        Md->ReloadPreferences();Md->Refresh();
        QCOMPARE(Requested(),First);QVERIFY(Settled());
        auto* Text=Pane.findChild<QTextView*>();QVERIFY(Text);
        auto* Backend=static_cast<ScintillaQtDirectBackend*>(Text->Backend());
        Backend->Send(SCI_DOCUMENTEND);Backend->replace("x");QVERIFY(!Settled());Backend->Send(SCI_UNDO);
        QTRY_VERIFY_WITH_TIMEOUT(Settled(),5000);
        QCOMPARE(Requested(),First);QCOMPARE(Md->State()["lineShifts"].toInt(),0);
        Backend->replace("y");
        QTRY_VERIFY_WITH_TIMEOUT(Requested()>First,5000);QTRY_VERIFY_WITH_TIMEOUT(Settled(),30000);
        const auto Second=Requested();
        Md->Refresh(true);QVERIFY(Requested()>Second);QTRY_VERIFY_WITH_TIMEOUT(Settled(),30000);
    }
    void editsTravelAsBytes()
    {
        // After the first render an edit sends only its UTF-8 bytes, and the renderer rebuilds only the
        // top-level blocks whose HTML or inner lines changed. Edits at random places, with Korean text,
        // CRLF-free and multi-byte boundaries, leave the page equal to a whole render of the same text.
        // A helper that lost its text asks once for the whole text again.
        {AppSettings S;S.setValue("markdown/autoPreview",true);S.sync();}
        QTemporaryDir Temp;TextInput I=input();I.path_=Temp.filePath("edits.md");I.text_="# 편집 전송\n\n";
        for(int N=0;N<240;++N) {
            if(N%40==0)I.text_+=QString("## 구역 %1\n\n").arg(N/40);
            if(N%60==30)I.text_+="- 항목 하나\n- 항목 둘\n\n> 인용 문단\n\n";
            I.text_+=QString("문단 %1 — 바이트만 보내는 편집과 블록 비교를 확인하는 한국어 문장입니다. \u2603\n\n").arg(N);
        }
        I.bytes_=I.text_.toUtf8();DocumentViewPane Pane;Pane.resize(1200,800);QVERIFY(Pane.Load(I,true,true));Pane.show();
        QVERIFY(Pane.RunViewCommand("markdown.split"));
        SyncProbe Probe(Pane);QVERIFY(Probe.valid());auto* Md=Probe.md_;auto* Backend=Probe.backend_;
        const auto Settled=[&]{return Md->State()["renderedRevision"].toInteger(-2)==Md->State()["revision"].toInteger(-1);};
        const auto Consistent=[&](const char* Step){
            const auto Page=Probe.measure({{"page",true}})["page"].toObject();
            if(Page["lines"].toBool() && Page["text"].toBool())return true;
            qWarning().noquote()<<Step<<QString::fromUtf8(QJsonDocument(Page).toJson(QJsonDocument::Compact));return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(Settled(),30000);QVERIFY(Consistent("first"));
        const auto Edits=Md->State()["editRenders"].toInteger();
        // One paragraph in the middle: one block built, the others kept.
        const auto Middle=QByteArray(I.text_.left(I.text_.indexOf("문단 120 ")).toUtf8()).size();
        Backend->Send(SCI_INSERTTEXT,quintptr(Middle),reinterpret_cast<qintptr>("수정 "));
        QTRY_VERIFY_WITH_TIMEOUT(Settled(),30000);
        QVERIFY(Md->State()["editRenders"].toInteger()>Edits);
        const auto Blocks=Md->State()["blocks"].toObject();
        QVERIFY2(Blocks["built"].toInt()==1 && Blocks["reused"].toInt()>200,qPrintable(QString::fromUtf8(QJsonDocument(Blocks).toJson(QJsonDocument::Compact))));
        QVERIFY(Consistent("middle"));
        // A new line near the top moves every later block by one line without building them again.
        Backend->Send(SCI_INSERTTEXT,quintptr(QByteArray("# 편집 전송\n").size()),reinterpret_cast<qintptr>("\n"));
        QTRY_VERIFY_WITH_TIMEOUT(Settled(),30000);
        QVERIFY(Md->State()["blocks"].toObject()["built"].toInt()<=1);QVERIFY(Consistent("shift"));
        // Random insertions and deletions at character boundaries, several per render.
        std::mt19937 Random(20261110);
        for(int Round=0;Round<12;++Round) {
            for(int Step=0;Step<4;++Step) {
                const auto Length=qint64(Backend->Send(SCI_GETLENGTH));
                const auto At=qint64(Backend->Send(SCI_POSITIONBEFORE,quintptr(Random()%quint32(Length+1))));
                if(Random()%3==0) {
                    auto End=At;for(int N=int(Random()%12);N>0 && End<Length;--N)End=qint64(Backend->Send(SCI_POSITIONAFTER,quintptr(End)));
                    Backend->Send(SCI_DELETERANGE,quintptr(At),End-At);
                } else {
                    static const char* Pieces[]{"가","\n\n## 새 제목\n\n","- 목록\n","**굵게**","\u2603 ","\n> 인용\n\n"};
                    Backend->Send(SCI_INSERTTEXT,quintptr(At),reinterpret_cast<qintptr>(Pieces[Random()%6]));
                }
            }
            QTRY_VERIFY_WITH_TIMEOUT(Settled(),30000);
            QVERIFY(Consistent(qPrintable(QString("round %1").arg(Round))));
        }
        QCOMPARE(Md->State()["resyncs"].toInteger(),0);
        // A restarted helper receives the last request, an edit of a text it no longer has.
        const auto Before=Md->State()["editRenders"].toInteger();
        Backend->Send(SCI_DOCUMENTEND);Backend->replace("끝");QTRY_VERIFY_WITH_TIMEOUT(Md->State()["editRenders"].toInteger()>Before,5000);
        Probe.preview_->Restart();
        QTRY_VERIFY_WITH_TIMEOUT(Md->State()["resyncs"].toInteger()>=1 && Settled(),30000);QVERIFY(Consistent("restart"));
    }
    void viewerEscapeSetting_data()
    {
        QTest::addColumn<bool>("Close");QTest::newRow("enabled")<<true;QTest::newRow("disabled")<<false;
    }
    void viewerEscapeSetting()
    {
        QFETCH(bool,Close);QTemporaryDir Temp;qApp->setProperty("documentViewsConfigDir",Temp.path());
        AppSettings Settings;Settings.setValue("common/closeViewerOnEscape",Close);Settings.sync();
        QFile File(Temp.filePath("keys.md"));QVERIFY(File.open(QIODevice::WriteOnly));File.write("# Keys\n");File.close();
        DocumentWorkspaceWidget Window(Temp.filePath("recovery"),true);Window.show();Window.activateWindow();
        QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Window.winId())));QVERIFY(QTest::qWaitForWindowActive(&Window));Window.Handle({{"action","open"},{"path",File.fileName()}});
        auto* Preview=Window.findChild<MarkdownProcessView*>();QTRY_VERIFY_WITH_TIMEOUT((Preview=Window.findChild<MarkdownProcessView*>()) && Preview->HasFocus(),30000);
        INPUT Events[2]{};for(auto& E:Events){E.type=INPUT_KEYBOARD;E.ki.wVk=VK_ESCAPE;}Events[1].ki.dwFlags=KEYEVENTF_KEYUP;
        QCOMPARE(SendInput(2,Events,sizeof(INPUT)),UINT(2));QTest::qWait(600);QCOMPARE(Window.Snapshot()["closeRequested"].toBool(),Close);
        qApp->setProperty("documentViewsConfigDir",config_.path());
    }
    void documentKeyboard_data()
    {
        // Hosted: the F3 viewer shell (HyperViewer). Otherwise HyperEditor (F4).
        QTest::addColumn<bool>("Hosted");QTest::addColumn<QString>("Name");QTest::addColumn<QString>("Switch");
        QTest::newRow("viewer-markdown-toolbar")<<true<<"keys.md"<<"toolbar";
        QTest::newRow("viewer-markdown-shortcut")<<true<<"keys.md"<<"shortcut";
        QTest::newRow("viewer-markdown-reactivated")<<true<<"keys.md"<<"reactivate";
        QTest::newRow("viewer-text")<<true<<"keys.txt"<<"";
        QTest::newRow("editor-markdown-shortcut")<<false<<"keys.md"<<"shortcut";
        QTest::newRow("editor-text")<<false<<"keys.txt"<<"";
        QTest::newRow("viewer-rst-toolbar")<<true<<"keys.rst"<<"toolbar";
        QTest::newRow("viewer-rst-shortcut")<<true<<"keys.rst"<<"shortcut";
        QTest::newRow("viewer-rst-reactivated")<<true<<"keys.rst"<<"reactivate";
        QTest::newRow("editor-rst-shortcut")<<false<<"keys.rst"<<"shortcut";
    }
    // F3 (viewer shell) and F4 (HyperEditor): real keys reach the source after the document opens, after a Markdown preview
    // switches to its source (toolbar button or Alt+O), after the window is activated again and after a round trip
    // through the preview. The viewer gets HyperCommander's focus request once it is presented, as in the product: it
    // used to park the keyboard on the preview's container, and the helper taking it from there left the application
    // without an active window, so the switch to the source kept every key in the hidden preview.
    void documentKeyboard()
    {
        QFETCH(bool,Hosted);QFETCH(QString,Name);QFETCH(QString,Switch);
        if(Name.endsWith(".rst") && qEnvironmentVariableIsSet("HC_INPUT_RST_BOOTSTRAP")){
            QVERIFY2(!qEnvironmentVariable("HC_RST_RUNTIME_DIR").isEmpty(),"RST runtime must be task-owned");
            hc::rst::PythonEnvManager Environment;
            Environment.setUvAcquire("auto");Environment.setInstallOptionalThemes(false);Environment.setInstallOptionalExtensions(false);
            Environment.ensureEnvironmentAsync();
            QTRY_VERIFY2_WITH_TIMEOUT(Environment.isReady() || Environment.state()==hc::rst::EnvState::Failed,qPrintable(Environment.lastError()),180000);
            QVERIFY2(Environment.isReady(),qPrintable(Environment.lastError()));
        }
        QTemporaryDir Temp;qApp->setProperty("documentViewsConfigDir",Temp.path());
        const auto Restore=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",config_.path());});
        QByteArray Text="# Keys\n\n";for(int N=0;N<120;++N)Text+="Paragraph "+QByteArray::number(N)+"\n\n";
        QFile File(Temp.filePath(Name));QVERIFY(File.open(QIODevice::WriteOnly));File.write(Text);File.close();
        DocumentWorkspaceWidget Window(Temp.filePath("recovery"),Hosted);Window.resize(1100,800);Window.show();
        // ViewerHostBridge "present": restore, raise and activate.
        ShowWindow(reinterpret_cast<HWND>(Window.winId()),SW_RESTORE);Window.raise();Window.activateWindow();
        QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Window.winId())));QVERIFY(QTest::qWaitForWindowActive(&Window));
        Window.Handle({{"action","open"},{"path",File.fileName()}});
        // The keyboard owner, for failure messages.
        const auto Owner=[]{
            const auto Focus=GetFocus();const auto* Widget=QWidget::find(reinterpret_cast<WId>(Focus));wchar_t Class[64]{};GetClassNameW(Focus,Class,64);
            DWORD Process=0;GetWindowThreadProcessId(Focus,&Process);
            const auto* Qt=QApplication::focusWidget();const auto* Active=QApplication::activeWindow();const auto* FocusWindow=QGuiApplication::focusWindow();
            return QString("active=%9 focusWindow=%10 native=%1 class=%2 pid=%3(self %4) widget=%5/%6 qtFocus=%7/%8").arg(quintptr(Focus),0,16).arg(QString::fromWCharArray(Class))
                .arg(Process).arg(GetCurrentProcessId()).arg(Widget?Widget->metaObject()->className():"-").arg(Widget?Widget->objectName():"-")
                .arg(Qt?Qt->metaObject()->className():"-").arg(Qt?Qt->objectName():"-")
                .arg(Active?Active->metaObject()->className():"-").arg(FocusWindow?FocusWindow->objectName():"-");
        };
        const auto Key=[](WORD Code,WORD Modifier=0){
            INPUT Events[4]{};int Count=0;
            const auto Add=[&](WORD Vk,bool Up){auto& E=Events[Count++];E.type=INPUT_KEYBOARD;E.ki.wVk=Vk;E.ki.dwFlags=(Up?KEYEVENTF_KEYUP:0)|(Vk==VK_DOWN?KEYEVENTF_EXTENDEDKEY:0);};
            if(Modifier)Add(Modifier,false);Add(Code,false);Add(Code,true);if(Modifier)Add(Modifier,true);
            return SendInput(Count,Events,sizeof(INPUT))==UINT(Count);
        };
        // HyperCommander repeats the focus request once the presented viewer is in front (qtViewerHost.cpp).
        const auto Present=[&]{if(Hosted)Window.Handle({{"action","focus"}});};
        // Down keys move the source caret.
        const auto Reaches=[&](QTextView* Source){
            auto* Backend=static_cast<ScintillaQtDirectBackend*>(Source->Backend());
            const auto Line=[Backend]{return Backend->Send(SCI_LINEFROMPOSITION,Backend->Send(SCI_GETCURRENTPOS));};
            if(!Hosted){
                const auto Length=Backend->Send(SCI_GETLENGTH);
                if(!Key('X') || !QTest::qWaitFor([&]{return Backend->Send(SCI_GETLENGTH)==Length+1;},2000))return false;
                if(!Key('Z',VK_CONTROL) || !QTest::qWaitFor([&]{return Backend->Send(SCI_GETLENGTH)==Length;},2000))return false;
            }
            const auto Before=Line();
            for(int N=0;N<5;++N){if(!Key(VK_DOWN))return false;QTest::qWait(40);}
            return QTest::qWaitFor([&]{return Line()>Before;},2000);
        };
        if(!Name.endsWith(".md") && !Name.endsWith(".rst")){
            QTextView* Source=nullptr;QTRY_VERIFY_WITH_TIMEOUT((Source=Window.findChild<QTextView*>()) && Source->isVisible(),30000);
            Present();
            QVERIFY2(Reaches(Source),qPrintable(Owner()));
            return;
        }
        const bool IsRst=Name.endsWith(".rst");
        MarkdownDocumentView* Md=nullptr;RstDocumentView* Rst=nullptr;MarkdownProcessView* Preview=nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((IsRst ? bool(Rst=Window.findChild<RstDocumentView*>()) : bool(Md=Window.findChild<MarkdownDocumentView*>()))
            && (Preview=Window.findChild<MarkdownProcessView*>()),30000);
        const auto SourceVisible=[&]{return Rst?Rst->SourceVisible():Md->SourceVisible();};
        const auto InputWidget=[&]{return Rst?Rst->InputWidget():Md->InputWidget();};
        auto* Document=Rst?static_cast<QWidget*>(Rst):static_cast<QWidget*>(Md);
        // The viewer opens in the preview, the editor in its last mode: start from the preview.
        if(SourceVisible()){QTRY_VERIFY_WITH_TIMEOUT(InputWidget()->hasFocus(),30000);QVERIFY(Key('O',VK_MENU));QTRY_VERIFY_WITH_TIMEOUT(!SourceVisible(),5000);}
        QTRY_VERIFY2_WITH_TIMEOUT(Preview->HasFocus(),qPrintable(Owner()),30000);
        Present();QTest::qWait(300);
        QVERIFY2(Preview->HasFocus(),qPrintable(Owner()));
        if(Switch=="reactivate"){
            // Another window in front, then the viewer again: the activation restores the preview's keyboard.
            QWidget Other;Other.resize(300,200);Other.show();
            QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Other.winId())));QTRY_VERIFY(!Preview->HasFocus());
            QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Window.winId())));
            QTRY_VERIFY2_WITH_TIMEOUT(Preview->HasFocus(),qPrintable(Owner()),5000);
        }
        if(Switch=="toolbar"){
            QToolButton* Button=nullptr;
            for(auto* Each:Window.findChildren<QToolButton*>())if(Each->isVisible() && Each->defaultAction() && Each->defaultAction()->objectName()==(IsRst?"rst.source":"markdown.source")){Button=Each;break;}
            QVERIFY(Button);
            const auto* Top=Button->window();const auto At=Button->mapTo(Top,Button->rect().center());const auto Scale=Top->devicePixelRatioF();
            POINT Position{qRound(At.x()*Scale),qRound(At.y()*Scale)};QVERIFY(ClientToScreen(reinterpret_cast<HWND>(Top->winId()),&Position));
            QVERIFY(SetCursorPos(Position.x,Position.y));QTest::qWait(100);
            sendMouse(MOUSEEVENTF_LEFTDOWN);QTest::qWait(30);sendMouse(MOUSEEVENTF_LEFTUP);
        } else QVERIFY(Key('O',VK_MENU));
        QTRY_VERIFY_WITH_TIMEOUT(SourceVisible(),5000);
        auto* Source=Document->findChild<QTextView*>();QVERIFY(Source);
        QVERIFY2(Reaches(Source),qPrintable("after switching to the source: "+Owner()));
        if(Switch!="shortcut")return;
        // Round trip: Alt+O in the source shows the preview with the keyboard, Alt+O there returns to the source.
        for(int Round=0;Round<3;++Round){
        QVERIFY(Key('O',VK_MENU));QTRY_VERIFY2_WITH_TIMEOUT(!SourceVisible() && Preview->HasFocus(),qPrintable(Owner()),5000);
        QVERIFY(Key('O',VK_MENU));QTRY_VERIFY_WITH_TIMEOUT(SourceVisible(),5000);
        QVERIFY2(Reaches(Source),qPrintable("after the round trip: "+Owner()));
        }
    }
    void settings()
    {
        AppSettings Stored;
        const auto Path = Stored.fileName();
        {
            DocumentSettingsDialog Dialog(Path, {});
            Dialog.resize(1100, 950);
            Dialog.show();
            auto *List = Dialog.findChild<QListWidget *>();
            QVERIFY(List);
            List->setCurrentRow(4);
            auto *Enabled = Dialog.findChild<QCheckBox *>("documentViews/markdown/previewFonts/enabled");
            auto *Mode = Dialog.findChild<QComboBox *>("documentViews/markdown/previewFonts/mode");
            auto *Font = Dialog.findChild<QFontComboBox *>("documentViews/markdown/previewFonts/bodyFamily");
            auto *Position = Dialog.findChild<QCheckBox *>("documentViews/markdown/positionSync");
            auto *Scroll = Dialog.findChild<QCheckBox *>("documentViews/markdown/scrollSync");
            QVERIFY(Enabled && Mode && Font && !Position && Scroll);
            QTest::qWait(50);
            QVERIFY(!Enabled->isChecked());
            QVERIFY(!Mode->isEnabled());
            QVERIFY(!Font->isEnabled());
            Enabled->setChecked(true);
            Mode->setCurrentIndex(Mode->findData("user"));
            QVERIFY(Font->isEnabled());
            Scroll->setChecked(true);
            QVERIFY(Scroll->isEnabled());
            QVERIFY(Scroll->isChecked());
            Dialog.grab().save(QDir::currentPath() + "/_build/markdown-implementation/settings.png");
            QVERIFY(Dialog.Apply());
        }
        AppSettings Reloaded;
        QVERIFY(Reloaded.value("markdown/previewFonts/enabled").toBool());
        QCOMPARE(Reloaded.value("markdown/previewFonts/mode").toString(), QString("user"));

        QVERIFY(Reloaded.value("markdown/scrollSync").toBool());
        {
            DocumentSettingsDialog Cancel(Path, {});
            Cancel.findChild<QCheckBox *>("documentViews/markdown/previewFonts/enabled")->setChecked(false);
            Cancel.reject();
        }
        AppSettings AfterCancel;
        QVERIFY(AfterCancel.value("markdown/previewFonts/enabled").toBool());
    }
};
int main(int Argc,char** Argv) {
    QApplication App(Argc,Argv);
    if(App.arguments().contains("--probe-dpr")){std::cout<<App.primaryScreen()->devicePixelRatio()<<std::endl;return 0;}
    MarkdownTests Tests;return QTest::qExec(&Tests,Argc,Argv);
}
#include "tstMarkdown.moc"
