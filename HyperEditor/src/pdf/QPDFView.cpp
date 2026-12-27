#include "pdf/QPDFView.h"
#include "UniqueLibs/document/imagePerformance.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"

#include "core/AppSettings.h"
#include "core/ThemeManager.h"
#include "core/ToolbarIcons.h"
#include "utils/FileLoadHelper.h"

#include <fmstyle/StyleProps.h>
#include <fmstyle/ThemeManager.h>

#include <fpdfview.h>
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
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <utility>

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

    // 이보다 작은 쪽은 통째로, 큰 쪽은 격자로 나눠 보이는 조각만 그린다.
    constexpr qint64 WholePagePixels = 4ll * 1024 * 1024;
    constexpr int TileSide = 512;
    // 한 번에 그리는 비트맵의 상한.
    constexpr qint64 JobPixels = 16ll * 1024 * 1024;
    // 문서 하나가 붙드는 조각의 상한(KiB). 보이지 않는 문서는 적게 남긴다.
    constexpr qsizetype TileCacheKiB = 128 * 1024, HiddenCacheKiB = 24 * 1024;
    // 이만큼 쉬면 열어 둔 쪽과 그 안의 풀린 이미지를 놓는다.
    constexpr int IdleReleaseMs = 10000;
    // 첫 쪽이 나온 뒤 이만큼 머물러야 나머지를 준비한다. 파일을 빠르게 넘길 때 앞 문서의 일이 다음 문서를 막지 않게 한다.
    constexpr int SettleMs = 80;
    constexpr int HoverRetryMs = 30;
    constexpr qreal PageGap = 24.0;
    // 인쇄는 이 해상도까지 그린다. 그 위로는 비트맵만 커지고 차이가 보이지 않는다.
    constexpr double PrintDpi = 600.0;

    qint64 area(const QSize& Size) { return qint64(Size.width()) * Size.height(); }
    QSize turned(const QSize& Size, int Rotation) { return Rotation % 180 ? Size.transposed() : Size; }
    // 크기가 Size 인 그림을 시계 방향으로 돌렸을 때 Rect 가 가는 자리.
    QRect turned(const QRect& Rect, const QSize& Size, int Rotation)
    {
        switch (Rotation) {
            case 90:  return {Size.height() - Rect.y() - Rect.height(), Rect.x(), Rect.height(), Rect.width()};
            case 180: return {Size.width() - Rect.x() - Rect.width(), Size.height() - Rect.y() - Rect.height(), Rect.width(), Rect.height()};
            case 270: return {Rect.y(), Size.width() - Rect.x() - Rect.width(), Rect.height(), Rect.width()};
            default:  return Rect;
        }
    }
    // Shown(돌린 좌표)에 걸치는 조각들. 돌리기 전 좌표로 돌려준다.
    QList<QRect> tilesUnder(const QRect& Shown, const QSize& Pixels, int Rotation)
    {
        const QRect Page(QPoint(), Pixels);
        const QRect Wanted = turned(Shown, turned(Pixels, Rotation), (360 - Rotation) % 360) & Page;
        if (Wanted.isEmpty()) return {};
        if (area(Pixels) <= WholePagePixels) return {Page};
        QList<QRect> Tiles;
        for (int Y = Wanted.top() / TileSide; Y <= Wanted.bottom() / TileSide; ++Y)
            for (int X = Wanted.left() / TileSide; X <= Wanted.right() / TileSide; ++X)
                Tiles.append(QRect(X * TileSide, Y * TileSide, TileSide, TileSide) & Page);
        return Tiles;
    }
    qint64 kib(const QRect& Tile) { return 1 + area(Tile.size()) * 4 / 1024; }

    // Marks the pages on screen with an accent frame on the selection colour. It follows the
    // view's current page rather than the list selection, which a click can clear.
    class ThumbnailDelegate final : public QStyledItemDelegate
    {
    public:
        ThumbnailDelegate(std::function<bool(int)> OnScreen, const QCache<int, QPixmap>& Thumbnails, std::function<void()> Missing, QObject* Parent)
            : QStyledItemDelegate(Parent), onScreen_(std::move(OnScreen)), thumbnails_(Thumbnails), missing_(std::move(Missing)) {}

        QSize sizeHint(const QStyleOptionViewItem& Option, const QModelIndex&) const override
        {
            return {0, ThumbnailSize.height() + LabelGap + Option.fontMetrics.height() + 2 * PadY};
        }

        void paint(QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
        {
            using fm::style::Token;
            const bool Current = onScreen_(Index.row());
            const auto& Colors = fm::style::themeColorsFor(Option.widget);
            Painter->save();
            if (Current) {
                // 쪽을 감싸는 카드. 고른 항목이 아니라 화면에 보이는 쪽이라 연한 강조색을 쓴다.
                const auto* Shown = thumbnails_.object(Index.row());
                const int Side = Shown && !Shown->isNull() ? Shown->deviceIndependentSize().scaled(ThumbnailSize, Qt::KeepAspectRatio).toSize().width() : ThumbnailSize.height() * 7 / 10;
                const int Width = qMin(Option.rect.width() - 8, Side + 2 * CardX);
                Painter->setRenderHint(QPainter::Antialiasing);
                Painter->setPen(QPen(Colors[Token::Accent], 1));
                Painter->setBrush(Colors[Token::AccentSoft]);
                Painter->drawRoundedRect(QRectF(Option.rect.center().x() - Width / 2, Option.rect.top() + 2, Width, Option.rect.height() - 4).adjusted(.5, .5, -.5, -.5), 5, 5);
            }

            const QRect Content = Option.rect.adjusted(PadX, PadY, -PadX, -PadY);
            const int LabelHeight = Option.fontMetrics.height();
            QRect LabelRect(Content.left(), Content.top() + (Content.height() - LabelHeight) / 2,
                            Content.width(), LabelHeight);
            const auto* Thumbnail = thumbnails_.object(Index.row());
            if (!Thumbnail) missing_();
            if (Thumbnail && !Thumbnail->isNull() && Content.width() > 0) {
                const QSizeF Bounds(qMin(Content.width(), ThumbnailSize.width()), ThumbnailSize.height());
                const QSize Size = Thumbnail->deviceIndependentSize().scaled(Bounds, Qt::KeepAspectRatio)
                    .toSize().expandedTo(QSize(1, 1));
                const QRect Page(Content.left() + (Content.width() - Size.width()) / 2,
                                 Content.top() + (Content.height() - Size.height() - LabelGap - LabelHeight) / 2,
                                 Size.width(), Size.height());
                Painter->setRenderHint(QPainter::SmoothPixmapTransform);
                Painter->drawPixmap(Page, *Thumbnail, Thumbnail->rect());
                Painter->setRenderHint(QPainter::Antialiasing, false);
                Painter->setPen(Colors[Token::Line]);
                Painter->setBrush(Qt::NoBrush);
                Painter->drawRect(Page.adjusted(-1, -1, 0, 0));
                LabelRect.moveTop(Page.bottom() + 1 + LabelGap);
            }

            auto Font = Option.font;
            if (Current) Font.setBold(true);
            Painter->setFont(Font);
            Painter->setPen(Colors[Current ? Token::Fg : Token::Fg2]);
            Painter->drawText(LabelRect, Qt::AlignCenter, Index.data(Qt::DisplayRole).toString());
            Painter->restore();
        }

    private:
        static constexpr int PadX = 8, PadY = 6, LabelGap = 4, CardX = 12;
        const std::function<bool(int)> onScreen_;
        const QCache<int, QPixmap>& thumbnails_;
        const std::function<void()> missing_;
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
    m_sidebarTabs->setObjectName(QStringLiteral("pdfSidebar"));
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
        const qreal top=bar->maximum()>0?double(bar->value())/bar->maximum()*qMax(0.,continuousHeight_-m_scrollArea->viewport()->height()):0;
        forward_=top>=continuousTop_;continuousTop_=top;
        continuousScrollChanged();
    });
    for (auto* Bar : {m_scrollArea->verticalScrollBar(), m_scrollArea->horizontalScrollBar()})
        connect(Bar, &QScrollBar::valueChanged, this, &QPDFView::requestSchedule);

    // 사이드바 탭 (썸네일 + 목차)
    // List mode gives each page a full row for centring, hit testing and keyboard navigation.
    m_thumbList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_thumbList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_thumbList->setUniformItemSizes(true);
    m_thumbList->setObjectName(QStringLiteral("pdfThumbnails"));
    m_thumbList->setItemDelegate(new ThumbnailDelegate([this](int Page) { return Page >= m_currentPage && Page <= LastVisiblePage(); }, thumbnails_, [this] { requestSchedule(); }, m_thumbList));
    m_thumbList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_thumbList, &QWidget::customContextMenuRequested, this, &QPDFView::showThumbnailContextMenu);
    m_bookmarkTree->setHeaderHidden(true);
    m_bookmarkTree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_bookmarkTree, &QWidget::customContextMenuRequested, this, &QPDFView::showBookmarkContextMenu);
    m_bookmarkTree->installEventFilter(this);
    m_sidebarTabs->addTab(m_thumbList, tr("썸네일"));
    m_sidebarTabs->addTab(m_bookmarkTree, tr("목차"));
    // 목록은 틀 없이 옆 칸을 채우고, 탭은 왼쪽을 조금 띄운다. 패널 안의 보기는 활성 창이 아니어서 탭의 강조선을 직접 켠다.
    m_sidebarTabs->setDocumentMode(true);
    auto* Inset = new QWidget(m_sidebarTabs);
    Inset->setFixedSize(8, 1);
    m_sidebarTabs->setCornerWidget(Inset, Qt::TopLeftCorner);
    fm::style::setPaneActive(m_sidebarTabs->tabBar(), true);
    m_thumbList->setFrameShape(QFrame::NoFrame);
    m_bookmarkTree->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_splitter->setHandleWidth(1);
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
    settleTimer_ = new QTimer(this);
    settleTimer_->setSingleShot(true);
    settleTimer_->setInterval(SettleMs);
    connect(settleTimer_, &QTimer::timeout, this, &QPDFView::settle);
    idleTimer_ = new QTimer(this);
    idleTimer_->setSingleShot(true);
    idleTimer_->setInterval(IdleReleaseMs);
    connect(idleTimer_, &QTimer::timeout, this, [this] {
        if (session_) session_->ReleasePages();
        if (PdfiumLock Hold(PdfiumLock::Try); Hold) closeTextPage();
    });

    m_splitter->addWidget(m_sidebarTabs);
    m_splitter->addWidget(m_scrollArea);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    // 이 보기는 제 바탕을 칠하지 않는다(WA_OpaquePaintEvent). 나누는 막대 둘레는 여기서 칠한다.
    m_splitter->setAutoFillBackground(true);
    // 크기 힌트가 최대 너비보다 커서, 그대로 두면 쪽 목록 옆에 빈 띠가 남는다.
    m_splitter->setSizes({m_sidebarTabs->maximumWidth(), 4 * m_sidebarTabs->maximumWidth()});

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

    // 대상은 떼지 않는다. 새 문서를 열 때도 여기를 지나므로 떼면 찾은 곳으로 스크롤하지 못한다.
    for (auto* Animation : {m_horizontalScrollAnimation, m_verticalScrollAnimation})
        if (Animation) Animation->stop();
    for (auto* Timer : {settleTimer_, idleTimer_})
        if (Timer) Timer->stop();
    hoverRetry_.reset();
    // 하던 그리기와 찾기는 여기서 끝난다. 작업 스레드는 제 문서를 스스로 닫으므로 기다리지 않는다.
    session_.reset();
    tiles_.clear(); revisions_.clear(); renderFailed_.clear();
    layoutScale_ = 0; visiblePending_ = false; forward_ = true;
    sourceStale_ = settled_ = firstPainted_ = false;
    searching_ = false; pendingSteps_.clear();
    clearSearchHighlights();
    clearSelectionState();
    m_formManager->closeForm();
    m_annotationManager.setDocument(nullptr);
    if (m_document) { PdfiumLock Hold; closeTextPage(); FPDF_CloseDocument(m_document); m_document = nullptr; }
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
    m_annotationTool = AnnotationNone;
    m_annotationDragging = false;
    m_annotationAnchorPage = -1;
    m_annotationInkPoints.clear();
    m_filePath.clear();
    if (m_pageLabel)    m_pageLabel->update();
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
    // 쪽 그림은 테마와 무관하다. 바탕과 표시만 다시 칠한다.
    m_pageLabel->update();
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
    if (page != m_currentPage) forward_ = page > m_currentPage;
    m_currentPage = page;
    if(m_viewMode==ContinuousScroll && page<continuousPages_.size()){
        renderFailed_.clear();setContinuousOffset(continuousPages_[page].top());requestSchedule();
        emit pageChanged(page+1,m_pageCount);emit viewStateChanged();return;
    }
    relayout();
    emit pageChanged(m_currentPage + 1, m_pageCount);
    emit viewStateChanged();
}
void QPDFView::nextPage()     { showPage(m_currentPage + (m_viewMode == TwoPageSpread ? 2 : 1), false); }
void QPDFView::previousPage() { showPage(m_currentPage - (m_viewMode == TwoPageSpread ? 2 : 1), false); }

