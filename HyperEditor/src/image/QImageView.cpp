#include "image/QImageView.h"
#include "UniqueLibs/ProductDefaults_Edit.hpp"

#include "core/ThemeManager.h"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "UniqueLibs/document/imageBook.hpp"
#include "UniqueLibs/document/imageDisplayColor.hpp"
#include "UniqueLibs/document/imagePerformance.hpp"
#include "UniqueLibs/document/imageAsync.hpp"
#include "UniqueLibs/document/imageResolution.hpp"
#include "UniqueLibs/document/imageDecodeCache.hpp"
#include "UniqueLibs/document/imageColor.hpp"
#include "UniqueLibs/document/imageQualityMenus.hpp"
#include "UniqueLibs/document/documentShortcutRegistry.hpp"
#include "core/AppSettings.h"
#include "core/ToolbarIcons.h"
#include "utils/FileLoadHelper.h"

#include <QApplication>
#include <QFutureWatcher>
#include <QtConcurrent>
#include <QBuffer>
#include <QClipboard>
#include <QDateTime>
#include <QPainter>
#include <QPaintEvent>
#include <QActionGroup>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QWheelEvent>
#include <QMouseEvent>
#include <QContextMenuEvent>
#include <QColorDialog>
#include <QImageReader>
#include <QImageWriter>
#include <QInputDialog>
#include <QFormLayout>
#include <QDialogButtonBox>
#include <QSpinBox>
#include <QStorageInfo>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>
#include <QScopedValueRollback>
#include <QSizePolicy>
#include <QThreadPool>
#include <QToolButton>
#include <QVBoxLayout>
#include <QUndoCommand>
#include <QScrollBar>
#include <QShortcut>
#include <cmath>
#include <functional>
#include <algorithm>
#include <optional>
#include <utility>
#include <QVariant>
#include <QPainterPath>
#include <QtMath>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

namespace {

class ImageCanvasLabel final : public QLabel
{
public:
    using QLabel::QLabel;
    std::function<void()> presented_;
    QSize canvasSize_;
    QPointF tileOrigin_;
    QImage source_;
    std::function<void(QImage&)> adjust_;
protected:
    void paintEvent(QPaintEvent* Event) override
    {
        if(pixmap().isNull()){QLabel::paintEvent(Event);return;}
        hc::document::ImageTraceSpan Trace("view.paint",property("imageSource").toString());
        if(canvasSize_.isEmpty()) QLabel::paintEvent(Event);
        else {
            QPainter Painter(this);
            const auto Missing=Event->region().subtracted(QRegion(QRectF(tileOrigin_,pixmap().deviceIndependentSize()).toAlignedRect()));
            if(!Missing.isEmpty()) {
                Painter.save();Painter.setClipRegion(Missing);
                if(adjust_) {
                    // The strip a scroll has just uncovered must not flash without the adjustment.
                    const auto Bounds=Missing.boundingRect();
                    QImage Strip(Bounds.size()*devicePixelRatioF(),QImage::Format_RGBA8888_Premultiplied);
                    Strip.setDevicePixelRatio(devicePixelRatioF());Strip.fill(Qt::transparent);
                    {
                        QPainter Copy(&Strip);Copy.translate(-Bounds.topLeft());
                        Copy.drawImage(QRectF(QPointF(),QSizeF(canvasSize_)),source_);
                    }
                    adjust_(Strip);
                    Painter.drawImage(Bounds.topLeft(),Strip);
                }
                else Painter.drawImage(QRectF(QPointF(),QSizeF(canvasSize_)),source_);
                Painter.restore();
            }
            Painter.drawPixmap(tileOrigin_,pixmap());
        }
        if(presented_)presented_();
    }
};

struct ImageOpenResult {
    bool success = false;
    QString filePath;
    QString errorMessage;
    QString format;
    QImage image;
};

QPen makeDrawingPen(const QColor& color, int width, Qt::PenStyle style, const QList<qreal>& dashPattern)
{
    QPen pen(color, qMax(1, width), style, Qt::RoundCap, Qt::RoundJoin);
    if (style == Qt::CustomDashLine && !dashPattern.isEmpty())
        pen.setDashPattern(dashPattern);
    return pen;
}

// The colour button shows the pen colour itself, as in the edit row mockup.
QIcon colorSwatchIcon(const QColor& color, const QColor& border)
{
    constexpr qreal scale = 2.0;
    QPixmap pixmap(QSize(20, 20) * scale);
    pixmap.setDevicePixelRatio(scale);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(border, 1.0));
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(3.5, 3.5, 13.0, 13.0), 3.0, 3.0);
    painter.end();
    return QIcon(pixmap);
}

// Keys are shown only: the workspace shortcut router owns the bindings.
QKeySequence boundKey(const QJsonObject& bindings, const QString& id)
{
    return QKeySequence::fromString(bindings[id].toString(), QKeySequence::PortableText);
}

QJsonObject shortcutBindings()
{
    using hc::document::DocumentShortcutRegistry;
    AppSettings settings;
    const auto stored = settings.value(QStringLiteral("shortcuts/bindings")).toJsonObject();
    return DocumentShortcutRegistry::Bindings(DocumentShortcutRegistry::Validate(stored).isEmpty() ? stored : QJsonObject{});
}

QString imageFormatText(QImage::Format format, bool hasAlpha)
{
    switch (format) {
        case QImage::Format_Grayscale8:
        case QImage::Format_Indexed8:
            return QObject::tr("Grayscale 8-bit");
        case QImage::Format_RGB32:
        case QImage::Format_RGB888:
        case QImage::Format_BGR888:
        case QImage::Format_RGBX8888:
        case QImage::Format_RGBX64:
            return QObject::tr("RGB %1-bit").arg(QImage(1, 1, format).depth());
        default:
            break;
    }

    if (hasAlpha)
        return QObject::tr("RGBA %1-bit").arg(QImage(1, 1, format).depth());

    return QObject::tr("%1-bit").arg(QImage(1, 1, format).depth());
}

}

// ── Undo Command ──
class ImageEditCommand : public QUndoCommand
{
public:
    ImageEditCommand(QImage* target, const QImage& before, const QImage& after, QString text)
        : QUndoCommand(std::move(text)), m_target(target), m_before(before), m_after(after) {}
    void undo() override { *m_target = m_before; }
    void redo() override { *m_target = m_after; }
private:
    QImage* m_target;
    QImage  m_before, m_after;
};

// ═══════════════════════════════════════════════════════════
QImageView::QImageView(QWidget* parent)
    : QBaseView(parent)
    , m_compositeMode(false)
    , m_compositeRotation(0.0)
    , m_activeCompositeHandle(CompHandleNone)
    , m_compositeDragStartRotation(0.0)
{
    setFocusPolicy(Qt::StrongFocus);
    renderTimer_.setSingleShot(true);renderTimer_.setInterval(16);
    connect(&renderTimer_,&QTimer::timeout,this,&QImageView::updateDisplay);
    connect(&hc::document::ImageUpscaleSettings::Instance(),&hc::document::ImageUpscaleSettings::Changed,this,[this]{
        // Another device or model may work where the last one failed.
        upscaleError_.clear();upscaleStop_->request_stop();
        if(isVisible())updateDisplay();
        emit viewStateChanged();
    });
    // A shorter calculation never shows a message.
    upscaleTimer_.setSingleShot(true);upscaleTimer_.setInterval(300);
    connect(&upscaleTimer_,&QTimer::timeout,this,[this]{upscaleSlow_=true;emit viewStateChanged();});
    m_undoStack = new QUndoStack(this);
    m_undoStack->setUndoLimit(2);
    m_slideshowTimer = new QTimer(this);
    m_penColor = ThemeManager::instance().color(QStringLiteral("image.draw"));

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setObjectName(QStringLiteral("canvasScrollArea"));
    auto* Canvas=new ImageCanvasLabel(this);
    Canvas->presented_=[this]{emit imagePresented(displayFinal_);};
    m_imageLabel = Canvas;
    m_imageLabel->setAlignment(Qt::AlignCenter);
    m_imageLabel->setMouseTracking(true);
    m_imageLabel->installEventFilter(this);  // 마우스 이벤트를 여기서 처리
    m_scrollArea->setWidget(m_imageLabel);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setAlignment(Qt::AlignCenter);
    m_scrollArea->viewport()->installEventFilter(this);  // 스크롤 영역 이벤트도 처리
    for(auto* Bar:{m_scrollArea->horizontalScrollBar(),m_scrollArea->verticalScrollBar()})
        connect(Bar,&QScrollBar::valueChanged,this,[this]{
            if(fitUpdatePending_)return;
            fitUpdatePending_=true;
            QTimer::singleShot(0,this,[this]{fitUpdatePending_=false;updateDisplay();});
        });


    layout()->addWidget(m_scrollArea);

    connect(m_slideshowTimer, &QTimer::timeout, this, &QImageView::nextImage);
    for (const auto& Direction : {std::pair{"image.next", true}, std::pair{"image.previous", false}}) {
        auto* Shortcut = new QShortcut(QKeySequence(hc::defaults::edit::Shortcut(Direction.first)), this);
        Shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(Shortcut, &QShortcut::activated, this, [this, Next = Direction.second] {
            if (m_compositeMode || pendingEdit_) return;
            if (Next) nextImage();
            else previousImage();
        });
    }
}

QImageView::~QImageView() { renderStop_->request_stop();previewStop_->request_stop();directoryStop_->request_stop();editStop_->request_stop();upscaleStop_->request_stop();stopSlideshow(); }

// ═══════════════════════════════════════════════════════════
bool QImageView::openImage(const QImage& image, const QString& title)
{
    if (image.isNull())
        return false;

    stopSlideshow();
    directoryStop_->request_stop();++navigationGeneration_;directoryLoading_=false;pendingDirectorySteps_=0;

    deferred_.reset();animated_=false;
    m_originalImage = image;
    m_displayImage  = image;
    m_filePath.clear();
    m_imageFormat = tr("Clipboard");
    setDisplayTitle(title.isEmpty() ? tr("클립보드 이미지") : title);
    setModifiedState(title.isEmpty() == true);
    m_undoStack->clear();
    m_dirFiles.clear();
    m_dirIndex = 0;
    cleanModified_ = m_modified;
    strokeBefore_ = {};

    if (isVisible()) {
        updateDisplay();
    } else {
        QMetaObject::invokeMethod(this, &QImageView::updateDisplay, Qt::QueuedConnection);
    }

    emit titleChanged(this->title());
    emit imageChanged();
    updateCopyAvailability();
    return true;
}

bool QImageView::openBlankCanvas(const QSize& size, const QColor& fillColor, const QString& title)
{
    const QSize effectiveSize = size.expandedTo(QSize(1, 1));
    QImage canvas(effectiveSize, QImage::Format_RGB32);
    if (canvas.isNull())
        return false;

    canvas.fill(fillColor);

    if (!openImage(canvas, title.isEmpty() ? tr("제목없음") : title))
        return false;

    m_imageFormat = tr("캔버스");
    return true;
}

// ═══════════════════════════════════════════════════════════
bool QImageView::openFile(const QString& filePath)
{
    Q_UNUSED(filePath);
    return false;
}

bool QImageView::saveFile(const QString& filePath)
{
    Q_UNUSED(filePath);
    return false;
}

bool QImageView::saveFileAs()
{
    emit SaveRequested(); return false;
}

void QImageView::closeFile()
{
    directoryStop_->request_stop();++navigationGeneration_;directoryLoading_=false;pendingDirectorySteps_=0;
    m_openRequestId.fetch_add(1);
    endLoading();
    deferred_.reset();m_originalImage = {}; m_displayImage = {};
    m_filePath.clear(); setModifiedState(false);
    cleanModified_ = false; strokeBefore_ = {};
    m_imageFormat.clear();
    setDisplayTitle({});
    m_dirFiles.clear();
    m_dirIndex = 0;
    m_undoStack->clear(); m_imageLabel->clear();
    auto* Canvas=static_cast<ImageCanvasLabel*>(m_imageLabel);
    Canvas->source_={};Canvas->canvasSize_={};Canvas->tileOrigin_={};
    renderTimer_.stop();
    stopSlideshow();
    emit fileClosed();
    updateCopyAvailability();
}

bool QImageView::isModified() const { return m_modified; }
QStringList QImageView::supportedExtensions() const
{
    return hc::document::ImageExtensions();
}

bool QImageView::opensFileAsynchronously() const
{
    return true;
}

void QImageView::setTheme(Theme theme)
{
    QBaseView::setTheme(theme);
    updateDisplay();
}

// ═══════════════════════════════════════════════════════════
// 줌/맞춤
void QImageView::setFitMode(FitMode mode) { m_fitMode = mode; if(mode!=FitToWindow)requestOriginal(); if (!renderTimer_.isActive()) renderTimer_.start(); emit viewStateChanged(); }
QImageView::FitMode QImageView::fitMode() const { return m_fitMode; }
void QImageView::setZoomLevel(qreal pct)  { m_zoomLevel = qBound(10.0, pct, 1600.0); m_fitMode = OriginalSize; requestOriginal(); if (!renderTimer_.isActive()) renderTimer_.start(); emit viewStateChanged(); }
qreal QImageView::zoomLevel() const       { return m_zoomLevel; }
void QImageView::ZoomBy(double Factor)
{
    if (!(Factor > 0.0)) return;
    // A fit mode keeps an unrelated stored level; continue from the scale on screen instead.
    const qreal Base = m_fitMode == OriginalSize ? m_zoomLevel : displayScalePercent();
    setZoomLevel(Base * Factor);
}

