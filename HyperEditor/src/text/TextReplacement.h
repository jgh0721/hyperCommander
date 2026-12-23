#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일
#include "text/TextSnapshotSearch.h"

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class ScintillaQtDirectBackend;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <memory>

// "Replace all" in two parts. A worker thread finds the matches and builds the finished text; the UI thread then
// replaces them in short steps. All steps are one undo step, and listeners of the editor hear of a single edit.
class TextReplacement final
{
public:
    // Worker thread. Null when nothing matched or Handle was stopped. An expression that fails ends the list there,
    // as in the editor. Throws std::bad_alloc.
    static std::shared_ptr<TextReplacement> Prepare(const TextSnapshotSearch& Search, qint64 Start, qint64 End,
        const QByteArray& New, const TextSnapshotSearch::Control& Handle);

    // Bytes the text grows by; negative when it shrinks.
    qint64 Growth() const { return growth_; }
    std::size_t Count() const { return list_.ranges_.size(); }
    int Percent() const { return int(next_ * 100 / Count()); }
    // Where a position of the old text is after Finish(). OnRight: it stays behind text inserted at it.
    qint64 Map(qint64 Position, bool OnRight) const;

    // UI thread. Editor holds the text of Search and refuses edits until Finish() or Cancel(); both leave it writable.
    void Begin(ScintillaQtDirectBackend& Editor);
    // False when the text is not what the steps so far make of it; only Cancel() may follow then.
    bool Intact() const;
    bool OutOfMemory() const;
    // Works for about BudgetMs. True when every match is replaced.
    bool Step(qint64 BudgetMs);
    void Finish();
    // Takes everything back, the selection and the scroll position too.
    void Cancel();

private:
    TextSnapshotSearch::Replacements list_;
    hc::document::TextSnapshot after_;
    qint64 growth_ = 0;
    qint64 units_ = 0; // growth in UTF-16 units
    ScintillaQtDirectBackend* editor_ = nullptr;
    std::size_t next_ = 0;
    qint64 shift_ = 0, length_ = 0;
    QByteArray selections_;
    qintptr firstRow_ = 0, xOffset_ = 0;
};
