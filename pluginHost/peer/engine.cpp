#include "stdafx.h"
#include "peer.hpp"

/// 모듈
#include "pluginHost/remote/loader/loader.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <qt_windows.h>

namespace hc::remote::peer
{
const HcPeerApi* Engine()
{
    if (!LoadEngine()) return nullptr;
    auto Entry = reinterpret_cast<HcPeerEntry>(GetProcAddress(GetModuleHandleW(L"HyperSsh.dll"), "HcPeerGetApi"));
    const auto* A = Entry ? Entry(1, sizeof(HcPeerApi)) : nullptr;
    if (!A || A->version != 1 || A->size != sizeof *A || !A->serve || !A->connect || !A->open
        || !A->send || !A->receive || !A->release || !A->traffic || !A->connectError || !A->generate) return nullptr;
    return A;
}
}
