#include "stdafx.h"
#include "tstIndexProps.hpp"

/// 모듈
#include "indexServer.hpp"
#include "service/servicePipe.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <sddl.h>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcIndexPropsTests,"hc.tests.props")

using namespace hc::index;

namespace
{
    bool accessRule(const QString& Path, bool Deny)
    {
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Deny
            ? L"D:P(D;;0x1;;;IU)(A;;FA;;;SY)(A;;FA;;;OW)(A;;FR;;;IU)"
            : L"D:P(A;;FA;;;SY)(A;;FA;;;OW)(A;;FR;;;IU)", SDDL_REVISION_1, &Descriptor, nullptr)) return false;
        const auto Free = qScopeGuard([&] { LocalFree(Descriptor); });
        return SetFileSecurityW(Path.toStdWString().c_str(), DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, Descriptor);
    }

    // Isolated SCM test entry. No production registration, user settings or default data paths.
    std::atomic_bool stopping = false;
    SERVICE_STATUS_HANDLE status;
    void WINAPI control(DWORD Code)
    {
        if (Code == SERVICE_CONTROL_STOP) stopping = true;
    }
    void WINAPI serve(DWORD, wchar_t** Args)
    {
        status = RegisterServiceCtrlHandlerW(Args[0], control);
        if (!status) return;
        SERVICE_STATUS State{SERVICE_WIN32_OWN_PROCESS, SERVICE_START_PENDING, 0};
        SetServiceStatus(status, &State);
        const auto Base = QCoreApplication::applicationDirPath();
        IndexConfig Config(Base + "/fixture.json");
        IndexCatalog Catalog(true);
        IndexServer Server(Catalog, Config, true);
        service::ServicePipe Pipe(QString::fromWCharArray(Args[0]));
        if (Config.Load() && Pipe.Listen([&](HANDLE H) { Server.AcceptServicePeer(H); })) {
            Catalog.Start({Base + "/media"}, Base + "/data", Config.Value());
            State.dwCurrentState = SERVICE_RUNNING;
            State.dwControlsAccepted = SERVICE_ACCEPT_STOP;
            SetServiceStatus(status, &State);
            QEventLoop Loop;
            QObject::connect(&Server, &QObject::destroyed, &Loop, &QEventLoop::quit);
            QTimer Check;
            QObject::connect(&Check, &QTimer::timeout, &Loop, [&] { if (stopping) Loop.quit(); });
            Check.start(100);
            Loop.exec();
        } else State.dwWin32ExitCode = ERROR_INVALID_DATA;
        State.dwCurrentState = SERVICE_STOPPED;
        SetServiceStatus(status, &State);
    }
}

void IndexPropsTests::initTestCase()
{
    QVERIFY(temp_.isValid());
    pipe_ = qEnvironmentVariable("HC_PROPS_SERVICE");
    root_ = pipe_.isEmpty() ? temp_.filePath("media") : qEnvironmentVariable("HC_PROPS_MEDIA");
    QVERIFY(!root_.isEmpty() && QDir().mkpath(root_ + "/folder"));
    file_ = root_ + "/folder/fixture.mp3";
    const auto Sample = QCoreApplication::applicationDirPath() + "/tag-data/core/sample.mp3";
    if (pipe_.isEmpty()) {
        for (int I = 0; I < 40; ++I) QVERIFY(QFile::copy(Sample, root_ + QString("/%1.mp3").arg(I)));
        QVERIFY(QFile::copy(Sample, file_));
        pipe_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        daemon_.start(QCoreApplication::applicationDirPath()+"/hc-indexd.exe",
            {"user", "--pipe", pipe_, "--data", temp_.filePath("index"), "--config", temp_.filePath("user.json"), "--root", root_});
        QVERIFY(daemon_.waitForStarted());
    }
    QTRY_VERIFY_WITH_TIMEOUT(IndexClient(pipe_).Request(Message::Ping), 10000);
}

