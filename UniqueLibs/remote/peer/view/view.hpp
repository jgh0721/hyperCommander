#pragma once

/// 모듈
#include "../policy/policy.hpp"

namespace hc::remote::peer
{
// 파일·작업 처리기를 연결한 다음에 등록한다. 각 요청마다 현재 등록을 다시 확인한다.
using ViewAuthority = std::function<std::shared_ptr<policy::Authority>(const Principal&)>;
void EnableView(Options& Config, ViewAuthority Find);
}
