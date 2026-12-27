#pragma once

/// 모듈
#include "registrationChecks.hpp"
#include "commonLibs/remote/pair/identity.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <qt_windows.h>
#include <wincrypt.h>
#include <future>

namespace hc::remote::test
{
inline QString codeOf(const Frame& R)
{
    const auto Failure = R.kind_ == Kind::Error ? Error::Parse(R.Fields()) : std::nullopt;
    return Failure ? Failure->code_ : QString();
}

// Every way a registration can fail names its own reason.
inline int reasonChecks(const QByteArray& Host, const QByteArray& Pin)
{
    QTemporaryDir A, B;
    CHECK(A.isValid() && B.isValid());
    Client Control(A.path());
    auto Call = [&](Request R) { return Control.Wait(Control.Submit(std::move(R))); };
    auto Shutdown = qScopeGuard([&] { Control.Submit({"shutdown"}).result_.waitForFinished(); });
    const auto Local = Call({"peer.initialize"}).Fields().value(1).toByteArray();
    CHECK(Local.size() == 16);
    admin::SigningKey Key;
    CHECK(Key.Open(QString::fromLatin1(Local.toHex()), false));
    auto Cleanup = qScopeGuard([&] { Key.Remove(); });
    auto Try = [&](const pair::Code& Code, const QString& Where) {
        const auto R = Call({"peer.pair", {}, 0, 30000, {{1, Code.Display().View().toByteArray()}, {2, Where}, {3, "Test"},
            {4, false}, {5, true}}});
        return R.kind_ == Kind::Response ? QString("ok") : codeOf(R);
    };
    pair::Peer Self{QUuid::createUuid().toRfc4122(), "Receiver", Pin, "user", "notify", "admin"};
    pair::Registry Registry(B.filePath("allow"));
    pair::Receiver Pairing;
    peer::Options Options;
    Options.enabled_ = true;
    Options.bind_ = "127.0.0.1";
    Options.port_ = 0;
    Options.hostPrivate_ = Host;
    Options.registry_ = &Registry;
    Options.pairing_ = &Pairing;
    QSemaphore Ready;
    quint16 Port = 0;
    Options.ready_ = [&](quint16 Value, quint32) { Port = Value; Ready.release(); };
    auto Server = std::make_unique<peer::Receiver>(Options);
    CHECK(Ready.tryAcquire(1, 8000));

    // No code is open on the other PC, then a different one, then the right one twice.
    CHECK(Try(pair::Code::Generate(0, Port), "127.0.0.1") == "peer.expired");
    Pairing.Open(pair::Code::Generate(0, Port), Self, {1, {"*"}, true, false}, GetTickCount64());
    CHECK(Try(pair::Code::Generate(0, Port), "127.0.0.1") == "peer.code");
    const auto Shown = pair::Code::Generate(0, Port).Display();
    const auto Text = QString::fromLatin1(Shown.View());
    Pairing.Open(*pair::Code::Parse(Text), Self, {1, {"*"}, true, false}, GetTickCount64());
    CHECK(Try(*pair::Code::Parse(Text), "127.0.0.1") == "ok");
    CHECK(Try(*pair::Code::Parse(Text), "127.0.0.1") == "peer.expired");

    // An empty label is refused by the resolver itself, without asking any server.
    CHECK(Try(pair::Code::Generate(0, Port), "bad..name") == "peer.name");
    Server.reset();
    CHECK(Try(pair::Code::Generate(0, Port), "127.0.0.1") == "peer.offline");

    auto Stub = [&](const QByteArray& Banner) {
        QSemaphore Open;
        quint16 At = 0;
        auto Serve = std::async(std::launch::async, [&] {
            QTcpServer Fake;
            if (Fake.listen(QHostAddress::LocalHost, 0)) At = Fake.serverPort();
            Open.release();
            if (!At || !Fake.waitForNewConnection(10000)) return;
            auto* To = Fake.nextPendingConnection();
            if (!Banner.isEmpty()) {
                To->write(Banner);
                To->waitForBytesWritten(2000);
            }
            To->disconnectFromHost();
            if (To->state() != QAbstractSocket::UnconnectedState) To->waitForDisconnected(2000);
        });
        Open.acquire();
        auto Why = At ? Try(pair::Code::Generate(0, At), "127.0.0.1") : QString("stub");
        Serve.wait();
        return Why;
    };
    CHECK(Stub("HC-LOCAL-ONLY\r\n") == "peer.refused");
    CHECK(Stub({}) == "peer.dropped");
    CHECK(Stub("220 ready\r\n") == "peer.version");

    // This PC answers its own address with the host key of its own identity.
    const auto Own = pair::Identity::Load(A.path());
    CHECK(Own);
    Options.port_ = 0;
    Options.hostPrivate_ = Own->host_;
    Server = std::make_unique<peer::Receiver>(Options);
    CHECK(Ready.tryAcquire(1, 8000));
    CHECK(Try(pair::Code::Generate(0, Port), "127.0.0.1") == "peer.self");
    return 0;
}

inline QByteArray protectedBytes()
{
    QByteArray Plain(400, 'x');
    DATA_BLOB Input{DWORD(Plain.size()), reinterpret_cast<BYTE*>(Plain.data())}, Output{};
    if (!CryptProtectData(&Input, L"test", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &Output)) return {};
    QByteArray Result(reinterpret_cast<const char*>(Output.pbData), Output.cbData);
    LocalFree(Output.pbData);
    return Result;
}

// A folder copied from another PC starts anew. Foreign is a file that PC wrote; without
// one, the name of the master key inside a file of this PC is changed instead.
inline int foreignChecks(const QString& Foreign)
{
    auto Write = [](const QString& Path, const QByteArray& Bytes) {
        QFile File(Path);
        return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size();
    };
    auto Read = [](const QString& Path) {
        QFile File(Path);
        return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray();
    };
    QByteArray Blob;
    if (Foreign.isEmpty()) {
        Blob = protectedBytes();
        CHECK(Blob.size() > 40);
        Blob[30] = char(Blob[30] ^ 0xff);
    } else Blob = Read(Foreign);
    CHECK(!Blob.isEmpty());

    QTemporaryDir T;
    CHECK(T.isValid());
    const QByteArray Settings = "[General]\nenabled=true\ninternet=true\n";
    CHECK(Write(T.filePath("pc.identity"), Blob) && Write(T.filePath("peer.allow"), Blob) && Write(T.filePath("peer.ini"), Settings));
    // Looking changes nothing: the PC that wrote these files may still use the folder.
    CHECK(pair::Foreign(T.path()) && pair::Registry(T.filePath("peer.allow")).Registrations().isEmpty());
    CHECK(QDir(T.path()).entryList(QDir::Files).size() == 3 && Read(T.filePath("peer.allow")) == Blob);
    // An older copy set aside before is kept as well.
    CHECK(Write(T.filePath("pc.identity.other-pc"), "older"));
    Client Control(T.path());
    auto Shutdown = qScopeGuard([&] { Control.Submit({"shutdown"}).result_.waitForFinished(); });
    auto Initialize = [&] { return Control.Wait(Control.Submit({"peer.initialize"})); };
    const auto First = Initialize();
    if (First.kind_ == Kind::Error) qWarning() << codeOf(First);
    const auto Local = First.Fields().value(1).toByteArray();
    CHECK(First.kind_ == Kind::Response && Local.size() == 16);
    admin::SigningKey Key;
    CHECK(Key.Open(QString::fromLatin1(Local.toHex()), false));
    auto Cleanup = qScopeGuard([&] { Key.Remove(); });
    CHECK(pair::Identity::Load(T.path()) && Initialize().Fields().value(1) == Local);
    CHECK(Read(T.filePath("pc.identity.other-pc-2")) == Blob && Read(T.filePath("peer.ini.other-pc")) == Settings);
    CHECK(Read(T.filePath("pc.identity.other-pc")) == "older");
    CHECK(!QFile::exists(T.filePath("peer.ini")) && !pair::Foreign(T.path()));

    // The list of PCs that may enter is empty, and takes a new one.
    pair::Pending Record{{QByteArray(16, 'p'), "PC", "host", "user", "notify", "admin"}, {1, {"*"}, true, false},
        QByteArray(32, 's'), qint64(GetTickCount64()) + 60000};
    {
        pair::Registry List(T.filePath("peer.allow"));
        CHECK(List.Registrations().isEmpty() && Read(T.filePath("peer.allow")) == Blob);
        CHECK(List.Stage(Record, GetTickCount64()) && Read(T.filePath("peer.allow.other-pc")) == Blob);
        CHECK(List.Authenticate(Record.peer_.id_, Record.peer_.user_, QByteArray(32, 't'), true, GetTickCount64()));
    }
    CHECK(pair::Registry(T.filePath("peer.allow")).Registrations().size() == 1);

    // A damaged file may still be repaired by hand. Nothing replaces it.
    QTemporaryDir D;
    CHECK(D.isValid());
    auto Damaged = protectedBytes();
    Damaged.chop(8);
    CHECK(Write(D.filePath("pc.identity"), Damaged) && Write(D.filePath("peer.allow"), Damaged) && !pair::Foreign(D.path()));
    Client Other(D.path());
    auto Stop = qScopeGuard([&] { Other.Submit({"shutdown"}).result_.waitForFinished(); });
    CHECK(codeOf(Other.Wait(Other.Submit({"peer.initialize"}))) == "peer.identity");
    CHECK(!pair::Registry(D.filePath("peer.allow")).Stage(Record, GetTickCount64()));
    CHECK(Read(D.filePath("pc.identity")) == Damaged && Read(D.filePath("peer.allow")) == Damaged);
    return 0;
}
}
