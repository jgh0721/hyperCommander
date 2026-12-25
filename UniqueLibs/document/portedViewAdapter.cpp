#include "text/QTextView.h"
#include "UniqueLibs/document/imagePerformance.hpp"
#include "commonLibs/document/textSnapshot.hpp"
#include "text/ITextEditorBackend.h"
#include "text/ScintillaQtDirectBackend.h"
#include "pdf/QPDFView.h"
#include "image/QImageView.h"
#include <QJsonObject>
#include "core/AppSettings.h"
#include "ScintillaEditBase.h"
#include <fpdf_edit.h>
#include <fpdf_save.h>
#include <fpdf_text.h>
#include <QBuffer>
#include <QFileInfo>
#include <QColorSpace>
#include <QSignalBlocker>
#include <QToolBar>
#include <QTemporaryFile>
ITextEditorBackend* QTextView::Backend() const { return m_editor; }
QString QTextView::Content() const { return m_editor ? m_editor->text() : QString{}; }
bool QTextView::LoadContent(const QString& Text, const QString& Path, const QString& Encoding, const QByteArray& Utf8, const QString& Eol, std::optional<unsigned> KnownEndings, qsizetype Utf16Count,
    const std::shared_ptr<hc::text::TextDocumentLoader>& Loaded)
{
    hc::document::ImageTraceSpan LoadTrace("text.attach",Path);
    closeFile(); m_hotExitEnabled=false; m_filePath=Path; m_encoding=m_detectedEncoding=Encoding;
    m_document.setPreviewOnly(false);m_document.setTruncated(false);
    using hc::document::TextSnapshot;
    // Mixed files keep their bytes. Enter follows the priority used by detectLineEnding().
    auto Ending = LF;
    if (KnownEndings) {
        if (*KnownEndings & TextSnapshot::HasCRLF) Ending = CRLF;
        else if (*KnownEndings & TextSnapshot::HasCR) Ending = CR;
    } else {
        Ending = Eol=="CRLF"?CRLF:Eol=="CR"?CR:Eol=="LF"?LF:detectLineEnding(Text);
    }
    if (KnownEndings ? *KnownEndings == 0 : !Text.contains('\r') && !Text.contains('\n')) {
        const auto Default = AppSettings().value("textView/defaultLineEnding").toString();
        Ending = Default == "LF" ? LineEnding::LF : Default == "CR" ? LineEnding::CR : LineEnding::CRLF;
    }
    m_document.setLineEnding(toDocumentLineEnding(Ending));
    ensureEditorBackend();
    m_editor->setReadOnly(false);
    auto* Direct = dynamic_cast<ScintillaQtDirectBackend*>(m_editor.data());
    // Wrapping must be off before the text arrives: turning it off afterwards has already cost a full wrap.
    setTier(hc::text::Scale::Current().TierOf(Loaded ? Loaded->Length() : qMax(Utf8.size(), Text.size())));
    if (Loaded && Direct) {
        if (!Direct->AttachLoaded(*Loaded, Utf16Count))
            return false;
        // Tab width, history and the other document-level settings start over with the new document.
        applyEditorSettings();
    } else if (Direct) {
        const auto Bytes = Utf8.isEmpty() ? Text.toUtf8() : Utf8;
        if (!Direct->SetTextUtf8(Bytes, Utf16Count < 0 ? Text.size() : Utf16Count))
            return false;
    } else m_editor->setText(Text);
    m_editor->setLineEnding(m_document.lineEnding(), false);
    m_editor->setModified(false);
    autoDetectLanguage();
    updateMetrics();
    emit encodingChanged(Encoding);
    return true;
}
void QTextView::ReplaceContent(const QString& Text)
{
    if(!m_editor || m_editor->isReadOnly()) return;
    m_editor->setSelectionByPos(0,m_editor->documentLength());m_editor->replace(Text);
}
void QTextView::CommitContent() { if(m_editor)m_editor->setModified(false); }
void QTextView::AttachDocument(qintptr Document, const QString& Language)
{
    auto* Direct=dynamic_cast<ScintillaQtDirectBackend*>(m_editor.data());if(!Direct || !Document)return;
    if (findOrigin_ || IsFindBarVisible()) hideFindBar();
    else { clearCurrentMatchHighlight(); clearExcludedRanges(); }
    Direct->AttachDocument(Document);
    // Document-level settings (read-only, end of line, history) do not travel with the view.
    applyEditorSettings();setLanguage(Language);updateMetrics();emit statusChanged();
}
bool QPDFView::LoadContent(const QByteArray& Bytes, const QString& Path,
    std::shared_ptr<QTemporaryFile> Backing, const QByteArray& OriginalHash)
{
    hc::document::ImageTraceSpan LoadTrace("pdf.open",Path);
    closeFile();
    m_fileData = Bytes;
    m_filePath = Path;
    pdfBacking_ = std::move(Backing);
    originalHash_ = OriginalHash;
    {
        PdfiumLock Hold;
        m_document = pdfBacking_ ? FPDF_LoadDocument(pdfBacking_->fileName().toUtf8().constData(), nullptr)
            : FPDF_LoadMemDocument64(m_fileData.constData(), m_fileData.size(), nullptr);
        m_pageCount=m_document?FPDF_GetPageCount(m_document):0;
    }
    if(m_pageCount<=0) { closeFile();return false; }
    m_currentPage=0;m_annotationManager.setDocument(m_document);
    // Original form implementation never creates a valid form handle. Keep it
    // unavailable until a separate, validated form-fill lifecycle is implemented.
    m_formHandle=nullptr;
    session_=std::make_unique<PDFRenderSession>(this,[this]{sessionReady();},Path);
    session_->SetSource(m_fileData,pdfBacking_);
    relayout();endLoading();
    emit pageChanged(1,m_pageCount);return true;
}
QByteArray QPDFView::CleanSessionIdentity() const
{
    if (!renderHasEdits_ && !originalHash_.isEmpty())
        return "pdf:" + originalHash_.toHex();
    return {};
}
QByteArray QPDFView::SerializeContent() const
{
    if (!m_document) return {};
    // The bytes backing an untouched document are already the exact save
    // snapshot. PDFium only has to write a copy after an actual document edit.
    if (!renderHasEdits_) {
        if (!pdfBacking_) return m_fileData;
        QFile Source(pdfBacking_->fileName());
        if (!Source.open(QIODevice::ReadOnly)) return {};
        auto Bytes = Source.readAll();
        return Bytes.size() == Source.size() ? Bytes : QByteArray{};
    }
    if (!renderSnapshot_.isEmpty()) return renderSnapshot_;
    PdfiumLock Hold;
    struct Writer:FPDF_FILEWRITE {
        QByteArray bytes_;
        static int Write(FPDF_FILEWRITE* Self,const void* Data,unsigned long Size) {
            auto* W=static_cast<Writer*>(Self);
            if(qsizetype(Size)>std::numeric_limits<qsizetype>::max()-W->bytes_.size())return 0;
            W->bytes_.append(static_cast<const char*>(Data),Size);return 1;
        }
    } Writer;
    Writer.version=1;Writer.WriteBlock=Writer::Write;
    // Existing rotations are already in each page dictionary. Never replace all
    // page rotations with one viewport angle during serialization.
    return FPDF_SaveAsCopy(m_document,&Writer,0)?Writer.bytes_:QByteArray{};
}
int QPDFView::PageRotation(int Page) const
{
    if(!m_document)return -1;PdfiumLock Hold;auto Handle=FPDF_LoadPage(m_document,Page);if(!Handle)return -1;
    const auto Rotation=FPDFPage_GetRotation(Handle);FPDF_ClosePage(Handle);return Rotation;
}
bool QPDFView::AddAnnotation(int Page, const QString& Kind,const QRectF& Rect,const QString& Text)
{
    const PDFAnnotationManager::PdfRect Bounds{Rect.left(),Rect.right(),Rect.top(),Rect.bottom()};
    bool Success=false;
    if(Kind=="ink")Success=m_annotationManager.addInkStroke(Page,{Rect.topLeft(),Rect.bottomRight()},Qt::red,2);
    else if(Kind=="freeText")Success=m_annotationManager.addFreeText(Page,Bounds,Text,QFont("Arial"),14,Qt::red);
    else if(Kind=="note")Success=m_annotationManager.addTextNote(Page,Rect.topLeft(),Text,Qt::yellow);
    else if(Kind=="highlight"||Kind=="underline"||Kind=="strikeOut")
        Success=m_annotationManager.addTextMarkup(Page,Kind=="highlight"?FPDF_ANNOT_HIGHLIGHT:Kind=="underline"?FPDF_ANNOT_UNDERLINE:FPDF_ANNOT_STRIKEOUT,Bounds,Qt::yellow,2);
    return commitAnnotationChange(Success,Page);
}
void QPDFView::CommitContent() { m_modified=false; }

