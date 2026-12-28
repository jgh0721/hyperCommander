#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <QtTest>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialogButtonBox>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QLockFile>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QProcess>
#include "commonLibs/document/documentHostProtocol.hpp"
#include <QScopeGuard>
#include <QStringEncoder>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QUuid>
#include <QtConcurrentRun>
#include <random>
#include <thread>
#include "text/QTextView.h"
#include "text/ScintillaQtDirectBackend.h"
#include "commonLibs/document/epub/epubArchive.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "UniqueLibs/document/archiveDraftDirectory.hpp"
#include "UniqueLibs/document/documentRecoveryMaintenance.hpp"
#include "UniqueLibs/document/documentRecoveryStore.hpp"
#include "UniqueLibs/document/documentSettingsDialog.hpp"
#include "UniqueLibs/document/documentStorageAdapter.hpp"
#include "UniqueLibs/document/documentTextCodec.hpp"
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "UniqueLibs/document/recoveryManagerDialog.hpp"
#include "UniqueLibs/document/recoveryPromptDialog.hpp"
#include "UniqueLibs/document/recoveryTextFiles.hpp"
#include "UniqueLibs/settings/unifiedConfig.hpp"
#include "UniqueLibs/temporaryCleanup.hpp"
#include "UniqueLibs/document/rst/sphinxPreviewController.hpp"
#include <QSignalSpy>
#include <Scintilla.h>
#include <Windows.h>
#include <objbase.h>
#include <Psapi.h>

using namespace hc::document;
namespace
{
    bool Put(const QString& Path, const QByteArray& Bytes)
    { QDir().mkpath(QFileInfo(Path).absolutePath()); QFile File(Path); return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size(); }
    QByteArray Bytes(const QString& Path) { QFile File(Path); return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray{}; }
    bool Age(const QString& Path, int Days)
    {
        QFile File(Path); if (!File.open(QIODevice::ReadWrite)) return false;
        return File.setFileTime(QDateTime::currentDateTime().addDays(-Days), QFileDevice::FileModificationTime);
    }
    QString Id() { return QUuid::createUuid().toString(QUuid::Id128); }
    QByteArray Sha(const QByteArray& Data) { return QCryptographicHash::hash(Data, QCryptographicHash::Sha256).toHex(); }
    RecoverySnapshot Snapshot(const QString& Document, const std::string& Bytes, const QString& Owner = {}, const QString& Source = {}, bool Untitled = false)
    {
        RecoverySnapshot Record; Record.document_.id_ = Document.toStdString(); Record.document_.revision_ = 1; Record.bytes_ = Bytes;
        Record.document_.source_.localPath_ = Source.toStdString();
        TextRecoveryState Text; Text.untitled_ = Untitled; Text.untitledNumber_ = Untitled ? 3 : 0; Record.text_ = Text;
        Record.ownerWindow_ = Owner.toStdString(); return Record;
    }
    QJsonObject Item(const RecoverySnapshot& Stored, const QString& Path)
    {
        return {{"documentId", QString::fromStdString(Stored.document_.id_)}, {"path", Path},
            {"snapshot", QFileInfo(QString::fromStdString(Stored.snapshotPath_)).fileName()}, {"sha256", QString::fromStdString(Stored.checksum_)},
            {"generation", QString::number(Stored.document_.generation_)}, {"revision", QString::number(Stored.document_.revision_)}};
    }
    QStringList Ids(DocumentRecoveryStore& Store)
    {
        QStringList Result; auto Listed = Store.List();
        if (Listed.HasValue()) for (const auto& Record : Listed.Value()) Result.append(QString::fromStdString(Record.document_.id_));
        Result.sort(); return Result;
    }
    QByteArray Zip(const QList<QPair<QString, QByteArray>>& Entries)
    {
        epub::detail::StoredZipWriter Writer({});
        for (const auto& [Name, Data] : Entries) Writer.Add(Name, Data);
        return Writer.Finish();
    }
    // Texts above a few KiB take the form for large ones.
    struct SmallLimits
    {
        RecoveryTextLimits saved_ = RecoveryTextLimits::Current();
        explicit SmallLimits(qint64 Minimum = 4096) { RecoveryTextLimits::Current().minimum_ = Minimum; }
        ~SmallLimits() { RecoveryTextLimits::Current() = saved_; }
    };
    QByteArray Lines(qsizetype Bytes)
    {
        QByteArray Text; Text.reserve(Bytes + 128);
        for (int Line = 0; Text.size() < Bytes; ++Line) Text += "2026-12-23 12:00:00 [info] 요청 " + QByteArray::number(Line) + " {ok}\r\n";
        return Text;
    }
    TextInput ReadInput(const QString& Path, const QString& Encoding = {})
    {
        // The product reads on a worker thread.
        auto Result = QtConcurrent::run([=] { return ReadDocumentFile(Path, {}, true, {}, {}, {}, {}, false, Encoding); }).result();
        return Result.HasValue() ? Result.Value() : TextInput{};
    }
    // A document as an editor window keeps it.
    struct LargeDocument
    {
        QString id_ = Id(), path_;
        TextInput input_;
        std::optional<TextSnapshot> text_;
        std::shared_ptr<RecoveryTextState> state_ = std::make_shared<RecoveryTextState>();
        std::uint64_t revision_ = 0;
        LargeDocument() = default;
        LargeDocument(const QString& Path, const QByteArray& Content, const QString& Encoding = {}) : path_(Path)
        {
            if (Put(Path, Content)) input_ = ReadInput(Path, Encoding);
            text_ = input_.textSnapshot_;
        }
        // Like an editor, never cuts a character in two.
        void Edit(std::size_t Position, std::size_t Removed, const std::string& Added)
        {
            const auto Whole = [this](std::size_t At) {
                while (At && At < text_->Size() && (static_cast<unsigned char>(text_->PieceAt(At).bytes_[At - text_->PieceAt(At).start_]) & 0xc0) == 0x80) --At;
                return At;
            };
            const auto From = Whole(Position), To = Whole(Position + Removed);
            text_ = text_->Replace(From, To - From, Added);
        }
        RecoverySnapshot Record()
        {
            RecoverySnapshot Item; Item.document_.id_ = id_.toStdString(); Item.document_.revision_ = ++revision_;
            Item.document_.source_.localPath_ = path_.toStdString();
            TextRecoveryState State; State.encoding_ = input_.encoding_.toStdString(); State.bom_ = input_.bom_; State.lineEnding_ = "CRLF";
            Item.text_ = State; Item.native_ = text_; Item.textState_ = state_;
            Item.original_ = RecoveryOriginal{path_.toStdString(), input_.hash_.toHex().toStdString(), input_.encoding_.toStdString(), input_.bom_,
                input_.source_.size_, input_.source_.modifiedUtcMs_, *input_.textSnapshot_};
            return Item;
        }
    };
    bool PutLog(const QString& Path, qint64 Size)
    {
        QFile File(Path); if (!File.open(QIODevice::WriteOnly)) return false;
        for (quint32 Line = 0; File.size() < Size;) {
            QByteArray Block;
            while (Block.size() < 4 << 20) { ++Line; Block += "2026-12-23 12:00:00 [info] request " + QByteArray::number(Line * 2654435761u) + " done in " + QByteArray::number(Line % 977) + " ms\n"; }
            if (File.write(Block) != Block.size() || !File.flush()) return false;
        }
        return true;
    }
    QStringList Files(const QString& Root, const char* Pattern) { return QDir(Root).entryList({QString::fromLatin1(Pattern)}, QDir::Files, QDir::Name); }
    std::string Code(const hc::storage::Result<RecoverySnapshot>& Result) { return Result.HasValue() ? std::string("restored") : Result.Failure().code_; }
    // Changes one byte in the middle of the file and keeps its size and time.
    bool Damage(const QString& Path)
    {
        const QFileInfo Info(Path); const auto Time = Info.lastModified(); auto Data = Bytes(Path); if (Data.isEmpty()) return false;
        const auto At = Data.size() * 2 / 3; Data[At] = char(Data[At] ^ 0x55);
        if (!Put(Path, Data)) return false;
        QFile File(Path); return File.open(QIODevice::ReadWrite) && File.setFileTime(Time, QFileDevice::FileModificationTime);
    }
    QJsonObject Only(DocumentWorkspaceWidget& Widget) { return Widget.Snapshot()["documents"].toArray().first().toObject(); }
    bool Opened(DocumentWorkspaceWidget& Widget)
    {
        return Widget.IsIdle() && Widget.Snapshot()["documents"].toArray().size() == 1 && !Only(Widget)["loading"].toBool() && Only(Widget)["error"].toString().isEmpty();
    }
    ScintillaQtDirectBackend* Backend(DocumentWorkspaceWidget& Widget)
    {
        auto* View = Widget.findChild<QTextView*>(); return View ? static_cast<ScintillaQtDirectBackend*>(View->Backend()) : nullptr;
    }
    void Insert(DocumentWorkspaceWidget& Widget, qint64 Position, const QByteArray& Text)
    { Backend(Widget)->Send(SCI_INSERTTEXT, quintptr(Position), reinterpret_cast<qintptr>(Text.constData())); }
    class ViewerChannel
    {
    public:
        explicit ViewerChannel(DocumentWorkspaceWidget& Window) : window_(Window) {}
        bool Negotiate()
        {
            return send("Hello", {{"capabilities", QJsonArray{"viewerSessions"}}})["capabilities"].toArray().contains("viewerSessions");
        }
        QJsonObject Open(const QString& Path, const QString& Session = {}, bool Archive = false)
        {
            QJsonObject Input{{"path", Path}, {"sourceToken", Id()}, {"broker", true},
                {"sessionId", Session}, {"localOriginal", !Archive}, {"archiveFolder", Archive}};
            if (workspace_.isEmpty()) { Input["action"] = "openHost"; return window_.Handle(Input); }
            const auto Documents = send("OpenDocuments", {{"documents", QJsonArray{Input}}})["documents"].toArray();
            return Documents.isEmpty() ? QJsonObject{} : Documents.first().toObject();
        }
        QJsonObject Result() { return window_.Handle({{"action", "sessionResult"}}); }
    private:
        QJsonObject send(const QString& Type, const QJsonObject& Payload)
        {
            auto Reply = window_.HandleMessage({{"protocolVersion", int(HostVersion)}, {"requestId", QString::number(++sequence_)},
                {"workspaceId", workspace_}, {"messageType", Type}, {"payloadLength", QJsonDocument(Payload).toJson(QJsonDocument::Compact).size()}, {"payload", Payload}});
            workspace_ = Reply["workspaceId"].toString();
            return Reply["payload"].toObject();
        }
        DocumentWorkspaceWidget& window_;
        QString workspace_;
        quint64 sequence_ = 0;
    };
    QByteArray ViewSettings(bool HotExit, bool Periodic)
    {
        return QByteArray(R"({"schemaVersion":2,"documentViews":{"textView":{"hotExitPolicyVersion":1,"hotExitEnabled":)") + (HotExit ? "true" : "false")
            + R"(,"recoveryEnabled":)" + (Periodic ? "true" : "false") + "}}}";
    }
}

class DocumentRecoveryTests final : public QObject
{
    Q_OBJECT
private slots:
    void viewerSessions_data()
    {
        QTest::addColumn<QString>("Mode");
        for (const auto* Mode : {"park", "crash", "changed", "markdown", "rst"}) QTest::newRow(Mode) << QString::fromLatin1(Mode);
    }
    void viewerSessions()
    {
        QFETCH(QString, Mode);
        QTemporaryDir Folder;
        const auto ChildRoot = qEnvironmentVariable("HC_TEST_VIEWER_SESSION_DIR");
        const auto Root = ChildRoot.isEmpty() ? Folder.path() : ChildRoot;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Root);
        const auto Reset = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Path = Root + (Mode == "markdown" ? "/session.md" : Mode == "rst" ? "/session.rst" : "/session.txt");
        const auto Recovery = Root + "/recovery";
        const auto Original = QByteArray::fromHex("efbbbf") + "original\r\n";
        const auto Draft = QStringLiteral("편집 중 1234567890\r\n").repeated(240);
        DocumentRecoveryStore Store(Recovery);
        if (!ChildRoot.isEmpty()) {
            DocumentWorkspaceWidget Window(Recovery, true);
            Window.resize(850, 600); Window.show();
            ViewerChannel Channel(Window);
            QVERIFY(Channel.Negotiate());
            const auto Reply = Channel.Open(Path);
            const auto Session = Reply["sessionId"].toString();
            QCOMPARE(Session.size(), 32);
            // offscreen에서는 Markdown 렌더러의 재시도가 끝나야 원문 화면이 준비된다.
            QTRY_VERIFY_WITH_TIMEOUT(Opened(Window), 45000);
            QVERIFY(Only(Window)["parkable"].toBool());
            const auto Document = Reply["documentId"].toString();
            QVERIFY(Window.Handle({{"action", "replaceText"}, {"documentId", Document}, {"text", Draft}})["accepted"].toBool());
            QTRY_VERIFY(Only(Window)["dirty"].toBool());
            auto* Editor = Backend(Window); QVERIFY(Editor);
            Editor->Send(SCI_SETSEL, 2500, 2510);
            Editor->Send(SCI_SETFIRSTVISIBLELINE, 90);
            if (Mode == "crash") {
                Window.Checkpoint();
                QTRY_VERIFY_WITH_TIMEOUT(Store.ReadSession(Session).HasValue()
                    && !Store.ReadSession(Session).Value()["documents"].toArray().first().toObject()["snapshot"].toString().isEmpty()
                    && Window.IsIdle(), 15000);
            } else {
                QTRY_VERIFY(Window.IsIdle());
                const auto Park = Window.Handle({{"action", "park"}, {"sessionId", Session}});
                QVERIFY2(Park["pending"].toBool(), QJsonDocument(Park).toJson().constData());
                QTRY_VERIFY_WITH_TIMEOUT(!Channel.Result()["pending"].toBool(), 15000);
                QVERIFY2(Channel.Result()["parked"].toBool(), QJsonDocument(Channel.Result()).toJson().constData());
                QVERIFY(Window.Snapshot()["documents"].toArray().isEmpty());
                Window.Checkpoint(); QTRY_VERIFY(Window.IsIdle());
            }
            QCOMPARE(Sha(Bytes(Path)), Sha(Original));
            QVERIFY(Put(Root + "/ready", Session.toUtf8()));
            if (Mode == "crash") QTest::qWait(30000);
            return;
        }

