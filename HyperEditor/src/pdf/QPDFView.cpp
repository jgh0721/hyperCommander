#include "pdf/QPDFView.h"
#include "UniqueLibs/document/imagePerformance.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"

#include "core/AppSettings.h"
#include "core/ThemeManager.h"
#include "core/ToolbarIcons.h"
#include "utils/FileLoadHelper.h"

#include <fmstyle/ThemeManager.h>

#include <fpdfview.h>
#include <fpdf_progressive.h>
#include <QElapsedTimer>
#include <fpdf_annot.h>
#include <fpdf_formfill.h>
#include <fpdf_save.h>
#include <fpdf_doc.h>
#include <fpdf_edit.h>
#include <fpdf_text.h>

#include <QApplication>
#include <QClipboard>
#include <QEvent>
#include <QDebug>
#include <QPainter>
#include <QPaintEvent>
#include <QActionGroup>
#include <QVBoxLayout>
#include <QScrollBar>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMouseEvent>
#include <QPropertyAnimation>
#include <QPointer>
#include <QSpinBox>
#include <QComboBox>
#include <QColorDialog>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontComboBox>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QToolButton>
#include <QFileInfo>
#include <QFile>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QThreadPool>
#include <QTimer>
#include <QTreeWidgetItem>

#include <algorithm>
#include <QTemporaryFile>
#include <climits>
#include <cstring>
#include <functional>
#include <limits>
#include <utility>

// Progressive PDFium calls execute on the GUI/owner thread. Each render owns
// an immutable document snapshot, so edits or close cannot invalidate a paused page.
struct PdfRenderTask {
    QByteArray bytes;
    std::shared_ptr<QTemporaryFile> backing;
    FPDF_DOCUMENT document=nullptr;FPDF_PAGE page=nullptr;FPDF_BITMAP bitmap=nullptr;
    QImage image;QElapsedTimer budget;IFSDK_PAUSE pause{};int index=-1,status=FPDF_RENDER_FAILED;qreal scale=1;
    PdfRenderTask(){pause.version=1;pause.user=this;pause.NeedToPauseNow=[](IFSDK_PAUSE* p)->FPDF_BOOL{return static_cast<PdfRenderTask*>(p->user)->budget.elapsed()>=8;};}
    ~PdfRenderTask(){if(page)FPDF_RenderPage_Close(page);if(bitmap)FPDFBitmap_Destroy(bitmap);if(page)FPDF_ClosePage(page);if(document)FPDF_CloseDocument(document);}
};

void InitializeDocumentPdfium();
namespace {

struct PdfOpenResult {
    bool success = false;
    QString filePath;
    QString errorMessage;
    QByteArray fileData;
};

void ensurePdfiumInitialized()
{
    InitializeDocumentPdfium();
}

class ReversedPageSpinBox : public QSpinBox
{
public:
    explicit ReversedPageSpinBox(QWidget* parent = nullptr) : QSpinBox(parent) {}

    void stepBy(int steps) override
    {
        QSpinBox::stepBy(-steps);
    }
};
}

// ═══════════════════════════════════════════════════════════
namespace
{
    constexpr QSize ThumbnailSize(180, 160);

    // Marks the page on screen with an accent frame on the selection colour. It follows the
    // view's current page rather than the list selection, which a click can clear.
    class ThumbnailDelegate final : public QStyledItemDelegate
    {
    public:
        ThumbnailDelegate(const int& CurrentPage, const QCache<int, QPixmap>& Thumbnails, QObject* Parent)
            : QStyledItemDelegate(Parent), currentPage_(CurrentPage), thumbnails_(Thumbnails) {}

        QSize sizeHint(const QStyleOptionViewItem& Option, const QModelIndex&) const override
        {
            return {0, ThumbnailSize.height() + LabelGap + Option.fontMetrics.height() + 2 * PadY};
        }

        void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
        {
            using fm::style::Token;
            const bool Current = Index.row() == currentPage_;
            const auto& Colors = fm::style::themeColorsFor(Option.widget);
            Painter->save();
            if (Current) {
                Painter->setRenderHint(QPainter::Antialiasing);
                Painter->setPen(QPen(Colors[Token::Accent], 2));
                Painter->setBrush(Colors[Token::Sel]);
                Painter->drawRoundedRect(QRectF(Option.rect).adjusted(4, 2, -4, -2), 5, 5);
            }

            const QRect Content = Option.rect.adjusted(PadX, PadY, -PadX, -PadY);
            const int LabelHeight = Option.fontMetrics.height();
            QRect LabelRect(Content.left(), Content.top() + (Content.height() - LabelHeight) / 2,
                            Content.width(), LabelHeight);
            const auto* Thumbnail = thumbnails_.object(Index.row());
            if (Thumbnail && !Thumbnail->isNull() && Content.width() > 0) {
                const QSizeF Bounds(qMin(Content.width(), ThumbnailSize.width()), ThumbnailSize.height());
                const QSize Size = Thumbnail->deviceIndependentSize().scaled(Bounds, Qt::KeepAspectRatio)
                    .toSize().expandedTo(QSize(1, 1));
                const QRect Page(Content.left() + (Content.width() - Size.width()) / 2,
                                 Content.top() + (Content.height() - Size.height() - LabelGap - LabelHeight) / 2,
                                 Size.width(), Size.height());
                Painter->setRenderHint(QPainter::SmoothPixmapTransform);
                Painter->drawPixmap(Page, *Thumbnail, Thumbnail->rect());
                LabelRect.moveTop(Page.bottom() + 1 + LabelGap);
            }

            // Designs that fill the selection with the accent need the on-accent text colour.
            const QColor Text = !Current ? Colors[Token::Fg2] : Colors.fillsSelection() ? Colors[Token::OnAccent] : Colors[Token::Fg];
            Painter->setFont(Option.font);
            Painter->setPen(Text);
            Painter->drawText(LabelRect, Qt::AlignCenter, Index.data(Qt::DisplayRole).toString());
            Painter->restore();
        }

    private:
        static constexpr int PadX = 8, PadY = 6, LabelGap = 4;
        const int& currentPage_;
        const QCache<int, QPixmap>& thumbnails_;
    };
}

QPDFView::QPDFView(QWidget* parent)
    : QBaseView(parent)
    , m_formManager(new PDFFormManager(this))
    , m_annotationManager(nullptr)
{
    ensurePdfiumInitialized();
    m_annotationColor = ThemeManager::instance().color(QStringLiteral("pdf.annotation"));
    m_annotationFont = QFont(QStringLiteral("Arial"));
    m_annotationToolBarVisible = AppSettings().value(QStringLiteral("pdfView/annotationToolbar")).toBool();
    setupUI();
    setFocusPolicy(Qt::StrongFocus);
    connect(m_formManager, &PDFFormManager::unsupportedFieldClicked, this,
            [this](const PDFFormManager::FieldInfo&) {
                hc::ui::MessageDialog::information(this, tr("미지원 필드"),
                    tr("이 폼 필드 유형은 지원하지 않습니다 (서명/XFA 등)."));
            });
}

QPDFView::~QPDFView()
{
    qDebug().noquote() << "[QPDFView] dtor begin" << this << "file=" << m_filePath;
    closeFileInternal(false);
    teardownUiForDestruction();
    qDebug().noquote() << "[QPDFView] dtor end" << this;
}

// ═══════════════════════════════════════════════════════════
void QPDFView::setupUI()
{
    m_splitter    = new QSplitter(Qt::Horizontal, this);
    m_sidebarTabs = new QTabWidget(this);
    m_thumbList   = new QListWidget(this);
    m_bookmarkTree= new QTreeWidget(this);
    m_scrollArea  = new QScrollArea(this);
    m_scrollArea->setObjectName(QStringLiteral("canvasScrollArea"));
    m_scrollArea->setFocusProxy(this);
    m_scrollArea->installEventFilter(this);
    m_scrollArea->verticalScrollBar()->installEventFilter(this);
    m_scrollArea->horizontalScrollBar()->installEventFilter(this);
    m_pageLabel   = new QLabel(this);
    connect(m_scrollArea->verticalScrollBar(),&QScrollBar::valueChanged,this,[this]{
        if(m_viewMode!=ContinuousScroll || continuousScrolling_ || continuousPages_.isEmpty())return;
        auto* bar=m_scrollArea->verticalScrollBar();
        continuousTop_=bar->maximum()>0?double(bar->value())/bar->maximum()*qMax(0.,continuousHeight_-m_scrollArea->viewport()->height()):0;
        continuousScrollChanged();
    });

    // 사이드바 탭 (썸네일 + 목차)
    // List mode gives each page a full row for centring, hit testing and keyboard navigation.
    m_thumbList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_thumbList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_thumbList->setUniformItemSizes(true);
    m_thumbList->setObjectName(QStringLiteral("pdfThumbnails"));
    m_thumbList->setItemDelegate(new ThumbnailDelegate(m_currentPage, thumbnails_, m_thumbList));
    m_thumbList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_thumbList, &QWidget::customContextMenuRequested, this, &QPDFView::showThumbnailContextMenu);
    m_bookmarkTree->setHeaderHidden(true);
    m_bookmarkTree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_bookmarkTree, &QWidget::customContextMenuRequested, this, &QPDFView::showBookmarkContextMenu);
    m_sidebarTabs->addTab(m_thumbList, tr("썸네일"));
    m_sidebarTabs->addTab(m_bookmarkTree, tr("목차"));
    // The styles answer AlignLeft for SH_TabBar_Alignment; a sheet rule is the supported override.
    m_sidebarTabs->setStyleSheet(QStringLiteral("QTabWidget::tab-bar { alignment: center; }"));
    m_sidebarTabs->setMaximumWidth(220);
    m_sidebarTabs->setMinimumWidth(120);

    m_pageLabel->setAlignment(Qt::AlignCenter);
    m_pageLabel->setMouseTracking(true);
    m_pageLabel->installEventFilter(this);
    m_scrollArea->setWidget(m_pageLabel);
    m_scrollArea->setWidgetResizable(false);
    m_scrollArea->setAlignment(Qt::AlignCenter);
    m_scrollArea->viewport()->setMouseTracking(true);
    m_scrollArea->viewport()->installEventFilter(this);
    // A scroll area reports its context menu position in viewport coordinates.
    m_scrollArea->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_scrollArea, &QWidget::customContextMenuRequested, this, [this](const QPoint& Position) {
        showPageContextMenu(m_scrollArea->viewport()->mapToGlobal(Position));
    });
    m_textSelectionBand = new QRubberBand(QRubberBand::Rectangle, m_scrollArea->viewport());
    m_textSelectionBand->hide();
    m_horizontalScrollAnimation = new QPropertyAnimation(m_scrollArea->horizontalScrollBar(), "value", this);
    m_verticalScrollAnimation = new QPropertyAnimation(m_scrollArea->verticalScrollBar(), "value", this);
    m_thumbnailTimer = new QTimer(this);
    m_thumbnailTimer->setSingleShot(false);
    connect(m_thumbnailTimer, &QTimer::timeout, this, &QPDFView::generateNextThumbnail);


    m_splitter->addWidget(m_sidebarTabs);
    m_splitter->addWidget(m_scrollArea);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);

    layout()->addWidget(m_splitter);

    connect(m_thumbList, &QListWidget::currentRowChanged, this, &QPDFView::goToPage);
    connect(this, &QPDFView::pageChanged, this, [this](int Page, int) { syncThumbnailSelection(Page - 1); });
    connect(m_bookmarkTree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        int page = item->data(0, Qt::UserRole).toInt();
        goToPage(page);
    });
}

void QPDFView::syncThumbnailSelection(int page)
{
    if (!m_thumbList || page < 0 || page >= m_thumbList->count())
        return;
    {
        // The list drives goToPage; following the view must not feed back into it.
        const QSignalBlocker Blocker(m_thumbList);
        m_thumbList->setCurrentRow(page);
    }
    m_thumbList->scrollToItem(m_thumbList->item(page), QAbstractItemView::EnsureVisible);
    // The delegate frames the current page, so the previous one needs a repaint too.
    m_thumbList->viewport()->update();
}

// ═══════════════════════════════════════════════════════════
bool QPDFView::openFile(const QString& filePath)
{
    Q_UNUSED(filePath);
    return false;
}

bool QPDFView::saveFile(const QString& filePath)
{
    Q_UNUSED(filePath);
    return false;
}

bool QPDFView::saveFileAs()
{
    emit SaveRequested(); return false;
}

void QPDFView::closeFile()
{
    m_openRequestId.fetch_add(1);
    endLoading();
    closeFileInternal(true);
}

void QPDFView::closeFileInternal(bool emitSignals)
{
    cancelPageRender();
    if (m_closeFileInProgress) {
        qDebug().noquote() << "[QPDFView] closeFile reentry ignored" << this << "file=" << m_filePath;
        return;
    }

    const bool hadResources = m_document
        || !m_fileData.isEmpty()
        || m_pageCount > 0
        || !m_filePath.isEmpty()
        || m_selectedImage.isValid()
        || !m_selectedText.isEmpty();

    if (!hadResources && !emitSignals) {
        qDebug().noquote() << "[QPDFView] closeFile skipped (already closed)" << this;
        return;
    }

    m_closeFileInProgress = true;
    const QString closingFilePath = m_filePath;
    qDebug().noquote() << "[QPDFView] closeFile begin"
                       << this
                       << "emitSignals=" << emitSignals
                       << "file=" << closingFilePath
                       << "doc=" << m_document
                       << "pages=" << m_pageCount;

    if (m_horizontalScrollAnimation) {
        m_horizontalScrollAnimation->stop();
        m_horizontalScrollAnimation->setTargetObject(nullptr);
    }
    if (m_verticalScrollAnimation) {
        m_verticalScrollAnimation->stop();
        m_verticalScrollAnimation->setTargetObject(nullptr);
    }
    if (m_thumbnailTimer)
        m_thumbnailTimer->stop();
    m_pageCache.clear();
    clearSearchHighlights();
    clearSelectionState();
    m_formManager->closeForm();
    m_annotationManager.setDocument(nullptr);
    if (m_document) { FPDF_CloseDocument(m_document); m_document = nullptr; }
    m_fileData.clear();
    pdfBacking_.reset();
    originalHash_.clear();
    pageSizes_.clear();
    maxPageSize_ = {};
    continuousPages_.clear();continuousScale_=0;continuousHeight_=continuousTop_=0;continuousRotation_=-1;
    m_pageCount = 0; m_currentPage = 0;bookmarksLoaded_=false;thumbnails_.clear();renderSnapshot_.clear();renderHasEdits_=false; setModifiedState(false);
    m_viewRotation = 0; m_previousLocation = -1;
    m_searchPage = 0; m_searchMatchStart = -1; m_searchMatchCount = 0;
    m_searchResultIndex = -1; m_searchResultTotal = 0;
    m_nextThumbnailPage = 0;
    m_annotationTool = AnnotationNone;
    m_annotationDragging = false;
    m_annotationAnchorPage = -1;
    m_annotationInkPoints.clear();
    m_filePath.clear();
    if (m_pageLabel)    m_pageLabel->clear();
    if (m_thumbList)    m_thumbList->clear();
    if (m_bookmarkTree) m_bookmarkTree->clear();
    if (emitSignals)
        emit fileClosed();
    updateCopyAvailability();
    qDebug().noquote() << "[QPDFView] closeFile end" << this << "previousFile=" << closingFilePath;
    m_closeFileInProgress = false;
}