bool QImageView::canCopy() const
{
    return !m_displayImage.isNull();
}

bool QImageView::copySelection()
{
    if(ClipboardRestricted()){emit ClipboardRequested("copy");return true;}
    if (!canCopy())
        return false;

    if (auto* clipboard = QApplication::clipboard()) {
        const auto Full=Content();if(Full.isNull())return false;
        clipboard->setImage(Full);
        return true;
    }
    return false;
}

// ── Undo 헬퍼 ──
void QImageView::pushUndoImage()
{
    QImage before = m_displayImage;
    // 편집 후 명령을 push — 호출자가 m_displayImage를 변경한 후 push해야 하므로
    // 실제 사용: before 저장 → 편집 → pushUndoImage에서 after로 현재 이미지 캡처
    // 여기선 간소화: 호출 전의 이미지를 저장
    // (실제로는 편집 전에 호출)
}

void QImageView::rotateClockwise()
{
    if(!adoptOriginal())return;
    QImage before = m_displayImage;
    QTransform t; t.rotate(90);
    m_displayImage = m_displayImage.transformed(t);
    m_undoStack->push(new ImageEditCommand(&m_displayImage, before, m_displayImage, "Rotate 90°"));
    setModifiedState(true);
    updateDisplay();
}

void QImageView::rotateCounterClockwise()
{
    if(!adoptOriginal())return;
    QImage before = m_displayImage;
    QTransform t; t.rotate(-90);
    m_displayImage = m_displayImage.transformed(t);
    m_undoStack->push(new ImageEditCommand(&m_displayImage, before, m_displayImage, "Rotate -90°"));
    setModifiedState(true);
    updateDisplay();
}

void QImageView::flipHorizontal()
{
    if(!adoptOriginal())return;
    QImage before = m_displayImage;
    m_displayImage = m_displayImage.mirrored(true, false);
    m_undoStack->push(new ImageEditCommand(&m_displayImage, before, m_displayImage, "Flip H"));
    setModifiedState(true);
    updateDisplay();
}

void QImageView::flipVertical()
{
    if(!adoptOriginal())return;
    QImage before = m_displayImage;
    m_displayImage = m_displayImage.mirrored(false, true);
    m_undoStack->push(new ImageEditCommand(&m_displayImage, before, m_displayImage, "Flip V"));
    setModifiedState(true);
    updateDisplay();
}

void QImageView::setEditTool(EditTool tool)
{
    if(tool!=None && !adoptOriginal())return;
    m_editTool = tool;
    if (tool == Crop || tool == FreeDraw || tool == Rectangle || tool == Ellipse || tool == Arrow)
        m_imageLabel->setCursor(Qt::CrossCursor);
    else
        m_imageLabel->setCursor(Qt::ArrowCursor);
    // Crop 선택 해제
    if (m_rubberBand) m_rubberBand->hide();
    updateDisplay();
    emit viewStateChanged();
}

QImageView::EditTool QImageView::currentEditTool() const { return m_editTool; }
// Setters report through viewStateChanged so the edit row shows values set from elsewhere.
void QImageView::setPenColor(const QColor& c)
{
    if (!c.isValid() || c == m_penColor) return;
    m_penColor = c;
    emit viewStateChanged();
}

void QImageView::setPenWidth(int w)
{
    const int Width = qBound(1, w, 50);
    if (Width == m_penWidth) return;
    m_penWidth = Width;
    emit viewStateChanged();
}
int QImageView::penWidth() const              { return m_penWidth; }
void QImageView::setPenStyle(Qt::PenStyle s)
{
    if (s == m_penStyle) return;
    m_penStyle = s;
    emit viewStateChanged();
}
Qt::PenStyle QImageView::penStyle() const     { return m_penStyle; }
void QImageView::setTextPixelSize(int size)
{
    const int Size = qBound(8, size, 256);
    if (Size == m_textPixelSize) return;
    m_textPixelSize = Size;
    emit viewStateChanged();
}
int QImageView::textPixelSize() const         { return m_textPixelSize; }

void QImageView::undoEdit()
{
    // An empty history must not mark the image as edited.
    if (!m_undoStack->canUndo()) return;
    m_undoStack->undo();
    syncModifiedFromHistory();
    updateDisplay();
}

void QImageView::redoEdit()
{
    if (!m_undoStack->canRedo()) return;
    m_undoStack->redo();
    syncModifiedFromHistory();
    updateDisplay();
}

void QImageView::syncModifiedFromHistory()
{
    // Back at the save point the pixels equal the saved image again.
    setModifiedState(cleanModified_ || !m_undoStack->isClean());
}

void QImageView::cropToSelection()
{
    if (!m_rubberBand || !m_rubberBand->isVisible()) return;

    QRect selRect = m_rubberBand->geometry();
    // 위젯 좌표 → 이미지 좌표
    QPoint tl = toImageCoord(m_imageLabel->mapFrom(m_scrollArea->viewport(), selRect.topLeft()));
    QPoint br = toImageCoord(m_imageLabel->mapFrom(m_scrollArea->viewport(), selRect.bottomRight()));
    QRect imgRect = QRect(tl, br).normalized().intersected(m_displayImage.rect());

    if (imgRect.isEmpty()) return;

    QImage before = m_displayImage;
    m_displayImage = m_displayImage.copy(imgRect);
    m_undoStack->push(new ImageEditCommand(&m_displayImage, before, m_displayImage, "Crop"));
    setModifiedState(true);
    m_rubberBand->hide();
    updateDisplay();
}

QPoint QImageView::toImageCoord(const QPoint& labelPos) const
{
    const QPixmap pm = m_imageLabel->pixmap();
    if (pm.isNull() || m_displayImage.isNull())
        return labelPos;

    const QSize labelSz = m_imageLabel->size();
    const auto* Canvas=static_cast<const ImageCanvasLabel*>(m_imageLabel);
    const QSize pmSz = Canvas->canvasSize_.isEmpty()?pm.size()/pm.devicePixelRatio():Canvas->canvasSize_;

    const int offsetX = (labelSz.width()  - pmSz.width())  / 2;
    const int offsetY = (labelSz.height() - pmSz.height()) / 2;

    const qreal pxInPm = labelPos.x() - offsetX;
    const qreal pyInPm = labelPos.y() - offsetY;

    const qreal sx = static_cast<qreal>(m_displayImage.width())  / pmSz.width();
    const qreal sy = static_cast<qreal>(m_displayImage.height()) / pmSz.height();

    return QPoint(static_cast<int>(pxInPm * sx),
                  static_cast<int>(pyInPm * sy));
}

QPointF QImageView::toImageCoord(const QPointF& labelPos) const
{
    const QPixmap pm = m_imageLabel->pixmap();
    if (pm.isNull() || m_displayImage.isNull())
        return labelPos;

    const QSize labelSz = m_imageLabel->size();
    const auto* Canvas=static_cast<const ImageCanvasLabel*>(m_imageLabel);
    const QSize pmSz = Canvas->canvasSize_.isEmpty()?pm.size()/pm.devicePixelRatio():Canvas->canvasSize_;

    const int offsetX = (labelSz.width()  - pmSz.width())  / 2;
    const int offsetY = (labelSz.height() - pmSz.height()) / 2;

    const qreal pxInPm = labelPos.x() - offsetX;
    const qreal pyInPm = labelPos.y() - offsetY;

    const qreal sx = static_cast<qreal>(m_displayImage.width())  / pmSz.width();
    const qreal sy = static_cast<qreal>(m_displayImage.height()) / pmSz.height();

    return QPointF(pxInPm * sx, pyInPm * sy);
}

QPoint QImageView::toWidgetCoord(const QPoint& imagePos) const
{
    const QPixmap pm = m_imageLabel->pixmap();
    if (pm.isNull() || m_displayImage.isNull() || m_displayImage.width() == 0 || m_displayImage.height() == 0)
        return imagePos;

    const QSize labelSz = m_imageLabel->size();
    const auto* Canvas=static_cast<const ImageCanvasLabel*>(m_imageLabel);
    const QSize pmSz = Canvas->canvasSize_.isEmpty()?pm.size()/pm.devicePixelRatio():Canvas->canvasSize_;

    const int offsetX = (labelSz.width()  - pmSz.width())  / 2;
    const int offsetY = (labelSz.height() - pmSz.height()) / 2;

    const qreal sx = static_cast<qreal>(pmSz.width()) / m_displayImage.width();
    const qreal sy = static_cast<qreal>(pmSz.height()) / m_displayImage.height();

    return QPoint(static_cast<int>(imagePos.x() * sx) + offsetX,
                  static_cast<int>(imagePos.y() * sy) + offsetY);
}

QPointF QImageView::toWidgetCoord(const QPointF& imagePos) const
{
    const QPixmap pm = m_imageLabel->pixmap();
    if (pm.isNull() || m_displayImage.isNull() || m_displayImage.width() == 0 || m_displayImage.height() == 0)
        return imagePos;

    const QSize labelSz = m_imageLabel->size();
    const auto* Canvas=static_cast<const ImageCanvasLabel*>(m_imageLabel);
    const QSize pmSz = Canvas->canvasSize_.isEmpty()?pm.size()/pm.devicePixelRatio():Canvas->canvasSize_;

    const int offsetX = (labelSz.width()  - pmSz.width())  / 2;
    const int offsetY = (labelSz.height() - pmSz.height()) / 2;

    const qreal sx = static_cast<qreal>(pmSz.width()) / m_displayImage.width();
    const qreal sy = static_cast<qreal>(pmSz.height()) / m_displayImage.height();

    return QPointF(imagePos.x() * sx + offsetX, imagePos.y() * sy + offsetY);
}

