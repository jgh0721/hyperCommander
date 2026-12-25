#pragma once

/// 모듈
#include "facetCounter.hpp"
#include "querySyntax.hpp"
#include "searchHistory.hpp"

namespace hc::search
{
    struct Completion {
        QString group_, badge_, label_, description_;
        Range highlight_;
        QString insert_, jumpPath_;
        bool disabled_ = false, whole_ = false, keep_ = false;
        qsizetype cursor_ = 0, savedIndex_ = -1;
        quint32 jumpSource_ = 0; // jumpPath_가 있는 PC. 두 PC에 같은 경로가 있을 수 있다.
    };
    struct CountPlan {
        enum class Method { None, Totals, MediaStream, VisibleRows };
        Method method_ = Method::None;
        struct Candidate { qsizetype item_; Query query_; };
        QList<Candidate> candidates_;
        Query stream_;
        quint64 generation_ = 0;
        QString scope_, tagPrefix_;
        bool visibleOnly_ = true;
        static constexpr int DelayMs = 100, MaxCandidates = 7, Limit = 1, BudgetMs = 1500;
        QList<index::SearchRequest> Requests() const;
        QString Display(qsizetype Count, bool Exhausted) const;
    };
    struct Suggestions {
        Range replacement_;
        QList<Completion> items_;
        CountPlan counts_;
        std::optional<Range> Selectable() const;
        QString Apply(const QString& Source, const Completion& Choice) const;
    };
    struct CompletionInput {
        QString source_, scope_;
        qsizetype cursor_ = -1;
        quint32 options_ = 0;
        quint64 generation_ = 0;
        bool composing_ = false, content_ = false, forced_ = false;
        bool shortcuts_ = true, showCounts_ = true, hideInaccessible_ = true, tagsAvailable_ = true;
        int limit_ = defaults::search::CandidateLimit;
        // 받은 공개 행만 전달한다. 파일 시스템 열거나 태그를 읽는 작업은 여기서 하지 않는다.
        QList<index::SearchRow> rows_;
        // 제공자가 제시할 필드를 좁힐 수 있다. 비어 있으면 실제 전체 스키마를 사용한다.
        QStringList fields_;
        QHash<QString, QStringList> tagValues_;
        SearchHistory history_;
        Facets facets_ = DefaultFacets();
    };
    Suggestions Suggest(const CompletionInput& Input);
}