void QPDFView::teardownUiForDestruction()
{
    qDebug().noquote() << "[QPDFView] teardownUi begin" << this;

    auto removeEventFilters = [this](QWidget* widget, const char* name) {
        if (!widget)
            return;
        qDebug().noquote() << "[QPDFView] removeEventFilter" << name << widget;
        widget->removeEventFilter(this);
        widget->blockSignals(true);
        widget->hide();
    };

    removeEventFilters(m_pageLabel, "pageLabel");
    if (m_scrollArea)
        removeEventFilters(m_scrollArea->viewport(), "scrollViewport");

    if (m_horizontalScrollAnimation) {
        qDebug().noquote() << "[QPDFView] delete horizontal animation" << m_horizontalScrollAnimation;
        m_horizontalScrollAnimation->stop();
        m_horizontalScrollAnimation->setTargetObject(nullptr);
        delete m_horizontalScrollAnimation;
        m_horizontalScrollAnimation = nullptr;
    }

    if (m_verticalScrollAnimation) {
        qDebug().noquote() << "[QPDFView] delete vertical animation" << m_verticalScrollAnimation;
        m_verticalScrollAnimation->stop();
        m_verticalScrollAnimation->setTargetObject(nullptr);
        delete m_verticalScrollAnimation;
        m_verticalScrollAnimation = nullptr;
    }

    if (m_textSelectionBand) {
        qDebug().noquote() << "[QPDFView] delete selection band" << m_textSelectionBand;
        m_textSelectionBand->hide();
        delete m_textSelectionBand;
        m_textSelectionBand = nullptr;
    }

    if (m_scrollArea && m_pageLabel && m_scrollArea->widget() == m_pageLabel) {
        qDebug().noquote() << "[QPDFView] take pageLabel from scrollArea" << m_pageLabel;
        m_scrollArea->takeWidget();
    }

    if (m_pageLabel) {
        qDebug().noquote() << "[QPDFView] delete pageLabel" << m_pageLabel;
        m_pageLabel->clear();
        delete m_pageLabel;
        m_pageLabel = nullptr;
    }

    if (m_formManager) {
        qDebug().noquote() << "[QPDFView] delete formManager" << m_formManager;
        delete m_formManager;
        m_formManager = nullptr;
    }

    m_scrollArea = nullptr;
    m_thumbList = nullptr;
    m_bookmarkTree = nullptr;
    m_sidebarTabs = nullptr;
    m_splitter = nullptr;

    qDebug().noquote() << "[QPDFView] teardownUi end" << this;
}

bool QPDFView::isModified() const { return m_modified; }
QStringList QPDFView::supportedExtensions() const { return {"pdf"}; }

bool QPDFView::opensFileAsynchronously() const
{
    return true;
}

void QPDFView::setTheme(Theme theme)
{
    QBaseView::setTheme(theme);
    m_pageCache.clear();
    if (m_document && m_pageCount > 0)
        renderCurrentPage();
}

// ═══════════════════════════════════════════════════════════
int  QPDFView::currentPage() const { return m_currentPage; }
int  QPDFView::totalPageCount() const { return m_pageCount; }
void QPDFView::goToPage(int page) { showPage(page, true); }
int  QPDFView::PreviousLocation() const
{
    return m_previousLocation != m_currentPage && m_previousLocation < m_pageCount ? m_previousLocation : -1;
}
void QPDFView::showPage(int page, bool jump)
{
    if (!m_document || page < 0 || page >= m_pageCount) return;
    // Page turns are not jumps; a jump to the first/last page or across several pages
    // is remembered so the page popup can offer the way back.
    const int Step = m_viewMode == TwoPageSpread ? 2 : 1;
    if (jump && page != m_currentPage && (qAbs(page - m_currentPage) > Step || page == 0 || page == m_pageCount - 1))
        m_previousLocation = m_currentPage;
    m_currentPage = page;
    if(m_viewMode==ContinuousScroll && page<continuousPages_.size()){
        cancelPageRender();requestPageImage(page,continuousScale_);
        setContinuousOffset(continuousPages_[page].top());
        emit pageChanged(page+1,m_pageCount);emit viewStateChanged();return;
    }
    m_pageCache.clear();
    renderCurrentPage();
    emit pageChanged(m_currentPage + 1, m_pageCount);
    emit viewStateChanged();
}
void QPDFView::nextPage()     { showPage(m_currentPage + (m_viewMode == TwoPageSpread ? 2 : 1), false); }
void QPDFView::previousPage() { showPage(m_currentPage - (m_viewMode == TwoPageSpread ? 2 : 1), false); }

void QPDFView::setZoomMode(ZoomMode mode)
{
    m_zoomMode = mode;
    m_pageCache.clear();
    renderCurrentPage();
    emit viewStateChanged();
}

void QPDFView::setZoomLevel(qreal pct)
{
    // Product zoom range is 10–800 %; menus, popups and the wheel all pass through here.
    m_zoomLevel = qBound(10.0, pct, 800.0);
    m_zoomMode = CustomZoom;
    m_pageCache.clear();
    renderCurrentPage();
    emit viewStateChanged();
}
QPDFView::ZoomMode QPDFView::zoomMode() const { return m_zoomMode; }
qreal QPDFView::zoomLevel() const          { return m_zoomLevel; }

void QPDFView::setSidebarPosition(SidebarPos pos)
{
    m_sidebarPos = pos;
    if (pos != SidebarHidden)
        m_splitter->insertWidget(pos == SidebarLeft ? 0 : 1, m_sidebarTabs);
    m_sidebarTabs->setVisible(!fullscreen_ && pos != SidebarHidden);
    // The toolbar '패널' toggle and the 보기 menu follow this state.
    emit viewStateChanged();
}
QPDFView::SidebarPos QPDFView::sidebarPosition() const { return m_sidebarPos; }

void QPDFView::SetFullscreen(bool Enabled)
{
    if (fullscreen_ == Enabled) return;
    fullscreen_ = Enabled;
    m_sidebarTabs->setVisible(!Enabled && m_sidebarPos != SidebarHidden);
}

void QPDFView::setViewMode(ViewMode mode)
{
    if (m_viewMode == mode)
        return;

    m_viewMode = mode;
    if (m_viewMode == TwoPageSpread && (m_currentPage % 2) != 0)
        --m_currentPage;

    m_pageCache.clear();
    renderCurrentPage();
    emit pageChanged(m_currentPage + 1, m_pageCount);
    emit viewStateChanged();
}
QPDFView::ViewMode QPDFView::viewMode() const { return m_viewMode; }

void QPDFView::setSpreadReadingDirection(SpreadReadingDirection direction)
{
    if (m_spreadReadingDirection == direction)
        return;

    m_spreadReadingDirection = direction;
    m_pageCache.clear();
    renderCurrentPage();
    emit viewStateChanged();
}

QPDFView::SpreadReadingDirection QPDFView::spreadReadingDirection() const
{
    return m_spreadReadingDirection;
}

void QPDFView::setViewRotation(int Degrees)
{
    // Snap to quarter turns so callers can pass viewRotation() +/- 90 directly.
    const int Rotation = ((qRound(Degrees / 90.0) % 4) + 4) % 4 * 90;
    if (Rotation == m_viewRotation)
        return;
    m_viewRotation = Rotation;
    m_pageCache.clear();
    thumbnails_.clear();
    m_thumbList->viewport()->update();
    renderCurrentPage();
    emit viewStateChanged();
}

int QPDFView::viewRotation() const
{
    return m_viewRotation;
}

void QPDFView::RotateCurrentPage(RotationAngle Angle)
{
    if (!m_document) return;
    auto Page=FPDF_LoadPage(m_document,m_currentPage); if (!Page) return;
    FPDFPage_SetRotation(Page,(int(Angle)/90)%4); FPDF_ClosePage(Page);
    // The page size changed, so the continuous layout and this page's thumbnail are stale.
    pageSizes_.remove(m_currentPage);
    maxPageSize_ = {};
    continuousRotation_=-1; thumbnails_.remove(m_currentPage);
    m_pageCache.clear(); setModifiedState(true); renderCurrentPage(); emit viewStateChanged();
}

QPDFView::RotationAngle QPDFView::currentPageRotation() const
{
    const int Rotation = PageRotation(m_currentPage);
    return Rotation > 0 ? static_cast<RotationAngle>((Rotation % 4) * 90) : Rotate0;
}

void QPDFView::setModifiedState(bool modified)
{
    if(modified){renderSnapshot_.clear();renderHasEdits_=true;}
    matchesValid_ = false;
    cachedMatches_.clear();
    m_modified=modified; emit modifiedChanged(modified); emit ContentChanged();
}

void QPDFView::setAnnotationTool(AnnotationTool tool)
{
    if (tool != AnnotationNone && property("hc.compactPreview").toBool()) return;
    if (m_annotationTool == tool)
        return;

    m_annotationTool = tool;
    if (m_annotationTool != AnnotationInk)
        m_annotationInkPoints.clear();
    updateHoverCursor(QPoint(-1, -1));
    emit viewStateChanged();
}

void QPDFView::setAnnotationToolBarVisible(bool visible)
{
    if (m_annotationToolBarVisible != visible) {
        m_annotationToolBarVisible = visible;
        AppSettings Settings;
        Settings.setValue(QStringLiteral("pdfView/annotationToolbar"), visible);
    }
    // A hidden toolbar cannot show which tool is armed, so fall back to selection.
    if (!visible)
        setAnnotationTool(AnnotationNone);
    if (m_annotationToolBar)
        m_annotationToolBar->setVisible(visible && isToolBarVisible());
    emit viewStateChanged();
}

PDFAnnotationManager::PdfRect QPDFView::toAnnotationRect(const PdfRect& rect) const
{
    return {rect.left, rect.right, rect.bottom, rect.top};
}

bool QPDFView::commitAnnotationChange(bool success)
{
    if (!success)
        return false;

    clearSelectionState();
    m_annotationDragging = false;
    m_annotationAnchorPage = -1;
    m_annotationInkPoints.clear();
    if (m_textSelectionBand)
        m_textSelectionBand->hide();
    m_pageCache.clear();
    renderCurrentPage();
    setModifiedState(true);
    updateCopyAvailability();
    return true;
}

bool QPDFView::addMarkupAnnotationFromRect(int pageIndex, const PdfRect& rect)
{
    if (!rect.isValid())
        return false;

    FPDF_ANNOTATION_SUBTYPE subtype = FPDF_ANNOT_HIGHLIGHT;
    switch (m_annotationTool) {
        case AnnotationUnderline:
            subtype = FPDF_ANNOT_UNDERLINE;
            break;
        case AnnotationStrikeOut:
            subtype = FPDF_ANNOT_STRIKEOUT;
            break;
        case AnnotationHighlight:
        default:
            subtype = FPDF_ANNOT_HIGHLIGHT;
            break;
    }

    return commitAnnotationChange(m_annotationManager.addTextMarkup(pageIndex,
                                                                    subtype,
                                                                    toAnnotationRect(rect),
                                                                    m_annotationColor,
                                                                    m_annotationThickness));
}

bool QPDFView::addFreeTextAnnotationFromRect(int pageIndex, const PdfRect& rect)
{
    if (!rect.isValid())
        return false;

    bool ok = false;
    const QString text = hc::ui::InputDialog::getMultiLineText(this,
                                                        tr("자유 텍스트"),
                                                        tr("PDF에 추가할 텍스트를 입력하세요."),
                                                        {},
                                                        &ok);
    if (!ok || text.trimmed().isEmpty())
        return false;

    return commitAnnotationChange(m_annotationManager.addFreeText(pageIndex,
                                                                  toAnnotationRect(rect),
                                                                  text,
                                                                  m_annotationFont,
                                                                  m_annotationFontSize,
                                                                  m_annotationColor));
}

bool QPDFView::addNoteAnnotationAt(int pageIndex, const QPointF& pdfPoint)
{
    bool ok = false;
    const QString text = hc::ui::InputDialog::getMultiLineText(this,
                                                        tr("팝업 노트"),
                                                        tr("노트 내용을 입력하세요."),
                                                        {},
                                                        &ok);
    if (!ok || text.trimmed().isEmpty())
        return false;

    return commitAnnotationChange(m_annotationManager.addTextNote(pageIndex,
                                                                  pdfPoint,
                                                                  text,
                                                                  m_annotationColor));
}

bool QPDFView::hasTextSelection() const
{
    return !m_selectedText.trimmed().isEmpty();
}

bool QPDFView::hasSearchResults() const
{
    return m_searchResultTotal > 0;
}

int QPDFView::currentSearchResultIndex() const
{
    return hasSearchResults() ? m_searchResultIndex : 0;
}

int QPDFView::totalSearchResultCount() const
{
    return m_searchResultTotal;
}

int QPDFView::selectedTextLength() const
{
    if (!hasTextSelection())
        return 0;

    const qsizetype maxLength = static_cast<qsizetype>(INT_MAX);
    const qsizetype clampedLength = qMin(m_selectedText.size(), maxLength);
    return static_cast<int>(clampedLength);
}

bool QPDFView::hasImageSelection() const
{
    return m_selectedImage.isValid();
}

