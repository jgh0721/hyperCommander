#include "stdafx.h"

/// 모듈
#include "runtime/backgroundController.hpp"

/// 외부 라이브러리
#include <fmwidgets/Menu.h>
#include <fmstyle/ThemeManager.h>
#include <fmstyle/PaperFluentChrome.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QPainter>
#include <QToolButton>
#include <QtTest>
#include <qt_windows.h>

using namespace hc::search;

namespace
{
    struct FakeKeys final : Hotkeys {
        QString key_;
        quint32 error_ = 0;
        int binds_ = 0, releases_ = 0;
        bool initialLock_ = false;
        bool Locked() const override { return initialLock_; }
        quint32 Bind(const QString& Key) override
        {
            ++binds_;
            if (!key_.isEmpty()) return 1409;
            if (!error_) key_ = Key;
            return error_;
        }
        void Release() override { ++releases_; key_.clear(); }
    };

    struct TestProfile {
        QTemporaryDir dir_;
        SearchSettings store_{dir_.filePath("HyperSearch.json")};
        QString subkey_ = "Software\\HyperSearch-Test-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        LoginEntry login_{dir_.filePath("HyperSearch.exe"), dir_.path(), "HKEY_CURRENT_USER\\" + subkey_};
        TestProfile() { store_.Load(); }
        ~TestProfile()
        {
            // 이 실행에서 만든 GUID 키 하나만 지운다.
            RegDeleteTreeW(HKEY_CURRENT_USER, subkey_.toStdWString().c_str());
        }
        bool set(QString Page, QString Field, QJsonValue Value)
        {
            auto Object = store_.Draft().pages_[Page].toObject();
            Object[Field] = Value;
            store_.Draft().pages_[Page] = Object;
            return store_.Apply();
        }
    };

    // 제품과 같은 CLI·인스턴스 코드만 자식 프로세스에서 실행한다. Windows 등록기는 만들지 않는다.
    int probe(const QStringList& Args)
    {
        const auto Request = Launch::Parse(Args);
        const auto Root = QCoreApplication::applicationDirPath();
        const auto Path = SearchSettings::FileName(Args, Root);
        const auto Scope = InstanceScope::Current(Root, QFileInfo(Path).absolutePath());
        if (!Request || !Scope) return 11;
        SearchInstance Instance;
        const auto Result = Instance.Start(*Scope, *Request, [&](const Launch& Received) {
            QFile Output(QDir(Scope->config_).filePath("received.json"));
            if (!Output.open(QIODevice::WriteOnly)) { qApp->exit(15); return; }
            Output.write(QJsonDocument(QJsonObject{{"query", Received.query_.value_or("")},
                {"scope", Received.scope_.value_or("")}, {"action", int(Received.action_)}}).toJson());
            QTimer::singleShot(50, qApp, &QCoreApplication::quit);
        });
        if (Result == SearchInstance::Result::Forwarded) return 10;
        if (Result != SearchInstance::Result::Primary) return 12;
        QFile Ready(QDir(Scope->config_).filePath("ready"));
        if (!Ready.open(QIODevice::WriteOnly)) return 13;
        Ready.close();
        QTimer::singleShot(15000, qApp, [] { qApp->exit(14); });
        return qApp->exec();
    }

    void startProbe(QProcess& Process, const QString& Dir, const QStringList& Args = {})
    {
        Process.start(qApp->applicationFilePath(), QStringList{"--instance-probe","--config-dir",Dir} + Args);
    }

    void saveComparison(const QString& Id, const QImage& Product, const QImage& Design)
    {
        const auto Out = qEnvironmentVariable("HC_SRH_CAPTURE");
        if (Out.isEmpty()) return;
        QVERIFY(!Design.isNull());
        QCOMPARE(Product.size(), Design.size());
        QImage Pair(Product.width() * 2, Product.height(), QImage::Format_ARGB32_Premultiplied);
        Pair.fill(Qt::transparent);
        QPainter P(&Pair);
        P.drawImage(0, 0, Design);
        P.drawImage(Design.width(), 0, Product);
        P.end();
        QVERIFY(Pair.save(Out + "/" + Id + "-pair.png"));
        QVERIFY(Product.save(Out + "/" + Id + ".png"));
    }
}

