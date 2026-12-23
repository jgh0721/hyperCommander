#include "stdafx.h"
#include "text/QTextView.h"
#include <QScopedValueRollback>
#include "UniqueLibs/startupTrace.hpp"
#include "UniqueLibs/bundledFonts.hpp"
#include "text/ScintillaQtDirectBackend.h"
#include "UniqueLibs/qtMessageDialog.hpp"
#include <Scintilla.h>
#include <QScopeGuard>
#include <QSignalBlocker>
#include <QCompleter>
#include "text/ColumnRulerWidget.h"
#include "text/FindReplaceWidget.h"
#include "text/TextSaveDialog.h"
#include "core/AppSettings.h"
#include "core/ThemeManager.h"
#include "thirdparty/scintilla-qt/PlatQtTextRendering.hpp"
#include "core/ToolbarIcons.h"
#include "text/ITextEditorBackend.h"
#include "text/TextEditorBackendFactory.h"
#include "text/TextLexerRegistry.h"
#include "text/TextMinimap.h"
#include "text/TextMinimapSource.h"
#include "text/TextMinimapSettings.h"
#include "text/WordMarks.h"
#include "text/TextShadowBackupStore.h"
#include "utils/EncodingDetector.h"
#include "utils/FileLoadHelper.h"

#include <QAbstractScrollArea>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QVBoxLayout>
#include <QComboBox>
#include <QFontDialog>
#include <QDialog>
#include <QDialogButtonBox>
#include "UniqueLibs/qtDialogFrame.hpp"
#include <fmstyle/ThemeManager.h>
#include <QCheckBox>
#include <QLabel>
#include <QSpinBox>
#include <QLineEdit>
#include <QAction>
#include <QPushButton>
#include <QScrollBar>
#include <QMessageBox>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <QThreadPool>
#include <QUuid>

#include <limits>
#include <utility>

namespace {

using MatchStyle = hc::document::SearchHighlightStyle;

struct TextOpenResult {
    bool success = false;
    QString filePath;
    QString errorMessage;
    QString text;
    TextFileSession session;
    TextFileSession::OpenMode openMode = TextFileSession::OpenMode::Full;
};

bool matchesCurrentSelection(ITextEditorBackend* editor,
                             const QString& findText,
                             const bool regex,
                             const bool caseSensitive)
{
    if (!editor || regex || !editor->hasSelectedText())
        return false;

    return editor->selectedText().compare(findText,
                                          caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive) == 0;
}

void moveCursorPastSelection(ITextEditorBackend* editor, bool forward)
{
    if (!editor)
        return;

    int lineFrom = 0;
    int indexFrom = 0;
    int lineTo = 0;
    int indexTo = 0;
    editor->getSelectionRange(lineFrom, indexFrom, lineTo, indexTo);
    editor->setCursorPosition(forward ? lineTo : lineFrom,
                              forward ? indexTo : indexFrom);
}

void moveCursorToSearchBoundary(ITextEditorBackend* editor, bool forward)
{
    if (!editor)
        return;

    if (forward) {
        editor->setCursorPosition(0, 0);
        return;
    }

    editor->setCursorPosition(qMax(0, editor->lineCount() - 1), std::numeric_limits<int>::max());
}

QString preferredSaveEncoding()
{
    AppSettings settings;
    const QString encoding = settings.value("textView/saveEncoding").toString().trimmed();
    return encoding.isEmpty() ? hc::defaults::edit::ViewValue("textView/saveEncoding").toString() : encoding;
}

TextSaveDialog::BomMode preferredSaveBomMode()
{
    AppSettings settings;
    const int mode = qBound(0, settings.value("textView/saveBomMode").toInt(), 2);
    return static_cast<TextSaveDialog::BomMode>(mode);
}

bool includeBomForPreferredSaveMode()
{
    return preferredSaveBomMode() != TextSaveDialog::BomMode::Exclude;
}

} // namespace

// ═══════════════════════════════════════════════════════════
// 생성 / 소멸
// ═══════════════════════════════════════════════════════════
QTextView::QTextView(QWidget* parent)
    : QBaseView(parent)
{
    m_editorSettings = ScintillaEditorSettings::standard();
    loadPersistedEditorPreferences();

    // 눈금자 위젯 (에디터 위에 배치)
    m_ruler = new ColumnRulerWidget(this); m_ruler->setObjectName("columnRuler");
    if (layout())
        layout()->addWidget(m_ruler);

    // 설정 파일에서 눈금자 표시 여부 읽기 (기본: on)
    AppSettings settings;
    const bool rulerVisible = settings.value("textView/showRuler").toBool();
    m_ruler->setVisible(rulerVisible);
    m_hotExitUntitledId = newHotExitUntitledId();
    applyHotExitSettingsFromPreferences();

    m_hotExitTimer = new QTimer(this);
    m_hotExitTimer->setInterval(2000);
    m_hotExitTimer->setSingleShot(false);
    connect(m_hotExitTimer, &QTimer::timeout, this, &QTextView::onHotExitBackupTimer);

    ensureEditorBackend();
    m_hotExitEnabled = false;
    connect(m_editor, &ITextEditorBackend::textChanged, this, &QTextView::ContentChanged);

    // 찾기/바꾸기 위젯 (눈금자 아래, 에디터 위에 배치)
    setupFindWidget();

    // 단축키 액션 등록
    auto* findAction = new QAction(this);
    findAction->setObjectName(QStringLiteral("text.find"));
    // The workspace shortcut router owns this binding.
    connect(findAction, &QAction::triggered, this, [this]{
        if (m_findWidget && m_findWidget->isVisible() && !m_findWidget->isReplaceMode()) {
            hideFindBar();
        } else {
            showFindBar(false);
        }
    });
    addAction(findAction);

    auto* replaceAction = new QAction(this);
    replaceAction->setObjectName(QStringLiteral("text.replace"));
    // The workspace shortcut router owns this binding.
    connect(replaceAction, &QAction::triggered, this, [this]{
        if (m_findWidget && m_findWidget->isVisible() && m_findWidget->isReplaceMode()) {
            hideFindBar();
        } else {
            showFindBar(true);
        }
    });
    addAction(replaceAction);

    auto* findNextAction = new QAction(this);
    findNextAction->setObjectName(QStringLiteral("text.findNext"));
    // The workspace shortcut router owns this binding.
    connect(findNextAction, &QAction::triggered, this, &QTextView::performFindNext);
    addAction(findNextAction);

    auto* findPrevAction = new QAction(this);
    findPrevAction->setObjectName(QStringLiteral("text.findPrev"));
    // The workspace shortcut router owns this binding.
    connect(findPrevAction, &QAction::triggered, this, &QTextView::performFindPrev);
    addAction(findPrevAction);

    auto* goToLineAction = new QAction(this);
    goToLineAction->setObjectName(QStringLiteral("text.goToLine"));
    // The workspace shortcut router owns this binding.
    connect(goToLineAction, &QAction::triggered, this, &QTextView::showGoToLineDialog);
    addAction(goToLineAction);

    auto* minimapAction = new QAction(this);
    minimapAction->setObjectName(QStringLiteral("text.minimap"));
    // The workspace shortcut router owns this binding (Ctrl+Alt+M). The setting is shared by all editors.
    connect(minimapAction, &QAction::triggered, this, [] { TextMinimap::ToggleEnabled(); });
    addAction(minimapAction);
}

QTextView::~QTextView() = default;

// ═══════════════════════════════════════════════════════════
// 파일 관리
// ═══════════════════════════════════════════════════════════
bool QTextView::openFile(const QString& filePath)
{
    Q_UNUSED(filePath);
    return false;
}

bool QTextView::saveFile(const QString& filePath)
{
    Q_UNUSED(filePath);
    return false;
}

bool QTextView::saveWithEncoding(const QString& filePath, const QString& encoding, bool includeBom)
{
    Q_UNUSED(filePath); Q_UNUSED(encoding); Q_UNUSED(includeBom); emit SaveRequested(); return false;
}

bool QTextView::saveFileAs()
{
    emit SaveRequested(); return false;
}

void QTextView::closeFile()
{
    m_openRequestId.fetch_add(1);
    endLoading();
    const bool shuttingDown = isShuttingDown();
    if (m_findWidget && !m_findWidget->isHidden()) hideFindBar();
    const bool keepHotExitBackup = shouldUseHotExitForCurrentFile() && isModified();
    if (keepHotExitBackup)
        writeHotExitBackupNow(true);
    else
        discardHotExitBackup();
    if (!shuttingDown && m_editor)
        m_editor->clear();
    m_fileSession.clear();
    m_filePath.clear();
    m_encoding.clear();
    m_detectedEncoding.clear();
    m_document = ScintillaDocument();
    m_editorSettings = ScintillaEditorSettings::standard();
    applyPersistedEditorPreferences(m_editorSettings);
    if (!shuttingDown) {
        applyEditorSettings();
        if (m_editor)
            m_editor->applyLanguage(QStringLiteral("None"));
    }
    m_cachedLineCount = 1;
    m_cachedCurrentLine = 1;
    m_cachedCurrentColumn = 1;
    m_hotExitDirty = false;
    m_hotExitUntitledId = newHotExitUntitledId();
    updateMetrics();
    emit fileClosed();
    emit statusChanged();
    updateCopyAvailability();
}

bool QTextView::isModified() const { return m_editor && m_editor->isModified(); }

QStringList QTextView::supportedExtensions() const
{
    return TextLexerRegistry::instance().supportedExtensions();
}

bool QTextView::opensFileAsynchronously() const
{
    return true;
}

// ═══════════════════════════════════════════════════════════
// 인코딩
// ═══════════════════════════════════════════════════════════
QString QTextView::detectedEncoding() const  { return m_detectedEncoding; }
QString QTextView::currentEncoding() const   { return m_encoding; }

QString QTextView::currentEncodingDisplayName() const
{
    const QString normalized = m_encoding.trimmed().toUpper();
    if (normalized == QStringLiteral("UTF-8")
        || normalized == QStringLiteral("UTF-16")
        || normalized == QStringLiteral("UTF-16LE")
        || normalized == QStringLiteral("UTF-16BE")) {
        return tr("%1 (%2)")
            .arg(m_encoding,
                 m_fileSession.hasBom() ? tr("BOM 있음") : tr("BOM 없음"));
    }

    return m_encoding;
}

void QTextView::reloadWithEncoding(const QString& encoding)
{
    emit EncodingRequested(encoding);
}