// ═══════════════════════════════════════════════════════════
// 디렉토리 / 슬라이드쇼
// ═══════════════════════════════════════════════════════════
void QImageView::openDirectory(const QString& dirPath)
{
    QDir dir(dirPath);
    QStringList filters;
    for (const auto& ext : supportedExtensions()) filters << QStringLiteral("*.%1").arg(ext);
    dir.setNameFilters(filters); dir.setSorting(QDir::Name);
    m_dirFiles.clear();
    for (const auto& fi : dir.entryInfoList(QDir::Files))
        m_dirFiles.append(fi.absoluteFilePath());
}
namespace
{
    // Adding, deleting and renaming a file changes the last write time of its folder, so an unchanged time
    // means an unchanged list. Empty when the volume does not keep it (FAT, exFAT) or the last change is too
    // recent for a volume with coarse times.
    std::optional<qint64> FolderRevision(const QString& Directory)
    {
        const QFileInfo Info(Directory);const auto Changed=Info.lastModified();
        const auto Volume=QStorageInfo(Directory).fileSystemType().toUpper();
        if(!Changed.isValid()||(Volume!="NTFS"&&Volume!="REFS"))return {};
        constexpr qint64 SettledMs=3000;
        if(Changed.msecsTo(QDateTime::currentDateTime())<SettledMs)return {};
        return Changed.toMSecsSinceEpoch();
    }
}
void QImageView::SetNavigationSource(const QString& Path)
{
    struct Catalog { QStringList files_;std::chrono::steady_clock::time_point time_;std::optional<qint64> revision_;int last_=-1,direction_=0; };
    struct Catalogs { QMutex mutex_;QCache<QString,Catalog> values_{16}; };
    static const auto Shared=std::make_shared<Catalogs>();
    m_dirFiles.clear();m_dirIndex=0;directoryLoading_=false;pendingDirectorySteps_=0;directoryStop_->request_stop();directoryStop_=std::make_shared<std::stop_source>();
    const auto Generation=++navigationGeneration_;const QFileInfo Source(Path);
    if(!supportedExtensions().contains(Source.suffix(),Qt::CaseInsensitive))return;
    const auto Directory=Source.absolutePath(),Current=Source.absoluteFilePath();
    const auto Stop=directoryStop_;const auto Cache=Shared;
    auto Apply=[this,Current,Stop,Cache,Directory](QStringList Files){
        directoryLoading_=false;
        m_dirFiles=std::move(Files);int At=-1;for(int I=0;I<m_dirFiles.size();++I)if(m_dirFiles[I].compare(Current,Qt::CaseInsensitive)==0){At=I;break;}m_dirIndex=std::max(0,At);
        int Direction=0;
        {
            QMutexLocker Guard(&Cache->mutex_);
            if(auto* Item=Cache->values_.object(Directory);Item&&At>=0){
                // Every opened image can have its own view, so the shared list remembers which way they went.
                const int Count=m_dirFiles.size(),Step=Item->last_<0?0:(At-Item->last_+Count)%Count;
                constexpr int NearSteps=3;
                if(Step)Item->direction_=Step<=NearSteps&&Step*2<=Count?1:Count-Step<=NearSteps?-1:0;
                Item->last_=At;Direction=Item->direction_;
            }
        }
        if(At>=0&&m_dirFiles.size()>1){
            const int Count=m_dirFiles.size();const bool Remote=Current.startsWith("\\\\")||Current.startsWith("//");
            const auto Near=[&](int Offset){return m_dirFiles[((At+Offset)%Count+Count)%Count];};
            // While moving one way the next two are useful; otherwise either neighbour can follow.
            QStringList Neighbours{Near(Direction<0?-1:1)};
            if(!Remote&&Count>2)Neighbours.append(Near(Direction?2*Direction:-1));
            hc::document::ImageDecodeCache::Prefetch(Neighbours,Stop->get_token(),imagePool_.get(),
                displayOnly_ ? (m_scrollArea->viewport()->size()*devicePixelRatioF()).expandedTo(QSize(256,256)) : QSize{});
        }
        const auto Steps=std::exchange(pendingDirectorySteps_,0);
        if(Steps&&At>=0&&!m_dirFiles.isEmpty()){const int Count=m_dirFiles.size();const int Next=((At+Steps)%Count+Count)%Count;emit OpenRequested(m_dirFiles[Next]);}
        emit viewStateChanged();
    };
    std::optional<QStringList> Existing;std::optional<qint64> Known;bool Fresh=false;
    {QMutexLocker Guard(&Cache->mutex_);if(const auto* Item=Cache->values_.object(Directory)){
        Fresh=std::chrono::steady_clock::now()-Item->time_<std::chrono::seconds(2);
        Known=Item->revision_;if(Fresh||Known)Existing=Item->files_;}}
    if(Existing&&Fresh){Apply(std::move(*Existing));return;}
    directoryLoading_=true;
    auto* Watcher=new QFutureWatcher<QStringList>(this);
    connect(Watcher,&QFutureWatcherBase::finished,this,[this,Watcher,Generation,Apply]{
        const auto Files=Watcher->result();hc::document::DeleteCompletedImageWork(Watcher);if(Generation==navigationGeneration_)Apply(Files);
    });
    const auto Extensions=supportedExtensions();
    Watcher->setFuture(QtConcurrent::run(imagePool_.get(),[Directory,Extensions,Cache,Stop,Known,Existing]{
        hc::document::ImageTraceSpan Trace("image.catalog",Directory);QStringList Files,Patterns;
        if(Stop->stop_requested())return Files;
        // Read before listing: a change during the listing then leaves an outdated revision, never a wrong one.
        const auto Revision=FolderRevision(Directory);
        if(Existing&&Known&&Revision==Known){
            QMutexLocker Guard(&Cache->mutex_);
            if(auto* Item=Cache->values_.object(Directory))Item->time_=std::chrono::steady_clock::now();
            return *Existing;
        }
        for(const auto& Ext:Extensions)Patterns.append("*."+Ext);
        QDir Dir(Directory);Dir.setNameFilters(Patterns);Dir.setSorting(QDir::Name);
        for(const auto& Entry:Dir.entryInfoList(QDir::Files)){if(Stop->stop_requested())return QStringList{};Files.append(Entry.absoluteFilePath());}
        {QMutexLocker Guard(&Cache->mutex_);
            auto* Next=new Catalog{Files,std::chrono::steady_clock::now(),Revision};
            if(const auto* Item=Cache->values_.object(Directory)){Next->direction_=Item->direction_;Next->last_=Item->files_==Files?Item->last_:-1;}
            Cache->values_.insert(Directory,Next);}
        return Files;
    }));
}
void QImageView::startSlideshow(int ms)
{
    if (m_dirFiles.isEmpty())
        return;

    m_slideshowTimer->start(ms);
    emit slideshowStateChanged(true);
}
void QImageView::stopSlideshow()         { m_slideshowTimer->stop(); emit slideshowStateChanged(false); }
bool QImageView::StepImage(int Direction)
{
    if (m_compositeMode || pendingEdit_) return false;
    if (Direction > 0) nextImage(); else previousImage();
    return true;
}
void QImageView::nextImage()
{
    if (archiveFolderNavigation_) { emit ArchiveImageStepRequested(1); return; }
    if(m_dirFiles.isEmpty()&&directoryLoading_){pendingDirectorySteps_=std::clamp(pendingDirectorySteps_+1,-1000000,1000000);return;}
    if (!m_dirFiles.isEmpty()) emit OpenRequested(m_dirFiles[(m_dirIndex+1)%m_dirFiles.size()]);
}

void QImageView::previousImage()
{
    if (archiveFolderNavigation_) { emit ArchiveImageStepRequested(-1); return; }
    if(m_dirFiles.isEmpty()&&directoryLoading_){pendingDirectorySteps_=std::clamp(pendingDirectorySteps_-1,-1000000,1000000);return;}
    if (!m_dirFiles.isEmpty()) emit OpenRequested(m_dirFiles[(m_dirIndex-1+m_dirFiles.size())%m_dirFiles.size()]);
}
QSize QImageView::originalImageSize() const { return deferred_?deferred_->size_:m_originalImage.size(); }
int  QImageView::imageIndexInDirectory() const { return m_dirIndex; }
int  QImageView::imageCountInDirectory() const { return static_cast<int>(m_dirFiles.size()); }

qreal QImageView::displayScalePercent() const
{
    if (m_displayImage.isNull())
        return 100.0;

    if (m_fitMode == OriginalSize)
        return m_zoomLevel;

    // Match 100% original-size pixel mapping without depending on a pending preview.
    if(!m_scrollArea)return 100.0;
    return double(renderRequest().outputSize_.width()) / ContentSize().width() * 100.0;
}

QSize QImageView::SelectionSize() const
{
    if(!m_rubberBand || !m_rubberBand->isVisible() || m_displayImage.isNull())return {};
    const auto Rect=m_rubberBand->geometry();
    const auto First=toImageCoord(m_imageLabel->mapFrom(m_scrollArea->viewport(),Rect.topLeft()));
    const auto Last=toImageCoord(m_imageLabel->mapFrom(m_scrollArea->viewport(),Rect.bottomRight()));
    return QRect(First,Last).normalized().intersected(m_displayImage.rect()).size();
}
QString QImageView::imageFormatName() const
{
    if (!m_imageFormat.isEmpty())
        return m_imageFormat;
    return m_filePath.isEmpty() ? tr("Unknown") : QFileInfo(m_filePath).suffix().toUpper();
}

QString QImageView::imageColorDescription() const
{
    if (m_originalImage.isNull())
        return tr("Unknown");

    return imageFormatText(m_originalImage.format(), m_originalImage.hasAlphaChannel());
}

QPointF QImageView::imageDpi() const
{
    if (m_originalImage.isNull())
        return {};

    constexpr qreal dpmToDpi = 0.0254;
    const qreal dpiX = m_originalImage.dotsPerMeterX() > 0 ? m_originalImage.dotsPerMeterX() * dpmToDpi : 0.0;
    const qreal dpiY = m_originalImage.dotsPerMeterY() > 0 ? m_originalImage.dotsPerMeterY() * dpmToDpi : 0.0;
    return QPointF(dpiX, dpiY);
}

bool QImageView::saveAs(const QString& filePath, const char* format, int quality)
{
    Q_UNUSED(filePath); Q_UNUSED(format); Q_UNUSED(quality); emit SaveRequested(); return false;
}

void QImageView::setModifiedState(bool modified)
{
    ++contentRevision_; renderedKey_.clear();renderError_.clear();renderStop_->request_stop();upscaleStop_->request_stop();upscaleError_.clear();
    m_modified = modified;
    emit modifiedChanged(m_modified);
    emit ContentChanged();
}

// ═══════════════════════════════════════════════════════════
QImage QImageView::baseImage() const
{
    if(m_displayImage.isNull()||!m_scrollArea)return {};
    auto Request=renderRequest();Request.targetColor_=hc::document::ImageDisplayColorSpace(screen());const auto Key=hc::document::ImageCacheKey(contentRevision_,Request,devicePixelRatioF());
    if(!upscaledImage_.isNull()&&upscaledKey_==upscaleKey(Key)&&upscaleState(Request)==hc::document::ImageUpscaleState::Pending)return upscaledImage_;
    if(Key==renderedKey_&&!renderedImage_.isNull())return renderedImage_;
    Request.filter_="preview";
    if(hc::document::ImageCacheKey(contentRevision_,Request,devicePixelRatioF())==previewKey_)return previewImage_;
    return m_displayImage;
}
QImage QImageView::scaledImage() const { return adjusted(baseImage()); }
hc::document::ImageAdjustment QImageView::Adjustment() const { return hc::document::WindowImageAdjustment(this); }
void QImageView::SetAdjustment(const hc::document::ImageAdjustment& Value)
{
    const auto Next=Value.Bounded();
    if(Adjustment()==Next)return;
    hc::document::SetWindowImageAdjustment(this,Next);
    updateDisplay();emit viewStateChanged();
}
void QImageView::SetCompare(hc::document::ImageCompare Value)
{
    if(compare_==Value)return;
    compare_=Value;updateDisplay();emit viewStateChanged();
}
double QImageView::adjustmentScale() const
{
    const auto Original=ContentSize();
    return qMax(devicePixelRatioF(),double(renderRequest().outputSize_.width())/qMax(1,Original.width()));
}
QImage QImageView::adjusted(const QImage& Image) const
{
    const auto Value=Adjustment();
    if(Value.IsNeutral()||Image.isNull())return Image;
    const auto Key=QString::number(Image.cacheKey())+':'+Value.Key();
    if(Key!=adjustedKey_){auto Copy=Image;Value.Apply(Copy,adjustmentScale(),true);adjustedImage_=Copy;adjustedKey_=Key;}
    return adjustedImage_;
}
QImage QImageView::compared(const QImage& Base,const QImage& Adjusted,const QRect& Tile) const
{
    using hc::document::ImageCompare;
    if(compare_==ImageCompare::Adjusted||Adjustment().IsNeutral())return Adjusted;
    if(compare_==ImageCompare::Original)return Base;
    // The line stays in the middle of what is visible.
    const auto Size=Adjusted.deviceIndependentSize();
    const double Viewport=m_scrollArea->viewport()->width(),Origin=Tile.x()/devicePixelRatioF();
    const double Whole=Tile.isEmpty()?Size.width():renderRequest().outputSize_.width()/devicePixelRatioF();
    const double Middle=(m_fitMode==OriginalSize||!Tile.isEmpty())&&Whole>Viewport?m_scrollArea->horizontalScrollBar()->value()+Viewport/2-Origin:Whole/2-Origin;
    auto Mixed=Adjusted.copy();
    QPainter Painter(&Mixed);
    Painter.setCompositionMode(QPainter::CompositionMode_Source);
    Painter.setClipRect(QRectF(0,0,Middle,Size.height()));Painter.drawImage(0,0,Base);
    Painter.setClipping(false);Painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    const double Half=qMax(1.,qMin(Middle,Size.width()-Middle));
    const double Top=Tile.isEmpty()?0:qMax(0.,m_scrollArea->verticalScrollBar()->value()-Tile.y()/devicePixelRatioF());
    hc::document::PaintImageCompareLine(Painter,QRectF(Middle-Half,Top,2*Half,Size.height()-Top));
    return Mixed;
}
hc::document::ImageUpscaleState QImageView::upscaleState(const hc::document::ImageRenderRequest& Request) const
{
    using hc::document::ImageUpscaleState;
    if(!hc::document::ImageUpscaleSettings::Instance().Enabled(false))return ImageUpscaleState::Off;
    if(animated_)return ImageUpscaleState::Animated;
    const auto Original=ContentSize();
    // Rounding to whole pixels is not an enlargement.
    if(Request.outputSize_.width()<=Original.width()*1.01||Request.outputSize_.height()<=Original.height()*1.01)return ImageUpscaleState::LargeEnough;
    if(filter_==QLatin1String("pixels"))return ImageUpscaleState::Pixels;
    if(m_editTool!=None||m_compositeMode||pendingEdit_)return ImageUpscaleState::Editing;
    return upscaleError_.isEmpty()?ImageUpscaleState::Pending:hc::document::ImageUpscaleErrorState(upscaleError_);
}
QString QImageView::upscaleKey(const QString& RenderKey) const
{
    const auto& Options=hc::document::ImageUpscaleSettings::Instance().Options();
    return RenderKey+':'+Options.Key()+':'+Options.device_;
}
void QImageView::trackUpscale(bool Waiting)
{
    if(Waiting){if(!upscaleTimer_.isActive()&&!upscaleSlow_)upscaleTimer_.start();return;}
    upscaleTimer_.stop();upscaleSlow_=false;
}
void QImageView::startUpscale(hc::document::ImageRenderRequest Request,const QString& Key)
{
    trackUpscale(true);
    if(upscaling_){if(Key!=upscaleRunningKey_)upscaleStop_->request_stop();return;}
    if(deferred_)return; // The original is on its way.
    if(!upscaler_)upscaler_=hc::document::ImageUpscaler::Shared();
    upscaling_=true;upscaleRunningKey_=Key;upscaleStop_=std::make_shared<std::stop_source>();Request.stop_=upscaleStop_->get_token();
    const auto Revision=contentRevision_;
    auto* Watcher=new QFutureWatcher<hc::document::ImageUpscaleResult>(this);
    connect(Watcher,&QFutureWatcherBase::finished,this,[this,Watcher,Key,Revision]{
        const auto Result=Watcher->result();hc::document::DeleteCompletedImageWork(Watcher);upscaling_=false;
        if(Result.error_.isEmpty()){upscaledKey_=Key;upscaledImage_=Result.image_;upscaledScale_=Result.scale_;}
        else if(Result.error_!=QLatin1String("image-upscale-cancelled")&&Result.error_!=QLatin1String("image-render-cancelled")&&Revision==contentRevision_){
            upscaleError_=Result.error_;trackUpscale(false);
            if(hc::document::ImageUpscaleErrorState(upscaleError_)==hc::document::ImageUpscaleState::EngineMissing)hc::document::ImageUpscaleRuntime::Instance().Ensure();
        }
        if(!m_displayImage.isNull()&&!pendingEdit_)updateDisplay();
        emit viewStateChanged();
    });
    // The view owns the upscaler; it waits for this job before it goes.
    Watcher->setFuture(QtConcurrent::run(upscaler_->Pool(),[Upscaler=upscaler_.get(),Request,Dpr=devicePixelRatioF(),Options=hc::document::ImageUpscaleSettings::Instance().Options()]{
        auto Result=Upscaler->Render(Request,Options);Result.image_.setDevicePixelRatio(Dpr);return Result;
    }));
}
hc::document::ImageQualityStatus QImageView::QualityStatus() const
{
    using hc::document::ImageUpscaleState;
    hc::document::ImageQualityStatus Status;Status.filter_=filter_;
    if(m_displayImage.isNull()||!m_scrollArea)return Status;
    const auto Request=renderRequest();
    Status.source_=ContentSize();Status.output_=Request.outputSize_;Status.upscale_=upscaleState(Request);
    if(Status.upscale_==ImageUpscaleState::Pending){
        if(shownUpscaled_==Request.outputSize_&&shownRevision_==contentRevision_){Status.upscale_=ImageUpscaleState::Applied;Status.scale_=upscaledScale_;}
        else if(upscaleSlow_)Status.upscale_=ImageUpscaleState::Working;
    }
    const auto Enlarged=Status.source_*qMax(1,Status.scale_);
    Status.applied_=hc::document::ImageFilterRegistry::Resolve(filter_,QTransform::fromScale(double(Status.output_.width())/Enlarged.width(),
        double(Status.output_.height())/Enlarged.height()),Enlarged).label_;
    return Status;
}
QImage QImageView::QualitySample(QSize Size) const
{
    const auto Image=Content();if(Image.isNull())return {};
    const auto Output=QSizeF(renderRequest().outputSize_)/devicePixelRatioF();
    const auto Viewport=QSizeF(m_scrollArea->viewport()->size());
    const auto Middle=[](double Whole,double View,int Scroll,int Pixels){return Whole<=View?Pixels/2:qRound((Scroll+View/2)*Pixels/Whole);};
    QRect Part(QPoint(),Size.boundedTo(Image.size()));
    Part.moveCenter({Middle(Output.width(),Viewport.width(),m_scrollArea->horizontalScrollBar()->value(),Image.width()),
                     Middle(Output.height(),Viewport.height(),m_scrollArea->verticalScrollBar()->value(),Image.height())});
    Part.moveLeft(qBound(0,Part.left(),Image.width()-Part.width()));Part.moveTop(qBound(0,Part.top(),Image.height()-Part.height()));
    return Image.copy(Part);
}
QPointF QImageView::SceneOrigin() const
{
    return {double(m_scrollArea->horizontalScrollBar()->value()),double(m_scrollArea->verticalScrollBar()->value())};
}
QList<hc::document::ImageSceneSlice> QImageView::SceneSlices(const QRectF& Area) const
{
    const auto Pixels=ContentSize();if(m_displayImage.isNull()||Pixels.isEmpty())return {};
    // The canvas centres the picture when it is smaller than the area around it.
    const auto Size=QSizeF(renderRequest().outputSize_)/devicePixelRatioF();
    QRectF Picture(QPointF(m_imageLabel->mapTo(m_scrollArea->viewport(),QPoint())),QSizeF(m_imageLabel->size()));
    Picture=QRectF(Picture.center()-QPointF(Size.width()/2,Size.height()/2),Size).translated(SceneOrigin());
    const auto Shown=Picture.intersected(Area);if(Shown.isEmpty())return {};
    const double X=Pixels.width()/Size.width(),Y=Pixels.height()/Size.height();
    const auto Offset=Shown.translated(-Picture.topLeft());
    const QPoint First(qRound(Offset.left()*X),qRound(Offset.top()*Y)),Last(qRound(Offset.right()*X),qRound(Offset.bottom()*Y));
    const auto Source=QRect(First,Last-QPoint(1,1)).intersected(QRect(QPoint(),Pixels));
    return Source.isEmpty()?QList<hc::document::ImageSceneSlice>{}:QList<hc::document::ImageSceneSlice>{{0,Source,Shown}};
}
void QImageView::ScrollScene(double Distance)
{
    auto* Bar=m_scrollArea->verticalScrollBar();Bar->setValue(Bar->value()+qRound(Distance));
}
std::function<QImage()> QImageView::ContentReader() const
{
    if(deferred_)return [Future=originalFuture()]{return Future.result();};
    return [Image=m_displayImage]{return Image;};
}
void QImageView::showEvent(QShowEvent* Event)
{
    QBaseView::showEvent(Event);
    // Another image of this window may have changed the filter or the adjustment, or the menu the AI setting.
    if(const auto Filter=hc::document::WindowImageFilter(this);!Filter.isEmpty())SetDisplayFilter(Filter);
    if(!m_displayImage.isNull()&&!renderTimer_.isActive())renderTimer_.start();
}

