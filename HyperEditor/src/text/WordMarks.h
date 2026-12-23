#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일
#include "text/TextMinimapModel.h"
#include "text/WordMarkSettings.h"

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class QMenu;
class QTextView;
class ScintillaQtDirectBackend;
class TextMinimapSource;
namespace fm::ui { class MarkBar; }

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QKeySequence>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVector>
#include <functional>
#include <memory>
#include <optional>

// 같은 단어 강조와 색 표시(1~5번) of one QTextView.
//
// A mark is a text, not a list of positions: edits and document switches search again. Whole-document searches run
// in 4 ms slices on the UI thread and the editor carries indicators only around the rows on screen, so neither a
// large document nor a frequent word blocks typing.
class WordMarks final : public QObject
{
    Q_OBJECT

public:
    // Above this size same-word highlighting searches only the rows on screen and leaves the minimap alone.
    static constexpr qint64 OccurrenceBytes = 16LL * 1024 * 1024;
    // Longer selections and words are never a target.
    static constexpr int MaxTargetBytes = 512;

    // The finished search stays in use until the next one is complete, so marks and counts do not blink after an edit.
    struct Track
    {
        TextMinimapSearch found_, next_;
        bool pending_ = false;
    };
    struct Mark
    {
        QString text_;
        int slot_ = 0;       // 0-based colour number
        bool whole_ = false; // marked as a whole word, so the whole-word setting applies
        Track track_;
    };
    // One layer of the minimap and the scroll bar.
    struct Layer
    {
        const TextMinimapSearch* search_;
        QColor color_;
        int minimapAlpha_;
    };

    WordMarks(QTextView* View, ScintillaQtDirectBackend* Backend);
    ~WordMarks() override;

    // ── 명령 ──
    // Marks the target with the colour; the same colour again removes the mark, another one changes it.
    void Toggle(int Slot);
    void ClearWord();
    void ClearAll();
    void Remove(int Index);
    // Selects the next occurrence after the caret and wraps at the end.
    void GoToNext(int Index);
    // The setting is shared by all editors.
    static void ToggleOccurrence();
    // The five colours, a separator and the two clear commands. Key returns the shortcut shown for a command id.
    void FillMenu(QMenu* Menu, const std::function<QKeySequence(const QString&)>& Key);

    // ── 편집기 연결 ──
    void ReloadSettings();
    void ThemeChanged();
    // Same-word highlighting steps back while the find bar is open.
    void FindBarChanged();

    // ── 상태 ──
    // The selection inside one line, or the word at the caret. Empty when there is none.
    QString Target() const { return target().text_; }
    const WordMarkSettings& Settings() const { return settings_; }
    const QVector<Mark>& Marks() const { return marks_; }
    QString OccurrenceText() const { return word_; }
    const TextMinimapSearch& Occurrences() const { return same_.found_; }
    // Bottom first. Layers without matches or switched off in the settings are left out.
    QVector<Layer> Layers() const;
    // No search is running or waiting for its delay.
    bool Idle() const;

private:
    struct Pick
    {
        QString text_;
        bool selected_ = false;
        bool whole_ = false;
    };
    struct Range
    {
        int indicator_ = 0;
        qint64 start_ = 0, end_ = 0;
        bool operator==(const Range&) const = default;
    };
    struct Span
    {
        qint64 start_ = 0, end_ = 0;
    };
    Pick target() const;
    int indexOf(const QString& Text) const;
    QByteArray bytes(qint64 Start, qint64 End) const;
    bool dark() const;

    void connectEditor();
    void documentReset();
    void textEdited(qint64 Position, qint64 Removed, qint64 Inserted);
    void linesShifted(int Line, int Delta);
    void caretMoved();
    void refreshOccurrence();
    void clearOccurrence();

    void startSearch(Track& Item, const QString& Text, bool Case, bool Word);
    void startMark(Mark& Item);
    bool step(Track& Item, const class QElapsedTimer& Clock);
    void work();
    void marksChanged();

    QVector<Span> visibleSpans() const;
    // Appends the matches inside the spans; bounded by a match limit.
    void collect(const Track& Item, int Indicator, const QVector<Span>& Spans, QVector<Range>& Result) const;
    void queueView();
    void refreshView();
    std::optional<TextMinimapSearch::Hit> nextHit(const TextMinimapSearch& Search, qint64 From) const;
    void refreshBar();
    void repaintMaps();

    QPointer<QTextView> view_;
    QPointer<ScintillaQtDirectBackend> backend_;
    std::unique_ptr<TextMinimapSource> source_;
    QPointer<fm::ui::MarkBar> bar_;
    WordMarkSettings settings_;
    QVector<Mark> marks_;
    QString word_;
    Track same_;
    bool visibleOnly_ = false; // same_ is too large to search as a whole
    QVector<Range> painted_;
    quint64 paintedRevision_ = 0;
    quint64 revision_ = 1;
    qint64 anchor_ = 0, caret_ = 0;
    bool armed_ = false;       // a document that was just loaded shows nothing until the caret moves
    bool viewQueued_ = false;
    QTimer caretTimer_;  // the caret rests before same-word highlighting
    QTimer editTimer_;   // pause after an edit before searching again
    QTimer workTimer_;
};
