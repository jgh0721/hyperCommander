#include "stdafx.h"
#include "harness.hpp"
#include "loopback.hpp"
#include "pluginHost/remote/auth/store.hpp"
#include "test.hpp"
#include <QElapsedTimer>
#include <QTemporaryDir>
using namespace hc::remote;
using namespace hc::remote::test;
namespace
{
    QJsonObject item(int Port, QString Method = "password")
    {
        auto I = profiles::NewItem("loop", "127.0.0.1", "test");
        I["auth"] = QJsonArray{QJsonObject{{"kind", Method}}};
        I["port"] = Port;
        return I;
    }
    bool ok(const Frame &F)
    {
        return F.kind_ == Kind::Response && F.Fields().value(1).toByteArray() == "fixture-ok";
    }
    int unit()
    {
        QTemporaryDir D;
        CHECK(D.isValid());
        Store St(D.path());
        auto Key = Store::Binding(item(22), "password", "");
        QString Old;
        CHECK(St.Check("server.invalid", "ssh-ed25519", "AQID", false, Old) == Trust::Unknown);
        CHECK(St.Check("server.invalid", "ssh-ed25519", "AQID", true, Old) == Trust::Known);
        CHECK(St.Check("server.invalid", "ssh-ed25519", "BAUG", false, Old) == Trust::Changed);
        QFile User(D.filePath("user_known_hosts"));
        CHECK(User.open(QIODevice::WriteOnly));
        auto Record = QByteArray("@revoked server.invalid ssh-ed25519 AQID\n");
        CHECK(User.write(Record) == Record.size());
        User.close();
        CHECK(St.Check("server.invalid", "ssh-ed25519", "AQID", true, Old) == Trust::Revoked);
        CHECK(User.open(QIODevice::ReadOnly) && User.readAll() == Record);
        User.close();
        Secret V;
        V.Set("fixture-sensitive-text");
        CHECK(St.SecretFile(Key, V, true));
        Secret Read;
        CHECK(St.SecretFile(Key, Read, false) && V.bytes_ == Read.bytes_);
        CHECK(!St.SecretFile(Key + "changed", Read, false));
        QFile File(D.filePath("private/remote/secrets.v1"));
        CHECK(File.open(QIODevice::ReadOnly));
        auto Bytes = File.readAll();
        CHECK(!Bytes.contains(V.bytes_));
        File.close();
        QLockFile Lock(File.fileName() + ".lock");
        CHECK(Lock.tryLock(0));
        V.Set("new");
        CHECK(!St.SecretFile(Key, V, true));
        CHECK(File.open(QIODevice::ReadOnly) && File.readAll() == Bytes);
        auto F = Respond(3, {7, Choice::Once, Remember::Session, "sample"});
        CHECK(ReadAnswer(F.body_) && ReadAnswer(F.body_)->secret_ == "sample");
        CHECK(!ReadAnswer(F.body_ + "!"));
        return 0;
    }
    struct Capture : Harness
    {
        using Harness::Harness;
        QList<QCborMap> prompts_;
        Frame AnswerPrompt(quint64 Id, const QCborMap &M) override
        {
            prompts_.append(M);
            return Harness::AnswerPrompt(Id, M);
        }
    };
    int review(QString Mode)
    {
        QTemporaryDir D;
        Server S;
        S.process_.setWorkingDirectory(D.path());
        CHECK(D.isValid() && S.Start(Mode));
        auto I = item(S.port_, Mode == "kbd" ? "keyboardInteractive" : "password");
        auto Id = I["id"].toString();
        if (Mode == "partial")
            I["auth"] = QJsonArray{QJsonObject{{"kind", "keyboardInteractive"}},
                                   QJsonObject{{"kind", "key"}, {"path", D.filePath("fixture.key")}}};
        if (Mode == "dual")
        {
            QFile Key(D.filePath("rsa.pub")), Known(D.filePath("user_known_hosts"));
            CHECK(Key.open(QIODevice::ReadOnly) && Known.open(QIODevice::WriteOnly));
            CHECK(Known.write("[127.0.0.1]:" + QByteArray::number(S.port_) + " ssh-rsa " + Key.readAll() + "\n") > 0);
        }
        CHECK(Write(D.path(), {I}));
        Capture H(D.path());
        H.save_ = true;
        auto Close = qScopeGuard([&] { H.Shutdown(); });
        if (Mode == "agent")
        {
            auto R = H.Run({"agent.list"});
            CHECK(R.kind_ == Kind::Response && R.Fields().value(2).isInteger());
            return 0;
        }
        if (Mode == "timeout")
        {
            CHECK(H.Run({"wait", {}, 0, 200}).Fields().value(2).toString() == "link.timeout");
            return 0;
        }
        if (Mode == "sftp")
        {
            auto Options = I["advanced"].toObject();
            Options["allowExec"] = false;
            I["advanced"] = Options;
            auto R = H.Run({"test", Id, 0, 30000, {{1, QJsonDocument(QJsonArray{I}).toJson()}}});
            CHECK(R.kind_ == Kind::Response && R.Fields().value(5).toInteger() == 3 &&
                  R.Fields().value(6).toInteger(-1) == 0 && !R.Fields().value(7).toString().isEmpty() &&
                  R.Fields().value(8).toInteger(-1) >= 0 && S.Count("exec") == 0);
            return 0;
        }
        if (Mode == "settings")
        {
            auto R = H.Run({"test", Id, 0, 30000, {{1, QJsonDocument(QJsonArray{I}).toJson()}}});
            CHECK(R.kind_ == Kind::Response && R.Fields().value(1).toString() == S.pin_ &&
                  R.Fields().value(2).toString() == "127.0.0.1" && !R.Fields().value(4).toString().isEmpty());
            CHECK(R.Fields().value(5).toInteger(-1) == 0 && R.Fields().value(6).toInteger() == 1 &&
                  !R.Fields().value(7).toString().isEmpty() && R.Fields().value(8).toInteger(-1) >= 0);
            // A v1 consumer uses only keys 1-4, and an old producer omits the rest.
            auto Legacy = R.Fields();
            for (int K = 5; K <= 8; ++K)
                Legacy.remove(K);
            CHECK(Legacy.size() == 4 && Legacy.value(1) == R.Fields().value(1) && Legacy.value(5).isUndefined());
            CHECK(H.Run({"trust.get", Id}).Fields().value(1).toArray().size() == 1);
            CHECK(H.Run({"secret.get", Id}).Fields().value(1).toArray() == QCborArray{"password"});
            CHECK(H.Run({"secret.forget", Id, 0, 30000, {{1, ""}}}).Fields().value(1).toInteger() == 1);
            CHECK(H.Run({"trust.forget", Id}).Fields().value(1).toInteger() == 1);
            for (auto Op : {"cache.stat", "cache.clear"})
                CHECK(H.Run({Op, Id}).Fields().value(2).toInteger(-1) == 0);
            return 0;
        }
        if (Mode == "markers")
        {
            QFile F(D.filePath("user_known_hosts"));
            CHECK(F.open(QIODevice::WriteOnly));
            F.write("@cert-authority h ssh-ed25519 AQID\n@revoked h ssh-ed25519 BAUG\n");
            F.close();
            QString Old;
            CHECK(Store(D.path()).Check("h", "ssh-ed25519", "AQID", false, Old) == Trust::Unknown);
            return 0;
        }
        if (Mode == "waiting")
        {
            auto T = H.client_.Submit({"open", Id});
            QDeadlineTimer End(3000);
            std::optional<Frame> Prompt;
            while (!End.hasExpired() && !(Prompt = T.Take()))
                QThread::msleep(5);
            CHECK(Prompt && Prompt->kind_ == Kind::Prompt);
            auto T2 = H.client_.Submit({"open", Id, 0, 200});
            QThread::msleep(350);
            auto Event = T2.Take();
            CHECK(Event && Event->Fields().value(1).toString() == "auth.waiting" && !T2.result_.isFinished());
            H.client_.Send(H.AnswerPrompt(T.id_, Prompt->Fields()));
            while (!T.result_.isFinished() && !End.hasExpired())
            {
                if (auto F = T.Take())
                    H.client_.Send(H.AnswerPrompt(T.id_, F->Fields()));
                QThread::msleep(5);
            }
            CHECK(T.result_.isFinished() && H.client_.Wait(T2).kind_ == Kind::Response);
            return 0;
        }
        CHECK(ok(H.Command(Id)));
        if (Mode == "dual")
            CHECK(!H.hosts_);
        if (Mode == "partial")
            CHECK(H.inputs_ == 2 && S.Count("publickey") == 1);
        if (Mode == "kbd")
            CHECK(H.inputs_ == 2 && H.prompts_[1].value(2).toString() == "auth.required" &&
                  H.prompts_[2].value(11).toInteger() == 1 && H.prompts_[1].value(15).toString() == "Challenge");
        if (Mode == "address")
            CHECK(H.prompts_.first().value(8).toString() == "127.0.0.1");
        if (Mode == "latency")
        {
            QList<qint64> Durations;
            for (int N = 0; N < 31; ++N)
            {
                QElapsedTimer Timer;
                Timer.start();
                CHECK(ok(H.client_.Wait(
                    H.client_.Submit({"exec", Id, 0, 30000, {{1, QByteArray("echo fixture")}}, profiles::NewId()}))));
                Durations.append(Timer.nsecsElapsed());
            }
            std::sort(Durations.begin(), Durations.end());
            qInfo() << "command median ns" << Durations[15];
            CHECK(Durations[15] <= 3000000);
        }
        return 0;
    }
    int shared()
    {
        QTemporaryDir D;
        Server S;
        CHECK(D.isValid() && S.Start());
        auto I = item(S.port_);
        auto Id = I["id"].toString();
        CHECK(Write(D.path(), {I}));
        Harness H(D.path());
        H.save_ = true;
        QProcess Child;
        Child.start(QCoreApplication::applicationFilePath(), {"child", D.path(), Id});
        CHECK(Child.waitForStarted(5000));
        auto Result = H.Command(Id);
        CHECK(ok(Result));
        CHECK(Child.waitForFinished(15000) && Child.exitCode() == 0);
        auto Counts = Child.readAllStandardOutput().trimmed().split(' ');
        CHECK(Counts.size() == 2 && Counts[0].toInt() + H.hosts_ == 1 && Counts[1].toInt() + H.inputs_ == 1);
        CHECK(ok(H.Command(Id)));
        CHECK(S.Count("connected") == 1 && S.Count("authenticated") == 1 && S.Count("password") == 1 &&
              S.Count("channel") == 3 && S.Count("exec") == 3);
        H.Shutdown();
        CHECK(S.process_.waitForFinished(3000) || S.process_.state() == QProcess::NotRunning);
        QFile Secrets(D.filePath("private/remote/secrets.v1"));
        CHECK(Secrets.open(QIODevice::ReadOnly) && !Secrets.readAll().contains("fixture-password"));
        Server Changed;
        CHECK(Changed.Start("password", S.port_));
        Harness Next(D.path());
        auto Response = Next.Run({"open", Id});
        CHECK(Response.kind_ == Kind::Error && Response.Fields().value(2).toString() == "host.changed" && !Next.hosts_ &&
              !Next.inputs_ && !Changed.Count("password"));
        Next.Shutdown();
        return 0;
    }
    int scenario(QString Mode, bool Cancel = false)
    {
        QTemporaryDir D;
        Server S;
        CHECK(D.isValid() && S.Start(Mode));
        auto I = item(S.port_, Mode == "otp" ? "keyboardInteractive" : "password");
        if (Mode == "otp")
            I["auth"] = QJsonArray{QJsonObject{{"kind", "password"}}, QJsonObject{{"kind", "keyboardInteractive"}}};
        CHECK(Write(D.path(), {I}));
        Harness H(D.path());
        H.cancelOtp_ = Cancel;
        auto F = H.Command(I["id"].toString());
        if (Mode == "reject")
        {
            CHECK(F.kind_ == Kind::Error && H.inputs_ == 3 && S.Count("password") == 3);
        }
        else if (Cancel)
        {
            CHECK(F.kind_ == Kind::Error && H.inputs_ == 2 && S.Count("authenticated") == 0);
        }
        else
            CHECK(ok(F) && H.inputs_ == 2 && S.Count("otp") == 2);
        H.Shutdown();
        return 0;
    }
    int cancelConnect()
    {
        QTemporaryDir D;
        Server S;
        CHECK(D.isValid() && S.Start("password", 0, 0, 3500));
        auto I = item(S.port_);
        CHECK(Write(D.path(), {I}));
        Harness H(D.path());
        auto T = H.client_.Submit({"open", I["id"].toString()});
        for (int I = 0; I < 40 && !S.Count("connected"); ++I)
            QThread::msleep(5);
        CHECK(S.Count("connected") == 1);
        QElapsedTimer Clock;
        Clock.start();
        std::stop_source Stop;
        Stop.request_stop();
        auto F = H.client_.Wait(T, Stop.get_token());
        CHECK(F.kind_ == Kind::Error && F.Fields().value(2).toString() == "cancel" && Clock.elapsed() < 2000 &&
              !H.client_.Pending());
        H.Shutdown();
        return 0;
    }
    int key(bool Encrypted)
    {
        QTemporaryDir D;
        Server S;
        CHECK(D.isValid());
        S.process_.setWorkingDirectory(D.path());
        CHECK(S.Start(Encrypted ? "encrypted" : "key"));
        auto I = item(S.port_);
        I["auth"] = QJsonArray{QJsonObject{{"kind", "key"}, {"path", D.filePath("fixture.key")}}};
        CHECK(Write(D.path(), {I}));
        Harness H(D.path());
        auto F = H.Command(I["id"].toString());
        CHECK(ok(F) && H.inputs_ == int(Encrypted) && S.Count("publickey") == 1);
        H.Shutdown();
        return 0;
    }
    int configReuse()
    {
        QTemporaryDir D;
        Server S;
        CHECK(D.isValid() && S.Start());
        auto I = item(S.port_);
        auto Id = I["id"].toString();
        CHECK(Write(D.path(), {I}));
        QFile Config(D.filePath("HyperCommander.json"));
        CHECK(Config.open(QIODevice::Append) && Config.write(QByteArray(2097152, ' ')) == 2097152);
        Config.close();
        Harness H(D.path());
        CHECK(ok(H.Command(Id)));
        auto Pid = H.Run({"status"}).Fields().value(1).toString().section('-', 0, 0).toUInt();
        HANDLE Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Pid);
        CHECK(Process);
        auto Guard = qScopeGuard([&] { CloseHandle(Process); });
        IO_COUNTERS Before{}, After{};
        CHECK(GetProcessIoCounters(Process, &Before));
        CHECK(H.Run({"open", Id}).kind_ == Kind::Response);
        CHECK(GetProcessIoCounters(Process, &After));
        qInfo() << "broker read bytes on reuse" << After.ReadTransferCount - Before.ReadTransferCount;
        CHECK(Write(D.path(), {}));
        CHECK(H.Run({"open", Id}).kind_ == Kind::Error);
        H.Shutdown();
        CHECK(After.ReadTransferCount - Before.ReadTransferCount < 1048576);
        return 0;
    }
    int reconnect()
    {
        QTemporaryDir D;
        Server S;
        CHECK(D.isValid() && S.Start("disconnect"));
        auto I = item(S.port_);
        auto A = I["advanced"].toObject();
        A["keepAliveSec"] = 1;
        I["advanced"] = A;
        CHECK(Write(D.path(), {I}));
        Harness H(D.path());
        CHECK(ok(H.Command(I["id"].toString())));
        QDeadlineTimer Until(5500);
        while (!Until.hasExpired() && S.Count("authenticated") < 2)
            QThread::msleep(20);
        CHECK(S.Count("authenticated") == 2 && S.Count("exec") == 1);
        CHECK(ok(H.Command(I["id"].toString())) && H.inputs_ == 1 && H.hosts_ == 1);
        H.Shutdown();
        return 0;
    }
    int persisted()
    {
        QTemporaryDir D;
        Server S;
        CHECK(D.isValid() && S.Start("twice"));
        auto I = item(S.port_);
        I["remember"] = QJsonObject{{"password", "windows"}, {"passphrase", "ask"}};
        CHECK(Write(D.path(), {I}));
        for (int N = 0; N < 2; ++N)
        {
            Harness H(D.path());
            H.save_ = true;
            auto F = H.Command(I["id"].toString());
            CHECK(ok(F) && H.hosts_ == 1 - N && H.inputs_ == 1 - N);
            H.Shutdown();
        }
        CHECK(S.Count("connected") == 2 && S.Count("authenticated") == 2);
        return 0;
    }
    int probe()
    {
        Server S;
        CHECK(S.Start());
        QProcess P;
        P.start(QCoreApplication::applicationDirPath() + "/hc_remote_probe.exe",
                {"127.0.0.1", QString::number(S.port_), "test", "password", "echo fixture"});
        CHECK(P.waitForStarted(5000));
        P.write(S.pin_ + "\nfixture-password\n");
        P.closeWriteChannel();
        CHECK(P.waitForFinished(10000));
        auto Err = P.readAllStandardError();
        CHECK(Err.contains(S.pin_) && !Err.contains("fixture-password"));
        CHECK(P.exitCode() == 0 && P.readAllStandardOutput() == "fixture-ok");
        return 0;
    }
    int jump()
    {
        QTemporaryDir D;
        Server End, Jump, Entry;
        CHECK(D.isValid() && End.Start() && Jump.Start("password", 0, End.port_));
        CHECK(Entry.Start("password", 0, Jump.port_));
        auto First = item(Entry.port_);
        auto A = item(Jump.port_), B = item(End.port_);
        A["jumpId"] = First["id"];
        B["jumpId"] = A["id"];
        CHECK(Write(D.path(), {First, A, B}));
        Harness H(D.path());
        auto F = H.Command(B["id"].toString());
        CHECK(ok(F) && H.hosts_ == 3 && H.inputs_ == 3 && Entry.Count("forward") == 1 && Jump.Count("forward") == 1 &&
              End.Count("authenticated") == 1);
        H.Shutdown();
        return 0;
    }
} // namespace
int RemoteUiTests(int argc, char **argv);
int main(int argc, char **argv)
{
    if (argc == 2 && QByteArray(argv[1]).startsWith("ui-"))
        return RemoteUiTests(argc, argv);
    QCoreApplication App(argc, argv);
    if (argc == 4)
    {
        Harness H(App.arguments()[2]);
        H.save_ = true;
        CHECK(ok(H.Command(App.arguments()[3])));
        printf("%d %d\n", H.hosts_, H.inputs_);
        return 0;
    }
    if (App.arguments().last() == "unit")
        return unit();
    if (App.arguments().last() == "review")
    {
        int Errors = 0;
        for (auto Mode :
             {"dual", "markers", "latency", "partial", "kbd", "timeout", "waiting", "address", "agent", "settings", "sftp"})
        {
            qInfo() << Mode;
            Errors += review(Mode);
        }
        return Errors;
    }
    CHECK(configReuse() == 0);
    CHECK(shared() == 0);
    CHECK(persisted() == 0);
    CHECK(probe() == 0);
    CHECK(cancelConnect() == 0);
    CHECK(key(false) == 0);
    CHECK(key(true) == 0);
    CHECK(scenario("reject") == 0);
    CHECK(scenario("otp") == 0);
    CHECK(scenario("otp", true) == 0);
    CHECK(jump() == 0);
    CHECK(reconnect() == 0);
    return 0;
}
