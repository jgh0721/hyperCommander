#pragma once
#include "directoryCollector.hpp"

namespace hc::index
{
    bool CollectNtfs(const QString& Root, const ScopeRules& Rules, CollectedTree& Tree, const std::atomic_bool& Stop);
}
