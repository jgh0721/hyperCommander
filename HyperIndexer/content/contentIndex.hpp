#pragma once
#include "UniqueLibs/indexSearchWire.hpp"
#include <QJsonObject>
#include <QThreadPool>
#include <QSet>
#include <atomic>
#include <mutex>
#include <functional>
#include <vector>

struct sqlite3;
namespace hc::index
{
    class ContentSnapshot
    {
        struct Row { quint64 size_, modified_; quint32 offset_; };
        std::vector<Row> rows_;
        QByteArray paths_;
        quint64 total_ = 0;
        friend class ContentIndex;
    public:
        SearchPage Page(quint32 Offset, quint32 Limit) const;
    };

    class ContentIndex
    {
    public:
        ContentIndex(const QString& Data, const QJsonObject& Config, const QStringList& IndexedRoots = {});
        ~ContentIndex();
        void Refresh(bool Rebuild = false);
        void Changed(const QStringList& Paths);
        std::optional<SearchPage> Search(const SearchRequest& Request, const std::atomic_bool& Cancel) const;
        std::optional<ContentSnapshot> Snapshot(const SearchRequest& Request, const std::atomic_bool& Cancel) const;
        QJsonObject Status() const;
    private:
        bool search(const SearchRequest& Request, const std::atomic_bool& Cancel, quint64& Total, quint64& Revision,
            const std::function<bool(const QString&, QByteArrayView, quint64, quint64)>& Append) const;
        void schedule();
        void work();
        bool update(sqlite3* Db, const QString& Path, bool Force);
        bool scan(sqlite3* Db, bool Rebuild);
        bool includes(const QString& Path) const;
        QString dbPath_, data_;
        QStringList roots_, excluded_;
        bool documents_ = false, text_ = true;
        qint64 maxBytes_ = 0;
        QThreadPool pool_;
        mutable std::mutex mutex_;
        QSet<QString> paths_;
        bool refresh_ = false, rebuild_ = false, running_ = false;
        std::atomic_bool stop_ = false, ready_ = false, failed_ = false;
        std::atomic<qint64> documentsCount_ = 0, updatedMs_ = 0;
        std::atomic<quint64> revision_ = 1;
    };
}
