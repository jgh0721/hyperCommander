#pragma once
#include "builtinTag.hpp"
#include "pluginHost/pluginProcess.hpp"
#include "commonLibs/meta/metaTypes.hpp"

namespace hc::tag
{
    struct ReadItem {
        plugins::TagInput input_;
        meta::FileKey key_;
    };

    // Blocking adapter for a single batch. The caller keeps all handles open through return.
    struct ReadBatch {
        QList<meta::ReadResult> results_;
        int calls_ = 0, initialized_ = 0, released_ = 0, ipc_ = 0;
    };
    ReadBatch ReadHandles(const Options& Package, const QList<ReadItem>& Items, storage::OperationContext Context,
        const QString& Database, const std::function<void(quint32)>& Started = {});
}
