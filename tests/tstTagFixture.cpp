#include "stdafx.h"
#include "tstTagFixture.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/meta/metaTypes.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTest>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QDir>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcTagFixtureTests, "hc.tests.TagFixture")

namespace {
    QString dataRoot() { return qEnvironmentVariable("HC_TAG_DATA", QStringLiteral(HC_TAG_DATA)); }
    QJsonObject fixtureManifest()
    {
        QFile File(dataRoot() + "/expected.json");
        return File.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(File.readAll()).object() : QJsonObject{};
    }
    QByteArray fileDigest(const QString& Path)
    {
        if (Path.isEmpty()) return {};
        QFile File(Path);
        QCryptographicHash Hash(QCryptographicHash::Sha256);
        return File.open(QIODevice::ReadOnly) && Hash.addData(&File) ? Hash.result().toHex() : QByteArray{};
    }
}

void TagFixtureTests::diskFixtures()
{
    const QDir Root(dataRoot());
    QSet<QString> Paths;
    for (const auto& Folder : {"core", "extra", "broken"}) {
        for (const auto& Name : QDir(Root.filePath(Folder)).entryList(QDir::Files))
            Paths.insert(QString::fromLatin1(Folder) + "/" + Name);
    }
    QCOMPARE(Paths.size(), 32);
    for (const auto& Item : fixtureManifest()["files"].toArray()) {
        const auto Entry = Item.toObject();
        const auto Path = Entry["path"].toString();
        QVERIFY2(Paths.remove(Path), qPrintable(Path));
        QCOMPARE(QFileInfo(Root.filePath(Path)).size(), Entry["bytes"].toInteger(-1));
        const auto Digest = fileDigest(Root.filePath(Path));
        QCOMPARE(Digest.size(), 64);
        QCOMPARE(Digest, Entry["sha256"].toString().toLatin1());
    }
    QVERIFY(Paths.isEmpty());
}

void TagFixtureTests::regenerateAndInspect()
{
    auto Python = qEnvironmentVariable("HC_TAG_PYTHON");
    if (Python.isEmpty()) {
        const auto Uv = QStandardPaths::findExecutable("uv");
        if (!Uv.isEmpty()) {
            QProcess Find;
            Find.start(Uv, {"python", "find"});
            if (Find.waitForFinished() && Find.exitCode() == 0)
                Python = QString::fromUtf8(Find.readAllStandardOutput()).trimmed();
        }
        if (Python.isEmpty()) Python = QStandardPaths::findExecutable("python");
    }
    QProcess Version;
    if (Python.isEmpty() || Python.contains("WindowsApps", Qt::CaseInsensitive)) QSKIP("Set HC_TAG_PYTHON to Python 3.10+");
    Version.start(Python, {"-B", "-c", "import sys; sys.exit(sys.version_info < (3,10))"});
    if (!Version.waitForFinished(5000) || Version.exitCode() != 0) QSKIP("Python 3.10+ unavailable");
    if (fileDigest(QStandardPaths::findExecutable("ffprobe")) != "9df3b0b5275e830961df6d94e1f7a71121a7abd5ff708e9fec8a0b6084a55015")
        QSKIP("Pinned ffprobe 8.1.2 full build unavailable");
    if (fileDigest(QStandardPaths::findExecutable("ffmpeg")) != fixtureManifest()["encoderSha256"].toString().toLatin1())
        QSKIP("Pinned FFmpeg encoder unavailable");
    QProcess Check;
    Check.setProcessChannelMode(QProcess::MergedChannels);
    Check.start(Python, {"-B", dataRoot() + "/verify.py"});
    QVERIFY2(Check.waitForFinished(50000), qPrintable(Check.errorString()));
    const auto Log = Check.readAll();
    QVERIFY2(Check.exitStatus() == QProcess::NormalExit && Check.exitCode() == 0, Log.constData());
}

void TagFixtureTests::largeFile()
{
    QTemporaryFile File;
    QVERIFY(File.open());
    QFile Small(dataRoot() + "/core/sample.mp3");
    QVERIFY(Small.open(QIODevice::ReadOnly));
    const auto Frame = Small.readAll();
    const int First = Frame.indexOf(QByteArray::fromHex("fffb"));
    QVERIFY(First > 0);
    QCOMPARE(File.write(Frame.first(First)), First);
    const auto Audio = Frame.sliced(First);
    const auto Chunk = Audio.repeated(1024);
    while (File.size() <= 2 * hc::meta::limits::IndexReadBytes)
        QCOMPARE(File.write(Chunk), Chunk.size());
    QVERIFY(File.seek(File.size() - Audio.size()));
    QCOMPARE(File.readAll(), Audio);
}

QTEST_APPLESS_MAIN(TagFixtureTests)