void QImageView::updateDisplay()
{
    if (m_updatingDisplay || m_displayImage.isNull() || !m_scrollArea || !m_imageLabel) return;
    QScopedValueRollback<bool> guard(m_updatingDisplay, true);

    hc::document::ImageTraceSpan DisplayTrace("view.publish");
    auto Request=renderRequest();Request.targetColor_=hc::document::ImageDisplayColorSpace(screen());const auto Key=hc::document::ImageCacheKey(contentRevision_,Request,devicePixelRatioF());
    Request.traceSource_=m_filePath;
    // The reduced copy keeps twice the screen's pixels. Read the original once a larger window has used that up.
    constexpr double Reserve=hc::document::DisplayDecodeReserve*.75;
    if(deferred_ && Request.outputSize_.width()*Reserve>m_displayImage.width()+1 && Request.outputSize_.height()*Reserve>m_displayImage.height()+1)requestOriginal();
    const bool Upscale=upscaleState(Request)==hc::document::ImageUpscaleState::Pending;
    const auto UpscaledKey=Upscale?upscaleKey(Key):QString{};
    const bool Upscaled=Upscale&&UpscaledKey==upscaledKey_&&!upscaledImage_.isNull();
    if(!Upscale){trackUpscale(false);if(upscaling_)upscaleStop_->request_stop();}
    if(Upscale&&!Upscaled&&shownUpscaled_==Request.outputSize_&&shownRevision_==contentRevision_&&!m_imageLabel->pixmap().isNull()){
        // Only the visible part moved. The enlarged picture stays until its next part is ready.
        startUpscale(Request,UpscaledKey);return;
    }
    displayFinal_=Key==renderedKey_&&!renderedImage_.isNull();
    // A hidden host can initially have a tiny viewport. A failed render belongs
    // to that size/transform, and must not suppress rendering after presentation.
    if(!rendering_ && !renderedKey_.isEmpty() && Key!=renderedKey_)renderError_.clear();
    auto PreviewRequest=Request;PreviewRequest.filter_="preview";
    const auto PreviewKey=hc::document::ImageCacheKey(contentRevision_,PreviewRequest,devicePixelRatioF());
    if(previewing_&&PreviewKey!=previewRunningKey_)previewStop_->request_stop();
    if(rendering_&&Key!=renderRunningKey_)renderStop_->request_stop();
    if(!Upscaled) {
    const bool NeedsPreview=!Request.sourceToOutput_.isIdentity()
        && qint64(Request.source_.width())*Request.source_.height()>1024*1024;
    if(NeedsPreview&&PreviewKey!=previewKey_&&!previewing_){
        previewing_=true;previewRunningKey_=PreviewKey;previewStop_=std::make_shared<std::stop_source>();
        const auto Stop=previewStop_;auto* Watcher=new QFutureWatcher<QImage>(this);
        connect(Watcher,&QFutureWatcherBase::finished,this,[this,Watcher,PreviewKey]{
            const auto Image=Watcher->result();hc::document::DeleteCompletedImageWork(Watcher);previewing_=false;
            auto Current=renderRequest();Current.targetColor_=hc::document::ImageDisplayColorSpace(screen());Current.filter_="preview";
            if(!m_displayImage.isNull()&&PreviewKey==hc::document::ImageCacheKey(contentRevision_,Current,devicePixelRatioF())){
                if(Image.isNull())renderError_="image-preview-cancelled-or-unavailable";
                previewKey_=PreviewKey;previewImage_=Image;previewImage_.setDevicePixelRatio(devicePixelRatioF());
            }
            updateDisplay();emit viewStateChanged();
        });
        Watcher->setFuture(QtConcurrent::run(imagePool_.get(),[PreviewRequest,Stop]{
            hc::document::ImageTraceSpan Trace("image.preview",PreviewRequest.traceSource_);
            if(Stop->stop_requested())return QImage{};
            QImage Image;
            if(PreviewRequest.tile_.isEmpty())Image=PreviewRequest.source_.scaled(PreviewRequest.outputSize_,Qt::IgnoreAspectRatio,Qt::SmoothTransformation);
            else {
                Image=QImage(PreviewRequest.tile_.size(),QImage::Format_ARGB32_Premultiplied);
                Image.fill(Qt::transparent);
                QPainter Painter(&Image);Painter.setRenderHint(QPainter::SmoothPixmapTransform);
                Painter.drawImage(QRect(-PreviewRequest.tile_.topLeft(),PreviewRequest.outputSize_),PreviewRequest.source_);
                Painter.end();Image.setColorSpace(PreviewRequest.source_.colorSpace());
            }
            Image=hc::document::ImageColorSource(Image);
            Image=Image.convertedToColorSpace(PreviewRequest.targetColor_,QImage::Format_RGBA8888);
            return Stop->stop_requested()?QImage{}:Image;
        }));
    }
    if(!rendering_&&(!NeedsPreview||PreviewKey==previewKey_)&&Key!=renderedKey_&&renderError_.isEmpty()) {
        renderRunningKey_=Key;
        rendering_=true;renderStop_=std::make_shared<std::stop_source>();auto Work=Request;Work.targetColor_=hc::document::ImageDisplayColorSpace(screen());Work.stop_=renderStop_->get_token();
        struct Rendered { hc::document::ImageRenderResult result_;QString key_;QImage adjusted_; };
        auto* Watcher=new QFutureWatcher<Rendered>(this);
        connect(Watcher,&QFutureWatcherBase::finished,this,[this,Watcher,Key] {
            const auto Done=Watcher->result();const auto& Result=Done.result_;hc::document::DeleteCompletedImageWork(Watcher);rendering_=false;
            if(!m_displayImage.isNull()&&Key==[this]{auto Request=renderRequest();Request.targetColor_=hc::document::ImageDisplayColorSpace(screen());return hc::document::ImageCacheKey(contentRevision_,Request,devicePixelRatioF());}()) {
                renderError_=Result.error_;renderedKey_=Key;renderedImage_=Result.image_;
                if(!Done.key_.isEmpty()){adjustedKey_=Done.key_;adjustedImage_=Done.adjusted_;}
            }
            updateDisplay();
            emit viewStateChanged();
        });
        Watcher->setFuture(QtConcurrent::run(imagePool_.get(),[Work,Dpr=devicePixelRatioF(),Value=Adjustment(),Scale=adjustmentScale()]{
            Rendered Done{hc::document::ResampleImage(Work)};
            Done.result_.image_.setDevicePixelRatio(Dpr);
            if(!Value.IsNeutral()&&!Done.result_.image_.isNull()){
                Done.adjusted_=Done.result_.image_;Value.Apply(Done.adjusted_,Scale);
                Done.key_=QString::number(Done.result_.image_.cacheKey())+':'+Value.Key();
            }
            return Done;
        }));
    }
    if((Key!=renderedKey_||renderedImage_.isNull())&&(PreviewKey!=previewKey_||previewImage_.isNull()))return;
    }
    displayFinal_=Upscaled||(Key==renderedKey_&&!renderedImage_.isNull());
    if(Upscaled){shownUpscaled_=Request.outputSize_;shownRevision_=contentRevision_;trackUpscale(false);}
    else {
        shownUpscaled_={};
        // The filtered picture is on screen first; the enlarged one replaces it.
        if(Upscale&&displayFinal_)startUpscale(Request,UpscaledKey);
    }
    const auto Base=baseImage();
    QImage img = compared(Base,adjusted(Base),Request.tile_);
    if (img.isNull()) img = m_displayImage;

    if (m_compositeMode) {
        QPainter painter(&img);
        paintCompositeOverlay(painter, img);
        painter.end();
    }

    m_imageLabel->setProperty("imageSource",m_filePath);
    const QPixmap pixmap = QPixmap::fromImage(img);
    if (pixmap.isNull()) {
        m_imageLabel->clear();
        return;
    }

    auto* Canvas=static_cast<ImageCanvasLabel*>(m_imageLabel);
    Canvas->canvasSize_={};Canvas->tileOrigin_={};Canvas->source_={};
    if(!Request.tile_.isEmpty()) {
        Canvas->canvasSize_=Request.outputSize_/devicePixelRatioF();
        Canvas->tileOrigin_=QPointF(Request.tile_.topLeft())/devicePixelRatioF();
        Canvas->source_=m_displayImage;
        Canvas->adjust_={};
        if(const auto Value=Adjustment();!Value.IsNeutral()&&compare_!=hc::document::ImageCompare::Original)
            Canvas->adjust_=[Value,Scale=adjustmentScale()](QImage& Strip){Value.Apply(Strip,Scale,true);};
        m_scrollArea->setWidgetResizable(false);
        m_imageLabel->setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Fixed);
        m_imageLabel->setPixmap(pixmap);
        m_imageLabel->resize(Canvas->canvasSize_);
        m_imageLabel->update();
    } else if (m_fitMode == OriginalSize) {
        // 원본/줌 — 스크롤 가능하도록 라벨 크기 = 이미지 크기
        m_scrollArea->setWidgetResizable(false);
        m_imageLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        m_imageLabel->setPixmap(pixmap);
        m_imageLabel->resize(img.deviceIndependentSize().toSize());
    } else {
        // 맞춤 모드 — 라벨이 viewport를 채우고 중앙 정렬
        m_scrollArea->setWidgetResizable(true);
        m_imageLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        m_imageLabel->setPixmap(pixmap);
    }

    emit viewStateChanged();
}

