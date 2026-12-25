#include "stdafx.h"
#include "terminal.hpp"

/// 공통 라이브러리
#include "commonLibs/layout/productLayout.hpp"

/// 외부 라이브러리
#include <ghostty/vt.h>

/// 플랫폼/프레임워크 헤더파일
#include <Windows.h>
#include <QCoreApplication>
#include <QDir>
#include <QScopeGuard>
#include <QRect>
#include <stdexcept>

namespace hc::terminal
{
namespace
{
void check(GhosttyResult Result)
{
    if (Result != GHOSTTY_SUCCESS)
        throw std::runtime_error("libghostty-vt initialization failed");
}

GhosttyString span(const QByteArray& Text)
{
    return {reinterpret_cast<const uint8_t*>(Text.constData()), size_t(Text.size())};
}

Color color(GhosttyStyleColor Value, const GhosttyRenderStateColors& Colors)
{
    if (Value.tag == GHOSTTY_STYLE_COLOR_NONE)
        return {};
    const int Index = Value.tag == GHOSTTY_STYLE_COLOR_PALETTE ? Value.value.palette : -2;
    const auto RGB = Index >= 0 ? Colors.palette[Index] : Value.value.rgb;
    return {Index, quint32(RGB.r << 16 | RGB.g << 8 | RGB.b)};
}

Cell readCell(GhosttyRenderStateRowCells Cells, const GhosttyRenderStateColors& Colors)
{
    Cell Result;
    GhosttyCell Raw{};
    GhosttyStyle Style{};
    uint8_t Local[64];
    GhosttyBuffer Text{Local, sizeof Local};
    ghostty_render_state_row_cells_get(Cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_RAW, &Raw);
    ghostty_render_state_row_cells_get(Cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_STYLE, &Style);
    ghostty_render_state_row_cells_get(Cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_SELECTED, &Result.selected);
    QByteArray Large;
    auto Status = ghostty_render_state_row_cells_get(Cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_UTF8, &Text);
    if (Status == GHOSTTY_OUT_OF_SPACE) {
        Large.resize(Text.len);
        Text = {reinterpret_cast<uint8_t*>(Large.data()), size_t(Large.size())};
        Status = ghostty_render_state_row_cells_get(Cells, GHOSTTY_RENDER_STATE_ROW_CELLS_DATA_GRAPHEMES_UTF8, &Text);
    }
    if (Status == GHOSTTY_SUCCESS && Text.len)
        Result.text = QString::fromUtf8(reinterpret_cast<const char*>(Text.ptr), Text.len);
    GhosttyCellWide Wide{};
    ghostty_cell_get(Raw, GHOSTTY_CELL_DATA_WIDE, &Wide);
    ghostty_cell_get(Raw, GHOSTTY_CELL_DATA_HAS_HYPERLINK, &Result.link);
    Result.width = Wide == GHOSTTY_CELL_WIDE_WIDE ? 2 : Wide == GHOSTTY_CELL_WIDE_NARROW ? 1 : 0;
    Result.foreground = color(Style.fg_color, Colors);
    Result.background = color(Style.bg_color, Colors);
    // A cell that was erased in a color has no style. The color is its content.
    GhosttyCellContentTag Content{};
    ghostty_cell_get(Raw, GHOSTTY_CELL_DATA_CONTENT_TAG, &Content);
    if (Content == GHOSTTY_CELL_CONTENT_BG_COLOR_PALETTE) {
        GhosttyStyleColor Erased{GHOSTTY_STYLE_COLOR_PALETTE};
        ghostty_cell_get(Raw, GHOSTTY_CELL_DATA_COLOR_PALETTE, &Erased.value.palette);
        Result.background = color(Erased, Colors);
    } else if (Content == GHOSTTY_CELL_CONTENT_BG_COLOR_RGB) {
        GhosttyStyleColor Erased{GHOSTTY_STYLE_COLOR_RGB};
        ghostty_cell_get(Raw, GHOSTTY_CELL_DATA_COLOR_RGB, &Erased.value.rgb);
        Result.background = color(Erased, Colors);
    }
    Result.bold = Style.flags & GHOSTTY_STYLE_FLAG_BOLD;
    Result.italic = Style.flags & GHOSTTY_STYLE_FLAG_ITALIC;
    Result.faint = Style.flags & GHOSTTY_STYLE_FLAG_FAINT;
    Result.underline = GHOSTTY_STYLE_UNDERLINE(Style);
    Result.inverse = Style.flags & GHOSTTY_STYLE_FLAG_INVERSE;
    Result.invisible = Style.flags & GHOSTTY_STYLE_FLAG_INVISIBLE;
    Result.strike = Style.flags & GHOSTTY_STYLE_FLAG_STRIKETHROUGH;
    return Result;
}

GhosttyMods modifiers(Qt::KeyboardModifiers Mods)
{
    return (Mods & Qt::ShiftModifier ? GHOSTTY_MODS_SHIFT : 0)
        | (Mods & Qt::ControlModifier ? GHOSTTY_MODS_CTRL : 0)
        | (Mods & Qt::AltModifier ? GHOSTTY_MODS_ALT : 0)
        | (Mods & Qt::MetaModifier ? GHOSTTY_MODS_SUPER : 0);
}

GhosttyKey keyCode(int Key, bool Keypad)
{
    if (Key >= Qt::Key_A && Key <= Qt::Key_Z)
        return GhosttyKey(GHOSTTY_KEY_A + Key - Qt::Key_A);
    if (Key >= Qt::Key_0 && Key <= Qt::Key_9)
        return GhosttyKey((Keypad ? GHOSTTY_KEY_NUMPAD_0 : GHOSTTY_KEY_DIGIT_0) + Key - Qt::Key_0);
    if (Key >= Qt::Key_F1 && Key <= Qt::Key_F24)
        return GhosttyKey(GHOSTTY_KEY_F1 + Key - Qt::Key_F1);
    switch (Key) {
    case Qt::Key_Up: return GHOSTTY_KEY_ARROW_UP;
    case Qt::Key_Down: return GHOSTTY_KEY_ARROW_DOWN;
    case Qt::Key_Right: return GHOSTTY_KEY_ARROW_RIGHT;
    case Qt::Key_Left: return GHOSTTY_KEY_ARROW_LEFT;
    case Qt::Key_Insert: return GHOSTTY_KEY_INSERT;
    case Qt::Key_Delete: return GHOSTTY_KEY_DELETE;
    case Qt::Key_Home: return GHOSTTY_KEY_HOME;
    case Qt::Key_End: return GHOSTTY_KEY_END;
    case Qt::Key_PageUp: return GHOSTTY_KEY_PAGE_UP;
    case Qt::Key_PageDown: return GHOSTTY_KEY_PAGE_DOWN;
    case Qt::Key_Backspace: return GHOSTTY_KEY_BACKSPACE;
    case Qt::Key_Backtab:
    case Qt::Key_Tab: return GHOSTTY_KEY_TAB;
    case Qt::Key_Escape: return GHOSTTY_KEY_ESCAPE;
    case Qt::Key_Return: return GHOSTTY_KEY_ENTER;
    case Qt::Key_Enter: return GHOSTTY_KEY_NUMPAD_ENTER;
    case Qt::Key_Space: return GHOSTTY_KEY_SPACE;
    case Qt::Key_Minus: return GHOSTTY_KEY_MINUS;
    case Qt::Key_Equal: return GHOSTTY_KEY_EQUAL;
    case Qt::Key_QuoteLeft: return GHOSTTY_KEY_BACKQUOTE;
    case Qt::Key_Apostrophe: return GHOSTTY_KEY_QUOTE;
    case Qt::Key_BracketLeft: return GHOSTTY_KEY_BRACKET_LEFT;
    case Qt::Key_BracketRight: return GHOSTTY_KEY_BRACKET_RIGHT;
    case Qt::Key_Backslash: return GHOSTTY_KEY_BACKSLASH;
    case Qt::Key_Slash: return GHOSTTY_KEY_SLASH;
    case Qt::Key_Semicolon: return GHOSTTY_KEY_SEMICOLON;
    case Qt::Key_Comma: return GHOSTTY_KEY_COMMA;
    case Qt::Key_Period: return GHOSTTY_KEY_PERIOD;
    default: return GHOSTTY_KEY_UNIDENTIFIED;
    }
}
}

struct Terminal::State
{
    GhosttyTerminal vt{};
    GhosttyRenderState render{};
    GhosttyRenderStateRowIterator rows{};
    GhosttyRenderStateRowCells cells{};
    GhosttyKeyEncoder key{};
    GhosttyMouseEncoder mouse{};
    GhosttySearch search{};
    QString needle;
    QByteArray replies, pending;
    unsigned codePage{};
    size_t limit{};
    QSize grid, pixels;
    QVector<QVector<Cell>> screen;
    Cursor cursor;

