#pragma once

// Microsoft Defender 바이러스 백신의 프로세스 예외(ExclusionProcess) 조회·등록. WMI root\Microsoft\Windows\Defender의
// MSFT_MpComputerStatus(상태, 일반 권한으로 읽힘)와 MSFT_MpPreference(예외 목록·Add·Remove, 관리자 또는 SYSTEM 권한)를 쓴다.
// 일반 권한으로는 예외 목록을 읽을 수 없다(Defender가 "N/A: Must be an administrator ..."를 돌려준다).

#include <cstdint>
#include <optional>
#include <string>

namespace hc::system {

enum class DefenderAvailability : uint8_t
{
    Active,     // Defender 바이러스 백신이 실시간으로 동작 중
    Passive,    // 설치돼 있지만 다른 백신이 대신한다(수동·EDR 차단 모드) 또는 꺼져 있다
    Absent,     // Defender WMI 이름공간이나 상태 클래스가 없다(제거됨·다른 백신만 있음)
    Unknown     // 조회 실패
};

struct DefenderStatus
{
    DefenderAvailability availability = DefenderAvailability::Unknown;
    std::wstring mode;          // AMRunningMode("Normal", "Passive Mode" …), 알 수 없으면 비어 있다
    uint32_t error = 0;         // 조회 실패 HRESULT
};

DefenderStatus QueryDefenderStatus();

// ExclusionProcess에 Image(전체 경로)가 있는가. 관리자·SYSTEM 권한이 아니면 목록이 가려져 nullopt다.
std::optional<bool> DefenderProcessExcluded( const std::wstring& Image, uint32_t* Error = nullptr );

// MSFT_MpPreference.Add / Remove로 ExclusionProcess에 Image 하나를 넣거나 뺀다. 성공이면 0, 아니면 HRESULT 또는 WMI 반환 값.
uint32_t SetDefenderProcessExclusion( const std::wstring& Image, bool Add );

} // namespace hc::system
