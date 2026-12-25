#include "stdafx.h"
#include "test.hpp"

/// 모듈
#include "harness.hpp"
#include "loopback.hpp"
#include "editor.hpp"
#include "peerTree.hpp"
#include "captureBoard.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include <QtConcurrent/QtConcurrentRun>

/// 고유 라이브러리
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "UniqueLibs/document/documentThemeAdapter.hpp"
#include "UniqueLibs/document/documentViewPane.hpp"
#include "pluginHost/imageArchiveBroker.hpp"
#include "text/QTextView.h"
#include "text/ScintillaQtDirectBackend.h"
#include <Scintilla.h>
#include "text/ITextEditorBackend.h"

/// 공통 라이브러리
#include "commonLibs/remote/storage/read.hpp"
#include "commonLibs/storage/materializedContent.hpp"

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>

/// 플랫폼/프레임워크 헤더파일
#include <QApplication>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTextDocumentFragment>
#include <QStandardPaths>
#include <QtTest>

using namespace hc::remote;
using namespace hc::remote::test;
using namespace hc::document;

// The right edge of the chip is measured in device-independent window coordinates.
static bool connectionInset(QWidget& Workspace, bool Viewer)
{
    auto* Chip = Workspace.findChild<QPushButton*>(Viewer ? "remoteViewerConnection" : "documentRemoteServer");
    if (!Chip || !Chip->isVisible()) return false;
    int Inset = Workspace.width() - Chip->mapTo(&Workspace, QPoint(Chip->width(), 0)).x();
    qInfo() << "connection inset" << Inset;
    return Inset == 16;
}

