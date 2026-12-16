#include "stdafx.h"
#include "tstMetaStore.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/meta/metaStore.hpp"
#include "UniqueLibs/document/sqlite/sqliteConnection.hpp"
#include "UniqueLibs/document/sqlite/sqliteApi.hpp"
/// 외부 라이브러리
#include <QTest>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcMetaStoreTests, "hc.tests.MetaStore")

namespace {
    using namespace hc;
    using namespace hc::meta;
    using sqlite::Connection;

    ReadResult record(QString Name, bool Stable = false)
    {
        ReadResult R;
        R.state_ = ReadState::Hit;
        R.key_.path_ = "C:/music/"+Name;
        R.key_.rev_ = {99,100,101};
        if (Stable) {
            R.key_.volumeSerial_ = 999;
            R.key_.fileId_ = QByteArray(16,7);
            R.key_.idSource_ = IdSource::Ntfs128;
        }
        R.fields_["tag.title"] = {{Name}};
        R.fields_["tag.artist"] = {{QString("B")},{QString("A")}};
        R.fields_["tag.rating"] = {{qint64(0)}};
        return R;
    }

    QString scalar(const QString& Path, const QString& Sql)
    {
        const auto Db = Connection::Open(Path,{},nullptr);
        if (!Db) return {};
        sqlite::Statement S(*Db,Sql);
        return S.Step() == SQLITE_ROW ? S.Value(0).toString() : QString();
    }
}

void MetaStoreTests::checkpoint()
{
    QTemporaryDir Dir;
    const auto Path = Dir.filePath("meta.db");
    SqliteMetaStore Store(Path,"v");
    QVERIFY(Store.Put(record("first")).HasValue());
    const auto Mode = scalar(Path,"PRAGMA journal_mode");
    const auto Wal = [&] { return QFileInfo(Path+"-wal").size()+QFileInfo(Path+"-wal2").size(); };
    // Hold an idle connection so closing each store writer cannot checkpoint
    // the last connection. Reuse one row to keep the main database tiny.
    auto Keep = Connection::Open(Path,{},nullptr);
    QVERIFY(Keep && Keep->Exec("SELECT count(*) FROM file"));
    qint64 Max = 0;
    for (int I=0; I<1350; ++I) {
        auto R = record("first");
        R.fields_["tag.title"] = {{QString(4000, QChar('a'+I%26))}};
        QVERIFY(Store.Put(R).HasValue());
        Max = qMax(Max,Wal());
    }
    qInfo() << "checkpoint mode/maxWal/lastWal/db" << Mode << Max << Wal() << QFileInfo(Path).size();
    QVERIFY(Max>=16*1024*1024);
    QVERIFY(Max<36*1024*1024);
    Keep.reset();
    QCOMPARE(Wal(),0);
}

