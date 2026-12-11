#pragma once

/// 모듈
#include "bodyStore.hpp"
#include "segment/segmentFile.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <atomic>

namespace hc::index::content
{
    struct PreparedContent
    {
        QByteArray body_, terms_;
        qsizetype expandedBytes_ = 0;
        uint64_t rows_ = 0;
    };

    std::optional<PreparedContent> PrepareContent(QStringView Normalized);

    class ContentSegmentWriter
    {
    public:
        explicit ContentSegmentWriter(const QString& WorkDirectory, uint32_t BufferRows = format::BuildPostingLimit);
        explicit ContentSegmentWriter(uint32_t MemoryRows);
        ~ContentSegmentWriter();
        bool Add(ContentId Id, QStringView Normalized);
        // Occurrences는 gram, position 순으로 정렬한 같은 본문의 토큰이다.
        bool AddPrepared(ContentId Id, QStringView Normalized, std::span<const Occurrence> Occurrences);
        bool AddPrepared(ContentId Id, const PreparedContent& Content);
        bool Finish(const QString& Path, std::span<const SegmentStreamSection> Extra = {}, const std::atomic_bool* Cancel = nullptr);
        bool WriteImage(QIODevice& Output, qsizetype Alignment, std::span<const SegmentStreamSection> Extra = {},
            const std::atomic_bool* Cancel = nullptr);
        uint32_t PeakBufferedRows() const;
        uint64_t PostingRows() const;
        static void CleanupAbandoned(const QString& WorkDirectory);
    private:
        struct State;
        std::unique_ptr<State> state_;
    };
}
