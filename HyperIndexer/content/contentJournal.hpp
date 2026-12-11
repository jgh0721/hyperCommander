#pragma once

/// 모듈
#include "contentFormat.hpp"
#include "segment/segmentFile.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QByteArrayView>
#include <QString>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace hc::index::content
{
    struct ContentCursor
    {
        uint64_t journalId_ = 0;
        uint64_t usn_ = 0;
        bool operator==(const ContentCursor&) const = default;
    };

    enum class CommitStage { HeaderWritten, BeforeFlush, BaseWritten, RunWritten };
    using CommitObserver = std::function<void(CommitStage)>;

    struct ContentJournalRecord
    {
        format::RecordHeader header_{};
        uint64_t start_ = 0, extent_ = 0;
        std::shared_ptr<const SegmentMapping> mapping_;
        std::optional<format::JournalRun> run_;
        ContentCursor EndCursor() const
        {
            return run_ ? ContentCursor{run_->journalId_, run_->usn_} : ContentCursor{header_.journalId_, header_.usn_};
        }
    };

    std::vector<size_t> ActiveContentRecords(std::span<const ContentJournalRecord> Records);
    std::optional<uint32_t> JournalRunFingerprint(QIODevice& File);

    class ContentJournal
    {
    public:
        explicit ContentJournal(QString Path);
        ~ContentJournal();
        std::optional<std::vector<ContentJournalRecord>> Open();
        std::optional<ContentJournalRecord> Append(format::RecordKind Kind, uint64_t Generation, ContentCursor Cursor,
            QByteArrayView Payload = {}, const CommitObserver& Observe = {});
        bool Rewrite(std::span<ContentJournalRecord> LiveRecords);
        QString RunPath(uint64_t File) const;
        uint64_t Bytes() const;
        uint64_t Sequence() const;
        ContentCursor Cursor() const;
    private:
        struct State;
        std::unique_ptr<State> state_;
    };
}