QStringList QTextView::availableEncodings() { return EncodingDetector::availableEncodings(); }

bool QTextView::saveWithEncodingDialog(const QString& initialFilePath)
{
    if (!m_editor || isLoading())
        return false;

    if (m_fileSession.isTruncated()) {
        hc::ui::MessageDialog::information(this,
                                 tr("저장 불가"),
                                 tr("제한 모드로 연 파일은 현재 저장할 수 없습니다. 파일을 전체 로드로 다시 열어 주세요."));
        return false;
    }

    TextSaveDialog dialog(this);
    dialog.setWindowTitle(tr("다른 이름으로 저장"));
    dialog.setDialogFilters({tr("텍스트 파일 (*.*)")}, tr("텍스트 파일 (*.*)"));
    dialog.setInitialFilePath(initialFilePath.isEmpty() ? tr("새 텍스트 파일.txt") : initialFilePath);
    dialog.setEncodingOptions(availableEncodings(),
                              preferredSaveEncoding(),
                              currentFileHasBom(),
                              preferredSaveBomMode());

    if (dialog.exec() != QDialog::Accepted)
        return false;

    const auto options = dialog.selectedOptions();
    if (options.filePath.isEmpty())
        return false;

    return saveWithEncoding(options.filePath,
                            options.encoding.isEmpty() ? QStringLiteral("UTF-8") : options.encoding,
                            dialog.selectedBomIncluded());
}

bool QTextView::currentFileHasBom() const
{
    return m_fileSession.hasBom();
}

// ═══════════════════════════════════════════════════════════
// 글꼴
// ═══════════════════════════════════════════════════════════
void QTextView::setEditorFont(const QFont& font)
{
    if (!m_editor)
        return;

    m_editor->setEditorFont(font);
    if (m_ruler)
        m_ruler->setEditorFont(font);

    // Applying a theme or a preference draft must never persist a font.
}

QFont QTextView::editorFont() const { return m_editor ? m_editor->editorFont() : QFont(); }

double QTextView::lineSpacingScale() const
{
    return m_editorSettings.lineSpacingScale;
}

void QTextView::setLineSpacingScale(double scale)
{
    scale = qBound(1.0, scale, 3.0);
    if (qFuzzyCompare(m_editorSettings.lineSpacingScale, scale))
        return;

    m_editorSettings.lineSpacingScale = scale;
    applyEditorSettings();

    AppSettings settings;
    settings.setValue("textView/lineSpacing", scale);
}

// ═══════════════════════════════════════════════════════════
// 구문 강조
// ═══════════════════════════════════════════════════════════
void QTextView::setLanguage(const QString& language)
{
    const QString normalizedLanguage = language.trimmed().isEmpty() ? QStringLiteral("None") : language.trimmed();
    m_document.setLanguage(normalizedLanguage);
    if (m_editor)
        m_editor->applyLanguage(normalizedLanguage);

    emit languageChanged(normalizedLanguage);
    emit statusChanged();
}

QString QTextView::currentLanguage() const { return m_document.language(); }

void QTextView::autoDetectLanguage()
{
    setLanguage(TextLexerRegistry::instance().languageForFileName(m_filePath));
}

void QTextView::SetFilePath(const QString& Path)
{
    const bool Changed = QFileInfo(m_filePath).suffix().compare(QFileInfo(Path).suffix(), Qt::CaseInsensitive) != 0;
    m_filePath = Path;
    if (Changed)
        autoDetectLanguage();
}

// ═══════════════════════════════════════════════════════════
// 편집
// ═══════════════════════════════════════════════════════════
void QTextView::setReadOnly(bool on)
{
    on = on || property("documentReadOnlySource").toBool();
    m_editorSettings.readOnly = on;
    if (!m_editor)
        return;

    if (m_editor->isReadOnly() == on)
        return;

    m_editor->setReadOnly(on);
    if (IsFindBarVisible()) updateResultActions();
    emit statusChanged();
}
bool QTextView::isReadOnly() const   { return m_editor && m_editor->isReadOnly(); }
bool QTextView::isLimitedPreviewMode() const { return m_document.isPreviewOnly(); }
bool QTextView::isContentTruncated() const { return m_document.isTruncated(); }

QString QTextView::contentLoadModeText() const
{
    if (m_document.isPreviewOnly()) {
        return m_document.isTruncated()
            ? tr("제한 모드 (부분 로드)")
            : tr("제한 모드");
    }

    return tr("전체 로드");
}

bool QTextView::isHotExitEnabled() const
{
    return m_hotExitEnabled;
}

void QTextView::setHotExitEnabled(bool enabled)
{
    if (m_hotExitEnabled == enabled) {
        if (!enabled)
            discardHotExitBackup();
        return;
    }

    m_hotExitEnabled = enabled;
    if (!m_hotExitEnabled) {
        if (m_hotExitTimer)
            m_hotExitTimer->stop();
        m_hotExitDirty = false;
        discardHotExitBackup();
        return;
    }

    if (isModified())
        scheduleHotExitBackup();
}

bool QTextView::openHotExitBackup(const QString& untitledId)
{
    if (!m_hotExitEnabled || !ensureEditorBackend())
        return false;

    TextShadowBackupStore::Snapshot snapshot;
    if (!TextShadowBackupStore::loadUntitledSnapshot(untitledId, &snapshot) || !snapshot.isUntitled)
        return false;

    closeFile();
    m_hotExitUntitledId = snapshot.untitledId.trimmed().isEmpty()
        ? newHotExitUntitledId()
        : snapshot.untitledId.trimmed();
    m_filePath.clear();
    setDisplayTitle(snapshot.displayTitle.trimmed().isEmpty() ? tr("제목없음") : snapshot.displayTitle.trimmed());
    emit titleChanged(title());

    m_fileSession.clear();
    m_document = ScintillaDocument();
    m_document.setPreviewOnly(false);
    m_document.setTruncated(false);
    m_document.setLineEnding(snapshot.lineEnding);
    m_encoding = snapshot.encoding.trimmed().isEmpty() ? preferredSaveEncoding() : snapshot.encoding.trimmed();
    m_detectedEncoding = snapshot.detectedEncoding;

    m_editorSettings = ScintillaEditorSettings::standard();
    applyPersistedEditorPreferences(m_editorSettings);
    applyEditorSettings();
    m_editor->setText(snapshot.text);
    m_editor->setModified(true);
    m_editor->restoreViewState(snapshot.caretPosition, snapshot.firstVisibleLine);
    m_hotExitDirty = true;
    updateMetrics();
    autoDetectLanguage();
    emit encodingChanged(m_encoding);
    emit statusChanged();
    updateCopyAvailability();
    return true;
}

void QTextView::flushHotExitBackup()
{
    if (shouldUseHotExitForCurrentFile() && isModified())
        writeHotExitBackupNow(true);
}

void QTextView::discardHotExitBackup()
{
    if (!m_filePath.isEmpty())
        TextShadowBackupStore::deleteSnapshot(m_filePath);
    else if (!m_hotExitUntitledId.isEmpty())
        TextShadowBackupStore::deleteUntitledSnapshot(m_hotExitUntitledId);
    m_hotExitDirty = false;
}

bool QTextView::shouldUseHotExitForCurrentFile() const
{
    return m_hotExitEnabled
        && m_editor
        && !m_document.isPreviewOnly()
        && !m_document.isTruncated()
        && !isLoading();
}

void QTextView::scheduleHotExitBackup()
{
    if (!shouldUseHotExitForCurrentFile())
        return;

    m_hotExitDirty = true;
    if (m_hotExitTimer && !m_hotExitTimer->isActive())
        m_hotExitTimer->start();
}

void QTextView::writeHotExitBackupNow(bool synchronous)
{
    Q_UNUSED(synchronous); // The workspace owns recovery and lifetime fencing.
}

void QTextView::onHotExitBackupTimer()
{
    if (!m_hotExitDirty) {
        if (m_hotExitTimer)
            m_hotExitTimer->stop();
        return;
    }

    if (!isModified()) {
        discardHotExitBackup();
        if (m_hotExitTimer)
            m_hotExitTimer->stop();
        return;
    }

    writeHotExitBackupNow();
}

void QTextView::applyHotExitSettingsFromPreferences()
{
    m_hotExitEnabled = false;
}

bool QTextView::canCopy() const
{
    return m_editor && m_editor->hasSelectedText();
}

bool QTextView::copySelection()
{
    if(ClipboardRestricted())return false;
    if (!canCopy())
        return false;

    m_editor->copy();
    return true;
}

void QTextView::goToLine(int line)
{
    goToPosition(line, 1);
}

void QTextView::goToPosition(int line, int column)
{
    if (!m_editor)
        return;

    const int safeLine = qBound(1, line, lineCount());
    const int safeColumn = qMax(1, column);
    m_editor->setCursorPosition(safeLine - 1, safeColumn - 1);
}

int  QTextView::characterCount() const
{
    return m_editor ? m_editor->CharacterCount() : 0;
}

int QTextView::tabWidth() const
{
    return m_editorSettings.tabWidth;
}

void QTextView::setTabWidth(int width)
{
    width = qBound(1, width, 16);
    if (m_editorSettings.tabWidth == width)
        return;
    m_editorSettings.tabWidth = width;
    applyEditorSettings();

    AppSettings settings;
    settings.setValue("textView/tabWidth", width);
    emit statusChanged();
}

void QTextView::SetDocumentIndentation(bool UseTabs, int Width)
{
    // Per-document choice from the status bar; preferences keep their own default.
    documentIndentation_ = std::pair{UseTabs, qBound(1, Width, 16)};
    m_editorSettings.useTabs = UseTabs; m_editorSettings.tabWidth = documentIndentation_->second;
    applyEditorSettings();
    emit statusChanged();
}

void QTextView::ConvertIndentation(bool ToTabs)
{
    if (!m_editor || isReadOnly()) return;
    auto* Backend = static_cast<ScintillaQtDirectBackend*>(m_editor.data());
    // Indentation widths are read with the current tab width, then rewritten in the new style
    // as one undo step; content after the indentation is untouched.
    const auto Lines = Backend->Send(SCI_GETLINECOUNT);
    QVector<int> Widths; Widths.reserve(int(Lines));
    for (qintptr Line = 0; Line < Lines; ++Line) Widths.append(int(Backend->Send(SCI_GETLINEINDENTATION, quintptr(Line))));
    SetDocumentIndentation(ToTabs, tabWidth());
    Backend->Send(SCI_BEGINUNDOACTION);
    for (qintptr Line = 0; Line < Lines; ++Line)
        if (Widths[int(Line)] > 0) Backend->Send(SCI_SETLINEINDENTATION, quintptr(Line), Widths[int(Line)]);
    Backend->Send(SCI_ENDUNDOACTION);
    emit statusChanged();
}