void QPDFView::setZoomMode(ZoomMode mode)
{
    m_zoomMode = mode;
    relayout();
    emit viewStateChanged();
}

void QPDFView::setZoomLevel(qreal pct)
{
    // Product zoom range is 10–800 %; menus, popups and the wheel all pass through here.
    m_zoomLevel = qBound(10.0, pct, 800.0);
    m_zoomMode = CustomZoom;
    relayout();
    emit viewStateChanged();
}
QPDFView::ZoomMode QPDFView::zoomMode() const { return m_zoomMode; }
qreal QPDFView::zoomLevel() const          { return m_zoomLevel; }

void QPDFView::setSidebarPosition(SidebarPos pos)
{
    m_sidebarPos = pos;
    if (pos != SidebarHidden)
        m_splitter->insertWidget(pos == SidebarLeft ? 0 : 1, m_sidebarTabs);
    m_sidebarTabs->setVisible(fullscreen_ ? fullscreenSidebar_ : pos != SidebarHidden);
    // The toolbar '패널' toggle and the 보기 menu follow this state.
    emit viewStateChanged();
}
QPDFView::SidebarPos QPDFView::sidebarPosition() const { return m_sidebarPos; }

void QPDFView::SetFullscreen(bool Enabled)
{
    if (fullscreen_ == Enabled) return;
    fullscreen_ = Enabled;
    fullscreenSidebar_ = false;
    m_sidebarTabs->setVisible(!Enabled && m_sidebarPos != SidebarHidden);
}
void QPDFView::ShowFullscreenSidebar(bool Shown)
{
    if (!fullscreen_ || fullscreenSidebar_ == Shown) return;
    fullscreenSidebar_ = Shown;
    m_sidebarTabs->setVisible(Shown);
    if (Shown) syncThumbnailSelection(m_currentPage);
    else setFocus(Qt::OtherFocusReason);
    emit viewStateChanged();
}
int QPDFView::LastVisiblePage() const
{
    return m_viewMode == TwoPageSpread ? qMin(m_currentPage + 1, qMax(m_pageCount - 1, m_currentPage)) : m_currentPage;
}

