#pragma once
#include "commonLibs/meta/metaStore.hpp"
#include "commonLibs/columns/sortSnapshotSource.hpp"
#include <future>
#include <QJsonObject>

namespace hc::meta
{
    struct Request {
        QString path_;
        QByteArray identity_;
        quint64 size_ = 0;
        QDateTime modified_;
        std::optional<Revision> revision_;
    };

    struct Reply {
        ReadResult result_;
        bool cached_ = false, stored_ = false;
        int calls_ = 0, initialized_ = 0, released_ = 0;
    };

    struct ServiceOptions {
        int hosts_ = 2;
        bool memoryOnly_ = false;
        StoreOptions store_;
        std::function<void(quint32)> started_;
        std::function<void(quint64)> progress_;
        std::optional<QString> indexPipe_;
    };

    class Service final : public columns::ISortSnapshotSource
    {
    public:
        static constexpr int MaxPending = 4096;
        explicit Service(QString Config, ServiceOptions Options = {});
        ~Service();
        static std::shared_ptr<Service> Shared(const QString& Config, const QJsonObject& Tags = {});
        static void Shutdown();
        static void ReleaseIdle();
        static bool Current(const FileKey& Key);
        // One future per subscriber. A tab owns its stop source, never the process.
        // Projected jobs may be satisfied by hc-indexd. Full jobs include raw keys.
        using Ticket = std::shared_future<Reply>;
        QList<Ticket> RequestBatch(const QList<Request>& Files, const FieldScope& Scope = {},
            std::stop_token Stop = {}, quint64 Generation = 0);
        Result Build(const QString& Folder, const QStringList& Fields, const QVector<Entry>& Entries,
            std::stop_token Stop = {}) override;
        QStringList RawFields() const;
        void Invalidate();
        StoreResult ClearCache();
        StoreResult MaintainCache();
        struct Counters {
            quint64 started_ = 0, ipc_ = 0, merged_ = 0, hits_ = 0, pending_ = 0;
        };
        Counters Stats() const;

    private:
        struct State;
        std::unique_ptr<State> state_;
    };
}
