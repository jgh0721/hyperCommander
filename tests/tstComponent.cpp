#include "stdafx.h"
#include "tstComponent.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/meta/tagEngines.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtTest>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComponentTests,"hc.tests.TagEngines")

using namespace hc::meta;

void ComponentTests::bundled()
{
    for (auto Engine : {BundledEngine::ExifTool,BundledEngine::XmpToolkit}) {
        const auto Lease=AcquireEngine(Engine);
        QVERIFY(Lease);
        QCOMPARE(Lease.sha256_.size(),64);
        QVERIFY(!EngineVersion(Engine).isEmpty());
        QVERIFY(QFileInfo(Lease.executable_).isAbsolute());
        if (Engine==BundledEngine::ExifTool) {
            const QDir Runtime(QFileInfo(Lease.executable_).absolutePath()+"/exiftool_files");
            QVERIFY(!Runtime.exists("lib/Math/BigInt/GMP.pm"));
            QVERIFY(!Runtime.exists("lib/auto/Math/BigInt/GMP/GMP.xs.dll"));
            for (const auto* Name : {"lib/Math/BigInt/Calc.pm","lib/Image/ExifTool/BZZ.pm",
                    "libgcc_s_seh-1.dll","libstdc++-6.dll","libwinpthread-1.dll"})
                QVERIFY2(Runtime.exists(Name),Name);
        }
    }
}

void ComponentTests::tampering_data()
{
    QTest::addColumn<QString>("Relative");
    for (auto Path : {"ExifTool/exiftool.exe","ExifTool/exiftool_files/perl532.dll",
            "ExifTool/exiftool_files/lib/Image/ExifTool.pm","XMPToolkit/hc-xmp.dll"})
        QTest::newRow(Path)<<QString(Path);
}

void ComponentTests::tampering()
{
    QFETCH(QString,Relative);
    const bool Exif=Relative.startsWith("ExifTool/");
    const auto Engine=Exif ? BundledEngine::ExifTool : BundledEngine::XmpToolkit;
    const auto Folder=Exif ? "Libs/ExifTool" : "Libs/XMPToolkit";
    QTemporaryDir Root;
    QVERIFY(Root.isValid());
    QVERIFY(!VerifyEngine(Engine,Root.path()));
    const QDir App(QCoreApplication::applicationDirPath());
    if (QFileInfo::exists(App.filePath("product-inventory.json")))
        QVERIFY(QFile::copy(App.filePath("product-inventory.json"),Root.filePath("product-inventory.json")));
    QDirIterator Files(App.filePath(Folder),QDir::Files,QDirIterator::Subdirectories);
    while (Files.hasNext()) {
        const auto Name=Files.next();
        const auto Dest=Root.filePath(App.relativeFilePath(Name));
        QVERIFY(QDir().mkpath(QFileInfo(Dest).absolutePath()));
        QVERIFY(QFile::copy(Name,Dest));
    }
    if (Relative=="ExifTool/exiftool.exe") {
        QFile Extra(Root.filePath("Libs/ExifTool/exiftool_files/lib/unlisted.pm"));
        QVERIFY(Extra.open(QIODevice::NewOnly|QIODevice::WriteOnly));
        Extra.close();
        QVERIFY(!VerifyEngine(Engine,Root.path()));
        QVERIFY(Extra.remove());
    }
    QFile File(Root.filePath("Libs/"+Relative));
    {
        const auto Lease=VerifyEngine(Engine,Root.path());
        QVERIFY(Lease);
        QVERIFY(!File.open(QIODevice::ReadWrite));
    }
    QVERIFY(File.open(QIODevice::ReadWrite));
    char Byte{};
    QVERIFY(File.getChar(&Byte) && File.seek(0) && File.putChar(Byte^1));
    File.close();
    QVERIFY(!VerifyEngine(Engine,Root.path()));
}

QTEST_GUILESS_MAIN(ComponentTests)
