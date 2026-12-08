#pragma once
#include <sqlite3.h>

namespace hc::index
{
    bool RegisterHangulTokenizer(sqlite3* Database);
}
