#include "stdafx.h"
#include "tstIndexProps.hpp"

/// 모듈
#include "indexServer.hpp"
#include "compat/sdk2.hpp"
#include "compat/sdk3.hpp"
#include "service/servicePipe.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/indexSnippetClient.hpp"
/// 공통 라이브러리
#include "commonLibs/index/compatibilityNames.hpp"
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

void IndexPropsTests::nativeOptions()
{
    IndexClient Client(pipe_);
    const auto Count = [&](const QString& Text, quint32 Options) {
        IndexClient::Connection Session;
        const auto Bits = propsWire::Search | propsWire::Page;
        if (Client.Negotiate(Session, Bits) != Bits) return -1;
        SearchRequest Request{Text, "props", root_};
        Request.sdkFlags_ = Options;
        const auto Reply = Client.Request(Session, Message::PropsPage, wire::Encode(Request), 5000);
        const auto Page = Reply ? wire::DecodePage(*Reply) : std::nullopt;
        return Page ? int(Page->rows_.size()) : -1;
    };
    QTRY_COMPARE_WITH_TIMEOUT(Count("FIXTURE", 0), 1, 10000);
    QCOMPARE(Count("FIXTURE", MatchCase), 0);
    QCOMPARE(Count("fixture", MatchWord), 1);
    QCOMPARE(Count("fixt", MatchWord), 0);
    QCOMPARE(Count("folder", MatchPath), 1);
    QCOMPARE(Count("^fix.*[.]mp3$", MatchRegex | MatchCase), 1);
    IndexClient::Connection Session;
    const auto Bits = propsWire::Search | propsWire::Page;
    QCOMPARE(Client.Negotiate(Session, Bits), Bits);
    SearchRequest Request{"mp3", "props", root_, 0, 1};
    Request.sdkFlags_ = MatchCase;
    const auto First = Client.Request(Session, Message::PropsPage, wire::Encode(Request), 5000);
    QVERIFY(First);
    const auto Page = wire::DecodePage(*First);
    QVERIFY(Page && Page->rows_.size() == 1);
    Request.offset_ = 1;
    Request.revision_ = Page->revision_;
    Request.sdkFlags_ = MatchWord;
    QVERIFY(!Client.Request(Session, Message::PropsPage, wire::Encode(Request), 5000));
}

void IndexPropsTests::snippetServiceRefused()
{
    // 격리한 일반 로컬 파이프에 서비스 정책만 적용한다. SCM이나 설치된 서비스는 쓰지 않는다.
    IndexCatalog Catalog(true);
    IndexConfig Config(temp_.filePath("isolated-service.json"));
    IndexServer Server(Catalog, Config, true);
    const auto Name = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QVERIFY(Server.listen(Name));
    QLocalSocket Socket;
    Socket.connectToServer(Name);
    QVERIFY(Socket.waitForConnected(2000));
    const auto Bytes = Frame(Message::Snippet, 11, 0, wire::Encode(SnippetRequest{"test", {{file_, 0}}}));
    QCOMPARE(Socket.write(Bytes), Bytes.size());
    Socket.flush();
    QTRY_VERIFY_WITH_TIMEOUT(Socket.bytesAvailable() >= sizeof(FrameHeader), 3000);
    FrameHeader Header{};
    QCOMPARE(Socket.read(reinterpret_cast<char*>(&Header), sizeof(Header)), sizeof(Header));
    QVERIFY(Header.type_ == Message::Snippet && Header.requestId_ == 11 && Header.flags_ == (Final | Error));
    QVERIFY(!Catalog.Bodies());
}

void IndexPropsTests::snippetAccess()
{
    QTemporaryDir Source(QDir::current().filePath("hc-s1-access-XXXXXX")), Storage;
    QVERIFY(Source.isValid() && Storage.isValid());
    const auto Path = Source.filePath("document.txt");
    QFile SourceFile(Path);
    QVERIFY(SourceFile.open(QIODevice::WriteOnly));
    QCOMPARE(SourceFile.write("snippet example"), 15);
    SourceFile.close();
    auto Config = DefaultIndexerConfig();
    auto Content = Config["content"].toObject();
    Content["enabled"] = true;
    Content["roots"] = QJsonArray{Source.path()};
    Content["exclude"] = QJsonArray{};
    Config["content"] = Content;
    const auto ConfigFile = Storage.filePath("index.json");
    QVERIFY(IndexConfig(ConfigFile).Save(QJsonDocument(Config).toJson()));
    const auto Name = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QProcess Daemon;
    Daemon.start(QCoreApplication::applicationDirPath() + "/hc-indexd.exe",
        {"user", "--pipe", Name, "--data", Storage.filePath("data"), "--config", ConfigFile, "--root", Source.path()});
    QVERIFY(Daemon.waitForStarted());
    IndexClient Client(Name);
    const auto Close = qScopeGuard([&] {
        Client.Request(Message::Shutdown, {}, 3000);
        if (Daemon.state() != QProcess::NotRunning) Daemon.waitForFinished(5000);
    });
    std::optional<SearchPage> Page;
    const auto Ready = [&] {
        const auto Bytes = Client.Request(Message::Query, wire::Encode(SearchRequest{"snippet", "content", Source.path()}), 3000);
        if (Bytes) Page = wire::DecodePage(*Bytes);
        return Page && Page->rows_.size() == 1;
    };
    QTRY_VERIFY_WITH_TIMEOUT(Ready(), 15000);
    const SnippetRequest Request{"snippet", {{Path, Page->rows_.front().modified_}}};
    IndexClient::Connection Session;
    const auto Before = ReadSnippets(Client, Session, Request);
    QVERIFY(Before.status_ == SnippetStatus::Ok && Before.page_.rows_.first().hits_ == 1);
    QVERIFY(accessRule(Path, true));
    const auto Restore = qScopeGuard([&] { accessRule(Path, false); });
    const auto Denied = ReadSnippets(Client, Session, Request);
    QVERIFY(Denied.status_ == SnippetStatus::Ok && Denied.page_.rows_.first().text_.isEmpty());
}

