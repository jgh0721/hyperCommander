#include "stdafx.h"
#include "text/WordMarks.h"

/// 모듈

/// UIs
#include "text/TextMinimapWidget.h"
#include "text/TextOverviewRuler.h"

/// 기타 헤더파일
#include "core/ThemeManager.h"
#include "text/QTextView.h"
#include "text/ScintillaQtDirectBackend.h"
#include "text/TextMinimap.h"
#include "text/TextMinimapSource.h"

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <Scintilla.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/MarkBar.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAction>
#include <QElapsedTimer>
#include <QLayout>
#include <QMenu>
#include <algorithm>
#include <cmath>

namespace
{
    constexpr qint64 SliceMs = 4;
    constexpr int CaretDelayMs = 250;
    constexpr int EditDelayMs = 150;
    // Matches drawn around the rows on screen in one pass.
    constexpr int PaintLimit = 8192;
    // Longer lines are searched only around their visible part.
    constexpr qint64 LongLine = 64 * 1024;
    constexpr qint64 LongLineBefore = 4 * 1024;
    constexpr qint64 LongLineAfter = 128 * 1024;
    // The next occurrence is looked up directly this far before the stored positions are used.
    constexpr qint64 NextWindow = 1024 * 1024;

    // A run of letters that fills a whole window belongs to a word beyond any useful length. Scintilla would walk
    // all of it, so such places are left out before asking for the word.
    bool endless(QByteArray Bytes)
    {
        while (!Bytes.isEmpty() && (uchar(Bytes.front()) & 0xC0) == 0x80) Bytes.removeFirst();
        for (int Cut = 0; Cut < 4 && !Bytes.isEmpty(); ++Cut) {
            const uchar Last = uchar(Bytes.back());
            if (Last < 0x80) break;
            Bytes.removeLast();
            if (Last >= 0xC0) break;
        }
        const QString Text = QString::fromUtf8(Bytes);
        return std::all_of(Text.cbegin(), Text.cend(), [](QChar C) { return C.isLetterOrNumber() || C.isMark() || C.isSurrogate() || C == QLatin1Char('_'); });
    }
}

WordMarks::WordMarks(QTextView* View, ScintillaQtDirectBackend* Backend)
    : QObject(View)
    , view_(View)
    , backend_(Backend)
    , source_(std::make_unique<ScintillaMinimapSource>(Backend))
{
    caretTimer_.setSingleShot(true);
    caretTimer_.setInterval(CaretDelayMs);
    connect(&caretTimer_, &QTimer::timeout, this, &WordMarks::refreshOccurrence);
    editTimer_.setSingleShot(true);
    editTimer_.setInterval(EditDelayMs);
    connect(&editTimer_, &QTimer::timeout, this, [this] {
        for (auto& Item : marks_) startMark(Item);
        if (!word_.isEmpty()) refreshOccurrence();
        workTimer_.start();
        queueView();
    });
    workTimer_.setSingleShot(true);
    workTimer_.setInterval(0);
    connect(&workTimer_, &QTimer::timeout, this, &WordMarks::work);

    // The workspace shortcut router owns the bindings; it triggers these actions by command id.
    const auto Command = [this](const QString& Id, auto Run) {
        auto* Action = new QAction(this);
        Action->setObjectName(Id);
        connect(Action, &QAction::triggered, this, Run);
        view_->addAction(Action);
    };
    Command(QStringLiteral("text.occurrence"), [] { ToggleOccurrence(); });
    for (int Slot = 0; Slot < WordMarkSettings::SlotCount; ++Slot)
        Command(QStringLiteral("text.mark%1").arg(Slot + 1), [this, Slot] { Toggle(Slot); });
    Command(QStringLiteral("text.markClearWord"), [this] { ClearWord(); });
    Command(QStringLiteral("text.markClearAll"), [this] { ClearAll(); });

    settings_ = WordMarkSettings::Load();
    settings_.Apply(*Backend, dark());
    connectEditor();
}

WordMarks::~WordMarks() = default;

void WordMarks::connectEditor()
{
    auto* Backend = backend_.data();
    connect(Backend, &ITextEditorBackend::textEdited, this, &WordMarks::textEdited);
    connect(Backend, &ITextEditorBackend::linesShifted, this, &WordMarks::linesShifted);
    connect(Backend, &ScintillaQtDirectBackend::DocumentReset, this, &WordMarks::documentReset);
    connect(Backend, &ITextEditorBackend::viewportScrolled, this, [this] {
        if (!marks_.isEmpty() || !word_.isEmpty()) queueView();
    });
    connect(Backend, &ITextEditorBackend::selectionChanged, this, &WordMarks::caretMoved);
    connect(Backend, &ITextEditorBackend::cursorPositionChanged, this, &WordMarks::caretMoved);
    connect(&WordMarkSettingsNotifier::Instance(), &WordMarkSettingsNotifier::Changed, this, &WordMarks::ReloadSettings);
}

