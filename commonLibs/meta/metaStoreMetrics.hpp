#pragma once

#include <utility>

namespace hc::meta
{
    // Validation build only. Count attempts before touching the filesystem,
    // including opens which fail before a SQLite connection is established.
    std::pair<int,int> StoreThreadCounts();
}
