#include "stdafx.h"
#include "text/ScintillaQtDirectBackend.h"
#include "text/searchHighlightStyle.hpp"

#include "UniqueLibs/startupTrace.hpp"
#include "UniqueLibs/document/documentFocusRestore.hpp"
#include "core/ThemeManager.h"
#include "text/ScintillaEditorSettings.h"
#include "text/TextLexerRegistry.h"
#include "text/TextDocumentLoader.h"
#include "text/TextScale.h"
#include "thirdparty/scintilla-qt/PlatQtTextRendering.hpp"
#include "commonLibs/document/lexerKeywords.hpp"

#include <QAbstractScrollArea>
#include <QLabel>
#include <QInputMethodEvent>
#include <windows.h>
#include <imm.h>
#include <QByteArray>
#include <QEvent>
#include <QFile>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QPainter>
#include <fmstyle/ThemeManager.h>
#include <QPaintEvent>
#include "UniqueLibs/document/imagePerformance.hpp"
#include <QMetaMethod>
#include <QTextStream>
#include <QTimer>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QWidget>

#include <ScintillaEditBase.h>
#include <ILexer.h>
#include <Lexilla.h>
#include <SciLexer.h>

#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace {

// Scintilla paints the viewport directly; the current line marking is painted right after it inside the
// same paint event. An overlay child widget would not work because ScintillaQt::ScrollText() blits with
// viewport()->scroll(), which moves child widgets along with the pixels.
class CurrentLineEditBase final : public ScintillaEditBase
{
public:
	using OverlayPainter = std::function<void(const QPaintEvent*)>;

	explicit CurrentLineEditBase(QWidget* Parent) : ScintillaEditBase(Parent)
    {
        badge_ = new QLabel(this);
        badge_->setObjectName("caretLanguageTag");
        badge_->setAttribute(Qt::WA_TransparentForMouseEvents);
        badge_->setAlignment(Qt::AlignCenter);
        badge_->hide();
        // A Korean IME can switch between Latin and Hangul without a keyboard layout change.
        languageTimer_.setInterval(150);
        connect(&languageTimer_, &QTimer::timeout, this, [this] { refreshLanguage(); });
        connect(this, &ScintillaEditBase::focusChanged, this, [this](bool Focused) {
            if (Focused) queueLanguageRefresh();
            else clearLanguage();
        });
        connect(this, &ScintillaEditBase::updateUi, this, [this] {
            if (!badge_->isHidden()) positionBadge();
        }, Qt::QueuedConnection);
        connect(this, &ScintillaEditBase::modified, this, [this](Scintilla::ModificationFlags Flags, Scintilla::Position Position) {
            if (static_cast<int>(Flags) & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))
                for (auto& Entry : counts_) if (Entry.end_ + 4 >= Position) Entry = {};
        });
    }

    using Caret = ScintillaEditorSettings::CaretOptions;
    void SetCaretOptions(const Caret& Options)
    {
        caret_ = Options;
        setProperty("hc.insertShape", Options.insert_.shape_);
        setProperty("hc.overwriteShape", Options.overwrite_.shape_);
        setProperty("hc.insertThickness", Options.insert_.Thickness());
        setProperty("hc.overwriteThickness", Options.overwrite_.Thickness());
        setProperty("hc.hangul", Options.hidden_ ? int(Caret::Normal) : Options.hangul_);
        const int Style = (Options.insert_.shape_ == Caret::Block ? CARETSTYLE_BLOCK : CARETSTYLE_LINE)
            | (Options.overwrite_.shape_ == Caret::Block ? CARETSTYLE_OVERSTRIKE_BLOCK : 0)
            | (Options.after_ ? CARETSTYLE_BLOCK_AFTER : 0);
        send(SCI_SETCARETSTYLE, Options.hidden_ ? CARETSTYLE_INVISIBLE : Style);
        send(SCI_SETCARETWIDTH, Options.insert_.line_);
        send(SCI_INDICSETSTYLE, INDIC_IME_MAX, INDIC_PLAIN);
        send(SCI_INDICSETSTROKEWIDTH, INDIC_IME_MAX, 200);
        refreshLanguage();
        viewport()->update();
    }
    void SetCaretTheme(QColor Foreground, QColor Background)
    {
        themeCaret_ = Foreground;
        dark_ = Background.lightness() < 128;
        refreshLanguage();
    }

    sptr_t send(unsigned int Message, uptr_t W = 0, sptr_t L = 0) const override
    {
        if (Message == SCI_SETDOCPOINTER || Message == SCI_SETCODEPAGE) counts_ = {};
        if (Message != SCI_COUNTCODEUNITS || L - static_cast<sptr_t>(W) < 8192)
            return ScintillaEditBase::send(Message, W, L);
        // Leave a small suffix around the moving caret. Typing or extending a selection there
        // then reuses the unchanged prefix, including in non-ASCII documents.
        auto* Entry = &counts_[nextCount_ % counts_.size()];
        for (auto& Item : counts_) {
            if (Item.end_ && Item.start_ == static_cast<sptr_t>(W)) { Entry = &Item; break; }
        }
        if (Entry->start_ != static_cast<sptr_t>(W) || !Entry->end_ || Entry->end_ > L || L - Entry->end_ > 4096) {
            const auto End = ScintillaEditBase::send(SCI_POSITIONBEFORE, L - 128);
            const bool Extend = Entry->end_ && Entry->start_ == static_cast<sptr_t>(W) && Entry->end_ <= End;
            const auto Count = ScintillaEditBase::send(Message, Extend ? Entry->end_ : W, End) + (Extend ? Entry->units_ : 0);
            *Entry = {static_cast<sptr_t>(W), End, Count};
            ++nextCount_;
        }
        return Entry->units_ + ScintillaEditBase::send(Message, Entry->end_, L);
    }
	void SetOverlayPainter(OverlayPainter Painter) { overlayPainter_ = std::move(Painter); }
	// setViewportMargins() is protected in QAbstractScrollArea. Widgets placed in the freed strip must be children of
	// this scroll area, not of the viewport: ScintillaQt::ScrollText() blits the viewport with viewport()->scroll().
	void SetViewportReserve(int Left, int Right) { setViewportMargins(qMax(0, Left), 0, qMax(0, Right), 0); }

protected:
    void changeEvent(QEvent* Event) override
    {
        ScintillaEditBase::changeEvent(Event);
        if (Event->type() == QEvent::ActivationChange) {
            if (isActiveWindow()) queueLanguageRefresh();
            else clearLanguage();
        }
    }

    void inputMethodEvent(QInputMethodEvent* Event) override
    {
        ScintillaEditBase::inputMethodEvent(Event);
        // A preedit event can arrive before Windows publishes its new conversion mode.
        // Use it for this update only: focus and timer updates must read the live mode.
        const bool HangulPreedit = !Event->preeditString().isEmpty() && property("hc.composing").toBool();
        refreshLanguage(HangulPreedit);
    }

    QVariant inputMethodQuery(Qt::InputMethodQuery Query) const override
    {
        if ((Query != Qt::ImSurroundingText && Query != Qt::ImCursorPosition &&
             Query != Qt::ImAnchorPosition && Query != Qt::ImAbsolutePosition) || send(SCI_GETCODEPAGE) != SC_CP_UTF8)
            return ScintillaEditBase::inputMethodQuery(Query);
        const auto Caret = send(SCI_GETCURRENTPOS);
        if (Query == Qt::ImAbsolutePosition)
            return int(qMin<sptr_t>(send(SCI_COUNTCODEUNITS, 0, Caret), std::numeric_limits<int>::max()));
        const auto Line = send(SCI_LINEFROMPOSITION, Caret);
        const auto LineStart = send(SCI_POSITIONFROMLINE, Line);
        const auto LineEnd = send(SCI_GETLINEENDPOSITION, Line);
        // PositionBefore(n + 1) returns the start of the UTF-8 character containing n.
        const auto From = Caret - LineStart <= 2048 ? LineStart : send(SCI_POSITIONBEFORE, Caret - 2048 + 1);
        const auto To = LineEnd - Caret <= 2048 ? LineEnd : send(SCI_POSITIONBEFORE, Caret + 2048 + 1);
        if (Query != Qt::ImSurroundingText) {
            const auto Position = Query == Qt::ImCursorPosition ? Caret : qBound(From, send(SCI_GETANCHOR), To);
            return int(send(SCI_COUNTCODEUNITS, From, Position));
        }
        QByteArray Bytes(To - From + 1, Qt::Uninitialized);
        Sci_TextRangeFull Range{{From, To}, Bytes.data()};
        send(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<sptr_t>(&Range));
        return QString::fromUtf8(Bytes.constData(), To - From);
    }

	void paintEvent(QPaintEvent* Event) override
	{
		ScintillaEditBase::paintEvent(Event);
		if (overlayPainter_)
			overlayPainter_(Event);
		if (hc::document::ImageTraceSpan::Enabled()) {
			const auto Source = property("hc.firstTextPaintSource").toString();
			if (!Source.isEmpty()) {
				setProperty("hc.firstTextPaintSource", QVariant{});
				hc::document::ImageTraceSpan Painted("text.first-paint", Source);
			}
		}
	}

private:
    enum class Input { Unknown, Latin, Hangul };
    Input currentInput() const
    {
        // The workspace shell can hold native focus while Qt routes input to this editor.
        const auto Window = hc::document::KeyboardFocusWindow();
        const auto* Owner = QWidget::find(reinterpret_cast<WId>(Window));
        if (!Owner || (Owner != this && !Owner->isAncestorOf(this))) return Input::Unknown;
        const auto Layout = PRIMARYLANGID(LOWORD(reinterpret_cast<quintptr>(GetKeyboardLayout(0))));
        if (Layout == LANG_ENGLISH) return Input::Latin;
        if (Layout != LANG_KOREAN) return Input::Unknown;
        const auto Context = ImmGetContext(Window);
        if (!Context) return Input::Unknown;
        // A closed IME can retain the conversion flags from its previous open mode.
        const bool Open = ImmGetOpenStatus(Context);
        DWORD Conversion = 0, Sentence = 0;
        const bool Known = !Open || ImmGetConversionStatus(Context, &Conversion, &Sentence);
        ImmReleaseContext(Window, Context);
        if (!Known) return Input::Unknown;
        return Open && (Conversion & IME_CMODE_NATIVE) ? Input::Hangul : Input::Latin;
    }

    void queueLanguageRefresh()
    {
        // Qt and Windows finish assigning focus after the focus/activation notification.
        QTimer::singleShot(0, this, [this] { refreshLanguage(); });
    }

    void clearLanguage()
    {
        languageTimer_.stop();
        setLanguage(Input::Unknown);
    }

    void refreshLanguage(bool HangulPreedit = false)
    {
        if (!hasFocus() || !isActiveWindow() || caret_.hidden_ || caret_.language_ == Caret::Off) {
            clearLanguage();
            return;
        }
        if (!languageTimer_.isActive()) languageTimer_.start();
        setLanguage(HangulPreedit ? Input::Hangul : currentInput());
    }

    void setLanguage(Input Mode)
    {
        const bool Korean = Mode == Input::Hangul;
        QColor Ink = themeCaret_;
        if (Mode != Input::Unknown && caret_.language_ != Caret::Tag)
            Ink = QColor::fromRgb(Korean ? (dark_ ? 0xffb581 : 0xb64512) : (dark_ ? 0x82d6ff : 0x0965c6));
        if (ink_ != Ink) {
            ink_ = Ink;
            const auto Value = Ink.red() | (Ink.green() << 8) | (Ink.blue() << 16);
            send(SCI_SETCARETFORE, Value);
            send(SCI_SETADDITIONALCARETFORE, Value);
            send(SCI_INDICSETFORE, INDIC_IME_MAX, Value);
            badge_->setStyleSheet(QStringLiteral("background:%1;color:%2;border:0;border-radius:3px;padding:0;")
                .arg(Ink.name(), Ink.lightness() > 145 ? "#101820" : "#ffffff"));
        }
        if (Mode == Input::Unknown || caret_.language_ == Caret::Color) { badge_->hide(); return; }
        badge_->setText(Korean ? QStringLiteral("가") : QStringLiteral("A"));
        positionBadge();
    }

    void positionBadge()
    {
        const auto Pos = send(SCI_GETCURRENTPOS);
        const int X = int(send(SCI_POINTXFROMPOSITION, 0, Pos));
        const int Y = int(send(SCI_POINTYFROMPOSITION, 0, Pos));
        const int H = int(send(SCI_TEXTHEIGHT, send(SCI_LINEFROMPOSITION, Pos)));
        const int Size = badge_->fontMetrics().height() + 2;
        const auto Area = viewport()->geometry();
        if (X < 0 || X >= Area.width() || Y + H <= 0 || Y >= Area.height() || Area.width() < Size) {
            badge_->hide();
            return;
        }
        // A host can place this same badge in its status bar. The IME,
        // focus and visibility checks remain common to both placements.
        if (badge_->parentWidget()!=this) {
            badge_->setFixedSize(Size,Size);
            badge_->show();
            return;
        }
        const int Top = Y >= Size ? Y - Size : Y + H;
        badge_->setGeometry(Area.left() + qMin(X, Area.width() - Size), Area.top() + Top, Size, Size);
        badge_->setVisible(Top + Size <= Area.height());
    }

    Caret caret_;
    QTimer languageTimer_;
    QLabel* badge_ = nullptr;
    QColor themeCaret_ = Qt::black, ink_;
    bool dark_ = false;
    struct PrefixCount { sptr_t start_ = 0, end_ = 0, units_ = 0; };
    mutable std::array<PrefixCount, 4> counts_{};
    mutable size_t nextCount_ = 0;
	OverlayPainter overlayPainter_;
};

// ViewStyle::marginNumberPadding: line numbers end this far from the right edge of their margin.
constexpr qreal kMarginNumberPadding = 3.0;

using MessageInt = unsigned int;
constexpr int kSciSetLexer = 4001;
constexpr int kSciSetLexerLanguage = 4006;
constexpr sptr_t kInvalidPosition = static_cast<sptr_t>(-1);
constexpr sptr_t kBraceTooFar = static_cast<sptr_t>(-2);
constexpr int kBraceHighlightIndicatorId = 24;
constexpr int kBraceBadLightIndicatorId = 25;

MessageInt sciMessage(int value)
{
	return static_cast<MessageInt>(value);
}

int changeHistoryFlagsForMode(const ScintillaEditorSettings::ChangeHistoryMode mode)
{
	switch (mode) {
		case ScintillaEditorSettings::ChangeHistoryMarkers:
			return SC_CHANGE_HISTORY_ENABLED | SC_CHANGE_HISTORY_MARKERS;
		case ScintillaEditorSettings::ChangeHistoryIndicators:
			return SC_CHANGE_HISTORY_ENABLED | SC_CHANGE_HISTORY_INDICATORS;
		case ScintillaEditorSettings::ChangeHistoryBoth:
			return SC_CHANGE_HISTORY_ENABLED | SC_CHANGE_HISTORY_MARKERS | SC_CHANGE_HISTORY_INDICATORS;
		case ScintillaEditorSettings::ChangeHistoryOff:
		default:
			return SC_CHANGE_HISTORY_ENABLED;
	}
}

void writeLexerTrace(const QString& displayName, const QString& lexerKey, const bool applied)
{
	const QString tracePath = QString::fromLocal8Bit(qgetenv("MV_TEXT_LEXER_TRACE_FILE")).trimmed();
	if (tracePath.isEmpty())
		return;

	QFile traceFile(tracePath);
	if (!traceFile.open(QIODevice::Append | QIODevice::Text))
		return;

	QTextStream stream(&traceFile);
	stream << displayName << '|'
		   << lexerKey << '|'
		   << (applied ? QStringLiteral("applied") : QStringLiteral("failed"))
		   << Qt::endl;
}

bool isBraceCharacter(const sptr_t ch)
{
	switch (static_cast<char>(ch)) {
		case '(':
		case ')':
		case '[':
		case ']':
		case '{':
		case '}':
			return true;
		default:
			return false;
	}
}

void applyLineSpacingScale(ScintillaEditBase* editor, const QFont& font, const double scale)
{
	if (!editor)
		return;

	const double safeScale = qBound(1.0, scale, 3.0);
	const QFontMetrics metrics(font);
	const int baseLineHeight = qMax(1, metrics.lineSpacing());
	const int targetLineHeight = qMax(baseLineHeight, qRound(baseLineHeight * safeScale));
	const int extraPixels = qMax(0, targetLineHeight - baseLineHeight);
	const int extraAscent = extraPixels / 2;
	const int extraDescent = extraPixels - extraAscent;

	editor->send(sciMessage(SCI_SETEXTRAASCENT), extraAscent);
	editor->send(sciMessage(SCI_SETEXTRADESCENT), extraDescent);
}

sptr_t positionFromLineIndex(ScintillaEditBase* editor, const int line, const int index)
{
	if (!editor)
		return 0;

	const sptr_t lineCount = qMax<sptr_t>(1, editor->send(sciMessage(SCI_GETLINECOUNT)));
	const sptr_t safeLine = qBound<sptr_t>(0, static_cast<sptr_t>(line), lineCount - 1);
	const sptr_t linePosition = editor->send(sciMessage(SCI_POSITIONFROMLINE), safeLine);
	const sptr_t safeIndex = qMax<sptr_t>(0, static_cast<sptr_t>(index));
	const sptr_t documentPosition = editor->send(sciMessage(SCI_POSITIONRELATIVECODEUNITS), linePosition, safeIndex);
	const sptr_t lineEnd = editor->send(sciMessage(SCI_GETLINEENDPOSITION), safeLine);
	return qBound<sptr_t>(linePosition, documentPosition, lineEnd);
}

void positionToLineIndex(ScintillaEditBase* editor, const sptr_t position, int& line, int& index)
{
	if (!editor) {
		line = 0;
		index = 0;
		return;
	}

	const sptr_t safePosition = qBound<sptr_t>(0, position, editor->send(sciMessage(SCI_GETLENGTH)));
	line = static_cast<int>(editor->send(sciMessage(SCI_LINEFROMPOSITION), safePosition));
	const sptr_t linePosition = editor->send(sciMessage(SCI_POSITIONFROMLINE), line);
	index = static_cast<int>(editor->send(sciMessage(SCI_COUNTCODEUNITS), linePosition, safePosition));
}

} // namespace

