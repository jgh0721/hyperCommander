#include "stdafx.h"
#include "tstTagExifTool.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "componentFixture.hpp"
#include "UniqueLibs/meta/exifToolBridge.hpp"
#include "UniqueLibs/meta/safeTagWriter.hpp"
#include "UniqueLibs/meta/mediaPayload.hpp"
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "pluginHost/pipeChannel.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcExifTests,"hc.tests.ExifTool")

namespace {
    using namespace hc;
    using namespace hc::components;
    using namespace hc::meta;
    ComponentManager Tool(Id::ExifTool,".");
    ComponentManager Xmp(Id::XmpToolkit,".");
    std::unique_ptr<QTemporaryDir> Base;
    QString root() { return qEnvironmentVariable("HC_TAG_TEST_ROOT"); }
    QString sample(const QString& Ext)
    {
        return QCoreApplication::applicationDirPath()+(Ext=="jpg" ? "/tag-data/core/sample." : "/tag-data/extra/sample.")+Ext;
    }
    QString edit(const QString& Path,const QString& Field,const QString& Before,const QString& After,bool Installed=true)
    {
        plugins::WinHandle File(CreateFileW(Path.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
        auto Key=OpenedKey(File.Get(),Path);
        if (!Key) return "open";
        File.Reset();
        const auto Side=Path.left(Path.lastIndexOf('.'))+".xmp";
        if (Path.endsWith(".dng") && QFileInfo::exists(Side)) {
            File.Reset(CreateFileW(Side.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
            Key->sidecarRev_=OpenedKey(File.Get(),Side)->rev_;
            File.Reset();
        }
        Change C{Field,Type::Text};
        if (!Before.isEmpty()) C.before_.append(TagValue{Before});
        C.values_.append(TagValue{After});
        WriteOptions O;
        O.config_=QFileInfo(Path).absolutePath();
        if (Installed) { O.exif_=&Tool; O.xmp_=&Xmp; }
        operations::FileJobService Jobs(operations::FileJobService::Events(),O.config_+"/jobs",false,false,2);
        auto Task=SafeTagWriter::Submit(Jobs,{*Key,{C}},O);
        if (!Task.HasValue()) return QString::fromStdString(Task.Failure().code_);
        auto R=Task.Value().completion_.get().snapshot_;
        if (R.error_) return QString::fromStdString(R.error_->code_);
        return R.state_==operations::JobState::Completed ? QString() : QString("job");
    }
    QByteArray inspect(const QString& Path,const QString& Tag)
    {
        QProcess P;
        P.start(root()+"/exiftool-13.68_64/exiftool.exe",{"-config","","-b","-"+Tag,Path});
        return P.waitForFinished(15000) && !P.exitCode() ? P.readAllStandardOutput() : QByteArray{};
    }
}

void TagExifToolTests::initTestCase()
{
    QVERIFY(!root().isEmpty() && QFileInfo::exists(root()+"/.owner"));
    Base=std::make_unique<QTemporaryDir>();
    const auto Libs=Base->filePath("Libs");
    Tool=ComponentManager(Id::ExifTool,Libs);
    Xmp=ComponentManager(Id::XmpToolkit,Libs);
    const auto Pin=tests::manifest(root()+"/exiftool-13.68_64.zip");
    QCOMPARE(Pin["archive"].toString(),QString("5a8826d52ecbf52147ad97326b00b35e00168b83fa068931f11be3984295b7bf"));
    Tool.InjectFixture(Pin);
    QCOMPARE(Tool.Install(true),QString());
    Xmp.InjectFixture(tests::manifest(root()+"/xmp-test.zip","XMPToolkit"));
    QCOMPARE(Xmp.Install(true),QString());
}

void TagExifToolTests::missing()
{
    QTemporaryDir Dir;
    for (const auto& Ext : QStringList{"webp","heic","avif","dng"}) {
        const auto Path=Dir.filePath("original."+Ext);
        QVERIFY(QFile::copy(sample(Ext),Path));
        QCOMPARE(edit(Path,"tag.comment",{},"new",false),Ext=="dng" ? QString("tag-xmp-missing") : QString("tag-exiftool-missing"));
        QVERIFY(!QFileInfo::exists(Dir.filePath("original.xmp")));
    }
}

void TagExifToolTests::protocol()
{
    QTemporaryDir Dir;
    const auto Path=Dir.filePath("한글.webp.hc-"+QUuid::createUuid().toString(QUuid::Id128)+".tmp");
    QVERIFY(QFile::copy(sample("webp"),Path));
    ExifToolBridge Bridge(Tool);
    const QString Value="first\n{ready1}\n-execute2\n-stay_open\nFalse";
    plugins::WinHandle File(CreateFileW(Path.toStdWString().c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr));
    QCOMPARE(Bridge.WriteCopy(File.Get(),"webp","tag.comment","timeout",{},1),QString("tag-exiftool-timeout"));
    QCOMPARE(Bridge.WriteCopy(File.Get(),"webp","tag.comment","short"),QString());
    QCOMPARE(Bridge.WriteCopy(File.Get(),"webp","tag.comment",Value),QString());
    File.Reset();
    QCOMPARE(inspect(Path,"ImageDescription"),Value.toUtf8());
}

void TagExifToolTests::roundtrip_data()
{
    QTest::addColumn<QString>("Ext");
    for (auto Ext : {"webp","heic","avif","jpg","dng"}) QTest::newRow(Ext)<<QString(Ext);
}
void TagExifToolTests::roundtrip()
{
    QFETCH(QString,Ext);
    QTemporaryDir Dir;
    const auto Path=Dir.filePath("사진."+Ext);
    QVERIFY(QFile::copy(sample(Ext),Path));
    const bool Raw=Ext=="dng";
    const auto Output=Raw ? Dir.filePath("사진.xmp") : Path;
    const auto Field=Raw ? "tag.title" : "tag.comment";
    const auto Payload=[&]() -> QByteArray {
        plugins::WinHandle File(CreateFileW(Path.toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr));
        if (!File.Valid()) return {};
        if (Raw) {
            QFile Original(Path);
            if (!Original.open(QIODevice::ReadOnly)) return {};
            return QCryptographicHash::hash(Original.readAll(),QCryptographicHash::Sha256).toHex();
        }
        return MediaPayload(File.Get(),QFileInfo(Path).size(),{}).Digest(Ext).toHex();
    };
    const auto Before=Payload();
    QCOMPARE(Before.size(),64);
    const QString Text=Raw ? "한국어 시험" : "HC ExifTool";
    QCOMPARE(edit(Path,Field,{},Text),QString());
    QCOMPARE(inspect(Output,Raw ? "Title" : "ImageDescription"),Text.toUtf8());
    QCOMPARE(Payload(),Before);
    QCOMPARE(edit(Path,Field,Text,"second"),QString());
    QCOMPARE(inspect(Output,Raw ? "Title" : "ImageDescription"),QByteArray("second"));
    QCOMPARE(Payload(),Before);
    qInfo()<<Ext<<Field<<Before;
    if (Raw) {
        QFile F(Path),Original(sample(Ext));
        QVERIFY(F.open(QIODevice::ReadOnly) && Original.open(QIODevice::ReadOnly));
        QCOMPARE(F.readAll(),Original.readAll());
    }
}

QTEST_GUILESS_MAIN(TagExifToolTests)
