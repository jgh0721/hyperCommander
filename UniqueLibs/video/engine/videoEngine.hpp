#pragma once
#include "contract/videoSession.hpp"
#include "contract/subtitleRenderer.hpp"

namespace hc::video
{
    enum class WindowStep
    {
        Open,
        Seek,
        Read
    };
    struct PlaybackProbe
    {
        std::atomic<int> exportOpens_{};
        std::function<void(bool)> exportOpen_;
        std::atomic<qint64> openMs_{}, infoMs_{}, seekMs_{}, decodeMs_{};
        std::atomic<int> seekCount_{}, losses_{}, gaps_{}, devices_{}, nonRef_{}, jump_{}, frames_{}, warp_{};
        std::atomic<qint64> maxLag_{}, clock_{-1}, lag_{}, readMs_{};
        std::function<void(qint64)> beforeDecode_, beforeRead_;
        std::atomic<QSize> presentedSize_{};
        std::function<void(QRect, const QList<SubtitleLayer> &, const QImage &)> presented_;
        bool readFrame_ = false;
        std::function<bool()> removeDevice_;
        qint64 queueLimit_ = 96LL * 1024 * 1024;
        bool unknownDuration_ = false, readPixel_ = false;
        int windowStallMs_ = 0;
        std::function<bool(WindowStep)> failWindow_;
        std::atomic<int> windowStarts_{}, windowNotices_{}, rejectPresents_{};
        std::atomic<int> pixel_{-1}, vp_{}, busy_{}, presents_{}, loseExport_{}, draws_{};
        std::atomic<qint64> marker_{-1}, shown_{-1}, hidden_{-1}, lastSample_{-1};
        std::function<bool(qint64)> acceptCue_;
    };
    struct EngineOptions
    {
        SubtitleFactory subtitles_ = nullptr;
        int (*select_)(const QList<SubtitleTrack> &, const QString &) = nullptr;
        QList<SubtitleTrack> (*discover_)(const QString &, int, const QString &) = nullptr;
        qint64 (*nextChange_)(const ISubtitleRenderer &) = nullptr;
        bool noDevice_ = false;
        bool warp_ = false;
        bool networkInput_ = false; // exercise overlapped network I/O with a local test fixture
        // Fault injection at the AVIO read boundary. Return true to simulate a lost share.
        std::function<bool(qint64)> disconnect_;
        std::shared_ptr<PlaybackProbe> probe_;
    };
    IVideoSession *CreateVideoSession(QObject *Owner, EngineOptions Options = {});
} // namespace hc::video
