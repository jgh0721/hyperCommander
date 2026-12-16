#include "stdafx.h"
#include "tstComponent.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "componentFixture.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>
#include <QLockFile>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComponentTests,"hc.tests.Components")

namespace {
    using namespace hc::components;
    using namespace hc::tests;

    QString writeZip(const QTemporaryDir& Temp,const QString& Entry="exiftool(-k).exe")
    {
        hc::document::epub::detail::StoredZipWriter Writer({});
        Writer.Add("exiftool-13.68_64/"+Entry,"fixture");
        Writer.Add("exiftool-13.68_64/docs/notice","license");
        QFile Zip(Temp.filePath("tool.zip"));
        if (!Zip.open(QIODevice::WriteOnly) || Zip.write(Writer.Finish())<=0) return {};
        return Zip.fileName();
    }
}

void ComponentTests::lockedCatalog()
{
    for (auto Kind : {Id::ExifTool,Id::XmpToolkit,Id::Chromaprint}) {
        ComponentManager Manager(Kind);
        QVERIFY(!Manager.Published());
        QCOMPARE(Manager.Install(true),QString("component-unpublished"));
        QVERIFY(!Manager.Acquire());
    }
}

void ComponentTests::install()
{
    QTemporaryDir Temp;
    ComponentManager Manager(Id::ExifTool,Temp.filePath("Libs"));
    auto Pin=manifest(writeZip(Temp));
    Manager.InjectFixture(Pin);
    QVERIFY(Manager.Published());
    QCOMPARE(Manager.Install(false),QString("component-consent"));
    std::stop_source Stop;
    QCOMPARE(Manager.Install(true,Stop.get_token(),[&](qint64,qint64) { Stop.request_stop(); }),QString("component-cancelled"));
    QVERIFY(!QFileInfo::exists(Manager.Directory()));
    QCOMPARE(Manager.Install(true),QString());
    {
        auto Locked=Manager.Acquire();
        QVERIFY(Locked);
        QVERIFY(Locked.executable_.endsWith("Libs/ExifTool/exiftool.exe"));
        QCOMPARE(Manager.Remove(),QString("component-locked"));
        QCOMPARE(Manager.Install(true),QString("component-locked"));
    }
    QLockFile Other(Manager.Directory()+".lock");
    QVERIFY(Other.tryLock());
    QCOMPARE(Manager.Install(true),QString("component-locked"));
    Other.unlock();
    QVERIFY(QDir().rename(Manager.Directory(),Manager.Directory()+".previous"));
    QCOMPARE(Manager.Recover(),QString());
    QVERIFY(Manager.Acquire());
    QCOMPARE(Manager.Install(true),QString());
    QCOMPARE(Manager.Remove(),QString());
    QVERIFY(!Manager.Acquire());
}

void ComponentTests::reject()
{
    QTemporaryDir Temp;
    ComponentManager Manager(Id::ExifTool,Temp.filePath("Libs"));
    const auto Path=writeZip(Temp);
    const auto Good=manifest(Path);
    for (auto Field : {"archive","files","signer"}) {
        auto Bad=Good;
        if (QString(Field)=="files") {
            auto Files=Bad["files"].toObject();
            Files["exiftool.exe"]=QString(64,'0');
            Bad["files"]=Files;
        } else Bad[Field]=QString(64,'0');
        Manager.InjectFixture(Bad);
        QCOMPARE(Manager.Install(true),QString(Field)== "archive" ? QString("component-hash") :
            QString(Field)=="files" ? QString("component-file-hash") : QString("component-signature"));
        QVERIFY(!QFileInfo::exists(Manager.Directory()));
    }
    QFile Fixture(Path);
    QVERIFY(Fixture.open(QIODevice::ReadOnly));
    auto Bytes=Fixture.readAll();
    Fixture.close();
    Bytes.replace("docs/notice","../hackedxx");
    QVERIFY(Fixture.open(QIODevice::WriteOnly));
    QCOMPARE(Fixture.write(Bytes),Bytes.size());
    Fixture.close();
    auto Escape=Good;
    Escape["archive"]=sha(Bytes);
    Manager.InjectFixture(Escape);
    QCOMPARE(Manager.Install(true),QString("component-zip"));
    QVERIFY(!QFileInfo::exists(Temp.filePath("hackedxx")));
    ComponentManager Denied(Id::ExifTool,Path);
    Denied.InjectFixture(Good);
    QCOMPARE(Denied.Install(true),QString("component-change-location"));
}

QTEST_GUILESS_MAIN(ComponentTests)
