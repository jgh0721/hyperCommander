#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QDir>
#include <QScopeGuard>
#include <optional>
#include <qt_windows.h>
#include <netfw.h>
#include <wrl/client.h>

#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "ole32.lib")

namespace hc::remote::admin
{
// Query the rules for this installation, independent of the Windows UI language.
// With port zero, report any leftover inbound rule, including a disabled one.
inline std::optional<bool> RulesPresent(quint16 Port, bool Internet)
{
    using Microsoft::WRL::ComPtr;
    const auto Init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(Init) && Init != RPC_E_CHANGED_MODE) return {};
    auto Finish = qScopeGuard([&] { if (SUCCEEDED(Init)) CoUninitialize(); });
    ComPtr<INetFwPolicy2> Policy;
    ComPtr<INetFwRules> Rules;
    ComPtr<IUnknown> Items;
    ComPtr<IEnumVARIANT> List;
    if (FAILED(CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Policy)))
        || FAILED(Policy->get_Rules(&Rules)) || FAILED(Rules->get__NewEnum(&Items)) || FAILED(Items.As(&List))) return {};
    auto Root = QCoreApplication::applicationDirPath() + "/";
    bool Tcp = false, Udp = false;
    for (;;) {
        VARIANT Item{};
        auto Free = qScopeGuard([&] { VariantClear(&Item); });
        auto Next = List->Next(1, &Item, nullptr);
        if (Next == S_FALSE) break;
        if (Next != S_OK || Item.vt != VT_DISPATCH || !Item.pdispVal) return {};
        ComPtr<INetFwRule> Rule;
        if (FAILED(Item.pdispVal->QueryInterface(IID_PPV_ARGS(&Rule)))) return {};
        auto Read = [&](auto Get) {
            BSTR Value = nullptr;
            auto Release = qScopeGuard([&] { SysFreeString(Value); });
            return SUCCEEDED((Rule.Get()->*Get)(&Value)) && Value ? QString::fromWCharArray(Value) : QString();
        };
        if (Read(&INetFwRule::get_Name) != "HyperCommander Peer") continue;
        NET_FW_RULE_DIRECTION Direction{};
        if (FAILED(Rule->get_Direction(&Direction)) || Direction != NET_FW_RULE_DIR_IN) continue;
        auto Path = QDir::fromNativeSeparators(Read(&INetFwRule::get_ApplicationName));
        const bool Host = !Path.compare(Root + "hc-plugin-host-x64.exe", Qt::CaseInsensitive);
        if (!Host && Path.compare(Root + "HyperCommander.exe", Qt::CaseInsensitive)) continue;
        if (!Port) return true;
        long Protocol{};
        NET_FW_ACTION Action{};
        VARIANT_BOOL Enabled{};
        if (FAILED(Rule->get_Protocol(&Protocol)) || FAILED(Rule->get_Action(&Action))
            || FAILED(Rule->get_Enabled(&Enabled))) return {};
        if (!Enabled || Action != NET_FW_ACTION_ALLOW || Read(&INetFwRule::get_LocalPorts) != QString::number(Port)) continue;
        auto Scope = Read(&INetFwRule::get_RemoteAddresses);
        if (Host && Protocol == NET_FW_IP_PROTOCOL_TCP && !Scope.compare(Internet ? "*" : "LocalSubnet", Qt::CaseInsensitive)) Tcp = true;
        if (!Host && Protocol == NET_FW_IP_PROTOCOL_UDP && !Scope.compare("LocalSubnet", Qt::CaseInsensitive)) Udp = true;
    }
    return Tcp && (!Internet || Udp);
}
}