/// 드래그 중 사각형/타원/화살표 미리보기 오버레이
void QImageView::updateOverlay(const QPoint& curLabelPos)
{
    if (m_displayImage.isNull()) return;

    // 현재 표시용 이미지 위에 오버레이 그리기
    QImage overlay = scaledImage();
    QPainter painter(&overlay);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(makeDrawingPen(m_penColor, m_penWidth, m_penStyle, m_dashPattern));
    painter.setBrush(Qt::NoBrush);

    // labelPos → 표시 이미지 좌표 (toImageCoord는 원본 좌표이므로 별도 계산)
    const QPixmap pm = m_imageLabel->pixmap();
    const QSize labelSz = m_imageLabel->size();
    const QSize pmSz = pm.size() / pm.devicePixelRatio();
    const int ox = (labelSz.width()  - pmSz.width())  / 2;
    const int oy = (labelSz.height() - pmSz.height()) / 2;

    // 표시 이미지 내 좌표
    QPoint start(m_dragStart.x() - ox, m_dragStart.y() - oy);
    QPoint end(curLabelPos.x() - ox, curLabelPos.y() - oy);

    QRect rect = QRect(start, end).normalized();

    if (m_editTool == Rectangle) {
        painter.drawRect(rect);
    } else if (m_editTool == Ellipse) {
        painter.drawEllipse(rect);
    } else if (m_editTool == Arrow) {
        painter.drawLine(start, end);
    }
    painter.end();

    m_imageLabel->setPixmap(QPixmap::fromImage(overlay));
}

void QImageView::renderPage(QPainter* painter, int, const QRectF& rect)
{
    if (!m_displayImage.isNull()) painter->drawImage(rect, Content());
}

int QImageView::pageCount() const { return m_displayImage.isNull() ? 0 : 1; }

// ═══════════════════════════════════════════════════════════
// 도구모음
// ═══════════════════════════════════════════════════════════
QToolBar* QImageView::createToolBar()
{
    auto* tb = QBaseView::createToolBar();

    // The document pane keeps previous/next in its main row and moves every other item
    // into the edit row. Rotate, undo, slideshow and save as live in the window chrome.
    connect(MV_CREATE_TOOLBAR_ACTION(tb, "image.previous"),
            &QAction::triggered, this, &QImageView::previousImage);
    connect(MV_CREATE_TOOLBAR_ACTION(tb, "image.next"),
            &QAction::triggered, this, &QImageView::nextImage);

    // Flip
    connect(MV_CREATE_TOOLBAR_ACTION(tb, "image.flipHorizontal"),
            &QAction::triggered, this, &QImageView::flipHorizontal);
    connect(MV_CREATE_TOOLBAR_ACTION(tb, "image.flipVertical"),
            &QAction::triggered, this, &QImageView::flipVertical);
    tb->addSeparator();

    // Drawing tools and the crop area: one exclusive group across two sections.
    auto* toolGroup = new QActionGroup(tb);
    toolGroup->setExclusive(true);

    auto* freeDrawAction = MV_CREATE_TOOLBAR_ACTION(tb, "image.tool.freeDraw");
    auto* rectangleAction = MV_CREATE_TOOLBAR_ACTION(tb, "image.tool.rectangle");
    auto* ellipseAction = MV_CREATE_TOOLBAR_ACTION(tb, "image.tool.ellipse");
    auto* arrowAction = MV_CREATE_TOOLBAR_ACTION(tb, "image.tool.arrow");
    auto* textAction = MV_CREATE_TOOLBAR_ACTION(tb, "image.tool.text");
    tb->addSeparator();
    auto* cropAction = MV_CREATE_TOOLBAR_ACTION(tb, "image.tool.crop");

    toolGroup->addAction(freeDrawAction);
    toolGroup->addAction(rectangleAction);
    toolGroup->addAction(ellipseAction);
    toolGroup->addAction(arrowAction);
    toolGroup->addAction(textAction);
    toolGroup->addAction(cropAction);

    const auto syncToolChecks = [this, freeDrawAction, rectangleAction, ellipseAction, arrowAction, textAction, cropAction] {
        freeDrawAction->setChecked(m_editTool == FreeDraw);
        rectangleAction->setChecked(m_editTool == Rectangle);
        ellipseAction->setChecked(m_editTool == Ellipse);
        arrowAction->setChecked(m_editTool == Arrow);
        textAction->setChecked(m_editTool == TextTool);
        cropAction->setChecked(m_editTool == Crop);
    };
    syncToolChecks();
    connect(this, &QImageView::viewStateChanged, tb, syncToolChecks);

    connect(freeDrawAction, &QAction::triggered, this, [this]{ setEditTool(FreeDraw); });
    connect(rectangleAction, &QAction::triggered, this, [this]{ setEditTool(Rectangle); });
    connect(ellipseAction, &QAction::triggered, this, [this]{ setEditTool(Ellipse); });
    connect(arrowAction, &QAction::triggered, this, [this]{ setEditTool(Arrow); });
    connect(textAction, &QAction::triggered, this, [this]{ setEditTool(TextTool); });
    connect(cropAction, &QAction::triggered, this, [this]{ setEditTool(Crop); });

    connect(MV_CREATE_TOOLBAR_ACTION(tb, "image.cropApply"),
            &QAction::triggered, this, &QImageView::cropToSelection);
    tb->addSeparator();

    // Width, line style, text size: instant drop-downs that show the current value. They are widgets
    // because the pane moves actions between toolbars and cannot set a popup mode.
    const auto addDropDown = [tb](const char* name, const QString& tip) {
        auto* button = new QToolButton(tb);
        button->setObjectName(QString::fromLatin1(name));
        button->setToolTip(tip);
        button->setStatusTip(tip);
        button->setAccessibleName(tip);
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        button->setPopupMode(QToolButton::InstantPopup);
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::NoFocus);
        button->setMenu(new QMenu(button));
        tb->addWidget(button);
        return button;
    };
    const auto addSizeDropDown = [this, &addDropDown](const char* name, const QString& tip, const QString& format,
                                                      const QList<int>& presets, int minimum, int maximum,
                                                      int (QImageView::*get)() const, void (QImageView::*set)(int)) {
        auto* button = addDropDown(name, tip);
        auto* menu = button->menu();
        auto* group = new QActionGroup(menu);
        for (const int value : presets) {
            auto* item = menu->addAction(tr("%1 px").arg(value));
            item->setCheckable(true);
            item->setData(value);
            group->addAction(item);
            connect(item, &QAction::triggered, this, [this, set, value] { (this->*set)(value); });
        }
        menu->addSeparator();
        connect(menu->addAction(tr("사용자 지정…")), &QAction::triggered, this, [this, tip, minimum, maximum, get, set] {
            bool accepted = false;
            const int value = hc::ui::InputDialog::getInt(this, tip, tr("크기 (%1–%2 px)").arg(minimum).arg(maximum),
                                                          (this->*get)(), minimum, maximum, 1, &accepted);
            if (accepted)
                (this->*set)(value);
        });
        // A custom value outside the presets leaves every preset unchecked.
        connect(menu, &QMenu::aboutToShow, button, [this, group, get] {
            const int current = (this->*get)();
            for (auto* item : group->actions())
                item->setChecked(item->data().toInt() == current);
        });
        const auto sync = [this, button, format, get] { button->setText(format.arg((this->*get)())); };
        sync();
        connect(this, &QImageView::viewStateChanged, button, sync);
        return button;
    };

    addSizeDropDown("imagePenWidthButton", tr("선 굵기"), tr("굵기 %1 px"), {1, 2, 3, 5, 8, 12}, 1, 50,
                    &QImageView::penWidth, &QImageView::setPenWidth);

    auto* styleButton = addDropDown("imagePenStyleButton", tr("선 스타일"));
    {
        const QList<std::pair<Qt::PenStyle, QString>> styles{
            {Qt::SolidLine, tr("실선")}, {Qt::DashLine, tr("점선")}, {Qt::DotLine, tr("도트")}, {Qt::DashDotLine, tr("일점쇄선")}};
        auto* menu = styleButton->menu();
        auto* group = new QActionGroup(menu);
        for (const auto& entry : styles) {
            auto* item = menu->addAction(entry.second);
            item->setCheckable(true);
            item->setData(static_cast<int>(entry.first));
            group->addAction(item);
            connect(item, &QAction::triggered, this, [this, style = entry.first] { setPenStyle(style); });
        }
        menu->addSeparator();
        auto* customItem = menu->addAction(tr("사용자 지정…"));
        customItem->setCheckable(true);
        customItem->setData(static_cast<int>(Qt::CustomDashLine));
        group->addAction(customItem);
        connect(customItem, &QAction::triggered, this, [this] {
            QStringList current;
            for (const qreal length : m_dashPattern)
                current << QString::number(length);
            bool accepted = false;
            const QString text = hc::ui::InputDialog::getText(this, tr("선 스타일"), tr("선과 간격 길이 (굵기의 배수, 예: 4 2)"),
                                                              QLineEdit::Normal, current.join(QLatin1Char(' ')), &accepted);
            if (!accepted)
                return;
            QList<qreal> pattern;
            for (const auto& part : QString(text).replace(QLatin1Char(','), QLatin1Char(' ')).split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
                bool valid = false;
                const qreal length = part.toDouble(&valid);
                if (!valid || length <= 0.0)
                    return;
                pattern << length;
            }
            // QPen takes dash and gap lengths in pairs.
            if (pattern.isEmpty() || pattern.size() % 2 != 0)
                return;
            m_dashPattern = pattern;
            m_penStyle = Qt::CustomDashLine;
            emit viewStateChanged();
        });
        connect(menu, &QMenu::aboutToShow, styleButton, [this, group] {
            for (auto* item : group->actions())
                item->setChecked(item->data().toInt() == static_cast<int>(m_penStyle));
        });
        const auto sync = [this, styleButton, styles] {
            QString label = tr("사용자 지정");
            for (const auto& entry : styles)
                if (entry.first == m_penStyle)
                    label = entry.second;
            styleButton->setText(label);
        };
        sync();
        connect(this, &QImageView::viewStateChanged, styleButton, sync);
    }

    addSizeDropDown("imageTextSizeButton", tr("텍스트 도구 글자 크기"), tr("글자 %1 px"), {12, 16, 24, 32, 48, 72}, 8, 256,
                    &QImageView::textPixelSize, &QImageView::setTextPixelSize);

    // Colour: a swatch of the current pen colour.
    auto* colorAction = MV_CREATE_TOOLBAR_ACTION(tb, "widget.colorButton");
    const auto syncColor = [this, colorAction] {
        if (colorAction->data().value<QColor>() == m_penColor)
            return;
        colorAction->setData(QVariant::fromValue(m_penColor));
        colorAction->setIcon(colorSwatchIcon(m_penColor, palette().color(QPalette::Mid)));
    };
    syncColor();
    connect(this, &QImageView::viewStateChanged, colorAction, syncColor);
    connect(colorAction, &QAction::triggered, this, [this] {
        const QColor color = QColorDialog::getColor(m_penColor, this, tr("그리기 색상 선택"));
        if (color.isValid())
            setPenColor(color);
    });

    return tb;
}

// ═══════════════════════════════════════════════════════════
// 합성 (Composite)
// ═══════════════════════════════════════════════════════════
bool QImageView::startComposite(const QImage& image)
{
    if(!adoptOriginal())return false;
    if (image.isNull() || m_displayImage.isNull())
        return false;

    m_compositeImage = image;
    m_compositeMode = true;
    m_compositeRotation = 0.0;

    // Start centred at natural size; shrink to 80 % of the canvas when larger.
    double ratio = 1.0;
    if (m_compositeImage.width() > m_displayImage.width() || m_compositeImage.height() > m_displayImage.height()) {
        double rw = static_cast<double>(m_displayImage.width()) / m_compositeImage.width();
        double rh = static_cast<double>(m_displayImage.height()) / m_compositeImage.height();
        ratio = std::min(rw, rh) * 0.8;
    }

    double nw = m_compositeImage.width() * ratio;
    double nh = m_compositeImage.height() * ratio;
    double nx = (m_displayImage.width() - nw) / 2.0;
    double ny = (m_displayImage.height() - nh) / 2.0;

    m_compositeRect = QRectF(nx, ny, nw, nh);
    m_activeCompositeHandle = CompHandleNone;

    updateDisplay();
    return true;
}

