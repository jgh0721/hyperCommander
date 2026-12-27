#pragma once

#include "core/QBaseView.h"

#include <QImage>
#include <QFuture>
#include <QJsonObject>
#include "UniqueLibs/document/imageQuality.hpp"
#include "UniqueLibs/document/imageResampler.hpp"
#include <memory>
#include <stop_token>
#include <atomic>
#include <QUndoStack>
#include <QTimer>
#include <QScrollArea>
#include <QLabel>
#include <QPixmap>
#include <QRubberBand>
#include <optional>

class QMenu;

class QImageView : public QBaseView, public hc::document::ImageQualityTarget
{
    Q_OBJECT
    std::shared_ptr<QThreadPool> imagePool_ = hc::document::ImageWorkerPool();

public:
    void LoadContent(const QImage& Image, const QString& Path, bool Traverse,bool DisplayOnly=false);
    void SetNavigationSource(const QString& Path);
    void SetArchiveFolderNavigation(bool Enabled) { archiveFolderNavigation_ = Enabled; }
    void DisplayAnimationFrame(const QImage& Image);
    QImage Content() const;
    QSize ContentSize() const;
    void SetDeferredOriginal(const QByteArray& Bytes, QSize Size);
    QByteArray SerializeContent(const QByteArray& Format = "PNG", int Quality = -1) const;
    void CommitContent();
    bool IsEditing() const { return pendingEdit_; }
    bool IsRendering() const { return (deferred_ && deferred_->watching_) || rendering_ || previewing_ || pendingEdit_ || renderTimer_.isActive() || fitUpdatePending_; }
    bool HasDisplayImage() const { return m_imageLabel && !m_imageLabel->pixmap().isNull(); }
    void CancelWork() { renderTimer_.stop();renderStop_->request_stop();previewStop_->request_stop();editStop_->request_stop(); }
    QString RenderError() const { return renderError_; }
    void SetDisplayFilter(const QString& Filter);
    QString DisplayFilter() const { return filter_; }
    // Screen only: neither editing nor saving uses the adjustment, the comparison or the AI model.
    bool IsBook() const override { return false; }
    QString QualityFilter() const override { return filter_; }
    void SetQualityFilter(const QString& Id) override;
    hc::document::ImageAdjustment Adjustment() const override;
    void SetAdjustment(const hc::document::ImageAdjustment& Value) override;
    hc::document::ImageCompare Compare() const override { return compare_; }
    void SetCompare(hc::document::ImageCompare Value) override;
    hc::document::ImageQualityStatus QualityStatus() const override;
    QImage QualitySample(QSize Size) const override;
    QWidget* SceneViewport() const override { return m_scrollArea->viewport(); }
    QPointF SceneOrigin() const override;
    QList<hc::document::ImageSceneSlice> SceneSlices(const QRectF& Area) const override;
    void ScrollScene(double Distance) override;
    /// Reads the current pixels, unsaved edits included, on any thread. A reduced copy waits for the original.
    std::function<QImage()> ContentReader() const;
    bool ApplyCrop(const QRect& Rect);
    bool ApplyResize(const QSize& Size, const QString& Filter);
    bool ApplyComposite(const QImage& Image, const QRectF& Rect, double Angle);
    bool CanUndo() const { return m_undoStack->canUndo(); }
    bool CanRedo() const { return m_undoStack->canRedo(); }
    enum FitMode   { OriginalSize, FitToWindow, FitWidth, FitHeight, StretchToWindow };
    enum EditTool  { None, Crop, FreeDraw, Rectangle, Ellipse, Arrow, TextTool };
    Q_ENUM(FitMode)
    Q_ENUM(EditTool)

    explicit QImageView(QWidget* parent = nullptr);
    ~QImageView() override;

    // ── QBaseView ──
    bool        openImage(const QImage& image, const QString& title = {});
    bool        openBlankCanvas(const QSize& size = QSize(800, 600),
                                const QColor& fillColor = Qt::white,
                                const QString& title = {});
    bool        openFile(const QString& filePath) override;
    bool        saveFile(const QString& filePath) override;
    void        closeFile() override;
    bool        isModified() const override;
    QStringList supportedExtensions() const override;
    bool        opensFileAsynchronously() const override;
    void        setTheme(Theme theme) override;