void QTextView::Zoom(int Step)
{
    if (!m_editor) return;
    auto* Backend = static_cast<ScintillaQtDirectBackend*>(m_editor.data());
    if (Step > 0) Backend->Send(SCI_ZOOMIN);
    else if (Step < 0) Backend->Send(SCI_ZOOMOUT);
    else Backend->Send(SCI_SETZOOM, 0);
    emit statusChanged();
}

void QTextView::ConvertLineEnding(LineEnding e)
{
    // Unlike setLineEnding this always converts, so stray endings in a mixed file are fixed too.
    if (!m_editor || isReadOnly()) return;
    m_document.setLineEnding(toDocumentLineEnding(e));
    m_editor->setLineEnding(toDocumentLineEnding(e), true);
    m_editor->setModified(true);
    emit statusChanged();
}

bool QTextView::useTabs() const
{
    return m_editorSettings.useTabs;
}

void QTextView::setUseTabs(bool use)
{
    if (m_editorSettings.useTabs == use)
        return;
    m_editorSettings.useTabs = use;
    applyEditorSettings();

    AppSettings settings;
    settings.setValue("textView/useTabs", use);
    emit statusChanged();
}

bool QTextView::indentationGuidesVisible() const
{
    return m_editorSettings.showIndentationGuides;
}

void QTextView::setIndentationGuidesVisible(bool visible)
{
    if (m_editorSettings.showIndentationGuides == visible)
        return;
    m_editorSettings.showIndentationGuides = visible;
    applyEditorSettings();

    AppSettings settings;
    settings.setValue("textView/showIndentationGuides", visible);
}

ScintillaEditorSettings::IndentGuideStyle QTextView::indentGuideStyle() const
{
    return m_editorSettings.indentGuideStyle;
}

void QTextView::setIndentGuideStyle(ScintillaEditorSettings::IndentGuideStyle style)
{
    style = static_cast<ScintillaEditorSettings::IndentGuideStyle>(
        qBound(static_cast<int>(ScintillaEditorSettings::IndentGuideReal),
               static_cast<int>(style),
               static_cast<int>(ScintillaEditorSettings::IndentGuideLookBoth)));
    if (m_editorSettings.indentGuideStyle == style)
        return;
    m_editorSettings.indentGuideStyle = style;
    applyEditorSettings();

    AppSettings settings;
    settings.setValue("textView/indentGuideStyle", static_cast<int>(style));
}

int  QTextView::selectedCharacterCount() const
{
    return m_editor ? m_editor->SelectedCharacterCount() : 0;
}

int  QTextView::lineCount() const    { return qMax(1, m_cachedLineCount); }
int  QTextView::currentLine() const  { return qMax(1, m_cachedCurrentLine); }
int  QTextView::currentColumn() const { return qMax(1, m_cachedCurrentColumn); }

// ═══════════════════════════════════════════════════════════
// 검색 / 치환
// ═══════════════════════════════════════════════════════════
void QTextView::findText(const QString& text,
                         bool regex,
                         bool caseSensitive,
                         bool wholeWords,
                         bool forward)
{
    if (!m_editor || text.isEmpty())
        return;

    m_searchOptions.regex = regex;
    m_searchOptions.caseSensitive = caseSensitive;
    m_searchOptions.wholeWords = wholeWords;
    m_searchOptions.forward = forward;

    m_editor->findFirst(text, regex, caseSensitive, wholeWords, true, forward);
}

void QTextView::replaceText(const QString& find,
                            const QString& replace,
                            bool regex,
                            bool caseSensitive,
                            bool wholeWords,
                            bool forward)
{
    if (!m_editor || find.isEmpty())
        return;

    m_searchOptions.regex = regex;
    m_searchOptions.caseSensitive = caseSensitive;
    m_searchOptions.wholeWords = wholeWords;
    m_searchOptions.forward = forward;

    if (matchesCurrentSelection(m_editor, find, regex, caseSensitive)) {
        m_editor->replace(replace);
        moveCursorPastSelection(m_editor, forward);
        return;
    }

    if (m_editor->findFirst(find, regex, caseSensitive, wholeWords, true, forward)) {
        m_editor->replace(replace);
        moveCursorPastSelection(m_editor, forward);
    }
}

void QTextView::replaceAll(const QString& find,
                           const QString& replace,
                           bool regex,
                           bool caseSensitive,
                           bool wholeWords,
                           bool forward)
{
    Q_UNUSED(forward);if(!m_editor||find.isEmpty()||m_editor->isReadOnly())return;
    auto* Backend=static_cast<ScintillaQtDirectBackend*>(m_editor.data());
    QSignalBlocker Signals(this);Backend->Send(SCI_BEGINUNDOACTION);
    const int Flags=(regex?(SCFIND_REGEXP|SCFIND_CXX11REGEX):0)|(caseSensitive?SCFIND_MATCHCASE:0)|(wholeWords?SCFIND_WHOLEWORD:0);
    int Position=0;
    while(Position<=m_editor->documentLength()){
        m_editor->setSearchTargetRange(Position,m_editor->documentLength());
        const int Found=m_editor->searchInTarget(find,Flags);if(Found<0)break;
        const int End=m_editor->targetEnd();m_editor->replaceInTarget(replace);Position=m_editor->targetEnd();
        if(End==Found){if(Position>=m_editor->documentLength())break;Position=int(Backend->Send(SCI_POSITIONAFTER,Position));}
    }
    Backend->Send(SCI_ENDUNDOACTION);Signals.unblock();emit ContentChanged();
}

QTextView::LineEnding QTextView::detectedLineEnding() const { return fromDocumentLineEnding(m_document.lineEnding()); }

void QTextView::setLineEnding(LineEnding e)
{
    if (fromDocumentLineEnding(m_document.lineEnding()) == e)
        return;

    m_document.setLineEnding(toDocumentLineEnding(e));
    if (!m_editor)
        return;

    m_editor->setLineEnding(toDocumentLineEnding(e), true);
    m_editor->setModified(true);
    emit statusChanged();
}

bool QTextView::isWordWrapEnabled() const { return m_editorSettings.wrapMode != ScintillaEditorSettings::WrapNone; }
int QTextView::WordWrapMode() const { return m_editorSettings.wrapMode; }
void QTextView::setWordWrap(bool Enabled) { SetWordWrapMode(Enabled ? lastWrapMode_ : 0); }
void QTextView::SetWordWrapMode(int Mode)
{
    Mode = qBound(0, Mode, 3);
    if (WordWrapMode() == Mode) return;
    m_editorSettings.wrapMode = static_cast<ScintillaEditorSettings::WrapMode>(Mode);
    if (Mode) lastWrapMode_ = Mode;
    applyEditorSettings();
    AppSettings Settings;
    Settings.setValue("textView/wordWrapMode", Mode);
    Settings.setValue("textView/wordWrapLastMode", lastWrapMode_);
    Settings.setValue("textView/wordWrap", Mode != 0);
    emit statusChanged();
}
void QTextView::FoldAll(bool Contract) { if (m_editor && m_editorSettings.showCodeFolding) m_editor->FoldAll(Contract); }

ScintillaEditorSettings::FontRenderingMode QTextView::fontRenderingMode() const
{
    return m_editorSettings.fontRendering;
}

void QTextView::setFontRenderingMode(ScintillaEditorSettings::FontRenderingMode mode)
{
    if (m_editorSettings.fontRendering == mode)
        return;
    m_editorSettings.fontRendering = mode;
    applyEditorSettings();

    AppSettings settings;
    settings.setValue("textView/fontRendering", static_cast<int>(mode));
}

bool QTextView::isRulerVisible() const
{
    // Menus are built before the window is shown and while other document tabs are hidden.
    // Report the ruler's own visibility preference, independent of its ancestors.
    return m_ruler && !m_ruler->isHidden();
}

void QTextView::setRulerVisible(bool visible)
{
    if (m_ruler)
        m_ruler->setVisible(visible);

    AppSettings settings;
    settings.setValue("textView/showRuler", visible);
    emit statusChanged();
}

bool QTextView::isWhitespaceVisible() const
{
    return m_editorSettings.showWhitespace;
}

void QTextView::setWhitespaceVisible(bool visible)
{
    if (m_editorSettings.showWhitespace == visible)
        return;
    m_editorSettings.showWhitespace = visible;
    applyEditorSettings();

    AppSettings settings;
    settings.setValue("textView/showWhitespace", visible);
}

bool QTextView::isCodeFoldingEnabled() const
{
    return m_editorSettings.showCodeFolding;
}

void QTextView::setCodeFoldingEnabled(bool enabled)
{
    if (m_editorSettings.showCodeFolding == enabled)
        return;

    m_editorSettings.showCodeFolding = enabled;
    applyEditorSettings();
    if (m_editor)
        m_editor->applyLanguage(m_document.language());
    if (m_ruler && m_editor)
        m_ruler->setLeftMarginWidth(m_editor->leftMarginWidth());

    AppSettings settings;
    settings.setValue("textView/showCodeFolding", enabled);
}

bool QTextView::isBraceHighlightEnabled() const
{
    return m_editorSettings.braceMatching;
}

void QTextView::setBraceHighlightEnabled(bool enabled)
{
    if (m_editorSettings.braceMatching == enabled)
        return;

    m_editorSettings.braceMatching = enabled;
    applyEditorSettings();

    AppSettings settings;
    settings.setValue("textView/braceHighlight", enabled);
}

ScintillaEditorSettings::ChangeHistoryMode QTextView::changeHistoryMode() const
{
    if (!m_editor)
        return m_editorSettings.changeHistoryMode;

    const int flags = m_editor->changeHistoryFlags();
    const bool hasMarkers = (flags & 2) != 0;
    const bool hasIndicators = (flags & 4) != 0;
    if (hasMarkers && hasIndicators)
        return ScintillaEditorSettings::ChangeHistoryBoth;
    if (hasMarkers)
        return ScintillaEditorSettings::ChangeHistoryMarkers;
    if (hasIndicators)
        return ScintillaEditorSettings::ChangeHistoryIndicators;
    return ScintillaEditorSettings::ChangeHistoryOff;
}

