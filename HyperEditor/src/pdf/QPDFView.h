#pragma once

#include "core/QBaseView.h"
#include "pdf/PDFAnnotationManager.h"
#include "pdf/PDFFormManager.h"
#include "pdf/PDFRenderSession.h"

#include <QFont>
#include <QJsonObject>
#include <QScrollArea>
#include <QLabel>
#include <QSplitter>
#include <QListWidget>
#include <QTreeWidget>
#include <QTabWidget>
#include <QLineEdit>
#include <QCache>
#include <QHash>
#include <QPixmap>
#include <QRubberBand>
#include <QVector>

#include <atomic>
#include <memory>
#include <optional>
#include <QSet>

#include <fpdfview.h>
#include <fpdf_formfill.h>
#include <fpdf_text.h>

class QPropertyAnimation;
class QTimer;

class QPDFView : public QBaseView
{
    Q_OBJECT

public:
    // 지금 보이는 부분을 아직 그리는 중인가. 미리 그리기와 썸네일은 세지 않는다.
    bool IsRendering() const { return renderPending_ || schedulePending_ || visiblePending_; }
    // 찾기가 남은 쪽을 훑는 중인가. 그동안 결과 수가 늘어난다.
    bool IsSearching() const { return searching_; }
    // 새로 그린 횟수. 캐시로 채운 화면은 세지 않는다.
    quint64 RenderCount() const { return renderCount_; }
    bool LoadContent(const QByteArray& Bytes, const QString& Path,
        std::shared_ptr<class QTemporaryFile> Backing = {}, const QByteArray& OriginalHash = {});
    QByteArray CleanSessionIdentity() const;
    QByteArray SerializeContent() const;
    int PageRotation(int Page) const;
    bool AddAnnotation(int Page, const QString& Kind, const QRectF& Rect, const QString& Text = {});
    void CommitContent();
    void ShowAnnotationToolBar(bool Enabled) { setAnnotationToolBarVisible(Enabled); }
    bool AnnotationToolBarShown() const { return m_annotationToolBarVisible; }
    enum ZoomMode   { FitWidth, FitHeight, FitPage, CustomZoom };
    enum ViewMode   { SinglePage, ContinuousScroll, TwoPageSpread };
    enum SidebarPos { SidebarLeft, SidebarRight, SidebarHidden };
    enum SpreadReadingDirection { LeftToRight, RightToLeft };
    enum RotationAngle { Rotate0 = 0, Rotate90 = 90, Rotate180 = 180, Rotate270 = 270 };
    enum AnnotationTool { AnnotationNone, AnnotationHighlight, AnnotationInk, AnnotationFreeText, AnnotationUnderline, AnnotationStrikeOut, AnnotationNote };
    // PDF(P) › 주석 menu: the same tools as the annotation toolbar.
    void SelectAnnotationTool(AnnotationTool Tool) { setAnnotationTool(Tool); }
    AnnotationTool CurrentAnnotationTool() const { return m_annotationTool; }

    Q_ENUM(ZoomMode)
    Q_ENUM(ViewMode)
    Q_ENUM(SidebarPos)
    Q_ENUM(SpreadReadingDirection)
    Q_ENUM(RotationAngle)
    Q_ENUM(AnnotationTool)

    explicit QPDFView(QWidget* parent = nullptr);
    ~QPDFView() override;

    // ── QBaseView ──
    bool        openFile(const QString& filePath) override;
    bool        saveFile(const QString& filePath) override;
    void        closeFile() override;
    bool        isModified() const override;
    QStringList supportedExtensions() const override;
    bool        opensFileAsynchronously() const override;
    void        setTheme(Theme theme) override;

    // ── 네비게이션 ──
    int  currentPage() const;
    int  totalPageCount() const;
    void goToPage(int page);
    void nextPage();
    void previousPage();

