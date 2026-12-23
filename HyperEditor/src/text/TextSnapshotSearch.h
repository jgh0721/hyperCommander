#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/document/textSnapshot.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <QtGlobal>
#include <atomic>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// Find, count and replacement lists over an immutable text snapshot, without the editor and its document.
//
// Matches are those of SCI_SEARCHINTARGET with the same flags and range. Plain text is searched by Scintilla itself in
// small documents that hold one window of the text each; a regular expression runs line by line, as Scintilla does, but
// reads the snapshot, so a line of any length is searched as a whole. What differs from the editor:
// - A match of a plain, case-sensitive search never reaches past the end of the range. Scintilla may return one that
//   begins inside the range and ends behind it.
// - Empty matches of a regular expression are passed over in both directions, as the find bar does going forward.
// - The word characters are Scintilla's defaults, and the text is UTF-8.
//
// Construct the object on the UI thread: the first one fills Scintilla's shared case tables. The search functions block
// their caller and belong on a worker thread unless the range is short; they start up to three helpers of their own and
// are done with them when they return. They throw when memory runs out. They change nothing, so several threads may search with one object.
class TextSnapshotSearch final
{
public:
    struct Query
    {
        QByteArray text_; // UTF-8
        int flags_ = 0;   // SCFIND_MATCHCASE, SCFIND_WHOLEWORD, SCFIND_WORDSTART, SCFIND_REGEXP | SCFIND_CXX11REGEX
    };
    struct Range
    {
        qint64 start_ = 0, end_ = 0;
        bool operator==(const Range&) const = default;
    };
    struct Match
    {
        qint64 start_ = -1, end_ = -1;
        int line_ = 0; // 0-based line of start_
        bool Found() const { return start_ >= 0; }
    };
    // Failed: the expression is not valid, or it needs too many steps on some line. Matches before that line are
    // still reported, as in the editor.
    enum class Status { Complete, Cancelled, Failed };
    struct Control
    {
        std::stop_token stop_;
        std::atomic<qint64>* done_ = nullptr; // grows by the bytes that were searched
    };
    struct FindResult
    {
        Status status_ = Status::Complete;
        Match match_;
    };
    struct CountResult
    {
        Status status_ = Status::Complete;
        qint64 count_ = 0;
    };
    // The matches of a range and what replaces them, in document order and without overlap.
    struct Replacements
    {
        Status status_ = Status::Complete;
        std::vector<Range> ranges_;
        std::string text_;             // the replacement, or those of all matches in a row
        std::vector<qint64> textEnds_; // end of each replacement in text_; empty when all are the same
        std::string_view TextAt(std::size_t Index) const;
    };

    // Excluded holds matches to pass over, in any order.
    TextSnapshotSearch(hc::document::TextSnapshot Text, Query Search, std::vector<Range> Excluded = {});

    // First match in [From, To).
    FindResult Next(qint64 From, qint64 To, const Control& Handle = {}) const;
    // Last match that ends at or before From and starts at or after To; To < From.
    FindResult Previous(qint64 From, qint64 To, const Control& Handle = {}) const;
    CountResult Count(qint64 Start, qint64 End, const Control& Handle = {}) const;
    // Visit gets the matches in document order, one call at a time but on changing threads; false ends the search.
    Status ForEach(qint64 Start, qint64 End, const std::function<bool(const Match&)>& Visit, const Control& Handle = {}) const;
    // Text is UTF-8. For a regular expression \0 to \9 and the escapes of SCI_REPLACETARGETRE are filled in.
    const hc::document::TextSnapshot& Text() const { return text_; }
    Replacements ReplaceAll(qint64 Start, qint64 End, const QByteArray& Text, const Control& Handle = {}) const;

    // Test hook: bytes per window and threads per search.
    void SetLimits(qint64 WindowBytes, int Threads);

private:
    hc::document::TextSnapshot text_;
    Query query_;
    std::vector<Range> excluded_; // sorted by start
    qint64 window_ = 1024 * 1024;
    int threads_ = 4;
};
