#pragma once
#include "videoEngine.hpp"
#include "UniqueLibs/media/avSupport.hpp"
#include <qt_windows.h>
#include <deque>
#include <mutex>
extern "C"
{
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/pixdesc.h>
}
namespace hc::video
{
    template <auto Free> struct AvDelete
    {
        template <class T> void operator()(T *Value) const { Free(&Value); }
    };
    using Frame = std::unique_ptr<AVFrame, AvDelete<av_frame_free>>;
    using Packet = std::unique_ptr<AVPacket, AvDelete<av_packet_free>>;
    using Decoder = std::unique_ptr<AVCodecContext, AvDelete<avcodec_free_context>>;
    using Graph = std::unique_ptr<AVFilterGraph, AvDelete<avfilter_graph_free>>;
    using DeviceRef = std::unique_ptr<AVBufferRef, AvDelete<av_buffer_unref>>;
    struct Cancellation
    {
        HANDLE stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ~Cancellation() { CloseHandle(stop_); }
        bool Stopped() const { return WaitForSingleObject(stop_, 0) != WAIT_TIMEOUT; }
        void Stop() { SetEvent(stop_); }
    };
    using Ticket = std::shared_ptr<Cancellation>;
    struct Picture
    {
        Frame frame_;
        qint64 pts_ = 0, duration_ = 0;
        int field_ = 0;
    };
    class VideoInput
    {
        Q_DISABLE_COPY_MOVE(VideoInput)
      public:
        explicit VideoInput(Ticket Token) : token_(std::move(Token)) {}
        ~VideoInput();
        bool Open(const QString &Path, bool NetworkInput = false);
        bool OpenWindow(VideoInput &Source);
        bool Seek(qint64 Ms);
        Packet Read();
        Decoder Decode(int Index, AVBufferRef *Hardware = nullptr) const;
        qint64 Ms(int Stream, int64_t Timestamp) const;
        AVStream *Stream(int Index) const { return (streams_ ? streams_ : format_)->streams[Index]; }
        SubtitleStream Subtitle(int Index) const;
        int StreamCount() const { return int(streams_->nb_streams); }
        Cancellation interrupt_;
        int video_ = -1;
        bool local_ = false, readAhead_ = false;
        MediaInfo info_;
        Failure error_;
        int result_ = 0;
        std::function<void(Notice)> notify_;
        std::shared_ptr<PlaybackProbe> probe_;
        std::function<bool(qint64)> disconnect_;

      private:
        bool reopen();
        bool initDemux(QElapsedTimer &Stage);
        std::mutex handleMutex_;
        BY_HANDLE_FILE_INFORMATION identity_{};
        bool window_ = false;
        void cancelRead();
        bool prefetch();
        bool readBlock(uint8_t *Data, int Count, DWORD &Bytes);
        OVERLAPPED pending_{};
        QByteArray ahead_;
        qint64 aheadOffset_ = -1;
        DWORD ready_ = 0;
        HANDLE completed_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        int read(uint8_t *Data, int Count);
        int64_t seek(int64_t Offset, int Whence);
        bool inspect();
        Ticket token_;
        std::wstring path_;
        HANDLE file_ = INVALID_HANDLE_VALUE;
        qint64 offset_ = 0, size_ = 0, start_ = 0;
        AVIOContext *io_ = nullptr;
        AVFormatContext *format_ = nullptr, *streams_ = nullptr;
        bool encrypted_ = false;
    };
    class FieldFilter
    {
      public:
        bool Push(AVFrame *Input, qint64 Pts, qint64 Duration, std::deque<Picture> &Output);

      private:
        Graph graph_;
        AVFilterContext *source_ = nullptr, *sink_ = nullptr;
        QSize size_;
        int format_ = -1;
        qint64 fieldDuration_ = 1;
    };
    QString CodecLabel(AVCodecID Id, int Profile = AV_PROFILE_UNKNOWN);
    QString ChannelLabel(const AVChannelLayout &Layout);
    bool CompatibleBaseLayer(const AVCodecParameters &Parameters);
    class VideoDecoder
    {
      public:
        explicit VideoDecoder(VideoInput &File) : file_(File) {}
        bool Start(AVBufferRef *Hardware);
        void Reset(qint64 Position);
        bool Push(AVPacket *Packet, bool Skip = false);
        bool damaged_ = false;
        std::deque<Picture> frames_;
        bool hardware_ = false;

      private:
        VideoInput &file_;
        Decoder codec_;
        qint64 next_ = 0;
        std::optional<qint64> firstError_;
        bool formatError_ = false;
        FieldFilter fields_;
    };
    // Exact seeks retain the frame covering the target until the next timestamp is known.
    class Selection
    {
      public:
        qint64 target_ = 0;
        bool fast_ = false;
        Picture current_;
        bool Take(std::deque<Picture> &Frames, bool End);
        bool Take(VideoDecoder &Video, bool End) { return Take(Video.frames_, End); }
    };
} // namespace hc::video