void QTextView::setChangeHistoryMode(ScintillaEditorSettings::ChangeHistoryMode mode)
{
    if (m_editorSettings.changeHistoryMode == mode && (!m_editor || changeHistoryMode() == mode))
        return;

    m_editorSettings.changeHistoryMode = mode;
    applyEditorSettings();

    AppSettings settings;
    settings.setValue("textView/changeHistoryMode", static_cast<int>(mode));
}

void QTextView::setTheme(Theme theme)
{
    QBaseView::setTheme(theme);
    if (m_editor) {
        m_editor->applyThemeColors(theme == Dark);
        updateSearchIndicatorColors();
    }
    if (m_minimap)
        m_minimap->ThemeChanged();
    if (m_marks)
        m_marks->ThemeChanged();
}

// ═══════════════════════════════════════════════════════════
// 인쇄용 렌더링
// ═══════════════════════════════════════════════════════════
void QTextView::renderPage(QPainter* painter, int /*pageIndex*/, const QRectF& rect)
{
    // 단순 텍스트 인쇄
    painter->drawText(rect, Qt::TextWordWrap, m_editor ? m_editor->text() : QString());
}

int QTextView::pageCount() const { return 1; }

// ═══════════════════════════════════════════════════════════
// 도구모음
// ═══════════════════════════════════════════════════════════
QToolBar* QTextView::createToolBar()
{
    auto* tb = QBaseView::createToolBar();
    if (!m_editor)
        return tb;

    // Values (language, encodings, line endings, indentation) are status-bar pickers; the toolbar keeps actions.
    auto* Find = MV_CREATE_TOOLBAR_ACTION(tb, "text.find");
    Find->setObjectName(QStringLiteral("textToolbar.find"));
    connect(Find, &QAction::triggered, this, [this] { showFindBar(false); });
    auto* Replace = MV_CREATE_TOOLBAR_ACTION(tb, "text.replaceBar");
    Replace->setObjectName(QStringLiteral("textToolbar.replace"));
    connect(Replace, &QAction::triggered, this, [this] { showFindBar(true); });
    tb->addSeparator();

    // Wrap on/off uses the last wrap mode; the mode itself is in 보기 › 자동 줄바꿈.
    auto* Wrap = MV_CREATE_TOOLBAR_ACTION(tb, "text.wordWrap");
    Wrap->setObjectName(QStringLiteral("textToolbar.wordWrap"));
    Wrap->setChecked(isWordWrapEnabled());
    connect(Wrap, &QAction::triggered, this, [this](bool On) { setWordWrap(On); });
    auto* Whitespace = MV_CREATE_TOOLBAR_ACTION(tb, "text.whitespace");
    Whitespace->setObjectName(QStringLiteral("textToolbar.whitespace"));
    Whitespace->setChecked(isWhitespaceVisible());
    connect(Whitespace, &QAction::triggered, this, &QTextView::setWhitespaceVisible);
    auto* Minimap = MV_CREATE_TOOLBAR_ACTION(tb, "text.minimap");
    Minimap->setObjectName(QStringLiteral("textToolbar.minimap"));
    Minimap->setChecked(IsMinimapEnabled());
    connect(Minimap, &QAction::triggered, this, [this](bool On) { SetMinimapEnabled(On); });
    connect(&TextMinimapSettingsNotifier::Instance(), &TextMinimapSettingsNotifier::Changed, Minimap, [this, Minimap] {
        const QSignalBlocker Block(Minimap); Minimap->setChecked(IsMinimapEnabled());
    });
    auto* roAction = MV_CREATE_TOOLBAR_ACTION(tb, "text.readOnly");
    roAction->setChecked(isReadOnly());
    connect(roAction, &QAction::toggled, this, &QTextView::setReadOnly);
    connect(this, &QTextView::statusChanged, tb, [this, roAction, Wrap, Whitespace, Minimap] {
        for (const auto& Item : {std::pair{roAction, isReadOnly()}, std::pair{Wrap, isWordWrapEnabled()}, std::pair{Whitespace, isWhitespaceVisible()},
                                 std::pair{Minimap, IsMinimapEnabled()}}) {
            const QSignalBlocker Block(Item.first); Item.first->setChecked(Item.second);
        }
    });

    return tb;
}

void QTextView::ChooseEditorFont()
{
    bool ok = false;
    hc::fonts::RegisterBundledFonts();
    const QFont font = QFontDialog::getFont(&ok, editorFont(), this);
    if (!ok) return;
    setEditorFont(font);
    AppSettings Settings;
    Settings.setValue("textView/fontFamily", font.family());
    Settings.setValue("textView/fontSize", qBound(6, font.pointSize(), 72));
}

bool QTextView::promptOpenModeForFile(const QString& filePath, TextFileSession::OpenMode& openMode) const
{
    const QFileInfo info(filePath);
    if (!TextFileSession::shouldPromptForLargeFile(info.size())) {
        openMode = TextFileSession::OpenMode::Full;
        return true;
    }

    hc::ui::MessageDialog box(const_cast<QTextView*>(this));
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(tr("대용량 파일 열기"));
    box.setText(tr("이 파일은 %1 MB 입니다.").arg(QString::number(static_cast<double>(info.size()) / (1024.0 * 1024.0), 'f', 1)));
    box.setInformativeText(tr("전체 로드는 메모리 사용량이 커질 수 있습니다. 제한 모드는 앞부분만 읽기 전용으로 엽니다."));

    QPushButton* fullButton = box.addButton(tr("전체 로드"), QMessageBox::AcceptRole);
    QPushButton* limitedButton = box.addButton(tr("제한 모드"), QMessageBox::ActionRole);
    box.addButton(QMessageBox::Cancel);
    box.exec();

    if (box.clickedButton() == fullButton) {
        openMode = TextFileSession::OpenMode::Full;
        return true;
    }
    if (box.clickedButton() == limitedButton) {
        openMode = TextFileSession::OpenMode::LimitedPreview;
        return true;
    }
    return false;
}

bool QTextView::ensureEditorBackend()
{
    if (m_editor)
        return true;

    m_editor = TextEditorBackendFactory::createDefault(this, this);
    if (!m_editor || !m_editor->widget()) {
        m_editor = nullptr;
        return false;
    }

    if (layout())
        layout()->addWidget(m_editor->widget());

    connect(m_editor, &QObject::destroyed, this, [this] {
        m_editor = nullptr;
    });
    connect(m_editor, &ITextEditorBackend::modificationChanged,
            this, &QBaseView::modifiedChanged);
    connect(m_editor, &ITextEditorBackend::cursorPositionChanged, this,
            [this](int line, int index) {
                const QScopedValueRollback Guard(updatingTextMetrics_, true);
                m_cachedCurrentLine = line + 1;
                m_cachedCurrentColumn = index + 1;
                emit statusChanged();
            });
    connect(m_editor, &ITextEditorBackend::linesChanged, this, [this] {
        const QScopedValueRollback Guard(updatingTextMetrics_, true);
        m_cachedLineCount = qMax(1, m_editor ? m_editor->lineCount() : 1);
        if (m_ruler && m_editor)
            m_ruler->setLeftMarginWidth(m_editor->leftMarginWidth());
        emit statusChanged();
    });
    connect(m_editor, &ITextEditorBackend::textChanged, this, [this] {
        const QScopedValueRollback Guard(updatingTextMetrics_, true);
        updateMetrics();
        scheduleHotExitBackup();
        emit statusChanged();
    });
    connect(m_editor, &ITextEditorBackend::selectionChanged, this, [this] {
        const QScopedValueRollback Guard(updatingTextMetrics_, true);
        updateMetrics();
        emit statusChanged();
        updateCopyAvailability();
    });

    if (QAbstractScrollArea* area = m_editor->scrollArea()) {
        if (QScrollBar* horizontalScrollBar = area->horizontalScrollBar()) {
            connect(horizontalScrollBar, &QScrollBar::valueChanged, this, [this, horizontalScrollBar]{
                if (m_ruler) {
                    m_ruler->setScrollOffset(horizontalScrollBar->value());
                    m_ruler->setLeftMarginWidth(m_editor->leftMarginWidth());
                }
            });
        }
    }

    // 눈금자에 에디터 폰트 설정
    if (m_ruler) {
        m_ruler->setEditorFont(m_editor->editorFont());
    }

    applyEditorSettings();
    m_editor->applyThemeColors(currentTheme() == Dark);
    updateMetrics();
    updateCopyAvailability();

    if (auto* Direct = dynamic_cast<ScintillaQtDirectBackend*>(m_editor.data())) {
        m_minimap = new TextMinimap(this, Direct);
        connect(m_minimap, &TextMinimap::FirstMatchReady, this, [this](int Start, int Length) {
            if (!std::exchange(pendingFirstMatch_, false) || !IsFindBarVisible()) return;
            if (!m_findWidget->isSearchInSelection()) m_editor->setSelectionByPos(Start, Start + Length);
            setCurrentMatchHighlight(Start, Length, true);
        });
        // The find bar and minimap share the completed count.
        connect(m_minimap, &TextMinimap::SearchFinished, this, [this](int Count) {
            if (!m_findWidget || !m_findWidget->isVisible())
                return;
            pendingFirstMatch_ = false;
            Q_UNUSED(Count);
            refreshMatches();
            updateExcludedCount();
        });
        m_marks = new WordMarks(this, Direct);
    }
    return true;
}

void QTextView::loadPersistedEditorPreferences()
{
    applyPersistedEditorPreferences(m_editorSettings);
    // Freeze the migrated/default mode before any other preference creates a
    // textView section, so a new profile does not later resemble a legacy one.
    AppSettings Settings;
    if (!Settings.contains("textView/wordWrapMode"))
        Settings.setValue("textView/wordWrapMode", int(m_editorSettings.wrapMode));
}

