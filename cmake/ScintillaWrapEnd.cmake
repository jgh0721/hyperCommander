# Build a private core copy: a wrap boundary has one byte position but two
# screen positions. Keep the upstream checkout untouched and fail if any
# replacement stops matching when Scintilla is upgraded.
set(MV_SCINTILLA_CORE_ROOT "${CMAKE_CURRENT_BINARY_DIR}/scintilla-core")
file(MAKE_DIRECTORY "${MV_SCINTILLA_CORE_ROOT}")
file(GLOB _coreFiles CONFIGURE_DEPENDS "${MV_SCINTILLA_ROOT}/src/*")
foreach(_source IN LISTS _coreFiles)
    if(NOT IS_DIRECTORY "${_source}")
        get_filename_component(_name "${_source}" NAME)
        if(NOT _name MATCHES "^(EditView\\.h|Selection\\.h|Selection\\.cxx|Editor\\.cxx|EditView\\.cxx|CellBuffer\\.cxx|Document\\.cxx|PositionCache\\.h|PositionCache\\.cxx|UndoHistory\\.h|UndoHistory\\.cxx)$")
            configure_file("${_source}" "${MV_SCINTILLA_CORE_ROOT}/${_name}" COPYONLY)
        endif()
    endif()
endforeach()

macro(mrst_wrap_replace before after)
    string(FIND "${_text}" "${before}" _offset)
    if(_offset EQUAL -1)
        message(FATAL_ERROR "Scintilla wrap-end patch no longer matches ${_name}")
    endif()
    string(REPLACE "${before}" "${after}" _text "${_text}")
endmacro()

