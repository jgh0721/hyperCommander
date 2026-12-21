#pragma once

/// 모듈
#include "contentTokenizer.hpp"

/// 고유 라이브러리
#include "UniqueLibs/indexSearchWire.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QRegularExpression>
#include <atomic>
#include <functional>
#include <optional>

namespace hc::index::content
{
    struct Posting
    {
        DocumentId document_;
        uint16_t mask_;
    };

    using Postings = std::vector<Posting>;
    using DocumentIds = std::vector<DocumentId>;

    enum class ContentBoundary { None, WordStart, WordEnd };

    // 같은 계획기는 정렬된 메모리 델타와 매핑된 세그먼트를 읽는다.
    // 문서 번호 범위는 [0, DocumentCount())이고 각 목록은 문서 번호 오름차순이다.
    class QueryIndex
    {
    public:
        virtual ~QueryIndex() = default;
        virtual DocumentId DocumentCount() const = 0;
        virtual DocumentId PostingCount(Gram Key) const = 0;
        virtual bool VisitKeys(Gram First, Gram End, const std::function<bool(Gram)>& Visit) const = 0;
        virtual bool ReadPostings(Gram Key, Postings& Output) const = 0;
        virtual bool ReadPositions(Gram Key, DocumentId Document, std::vector<uint32_t>& Output) const = 0;
        virtual std::optional<QString> ReadBody(DocumentId Document) const = 0;
    };

    struct QueryGram
    {
        Gram key_;
        uint32_t position_;
        uint16_t following_;
    };

    struct QueryPlan
    {
        QString text_;
        std::vector<CodePoint> initialPattern_;
        std::vector<QueryGram> terms_;
        Gram prefixEnd_ = 0;
        bool exactPositions_ = false;
        bool verifyText_ = false;
        std::optional<QRegularExpression> boundaryPattern_;
    };

    struct Candidates
    {
        DocumentIds documents_;
        bool exact_ = true;
    };

    struct QueryPage
    {
        DocumentIds rows_;
        uint64_t count_ = 0;
        bool approximate_ = false;
    };

    ContentBoundary TakeBoundary(QString& Query);
    SnippetRow Excerpt(QStringView Text, const QueryPlan& Plan, const std::atomic_bool& Cancel);
    QueryPlan PlanQuery(QStringView Input, ContentBoundary Boundary = ContentBoundary::None);
    std::optional<Candidates> FindCandidates(const QueryIndex& Index, const QueryPlan& Plan, const std::atomic_bool* Cancel = nullptr);
    std::optional<bool> ConfirmCandidate(const QueryIndex& Index, const QueryPlan& Plan, DocumentId Id);
    bool MatchCandidate(QStringView Text, const QueryPlan& Plan);
    // 호출자가 원하는 순서로 후보를 넘기며, 거짓 후보는 페이지 오프셋에도 포함하지 않는다.
    std::optional<QueryPage> VerifyPage(const QueryIndex& Index, const QueryPlan& Plan, const Candidates& Hits,
        uint64_t Offset, uint32_t Limit, const std::atomic_bool* Cancel = nullptr);
    std::optional<uint64_t> CountExact(const QueryIndex& Index, const QueryPlan& Plan, const Candidates& Hits,
        const std::atomic_bool* Cancel = nullptr);
}
