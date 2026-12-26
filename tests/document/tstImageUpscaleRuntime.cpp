#define NOMINMAX
#include <QtTest>
#include <QDir>
#include <QFile>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <algorithm>
#include <functional>
#include <memory>
#include <vector>
#include <zlib.h>
#include <qt_windows.h>
#include <psapi.h>
#include "UniqueLibs/document/imageUpscaleRuntime.hpp"
#include "commonLibs/Qt/sha256.hpp"
using namespace hc::document;
namespace
{
    using State = ImageUpscaleRuntime::State;
    QByteArray Payload(int Size, int Seed)
    {
        QByteArray Bytes(Size, Qt::Uninitialized);
        quint32 Value = quint32(Seed);
        for (auto& Byte : Bytes) { Value = Value * 1664525u + 1013904223u; Byte = char(Value >> 27); }
        return Bytes;
    }
    QByteArray Deflate(const QByteArray& Bytes)
    {
        z_stream Stream{};
        if (deflateInit2(&Stream, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) return {};
        QByteArray Out(qsizetype(deflateBound(&Stream, uLong(Bytes.size()))), Qt::Uninitialized);
        Stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(Bytes.constData())); Stream.avail_in = uInt(Bytes.size());
        Stream.next_out = reinterpret_cast<Bytef*>(Out.data()); Stream.avail_out = uInt(Out.size());
        deflate(&Stream, Z_FINISH);
        Out.resize(qsizetype(Stream.total_out));
        deflateEnd(&Stream);
        return Out;
    }
    // 꾸러미 서버. Range 를 알거나 모르고, 도중에 끊거나 멈출 수 있다.
    class Server : public QTcpServer
    {
    public:
        std::function<QByteArray(const QString& Path, qint64 From, qint64 Size)> read_; // Size < 0 이면 끝까지
        bool ranges_ = true, hold_ = false;
        int status_ = 0;
        QByteArray range_;
        QList<qint64> starts_;
        qint64 cut_ = -1;   // 이만큼만 보내고 끊는다
        QStringList requests_;
        std::vector<std::function<void()>> held_;
        Server()
        {
            listen(QHostAddress::LocalHost);
            connect(this, &QTcpServer::newConnection, this, [this] {
                while (auto* Socket = nextPendingConnection()) {
                    connect(Socket, &QTcpSocket::disconnected, Socket, &QObject::deleteLater);
                    connect(Socket, &QTcpSocket::readyRead, this, [this, Socket] {
                        const auto Head = Socket->property("head").toByteArray() + Socket->readAll();
                        Socket->setProperty("head", Head);
                        if (Head.contains("\r\n\r\n")) answer(Socket, Head);
                    });
                }
            });
        }
        QUrl Url(const QString& Name) const { return QUrl(QStringLiteral("http://127.0.0.1:%1/%2").arg(serverPort()).arg(Name)); }
        void Release() { for (const auto& Send : std::exchange(held_, {})) Send(); }
    private:
        void answer(QTcpSocket* Socket, const QByteArray& Head)
        {
            const auto Path = QString::fromLatin1(Head.split(' ').value(1).mid(1));
            requests_ << Path;
            if (status_) { Socket->write("HTTP/1.1 " + QByteArray::number(status_) + " No\r\nContent-Length: 2\r\nConnection: close\r\n\r\nno"); Socket->disconnectFromHost(); return; }
            qint64 From = 0, Size = -1;
            const auto Match = QRegularExpression(QStringLiteral("Range: bytes=(\\d+)-(\\d+)"), QRegularExpression::CaseInsensitiveOption).match(QString::fromLatin1(Head));
            const bool Part = ranges_ && Match.hasMatch();
            if (Part) { From = Match.captured(1).toLongLong(); Size = Match.captured(2).toLongLong() - From + 1; }
            starts_.append(From);
            const auto Body = read_(Path, From, Size);
            QByteArray Status = "200 OK";
            if (Part) Status = "206 Partial Content\r\nContent-Range: bytes " + QByteArray::number(From) + '-' + QByteArray::number(From + Body.size() - 1) + "/*";
            if (!range_.isEmpty()) Status = "206 Partial Content\r\nContent-Range: " + range_;
            Socket->write("HTTP/1.1 " + Status + "\r\nContent-Length: " + QByteArray::number(Body.size()) + "\r\nConnection: close\r\n\r\n");
            const auto Send = [Socket = QPointer(Socket), Body, Cut = cut_](qint64 Start) {
                if (!Socket) return;
                Socket->write(Body.mid(Start, Cut < 0 ? -1 : Cut));
                Socket->disconnectFromHost();
            };
            if (!hold_) { Send(0); return; }
            // 절반만 보내고 기다린다.
            Socket->write(Body.first(Body.size() / 2)); Socket->flush();
            held_.push_back([Send, Half = Body.size() / 2] { Send(Half); });
        }
    };
}
class ImageUpscaleRuntimeTests : public QObject
{
    Q_OBJECT
    QByteArray contents_[2], packages_[2];
    QList<ImageUpscaleRuntimeFile> files(const Server& From) const
    {
        QList<ImageUpscaleRuntimeFile> Files;
        for (int Index = 0; Index < 2; ++Index)
            Files.append({QStringLiteral("part%1.dll").arg(Index), From.Url(QStringLiteral("package%1").arg(Index)), 1000 + Index * 777,
                packages_[Index].size() - 1000 - Index * 777 - 500, contents_[Index].size(), hc::crypto::Sha256::Hash(contents_[Index]).toHex()});
        return Files;
    }
    void serve(Server& Target) const
    {
        Target.read_ = [this](const QString& Path, qint64 From, qint64 Size) { return packages_[Path.endsWith('1')].mid(From, Size); };
    }
    static ImageUpscaleRuntimeFile model(Server& Web, const QByteArray& Data)
    {
        Web.read_ = [Data](const QString&, qint64 From, qint64 Size) { return Data.mid(From, Size); };
        return {"model", Web.Url("model"), 0, 0, Data.size(), hc::crypto::Sha256::Hash(Data).toHex(), true};
    }
    static QByteArray read(const QString& Path) { QFile File(Path); return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray(); }
    static QStringList names(const QString& Folder) { return QDir(Folder).entryList(QDir::Files | QDir::Hidden, QDir::Name); }
private slots:
    void initTestCase()
    {
        for (int Index = 0; Index < 2; ++Index) {
            contents_[Index] = Payload(300000 + Index * 90000, Index + 3);
            packages_[Index] = Payload(1000 + Index * 777, 90) + Deflate(contents_[Index]) + Payload(500, 91);
        }
    }
    void downloads_data()
    {
        QTest::addColumn<bool>("Ranges");
        QTest::addRow("range") << true;
        QTest::addRow("whole-package") << false;
    }
    void downloads()
    {
        QFETCH(bool, Ranges);
        QTemporaryDir Root; const auto Folder = Root.filePath("a/b");
        Server Web; serve(Web); Web.ranges_ = Ranges;
        ImageUpscaleRuntime Runtime(Folder, files(Web), true);
        QCOMPARE(Runtime.Current(), State::Missing);
        QList<int> Percents;
        connect(&Runtime, &ImageUpscaleRuntime::Changed, this, [&] { if (Runtime.Current() == State::Downloading) Percents << Runtime.Percent(); });
        Runtime.Ensure(); Runtime.Ensure();
        QCOMPARE(Runtime.Current(), State::Downloading);
        QTRY_COMPARE(Runtime.Current(), State::Ready);
        QCOMPARE(Web.requests_, (QStringList{"package0", "package1"}));
        for (int Index = 0; Index < 2; ++Index) QCOMPARE(read(Folder + QString("/part%1.dll").arg(Index)), contents_[Index]);
        QCOMPARE(names(Folder), (QStringList{"part0.dll", "part1.dll"})); // 잠금과 임시 파일이 남지 않는다
        QVERIFY(Percents.size() > 2 && std::ranges::is_sorted(Percents) && Percents.first() == 0 && Percents.last() == 100);
        // 다음 실행은 바로 준비되고 아무것도 받지 않는다.
        ImageUpscaleRuntime Next(Folder, files(Web), true);
        QCOMPARE(Next.Current(), State::Ready); Next.Ensure(); QTest::qWait(50);
        QCOMPARE(Web.requests_.size(), qsizetype(2));
    }
    void badAnswersInstallNothing_data()
    {
        QTest::addColumn<QString>("Kind"); QTest::addColumn<QString>("Message");
        QTest::addRow("damaged") << "damaged" << "제품에 기록된 값과 다릅니다";
        QTest::addRow("different") << "different" << "제품에 기록된 값과 다릅니다";
        QTest::addRow("cut") << "cut" << "";
        QTest::addRow("missing") << "missing" << "HTTP 404";
        QTest::addRow("refused") << "refused" << "";
    }
    void badAnswersInstallNothing()
    {
        QFETCH(QString, Kind); QFETCH(QString, Message);
        QTemporaryDir Root;
        Server Web; serve(Web);
        auto Files = files(Web);
        if (Kind == "damaged") Web.read_ = [this](const QString& Path, qint64 From, qint64 Size) { auto Bytes = packages_[Path.endsWith('1')].mid(From, Size); Bytes[Bytes.size() / 2] = char(Bytes[Bytes.size() / 2] ^ 0x55); return Bytes; };
        // 압축은 온전하지만 다른 파일이다.
        if (Kind == "different") Files[0].sha256_ = Files[1].sha256_;
        if (Kind == "cut") Web.cut_ = 5000;
        if (Kind == "missing") Web.status_ = 404;
        if (Kind == "refused") Files[0].url_.setPort(1);
        ImageUpscaleRuntime Runtime(Root.path(), Files, true);
        Runtime.Ensure();
        QTRY_COMPARE_WITH_TIMEOUT(Runtime.Current(), State::Failed, 10000);
        QVERIFY2(!Runtime.Error().isEmpty() && Runtime.Error().contains(Message), qPrintable(Runtime.Error()));
        QCOMPARE(names(Root.path()), QStringList());
        // 저절로 다시 받는 때는 나중이고, 사용자가 누르면 바로 받는다.
        const auto Count = Web.requests_.size();
        Runtime.Ensure(); QTest::qWait(50);
        QCOMPARE(Runtime.Current(), State::Failed); QCOMPARE(Web.requests_.size(), Count);
        if (Kind != "cut" && Kind != "missing" && Kind != "damaged") return;
        Web.cut_ = -1; Web.status_ = 0; serve(Web);
        Runtime.Retry();
        QCOMPARE(Runtime.Current(), State::Downloading); QVERIFY(Runtime.Error().isEmpty());
        QTRY_COMPARE(Runtime.Current(), State::Ready);
    }
    void onlyOneProgramDownloads()
    {
        QTemporaryDir Root;
        Server Web; serve(Web); Web.hold_ = true;
        ImageUpscaleRuntime First(Root.path(), files(Web), true), Second(Root.path(), files(Web), true);
        First.Ensure(); Second.Ensure();
        QTRY_VERIFY(First.Percent() > 0);
        QCOMPARE(Second.Current(), State::Downloading); QCOMPARE(Second.Percent(), -1);
        Web.hold_ = false; Web.Release();
        QTRY_COMPARE(First.Current(), State::Ready);
        QTRY_COMPARE(Second.Current(), State::Ready);
        QCOMPARE(Web.requests_.size(), qsizetype(2));
    }
    void quittingLeavesNothingBehind()
    {
        QTemporaryDir Root;
        Server Web; serve(Web); Web.hold_ = true;
        {
            ImageUpscaleRuntime Runtime(Root.path(), files(Web), true);
            Runtime.Ensure();
            QTRY_VERIFY(Runtime.Percent() > 0);
        }
        QCOMPARE(names(Root.path()), QStringList());
        Web.hold_ = false; Web.held_.clear();
        // 하나만 받고 끝났으면 다음 실행은 나머지만 받는다.
        QFile Done(Root.filePath("part0.dll")); QVERIFY(Done.open(QIODevice::WriteOnly)); Done.write(contents_[0]); Done.close();
        Web.requests_.clear();
        ImageUpscaleRuntime Next(Root.path(), files(Web), true);
        Next.Ensure();
        QTRY_COMPARE(Next.Current(), State::Ready);
        QCOMPARE(Web.requests_, QStringList("package1"));
    }
    void changedFilesAreNotLoaded()
    {
        QTemporaryDir Root;
        Server Web; serve(Web);
        const auto Files = files(Web); const auto Path = Root.filePath("part0.dll");
        ImageUpscaleRuntime Runtime(Root.path(), Files, true);
        Runtime.Ensure();
        QTRY_COMPARE(Runtime.Current(), State::Ready);
        {
            const auto Lock = ImageUpscaleRuntime::Verify(Path, Files[0]);
            QVERIFY(Lock);
            // 확인한 뒤 불러올 때까지는 아무도 바꾸거나 지우지 못한다.
            QFile File(Path); QVERIFY(!File.open(QIODevice::ReadWrite)); QVERIFY(!File.remove()); QVERIFY(!File.rename(Path + ".old"));
        }
        // 크기가 같은 다른 내용
        QFile File(Path); QVERIFY(File.open(QIODevice::ReadWrite)); File.seek(1234); File.write("changed"); File.close();
        QVERIFY(!ImageUpscaleRuntime::Verify(Path, Files[0]));
        QVERIFY(!QFile::exists(Path));
        QVERIFY(!ImageUpscaleRuntime::Verify(Path, Files[0]));
        Runtime.Ensure();
        QTRY_COMPARE(Runtime.Current(), State::Ready);
        QCOMPARE(read(Path), contents_[0]);
    }
    void otherProgramsStayOffline()
    {
        // 시험 실행 파일 옆에는 제품 목록이 없다. 진짜 파일표를 쓰는 인스턴스가 네트워크를 쓰면 안 된다.
        QTemporaryDir Root; qputenv("HC_IMAGE_UPSCALE_RUNTIME_DIR", Root.path().toUtf8());
        auto& Runtime = ImageUpscaleRuntime::Instance();
        Runtime.Ensure(); Runtime.Retry();
        ImageUpscaleRuntime::EnsureAll(true);
        ImageUpscaleRuntime::FillModel().Retry();
        QCOMPARE(ImageUpscaleRuntime::FillModel().Current(), State::Missing);
        QVERIFY(!QDir(ImageUpscaleRuntime::FillModelDirectory()).exists());
        QCOMPARE(Runtime.Current(), State::Missing);
        QVERIFY(!QDir(ImageUpscaleRuntime::Directory()).exists());
        qunsetenv("HC_IMAGE_UPSCALE_RUNTIME_DIR");
    }
    void modelResume_data()
    {
        QTest::addColumn<bool>("Ranges");
        QTest::addRow("resume") << true;
        QTest::addRow("restart") << false;
    }
    void modelResume()
    {
        QFETCH(bool, Ranges);
        QTemporaryDir Root;
        Server Web;
        const auto Bytes = Payload(4 * 1024 * 1024, 15);
        const auto File = model(Web, Bytes);
        // 서버가 쓴 바이트가 모두 도착하기 전에 연결 종료가 통지될 수 있다.
        // 정확한 이어 받기 위치를 검증하려고 절반을 받은 뒤 끊는다.
        const auto Cut = Bytes.size() / 2;
        Web.hold_ = true;
        Web.cut_ = 0;
        ImageUpscaleRuntime Run(Root.path(), {File}, true);
        Run.Ensure();
        QTRY_COMPARE(Run.Percent(), 50);
        Web.Release();
        QTRY_COMPARE(Run.Current(), State::Failed);
        QCOMPARE(read(Root.filePath("model.part")), Bytes.first(Cut));
        QVERIFY(!QFile::exists(Root.filePath("model")));
        Web.hold_ = false;
        Web.cut_ = -1; Web.ranges_ = Ranges;
        Run.Retry();
        QCOMPARE(Run.Percent(), 50);
        QTRY_COMPARE(Run.Current(), State::Ready);
        QCOMPARE(Web.starts_, (QList<qint64>{0, Ranges ? Cut : 0}));
        QCOMPARE(read(Root.filePath("model")), Bytes);
        QCOMPARE(names(Root.path()), QStringList{"model"});
    }
    void modelStopAndWait()
    {
        QTemporaryDir Root;
        Server Web;
        const auto Bytes = Payload(8 * 1024 * 1024, 17);
        const auto File = model(Web, Bytes);
        Web.hold_ = true;
        {
            ImageUpscaleRuntime Run(Root.path(), {File}, true);
            Run.Ensure();
            QTRY_COMPARE(Run.Percent(), 50);
            // 응답이 아직 끝나지 않았을 때에도 이미 받은 수 MB 는 디스크에 있어야 한다.
            QTRY_VERIFY(QFileInfo(Root.filePath("model.part")).size() >= Bytes.size() / 2 - 16384);
        }
        QCOMPARE(names(Root.path()), QStringList{"model.part"});
        Web.held_.clear();
        ImageUpscaleRuntime First(Root.path(), {File}, true), Second(Root.path(), {File}, true);
        First.Ensure(); Second.Ensure();
        QTRY_COMPARE(First.Percent(), 75);
        QCOMPARE(Second.Percent(), -1);
        Web.Release();
        QTRY_COMPARE(First.Current(), State::Ready);
        QTRY_COMPARE(Second.Current(), State::Ready);
        QCOMPARE(Web.starts_, (QList<qint64>{0, Bytes.size() / 2}));
        QCOMPARE(read(Root.filePath("model")), Bytes);
    }
    void modelMemory()
    {
        // 서버도 같은 프로세스다. 한 번에 한 블록만 보내고 64 MiB 가 저장된 뒤의 전용 메모리를 잰다.
        QTemporaryDir Root;
        QTcpServer Web;
        QVERIFY(Web.listen(QHostAddress::LocalHost));
        constexpr qint64 Half = 64 * 1024 * 1024;
        const QByteArray Block(256 * 1024, 'x');
        qint64 Sent = 0;
        connect(&Web, &QTcpServer::newConnection, this, [&] {
            auto* Socket = Web.nextPendingConnection();
            connect(Socket, &QTcpSocket::readyRead, Socket, [&, Socket] {
                Socket->readAll();
                if (Sent) return;
                Socket->write("HTTP/1.1 200 OK\r\nContent-Length: 134217728\r\n\r\n");
                Sent += Socket->write(Block);
                connect(Socket, &QTcpSocket::bytesWritten, Socket, [&, Socket] {
                    if (!Socket->bytesToWrite() && Sent < Half) Sent += Socket->write(Block);
                });
            });
        });
        const auto Memory = [] {
            PROCESS_MEMORY_COUNTERS_EX Usage{};
            return GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&Usage), sizeof(Usage))
                ? qint64(Usage.PrivateUsage) : 0;
        };
        const auto Before = Memory();
        const auto Url = QUrl(QStringLiteral("http://127.0.0.1:%1/model").arg(Web.serverPort()));
        ImageUpscaleRuntime Run(Root.path(), {{"model", Url, 0, 0, 2 * Half, {}, true}}, true);
        Run.Ensure();
        QTRY_COMPARE_WITH_TIMEOUT(Run.Percent(), 50, 20000);
        const auto After = Memory();
        QVERIFY(Before && After);
        qInfo() << "64 MiB streamed, private bytes change" << After - Before;
        QVERIFY(After - Before < Half / 2);
    }
    void completePart()
    {
        QTemporaryDir Root;
        Server Web;
        const auto Bytes = Payload(65536, 23);
        const auto File = model(Web, Bytes);
        QFile Part(Root.filePath("model.part"));
        QVERIFY(Part.open(QIODevice::WriteOnly));
        QCOMPARE(Part.write(Bytes), Bytes.size());
        Part.close();
        ImageUpscaleRuntime Run(Root.path(), {File}, true);
        Run.Ensure();
        QTRY_COMPARE(Run.Current(), State::Ready);
        QVERIFY(Web.requests_.isEmpty());
        QCOMPARE(read(Root.filePath("model")), Bytes);
    }
    void modelFailure_data()
    {
        QTest::addColumn<QString>("Kind");
        for (const auto* Kind : {"hash", "offset", "end", "total", "length", "write"}) QTest::addRow("%s", Kind) << QString::fromLatin1(Kind);
    }
    void modelFailure()
    {
        QFETCH(QString, Kind);
        QTemporaryDir Root;
        Server Web;
        auto File = model(Web, Payload(1024, 9));
        if (Kind == "hash") File.sha256_.fill('0');
        if (Kind == "offset") Web.range_ = "bytes 1-1023/1024";
        if (Kind == "end") Web.range_ = "bytes 0-1022/1024";
        if (Kind == "total") Web.range_ = "bytes 0-1023/1025";
        if (Kind == "length") { Web.ranges_ = false; ++File.size_; }
        if (Kind == "write") QVERIFY(QDir().mkpath(Root.filePath("model.part")));
        ImageUpscaleRuntime Run(Root.path(), {File}, true);
        Run.Ensure();
        QTRY_COMPARE(Run.Current(), State::Failed);
        QVERIFY(!QFile::exists(Root.filePath("model")));
        if (Kind == "hash") QVERIFY(!QFile::exists(Root.filePath("model.part")));
        else if (Kind != "write") QCOMPARE(QFileInfo(Root.filePath("model.part")).size(), 0);
        else QVERIFY(Run.Error().contains(QStringLiteral("저장")));
    }
    void modelPin()
    {
        const auto Files = ImageUpscaleRuntime::FillModelFiles();
        QCOMPARE(Files.size(), 1);
        const auto& File = Files.first();
        QVERIFY(File.direct_);
        QCOMPARE(File.url_, QUrl("https://huggingface.co/mayocream/lama-manga-onnx/resolve/b55497aadbfcb9740e1ed16f008268d71b4f3f79/lama-manga.onnx"));
        QCOMPARE(File.name_, QStringLiteral("lama-manga.onnx"));
        QCOMPARE(File.sha256_, QByteArray("4512adab295ee5a5e02ccd1bdf8d45dccbac88309d9cff1532ffd5de876f02a4"));
        QCOMPARE(File.size_, 207482644);
        QVERIFY(ImageUpscaleRuntime::FillModelDirectory().endsWith("/lama-manga-b55497aa"));
        const auto Cache = qEnvironmentVariable("HC_IMAGE_UPSCALE_DEPS", QStringLiteral(HC_IMAGE_UPSCALE_DEPS));
        QFile Copy(QDir(Cache).filePath("lama-manga-b55497aa.onnx"));
        if (!Copy.exists()) QSKIP("HC_IMAGE_UPSCALE_DEPS has no LaMa model.");
        QVERIFY(Copy.open(QIODevice::ReadOnly));
        QCOMPARE(Copy.size(), File.size_);
        hc::crypto::Sha256 Hash;
        QVERIFY(Hash.AddData(&Copy));
        QCOMPARE(Hash.Result().toHex(), File.sha256_);
    }
    void pinsMatchThePackages()
    {
        // 빌드가 해시로 확인한 꾸러미에서, 제품에 적힌 자리의 바이트만으로 파일이 만들어진다.
        const auto Cache = qEnvironmentVariable("HC_IMAGE_UPSCALE_DEPS", QStringLiteral(HC_IMAGE_UPSCALE_DEPS));
        Server Web;
        auto Files = ImageUpscaleRuntime::Files();
        for (auto& File : Files) {
            const auto Name = File.url_.fileName();
            if (!QFile::exists(Cache + '/' + Name)) QSKIP("The packages are not on this computer.");
            QCOMPARE(File.url_.scheme(), QStringLiteral("https"));
            File.url_ = Web.Url(Name);
        }
        Web.read_ = [&](const QString& Path, qint64 From, qint64 Size) { QFile File(Cache + '/' + Path); return File.open(QIODevice::ReadOnly) && File.seek(From) ? File.read(Size) : QByteArray(); };
        QTemporaryDir Root;
        ImageUpscaleRuntime Runtime(Root.path(), Files, true);
        Runtime.Ensure();
        QTRY_VERIFY_WITH_TIMEOUT(Runtime.Current() == State::Ready || Runtime.Current() == State::Failed, 30000);
        QVERIFY2(Runtime.Current() == State::Ready, qPrintable(Runtime.Error()));
        for (const auto& File : Files) QVERIFY(ImageUpscaleRuntime::Verify(Root.filePath(File.name_), File));
    }
    void downloadsFromTheInternet()
    {
        if (qEnvironmentVariableIntValue("HC_IMAGE_UPSCALE_LIVE") == 0) QSKIP("Set HC_IMAGE_UPSCALE_LIVE=1 to use the network.");
        QTemporaryDir Root;
        ImageUpscaleRuntime Runtime(Root.path(), ImageUpscaleRuntime::Files(), true);
        QElapsedTimer Clock; Clock.start();
        Runtime.Ensure();
        QTRY_VERIFY_WITH_TIMEOUT(Runtime.Current() == State::Ready || Runtime.Current() == State::Failed, 180000);
        QVERIFY2(Runtime.Current() == State::Ready, qPrintable(Runtime.Error()));
        qInfo() << "downloaded and checked in" << Clock.elapsed() << "ms";
        for (const auto& File : ImageUpscaleRuntime::Files()) QVERIFY(ImageUpscaleRuntime::Verify(Root.filePath(File.name_), File));
    }
};
QTEST_GUILESS_MAIN(ImageUpscaleRuntimeTests)
#include "tstImageUpscaleRuntime.moc"
