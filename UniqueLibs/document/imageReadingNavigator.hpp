#pragma once
#include <QCache>
#include <QImage>
#include <QWidget>
#include <QTimer>
#include <memory>
#include <stop_token>

class QComboBox;
class QIcon;
class QLabel;
class QMenu;
class QPainter;
class QRectF;
class QToolButton;
namespace hc::document
{
class ImageReadingView;
struct ImageBook;
class ReadingProgressSlider;
class ReadingPreviewStrip;
class ImageReadingNavigator final : public QWidget
{
    Q_OBJECT
  public:
    explicit ImageReadingNavigator(ImageReadingView *Reader);
    ~ImageReadingNavigator() override;
    void Sync();
    void Reveal();
    void FocusControls();
    // Hides an unpinned navigator unless the pointer, the focus or a popup still uses it.
    void HideIdle();
    // Opens the page list; the reading context menu and the shared page list command use it too.
    void ShowPages();
    bool Pinned() const;
    void SetPinned(bool On);
    void SetOptionsMenu(QMenu *Menu);
    // Shared look of the reading overlays: the full screen capsule and the loading notice match this pill.
    static QString OverlayStyleSheet(const QString &Root);
    static QIcon OverlayIcon(const QString &Name);
    static void PaintOverlay(QPainter &Painter, const QRectF &Rect, qreal Radius, int Shadow = 0);
  signals:
    void ModeRequested(int Mode);
    void PinnedChanged(bool Pinned);
  protected:
    bool eventFilter(QObject *Object, QEvent *Event) override;
    void hideEvent(QHideEvent *Event) override;
    void paintEvent(QPaintEvent *) override;
  private:
    friend class ImageReadingView;
    void position();
    void showPages();
    void updatePreview(bool PointerOnly = false);
    void closePreview();
    void resetPreview();
    void loadPreviewPage();
    ImageReadingView *reader_;
    ReadingProgressSlider *progress_;
    ReadingPreviewStrip *preview_;
    QLabel *position_;
    QComboBox *mode_, *fit_;
    QToolButton *pages_, *previousVolume_, *previous_, *next_, *nextVolume_, *minus_, *plus_, *pin_, *more_;
    QTimer idle_, message_;
    QTimer previewLoad_;
    QCache<int, QImage> previewImages_{12 * 1024}; // KiB, decoded and in memory for this reader only.
    QList<int> previewWanted_;
    std::shared_ptr<ImageBook> previewBook_;
    std::shared_ptr<std::stop_source> previewStop_;
    quint64 previewGeneration_ = 0;
    int previewPage_ = -1;
    int previewValue_ = -1, previewDirection_ = 0;
    bool previewBackground_ = false;
    bool eligible_ = false;
    int lastMode_ = -1;
    QString lastError_;
};
} // namespace hc::document
