#pragma once
#include "videoSound.hpp"
#include <condition_variable>
#include <mutex>
#include <map>
#include <set>
namespace hc::video
{
    using CueKey = std::pair<qint64, quint64>;
    using PacketRef = std::shared_ptr<AVPacket>;
    struct BufferedPacket
    {
        PacketRef packet_;
        qint64 ms_;
        quint64 serial_;
    };
    // A seek retires the entire generation before repositioning AVIO. Only the
    // reader touches the demuxer, and only the audio worker owns COM interfaces.
    class VideoPipeline
    {
        Q_DISABLE_COPY_MOVE(VideoPipeline)
      public:
        VideoPipeline(VideoInput &File, VideoDecoder &Video, const EngineOptions &Options, HANDLE Wake);
        ~VideoPipeline();
        void Start(const PlaybackSnapshot &State, qint64 Begin);
        void Stop();
        void Update(const PlaybackSnapshot &State);
        bool RecoverWindows(PlaybackSnapshot &State);
        bool Select(Selection &Pick, int Step, qint64 Prior, const std::function<bool()> &Cancel);
        std::vector<PacketRef> Captions(int Slot, int Stream, qint64 Through);
        void ResetCaptions(int Slot);
        struct Output
        {
            Picture picture_;
            qint64 next_ = -1, buffered_ = 0;
            int dropped_ = 0;
            bool empty_ = false, end_ = false, starved_ = false;
        };
        Output Take(qint64 Now);
        std::atomic<qint64> audioClock_{-1}, frontier_{}, audioEnd_{};
        std::atomic<int> missing_{-1};
        std::atomic<ULONGLONG> preRollUntil_{};
        std::atomic<bool> failed_{}, codecFailed_{};

      private:
        VideoInput &file_;
        VideoDecoder &video_;
        const EngineOptions &options_;
        HANDLE wake_, audioWake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        std::mutex mutex_;
        std::condition_variable changed_;
        std::thread reader_, decoder_, sound_;
        std::atomic<quint64> generation_{};
        std::deque<BufferedPacket> packets_, audio_;
        std::map<CueKey, PacketRef> captions_;
        std::set<CueKey> pending_[2];
        int subscribed_[2]{-1, -1};
        void cacheCue(const BufferedPacket &Item);
        std::deque<Picture> frames_;
        PlaybackSnapshot state_;
        bool eof_ = false, drained_ = false, selecting_ = true;
        qint64 bytes_ = 0, captionBytes_ = 0;
        quint64 serial_ = 0, audioRevision_ = 0;
        struct Window
        {
            std::thread thread_;
            Ticket token_;
            qint64 delay_ = 0, bytes_ = 0;
            int track_ = -1;
            bool done_ = false, failed_ = false;
            std::deque<BufferedPacket> audio_;
        };
        Window soundWindow_, cueWindow_;
        std::atomic<bool> windowError_{};
        bool overflow_ = false, overflowFailed_ = false;
        qint64 begin_ = 0;
        void configureWindow(Window &W, bool Active, qint64 Delay, int Track);
        void windowLoop(Window &W, quint64 Generation);
        void readLoop(quint64 Generation);
        void decodeLoop(quint64 Generation);
        void audioLoop(quint64 Generation);
        void wakeAll();
    };
} // namespace hc::video