    // ── 줌 ──
    void  setZoomMode(ZoomMode mode);
    void  setZoomLevel(qreal percentage);
    ZoomMode zoomMode() const;
    qreal zoomLevel() const;
    // Paper size as stored (with /Rotate); the view rotation does not change it.
    QSizeF CurrentPageSize() const { return pageSize(m_currentPage); }

    // ── 사이드바 ──
    void       setSidebarPosition(SidebarPos pos);
    SidebarPos sidebarPosition() const;
    void       SetFullscreen(bool Enabled);
    // 전체 화면에서는 옆 칸을 닫은 채 시작하고, 막대의 단추로만 연다. 보통 화면의 옆 칸 설정은 바꾸지 않는다.
    void       ShowFullscreenSidebar(bool Shown);
    bool       FullscreenSidebarShown() const { return fullscreen_ && fullscreenSidebar_; }
    // The last page on screen: the partner of the current page in a two-page spread.
    int        LastVisiblePage() const;

    // ── 뷰 모드 ──
    void     setViewMode(ViewMode mode);
    ViewMode viewMode() const;
    void     setSpreadReadingDirection(SpreadReadingDirection direction);
    SpreadReadingDirection spreadReadingDirection() const;
    // Display-only rotation (0/90/180/270, other values snap to quarter turns); never marks the document modified.
    void     setViewRotation(int Degrees);
    int      viewRotation() const;
    // Edit: stores Angle as the current page's /Rotate and marks the document modified.
    void     RotateCurrentPage(RotationAngle Angle);
    RotationAngle currentPageRotation() const;
    bool     saveFileAs();
    // Page (0-based) shown before the last jump; -1 when there is none.
    int      PreviousLocation() const;
    void     FocusSearchField();

    // ── 검색 ──
    void searchText(const QString& text);
    void searchNext();
    void searchPrev();
    bool hasSearchResults() const;
    int currentSearchResultIndex() const;
    int totalSearchResultCount() const;
    bool hasTextSelection() const;
    int selectedTextLength() const;
    QJsonObject ClipboardContent() const;
    bool hasImageSelection() const;
    bool canCopy() const override;
    bool copySelection() override;
    // Selects all text of the current page; false when the page has no text.
    bool SelectAllText();

signals:
    void ContentChanged();
    void pageChanged(int page, int total);
    void viewStateChanged();

protected:
    void renderPage(QPainter* painter, int pageIndex, const QRectF& rect) override;
    int  pageCount() const override;
    QToolBar* createToolBar() override;
    QToolBar* createAuxiliaryToolBar() override;