foreach(_name EditView.h Selection.h Selection.cxx Editor.cxx EditView.cxx CellBuffer.cxx Document.cxx PositionCache.h PositionCache.cxx UndoHistory.h UndoHistory.cxx)
    set(_source "${MV_SCINTILLA_ROOT}/src/${_name}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_source}")
    file(READ "${_source}" _text)
    string(REPLACE "\r\n" "\n" _text "${_text}")
    if(_name STREQUAL "EditView.h")
        mrst_wrap_replace("bool imeCaretBlockOverride;" [=[bool imeCaretBlockOverride;
	// Per-view options. Zero leaves non-HyperEditor Scintilla clients unchanged.
	int hcCaretShape = 0;
	int hcCaretThickness = 1;
	int hcHangul = 0;]=])
    elseif(_name STREQUAL "CellBuffer.cxx")
        if(MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
            mrst_wrap_replace([=[#include "CellBuffer.h"]=] [=[#include "CellBuffer.h"
#include "LineEndScan.hpp"]=])
            mrst_wrap_replace([=[	if (ptr < end) {
		constexpr size_t byteTableSize]=] [=[	if (utf8LineEnds == LineEndType::Default && end - ptr >= hc::scintilla::LineScanBlockSize) {
		ptr = hc::scintilla::ScanLineStarts(ptr, end, s, position, positions, nPositions,
			[&](size_t count) {
				plv->InsertLines(lineInsert, positions, count, atLineStart);
				lineInsert += count;
			});
	}
	if (ptr < end) {
		constexpr size_t byteTableSize]=])
        endif()
    elseif(_name STREQUAL "Document.cxx" AND MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
        mrst_wrap_replace([=[#include "Document.h"]=] [=[#include "Document.h"
#include "BraceScan.hpp"
#include "AsciiPositions.hpp"
#include "ReverseSearch.hpp"]=])
        mrst_wrap_replace([=[	for (Sci::Position i = cb.LineStart(line); i < pos;) {
		const char ch = cb.CharAt(i);]=] [=[	const auto text = cb.AllView();
	for (Sci::Position i = cb.LineStart(line); i < pos;) {
		const auto run = hc::scintilla::PlainAsciiRun(text, i, pos, true);
		if (run) { column += run; i += run; continue; }
		const char ch = cb.CharAt(i);]=])
        mrst_wrap_replace([=[	while (i < endPos) {
		count++;
		const Sci::Position next = NextPosition(i, 1);]=] [=[	const auto text = cb.AllView();
	while (i < endPos) {
		const auto run = hc::scintilla::PlainAsciiRun(text, i, endPos, false);
		if (run) { count += run; i += run; continue; }
		count++;
		const Sci::Position next = NextPosition(i, 1);]=])
        mrst_wrap_replace([=[		if (forward && ((0 == dbcsCodePage)]=] [=[		if (!forward && (dbcsCodePage == 0 || (dbcsCodePage == CpUtf8 && !UTF8IsTrailByte(charStartSearch)))) {
			const std::string_view needle(search, lengthFind);
			return hc::scintilla::FindPreviousLiteral(cbView, endPos, limitPos, needle,
				hc::scintilla::SelectEndpointMask(), [&](Sci::Position at) noexcept {
					return SplitMatch(cbView, at, needle) && MatchesWordOptions(word, wordStart, at, lengthFind);
				});
		}
		if (forward && ((0 == dbcsCodePage)]=])
        mrst_wrap_replace([=[	while ((position >= 0) && (position < LengthNoExcept())) {
		const unsigned char chAtPos = CharAt(position);
		if (AnyOf(chAtPos, chBrace, chSeek)) {
			if (((position > GetEndStyled()) || (StyleIndexAt(position) == styBrace)) &&
				(chAtPos <= maxSafeChar || position == MovePositionOutsideChar(position, direction, false))) {
				depth += (chAtPos == chBrace) ? 1 : -1;
				if (depth == 0)
					return position;
			}
		}
		position += direction;
	}
	return -1;]=] [=[	if (position < 0 || position >= LengthNoExcept())
		return -1;
	const auto matches = [&](Sci::Position at, unsigned char ch) noexcept {
		if ((at > GetEndStyled() || StyleIndexAt(at) == styBrace) &&
			(ch <= maxSafeChar || at == MovePositionOutsideChar(at, direction, false))) {
			depth += ch == chBrace ? 1 : -1;
			return depth == 0;
		}
		return false;
	};
	// Adjacent pairs need neither a split view nor vector dispatch.
	const unsigned char first = CharAt(position);
	if (AnyOf(first, chBrace, chSeek) && matches(position, first))
		return position;
	position += direction;
	const SplitView view = cb.AllView();
	return direction > 0 ? hc::scintilla::FindBrace<true>(view, position, chBrace, chSeek, matches)
		: hc::scintilla::FindBrace<false>(view, position, chBrace, chSeek, matches);]=])
    elseif(_name STREQUAL "PositionCache.h" AND MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
        mrst_wrap_replace([=[	XYPOSITION characterWidthMean = 0.0;]=] [=[	XYPOSITION characterWidthMean = 0.0;
	size_t positionCapacity = 0;]=])
        mrst_wrap_replace([=[	void ClearPositions();]=] [=[	void ClearPositions();
	void UseUniformPositions(XYPOSITION advance) noexcept;]=])
        mrst_wrap_replace([=[class BreakFinder {]=] [=[class BreakFinder {
	bool skipGraphicRuns = false;]=])
    elseif(_name STREQUAL "PositionCache.cxx" AND MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
        mrst_wrap_replace([=[#include "PositionCache.h"]=] [=[#include "PositionCache.h"
#include "AsciiPositions.hpp"]=])
        mrst_wrap_replace([=[	positions = std::make_unique<XWidth[]>(size);]=] [=[	positions.reset();
	positionCapacity = size;]=])
        mrst_wrap_replace([=[	std::fill(&positions[0], &positions[size], 0.0f);]=] [=[	if (!positions)
		positions = std::make_unique_for_overwrite<XWidth[]>(positionCapacity);
	std::fill_n(positions.get(), size, 0.0f);]=])
        mrst_wrap_replace([=[	return positions[index] + (characterWidthMean * static_cast<XYPOSITION>(index));]=]
            [=[	return (positions ? positions[index] : 0.0f) + (characterWidthMean * static_cast<XYPOSITION>(index));]=])
        mrst_wrap_replace([=[void LineLayout::ClearPositions() {]=] [=[void LineLayout::UseUniformPositions(XYPOSITION advance) noexcept {
	SetSize(static_cast<size_t>(maxLineLength) + 2);
	SetWidthMean(advance);
}

void LineLayout::ClearPositions() {]=])
        mrst_wrap_replace([=[	// Search for first visible break]=] [=[	if (lineRange.Last() - lineRange.First() >= 8192) {
		skipGraphicRuns = true;
		for (unsigned ch = ' '; ch <= '~'; ++ch)
			if (preprs->MayContain(static_cast<unsigned char>(ch))) { skipGraphicRuns = false; break; }
	}
	// Search for first visible break]=])
        mrst_wrap_replace([=[	// Now back to a style break]=] [=[	// Skip whole blocks of identical style, preserving the exact original break for shaping.
	while (nextBreak - lineRange.First() >= 32 &&
		!std::memcmp(ll->styles.get() + nextBreak - 32, ll->styles.get() + nextBreak - 31, 32))
		nextBreak -= 32;
	// Now back to a style break]=])
        mrst_wrap_replace([=[			nextBreak += charWidth;
		}

		const int lengthSegment]=] [=[			nextBreak += charWidth;
			if (skipGraphicRuns && saeNext - nextBreak >= 16)
				nextBreak += hc::scintilla::GraphicStyleRun(ll->chars.get() + nextBreak,
					ll->styles.get() + nextBreak, ll->styles[nextBreak - 1], saeNext - nextBreak);
		}

		const int lengthSegment]=])
        mrst_wrap_replace([=[        const auto space = std::find_if(text.begin()]=] [=[        // For unspaced ASCII ending with a letter or digit, UTF-8 SafeSegment discards exactly its last base character.
        if (encodingFamily == EncodingFamily::unicode && IsAlphaNumeric(text.back()) && hc::scintilla::IsGraphicAscii(text, false)) {
            lengthSegment = lengthEachSubdivision - 1;
        } else {
        const auto space = std::find_if(text.begin()]=])
        mrst_wrap_replace([=[? space - text.begin() : pdoc->SafeSegment(text));]=] [=[? space - text.begin() : pdoc->SafeSegment(text));
        }]=])
        # Reuse multi-megabyte layout buffers across adjacent keystrokes on the same long line.
        mrst_wrap_replace([=[const size_t lineAllocation = maxLineLength_ + 1;]=] [=[if (maxLineLength_ >= 8192 && maxLineLength_ <= 0x7ffff000)
			maxLineLength_ = (maxLineLength_ + 1023) & ~1023;
		const size_t lineAllocation = static_cast<size_t>(maxLineLength_) + 1;]=])
        # XPositions stores offsets from index * mean. Equal measured widths therefore need only zero offsets.
        mrst_wrap_replace([=[	XYPOSITION widthAccurate = 0.0;]=] [=[	if (numCharsInLine >= 8192 && !std::memchr(chars.get(), '\t', numCharsInLine)) {
		const XWidth *widths = PositionsFor(0);
		const XWidth first = widths[0];
		if (std::all_of(widths + 1, widths + numCharsInLine, [first](XWidth width) { return width == first; })) {
			SetWidthMean(first);
			Clear(static_cast<size_t>(numCharsInLine) + 1);
			if (numCharsBeforeEOL > 0 && chars[numCharsBeforeEOL-1] != ' ' && vstyle.styles[styles[numCharsBeforeEOL-1]].italic)
				SetPosition(numCharsInLine, static_cast<XYPOSITION>(first) * numCharsInLine + vstyle.lastSegItalicsOffset);
			return;
		}
	}
	XYPOSITION widthAccurate = 0.0;]=])
        mrst_wrap_replace([=[		if (AllGraphicASCII(sv)) {]=] [=[		if (sv.size() >= 16) {
			if (hc::scintilla::MeasureAsciiPositions(sv, style.monospaceCharacterWidth, positions))
				return;
		} else if (AllGraphicASCII(sv)) {]=])
    elseif(_name STREQUAL "UndoHistory.h")
        # Deleted text moves to file mappings when it is large (FileBackedScrapStack.h).
        mrst_wrap_replace([=[class ScrapStack {
	std::string stack;
	size_t current = 0;
public:
	void Clear() noexcept;
	const char *Push(const char *text, size_t length);
	void SetCurrent(size_t position) noexcept;
	void MoveForward(size_t length) noexcept;
	void MoveBack(size_t length) noexcept;
	[[nodiscard]] const char *CurrentText() const noexcept;
	[[nodiscard]] const char *TextAt(size_t position) const noexcept;
};]=] [=[class ScrapStack;]=])
    elseif(_name STREQUAL "UndoHistory.cxx")
        mrst_wrap_replace([=[#include "UndoHistory.h"]=] [=[#include "UndoHistory.h"
#include "FileBackedScrapStack.h"]=])
        mrst_wrap_replace([=[void ScrapStack::Clear() noexcept {
	stack.clear();
	current = 0;
}

const char *ScrapStack::Push(const char *text, size_t length) {
	if (current < stack.length()) {
		stack.resize(current);
	}
	stack.append(text, length);
	current = stack.length();
	return stack.data() + current - length;
}

void ScrapStack::SetCurrent(size_t position) noexcept {
	current = position;
}

void ScrapStack::MoveForward(size_t length) noexcept {
	if ((current + length) <= stack.length()) {
		current += length;
	}
}

void ScrapStack::MoveBack(size_t length) noexcept {
	if (current >= length) {
		current -= length;
	}
}

const char *ScrapStack::CurrentText() const noexcept {
	return stack.data() + current;
}

const char *ScrapStack::TextAt(size_t position) const noexcept {
	return stack.data() + position;
}

]=] "")
        # The text of one action is contiguous, but it may begin in an earlier block than the current position.
        mrst_wrap_replace([=[acta.data = scraps->CurrentText() - acta.lenData;]=] [=[acta.data = scraps->TextBefore(acta.lenData);]=])
    elseif(_name STREQUAL "Selection.h")
        # Wrap affinity only affects drawing. Range comparisons still use the document position and virtual space.
        mrst_wrap_replace([=[	auto operator<=>(const SelectionPosition &) const = default;]=] [=[
	[[nodiscard]] constexpr bool operator==(const SelectionPosition &other) const noexcept {
		return position == other.position && virtualSpace == other.virtualSpace;
	}
	[[nodiscard]] constexpr auto operator<=>(const SelectionPosition &other) const noexcept {
		if (const auto order = position <=> other.position; order != 0)
			return order;
		return virtualSpace <=> other.virtualSpace;
	}]=])
        mrst_wrap_replace([=[Sci::Position virtualSpace = 0;]=] [=[Sci::Position virtualSpace = 0;
	bool atWrapEnd = false;]=])
        mrst_wrap_replace([=[	explicit SelectionPosition(std::string_view &sv);]=] [=[	explicit SelectionPosition(std::string_view &sv);
	bool AtWrapEnd() const noexcept { return atWrapEnd; }
	void SetWrapEnd(bool value) noexcept { atWrapEnd = value; }]=])
        mrst_wrap_replace([=[		position = 0;]=] [=[		atWrapEnd = false;
		position = 0;]=])
        mrst_wrap_replace([=[		position = position_;]=] [=[		atWrapEnd = false;
		position = position_;]=])
        mrst_wrap_replace([=[		position = position + increment;]=] [=[		atWrapEnd = false;
		position = position + increment;]=])
    elseif(_name STREQUAL "Selection.cxx")
        mrst_wrap_replace([=[bool moveForEqual) noexcept {
	if (insertion)]=] [=[bool moveForEqual) noexcept {
	atWrapEnd = false;
	if (insertion)]=])
    elseif(_name STREQUAL "Editor.cxx")
        # ScrollTo updates the scrollbar and clears any pending wrap target.
        # Keep the requested document row through the subsequent idle wrapping pass.
        mrst_wrap_replace([=[	case Message::ScrollVertical:
		if (Wrapping()) {
			scrollToAfterWrap = { LineFromUPtr(wParam), lParam };
		} else {
			scrollToAfterWrap.reset();
		}
		ScrollTo(pcs->DisplayFromDocSub(LineFromUPtr(wParam), lParam));]=]
            [=[	case Message::ScrollVertical:
		ScrollTo(pcs->DisplayFromDocSub(LineFromUPtr(wParam), lParam));
		if (Wrapping()) {
			scrollToAfterWrap = { LineFromUPtr(wParam), lParam };
		} else {
			scrollToAfterWrap.reset();
		}]=])
        mrst_wrap_replace([=[return LocationFromPosition(SelectionPosition(pos), pe);]=] [=[return LocationFromPosition(pos == sel.MainCaret() ? sel.RangeMain().caret : SelectionPosition(pos), pe);]=])
        mrst_wrap_replace([=[		Point::FromInts(lastX - xOffset, static_cast<int>(newY)), false, false, UserVirtualSpace());

	if (direction < 0) {]=] [=[		Point::FromInts(lastX - xOffset, static_cast<int>(newY)), false, false, UserVirtualSpace());

	// A hit at the end of a wrapped row shares its document position with
	// the next row's start. Retain the target row instead of backing up over
	// its final character. Use SelectionPosition to avoid main-caret affinity.
	if (LocationFromPosition(posNew).y > static_cast<XYPOSITION>(newY)) {
		SelectionPosition wrapEnd = posNew;
		wrapEnd.SetVirtualSpace(0);
		wrapEnd.SetWrapEnd(true);
		if (LocationFromPosition(wrapEnd).y == static_cast<XYPOSITION>(newY))
			return wrapEnd;
	}

	if (direction < 0) {]=])
        mrst_wrap_replace([=[	case Message::CharRightExtend:
		if (FlagSet(virtualSpaceOptions, VirtualSpace::UserAccessible)]=] [=[	case Message::CharRightExtend:
		if (spCaret.AtWrapEnd()) {
			spCaret.SetWrapEnd(false);
			return spCaret;
		}
		if (FlagSet(virtualSpaceOptions, VirtualSpace::UserAccessible)]=])
        mrst_wrap_replace([=[		return SelectionPosition(StartEndDisplayLine(spCaret.Position(), false));]=] [=[	{
		// Include the final character, retaining the preceding screen row.
		const Sci::Position probe = spCaret.AtWrapEnd()
			? pdoc->NextPosition(spCaret.Position(), -1) : spCaret.Position();
		const Sci::Position end = StartEndDisplayLine(probe, false);
		const bool wrapped = end < pdoc->LineEndPosition(probe);
		SelectionPosition result(wrapped ? pdoc->NextPosition(end, 1) : end);
		result.SetWrapEnd(wrapped);
		return result;
	}]=])
        mrst_wrap_replace([=[return SelectionPosition(StartEndDisplayLine(spCaret.Position(), true));]=] [=[return SelectionPosition(StartEndDisplayLine(spCaret.AtWrapEnd()
			? pdoc->NextPosition(spCaret.Position(), -1) : spCaret.Position(), true));]=])
    elseif(_name STREQUAL "EditView.cxx")
        # Only a block in the active mode belongs inside a forward selection.
        mrst_wrap_replace("if ((vsDraw.DrawCaretInsideSelection(model.inOverstrike, imeCaretBlockOverride)) &&"
            "if ((!hcCaretShape || hcCaretShape == 3 || imeCaretBlockOverride) && vsDraw.DrawCaretInsideSelection(model.inOverstrike, imeCaretBlockOverride) &&")
        # Only change the painting, never the insertion mode or the document.
        mrst_wrap_replace([=[const ViewStyle::CaretShape caretShape = drawDrag ? ViewStyle::CaretShape::line :
					vsDraw.CaretShapeForMode(model.inOverstrike, mainCaret);]=] [=[auto caretShape = drawDrag ? ViewStyle::CaretShape::line :
					vsDraw.CaretShapeForMode(model.inOverstrike, mainCaret);
				if (!drawDrag && hcCaretShape) {
					if (hcHangul == 3) continue; // underline only
					if (hcHangul == 1) caretShape = ViewStyle::CaretShape::line;
					else if (hcHangul == 2) caretShape = ViewStyle::CaretShape::block;
					else if (hcCaretShape == 1) caretShape = ViewStyle::CaretShape::line;
					else if (hcCaretShape == 2) caretShape = ViewStyle::CaretShape::bar;
				}]=])
        mrst_wrap_replace("rcCaret.top = rcCaret.bottom - 2;" "rcCaret.top = rcCaret.bottom - (hcCaretShape ? hcCaretThickness : 2);")
        mrst_wrap_replace([=[/* Line caret */
					rcCaret.left = std::round(xposCaret - caretWidthOffset);
					rcCaret.right = rcCaret.left + vsDraw.caret.width;]=] [=[/* Line caret */
					rcCaret.left = std::round(xposCaret - caretWidthOffset);
					rcCaret.right = rcCaret.left + (hcHangul == 1 ? 1 : hcCaretShape ? hcCaretThickness : vsDraw.caret.width);]=])
        if(MSVC AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
            mrst_wrap_replace([=[#include "EditView.h"]=] [=[#include "EditView.h"
#include "AsciiPositions.hpp"]=])
            # Style-clock checks can run more than once per keystroke. Compare the same characters and
            # style bytes in blocks when the visible text does not need case conversion.
            mrst_wrap_replace([=[			for (Sci::Position numCharsInLine = 0; numCharsInLine < lineLength; numCharsInLine++) {]=] [=[			if (lineLength >= 8192 && !vstyle.someStylesForceCase) {
				std::array<char, 4096> text;
				std::array<unsigned char, 4096> styles;
				for (Sci::Position offset = 0; allSame && offset < lineLength; offset += text.size()) {
					const auto count = std::min<Sci::Position>(lineLength - offset, text.size());
					model.pdoc->GetCharRange(text.data(), posLineStart + offset, count);
					model.pdoc->GetStyleRange(styles.data(), posLineStart + offset, count);
					allSame = !std::memcmp(text.data(), ll->chars.get() + offset, count) &&
						!std::memcmp(styles.data(), ll->styles.get() + offset, count);
				}
			} else for (Sci::Position numCharsInLine = 0; allSame && numCharsInLine < lineLength; numCharsInLine++) {]=])
            mrst_wrap_replace([=[		ll->ClearPositions();]=] [=[		// Allocate per-byte positions only for lines that actually need shaping.]=])
            mrst_wrap_replace([=[		ll->CalculatePositions(line, *this, vstyle);]=] [=[		if (!implicitPositions)
			ll->CalculatePositions(line, *this, vstyle);]=])
            mrst_wrap_replace([=[		if (singlesState == SinglesState::valid) {
			while (bfLayout.More())]=] [=[		const Style &firstStyle = vstyle.styles[ll->styles[0]];
		// Syntax colours may change within a line without changing any glyph advances.
		bool uniform = numCharsInLine >= 8192 && firstStyle.visible && firstStyle.monospaceASCII &&
			firstStyle.spaceWidth == firstStyle.monospaceCharacterWidth &&
			hc::scintilla::IsGraphicAscii(std::string_view(ll->chars.get(), numCharsInLine));
		if (uniform) {
			for (unsigned char ch = ' '; ch <= '~'; ++ch) {
				if (model.reprs->MayContain(ch)) { uniform = false; break; }
			}
		}
		const unsigned char *styles = ll->styles.get();
		if (uniform && std::memcmp(styles, styles + 1, numCharsInLine - 1)) {
			// Keep shaped, invisible and differently sized runs on the segment path.
			std::array<bool, 256> sameWidth {};
			const size_t count = std::min(sameWidth.size(), vstyle.styles.size());
			for (size_t i = 0; i < count; ++i) {
				const Style &style = vstyle.styles[i];
				sameWidth[i] = style.visible && style.monospaceASCII &&
					style.spaceWidth == firstStyle.monospaceCharacterWidth &&
					style.monospaceCharacterWidth == firstStyle.monospaceCharacterWidth;
			}
			uniform = std::all_of(styles, styles + numCharsInLine,
				[&sameWidth](unsigned char style) { return sameWidth[style]; });
		}
		const bool implicitPositions = uniform && (numCharsBeforeEOL == 0 ||
			!vstyle.styles[styles[numCharsBeforeEOL-1]].italic);
		if (implicitPositions)
			ll->UseUniformPositions(static_cast<XWidth>(firstStyle.monospaceCharacterWidth));
		else
			ll->ClearPositions();
		if (uniform) {
			if (!implicitPositions)
				std::fill_n(ll->PositionsFor(0), numCharsInLine, static_cast<XWidth>(firstStyle.monospaceCharacterWidth));
		} else if (singlesState == SinglesState::valid) {
			while (bfLayout.More())]=])
        endif()
        mrst_wrap_replace([=[				     const ViewStyle &vs, PointEnd pe, const PRectangle rcClient) {
	Point pt;]=] [=[				     const ViewStyle &vs, PointEnd pe, const PRectangle rcClient) {
	if (pos.AtWrapEnd())
		pe = static_cast<PointEnd>(static_cast<int>(pe) | static_cast<int>(PointEnd::subLineEnd));
	Point pt;]=])
        mrst_wrap_replace([=[		if (ll->InLine(offset, subLine) && offset <= ll->numCharsBeforeEOL) {]=] [=[		const bool inCaretLine = posCaret.AtWrapEnd()
			? ll->SubLineFromPosition(offset, PointEnd::subLineEnd) == subLine
			: ll->InLine(offset, subLine);
		if (inCaretLine && offset >= 0 && offset <= ll->numCharsBeforeEOL) {]=])
    endif()
    file(CONFIGURE OUTPUT "${MV_SCINTILLA_CORE_ROOT}/${_name}" CONTENT "${_text}" @ONLY NEWLINE_STYLE CRLF)
endforeach()
unset(_text)
unset(_coreFiles)
