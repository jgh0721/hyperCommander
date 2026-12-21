#include "stdafx.h"
#include "searchFixture.hpp"

/// 모듈
#include "core/resultCache.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <psapi.h>

using namespace hc;
using namespace hc::search;

void SearchTests::pages_data()
{
    QTest::addColumn<int>("size");
    for (const int N : {0,1,999,1000,1001}) QTest::newRow(qPrintable(QString::number(N))) << N;
}

void SearchTests::pages()
{
    QFETCH(int, size);
    ResultCache Cache;
    Cache.Start();
    while (auto Request = Cache.Next()) {
        QCOMPARE(Request->limit_, 1000);
        QCOMPARE(Request->offset_, Cache.Received());
        const auto Count = std::min(1000, size - int(Request->offset_));
        index::SearchPage Page{quint64(size), {}, 42};
        for (int I = 0; I < Count; ++I) Page.rows_.append({I % 2 ? "D:/a" : "C:/a",0,0,0});
        QVERIFY(Cache.Append(*Request, Page));
    }
    QVERIFY(Cache.Complete());
    QCOMPARE(Cache.Rows().size(), size);
    QCOMPARE(Cache.Total(), size);
}

void SearchTests::cursor()
{
    ResultCache Cache;
    const index::SearchRow A{"D:/a",1,0,0}, B{"C:/a",2,0,0};
    const auto Generation = Cache.Start(index::SortColumn::Size, true, [](const auto& R) { return R.size_ > 1; });
    const auto First = *Cache.Next();
    QVERIFY(Cache.Append(First, {1, {A}, 7, true}));
    QVERIFY(Cache.Rows().isEmpty());
    QCOMPARE(Cache.Total(), 0);
    QCOMPARE(Cache.Next()->offset_, 1);
    QVERIFY(Cache.Append(*Cache.Next(), {5, {B}, 7, true}));
    QVERIFY(Cache.Approximate());
    QVERIFY(Cache.Append(*Cache.Next(), {2, {}, 7}));
    QVERIFY(Cache.Complete());
    QCOMPARE(Cache.Total(), 1);
    Cache.MarkStale(Generation);
    QVERIFY(Cache.Stale());
    Cache.Sort(index::SortColumn::Name, false);
    QCOMPARE(Cache.Received(), 0);
    QVERIFY(!Cache.Stale());
    QVERIFY(!Cache.Append(First, {1, {A}, 7}));
    QCOMPARE(Cache.Status(), ResultCache::State::Receiving);
    const auto Pending = *Cache.Next();
    Cache.Cancel();
    QVERIFY(!Cache.Append(Pending, {1, {A}, 7}));
    QVERIFY(Cache.Rows().isEmpty());
    for (const auto& Bad : QList<index::SearchPage>{{3,{B},9},{2,{B},8},{2,{B},9,true},{2,{},9}}) {
        Cache.Start();
        QVERIFY(Cache.Append(*Cache.Next(), {2,{A},9}));
        QVERIFY(!Cache.Append(*Cache.Next(), Bad));
        QCOMPARE(Cache.Status(), ResultCache::State::Failed);
        QCOMPARE(Cache.Rows().size(), 1);
    }
    Cache.Start();
    const auto Old = *Cache.Next();
    QVERIFY(Cache.Append(Old, {2,{A},3}));
    QVERIFY(!Cache.Append(Old, {2,{B},3}));
    Cache.Start(index::SortColumn::Path, false, {}, 1);
    QVERIFY(!Cache.Append(*Cache.Next(), {2,{A,B},3}));
    Cache.Start();
    QVERIFY(Cache.Append(*Cache.Next(), {1001,{A},9}));
    QCOMPARE(Cache.Next()->offset_, 1);
    Cache.Sort(index::SortColumn::Modified, true);
    QCOMPARE(Cache.Next()->offset_, 0);
    QVERIFY(Cache.Descending());
    QCOMPARE(Cache.Column(), index::SortColumn::Modified);
}

void SearchTests::facets()
{
    const auto Boundary = FacetCounter(DefaultFacets()).Count({{"C:/end", 128ull << 20, 0, 0}}, true);
    QCOMPARE(Boundary.Display("size", ">=128mb"), "1");
    QCOMPARE(Boundary.Display("size", "16mb..128mb"), "1");
    const auto In = Example({});
    FacetCounter Counter(In.facets_);
    const QList<index::SearchRow> Rows{{"C:/a.pdf",1024,0,2},{"D:/b.jpg",20480,0,0},
        {"C:/c.png",0,0,0},{"C:/f",0,0,16},{"E:/a.txt",100,0,0}};
    Counter.Toggle("kind","doc");
    Counter.Toggle("kind","img");
    Counter.Toggle("vol","C:");
    auto C = Counter.Count(Rows, false);
    QCOMPARE(C.rows_, QList<qsizetype>({0,2}));
    QCOMPARE(C.Display("kind","dir"), "1+");
    QCOMPARE(C.Display("size","<10kb"), "2+");
    QCOMPARE(C.Display("vol","D:"), "1+");
    QCOMPARE(C.Display("vol","E:"), "1+");
    Counter.Toggle("attr","h");
    C = Counter.Count(Rows, true);
    QCOMPARE(C.Display("kind","img"), "0");
    QCOMPARE(C.Display("attr","h"), "1");
    QCOMPARE(C.rows_.size(), 1);
    Counter.Toggle("date","today");
    Counter.Toggle("date","thisyear");
    QCOMPARE(Counter.Selected().value("date").size(), 1);
    Counter.Toggle("date","thisyear");
    QVERIFY(!Counter.Selected().contains("date"));
    Counter.Toggle("size","10kb..1mb");
    C = Counter.Count(Rows, true);
    QVERIFY(C.rows_.isEmpty());
    QCOMPARE(C.Display("size","<10kb"), "1");
}

void SearchTests::scale()
{
    const auto Memory = [] {
        PROCESS_MEMORY_COUNTERS_EX M{};
        if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&M), sizeof(M))) return qint64(-1);
        return qint64(M.PrivateUsage);
    };
    const auto Before = Memory();
    QVERIFY(Before > 0);
    QElapsedTimer Clock;
    Clock.start();
    ResultCache Cache;
    Cache.Start();
    for (int I = 0; I < 100; ++I) {
        index::SearchPage Page{100000, {}, 3};
        for (int J = 0; J < 1000; ++J)
            Page.rows_.append({QString("D:/Projects/검색/결과_%1.pdf").arg(I * 1000 + J), quint64(J), 0, 0});
        QVERIFY(Cache.Append(*Cache.Next(), Page));
    }
    const auto AppendMs = Clock.nsecsElapsed() / 1e6;
    const auto Cached = Memory();
    Clock.restart();
    FacetCounter Counter(DefaultFacets({{"C:","C"},{"D:","D"},{"E:","E"}}));
    Counter.Toggle("vol","D:");
    Counter.Toggle("kind","doc");
    const auto C = Counter.Count(Cache.Rows(), true);
    const auto CountMs = Clock.nsecsElapsed() / 1e6;
    const auto End = Memory();
    QCOMPARE(C.rows_.size(), 100000);
    QCOMPARE(C.Display("kind","doc"), "100000");
    qInfo() << "100000 rows ms(cache,count)" << AppendMs << CountMs
            << "private bytes(before,cache,count)" << Before << Cached << End;
}