QByteArray IndexPropsTests::read(const QString& Path, const QString& Field)
{
    IndexClient Client(pipe_);
    IndexClient::Connection Session;
    if (!Client.Negotiate(Session, propsWire::Query)) return {};
    hc::meta::FileKey File;
    File.path_ = Path;
    return Client.Request(Session, Message::PropsQuery, propsWire::Encode({{File}, {Field}}), 3000).value_or(QByteArray{});
}

void IndexPropsTests::framing()
{
    QVERIFY(!ValidRequest({MaxPayload + 1, Message::PropsQuery, 0, 1}));
    QVERIFY(!ValidRequest({0, Message::PropsQuery, Partial, 1}));
    QVERIFY(!ValidRequest({0, static_cast<Message>(999), 0, 1}));
    QVERIFY(!propsWire::Decode(R"({"files":[{"path":"C:/../secret"}],"fields":["tag.title"]})"));
    QVERIFY(!propsWire::Decode(QByteArray(MaxPayload+1,'a')));
    QJsonArray Changed;
    for (int I = 0; I < 128; ++I) Changed.append(file_);
    QVERIFY(propsWire::Notification(root_, Changed, {}).contains("fixture.mp3"));
    Changed.append(file_);
    QVERIFY(propsWire::Notification(root_, Changed, {}) == propsWire::Rescan);
    QVERIFY(propsWire::Notification(root_, {QString(MaxPayload,'x')}, {}) == propsWire::Rescan);
    IndexClient Client(pipe_);
    IndexClient::Connection C;
    auto Hello = Client.Request(C, Message::Hello, R"({"version":1})", 2000);
    QVERIFY(Hello && !Hello->contains("features"));
    QVERIFY(!Client.Request(C, Message::PropsQuery, "{}", 1000));
    QVERIFY(Client.Negotiate(C, propsWire::Query));
    QVERIFY(!Client.Request(C, Message::PropsQuery, "{", 1000));
    QVERIFY(Client.Request(Message::Ping));
}

