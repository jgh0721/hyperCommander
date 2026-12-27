#pragma once
#include "read.hpp"

namespace hc::remote
{
    // 비밀번호로 잠긴 압축 파일의 주소. 압축 속 압축이면 비어 있다.
    QString LockedArchive(const QString &Uri, bool Top = false);
    // 다른 PC의 압축 파일이 비밀번호를 요구했다. 이 PC에서 물어 그 PC에 알려 준 뒤 Again을 부른다.
    // Again은 요청을 다시 보내고, 아직도 잠겨 있으면 false를 준다. Started는 처음 요청을 보낸 시각이다.
    // 여러 요청이 한꺼번에 막혀도 창은 하나만 뜬다. 취소했거나 묻지 못했으면 그 이유를 돌려준다.
    std::optional<storage::Error> Unlock(const Endpoint &Server, const QString &Archive, const storage::OperationContext &Context,
        std::chrono::steady_clock::time_point Started, const std::function<bool()> &Again);
}
