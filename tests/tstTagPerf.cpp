#include "stdafx.h"
#include "tstTagPerf.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "UniqueLibs/meta/metaService.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTest>
#include <psapi.h>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagPerfTests, "hc.TagPerfTests")

void TagPerfTests::bulk()
{
    // The interactive counterpart, tagPanelPerfUi, measures painting and input latency.
    using namespace hc::meta;
    QTemporaryDir Root;
    QVERIFY(Root.isValid());
    QFile Sample(QCoreApplication::applicationDirPath()+"/tag-data/core/sample.mp3");
    QVERIFY(Sample.open(QIODevice::ReadOnly));
    const auto Song = Sample.readAll();
    QVERIFY(!Song.isEmpty());
    QList<Request> Files;
    for (int I=0; I<10000; ++I) {
        QFile Out(Root.filePath(QString::number(I)+".mp3"));
        QVERIFY(Out.open(QIODevice::NewOnly|QIODevice::WriteOnly));
        QCOMPARE(Out.write(Song),Song.size());
        Files.append({Out.fileName()});
    }
    const auto Db = Root.filePath("meta/meta.db");
    const auto Wal = [&] { return QFileInfo(Db+"-wal").size()+QFileInfo(Db+"-wal2").size(); };
    for (const bool Warm : {false,true}) {
        auto Reader = std::make_unique<Service>(Root.path());
        qint64 MaxWal = 0;
        QElapsedTimer Clock;
        Clock.start();
        qint64 First = -1;
        for (int I=0; I<Files.size(); I+=256) {
            // Measure the complete per-user cache. A projection without an
            // index must read directly (covered by tstMetaComposite).
            const auto Tickets = Reader->RequestBatch(Files.mid(I,256));
            for (const auto& Ticket : Tickets) {
                const auto& Reply = Ticket.get();
                if (First<0) First = Clock.elapsed();
                QVERIFY2(Reply.result_.state_==ReadState::Hit,qPrintable(Reply.result_.errorCode_));
                QCOMPARE(Reply.cached_,Warm);
                QVERIFY(Reply.result_.fields_.contains("tag.title"));
            }
            MaxWal = qMax(MaxWal,Wal());
        }
        const auto Elapsed = Clock.elapsed();
        const auto Stats = Reader->Stats();
        QCOMPARE(Stats.hits_,Warm ? 10000 : 0);
        QCOMPARE(Stats.ipc_==0,Warm);
        QVERIFY(Stats.started_<=2);
        PROCESS_MEMORY_COUNTERS Memory{};
        QVERIFY(GetProcessMemoryInfo(GetCurrentProcess(),&Memory,sizeof Memory));
        const auto Before = QFileInfo(Db).size(), BeforeWal = Wal();
        Reader.reset();
        QVERIFY(Before>0);
        QCOMPARE(Wal(),0);
        qInfo() << "bulk warm/firstMs/totalMs/peakBytes/ipc/hosts/db/wal/sampledMaxWal/closedDb/closedWal"
            << Warm << First << Elapsed << Memory.PeakWorkingSetSize << Stats.ipc_ << Stats.started_
            << Before << BeforeWal << MaxWal << QFileInfo(Db).size() << Wal();
    }
}

QTEST_GUILESS_MAIN(TagPerfTests)
