#include "stdafx.h"
#include "tstMetaJournal.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/document/sqlite/sqliteConnection.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/meta/journalStore.hpp"
#include "commonLibs/meta/metaStore.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcMetaJournalTests, "hc.tests.MetaJournal")

namespace {
    using namespace hc::meta;
    bool save(const QString& Name, QByteArray Bytes)
    {
        QFile File(Name);
        return File.open(QIODevice::WriteOnly) && File.write(Bytes) == Bytes.size();
    }
    FileKey inspect(const QString& Name, QByteArray& Hash)
    {
        auto Handle = CreateFileW(Name.toStdWString().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        auto Key = OpenedKey(Handle,Name);
        Hash = FileDigest(Handle);
        CloseHandle(Handle);
        return Key.value_or(FileKey{});
    }
    JournalEntry entry(const QString& Path, int Seq)
    {
        JournalEntry E;
        E.run_ = "test";
        E.seq_ = Seq;
        E.recovery_ = Path + ".hc-test.bak";
        E.copy_ = Path + ".copy";
        E.expires_ = QDateTime::currentSecsSinceEpoch() + 7*86400;
        save(Path,"old");
        E.edit_.expected_ = inspect(Path,E.beforeHash_);
        E.edit_.changes_ = {{"tag.title",Type::Text,{{QString("old")}},{{QString("new")}}},
            {"tag.rating",Type::Integer,{},{{qint64(0)}}}};
        return E;
    }
    bool publish(JournalStore& Db, JournalEntry& E)
    {
        if (!save(E.copy_,"new")) return false;
        E.after_ = inspect(E.copy_,E.afterHash_);
        E.after_.path_ = E.edit_.expected_.path_;
        return Db.Candidate(E) && ReplaceFileW(E.after_.path_.toStdWString().c_str(),E.copy_.toStdWString().c_str(),
            E.recovery_.toStdWString().c_str(),0,nullptr,nullptr);
    }
}

void MetaJournalTests::ruleRestart()
{
    QTemporaryDir Dir;
    const auto Path=Dir.filePath("journal.db");
    QByteArray Hash;
    QVERIFY(save(Dir.filePath("item"),"a"));
    auto Key=inspect(Dir.filePath("item"),Hash);
    {
        JournalStore Db(Path);
        QVERIFY(Db.BeginRule("run"));
        QVERIFY(!Db.BeginRule("run"));
        RuleRecord First{"run",1,1,"copy",Key.path_,{},Key};
        QVERIFY(Db.Record(First));
        QVERIFY(!Db.Record(First));
        First.after_=Key;
        QVERIFY(Db.Finish(First));
        QVERIFY(Db.Record({"run",2,1,"move",Key.path_,{},Key}));
    }
    JournalStore Restart(Path);
    auto Rows=Restart.Records("run");
    QVERIFY(Rows);
    QCOMPARE(Rows->size(),2);
    QCOMPARE(Rows->first().seq_,2);
    QCOMPARE(Rows->first().reason_,"rule-incomplete");
    QVERIFY(!Rows->first().after_.IsValid());
    QCOMPARE(Rows->last().after_,Key);
    Rows->last().undone_=true;
    QVERIFY(Restart.Finish(Rows->last()));
    QCOMPARE(Restart.Records("run")->size(),1);
}

void MetaJournalTests::recovery()
{
    QTemporaryDir Root;
    auto Path = Root.filePath("journal.db");
    auto A = entry(Root.filePath("a"),1), B = entry(Root.filePath("b"),2), C = entry(Root.filePath("c"),3);
    {
        JournalStore Db(Path);
        QVERIFY(Db.Ready());
        QVERIFY(A.edit_.expected_.fileId_!=B.edit_.expected_.fileId_);
        QVERIFY(Db.Prepare(A));
        QVERIFY(!Db.Prepare(A));
        QVERIFY(Db.Prepare(B));
        QVERIFY(publish(Db,B));
        QVERIFY(Db.Prepare(C));
        QVERIFY(save(C.edit_.expected_.path_,"outside"));
    }
    // A version-one journal has no per-change path/hash marker.
    {
        auto Legacy = hc::sqlite::Connection::Open(Path,{},nullptr);
        QVERIFY(Legacy && Legacy->Exec("ALTER TABLE change DROP COLUMN path_hash; PRAGMA user_version=1"));
    }
    JournalStore Db(Path);
    QVERIFY(Db.Reconcile());
    auto Entries = Db.Entries();
    QVERIFY(Entries && Entries->size()==3);
    QCOMPARE(Entries->at(2).phase_,Phase::Failed);
    QCOMPARE(Entries->at(1).phase_,Phase::Replaced);
    QCOMPARE(Entries->at(0).phase_,Phase::Prepared);
    QCOMPARE(Db.Inspect(Entries->at(0)),Evidence::External);
    QVERIFY(Db.Expire(INT64_MAX));
    QVERIFY(QFile::exists(B.recovery_));
}

void MetaJournalTests::reverse()
{
    QTemporaryDir Root;
    auto Path = Root.filePath("journal.db");
    {
        JournalStore Db(Path);
        for (int I=0; I<3; ++I) {
            auto E = entry(Root.filePath(QString::number(I)),I);
            QVERIFY(Db.Prepare(E));
            QVERIFY(!Db.Advance(E,Phase::Done));
            QVERIFY(publish(Db,E));
            E.after_ = inspect(E.after_.path_,E.afterHash_);
            QVERIFY(Db.Advance(E,Phase::Replaced));
            QVERIFY(Db.Advance(E,Phase::Verified));
            QVERIFY(Db.Advance(E,Phase::Done));
        }
    }
    SqliteMetaStore Cache(Root.filePath("meta.db"),"test");
    ReadResult Record;
    Record.state_ = ReadState::Hit;
    Record.key_.path_ = Root.filePath("0");
    Record.fields_["tag.title"] = {{QString("old")}};
    QVERIFY(Cache.Put(Record).HasValue());
    QVERIFY(Cache.Clear().HasValue());
    JournalStore Db(Path);
    QList<int> Order;
    QVERIFY(Db.Undo("test",[&](const auto& E) {
        Order.append(E.seq_);
        if (E.edit_.changes_.size()!=2 || std::get<qint64>(E.edit_.changes_[1].values_[0].value_) != 0) return false;
        return !!ReplaceFileW(E.after_.path_.toStdWString().c_str(), E.recovery_.toStdWString().c_str(),nullptr,0,nullptr,nullptr);
    }));
    QCOMPARE(Order, QList<int>({2,1,0}));
    QVERIFY(Db.Entries("test")->isEmpty());
}

void MetaJournalTests::unavailable()
{
    QTemporaryDir Root;
    auto Path = Root.filePath("journal.db");
    {
        JournalStore Db(Path);
        QVERIFY(Db.Ready());
        QVERIFY(!JournalStore(Path).Ready());
    }
    {
        auto Other = hc::sqlite::Connection::Open(Path,{},nullptr);
        QVERIFY(Other && Other->Exec("BEGIN IMMEDIATE"));
        QVERIFY(!JournalStore(Path).Ready());
        QVERIFY(Other->Exec("ROLLBACK; PRAGMA user_version=55"));
    }
    auto Bytes = [&] { QFile File(Path); return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray{}; };
    auto Before = Bytes();
    QVERIFY(!JournalStore(Path).Ready());
    QCOMPARE(Bytes(),Before);
    QVERIFY(save(Path,QByteArray(4096,'x')));
    QVERIFY(!JournalStore(Path).Ready());
    QCOMPARE(Bytes(),QByteArray(4096,'x'));
}

void MetaJournalTests::ranges()
{
    QTemporaryDir Root;
    auto Path = Root.filePath("journal.db");
    auto E = entry(Root.filePath("video"),1);
    E.recovery_.clear();
    E.after_ = E.edit_.expected_;
    E.ranges_ = {{0,"ol","ne"},{1,"l","e"}};
    E.afterHash_ = QCryptographicHash::hash("ned",QCryptographicHash::Sha256);
    JournalStore Db(Path);
    QVERIFY(!Db.Prepare(E));
    E.ranges_.removeLast();
    QVERIFY(Db.Prepare(E));
    QVERIFY(save(E.after_.path_,"nld"));
    QCOMPARE(Db.Inspect(E),Evidence::RecoverableRange);
    QVERIFY(Db.Reconcile());
    auto Rows = Db.Entries();
    QVERIFY(Rows && Rows->size()==1);
    QCOMPARE(Rows->first().ranges_.first().original_,QByteArray("ol"));
    QCOMPARE(Rows->first().phase_,Phase::Prepared);
    QVERIFY(save(E.after_.path_,"nl!"));
    QCOMPARE(Db.Inspect(E),Evidence::External);
}

QTEST_GUILESS_MAIN(MetaJournalTests)
