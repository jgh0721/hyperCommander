#include "stdafx.h"
#include "HyperCommanderAdmin/service/install/install.hpp"
#include "../test.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QFile>
#include <QTemporaryDir>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

using namespace hc::remote::admin;

int main(int Argc, char** Argv)
{
    QCoreApplication App(Argc, Argv);
    const auto Base = App.applicationDirPath();
    const auto Old = QStringLiteral("1.0.0.1"), Next = QStringLiteral("1.0.0.2");
    if (App.arguments().contains("unit")) {
        auto Bytes = [&](const QString& File) {
            QFile Input(Base + '/' + File);
            return Input.open(QIODevice::ReadOnly) ? Input.readAll() : QByteArray();
        };
        auto Product = Bytes("HyperCommanderAdmin.exe"), Fixture = Bytes(Image);
        const auto Marker = QByteArray(reinterpret_cast<const char*>(Name), sizeof Name - 2);
        CHECK(!Product.isEmpty() && Fixture.contains(Marker) && !Product.contains(Marker));
        CHECK(Fixture.contains("fail-start.fixture") && !Product.contains("fail-start.fixture"));
        CHECK(!Product.contains("hc_admin_vm.exe") && Product.contains("--admin-service"));
        QString Running = Old, Floor = Old;
        auto Stop = [&] { Running.clear(); return true; };
        auto Boot = [&](QString V) { Running = V; return true; };
        auto Save = [&](QString V) { Floor = V; return true; };
        CHECK(Switch(Old, Old, Stop, Boot, Save) && Running == Old);
        CHECK(!Switch(Old, Next, Stop, Boot, [](QString) { return false; }));
        CHECK(Running == Old && Floor == Old);
        CHECK(Switch(Old, Next, Stop, Boot, Save) && Running == Next && Floor == Next);
        return 0;
    }
    QTemporaryDir Temp;
    CHECK(Temp.isValid());
    auto Copy = Temp.filePath(Next);
    QJsonArray Files;
    for (auto Leaf : {Image, "Qt6Core.dll", "Qt6Network.dll"}) {
        QFile Source(Base + '/' + Leaf);
        CHECK(Source.copy(Temp.filePath(Leaf)));
        CHECK(Source.open(QIODevice::ReadOnly));
        auto Hash = QCryptographicHash::hash(Source.readAll(), QCryptographicHash::Sha256);
        Files.append(QJsonObject{{"path", Leaf}, {"version", Next}, {"size", Source.size()},
            {"sha256", QString::fromLatin1(Hash.toHex())}});
    }
    auto Manifest = [&](QJsonArray List) {
        QFile Index(Temp.filePath("product-inventory.json"));
        auto Data = QJsonDocument(QJsonObject{{"version", Next}, {"files", List}}).toJson();
        return Index.open(QIODevice::WriteOnly) && Index.write(Data) == Data.size();
    };
    CHECK(Manifest(Files));
    CHECK(!Stage(Temp.path(), Copy, Next, "1.0.0.3"));
    CHECK(!Stage(Temp.path(), Copy, Next, Next));
    CHECK(!Stage(Temp.path(), Copy, "../bad", Old));
    auto Broken = Files;
    Broken.removeLast();
    CHECK(Manifest(Broken) && !Stage(Temp.path(), Copy, Next, Old));
    auto Mixed = Files;
    auto File = Mixed[1].toObject();
    File["version"] = Old;
    Mixed[1] = File;
    CHECK(Manifest(Mixed) && !Stage(Temp.path(), Copy, Next, Old));
    File["version"] = Next;
    File["sha256"] = QString(64, '0');
    Mixed[1] = File;
    CHECK(Manifest(Mixed) && !Stage(Temp.path(), Copy, Next, Old) && !QFile::exists(Copy));
    CHECK(Manifest(Files) && Stage(Temp.path(), Copy, Next, Old));
    QString Running = Old;
    auto Halt = [&] { Running.clear(); return true; };
    auto Boot = [&](QString V) {
        if (V == Next && QFile::exists(Copy + '/' + Image)) return false;
        Running = V;
        return true;
    };
    CHECK(!Switch(Old, Next, Halt, Boot, [](QString) { return true; }) && Running == Old);
    return 0;
}