void MetaStoreTests::identity()
{
    QTemporaryDir Dir;
    const auto Path = Dir.filePath("meta.db");
    SqliteMetaStore Store(Path,"v1");
    const auto A = record("a"), B = record("b");
    auto C = record("c",true), D = record("d",true);
    D.key_.volumeSerial_++;
    C.key_.sidecarRev_ = Revision{2,3,4};
    for (const auto& R : {A,B,C,D}) {
        const auto Status = Store.Put(R);
        QVERIFY2(Status.HasValue(),Status.HasValue() ? "" : Status.Failure().code_.c_str());
    }
    QCOMPARE(Store.ReadFolder("C:/music").size(),4);
    QCOMPARE(Store.ReadBatch({B.key_,A.key_,C.key_,D.key_}),(QList<ReadResult>{B,A,C,D}));
    QCOMPARE(scalar(Path,"SELECT count(*) FROM file WHERE fid IS NULL"),"2");
    auto Alias = C;
    Alias.key_.path_ = "C:/music/alias";
    QVERIFY(Store.Put(Alias).HasValue());
    QCOMPARE(Store.ReadFolder("C:/music").size(),5);
    QCOMPARE(scalar(Path,"SELECT count(*) FROM file"),"4");
    Alias.key_.sidecarRev_.reset();
    QCOMPARE(Store.ReadBatch({Alias.key_}).first().state_,ReadState::Stale);
    QCOMPARE(SqliteMetaStore(Path,"v2").ReadBatch({A.key_}).first().state_,ReadState::Stale);
    auto New = A.key_;
    New.path_ += "new";
    QVERIFY(Store.Move(A.key_,New).HasValue());
    QCOMPARE(Store.ReadBatch({New,A.key_}).last().state_,ReadState::Miss);
    QCOMPARE(Store.ReadBatch({New}).first().fields_,A.fields_);
    QVERIFY(Store.Invalidate(New).HasValue());
    QCOMPARE(Store.ReadBatch({New}).first().state_,ReadState::Miss);
    auto Unc = A;
    Unc.key_.path_ = "//Server/Share/name";
    QVERIFY(Store.Put(Unc).HasValue());
    Unc.key_.path_ = "//server/share/name";
    QCOMPARE(Store.ReadBatch({Unc.key_}).first().state_,ReadState::Hit);
    auto Video = record("a.mp4");
    Video.fields_["tag.raw.mp4._C2_A9nam"] = {{QString("title")}};
    QVERIFY(Store.Put(Video).HasValue());
    QCOMPARE(Store.ReadBatch({Video.key_},{.raw_=true}).first(),Video);
    const auto Db = Connection::Open(Path,{},nullptr);
    QVERIFY(Db && Db->Exec("UPDATE prov SET version=2 WHERE provider='videoMediaInfo'"));
    QCOMPARE(Store.ReadBatch({Video.key_}).first().state_,ReadState::Stale);
    QCOMPARE(Store.ReadBatch({B.key_}).first().state_,ReadState::Hit);
    auto Long = record("long.mp3");
    Long.fields_["tag.raw.id3v2." + QString(200,'x')] = {{QString("too long")}};
    QVERIFY(Store.Put(Long).HasValue());
    const auto Short = Store.ReadBatch({Long.key_},{.raw_=true}).first();
    QVERIFY(Short.truncated_);
    QCOMPARE(Short.fields_.size(),3);
    QVERIFY(Db->Exec("WITH RECURSIVE keys(n) AS (VALUES(1) UNION ALL SELECT n+1 FROM keys WHERE n<20000) "
        "INSERT OR IGNORE INTO field(key,type) SELECT 'tag.raw.vorbis.K'||n,0 FROM keys"));
    Long.fields_["tag.raw.id3v2.NEW"] = {{QString("too many")}};
    QVERIFY(Store.Put(Long).HasValue());
    QCOMPARE(scalar(Path,"SELECT count(*) FROM field WHERE key='tag.raw.id3v2.NEW'"),"0");
}

void MetaStoreTests::parallel()
{
    QTemporaryDir Dir;
    const auto Path = Dir.filePath("meta.db");
    SqliteMetaStore A(Path,"v"), B(Path,"v");
    QVERIFY(A.Put(record("base")).HasValue());
    const auto Mode = scalar(Path,"PRAGMA journal_mode");
    qInfo() << "journal" << Mode;
    QVERIFY(Mode == "wal" || Mode == "wal2");
    const auto Db = Connection::Open(Path,{},nullptr);
    QVERIFY(Db && Db->Exec("BEGIN; SELECT * FROM file"));
    const auto Write = [](SqliteMetaStore& Store,QString Prefix) {
        for (int I=0; I<12; ++I) if (!Store.Put(record(Prefix+QString::number(I))).HasValue()) return false;
        return true;
    };
    auto Other = std::async(std::launch::async,Write,std::ref(A),"a");
    QVERIFY(Write(B,"b"));
    QVERIFY(Other.get());
    QVERIFY(Db->Exec("ROLLBACK"));
    QCOMPARE(A.ReadFolder("C:/music").size(),25);
    QVERIFY(Db->Exec("BEGIN IMMEDIATE"));
    QVERIFY(!SqliteMetaStore(Path,"v",{.busyMs_=20}).Put(record("locked")).HasValue());
    QVERIFY(Db->Exec("ROLLBACK"));
    QCOMPARE(A.ReadFolder("C:/music").size(),25);
    QVERIFY(QDir(Dir.path()).entryList({"*.corrupt-*"}).isEmpty());
}