bool WordMarks::dark() const { return ThemeManager::instance().currentTheme() == ThemeManager::Dark; }

// ── 대상 글자 ──────────────────────────────────────────────────────────

QByteArray WordMarks::bytes(qint64 Start, qint64 End) const
{
    return End > Start ? source_->Text(Start, End) : QByteArray();
}

WordMarks::Pick WordMarks::target() const
{
    if (!backend_ || backend_->Send(SCI_GETSELECTIONS) > 1)
        return {};
    qint64 Start = backend_->Send(SCI_GETSELECTIONSTART), End = backend_->Send(SCI_GETSELECTIONEND);
    Pick Result;
    Result.selected_ = End > Start;
    if (!Result.selected_) {
        const qint64 Caret = Start;
        const qint64 Before = qMax<qint64>(0, Caret - MaxTargetBytes - 1), After = qMin(source_->Length(), Caret + MaxTargetBytes + 1);
        if ((Caret - Before > MaxTargetBytes && endless(bytes(Before, Caret))) || (After - Caret > MaxTargetBytes && endless(bytes(Caret, After))))
            return {};
        Start = backend_->Send(SCI_WORDSTARTPOSITION, quintptr(Caret), 1);
        End = backend_->Send(SCI_WORDENDPOSITION, quintptr(Caret), 1);
    }
    if (End <= Start || End - Start > MaxTargetBytes || source_->LineFromPosition(Start) != source_->LineFromPosition(End))
        return {};
    Result.text_ = QString::fromUtf8(bytes(Start, End));
    Result.whole_ = backend_->Send(SCI_ISRANGEWORD, quintptr(Start), End) != 0;
    if (Result.text_.trimmed().isEmpty())
        return {};
    return Result;
}

int WordMarks::indexOf(const QString& Text) const
{
    if (Text.isEmpty())
        return -1;
    const auto Case = settings_.markCase_ ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const auto It = std::find_if(marks_.cbegin(), marks_.cend(), [&](const Mark& Item) { return Item.text_.compare(Text, Case) == 0; });
    return It == marks_.cend() ? -1 : int(It - marks_.cbegin());
}

// ── 명령 ───────────────────────────────────────────────────────────────

void WordMarks::Toggle(int Slot)
{
    if (Slot < 0 || Slot >= WordMarkSettings::SlotCount)
        return;
    const auto Pick = target();
    if (Pick.text_.isEmpty())
        return;
    const int Index = indexOf(Pick.text_);
    if (Index >= 0 && marks_[Index].slot_ == Slot) {
        marks_.removeAt(Index);
    } else if (Index >= 0) {
        marks_[Index].slot_ = Slot;
    } else {
        Mark Item;
        Item.text_ = Pick.text_;
        Item.slot_ = Slot;
        Item.whole_ = Pick.whole_;
        startMark(Item);
        marks_.append(std::move(Item));
    }
    std::stable_sort(marks_.begin(), marks_.end(), [](const Mark& A, const Mark& B) { return A.slot_ < B.slot_; });
    marksChanged();
}

void WordMarks::ClearWord() { Remove(indexOf(Target())); }

void WordMarks::ClearAll()
{
    if (marks_.isEmpty())
        return;
    marks_.clear();
    marksChanged();
}

void WordMarks::Remove(int Index)
{
    if (Index < 0 || Index >= marks_.size())
        return;
    marks_.removeAt(Index);
    marksChanged();
}

void WordMarks::marksChanged()
{
    // A marked word needs no grey highlight, and an unmarked one gets it back.
    armed_ = true;
    refreshOccurrence();
    // The first slice runs now: in an ordinary document the marks appear with the key press.
    work();
    refreshBar();
    refreshView();
    repaintMaps();
}

void WordMarks::ToggleOccurrence()
{
    WordMarkSettings::StoreOccurrenceEnabled(!WordMarkSettings::Load().occurrence_);
}