    ~State()
    {
        if (search) ghostty_search_free(search);
        if (mouse) ghostty_mouse_encoder_free(mouse);
        if (key) ghostty_key_encoder_free(key);
        if (cells) ghostty_render_state_row_cells_free(cells);
        if (rows) ghostty_render_state_row_iterator_free(rows);
        if (render) ghostty_render_state_free(render);
        if (vt) ghostty_terminal_free(vt);
    }

    template<class T> T get(GhosttyTerminalData Data) const
    {
        T Result{};
        ghostty_terminal_get(vt, Data, &Result);
        return Result;
    }

    void invalidateSearch()
    {
        if (search)
            ghostty_search_free(std::exchange(search, nullptr));
    }

    // Ghostty frees whole pages. Hide the remainder of the oldest page.
    size_t firstRow() const
    {
        auto Count = get<size_t>(GHOSTTY_TERMINAL_DATA_SCROLLBACK_ROWS);
        return Count > limit ? Count - limit : 0;
    }

    bool allowed(const GhosttySelection& Selection) const
    {
        GhosttyPointCoordinate Point{};
        return ghostty_terminal_point_from_grid_ref(vt, &Selection.start, GHOSTTY_POINT_TAG_SCREEN, &Point) == GHOSTTY_SUCCESS
            && Point.y >= firstRow();
    }

