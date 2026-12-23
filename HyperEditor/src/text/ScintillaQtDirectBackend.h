#pragma once

#include "text/ITextEditorBackend.h"
#include "text/RstContainerLexer.h"
#include "text/currentLineStyle.hpp"
#include "commonLibs/document/textSnapshot.hpp"

#include <QColor>
#include <QFont>
#include <QPointer>
#include <QRect>

#include <memory>
#include <optional>
#include <vector>

class QMimeData;
class QPaintEvent;
class QTimer;
class ScintillaEditBase;

namespace Scintilla {
class ILexer5;
}
namespace hc::text { class TextDocumentLoader; }

struct ScintillaEditorSettings;

class ScintillaQtDirectBackend : public ITextEditorBackend
{
	Q_OBJECT

public:
    hc::document::TextSnapshot CaptureTextSnapshot() const;
    // Shared by both document modes and the live settings preview.
    struct CurrentLineColors
    {
        QColor frame;
        QColor gutter;
        QColor number;
        QColor frameInactive;
        QColor gutterInactive;
        QColor numberInactive;
        QColor alternate;
        QColor accent;
    };

    qintptr Send(unsigned int Message, quintptr W=0, qintptr L=0) const;
    // The character a scroll anchor names for Position. A space or tab has no counterpart on a rendered
    // page (one at a soft wrap hangs at the end of the previous rendered line), so the nearest other
    // character on the same display row stands for it, the next one first; Position when there is none.
    qintptr RowTextCharacter(qintptr Position) const;
    // Replaces the theme colors until the next applyThemeColors(), e.g. for a settings preview.
    void SetCurrentLineColors(const CurrentLineColors& Colors);
    void SetPreviewFocus(bool Focused);
    // Keeps Left/Right logical pixels of the scroll area free beside the viewport (minimap column). Scintilla lays
    // out, wraps and scrolls inside the smaller viewport; the reserved strip belongs to the caller's widgets.
    void SetViewportReserve(int Left, int Right);
    // History markers stay queryable (SCI_MARKERGET) in every change history mode except Off. In the body-only mode
    // they are defined as SC_MARK_EMPTY so they neither take a margin nor tint the line background.
    bool ChangeHistoryQueryable() const;
	explicit ScintillaQtDirectBackend(QWidget* editorParent, QObject* parent = nullptr);
	~ScintillaQtDirectBackend() override;

	QWidget* widget() const override;
	QAbstractScrollArea* scrollArea() const override;

	void applySettings(const ScintillaEditorSettings& settings) override;
	void setText(const QString& text) override;
    bool SetTextUtf8(const QByteArray& Bytes, qsizetype Utf16Count = -1);
    void AdoptTextSnapshot(hc::document::TextSnapshot Text);
    // Between these calls all changes are one edit and one undo step: the user cannot edit, listeners hear nothing and
    // CaptureTextSnapshot() is still the text from before. After is the finished text and UnitsDelta its growth in
    // UTF-16 units; without After the changes are dropped, and Ctrl+Y does not repeat them. The document is writable
    // afterwards.
    struct TextSpan { qint64 start_ = 0, removed_ = 0, inserted_ = 0; };
    void BeginTextReplacement();
    void EndTextReplacement(TextSpan Changed, std::optional<hc::document::TextSnapshot> After, qint64 UnitsDelta = 0);
    // Shows another Scintilla document in this view; the caller owns its reference.
    void AttachDocument(qintptr Document);
    // Shows a document that a worker thread filled. It counts as freshly loaded text: unmodified, no history.
    bool AttachLoaded(const hc::text::TextDocumentLoader& Loaded, qint64 Utf16Count);
	QString text() const override;
	void clear() override;
    qint64 CharacterCount() const override;
    qint64 SelectedCharacterCount() const override;
    QString WordAtCaret() const override;
    void FoldAll(bool Contract) override;


	void setModified(bool modified) override;
	bool isModified() const override;
	int lineCount() const override;

	void setReadOnly(bool readOnly) override;
	bool isReadOnly() const override;

	bool hasSelectedText() const override;
	QString selectedText() const override;
	bool getSelectionRange(int& lineFrom, int& indexFrom, int& lineTo, int& indexTo) const override;
	void setSelectionRange(int lineFrom, int indexFrom, int lineTo, int indexTo) override;
	void setSelectionByPos(qint64 startPos, qint64 endPos) override;
	void copy() override;

	void setCursorPosition(int line, int index) override;
	bool findFirst(const QString& text,
					   bool regex,
					   bool caseSensitive,
					   bool wholeWords,
					   bool wrap,
					   bool forward) override;
	void replace(const QString& replacement) override;

