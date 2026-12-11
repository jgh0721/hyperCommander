#include "stdafx.h"
#include "contentMemoryIndex.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <algorithm>
#include <tuple>

namespace hc::index::content::bench
{
    namespace
    {
        uint32_t varintBytes(uint32_t Value)
        {
            uint32_t Bytes = 1;
            while (Value >= 128) {
                Value >>= 7;
                ++Bytes;
            }
            return Bytes;
        }
    }

    void MemoryIndex::Add(QString Normalized)
    {
        const auto Id = DocumentCount();
        Tokenize(Normalized, occurrences_);
        tokens_ += occurrences_.size();
        std::sort(occurrences_.begin(), occurrences_.end(), [](Occurrence A, Occurrence B) {
            return std::tie(A.gram_, A.position_) < std::tie(B.gram_, B.position_);
        });
        for (size_t I = 0; I < occurrences_.size();) {
            const auto Key = occurrences_[I].gram_;
            const bool HasPositions = HasInitialPositions(Key);
            uint16_t Mask = 0;
            uint32_t Previous = 0;
            const auto Start = I;
            do {
                const auto& Occurrence = occurrences_[I++];
                Mask |= Occurrence.mask_;
                if (HasPositions) {
                    positions_.push_back({Key, Id, Occurrence.position_});
                    positionBytes_ += varintBytes(Occurrence.position_ - Previous);
                    Previous = Occurrence.position_;
                }
            } while (I < occurrences_.size() && occurrences_[I].gram_ == Key);
            if (Key & InitialGram) initialTokens_ += I - Start;
            if (HasPositions) positionBytes_ += varintBytes(uint32_t(I - Start));
            postings_.push_back({Key, {Id, Mask}});
        }
        bodies_.push_back(std::move(Normalized));
    }

    void MemoryIndex::Seal()
    {
        std::sort(postings_.begin(), postings_.end(), [](const Entry& A, const Entry& B) {
            return std::tie(A.key_, A.posting_.document_) < std::tie(B.key_, B.posting_.document_);
        });
        std::sort(positions_.begin(), positions_.end(), [](const Position& A, const Position& B) {
            return std::tie(A.key_, A.document_, A.position_) < std::tie(B.key_, B.document_, B.position_);
        });
        keys_.clear();
        for (size_t I = 0; I < postings_.size();) {
            const auto Key = postings_[I].key_;
            const auto Start = I++;
            while (I < postings_.size() && postings_[I].key_ == Key) ++I;
            keys_.push_back({Key, Start, DocumentId(I - Start)});
        }
    }

    MemoryIndex::Lookup MemoryIndex::lowerKey(Gram Key) const
    {
        return std::lower_bound(keys_.begin(), keys_.end(), Key, [](const Range& Row, Gram Value) { return Row.key_ < Value; });
    }

    DocumentId MemoryIndex::DocumentCount() const { return DocumentId(bodies_.size()); }

    DocumentId MemoryIndex::PostingCount(Gram Key) const
    {
        const auto Row = lowerKey(Key);
        return Row != keys_.end() && Row->key_ == Key ? Row->count_ : 0;
    }

    bool MemoryIndex::VisitKeys(Gram First, Gram End, const std::function<bool(Gram)>& Visit) const
    {
        for (auto It = lowerKey(First); It != keys_.end() && It->key_ < End; ++It)
            if (!Visit(It->key_)) return false;
        return true;
    }

    bool MemoryIndex::ReadPostings(Gram Key, Postings& Output) const
    {
        Output.clear();
        const auto Row = lowerKey(Key);
        if (Row == keys_.end() || Row->key_ != Key) return true;
        Output.reserve(Row->count_);
        for (size_t I = Row->offset_; I < Row->offset_ + Row->count_; ++I)
            Output.push_back(postings_[I].posting_);
        return true;
    }

    bool MemoryIndex::ReadPositions(Gram Key, DocumentId Document, std::vector<uint32_t>& Output) const
    {
        Output.clear();
        const auto Value = std::tuple(Key, Document);
        auto It = std::lower_bound(positions_.begin(), positions_.end(), Value, [](const Position& Row, auto Want) {
            return std::tie(Row.key_, Row.document_) < Want;
        });
        for (; It != positions_.end() && It->key_ == Key && It->document_ == Document; ++It)
            Output.push_back(It->position_);
        return true;
    }

    std::optional<QString> MemoryIndex::ReadBody(DocumentId Document) const
    {
        if (Document >= bodies_.size()) return std::nullopt;
        ++bodyReads_;
        return bodies_[Document];
    }
}