void QImageView::finishComposite(bool accept)
{
    if(accept&&!ApplyComposite(m_compositeImage,m_compositeRect,m_compositeRotation))return;
    m_compositeMode=false;m_compositeImage={};updateDisplay();
}

QImageView::CompositeHandle QImageView::hitTestCompositeHandles(const QPoint& widgetPos)
{
    if (!m_compositeMode) return CompHandleNone;

    // Convert handles to widget coordinates
    QPointF center = toWidgetCoord(m_compositeRect.center().toPoint());

    // We'll calculate the 4 corners after rotation
    double rad = m_compositeRotation * M_PI / 180.0;
    double cosR = std::cos(rad);
    double sinR = std::sin(rad);

    auto rotatePt = [&](const QPointF& pt) -> QPointF {
        QPointF c = m_compositeRect.center();
        double dx = pt.x() - c.x();
        double dy = pt.y() - c.y();
        double rx = dx * cosR - dy * sinR;
        double ry = dx * sinR + dy * cosR;
        return QPointF(c.x() + rx, c.y() + ry);
    };

    QPointF tl = toWidgetCoord(rotatePt(m_compositeRect.topLeft()).toPoint());
    QPointF tr = toWidgetCoord(rotatePt(m_compositeRect.topRight()).toPoint());
    QPointF bl = toWidgetCoord(rotatePt(m_compositeRect.bottomLeft()).toPoint());
    QPointF br = toWidgetCoord(rotatePt(m_compositeRect.bottomRight()).toPoint());

    // Top center for rotate handle
    QPointF topCenterImg = rotatePt(QPointF(m_compositeRect.center().x(), m_compositeRect.top() - 30));
    QPointF rotateHandle = toWidgetCoord(topCenterImg.toPoint());

    // Bottom handles for Accept / Cancel
    QPointF bottomCenterImg = rotatePt(QPointF(m_compositeRect.center().x(), m_compositeRect.bottom() + 30));
    QPointF bcWidget = toWidgetCoord(bottomCenterImg.toPoint());

    const QPointF buttonOffset(25.0 * cosR, 25.0 * sinR);
    QPointF acceptHandle = bcWidget - buttonOffset;
    QPointF cancelHandle = bcWidget + buttonOffset;

    const double handleRadius = 12.0; // click radius
    auto distSq = [](const QPointF& a, const QPointF& b) {
        return (a.x()-b.x())*(a.x()-b.x()) + (a.y()-b.y())*(a.y()-b.y());
    };

    QPointF wPos(widgetPos);

    if (distSq(wPos, acceptHandle) <= handleRadius*handleRadius * 2) return CompHandleAccept;
    if (distSq(wPos, cancelHandle) <= handleRadius*handleRadius * 2) return CompHandleCancel;
    if (distSq(wPos, rotateHandle) <= handleRadius*handleRadius) return CompHandleRotate;
    if (distSq(wPos, tl) <= handleRadius*handleRadius) return CompHandleResizeTL;
    if (distSq(wPos, tr) <= handleRadius*handleRadius) return CompHandleResizeTR;
    if (distSq(wPos, bl) <= handleRadius*handleRadius) return CompHandleResizeBL;
    if (distSq(wPos, br) <= handleRadius*handleRadius) return CompHandleResizeBR;

    // Check if inside image
    // Map wPos back to image, inverse rotate, check rect
    QPoint imgPos = toImageCoord(widgetPos);
    double dx = imgPos.x() - m_compositeRect.center().x();
    double dy = imgPos.y() - m_compositeRect.center().y();
    double invX = dx * cosR + dy * sinR;
    double invY = -dx * sinR + dy * cosR;
    QPointF invPt(m_compositeRect.center().x() + invX, m_compositeRect.center().y() + invY);

    if (m_compositeRect.contains(invPt))
        return CompHandleMove;

    return CompHandleNone;
}

bool QImageView::handleCompositeEvent(QEvent* event)
{
    if (event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Escape) {
            finishComposite(false);
            return true;
        } else if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            finishComposite(true);
            return true;
        }
        return false;
    }

    auto* me = dynamic_cast<QMouseEvent*>(event);
    if (!me) return false;

    QPoint labelPos = m_imageLabel->mapFromGlobal(me->globalPosition().toPoint());

    if (event->type() == QEvent::MouseButtonPress && me->button() == Qt::LeftButton) {
        m_activeCompositeHandle = hitTestCompositeHandles(labelPos);
        if (m_activeCompositeHandle == CompHandleAccept) {
            finishComposite(true);
            return true;
        } else if (m_activeCompositeHandle == CompHandleCancel) {
            finishComposite(false);
            return true;
        } else if (m_activeCompositeHandle != CompHandleNone) {
            m_compositeDragStartPos = labelPos;
            m_compositeDragStartRect = m_compositeRect;
            m_compositeDragStartRotation = m_compositeRotation;
            return true;
        }
    } else if (event->type() == QEvent::MouseMove) {
        if (m_activeCompositeHandle != CompHandleNone) {
            QPoint imgPos = toImageCoord(labelPos);
            QPoint startImgPos = toImageCoord(m_compositeDragStartPos);
            QPointF delta(imgPos.x() - startImgPos.x(), imgPos.y() - startImgPos.y());

            if (m_activeCompositeHandle == CompHandleMove) {
                m_compositeRect = m_compositeDragStartRect.translated(delta);
            } else if (m_activeCompositeHandle == CompHandleRotate) {
                QPointF center = m_compositeRect.center();
                double angle1 = std::atan2(startImgPos.y() - center.y(), startImgPos.x() - center.x());
                double angle2 = std::atan2(imgPos.y() - center.y(), imgPos.x() - center.x());
                m_compositeRotation = m_compositeDragStartRotation + (angle2 - angle1) * 180.0 / M_PI;
            } else {
                // Resize
                double rad = -m_compositeRotation * M_PI / 180.0;
                double cosR = std::cos(rad);
                double sinR = std::sin(rad);
                double rotDx = delta.x() * cosR - delta.y() * sinR;
                double rotDy = delta.x() * sinR + delta.y() * cosR;

                QRectF r = m_compositeDragStartRect;
                if (m_activeCompositeHandle == CompHandleResizeTL) {
                    r.setTopLeft(r.topLeft() + QPointF(rotDx, rotDy));
                } else if (m_activeCompositeHandle == CompHandleResizeTR) {
                    r.setTopRight(r.topRight() + QPointF(rotDx, rotDy));
                } else if (m_activeCompositeHandle == CompHandleResizeBL) {
                    r.setBottomLeft(r.bottomLeft() + QPointF(rotDx, rotDy));
                } else if (m_activeCompositeHandle == CompHandleResizeBR) {
                    r.setBottomRight(r.bottomRight() + QPointF(rotDx, rotDy));
                }

                if (r.width() < 10) r.setWidth(10);
                if (r.height() < 10) r.setHeight(10);

                // Adjust center offset due to resize
                QPointF newCenter = r.center();
                double nCx = newCenter.x(); double nCy = newCenter.y();
                double oCx = m_compositeDragStartRect.center().x(); double oCy = m_compositeDragStartRect.center().y();
                double shiftX = nCx - oCx; double shiftY = nCy - oCy;

                // Re-rotate the shift to keep opposite corner stationary
                rad = m_compositeRotation * M_PI / 180.0;
                cosR = std::cos(rad); sinR = std::sin(rad);
                double realShiftX = shiftX * cosR - shiftY * sinR;
                double realShiftY = shiftX * sinR + shiftY * cosR;

                QPointF finalCenter(oCx + realShiftX, oCy + realShiftY);
                r.moveCenter(finalCenter);
                m_compositeRect = r;
            }
            updateDisplay();
            return true;
        } else {
            CompositeHandle hit = hitTestCompositeHandles(labelPos);
            Qt::CursorShape shape = Qt::ArrowCursor;
            if (hit == CompHandleMove) shape = Qt::SizeAllCursor;
            else if (hit == CompHandleResizeTL || hit == CompHandleResizeBR) shape = Qt::SizeFDiagCursor;
            else if (hit == CompHandleResizeTR || hit == CompHandleResizeBL) shape = Qt::SizeBDiagCursor;
            else if (hit == CompHandleRotate) shape = Qt::ClosedHandCursor;
            else if (hit == CompHandleAccept || hit == CompHandleCancel) shape = Qt::PointingHandCursor;

            if (m_imageLabel->cursor().shape() != shape) {
                m_imageLabel->setCursor(shape);
            }

            // We usually don't consume the event here so mouse tracking behaves normally
            // but we can return true.
            return true;
        }
    } else if (event->type() == QEvent::MouseButtonRelease && me->button() == Qt::LeftButton) {
        if (m_activeCompositeHandle != CompHandleNone) {
            m_activeCompositeHandle = CompHandleNone;
            return true;
        }
    }

    return false;
}

void QImageView::paintCompositeOverlay(QPainter& painter, const QImage& baseImage)
{
    if (!m_compositeMode || m_compositeImage.isNull()) return;

    painter.save();

    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);

    // Map original image coordinates to baseImage coordinates
    const qreal sx = m_displayImage.width() ? static_cast<qreal>(baseImage.width()) / m_displayImage.width() : 1.0;
    const qreal sy = m_displayImage.height() ? static_cast<qreal>(baseImage.height()) / m_displayImage.height() : 1.0;
    auto toBaseCoord = [&](const QPointF& p) {
        return QPointF(p.x() * sx, p.y() * sy);
    };

    QPointF center = toBaseCoord(m_compositeRect.center());
    QPointF tlMap = toBaseCoord(m_compositeRect.topLeft());
    QPointF brMap = toBaseCoord(m_compositeRect.bottomRight());
    QRectF widgetRect(tlMap, QSizeF(brMap.x() - tlMap.x(), brMap.y() - tlMap.y()));

    painter.translate(center);
    painter.rotate(m_compositeRotation);
    painter.translate(-center);

    painter.drawImage(widgetRect, m_compositeImage);

    // Draw bounding box
    QPen pen(ThemeManager::instance().color(QStringLiteral("image.compositeOutline")), 1, Qt::DashLine);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(widgetRect);

    painter.restore();
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);

    // Draw handles
    auto drawHandle = [&](const QPointF& pt, bool isCircle = true) {
        painter.setPen(QPen(ThemeManager::instance().color(QStringLiteral("image.handleBorder")), 1));
        painter.setBrush(ThemeManager::instance().color(QStringLiteral("image.handleFill")));
        if (isCircle)
            painter.drawEllipse(pt, 5, 5);
        else
            painter.drawRect(QRectF(pt.x()-5, pt.y()-5, 10, 10));
    };

    double rad = m_compositeRotation * M_PI / 180.0;
    double cosR = std::cos(rad);
    double sinR = std::sin(rad);
    auto rotatePt = [&](const QPointF& pt) -> QPointF {
        QPointF c = m_compositeRect.center();
        double dx = pt.x() - c.x();
        double dy = pt.y() - c.y();
        double rx = dx * cosR - dy * sinR;
        double ry = dx * sinR + dy * cosR;
        return QPointF(c.x() + rx, c.y() + ry);
    };

    QPointF tl = toBaseCoord(rotatePt(m_compositeRect.topLeft()));
    QPointF tr = toBaseCoord(rotatePt(m_compositeRect.topRight()));
    QPointF bl = toBaseCoord(rotatePt(m_compositeRect.bottomLeft()));
    QPointF br = toBaseCoord(rotatePt(m_compositeRect.bottomRight()));

    drawHandle(tl, false);
    drawHandle(tr, false);
    drawHandle(bl, false);
    drawHandle(br, false);

    // Rotate handle
    QPointF topCenterImg = rotatePt(QPointF(m_compositeRect.center().x(), m_compositeRect.top() - 30));
    QPointF rotateHandle = toBaseCoord(topCenterImg);

    painter.setPen(QPen(ThemeManager::instance().color(QStringLiteral("image.compositeOutline")), 1, Qt::DashLine));
    QPointF topWidget = toBaseCoord(rotatePt(QPointF(m_compositeRect.center().x(), m_compositeRect.top())));
    painter.drawLine(topWidget, rotateHandle);

    painter.setPen(QPen(ThemeManager::instance().color(QStringLiteral("image.handleBorder")), 1));
    painter.setBrush(ThemeManager::instance().color(QStringLiteral("image.accept")));
    painter.drawEllipse(rotateHandle, 5, 5);

    // Accept / Cancel handles at bottom
    QPointF bottomCenterImg = rotatePt(QPointF(m_compositeRect.center().x(), m_compositeRect.bottom() + 30));
    QPointF bcWidget = toBaseCoord(bottomCenterImg);

    const QPointF buttonOffset(25.0 * cosR, 25.0 * sinR);
    QPointF acceptHandle = bcWidget - buttonOffset;
    QPointF cancelHandle = bcWidget + buttonOffset;

    // Accept Hook
    painter.setPen(Qt::NoPen);
    painter.setBrush(ThemeManager::instance().color(QStringLiteral("image.accept")));
    painter.drawEllipse(acceptHandle, 12, 12);
    painter.setPen(QPen(Qt::white, 2));
    painter.drawLine(acceptHandle + QPointF(-4, 0), acceptHandle + QPointF(-1, 4));
    painter.drawLine(acceptHandle + QPointF(-1, 4), acceptHandle + QPointF(5, -4));

    // Cancel X
    painter.setPen(Qt::NoPen);
    painter.setBrush(ThemeManager::instance().color(QStringLiteral("image.cancel")));
    painter.drawEllipse(cancelHandle, 12, 12);
    painter.setPen(QPen(Qt::white, 2));
    painter.drawLine(cancelHandle + QPointF(-4, -4), cancelHandle + QPointF(4, 4));
    painter.drawLine(cancelHandle + QPointF(-4, 4), cancelHandle + QPointF(4, -4));

    painter.restore();
}