std::optional<TextMinimapSearch::Hit> WordMarks::nextHit(const TextMinimapSearch& Search, qint64 From) const
{
    const auto& Key = Search.CurrentKey();
    const auto Look = [&](qint64 Start, qint64 End) -> std::optional<TextMinimapSearch::Hit> {
        qint64 After = -1;
        const qint64 At = Start < End ? source_->Find(Key.text_, Key.flags_, Start, End, After) : -1;
        if (At < 0 || After <= At)
            return std::nullopt;
        return TextMinimapSearch::Hit{At, After, source_->LineFromPosition(At)};
    };
    const qint64 Length = source_->Length();
    if (const auto Near = Look(From, qMin(Length, From + NextWindow)))
        return Near;
    const auto& Hits = Search.Hits();
    const auto It = std::lower_bound(Hits.cbegin(), Hits.cend(), From, [](const auto& Hit, qint64 Position) { return Hit.start_ < Position; });
    if (It != Hits.cend())
        return *It;
    if (Search.Truncated()) {
        // Behind the stored positions only the density per line block is known: search the next block with matches.
        const auto& Density = Search.Density();
        const qint64 Bins = Density.size(), Lines = Search.DensityLines();
        for (qint64 Bin = qBound<qint64>(0, qint64(source_->LineFromPosition(From)) * Bins / Lines, Bins); Bin < Bins; ++Bin) {
            if (Density[Bin] <= 0)
                continue;
            const int First = int((Bin * Lines + Bins - 1) / Bins), Last = int(((Bin + 1) * Lines + Bins - 1) / Bins) - 1;
            if (const auto Hit = Look(qMax(From, source_->LineStart(First)), qMin(Length, source_->LineEnd(qMax(First, Last)))))
                return Hit;
        }
    }
    return Hits.isEmpty() ? std::nullopt : std::optional(Hits.front());
}

void WordMarks::GoToNext(int Index)
{
    if (!backend_ || Index < 0 || Index >= marks_.size())
        return;
    const auto& Track = marks_[Index].track_;
    const auto Hit = nextHit(Track.found_.Active() ? Track.found_ : Track.next_, backend_->Send(SCI_GETSELECTIONEND));
    if (Hit) {
        backend_->Send(SCI_ENSUREVISIBLE, quintptr(Hit->line_));
        backend_->setSelectionByPos(int(Hit->start_), int(Hit->end_));
        backend_->scrollRangeToView(int(Hit->start_), int(Hit->end_));
    }
    if (backend_->widget())
        backend_->widget()->setFocus(Qt::OtherFocusReason);
}

void WordMarks::FillMenu(QMenu* Menu, const std::function<QKeySequence(const QString&)>& Key)
{
    const QString Text = Target();
    const int Current = indexOf(Text);
    const auto& Colors = fm::style::themeColorsFor(Menu);
    // Keys are shown only: the window-level command owns the binding.
    const auto Add = [&](const QString& Label, const QString& Id, bool Enabled, auto Run) {
        auto* Item = Menu->addAction(Label, this, Run);
        Item->setObjectName(QStringLiteral("wordMarkMenu.") + Id);
        Item->setShortcut(Key ? Key(Id) : QKeySequence());
        Item->setShortcutContext(Qt::WidgetShortcut);
        Item->setShortcutVisibleInContextMenu(true);
        Item->setEnabled(Enabled);
        return Item;
    };
    for (int Slot = 0; Slot < WordMarkSettings::SlotCount; ++Slot)
        Add(tr("%1번 색으로 표시").arg(Slot + 1), QStringLiteral("text.mark%1").arg(Slot + 1), !Text.isEmpty(), [this, Slot] { Toggle(Slot); })
            ->setIcon(QIcon(fm::ui::MarkBar::swatch(settings_.colors_[Slot], Slot + 1, Colors, Menu->devicePixelRatioF())));
    Menu->addSeparator();
    Add(tr("이 단어 표시 지우기"), QStringLiteral("text.markClearWord"), Current >= 0, [this] { ClearWord(); });
    Add(tr("모든 표시 지우기"), QStringLiteral("text.markClearAll"), !marks_.isEmpty(), [this] { ClearAll(); });
}

// ── 편집기 신호 ─────────────────────────────────────────────────────────

void WordMarks::ReloadSettings()
{
    if (!backend_)
        return;
    const auto Old = std::exchange(settings_, WordMarkSettings::Load());
    settings_.Apply(*backend_, dark());
    if (Old.markCase_ != settings_.markCase_ || Old.markWord_ != settings_.markWord_)
        for (auto& Item : marks_) startMark(Item);
    // Turning it on shows the word at the caret at once.
    if (settings_.occurrence_ && !Old.occurrence_)
        armed_ = true;
    refreshOccurrence();
    refreshBar();
    workTimer_.start();
    queueView();
    repaintMaps();
}

