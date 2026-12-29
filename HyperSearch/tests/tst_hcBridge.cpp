#include "stdafx.h"

/// 모듈
#include "runtime/hcBridge.hpp"
#include "runtime/searchInstance.hpp"

/// 고유 라이브러리
#include "UniqueLibs/settings/openReceiver.hpp"
#include "UniqueLibs/settings/singleInstance.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>
#include <QtConcurrent/QtConcurrentRun>
#include <QtTest>

using namespace hc::search;
using namespace hc::settings;
using Result = HcBridge::Result;

class BridgeTests final : public QObject
{
    Q_OBJECT
private slots:
    void protocol()
    {
        const auto Folder = "C:/한 글/" + QString("긴 경로/").repeated(120) + "문서";
        const OpenRequest Original{Folder, "보고서 1.pdf", {}, false};
        const auto Copy = OpenRequest::Decode(Original.Encode());
        QVERIFY(Copy);
        QCOMPARE(Copy->folder_, Folder);
        QCOMPARE(Copy->cursor_, Original.cursor_);
        QCOMPARE(Copy->id_, Original.id_);
        QVERIFY(!Copy->newTab_);
        QVERIFY(AbsoluteFolder("//server/share/자료"));
        for (const auto* Bad : {"relative","../dir","C:foo","C:/../abc","C:/path:stream","\\\\.\\PhysicalDrive0",
            ":/icon","shell:abc","registry:/HKCU","//server","//?/GLOBALROOT","/no-drive"})
            QVERIFY2(!AbsoluteFolder(Bad), Bad);
        for (const auto* Bad : {"..",".","../a","C:foo","other/file","x\\file","x:y","*","file. ","foo?"}) {
            auto Request = Original;
            Request.cursor_ = Bad;
            QVERIFY(!OpenRequest::Decode(Request.Encode()));
        }
        OpenRequest Settings;
        for (const auto* Page : {"theme","fileIndex"}) {
            Settings.page_ = Page;
            QVERIFY(OpenRequest::Decode(Settings.Encode()));
        }
        Settings.page_ = "run";
        QVERIFY(!OpenRequest::Decode(Settings.Encode()));
        Settings.page_ = "theme";
        Settings.folder_ = Folder;
        QVERIFY(!OpenRequest::Decode(Settings.Encode()));
        QVERIFY(!OpenRequest::Decode(QByteArray(262145,'x')));
    }

    void scope()
    {
        QTemporaryDir Test;
        const auto Config = Test.filePath("설정 1");
        QVERIFY(QDir().mkpath(Config));
        const auto Archive = Test.filePath("data.zip");
        QFile File(Archive);
        QVERIFY(File.open(QFile::WriteOnly));
        File.close();
        QCOMPARE(NearestFolder(Archive + "/하위/inner.zip/entry"), Test.path());
        QCOMPARE(NearestFolder(Config), Config);
        QVERIFY(NearestFolder("registry:/HKCU").isEmpty());
        const auto Args = SearchArguments(Test.path(), Config, Archive);
        QCOMPARE(Args, QStringList({"--scope",Test.path(),"--config-dir",Config}));
        const auto All = SearchArguments(Test.path(), Test.path(), {});
        QCOMPARE(All, QStringList({"--scope="}));
        auto Request = Launch::Parse(QStringList{"HyperSearch"} + All);
        QVERIFY(Request && Request->scope_ && Request->scope_->isEmpty());
        QCOMPARE(OpenScope(Test.path(),Config), OpenScope(Test.path()+"/.",Config+"/"));
        QVERIFY(OpenScope(Test.path(),Config) != OpenScope(Test.path(),Test.path()));
        QVERIFY(OpenScope(Test.path(),Config) != OpenScope(Config,Config));
    }