        QVERIFY(Folder.isValid());
        QVERIFY(Put(hc::settings::UnifiedConfig::FileName(Root), ViewSettings(true, true)));
        QVERIFY(Put(Path, Original));
        QProcess Child;
        auto Environment = QProcessEnvironment::systemEnvironment();
        Environment.insert("HC_TEST_VIEWER_SESSION_DIR", Root);
        Environment.insert("HC_DOCUMENT_CONFIG_DIR", Root);
        Child.setProcessEnvironment(Environment);
        Child.setProcessChannelMode(QProcess::MergedChannels);
        const auto Log = Root + "/child.txt";
        Child.start(QCoreApplication::applicationFilePath(), {"viewerSessions:" + Mode, "-o", Log + ",txt"});
        QTRY_VERIFY_WITH_TIMEOUT(Child.state() == QProcess::NotRunning || Bytes(Root + "/ready").size() == 32, 75000);
        if (Mode == "crash" && Child.state() == QProcess::Running) Child.kill();
        QTRY_COMPARE_WITH_TIMEOUT(Child.state(), QProcess::NotRunning, 10000);
        const auto Output = Child.readAll() + Bytes(Log);
        if (Mode != "crash") QVERIFY2(Child.exitCode() == 0, Output.constData());
        else QCOMPARE(Child.exitStatus(), QProcess::CrashExit);
        const auto Session = QString::fromUtf8(Bytes(Root + "/ready"));
        QVERIFY2(Session.size() == 32, Output.constData());
        QCOMPARE(Sha(Bytes(Path)), Sha(Original));
        auto Saved = Store.ReadSession(Session);
        QVERIFY(Saved.HasValue());
        QCOMPARE(Saved.Value()["cleanShutdown"].toBool(), Mode != "crash");
        QVERIFY(recovery::CrashGroups(Recovery, "editor").empty());
        if (Mode == "changed") QVERIFY(Put(Path, "new original\r\n"));
        const auto Before = Sha(Bytes(Path));
        DocumentWorkspaceWidget Window(Recovery, true);
        Window.resize(850, 600); Window.show();
        ViewerChannel Channel(Window);
        QVERIFY(Channel.Negotiate());
        QCOMPARE(Channel.Open(Path, Session)["sessionId"].toString(), Session);
        QTRY_VERIFY_WITH_TIMEOUT(Opened(Window), 45000);
        QVERIFY(Only(Window)["dirty"].toBool());
        QCOMPARE(Window.findChild<QTextView*>()->Content(), Draft);
        QCOMPARE(Only(Window)["view"].toObject()["encoding"].toString(), QStringLiteral("UTF-8"));
        QVERIFY(Only(Window)["view"].toObject()["bom"].toBool());
        if (Mode != "markdown" && Mode != "rst") {
            QTRY_COMPARE(Backend(Window)->Send(SCI_GETCURRENTPOS), 2510);
            QTRY_COMPARE(Backend(Window)->Send(SCI_GETANCHOR), 2500);
            QTRY_COMPARE(Backend(Window)->Send(SCI_GETFIRSTVISIBLELINE), 90);
        }
        QCOMPARE(Only(Window)["parkable"].toBool(), Mode != "changed");
        QCOMPARE(Only(Window)["canSave"].toBool(), Mode != "changed");
        QVERIFY(!Only(Window)["recoveryNotice"].toString().isEmpty());
        QCOMPARE(Sha(Bytes(Path)), Before);
    }

    void viewerSessionOwnership()
    {
        QTemporaryDir Root;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Root.path());
        const auto Reset = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        QVERIFY(Put(hc::settings::UnifiedConfig::FileName(Root.path()), ViewSettings(true, false)));
        const auto A = Root.filePath("a.txt"), B = Root.filePath("b.txt"), Recovery = Root.filePath("recovery");
        QVERIFY(Put(A, "a")); QVERIFY(Put(B, "b"));
        DocumentRecoveryStore Store(Recovery);
        DocumentWorkspaceWidget Window(Recovery, true);
        ViewerChannel Channel(Window);
        QVERIFY(Channel.Negotiate());
        const auto First = Channel.Open(A), Second = Channel.Open(B);
        const auto IdA = First["sessionId"].toString(), IdB = Second["sessionId"].toString();
        QVERIFY(!IdA.isEmpty() && !IdB.isEmpty() && IdA != IdB);
        QTRY_VERIFY(Window.IsIdle());
        for (const auto& Reply : {First, Second})
            QVERIFY(Window.Handle({{"action", "replaceText"}, {"documentId", Reply["documentId"]}, {"text", "edited"}})["accepted"].toBool());
        QTRY_VERIFY(Window.IsIdle());
        // 목록 쓰기가 막혀도 두 탭은 편집 상태를 유지한다.
        QLockFile Block(Recovery + "/index.lock"); QVERIFY(Block.tryLock());
        QVERIFY(Window.Handle({{"action", "park"}, {"sessionId", IdA}})["pending"].toBool());
        QTRY_VERIFY_WITH_TIMEOUT(Channel.Result().contains("error"), 8000);
        QCOMPARE(Window.Snapshot()["documents"].toArray().size(), 2);
        Block.unlock();
        for (const auto& Id : {IdA, IdB}) {
            QVERIFY(Window.Handle({{"action", "park"}, {"sessionId", Id}})["pending"].toBool());
            QTRY_VERIFY_WITH_TIMEOUT(Channel.Result()["parked"].toBool(), 10000);
            QVERIFY(Store.ReadSession(Id).HasValue());
        }
        QString EditorId;
        {
            DocumentWorkspaceWidget Editor(Recovery);
            QVERIFY(Editor.RestoreHotExit(IdB));
            QTRY_VERIFY(Editor.IsIdle());
            QVERIFY(Editor.Snapshot()["documents"].toArray().isEmpty());
            const auto Key = Editor.Handle({{"action", "open"}, {"path", A}})["documentId"].toString();
            QTRY_VERIFY(Opened(Editor));
            QVERIFY(Editor.Handle({{"action", "replaceText"}, {"documentId", Key}, {"text", "editor"}})["accepted"].toBool());
            EditorId = Editor.Snapshot()["workspaceId"].toString();
            QVERIFY(!Editor.RequestClose()); QTRY_VERIFY(Editor.RequestClose());
        }
        {
            DocumentWorkspaceWidget Other(Recovery, true);
            ViewerChannel SecondChannel(Other); QVERIFY(SecondChannel.Negotiate());
            QCOMPARE(SecondChannel.Open(A, EditorId)["sessionId"].toString(), EditorId);
            QTRY_COMPARE(Only(Other)["error"].toString(), QStringLiteral("document-session-owner"));
        }
        QVERIFY(Window.Handle({{"action", "discardSession"}, {"sessionId", EditorId}})["pending"].toBool());
        QTRY_COMPARE(Channel.Result()["error"].toString(), QStringLiteral("document-session-owner"));
        QVERIFY(Store.ReadSession(EditorId).HasValue());
        recovery::Purge(Recovery, {}, QDateTime::currentDateTime().addDays(90), recovery::PurgeScope::Startup);
        QCOMPARE(Ids(Store).size(), 3);
        QVERIFY(Window.Handle({{"action", "discardSession"}, {"sessionId", IdA}})["pending"].toBool());
        QTRY_VERIFY(Channel.Result()["discarded"].toBool());
        QVERIFY(!Store.ReadSession(IdA).HasValue());
        QCOMPARE(Ids(Store).size(), 2);
        QVERIFY(Store.ReadSession(IdB).HasValue()); QVERIFY(Store.ReadSession(EditorId).HasValue());
        QCOMPARE(Bytes(A), QByteArray("a")); QCOMPARE(Bytes(B), QByteArray("b"));
    }

    void viewerSessionFallback()
    {
        QTemporaryDir Root;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Root.path());
        const auto Reset = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Path = Root.filePath("copy.txt");
        QVERIFY(Put(Path, "copy"));
        for (int Mode = 0; Mode < 3; ++Mode) {
            QVERIFY(Put(hc::settings::UnifiedConfig::FileName(Root.path()), ViewSettings(Mode != 1, true)));
            DocumentWorkspaceWidget Window(Root.filePath("recovery"), true);
            ViewerChannel Channel(Window);
            if (Mode != 2) QVERIFY(Channel.Negotiate());
            const auto Reply = Channel.Open(Path, {}, Mode == 0);
            QVERIFY(Reply["sessionId"].toString().isEmpty());
            QTRY_VERIFY(Opened(Window));
            QVERIFY(!Only(Window)["parkable"].toBool());
            QVERIFY(Window.Handle({{"action", "park"}}).contains("error"));
        }
    }

    void viewerPdfSession()
    {
        QTemporaryDir Root;
        const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Root.path());
        const auto Reset = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        QVERIFY(Put(hc::settings::UnifiedConfig::FileName(Root.path()), ViewSettings(true, true)));
        const auto Recovery = Root.filePath("recovery"), Pdf = Root.filePath("notes.pdf");
        QVERIFY(QFile::copy(QFINDTESTDATA("fixtures/basic.pdf"), Pdf));
        const auto Before = Sha(Bytes(Pdf));
        QString Id;
        {
            DocumentWorkspaceWidget Window(Recovery, true);
            ViewerChannel Channel(Window); QVERIFY(Channel.Negotiate());
            const auto Reply = Channel.Open(Pdf);
            Id = Reply["sessionId"].toString();
            QTRY_VERIFY_WITH_TIMEOUT(Opened(Window), 15000);
            QVERIFY(Only(Window)["parkable"].toBool());
            auto Note = Window.Handle({{"action", "pdf.annotate"}, {"documentId", Reply["documentId"]},
                {"page", 0}, {"kind", "note"}, {"x", 35}, {"y", 80}, {"width", 80}, {"height", 35}, {"text", "보관한 주석"}});
            QVERIFY(!Note.contains("error"));
            QTRY_VERIFY(Only(Window)["dirty"].toBool() && Window.IsIdle());
            QVERIFY(Window.Handle({{"action", "park"}, {"sessionId", Id}})["pending"].toBool());
            QTRY_VERIFY_WITH_TIMEOUT(Channel.Result()["parked"].toBool(), 10000);
        }
        DocumentWorkspaceWidget Restored(Recovery, true);
        ViewerChannel Channel(Restored); QVERIFY(Channel.Negotiate());
        QCOMPARE(Channel.Open(Pdf, Id)["sessionId"].toString(), Id);
        QTRY_VERIFY_WITH_TIMEOUT(Opened(Restored), 15000);
        QVERIFY(Only(Restored)["dirty"].toBool());
        QVERIFY(Only(Restored)["canSave"].toBool());
        QCOMPARE(Only(Restored)["view"].toObject()["viewId"].toString(), QStringLiteral("pdf"));
        QCOMPARE(Sha(Bytes(Pdf)), Before);
    }
    void zipWriteBack()
    {
        QTemporaryDir Temp; const auto Archive = Temp.filePath(QString::fromUtf8("자료.zip"));
        QVERIFY(Put(Archive, Zip({{QString::fromUtf8("docs/보고서.md"), "base"}, {"other.txt", "keep"}})));
        const auto Root = Temp.filePath("recovery/archive-drafts");
        const auto Draft = [&](const QByteArray& Baseline, int Nesting = 1, const QString& Path = {}) {
            ArchiveDraftDirectory Directory(Root); Directory.setAutoRemove(false);
            Put(Directory.filePath(QString::fromUtf8("content/보고서.md")), "edited");
            WriteArchiveDraftManifest(Directory.path(), {{"schemaVersion", 2}, {"purpose", "archive-preview-edit"}, {"name", QString::fromUtf8("보고서.md")},
                {"archivePath", Path.isEmpty() ? Archive : Path}, {"entryPath", QString::fromUtf8("/docs/보고서.md")}, {"nesting", Nesting},
                {"baselineSha256", QString::fromLatin1(Baseline)}, {"pending", true}});
            return Directory.path();
        };
        // The archive changed since the edit began: nothing is written.
        const auto Stale = Draft(Sha("other"));
        QCOMPARE(recovery::ApplyArchiveDraft(Stale), QString("archive-entry-changed")); QVERIFY(QFileInfo::exists(Stale));
        QVERIFY(recovery::RemoveArchiveDraft(Stale));
        // A nested or non-ZIP source is left to HyperCommander.
        QCOMPARE(recovery::ArchiveApplyBlocker(recovery::ReadArchiveManifest(Draft(Sha("base"), 2))), QString("archive-nested"));
        QVERIFY(Put(Temp.filePath("plain.7z"), "7z\xBC\xAF\x27\x1C"));
        QCOMPARE(recovery::ArchiveApplyBlocker(recovery::ReadArchiveManifest(Draft(Sha("base"), 1, Temp.filePath("plain.7z")))), QString("archive-format"));
        for (const auto& Folder : QDir(Root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) QDir(Folder.absoluteFilePath()).removeRecursively();
        // The recovery list shows a live copy as in use and an ended one as pending, writable.
        {
            ArchiveDraftDirectory Live(Root); Put(Live.filePath("content/a.txt"), "live");
            WriteArchiveDraftManifest(Live.path(), {{"name", "a.txt"}, {"archivePath", Archive}, {"entryPath", "/a.txt"}, {"nesting", 1}, {"pending", true}});
            const auto Items = recovery::ListItems(Temp.filePath("recovery"), {}, QDateTime::currentDateTime());
            QCOMPARE(Items.size(), std::size_t(1)); QCOMPARE(Items.front().state_, recovery::State::InUse);
        }
        const auto Ready = Draft(Sha("base"));
        const auto Items = recovery::ListItems(Temp.filePath("recovery"), {}, QDateTime::currentDateTime());
        QCOMPARE(Items.size(), std::size_t(1)); QCOMPARE(Items.front().state_, recovery::State::Pending);
        QVERIFY(Items.front().applyBlocker_.isEmpty()); QVERIFY(Items.front().location_.contains(QString::fromUtf8("자료.zip")));
        QCOMPARE(recovery::ApplyArchiveDraft(Ready), QString{}); QVERIFY(!QFileInfo::exists(Ready));
        const epub::detail::Archive Updated(Bytes(Archive), {}, epub::InputLimit, epub::detail::ZipMode::General);
        QCOMPARE(Updated.Read(QString::fromUtf8("docs/보고서.md")), QByteArray("edited"));
        QCOMPARE(Updated.Read("other.txt"), QByteArray("keep"));
    }
    void retentionAndCapacity()
    {
        QTemporaryDir Temp; const auto Root = Temp.filePath("recovery"); DocumentRecoveryStore Store(Root);
        const auto Old = Store.Store(Snapshot(Id(), "old")).Value(), Recent = Store.Store(Snapshot(Id(), "recent")).Value();
        const auto Pinned = Store.Store(Snapshot(Id(), "pinned")).Value();
        QVERIFY(Age(QString::fromStdString(Old.snapshotPath_), 40)); QVERIFY(Age(QString::fromStdString(Pinned.snapshotPath_), 40));
        // A HotExit session waits for the next start however old it is.
        const auto Window = Id();
        QVERIFY(Store.StoreSession(Window, {{"profileId", "p"}, {"cleanShutdown", true}, {"documents", QJsonArray{Item(Pinned, "C:/a.txt")}}}).HasValue());
        recovery::Policy Settings; Settings.retentionDays_ = 30;
        auto Report = recovery::Purge(Root, Settings, QDateTime::currentDateTime(), recovery::PurgeScope::Expired);
        QCOMPARE(Report.removed_, 1);
        QStringList Expected{QString::fromStdString(Recent.document_.id_), QString::fromStdString(Pinned.document_.id_)}; Expected.sort();
        QCOMPARE(Ids(Store), Expected);
        // Over the size cap the oldest unpinned copy goes, but never one written in the last day.
        Settings.maxBytes_ = 1;
        recovery::Purge(Root, Settings, QDateTime::currentDateTime(), recovery::PurgeScope::Startup);
        QCOMPARE(Ids(Store), Expected);
        QVERIFY(Age(QString::fromStdString(Recent.snapshotPath_), 2));
        recovery::Purge(Root, Settings, QDateTime::currentDateTime(), recovery::PurgeScope::Startup);
        QCOMPARE(Ids(Store), QStringList{QString::fromStdString(Pinned.document_.id_)});
        // Unlimited keeps everything.
        Settings.retentionDays_ = 0; Settings.maxBytes_ = 0; QVERIFY(Age(QString::fromStdString(Pinned.snapshotPath_), 4000));
        QVERIFY(Store.RemoveSession(Window));
        QCOMPARE(recovery::Purge(Root, Settings, QDateTime::currentDateTime(), recovery::PurgeScope::Startup).removed_, 0);
    }
    void leftoversAndFences()
    {
        QTemporaryDir Temp; const auto Root = Temp.filePath("recovery"); DocumentRecoveryStore Store(Root);
        const auto Kept = Store.Store(Snapshot(Id(), "kept")).Value();
        const auto Gone = Store.Store(Snapshot(Id(), "gone")).Value();
        QVERIFY(Store.RemoveThrough(Gone.document_.id_, 1, 1).HasValue());
        const auto Fence = Root + "/" + QString::fromStdString(Gone.document_.id_) + ".retired"; QVERIFY(QFileInfo::exists(Fence));
        const auto Interrupted = Root + "/index.json.AbCdEf", OldOriginal = Root + "/untitled-" + Id() + ".txt", NewOriginal = Root + "/capture-" + Id() + ".png";
        QVERIFY(Put(Interrupted, "x")); QVERIFY(Put(OldOriginal, "")); QVERIFY(Put(NewOriginal, ""));
        QVERIFY(Age(Fence, 1)); QVERIFY(Age(Interrupted, 1)); QVERIFY(Age(OldOriginal, 40));
        // An abandoned window session without documents and a lock of an ended window go too.
        const auto Empty = Id(); QVERIFY(Store.StoreSession(Empty, {{"profileId", "p"}, {"documents", QJsonArray{}}}).HasValue());
        recovery::Purge(Root, {}, QDateTime::currentDateTime(), recovery::PurgeScope::Startup);
        QVERIFY(!QFileInfo::exists(Fence)); QVERIFY(!QFileInfo::exists(Interrupted)); QVERIFY(!QFileInfo::exists(OldOriginal));
        QVERIFY(QFileInfo::exists(NewOriginal)); QVERIFY(!Store.Sessions().contains(Empty));
        QCOMPARE(Ids(Store), QStringList{QString::fromStdString(Kept.document_.id_)});
    }
    void abnormalExitSessions()
    {
        QTemporaryDir Temp; const auto Root = Temp.filePath("recovery"); DocumentRecoveryStore Store(Root);
        const auto Window = Id(), Other = Id(), Live = Id();
        const auto Edited = Store.Store(Snapshot(Id(), "edit", Window, "C:/docs/a.txt")).Value();
        const auto Untitled = Store.Store(Snapshot(Id(), "new", Window, {}, true)).Value();
        QVERIFY(Store.StoreSession(Window, {{"profileId", "p"}, {"cleanShutdown", false}, {"documents", QJsonArray{
            Item(Edited, "C:/docs/a.txt"), Item(Untitled, {}), QJsonObject{{"documentId", Id()}, {"path", "C:/docs/clean.txt"}}}}}).HasValue());
        QVERIFY(Store.StoreSession(Other, {{"profileId", "q"}, {"cleanShutdown", false}, {"documents", QJsonArray{Item(Edited, "C:/docs/a.txt")}}}).HasValue());
        QVERIFY(Store.StoreSession(Live, {{"profileId", "p"}, {"cleanShutdown", false}, {"documents", QJsonArray{Item(Edited, "C:/docs/a.txt")}}}).HasValue());
        QLockFile Running(Store.SessionLockPath(Live)); QVERIFY(Running.tryLock());
        const auto Groups = recovery::CrashGroups(Root, "p");
        QCOMPARE(Groups.size(), std::size_t(1)); QCOMPARE(Groups.front().sessionId_, Window); QCOMPARE(Groups.front().clean_, 1);
        QCOMPARE(Groups.front().entries_.size(), std::size_t(2));
        QCOMPARE(Groups.front().entries_[0].name_, QString("a.txt")); QCOMPARE(Groups.front().entries_[1].type_, recovery::PromptEntry::Untitled);
        QCOMPARE(Groups.front().entries_[1].name_, QString::fromUtf8("새 문서 3"));
        // 삭제 removes the checked copy; the other stays in the list and the session ends.
        QVERIFY(recovery::ReleaseSession(Root, Window, {QString::fromStdString(Edited.document_.id_)}));
        QVERIFY(!Store.Sessions().contains(Window)); QCOMPARE(Ids(Store), QStringList{QString::fromStdString(Untitled.document_.id_)});
        QVERIFY(!recovery::ReleaseSession(Root, Live));
        // Removing a copy from the list also drops it from a session that would reopen it.
        const auto HotExit = Id(); QVERIFY(Store.StoreSession(HotExit, {{"profileId", "p"}, {"cleanShutdown", true}, {"documents", QJsonArray{Item(Untitled, {})}}}).HasValue());
        auto Items = recovery::ListItems(Root, {}, QDateTime::currentDateTime());
        QCOMPARE(Items.size(), std::size_t(1)); QCOMPARE(Items.front().state_, recovery::State::HotExit);
        QCOMPARE(recovery::RemoveCopy(Root, Items.front()), QString{});
        QVERIFY(Ids(Store).isEmpty()); QVERIFY(Store.ReadSession(HotExit).Value()["documents"].toArray().isEmpty());
    }
    void migrationFromLegacyFolders()
    {
        QTemporaryDir Temp; const auto Config = Temp.filePath("config"), Legacy = Temp.filePath("local/HyperEditor/recovery/editor");
        DocumentRecoveryStore Old(Legacy);
        const auto Mine = Id(), Theirs = Id();
        const auto Owned = Old.Store(Snapshot(Id(), "mine", Mine)).Value(), Foreign = Old.Store(Snapshot(Id(), "theirs", Theirs)).Value();
        const auto Orphan = Old.Store(Snapshot(Id(), "orphan")).Value();
        QVERIFY(Old.StoreSession(Mine, {{"profileId", "p"}, {"cleanShutdown", true}, {"documents", QJsonArray{Item(Owned, "C:/a.txt")}}}).HasValue());
        QVERIFY(Old.StoreSession(Theirs, {{"profileId", "q"}, {"cleanShutdown", true}, {"documents", QJsonArray{Item(Foreign, "C:/b.txt")}}}).HasValue());
        QVERIFY(Put(Config + "/epub-drafts/" + Id() + ".hcedraft", "draft"));
        QVERIFY(Put(Temp.filePath("tmp/hc-preview-edit-AbCdEf/content/r.md"), "edited"));
        QVERIFY(WriteArchiveDraftManifest(Temp.filePath("tmp/hc-preview-edit-AbCdEf"), {{"name", "r.md"}, {"pending", true}}));
        QStringList All{QString::fromStdString(Owned.document_.id_), QString::fromStdString(Foreign.document_.id_), QString::fromStdString(Orphan.document_.id_)}; All.sort();
        // Into a folder that disappears afterwards: the shared folders still have everything.
        {
            QTemporaryDir Vanishing;
            QCOMPARE(recovery::MigrateLegacy(Vanishing.path(), "p", {Legacy}, Temp.filePath("tmp")).moved_, 3);   // no EPUB drafts there
        }
        QCOMPARE(Ids(Old), All); QCOMPARE(QDir(Legacy + "/sessions").entryList({"*.json"}).size(), 2);
        QVERIFY(QFileInfo::exists(Temp.filePath("tmp/hc-preview-edit-AbCdEf/content/r.md")));
        QFile::rename(Temp.filePath("tmp/hc-preview-edit-AbCdEf/recovery.migrated.json"), Temp.filePath("tmp/hc-preview-edit-AbCdEf/recovery.json"));
        const auto Report = recovery::MigrateLegacy(Config, "p", {Legacy}, Temp.filePath("tmp"));
        QCOMPARE(Report.moved_, 4);
        const auto Root = hc::defaults::edit::RecoveryDirectory(Config); DocumentRecoveryStore Moved(Root);
        QStringList Expected{QString::fromStdString(Owned.document_.id_), QString::fromStdString(Orphan.document_.id_)}; Expected.sort();
        QCOMPARE(Ids(Moved), Expected); QCOMPARE(Moved.Sessions(), QStringList{Mine});
        QCOMPARE(Ids(Old), All); QVERIFY(QFileInfo::exists(Legacy + "/migrated.json"));
        QCOMPARE(QDir(Root + "/epub-drafts").entryList({"*.hcedraft"}).size(), 1); QVERIFY(!QFileInfo::exists(Config + "/epub-drafts"));
        QCOMPARE(QDir(Root + "/archive-drafts").entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 1);
        QVERIFY(!recovery::MigrationNotice(Root).isEmpty()); QCOMPARE(recovery::MigrationNotice(Root)["count"].toInt(), 4);
        QVERIFY(recovery::DismissMigrationNotice(Root)); QVERIFY(recovery::MigrationNotice(Root).isEmpty());
        // A second run copies nothing again.
        QCOMPARE(recovery::MigrateLegacy(Config, "p", {Legacy}, Temp.filePath("tmp")).moved_, 0);
        // After the grace period the old folder gives up only what was copied; another installation's copies stay.
        QVERIFY(Old.RetireImported(QDateTime::currentDateTimeUtc().addDays(1)).HasValue());
        QCOMPARE(Ids(Old), QStringList{QString::fromStdString(Foreign.document_.id_)}); QCOMPARE(Old.Sessions(), QStringList{Theirs});
        QCOMPARE(Ids(Moved), Expected);
    }
    void restartPromptChoices()
    {
        recovery::PromptGroup Group; Group.sessionId_ = Id(); Group.saved_ = QDateTime::currentDateTime(); Group.clean_ = 2;
        Group.entries_ = {{recovery::PromptEntry::Edit, "a", "a.txt", "C:\\docs"}, {recovery::PromptEntry::Untitled, "b", QString::fromUtf8("새 문서 1"), {}}};
        RecoveryPromptDialog Dialog({Group}, 30);
        auto* Restore = Dialog.findChild<QPushButton*>("recoveryPrompt.restore"); QVERIFY(Restore);
        QCOMPARE(Dialog.Selected(), (QStringList{"a", "b"})); QCOMPARE(Restore->text(), QString::fromUtf8("복구"));
        Dialog.findChild<QCheckBox*>("recoveryPrompt.check/b")->setChecked(false);
        QCOMPARE(Dialog.Selected(), QStringList{"a"}); QCOMPARE(Restore->text(), QString::fromUtf8("선택한 1개 복구"));
        QVERIFY(Dialog.findChild<QLabel*>("recoveryPrompt.hint")->text().contains(QString::fromUtf8("2개")));
        Dialog.findChild<QPushButton*>("recoveryPrompt.delete")->click();
        auto* Confirm = Dialog.findChild<QPushButton*>("recoveryPrompt.confirmDelete"); QVERIFY(Confirm && Confirm->isVisibleTo(&Dialog));
        QVERIFY(!Restore->isVisibleTo(&Dialog));
        Dialog.findChild<QPushButton*>("recoveryPrompt.back")->click(); QVERIFY(Restore->isVisibleTo(&Dialog));
        Dialog.findChild<QPushButton*>("recoveryPrompt.delete")->click(); Confirm->click();
        QCOMPARE(Dialog.Chosen(), RecoveryPromptDialog::Delete);
        RecoveryPromptDialog Closed({Group}, 0); Closed.reject(); QCOMPARE(Closed.Chosen(), RecoveryPromptDialog::Keep);
    }
    void partialRestoreKeepsTheRest()
    {
        QTemporaryDir Root; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Root.path());
        const auto Reset = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        // HotExit off: the session is published for periodic recovery and still offered after an abnormal exit.
        QVERIFY(Put(hc::settings::UnifiedConfig::FileName(Root.path()), R"({"schemaVersion":2,"documentViews":{"textView":{"hotExitPolicyVersion":1,"hotExitEnabled":false,"recoveryEnabled":true}}})"));
        const auto RecoveryRoot = Root.filePath("recovery"); QString WindowId, First, Second;
        {
            auto Widget = std::make_unique<DocumentWorkspaceWidget>(RecoveryRoot);
            First = Widget->Handle({{"action", "new"}})["documentId"].toString(); Second = Widget->Handle({{"action", "new"}})["documentId"].toString();
            QTRY_VERIFY(Widget->IsIdle());
            QVERIFY(!Widget->Handle({{"action", "replaceText"}, {"documentId", First}, {"text", "first"}}).contains("error"));
            QVERIFY(!Widget->Handle({{"action", "replaceText"}, {"documentId", Second}, {"text", "second"}}).contains("error"));
            WindowId = Widget->Snapshot()["workspaceId"].toString();
            DocumentRecoveryStore Store(RecoveryRoot);
            const auto BothPreserved = [&] {
                const auto Session = Store.ReadSession(WindowId); if (!Session.HasValue()) return false;
                int Preserved = 0; for (const auto& Value : Session.Value()["documents"].toArray()) Preserved += !Value.toObject()["snapshot"].toString().isEmpty();
                return Preserved == 2;
            };
            QTRY_VERIFY_WITH_TIMEOUT(BothPreserved(), 10000);
            QVERIFY(!Store.ReadSession(WindowId).Value()["cleanShutdown"].toBool());
            // The window ends without closing: the session stays as an abnormal exit.
        }
        DocumentRecoveryStore Store(RecoveryRoot);
        QVERIFY(Store.ReadSession(WindowId).HasValue());
        DocumentWorkspaceWidget Restored(RecoveryRoot); QVERIFY(Restored.RestoreHotExit(WindowId, QStringList{First}));
        QTRY_COMPARE(Restored.Snapshot()["documents"].toArray().size(), 1);
        QTRY_VERIFY(Restored.IsIdle()); QCOMPARE(Restored.findChild<QTextView*>()->Content(), QString("first"));
        // Once the new window's session is durable the old one ends; the unchosen copy waits in the list.
        QTRY_VERIFY_WITH_TIMEOUT(!Store.ReadSession(WindowId).HasValue(), 10000);
        const auto SecondKept = [&] {
            for (const auto& Entry : recovery::ListItems(RecoveryRoot, {}, QDateTime::currentDateTime()))
                if (Entry.key_ == Second) return Entry.state_ == recovery::State::Kept;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(SecondKept(), 10000);
    }
    void recoveryCellFocus()
    {
        QTemporaryDir Root;
        QVERIFY(Root.isValid());
        RecoveryManagerDialog Dialog(Root.path(), {}, {});
        auto* Table = Dialog.findChild<QTableWidget*>("recoveryCopies");
        QVERIFY(Table);
        QVERIFY(Table->focusPolicy() != Qt::NoFocus);
        QCOMPARE(Table->selectionBehavior(), QAbstractItemView::SelectRows);
        Table->insertRow(0);
        Table->setItem(0, 1, new QTableWidgetItem("Document"));
        const auto Index = Table->model()->index(0, 1);
        auto Render = [&](QStyle::State State) {
            QImage Image(240, 44, QImage::Format_ARGB32_Premultiplied);
            Image.fill(Qt::transparent);
            QPainter Painter(&Image);
            QStyleOptionViewItem Option;
            Option.widget = Table;
            Option.rect = Image.rect();
            Option.state = QStyle::State_Enabled | QStyle::State_Active | State;
            Table->itemDelegateForIndex(Index)->paint(&Painter, Option, Index);
            Painter.end();
            return Image;
        };
        const auto Selected = Render(QStyle::State_Selected);
        QVERIFY(Selected != Render(QStyle::State_None));
        QCOMPARE(Render(QStyle::State_Selected | QStyle::State_HasFocus | QStyle::State_KeyboardFocusChange), Selected);
        QCOMPARE(Render(QStyle::State_MouseOver), Render(QStyle::State_None));
    }

    void recoveryRowSelection()
    {
        QTemporaryDir Root;
        DocumentRecoveryStore Store(Root.path());
        QVERIFY(Store.Store(Snapshot(Id(), "draft", {}, {}, true)).HasValue());
        RecoveryManagerDialog Dialog(Root.path(), {}, {});
        auto* Table = Dialog.findChild<QTableWidget*>("recoveryCopies");
        QVERIFY(Table);
        Dialog.show();
        Dialog.activateWindow();
        QTRY_COMPARE(Table->rowCount(), 1);
        QVERIFY(Table->isEnabled());
        QApplication::setActiveWindow(&Dialog);
        Table->setFocus();
        QTRY_VERIFY(Table->hasFocus());
        auto* Check = Table->item(0, 0);
        Table->setCurrentCell(0, 5);
        QTest::keyClick(Table, Qt::Key_Space);
        QCOMPARE(Check->checkState(), Qt::Checked);
        QTest::mouseClick(Table->viewport(), Qt::LeftButton, {}, Table->visualItemRect(Check).center());
        QCOMPARE(Check->checkState(), Qt::Unchecked);
        QTest::keyClick(Table, Qt::Key_Space);
        QCOMPARE(Check->checkState(), Qt::Checked);
        Check->setCheckState(Qt::Unchecked);
        Check->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        QTest::keyClick(Table, Qt::Key_Space);
        QCOMPARE(Check->checkState(), Qt::Unchecked);
    }

    void recoveryPreview()
    {
        QTemporaryDir Root;
        DocumentRecoveryStore Store(Root.path());
        QVERIFY(Store.Store(Snapshot(Id(), "<b>first</b>", {}, {}, true)).HasValue());
        QVERIFY(Store.Store(Snapshot(Id(), "second", {}, {}, true)).HasValue());
        RecoveryManagerDialog Dialog(Root.path(), {}, {});
        auto* Table = Dialog.findChild<QTableWidget*>("recoveryCopies");
        auto* Preview = Dialog.findChild<QPlainTextEdit*>("recoveryManager.preview");
        QVERIFY(Table && Preview && Preview->isReadOnly());
        Dialog.show();
        QTRY_COMPARE(Table->rowCount(), 2);
        Table->setCurrentCell(0, 1);
        QEvent Leave(QEvent::Leave);
        QApplication::sendEvent(Table->viewport(), &Leave);
        const auto First = Preview->toPlainText();
        QVERIFY(First == "<b>first</b>" || First == "second");
        const auto Second = First == "second" ? QString("<b>first</b>") : QString("second");
        Table->cellEntered(1, 1);
        QCOMPARE(Preview->toPlainText(), Second);
        QCOMPARE(Table->currentRow(), 0);
        QCOMPARE(Table->item(1, 0)->checkState(), Qt::Unchecked);
        QApplication::sendEvent(Table->viewport(), &Leave);
        QCOMPARE(Preview->toPlainText(), First);
        QTest::keyClick(Table, Qt::Key_Down);
        QCOMPARE(Preview->toPlainText(), Second);
    }

    void settingsRecoveryPage()
    {
        QTemporaryDir Temp; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Temp.path());
        const auto Reset = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        const auto Path = hc::settings::UnifiedConfig::FileName(Temp.path());
        QVERIFY(Put(Path, R"({"schemaVersion":2})"));
        DocumentRecoveryStore Store(hc::defaults::edit::RecoveryDirectory(Temp.path()));
        const auto Old = Store.Store(Snapshot(Id(), "old")).Value(); QVERIFY(Age(QString::fromStdString(Old.snapshotPath_), 10));
        DocumentSettingsDialog Dialog(Path, {});
        auto* List = Dialog.findChild<QListWidget*>("settingsCategories"); QVERIFY(List);
        QCOMPARE(List->item(1)->text(), QString::fromUtf8("세션 · 복구"));
        Dialog.ShowPage("recovery"); QCOMPARE(List->currentRow(), 1);
        QVERIFY(!Dialog.findChild<QCheckBox*>("epubRecoveryEnabled"));
        auto* Days = Dialog.findChild<QComboBox*>("documentViews/recovery/retentionDays"); QVERIFY(Days); QCOMPARE(Days->currentData().toInt(), 30);
        auto* Cap = Dialog.findChild<QComboBox*>("documentViews/recovery/maxMiB"); QVERIFY(Cap); QCOMPARE(Cap->currentData().toInt(), 1024);
        QVERIFY(Cap->findData(0) >= 0 && Days->findData(0) >= 0);
        auto* Action = Dialog.findChild<QComboBox*>("documentViews/recovery/startupAction"); QVERIFY(Action); QCOMPARE(Action->currentData().toString(), QString("ask"));
        auto* Usage = Dialog.findChild<QTableWidget*>("recoveryUsage"); QVERIFY(Usage);
        QTRY_COMPARE(Usage->item(0, 1) ? Usage->item(0, 1)->text() : QString{}, QString::fromUtf8("1개"));
        auto* Purge = Dialog.findChild<QPushButton*>("recoveryPurge"); QVERIFY(Purge); QVERIFY(!Purge->isEnabled());
        // A shorter period on screen shows the copy as expired before 적용.
        Days->setCurrentIndex(Days->findData(7)); QTRY_VERIFY(Purge->isEnabled());
        QVERIFY(Dialog.Apply());
        QJsonObject Saved; QString Error; QVERIFY(hc::settings::UnifiedConfig::Load(Path, Saved, Error));
        QCOMPARE(recovery::PolicyFrom(Saved).retentionDays_, 7);
        auto* Defaults = Dialog.findChild<QPushButton*>("settingsDefaults"); QVERIFY(Defaults);
        Defaults->click();
        QCOMPARE(Days->currentData().toInt(), 30);
    }
    void scratchSessionsAndSweep()
    {
        QTemporaryDir Temp; const auto Root = Temp.filePath("scratch");
        QString LivePath;
        {
            hc::scratch::Session Live(Root); QVERIFY(Live.IsValid()); LivePath = Live.Path();
            QVERIFY(QFileInfo(Live.Template("epubcheck")).absolutePath() == LivePath);
            QVERIFY(QFileInfo(Live.Folder("rst-shadow")).isDir());
            // Another process's folder without a lock yet (just created) and a stale one an hour old.
            const auto Fresh = Root + "/s-1-0123456789ab", Stale = Root + "/s-2-0123456789ac", Foreign = Root + "/s-not-ours";
            for (const auto& Path : {Fresh, Stale, Foreign}) QVERIFY(QDir().mkpath(Path));
            QVERIFY(Put(Stale + "/x.tmp", "x"));
            // A folder whose owner still runs keeps its lock.
            const auto Held = Root + "/s-3-0123456789ad"; QVERIFY(QDir().mkpath(Held));
            QLockFile Owner(Held + "/owner.lock"); QVERIFY(Owner.tryLock());
            QCOMPARE(hc::scratch::SweepAbandoned(Root), 0);
            // Folders without a lock are left alone for an hour: age them by sweeping with the clock moved on is
            // not possible here, so check the rule on a released lock instead.
            // An ended owner's lock file stays behind as QLockFile wrote it, with a PID that cannot exist on Windows.
            // Its host lines are kept as written: on Windows QLockFile compares %COMPUTERNAME%, not the DNS name.
            QFile Written(Held + "/owner.lock"); QVERIFY(Written.open(QIODevice::ReadOnly)); auto Lines = Written.readAll().split('\n'); Written.close();
            Owner.unlock(); Lines[0] = "999999"; QVERIFY(Put(Held + "/owner.lock", Lines.join('\n')));
            QCOMPARE(hc::scratch::SweepAbandoned(Root), 1);
            QVERIFY(!QFileInfo::exists(Held)); QVERIFY(QFileInfo::exists(LivePath)); QVERIFY(QFileInfo::exists(Foreign));
            QVERIFY(QFileInfo::exists(Fresh)); QVERIFY(QFileInfo::exists(Stale));
        }
        QVERIFY(!QFileInfo::exists(LivePath));   // a normal exit removes the session folder
    }
    void legacyTemporaryFolders()
    {
        QTemporaryDir Temp, Local, Shadow;
        const auto Dir = [&](const QString& Name) { QVERIFY(QDir().mkpath(Temp.filePath(Name))); };
        for (const auto& Name : {"HyperCommander-epub-preview-AbCdEf", "hc-index-AbCdEf", "hc-document-search-AbCdEf", "HyperEditor-AbCdEf",
                 "HyperViewer-AbCdEf", "HyperEditor-TooLong7", "mrst-virtual-0-AbCdEf", "keep-me", "HyperCommander/TransientIndexes/session-AbCdEf"}) Dir(Name);
        Dir(QStringLiteral("mrst-virtual-%1-AbCdEf").arg(QCoreApplication::applicationPid()));
        QVERIFY(Put(Temp.filePath("HyperEditor-AbCdEf/candidate.epub"), "copy")); QVERIFY(Put(Temp.filePath("hc-outcome-index-AbCdEf"), "x"));
        QVERIFY(Put(Shadow.filePath("preview-AbCdEf.shadow"), "unsaved")); QVERIFY(Put(Shadow.filePath("notes.txt"), "keep"));
        QVERIFY(QDir().mkpath(Local.filePath("HyperEpubWeb/cache/qtpipelinecache-x")));
        QVERIFY(Put(Local.filePath("hc-rst-preview/cache/data.bin"), "keep"));
        // Nothing younger than a day goes.
        QCOMPARE(hc::scratch::SweepLegacy(Temp.path(), Shadow.path(), Local.path(), QDateTime::currentDateTime()), 1);   // only the empty helper folder
        const auto Removed = hc::scratch::SweepLegacy(Temp.path(), Shadow.path(), Local.path(), QDateTime::currentDateTime().addDays(2));
        QCOMPARE(Removed, 9);
        for (const auto& Name : {"HyperCommander-epub-preview-AbCdEf", "hc-index-AbCdEf", "hc-document-search-AbCdEf", "HyperEditor-AbCdEf",
                 "HyperViewer-AbCdEf", "mrst-virtual-0-AbCdEf", "hc-outcome-index-AbCdEf", "HyperCommander/TransientIndexes"})
            QVERIFY2(!QFileInfo::exists(Temp.filePath(Name)), Name);
        for (const auto& Name : {"HyperEditor-TooLong7", "keep-me"}) QVERIFY2(QFileInfo::exists(Temp.filePath(Name)), Name);
        QVERIFY(QFileInfo::exists(Temp.filePath(QStringLiteral("mrst-virtual-%1-AbCdEf").arg(QCoreApplication::applicationPid()))));
        QVERIFY(!QFileInfo::exists(Shadow.filePath("preview-AbCdEf.shadow"))); QVERIFY(QFileInfo::exists(Shadow.filePath("notes.txt")));
        QVERIFY(!QFileInfo::exists(Local.filePath("HyperEpubWeb"))); QVERIFY(QFileInfo::exists(Local.filePath("hc-rst-preview/cache/data.bin")));
    }
    void previewBuildWaitsForOtherProcess()
    {
        QTemporaryDir Temp;
        QVERIFY(Put(Temp.filePath("conf.py"), "project = 't'\n")); QVERIFY(Put(Temp.filePath("index.rst"), "Title\n=====\n"));
        QVERIFY(Put(Temp.filePath("builder.py"), "# not run\n"));
        hc::rst::PreviewBuildRequest Request;
        Request.project.projectId = L"lock-test";
        Request.project.rootPath = Request.project.sourcePath = Temp.path().toStdWString();
        Request.project.confPath = Temp.filePath("conf.py").toStdWString();
        Request.project.buildPath = Temp.filePath("_build").toStdWString();
        // Any executable stands in for Python: the build fails, which is enough to see the lock taken and released.
        Request.pythonExe = QDir(qEnvironmentVariable("SystemRoot")).filePath("System32/whoami.exe");
        Request.builderScript = Temp.filePath("builder.py"); Request.sourceFile = Temp.filePath("index.rst");
        const auto Lock = QDir(hc::rst::SphinxPreviewController::outputDirFor(Request.project)).filePath(".mrr-build.lock");
        QVERIFY(QDir().mkpath(QFileInfo(Lock).absolutePath()));
        QLockFile Other(Lock); QVERIFY(Other.tryLock());   // another window building the same project
        hc::rst::SphinxPreviewController Controller;
        QSignalSpy Started(&Controller, &hc::rst::SphinxPreviewController::buildStarted), Finished(&Controller, &hc::rst::SphinxPreviewController::buildFinished);
        QStringList Messages; connect(&Controller, &hc::rst::SphinxPreviewController::logMessage, this, [&](const QString& Text) { Messages.append(Text); });
        Controller.buildNow(Request);
        QTest::qWait(1200);
        QCOMPARE(Started.count(), 0); QVERIFY(Messages.join('\n').contains(QString::fromUtf8("다른 창에서")));
        Other.unlock();
        QTRY_COMPARE_WITH_TIMEOUT(Started.count(), 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(Finished.count() >= 1, 15000);
        QLockFile After(Lock); QVERIFY(After.tryLock());   // released when the build ended
    }

    // ── Large texts: a shared base file and a list of edits ──
    void largeTextGenerations()
    {
        SmallLimits Limits; QTemporaryDir Temp; const auto Root = Temp.filePath("recovery"); DocumentRecoveryStore Store(Root);
        const auto Content = Lines(300'000); LargeDocument Document(Temp.filePath("a.txt"), Content); QVERIFY(Document.text_);
        Document.Edit(1000, 0, "first");
        const auto First = Store.Store(Document.Record()); QVERIFY(First.HasValue());
        // The edits are safe at once; the base follows.
        QCOMPARE(Files(Root, "*.hcedits").size(), 1); QCOMPARE(Files(Root, "*.hcbase").size(), 0);
        QVERIFY(!Document.state_->Complete());
        QVERIFY(QFileInfo(QString::fromStdString(First.Value().snapshotPath_)).size() < 4096);
        QVERIFY(QFileInfo(Root + "/" + Files(Root, "*.hcedits").first()).size() < 200);
        QVERIFY(!First.Value().native_ && !First.Value().textState_);
        const auto Listed = Store.List(); QVERIFY(Listed.HasValue()); QCOMPARE(Listed.Value().size(), std::size_t(1));
        QVERIFY(Listed.Value().front().files_ && !Listed.Value().front().native_ && Listed.Value().front().bytes_.empty());
        QVERIFY(Store.CompleteText(Document.state_).HasValue());
        QVERIFY(Document.state_->Complete()); QCOMPARE(Files(Root, "*.hcbase").size(), 1);
        const auto Base = Files(Root, "*.hcbase").first();
        std::vector<std::string> Texts{Document.text_->Bytes()}, Paths{First.Value().snapshotPath_};
        for (int Step = 0; Step < 4; ++Step) {
            Document.Edit(2000 * std::size_t(Step + 1), 10, "편집 " + std::to_string(Step));
            const auto Stored = Store.Store(Document.Record()); QVERIFY(Stored.HasValue());
            Texts.push_back(Document.text_->Bytes()); Paths.push_back(Stored.Value().snapshotPath_);
        }
        // Three generations share the base, each restores its own text without the original.
        QCOMPARE(Files(Root, "*.hcedits").size(), 3); QCOMPARE(Files(Root, "*.snapshot.json").size(), 3); QCOMPARE(Files(Root, "*.hcbase"), QStringList{Base});
        QVERIFY(QFile::remove(Document.path_));
        for (std::size_t At = 2; At < 5; ++At) {
            const auto Restored = Store.Restore(Paths[At]); QCOMPARE(Code(Restored), std::string("restored"));
            QVERIFY(Restored.Value().native_ && !Restored.Value().olderGeneration_); QVERIFY(Restored.Value().native_->Bytes() == Texts[At]);
        }
        // The P0 alias names the newest text too.
        const auto Alias = Store.Restore((Root + "/" + Document.id_ + ".json").toStdString()); QVERIFY(Alias.HasValue()); QVERIFY(Alias.Value().native_->Bytes() == Texts[4]);
        // Saved: the records go, the base stays for the next edits of the open document.
        QVERIFY(Store.RemoveThrough(Document.id_.toStdString(), 1, Document.revision_).HasValue());
        QCOMPARE(Files(Root, "*.hcedits").size(), 0); QCOMPARE(Files(Root, "*.snapshot.json").size(), 0); QCOMPARE(Files(Root, "*.hcbase"), QStringList{Base});
        Document.Edit(50, 0, "after saving"); const auto Later = Store.Store(Document.Record()); QVERIFY(Later.HasValue());
        QCOMPARE(Files(Root, "*.hcbase"), QStringList{Base});
        QVERIFY(Store.Restore(Later.Value().snapshotPath_).Value().native_->Bytes() == Document.text_->Bytes());
        // Closed: nothing is left.
        Document.state_->Close(); QVERIFY(Store.RemoveThrough(Document.id_.toStdString(), 1, Document.revision_).HasValue());
        QCOMPARE(Files(Root, "*.hcbase").size() + Files(Root, "*.hcedits").size() + Files(Root, "*.snapshot.json").size(), 0);
    }
    void largeTextWithoutBase()
    {
        SmallLimits Limits; QTemporaryDir Temp; const auto Root = Temp.filePath("recovery"); DocumentRecoveryStore Store(Root);
        const auto Content = Lines(300'000);
        // The program ended before the base was written: the original serves while it is the same file.
        LargeDocument Document(Temp.filePath("a.txt"), Content); Document.Edit(1000, 7, "edited");
        const auto Stored = Store.Store(Document.Record()); QVERIFY(Stored.HasValue()); QCOMPARE(Files(Root, "*.hcbase").size(), 0);
        auto Restored = Store.Restore(Stored.Value().snapshotPath_); QCOMPARE(Code(Restored), std::string("restored"));
        QVERIFY(Restored.Value().native_->Bytes() == Document.text_->Bytes());
        QVERIFY(Damage(Document.path_));        // same size and time, other content
        QCOMPARE(Code(Store.Restore(Stored.Value().snapshotPath_)), std::string("document-recovery-original-lost"));
        QVERIFY(Put(Document.path_, Content + "more"));
        QCOMPARE(Code(Store.Restore(Stored.Value().snapshotPath_)), std::string("document-recovery-original-lost"));
        QVERIFY(QFile::remove(Document.path_));
        QCOMPARE(Code(Store.Restore(Stored.Value().snapshotPath_)), std::string("document-recovery-original-lost"));
        // An original that changed before the first record cannot stand in: the record brings its base along.
        LargeDocument Changed(Temp.filePath("b.txt"), Content); Changed.Edit(5, 0, "x"); QVERIFY(Put(Changed.path_, "replaced"));
        const auto Alone = Store.Store(Changed.Record()); QVERIFY(Alone.HasValue());
        QVERIFY(Changed.state_->Complete()); QCOMPARE(Files(Root, "*.hcbase").size(), 1);
        QVERIFY(Store.Restore(Alone.Value().snapshotPath_).Value().native_->Bytes() == Changed.text_->Bytes());
        // Nobody continues a record without a state: complete at once.
        LargeDocument Single(Temp.filePath("c.txt"), Content); auto Record = Single.Record(); Record.textState_.reset();
        const auto Complete = Store.Store(std::move(Record)); QVERIFY(Complete.HasValue()); QVERIFY(QFile::remove(Single.path_));
        QVERIFY(Store.Restore(Complete.Value().snapshotPath_).Value().native_->Bytes() == Content.toStdString());
    }
    void largeTextEncodings_data()
    {
        QTest::addColumn<QString>("Encoding"); QTest::addColumn<bool>("Bom");
        QTest::newRow("utf-8-bom") << "UTF-8" << true; QTest::newRow("cp949") << "CP949" << false;
        QTest::newRow("utf-16le") << "UTF-16LE" << true; QTest::newRow("utf-16be") << "UTF-16BE" << true;
    }
    void largeTextEncodings()
    {
        QFETCH(QString, Encoding); QFETCH(bool, Bom);
        SmallLimits Limits; QTemporaryDir Temp; const auto Root = Temp.filePath("recovery"); DocumentRecoveryStore Store(Root);
        const auto Utf8 = Lines(200'000);
        const auto Raw = QByteArray::fromStdString(MakeDocumentTextSnapshot(Utf8.toStdString(), Encoding, Bom).SerializedBytes()); QVERIFY(!Raw.isEmpty());
        LargeDocument Document(Temp.filePath("a.txt"), Raw, Encoding);
        QVERIFY(Document.text_); QCOMPARE(CanonicalEncodingName(Document.input_.encoding_), CanonicalEncodingName(Encoding)); QCOMPARE(Document.input_.bom_, Bom);
        Document.Edit(27, 6, "가나다"); Document.Edit(Document.text_->Size(), 0, "\r\n끝");
        const auto Expected = Document.text_->SerializedBytes(); QVERIFY(Document.text_->SerializationError().empty());
        const auto Stored = Store.Store(Document.Record()); QVERIFY(Stored.HasValue());
        const auto Check = [&](const char* Step) {
            const auto Restored = Store.Restore(Stored.Value().snapshotPath_); QVERIFY2(Restored.HasValue(), qPrintable(QString("%1: %2").arg(Step, QString::fromStdString(Code(Restored)))));
            QVERIFY2(Restored.Value().native_->Bytes() == Document.text_->Bytes(), Step);
            // What a save would write is the same as well.
            QVERIFY2(Restored.Value().native_->SerializedBytes() == Expected, Step);
            QCOMPARE(Restored.Value().text_->encoding_, Document.input_.encoding_.toStdString()); QCOMPARE(Restored.Value().text_->bom_, Bom);
        };
        QCOMPARE(Files(Root, "*.hcbase").size(), 0); Check("original");
        QVERIFY(Store.CompleteText(Document.state_).HasValue()); QVERIFY(QFile::remove(Document.path_)); Check("base");
        // A document that another program saves is recorded without editor state; its file bytes come back.
        LargeDocument Brokered = Document; Brokered.id_ = Id(); Brokered.state_ = std::make_shared<RecoveryTextState>();
        auto Record = Brokered.Record(); Record.text_.reset(); Record.nativeEncoding_ = Document.input_.encoding_.toStdString(); Record.nativeBom_ = Bom;
        const auto Kept = Store.Store(std::move(Record)); QVERIFY(Kept.HasValue());
        const auto Back = Store.Restore(Kept.Value().snapshotPath_); QCOMPARE(Code(Back), std::string("restored")); QVERIFY(!Back.Value().text_);
        QVERIFY(Back.Value().native_->SerializedBytes() == Expected);
    }
    void largeTextDamage()
    {
        SmallLimits Limits; QTemporaryDir Temp; const auto Root = Temp.filePath("recovery"); DocumentRecoveryStore Store(Root);
        LargeDocument Document(Temp.filePath("a.txt"), Lines(300'000));
        const auto Next = [&](const std::string& Text) { Document.Edit(100, 0, Text); return Store.Store(Document.Record()).Value(); };
        static_cast<void>(Next("one")); const auto Two = Next("two"); const auto TwoText = Document.text_->Bytes(); const auto Three = Next("three");
        QVERIFY(Store.CompleteText(Document.state_).HasValue());
        const auto Edits = [&](const RecoverySnapshot& Record) { return Root + "/" + QString::fromStdString(Record.files_->edits_); };
        QVERIFY(Damage(Edits(Three)));
        auto Restored = Store.Restore(Three.snapshotPath_); QCOMPARE(Code(Restored), std::string("restored"));
        QVERIFY(Restored.Value().olderGeneration_); QVERIFY(Restored.Value().native_->Bytes() == TwoText);
        // Removing what was restored removes the damaged record with it.
        QCOMPARE(Restored.Value().document_.revision_, Three.document_.revision_);
        // A record that lost part of its files is passed over in the list.
        QVERIFY(Put(Edits(Three), Bytes(Edits(Three)).chopped(4)));
        auto Listed = Store.List(); QVERIFY(Listed.HasValue()); QCOMPARE(Listed.Value().size(), std::size_t(1));
        QCOMPARE(Listed.Value().front().document_.revision_, Two.document_.revision_);
        // A damaged base: the unchanged original replaces it, without one the error is clear.
        const auto BasePath = Root + "/" + Files(Root, "*.hcbase").first(); Document.state_->Close();
        QVERIFY(Damage(BasePath)); Restored = Store.Restore(Two.snapshotPath_); QCOMPARE(Code(Restored), std::string("restored"));
        QVERIFY(Restored.Value().native_->Bytes() == TwoText);
        QVERIFY(QFile::remove(Document.path_)); QCOMPARE(Code(Store.Restore(Two.snapshotPath_)), std::string("document-recovery-damaged"));
        QVERIFY(Put(BasePath, Bytes(BasePath).first(1000))); QCOMPARE(Code(Store.Restore(Two.snapshotPath_)), std::string("document-recovery-damaged"));
        QVERIFY(Put(BasePath, {})); QCOMPARE(Code(Store.Restore(Two.snapshotPath_)), std::string("document-recovery-damaged"));
        QVERIFY(QFile::remove(BasePath)); QVERIFY(!Store.Restore(Two.snapshotPath_).HasValue());
    }
    void largeTextInterruptedWrites()
    {
        SmallLimits Limits; QTemporaryDir Temp; const auto Root = Temp.filePath("recovery"); DocumentRecoveryStore Store(Root);
        LargeDocument Document(Temp.filePath("a.txt"), Lines(300'000)); Document.Edit(10, 0, "kept");
        const auto Stored = Store.Store(Document.Record()).Value(); QVERIFY(Store.CompleteText(Document.state_).HasValue());
        const auto Expected = Document.text_->Bytes(); const auto Base = Files(Root, "*.hcbase").first();
        // Ended while the next record was written: edits, or edits and header, without an index entry; unfinished temporaries.
        const auto Orphan = Document.id_ + "-9-" + Id();
        QVERIFY(QFile::copy(Root + "/" + QString::fromStdString(Stored.files_->edits_), Root + "/" + Orphan + ".hcedits"));
        QVERIFY(Put(Root + "/" + Document.id_ + "-" + Id() + ".hcbase.AbCdEf", "HCBASE1\n"));
        QVERIFY(Put(Root + "/" + Document.id_ + "-10-" + Id() + ".hcedits.AbCdEf", "HCEDITS1"));
        const auto LostBase = Id() + "-" + Id() + ".hcbase"; QVERIFY(QFile::copy(Root + "/" + Base, Root + "/" + LostBase));
        Document.state_->Close(); QVERIFY(QFile::remove(Document.path_));
        auto Listed = Store.List(); QVERIFY(Listed.HasValue()); QCOMPARE(Listed.Value().size(), std::size_t(1));
        QVERIFY(Store.Restore(Listed.Value().front().snapshotPath_).Value().native_->Bytes() == Expected);
        // Young leftovers may belong to a write that is under way; old ones go, what a record needs stays.
        recovery::Policy Settings; Settings.retentionDays_ = 30;
        recovery::Purge(Root, Settings, QDateTime::currentDateTime(), recovery::PurgeScope::Startup);
        QVERIFY(QFileInfo::exists(Root + "/" + Orphan + ".hcedits"));
        for (const auto& Name : QDir(Root).entryList({"*.hc*"}, QDir::Files)) QVERIFY(Age(Root + "/" + Name, 3));
        recovery::Purge(Root, Settings, QDateTime::currentDateTime(), recovery::PurgeScope::Startup);
        QCOMPARE(QDir(Root).entryList({"*.hc*"}, QDir::Files, QDir::Name), (QStringList{QString::fromStdString(Stored.files_->edits_), Base}));
        QVERIFY(Store.Restore(Stored.snapshotPath_).Value().native_->Bytes() == Expected);
    }
    void largeTextBaseIsHeldWhileOpen()
    {
        SmallLimits Limits; QTemporaryDir Temp; const auto Root = Temp.filePath("recovery"); DocumentRecoveryStore Store(Root);
        LargeDocument Document(Temp.filePath("a.txt"), Lines(100'000)); Document.Edit(10, 0, "x");
        QVERIFY(Store.Store(Document.Record()).HasValue()); QVERIFY(Store.CompleteText(Document.state_).HasValue());
        const auto Base = Files(Root, "*.hcbase").first();
        LargeDocument Other(Temp.filePath("b.txt"), Lines(120'000)); Other.Edit(10, 0, "y"); QVERIFY(Store.Store(Other.Record()).HasValue());
        // Another window or process cleans up after both: the file of a document that is open stays.
        QVERIFY(!QFile::remove(Root + "/" + Base));
        DocumentRecoveryStore Second(Root); QVERIFY(Second.RemoveThrough(Other.id_.toStdString(), 1, 99).HasValue()); QVERIFY(QFileInfo::exists(Root + "/" + Base));
        static_cast<void>(Second.Drop({Document.id_})); QVERIFY(QFileInfo::exists(Root + "/" + Base));
        // Cancelled before it finished: no file and no claim to have one.
        Other.state_->Cancel(); QVERIFY(!Store.CompleteText(Other.state_).HasValue()); QVERIFY(!Other.state_->Complete());
        QCOMPARE(Files(Root, "*.hcbase"), QStringList{Base}); QCOMPARE(Files(Root, "*.hcbase.*").size(), 0);
    }
    void largeTextRebuildsItsBase()
    {
        SmallLimits Limits; QTemporaryDir Temp; const auto Root = Temp.filePath("recovery"); DocumentRecoveryStore Store(Root);
        LargeDocument Document(Temp.filePath("a.txt"), Lines(100'000)); Document.Edit(10, 0, std::string(20'000, 'x'));
        QVERIFY(Store.Store(Document.Record()).HasValue()); QVERIFY(Store.CompleteText(Document.state_).HasValue());
        const auto Before = Files(Root, "*.hcbase"); QCOMPARE(Before.size(), 1);
        // More than a quarter is new: that text becomes the base, and the old base stays while a generation needs it.
        Document.Edit(50'000, 0, std::string(20'000, 'y')); const auto Rebuilt = Store.Store(Document.Record()); QVERIFY(Rebuilt.HasValue());
        QCOMPARE(Files(Root, "*.hcbase").size(), 2); QVERIFY(Rebuilt.Value().files_->base_ != Before.first().toStdString());
        QVERIFY(Rebuilt.Value().files_->editsBytes_ < 200);
        for (int Step = 0; Step < 3; ++Step) { Document.Edit(0, 1, "z"); QVERIFY(Store.Store(Document.Record()).HasValue()); }
        QCOMPARE(Files(Root, "*.hcbase"), QStringList{QString::fromStdString(Rebuilt.Value().files_->base_)});
        QVERIFY(QFile::remove(Document.path_));
        // Random edits, compared with a plain string.
        std::mt19937 Random(1223); auto Expected = Document.text_->Bytes();
        for (int Step = 0; Step < 60; ++Step) {
            const auto At = std::size_t(Random() % Expected.size()), Removed = std::min<std::size_t>(Random() % 3000, Expected.size() - At);
            std::string Added(Random() % 3000, 'a'); for (auto& Byte : Added) Byte = char('a' + Random() % 26);
            // Keep whole characters: the texts are compared after a round trip through UTF-8 checks.
            const auto Inside = [&](std::size_t Position) { return Position < Expected.size() && (static_cast<unsigned char>(Expected[Position]) & 0xc0) == 0x80; };
            if (Inside(At) || Inside(At + Removed)) continue;
            Expected.replace(At, Removed, Added); Document.Edit(At, Removed, Added);
            const auto Stored = Store.Store(Document.Record()); QVERIFY(Stored.HasValue());
            const auto Restored = Store.Restore(Stored.Value().snapshotPath_); QCOMPARE(Code(Restored), std::string("restored")); QVERIFY(!Restored.Value().olderGeneration_);
            QVERIFY(Restored.Value().native_->Bytes() == Expected);
        }
    }
    // Versions before schema 5 meet the same folder: they list by index entry and skip schemas they do not know.
    void largeTextAndOlderVersions()
    {
        SmallLimits Limits; QTemporaryDir Temp; const auto Root = Temp.filePath("recovery"); DocumentRecoveryStore Store(Root);
        LargeDocument Document(Temp.filePath("a.txt"), Lines(100'000)); Document.Edit(10, 0, "x");
        QVERIFY(Store.Store(Document.Record()).HasValue()); QVERIFY(Store.CompleteText(Document.state_).HasValue());
        const auto Small = Store.Store(Snapshot(Id(), "small")); QVERIFY(Small.HasValue());
        const auto Entries = QJsonDocument::fromJson(Bytes(Root + "/index.json")).object()["entries"].toArray(); QCOMPARE(Entries.size(), 2);
        for (const auto& Value : Entries) {
            const auto Item = Value.toObject(); QCOMPARE(Item.size(), 4);
            QVERIFY(QRegularExpression("^" + Item["documentId"].toString() + "-\\d+-[0-9a-f]{32}\\.snapshot\\.json$").match(Item["path"].toString()).hasMatch());
            const auto Header = QJsonDocument::fromJson(Bytes(Root + "/" + Item["path"].toString())).object();
            const bool Large = Item["documentId"].toString() == Document.id_;
            QCOMPARE(Header["schemaVersion"].toInt(), Large ? 5 : 4); QCOMPARE(Header.contains("bytes"), !Large);
        }
        // Records of the older form stay readable next to the new ones.
        QCOMPARE(Ids(Store).size(), 2); QCOMPARE(Store.Restore(Small.Value().snapshotPath_).Value().bytes_, std::string("small"));
        // A text under the limit keeps the old form, whichever way it is handed over.
        LargeDocument Short(Temp.filePath("b.txt"), "short text"); const auto Plain = Store.Store(Short.Record()); QVERIFY(Plain.HasValue());
        QVERIFY(!Plain.Value().files_); QCOMPARE(Plain.Value().bytes_, std::string("short text"));
    }
    void largeTextInTheRecoveryList()
    {
        SmallLimits Limits; QTemporaryDir Temp; const auto Root = Temp.filePath("recovery"); DocumentRecoveryStore Store(Root);
        const auto Content = Lines(300'000); LargeDocument Document(Temp.filePath("a.txt"), Content);
        Document.Edit(5, 4, "head"); Document.Edit(Document.text_->Size(), 0, "tail");
        const auto Stored = Store.Store(Document.Record()).Value(); const auto Expected = QByteArray::fromStdString(Document.text_->Bytes());
        const auto Listed = [&] { return Store.List().Value().front(); };
        QCOMPARE(Store.Preview(Listed(), 8193), Expected.first(8193));      // from the original
        QVERIFY(Store.CompleteText(Document.state_).HasValue()); QVERIFY(QFile::remove(Document.path_));
        QCOMPARE(Store.Preview(Listed(), 8193), Expected.first(8193)); QCOMPARE(Store.Preview(Listed(), Expected.size() + 5), Expected);
        qint64 Size = 0; for (const auto& Name : QDir(Root).entryList({"*.hcbase", "*.hcedits", "*.snapshot.json"}, QDir::Files)) Size += QFileInfo(Root + "/" + Name).size();
        const auto Items = recovery::ListItems(Root, {}, QDateTime::currentDateTime()); QCOMPARE(Items.size(), std::size_t(1));
        QVERIFY(Items.front().bytes_ >= Size); QVERIFY(Items.front().preview_.startsWith(QString::fromUtf8(Expected.first(400))));
        QCOMPARE(Store.Documents().Value().size(), std::size_t(1)); QVERIFY(Store.Documents().Value().front().bytes_ >= Size);
        // Another profile folder takes it over with its files.
        const auto OtherRoot = Temp.filePath("other/recovery"); DocumentRecoveryStore Other(OtherRoot);
        const auto Imported = Other.ImportFrom(Root, "p"); QVERIFY(Imported.HasValue()); QCOMPARE(Imported.Value(), 1);
        QVERIFY(Other.Restore(Other.List().Value().front().snapshotPath_).Value().native_->Bytes() == Expected.toStdString());
        // Expired: every file goes.
        Document.state_->Close(); for (const auto& Name : QDir(Root).entryList(QDir::Files)) if (Name != "index.lock") QVERIFY(Age(Root + "/" + Name, 40));
        recovery::Policy Settings; Settings.retentionDays_ = 30; recovery::Purge(Root, Settings, QDateTime::currentDateTime(), recovery::PurgeScope::Expired);
        QCOMPARE(QDir(Root).entryList({"*.hc*", "*.snapshot.json"}, QDir::Files), QStringList{});
        QVERIFY(!QFileInfo::exists(QString::fromStdString(Stored.snapshotPath_)));
    }
    void positionsPastTheIntegerLimit()
    {
        QTemporaryDir Temp; DocumentRecoveryStore Store(Temp.filePath("recovery")); constexpr std::int64_t Far = 5'000'000'000;
        auto Record = Snapshot(Id(), "0123456789"); Record.text_->caret_ = Far; Record.text_->anchor_ = 4; Record.text_->xOffset_ = Far;
        const auto Stored = Store.Store(std::move(Record)); QVERIFY(Stored.HasValue());
        const auto Header = QJsonDocument::fromJson(Bytes(QString::fromStdString(Stored.Value().snapshotPath_))).object()["text"].toObject();
        QCOMPARE(Header["caret"].toString(), QString::number(Far));
        // Read back within the text it belongs to.
        const auto Read = Store.Read(Stored.Value().snapshotPath_); QVERIFY(Read.HasValue());
        QCOMPARE(Read.Value().text_->caret_, std::int64_t(10)); QCOMPARE(Read.Value().text_->anchor_, std::int64_t(4)); QCOMPARE(Read.Value().text_->xOffset_, Far);
    }
    void largeTextWindow_data()
    {
        QTest::addColumn<QString>("Encoding"); QTest::addColumn<bool>("HotExit"); QTest::addColumn<int>("Original");
        QTest::newRow("ended-original-kept") << "UTF-8" << false << 0;
        QTest::newRow("ended-original-changed") << "UTF-8" << false << 1;
        QTest::newRow("ended-original-deleted") << "UTF-8" << false << 2;
        QTest::newRow("ended-cp949-deleted") << "CP949" << false << 2;
        QTest::newRow("hotexit-original-kept") << "UTF-8" << true << 0;
        QTest::newRow("hotexit-original-changed") << "UTF-8" << true << 1;
        QTest::newRow("hotexit-utf16-kept") << "UTF-16LE" << true << 0;
        QTest::newRow("hotexit-cp949-deleted") << "CP949" << true << 2;
    }
    void largeTextWindow()
    {
        QFETCH(QString, Encoding); QFETCH(bool, HotExit); QFETCH(int, Original);
        SmallLimits Limits; QTemporaryDir Root; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Root.path()); const auto Reset = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        QVERIFY(Put(hc::settings::UnifiedConfig::FileName(Root.path()), ViewSettings(HotExit, !HotExit)));
        const auto RecoveryRoot = Root.filePath("recovery"), Path = Root.filePath("large.txt"); DocumentRecoveryStore Store(RecoveryRoot);
        const auto Content = Lines(200'000); const bool Bom = Encoding.startsWith("UTF-16");
        const auto Raw = QByteArray::fromStdString(MakeDocumentTextSnapshot(Content.toStdString(), Encoding, Bom).SerializedBytes());
        QVERIFY(Put(Path, Raw)); const QByteArray Added = "복구 ";
        auto Expected = Content; Expected.insert(27, Added); QString WindowId;
        {
            auto Widget = std::make_unique<DocumentWorkspaceWidget>(RecoveryRoot); Widget->show();
            QVERIFY(!Widget->Handle({{"action", "open"}, {"path", Path}}).contains("error")); QTRY_VERIFY_WITH_TIMEOUT(Opened(*Widget), 10000);
            QCOMPARE(Widget->findChild<QTextView*>()->Content().toUtf8(), Content);
            Insert(*Widget, 27, Added); Backend(*Widget)->Send(SCI_SETSEL, 40, 50); QTRY_VERIFY(Only(*Widget)["dirty"].toBool());
            WindowId = Widget->Snapshot()["workspaceId"].toString();
            if (HotExit) { QVERIFY(!Widget->RequestClose()); QTRY_VERIFY_WITH_TIMEOUT(Widget->RequestClose(), 10000); }
            else {
                QTRY_VERIFY_WITH_TIMEOUT(Files(RecoveryRoot, "*.hcbase").size() == 1 && Store.ReadSession(WindowId).HasValue()
                    && !Store.ReadSession(WindowId).Value()["documents"].toArray().first().toObject()["snapshot"].toString().isEmpty(), 10000);
                QVERIFY(!Only(*Widget)["recoveryOff"].toBool());
            }
            // Not closed: the window ends as in a crash.
        }
        QCOMPARE(Files(RecoveryRoot, "*.hcedits").size(), 1); QCOMPARE(Files(RecoveryRoot, "*.hcbase").size(), 1);
        if (Original == 1) QVERIFY(Put(Path, "replaced")); else if (Original == 2) QVERIFY(QFile::remove(Path));
        {
            DocumentWorkspaceWidget Restored(RecoveryRoot); Restored.show(); QVERIFY(Restored.RestoreHotExit(WindowId));
            QTRY_VERIFY_WITH_TIMEOUT(Restored.Snapshot()["documents"].toArray().size() == 1 && Opened(Restored), 10000);
            QVERIFY(Only(Restored)["dirty"].toBool()); QCOMPARE(Only(Restored)["canSave"].toBool(), Original == 0);
            QCOMPARE(Restored.findChild<QTextView*>()->Content().toUtf8(), Expected);
            QCOMPARE(Backend(Restored)->Send(SCI_GETANCHOR), 40); QCOMPARE(Backend(Restored)->Send(SCI_GETCURRENTPOS), 50);
            // Nothing of the restore can be undone into another text.
            QVERIFY(!Backend(Restored)->Send(SCI_CANUNDO));
            const auto Output = Root.filePath("saved.txt"); const auto DocumentId = Only(Restored)["documentId"].toString();
            QVERIFY(!Restored.Handle({{"action", "saveAs"}, {"documentId", DocumentId}, {"path", Output}}).contains("error"));
            QTRY_VERIFY_WITH_TIMEOUT(Restored.IsIdle() && !Only(Restored)["dirty"].toBool(), 10000);
            QCOMPARE(Bytes(Output), QByteArray::fromStdString(MakeDocumentTextSnapshot(Expected.toStdString(), Encoding, Bom).SerializedBytes()));
            // Edits after the restore are recorded as well, also once more after the save.
            if (!HotExit) {
                Insert(Restored, 0, "!");
                const auto Found = [&] {
                    const auto Records = Store.List(); if (!Records.HasValue()) return false;
                    for (const auto& Record : Records.Value()) if (Record.document_.id_ == DocumentId.toStdString()) {
                        const auto Text = Store.Restore(Record.snapshotPath_);
                        return Text.HasValue() && Text.Value().native_ && Text.Value().native_->Bytes() == ("!" + Expected).toStdString();
                    }
                    return false;
                };
                QTRY_VERIFY_WITH_TIMEOUT(Found(), 10000);
            }
        }
    }
    void largeTextClosesWithoutLeftovers()
    {
        SmallLimits Limits; QTemporaryDir Root; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Root.path()); const auto Reset = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        QVERIFY(Put(hc::settings::UnifiedConfig::FileName(Root.path()), ViewSettings(false, true)));
        const auto RecoveryRoot = Root.filePath("recovery"), Path = Root.filePath("large.txt"); const auto Content = Lines(200'000); QVERIFY(Put(Path, Content));
        DocumentWorkspaceWidget Widget(RecoveryRoot); Widget.show();
        QVERIFY(!Widget.Handle({{"action", "open"}, {"path", Path}}).contains("error")); QTRY_VERIFY_WITH_TIMEOUT(Opened(Widget), 10000);
        const auto DocumentId = Only(Widget)["documentId"].toString();
        Insert(Widget, 27, "one "); QTRY_COMPARE_WITH_TIMEOUT(Files(RecoveryRoot, "*.hcbase").size(), 1, 10000);
        // A save ends the records and keeps the base for the next edits, though the file now holds another text.
        QTRY_VERIFY(Widget.IsIdle()); QVERIFY(!Widget.Handle({{"action", "save"}, {"documentId", DocumentId}}).contains("error"));
        QTRY_VERIFY_WITH_TIMEOUT(Widget.IsIdle() && !Only(Widget)["dirty"].toBool() && Files(RecoveryRoot, "*.hcedits").isEmpty(), 10000);
        const auto Base = Files(RecoveryRoot, "*.hcbase"); QCOMPARE(Base.size(), 1);
        Insert(Widget, 27, "two "); QTRY_VERIFY_WITH_TIMEOUT(!Files(RecoveryRoot, "*.hcedits").isEmpty() && Widget.IsIdle(), 10000); QCOMPARE(Files(RecoveryRoot, "*.hcbase"), Base);
        DocumentRecoveryStore Store(RecoveryRoot); auto Expected = Content; Expected.insert(27, "two one ");
        QVERIFY(Store.Restore(Store.List().Value().front().snapshotPath_).Value().native_->Bytes() == Expected.toStdString());
        QVERIFY(!Widget.Handle({{"action", "close"}, {"documentId", DocumentId}, {"discard", true}}).contains("error"));
        QTRY_VERIFY_WITH_TIMEOUT(Widget.IsIdle() && Files(RecoveryRoot, "*.hc*").isEmpty(), 10000);
        QCOMPARE(Files(RecoveryRoot, "*.snapshot.json"), QStringList{});
    }
    void failingRecoveryIsShown()
    {
        SmallLimits Limits; RecoveryTextLimits::Current().retryFirstMs_ = 100; RecoveryTextLimits::Current().retryLastMs_ = 400;
        QTemporaryDir Root; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Root.path()); const auto Reset = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        QVERIFY(Put(hc::settings::UnifiedConfig::FileName(Root.path()), ViewSettings(false, true)));
        const auto RecoveryRoot = Root.filePath("recovery"), Path = Root.filePath("large.txt"); QVERIFY(Put(Path, Lines(200'000)));
        DocumentWorkspaceWidget Widget(RecoveryRoot); Widget.show();
        QVERIFY(!Widget.Handle({{"action", "open"}, {"path", Path}}).contains("error")); QTRY_VERIFY_WITH_TIMEOUT(Opened(Widget), 10000);
        // Every record fails while another process keeps the store locked.
        QLockFile Block(RecoveryRoot + "/index.lock"); QVERIFY(Block.tryLock());
        Insert(Widget, 0, "x"); QTRY_VERIFY_WITH_TIMEOUT(Only(Widget)["recoveryOff"].toBool(), 10000);
        // The document itself works on: no error, and it can be saved.
        QVERIFY(Only(Widget)["error"].toString().isEmpty()); QVERIFY(Only(Widget)["canSave"].toBool());
        const auto Shown = [&] {
            for (const auto* Label : Widget.findChildren<QLabel*>()) if (Label->text().contains(QString::fromUtf8("복구 꺼짐"))) return true;
            for (const auto* Button : Widget.findChildren<QAbstractButton*>()) if (Button->text().contains(QString::fromUtf8("복구 꺼짐"))) return true;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(Shown(), 5000);
        QTest::qWait(1500); QVERIFY(Only(Widget)["recoveryOff"].toBool()); QCOMPARE(Files(RecoveryRoot, "*.snapshot.json").size(), 0);
        Block.unlock();
        QTRY_VERIFY_WITH_TIMEOUT(!Only(Widget)["recoveryOff"].toBool() && Files(RecoveryRoot, "*.hcedits").size() == 1, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!Shown(), 5000);
    }
    // HC_LARGE_TEXT_TESTS=1: a text that no QString or QByteArray round trip could bring back, in a window.
    void largeTextPastTwoGiB()
    {
        if (!qEnvironmentVariableIntValue("HC_LARGE_TEXT_TESTS")) QSKIP("set HC_LARGE_TEXT_TESTS=1");
        QTemporaryDir Root; const auto Previous = qApp->property("documentViewsConfigDir");
        qApp->setProperty("documentViewsConfigDir", Root.path()); const auto Reset = qScopeGuard([&] { qApp->setProperty("documentViewsConfigDir", Previous); });
        QVERIFY(Put(hc::settings::UnifiedConfig::FileName(Root.path()), ViewSettings(true, false)));
        const auto RecoveryRoot = Root.filePath("recovery"), Path = Root.filePath("large.log"); DocumentRecoveryStore Store(RecoveryRoot);
        constexpr qint64 Boundary = 1LL << 31; QVERIFY(PutLog(Path, Boundary + (64 << 20)));
        const QByteArray Mark = "past the boundary"; const auto Window = Id(); std::size_t Length = 0; std::uint64_t Hash = 0;
        {
            LargeDocument Document; Document.path_ = Path; Document.input_ = ReadInput(Path); Document.text_ = Document.input_.textSnapshot_; Document.input_.loaded_.reset();
            QVERIFY(Document.text_); Document.Edit(Boundary + 1000, 0, Mark.toStdString()); Length = Document.text_->Size(); Hash = Document.text_->ContentHash();
            auto Record = Document.Record(); Record.text_->lineEnding_ = "LF"; Record.text_->anchor_ = Boundary + 1000; Record.text_->caret_ = Boundary + 1000 + Mark.size();
            const auto Stored = Store.Store(std::move(Record)); QVERIFY(Stored.HasValue()); QVERIFY(Store.CompleteText(Document.state_).HasValue());
            QVERIFY(Store.StoreSession(Window, {{"cleanShutdown", true}, {"documents", QJsonArray{Item(Stored.Value(), Path)}}}).HasValue());
        }
        QVERIFY(QFile::remove(Path));
        DocumentWorkspaceWidget Restored(RecoveryRoot); Restored.show(); QElapsedTimer Clock; Clock.start(); QVERIFY(Restored.RestoreHotExit(Window));
        QTRY_VERIFY_WITH_TIMEOUT(Restored.Snapshot()["documents"].toArray().size() == 1 && Opened(Restored), 60000);
        qInfo("window restored after %lld ms", static_cast<long long>(Clock.elapsed()));
        QVERIFY(Only(Restored)["dirty"].toBool()); QCOMPARE(Backend(Restored)->documentLength(), qint64(Length));
        QCOMPARE(Backend(Restored)->textRangeUtf8(Boundary + 1000, Boundary + 1000 + Mark.size()), Mark);
        QCOMPARE(Backend(Restored)->Send(SCI_GETANCHOR), Boundary + 1000); QCOMPARE(Backend(Restored)->Send(SCI_GETCURRENTPOS), Boundary + 1000 + Mark.size());
        QVERIFY(Backend(Restored)->CaptureTextSnapshot().ContentHash() == Hash);
    }
    // HC_LARGE_TEXT_TESTS=1: the cost of a record in a document of 1 GiB.
    void largeTextCost()
    {
        if (!qEnvironmentVariableIntValue("HC_LARGE_TEXT_TESTS")) QSKIP("set HC_LARGE_TEXT_TESTS=1");
        QTemporaryDir Temp; const auto Root = Temp.filePath("recovery"), Path = Temp.filePath("large.log"); DocumentRecoveryStore Store(Root);
        constexpr qint64 Size = 1LL << 30; QVERIFY(PutLog(Path, Size));
        const auto Private = [] { PROCESS_MEMORY_COUNTERS_EX Counters{}; GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&Counters), sizeof(Counters)); return qint64(Counters.PrivateUsage); };
        // Runs Work and returns its peak of additional private memory, sampled every millisecond.
        const auto Peak = [&](const std::function<void()>& Work) {
            const auto Before = Private(); std::atomic<qint64> Highest = Before; std::atomic<bool> Done = false;
            std::thread Sampler([&] { while (!Done) { Highest = std::max<qint64>(Highest, Private()); std::this_thread::sleep_for(std::chrono::milliseconds(1)); } });
            Work(); Done = true; Sampler.join(); return Highest - Before;
        };
        LargeDocument Document; Document.path_ = Path; Document.input_ = ReadInput(Path); Document.text_ = Document.input_.textSnapshot_;
        Document.input_.loaded_.reset(); QVERIFY(Document.text_); QVERIFY(Document.text_->Size() >= std::size_t(Size));
        const auto Report = [](const char* Name, qint64 Milliseconds, qint64 Memory, quint64 Written) {
            qInfo("%s: %lld ms, private +%.1f MiB, files %.1f KiB", Name, static_cast<long long>(Milliseconds), Memory / 1048576.0, Written / 1024.0);
        };
        const auto Sizes = [](const RecoverySnapshot& Record) { return Record.files_->editsBytes_ + quint64(QFileInfo(QString::fromStdString(Record.snapshotPath_)).size()) * 2; };
        QElapsedTimer Clock; std::optional<RecoverySnapshot> Stored;
        const auto Keep = [&] { auto Result = Store.Store(Document.Record()); if (Result.HasValue()) Stored = std::move(Result.Value()); };
        Document.Edit(Size / 2, 1, "x"); Clock.start(); auto Memory = Peak(Keep); QVERIFY(Stored); Report("first record", Clock.elapsed(), Memory, Sizes(*Stored));
        QVERIFY(Memory < 64 << 20); QVERIFY(Sizes(*Stored) < 1 << 20);
        bool Written = false; Clock.start(); Memory = Peak([&] { Written = Store.CompleteText(Document.state_).HasValue(); }); QVERIFY(Written);
        Report("base", Clock.elapsed(), Memory, quint64(QFileInfo(Root + "/" + Files(Root, "*.hcbase").first()).size())); QVERIFY(Memory < 64 << 20);
        Document.Edit(Size / 3, 1, "y"); Stored.reset(); Clock.start(); Memory = Peak(Keep); QVERIFY(Stored); Report("later record", Clock.elapsed(), Memory, Sizes(*Stored));
        QVERIFY(Memory < 64 << 20); QVERIFY(Sizes(*Stored) < 1 << 20);
        for (int Edit = 0; Edit < 1000; ++Edit) Document.Edit(std::size_t(Edit) * 1'000'000, 1, "z");
        Stored.reset(); Clock.start(); Memory = Peak(Keep); QVERIFY(Stored); Report("record of 1000 edits", Clock.elapsed(), Memory, Sizes(*Stored));
        QVERIFY(Memory < 64 << 20); QVERIFY(Sizes(*Stored) < 1 << 20);
        QVERIFY(QFile::remove(Path));
        hc::storage::Result<RecoverySnapshot> Restored = hc::storage::Error{};
        Clock.start(); Memory = Peak([&] { Restored = Store.Restore(Stored->snapshotPath_); }); QCOMPARE(Code(Restored), std::string("restored"));
        Report("restore", Clock.elapsed(), Memory, 0); QVERIFY(Memory < 256 << 20);
        QVERIFY(Restored.Value().native_->ContentHash() == Document.text_->ContentHash()); QCOMPARE(Restored.Value().native_->Size(), Document.text_->Size());
        std::size_t At = 0; bool Same = true;
        for (; Same && At < Document.text_->Size(); At += 64 << 20) {
            std::string Left, Right; Document.text_->ForEachRange(At, 64 << 20, [&](std::string_view Part) { Left += Part; });
            Restored.Value().native_->ForEachRange(At, 64 << 20, [&](std::string_view Part) { Right += Part; }); Same = Left == Right;
        }
        QVERIFY(Same);
    }
};

int main(int Argc, char** Argv)
{
    QApplication App(Argc, Argv); QTemporaryDir ViewConfig; App.setProperty("documentViewsConfigDir", ViewConfig.path());
    // offscreen 플랫폼은 COM을 준비하지 않는다. 다른 스레드가 COM을 끝내면 QFileSystemModel이 부르던 셸 DLL이 내려간다.
    const auto Com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto Leave = qScopeGuard([&] { if (SUCCEEDED(Com)) CoUninitialize(); });
    DocumentRecoveryTests Tests; return QTest::qExec(&Tests, Argc, Argv);
}
#include "tstDocumentRecovery.moc"