// ═══════════════════════════════════════════════════════════
// 렌더링
// ═══════════════════════════════════════════════════════════
QImage QPDFView::renderPageToImage(int pageIndex, qreal scale)
{
    if (!m_document || pageIndex < 0 || pageIndex >= m_pageCount) return {};
    FPDF_PAGE page = FPDF_LoadPage(m_document, pageIndex);
    if (!page) return {};

    if (!qIsFinite(scale) || scale <= 0.0)
        scale = 1.0;

    const double Width=FPDF_GetPageWidth(page)*scale,Height=FPDF_GetPageHeight(page)*scale;
    if(!qIsFinite(Width)||!qIsFinite(Height)||Width<=0||Height<=0||Width>16384||Height>16384){FPDF_ClosePage(page);return {};}
    int w = qMax(1, static_cast<int>(Width));
    int h = qMax(1, static_cast<int>(FPDF_GetPageHeight(page) * scale));

    if(std::uint64_t(w)*h>16*1024*1024){FPDF_ClosePage(page);return {};}
    QImage img(w, h, QImage::Format_ARGB32);
    if(img.isNull()){FPDF_ClosePage(page);return {};}
    img.fill(Qt::white);

    FPDF_BITMAP bitmap = FPDFBitmap_CreateEx(w, h, FPDFBitmap_BGRA, img.bits(), static_cast<int>(img.bytesPerLine()));
    if(!bitmap){FPDF_ClosePage(page);return {};}
    FPDF_RenderPageBitmap(bitmap, page, 0, 0, w, h, 0, FPDF_ANNOT | FPDF_PRINTING);

    if (m_formManager->handle())
        FPDF_FFLDraw(m_formManager->handle(), bitmap, page, 0, 0, w, h, 0, FPDF_ANNOT);

    FPDFBitmap_Destroy(bitmap);

    FPDF_ClosePage(page);
    return decoratePageImage(std::move(img),pageIndex,scale);
}
QImage QPDFView::decoratePageImage(QImage img,int pageIndex,qreal scale)
{
    // Pages render upright; the view rotation turns the bitmap (quarter turns take QImage's
    // lossless fast path) and the overlay mapping below follows the same rotation.
    if (m_viewRotation != 0) {
        QTransform transform;
        transform.rotate(m_viewRotation);
        img = img.transformed(transform, Qt::SmoothTransformation);
    }

    QPainter overlayPainter(&img);
    overlayPainter.setRenderHint(QPainter::Antialiasing);

    for (const SearchResult& result : m_searchHighlights) {
        if (result.pageIndex != pageIndex)
            continue;

        const QColor fillColor = result.startIndex == m_searchMatchStart
            ? ThemeManager::instance().color(QStringLiteral("pdf.searchCurrent"))
            : ThemeManager::instance().color(QStringLiteral("pdf.searchHighlight"));
        QColor borderColor = fillColor;
        borderColor.setAlpha(qMin(255, qMax(160, fillColor.alpha() + 90)));
        overlayPainter.setPen(QPen(borderColor, 2));
        overlayPainter.setBrush(fillColor);
        for (const PdfRect& rect : result.rects)
            overlayPainter.drawRect(mapPdfRectToImageRect(rect, pageIndex, scale));
    }

    if (m_selectedTextPage == pageIndex && m_selectedTextBounds.isValid()) {
        QColor textSelection = ThemeManager::instance().color(QStringLiteral("pdf.textSelection"));
        QColor textSelectionBorder = textSelection;
        textSelectionBorder.setAlpha(qMin(255, qMax(180, textSelection.alpha() + 120)));
        overlayPainter.setPen(QPen(textSelectionBorder, 2));
        overlayPainter.setBrush(textSelection);
        overlayPainter.drawRect(mapPdfRectToImageRect(m_selectedTextBounds, pageIndex, scale));
    }

    if (m_selectedImage.pageIndex == pageIndex && m_selectedImage.bounds.isValid()) {
        overlayPainter.setPen(QPen(ThemeManager::instance().color(QStringLiteral("pdf.imageSelection")), 3));
        overlayPainter.setBrush(Qt::NoBrush);
        overlayPainter.drawRect(mapPdfRectToImageRect(m_selectedImage.bounds, pageIndex, scale));
    }
    overlayPainter.end();

    return img;
}

QSizeF QPDFView::pageSize(int pageIndex) const
{
    if (!m_document || pageIndex < 0 || pageIndex >= m_pageCount)
        return {};

    const auto Cached = pageSizes_.constFind(pageIndex);
    if (Cached != pageSizes_.cend()) return Cached.value();

    FS_SIZEF Size{};
    if (!FPDF_GetPageSizeByIndexF(m_document, pageIndex, &Size)) return {};
    const QSizeF Result(Size.width, Size.height);
    pageSizes_.insert(pageIndex, Result);
    return Result;
}

QSizeF QPDFView::rotatedPageSize(int pageIndex) const
{
    const QSizeF size = pageSize(pageIndex);
    if (m_viewRotation == 90 || m_viewRotation == 270)
        return {size.height(), size.width()};
    return size;
}

QPair<int, int> QPDFView::spreadPagePair(int firstPageIndex) const
{
    if (firstPageIndex < 0 || firstPageIndex >= m_pageCount)
        return {-1, -1};

    const int secondPageIndex = firstPageIndex + 1 < m_pageCount ? firstPageIndex + 1 : -1;
    if (m_spreadReadingDirection == LeftToRight)
        return {firstPageIndex, secondPageIndex};

    if (secondPageIndex >= 0)
        return {secondPageIndex, firstPageIndex};
    return {firstPageIndex, -1};
}

QPointF QPDFView::mapPdfPointToImagePoint(const QPointF& pdfPoint, int pageIndex, qreal scale) const
{
    const QSizeF baseSize = pageSize(pageIndex);
    if (!baseSize.isValid() || scale <= 0.0)
        return {};

    const qreal width = baseSize.width();
    const qreal height = baseSize.height();

    // Clockwise view rotation, matching QTransform::rotate in decoratePageImage.
    switch (m_viewRotation) {
        case 90:
            return {pdfPoint.y() * scale, pdfPoint.x() * scale};
        case 180:
            return {(width - pdfPoint.x()) * scale, pdfPoint.y() * scale};
        case 270:
            return {(height - pdfPoint.y()) * scale, (width - pdfPoint.x()) * scale};
        default:
            return {pdfPoint.x() * scale, (height - pdfPoint.y()) * scale};
    }
}

QPointF QPDFView::mapImagePointToPdfPoint(const QPointF& imagePoint, int pageIndex, qreal scale) const
{
    const QSizeF baseSize = pageSize(pageIndex);
    if (!baseSize.isValid() || scale <= 0.0)
        return {};

    const qreal width = baseSize.width();
    const qreal height = baseSize.height();
    const qreal x = imagePoint.x() / scale;
    const qreal y = imagePoint.y() / scale;

    switch (m_viewRotation) {
        case 90:
            return {y, x};
        case 180:
            return {width - x, y};
        case 270:
            return {width - y, height - x};
        default:
            return {x, height - y};
    }
}

QRectF QPDFView::mapPdfRectToImageRect(const PdfRect& rect, int pageIndex, qreal scale) const
{
    if (!rect.isValid())
        return {};

    const QPointF p1 = mapPdfPointToImagePoint(QPointF(rect.left, rect.bottom), pageIndex, scale);
    const QPointF p2 = mapPdfPointToImagePoint(QPointF(rect.left, rect.top), pageIndex, scale);
    const QPointF p3 = mapPdfPointToImagePoint(QPointF(rect.right, rect.bottom), pageIndex, scale);
    const QPointF p4 = mapPdfPointToImagePoint(QPointF(rect.right, rect.top), pageIndex, scale);

    const qreal minX = qMin(qMin(p1.x(), p2.x()), qMin(p3.x(), p4.x()));
    const qreal maxX = qMax(qMax(p1.x(), p2.x()), qMax(p3.x(), p4.x()));
    const qreal minY = qMin(qMin(p1.y(), p2.y()), qMin(p3.y(), p4.y()));
    const qreal maxY = qMax(qMax(p1.y(), p2.y()), qMax(p3.y(), p4.y()));
    return QRectF(QPointF(minX, minY), QPointF(maxX, maxY)).normalized();
}

QPDFView::PdfRect QPDFView::mapImageRectToPdfRect(const QRectF& imageRect, int pageIndex, qreal scale) const
{
    const QPointF p1 = mapImagePointToPdfPoint(imageRect.topLeft(), pageIndex, scale);
    const QPointF p2 = mapImagePointToPdfPoint(imageRect.topRight(), pageIndex, scale);
    const QPointF p3 = mapImagePointToPdfPoint(imageRect.bottomLeft(), pageIndex, scale);
    const QPointF p4 = mapImagePointToPdfPoint(imageRect.bottomRight(), pageIndex, scale);

    PdfRect result;
    result.left = qMin(qMin(p1.x(), p2.x()), qMin(p3.x(), p4.x()));
    result.right = qMax(qMax(p1.x(), p2.x()), qMax(p3.x(), p4.x()));
    result.bottom = qMin(qMin(p1.y(), p2.y()), qMin(p3.y(), p4.y()));
    result.top = qMax(qMax(p1.y(), p2.y()), qMax(p3.y(), p4.y()));
    return result;
}

QList<QPDFView::PageViewportInfo> QPDFView::currentViewportPages(qreal& scaleRatio) const
{
    QList<PageViewportInfo> pages;
    scaleRatio = m_zoomLevel / 100.0;

    if (!m_document || !m_pageLabel || !m_scrollArea) {
        scaleRatio = 1.0;
        return pages;
    }

    const QPixmap pixmap = m_pageLabel->pixmap();
    if (m_viewMode != ContinuousScroll && pixmap.isNull()) {
        scaleRatio = 1.0;
        return pages;
    }

    const auto mapLabelRectToView = [this](const QRectF& labelRect) {
        const QPoint topLeft = m_pageLabel->mapTo(this, labelRect.topLeft().toPoint());
        return QRectF(topLeft, labelRect.size());
    };

    if (m_viewMode == ContinuousScroll) {
        scaleRatio=continuousScale_;
        for(int i=0;i<continuousPages_.size();++i)
            if(continuousPages_[i].bottom()>=continuousTop_ && continuousPages_[i].top()<=continuousTop_+m_scrollArea->viewport()->height())
                pages.append({i,mapLabelRectToView(continuousDisplayRect(i))});
        return pages;
    }

    if (m_viewMode == TwoPageSpread) {
        const int gap = 24;
        const auto [leftPageIndex, rightPageIndex] = spreadPagePair(m_currentPage);
        const QSizeF leftSize = rotatedPageSize(leftPageIndex) * scaleRatio;
        const QSizeF rightSize = rotatedPageSize(rightPageIndex) * scaleRatio;
        const qreal totalHeight = qMax(leftSize.height(), rightSize.height());
        if (leftPageIndex >= 0 && leftSize.isValid() && !leftSize.isEmpty()) {
            pages.append({leftPageIndex,
                          mapLabelRectToView(QRectF(0.0, (totalHeight - leftSize.height()) / 2.0,
                                                     leftSize.width(), leftSize.height()))});
        }
        if (rightPageIndex >= 0 && rightSize.isValid() && !rightSize.isEmpty()) {
            const qreal leftWidth = leftSize.isValid() ? leftSize.width() : 0.0;
            pages.append({rightPageIndex,
                          mapLabelRectToView(QRectF(leftWidth + gap,
                                                     (totalHeight - rightSize.height()) / 2.0,
                                                     rightSize.width(), rightSize.height()))});
        }
        return pages;
    }

    const QSizeF size = rotatedPageSize(m_currentPage) * scaleRatio;
    if (!size.isValid() || size.isEmpty()) {
        scaleRatio = 1.0;
        return pages;
    }
    pages.append({m_currentPage, mapLabelRectToView(QRectF(QPointF(0.0, 0.0), size))});
    return pages;
}

bool QPDFView::mapViewPointToPage(const QPoint& viewPos, int* pageIndex, QPointF* pdfPoint) const
{
    qreal scaleRatio = 1.0;
    const QList<PageViewportInfo> pages = currentViewportPages(scaleRatio);
    for (const PageViewportInfo& page : pages) {
        if (!page.rect.contains(viewPos))
            continue;

        if (pageIndex)
            *pageIndex = page.pageIndex;
        if (pdfPoint)
            *pdfPoint = mapImagePointToPdfPoint(viewPos - page.rect.topLeft(), page.pageIndex, scaleRatio);
        return true;
    }
    return false;
}

QImage QPDFView::renderSpreadImage(int firstPageIndex, qreal scale)
{
    if (!m_document || firstPageIndex < 0 || firstPageIndex >= m_pageCount)
        return {};

    const int gap = 24;
    const auto [leftPageIndex, rightPageIndex] = spreadPagePair(firstPageIndex);
    const QImage left = leftPageIndex >= 0 ? requestPageImage(leftPageIndex, scale) : QImage();
    if (left.isNull())
        return {};

    const bool hasRightPage = rightPageIndex >= 0 && rightPageIndex < m_pageCount;
    const QImage right = hasRightPage ? requestPageImage(rightPageIndex, scale) : QImage();

    const int width = left.width() + (hasRightPage ? gap + right.width() : 0);
    const int height = qMax(left.height(), right.height());
    if(std::uint64_t(qMax(1,width))*qMax(1,height)>16*1024*1024)return {};
    QImage canvas(qMax(1, width), qMax(1, height), QImage::Format_ARGB32);
    canvas.fill(ThemeManager::instance().color(QStringLiteral("pdf.pageGap")));

    QPainter painter(&canvas);
    const int leftY = (height - left.height()) / 2;
    painter.drawImage(0, leftY, left);
    if (hasRightPage) {
        const int rightX = left.width() + gap;
        const int rightY = (height - right.height()) / 2;
        painter.drawImage(rightX, rightY, right);
    }
    painter.end();
    return canvas;
}

