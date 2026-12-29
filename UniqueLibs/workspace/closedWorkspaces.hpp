#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "workspaceState.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QSet>

namespace hc::workspace {
struct RecoveryIds {
    QSet<QString> tabs_, viewers_;
};
RecoveryIds ClosedIds(const Session& Value);
// 남은 창이나 닫은 목록 어디에도 없는 것만 돌려준다. 지우기는 저장 성공 뒤에 한다.
RecoveryIds RememberClosed(Session& Value, ClosedWorkspace Item, int Limit);
RecoveryIds TrimClosed(Session& Value, int Limit);
RecoveryIds ClearClosed(Session& Value);
// 성공하면 workspaces_ 끝에 붙이고 새 창의 자리와 함께 돌려준다. 실패하면 목록을 그대로 둔다.
std::optional<ClosedWorkspace> ReopenClosed(Session& Value, int Index);
}