void QTextView::ReloadPreferences()
{
    if (!m_editor) return;
    ThemeManager::instance().ReloadColorOverrides();
    const bool ReadOnly = m_editorSettings.readOnly;
    applyPersistedEditorPreferences(m_editorSettings);
    m_editorSettings.readOnly = ReadOnly;
    if (isLimitedPreviewMode()) {
        m_editorSettings.showCodeFolding = false;
        m_editorSettings.showIndentationGuides = false;
        m_editorSettings.braceMatching = false;
    }
    AppSettings Settings;
    auto Font = editorFont();
    const auto Family = Settings.value("textView/fontFamily").toString();
    if (!Family.isEmpty()) { hc::fonts::RegisterBundledFonts(Family); Font.setFamily(Family); }
    const int Size = Settings.value("textView/fontSize").toInt();
    if (Size >= 6 && Size <= 72) Font.setPointSize(Size);
    m_editor->setEditorFont(Font);
    applyEditorSettings();
    if (m_ruler) {
        m_ruler->setEditorFont(Font);
        m_ruler->setVisible(!property("hc.compactPreview").toBool() && Settings.value("textView/showRuler").toBool());
    }
    if (m_minimap)
        m_minimap->ReloadSettings();
    if (m_marks)
        m_marks->ReloadSettings();
    if (IsFindBarVisible()) {
        highlightStyle_ = MatchStyle::FromJson(Settings.value("textView").toJsonObject()["searchHighlight"].toObject());
        updateSearchIndicatorColors();
        updateSearchScope();
        refreshMatches();
    }
    emit statusChanged();
}

void QTextView::applyPersistedEditorPreferences(ScintillaEditorSettings& settings) const
{
    AppSettings persisted;
    settings.showLineNumbers = persisted.value("textView/showLineNumbers").toBool();
    settings.autoIndent = persisted.value("textView/autoIndent").toBool();
    const auto Text = persisted.value("textView").toJsonObject();
    settings.wrapMode = static_cast<ScintillaEditorSettings::WrapMode>(
        qBound(0, hc::defaults::edit::TextWrapMode(Text, persisted.contains("textView")), 3));
    settings.currentLineStyle_ = hc::document::CurrentLineStyle::FromText(Text);
    auto& Caret = settings.caret_;
    const auto LoadMode = [&](const QString& Prefix, ScintillaEditorSettings::CaretOptions::Mode& Mode) {
        Mode.shape_ = qBound(1, persisted.value(Prefix).toInt(), 3);
        Mode.line_ = qBound(1, persisted.value(Prefix + "Line").toInt(), 20);
        Mode.bar_ = qBound(1, persisted.value(Prefix + "Bar").toInt(), 6);
    };
    LoadMode("textView/caretInsert", Caret.insert_);
    LoadMode("textView/caretOverwrite", Caret.overwrite_);
    Caret.hangul_ = qBound(1, persisted.value("textView/caretHangul").toInt(), 4);
    Caret.language_ = qBound(1, persisted.value("textView/caretLanguage").toInt(), 4);
    Caret.after_ = persisted.value("textView/caretAfter").toBool();
    Caret.hidden_ = persisted.value("textView/caretHidden").toBool();
    settings.wrapVisualFlags = persisted.value("textView/wrapVisualFlags").toInt() & ScintillaEditorSettings::WrapFlagMask;
    settings.wrapIndentMode = static_cast<ScintillaEditorSettings::WrapIndentMode>(qBound(0, persisted.value("textView/wrapIndentMode").toInt(), 3));
    settings.tabWidth = qBound(1, persisted.value("textView/tabWidth").toInt(), 16);
    settings.useTabs = persisted.value("textView/useTabs").toBool();
    // A document's own indentation (detected or chosen in the status bar) survives preference reloads.
    if (documentIndentation_) { settings.useTabs = documentIndentation_->first; settings.tabWidth = documentIndentation_->second; }
    settings.showIndentationGuides = persisted.value("textView/showIndentationGuides").toBool();
    const int indentGuideValue = persisted.value("textView/indentGuideStyle").toInt();
    settings.indentGuideStyle = static_cast<ScintillaEditorSettings::IndentGuideStyle>(
        qBound(static_cast<int>(ScintillaEditorSettings::IndentGuideReal),
               indentGuideValue,
               static_cast<int>(ScintillaEditorSettings::IndentGuideLookBoth)));
    settings.showWhitespace = persisted.value("textView/showWhitespace").toBool();
    settings.showCodeFolding = persisted.value("textView/showCodeFolding").toBool();
    settings.braceMatching = persisted.value("textView/braceHighlight").toBool();
    settings.lineSpacingScale = qBound(1.0, persisted.value("textView/lineSpacing").toDouble(), 3.0);
    const int fontRenderingValue = persisted.value("textView/fontRendering").toInt();
    settings.fontRendering = static_cast<ScintillaEditorSettings::FontRenderingMode>(
        qBound(static_cast<int>(ScintillaEditorSettings::Default),
               fontRenderingValue,
               static_cast<int>(ScintillaEditorSettings::LcdOptimized)));

    const int changeHistoryValue = persisted.value("textView/changeHistoryMode").toInt();
    settings.changeHistoryMode = static_cast<ScintillaEditorSettings::ChangeHistoryMode>(
        qBound(static_cast<int>(ScintillaEditorSettings::ChangeHistoryOff),
               changeHistoryValue,
               static_cast<int>(ScintillaEditorSettings::ChangeHistoryBoth)));
}

void QTextView::applyEditorSettings()
{
    AppSettings Settings;
    const auto RenderingValue = [&Settings](const char* Key, double Minimum, double Maximum) {
        const double Default = hc::defaults::edit::ViewValue(Key).toDouble();
        bool Valid = false; const double Value = Settings.value(Key).toDouble(&Valid);
        return Valid && std::isfinite(Value) && Value >= Minimum && Value <= Maximum ? Value : Default;
    };
    mrst::scintilla::setTextMask(Settings.value("textView/mask/enabled").toBool(),
        RenderingValue("textView/mask/gamma", .5, 3.0), RenderingValue("textView/mask/strength", .5, 2.0));
    if (m_editor) m_editor->widget()->update();
    lastWrapMode_ = m_editorSettings.wrapMode != ScintillaEditorSettings::WrapNone ? int(m_editorSettings.wrapMode)
        : qBound(1, Settings.value("textView/wordWrapLastMode").toInt(), 3);
    if (auto* Wrap = findChild<QComboBox*>("wordWrapMode")) { const QSignalBlocker Block(Wrap); Wrap->setCurrentIndex(WordWrapMode()); }
    if (m_ruler) {
        hc::fonts::RegisterBundledFonts(Settings.value("textView/rulerFontFamily").toString());
        QFont RulerFont(Settings.value("textView/rulerFontFamily").toString());
        RulerFont.setPointSize(qBound(6, Settings.value("textView/rulerFontSize").toInt(), 36));
        m_ruler->SetLabelFont(RulerFont);
    }
    if (m_editor) {
        m_editor->applySettings(m_editorSettings);
        if (m_ruler)
            m_ruler->setLeftMarginWidth(m_editor->leftMarginWidth());
    }
}

void QTextView::showGoToLineDialog()
{
    if (!m_editor)
        return;

    QDialog dialog(this);
    dialog.setWindowTitle(tr("줄/열 이동"));
    auto* layout = new QVBoxLayout(&dialog);

    auto* label = new QLabel(tr("이동할 위치를 줄[:열] 형식으로 입력하세요.\n예: 42 또는 42:5"), &dialog);
    layout->addWidget(label);

    auto* edit = new QLineEdit(&dialog);
    edit->setText(QStringLiteral("%1:%2").arg(currentLine()).arg(currentColumn()));
    edit->selectAll();
    edit->setPlaceholderText(tr("줄[:열]"));
    layout->addWidget(edit);

    auto* rangeLabel = new QLabel(tr("현재 문서: 1–%1줄").arg(lineCount()), &dialog);
    layout->addWidget(rangeLabel);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);

    const QRegularExpression pattern(QStringLiteral("^\\s*(\\d+)(?:\\s*[:;,]\\s*(\\d+))?\\s*$"));
    auto updateOkButton = [edit, buttons, pattern] {
        buttons->button(QDialogButtonBox::Ok)->setEnabled(pattern.match(edit->text()).hasMatch());
    };
    connect(edit, &QLineEdit::textChanged, &dialog, updateOkButton);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    updateOkButton();
    // Product dialog frame: the instruction becomes the header subtitle, OK · Cancel the footer band.
    label->hide();
    hc::ui::ApplyDialogFrame(&dialog, buttons, {{}, label->text(), fm::ui::glyph::ArrowRight});

    if (dialog.exec() != QDialog::Accepted)
        return;

    const auto match = pattern.match(edit->text());
    if (!match.hasMatch())
        return;

    const int line = match.captured(1).toInt();
    const int column = match.captured(2).isEmpty() ? 1 : match.captured(2).toInt();
    goToPosition(line, column);
}

void QTextView::updateMetrics()
{
    hc::startup::Span InputTrace("input.detail.updateMetrics");
    if (!m_editor)
        return;

    m_cachedLineCount = qMax(1, m_editor->lineCount());

    ScintillaDocument::Metrics metrics;
    metrics.lineCount = m_cachedLineCount;
    metrics.currentLine = qMax(1, m_cachedCurrentLine);
    metrics.currentColumn = qMax(1, m_cachedCurrentColumn);
    metrics.characterCount = characterCount();
    metrics.selectedCharacterCount = selectedCharacterCount();
    m_document.setMetrics(metrics);
}

ScintillaDocument::LineEnding QTextView::toDocumentLineEnding(LineEnding ending)
{
    switch (ending) {
        case LF:
            return ScintillaDocument::LF;
        case CR:
            return ScintillaDocument::CR;
        case CRLF:
        default:
            return ScintillaDocument::CRLF;
    }
}

QTextView::LineEnding QTextView::fromDocumentLineEnding(ScintillaDocument::LineEnding ending)
{
    switch (ending) {
        case ScintillaDocument::LF:
            return LF;
        case ScintillaDocument::CR:
            return CR;
        case ScintillaDocument::CRLF:
        default:
            return CRLF;
    }
}

QTextView::LineEnding QTextView::detectLineEnding(const QString& text)
{
    if (text.contains(QStringLiteral("\r\n")))
        return CRLF;
    if (text.contains(QLatin1Char('\r')))
        return CR;
    return LF;
}

QString QTextView::newHotExitUntitledId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

