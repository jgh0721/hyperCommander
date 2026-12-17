#include "stdafx.h"
#include "tstTagDeps.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
#include <taglib.h>
#include <tstring.h>
#include <libraw/libraw.h>
#include <TinyEXIF.h>
#include <MediaInfo/MediaInfo.h>
#include <ZenLib/Ztring.h>
#include <zlib.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTest>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcTagDepsTests, "hc.tests.TagDeps")

void TagDepsTests::versionsAndLifetime()
{
    QCOMPARE(TAGLIB_MAJOR_VERSION, 2);
    QCOMPARE(TAGLIB_MINOR_VERSION, 3);
    QCOMPARE(TAGLIB_PATCH_VERSION, 2);
    QCOMPARE(QByteArray(TINYEXIF_VERSION_STRING), "1.1.0");
    QCOMPARE(QByteArray(HC_ZEN_VERSION), "0.4.41");
    QCOMPARE(QByteArray(ZLIBNG_VERSION), "2.3.3");
    QCOMPARE(QByteArray(zlibVersion()), "1.3.1.zlib-ng");
    for (int Round = 0; Round < 3; ++Round) {
        TagLib::String Title("test", TagLib::String::UTF8);
        QCOMPARE(Title.to8Bit(true), std::string("test"));
        QVERIFY(QByteArray(libraw_version()).startsWith("0.22.2"));
        auto* Raw = libraw_init(0);
        QVERIFY(Raw);
        libraw_close(Raw);
        TinyEXIF::EXIFInfo Info;
        const uint8_t Bytes[] = {1, 2, 3, 4};
        QVERIFY(Info.parseFrom(Bytes, sizeof(Bytes)) != TinyEXIF::PARSE_SUCCESS);
        ZenLib::Ztring Text;
        QCOMPARE(Text.From_UTF8("test").To_UTF8(), std::string("test"));
        MediaInfoLib::MediaInfo Reader;
        QVERIFY(Reader.Option(L"Info_Version").find(L"v26.10") != std::wstring::npos);
        Reader.Open_Buffer_Init(sizeof(Bytes), 0);
        Reader.Open_Buffer_Continue(Bytes, sizeof(Bytes));
        Reader.Open_Buffer_Finalize();
        Reader.Close();
    }
}

void TagDepsTests::notices()
{
    QTemporaryDir Dir;
    QVERIFY(Dir.isValid());
    const QStringList Required = QStringLiteral(HC_TAG_NOTICES).split('|');
    for (const auto* Engine : {"XMPToolkit", "Expat"}) {
        const auto Archive = QString("Licenses/%1/source.tar.gz").arg(Engine);
        QVERIFY(!Required.contains(Archive));
        QVERIFY(!QFileInfo::exists(qEnvironmentVariable("HC_TAG_RUNTIME", HC_TAG_RUNTIME) + "/" + Archive));
    }
    const auto Verify = [&] {
        QProcess Process;
        Process.start(qEnvironmentVariable("HC_TAG_CMAKE", HC_TAG_CMAKE), {"-DSOURCE=" + Dir.path(), "-P",
            qEnvironmentVariable("HC_TAG_NOTICE_SCRIPT", HC_TAG_NOTICE_SCRIPT)});
        if (!Process.waitForFinished()) return -1;
        if (Process.exitCode() && !Process.readAllStandardError().contains("Required HyperTag notice")) return -1;
        return Process.exitCode();
    };
    for (const auto& Name : Required) {
        const auto Target = Dir.filePath(Name);
        QVERIFY(QDir().mkpath(QFileInfo(Target).absolutePath()));
        QVERIFY(QFile::copy(qEnvironmentVariable("HC_TAG_RUNTIME", HC_TAG_RUNTIME) + "/" + Name, Target));
    }
    QCOMPARE(Verify(), 0);
    QVERIFY(QFile::remove(Dir.filePath("Licenses/TinyEXIF/LICENSE.easyexif")));
    QVERIFY(Verify() > 0);
}

QTEST_APPLESS_MAIN(TagDepsTests)
