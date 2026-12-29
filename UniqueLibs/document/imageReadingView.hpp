#pragma once
#include <functional>
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "imageBook.hpp"
#include "imageQuality.hpp"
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

class ImageReadingTests;
class QAction;
class QMenu;
class QPainter;
namespace hc::document
{
class ImageWatermarkCleaner;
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

class ImageReadingView final : public QAbstractScrollArea, public ImageQualityTarget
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
    // Dark surround: every image in full screen, and also books in a panel preview.
    enum class Backdrop { Theme, DarkBooks, Dark };
    void SetBackdrop(Backdrop Value);
    void SetRightToLeft(bool Enabled);
    void BindLibrary(bool Rtl, bool WebtoonMode, const QJsonObject& Position, bool Private, int Readable);
    bool LibraryReady() const;
    bool LibraryEnd() const;
    int AdjacentChapter(int Direction) const;
    void SetLibraryBack(std::function<bool()> Back) { libraryBack_ = std::move(Back); }
    void ToggleBookmark();
    void SetCover(bool Enabled);
    void SetSplit(bool Enabled);
    bool IsBook() const override { return true; }
    QString QualityFilter() const override { return filter_; }
    void SetQualityFilter(const QString &Id) override { SetFilter(Id); }
    ImageAdjustment Adjustment() const override { return adjustment_; }
    void SetAdjustment(const ImageAdjustment &Value) override;
    ImageCompare Compare() const override { return compare_; }
    void SetCompare(ImageCompare Value) override;
    ImageQualityStatus QualityStatus() const override;
    QImage QualitySample(QSize Size) const override;
    QWidget *SceneViewport() const override { return viewport(); }
    QPointF SceneOrigin() const override;
    QList<ImageSceneSlice> SceneSlices(const QRectF &Area) const override;
    void ScrollScene(double Distance) override;
    std::shared_ptr<ImageBook> Book() const { return book_; }
    int CurrentPage() const { return index_; }
    // The pages on screen: one, or both of a spread.
    QList<int> ShownPages() const;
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
    // 변환해서 저장할 때 쓴다. 고칠 수 없는 책이면 비어 있고 Reason 에 까닭을 적는다.
    std::shared_ptr<ImageWatermarkCleaner> WatermarkCleaner(QString *Reason = nullptr);
  signals:
    void Changed();
    void VolumeChanged(const QString &Path);
    void LibraryStep(int Direction);
    void LibraryEndRequested();
    void LibraryDirection(bool Rtl);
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
    friend class ::ImageReadingTests;
    ImageWatermarkController *watermarks_ = nullptr;
    bool watermarkToolVisible_ = true;
    struct Placement
    {
        int page_;
        QRectF rect_;
        QRect crop_;
    };
    // One rendered part of a page. The adjustment is applied to a copy, so moving a slider
    // never reads or resamples the page again.
    struct RenderedTile
    {
        QImage image_;      // Before the adjustment; covers area_.
        QRect area_, tile_; // Output coordinates. A sharpened tile also holds the neighbours the filter reads.
        double scale_ = 1;  // Screen pixels of one original pixel.
        int upscale_ = 0;   // The factor of the AI model, 0 for the filter alone.
        QString shownKey_;
        QImage shown_;
        QRect Inner() const { return tile_.translated(-area_.topLeft()); }
        const QImage &Shown(const ImageAdjustment &Value, bool Parallel);
    };
    struct PresentedTile
    {
        QRectF rect_;
        QImage image_, plain_; // With and without the adjustment.
        QRectF source_;        // The part of plain_ that belongs to rect_.
        int upscale_ = 0;
    };
    QSizeF webtoonPageSize(const QSize &SourceSize) const;
    QList<Placement> webtoonPlacements(qreal Position, qreal Begin, qreal End, qreal Width) const;
    QList<Placement> placements(int Index = -1, bool FullWidth = false) const;
    bool canPairWithNext(int Index) const;
    int groupCount(int Index) const;
    int previousGroup() const;
    void navigateTo(int Index, double Relative, bool Turn);
    bool layoutReady(int Index) const;
    void rememberSize(int Page, QSize Size);
    const ImagePageContent* pageSource(int Page) const;
    // Full replaces a scaled first copy by the original, or by a copy of the given size.
    void requestSource(int Page, bool Full = false, QSize Decoded = {});
    void startReadingAnalysis();
    QString renderKey(const Placement &Place, const QRect &Tile, bool Upscaled = false) const;
    QString renderKey(const Placement &Place, const QRect &Tile, bool Upscaled, bool Halo) const;
    QList<QRect> visibleTiles(const Placement &Place, const QRectF &Region) const;
    int tileCost(const QRect &Tile) const;
    int shownCost(const QList<Placement> &Places) const; // What the screen needs in tiles_, in KiB.
    // The finished tile, or the one without the sharpening border until that is ready (Exact is false then).
    RenderedTile *renderedTile(const Placement &Place, const QRect &Tile, bool Upscaled, bool *Exact = nullptr) const;
    PresentedTile present(const Placement &Place, RenderedTile &Tile) const;
    void paintTiles(QPainter &Painter);
    bool paintGroup(QPainter &Painter);
    ImageRenderRequest renderRequest(const Placement &Place, const QRect &Tile, const ImagePageContent &Page) const;
    ImageUpscaleState upscaleState(const Placement &Place) const;
    // Starts at most one AI job; false when nothing had to be started for this tile.
    bool requestUpscale(const Placement &Place, const QRect &Tile);
    void stopUpscale();
    void trackUpscale(bool Waiting);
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
    // A page turn must never place a visited spread's first page at the end of another spread.
    QSet<int> spreadStarts_;
    int direction_ = 1;
    qreal webtoonLookahead_ = 1;
    QElapsedTimer scrollClock_;
    QList<PresentedTile> presentedTiles_;
    bool standIn_ = false; // The frame shows a tile whose exact version is still being made.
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
    mutable QCache<QString, RenderedTile> tiles_{128 * 1024};
    struct UpscaleWork
    {
        QString key_;
        RenderWork work_;
    };
    std::shared_ptr<ImageUpscaler> upscaler_;
    std::optional<UpscaleWork> upscaleWork_;
    QHash<int, QString> upscaleErrors_; // Pages the model could not enlarge.
    QString upscaleError_;              // No GPU or a damaged installation: true for every page.
    QTimer upscaleTimer_;
    bool upscaleSlow_ = false;
    QHash<QString, RenderWork> pending_;
    QHash<int, QString> pageErrors_, pageWarnings_;
    int listingNoticePage_ = -1; // The page that says that the archive is damaged.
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
    Backdrop backdrop_ = Backdrop::Theme;
    bool darkSurround() const { return backdrop_ == Backdrop::Dark || (backdrop_ == Backdrop::DarkBooks && mode_ != Single); }
    QBrush surroundBrush() const;
    QColor surroundText() const;
    bool analysisStarted_ = false, expansionStarted_ = false;
    QString filter_ = hc::defaults::edit::ImageReading()["filter"].toString(), error_;
    bool rtl_ = ComicDirection::Instance().RightToLeft();
    bool cover_ = hc::defaults::edit::ViewValue("imageView/comic/coverAlone").toBool();
    bool split_ = hc::defaults::edit::ImageReading()["split"].toBool();
    bool automaticNext_ = hc::defaults::edit::ImageReading()["automaticNext"].toBool();
    QList<QPair<int, bool>> pendingMoves_;
    std::function<bool(int)> volumeNavigator_;
    std::function<bool()> libraryBack_;
    bool volumePending_ = false, rebuilding_ = false;
    double zoom_ = hc::defaults::edit::ImageReading()["zoom"].toDouble();
    ImageAdjustment adjustment_;
    ImageCompare compare_ = ImageCompare::Adjusted;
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
    bool library_ = false, libraryPresented_ = false, libraryPrivate_ = false;
    int libraryLimit_ = 0;
    QPoint pressPoint_;
    bool dragging_ = false, private_ = false, suspended_ = false;
    QPoint dragPoint_;
    QJsonObject bookmark_;
    ImagePageContent currentSource_;
    QHash<int,QImage> previews_;
};
} // namespace hc::document