// ═══════════════════════════════════════════════════════════
// 찾기/바꾸기 위젯
// ═══════════════════════════════════════════════════════════
void QTextView::setupFindWidget()
{
    m_findWidget = new FindReplaceWidget(this);
    m_findWidget->setVisible(false);

    if (m_editor && m_editor->scrollArea()) {
        auto* Area = m_editor->scrollArea();
        Area->installEventFilter(this);
        Area->viewport()->installEventFilter(this);
        connect(m_editor, &ITextEditorBackend::viewportScrolled, this, [this] {
            if (!IsFindBarVisible()) return;
            positionFindBar();
            queueMatchRefresh();
        });
        connect(m_editor, &ITextEditorBackend::textEdited, this, [this](qint64 Pos, qint64 Removed, qint64 Inserted) {
            // Scintilla reports deletion and insertion separately, in UTF-8 bytes.
            const auto Adjust = [&](int Edge, bool RightEdge = false) {
                if (Edge < Pos || (Edge == Pos && !RightEdge)) return Edge;
                return int(qMax(Pos, Edge - Removed) + Inserted);
            };
            if (findOrigin_) {
                auto& Origin = *findOrigin_;
                for (auto* Edge : {&Origin.anchor_, &Origin.caret_})
                    Edge->position_ = Adjust(Edge->position_, Edge->rightEdge_);
                Origin.selections_.clear();
            }
            if (replacing_ || !IsFindBarVisible()) return;
            if (m_findWidget->isSearchInSelection()) {
                m_findWidget->setSelectionRange(Adjust(m_findWidget->selectionRangeStart()),
                                                Adjust(m_findWidget->selectionRangeEnd()));
            } else m_findWidget->setSearchInSelectionEnabled(false);
            resetSearch();
            m_searchDebounceTimer->start();
        });
    }
    connect(m_findWidget, &FindReplaceWidget::geometryChanged, this, [this] {
        if (IsFindBarVisible()) positionFindBar();
    });
    connectFindWidgetSignals();
}

void QTextView::connectFindWidgetSignals()
{
    // 검색어를 연속해서 입력하는 동안 중간 요청은 합친다.
    m_searchDebounceTimer = new QTimer(this);
    m_searchDebounceTimer->setSingleShot(true);
    m_searchDebounceTimer->setInterval(100);
    connect(m_searchDebounceTimer, &QTimer::timeout, this, &QTextView::performSearch);

    connect(m_findWidget, &FindReplaceWidget::findTextChanged, this, [this](const QString&) {
        resetSearch();
        firstNavigation_ = false;
        m_searchDebounceTimer->start();
    });
    connect(m_findWidget, &FindReplaceWidget::findNext, this, &QTextView::performFindNext);
    connect(m_findWidget, &FindReplaceWidget::findPrev, this, &QTextView::performFindPrev);
    connect(m_findWidget, &FindReplaceWidget::replaceRequested, this, &QTextView::performReplace);
    connect(m_findWidget, &FindReplaceWidget::replaceAllRequested, this, &QTextView::performReplaceAll);
    connect(m_findWidget, &FindReplaceWidget::excludeRequested, this, &QTextView::performExclude);
    connect(m_findWidget, &FindReplaceWidget::closed, this, &QTextView::hideFindBar);
    connect(m_findWidget, &FindReplaceWidget::optionsChanged, this, [this] {
        // A pending user edit still owns its debounced search. Changing just an
        // option must not move the caret or scroll a freshly opened document.
        const bool Typed = m_searchDebounceTimer->isActive() && !firstNavigation_;
        resetSearch();
        if (Typed) { firstNavigation_ = false; performSearch(); }
        else { updateSearchScope(); updateMatchCount(); }
    });
    connect(m_findWidget, &FindReplaceWidget::restoreRequested, this, [this] {
        clearExcludedRanges();
        refreshMatches();
    });
}

bool QTextView::eventFilter(QObject* Object, QEvent* Event)
{
    if (m_findWidget && IsFindBarVisible() && m_editor && m_editor->scrollArea()) {
        if (Event->type() == QEvent::Resize || Event->type() == QEvent::Move) {
            positionFindBar();
            queueMatchRefresh();
        }
        if (Event->type() == QEvent::MouseButtonPress || Event->type() == QEvent::KeyPress) {
            if (auto* Direct = dynamic_cast<ScintillaQtDirectBackend*>(m_editor.data()); Direct && hiddenSelection_) {
                Direct->Send(SCI_HIDESELECTION, 0);
                hiddenSelection_ = false;
            }
        }
        if (Event->type() == QEvent::MouseButtonRelease || Event->type() == QEvent::KeyRelease) {
            const int Start = m_editor->selectionStartPos(), End = m_editor->selectionEndPos();
            if (Start < End && (Start != m_currentMatchStart || End != Start + m_currentMatchLength)) {
                m_findWidget->setSelectionRange(Start, End);
                m_findWidget->setSearchInSelectionEnabled(true);
                if (m_findWidget->isSearchInSelection()) {
                    resetSearch();
                    updateSearchScope();
                    updateMatchCount();
                }
            }
        }
    }
    return QBaseView::eventFilter(Object, Event);
}

void QTextView::positionFindBar()
{
    if (!m_editor || !m_editor->scrollArea()) return;
    auto* Viewport = m_editor->scrollArea()->viewport();
    const auto Origin = Viewport->mapTo(this, QPoint());
    QRect Match;
    auto* Direct = dynamic_cast<ScintillaQtDirectBackend*>(m_editor.data());
    if (Direct && hasCurrentMatch()) {
        const QPoint Start = Direct->pointFromPosition(m_currentMatchStart);
        const QPoint End = Direct->pointFromPosition(m_currentMatchStart + m_currentMatchLength);
        const int Right = Start.y() == End.y() ? End.x() : Viewport->width();
        Match = QRect(Origin + Start, QSize(qMax(1,Right-Start.x()), Direct->textHeight(Direct->lineFromPosition(m_currentMatchStart))));
    }
    m_findWidget->Place(QRect(Origin, Viewport->size()), Match);
}

void QTextView::showFindBar(bool replaceMode, bool SelectionOnly)
{
    if (!m_findWidget || !m_editor) return;
    // Switching between find and replace must preserve the original caret and selection direction.
    if (auto* Direct = dynamic_cast<ScintillaQtDirectBackend*>(m_editor.data()); Direct && m_findWidget->isHidden()) {
        const int Anchor = int(Direct->Send(SCI_GETANCHOR));
        const int Caret = int(Direct->Send(SCI_GETCURRENTPOS));
        findOrigin_ = FindOrigin{Direct->firstVisibleLine(), int(Direct->Send(SCI_GETXOFFSET)),
            {Anchor, Anchor > Caret}, {Caret, Caret > Anchor}, {}};
        // Retain additional carets, virtual space and rectangular selections until the text changes.
        if (Direct->Send(SCI_GETSELECTIONS) > 1 || Direct->Send(SCI_GETSELECTIONMODE) != SC_SEL_STREAM ||
            Direct->Send(SCI_GETSELECTIONNCARETVIRTUALSPACE) || Direct->Send(SCI_GETSELECTIONNANCHORVIRTUALSPACE)) {
            auto& Selections = findOrigin_->selections_;
            Selections.resize(Direct->Send(SCI_GETSELECTIONSERIALIZED));
            Direct->Send(SCI_GETSELECTIONSERIALIZED, 0, reinterpret_cast<qintptr>(Selections.data()));
        }
    }
    const bool Capture = !IsFindBarVisible() || m_editor->widget()->hasFocus() || SelectionOnly;
    if (Capture) {
        resetSearch();
        const QSignalBlocker Block(m_findWidget);
        const int Start = m_editor->selectionStartPos(), End = m_editor->selectionEndPos();
        const auto* Direct = dynamic_cast<ScintillaQtDirectBackend*>(m_editor.data());
        const bool Multi = Start < End && Direct && Direct->lineFromPosition(Start) != Direct->lineFromPosition(End);
        m_findWidget->setSelectionRange(Start, End);
        m_findWidget->setSearchInSelectionEnabled(Start < End);
        m_findWidget->setSearchInSelectionChecked(Multi || SelectionOnly);
        if (!Multi && !SelectionOnly) {
            const auto Seed = Start < End ? m_editor->selectedText() : m_editor->WordAtCaret();
            if (!Seed.isEmpty()) m_findWidget->SetSearchText(Seed);
        }
        highlightStyle_ = MatchStyle::FromJson(AppSettings().value("textView").toJsonObject()["searchHighlight"].toObject());
    }
    m_findWidget->setReplaceMode(replaceMode);
    positionFindBar();
    m_findWidget->show();
    if (m_marks) m_marks->FindBarChanged();
    m_findWidget->focusSearchField();
    if (Capture) {
        updateSearchIndicatorColors();
        updateSearchScope();
        updateMatchCount();
    }
}

bool QTextView::IsFindBarVisible() const
{
    return m_findWidget && m_findWidget->isVisible();
}

void QTextView::hideFindBar()
{
    if (!m_findWidget)
        return;

    const auto Origin = std::exchange(findOrigin_, std::nullopt);
    m_findWidget->setVisible(false);
    resetSearch();
    const QSignalBlocker Block(m_findWidget);
    m_findWidget->setSearchInSelectionEnabled(false);

    // 에디터로 포커스 반환
    if (m_editor && m_editor->widget())
        m_editor->widget()->setFocus();

    // Setting the caret can scroll it into view, so restore the viewport last.
    if (auto* Direct = dynamic_cast<ScintillaQtDirectBackend*>(m_editor.data()); Direct && Origin) {
        Direct->setSelectionByPos(Origin->anchor_.position_, Origin->caret_.position_);
        if (!Origin->selections_.isEmpty())
            Direct->Send(SCI_SETSELECTIONSERIALIZED, 0, reinterpret_cast<qintptr>(Origin->selections_.constData()));
        Direct->Send(SCI_CHOOSECARETX);
        Direct->Send(SCI_SETFIRSTVISIBLELINE, Origin->firstRow_);
        Direct->Send(SCI_SETXOFFSET, Origin->xOffset_);
    }
    if (m_marks) m_marks->FindBarChanged();
}

