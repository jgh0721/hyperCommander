#pragma once
#include "valueCache.hpp"
#include <stop_token>

namespace hc::columns
{
    class ISortSnapshotSource
    {
    public:
        struct Entry { QString name_; ValueRevision revision_; };
        struct Result { QHash<int, FieldValues> values_; QVector<int> misses_; };
        virtual ~ISortSnapshotSource() = default;
        virtual Result Build(const QString& Folder, const QStringList& Fields, const QVector<Entry>& Entries,
            std::stop_token Stop) = 0;
    };
}