	qint64 countMatches(const QString& text,
					 bool regex,
					 bool caseSensitive,
					 bool wholeWords) override;
	qint64 countMatchesInRange(const QString& text,
							bool regex,
							bool caseSensitive,
							bool wholeWords,
							qint64 startPos,
							qint64 endPos) override;
	void setIndicatorStyle(int indicatorId, int style, const QColor& color) override;
	void applyIndicator(int indicatorId, qint64 startPos, qint64 length) override;
	void clearIndicator(int indicatorId, qint64 startPos, qint64 length) override;
	void clearAllIndicator(int indicatorId) override;
	qint64 selectionStartPos() const override;
	qint64 selectionEndPos() const override;
	qint64 documentLength() const override;
	qint64 currentPos() const override;
	qint64 matchStartPos() const override;
	qint64 matchEndPos() const override;
	void scrollRangeToView(qint64 startPos, qint64 endPos) override;

	void setSearchTargetRange(qint64 startPos, qint64 endPos) override;
	qint64 searchInTarget(const QString& text, int flags) override;
	qint64 targetEnd() const override;
	void replaceInTarget(const QString& text) override;

	void setEditorFont(const QFont& font) override;
	QFont editorFont() const override;

	int firstVisibleLine() const override;
	void restoreViewState(qint64 caretPosition, int firstVisibleLine) override;
	double fractionalLineAtViewportRatio(double ratio) const override;
	void scrollFractionalLineToViewportRatio(double fractionalLine, double ratio) override;
	bool isScrolledToEnd() const override;
	int textHeight(int line) const override;
	int leftMarginWidth() const override;
	int changeHistoryFlags() const override;
	void setLineEnding(ScintillaDocument::LineEnding lineEnding, bool convertExisting) override;
	bool applyLanguage(const QString& displayName) override;
	void applyThemeColors(bool dark) override;

    // ── Language services (reStructuredText) ──
    // Lines are 0-based and positions are UTF-8 byte offsets. Columns are UTF-16 code units, as in LSP and QString.
    void SetSearchLine(int Line, QColor Color = {});
	qint64 positionFromLine(int line) const;
	qint64 lineEndPosition(int line) const;
	int lineFromPosition(qint64 position) const;
	int columnFromPosition(qint64 position) const;
	qint64 positionFromLineColumn(int line, int column) const;
	QByteArray textRangeUtf8(qint64 startPos, qint64 endPos) const;
	QString lineText(int line) const;
	QPoint pointFromPosition(qint64 position) const;
    // Viewport point -> document position; -1 when the point is not over a character.
	qint64 positionFromPoint(const QPoint& viewportPos) const;
    // Unfolds the blocks that hide the line.
	void ensureLineVisible(int line);
    // Directive and role names the reST lexer has learned; nullptr unless the language is reStructuredText.
    // Filling it turns names from "unknown yet" into known or invalid.
	hc::rst::syntax::RstMetadataCache* rstMetadataCache() const;
    // False for plain text: nothing styles the document, so its style end never reaches the text end.
	bool HasSyntaxStyles() const { return m_currentLexer || m_rstLexer; }
    // Restyles from the document start on the next paint; idle styling does the rest. SCI_COLOURISE is not used
    // because with container lexing it styles the whole document in one synchronous pass.
	void invalidateStyling();

signals:
    // The user typed a character (completion triggers).
	void charAdded(int ch);
    // The mouse rests over a character; viewportPos is in viewport coordinates.
	void dwellStarted(qint64 position, const QPoint& viewportPos);
	void dwellEnded();
    // Text was inserted or deleted, in LSP coordinates: 0-based line and UTF-8 bytes from the line start.
    // An insertion has oldEnd == start and carries the text; a deletion carries the end before it and no text.
	void documentEdited(int startLine, int startColumn, int oldEndLine, int oldEndColumn, const QByteArray& newText);
    // Lexer output changed for [Position, Position + Length). Coalesced to one signal per event loop turn.
    void StylesChanged(qint64 Position, qint64 Length);
    // Markers were added or removed; Line is the first line touched in this turn.
    void MarkersChanged(int Line);
    void IndicatorsChanged(qint64 Position, qint64 Length);
    // The view shows other text: SetTextUtf8() replaced it or AttachDocument() switched documents.
    void DocumentReset();
    // Another text is about to replace this one; a replacement that still runs must end here.
    void AboutToReset();
    // A copy, cut, drag or paste was refused because of its size. Nothing changed.
    void TextLimitExceeded(bool Paste, qint64 Bytes);
    // The clipboard or a drag is about to receive Data; listeners may replace its text.
    void AboutToCopy(QMimeData* Data);

protected:
	bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct PendingRange
    {
        qint64 start = -1;
        qint64 end = -1;
        void Add(qint64 Start, qint64 End) { start = start < 0 ? Start : qMin(start, Start); end = qMax(end, End); }
        bool Empty() const { return start < 0; }
    };
    void queueDecorationSignals();
    void flushDecorationSignals();
    PendingRange pendingStyles_;
    PendingRange pendingIndicators_;
    int pendingMarkerLine_ = -1;
    bool decorationFlushQueued_ = false;
    bool indicatorUpdate_ = false, contentUpdate_ = false; // what changed since the last updateUi
    bool historyQueryable_ = false;
    // Viewport rectangles of the current line. Wrapped sub-lines are included.
    struct CurrentLineBand
    {
        int line = -1;
        QRect text;
        QRect number;
        QRect bar;
        bool operator==(const CurrentLineBand&) const = default;
    };