    // ── 줌/맞춤 ──
    void    setFitMode(FitMode mode);
    FitMode fitMode() const;
    void    setZoomLevel(qreal pct);
    qreal   zoomLevel() const;
    // Custom zoom relative to the scale on screen, so leaving a fit mode does not jump.
    void    ZoomBy(double Factor);

    // ── 변환 ──
    void rotateClockwise();
    void rotateCounterClockwise();
    void flipHorizontal();
    void flipVertical();

    // ── 편집 도구 ──
    void     setEditTool(EditTool tool);
    EditTool currentEditTool() const;
    bool     canCopy() const override;
    bool     copySelection() override;
    QJsonObject ClipboardContent() const;
    void     setPenColor(const QColor& color);
    void     setPenWidth(int width);
    int      penWidth() const;
    void     setPenStyle(Qt::PenStyle style);
    Qt::PenStyle penStyle() const;
    void     setTextPixelSize(int pixelSize);
    int      textPixelSize() const;
    void     undoEdit();
    void     redoEdit();
    void     cropToSelection();

    // ── 디렉토리 / 슬라이드쇼 ──
    void openDirectory(const QString& dirPath);
    void startSlideshow(int intervalMs = 3000);
    void stopSlideshow();
    void nextImage();
    void previousImage();
    // Folder stepping for the workspace shortcut router; false while composing or editing.
    bool StepImage(int Direction);
    QSize originalImageSize() const;
    qreal displayScalePercent() const;
    QSize SelectionSize() const;
    QString imageFormatName() const;
    QString imageColorDescription() const;
    QPointF imageDpi() const;
    int  imageIndexInDirectory() const;
    int  imageCountInDirectory() const;

    bool saveAs(const QString& filePath, const char* format = nullptr, int quality = -1);
    bool saveFileAs();

    // ── 합성 (Composite) ──
    bool startComposite(const QImage& image);

    // ── Canvas context menu ──
    // Builds the canvas menu; items the host owns are reported through ContextCommand.
    QMenu* CreateContextMenu(QWidget* Parent = nullptr);
    // Check state of the edit mode item in the canvas menu; the host owns the toggle itself.
    void SetEditModeChecked(bool Checked);
    // The surround of an image in full screen, the same in light and dark themes.
    static constexpr QRgb DarkSurround = 0xff14171c;
    void SetDarkSurround(bool Dark);

signals:
    void ArchiveImageStepRequested(int Direction);
    // "image.editMode" or "image.fullscreen" chosen from the canvas menu.
    void ContextCommand(const QString& Id);
    void ContentChanged();
    void imageChanged();
    void imagePresented(bool Final);
    void slideshowStateChanged(bool running);
    void viewStateChanged();

protected:
    void renderPage(QPainter* painter, int pageIndex, const QRectF& rect) override;
    int  pageCount() const override;
    QToolBar* createToolBar() override;

