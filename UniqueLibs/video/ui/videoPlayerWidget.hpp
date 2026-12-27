#pragma once
#include "contract/videoSession.hpp"
#include "videoCommands.hpp"
#include <QWidget>
#include <QPointer>
#include <QTimer>
#include <QElapsedTimer>
class QLabel;
class QMenu;
class QVBoxLayout;
class QAbstractButton;
class QScrollArea;
namespace hc::video
{
    class VideoSurface;
    class VideoTimeline;
    class VideoVolume;
    class VideoOverlay;
    class VideoButton;
    class VideoPlayerWidget : public QWidget
    {
        Q_OBJECT
      public:
        enum class Mode
        {
            Panel,
            Viewer,
            Full,
            Pip
        };
        enum class Menu
        {
            Subtitle,
            Audio,
            Speed,
            More
        };
        VideoPlayerWidget(IVideoSession *Session, Mode View = Mode::Panel, QWidget *Parent = nullptr);
        ~VideoPlayerWidget() override;
        // Hidden stack pages must not raise the minimum size of the host panel or viewer.
        QSize minimumSizeHint() const override { return {0, 0}; }
        void SetMedia(QString Title, bool Network = false);
        void SetFileStepEnabled(bool Enabled);
        virtual void SetSettings(const QJsonObject &Settings);
        // Supplying an empty sequence explicitly disables a default binding.
        void SetKeys(const VideoKeys &Overrides);
        bool Execute(const QString &CommandId);
        void ShowOsd(const QString &Text, int DurationMs = 1400);
        QMenu *CreateMenu(Menu Kind, QWidget *Parent);
        void ToggleFullscreen();
        bool Fullscreen() const { return mode_ == Mode::Full || full_; }
        bool Narrow() const { return narrow_; }
        void SetAway(bool Away);
        bool IsAway() const { return away_; }
        void SetConversionAvailable(bool Available)
        {
            conversionAvailable_ = Available;
            if (full_) full_->SetConversionAvailable(Available);
        }
        void ShowFailure(const Failure &Error);
        void ShowNotice(const Notice &Message);
      signals:
        void FileStepRequested(int Direction);
        void PipRequested();
        void ReturnRequested();
        void ClosePipRequested();
        void ViewerRequested();
        void ConvertRequested();
        void ExternalOpenRequested();
        void FileInfoRequested();
        void OpenCancelled();
        void KeyForwarded(QKeyCombination Key);
        void FocusEntered();
        void FullscreenChanged(bool Active);
        void SubtitleChanged(QJsonObject Values);
        void AudioDeviceChanged(QString DeviceId);
        void EndActionChanged(hc::video::EndAction Action);

      protected:
        bool event(QEvent *) override;
        bool eventFilter(QObject *, QEvent *) override;
        void resizeEvent(QResizeEvent *) override;
        void showEvent(QShowEvent *) override;
        void hideEvent(QHideEvent *) override;
        void closeEvent(QCloseEvent *) override;
        void wheelEvent(QWheelEvent *) override;
        void dragEnterEvent(QDragEnterEvent *) override;
        void dropEvent(QDropEvent *) override;
        void reveal();
        bool movingPip_ = false;
        bool ownerAlive_ = false;
        void placeOverlay();
        QWidget *overlay() const;
        VideoSurface *surface_;
        QPointer<IVideoSession> session_;
        QString title_;
        QJsonObject settings_;
        VideoKeys keys_;
        QHash<QString, VideoButton *> buttons_;

      private:
        void syncOverlayControls(bool Visible);
        bool overlayControls_ = false;
        void createControls();
        void arrange();
        void refresh();
        void position();
        void popup(Menu Kind, VideoButton *Button);
        void showInfo();
        void showSubtitle();
        void capture(bool Copy);
        void updatePage();
        void updatePlaybackNotices();
        void setNotice(const Notice &Message);
        QWidget *noticeWindow() const;
        void leaveFull();
        void setVolume(int Level);
        void showOpening();
        QString commandFor(QKeyEvent *Key) const;
        Mode mode_;
        bool conversionAvailable_ = true;
        bool fileStepEnabled_ = true;
        bool narrow_ = false, network_ = false, away_ = false, opening_ = false;
        State last_ = State::Idle;
        VideoOverlay *layer_;
        QWidget *bar_, *page_, *awayPage_, *openingPage_;
        QWidget *awaySymbol_, *awayTitle_, *awayHelp_;
        QLabel *current_, *duration_, *openingTitle_;
        QVBoxLayout *layout_;
        QScrollArea *error_;
        QHash<NoticeKind, QWidget *> notices_;
        QHash<NoticeKind, Notice> playbackNotices_;
        VideoTimeline *timeline_;
        VideoVolume *volume_ = nullptr;
        QPointer<VideoPlayerWidget> full_;
        QPointer<QMenu> popup_;
        QTimer idle_, osd_, click_, delay_, interpolate_;
        QElapsedTimer elapsed_;
        qint64 sceneToken_ = 0;
        QString sceneName_;
        bool copy_ = false;
    };
} // namespace hc::video