void QTextView::performSearch()
{
    if (!m_editor || !m_findWidget)
        return;
    m_searchDebounceTimer->stop();
    if (firstNavigation_) {
        updateSearchScope();
        updateMatchCount();
        return;
    }

    const QString text = m_findWidget->searchText();
    if (text.isEmpty()) {
        clearCurrentMatchHighlight();
        m_searchResumePos = -1;
        m_findWidget->setMatchCount(0);
        return;
    }

    clearCurrentMatchHighlight();
    updateSearchScope();
    m_searchResumePos = -1;

    firstNavigation_ = true;
    // 자동 스크롤 옵션이 켜져 있으면 첫 번째 매치로 이동
    const auto RangeLength = m_findWidget->isSearchInSelection()
        ? m_findWidget->selectionRangeEnd() - m_findWidget->selectionRangeStart() : m_editor->documentLength();
    pendingFirstMatch_ = m_minimap && RangeLength >= 256 * 1024 && m_findWidget->isAutoScrollToFirst()
        && static_cast<ScintillaQtDirectBackend*>(m_editor.data())->Send(SCI_GETCODEPAGE) == SC_CP_UTF8;
    if (pendingFirstMatch_) {
        const int Start = m_findWidget->isSearchInSelection() ? m_findWidget->selectionRangeStart() : 0;
        auto* Direct = static_cast<ScintillaQtDirectBackend*>(m_editor.data());
        const int End = Direct->positionFromLine(Direct->lineFromPosition(Start + 8192));
        if (End > Start && findInRange(Start, End, true, false, true)) pendingFirstMatch_ = false;
    }
    else if (m_findWidget->isAutoScrollToFirst()) {
        if (m_findWidget->isSearchInSelection()) {
            findInSelectionRange(true, true, true);
        } else {
            findInRange(0, m_editor->documentLength(), true, true, true);
        }
    }

    updateMatchCount();

}

void QTextView::performFindNext() { navigateMatch(true); }
void QTextView::performFindPrev() { navigateMatch(false); }

void QTextView::navigateMatch(bool Forward)
{
    if (!m_findWidget || !m_editor || m_findWidget->searchText().isEmpty()) return;
    pendingFirstMatch_ = false;
    if (m_searchDebounceTimer->isActive()) {
        m_searchDebounceTimer->stop();
        updateSearchScope();
        updateMatchCount();
    }
    const bool Boundary = firstNavigation_ || (!hasCurrentMatch() && m_searchResumePos < 0);
    if (m_findWidget->isSearchInSelection())
        findInSelectionRange(Forward, true, Boundary);
    else
        findInRange(0, m_editor->documentLength(), Forward, true, Boundary);
}

void QTextView::performReplace()
{
    if (!m_editor || m_editor->isReadOnly() || !hasCurrentMatch()) return;
    const int Start = m_currentMatchStart;
    const int End = Start + m_currentMatchLength;
    m_editor->setSearchTargetRange(Start, End);
    if (m_editor->searchInTarget(m_findWidget->searchText(), currentSearchFlags()) != Start || m_editor->targetEnd() != End)
        return;
    const int Before = m_editor->documentLength();
    const QScopedValueRollback Guard(replacing_, true);
    clearCurrentMatchHighlight();
    m_editor->replaceInTarget(m_findWidget->replaceText());
    const int Delta = m_editor->documentLength() - Before;
    if (m_findWidget->isSearchInSelection())
        m_findWidget->setSelectionRange(m_findWidget->selectionRangeStart(), m_findWidget->selectionRangeEnd() + Delta);
    else m_findWidget->setSearchInSelectionEnabled(false);
    for (auto& Range : m_excludedRanges)
        if (Range.first >= End) Range.first += Delta;
    m_searchResumePos = End + Delta;
    updateSearchScope();
    updateMatchCount();
    performFindNext();
}

void QTextView::performReplaceAll()
{
    if (!m_findWidget || !m_editor)
        return;

    if (m_editor->isReadOnly()) return;
    const QString searchStr = m_findWidget->searchText();
    const QString replaceStr = m_findWidget->replaceText();
    if (searchStr.isEmpty())
        return;


    // 선택 영역에서 검색 모드
    const bool inSelection = m_findWidget->isSearchInSelection();
    const int rangeStart = inSelection ? m_findWidget->selectionRangeStart() : 0;
    const int rangeEnd = inSelection ? m_findWidget->selectionRangeEnd() : m_editor->documentLength();

    const int flags = currentSearchFlags();

    // 제외된 범위를 건너뛰며 역순으로 치환 (오프셋 유지 위해)
    // 먼저 모든 매치 위치를 수집
    QVector<QPair<int,int>> matches;
    int pos = rangeStart;
    while (pos < rangeEnd) {
        m_editor->setSearchTargetRange(pos, rangeEnd);
        int found = m_editor->searchInTarget(searchStr, flags);
        if (found < 0) break;
        int matchEnd = m_editor->targetEnd();
        int matchLen = matchEnd - found;
        if (matchLen <= 0) { pos = found + 1; continue; }

        if (!isExcludedRange(found, matchLen)) matches.append({found, matchLen});
        pos = matchEnd;
    }

    if (matches.isEmpty()) return;
    const QScopedValueRollback Guard(replacing_, true);
    const int Before = m_editor->documentLength();
    auto* Direct = dynamic_cast<ScintillaQtDirectBackend*>(m_editor.data());
    if (Direct) Direct->Send(SCI_BEGINUNDOACTION);
    for (auto I = matches.crbegin(); I != matches.crend(); ++I) {
        const int End = I->first + I->second;
        m_editor->setSearchTargetRange(I->first, End);
        if (m_editor->searchInTarget(searchStr, flags) == I->first && m_editor->targetEnd() == End)
            m_editor->replaceInTarget(replaceStr);
    }
    if (Direct) Direct->Send(SCI_ENDUNDOACTION);
    if (inSelection)
        m_findWidget->setSelectionRange(rangeStart, rangeEnd + (m_editor->documentLength() - Before));
    else m_findWidget->setSearchInSelectionEnabled(false);
    resetSearch();
    updateSearchScope();
    updateMatchCount();
}

void QTextView::performExclude()
{
    if (!m_editor || !hasCurrentMatch()) return;
    const int Start = m_currentMatchStart, Length = m_currentMatchLength;
    m_excludedRanges.append({Start, Length});
    for (int Id : {kExcludeBackgroundIndicatorId, kExcludeBorderIndicatorId, kExcludeStrikeIndicatorId})
        m_editor->applyIndicator(Id, Start, Length);
    m_searchResumePos = Start + Length;
    clearCurrentMatchHighlight();
    updateExcludedCount();
    performFindNext();
    if (!hasCurrentMatch()) updateSearchScope();
    refreshMatches();
}

void QTextView::clearExcludedRanges()
{
    if (!m_editor)
        return;

    if (!m_excludedRanges.isEmpty()) {
        m_editor->clearAllIndicator(kExcludeBackgroundIndicatorId);
        m_editor->clearAllIndicator(kExcludeBorderIndicatorId);
        m_editor->clearAllIndicator(kExcludeStrikeIndicatorId);
        m_excludedRanges.clear();
    }

    m_searchResumePos = -1;
    updateExcludedCount();
}

void QTextView::updateExcludedCount()
{
    if (m_findWidget)
        m_findWidget->setExcludedCount(m_excludedRanges.size());
}

void QTextView::updateSearchIndicatorColors()
{
    if (!m_editor)
        return;
    const auto& Colors = fm::style::ThemeManager::instance().colors();
    const auto Alpha = [](QColor Color, int Value) { Color.setAlpha(Value); return Color; };
    // Recolor existing ranges on theme changes without repeating the search.
    if (auto* Direct = dynamic_cast<ScintillaQtDirectBackend*>(m_editor.data())) {
        highlightStyle_.Apply(*Direct);
        m_editor->setIndicatorStyle(kScopeIndicator, INDIC_FULLBOX, Alpha(palette().highlight().color(), 46));
        Direct->Send(SCI_INDICSETOUTLINEALPHA, kScopeIndicator, 0);
    }
    m_editor->setIndicatorStyle(kExcludeBackgroundIndicatorId, 8, Alpha(Colors[fm::style::Token::DangerBg], 150));
    m_editor->setIndicatorStyle(kExcludeBorderIndicatorId, 7, Alpha(Colors[fm::style::Token::DangerLine], 170));
    m_editor->setIndicatorStyle(kExcludeStrikeIndicatorId, 5, Colors[fm::style::Token::Fg3]);
}

void QTextView::resetSearch()
{
    pendingFirstMatch_ = false;
    firstNavigation_ = true;
    m_searchDebounceTimer->stop();
    clearCurrentMatchHighlight();
    clearMatchIndicators();
    clearExcludedRanges();
    if (m_minimap) m_minimap->ClearSearch();
    if (m_editor) {
        m_editor->clearAllIndicator(kScopeIndicator);
        if (auto* Direct = dynamic_cast<ScintillaQtDirectBackend*>(m_editor.data()); Direct && hiddenSelection_)
            Direct->Send(SCI_HIDESELECTION, 0);
    }
    hiddenSelection_ = false;
    m_findWidget->setMatchCount(-1);
    updateResultActions();
}

void QTextView::updateSearchScope()
{
    m_editor->clearAllIndicator(kScopeIndicator);
    const bool Scoped = m_findWidget->isSearchInSelection();
    if (Scoped) {
        const int Start = m_findWidget->selectionRangeStart();
        m_editor->applyIndicator(kScopeIndicator, Start, m_findWidget->selectionRangeEnd() - Start);
    }
    // Scintilla draws the normal selection over indicators. Keep the actual
    // selection for copy, but show the scope and current hit independently.
    if (auto* Direct = dynamic_cast<ScintillaQtDirectBackend*>(m_editor.data())) {
        const bool Hide = Scoped || hasCurrentMatch();
        if (Hide != hiddenSelection_) Direct->Send(SCI_HIDESELECTION, Hide);
        hiddenSelection_ = Hide;
        Direct->SetSearchLine(hasCurrentMatch() && highlightStyle_.number_
            ? Direct->lineFromPosition(m_currentMatchStart) : -1, highlightStyle_.activeColor_);
    }
}

void QTextView::clearMatchIndicators()
{
    if (!m_editor) return;
    for (int Id : {MatchStyle::Other, MatchStyle::OtherText})
        m_editor->clearAllIndicator(Id);
}

void QTextView::queueMatchRefresh()
{
    if (highlightsQueued_) return;
    highlightsQueued_ = true;
    QTimer::singleShot(0, this, [this] {
        highlightsQueued_ = false;
        if (IsFindBarVisible()) refreshMatches();
    });
}