void QPDFView::setViewMode(ViewMode mode)
{
    if (m_viewMode == mode)
        return;

    m_viewMode = mode;
    if (m_viewMode == TwoPageSpread && (m_currentPage % 2) != 0)
        --m_currentPage;

    relayout();
    emit pageChanged(m_currentPage + 1, m_pageCount);
    emit viewStateChanged();
}
QPDFView::ViewMode QPDFView::viewMode() const { return m_viewMode; }

void QPDFView::setSpreadReadingDirection(SpreadReadingDirection direction)
{
    if (m_spreadReadingDirection == direction)
        return;

    m_spreadReadingDirection = direction;
    relayout();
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
    thumbnails_.clear();
    m_thumbList->viewport()->update();
    relayout();
    emit viewStateChanged();
}

int QPDFView::viewRotation() const
{
    return m_viewRotation;
}

void QPDFView::RotateCurrentPage(RotationAngle Angle)
{
    if (!m_document) return;
    {
        PdfiumLock Hold; closeTextPage();
        auto Page=FPDF_LoadPage(m_document,m_currentPage); if (!Page) return;
        FPDFPage_SetRotation(Page,(int(Angle)/90)%4); FPDF_ClosePage(Page);
    }
    invalidatePage(m_currentPage, true);
    setModifiedState(true); relayout(); emit viewStateChanged();
}

QPDFView::RotationAngle QPDFView::currentPageRotation() const
{
    const int Rotation = PageRotation(m_currentPage);
    return Rotation > 0 ? static_cast<RotationAngle>((Rotation % 4) * 90) : Rotate0;
}

void QPDFView::setModifiedState(bool modified)
{
    if(modified){renderSnapshot_.clear();renderHasEdits_=true;sourceStale_=true;}
    matchesValid_ = false;
    cachedMatches_.clear();
    if (searching_) startSearch();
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

bool QPDFView::commitAnnotationChange(bool success, int page)
{
    if (!success)
        return false;

    clearSelectionState();
    m_annotationDragging = false;
    m_annotationAnchorPage = -1;
    m_annotationInkPoints.clear();
    if (m_textSelectionBand)
        m_textSelectionBand->hide();
    invalidatePage(page, false);
    setModifiedState(true);
    renderCurrentPage();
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
                                                                    m_annotationThickness), pageIndex);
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
                                                                  m_annotationColor), pageIndex);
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
                                                                  m_annotationColor), pageIndex);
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
// 찾은 곳과 선택은 쪽 그림에 굽지 않고 그 위에 그린다. 표시가 바뀌어도 쪽을 다시 그리지 않는다.
// painter 의 원점은 쪽의 왼쪽 위이고 scale 은 그 좌표계의 배율이다.
void QPDFView::paintMarks(QPainter& painter, int pageIndex, qreal scale) const
{
    painter.setRenderHint(QPainter::Antialiasing);

    for (const SearchResult& result : m_searchHighlights) {
        if (result.pageIndex != pageIndex)
            continue;

        const QColor fillColor = result.startIndex == m_searchMatchStart
            ? ThemeManager::instance().color(QStringLiteral("pdf.searchCurrent"))
            : ThemeManager::instance().color(QStringLiteral("pdf.searchHighlight"));
        QColor borderColor = fillColor;
        borderColor.setAlpha(qMin(255, qMax(160, fillColor.alpha() + 90)));
        painter.setPen(QPen(borderColor, 2));
        painter.setBrush(fillColor);
        for (const PdfRect& rect : result.rects)
            painter.drawRect(mapPdfRectToImageRect(rect, pageIndex, scale));
    }

    if (m_selectedTextPage == pageIndex && m_selectedTextBounds.isValid()) {
        QColor textSelection = ThemeManager::instance().color(QStringLiteral("pdf.textSelection"));
        QColor textSelectionBorder = textSelection;
        textSelectionBorder.setAlpha(qMin(255, qMax(180, textSelection.alpha() + 120)));
        painter.setPen(QPen(textSelectionBorder, 2));
        painter.setBrush(textSelection);
        painter.drawRect(mapPdfRectToImageRect(m_selectedTextBounds, pageIndex, scale));
    }

    if (m_selectedImage.pageIndex == pageIndex && m_selectedImage.bounds.isValid()) {
        painter.setPen(QPen(ThemeManager::instance().color(QStringLiteral("pdf.imageSelection")), 3));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(mapPdfRectToImageRect(m_selectedImage.bounds, pageIndex, scale));
    }
}

QSizeF QPDFView::pageSize(int pageIndex) const
{
    if (!m_document || pageIndex < 0 || pageIndex >= m_pageCount)
        return {};

    const auto Cached = pageSizes_.constFind(pageIndex);
    if (Cached != pageSizes_.cend()) return Cached.value();

    FS_SIZEF Size{};
    PdfiumLock Hold;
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

    // Clockwise view rotation, matching how PDFRenderSession turns the rendered tiles.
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
    scaleRatio = 1.0;
    if (!m_document || !m_pageLabel || !m_scrollArea || layoutScale_ <= 0.0)
        return pages;

    scaleRatio = layoutScale_;
    pages = pagesIn(visibleArea());
    for (PageViewportInfo& page : pages)
        page.rect.moveTopLeft(m_pageLabel->mapTo(this, page.rect.topLeft().toPoint()));
    return pages;
}

qreal QPDFView::renderDpr() const { return m_pageLabel->devicePixelRatioF(); }

QSize QPDFView::pagePixels(int page, qreal scale) const
{
    const QSizeF size = pageSize(page) * scale * renderDpr();
    if (!qIsFinite(size.width()) || !qIsFinite(size.height()) || size.width() <= 0.0 || size.height() <= 0.0
        || size.width() > INT_MAX / 2 || size.height() > INT_MAX / 2)
        return {};
    // 맞춤 배율로 되돌린 크기가 반올림 오차로 한 픽셀 줄지 않게 한다.
    return {qMax(1, static_cast<int>(size.width() + 0.001)), qMax(1, static_cast<int>(size.height() + 0.001))};
}