QRectF QPDFView::continuousDisplayRect(int page) const
{
    return continuousPages_[page].translated(0,m_scrollArea->verticalScrollBar()->value()-continuousTop_);
}
void QPDFView::setContinuousOffset(qreal offset)
{
    const auto span=qMax(0.,continuousHeight_-m_scrollArea->viewport()->height());
    continuousTop_=qBound(0.,offset,span);
    auto* bar=m_scrollArea->verticalScrollBar();
    const bool previous=continuousScrolling_;continuousScrolling_=true;
    bar->setValue(span>0?qRound(continuousTop_/span*bar->maximum()):0);
    continuousScrolling_=previous;
    m_pageLabel->update();
}
void QPDFView::continuousScrollChanged()
{
    auto it=std::lower_bound(continuousPages_.cbegin(),continuousPages_.cend(),continuousTop_,
        [](const QRectF& rect,qreal top){return rect.bottom()<top;});
    if(it!=continuousPages_.cend()){
        const int page=int(it-continuousPages_.cbegin());
        if(page!=m_currentPage){cancelPageRender();m_currentPage=page;emit pageChanged(page+1,m_pageCount);}
        requestPageImage(page,continuousScale_);
    }
    m_pageLabel->update();emit viewStateChanged();
}
void QPDFView::layoutContinuousPages(qreal scale)
{
    const bool rebuild=!qFuzzyCompare(continuousScale_,scale)||continuousPages_.size()!=m_pageCount||continuousRotation_!=m_viewRotation;
    if(rebuild){
        // Keep the same spot of the current page in view. Rotation changes page heights and the
        // 24 px gaps do not scale, so scaling the old offset would drift on long documents.
        const int anchor=m_currentPage;
        const bool anchored=continuousScale_>0 && anchor>=0 && anchor<continuousPages_.size();
        const qreal fraction=anchored?qBound(0.,(continuousTop_-continuousPages_[anchor].top())/qMax(1.,continuousPages_[anchor].height()),1.):0.;
        m_pageCache.clear();continuousScale_=scale;continuousRotation_=m_viewRotation;continuousPages_.clear();
        qreal width=1,y=0;
        for(int i=0;i<m_pageCount;++i){
            const auto size=rotatedPageSize(i)*scale;
            continuousPages_.append(QRectF(0,y,qMax(1.,size.width()),qMax(1.,size.height())));
            width=qMax(width,size.width());y+=qMax(1.,size.height())+24;
        }
        for(auto& rect:continuousPages_)rect.moveLeft((width-rect.width())/2);
        continuousWidth_ = width;
        continuousHeight_=qMax(1.,y-24);
        if(anchor>=0 && anchor<continuousPages_.size())continuousTop_=continuousPages_[anchor].top()+fraction*continuousPages_[anchor].height();
    }
    continuousScrolling_=true;m_pageLabel->clear();
    m_pageLabel->resize(qBound(1,qCeil(continuousWidth_),QWIDGETSIZE_MAX),qMax(1,int(qMin(qreal(QWIDGETSIZE_MAX),continuousHeight_))));
    setContinuousOffset(continuousTop_);continuousScrolling_=false;
    m_pageLabel->update();
}
void QPDFView::paintContinuousPages(const QRect& region)
{
    QPainter painter(m_pageLabel);
    painter.fillRect(region,ThemeManager::instance().color(QStringLiteral("pdf.pageGap")));
    const auto Offset = m_scrollArea->verticalScrollBar()->value() - continuousTop_;
    const auto First = std::lower_bound(continuousPages_.cbegin(), continuousPages_.cend(), region.top() - Offset,
        [](const QRectF& Rect, qreal Top) { return Rect.bottom() < Top; });
    for (auto At = First; At != continuousPages_.cend() && At->top() + Offset <= region.bottom(); ++At) {
        const int i = int(At - continuousPages_.cbegin());
        const auto rect = At->translated(0, Offset);
        if (!rect.intersects(region)) continue;
        auto* cached=m_pageCache.object(i);
        QImage page=cached?*cached:requestPageImage(i,continuousScale_);
        if(page.isNull())continue;
        if(!cached)m_pageCache.insert(i,new QImage(page),qMax(1,int(page.sizeInBytes()/1024)));
        painter.drawImage(rect,page);
    }
}

void QPDFView::renderCurrentPageNow()
{
    hc::document::ImageTraceSpan RenderTrace("pdf.render",m_filePath);
    if (!m_document || m_pageCount <= 0 || m_currentPage < 0 || m_currentPage >= m_pageCount)
        return;

    qreal scale = m_zoomLevel / 100.0;
    if (m_zoomMode != CustomZoom) {
        const qreal viewW = qMax(1, m_scrollArea->viewport()->width());
        const qreal viewH = qMax(1, m_scrollArea->viewport()->height());
        qreal targetWidth = 0.0;
        qreal targetHeight = 0.0;

        if (m_viewMode == ContinuousScroll) {
            if (maxPageSize_.isEmpty()) {
                for (int Page = 0; Page < m_pageCount; ++Page)
                    maxPageSize_ = maxPageSize_.expandedTo(pageSize(Page));
            }
            const auto Size = m_viewRotation == 90 || m_viewRotation == 270 ? maxPageSize_.transposed() : maxPageSize_;
            targetWidth = Size.width();
            targetHeight = Size.height();

        } else if (m_viewMode == TwoPageSpread) {
            const auto [leftPageIndex, rightPageIndex] = spreadPagePair(m_currentPage);
            const QSizeF leftSize = rotatedPageSize(leftPageIndex);
            const QSizeF rightSize = rotatedPageSize(rightPageIndex);
            targetWidth = leftSize.width();
            targetHeight = leftSize.height();
            if (!rightSize.isEmpty()) {
                targetWidth += 24.0 + rightSize.width();
                targetHeight = qMax(targetHeight, rightSize.height());
            }
        } else {
            const QSizeF size = rotatedPageSize(m_currentPage);
            targetWidth = size.width();
            targetHeight = size.height();
        }

        if (targetWidth <= 0.0 || targetHeight <= 0.0)
            return;

        if (m_zoomMode == FitWidth)       scale = viewW / targetWidth;
        else if (m_zoomMode == FitHeight) scale = viewH / targetHeight;
        else if (m_zoomMode == FitPage)   scale = qMin(viewW / targetWidth, viewH / targetHeight);

        m_zoomLevel = scale * 100.0;
    }

    if (!qIsFinite(scale) || scale <= 0.0)
        scale = 1.0;

    QImage img;
    if (m_viewMode == TwoPageSpread) {
        img = renderSpreadImage(m_currentPage, scale);
    } else if (m_viewMode == ContinuousScroll) {
        layoutContinuousPages(scale);
        requestPageImage(m_currentPage,scale);
        emit viewStateChanged();return;
    } else {
        QImage* cached = m_pageCache.object(m_currentPage);
        img = cached ? *cached : requestPageImage(m_currentPage, scale);
        if (!cached && !img.isNull())
            m_pageCache.insert(m_currentPage,new QImage(img),qMax(1,int(img.sizeInBytes()/1024)));
    }

    if (img.isNull()) {
        m_pageLabel->clear();
        return;
    }

    m_pageLabel->setPixmap(QPixmap::fromImage(img));
    m_pageLabel->resize(img.size());

    emit viewStateChanged();
}

void QPDFView::startThumbnailGeneration()
{
    m_thumbList->clear();
    thumbnails_.clear();
    for (int Page = 0; Page < m_pageCount; ++Page)
        m_thumbList->addItem(tr("%1쪽").arg(Page + 1));
    m_thumbnailTimer->start(30);
}

void QPDFView::generateNextThumbnail()
{
    if (!m_document || IsRendering() || !m_sidebarTabs->isVisible())
        return;
    if (m_sidebarTabs->currentWidget() == m_bookmarkTree) {
        if (!bookmarksLoaded_)
            loadBookmarks();
        return;
    }

    auto* Viewport = m_thumbList->viewport();
    const qreal Dpr = Viewport->devicePixelRatioF();
    if (thumbnailDpr_ != Dpr) {
        thumbnailDpr_ = Dpr;
        thumbnails_.clear();
        Viewport->update();
    }

    const QModelIndex First = m_thumbList->indexAt(QPoint(Viewport->width() / 2, 0));
    if (!First.isValid())
        return;
    for (int Page = First.row(); Page < m_thumbList->count(); ++Page) {
        const QRect Row = m_thumbList->visualItemRect(m_thumbList->item(Page));
        if (Row.top() >= Viewport->height())
            break;
        if (thumbnails_.contains(Page))
            continue;

        const QSizeF PageSize = rotatedPageSize(Page);
        QImage Image;
        if (PageSize.width() > 0 && PageSize.height() > 0) {
            const qreal Scale = Dpr * qMin(ThumbnailSize.width() / PageSize.width(),
                                           ThumbnailSize.height() / PageSize.height());
            Image = renderPageToImage(Page, Scale);
        }
        Image.setDevicePixelRatio(Dpr);
        thumbnails_.insert(Page, new QPixmap(QPixmap::fromImage(Image)), 1 + Image.sizeInBytes() / 1024);
        Viewport->update(Row);
        return;
    }
}

// ── 목차/북마크 ──
void QPDFView::loadBookmarks()
{
    bookmarksLoaded_=true;
    m_bookmarkTree->clear();
    if (!m_document) return;
    FPDF_BOOKMARK root = FPDFBookmark_GetFirstChild(m_document, nullptr);
    if (!root) return;
    loadBookmarkChildren(nullptr, nullptr);
}

void QPDFView::loadBookmarkChildren(FPDF_BOOKMARK parent, QTreeWidgetItem* parentItem)
{
    FPDF_BOOKMARK child = FPDFBookmark_GetFirstChild(m_document, parent);
    while (child) {
        // 제목 가져오기
        unsigned long len = FPDFBookmark_GetTitle(child, nullptr, 0);
        QString title;
        if (len > 0) {
            QVector<char16_t> buf(len / 2 + 1, 0);
            FPDFBookmark_GetTitle(child, buf.data(), len);
            title = QString::fromUtf16(buf.data());
        }

        // 대상 페이지
        int page = 0;
        FPDF_DEST dest = FPDFBookmark_GetDest(m_document, child);
        if (dest)
            page = FPDFDest_GetDestPageIndex(m_document, dest);

        auto* item = new QTreeWidgetItem;
        item->setText(0, title);
        item->setData(0, Qt::UserRole, page);

        if (parentItem)
            parentItem->addChild(item);
        else
            m_bookmarkTree->addTopLevelItem(item);

        // 재귀
        loadBookmarkChildren(child, item);

        child = FPDFBookmark_GetNextSibling(m_document, child);
    }
}

// ═══════════════════════════════════════════════════════════
// 검색
// ═══════════════════════════════════════════════════════════
void QPDFView::searchText(const QString& text)
{
    if (m_searchText != text) matchesValid_ = false;
    m_searchText = text;
    m_searchPage = m_currentPage;
    m_searchMatchStart = -1;
    m_searchMatchCount = 0;
    m_searchResultIndex = -1;
    m_searchResultTotal = 0;
    if (m_searchText.trimmed().isEmpty()) {
        clearSearchHighlights();
        m_pageCache.clear();
        renderCurrentPage();
        emit viewStateChanged();
        return;
    }
    searchNext();
}

void QPDFView::searchNext()
{
    if (m_searchText.isEmpty() || !m_document) return;

    const auto& allResults = findAllSearchResults();
    if (allResults.isEmpty()) {
        clearSearchHighlights();
        m_searchMatchStart = -1;
        m_searchMatchCount = 0;
        m_searchResultIndex = -1;
        m_searchResultTotal = 0;
        m_pageCache.clear();
        renderCurrentPage();
        emit viewStateChanged();
        hc::ui::MessageDialog::information(this, tr("검색"), tr("'%1'을(를) 찾을 수 없습니다.").arg(m_searchText));
        return;
    }

    const int currentIndex = searchResultIndexFor(allResults, m_searchPage, m_searchMatchStart);
    int nextIndex = -1;
    if (currentIndex >= 0) {
        nextIndex = (currentIndex + 1) % allResults.size();
    } else {
        for (int i = 0; i < allResults.size(); ++i) {
            const SearchResult& result = allResults.at(i);
            if (result.pageIndex >= m_searchPage) {
                nextIndex = i;
                break;
            }
        }
        if (nextIndex < 0)
            nextIndex = 0;
    }

    applySearchResultSelection(allResults, nextIndex);
}

void QPDFView::searchPrev()
{
    if (m_searchText.isEmpty() || !m_document) return;

    const auto& allResults = findAllSearchResults();
    if (allResults.isEmpty()) {
        clearSearchHighlights();
        m_searchMatchStart = -1;
        m_searchMatchCount = 0;
        m_searchResultIndex = -1;
        m_searchResultTotal = 0;
        m_pageCache.clear();
        renderCurrentPage();
        emit viewStateChanged();
        hc::ui::MessageDialog::information(this, tr("검색"), tr("'%1'을(를) 찾을 수 없습니다.").arg(m_searchText));
        return;
    }

    const int currentIndex = searchResultIndexFor(allResults, m_searchPage, m_searchMatchStart);
    int prevIndex = -1;
    if (currentIndex >= 0) {
        prevIndex = (currentIndex - 1 + allResults.size()) % allResults.size();
    } else {
        for (int i = allResults.size() - 1; i >= 0; --i) {
            const SearchResult& result = allResults.at(i);
            if (result.pageIndex <= m_searchPage) {
                prevIndex = i;
                break;
            }
        }
        if (prevIndex < 0)
            prevIndex = allResults.size() - 1;
    }

    applySearchResultSelection(allResults, prevIndex);
}

QVector<QPDFView::SearchResult> QPDFView::findSearchResultsOnPage(int pageIndex) const
{
    QVector<SearchResult> results;
    if (!m_document || m_searchText.isEmpty() || pageIndex < 0 || pageIndex >= m_pageCount)
        return results;

    FPDF_PAGE page = FPDF_LoadPage(m_document, pageIndex);
    if (!page)
        return results;

    FPDF_TEXTPAGE textPage = FPDFText_LoadPage(page);
    if (!textPage) {
        FPDF_ClosePage(page);
        return results;
    }

    FPDF_SCHHANDLE search = FPDFText_FindStart(
        textPage,
        reinterpret_cast<const FPDF_WIDESTRING>(m_searchText.utf16()),
        0,
        0);
    while (search && FPDFText_FindNext(search)) {
        SearchResult result;
        result.pageIndex = pageIndex;
        result.startIndex = FPDFText_GetSchResultIndex(search);
        result.count = FPDFText_GetSchCount(search);

        const int rectCount = FPDFText_CountRects(textPage, result.startIndex, result.count);
        for (int rectIndex = 0; rectIndex < rectCount; ++rectIndex) {
            double left = 0.0;
            double top = 0.0;
            double right = 0.0;
            double bottom = 0.0;
            if (FPDFText_GetRect(textPage, rectIndex, &left, &top, &right, &bottom))
                result.rects.append({left, right, bottom, top});
        }

        if (result.isValid())
            results.append(result);
    }

    if (search)
        FPDFText_FindClose(search);
    FPDFText_ClosePage(textPage);
    FPDF_ClosePage(page);
    return results;
}

