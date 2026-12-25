#include "stdafx.h"
#include "test.hpp"
#include "loopback.hpp"
#include "pluginHost/remote/loader/loader.hpp"
#include "UniqueLibs/remote/profiles/profiles.hpp"
#include <qt_windows.h>
using namespace hc::remote;
int main(int argc, char **argv)
{
    QCoreApplication App(argc, argv);
    auto Api = LoadEngine();
    CHECK(Api);
    if (App.arguments().last() == "unit")
    {
        auto Entry = reinterpret_cast<HcSshEntry>(GetProcAddress(GetModuleHandleW(L"HyperSsh.dll"), "HcSshGetApi"));
        CHECK(Entry && !Entry(2, sizeof(HcSshApi)) && !Entry(1, 0));
        CHECK(!ManifestValid(R"({"id":"hc.builtin.ssh","abi":1,"library":"other.dll"})"));
        auto S = profiles::Defaults();
        auto A = profiles::NewItem("A", "a.invalid", "a"), B = profiles::Clone(A);
        A["jumpId"] = B["id"];
        B["jumpId"] = A["id"];
        S["items"] = QJsonArray{A, B};
        CHECK(profiles::Chain(S, A["id"].toString()).isEmpty());
        return 0;
    }
    QList<QByteArray> Pins;
    for (int I = 0; I < 2; ++I)
    {
        test::Server Server;
        CHECK(Server.Start());
        auto E = Api->create();
        CHECK(E);
        HcSshHop H{{"127.0.0.1", 9}, {"test", 4}, uint32_t(Server.port_)};
        HcSshCallbacks C{sizeof C, &Pins, [](void *) { return 0; },
                         [](void *P, uint32_t, HcSshBytes, HcSshBytes, HcSshBytes Pin) {
                             static_cast<QList<QByteArray> *>(P)->append(QByteArray(Pin.data, Pin.size));
                             return 0;
                         },
                         [](void *, uint32_t, void *) { return 0; }};
        auto Result = Api->connect(E, &H, 1, &C);
        Api->release(E);
        CHECK(Result == HC_SSH_HOST && Server.Count("password") == 0);
    }
    CHECK(Pins.size() == 2 && Pins.first() != Pins.last());
    return 0;
}
