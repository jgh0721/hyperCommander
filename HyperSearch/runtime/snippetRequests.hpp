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
        // Source의 행만 맡는다. 다른 PC의 같은 경로를 이 PC의 색인기에 묻지 않는다.
        explicit SnippetRequests(OpenIndex Open, QObject* Parent = nullptr, quint32 Source = 0);
        ~SnippetRequests() override;
        void Visible(const Query& Search, const QList<index::SearchRow>& Rows, int First, int Last, bool Supported);
        index::SnippetRow At(int Row) const;

    signals:
        void changed();

    private:
        using Key = QPair<QString,quint64>;
        void request();
        OpenIndex open_;
        quint32 source_;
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