ScintillaQtDirectBackend::ScintillaQtDirectBackend(QWidget* editorParent, QObject* parent)
	: ITextEditorBackend(parent)
	, m_editor(new CurrentLineEditBase(editorParent))
{
	static_cast<CurrentLineEditBase*>(m_editor.data())->SetOverlayPainter([this](const QPaintEvent* Event) { paintCurrentLine(Event); paintSearchLine(); });
	m_editorFont = m_editor->font();

	// 리사이즈 시 깜빡임 방지: 시스템 배경 지움 비활성화
	// Scintilla paints the viewport only. The scroll area must still erase
	// exposed edges and the corner between its two scroll bars.
	m_editor->viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
	m_editor->viewport()->setAttribute(Qt::WA_NoSystemBackground);
	m_editor->setAutoFillBackground(true);

	// The Qt port uses Qt's font engine. SCI_SETTECHNOLOGY selects a renderer
	// only in the Win32 port and has no effect here.
	m_editor->send(sciMessage(SCI_SETBUFFEREDDRAW), 0);
	m_editor->send(sciMessage(SCI_SETFONTQUALITY),
		static_cast<sptr_t>(Scintilla::FontQuality::QualityAntialiased));
	updateIdleStyling();

	// 멀티 페이즈 드로잉: 배경을 연속된 영역으로 그려 글자 간 갭 방지
	m_editor->send(sciMessage(SCI_SETPHASESDRAW), SC_PHASES_MULTIPLE);
	// 레이아웃 캐시: 문서 전체 캐시로 서브픽셀 위치 일관성 유지
	m_editor->send(sciMessage(SCI_SETLAYOUTCACHE), SC_CACHE_PAGE);
	// 선택 레이어: 텍스트 아래 반투명 배경으로 그려 원래 lexer 글자가 계속 보이게 한다.
	m_editor->send(sciMessage(SCI_SETSELECTIONLAYER), SC_LAYER_UNDER_TEXT);
    m_editor->send(sciMessage(SCI_SETMULTIPLESELECTION), 1);
    m_editor->send(sciMessage(SCI_SETADDITIONALSELECTIONTYPING), 1);
    m_editor->send(sciMessage(SCI_SETMULTIPASTE), SC_MULTIPASTE_EACH);
    // Home/End and their selection variants follow the current wrapped display line.
    static_assert(hc::defaults::edit::NativeKeyHome == SCK_HOME);
    static_assert(hc::defaults::edit::NativeHomeDisplay == SCI_HOMEDISPLAY);
    static_assert(hc::defaults::edit::NativeHomeDisplayExtend == SCI_HOMEDISPLAYEXTEND);
    static_assert(hc::defaults::edit::NativeKeyEnd == SCK_END);
    static_assert(hc::defaults::edit::NativeShift == (SCMOD_SHIFT << 16));
    static_assert(hc::defaults::edit::NativeLineEndDisplay == SCI_LINEENDDISPLAY);
    static_assert(hc::defaults::edit::NativeLineEndDisplayExtend == SCI_LINEENDDISPLAYEXTEND);
    for (const auto& [Key, Command] : hc::defaults::edit::NativeTextBindings)
        m_editor->send(sciMessage(SCI_ASSIGNCMDKEY), Key, Command);
	// 사각형 선택 활성화
	m_editor->send(sciMessage(SCI_SETVIRTUALSPACEOPTIONS), SCVS_RECTANGULARSELECTION);

	// 제어문자/공백/EOL 기본 숨김
	m_editor->send(sciMessage(SCI_SETVIEWWS), SCWS_INVISIBLE);
	m_editor->send(sciMessage(SCI_SETVIEWEOL), 0);
	m_editor->send(sciMessage(SCI_SETCONTROLCHARSYMBOL), static_cast<sptr_t>(' '));

	m_editor->send(sciMessage(SCI_SETCODEPAGE), Scintilla::CpUtf8);
	m_editor->send(sciMessage(SCI_SETMARGINTYPEN), 0, property("remoteLine").isValid()
        ? SC_MARGIN_RTEXT : static_cast<sptr_t>(Scintilla::MarginType::Number));
	configureBraceHighlightIndicators();
	configureCodeFolding(m_codeFoldingEnabled);
	updateLineNumberMargin();
	connect(m_editor, &QObject::destroyed, this, [this] {
		m_currentLexer = nullptr;
		m_editor = nullptr;
	});

	connect(m_editor, &ScintillaEditBase::aboutToCopy, this, &ScintillaQtDirectBackend::AboutToCopy);
	m_editor->SetTextLimits(hc::text::Scale::Current().clipboard_, hc::text::Scale::Current().maximum_);
	connect(m_editor, &ScintillaEditBase::textLimitExceeded, this, &ScintillaQtDirectBackend::TextLimitExceeded);
	connect(m_editor, &ScintillaEditBase::savePointChanged,
			this, [this](bool dirty) {
				m_forcedModified = dirty;
				emit modificationChanged(dirty);
			});
    // Folding, markers and styling are view changes, not document edits.
    connect(m_editor, &ScintillaEditBase::modified, this,
        [this](Scintilla::ModificationFlags Type, Scintilla::Position Position, Scintilla::Position Length,
               Scintilla::Position LinesAdded, const QByteArray& ChangedText, Scintilla::Position,
               Scintilla::FoldLevel, Scintilla::FoldLevel) {
            const bool Inserted = (static_cast<int>(Type) & SC_MOD_INSERTTEXT) != 0;
            const bool Deleted = (static_cast<int>(Type) & SC_MOD_DELETETEXT) != 0;
            if ((static_cast<int>(Type) & ~SC_PERFORMED_USER) == SC_MOD_CHANGEINDICATOR) indicatorUpdate_ = true;
            else contentUpdate_ = true;
            // Lexing, markers and indicators reach the minimap through separate, coalesced signals.
            if ((static_cast<int>(Type) & SC_MOD_CHANGESTYLE) != 0) { stylesPresent_ = true; pendingStyles_.Add(qint64(Position), qint64(Position + Length)); queueDecorationSignals(); }
            if ((static_cast<int>(Type) & SC_MOD_CHANGEINDICATOR) != 0) { pendingIndicators_.Add(qint64(Position), qint64(Position + Length)); queueDecorationSignals(); }
            if ((static_cast<int>(Type) & SC_MOD_CHANGEMARKER) != 0) {
                const int Line = static_cast<int>(Send(SCI_LINEFROMPOSITION, Position));
                pendingMarkerLine_ = pendingMarkerLine_ < 0 ? Line : qMin(pendingMarkerLine_, Line); queueDecorationSignals();
            }
            if (replacingDocumentText_ || (!Inserted && !Deleted)) return;
            const bool LastStep = (static_cast<int>(Type) & SC_LASTSTEPINUNDOREDO) != 0;
            undoSteps_ = (static_cast<int>(Type) & SC_MULTISTEPUNDOREDO) != 0 ? undoSteps_ + 1 : 0;
            if (undoSteps_ == LongUndoSteps + 1) collectUndo_ = textSnapshot_.has_value();
            if (undoSteps_ > LongUndoSteps && collectUndo_) {
                collectUndoStep(qint64(Position), QByteArray::fromRawData(ChangedText.constData(), qsizetype(Length)), Inserted, LastStep);
                return;
            }
            if (LastStep) undoSteps_ = 0;
            if (textSnapshot_) {
                textSnapshot_ = textSnapshot_->Replace(static_cast<std::size_t>(Position),
                    Deleted ? static_cast<std::size_t>(Length) : 0,
                    Inserted ? std::string(ChangedText.constData(), static_cast<std::size_t>(Length)) : std::string{});
            }
            emit textEdited(qint64(Position), Deleted ? qint64(Length) : 0, Inserted ? qint64(Length) : 0);
            emitDocumentEdited(Inserted, Position, Length, static_cast<int>(LinesAdded), ChangedText);
            if (characterCount_ >= 0) {
                qint64 Delta = 0;
                for (const unsigned char Byte : ChangedText) Delta += ((Byte & 0xc0) != 0x80) + (Byte >= 0xf0);
                characterCount_ += Inserted ? Delta : -Delta;
                if (characterCount_ < 0) characterCount_ = -1;
            }
            syncLineCountState(true);
            // Undo and redo arrive here too, so line maps kept by hosts stay in step.
            if (LinesAdded != 0) emit linesShifted(static_cast<int>(Send(SCI_LINEFROMPOSITION, Position)), static_cast<int>(LinesAdded));
            if (LinesAdded != 0) m_foldLevelCache.clear();
            scheduleContainerFoldUpdate();
            emit textChanged();
        });
    // Container lexing (reStructuredText): Scintilla asks for styles up to a position, in idle styling chunks.
    connect(m_editor, &ScintillaEditBase::styleNeeded, this,
        [this](Scintilla::Position Position) { handleStyleNeeded(Position); });
    connect(m_editor, &ScintillaEditBase::charAdded, this, [this](int Ch) { emit charAdded(Ch); });
    // 0 would be SC_TIME_FOREVER: no dwell notifications at all.
    m_editor->send(sciMessage(SCI_SETMOUSEDWELLTIME), 400);
    connect(m_editor, &ScintillaEditBase::dwellStart, this, [this](int X, int Y) {
        const qint64 Position = positionFromPoint(QPoint(X, Y));
        if (Position >= 0) emit dwellStarted(Position, QPoint(X, Y));
    });
    connect(m_editor, &ScintillaEditBase::dwellEnd, this, [this](int, int) { emit dwellEnded(); });
    // Another text: the fold levels kept here belong to the previous one.
    connect(this, &ScintillaQtDirectBackend::DocumentReset, this, [this] { m_foldLevelCache.clear(); scheduleContainerFoldUpdate(); });
	connect(m_editor, &ScintillaEditBase::updateUi,
			this, [this](Scintilla::Update Updated) {
				const bool Indicators = std::exchange(indicatorUpdate_, false), Content = std::exchange(contentUpdate_, false);
				updateBraceHighlight();
				refreshCurrentLine(false);
				// A viewport-only update keeps the caret and selection unchanged. Reporting it
				// as a cursor move makes EPUB position sync reveal the old caret after scroll
				// sync has aligned the preview, producing large jumps around tall images.
				// The same holds for highlights painted while scrolling: Scintilla reports indicators as content.
				if ((static_cast<int>(Updated) & (Indicators && !Content ? SC_UPDATE_SELECTION : SC_UPDATE_CONTENT | SC_UPDATE_SELECTION)) != 0)
					emitCursorAndSelectionState();
				if ((static_cast<int>(Updated) & static_cast<int>(Scintilla::Update::VScroll)) != 0)
					emit viewportScrolled();
			});
	connect(m_editor, &ScintillaEditBase::marginClicked,
			this, [this](Scintilla::Position position, Scintilla::KeyMod, int margin) {
				if (!m_editor || !m_codeFoldingEnabled || margin != 1)
					return;
				const auto line = static_cast<sptr_t>(m_editor->send(sciMessage(SCI_LINEFROMPOSITION), position));
				m_editor->send(sciMessage(SCI_TOGGLEFOLD), line);
				// Folding moves the text below without a VScroll update.
				emit viewportScrolled();
			});
	// Focus picks the active or inactive current line colors.
	connect(m_editor, &ScintillaEditBase::focusChanged, this, [this](bool) { updateCurrentLineStyle(); });
	// A new height moves the line at any fixed height ratio.
	m_editor->installEventFilter(this);
	m_lastKnownLineCount = lineCount();
}

ScintillaQtDirectBackend::~ScintillaQtDirectBackend()
{
	// The editor widget belongs to its parent and can outlive this backend.
	if (m_editor)
		static_cast<CurrentLineEditBase*>(m_editor.data())->SetOverlayPainter({});
	clearLexer();
}

QWidget* ScintillaQtDirectBackend::widget() const
{
	return m_editor;
}

QAbstractScrollArea* ScintillaQtDirectBackend::scrollArea() const
{
	return m_editor;
}

void ScintillaQtDirectBackend::applySettings(const ScintillaEditorSettings& settings)
{
	if (!m_editor)
		return;

    static_cast<CurrentLineEditBase*>(m_editor.data())->SetCaretOptions(settings.caret_);
	m_editor->send(sciMessage(SCI_SETCODEPAGE), settings.useUtf8 ? Scintilla::CpUtf8 : 0);
	m_editor->send(sciMessage(SCI_SETMARGINTYPEN), 0, property("remoteLine").isValid()
        ? SC_MARGIN_RTEXT : static_cast<sptr_t>(Scintilla::MarginType::Number));
	m_editor->send(sciMessage(SCI_SETINDENTATIONGUIDES),
		settings.showIndentationGuides ? static_cast<sptr_t>(settings.indentGuideStyle) : static_cast<sptr_t>(Scintilla::IndentView::None));
	m_editor->send(sciMessage(SCI_SETINDENT), settings.tabWidth);
	m_editor->send(sciMessage(SCI_SETTABWIDTH), settings.tabWidth);
	m_editor->send(sciMessage(SCI_SETUSETABS), settings.useTabs ? 1 : 0);
	m_editor->send(sciMessage(SCI_SETTABINDENTS), settings.autoIndent ? 1 : 0);
	m_editor->send(sciMessage(SCI_SETBACKSPACEUNINDENTS), settings.autoIndent ? 1 : 0);
	m_editor->send(sciMessage(SCI_SETREADONLY), settings.readOnly ? 1 : 0);
	const bool WrapChanged = m_editor->send(sciMessage(SCI_GETWRAPMODE)) != static_cast<sptr_t>(settings.wrapMode);
	m_editor->send(sciMessage(SCI_SETWRAPMODE),
        static_cast<sptr_t>(settings.wrapMode));
	if (WrapChanged) emit viewportScrolled();
    m_editor->send(sciMessage(SCI_SETWRAPVISUALFLAGS), settings.wrapVisualFlags & ScintillaEditorSettings::WrapFlagMask);
    m_editor->send(sciMessage(SCI_SETWRAPINDENTMODE), static_cast<sptr_t>(settings.wrapIndentMode));
	m_codeFoldingEnabled = settings.showCodeFolding;
	configureCodeFolding(m_codeFoldingEnabled);
	const int changeHistoryFlags = changeHistoryFlagsForMode(settings.changeHistoryMode);
	// Keep tracking enabled while its markers are hidden. Toggling preferences
	// must not erase the document's undo history.
	m_editor->send(sciMessage(SCI_SETCHANGEHISTORY), changeHistoryFlags);

	const bool historyMarkersEnabled = (changeHistoryFlags & SC_CHANGE_HISTORY_MARKERS) != 0;
	// SCI_MARKERGET reports history only while the Markers option is set (EditModel::GetMark). The body-only mode adds
	// it with empty symbols: an Empty marker leaves the line background mask, so the text area looks unchanged.
	historyQueryable_ = settings.changeHistoryMode != ScintillaEditorSettings::ChangeHistoryOff;
	const bool hiddenHistoryMarkers = historyQueryable_ && !historyMarkersEnabled;
	for (int Marker = SC_MARKNUM_HISTORY_REVERTED_TO_ORIGIN; Marker <= SC_MARKNUM_HISTORY_REVERTED_TO_MODIFIED; ++Marker)
		m_editor->send(sciMessage(SCI_MARKERDEFINE), Marker, hiddenHistoryMarkers ? SC_MARK_EMPTY : SC_MARK_BAR);
	if (hiddenHistoryMarkers)
		m_editor->send(sciMessage(SCI_SETCHANGEHISTORY), changeHistoryFlags | SC_CHANGE_HISTORY_MARKERS);
	m_editor->send(sciMessage(SCI_SETMARGINTYPEN), 2, SC_MARGIN_SYMBOL);
	m_editor->send(sciMessage(SCI_SETMARGINMASKN), 2, SC_MASK_HISTORY);
	m_editor->send(sciMessage(SCI_SETMARGINWIDTHN), 2, historyMarkersEnabled ? 4 : 0);
	m_editor->send(sciMessage(SCI_SETMARGINSENSITIVEN), 2, 0);

	m_editor->send(sciMessage(SCI_SETVIEWWS),
		settings.showWhitespace ? SCWS_VISIBLEALWAYS : SCWS_INVISIBLE);
	m_editor->send(sciMessage(SCI_SETVIEWEOL), settings.showWhitespace ? 1 : 0);
	m_editor->send(sciMessage(SCI_SETCONTROLCHARSYMBOL),
		settings.showWhitespace ? 0 : static_cast<sptr_t>(' '));
	m_editor->send(sciMessage(SCI_SETFONTQUALITY),
		static_cast<sptr_t>(settings.fontRendering));
	applyLineSpacingScale(m_editor, m_editorFont.resolve(m_editor->font()), settings.lineSpacingScale);
	m_lineNumberMarginDigits = settings.showLineNumbers ? settings.lineNumberMarginDigits : 0;
	m_braceMatchingEnabled = settings.braceMatching;
    currentLineStyle_ = settings.currentLineStyle_;
    updateCurrentLineStyle();
	configureBraceHighlightIndicators();
	if (!m_braceMatchingEnabled)
		m_editor->send(sciMessage(SCI_BRACEHIGHLIGHT), kInvalidPosition, kInvalidPosition);
	updateBraceHighlight();
	updateLineNumberMargin(m_lineNumberMarginDigits);

	// Display settings do not change lexical state. Preserve idle styling instead
	// of synchronously recolouring the entire document on every settings update.
	m_editor->update();
}

void ScintillaQtDirectBackend::setText(const QString& text)
{
    SetTextUtf8(text.toUtf8(), text.size());
}
bool ScintillaQtDirectBackend::SetTextUtf8(const QByteArray& utf8, qsizetype Utf16Count)
{
	emit AboutToReset();
	// Larger texts arrive through AttachLoaded(), in a document made for them.
	if (!m_editor || m_editor->send(sciMessage(SCI_GETREADONLY)) || utf8.size() >= std::numeric_limits<int>::max())
		return false;
	m_editor->send(sciMessage(SCI_SETSTATUS), SC_STATUS_OK);

	const int changeHistoryFlags = static_cast<int>(m_editor->send(sciMessage(SCI_GETCHANGEHISTORY)));
	if (changeHistoryFlags != SC_CHANGE_HISTORY_DISABLED)
		m_editor->send(sciMessage(SCI_SETCHANGEHISTORY), SC_CHANGE_HISTORY_DISABLED);

	const auto PreviousLength = m_editor->send(sciMessage(SCI_GETLENGTH));
	const bool RecordUndo = m_editor->send(sciMessage(SCI_GETUNDOCOLLECTION)) != 0;
	if (RecordUndo)
		m_editor->send(sciMessage(SCI_SETUNDOCOLLECTION), 0);
	replacingDocumentText_ = true;
	textSnapshot_.reset();
	m_editor->send(sciMessage(SCI_CLEARALL));
	if (!utf8.isEmpty()) {
		// Leave room for typing after the initial insert. An exact-size
		// allocation would copy both document buffers on the first key.
		const auto Headroom = std::clamp(utf8.size() / 64, qsizetype{8}, qsizetype{64 * 1024});
		const auto Available = std::numeric_limits<int>::max() - utf8.size();
		m_editor->send(sciMessage(SCI_ALLOCATE), utf8.size() + qMin(Headroom, Available));
		m_editor->sends(sciMessage(SCI_ADDTEXT), utf8.size(), utf8.constData());
		m_editor->send(sciMessage(SCI_SETEMPTYSELECTION), 0);
	}
	replacingDocumentText_ = false;
	stylesPresent_ = false;
	const auto LoadedLength = m_editor->send(sciMessage(SCI_GETLENGTH));
	characterCount_ = LoadedLength == utf8.size()
		? Utf16Count : -1;
	if (RecordUndo)
		m_editor->send(sciMessage(SCI_SETUNDOCOLLECTION), 1);
	m_editor->send(sciMessage(SCI_EMPTYUNDOBUFFER));
	m_editor->send(sciMessage(SCI_SETSAVEPOINT));
	if (changeHistoryFlags != SC_CHANGE_HISTORY_DISABLED)
		m_editor->send(sciMessage(SCI_SETCHANGEHISTORY), changeHistoryFlags);
	syncLineCountState(false);
	m_forcedModified = false;
	emit DocumentReset();
	if (PreviousLength || LoadedLength)
		emit textChanged();
	return LoadedLength == utf8.size() && m_editor->send(sciMessage(SCI_GETSTATUS)) == SC_STATUS_OK;
}

void ScintillaQtDirectBackend::AdoptTextSnapshot(hc::document::TextSnapshot Text)
{
	if (Text.Size() == static_cast<std::size_t>(documentLength()))
		textSnapshot_ = std::move(Text);
}

