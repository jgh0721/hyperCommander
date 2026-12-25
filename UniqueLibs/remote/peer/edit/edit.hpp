#pragma once

/// 모듈
#include "../view/view.hpp"

namespace hc::remote::peer
{
// Register after the browse and job handlers. Patches require Manage on the current grant.
void EnableEdit(Options& Config, ViewAuthority Find);
}
