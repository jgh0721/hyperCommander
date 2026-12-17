#include "stdafx.h"
#include "tstTagSettings.hpp"
#include "UniqueLibs/qtTranslation.hpp"
#include "UniqueLibs/meta/tagCredentials.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/meta/metaStore.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/errorPresentation.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTest>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagSettingsTests, "hc.TagSettingsTests")

using namespace hc::settings;
using hc::meta::TagsEnabled;

void TagSettingsTests::translation()
{
    QVERIFY(!hc::ui::InstallTagTranslation(*qApp,QLocale(QLocale::Korean)));
    auto* English=hc::ui::InstallTagTranslation(*qApp,QLocale(QLocale::English));
    QVERIFY(English);
    QCOMPARE(QCoreApplication::translate("TagCommands","빠른 태그 편집"),QString("Quick tag editor"));
    QCOMPARE(QCoreApplication::translate("TagCommands","현재 칸 편집"),QString("Edit current cell"));
    QCOMPARE(QCoreApplication::translate("hc::tag::TagSettingsPage","내장 · %1 · SHA-256 확인됨").arg("13.68"),
        QString("Built in · 13.68 · SHA-256 verified"));
    QCOMPARE(QCoreApplication::translate("hc::tag::TagSettingsPage","내장 · %1 · SHA-256 확인 실패").arg("2025.03"),
        QString("Built in · 2025.03 · SHA-256 verification failed"));
    QCOMPARE(QCoreApplication::translate("hc::tag::TagSettingsPage","ExifTool·XMP Toolkit·Expat 라이선스와 고지 · "),
        QString("ExifTool, XMP Toolkit and Expat licenses and notices · "));
    delete English;
}

void TagSettingsTests::credentials()
{
    using hc::meta::TagCredentials;
    const auto Test=QUuid::createUuid().toByteArray();
    const auto Blob=TagCredentials::Protect("fixture","user-a",Test);
    QVERIFY(!Blob.isEmpty() && !Blob.contains(Test));
    QCOMPARE(TagCredentials::Reveal("fixture","user-a",Blob).value_or(QByteArray{}),Test);
    QVERIFY(!TagCredentials::Reveal("fixture","user-b",Blob));
    QVERIFY(!TagCredentials::Reveal("other","user-a",Blob));
    QVERIFY(!TagCredentials::Reveal("fixture","user-a",Blob.left(10)));
    QVERIFY(TagCredentials::Protect("fixture","user-a",{}).isEmpty());
    auto Defaults=hc::defaults::TagSettings();
    auto Edit=Defaults["edit"].toObject();
    Edit["threshold"]=3;
    Edit["policy"]=4;
    Defaults["edit"]=Edit;
    QStringList Issues;
    QCOMPARE(hc::meta::NormalizeTagSettings(Defaults,Issues),hc::defaults::TagSettings());
    QCOMPARE(Issues.size(),2);
}

void TagSettingsTests::draftAndRestart()
{
    QTemporaryDir Temp;
    QVERIFY(Temp.isValid());
    Repository Settings(Temp.path());
    auto General = Settings.Read(Section::General).toObject();
    auto Tags = General["tags"].toObject();
    QCOMPARE(Tags, hc::defaults::TagSettings());
    QVERIFY(TagsEnabled(Tags));
    Settings.BeginEdit();
    Tags["enabled"] = false;
    auto Edit=Tags["edit"].toObject();
    QCOMPARE(Edit["keepRecovery"].toInt(-1),0);
    QCOMPARE(Edit["recoveryDays"].toInt(-1),7);
    Edit["keepRecovery"]=1;
    Edit["recoveryDays"]=30;
    Tags["edit"]=Edit;
    Tags["extra"] = 25;
    General["tags"] = Tags;
    QVERIFY(Settings.Put(Section::General, General));
    Settings.DiscardEdit();
    QVERIFY(TagsEnabled(Settings.Read(Section::General).toObject()["tags"].toObject()));
    QCOMPARE(Settings.Read(Section::General).toObject()["tags"].toObject(),hc::defaults::TagSettings());
    QVERIFY(!QFileInfo::exists(Settings.FileName()));
    QVERIFY(Settings.Put(Section::General, General));
    Repository Next(Temp.path());
    QCOMPARE(Next.Read(Section::General).toObject()["tags"].toObject(), Tags);
    QVERIFY(!TagsEnabled(Tags));
}