QList<QPDFView::PageViewportInfo> QPDFView::placePages(int firstPage, qreal scale, QSizeF* canvas) const
{
    const qreal dpr = renderDpr();
    const auto extent = [&](int page) {
        return page < 0 ? QSizeF(0.0, 0.0) : QSizeF(turned(pagePixels(page, scale), m_viewRotation)) / dpr;
    };
    if (m_viewMode != TwoPageSpread) {
        const QSizeF size = extent(firstPage);
        if (canvas) *canvas = size;
        return size.isEmpty() ? QList<PageViewportInfo>{} : QList<PageViewportInfo>{{firstPage, QRectF(QPointF(), size)}};
    }

    const auto [leftPage, rightPage] = spreadPagePair(firstPage);
    const QSizeF left = extent(leftPage), right = extent(rightPage);
    const qreal height = qMax(left.height(), right.height());
    if (canvas) *canvas = QSizeF(left.width() + (rightPage >= 0 ? PageGap + right.width() : 0.0), height);
    QList<PageViewportInfo> pages;
    if (!left.isEmpty())
        pages.append({leftPage, QRectF(QPointF(0.0, (height - left.height()) / 2.0), left)});
    if (!right.isEmpty())
        pages.append({rightPage, QRectF(QPointF(left.width() + PageGap, (height - right.height()) / 2.0), right)});
    return pages;
}

QList<QPDFView::PageViewportInfo> QPDFView::pagesIn(const QRectF& area) const
{
    if (m_viewMode != ContinuousScroll)
        return placePages(m_currentPage, layoutScale_);
    QList<PageViewportInfo> pages;
    const qreal shift = m_scrollArea->verticalScrollBar()->value() - continuousTop_;
    auto at = std::lower_bound(continuousPages_.cbegin(), continuousPages_.cend(), area.top() - shift,
        [](const QRectF& rect, qreal top) { return rect.bottom() < top; });
    for (; at != continuousPages_.cend() && at->top() + shift <= area.bottom(); ++at)
        pages.append({int(at - continuousPages_.cbegin()), at->translated(0, shift)});
    return pages;
}

QRectF QPDFView::visibleArea() const
{
    const QRect view(m_pageLabel->mapFrom(m_scrollArea->viewport(), QPoint()), m_scrollArea->viewport()->size());
    return QRectF(view & m_pageLabel->rect());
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
        if(page!=m_currentPage){m_currentPage=page;emit pageChanged(page+1,m_pageCount);}
    }
    requestSchedule();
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
        continuousScale_=scale;continuousRotation_=m_viewRotation;continuousPages_.clear();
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
    continuousScrolling_=true;
    m_pageLabel->resize(qBound(1,qCeil(continuousWidth_),QWIDGETSIZE_MAX),qMax(1,int(qMin(qreal(QWIDGETSIZE_MAX),continuousHeight_))));
    setContinuousOffset(continuousTop_);continuousScrolling_=false;
    m_pageLabel->update();
}
void QPDFView::paintPages(const QRect& region)
{
    QPainter painter(m_pageLabel);
    if (m_viewMode != SinglePage)
        painter.fillRect(region, ThemeManager::instance().color(QStringLiteral("pdf.pageGap")));
    if (layoutScale_ <= 0.0)
        return;

    // 배율이 정수가 아닌 화면에서도 조각이 픽셀에 딱 맞도록 장치 좌표에서 자리를 정한다.
    const QTransform toDevice = painter.deviceTransform(), toLogical = toDevice.inverted();
    bool missing = false;
    for (const PageViewportInfo& page : pagesIn(region)) {
        const QSize pixels = pagePixels(page.pageIndex, layoutScale_);
        if (pixels.isEmpty() || !page.rect.intersects(region))
            continue;
        const QPoint origin = toDevice.map(page.rect.topLeft()).toPoint();
        const QRect display(QPoint(), turned(pixels, m_viewRotation));
        const auto logical = [&](const QRect& rect) { return toLogical.mapRect(QRectF(rect.translated(origin))); };
        const QRectF sheet = logical(display);
        const QRect shown = toDevice.mapRect(QRectF(region)).toAlignedRect().translated(-origin) & display;

        QList<std::pair<QRect, const QImage*>> ready;
        const auto wanted = tilesUnder(shown, pixels, m_viewRotation);
        for (const QRect& tile : wanted)
            if (const auto* image = tiles_.object({page.pageIndex, m_viewRotation, revisions_.value(page.pageIndex), pixels, tile}))
                ready.append({tile, image});
        if (ready.size() < wanted.size()) {
            missing = missing || !renderFailed_.contains(page.pageIndex);
            painter.fillRect(sheet, Qt::white);
            paintStandIns(painter, page.pageIndex, pixels, sheet, region);
        }
        for (const auto& [tile, image] : std::as_const(ready))
            painter.drawImage(logical(turned(tile, pixels, m_viewRotation)), *image, QRectF(image->rect()));

        painter.save();
        painter.setClipRect(sheet, Qt::IntersectClip);
        painter.translate(sheet.topLeft());
        paintMarks(painter, page.pageIndex, layoutScale_);
        painter.restore();
    }

    if (missing) requestSchedule();
    else if (!firstPainted_) { firstPainted_ = true; hc::document::ImageTraceSpan PaintTrace("pdf.firstPaint", m_filePath); }
}

// 새 조각이 그려지는 동안 다른 배율이나 고치기 전에 그려 둔 그림을 맞춰 깐다. 빈 화면 대신 흐린 화면이 잠깐 보인다.
void QPDFView::paintStandIns(QPainter& painter, int page, const QSize& pixels, const QRectF& sheet, const QRectF& region)
{
    const auto distance = [&](const TileKey& key) { return std::abs(std::log(double(key.pixels.width()) / pixels.width())); };
    QList<TileKey> keys;
    for (const TileKey& key : tiles_.keys())
        if (key.page == page && key.rotation == m_viewRotation && (key.pixels != pixels || key.revision != revisions_.value(page)))
            keys.append(key);
    if (keys.isEmpty())
        return;
    const auto closer = [&](const TileKey& a, const TileKey& b) { return std::pair(distance(a), -a.revision) < std::pair(distance(b), -b.revision); };
    const TileKey best = *std::ranges::min_element(keys, closer);
    // 가장 가까운 배율이 화면을 다 덮지 못할 수 있으니 통째로 그려 둔 쪽을 먼저 깐다.
    QList<TileKey> layers, whole;
    for (const TileKey& key : std::as_const(keys)) {
        if (key.pixels == best.pixels && key.revision == best.revision) layers.append(key);
        else if (key.tile.size() == key.pixels) whole.append(key);
    }
    if (best.tile.size() != best.pixels && !whole.isEmpty()) layers.prepend(*std::ranges::min_element(whole, closer));

    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.setClipRect(sheet & region, Qt::IntersectClip);
    for (const TileKey& key : std::as_const(layers)) {
        const QRectF from = turned(key.tile, key.pixels, m_viewRotation);
        const QSizeF full = turned(key.pixels, m_viewRotation);
        const qreal x = sheet.width() / full.width(), y = sheet.height() / full.height();
        const QRectF target(sheet.x() + from.x() * x, sheet.y() + from.y() * y, from.width() * x, from.height() * y);
        if (!target.intersects(region))
            continue;
        if (const auto* image = tiles_.object(key))
            painter.drawImage(target, *image, QRectF(image->rect()));
    }
    painter.restore();
}

