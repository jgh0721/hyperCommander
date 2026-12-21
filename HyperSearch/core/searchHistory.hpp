#pragma once

/// 고유 라이브러리
#include "UniqueLibs/ProductDefaults_Search.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonObject>
#include <QStringList>

namespace hc::search
{
    struct SavedSearch {
        QString name_, query_, scope_;
        quint32 options_ = 0;
        bool content_ = false;
        bool operator==(const SavedSearch&) const = default;
    };

    class SearchHistory
    {
    public:
        enum class Event { Typed, Enter, Opened, Completed };
        explicit SearchHistory(int Limit = defaults::search::HistoryLimit) { SetLimit(Limit); }
        void SetLimit(int Limit);
        void Record(const QString& Query, Event Reason);
        void Clear() { recent_.clear(); }
        const QStringList& Recent() const { return recent_; }
        const QList<SavedSearch>& Saved() const { return saved_; }
        QString Save(SavedSearch Item, qsizetype Replace = -1);
        bool Move(qsizetype From, qsizetype To);
        bool Remove(qsizetype Index);
        QJsonObject ToJson() const;
        bool Load(const QJsonObject& Object);

    private:
        int limit_;
        QStringList recent_;
        QList<SavedSearch> saved_;
    };
}