void ScintillaQtDirectBackend::SetViewportReserve(int Left, int Right)
{
	if (m_editor)
		static_cast<CurrentLineEditBase*>(m_editor.data())->SetViewportReserve(Left, Right);
}

bool ScintillaQtDirectBackend::ChangeHistoryQueryable() const
{
	return historyQueryable_ && Send(SCI_GETCHANGEHISTORY) != SC_CHANGE_HISTORY_DISABLED;
}

void ScintillaQtDirectBackend::queueDecorationSignals()
{
	if (decorationFlushQueued_)
		return;
	decorationFlushQueued_ = true;
	// Idle lexing reports thousands of small style ranges; listeners see one merged range per event loop turn.
	QMetaObject::invokeMethod(this, [this] { flushDecorationSignals(); }, Qt::QueuedConnection);
}

void ScintillaQtDirectBackend::flushDecorationSignals()
{
	decorationFlushQueued_ = false;
	const PendingRange Styles = std::exchange(pendingStyles_, {});
	const PendingRange Indicators = std::exchange(pendingIndicators_, {});
	const int MarkerLine = std::exchange(pendingMarkerLine_, -1);
	if (!Styles.Empty()) emit StylesChanged(Styles.start, Styles.end - Styles.start);
	if (!Indicators.Empty()) emit IndicatorsChanged(Indicators.start, Indicators.end - Indicators.start);
	if (MarkerLine >= 0) emit MarkersChanged(MarkerLine);
}

void ScintillaQtDirectBackend::BeginTextReplacement()
{
    CaptureTextSnapshot();
    Send(SCI_SETSTATUS, SC_STATUS_OK);
    eventMask_ = Send(SCI_GETMODEVENTMASK);
    // Styles, markers and indicators are still reported: the view paints between the steps. A changed text also carries
    // bits such as SC_PERFORMED_USER, and any bit of the mask lets it through.
    Send(SCI_SETMODEVENTMASK, eventMask_ & (SC_MOD_CHANGESTYLE | SC_MOD_CHANGEFOLD | SC_MOD_CHANGEMARKER | SC_MOD_CHANGEINDICATOR | SC_MOD_CHANGELINESTATE
        | SC_MOD_CHANGEMARGIN | SC_MOD_CHANGEANNOTATION | SC_MOD_CHANGEEOLANNOTATION | SC_MOD_CHANGETABSTOPS | SC_MOD_LEXERSTATE));
    hc::text::StartDroppableEdits(Send(SCI_GETDOCPOINTER));
    Send(SCI_BEGINUNDOACTION);
    Send(SCI_SETREADONLY, 1);
}

void ScintillaQtDirectBackend::EndTextReplacement(TextSpan Changed, std::optional<hc::document::TextSnapshot> After, const qint64 UnitsDelta)
{
    Send(SCI_SETREADONLY, 0);
    Send(SCI_ENDUNDOACTION);
    hc::text::EndDroppableEdits(Send(SCI_GETDOCPOINTER), After.has_value());
    Send(SCI_SETMODEVENTMASK, eventMask_);
    if (const auto Before = qint64(textSnapshot_->Size()); !After && documentLength() != Before) {
        // Memory ran out on the way back. The text the editor still has is the document now.
        Changed = {0, Before, documentLength()};
        const auto Bytes = textRangeUtf8(0, documentLength());
        After.emplace(std::string(Bytes.constData(), std::size_t(Bytes.size())));
        characterCount_ = -1;
    }
    if (Changed.removed_) reportSpan(Changed, std::move(After), UnitsDelta);
}

void ScintillaQtDirectBackend::collectUndoStep(const qint64 Position, const QByteArray& Text, const bool Inserted, const bool Last)
{
    const qint64 Length = Text.size();
    auto& [Start, Removed, Present] = undone_;
    if (undoSteps_ == LongUndoSteps + 1) {
        undone_ = {Position, 0, 0};
        undoneUnits_ = 0;
    }
    // The span grows to cover this step; what it adds outside is in the old and in the new text.
    qint64 End = Start + Present;
    const qint64 Before = qMax<qint64>(0, Start - Position), Behind = qMax<qint64>(0, Position + (Inserted ? 0 : Length) - End);
    Start -= Before;
    Removed += Before + Behind;
    Present += Before + Behind + (Inserted ? Length : -Length);
    qint64 Units = 0;
    for (const unsigned char Byte : Text) Units += ((Byte & 0xc0) != 0x80) + (Byte >= 0xf0);
    undoneUnits_ += Inserted ? Units : -Units;
    if (!Last) return;

    undoSteps_ = 0;
    std::string New;
    if (Present) New.assign(reinterpret_cast<const char*>(Send(SCI_GETRANGEPOINTER, quintptr(Start), Present)), std::size_t(Present));
    reportSpan(undone_, textSnapshot_->Replace(std::size_t(Start), std::size_t(Removed), std::move(New)), undoneUnits_);
}

void ScintillaQtDirectBackend::reportSpan(const TextSpan& Changed, std::optional<hc::document::TextSnapshot> After, const qint64 UnitsDelta)
{
    const auto [Start, Removed, Inserted] = Changed;
    const auto Before = *textSnapshot_;
    if (After) {
        textSnapshot_ = std::move(After);
        if (characterCount_ >= 0) characterCount_ += UnitsDelta;
    }
    const int LinesAdded = lineCount() - m_lastKnownLineCount;
    emit textEdited(Start, Removed, Inserted);
    static const QMetaMethod Edited = QMetaMethod::fromSignal(&ScintillaQtDirectBackend::documentEdited);
    if (After && isSignalConnected(Edited)) {
        const int Line = lineFromPosition(Start), Column = int(Start - positionFromLine(Line));
        const auto OldEnd = std::size_t(Start + Removed), Break = Before.FindLineBreakBefore(OldEnd);
        emit documentEdited(Line, Column, int(Before.LineAt(OldEnd)), int(OldEnd - (Break + 1)), {});
        emit documentEdited(Line, Column, Line, Column, textRangeUtf8(Start, Start + Inserted));
    }
    syncLineCountState(true);
    if (LinesAdded) {
        emit linesShifted(lineFromPosition(Start), LinesAdded);
        m_foldLevelCache.clear();
    }
    scheduleContainerFoldUpdate();
    if (After) emit textChanged();
}

hc::document::TextSnapshot ScintillaQtDirectBackend::CaptureTextSnapshot() const
{
    if (!textSnapshot_) {
        const auto Bytes = textRangeUtf8(0, documentLength());
        textSnapshot_.emplace(std::string(Bytes.constData(), static_cast<std::size_t>(Bytes.size())));
    }
    return *textSnapshot_;
}

void ScintillaQtDirectBackend::AttachDocument(qintptr Document)
{
	if (!m_editor || !Document)
		return;

	emit AboutToReset();
	m_editor->send(sciMessage(SCI_SETDOCPOINTER), 0, Document);
    textSnapshot_.reset(); ++foldGeneration_;
	stylesPresent_ = true;
	// Code page and the cached counts belong to the document that was replaced.
	m_editor->send(sciMessage(SCI_SETCODEPAGE), Scintilla::CpUtf8);
	characterCount_ = -1;
	m_forcedModified = m_editor->send(sciMessage(SCI_GETMODIFY)) != 0;
	syncLineCountState(false);
	updateBraceHighlight();
	emit DocumentReset();
}

bool ScintillaQtDirectBackend::AttachLoaded(const hc::text::TextDocumentLoader& Loaded, qint64 Utf16Count)
{
	if (!m_editor)
		return false;

	emit AboutToReset();
	m_editor->send(sciMessage(SCI_SETSTATUS), SC_STATUS_OK);
	const auto History = m_editor->send(sciMessage(SCI_GETCHANGEHISTORY));
	m_editor->send(sciMessage(SCI_SETDOCPOINTER), 0, Loaded.Pointer());
	m_editor->send(sciMessage(SCI_SETCODEPAGE), Scintilla::CpUtf8);
	// The history belongs to the document; sending the flags again starts it for this one.
	m_editor->send(sciMessage(SCI_SETCHANGEHISTORY), History);
	textSnapshot_.reset(); ++foldGeneration_;
	stylesPresent_ = false;
	characterCount_ = Utf16Count;
	m_forcedModified = false;
	syncLineCountState(false);
	emit DocumentReset();
	emit textChanged();
	return documentLength() == Loaded.Length() && m_editor->send(sciMessage(SCI_GETSTATUS)) == SC_STATUS_OK;
}

QString ScintillaQtDirectBackend::text() const
{
	if (!m_editor)
		return {};

	const sptr_t length = m_editor->send(sciMessage(SCI_GETTEXTLENGTH));
	QByteArray buffer(length + 1, Qt::Uninitialized);
	m_editor->send(sciMessage(SCI_GETTEXT), length + 1, reinterpret_cast<sptr_t>(buffer.data()));
	return QString::fromUtf8(buffer.constData());
}

void ScintillaQtDirectBackend::clear()
{
	if (!m_editor)
		return;

	m_editor->send(sciMessage(SCI_CLEARALL));
	m_forcedModified = false;
	syncLineCountState(false);
	updateBraceHighlight();
}

void ScintillaQtDirectBackend::setModified(bool modified)
{
	if (!m_editor)
		return;

	if (!modified)
		m_editor->send(sciMessage(SCI_SETSAVEPOINT));
	m_forcedModified = modified;
	emit modificationChanged(isModified());
}

bool ScintillaQtDirectBackend::isModified() const
{
	if (!m_editor)
		return false;

	return m_forcedModified || (m_editor->send(sciMessage(SCI_GETMODIFY)) != 0);
}

int ScintillaQtDirectBackend::lineCount() const
{
	return m_editor ? static_cast<int>(m_editor->send(sciMessage(SCI_GETLINECOUNT))) : 0;
}

void ScintillaQtDirectBackend::setReadOnly(bool readOnly)
{
	if (m_editor)
		m_editor->send(sciMessage(SCI_SETREADONLY), readOnly ? 1 : 0);
}

bool ScintillaQtDirectBackend::isReadOnly() const
{
	return m_editor ? (m_editor->send(sciMessage(SCI_GETREADONLY)) != 0) : false;
}

bool ScintillaQtDirectBackend::hasSelectedText() const
{
	return m_editor ? (m_editor->send(sciMessage(SCI_GETSELECTIONEMPTY)) == 0) : false;
}

QString ScintillaQtDirectBackend::selectedText() const
{
	if (!m_editor || !hasSelectedText())
		return {};

	const sptr_t lengthWithTerminator = m_editor->send(sciMessage(SCI_GETSELTEXT));
	if (lengthWithTerminator <= 1)
		return {};

	QByteArray buffer(lengthWithTerminator, Qt::Uninitialized);
	m_editor->send(sciMessage(SCI_GETSELTEXT), 0, reinterpret_cast<sptr_t>(buffer.data()));
	return QString::fromUtf8(buffer.constData());
}

bool ScintillaQtDirectBackend::getSelectionRange(int& lineFrom, int& indexFrom, int& lineTo, int& indexTo) const
{
	if (!m_editor) {
		lineFrom = 0;
		indexFrom = 0;
		lineTo = 0;
		indexTo = 0;
		return false;
	}

	const sptr_t selectionStart = m_editor->send(sciMessage(SCI_GETSELECTIONSTART));
	const sptr_t selectionEnd = m_editor->send(sciMessage(SCI_GETSELECTIONEND));
	positionToLineIndex(m_editor, selectionStart, lineFrom, indexFrom);
	positionToLineIndex(m_editor, selectionEnd, lineTo, indexTo);
	return selectionStart != selectionEnd;
}

void ScintillaQtDirectBackend::setSelectionRange(int lineFrom, int indexFrom, int lineTo, int indexTo)
{
	if (!m_editor)
		return;

	const sptr_t start = positionFromLineIndex(m_editor, lineFrom, indexFrom);
	const sptr_t end = positionFromLineIndex(m_editor, lineTo, indexTo);
	m_editor->send(sciMessage(SCI_SETSEL), start, end);
	updateBraceHighlight();
	emitCursorAndSelectionState();
}

void ScintillaQtDirectBackend::setSelectionByPos(qint64 startPos, qint64 endPos)
{
	if (!m_editor) return;
	m_editor->send(sciMessage(SCI_SETSEL), startPos, endPos);
	updateBraceHighlight();
	emitCursorAndSelectionState();
}

void ScintillaQtDirectBackend::copy()
{
	if (m_editor)
		m_editor->send(sciMessage(SCI_COPY));
}

void ScintillaQtDirectBackend::setCursorPosition(int line, int index)
{
	if (!m_editor)
		return;

	const sptr_t maxLine = qMax<sptr_t>(0, static_cast<sptr_t>(lineCount() - 1));
	const sptr_t safeLine = qMax<sptr_t>(0, qMin<sptr_t>(static_cast<sptr_t>(line), maxLine));
	const sptr_t safeIndex = qMax<sptr_t>(0, static_cast<sptr_t>(index));
	const sptr_t position = positionFromLineIndex(m_editor,
		static_cast<int>(safeLine),
		static_cast<int>(safeIndex));
	m_editor->send(sciMessage(SCI_SETEMPTYSELECTION), position);
	m_editor->send(sciMessage(SCI_SCROLLCARET));
	updateBraceHighlight();
	emitCursorAndSelectionState();
}

bool ScintillaQtDirectBackend::findFirst(const QString& text,
									 bool regex,
									 bool caseSensitive,
									 bool wholeWords,
									 bool wrap,
									 bool forward)
{
	if (!m_editor || text.isEmpty())
		return false;

	int flags = 0;
	if (caseSensitive)
		flags |= SCFIND_MATCHCASE;
	if (wholeWords)
		flags |= SCFIND_WHOLEWORD;
	if (regex)
		flags |= SCFIND_CXX11REGEX | SCFIND_REGEXP;

	int lineFrom = 0;
	int indexFrom = 0;
	int lineTo = 0;
	int indexTo = 0;
	if (getSelectionRange(lineFrom, indexFrom, lineTo, indexTo))
		setSelectionRange(forward ? lineTo : lineFrom,
					  forward ? indexTo : indexFrom,
					  forward ? lineTo : lineFrom,
					  forward ? indexTo : indexFrom);
	else
		m_editor->send(sciMessage(SCI_SETEMPTYSELECTION), m_editor->send(sciMessage(SCI_GETCURRENTPOS)));

	const QByteArray needle = text.toUtf8();
    regexTarget_=(flags & (SCFIND_REGEXP|SCFIND_CXX11REGEX))!=0;
	m_editor->send(sciMessage(SCI_SETSEARCHFLAGS), flags);
	m_editor->send(sciMessage(SCI_SEARCHANCHOR));

	const MessageInt message = sciMessage(forward ? SCI_SEARCHNEXT : SCI_SEARCHPREV);
	if (m_editor->sends(message, flags, needle.constData()) != -1) {
		m_editor->send(sciMessage(SCI_SCROLLCARET));
		return true;
	}

	if (!wrap)
		return false;

	const sptr_t wrapPosition = forward ? 0 : m_editor->send(sciMessage(SCI_GETLENGTH));
	m_editor->send(sciMessage(SCI_SETEMPTYSELECTION), wrapPosition);
	m_editor->send(sciMessage(SCI_SEARCHANCHOR));
	if (m_editor->sends(message, flags, needle.constData()) == -1)
		return false;

	m_editor->send(sciMessage(SCI_SCROLLCARET));
	return true;
}

void ScintillaQtDirectBackend::replace(const QString& replacement)
{
	if (!m_editor)
		return;

	const QByteArray utf8 = replacement.toUtf8();
	m_editor->sends(sciMessage(SCI_REPLACESEL), 0, utf8.constData());
}

qint64 ScintillaQtDirectBackend::countMatches(const QString& text,
										   bool regex,
										   bool caseSensitive,
										   bool wholeWords)
{
	if (!m_editor || text.isEmpty())
		return 0;
	return countMatchesInRange(text, regex, caseSensitive, wholeWords,
							   0, m_editor->send(sciMessage(SCI_GETLENGTH)));
}

qint64 ScintillaQtDirectBackend::countMatchesInRange(const QString& text,
												  bool regex,
												  bool caseSensitive,
												  bool wholeWords,
												  qint64 startPos,
												  qint64 endPos)
{
	if (!m_editor || text.isEmpty() || startPos >= endPos)
		return 0;

	int flags = 0;
	if (caseSensitive) flags |= SCFIND_MATCHCASE;
	if (wholeWords)    flags |= SCFIND_WHOLEWORD;
	if (regex)         flags |= SCFIND_CXX11REGEX | SCFIND_REGEXP;

	const QByteArray needle = text.toUtf8();
	qint64 count = 0;
	qint64 searchStart = startPos;

	while (searchStart < endPos) {
		m_editor->send(sciMessage(SCI_SETTARGETSTART), searchStart);
		m_editor->send(sciMessage(SCI_SETTARGETEND), endPos);
		m_editor->send(sciMessage(SCI_SETSEARCHFLAGS), flags);
		const sptr_t pos = m_editor->sends(sciMessage(SCI_SEARCHINTARGET),
										   static_cast<sptr_t>(needle.size()),
										   needle.constData());
		if (pos < 0)
			break;
		++count;
		const qint64 matchEnd = m_editor->send(sciMessage(SCI_GETTARGETEND));
		searchStart = qMax(matchEnd, searchStart + 1);
	}
	return count;
}

qintptr ScintillaQtDirectBackend::Send(unsigned int Message, quintptr W, qintptr L) const
{ return m_editor ? m_editor->send(Message,W,L) : 0; }

void hc::document::SearchHighlightStyle::Apply(ScintillaQtDirectBackend& Editor) const
{
    const auto Configure = [&](int Id, int TextId, int Mode, QColor Color) {
        const bool Filled = Mode == Both || Mode == Fill;
        const int Shape = Mode == Hidden ? INDIC_HIDDEN : Mode == Underline ? INDIC_PLAIN : INDIC_STRAIGHTBOX;
        Color.setAlpha(Filled ? 255 : 0);
        Editor.setIndicatorStyle(Id, Shape, Color);
        // PlatQt paints a solid rectangle when fill and stroke are identical.
        // A distinct outline alpha keeps the configured stroke visible in Both.
        Editor.Send(SCI_INDICSETOUTLINEALPHA, Id, Mode == Both ? 165 : 255);
        Editor.Send(SCI_INDICSETSTROKEWIDTH, Id, width_ * 100);
        const auto Linear = [](double Channel) {
            return Channel <= .04045 ? Channel / 12.92 : std::pow((Channel + .055) / 1.055, 2.4);
        };
        const double Luma = .2126*Linear(Color.redF()) + .7152*Linear(Color.greenF()) + .0722*Linear(Color.blueF());
        Editor.setIndicatorStyle(TextId, Filled ? INDIC_TEXTFORE : INDIC_HIDDEN, Luma > .179 ? Qt::black : Qt::white);
    };
    Configure(Active, ActiveText, active_, activeColor_);
    Configure(Other, OtherText, other_, otherColor_);
}

void ScintillaQtDirectBackend::setIndicatorStyle(int indicatorId, int style, const QColor& color)
{
	if (!m_editor)
		return;
	m_editor->send(sciMessage(SCI_INDICSETSTYLE), indicatorId, style);
	// Search/exclusion fills must not tint the glyphs drawn above them.
	m_editor->send(sciMessage(SCI_INDICSETUNDER), indicatorId, 1);
	const int sciColor = color.red() | (color.green() << 8) | (color.blue() << 16);
	m_editor->send(sciMessage(SCI_INDICSETFORE), indicatorId, sciColor);
	m_editor->send(sciMessage(SCI_INDICSETALPHA), indicatorId, color.alpha());
	m_editor->send(sciMessage(SCI_INDICSETOUTLINEALPHA), indicatorId, qMax(color.alpha(), 160));
}

