#pragma once

/// 모듈
#include "harness.hpp"
#include "test.hpp"
#include "peerTree.hpp"

/// 고유 라이브러리
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "UniqueLibs/document/remoteDocument.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/storage/read.hpp"
#include "commonLibs/Qt/sha256.hpp"
#include "commonLibs/remote/view/ranges.hpp"
#include "commonLibs/storage/materializedContent.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QProcess>
#include <QAbstractButton>
#include <QPushButton>
#include <QToolButton>
#include <QTreeView>
#include <QLabel>
#include <QBuffer>
#include <QPdfWriter>
#include <QPainter>
#include <QTemporaryFile>
#include <QMessageBox>
#include <QMenu>
#include <QTimer>
#include <QLineEdit>
#include "UniqueLibs/settings/singleInstance.hpp"
#include <QScopeGuard>
#include <QtTest>

namespace hc::remote::test
{
    // HC 역할의 별도 프로세스에서만 로그인하고 편집기가 열린 뒤 종료한다.
    inline int HostProcess(QString Directory, QString Id)
    {
        Harness Host(Directory);
        Host.save_ = qEnvironmentVariableIsSet("HC_TEST_REMEMBER_SERVER");
        CHECK(Host.Run({"open", Id}).kind_ == Kind::Response);
        fputs("ready\n", stdout);
        fflush(stdout);
        return getchar() == 'q' ? 0 : 1;
    }