const QVector<QPDFView::SearchResult>& QPDFView::findAllSearchResults()
{
    if (!matchesValid_) {
        cachedMatches_.clear();
        if (m_document && !m_searchText.isEmpty())
            for (int Page = 0; Page < m_pageCount; ++Page)
                cachedMatches_.append(findSearchResultsOnPage(Page));
        matchesValid_ = true;
    }
    return cachedMatches_;
}

int QPDFView::searchResultIndexFor(const QVector<SearchResult>& results, int pageIndex, int startIndex) const
{
    const auto Key = std::pair{pageIndex, startIndex};
    const auto It = std::lower_bound(results.cbegin(), results.cend(), Key,
        [](const SearchResult& Item, const auto& Position) {
            return std::pair{Item.pageIndex, Item.startIndex} < Position;
        });
    return It != results.cend() && It->pageIndex == pageIndex && It->startIndex == startIndex
        ? int(It - results.cbegin()) : -1;
}

void QPDFView::applySearchResultSelection(const QVector<SearchResult>& results, int resultIndex)
{
    if (resultIndex < 0 || resultIndex >= results.size())
        return;

    const SearchResult& result = results.at(resultIndex);
    if (!result.isValid())
        return;

    if (m_currentPage != result.pageIndex)
        goToPage(result.pageIndex);

    updateSearchHighlights(result.pageIndex, result.startIndex);
    m_searchPage = result.pageIndex;
    m_searchMatchStart = result.startIndex;
    m_searchMatchCount = result.count;
    m_searchResultIndex = resultIndex + 1;
    m_searchResultTotal = results.size();
    m_pageCache.clear();
    renderCurrentPage();
    revealSearchResult(result);
    emit viewStateChanged();
}

void QPDFView::updateSearchHighlights(int pageIndex, int activeStartIndex)
{
    const auto First = std::lower_bound(cachedMatches_.cbegin(), cachedMatches_.cend(), pageIndex,
        [](const SearchResult& Match, int Page) { return Match.pageIndex < Page; });
    m_searchHighlights.clear();
    for (auto It = First; It != cachedMatches_.cend() && It->pageIndex == pageIndex; ++It)
        m_searchHighlights.append(*It);
    if (activeStartIndex >= 0)
        m_searchMatchStart = activeStartIndex;
}

void QPDFView::clearSearchHighlights()
{
    m_searchHighlights.clear();
}

void QPDFView::revealSearchResult(const SearchResult& result)
{
    if (!result.isValid() || !m_pageLabel || !m_scrollArea)
        return;

    qreal scaleRatio = 1.0;
    const QList<PageViewportInfo> pages = currentViewportPages(scaleRatio);
    if (!qIsFinite(scaleRatio) || scaleRatio <= 0.0)
        scaleRatio = 1.0;

    QRectF pageRectInLabel;
    for (const PageViewportInfo& pageInfo : pages) {
        if (pageInfo.pageIndex != result.pageIndex)
            continue;

        pageRectInLabel = QRectF(m_pageLabel->mapFrom(this, pageInfo.rect.topLeft().toPoint()), pageInfo.rect.size());
        break;
    }

    if (!pageRectInLabel.isValid() || pageRectInLabel.isEmpty())
        return;

    QRectF activeRect;
    for (const PdfRect& rect : result.rects) {
        const QRectF mappedRect = mapPdfRectToImageRect(rect, result.pageIndex, scaleRatio).translated(pageRectInLabel.topLeft());
        if (!mappedRect.isValid() || mappedRect.isEmpty())
            continue;
        activeRect = activeRect.isNull() ? mappedRect : activeRect.united(mappedRect);
    }

    const QRectF targetRect = activeRect.isValid() && !activeRect.isEmpty() ? activeRect : pageRectInLabel;
    animateScrollToRect(targetRect);
}

void QPDFView::animateScrollToRect(const QRectF& targetRectInLabel)
{
    if (!m_scrollArea)
        return;

    QScrollBar* horizontalScrollBar = m_scrollArea->horizontalScrollBar();
    QScrollBar* verticalScrollBar = m_scrollArea->verticalScrollBar();
    QWidget* viewport = m_scrollArea->viewport();
    if (!horizontalScrollBar || !verticalScrollBar || !viewport)
        return;

    const QRectF expandedTarget = targetRectInLabel.marginsAdded(QMarginsF(36.0, 28.0, 36.0, 28.0));
    const qreal centeredX = expandedTarget.center().x() - (viewport->width() / 2.0);
    const qreal centeredY = expandedTarget.center().y() - (viewport->height() / 2.0);

    const int targetX = qBound(horizontalScrollBar->minimum(),
                               qRound(centeredX),
                               horizontalScrollBar->maximum());
    const int targetY = qBound(verticalScrollBar->minimum(),
                               qRound(centeredY),
                               verticalScrollBar->maximum());

    animateScrollBarTo(horizontalScrollBar, m_horizontalScrollAnimation, targetX);
    animateScrollBarTo(verticalScrollBar, m_verticalScrollAnimation, targetY);
}

void QPDFView::animateScrollBarTo(QScrollBar* scrollBar, QPropertyAnimation* animation, int targetValue)
{
    if (!scrollBar || !animation)
        return;

    const int startValue = scrollBar->value();
    const int distance = qAbs(targetValue - startValue);
    if (distance <= 2) {
        scrollBar->setValue(targetValue);
        return;
    }

    animation->stop();
    animation->setStartValue(startValue);
    animation->setEndValue(targetValue);
    animation->setDuration(qBound(120, 120 + distance / 4, 260));
    animation->setEasingCurve(QEasingCurve::OutCubic);
    animation->start();
}

void QPDFView::clearSelectionState()
{
    m_selectedText.clear();
    m_selectedTextPage = -1;
    m_selectedTextBounds = {};
    m_selectedImage = {};
    m_selectionAnchorPage = -1;
}

QPDFView::TextHitInfo QPDFView::textHitTestAtViewPoint(const QPoint& viewPos) const
{
    TextHitInfo hitInfo;
    if (!m_document)
        return hitInfo;

    int pageIndex = -1;
    QPointF pdfPoint;
    if (!mapViewPointToPage(viewPos, &pageIndex, &pdfPoint))
        return hitInfo;

    qreal scaleRatio = 1.0;
    const QList<PageViewportInfo> pages = currentViewportPages(scaleRatio);
    Q_UNUSED(pages);
    if (!qIsFinite(scaleRatio) || scaleRatio <= 0.0)
        scaleRatio = 1.0;

    FPDF_PAGE page = FPDF_LoadPage(m_document, pageIndex);
    if (!page)
        return hitInfo;

    FPDF_TEXTPAGE textPage = FPDFText_LoadPage(page);
    if (!textPage) {
        FPDF_ClosePage(page);
        return hitInfo;
    }

    const double pdfTolerance = qBound(0.15, 0.85 / scaleRatio, 0.6);
    const int charIndex = FPDFText_GetCharIndexAtPos(textPage,
                                                     pdfPoint.x(),
                                                     pdfPoint.y(),
                                                     pdfTolerance,
                                                     pdfTolerance);
    if (charIndex >= 0) {
        FS_RECTF looseRect{};
        bool hasBounds = false;
        PdfRect bounds;
        if (FPDFText_GetLooseCharBox(textPage, charIndex, &looseRect)) {
            bounds = {looseRect.left, looseRect.right, looseRect.bottom, looseRect.top};
            hasBounds = bounds.isValid();
        }
        if (!hasBounds) {
            double left = 0.0;
            double right = 0.0;
            double bottom = 0.0;
            double top = 0.0;
            if (FPDFText_GetCharBox(textPage, charIndex, &left, &right, &bottom, &top)) {
                bounds = {left, right, bottom, top};
                hasBounds = bounds.isValid();
            }
        }

        if (hasBounds) {
            const qreal hitPadding = qBound(0.05, 0.55 / scaleRatio, 0.35);
            const bool insideBounds = pdfPoint.x() >= (bounds.left - hitPadding)
                                   && pdfPoint.x() <= (bounds.right + hitPadding)
                                   && pdfPoint.y() >= (bounds.bottom - hitPadding)
                                   && pdfPoint.y() <= (bounds.top + hitPadding);
            if (insideBounds) {
                hitInfo.hit = true;
                hitInfo.pageIndex = pageIndex;
                hitInfo.charIndex = charIndex;
                hitInfo.bounds = bounds;
            }
        }
    }

    FPDFText_ClosePage(textPage);
    FPDF_ClosePage(page);
    return hitInfo;
}

bool QPDFView::hasTextAtViewPoint(const QPoint& viewPos) const
{
    return textHitTestAtViewPoint(viewPos).hit;
}

void QPDFView::updateHoverCursor(const QPoint& viewPos, Qt::MouseButtons buttons)
{
    const Qt::CursorShape cursorShape = (m_annotationTool != AnnotationNone)
        ? Qt::CrossCursor
        : (m_dragSelectingText || (buttons & Qt::LeftButton) || hasTextAtViewPoint(viewPos))
        ? Qt::IBeamCursor
        : Qt::ArrowCursor;

    auto applyCursor = [cursorShape](QWidget* widget) {
        if (!widget)
            return;
        if (widget->cursor().shape() != cursorShape)
            widget->setCursor(cursorShape);
    };

    applyCursor(this);
    applyCursor(m_pageLabel);
    applyCursor(m_scrollArea ? m_scrollArea->viewport() : nullptr);
}

QImage QPDFView::imageFromPdfBitmap(FPDF_BITMAP bitmap)
{
    if (!bitmap)
        return {};

    const int width = FPDFBitmap_GetWidth(bitmap);
    const int height = FPDFBitmap_GetHeight(bitmap);
    const int stride = FPDFBitmap_GetStride(bitmap);
    const int format = FPDFBitmap_GetFormat(bitmap);
    const uchar* src = static_cast<const uchar*>(FPDFBitmap_GetBuffer(bitmap));
    if (!src || width <= 0 || height <= 0 || stride <= 0)
        return {};

    switch (format) {
        case FPDFBitmap_Gray: {
            QImage img(width, height, QImage::Format_Grayscale8);
            for (int y = 0; y < height; ++y)
                memcpy(img.scanLine(y), src + y * stride, width);
            return img;
        }
        case FPDFBitmap_BGR: {
            QImage img(width, height, QImage::Format_BGR888);
            for (int y = 0; y < height; ++y)
                memcpy(img.scanLine(y), src + y * stride, width * 3);
            return img;
        }
        case FPDFBitmap_BGRA:
        case FPDFBitmap_BGRA_Premul: {
            QImage img(width, height,
                       format == FPDFBitmap_BGRA_Premul ? QImage::Format_ARGB32_Premultiplied
                                                        : QImage::Format_ARGB32);
            for (int y = 0; y < height; ++y)
                memcpy(img.scanLine(y), src + y * stride, width * 4);
            return img;
        }
        case FPDFBitmap_BGRx:
        default: {
            QImage img(width, height, QImage::Format_ARGB32);
            for (int y = 0; y < height; ++y) {
                const uchar* srcLine = src + y * stride;
                QRgb* dstLine = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < width; ++x) {
                    const int offset = x * 4;
                    dstLine[x] = qRgba(srcLine[offset + 2], srcLine[offset + 1], srcLine[offset + 0], 255);
                }
            }
            return img;
        }
    }
}

QPDFView::SelectedImageInfo QPDFView::extractTopmostImageAtPoint(int pageIndex, const QPointF& pdfPoint) const
{
    SelectedImageInfo selection;
    if (!m_document || pageIndex < 0 || pageIndex >= m_pageCount)
        return selection;

    FPDF_PAGE page = FPDF_LoadPage(m_document, pageIndex);
    if (!page)
        return selection;

    const int objectCount = FPDFPage_CountObjects(page);
    for (int objectIndex = objectCount - 1; objectIndex >= 0; --objectIndex) {
        FPDF_PAGEOBJECT object = FPDFPage_GetObject(page, objectIndex);
        if (!object || FPDFPageObj_GetType(object) != FPDF_PAGEOBJ_IMAGE)
            continue;

        float left = 0.0f;
        float bottom = 0.0f;
        float right = 0.0f;
        float top = 0.0f;
        if (!FPDFPageObj_GetBounds(object, &left, &bottom, &right, &top))
            continue;

        if (pdfPoint.x() < left || pdfPoint.x() > right || pdfPoint.y() < bottom || pdfPoint.y() > top)
            continue;

        FPDF_BITMAP bitmap = FPDFImageObj_GetBitmap(object);
        if (!bitmap)
            bitmap = FPDFImageObj_GetRenderedBitmap(m_document, page, object);
        if (!bitmap)
            continue;

        selection.pageIndex = pageIndex;
        selection.bounds = {left, right, bottom, top};
        selection.image = imageFromPdfBitmap(bitmap);
        FPDFBitmap_Destroy(bitmap);
        break;
    }

    FPDF_ClosePage(page);
    return selection;
}

bool QPDFView::selectImageAtViewPoint(const QPoint& viewPos)
{
    int pageIndex = -1;
    QPointF pdfPoint;
    if (!mapViewPointToPage(viewPos, &pageIndex, &pdfPoint))
        return false;

    SelectedImageInfo selection = extractTopmostImageAtPoint(pageIndex, pdfPoint);
    if (!selection.isValid())
        return false;

    m_selectedImage = selection;
    m_selectedText.clear();
    m_selectedTextPage = -1;
    m_selectedTextBounds = {};
    return true;
}