// ═══════════════════════════════════════════════════════════
// 이벤트 — m_imageLabel / viewport 에서 처리
// ═══════════════════════════════════════════════════════════
bool QImageView::eventFilter(QObject* obj, QEvent* event)
{
    if (!m_scrollArea || !m_imageLabel) return false;

    // A hosted viewer can finish its native layout after our resizeEvent.
    // Fit against the actual viewport once that layout has settled; otherwise
    // a hidden/prepared F3 window can retain its initial thumbnail-sized image.
    if (obj == m_scrollArea->viewport()
        && (event->type() == QEvent::Resize || event->type() == QEvent::Show)
        && m_fitMode != OriginalSize && !fitUpdatePending_) {
        fitUpdatePending_ = true;
        QTimer::singleShot(0, this, [this] {
            fitUpdatePending_ = false;
            if (m_fitMode != OriginalSize) updateDisplay();
        });
    }

    if (m_compositeMode) {
        if (event->type() == QEvent::KeyPress ||
            event->type() == QEvent::MouseButtonPress ||
            event->type() == QEvent::MouseMove ||
            event->type() == QEvent::MouseButtonRelease) {

            if (event->type() == QEvent::KeyPress) {
                return handleCompositeEvent(event);
            }

            // Only handle mouse events if they are on the image label or viewport
            if (obj == m_imageLabel) {
                if (handleCompositeEvent(event))
                    return true;
            }
        }
        if (event->type() != QEvent::Wheel && event->type() != QEvent::Resize && event->type() != QEvent::Paint) {
            // Block other edit tools while in composite mode
            // (Wait, we allow standard scrolling)
            if (obj == m_imageLabel && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseMove || event->type() == QEvent::MouseButtonRelease))
                return true;
        }
    }

    if (obj != m_imageLabel && obj != m_scrollArea->viewport())
        return QBaseView::eventFilter(obj, event);

    if (event->type() == QEvent::MouseButtonPress) {
        auto* me = dynamic_cast<QMouseEvent*>(event);
        if (!me) return false;
        if (me->button() != Qt::LeftButton) return false;
        if (m_editTool == None) return false;

        // 모든 좌표를 m_imageLabel 로컬 좌표로 통일
        QPoint labelPos = m_imageLabel->mapFromGlobal(me->globalPosition().toPoint());
        m_dragStart     = labelPos;       // imageLabel 기준
        m_lastDrawPoint = labelPos;

        if (m_editTool == Crop) {
            if (!m_rubberBand)
                m_rubberBand = new QRubberBand(QRubberBand::Rectangle, m_scrollArea->viewport());
            QPoint vpPos = m_scrollArea->viewport()->mapFromGlobal(me->globalPosition().toPoint());
            m_rubberBand->setGeometry(QRect(vpPos, QSize()));
            m_rubberBand->show();
            m_drawing = true;
            return true;
        }
        if (m_editTool == TextTool) {
            bool ok;
            QString text = hc::ui::InputDialog::getText(this, tr("텍스트 입력"), tr("텍스트:"),
                                                 QLineEdit::Normal, {}, &ok);
            if (ok && !text.isEmpty()) {
                QImage before = m_displayImage;
                QPainter painter(&m_displayImage);
                painter.setRenderHint(QPainter::TextAntialiasing);
                QPoint imgPt = toImageCoord(labelPos);
                painter.setPen(m_penColor);
                QFont f = painter.font();
                f.setPixelSize(m_textPixelSize);
                painter.setFont(f);
                painter.drawText(imgPt, text);
                painter.end();
                m_undoStack->push(new ImageEditCommand(&m_displayImage, before, m_displayImage, "Text"));
                setModifiedState(true);
                updateDisplay();
            }
            return true;
        }
        // FreeDraw, Rectangle, Ellipse, Arrow
        if (m_editTool == FreeDraw)
            strokeBefore_ = m_displayImage;
        m_drawing = true;
        return true;
    }

    if (event->type() == QEvent::MouseMove) {
        if (!m_drawing) return false;
        auto* me = dynamic_cast<QMouseEvent*>(event);
        if (!me) return false;
        QPoint labelPos = m_imageLabel->mapFromGlobal(me->globalPosition().toPoint());

        if (m_editTool == Crop && m_rubberBand) {
            // viewport 좌표로 rubberband
            QPoint vpStart = m_scrollArea->viewport()->mapFromGlobal(
                m_imageLabel->mapToGlobal(m_dragStart));
            QPoint vpCur = m_scrollArea->viewport()->mapFromGlobal(me->globalPosition().toPoint());
            m_rubberBand->setGeometry(QRect(vpStart, vpCur).normalized());
            emit viewStateChanged();
            return true;
        }
        if (m_editTool == FreeDraw) {
            QPainter painter(&m_displayImage);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(makeDrawingPen(m_penColor, m_penWidth, m_penStyle, m_dashPattern));
            painter.drawLine(toImageCoord(m_lastDrawPoint), toImageCoord(labelPos));
            painter.end();
            m_lastDrawPoint = labelPos;
            setModifiedState(true);
            updateDisplay();
            return true;
        }
        if (m_editTool == Rectangle || m_editTool == Ellipse || m_editTool == Arrow) {
            // 드래그 중 실시간 미리보기 (점선 오버레이)
            updateOverlay(labelPos);
            return true;
        }
        return false;
    }

    if (event->type() == QEvent::MouseButtonRelease) {
        if (!m_drawing) return false;
        auto* me = dynamic_cast<QMouseEvent*>(event);
        if (!me) return false;
        m_drawing = false;

        if (m_editTool == Crop) return true;   // rubberband 유지

        if (m_editTool == FreeDraw) {
            // Segments were painted while dragging; record the stroke as one undo step.
            const QImage before = std::exchange(strokeBefore_, QImage());
            if (!before.isNull() && before.cacheKey() != m_displayImage.cacheKey()) {
                m_undoStack->push(new ImageEditCommand(&m_displayImage, before, m_displayImage, "Draw"));
                setModifiedState(true);
                updateDisplay();
            }
            return true;
        }

        QPoint labelPos = m_imageLabel->mapFromGlobal(me->globalPosition().toPoint());
        QPoint imgStart = toImageCoord(m_dragStart);   // m_dragStart = imageLabel 좌표
        QPoint imgEnd   = toImageCoord(labelPos);

        if (m_editTool == Rectangle || m_editTool == Ellipse || m_editTool == Arrow) {
            QImage before = m_displayImage;
            QPainter painter(&m_displayImage);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(makeDrawingPen(m_penColor, m_penWidth, m_penStyle, m_dashPattern));
            painter.setBrush(Qt::NoBrush);

            if (m_editTool == Rectangle) {
                painter.drawRect(QRect(imgStart, imgEnd).normalized());
            } else if (m_editTool == Ellipse) {
                painter.drawEllipse(QRect(imgStart, imgEnd).normalized());
            } else if (m_editTool == Arrow) {
                painter.drawLine(imgStart, imgEnd);
                QLineF line(imgStart, imgEnd);
                double angle = std::atan2(-line.dy(), line.dx());
                int arrowSize = m_penWidth * 5;
                QPointF p1 = QPointF(imgEnd) - QPointF(
                    std::cos(angle + M_PI/6) * arrowSize,
                    -std::sin(angle + M_PI/6) * arrowSize);
                QPointF p2 = QPointF(imgEnd) - QPointF(
                    std::cos(angle - M_PI/6) * arrowSize,
                    -std::sin(angle - M_PI/6) * arrowSize);
                painter.drawLine(QPointF(imgEnd), p1);
                painter.drawLine(QPointF(imgEnd), p2);
            }
            painter.end();
            m_undoStack->push(new ImageEditCommand(&m_displayImage, before, m_displayImage, "Shape"));
            setModifiedState(true);
            updateDisplay();
            return true;
        }
        return false;
    }

    return QBaseView::eventFilter(obj, event);
}

void QImageView::resizeEvent(QResizeEvent* event)
{
    QBaseView::resizeEvent(event);
    if (m_fitMode != OriginalSize) updateDisplay();
}

void QImageView::wheelEvent(QWheelEvent* event)
{
    if (event->modifiers() & Qt::ControlModifier) {
        ZoomBy(event->angleDelta().y() > 0 ? 1.25 : 0.8);
        event->accept();
    } else {
        QBaseView::wheelEvent(event);
    }
}

// ═══════════════════════════════════════════════════════════
// Canvas context menu
// ═══════════════════════════════════════════════════════════
void QImageView::SetDarkSurround(bool Dark)
{
    // The application sheet paints the canvas; a sheet on the area itself wins over it and leaves the scroll bars alone.
    const auto Sheet = !Dark ? QString() : QStringLiteral(
        "QScrollArea#canvasScrollArea, "
        "QScrollArea#canvasScrollArea > QWidget#qt_scrollarea_viewport, "
        "QScrollArea#canvasScrollArea > QWidget#qt_scrollarea_viewport > QWidget { background-color: %1; color: #f1f4f8; }").arg(QColor(DarkSurround).name());
    if (m_scrollArea->styleSheet() != Sheet) m_scrollArea->setStyleSheet(Sheet);
}
void QImageView::SetEditModeChecked(bool Checked)
{
    // Showing the toolbars is independent of editing a pixel. A transform or
    // selection acquires the original through adoptOriginal() when invoked.
    editModeChecked_ = Checked;
}