void IndexPropsTests::sdkQueries()
{
    QTemporaryDir Source, Storage;
    QVERIFY(Source.isValid() && Storage.isValid());
    QFile File(Source.filePath("보고서.TXT"));
    QVERIFY(File.open(QIODevice::WriteOnly));
    File.close();
    IndexCatalog Catalog;
    Catalog.Start({Source.path()}, Storage.path(), DefaultIndexerConfig());
    const std::atomic_bool Stop{false};
    const auto Sdk2 = [&](const QString& Term, quint32 Flags) -> int {
        QByteArray Payload;
        wire::Append(Payload, quint32(18));
        const DWORD Query[7]{0, 0, Flags, 0, 100, 3, 1};
        Payload.append(reinterpret_cast<const char*>(Query), sizeof(Query));
        Payload.append(reinterpret_cast<const char*>(Term.utf16()), (Term.size() + 1) * 2);
        const auto Reply = compat::AnswerSdk2Relay(Catalog, Payload, Stop);
        QByteArrayView View(Reply);
        quint32 Total;
        return wire::Take(View, Total) ? int(Total) : -1;
    };
    QTRY_COMPARE_WITH_TIMEOUT(Sdk2("ㅂㄱㅅ", 0), 1, 10000);
    QCOMPARE(Sdk2("ㅂㄱㅅ", 16), 1); // SDK 고유 플래그는 네이티브의 초성 끄기가 아니다.
    QCOMPARE(Sdk2("txt", 1), 0);
    QCOMPARE(Sdk2("^보고서[.]TXT$", 9), 1);
    const auto Instance = "hc-s1-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    compat::Sdk3 Endpoint(Catalog, false);
    QVERIFY(Endpoint.Start(Instance));
    QLocalSocket Socket;
    Socket.connectToServer(compat::PipePath(Instance));
    QVERIFY(Socket.waitForConnected(2000));
    const auto Sdk3 = [&](quint32 Command, QString Text, quint32 Flags) -> int {
        QByteArray Input, Bytes;
        wire::Append(Input, Flags);
        const auto Term = Text.toUtf8();
        wire::Append(Input, quint8(Term.size()));
        Input += Term;
        wire::Append(Input, quint32(0));
        wire::Append(Input, quint32(100));
        Input.append(2, char(0)); // 정렬·속성 없음
        wire::Append(Bytes, Command);
        wire::Append(Bytes, quint32(Input.size()));
        Bytes += Input;
        if (Socket.write(Bytes) != Bytes.size()) return -1;
        Socket.flush();
        const auto Await = [&](qint64 N) {
            while (Socket.bytesAvailable() < N)
                if (!Socket.waitForReadyRead(3000)) return false;
            return true;
        };
        quint32 Header[2];
        if (!Await(8) || Socket.read(reinterpret_cast<char*>(Header), 8) != 8 || Header[0] != 200
            || Header[1] > MaxPayload || !Await(Header[1])) return -1;
        const auto Answer = Socket.read(Header[1]);
        QByteArrayView View(Answer);
        quint32 Received, Folders, Files;
        return wire::Take(View, Received) && wire::Take(View, Folders) && wire::Take(View, Files)
            && Received == Flags ? int(Files) : -1;
    };
    QCOMPARE(Sdk3(7, "ㅂㄱㅅ", 16), 1);
    QCOMPARE(Sdk3(22, "ㅂㄱㅅ", 16), 1);
    QCOMPARE(Sdk3(7, "txt", 1), 0);
    QCOMPARE(Sdk3(7, "^보고서[.]TXT$", 9), 1);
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