    void peerPaths()
    {
        const QString Pc = "hc://11111111-1111-4111-8111-111111111111/";
        const auto Folder = Pc + "D:/%ED%94%84%EB%A1%9C%EC%A0%9D%ED%8A%B8";
        for (const auto& Path : {Pc, Pc + "D:", Folder}) {
            const OpenRequest Original{Path, {}, {}, false};
            const auto Copy = OpenRequest::Decode(Original.Encode());
            QVERIFY2(Copy,qPrintable(Path));
            QCOMPARE(Copy->folder_,Path);
            QVERIFY(!AbsoluteFolder(Path));
        }
        for (const auto& Bad : {QString("hc:/C:/x"),QString("hc://PC/D:/x"),Pc + "D:/../x",Pc + "D:/",Pc + "D:/a.zip!/b",
            QString("HC://11111111-1111-4111-8111-111111111111/D:"),QString("sftp://11111111-1111-4111-8111-111111111111/home")})
            QVERIFY2(!OpenRequest::Decode(OpenRequest{Bad}.Encode()),qPrintable(Bad));
        OpenRequest Add;
        Add.page_ = "addPc";
        QVERIFY(OpenRequest::Decode(Add.Encode()));

        // HC에서 넘긴 자리는 그대로 범위가 된다. 압축 안이면 압축 파일이 있는 폴더다.
        for (const auto& Path : {Pc, Pc + "D:", Folder}) {
            const auto Args = SearchArguments("C:/x","C:/x",Path);
            QCOMPARE(Args,QStringList({"--scope",Path}));
            const auto Request = Launch::Parse(QStringList{"HyperSearch"} + Args);
            QVERIFY(Request);
            QCOMPARE(Request->scope_.value_or("x"),Path);
        }
        QCOMPARE(SearchArguments("C:/x","C:/x",Folder + "/a.zip!/b"),QStringList({"--scope",Folder}));
        QCOMPARE(SearchArguments("C:/x","C:/x","hc://PC/D:/x"),QStringList({"--scope="}));
        for (const auto* Bad : {"hc://PC/D:/x","hc:","HC://11111111-1111-4111-8111-111111111111/D:"})
            QVERIFY2(!Launch::Parse({"HyperSearch","--scope",Bad}),Bad);
    }

    void peerSend()
    {
        QTemporaryDir Root;
        const auto Scope = OpenScope(Root.path(), Root.path());
        QList<OpenRequest> Seen;
        OpenReceiver Receiver(nullptr, [] { return 1; }, [&](const auto& R) { Seen.append(R); });
        QVERIFY(Receiver.Listen(Scope));
        HcBridge Bridge({Root.path(),Root.path(),[](const auto&) { return GetCurrentProcessId(); },{}});
        QSignalSpy Done(&Bridge,&HcBridge::completed);
        const QString Pc = "hc://11111111-1111-4111-8111-111111111111/";
        Bridge.OpenLocation(Pc + "D:/a/%EA%B2%AC%EC%A0%81%EC%84%9C%20v2.xlsx");
        Bridge.SendToPanel(Pc + "D:/a",true,false);
        Bridge.OpenLocation(Pc + "D:/a.txt");
        Bridge.OpenSettings(HcBridge::Page::AddPc);
        QTRY_COMPARE_WITH_TIMEOUT(Done.size(),4,8000);
        QTRY_COMPARE(Seen.size(),4);
        QCOMPARE(Seen[0].folder_,Pc + "D:/a");
        QCOMPARE(Seen[0].cursor_,"견적서 v2.xlsx");
        QCOMPARE(Seen[1].folder_,Pc + "D:/a");
        QVERIFY(Seen[1].cursor_.isEmpty() && !Seen[1].newTab_);
        QCOMPARE(Seen[2].folder_,Pc + "D:");
        QCOMPARE(Seen[2].cursor_,"a.txt");
        QCOMPARE(Seen[3].page_,"addPc");
        for (const auto& Bad : {QString("hc://PC/D:/x"),QString("hc:/x"),Pc + "D:",Pc + "D:/a.zip!/b"}) {
            Bridge.OpenLocation(Bad);
            QCOMPARE(Done.last().first().value<Result>(),Result::Rejected);
        }
        QCOMPARE(Seen.size(),4);
    }

    void zOrder()
    {
        using C = HcBridge::Candidate;
        const C A{17,true,true}, B{25,true,true}, Hidden{39,false,false};
        QCOMPARE(HcBridge::Choose({}), 0u);
        QCOMPARE(HcBridge::Choose({A}), 17u);
        QCOMPARE(HcBridge::Choose({A,B}), 17u);
        QCOMPARE(HcBridge::Choose({Hidden,B,A}), 25u);
        QCOMPARE(HcBridge::Choose({Hidden}), 39u);
    }

    void modalAndLimit()
    {
        int Tabs = 63;
        QList<OpenRequest> Seen;
        OpenReceiver Receiver(nullptr, [&] { return Tabs; }, [&](const auto& R) { Seen.append(R); ++Tabs; });
        QDialog Modal;
        Modal.setModal(true);
        Modal.show();
        QTRY_VERIFY(QApplication::activeModalWidget());
        OpenRequest A{"C:/one", "a.txt"};
        QCOMPARE(Receiver.Accept(A), "OK\n");
        QCOMPARE(Receiver.Accept(A), "ACCEPTED\n");
        QCOMPARE(Receiver.Accept({"C:/two"}), "ERROR\n");
        QTest::qWait(130);
        QVERIFY(Seen.isEmpty());
        Modal.close();
        QTRY_COMPARE(Seen.size(), 1);
        QCOMPARE(Receiver.Accept(A), "ACCEPTED\n");
        QCOMPARE(Receiver.Accept({"C:/two"}), "ERROR\n");
        QCOMPARE(Receiver.Accept({"C:/two", {}, {}, false}), "OK\n");
        QTRY_COMPARE(Seen.size(), 2);
    }

