#pragma once
#include "videoInput.hpp"

namespace hc::video
{
    QRect VideoArea(QSize Target, const MediaInfo &Info, const PlaybackSnapshot &State);
    class VideoDisplay
    {
      public:
        VideoDisplay();
        ~VideoDisplay();
        bool Init(bool Warp);
        AVBufferRef *Hardware();
        bool Lost() const;
        bool Busy() const;
        Surface Resize(QSize Size);
        bool Present(AVFrame *Frame, QRect Area, int Rotation, const QList<SubtitleLayer> &Layers, bool PipShade,
                     int Field, PlaybackProbe *Probe);
        QImage Capture(AVFrame *Frame, QSize Size, int Rotation, const QList<SubtitleLayer> &Layers,
                       PlaybackProbe *Probe = nullptr);

      private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
} // namespace hc::video