    static void onTitle(GhosttyTerminal, void* Context)
    {
        auto& Self = *static_cast<Terminal*>(Context);
        if (!Self.titleChanged)
            return;
        const auto Title = Self.state_->get<GhosttyString>(GHOSTTY_TERMINAL_DATA_TITLE);
        QString Safe;
        for (QChar Ch : QString::fromUtf8(reinterpret_cast<const char*>(Title.ptr), qMin<size_t>(Title.len, 1024))) {
            if (Ch.category() != QChar::Other_Control && Ch.category() != QChar::Other_Format
                && Ch.category() != QChar::Separator_Line && Ch.category() != QChar::Separator_Paragraph)
                Safe += Ch;
            if (Safe.size() == 128)
                break;
        }
        if (!Safe.isEmpty() && Safe.back().isHighSurrogate())
            Safe.chop(1);
        Self.titleChanged(Safe);
    }

    static void onClipboard(GhosttyTerminal, void* Context, const GhosttyClipboardWrite* Request)
    {
        auto& Policy = static_cast<Terminal*>(Context)->clipboardWrite;
        bool Allow = false;
        if (Policy && Request->contents_len == 1) {
            const auto Bytes = Request->contents[0].data;
            if (Bytes.len <= 1024 * 1024)
                Allow = Policy(QString::fromUtf8(reinterpret_cast<const char*>(Bytes.ptr), Bytes.len));
        }
        if (Request->reply) {
            auto Reply = GHOSTTY_INIT_SIZED(GhosttyClipboardWriteReply);
            Reply.result = Allow ? GHOSTTY_CLIPBOARD_WRITE_RESULT_SUCCESS : GHOSTTY_CLIPBOARD_WRITE_RESULT_DENIED;
            Request->reply(Request, &Reply);
        }
    }
};

Terminal::Terminal(QSize Grid, int HistoryLimit, unsigned CodePage) : state_(std::make_unique<State>())
{
    auto& S = *state_;
    CPINFO Info{};
    if (!CodePage || !GetCPInfo(CodePage, &Info) || (CodePage != CP_UTF8 && Info.MaxCharSize > 2))
        throw std::invalid_argument("Unsupported terminal code page");
    S.codePage = CodePage;
    S.limit = qBound(0, HistoryLimit, 1000000);
    // Pin the delay import to the installed library before the first VT call.
    static const auto Engine = []() -> HMODULE {
        auto Path = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + '/' + layout::TerminalLibrary);
        if (GetModuleHandleW(L"ghostty-vt.dll")) return nullptr;
        return LoadLibraryExW(reinterpret_cast<LPCWSTR>(Path.utf16()), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }();
    if (!Engine) throw std::runtime_error("Cannot load Libs/ghostty-vt.dll");
    check(ghostty_terminal_new(nullptr, &S.vt, 80, 28));
    check(ghostty_render_state_new(nullptr, &S.render));
    check(ghostty_render_state_row_iterator_new(nullptr, &S.rows));
    check(ghostty_render_state_row_cells_new(nullptr, &S.cells));
    check(ghostty_key_encoder_new(nullptr, &S.key));
    check(ghostty_mouse_encoder_new(nullptr, &S.mouse));
    check(ghostty_terminal_set(S.vt, GHOSTTY_TERMINAL_OPT_USERDATA, this));
    check(ghostty_terminal_set(S.vt, GHOSTTY_TERMINAL_OPT_SCROLLBACK_MAX_LINES, &S.limit));
    check(ghostty_terminal_set(S.vt, GHOSTTY_TERMINAL_OPT_TITLE_CHANGED, reinterpret_cast<const void*>(&State::onTitle)));
    // No read callback. The terminal can never obtain local clipboard contents.
    check(ghostty_terminal_set(S.vt, GHOSTTY_TERMINAL_OPT_CLIPBOARD_WRITE, reinterpret_cast<const void*>(&State::onClipboard)));
    const GhosttyTerminalBellFn Bell = [](GhosttyTerminal, void* Context) {
        auto& Handler = static_cast<Terminal*>(Context)->bell;
        if (Handler) Handler();
    };
    const GhosttyTerminalWritePtyFn Reply = [](GhosttyTerminal, void* Context, const uint8_t* Data, size_t Length) {
        static_cast<Terminal*>(Context)->state_->replies.append(reinterpret_cast<const char*>(Data), Length);
    };
    check(ghostty_terminal_set(S.vt, GHOSTTY_TERMINAL_OPT_BELL, reinterpret_cast<const void*>(Bell)));
    check(ghostty_terminal_set(S.vt, GHOSTTY_TERMINAL_OPT_WRITE_PTY, reinterpret_cast<const void*>(Reply)));
    if (!Resize(Grid))
        throw std::invalid_argument("Invalid terminal size");
}

Terminal::~Terminal() = default;

bool Terminal::Resize(QSize Grid, QSize CellPixels)
{
    auto& S = *state_;
    if (Grid.isEmpty() || Grid.width() > 1024 || Grid.height() > 512 || CellPixels.isEmpty()
        || CellPixels.width() > 1024 || CellPixels.height() > 1024)
        return false;
    S.invalidateSearch();
    if (ghostty_terminal_resize(S.vt, Grid.width(), Grid.height(), CellPixels.width(), CellPixels.height()) != GHOSTTY_SUCCESS)
        return false;
    S.grid = Grid;
    S.pixels = CellPixels;
    S.screen.resize(Grid.height());
    for (auto& Row : S.screen)
        Row.resize(Grid.width());
    return true;
}

void Terminal::Feed(QByteArrayView Bytes)
{
    if (Bytes.isEmpty()) return;
    auto& S = *state_;
    S.invalidateSearch();
    if (S.codePage == CP_UTF8) {
        ghostty_terminal_vt_write(S.vt, reinterpret_cast<const uint8_t*>(Bytes.data()), Bytes.size());
        return;
    }
    S.pending.append(Bytes);
    int Count = 0;
    while (Count < S.pending.size()) {
        if (IsDBCSLeadByteEx(S.codePage, BYTE(S.pending[Count]))) {
            if (Count + 1 == S.pending.size()) break;
            ++Count;
        }
        ++Count;
    }
    if (!Count) return;
    QString Text(Count, Qt::Uninitialized);
    Text.resize(MultiByteToWideChar(S.codePage, 0, S.pending.constData(), Count, reinterpret_cast<wchar_t*>(Text.data()), Count));
    S.pending.remove(0, Count);
    const auto Utf8 = Text.toUtf8();
    ghostty_terminal_vt_write(S.vt, span(Utf8).ptr, Utf8.size());
}

QByteArray Terminal::TakeReplies() { return std::exchange(state_->replies, {}); }
QSize Terminal::Grid() const { return state_->grid; }
Cursor Terminal::Caret() const { return state_->cursor; }
const QVector<Cell>& Terminal::Row(int Y) const { return state_->screen.at(Y); }
bool Terminal::Alternate() const { return state_->get<GhosttyTerminalScreen>(GHOSTTY_TERMINAL_DATA_ACTIVE_SCREEN) == GHOSTTY_TERMINAL_SCREEN_ALTERNATE; }
bool Terminal::MouseTracking() const { return state_->get<bool>(GHOSTTY_TERMINAL_DATA_MOUSE_TRACKING); }
int Terminal::History() const { return int(qMin(state_->limit, state_->get<size_t>(GHOSTTY_TERMINAL_DATA_SCROLLBACK_ROWS))); }

QVector<int> Terminal::Refresh()
{
    auto& S = *state_;
    QVector<int> Dirty;
    auto Bar = S.get<GhosttyTerminalScrollbar>(GHOSTTY_TERMINAL_DATA_SCROLLBAR);
    if (Bar.offset < S.firstRow()) {
        GhosttyTerminalScrollViewport Pos{GHOSTTY_TERMINAL_SCROLL_VIEWPORT_ROW};
        Pos.value.row = S.firstRow();
        ghostty_terminal_scroll_viewport(S.vt, Pos);
    }
    if (ghostty_render_state_update(S.render, S.vt) != GHOSTTY_SUCCESS) return {};
    auto Caret = GHOSTTY_INIT_SIZED(GhosttyRenderStateCursor);
    auto Palette = GHOSTTY_INIT_SIZED(GhosttyRenderStateColors);
    ghostty_render_state_get(S.render, GHOSTTY_RENDER_STATE_DATA_CURSOR, &Caret);
    ghostty_render_state_get(S.render, GHOSTTY_RENDER_STATE_DATA_COLORS, &Palette);
    S.cursor = {{int(Caret.viewport_x) - int(Caret.wide_tail), Caret.viewport_y},
        Cursor::Shape(Caret.visual_style), Caret.visible && Caret.viewport_has_value, Caret.blinking};
    ghostty_render_state_get(S.render, GHOSTTY_RENDER_STATE_DATA_ROW_ITERATOR, &S.rows);
    uint16_t Y{};
    while (ghostty_render_state_row_iterator_next_dirty(S.rows, &Y)) {
        ghostty_render_state_row_get(S.rows, GHOSTTY_RENDER_STATE_ROW_DATA_CELLS, &S.cells);
        auto& Row = S.screen[Y];
        int X = 0;
        while (X < Row.size() && ghostty_render_state_row_cells_next(S.cells))
            Row[X++] = readCell(S.cells, Palette);
        Dirty.append(Y);
    }
    ghostty_render_state_clean(S.render);
    return Dirty;
}

void Terminal::Scroll(int Lines)
{
    GhosttyTerminalScrollViewport Pos{GHOSTTY_TERMINAL_SCROLL_VIEWPORT_DELTA};
    Pos.value.delta = Lines;
    ghostty_terminal_scroll_viewport(state_->vt, Pos);
}

void Terminal::Bottom()
{
    ghostty_terminal_scroll_viewport(state_->vt, {GHOSTTY_TERMINAL_SCROLL_VIEWPORT_BOTTOM});
}

void Terminal::Clear()
{
    ClearSelection();
    Feed("\x1b[2J\x1b[H");
}

bool Terminal::Select(QPoint First, QPoint Last)
{
    if (!QRect(QPoint(), Grid()).contains(First) || !QRect(QPoint(), Grid()).contains(Last)) return false;
    const QPoint Top(0, ViewportTop());
    return SelectRows(First + Top, Last + Top);
}

int Terminal::ViewportTop() const
{
    return int(state_->get<GhosttyTerminalScrollbar>(GHOSTTY_TERMINAL_DATA_SCROLLBAR).offset);
}

bool Terminal::SelectRows(QPoint First, QPoint Last)
{
    auto Ref = [this](QPoint P, GhosttyGridRef& Out) {
        if (P.x() < 0 || P.x() >= Grid().width() || P.y() < 0 || size_t(P.y()) < state_->firstRow()) return false;
        GhosttyPoint Point{GHOSTTY_POINT_TAG_SCREEN};
        Point.value.coordinate = {uint16_t(P.x()), uint32_t(P.y())};
        return ghostty_terminal_grid_ref(state_->vt, Point, &Out) == GHOSTTY_SUCCESS;
    };
    GhosttySelection Sel{};
    if (First.y() > Last.y() || (First.y() == Last.y() && First.x() > Last.x()))
        std::swap(First, Last);
    return Ref(First, Sel.start) && Ref(Last, Sel.end)
        && ghostty_terminal_set(state_->vt, GHOSTTY_TERMINAL_OPT_SELECTION, &Sel) == GHOSTTY_SUCCESS;
}

void Terminal::ClearSelection()
{
    ghostty_terminal_set(state_->vt, GHOSTTY_TERMINAL_OPT_SELECTION, nullptr);
}

QString Terminal::Copy() const
{
    GhosttySelection Sel{};
    GhosttyFormatter Formatter{};
    if (ghostty_terminal_get(state_->vt, GHOSTTY_TERMINAL_DATA_SELECTION, &Sel) != GHOSTTY_SUCCESS
        || !state_->allowed(Sel) || ghostty_formatter_terminal_new(nullptr, &Formatter, state_->vt) != GHOSTTY_SUCCESS)
        return {};
    auto Cleanup = qScopeGuard([Formatter] { ghostty_formatter_free(Formatter); });
    if (ghostty_formatter_set(Formatter, GHOSTTY_FORMATTER_OPT_SELECTION, &Sel) != GHOSTTY_SUCCESS)
        return {};
    uint8_t* Data{};
    size_t Length{};
    if (ghostty_formatter_format_alloc(Formatter, nullptr, &Data, &Length) != GHOSTTY_SUCCESS)
        return {};
    QString Text = QString::fromUtf8(reinterpret_cast<const char*>(Data), Length);
    ghostty_free(nullptr, Data, Length);
    return Text;
}

bool Terminal::Find(const QString& Needle, bool Previous)
{
    auto& S = *state_;
    ClearSelection();
    if (Needle.isEmpty()) return false;
    if (!S.search || S.needle != Needle) {
        S.invalidateSearch();
        S.needle = Needle;
        auto Text = Needle.toUtf8();
        auto View = span(Text);
        if (ghostty_search_new(nullptr, &S.search, S.vt) != GHOSTTY_SUCCESS
            || ghostty_search_set(S.search, GHOSTTY_SEARCH_OPT_NEEDLE, &View) != GHOSTTY_SUCCESS
            || ghostty_search_run(S.search) != GHOSTTY_SUCCESS) {
            S.invalidateSearch();
            return false;
        }
    }
    GhosttySelection Sel{};
    size_t Count{};
    ghostty_search_get(S.search, GHOSTTY_SEARCH_DATA_TOTAL_MATCHES, &Count);
    for (size_t I = 0; I < Count; ++I) {
        if (Previous) ghostty_search_select_prev(S.search);
        else ghostty_search_select_next(S.search);
        if (ghostty_search_get(S.search, GHOSTTY_SEARCH_DATA_SELECTED_MATCH, &Sel) == GHOSTTY_SUCCESS && S.allowed(Sel))
            return ghostty_terminal_set(S.vt, GHOSTTY_TERMINAL_OPT_SELECTION, &Sel) == GHOSTTY_SUCCESS;
    }
    return false;
}

QByteArray Terminal::Key(int QtKey, Qt::KeyboardModifiers Mods, QString Text, bool Release, bool Repeat)
{
    auto& S = *state_;
    GhosttyKeyEvent Event{};
    if (ghostty_key_event_new(nullptr, &Event) != GHOSTTY_SUCCESS) return {};
    auto Cleanup = qScopeGuard([Event] { ghostty_key_event_free(Event); });
    ghostty_key_encoder_set_from_terminal(S.key, S.vt);
    ghostty_key_event_set_key(Event, keyCode(QtKey, Mods.testFlag(Qt::KeypadModifier)));
    ghostty_key_event_set_action(Event, Release ? GHOSTTY_KEY_ACTION_RELEASE : Repeat ? GHOSTTY_KEY_ACTION_REPEAT : GHOSTTY_KEY_ACTION_PRESS);
    ghostty_key_event_set_mods(Event, modifiers(Mods));
    if (QtKey >= 32 && QtKey <= 126)
        ghostty_key_event_set_unshifted_codepoint(Event, QChar(QtKey).toLower().unicode());
    auto Utf8 = Text.toUtf8();
    if (!Text.isEmpty() && Text.front().isPrint())
        ghostty_key_event_set_utf8(Event, span(Utf8));
    uint8_t Buffer[512];
    size_t Length{};
    if (ghostty_key_encoder_encode(S.key, Event, Buffer, sizeof Buffer, &Length) != GHOSTTY_SUCCESS)
        return {};
    auto Bytes = QByteArray(reinterpret_cast<char*>(Buffer), Length);
    return S.codePage == CP_UTF8 ? Bytes : Encode(QString::fromUtf8(Bytes));
}

QByteArray Terminal::Mouse(MouseAction Action, Button Which, QPoint Pixel, Qt::KeyboardModifiers Mods)
{
    auto& S = *state_;
    GhosttyMouseEvent Event{};
    if (ghostty_mouse_event_new(nullptr, &Event) != GHOSTTY_SUCCESS) return {};
    auto Cleanup = qScopeGuard([Event] { ghostty_mouse_event_free(Event); });
    ghostty_mouse_encoder_set_from_terminal(S.mouse, S.vt);
    GhosttyMouseEncoderSize Size{sizeof(GhosttyMouseEncoderSize),
        uint32_t(S.grid.width() * S.pixels.width()), uint32_t(S.grid.height() * S.pixels.height()),
        uint32_t(S.pixels.width()), uint32_t(S.pixels.height())};
    ghostty_mouse_encoder_set(S.mouse, GHOSTTY_MOUSE_ENCODER_OPT_SIZE, &Size);
    bool Pressed = Which != Button::None && Action != MouseAction::Release;
    ghostty_mouse_encoder_set(S.mouse, GHOSTTY_MOUSE_ENCODER_OPT_ANY_BUTTON_PRESSED, &Pressed);
    ghostty_mouse_event_set_action(Event, GhosttyMouseAction(Action));
    if (Which != Button::None)
        ghostty_mouse_event_set_button(Event, GhosttyMouseButton(Which));
    ghostty_mouse_event_set_mods(Event, modifiers(Mods));
    ghostty_mouse_event_set_position(Event, {float(Pixel.x()), float(Pixel.y())});
    uint8_t Buffer[128];
    size_t Length{};
    if (ghostty_mouse_encoder_encode(S.mouse, Event, Buffer, sizeof Buffer, &Length) != GHOSTTY_SUCCESS)
        return {};
    return QByteArray(reinterpret_cast<char*>(Buffer), Length);
}

QByteArray Terminal::Encode(const QString& Text) const
{
    if (state_->codePage == CP_UTF8) return Text.toUtf8();
    QByteArray Bytes(Text.size() * 2, Qt::Uninitialized);
    Bytes.resize(WideCharToMultiByte(state_->codePage, 0, reinterpret_cast<const wchar_t*>(Text.utf16()),
        Text.size(), Bytes.data(), Bytes.size(), nullptr, nullptr));
    return Bytes;
}

bool Terminal::NeedsConfirmation(const QString& Text)
{
    auto Bytes = Text.toUtf8();
    return Text.contains('\r') || Text.contains('\n') || !ghostty_paste_is_safe(Bytes.data(), Bytes.size());
}

QByteArray Terminal::Paste(const QString& Text) const
{
    GhosttyTerminalModeConfig Mode{GHOSTTY_MODE_BRACKETED_PASTE};
    ghostty_terminal_get(state_->vt, GHOSTTY_TERMINAL_DATA_MODE, &Mode);
    auto Bytes = Encode(Text);
    QByteArray Result(Bytes.size() * 2 + 16, Qt::Uninitialized);
    size_t Length{};
    if (ghostty_paste_encode(Bytes.data(), Bytes.size(), Mode.value, reinterpret_cast<uint8_t*>(Result.data()), Result.size(), &Length) != GHOSTTY_SUCCESS)
        return {};
    Result.resize(Length);
    return Result;
}
}
