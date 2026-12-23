# Clipboard, drag and drop and code page conversions keep 64-bit lengths. Upstream casts them to int,
# so a selection above 2 GiB would be copied cut off or not at all.
# SetTextLimits refuses larger copies before their text is built, and pastes before the document changes.
foreach(_name ScintillaQt.cpp ScintillaQt.h ScintillaEditBase.h)
    set(_source "${SCI_ROOT}/qt/ScintillaEditBase/${_name}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_source}")
    file(READ "${_source}" _text)
    string(REPLACE "\r\n" "\n" _text "${_text}")
    if(_name STREQUAL "ScintillaEditBase.h")
        mrst_wrap_replace([=[	bool ReplaceFoldLevels(const int *levels, size_t count);]=] [=[	bool ReplaceFoldLevels(const int *levels, size_t count);
	// Negative values do not limit. A document without TEXT_LARGE never grows to 2 GiB.
	void SetTextLimits(qint64 ClipboardBytes, qint64 DocumentBytes);]=])
        mrst_wrap_replace([=[	void aboutToCopy(QMimeData *data);]=] [=[	void aboutToCopy(QMimeData *data);

	// Nothing was copied, cut or pasted. Bytes is the size of the selection,
	// or the size the document would have after the paste.
	void textLimitExceeded(bool Paste, qint64 Bytes);]=])
    elseif(_name STREQUAL "ScintillaQt.h")
        mrst_wrap_replace([=[	void aboutToCopy(QMimeData *data);]=] [=[	void aboutToCopy(QMimeData *data);
	void textLimitExceeded(bool paste, qint64 bytes);]=])
        mrst_wrap_replace([=[	void Copy() override;]=] [=[	void Copy() override;
	void Cut() override;
	qint64 clipboardLimit = -1;
	qint64 documentLimit = -1;
	Sci::Position SelectedBytes() const;
	bool CopyExceedsLimit(Sci::Position bytes, bool notify = true);
	bool InsertExceedsLimit(std::string_view text, Sci::Position removed, size_t copies);]=])
        mrst_wrap_replace([=[	void Drop(const Point &point, const QMimeData *data, bool move);]=] [=[	bool Drop(const Point &point, const QMimeData *data, bool move);]=])
    else()
        mrst_wrap_replace("static_cast<int>(selectedText.Length())" "static_cast<qsizetype>(selectedText.Length())")
        mrst_wrap_replace("static_cast<int>(encoded.length())" "static_cast<qsizetype>(encoded.length())")
        mrst_wrap_replace("static_cast<int>(utf8.length())" "static_cast<qsizetype>(utf8.length())")
        mrst_wrap_replace("static_cast<int>(s.length())" "static_cast<qsizetype>(s.length())")
        # Editor copies the dragged text right after the threshold is reached.
        mrst_wrap_replace([=[	return (xMove > QApplication::startDragDistance()) ||
		(yMove > QApplication::startDragDistance());]=] [=[	if (xMove <= QApplication::startDragDistance() && yMove <= QApplication::startDragDistance())
		return false;
	if (!CopyExceedsLimit(SelectedBytes()))
		return true;
	ChangeMouseCapture(false);
	inDragDrop = DragDrop::none;
	return false;]=])
        mrst_wrap_replace([=[void ScintillaQt::Copy()
{
	if (!sel.Empty()) {]=] [=[Sci::Position ScintillaQt::SelectedBytes() const
{
	Sci::Position bytes = 0;
	for (size_t r = 0; r < sel.Count(); r++)
		bytes += sel.Range(r).Length();
	return bytes;
}

bool ScintillaQt::CopyExceedsLimit(Sci::Position bytes, bool notify)
{
	if (clipboardLimit < 0 || bytes <= clipboardLimit)
		return false;
	if (notify)
		emit textLimitExceeded(false, bytes);
	return true;
}

bool ScintillaQt::InsertExceedsLimit(std::string_view text, Sci::Position removed, size_t copies)
{
	// Positions of a document without this option are 32-bit in part.
	constexpr qint64 smallDocumentLimit = 0x7FFFFFFFLL - 1024 * 1024;
	const bool large = FlagSet(pdoc->Options(), DocumentOption::TextLarge);
	const qint64 limit = large ? documentLimit
		: documentLimit < 0 ? smallDocumentLimit : std::min(documentLimit, smallDocumentLimit);
	if (limit < 0 || pdoc->IsReadOnly())
		return false;
	const qint64 kept = pdoc->Length() - removed;
	qint64 inserted = static_cast<qint64>(text.length() * copies);
	// Converted line ends at most double the text.
	if (convertPastes && kept + inserted * 2 > limit && kept + inserted / 2 <= limit)
		inserted = static_cast<qint64>(Document::TransformLineEnds(text, pdoc->eolMode).length() * copies);
	if (kept + inserted <= limit)
		return false;
	emit textLimitExceeded(true, kept + inserted);
	return true;
}

void ScintillaQt::Cut()
{
	if (!pdoc->IsReadOnly() && !SelectionContainsProtected() && CopyExceedsLimit(SelectedBytes()))
		return;
	ScintillaBase::Cut();
}

void ScintillaQt::Copy()
{
	if (!sel.Empty() && !CopyExceedsLimit(SelectedBytes())) {]=])
        mrst_wrap_replace([=[	QByteArray utext = BytesForDocument(text);
	std::string dest(utext.constData(), utext.length());]=] [=[	QByteArray utext = BytesForDocument(text);
	{
		// The same selections that ClearSelection and InsertPasteShape replace.
		const bool each = multiPasteMode == MultiPaste::Each;
		const bool mainOnly = !each && !sel.IsRectangular() && !additionalSelectionTyping;
		if (InsertExceedsLimit(std::string_view(utext.constData(), utext.length()),
			mainOnly ? sel.RangeMain().Length() : SelectedBytes(),
			each && !isRectangular && !isLine ? sel.Count() : 1))
			return;
	}
	std::string dest(utext.constData(), utext.length());]=])
        mrst_wrap_replace([=[		if (!sel.Empty()) {
			primarySelection = true;]=] [=[		if (!sel.Empty() && !CopyExceedsLimit(SelectedBytes(), false)) {
			primarySelection = true;]=])
        mrst_wrap_replace([=[		case Message::GrabFocus:]=] [=[		case Message::CopyRange:
			if (CopyExceedsLimit(std::abs(pdoc->ClampPositionIntoDocument(lParam) -
				pdoc->ClampPositionIntoDocument(static_cast<Sci::Position>(wParam)))))
				return 0;
			return ScintillaBase::WndProc(iMessage, wParam, lParam);

		case Message::CopyAllowLine:
		case Message::CutAllowLine: {
				// Without a selection these take the line of the caret.
				const Sci::Line line = pdoc->SciLineFromPosition(sel.MainCaret());
				const bool cut = iMessage == Message::CutAllowLine;
				if (sel.Empty() ? !(cut && pdoc->IsReadOnly()) && CopyExceedsLimit(pdoc->LineEnd(line) - pdoc->LineStart(line))
					: !cut && CopyExceedsLimit(SelectedBytes()))
					return 0;
			}
			return ScintillaBase::WndProc(iMessage, wParam, lParam);

		case Message::GrabFocus:]=])
        mrst_wrap_replace([=[void ScintillaQt::Drop(const Point &point, const QMimeData *data, bool move)]=] [=[bool ScintillaQt::Drop(const Point &point, const QMimeData *data, bool move)]=])
        mrst_wrap_replace([=[	int len = bytes.length();
]=] [=[	const std::string_view value(bytes.constData(), bytes.length());
	if (InsertExceedsLimit(value, inDragDrop == DragDrop::dragging && move ? SelectedBytes() : 0, 1)) {
		SetDragPosition(SelectionPosition(Sci::invalidPosition));
		return false;
	}
]=])
        mrst_wrap_replace([=[	DropAt(movePos, std::string_view(bytes.constData(), len), move, rectangular);]=] [=[	DropAt(movePos, value, move, rectangular);
	return true;]=])
        list(REMOVE_ITEM SCI_QT "${_source}")
    endif()
    file(CONFIGURE OUTPUT "${MV_SCINTILLA_CORE_ROOT}/${_name}" CONTENT "${_text}" @ONLY NEWLINE_STYLE CRLF)
    list(APPEND SCI_QT "${MV_SCINTILLA_CORE_ROOT}/${_name}")
endforeach()
unset(_text)
