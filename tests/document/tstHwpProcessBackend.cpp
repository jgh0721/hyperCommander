#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include "UniqueLibs/document/hwpProcessBackend.hpp"
#include <QtTest>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <QProcess>
#include <QApplication>
using namespace hc::document;
class ProcessLease final : public hc::storage::IMaterializedFileLease
{
public:
    std::string LocalPath() const override { return "fixture.hwp"; }
    hc::storage::EntrySnapshot Describe() const override { return {}; }
    std::size_t Depth() const override { return 0; }
};
// A real office file, so that admission and the input transfer run as in the product.
class DocumentLease final : public hc::storage::IMaterializedFileLease
{
public:
    explicit DocumentLease(QString Path) : path_(std::move(Path)) {}
    std::string LocalPath() const override { return path_.toUtf8().toStdString(); }
    hc::storage::EntrySnapshot Describe() const override { return {}; }
    std::size_t Depth() const override { return 0; }
private:
    QString path_;
};
class HwpProcessTests final : public QObject
{
    Q_OBJECT
private:
    // An approved runtime around the native fixture. Only such a runtime keeps an idle helper.
    WebProcessRuntime approved(QTemporaryDir& Directory, const QByteArray& Mode)
    {
        const auto Hash = [](const QByteArray& Bytes) { return QCryptographicHash::hash(Bytes, QCryptographicHash::Sha256).toHex(); };
        QFile Helper(QCoreApplication::applicationDirPath() + "/hc_web_process_fixture.exe");
        if(!Helper.open(QIODevice::ReadOnly)) return {};
        const QMap<QString, QByteArray> Files{{"HyperEditorWeb.exe", Helper.readAll()}, {"QtWebEngineProcess.exe", "none"},
            {"mode.txt", Mode}, {"Libs/bundle/asset-manifest.json", "{}"}};
        QJsonArray Entries;
        const auto Write = [&](const QString& Name, const QByteArray& Bytes) {
            QFile File(Directory.filePath(Name));
            return QDir().mkpath(QFileInfo(File).path()) && File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size();
        };
        for(auto At = Files.cbegin(); At != Files.cend(); ++At) {
            if(!Write(At.key(), At.value())) return {};
            Entries.append(QJsonObject{{"path", At.key()}, {"sha256", QString::fromLatin1(Hash(At.value()))}});
        }
        const auto Inventory = QJsonDocument(QJsonObject{{"schemaVersion", 1}, {"profile", "native-read-only"},
            {"sourceCommit", "d29161a12171a8dab4982089752b25414fd2bd4f"}, {"releaseEligible", true},
            {"assetManifestSha256", QString::fromLatin1(Hash(Files["Libs/bundle/asset-manifest.json"]))}, {"files", Entries}}).toJson();
        if(!Write("runtime-inventory.json", Inventory)) return {};
        WebProcessRuntime Runtime; Runtime.root_ = Directory.path(); Runtime.approvedInventorySha256_ = Hash(Inventory);
        return Runtime;
    }
    // An idle helper holds the runtime files: it ends before they are removed.
    struct RuntimeDirectory final : QTemporaryDir
    {
        ~RuntimeDirectory() { if(QTest::qWaitFor([] { return HwpProcessBackend::IsDrained(); }, 10000)) HwpProcessBackend::ReleaseLifecycle(); }
    };
    struct Opened
    {
        std::unique_ptr<HwpProcessBackend> backend_;
        std::shared_ptr<std::vector<HwpLoadResult>> loaded_ = std::make_shared<std::vector<HwpLoadResult>>();
        std::unique_ptr<QSignalSpy> stopped_;
        QString path_;
        bool Ready() const { return loaded_->size() == 1 && loaded_->front().HasValue(); }
        QString Error() const { return loaded_->size() != 1 || Ready() ? QString() : QString::fromStdString(loaded_->front().Failure().code_); }
    };
    Opened open(const WebProcessRuntime& Runtime, QTemporaryDir& Documents, const QString& Format,
        WebProcessLimits Limits = {0, 0, 5000})
    {
        static quint64 Serial = 0; ++Serial;
        Opened Out; Out.path_ = Documents.filePath(QString("%1.%2").arg(Serial).arg(Format));
        const auto Sample = QFINDTESTDATA("fixtures/office/sample." + Format);
        if(Sample.isEmpty() || !QFile::copy(Sample, Out.path_)) return {};
        QFile File(Out.path_); if(!File.open(QIODevice::ReadOnly)) return {};
        SourceIdentity Source; Source.lease_ = std::make_shared<DocumentLease>(Out.path_); Source.localPath_ = Source.lease_->LocalPath();
        Source.inputSha256_ = QCryptographicHash::hash(File.readAll(), QCryptographicHash::Sha256).toHex().toStdString();
        DocumentOperationTicket Ticket; Ticket.documentId_ = "document-" + std::to_string(Serial); Ticket.generation_ = 1; Ticket.token_ = Serial;
        Ticket.operation_ = DocumentOperation::Loading; Ticket.lease_ = Source.lease_;
        Out.backend_ = std::make_unique<HwpProcessBackend>(Runtime, Limits);
        connect(Out.backend_.get(), &HwpSdiBackend::Loaded, this,
            [Results = Out.loaded_](quint64, const DocumentOperationTicket&, const HwpLoadResult& Result) { Results->push_back(Result); });
        Out.stopped_ = std::make_unique<QSignalSpy>(Out.backend_.get(), &HwpSdiBackend::Stopped);
        Out.backend_->Load(Serial, Ticket, Source); Out.backend_->setProperty("binding", Serial);
        return Out;
    }
    void stop(const Opened& Document) { Document.backend_->Stop(Document.backend_->property("binding").toULongLong()); }
    static bool alive(quint32 Pid)
    {
        const auto Process = OpenProcess(SYNCHRONIZE, FALSE, Pid); if(!Process) return false;
        const bool Running = WaitForSingleObject(Process, 0) == WAIT_TIMEOUT; CloseHandle(Process); return Running;
    }
    // "start <engine>" and the received command types of one helper, without polling.
    static QStringList observed(const QTemporaryDir& Directory, quint32 Pid)
    {
        QFile File(Directory.filePath("observed.txt")); if(!File.open(QIODevice::ReadOnly)) return {};
        QStringList Out; const auto Prefix = QString::number(Pid) + ' ';
        for(const auto& Line : QString::fromLatin1(File.readAll()).split('\n'))
            if(Line.startsWith(Prefix) && !Line.endsWith("DocumentStatus") && !Line.endsWith("DocumentPrintPoll")) Out.append(Line.mid(Prefix.size()));
        return Out;
    }
    static QSet<QString> helpers(const QTemporaryDir& Directory)
    {
        QFile File(Directory.filePath("observed.txt")); if(!File.open(QIODevice::ReadOnly)) return {};
        QSet<QString> Out;
        for(const auto& Line : QString::fromLatin1(File.readAll()).split('\n', Qt::SkipEmptyParts)) Out.insert(Line.section(' ', 0, 0));
        return Out;
    }
    // Proxies belong to the parking thread, not this one: search every window of the process.
    HWND findProxy()
    {
        HWND Found = nullptr;
        EnumWindows([](HWND Window, LPARAM Context) -> BOOL {
            DWORD Pid = 0; GetWindowThreadProcessId(Window, &Pid);
            if(Pid != GetCurrentProcessId()) return TRUE;
            EnumChildWindows(Window, [](HWND Child, LPARAM Out) -> BOOL {
                if(GetPropW(Child, L"HyperCommander.RhwpProxyOwner")) {
                    *reinterpret_cast<HWND*>(Out) = Child; return FALSE;
                }
                return TRUE;
            }, Context);
            return *reinterpret_cast<HWND*>(Context) ? FALSE : TRUE;
        }, reinterpret_cast<LPARAM>(&Found));
        return Found;
    }
    WebProcessRuntime prepare(QTemporaryDir& Directory, const QByteArray& Mode = {})
    {
        WebProcessRuntime Runtime; Runtime.root_ = Directory.path();
        if(!QFile::copy(QCoreApplication::applicationDirPath()+"/hc_web_process_fixture.exe",
            Directory.filePath("HyperEditorWeb.exe"))) return {};
        QFile Config(Directory.filePath("mode.txt"));
        if(!Config.open(QIODevice::WriteOnly) || Config.write(Mode) != Mode.size()) return {};
        Config.close();
        for(const auto Name : {"HyperEditorWeb.exe", "mode.txt"}) {
            QFile File(Directory.filePath(Name)); if(!File.open(QIODevice::ReadOnly)) return {};
            Runtime.sha256_[Name] = QCryptographicHash::hash(File.readAll(), QCryptographicHash::Sha256).toHex();
        }
        return Runtime;
    }
    bool locked(const QTemporaryDir& Directory)
    {
        QFile File(Directory.filePath("mode.txt"));
        return !File.open(QIODevice::ReadWrite);
    }
    WebProcessLimits limits() { return {4, 512ULL*1024*1024, 1500}; }
private slots:
    void initTestCase()
    {
        qRegisterMetaType<DocumentOperationTicket>(); qRegisterMetaType<HwpLoadResult>();
    }
    void cleanup()
    {
        QTRY_VERIFY_WITH_TIMEOUT(HwpProcessBackend::IsDrained(), 10000);
        HwpProcessBackend::ReleaseLifecycle(); // Also ends an idle helper of the finished test.
    }
    void idleHelperServesTheNextDocument()
    {
        if(QGuiApplication::platformName() != QLatin1String("windows")) QSKIP("needs native window handles (QT_QPA_PLATFORM=windows)");
        QTemporaryDir Documents; RuntimeDirectory Directory; const auto Runtime = approved(Directory, "document"); QVERIFY(Runtime.approvedInventorySha256_);
        QCOMPARE(HwpProcessBackend::IdleHelper(), 0U); // Never started ahead of a document.
        auto First = open(Runtime, Documents, "docx"); QVERIFY(First.backend_);
        QTRY_VERIFY_WITH_TIMEOUT(!First.loaded_->empty(), 10000); QVERIFY2(First.Ready(), qPrintable(First.Error()));
        QCOMPARE(HwpProcessBackend::IdleHelper(), 0U);
        stop(First); QTRY_COMPARE_WITH_TIMEOUT(First.stopped_->count(), 1, 5000);
        const auto Pid = HwpProcessBackend::IdleHelper(); QVERIFY(Pid); QVERIFY(HwpProcessBackend::IsDrained());
        { QFile Closed(First.path_); QVERIFY2(Closed.open(QIODevice::ReadWrite), "a closed document stays locked"); }
        const auto Proxy = findProxy(); QVERIFY(Proxy); QVERIFY(!IsWindowVisible(Proxy));

        auto Second = open(Runtime, Documents, "xlsx"); QTRY_VERIFY_WITH_TIMEOUT(!Second.loaded_->empty(), 10000);
        QVERIFY2(Second.Ready(), qPrintable(Second.Error())); QCOMPARE(HwpProcessBackend::IdleHelper(), 0U);
        QCOMPARE(findProxy(), Proxy); QCOMPARE(GetParent(Proxy), reinterpret_cast<HWND>(Second.backend_->winId()));
        const QStringList Open{"InputBegin", "InputChunk", "InputCommit", "DocumentStart"};
        const auto Commands = observed(Directory, Pid).filter(QRegularExpression("^(start|Input|Document)"));
        QCOMPARE(Commands, QStringList{"start office"} + Open + QStringList{"DocumentRecycle office"} + Open);
        QCOMPARE(helpers(Directory).size(), 1);

        stop(Second); QTRY_COMPARE_WITH_TIMEOUT(Second.stopped_->count(), 1, 5000); QCOMPARE(HwpProcessBackend::IdleHelper(), Pid);
        HwpProcessBackend::DiscardIdleHelper(); QCOMPARE(HwpProcessBackend::IdleHelper(), 0U);
        QTRY_VERIFY_WITH_TIMEOUT(!alive(Pid), 5000); QTRY_VERIFY_WITH_TIMEOUT(!locked(Directory), 5000);
        QTRY_VERIFY(!IsWindow(Proxy));
    }
    void nextDocumentTakesTheHelperOfAClosingOne()
    {
        if(QGuiApplication::platformName() != QLatin1String("windows")) QSKIP("needs native window handles (QT_QPA_PLATFORM=windows)");
        QTemporaryDir Documents; RuntimeDirectory Directory; const auto Runtime = approved(Directory, "document");
        auto First = open(Runtime, Documents, "docx"); QTRY_VERIFY_WITH_TIMEOUT(!First.loaded_->empty(), 10000);
        stop(First); auto Second = open(Runtime, Documents, "pptx"); // Before the first one has stopped.
        QCOMPARE(First.stopped_->count(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!Second.loaded_->empty(), 10000); QVERIFY2(Second.Ready(), qPrintable(Second.Error()));
        QCOMPARE(First.stopped_->count(), 1); QCOMPARE(helpers(Directory).size(), 1);
        // A document that is still open keeps its own helper.
        auto Third = open(Runtime, Documents, "xlsx"); QTRY_VERIFY_WITH_TIMEOUT(!Third.loaded_->empty(), 10000);
        QVERIFY2(Third.Ready(), qPrintable(Third.Error())); QCOMPARE(helpers(Directory).size(), 2);
        // Two documents close together: one helper stays, the other one ends.
        stop(Second); stop(Third);
        QTRY_VERIFY_WITH_TIMEOUT(Second.stopped_->count() == 1 && Third.stopped_->count() == 1, 5000);
        const auto Idle = HwpProcessBackend::IdleHelper(); QVERIFY(Idle);
        for(const auto& Pid : helpers(Directory)) if(Pid.toUInt() != Idle) QTRY_VERIFY_WITH_TIMEOUT(!alive(Pid.toUInt()), 5000);
        QVERIFY(alive(Idle));
    }
    void cancelledDocumentLeavesItsStartedHelper()
    {
        if(QGuiApplication::platformName() != QLatin1String("windows")) QSKIP("needs native window handles (QT_QPA_PLATFORM=windows)");
        QTemporaryDir Documents; RuntimeDirectory Directory; const auto Runtime = approved(Directory, "document-hang");
        auto First = open(Runtime, Documents, "docx");
        QTRY_VERIFY_WITH_TIMEOUT(!helpers(Directory).isEmpty() && observed(Directory, helpers(Directory).values().first().toUInt()).contains("DocumentStart"), 10000);
        stop(First); QTRY_COMPARE_WITH_TIMEOUT(First.stopped_->count(), 1, 5000); QCOMPARE(First.loaded_->size(), 0u);
        QVERIFY(HwpProcessBackend::IdleHelper());
        QCOMPARE(observed(Directory, HwpProcessBackend::IdleHelper()).last(), "DocumentRecycle office");
        HwpProcessBackend::RequestShutdown(); QTRY_VERIFY_WITH_TIMEOUT(HwpProcessBackend::IsDrained(), 5000);
        QCOMPARE(HwpProcessBackend::IdleHelper(), 0U); QVERIFY(!locked(Directory));
    }
    void failedOrUnconfirmedHelperIsNotKept_data()
    {
        QTest::addColumn<QByteArray>("Mode");
        QTest::newRow("document failed") << QByteArray("document-fail");
        QTest::newRow("recycle refused") << QByteArray("document-no-recycle");
    }
    void failedOrUnconfirmedHelperIsNotKept()
    {
        if(QGuiApplication::platformName() != QLatin1String("windows")) QSKIP("needs native window handles (QT_QPA_PLATFORM=windows)");
        QFETCH(QByteArray, Mode);
        QTemporaryDir Documents; RuntimeDirectory Directory; const auto Runtime = approved(Directory, Mode);
        auto First = open(Runtime, Documents, "docx"); QTRY_VERIFY_WITH_TIMEOUT(!First.loaded_->empty(), 10000);
        QCOMPARE(First.Ready(), Mode != "document-fail");
        stop(First); QTRY_COMPARE_WITH_TIMEOUT(First.stopped_->count(), 1, 5000);
        QCOMPARE(HwpProcessBackend::IdleHelper(), 0U); QVERIFY(!locked(Directory));
        const auto Before = helpers(Directory);
        auto Second = open(Runtime, Documents, "docx"); QTRY_VERIFY_WITH_TIMEOUT(!Second.loaded_->empty(), 10000);
        QCOMPARE(helpers(Directory).size(), Before.size() + 1);
        stop(Second); QTRY_COMPARE_WITH_TIMEOUT(Second.stopped_->count(), 1, 5000);
    }
    void idleHelperThatEndsIsReplaced()
    {
        if(QGuiApplication::platformName() != QLatin1String("windows")) QSKIP("needs native window handles (QT_QPA_PLATFORM=windows)");
        QTemporaryDir Documents; RuntimeDirectory Directory; const auto Runtime = approved(Directory, "document-dies-idle");
        auto First = open(Runtime, Documents, "docx"); QTRY_VERIFY_WITH_TIMEOUT(!First.loaded_->empty(), 10000);
        stop(First); QTRY_COMPARE_WITH_TIMEOUT(First.stopped_->count(), 1, 5000); QVERIFY(HwpProcessBackend::IdleHelper());
        QTRY_COMPARE_WITH_TIMEOUT(HwpProcessBackend::IdleHelper(), 0U, 3000); QTRY_VERIFY_WITH_TIMEOUT(!locked(Directory), 5000);
        auto Second = open(Runtime, Documents, "docx"); QTRY_VERIFY_WITH_TIMEOUT(!Second.loaded_->empty(), 10000);
        QVERIFY2(Second.Ready(), qPrintable(Second.Error())); QCOMPARE(helpers(Directory).size(), 2);
        stop(Second); QTRY_COMPARE_WITH_TIMEOUT(Second.stopped_->count(), 1, 5000);
    }
    void limitedOrOtherRuntimeDoesNotShareAHelper()
    {
        if(QGuiApplication::platformName() != QLatin1String("windows")) QSKIP("needs native window handles (QT_QPA_PLATFORM=windows)");
        QTemporaryDir Documents; RuntimeDirectory Directory, Other; const auto Runtime = approved(Directory, "document"), Changed = approved(Other, "document");
        auto Limited = open(Runtime, Documents, "docx", {8, 2048ULL * 1024 * 1024, 5000}); // The limits of an editor.
        QTRY_VERIFY_WITH_TIMEOUT(!Limited.loaded_->empty(), 10000); QVERIFY2(Limited.Ready(), qPrintable(Limited.Error()));
        stop(Limited); QTRY_COMPARE_WITH_TIMEOUT(Limited.stopped_->count(), 1, 5000); QCOMPARE(HwpProcessBackend::IdleHelper(), 0U);
        auto First = open(Runtime, Documents, "docx"); QTRY_VERIFY_WITH_TIMEOUT(!First.loaded_->empty(), 10000);
        stop(First); QTRY_COMPARE_WITH_TIMEOUT(First.stopped_->count(), 1, 5000); const auto Pid = HwpProcessBackend::IdleHelper(); QVERIFY(Pid);
        auto Second = open(Changed, Documents, "docx"); QCOMPARE(HwpProcessBackend::IdleHelper(), 0U);
        QTRY_VERIFY_WITH_TIMEOUT(!Second.loaded_->empty(), 10000); QVERIFY2(Second.Ready(), qPrintable(Second.Error()));
        QCOMPARE(helpers(Other).size(), 1); QTRY_VERIFY_WITH_TIMEOUT(!alive(Pid), 5000);
        stop(Second); QTRY_COMPARE_WITH_TIMEOUT(Second.stopped_->count(), 1, 5000);
    }
    void applicationQuitWaitsForOrphanedOwner()
    {
        QTemporaryDir Directory; const auto Runtime = prepare(Directory, "hang-ready"); QVERIFY(!Runtime.sha256_.isEmpty());
        QProcess Probe;
        Probe.start(QCoreApplication::applicationFilePath(), {"--shutdown-probe", Directory.path()});
        QVERIFY(Probe.waitForStarted(5000)); QVERIFY(Probe.waitForFinished(15000));
        QCOMPARE(Probe.exitStatus(), QProcess::NormalExit); QCOMPARE(Probe.exitCode(), 0);
    }
    void bindingGenerationAndOwnerAreChecked()
    {
        QTemporaryDir Directory; const auto Runtime = prepare(Directory, "hang-ready");
        HwpProcessBackend A(Runtime, limits()), B(Runtime, limits());
        A.Load(30, {}, {}); B.Load(31, {}, {});
        const auto Old = A.NativeBinding(), Other = B.NativeBinding();
        QVERIFY(Old.owner_ && Old.generation_); QVERIFY(A.IsCurrentBinding(Old));
        QVERIFY(B.IsCurrentBinding(Other)); QVERIFY(!A.IsCurrentBinding(Other));
        A.InvalidateBinding(Other); QVERIFY(A.IsCurrentBinding(Old));
        A.InvalidateBinding(Old); QVERIFY(!A.IsCurrentBinding(Old));
        QVERIFY(A.NativeBinding().generation_ > Old.generation_);
        QVERIFY(B.IsCurrentBinding(Other)); B.InvalidateBinding(Other);
        QTRY_VERIFY_WITH_TIMEOUT(HwpProcessBackend::IsDrained(), 10000);
    }
    void nativeProxyParentChangeInvalidatesBinding()
    {
        QTemporaryDir Directory; const auto Runtime = prepare(Directory, "hang-ready");
        HwpProcessBackend Backend(Runtime, limits()); QWidget Other;
        Backend.Load(33, {}, {}); const auto Old = Backend.NativeBinding();
        const auto Proxy = findProxy(); QVERIFY(Proxy); QVERIFY(Backend.IsCurrentBinding(Old));
        // A GUI-owned proxy would join the starting helper's input queue with this thread's.
        QVERIFY(GetWindowThreadProcessId(Proxy, nullptr) != GetCurrentThreadId());
        QVERIFY(SetParent(Proxy, reinterpret_cast<HWND>(Other.winId())));
        QVERIFY(!Backend.IsCurrentBinding(Old));
        QTRY_VERIFY_WITH_TIMEOUT(HwpProcessBackend::IsDrained(), 10000);
        QVERIFY(!IsWindow(Proxy));
    }
    void widgetReparentInvalidatesBinding()
    {
        QTemporaryDir Directory; const auto Runtime = prepare(Directory, "hang-ready");
        QWidget NewParent; HwpProcessBackend Backend(Runtime, limits());
        Backend.Load(32, {}, {}); const auto Old = Backend.NativeBinding();
        QVERIFY(Backend.IsCurrentBinding(Old)); Backend.setParent(&NewParent);
        QVERIFY(!Backend.IsCurrentBinding(Old));
        QTRY_VERIFY_WITH_TIMEOUT(HwpProcessBackend::IsDrained(), 10000);
        Backend.setParent(nullptr);
    }
    void transportDoesNotCompleteDocument()
    {
        QTemporaryDir Directory; auto Runtime = prepare(Directory); QVERIFY(!Runtime.sha256_.isEmpty());
        auto Backend = std::make_unique<HwpProcessBackend>(Runtime, limits()); auto* Port = Backend.get();
        QSignalSpy Stopped(Port, &HwpSdiBackend::Stopped);
        HwpSdiWindow Window("cold", {}, std::move(Backend));
        QVERIFY(Window.Open()); QVERIFY(Window.IsBusy());
        QTRY_COMPARE_WITH_TIMEOUT(Stopped.count(), 1, 10000);
        QTRY_VERIFY(!Window.IsBusy()); QVERIFY(!Window.Capabilities().view_);
        QVERIFY(Window.Snapshot().error_.has_value());
        QCOMPARE(Window.Snapshot().error_->code_, std::string("web-owner-child-window"));
        QVERIFY(!locked(Directory));
        Window.RequestClose(); QTRY_COMPARE(Window.Snapshot().lifecycle_, DocumentLifecycle::Closed);
    }
    void cancellationWaitsForStartupRetirement()
    {
        QTemporaryDir Directory; auto Runtime = prepare(Directory, "hang-ready"); QVERIFY(!Runtime.sha256_.isEmpty());
        auto Backend = std::make_unique<HwpProcessBackend>(Runtime, limits()); auto* Port = Backend.get();
        QSignalSpy Stopped(Port, &HwpSdiBackend::Stopped);
        HwpSdiWindow Window("cancel", {}, std::move(Backend));
        int Ticks = 0; QTimer Heartbeat; Heartbeat.setInterval(5);
        connect(&Heartbeat, &QTimer::timeout, this, [&] { ++Ticks; }); Heartbeat.start();
        QVERIFY(Window.Open()); QTRY_VERIFY_WITH_TIMEOUT(locked(Directory), 1000);
        QElapsedTimer Elapsed; Elapsed.start(); Window.RequestClose();
        QVERIFY(Elapsed.elapsed() < 200); QVERIFY(Window.IsBusy()); QCOMPARE(Stopped.count(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(Window.Snapshot().lifecycle_, DocumentLifecycle::Closed, 10000);
        QCOMPARE(Stopped.count(), 1); QVERIFY(Ticks > 10); QVERIFY(!locked(Directory));
    }
    void widgetDeletionRetainsInputUntilRetired()
    {
        QTemporaryDir Directory; auto Runtime = prepare(Directory, "hang-ready"); QVERIFY(!Runtime.sha256_.isEmpty());
        auto Backend = std::make_unique<HwpProcessBackend>(Runtime, limits());
        auto Lease = std::make_shared<ProcessLease>(); std::weak_ptr<ProcessLease> Weak = Lease;
        DocumentOperationTicket Ticket; Ticket.lease_ = Lease;
        SourceIdentity Source; Source.lease_ = Lease;
        Backend->Load(7, Ticket, Source); Ticket.lease_.reset(); Source.lease_.reset(); Lease.reset();
        QTRY_VERIFY_WITH_TIMEOUT(locked(Directory), 1000);
        const auto Proxy = findProxy(); QVERIFY(Proxy);
        QElapsedTimer Elapsed; Elapsed.start(); Backend.reset();
        QVERIFY(Elapsed.elapsed() < 200); QVERIFY(!Weak.expired()); QVERIFY(IsWindow(Proxy));
        QTRY_VERIFY_WITH_TIMEOUT(Weak.expired(), 10000); QVERIFY(!locked(Directory)); QVERIFY(!IsWindow(Proxy));
    }
    void staleCancelAndStopAreIgnored()
    {
        QTemporaryDir Directory; auto Runtime = prepare(Directory); QVERIFY(!Runtime.sha256_.isEmpty());
        HwpProcessBackend Backend(Runtime, limits()); DocumentOperationTicket Ticket; Ticket.documentId_ = "live";
        QSignalSpy Loaded(&Backend, &HwpSdiBackend::Loaded), Cancelled(&Backend, &HwpSdiBackend::Cancelled);
        QSignalSpy Stopped(&Backend, &HwpSdiBackend::Stopped);
        Backend.Load(8, Ticket, {}); Backend.Cancel(9, Ticket); Backend.Stop(9);
        auto Stale = Ticket; Stale.documentId_ = "stale"; Backend.Cancel(8, Stale);
        QTRY_COMPARE_WITH_TIMEOUT(Stopped.count(), 1, 10000);
        QCOMPARE(Loaded.count(), 1); QCOMPARE(Cancelled.count(), 0);
    }
    void stopBeforeLoadIsQueued()
    {
        HwpProcessBackend Backend({}, limits()); QSignalSpy Stopped(&Backend, &HwpSdiBackend::Stopped);
        Backend.Stop(9); QCOMPARE(Stopped.count(), 0); Backend.Load(9, {}, {});
        QTRY_COMPARE(Stopped.count(), 1);
    }
    void directCompletionObserverCanDeleteBackend()
    {
        auto* Backend = new HwpProcessBackend({}, limits()); QPointer<HwpProcessBackend> Guard(Backend);
        connect(Backend, &HwpSdiBackend::Loaded, this, [Backend] { delete Backend; });
        Backend->Load(10, {}, {}); QTRY_VERIFY(Guard.isNull());
    }
};
int main(int Argc, char** Argv)
{
    QApplication App(Argc, Argv);
    const auto Args = App.arguments();
    if(Args.size() == 3 && Args[1] == "--shutdown-probe") {
        WebProcessRuntime Runtime; Runtime.root_ = Args[2];
        for(const auto Name : {"HyperEditorWeb.exe", "mode.txt"}) {
            QFile File(Runtime.root_ + '/' + Name); if(!File.open(QIODevice::ReadOnly)) return 2;
            Runtime.sha256_[Name] = QCryptographicHash::hash(File.readAll(), QCryptographicHash::Sha256).toHex();
        }
        auto Backend = std::make_unique<HwpProcessBackend>(Runtime, WebProcessLimits{4, 512ULL*1024*1024, 1500});
        auto Lease = std::make_shared<ProcessLease>(); std::weak_ptr<ProcessLease> Weak = Lease;
        SourceIdentity Source; Source.lease_ = Lease; Lease.reset();
        Backend->Load(99, {}, std::move(Source));
        QElapsedTimer Elapsed; Elapsed.start(); bool TimedOut = false, QuitIssued = false;
        QTimer Poll; Poll.setInterval(10);
        QObject::connect(&Poll, &QTimer::timeout, &App, [&] {
            QFile File(Runtime.root_ + "/mode.txt");
            if(!File.open(QIODevice::ReadWrite)) {
                Poll.stop();
                QTimer::singleShot(50, &App, [&] {
                    Backend.reset(); QuitIssued = true; QCoreApplication::quit();
                });
            }
        }); Poll.start();
        QTimer::singleShot(10000, &App, [&] { TimedOut = true; HwpProcessBackend::RequestShutdown(); App.quit(); });
        App.exec();
        return !TimedOut && QuitIssued && Elapsed.elapsed() >= 1000
            && HwpProcessBackend::IsDrained() && Weak.expired() ? 0 : 3;
    }
    HwpProcessTests Tests; return QTest::qExec(&Tests, Argc, Argv);
}
#include "tstHwpProcessBackend.moc"
