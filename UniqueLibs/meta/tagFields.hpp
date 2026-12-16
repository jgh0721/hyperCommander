#pragma once
#include "commonLibs/columns/valueCache.hpp"
#include <stop_token>
#include "commonLibs/meta/metaTypes.hpp"

namespace hc::filetools { struct Entry; }

namespace hc::columns {
    FieldValues TagCells(const meta::ReadResult& Result, const QStringList& Projection = {});
    struct TagReadStats {
        int calls_ = 0, initialized_ = 0, released_ = 0;
        bool cached_ = false, stored_ = false;
    };
    FieldValues ReadTagFields(const QString& Path, const QString& Config, std::stop_token Stop, TagReadStats* Stats = nullptr,
        const filetools::Entry* Expected = nullptr);
}
