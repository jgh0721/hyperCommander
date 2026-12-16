#pragma once

#include "metaTypes.hpp"
#include <functional>
#include <QJsonObject>
#include "../storage/storage.hpp"

namespace hc::meta
{
    using CancelToken = std::stop_token;
    using StoreResult = storage::Result<storage::Unit>;

    std::optional<ReadResult> ReadCached(const QString& Database, const FileKey& Key, const QString& Engine);
    bool CacheRead(const QString& Database, const ReadResult& Result, const QString& Engine);

    class IMetaStore
    {
    public:
        virtual ~IMetaStore() = default;
        // One result per input in request order, including failures and cache misses.
        virtual QList<ReadResult> ReadBatch(const QList<FileKey>& Keys, const FieldScope& Scope, CancelToken Cancel) = 0;
        virtual QList<ReadResult> ReadFolder(const QString& Dir, CancelToken Cancel) = 0;
        virtual StoreResult Put(const ReadResult& Result) = 0;
        virtual StoreResult Move(const FileKey& From, const FileKey& To) = 0;
        virtual StoreResult Invalidate(const FileKey& Key) = 0;
    };

    struct CacheUsage {
        qint64 bytes_ = 0, files_ = 0;
    };

    struct CleanupCount {
        qint64 files_ = 0, artwork_ = 0;
    };

    struct StoreOptions {
        static StoreOptions FromCache(const QJsonObject& Cache);
        bool wal2_ = true;
        int busyMs_ = 2000;
        qint64 capacity_ = 1LL << 30;
        int missingDays_ = 30, offlineDays_ = 90;
        bool thumbnails_ = true;
        std::function<qint64()> now_ = [] { return QDateTime::currentSecsSinceEpoch(); };
    };

    class SqliteMetaStore final : public IMetaStore
    {
    public:
        SqliteMetaStore(QString Database, QString Engine, StoreOptions Options = {});
        QList<ReadResult> ReadBatch(const QList<FileKey>& Keys, const FieldScope& Scope = {}, CancelToken Cancel = {}) override;
        QList<ReadResult> ReadFolder(const QString& Dir, CancelToken Cancel = {}) override;
        StoreResult Put(const ReadResult& Result) override;
        StoreResult Move(const FileKey& From, const FileKey& To) override;
        StoreResult Invalidate(const FileKey& Key) override;
        QStringList RawFields();
        QByteArray Lookup(const QString& Source,const QString& Account,const QString& Lang,const QString& Query,qint64 Now);
        StoreResult PutLookup(const QString& Source,const QString& Account,const QString& Lang,const QString& Query,
            qint64 Now,qint64 Expires,const QByteArray& Json);
        void ScanFolder(const QString& Dir, const QStringList& Fields, CancelToken Cancel,
            const std::function<void(const ReadResult&)>& Visit);
        StoreResult PutBatch(const QList<ReadResult>& Results);
        StoreResult Clear();
        StoreResult MarkMissing(const FileKey& Key);
        std::optional<CacheUsage> Usage() const;
        StoreResult Maintain(qint64 Now, bool VerifyLocal = false, CleanupCount* Removed = nullptr);
        StoreResult PutThumbnail(const FileKey& Key, int Role, int Index, const QByteArray& Hash,
            int Width, int Height, const QString& Mime, const QByteArray& Encoded);
    private:
        QString database_, engine_;
        StoreOptions options_;
    };
}