void TagSettingsTests::invalidRanges()
{
    QTemporaryDir Temp;
    Repository Settings(Temp.path());
    auto General = Settings.Read(Section::General).toObject();
    auto Tags = General["tags"].toObject();
    Tags["cache"] = QJsonObject{{"missingDays", -1}, {"offlineVolumeDays", 1.5}, {"maxBytes", 0}};
    Tags["engine"] = QJsonObject{{"hosts", 5}};
    General["tags"] = Tags;
    Settings.BeginEdit();
    QVERIFY(Settings.Put(Section::General, General));
    QVERIFY(!Settings.Commit());
    QFile File(Settings.FileName());
    QVERIFY(File.open(QIODevice::WriteOnly));
    QVERIFY(File.write(QJsonDocument(Settings.Object()).toJson()) > 0);
    File.close();
    QVERIFY(Settings.Reload());
    QCOMPARE(Settings.Read(Section::General).toObject()["tags"].toObject(), hc::defaults::TagSettings());
    for (const auto* Field : {"cache.missingDays", "cache.offlineVolumeDays", "cache.maxBytes", "engine.hosts"})
        QVERIFY(Settings.Issues().contains(QString("general.tags.") + Field));
}

void TagSettingsTests::newerVersion()
{
    QTemporaryDir Temp;
    Repository Settings(Temp.path());
    auto General = Settings.Read(Section::General).toObject();
    const QJsonObject Tags{{"version", 2}, {"enabled", true}, {"cache", "future"}};
    General["tags"] = Tags;
    QVERIFY(Settings.Put(Section::General, General));
    Repository Next(Temp.path());
    const auto Loaded = Next.Read(Section::General).toObject()["tags"].toObject();
    QCOMPARE(Loaded, Tags);
    QVERIFY(!TagsEnabled(Loaded));
}

void TagSettingsTests::disabledCommand()
{
    auto Tags = hc::defaults::TagSettings();
    Tags["enabled"]=false;
    QVERIFY(!TagsEnabled(Tags));
    QVERIFY(!TagsEnabled({{"enabled",true}}));
    QVERIFY(!TagsEnabled({{"version",1},{"enabled","yes"}}));
    const auto Error = hc::ui::DescribeError("tag-disabled");
    QCOMPARE(Error.kind_,hc::ui::ErrorKind::Unavailable);
    QVERIFY(Error.recovery_.contains("실험실"));
    QCOMPARE(hc::ui::DescribeError("tag-read-timeout").kind_,hc::ui::ErrorKind::Timeout);
    QCOMPARE(hc::ui::DescribeError("tag-limit").kind_,hc::ui::ErrorKind::LimitExceeded);
}

void TagSettingsTests::malformedAndLegacy()
{
    QTemporaryDir Temp;
    Repository Settings(Temp.path());
    const auto Original = Settings.Object();
    const auto Check = [&](QJsonValue Tags, bool Issue) {
        auto Document = Original;
        auto General = Document["general"].toObject();
        General["tags"] = Tags;
        Document["general"] = General;
        QFile File(Settings.FileName());
        QVERIFY(File.open(QIODevice::WriteOnly));
        QVERIFY(File.write(QJsonDocument(Document).toJson()) > 0);
        File.close();
        QVERIFY(Settings.Reload());
        auto Expected=hc::defaults::TagSettings();
        if (!Issue && Tags.toObject()["enabled"].isBool()) Expected["enabled"]=Tags.toObject()["enabled"];
        QCOMPARE(Settings.Read(Section::General).toObject()["tags"].toObject(),Expected);
        QCOMPARE(!Settings.Issues().isEmpty(),Issue);
    };
    Check(QJsonValue(QJsonValue::Undefined),false);
    Check(QJsonObject{{"version",1},{"enabled",false}},false);
    Check(QJsonObject{{"version",1},{"enabled",true}},false);
    Check(QJsonObject{{"version",1},{"enabled","true"},{"cache",false}},true);
    Check(QJsonObject{{"version",0},{"enabled",true}},true);
    Check("invalid",true);
}

namespace {
    hc::meta::ReadResult cached(const QString& Path)
    {
        hc::meta::ReadResult R;
        R.state_ = hc::meta::ReadState::Hit;
        R.key_.path_ = Path;
        R.key_.rev_ = {99,100,101};
        R.fields_["tag.title"] = {{QString("sample")}};
        return R;
    }
}