void MetaStoreTests::failures()
{
    QTemporaryDir Dir;
    const auto Path = Dir.filePath("meta.db");
    const auto R = record("a");
    const auto Unc = "//localhost/" + Path.left(1) + "$" + Path.mid(2);
    qInfo() << "SMB accessible" << QFileInfo(QFileInfo(Unc).path()).isDir();
    const auto Remote = SqliteMetaStore(Unc,"v").Put(R);
    QVERIFY(!Remote.HasValue());
    QCOMPARE(Remote.Failure().code_,std::string("tag-cache-remote"));
    QVERIFY(!QFileInfo::exists(Path));
    QVERIFY(!SqliteMetaStore(Dir.filePath("journal.db"),"v").Put(R).HasValue());
    const auto Full = SqliteMetaStore(Path,"v",{.wal2_=false,.capacity_=4096}).Put(R);
    QVERIFY(!Full.HasValue());
    qInfo() << "quota" << Full.Failure().code_.c_str();
    QVERIFY(Full.Failure().code_.find("full") != std::string::npos);
    SqliteMetaStore Store(Path,"v",{.wal2_=false});
    QVERIFY(Store.Put(R).HasValue());
    QCOMPARE(scalar(Path,"PRAGMA journal_mode"),"wal");
    const auto Name = QDir::toNativeSeparators(Path).toStdWString();
    QVERIFY(SetFileAttributesW(Name.c_str(),FILE_ATTRIBUTE_READONLY));
    const auto ReadOnly = Store.Put(R);
    QVERIFY(SetFileAttributesW(Name.c_str(),FILE_ATTRIBUTE_NORMAL));
    QVERIFY(!ReadOnly.HasValue());
    auto Db = Connection::Open(Path,{},nullptr);
    QVERIFY(Db && Db->Exec("PRAGMA user_version=2"));
    Db.reset();
    const auto Newer = Store.Put(R);
    QVERIFY(!Newer.HasValue());
    QCOMPARE(Newer.Failure().code_,std::string("tag-cache-version"));
    QCOMPARE(scalar(Path,"PRAGMA user_version"),"2");
    QVERIFY(QDir(Dir.path()).entryList({"*.corrupt-*"}).isEmpty());
}

void MetaStoreTests::quarantine()
{
    QTemporaryDir Dir;
    const auto Path = Dir.filePath("meta.db");
    const auto R = record("a");
    SqliteMetaStore Store(Path,"v",{.wal2_=false});
    QFile File(Path);
    QVERIFY(File.open(QIODevice::WriteOnly));
    File.write(QByteArray(500,'?'));
    File.close();
    QVERIFY(!Store.Put(R).HasValue());
    QCOMPARE(File.size(),500);
    QVERIFY(File.remove());
    QVERIFY(Store.Put(R).HasValue());
    QVERIFY(File.open(QIODevice::ReadWrite));
    QVERIFY(File.seek(18));
    QCOMPARE(File.write("\x04\x04",2),2);
    File.close();
    QVERIFY(!Store.Put(R).HasValue());
    QVERIFY(QDir(Dir.path()).entryList({"*.corrupt-*"}).isEmpty());
    QVERIFY(File.remove());
    QVERIFY(Store.Put(R).HasValue());
    QVERIFY(File.open(QIODevice::ReadWrite));
    QVERIFY(File.seek(100));
    QCOMPARE(File.write("!",1),1);
    File.close();
    QVERIFY(File.open(QIODevice::ReadOnly));
    QVERIFY(!Store.Put(R).HasValue());
    File.close();
    QVERIFY(QDir(Dir.path()).entryList({"*.corrupt-*"}).isEmpty());
    const auto Reset = Store.Put(R);
    QVERIFY2(Reset.HasValue(),Reset.HasValue() ? "" : Reset.Failure().code_.c_str());
    QCOMPARE(QDir(Dir.path()).entryList({"*.corrupt-*"}).size(),1);
    QCOMPARE(Store.ReadBatch({R.key_}).first(),R);
}