// ═══════════════════════════════════════════════════════════
// 인쇄용 렌더링
// ═══════════════════════════════════════════════════════════
void QPDFView::renderPage(QPainter* painter, int pageIndex, const QRectF& rect)
{
    FPDF_PAGE page = FPDF_LoadPage(m_document, pageIndex);
    if (!page) return;
    // Print the document as stored; the view rotation is a screen-only preference.
    const int savedRotation = std::exchange(m_viewRotation, 0);
    QImage img = renderPageToImage(pageIndex, rect.width() / FPDF_GetPageWidth(page));
    m_viewRotation = savedRotation;
    painter->drawImage(rect, img);
    FPDF_ClosePage(page);
}

int QPDFView::pageCount() const { return m_pageCount; }

// ═══════════════════════════════════════════════════════════
// 도구모음
// ═══════════════════════════════════════════════════════════
QToolBar* QPDFView::createToolBar()
{
    auto* tb = QBaseView::createToolBar();
    // Page number, zoom value, page layout and rotation are status bar pickers; the toolbar keeps actions.
    connect(MV_CREATE_TOOLBAR_ACTION(tb, "pdf.previousPage"),
            &QAction::triggered, this, &QPDFView::previousPage);
    connect(MV_CREATE_TOOLBAR_ACTION(tb, "pdf.nextPage"),
            &QAction::triggered, this, &QPDFView::nextPage);
    tb->addSeparator();

    connect(MV_CREATE_TOOLBAR_ACTION(tb, "pdf.zoomOut"), &QAction::triggered, this, [this] { setZoomLevel(m_zoomLevel / 1.25); });
    connect(MV_CREATE_TOOLBAR_ACTION(tb, "pdf.zoomIn"), &QAction::triggered, this, [this] { setZoomLevel(m_zoomLevel * 1.25); });
    auto* fitModeGroup = new QActionGroup(tb);
    fitModeGroup->setExclusive(true);
    auto* fitWidthAction = MV_CREATE_TOOLBAR_ACTION(tb, "pdf.fitWidth");
    auto* fitPageAction = MV_CREATE_TOOLBAR_ACTION(tb, "pdf.fitPage");
    fitModeGroup->addAction(fitWidthAction);
    fitModeGroup->addAction(fitPageAction);
    fitWidthAction->setChecked(m_zoomMode == FitWidth);
    fitPageAction->setChecked(m_zoomMode == FitPage);
    connect(fitWidthAction, &QAction::triggered, this, [this]{ setZoomMode(FitWidth); });
    connect(fitPageAction, &QAction::triggered, this, [this]{ setZoomMode(FitPage); });
    connect(this, &QPDFView::viewStateChanged, fitWidthAction, [this, fitWidthAction, fitPageAction] {
        // A custom zoom leaves both unchecked; an exclusive group would keep the last one.
        fitWidthAction->setChecked(m_zoomMode == FitWidth);
        fitPageAction->setChecked(m_zoomMode == FitPage);
        if (m_zoomMode != FitWidth && m_zoomMode != FitPage) {
            fitWidthAction->actionGroup()->setExclusive(false);
            fitWidthAction->setChecked(false); fitPageAction->setChecked(false);
            fitWidthAction->actionGroup()->setExclusive(true);
        }
    });
    tb->addSeparator();

    // View rotation; turning the stored page is the PDF › 현재 쪽 회전 (편집) command.
    connect(MV_CREATE_TOOLBAR_ACTION(tb, "pdf.rotateLeft"), &QAction::triggered, this, [this] {
        setViewRotation(m_viewRotation - 90);
    });
    connect(MV_CREATE_TOOLBAR_ACTION(tb, "pdf.rotateRight"), &QAction::triggered, this, [this] {
        setViewRotation(m_viewRotation + 90);
    });
    tb->addSeparator();

    auto* searchEdit = new QLineEdit(tb);
    m_searchField = searchEdit;
    searchEdit->setObjectName(QStringLiteral("pdfSearchField"));
    searchEdit->setPlaceholderText(tr("문서에서 찾기"));
    searchEdit->setAccessibleName(tr("문서에서 찾기"));
    searchEdit->setClearButtonEnabled(true);
    searchEdit->setMaximumWidth(200);
    connect(searchEdit, &QLineEdit::returnPressed, this, [this, searchEdit]{
        searchText(searchEdit->text());
    });
    tb->addWidget(searchEdit);
    connect(MV_CREATE_TOOLBAR_ACTION(tb, "pdf.searchPrev"),
            &QAction::triggered, this, &QPDFView::searchPrev);
    connect(MV_CREATE_TOOLBAR_ACTION(tb, "pdf.searchNext"),
            &QAction::triggered, this, &QPDFView::searchNext);

    // Panel toggles sit at the right edge with their names (prototype '패널' · '주석').
    auto* spacer = new QWidget(tb);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacer);
    const auto named = [tb](QAction* action, const QString& text) {
        action->setText(text);
        if (auto* button = qobject_cast<QToolButton*>(tb->widgetForAction(action)))
            button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    };
    auto* tocAction = MV_CREATE_TOOLBAR_ACTION(tb, "pdf.toggleToc");
    named(tocAction, tr("패널"));
    tocAction->setChecked(m_sidebarPos != SidebarHidden);
    connect(this, &QPDFView::viewStateChanged, tocAction, [this, tocAction] {
        tocAction->setChecked(m_sidebarPos != SidebarHidden);
    });
    connect(tocAction, &QAction::triggered, this, [this]{
        setSidebarPosition(m_sidebarPos == SidebarHidden ? SidebarLeft : SidebarHidden);
    });

    auto* annotationToolsAction = MV_CREATE_TOOLBAR_ACTION(tb, "pdf.toggleAnnotations");
    named(annotationToolsAction, tr("주석"));
    annotationToolsAction->setChecked(m_annotationToolBarVisible);
    connect(annotationToolsAction, &QAction::triggered, this, [this](bool checked) {
        setAnnotationToolBarVisible(checked);
    });
    connect(this, &QPDFView::viewStateChanged, annotationToolsAction, [this, annotationToolsAction] {
        annotationToolsAction->setChecked(m_annotationToolBarVisible);
    });

    return tb;
}

QToolBar* QPDFView::createAuxiliaryToolBar()
{
    auto* tb = new QToolBar(this);
    tb->setMovable(false);
    tb->setIconSize(QSize(16, 16));  // 시안: 32 단추 안 16 그림
    tb->setToolButtonStyle(Qt::ToolButtonIconOnly);
    tb->setVisible(m_annotationToolBarVisible && isToolBarVisible());
    m_annotationToolBar = tb;
    m_auxiliaryToolBar = tb;
    connect(tb, &QObject::destroyed, this, [this, tb] {
        if (m_annotationToolBar == tb)
            m_annotationToolBar = nullptr;
        if (m_auxiliaryToolBar == tb)
            m_auxiliaryToolBar = nullptr;
    });

    auto* toolGroup = new QActionGroup(tb);
    toolGroup->setExclusive(true);

    const auto addToolAction = [this, tb, toolGroup](const char* key, AnnotationTool tool) {
        auto* action = ToolbarIcons::createAction(tb, QString::fromLatin1(key), __FILE__, __LINE__);
        action->setCheckable(true);
        action->setChecked(m_annotationTool == tool);
        toolGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, tool] {
            setAnnotationTool(tool);
        });
        connect(this, &QPDFView::viewStateChanged, action, [this, action, tool] {
            action->setChecked(m_annotationTool == tool);
        });
    };

    addToolAction("pdf.annot.select", AnnotationNone);
    addToolAction("pdf.annot.highlight", AnnotationHighlight);
    addToolAction("pdf.annot.ink", AnnotationInk);
    addToolAction("pdf.annot.freeText", AnnotationFreeText);
    addToolAction("pdf.annot.underline", AnnotationUnderline);
    addToolAction("pdf.annot.strikeOut", AnnotationStrikeOut);
    addToolAction("pdf.annot.note", AnnotationNote);
    tb->addSeparator();

    auto* colorAction = MV_CREATE_TOOLBAR_ACTION(tb, "widget.colorButton");
    colorAction->setToolTip(tr("어노테이션 색상 선택"));
    connect(colorAction, &QAction::triggered, this, [this] {
        const QColor chosen = QColorDialog::getColor(m_annotationColor, this, tr("어노테이션 색상"), QColorDialog::ShowAlphaChannel);
        if (chosen.isValid()) {
            m_annotationColor = chosen;
            emit viewStateChanged();
        }
    });

    auto* thicknessSpin = new QDoubleSpinBox(tb);
    thicknessSpin->setRange(0.5, 64.0);
    thicknessSpin->setSingleStep(0.5);
    thicknessSpin->setDecimals(1);
    thicknessSpin->setSuffix(tr(" pt"));
    thicknessSpin->setValue(m_annotationThickness);
    thicknessSpin->setToolTip(tr("형광펜/선 굵기"));
    connect(thicknessSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double value) {
        m_annotationThickness = value;
    });
    tb->addWidget(new QLabel(tr(" 굵기: "), tb));
    tb->addWidget(thicknessSpin);

    auto* fontCombo = new QFontComboBox(tb);
    fontCombo->setCurrentFont(m_annotationFont);
    fontCombo->setMaximumWidth(180);
    fontCombo->setToolTip(tr("자유 텍스트 글꼴"));
    connect(fontCombo, &QFontComboBox::currentFontChanged, this, [this](const QFont& font) {
        m_annotationFont = font;
    });
    tb->addWidget(new QLabel(tr(" 글꼴: "), tb));
    tb->addWidget(fontCombo);

    auto* fontSizeSpin = new QDoubleSpinBox(tb);
    fontSizeSpin->setRange(4.0, 96.0);
    fontSizeSpin->setSingleStep(1.0);
    fontSizeSpin->setDecimals(0);
    fontSizeSpin->setSuffix(tr(" pt"));
    fontSizeSpin->setValue(m_annotationFontSize);
    fontSizeSpin->setToolTip(tr("자유 텍스트 크기"));
    connect(fontSizeSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double value) {
        m_annotationFontSize = value;
    });
    tb->addWidget(new QLabel(tr(" 크기: "), tb));
    tb->addWidget(fontSizeSpin);

    return tb;
}

// ═══════════════════════════════════════════════════════════
// 이벤트
// ═══════════════════════════════════════════════════════════
void QPDFView::wheelEvent(QWheelEvent* event)
{
    auto scrollViewportByWheel = [this](QWheelEvent* e) -> bool {
        if (!m_scrollArea) return false;

        QScrollBar* vbar = m_scrollArea->verticalScrollBar();
        if (!vbar || vbar->maximum() <= vbar->minimum())
            return false;

        int scrollDelta = e->pixelDelta().y();
        if (scrollDelta == 0) {
            const int angleY = e->angleDelta().y();
            if (angleY == 0) return false;
            const int steps = angleY / 120;
            scrollDelta = (steps != 0 ? steps : (angleY > 0 ? 1 : -1)) * qMax(24, vbar->singleStep() * 3);
        }

        if(m_viewMode==ContinuousScroll){
            const auto previous=continuousTop_;setContinuousOffset(continuousTop_-scrollDelta);continuousScrollChanged();return previous!=continuousTop_;
        }
        const int oldValue = vbar->value();
        const int newValue = qBound(vbar->minimum(), oldValue - scrollDelta, vbar->maximum());
        if (newValue == oldValue)
            return false;

        vbar->setValue(newValue);
        return true;
    };

    if (event->modifiers() & Qt::ControlModifier) {
        setZoomLevel(m_zoomLevel + (event->angleDelta().y() > 0 ? 10.0 : -10.0));
        event->accept();
    } else {
        if (!m_document || m_pageCount <= 0) {
            scrollViewportByWheel(event);
            QBaseView::wheelEvent(event);
            return;
        }

        const int deltaY = event->angleDelta().y();
        if (deltaY == 0) {
            if (!scrollViewportByWheel(event))
                QBaseView::wheelEvent(event);
            return;
        }

        if (m_viewMode == ContinuousScroll) {
            if (!scrollViewportByWheel(event))
                QBaseView::wheelEvent(event);
            else
                event->accept();
            return;
        }

        const bool movingToLowerPage  = deltaY > 0;
        const bool movingToHigherPage = deltaY < 0;
        const bool atFirstPage = (m_currentPage <= 0);
        const bool atLastPage  = (m_currentPage >= m_pageCount - 1);

        if ((movingToLowerPage && atFirstPage) || (movingToHigherPage && atLastPage)) {
            m_wheelRemainder = 0;
            scrollViewportByWheel(event);
            event->accept();
            return;
        }

        if ((m_wheelRemainder > 0 && deltaY < 0) || (m_wheelRemainder < 0 && deltaY > 0))
            m_wheelRemainder = 0;

        m_wheelRemainder += deltaY;

        while (m_wheelRemainder >= 120) {
            previousPage();
            m_wheelRemainder -= 120;
        }
        while (m_wheelRemainder <= -120) {
            nextPage();
            m_wheelRemainder += 120;
        }

        event->accept();
    }
}

void QPDFView::resizeEvent(QResizeEvent* event)
{
    QBaseView::resizeEvent(event);
    if (m_zoomMode != CustomZoom) { m_pageCache.clear(); renderCurrentPage(); }
}

bool QPDFView::canCopy() const
{
    return hasTextSelection() || hasImageSelection();
}

bool QPDFView::copySelection()
{
    if(ClipboardRestricted()){emit ClipboardRequested("copy");return true;}
    if (!canCopy())
        return false;

    if (auto* clipboard = QApplication::clipboard()) {
        if (hasTextSelection()) {
            clipboard->setText(m_selectedText);
            return true;
        }
        if (hasImageSelection()) {
            clipboard->setImage(m_selectedImage.image);
            return true;
        }
    }
    return false;
}