    inline int Editor(const QString &Directory, const QString &Id, QString Mode)
    {
        QProcess Host;
        Host.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        Host.start(QCoreApplication::applicationFilePath(), {"host", Directory, Id});
        CHECK(Host.waitForStarted(5000) && Host.waitForReadyRead(15000));
        CHECK(Host.readLine().trimmed() == "ready");
        Harness Inspect(Directory);
        auto Close = qScopeGuard([&] { Inspect.Shutdown(); });
        Endpoint Server{std::shared_ptr<Client>(&Inspect.client_, [](Client *) {}), Id};
        auto Reader = MakeReader(Server);
        const bool Korean = Mode == "legacy";
        auto Root = *Parse("sftp://" + Id + "/");
        auto Target = *Child(Root, Korean ? QByteArray::fromHex("c7d1b1db2e747874") :
            Mode == "denied" ? QByteArray("denied.yml") : Mode == "retry" ? QByteArray("retry.yml") : QByteArray("config.yml"));
        auto Path = Uri(Target);
        document::DocumentWorkspaceWidget Workspace(Directory + "/recovery", false);
        Workspace.resize(1440, 900);
        Workspace.show();
        Workspace.resize(1440, 900);
        auto Open = Workspace.Handle({{"action", "open"}, {"path", Path}});
        CHECK(!Open.contains("error"));
        auto State = [&] { return Workspace.Snapshot()["documents"].toArray().at(0).toObject(); };
        auto Send = [&](QString Action, QString Text = {}) {
            return Workspace.Handle({{"action", Action}, {"documentId", Open["documentId"]}, {"text", Text}});
        };
        CHECK(QTest::qWaitFor([&] { return State()["lifecycle"] == "ready"; }, 8000));
        Host.write("q");
        CHECK(Host.waitForFinished(5000) && Host.exitCode() == 0);
        if (Mode == "tree") {
            CHECK(hc::settings::SingleInstance::Paths({"hc", Uri(Root)}).at(0).toObject()["path"] == Uri(Root));
            // SSH 서버도 다른 PC 와 같은 트리와 메뉴를 쓴다. 문서가 있는 서버만 자리 하나로 보인다.
            PeerTree T;
            T.root_ = Uri(Root);
            T.Bind(Workspace);
            CHECK(PeerTree::Wait([&] { return T.Rows({}).size() == 257; }));
            CHECK(T.Top() == QStringList{"빌드 서버"} && T.tree_->currentIndex() == T.At("config.yml"));
            auto *Filter = T.panel_->findChild<QLineEdit *>("explorerFilter");
            CHECK(Filter);
            Filter->setText("file24?");
            CHECK(PeerTree::Wait([&] { return T.Rows({}).size() == 10; }));
            Filter->clear();
            CHECK(PeerTree::Wait([&] { return T.Rows({}).size() == 257; }));
            // 서버에는 휴지통이 없다. 되돌릴 수 없는 일이라 기본 단추는 취소다.
            T.answer_ = [](QMessageBox *Question) {
                const bool Good = Question->text().contains("되돌릴 수 없습니다") && Question->defaultButton() == Question->button(QMessageBox::Cancel);
                Question->button(Good ? QMessageBox::Yes : QMessageBox::Cancel)->click();
            };
            T.Menu({}, "새 폴더…");
            CHECK(T.Type("h1-test"));
            CHECK(PeerTree::Wait([&] { return T.At("h1-test").isValid() && T.tree_->currentIndex() == T.At("h1-test"); }));
            T.tree_->expand(T.At("h1-test"));
            T.tree_->collapse(T.At("h1-test"));
            T.tree_->expand(T.At("h1-test"));
            CHECK(PeerTree::Wait([&] { return T.Rows("h1-test").size() == 257; }));
            T.Menu("h1-test", "이름 바꾸기");
            CHECK(T.Type("h1-renamed"));
            CHECK(PeerTree::Wait([&] { return T.At("h1-renamed").isValid() && !T.At("h1-test").isValid(); }));
            CHECK(T.tree_->isExpanded(T.At("h1-renamed")));
            T.Menu("h1-renamed", "영구 삭제…");
            CHECK(PeerTree::Wait([&] { return !T.At("h1-renamed").isValid(); }));
            CHECK(!Server.Stat(*Child(Root, "h1-renamed"), {}).HasValue());
            T.Menu({}, "새 파일…");
            CHECK(T.Type("h1-empty.txt"));
            CHECK(PeerTree::Wait([&] { return T.At("h1-empty.txt").isValid(); }));
            auto Empty = Server.Stat(*Child(Root, "h1-empty.txt"), {});
            CHECK(Empty.HasValue() && Empty.Value().size_ == 0);
            CHECK(Workspace.OpenWorkspace(Uri(Root)));
            CHECK(QTest::qWaitFor([&] { return Workspace.WorkspaceRoot() == Uri(Root); }, 8000));
            const auto Settings = *Child(*Child(Root, ".multiroot"), "hypereditor.json");
            CHECK(QTest::qWaitFor([&] {
                auto File = Server.Stat(Settings, {});
                return File.HasValue() && File.Value().size_ > 0;
            }, 8000));
            if (const auto Shot = qEnvironmentVariable("HC_H1_SHOT"); !Shot.isEmpty()) {
                CHECK(QTest::qWaitFor([&] {
                    auto *Overlay = Workspace.findChild<QWidget *>("documentProgressOverlay");
                    return !Overlay || !Overlay->isVisible();
                }, 6000));
                QTest::qWait(300);
                CHECK(Workspace.grab().save(Shot));
            }
            return 0;
        }
        CHECK(!Send("replaceText", Korean ? QString("한글!\r\n") : QString("port: 8081\r\n")).contains("error"));
        CHECK(QTest::qWaitFor([&] { return State()["dirty"].toBool(); }, 3000));
        if (Mode == "checkpoint") {
            Workspace.Checkpoint();
            CHECK(QTest::qWaitFor([&] {
                return Workspace.IsIdle() && !QDir(Directory + "/recovery").entryList({"*.snapshot.json"}).isEmpty();
            }, 8000));
            return 0;
        }
        if (Mode == "editor") {
            PeerTree T;
            T.root_ = Uri(Root);
            T.Bind(Workspace);
            CHECK(QTest::qWaitFor([&] {
                auto *PathField = Workspace.findChild<QWidget *>("status.serverPath");
                return T.Rows({}).size() == 257 && PathField && PathField->isVisible() &&
                    PathField->accessibleName().contains("/config.yml") && Workspace.windowTitle().contains("config.yml *");
            }, 8000));
            if (const auto Shot = qEnvironmentVariable("HC_H1_SHOT"); !Shot.isEmpty()) {
                CHECK(QTest::qWaitFor([&] {
                    auto *Overlay = Workspace.findChild<QWidget *>("documentProgressOverlay");
                    return !Overlay || !Overlay->isVisible();
                }, 6000));
                QTest::qWait(300);
                CHECK(Workspace.grab().save(Shot));
            }
        }
        if (Mode == "loststat") {
            document::RemoteDocument Doc;
            Doc.server_ = Server;
            Doc.path_ = Path;
            const QByteArray Bytes("\xef\xbb\xbfport: 8080\r\n");
            CHECK(!Doc.Save(Path, {}, QByteArray(32, 'a'), {}, "changed", {}).HasValue());
            CHECK(Doc.Save(Path, {}, hc::crypto::Sha256::Hash(Bytes), {}, Bytes, {}).HasValue());
            auto Item = Reader->Resolve(Target, {}).get();
            CHECK(Item.HasValue());
            storage::ProviderContentSource Source(Reader, Item.Value());
            ViewRanges Ranges(Bytes.size(), {});
            auto Read = Ranges.ReadAll(&Source, [&](QByteArrayView) {
                return Doc.Save(Path, Item.Value(), hc::crypto::Sha256::Hash(Bytes), {}, Bytes + "# changed", {}).HasValue();
            }, {});
            CHECK(!Read.HasValue() && Read.Failure().category_ == storage::ErrorCategory::StaleRevision);
            return 0;
        }
        if (Mode == "conflict") {
            document::RemoteDocument Peer;
            Peer.server_ = Server;
            Peer.path_ = Path;
            CHECK(Peer.Save(Path, {}, {}, {}, "\xef\xbb\xbfport: 8082\r\n", {}, true).HasValue());
        }
        CHECK(!Send("save").contains("error"));
        if (Mode == "conflict" || Mode == "denied" || Mode == "retry") {
            const auto Name = Mode == "retry" ? "remoteReconnect" : Mode == "conflict" ? "remoteConflict" : "remotePermission";
            CHECK(QTest::qWaitFor([&] { return Workspace.findChild<QWidget *>(Name) != nullptr; }, 10000));
            auto *Issue = Workspace.findChild<QWidget *>(Name);
            CHECK(State()["dirty"].toBool());
            QTest::qWait(100);
            CHECK(Issue->isVisible());
            if (Mode == "conflict") {
                int Count = 0;
                for (auto *Label : Issue->findChildren<QLabel *>())
                    if (Label->text() == "크기" || Label->text() == "수정한 시각") {
                        CHECK(Label->font().bold());
                        ++Count;
                    }
                CHECK(Count == 2);
            } else if (Mode == "denied") {
                bool Found = false;
                for (const auto *Label : Issue->findChildren<QLabel *>())
                    if (Label->text().size() == 10 && Label->text().startsWith('-')) {
                        CHECK(QFontInfo(Label->font()).pixelSize() == 14);
                        Found = true;
                    }
                CHECK(Found);
            }
            if (const auto Shot = qEnvironmentVariable("HC_H1_SHOT"); !Shot.isEmpty())
                CHECK((Mode == "retry" ? Workspace.grab() : Issue->grab()).save(Shot));
            if (Mode == "retry") {
                auto *StateLabel = Workspace.findChild<QWidget *>("status.state");
                CHECK(StateLabel && StateLabel->accessibleName().contains("미저장") && !StateLabel->accessibleName().contains("실패"));
                CHECK(!Send("replaceText", "port: 8083\r\n").contains("error"));
                CHECK(QTest::qWaitFor([&] { return !State()["dirty"].toBool(); }, 12000));
            } else {
                auto *Action = Issue->findChild<QAbstractButton *>(Mode == "conflict" ? "remoteOverwrite" : "remoteCancel");
                CHECK(Action);
                Action->click();
                if (Mode == "denied") {
                    CHECK(State()["dirty"].toBool());
                    return 0;
                }
            }
        }
        CHECK(QTest::qWaitFor([&] { return !State()["saving"].toBool(); }, 8000));
        if (State()["dirty"].toBool()) qWarning() << State()["error"] << State()["saveState"];
        CHECK(!State()["dirty"].toBool());
        auto Entry = Reader->Resolve(Target, {}).get();
        CHECK(Entry.HasValue());
        CHECK((std::stoi(Entry.Value().hints_.at("posix.mode")) & 0777) == 0755);
        storage::ProviderContentSource Source(Reader, Entry.Value());
        auto Data = ReadRange(Source, 0, int(Entry.Value().size_), {});
        CHECK(Data.HasValue());
        CHECK(Data.Value() == (Korean ? QByteArray::fromHex("c7d1b1db210d0a") : Mode == "retry" ? QByteArray("\xef\xbb\xbfport: 8083\r\n") : QByteArray("\xef\xbb\xbfport: 8081\r\n")));
        if (Mode == "editor") {
            // Feed the production readers real encoded bytes through the same SFTP provider.
            QByteArray Png, Pdf;
            QBuffer ImageBuffer(&Png), PdfBuffer(&Pdf);
            CHECK(ImageBuffer.open(QIODevice::WriteOnly) && PdfBuffer.open(QIODevice::WriteOnly));
            QImage Image(8, 8, QImage::Format_RGB32);
            Image.fill(Qt::red);
            CHECK(Image.save(&ImageBuffer, "PNG"));
            {
                QPdfWriter Writer(&PdfBuffer);
                QPainter Canvas(&Writer);
                Canvas.drawRect(16, 16, 128, 128);
            }
            for (const auto &Name : {QByteArray("photo.png"), QByteArray("page.pdf"), QByteArray("readme.md")}) {
                const auto UriText = Uri(*Child(Root, Name));
                const auto Bytes = Name.endsWith("png") ? Png : Name.endsWith("pdf") ? Pdf : QByteArray("# Markdown\r\n");
                document::RemoteDocument Upload;
                Upload.server_ = Server;
                auto Saved = Upload.Save(UriText, {}, {}, {}, Bytes, {});
                CHECK(Saved.HasValue() && Saved.Value().receipt_.destinationCommitted_);
                auto Doc = document::RemoteDocument::Start(&Workspace, UriText, {}, {});
                CHECK(Doc && Doc->open_ && QTest::qWaitFor([&] { return Doc->open_->result_.isFinished(); }, 8000));
                QString Temporary;
                {
                    auto Input = Doc->Read({}, true, false, {}, {});
                    CHECK(Input.HasValue());
                    if (Name.endsWith("md")) {
                        CHECK(Input.Value().bytes_ == Bytes && !Doc->local_);
                        continue;
                    }
                    CHECK(Doc->local_ && Input.Value().viewId_ == (Name.endsWith("pdf") ? "pdf" : "image"));
                    Temporary = Doc->local_->fileName();
                    CHECK(QFileInfo::exists(Temporary));
                }
                Doc.reset();
                CHECK(!QFileInfo::exists(Temporary));
            }
        }
        CHECK(Inspect.inputs_ == 0 && Inspect.hosts_ == 0);
        return 0;
    }
}
