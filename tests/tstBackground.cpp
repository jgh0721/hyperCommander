#include "stdafx.h"
#include "tstBackground.hpp"

/// 모듈
#include "UniqueLibs/automation/backgroundController.hpp"
#include "UniqueLibs/remote/peer/host/model.hpp"
#include "UniqueLibs/automation/ruleWatch.hpp"
#include "UniqueLibs/automation/planPreview.hpp"
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "UniqueLibs/qtAutomation.hpp"
#include "commonLibs/system/protectedData.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <QtWidgets>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lctstBackground,"hc.rule")

using namespace hc;
using namespace hc::rules;

void BackgroundTests::sessions()
{
    QTemporaryDir Root;
    QVERIFY(Root.isValid());
    auto Peer=[&] {
        QProcess P;
        auto Env=QProcessEnvironment::systemEnvironment();
        Env.insert("SESSIONNAME","test-2");
        P.setProcessEnvironment(Env);
        P.start(QCoreApplication::applicationFilePath(),{"--peer",Root.path()});
        if (!P.waitForFinished() || P.exitStatus()!=QProcess::NormalExit) return -1;
        return P.exitCode();
    };
    {
        Scheduler S(Root.path());
        QVERIFY(S.Acquire());
        QCOMPARE(Peer(),3);
    }
    QCOMPARE(Peer(),0);
}

void BackgroundTests::resume()
{
    QTemporaryDir Root;
    const auto Now=QDateTime(QDate(2026,12,16),QTime(8,0));
    const QJsonObject Daily{{"mode","daily"},{"time","09:30"}};
    const QJsonObject Weekly{{"mode","weekly"},{"day",7},{"time","03:00"}};
    const QJsonObject Interval{{"mode","interval"},{"minutes",5}};
    QCOMPARE(Scheduler::Next(Daily,Now),Now.addSecs(5400).toSecsSinceEpoch());
    QCOMPARE(Scheduler::Next(Weekly,Now),Now.addDays(4).addSecs(-18000).toSecsSinceEpoch());
    QCOMPARE(Scheduler::Next(Interval,Now),Now.addSecs(300).toSecsSinceEpoch());
    {
        Scheduler S(Root.path());
        QVERIFY(S.Acquire());
        QVERIFY(!S.Claim("daily",Daily,Now));
        QVERIFY(S.Claim("daily",Daily,Now.addDays(4)));
        QVERIFY(!S.Claim("daily",Daily,Now.addDays(4)));
    }
    Scheduler S(Root.path());
    QVERIFY(S.Acquire());
    QCOMPARE(S.Pending(),"daily");
    QVERIFY(S.Finish());
    QVERIFY(!S.Claim("daily",Daily,Now.addDays(4)));
    QVERIFY(S.Claim("daily",Daily,Now.addDays(4).addSecs(5400)));
}

void BackgroundTests::watch()
{
    QTemporaryDir Root;
    QVERIFY(QDir(Root.path()).mkdir("nested"));
    QStringList Changed;
    RuleWatch Watch(Root.path(),this,[&](QStringList Paths){Changed+=Paths;});
    QFile F(Root.filePath("nested/change.txt"));
    QVERIFY(F.open(QIODevice::WriteOnly));
    F.write("one");
    F.close();
    QTRY_VERIFY_WITH_TIMEOUT(Changed.contains(F.fileName()),5000);
}

