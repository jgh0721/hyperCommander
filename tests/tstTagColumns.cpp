#include "stdafx.h"
#include "tstTagColumns.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "UniqueLibs/meta/metaService.hpp"
#include "UniqueLibs/meta/tagFields.hpp"
#include "UniqueLibs/columnAutoSelection.hpp"
#include "UniqueLibs/document/sqlite/sqliteConnection.hpp"
#include "commonLibs/columns/sortPolicy.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/builtin/builtinTag.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTest>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagColumnsTests, "hc.TagColumnsTests")


using namespace hc;
using namespace hc::columns;

void TagColumnsTests::catalog()
{
    const auto Fields = TagFields();
    for (const auto& Field : Fields) {
        QCOMPARE(Field.provider_,ProviderKind::Tag);
        QCOMPARE(CostOf(Field),ConditionCost::Plugin);
        QCOMPARE(QueryFamily(Field.id_),"tag");
        QVERIFY(!QueriesFolders(Field.id_));
        QVERIFY(!NetworkFieldAllowed("builtIn",true,Field.id_));
        QVERIFY(NetworkFieldAllowed("all",true,Field.id_));
        if (Field.id_=="tag.year" || Field.id_=="tag.rating") QCOMPARE(InitialOrder({},Field),Qt::DescendingOrder);
    }
    for (const auto& F : tag::Schema) QVERIFY(IsTagField(QString::fromUtf8(F.id_.data(),F.id_.size())));
    QVERIFY(!IsFieldId("tag.raw.mp4._c2_a9ART"));
    QVERIFY(!IsFieldId("tag.raw.exif.Photo"));
    QVERIFY(IsFieldId("tag.raw.mp4._C2_A9ART"));
    QJsonObject Columns;
    QVERIFY(MigrateAudioColumnSet(Columns));
    QVERIFY(!MigrateAudioColumnSet(Columns));
    const auto Rule = Columns[AutoSelectionKey].toObject()["rules"].toArray().last().toObject();
    QCOMPARE(Rule["percent"].toInt(),60);
    QVERIFY(!Rule["enabled"].toBool());
    auto Profile = DecodeProfile(Columns["ColumnsV2/Profiles"].toObject()[Rule["profile"].toString()].toObject());
    QVERIFY(Profile && IsSupportedProfile(*Profile));
    Profile->columns_[1].fieldId_ = "tag.raw.id3v2.TPE1";
    const auto Stored = EncodeProfile(*Profile);
    ValueCache::Shared().Clear();
    auto Again = DecodeProfile(Stored);
    QVERIFY(Again && IsSupportedProfile(*Again));
    FieldCondition Lacks;
    QVERIFY(CompileFieldCondition({{"field","tag.rating"},{"valueType","integer"},{"op","notExists"}},Lacks).isEmpty());
    for (const auto State : {ValueState::Error,ValueState::Denied,ValueState::Unsupported})
        QCOMPARE(EvaluateFieldCondition(Lacks,CellValue::Missing(State),0),Truth::False);
    QCOMPARE(EvaluateFieldCondition(Lacks,CellValue::Missing(ValueState::Pending),0),Truth::Unknown);
    QCOMPARE(EvaluateFieldCondition(Lacks,CellValue::Missing(ValueState::Empty),0),Truth::True);
    QCOMPARE(EvaluateFieldCondition(Lacks,CellValue::Ready(qint64(0)),0),Truth::False);
}

void TagColumnsTests::mixed()
{
    const QString Wdx = "wdx.0123456789abcdef0123456789abcdef.0.0";
    QueryEngine Engine([&](const QString&,const QString& Family,std::stop_token) {
        if (Family==Wdx) return FieldValues{{Wdx,CellValue::Ready(qint64(42))}};
        meta::ReadResult R;
        R.state_ = meta::ReadState::Hit;
        R.fields_["tag.artist"] = {{QString("B")},{QString("A")}};
        R.fields_["tag.year"] = {{qint64(2026)}};
        return TagCells(R);
    });
    Engine.PrimeTags("song.mp3",{},{{"tag.year",CellValue::Ready(qint64(2026))}});
    QCOMPARE(Engine.Read("song.mp3","tag.year").Raw().toInt(),2026);
    QCOMPARE(Engine.Started(),0);
    QCOMPARE(Engine.Read("song.mp3","tag.artist").State(),ValueState::Pending);
    Engine.Read("song.mp3",Wdx);
    QTRY_COMPARE(Engine.Pending(),0);
    QCOMPARE(Engine.Read("song.mp3","tag.artist").Raw().toString(),"B; A");
    QCOMPARE(Engine.Read("song.mp3","tag.rating").State(),ValueState::Empty);
    QCOMPARE(Engine.Read("song.mp3",Wdx).Raw().toInt(),42);
    QCOMPARE(Engine.Started(),2);
    QSemaphore Release,Started;
    std::atomic_int Max = 0;
    Engine.SetTagLoader([&](const QStringList& Paths,const QStringList&,std::stop_token) {
        int Size = Max.load();
        while (Size < Paths.size() && !Max.compare_exchange_weak(Size,int(Paths.size()))) {}
        Started.release();
        Release.tryAcquire(1,3000);
        QList<FieldValues> Results;
        for (const auto& Path : Paths) Results.append(FieldValues{{"tag.title",CellValue::Ready(Path)}});
        return Results;
    });
    for (int I=0; I<1024; ++I) Engine.Read(QString::number(I),"tag.title");
    QVERIFY(Started.tryAcquire(1,3000));
    Release.release(1024);
    QTRY_COMPARE_WITH_TIMEOUT(Engine.Pending(),0,10000);
    QCOMPARE(Max.load(),meta::limits::Files);
    for (int I=0; I<1024; ++I)
        QCOMPARE(Engine.Read(QString::number(I),"tag.title").Raw().toString(),QString::number(I));
}

