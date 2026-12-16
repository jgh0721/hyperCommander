#include "stdafx.h"
#include "tstMetaComposite.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/meta/metaService.hpp"
#include "UniqueLibs/meta/compositeMetaStore.hpp"
#include "UniqueLibs/indexClient.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <QLocalServer>
#include <thread>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcMetaCompositeTests,"hc.tests.composite")

using namespace hc::meta;

void MetaCompositeTests::routing()
{
    using namespace hc::index;
    QTemporaryDir Dir;
    const auto Path = Dir.filePath("sample.mp3");
    QVERIFY(QFile::copy(QCoreApplication::applicationDirPath()+"/tag-data/core/sample.mp3",Path));
    const FieldScope Fields{{"tag.title"}};
    ServiceOptions Options;
    Options.indexPipe_ = QString{};
    Service Offline(Dir.path(), Options);
    const auto Seed = Offline.RequestBatch({{Path}},Fields).first().get();
    QVERIFY2(Seed.stored_,qPrintable(Seed.result_.errorCode_));
    QCOMPARE(Offline.Stats().ipc_,1u);
    QVERIFY(!Offline.RequestBatch({{Path}},Fields).first().get().cached_);
    QCOMPARE(Offline.Stats().ipc_,2u);
    auto Fresh = Seed.result_;
    Fresh.generation_ = 1;
    Fresh.fields_["tag.title"] = {{QString("indexed")}};
    const auto Title = [](const Reply& R) { return std::get<QString>(R.result_.fields_.value("tag.title").value(0).value_); };
    const auto Pipe = QUuid::createUuid().toString(QUuid::WithoutBraces);
    Options.indexPipe_ = Pipe;
    Service Reader(Dir.path(),Options);
    enum Mode { Hit, Deny, Old, Outside, Pending, Limit, NotStored, Stale };
    std::atomic<Mode> Policy = Hit;
    QSemaphore Ready;
    std::jthread Peer([&](std::stop_token Stop) {
        QLocalServer Server;
        if (!Server.listen(Pipe)) return;
        Ready.release();
        while (!Stop.stop_requested()) {
            if (!Server.waitForNewConnection(100)) continue;
            std::unique_ptr<QLocalSocket> Client(Server.nextPendingConnection());
            if (!Client) continue;
            const auto State = Policy.load();
            for (int I = 0; I < 2; ++I) {
                FrameHeader H{};
                while (Client->bytesAvailable() < sizeof(H) && Client->waitForReadyRead(1000)) {}
                if (Client->read(reinterpret_cast<char*>(&H),sizeof(H)) != sizeof(H) || !ValidRequest(H)) break;
                while (Client->bytesAvailable() < H.length_ && Client->waitForReadyRead(1000)) {}
                const auto Payload = Client->read(H.length_);
                QByteArray Body;
                if (H.type_ == Message::Hello) Body = State == Old ? QByteArray(R"({"version":1})") : propsWire::Hello();
                else if (State == Deny) Body = propsWire::Rescan;
                else {
                    if (!propsWire::Decode(Payload)) break;
                    auto Row = Fresh;
                    if (State == Stale) --Row.key_.rev_.mtime_;
                    else if (State != Hit) {
                        Row.state_ = ReadState::Miss;
                        Row.fields_.clear();
                        Row.errorCode_ = State == Outside ? "outside" : State == Pending ? "pending" :
                            State == Limit ? "size-limit" : "not-stored";
                    }
                    Body = propsWire::Json({{"results",QJsonArray{ResultJson(Row)}}});
                }
                Client->write(Frame(H.type_,H.requestId_,Final,Body));
                Client->flush();
                if (State == Old) break;
            }
        }
    });
    QVERIFY(Ready.tryAcquire(1,3000));
    const auto Read = [&](Mode Next) {
        Policy = Next;
        return Reader.RequestBatch({{Path}},Fields).first().get();
    };
    const auto First = Read(Hit);
    QVERIFY(First.cached_);
    QCOMPARE(Title(First),"indexed");
    QCOMPARE(Reader.Stats().ipc_,0u);
    QCOMPARE(Reader.Stats().started_,0u);
    const auto& Rev = Fresh.key_.rev_;
    const QVector<Service::Entry> Entries{{"sample.mp3",{quint64(Rev.size_),Rev.mtime_/10000-11644473600000LL}}};
    const auto Snapshot = Reader.Build(Dir.path(),Fields.fields_,Entries);
    QCOMPARE(Snapshot.values_.value(0).value("tag.title").Raw().toString(),"indexed");
    QCOMPARE(Reader.Stats().ipc_,0u);
    const auto Database = Dir.filePath("meta/meta.db");
    auto Verified = Fresh;
    Verified.generation_ = 7;
    Verified.fields_["tag.title"] = {{QString("written")}};
    CompositeMetaStore::Written(Database, Verified);
    QCOMPARE(Title(Read(Stale)),"written");
    QCOMPARE(Read(Deny).result_.state_,ReadState::Denied);
    QVERIFY(Read(Deny).result_.fields_.empty());
    const auto Hidden = Reader.Build(Dir.path(),Fields.fields_,Entries);
    QCOMPARE(Hidden.values_.value(0).value("tag.title").State(),hc::columns::ValueState::Denied);
    QCOMPARE(Reader.Stats().ipc_,0u);
    QCOMPARE(Title(Read(Hit)),"indexed");
    QVERIFY(Read(Outside).cached_);
    QCOMPARE(Reader.Stats().ipc_,0u);
    for (auto Fallback : {Stale,Pending,Limit,NotStored,Old}) {
        const auto Before = Reader.Stats().ipc_;
        QCOMPARE(Read(Fallback).result_.state_,ReadState::Hit);
        QCOMPARE(Reader.Stats().ipc_,Before+1);
        QCOMPARE(Title(Read(Hit)),"indexed");
        QCOMPARE(Reader.Stats().ipc_,Before+1);
    }
    QVERIFY(!propsWire::LocalPath("//disconnected/share/file.mp3"));
    QVERIFY(propsWire::LocalPath("R:/removable/file.mp3"));
    CompositeMetaStore::Forget(Database);
}