void ScintillaQtDirectBackend::applyIndicator(int indicatorId, qint64 startPos, qint64 length)
{
	if (!m_editor || length <= 0)
		return;
	m_editor->send(sciMessage(SCI_SETINDICATORCURRENT), indicatorId);
	m_editor->send(sciMessage(SCI_INDICATORFILLRANGE), startPos, length);
}

void ScintillaQtDirectBackend::clearIndicator(int indicatorId, qint64 startPos, qint64 length)
{
	if (!m_editor || length <= 0)
		return;
	m_editor->send(sciMessage(SCI_SETINDICATORCURRENT), indicatorId);
	m_editor->send(sciMessage(SCI_INDICATORCLEARRANGE), startPos, length);
}

void ScintillaQtDirectBackend::clearAllIndicator(int indicatorId)
{
	if (!m_editor)
		return;
	const qint64 docLen = m_editor->send(sciMessage(SCI_GETLENGTH));
	clearIndicator(indicatorId, 0, docLen);
}

qint64 ScintillaQtDirectBackend::selectionStartPos() const
{
	if (!m_editor) return 0;
	return m_editor->send(sciMessage(SCI_GETSELECTIONSTART));
}

qint64 ScintillaQtDirectBackend::selectionEndPos() const
{
	if (!m_editor) return 0;
	return m_editor->send(sciMessage(SCI_GETSELECTIONEND));
}

qint64 ScintillaQtDirectBackend::documentLength() const
{
	if (!m_editor) return 0;
	return m_editor->send(sciMessage(SCI_GETLENGTH));
}

qint64 ScintillaQtDirectBackend::currentPos() const
{
	if (!m_editor) return 0;
	return m_editor->send(sciMessage(SCI_GETCURRENTPOS));
}

qint64 ScintillaQtDirectBackend::matchStartPos() const
{
	if (!m_editor) return -1;
	return m_editor->send(sciMessage(SCI_GETSELECTIONSTART));
}

qint64 ScintillaQtDirectBackend::matchEndPos() const
{
	if (!m_editor) return -1;
	return m_editor->send(sciMessage(SCI_GETSELECTIONEND));
}

void ScintillaQtDirectBackend::scrollRangeToView(qint64 startPos, qint64 endPos)
{
	if (!m_editor)
		return;

	const sptr_t start = qMax<sptr_t>(0, static_cast<sptr_t>(startPos));
	const sptr_t end = qMax(start, static_cast<sptr_t>(endPos));
	m_editor->send(sciMessage(SCI_SCROLLRANGE), start, end);
}

void ScintillaQtDirectBackend::setSearchTargetRange(qint64 startPos, qint64 endPos)
{
	if (!m_editor) return;
	m_editor->send(sciMessage(SCI_SETTARGETSTART), startPos);
	m_editor->send(sciMessage(SCI_SETTARGETEND), endPos);
}

qint64 ScintillaQtDirectBackend::searchInTarget(const QString& text, int flags)
{
    if(!m_editor)return -1;regexTarget_=(flags&(SCFIND_REGEXP|SCFIND_CXX11REGEX))!=0;
    m_editor->send(sciMessage(SCI_SETSEARCHFLAGS),flags);const auto Bytes=text.toUtf8();
    return m_editor->sends(sciMessage(SCI_SEARCHINTARGET),Bytes.size(),Bytes.constData());
}

qint64 ScintillaQtDirectBackend::targetEnd() const
{
	if (!m_editor) return -1;
	return m_editor->send(sciMessage(SCI_GETTARGETEND));
}

void ScintillaQtDirectBackend::replaceInTarget(const QString& text)
{
	if (!m_editor) return;
	const QByteArray utf8 = text.toUtf8();
	m_editor->sends(sciMessage(regexTarget_?SCI_REPLACETARGETRE:SCI_REPLACETARGET), utf8.size(), utf8.constData());
}

void ScintillaQtDirectBackend::setEditorFont(const QFont& font)
{
	if (!m_editor)
		return;

	m_editorFont = font;
	m_editor->setFont(font);

	const QByteArray family = font.family().toUtf8();
	const int pointSize = qMax(1, font.pointSize() > 0 ? font.pointSize() : font.pointSizeF() > 0.0 ? qRound(font.pointSizeF()) : 10);
	m_editor->sends(sciMessage(SCI_STYLESETFONT), STYLE_DEFAULT, family.constData());
	m_editor->send(sciMessage(SCI_STYLESETSIZE), STYLE_DEFAULT, pointSize);
	m_editor->sends(sciMessage(SCI_STYLESETFONT), STYLE_LINENUMBER, family.constData());
	m_editor->send(sciMessage(SCI_STYLESETSIZE), STYLE_LINENUMBER, pointSize);
	// Propagate the font while restoring colors cleared by SCI_STYLECLEARALL.
	// Preference reloads must preserve gutter, indent and lexer styles.
	applyThemeColors(m_darkTheme);
	updateLineNumberMargin(m_lineNumberMarginDigits);
}

QFont ScintillaQtDirectBackend::editorFont() const
{
	return m_editorFont;
}

int ScintillaQtDirectBackend::firstVisibleLine() const
{
	return m_editor ? static_cast<int>(m_editor->send(sciMessage(SCI_GETFIRSTVISIBLELINE))) : 0;
}

void ScintillaQtDirectBackend::restoreViewState(qint64 caretPosition, int firstVisibleLine)
{
	if (!m_editor)
		return;

	const sptr_t documentLength = m_editor->send(sciMessage(SCI_GETLENGTH));
	const sptr_t safeCaret = qBound<sptr_t>(0, static_cast<sptr_t>(caretPosition), documentLength);
	m_editor->send(sciMessage(SCI_GOTOPOS), safeCaret);

	const int currentFirstVisibleLine = static_cast<int>(m_editor->send(sciMessage(SCI_GETFIRSTVISIBLELINE)));
	m_editor->send(sciMessage(SCI_LINESCROLL), 0, qMax(0, firstVisibleLine) - currentFirstVisibleLine);
	updateBraceHighlight();
	emitCursorAndSelectionState();
}

double ScintillaQtDirectBackend::fractionalLineAtViewportRatio(double ratio) const
{
	if (!m_editor)
		return 1.0;
	// SCI_POSITIONFROMPOINT takes pixels, so wrapping and folding are already applied.
	const int Height = qMax(1, m_editor->viewport()->height());
	const sptr_t Y = static_cast<sptr_t>(Height * qBound(0.0, ratio, 1.0));
	const sptr_t Position = Send(SCI_POSITIONFROMPOINT, 0, Y);
	if (Position < 0)
		return static_cast<double>(Send(SCI_DOCLINEFROMVISIBLE, Send(SCI_GETFIRSTVISIBLELINE)) + 1);
	const int Line = static_cast<int>(Send(SCI_LINEFROMPOSITION, Position));
	const sptr_t Top = Send(SCI_POINTYFROMPOSITION, 0, Send(SCI_POSITIONFROMLINE, Line));
	const int Row = qMax(1, textHeight(Line));
	const int Rows = qMax(1, static_cast<int>(Send(SCI_WRAPCOUNT, Line)));
	return Line + 1 + qBound(0.0, static_cast<double>(Y - Top) / (Rows * Row), 0.999);
}

void ScintillaQtDirectBackend::scrollFractionalLineToViewportRatio(double fractionalLine, double ratio)
{
	if (!m_editor)
		return;
	const int Total = qMax(1, lineCount());
	const double Clamped = qBound(1.0, fractionalLine, static_cast<double>(Total));
	const int Requested = qBound(0, static_cast<int>(Clamped) - 1, Total - 1);
	double Fraction = qBound(0.0, Clamped - static_cast<int>(Clamped), 0.999);
	const int Line = visibleAnchorLine(Requested);
	if (Line != Requested)
		Fraction = 0.0;
	const int Height = qMax(1, m_editor->viewport()->height());
	const int Row = qMax(1, textHeight(Line));
	const int Rows = qMax(1, static_cast<int>(Send(SCI_WRAPCOUNT, Line)));
	// The line's top sits Fraction of its rows above the target height.
	const double Desired = Height * qBound(0.0, ratio, 1.0) - Fraction * Rows * Row;
	// SCI_LINESCROLL counts display rows, wrapped sub-rows included. Rows between here and the target can differ
	// in height, so the landing is measured again; the scroll limits end the loop when the target is out of reach.
	for (int Pass = 0; Pass < 3; ++Pass) {
		const sptr_t Top = Send(SCI_POINTYFROMPOSITION, 0, Send(SCI_POSITIONFROMLINE, Line));
		const int Delta = static_cast<int>(qRound((Top - Desired) / Row));
		if (Delta == 0)
			break;
		Send(SCI_LINESCROLL, 0, Delta);
	}
}

bool ScintillaQtDirectBackend::isScrolledToEnd() const
{
	if (!m_editor)
		return true;
	const sptr_t Last = qMax(0, lineCount() - 1);
	const sptr_t Bottom = Send(SCI_VISIBLEFROMDOCLINE, Last) + qMax<sptr_t>(1, Send(SCI_WRAPCOUNT, Last));
	return Send(SCI_GETFIRSTVISIBLELINE) + Send(SCI_LINESONSCREEN) >= Bottom;
}

int ScintillaQtDirectBackend::visibleAnchorLine(int line) const
{
	// A line hidden by a fold has no screen position; use the header that hides it.
	for (int Depth = 0; Depth < 128 && line > 0 && !Send(SCI_GETLINEVISIBLE, line); ++Depth) {
		const int Parent = static_cast<int>(Send(SCI_GETFOLDPARENT, line));
		if (Parent < 0 || Parent >= line)
			break;
		line = Parent;
	}
	return line;
}

bool ScintillaQtDirectBackend::eventFilter(QObject* watched, QEvent* event)
{
	if (watched == m_editor.data() && event->type() == QEvent::Resize)
		emit viewportScrolled();
	return ITextEditorBackend::eventFilter(watched, event);
}

int ScintillaQtDirectBackend::textHeight(int line) const
{
	return m_editor ? static_cast<int>(m_editor->send(sciMessage(SCI_TEXTHEIGHT), line)) : 0;
}

int ScintillaQtDirectBackend::leftMarginWidth() const
{
	if (!m_editor)
		return 0;
	// 모든 마진(줄 번호, 기호 등) 폭 합산
	int total = 0;
	for (int i = 0; i < 5; ++i)
		total += static_cast<int>(m_editor->send(sciMessage(SCI_GETMARGINWIDTHN), i));
	// 텍스트 영역 왼쪽 패딩 (텍스트 시작 위치까지의 추가 간격)
	total += static_cast<int>(m_editor->send(sciMessage(SCI_GETMARGINLEFT)));
	return total;
}

qintptr ScintillaQtDirectBackend::RowTextCharacter(qintptr Position) const
{
	if (!m_editor)
		return Position;
	const auto Blank = [this](qintptr At) { const auto Char = Send(SCI_GETCHARAT, quintptr(At)); return Char == ' ' || Char == '\t'; };
	const qintptr Line = Send(SCI_LINEFROMPOSITION, quintptr(Position)), Start = Send(SCI_POSITIONFROMLINE, quintptr(Line)), End = Send(SCI_GETLINEENDPOSITION, quintptr(Line));
	if (Position >= End || !Blank(Position))
		return Position;
	// Bounded: a run of indentation or padding is short, and this runs on every caret move.
	const qintptr Row = Send(SCI_POINTYFROMPOSITION, 0, Position);
	for (qintptr At = Send(SCI_POSITIONAFTER, quintptr(Position)), Steps = 0; At < End && Steps < 256; At = Send(SCI_POSITIONAFTER, quintptr(At)), ++Steps)
	{
		if (Send(SCI_POINTYFROMPOSITION, 0, At) != Row)
			break;
		if (!Blank(At))
			return At;
	}
	for (qintptr At = Position, Steps = 0; At > Start && Steps < 256; ++Steps)
	{
		At = Send(SCI_POSITIONBEFORE, quintptr(At));
		if (Send(SCI_POINTYFROMPOSITION, 0, At) != Row)
			break;
		if (!Blank(At))
			return At;
	}
	return Position;
}

void ScintillaQtDirectBackend::SetCurrentLineColors(const CurrentLineColors& Colors)
{
	currentLineColors_ = Colors;
    updateCurrentLineStyle();
}

void ScintillaQtDirectBackend::SetPreviewFocus(bool Focused)
{
    previewFocus_ = Focused;
    updateCurrentLineStyle();
}

void ScintillaQtDirectBackend::updateCurrentLineStyle()
{
    if (!m_editor) return;
    using Style = hc::document::CurrentLineStyle;
    const auto& S = currentLineStyle_;
    const int BarPadding = S.enabled_ ? S.bar_ : 0;
    if (BarPadding != currentLineBarPadding_) {
        // Reserve room inside the text surface without moving the gutters or changing the glyph padding.
        const auto TextPadding = Send(SCI_GETMARGINLEFT) - currentLineBarPadding_;
        currentLineBarPadding_ = BarPadding;
        Send(SCI_SETMARGINLEFT, 0, TextPadding + BarPadding);
    }
    const auto& Colors = currentLineColors_;
    const bool Focused = previewFocus_.value_or(m_editor->hasFocus());
    const bool Muted = !Focused && S.inactive_ == Style::Muted;
    const auto Color = [](qintptr Value) { return QColor(Value & 255, (Value >> 8) & 255, (Value >> 16) & 255); };
    const QColor Base = Color(Send(SCI_STYLEGETBACK, STYLE_DEFAULT));
    const QColor Text = Color(Send(SCI_STYLEGETFORE, STYLE_DEFAULT));
    const bool Dark = Base.lightness() < 128;
    auto& Paint = linePaint_;
    Paint = {};
    Paint.background_ = Base;
    Paint.visible_ = S.enabled_ && (Focused || S.inactive_ != Style::Hide);
    Paint.ruler_ = Paint.visible_ && !Muted && S.ruler_;
    const auto Alpha = [](QColor C, double Amount) { C.setAlphaF(float(Amount)); return C; };
    const auto Blend = [&](const QColor& C, double Amount) {
        const auto Mix = [Amount](int A, int B) { return qRound(A + (B - A) * Amount); };
        return QColor(Mix(Base.red(), C.red()), Mix(Base.green(), C.green()), Mix(Base.blue(), C.blue()));
    };
    if (Paint.visible_) {
        const auto Accent = Colors.accent.isValid() ? Colors.accent : Alpha(Colors.gutter, 1);
        const auto Alternate = Colors.alternate.isValid() ? Colors.alternate : Blend(Text, .04);
        if (S.edge_ != Style::NoEdge) {
            Paint.frame_ = Muted || S.separator_ ? Colors.frameInactive : Colors.frame;
            // Preserve the user's theme alpha for the original style.
            if (!Muted && S.preset_ != 0)
                Paint.frame_ = Alpha(Paint.frame_, (Dark ? S.edgeDark_ : S.edgeLight_) / 100.);
        }
        if (S.bar_) Paint.bar_ = Muted ? Colors.frameInactive : Accent;
        if (S.gutter_ == Style::Highlight) Paint.gutter_ = Muted ? Colors.gutterInactive : Colors.gutter;
        if (S.gutter_ == Style::Foreground) Paint.gutter_ = Alpha(Text, Dark ? .08 : .07);
        if (S.number_ == Style::Highlight) Paint.number_ = Muted ? Colors.numberInactive : Colors.number;
        if (S.number_ == Style::Foreground) Paint.number_ = Text;
        Paint.bold_ = S.number_ != Style::None && (!Muted || S.preset_ == 0 || S.number_ == Style::Foreground);

        if (S.fill_ != Style::NoFill) {
            const bool Neutralize = Muted && (S.fill_ == Style::Accent || S.fill_ == Style::EqualLuminance);
            double Amount = (Dark ? S.fillDark_ : S.fillLight_) / 100.;
            if (Neutralize || S.fill_ == Style::Alternate) {
                Paint.fill_ = S.shape_ == Style::Row ? Alternate : Alpha(Text, .035);
            } else {
                const QColor Tint = S.fill_ == Style::Neutral ? Text : Accent;
                if (S.fill_ == Style::EqualLuminance) {
                    const auto Luminance = [](const QColor& C) {
                        const auto Linear = [](double V) { return V <= .04045 ? V / 12.92 : std::pow((V + .055) / 1.055, 2.4); };
                        return .2126 * Linear(C.redF()) + .7152 * Linear(C.greenF()) + .0722 * Linear(C.blueF());
                    };
                    const double Target = Luminance(Alternate);
                    double Low = 0, High = .6;
                    for (int I = 0; I < 12; ++I) {
                        Amount = (Low + High) / 2;
                        if ((Luminance(Blend(Tint, Amount)) < Target) == Dark) Low = Amount;
                        else High = Amount;
                    }
                }
                Paint.fill_ = S.shape_ == Style::Row ? Blend(Tint, Amount) : Alpha(Tint, Amount);
            }
        }
    }
    // Solid fills stay below Scintilla's selection layer, including wrapped lines.
    if (S.shape_ == Style::Row && Paint.fill_.isValid()) {
        const auto& C = Paint.fill_;
        Send(SCI_SETCARETLINELAYER, SC_LAYER_BASE);
        Send(SCI_SETCARETLINEVISIBLEALWAYS, 1);
        Send(SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET_LINE_BACK, C.red() | (C.green() << 8) | (C.blue() << 16) | 0xff000000u);
    } else if (Send(SCI_GETCARETLINEVISIBLE)) {
        Send(SCI_SETCARETLINEVISIBLE, 0);
        Send(SCI_SETCARETLINEVISIBLEALWAYS, 0);
    }
    refreshCurrentLine(true);
    m_editor->viewport()->update();
}

ScintillaQtDirectBackend::CurrentLineBand ScintillaQtDirectBackend::currentLineBand() const
{
	CurrentLineBand Band;
	if (!m_editor || !linePaint_.visible_)
		return Band;
	const sptr_t Line = Send(SCI_LINEFROMPOSITION, Send(SCI_GETCURRENTPOS));
	// A line hidden by a fold has no screen position.
	if (!Send(SCI_GETLINEVISIBLE, Line))
		return Band;
	// Scintilla reports device pixels only under the pixel-aligned scale technique.
	const qreal Scale = Send(SCI_GETSCALETECHNIQUE) == static_cast<sptr_t>(Scintilla::ScaleTechnique::PixelAligned)
		? m_editor->devicePixelRatioF() : 1.0;
	const auto Logical = [Scale](sptr_t Value) { return static_cast<int>(std::lround(Value / Scale)); };
	const sptr_t Top = Send(SCI_POINTYFROMPOSITION, 0, Send(SCI_POSITIONFROMLINE, Line));
	const sptr_t Height = Send(SCI_TEXTHEIGHT, Line) * qMax<sptr_t>(1, Send(SCI_WRAPCOUNT, Line));
	sptr_t Margins = 0;
	for (sptr_t Margin = 0, Count = Send(SCI_GETMARGINS); Margin < Count; ++Margin)
		Margins += Send(SCI_GETMARGINWIDTHN, Margin);
	const int TextLeft = Logical(Margins);
	Band.line = static_cast<int>(Line);
	Band.text = QRect(TextLeft, Logical(Top), qMax(0, m_editor->viewport()->width() - TextLeft), Logical(Height));
	Band.number = QRect(0, Logical(Top), Logical(Send(SCI_GETMARGINWIDTHN, 0)), Logical(Send(SCI_TEXTHEIGHT, Line)));
	Band.bar = QRect(TextLeft, Band.text.top(), Logical(Margins + currentLineBarPadding_) - TextLeft, Band.text.height());
	return Band;
}