void InitializePortedViewResources() { Q_INIT_RESOURCE(HyperEditor); }

void PrepareDocumentTextRuntime(QWidget* Parent)
{
    // Initialize Scintilla, fonts, styles and toolbar resources once on the GUI
    // thread. No path, session, file read, recent entry or recovery document exists.
    static const bool Prepared = [Parent] {
        QTextView View(Parent);
        View.setHotExitEnabled(false);
        View.ensurePolished();
        View.Backend()->widget()->ensurePolished();
        std::unique_ptr<QToolBar> Toolbar(View.createToolBar());
        if (Toolbar) Toolbar->ensurePolished();
        return true;
    }();
    Q_UNUSED(Prepared);
}

void InitializeDocumentPdfium(){static const bool Initialized=[] {PdfiumLock Hold;FPDF_InitLibrary();return true;}();Q_UNUSED(Initialized);}

QJsonObject QPDFView::ClipboardContent() const {
    if (!m_selectedText.isEmpty()) return {{"mime","text/plain"},{"text",m_selectedText}};
    QByteArray Bytes;QBuffer Buffer(&Bytes);Buffer.open(QIODevice::WriteOnly);
    if (!m_selectedImage.image.isNull() && m_selectedImage.image.save(&Buffer,"PNG")) return {{"mime","image/png"},{"bytes",QString::fromLatin1(Bytes.toBase64())}};
    return {};
}
QJsonObject QImageView::ClipboardContent() const {
    QByteArray Bytes;QBuffer Buffer(&Bytes);Buffer.open(QIODevice::WriteOnly);
    if (Content().save(&Buffer,"PNG")) return {{"mime","image/png"},{"bytes",QString::fromLatin1(Bytes.toBase64())}};
    return {};
}