void BackgroundTests::receiver()
{
    QTemporaryDir Root;
    settings::Repository Repository(Root.path());
    auto Jobs = std::make_shared<operations::FileJobService>(operations::FileJobService::Events(), Root.filePath("jobs"), false, false, 2);
    remote::peer::Model Host;
    Host.state_.settings_.enabled_ = true;
    BackgroundController C(Repository, Jobs, qApp, &Host);
    QVERIFY(!C.KeepAlive());
    Host.apply_ = [](remote::peer::Settings, QList<remote::peer::Access>) {};
    QVERIFY(C.KeepAlive());
    QVERIFY(C.StartAtLogin(false));
    Host.state_.settings_.login_ = false;
    QVERIFY(!C.StartAtLogin(false));
    QVERIFY(C.StartAtLogin(true));
    QVERIFY(C.KeepAlive());
    Host.state_.settings_.enabled_ = false;
    QVERIFY(!C.KeepAlive());
    QVERIFY(C.StartAtLogin(true));
    Host.state_.tasks_["a"].append({"job", "copy", 50});
    QVERIFY(C.KeepAlive());
    Host.state_.tasks_.clear();
    QVERIFY(!C.KeepAlive());
}

void BackgroundTests::lifecycle()
{
    QTemporaryDir Root,From,To;
    settings::Repository Repository(Root.path());
    auto Jobs=std::make_shared<operations::FileJobService>(operations::FileJobService::Events(),Root.filePath("jobs"),false,false,2);
    BackgroundController C(Repository,Jobs,qApp);
    QVERIFY(!C.KeepAlive());
    auto General=Repository.Read(settings::Section::General).toObject();
    auto Tags=General["tags"].toObject();
    auto Auto=Tags["auto"].toObject();
    QVERIFY(!Auto["background"].toBool(true) && !Auto["runAtLogon"].toBool(true));
    Auto["background"]=true;
    Tags["auto"]=Auto;
    General["tags"]=Tags;
    QVERIFY(Repository.Put(settings::Section::General,General));
    QVERIFY(!C.KeepAlive());
    Document D;
    D.scope_={{"source",From.path()},{"destination",To.path()},{"actions",QJsonArray{"move"}},{"conflict","skip"}};
    D.lua_="local p=hc.plan.new() for f in hc.fs.walk(hc.args.source) do p:move(f,f.name) end return p:commit()";
    D.schedule_={{"mode","interval"},{"minutes",60},{"watch",true},{"delay",1},{"jobs",true}};
    auto Spec=D.Spec();
    const auto A=Approve(Spec,253402300799LL);
    QVERIFY(A.HasValue());
    automation::LibraryStore Store(Repository);
    QVERIFY(Store.Load().HasValue());
    automation::SavedScript Item{"id","test.lua",D.lua_,{},false,"rule",D.Json(),hc::system::ProtectUserData(A.Value().hash_)};
    QVERIFY(Store.Save({Item}).HasValue());
    QVERIFY(C.KeepAlive() && C.Owner());
    auto Now=QDateTime::currentDateTime();
    C.clock_=[&]{return Now;};
    C.Wake();
    C.Window(false);
    QVERIFY(C.Headless());
    QFile Input(From.filePath("one.txt"));
    QVERIFY(Input.open(QIODevice::WriteOnly));
    Input.write("sample");
    Input.close();
    QTest::qWait(400);
    Now=Now.addSecs(3601);
    C.Wake();
    QTRY_VERIFY_WITH_TIMEOUT(!C.Running(),15000);
    QVERIFY(QFileInfo::exists(To.filePath("one.txt")));
    QVERIFY(!QFileInfo::exists(Input.fileName()));
    QCOMPARE(History(Root.path()).size(),1);
    QTest::qWait(500);
    Now=Now.addSecs(90);
    C.Wake();
    C.Wake();
    QVERIFY(!C.Running());
    QCOMPARE(History(Root.path()).size(),1);
    QMenu* Menu=nullptr;
    for (auto* W : QApplication::topLevelWidgets()) if (W->objectName()=="hc.rule.tray") Menu=qobject_cast<QMenu*>(W);
    QVERIFY(Menu && Menu->actions().size()==4);
    auto* Hide=Menu->actions()[1];
    auto* Pause=Menu->actions()[2];
    bool Open=false,Hidden=false;
    C.hide_=[&]{ Hidden=true; };
    emit Menu->aboutToShow();
    QVERIFY(!Hide->isVisible()); // 창이 없으면 숨길 것도 없다.
    C.open_=[&]{ Open=true; C.Window(true); };
    Menu->actions().first()->trigger();
    QVERIFY(Open && !C.Headless());
    emit Menu->aboutToShow();
    QCOMPARE(Hide->isVisible(),C.CanHideToTray());
    Hide->trigger();
    QVERIFY(Hidden);
    Pause->trigger();
    QVERIFY(Pause->isChecked());
    Pause->trigger();
    MSG Signal{};
    Signal.message=WM_POWERBROADCAST;
    Signal.wParam=PBT_APMRESUMEAUTOMATIC;
    C.nativeEventFilter({},&Signal,nullptr);
    C.Wake();
    C.PrepareUpdate();
    QVERIFY(!C.KeepAlive());
    C.Restore();
    QVERIFY(C.KeepAlive());
    C.Wake();
    QVERIFY(!C.Running());
    QCOMPARE(History(Root.path()).size(),1);
    Now=Now.addSecs(3601);
    C.Wake();
    QVERIFY(C.Running());
    Signal.message=WM_QUERYENDSESSION;
    C.nativeEventFilter({},&Signal,nullptr);
    QVERIFY(!C.KeepAlive());
    Signal.message=WM_ENDSESSION;
    Signal.wParam=0;
    C.nativeEventFilter({},&Signal,nullptr);
    QVERIFY(C.KeepAlive());
    C.Wake();
    QVERIFY(!C.Running());
    QCOMPARE(History(Root.path()).size(),2);
    settings::Repository Peer(Root.path());
    automation::LibraryStore Other(Peer);
    QVERIFY(Other.Load().HasValue());
    Item.source_+=" ";
    Item.document_["lua"]=Item.source_;
    QVERIFY(Other.Save({Item}).HasValue());
    QVERIFY(!C.KeepAlive());
}