void WordMarks::ThemeChanged()
{
    if (backend_)
        settings_.Apply(*backend_, dark());
    repaintMaps();
}

void WordMarks::FindBarChanged()
{
    if (view_ && view_->IsFindBarVisible())
        clearOccurrence();
    else if (settings_.occurrence_ && armed_)
        caretTimer_.start();
}

void WordMarks::documentReset()
{
    ++revision_;
    for (auto& Item : marks_) {
        Item.track_.found_.Clear();
        startMark(Item);
    }
    word_.clear();
    same_ = {};
    caretTimer_.stop();
    editTimer_.stop();
    armed_ = false;
    anchor_ = backend_->Send(SCI_GETANCHOR);
    caret_ = backend_->Send(SCI_GETCURRENTPOS);
    // A document that returns to the view (an EPUB resource) still carries the indicators of its last visit.
    for (int Id = WordMarkSettings::MarkIndicator; Id <= WordMarkSettings::OccurrenceIndicator; ++Id)
        backend_->clearAllIndicator(Id);
    painted_.clear();
    if (!marks_.isEmpty()) {
        workTimer_.start();
        queueView();
    }
    refreshBar();
    repaintMaps();
}

void WordMarks::textEdited(qint64 Position, qint64 Removed, qint64 Inserted)
{
    ++revision_;
    if (marks_.isEmpty() && word_.isEmpty())
        return;
    // Known positions move with the text until the new search is complete.
    for (auto& Item : marks_) Item.track_.found_.TextEdited(Position, Removed, Inserted);
    same_.found_.TextEdited(Position, Removed, Inserted);
    editTimer_.start();
}

void WordMarks::linesShifted(int Line, int Delta)
{
    for (auto& Item : marks_) Item.track_.found_.LinesShifted(*source_, Line, Delta);
    same_.found_.LinesShifted(*source_, Line, Delta);
}

void WordMarks::caretMoved()
{
    const qint64 Anchor = backend_->Send(SCI_GETANCHOR), Caret = backend_->Send(SCI_GETCURRENTPOS);
    if (Anchor == anchor_ && Caret == caret_)
        return;
    anchor_ = Anchor;
    caret_ = Caret;
    armed_ = true;
    if (!settings_.occurrence_)
        return;
    if (!word_.isEmpty() && Target() != word_)
        clearOccurrence();
    caretTimer_.start();
}

// ── 같은 단어 ──────────────────────────────────────────────────────────

void WordMarks::clearOccurrence()
{
    if (word_.isEmpty())
        return;
    word_.clear();
    same_ = {};
    queueView();
    repaintMaps();
}

void WordMarks::refreshOccurrence()
{
    caretTimer_.stop();
    Pick Item;
    if (settings_.occurrence_ && armed_ && view_ && !view_->IsFindBarVisible())
        Item = target();
    if (Item.text_.isEmpty() || (settings_.selectionOnly_ && !Item.selected_) || indexOf(Item.text_) >= 0) {
        clearOccurrence();
        return;
    }
    if (word_ != Item.text_) {
        same_ = {};
        word_ = Item.text_;
    }
    startSearch(same_, word_, settings_.occurrenceCase_, settings_.occurrenceWord_ && Item.whole_);
    visibleOnly_ = source_->Length() > OccurrenceBytes;
    if (visibleOnly_) {
        same_.found_.Clear();
        same_.pending_ = false;
    } else if (same_.pending_) {
        workTimer_.start();
    }
    queueView();
}

// ── 문서 전체 찾기 ──────────────────────────────────────────────────────

void WordMarks::startSearch(Track& Item, const QString& Text, bool Case, bool Word)
{
    TextMinimapSearch::Key Key;
    Key.document_ = source_->DocumentId();
    Key.revision_ = revision_;
    Key.text_ = Text.toUtf8();
    Key.flags_ = (Case ? SCFIND_MATCHCASE : 0) | (Word ? SCFIND_WHOLEWORD : 0);
    if (Item.pending_ ? Item.next_.CurrentKey() == Key : Item.found_.Active() && Item.found_.CurrentKey() == Key)
        return;
    Item.next_.Start(Key, source_->Length(), source_->LineCount());
    Item.pending_ = true;
}