void ScintillaQtDirectBackend::refreshCurrentLine(bool Repaint)
{
	if (!m_editor)
		return;
	const CurrentLineBand Band = currentLineBand();
	if (!Repaint && Band == currentLineBand_)
		return;
    // Invalidate only the two logical lines, including wrapped rows and margin bars.
    for (const auto& Place : {currentLineBand_, Band}) {
        if (Place.line >= 0)
            m_editor->viewport()->update(QRect(0, Place.text.top(), m_editor->viewport()->width(), Place.text.height()));
    }
	currentLineBand_ = Band;
}

void ScintillaQtDirectBackend::SetSearchLine(int Line, QColor Color)
{
    if (Line == searchLine_ && Color == searchLineColor_) return;
    searchLine_ = Line;
    searchLineColor_ = Color;
    if (m_editor) m_editor->viewport()->update();
}

void ScintillaQtDirectBackend::paintSearchLine()
{
    if (searchLine_ < 0 || !m_editor || !Send(SCI_GETLINEVISIBLE, searchLine_)) return;
    const int Width = int(Send(SCI_GETMARGINWIDTHN, 0));
    if (Width <= 0) return;
    const int Y = pointFromPosition(positionFromLine(searchLine_)).y();
    const QRect Cell(0, Y, Width, textHeight(searchLine_));
    if (!Cell.intersects(m_editor->viewport()->rect())) return;
    QPainter Painter(m_editor->viewport());
    const auto Background = Send(SCI_STYLEGETBACK, STYLE_LINENUMBER);
    const QColor Paper(Background & 255, (Background >> 8) & 255, (Background >> 16) & 255);
    Painter.fillRect(Cell, Paper);
    QColor Tint = searchLineColor_;
    Tint.setAlpha(44);
    Painter.fillRect(Cell, Tint);
    Painter.fillRect(Cell.left(), Y, 3, Cell.height(), searchLineColor_);
    auto Font = editorFont();
    Font.setPointSizeF(qMax(2., Send(SCI_STYLEGETSIZEFRACTIONAL, STYLE_LINENUMBER) / 100. + Send(SCI_GETZOOM)));
    Font.setBold(true);
    Painter.setFont(Font);
    Painter.setPen(Paper.lightness() > 160 && searchLineColor_.lightness() > 130
        ? searchLineColor_.darker(225) : searchLineColor_);
    Painter.drawText(Cell.adjusted(0,0,-kMarginNumberPadding,0), Qt::AlignVCenter | Qt::AlignRight,
                     QString::number(searchLine_ + 1));
}

void ScintillaQtDirectBackend::paintCurrentLine(const QPaintEvent* Event)
{
    using Style = hc::document::CurrentLineStyle;
    refreshCurrentLine(false);
    const auto& Band = currentLineBand_;
    const auto& S = currentLineStyle_;
    const auto& Paint = linePaint_;
    if (!m_editor || Band.line < 0) return;
    QWidget* Viewport = m_editor->viewport();
    const QRect Area = Band.text;
    if (!Paint.ruler_ && !Event->region().intersects(Area.united(Band.number))) return;
    QPainter Painter(Viewport);
    if (Paint.ruler_) {
        auto Veil = Paint.background_;
        Veil.setAlphaF(.58f);
        Painter.save();
        Painter.setClipRegion(QRegion(Viewport->rect()).subtracted(QRect(0, Area.top(), Viewport->width(), Area.height())));
        Painter.fillRect(Viewport->rect(), Veil);
        Painter.restore();
    }
    const auto& Gutter = Paint.gutter_;
    const auto& Number = Paint.number_;
    const auto& Frame = Paint.frame_;
    if (!Band.number.isEmpty() && (Gutter.isValid() || Number.isValid())) {
		// The number margin draws every line with STYLE_LINENUMBER, so the current number is drawn again
		// over an opaque cell: the margin background first, then the tint.
		const sptr_t Back = Send(SCI_STYLEGETBACK, STYLE_LINENUMBER);
		Painter.fillRect(Band.number, QColor(static_cast<int>(Back & 0xFF), static_cast<int>((Back >> 8) & 0xFF), static_cast<int>((Back >> 16) & 0xFF)));
        if (Gutter.isValid()) Painter.fillRect(Band.number, Gutter);

		// Same face, size, zoom and quality as Scintilla's line number font (PlatQt FontAndCharacterSet).
		const sptr_t FaceLength = Send(SCI_STYLEGETFONT, STYLE_LINENUMBER);
		QByteArray Face(FaceLength + 1, '\0');
		Send(SCI_STYLEGETFONT, STYLE_LINENUMBER, reinterpret_cast<sptr_t>(Face.data()));
		Face.truncate(FaceLength);
		const sptr_t Size = qMax<sptr_t>(2 * SC_FONT_SIZE_MULTIPLIER,
			Send(SCI_STYLEGETSIZEFRACTIONAL, STYLE_LINENUMBER) + Send(SCI_GETZOOM) * SC_FONT_SIZE_MULTIPLIER);
		QFont Font;
		const sptr_t Quality = Send(SCI_GETFONTQUALITY);
		Font.setStyleStrategy(Quality == SC_EFF_QUALITY_NON_ANTIALIASED ? QFont::NoAntialias
			: Quality == SC_EFF_QUALITY_DEFAULT ? QFont::PreferDefault : QFont::PreferAntialias);
		Font.setFamily(QString::fromUtf8(Face));
		Font.setPointSizeF(static_cast<qreal>(Size) / SC_FONT_SIZE_MULTIPLIER);
		// ViewStyle floors each font's ascent and adds the extra ascent to place the baseline.
		const qreal Baseline = Band.number.top() + std::floor(QFontMetricsF(Font, Viewport).ascent())
			+ static_cast<qreal>(Send(SCI_GETEXTRAASCENT));
        Font.setBold(Paint.bold_);
        // A partial remote document has no absolute number until the server has counted its prefix.
        const auto First = property("remoteLine");
        const QString Text = !First.isValid() ? QString::number(Band.line + 1)
            : First.toLongLong() < 0 ? QString() : QLocale().toString(First.toLongLong() + Band.line + 1);
		const qreal Right = Band.number.left() + Band.number.width() - kMarginNumberPadding;
		Painter.setFont(Font);
        const auto Normal = Send(SCI_STYLEGETFORE, STYLE_LINENUMBER);
        Painter.setPen(Number.isValid() ? Number : QColor(Normal & 255, (Normal >> 8) & 255, (Normal >> 16) & 255));
		mrst::scintilla::drawTextWithMask(Painter, QPointF(Right - QFontMetricsF(Font, Viewport).horizontalAdvance(Text), Baseline), Text);
	}

    if (Area.isEmpty()) return;
    if (S.shape_ == Style::Capsule) {
        Painter.setRenderHint(QPainter::Antialiasing);
        Painter.setPen(Frame.isValid() ? QPen(Frame) : QPen(Qt::NoPen));
        if (Paint.fill_.isValid()) Painter.setBrush(Paint.fill_);
        Painter.drawRoundedRect(QRectF(Area).adjusted(3.5, 1.5, -3.5, -1.5), 7, 7);
    } else {
        if (Paint.fill_.isValid() && S.shape_ == Style::Fade) {
            QLinearGradient Gradient(Area.topLeft(), Area.topRight());
            Gradient.setColorAt(0, Paint.fill_);
            auto Clear = Paint.fill_;
            Clear.setAlpha(0);
            Gradient.setColorAt(1, Clear);
            Painter.fillRect(Area, Gradient);
        }
        if (Frame.isValid()) {
            if (S.edge_ == Style::Frame) {
                Painter.setPen(Frame);
                Painter.drawRect(Area.adjusted(0,0,-1,-1));
            } else if (S.edge_ == Style::Rules) {
                Painter.fillRect(QRect(Area.left(), Area.top(), Area.width(), 1), Frame);
                Painter.fillRect(QRect(Area.left(), Area.bottom(), Area.width(), 1), Frame);
            } else if (S.edge_ == Style::Underline) {
                Painter.fillRect(QRect(Area.left(), Area.bottom()-1, Area.width(), 2), Frame);
            }
        }
    }
    if (Paint.bar_.isValid())
        Painter.fillRect(Band.bar, Paint.bar_);
}

int ScintillaQtDirectBackend::changeHistoryFlags() const
{
	return m_editor ? static_cast<int>(m_editor->send(sciMessage(SCI_GETCHANGEHISTORY))) : 0;
}

void ScintillaQtDirectBackend::setLineEnding(ScintillaDocument::LineEnding lineEnding, bool convertExisting)
{
	if (!m_editor)
		return;

	sptr_t eolMode = static_cast<sptr_t>(Scintilla::EndOfLine::CrLf);
	if (lineEnding == ScintillaDocument::LF)
		eolMode = static_cast<sptr_t>(Scintilla::EndOfLine::Lf);
	else if (lineEnding == ScintillaDocument::CR)
		eolMode = static_cast<sptr_t>(Scintilla::EndOfLine::Cr);

	m_editor->send(sciMessage(SCI_SETEOLMODE), eolMode);
	if (convertExisting)
		m_editor->send(sciMessage(SCI_CONVERTEOLS), eolMode);
}

bool ScintillaQtDirectBackend::applyLanguage(const QString& displayName)
{
	if (!m_editor)
		return false;

	clearLexer();

	const QString lexerKey = TextLexerRegistry::instance().lexerKeyForDisplayName(displayName);
	m_editor->send(sciMessage(kSciSetLexer), SCLEX_NULL);
	// reStructuredText: Lexilla has no lexer for it. Without an ILexer Scintilla asks for styles through
	// SCN_STYLENEEDED and handleStyleNeeded() paints them; fold levels come from updateContainerFoldLevels().
	if (lexerKey.compare(QStringLiteral("rst-container"), Qt::CaseInsensitive) == 0) {
		m_rstLexer = std::make_unique<hc::rst::syntax::RstContainerLexer>();
		m_foldSource = FoldSource::RstContainer;
		m_editor->send(sciMessage(SCI_SETILEXER), 0, 0);
		m_editor->sends(sciMessage(kSciSetLexerLanguage), 0, nullptr);
		m_currentLexerKey = lexerKey;
		m_currentLanguageName = displayName;
		configureCodeFolding(m_codeFoldingEnabled);
		applyThemeColors(m_darkTheme);
		updateIdleStyling();
		invalidateStyling();
		updateContainerFoldLevels();
		writeLexerTrace(displayName, lexerKey, true);
		return true;
	}
	if (lexerKey.compare(QStringLiteral("none"), Qt::CaseInsensitive) == 0) {
		m_editor->send(sciMessage(SCI_SETILEXER), 0, 0);
		m_editor->sends(sciMessage(kSciSetLexerLanguage), 0, nullptr);
		m_editor->send(sciMessage(SCI_SETPROPERTY),
			reinterpret_cast<uptr_t>("fold"),
			reinterpret_cast<sptr_t>("0"));
		writeLexerTrace(displayName, lexerKey, true);
		configureCodeFolding(false);
		applyThemeColors(m_darkTheme);
		updateIdleStyling();
		if (stylesPresent_) m_editor->send(sciMessage(SCI_CLEARDOCUMENTSTYLE));
		stylesPresent_ = false;
		return true;
	}

	if(lexerKey==QStringLiteral("markdown"))m_editor->send(sciMessage(SCI_SETPROPERTY),reinterpret_cast<uptr_t>("lexer.markdown.header.eolfill"),reinterpret_cast<sptr_t>("1"));
	const QByteArray lexerName = lexerKey.toUtf8();

	#if defined(MV_DIRECT_SCINTILLA_HAS_LEXILLA_LEXERS)
	m_currentLexer = CreateLexer(lexerName.constData());
	if (!m_currentLexer) {
		m_editor->send(sciMessage(SCI_SETILEXER), 0, 0);
		updateIdleStyling();
		writeLexerTrace(displayName, lexerKey, false);
		return false;
	}

	m_editor->send(sciMessage(SCI_SETILEXER), 0, reinterpret_cast<sptr_t>(m_currentLexer));
	#else
	m_editor->send(sciMessage(SCI_SETILEXER), 0, 0);
	m_editor->sends(sciMessage(kSciSetLexerLanguage), 0, lexerName.constData());
	#endif

	m_editor->send(sciMessage(SCI_SETPROPERTY),
		reinterpret_cast<uptr_t>("fold"),
		m_codeFoldingEnabled ? reinterpret_cast<sptr_t>("1") : reinterpret_cast<sptr_t>("0"));
	m_editor->send(sciMessage(SCI_SETPROPERTY),
		reinterpret_cast<uptr_t>("fold.compact"),
		reinterpret_cast<sptr_t>("1"));
	configureCodeFolding(m_codeFoldingEnabled);

	m_currentLexerKey = lexerKey;
    m_currentLanguageName = displayName;
	setKeywordsForLexer(displayName);
	applyThemeColors(m_darkTheme);

	updateIdleStyling();
	// Lexer replacement invalidates styling. Paint the visible range first;
	// SC_IDLESTYLING_ALL completes the rest without a synchronous full pass.
	m_editor->send(sciMessage(SCI_STARTSTYLING), 0);
	m_editor->update();
	const bool applied = m_editor->send(sciMessage(SCI_GETLEXER)) != SCLEX_NULL;
	writeLexerTrace(displayName, lexerKey, applied);
	return applied;
}

void ScintillaQtDirectBackend::updateIdleStyling()
{
	// Without a lexer nothing advances the styled end, so idle styling would ask again on every idle turn and
	// keep one CPU core busy after an edit.
	if (m_editor)
		m_editor->send(sciMessage(SCI_SETIDLESTYLING), HasSyntaxStyles() ? SC_IDLESTYLING_ALL : SC_IDLESTYLING_NONE);
}

void ScintillaQtDirectBackend::configureCodeFolding(bool enabled)
{
	if (!m_editor)
		return;

	m_editor->send(sciMessage(SCI_SETMARGINTYPEN), 1, SC_MARGIN_SYMBOL);
	m_editor->send(sciMessage(SCI_SETMARGINMASKN), 1, SC_MASK_FOLDERS);
	m_editor->send(sciMessage(SCI_SETMARGINSENSITIVEN), 1, enabled ? 1 : 0);
	m_editor->send(sciMessage(SCI_SETMARGINWIDTHN), 1, enabled ? 16 : 0);
	m_editor->send(sciMessage(SCI_SETFOLDFLAGS), SC_FOLDFLAG_LINEAFTER_CONTRACTED);

	m_editor->send(sciMessage(SCI_MARKERDEFINE), SC_MARKNUM_FOLDEROPEN, SC_MARK_BOXMINUS);
	m_editor->send(sciMessage(SCI_MARKERDEFINE), SC_MARKNUM_FOLDER, SC_MARK_BOXPLUS);
	m_editor->send(sciMessage(SCI_MARKERDEFINE), SC_MARKNUM_FOLDERSUB, SC_MARK_VLINE);
	m_editor->send(sciMessage(SCI_MARKERDEFINE), SC_MARKNUM_FOLDERTAIL, SC_MARK_LCORNER);
	m_editor->send(sciMessage(SCI_MARKERDEFINE), SC_MARKNUM_FOLDEREND, SC_MARK_BOXPLUSCONNECTED);
	m_editor->send(sciMessage(SCI_MARKERDEFINE), SC_MARKNUM_FOLDEROPENMID, SC_MARK_BOXMINUSCONNECTED);
	m_editor->send(sciMessage(SCI_MARKERDEFINE), SC_MARKNUM_FOLDERMIDTAIL, SC_MARK_TCORNER);

	const auto markerFore = static_cast<sptr_t>(0xFFFFFF);
	const auto markerBack = static_cast<sptr_t>(0x808080);
	for (int marker = SC_MARKNUM_FOLDEREND; marker <= SC_MARKNUM_FOLDEROPEN; ++marker) {
		m_editor->send(sciMessage(SCI_MARKERSETFORE), marker, markerFore);
		m_editor->send(sciMessage(SCI_MARKERSETBACK), marker, markerBack);
	}
}

void ScintillaQtDirectBackend::updateLineNumberMargin(int minimumDigits)
{
	if (!m_editor)
		return;

	if (minimumDigits <= 0) {
		m_editor->send(sciMessage(SCI_SETMARGINWIDTHN), 0, 0);
		return;
	}

    const auto Base = property("remoteLine");
    if (Base.isValid()) {
        const auto Largest = QLocale().toString(qMax(0LL, Base.toLongLong()) + lineCount()).toUtf8();
        const auto Width = Send(SCI_TEXTWIDTH, STYLE_LINENUMBER, reinterpret_cast<qintptr>(Largest.constData()));
        Send(SCI_SETMARGINWIDTHN, 0, Width + 12);
        return;
    }
	const int digits = qMax(minimumDigits, QString::number(qMax(1, lineCount())).size());
	const QFontMetrics metrics(m_editorFont.resolve(m_editor->font()));
	const int width = metrics.horizontalAdvance(QString(digits, QLatin1Char('9'))) + 12;
	m_editor->send(sciMessage(SCI_SETMARGINWIDTHN), 0, width);
}

void ScintillaQtDirectBackend::configureBraceHighlightIndicators()
{
	if (!m_editor)
		return;

	auto colourToSci = [](const QColor& color) -> sptr_t {
		return static_cast<sptr_t>(color.red() | (color.green() << 8) | (color.blue() << 16));
	};

	Q_UNUSED(m_darkTheme);
	const QColor matchColor = ThemeManager::instance().color(QStringLiteral("text.braceMatch"));
	const QColor badColor = ThemeManager::instance().color(QStringLiteral("text.braceMismatch"));

	// 괄호 매칭은 글자를 덮지 않도록 채움 없는 outline indicator로 표시한다.
	m_editor->send(sciMessage(SCI_INDICSETSTYLE), kBraceHighlightIndicatorId, INDIC_STRAIGHTBOX);
	m_editor->send(sciMessage(SCI_INDICSETFORE), kBraceHighlightIndicatorId, colourToSci(matchColor));
	m_editor->send(sciMessage(SCI_INDICSETALPHA), kBraceHighlightIndicatorId, 0);
	m_editor->send(sciMessage(SCI_INDICSETOUTLINEALPHA), kBraceHighlightIndicatorId, qMax(matchColor.alpha(), 220));

	m_editor->send(sciMessage(SCI_INDICSETSTYLE), kBraceBadLightIndicatorId, INDIC_SQUIGGLE);
	m_editor->send(sciMessage(SCI_INDICSETFORE), kBraceBadLightIndicatorId, colourToSci(badColor));
	m_editor->send(sciMessage(SCI_INDICSETALPHA), kBraceBadLightIndicatorId, badColor.alpha());
	m_editor->send(sciMessage(SCI_INDICSETOUTLINEALPHA), kBraceBadLightIndicatorId, badColor.alpha());

	m_editor->send(sciMessage(SCI_BRACEHIGHLIGHTINDICATOR), 1, kBraceHighlightIndicatorId);
	m_editor->send(sciMessage(SCI_BRACEBADLIGHTINDICATOR), 1, kBraceBadLightIndicatorId);
}