class RuntimeTests final : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        qApp->setQuitOnLastWindowClosed(false);
        InstallSearchTheme({}, hc::defaults::search::Settings()["font"].toObject());
        qApp->setWindowIcon(QIcon(tray::Icon));
        const auto Sizes = qApp->windowIcon().availableSizes();
        QCOMPARE(Sizes.size(), 10);
        for (int N : {16,20,24,32,40,48,64,96,128,256}) QVERIFY(Sizes.contains(QSize(N,N)));
        QVERIFY(!QIcon(":/hypersearch/hypersearch.svg").pixmap(128).isNull());
        if (!qEnvironmentVariableIsEmpty("HC_SRH_CAPTURE")) {
            const QImage Board(qEnvironmentVariable("HC_SRH_DESIGN") + "/states/board-appicon.png");
            QVERIFY(!Board.isNull());
            for (auto Area : {QRect(66,258,128,128), QRect(246,454,16,16)}) {
                QImage Actual(Area.size(), QImage::Format_ARGB32_Premultiplied);
                Actual.fill(Board.pixelColor(Area.topLeft()));
                QPainter Painter(&Actual);
                qApp->windowIcon().paint(&Painter, Actual.rect());
                Painter.end();
                saveComparison("appicon-" + QString::number(Area.width()), Actual, Board.copy(Area));
            }
        }
    }

    void arguments()
    {
        const auto Show = Launch::Parse({"HyperSearch"});
        QVERIFY(Show && Show->action_ == Launch::Action::Show && !Show->query_ && !Show->scope_);
        auto Q = Launch::Parse({"exe", "--query", "한 글", "--scope", "C:/a/../folder", "--config-dir=x"});
        QVERIFY(Q);
        QCOMPARE(Q->query_.value(), "한 글");
        QCOMPARE(Q->scope_.value(), "C:/folder");
        QVERIFY(Launch::Parse({"exe","--query="})->query_->isEmpty());
        QVERIFY(Launch::Parse({"exe","--scope="})->scope_->isEmpty());
        QCOMPARE(Launch::Parse({"exe","--background"})->action_, Launch::Action::Background);
        QCOMPARE(Launch::Parse({"exe","--quit"})->action_, Launch::Action::Quit);
        for (const auto& Args : QList<QStringList>{{"exe","--quit","--query","x"}, {"exe","--scope"},
            {"exe","--other"}, {"exe","--config-dir="}, {"exe","--background","--quit"},
            {"exe","--query=a","--query=b"}, {"exe","--query","--scope","x"}}) QVERIFY(!Launch::Parse(Args));
    }

    void isolation()
    {
        const InstanceScope Base{"C:/program","D:/cfg","S-1",1};
        QVERIFY(Base.Name().startsWith("HyperSearch-"));
        QCOMPARE(Base.Name().size(), 76);
        const InstanceScope Same{"C:/PROGRAM/.", "D:/cfg/", "S-1",1};
        QCOMPARE(Base.Name(), Same.Name());
        for (const auto& Other : QList<InstanceScope>{{"C:/program","D:/cfg","S-2",1},{"C:/program","D:/cfg","S-1",2},
            {"C:/other","D:/cfg","S-1",1},{"C:/program","D:/cfg2","S-1",1}}) {
            QVERIFY(Base.Name() != Other.Name());
            QCOMPARE(Base.ShutdownEvent() == Other.ShutdownEvent(), Base.config_ != Other.config_);
        }
    }

    void quitAbsent()
    {
        QTemporaryDir Test;
        const auto Unused = Test.filePath("absent");
        const auto App = qApp->applicationDirPath() + "/HyperSearch.exe";
        QCOMPARE(QProcess::execute(App, {"--config-dir",Unused,"--quit"}), 0);
        QVERIFY(!QFileInfo::exists(Unused));
    }

    void forwarding()
    {
        QTemporaryDir Test;
        const auto Scope = InstanceScope::Current(qApp->applicationDirPath(), Test.path());
        QVERIFY(Scope);
        SearchInstance Owner;
        QList<Launch> Seen;
        QCOMPARE(Owner.Start(*Scope, {}, [&](const auto& Q) { Seen.append(Q); }), SearchInstance::Result::Primary);
        const auto Send = [&](const QStringList& Args, int Expected) {
            QProcess Process;
            startProbe(Process, Test.path(), Args);
            QTRY_COMPARE_WITH_TIMEOUT(Seen.size(), Expected, 7000);
            QTRY_COMPARE(Process.state(), QProcess::NotRunning);
            QCOMPARE(Process.exitCode(), 10);
        };
        Send({"--query","2026 보고서\next:pdf","--scope",Test.path()}, 1);
        QCOMPARE(Seen.first().query_.value(), "2026 보고서\next:pdf");
        QCOMPARE(Seen.first().scope_.value(), Test.path());
        Send({}, 2);
        QVERIFY(!Seen.last().query_);
        Send({"--background"}, 3);
        QCOMPARE(Seen.last().action_, Launch::Action::Background);
        // 떠 있는 창에도 다른 PC의 폴더를 주소 그대로 넘긴다.
        const QString Remote = "hc://11111111-1111-4111-8111-111111111111/D:/%ED%94%84%EB%A1%9C%EC%A0%9D%ED%8A%B8";
        Send({"--query","견적서","--scope",Remote}, 4);
        QCOMPARE(Seen.last().scope_.value(), Remote);
        QProcess Quit;
        Quit.start(qApp->applicationDirPath() + "/HyperSearch.exe", {"--config-dir",Test.path(),"--quit"});
        QTRY_COMPARE(Seen.size(), 5);
        QTRY_COMPARE(Quit.state(), QProcess::NotRunning);
        QCOMPARE(Quit.exitCode(), 0);
        QCOMPARE(Seen.last().action_, Launch::Action::Quit);
        QVERIFY(!QFileInfo::exists(Test.filePath("HyperSearch.json")));
    }

    void race()
    {
        QTemporaryDir Test;
        QProcess A, B;
        startProbe(A, Test.path(), {"--query","A"});
        startProbe(B, Test.path(), {"--query","B"});
        QVERIFY(A.waitForFinished(12000));
        QVERIFY(B.waitForFinished(12000));
        QCOMPARE(A.exitCode() + B.exitCode(), 10);
        QFile File(Test.filePath("received.json"));
        QVERIFY(File.open(QIODevice::ReadOnly));
        QCOMPARE(QJsonDocument::fromJson(File.readAll()).object()["query"].toString(), A.exitCode() ? "A" : "B");
    }

    void shutdown()
    {
        // 독립된 시험 설치 루트를 사용해 다른 설치본이나 시험 실행에 종료 신호가 닿지 않는다.
        QTemporaryDir Root;
        auto A = *InstanceScope::Current(Root.path(), Root.filePath("a"));
        auto B = A, C = A;
        B.config_ = Root.filePath("b");
        C.root_ = Root.filePath("other");
        SearchInstance First, Second, Other;
        int Requests = 0;
        const auto Quit = [&](const Launch& Q) { if (Q.action_ == Launch::Action::Quit) ++Requests; };
        QCOMPARE(First.Start(A, {}, Quit), SearchInstance::Result::Primary);
        QCOMPARE(Second.Start(B, {}, Quit), SearchInstance::Result::Primary);
        QCOMPARE(Other.Start(C, {}, Quit), SearchInstance::Result::Primary);
        QVERIFY(A.RequestRootShutdown());
        QTRY_COMPARE(Requests, 2);
        QCoreApplication::processEvents();
        QCOMPARE(Requests, 2);
        First.Stop();
        Second.Stop();
        QVERIFY(A.RequestRootShutdown());
        QCOMPARE(Requests, 2);
    }

    void login()
    {
        TestProfile Profile;
        auto Entry = Profile.login_;
        const auto Base = '"' + QDir::toNativeSeparators(Entry.executable_) + "\" --background";
        QCOMPARE(Entry.Command(), Base);
        QVERIFY(Entry.Sync(true));
        QSettings Registry(Entry.key_, QSettings::NativeFormat);
        QCOMPARE(Registry.value("HyperSearch").toString(), Base);
        Registry.setValue("unrelated", "other app");
        Registry.sync();
        Entry.directory_ = Profile.dir_.filePath("설정 폴더");
        QCOMPARE(Entry.Command(), Base + " --config-dir \"" + QDir::toNativeSeparators(Entry.directory_) + '"');
        QVERIFY(Entry.Sync(true));
        QVERIFY(Profile.login_.Sync(false));
        Registry.sync();
        QCOMPARE(Registry.value("HyperSearch").toString(), Entry.Command());
        QVERIFY(Entry.Sync(false));
        Registry.sync();
        QVERIFY(!Registry.contains("HyperSearch"));
        QCOMPARE(Registry.value("unrelated").toString(), "other app");
        Registry.setValue("HyperSearch", "another installation");
        Registry.sync();
        QVERIFY(Entry.Sync(false));
        QCOMPARE(Registry.value("HyperSearch").toString(), "another installation");
        Registry.clear();
        Registry.sync();
    }

    void registrationFailure()
    {
        TestProfile Profile;
        FakeKeys Keys;
        Keys.error_ = 1409;
        QList<Notification> Notices;
        // 길이 제한을 넘는 단일 키 구성 요소로 쓰기 실패를 재현한다.
        Profile.login_.key_ += "\\" + QString(300, 'x');
        BackgroundController Control(Profile.store_, Keys, Profile.login_, [&](const auto& Notice) { Notices.append(Notice); });
        Control.Start({Launch::Action::Background});
        QVERIFY(!Control.Window());
        QVERIFY(!Profile.store_.Runtime().registered_);
        QVERIFY(Profile.store_.Runtime().logonFailed_);
        QCOMPARE(Control.Tray()->toolTip(), "HyperSearch · 단축키 등록 실패");
        QCOMPARE(Profile.store_.Runtime().error_, "Ctrl+Alt+Space: Windows 등록 실패(1409). 다른 앱의 사용 여부를 확인하세요.");
        QCOMPARE(Notices.size(), 1);
        QCOMPARE(Notices.first().title_, "전역 단축키를 등록하지 못했습니다");
        QCOMPARE(Notices.first().body_, Profile.store_.Runtime().error_ + " 알림 영역 아이콘을 두 번 눌러 검색 창을 열 수 있습니다.");
        QCOMPARE(Notices.first().action_, "설정 열기");
        const auto Payload = Notices.first().Xml();
        QVERIFY(Payload.contains("content=\"설정 열기\""));
        QXmlStreamReader Reader(Payload);
        while (!Reader.atEnd()) Reader.readNext();
        QVERIFY(!Reader.hasError());
        Keys.locked_(true);
        Keys.locked_(false);
        Keys.error_ = 87;
        Control.Refresh();
        QCOMPARE(Notices.size(), 1);
        Keys.error_ = 0;
        Control.Refresh();
        QVERIFY(Profile.store_.Runtime().registered_);
        QVERIFY(Profile.store_.Runtime().error_.isEmpty());
        QSignalSpy Settings(&Control, &BackgroundController::settingsRequested);
        Control.Tray()->messageClicked();
        QCOMPARE(Settings.count(), 1);
        QVERIFY(Control.Window()->isVisible());
    }

    void launchScope()
    {
        TestProfile Profile;
        QVERIFY(Profile.set("general","hcScope","default"));
        FakeKeys Keys;
        BackgroundController Control(Profile.store_, Keys, Profile.login_, [](const auto&) { QFAIL("unexpected notice"); });
        Control.Start({Launch::Action::Show, {}, "D:/first"});
        auto* Window = Control.Window();
        QVERIFY(Window && Window->isVisible());
        QCOMPARE(Window->Scope(), "D:/first");
        Keys.activated_();
        QVERIFY(Window->Scope().isEmpty());
        Window->close();
        Control.Handle({Launch::Action::Show, {}, "E:/second"});
        QCOMPARE(Control.Window(), Window);
        QVERIFY(Window->isVisible());
        QCOMPARE(Window->Scope(), "E:/second");
        Window->close();
        Keys.activated_();
        QVERIFY(Window->isVisible());
        QVERIFY(Window->Scope().isEmpty());
    }

    void lifecycle()
    {
        TestProfile Profile;
        FakeKeys Keys;
        BackgroundController Control(Profile.store_, Keys, Profile.login_, [](const auto&) { QFAIL("unexpected notice"); });
        QSignalSpy Exit(&Control, &BackgroundController::quitRequested);
        QSignalSpy Settings(&Control, &BackgroundController::settingsRequested);
        Control.Start({Launch::Action::Background});
        QVERIFY(Control.Resident());
        QVERIFY(!Control.Window());
        QCOMPARE(Keys.key_, "Ctrl+Alt+Space");
        QCOMPARE(Control.Tray()->toolTip(), "HyperSearch · Ctrl+Alt+Space");
        QVERIFY(!Profile.store_.Runtime().logonFailed_);
        Control.Tray()->activated(QSystemTrayIcon::DoubleClick);
        auto* Window = Control.Window();
        QVERIFY(Window && Window->isVisible());
        Control.Handle({Launch::Action::Show, "회의록", "D:/문서"});
        QCOMPARE(Window->Scope(), "D:/문서");
        QCOMPARE(Window->windowTitle(), "‘회의록’ — HyperSearch — HC 파일 검색");
        Window->close();
        QVERIFY(!Window->isVisible());
        QCOMPARE(Exit.count(), 0);
        Control.Tray()->activated(QSystemTrayIcon::DoubleClick);
        QCOMPARE(Control.Window(), Window);
        QVERIFY(Window->isVisible());
        QCOMPARE(Window->Scope(), "D:/문서");
        Window->showMinimized();
        QTRY_VERIFY(Window->isMinimized());
        Control.Tray()->activated(QSystemTrayIcon::DoubleClick);
        QTRY_VERIFY(Window->isVisible() && !Window->isMinimized());
        Window->close();
        Control.Handle({Launch::Action::Background});
        QVERIFY(!Window->isVisible());
        Keys.locked_(true);
        QCOMPARE(Keys.releases_, 1);
        Keys.activated_();
        QVERIFY(!Window->isVisible());
        Keys.locked_(false);
        QCOMPARE(Keys.binds_, 2);
        Keys.activated_();
        QVERIFY(Window->isVisible());
        QVERIFY(Window->Scope().isEmpty());
        QVERIFY(Profile.set("keys","global","Ctrl+Alt+F8"));
        Control.Refresh();
        QCOMPARE(Keys.key_, "Ctrl+Alt+F8");
        QCOMPARE(Keys.releases_, 2);
        QVERIFY(Profile.set("general","globalEnabled",false));
        Control.Refresh();
        QVERIFY(Keys.key_.isEmpty());
        QCOMPARE(Control.Tray()->toolTip(), "HyperSearch");
        Window->close();
        Control.Menu()->actions()[0]->trigger();
        QVERIFY(Window->isVisible());
        Control.Menu()->actions()[1]->trigger();
        QCOMPARE(Settings.count(), 1);
        QVERIFY(Profile.set("general","globalEnabled",true));
        Control.Refresh();
        Control.Menu()->actions().last()->trigger();
        QCOMPARE(Exit.count(), 1);
        QCOMPARE(Keys.binds_, Keys.releases_);
        QVERIFY(!Window->isVisible());
    }

    void startLocked()
    {
        TestProfile Profile;
        FakeKeys Keys;
        Keys.initialLock_ = true;
        BackgroundController Control(Profile.store_, Keys, Profile.login_, [](const auto&) {});
        Control.Start({Launch::Action::Background});
        QCOMPARE(Keys.binds_, 0);
        Keys.locked_(false);
        Keys.locked_(false);
        QCOMPARE(Keys.binds_, 1);
        Control.Handle({Launch::Action::Quit});
        QCOMPARE(Keys.releases_, 1);
    }

    void nonResident()
    {
        TestProfile Profile;
        QVERIFY(Profile.login_.Sync(true));
        QVERIFY(Profile.set("general", "globalEnabled", false));
        QVERIFY(Profile.set("general", "logon", false));
        QVERIFY(Profile.set("general", "resident", false));
        FakeKeys Keys;
        BackgroundController Control(Profile.store_, Keys, Profile.login_, [](const auto&) {});
        QSignalSpy Exit(&Control, &BackgroundController::quitRequested);
        Control.Start({});
        QCOMPARE(Keys.binds_, 0);
        QVERIFY(!Control.Resident());
        QVERIFY(!QSettings(Profile.login_.key_, QSettings::NativeFormat).contains("HyperSearch"));
        Control.Window()->close();
        QCOMPARE(Exit.count(), 1);
        Control.Start({Launch::Action::Background});
        QCOMPARE(Exit.count(), 2);
    }

    void chrome_data()
    {
        QTest::addColumn<QString>("theme");
        QTest::addColumn<QString>("query");
        QTest::addColumn<QString>("id");
        QTest::newRow("main-default") << QString("light") << QString("2026") << QString("main-default");
        QTest::newRow("main-dark") << QString("dark") << QString("2026 ext:pdf;xlsx") << QString("main-dark");
    }

    void chrome()
    {
        QFETCH(QString, theme);
        QFETCH(QString, query);
        QFETCH(QString, id);
        TestProfile Profile;
        InstallSearchTheme({{"general", QJsonObject{{"themeMode",theme}}}}, Profile.store_.Current().pages_["font"].toObject());
        SearchWindow Window;
        QCOMPARE(Window.size(), QSize(1540,900));
        Window.resize(1440,900);
        Window.Present({Launch::Action::Show,query});
        QTRY_VERIFY(Window.isActiveWindow());
        QWidget* Title = Window.findChild<QWidget*>("searchTitle");
        QVERIFY(Title);
        QCOMPARE(Window.windowTitle(), "‘" + query + "’ — HyperSearch — HC 파일 검색");
        const auto Shot = Window.grab().toImage();
        if (!qEnvironmentVariableIsEmpty("HC_SRH_CAPTURE")) {
            const QImage Design(qEnvironmentVariable("HC_SRH_DESIGN") + "/states/" + id + ".png");
            QVERIFY(!Design.isNull());
            saveComparison(id + "-full", Shot, Design);
            saveComparison(id, Shot.copy(0,0,1440,32), Design.copy(0,0,1440,32));
        }
        qInfo() << id << Window.size() << Title->geometry() << Title->font().family()
                << Title->font().pixelSize() << Title->fontMetrics().height()
                << Shot.pixelColor(600,0).name() << Shot.pixelColor(600,31).name();
        QCOMPARE(Window.size(), QSize(1440,900));
        QCOMPARE(Title->geometry(), QRect(0,0,1440,32));
        QCOMPARE(Title->font().pixelSize(), 15);
        QCOMPARE(Title->fontMetrics().height(), 20);
        const auto Paper = fm::style::paperFluentChrome(fm::style::themeColorsFor(Title));
        QCOMPARE(Paper.titleTop.name(), theme == "dark" ? "#2e4f86" : "#3c77d6");
        QCOMPARE(Paper.titleBottom.name(), theme == "dark" ? "#223c68" : "#2d5fb8");
        QCOMPARE(Paper.titleFg.name(), theme == "dark" ? "#e4eaf6" : "#ffffff");
        QCOMPARE(Shot.pixelColor(600,31).name(), theme == "dark" ? "#33332e" : "#e3e2d8");
        for (int I = 1; I <= 6; ++I) {
            QCOMPARE(Shot.pixelColor(1412+I,12+I), Paper.titleFg);
            QCOMPARE(Shot.pixelColor(1419-I,12+I), Paper.titleFg);
        }
        QCOMPARE(Shot.pixelColor(1356,12), Paper.titleFg);
        for (int Y : {15,16}) {
            const auto Min = Shot.pixelColor(1304,Y);
            const auto Wash = Shot.pixelColor(600,Y);
            QVERIFY(qAbs(2 * Min.red() - Wash.red() - Paper.titleFg.red()) <= 3);
        }
        const auto Buttons = Title->findChildren<QToolButton*>(Qt::FindDirectChildrenOnly);
        QCOMPARE(Buttons.size(), 3);
        for (int I = 0; I < 3; ++I) {
            QCOMPARE(Buttons[I]->geometry(), QRect(1280 + I * 56,0,48,32));
            QCOMPARE(Buttons[I]->iconSize(), QSize(8,8));
        }
    }

    void menu()
    {
        TestProfile Profile;
        InstallSearchTheme({}, Profile.store_.Current().pages_["font"].toObject());
        FakeKeys Keys;
        BackgroundController Control(Profile.store_, Keys, Profile.login_, [](const auto&) {});
        Control.Start({Launch::Action::Background});
        auto* Menu = static_cast<fm::ui::Menu*>(Control.Menu());
        Menu->setAnimated(false);
        Menu->popup({30,30});
        QTRY_VERIFY(Menu->isVisible());
        const auto Items = Menu->actions();
        QCOMPARE(Items.size(), 4);
        QCOMPARE(Items.first()->text(), "검색 창 열기\tCtrl+Alt+Space");
        QCOMPARE(Items.first()->font().weight(), QFont::DemiBold);
        QCOMPARE(Items[1]->text(), "설정…");
        QVERIFY(Items[2]->isSeparator());
        QCOMPARE(Items.last()->text(), "끝내기");
        const auto Rect = Menu->panelRect();
        const auto Shot = Menu->grab().toImage();
        // panelRect와 actionGeometry는 논리 좌표지만 grab한 픽셀은 실제 배율을 따른다.
        const auto Dpr = Shot.devicePixelRatio();
        const auto Sample = [&](QPoint Offset){ return Shot.pixelColor((Rect.topLeft()+Offset)*Dpr).name(); };
        qInfo() << "tray" << Dpr << Rect << Menu->font().family() << Menu->font().pixelSize();
        for (auto* A : Items) qInfo() << A->text() << Menu->actionGeometry(A).translated(-Rect.topLeft());
        if (!qEnvironmentVariableIsEmpty("HC_SRH_CAPTURE")) {
            const QImage Design(qEnvironmentVariable("HC_SRH_DESIGN") + "/states/board-tray.png");
            QVERIFY(!Design.isNull());
            auto Panel = Shot.copy(QRect(Rect.topLeft()*Dpr,Rect.size()*Dpr));
            if (Dpr!=1.) {
                QVERIFY(Panel.save(qEnvironmentVariable("HC_SRH_CAPTURE")+"/tray-menu-native.png"));
                Panel.setDevicePixelRatio(1.);
                Panel = Panel.scaled(Rect.size(),Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
            }
            saveComparison("tray-menu", Panel, Design.copy(191,611,270,115));
        }
        QCOMPARE(Rect.size(), QSize(270,115));
        QCOMPARE(Menu->font().pixelSize(), 15);
        QCOMPARE(Menu->actionGeometry(Items.first()).translated(-Rect.topLeft()), QRect(1,5,268,32));
        QCOMPARE(Menu->actionGeometry(Items[1]).translated(-Rect.topLeft()), QRect(1,37,268,32));
        QCOMPARE(Menu->actionGeometry(Items.last()).translated(-Rect.topLeft()), QRect(1,78,268,32));
        QCOMPARE(Sample({2,73}), "#e3e2d8");
        QCOMPARE(Sample({2,32}), "#fbfbf7");
        Menu->close();
    }
};

int main(int argc, char** argv)
{
    QApplication App(argc, argv);
    auto Args = App.arguments();
    if (Args.value(1) == "--instance-probe") {
        Args.removeAt(1);
        return probe(Args);
    }
    RuntimeTests Tests;
    return QTest::qExec(&Tests, argc, argv);
}

#include "tst_searchInstance.moc"
