#include "stdafx.h"
#include "videoPipeline.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    VideoPipeline::VideoPipeline(VideoInput &File, VideoDecoder &Video, const EngineOptions &Options, HANDLE Wake)
        : file_(File), video_(Video), options_(Options), wake_(Wake)
    {
    }
    VideoPipeline::~VideoPipeline()
    {
        Stop();
        CloseHandle(audioWake_);
    }
    void VideoPipeline::wakeAll()
    {
        changed_.notify_all();
        SetEvent(audioWake_);
        SetEvent(wake_);
    }
    void VideoPipeline::Stop()
    {
        if (!reader_.joinable())
            return;
        {
            std::lock_guard Lock(mutex_);
            ++generation_;
            configureWindow(soundWindow_, false, 0, -1);
            configureWindow(cueWindow_, false, 0, -1);
        }
        file_.interrupt_.Stop();
        CancelSynchronousIo(reader_.native_handle());
        wakeAll();
        for (auto W : {&soundWindow_, &cueWindow_})
            if (W->thread_.joinable())
                W->thread_.join();
        reader_.join();
        decoder_.join();
        if (sound_.joinable())
            sound_.join();
        ResetEvent(file_.interrupt_.stop_);
        frames_.clear();
        subscribed_[0] = subscribed_[1] = -1;
        for (auto &Set : pending_)
            Set.clear();
        packets_.clear();
        audio_.clear();
        // The bounded subtitle history belongs to the file, not to the current seek.
        bytes_ = 0;
    }
    void VideoPipeline::Start(const PlaybackSnapshot &State, qint64 Begin)
    {
        eof_ = drained_ = failed_ = codecFailed_ = false;
        overflow_ = overflowFailed_ = false;
        windowError_ = false;
        begin_ = Begin;
        selecting_ = true;
        state_ = State;
        state_.state_ = State::Paused;
        state_.positionMs_ = Begin;
        frontier_ = Begin;
        audioClock_ = -1;
        missing_ = -1;
        auto Generation = ++generation_;
        reader_ = std::thread([=, this] { readLoop(Generation); });
        decoder_ = std::thread([=, this] { decodeLoop(Generation); });
        if (!file_.info_.audio_.isEmpty())
            sound_ = std::thread(
                [=, this]
                {
                    auto Com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                    audioLoop(Generation);
                    if (SUCCEEDED(Com))
                        CoUninitialize();
                });
    }
    void VideoPipeline::Update(const PlaybackSnapshot &S)
    {
        std::lock_guard Lock(mutex_);
        if (!reader_.joinable())
            return;
        auto NeedsWindow = [&](qint64 Delay)
        {
            return Delay < -(file_.local_ ? 1200 : 8500) || Delay > 2600 ||
                   (Delay > 0 && begin_ > 0 && S.positionMs_ - Delay < begin_);
        };
        bool ShiftSound = S.audio_ >= 0 && !options_.noDevice_ &&
                          ((overflow_ && !overflowFailed_) || NeedsWindow(S.audioDelayMs_) ||
                           (soundWindow_.token_ && !soundWindow_.failed_ && soundWindow_.delay_ == S.audioDelayMs_));
        bool StartAudio = bool(soundWindow_.token_) != ShiftSound;
        configureWindow(soundWindow_, ShiftSound, S.audioDelayMs_, S.audio_);
        bool Embedded = (S.subtitle_ >= 0 && S.subtitle_ < 512) || (S.secondary_ >= 0 && S.secondary_ < 512);
        configureWindow(cueWindow_,
                        Embedded && (NeedsWindow(S.subtitleDelayMs_) || (cueWindow_.token_ && !cueWindow_.failed_ &&
                                                                         cueWindow_.delay_ == S.subtitleDelayMs_)),
                        S.subtitleDelayMs_, -1);
        bool Reset = StartAudio || selecting_ || state_.audioDevice_ != S.audioDevice_ || state_.audio_ != S.audio_ ||
                     state_.rate_ != S.rate_ || state_.audioDelayMs_ != S.audioDelayMs_;
        if (Reset)
        {
            ++audioRevision_;
            audioEnd_ = S.audio_ >= 0 && !options_.noDevice_ ? -1 : 0;
            audioClock_ = -1;
        }
        // A newly opened shifted stream may not have reached the start time yet.
        // Hold only the initial Play anchor. Live adjustments never gate the picture.
        if (!ShiftSound || S.state_ != State::Playing)
            preRollUntil_ = 0;
        else if (state_.state_ != State::Playing && S.positionMs_ >= S.audioDelayMs_ - 500)
            preRollUntil_ = GetTickCount64() + 800;
        if (Reset || state_.state_ != S.state_ || state_.volume_ != S.volume_ || state_.muted_ != S.muted_)
            SetEvent(audioWake_);
        selecting_ = false;
        state_ = S;
        changed_.notify_all();
    }
    bool VideoPipeline::RecoverWindows(PlaybackSnapshot &S)
    {
        if (!windowError_.exchange(false))
            return false;
        std::lock_guard Lock(mutex_);
        bool Changed = false;
        // Preserve as much of the requested offset as the main reader can serve.
        // Reserve headroom for decoding and never request history from before this
        // seek.
        auto Limit = [&](qint64 Delay)
        { return qBound(file_.local_ ? -1200LL : -8500LL, Delay, qBound(0LL, S.positionMs_ - begin_, 2600LL)); };
        if (soundWindow_.failed_ && soundWindow_.track_ == S.audio_ && soundWindow_.delay_ == S.audioDelayMs_)
        {
            S.audioDelayMs_ = Limit(S.audioDelayMs_);
            overflowFailed_ = true;
            Changed = true;
        }
        if (cueWindow_.failed_ && cueWindow_.delay_ == S.subtitleDelayMs_)
        {
            S.subtitleDelayMs_ = Limit(S.subtitleDelayMs_);
            Changed = true;
        }
        return Changed;
    }
    // Long offsets must not cause a second queue containing minutes of video.
    // Each optional reader seeks to the shifted clock, discards video immediately
    // and sleeps once its own track covers the next playback window.
    void VideoPipeline::configureWindow(Window &W, bool Active, qint64 Delay, int Track)
    {
        if (!Active && !W.token_)
            return;
        if (Active && W.token_ && W.delay_ == Delay && W.track_ == Track)
            return;
        if (W.token_)
        {
            W.token_->Stop();
            CancelSynchronousIo(W.thread_.native_handle());
        }
        W.token_.reset();
        W.audio_.clear();
        W.bytes_ = 0;
        W.done_ = W.failed_ = false;
        if (!Active)
            return;
        W.delay_ = Delay;
        W.track_ = Track;
        W.token_ = std::make_shared<Cancellation>();
        if (!W.thread_.joinable())
            W.thread_ = std::thread([this, &W, Generation = generation_.load()] { windowLoop(W, Generation); });
    }
    void VideoPipeline::windowLoop(Window &W, quint64 Generation)
    {
        const bool Audio = &W == &soundWindow_;
        Ticket Previous;
        while (Generation == generation_)
        {
            std::unique_lock Lock(mutex_);
            changed_.wait(Lock,
                          [&]
                          {
                              return Generation != generation_ ||
                                     (W.token_ && W.token_ != Previous && state_.positionMs_ - W.delay_ >= -3000);
                          });
            if (Generation != generation_)
                return;
            Previous = W.token_;
            auto Delay = W.delay_;
            auto Track = W.track_;
            auto Begin = qMax<qint64>(0, state_.positionMs_ - Delay - (Audio ? 400 : 2000));
            Lock.unlock();
            auto Probe = options_.probe_;
            if (Probe)
                ++Probe->windowStarts_;
            auto Fault = [&](WindowStep Step) { return Probe && Probe->failWindow_ && Probe->failWindow_(Step); };
            if (Audio && options_.probe_ && options_.probe_->windowStallMs_ > 0)
                WaitForSingleObject(Previous->stop_, options_.probe_->windowStallMs_);
            if (Previous->Stopped() || Generation != generation_)
                continue;
            VideoInput Input(Previous);
            bool End = file_.info_.durationMs_ && Begin >= file_.info_.durationMs_;
            if (!End && !Fault(WindowStep::Open) && Input.OpenWindow(file_) &&
                (!Begin || (!Fault(WindowStep::Seek) && Input.Seek(Begin))))
            {
                Input.readAhead_ = true;
                qint64 Frontier = Begin;
                while (!Previous->Stopped())
                {
                    Lock.lock();
                    changed_.wait(Lock,
                                  [&]
                                  {
                                      if (Previous->Stopped() || Generation != generation_)
                                          return true;
                                      qint64 Now = state_.positionMs_ - Delay;
                                      while (!W.audio_.empty() && W.audio_.front().ms_ < Now - 400)
                                      {
                                          W.bytes_ -= W.audio_.front().packet_->size;
                                          W.audio_.pop_front();
                                      }
                                      return (Frontier < Now + qMax<qint64>(1200, qRound64(state_.rate_ * 1600.)) &&
                                              W.bytes_ < 32LL * 1024 * 1024 && W.audio_.size() < 65536);
                                  });
                    Lock.unlock();
                    if (Previous->Stopped() || Generation != generation_)
                        break;
                    if (Fault(WindowStep::Read))
                        break;
                    PacketRef P(Input.Read());
                    if (!P)
                    {
                        End = Input.result_ == AVERROR_EOF;
                        break;
                    }
                    int Id = P->stream_index;
                    if (Id < 0 || Id >= Input.StreamCount() || Id >= file_.StreamCount())
                        continue;
                    auto Ts = P->dts == AV_NOPTS_VALUE ? P->pts : P->dts;
                    auto Time = Ts == AV_NOPTS_VALUE ? Frontier : Input.Ms(Id, Ts);
                    if (Id == Input.video_ || (Audio && Id == Track))
                        Frontier = qMax(Frontier, Time);
                    if (Audio ? Id != Track : Input.Stream(Id)->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE)
                        continue;
                    Lock.lock();
                    if (W.token_ == Previous && Generation == generation_)
                    {
                        if (Audio)
                        {
                            W.audio_.push_back({P, Time, ++serial_});
                            if (preRollUntil_)
                                changed_.notify_all();
                            W.bytes_ += P->size;
                            SetEvent(audioWake_);
                        }
                        else
                        {
                            cacheCue({P, Time, ++serial_});
                            SetEvent(wake_);
                        }
                    }
                    Lock.unlock();
                }
            }
            Lock.lock();
            if (W.token_ == Previous && Generation == generation_ && !Previous->Stopped())
            {
                W.done_ = End;
                if (!End)
                {
                    W.failed_ = true;
                    windowError_ = true;
                    SetEvent(wake_);
                }
                changed_.notify_all();
                SetEvent(audioWake_);
            }
            Lock.unlock();
        }
    }
    void VideoPipeline::readLoop(quint64 Generation)
    {
        const qint64 Budget = options_.probe_ ? options_.probe_->queueLimit_ : 96LL * 1024 * 1024;
        qint64 Last = frontier_;
        while (Generation == generation_)
        {
            std::unique_lock Lock(mutex_);
            auto Space = [&]
            {
                while (!audio_.empty() && audio_.front().ms_ < state_.positionMs_ - 3000)
                {
                    bytes_ -= audio_.front().packet_->size;
                    audio_.pop_front();
                }
                if (Generation != generation_)
                    return true;
                // At a full audio-only queue neither the video selector nor a paused
                // audio worker can release space. Reserve progress for one video packet.
                if (packets_.empty() && frames_.empty() && (selecting_ || state_.positionMs_ >= frontier_))
                    return true;
                return bytes_ < Budget && packets_.size() + audio_.size() < 65536 &&
                       frontier_ < state_.positionMs_ + (file_.local_ ? 2150 : 10000);
            };
            if (!Space())
            {
                // A full queue can stop between the periodic 250 ms notifications.
                if ((state_.state_ == State::Ready || state_.state_ == State::Paused) && frontier_ != Last)
                {
                    Last = frontier_;
                    SetEvent(wake_);
                }
                changed_.wait(Lock, Space);
            }
            if (Generation != generation_)
                break;
            file_.readAhead_ = true;
            Lock.unlock();
            if (options_.probe_ && options_.probe_->beforeRead_)
                options_.probe_->beforeRead_(frontier_.load());
            PacketRef P(file_.Read());
            if (Generation != generation_)
                break;
            Lock.lock();
            if (!P)
            {
                eof_ = true;
                if (file_.result_ != AVERROR_EOF)
                    failed_ = true;
                wakeAll();
                break;
            }
            int Id = P->stream_index;
            if (Id < 0 || Id >= file_.StreamCount())
                continue;
            auto Time = P->dts == AV_NOPTS_VALUE ? P->pts : P->dts;
            qint64 Ms = Time == AV_NOPTS_VALUE ? frontier_.load() : file_.Ms(Id, Time);
            BufferedPacket Item{P, Ms, ++serial_};
            auto Type = file_.Stream(Id)->codecpar->codec_type;
            if (Id == file_.video_)
            {
                bytes_ += P->size;
                packets_.push_back(Item);
                frontier_ = qMax(frontier_.load(), Ms);
                if (frontier_ - Last >= 250)
                {
                    Last = frontier_;
                    SetEvent(wake_);
                }
                if (options_.probe_)
                    options_.probe_->readMs_ = frontier_.load();
                changed_.notify_all();
            }
            else if (Type == AVMEDIA_TYPE_AUDIO)
            {
                if (bytes_ >= Budget || packets_.size() + audio_.size() >= 65536)
                {
                    // Preserve the bounded history. A separate reader can recover the
                    // selected track without queuing the entire leading audio section.
                    overflow_ = true;
                    continue;
                }
                audio_.push_back(Item);
                bytes_ += P->size;
                if (Id == state_.audio_)
                    SetEvent(audioWake_);
            }
            else if (Type == AVMEDIA_TYPE_SUBTITLE)
            {
                if (options_.probe_ && options_.probe_->acceptCue_)
                {
                    Lock.unlock();
                    bool Accepted = options_.probe_->acceptCue_(Ms);
                    Lock.lock();
                    if (!Accepted)
                        continue;
                }
                cacheCue(Item);
                SetEvent(wake_);
            }
        }
    }
    void VideoPipeline::decodeLoop(quint64 Generation)
    {
        bool Jump = false;
        while (Generation == generation_)
        {
            std::unique_lock Lock(mutex_);
            changed_.wait(Lock, [&]
                          { return Generation != generation_ || (frames_.size() < 4 && (eof_ || !packets_.empty())); });
            if (Generation != generation_)
                break;
            BufferedPacket Item{};
            qint64 Lag = 0;
            if (!packets_.empty())
            {
                Item = std::move(packets_.front());
                packets_.pop_front();
                bytes_ -= Item.packet_->size;
                changed_.notify_all();
                if (!selecting_ && state_.state_ == State::Playing)
                    Lag = state_.positionMs_ - Item.ms_;
            }
            Lock.unlock();
            auto Probe = options_.probe_;
            if (Item.packet_)
            {
                if (Lag > 1000)
                    Jump = true;
                if (Jump && !(Item.packet_->flags & AV_PKT_FLAG_KEY))
                {
                    if (Probe)
                        ++Probe->jump_;
                    continue;
                }
                if (Jump)
                {
                    video_.Reset(Item.ms_);
                    Jump = false;
                }
                if (Probe && Lag > 300)
                    ++Probe->nonRef_;
                if (Probe && Probe->beforeDecode_)
                    Probe->beforeDecode_(Item.ms_);
            }
            bool Ok = video_.Push(Item.packet_.get(), Lag > 300);
            Lock.lock();
            if (Generation != generation_)
                break;
            if (!Ok)
            {
                codecFailed_ = true;
                wakeAll();
                break;
            }
            while (!video_.frames_.empty())
            {
                frames_.push_back(std::move(video_.frames_.front()));
                video_.frames_.pop_front();
            }
            drained_ = !Item.packet_;
            changed_.notify_all();
            SetEvent(wake_);
            if (drained_)
                break;
        }
    }
    bool VideoPipeline::Select(Selection &Pick, int Step, qint64 Prior, const std::function<bool()> &Cancel)
    {
        std::unique_lock Lock(mutex_);
        state_.positionMs_ = Pick.target_;
        changed_.notify_all();
        for (;;)
        {
            if (Cancel() || failed_ || codecFailed_)
                return false;
            if (Pick.Take(frames_, drained_))
            {
                if (Step > 0 && Pick.current_.pts_ <= Prior && !frames_.empty())
                {
                    Pick.current_ = std::move(frames_.front());
                    frames_.pop_front();
                }
                return true;
            }
            if (drained_)
                return false;
            changed_.notify_all();
            changed_.wait_for(Lock, std::chrono::milliseconds(30));
        }
    }
    VideoPipeline::Output VideoPipeline::Take(qint64 Now)
    {
        std::lock_guard Lock(mutex_);
        Output Out;
        while (!frames_.empty() && frames_.front().pts_ <= Now)
        {
            if (Out.picture_.frame_)
                ++Out.dropped_;
            Out.picture_ = std::move(frames_.front());
            frames_.pop_front();
        }
        Out.buffered_ = eof_ && !failed_ ? qMax(file_.info_.durationMs_, frontier_.load()) : frontier_.load();
        Out.empty_ = frames_.empty();
        Out.end_ = drained_ && Out.empty_;
        Out.starved_ = !eof_ && Out.empty_ && packets_.empty() && Now >= Out.buffered_;
        if (!Out.empty_)
            Out.next_ = frames_.front().pts_;
        if (Out.picture_.frame_)
            changed_.notify_all();
        return Out;
    }
    // Delivery follows arrival as well as PTS. A newly demuxed cue can precede
    // a cached cue already sent to this renderer. Unrelated streams do not consume it.
    void VideoPipeline::cacheCue(const BufferedPacket &Item)
    {
        const auto &P = Item.packet_;
        auto At = captions_.lower_bound({Item.ms_, 0});
        while (At != captions_.end() && At->first.first == Item.ms_)
        {
            auto &Other = At->second;
            if (Other->stream_index == P->stream_index && Other->pos == P->pos && Other->size == P->size &&
                (!P->size || !memcmp(Other->data, P->data, P->size)))
                return;
            ++At;
        }
        auto Key = CueKey{Item.ms_, Item.serial_};
        captions_.emplace_hint(At, Key, P);
        for (int Slot = 0; Slot < 2; ++Slot)
            if (subscribed_[Slot] == P->stream_index)
                pending_[Slot].insert(Key);
        captionBytes_ += P->size;
        while (captionBytes_ > 32 * 1024 * 1024 || captions_.size() > 65536)
        {
            auto Old = captions_.begin();
            for (auto &Set : pending_)
                Set.erase(Old->first);
            captionBytes_ -= Old->second->size;
            captions_.erase(Old);
        }
    }
    void VideoPipeline::ResetCaptions(int Slot)
    {
        std::lock_guard Lock(mutex_);
        subscribed_[Slot] = -1;
        pending_[Slot].clear();
    }
    std::vector<PacketRef> VideoPipeline::Captions(int Slot, int Stream, qint64 Through)
    {
        std::vector<PacketRef> Result;
        std::lock_guard Lock(mutex_);
        auto &Pending = pending_[Slot];
        if (subscribed_[Slot] != Stream)
        {
            subscribed_[Slot] = Stream;
            Pending.clear();
            for (auto &[Key, P] : captions_)
                if (P->stream_index == Stream)
                    Pending.insert(Key);
        }
        while (!Pending.empty() && Pending.begin()->first <= Through)
        {
            Result.push_back(captions_.at(*Pending.begin()));
            Pending.erase(Pending.begin());
        }
        return Result;
    }
    void VideoPipeline::audioLoop(quint64 Generation)
    {
        VideoSound Sound;
        quint64 Revision = 0, Cursor = 0;
        QElapsedTimer Check;
        bool Drained = false;
        bool RetryDevice = false;
        int Track = -2;
        QString Endpoint;
        auto Probe = options_.probe_;
        while (Generation == generation_)
        {
            std::unique_lock Lock(mutex_);
            auto S = state_;
            auto Rev = audioRevision_;
            bool Selecting = selecting_;
            Lock.unlock();
            if (Selecting)
            {
                WaitForSingleObject(audioWake_, INFINITE);
                continue;
            }
            bool Play = S.state_ == State::Playing;
            bool Open =
                RetryDevice || Track != S.audio_ || Endpoint != S.audioDevice_ ||
                (Play && Track >= 0 && !options_.noDevice_ && Check.hasExpired(1000) && Sound.DefaultChanged(Endpoint));
            if (Open)
            {
                Track = S.audio_;
                Endpoint = S.audioDevice_;
                bool Ok = Sound.Open(file_, Track, options_.noDevice_, Endpoint);
                if (!Ok && Track >= 0 && !Endpoint.isEmpty() && !options_.noDevice_)
                    Ok = Sound.Open(file_, Track, false);
                if (Ok && Probe)
                    ++Probe->devices_;
                missing_ = !Ok && Track >= 0;
                if (!Ok)
                {
                    audioEnd_ = 0;
                    preRollUntil_ = 0;
                }
                SetEvent(wake_);
                Check.start();
            }
            else if (Check.hasExpired(1000))
                Check.restart();
            if (Open || Rev != Revision)
            {
                Sound.Reset(S.positionMs_, S.rate_, S.audioDelayMs_);
                Drained = false;
                Cursor = 0;
                Revision = Rev;
            }
            if (!Play)
                Sound.Pause();
            if (Play && Sound.Ready())
            {
                if (preRollUntil_)
                {
                    Lock.lock();
                    changed_.wait_for(Lock, std::chrono::milliseconds(700),
                                      [&]
                                      {
                                          return Generation != generation_ || Rev != audioRevision_ || !preRollUntil_ ||
                                                 !soundWindow_.token_ || soundWindow_.done_ || soundWindow_.failed_ ||
                                                 (!soundWindow_.audio_.empty() &&
                                                  soundWindow_.audio_.back().ms_ >=
                                                      S.positionMs_ - S.audioDelayMs_ + qRound64(250 * S.rate_));
                                      });
                    if (Generation != generation_ || Rev != audioRevision_ || state_.state_ != State::Playing)
                        continue;
                    Lock.unlock();
                }
                bool Ok = true;
                while (!Drained && Sound.NeedsSamples() && Generation == generation_)
                {
                    Lock.lock();
                    if (Rev != audioRevision_ || state_.state_ != State::Playing)
                    {
                        Lock.unlock();
                        break;
                    }
                    auto &Packets = soundWindow_.token_ ? soundWindow_.audio_ : audio_;
                    auto It = std::lower_bound(Packets.begin(), Packets.end(), Cursor + 1,
                                               [](const auto &Item, quint64 Serial) { return Item.serial_ < Serial; });
                    while (It != Packets.end() &&
                           (It->packet_->stream_index != Track || It->ms_ < S.positionMs_ - S.audioDelayMs_ - 250))
                    {
                        Cursor = It->serial_;
                        ++It;
                    }
                    PacketRef Packet;
                    if (It != Packets.end())
                    {
                        Cursor = It->serial_;
                        Packet = It->packet_;
                    }
                    else
                        Drained = soundWindow_.token_ ? soundWindow_.done_ : eof_;
                    Lock.unlock();
                    if (!Packet && !Drained)
                        break;
                    if (!Sound.Feed(Packet.get()))
                    {
                        Ok = false;
                        break;
                    }
                }
                bool PumpError = false;
                // Start the device clock at the playback origin. A leading gap must
                // consume device time even before the first compressed packet arrives.
                if (Ok)
                {
                    PumpError = !Sound.Pump(S, Probe.get(), Drained);
                    Ok = !PumpError;
                }
                auto Position = Sound.Position();
                Lock.lock();
                if (Rev == audioRevision_)
                {
                    audioClock_ = Ok ? Position.value_or(-1) : -1;
                    if (preRollUntil_.exchange(0))
                        SetEvent(wake_);
                    // The client can still contain real samples after the last packet
                    // and the filter graph have drained. Padding also includes silence.
                    if (!Ok)
                        audioEnd_ = 0;
                    else if (Drained && !Sound.QueuedSamples() && Position && *Position >= Sound.LastSampleMs())
                        audioEnd_ = Sound.LastSampleMs();
                    else
                        audioEnd_ = -1;
                    if (Probe)
                        Probe->clock_ = audioClock_.load();
                }
                Lock.unlock();
                if (!Ok)
                {
                    Sound.Open(file_, -1, true);
                    // An invalidated render client is not evidence that every endpoint is gone.
                    // Try the current endpoint (or the default) once before entering the retry timer.
                    if (PumpError && !RetryDevice)
                    {
                        RetryDevice = true;
                        continue;
                    }
                    missing_ = 1;
                    SetEvent(wake_);
                    Check.restart();
                }
            }
            RetryDevice = false;
            HANDLE Events[] = {audioWake_, Sound.Event()};
            WaitForMultipleObjects(Play && Sound.Ready() ? 2 : 1, Events, FALSE,
                                   Play && Track >= 0 && !options_.noDevice_ ? 500 : INFINITE);
        }
    }
} // namespace hc::video