    bool eventFilter(QObject* obj, QEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    struct DeferredOriginal {
        QByteArray bytes_;
        QSize size_;
        QFuture<QImage> result_;
        bool started_=false, watching_=false;
    };
    std::shared_ptr<DeferredOriginal> deferred_;
    bool displayOnly_=false;
    QFuture<QImage> originalFuture() const;
    bool adoptOriginal();
    void requestOriginal();
    QTimer renderTimer_;
    hc::document::ImageRenderRequest renderRequest() const;
    bool startImageEdit(hc::document::ImageRenderRequest Request,const QString& Label);
    bool rendering_ = false, previewing_ = false, pendingEdit_ = false, displayFinal_ = false;
    QString previewKey_, previewRunningKey_, renderRunningKey_;
    QImage previewImage_;
    std::shared_ptr<std::stop_source> previewStop_ = std::make_shared<std::stop_source>();
    std::shared_ptr<std::stop_source> editStop_ = std::make_shared<std::stop_source>();
    QString renderError_;
    std::shared_ptr<std::stop_source> renderStop_ = std::make_shared<std::stop_source>();
    QString filter_ = "auto";
    mutable QString renderedKey_;
    mutable QImage renderedImage_;
    std::uint64_t contentRevision_ = 0, navigationGeneration_ = 0;
    bool directoryLoading_ = false;
    bool archiveFolderNavigation_ = false;
    int pendingDirectorySteps_ = 0;
    std::shared_ptr<std::stop_source> directoryStop_ = std::make_shared<std::stop_source>();
    void pushUndoImage();       // 현재 상태를 Undo 스택에 저장
    void setModifiedState(bool modified);
    void syncModifiedFromHistory();
    // Modified state at the undo stack's clean index (a pasted image starts unsaved).
    bool cleanModified_ = false;
    QImage strokeBefore_;
    std::optional<bool> editModeChecked_;
    void updateDisplay();
    QImage scaledImage() const;
    QImage baseImage() const;
    QImage adjusted(const QImage& Image) const;
    double adjustmentScale() const;
    QImage compared(const QImage& Base, const QImage& Adjusted, const QRect& Tile) const;
    hc::document::ImageCompare compare_ = hc::document::ImageCompare::Adjusted;
    mutable QString adjustedKey_;
    mutable QImage adjustedImage_;
    hc::document::ImageUpscaleState upscaleState(const hc::document::ImageRenderRequest& Request) const;
    QString upscaleKey(const QString& RenderKey) const;
    void startUpscale(hc::document::ImageRenderRequest Request, const QString& Key);
    void trackUpscale(bool Waiting);
    std::shared_ptr<hc::document::ImageUpscaler> upscaler_;
    std::shared_ptr<std::stop_source> upscaleStop_ = std::make_shared<std::stop_source>();
    bool upscaling_ = false, upscaleSlow_ = false, animated_ = false;
    QString upscaleRunningKey_, upscaledKey_, upscaleError_;
    QImage upscaledImage_;
    int upscaledScale_ = 0;
    // The picture on screen is an enlarged one of this size, and of which content.
    QSize shownUpscaled_;
    std::uint64_t shownRevision_ = 0;
    QTimer upscaleTimer_;
    QPoint toImageCoord(const QPoint& widgetPos) const;
    QPoint toWidgetCoord(const QPoint& imagePos) const;
    QPointF toWidgetCoord(const QPointF& imagePos) const;
    QPointF toImageCoord(const QPointF& widgetPos) const;

    // ── 합성 관련 상태 및 처리 ──
    bool m_compositeMode = false;
    QImage m_compositeImage;
    QRectF m_compositeRect;
    double m_compositeRotation = 0.0;

    enum CompositeHandle {
        CompHandleNone, CompHandleMove,
        CompHandleResizeTL, CompHandleResizeTR, CompHandleResizeBL, CompHandleResizeBR,
        CompHandleRotate, CompHandleAccept, CompHandleCancel
    };
    CompositeHandle m_activeCompositeHandle = CompHandleNone;
    QPoint m_compositeDragStartPos;
    QRectF m_compositeDragStartRect;
    double m_compositeDragStartRotation = 0.0;

    void paintCompositeOverlay(QPainter& painter, const QImage& baseImage);
    bool handleCompositeEvent(QEvent* event);
    void finishComposite(bool accept);
    CompositeHandle hitTestCompositeHandles(const QPoint& widgetPos);

    QImage          m_originalImage;
    QImage          m_displayImage;
    QUndoStack*     m_undoStack     = nullptr;

    QScrollArea*    m_scrollArea    = nullptr;
    bool            fitUpdatePending_ = false;
    QLabel*         m_imageLabel    = nullptr;
    QRubberBand*    m_rubberBand    = nullptr;      // Crop 선택 영역

    QStringList     m_dirFiles;
    int             m_dirIndex      = 0;
    QTimer*         m_slideshowTimer= nullptr;
    QString         m_imageFormat;
    std::atomic_int m_openRequestId{0};

    FitMode     m_fitMode   = FitToWindow;
    qreal       m_zoomLevel = 100.0;
    EditTool    m_editTool  = None;
    QColor      m_penColor  = Qt::red;
    int         m_penWidth  = 2;
    Qt::PenStyle m_penStyle = Qt::SolidLine;
    QList<qreal> m_dashPattern{4.0, 2.0};    // Qt::CustomDashLine, in pen widths
    int         m_textPixelSize = 24;
    bool        m_modified  = false;

    QPoint      m_dragStart;        // 그리기/자르기 시작점 (imageLabel 좌표)
    QPoint      m_lastDrawPoint;
    bool        m_drawing = false;
    bool        m_updatingDisplay = false;

    void updateOverlay(const QPoint& curLabelPos);  // 드래그 중 미리보기
};