qreal QPDFView::fittedScale(int page) const
{
    if (m_zoomMode == CustomZoom)
        return m_zoomLevel / 100.0;

    const qreal viewW = qMax(1, m_scrollArea->viewport()->width());
    const qreal viewH = qMax(1, m_scrollArea->viewport()->height());
    qreal targetWidth = 0.0;
    qreal targetHeight = 0.0;

    if (m_viewMode == ContinuousScroll) {
        if (maxPageSize_.isEmpty()) {
            PdfiumLock Hold;
            for (int Page = 0; Page < m_pageCount; ++Page)
                maxPageSize_ = maxPageSize_.expandedTo(pageSize(Page));
        }
        const auto Size = m_viewRotation == 90 || m_viewRotation == 270 ? maxPageSize_.transposed() : maxPageSize_;
        targetWidth = Size.width();
        targetHeight = Size.height();
    } else if (m_viewMode == TwoPageSpread) {
        const auto [leftPageIndex, rightPageIndex] = spreadPagePair(page);
        const QSizeF leftSize = rotatedPageSize(leftPageIndex);
        const QSizeF rightSize = rotatedPageSize(rightPageIndex);
        targetWidth = leftSize.width();
        targetHeight = leftSize.height();
        if (!rightSize.isEmpty()) {
            targetWidth += PageGap + rightSize.width();
            targetHeight = qMax(targetHeight, rightSize.height());
        }
    } else {
        const QSizeF size = rotatedPageSize(page);
        targetWidth = size.width();
        targetHeight = size.height();
    }

    if (targetWidth <= 0.0 || targetHeight <= 0.0)
        return 0.0;
    if (m_zoomMode == FitWidth)
        return viewW / targetWidth;
    if (m_zoomMode == FitHeight)
        return viewH / targetHeight;
    return qMin(viewW / targetWidth, viewH / targetHeight);
}

void QPDFView::layoutCurrentPage()
{
    if (!m_document || m_pageCount <= 0 || m_currentPage < 0 || m_currentPage >= m_pageCount || layingOut_)
        return;

    layingOut_ = true;
    // 간결 보기의 너비 맞춤은 세로 스크롤 막대가 생겨 좁아진 폭에 바로 한 번 더 맞춘다.
    const bool refit = m_zoomMode == FitWidth && property("hc.compactPreview").toBool();
    for (int pass = 0; pass < (refit ? 2 : 1); ++pass) {
        const int width = m_scrollArea->viewport()->width();
        const qreal scale = fittedScale(m_currentPage);
        if (!qIsFinite(scale) || scale <= 0.0)
            break;
        layoutScale_ = scale;
        if (m_zoomMode != CustomZoom)
            m_zoomLevel = scale * 100.0;
        if (m_viewMode == ContinuousScroll) {
            layoutContinuousPages(scale);
        } else {
            QSizeF canvas;
            placePages(m_currentPage, scale, &canvas);
            m_pageLabel->resize(qBound(1, qCeil(canvas.width()), QWIDGETSIZE_MAX), qBound(1, qCeil(canvas.height()), QWIDGETSIZE_MAX));
        }
        if (m_scrollArea->viewport()->width() == width)
            break;
    }
    layingOut_ = false;
    m_pageLabel->update();
}

void QPDFView::relayout()
{
    layoutCurrentPage();
    renderCurrentPage();
}

void QPDFView::renderCurrentPage()
{
    renderFailed_.clear();
    if (renderPending_)
        return;
    renderPending_ = true;
    // 크기 조절과 이동이 몰려도 요청은 한 번만 만든다.
    QTimer::singleShot(0, this, [this] { renderPending_ = false; renderCurrentPageNow(); });
}

void QPDFView::renderCurrentPageNow()
{
    if (!m_document || m_pageCount <= 0 || m_currentPage < 0 || m_currentPage >= m_pageCount)
        return;
    layoutCurrentPage();
    scheduleRenders();
    emit viewStateChanged();
}

void QPDFView::requestSchedule()
{
    if (schedulePending_ || !session_)
        return;
    schedulePending_ = true;
    QTimer::singleShot(0, this, [this] { schedulePending_ = false; scheduleRenders(); });
}

void QPDFView::invalidatePage(int page, bool resized)
{
    ++revisions_[page];
    thumbnails_.remove(page);
    if (m_thumbList)
        m_thumbList->viewport()->update();
    if (!resized)
        return;
    // 크기가 달라진 쪽의 옛 그림은 잠깐 깔아 둘 수도 없다.
    for (const TileKey& key : tiles_.keys())
        if (key.page == page)
            tiles_.remove(key);
    pageSizes_.remove(page);
    maxPageSize_ = {};
    continuousRotation_ = -1;
    pageSize(page);
}

void QPDFView::syncSource()
{
    if (!sourceStale_ || !session_)
        return;
    sourceStale_ = false;
    if (renderSnapshot_.isEmpty())
        renderSnapshot_ = SerializeContent();
    session_->SetSource(renderSnapshot_, {});
}

void QPDFView::collectTiles(const PageViewportInfo& place, qreal scale, const QRectF& area, PDFRenderSession::Rank rank,
                            QList<PDFRenderSession::Request>& work, qint64& cost)
{
    const QSize pixels = pagePixels(place.pageIndex, scale);
    const QRectF local = area.intersected(place.rect).translated(-place.rect.topLeft());
    if (pixels.isEmpty() || local.isEmpty() || renderFailed_.contains(place.pageIndex))
        return;
    const qreal dpr = renderDpr();
    PDFRenderSession::Request request{place.pageIndex, pixels, m_viewRotation, revisions_.value(place.pageIndex), rank, {}};
    QRect bounds;
    // 그릴 때는 쪽의 자리를 장치 픽셀로 반올림하므로 한 픽셀 넉넉히 잡는다.
    const QRect shown = QRectF(local.topLeft() * dpr, local.size() * dpr).toAlignedRect().adjusted(-1, -1, 1, 1);
    for (const QRect& tile : tilesUnder(shown, pixels, m_viewRotation)) {
        cost += kib(tile);
        const TileKey key{place.pageIndex, m_viewRotation, request.revision_, pixels, tile};
        // 보이는 조각만 최근 것으로 올린다. 미리 그린 조각이 보이는 조각을 밀어내면 안 된다.
        if (rank == PDFRenderSession::Rank::Visible ? tiles_.object(key) != nullptr : tiles_.contains(key))
            continue;
        if (!request.tiles_.isEmpty() && ::area((bounds | tile).size()) > JobPixels) {
            work.append(request);
            request.tiles_.clear();
            bounds = {};
        }
        request.tiles_.append(tile);
        bounds |= tile;
    }
    if (!request.tiles_.isEmpty())
        work.append(request);
}