void QTextView::updateResultActions()
{
    const auto* Search = m_minimap ? &m_minimap->Search() : nullptr;
    int Count = -1, Ordinal = 0;
    if (Search && Search->Active() && Search->Complete()) {
        Count = qMax(0, Search->Count() - int(m_excludedRanges.size()));
        if (hasCurrentMatch()) {
            const auto& Hits = Search->Hits();
            const auto It = std::lower_bound(Hits.begin(), Hits.end(), m_currentMatchStart,
                [](const auto& Hit, int Start) { return Hit.start_ < Start; });
            if (It != Hits.end() && It->start_ == m_currentMatchStart) {
                Ordinal = int(It - Hits.begin()) + 1;
                for (const auto& Range : m_excludedRanges)
                    if (Range.first < m_currentMatchStart) --Ordinal;
            }
        }
        m_findWidget->setMatchCount(Count, Ordinal);
    }
    m_findWidget->SetResultActions(hasCurrentMatch(), Count > 0 || hasCurrentMatch(), m_editor && !m_editor->isReadOnly());
}

void QTextView::refreshMatches()
{
    if (!m_editor || !m_minimap || !m_minimap->SearchIsCurrent()) return;
    const auto& Search = m_minimap->Search();
    if (!Search.Complete()) return;
    updateResultActions();
    clearMatchIndicators();
    if (!Search.Count() || highlightStyle_.other_ == MatchStyle::Hidden) return;
    const auto& Source = m_minimap->Source();
    const auto& Key = Search.CurrentKey();
    const int First = Source.FirstVisibleRow();
    const int Last = qMin(Source.DisplayRows()-1, First + Source.RowsOnScreen() + 1);
    const auto Start = qMax(Key.start_, Source.LineStart(Source.LineOfRow(First)));
    const auto End = qMin(Key.end_ < 0 ? Source.Length() : Key.end_, Source.LineEnd(Source.LineOfRow(Last)));
    const auto Paint = [this](int At, int Length) {
        if (At == m_currentMatchStart || isExcludedRange(At, Length)) return;
        m_editor->applyIndicator(MatchStyle::Other, At, Length);
        if (highlightStyle_.other_ == MatchStyle::Fill || highlightStyle_.other_ == MatchStyle::Both)
            m_editor->applyIndicator(MatchStyle::OtherText, At, Length);
    };
    const auto& Hits = Search.Hits();
    // The minimap stores a bounded prefix. Reuse it, then find only the visible
    // suffix in dense documents without touching the editor's search target.
    auto It = std::lower_bound(Hits.begin(), Hits.end(), Start,
        [](const auto& Hit, qint64 Pos) { return Hit.start_ < Pos; });
    for (; It != Hits.end() && It->start_ < End; ++It)
        Paint(int(It->start_), int(It->end_ - It->start_));
    if (Search.Truncated() && !Hits.isEmpty()) {
        qint64 Next = qMax(Start, Hits.last().end_);
        for (int N = 0; Next < End && N < 8192; ++N) {
            qint64 After = -1;
            const auto At = Source.Find(Key.text_, Key.flags_, Next, End, After);
            if (At < 0) break;
            if (After > At) Paint(int(At), int(After - At));
            Next = After > At ? After : Source.PositionAfter(At);
        }
    }
}

void QTextView::clearCurrentMatchHighlight()
{
    if (!m_editor) return;
    if (hasCurrentMatch()) {
        for (int Id : {MatchStyle::Active, MatchStyle::ActiveText})
            m_editor->clearAllIndicator(Id);
        if (auto* Direct = dynamic_cast<ScintillaQtDirectBackend*>(m_editor.data()))
            Direct->SetSearchLine(-1);
    }
    m_currentMatchStart = -1;
    m_currentMatchLength = 0;
}

void QTextView::setCurrentMatchHighlight(int startPos, int length, bool scrollToMatch)
{
    if (!m_editor || length <= 0) return;
    clearCurrentMatchHighlight();
    firstNavigation_ = false;
    m_currentMatchStart = startPos;
    m_currentMatchLength = length;
    if (IsFindBarVisible()) {
        for (int Id : {MatchStyle::Other, MatchStyle::OtherText})
            m_editor->clearIndicator(Id, startPos, length);
        for (int Id : {MatchStyle::Active, MatchStyle::ActiveText})
            m_editor->applyIndicator(Id, startPos, length);
        updateSearchScope();
        queueMatchRefresh();
        updateResultActions();
    }
    if (scrollToMatch)
        m_editor->scrollRangeToView(startPos, startPos + length);
    if (IsFindBarVisible()) positionFindBar();
}

int QTextView::currentSearchFlags() const
{
    if (!m_findWidget)
        return 0;

    int flags = 0;
    if (m_findWidget->isCaseSensitive())
        flags |= 0x04;
    if (m_findWidget->isWholeWord())
        flags |= 0x02;
    if(m_findWidget->isRegex())flags|=SCFIND_REGEXP|SCFIND_CXX11REGEX;
    return flags;
}

bool QTextView::isExcludedRange(int startPos, int length) const
{
    for (const auto& excludedRange : m_excludedRanges) {
        if (excludedRange.first == startPos && excludedRange.second == length)
            return true;
    }
    return false;
}

bool QTextView::findInRange(int rangeStart, int rangeEnd, bool forward, bool wrap, bool fromRangeBoundary)
{
    if (!m_editor || !m_findWidget)
        return false;

    const QString text = m_findWidget->searchText();
    const bool searchInSelection = m_findWidget->isSearchInSelection();
    if (text.isEmpty()) {
        clearCurrentMatchHighlight();
        m_searchResumePos = -1;
        return false;
    }

    if (rangeStart >= rangeEnd) {
        clearCurrentMatchHighlight();
        return false;
    }

    const int flags = currentSearchFlags();
    const auto clampToRange = [rangeStart, rangeEnd](int pos) {
        return qBound(rangeStart, pos, rangeEnd);
    };

    // Repeated navigation after a completed, empty search must not scan the document again.
    if (m_minimap && m_minimap->SearchIsCurrent()) {
        const auto& Search = m_minimap->Search();
        const auto& Key = Search.CurrentKey();
        if (Search.Complete() && Search.Count() == 0 && Key.text_ == text.toUtf8() && Key.flags_ == flags &&
            Key.start_ == rangeStart && (Key.end_ == rangeEnd || (Key.end_ < 0 && rangeEnd == m_editor->documentLength()))) {
            clearCurrentMatchHighlight();
            m_searchResumePos = -1;
            return false;
        }
    }

    auto searchOnce = [&](int startPos, int endPos) -> bool {
        int nextStart = startPos;

        while (forward ? (nextStart < endPos) : (nextStart > endPos)) {
            m_editor->setSearchTargetRange(nextStart, endPos);
            const int found = m_editor->searchInTarget(text, flags);
            if (found < 0)
                return false;

            const int matchEnd = m_editor->targetEnd();
            const int matchLength = matchEnd - found;
            if (matchLength <= 0) {
                nextStart = forward ? qMin(endPos, found + 1)
                                    : qMax(endPos, found - 1);
                continue;
            }

            if (isExcludedRange(found, matchLength)) {
                nextStart = forward ? qMin(rangeEnd, found + qMax(1, matchLength))
                                    : found;
                continue;
            }

            if (!searchInSelection)
                m_editor->setSelectionByPos(found, matchEnd);
            setCurrentMatchHighlight(found, matchLength, true);
            m_searchResumePos = -1;
            return true;
        }

        return false;
    };

    const int selectionAnchor = forward ? m_editor->selectionEndPos()
                                        : m_editor->selectionStartPos();
    int searchFrom = forward ? rangeStart : rangeEnd;
    if (!fromRangeBoundary) {
        if (hasCurrentMatch()) {
            // Scintilla treats the upper bound as exclusive. An adjacent
            // previous match can end exactly at the current match's start.
            searchFrom = forward ? qMin(rangeEnd, m_currentMatchStart + qMax(1, m_currentMatchLength))
                                 : qMax(rangeStart, m_currentMatchStart);
        } else if (m_searchResumePos >= 0) {
            searchFrom = clampToRange(m_searchResumePos);
        } else {
            searchFrom = searchInSelection
                ? (forward ? rangeStart : rangeEnd)
                : clampToRange(selectionAnchor);
        }
    }

    if (forward) {
        if (searchOnce(searchFrom, rangeEnd))
            return true;
        if (wrap && searchFrom > rangeStart && searchOnce(rangeStart, searchFrom))
            return true;
    } else {
        if (searchOnce(searchFrom, rangeStart))
            return true;
        if (wrap && searchFrom < rangeEnd && searchOnce(rangeEnd, searchFrom))
            return true;
    }

    clearCurrentMatchHighlight();
    m_searchResumePos = -1;
    return false;
}

bool QTextView::findInSelectionRange(bool forward, bool wrap, bool fromRangeBoundary)
{
    if (!m_editor || !m_findWidget || !m_findWidget->isSearchInSelection())
        return false;

    const int rangeStart = m_findWidget->selectionRangeStart();
    const int rangeEnd = m_findWidget->selectionRangeEnd();
    return findInRange(rangeStart, rangeEnd, forward, wrap, fromRangeBoundary);
}

bool QTextView::hasCurrentMatch() const
{
    return m_currentMatchStart >= 0 && m_currentMatchLength > 0;
}

void QTextView::updateMatchCount()
{
    if (!m_findWidget || !m_editor)
        return;

    const QString text = m_findWidget->searchText();
    if (text.isEmpty()) {
        m_findWidget->setMatchCount(0);
        m_findWidget->setExcludedCount(0);
        if (m_minimap)
            m_minimap->ClearSearch();
        return;
    }

    if (m_minimap) {
        // One pass counts for the find bar and collects positions for the minimap. Zero-length matches are not
        // counted, as the find bar cannot select them.
        const bool InSelection = m_findWidget->isSearchInSelection();
        m_findWidget->setMatchCount(-1);
        m_minimap->RunSearch(text, currentSearchFlags(), InSelection ? m_findWidget->selectionRangeStart() : 0,
                             InSelection ? m_findWidget->selectionRangeEnd() : -1);
        updateExcludedCount();
        return;
    }

    int count = 0;
    if (m_findWidget->isSearchInSelection()) {
        count = m_editor->countMatchesInRange(text, m_findWidget->isRegex(),
                    m_findWidget->isCaseSensitive(), m_findWidget->isWholeWord(),
                    m_findWidget->selectionRangeStart(), m_findWidget->selectionRangeEnd());
    } else {
        count = m_editor->countMatches(text, m_findWidget->isRegex(),
                    m_findWidget->isCaseSensitive(), m_findWidget->isWholeWord());
    }
    m_findWidget->setMatchCount(count);
    updateExcludedCount();
}