void MetaStoreTests::retention()
{
    QTemporaryDir Dir;
    const auto Path = Dir.filePath("meta.db");
    SqliteMetaStore Store(Path,"v");
    auto R = record("a"), Denied = record("b");
    Denied.state_ = ReadState::Denied;
    Denied.fields_.clear();
    QVERIFY(Store.Put(R).HasValue() && Store.Put(Denied).HasValue());
    QVERIFY(Store.PutThumbnail(R.key_,0,0,QByteArray(32,'a'),64,64,"image/png","test").HasValue());
    QVERIFY(!SqliteMetaStore(Path,"v",{.thumbnails_=false}).PutThumbnail(R.key_,0,0,QByteArray(32,'b'),64,64,"image/png","t").HasValue());
    QVERIFY(Store.MarkMissing(R.key_).HasValue() && Store.MarkMissing(Denied.key_).HasValue());
    QVERIFY(Store.Maintain(QDateTime::currentSecsSinceEpoch()+31LL*86400).HasValue());
    QCOMPARE(Store.ReadBatch({R.key_}).first().state_,ReadState::Miss);
    QCOMPARE(Store.ReadBatch({Denied.key_}).first().state_,ReadState::Denied);
    QCOMPARE(scalar(Path,"SELECT count(*) FROM art"),"0");
    QVERIFY(Store.Maintain(QDateTime::currentSecsSinceEpoch()+91LL*86400).HasValue());
    QCOMPARE(Store.ReadFolder("C:/music").size(),0);
}

void MetaStoreTests::localRetention()
{
    QTemporaryDir Dir;
    QVERIFY(Dir.isValid());
    const auto Path = Dir.filePath("meta.db");
    const auto Now = QDateTime::currentSecsSinceEpoch();
    SqliteMetaStore Store(Path,"v",{.missingDays_=7,.offlineDays_=7});
    auto Present = record("here"), Missing = record("gone"), Denied = record("denied");
    Present.key_.path_ = Dir.filePath("here.mp3");
    Missing.key_.path_ = Dir.filePath("gone.mp3");
    Denied.key_.path_ = Dir.filePath("denied.mp3");
    Denied.state_ = ReadState::Denied;
    Denied.fields_.clear();
    QFile File(Present.key_.path_);
    QVERIFY(File.open(QIODevice::WriteOnly));
    File.close();
    QVERIFY(Store.PutBatch({Present,Missing,Denied}).HasValue());
    QVERIFY(Store.Maintain(Now+8LL*86400,true).HasValue());
    QCOMPARE(scalar(Path,"SELECT count(*) FROM file WHERE missing_since IS NOT NULL"),"1");
    QCOMPARE(scalar(Path,"SELECT count(*) FROM file"),"3");
    QVERIFY(Store.Maintain(Now+15LL*86400,true).HasValue());
    QCOMPARE(scalar(Path,"SELECT count(*) FROM file"),"2");
    QCOMPARE(Store.ReadBatch({Present.key_}).first().state_,ReadState::Hit);
    QCOMPARE(Store.ReadBatch({Denied.key_}).first().state_,ReadState::Denied);
}

void MetaStoreTests::clear()
{
    QTemporaryDir Dir;
    const auto Path = Dir.filePath("meta.db");
    QFile Journal(Dir.filePath("journal.db"));
    QVERIFY(Journal.open(QIODevice::ReadWrite));
    QCOMPARE(Journal.write("keep"),4);
    SqliteMetaStore Store(Path,"v",{.missingDays_=0,.offlineDays_=0});
    QVERIFY(Store.Clear().HasValue());
    QVERIFY(!QFileInfo::exists(Path));
    auto R = record("a");
    QVERIFY(Store.Put(R).HasValue());
    QVERIFY(Store.PutThumbnail(R.key_,0,0,QByteArray(32,'a'),64,64,"image/png","test").HasValue());
    QVERIFY(Store.MarkMissing(R.key_).HasValue());
    QVERIFY(Store.Maintain(QDateTime::currentSecsSinceEpoch()+365LL*86400).HasValue());
    QCOMPARE(scalar(Path,"SELECT count(*) FROM file"),"1");
    QVERIFY(Store.Clear().HasValue());
    for (const auto* Table : {"file","volume","path","prov","field","value","file_art","art","lookup"})
        QCOMPARE(scalar(Path,QString("SELECT count(*) FROM ") + Table),"0");
    QVERIFY(Journal.seek(0));
    QCOMPARE(Journal.readAll(),"keep");
    QVERIFY(Store.Put(R).HasValue());
}

QTEST_GUILESS_MAIN(MetaStoreTests)
