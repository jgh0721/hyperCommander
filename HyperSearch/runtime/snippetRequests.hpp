#pragma once

/// 모듈
#include "indexSession.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCache>

namespace hc::search
{
    class SnippetRequests final : public QObject
    {
        Q_OBJECT
    public:
        explicit SnippetRequests(OpenIndex Open, QObject* Parent = nullptr);
        ~SnippetRequests() override;
        void Visible(const Query& Search, const QList<index::SearchRow>& Rows, int First, int Last, bool Supported);
        index::SnippetRow At(int Row) const;

    signals:
        void changed();

    private:
        using Key = QPair<QString,quint64>;
        void request();
        OpenIndex open_;
        QTimer quiet_;
        std::stop_source stop_;
        QString phrase_;
        quint32 options_ = 0;
        bool supported_ = true;
        QMap<int,Key> visible_;
        QMap<int,index::SnippetRow> cells_;
        QCache<Key,index::SnippetRow> cache_{512};
    };
}
