#pragma once
#include "HyperCommanderBuiltInPlugin/HyperTag/builtin/tagReader.hpp"
#include "commonLibs/meta/metaStore.hpp"
#include <QMutex>

namespace hc::meta
{
    // A lane is owned by one worker from creation through process teardown.
    // The restart budget and revision quarantine are shared by all lanes.
    class TagHostPool final
    {
    public:
        struct Lane {
            std::unique_ptr<plugins::PluginProcess> host_;
            int calls_ = 0, initialized_ = 0, released_ = 0;
        };
        explicit TagHostPool(StoreOptions Options = {}) : options_(std::move(Options)) {}
        bool Allowed(const FileKey& Key, bool Died = false);
        void RecordDeath();
        tag::ReadBatch Read(Lane& Worker, const tag::Options& Package, const QList<tag::ReadItem>& Items,
            storage::OperationContext Context, const QString& Database,
            const std::function<void(quint32)>& Started = {}, bool Checked = true);

    private:
        StoreOptions options_;
        QMutex mutex_;
        QHash<QByteArray,QPair<int,qint64>> files_;
        QList<qint64> deaths_;
    };
}
