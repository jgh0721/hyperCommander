#pragma once

/// 모듈
#include "HyperIndexer/content/contentQuery.hpp"

namespace hc::index::content::bench
{
    class MemoryIndex final : public QueryIndex
    {
    public:
        void Add(QString Normalized);
        void Seal();
        DocumentId DocumentCount() const override;
        DocumentId PostingCount(Gram Key) const override;
        bool VisitKeys(Gram First, Gram End, const std::function<bool(Gram)>& Visit) const override;
        bool ReadPostings(Gram Key, Postings& Output) const override;
        bool ReadPositions(Gram Key, DocumentId Document, std::vector<uint32_t>& Output) const override;
        std::optional<QString> ReadBody(DocumentId Document) const override;

        uint64_t Tokens() const { return tokens_; }
        uint64_t InitialTokens() const { return initialTokens_; }
        uint64_t PositionTokens() const { return positions_.size(); }
        uint64_t PostingRows() const { return postings_.size(); }
        uint64_t PositionBytes() const { return positionBytes_; }
        uint64_t BodyReads() const { return bodyReads_; }

    private:
        struct Entry { Gram key_; Posting posting_; };
        struct Position { Gram key_; DocumentId document_; uint32_t position_; };
        struct Range { Gram key_; size_t offset_; DocumentId count_; };

        using Lookup = std::vector<Range>::const_iterator;
        Lookup lowerKey(Gram Key) const;

        std::vector<QString> bodies_;
        std::vector<Entry> postings_;
        std::vector<Position> positions_;
        std::vector<Range> keys_;
        std::vector<Occurrence> occurrences_;
        uint64_t tokens_ = 0;
        uint64_t initialTokens_ = 0;
        uint64_t positionBytes_ = 0;
        mutable uint64_t bodyReads_ = 0;
    };
}