void QPDFView::collectAhead(QList<PDFRenderSession::Request>& work, qint64 room)
{
    using Rank = PDFRenderSession::Rank;
    const QRectF view = visibleArea();
    if (view.isEmpty())
        return;
    qint64 cost = 0;
    const auto around = [&](const QRectF& area) {
        for (const PageViewportInfo& page : pagesIn(area))
            if (cost < room) collectTiles(page, layoutScale_, area, Rank::Ahead, work, cost);
    };
    const qreal ahead = forward_ ? view.height() : -view.height();
    // 읽는 방향의 다음 화면, 둘레, 지나온 화면 순서로 그려 둔다.
    if (m_viewMode == ContinuousScroll) {
        around(view.translated(0, ahead));
        around(view.adjusted(-view.width() / 4, 0, view.width() / 4, 0));
        around(view.translated(0, -ahead / 2));
        return;
    }
    around(view.translated(0, ahead / 2));
    around(view.adjusted(-view.width() / 4, 0, view.width() / 4, 0));
    const int step = m_viewMode == TwoPageSpread ? 2 : 1;
    for (const int page : {m_currentPage + (forward_ ? step : -step), m_currentPage - (forward_ ? step : -step)}) {
        if (page < 0 || page >= m_pageCount)
            continue;
        const qreal scale = fittedScale(page);
        QSizeF canvas;
        const auto places = placePages(page, scale, &canvas);
        // 쪽을 넘겨도 스크롤 위치는 남으므로 같은 자리가 보인다.
        const QRectF next(QPointF(qBound(0.0, view.x(), qMax(0.0, canvas.width() - view.width())),
                                  qBound(0.0, view.y(), qMax(0.0, canvas.height() - view.height()))),
                          QSizeF(m_scrollArea->viewport()->size()));
        for (const PageViewportInfo& place : places)
            if (cost < room) collectTiles(place, scale, next, Rank::Ahead, work, cost);
    }
    around(view.translated(0, -ahead / 2));
}

void QPDFView::collectThumbnails(QList<PDFRenderSession::Request>& work)
{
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
        if (m_thumbList->visualItemRect(m_thumbList->item(Page)).top() >= Viewport->height())
            break;
        if (thumbnails_.contains(Page))
            continue;

        const QSizeF Shown = rotatedPageSize(Page);
        if (Shown.isEmpty()) {
            thumbnails_.insert(Page, new QPixmap, 1);
            continue;
        }
        const QSizeF Size = pageSize(Page) * Dpr * qMin(ThumbnailSize.width() / Shown.width(), ThumbnailSize.height() / Shown.height());
        const QSize Pixels(qMax(1, int(Size.width())), qMax(1, int(Size.height())));
        work.append({Page, Pixels, m_viewRotation, revisions_.value(Page), PDFRenderSession::Rank::Thumbnail, {QRect(QPoint(), Pixels)}});
    }
}

// 지금 필요한 일을 급한 순서로 다시 적어 작업 스레드에 넘긴다. 이동하거나 배율을 바꾸면 목록에서 빠진 일은 저절로 버려진다.
void QPDFView::scheduleRenders()
{
    if (!session_ || layoutScale_ <= 0.0)
        return;
    // 방금 끝난 조각을 먼저 받아야 같은 조각을 또 부탁하지 않는다.
    storeRendered();

    QList<PDFRenderSession::Request> work;
    qint64 cost = 0;
    const QRectF view = visibleArea();
    for (const PageViewportInfo& page : pagesIn(view))
        collectTiles(page, layoutScale_, view, PDFRenderSession::Rank::Visible, work, cost);
    const bool finished = visiblePending_ && work.isEmpty();
    visiblePending_ = !work.isEmpty();
    // 보이는 조각끼리 서로 밀어내면 끝없이 다시 그린다. 아주 큰 화면에서만 상한이 올라간다.
    tiles_.setMaxCost(qMax<qint64>(TileCacheKiB, cost * 2));

    if (!visiblePending_) {
        if (settled_ && isVisible())
            collectAhead(work, (tiles_.maxCost() - cost) / 2);
        if (settled_ && m_thumbList->isVisible())
            collectThumbnails(work);
        if (!settled_ && !settleTimer_->isActive())
            settleTimer_->start();
    }
    if (!work.isEmpty()) {
        syncSource();
        idleTimer_->start();
    }
    session_->SetRenders(std::move(work));
    if (finished)
        emit viewStateChanged();
}

void QPDFView::storeRendered()
{
    bool repaint = false;
    for (auto& Done : session_->TakeRendered()) {
        const auto& Job = Done.request_;
        if (Job.revision_ != revisions_.value(Job.page_) || Job.rotation_ != m_viewRotation)
            continue;
        if (Job.rank_ == PDFRenderSession::Rank::Thumbnail) {
            QImage Image = Done.images_.value(0);
            Image.setDevicePixelRatio(thumbnailDpr_);
            thumbnails_.insert(Job.page_, new QPixmap(QPixmap::fromImage(Image)), 1 + Image.sizeInBytes() / 1024);
            m_thumbList->viewport()->update();
            continue;
        }
        ++renderCount_;
        repaint = true;
        if (Done.images_.isEmpty())
            renderFailed_.insert(Job.page_);
        for (qsizetype At = 0; At < Done.images_.size(); ++At) {
            auto& Image = Done.images_[At];
            Image.setDevicePixelRatio(renderDpr());
            const auto& Tile = Job.tiles_[At];
            tiles_.insert({Job.page_, Job.rotation_, Job.revision_, Job.pixels_, Tile}, new QImage(std::move(Image)), kib(Tile));
        }
    }
    if (repaint)
        m_pageLabel->update();
}

void QPDFView::sessionReady()
{
    if (!session_)
        return;
    const auto Sizes = session_->TakePageSizes();
    for (int Page = 0; Page < Sizes.size(); ++Page)
        if (Sizes[Page].isValid() && !pageSizes_.contains(Page))
            pageSizes_.insert(Page, Sizes[Page]);
    scheduleRenders();
    // 마지막에 한다. 결과가 없다는 알림이 이벤트를 돌리는 동안 문서가 닫힐 수 있다.
    acceptMatches();
}

// 첫 쪽이 나온 뒤로 미룬 일: 쪽 목록, 목차, 쪽 크기, 미리 그리기.
void QPDFView::settle()
{
    if (!m_document || settled_)
        return;
    settled_ = true;
    session_->RequestPageSizes(m_pageCount);
    QStringList Labels;
    Labels.reserve(m_pageCount);
    for (int Page = 0; Page < m_pageCount; ++Page)
        Labels.append(tr("%1쪽").arg(Page + 1));
    m_thumbList->addItems(Labels);
    syncThumbnailSelection(m_currentPage);
    if (m_bookmarkTree->isVisible())
        loadBookmarks();
    scheduleRenders();
}

void QPDFView::showEvent(QShowEvent* event)
{
    QBaseView::showEvent(event);
    requestSchedule();
}

void QPDFView::hideEvent(QHideEvent* event)
{
    QBaseView::hideEvent(event);
    // 뒤에 가린 탭이 화면만큼의 조각만 남기게 한다. 다시 보이면 상한이 돌아온다.
    tiles_.setMaxCost(HiddenCacheKiB);
    if (session_)
        session_->ReleasePages();
}