QMenu* QImageView::CreateContextMenu(QWidget* Parent)
{
    auto* Menu = new QMenu(Parent ? Parent : this);
    Menu->setObjectName(QStringLiteral("imageCanvasMenu"));
    const auto Bindings = shortcutBindings();
    const bool HasImage = !m_displayImage.isNull();
    const bool Idle = HasImage && !m_compositeMode && !pendingEdit_;
    // Queued: 'next image' can make the host replace this view, which must not
    // happen inside the menu's own mouse event.
    const auto Add = [this, &Bindings](QMenu* Target, const char* Name, const QString& Text, const char* IconName,
                                       const char* KeyId, std::function<void()> Run) {
        auto* Action = Target->addAction(Text);
        Action->setObjectName(QString::fromLatin1(Name));
        if (IconName) Action->setIcon(ToolbarIcons::iconByName(QString::fromLatin1(IconName)));
        if (KeyId) Action->setShortcut(boundKey(Bindings, QString::fromLatin1(KeyId)));
        connect(Action, &QAction::triggered, this, std::move(Run), Qt::QueuedConnection);
        return Action;
    };

    Add(Menu, "imageContext.zoomIn", tr("확대"), "zoom-in", "image.zoomIn", [this] { ZoomBy(1.25); })->setEnabled(HasImage);
    Add(Menu, "imageContext.zoomOut", tr("축소"), "zoom-out", "image.zoomOut", [this] { ZoomBy(0.8); })->setEnabled(HasImage);
    auto* Fit = Menu->addMenu(tr("맞춤"));
    Fit->menuAction()->setObjectName(QStringLiteral("imageContext.fit"));
    auto* FitGroup = new QActionGroup(Fit);
    struct FitItem { const char* name_; QString text_; FitMode mode_; const char* key_; };
    const FitItem Fits[]{
        {"imageContext.fitWindow", tr("창에 맞춤"), FitToWindow, "image.basicFitWindow"},
        {"imageContext.fitWidth", tr("너비 맞춤"), FitWidth, "image.basicFitWidth"},
        {"imageContext.fitHeight", tr("높이 맞춤"), FitHeight, "image.basicFitHeight"},
        {"imageContext.originalSize", tr("원본 크기"), OriginalSize, "image.zoomReset"},
        {"imageContext.stretch", tr("늘림"), StretchToWindow, "image.basicStretch"}};
    for (const auto& Item : Fits) {
        // Original size means 100 %; a custom zoom also uses OriginalSize but checks nothing.
        const auto Mode = Item.mode_;
        auto* Action = Add(Fit, Item.name_, Item.text_, nullptr, Item.key_, [this, Mode] {
            if (Mode == OriginalSize) setZoomLevel(100.0); else setFitMode(Mode);
        });
        Action->setCheckable(true);
        Action->setChecked(Mode == OriginalSize ? m_fitMode == OriginalSize && qFuzzyCompare(m_zoomLevel, 100.0) : m_fitMode == Mode);
        FitGroup->addAction(Action);
    }
    Fit->setEnabled(HasImage);
    if (HasImage) hc::document::AddImageQualityMenus(Menu, this, [this](const QString& Id) { emit ContextCommand(Id); }, Bindings);
    Menu->addSeparator();

    Add(Menu, "imageContext.rotateCw", tr("시계 방향 90°"), "rotate-cw", nullptr, [this] { rotateClockwise(); })->setEnabled(Idle);
    Add(Menu, "imageContext.rotateCcw", tr("반시계 방향 90°"), "rotate-ccw", nullptr, [this] { rotateCounterClockwise(); })->setEnabled(Idle);
    auto* Flip = Menu->addMenu(tr("뒤집기"));
    Flip->menuAction()->setObjectName(QStringLiteral("imageContext.flip"));
    Add(Flip, "imageContext.flipHorizontal", tr("좌우"), nullptr, nullptr, [this] { flipHorizontal(); });
    Add(Flip, "imageContext.flipVertical", tr("상하"), nullptr, nullptr, [this] { flipVertical(); });
    Flip->setEnabled(Idle);
    Menu->addSeparator();

    const bool CanStep = Idle && (m_dirFiles.size() > 1 || directoryLoading_ || archiveFolderNavigation_);
    Add(Menu, "imageContext.previous", tr("이전 이미지"), nullptr, "image.previous", [this] { StepImage(-1); })->setEnabled(CanStep);
    Add(Menu, "imageContext.next", tr("다음 이미지"), nullptr, "image.next", [this] { StepImage(1); })->setEnabled(CanStep);
    Menu->addSeparator();

    Add(Menu, "imageContext.copy", tr("이미지 복사"), nullptr, "edit.copy", [this] { copySelection(); })
        ->setEnabled(HasImage || ClipboardRestricted());
    auto* EditMode = Add(Menu, "imageContext.editMode", tr("편집 모드"), nullptr, nullptr,
                         [this] { emit ContextCommand(QStringLiteral("image.editMode")); });
    if (editModeChecked_.value_or(false) && Idle) {
        Add(Menu, "imageContext.cropCoordinates", tr("좌표로 자르기…"), nullptr, nullptr, [this] {
            QDialog Dialog(this);
            Dialog.setWindowTitle(tr("좌표로 자르기"));
            QFormLayout Form(&Dialog);
            const auto Field = [&](const QString& Label, int Min, int Max, int Initial) {
                auto* Spin = new QSpinBox(&Dialog);
                Spin->setRange(Min, Max);
                Spin->setValue(Initial);
                Form.addRow(Label, Spin);
                return Spin;
            };
            const QSize Size = m_displayImage.size();
            auto* X = Field(tr("X 좌표"), 0, Size.width()-1, 0);
            auto* Y = Field(tr("Y 좌표"), 0, Size.height()-1, 0);
            auto* Width = Field(tr("너비"), 1, Size.width(), Size.width());
            auto* Height = Field(tr("높이"), 1, Size.height(), Size.height());
            connect(X, &QSpinBox::valueChanged, Width, [Width, Size](int Left){ Width->setMaximum(Size.width()-Left); });
            connect(Y, &QSpinBox::valueChanged, Height, [Height, Size](int Top){ Height->setMaximum(Size.height()-Top); });
            QDialogButtonBox Buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
            Form.addRow(&Buttons);
            connect(&Buttons, &QDialogButtonBox::accepted, &Dialog, &QDialog::accept);
            connect(&Buttons, &QDialogButtonBox::rejected, &Dialog, &QDialog::reject);
            if (Dialog.exec() == QDialog::Accepted)
                ApplyCrop(QRect(X->value(), Y->value(), Width->value(), Height->value()));
        });
    }
    if (editModeChecked_) {
        EditMode->setCheckable(true);
        EditMode->setChecked(*editModeChecked_);
    }
    auto* Fullscreen = Add(Menu, "imageContext.fullscreen", tr("전체 화면"), nullptr, nullptr,
        [this] { emit ContextCommand(QStringLiteral("image.fullscreen")); });
    Fullscreen->setShortcuts(hc::document::DocumentShortcutRegistry::ImageFullscreenKeys(Bindings));
    return Menu;
}

void QImageView::contextMenuEvent(QContextMenuEvent* event)
{
    event->accept();
    // No menu over a drag in progress, a pending composite or an empty canvas.
    if (m_drawing || m_compositeMode || m_displayImage.isNull())
        return;
    auto* Menu = CreateContextMenu(this);
    connect(Menu, &QMenu::aboutToHide, Menu, &QObject::deleteLater);
    Menu->popup(event->reason() == QContextMenuEvent::Mouse ? event->globalPos() : mapToGlobal(rect().center()));
}



QSize QImageView::ContentSize() const
{
    return deferred_ ? deferred_->size_ : m_displayImage.size();
}
void QImageView::SetDeferredOriginal(const QByteArray& Bytes,QSize Size)
{
    if(Size.isEmpty() || Bytes.isEmpty())return;
    deferred_=std::make_shared<DeferredOriginal>();
    deferred_->bytes_=Bytes;
    deferred_->size_=Size;
}
QFuture<QImage> QImageView::originalFuture() const
{
    if(!deferred_->started_) {
        deferred_->started_=true;
        deferred_->result_=QtConcurrent::run(imagePool_.get(),[Bytes=deferred_->bytes_,Size=deferred_->size_] {
            hc::document::ImageTraceSpan Trace("image.decode-on-demand");
            return hc::document::DecodeCapturedOriginal(Bytes,Size);
        });
    }
    return deferred_->result_;
}
QImage QImageView::Content() const
{
    return deferred_ ? originalFuture().result() : m_displayImage;
}
bool QImageView::adoptOriginal()
{
    if(!deferred_)return true;
    auto Full=Content();
    if(Full.isNull()){renderError_="image-original-decode-failed";return false;}
    deferred_.reset();
    m_displayImage=Full;m_originalImage=std::move(Full);
    renderStop_->request_stop();previewStop_->request_stop();upscaleStop_->request_stop();++contentRevision_;
    if (!renderTimer_.isActive()) renderTimer_.start();
    emit viewStateChanged();
    return true;
}
void QImageView::requestOriginal()
{
    if(!deferred_ || deferred_->watching_)return;
    deferred_->watching_=true;
    const auto Source=deferred_;
    auto* Watcher=new QFutureWatcher<QImage>(this);
    connect(Watcher,&QFutureWatcherBase::finished,this,[this,Source,Watcher] {
        hc::document::DeleteCompletedImageWork(Watcher);
        if(deferred_==Source){Source->watching_=false;adoptOriginal();emit viewStateChanged();}
    });
    Watcher->setFuture(originalFuture());
}
void QImageView::LoadContent(const QImage& Image,const QString& Path,bool Traverse,bool DisplayOnly)
{
    displayOnly_=DisplayOnly;
    if(Image.sizeInBytes()>8*1024*1024)m_undoStack->setUndoLimit(2);
    openImage(Image,QFileInfo(Path).fileName());m_fitMode=FitToWindow;m_zoomLevel=100;m_filePath=Path;m_imageFormat=QFileInfo(Path).suffix().toUpper();
    if(Traverse) SetNavigationSource(Path);
    else {m_dirFiles.clear();m_dirIndex=0;}
    m_undoStack->setClean();updateDisplay();
}
QByteArray QImageView::SerializeContent(const QByteArray& Format,int Quality) const
{
    QByteArray Bytes;QBuffer Buffer(&Bytes);Buffer.open(QIODevice::WriteOnly);
    QImageWriter Writer(&Buffer,Format);Writer.setQuality(Quality);
    return Writer.write(Content())?Bytes:QByteArray{};
}
void QImageView::CommitContent() {m_undoStack->setClean();m_modified=false;cleanModified_=false;}
void QImageView::DisplayAnimationFrame(const QImage& Image){if(Image.isNull()||m_modified||rendering_||pendingEdit_)return;animated_=true;m_displayImage=Image;++contentRevision_;renderStop_->request_stop();renderedKey_.clear();renderError_.clear();updateDisplay();emit imageChanged();}
void QImageView::SetQualityFilter(const QString& Id)
{
    hc::document::SetWindowImageFilter(this,Id);SetDisplayFilter(Id);
}
void QImageView::SetDisplayFilter(const QString& Filter)
{
    if(Filter!="auto") {bool Found=false;for(const auto& Item:hc::document::ImageFilterRegistry::Filters())Found|=Item.id_==Filter;if(!Found)return;}
    if(filter_==Filter)return;
    filter_=Filter;renderError_.clear();renderedKey_.clear();shownUpscaled_={};renderStop_->request_stop();upscaleStop_->request_stop();updateDisplay();emit viewStateChanged();
}
bool QImageView::ApplyCrop(const QRect& Rect)
{
    if(!adoptOriginal())return false;
    const auto Crop=Rect.intersected(m_displayImage.rect());if(Crop.isEmpty())return false;
    const auto Before=m_displayImage;m_displayImage=m_displayImage.copy(Crop);
    m_undoStack->push(new ImageEditCommand(&m_displayImage,Before,m_displayImage,"Crop"));setModifiedState(true);updateDisplay();return true;
}
bool QImageView::ApplyResize(const QSize& Size,const QString& Filter)
{
    if(!adoptOriginal())return false;
    if(Size.isEmpty()||m_displayImage.isNull()||pendingEdit_)return false;
    hc::document::ImageRenderRequest Request;Request.source_=m_displayImage;Request.outputSize_=Size;Request.filter_=Filter;
    Request.sourceToOutput_.scale(double(Size.width())/m_displayImage.width(),double(Size.height())/m_displayImage.height());
    return startImageEdit(Request,"Resize");
}
bool QImageView::ApplyComposite(const QImage& Image,const QRectF& Rect,double Angle)
{
    if(!adoptOriginal())return false;
    if(Image.isNull()||Rect.isEmpty()||m_displayImage.isNull()||pendingEdit_)return false;
    hc::document::ImageRenderRequest Request;Request.source_=Image;Request.outputSize_=m_displayImage.size();Request.filter_=filter_;Request.transparentBoundary_=true;
    Request.sourceToOutput_.translate(Rect.center().x(),Rect.center().y());Request.sourceToOutput_.rotate(Angle);
    Request.sourceToOutput_.translate(-Rect.width()/2,-Rect.height()/2);Request.sourceToOutput_.scale(Rect.width()/Image.width(),Rect.height()/Image.height());
    return startImageEdit(Request,"Composite");
}
hc::document::ImageRenderRequest QImageView::renderRequest() const
{
    hc::document::ImageRenderRequest Request;Request.source_=m_displayImage;Request.filter_=filter_;
    if(deferred_)Request.originalSize_=deferred_->size_;
    const auto Viewport=m_scrollArea->viewport()->size().expandedTo(QSize(1,1));auto Logical=m_displayImage.size();
    switch(m_fitMode) {
    case OriginalSize:Logical=m_displayImage.size()*(m_zoomLevel/100);break;
    case FitToWindow:Logical=m_displayImage.size().scaled(Viewport,Qt::KeepAspectRatio);break;
    case FitWidth:Logical=m_displayImage.size()*(double(Viewport.width())/m_displayImage.width());break;
    case FitHeight:Logical=m_displayImage.size()*(double(Viewport.height())/m_displayImage.height());break;
    case StretchToWindow:Logical=Viewport;break;
    }
    Request.outputSize_=(m_fitMode==OriginalSize?m_displayImage.size()*(m_zoomLevel/100):(Logical*devicePixelRatioF())).expandedTo(QSize(1,1));
    Request.sourceToOutput_.scale(double(Request.outputSize_.width())/m_displayImage.width(),double(Request.outputSize_.height())/m_displayImage.height());
    const auto Visible=(Viewport*devicePixelRatioF()).expandedTo(QSize(1,1));
    if(m_editTool==None&&!m_compositeMode
        && (Request.outputSize_.width()>Visible.width()||Request.outputSize_.height()>Visible.height())) {
        const QPoint Origin(qBound(0,qRound(m_scrollArea->horizontalScrollBar()->value()*devicePixelRatioF()),qMax(0,Request.outputSize_.width()-Visible.width())),
                            qBound(0,qRound(m_scrollArea->verticalScrollBar()->value()*devicePixelRatioF()),qMax(0,Request.outputSize_.height()-Visible.height())));
        Request.tile_=QRect(Origin,Visible).adjusted(-64,-64,64,64).intersected(QRect(QPoint(),Request.outputSize_));
    }
    return Request;
}

bool QImageView::startImageEdit(hc::document::ImageRenderRequest Request,const QString& Label)
{
    if(pendingEdit_||!hc::document::ImageFilterRegistry::Resolve(Request.filter_,Request.sourceToOutput_).kernel_)return false;
    pendingEdit_=true;renderError_.clear();setEnabled(false);editStop_=std::make_shared<std::stop_source>();Request.stop_=editStop_->get_token();
    const auto Revision=contentRevision_;const auto Before=m_displayImage;auto* Watcher=new QFutureWatcher<hc::document::ImageRenderResult>(this);
    connect(Watcher,&QFutureWatcherBase::finished,this,[this,Watcher,Revision,Before,Label]{
        const auto Result=Watcher->result();hc::document::DeleteCompletedImageWork(Watcher);pendingEdit_=false;setEnabled(true);
        if(Revision!=contentRevision_){emit viewStateChanged();return;}
        if(!Result.error_.isEmpty()){renderError_=Result.error_;emit viewStateChanged();return;}
        m_displayImage=Label=="Composite"?Before:Result.image_;
        if(Label=="Composite"){QPainter Painter(&m_displayImage);Painter.drawImage(0,0,Result.image_);}
        m_undoStack->push(new ImageEditCommand(&m_displayImage,Before,m_displayImage,Label));setModifiedState(true);updateDisplay();
    });Watcher->setFuture(QtConcurrent::run(imagePool_.get(),[Request]{return hc::document::ResampleImage(Request);}));return true;
}
