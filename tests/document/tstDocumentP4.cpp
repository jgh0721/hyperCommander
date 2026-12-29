#include <QtTest>
#include <QTemporaryDir>
#include <QCryptographicHash>
#include <QMenu>
#include <QTimer>
#include <QProcess>
#include <atomic>
#include <thread>
#include <future>
#include <QApplication>
#include <QScopeGuard>
#include <QImage>
#include <QDialog>
#include <QLineEdit>
#include <QVBoxLayout>
#include <qt_windows.h>
#include "../nativeTestInput.hpp"
#include "UniqueLibs/qtViewerHost.hpp"
#include "UniqueLibs/nativeMaterializer.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/document/documentOpenController.hpp"
#include "pluginHost/manifestFile.hpp"
#include "pluginHost/wlxDetectionSettings.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
using namespace hc::document;
using namespace hc::storage;
namespace {
HandlerDescriptor Handler(std::string Id, std::vector<std::string> Extensions = {"*"}, bool Edit = true) {
    HandlerDescriptor Result; Result.stableId_ = Id; Result.name_ = Id; Result.extensions_ = Extensions;
    Result.view_ = true; Result.edit_ = Edit; Result.editable_ = Edit; Result.available_ = true; Result.maxFiles_ = 16; return Result;
}
class Stream final : public IReadStream {
public:
    QByteArray bytes_ = "lease test"; size_t offset_ = 0;
    bool CanSeek() const override { return true; }
    Task<ReadChunk> Read(size_t Max, OperationContext) override { ReadChunk Chunk; const auto Count = std::min(Max, size_t(bytes_.size()) - offset_); auto* Start = reinterpret_cast<const std::byte*>(bytes_.constData()) + offset_; Chunk.bytes_.assign(Start, Start + Count); offset_ += Count; Chunk.eof_ = offset_ == size_t(bytes_.size()); return Ready<ReadChunk>(Chunk); }
    Task<Unit> Seek(uint64_t At, OperationContext) override { offset_ = std::min(At, uint64_t(bytes_.size())); return Ready<Unit>(Unit{}); }
};
class Content final : public IContentSource {
public:
    QByteArray bytes_ = "lease test";
    EntrySnapshot entry_; std::atomic<int> verifies_{0}; std::atomic<bool> release_{true}; bool changed_ = false;
    std::atomic<int> firstDeadlineMs_{0};
    std::atomic<int> opens_{0}; bool probeTimesOut_ = false;
    EntrySnapshot Describe() const override { return entry_; }
    Task<std::shared_ptr<IReadStream>> OpenRead(OperationContext) override { ++opens_; auto Result = std::make_shared<Stream>(); Result->bytes_ = bytes_; return Ready<std::shared_ptr<IReadStream>>(std::shared_ptr<IReadStream>(Result)); }
    Task<Unit> Verify(OperationContext Context) override {
        const auto Attempt = ++verifies_;
        if (probeTimesOut_ && Attempt == 1) {
            firstDeadlineMs_ = int(std::chrono::duration_cast<std::chrono::milliseconds>(Context.deadline_ - std::chrono::steady_clock::now()).count());
            return Ready<Unit>(Error{ErrorCategory::Unavailable, "deadline-exceeded"});
        }
        while (!release_) { if (auto Stop = Context.Check({"test"})) return Ready<Unit>(*Stop); std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
        return Ready<Unit>(changed_ ? Result<Unit>(Error{ErrorCategory::StaleRevision, "test-source-changed"}) : Result<Unit>(Unit{}));
    }
};
std::shared_ptr<Content> Source(const std::string& Name = "sample.txt") {
    auto Result = std::make_shared<Content>(); Result->entry_.name_ = Name; Result->entry_.locator_ = {LocatorKind::Local, "C:/sample.txt"}; return Result;
}
DocumentHandlerCatalog Catalog(std::vector<HandlerDescriptor> Handlers) {
    DocumentHandlerCatalog Result;
    for (auto Descriptor : Handlers) { Result.registry_.Register(Descriptor); DocumentHandlerTarget Target; Target.descriptor_ = Descriptor; Result.targets_.emplace(Descriptor.stableId_, Target); }
    return Result;
}
QMenu* Menu() { return qobject_cast<QMenu*>(QApplication::activePopupWidget()); }
}
class DocumentP4Tests final : public QObject {
    Q_OBJECT
private:
    bool wlxTarget(const QString& Directory, const QByteArray& Expression, DocumentHandlerTarget& Target, const QByteArray& Mode = "normal") {
        using namespace hc::plugins;
        if (!QDir().mkpath(Directory)) return false;
        PluginViewerOptions Options; const auto Root = QCoreApplication::applicationDirPath();
        Options.executable_ = Root + "/hc-plugin-host-x64.exe";
        Options.binaryPath_ = Directory + "/test.wlx64"; Options.manifestPath_ = Directory + "/plugin.json";
        Options.defaultIniPath_ = Directory + "/lsplugin.ini";
        const auto RealRoot = qEnvironmentVariable("HC_WLX_REAL_PLUGIN_ROOT");
        const auto PluginName = QFileInfo(Directory).fileName();
        const auto BinaryPath = RealRoot.isEmpty() ? Root + "/hc_wlx_sdk_fixture.wlx64"
            : QDir(RealRoot).filePath(PluginName + '/' + PluginName + ".wlx64");
        if (!QFile::copy(BinaryPath, Options.binaryPath_)) return false;
        QFile Binary(Options.binaryPath_); if (!Binary.open(QIODevice::ReadOnly)) return false;
        auto& Manifest = Options.approval_.reviewed_; Manifest.id_ = "hc.test.document-detection"; Manifest.version_ = "1.0";
        Manifest.binary_ = "test.wlx64"; Manifest.format_ = PluginFormat::Wlx; Manifest.extensions_ = {Extension::Viewer};
        Manifest.permissions_ = {Permission::ReadContent, Permission::UserInterface};
        Manifest.sha256_ = QCryptographicHash::hash(Binary.readAll(), QCryptographicHash::Sha256).toHex().toStdString();
        Options.approval_.approved_ = true; Options.approval_.granted_ = Manifest.permissions_;
        QFile File(Options.manifestPath_); if (!File.open(QIODevice::WriteOnly) || File.write(EncodeManifest(Manifest)) <= 0) return false;
        QFile Ini(Options.defaultIniPath_);
        if (!Ini.open(QIODevice::WriteOnly) || Ini.write("[fixture]\r\nvalue=123\r\nmode=" + Mode + "\r\nexpression=" + Expression + "\r\n") <= 0) return false;
        File.close(); Ini.close();
        if (!RealRoot.isEmpty()) {
            const auto Definition = std::async(std::launch::async, [&] { return ReadWlxDetection(Options); }).get();
            if (!Definition.HasValue()) return false;
            qInfo() << PluginName << "native detect:" << Definition.Value();
        }
        Target = BuildPluginViewerTarget(PluginName, Options, {}); return true;
    }
private slots:
    void undeclaredWlxUsesHiddenLoad() {
        QTemporaryDir Temp; hc::settings::Repository Settings(Temp.path()); DocumentHandlerTarget Accept, Reject;
        QVERIFY(wlxTarget(Temp.filePath("accept"), {}, Accept));
        QVERIFY(wlxTarget(Temp.filePath("reject"), {}, Reject, "reject"));
        auto Candidates = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath(), {Accept, Reject});
        auto Input = Source(); Input->entry_.size_ = Input->bytes_.size();
        DocumentOpenRequest Request{DocumentIntent::View, {{Input, {}}}, [] { return true; }};
        QWidget Parent; Parent.resize(640, 480); Parent.hide(); const auto HiddenParent = QString::number(Parent.winId(), 16);
        HandlerSelection Selection; Selection.names_ = {Input->entry_.name_};
        auto Future = std::async(std::launch::async, [&] { return ProbeDocumentHandlers(Candidates, Request, Selection, {}, HiddenParent); });
        while (Future.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) QTest::qWait(5);
        auto Probed = Future.get(); QVERIFY(Probed.HasValue()); QVERIFY(Parent.isHidden());
        QVERIFY(Probed.Value().handlerMatches_.at(Accept.descriptor_.stableId_)[0]);
        QVERIFY(!Probed.Value().handlerMatches_.at(Reject.descriptor_.stableId_)[0]);
        QCOMPARE(DocumentHandlerResolver::Resolve(Candidates.registry_, DocumentIntent::View, Probed.Value()).candidates_.size(), size_t(2));
    }
    void smbComicSkipsUnrestrictedWlxLoad() {
        QTemporaryDir Temp;
        hc::settings::Repository Settings(Temp.path());
        DocumentHandlerTarget Generic, Explicit, Declared;
        QVERIFY(wlxTarget(Temp.filePath("generic"), {}, Generic));
        QVERIFY(wlxTarget(Temp.filePath("explicit"), {}, Explicit));
        QVERIFY(wlxTarget(Temp.filePath("declared"), "EXT=\"CBZ\"", Declared));
        Explicit.descriptor_.extensions_ = {"zip"};
        auto Candidates = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath(), {Generic, Explicit, Declared});
        QVERIFY(Candidates.registry_.Find("builtin.hyperviewer")->available_);
        auto Input = Source("sample.ZIP");
        Input->entry_.locator_.kind_ = LocatorKind::Smb;
        Input->entry_.size_ = Input->bytes_.size();
        DocumentOpenRequest Request{DocumentIntent::View, {{Input, {}}}, [] { return true; }};
        QWidget Parent;
        const auto HiddenParent = QString::number(Parent.winId(), 16);
        const auto Probe = [&] {
            HandlerSelection Selection;
            Selection.names_ = {Input->entry_.name_};
            auto Future = std::async(std::launch::async, [&] {
                return ProbeDocumentHandlers(Candidates, Request, Selection, {}, HiddenParent);
            });
            while (Future.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) QTest::qWait(5);
            return Future.get();
        };
        auto Probed = Probe();
        QVERIFY(Probed.HasValue());
        QVERIFY(!Probed.Value().handlerMatches_.at(Generic.descriptor_.stableId_)[0]);
        QVERIFY(Probed.Value().handlerMatches_.at(Explicit.descriptor_.stableId_)[0]);
        QVERIFY(!Probed.Value().handlerMatches_.at(Declared.descriptor_.stableId_)[0]);
        QCOMPARE(Input->opens_.load(), 1);

