#pragma once
/// 공통 라이브러리
#include "storage/read.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QElapsedTimer>

namespace hc::remote::test
{
    // Repeat one real page in memory to separate codec and location costs from transport.
    inline int listBenchmark(const Endpoint& E, const Location& At, const Location& Sample)
    {
        auto Reader = MakeReader(E);
        auto Item = Reader->Resolve(Sample, {}).get();
        CHECK(Item.HasValue());
        auto Stream = Reader->OpenRead(Item.Value().id_, {}).get();
        CHECK(Stream.HasValue() && Stream.Value()->Read(1, {}).get().HasValue());
        bool WithinTarget = true;
        for (bool Concurrent : {false, true}) {
            QList<qint64> Reads;
            QElapsedTimer Clock;
            Clock.start();
            auto Cursor = Reader->Enumerate(At, {}).get();
            CHECK(Cursor.HasValue());
            int Total = 0;
            qint64 First = 0;
            for (;;) {
                auto Page = Cursor.Value()->Next(256, {});
                if (Concurrent && Total && Reads.size() < 31 && Total % 3072 == 0) {
                    QElapsedTimer T;
                    T.start();
                    auto Bytes = Stream.Value()->Read(1, {}).get();
                    CHECK(Bytes.HasValue() && Bytes.Value().bytes_.size() == 1);
                    Reads.append(T.nsecsElapsed() / 1000);
                }
                auto Part = Page.get();
                CHECK(Part.HasValue());
                if (!Total) First = Clock.nsecsElapsed() / 1000;
                Total += int(Part.Value().entries_.size());
                if (Part.Value().end_) break;
            }
            auto Duration = Clock.elapsed();
            std::sort(Reads.begin(), Reads.end());
            qInfo() << "peer" << E.peer_ << "rows" << Total << "first us" << First << "total ms" << Duration
                    << "read samples" << Reads.size() << "median us" << Reads.value(Reads.size()/2);
            CHECK(Total == 100000 && (!Concurrent || Reads.size() == 31));
            if (!Concurrent && E.peer_ && Duration > 1500) WithinTarget = false;
        }
        auto Reply = E.Call("fs.list", {{1, Uri(At)}, {3, 256}}, {});
        CHECK(Reply.HasValue());
        auto Rows = Reply.Value().rows_;
        CHECK(Rows.size() == 256);
        QCborMap Fields{{1, "fs.list"}, {2, Rows}};
        Frame Event{Kind::Event, 1, 0, 1, Encode(Fields)};
        QElapsedTimer Timer;
        Timer.start();
        for (int I = 0; I < 100; ++I) CHECK(Encode(Fields) == Event.body_);
        auto EncodeTime = Timer.restart();
        for (int I = 0; I < 100; ++I) CHECK(Decode(Event.body_));
        auto DecodeTime = Timer.restart();
        for (int I = 0; I < 100; ++I) CHECK(Event.Fields().size() == 2);
        auto ParseTime = Timer.restart();
        for (int I = 0; I < 100; ++I)
            for (auto Row : std::as_const(Rows)) {
                auto M = Row.toMap();
                auto L = Child(At, M.value(1).toByteArray());
                CHECK(L && E.Snapshot(*L, M).HasValue());
            }
        qInfo() << "100 pages ms encode/decode/fields/child+snapshot" << EncodeTime << DecodeTime << ParseTime << Timer.elapsed();
        CHECK(WithinTarget);
        return 0;
    }
}