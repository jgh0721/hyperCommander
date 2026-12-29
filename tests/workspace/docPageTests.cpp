#include "UniqueLibs/documentTabs.hpp"
#include "UniqueLibs/nativeMaterializer.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include "../nativeTestInput.hpp"
#include "UniqueLibs/productTheme.hpp"
#include <fmstyle/ThemeManager.h>
#include <QStackedWidget>
#include <QPdfWriter>
#include <QPainter>
#include <fmwidgets/StatusBand.h>
#include <fmwidgets/Button.h>
#include <QApplication>
#include <QHBoxLayout>
#include <QTemporaryDir>
#include <QUuid>
#include <QScreen>
#include <QJsonDocument>
#include <QJsonArray>

using namespace hc::document;
using namespace hc::plugins;
using namespace hc::storage;

namespace
{
    using State = DocumentTab::State;
    Locator Location(const QString& Path) { return {LocatorKind::Local, QDir::toNativeSeparators(Path).toStdString()}; }
    bool Write(const QString& Path, const QByteArray& Data)
    {
        QFile File(Path);
        return File.open(QIODevice::WriteOnly) && File.write(Data) == Data.size() && File.flush();
    }
    QByteArray Read(const QString& Path)
    {
        QFile File(Path);
        return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray{};
    }
    QJsonObject Record(DocumentTab* Tab)
    {
        const auto Items = Tab->Details().documentState_["documents"].toArray();
        return Items.isEmpty() ? QJsonObject{} : Items.first().toObject();
    }
    bool Wait(const std::function<bool()>& Done, int Ms = 20000)
    {
        return QTest::qWaitFor(Done, Ms);
    }
    bool Opened(DocumentTab* Tab)
    {
        Wait([&] { return Tab->CurrentState() != State::Opening && Tab->CurrentState() != State::Dormant
            && Tab->CurrentState() != State::Parked; });
        if (Tab->CurrentState() == State::Open || Tab->CurrentState() == State::ReadOnly) return true;
        qWarning() << Tab->Error() << Tab->StatusLeft() << Record(Tab);
        return false;
    }
    bool Edit(DocumentTab* Tab, const QString& Text)
    {
        const auto Before = Record(Tab).value("revision");
        const bool Done = Tab->Send({{"action", "replaceText"}, {"text", Text}}) &&
            Wait([&] { return Tab->Dirty() && !Tab->Busy() && Record(Tab)["revision"] != Before; });
        if (!Done) qWarning() << "edit" << Tab->Error() << Tab->StatusLeft() << Record(Tab);
        return Done;
    }
    bool ClickBar(QWidget& Pane, int FromRight)
    {
        const auto Foreground = reinterpret_cast<HWND>(Pane.winId());
        POINT Point{qRound((Pane.width() - FromRight) * Pane.devicePixelRatioF()), qRound(20 * Pane.devicePixelRatioF())};
        if (!ClientToScreen(Foreground, &Point) || GetForegroundWindow() != Foreground
            || GetAncestor(WindowFromPoint(Point), GA_ROOT) != Foreground) return false;
        if (!SetCursorPos(Point.x, Point.y)) return false;
        INPUT Clicks[2]{};
        Clicks[0].type = Clicks[1].type = INPUT_MOUSE;
        Clicks[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        Clicks[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        return SendInput(2, Clicks, sizeof(INPUT)) == 2;
    }
    void Shot(QWidget& Window, const QString& Name)
    {
        const auto Folder = qEnvironmentVariable("HC_UI_ARTIFACT_DIR");
        if (!Folder.isEmpty()) Window.screen()->grabWindow(Window.winId()).save(Folder + "/" + Name + ".png");
    }
}

class DocPageTests final : public QObject
{
    Q_OBJECT
    PluginViewerOptions viewer_;
    QTemporaryDir data_;
    std::unique_ptr<QtPluginViewerController> controller_;

private slots:
    void initTestCase()
    {
        QVERIFY(QGuiApplication::platformName() == "windows" && !qEnvironmentVariableIsEmpty("HC_UI_LOCAL_ROOT"));
        auto& Theme = fm::style::ThemeManager::instance();
        Theme.setDesign(hc::theme::ProductDesign);
        Theme.install(*qApp);
        Theme.setUiFontPx(15);
        const auto Scheme = qEnvironmentVariable("HC_UI_SCHEME", "light");
        Theme.setScheme(Scheme == "dark" ? fm::style::ThemeManager::Scheme::Dark : fm::style::ThemeManager::Scheme::Light);
        const auto Config = qApp->property("documentViewsConfigDir").toString();
        const QJsonObject General{{"themeMode", Scheme}};
        QVERIFY(Write(Config + "/HyperCommander.json", QJsonDocument(QJsonObject{{"general", General}}).toJson()));
        QVERIFY(data_.isValid());
        const auto App = QCoreApplication::applicationDirPath();
        viewer_.executable_ = App + "/hc-plugin-host-x64.exe";
        viewer_.manifestPath_ = App + "/" + hc::layout::HyperViewerPackage + "/hyperviewer.json";
        auto Checked = InspectManifestFile(viewer_.manifestPath_);
        QVERIFY2(Checked.HasValue(), Checked.HasValue() ? "" : Checked.Failure().code_.c_str());
        viewer_.binaryPath_ = Checked.Value().binaryPath_;
        const auto& Manifest = Checked.Value().manifest_;
        viewer_.approval_ = {Manifest, true, false, Manifest.permissions_};
        controller_ = std::make_unique<QtPluginViewerController>(nullptr, [this] { return MakeNativeMaterializer(data_.path().toStdString()); });
    }

    void cleanup() { QVERIFY(Wait([&] { return controller_->IsIdle(); })); }

    void libraryPdfBinding()
    {
        const auto Path = data_.filePath("library.pdf");
        {
            QPdfWriter Writer(Path);
            QPainter Painter(&Writer);
            for (int I = 0; I < 5; ++I) {
                if (I) QVERIFY(Writer.newPage());
                Painter.drawText(200,400,QString::number(I + 1));
            }
        }
        DocumentTabs Tabs(controller_.get(),viewer_);
        QStackedWidget Pane;
        auto* Tab = Tabs.Open(Location(Path),{},&Pane);
        QVERIFY(Tab);
        Pane.addWidget(Tab);
        QSignalSpy Updates(Tab,&DocumentTab::bookChanged);
        QJsonObject Config{{"kind","pdf"},{"version",1},{"binding","old"},{"volumeId","v1"},
            {"next",QJsonObject{{"volumeId","v2"},{"cover",QString(410000,'x')}}}};
        Tab->ConfigureBook(Config);
        Config["binding"] = "new";
        Config["position"] = QJsonObject{{"page",2}};
        Tab->ConfigureBook(Config);
        Pane.resize(810,790);
        Pane.show();
        QVERIFY(Opened(Tab));
        const auto Last = [&] { return Updates.isEmpty() ? QJsonObject{} : Updates.last().first().toJsonObject(); };
        QVERIFY(Wait([&] { return Last()["ready"].toBool(); }));
        QCOMPARE(Last()["position"].toObject()["page"].toInt(),2);
        for (const auto& Arguments : Updates) QCOMPARE(Arguments.first().toJsonObject()["binding"].toString(), "new");
        QVERIFY(Tab->StatusLeft().contains("3 / 5"));
        QVERIFY(Tab->Send({{"action","hostKey"},{"id","image.volumeNext"}}));
        QVERIFY(Wait([&] { return Last()["event"].toObject()["action"] == "book.step"; }));
        const auto Event = Last()["event"].toObject();
        Tab->AcknowledgeBook("old",Event["seq"].toInt());
        Tab->AcknowledgeBook("new",Event["seq"].toInt()+1);
        QVERIFY(Wait([&] { return !Tab->Busy(); }));
        QCOMPARE(Last()["event"].toObject(),Event);
        Tab->AcknowledgeBook("new",Event["seq"].toInt());
        QVERIFY(Wait([&] { return Last()["event"].toObject().isEmpty(); }));
        auto* Surface = Tab->findChild<QtPluginViewerSurface*>();
        QVERIFY(Surface);
        Surface->ForceStop();
        QVERIFY(Wait([&] { return Tab->CurrentState() == State::Disconnected; }));
        Config["binding"] = "retry";
        Tab->ConfigureBook(Config);
        Tab->Retry();
        // 복구 사본을 확인하는 동안에는 다시 열기를 미룬다.
        QVERIFY(Wait([&] { return Tab->CurrentState() != State::Disconnected; }));
        QVERIFY(Opened(Tab));
        QVERIFY(Wait([&] { return Last()["ready"].toBool() && Last()["binding"] == "retry"; }));
        Shot(Pane,"book-pdf");
    }

    void editAndSave()
    {
        const auto Path = data_.filePath("original.txt");
        QVERIFY(Write(Path, "initial"));
        DocumentTabs Tabs(controller_.get(), viewer_);
        QStackedWidget Pane;
        auto* Tab = Tabs.Open(Location(Path), {}, &Pane);
        QVERIFY(Tab);
        Pane.addWidget(Tab);
        QCOMPARE(Tabs.Open(Location(Path.toUpper()), {}, nullptr), Tab);
        QVERIFY(!Tab->Running());
        Pane.resize(900, 480);
        Pane.show();
        QVERIFY(Opened(Tab));
        QVERIFY(!Tab->SessionId().isEmpty());
        QVERIFY(Edit(Tab, "draft"));
        QCOMPARE(Tab->Header(), QStringLiteral("original.txt •"));
        QVERIFY(Tab->Save());
        Pane.hide();
        QVERIFY(Wait([&] { return !Tab->Dirty() && Read(Path) == "draft"; }));
        Pane.show();
        QVERIFY(Edit(Tab, "pending"));
        QVERIFY(Write(Path, "external update"));
        QVERIFY(Wait([&] { return Tab->CurrentState() == State::ExternalChange; }));
        QVERIFY(Tab->Save());
        QVERIFY(Wait([&] { return Record(Tab)["saveState"] == "conflict" || Record(Tab)["saveState"] == "failed"; }));
        QCOMPARE(Read(Path), QByteArray("external update"));
        QVERIFY(Tab->Dirty());
        const auto Copy = data_.filePath("copy.txt");
        QVERIFY(Tab->SaveAs(Copy));
        QVERIFY(Wait([&] { return !Tab->Dirty() && Read(Copy) == "pending"; }));
        QCOMPARE(Tabs.Find(Location(Copy)), Tab);
        QCOMPARE(Read(Path), QByteArray("external update"));
    }

    void readOnly()
    {
        const auto Path = data_.filePath("read-only.txt");
        QVERIFY(Write(Path, "protected"));
        const auto Set = [&](DWORD Value) { return SetFileAttributesW(QDir::toNativeSeparators(Path).toStdWString().c_str(), Value); };
        QVERIFY(Set(FILE_ATTRIBUTE_READONLY));
        auto Reset = qScopeGuard([&] { Set(FILE_ATTRIBUTE_NORMAL); });
        DocumentTabs Tabs(controller_.get(), viewer_);
        QStackedWidget Pane;
        auto* Tab = Tabs.Open(Location(Path), {}, &Pane);
        Pane.addWidget(Tab);
        Pane.show();
        QVERIFY(Opened(Tab));
        QVERIFY(Tab->CurrentState() == State::ReadOnly);
        QVERIFY(!Tab->Save());
        QVERIFY(Tab->CurrentState() == State::SaveFailed);
        QCOMPARE(Read(Path), QByteArray("protected"));
    }

    void saveFailure()
    {
        const auto Path = data_.filePath("denied.txt");
        QVERIFY(Write(Path, "protected"));
        DocumentTabs Tabs(controller_.get(), viewer_);
        QStackedWidget Pane;
        auto* Tab = Tabs.Open(Location(Path), {}, &Pane);
        Pane.addWidget(Tab);
        Pane.show();
        QVERIFY(Opened(Tab));
        QVERIFY(Edit(Tab, "unsaved"));
        const auto Native = QDir::toNativeSeparators(Path).toStdWString();
        QVERIFY(SetFileAttributesW(Native.c_str(), FILE_ATTRIBUTE_READONLY));
        auto Reset = qScopeGuard([&] { SetFileAttributesW(Native.c_str(), FILE_ATTRIBUTE_NORMAL); });
        QVERIFY(Tab->Save());
        const bool Failed = Wait([&] { return Tab->CurrentState() == State::SaveFailed || Tab->CurrentState() == State::ExternalChange; });
        if (!Failed) qWarning() << Tab->Error() << Tab->StatusLeft() << Read(Path) << Record(Tab);
        QVERIFY(Failed);
        QVERIFY(Tab->Dirty());
        QCOMPARE(Read(Path), QByteArray("protected"));
        qInfo() << "read-only save" << Tab->Error() << Record(Tab)["saveState"];
    }

    void parkWait_data()
    {
        QTest::addColumn<bool>("Hurry");
        QTest::newRow("wait") << false;
        QTest::newRow("hurry") << true;
    }

    void parkWait()
    {
        QFETCH(bool, Hurry);
        DocumentTabs Tabs(controller_.get(), viewer_);
        QStackedWidget Pane;
        auto* Tab = Tabs.Open(Location(data_.filePath("wait.txt")), {}, &Pane, [Hurry](const Locator&, OperationContext Context)
            -> Result<HostedViewerSession::DocumentInput> {
            for (int I = 0; I < (Hurry ? 150 : 60) && !Context.stopToken_.stop_requested(); ++I) QThread::msleep(100);
            return Error{ErrorCategory::Unavailable, "test-offline"};
        });
        Pane.addWidget(Tab);
        Pane.show();
        QVERIFY(Wait([&] { return Tab->Running(); }));
        QSignalSpy Delay(&Tabs, &DocumentTabs::waitRequired), Done(&Tabs, &DocumentTabs::parkFinished);
        QElapsedTimer Clock; Clock.start();
        QVERIFY(Tabs.ParkAll());
        QVERIFY(Wait([&] { return !Delay.isEmpty(); }, 8000));
        QVERIFY(Clock.elapsed() >= 4800);
        if (Hurry) Tabs.ContinueParking(true);
        QVERIFY(Wait([&] { return !Done.isEmpty(); }, Hurry ? 3000 : 20000));
        QCOMPARE(Delay.size(), 1);
        QCOMPARE(Tabs.Unparkable().size(), 1);
        QCOMPARE(Tabs.Unparkable().first(), Tab);
    }

    void allDirty()
    {
        DocumentTabs Tabs(controller_.get(), viewer_, nullptr, 1);
        QStackedWidget Pane;
        Pane.show();
        const auto FirstPath = data_.filePath("first.txt"), SecondPath = data_.filePath("second.txt");
        QVERIFY(Write(FirstPath, "one") && Write(SecondPath, "two"));
        auto* First = Tabs.Open(Location(FirstPath), {}, &Pane);
        Pane.addWidget(First);
        QVERIFY(Opened(First));
        QVERIFY(Edit(First, "changed"));
        auto* Second = Tabs.Open(Location(SecondPath), {}, &Pane);
        Pane.addWidget(Second);
        Pane.setCurrentWidget(Second);
        QVERIFY(Opened(Second));
        QVERIFY(First->Running() && First->Dirty());
        QVERIFY(First->Save());
        QVERIFY(Wait([&] { return First->CurrentState() == State::Parked; }));
        QCOMPARE(Read(FirstPath), QByteArray("changed"));
        QVERIFY(Second->Running());
        QSignalSpy Closed(Second, &DocumentTab::closeRequested);
        QVERIFY(Second->RequestClose());
        QVERIFY(Wait([&] { return !Closed.isEmpty(); }));
    }

    void ninth()
    {
        DocumentTabs Tabs(controller_.get(), viewer_);
        QStackedWidget Pane;
        Pane.resize(800, 480);
        Pane.show();
        QList<DocumentTab*> Open;
        for (int I = 0; I < 9; ++I) {
            const auto Path = data_.filePath(QString("tab%1.txt").arg(I));
            QVERIFY(Write(Path, "file"));
            auto* Tab = Tabs.Open(Location(Path), {}, &Pane);
            Open.append(Tab);
            Pane.addWidget(Tab);
            Pane.setCurrentWidget(Tab);
            QVERIFY(Opened(Tab));
            if (!I) QVERIFY(Edit(Tab, "preserve"));
        }
        QVERIFY(Wait([&] { return Open[1]->CurrentState() == State::Parked; }));
        QCOMPARE(std::count_if(Open.begin(), Open.end(), [](auto* Tab) { return Tab->Running(); }), 8);
        QVERIFY(Open[0]->Running() && Open[0]->Dirty());
        const auto Session = Open[1]->SessionId();
        Pane.setCurrentWidget(Open[1]);
        QVERIFY(Opened(Open[1]));
        QCOMPARE(Open[1]->SessionId(), Session);
        QVERIFY(Wait([&] { return !Open[2]->Running(); }));
        QSignalSpy Done(&Tabs, &DocumentTabs::parkFinished);
        QVERIFY(Tabs.ParkAll());
        QVERIFY(Wait([&] { return Done.size() == 1; }));
        for (auto* Tab : Tabs.Unparkable())
            qWarning() << "park" << Tab->Header() << Tab->Error() << Tab->StatusLeft()
                       << Tab->Details().documentState_["sessionResult"] << Record(Tab);
        QVERIFY(Tabs.Unparkable().isEmpty());
        for (auto* Tab : Open) QVERIFY(!Tab->Running());
        QCOMPARE(Read(data_.filePath("tab0.txt")), QByteArray("file"));
        Pane.setCurrentWidget(Open[0]);
        Tabs.Resume();
        QVERIFY(Opened(Open[0]));
        QVERIFY(Open[0]->Dirty());
        QVERIFY(Open[0]->Save());
        QVERIFY(Wait([&] { return !Open[0]->Dirty() && Read(data_.filePath("tab0.txt")) == "preserve"; }));
        QSignalSpy Discarded(Open[1], &DocumentTab::closeRequested);
        QVERIFY(Open[1]->DiscardParked());
        QVERIFY(Wait([&] { return Discarded.size() == 1; }));
        QVERIFY(Open[1]->SessionId().isEmpty());
    }

    void crashRestore_data()
    {
        QTest::addColumn<bool>("Flush");
        QTest::newRow("timer") << false;
        QTest::newRow("shutdown") << true;
    }

    void crashRestore()
    {
        QFETCH(bool, Flush);
        const auto Path = data_.filePath("crash.txt");
        QVERIFY(Write(Path, "base"));
        DocumentTabs Tabs(controller_.get(), viewer_);
        QStackedWidget Pane;
        auto* Tab = Tabs.Open(Location(Path), {}, &Pane);
        Pane.addWidget(Tab);
        Pane.resize(900, 480);
        Pane.show();
        QVERIFY(Opened(Tab));
        QVERIFY(Edit(Tab, "checkpoint"));
        QElapsedTimer WriteTime;
        WriteTime.start();
        if (Flush) Tabs.CheckpointNow();
        const auto Id = Tab->SessionId();
        const auto Root = Tab->Details().documentState_["recoveryRoot"].toString();
        QVERIFY(Wait([&] {
            const auto Manifest = QJsonDocument::fromJson(Read(Root + "/sessions/" + Id + ".json")).object();
            const auto Items = Manifest["documents"].toArray();
            return !Items.isEmpty() && !Items.first().toObject()["snapshot"].toString().isEmpty();
        }));
        qInfo() << "checkpoint after observed edit (ms)" << WriteTime.elapsed();
        const auto First = Tab->Details().host_.processId_;
        auto* Surface = Tab->findChild<QtPluginViewerSurface*>();
        QVERIFY(Surface && First);
        Surface->ForceStop();
        QVERIFY(Wait([&] { return Tab->CurrentState() == State::Disconnected; }));
        QVERIFY(Tab->Dirty());
        auto* Notice = Tab->findChild<fm::ui::StatusBand*>();
        QVERIFY(Notice);
        QVERIFY2(Wait([&] { return Notice->detail().contains(QStringLiteral("보관해 두었습니다")); }, 5000), qPrintable(Notice->detail()));
        QVERIFY(!Notice->detail().contains(QStringLiteral("프로세스")));
        QTest::qWait(150);
        Shot(Pane, "disconnected");
        QVERIFY(Tabs.Unparkable().isEmpty());
        Tab->Retry();
        QVERIFY(Opened(Tab));
        QCOMPARE(Tab->SessionId(), Id);
        QVERIFY(Tab->Details().host_.processId_ != First);
        QVERIFY(Tab->Dirty());
        QCOMPARE(Read(Path), QByteArray("base"));
        QVERIFY(Tab->Save());
        QVERIFY(Wait([&] { return !Tab->Dirty() && Read(Path) == "checkpoint"; }));
    }

    void crashClean()
    {
        const auto Path = data_.filePath("clean.txt");
        QVERIFY(Write(Path, "original"));
        DocumentTabs Tabs(controller_.get(), viewer_);
        QStackedWidget Pane;
        auto* Tab = Tabs.Open(Location(Path), {}, &Pane);
        Pane.addWidget(Tab);
        Pane.resize(900, 480);
        Pane.show();
        QVERIFY(Opened(Tab));
        auto* Surface = Tab->findChild<QtPluginViewerSurface*>();
        QVERIFY(Surface);
        Surface->ForceStop();
        auto* Notice = Tab->findChild<fm::ui::StatusBand*>();
        QVERIFY(Notice);
        QVERIFY2(Wait([&] { return Notice->detail().contains(QStringLiteral("마지막으로 저장한")); }, 5000), qPrintable(Notice->detail()));
        QTest::qWait(120);
        Shot(Pane, "clean");
        const auto Summary = Notice->detail();
        QVERIFY(!Summary.contains(QStringLiteral("프로세스")));
        Notice->action("details")->click();
        qInfo() << "connection failure" << Tab->Error() << Notice->detail();
        QVERIFY2(Notice->detail().contains(QStringLiteral("프로세스")), qPrintable(Notice->detail()));
        Notice->action("details")->click();
        QCOMPARE(Notice->detail(), Summary);
        Notice->action("retry")->click();
        QVERIFY(Opened(Tab));
        QVERIFY(!Tab->Dirty());
        QCOMPARE(Read(Path), QByteArray("original"));
    }

    void formats_data()
    {
        QTest::addColumn<QString>("Suffix");
        QTest::addColumn<QString>("Expected");
        QTest::newRow("text") << QString("txt") << QString("text");
        QTest::newRow("table") << QString("csv") << QString("text");
        QTest::newRow("image") << QString("png") << QString("image");
        QTest::newRow("pdf") << QString("pdf") << QString("pdf");
    }

    void formats()
    {
        QFETCH(QString, Suffix);
        QFETCH(QString, Expected);
        const auto Path = data_.filePath("sample." + Suffix);
        if (Suffix == "png") {
            QImage Image(220, 170, QImage::Format_RGB32);
            Image.fill(qApp->palette().highlight().color());
            QVERIFY(Image.save(Path));
        } else if (Suffix == "pdf") {
            QPdfWriter Writer(Path);
            QPainter Painter(&Writer);
            Painter.drawText(200, 400, "PhotoNote 1");
            QVERIFY(Writer.newPage());
            Painter.drawText(200, 400, "PhotoNote 2");
        } else QVERIFY(Write(Path, "PhotoNote,version\r\nDesktop,1.5\r\n"));
        DocumentTabs Tabs(controller_.get(), viewer_);
        QStackedWidget Pane;
        auto* Tab = Tabs.Open(Location(Path), {}, &Pane);
        Pane.addWidget(Tab);
        Pane.resize(900, 460);
        Pane.show();
        QVERIFY(Opened(Tab));
        QTest::qWait(400);
        Shot(Pane, Suffix);
        const auto State = Record(Tab)["view"].toObject();
        const auto Controls = State["panelControls"].toArray();
        qInfo() << Suffix << State["visibleChrome"] << Controls;
        QCOMPARE(State["viewId"].toString(), Expected);
        QVERIFY(Controls.contains("reloadDocument") && Controls.contains("editor"));
        QVERIFY(!Controls.contains("mode") && !State["ruler"].toBool() && !State["outlineOpen"].toBool());
        QCOMPARE(Controls.contains("view.zoomIn"), Expected == "pdf" || Expected == "image");
        QCOMPARE(Controls.contains("previous"), Expected == "pdf");
        QVERIFY(State["visibleChrome"].toArray().isEmpty());
    }

    void markdown()
    {
        const auto Path = data_.filePath(QStringLiteral("사용 안내.md"));
        const auto Text = QStringLiteral(
            "# PhotoNote 1.5 사용 안내\r\n\r\nPhotoNote는 이 PC의 사진을 앨범으로 묶어\r\n"
            "보여 줍니다. 사진 파일은 옮기지 않습니다.\r\n\r\n## 새로 바뀐 점\r\n\r\n"
            "- HEIC 사진을 바로 엽니다.\r\n- 썸네일을 미리 읽어 스크롤이 부드럽습니다.\r\n"
            "- 캐시 크기를 설정에서 바꿀 수 있습니다.\r\n\r\n## 처음 시작하기\r\n\r\n"
            "1. **폴더 추가**를 누릅니다.\r\n2. 사진이 있는 폴더를 고릅니다.\r\n"
            "3. 앨범 이름을 적고 **만들기**를 누릅니다.\r\n\r\n## 문제가 생기면\r\n\r\n"
            "`설정 › 진단`에서 기록을 저장해 보내 주세요.");
        QVERIFY(Write(Path, Text.left(100).toUtf8()));
        DocumentTabs Tabs(controller_.get(), viewer_);
        QStackedWidget Pane;
        auto* Tab = Tabs.Open(Location(Path), {}, &Pane);
        Pane.addWidget(Tab);
        Pane.setWindowFlag(Qt::FramelessWindowHint);
        Pane.resize(QSize(1342, 750).boundedTo(Pane.screen()->availableGeometry().size()));
        Pane.move(Pane.screen()->availableGeometry().topLeft());
        Pane.show();
        QVERIFY(Opened(Tab));
        QVERIFY(Edit(Tab, Text));
        QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Pane.winId())));
        QVERIFY(Wait([&] { return !Tab->Busy(); }));
        const auto Markdown = [&] { return Record(Tab)["view"].toObject()["markdown"].toObject(); };
        const bool Rendered = Wait([&] {
            const auto State = Markdown();
            return State["mode"] == "split" && State["renderedRevision"].toInt(-1) >= 0
                && State["renderedRevision"] == State["revision"];
        }, 12000);
        if (!Rendered) qWarning() << Markdown();
        QTest::qWait(1400);
        // WebEngine 자식 창까지 보이도록 이 가상 머신의 화면도 따로 찍는다.
        auto* Screen = Pane.screen();
        const auto Folder = qEnvironmentVariable("HC_UI_ARTIFACT_DIR");
        QVERIFY(!Folder.isEmpty());
        QVERIFY(Screen->grabWindow(0).save(Folder + "/desktop.png"));
        const auto At = Pane.mapToGlobal(QPoint{}) - Screen->geometry().topLeft();
        QVERIFY(Screen->grabWindow(0, At.x(), At.y(), Pane.width(), Pane.height()).save(Folder + "/markdown-visible.png"));
        qInfo() << Tab->Header() << Tab->StatusLeft() << Tab->StatusRight() << Tab->Error();
        Shot(Pane, "markdown");
        QVERIFY(Rendered);
        const auto View = Record(Tab)["view"].toObject();
        qInfo() << "mode" << View["panelControls"] << View["visibleChrome"] << View["outlineOpen"] << View["readOnly"];
        QVERIFY(View["panelControls"].toArray().contains("mode"));
        QVERIFY(!View["ruler"].toBool() && !View["readOnly"].toBool() && !View["outlineOpen"].toBool());
        QVERIFY(View["visibleChrome"].toArray().isEmpty());
        const auto Foreground = reinterpret_cast<HWND>(Pane.winId());
        QVERIFY(ActivateTestWindow(Foreground));
        const auto Click = [&](int FromRight) { return ClickBar(Pane, FromRight); };
        QVERIFY(Click(176));
        QVERIFY(Wait([&] { return Record(Tab)["view"].toObject()["outlineOpen"].toBool(); }, 4000));
        Shot(Pane, "outline");
        QVERIFY(Click(176));
        QVERIFY(Wait([&] { return !Record(Tab)["view"].toObject()["outlineOpen"].toBool(); }, 4000));
        QVERIFY(Click(286));
        QVERIFY(Wait([&] { return Markdown()["mode"] == "source"; }, 4000));
        QVERIFY(Click(Pane.width() - 36));
        QVERIFY(Wait([&] { return !Tab->Dirty(); }, 5000));
        QCOMPARE(Read(Path), Text.toUtf8());
    }

    void openEditor_data()
    {
        QTest::addColumn<int>("Choice");
        QTest::newRow("clean") << 0;
        QTest::newRow("save") << int('S');
        QTest::newRow("saved") << int('O');
        QTest::newRow("cancel") << int(VK_ESCAPE);
    }

    void openEditor()
    {
        QFETCH(int, Choice);
        const auto Name = "panel-" + QUuid::createUuid().toString(QUuid::Id128) + ".txt";
        const auto Path = data_.filePath(Name);
        QVERIFY(Write(Path, "saved text"));
        DocumentTabs Tabs(controller_.get(), viewer_);
        QStackedWidget Pane;
        auto* Tab = Tabs.Open(Location(Path), {}, &Pane);
        Pane.addWidget(Tab);
        Pane.resize(1050, 520);
        Pane.show();
        QVERIFY(Opened(Tab));
        QVERIFY(ActivateTestWindow(reinterpret_cast<HWND>(Pane.winId())));
        if (Choice) QVERIFY(Edit(Tab, "new text"));
        QVERIFY(ClickBar(Pane, 78));
        if (Choice) {
            const auto Pid = Tab->Details().host_.processId_;
            HWND Prompt = nullptr;
            QVERIFY(Wait([&] {
                Prompt = VisibleTestProcessWindow(Pid);
                wchar_t Title[256]{};
                if (Prompt) GetWindowTextW(Prompt, Title, int(std::size(Title)));
                return Prompt && QString::fromWCharArray(Title).contains("HyperEditor");
            }, 5000));
            QVERIFY(ActivateTestWindow(Prompt) && GetForegroundWindow() == Prompt);
            INPUT Keys[4]{};
            for (auto& Key : Keys) Key.type = INPUT_KEYBOARD;
            Keys[0].ki.wVk = Keys[3].ki.wVk = VK_MENU;
            Keys[1].ki.wVk = Keys[2].ki.wVk = WORD(Choice);
            Keys[2].ki.dwFlags = Keys[3].ki.dwFlags = KEYEVENTF_KEYUP;
            const UINT Count = Choice == VK_ESCAPE ? 2 : 4;
            QVERIFY(SendInput(Count, Keys + (Count == 2), sizeof(INPUT)) == Count);
            QVERIFY(Wait([&] { return !IsWindowVisible(Prompt); }, 4000));
            if (Choice == VK_ESCAPE) {
                QVERIFY(Tab->Dirty());
                QCOMPARE(Read(Path), QByteArray("saved text"));
                return;
            }
        }
        struct EditorTarget { QString name_, path_; HWND window_ = nullptr; };
        EditorTarget Editor{Name, QDir::toNativeSeparators(qApp->applicationDirPath() + "/HyperEditor.exe")};
        const bool Launched = Wait([&] {
            EnumWindows([](HWND Window, LPARAM Arg) -> BOOL {
                auto* Target = reinterpret_cast<EditorTarget*>(Arg);
                if (!IsWindowVisible(Window)) return TRUE;
                wchar_t Title[512]{};
                GetWindowTextW(Window, Title, int(std::size(Title)));
                if (!QString::fromWCharArray(Title).contains(Target->name_)) return TRUE;
                DWORD Pid = 0;
                GetWindowThreadProcessId(Window, &Pid);
                HANDLE Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Pid);
                if (!Process) return TRUE;
                wchar_t Exe[1024]{};
                DWORD Count = DWORD(std::size(Exe));
                const bool Match = QueryFullProcessImageNameW(Process, 0, Exe, &Count)
                    && Target->path_.compare(QString::fromWCharArray(Exe), Qt::CaseInsensitive) == 0;
                CloseHandle(Process);
                if (Match) Target->window_ = Window;
                return !Match;
            }, reinterpret_cast<LPARAM>(&Editor));
            return Editor.window_ != nullptr;
        });
        if (!Launched) qWarning() << Tab->Error() << Tab->Details().documentState_["editRequest"];
        QVERIFY(Launched);
        QTest::qWait(800);
        const auto Folder = qEnvironmentVariable("HC_UI_ARTIFACT_DIR");
        if (!Folder.isEmpty()) Pane.screen()->grabWindow(0).save(Folder + (Choice ? "/editor-" + QString(QTest::currentDataTag()) + ".png" : QStringLiteral("/editor.png")));
        QVERIFY(PostMessageW(Editor.window_, WM_CLOSE, 0, 0));
        QVERIFY(Wait([&] { return !IsWindow(Editor.window_); }));
        QCOMPARE(Read(Path), Choice == 'S' ? QByteArray("new text") : QByteArray("saved text"));
        QCOMPARE(Tab->Dirty(), Choice == 'O');
    }

    void cancelExit()
    {
        const auto Path = data_.filePath("quit.txt");
        QVERIFY(Write(Path, "original"));
        DocumentTabs Tabs(controller_.get(), viewer_);
        QStackedWidget Pane;
        auto* Tab = Tabs.Open(Location(Path), {}, &Pane);
        Pane.addWidget(Tab);
        Pane.resize(950, 500);
        Pane.show();
        QVERIFY(Opened(Tab));
        QVERIFY(Edit(Tab, "unsaved"));
        const auto Token = QUuid::createUuid().toString(QUuid::Id128);
        const auto Pid = Tab->Details().host_.processId_;
        QVERIFY(Tab->Send({{"action", "requestViewerClose"}, {"exitToken", Token}}));
        HWND Prompt = nullptr;
        QVERIFY(Wait([&] {
            Prompt = VisibleTestProcessWindow(Pid);
            wchar_t Title[256]{};
            if (Prompt) GetWindowTextW(Prompt, Title, int(std::size(Title)));
            return Prompt && QString::fromWCharArray(Title).contains(QStringLiteral("변경 내용 저장"));
        }, 5000));
        QVERIFY(ActivateTestWindow(Prompt) && GetForegroundWindow() == Prompt);
        INPUT Keys[2]{};
        Keys[0].type = Keys[1].type = INPUT_KEYBOARD;
        Keys[0].ki.wVk = Keys[1].ki.wVk = VK_ESCAPE;
        Keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
        QVERIFY(SendInput(2, Keys, sizeof(INPUT)) == 2);
        QVERIFY(Wait([&] { return Record(Tab)["view"].toObject()["exitCancelled"] == Token; }, 5000));
        QVERIFY(Tab->Dirty());
        QCOMPARE(Read(Path), QByteArray("original"));
        QVERIFY(Tab->Save());
        QVERIFY(Wait([&] { return !Tab->Dirty() && Read(Path) == "unsaved"; }));
    }

    void dormantAndDiscard()
    {
        const auto Path = data_.filePath("dormant.txt");
        QVERIFY(Write(Path, "original"));
        DocumentTabs Tabs(controller_.get(), viewer_);
        QStackedWidget Pane;
        auto* Tab = Tabs.Open(Location(Path), {}, &Pane);
        Pane.addWidget(Tab);
        Pane.resize(900, 480);
        Pane.show();
        QVERIFY(Opened(Tab));
        QVERIFY(Edit(Tab, "discard me"));
        QSignalSpy Done(&Tabs, &DocumentTabs::parkFinished);
        QVERIFY(Tabs.ParkAll());
        QVERIFY(Wait([&] { return !Done.isEmpty(); }));
        const auto Id = Tab->SessionId();
        QVERIFY(!Id.isEmpty());
        delete Tab;
        Pane.hide();
        Tabs.Resume();
        Tab = Tabs.Open(Location(Path), Id, &Pane);
        Tab->RestoreDirty(true);
        QVERIFY(Tab->Known() && Tab->Dirty() && !Tab->Running());
        QVERIFY(Tabs.Unparkable().isEmpty());
        // 다른 내용을 버리겠다는 답으로는 버리지 않는다.
        QVERIFY(!Tab->Discard(std::nullopt) && !Tab->Discard(hc::ui::UnsavedItem{hc::ui::UnsavedItem::Kind::Session, "other"}) && Tab->CloseRefused());
        QVERIFY(Tab->Discard(Tab->Content()));
        QVERIFY(Wait([&] { return Tab->CurrentState() == State::Closed; }));
        auto* New = Tabs.Open(Location(Path), {}, &Pane);
        Pane.addWidget(New);
        Pane.show();
        QVERIFY(Opened(New) && !New->Dirty());
        QVERIFY(Edit(New, "discard active"));
        New->Retire();
        QVERIFY(!Tabs.Find(Location(Path)));
        QVERIFY(New->Discard(New->Content()));
        QVERIFY(Wait([&] { return New->CurrentState() == State::Closed; }));
        QCOMPARE(Read(Path), QByteArray("original"));
    }

    void movePage()
    {
        const auto Path = data_.filePath("move.txt");
        QVERIFY(Write(Path, "start"));
        DocumentTabs Tabs(controller_.get(), viewer_);
        QWidget Window;
        QHBoxLayout Row(&Window);
        QStackedWidget Left, Right;
        Row.addWidget(&Left, 2);
        Row.addWidget(&Right, 3);
        Window.resize(1100, 500);
        auto* Tab = Tabs.Open(Location(Path), {}, &Left);
        Left.addWidget(Tab);
        Window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&Window));
        QVERIFY(Opened(Tab));
        QVERIFY(Edit(Tab, "keep"));
        auto* Anchor = Tab->findChild<QWidget*>("hc.wlx.native-parent");
        QVERIFY(Anchor);
        const auto Handle = Anchor->winId();
        const auto Host = Tab->Details().host_.processId_;
        const auto Container = reinterpret_cast<HWND>(quintptr(Tab->Details().window_.toULongLong(nullptr, 16)));
        QVERIFY(Host && Container);
        Left.removeWidget(Tab);
        Right.addWidget(Tab);
        Right.setCurrentWidget(Tab);
        QVERIFY(Wait([&] { return Tab->isVisible() && Anchor->isVisible(); }));
        QCOMPARE(Anchor->winId(), Handle);
        QCOMPARE(Tab->Details().host_.processId_, Host);
        QCOMPARE(GetParent(Container), reinterpret_cast<HWND>(Handle));
        QVERIFY(Tab->Dirty());
        RECT Size{};
        QVERIFY(Wait([&] { return GetClientRect(Container, &Size)
            && qAbs(Size.right - qRound(Anchor->width() * Anchor->devicePixelRatioF())) <= 1
            && qAbs(Size.bottom - qRound(Anchor->height() * Anchor->devicePixelRatioF())) <= 1; }));
        const auto Foreground = reinterpret_cast<HWND>(Window.winId());
        QVERIFY(ActivateTestWindow(Foreground));
        Tab->Focus();
        QVERIFY(Wait([&] { return Record(Tab)["view"].toObject()["inputFocused"].toBool(); }));
        QVERIFY(Tab->HasInputFocus());
        QCOMPARE(GetForegroundWindow(), Foreground);
        INPUT Keys[2]{};
        for (auto& Key : Keys) { Key.type = INPUT_KEYBOARD; Key.ki.wScan = 'Z'; Key.ki.dwFlags = KEYEVENTF_UNICODE; }
        Keys[1].ki.dwFlags |= KEYEVENTF_KEYUP;
        const auto Revision = Record(Tab).value("revision");
        QCOMPARE(SendInput(2, Keys, sizeof(INPUT)), 2u);
        QVERIFY(Wait([&] { return Record(Tab)["revision"] != Revision; }));
        QVERIFY(Tab->Save());
        QVERIFY(Wait([&] { return !Tab->Dirty(); }));
        auto Saved = Read(Path);
        qInfo() << "moved" << Host << Handle << Anchor->devicePixelRatioF() << Size.right << Size.bottom << Saved;
        QVERIFY(Saved.contains('Z'));
        Saved.replace("Z", "");
        QCOMPARE(Saved, QByteArray("keep"));
        Shot(Window, "moved");
    }
};

int main(int Argc, char** Argv)
{
    const auto Root = qEnvironmentVariable("HC_UI_LOCAL_ROOT");
    if (Root.isEmpty() || qEnvironmentVariable("QT_QPA_PLATFORM") != "windows") return 2;
    QTemporaryDir Config(Root + "/config-XXXXXX");
    if (!Config.isValid()) return 2;
    QByteArray Option = "--config-dir=" + Config.path().toLocal8Bit();
    std::vector<char*> Args(Argv, Argv + Argc);
    Args.insert(Args.begin() + 1, Option.data());
    Args.push_back(nullptr);
    int Count = Argc + 1;
    QApplication App(Count, Args.data());
    App.setProperty("documentViewsConfigDir", Config.path());
    DocPageTests Tests;
    return QTest::qExec(&Tests, App.arguments().mid(0, 1) + App.arguments().mid(2));
}

#include "docPageTests.moc"
