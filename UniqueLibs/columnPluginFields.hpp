#pragma once
#include "commonLibs/columns/columnQueryEngine.hpp"
#include "commonLibs/columns/builtInColumns.hpp"
namespace hc::columns { class ISortSnapshotSource; }
namespace hc::columns {
    // GUI facade publishes immutable catalog snapshots. All host calls run on workers.
    class PluginFields final : public QObject {
        Q_OBJECT
    public:
        static PluginFields& Instance();
        void Refresh();
        void RefreshIfChanged();
        QVector<FieldDefinition> Fields() const;
        std::shared_ptr<ISortSnapshotSource> SnapshotSource() const;
        bool Descending(const QString& Field) const;
        QueryEngine::TagLoader TagLoader() const;
        QueryEngine::Loader Loader(bool Explicit = false) const;
        QString Status() const { return status_; }
    signals:
        void Changed();
    private:
        explicit PluginFields(QObject* Parent);
        struct State;
        std::shared_ptr<State> state_;
        QString status_;
        QByteArray configuration_;
        bool busy_ = false, refreshAgain_ = false;
    };
}