void IndexPropsTests::access()
{
    QByteArray Reply;
    QElapsedTimer Deadline;
    Deadline.start();
    do {
        Reply = read(file_);
        if (Reply.contains("HC synthetic")) break;
        QTest::qWait(200);
    } while (Deadline.elapsed() < 15000);
    const auto Body = QJsonDocument::fromJson(Reply).object();
    const auto Row = Body["results"].toArray().empty() ? QJsonObject{} : Body["results"].toArray().first().toObject();
    const auto Diagnostics = QString("bytes=%1 rescan=%2 state=%3 error=%4 generation=%5")
        .arg(Reply.size()).arg(Body["rescan"].toBool()).arg(Row["state"].toInt(-1)).arg(Row["error"].toString(),Row["generation"].toString());
    QVERIFY2(Reply.contains("HC synthetic"), qPrintable(Diagnostics));
    auto File = hc::meta::ParseResult(propsWire::Json(Row));
    QVERIFY(File);
    IndexClient Client(pipe_);
    IndexClient::Connection C;
    QVERIFY(Client.Negotiate(C, propsWire::Query));
    auto Wrong = File->key_;
    ++Wrong.volumeSerial_;
    const auto Batch = [&](const auto& Other) {
        return Client.Request(C,Message::PropsQuery,propsWire::Encode({{File->key_,Other},{"tag.title"}}),3000);
    };
    QVERIFY(Batch(Wrong) == propsWire::Rescan);
    Wrong = File->key_;
    Wrong.fileId_[0] ^= 1;
    QVERIFY(Batch(Wrong) == propsWire::Rescan);
    QVERIFY(read(file_, "tag.comment").contains("not-stored"));
    QVERIFY(read(file_, "tag.raw.id3v2.TIT2").contains("not-stored"));
    QVERIFY(accessRule(file_, true));
    const auto Restore = qScopeGuard([&] { accessRule(file_, false); });
    const auto Handle = CreateFileW(file_.toStdWString().c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE |
        FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    QVERIFY(Handle != INVALID_HANDLE_VALUE);
    CloseHandle(Handle);
    QVERIFY(read(file_) == propsWire::Rescan);
    QVERIFY(accessRule(file_, false));
    const auto Parent = QFileInfo(file_).path();
    QVERIFY(accessRule(Parent, true));
    const auto Reset = qScopeGuard([&] { accessRule(Parent, false); });
    QVERIFY(read(file_) == propsWire::Rescan);
}

void IndexPropsTests::pages()
{
    IndexClient Client(pipe_);
    IndexClient::Connection Session;
    const auto Bits = propsWire::Search | propsWire::Page;
    QCOMPARE(Client.Negotiate(Session, Bits), Bits);
    SearchRequest Request{{}, "props", root_, 0, 7};
    QElapsedTimer Timer;
    Timer.start();
    const auto Denied = root_ + "/9.mp3";
    QVERIFY(accessRule(Denied, true));
    const auto Restore = qScopeGuard([&] { accessRule(Denied, false); });
    int Pages = 0;
    for (;;) {
        const auto Reply = Client.Request(Session, Message::PropsPage, wire::Encode(Request), 5000);
        QVERIFY(Reply && !Reply->contains("/9.mp3"));
        const auto Page = wire::DecodePage(*Reply);
        QVERIFY(Page && Page->rows_.size() <= 7 && ++Pages <= 7);
        Request.offset_ += quint32(Page->rows_.size());
        Request.revision_ = Page->revision_;
        QCOMPARE(Page->total_, quint64(Request.offset_));
        if (!Page->approximate_) break;
    }
    QCOMPARE(Request.offset_, 40u);
    qInfo() << "cost pages/rows/ms" << Pages << Request.offset_ << Timer.elapsed();
}

void IndexPropsTests::revoked()
{
    QLocalSocket Socket;
    QList<QStringList> Notices;
    QVERIFY(IndexClient(pipe_).Subscribe(Socket, root_, [&](QStringList Names) { Notices.append(Names); }));
    QTest::qWait(250);
    QVERIFY(accessRule(file_, true));
    const auto Restore = qScopeGuard([&] { accessRule(file_, false); });
    QFile F(file_);
    QVERIFY(F.open(QIODevice::Append));
    QCOMPARE(F.write("x"), 1);
    F.close();
    QTRY_VERIFY_WITH_TIMEOUT(!Notices.empty(), 15000);
    for (const auto& Notice : Notices) QVERIFY(Notice.isEmpty());
    QVERIFY(read(file_) == propsWire::Rescan);
}

void IndexPropsTests::replaced()
{
    const auto Parent = QFileInfo(file_).path();
    const auto Next = Parent + "-moved";
    QVERIFY(QDir().rename(Parent, Next));
    QVERIFY(read(file_) == propsWire::Rescan);
    const auto Link = QDir::toNativeSeparators(Parent);
    QCOMPARE(QProcess::execute("powershell.exe", {"-NoProfile", "-Command",
        "New-Item -ItemType Junction -Path '" + Link + "' -Target '" + QDir::toNativeSeparators(Next) + "' | Out-Null"}), 0);
    const auto Drop = qScopeGuard([&] { RemoveDirectoryW(Link.toStdWString().c_str()); });
    QVERIFY(read(file_) == propsWire::Rescan);
}

void IndexPropsTests::cleanupTestCase()
{
    if (daemon_.state() != QProcess::NotRunning) {
        IndexClient(pipe_).Request(Message::Shutdown);
        QVERIFY(daemon_.waitForFinished(5000) || daemon_.state() == QProcess::NotRunning);
        QVERIFY(!daemon_.readAllStandardError().contains("HC synthetic"));
    }
}

int main(int argc, char** argv)
{
    QCoreApplication App(argc, argv);
    if (App.arguments().contains("--fixture-service")) {
        wchar_t Name[] = L"hc-s3b2";
        SERVICE_TABLE_ENTRYW Table[]{{Name, serve}, {nullptr, nullptr}};
        return StartServiceCtrlDispatcherW(Table) ? 0 : 1;
    }
    IndexPropsTests Tests;
    return QTest::qExec(&Tests, argc, argv);
}