void BackgroundTests::logon()
{
    if (qEnvironmentVariable("HC_RULE_VM")!="ctx_7cedc87ae51c") QSKIP("Disposable VM only");
    const QString Name="HC-Test-7cedc87ae51c";
    QSettings Key("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run",QSettings::NativeFormat);
    const auto Before=Key.childKeys();
    qInfo()<<"Run before"<<Before;
    QVERIFY(!Before.contains(Name));
    QTemporaryDir Root;
    auto Cleanup=qScopeGuard([&]{BackgroundController::Logon(false,Name,Root.path());});
    QVERIFY(BackgroundController::Logon(true,Name,Root.path()));
    Key.sync();
    QVERIFY(Key.value(Name).toString().contains("--background"));
    QVERIFY(BackgroundController::Logon(false,Name,Root.path()));
    Key.sync();
    qInfo()<<"Run after"<<Key.childKeys();
    QCOMPARE(Key.childKeys(),Before);
}

int main(int Argc,char** Argv)
{
    QApplication App(Argc,Argv);
    QStandardPaths::setTestModeEnabled(true);
    if (Argc==3 && App.arguments()[1]=="--peer") return Scheduler(App.arguments()[2]).Acquire()?0:3;
    // VM integration harness runs the owner in the existing interactive
    // desktop and the peer in the PowerShell Direct session.
    if (Argc==3 && App.arguments()[1]=="--hold") {
        const QString Root=App.arguments()[2];
        Scheduler Owner(Root);
        if (!Owner.Acquire()) return 3;
        QFile Ready(Root+"/ready");
        if (!Ready.open(QIODevice::WriteOnly|QIODevice::NewOnly)) return 4;
        Ready.write(QByteArray::number(QCoreApplication::applicationPid()));
        Ready.close();
        for (int I=0; I<300 && !QFileInfo::exists(Root+"/release"); ++I) QThread::msleep(100);
        return 0;
    }
    BackgroundTests Suite;
    return QTest::qExec(&Suite,Argc,Argv);
}