void WordMarks::startMark(Mark& Item)
{
    startSearch(Item.track_, Item.text_, settings_.markCase_, settings_.markWord_ && Item.whole_);
}

bool WordMarks::step(Track& Item, const QElapsedTimer& Clock)
{
    if (!Item.next_.Step(*source_, Clock, SliceMs))
        return false;
    Item.found_ = std::exchange(Item.next_, {});
    Item.pending_ = false;
    return true;
}

void WordMarks::work()
{
    // An edit made the running searches void; editTimer_ starts them again.
    if (!backend_ || editTimer_.isActive())
        return;
    QElapsedTimer Clock;
    Clock.start();
    bool Marked = false, Same = false, More = false;
    for (auto& Item : marks_) {
        if (!Item.track_.pending_)
            continue;
        if (More || !step(Item.track_, Clock))
            More = true;
        else
            Marked = true;
    }
    if (same_.pending_) {
        if (More || !step(same_, Clock))
            More = true;
        else
            Same = true;
    }
    if (Marked)
        refreshBar();
    if (Marked || Same) {
        queueView();
        repaintMaps();
    }
    if (More)
        workTimer_.start();
}

bool WordMarks::Idle() const
{
    return !caretTimer_.isActive() && !editTimer_.isActive() && !workTimer_.isActive() && !viewQueued_;
}

// ── 본문 표시 ──────────────────────────────────────────────────────────

QVector<WordMarks::Span> WordMarks::visibleSpans() const
{
    QVector<Span> Result;
    const int Page = source_->RowsOnScreen(), Top = source_->FirstVisibleRow();
    // One page more on both sides, so scrolling does not reveal unmarked text.
    const int First = qMax(0, Top - Page), Last = qMin(source_->DisplayRows() - 1, Top + 2 * Page);
    int Previous = -1;
    for (int Row = First; Row <= Last; ++Row) {
        const int Line = source_->LineOfRow(Row);
        if (Line == Previous)
            continue; // next wrapped row
        qint64 Start = source_->LineStart(Line), End = source_->LineEnd(Line);
        if (End - Start > LongLine) {
            const int Inside = qMax(Row, Top);
            if (source_->LineOfRow(Inside) != Line)
                continue; // a long line above the screen
            const qint64 At = backend_->Send(SCI_POSITIONFROMPOINT, 0, qintptr(Inside - Top) * backend_->Send(SCI_TEXTHEIGHT, quintptr(Line)));
            Start = qMax(Start, At - LongLineBefore);
            End = qMin(End, At + LongLineAfter);
        } else if (!Result.isEmpty() && Previous == Line - 1 && Result.back().end_ < Start && Start - Result.back().end_ <= 2) {
            Previous = Line;
            Result.back().end_ = End;
            continue;
        }
        Previous = Line;
        Result.append({Start, End});
    }
    return Result;
}

void WordMarks::collect(const Track& Item, int Indicator, const QVector<Span>& Spans, QVector<Range>& Result) const
{
    const auto& Found = Item.found_;
    const bool Known = Found.Active() && Found.Complete() && Found.CurrentKey().revision_ == revision_;
    const auto& Key = Item.next_.Active() ? Item.next_.CurrentKey() : Found.CurrentKey();
    if (Key.text_.isEmpty())
        return;
    const qsizetype Limit = Result.size() + PaintLimit;
    for (const auto& Part : Spans) {
        qint64 At = Part.start_;
        if (Known) {
            const auto& Hits = Found.Hits();
            auto It = std::lower_bound(Hits.cbegin(), Hits.cend(), Part.start_, [](const auto& Hit, qint64 Position) { return Hit.end_ <= Position; });
            for (; It != Hits.cend() && It->start_ < Part.end_ && Result.size() < Limit; ++It)
                Result.append({Indicator, It->start_, It->end_});
            if (!Found.Truncated() || It != Hits.cend())
                continue;
            if (!Hits.isEmpty())
                At = qMax(At, Hits.back().end_);
        }
        while (At < Part.end_ && Result.size() < Limit) {
            qint64 After = -1;
            const qint64 Hit = source_->Find(Key.text_, Key.flags_, At, Part.end_, After);
            if (Hit < 0 || After <= Hit)
                break;
            Result.append({Indicator, Hit, After});
            At = After;
        }
    }
}

void WordMarks::queueView()
{
    if (viewQueued_)
        return;
    viewQueued_ = true;
    QTimer::singleShot(0, this, [this] {
        viewQueued_ = false;
        refreshView();
    });
}

