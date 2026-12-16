#include "stdafx.h"
#include "tstTagSmoke.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "HyperCommanderBuiltInPlugin/HyperTag/builtin/builtinTag.hpp"
#include "UniqueLibs/meta/tagFields.hpp"
#include "UniqueLibs/renameMask.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "commonLibs/columns/columnQueryEngine.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include "commonLibs/layout/tagPackage.hpp"
#include "pluginHost/pluginProcess.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTest>
#include <QProcess>
#include <QTemporaryDir>
#include <QtConcurrent/QtConcurrentRun>

DECLARE_CMNLIBSV2_NAMESPACE

using namespace hc;

void TagSmokeTests::pipeline()
{
    const QDir Base(QCoreApplication::applicationDirPath());
    const auto Package = QString::fromLatin1(layout::HyperTagPackage) + '/';
    const auto Mode = qEnvironmentVariable("HC_TAG_SMOKE_PHASE");
    if (Mode.isEmpty()) {
        QTemporaryDir Product;
        QVERIFY(Product.isValid());
        QStringList Files{"hc_tag_smoke_tests.exe", "hc-plugin-host-x64.exe", "Libs/sqldrivers/sqlite3.dll",
            QString::fromLatin1(layout::HeifLibraries) + "/libheif.dll", "tag-fixtures/sample.mp3", "tag-fixtures/sample.jpg",
            Package + "hc_tag_core.dll", Package + "hypertag.json", Package + "source-lock.json"};
        Files += Base.entryList({"Qt6Core*.dll", "Qt6Gui*.dll", "Qt6Widgets*.dll", "Qt6Network*.dll", "Qt6Test*.dll",
            "Qt6Concurrent*.dll", "Qt6Svg*.dll", "Qt6PrintSupport*.dll", "zlib*.dll"}, QDir::Files);
        Files.append("Libs/platforms/qoffscreen.dll");
        // The restricted host deliberately drops the parent's QT_QPA_PLATFORM override.
        Files.append("Libs/platforms/qwindows.dll");
        for (const auto& Name : Files) {
            const auto Target = Product.filePath(Name);
            QVERIFY(QDir().mkpath(QFileInfo(Target).absolutePath()));
            QVERIFY2(QFile::copy(Base.filePath(Name), Target), qPrintable(Name));
        }
        layout::TagPins Pins;
        size_t Index = 0;
        for (const auto Name : {"hc_tag_core.dll", "hypertag.json", "source-lock.json"}) {
            QFile File(Product.filePath(Package + Name));
            QVERIFY(File.open(QIODevice::ReadOnly));
            Pins[Index++] = crypto::Sha256::Hash(File.readAll()).toHex();
        }
        int Hashes = 0;
        const auto Ready = [&](bool Force = false) {
            return layout::TagPackageReady(Product.path(), Pins, Force, &Hashes);
        };
        QVERIFY(Ready());
        QCOMPARE(Hashes, 3);
        QVERIFY(Ready());
        QCOMPARE(Hashes, 0);
        QVERIFY(Ready(true));
        QCOMPARE(Hashes, 3);
        QFile Inventory(Product.filePath("product-inventory.json"));
        QVERIFY(Inventory.open(QIODevice::WriteOnly));
        QCOMPARE(Inventory.write("{}"), 2);
        Inventory.close();
        QVERIFY(!Ready());
        QVERIFY(Inventory.remove());
        QVERIFY(Ready());
        QCOMPARE(Hashes, 3);
        QVERIFY(Ready());
        QCOMPARE(Hashes, 0);
        qInfo() << "S0c package hashes cold/hit/force 3/0/3, inventory change detected";
        for (const auto& Phase : {"cold", "restart", "provider-off", "tamper"}) {
            if (QByteArray(Phase) == "provider-off") {
                QFile Dll(Product.filePath(QString::fromLatin1(layout::HeifLibraries) + "/libheif.dll"));
                QVERIFY(Dll.open(QIODevice::Append));
                QCOMPARE(Dll.write("changed"), 7);
            }
            if (QByteArray(Phase) == "tamper") {
                QFile Dll(Product.filePath(Package + "hc_tag_core.dll"));
                QVERIFY(Dll.open(QIODevice::Append));
                QCOMPARE(Dll.write("changed"), 7);
                Dll.close();
                // Even a self-consistent modified package must fail the host's compiled pin.
                QVERIFY(Dll.open(QIODevice::ReadOnly));
                QFile Manifest(Product.filePath(Package + "hypertag.json"));
                QVERIFY(Manifest.open(QIODevice::ReadOnly));
                auto Data = QJsonDocument::fromJson(Manifest.readAll()).object();
                Manifest.close();
                Data["sha256"] = QString::fromLatin1(crypto::Sha256::Hash(Dll.readAll()).toHex());
                QVERIFY(Manifest.open(QIODevice::WriteOnly | QIODevice::Truncate));
                QVERIFY(Manifest.write(QJsonDocument(Data).toJson()) > 0);
                Manifest.close();
                Dll.close();
                QVERIFY(!Ready());
                QCOMPARE(Hashes, 1);
                QVERIFY(!Ready());
                QCOMPARE(Hashes, 0);
                qInfo() << "S0c tampered core rejected, hashes 1/0";
            }
            QProcess Child;
            Child.setWorkingDirectory(Product.path());
            auto Env = QProcessEnvironment::systemEnvironment();
            Env.insert("HC_TAG_SMOKE_PHASE", Phase);
            Env.insert("QT_QPA_PLATFORM", "offscreen");
            Env.insert("QT_PLUGIN_PATH", Product.filePath("Libs"));
            Child.setProcessEnvironment(Env);
            Child.setProcessChannelMode(QProcess::MergedChannels);
            Child.start(Product.filePath("hc_tag_smoke_tests.exe"), {"--config-dir", Product.filePath(QByteArray(Phase) == "provider-off" ? "fallback" : "config")});
            QVERIFY2(Child.waitForFinished(30000), qPrintable(Child.errorString()));
            const auto Log = Child.readAll();
            qInfo().noquote() << Log;
            QCOMPARE(Child.exitCode(), 0);
            QVERIFY(Log.contains("S0c"));
        }
        return;
    }

    const auto Config = settings::Paths().directory_;
    QCOMPARE(QDir::cleanPath(Config), Base.filePath(Mode == "provider-off" ? "fallback" : "config"));
    QVERIFY(!GetModuleHandleW(L"sqlite3.dll"));
    QVERIFY(!GetModuleHandleW(L"hc_tag_core.dll"));
    QCOMPARE(bool(tag::BuiltinTagOptions()), Mode != "tamper");
    if (Mode == "tamper") {
        auto Denied = QtConcurrent::run([&]() -> QString {
            const auto Path = Base.filePath(Package + "hypertag.json");
            auto Checked = plugins::InspectManifestFile(Path);
            if (!Checked.HasValue()) return QString::fromStdString(Checked.Failure().code_);
            const auto& Manifest = Checked.Value().manifest_;
            auto Started = plugins::PluginProcess::Start(Base.filePath("hc-plugin-host-x64.exe"), Path,
                {Manifest, true, false, Manifest.permissions_});
            return Started.HasValue() ? QString{} : QString::fromStdString(Started.Failure().code_);
        });
        QCOMPARE(Denied.result(), "host-tag-pin");
        qInfo() << "S0c host-tag-pin";
    }
    for (const auto& Format : {"mp3", "jpg"}) {
        const bool Audio = QByteArray(Format) == "mp3";
        const auto Path = Base.filePath(Audio ? "tag-fixtures/sample.mp3" : "tag-fixtures/sample.jpg");
        const QString Field = Audio ? "tag.title" : "tag.photo.taken";
        QCOMPARE(columns::QueryFamily(Field), "tag");
        QVERIFY(columns::IsFieldId(Field));
        QVERIFY(!columns::QueriesFolders(Field));
        auto Stats = std::make_shared<columns::TagReadStats>();
        columns::QueryEngine Engine([Stats, Config](const QString& Name, const QString& Family, std::stop_token Stop) {
            return Family == "tag" ? columns::ReadTagFields(Name, Config, Stop, Stats.get()) : columns::FieldValues{};
        });
        QElapsedTimer Timer;
        Timer.start();
        QCOMPARE(Engine.Read(Path, Field).State(), columns::ValueState::Pending);
        QTRY_COMPARE_WITH_TIMEOUT(Engine.Pending(), 0, 15000);
        const auto Value = Engine.Read(Path, Field, false);
        QVERIFY(!GetModuleHandleW(L"hc_tag_core.dll"));
        if (Mode == "tamper") {
            QCOMPARE(Value.Error(), "tag-package");
            QVERIFY(!GetModuleHandleW(L"sqlite3.dll"));
            qInfo() << "S0c tamper" << Field << Value.Error() << Timer.elapsed();
            continue;
        }
        QVERIFY2(Value.State() == columns::ValueState::Ready, qPrintable(Value.Error()));
        QVERIFY(GetModuleHandleW(L"sqlite3.dll"));
        QCOMPARE(Stats->cached_, Mode == "restart");
        QCOMPARE(Stats->stored_, Mode != "restart");
        QCOMPARE(Stats->calls_, Mode == "restart" ? 0 : 1);
        QCOMPARE(Stats->initialized_, Stats->calls_);
        QCOMPARE(Stats->released_, Stats->calls_);
        const auto Text = Audio ? Value.Raw().toString() : Value.Raw().toDateTime().toString(Qt::ISODate);
        QCOMPARE(Text, Audio ? "HC synthetic" : "2024-01-02T03:04:05");
        auto Entry = filetools::Inspect(Path);
        QVERIFY(!Entry.identity_.isEmpty());
        filetools::MaskEnvironment Environment;
        Environment.column_ = [&](const QString& Id, int) { return Engine.Read(Path, Id, false); };
        const auto Mask = filetools::CompileMask(Audio ? "[=tag.title]" : "[=tag.photo.taken|yyyyMMdd-HHmmss]");
        QVERIFY(!Mask.HasError());
        const auto Result = filetools::EvaluateMask(Mask, {&Entry}, Environment);
        QCOMPARE(Result.Text(), Audio ? "HC synthetic" : "20240102-030405");
        QVERIFY(!filetools::EvaluateMask(Mask, {&Entry}, {}).errors_.isEmpty());
        auto Stale = Entry;
        ++Stale.size_;
        QCOMPARE(columns::ReadTagFields(Path, Config, {}, nullptr, &Stale).value(Field).Error(), "tag-changed");
        qInfo() << "S0c" << Mode << Field << Text << Result.Text() << "calls" << Stats->calls_
            << "COM" << Stats->initialized_ << Stats->released_ << "ms" << Timer.elapsed();
    }
}

int main(int argc, char** argv)
{
    QCoreApplication App(argc, argv);
    TagSmokeTests Tests;
    return QTest::qExec(&Tests, qEnvironmentVariableIsSet("HC_TAG_SMOKE_PHASE") ? QStringList{App.applicationFilePath()} : App.arguments());
}
