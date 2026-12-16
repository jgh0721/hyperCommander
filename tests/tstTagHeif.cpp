#include "stdafx.h"
#include "tstTagHeif.hpp"

/// 모듈
#include "HyperCommanderBuiltInPlugin/HyperTag/backend/heifModule.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include "commonLibs/Qt/sha256.hpp"
#include "commonLibs/system/processInfo.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTest>
#include <QScopeGuard>

DECLARE_CMNLIBSV2_NAMESPACE

using namespace hc::tag;
namespace {
    QString path(const QString& Relative) { return QDir(QCoreApplication::applicationDirPath()).filePath(Relative); }
    QByteArray bytes(const QString& Path) {
        QFile File(Path);
        return File.open(QIODevice::ReadOnly) ? File.readAll() : QByteArray{};
    }
    QByteArray hash(const QString& Path) { return hc::crypto::Sha256::Hash(bytes(Path)).toHex(); }
    QString fixed() { return path(QString::fromLatin1(hc::layout::HeifLibraries) + "/libheif.dll"); }
}

void TagHeifTests::readMetadata()
{
    QVERIFY(!GetModuleHandleW(L"libheif.dll"));
    const auto Module = HeifModule::Open(fixed(), hash(fixed()));
    QVERIFY(Module);
    QCOMPARE(Module->Version(), "1.23.6");
    QVERIFY(!Module->HasDecoder());
    for (const auto& Name : {"sample.heic", "sample.avif"}) {
        const auto Value = Module->Read(bytes(path("tag-fixtures/" + QString::fromLatin1(Name))));
        QVERIFY(Value);
        QCOMPARE(Value->width_, 32);
        QCOMPARE(Value->height_, 32);
        qInfo() << "S0c" << Name << Value->width_ << Value->height_ << "no HEVC/AV1 decoders";
    }
    QVERIFY(!Module->Read("truncated"));
}

void TagHeifTests::replacementPolicy()
{
    const auto Fixed = fixed();
    const auto Pin = hash(Fixed);
    QTemporaryDir Temp;
    const auto Other = Temp.filePath("libheif.dll");
    QVERIFY(QFile::copy(Fixed, Other));
    const auto User = QString::fromStdWString(hc::system::CurrentUserSid());
    QVERIFY(!User.isEmpty());
    const auto Bad = path("tag-fixtures/hc_tag_incompatible.dll");
    QVERIFY(QFileInfo::exists(Bad));
    QVERIFY(!HeifApproval::Eligible(User, User, true));
    for (const auto* Sid : {"S-1-5-18","S-1-5-19","S-1-5-20","S-1-5-80-123"})
        QVERIFY(!HeifApproval::Eligible(Sid, Sid, false));
    const auto Fallback = [&](const HeifApproval& Approval) {
        const auto Module = HeifModule::Open(Fixed, Pin, Approval);
        return Module && !Module->Replacement() && Module->Version() == "1.23.6";
    };
    QVERIFY(Fallback({}));
    QVERIFY(Fallback({Other, "S-1-5-21-999", Pin}));
    QVERIFY(Fallback({Other, User, {}}));
    QVERIFY(Fallback({Bad, User, hash(Bad)}));
    const auto X86 = Temp.filePath("x86.dll");
    auto Bytes = bytes(Fixed);
    QVERIFY(Bytes.size() >= 64);
    quint32 Offset = 0;
    std::memcpy(&Offset, Bytes.constData() + 60, sizeof Offset);
    QVERIFY(Offset < Bytes.size() - 6);
    Bytes[Offset + 4] = char(0x4c);
    Bytes[Offset + 5] = char(0x01);
    QFile Wrong(X86);
    QVERIFY(Wrong.open(QIODevice::WriteOnly));
    QCOMPARE(Wrong.write(Bytes), Bytes.size());
    Wrong.close();
    QVERIFY(Fallback({X86, User, hash(X86)}));
    QVERIFY(!HeifModule::Open(Bad, hash(Bad)));
    QVERIFY(!HeifModule::Open(Fixed, QByteArray(64, '0')));
    // Isolate HKCU inside this process so the user's actual approval is never read or overwritten.
    const auto Key = (QStringLiteral("Software\\hc-heif-test-") + QUuid::createUuid().toString(QUuid::Id128)).toStdWString();
    HKEY Hive = nullptr;
    QCOMPARE(RegCreateKeyExW(HKEY_CURRENT_USER, Key.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
        KEY_ALL_ACCESS, nullptr, &Hive, nullptr), ERROR_SUCCESS);
    const auto Restore = qScopeGuard([&] {
        RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        RegCloseKey(Hive);
        RegDeleteTreeW(HKEY_CURRENT_USER, Key.c_str());
    });
    QCOMPARE(RegOverridePredefKey(HKEY_CURRENT_USER, Hive), ERROR_SUCCESS);
    QVERIFY(QFile::remove(X86));
    const auto Dependency=Temp.filePath("reviewed-codec.dll");
    QVERIFY(QFile::copy(Bad,Dependency));
    const auto Review=HeifApproval::Review(Other);
    QVERIFY(Review);
    QCOMPARE(Review->dependencies_.value("reviewed-codec.dll"),hash(Bad));
    QVERIFY(!HeifApproval::Save(Other,Pin));
    QVERIFY(HeifApproval::Save(Other, Pin,Review->dependencies_));
    const auto Approved = HeifApproval::Current();
    QCOMPARE(Approved.path_, Other);
    {
        const auto Module = HeifModule::Open(Fixed, Pin, Approved);
        QVERIFY(Module && Module->Replacement());
        QVERIFY(!QFile::remove(Other));
        QVERIFY(!QFile::remove(Dependency));
    }
    const auto Added=Temp.filePath("extra.dll");
    QVERIFY(QFile::copy(Bad,Added));
    QVERIFY(Fallback(Approved));
    QVERIFY(QFile::remove(Added));
    QFile Update(Dependency);
    QVERIFY(Update.open(QIODevice::Append));
    QCOMPARE(Update.write("modified"),8);
    Update.close();
    QVERIFY(Fallback(Approved));
    QVERIFY(QFile::remove(Dependency));
    QVERIFY(Fallback(Approved));
    QVERIFY(QFile::copy(Bad,Dependency));
    QFile File(Other);
    QVERIFY(File.open(QIODevice::Append));
    QCOMPARE(File.write("changed"), 7);
    File.close();
    QVERIFY(Fallback(Approved));
    QVERIFY(!HeifModule::Open(Fixed, QByteArray(64, '0'), Approved));
    QVERIFY(HeifApproval::Save({}, {}));
    QVERIFY(HeifApproval::Current().path_.isEmpty());
    qInfo() << "S0c approval, locks, mutation, ABI, user and service checks passed";
}

QTEST_GUILESS_MAIN(TagHeifTests)
