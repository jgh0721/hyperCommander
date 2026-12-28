#pragma once

/// 고유 라이브러리
#include "UniqueLibs/remote/panelLocation.hpp"
#include "UniqueLibs/workspace/workspaceState.hpp"

namespace hc::terminal {
// 프로필 전체나 셸의 제목을 받지 않는다. 원격 경로는 서버의 문자 집합과 무관하게 URI로 왕복한다.
inline workspace::Terminal CaptureTerminal(remote::Location At, const QString& ProfileName) {
    At.nesting_.clear();
    At.kind_ = storage::LocatorKind::Plugin;
    return {remote::panel::Id(At), remote::panel::Path(At), ProfileName};
}

inline std::optional<remote::Location> RestoreFolder(const workspace::Terminal& Value, const QJsonObject& Profile) {
    auto At = remote::panel::ParsePath(Value.folder_, remote::panel::Charset(Profile));
    if (!At || !At->nesting_.empty() || remote::panel::Id(*At) != Value.connection_) return {};
    return At;
}
}
