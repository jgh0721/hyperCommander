#pragma once

/// 모듈
#include "../policy/policy.hpp"

namespace hc::remote::peer
{
// Bind after the file and job handlers. An empty pipe selects the existing
// local user or service indexer. Never start it on behalf of a remote user.
using IndexAuthority = std::function<std::shared_ptr<policy::Authority>(const Principal&)>;
void EnableIndex(Options& Config, IndexAuthority Find, QString Pipe = {});
}
