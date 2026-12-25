#pragma once

/// 모듈
#include "indexSession.hpp"
#include "core/facetCounter.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <map>

namespace hc::remote { class Client; }

namespace hc::search
{
    // Each cursor opens its own verified relay on the worker thread. No local fallback.
    OpenIndex PeerIndex(std::shared_ptr<remote::Client> Control, QString Config, QString Pc, QJsonObject Tags = {});

    class MultiIndexSession final : public QObject
    {
        Q_OBJECT
    public:
        struct Source {
            QString pc_; // Empty only for this computer.
            OpenIndex open_;
            std::optional<QString> scope_;
            quint32 number_ = 0; // Stamped on every row this computer returns.
        };
        struct RowKey {
            QString pc_, path_;
            quint32 occurrence_ = 0;
            bool operator==(const RowKey&) const = default;
        };
        explicit MultiIndexSession(QObject* Parent = nullptr);
        ~MultiIndexSession() override;

        // A single local source retains its native paging, timing and cache.
        void Search(SearchInput Input, QList<Source> Sources, int DelayMs = 180);
        void Cancel();
        // One viewport request advances at most one ready cursor.
        bool CanNext() const { return nextSource() != nullptr; }
        void Next();
        // Rows before the earliest page boundary. A later page can only be inserted behind them.
        qsizetype Ready() const;
        // First position whose row changed since the previous call. Appending does not count.
        qsizetype TakeChanged();
        IndexSession* LocalOnly() const;
        IndexSession* Session(const QString& Pc) const;
        void SetConnected(const QString& Pc, bool Connected);
        void Retry(const QString& Pc, bool Start = false);
        qsizetype Size() const;
        quint64 Total() const;
        qsizetype Rows(const QString& Pc) const;
        bool Complete() const;
        const index::SearchRow& At(qsizetype Row) const;
        RowKey Key(qsizetype Row) const;
        bool Stale(qsizetype Row) const;
        FacetCounts Count(const FacetCounter& Filter) const;

        // Capture before applying insertions. Inset is the pixel offset within the first visible row.
        void Remember(qsizetype Selected, qsizetype Top, int Inset);
        qsizetype Selected() const;
        qsizetype Top() const;
        int Inset() const { return inset_; }

    signals:
        void changed();
        void sourceChanged(const QString& Pc);

    private:
        struct Cursor {
            QString pc_;
            quint32 number_ = 0;
            int rank_ = 0;
            qsizetype last_ = 0;
            IndexSession* session_ = nullptr;
            QList<index::SearchRow> rows_;
            bool stale_ = false, offline_ = false;
        };
        struct Ref {
            const Cursor* source_;
            qsizetype row_;
            const index::SearchRow& Value() const { return source_->rows_.at(row_); }
        };
        const Cursor* edge() const;
        IndexSession* nextSource() const;
        bool before(const Ref& A, const Ref& B) const;
        void reset();
        void receive(Cursor& Source);
        void append(Cursor& Source, bool Replace);
        qsizetype find(const RowKey& Target) const;
        SearchInput input_;
        std::map<QString, Cursor> sources_;
        QList<Ref> order_;
        RowKey selected_, top_;
        int inset_ = 0;
        quint64 generation_ = 0;
        qsizetype changed_ = 0;
    };
}
