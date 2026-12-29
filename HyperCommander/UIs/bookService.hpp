#pragma once

/// 고유 라이브러리
#include "UniqueLibs/books/core/library.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonObject>
#include <QTimer>

namespace hc::books
{
    class BookService final : public QObject
    {
        Q_OBJECT
    public:
        static BookService& Instance();
        static BookService* Existing();
        static void UseForTests(BookService* Value);
        static Settings Read();
        static bool Stage(const Settings& Value, QString& Error);
        static void Applied();
        static Settings Decode(const QJsonObject& Root);
        static QJsonObject Encode(const Settings& Value, QJsonObject Root = {});
        bool Save(const Settings& Value, QString& Error);
        Library* Store() const { return store_; }
        const Paths& Locations() const { return paths_; }
        const Settings& Current() const { return settings_; }
        const QHash<QString,int>& FolderCounts() const { return counts_; }
        const QList<FolderSuggestion>& Suggestions() const { return suggestions_; }
        const Listing& Catalog() const { return catalog_; }
        void Refresh();
        void FinishWrites();
        QString FolderStatus() const;
        RequestId Write(Change Value);
        explicit BookService(Paths Locations, Settings Initial, QObject* Parent, Library* Store = nullptr);
    signals:
        void flushing();
        void scansChanged();
        void settingsChanged();
        void catalogChanged();
        void suggestionsChanged();
        void failed(QString Error);
    private:
        void configure(Settings Value);
        Paths paths_;
        Settings settings_;
        Library* store_;
        Listing catalog_;
        QHash<QString,int> counts_;
        QList<FolderSuggestion> suggestions_;
        QSet<RequestId> writing_;
        QHash<QString,ScanStatus> folders_;
        QHash<QString,RequestId> running_;
        QTimer refresh_;
        RequestId query_ = 0, suggest_ = 0, configure_ = 0;
    };
}
