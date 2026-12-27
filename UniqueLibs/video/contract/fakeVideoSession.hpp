#pragma once
#include "videoSession.hpp"
#include <QElapsedTimer>
#include <QTimer>
#include <optional>

namespace hc::video
{
    // Configure on the owner thread before Open. Signals are queued like the host.
    // Inject a transient event at any time with Notify/Fail.
    class FakeVideoSession final : public IVideoSession
    {
      public:
        explicit FakeVideoSession(QObject *Parent = nullptr);
        void SetMedia(MediaInfo Info) { media_ = std::move(Info); }
        void SetOpenFailure(std::optional<Failure> Error) { failure_ = std::move(Error); }
        void SetThumbnail(QImage Image) { thumbnail_ = std::move(Image); }
        void SetScene(QImage Image) { scene_ = std::move(Image); }
        void SetSubtitleEncoding(QString Encoding) { encoding_ = std::move(Encoding); }
        void SetBufferedMs(qint64 Time) { bufferedMs_ = Time; }
        void Notify(const Notice &N) { emit Notified(N); }
        void Fail(const Failure &Error);
        void SetSurface(Surface Handle) { publishSurface(std::move(Handle)); }
        void Submit(const Command &C) override;

      private:
        void apply(Command C);
        void update(PlaybackSnapshot S);
        void tick();
        MediaInfo media_;
        OpenRequest request_;
        std::optional<Failure> failure_;
        QImage thumbnail_, scene_;
        QString encoding_;
        qint64 bufferedMs_ = -1;
        QTimer timer_;
        QElapsedTimer clock_;
        qint64 sequence_ = 0;
    };
} // namespace hc::video
