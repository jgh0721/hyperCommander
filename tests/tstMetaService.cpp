#include "stdafx.h"
#include "tstMetaService.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "UniqueLibs/meta/metaService.hpp"
#include "UniqueLibs/meta/tagHostPool.hpp"
#include "UniqueLibs/meta/tagFields.hpp"
#include "commonLibs/columns/columnQueryEngine.hpp"
#include "pluginHost/pipeChannel.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTest>
#include <QSemaphore>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcMetaServiceTests, "hc.MetaServiceTests")

using namespace hc;
using namespace hc::meta;

namespace {
    QString sample(const QString& Ext)
    {
        return QCoreApplication::applicationDirPath()+"/tag-data/core/sample."+Ext;
    }
}

void MetaServiceTests::reuse()
{
    QTemporaryDir Dir;
    auto Reader = Service::Shared(Dir.path());
    const Request Song{sample("mp3")}, Photo{sample("jpg")};
    const auto Tickets = Reader->RequestBatch({Song,Song,Photo});
    for (const auto& T : Tickets) {
        const auto& R = T.get();
        QVERIFY2(R.stored_,qPrintable(R.result_.errorCode_));
    }
    auto Stats = Reader->Stats();
    QCOMPARE(Stats.merged_,1);
    QCOMPARE(Stats.ipc_,1);
    for (const auto& T : Reader->RequestBatch({Photo,Song})) QVERIFY(T.get().cached_);
    QCOMPARE(Reader->Stats().ipc_,Stats.ipc_);
    columns::QueryEngine Engine([&](const QString& Name,const QString&,std::stop_token Stop) {
        return columns::ReadTagFields(Name,Dir.path(),Stop);
    });
    QElapsedTimer Time;
    Time.start();
    for (int I=0; I<1000; ++I) Engine.Read(Song.path_,"tag.title");
    const auto Ui = Time.nsecsElapsed()/1000;
    QTRY_COMPARE_WITH_TIMEOUT(Engine.Pending(),0,10000);
    QCOMPARE(Engine.Started(),1);
    QCOMPARE(Engine.Read(Song.path_,"tag.title").Raw().toString(),"HC synthetic");
    QCOMPARE(Reader->Stats().ipc_,Stats.ipc_);
    qInfo() << "UI us for 1000 requests" << Ui << "loads" << Engine.Started() << "merged" << Stats.merged_;
}

void MetaServiceTests::unsupported()
{
    QTemporaryDir Dir;
    const Request File{Dir.filePath("text.mp3")};
    QFile Data(File.path_);
    QVERIFY(Data.open(QIODevice::WriteOnly));
    Data.write("export function f() {}");
    Data.close();
    qint64 Now = QDateTime::currentSecsSinceEpoch();
    ServiceOptions Options;
    Options.store_.now_ = [&] { return Now; };
    {
        Service Reader(Dir.path(),Options);
        const auto First = Reader.RequestBatch({File}).first().get();
        QCOMPARE(First.result_.state_,ReadState::Unsupported);
        QVERIFY(First.stored_);
        QCOMPARE(Reader.Stats().ipc_,1);
    }
    Now += 8*86400;
    Service Reader(Dir.path(),Options);
    const auto Again = Reader.RequestBatch({File}).first().get();
    QVERIFY(Again.cached_);
    QCOMPARE(Again.result_.state_,ReadState::Unsupported);
    QCOMPARE(Reader.Stats().ipc_,0);
    QFile Song(sample("mp3"));
    QVERIFY(Song.open(QIODevice::ReadOnly));
    QVERIFY(Data.open(QIODevice::WriteOnly|QIODevice::Truncate));
    QCOMPARE(Data.write(Song.readAll()),Song.size());
    Data.close();
    const auto Changed = Reader.RequestBatch({File}).first().get();
    QCOMPARE(Changed.result_.state_,ReadState::Hit);
    QVERIFY(!Changed.cached_ && Changed.result_.fields_.contains("tag.title"));
    QCOMPARE(Reader.Stats().ipc_,1);
}

