#pragma once
#include <functional>
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "imageBook.hpp"
#include "imageResampler.hpp"
#include <QAbstractScrollArea>
#include <QCache>
#include <QJsonObject>
#include <QSet>
#include <QTimer>
#include <QElapsedTimer>
#include <array>
#include <optional>
#include <stop_token>

class QAction;
class QMenu;
class QPainter;
namespace hc::document
{
class ImageWatermarkController;
class ImageFramePlayer;
class ImageReadingNavigator;
// Shared by all comic tabs until exit or a change to the saved default.
class ComicDirection final : public QObject
{
    Q_OBJECT
  public:
    static ComicDirection &Instance();
    bool RightToLeft() const { return rtl_; }
    void Select(bool Enabled);
    void ApplyDefault(bool Enabled);
  signals:
    void Changed(bool Enabled);
  private:
    ComicDirection();
    bool defaultRtl_;
    bool rtl_;
};

class ImageReadingView final : public QAbstractScrollArea
{
    Q_OBJECT
    std::shared_ptr<QThreadPool> imagePool_ = ImageWorkerPool();
  public:
    enum Mode : int
    {
        Single,
        Comic,
        Webtoon
    };
    explicit ImageReadingView(QWidget *Parent = nullptr);
    ~ImageReadingView() override;
    void Load(std::shared_ptr<ImageBook> Book, const QImage &First = {}, int Start = 0);
    void OpenPath(const QString &Path, const QString &Entry = {}, int RequestedMode = -1);
    void SetMode(Mode Value, bool UserSelected = true);
    void SetFilter(const QString &Id);
    void SetRightToLeft(bool Enabled);
    void SetCover(bool Enabled);
    void SetSplit(bool Enabled);
    void SetAdjustment(const QString &Name, double Value);
    void AddAdjustmentActions(QMenu *Menu);
    void SetAutomaticNext(bool Enabled)
    {
        automaticNext_ = Enabled;
    }
    void SetFit(int Mode);
    void Zoom(double Factor);
    void Move(int Direction, bool OnePage = false);
    void GoTo(int Index, double Relative = 0);
    void OpenVolume(int Direction);
    void LoadVolume(std::shared_ptr<ImageBook> Book);
    void SetVolumeNavigator(std::function<bool(int)> Navigator) { volumeNavigator_ = std::move(Navigator); }
    void SeekProgress(int Value);
    QStringList PageNames() const;
    // Registered navigation commands; the key handling below keeps the same defaults.
    bool RunCommand(const QString& Id);
    void Cancel();
    void RetryPage();
    QJsonObject State() const;
    // No value until the initial comic page or spread has known dimensions.
    std::optional<int> InitialComicHeightDelta() const;
    QImage CurrentImage() const;
    bool HasPresentationImage() const { return pageSource(index_) || !previews_.value(index_).isNull(); }
    QString CurrentName() const;
    bool IsBusy() const;
    void SetGap(int Value);
    void SetPrivate(bool Enabled);
    void Bookmark();
    void OpenBookmark();
    void SavePosition();
    void ToggleAnimation();
    void StepAnimation(int Direction);
    // The right-click menu for the current mode (comic or webtoon terms); the caller owns the menu.
    QMenu *CreateContextMenu(QWidget *Parent = nullptr, std::optional<QPoint> Point = {});
    QMenu *WatermarkMenu(QWidget *Parent);
    QString WatermarkStatus() const;
    QString WatermarkLabel() const;
    bool WatermarkToolVisible() const { return watermarkToolVisible_; }
    void SetWatermarkToolVisible(bool Visible);
    bool ReviewingWatermark() const;
  signals:
    void Changed();
    void VolumeChanged(const QString &Path);
    void FramePresented(int Page);
    // Requests the host owns: the page/image picker (Ctrl+G) and toggling full screen (F11).
    void WorkspaceCommandRequested(const QString &Id);
    void GoToRequested();
    void FullscreenRequested();