void MetaCompositeTests::daemon()
{
    using namespace hc::index;
    QTemporaryDir Dir;
    const auto Root = Dir.filePath("media");
    QVERIFY(QDir().mkpath(Root));
    const auto Path = Root + "/sample.mp3";
    QVERIFY(QFile::copy(QCoreApplication::applicationDirPath()+"/tag-data/core/sample.mp3",Path));
    auto Servers = QStringList{QCoreApplication::applicationDirPath()+"/hc-indexd.exe"};
    const auto Old = qEnvironmentVariable("HC_TAG_OLD_INDEX");
    if (!Old.isEmpty()) Servers.append(Old);
    for (int I = 0; I < Servers.size(); ++I) {
        const auto Pipe = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto Base = Dir.filePath(QString::number(I));
        QProcess Server;
        Server.start(Servers[I],{"user","--pipe",Pipe,"--root",Root,"--config",Base+".json","--data",Base});
        QVERIFY(Server.waitForStarted());
        const auto Stop = qScopeGuard([&] {
            QProcess::execute(Servers[I],{"stop","--pipe",Pipe});
            if (Server.state() != QProcess::NotRunning && !Server.waitForFinished(3000)) Server.kill();
        });
        IndexClient Client(Pipe);
        QTRY_VERIFY_WITH_TIMEOUT(Client.Request(Message::Ping),5000);
        IndexClient::Connection C;
        QCOMPARE(Client.Negotiate(C,propsWire::Query),I ? 0 : int(propsWire::Query));
        if (!I) {
            FileKey File;
            File.path_ = Path;
            const auto Query = propsWire::Encode({{File},{"tag.title"}});
            QTRY_VERIFY_WITH_TIMEOUT(Client.Request(C,Message::PropsQuery,Query,3000).value_or(QByteArray{}).contains("HC synthetic"),15000);
        }
        ServiceOptions Options;
        Options.indexPipe_ = Pipe;
        Service Reader(Base+"-config",Options);
        const auto Song = Reader.RequestBatch({{Path}},{{"tag.title"}}).first().get();
        QVERIFY2(Song.result_.state_ == ReadState::Hit,qPrintable(Song.result_.errorCode_));
        QCOMPARE(std::get<QString>(Song.result_.fields_.value("tag.title").value(0).value_),"HC synthetic");
        QCOMPARE(Reader.Stats().ipc_,quint64(I));
        if (!I) {
            const auto Other = Reader.RequestBatch({{Path}},{{"tag.comment"}}).first().get();
            QCOMPARE(Other.result_.state_,ReadState::Hit);
            QCOMPARE(Reader.Stats().ipc_,1u);
        }
        qInfo() << "generation test server/host calls" << I << Reader.Stats().ipc_;
    }
}

QTEST_GUILESS_MAIN(MetaCompositeTests)