bool QPDFView::SelectAllText()
{
    if (!m_document || m_currentPage < 0 || m_currentPage >= m_pageCount)
        return false;
    FPDF_PAGE page = FPDF_LoadPage(m_document, m_currentPage);
    if (!page)
        return false;
    FPDF_TEXTPAGE textPage = FPDFText_LoadPage(page);
    if (!textPage) {
        FPDF_ClosePage(page);
        return false;
    }

    QString text;
    PdfRect bounds;
    const int charCount = FPDFText_CountChars(textPage);
    if (charCount > 0) {
        QVector<char16_t> buffer(charCount + 1, 0);
        // The count written includes the terminator.
        const int written = FPDFText_GetText(textPage, 0, charCount, reinterpret_cast<unsigned short*>(buffer.data()));
        text = QString::fromUtf16(buffer.constData(), qMax(0, written - 1)).trimmed();
        // The selection model keeps one box per page: the union of the text runs.
        const int rectCount = FPDFText_CountRects(textPage, 0, charCount);
        for (int rectIndex = 0; rectIndex < rectCount; ++rectIndex) {
            double left = 0.0, top = 0.0, right = 0.0, bottom = 0.0;
            if (!FPDFText_GetRect(textPage, rectIndex, &left, &top, &right, &bottom))
                continue;
            const PdfRect rect{left, right, bottom, top};
            if (!rect.isValid())
                continue;
            bounds = bounds.isValid()
                ? PdfRect{qMin(bounds.left, rect.left), qMax(bounds.right, rect.right), qMin(bounds.bottom, rect.bottom), qMax(bounds.top, rect.top)}
                : rect;
        }
    }
    FPDFText_ClosePage(textPage);
    FPDF_ClosePage(page);
    if (text.isEmpty())
        return false;

    m_selectedText = text;
    m_selectedTextPage = m_currentPage;
    m_selectedTextBounds = bounds;
    m_selectedImage = {};
    m_pageCache.clear();
    renderCurrentPage();
    updateCopyAvailability();
    return true;
}

void QPDFView::FocusSearchField()
{
    if (!m_searchField)
        return;
    // The field lives on the view toolbar; reveal it when the toolbar was hidden.
    if (auto* bar = m_searchField->parentWidget(); bar && bar->isHidden())
        bar->show();
    m_searchField->setFocus(Qt::ShortcutFocusReason);
    m_searchField->selectAll();
}

// ═══════════════════════════════════════════════════════════
// 우클릭 메뉴
// ═══════════════════════════════════════════════════════════
void QPDFView::showPageContextMenu(const QPoint& globalPos)
{
    QMenu menu(this);
    menu.addAction(ToolbarIcons::iconByName(QStringLiteral("copy")), tr("복사"), QKeySequence(QKeySequence::Copy), this, [this] { copySelection(); })
        ->setEnabled(canCopy());
    menu.addAction(tr("전체 선택"), QKeySequence(QKeySequence::SelectAll), this, [this] { SelectAllText(); })
        ->setEnabled(m_document != nullptr);
    menu.addSeparator();
    menu.addAction(ToolbarIcons::iconByName(QStringLiteral("search")), tr("찾기…"), QKeySequence(QKeySequence::Find), this, &QPDFView::FocusSearchField)
        ->setEnabled(!m_searchField.isNull());
    menu.addSeparator();
    menu.addAction(ToolbarIcons::iconForActionKey(QStringLiteral("pdf.zoomIn"), __FILE__, __LINE__), tr("확대"), this, [this] { setZoomLevel(m_zoomLevel * 1.25); });
    menu.addAction(ToolbarIcons::iconForActionKey(QStringLiteral("pdf.zoomOut"), __FILE__, __LINE__), tr("축소"), this, [this] { setZoomLevel(m_zoomLevel / 1.25); });

    auto* fitMenu = menu.addMenu(tr("맞춤"));
    auto* fitGroup = new QActionGroup(fitMenu);
    const auto addFit = [this, fitMenu, fitGroup](const QString& text, bool checked, std::function<void()> run) {
        auto* action = fitMenu->addAction(text, this, std::move(run));
        action->setCheckable(true);
        action->setChecked(checked);
        fitGroup->addAction(action);
    };
    addFit(tr("너비 맞춤"), m_zoomMode == FitWidth, [this] { setZoomMode(FitWidth); });
    addFit(tr("쪽 맞춤"), m_zoomMode == FitPage, [this] { setZoomMode(FitPage); });
    addFit(tr("실제 크기"), m_zoomMode == CustomZoom && qRound(m_zoomLevel) == 100, [this] { setZoomLevel(100); });

    auto* rotateMenu = menu.addMenu(tr("회전"));
    rotateMenu->addAction(ToolbarIcons::iconForActionKey(QStringLiteral("pdf.rotateLeft"), __FILE__, __LINE__), tr("왼쪽으로 90°"), this,
                          [this] { setViewRotation(m_viewRotation - 90); });
    rotateMenu->addAction(ToolbarIcons::iconForActionKey(QStringLiteral("pdf.rotateRight"), __FILE__, __LINE__), tr("오른쪽으로 90°"), this,
                          [this] { setViewRotation(m_viewRotation + 90); });
    menu.addSeparator();

    // Same tools as the annotation toolbar; picking a drawing tool brings the toolbar up.
    auto* annotationMenu = menu.addMenu(tr("주석"));
    auto* toolGroup = new QActionGroup(annotationMenu);
    for (const auto& [tool, text] : {std::pair{AnnotationNone, tr("선택 도구")}, std::pair{AnnotationHighlight, tr("하이라이트")},
                                     std::pair{AnnotationInk, tr("형광펜 · 잉크")}, std::pair{AnnotationFreeText, tr("자유 텍스트")},
                                     std::pair{AnnotationUnderline, tr("밑줄")}, std::pair{AnnotationStrikeOut, tr("취소선")},
                                     std::pair{AnnotationNote, tr("팝업 노트")}}) {
        auto* action = annotationMenu->addAction(text, this, [this, tool] {
            if (tool != AnnotationNone)
                setAnnotationToolBarVisible(true);
            setAnnotationTool(tool);
        });
        action->setCheckable(true);
        action->setChecked(m_annotationTool == tool);
        toolGroup->addAction(action);
    }
    annotationMenu->setEnabled(m_document != nullptr);

    menu.exec(globalPos);
}

void QPDFView::showThumbnailContextMenu(const QPoint& viewportPos)
{
    if (!m_thumbList)
        return;
    const int row = m_thumbList->indexAt(viewportPos).row();
    QMenu menu(this);
    menu.addAction(tr("이 쪽으로 이동"), this, [this, row] { goToPage(row); })->setEnabled(row >= 0);
    menu.addSeparator();
    menu.addAction(tr("패널 닫기"), this, [this] { setSidebarPosition(SidebarHidden); });
    menu.exec(m_thumbList->viewport()->mapToGlobal(viewportPos));
}

void QPDFView::showBookmarkContextMenu(const QPoint& viewportPos)
{
    if (!m_bookmarkTree)
        return;
    const QTreeWidgetItem* item = m_bookmarkTree->itemAt(viewportPos);
    const int page = item ? item->data(0, Qt::UserRole).toInt() : -1;
    QMenu menu(this);
    menu.addAction(tr("이 항목으로 이동"), this, [this, page] { goToPage(page); })->setEnabled(page >= 0);
    menu.addSeparator();
    menu.addAction(tr("모두 펼치기"), m_bookmarkTree, &QTreeWidget::expandAll);
    menu.addAction(tr("모두 접기"), m_bookmarkTree, &QTreeWidget::collapseAll);
    menu.exec(m_bookmarkTree->viewport()->mapToGlobal(viewportPos));
}

bool QPDFView::eventFilter(QObject* watched, QEvent* event)
{
    // 간결 보기에서는 세로 스크롤 막대가 생긴 뒤의 실제 본문 폭으로 한 번 더 맞춘다.
    if (event->type() == QEvent::Resize && m_scrollArea && watched == m_scrollArea->viewport()
        && m_zoomMode == FitWidth && property("hc.compactPreview").toBool()) {
        m_pageCache.clear();
        renderCurrentPage();
    }
    if(m_viewMode==ContinuousScroll && m_scrollArea && watched==m_scrollArea->viewport() && event->type()==QEvent::Wheel){
        wheelEvent(static_cast<QWheelEvent*>(event));return event->isAccepted();
    }
    if(watched==m_pageLabel && event->type()==QEvent::Paint && m_viewMode==ContinuousScroll && m_document){
        paintContinuousPages(static_cast<QPaintEvent*>(event)->rect());return true;
    }
    if (m_scrollArea && (watched == m_scrollArea || watched == m_pageLabel
        || watched == m_scrollArea->viewport() || watched == m_scrollArea->verticalScrollBar()
        || watched == m_scrollArea->horizontalScrollBar())
        && (event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride)
        && handleNavigationKey(static_cast<QKeyEvent*>(event))) return true;
    if ((watched == m_pageLabel || watched == (m_scrollArea ? m_scrollArea->viewport() : nullptr)) && m_scrollArea) {
        if (event->type() == QEvent::Leave) {
            updateHoverCursor(QPoint(-1, -1), Qt::NoButton);
            return QBaseView::eventFilter(watched, event);
        }

        auto* watchedWidget = qobject_cast<QWidget*>(watched);
        auto* mouseEvent = dynamic_cast<QMouseEvent*>(event);
        if (mouseEvent && watchedWidget) {
            const QPoint viewPos = watchedWidget->mapTo(this, mouseEvent->pos());
            const QPoint viewportPos = watchedWidget->mapTo(m_scrollArea->viewport(), mouseEvent->pos());
            switch (event->type()) {
                case QEvent::MouseButtonPress:
                    if (handleMousePress(viewPos, viewportPos, mouseEvent->button(), mouseEvent->modifiers()))
                        return true;
                    break;
                case QEvent::MouseMove:
                    if (handleMouseMove(viewPos, viewportPos, mouseEvent->buttons()))
                        return true;
                    break;
                case QEvent::MouseButtonRelease:
                    if (handleMouseRelease(viewPos, viewportPos, mouseEvent->button()))
                        return true;
                    break;
                default:
                    break;
            }
        }
    }
    return QBaseView::eventFilter(watched, event);
}

bool QPDFView::handleAnnotationMousePress(const QPoint& viewPos, const QPoint& viewportPos, Qt::MouseButton button)
{
    if (m_annotationTool == AnnotationNone || !m_document || button != Qt::LeftButton)
        return false;

    int pageIndex = -1;
    QPointF pdfPoint;
    if (!mapViewPointToPage(viewPos, &pageIndex, &pdfPoint))
        return false;

    m_annotationDragging = true;
    m_annotationAnchorPage = pageIndex;
    m_annotationAnchorViewportPos = viewportPos;
    m_annotationAnchorPdfPoint = pdfPoint;
    m_annotationInkPoints.clear();
    if (m_annotationTool == AnnotationInk)
        m_annotationInkPoints.append(pdfPoint);
    else if (m_textSelectionBand && m_annotationTool != AnnotationNote) {
        m_textSelectionBand->setGeometry(QRect(viewportPos, QSize(1, 1)));
        m_textSelectionBand->show();
    }

    updateHoverCursor(viewPos, Qt::LeftButton);
    return true;
}

bool QPDFView::handleAnnotationMouseMove(const QPoint& viewPos, const QPoint& viewportPos, Qt::MouseButtons buttons)
{
    if (m_annotationTool == AnnotationNone || !m_document)
        return false;

    if (!(buttons & Qt::LeftButton) || !m_annotationDragging) {
        updateHoverCursor(viewPos, buttons);
        return m_annotationTool != AnnotationNone;
    }

    if (m_annotationTool == AnnotationInk) {
        int pageIndex = -1;
        QPointF pdfPoint;
        if (mapViewPointToPage(viewPos, &pageIndex, &pdfPoint) && pageIndex == m_annotationAnchorPage)
            m_annotationInkPoints.append(pdfPoint);
    } else if (m_textSelectionBand && m_annotationTool != AnnotationNote) {
        m_textSelectionBand->setGeometry(QRect(m_annotationAnchorViewportPos, viewportPos).normalized());
    }

    updateHoverCursor(viewPos, buttons);
    return true;
}

bool QPDFView::handleAnnotationMouseRelease(const QPoint& viewPos, const QPoint& viewportPos, Qt::MouseButton button)
{
    if (m_annotationTool == AnnotationNone || !m_document || button != Qt::LeftButton || !m_annotationDragging)
        return false;

    const int pageIndex = m_annotationAnchorPage;
    m_annotationDragging = false;
    if (m_textSelectionBand)
        m_textSelectionBand->hide();

    if (pageIndex < 0)
        return false;

    if (m_annotationTool == AnnotationNote) {
        int releasePage = -1;
        QPointF pdfPoint;
        if (!mapViewPointToPage(viewPos, &releasePage, &pdfPoint) || releasePage != pageIndex)
            pdfPoint = m_annotationAnchorPdfPoint;
        updateHoverCursor(viewPos, Qt::NoButton);
        return addNoteAnnotationAt(pageIndex, pdfPoint);
    }

    if (m_annotationTool == AnnotationInk) {
        int releasePage = -1;
        QPointF pdfPoint;
        if (mapViewPointToPage(viewPos, &releasePage, &pdfPoint) && releasePage == pageIndex)
            m_annotationInkPoints.append(pdfPoint);
        updateHoverCursor(viewPos, Qt::NoButton);
        return commitAnnotationChange(m_annotationManager.addInkStroke(pageIndex,
                                                                       m_annotationInkPoints,
                                                                       m_annotationColor,
                                                                       m_annotationThickness));
    }

    PdfRect pdfRect;
    const QRect selectionRectInViewport = QRect(m_annotationAnchorViewportPos, viewportPos).normalized();
    if (selectionRectInViewport.width() >= 3 && selectionRectInViewport.height() >= 3) {
        qreal scaleRatio = 1.0;
        const QList<PageViewportInfo> pages = currentViewportPages(scaleRatio);
        for (const PageViewportInfo& pageInfo : pages) {
            if (pageInfo.pageIndex != pageIndex)
                continue;

            const QRectF pageRectInViewport(
                m_scrollArea->viewport()->mapFrom(this, pageInfo.rect.topLeft().toPoint()),
                pageInfo.rect.size());
            const QRectF intersected = pageRectInViewport.intersected(selectionRectInViewport);
            if (!intersected.isValid() || intersected.isEmpty())
                continue;

            const QRectF localRect = QRectF(intersected.topLeft() - pageRectInViewport.topLeft(), intersected.size());
            pdfRect = mapImageRectToPdfRect(localRect, pageIndex, scaleRatio);
            break;
        }
    }

    if (!pdfRect.isValid()) {
        if ((m_annotationTool == AnnotationHighlight
             || m_annotationTool == AnnotationUnderline
             || m_annotationTool == AnnotationStrikeOut)
            && m_selectedTextPage == pageIndex
            && m_selectedTextBounds.isValid()) {
            pdfRect = m_selectedTextBounds;
        } else if (m_annotationTool == AnnotationFreeText) {
            pdfRect = {m_annotationAnchorPdfPoint.x(),
                       m_annotationAnchorPdfPoint.x() + 180.0,
                       m_annotationAnchorPdfPoint.y() - 60.0,
                       m_annotationAnchorPdfPoint.y()};
        }
    }

    updateHoverCursor(viewPos, Qt::NoButton);
    if (!pdfRect.isValid())
        return false;

    if (m_annotationTool == AnnotationFreeText)
        return addFreeTextAnnotationFromRect(pageIndex, pdfRect);

    return addMarkupAnnotationFromRect(pageIndex, pdfRect);
}