  protected:
    bool event(QEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;

  private:
    friend class ImageReadingNavigator;
    friend class ImageWatermarkController;
    ImageWatermarkController *watermarks_ = nullptr;
    bool watermarkToolVisible_ = true;
    struct Placement
    {
        int page_;
        QRectF rect_;
        QRect crop_;
    };
    struct NumericAdjustment
    {
        const char *name_;
        double ImageReadingView::*value_;
        int minimum_, maximum_; // Hundredths, the common unit of the slider and spin box.
    };
    static const std::array<NumericAdjustment, 4> numericAdjustments_;
    QAction *addAdjustmentToggle(QMenu *Menu, const QString &Name, const QString &Label, bool ImageReadingView::*Value);
    void showAdjustmentDialog(const NumericAdjustment &Adjustment, const QString &Label);
    bool paintAdjustmentPreview(QPainter &Painter);
    QSizeF webtoonPageSize(const QSize &SourceSize) const;
    QList<Placement> webtoonPlacements(qreal Position, qreal Begin, qreal End, qreal Width) const;
    QList<Placement> placements(int Index = -1, bool FullWidth = false) const;
    int groupCount(int Index) const;
    bool layoutReady(int Index) const;
    void rememberSize(int Page, QSize Size);
    const ImagePageContent* pageSource(int Page) const;
    // Full replaces a scaled first copy by the original, or by a copy of the given size.
    void requestSource(int Page, bool Full = false, QSize Decoded = {});
    void startReadingAnalysis();
    QString renderKey(const Placement &Place, const QRect &Tile) const;
    QList<QRect> visibleTiles(const Placement &Place, const QRectF &Region) const;
    bool paintGroup(QPainter &Painter);
    void beginTransition();
    void trimSourceWork();
    void forgetPassingErrors();
    void rebuild(bool KeepAnchor = true);
    void request(const Placement &Place, const QRect &Tile);
    void prefetch();
    std::optional<int> missingAhead() const;
    bool readsPrivately() const;
    static constexpr int PagesAhead = 5;
    void expandSubpages();
    struct RenderWork
    {
        int page_;
        QRect tile_;
        std::shared_ptr<std::stop_source> stop_;
    };
    bool renderCurrent(const QString &Key, const RenderWork &Work) const;
    QHash<int, std::shared_ptr<std::stop_source>> sourceStops_;
    QSet<int> knownSizes_;
    QHash<int, quint64> contentVersions_;
    QHash<int, int> previousGroups_;
    int direction_ = 1;
    qreal webtoonLookahead_ = 1;
    QElapsedTimer scrollClock_;
    struct PresentedTile { QRectF rect_; QImage image_; };
    QList<PresentedTile> presentedTiles_;
    int presentedPage_ = -1, presentedLastPage_ = -1;
    quint64 presentedGeneration_ = 0;
    QElapsedTimer transitionClock_;
    double lastTransitionMs_ = 0;
    bool transitionPending_ = false;
    quint64 renderRequests_ = 0, sourceReads_ = 0, presentedFrames_ = 0;
    QColorSpace displayColor_;
    QString displayColorKey_;
    void changed();
    void persist();
    void invalidateRenders();
    void resetAnimation();
    void openVolumePath(const QString &Path);
    void openSiblingBook(int Direction);
    qreal scrollPosition() const;
    qreal scrollPositionForProgress(int Value) const;
    void setScrollPosition(qreal Value);
    QString historyFile() const;
    std::shared_ptr<ImageBook> book_;
    QVector<QSize> sizes_;
    QVector<qreal> webtoonTops_;
    mutable QCache<int, ImagePageContent> sources_{384 * 1024};
    QCache<QString, QImage> tiles_{128 * 1024};
    QHash<QString, RenderWork> pending_;
    QHash<int, QString> pageErrors_, pageWarnings_;
    // Failed pages that may be read later, for example because the server did not answer in time.
    QSet<int> passingErrors_;
    std::uint64_t generation_ = 0;
    std::uint64_t bookGeneration_ = 0;
    std::shared_ptr<std::stop_source> bookStop_ = std::make_shared<std::stop_source>();
    int workers_ = 0, index_ = 0;
    int fit_ = hc::defaults::edit::ImageReading()["fit"].toInt();
    int webtoonFit_ = hc::defaults::edit::ImageReading()["webtoonFit"].toInt();
    int splitPart_ = hc::defaults::edit::ImageReading()["part"].toInt();
    int gap_ = hc::defaults::edit::ImageReading()["gap"].toInt();
    Mode mode_ = Mode(hc::defaults::edit::ImageReading()["mode"].toInt());
    QString modeOrigin_ = "legacy";
    bool analysisStarted_ = false, expansionStarted_ = false;
    QString filter_ = hc::defaults::edit::ImageReading()["filter"].toString(), error_;
    bool rtl_ = ComicDirection::Instance().RightToLeft();
    bool cover_ = hc::defaults::edit::ViewValue("imageView/comic/coverAlone").toBool();
    bool split_ = hc::defaults::edit::ImageReading()["split"].toBool();
    bool automaticNext_ = hc::defaults::edit::ImageReading()["automaticNext"].toBool();
    QList<QPair<int, bool>> pendingMoves_;
    std::function<bool(int)> volumeNavigator_;
    bool volumePending_ = false, rebuilding_ = false;
    double zoom_ = hc::defaults::edit::ImageReading()["zoom"].toDouble();
    double brightness_ = hc::defaults::edit::ImageReading()["brightness"].toDouble();
    double contrast_ = hc::defaults::edit::ImageReading()["contrast"].toDouble();
    double gamma_ = hc::defaults::edit::ImageReading()["gamma"].toDouble();
    double sharpness_ = hc::defaults::edit::ImageReading()["sharpness"].toDouble();
    bool grayscale_ = hc::defaults::edit::ImageReading()["grayscale"].toBool();
    bool invert_ = hc::defaults::edit::ImageReading()["invert"].toBool();
    std::optional<std::pair<double ImageReadingView::*, double>> adjustmentPreview_;
    qreal extent_ = 0;
    qreal width_ = 0;
    double relative_ = 0;
    QTimer saveTimer_;
    ImageFramePlayer *animation_ = nullptr;
    ImageReadingNavigator *navigator_ = nullptr;
    QAction *retry_ = nullptr;
    int animationPage_ = -1;
    bool animationPending_ = false;
    std::uint64_t animationGeneration_ = 0;
    bool dragging_ = false, private_ = false, suspended_ = false;
    QPoint dragPoint_;
    QJsonObject bookmark_;
    ImagePageContent currentSource_;
    QHash<int,QImage> previews_;
};
} // namespace hc::document