int main(int argc, char **argv)
{
    QTemporaryDir D;
    CHECK(D.isValid());
    for (auto Key : {"LOCALAPPDATA", "APPDATA", "USERPROFILE", "HOME", "HC_DOCUMENT_CONFIG_DIR"})
        qputenv(Key, D.path().toUtf8());
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QStandardPaths::setTestModeEnabled(true);
    QApplication App(argc, argv);
    if (App.arguments().value(1) == "host") return HostProcess(App.arguments().at(2), App.arguments().at(3));
    App.setProperty("documentViewsConfigDir", D.path());
    DocumentThemeAdapter::Install(App);
    auto &Theme = fm::style::ThemeManager::instance();
    Theme.setDesign(fm::style::Design::PaperFluent);
    Theme.setUiFontPx(15);
    DocumentThemeAdapter::SetMode(qEnvironmentVariable("HC_H1_THEME", "light"));
    hc::tests::CaptureFonts Fonts(true);
    const QFontInfo Actual(App.font());
    qInfo() << "Document font" << Actual.family() << Actual.pixelSize() << App.devicePixelRatio();
    CHECK((Actual.family() == "Malgun Gothic" || Actual.family() == "맑은 고딕") && Actual.pixelSize() == 15);
    auto Item = profiles::NewItem("빌드 서버", "127.0.0.1", "test");
    Item["auth"] = QJsonArray{QJsonObject{{"kind", "password"}}};
    auto Options = Item["advanced"].toObject();
    const auto Mode = App.arguments().last();
    if (Mode == "legacy") Options["charset"] = "CP949";
    Options["allowExec"] = false;
    Item["advanced"] = Options;
    auto Id = Item["id"].toString();
    auto Root = *Parse("sftp://" + Id + "/");
    if (App.arguments().last() == "unit") {
        DocumentWorkspaceWidget Workspace(D.filePath("recovery"), true);
        for (const auto &Bad : {"sftp://missing/file", "sftp://a/../b", "sftp://user@host:22/test"})
            CHECK(Workspace.Handle({{"action", "openHost"}, {"path", Bad}}).contains("error"));
        for (auto Code : {"permission.denied", "save.changed", "auth.required", "host.changed", "profile.missing",
                          "link.failed", "stream.stale", "broker.disconnected", "view.range", "name.invalid"}) {
            auto Description = hc::ui::DescribeDocumentError(Code);
            CHECK(Description.kind_ != hc::ui::ErrorKind::Unknown && !Description.Summary().contains(Code));
        }
        return 0;
    }
    if (App.arguments().value(1) == "peer-ui") {
        const auto Folder = App.arguments().at(2), Root = App.arguments().at(3);
        App.setProperty("documentViewsConfigDir", Folder);
        qputenv("HC_DOCUMENT_CONFIG_DIR", Folder.toUtf8());
        for (QString Kind : {"Editor", "Conflict", "Denied", "Reconnect"}) {
            auto Leaf = Kind == "Editor" ? "notes" : Kind == "Conflict" ? "conflict" : Kind == "Denied" ? "denied" : "retry";
            DocumentWorkspaceWidget Workspace(D.filePath("recovery-" + Kind), false);
            Workspace.show();
            Workspace.resize(1440, 900);
            auto Open = Workspace.Handle({{"action", "open"}, {"path", Root + "/" + Leaf + ".txt"}});
            CHECK(!Open.contains("error"));
            auto State = [&] { return Workspace.Snapshot()["documents"].toArray().at(0).toObject(); };
            auto Send = [&](QString Command, QString Text = {}) {
                return Workspace.Handle({{"action", Command}, {"documentId", Open["documentId"]}, {"text", Text}});
            };
            CHECK(QTest::qWaitFor([&] { return State()["lifecycle"] == "ready"; }, 10000));
            auto Change = QByteArray("first ") + QUuid::createUuid().toByteArray() + "\r\n";
            CHECK(!Send("replaceText", QString::fromUtf8(Change)).contains("error"));
            CHECK(!Send("save").contains("error"));
            QWidget* Target = &Workspace;
            if (Kind == "Editor") {
                CHECK(!Send("replaceText", "second\r\n").contains("error"));
                CHECK(QTest::qWaitFor([&] { return !State()["saving"].toBool(); }, 10000));
            } else {
                auto Id = Kind == "Conflict" ? "remoteConflict" : Kind == "Denied" ? "remotePermission" : "remoteReconnect";
                CHECK(QTest::qWaitFor([&] { return Workspace.findChild<QWidget *>(Id); }, 10000));
                if (Kind != "Reconnect") Target = Workspace.findChild<QWidget *>(Id);
            }
            CHECK(State()["dirty"].toBool());
            QTest::qWait(150);
            CHECK(connectionInset(Workspace, false));
            auto* Status = Workspace.findChild<QLabel*>("status.serverPath");
            auto* Progress = Workspace.findChild<QWidget*>("documentProgress");
            const auto Shown = Status ? QTextDocumentFragment::fromHtml(Status->text()).toPlainText() : QString();
            CHECK(Shown.startsWith("● 작업실 PC ") && Status->toolTip().endsWith(Leaf + QString(".txt")));
            CHECK(!Progress || !Progress->isVisible() || !Status->geometry().intersects(Progress->geometry()));
            if (Shown != Status->toolTip()) CHECK(Shown.contains(QChar(0x2026)));
            CHECK(Workspace.windowTitle().contains(QFileInfo(QDir::fromNativeSeparators(Root)).fileName()));
            if (auto Shot = qEnvironmentVariable("HC_H2_SHOT"); !Shot.isEmpty()) {
                Shot.replace("Editor-", Kind + "-");
                CHECK(Target->grab().save(Shot));
            }
            if (Target != &Workspace) Target->close();
        }
        return 0;
    }
    if (App.arguments().value(1) == "peer-tree" || App.arguments().value(1) == "peer-build") {
        const auto Folder = App.arguments().at(2);
        App.setProperty("documentViewsConfigDir", Folder);
        qputenv("HC_DOCUMENT_CONFIG_DIR", Folder.toUtf8());
        const auto Checks = App.arguments().at(1) == "peer-tree" ? &peerTreeChecks : &peerBuildChecks;
        return Checks(Folder, App.arguments().at(3), App.arguments().at(4), D.path());
    }
    if (App.arguments().value(1) == "peer-patch") {
        const auto Folder = App.arguments().at(2), Path = App.arguments().at(3);
        App.setProperty("documentViewsConfigDir", Folder);
        qputenv("HC_DOCUMENT_CONFIG_DIR", Folder.toUtf8());
        QWidget Owner;
        auto Doc = RemoteDocument::Start(&Owner, Path, {}, {});
        CHECK(Doc);
        auto Input = Doc->Read({}, false, true, LargeTextOptions(false), {});
        CHECK(Input.HasValue() && Input.Value().hash_.size() == 32 && Doc->local_);
        QFile Opened(Doc->local_->fileName());
        CHECK(Opened.open(QIODevice::ReadOnly));
        auto Bytes = Opened.readAll();
        Opened.close();
        CHECK(Bytes.size() == 100000000 && Input.Value().hash_ == hc::crypto::Sha256::Hash(Bytes));
        Bytes.replace(50000000, 3, "new");
        auto SentHash = hc::crypto::Sha256::Hash(Bytes);
        auto Saving = QtConcurrent::run([Doc, Bytes, Entry = Input.Value().source_, Hash = Input.Value().hash_] {
            return Doc->Save(Doc->path_, Entry, Hash, {}, Bytes, {});
        });
        Bytes.replace(50000100, 3, "two");
        auto Result = Saving.result();
        if (!Result.HasValue()) qWarning() << Result.Failure().code_;
        CHECK(Result.HasValue() && Result.Value().hash_ == SentHash);
        CHECK(Result.Value().hash_ != hc::crypto::Sha256::Hash(Bytes));
        Bytes.replace(100, 3, "one");
        auto Again = Doc->Save(Doc->path_, Result.Value().source_, SentHash, {}, Bytes, {});
        CHECK(Again.HasValue() && Again.Value().hash_ == hc::crypto::Sha256::Hash(Bytes));
        return 0;
    }
    if (App.arguments().value(1) == "peer-render") {
        const auto Folder = App.arguments().at(2), Root = App.arguments().at(3);
        App.setProperty("documentViewsConfigDir", Folder);
        qputenv("HC_DOCUMENT_CONFIG_DIR", Folder.toUtf8());
        QWidget Owner;
        {
            DocumentWorkspaceWidget Workspace(D.filePath("recovery"), true, &Owner);
            Owner.resize(1000, 700);
            Workspace.resize(1000, 700);
            Owner.show();
            Workspace.show();
            CHECK(!Workspace.Handle({{"action", "openHost"}, {"path", Root + "/source.docx"}}).contains("error"));
            QPointer<QDialog> Prompt;
            CHECK(QTest::qWaitFor([&] {
                Prompt = Workspace.findChild<QDialog *>("largeTextOpenConfirmation");
                return Prompt && Prompt->isVisible();
            }, 10000));
            QTest::qWait(120);
            if (auto Shot = qEnvironmentVariable("HC_H2_SHOT"); !Shot.isEmpty()) {
                Shot.replace("Photo-", "Original-");
                CHECK(Prompt->grab().save(Shot));
            }
            Prompt->reject();
            QTest::qWait(100);
        }
        for (auto Suffix : {"docx", "hwpx", "epub"}) {
            auto Path = Root + "/source." + Suffix;
            auto Doc = RemoteDocument::Start(&Owner, Path, {}, {});
            CHECK(Doc);
            auto Unconfirmed = Doc->Read({}, true, false, LargeTextOptions(false), {});
            CHECK(!Unconfirmed.HasValue() && Unconfirmed.Failure().code_ == "remote-download-confirmation" && !Doc->local_);
            std::stop_source Cancel;
            Cancel.request_stop();
            hc::storage::OperationContext C;
            C.stopToken_ = Cancel.get_token();
            CHECK(!Doc->Read(C, true, true, LargeTextOptions(false), {}).HasValue());
            if (Path.endsWith(".docx")) {
                std::stop_source Interrupt;
                C.stopToken_ = Interrupt.get_token();
                C.reportProgress_ = [&](const auto& Progress) {
                    if (Progress.bytesDone_ && Progress.bytesDone_ < 20000001) Interrupt.request_stop();
                };
                auto Stopped = Doc->Read(C, true, true, LargeTextOptions(false), {});
                CHECK(Interrupt.stop_requested() && !Doc->local_ && !Stopped.HasValue()
                    && Stopped.Failure().category_ == hc::storage::ErrorCategory::Cancelled);
            }
        }
        QString Local;
        {
            auto Doc = RemoteDocument::Start(&Owner, Root + "/small.docx", {}, {});
            CHECK(Doc);
            Doc->largeOnly_ = false;
            auto Ask = Doc->Read({}, true, false, LargeTextOptions(false), {});
            CHECK(!Ask.HasValue() && Ask.Failure().code_ == "remote-download-confirmation" && !Doc->local_);
            Doc->largeOnly_ = true;
            auto Download = Doc->Read({}, true, false, LargeTextOptions(false), {});
            CHECK(Download.HasValue() && Doc->local_);
            Local = Doc->local_->fileName();
            QFile Bytes(Local);
            CHECK(Bytes.open(QIODevice::ReadOnly) && Bytes.readAll() == "test");
        }
        CHECK(!QFileInfo::exists(Local));
        for (auto Name : {"/alpha.png", "/page.pdf"}) {
            auto Path = Root + Name;
            auto Doc = RemoteDocument::Start(&Owner, Path, {}, {});
            CHECK(Doc);
            auto First = Doc->Read({}, true, false, LargeTextOptions(false), {});
            CHECK(First.HasValue() && First.Value().sheet_ && !Doc->local_ && First.Value().bytes_.isEmpty());
            auto& Sheet = *First.Value().sheet_;
            if (Sheet.pdf_) {
                qInfo() << "Received PDF" << Sheet.pages_ << Sheet.text_ << Sheet.boxes_.size() << Sheet.boxes_.value(0);
                CHECK(Sheet.pages_ == 2 && Sheet.text_.contains("alpha") && Sheet.boxes_.size() == Sheet.text_.size());
                CHECK(Sheet.boxes_.first().width() > 0 && Sheet.boxes_.first().height() > 0);
            } else CHECK(Sheet.original_ == QSize(621, 485));
            DocumentWorkspaceWidget Workspace(D.filePath("recovery"), true, &Owner);
            Owner.resize(800, 600);
            Workspace.resize(800, 600);
            Owner.show();
            Workspace.show();
            CHECK(!Workspace.Handle({{"action", "openHost"}, {"path", Path}}).contains("error"));
            auto Ready = [&] {
                auto* Canvas = Workspace.findChild<QWidget *>("peerCanvas");
                return Canvas && Canvas->property("peerTile").toRect().isValid();
            };
            CHECK(QTest::qWaitFor(Ready, 16000));
            CHECK(connectionInset(Workspace, true));
            if (auto Shot = qEnvironmentVariable("HC_H2_SHOT"); !Shot.isEmpty()) {
                if (Sheet.pdf_) Shot.replace("Photo-", "PDF-");
                CHECK(Workspace.grab().save(Shot));
            }
            auto* Pane = Workspace.findChild<DocumentViewPane *>();
            CHECK(Pane && Pane->RunViewCommand("view.zoomReset"));
            if (Sheet.pdf_) {
                CHECK(Pane->RunViewCommand("pdf.pageNext"));
                CHECK(QTest::qWaitFor([&] { return Pane->ViewState()["page"].toInt() == 1; }, 6000));
            }
        }
        return 0;
    }
    if (App.arguments().value(1) == "peer") {
        const auto Folder = App.arguments().at(2), Path = App.arguments().at(3);
        App.setProperty("documentViewsConfigDir", Folder);
        qputenv("HC_DOCUMENT_CONFIG_DIR", Folder.toUtf8());
        CHECK(hc::settings::SingleInstance::Paths({"hc", Path}).at(0).toObject()["path"] == Path);
        QWidget Owner;
        auto Doc = RemoteDocument::Start(&Owner, Path, {}, {});
        CHECK(Doc && Doc->name_ == "PC" && Doc->display_.endsWith("\\large.log"));
        auto First = Doc->Read({}, true, false, LargeTextOptions(false), {});
        CHECK(First.HasValue() && First.Value().bom_ && First.Value().text_.startsWith("6-12"));
        auto Last = Doc->PeerPage(Doc->ranges_->Size(), "UTF-8", {});
        CHECK(Last.HasValue() && Last.Value().input_.text_.endsWith("마지막🌱\r\n끝"));
        auto Source = std::make_shared<hc::storage::ProviderContentSource>(MakeReader(Doc->server_), Doc->entry_);
        auto Broker = hc::plugins::ImageArchiveBroker::Start();
        CHECK(Broker.HasValue());
        Broker.Value()->BindClient(quint32(QCoreApplication::applicationPid()));
        qputenv("HC_IMAGE_ARCHIVE_BROKER", QJsonDocument(Broker.Value()->Endpoint()).toJson(QJsonDocument::Compact).toBase64());
        auto Prefix = QJsonObject{{"remoteUri", Path}, {"remoteId", Broker.Value()->Share(Source)},
                                  {"name", "large.log"}, {"length", qint64(Doc->entry_.size_)}};
        DocumentWorkspaceWidget Workspace(D.filePath("recovery"), true, &Owner);
        Owner.resize(1440, 900);
        Workspace.resize(1440, 900);
        Owner.show();
        Workspace.show();
        Workspace.setProperty("hc.quickPreview", true);
        CHECK(!Workspace.Handle({{"action", "openHost"}, {"path", Path}, {"readPrefix", Prefix}}).contains("error"));
        if (!QTest::qWaitFor([&] { return Workspace.findChild<QPushButton *>("remoteViewerConnection"); }, 12000)) {
            qWarning() << Workspace.Snapshot()["documents"];
            return 1;
        }
        auto *View = Workspace.findChild<QTextView *>();
        CHECK(View && View->isReadOnly());
        QTest::keyClick(View->Backend()->widget(), Qt::Key_End, Qt::ControlModifier);
        CHECK(QTest::qWaitFor([&] { return View->property("remoteLine").toLongLong() == Last.Value().line_; }, 12000));
        QTest::qWait(300);
        auto *Backend = static_cast<ScintillaQtDirectBackend *>(View->Backend());
        CHECK(connectionInset(Workspace, true));
        CHECK(Backend->Send(SCI_GETMARGINTYPEN, 0) == SC_MARGIN_RTEXT);
        CHECK(Backend->Send(SCI_MARGINGETTEXT, 0) == QLocale().toString(Last.Value().line_ + 1).toUtf8().size());
        if (auto Shot = qEnvironmentVariable("HC_H2_SHOT"); !Shot.isEmpty()) CHECK(Workspace.grab().save(Shot));
        return 0;
    }
    if (App.arguments().value(1) == "checkpoint") {
        const auto Folder = App.arguments().at(2);
        App.setProperty("documentViewsConfigDir", Folder);
        qputenv("HC_DOCUMENT_CONFIG_DIR", Folder.toUtf8());
        return Editor(Folder, App.arguments().at(3), "checkpoint");
    }
    const bool Restore = Mode == "offline" || Mode == "deleted" || Mode == "changedkey";
    if (Restore) Item["remember"] = QJsonObject{{"password", "windows"}, {"passphrase", "ask"}};
    Server S;
    CHECK(S.Start(Restore ? "sftp-recover" : "sftp-twice"));
    Item["port"] = S.port_;
    CHECK(Write(D.path(), {Item}));
    if (Restore) {
        QProcess Initial;
        auto Env = QProcessEnvironment::systemEnvironment();
        Env.insert("HC_TEST_REMEMBER_SERVER", "1");
        Initial.setProcessEnvironment(Env);
        Initial.setProcessChannelMode(QProcess::ForwardedChannels);
        Initial.start(App.applicationFilePath(), {"checkpoint", D.path(), Id});
        CHECK(Initial.waitForFinished(20000) && Initial.exitCode() == 0);
        CHECK(QTest::qWaitFor([&] { return S.Count("offline") != 0; }, 5000));
        if (Mode == "deleted") CHECK(Write(D.path(), {}));
        QDir Folder(D.filePath("recovery"));
        const auto Files = Folder.entryList({"*.snapshot.json"});
        CHECK(!Files.isEmpty());
        Harness H(D.path());
        auto Close = qScopeGuard([&] { H.Shutdown(); });
        if (Mode != "deleted") {
            CHECK(H.Run({"trust.get", Id}).Fields().value(1).toArray().size() == 1);
            CHECK(H.Run({"secret.get", Id}).Fields().value(1).toArray().size() == 1);
        }
        DocumentWorkspaceWidget Again(Folder.path(), false);
        Again.show();
        auto Open = Again.Handle({{"action", "recover"}, {"path", Folder.filePath(Files.last())}});
        CHECK(!Open.contains("error"));
        auto State = [&] { return Again.Snapshot()["documents"].toArray().at(0).toObject(); };
        CHECK(QTest::qWaitFor([&] { return State()["lifecycle"] == "ready"; }, 8000));
        CHECK(State()["dirty"].toBool() && State()["path"] == Uri(*Child(Root, "config.yml")));
        auto *Text = Again.findChild<QTextView *>();
        CHECK(Text && Text->Backend()->text().contains("8081"));
        if (Mode != "deleted") CHECK(Again.windowTitle().contains("빌드 서버"));
        Server Replacement;
        if (Mode == "offline") {
            S.process_.write("r\n");
            CHECK(QTest::qWaitFor([&] { return S.Count("online") != 0; }, 5000));
        } else if (Mode == "changedkey") CHECK(Replacement.Start("sftp", S.port_));
        CHECK(!Again.Handle({{"action", "save"}, {"documentId", Open["documentId"]}}).contains("error"));
        if (Mode != "offline") {
            CHECK(QTest::qWaitFor([&] { return Again.findChild<QWidget *>("remoteFailure"); }, 12000));
            CHECK(State()["dirty"].toBool());
            const auto Code = State()["error"].toString();
            if (Mode == "changedkey") CHECK(!Replacement.Count("password"));
            CHECK(Mode == "deleted" ? Code.startsWith("profile.") : Code == "host.changed");
            return 0;
        }
        CHECK(QTest::qWaitFor([&] { return !State()["dirty"].toBool(); }, 12000));
        auto Reader = MakeReader({std::shared_ptr<Client>(&H.client_, [](Client *) {}), Id});
        auto File = Reader->Resolve(*Child(Root, "config.yml"), {}).get();
        CHECK(File.HasValue());
        hc::storage::ProviderContentSource Source(Reader, File.Value());
        auto Data = ReadRange(Source, 0, int(File.Value().size_), {});
        CHECK(Data.HasValue() && Data.Value() == QByteArray("\xef\xbb\xbfport: 8081\r\n"));
        return 0;
    }
    if (Mode == "download" || Mode == "blocks") {
        Harness H(D.path());
        auto Close = qScopeGuard([&] { H.Shutdown(); });
        CHECK(H.Run({"open", Id}).kind_ == Kind::Response);
        QWidget Owner;
        auto Doc = RemoteDocument::Start(&Owner, Uri(*Child(Root, "file-h2.txt")), {}, {});
        CHECK(Doc && QTest::qWaitFor([&] { return Doc->open_->result_.isFinished(); }, 8000));
        QElapsedTimer Timer;
        Timer.start();
        // 같은 루프백과 임시 파일에서 이전 페이지 반복과 순차 복사를 비교한다.
        auto Pending = QtConcurrent::run([Doc, Mode] {
            auto Reader = MakeReader(Doc->server_);
            auto Entry = Reader->Resolve(*Parse(Doc->path_), {}).get();
            if (!Entry.HasValue()) return false;
            hc::storage::ProviderContentSource Source(Reader, Entry.Value());
            ViewRanges Ranges(Entry.Value().size_, [&](qint64 At, int Count, auto Context) {
                return ReadRange(Source, At, Count, Context);
            });
            QTemporaryFile Output;
            if (!Output.open()) return false;
            if (Mode == "blocks") {
                for (qint64 At = 0; At < Ranges.Size(); At += 1024 * 1024) {
                    auto Part = Ranges.Read(At, 1024 * 1024, {});
                    if (!Part.HasValue() || Output.write(Part.Value()) != Part.Value().size()) return false;
                }
            } else {
                auto Done = Ranges.ReadAll(&Source, [&](QByteArrayView Part) {
                    return Output.write(Part.data(), Part.size()) == Part.size();
                }, {});
                if (!Done.HasValue()) return false;
            }
            return Output.size() == (32 << 20) && Ranges.Received() == Output.size();
        });
        CHECK(QTest::qWaitFor([&] { return Pending.isFinished(); }, 105000));
        const auto Elapsed = Timer.elapsed();
        const int Opens = S.Count("document-3"), Reads = S.Count("document-5");
        const int Stats = S.Count("document-7") + S.Count("document-17");
        qInfo() << "32 MiB 20 ms per SFTP request" << Elapsed << "ms open/read/stat" << Opens << Reads << Stats;
        CHECK(Pending.result());
        CHECK(Mode == "blocks" ? Stats >= 512 : Stats < 10 && Opens < 10);
        return 0;
    }
    if (Mode != "loop") return Editor(D.path(), Id, Mode);
    Harness H(D.path());
    auto Close = qScopeGuard([&] { H.Shutdown(); });
    Endpoint Host{std::shared_ptr<Client>(&H.client_, [](Client *) {}), Id};
    Host.answer_ = [&](auto No, const auto &Fields) { return H.AnswerPrompt(No, Fields); };
    auto Reader = MakeReader(Host);
    auto Log = Reader->Resolve(*Child(Root, "app.log"), {}).get();
    CHECK(Log.HasValue());
    auto Source = std::make_shared<hc::storage::ProviderContentSource>(Reader, Log.Value());
    auto Broker = hc::plugins::ImageArchiveBroker::Start();
    CHECK(Broker.HasValue());
    Broker.Value()->BindClient(quint32(QCoreApplication::applicationPid()));
    qputenv("HC_IMAGE_ARCHIVE_BROKER", QJsonDocument(Broker.Value()->Endpoint()).toJson(QJsonDocument::Compact).toBase64());
    auto URI = Uri(Log.Value().locator_);
    auto Prefix = QJsonObject{{"remoteUri", URI}, {"remoteId", Broker.Value()->Share(Source)},
                              {"name", "app.log"}, {"length", qint64(Log.Value().size_)}};
    QWidget HostFrame;
    DocumentWorkspaceWidget Workspace(D.filePath("recovery"), true, &HostFrame);
    HostFrame.show();
    HostFrame.resize(1440, 900);
    Workspace.resize(1440, 900);
    Workspace.show();
    QElapsedTimer Timer;
    Timer.start();
    auto Open = Workspace.Handle({{"action", "openHost"}, {"path", URI}, {"readPrefix", Prefix}});
    CHECK(!Open.contains("error"));
    auto Ready = [&]() {
        auto Docs = Workspace.Snapshot()["documents"].toArray();
        return Docs.size() == 1 && Docs[0].toObject()["lifecycle"] == "ready";
    };
    if (!QTest::qWaitFor(Ready, 6000)) {
        qWarning() << Workspace.Snapshot()["documents"].toArray().first().toObject()["error"];
        CHECK(false);
    }
    auto *View = Workspace.findChild<QTextView *>();
    CHECK(connectionInset(Workspace, true));
    CHECK(View && View->isReadOnly() && View->property("remoteStart").isValid());
    CHECK(!Workspace.grab().isNull());
    auto First = Timer.restart();
    QTest::keyClick(View->Backend()->widget(), Qt::Key_End, Qt::ControlModifier);
    CHECK(QTest::qWaitFor([&] { return View->property("remoteStart").toLongLong() > (3LL << 30) - 131072; }, 6000));
    CHECK(!Workspace.grab().isNull());
    qInfo() << "first paint ms" << First << "end ms" << Timer.elapsed();
    CHECK(View->property("remoteLine").toLongLong() == -1);
    CHECK(QTest::qWaitFor([&] {
        auto *Overlay = Workspace.findChild<QWidget *>("documentProgressOverlay");
        auto *Position = Workspace.findChild<QWidget *>("status.serverPath");
        return (!Overlay || !Overlay->isVisible()) && Position && Position->isVisible();
    }, 6000));
    if (const auto Shot = qEnvironmentVariable("HC_H1_SHOT"); !Shot.isEmpty()) {
        QTest::qWait(300);
        CHECK(Workspace.grab().save(Shot));
    }
    QTest::keyClick(View->Backend()->widget(), Qt::Key_Home, Qt::ControlModifier);
    CHECK(QTest::qWaitFor([&] { return View->property("remoteStart").toLongLong() == 0; }, 6000));
    CHECK(View->property("remoteLine").toLongLong() == 0);
    const auto Language = View->currentLanguage();
    Workspace.setProperty("hc.quickPreview", true);
    auto Quick = [&] { return Workspace.Handle({{"action", "openHost"}, {"path", URI}, {"readPrefix", Prefix}}); };
    auto Old = Quick().value("documentId");
    for (int I = 0; I < 8; ++I) CHECK(Quick()["replacing"].toBool());
    const bool Switched = QTest::qWaitFor([&] {
        if (!Ready() || Workspace.Snapshot()["documents"].toArray().first().toObject()["documentId"] == Old) return false;
        for (auto *Current : Workspace.findChildren<QTextView *>())
            if (!Current->property("remoteStart").isValid() && Current->isContentTruncated()) return true;
        return false;
    }, 12000);
    if (!Switched) qWarning() << Workspace.Snapshot()["documents"].toArray().first().toObject()["error"];
    CHECK(Switched);
    QFile Local(D.filePath("app.log"));
    CHECK(Local.open(QIODevice::WriteOnly));
    CHECK(Local.write("2026-12-24 10:58:10 INFO  request 200 /api/items 12ms\n") > 0);
    Local.close();
    QWidget LocalFrame;
    DocumentWorkspaceWidget LocalView(D.filePath("local"), true, &LocalFrame);
    CHECK(!LocalView.Handle({{"action", "openHost"}, {"path", Local.fileName()}}).contains("error"));
    CHECK(QTest::qWaitFor([&] {
        return LocalView.Snapshot()["documents"].toArray().at(0).toObject()["lifecycle"] == "ready";
    }, 6000));
    auto *LocalText = LocalView.findChild<QTextView *>();
    CHECK(LocalText && LocalText->currentLanguage() == Language);
    qInfo() << "log language local/remote" << LocalText->currentLanguage() << Language;
    return 0;
}