void ScintillaQtDirectBackend::syncLineCountState(bool emitSignal)
{
	if (!m_editor)
		return;

	const int currentLineCount = qMax(1, lineCount());
	const bool lineCountChanged = currentLineCount != m_lastKnownLineCount;
	m_lastKnownLineCount = currentLineCount;
	updateLineNumberMargin(m_lineNumberMarginDigits);
	if (emitSignal && lineCountChanged)
		emit linesChanged();
}

void ScintillaQtDirectBackend::emitCursorAndSelectionState()
{
    hc::startup::Span InputTrace("input.detail.emitCursorAndSelectionState");
	if (!m_editor)
		return;

	const sptr_t position = m_editor->send(sciMessage(SCI_GETCURRENTPOS));
	int line = 0;
	int column = 0;
	positionToLineIndex(m_editor, position, line, column);
	emit cursorPositionChanged(line, column);
	emit selectionChanged();
}

qintptr ScintillaQtDirectBackend::matchingBrace(qintptr Position) const
{
	constexpr qint64 Window = 64 * 1024;
	const char Open = static_cast<char>(Send(SCI_GETCHARAT, Position));
	const auto Style = Send(SCI_GETSTYLEAT, Position);
	static constexpr std::string_view Pairs = "()[]{}<>";
	const auto Kind = Pairs.find(Open);
	if (Kind == std::string_view::npos)
		return kInvalidPosition;
	const char Close = Pairs[Kind ^ 1];
	const bool Forward = Kind % 2 == 0;
	const qint64 Length = documentLength(), Limit = hc::text::Scale::Current().brace_;
	const qint64 Styled = Send(SCI_GETENDSTYLED);
	int Depth = 1;
	for (qint64 At = Forward ? Position + 1 : Position, Seen = 0; Forward ? At < Length : At > 0; Seen += Window) {
		if (Seen >= Limit)
			return kBraceTooFar;
		const qint64 Start = Forward ? At : qMax<qint64>(0, At - Window), End = Forward ? qMin(Length, At + Window) : At;
		const auto Text = textRangeUtf8(Start, End);
		for (qsizetype Step = 0; Step < Text.size(); ++Step) {
			const auto Index = Forward ? Step : Text.size() - 1 - Step;
			if (Text[Index] != Open && Text[Index] != Close)
				continue;
			// As in Document::BraceMatch: braces in strings and comments pair among themselves.
			if (Start + Index < Styled && Send(SCI_GETSTYLEAT, Start + Index) != Style)
				continue;
			Depth += Text[Index] == Open ? 1 : -1;
			if (Depth == 0)
				return Start + Index;
		}
		At = Forward ? End : Start;
	}
	return kInvalidPosition;
}

void ScintillaQtDirectBackend::updateBraceHighlight()
{
	if (!m_editor)
		return;

	if (!m_braceMatchingEnabled) {
		m_editor->send(sciMessage(SCI_BRACEHIGHLIGHT), kInvalidPosition, kInvalidPosition);
		m_editor->send(sciMessage(SCI_BRACEBADLIGHT), kInvalidPosition);
		return;
	}

	const sptr_t currentPos = m_editor->send(sciMessage(SCI_GETCURRENTPOS));
	sptr_t bracePos = currentPos;
	sptr_t braceChar = m_editor->send(sciMessage(SCI_GETCHARAT), bracePos);
	if (!isBraceCharacter(braceChar) && currentPos > 0) {
		bracePos = currentPos - 1;
		braceChar = m_editor->send(sciMessage(SCI_GETCHARAT), bracePos);
	}

	if (!isBraceCharacter(braceChar)) {
		m_editor->send(sciMessage(SCI_BRACEHIGHLIGHT), kInvalidPosition, kInvalidPosition);
		m_editor->send(sciMessage(SCI_BRACEBADLIGHT), kInvalidPosition);
		return;
	}

	const bool Bounded = documentLength() > hc::text::Scale::Current().brace_;
	sptr_t matchPos = Bounded ? matchingBrace(bracePos) : m_editor->send(sciMessage(SCI_BRACEMATCH), bracePos, 0);
	if (matchPos == kBraceTooFar) {
		m_editor->send(sciMessage(SCI_BRACEHIGHLIGHT), kInvalidPosition, kInvalidPosition);
		m_editor->send(sciMessage(SCI_BRACEBADLIGHT), kInvalidPosition);
		return;
	}
	if (matchPos == kInvalidPosition && !Bounded)
		matchPos = m_editor->send(sciMessage(SCI_BRACEMATCHNEXT), bracePos, currentPos);
	if (matchPos == kInvalidPosition) {
		m_editor->send(sciMessage(SCI_BRACEHIGHLIGHT), kInvalidPosition, kInvalidPosition);
		m_editor->send(sciMessage(SCI_BRACEBADLIGHT), bracePos);
		return;
	}

	m_editor->send(sciMessage(SCI_BRACEBADLIGHT), kInvalidPosition);
	m_editor->send(sciMessage(SCI_BRACEHIGHLIGHT), bracePos, matchPos);
}

void ScintillaQtDirectBackend::clearLexer()
{
	// The container lexer is not an ILexer; left alone it would keep computing reST fold levels for another language.
	if (m_containerFoldTimer)
		m_containerFoldTimer->stop();
	if (m_rstLexer) {
		m_rstLexer.reset();
		m_currentLexerKey.clear();
		m_currentLanguageName.clear();
	}
	m_foldSource = FoldSource::Lexer;
	m_foldLevelCache.clear();

	if (!m_currentLexer)
		return;

	// SCI_SETILEXER에 넘긴 lexer의 수명은 Scintilla가 관리한다.
	// 백엔드는 편집기가 살아 있는 동안에만 분리 요청을 보내고,
	// 편집기가 먼저 파괴된 경우에는 포인터만 무효화한다.
	if (m_editor)
		m_editor->send(sciMessage(SCI_SETILEXER), 0, 0);
	m_currentLexer = nullptr;
	m_currentLexerKey.clear();
    m_currentLanguageName.clear();
}

void ScintillaQtDirectBackend::applyThemeColors(bool dark)
{
	if (!m_editor)
		return;

	Q_UNUSED(dark);
	auto colourToSci = [](const QColor& color) -> sptr_t {
		return static_cast<sptr_t>(color.red() | (color.green() << 8) | (color.blue() << 16));
	};

	auto& theme = ThemeManager::instance();
	const QColor bg = theme.color(QStringLiteral("text.background"));
	const QColor fg = theme.color(QStringLiteral("text.foreground"));
	const QColor marginBg = theme.color(QStringLiteral("text.marginBackground"));
	const QColor marginFg = theme.color(QStringLiteral("text.marginForeground"));
	const QColor selection = theme.color(QStringLiteral("text.selection"));
	const QColor selectionForeground = theme.color(QStringLiteral("text.selectionForeground"));
	const QColor caret = theme.color(QStringLiteral("text.caret"));
	const QColor foldMarker = theme.color(QStringLiteral("text.foldMarker"));
	const QColor indentGuide = theme.color(QStringLiteral("text.indentGuide"));

	m_editor->send(sciMessage(SCI_STYLESETFORE), STYLE_DEFAULT, colourToSci(fg));
	m_editor->send(sciMessage(SCI_STYLESETBACK), STYLE_DEFAULT, colourToSci(bg));
	// Let Scintilla verify real advances before using its ASCII arithmetic path.
    // This is a probe, not a font-family assumption; proportional fonts and
    // ligatures that fail the probe retain exact Qt shaping and run caching.
    m_editor->send(sciMessage(SCI_STYLESETCHECKMONOSPACED), STYLE_DEFAULT, 1);
    m_editor->send(sciMessage(SCI_STYLECLEARALL));
	m_editor->send(sciMessage(SCI_STYLESETFORE), STYLE_INDENTGUIDE, colourToSci(indentGuide));
	m_editor->send(sciMessage(SCI_STYLESETBACK), STYLE_INDENTGUIDE, colourToSci(bg));

	m_editor->send(sciMessage(SCI_STYLESETFORE), STYLE_LINENUMBER, colourToSci(marginFg));
	m_editor->send(sciMessage(SCI_STYLESETBACK), STYLE_LINENUMBER, colourToSci(marginBg));

    static_cast<CurrentLineEditBase*>(m_editor.data())->SetCaretTheme(caret, bg);
	currentLineColors_ = {theme.color(QStringLiteral("text.currentLineFrame")),
		theme.color(QStringLiteral("text.currentLineGutter")),
		theme.color(QStringLiteral("text.currentLineNumber")),
		theme.color(QStringLiteral("text.currentLineFrameInactive")),
		theme.color(QStringLiteral("text.currentLineGutterInactive")),
        theme.color(QStringLiteral("text.currentLineNumberInactive")),
        fm::style::ThemeManager::instance().colors()[fm::style::Token::Alt],
        theme.color(QStringLiteral("text.braceMatch"))};
    updateCurrentLineStyle();

	// SCI_SETSELALPHA also switches the layer to OVER_TEXT, which hides text
	// with opaque theme colors. Element RGBA colors leave the layer unchanged.
	const auto selectionRgba = colourToSci(selection) | (static_cast<sptr_t>(selection.alpha()) << 24);
	const auto foregroundRgba = colourToSci(selectionForeground) | (static_cast<sptr_t>(255) << 24);
	for (int element : {SC_ELEMENT_SELECTION_BACK, SC_ELEMENT_SELECTION_ADDITIONAL_BACK,
		SC_ELEMENT_SELECTION_SECONDARY_BACK, SC_ELEMENT_SELECTION_INACTIVE_BACK,
		SC_ELEMENT_SELECTION_INACTIVE_ADDITIONAL_BACK})
		m_editor->send(sciMessage(SCI_SETELEMENTCOLOUR), element, selectionRgba);
	for (int element : {SC_ELEMENT_SELECTION_TEXT, SC_ELEMENT_SELECTION_ADDITIONAL_TEXT,
		SC_ELEMENT_SELECTION_SECONDARY_TEXT, SC_ELEMENT_SELECTION_INACTIVE_TEXT,
		SC_ELEMENT_SELECTION_INACTIVE_ADDITIONAL_TEXT})
		m_editor->send(sciMessage(SCI_SETELEMENTCOLOUR), element, foregroundRgba);
	m_editor->send(sciMessage(SCI_SETSELECTIONLAYER), SC_LAYER_UNDER_TEXT);

	m_editor->send(sciMessage(SCI_SETFOLDMARGINCOLOUR), 1, colourToSci(bg));
	m_editor->send(sciMessage(SCI_SETFOLDMARGINHICOLOUR), 1, colourToSci(bg));
	for (int marker = SC_MARKNUM_FOLDEREND; marker <= SC_MARKNUM_FOLDEROPEN; ++marker) {
		m_editor->send(sciMessage(SCI_MARKERSETFORE), marker, colourToSci(bg));
		m_editor->send(sciMessage(SCI_MARKERSETBACK), marker, colourToSci(foldMarker));
	}

	// 현재 언어의 구문 강조 색상 적용
	m_darkTheme = ThemeManager::instance().currentTheme() == ThemeManager::Dark;
	configureBraceHighlightIndicators();
	applySyntaxStyles(m_darkTheme);
	m_editor->update();
}