// ── 목차/북마크 ──
void QPDFView::loadBookmarks()
{
    if (!m_document || bookmarksLoaded_) return;
    bookmarksLoaded_=true;
    m_bookmarkTree->clear();
    PdfiumLock Hold;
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
    if (m_searchText != text) {
        stopSearch();
        clearSearchHighlights();
        m_pageLabel->update();
    }
    m_searchText = text;
    m_searchPage = m_currentPage;
    m_searchMatchStart = -1;
    m_searchMatchCount = 0;
    m_searchResultIndex = -1;
    m_searchResultTotal = 0;
    pendingSteps_.clear();
    if (m_searchText.trimmed().isEmpty()) {
        stopSearch();
        clearSearchHighlights();
        m_pageLabel->update();
        emit viewStateChanged();
        return;
    }
    searchNext();
}

void QPDFView::searchNext() { stepSearch(1); }
void QPDFView::searchPrev() { stepSearch(-1); }

void QPDFView::stopSearch()
{
    if (session_)
        session_->CancelSearch();
    searching_ = false;
    matchesValid_ = false;
    cachedMatches_.clear();
    pendingSteps_.clear();
}

// 지금 쪽부터 훑으므로 가까운 결과가 먼저 나온다. 모아 둔 결과는 늘 쪽 순서다.
void QPDFView::startSearch()
{
    if (!session_)
        return;
    syncSource();
    cachedMatches_.clear();
    wrapped_ = 0;
    matchesValid_ = false;
    searching_ = true;
    scannedFrom_ = qBound(0, m_searchPage, m_pageCount - 1);
    scannedPages_ = 0;
    session_->StartSearch(m_searchText, scannedFrom_, m_pageCount);
}

void QPDFView::stepSearch(int direction)
{
    if (m_searchText.isEmpty() || !m_document)
        return;
    if (!matchesValid_ && !searching_)
        startSearch();
    pendingSteps_.append(direction);
    resolveSearchSteps();
}

void QPDFView::acceptMatches()
{
    if (!searching_)
        return;
    const auto Found = session_->TakeFound();
    if (Found.pages_ == scannedPages_)
        return;
    scannedPages_ = Found.pages_;

    const auto Convert = [](const PDFRenderSession::Match& Match) {
        SearchResult Result{Match.page_, Match.start_, Match.count_, {}};
        for (const QRectF& Rect : Match.rects_)
            Result.rects.append({Rect.left(), Rect.right(), Rect.top(), Rect.bottom()});
        return Result;
    };
    // 처음으로 돌아간 뒤의 결과는 앞쪽에 한 덩어리로 끼운다.
    const auto Wrap = std::ranges::find_if(Found.matches_, [this](const auto& Match) { return Match.page_ < scannedFrom_; });
    for (auto At = Found.matches_.cbegin(); At != Wrap; ++At)
        cachedMatches_.append(Convert(*At));
    if (const auto Count = Found.matches_.cend() - Wrap; Count > 0) {
        cachedMatches_.insert(wrapped_, Count, SearchResult{});
        std::transform(Wrap, Found.matches_.cend(), cachedMatches_.begin() + wrapped_, Convert);
        wrapped_ += Count;
    }
    bool changed = Found.done_;
    if (Found.done_) {
        searching_ = false;
        matchesValid_ = true;
    }

    // 앞쪽 결과가 늘면 지금 결과의 순번도 밀린다.
    const int Total = int(cachedMatches_.size());
    if (m_searchResultTotal > 0 && m_searchResultTotal != Total) {
        m_searchResultIndex = searchResultIndexFor(cachedMatches_, m_searchPage, m_searchMatchStart) + 1;
        m_searchResultTotal = Total;
        changed = true;
    }
    if (changed)
        emit viewStateChanged();
    resolveSearchSteps();
}

std::optional<int> QPDFView::searchTarget(int direction) const
{
    if (cachedMatches_.isEmpty())
        return searching_ ? std::nullopt : std::optional(-1);
    const int size = int(cachedMatches_.size());
    const int current = searchResultIndexFor(cachedMatches_, m_searchPage, m_searchMatchStart);
    int target = -1;
    if (current >= 0) {
        target = (current + direction + size) % size;
    } else if (direction > 0) {
        const auto at = std::ranges::lower_bound(cachedMatches_, m_searchPage, {}, &SearchResult::pageIndex);
        target = at == cachedMatches_.cend() ? 0 : int(at - cachedMatches_.cbegin());
    } else {
        const auto at = std::ranges::upper_bound(cachedMatches_, m_searchPage, {}, &SearchResult::pageIndex);
        target = at == cachedMatches_.cbegin() ? size - 1 : int(at - cachedMatches_.cbegin()) - 1;
    }
    if (!searching_)
        return target;

    // 훑은 쪽은 scannedFrom_ 부터 이어진 구간이다. 그 안에서 방향대로 곧장 닿으면 더 가까운 결과가 나중에 나올 수 없다.
    const auto offset = [this](int page) { return (page - scannedFrom_ + m_pageCount) % m_pageCount; };
    const int from = offset(m_searchPage), to = offset(cachedMatches_[target].pageIndex);
    const bool straight = from != to ? (direction > 0) == (to > from)
        : current < 0 || (direction > 0 ? target > current : target < current);
    return from < scannedPages_ && straight ? std::optional(target) : std::nullopt;
}

