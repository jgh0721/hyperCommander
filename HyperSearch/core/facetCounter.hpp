#pragma once

/// 고유 라이브러리
#include "UniqueLibs/indexSearchWire.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHash>
#include <QSet>

namespace hc::search
{
    struct FacetOption {
        QString id_, label_, expression_;
        bool enabled_ = true;
        // 이 번호의 PC에서 온 행만 센다. 조건식이 비면 그 PC의 모든 행이다.
        std::optional<quint32> source_ = {};
        bool operator==(const FacetOption&) const = default;
    };
    struct FacetGroup {
        QString id_, title_, key_, chip_;
        bool multi_ = true;
        QList<FacetOption> options_;
        bool enabled_ = true;
        bool operator==(const FacetGroup&) const = default;
    };
    using Facets = QList<FacetGroup>;
    using Selection = QHash<QString, QSet<QString>>;
    Facets DefaultFacets(const QList<QPair<QString, QString>>& Volumes = {});
    struct FacetCounts {
        QList<qsizetype> rows_;
        QHash<QString, QHash<QString, qsizetype>> counts_;
        bool partial_ = false;
        QString Display(const QString& Group, const QString& Option) const;
    };

    class FacetCounter
    {
    public:
        explicit FacetCounter(Facets Groups) : groups_(std::move(Groups)) {}
        void Toggle(const QString& Group, const QString& Option);
        const Selection& Selected() const { return selected_; }
        FacetCounts Count(const QList<index::SearchRow>& Rows, bool Complete) const;
    private:
        Facets groups_;
        Selection selected_;
    };
}
