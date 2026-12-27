#pragma once
#include "videoTypes.hpp"
#include <QImage>
#include <QByteArray>
#include <QPoint>
#include <utility>
#include <stop_token>
#include <mutex>
#include <condition_variable>

namespace hc::video
{
    // Engine owns one renderer per active track. Calls serialized on its worker,
    // never GUI. Open reads a sidecar or a manual file. Embedded tracks (id_ is the
    // AVStream index) use OpenEmbedded + Feed: the engine passes the packets its own demuxer
    // reads, so a large file on a network share is never read a second time.
    // Discover returns external tracks only.
    // Renderer owns caches/temp files until Close or destruction. Returned implicitly
    // shared pixels remain valid until the last consumer releases its copy.
    // Pass media time minus subtitle delay. Coordinates relative to the top-left of
    // the video rectangle after fit/rotation, physical pixels. Empty list = clear.
    struct SubtitleLayer
    {
        QPoint origin_;
        QImage pixels_; // Format_ARGB32_Premultiplied, immutable
        int textPadding_ = 0; // Outside the line box. Native ASS and bitmap bounds include every pixel.
    };
    // Codec parameters of an embedded stream. codecId_ is AVCodecID. fonts_ holds the
    // container's font attachments (file name, bytes). canvas_ is empty when unknown.
    struct SubtitleStream
    {
        int codecId_ = 0;
        QByteArray extradata_;
        QSize canvas_;
        QList<std::pair<QString, QByteArray>> fonts_;
        bool local_ = false; // the media is on a local disk: a background read of the whole file is allowed
    };
    struct SubtitlePacket
    {
        qint64 startMs_ = 0, durationMs_ = 0; // 0 = until the next packet
        QByteArray data_;
    };
    class ISubtitleRenderer
    {
      public:
        virtual ~ISubtitleRenderer() = default;
        virtual QList<SubtitleTrack> Discover(const QString &MediaPath, int FirstId) = 0;
        virtual bool Open(const QString &MediaPath, const SubtitleTrack &Track, QString &Error) = 0;
        virtual bool OpenEmbedded(const QString &MediaPath, const SubtitleTrack &Track, const SubtitleStream &Stream,
                                  QString &Error) = 0;
        // Packets arrive in demux order, ahead of Render's time. The same packet can arrive again after a seek.
        virtual void Feed(const SubtitlePacket &Packet) = 0;
        // The demuxer jumped: drop decoder state, keep decoded cues that stay valid.
        virtual void Flush() = 0;
        virtual void Close() = 0;
        virtual void SetStyle(const SubtitleStyle &Style, bool Secondary) = 0;
        virtual void SetViewport(QSize VideoPixels, bool Pip, double Dpr = 1.) = 0;
        virtual QList<SubtitleLayer> Render(qint64 PositionMs) = 0;
    };
    using SubtitleFactory = std::unique_ptr<ISubtitleRenderer> (*)();
    // One gate per Open. The engine enters Scope on each pool callback. File readers
    // construct Guard BEFORE opening any file, keep it until all handles are closed,
    // and abort when Cancelled() is true. Token() supports std::stop_callback for I/O.
    // Outside an engine callback the guard is inert (e.g. standalone subtitle tests).
    class SubtitleReads
    {
        inline static thread_local SubtitleReads *current_ = nullptr;
        std::stop_source stop_;
        std::mutex mutex_;
        std::condition_variable closed_;
        int readers_ = 0;

      public:
        struct Scope
        {
            explicit Scope(SubtitleReads &Reads) : previous_(std::exchange(current_, &Reads)) {}
            ~Scope() { current_ = previous_; }
            Q_DISABLE_COPY_MOVE(Scope)
          private:
            SubtitleReads *previous_;
        };
        class Guard
        {
            Q_DISABLE_COPY_MOVE(Guard)
          public:
            Guard()
            {
                if (owner_)
                {
                    std::lock_guard Lock(owner_->mutex_);
                    ++owner_->readers_;
                }
            }
            ~Guard()
            {
                if (owner_)
                {
                    std::lock_guard Lock(owner_->mutex_);
                    if (!--owner_->readers_)
                        owner_->closed_.notify_all();
                }
            }
            std::stop_token Token() const { return owner_ ? owner_->stop_.get_token() : std::stop_token{}; }
            bool Cancelled() const { return Token().stop_requested(); }

          private:
            SubtitleReads *owner_ = current_;
        };
        void CancelAndWait()
        {
            stop_.request_stop();
            std::unique_lock Lock(mutex_);
            closed_.wait(Lock, [&] { return !readers_; });
        }
    };
} // namespace hc::video