        Input->entry_.name_ = "sample.cbz";
        Input->opens_ = 0;
        Probed = Probe();
        QVERIFY(Probed.HasValue());
        QVERIFY(!Probed.Value().handlerMatches_.at(Generic.descriptor_.stableId_)[0]);
        QVERIFY(!Probed.Value().handlerMatches_.at(Explicit.descriptor_.stableId_)[0]);
        QVERIFY(Probed.Value().handlerMatches_.at(Declared.descriptor_.stableId_)[0]);
        QCOMPARE(Input->opens_.load(), 0);
    }
    void smbComicUsesBuiltinAfterProbeTimeout() {
        QTemporaryDir Temp;
        hc::settings::Repository Settings(Temp.path());
        DocumentHandlerTarget Generic;
        QVERIFY(wlxTarget(Temp.filePath("generic"), {}, Generic));
        auto Candidates = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath(), {Generic});
        Candidates.preferBuiltinView_ = false;
        auto Input = Source("sample.cbz");
        Input->entry_.locator_.kind_ = LocatorKind::Smb;
        Input->entry_.size_ = Input->bytes_.size();
        Input->probeTimesOut_ = true;
        QWidget Window;
        std::string Selected;
        DocumentOpenController Controller(&Window, [&] { return Candidates; }, [&](const auto& Target, auto, auto Completion) {
            Selected = Target.descriptor_.stableId_;
            Completion(true, {});
            return true;
        });
        QSignalSpy Finished(&Controller, &DocumentOpenController::Finished);
        QTimer Guard;
        connect(&Guard, &QTimer::timeout, &Window, [] {
            if (Menu()) { QTest::qFail("unexpected handler menu after timeout", __FILE__, __LINE__); Menu()->close(); }
        });
        Guard.start(20);
        QVERIFY(Controller.Open(Controller.Capture({DocumentIntent::View, {{Input, {}}}, [] { return true; }})));
        QTRY_VERIFY_WITH_TIMEOUT(!Finished.isEmpty(), 10000);
        QVERIFY2(Finished.back()[1].toString() == "ready", qPrintable(Finished.back()[2].toString()));
        QCOMPARE(Selected, std::string("builtin.hyperviewer"));
        QVERIFY(Input->firstDeadlineMs_ > 5000 && Input->firstDeadlineMs_ <= 15000);
        QCOMPARE(Input->verifies_.load(), 2);
        QCOMPARE(Input->opens_.load(), 0);
    }
    void knownSmbComicEditSkipsViewOnlyWlx() {
        QTemporaryDir Temp;
        hc::settings::Repository Settings(Temp.path());
        DocumentHandlerTarget Generic;
        QVERIFY(wlxTarget(Temp.filePath("generic"), {}, Generic));
        auto Candidates = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath(), {Generic});
        auto& Editor = Candidates.targets_.at("builtin.hypereditor");
        Editor.productEditor_ = false;
        Editor.executable_ = QCoreApplication::applicationFilePath();
        Editor.arguments_ = "--p4-child \"" + Temp.filePath("argv.json") + "\" %FILE%";
        auto Input = Source("sample.zip");
        Input->entry_.locator_ = {LocatorKind::Smb, R"(\\server\share\sample.zip)"};
        Input->entry_.size_ = Input->bytes_.size();
        QWidget Window;
        DocumentOpenController Controller(&Window, [&] { return Candidates; }, {});
        QSignalSpy Finished(&Controller, &DocumentOpenController::Finished);
        QVERIFY(Controller.Open(Controller.Capture({DocumentIntent::Edit, {{Input, {}}}, [] { return true; }})));
        QTRY_VERIFY(!Finished.isEmpty());
        QVERIFY2(Finished.back()[1].toString() == "started", qPrintable(Finished.back()[2].toString()));
        QTRY_VERIFY(Controller.findChild<QProcess*>() == nullptr);
        QFile ChildArgs(Temp.filePath("argv.json"));
        QVERIFY(ChildArgs.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(ChildArgs.readAll()).array().last().toString(), QString::fromStdString(Input->entry_.locator_.root_));
        QCOMPARE(Input->verifies_.load(), 1);
        QCOMPARE(Input->opens_.load(), 0);
    }
    void wlxNativeDetectionBeforeSelection() {
        QTemporaryDir Temp; hc::settings::Repository Settings(Temp.path());
        DocumentHandlerTarget Pe, Sql;
        QVERIFY(wlxTarget(Temp.filePath("PEViewer"), "[0]=\"M\" & [1]=\"Z\"", Pe));
        QVERIFY(wlxTarget(Temp.filePath("SQLiteViewer"), "[0]=\"S\" & FIND(\"SQLite format 3\")", Sql));
        auto Candidates = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath(), {Pe, Sql});
        auto Input = Source("sqlite3-see-aes256-cryptoapi.c"); Input->bytes_ = "/* source */\n#define SQLITE_ONE 8\n#define SQLITE_TWO 2\n";
        Input->entry_.size_ = Input->bytes_.size(); Input->entry_.locator_.kind_ = LocatorKind::Archive;
        DocumentOpenRequest Request{DocumentIntent::View, {{Input, {}}}, [] { return true; }};
        const auto Detect = [&] {
            HandlerSelection Selection; Selection.names_ = {Input->entry_.name_};
            return std::async(std::launch::async, [&] { return ProbeDocumentHandlers(Candidates, Request, Selection, {}); }).get();
        };
        auto Probed = Detect(); QVERIFY(Probed.HasValue());
        QCOMPARE(DocumentHandlerResolver::Resolve(Candidates.registry_, DocumentIntent::View, Probed.Value()).candidates_,
            std::vector<std::string>{"builtin.hyperviewer"});
        Input->entry_.name_ = "database.unknown"; Input->bytes_ = QByteArray("SQLite format 3\0", 16); Input->entry_.size_ = Input->bytes_.size();
        Probed = Detect(); QVERIFY(Probed.HasValue());
        QCOMPARE(DocumentHandlerResolver::Resolve(Candidates.registry_, DocumentIntent::View, Probed.Value()).candidates_,
            std::vector<std::string>{Sql.descriptor_.stableId_});
        // The content decision belongs to the original name/revision, including virtual files.
        Input->entry_.name_ = "renamed.c"; Input->bytes_ = "MZ executable"; Input->entry_.size_ = Input->bytes_.size();
        Probed = Detect(); QVERIFY(Probed.HasValue());
        const auto Multiple = DocumentHandlerResolver::Resolve(Candidates.registry_, DocumentIntent::View, Probed.Value()).candidates_;
        QCOMPARE(Multiple.size(), size_t(2)); QVERIFY(std::find(Multiple.begin(), Multiple.end(), Pe.descriptor_.stableId_) != Multiple.end());
        Pe.plugin_.detectionOverride_ = "EXT=\"TXT\"";
        Candidates = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath(), {Pe, Sql});
        Probed = Detect(); QVERIFY(Probed.HasValue());
        QCOMPARE(DocumentHandlerResolver::Resolve(Candidates.registry_, DocumentIntent::View, Probed.Value()).candidates_, std::vector<std::string>{"builtin.hyperviewer"});
        Input->changed_ = true; QVERIFY(!Detect().HasValue());
    }
    void pluginMasksSurviveMixedSelections() {
        auto Candidates = Catalog({Handler("pe", {"exe"}), Handler("sql", {"db"})});
        HandlerSelection Selection; Selection.names_ = {"valid.exe", "invalid.exe", "valid.db"};
        Selection.handlerMatches_ = {{"pe", {true, false, false}}, {"sql", {false, false, true}}};
        const auto Mixed = DocumentHandlerResolver::Resolve(Candidates.registry_, DocumentIntent::View, Selection);
        QVERIFY(Mixed.candidates_.empty()); QCOMPARE(Mixed.groups_.size(), size_t(2));
        HandlerSelection Subset; Subset.names_ = {"valid.exe", "invalid.exe"}; Subset.handlerMatches_["pe"] = {true, false};
        QVERIFY(DocumentHandlerResolver::Resolve(Candidates.registry_, DocumentIntent::View, Subset).candidates_.empty());
        Subset.names_ = {"valid.exe"}; Subset.handlerMatches_["pe"] = {true};
        QCOMPARE(DocumentHandlerResolver::Resolve(Candidates.registry_, DocumentIntent::View, Subset).candidates_, std::vector<std::string>{"pe"});
    }
    void wlxSingleCandidateSkipsMenu() {
        QTemporaryDir Temp; hc::settings::Repository Settings(Temp.path()); DocumentHandlerTarget Pe, Sql;
        QVERIFY(wlxTarget(Temp.filePath("PEViewer"), "[0]=\"M\" & [1]=\"Z\"", Pe));
        QVERIFY(wlxTarget(Temp.filePath("SQLiteViewer"), "FIND(\"SQLite format 3\")", Sql));
        auto Candidates = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath(), {Pe, Sql});
        auto Input = Source("source.c"); Input->entry_.size_ = Input->bytes_.size();
        QWidget Window; std::string Selected;
        DocumentOpenController Controller(&Window, [&] { return Candidates; }, [&](const auto& Target, auto, auto Completion) {
            Selected = Target.descriptor_.stableId_; Completion(true, {}); return true;
        });
        QTimer Guard; Guard.setInterval(20); connect(&Guard, &QTimer::timeout, &Window, [] { if (Menu()) { QTest::qFail("unexpected handler menu", __FILE__, __LINE__); Menu()->close(); } }); Guard.start();
        QVERIFY(Controller.Open(Controller.Capture({DocumentIntent::View, {{Input, {}}}, [] { return true; }})));
        QTRY_COMPARE_WITH_TIMEOUT(Selected, std::string("builtin.hyperviewer"), 10000);
        QCOMPARE(Input->opens_.load(), 0);
        Guard.stop(); Selected.clear();
        Pe.plugin_.detectionOverride_ = "EXT=\"C\"";
        auto Plugins = Settings.Read(hc::settings::Section::Plugins).toObject();
        Plugins["preferBuiltinView"] = false;
        QVERIFY(Settings.Put(hc::settings::Section::Plugins, Plugins));
        Candidates = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath(), {Pe, Sql});
        bool MenuSeen = false;
        QTimer Choose; Choose.setInterval(20); connect(&Choose, &QTimer::timeout, &Window, [&] {
            auto* Popup = Menu(); if (!Popup || MenuSeen) return; MenuSeen = true;
            const auto Close = qScopeGuard([&] { if (Menu()) Menu()->close(); });
            QVERIFY(Popup->findChild<QAction*>("hc.document.handler." + QString::fromStdString(Pe.descriptor_.stableId_)));
            QVERIFY(!Popup->findChild<QAction*>("hc.document.handler." + QString::fromStdString(Sql.descriptor_.stableId_)));
            auto* Builtin = Popup->findChild<QAction*>("hc.document.handler.builtin.hyperviewer"); QVERIFY(Builtin);
            Popup->setActiveAction(Builtin); QTest::keyClick(Popup, Qt::Key_Return);
        }); Choose.start();
        QVERIFY(Controller.Open(Controller.Capture({DocumentIntent::View, {{Input, {}}}, [] { return true; }})));
        QTRY_VERIFY_WITH_TIMEOUT(MenuSeen, 10000);
        QTRY_COMPARE_WITH_TIMEOUT(Selected, std::string("builtin.hyperviewer"), 10000);
    }
    void builtinExclusionFallsThrough() {
        QTemporaryDir Temp; hc::settings::Repository Settings(Temp.path());
        const QJsonObject Rule{{"version", 1}, {"enabled", true}, {"mode", "excludeExtensions"}, {"extensions", QJsonArray{"PDF", "foo", "tar.gz"}}};
        auto Plugins = Settings.Read(hc::settings::Section::Plugins).toObject();
        Plugins["builtin"] = QJsonObject{{"builtin.hyperviewer", QJsonObject{{"application", Rule}}}, {"builtin.hypereditor", QJsonObject{{"application", Rule}}}};
        QVERIFY(Settings.Put(hc::settings::Section::Plugins, Plugins));
        hc::plugins::PluginViewerOptions Options; Options.binaryPath_ = QCoreApplication::applicationFilePath(); Options.executable_ = Options.binaryPath_; Options.approval_.approved_ = true;
        auto External = BuildPluginViewerTarget("external", Options, {"pdf", "foo"});
        auto Result = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath(), {External});
        QCOMPARE(DocumentHandlerResolver::Resolve(Result.registry_, DocumentIntent::View, {{"sample.PDF"}}, "builtin.hyperviewer").candidates_, std::vector<std::string>{External.descriptor_.stableId_});
        // Content-text fallback must not reintroduce an explicitly excluded type.
        QCOMPARE(DocumentHandlerResolver::Resolve(Result.registry_, DocumentIntent::View, {{"sample.foo"}, false, true, {true}}, "builtin.hyperviewer").candidates_, std::vector<std::string>{External.descriptor_.stableId_});
        QVERIFY(!DocumentHandlerResolver::Supports(*Result.registry_.Find("builtin.hypereditor"), DocumentIntent::Edit, {"a.tar.gz"}));
        QVERIFY(DocumentHandlerResolver::Supports(*Result.registry_.Find("builtin.hypereditor"), DocumentIntent::Edit, {"a.newformat"}));
        QVERIFY(DocumentHandlerResolver::Supports(*Result.registry_.Find("builtin.hyperviewer"), DocumentIntent::View, {"a.newformat"}, {true}));
        QVERIFY(DocumentHandlerResolver::Supports(*Result.registry_.Find("builtin.hyperviewer"), DocumentIntent::View, {"book.epub"}));
    }
    void candidatesAndMixedSelection() {
        DocumentHandlerRegistry Registry; QVERIFY(Registry.Register(Handler("text", {"*.TXT", "c?"}))); QVERIFY(!Registry.Register(Handler("text")));
        QVERIFY(Registry.Register(Handler("pdf", {"pdf"}))); QVERIFY(Registry.Register(Handler("all")));
        auto Resolved = DocumentHandlerResolver::Resolve(Registry, DocumentIntent::Edit, {{"one.TXT", "two.pdf"}}, "all");
        QCOMPARE(Resolved.candidates_, std::vector<std::string>{"all"});
        Resolved = DocumentHandlerResolver::Resolve(Registry, DocumentIntent::View, {{"one.txt"}}, "all");
        QCOMPARE(Resolved.candidates_, (std::vector<std::string>{"all", "text"}));
        DocumentHandlerRegistry Split; Split.Register(Handler("text", {"txt"})); Split.Register(Handler("pdf", {"pdf"}));
        auto Mixed = DocumentHandlerResolver::Resolve(Split, DocumentIntent::View, {{"a.txt", "b.pdf", "c.unknown"}});
        QVERIFY(Mixed.candidates_.empty()); QCOMPARE(Mixed.groups_.size(), size_t(3)); QCOMPARE(Mixed.groups_.at("unknown"), std::vector<size_t>{2});
        QCOMPARE(DocumentHandlerResolver::Resolve(Split, DocumentIntent::View, {{"folder"}, true}).reason_, std::string("document-directory"));
        QCOMPARE(DocumentHandlerResolver::Resolve(Split, DocumentIntent::View, {{"a.txt"}, false, false}).reason_, std::string("document-provider-unsupported"));
        auto ReadOnly = Handler("read-only", {"*"}, false); ReadOnly.edit_ = true; QVERIFY(!DocumentHandlerResolver::Supports(ReadOnly, DocumentIntent::Edit, {"a.txt"}));
    }
    void videoViewerFormatsAndPluginPreference() {
        using hc::settings::Section;
        QTemporaryDir Temp; QVERIFY(Temp.isValid());
        hc::settings::Repository Settings(Temp.path());
        hc::plugins::PluginViewerOptions Options;
        Options.binaryPath_ = Options.executable_ = QCoreApplication::applicationFilePath();
        Options.approval_.approved_ = true;
        const auto External = BuildPluginViewerTarget("video.wlx64", Options, {"mkv"});
        const auto Catalog = [&] { return BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath(), {External}); };
        const auto Default = Catalog();
        const auto* Builtin = Default.registry_.Find("builtin.hyperviewer");
        QVERIFY(Builtin);
        for (const auto* Name : {"clip.MP4", "clip.mkv", "clip.webm", "clip.ts", "clip.vob", "clip.rmvb"})
            QVERIFY(DocumentHandlerResolver::Supports(*Builtin, DocumentIntent::View, {Name}));

        auto Plugins = Settings.Read(Section::Plugins).toObject();
        const QJsonObject Rule{{"version", 1}, {"enabled", true}, {"mode", "excludeExtensions"}, {"extensions", QJsonArray{"MKV"}}};
        Plugins["builtin"] = QJsonObject{{"builtin.hyperviewer", QJsonObject{{"application", Rule}}}};
        QVERIFY(Settings.Put(Section::Plugins, Plugins));
        const auto Preferred = Catalog();
        QCOMPARE(DocumentHandlerResolver::Resolve(Preferred.registry_, DocumentIntent::View, {{"clip.mkv"}}, Preferred.defaultView_).candidates_,
            std::vector<std::string>{External.descriptor_.stableId_});

        auto General = Settings.Read(Section::General).toObject();
        auto Video = General["videoPlayer"].toObject();
        Video["extensions"] = "mkv,custom"; General["videoPlayer"] = Video;
        QVERIFY(Settings.Put(Section::General, General));
        const auto Custom = Catalog();
        Builtin = Custom.registry_.Find("builtin.hyperviewer");
        QVERIFY(Builtin);
        QVERIFY(!DocumentHandlerResolver::Supports(*Builtin, DocumentIntent::View, {"clip.mp4"}));
        QVERIFY(DocumentHandlerResolver::Supports(*Builtin, DocumentIntent::View, {"clip.CUSTOM"}));
        QVERIFY(DocumentHandlerResolver::Supports(*Builtin, DocumentIntent::View, {"source.ts"}));
    }
    void registeredViewerFormatsAndContentText() {
        QTemporaryDir Temp; QVERIFY(Temp.isValid()); hc::settings::Repository Settings(Temp.path());
        hc::plugins::PluginViewerOptions Options; Options.binaryPath_ = QCoreApplication::applicationFilePath();
        Options.executable_ = Options.binaryPath_; Options.approval_.approved_ = true;
        auto Target = BuildPluginViewerTarget("PEViewer.wlx64", Options, {"exe", "dll"});
        auto Catalog = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath(), {Target});
        auto Candidates = [&](const char* Name, DocumentIntent Intent) {
            return DocumentHandlerResolver::Resolve(Catalog.registry_, Intent, {{Name}}).candidates_;
        };
        QCOMPARE(Candidates("collage.png", DocumentIntent::View), std::vector<std::string>{"builtin.hyperviewer"});
        // Subtitle formats must resolve without the local-only content probe (SMB/archive inputs too).
        for (const auto* Name : {"subtitle.smi", "subtitle.srt", "subtitle.SMI", "subtitle.SRT"}) {
            QCOMPARE(Candidates(Name, DocumentIntent::View), std::vector<std::string>{"builtin.hyperviewer"});
            QCOMPARE(Candidates(Name, DocumentIntent::Edit), std::vector<std::string>{"builtin.hypereditor"});
        }
        QCOMPARE(DocumentHandlerResolver::Resolve(Catalog.registry_, DocumentIntent::View,
            {{"one.smi", "two.SRT"}}).candidates_, std::vector<std::string>{"builtin.hyperviewer"});
        QVERIFY(Candidates("setup.inf", DocumentIntent::View).empty());
        QCOMPARE(DocumentHandlerResolver::Resolve(Catalog.registry_, DocumentIntent::View,
            {{"setup.inf"}, false, true, {true}}).candidates_, std::vector<std::string>{"builtin.hyperviewer"});
        QCOMPARE(Candidates("setup.inf", DocumentIntent::Edit), std::vector<std::string>{"builtin.hypereditor"});
        // A self-extracting image book and an ordinary PE share the EXE suffix.
        // The viewer must retain the plugin when the archive reader declines.
        QCOMPARE(Candidates("tool.EXE", DocumentIntent::View),
            (std::vector<std::string>{"builtin.hyperviewer", Target.descriptor_.stableId_}));
        QCOMPARE(Candidates("tool.DLL", DocumentIntent::View), std::vector<std::string>{Target.descriptor_.stableId_});

        Options.applicationRule_ = QJsonObject{{"mode", "extensions"}, {"extensions", QJsonArray{"exe", "png"}}};
        Target = BuildPluginViewerTarget("PEViewer.wlx64", Options, {"exe", "dll"});
        QVERIFY(DocumentHandlerResolver::Supports(Target.descriptor_, DocumentIntent::View, {"tool.exe"}));
        QVERIFY(!DocumentHandlerResolver::Supports(Target.descriptor_, DocumentIntent::View, {"collage.png"}));
        QVERIFY(!DocumentHandlerResolver::Supports(Target.descriptor_, DocumentIntent::View, {"tool.dll"}));
    }
    void localInfUsesContentProbe_data() {
        QTest::addColumn<bool>("Smb");
        QTest::addColumn<QByteArray>("Sample");
        QTest::newRow("local") << false << QByteArray("plain text");
        QTest::newRow("smb-utf8") << true << QString("자막 내용").toUtf8();
        QTest::newRow("smb-cp949") << true << QByteArray::fromHex("c7d1b1db0d0a");
        QTest::newRow("smb-utf16") << true << QByteArray::fromHex("fffe5cd500ae0d000a00");
    }
    void localInfUsesContentProbe() {
        QFETCH(bool, Smb); QFETCH(QByteArray, Sample);
        QTemporaryDir Temp; QVERIFY(Temp.isValid());
        const auto Path = Temp.filePath("setup.inf");
        QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly));
        QVERIFY(File.write("[Version]\r\nSignature=\"$Windows NT$\"\r\n") > 0); File.close();
        hc::settings::Repository Settings(Temp.path());
        const auto Candidates = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath());
        auto Input = Source("setup.inf"); Input->entry_.locator_.root_ = Path.toStdString();
        Input->bytes_ = Sample;
        if (Smb) Input->entry_.locator_ = {LocatorKind::Smb, "//test-server/share/setup.inf"};
        QWidget Window; int Launches = 0; QString LaunchedId;
        DocumentOpenController Controller(&Window, [&] { return Candidates; },
            [&](const auto& Target, auto, auto Completion) {
                LaunchedId = QString::fromStdString(Target.descriptor_.stableId_);
                ++Launches; Completion(true, {}); return true;
            });
        QSignalSpy Finished(&Controller, &DocumentOpenController::Finished);
        QVERIFY(Controller.Open(Controller.Capture({DocumentIntent::View, {{Input, {}}}, [] { return true; }})));
        QTRY_COMPARE(Launches, 1);
        QCOMPARE(LaunchedId, QString("builtin.hyperviewer"));
        QCOMPARE(Finished.back()[1].toString(), QString("ready"));
    }
    void smbBinaryDoesNotUseTextFallback() {
        QTemporaryDir Temp; QVERIFY(Temp.isValid()); hc::settings::Repository Settings(Temp.path());
        hc::plugins::PluginViewerOptions Options; Options.binaryPath_ = QCoreApplication::applicationFilePath();
        Options.executable_ = Options.binaryPath_; Options.approval_.approved_ = true;
        const auto External = BuildPluginViewerTarget("binary", Options, {"*"});
        const auto Candidates = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath(), {External});
        auto Input = Source("binary.unknown"); Input->entry_.locator_ = {LocatorKind::Smb, "//test-server/share/binary.unknown"};
        Input->bytes_ = QByteArray::fromHex("000102030405");
        QWidget Window; std::string Selected;
        DocumentOpenController Controller(&Window, [&] { return Candidates; }, [&](const auto& Target, auto, auto Completion) {
            Selected = Target.descriptor_.stableId_; Completion(true, {}); return true;
        });
        QVERIFY(Controller.Open(Controller.Capture({DocumentIntent::View, {{Input, {}}}, [] { return true; }})));
        QTRY_COMPARE(Selected, External.descriptor_.stableId_);
    }
    void smbProbeCancellationPreventsLaunch() {
        QTemporaryDir Temp; hc::settings::Repository Settings(Temp.path());
        const auto Candidates = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath());
        auto Input = Source("setup.inf"); Input->entry_.locator_ = {LocatorKind::Smb, "//test-server/share/setup.inf"};
        QWidget Window; int Launches = 0;
        DocumentOpenController Controller(&Window, [&] { return Candidates; }, [&](const auto&, auto, auto) { ++Launches; return true; });
        QSignalSpy Finished(&Controller, &DocumentOpenController::Finished);
        const auto Token = Controller.Capture({DocumentIntent::View, {{Input, {}}}, [] { return true; }});
        QVERIFY(Controller.Open(Token)); Controller.Cancel(Token);
        QTRY_COMPARE(Finished.size(), 1); QCOMPARE(Finished.back()[1].toString(), QString("cancelled"));
        QCOMPARE(Launches, 0);
    }
    void migrationPreservesLegacyAndShortcutOverrides() {
        QTemporaryDir Temp; const QJsonArray Items{QJsonObject{{"name", "선택한 편집기"}, {"program", "C:/custom/editor.exe"}, {"arguments", "--line 4 \"%FILE%\""}, {"extensions", QJsonArray{"txt"}}, {"stableId", "duplicate"}},
            QJsonObject{{"name", "두 번째"}, {"program", "C:/missing/editor.exe"}, {"stableId", "duplicate"}}};
        auto Legacy = hc::settings::Defaults(); Legacy["editors"] = Items; Legacy["shortcuts"] = QJsonObject{{"F3", QJsonValue::Null}, {"Alt+V", "cm_List"}, {"F4", "hc.file.copy"}, {"Alt+E", "cm_ExternalEditorMenu"}};
        QFile File(Temp.filePath("settings.json")); QVERIFY(File.open(QIODevice::WriteOnly)); const auto Bytes = QJsonDocument(Legacy).toJson(); QCOMPARE(File.write(Bytes), Bytes.size()); File.close();
        hc::settings::Repository Settings(Temp.path()); QVERIFY(Settings.Error().isEmpty());
        const auto Migrated = Settings.Read(hc::settings::Section::Editors).toObject(); const auto Entries = Migrated["items"].toArray();
        QCOMPARE(Entries.size(), 2); QCOMPARE(Entries[0].toObject()["arguments"], Items[0].toObject()["arguments"]);
        QVERIFY(Entries[0].toObject()["stableId"] != Entries[1].toObject()["stableId"]);
        QCOMPARE(Settings.Object()["schemaVersion"].toInt(), 1);
        auto Expected = Legacy; hc::defaults::MigrateCommandSettings(Expected);
        QCOMPARE(Settings.Read(hc::settings::Section::Shortcuts), Expected["shortcuts"]);
        QFile Original(Temp.filePath("settings.json")); QVERIFY(Original.open(QIODevice::ReadOnly)); QCOMPARE(Original.readAll(), Bytes); Original.close();
        QVERIFY(Settings.Commit()); hc::settings::Repository Reload(Temp.path()); QCOMPARE(Reload.Object(), Settings.Object());
        QVERIFY(Reload.Put(hc::settings::Section::Editors, Items)); QCOMPARE(Reload.Read(hc::settings::Section::Editors), Migrated);
        const auto Keys = hc::ui::EffectiveShortcuts(Settings.Read(hc::settings::Section::General).toObject(), Legacy["shortcuts"].toObject());
        QVERIFY(!Keys.contains(QKeyCombination(Qt::Key_F3))); QCOMPARE(hc::ui::CommandId(Keys.value(QKeyCombination(Qt::Key_F4))), QString("hc.file.copy"));
        QCOMPARE(hc::ui::CommandId(Keys.value(QKeyCombination(Qt::AltModifier, Qt::Key_V))), QString("hc.viewer.open"));
        QCOMPARE(hc::ui::CommandId(Keys.value(QKeyCombination(Qt::AltModifier, Qt::Key_E))), QString("hc.file.edit"));
        const auto Defaults = hc::ui::EffectiveShortcuts({}, {}); QCOMPARE(hc::ui::CommandId(Defaults.value(QKeyCombination(Qt::Key_F3))), QString("hc.viewer.open")); QCOMPARE(hc::ui::CommandId(Defaults.value(QKeyCombination(Qt::Key_F4))), QString("hc.file.edit"));
    }
    void missingAndDuplicateApps() {
        QTemporaryDir Temp; hc::settings::Repository Settings(Temp.path());
        const auto Program = QCoreApplication::applicationFilePath();
        QVERIFY(Settings.Put(hc::settings::Section::Editors, QJsonArray{QJsonObject{{"name", "existing"}, {"program", Program}, {"extensions", QJsonArray{"txt"}}}, QJsonObject{{"name", "missing"}, {"program", Temp.filePath("missing.exe")}, {"extensions", QJsonArray{"txt"}}}}));
        const auto Result = BuildDocumentHandlerCatalog(Settings, Temp.path()); const auto Edit = DocumentHandlerResolver::Resolve(Result.registry_, DocumentIntent::Edit, {{"a.txt"}});
        QCOMPARE(Edit.candidates_.size(), size_t(1)); QVERIFY(Edit.candidates_[0].starts_with("external."));
        auto Config = Settings.Read(hc::settings::Section::Editors).toObject(); auto Child = Config["documentHandlers"].toObject(); Child["schemaVersion"] = 77; Config["documentHandlers"] = Child;
        QVERIFY(Settings.Put(hc::settings::Section::Editors, Config)); const auto Unknown = BuildDocumentHandlerCatalog(Settings, Temp.path());
        QCOMPARE(DocumentHandlerResolver::Resolve(Unknown.registry_, DocumentIntent::Edit, {{"a.txt"}}).candidates_, Edit.candidates_);
        QCOMPARE(Settings.Read(hc::settings::Section::Editors).toObject()["documentHandlers"].toObject(), Child);
    }
    void productRhwpEditorCatalog() {
        QTemporaryDir Temp; hc::settings::Repository Settings(Temp.path());
        const auto Result = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath());
        const auto At = Result.targets_.find("builtin.rhwp-editor");
        if (At == Result.targets_.end()) QSKIP("RHWP editor product package not configured");
        const auto& Target = At->second;
        QVERIFY(Target.rhwpEditor_); QVERIFY(Target.descriptor_.available_);
        QVERIFY(DocumentHandlerResolver::Supports(Target.descriptor_, DocumentIntent::Edit, {"a.HWP", "b.hwpx"}));
        QVERIFY(!DocumentHandlerResolver::Supports(Target.descriptor_, DocumentIntent::View, {"a.hwp"}));
        for (const auto* Name : {"a.hwp", "a.hwpx", "a.HWP", "a.HWPX"})
            QCOMPARE(DocumentHandlerResolver::Resolve(Result.registry_, DocumentIntent::Edit, {{Name}}).candidates_,
                std::vector<std::string>{"builtin.rhwp-editor"});
        QCOMPARE(DocumentOpenController::Arguments(Target.arguments_, {"C:/한글 문서.hwp"}),
            (QStringList{"--rhwp-edit", "--", QDir::toNativeSeparators("C:/한글 문서.hwp")}));
        const auto Generic = Result.registry_.Find("builtin.hypereditor"); QVERIFY(Generic);
        QVERIFY(!DocumentHandlerResolver::Supports(*Generic, DocumentIntent::Edit, {"a.HWP"}));
        QVERIFY(DocumentHandlerResolver::Supports(*Generic, DocumentIntent::Edit, {"source.unknown"}));
    }
    void productOfficeCatalog() {
        QTemporaryDir Temp;
        hc::settings::Repository Settings(Temp.path());
        const QDir Root(Temp.path());
        QVERIFY(Root.mkpath("Libs/Office"));
        for (const auto* Name : {"HyperEditor.exe", "HyperEditorWeb.exe", "runtime-inventory.json", "Libs/Office/index.html",
            "Libs/Office/office-engine.embed.js", "Libs/Office/editorAdapter.js", "Libs/Office/LICENSE.txt", "Libs/Office/THIRD_PARTY_LICENSES.txt"}) {
            QFile Asset(Root.filePath(Name));
            QVERIFY(Asset.open(QIODevice::WriteOnly));
        }
        const auto Incomplete = BuildDocumentHandlerCatalog(Settings, Root.absolutePath());
        const auto Missing = Incomplete.targets_.find("builtin.office-editor");
        if (Missing == Incomplete.targets_.end()) QSKIP("Document helper not configured");
        QVERIFY(!Missing->second.descriptor_.available_);
        QFile Adapter(Root.filePath("Libs/Office/office.js"));
        QVERIFY(Adapter.open(QIODevice::WriteOnly));
        Adapter.close();
        const auto Catalog = BuildDocumentHandlerCatalog(Settings, Root.absolutePath());
        const auto Office = Catalog.targets_.find("builtin.office-editor");
        QVERIFY(Office != Catalog.targets_.end());
        QVERIFY(Office->second.descriptor_.available_);
        const auto Generic = Catalog.registry_.Find("builtin.hypereditor");
        QVERIFY(Generic);
        for (const auto* Path : {"sheet.XLSX", "report.docx", "slides.Pptx"}) {
            QVERIFY(!DocumentHandlerResolver::Supports(*Generic, DocumentIntent::Edit, {Path}));
            QVERIFY(DocumentHandlerResolver::Supports(Office->second.descriptor_, DocumentIntent::Edit, {Path}));
        }
        QCOMPARE(Office->second.arguments_, QString("--office-edit -- %FILE%"));
    }
    void productRhwpViewOnlyCatalog() {
        QTemporaryDir Temp; hc::settings::Repository Settings(Temp.path());
        const auto Result = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath());
        const auto At = Result.targets_.find("builtin.hyperviewer");
        QVERIFY(At != Result.targets_.end());
        const auto& Target = At->second;
        QVERIFY(Target.descriptor_.available_);
        QVERIFY(DocumentHandlerResolver::Supports(Target.descriptor_, DocumentIntent::View, {"a.HWP", "b.hwpx"}));
        QVERIFY(!DocumentHandlerResolver::Supports(Target.descriptor_, DocumentIntent::Edit, {"a.hwp"}));
        QCOMPARE(Target.descriptor_.delivery_, FileDelivery::Workspace);
        QCOMPARE(Target.descriptor_.kind_, HandlerKind::Plugin);
        QVERIFY(!Result.targets_.contains("builtin.rhwp-viewer"));
        QVERIFY(DocumentHandlerResolver::Supports(Target.descriptor_,DocumentIntent::View,{"a.pdf","b.hwp","c.hwpx"}));
        for (const auto* Name : {"a.hwp", "a.hwpx", "a.HWP", "a.HWPX"})
            QCOMPARE(DocumentHandlerResolver::Resolve(Result.registry_, DocumentIntent::View, {{Name}}).candidates_,
                std::vector<std::string>{"builtin.hyperviewer"});
    }
    void zeroCandidatesAndCancelDoNoIo() {
        QWidget Window; auto Candidates = Catalog({}); int Launches = 0;
        DocumentOpenController Controller(&Window, [&] { return Candidates; }, [&](const auto&, auto, auto) { ++Launches; return true; }); QSignalSpy Finished(&Controller, &DocumentOpenController::Finished);
        auto Input = Source(); DocumentOpenRequest Request{DocumentIntent::View, {{Input, {}}}, [] { return true; }};
        QTimer::singleShot(30, [] { if (Menu()) Menu()->close(); }); auto Token = Controller.Capture(Request); QVERIFY(Controller.Open(Token)); QCOMPARE(Finished.back()[1].toString(), QString("cancelled")); QCOMPARE(Input->verifies_.load(), 0);
        Candidates = Catalog({Handler("a"), Handler("b")}); QTimer::singleShot(30, [] { if (Menu()) Menu()->close(); }); Token = Controller.Capture(Request); QVERIFY(Controller.Open(Token)); QCOMPARE(Input->verifies_.load(), 0); QCOMPARE(Launches, 0);
        Token = Controller.Capture(Request); Controller.Cancel(Token); QVERIFY(!Controller.Open(Token)); QVERIFY(!Controller.Open("untrusted-token"));
    }
    void singleAndMultipleMenuExecution() {
        QWidget Window; auto A = Handler("a"); A.kind_ = HandlerKind::Plugin; auto B = A; B.stableId_ = "b";
        Window.resize(640,480); Window.show(); QVERIFY(QTest::qWaitForWindowExposed(&Window));
        QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Window.winId())));
        auto Candidates = Catalog({A}); int Launches = 0; std::string Selected;
        DocumentOpenController Controller(&Window, [&] { return Candidates; }, [&](const auto& Target, auto Inputs, auto Completion) { ++Launches; Selected = Target.descriptor_.stableId_; QTimer::singleShot(0, &Window, [Completion] { Completion(true, {}); }); return Inputs.size() == 1; }); QSignalSpy Finished(&Controller, &DocumentOpenController::Finished);
        auto Input = Source(); DocumentOpenRequest Request{DocumentIntent::View, {{Input, {}}}, [] { return true; }};
        QVERIFY(Controller.Open(Controller.Capture(Request))); QTRY_COMPARE(Launches, 1); QTRY_COMPARE(Finished.back()[1].toString(), QString("ready"));
        for (auto Intent : {DocumentIntent::View, DocumentIntent::Edit}) {
            Candidates = Catalog({A, B}); Candidates.defaultView_ = "b"; Candidates.defaultEdit_ = "b"; Request.intent_ = Intent;
            QTimer::singleShot(30, [] {
                QPointer<QMenu> Popup = Menu(); QVERIFY(Popup);
                const auto Close = qScopeGuard([&] { if (Popup) Popup->close(); });
                auto* Action = Popup->findChild<QAction*>("hc.document.handler.b"); QVERIFY(Action);
                QCOMPARE(Popup->defaultAction(), Action);
                // Menu placement depends on the screen edge and current pointer.
                // Select the advertised default explicitly, then exercise Enter.
                QTest::mouseMove(Popup, Popup->actionGeometry(Action).center());
                QTRY_COMPARE(Popup->activeAction(), Action); QTest::keyClick(Popup, Qt::Key_Return);
            });
            QVERIFY(Controller.Open(Controller.Capture(Request))); QTRY_COMPARE(Selected, std::string("b")); Selected.clear();
        }
    }
    void staleSourceAndContextPreventLaunch() {
        QWidget Window; auto A = Handler("a"); A.kind_ = HandlerKind::Plugin; auto Candidates = Catalog({A}); int Launches = 0; bool Current = true;
        DocumentOpenController Controller(&Window, [&] { return Candidates; }, [&](const auto&, auto, auto) { ++Launches; return true; }); QSignalSpy Finished(&Controller, &DocumentOpenController::Finished);
        auto Input = Source(); Input->changed_ = true; DocumentOpenRequest Request{DocumentIntent::View, {{Input, {}}}, [&] { return Current; }};
        auto Token = Controller.Capture(Request); QVERIFY(Controller.Open(Token)); QTRY_COMPARE(Finished.size(), 1); QCOMPARE(Finished.back()[1].toString(), QString("failed")); QCOMPARE(Launches, 0);
        Input->changed_ = false; Input->release_ = false; Token = Controller.Capture(Request); QVERIFY(Controller.Open(Token)); QTRY_VERIFY(Input->verifies_ >= 2); Current = false; Input->release_ = true; QTRY_COMPARE(Finished.size(), 2); QCOMPARE(Finished.back()[1].toString(), QString("rejected")); QCOMPARE(Launches, 0);
        Current = true; Input->release_ = false; Token = Controller.Capture(Request); QVERIFY(Controller.Open(Token)); QTRY_VERIFY(Input->verifies_ >= 3); Candidates = Catalog({}); Input->release_ = true; QTRY_COMPARE(Finished.size(), 3); QCOMPARE(Finished.back()[2].toString(), QString("document-handler-changed")); QCOMPARE(Launches, 0);
    }
    void parentClosePreservesStandaloneSavePrompt() {
        QTemporaryDir Temp; hc::settings::Repository Settings(Temp.path()); const auto Path = Temp.filePath("dirty.txt");
        { QFile File(Path); QVERIFY(File.open(QIODevice::WriteOnly)); QCOMPARE(File.write("original"), qint64(8)); }
        auto Reader = MakeNativeReadProvider(LocatorKind::Local); auto Entry = Reader->Resolve({LocatorKind::Local, Path.toStdString()}, {}).get(); QVERIFY(Entry.HasValue());
        QWidget Main; Main.show(); QVERIFY(QTest::qWaitForWindowExposed(&Main)); QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Main.winId())));
        QtViewerHost Host(&Main, [] { return MakeNativeMaterializer(QDir::tempPath().toStdString()); });
        const auto Drain = qScopeGuard([&] { Host.CloseAll(); while (!Host.IsIdle()) QTest::qWait(10); });
        auto Options = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath()).targets_.at("builtin.hyperviewer").plugin_;
        Options.limits_.heartbeatMs_ = 200;
        bool Ready = false; auto* Window = Host.OpenPlugin(Options, {{std::make_shared<ProviderContentSource>(Reader, Entry.Value()), {}}}, "Dirty F3", [&](bool Ok, const QString&) { Ready = Ok; });
        QVERIFY(Window); QTRY_VERIFY_WITH_TIMEOUT(Ready, 20000); auto* Surface = Window->findChild<QtPluginViewerSurface*>(); QVERIFY(Surface);
        const auto Pid = Surface->Details().host_.processId_; const auto Id = Surface->Details().documentState_["activeDocumentId"].toString(); QVERIFY(!Id.isEmpty());
        const auto Edit = Surface->SendDocument({{"action", "replaceText"}, {"documentId", Id}, {"text", "changed"}}); QVERIFY(Edit.HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(Surface->Details().commandSequence_ >= Edit.Value(), 3000);
        QVERIFY(!Main.close()); QVERIFY(Main.isVisible());
        HWND Dialog = nullptr;
        const auto Find = [&] {
            struct DialogSearch { DWORD pid_; HWND window_ = nullptr; } Search{Pid};
            EnumWindows([](HWND Candidate, LPARAM Param) -> BOOL {
                auto& Value = *reinterpret_cast<DialogSearch*>(Param); DWORD Owner = 0; GetWindowThreadProcessId(Candidate, &Owner);
                wchar_t Title[128]{}; GetWindowTextW(Candidate, Title, 128);
                if (Owner == Value.pid_ && IsWindowVisible(Candidate) && QString::fromWCharArray(Title) == QString::fromUtf8("변경 내용 저장")) { Value.window_ = Candidate; return FALSE; }
                return TRUE;
            }, reinterpret_cast<LPARAM>(&Search));
            Dialog = Search.window_; return Dialog != nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(Find(), 3000); QTest::qWait(1200);
        QVERIFY(IsWindowVisible(Dialog)); QVERIFY(Surface->Details().host_.running_); QVERIFY(!Surface->Details().host_.failure_);
        QVERIFY(PostMessageW(Dialog, WM_CLOSE, 0, 0)); // Cancel the save decision.
        QTRY_VERIFY_WITH_TIMEOUT(!IsWindow(Dialog) || !IsWindowVisible(Dialog), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(Surface->Details().commandSequence_ > Edit.Value(), 3000);
        QVERIFY(!Surface->Details().documentState_["closeRequested"].toBool());
        QVERIFY(Surface->Details().documentState_["documents"].toArray()[0].toObject()["dirty"].toBool());
        { QFile File(Path); QVERIFY(File.open(QIODevice::ReadOnly)); QCOMPARE(File.readAll(), QByteArray("original")); }
        const auto Save = Surface->SendDocument({{"action", "save"}, {"documentId", Id}}); QVERIFY(Save.HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(Surface->Details().commandSequence_ >= Save.Value(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(!Surface->Details().documentState_["documents"].toArray()[0].toObject()["dirty"].toBool(), 3000);
        QVERIFY(!Main.close()); QTRY_VERIFY_WITH_TIMEOUT(Host.IsIdle(), 5000);
        QVERIFY(Main.close()); { QFile File(Path); QVERIFY(File.open(QIODevice::ReadOnly)); QCOMPARE(File.readAll(), QByteArray("changed")); }
    }
    void preparedViewerAdoption() {
        QTemporaryDir Config;
        const auto PreviousConfig=qApp->property("documentViewsConfigDir");
        const auto PreviousEnvironment=qgetenv("HC_DOCUMENT_CONFIG_DIR");
        qApp->setProperty("documentViewsConfigDir",Config.path());qputenv("HC_DOCUMENT_CONFIG_DIR",Config.path().toUtf8());
        const auto RestoreConfig=qScopeGuard([&]{qApp->setProperty("documentViewsConfigDir",PreviousConfig);qputenv("HC_DOCUMENT_CONFIG_DIR",PreviousEnvironment);});
        QTemporaryDir Temp;hc::settings::Repository Settings(Temp.path());
        const auto RealFile=qEnvironmentVariable("HC_F3_INPUT_FILE");
        const auto Path=RealFile.isEmpty()?Temp.filePath("tiny.txt"):RealFile;
        QFile File(Path);
        if(RealFile.isEmpty()){QVERIFY(File.open(QIODevice::WriteOnly));File.write(QByteArray(369,'x'));File.close();}
        auto Provider=MakeNativeReadProvider(LocatorKind::Local);auto Entry=Provider->Resolve({LocatorKind::Local,Path.toStdString()},{}).get();QVERIFY(Entry.HasValue());
        auto Source=std::make_shared<ProviderContentSource>(Provider,Entry.Value());
        QWidget Main; QVBoxLayout Layout(&Main); QLineEdit Input; Layout.addWidget(&Input);
        Main.show(); Input.setFocus(); QVERIFY(QTest::qWaitForWindowActive(&Main));
        std::atomic<int> Materializations{0};
        QtViewerHost Host(&Main,[&]{++Materializations;return MakeNativeMaterializer(QDir::tempPath().toStdString());});
        auto Drain=qScopeGuard([&]{Host.CloseAll();while(!Host.IsIdle())QTest::qWait(10);});
        const auto Options=BuildDocumentHandlerCatalog(Settings,QCoreApplication::applicationDirPath()).targets_.at("builtin.hyperviewer").plugin_;
        SetActiveWindow(reinterpret_cast<HWND>(Main.winId()));const auto Active=GetActiveWindow();Host.PreparePlugin(Options);
        auto* Prepared=Main.findChild<QDialog*>("hc.document.prepared");QVERIFY(Prepared);QVERIFY(Prepared->isHidden());
        auto* Surface=Prepared->findChild<QtPluginViewerSurface*>();QVERIFY(Surface);
        QTRY_VERIFY_WITH_TIMEOUT(Surface->IsReady(),15000);QVERIFY(Prepared->isHidden());QVERIFY(GetActiveWindow()==Active||!GetActiveWindow());
        const auto Pid=Surface->Details().host_.processId_;
        QCOMPARE(Materializations.load(),0);
        QVERIFY(Surface->Details().documentChannel_);
        QVERIFY(Surface->Details().documentState_["documents"].toArray().isEmpty());
        QVERIFY(Surface->Snapshot().source_.name_.empty());
        QCOMPARE(Surface->Snapshot().bytesRead_,std::uint64_t(0));
        const auto RecentPath=qApp->property("documentViewsConfigDir").toString()+"/recent-documents.json";
        QVERIFY(!QFileInfo::exists(RecentPath));
        QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Main.winId()))); Input.setFocus();
        bool Completed=false;QElapsedTimer Timer;Timer.start();
        auto* Opened=Host.OpenPlugin(Options,{{Source,{}}},"Prepared F3",[&](bool Ok,const QString&){Completed=Ok;});
        QCOMPARE(Opened,Prepared);QTRY_VERIFY_WITH_TIMEOUT(Completed,30000);
        qInfo()<<"prepared F3 ready ms"<<Timer.elapsed();QCOMPARE(Surface->Details().host_.processId_,Pid);
        QCOMPARE(Surface->Details().documentState_["documents"].toArray().size(),1);
        QCOMPARE(Surface->Snapshot().source_.name_,Entry.Value().name_);
        const auto Loaded=Surface->Details().documentState_["documents"].toArray()[0].toObject();
        QVERIFY(!Loaded["sourceToken"].toString().isEmpty());QVERIFY(!Loaded["view"].toObject()["readOnly"].toBool());
        if(!RealFile.isEmpty()) {
            QCOMPARE(Loaded["view"].toObject()["viewId"].toString(),QString("image"));
            QTRY_VERIFY_WITH_TIMEOUT(!Surface->Details().documentState_["documents"].toArray()[0].toObject()["view"].toObject()["rendering"].toBool(),30000);
            QVERIFY(Surface->Details().documentState_["documents"].toArray()[0].toObject()["view"].toObject()["renderError"].toString().isEmpty());
        }
        QTRY_VERIFY_WITH_TIMEOUT(Main.findChild<QDialog*>("hc.document.prepared")!=nullptr,5000);
        if(qEnvironmentVariableIsSet("HC_F3_INTERACTIVE_TEST")) {
            // Orca enumerates unowned top-level windows. Preserve this fixture's
            // root HWND and complete embedded hierarchy while exposing its shell.
            SetWindowLongPtrW(reinterpret_cast<HWND>(Opened->winId()),GWLP_HWNDPARENT,0);
            QFile Evidence(qEnvironmentVariable("HC_F3_INTERACTIVE_TEST"));QVERIFY(Evidence.open(QIODevice::WriteOnly));
            Evidence.write(QJsonDocument(QJsonObject{{"windowId",qint64(Opened->winId())},{"pid",QCoreApplication::applicationPid()},{"file",Path}}).toJson());Evidence.close();
            QTRY_VERIFY_WITH_TIMEOUT(Surface->Details().documentState_["documents"].toArray()[0].toObject()["dirty"].toBool(),90000);
            const auto Id=Surface->Details().documentState_["activeDocumentId"].toString();auto Save=Surface->SendDocument({{"action","save"},{"documentId",Id}});QVERIFY(Save.HasValue());
            QTRY_VERIFY_WITH_TIMEOUT(Surface->Details().commandSequence_>=Save.Value(),5000);
            QTRY_VERIFY_WITH_TIMEOUT(!Surface->Details().documentState_["documents"].toArray()[0].toObject()["dirty"].toBool(),5000);
            QVERIFY(File.open(QIODevice::ReadOnly));auto Saved=File.readAll();File.close();QVERIFY(Saved.contains('z')||Saved.contains('Z'));
            QVERIFY(Evidence.open(QIODevice::WriteOnly));Evidence.write(QJsonDocument(QJsonObject{{"keyboardAndSave",true},{"bytes",Saved.size()}}).toJson());Evidence.close();
        }
        QPointer<QDialog> Closing=Opened;
        const auto ViewerWindow = VisibleTestProcessWindow(static_cast<DWORD>(Pid)); QVERIFY(ViewerWindow);
        QVERIFY(ActivateTestWindow(ViewerWindow));
        QVERIFY(Surface->SendDocument({{"action", "focus"}}).HasValue());
        const auto ViewerThread = GetWindowThreadProcessId(ViewerWindow, nullptr);
        const auto HasViewerFocus = [&] {
            GUITHREADINFO Info{sizeof(Info)};
            return GetGUIThreadInfo(ViewerThread, &Info) && GetForegroundWindow() == ViewerWindow
                && (Info.hwndFocus == ViewerWindow || IsChild(ViewerWindow, Info.hwndFocus));
        };
        QTRY_VERIFY(HasViewerFocus());
        INPUT Escape[2]{}; Escape[0].type = Escape[1].type = INPUT_KEYBOARD;
        Escape[0].ki.wVk = Escape[1].ki.wVk = VK_ESCAPE; Escape[1].ki.dwFlags = KEYEVENTF_KEYUP;
        QCOMPARE(SendInput(2, Escape, sizeof(INPUT)), UINT(2));
        // ESC either disposes the viewer or keeps it hidden as the next warm viewer.
        QTRY_VERIFY_WITH_TIMEOUT(Closing.isNull()||(Closing->isHidden()&&Closing->objectName()=="hc.document.prepared"),10000);
        QTRY_COMPARE(GetForegroundWindow(),reinterpret_cast<HWND>(Main.winId()));
        QTRY_VERIFY(Input.hasFocus());
        // Alien Qt widgets receive native keys through their existing ancestor HWND.
        // Calling winId() here would create a new HWND after focus was restored.
        QTRY_COMPARE(GetFocus(),reinterpret_cast<HWND>(Input.effectiveWinId()));
        for(const auto Character:QString("returned")) {
            INPUT Keys[2]{};for(auto& Key:Keys){Key.type=INPUT_KEYBOARD;Key.ki.wScan=Character.unicode();Key.ki.dwFlags=KEYEVENTF_UNICODE;}
            Keys[1].ki.dwFlags|=KEYEVENTF_KEYUP;QCOMPARE(SendInput(2,Keys,sizeof(INPUT)),UINT(2));
        }
        QTRY_COMPARE(Input.text(),QString("returned"));
        // A background close must leave the user's newly activated window alone.
        Completed = false;
        QPointer<QDialog> Background = Host.OpenPlugin(Options, {{Source,{}}}, "Background F3", [&](bool Ok,const QString&){Completed=Ok;});
        QVERIFY(Background); QTRY_VERIFY_WITH_TIMEOUT(Completed,30000);
        auto* BackgroundSurface = Background->findChild<QtPluginViewerSurface*>(); QVERIFY(BackgroundSurface);
        QProcess Other; Other.start(QCoreApplication::applicationFilePath(), {"--p4-focus-sentinel"});
        const auto StopOther = qScopeGuard([&] { Other.kill(); Other.waitForFinished(); });
        QVERIFY(Other.waitForStarted()); HWND OtherWindow = nullptr;
        QTRY_VERIFY((OtherWindow = VisibleTestProcessWindow(DWORD(Other.processId()))) != nullptr);
        QVERIFY(ActivateTestWindow(OtherWindow));
        QVERIFY(BackgroundSurface->SendDocument({{"action","escape"}}).HasValue());
        QTRY_VERIFY_WITH_TIMEOUT(Background.isNull() || (Background->isHidden() && Background->objectName()=="hc.document.prepared"),10000);
        QTest::qWait(150); QCOMPARE(GetForegroundWindow(),OtherWindow);
        Host.CloseAll();QTRY_VERIFY_WITH_TIMEOUT(Host.IsIdle(),15000);
    }
    void closedViewerBecomesWarm() {
        QTemporaryDir Temp;hc::settings::Repository Settings(Temp.path());
        auto Provider=MakeNativeReadProvider(LocatorKind::Local);
        const auto Input=[&](const QString& Name) {
            QFile File(Temp.filePath(Name));(void)File.open(QIODevice::WriteOnly);File.write(Name.toUtf8());File.close();
            auto Entry=Provider->Resolve({LocatorKind::Local,Temp.filePath(Name).toStdString()},{}).get();
            return std::vector<hc::plugins::HostedViewerSession::DocumentInput>{{std::make_shared<ProviderContentSource>(Provider,Entry.Value()),{}}};
        };
        QWidget Main;Main.show();QVERIFY(QTest::qWaitForWindowExposed(&Main));
        QtViewerHost Host(&Main,[]{return MakeNativeMaterializer(QDir::tempPath().toStdString());});
        auto Drain=qScopeGuard([&]{Host.CloseAll();while(!Host.IsIdle())QTest::qWait(10);});
        const auto Options=BuildDocumentHandlerCatalog(Settings,QCoreApplication::applicationDirPath()).targets_.at("builtin.hyperviewer").plugin_;
        Host.PreparePlugin(Options);
        auto* Warm=Main.findChild<QDialog*>("hc.document.prepared");QVERIFY(Warm);
        auto* Surface=Warm->findChild<QtPluginViewerSurface*>();QVERIFY(Surface);
        QVERIFY(!Surface->IsReady()); // F3 may arrive before initialization finishes.
        const auto Open=[&](const QString& Name) {
            bool Done=false,Ok=false;QString Error;QElapsedTimer Timer;Timer.start();
            auto* Window=Host.OpenPlugin(Options,Input(Name),Name,[&](bool Result,const QString& Code){Done=true;Ok=Result;Error=Code;});
            [&]{QTRY_VERIFY_WITH_TIMEOUT(Done,30000);}();
            qInfo()<<Name<<"ready ms"<<Timer.elapsed()<<Error;
            return Ok?Window:nullptr;
        };
        const auto Escape=[&](QDialog* Window) {
            QPointer<QDialog> Guard=Window;QTest::keyClick(Window,Qt::Key_Escape);
            [&]{QTRY_VERIFY_WITH_TIMEOUT(Guard&&Guard->isHidden()&&Guard->objectName()=="hc.document.prepared",10000);}();
        };
        // ESC keeps the same empty viewer without loading another document.
        auto* First=Open("first.txt");QCOMPARE(First,Warm);
        const auto Pid=Surface->Details().host_.processId_;QVERIFY(Pid);
        Escape(First);if(QTest::currentTestFailed())return;
        QCOMPARE(Main.findChildren<QDialog*>("hc.document.prepared").size(),1);
        QTRY_VERIFY(Surface->Details().documentState_["documents"].toArray().isEmpty());
        // F3 right after ESC reuses the empty process and native window.
        auto* Second=Open("second.txt");QCOMPARE(Second,Warm);
        QCOMPARE(Surface->Details().host_.processId_,Pid);
        auto Documents=Surface->Details().documentState_["documents"].toArray();
        QCOMPARE(Documents.size(),1);QVERIFY(!Documents[0].toObject()["loading"].toBool());
        QCOMPARE(Surface->Snapshot().source_.name_,std::string("second.txt"));
        Escape(Second);if(QTest::currentTestFailed())return;
        QTRY_VERIFY_WITH_TIMEOUT(Surface->IsReady(),15000);
        auto* Third=Open("third.txt");QCOMPARE(Third,Warm);QCOMPARE(Surface->Details().host_.processId_,Pid);
        QCOMPARE(Surface->Snapshot().source_.name_,std::string("third.txt"));
    }
    void preparedViewerOpensLargeImage() {
        QTemporaryDir Temp; QVERIFY(Temp.isValid()); hc::settings::Repository Settings(Temp.path());
        const auto Path=Temp.filePath("too-large.jpg");
        QImage Image(4100,4100,QImage::Format_RGB32); QVERIFY(!Image.isNull()); Image.fill(Qt::blue); QVERIFY(Image.save(Path,"JPEG"));
        auto Provider=MakeNativeReadProvider(LocatorKind::Local);
        auto Entry=Provider->Resolve({LocatorKind::Local,Path.toStdString()},{}).get(); QVERIFY(Entry.HasValue());
        QWidget Main; Main.show();
        QtViewerHost Host(&Main,[]{return MakeNativeMaterializer(QDir::tempPath().toStdString());});
        const auto Drain=qScopeGuard([&]{Host.CloseAll();while(!Host.IsIdle())QTest::qWait(10);});
        const auto Options=BuildDocumentHandlerCatalog(Settings,QCoreApplication::applicationDirPath()).targets_.at("builtin.hyperviewer").plugin_;
        Host.PreparePlugin(Options);
        auto* Prepared=Main.findChild<QDialog*>("hc.document.prepared"); QVERIFY(Prepared);
        auto* Surface=Prepared->findChild<QtPluginViewerSurface*>(); QVERIFY(Surface);
        QTRY_VERIFY_WITH_TIMEOUT(Surface->IsReady(),15000);
        auto Source=std::make_shared<ProviderContentSource>(Provider,Entry.Value());
        // The empty prepared workspace must be replaced by the real image.
        bool Completed=false;
        auto* Opened=Host.OpenPlugin(Options,{{Source,{}}},"Oversized F3",[&](bool,const QString&){Completed=true;}); QCOMPARE(Opened,Prepared);
        QTRY_VERIFY_WITH_TIMEOUT(Completed, 30000);
        QTRY_VERIFY_WITH_TIMEOUT(Surface->Details().documentState_["documents"].toArray().size() == 1, 30000);
        QTRY_VERIFY_WITH_TIMEOUT(!Surface->Details().documentState_["documents"].toArray()[0].toObject()["loading"].toBool(), 30000);
        QCOMPARE(Surface->Details().documentState_["documents"].toArray()[0].toObject()["view"].toObject()["viewId"].toString(), QString("image"));
        QVERIFY(Surface->Details().documentState_["documents"].toArray()[0].toObject()["error"].toString().isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!Surface->Details().documentState_["documents"].toArray()[0].toObject()["view"].toObject()["rendering"].toBool(),30000);
        QVERIFY(Surface->Details().documentState_["documents"].toArray()[0].toObject()["view"].toObject()["renderError"].toString().isEmpty());
        Opened->close();
    }
    void realSmbComicUsesOriginalPath() {
        const auto Root = qEnvironmentVariable("HC_TEST_COMIC_SHARE");
        if (Root.isEmpty()) QSKIP("An SMB share with book.zip and book.cbz is required");
        QVERIFY(Root.startsWith("\\\\"));
        auto Reader = MakeNativeReadProvider(LocatorKind::Smb);
        OperationContext Context;
        Context.freshEnumerationMetadata_ = true;
        Context.allowUnavailableChildMetadata_ = true;
        auto Cursor = Reader->Enumerate({LocatorKind::Smb, Root.toStdString()}, Context).get();
        QVERIFY2(Cursor.HasValue(), Cursor.HasValue() ? "" : Cursor.Failure().code_.c_str());
        const auto Page = Cursor.Value()->Next(256, Context).get();
        QVERIFY2(Page.HasValue(), Page.HasValue() ? "" : Page.Failure().code_.c_str());

        QTemporaryDir Temp;
        hc::settings::Repository Settings(Temp.path());
        DocumentHandlerTarget Generic, Reject;
        QVERIFY(wlxTarget(Temp.filePath("generic"), {}, Generic));
        QVERIFY(wlxTarget(Temp.filePath("reject"), {}, Reject, "reject"));
        const auto Catalog = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath(), {Generic});
        QWidget Window;
        Window.show();
        QtViewerHost Host(&Window, [] { return MakeNativeMaterializer(QDir::tempPath().toStdString()); });
        DocumentOpenController Controller(&Window, [&] { return Catalog; }, [&](const auto& Target, auto Documents, auto Completion) {
            return Host.OpenPlugin(Target.plugin_, std::move(Documents), "HyperViewer", Completion) != nullptr;
        });
        QSignalSpy Finished(&Controller, &DocumentOpenController::Finished);
        QTimer Guard;
        connect(&Guard, &QTimer::timeout, &Window, [] {
            if (Menu()) { QTest::qFail("unexpected SMB comic handler menu", __FILE__, __LINE__); Menu()->close(); }
        });
        Guard.start(20);
        const auto TracePath = qEnvironmentVariable("HC_DOCUMENT_TRACE");
        QVERIFY(!TracePath.isEmpty());
        const auto Painted = [&](const QString& Path, qsizetype Offset) {
            QFile File(TracePath);
            if (!File.open(QIODevice::ReadOnly) || !File.seek(Offset)) return false;
            while (!File.atEnd()) {
                const auto Record = QJsonDocument::fromJson(File.readLine()).object();
                if (Record["stage"] == "comic.first-paint"
                    && QDir::fromNativeSeparators(Record["source"].toString()) == QDir::fromNativeSeparators(Path)) return true;
            }
            return false;
        };
        for (const auto* Name : {"book.zip", "book.cbz"}) {
            const auto& Entries = Page.Value().entries_;
            const auto Entry = std::find_if(Entries.begin(), Entries.end(), [&](const auto& Item) { return Item.name_ == Name; });
            QVERIFY(Entry != Entries.end());
            auto Input = std::make_shared<ProviderContentSource>(Reader, *Entry);
            const auto Path = QString::fromUtf8(Entry->locator_.root_);
            QElapsedTimer Clock;
            Clock.start();
            const auto ViewStart = QFileInfo(TracePath).size();
            Finished.clear();
            QVERIFY(Controller.Open(Controller.Capture({DocumentIntent::View, {{Input, {}}}, [] { return true; }})));
            QTRY_VERIFY_WITH_TIMEOUT(!Finished.isEmpty() && Finished.back()[1].toString() != "preparing", 30000);
            QVERIFY2(Finished.back()[1].toString() == "ready", qPrintable(Finished.back()[2].toString()));
            QTRY_VERIFY_WITH_TIMEOUT(Painted(Path, ViewStart), 15000);
            qInfo() << Name << "F3 ready and painted (ms)" << Clock.elapsed();
            Host.CloseAll();
            QTRY_VERIFY_WITH_TIMEOUT(Host.IsIdle(), 15000);

            // A generic WLX without a detection expression needs a private copy just to try ListLoad.
            std::atomic<int> Materializers{0};
            auto Mode = QtViewerSurface::PluginViewerSelectionMode::Automatic;
            QtViewerHost PreviewHost(&Window, [&] {
                ++Materializers;
                return MakeNativeMaterializer(QDir::tempPath().toStdString());
            }, {}, [&] { return Mode; });
            std::unique_ptr<QtViewerSurface> Preview(PreviewHost.CreateSurface(&Window));
            Preview->resize(Window.size());
            Preview->show();
            const auto PreviewStart = QFileInfo(TracePath).size();
            Clock.restart();
            Preview->OpenPreview(Input, {
                {"builtin.hyperviewer", "HyperViewer", Catalog.targets_.at("builtin.hyperviewer").plugin_, {}},
                {"reject", "Reject", Reject.plugin_, {}}
            });
            QTRY_VERIFY_WITH_TIMEOUT(Preview->IsReady(), 30000);
            QCOMPARE(Materializers.load(), 0);
            QCOMPARE(QDir::fromNativeSeparators(Preview->CurrentDocument().path_), QDir::fromNativeSeparators(Path));
            QTRY_VERIFY_WITH_TIMEOUT(Painted(Path, PreviewStart), 15000);
            qInfo() << Name << "Ctrl+Q ready and painted (ms)" << Clock.elapsed();

            // 플러그인 우선은 자동 선택과 구분한다.
            Mode = QtViewerSurface::PluginViewerSelectionMode::Force;
            Preview->OpenPreview(Input, {
                {"builtin.hyperviewer", "HyperViewer", Catalog.targets_.at("builtin.hyperviewer").plugin_, {}},
                {"generic", "Generic", Generic.plugin_, {}}
            });
            QTRY_VERIFY_WITH_TIMEOUT(Preview->IsReady(), 30000);
            QCOMPARE(Preview->SelectedPluginName(), QString("Generic"));
            QCOMPARE(Materializers.load(), 1);
            PreviewHost.CloseAll();
            QTRY_VERIFY_WITH_TIMEOUT(PreviewHost.IsIdle(), 15000);

            const auto EditStart = QFileInfo(TracePath).size();
            Finished.clear();
            QVERIFY(Controller.Open(Controller.Capture({DocumentIntent::Edit, {{Input, {}}}, [] { return true; }})));
            const auto Cleanup = qScopeGuard([&] {
                if (auto* Editor = Controller.findChild<QProcess*>(); Editor && Editor->state() != QProcess::NotRunning) {
                    Editor->kill();
                    Editor->waitForFinished();
                }
            });
            QTRY_VERIFY_WITH_TIMEOUT(!Finished.isEmpty(), 15000);
            QVERIFY2(Finished.back()[1].toString() == "started", qPrintable(Finished.back()[2].toString()));
            auto* Editor = Controller.findChild<QProcess*>();
            QVERIFY(Editor);
            QCOMPARE(Editor->arguments().back(), QDir::toNativeSeparators(Path));
            QTRY_VERIFY_WITH_TIMEOUT(Painted(Path, EditStart), 15000);
            Editor->kill();
            Editor->waitForFinished();
            QTRY_VERIFY(Controller.findChild<QProcess*>() == nullptr);
        }
    }
    void realProductOpensMixedDocuments() {
        QTemporaryDir Temp; hc::settings::Repository Settings(Temp.path()); const auto TextPath = Temp.filePath("한글 소스.go");
        QFile Text(TextPath); QVERIFY(Text.open(QIODevice::WriteOnly)); Text.write("P4 text document"); Text.close();
        const auto ImagePath = Temp.filePath("image.png"); QImage Image(32, 24, QImage::Format_RGB32); Image.fill(Qt::blue); QVERIFY(Image.save(ImagePath));
        auto Reader = hc::storage::MakeNativeReadProvider(LocatorKind::Local);
        std::vector<hc::plugins::HostedViewerSession::DocumentInput> Inputs;
        for (const auto& File : {TextPath, ImagePath}) { const auto Entry = Reader->Resolve({LocatorKind::Local, File.toStdString()}, {}).get(); QVERIFY(Entry.HasValue()); Inputs.push_back({std::make_shared<ProviderContentSource>(Reader, Entry.Value()), {}}); }
        QWidget Window; Window.show(); QtViewerHost Host(&Window, [] { return hc::storage::MakeNativeMaterializer(QDir::tempPath().toStdString()); });
        const auto Catalog = BuildDocumentHandlerCatalog(Settings, QCoreApplication::applicationDirPath());
        QVERIFY(Catalog.registry_.Find("builtin.hyperviewer")->available_); QVERIFY(Catalog.registry_.Find("builtin.hypereditor")->available_);
        QCOMPARE(DocumentHandlerResolver::Resolve(Catalog.registry_, DocumentIntent::View, {{"한글 소스.go", "image.png"}}).candidates_, std::vector<std::string>{"builtin.hyperviewer"});
        QCOMPARE(DocumentHandlerResolver::Resolve(Catalog.registry_, DocumentIntent::Edit, {{"한글 소스.go", "image.png"}}).candidates_, std::vector<std::string>{"builtin.hypereditor"});
        DocumentOpenController Controller(&Window, [&] { return Catalog; }, [&](const auto& Target, auto Documents, auto Completion) { return Host.OpenPlugin(Target.plugin_, std::move(Documents), "HyperViewer", Completion) != nullptr; });
        QSignalSpy Finished(&Controller, &DocumentOpenController::Finished); QVERIFY(Controller.Open(Controller.Capture({DocumentIntent::View, Inputs, [] { return true; }})));
        QTRY_VERIFY_WITH_TIMEOUT(Finished.size() >= 2, 30000);
        if (Finished.back()[1].toString() != "ready") { if (auto* FailedSurface = Window.findChild<QtPluginViewerSurface*>()) qInfo().noquote() << QJsonDocument(FailedSurface->Details().documentState_).toJson(QJsonDocument::Compact); }
        QVERIFY2(Finished.back()[1].toString() == "ready", qPrintable(Finished.back()[2].toString()));
        auto* Surface = Window.findChild<QtPluginViewerSurface*>(); QVERIFY(Surface); const auto Documents = Surface->Details().documentState_["documents"].toArray(); QCOMPARE(Documents.size(), 2);
        QSet<QString> Views; for (const auto& Value : Documents) { const auto Record = Value.toObject(); QVERIFY(!Record["loading"].toBool()); QVERIFY(Record["error"].toString().isEmpty()); QVERIFY(!Record["sourceToken"].toString().isEmpty()); Views.insert(Record["view"].toObject()["viewId"].toString()); }
        QCOMPARE(Views, (QSet<QString>{"text", "image"})); Host.CloseAll(); QTRY_VERIFY_WITH_TIMEOUT(Host.IsIdle(), 15000);
    }
    void cancelDuringVerification() {
        QWidget Window; auto A = Handler("a"); A.kind_ = HandlerKind::Plugin; auto Candidates = Catalog({A}); int Launches = 0;
        DocumentOpenController Controller(&Window, [&] { return Candidates; }, [&](const auto&, auto, auto) { ++Launches; return true; }); QSignalSpy Finished(&Controller, &DocumentOpenController::Finished);
        auto Input = Source(); Input->release_ = false; const auto Token = Controller.Capture({DocumentIntent::View, {{Input, {}}}, [] { return true; }});
        QVERIFY(Controller.Open(Token)); QTRY_COMPARE(Input->verifies_.load(), 1); Controller.Cancel(Token); QTRY_COMPARE(Finished.size(), 1); QCOMPARE(Finished.back()[1].toString(), QString("cancelled")); QCOMPARE(Launches, 0);
    }
    void executableLeaseLivesUntilProcessExit() {
        QTemporaryDir Temp; QWidget Window; auto A = Handler("exe"); auto Candidates = Catalog({A});
        auto& Target = Candidates.targets_.at("exe"); Target.executable_ = QCoreApplication::applicationFilePath(); Target.arguments_ = "--p4-child \"" + Temp.filePath("argv.json") + "\" %FILE%";
        DocumentOpenController Controller(&Window, [&] { return Candidates; }, {}); QSignalSpy Finished(&Controller, &DocumentOpenController::Finished);
        auto Input = Source(); Input->entry_.locator_.kind_ = LocatorKind::Archive; Input->entry_.size_ = 10; Input->entry_.id_ = {{"test"}, "lease", IdentityScope::NavigationSession, ResourceRevision{"1"}};
        QVERIFY(Controller.Open(Controller.Capture({DocumentIntent::Edit, {{Input, {}}}, [] { return true; }})));
        QTRY_VERIFY(!Finished.empty()); QCOMPARE(Finished.back()[1].toString(), QString("started"));
        auto* Process = Controller.findChild<QProcess*>(); QVERIFY(Process); const auto FilePath = Process->arguments().back(); QVERIFY(QFileInfo::exists(FilePath));
        QPointer<QProcess> Guard = Process; const auto Cleanup = qScopeGuard([&] { if (Guard && Guard->state() != QProcess::NotRunning) { Guard->kill(); Guard->waitForFinished(); } });
        QVERIFY(!Window.close()); QTRY_VERIFY(QFileInfo::exists(Temp.filePath("argv.json")));
        QFile Args(Temp.filePath("argv.json")); QVERIFY(Args.open(QIODevice::ReadOnly)); const auto Values = QJsonDocument::fromJson(Args.readAll()).array(); QCOMPARE(Values[Values.size() - 1].toString(), FilePath);
        QTRY_VERIFY_WITH_TIMEOUT(Guard.isNull(), 5000); QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(FilePath), 5000); QVERIFY(Window.close());
    }
    void nativeEditorSurvivesWindowClose() {
        QTemporaryDir Temp; QWidget Window; Window.show(); auto A = Handler("exe"); auto Candidates = Catalog({A});
        auto& Target = Candidates.targets_.at("exe"); Target.executable_ = QCoreApplication::applicationFilePath(); Target.arguments_ = "--p4-child \"" + Temp.filePath("argv.json") + "\" %FILE%";
        DocumentOpenController Controller(&Window, [&] { return Candidates; }, {}); QSignalSpy Finished(&Controller, &DocumentOpenController::Finished);
        QVERIFY(Controller.Open(Controller.Capture({DocumentIntent::Edit, {{Source(), {}}}, [] { return true; }}))); QTRY_VERIFY(!Finished.empty()); QCOMPARE(Finished.back()[1].toString(), QString("started"));
        QPointer<QProcess> Process = Controller.findChild<QProcess*>(); QVERIFY(Process); const auto Cleanup = qScopeGuard([&] { if (Process && Process->state() != QProcess::NotRunning) { Process->kill(); Process->waitForFinished(); } });
        QVERIFY(Window.close()); QVERIFY(Process->parent() == nullptr); QCOMPARE(Process->state(), QProcess::Running); QTRY_VERIFY_WITH_TIMEOUT(Process.isNull(), 5000);
    }
    void argumentArrayPreservesSpacesAndTokens() {
        const auto Args = DocumentOpenController::Arguments("--line 4 \"%FILE%\" --literal \"x y\"", {"C:/한글 이름/a.txt"});
        QCOMPARE(Args, (QStringList{"--line", "4", QDir::toNativeSeparators("C:/한글 이름/a.txt"), "--literal", "x y"}));
        QCOMPARE(DocumentOpenController::Arguments("--open %FILES%", {"C:/a.txt", "C:/b b.txt"}), (QStringList{"--open", "C:\\a.txt", "C:\\b b.txt"}));
    }
};
int main(int Argc, char** Argv) {
    if (Argc > 1 && QByteArray(Argv[1]) == "--p4-focus-sentinel") {
        QApplication App(Argc, Argv); QWidget Window;
        Window.setWindowTitle("Background-close focus sentinel"); Window.resize(480,240); Window.show();
        QTimer::singleShot(30000, &App, &QCoreApplication::quit); return App.exec();
    }
    if (Argc > 2 && QByteArray(Argv[1]) == "--p4-child") {
        QCoreApplication App(Argc, Argv); QJsonArray Values; for (const auto& Arg : App.arguments()) Values.append(Arg);
        QFile File(QString::fromLocal8Bit(Argv[2])); if (!File.open(QIODevice::WriteOnly)) return 2; File.write(QJsonDocument(Values).toJson()); File.close(); QThread::msleep(700); return 0;
    }
    QApplication App(Argc, Argv);
    QTemporaryDir Config; App.setProperty("documentViewsConfigDir",Config.path());
    qputenv("HC_DOCUMENT_CONFIG_DIR",Config.path().toUtf8());
    DocumentP4Tests Tests; return QTest::qExec(&Tests, Argc, Argv);
}
#include "tstDocumentP4.moc"