    void commands_data()
    {
        QTest::addColumn<bool>("single");
        QTest::newRow("single-on") << true;
        QTest::newRow("single-off") << false;
    }

    void commands()
    {
        QFETCH(bool, single);
        QTemporaryDir Root;
        const auto Config = Root.filePath("시험 설정");
        QVERIFY(QDir().mkpath(Config));
        const auto Scope = OpenScope(Root.path(), Config);
        SingleInstance Legacy;
        if (single) QCOMPARE(Legacy.Start(Config, {}, [](const QJsonArray&) { return false; }), SingleInstance::Result::Primary);
        QList<OpenRequest> Seen;
        OpenReceiver Receiver(nullptr, [] { return 1; }, [&](const auto& R) { Seen.append(R); });
        QVERIFY(Receiver.Listen(Scope));
        std::atomic_int Starts = 0;
        // HC가 없을 때의 프로세스 시작만 대체한다. 송신·ACK·전달은 실제 사용자 전용 파이프를 쓴다.
        HcBridge Bridge({Root.path(),Config,
            [&](const auto& Key) { return Key == Scope && Starts.load() ? GetCurrentProcessId() : DWORD(0); },
            [&](const QString& Program, const QStringList& Args, const QString& Folder) {
                if (Program != Root.filePath("HyperCommander.exe") || Args != QStringList{"--config-dir",Config}
                    || Folder != Root.path()) return false;
                ++Starts;
                return true;
            }});
        QSignalSpy Done(&Bridge, &HcBridge::completed);
        Bridge.OpenLocation(Root.filePath("문서/보고서 원본.pdf"));
        Bridge.SendToPanel(Config,true,false);
        Bridge.OpenCommander();
        Bridge.OpenSettings(HcBridge::Page::FileIndex);
        Bridge.OpenSettings(HcBridge::Page::Theme);
        QTRY_COMPARE_WITH_TIMEOUT(Done.size(), 5, 12000);
        for (auto& Status : Done) QCOMPARE(Status.first().value<Result>(), Result::Accepted);
        QTRY_COMPARE(Seen.size(), 5);
        QCOMPARE(Starts.load(), 1);
        QCOMPARE(Seen[0].folder_, Root.filePath("문서"));
        QCOMPARE(Seen[0].cursor_, "보고서 원본.pdf");
        QVERIFY(Seen[0].newTab_);
        QCOMPARE(Seen[1].folder_, Config);
        QVERIFY(!Seen[1].newTab_);
        QVERIFY(Seen[2].folder_.isEmpty() && Seen[2].page_.isEmpty());
        QCOMPARE(Seen[3].page_, "fileIndex");
        QCOMPARE(Seen[4].page_, "theme");
        Bridge.OpenLocation("relative");
        QCOMPARE(Done.last().first().value<Result>(), Result::Rejected);
    }