    bool eventFilter(QObject* watched, QEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    struct PdfRect {
        qreal left = 0.0;
        qreal right = 0.0;
        qreal bottom = 0.0;
        qreal top = 0.0;

        bool isValid() const { return right > left && top > bottom; }
    };

    struct SearchResult {
        int pageIndex = -1;
        int startIndex = -1;
        int count = 0;
        QVector<PdfRect> rects;

        bool isValid() const { return pageIndex >= 0 && startIndex >= 0 && count > 0; }
    };

    struct SelectedImageInfo {
        int pageIndex = -1;
        PdfRect bounds;
        QImage image;

        bool isValid() const { return pageIndex >= 0 && bounds.isValid() && !image.isNull(); }
    };

    struct PageViewportInfo {
        int pageIndex = -1;
        QRectF rect;
    };

    // 그려 둔 조각 하나. pixels 는 회전 전 쪽 전체의 물리 픽셀 크기, tile 은 그 안의 자리다.
    struct TileKey {
        int page = -1;
        int rotation = 0;
        int revision = 0;
        QSize pixels;
        QRect tile;

        friend bool operator==(const TileKey&, const TileKey&) = default;
        friend size_t qHash(const TileKey& Key, size_t Seed = 0) noexcept
        {
            return qHashMulti(Seed, Key.page, Key.rotation, Key.revision, Key.pixels.width(), Key.pixels.height(), Key.tile.x(), Key.tile.y());
        }
    };

    struct TextHitInfo {
        bool busy = false;  // PDFium 이 다른 일을 하는 중이라 알 수 없었다.
        bool hit = false;
        int pageIndex = -1;
        int charIndex = -1;
        PdfRect bounds;
    };

    void setupUI();
    void showPage(int page, bool jump);
    void syncThumbnailSelection(int page);
    void showPageContextMenu(const QPoint& globalPos);
    void showThumbnailContextMenu(const QPoint& viewportPos);
    void showBookmarkContextMenu(const QPoint& viewportPos);
    bool handleNavigationKey(QKeyEvent* event);
    // 배치는 바로 하고, 그리기 요청은 이벤트 루프에서 한 번으로 모은다.
    void relayout();
    void renderCurrentPage();
    void renderCurrentPageNow();
    void layoutCurrentPage();
    void requestSchedule();
    void scheduleRenders();
    void storeRendered();
    void sessionReady();
    void syncSource();
    void invalidatePage(int page, bool resized);
    void collectTiles(const PageViewportInfo& place, qreal scale, const QRectF& area, PDFRenderSession::Rank rank,
                      QList<PDFRenderSession::Request>& work, qint64& cost);
    void collectAhead(QList<PDFRenderSession::Request>& work, qint64 room);
    void collectThumbnails(QList<PDFRenderSession::Request>& work);
    void paintPages(const QRect& region);
    void paintStandIns(QPainter& painter, int page, const QSize& pixels, const QRectF& sheet, const QRectF& region);
    void paintMarks(QPainter& painter, int page, qreal scale) const;
    void settle();
    std::unique_ptr<PDFRenderSession> session_;
    QCache<TileKey, QImage> tiles_{128 * 1024};    // 비용은 KiB
    QHash<int, int> revisions_;
    QSet<int> renderFailed_;
    qreal layoutScale_ = 0;
    quint64 renderCount_ = 0;
    QTimer* settleTimer_ = nullptr;
    QTimer* idleTimer_ = nullptr;
    bool visiblePending_ = false, schedulePending_ = false, layingOut_ = false, forward_ = true;
    bool sourceStale_ = false, settled_ = false, bookmarksLoaded_ = false, firstPainted_ = false;
    QCache<int, QPixmap> thumbnails_{16 * 1024}; // Cache cost is measured in KiB.
    qreal thumbnailDpr_ = 0;
    QByteArray renderSnapshot_;
    bool renderHasEdits_=false;
    bool renderPending_ = false;
    void loadBookmarks();
    void loadBookmarkChildren(FPDF_BOOKMARK parent, QTreeWidgetItem* parentItem);
    QSizeF pageSize(int pageIndex) const;
    QSizeF rotatedPageSize(int pageIndex) const;
    qreal renderDpr() const;
    // 회전 전 쪽 전체의 물리 픽셀 크기.
    QSize pagePixels(int page, qreal scale) const;
    qreal fittedScale(int page) const;
    // 쪽들의 자리 (m_pageLabel 의 논리 좌표). 연속 보기는 area 에 걸치는 쪽만 준다.
    QList<PageViewportInfo> placePages(int firstPage, qreal scale, QSizeF* canvas = nullptr) const;
    QList<PageViewportInfo> pagesIn(const QRectF& area) const;
    QRectF visibleArea() const;
    void layoutContinuousPages(qreal scale);
    mutable QHash<int, QSizeF> pageSizes_;
    mutable QSizeF maxPageSize_;
    QVector<QRectF> continuousPages_;
    qreal continuousWidth_ = 1;
    qreal continuousScale_ = 0, continuousHeight_ = 0, continuousTop_ = 0;
    int continuousRotation_ = -1;
    bool continuousScrolling_ = false;
    void setContinuousOffset(qreal offset);
    QRectF continuousDisplayRect(int page) const;
    void continuousScrollChanged();
    QList<PageViewportInfo> currentViewportPages(qreal& scaleRatio) const;
    QPair<int, int> spreadPagePair(int firstPageIndex) const;
    QRectF mapPdfRectToImageRect(const PdfRect& rect, int pageIndex, qreal scale) const;
    QPointF mapPdfPointToImagePoint(const QPointF& pdfPoint, int pageIndex, qreal scale) const;
    QPointF mapImagePointToPdfPoint(const QPointF& imagePoint, int pageIndex, qreal scale) const;
    PdfRect mapImageRectToPdfRect(const QRectF& imageRect, int pageIndex, qreal scale) const;
    bool mapViewPointToPage(const QPoint& viewPos, int* pageIndex, QPointF* pdfPoint = nullptr) const;
    void startSearch();
    void stopSearch();
    void stepSearch(int direction);
    void acceptMatches();
    void resolveSearchSteps();
    // direction 쪽 다음 결과. 아직 훑지 않은 쪽에 더 가까운 결과가 있을 수 있으면 비어 있고, 결과가 없으면 -1 이다.
    std::optional<int> searchTarget(int direction) const;
    int searchResultIndexFor(const QVector<SearchResult>& results, int pageIndex, int startIndex) const;
    void applySearchResultSelection(const QVector<SearchResult>& results, int resultIndex);
    void updateSearchHighlights(int pageIndex, int activeStartIndex);
    void clearSearchHighlights();
    void revealSearchResult(const SearchResult& result);
    void animateScrollToRect(const QRectF& targetRectInLabel);
    void animateScrollBarTo(QScrollBar* scrollBar, QPropertyAnimation* animation, int targetValue);
    void closeFileInternal(bool emitSignals);
    void teardownUiForDestruction();
    void clearSelectionState();
    // 문(PdfiumLock)을 쥔 채 쓴다.
    FPDF_TEXTPAGE textPage(int page) const;
    void closeTextPage() const;
    TextHitInfo textHitTestAtViewPoint(const QPoint& viewPos) const;
    void updateHoverCursor(const QPoint& viewPos, Qt::MouseButtons buttons = Qt::NoButton);
    bool selectImageAtViewPoint(const QPoint& viewPos);
    SelectedImageInfo extractTopmostImageAtPoint(int pageIndex, const QPointF& pdfPoint) const;
    static QImage imageFromPdfBitmap(FPDF_BITMAP bitmap);
    bool handleMousePress(const QPoint& viewPos, const QPoint& viewportPos, Qt::MouseButton button, Qt::KeyboardModifiers modifiers);
    bool handleMouseMove(const QPoint& viewPos, const QPoint& viewportPos, Qt::MouseButtons buttons);
    bool handleMouseRelease(const QPoint& viewPos, const QPoint& viewportPos, Qt::MouseButton button);
    void setModifiedState(bool modified);
    void setAnnotationTool(AnnotationTool tool);
    void setAnnotationToolBarVisible(bool visible);
    bool handleAnnotationMousePress(const QPoint& viewPos, const QPoint& viewportPos, Qt::MouseButton button);
    bool handleAnnotationMouseMove(const QPoint& viewPos, const QPoint& viewportPos, Qt::MouseButtons buttons);
    bool handleAnnotationMouseRelease(const QPoint& viewPos, const QPoint& viewportPos, Qt::MouseButton button);
    bool addMarkupAnnotationFromRect(int pageIndex, const PdfRect& rect);
    bool addFreeTextAnnotationFromRect(int pageIndex, const PdfRect& rect);
    bool addNoteAnnotationAt(int pageIndex, const QPointF& pdfPoint);
    bool commitAnnotationChange(bool success, int page);
    PDFAnnotationManager::PdfRect toAnnotationRect(const PdfRect& rect) const;

    // PDFium
    FPDF_DOCUMENT       m_document      = nullptr;
    FPDF_FORMHANDLE     m_formHandle    = nullptr;
    PDFFormManager*     m_formManager   = nullptr;
    PDFAnnotationManager m_annotationManager;

    // UI
    QSplitter*          m_splitter      = nullptr;
    QTabWidget*         m_sidebarTabs   = nullptr;
    QListWidget*        m_thumbList     = nullptr;
    QTreeWidget*        m_bookmarkTree  = nullptr;
    QScrollArea*        m_scrollArea    = nullptr;
    QLabel*             m_pageLabel     = nullptr;
    QRubberBand*        m_textSelectionBand = nullptr;
    QPointer<QToolBar>  m_annotationToolBar = nullptr;
    QPointer<QLineEdit> m_searchField;
    QPropertyAnimation* m_horizontalScrollAnimation = nullptr;
    QPropertyAnimation* m_verticalScrollAnimation = nullptr;

    // 상태
    int         m_currentPage   = 0;
    int         m_pageCount     = 0;
    qreal       m_zoomLevel     = 100.0;
    ZoomMode    m_zoomMode      = FitPage;
    ViewMode    m_viewMode      = SinglePage;
    SpreadReadingDirection m_spreadReadingDirection = LeftToRight;
    int         m_viewRotation  = 0;
    int         m_previousLocation = -1;
    SidebarPos  m_sidebarPos    = SidebarLeft;
    bool        fullscreen_     = false;
    bool        fullscreenSidebar_ = false;
    bool        m_modified      = false;
    bool        m_annotationToolBarVisible = false;
    AnnotationTool m_annotationTool = AnnotationNone;
    QColor      m_annotationColor = QColor(255, 235, 59, 128);
    qreal       m_annotationThickness = 8.0;
    QFont       m_annotationFont;
    qreal       m_annotationFontSize = 14.0;

    // 검색
    QString     m_searchText;
    int         m_searchPage    = 0;
    int         m_searchMatchStart = -1;
    int         m_searchMatchCount = 0;
    int         m_searchResultIndex = -1;
    int         m_searchResultTotal = 0;
    QVector<SearchResult> m_searchHighlights;
    QVector<SearchResult> cachedMatches_;
    bool matchesValid_ = false;
    // 찾기는 scannedFrom_ 쪽부터 앞으로 scannedPages_ 쪽을 훑었고, wrapped_ 개는 처음으로 돌아가 찾은 결과다.
    bool searching_ = false;
    int scannedFrom_ = 0, scannedPages_ = 0;
    qsizetype wrapped_ = 0;
    QList<int> pendingSteps_;
    // 마우스를 움직일 때마다 쪽을 다시 분석하지 않도록 마지막으로 본 쪽의 글자 배치를 열어 둔다.
    mutable FPDF_PAGE textSheet_ = nullptr;
    mutable FPDF_TEXTPAGE textPage_ = nullptr;
    mutable int textPageIndex_ = -1;
    std::optional<QPoint> hoverRetry_;
    int         m_wheelRemainder = 0;

    bool        m_mouseSelecting = false;
    bool        m_annotationDragging = false;
    int         m_annotationAnchorPage = -1;
    QPoint      m_annotationAnchorViewportPos;
    QPointF     m_annotationAnchorPdfPoint;
    QVector<QPointF> m_annotationInkPoints;
    bool        m_dragSelectingText = false;
    int         m_selectionAnchorPage = -1;
    QPoint      m_selectionAnchorViewPos;
    QPoint      m_selectionAnchorViewportPos;
    QString     m_selectedText;
    int         m_selectedTextPage = -1;
    PdfRect     m_selectedTextBounds;
    SelectedImageInfo m_selectedImage;

    QByteArray  m_fileData;     // FPDF_LoadMemDocument 수명 보장용
    std::shared_ptr<class QTemporaryFile> pdfBacking_;
    QByteArray originalHash_;
    std::atomic_int m_openRequestId{0};
    bool        m_closeFileInProgress = false;
};
