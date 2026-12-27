#pragma once
#include "videoInput.hpp"

namespace hc::video
{
    // The audio worker creates, pumps and releases all WASAPI interfaces.
    class VideoSound
    {
      public:
        VideoSound();
        ~VideoSound();
        bool Open(VideoInput &File, int Track, bool NoDevice, const QString &Endpoint = {});
        void Reset(qint64 Position, double Rate, qint64 Delay);
        void Pause();
        bool Feed(AVPacket *Packet);
        bool Pump(const PlaybackSnapshot &State, PlaybackProbe *Probe = nullptr, bool Drained = false);
        bool DefaultChanged(const QString &Endpoint) const;
        std::optional<qint64> Position() const;
        HANDLE Event() const;
        bool Ready() const;
        bool NeedsSamples() const;
        // Offline conversion uses the same decoder and filter graph without opening a device.
        bool OpenOffline(VideoInput &File, int Track, int Channels, int SampleRate);
        qint64 QueuedSamples() const;
        qint64 LastSampleMs() const;

      private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
    float LimitedSample(float Sample, int Volume);
} // namespace hc::video
