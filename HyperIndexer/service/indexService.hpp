#pragma once

namespace hc::index::service
{
    inline constexpr wchar_t ServiceName[] = L"HyperCommanderIndex";
    inline constexpr unsigned PrepareUpdate = 128;
    int RunService();
    // AcceptWritableRisk: 권한·소유자 사유(index-service-permissions·-owner)만 있는 설치도 등록하고 그 동의를 기록한다.
    int ChangeRegistration(bool Install, bool AcceptWritableRisk = false);
}