void ScintillaQtDirectBackend::applySyntaxStyles(bool dark)
{
	if (!m_editor || m_currentLexerKey.isEmpty())
		return;

	// reST does not use Lexilla style numbers.
	if (m_currentLexerKey == QStringLiteral("rst-container")) {
		applyRstSyntaxStyles();
		return;
	}

	auto colourToSci = [](unsigned int r, unsigned int g, unsigned int b) -> sptr_t {
		return static_cast<sptr_t>(r | (g << 8) | (b << 16));
	};

	// C/C++ 계열 렉서 (cpp, javascript, java, cs 등이 모두 cpp lexer를 사용)
	if (m_currentLexerKey == QStringLiteral("cpp")) {
		if (dark) {
			// VS Code Dark+ 기반 색상
			m_editor->send(sciMessage(SCI_STYLESETFORE), 1,  colourToSci(0x6A, 0x99, 0x55)); // comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 2,  colourToSci(0x6A, 0x99, 0x55)); // comment line
			m_editor->send(sciMessage(SCI_STYLESETFORE), 3,  colourToSci(0x6A, 0x99, 0x55)); // comment doc
			m_editor->send(sciMessage(SCI_STYLESETFORE), 15, colourToSci(0x6A, 0x99, 0x55)); // comment line doc
			m_editor->send(sciMessage(SCI_STYLESETFORE), 4,  colourToSci(0xB5, 0xCE, 0xA8)); // number
			m_editor->send(sciMessage(SCI_STYLESETFORE), 5,  colourToSci(0x56, 0x9C, 0xD6)); // keyword
			m_editor->send(sciMessage(SCI_STYLESETBOLD), 5,  1);
			m_editor->send(sciMessage(SCI_STYLESETFORE), 16, colourToSci(0x4E, 0xC9, 0xB0)); // keyword2 (types)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 6,  colourToSci(0xCE, 0x91, 0x78)); // string
			m_editor->send(sciMessage(SCI_STYLESETFORE), 7,  colourToSci(0xCE, 0x91, 0x78)); // character
			m_editor->send(sciMessage(SCI_STYLESETFORE), 9,  colourToSci(0xC5, 0x86, 0xC0)); // preprocessor
			m_editor->send(sciMessage(SCI_STYLESETFORE), 10, colourToSci(0xD4, 0xD4, 0xD4)); // operator
			m_editor->send(sciMessage(SCI_STYLESETFORE), 11, colourToSci(0x9C, 0xDC, 0xFE)); // identifier
			m_editor->send(sciMessage(SCI_STYLESETFORE), 19, colourToSci(0x4E, 0xC9, 0xB0)); // globalclass
		} else {
			// VS Code Light+ 기반 색상
			m_editor->send(sciMessage(SCI_STYLESETFORE), 1,  colourToSci(0x00, 0x80, 0x00)); // comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 2,  colourToSci(0x00, 0x80, 0x00)); // comment line
			m_editor->send(sciMessage(SCI_STYLESETFORE), 3,  colourToSci(0x00, 0x80, 0x00)); // comment doc
			m_editor->send(sciMessage(SCI_STYLESETFORE), 15, colourToSci(0x00, 0x80, 0x00)); // comment line doc
			m_editor->send(sciMessage(SCI_STYLESETFORE), 4,  colourToSci(0x09, 0x86, 0x58)); // number
			m_editor->send(sciMessage(SCI_STYLESETFORE), 5,  colourToSci(0x00, 0x00, 0xFF)); // keyword
			m_editor->send(sciMessage(SCI_STYLESETBOLD), 5,  1);
			m_editor->send(sciMessage(SCI_STYLESETFORE), 16, colourToSci(0x26, 0x7F, 0x99)); // keyword2 (types)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 6,  colourToSci(0xA3, 0x15, 0x15)); // string
			m_editor->send(sciMessage(SCI_STYLESETFORE), 7,  colourToSci(0xA3, 0x15, 0x15)); // character
			m_editor->send(sciMessage(SCI_STYLESETFORE), 9,  colourToSci(0xAF, 0x00, 0xDB)); // preprocessor
			m_editor->send(sciMessage(SCI_STYLESETFORE), 10, colourToSci(0x1e, 0x1e, 0x1e)); // operator
			m_editor->send(sciMessage(SCI_STYLESETFORE), 11, colourToSci(0x1e, 0x1e, 0x1e)); // identifier
			m_editor->send(sciMessage(SCI_STYLESETFORE), 19, colourToSci(0x26, 0x7F, 0x99)); // globalclass
		}
	}
	// Python 렉서
	else if (m_currentLexerKey == QStringLiteral("python")) {
		if (dark) {
			m_editor->send(sciMessage(SCI_STYLESETFORE), 1,  colourToSci(0x6A, 0x99, 0x55)); // comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 12, colourToSci(0x6A, 0x99, 0x55)); // comment block
			m_editor->send(sciMessage(SCI_STYLESETFORE), 2,  colourToSci(0xB5, 0xCE, 0xA8)); // number
			m_editor->send(sciMessage(SCI_STYLESETFORE), 3,  colourToSci(0xCE, 0x91, 0x78)); // string
			m_editor->send(sciMessage(SCI_STYLESETFORE), 4,  colourToSci(0xCE, 0x91, 0x78)); // character
			m_editor->send(sciMessage(SCI_STYLESETFORE), 6,  colourToSci(0xCE, 0x91, 0x78)); // triple
			m_editor->send(sciMessage(SCI_STYLESETFORE), 7,  colourToSci(0xCE, 0x91, 0x78)); // triple double
			m_editor->send(sciMessage(SCI_STYLESETFORE), 5,  colourToSci(0x56, 0x9C, 0xD6)); // keyword
			m_editor->send(sciMessage(SCI_STYLESETBOLD), 5,  1);
			m_editor->send(sciMessage(SCI_STYLESETFORE), 14, colourToSci(0x4E, 0xC9, 0xB0)); // keyword2 (builtins)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 8,  colourToSci(0x4E, 0xC9, 0xB0)); // classname
			m_editor->send(sciMessage(SCI_STYLESETFORE), 9,  colourToSci(0xDC, 0xDC, 0xAA)); // defname
			m_editor->send(sciMessage(SCI_STYLESETFORE), 10, colourToSci(0xD4, 0xD4, 0xD4)); // operator
			m_editor->send(sciMessage(SCI_STYLESETFORE), 15, colourToSci(0xD7, 0xBA, 0x7D)); // decorator
		} else {
			m_editor->send(sciMessage(SCI_STYLESETFORE), 1,  colourToSci(0x00, 0x80, 0x00)); // comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 12, colourToSci(0x00, 0x80, 0x00)); // comment block
			m_editor->send(sciMessage(SCI_STYLESETFORE), 2,  colourToSci(0x09, 0x86, 0x58)); // number
			m_editor->send(sciMessage(SCI_STYLESETFORE), 3,  colourToSci(0xA3, 0x15, 0x15)); // string
			m_editor->send(sciMessage(SCI_STYLESETFORE), 4,  colourToSci(0xA3, 0x15, 0x15)); // character
			m_editor->send(sciMessage(SCI_STYLESETFORE), 6,  colourToSci(0xA3, 0x15, 0x15)); // triple
			m_editor->send(sciMessage(SCI_STYLESETFORE), 7,  colourToSci(0xA3, 0x15, 0x15)); // triple double
			m_editor->send(sciMessage(SCI_STYLESETFORE), 5,  colourToSci(0x00, 0x00, 0xFF)); // keyword
			m_editor->send(sciMessage(SCI_STYLESETBOLD), 5,  1);
			m_editor->send(sciMessage(SCI_STYLESETFORE), 14, colourToSci(0x26, 0x7F, 0x99)); // keyword2 (builtins)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 8,  colourToSci(0x26, 0x7F, 0x99)); // classname
			m_editor->send(sciMessage(SCI_STYLESETFORE), 9,  colourToSci(0x79, 0x5E, 0x26)); // defname
			m_editor->send(sciMessage(SCI_STYLESETFORE), 10, colourToSci(0x1e, 0x1e, 0x1e)); // operator
			m_editor->send(sciMessage(SCI_STYLESETFORE), 15, colourToSci(0xAF, 0x00, 0xDB)); // decorator
		}
	}
	// JSON 렉서
	else if (m_currentLexerKey == QStringLiteral("json")) {
		if (dark) {
			m_editor->send(sciMessage(SCI_STYLESETFORE), 1,  colourToSci(0x6A, 0x99, 0x55)); // line comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 2,  colourToSci(0x6A, 0x99, 0x55)); // block comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 3,  colourToSci(0xB5, 0xCE, 0xA8)); // number
			m_editor->send(sciMessage(SCI_STYLESETFORE), 4,  colourToSci(0xCE, 0x91, 0x78)); // string
			m_editor->send(sciMessage(SCI_STYLESETFORE), 6,  colourToSci(0x9C, 0xDC, 0xFE)); // propertyname
			m_editor->send(sciMessage(SCI_STYLESETFORE), 5,  colourToSci(0xCE, 0x91, 0x78)); // stringeol
			m_editor->send(sciMessage(SCI_STYLESETFORE), 7,  colourToSci(0xD4, 0xD4, 0xD4)); // operator
			m_editor->send(sciMessage(SCI_STYLESETFORE), 8,  colourToSci(0x56, 0x9C, 0xD6)); // keyword (true/false/null)
			m_editor->send(sciMessage(SCI_STYLESETBOLD), 8,  1);
		} else {
			m_editor->send(sciMessage(SCI_STYLESETFORE), 1,  colourToSci(0x00, 0x80, 0x00)); // line comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 2,  colourToSci(0x00, 0x80, 0x00)); // block comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 3,  colourToSci(0x09, 0x86, 0x58)); // number
			m_editor->send(sciMessage(SCI_STYLESETFORE), 4,  colourToSci(0xA3, 0x15, 0x15)); // string
			m_editor->send(sciMessage(SCI_STYLESETFORE), 6,  colourToSci(0x00, 0x16, 0x80)); // propertyname
			m_editor->send(sciMessage(SCI_STYLESETFORE), 5,  colourToSci(0xA3, 0x15, 0x15)); // stringeol
			m_editor->send(sciMessage(SCI_STYLESETFORE), 7,  colourToSci(0x1e, 0x1e, 0x1e)); // operator
			m_editor->send(sciMessage(SCI_STYLESETFORE), 8,  colourToSci(0x00, 0x00, 0xFF)); // keyword
			m_editor->send(sciMessage(SCI_STYLESETBOLD), 8,  1);
		}
	}
	// XML/HTML 렉서
	else if (m_currentLexerKey == QStringLiteral("xml") || m_currentLexerKey == QStringLiteral("hypertext")) {
		if (dark) {
			m_editor->send(sciMessage(SCI_STYLESETFORE), 1,  colourToSci(0x56, 0x9C, 0xD6)); // tag
			m_editor->send(sciMessage(SCI_STYLESETFORE), 3,  colourToSci(0x9C, 0xDC, 0xFE)); // attribute
			m_editor->send(sciMessage(SCI_STYLESETFORE), 6,  colourToSci(0xCE, 0x91, 0x78)); // string (attr value)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 7,  colourToSci(0xCE, 0x91, 0x78)); // string (attr value)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 9,  colourToSci(0x6A, 0x99, 0x55)); // comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 17, colourToSci(0xD4, 0xD4, 0xD4)); // CDATA
		} else {
			m_editor->send(sciMessage(SCI_STYLESETFORE), 1,  colourToSci(0x80, 0x00, 0x00)); // tag
			m_editor->send(sciMessage(SCI_STYLESETFORE), 3,  colourToSci(0xFF, 0x00, 0x00)); // attribute
			m_editor->send(sciMessage(SCI_STYLESETFORE), 6,  colourToSci(0x00, 0x00, 0xFF)); // string (attr value)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 7,  colourToSci(0x00, 0x00, 0xFF)); // string (attr value)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 9,  colourToSci(0x00, 0x80, 0x00)); // comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 17, colourToSci(0x1e, 0x1e, 0x1e)); // CDATA
		}
	}
	// CSS 렉서
	else if (m_currentLexerKey == QStringLiteral("css")) {
		if (dark) {
			m_editor->send(sciMessage(SCI_STYLESETFORE), 1,  colourToSci(0xD7, 0xBA, 0x7D)); // tag
			m_editor->send(sciMessage(SCI_STYLESETFORE), 2,  colourToSci(0x9C, 0xDC, 0xFE)); // class
			m_editor->send(sciMessage(SCI_STYLESETFORE), 5,  colourToSci(0x56, 0x9C, 0xD6)); // pseudoclass
			m_editor->send(sciMessage(SCI_STYLESETFORE), 8,  colourToSci(0x9C, 0xDC, 0xFE)); // property (attribute)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 13, colourToSci(0xCE, 0x91, 0x78)); // value (string)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 14, colourToSci(0xB5, 0xCE, 0xA8)); // value (number)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 9,  colourToSci(0x6A, 0x99, 0x55)); // comment
		} else {
			m_editor->send(sciMessage(SCI_STYLESETFORE), 1,  colourToSci(0x80, 0x00, 0x00)); // tag
			m_editor->send(sciMessage(SCI_STYLESETFORE), 2,  colourToSci(0x80, 0x00, 0x00)); // class
			m_editor->send(sciMessage(SCI_STYLESETFORE), 5,  colourToSci(0x80, 0x00, 0x00)); // pseudoclass
			m_editor->send(sciMessage(SCI_STYLESETFORE), 8,  colourToSci(0xFF, 0x00, 0x00)); // property
			m_editor->send(sciMessage(SCI_STYLESETFORE), 13, colourToSci(0x00, 0x00, 0xFF)); // value (string)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 14, colourToSci(0x09, 0x86, 0x58)); // value (number)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 9,  colourToSci(0x00, 0x80, 0x00)); // comment
		}
	}
	// Bash 렉서
	else if (m_currentLexerKey == QStringLiteral("bash")) {
		if (dark) {
			m_editor->send(sciMessage(SCI_STYLESETFORE), 2,  colourToSci(0x6A, 0x99, 0x55)); // comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 3,  colourToSci(0xB5, 0xCE, 0xA8)); // number
			m_editor->send(sciMessage(SCI_STYLESETFORE), 4,  colourToSci(0x56, 0x9C, 0xD6)); // keyword
			m_editor->send(sciMessage(SCI_STYLESETBOLD), 4,  1);
			m_editor->send(sciMessage(SCI_STYLESETFORE), 5,  colourToSci(0xCE, 0x91, 0x78)); // string (single)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 6,  colourToSci(0xCE, 0x91, 0x78)); // string (double)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 8,  colourToSci(0x9C, 0xDC, 0xFE)); // variable (scalar)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 7,  colourToSci(0xD4, 0xD4, 0xD4)); // operator
		} else {
			m_editor->send(sciMessage(SCI_STYLESETFORE), 2,  colourToSci(0x00, 0x80, 0x00)); // comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 3,  colourToSci(0x09, 0x86, 0x58)); // number
			m_editor->send(sciMessage(SCI_STYLESETFORE), 4,  colourToSci(0x00, 0x00, 0xFF)); // keyword
			m_editor->send(sciMessage(SCI_STYLESETBOLD), 4,  1);
			m_editor->send(sciMessage(SCI_STYLESETFORE), 5,  colourToSci(0xA3, 0x15, 0x15)); // string (single)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 6,  colourToSci(0xA3, 0x15, 0x15)); // string (double)
			m_editor->send(sciMessage(SCI_STYLESETFORE), 8,  colourToSci(0x00, 0x16, 0x80)); // variable
			m_editor->send(sciMessage(SCI_STYLESETFORE), 7,  colourToSci(0x1e, 0x1e, 0x1e)); // operator
		}
	}
	// SQL 렉서
	else if (m_currentLexerKey == QStringLiteral("sql")) {
		if (dark) {
			m_editor->send(sciMessage(SCI_STYLESETFORE), 1,  colourToSci(0x6A, 0x99, 0x55)); // comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 2,  colourToSci(0x6A, 0x99, 0x55)); // comment line
			m_editor->send(sciMessage(SCI_STYLESETFORE), 3,  colourToSci(0x6A, 0x99, 0x55)); // comment doc
			m_editor->send(sciMessage(SCI_STYLESETFORE), 4,  colourToSci(0xB5, 0xCE, 0xA8)); // number
			m_editor->send(sciMessage(SCI_STYLESETFORE), 5,  colourToSci(0x56, 0x9C, 0xD6)); // keyword
			m_editor->send(sciMessage(SCI_STYLESETBOLD), 5,  1);
			m_editor->send(sciMessage(SCI_STYLESETFORE), 6,  colourToSci(0xCE, 0x91, 0x78)); // string
			m_editor->send(sciMessage(SCI_STYLESETFORE), 7,  colourToSci(0xCE, 0x91, 0x78)); // character
			m_editor->send(sciMessage(SCI_STYLESETFORE), 10, colourToSci(0xD4, 0xD4, 0xD4)); // operator
		} else {
			m_editor->send(sciMessage(SCI_STYLESETFORE), 1,  colourToSci(0x00, 0x80, 0x00)); // comment
			m_editor->send(sciMessage(SCI_STYLESETFORE), 2,  colourToSci(0x00, 0x80, 0x00)); // comment line
			m_editor->send(sciMessage(SCI_STYLESETFORE), 3,  colourToSci(0x00, 0x80, 0x00)); // comment doc
			m_editor->send(sciMessage(SCI_STYLESETFORE), 4,  colourToSci(0x09, 0x86, 0x58)); // number
			m_editor->send(sciMessage(SCI_STYLESETFORE), 5,  colourToSci(0x00, 0x00, 0xFF)); // keyword
			m_editor->send(sciMessage(SCI_STYLESETBOLD), 5,  1);
			m_editor->send(sciMessage(SCI_STYLESETFORE), 6,  colourToSci(0xA3, 0x15, 0x15)); // string
			m_editor->send(sciMessage(SCI_STYLESETFORE), 7,  colourToSci(0xA3, 0x15, 0x15)); // character
			m_editor->send(sciMessage(SCI_STYLESETFORE), 10, colourToSci(0x1e, 0x1e, 0x1e)); // operator
		}
	}

	// 사용자 테마 토큰을 최종 override로 적용한다. 기본값은 Monokai 팔레트다.
	auto colorKeyForToken = [this](const QString& genericKey) {
		const QString prefix = QStringLiteral("text.lexer.");
		if (!genericKey.startsWith(prefix))
			return genericKey;

		const QString token = genericKey.mid(prefix.size());
        if (const auto* Profile = TextLexerRegistry::instance().profileForDisplayName(m_currentLanguageName)) {
            const auto Specific = QStringLiteral("text.lexer.%1.%2").arg(Profile->languageId, token);
            if (ThemeManager::instance().hasColorOverride(Specific)) return Specific;
        }
		const QString lexerSpecific = QStringLiteral("text.lexer.%1.%2").arg(m_currentLexerKey, token);
		if (ThemeManager::instance().hasColorOverride(lexerSpecific))
			return lexerSpecific;

		if (m_currentLexerKey == QStringLiteral("hypertext")) {
			const QString xmlSpecific = QStringLiteral("text.lexer.xml.%1").arg(token);
			if (ThemeManager::instance().hasColorOverride(xmlSpecific))
				return xmlSpecific;
		}

		return genericKey;
	};
	auto themeColor = [&colorKeyForToken](const QString& key) -> sptr_t {
		const QColor color = ThemeManager::instance().color(colorKeyForToken(key));
		return static_cast<sptr_t>(color.red() | (color.green() << 8) | (color.blue() << 16));
	};
	auto setStyleFore = [this, &themeColor](int style, const QString& key) {
		m_editor->send(sciMessage(SCI_STYLESETFORE), style, themeColor(key));
	};

    // Legacy function lexers do not expose style tags. The registry contains
    // their semantic roles from LexicalStyles.iface; live metadata also covers
    // lexers added by a later Lexilla build.
    const auto* Profile = TextLexerRegistry::instance().profileForDisplayName(m_currentLanguageName);
    auto SetToken = [this, Profile, &setStyleFore](int Style, const QString& Token) {
        if (Token.isEmpty()) return;
        auto Key = QStringLiteral("text.lexer.%1").arg(Token);
        if (Profile) {
            const auto Specific = QStringLiteral("text.lexer.%1.%2").arg(Profile->languageId, Token);
            if (ThemeManager::instance().hasColorOverride(Specific)) Key = Specific;
        }
        setStyleFore(Style, Key);
    };
    if (m_currentLexer) for (int Style = 0; Style < m_currentLexer->NamedStyles(); ++Style) {
        const auto Tags = QString::fromLatin1(m_currentLexer->TagsOfStyle(Style)).split(' ', Qt::SkipEmptyParts);
        QString Token;
        if (Tags.contains("comment")) Token = "comment";
        else if (Tags.contains("string") || Tags.contains("character")) Token = "string";
        else if (Tags.contains("numeric")) Token = "number";
        else if (Tags.contains("preprocessor")) Token = "preprocessor";
        else if (Tags.contains("keyword")) Token = "keyword";
        else if (Tags.contains("operator")) Token = "operator";
        else if (Tags.contains("label")) Token = "function";
        else if (Tags.contains("identifier")) Token = "identifier";
        SetToken(Style, Token);
    }
    if (Profile) for (auto It = Profile->styles.begin(); It != Profile->styles.end(); ++It) SetToken(It.key(), It.value());

	if (m_currentLexerKey == QStringLiteral("cpp")) {
		for (int style : {1, 2, 3, 15}) setStyleFore(style, QStringLiteral("text.lexer.comment"));
		setStyleFore(4, QStringLiteral("text.lexer.number"));
		setStyleFore(5, QStringLiteral("text.lexer.keyword"));
		setStyleFore(16, QStringLiteral("text.lexer.type"));
		setStyleFore(6, QStringLiteral("text.lexer.string"));
		setStyleFore(7, QStringLiteral("text.lexer.string"));
		setStyleFore(9, QStringLiteral("text.lexer.preprocessor"));
		setStyleFore(10, QStringLiteral("text.lexer.operator"));
		setStyleFore(11, QStringLiteral("text.lexer.identifier"));
		setStyleFore(19, QStringLiteral("text.lexer.function"));
	} else if (m_currentLexerKey == QStringLiteral("python")) {
		for (int style : {1, 12}) setStyleFore(style, QStringLiteral("text.lexer.comment"));
		setStyleFore(2, QStringLiteral("text.lexer.number"));
		for (int style : {3, 4, 6, 7}) setStyleFore(style, QStringLiteral("text.lexer.string"));
		setStyleFore(5, QStringLiteral("text.lexer.keyword"));
		setStyleFore(14, QStringLiteral("text.lexer.type"));
		setStyleFore(8, QStringLiteral("text.lexer.function"));
		setStyleFore(9, QStringLiteral("text.lexer.function"));
		setStyleFore(10, QStringLiteral("text.lexer.operator"));
		setStyleFore(15, QStringLiteral("text.lexer.preprocessor"));
	} else if (m_currentLexerKey == QStringLiteral("json")) {
		for (int style : {1, 2}) setStyleFore(style, QStringLiteral("text.lexer.comment"));
		setStyleFore(3, QStringLiteral("text.lexer.number"));
		for (int style : {4, 5}) setStyleFore(style, QStringLiteral("text.lexer.string"));
		setStyleFore(6, QStringLiteral("text.lexer.function"));
		setStyleFore(7, QStringLiteral("text.lexer.operator"));
		setStyleFore(8, QStringLiteral("text.lexer.keyword"));
	} else if (m_currentLexerKey == QStringLiteral("xml") || m_currentLexerKey == QStringLiteral("hypertext")) {
		setStyleFore(1, QStringLiteral("text.lexer.keyword"));
		setStyleFore(3, QStringLiteral("text.lexer.preprocessor"));
		for (int style : {6, 7}) setStyleFore(style, QStringLiteral("text.lexer.string"));
		setStyleFore(9, QStringLiteral("text.lexer.comment"));
		setStyleFore(17, QStringLiteral("text.lexer.identifier"));
	} else if (m_currentLexerKey == QStringLiteral("markdown")) {
        for(int Style=6;Style<=11;++Style){setStyleFore(Style,QStringLiteral("text.lexer.keyword"));m_editor->send(sciMessage(SCI_STYLESETBOLD),Style,Style<9);}
        for(int Style:{2,3}){setStyleFore(Style,QStringLiteral("text.lexer.keyword"));m_editor->send(sciMessage(SCI_STYLESETBOLD),Style,1);}
        for(int Style:{4,5})m_editor->send(sciMessage(SCI_STYLESETITALIC),Style,1);
        for(int Style:{13,14,15,16,17})setStyleFore(Style,QStringLiteral("text.lexer.operator"));
        for(int Style:{19,20,21})setStyleFore(Style,QStringLiteral("text.lexer.string"));
        setStyleFore(18,QStringLiteral("text.lexer.keyword"));m_editor->send(sciMessage(SCI_STYLESETUNDERLINE),18,1);
    } else if (m_currentLexerKey == QStringLiteral("css")) {
		for (int style : {1, 2, 5}) setStyleFore(style, QStringLiteral("text.lexer.keyword"));
		setStyleFore(8, QStringLiteral("text.lexer.preprocessor"));
		setStyleFore(13, QStringLiteral("text.lexer.string"));
		setStyleFore(14, QStringLiteral("text.lexer.number"));
		setStyleFore(9, QStringLiteral("text.lexer.comment"));
	} else if (m_currentLexerKey == QStringLiteral("bash")) {
		setStyleFore(2, QStringLiteral("text.lexer.comment"));
		setStyleFore(3, QStringLiteral("text.lexer.number"));
		setStyleFore(4, QStringLiteral("text.lexer.keyword"));
		for (int style : {5, 6}) setStyleFore(style, QStringLiteral("text.lexer.string"));
		setStyleFore(8, QStringLiteral("text.lexer.variable"));
		setStyleFore(7, QStringLiteral("text.lexer.operator"));
	} else if (m_currentLexerKey == QStringLiteral("sql")) {
		for (int style : {1, 2, 3}) setStyleFore(style, QStringLiteral("text.lexer.comment"));
		setStyleFore(4, QStringLiteral("text.lexer.number"));
		setStyleFore(5, QStringLiteral("text.lexer.keyword"));
		for (int style : {6, 7}) setStyleFore(style, QStringLiteral("text.lexer.string"));
		setStyleFore(10, QStringLiteral("text.lexer.operator"));
	}
}

void ScintillaQtDirectBackend::setKeywordsForLexer(const QString& displayName)
{
	if (!m_editor)
		return;

    const auto* Profile = TextLexerRegistry::instance().profileForDisplayName(displayName);
    const auto lexerKey = Profile ? Profile->lexerKey : QString{};
    for (int Index = 0; Index < 9; ++Index) {
        const auto Words = Profile ? Profile->keywords.value(Index).toUtf8() : QByteArray{};
        m_editor->sends(sciMessage(SCI_SETKEYWORDS), Index, Words.constData());
    }
	// Preserve the shared modern C++/Python lists. Other cpp dialects use
    // their own keywords rather than inheriting the C++ reserved words.
	if (Profile && Profile->languageId == QStringLiteral("cpp")) {
		m_editor->send(sciMessage(SCI_SETKEYWORDS), 0,
			reinterpret_cast<sptr_t>(hc::lexer::cppKeywords));
		m_editor->send(sciMessage(SCI_SETKEYWORDS), 1,
			reinterpret_cast<sptr_t>(hc::lexer::cppTypes));
	}
	else if (lexerKey == QStringLiteral("python")) {
		m_editor->send(sciMessage(SCI_SETKEYWORDS), 0,
			reinterpret_cast<sptr_t>(hc::lexer::pythonKeywords));
		m_editor->send(sciMessage(SCI_SETKEYWORDS), 1,
			reinterpret_cast<sptr_t>(hc::lexer::pythonBuiltins));
	}
	else if (lexerKey == QStringLiteral("sql")) {
		static const char sqlKeywords[] =
			"select from where insert into values update set delete create table alter drop "
			"index view trigger procedure function begin end if else then case when null "
			"not and or in exists between like is join inner outer left right cross on "
			"as order by group having distinct count sum avg min max cast union all top "
			"limit offset declare varchar int integer char text float double date datetime "
			"primary key foreign references default constraint unique check grant revoke "
			"commit rollback transaction exec execute";

		m_editor->send(sciMessage(SCI_SETKEYWORDS), 0,
			reinterpret_cast<sptr_t>(sqlKeywords));
	}
	else if (lexerKey == QStringLiteral("bash")) {
		static const char bashKeywords[] =
			"if then else elif fi case esac for while until do done in function select "
			"time coproc break continue return exit shift export readonly declare local "
			"typeset unset eval exec source alias unalias trap set shopt "
			"echo printf read cd pwd ls cat grep find test true false";

		m_editor->send(sciMessage(SCI_SETKEYWORDS), 0,
			reinterpret_cast<sptr_t>(bashKeywords));
	}
}