void MetaServiceTests::cancel()
{
    QTemporaryDir Dir;
    ServiceOptions Options;
    Options.hosts_ = 1;
    QSemaphore Enter, Resume;
    Options.started_ = [&](quint32) { Enter.release(); Resume.tryAcquire(1,5000); };
    Service Reader(Dir.path(),Options);
    const Request Song{sample("mp3")}, Photo{sample("jpg")};
    std::stop_source Tab;
    const auto First = Reader.RequestBatch({Song},{},Tab.get_token(),9);
    QVERIFY(Enter.tryAcquire(1,10000));
    const auto Other = Reader.RequestBatch({Song},{{"tag.title"}},{},10);
    const auto Excess = Reader.RequestBatch(QList<Request>(Service::MaxPending,Photo),{},Tab.get_token());
    QCOMPARE(Reader.Stats().pending_,Service::MaxPending);
    QCOMPARE(Excess.last().get().result_.errorCode_,"tag-budget");
    Tab.request_stop();
    Resume.release();
    QCOMPARE(First.first().get().result_.errorCode_,error::Cancelled);
    const auto& Result = Other.first().get().result_;
    QCOMPARE(Result.generation_,10);
    QCOMPARE(Result.fields_.size(),1);
    QVERIFY(Result.fields_.contains("tag.title"));
    QCOMPARE(Excess.first().get().result_.errorCode_,error::Cancelled);
    QCOMPARE(Reader.Stats().ipc_,1);
    auto Stale = Song;
    Stale.revision_ = Revision{0,0,0};
    QCOMPARE(Reader.RequestBatch({Stale}).first().get().result_.state_,ReadState::Stale);
    QCOMPARE(Reader.RequestBatch({Photo}).first().get().result_.state_,ReadState::Hit);
    QCOMPARE(Reader.Stats().started_,1);
    QTemporaryDir OtherConfig;
    Service Replaced(OtherConfig.path(),Options);
    auto Old = Replaced.RequestBatch({Song});
    QVERIFY(Enter.tryAcquire(1,10000));
    Replaced.Invalidate();
    Resume.release();
    QCOMPARE(Old.first().get().result_.errorCode_,error::Cancelled);
    QVERIFY(!Replaced.RequestBatch({Song}).first().get().cached_);
}

void MetaServiceTests::quarantine()
{
    QTemporaryDir Dir;
    qint64 Now = QDateTime::currentSecsSinceEpoch();
    ServiceOptions Options;
    Options.hosts_ = 1;
    Options.store_.now_ = [&] { return Now; };
    plugins::WinHandle Process;
    bool Kill = false;
    Options.started_ = [&](quint32 Id) { Process.Reset(OpenProcess(PROCESS_TERMINATE,FALSE,Id)); };
    Options.progress_ = [&](quint64 N) {
        if (N==1 && Kill && Process.Valid() && TerminateProcess(Process.Get(),123)) Kill = false;
    };
    const Request Bad{Dir.filePath("fault.mp3")};
    QFile Input(sample("mp3"));
    QVERIFY(Input.open(QIODevice::ReadOnly));
    QByteArray Body;
    const auto Size = [](int N) {
        QByteArray Out;
        for (int Shift : {21,14,7,0}) Out += char((N>>Shift)&127);
        return Out;
    };
    for (int I=0; I<300; ++I) {
        const auto V = '\3'+QByteArray::number(I)+'\0'+QByteArray(4097,'x');
        Body += "TXXX"+Size(V.size())+QByteArray(2,0)+V;
    }
    auto Data = Input.readAll();
    QFile Output(Bad.path_);
    QVERIFY(Output.open(QIODevice::WriteOnly));
    QVERIFY(Output.write(QByteArray("ID3\x04\0\0",6)+Size(Body.size())+Body+Data.mid(10+uchar(Data[9])))>0);
    Output.close();
    Service Reader(Dir.path(),Options);
    for (int I=0; I<2; ++I) {
        const Request Good{Dir.filePath(QString::number(I)+".jpg")};
        QVERIFY(QFile::copy(sample("jpg"),Good.path_));
        Kill = true;
        auto Batch = Reader.RequestBatch({Bad,Good});
        QCOMPARE(Batch.first().get().result_.errorCode_,error::Crash);
        QVERIFY(!Kill);
        QCOMPARE(Batch.last().get().result_.state_,ReadState::Hit);
    }
    const auto Held = Reader.Stats().ipc_;
    Now += 7*86400-1;
    QVERIFY(Reader.RequestBatch({Bad}).first().get().cached_);
    QCOMPARE(Reader.Stats().ipc_,Held);
    ++Now;
    QCOMPARE(Reader.RequestBatch({Bad}).first().get().result_.state_,ReadState::Hit);
    TagHostPool Pool(Options.store_);
    FileKey K;
    K.path_ = Bad.path_;
    QVERIFY(Pool.Allowed(K,true));
    QVERIFY(!Pool.Allowed(K,true));
    QVERIFY(!Pool.Allowed(K));
    ++K.rev_.mtime_;
    QVERIFY(Pool.Allowed(K));
    for (int I=0; I<4; ++I) Pool.RecordDeath();
    Now += 59;
    QVERIFY(!Pool.Allowed(K));
    ++Now;
    QVERIFY(Pool.Allowed(K));
}

QTEST_GUILESS_MAIN(MetaServiceTests)
