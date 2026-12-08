#pragma once
#include "updatePromotion.hpp"
#include <functional>

namespace hc::update
{
    // 이 설치 경로로 등록된 색인 서비스의 종류.
    // Protected: 관리자 보호 설치. hc-indexd.exe 교체는 128 정지 → 승격 --promote → 재시작.
    // AcceptedWritable: 일반 사용자가 바꿀 수 있지만(쓰기 권한·소유자) 등록 때 위험 동의가 기록된 설치.
    //   폴더에 쓸 수 있으므로 일반 권한으로 128 정지 → 일반 파일 교체(새 파일은 이 사용자 소유) → 재시작.
    enum class IndexServiceKind { None, Protected, AcceptedWritable };
    enum class IndexServiceStep { Replace, Elevate, StopService };

    // PromoteRootFiles가 hc-indexd.exe를 바꿀 때 고르는 경로. ServiceRunning은 SCM의 상태다(STOPPED가 아니면 true).
    // 실행 이미지로 판단하지 않는다: 같은 설치의 다른 계정 사용자 모드 색인기도 같은 이름으로 보이기 때문이다.
    inline IndexServiceStep PlanIndexServiceUpdate(IndexServiceKind Kind, bool ServiceRunning, bool Elevated)
    {
        switch (Kind) {
        case IndexServiceKind::Protected: return Elevated ? IndexServiceStep::Replace : IndexServiceStep::Elevate;
        case IndexServiceKind::AcceptedWritable: return ServiceRunning ? IndexServiceStep::StopService : IndexServiceStep::Replace;
        case IndexServiceKind::None: break;
        }
        return IndexServiceStep::Replace;
    }

    // 서비스 정지 뒤(또는 서비스가 없을 때) hc-indexd.exe 이미지를 아직 쓰는 프로세스를 어떻게 다룰지.
    // OwnInstance: 이 사용자의 사용자 모드 색인기(경로를 조회할 수 있음), AnyInstance: 이름만 보이는 다른 계정 포함.
    // 이 사용자 인스턴스는 파이프로 닫는다. 위험 동의한 쓰기 가능 설치에서 다른 계정만 남았으면 옛 파일을 옆으로
    // 옮기고 새 파일을 둔다(기다리지 않고, 서비스를 멈춘 채 두지 않는다). 보호 설치는 서명 배치가 판정한다.
    enum class IndexImageStep { Place, PlaceAside, CloseUserInstance };
    inline IndexImageStep PlanIndexImage(IndexServiceKind Kind, bool ServiceStopped, bool OwnInstance, bool AnyInstance)
    {
        if (Kind == IndexServiceKind::Protected && ServiceStopped) return IndexImageStep::Place;
        if (Kind == IndexServiceKind::AcceptedWritable && ServiceStopped)
            return OwnInstance ? IndexImageStep::CloseUserInstance : AnyInstance ? IndexImageStep::PlaceAside : IndexImageStep::Place;
        return AnyInstance ? IndexImageStep::CloseUserInstance : IndexImageStep::Place;
    }

    // The SCM registration is matched against the complete command registered by this product.
    // A registered installation that is neither protected nor an accepted writable one throws its index-service-* reason.
    // Every function below takes Root in any spelling of the installation folder: '/' or '\\' separators, letter
    // case and a trailing separator do not matter (the controller keeps its root with '/' separators).
    bool MatchesServiceCommand(const Path& Root, std::wstring_view Registered);
    IndexServiceKind InstalledIndexService(const Path& Root);
    bool IndexServiceStopped(const Path& Root);
    PromotionResult UpdateStoppedIndexService(const Path& Root, const std::function<PromotionResult()>& Promote);


    // 쓰기 가능 설치의 서비스는 제품 DLL을 쓰고 있고 이 세션에 띄운 evbridge도 설치 폴더에서 실행되므로, 전체
    // 업데이트의 프로세스 검사 전에 128로 멈춘다(서비스는 STOPPED 보고 전에 브리지를 끝낸다). 다시 시작한 HC가
    // 승격을 마친 뒤 시작한다(HKCU 표식). 멈추지 않았으면 false. 128을 보낸 뒤 실패하면 바로 다시 시작하고,
    // 그것도 실패하면 표식을 남긴 채 update-index-service-* 예외를 던진다.
    bool StopWritableIndexServiceForUpdate(const Path& Root);
    // 표식이 이 설치를 가리키면 서비스를 시작한다. 표식은 RUNNING을 확인한 뒤에만 지워, 실패하면 다음 HC
    // 시작이 다시 시도한다. 서비스가 없을 때(ERROR_SERVICE_DOES_NOT_EXIST)만 지운다: 다른 명령으로 등록된
    // 서비스나 그 밖의 실패는 표식을 남긴다. 예외를 던지지 않는다.
    bool RestartIndexServiceAfterUpdate(const Path& Root);
    // HKCU 재시작 표식이 남아 있는지(시험·진단용).
    bool IndexRestartMarked();
}