bool QPDFView::handleMousePress(const QPoint& viewPos, const QPoint& viewportPos, Qt::MouseButton button, Qt::KeyboardModifiers /*modifiers*/)
{
    if (handleAnnotationMousePress(viewPos, viewportPos, button))
        return true;

    if (!m_document || button != Qt::LeftButton)
        return false;

    int pageIndex = -1;
    QPointF pdfPoint;
    if (!mapViewPointToPage(viewPos, &pageIndex, &pdfPoint))
        return false;

    m_mouseSelecting = true;
    m_dragSelectingText = false;
    m_selectionAnchorPage = pageIndex;
    m_selectionAnchorViewPos = viewPos;
    m_selectionAnchorViewportPos = viewportPos;
    updateHoverCursor(viewPos, Qt::LeftButton);
    if (m_textSelectionBand)
        m_textSelectionBand->hide();

    FPDF_PAGE page = FPDF_LoadPage(m_document, pageIndex);
    if (page) {
        m_formManager->handleMousePress(page, pdfPoint);
        FPDF_ClosePage(page);
    }
    return true;
}

bool QPDFView::handleMouseMove(const QPoint& viewPos, const QPoint& viewportPos, Qt::MouseButtons buttons)
{
    if (handleAnnotationMouseMove(viewPos, viewportPos, buttons))
        return true;

    if (!m_document)
        return false;

    if (!(buttons & Qt::LeftButton)) {
        updateHoverCursor(viewPos, buttons);
        return false;
    }

    if (m_mouseSelecting && !m_dragSelectingText) {
        if ((viewportPos - m_selectionAnchorViewportPos).manhattanLength() >= QApplication::startDragDistance()) {
            m_dragSelectingText = true;
            if (m_textSelectionBand)
                m_textSelectionBand->show();
            updateHoverCursor(viewPos, buttons);
        }
    }

    if (m_dragSelectingText && m_textSelectionBand) {
        m_textSelectionBand->setGeometry(QRect(m_selectionAnchorViewportPos, viewportPos).normalized());
        updateHoverCursor(viewPos, buttons);
        return true;
    }

    int pageIndex = -1;
    QPointF pdfPoint;
    if (mapViewPointToPage(viewPos, &pageIndex, &pdfPoint)) {
        FPDF_PAGE page = FPDF_LoadPage(m_document, pageIndex);
        if (page) {
            m_formManager->handleMouseMove(page, pdfPoint);
            FPDF_ClosePage(page);
        }
    }
    return m_mouseSelecting;
}

bool QPDFView::handleMouseRelease(const QPoint& viewPos, const QPoint& viewportPos, Qt::MouseButton button)
{
    if (handleAnnotationMouseRelease(viewPos, viewportPos, button))
        return true;

    if (!m_document || button != Qt::LeftButton || !m_mouseSelecting)
        return false;

    const bool dragSelection = m_dragSelectingText;
    m_mouseSelecting = false;
    m_dragSelectingText = false;

    if (dragSelection && m_textSelectionBand) {
        const QRect selectionRectInViewport = m_textSelectionBand->geometry().normalized();
        m_textSelectionBand->hide();

        qreal scaleRatio = 1.0;
        const QList<PageViewportInfo> pages = currentViewportPages(scaleRatio);
        for (const PageViewportInfo& pageInfo : pages) {
            const QRectF pageRectInViewport(
                m_scrollArea->viewport()->mapFrom(this, pageInfo.rect.topLeft().toPoint()),
                pageInfo.rect.size());
            const QRectF intersected = pageRectInViewport.intersected(selectionRectInViewport);
            if (!intersected.isValid() || intersected.isEmpty())
                continue;

            const QRectF localRect = QRectF(intersected.topLeft() - pageRectInViewport.topLeft(), intersected.size());
            const PdfRect pdfRect = mapImageRectToPdfRect(localRect, pageInfo.pageIndex, scaleRatio);
            if (!pdfRect.isValid())
                continue;

            FPDF_PAGE page = FPDF_LoadPage(m_document, pageInfo.pageIndex);
            if (!page)
                continue;

            FPDF_TEXTPAGE textPage = FPDFText_LoadPage(page);
            if (!textPage) {
                FPDF_ClosePage(page);
                continue;
            }

            const int textLength = FPDFText_GetBoundedText(textPage,
                                                           pdfRect.left,
                                                           pdfRect.top,
                                                           pdfRect.right,
                                                           pdfRect.bottom,
                                                           nullptr,
                                                           0);
            if (textLength > 0) {
                QVector<unsigned short> buffer(textLength + 1, 0);
                FPDFText_GetBoundedText(textPage,
                                        pdfRect.left,
                                        pdfRect.top,
                                        pdfRect.right,
                                        pdfRect.bottom,
                                        buffer.data(),
                                        static_cast<int>(buffer.size()));
                m_selectedText = QString::fromUtf16(buffer.constData()).trimmed();
                m_selectedTextPage = pageInfo.pageIndex;
                m_selectedTextBounds = pdfRect;
                m_selectedImage = {};
                FPDFText_ClosePage(textPage);
                FPDF_ClosePage(page);
                m_pageCache.clear();
                renderCurrentPage();
                updateCopyAvailability();
                updateHoverCursor(viewPos, Qt::NoButton);
                return true;
            }

            FPDFText_ClosePage(textPage);
            FPDF_ClosePage(page);
        }

        clearSelectionState();
        m_pageCache.clear();
        renderCurrentPage();
        updateCopyAvailability();
        updateHoverCursor(viewPos, Qt::NoButton);
        return true;
    }

    if (selectImageAtViewPoint(viewPos)) {
        m_pageCache.clear();
        renderCurrentPage();
        updateCopyAvailability();
        updateHoverCursor(viewPos, Qt::NoButton);
        return true;
    }

    int pageIndex = -1;
    QPointF pdfPoint;
    if (mapViewPointToPage(viewPos, &pageIndex, &pdfPoint)) {
        FPDF_PAGE page = FPDF_LoadPage(m_document, pageIndex);
        if (page) {
            m_formManager->handleMouseRelease(page, pdfPoint);
            FPDF_ClosePage(page);
        }
    }

    clearSelectionState();
    m_pageCache.clear();
    renderCurrentPage();
    updateCopyAvailability();
    updateHoverCursor(viewPos, Qt::NoButton);
    return true;
}

void QPDFView::mousePressEvent(QMouseEvent* event)
{
    if (!handleMousePress(event->pos(), m_scrollArea ? m_scrollArea->viewport()->mapFrom(this, event->pos()) : event->pos(),
                          event->button(), event->modifiers()))
        QBaseView::mousePressEvent(event);
}

void QPDFView::mouseReleaseEvent(QMouseEvent* event)
{
    if (!handleMouseRelease(event->pos(), m_scrollArea ? m_scrollArea->viewport()->mapFrom(this, event->pos()) : event->pos(),
                            event->button()))
        QBaseView::mouseReleaseEvent(event);
}

void QPDFView::mouseMoveEvent(QMouseEvent* event)
{
    if (!handleMouseMove(event->pos(), m_scrollArea ? m_scrollArea->viewport()->mapFrom(this, event->pos()) : event->pos(),
                         event->buttons()))
        QBaseView::mouseMoveEvent(event);
}

void QPDFView::keyPressEvent(QKeyEvent* event)
{
    if (event->matches(QKeySequence::Copy)) {
        if (copySelection()) {
            event->accept();
            return;
        }
    }
    if (event->matches(QKeySequence::SelectAll) && SelectAllText()) {
        event->accept();
        return;
    }

    if (m_document && m_formManager->handle()) {
        FPDF_PAGE page = FPDF_LoadPage(m_document, m_currentPage);
        if (page) {
            const bool handled = !event->text().isEmpty()
                ? m_formManager->handleChar(page, event->text().at(0))
                : m_formManager->handleKeyDown(page, event->key(), event->modifiers());
            FPDF_ClosePage(page);
            if (handled) { renderCurrentPage(); event->accept(); return; }
        }
    }

    if (handleNavigationKey(event)) return;
    QBaseView::keyPressEvent(event);
}

bool QPDFView::handleNavigationKey(QKeyEvent* event)
{
    const auto modifiers=event->modifiers() & ~Qt::KeypadModifier;
    if (!m_document || (modifiers != Qt::NoModifier
        && !(modifiers == Qt::ControlModifier
            && (event->key() == Qt::Key_Home || event->key() == Qt::Key_End)))) return false;
    switch (event->key()) {
        case Qt::Key_PageDown: case Qt::Key_PageUp: case Qt::Key_Home: case Qt::Key_End:
        case Qt::Key_Up: case Qt::Key_Down: case Qt::Key_Left: case Qt::Key_Right: break;
        default: return false;
    }
    event->accept();
    if (event->type() == QEvent::ShortcutOverride) return true;
    switch (event->key()) {
        case Qt::Key_PageDown: nextPage(); break;
        case Qt::Key_PageUp:   previousPage(); break;
        case Qt::Key_Home:     goToPage(0); break;
        case Qt::Key_End:      goToPage(m_pageCount - 1); break;
        case Qt::Key_Up: if(m_viewMode==ContinuousScroll){setContinuousOffset(continuousTop_-24);continuousScrollChanged();}else m_scrollArea->verticalScrollBar()->triggerAction(QAbstractSlider::SliderSingleStepSub); break;
        case Qt::Key_Down: if(m_viewMode==ContinuousScroll){setContinuousOffset(continuousTop_+24);continuousScrollChanged();}else m_scrollArea->verticalScrollBar()->triggerAction(QAbstractSlider::SliderSingleStepAdd); break;
        case Qt::Key_Left: m_scrollArea->horizontalScrollBar()->triggerAction(QAbstractSlider::SliderSingleStepSub); break;
        case Qt::Key_Right: m_scrollArea->horizontalScrollBar()->triggerAction(QAbstractSlider::SliderSingleStepAdd); break;
    }
    return true;
}


void QPDFView::renderCurrentPage()
{
    cancelPageRender();
    if(renderPending_)return;renderPending_=true;
    // PDFium handles remain on their owner thread. Coalesce resize/navigation
    // requests instead of sharing non-thread-safe handles with worker threads.
    QTimer::singleShot(0,this,[this]{renderPending_=false;renderCurrentPageNow();});
}

QImage QPDFView::requestPageImage(int page,qreal scale)
{
    if(auto* image=m_pageCache.object(page))return *image;
    if(renderFailed_.contains(page))return {};
    if(!(renderTask_ && renderTask_->index==page)){
        bool queued=false;for(const auto& item:renderQueue_)queued|=item.first==page;
        if(!queued && renderQueue_.size()<8)renderQueue_.append({page,scale});
    }
    if(!renderTickPending_){renderTickPending_=true;QTimer::singleShot(0,this,&QPDFView::continuePageRender);}
    return {};
}
void QPDFView::cancelPageRender()
{
    renderTask_.reset();renderQueue_.clear();renderFailed_.clear();
}
void QPDFView::continuePageRender()
{
    renderTickPending_=false;
    if(!m_document)return;
    if(!renderTask_){
        if(renderQueue_.isEmpty())return;
        const auto next=renderQueue_.takeFirst();auto task=std::make_shared<PdfRenderTask>();task->index=next.first;task->scale=next.second;
        if (pdfBacking_ && !renderHasEdits_) {
            task->backing = pdfBacking_;
            task->document = FPDF_LoadDocument(task->backing->fileName().toUtf8().constData(), nullptr);
        } else {
            if(renderSnapshot_.isEmpty())renderSnapshot_=renderHasEdits_?SerializeContent():m_fileData;
            task->bytes=renderSnapshot_;
            task->document=FPDF_LoadMemDocument64(task->bytes.constData(),task->bytes.size(),nullptr);
        }
        if(task->document)task->page=FPDF_LoadPage(task->document,task->index);
        if(task->page){
            const double w=FPDF_GetPageWidth(task->page)*task->scale,h=FPDF_GetPageHeight(task->page)*task->scale;
            if(qIsFinite(w)&&qIsFinite(h)&&w>0&&h>0&&w<=16384&&h<=16384&&w*h<=16*1024*1024){
                task->image=QImage(qMax(1,int(w)),qMax(1,int(h)),QImage::Format_ARGB32);task->image.fill(Qt::white);
                if(!task->image.isNull())task->bitmap=FPDFBitmap_CreateEx(task->image.width(),task->image.height(),FPDFBitmap_BGRA,task->image.bits(),int(task->image.bytesPerLine()));
                if(task->bitmap){task->budget.start();task->status=FPDF_RenderPageBitmap_Start(task->bitmap,task->page,0,0,task->image.width(),task->image.height(),0,FPDF_ANNOT|FPDF_PRINTING,&task->pause);}
            }
        }
        renderTask_=std::move(task);
    }else if(renderTask_->status==FPDF_RENDER_TOBECONTINUED){
        renderTask_->budget.restart();renderTask_->status=FPDF_RenderPage_Continue(renderTask_->page,&renderTask_->pause);
    }
    if(renderTask_->status!=FPDF_RENDER_TOBECONTINUED){
        const int page=renderTask_->index;
        if(renderTask_->status==FPDF_RENDER_DONE){
            auto image=decoratePageImage(renderTask_->image,page,renderTask_->scale);
            m_pageCache.insert(page,new QImage(image),qMax(1,int(image.sizeInBytes()/1024)));
        }else renderFailed_.insert(page);
        renderTask_.reset();renderCurrentPageNow();m_pageLabel->update();emit viewStateChanged();
    }
    if((renderTask_ || !renderQueue_.isEmpty()) && !renderTickPending_){renderTickPending_=true;QTimer::singleShot(0,this,&QPDFView::continuePageRender);}
}
