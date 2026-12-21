#pragma once

/// 고유 라이브러리
#include "UniqueLibs/tagSearchFilter.hpp"

namespace hc::search
{
    TagLookup OpenTagReader(const QString& Pipe, const QString& Config, const QJsonObject& Settings);
    bool SupportsTags(const index::SearchCapabilities& Caps);
}