qint64 ScintillaQtDirectBackend::CharacterCount() const
{
    if (!m_editor) return 0;
    if (characterCount_ < 0) characterCount_ = Send(SCI_COUNTCODEUNITS, 0, Send(SCI_GETLENGTH));
    return characterCount_;
}
qint64 ScintillaQtDirectBackend::SelectedCharacterCount() const
{
    return m_editor ? Send(SCI_COUNTCODEUNITS, Send(SCI_GETSELECTIONSTART), Send(SCI_GETSELECTIONEND)) : 0;
}
QString ScintillaQtDirectBackend::WordAtCaret() const
{
    if (!m_editor) return {};
    const auto Caret = Send(SCI_GETCURRENTPOS);
    const auto Start = Send(SCI_WORDSTARTPOSITION, Caret, 1);
    const auto End = Send(SCI_WORDENDPOSITION, Caret, 1);
    if (End <= Start) return {};
    QByteArray Bytes(End - Start + 1, Qt::Uninitialized);
    Sci_TextRangeFull Range{}; Range.chrg.cpMin = Start; Range.chrg.cpMax = End; Range.lpstrText = Bytes.data();
    Send(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<qintptr>(&Range));
    return QString::fromUtf8(Bytes.constData(), End - Start);
}
void ScintillaQtDirectBackend::FoldAll(bool Contract)
{
    if (!m_editor || !m_codeFoldingEnabled) return;
    foldContract_ = Contract;
    foldSlice();
}
void ScintillaQtDirectBackend::foldSlice()
{
    // Fold levels come from the lexer, so all of the text is colored first. A slice keeps the window responsive.
    constexpr qint64 Slice = 1024 * 1024;
    const qint64 Styled = Send(SCI_GETENDSTYLED), Length = documentLength();
    if (m_codeFoldingEnabled && m_currentLexer && Styled < Length) {
        const auto Next = Length - Styled <= Slice ? -1 : Send(SCI_POSITIONFROMLINE, Send(SCI_LINEFROMPOSITION, Styled + Slice) + 1);
        Send(SCI_COLOURISE, Styled, Next);
        if (Next >= 0 && Next < Length && Send(SCI_GETENDSTYLED) > Styled) {
            if (!foldTimer_) {
                foldTimer_ = new QTimer(this);
                foldTimer_->setSingleShot(true);
                connect(foldTimer_, &QTimer::timeout, this, &ScintillaQtDirectBackend::foldSlice);
            }
            foldTimer_->start(0);
            return;
        }
    }
    if (foldTimer_) foldTimer_->stop();
    if (!m_codeFoldingEnabled) return;
    Send(SCI_FOLDALL, foldContract_ ? SC_FOLDACTION_CONTRACT : SC_FOLDACTION_EXPAND);
    emit viewportScrolled();
}

// ── Language services (reStructuredText) ──────────────────────────────────

qint64 ScintillaQtDirectBackend::positionFromLine(int line) const
{
	if (!m_editor)
		return 0;
	const sptr_t safeLine = qBound(sptr_t(0), static_cast<sptr_t>(line), static_cast<sptr_t>(qMax(0, lineCount() - 1)));
	return m_editor->send(sciMessage(SCI_POSITIONFROMLINE), safeLine);
}

qint64 ScintillaQtDirectBackend::lineEndPosition(int line) const
{
	if (!m_editor)
		return 0;
	const sptr_t safeLine = qBound(sptr_t(0), static_cast<sptr_t>(line), static_cast<sptr_t>(qMax(0, lineCount() - 1)));
	return m_editor->send(sciMessage(SCI_GETLINEENDPOSITION), safeLine);
}

int ScintillaQtDirectBackend::lineFromPosition(qint64 position) const
{
	if (!m_editor)
		return 0;
	const sptr_t safePosition = qBound(sptr_t(0), static_cast<sptr_t>(position), static_cast<sptr_t>(documentLength()));
	return static_cast<int>(m_editor->send(sciMessage(SCI_LINEFROMPOSITION), safePosition));
}

int ScintillaQtDirectBackend::columnFromPosition(qint64 position) const
{
	if (!m_editor)
		return 0;
	// UTF-16 code units from the line start: SCI_GETCOLUMN would expand tabs.
	const sptr_t safePosition = qBound(sptr_t(0), static_cast<sptr_t>(position), static_cast<sptr_t>(documentLength()));
	const sptr_t line = m_editor->send(sciMessage(SCI_LINEFROMPOSITION), safePosition);
	const sptr_t first = m_editor->send(sciMessage(SCI_POSITIONFROMLINE), line);
	return static_cast<int>(m_editor->send(sciMessage(SCI_COUNTCODEUNITS), first, safePosition));
}

qint64 ScintillaQtDirectBackend::positionFromLineColumn(int line, int column) const
{
	if (!m_editor)
		return 0;
	return positionFromLineIndex(m_editor, line, column);
}

QByteArray ScintillaQtDirectBackend::textRangeUtf8(qint64 startPos, qint64 endPos) const
{
	if (!m_editor)
		return {};
	const sptr_t length = documentLength();
	const sptr_t start = qBound(sptr_t(0), static_cast<sptr_t>(startPos), length);
	const sptr_t end = qBound(start, static_cast<sptr_t>(endPos), length);
	if (end <= start)
		return {};
	QByteArray buffer(static_cast<qsizetype>(end - start) + 1, Qt::Uninitialized);
	Sci_TextRangeFull range{};
	range.chrg.cpMin = start;
	range.chrg.cpMax = end;
	range.lpstrText = buffer.data();
	m_editor->send(sciMessage(SCI_GETTEXTRANGEFULL), 0, reinterpret_cast<sptr_t>(&range));
	buffer.resize(static_cast<qsizetype>(end - start));
	return buffer;
}

QString ScintillaQtDirectBackend::lineText(int line) const
{
	if (!m_editor || line < 0 || line >= lineCount())
		return {};
	const sptr_t length = m_editor->send(sciMessage(SCI_LINELENGTH), line);
	if (length <= 0)
		return {};
	QByteArray buffer(static_cast<qsizetype>(length) + 1, Qt::Uninitialized);
	m_editor->send(sciMessage(SCI_GETLINE), line, reinterpret_cast<sptr_t>(buffer.data()));
	buffer.resize(static_cast<qsizetype>(length));
	return QString::fromUtf8(buffer);
}

QPoint ScintillaQtDirectBackend::pointFromPosition(qint64 position) const
{
	if (!m_editor)
		return {};
	const sptr_t safePosition = qBound(sptr_t(0), static_cast<sptr_t>(position), static_cast<sptr_t>(documentLength()));
	const int x = static_cast<int>(m_editor->send(sciMessage(SCI_POINTXFROMPOSITION), 0, safePosition));
	const int y = static_cast<int>(m_editor->send(sciMessage(SCI_POINTYFROMPOSITION), 0, safePosition));
	return { x, y };
}

qint64 ScintillaQtDirectBackend::positionFromPoint(const QPoint& viewportPos) const
{
	if (!m_editor)
		return -1;
	// The CLOSE variant returns -1 away from characters, so a hover over the margin picks nothing.
	return m_editor->send(sciMessage(SCI_POSITIONFROMPOINTCLOSE), viewportPos.x(), viewportPos.y());
}

void ScintillaQtDirectBackend::ensureLineVisible(int line)
{
	if (!m_editor || line < 0 || line >= lineCount())
		return;
	if (m_editor->send(sciMessage(SCI_GETLINEVISIBLE), line) != 0)
		return;
	m_editor->send(sciMessage(SCI_ENSUREVISIBLE), line);
	// Unfolding moves the text below without a VScroll update.
	emit viewportScrolled();
}

hc::rst::syntax::RstMetadataCache* ScintillaQtDirectBackend::rstMetadataCache() const
{
	return m_rstLexer ? &m_rstLexer->metadataCache() : nullptr;
}

void ScintillaQtDirectBackend::invalidateStyling()
{
	if (!m_editor)
		return;
	// The next paint asks for the visible range only (Editor::StyleAreaBounded); Editor::IdleStyle() takes the rest
	// in PositionAfterMaxStyling steps. SCI_COLOURISE would turn into one SCN_STYLENEEDED for the whole document.
	m_editor->send(sciMessage(SCI_STARTSTYLING), 0);
	m_editor->update();
}

void ScintillaQtDirectBackend::emitDocumentEdited(const bool inserted, const qint64 position, const qint64 length,
												  const int linesAdded, const QByteArray& changedText)
{
	// Only the reStructuredText workspace listens; the copy of the inserted text is not made for anyone else.
	static const QMetaMethod Edited = QMetaMethod::fromSignal(&ScintillaQtDirectBackend::documentEdited);
	if (!m_editor || !isSignalConnected(Edited))
		return;
	const int startLine = lineFromPosition(position);
	const int startColumn = static_cast<int>(position - positionFromLine(startLine));
	int oldEndLine = startLine;
	int oldEndColumn = startColumn;
	if (!inserted) {
		// The notification arrives after the deletion, so the old end is rebuilt from the deleted text it carries.
		// linesAdded is negative for a deletion.
		oldEndLine = startLine - linesAdded;
		const qint64 lastNewline = changedText.lastIndexOf('\n');
		oldEndColumn = static_cast<int>((lastNewline < 0) ? (startColumn + length) : (length - lastNewline - 1));
	}
	// changedText is a non-owning view (QByteArray::fromRawData): pass a deep copy.
	emit documentEdited(startLine, startColumn, oldEndLine, oldEndColumn,
						inserted ? QByteArray(changedText.constData(), changedText.size()) : QByteArray());
}

int ScintillaQtDirectBackend::literalSeedLine(int contextFirstLine) const
{
	if (!m_editor || contextFirstLine <= 0)
		return qMax(0, contextFirstLine);
	// A literal block is state carried between lines. The window is widened upwards to a non-empty line at
	// column 0: literal bodies are indented deeper than their introduction, so such a line is outside the block.
	// The limit keeps a very long code-block from stretching the window; past it only the literal colour is lost.
	constexpr int kMaxSeedWalk = 500;
	int line = contextFirstLine;
	for (int walked = 0; line > 0 && walked < kMaxSeedWalk; ++walked) {
		const sptr_t first = m_editor->send(sciMessage(SCI_GETCHARAT), positionFromLine(line));
		if (first != ' ' && first != '\t' && first != '\r' && first != '\n' && first != 0)
			break;
		--line;
	}
	return line;
}

void ScintillaQtDirectBackend::handleStyleNeeded(qint64 endPosition)
{
	if (!m_editor || !m_rstLexer)
		return;
	const qint64 documentEnd = documentLength();
	const qint64 startPosition = m_editor->send(sciMessage(SCI_GETENDSTYLED));
	if (endPosition <= startPosition || startPosition >= documentEnd)
		return;

	const int totalLines = qMax(1, lineCount());
	const int firstLine = lineFromPosition(startPosition);
	const int lastLine = qMin(lineFromPosition(qMin(endPosition, documentEnd)), totalLines - 1);
	// A title spans up to three lines (overline, title, underline): repaint from two lines above the edit.
	const int paintFirstLine = qMax(0, firstLine - 2);
	// The lexer needs two lines of context on both sides to tell titles from transitions.
	const int contextFirstLine = literalSeedLine(qMax(0, paintFirstLine - 2));
	const int contextLastLine = qMin(totalLines - 1, lastLine + 2);
	const qint64 contextStart = positionFromLine(contextFirstLine);
	const qint64 contextEnd = (contextLastLine + 1 < totalLines) ? positionFromLine(contextLastLine + 1) : documentEnd;

	const QByteArray chunk = textRangeUtf8(contextStart, contextEnd);
	if (chunk.isEmpty())
		return;
	const std::vector<unsigned char> styles =
		m_rstLexer->styleBytes(std::string(chunk.constData(), static_cast<std::size_t>(chunk.size())));

	const qint64 paintStart = positionFromLine(paintFirstLine);
	const qint64 paintEnd = (lastLine + 1 < totalLines) ? positionFromLine(lastLine + 1) : documentEnd;
	const qint64 offset = paintStart - contextStart;
	const qint64 length = paintEnd - paintStart;
	if (offset < 0 || length <= 0 || static_cast<std::size_t>(offset + length) > styles.size())
		return;

	m_editor->send(sciMessage(SCI_STARTSTYLING), paintStart);
	m_editor->send(sciMessage(SCI_SETSTYLINGEX), static_cast<uptr_t>(length),
		reinterpret_cast<sptr_t>(styles.data() + offset));
}

void ScintillaQtDirectBackend::applyRstSyntaxStyles()
{
	if (!m_editor)
		return;
	using namespace hc::rst::syntax;
	auto& theme = ThemeManager::instance();
	const auto fore = [this, &theme](int style, const char* token) {
		const QColor color = theme.color(QStringLiteral("text.lexer.rst.%1").arg(QLatin1String(token)));
		if (color.isValid())
			m_editor->send(sciMessage(SCI_STYLESETFORE), style,
				static_cast<sptr_t>(color.red() | (color.green() << 8) | (color.blue() << 16)));
	};
	const auto bold = [this](int style) { m_editor->send(sciMessage(SCI_STYLESETBOLD), style, 1); };
	const auto italic = [this](int style) { m_editor->send(sciMessage(SCI_STYLESETITALIC), style, 1); };

	fore(STYLE_TITLE, "title"); bold(STYLE_TITLE);
	fore(STYLE_TRANSITION, "transition");
	fore(STYLE_COMMENT, "comment"); italic(STYLE_COMMENT);
	fore(STYLE_EXPLICIT_MARKUP, "explicitMarkup");
	fore(STYLE_DIRECTIVE_VALID, "directiveValid"); bold(STYLE_DIRECTIVE_VALID);
	fore(STYLE_DIRECTIVE_INVALID, "directiveInvalid"); bold(STYLE_DIRECTIVE_INVALID);
	// Not known yet (the language server has not answered): quiet and slanted, never an error colour.
	fore(STYLE_DIRECTIVE_UNKNOWN, "directiveUnknown"); italic(STYLE_DIRECTIVE_UNKNOWN);
	fore(STYLE_ROLE_VALID, "roleValid");
	fore(STYLE_ROLE_INVALID, "roleInvalid");
	fore(STYLE_ROLE_UNKNOWN, "roleUnknown"); italic(STYLE_ROLE_UNKNOWN);
	fore(STYLE_LITERAL, "literal");
	fore(STYLE_INLINE_LITERAL, "inlineLiteral");
	fore(STYLE_EMPHASIS, "emphasis"); italic(STYLE_EMPHASIS);
	fore(STYLE_STRONG, "strong"); bold(STYLE_STRONG);
	fore(STYLE_INTERPRETED, "interpreted");
	fore(STYLE_HYPERLINK, "hyperlink");
	m_editor->send(sciMessage(SCI_STYLESETUNDERLINE), STYLE_HYPERLINK, 1);
	fore(STYLE_SUBSTITUTION, "substitution");
	fore(STYLE_FIELD_NAME, "fieldName"); bold(STYLE_FIELD_NAME);
}

void ScintillaQtDirectBackend::updateContainerFoldLevels()
{
    if (!m_editor || m_foldSource == FoldSource::Lexer) return;
    if (m_containerFoldTimer) m_containerFoldTimer->stop();
    if (!m_codeFoldingEnabled) {
        ++foldGeneration_;
        m_editor->send(sciMessage(SCI_FOLDALL), SC_FOLDACTION_EXPAND);
        return;
    }
    if (foldWorkerActive_) return; // completion schedules the latest revision
    const int TotalLines = lineCount();
    if (TotalLines <= 0 || TotalLines > 200000) return;
    const auto Snapshot = CaptureTextSnapshot();
    const auto Generation = ++foldGeneration_;
    foldWorkerActive_ = true;
    using Levels = std::shared_ptr<const std::vector<int>>;
    auto* Watcher = new QFutureWatcher<Levels>(this);
    connect(Watcher, &QFutureWatcherBase::finished, this, [this, Watcher, Generation] {
        auto Result = Watcher->result(); Watcher->deleteLater(); foldWorkerActive_ = false;
        if (Generation == foldGeneration_) applyContainerFolds(Generation, std::move(Result));
        else scheduleContainerFoldUpdate();
    });
    Watcher->setFuture(QtConcurrent::run([Snapshot] {
        hc::startup::Span InputTrace("input.rst.folds.compute");
        const auto Folds = hc::rst::syntax::computeFoldLevels(Snapshot.Bytes());
        auto Result = std::make_shared<std::vector<int>>();
        Result->reserve(Folds.size());
        for (const auto& Fold : Folds) {
            int Level = SC_FOLDLEVELBASE + qBound(0, Fold.level, 0x3ff);
            if (Fold.header) Level |= SC_FOLDLEVELHEADERFLAG;
            if (Fold.blank) Level |= SC_FOLDLEVELWHITEFLAG;
            Result->push_back(Level);
        }
        return Levels(std::move(Result));
    }));
}

void ScintillaQtDirectBackend::applyContainerFolds(quint64 Generation,
    std::shared_ptr<const std::vector<int>> Levels)
{
    if (Generation != foldGeneration_ || !m_editor || !m_codeFoldingEnabled || m_foldSource == FoldSource::Lexer) return;
    hc::startup::Span InputTrace("input.rst.folds.apply");
    if (m_foldLevelCache == *Levels) return;
    // One bulk publication: no per-line notifications or intermediate visible
    // trees. Each attached view preserves collapsed flags and its viewport anchor.
    if (m_editor->ReplaceFoldLevels(Levels->data(), Levels->size())) {
        m_foldLevelCache = *Levels;
        emit MarkersChanged(0);
    }
}

void ScintillaQtDirectBackend::scheduleContainerFoldUpdate()
{
    ++foldGeneration_;
	if (!m_editor || m_foldSource == FoldSource::Lexer)
		return;
	// One title adornment changes the depth of every section below it, so levels are computed per document.
	if (m_containerFoldTimer == nullptr) {
		m_containerFoldTimer = new QTimer(this);
		m_containerFoldTimer->setSingleShot(true);
		m_containerFoldTimer->setInterval(200);
		connect(m_containerFoldTimer, &QTimer::timeout, this, &ScintillaQtDirectBackend::updateContainerFoldLevels);
	}
	m_containerFoldTimer->start();
}
