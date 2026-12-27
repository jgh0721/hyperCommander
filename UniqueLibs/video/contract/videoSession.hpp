#pragma once
#include "videoTypes.hpp"
#include <QObject>
#include <QImage>

namespace hc::video
{
    // QObject affinity is the GUI thread. All commands return immediately. Implementations
    // queue slow work, cancel obsolete opens/seeks and publish on this same thread.
    // The creator owns the session (or uses a QObject parent). Close permits another
    // Open. ReleaseFile signals FileReleased once all file users have drained.
    // SetViewport({}, dpr) suspends presentation only. SetLoop(-1,-1) clears A-B.
    // SeekBy uses a signed delta. StepFrame is +/-1. Rotation is 0,90,180,270.
    // Image replies echo the caller's token, a null QImage indicates failure.
    class IVideoSession : public QObject
    {
        Q_OBJECT
      public:
        using QObject::QObject;
        const MediaInfo &Info() const { return info_; }
        const PlaybackSnapshot &Snapshot() const { return snapshot_; }
        Surface CurrentSurface() const { return surface_; }
        void Open(OpenRequest Request)
        {
            Command C{Action::Open};
            C.request_ = Request;
            Submit(C);
        }
        void Close()
        {
            Command C{Action::Close};
            Submit(C);
        }
        void Play()
        {
            Command C{Action::Play};
            Submit(C);
        }
        void Pause()
        {
            Command C{Action::Pause};
            Submit(C);
        }
        void Toggle()
        {
            Command C{Action::Toggle};
            Submit(C);
        }
        void Stop()
        {
            Command C{Action::Stop};
            Submit(C);
        }
        void SeekTo(qint64 PositionMs, SeekMode Option = SeekMode::Exact)
        {
            Command C{Action::SeekTo};
            C.positionMs_ = PositionMs;
            C.seekMode_ = Option;
            Submit(C);
        }
        void SeekBy(qint64 PositionMs, SeekMode Option = SeekMode::Exact)
        {
            Command C{Action::SeekBy};
            C.positionMs_ = PositionMs;
            C.seekMode_ = Option;
            Submit(C);
        }
        void StepFrame(int Value)
        {
            Command C{Action::StepFrame};
            C.value_ = Value;
            Submit(C);
        }
        void SetRate(double Rate)
        {
            Command C{Action::SetRate};
            C.rate_ = Rate;
            Submit(C);
        }
        void SetAudioDevice(QString DeviceId)
        {
            if (DeviceId.size() > MaxAudioDeviceId || DeviceId.contains(QChar::Null))
                return;
            Command C{Action::SetAudioDevice};
            C.text_ = std::move(DeviceId);
            Submit(C);
        }
        void SetVolume(int Value)
        {
            Command C{Action::SetVolume};
            C.value_ = Value;
            Submit(C);
        }
        void SetMuted(bool Enabled)
        {
            Command C{Action::SetMuted};
            C.enabled_ = Enabled;
            Submit(C);
        }
        void SelectAudio(int Value)
        {
            Command C{Action::SelectAudio};
            C.value_ = Value;
            Submit(C);
        }
        void SelectSubtitle(int Value)
        {
            Command C{Action::SelectSubtitle};
            C.value_ = Value;
            Submit(C);
        }
        void SelectSecondarySubtitle(int Value)
        {
            Command C{Action::SelectSecondarySubtitle};
            C.value_ = Value;
            Submit(C);
        }
        void AddSubtitleFile(QString Text)
        {
            Command C{Action::AddSubtitleFile};
            C.text_ = Text;
            Submit(C);
        }
        void SetSubtitleDelay(qint64 PositionMs)
        {
            Command C{Action::SetSubtitleDelay};
            C.positionMs_ = PositionMs;
            Submit(C);
        }
        void SetAudioDelay(qint64 PositionMs)
        {
            Command C{Action::SetAudioDelay};
            C.positionMs_ = PositionMs;
            Submit(C);
        }
        void SetLoop(qint64 PositionMs = -1, qint64 EndMs = -1)
        {
            Command C{Action::SetLoop};
            C.positionMs_ = PositionMs;
            C.endMs_ = EndMs;
            Submit(C);
        }
        void SetAspect(Aspect Option)
        {
            Command C{Action::SetAspect};
            C.aspect_ = Option;
            Submit(C);
        }
        void SetRotation(int Value)
        {
            Command C{Action::SetRotation};
            C.value_ = Value;
            Submit(C);
        }
        void SetFit(Fit Option)
        {
            Command C{Action::SetFit};
            C.fit_ = Option;
            Submit(C);
        }
        void SetSubtitleStyle(SubtitleStyle Style)
        {
            Command C{Action::SetSubtitleStyle};
            C.style_ = Style;
            Submit(C);
        }
        void SetEndAction(EndAction Option)
        {
            Command C{Action::SetEndAction};
            C.endAction_ = Option;
            Submit(C);
        }
        void ShowOsd(QString Text, int Value = 1500)
        {
            Command C{Action::ShowOsd};
            C.text_ = Text;
            C.value_ = Value;
            Submit(C);
        }
        void RequestThumbnail(qint64 PositionMs, QSize Size, qint64 Token = 0)
        {
            Command C{Action::RequestThumbnail};
            C.positionMs_ = PositionMs;
            C.size_ = Size;
            C.token_ = Token;
            Submit(C);
        }
        void CaptureScene(bool Enabled = true, qint64 Token = 0)
        {
            Command C{Action::CaptureScene};
            C.enabled_ = Enabled;
            C.token_ = Token;
            Submit(C);
        }
        void SetViewport(QSize Size, double Dpr = 1)
        {
            Command C{Action::SetViewport};
            C.size_ = Size;
            C.dpr_ = Dpr;
            if (C.size_.isEmpty())
                C.size_ = {0, 0};
            Submit(C);
        }
        // Visibility of the toolbar over the image. This never changes the swap chain size.
        void SetOverlayControls(bool Visible)
        {
            Command C{Action::SetOverlayControls};
            C.enabled_ = Visible;
            Submit(C);
        }
        void SetPlace(Place Option)
        {
            Command C{Action::SetPlace};
            C.place_ = Option;
            Submit(C);
        }
        void Retry()
        {
            Command C{Action::Retry};
            Submit(C);
        }
        void ReleaseFile()
        {
            Command C{Action::ReleaseFile};
            Submit(C);
        }
        virtual void Submit(const Command &C) = 0;
      signals:
        void InfoChanged(const hc::video::MediaInfo &Info);
        void SnapshotChanged(const hc::video::PlaybackSnapshot &Snapshot);
        void PositionChanged(qint64 PositionMs, qint64 BufferedMs); // <=10 Hz, interpolate in UI
        void SurfaceChanged(hc::video::Surface Handle);
        void Notified(const hc::video::Notice &Message);
        void Failed(const hc::video::Failure &Error);
        void Ended();
        void ThumbnailReady(qint64 Token, qint64 PositionMs, const QImage &Image);
        void SceneReady(qint64 Token, const QImage &Image);
        // TakePip completes exactly once. FileReleased is reserved for an actual release.
        void PipTaken(hc::video::OpenRequest Request);
        void PipUnavailable();
        void FileReleased();

      protected:
        void publishInfo(const MediaInfo &Info)
        {
            info_ = Info;
            emit InfoChanged(info_);
        }
        void publishSnapshot(const PlaybackSnapshot &State)
        {
            snapshot_ = State;
            emit SnapshotChanged(snapshot_);
        }
        void publishPosition(qint64 Position, qint64 Buffered)
        {
            snapshot_.positionMs_ = Position;
            snapshot_.bufferedMs_ = Buffered;
            emit PositionChanged(Position, Buffered);
        }
        void publishSurface(Surface Handle)
        {
            surface_ = std::move(Handle);
            emit SurfaceChanged(surface_);
        }

      private:
        MediaInfo info_;
        PlaybackSnapshot snapshot_;
        Surface surface_;
    };
} // namespace hc::video
