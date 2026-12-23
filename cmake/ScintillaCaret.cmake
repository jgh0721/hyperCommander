# Keep upstream Qt IME handling (including tentative undo and candidate position).
# Only opted-in editors customise Korean preedit decoration and caret placement.
set(_name ScintillaEditBase.cpp)
set(_source "${SCI_ROOT}/qt/ScintillaEditBase/${_name}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_source}")
file(READ "${_source}" _text)
string(REPLACE "\r\n" "\n" _text "${_text}")
mrst_wrap_replace([=[sqt->PartialPaint(PRectFromQRect(event->rect()));]=] [=[const bool overwrite = sqt->inOverstrike;
	sqt->view.hcCaretShape = property(overwrite ? "hc.overwriteShape" : "hc.insertShape").toInt();
	sqt->view.hcCaretThickness = property(overwrite ? "hc.overwriteThickness" : "hc.insertThickness").toInt();
	sqt->PartialPaint(PRectFromQRect(event->rect()));]=])
mrst_wrap_replace("sqt->view.imeCaretBlockOverride = false;" [=[sqt->view.imeCaretBlockOverride = false;
	sqt->view.hcHangul = 0;
	if (property("hc.hangul").isValid()) setProperty("hc.composing", false);]=])
mrst_wrap_replace("std::vector<int> imeIndicator = MapImeIndicators(event);" [=[std::vector<int> imeIndicator = MapImeIndicators(event);
		const int hangul = IsHangul(preeditStr.at(0)) ? property("hc.hangul").toInt() : 0;
		sqt->view.hcHangul = hangul;
		if (hangul) setProperty("hc.composing", true);
		if (hangul)
			std::fill(imeIndicator.begin(), imeIndicator.end(),
				(hangul == 1 || hangul == 3) ? IndicatorUnknown : -1);]=])
mrst_wrap_replace("const int imeCaretPos = GetImeCaretPos(event);"
    "const int imeCaretPos = hangul ? (hangul == 2 ? 0 : preeditStrLen) : GetImeCaretPos(event);")
mrst_wrap_replace("if (IsHangul(preeditStr.at(0))) {" "if (hangul == 2 || (!hangul && IsHangul(preeditStr.at(0)))) {")
# A dedicated IME indicator is active only for the Korean preedit range.
mrst_wrap_replace("sqt->DrawImeIndicator(imeIndicator[i], oneCharLen);" [=[if (imeIndicator[i] >= 0 && (hangul || imeIndicator[i] != IndicatorUnknown || !property("hc.hangul").isValid()))
				sqt->DrawImeIndicator(imeIndicator[i], oneCharLen);]=])
# The clipboard and document limits of ScintillaClipboard.cmake.
mrst_wrap_replace([=[bool ScintillaEditBase::IsHangul(const QChar qchar)]=] [=[void ScintillaEditBase::SetTextLimits(qint64 ClipboardBytes, qint64 DocumentBytes)
{
	sqt->clipboardLimit = ClipboardBytes;
	sqt->documentLimit = DocumentBytes;
}

bool ScintillaEditBase::IsHangul(const QChar qchar)]=])
mrst_wrap_replace([=[	connect(sqt, SIGNAL(aboutToCopy(QMimeData*)),]=] [=[	connect(sqt, SIGNAL(textLimitExceeded(bool,qint64)),
                this, SIGNAL(textLimitExceeded(bool,qint64)));

	connect(sqt, SIGNAL(aboutToCopy(QMimeData*)),]=])
mrst_wrap_replace([=[		sqt->Drop(point, event->mimeData(), move);]=] [=[		if (!sqt->Drop(point, event->mimeData(), move)) {
			// The source of the drag keeps its text.
			event->setDropAction(Qt::IgnoreAction);
			event->ignore();
		}]=])
file(CONFIGURE OUTPUT "${MV_SCINTILLA_CORE_ROOT}/${_name}" CONTENT "${_text}" @ONLY NEWLINE_STYLE CRLF)
list(REMOVE_ITEM SCI_QT "${_source}")
list(APPEND SCI_QT "${MV_SCINTILLA_CORE_ROOT}/${_name}")
unset(_text)