    CurrentLineBand currentLineBand() const;
    void refreshCurrentLine(bool Repaint);
    int searchLine_ = -1;
    QColor searchLineColor_;
    void paintSearchLine();
    void paintCurrentLine(const QPaintEvent* Event);

    mutable qint64 characterCount_ = -1;
    bool replacingDocumentText_ = false;
    qintptr eventMask_ = 0; // of the notifications held back by BeginTextReplacement()
    // Undoing a large "replace all" is hundreds of thousands of changes in one call. Those after the first
    // LongUndoSteps are collected here and reported as one.
    static constexpr int LongUndoSteps = 1000;
    int undoSteps_ = 0;
    bool collectUndo_ = false;
    TextSpan undone_;
    qint64 undoneUnits_ = 0;
    void collectUndoStep(qint64 Position, const QByteArray& Text, bool Inserted, bool Last);
    void reportSpan(const TextSpan& Changed, std::optional<hc::document::TextSnapshot> After, qint64 UnitsDelta);
    // Styles exist only where the document has style bytes (see TextDocumentLoader::Options).
    // Style bytes other than 0 may exist. A plain document that never had any skips the full clear.
    bool stylesPresent_ = false;
    void updateIdleStyling();
    // Within Scale::brace_ bytes; Scintilla's own search runs to the end of the document. -2: gave up.
    qintptr matchingBrace(qintptr Position) const;
    class QTimer* foldTimer_ = nullptr;
    bool foldContract_ = false;
    void foldSlice();
    void updateCurrentLineStyle();
    hc::document::CurrentLineStyle currentLineStyle_;
    int currentLineBarPadding_ = 0;
    std::optional<bool> previewFocus_;
    struct LinePaint {
        QColor background_, fill_, frame_, bar_, gutter_, number_;
        bool bold_ = false, ruler_ = false, visible_ = false;
    } linePaint_;
    CurrentLineColors currentLineColors_;
    CurrentLineBand currentLineBand_;
	int visibleAnchorLine(int line) const;
	void configureCodeFolding(bool enabled);
	void configureBraceHighlightIndicators();
	void syncLineCountState(bool emitSignal);
	void updateLineNumberMargin(int minimumDigits = 0);
	void emitCursorAndSelectionState();
	void updateBraceHighlight();
	void clearLexer();
	void applySyntaxStyles(bool dark);
	void setKeywordsForLexer(const QString& lexerKey);

    // reStructuredText has no Lexilla lexer: styles come from SCN_STYLENEEDED and fold levels from the document.
	enum class FoldSource { Lexer, RstContainer };
	void handleStyleNeeded(qint64 endPosition);
	int literalSeedLine(int contextFirstLine) const;
	void applyRstSyntaxStyles();
	void updateContainerFoldLevels();
	void scheduleContainerFoldUpdate();
	void emitDocumentEdited(bool inserted, qint64 position, qint64 length, int linesAdded, const QByteArray& changedText);
	std::unique_ptr<hc::rst::syntax::RstContainerLexer> m_rstLexer;
	FoldSource          m_foldSource = FoldSource::Lexer;
	QTimer*             m_containerFoldTimer = nullptr;
    // Fold levels last sent, so only changed lines are sent again.
	std::vector<int>    m_foldLevelCache;

	QPointer<ScintillaEditBase> m_editor;
	Scintilla::ILexer5*         m_currentLexer = nullptr; // Non-owning after SCI_SETILEXER while the editor is alive; cleared when the editor dies.
	QFont               m_editorFont;
	QString             m_currentLexerKey;
    QString             m_currentLanguageName;
	bool                m_darkTheme = false;
	bool                m_codeFoldingEnabled = true;
	bool                m_braceMatchingEnabled = true;
	bool                m_forcedModified = false;
    bool regexTarget_ = false;
    mutable std::optional<hc::document::TextSnapshot> textSnapshot_;
    quint64 foldGeneration_ = 0;
    bool foldWorkerActive_ = false;
    void applyContainerFolds(quint64 Generation, std::shared_ptr<const std::vector<int>> Levels);
	int                 m_lineNumberMarginDigits = 0;
	int                 m_lastKnownLineCount = 1;
};

