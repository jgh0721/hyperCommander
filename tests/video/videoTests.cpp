#include "stdafx.h"
#include "videoTests.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "contract/compositionTarget.hpp"
#include "contract/fakeVideoSession.hpp"
#include "service/videoClient.hpp"
#include "service/videoHost.hpp"
#include "service/pipWindowHost.h"
#include "service/resumeStore.hpp"
#include "service/videoWire.hpp"
#include <QApplication>
#include <QMenu>
#include <QScopeGuard>
#include <QtTest>
#include <Aclapi.h>
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    namespace
    {
        OpenRequest sample(bool Warp = false)
        {
            OpenRequest R;
            R.path_ = "C:/video/sample.mp4";
            R.start_ = Start::Play;
            R.hardware_ = !Warp;
            return R;
        }
        struct Environment
        {
            QTemporaryDir dir_;
            ~Environment() { StopVideoHostForUpdate(dir_.path()); }
        };
        int child(const QString &Config, const QString &Mode)
        {
            // Match the built-in viewer: its Job and every process it starts
            // are torn down when the viewer closes.
            remote::Handle Job;
            if (Mode == "job-child")
            {
                Job = remote::Handle(CreateJobObjectW(nullptr, nullptr));
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
                Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                if (!Job ||
                    !SetInformationJobObject(Job.value_, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)) ||
                    !AssignProcessToJobObject(Job.value_, GetCurrentProcess()))
                    return 22;
            }
            VideoClient C(Config);
            C.SetKeepPipOnExit(Mode == "keep");
            C.SetRole(Mode == "child" || Mode == "job-child" ? ClientRole::Child : ClientRole::Main);
            auto S = C.CreateSession();
            QObject::connect(S, &IVideoSession::SnapshotChanged, S, [&](const PlaybackSnapshot &Snap) {
                if (Snap.state_ == State::Playing && Mode != "plain")
                    C.SendToPip(S);
                if ((Snap.state_ == State::Playing && Mode == "plain") || Snap.place_ == Place::Pip)
                {
                    QFile F(Config + "/ready");
                    if (F.open(QIODevice::WriteOnly))
                    {
                        if (!Job)
                            F.write("1");
                        else
                        {
                            remote::Handle Host(
                                OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(C.HostPid())));
                            BOOL Inside = FALSE;
                            F.write(Host && IsProcessInJob(Host.value_, Job.value_, &Inside)
                                        ? (Inside ? "inside" : "outside")
                                        : "unknown");
                        }
                    }
                }
            });
            S->SetViewport({160, 90});
            S->Open(sample());
            QTimer::singleShot(30000, qApp, &QCoreApplication::quit);
            return qApp->exec();
        }
        bool bars(HWND Window, HWND Child)
        {
            RECT R{};
            GetClientRect(Window, &R);
            auto Dc = CreateCompatibleDC(nullptr);
            BITMAPINFO Info{};
            Info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            Info.bmiHeader.biWidth = R.right;
            Info.bmiHeader.biHeight = -R.bottom;
            Info.bmiHeader.biPlanes = 1;
            Info.bmiHeader.biBitCount = 32;
            void *Bits = nullptr;
            auto Bitmap = CreateDIBSection(Dc, &Info, DIB_RGB_COLORS, &Bits, nullptr, 0);
            auto Old = SelectObject(Dc, Bitmap);
            bool Ok = Bits && PrintWindow(Window, Dc, PW_RENDERFULLCONTENT | PW_CLIENTONLY);
            GdiFlush();
            if (Ok)
            {
                QImage Image(static_cast<uchar *>(Bits), R.right, R.bottom, QImage::Format_RGB32);
                RECT Area{};
                GetClientRect(Child, &Area);
                int N = 0;
                for (auto Color : {Qt::red, Qt::green, Qt::blue, Qt::yellow})
                {
                    auto Pixel = Image.pixelColor((2 * N + 1) * Area.right / 8, Area.bottom / 4);
                    ++N;
                    Ok &= Pixel == QColor(Color);
                }
            }
            SelectObject(Dc, Old);
            DeleteObject(Bitmap);
            DeleteDC(Dc);
            return Ok;
        }
    } // namespace
    class VideoTests final : public QObject
    {
        Q_OBJECT
      private slots:
        void roundTrip()
        {
            MediaInfo M;
            M.durationMs_ = 123456;
            M.audio_.append(AudioTrack{1, "ko", "AAC", "5.1"});
            M.subtitles_.append(SubtitleTrack{3, "en", "ASS"});
            M.chapters_.append(Chapter{123, "A"});
            MediaInfo Out;
            QVERIFY(FromJson(ToJson(M), Out));
            QCOMPARE(ToJson(Out), ToJson(M));
            Command C{Action::Open};
            C.request_ = sample();
            C.request_.path_ = "//server/share/a.mp4";
            Command Copy;
            QVERIFY(FromJson(ToJson(C), Copy));
            QCOMPARE(ToJson(Copy), ToJson(C));
            for (int I = 1; I <= int(Action::SetOverlayControls); ++I)
            {
                C.action_ = Action(I);
                C.text_ = "D:/a.srt";
                C.size_ = {100, 50};
                C.value_ = C.action_ == Action::SetRotation ? 90 : 1;
                QVERIFY2(FromJson(ToJson(C), Copy), qPrintable(QString::number(I)));
                QCOMPARE(ToJson(Copy), ToJson(C));
            }
        }
        void ranges()
        {
            Command C{Action::Open};
            C.request_ = sample();
            Command Out;
            for (auto Bad :
                 {"", "a.mp4", "https://a/a.mp4", "//./pipe/file", "//?/GLOBALROOT/Device/Volume", "C:/a.mp4:stream"})
            {
                C.request_.path_ = Bad;
                QVERIFY(!FromJson(ToJson(C), Out));
            }
            C.action_ = Action::SetOverlayControls;
            C.enabled_ = true;
            QVERIFY(FromJson(ToJson(C), Out) && Out.enabled_);
            QVERIFY(!IsPlaybackControl(C.action_));
            QVERIFY(!IsSessionPreference(C.action_));
            auto Invalid = ToJson(C);
            Invalid["enabled"] = 1;
            QVERIFY(!FromJson(Invalid, Out));
            Invalid.remove("enabled");
            QVERIFY(!FromJson(Invalid, Out));
            C.action_ = Action::SetVolume;
            C.value_ = 201;
            QVERIFY(!FromJson(ToJson(C), Out));
            C.action_ = Action::SetRate;
            C.rate_ = 2.01;
            QVERIFY(!FromJson(ToJson(C), Out));
            C.action_ = Action::StepFrame;
            C.value_ = 0;
            QVERIFY(!FromJson(ToJson(C), Out));
            C.action_ = Action::SetLoop;
            C.positionMs_ = 50;
            C.endMs_ = 40;
            QVERIFY(!FromJson(ToJson(C), Out));
            C.action_ = Action::RequestThumbnail;
            C.size_ = {2049, 40};
            QVERIFY(!FromJson(ToJson(C), Out));
            auto J = ToJson(PlaybackSnapshot{});
            PlaybackSnapshot S;
            J["volume"] = 1.25;
            QVERIFY(!FromJson(J, S));
            J["volume"] = 100;
            J["state"] = 88;
            QVERIFY(!FromJson(J, S));
            J = ToJson(MediaInfo{});
            QJsonArray A;
            for (int I = 0; I < 257; ++I)
                A.append(QJsonObject{});
            J["audio"] = A;
            MediaInfo M;
            QVERIFY(!FromJson(J, M));
        }
        void malformed()
        {
            using namespace hc::remote;
            auto Make = [](int Version, int W) {
                return Frame{Kind::Event, 1, 0, 1,
                             Encode({{1, Version}, {2, QByteArray("{\"op\":\"scene\"}")}, {3, W}, {4, W}})};
            };
            Packet Data;
            auto Good = Make(1, 10);
            QVERIFY(ReadHeader(Good, 1, Data, true));
            QVERIFY(!ReadHeader(Good, 2, Data, true));
            QVERIFY(!ReadHeader(Make(2, 10), 1, Data, true));
            QVERIFY(!ReadHeader(Make(1, 12000), 1, Data, true));
            QVERIFY(!ReadHeader(Good, 1, Data, false));
            for (int Byte : {4, 12})
            {
                auto Raw = Pack(Good);
                Raw[Byte] = char(0xff);
                Decoder D;
                QList<Frame> Frames;
                QVERIFY(!D.Feed(Raw, Frames));
            }
        }
        void fake()
        {
            FakeVideoSession S;
            MediaInfo M;
            M.durationMs_ = 10000;
            M.chapters_.append(Chapter{123, "one"});
            S.SetMedia(M);
            S.SetOpenFailure(Failure{FailureKind::Protected, "DRM"});
            QSignalSpy Errors(&S, &IVideoSession::Failed);
            S.Open(sample());
            QTRY_COMPARE(Errors.size(), 1);
            S.SetOpenFailure({});
            S.Retry();
            QTRY_VERIFY(S.Snapshot().positionMs_ > 0);
            QCOMPARE(S.Info().chapters_.size(), 1);
            QSignalSpy Notes(&S, &IVideoSession::Notified);
            S.Notify({NoticeKind::Cpu});
            QCOMPARE(Notes.size(), 1);
            QSignalSpy Thumbs(&S, &IVideoSession::ThumbnailReady);
            S.SetThumbnail(QImage(20, 10, QImage::Format_RGB32));
            S.RequestThumbnail(42, {10, 5}, 17);
            QTRY_COMPARE(Thumbs.size(), 1);
            QCOMPARE(Thumbs.first()[2].value<QImage>().size(), QSize(10, 5));
        }
        void resume()
        {
            QTemporaryDir D;
            QFile F(D.filePath("a"));
            QVERIFY(F.open(QIODevice::WriteOnly));
            F.write("a");
            F.close();
            ResumeStore R(D.path());
            auto Key = R.FileKey(F.fileName());
            QVERIFY(!Key.isEmpty());
            R.Save(Key, 12000, 300000);
            QCOMPARE(R.Lookup(Key), -1);
            R.Save(Key, 12000, 400000);
            QCOMPARE(ResumeStore(D.path()).Lookup(Key), 12000);
            QVERIFY(F.open(QIODevice::Append));
            F.write("b");
            F.close();
            QCOMPARE(R.Lookup(R.FileKey(F.fileName())), -1);
            R.Save(Key, 380001, 400000);
            QCOMPARE(ResumeStore(D.path()).Lookup(Key), -1);
        }
        void noLaunch()
        {
            Environment Env;
            auto Scope = remote::Scope::Current(Env.dir_.path(), remote::PipeEndpoint::Video);
            QVERIFY(Scope);
            for (auto Role : {ClientRole::Main, ClientRole::Child, ClientRole::Standalone})
            {
                VideoClient Client(Env.dir_.path());
                QSignalSpy Connections(&Client, &VideoClient::HostConnectedChanged);
                QSignalSpy Lost(&Client, &VideoClient::HostLost);
                QSignalSpy Released(&Client, &VideoClient::TargetsReleased);
                Client.SetRole(Role);
                Client.SetKeepPipOnExit(true);
                QVERIFY(Client.SetPipSettings({{"pipTopmost", false}}));
                Client.OpenInPip(sample());
                Client.StepLast(1);
                Client.ControlLast({Action::Play});
                Client.ReleaseIfTarget({sample().path_}, 41);
                QCOMPARE(Released.size(), 1);
                QCOMPARE(Released.first().first().toLongLong(), 41);
                auto Empty = Client.TakePip(Place::Panel);
                QSignalSpy Done(Empty, &IVideoSession::PipUnavailable);
                QSignalSpy NoRelease(Empty, &IVideoSession::FileReleased);
                QTRY_COMPARE(Done.size(), 1);
                QCOMPARE(Empty->Snapshot().state_, State::Idle);
                QVERIFY(NoRelease.isEmpty());
                QTest::qWait(150);
                bool Absent = false;
                QVERIFY(!remote::Connect(*Scope, QDeadlineTimer(2000), {}, &Absent));
                QVERIFY(Absent);
                QVERIFY(!Client.HostConnected());
                QVERIFY(Connections.isEmpty() && Lost.isEmpty());
            }
        }
        void discoverAndRestart()
        {
            Environment Env;
            VideoClient Main(Env.dir_.path());
            QSignalSpy Changed(&Main, &VideoClient::HostConnectedChanged);
            Main.SetRole(ClientRole::Main);
            QVERIFY(!Main.HostConnected());
            for (int I = 0; I < 2; ++I)
            {
                VideoClient Viewer(Env.dir_.path());
                Viewer.SetRole(ClientRole::Standalone);
                auto S = Viewer.CreateSession();
                QElapsedTimer Clock;
                Clock.start();
                S->Open(sample());
                QTRY_VERIFY_WITH_TIMEOUT(Main.HostConnected(), 1000);
                qInfo() << "viewer Open to Main connected (ms)" << Clock.elapsed();
                QVERIFY(Clock.elapsed() < 1000);
                QTRY_COMPARE(S->Snapshot().state_, State::Playing);
                QCOMPARE(Main.HostPid(), Viewer.HostPid());
                QTRY_COMPARE(Main.LastSequence(), S->Snapshot().playSequence_);
                QCOMPARE(Changed.size(), I * 2 + 1);
                QCOMPARE(Changed.last().first().toBool(), true);
                VideoClient Late(Env.dir_.path());
                Late.SetRole(ClientRole::Standalone);
                QTRY_VERIFY(Late.HostConnected());
                QCOMPARE(Late.HostPid(), Main.HostPid());
                QVERIFY(StopVideoHostForUpdate(Env.dir_.path()));
                QTRY_VERIFY(!Main.HostConnected());
                QCOMPARE(Changed.size(), I * 2 + 2);
                QCOMPARE(Changed.last().first().toBool(), false);
                QCOMPARE(Main.HostPid(), 0);
                QVERIFY(Main.LastPlayedId().isEmpty());
            }
        }
        void stepOwners()
        {
            Environment Env;
            VideoClient Main(Env.dir_.path()), Viewer(Env.dir_.path());
            Main.SetRole(ClientRole::Main);
            Viewer.SetRole(ClientRole::Child);
            QSignalSpy PanelSteps(&Main, &VideoClient::StepRequested);
            QSignalSpy ViewerSteps(&Viewer, &VideoClient::StepRequested);
            QSignalSpy PipSteps(&Viewer, &VideoClient::PipStepRequested);
            auto Panel = Main.CreateSession();
            auto Film = Viewer.CreateSession();
            Panel->Open(sample());
            QTRY_VERIFY(Main.LastSequence() > 0);
            auto Before = Main.LastSequence();
            Viewer.StepLast(0);
            Viewer.StepLast(-1);
            QTRY_COMPARE(PanelSteps.size(), 1);
            QCOMPARE(PanelSteps.first()[0].value<IVideoSession *>(), Panel);
            QCOMPARE(PanelSteps.first()[1].toInt(), -1);
            QCOMPARE(Main.LastSequence(), Before);
            auto R = sample();
            R.path_ = Env.dir_.filePath("viewer.mp4");
            R.purpose_ = Purpose::Viewer;
            Film->Open(R);
            QTRY_VERIFY(Main.LastSequence() > Before);
            auto Id = Main.LastPlayedId();
            Before = Main.LastSequence();
            auto Next = R;
            Next.path_ = Env.dir_.filePath("next.mp4");
            connect(&Viewer, &VideoClient::StepRequested, &Viewer, [Next](IVideoSession *Session, int Step) {
                if (Step == 1)
                    Session->Open(Next);
            });
            Main.StepLast(1);
            QTRY_COMPARE(ViewerSteps.size(), 1);
            QCOMPARE(ViewerSteps.first()[0].value<IVideoSession *>(), Film);
            QCOMPARE(ViewerSteps.first()[1].toInt(), 1);
            QTRY_VERIFY(Main.LastSequence() > Before);
            QCOMPARE(Main.LastPlayedId(), Id);
            Viewer.SendToPip(Film);
            QTRY_VERIFY(Viewer.OwnsPip());
            Main.StepLast(-1);
            QTRY_COMPARE(PipSteps.size(), 1);
            QCOMPARE(PipSteps.first()[0].toInt(), -1);
            QCOMPARE(PipSteps.first()[1].value<OpenRequest>().path_, Next.path_);
            QCOMPARE(ViewerSteps.size(), 1);
            QCOMPARE(PanelSteps.size(), 1);
        }
        void videoRoles()
        {
            for (auto Role : {"hc", "broker", "editor", "search", "unknown"})
            {
                const QString Name(Role);
                for (bool Pattern : {false, true})
                {
                    const auto Access = VideoAccessForRole(Name, Pattern);
                    QCOMPARE(Access.Allows(ClientRole::Main), Name == "hc");
                    QCOMPARE(Access.Allows(ClientRole::Child), Name == "broker" || (Pattern && Name == "hc"));
                    QCOMPARE(Access.Allows(ClientRole::Standalone), Name != "unknown");
                    QCOMPARE(Access.shutdown_, Name == "hc");
                }
            }
        }
        void clients()
        {
            Environment Env;
            VideoClient A(Env.dir_.path()), B(Env.dir_.path());
            auto X = A.CreateSession(), Y = B.CreateSession();
            X->Open(sample());
            QTRY_COMPARE_WITH_TIMEOUT(X->Snapshot().state_, State::Playing, 10000);
            auto First = X->Snapshot().playSequence_;
            QVERIFY(First > 0);
            Y->Open(sample());
            QTRY_VERIFY(Y->Snapshot().playSequence_ > First);
            QTRY_COMPARE(A.LastSequence(), Y->Snapshot().playSequence_);
            QCOMPARE(A.HostPid(), B.HostPid());
            A.ControlLast({Action::Pause});
            QTRY_COMPARE(Y->Snapshot().state_, State::Paused);
            Y->Play();
            QTRY_VERIFY(Y->Snapshot().playSequence_ > First + 1);
            Y->SeekTo(15000);
            QTRY_VERIFY(Y->Snapshot().positionMs_ >= 15000);
            B.SendToPip(Y);
            QTRY_COMPARE(Y->Snapshot().place_, Place::Pip);
            auto Z = A.TakePip(Place::Viewer);
            QTRY_COMPARE(Z->Snapshot().place_, Place::Viewer);
            QCOMPARE(Z->Snapshot().playSequence_, Y->Snapshot().playSequence_);
            QTRY_VERIFY(Z->Snapshot().positionMs_ > 15000);
            QSignalSpy Released(&A, &VideoClient::TargetsReleased);
            A.ReleaseIfTarget({"C:/vide"}, 10);
            QTRY_COMPARE(Released.size(), 1);
            QCOMPARE(X->Snapshot().state_, State::Playing);
            A.ReleaseIfTarget({"c:/VIDEO"}, 11);
            QTRY_COMPARE(Released.size(), 2);
            QCOMPARE(Released.last().first().toLongLong(), 11);
            QCOMPARE(Z->Snapshot().state_, State::Idle);
            QCOMPARE(X->Snapshot().state_, State::Idle);
        }
        void clientDeath_data()
        {
            QTest::addColumn<QString>("Mode");
            for (auto M : {"plain", "close", "keep"})
                QTest::newRow(M) << QString(M);
        }
        void clientDeath()
        {
            QFETCH(QString, Mode);
            Environment Env;
            VideoClient A(Env.dir_.path());
            A.SetRole(ClientRole::Main);
            QVERIFY(!A.HostConnected());
            QProcess Child;
            Child.start(QCoreApplication::applicationFilePath(), {"--child", Env.dir_.path(), Mode});
            QVERIFY(Child.waitForStarted());
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(Env.dir_.filePath("ready")), 10000);
            QTRY_VERIFY(A.LastSequence() > 0);
            Child.kill();
            QVERIFY(Child.waitForFinished());
            if (Mode == "keep")
            {
                QTest::qWait(200);
                auto S = A.TakePip(Place::Viewer);
                QTRY_COMPARE(S->Snapshot().state_, State::Playing);
                QTRY_VERIFY(S->CurrentSurface());
            }
            else
                QTRY_VERIFY(A.LastPlayedId().isEmpty());
        }
        void surfaceLoanDisconnect()
        {
            Environment Env;
            auto Scope = remote::Scope::Current(Env.dir_.path(), remote::PipeEndpoint::Video);
            QVERIFY(Scope);
            auto Pipe = remote::Connect(*Scope, QDeadlineTimer(8000));
            QVERIFY(Pipe);
            Command Open{Action::Open}, Viewport{Action::SetViewport};
            Open.request_ = sample(true);
            Viewport.size_ = {160, 90};
            Viewport.dpr_ = 1;
            const auto Id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            QVERIFY(WritePacket(*Pipe, {{{"op", "policy"}, {"role", 0}, {"keep", false}, {"pushSurface", true}}}, 1));
            QVERIFY(WritePacket(
                *Pipe,
                {{{"op", "cmd"}, {"id", Id}, {"data", ToJson(Open)}, {"preferences", QJsonArray{}}, {"generation", 1}}},
                2));
            QVERIFY(WritePacket(*Pipe, {{{"op", "cmd"}, {"id", Id}, {"data", ToJson(Viewport)}}}, 3));
            Packet Reply;
            for (quint64 Seq = 1; Seq < 64; ++Seq)
            {
                remote::Frame F{};
                QVERIFY(Pipe->Receive(F, QDeadlineTimer(3000)));
                QVERIFY(ReadHeader(F, Seq, Reply, false));
                if (Reply.json_.contains("handle"))
                    break;
            }
            QCOMPARE(Reply.json_["op"].toString(), "surface");
            QVERIFY(Reply.json_["pushed"].toBool());
            const auto Borrowed = reinterpret_cast<HANDLE>(Reply.json_["handle"].toInteger());
            DWORD Flags = 0;
            QVERIFY(GetHandleInformation(Borrowed, &Flags));
            // Break the channel before ACK. The loan belongs to the sender.
            Pipe.reset();
            QTRY_VERIFY(!GetHandleInformation(Borrowed, &Flags));
        }
        void lateSurface()
        {
            Environment Env;
            VideoClient Client(Env.dir_.path());
            auto S = Client.CreateSession();
            S->SetViewport({160, 90});
            S->Open(sample(true));
            auto Wire = Client.findChild<Channel *>();
            QVERIFY(Wire);
            QJsonObject Header;
            connect(Wire, &Channel::Received, S, [&](const Packet &Data) {
                if (Data.surface_ && Header.isEmpty())
                    Header = Data.json_;
            });
            QTRY_VERIFY(!Header.isEmpty() && S->CurrentSurface());
            const auto Original = S->CurrentSurface();
            const auto Discarded = [&](QJsonObject J) {
                Packet P{J, {}, Surface(CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle)};
                const std::weak_ptr<void> Ref = P.surface_;
                Wire->Received(P);
                P.surface_.reset();
                return Ref.expired();
            };
            auto Stale = Header;
            Stale["generation"] = Header["generation"].toInteger() - 1;
            QVERIFY(Discarded(Stale));
            QCOMPARE(S->CurrentSurface(), Original);
            QSignalSpy Closed(S, &IVideoSession::FileReleased);
            S->Close();
            QVERIFY(Discarded(Header));
            QTRY_COMPARE(Closed.size(), 1);
            QVERIFY(Discarded(Header));
            QVERIFY(!S->CurrentSurface());
        }
        void hostStartup()
        {
            auto Stamp = [](FILETIME Time) { return (quint64(Time.dwHighDateTime) << 32) | Time.dwLowDateTime; };
            for (int I = 0; I < 3; ++I)
            {
                Environment Env;
                auto Scope = remote::Scope::Current(Env.dir_.path(), remote::PipeEndpoint::Video);
                QVERIFY(Scope);
                FILETIME Before{}, Connected{}, First{}, Created{}, Exit{}, Kernel{}, User{};
                GetSystemTimePreciseAsFileTime(&Before);
                auto Pipe = remote::Connect(*Scope, QDeadlineTimer(8000));
                GetSystemTimePreciseAsFileTime(&Connected);
                QVERIFY(Pipe);
                Command Open{Action::Open};
                Open.request_ = sample();
                auto Id = QUuid::createUuid().toString(QUuid::WithoutBraces);
                QVERIFY(WritePacket(*Pipe, {{{"op", "policy"}, {"role", 0}, {"keep", false}}}, 1));
                QVERIFY(WritePacket(*Pipe,
                                    {{{"op", "cmd"},
                                      {"id", Id},
                                      {"data", ToJson(Open)},
                                      {"preferences", QJsonArray{}},
                                      {"generation", 1}}},
                                    2));
                remote::Frame F{};
                QVERIFY(Pipe->Receive(F, QDeadlineTimer(3000)));
                GetSystemTimePreciseAsFileTime(&First);
                Packet Reply;
                QVERIFY(ReadHeader(F, 1, Reply, false));
                QCOMPARE(Reply.json_["op"].toString(), "last");
                quint64 Seq = 1;
                do
                {
                    QVERIFY(Pipe->Receive(F, QDeadlineTimer(3000)));
                    QVERIFY(ReadHeader(F, ++Seq, Reply, false));
                } while (Reply.json_["id"] != Id && Seq < 10);
                FILETIME Opening{};
                GetSystemTimePreciseAsFileTime(&Opening);
                QCOMPARE(Reply.json_["op"].toString(), "state");
                QCOMPARE(Reply.json_["data"].toObject()["state"].toInt(), int(State::Opening));
                QVERIFY(GetProcessTimes(Pipe->process_.value_, &Created, &Exit, &Kernel, &User));
                qInfo() << "launch -> creation -> connected -> first reply (ms)"
                        << (Stamp(Created) - Stamp(Before)) / 10000. << (Stamp(Connected) - Stamp(Created)) / 10000.
                        << (Stamp(First) - Stamp(Connected)) / 10000. << "from creation"
                        << (Stamp(First) - Stamp(Created)) / 10000. << "creation to Opening"
                        << (Stamp(Opening) - Stamp(Created)) / 10000.;
            }
        }
        void replayRenamedFile()
        {
            const auto Pattern = qgetenv("HC_VIDEO_PATTERN_TEST");
            qunsetenv("HC_VIDEO_PATTERN_TEST");
            const auto Reset = qScopeGuard([Pattern] {
                if (!Pattern.isNull()) qputenv("HC_VIDEO_PATTERN_TEST", Pattern);
            });
            Environment Env;
            VideoClient Client(Env.dir_.path());
            auto S = Client.CreateSession();
            S->SetViewport({160, 90});
            auto R = sample();
            R.path_ = R.itemKey_ = Env.dir_.filePath("released.y4m");
            R.purpose_ = Purpose::Viewer;
            R.resume_ = R.hardware_ = false;
            QFile File(R.path_);
            QVERIFY(File.open(QIODevice::WriteOnly));
            QVERIFY(File.write("YUV4MPEG2 W64 H36 F25:1 Ip A1:1 C420jpeg\n") > 0);
            const QByteArray Frame = QByteArray("FRAME\n") + QByteArray(64 * 54, char(128));
            for (int I = 0; I < 125; ++I) QCOMPARE(File.write(Frame), Frame.size());
            File.close();
            S->Open(R);
            QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, State::Playing, 10000);
            QSignalSpy Released(S, &IVideoSession::FileReleased);
            Client.ReleaseIfTarget({R.path_});
            QTRY_COMPARE(Released.size(), 1);
            QVERIFY(File.rename(Env.dir_.filePath("moved.y4m")));
            QSignalSpy Errors(S, &IVideoSession::Failed);
            S->Toggle();
            QCOMPARE(S->Snapshot().state_, State::Opening);
            QTRY_COMPARE(S->Snapshot().state_, State::Failed);
            QTRY_VERIFY(!Errors.isEmpty());
        }
        void retryMissing_data()
        {
            QTest::addColumn<bool>("preview");
            QTest::newRow("resume") << false;
            QTest::newRow("poster") << true;
        }
        void retryMissing()
        {
            QFETCH(bool, preview);
            const auto Pattern = qgetenv("HC_VIDEO_PATTERN_TEST");
            qunsetenv("HC_VIDEO_PATTERN_TEST");
            const auto Reset = qScopeGuard([Pattern] {
                if (!Pattern.isNull()) qputenv("HC_VIDEO_PATTERN_TEST", Pattern);
            });
            Environment Env;
            auto R = sample();
            R.purpose_ = preview ? Purpose::QuickPreview : Purpose::Viewer;
            R.start_ = preview ? Start::Still : Start::Play;
            R.resume_ = !preview;
            R.hardware_ = false;
            R.path_ = R.itemKey_ = Env.dir_.filePath("retry.y4m");
            QFile File(R.path_);
            QVERIFY(File.open(QIODevice::WriteOnly));
            QVERIFY(File.write("YUV4MPEG2 W64 H36 F2:1 Ip A1:1 C420jpeg\n") > 0);
            const QByteArray Frame = QByteArray("FRAME\n") + QByteArray(64 * 54, char(128));
            QCOMPARE(File.write(Frame.repeated(640)), 640 * Frame.size());
            File.close();
            ResumeStore(Env.dir_.path()).Save(ResumeStore::FileKey(R.path_), 90000, 320000);
            QVERIFY(File.rename(Env.dir_.filePath("missing.y4m")));
            VideoClient Client(Env.dir_.path());
            auto *S = Client.CreateSession();
            S->SetViewport({160, 90});
            QSignalSpy Errors(S, &IVideoSession::Failed);
            S->Open(R);
            QTRY_COMPARE_WITH_TIMEOUT(Errors.size(), 1, 10000);
            S->Retry();
            QTRY_COMPARE(Errors.size(), 2);
            QVERIFY(File.rename(R.path_));
            S->Retry();
            QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, preview ? State::Ready : State::Playing, 10000);
            if (preview) {
                QTest::qWait(300);
                QCOMPARE(S->Snapshot().state_, State::Ready);
                // Fast poster seek may pick the preceding frame (500 ms at 2 fps).
                const auto Poster = S->Snapshot().positionMs_;
                QVERIFY(qAbs(Poster - 320000 * R.posterPercent_ / 100) <= 500);
                S->Open(R);
                QTRY_COMPARE(S->Snapshot().state_, State::Ready);
                QCOMPARE(S->Snapshot().positionMs_, Poster);
            } else {
                QVERIFY(S->Snapshot().positionMs_ >= 90000);
                QVERIFY(S->Snapshot().positionMs_ < 95000);
            }
        }
        void retryIncomplete()
        {
            const auto Pattern = qgetenv("HC_VIDEO_PATTERN_TEST");
            qunsetenv("HC_VIDEO_PATTERN_TEST");
            const auto Reset = qScopeGuard([Pattern] {
                if (!Pattern.isNull()) qputenv("HC_VIDEO_PATTERN_TEST", Pattern);
            });
            Environment Env;
            VideoClient Client(Env.dir_.path());
            auto *S = Client.CreateSession();
            S->SetViewport({160, 90});
            auto R = sample();
            R.path_ = R.itemKey_ = Env.dir_.filePath("interrupted.y4m");
            R.purpose_ = Purpose::Viewer;
            R.resume_ = R.hardware_ = false;
            QFile File(R.path_);
            const QByteArray Frame = QByteArray("FRAME\n") + QByteArray(64 * 54, char(128));
            const QByteArray Full = QByteArray("YUV4MPEG2 W64 H36 F25:1 Ip A1:1 C420jpeg\n") + Frame.repeated(500);
            auto Broken = Full;
            // Corrupt the frame at 5 s, beyond the local read-ahead window.
            Broken.replace(Full.size() - Frame.size() * 375, 5, "BROKE");
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write(Broken), Full.size());
            File.close();
            QSignalSpy Errors(S, &IVideoSession::Failed);
            S->Open(R);
            QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, State::Playing, 10000);
            QTRY_COMPARE_WITH_TIMEOUT(Errors.size(), 1, 10000);
            QCOMPARE(Errors.first().first().value<Failure>().kind_, FailureKind::Incomplete);
            const auto Position = S->Snapshot().positionMs_;
            QVERIFY(Position > 1000);
            QVERIFY(File.open(QIODevice::WriteOnly));
            QCOMPARE(File.write(Full), Full.size());
            File.close();
            S->Retry();
            QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, State::Playing, 10000);
            QVERIFY(S->Snapshot().positionMs_ >= Position);
        }
        void realEngineReuse()
        {
            // Tiny silent YUV4MPEG2 streams exercise the actual FFmpeg/D3D engine
            // without an external encoder, user media or a playback device.
            auto Pattern = qgetenv("HC_VIDEO_PATTERN_TEST");
            qunsetenv("HC_VIDEO_PATTERN_TEST");
            const auto Reset = qScopeGuard([Pattern] {
                if (!Pattern.isNull())
                    qputenv("HC_VIDEO_PATTERN_TEST", Pattern);
            });
            Environment Env;
            VideoClient Client(Env.dir_.path());
            auto S = Client.CreateSession();
            S->SetViewport({160, 90});
            S->SetMuted(true);
            S->SetVolume(105);
            S->SetEndAction(EndAction::Repeat);
            Surface Handle;
            QString Id, Previous;
            qint64 Sequence = 0;
            QSignalSpy Changes(S, &IVideoSession::SurfaceChanged);
            QSignalSpy Failed(S, &IVideoSession::Failed);
            for (auto Name : {"first.y4m", "second.y4m"})
            {
                QFile Stream(Env.dir_.filePath(Name));
                QVERIFY(Stream.open(QIODevice::WriteOnly));
                QByteArray Frame("FRAME\n");
                Frame.append(QByteArray(64 * 36, Handle ? 180 : 80));
                Frame.append(QByteArray(64 * 18, char(128)));
                QVERIFY(Stream.write("YUV4MPEG2 W64 H36 F25:1 Ip A1:1 C420jpeg\n") > 0);
                for (int I = 0; I < 125; ++I)
                    QCOMPARE(Stream.write(Frame), Frame.size());
                Stream.close();
                auto R = sample();
                R.path_ = Stream.fileName();
                R.resume_ = false;
                R.hardware_ = false;
                Changes.clear();
                S->Open(R);
                QTRY_VERIFY_WITH_TIMEOUT(!Failed.isEmpty() || (S->Snapshot().positionMs_ >= 200 &&
                                                               S->CurrentSurface() && Client.LastSequence() > Sequence),
                                         10000);
                QVERIFY2(Failed.isEmpty(), qPrintable(Failed.value(0).value(0).value<Failure>().detail_));
                QCOMPARE(S->Snapshot().state_, State::Playing);
                QCOMPARE(S->Snapshot().volume_, 105);
                QVERIFY(S->Snapshot().muted_);
                QCOMPARE(S->Snapshot().endAction_, EndAction::Repeat);
                if (!Handle)
                    S->SetPlace(Place::Fullscreen);
                QTRY_COMPARE(S->Snapshot().place_, Place::Fullscreen);
                const auto Position = S->Snapshot().positionMs_;
                const auto Dropped = S->Snapshot().dropped_;
                const auto Surface = S->CurrentSurface();
                for (int I = 0; I < 6; ++I)
                    S->SetOverlayControls(I % 2 == 0);
                QTRY_VERIFY(S->Snapshot().positionMs_ > Position);
                QCOMPARE(S->Snapshot().state_, State::Playing);
                QCOMPARE(S->Snapshot().dropped_, Dropped);
                QCOMPARE(S->CurrentSurface(), Surface);
                if (Handle)
                {
                    QCOMPARE(Client.LastPlayedId(), Id);
                    QCOMPARE(S->CurrentSurface(), Handle);
                    QVERIFY(Changes.isEmpty());
                    QVERIFY(QFile::rename(Previous, Previous + ".closed"));
                }
                Previous = Stream.fileName();
                Handle = S->CurrentSurface();
                Id = Client.LastPlayedId();
                Sequence = Client.LastSequence();
            }
        }
        void resumePosition()
        {
            Environment Env;
            auto R = sample();
            R.path_ = Env.dir_.filePath("resume.mp4");
            R.purpose_ = Purpose::Viewer;
            R.start_ = Start::MutedPlay;
            QFile File(R.path_);
            QVERIFY(File.open(QIODevice::WriteOnly));
            File.close();
            ResumeStore(Env.dir_.path()).Save(ResumeStore::FileKey(R.path_), 90000, 504000);
            VideoClient Client(Env.dir_.path());
            auto S = Client.CreateSession();
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            QVERIFY(S->Snapshot().muted_);
            QVERIFY(S->Snapshot().positionMs_ >= 90000);
            R.startMs_ = 10000;
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            QVERIFY(S->Snapshot().positionMs_ >= 10000 && S->Snapshot().positionMs_ < 20000);
        }
        void localResumeSurface()
        {
            const auto Pattern = qgetenv("HC_VIDEO_PATTERN_TEST");
            qunsetenv("HC_VIDEO_PATTERN_TEST");
            const auto Reset = qScopeGuard([Pattern] {
                if (!Pattern.isNull())
                    qputenv("HC_VIDEO_PATTERN_TEST", Pattern);
            });
            Environment Env;
            auto R = sample(true);
            R.path_ = Env.dir_.filePath("luma.y4m");
            R.purpose_ = Purpose::Viewer;
            R.start_ = Start::Still;
            R.posterPercent_ = 0;
            QFile Stream(R.path_);
            QVERIFY(Stream.open(QIODevice::WriteOnly));
            Stream.write("YUV4MPEG2 W32 H18 F5:1 Ip A1:1 C420jpeg\n");
            for (int Frame = 0; Frame < 2520; ++Frame)
            {
                Stream.write("FRAME\n");
                Stream.write(QByteArray(32 * 18, Frame < 450 ? char(16) : char(235)));
                Stream.write(QByteArray(32 * 9, char(128)));
            }
            Stream.close();
            ResumeStore(Env.dir_.path()).Save(ResumeStore::FileKey(R.path_), 90000, 504000);
            VideoClient Client(Env.dir_.path());
            auto S = Client.CreateSession();
            S->SetMuted(true);
            S->SetViewport({160, 90});
            R.resume_ = false;
            S->Open(R);
            QTRY_VERIFY_WITH_TIMEOUT(S->CurrentSurface() && S->Snapshot().state_ == State::Ready, 10000);
            QSignalSpy Scenes(S, &IVideoSession::SceneReady);
            S->CaptureScene(false);
            QTRY_COMPARE(Scenes.size(), 1);
            auto Dark = Scenes.takeFirst()[1].value<QImage>();
            QVERIFY(!Dark.isNull() && Dark.pixelColor(8, 8).red() < 40);
            R.resume_ = true;
            QElapsedTimer Clock;
            qint64 First = -1;
            QList<qint64> Shown;
            connect(S, &IVideoSession::SurfaceChanged, S, [&](Surface Handle) {
                if (Handle)
                {
                    First = Clock.elapsed();
                    Shown.append(S->Snapshot().positionMs_);
                    S->CaptureScene(false);
                }
            });
            for (int I = 0; I < 3; ++I)
            {
                Clock.restart();
                S->Open(R);
                QVERIFY(!S->CurrentSurface());
                QTRY_COMPARE_WITH_TIMEOUT(Scenes.size(), 1, 5000);
                auto Light = Scenes.takeFirst()[1].value<QImage>();
                qInfo() << "local first surface (ms)" << First << "position" << Shown;
                QCOMPARE(Shown, QList<qint64>{90000});
                QVERIFY(!Light.isNull() && Light.pixelColor(8, 8).red() > 210);
                QVERIFY(First < 500);
                Shown.clear();
            }
        }
        void resumeTiming_data()
        {
            QTest::addColumn<int>("KeyMs");
            QTest::addColumn<int>("OpenMs");
            QTest::addColumn<bool>("Pause");
            QTest::addColumn<bool>("Seek");
            QTest::newRow("local") << 0 << 0 << false << false;
            for (int Key : {300, 800, 1500})
                for (int Open : {0, 800})
                    QTest::addRow("key%d-open%d", Key, Open) << Key << Open << false << false;
            QTest::newRow("after-ready") << 1100 << 800 << false << false;
            QTest::newRow("control-after-key") << 0 << 800 << true << true;
            QTest::newRow("pause") << 300 << 0 << true << false;
            QTest::newRow("pause-seek") << 300 << 800 << true << true;
            QTest::newRow("seek") << 300 << 0 << false << true;
        }
        void resumeTiming()
        {
            QFETCH(int, KeyMs);
            QFETCH(int, OpenMs);
            QFETCH(bool, Pause);
            QFETCH(bool, Seek);
            qputenv("HC_VIDEO_TEST_KEY_MS", QByteArray::number(KeyMs));
            qputenv("HC_VIDEO_TEST_OPEN_MS", QByteArray::number(OpenMs));
            const auto Reset = qScopeGuard([] {
                qunsetenv("HC_VIDEO_TEST_KEY_MS");
                qunsetenv("HC_VIDEO_TEST_OPEN_MS");
            });
            Environment Env;
            auto R = sample(true);
            R.purpose_ = Purpose::Viewer;
            R.path_ = Env.dir_.filePath("resume.mp4");
            QFile File(R.path_);
            QVERIFY(File.open(QIODevice::WriteOnly));
            File.close();
            ResumeStore(Env.dir_.path()).Save(ResumeStore::FileKey(R.path_), 90000, 504000);
            VideoClient Client(Env.dir_.path());
            auto S = Client.CreateSession();
            S->SetViewport({160, 90});
            auto Old = sample(true);
            Old.start_ = Start::Still;
            S->Open(Old);
            QTRY_VERIFY(S->CurrentSurface() && S->Snapshot().state_ == State::Ready);
            QElapsedTimer Clock;
            qint64 First = -1, FirstPosition = -1;
            QList<qint64> Published;
            connect(S, &IVideoSession::SurfaceChanged, S, [&](Surface Handle) {
                if (Handle && First < 0)
                {
                    First = Clock.elapsed();
                    FirstPosition = S->Snapshot().positionMs_;
                }
            });
            connect(S, &IVideoSession::SnapshotChanged, S, [&](const PlaybackSnapshot &Snap) {
                if (Snap.state_ != State::Opening)
                    Published.append(Snap.positionMs_);
            });
            Clock.start();
            S->Open(R);
            const bool Detached = !S->CurrentSurface();
            QTest::qWait(50);
            S->SetViewport({192, 108});
            if (Pause)
                S->Pause();
            if (Seek)
                S->SeekTo(42000);
            const auto Expected = Seek ? 42000 : KeyMs <= OpenMs + 500 ? 90000 : 0;
            const int Earliest = Seek ? OpenMs : qBound(OpenMs, KeyMs, OpenMs + 500);
            QTRY_VERIFY_WITH_TIMEOUT(
                S->CurrentSurface() && S->Snapshot().state_ == (Pause ? State::Paused : State::Playing), 3000);
            qInfo() << "surface ms / position / state positions" << First << FirstPosition << Published;
            if (Clock.elapsed() < KeyMs + 100)
                QTest::qWait(KeyMs + 100 - Clock.elapsed());
            QCOMPARE(S->Snapshot().state_, Pause ? State::Paused : State::Playing);
            QVERIFY(S->Snapshot().positionMs_ >= Expected && S->Snapshot().positionMs_ < Expected + 2500);
            QVERIFY(Detached);
            QVERIFY(First >= Earliest - 20 && First < Earliest + 250);
            QCOMPARE(FirstPosition, Expected);
            QVERIFY(!Published.isEmpty());
            for (auto Position : Published)
                QVERIFY(Position >= Expected && Position < Expected + 2500);
        }
        void delayedResume()
        {
            qputenv("HC_VIDEO_TEST_KEY_MS", "5000");
            const auto Reset = qScopeGuard([] { qunsetenv("HC_VIDEO_TEST_KEY_MS"); });
            Environment Env;
            auto A = sample(), B = sample();
            B.path_ = Env.dir_.filePath("slow.mp4");
            B.purpose_ = Purpose::Viewer;
            QFile File(B.path_);
            QVERIFY(File.open(QIODevice::WriteOnly));
            File.close();
            ResumeStore(Env.dir_.path()).Save(ResumeStore::FileKey(B.path_), 90000, 504000);
            VideoClient Client(Env.dir_.path());
            auto S = Client.CreateSession();
            S->Open(A);
            QTRY_VERIFY(S->Snapshot().positionMs_ > 0);
            QElapsedTimer Clock;
            qint64 Stopped = -1, Released = -1, Ready = -1;
            Clock.start();
            S->Open(B);
            // Ignore the proxy's synchronous Opening. The engine sends its own
            // Opening only after the fake playback clock has actually stopped.
            connect(S, &IVideoSession::SnapshotChanged, S, [&](const PlaybackSnapshot &Snap) {
                if (Snap.state_ == State::Opening && Stopped < 0)
                    Stopped = Clock.elapsed();
                if (Snap.state_ == State::Ready && Ready < 0)
                    Ready = Clock.elapsed();
            });
            connect(&Client, &VideoClient::TargetsReleased, S, [&](qint64 Token) {
                if (Token == 17)
                    Released = Clock.elapsed();
            });
            Client.ReleaseIfTarget({A.path_}, 17);
            S->Pause();
            QTest::qWait(120);
            qInfo() << "engine stopped / old path released / visible Ready (-1 if held, ms)" << Stopped << Released
                    << Ready;
            QVERIFY(Stopped >= 0 && Stopped < 100);
            QVERIFY(Released >= 0 && Released < 100);
            QCOMPARE(Ready, -1);
            QCOMPARE(S->Snapshot().state_, State::Opening);
            QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, State::Paused, 800);
            QCOMPARE(S->Snapshot().positionMs_, 0);
            S->Open(B);
            QSignalSpy Closed(S, &IVideoSession::FileReleased);
            S->Close();
            QTRY_COMPARE_WITH_TIMEOUT(Closed.size(), 1, 500);
            QCOMPARE(S->Snapshot().state_, State::Idle);
            S->Open(B);
            auto C = A;
            C.path_ = Env.dir_.filePath("latest.mp4");
            C.startMs_ = 33000;
            S->Open(C);
            S->Pause();
            QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, State::Paused, 500);
            QCOMPARE(S->Snapshot().positionMs_, 33000);
            S->Open(B);
            Clock.restart();
            QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, State::Playing, 900);
            qInfo() << "slow key playback (ms)" << Clock.elapsed();
            QVERIFY(S->Snapshot().positionMs_ < 1000);
            S->Pause();
            QTRY_COMPARE(S->Snapshot().state_, State::Paused);
            auto Position = S->Snapshot().positionMs_;
            QTest::qWait(5200);
            QCOMPARE(S->Snapshot().state_, State::Paused);
            QCOMPARE(S->Snapshot().positionMs_, Position);
            QCOMPARE(Closed.size(), 1);
        }
        void pipDirectControl()
        {
            Environment Env;
            VideoClient Owner(Env.dir_.path()), Viewer(Env.dir_.path());
            auto A = Owner.CreateSession();
            A->Open(sample());
            QTRY_COMPARE(A->Snapshot().state_, State::Playing);
            A->Pause();
            QTRY_COMPARE(A->Snapshot().state_, State::Paused);
            Owner.SendToPip(A);
            QTRY_VERIFY(Owner.OwnsPip());
            const auto Key = Owner.PipId();
            Viewer.SetRole(ClientRole::Child);
            auto B = Viewer.CreateSession();
            auto Other = sample();
            Other.path_ = Env.dir_.filePath("other.mkv");
            Other.purpose_ = Purpose::Viewer;
            B->Open(Other);
            QTRY_COMPARE(B->Snapshot().state_, State::Playing);
            QTRY_VERIFY(!Owner.LastPlayedId().isEmpty() && Owner.LastPlayedId() != Key);
            QTRY_COMPARE(Viewer.PipId(), Key);
            QVERIFY(!Viewer.ControlPip({Action::Toggle}));
            QVERIFY(!Owner.ControlPip({Action::ReleaseFile}));
            QVERIFY(Owner.ControlPip({Action::Toggle}));
            QSignalSpy Fence(&Owner, &VideoClient::TargetsReleased);
            Owner.ReleaseIfTarget({}, 11);
            QTRY_COMPARE(Fence.size(), 1);
            auto Taken = Owner.TakePip(Place::Panel, Key);
            QSignalSpy Received(Taken, &IVideoSession::PipTaken);
            QTRY_COMPARE(Received.size(), 1);
            QCOMPARE(Taken->Snapshot().state_, State::Playing);
            QCOMPARE(B->Snapshot().state_, State::Playing);
        }
        void pipReplaceRefusal()
        {
            Environment Env;
            VideoClient Owner(Env.dir_.path());
            auto S = Owner.CreateSession();
            S->Open(sample());
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            Owner.SendToPip(S);
            QTRY_VERIFY(Owner.OwnsPip());
            const auto Key = Owner.PipId();
            auto Next = sample();
            Next.path_ = Env.dir_.filePath("next.mkv");
            QSignalSpy Refused(&Owner, &VideoClient::PipReplaceRejected);
            QSignalSpy Fence(&Owner, &VideoClient::TargetsReleased);
            // Queue both commands on one pipe before the client sees loss of ownership.
            Owner.ReleaseIfTarget({sample().path_}, 12);
            Owner.OpenInPip(Next);
            Owner.ReleaseIfTarget({}, 13);
            QTRY_COMPARE(Fence.size(), 2);
            QTRY_VERIFY(!Owner.OwnsPip());
            QCOMPARE(Refused.size(), 1);
            QCOMPARE(Refused.first().first().toString(), Key);
            // If the loss notification wins, fail locally and asynchronously.
            Owner.OpenInPip(Next, Key);
            QCOMPARE(Refused.size(), 1);
            QTRY_COMPARE(Refused.size(), 2);
            QCOMPARE(Refused.last().first().toString(), Key);
            QVERIFY(!Owner.ControlPip({Action::Toggle}));
        }
        void pipReleasedByMain()
        {
            Environment Env;
            VideoClient Main(Env.dir_.path()), Viewer(Env.dir_.path());
            Main.SetRole(ClientRole::Main);
            Viewer.SetRole(ClientRole::Child);
            auto S = Viewer.CreateSession();
            S->Open(sample());
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            Viewer.SendToPip(S);
            QTRY_VERIFY(Viewer.OwnsPip() && Main.PipId() == Viewer.PipId());
            QSignalSpy Released(S, &IVideoSession::FileReleased);
            QSignalSpy Changed(&Viewer, &VideoClient::PipChanged);
            QSignalSpy Fence(&Main, &VideoClient::TargetsReleased);
            Main.ReleaseIfTarget({sample().path_}, 14);
            QTRY_COMPARE(Fence.size(), 1);
            QTRY_VERIFY(Viewer.PipId().isEmpty());
            QTRY_COMPARE_WITH_TIMEOUT(Released.size(), 1, 1000);
            QCOMPARE(Changed.size(), 1);
            QVERIFY(Changed.first().at(1).toBool());
            QCOMPARE(S->Snapshot().state_, State::Idle);
        }
        void pipOutcome()
        {
            Environment Env;
            VideoClient Owner(Env.dir_.path()), Receiver(Env.dir_.path());
            auto S = Owner.CreateSession();
            S->Open(sample());
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            Owner.SendToPip(S);
            QTRY_VERIFY(Owner.OwnsPip());
            auto Key = Owner.PipId();
            auto Taken = Receiver.TakePip(Place::Viewer, Key);
            QSignalSpy Success(Taken, &IVideoSession::PipTaken);
            QSignalSpy Missing(Taken, &IVideoSession::PipUnavailable);
            QSignalSpy Released(Taken, &IVideoSession::FileReleased);
            QTRY_COMPARE(Taken->Snapshot().state_, State::Playing);
            Owner.ReleaseIfTarget({sample().path_}, 12);
            QTRY_COMPARE(Released.size(), 1);
            QCOMPARE(Success.size(), 1);
            QCOMPARE(Success.first().first().value<OpenRequest>().path_, sample().path_);
            QVERIFY(Missing.isEmpty());
            auto Empty = Receiver.TakePip(Place::Viewer, Key);
            QSignalSpy NoPip(Empty, &IVideoSession::PipUnavailable);
            QSignalSpy NoRelease(Empty, &IVideoSession::FileReleased);
            QTRY_COMPARE(NoPip.size(), 1);
            QVERIFY(NoRelease.isEmpty());
        }
        void pipReplacement()
        {
            Environment Env;
            VideoClient Owner(Env.dir_.path()), Receiver(Env.dir_.path());
            auto S = Owner.CreateSession();
            S->Open(sample());
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            Owner.SendToPip(S);
            QTRY_VERIFY(Owner.OwnsPip());
            auto Key = Owner.PipId();
            auto Next = sample();
            Next.path_ = Env.dir_.filePath("replacement.mp4");
            Owner.OpenInPip(Next);
            QSignalSpy Fence(&Owner, &VideoClient::TargetsReleased);
            Owner.ReleaseIfTarget({sample().path_}, 42);
            QTRY_COMPARE(Fence.size(), 1);
            auto Stale = Receiver.TakePip(Place::Viewer, Key);
            QSignalSpy Success(Stale, &IVideoSession::PipTaken);
            QSignalSpy Missing(Stale, &IVideoSession::PipUnavailable);
            QSignalSpy Released(Stale, &IVideoSession::FileReleased);
            QTRY_VERIFY_WITH_TIMEOUT(!Missing.isEmpty() || Stale->Snapshot().state_ == State::Playing, 2000);
            QCOMPARE(Missing.size(), 1);
            QVERIFY(Success.isEmpty() && Released.isEmpty());
            QVERIFY(Owner.OwnsPip() && Key != Owner.PipId());
            QCOMPARE(Owner.PipRequest()->path_, Next.path_);
            QVERIFY(!Receiver.PipRequest());
            auto Current = Receiver.TakePip(Place::Viewer, Owner.PipId());
            QSignalSpy Retry(Current, &IVideoSession::PipTaken);
            QTRY_COMPARE(Retry.size(), 1);
            QCOMPARE(Retry.first().first().value<OpenRequest>().path_, Next.path_);
        }
        void minimizeDuringResume()
        {
            qputenv("HC_VIDEO_TEST_MINIMIZE", "1");
            const auto Reset = qScopeGuard([] { qunsetenv("HC_VIDEO_TEST_MINIMIZE"); });
            Environment Env;
            auto R = sample(true);
            R.path_ = Env.dir_.filePath("held.mp4");
            R.purpose_ = Purpose::Viewer;
            QFile File(R.path_);
            QVERIFY(File.open(QIODevice::WriteOnly));
            File.close();
            ResumeStore(Env.dir_.path()).Save(ResumeStore::FileKey(R.path_), 90000, 504000);
            VideoClient Client(Env.dir_.path());
            auto S = Client.CreateSession();
            S->SetViewport({160, 90});
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            QTest::qWait(100); // Allow the injected same-size restore to run.
            QTRY_VERIFY_WITH_TIMEOUT(S->CurrentSurface(), 1000);
            QVERIFY(S->Snapshot().positionMs_ >= 90000);
        }
        void quickToViewer_data()
        {
            QTest::addColumn<bool>("DenyPull");
            QTest::addColumn<bool>("DenyPush");
            QTest::newRow("same-token") << false << false;
            QTest::newRow("restricted-viewer") << true << false;
            QTest::newRow("restricted-host") << false << true;
        }
        void quickToViewer()
        {
            QFETCH(bool, DenyPull);
            QFETCH(bool, DenyPush);
            const auto Encoder = QStandardPaths::findExecutable("ffmpeg");
            if (Encoder.isEmpty())
                QSKIP("ffmpeg CLI required for the synthetic two-client clip");
            const auto Pattern = qgetenv("HC_VIDEO_PATTERN_TEST");
            qunsetenv("HC_VIDEO_PATTERN_TEST");
            const auto Reset = qScopeGuard([Pattern] {
                if (!Pattern.isNull())
                    qputenv("HC_VIDEO_PATTERN_TEST", Pattern);
            });
            Environment Env;
            auto R = sample(true);
            R.resume_ = false;
            R.start_ = Start::Still;
            R.path_ = Env.dir_.filePath("handoff.mkv");
            QFile Metadata(Env.dir_.filePath("chapters.txt"));
            QVERIFY(Metadata.open(QIODevice::WriteOnly));
            Metadata.write(";FFMETADATA1\n");
            for (int I = 0; I < 5; ++I)
                Metadata.write(QStringLiteral("[CHAPTER]\nTIMEBASE=1/1000\nSTART=%1\nEND=%2\ntitle=chapter%3\n")
                                   .arg(I * 2400)
                                   .arg((I + 1) * 2400)
                                   .arg(I)
                                   .toUtf8());
            Metadata.close();
            QCOMPARE(QProcess::execute(Encoder, {"-nostdin",
                                                 "-loglevel",
                                                 "error",
                                                 "-f",
                                                 "lavfi",
                                                 "-i",
                                                 "testsrc2=size=1920x1080:rate=15",
                                                 "-f",
                                                 "lavfi",
                                                 "-i",
                                                 "anullsrc=r=48000:cl=stereo",
                                                 "-f",
                                                 "ffmetadata",
                                                 "-i",
                                                 Metadata.fileName(),
                                                 "-map_chapters",
                                                 "2",
                                                 "-t",
                                                 "12",
                                                 "-threads",
                                                 "1",
                                                 "-c:v",
                                                 "mpeg4",
                                                 "-c:a",
                                                 "pcm_s16le",
                                                 R.path_}),
                     0);
            VideoClient Main(Env.dir_.path());
            Main.SetRole(ClientRole::Main);
            auto Q = Main.CreateSession();
            Q->SetMuted(true);
            Q->SetViewport({640, 360});
            Q->Open(R);
            QTRY_VERIFY_WITH_TIMEOUT(Q->Snapshot().state_ == State::Ready && Q->CurrentSurface(), 10000);
            Q->Play();
            QTRY_VERIFY(Q->Snapshot().state_ == State::Playing && Q->Snapshot().positionMs_ > 200);
            const auto Saved = Q->Snapshot();
            const auto Host = Main.HostPid();
            QVERIFY(Host > 0);
            Q->Pause();
            // Restrict only our own test process or the host of the private test
            // profile. Both retain query and pipe access throughout.
            remote::Handle HostProcess(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(Host)));
            QVERIFY(HostProcess);
            remote::Handle Process;
            PSECURITY_DESCRIPTOR Original = nullptr;
            PACL Previous = nullptr, Limited = nullptr;
            const auto Cleanup = qScopeGuard([&] {
                if (Limited)
                {
                    SetSecurityInfo(Process.value_, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                    Previous, nullptr);
                    LocalFree(Limited);
                }
                LocalFree(Original);
            });
            if (DenyPull || DenyPush)
            {
                const DWORD Id = DenyPull ? DWORD(Host) : GetCurrentProcessId();
                Process = remote::Handle(OpenProcess(READ_CONTROL | WRITE_DAC, FALSE, Id));
                QVERIFY(Process);
                QCOMPARE(GetSecurityInfo(Process.value_, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                         &Previous, nullptr, &Original),
                         DWORD(ERROR_SUCCESS));
                QVERIFY(Previous);
                BYTE World[SECURITY_MAX_SID_SIZE];
                DWORD Bytes = sizeof(World);
                QVERIFY(CreateWellKnownSid(WinWorldSid, nullptr, World, &Bytes));
                EXPLICIT_ACCESSW Deny{};
                Deny.grfAccessPermissions = PROCESS_DUP_HANDLE;
                Deny.grfAccessMode = DENY_ACCESS;
                BuildTrusteeWithSidW(&Deny.Trustee, World);
                QCOMPARE(SetEntriesInAclW(1, &Deny, Previous, &Limited), DWORD(ERROR_SUCCESS));
                QCOMPARE(SetSecurityInfo(Process.value_, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                         Limited, nullptr),
                         DWORD(ERROR_SUCCESS));
                remote::Handle Check(OpenProcess(PROCESS_DUP_HANDLE, FALSE, Id));
                QVERIFY(!Check);
            }
            VideoClient Child(Env.dir_.path());
            Child.SetRole(ClientRole::Child);
            QTRY_COMPARE(Child.HostPid(), Host);
            auto S = Child.CreateSession();
            QSignalSpy Errors(S, &IVideoSession::Failed);
            S->SetEndAction(EndAction::Stop);
            S->SetAudioDevice({});
            S->SetSubtitleStyle({});
            S->SetVolume(75);
            S->SetMuted(true);
            S->SetRate(1.0);
            S->SetViewport({1280, 720});
            bool Restored = false;
            connect(S, &IVideoSession::SnapshotChanged, S, [&](const PlaybackSnapshot &Snap) {
                if (Restored || S->Info().size_.isEmpty() ||
                    (Snap.state_ != State::Ready && Snap.state_ != State::Playing && Snap.state_ != State::Paused))
                    return;
                Restored = true;
                S->SelectAudio(Saved.audio_);
                S->SelectSubtitle(Saved.subtitle_);
                S->SelectSecondarySubtitle(Saved.secondary_);
                S->SetAudioDelay(Saved.audioDelayMs_);
                S->SetSubtitleDelay(Saved.subtitleDelayMs_);
            });
            R.purpose_ = Purpose::Viewer;
            R.start_ = Start::Play;
            R.startMs_ = Saved.positionMs_;
            S->Open(R);
            QTRY_VERIFY_WITH_TIMEOUT(Restored && S->CurrentSurface() && S->Snapshot().state_ == State::Playing, 10000);
            QCOMPARE(S->Info().chapters_.size(), 5);
            QCOMPARE(S->Info().size_, QSize(1920, 1080));
            const auto Position = S->Snapshot().positionMs_;
            QTest::qWait(5500);
            QCOMPARE(Child.HostPid(), Host);
            QCOMPARE(Main.HostPid(), Host);
            QCOMPARE(Q->Snapshot().state_, State::Paused);
            QCOMPARE(S->Snapshot().state_, State::Playing);
            QVERIFY(S->Snapshot().positionMs_ > Position + 1000);
            QVERIFY(S->CurrentSurface());
            QVERIFY(Errors.isEmpty());
            QSignalSpy Closed(S, &IVideoSession::FileReleased);
            S->Close();
            QTRY_COMPARE(Closed.size(), 1);
            // Force replacement, not just ResizeBuffers on a reused swap chain.
            // Compare after warm-up so every open/close has the same resources.
            DWORD ViewerBefore = 0, HostBefore = 0, ViewerAfter = 0, HostAfter = 0;
            R.start_ = Start::Still;
            S->SetViewport({160, 90});
            for (int I = 0; I < 12; ++I)
            {
                S->Open(R);
                QTRY_VERIFY(S->CurrentSurface() && S->Snapshot().state_ == State::Ready);
                S->Close();
                QTRY_COMPARE(Closed.size(), I + 2);
                QTRY_VERIFY(!S->CurrentSurface());
                if (I == 2 || I == 11)
                {
                    QTest::qWait(150);
                    QVERIFY(GetProcessHandleCount(GetCurrentProcess(), I == 2 ? &ViewerBefore : &ViewerAfter));
                    QVERIFY(GetProcessHandleCount(HostProcess.value_, I == 2 ? &HostBefore : &HostAfter));
                }
            }
            qInfo() << "handle count before/after, viewer" << ViewerBefore << ViewerAfter << "host" << HostBefore
                    << HostAfter;
            QVERIFY(ViewerAfter <= ViewerBefore + 2);
            QVERIFY(HostAfter <= HostBefore + 2);
            QVERIFY(Errors.isEmpty());
            Q->Close();
        }
        void temporaryPip_data()
        {
            QTest::addColumn<ClientRole>("Role");
            QTest::newRow("hc") << ClientRole::Main;
            QTest::newRow("remote-tab") << ClientRole::Child;
            QTest::newRow("search") << ClientRole::Standalone;
        }
        void temporaryPip()
        {
            QFETCH(ClientRole, Role);
            const auto Pattern = qgetenv("HC_VIDEO_PATTERN_TEST");
            qunsetenv("HC_VIDEO_PATTERN_TEST");
            const auto Reset = qScopeGuard([Pattern] {
                if (!Pattern.isNull())
                    qputenv("HC_VIDEO_PATTERN_TEST", Pattern);
            });
            Environment Env;
            VideoClient Main(Env.dir_.path());
            Main.SetRole(ClientRole::Main);
            Main.SetKeepPipOnExit(true);
            auto R = sample(true);
            R.temporary_ = true;
            R.resume_ = false;
            R.purpose_ = Role == ClientRole::Main ? Purpose::QuickPreview : Purpose::Viewer;
            const auto Encoder = QStandardPaths::findExecutable("ffmpeg");
            if (!Encoder.isEmpty())
            {
                R.path_ = Env.dir_.filePath("temp.mkv");
                QCOMPARE(QProcess::execute(Encoder, {"-nostdin",
                                                     "-loglevel",
                                                     "error",
                                                     "-f",
                                                     "lavfi",
                                                     "-i",
                                                     "testsrc2=size=160x90:rate=25",
                                                     "-f",
                                                     "lavfi",
                                                     "-i",
                                                     "anullsrc=r=48000:cl=stereo",
                                                     "-t",
                                                     "12",
                                                     "-threads",
                                                     "1",
                                                     "-c:v",
                                                     "mpeg4",
                                                     "-c:a",
                                                     "pcm_s16le",
                                                     R.path_}),
                         0);
            }
            else
            {
                R.path_ = Env.dir_.filePath("temp.y4m");
                QFile Source(R.path_);
                QVERIFY(Source.open(QIODevice::WriteOnly));
                Source.write("YUV4MPEG2 W64 H36 F25:1 Ip A1:1 C420jpeg\n");
                for (int I = 0; I < 300; ++I)
                    Source.write(QByteArray("FRAME\n") + QByteArray(64 * 54, char(128)));
            }
            {
                VideoClient Owner(Env.dir_.path());
                Owner.SetRole(Role);
                Owner.SetKeepPipOnExit(true);
                auto S = Owner.CreateSession();
                S->SetMuted(true);
                S->Open(R);
                QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, State::Playing, 10000);
                QVERIFY(S->Snapshot().muted_);
                Owner.SendToPip(S);
                QTRY_VERIFY(Owner.OwnsPip() && !Main.PipId().isEmpty());
                QVERIFY(QFile::remove(R.path_));
            }
            auto Taken = Main.TakePip(Place::Viewer, Main.PipId());
            QSignalSpy Acquired(Taken, &IVideoSession::PipTaken);
            QSignalSpy Errors(Taken, &IVideoSession::Failed);
            QTRY_COMPARE(Acquired.size(), 1);
            QCOMPARE(Acquired.first().first().value<OpenRequest>().path_, R.path_);
            QCOMPARE(Taken->Snapshot().place_, Place::Viewer);
            QCOMPARE(Taken->Snapshot().state_, State::Playing);
            const auto Position = Taken->Snapshot().positionMs_;
            QTRY_VERIFY(Taken->Snapshot().positionMs_ > Position + 150);
            Taken->Pause();
            QTRY_COMPARE(Taken->Snapshot().state_, State::Paused);
            Taken->SeekTo(11500);
            QTRY_COMPARE(Taken->Snapshot().positionMs_, 11500);
            Taken->SeekTo(0);
            QTRY_COMPARE(Taken->Snapshot().positionMs_, 0);
            if (!Encoder.isEmpty())
            {
                QVERIFY(!Taken->Info().audio_.isEmpty());
                if (qEnvironmentVariableIsSet("HC_VIDEO_TEST_ENGLISH"))
                    QCOMPARE(Taken->Info().audio_.first().channels_, QStringLiteral("Stereo"));
            }
            Taken->SetAudioDelay(3000);
            QTRY_COMPARE(Taken->Snapshot().audioDelayMs_, 3000);
            Taken->Play();
            QTRY_VERIFY_WITH_TIMEOUT(Taken->Snapshot().positionMs_ >= 3600, 7000);
            Taken->Pause();
            QTRY_COMPARE(Taken->Snapshot().state_, State::Paused);
            QSignalSpy Thumbs(Taken, &IVideoSession::ThumbnailReady);
            QSignalSpy Scenes(Taken, &IVideoSession::SceneReady);
            Taken->RequestThumbnail(9000, {80, 45}, 1);
            Taken->CaptureScene(false, 2);
            QTRY_COMPARE(Thumbs.size(), 1);
            QTRY_COMPARE(Scenes.size(), 1);
            qInfo() << "after deletion, audio tracks / thumbnail / scene" << Taken->Info().audio_.size()
                    << Thumbs.first()[2].value<QImage>().size() << Scenes.first()[1].value<QImage>().size();
            QVERIFY(Errors.isEmpty());
            if (Role == ClientRole::Main)
            {
                // Losing the host also loses the last live file handle.
                QVERIFY(StopVideoHostForUpdate(Env.dir_.path()));
                QTRY_COMPARE(Errors.size(), 1);
                QCOMPARE(Errors.takeFirst().first().value<Failure>().kind_, FailureKind::Crashed);
                QVERIFY(!QFileInfo::exists(R.path_));
                Taken->Retry();
                QTRY_COMPARE(Errors.size(), 1);
                QCOMPARE(Errors.first().first().value<Failure>().kind_, FailureKind::Unreadable);
                QTest::qWait(200);
                QCOMPARE(Errors.size(), 1);
                QCOMPARE(Taken->Snapshot().state_, State::Failed);
            }
            QSignalSpy Closed(Taken, &IVideoSession::FileReleased);
            Taken->Close();
            QTRY_COMPARE(Closed.size(), 1);
            QTRY_VERIFY(!QFileInfo::exists(R.path_));
            QVERIFY(!Thumbs.first()[2].value<QImage>().isNull());
            QVERIFY(!Scenes.first()[1].value<QImage>().isNull());
        }
        void pendingSubtitleRelease()
        {
            qputenv("HC_VIDEO_TEST_OPEN_MS", "400");
            const auto Reset = qScopeGuard([] { qunsetenv("HC_VIDEO_TEST_OPEN_MS"); });
            Environment Env;
            VideoClient Client(Env.dir_.path());
            auto S = Client.CreateSession();
            S->Open(sample());
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            auto Next = sample();
            Next.path_ = Env.dir_.filePath("second.mp4");
            const auto Subtitle = Env.dir_.filePath("sub/second.srt");
            QSignalSpy Released(S, &IVideoSession::FileReleased);
            QSignalSpy Done(&Client, &VideoClient::TargetsReleased);
            S->Open(Next);
            S->AddSubtitleFile(Subtitle);
            Client.ReleaseIfTarget({Env.dir_.filePath("sub")}, 27);
            QTRY_COMPARE(Done.size(), 1);
            QCOMPARE(Released.size(), 1);
            QCOMPARE(S->Snapshot().state_, State::Idle);
            QTest::qWait(500);
            QCOMPARE(S->Snapshot().state_, State::Idle);
            QVERIFY(S->Info().subtitles_.isEmpty());
        }
        void registerSubtitle()
        {
            Environment Env;
            VideoClient Client(Env.dir_.path());
            auto S = Client.CreateSession();
            S->Open(sample());
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            Command Add{Action::AddSubtitleFile};
            Add.text_ = Env.dir_.filePath("secondary.srt");
            Add.value_ = 1;
            S->Submit(Add);
            QTRY_COMPARE(S->Info().subtitles_.size(), 1);
            QCOMPARE(S->Snapshot().subtitle_, -1);
            Add.value_ = 2;
            Command Out;
            QVERIFY(!FromJson(ToJson(Add), Out));
        }
        void failedPipTake()
        {
            const auto Pattern = qgetenv("HC_VIDEO_PATTERN_TEST");
            qunsetenv("HC_VIDEO_PATTERN_TEST");
            const auto Reset = qScopeGuard([Pattern] {
                if (!Pattern.isNull())
                    qputenv("HC_VIDEO_PATTERN_TEST", Pattern);
            });
            Environment Env;
            VideoClient Owner(Env.dir_.path()), Other(Env.dir_.path());
            auto S = Owner.CreateSession();
            auto R = sample();
            R.path_ = Env.dir_.filePath("silent.y4m");
            R.resume_ = R.hardware_ = false;
            QFile Stream(R.path_);
            QVERIFY(Stream.open(QIODevice::WriteOnly));
            Stream.write("YUV4MPEG2 W64 H36 F25:1 Ip A1:1 C420jpeg\n");
            for (int I = 0; I < 125; ++I)
                Stream.write(QByteArray("FRAME\n") + QByteArray(64 * 54, char(128)));
            Stream.close();
            auto Bad = R;
            Bad.path_ = Env.dir_.filePath("broken.y4m");
            Bad.purpose_ = Purpose::Viewer;
            Bad.resume_ = true;
            QFile File(Bad.path_);
            QVERIFY(File.open(QIODevice::WriteOnly));
            File.write("bad");
            File.close();
            S->SetMuted(true);
            QSignalSpy Errors(S, &IVideoSession::Failed);
            S->Open(Bad);
            QTRY_COMPARE(Errors.size(), 1);
            const auto Expected = Errors.first().first().value<Failure>();
            S->Open(R);
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            Owner.SendToPip(S);
            QTRY_VERIFY(Owner.OwnsPip());
            Owner.OpenInPip(Bad);
            QSignalSpy Released(&Owner, &VideoClient::TargetsReleased);
            Owner.ReleaseIfTarget({R.path_}, 18);
            QTRY_COMPARE(Released.size(), 1);
            QTest::qWait(350);
            auto Taken = Other.TakePip(Place::Viewer);
            QSignalSpy FailureSent(Taken, &IVideoSession::Failed);
            QTRY_VERIFY(Owner.PipId().isEmpty());
            QTRY_COMPARE_WITH_TIMEOUT(Taken->Snapshot().state_, State::Failed, 1000);
            QCOMPARE(Taken->Snapshot().place_, Place::Viewer);
            QTRY_COMPARE(FailureSent.size(), 1);
            QCOMPARE(ToJson(FailureSent.first().first().value<Failure>()), ToJson(Expected));
            Taken->Retry();
            QTRY_COMPARE(FailureSent.size(), 2);
            QVERIFY(File.rename(Env.dir_.filePath("bad-data")));
            QVERIFY(QFile::copy(R.path_, Bad.path_));
            Taken->Retry();
            QTRY_COMPARE_WITH_TIMEOUT(Taken->Snapshot().state_, State::Playing, 1500);
            QCOMPARE(FailureSent.size(), 2);
            Taken->Open(R);
            QTRY_COMPARE(Taken->Snapshot().state_, State::Playing);
            Other.SendToPip(Taken);
            QTRY_VERIFY(Other.OwnsPip());
            auto Back = Owner.TakePip(Place::Panel);
            QSignalSpy Stale(Back, &IVideoSession::Failed);
            QTRY_COMPARE(Back->Snapshot().state_, State::Playing);
            QCOMPARE(Back->Snapshot().place_, Place::Panel);
            QTRY_VERIFY(Back->Snapshot().positionMs_ > 100);
            QVERIFY(Stale.isEmpty());
        }
        void reuseWhileOpening()
        {
            qputenv("HC_VIDEO_TEST_OPEN_MS", "400");
            const auto Reset = qScopeGuard([] { qunsetenv("HC_VIDEO_TEST_OPEN_MS"); });
            Environment Env;
            VideoClient Client(Env.dir_.path());
            auto S = Client.CreateSession();
            auto R = sample(true);
            R.purpose_ = Purpose::Viewer;
            R.path_ = Env.dir_.filePath("one.mp4");
            QFile File(R.path_);
            QVERIFY(File.open(QIODevice::WriteOnly));
            File.close();
            S->SetViewport({160, 90});
            S->Open(R);
            S->SeekTo(21000);
            S->AddSubtitleFile(Env.dir_.filePath("one.srt"));
            QTRY_VERIFY(S->Snapshot().positionMs_ >= 21000 && S->CurrentSurface() && !Client.LastPlayedId().isEmpty());
            QTRY_COMPARE(S->Info().subtitles_.size(), 1);
            const auto Id = Client.LastPlayedId();
            const auto Sequence = Client.LastSequence();
            const auto Handle = S->CurrentSurface();
            QSignalSpy Surfaces(S, &IVideoSession::SurfaceChanged);
            QSignalSpy Positions(S, &IVideoSession::PositionChanged);
            QSignalSpy Scenes(S, &IVideoSession::SceneReady);
            QSignalSpy Released(&Client, &VideoClient::TargetsReleased);
            auto Next = R;
            Next.path_ = Env.dir_.filePath("two.mp4");
            Next.startMs_ = 11000;
            Next.resume_ = false;
            S->CaptureScene(true, 11);
            S->Open(Next);
            Client.ReleaseIfTarget({R.path_}, 1);
            Client.ReleaseIfTarget({Env.dir_.filePath("one.srt")}, 2);
            Client.ReleaseIfTarget({Env.dir_.filePath("other.mp4")}, 3);
            QTRY_VERIFY(!Released.isEmpty());
            QCOMPARE(Released.first().first().toInt(), 3);
            QCOMPARE(S->Snapshot().state_, State::Opening);
            QVERIFY(Positions.isEmpty());
            QVERIFY(Scenes.isEmpty());
            QCOMPARE(S->CurrentSurface(), Handle);
            QVERIFY(ResumeStore(Env.dir_.path()).Lookup(ResumeStore::FileKey(R.path_)) >= 21000);
            S->SetAudioDevice("changed-while-opening");
            Next.path_ = Env.dir_.filePath("three.mp4");
            Next.startMs_ = 34000;
            S->Open(Next);
            S->SetRate(1.75);
            QTRY_COMPARE(Released.size(), 3);
            QCOMPARE(Released[1].first().toInt(), 1);
            QCOMPARE(Released[2].first().toInt(), 2);
            QTRY_COMPARE(S->Snapshot().rate_, 1.75);
            QCOMPARE(S->Snapshot().audioDevice_, "changed-while-opening");
            QCOMPARE(S->Snapshot().state_, State::Playing);
            QVERIFY(S->Snapshot().positionMs_ >= 34000);
            QCOMPARE(Client.LastPlayedId(), Id);
            QVERIFY(Client.LastSequence() > Sequence);
            QCOMPARE(Client.LastSequence(), S->Snapshot().playSequence_);
            QCOMPARE(S->CurrentSurface(), Handle);
            QVERIFY(Surfaces.isEmpty());
            QVERIFY(Scenes.isEmpty());
            for (const auto &Event : Positions)
                QVERIFY(Event.first().toLongLong() >= 34000);
            S->Open(R);
            Client.ReleaseIfTarget({Next.path_}, 4);
            Client.ReleaseIfTarget({R.path_}, 5);
            QTRY_COMPARE(Released.size(), 5);
            QTRY_COMPARE(S->Snapshot().state_, State::Idle);
        }
        void blockedTeardown()
        {
            qputenv("HC_VIDEO_TEST_BLOCK_TEARDOWN", "1");
            const auto Reset = qScopeGuard([] { qunsetenv("HC_VIDEO_TEST_BLOCK_TEARDOWN"); });
            Environment Env;
            VideoClient Client(Env.dir_.path());
            auto S = Client.CreateSession();
            auto R = sample();
            R.path_ = Env.dir_.filePath("watchdog.mp4");
            R.purpose_ = Purpose::QuickPreview;
            QFile File(R.path_);
            QVERIFY(File.open(QIODevice::WriteOnly));
            File.close();
            S->Open(R);
            S->SeekTo(35000);
            QTRY_VERIFY(S->Snapshot().positionMs_ >= 35000);
            Client.SendToPip(S);
            QTRY_VERIFY(Client.OwnsPip());
            QTRY_VERIFY(QFile::exists(Env.dir_.filePath("video-pip.json")));
            remote::Handle Process(
                OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(Client.HostPid())));
            QVERIFY(Process);
            QElapsedTimer Wait;
            Wait.start();
            QVERIFY(StopVideoHostForUpdate(Env.dir_.path()));
            qInfo() << "blocked teardown (ms)" << Wait.elapsed();
            QVERIFY(Wait.elapsed() < 4500);
            DWORD Status = 0;
            QVERIFY(GetExitCodeProcess(Process.value_, &Status));
            QCOMPARE(Status, DWORD(ERROR_TIMEOUT));
            QVERIFY(ResumeStore(Env.dir_.path()).Lookup(ResumeStore::FileKey(R.path_)) >= 35000);
            QTRY_COMPARE(Client.HostPid(), 0);
        }
        void blockedGui()
        {
            qputenv("HC_VIDEO_TEST_BLOCK_GUI", "1");
            const auto Reset = qScopeGuard([] { qunsetenv("HC_VIDEO_TEST_BLOCK_GUI"); });
            Environment Env;
            VideoClient Client(Env.dir_.path());
            QSignalSpy Lost(&Client, &VideoClient::HostLost);
            auto S = Client.CreateSession();
            QSignalSpy Failed(S, &IVideoSession::Failed);
            S->Open(sample());
            S->Pause();
            QTRY_COMPARE(S->Snapshot().state_, State::Paused);
            QTest::qWait(5200);
            S->Play();
            QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, State::Playing, 2000);
            QVERIFY(Lost.isEmpty());
            QTRY_COMPARE_WITH_TIMEOUT(Lost.size(), 1, 14000);
            QCOMPARE(Client.HostPid(), 0);
            QCOMPARE(S->Snapshot().state_, State::Failed);
            QCOMPARE(Failed.size(), 1);
            QCOMPARE(Failed.first().first().value<Failure>().kind_, FailureKind::Crashed);
        }
        void persistentSettings()
        {
            Environment Env;
            VideoClient Client(Env.dir_.path());
            auto S = Client.CreateSession();
            S->SetAudioDevice("test-endpoint");
            S->SetSubtitleStyle({});
            S->SetVolume(126);
            S->SetMuted(true);
            S->SetRate(1.5);
            S->SetEndAction(EndAction::Next);
            for (auto Name : {"one", "two"})
            {
                auto R = sample();
                R.path_ = QString("C:/video/%1.mp4").arg(Name);
                S->Open(R);
                QTRY_COMPARE(S->Snapshot().state_, State::Playing);
                QCOMPARE(S->Snapshot().audioDevice_, "test-endpoint");
                QCOMPARE(S->Snapshot().volume_, 126);
                QCOMPARE(S->Snapshot().muted_, true);
                QCOMPARE(S->Snapshot().rate_, 1.5);
                QCOMPARE(S->Snapshot().endAction_, EndAction::Next);
                QCOMPARE(S->Snapshot().rotation_, 0);
                S->SetRotation(90);
                QTRY_COMPARE(S->Snapshot().rotation_, 90);
            }
        }
        void endActionContract()
        {
            PlaybackSnapshot In, Out;
            QCOMPARE(In.endAction_, EndAction::Stop);
            In.endAction_ = EndAction::Next;
            QVERIFY(FromJson(ToJson(In), Out));
            QCOMPARE(Out.endAction_, EndAction::Next);
            auto Bad = ToJson(In);
            Bad["endAction"] = 3;
            QVERIFY(!FromJson(Bad, Out));
            FakeVideoSession S;
            S.SetEndAction(EndAction::Repeat);
            S.Open(sample());
            QTRY_COMPARE(S.Snapshot().state_, State::Playing);
            QCOMPARE(S.Snapshot().endAction_, EndAction::Repeat);
        }
        void cancelledStartup()
        {
            Environment Env;
            // Reload while the first client is still launching the host.
            {
                VideoClient First(Env.dir_.path());
                First.SetRole(ClientRole::Standalone);
                First.CreateSession()->Open(sample());
                QThread::msleep(12);
            }
            VideoClient Reload(Env.dir_.path());
            Reload.SetRole(ClientRole::Standalone);
            auto S = Reload.CreateSession();
            S->Open(sample());
            QTRY_VERIFY_WITH_TIMEOUT(S->Snapshot().state_ == State::Playing || S->Snapshot().state_ == State::Failed,
                                     8000);
            QCOMPARE(S->Snapshot().state_, State::Playing);
        }
        void earlyDisconnect()
        {
            Environment Env;
            auto Scope = remote::Scope::Current(Env.dir_.path(), remote::PipeEndpoint::Video);
            QVERIFY(Scope);
            auto Listener = remote::Listen(*Scope, true);
            QVERIFY(Listener);
            auto Join = [&] {
                return remote::Handle(CreateFileW(
                    Scope->Pipe().toStdWString().c_str(), FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, 0, nullptr,
                    OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
            };
            {
                auto Early = Join();
                QVERIFY(Early);
            }
            QVERIFY(!remote::Accept(Listener, *Scope, QDeadlineTimer(250)));
            QVERIFY(Listener);
            QVERIFY(!remote::Listen(*Scope, true));
            QVERIFY(!remote::Accept(Listener, *Scope, QDeadlineTimer(10)));
            QVERIFY(Listener);
            auto Regular = Join();
            const auto Error = GetLastError();
            QVERIFY2(Regular, qPrintable(QString::number(Error)));
            QVERIFY(remote::Accept(Listener, *Scope, QDeadlineTimer(1000)));
        }
        void restrictedStartupEvent()
        {
            Environment Env;
            VideoClient Main(Env.dir_.path());
            Main.SetRole(ClientRole::Main);
            const auto Scope = remote::Scope::Current(Env.dir_.path(), remote::PipeEndpoint::Video);
            QVERIFY(Scope);
            const auto Name = VideoStartRequestName(*Scope).toStdWString();
            // Match the viewer's deny-only Administrators group and disabled
            // privileges. Restrict only the thread that signals the event.
            remote::Handle Original, Restricted;
            QVERIFY(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Original.value_));
            BYTE Admin[SECURITY_MAX_SID_SIZE];
            DWORD Size = sizeof(Admin);
            QVERIFY(CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, Admin, &Size));
            SID_AND_ATTRIBUTES Denied{Admin, 0};
            QVERIFY(CreateRestrictedToken(Original.value_, DISABLE_MAX_PRIVILEGE, 1, &Denied, 0, nullptr, 0, nullptr,
                                          &Restricted.value_));
            bool Signaled = false;
            std::jthread Probe([&] {
                if (!ImpersonateLoggedOnUser(Restricted.value_))
                    return;
                remote::Handle Request(OpenEventW(EVENT_MODIFY_STATE, FALSE, Name.c_str()));
                Signaled = Request && SetEvent(Request.value_);
                RevertToSelf();
            });
            Probe.join();
            QVERIFY(Signaled);
            QTRY_VERIFY_WITH_TIMEOUT(Main.HostConnected(), 8000);
        }
        void concurrentViewers()
        {
            Environment Env;
            VideoClient Main(Env.dir_.path()), First(Env.dir_.path()), Second(Env.dir_.path());
            Main.SetRole(ClientRole::Main);
            First.SetRole(ClientRole::Child);
            Second.SetRole(ClientRole::Child);
            auto A = First.CreateSession();
            auto B = Second.CreateSession();
            A->Open(sample());
            B->Open(sample());
            QTRY_COMPARE_WITH_TIMEOUT(A->Snapshot().state_, State::Playing, 8000);
            QTRY_COMPARE_WITH_TIMEOUT(B->Snapshot().state_, State::Playing, 8000);
            QTRY_VERIFY(Main.HostConnected());
            QCOMPARE(First.HostPid(), Main.HostPid());
            QCOMPARE(Second.HostPid(), Main.HostPid());
        }
        void unansweredStartup()
        {
            Environment Env;
            const auto Scope = remote::Scope::Current(Env.dir_.path(), remote::PipeEndpoint::Video);
            QVERIFY(Scope);
            remote::Handle Request(
                CreateEventW(nullptr, FALSE, FALSE, VideoStartRequestName(*Scope).toStdWString().c_str()));
            QVERIFY(Request);
            // No Main is processing the event. Closing a viewer must cancel the wait.
            QElapsedTimer Time;
            {
                VideoClient Cancelled(Env.dir_.path());
                Cancelled.SetRole(ClientRole::Child);
                Cancelled.CreateSession()->Open(sample());
                QCOMPARE(WaitForSingleObject(Request.value_, 3000), WAIT_OBJECT_0);
                Time.start();
            }
            QVERIFY(Time.elapsed() < 1000);
            VideoClient Viewer(Env.dir_.path());
            Viewer.SetRole(ClientRole::Child);
            auto S = Viewer.CreateSession();
            Time.restart();
            S->Open(sample());
            QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, State::Playing, 8000);
            QCOMPARE(WaitForSingleObject(Request.value_, 0), WAIT_OBJECT_0);
            qInfo() << "first play after unanswered request (ms)" << Time.elapsed();
        }
        void childWithoutMain()
        {
            Environment Env;
            VideoClient Viewer(Env.dir_.path());
            Viewer.SetRole(ClientRole::Child);
            auto S = Viewer.CreateSession();
            QElapsedTimer Time;
            Time.start();
            S->Open(sample());
            QTRY_COMPARE_WITH_TIMEOUT(S->Snapshot().state_, State::Playing, 8000);
            qInfo() << "first play without Main (ms)" << Time.elapsed();
        }
        void childHandoff_data()
        {
            QTest::addColumn<QString>("Mode");
            QTest::newRow("plain") << QString("child");
            QTest::newRow("viewer-job") << QString("job-child");
        }
        void childHandoff()
        {
            QFETCH(QString, Mode);
            Environment Env;
            VideoClient Main(Env.dir_.path());
            Main.SetRole(ClientRole::Main);
            QVERIFY(!Main.HostConnected());
            QProcess Child;
            QElapsedTimer Startup;
            Startup.start();
            Child.start(QCoreApplication::applicationFilePath(), {"--child", Env.dir_.path(), Mode});
            QVERIFY(Child.waitForStarted());
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo(Env.dir_.filePath("ready")).size() > 0, 12000);
            QTRY_VERIFY(!Main.PipId().isEmpty());
            QVERIFY(!Main.OwnsPip());
            auto Id = Main.PipId();
            const auto Host = Main.HostPid();
            QFile Ready(Env.dir_.filePath("ready"));
            QVERIFY(Ready.open(QIODevice::ReadOnly));
            const auto Membership = Ready.readAll();
            qInfo() << "video host in viewer job" << Membership << "until PIP (ms)" << Startup.elapsed();
            Ready.close();
            Child.kill();
            QVERIFY(Child.waitForFinished());
            QTest::qWait(250);
            QCOMPARE(Main.HostPid(), Host);
            if (Mode == "job-child")
                QCOMPARE(Membership, QByteArray("outside"));
            QTRY_VERIFY(Main.OwnsPip());
            QCOMPARE(Main.PipId(), Id);
            auto S = Main.TakePip(Place::Panel);
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            QTRY_VERIFY(S->Snapshot().positionMs_ > 0);
        }
        void mainExit_data()
        {
            QTest::addColumn<bool>("Keep");
            QTest::newRow("close-child") << false;
            QTest::newRow("keep-child") << true;
        }
        void mainExit()
        {
            QFETCH(bool, Keep);
            Environment Env;
            auto Main = std::make_unique<VideoClient>(Env.dir_.path());
            Main->SetKeepPipOnExit(Keep);
            Main->SetRole(ClientRole::Main);
            VideoClient Child(Env.dir_.path());
            Child.SetRole(ClientRole::Child);
            auto S = Child.CreateSession();
            S->Open(sample());
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            Child.SendToPip(S);
            QTRY_VERIFY(Child.OwnsPip());
            QTRY_VERIFY(!Main->PipId().isEmpty());
            Main.reset();
            QTRY_VERIFY(!Child.OwnsPip());
            QCOMPARE(Child.PipId().isEmpty(), !Keep);
            if (Keep)
            {
                VideoClient Restart(Env.dir_.path());
                Restart.SetRole(ClientRole::Main);
                QTRY_VERIFY(Restart.OwnsPip());
                QCOMPARE(Restart.PipId(), Child.PipId());
            }
        }
        void lastMainPolicy_data()
        {
            QTest::addColumn<bool>("Keep");
            QTest::newRow("close") << false;
            QTest::newRow("keep") << true;
        }
        void lastMainPolicy()
        {
            QFETCH(bool, Keep);
            Environment Env;
            VideoClient Observer(Env.dir_.path());
            Observer.SetRole(ClientRole::Standalone);
            auto Bootstrap = Observer.CreateSession();
            Bootstrap->Open(sample());
            QTRY_COMPARE(Bootstrap->Snapshot().state_, State::Playing);
            Bootstrap->Close();
            QTRY_COMPARE(Bootstrap->Snapshot().state_, State::Idle);
            {
                VideoClient Main(Env.dir_.path());
                Main.SetKeepPipOnExit(Keep);
                Main.SetRole(ClientRole::Main);
                QSignalSpy Done(&Main, &VideoClient::TargetsReleased);
                Main.ReleaseIfTarget({});
                QTRY_COMPARE(Done.size(), 1);
            }
            {
                VideoClient Child(Env.dir_.path());
                Child.SetRole(ClientRole::Child);
                auto S = Child.CreateSession();
                S->Open(sample());
                QTRY_COMPARE(S->Snapshot().state_, State::Playing);
                Child.SendToPip(S);
                QTRY_VERIFY(Child.OwnsPip());
                QTRY_VERIFY(!Observer.PipId().isEmpty());
            }
            if (Keep)
            {
                VideoClient Restart(Env.dir_.path());
                Restart.SetRole(ClientRole::Main);
                QTRY_VERIFY(Restart.OwnsPip());
            }
            else
                QTRY_VERIFY(Observer.PipId().isEmpty());
        }
        void replaceAndAdvance()
        {
            Environment Env;
            VideoClient Owner(Env.dir_.path());
            Owner.SetRole(ClientRole::Main);
            Owner.OpenInPip(sample());
            QVERIFY(Owner.PipId().isEmpty());
            auto S = Owner.CreateSession();
            auto R = sample();
            R.path_ = Env.dir_.filePath("one.mp4");
            R.purpose_ = Purpose::Viewer;
            QFile File(R.path_);
            QVERIFY(File.open(QIODevice::WriteOnly));
            File.close();
            S->Open(R);
            S->SetVolume(131);
            S->SetRate(1.25);
            S->SetMuted(true);
            S->SetEndAction(EndAction::Next);
            S->SeekTo(21000);
            QTRY_VERIFY(S->Snapshot().positionMs_ >= 21000);
            Owner.SendToPip(S);
            QTRY_VERIFY(Owner.OwnsPip());
            auto Id = Owner.PipId();
            auto Next = R;
            Next.path_ = Env.dir_.filePath("two.mp4");
            Next.displayName_ = "two";
            Next.startMs_ = 503000;
            QSignalSpy Steps(&Owner, &VideoClient::PipStepRequested);
            Owner.OpenInPip(Next);
            QTRY_COMPARE(Steps.size(), 1);
            QCOMPARE(Steps.first()[0].toInt(), 1);
            QCOMPARE(Steps.first()[1].value<OpenRequest>().path_, Next.path_);
            QVERIFY(Owner.PipId() != Id);
            QVERIFY(ResumeStore(Env.dir_.path()).Lookup(ResumeStore::FileKey(R.path_)) >= 21000);
            QSignalSpy Released(&Owner, &VideoClient::TargetsReleased);
            Owner.ReleaseIfTarget({R.path_}, 1);
            QTRY_COMPARE(Released.size(), 1);
            QVERIFY(Owner.OwnsPip());
            auto Taken = Owner.TakePip(Place::Viewer);
            QTRY_COMPARE(Taken->Snapshot().place_, Place::Viewer);
            QCOMPARE(Taken->Snapshot().volume_, 131);
            QCOMPARE(Taken->Snapshot().rate_, 1.25);
            QVERIFY(Taken->Snapshot().muted_);
            QCOMPARE(Taken->Snapshot().state_, State::Ended);
            Owner.SendToPip(Taken);
            QTRY_VERIFY(Owner.OwnsPip());
            Owner.ReleaseIfTarget({Next.path_}, 2);
            QTRY_COMPARE(Released.size(), 2);
            QTRY_VERIFY(Owner.PipId().isEmpty());
        }
        void standaloneAndFolder()
        {
            Environment Env;
            auto Path = [&](const QString &Name) { return Env.dir_.filePath(Name); };
            for (auto Name : {"clip10.mkv", "clip2.mp4", "clip3.ts", "clip4.vob", "clip9.txt", "clip1.mp4"})
            {
                QFile F(Path(Name));
                QVERIFY(F.open(QIODevice::WriteOnly));
                F.write("x");
            }
            QCOMPARE(AdjacentVideo(Path("clip2.mp4"), 1, {}), Path("clip10.mkv"));
            QCOMPARE(AdjacentVideo(Path("clip10.mkv"), -1, {}), Path("clip2.mp4"));
            QVERIFY(AdjacentVideo(Path("clip1.mp4"), -1, {}).isEmpty());
            QVERIFY(AdjacentVideo(Path("clip10.mkv"), 1, {}).isEmpty());
            VideoClient Observer(Env.dir_.path());
            {
                VideoClient App(Env.dir_.path());
                App.SetRole(ClientRole::Standalone);
                auto S = App.CreateSession();
                auto R = sample();
                R.path_ = Path("clip2.mp4");
                S->Open(R);
                S->SetEndAction(EndAction::Next);
                QTRY_COMPARE(S->Snapshot().endAction_, EndAction::Next);
                App.SendToPip(S);
                QTRY_VERIFY(App.OwnsPip());
                Observer.SetRole(ClientRole::Standalone);
                QTRY_VERIFY(!Observer.PipId().isEmpty());
            }
            QTRY_COMPARE(Observer.LastSequence(), 1);
            QSignalSpy Changes(&Observer, &VideoClient::PlaybackStarted);
            Command End{Action::SeekTo};
            End.positionMs_ = 503500;
            Observer.ControlLast(End);
            QTRY_COMPARE(Changes.size(), 1);
            QVERIFY(!Observer.OwnsPip());
            VideoClient Restart(Env.dir_.path());
            Restart.SetRole(ClientRole::Main);
            QTRY_VERIFY(Restart.OwnsPip());
            QCOMPARE(Restart.PipRequest()->path_, Path("clip10.mkv"));
            QVERIFY(!Observer.PipRequest());
            QSignalSpy Released(&Restart, &VideoClient::TargetsReleased);
            Restart.ReleaseIfTarget({Path("clip10.mkv")});
            QTRY_COMPARE(Released.size(), 1);
            QTRY_VERIFY(Restart.PipId().isEmpty());
            QVERIFY(!Restart.PipRequest());
        }
        void policyValidation()
        {
            Environment Env;
            VideoClient Client(Env.dir_.path());
            Client.SetRole(ClientRole::Main);
            QVERIFY(Client.SetPipSettings({{"x", QString(65528, 'x')}}));
            QVERIFY(!Client.SetPipSettings({{"x", QString(65529, 'x')}}));
            QVERIFY(!Client.SetPipSettings({{"keys", "bad"}}));
            QVERIFY(!Client.SetPipSettings({{"keys", QJsonObject{{"hc.video.next", 1}}}}));
            auto Bootstrap = Client.CreateSession();
            auto R = sample();
            R.start_ = Start::Still;
            Bootstrap->Open(R);
            QTRY_COMPARE(Bootstrap->Snapshot().state_, State::Ready);
            QSignalSpy Ready(&Client, &VideoClient::TargetsReleased);
            Client.ReleaseIfTarget({});
            QTRY_COMPARE(Ready.size(), 1);
            auto Scope = remote::Scope::Current(Env.dir_.path(), remote::PipeEndpoint::Video);
            QVERIFY(Scope);
            QJsonObject Policy{{"op", "policy"}, {"role", 2}, {"keep", false}};
            auto Reject = [&](QJsonObject Bad, bool Register) {
                auto Pipe = remote::Connect(*Scope, QDeadlineTimer(3000));
                QVERIFY(Pipe);
                remote::Frame F{};
                for (int I = 0; I < 2; ++I)
                    QVERIFY(Pipe->Receive(F, QDeadlineTimer(3000)));
                if (Register)
                    QVERIFY(WritePacket(*Pipe, {Policy}, 1));
                QVERIFY(WritePacket(*Pipe, {Bad}, Register ? 2 : 1));
                QElapsedTimer Wait;
                Wait.start();
                QVERIFY(!Pipe->Receive(F, QDeadlineTimer(3000)));
                QVERIFY(Wait.elapsed() < 2900);
            };
            Reject({{"op", "policy"}, {"role", 3}, {"keep", false}}, false);
            Reject({{"op", "policy"}, {"role", 0}, {"keep", 1}}, false);
            Reject({{"op", "policy"}, {"role", 0}, {"keep", false}}, true);
            Reject({{"op", "stepLast"}, {"step", 0}}, true);
            Reject({{"op", "stepLast"}, {"step", 2}}, true);
            Reject({{"op", "stepLast"}, {"step", 1}}, false);
            Reject({{"op", "settings"}, {"data", QJsonArray{}}}, true);
            Reject({{"op", "settings"}, {"data", QJsonObject{{"x", QString(65529, 'x')}}}}, true);
            Reject({{"op", "release"}, {"paths", QJsonArray{}}, {"token", 0}}, false);
            QVERIFY(Client.HostPid());
        }
        void pipIdleWithoutLeave()
        {
            if (QGuiApplication::platformName() != "offscreen")
                QSKIP("Cursor movement is confined to the offscreen platform");
            FakeVideoSession Player;
            Player.Open(sample());
            QTRY_COMPARE(Player.Snapshot().state_, State::Playing);
            // Use the base player so no PipWindow Leave handler can hide the overlay.
            VideoPlayerWidget Pip(&Player, VideoPlayerWidget::Mode::Pip);
            Pip.setGeometry(60, 60, 400, 225);
            Pip.show();
            auto* Canvas = Pip.findChild<VideoSurface*>();
            auto* Layer = Pip.findChild<QWidget*>("video.overlay");
            auto* Bar = Pip.findChild<QWidget*>("video.bar");
            QVERIFY(Canvas && Layer && Bar);
            const auto Before = QCursor::pos();
            const auto Restore = qScopeGuard([Before] { QCursor::setPos(Before); });
            QCursor::setPos(Pip.geometry().center());
            const QPoint Point(100, 80);
            QMouseEvent Move(QEvent::MouseMove, Point, Canvas->mapToGlobal(Point), Qt::NoButton, {}, Qt::NoModifier);
            QCoreApplication::sendEvent(Canvas, &Move);
            QTRY_VERIFY(Layer->isVisible() && Bar->isVisible());
            // Let the original three-second single shot expire with the pointer inside.
            QTest::qWait(3400);
            QVERIFY(Pip.geometry().contains(QCursor::pos()) && Layer->isVisible() && Bar->isVisible());
            QCursor::setPos(2, 2);
            QVERIFY(!Pip.geometry().contains(QCursor::pos()));
            QTRY_VERIFY_WITH_TIMEOUT(!Bar->isVisible(), 1500);
            QVERIFY(Layer->isVisible()); // The rim remains when the controls time out.
        }
        void pipWindow()
        {
            if (QGuiApplication::platformName() != "offscreen")
                QSKIP("Window commands run only on the offscreen platform");
            QTemporaryDir Dir;
            FakeVideoSession Player;
            Player.Open(sample());
            QTRY_COMPARE(Player.Snapshot().state_, State::Playing);
            PipWindowHost Presenter(Dir.path());
            int Returns = 0, Viewer = 0, Step = 0;
            PipContext Context;
            Context.session_ = &Player;
            Context.request_ = sample();
            Context.request_.displayName_ = "first";
            Context.ownerAlive_ = true;
            Context.return_ = [&] { ++Returns; };
            Context.viewer_ = [&] { ++Viewer; };
            Context.step_ = [&](int Direction) { Step = Direction; };
            Presenter.Update(Context);
            auto Window = []() -> PipWindow * {
                for (auto W : QApplication::topLevelWidgets())
                    if (auto P = qobject_cast<PipWindow *>(W); P && P->isVisible())
                        return P;
                return nullptr;
            };
            auto Pip = Window();
            QVERIFY(Pip);
            QFile Geometry(Dir.filePath("video-pip.json"));
            auto SavedX = [&] {
                if (!Geometry.open(QIODevice::ReadOnly))
                    return -1;
                const auto Saved = QJsonDocument::fromJson(Geometry.readAll()).object();
                Geometry.close();
                return Saved["x"].toInt(-1);
            };
            Pip->setGeometry(20, 40, 400, 225);
            QTRY_COMPARE(SavedX(), 20);
            auto Canvas = Pip->findChild<VideoSurface *>();
            QVERIFY(Canvas);
            QTest::mousePress(Canvas, Qt::LeftButton);
            Pip->setGeometry(30, 40, 400, 225);
            QTest::qWait(400);
            QCOMPARE(SavedX(), 20);
            QTest::mouseRelease(Canvas, Qt::LeftButton);
            QTRY_COMPARE(SavedX(), 30);
            QVERIFY(Pip->Execute("hc.video.pip"));
            QCOMPARE(Returns, 1);
            Context.ownerAlive_ = false;
            Context.request_.displayName_ = "second";
            Context.settings_ = {{"keys", QJsonObject{{"hc.video.next", "F8"}}}, {"pipTopmost", false}};
            Presenter.Update(Context);
            QCOMPARE(Window(), Pip);
            QCOMPARE(Pip->windowTitle(), "second");
            QCOMPARE(Pip->geometry(), QRect(30, 40, 400, 225));
            QVERIFY(!Pip->windowFlags().testFlag(Qt::WindowStaysOnTopHint));
            QVERIFY(Pip->Execute("hc.video.pip"));
            QCOMPARE(Viewer, 1);
            QTest::keyClick(Pip, Qt::Key_F8);
            QCOMPARE(Step, 1);
            QVERIFY(Pip->Execute("hc.video.previous"));
            QCOMPARE(Step, -1);
            Presenter.Update({});
            QVERIFY(!Window());
            Presenter.Update(Context);
            QVERIFY(Window());
            QCOMPARE(Window()->geometry(), QRect(30, 40, 400, 225));
            Presenter.Update({});
            QVERIFY(Geometry.open(QIODevice::WriteOnly));
            Geometry.write(R"({"screen":"nonexistent","x":30,"y":40,"width":400,"height":225})");
            Geometry.close();
            Presenter.Update(Context);
            QVERIFY(Window());
            QVERIFY(Window()->geometry() != QRect(30, 40, 400, 225));
        }
        void hostDeath()
        {
            Environment Env;
            VideoClient A(Env.dir_.path());
            auto X = A.CreateSession();
            X->Open(sample());
            X->SetViewport({120, 80});
            QTRY_VERIFY(X->CurrentSurface());
            for (int I = 0; I < 2; ++I)
            {
                X->SeekTo(25000);
                QTRY_VERIFY(X->Snapshot().positionMs_ >= 25000);
                auto Pid = A.HostPid();
                remote::Handle H(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, DWORD(Pid)));
                QVERIFY(H && TerminateProcess(H.value_, 99));
                QTRY_COMPARE(X->Snapshot().state_, State::Failed);
                QVERIFY(!X->CurrentSurface());
                X->Retry();
                QTRY_COMPARE(X->Snapshot().state_, State::Playing);
                QVERIFY(A.HostPid() != Pid);
                QVERIFY(X->Snapshot().positionMs_ >= 25000);
                QTRY_VERIFY(X->CurrentSurface());
                QCOMPARE(X->Snapshot().hardware_, I == 0);
            }
        }
        void shutdown()
        {
            Environment Env;
            QVERIFY(StopVideoHostForUpdate(Env.dir_.path()));
            VideoClient A(Env.dir_.path());
            auto S = A.CreateSession();
            S->Open(sample());
            QTRY_COMPARE(S->Snapshot().state_, State::Playing);
            QVERIFY(StopVideoHostForUpdate(Env.dir_.path()));
            QTRY_COMPARE(A.HostPid(), 0);
        }
        void idle()
        {
            Environment Env;
            remote::Handle H;
            {
                VideoClient A(Env.dir_.path());
                A.CreateSession()->Open(sample());
                QTRY_VERIFY(A.HostConnected());
                H = remote::Handle(OpenProcess(SYNCHRONIZE, FALSE, DWORD(A.HostPid())));
                QVERIFY(H);
            }
            QElapsedTimer Clock;
            Clock.start();
            QCOMPARE(WaitForSingleObject(H.value_, 14000), DWORD(WAIT_OBJECT_0));
            QVERIFY(Clock.elapsed() >= 9800);
        }

        void surface_data()
        {
            QTest::addColumn<bool>("Warp");
            QTest::newRow("hardware") << false;
            QTest::newRow("warp") << true;
        }
        void surface()
        {
            QFETCH(bool, Warp);
            Environment Env;
            VideoClient C(Env.dir_.path());
            auto S = C.CreateSession();
            S->SetViewport({400, 200});
            S->Open(sample(Warp));
            QTRY_VERIFY_WITH_TIMEOUT(S->CurrentSurface(), 10000);
            QSignalSpy Frames(S, &IVideoSession::SceneReady);
            S->CaptureScene(true, 123);
            QTRY_COMPARE(Frames.size(), 1);
            auto Frame = Frames.first()[1].value<QImage>();
            QCOMPARE(Frame.size(), QSize(400, 200));
            QCOMPARE(Frame.pixelColor(10, 10), QColor(Qt::red));
            if (QGuiApplication::platformName() != "windows")
                return;
            // Opt-in only. No activation, topmost flag, screen grab or synthesized input.
            QWidget Root(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
            Root.setAttribute(Qt::WA_ShowWithoutActivating);
            Root.resize(192, 110);
            Root.move(QGuiApplication::primaryScreen()->availableGeometry().bottomRight() - QPoint(198, 116));
            QWidget First(&Root), Second(&Root), Sibling(&Root);
            for (auto W : {&First, &Second})
            {
                W->setAttribute(Qt::WA_NativeWindow);
                W->setAttribute(Qt::WA_NoSystemBackground);
                W->resize(150, 84);
            }
            Second.hide();
            Sibling.setGeometry(160, 0, 12, 12);
            auto Initial = GetForegroundWindow();
            Root.winId();
            QVERIFY(!Sibling.internalWinId());
            auto Resize = [&](QWidget &Widget) {
                RECT Area{};
                GetClientRect(reinterpret_cast<HWND>(Widget.winId()), &Area);
                S->SetViewport({int(Area.right), int(Area.bottom)});
            };
            QSignalSpy Changes(S, &IVideoSession::SurfaceChanged);
            Resize(First);
            QTRY_VERIFY_WITH_TIMEOUT(!Changes.isEmpty(), 1500);
            Changes.clear();
            Root.show();
            QVERIFY(!Sibling.internalWinId());
            CompositionTarget Target;
            QVERIFY(Target.Attach(reinterpret_cast<void *>(First.winId()), S->CurrentSurface()));
            QTRY_VERIFY_WITH_TIMEOUT(bars(reinterpret_cast<HWND>(Root.winId()),
                                          reinterpret_cast<HWND>((First.isVisible() ? First : Second).winId())),
                                     400);
            Root.move(Root.pos() - QPoint(24, 24));
            First.resize(170, 96);
            Resize(First);
            QTRY_VERIFY_WITH_TIMEOUT(!Changes.isEmpty(), 1500);
            QVERIFY(Target.Attach(reinterpret_cast<void *>(First.winId()), S->CurrentSurface()));
            QTRY_VERIFY_WITH_TIMEOUT(bars(reinterpret_cast<HWND>(Root.winId()),
                                          reinterpret_cast<HWND>((First.isVisible() ? First : Second).winId())),
                                     400);
            auto Before = S->Snapshot().positionMs_;
            auto Handle = S->CurrentSurface();
            First.hide();
            Second.resize(170, 96);
            Second.show();
            QVERIFY(Target.Attach(reinterpret_cast<void *>(Second.winId()), Handle));
            QTRY_VERIFY_WITH_TIMEOUT(bars(reinterpret_cast<HWND>(Root.winId()),
                                          reinterpret_cast<HWND>((First.isVisible() ? First : Second).winId())),
                                     400);
            QTRY_VERIFY_WITH_TIMEOUT(S->Snapshot().positionMs_ > Before, 350);
            QMenu Menu(&Root);
            Menu.setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
            Menu.setAttribute(Qt::WA_ShowWithoutActivating);
            Menu.addAction("Test");
            Menu.move(Root.pos() + QPoint(10, 10));
            Menu.show();
            QTest::qWait(50);
            auto Popup = reinterpret_cast<HWND>(Menu.winId());
            // Other applications can cover our inactive tool windows. Compare the two
            // windows' own Z order and verify that the menu overlaps the native child.
            RECT MenuArea{}, VideoArea{}, Overlap{};
            QVERIFY(IsWindowVisible(Popup) && GetWindowRect(Popup, &MenuArea));
            QVERIFY(GetWindowRect(reinterpret_cast<HWND>(Second.winId()), &VideoArea));
            QVERIFY(IntersectRect(&Overlap, &MenuArea, &VideoArea));
            auto Below = GetWindow(Popup, GW_HWNDNEXT);
            while (Below && Below != reinterpret_cast<HWND>(Root.winId()))
                Below = GetWindow(Below, GW_HWNDNEXT);
            QCOMPARE(Below, reinterpret_cast<HWND>(Root.winId()));
            if (Initial != GetForegroundWindow())
            {
                DWORD Id = 0;
                GetWindowThreadProcessId(GetForegroundWindow(), &Id);
                QVERIFY(Id != GetCurrentProcessId());
            }
            QCOMPARE(S->CurrentSurface().get(), Handle.get());
        }
    };
} // namespace hc::video
int main(int Argc, char **Argv)
{
    QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
    QApplication App(Argc, Argv);
    if (App.arguments().value(1) == "--child")
        return hc::video::child(App.arguments().value(2), App.arguments().value(3));
    hc::video::VideoTests Suite;
    return QTest::qExec(&Suite, Argc, Argv);
}
#include "videoTests.moc"