void TagSettingsTests::cacheUsage()
{
    using namespace hc::meta;
    QTemporaryDir Dir;
    QVERIFY(Dir.isValid());
    const auto Path = Dir.filePath("meta.db");
    SqliteMetaStore Store(Path,"v");
    const auto Empty = Store.Usage();
    QVERIFY(Empty && Empty->bytes_ == 0 && Empty->files_ == 0);
    QVERIFY(!QFileInfo::exists(Path));
    const auto A = cached(Dir.filePath("a.mp3")), B = cached(Dir.filePath("b.mp3"));
    QVERIFY(Store.PutBatch({A,B}).HasValue());
    QVERIFY(Store.PutThumbnail(A.key_,0,0,QByteArray(32,'a'),256,256,"image/png",QByteArray(262144,'t')).HasValue());
    const auto Full = Store.Usage();
    QVERIFY(Full && Full->files_ == 2 && Full->bytes_ >= 262144);
    QVERIFY(Store.Clear().HasValue());
    const auto Cleared = Store.Usage();
    QVERIFY(Cleared && Cleared->files_ == 0 && Cleared->bytes_ > 0 && Cleared->bytes_ < Full->bytes_);
}

void TagSettingsTests::artworkPolicy()
{
    using namespace hc::meta;
    QTemporaryDir Dir;
    QVERIFY(Dir.isValid());
    const auto Path = Dir.filePath("meta.db");
    auto Cache = hc::defaults::TagSettings()["cache"].toObject();
    const auto On = StoreOptions::FromCache(Cache);
    QVERIFY(On.thumbnails_);
    SqliteMetaStore Store(Path,"v",On);
    const auto R = cached(Dir.filePath("sample.mp3"));
    QVERIFY(Store.Put(R).HasValue());
    QVERIFY(Store.PutThumbnail(R.key_,0,0,QByteArray(32,'a'),256,256,"image/png",QByteArray(131072,'t')).HasValue());
    Cache["artwork256"] = false;
    SqliteMetaStore Off(Path,"v",StoreOptions::FromCache(Cache));
    QVERIFY(!Off.PutThumbnail(R.key_,0,1,QByteArray(32,'b'),256,256,"image/png","test").HasValue());
    CleanupCount Count;
    QVERIFY(Off.Maintain(QDateTime::currentSecsSinceEpoch(),true,&Count).HasValue());
    QCOMPARE(Count.artwork_,1);
    QCOMPARE(Count.files_,0);
    QCOMPARE(Off.ReadBatch({R.key_}).first().state_,ReadState::Hit);
    QVERIFY(Off.Maintain(QDateTime::currentSecsSinceEpoch(),true,&Count).HasValue());
    QCOMPARE(Count.artwork_,0);
}

void TagSettingsTests::verifyNow()
{
    using namespace hc::meta;
    QTemporaryDir Dir;
    QVERIFY(Dir.isValid());
    const auto Path = Dir.filePath("meta.db");
    const auto Now = QDateTime::currentSecsSinceEpoch();
    SqliteMetaStore Store(Path,"v");
    const auto Old = cached(Dir.filePath("old.mp3")), Recent = cached(Dir.filePath("new.mp3"));
    QVERIFY(Store.PutBatch({Old,Recent}).HasValue());
    const auto Small = Store.Usage();
    QVERIFY(Small);
    QVERIFY(Store.PutThumbnail(Old.key_,0,0,QByteArray(32,'a'),256,256,"image/png",QByteArray(262144,'t')).HasValue());
    auto Options = StoreOptions::FromCache({{"maxBytes",Small->bytes_+32768},{"missingDays",7}});
    SqliteMetaStore Limited(Path,"v",Options);
    CleanupCount Count;
    QVERIFY(Limited.Maintain(Now,true,&Count).HasValue());
    QCOMPARE(Count.files_,1);
    QCOMPARE(Count.artwork_,1);
    const auto After = Limited.Usage();
    QVERIFY(After && After->files_ == 1 && After->bytes_ <= Options.capacity_);
    QCOMPARE(Limited.ReadBatch({Recent.key_}).first().state_,ReadState::Hit);
    QVERIFY(Limited.MarkMissing(Recent.key_).HasValue());
    QVERIFY(Limited.Maintain(Now+8LL*86400,true,&Count).HasValue());
    QCOMPARE(Count.files_,1);
    QCOMPARE(Count.artwork_,0);
}

QTEST_GUILESS_MAIN(TagSettingsTests)