void WordMarks::refreshView()
{
    if (!backend_)
        return;
    QVector<Range> Next;
    if (!marks_.isEmpty() || !word_.isEmpty()) {
        const auto Spans = visibleSpans();
        for (const auto& Item : marks_)
            collect(Item.track_, WordMarkSettings::MarkIndicator + Item.slot_, Spans, Next);
        if (!word_.isEmpty()) {
            // Colour marks keep their place: a match that touches one is not drawn grey.
            QVector<Span> Taken;
            for (const auto& Item : Next) Taken.append({Item.start_, Item.end_});
            std::sort(Taken.begin(), Taken.end(), [](const Span& A, const Span& B) { return A.start_ < B.start_; });
            qsizetype Kept = 0;
            for (const auto& Item : Taken) {
                if (Kept && Item.start_ <= Taken[Kept - 1].end_) Taken[Kept - 1].end_ = qMax(Taken[Kept - 1].end_, Item.end_);
                else Taken[Kept++] = Item;
            }
            Taken.resize(Kept);
            QVector<Range> Same;
            collect(same_, WordMarkSettings::OccurrenceIndicator, Spans, Same);
            // A single occurrence is the word itself.
            if (Same.size() >= 2 || same_.found_.Count() >= 2)
                for (const auto& Item : Same) {
                    const auto It = std::lower_bound(Taken.cbegin(), Taken.cend(), Item.start_, [](const Span& Part, qint64 Position) { return Part.end_ <= Position; });
                    if (It == Taken.cend() || It->start_ >= Item.end_) Next.append(Item);
                }
        }
    }
    if (paintedRevision_ == revision_ && painted_ == Next)
        return;
    int Used = 0;
    for (const auto& Item : painted_) Used |= 1 << Item.indicator_;
    for (int Id = WordMarkSettings::MarkIndicator; Id <= WordMarkSettings::OccurrenceIndicator; ++Id)
        if (Used & (1 << Id)) backend_->clearAllIndicator(Id);
    for (const auto& Item : Next)
        backend_->applyIndicator(Item.indicator_, int(Item.start_), int(Item.end_ - Item.start_));
    painted_ = std::move(Next);
    paintedRevision_ = revision_;
}

// ── 목록 막대 · 미니맵 ──────────────────────────────────────────────────

void WordMarks::refreshBar()
{
    if (!view_)
        return;
    const bool Wanted = settings_.markBar_ && !marks_.isEmpty() && !view_->property("hc.compactPreview").toBool();
    if (!bar_) {
        if (!Wanted || !view_->layout())
            return;
        bar_ = new fm::ui::MarkBar(view_);
        bar_->setObjectName(QStringLiteral("wordMarkBar"));
        connect(bar_, &fm::ui::MarkBar::activated, this, &WordMarks::GoToNext);
        connect(bar_, &fm::ui::MarkBar::removeRequested, this, &WordMarks::Remove);
        connect(bar_, &fm::ui::MarkBar::clearRequested, this, &WordMarks::ClearAll);
        view_->layout()->addWidget(bar_);
    }
    QList<fm::ui::MarkBar::Item> Items;
    for (const auto& Item : marks_)
        Items.append({Item.text_, Item.track_.found_.Active() ? Item.track_.found_.Count() : -1, Item.slot_ + 1, settings_.colors_[Item.slot_]});
    // Hiding a focused bar would hand the focus to some other widget of the window.
    if (!Wanted && bar_->isAncestorOf(view_->focusWidget()) && backend_ && backend_->widget())
        backend_->widget()->setFocus(Qt::OtherFocusReason);
    bar_->setItems(Items);
    bar_->setVisible(Wanted);
}

QVector<WordMarks::Layer> WordMarks::Layers() const
{
    QVector<Layer> Result;
    if (settings_.occurrenceMap_ && !word_.isEmpty() && !visibleOnly_ && same_.found_.Count() >= 2)
        Result.append({&same_.found_, settings_.OccurrenceInk(dark()), 190});
    if (settings_.markMap_)
        for (const auto& Item : marks_)
            if (Item.track_.found_.Count() > 0) Result.append({&Item.track_.found_, settings_.colors_[Item.slot_], 220});
    return Result;
}

void WordMarks::repaintMaps()
{
    if (auto* Map = view_ ? view_->Minimap() : nullptr) {
        if (auto* Column = Map->Column()) Column->update();
        if (auto* Ruler = Map->Ruler()) Ruler->update();
    }
}