void QPDFView::resolveSearchSteps()
{
    int target = -1;
    while (!pendingSteps_.isEmpty()) {
        const auto next = searchTarget(pendingSteps_.first());
        if (!next)
            break;
        if (*next < 0) {
            pendingSteps_.clear();
            clearSearchHighlights();
            m_searchMatchStart = -1;
            m_searchMatchCount = 0;
            m_searchResultIndex = -1;
            m_searchResultTotal = 0;
            m_pageLabel->update();
            emit viewStateChanged();
            // 찾는 동안 다른 탭으로 갔으면 묻지 않은 창을 띄우지 않는다.
            if (isVisible())
                hc::ui::MessageDialog::information(this, tr("검색"), tr("'%1'을(를) 찾을 수 없습니다.").arg(m_searchText));
            return;
        }
        pendingSteps_.removeFirst();
        target = *next;
        m_searchPage = cachedMatches_[target].pageIndex;
        m_searchMatchStart = cachedMatches_[target].startIndex;
    }
    if (target >= 0)
        applySearchResultSelection(cachedMatches_, target);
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
    if (layoutScale_ <= 0.0)
        layoutCurrentPage();
    m_pageLabel->update();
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

FPDF_TEXTPAGE QPDFView::textPage(int page) const
{
    if (textPageIndex_ == page)
        return textPage_;
    closeTextPage();
    textSheet_ = FPDF_LoadPage(m_document, page);
    textPage_ = textSheet_ ? FPDFText_LoadPage(textSheet_) : nullptr;
    textPageIndex_ = page;
    return textPage_;
}

void QPDFView::closeTextPage() const
{
    if (textPage_) FPDFText_ClosePage(textPage_);
    if (textSheet_) FPDF_ClosePage(textSheet_);
    textPage_ = nullptr;
    textSheet_ = nullptr;
    textPageIndex_ = -1;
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

    // 마우스가 지나갈 때마다 부른다. 작업 스레드가 PDFium 을 쓰는 중이면 기다리지 않는다.
    PdfiumLock Hold(PdfiumLock::Try);
    hitInfo.busy = !Hold;
    const FPDF_TEXTPAGE textPage = Hold ? this->textPage(pageIndex) : nullptr;
    if (!textPage)
        return hitInfo;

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
    return hitInfo;
}

void QPDFView::updateHoverCursor(const QPoint& viewPos, Qt::MouseButtons buttons)
{
    const bool selecting = m_dragSelectingText || (buttons & Qt::LeftButton);
    const TextHitInfo hit = m_annotationTool == AnnotationNone && !selecting ? textHitTestAtViewPoint(viewPos) : TextHitInfo{};
    if (hit.busy) {
        // 모양을 그대로 두고 잠시 뒤 다시 본다. 마우스가 그 자리에 멈춰 있을 수 있다.
        if (!hoverRetry_)
            QTimer::singleShot(HoverRetryMs, this, [this] {
                if (const auto at = std::exchange(hoverRetry_, {})) updateHoverCursor(*at, QApplication::mouseButtons());
            });
        hoverRetry_ = viewPos;
        return;
    }
    hoverRetry_.reset();
    const Qt::CursorShape cursorShape = (m_annotationTool != AnnotationNone)
        ? Qt::CrossCursor
        : (selecting || hit.hit)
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

    PdfiumLock Hold;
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
    if (!m_document || !painter || rect.isEmpty()) return;
    PdfiumLock Hold;
    FPDF_PAGE page = FPDF_LoadPage(m_document, pageIndex);
    if (!page) return;
    const double pageWidth = FPDF_GetPageWidth(page), pageHeight = FPDF_GetPageHeight(page);
    const double scale = qMin(rect.width() / pageWidth, PrintDpi / 72.0);
    const double fullWidth = pageWidth * scale, fullHeight = pageHeight * scale;
    if (qIsFinite(fullWidth) && qIsFinite(fullHeight) && fullWidth > 0.0 && fullHeight > 0.0 && fullWidth <= JobPixels && fullHeight <= INT_MAX / 2) {
        const int width = qMax(1, int(fullWidth)), height = qMax(1, int(fullHeight));
        // Print the document as stored; the view rotation is a screen-only preference.
        const int savedRotation = std::exchange(m_viewRotation, 0);
        // 고해상도 인쇄의 쪽은 비트맵 하나로 담을 수 없다. 띠로 나눠 그리고 띠의 경계는 장치 픽셀에 맞춘다.
        const int band = int(qMin<qint64>(height, JobPixels / width));
        const auto edge = [&](int y) { return y == 0 ? rect.top() : y >= height ? rect.bottom() : rect.top() + std::round(rect.height() * y / height); };
        for (int y = 0; y < height; y += band) {
            const int rows = qMin(band, height - y), top = qMax(0, y - PDFRenderSession::Bleed);
            QImage image(width, qMin(height, y + rows + PDFRenderSession::Bleed) - top, QImage::Format_ARGB32);
            if (image.isNull()) break;
            image.fill(Qt::white);
            FPDF_BITMAP bitmap = FPDFBitmap_CreateEx(image.width(), image.height(), FPDFBitmap_BGRA, image.bits(), int(image.bytesPerLine()));
            if (!bitmap) break;
            FPDF_RenderPageBitmap(bitmap, page, 0, -top, width, height, 0, FPDF_ANNOT | FPDF_PRINTING);
            if (m_formManager->handle())
                FPDF_FFLDraw(m_formManager->handle(), bitmap, page, 0, -top, width, height, 0, FPDF_ANNOT);
            FPDFBitmap_Destroy(bitmap);
            { QPainter marks(&image); marks.translate(0, -top); paintMarks(marks, pageIndex, scale); }
            painter->drawImage(QRectF(QPointF(rect.left(), edge(y)), QPointF(rect.right(), edge(y + rows))),
                               image.height() == rows ? image : image.copy(0, y - top, width, rows));
        }
        m_viewRotation = savedRotation;
    }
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
    if (m_zoomMode != CustomZoom) renderCurrentPage();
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
    QString text;
    PdfRect bounds;
    PdfiumLock Hold;
    const FPDF_TEXTPAGE textPage = this->textPage(m_currentPage);
    const int charCount = textPage ? FPDFText_CountChars(textPage) : 0;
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
    if (text.isEmpty())
        return false;

    m_selectedText = text;
    m_selectedTextPage = m_currentPage;
    m_selectedTextBounds = bounds;
    m_selectedImage = {};
    m_pageLabel->update();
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
        && m_zoomMode == FitWidth && !layingOut_ && property("hc.compactPreview").toBool())
        renderCurrentPage();
    if (watched == m_pageLabel && event->type() == QEvent::DevicePixelRatioChange)
        renderCurrentPage();
    // 목차는 처음 보일 때 읽는다. 첫 쪽보다 먼저 보이면 쪽 목록을 채울 때 함께 읽는다.
    if (m_bookmarkTree && watched == m_bookmarkTree && event->type() == QEvent::Show && settled_)
        QTimer::singleShot(0, this, [this] { if (m_bookmarkTree->isVisible()) loadBookmarks(); });
    if(m_viewMode==ContinuousScroll && m_scrollArea && watched==m_scrollArea->viewport() && event->type()==QEvent::Wheel){
        wheelEvent(static_cast<QWheelEvent*>(event));return event->isAccepted();
    }
    if(watched==m_pageLabel && event->type()==QEvent::Paint && m_document){
        paintPages(static_cast<QPaintEvent*>(event)->rect());return true;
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
                                                                       m_annotationThickness), pageIndex);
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

    if (m_formManager->handle()) {
        PdfiumLock Hold;
        if (FPDF_PAGE page = FPDF_LoadPage(m_document, pageIndex)) {
            m_formManager->handleMousePress(page, pdfPoint);
            FPDF_ClosePage(page);
        }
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
    if (m_formManager->handle() && mapViewPointToPage(viewPos, &pageIndex, &pdfPoint)) {
        PdfiumLock Hold;
        if (FPDF_PAGE page = FPDF_LoadPage(m_document, pageIndex)) {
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

            PdfiumLock Hold;
            const FPDF_TEXTPAGE textPage = this->textPage(pageInfo.pageIndex);
            if (!textPage)
                continue;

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
                m_pageLabel->update();
                updateCopyAvailability();
                updateHoverCursor(viewPos, Qt::NoButton);
                return true;
            }
        }

        clearSelectionState();
        m_pageLabel->update();
        updateCopyAvailability();
        updateHoverCursor(viewPos, Qt::NoButton);
        return true;
    }

    if (selectImageAtViewPoint(viewPos)) {
        m_pageLabel->update();
        updateCopyAvailability();
        updateHoverCursor(viewPos, Qt::NoButton);
        return true;
    }

    int pageIndex = -1;
    QPointF pdfPoint;
    if (m_formManager->handle() && mapViewPointToPage(viewPos, &pageIndex, &pdfPoint)) {
        PdfiumLock Hold;
        if (FPDF_PAGE page = FPDF_LoadPage(m_document, pageIndex)) {
            m_formManager->handleMouseRelease(page, pdfPoint);
            FPDF_ClosePage(page);
        }
    }

    clearSelectionState();
    m_pageLabel->update();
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
        PdfiumLock Hold;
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