    void processTargets()
    {
        // 각 자식은 고유 시험 루트의 수신기와 보이지 않는 창만 만든다. 실제 HC는 시작하지 않는다.
        QTemporaryDir Test;
        QVERIFY(Test.isValid());
        const auto Scope = OpenScope(Test.path(), Test.path());
        const auto Pid = [&] { return HcBridge::FirstWindow(Scope); };
        QCOMPARE(Pid(), 0u);
        QProcess A, B;
        const auto Start = [&](QProcess& Child, const QString& Mode) {
            auto Env = QProcessEnvironment::systemEnvironment();
            Env.insert("QT_QPA_PLATFORM","windows");
            Child.setProcessEnvironment(Env);
            Child.start(qApp->applicationFilePath(), {"--hc-probe",Test.path(),Mode});
            QVERIFY(Child.waitForStarted());
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(Test.filePath(Mode)), 5000);
        };
        Start(A,"single");
        QCOMPARE(Pid(), DWORD(A.processId()));
        Start(B,"multi");
        const auto Top = Pid();
        QVERIFY(Top == A.processId() || Top == B.processId());
        const auto Other = Top == A.processId() ? B.processId() : A.processId();
        const HcBridge::Target To{Test.path(),Test.path(),HcBridge::FirstWindow,{}};
        for (int I = 0; I < 2; ++I) {
            const auto Chosen = I ? Other : Top;
            QCOMPARE(Pid(), DWORD(Chosen));
            const OpenRequest Request{Test.path(),"원본 " + QString::number(I) + ".pdf"};
            QCOMPARE(HcBridge::Deliver(To,Request), Result::Accepted);
            auto& Process = Chosen == A.processId() ? A : B;
            QVERIFY(Process.waitForFinished(5000));
            QCOMPARE(Process.exitCode(),0);
            QFile Answer(Test.filePath(QString::number(Chosen)));
            QVERIFY(Answer.open(QFile::ReadOnly));
            QCOMPARE(Answer.readAll(),Request.Encode());
        }
        QCOMPARE(Pid(),0u);
    }

    void refusalAndAckLoss()
    {
        QTemporaryDir Root;
        const auto Scope = OpenScope(Root.path(), Root.path());
        std::atomic_int Starts = 0;
        HcBridge::Target To{Root.path(),Root.path(),[](const auto&) { return DWORD(0); },
            [&](const auto&, const auto&, const auto&) { ++Starts; return false; }};
        QCOMPARE(HcBridge::Deliver(To, {}), Result::Unavailable);
        QCOMPARE(Starts.load(), 1);
        To.first_ = [](const auto&) { return GetCurrentProcessId(); };
        const OpenRequest Request{"C:/one"};
        {
            int Tabs = 64;
            int Opened = 0;
            OpenReceiver Receiver(nullptr, [&] { return Tabs; }, [&](const auto&) { ++Opened; });
            QVERIFY(Receiver.Listen(Scope));
            const auto Once = [&] { return QtConcurrent::run([&] { return HcBridge::Deliver(To, Request, 2000); }); };
            auto Send = Once();
            QTRY_VERIFY(Send.isFinished());
            QCOMPARE(Send.result(), Result::Rejected);
            Tabs = 0;
            Send = Once();
            QTRY_VERIFY(Send.isFinished());
            QCOMPARE(Send.result(), Result::Accepted);
            Send = Once();
            QTRY_VERIFY(Send.isFinished());
            QCOMPARE(Send.result(), Result::AlreadyAccepted);
            QCOMPARE(Opened,1);
        }
        QLocalServer Silent;
        Silent.setSocketOptions(QLocalServer::UserAccessOption);
        QVERIFY(Silent.listen(OpenAddress(Scope,GetCurrentProcessId())));
        auto Send = QtConcurrent::run([&] { return HcBridge::Deliver(To, Request, 300); });
        QTRY_VERIFY(Silent.hasPendingConnections());
        auto* Peer = Silent.nextPendingConnection();
        QTRY_VERIFY(Peer->canReadLine());
        QCOMPARE(Peer->readLine(), Request.Encode());
        QTRY_VERIFY(Send.isFinished());
        QCOMPARE(Send.result(), Result::Timeout);
        QVERIFY(!Silent.hasPendingConnections());
        QCOMPARE(Starts.load(), 1);
    }
};

int main(int argc, char** argv)
{
    QApplication App(argc, argv);
    const auto Args = App.arguments();
    if (Args.value(1) == "--hc-probe") {
        const auto Root = Args.value(2), Mode = Args.value(3);
        if (!QFileInfo(Root).isDir() || (Mode != "single" && Mode != "multi")) return 2;
        SingleInstance Legacy;
        if (Mode == "single" && Legacy.Start(Root, {}, [](const QJsonArray&) { return false; }) != SingleInstance::Result::Primary) return 3;
        OpenReceiver Receiver(nullptr, [] { return 0; }, [&](const auto& Request) {
            QFile ResultFile(QDir(Root).filePath(QString::number(App.applicationPid())));
            if (!ResultFile.open(QFile::WriteOnly | QFile::NewOnly)) { App.exit(4); return; }
            ResultFile.write(Request.Encode());
            QTimer::singleShot(100,&App,&QCoreApplication::quit);
        });
        if (!Receiver.Start(OpenScope(Root,Root))) return 5;
        QFile Ready(QDir(Root).filePath(Mode));
        if (!Ready.open(QFile::WriteOnly | QFile::NewOnly)) return 6;
        Ready.close();
        QTimer::singleShot(15000,&App,[&] { App.exit(7); });
        return App.exec();
    }
    BridgeTests Tests;
    return QTest::qExec(&Tests, argc, argv);
}
#include "tst_hcBridge.moc"
