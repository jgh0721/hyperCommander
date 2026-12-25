#include "stdafx.h"
#include "test.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include <QTemporaryDir>
#include <thread>
using namespace hc::remote::profiles;
using namespace hc::settings;
int main(int argc, char **argv)
{
    QCoreApplication App(argc, argv);
    auto S = hc::remote::profiles::Defaults();
    auto A = NewItem("a", "one.invalid", "test");
    auto B = Clone(A);
    CHECK(A["id"] != B["id"]);
    B["jumpId"] = A["id"];
    S["items"] = QJsonArray{A, B};
    CHECK(Valid(S));
    if (App.arguments().last() == "unit")
    {
        auto Bad = S;
        auto Invalid = A;
        Invalid["port"] = 65536;
        Bad["items"] = QJsonArray{Invalid};
        CHECK(!Valid(Bad));
        Invalid = A;
        auto Options = A["advanced"].toObject();
        Options["charset"] = "no-such-charset";
        Invalid["advanced"] = Options;
        Bad["items"] = QJsonArray{Invalid};
        CHECK(!Valid(Bad));
        Bad = S;
        Bad["version"] = 2;
        CHECK(!Valid(Bad) && Chain(Bad, A["id"].toString()).isEmpty());
        Bad = S;
        Bad["items"] = QJsonArray{B};
        CHECK(!Valid(Bad));
        Bad["items"] = QJsonArray{A, A};
        CHECK(!Valid(Bad));
        A["jumpId"] = B["id"];
        Bad["items"] = QJsonArray{A, B};
        CHECK(!Valid(Bad));
        auto Id = NewId();
        Bad = S;
        Bad["folders"] = QJsonArray{QJsonObject{{"id", Id}, {"name", "folder"}, {"parent", Id}, {"order", 0}}};
        CHECK(!Valid(Bad));
        auto Items = Import(
            u"Host jump\n HostName gate.invalid\nHost srv\n Port 2222\n ProxyJump jump\n IdentityFile ~/key\n LocalCommand "
            u"DANGER\n ForwardAgent yes\n Include /none\nMatch exec DANGER\n User other\nHost *\n HostName bad",
            "C:/test", "dev");
        CHECK(Items.size() == 2 && Items[1].toObject()["user"] == "dev");
        S["items"] = Items;
        CHECK(Valid(S) && Chain(S, Items[1].toObject()["id"].toString()).size() == 2);
        auto I = Items[1].toObject();
        I["token"] = "DANGER";
        I["terminal"] = QJsonObject{{"startCommand", "DANGER"}};
        S["items"] = QJsonArray{I};
        auto Bytes = QJsonDocument(Export(S)).toJson();
        CHECK(!Bytes.contains("DANGER") && !Bytes.contains("key") && !Bytes.contains("accept"));
        return 0;
    }
    QTemporaryDir D;
    CHECK(D.isValid());
    QFile File(ProfileConfig::FileName(D.path()));
    CHECK(File.open(QIODevice::WriteOnly));
    File.write(R"({"schemaVersion":1,"workspace":{"saved":true},"unknown":17})");
    File.close();
    Repository First(D.path()), Second(D.path());
    CHECK(First.Put(Section::Connections, S));
    CHECK(!Second.Put(Section::Connections, S) && Second.Error().endsWith(": changed-on-disk"));
    CHECK(File.open(QIODevice::ReadOnly));
    auto Disk = QJsonDocument::fromJson(File.readAll()).object();
    CHECK(Disk["workspace"].toObject()["saved"] == true && Disk["unknown"] == 17 && Disk["connections"] == S);
    CHECK(Second.Reload() && Second.Read(Section::Connections) == S);

    // Another process may be reading the file at the moment it is replaced. The save waits for it instead of failing.
    {
        QSaveFile Direct(File.fileName());
        CHECK(File.isOpen() && Direct.open(QIODevice::WriteOnly) && Direct.write("{}") == 2 && !Direct.commit());
    }
    auto Changed = S;
    Changed["items"] = QJsonArray{A};
    std::thread Reader([&] {
        QThread::msleep(120);
        File.close();
    });
    const bool Saved = First.Put(Section::Connections, Changed);
    Reader.join();
    CHECK(Saved && Second.Reload() && Second.Read(Section::Connections) == Changed);
    CHECK(File.open(QIODevice::ReadOnly) && !First.Put(Section::Connections, S) && First.Error().endsWith(": atomic-save-failed"));
    return 0;
}
