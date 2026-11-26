#pragma once
#include "avSupport.hpp"

namespace hc::media
{
class TrackCodec
{
  public:
    ~TrackCodec();
    int Open(const Output &Plan, const Stream &Track, AVStream *Input, AVFormatContext *Container);
    int Write(AVPacket *Packet);
    bool EndOfRange() const
    {
        return endSample_ >= 0 && samplesRead_ >= endSample_;
    }
    bool Transcoding() const
    {
        return encoder_ != nullptr;
    }
    qint64 Position() const
    {
        return position_;
    }

  private:
    int encode(AVFrame *Frame);
    int process(AVFrame *Frame);
    int convertSamples(const uint8_t **Data, int Count);
    int drainSamples(bool Final);
    AVStream *input_ = nullptr, *output_ = nullptr;
    AVFormatContext *mux_ = nullptr;
    AVCodecContext *decoder_ = nullptr, *encoder_ = nullptr;
    SwrContext *resampler_ = nullptr;
    SwsContext *scaler_ = nullptr;
    AVAudioFifo *fifo_ = nullptr;
    AVPacket *encoded_ = nullptr;
    AVFrame *decoded_ = nullptr;
    bool preserveStart_ = false;
    qint64 audioStart_ = 0;
    qint64 samplesRead_ = 0, samplesWritten_ = 0, beginSample_ = 0, endSample_ = -1, position_ = 0;
};
} // namespace hc::media