void TagColumnsTests::snapshot()
{
    QTemporaryDir Dir;
    const auto Package = tag::BuiltinTagOptions();
    QVERIFY(Package);
    const auto Database = Dir.filePath("meta/meta.db");
    meta::SqliteMetaStore Store(Database,QString::fromStdString(Package->approval_.reviewed_.sha256_));
    meta::ReadResult Seed;
    Seed.state_ = meta::ReadState::Hit;
    Seed.key_.path_ = "C:/music/1.mp3";
    Seed.key_.rev_ = {77,116444736000010000LL,99};
    Seed.fields_["tag.year"] = {{qint64(2026)}};
    Seed.fields_["tag.raw.id3v2.TPE1"] = {{QString("A")}};
    QVERIFY(Store.Put(Seed).HasValue());
    {
        const auto Db = sqlite::Connection::Open(Database,{},nullptr);
        QVERIFY(Db);
        QString Error;
        QVERIFY2(Db->Exec(R"sql(
            BEGIN;
            WITH RECURSIVE n(i) AS (SELECT 2 UNION ALL SELECT i+1 FROM n WHERE i<100000)
            INSERT INTO file(id,vol,id_src,size,mtime,ctime,state,sidecar_rev,provset,truncated)
            SELECT i,vol,id_src,size,mtime,ctime,state,sidecar_rev,provset,truncated FROM n JOIN file ON file.id=1;
            INSERT INTO path(file,dir,name) SELECT id,'C:/music',id||'.mp3' FROM file WHERE id>1;
            INSERT INTO prov SELECT f.id,p.provider,p.version,p.read_at FROM file f JOIN prov p ON p.file=1 WHERE f.id>1;
            INSERT INTO value(file,field,ord,json) SELECT f.id,v.field,v.ord,v.json FROM file f JOIN value v ON v.file=1 WHERE f.id>1;
            COMMIT;
        )sql",&Error),qPrintable(Error));
    }
    meta::Service Reader(Dir.path());
    QVERIFY(Reader.RawFields().contains("tag.raw.id3v2.TPE1"));
    QVector<ISortSnapshotSource::Entry> Entries;
    for (int I=1; I<=100000; ++I) Entries.append({QString::number(I)+".mp3",{77,1}});
    for (int Missing : {0,10000}) {
        if (Missing) for (int I=0; I<100000; I+=10) ++Entries[I].revision_.size_;
        QElapsedTimer Timer;
        Timer.start();
        // Synthetic rows have no corresponding readable files. Measure the
        // SQL projection here. tstMetaComposite exercises Build on real files.
        const QStringList Fields{"tag.year","tag.rating","tag.raw.id3v2.TPE1"};
        ISortSnapshotSource::Result Result;
        Store.ScanFolder("C:/music",Fields,{},[&](const meta::ReadResult& Row) {
            const int I = QFileInfo(Row.key_.path_).baseName().toInt()-1;
            if (I >= 0 && I < Entries.size() && Entries[I].revision_.size_ == Row.key_.rev_.size_)
                Result.values_.insert(I,TagCells(Row,Fields));
            else Result.misses_.append(I);
        });
        qInfo() << "snapshot rows/hits/misses/ms" << Entries.size() << Result.values_.size() << Result.misses_.size() << Timer.elapsed();
        QCOMPARE(Result.values_.size(),100000-Missing);
        QCOMPARE(Result.misses_.size(),Missing);
        QCOMPARE(Result.values_[1]["tag.year"].Raw().toInt(),2026);
        QCOMPARE(Result.values_[1]["tag.rating"].State(),ValueState::Empty);
        QCOMPARE(Result.values_[1]["tag.raw.id3v2.TPE1"].Raw().toString(),"A");
        QCOMPARE(Reader.Stats().ipc_,0);
    }
}

QTEST_GUILESS_MAIN(TagColumnsTests)
