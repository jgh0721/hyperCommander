#include "stdafx.h"
#include "videoEngine.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "videoDisplay.hpp"
#include "videoPipeline.hpp"
#include "subtitle/subtitles.hpp"
#include <mutex>
#include <condition_variable>
#include <algorithm>
#include <libavfilter/version.h>
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    namespace
    {
        Q_LOGGING_CATEGORY(engineLog, "hc.video.engine")
        struct Job
        {
            Command command_;
            Ticket token_;
            quint64 seek_ = 0;
        };
        struct SubtitleResult
        {
            enum Kind
            {
                Discover,
                Manual,
                Open
            } kind_;
            QList<SubtitleTrack> tracks_;
            std::unique_ptr<ISubtitleRenderer> renderer_;
            int slot_ = 0, id_ = -1;
            bool registerOnly_ = false;
            quint64 generation_ = 0;
        };
        // Each Open has a distinct inbox. File operations may outlive a blocked SMB
        // connection. No background callback owns a reference to the engine or its HWND.
        struct SubtitleInbox
        {
            std::mutex mutex_;
            std::deque<SubtitleResult> ready_;
            std::shared_ptr<SubtitleReads> reads_ = std::make_shared<SubtitleReads>();
            HANDLE event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            ~SubtitleInbox() { CloseHandle(event_); }

            void Push(SubtitleResult Result)
            {
                std::lock_guard Lock(mutex_);
                ready_.push_back(std::move(Result));
                SetEvent(event_);
            }
            std::deque<SubtitleResult> Take()
            {
                std::lock_guard Lock(mutex_);
                return std::exchange(ready_, {});
            }
        };
        void loadSubtitle(const std::shared_ptr<SubtitleInbox> &Inbox, std::function<SubtitleResult()> Read)
        {
            using Task = std::function<void()>;
            auto Work = std::make_unique<Task>(
                [Destination = std::weak_ptr(Inbox), Reads = Inbox->reads_, Read = std::move(Read)]
                {
                    if (Destination.expired())
                        return;
                    SubtitleReads::Scope Scope(*Reads);
                    auto Result = Read();
                    if (auto Box = Destination.lock())
                        Box->Push(std::move(Result));
                });
            // Use the OS pool, whose lifetime is independent of Qt's shutdown wait.
            if (TrySubmitThreadpoolCallback(
                    [](PTP_CALLBACK_INSTANCE, void *Data)
                    {
                        std::unique_ptr<Task> Run(static_cast<Task *>(Data));
                        (*Run)();
                    },
                    Work.get(), nullptr))
                Work.release();
        }
        struct Export
        {
            Command command_;
            QSize size_;
            qint64 position_ = 0;
            int rotation_ = 0;
            QList<SubtitleLayer> layers_;
            qint64 subtitleTime_ = 0;
            QDeadlineTimer deadline_;
            Ticket token_;
        };
        struct ExportSource
        {
            VideoInput input_;
            VideoDecoder video_;
            explicit ExportSource(Ticket Token) : input_(std::move(Token)), video_(input_) {}
        };
        QImage exportImage(const Export &Job, VideoInput &Original, const Ticket &Stop, VideoDisplay &Display,
                           const EngineOptions &Options, std::unique_ptr<ExportSource> &Cache)
        {
            bool Fresh = !Cache;
            if (Fresh)
            {
                auto Source = std::make_unique<ExportSource>(Stop);
                if (Options.probe_ && Options.probe_->exportOpen_)
                    Options.probe_->exportOpen_(false);
                if (Job.token_->Stopped() || !Source->input_.OpenWindow(Original))
                    return {};
                if (Options.probe_ && Options.probe_->exportOpen_)
                    Options.probe_->exportOpen_(true);
                if (Stop->Stopped() || Job.token_->Stopped() || !Display.Init(Options.warp_) ||
                    !Source->video_.Start(nullptr))
                    return {};
                Cache = std::move(Source);
                if (Options.probe_)
                    ++Options.probe_->exportOpens_;
            }
            auto &Input = Cache->input_;
            auto &Decoder = Cache->video_;
            Selection Pick{Job.position_, Job.command_.action_ == Action::RequestThumbnail};
            if ((!Fresh || Pick.target_ > 0) && !Input.Seek(Pick.target_) && !Input.Seek(0))
            {
                Cache.reset();
                return {};
            }
            Decoder.Reset(Pick.target_);
            while (!Stop->Stopped() && !Job.token_->Stopped())
            {
                auto P = Input.Read();
                if (P && P->stream_index != Input.video_)
                    continue;
                if (!Decoder.Push(P.get()))
                    return {};
                if (Pick.Take(Decoder, !P))
                    return Display.Capture(Pick.current_.frame_.get(), Job.size_, Job.rotation_, Job.layers_,
                                           Options.probe_.get());
                if (!P)
                    break;
            }
            return {};
        }
        bool runtime(QString &Error)
        {
            if (!media::LoadRuntime(Error))
                return false;
            if (AV_VERSION_MAJOR(avcodec_version()) != LIBAVCODEC_VERSION_MAJOR ||
                AV_VERSION_MAJOR(avformat_version()) != LIBAVFORMAT_VERSION_MAJOR ||
                AV_VERSION_MAJOR(avfilter_version()) != LIBAVFILTER_VERSION_MAJOR ||
                AV_VERSION_MAJOR(avutil_version()) != LIBAVUTIL_VERSION_MAJOR ||
                AV_VERSION_MAJOR(swscale_version()) != LIBSWSCALE_VERSION_MAJOR ||
                AV_VERSION_MAJOR(swresample_version()) != LIBSWRESAMPLE_VERSION_MAJOR)
            {
                Error = QObject::tr("FFmpeg 구성 요소 버전이 맞지 않습니다.");
                return false;
            }
            return true;
        }
        class Engine final : public IVideoSession
        {
          public:
            Engine(QObject *Parent, EngineOptions Options) : IVideoSession(Parent), options_(std::move(Options)) {}
            ~Engine() override
            {
                {
                    std::lock_guard Lock(mutex_);
                    quit_ = true;
                    cancel();
                }
                SetEvent(wake_);
                if (thread_.joinable())
                    thread_.join();
                CloseHandle(wake_);
            }
            void Submit(const Command &C) override
            {
                std::lock_guard Lock(mutex_);
                auto A = C.action_;
                if (A == Action::Open || A == Action::Close || A == Action::ReleaseFile || A == Action::Retry)
                {
                    cancel();
                    ticket_ = std::make_shared<Cancellation>();
                }
                if (A == Action::SeekBy && !jobs_.empty() && jobs_.back().command_.action_ == A)
                {
                    auto &Last = jobs_.back().command_;
                    Last.positionMs_ =
                        qBound(-MaxTimeMs, Last.positionMs_ + qBound(-MaxTimeMs, C.positionMs_, MaxTimeMs), MaxTimeMs);
                    Last.seekMode_ = C.seekMode_;
                    return;
                }
                if (A == Action::SeekTo)
                {
                    ++seek_;
                    if (!jobs_.empty() && jobs_.back().command_.action_ == A)
                        jobs_.pop_back();
                }
                if (A == Action::SetViewport && !jobs_.empty() && jobs_.back().command_.action_ == A)
                    jobs_.pop_back();
                jobs_.push_back({C, ticket_, seek_.load()});
                if (!running_)
                {
                    if (thread_.joinable())
                        thread_.join();
                    running_ = true;
                    thread_ = std::thread([this] { run(); });
                }
                SetEvent(wake_);
            }

          private:
            EngineOptions options_;
            std::mutex mutex_;
            Ticket ticket_ = std::make_shared<Cancellation>(), active_;
            std::atomic<quint64> seek_ = 0;
            std::deque<Job> jobs_;
            bool running_ = false, quit_ = false;
            HANDLE wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            std::thread thread_, exporter_;
            std::mutex exportMutex_;
            std::condition_variable exportsReady_;
            std::deque<Export> exports_, scenes_;
            QList<SubtitleLayer> screenLayers_;
            QDeadlineTimer refresh_{QDeadlineTimer::Forever}, retryPresent_{QDeadlineTimer::Forever};
            bool stopExports_ = false;
            Ticket exportStop_;

            std::unique_ptr<VideoInput> file_;
            std::unique_ptr<VideoDecoder> video_;
            std::unique_ptr<VideoPipeline> pipeline_;
            std::unique_ptr<VideoDisplay> display_;
            std::unique_ptr<ISubtitleRenderer> subs_[2];
            std::shared_ptr<SubtitleInbox> inbox_;
            quint64 selection_[2]{};
            int manualId_ = 768;
            bool recover_ = false, cuesChanged_ = false;
            int resets_ = 0;
            Picture picture_;
            PlaybackSnapshot state_;
            OpenRequest request_;
            SubtitleStyle style_;
            QSize viewport_;
            double dpr_ = 1.;
            bool controls_ = false;
            Surface surface_;
            QString osd_;
            QDeadlineTimer osdEnd_;
            QElapsedTimer clock_;
            QDeadlineTimer retryUntil_, positionDue_;
            qint64 anchor_ = 0, nextCue_ = MaxTimeMs;
            bool noAudio_ = false;
            void cancel()
            {
                ticket_->Stop();
                if (running_)
                    CancelSynchronousIo(thread_.native_handle());
            }
            template <class Fn> void post(Fn Call)
            {
                QMetaObject::invokeMethod(
                    this,
                    [Token = active_, Call = std::move(Call)]
                    {
                        if (!Token || !Token->Stopped())
                            Call();
                    },
                    Qt::QueuedConnection);
            }
            qint64 visiblePosition() const
            {
                // The internal clock must keep advancing to feed delayed samples after the
                // last frame.
                auto Duration = file_ ? file_->info_.durationMs_ : 0;
                return Duration > 0 ? qMin(state_.positionMs_, Duration) : state_.positionMs_;
            }
            int sendPosition(qint64 Buffer)
            {
                // Keep the previous published frontier until the deadline. A wake then
                // samples the current pipeline, even if no more packets arrived.
                if (!positionDue_.hasExpired())
                    return int(positionDue_.remainingTime());
                state_.bufferedMs_ = Buffer;
                positionDue_ = QDeadlineTimer(100, Qt::PreciseTimer);
                post([this, Pos = visiblePosition(), Buffer] { publishPosition(Pos, Buffer); });
                return -1;
            }
            void snapshot()
            {
                auto S = state_;
                S.positionMs_ = visiblePosition();
                post([this, S] { publishSnapshot(S); });
            }
            void info()
            {
                post([this, M = file_->info_] { publishInfo(M); });
            }
            void notice(Notice N)
            {
                post([this, N] { emit Notified(N); });
            }
            void stopExports()
            {
                if (!exporter_.joinable())
                    return;
                {
                    std::lock_guard Lock(exportMutex_);
                    stopExports_ = true;
                    // A decode failure can close the input without cancelling the session ticket.
                    exportStop_->Stop();
                    exports_.clear();
                    CancelSynchronousIo(exporter_.native_handle());
                }
                exportsReady_.notify_one();
                exporter_.join();
                exportStop_.reset();
                stopExports_ = false;
            }
            void close()
            {
                positionDue_ = QDeadlineTimer();
                retryPresent_ = QDeadlineTimer(QDeadlineTimer::Forever);
                refresh_ = QDeadlineTimer(QDeadlineTimer::Forever);
                screenLayers_.clear();
                scenes_.clear();
                if (inbox_)
                {
                    auto Reads = inbox_->reads_;
                    inbox_.reset();
                    Reads->CancelAndWait();
                }
                manualId_ = 768;
                stopExports();
                pipeline_.reset();
                recover_ = false;
                for (auto &Sub : subs_)
                {
                    if (Sub)
                        Sub->Close();
                    Sub.reset();
                }
                picture_ = {};
                video_.reset();
                file_.reset();
                osd_.clear();
                if (surface_)
                {
                    surface_.reset();
                    post([this] { publishSurface({}); });
                }
            }
            void fail(Failure F)
            {
                close();
                if (active_ && !active_->Stopped())
                    qCWarning(engineLog) << "video failure" << int(F.kind_);
                state_.state_ = State::Failed;
                snapshot();
                post([this, F] { emit Failed(F); });
            }
            int rotation() const { return (file_->info_.rotation_ + state_.rotation_) % 360; }
            void exportLoop(VideoInput &Original)
            {
                auto Com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                {
                    auto Display = std::make_unique<VideoDisplay>();
                    std::unique_ptr<ExportSource> Cache;
                    for (;;)
                    {
                        std::unique_lock Lock(exportMutex_);
                        auto Ready = [&] { return stopExports_ || !exports_.empty(); };
                        if (!Cache)
                            exportsReady_.wait(Lock, Ready);
                        else if (!exportsReady_.wait_for(Lock, std::chrono::seconds(10), Ready))
                        {
                            Lock.unlock();
                            Cache.reset();
                            continue;
                        }
                        if (stopExports_)
                            break;
                        auto E = std::move(exports_.front());
                        exports_.pop_front();
                        Lock.unlock();
                        QImage Image;
                        for (int Attempt = 0; Attempt < 2 && !E.token_->Stopped(); ++Attempt)
                        {
                            Image = exportImage(E, Original, exportStop_, *Display, options_, Cache);
                            if (!Image.isNull())
                                break;
                            Cache.reset();
                            if (!Display->Lost())
                                break;
                            Display = std::make_unique<VideoDisplay>();
                        }
                        QMetaObject::invokeMethod(
                            this,
                            [this, C = E.command_, Token = E.token_, Stop = exportStop_, Image]
                            {
                                if (Token->Stopped() || Stop->Stopped())
                                    return;
                                if (C.action_ == Action::CaptureScene)
                                    emit SceneReady(C.token_, Image);
                                else
                                    emit ThumbnailReady(C.token_, C.positionMs_, Image);
                            },
                            Qt::QueuedConnection);
                    }
                }
                if (SUCCEEDED(Com))
                    CoUninitialize();
            }
            void capture(const Command &C)
            {
                bool Scene = C.action_ == Action::CaptureScene;
                Export E;
                E.command_ = C;
                E.token_ = active_;
                E.rotation_ = rotation();
                E.position_ = Scene ? picture_.pts_ : C.positionMs_;
                E.size_ = file_->info_.size_;
                if (E.rotation_ % 180)
                    E.size_.transpose();
                if (!Scene)
                    E.size_.scale(C.size_, Qt::KeepAspectRatio);
                if (Scene && C.enabled_ && (subs_[0] || subs_[1]))
                {
                    if (scenes_.size() >= 8)
                        return post([this, C] { emit SceneReady(C.token_, {}); });
                    E.subtitleTime_ = state_.positionMs_ - state_.subtitleDelayMs_;
                    E.deadline_ = QDeadlineTimer(2000, Qt::PreciseTimer);
                    scenes_.push_back(std::move(E));
                    if (scenes_.size() == 1)
                        finishScene();
                    return;
                }
                queueExport(std::move(E));
            }
            void finishScene()
            {
                auto &E = scenes_.front();
                bool Pending = false;
                E.layers_ = layers(E.size_, false, E.subtitleTime_, Pending);
                if (Pending && !E.deadline_.hasExpired())
                {
                    refresh_ = QDeadlineTimer(16, Qt::PreciseTimer);
                    return;
                }
                if (Pending)
                    post([this, Token = E.command_.token_] { emit SceneReady(Token, {}); });
                else
                    queueExport(std::move(E));
                scenes_.pop_front();
                refresh_ = QDeadlineTimer(QDeadlineTimer::Forever);
                if (!scenes_.empty())
                    refresh_ = QDeadlineTimer(0);
                else
                    draw();
            }
            void queueExport(Export E)
            {
                auto C = E.command_;
                bool Scene = C.action_ == Action::CaptureScene;
                std::lock_guard Lock(exportMutex_);
                if (!exporter_.joinable())
                {
                    // close() joins this worker and destroys its cached duplicate before file_.reset().
                    exportStop_ = std::make_shared<Cancellation>();
                    exporter_ = std::thread([this, Original = file_.get()] { exportLoop(*Original); });
                }
                if (!Scene)
                    std::erase_if(exports_,
                                  [](auto &Item) { return Item.command_.action_ == Action::RequestThumbnail; });
                if (exports_.size() >= 8 || E.size_.isEmpty() || qint64(E.size_.width()) * E.size_.height() > 33554432)
                {
                    post(
                        [this, C, Scene]
                        {
                            if (Scene)
                                emit SceneReady(C.token_, {});
                            else
                                emit ThumbnailReady(C.token_, C.positionMs_, {});
                        });
                    return;
                }
                exports_.push_back(std::move(E));
                exportsReady_.notify_one();
            }
            void styles()
            {
                if (subs_[0])
                    subs_[0]->SetStyle(style_, false);
                if (subs_[1])
                    subs_[1]->SetStyle(style_, true);
            }
            void discover(bool Manual, QString Path, bool RegisterOnly = false)
            {
                if (!inbox_ || (Manual && !options_.discover_))
                    return;
                auto Generation = Manual && !RegisterOnly ? ++selection_[0] : selection_[0];
                loadSubtitle(inbox_,
                             [Manual, Path, Generation, RegisterOnly, Factory = options_.subtitles_,
                              Inspect = options_.discover_, Style = style_, Temporary = request_.temporary_]
                             {
                                 SubtitleResult Result{Manual ? SubtitleResult::Manual : SubtitleResult::Discover};
                                 Result.generation_ = Generation;
                                 Result.registerOnly_ = RegisterOnly;
                                 if (Manual)
                                     Result.tracks_ = Inspect(Path, 768, Style.encoding_);
                                 else if (!Temporary)
                                 {
                                     auto Finder = Factory();
                                     Finder->SetStyle(Style, false);
                                     Result.tracks_ = Finder->Discover(Path, 512);
                                 }
                                 return Result;
                             });
            }
            void install(int Slot, int Id, std::unique_ptr<ISubtitleRenderer> Renderer)
            {
                if (subs_[Slot])
                    subs_[Slot]->Close();
                subs_[Slot] = std::move(Renderer);
                (Slot ? state_.secondary_ : state_.subtitle_) = subs_[Slot] ? Id : -1;
                if (!Slot)
                    state_.subtitleEncoding_ = subs_[0] ? SubtitleEncoding(*subs_[0]) : QString{};
                styles();
                draw();
                snapshot();
            }
            void subtitle(int Slot, int Id)
            {
                auto Generation = ++selection_[Slot];
                if (!inbox_ || Id < 0)
                    return install(Slot, -1, {});
                for (const auto &T : std::as_const(file_->info_.subtitles_))
                {
                    if (T.id_ != Id)
                        continue;
                    if (T.source_ == Source::Embedded)
                    {
                        auto R = options_.subtitles_();
                        QString Error;
                        R->SetStyle(style_, Slot != 0);
                        if (!R->OpenEmbedded(request_.path_, T, file_->Subtitle(Id), Error))
                            return;
                        pipeline_->ResetCaptions(Slot);
                        install(Slot, Id, std::move(R));
                        primeCues();
                        return;
                    }
                    loadSubtitle(
                        inbox_,
                        [T, Slot, Generation, Path = request_.path_, Style = style_, Factory = options_.subtitles_]
                        {
                            SubtitleResult Result{SubtitleResult::Open};
                            Result.slot_ = Slot;
                            Result.id_ = T.id_;
                            Result.generation_ = Generation;
                            auto R = Factory();
                            R->SetStyle(Style, Slot != 0);
                            QString Error;
                            if (R->Open(Path, T, Error))
                                Result.renderer_ = std::move(R);
                            return Result;
                        });
                    return;
                }
            }
            void acceptSubtitles()
            {
                for (auto &Result : inbox_->Take())
                {
                    if (!file_ || active_->Stopped())
                        return;
                    bool Current = selection_[Result.slot_] == Result.generation_;
                    if (Result.kind_ == SubtitleResult::Open)
                    {
                        if (Current && Result.renderer_)
                            install(Result.slot_, Result.id_, std::move(Result.renderer_));
                        continue;
                    }
                    auto &Tracks = file_->info_.subtitles_;
                    int First = -1;
                    for (auto &Track : Result.tracks_)
                    {
                        if (Tracks.size() >= 256)
                            break;
                        if (Result.kind_ == SubtitleResult::Manual)
                            Track.id_ = manualId_++;
                        if (First < 0)
                            First = Track.id_;
                        Tracks.append(std::move(Track));
                    }
                    if (First >= 0)
                        info();
                    // A manual choice (including turning subtitles off) wins over late
                    // discovery.
                    if (!Current || Result.registerOnly_)
                        continue;
                    if (Result.kind_ == SubtitleResult::Manual)
                    {
                        if (First >= 0)
                            subtitle(0, First);
                    }
                    else if (request_.autoSubtitle_ && options_.select_ && !Tracks.isEmpty())
                    {
                        auto Candidates = Tracks;
                        Candidates.removeIf([](const auto &Track) { return Track.id_ >= 768; });
                        if (Candidates.isEmpty())
                            continue;
                        int Selected = options_.select_(Candidates, request_.subtitleLanguages_);
                        if (Selected >= 0)
                            subtitle(0, Selected);
                    }
                }
            }
            void arrangeSubtitles(QList<SubtitleLayer> &Layers, qsizetype Primary, QSize Size, int Top, bool OnScreen)
            {
                if (Layers.isEmpty())
                    return;
                const double Scale = OnScreen ? dpr_ : 1.;
                const bool Pip = OnScreen && state_.place_ == Place::Pip;
                const bool Raised = OnScreen && controls_ && (Pip || state_.place_ == Place::Fullscreen);
                if (Raised && Pip && viewport_.width() <= qRound(300 * Scale))
                {
                    Layers.clear();
                    return;
                }

                // Keep signs in the upper half at their authored positions. Stack the actual
                // lower tracks before shifting them, including multiline and bitmap cues.
                QRect Bounds[2];
                auto Lower = [&](const SubtitleLayer &L)
                { return 2 * L.origin_.y() + L.pixels_.height() >= Size.height(); };
                for (qsizetype I = 0; I < Layers.size(); ++I)
                {
                    const auto &L = Layers.at(I);
                    if (Lower(L))
                        Bounds[I >= Primary] |= QRect(L.origin_, L.pixels_.size());
                }
                int Stack = 0;
                if (!Bounds[0].isEmpty() && !Bounds[1].isEmpty() &&
                    Bounds[0].top() <= Bounds[1].bottom())
                {
                    Stack = qMax(0, Bounds[0].bottom() + 1 + qRound(2 * Scale) - Bounds[1].top());
                    Bounds[0].translate(0, -Stack);
                }
                const auto Group = Bounds[0] | Bounds[1];
                if (Group.isEmpty())
                    return;
                // The toolbar is anchored to the viewport. Letterboxing already provides clearance.
                int Lift = 0;
                if (Raised)
                {
                    const int Limit = viewport_.height() - qRound((Pip ? 44 : 148) * Scale);
                    // Keep the full raster gap between tracks. Only the toolbar clearance excludes
                    // text padding, which can differ across bitmap and text tracks.
                    for (qsizetype I = 0; I < Layers.size(); ++I)
                    {
                        const auto &L = Layers.at(I);
                        if (!Lower(L))
                            continue;
                        const int Bottom = Top + L.origin_.y() + L.pixels_.height() - L.textPadding_;
                        Lift = qMax(Lift, Bottom - (I < Primary ? Stack : 0) - Limit);
                    }
                }
                if (Lift || Stack)
                    for (qsizetype I = 0; I < Layers.size(); ++I)
                        if (Lower(Layers.at(I)))
                            Layers[I].origin_.ry() -= Lift + (I < Primary ? Stack : 0);
            }
            QList<SubtitleLayer> layers(QSize Size, bool OnScreen, qint64 Time, bool &Pending, int Top = 0)
            {
                QList<SubtitleLayer> Layers;
                qsizetype Primary = 0;
                if (OnScreen)
                    nextCue_ = MaxTimeMs;
                for (int Slot = 0; Slot < 2; ++Slot)
                {
                    auto &Sub = subs_[Slot];
                    if (!Sub)
                        continue;
                    Sub->SetViewport(Size, OnScreen && state_.place_ == Place::Pip, OnScreen ? dpr_ : 1.);
                    Layers += Sub->Render(Time);
                    if (Slot == 0)
                        Primary = Layers.size();
                    if (options_.nextChange_)
                    {
                        auto Next = options_.nextChange_(*Sub);
                        if (Next != -1 && Next == Time)
                            Pending = true;
                        else if (OnScreen && Next > Time && Next != -1)
                            nextCue_ = qMin(nextCue_, Next + state_.subtitleDelayMs_);
                    }
                }
                arrangeSubtitles(Layers, Primary, Size, Top, OnScreen);
                if (OnScreen && !osd_.isEmpty() && !osdEnd_.hasExpired())
                {
                    QFont Font;
                    Font.setPixelSize(qBound(14, Size.height() / 24, 54));
                    auto Bounds = QFontMetrics(Font).boundingRect(osd_).size() + QSize(24, 12);
                    QImage Image(Bounds.boundedTo(Size), QImage::Format_ARGB32_Premultiplied);
                    Image.fill(QColor(0, 0, 0, 175));
                    QPainter P(&Image);
                    P.setFont(Font);
                    P.setPen(Qt::white);
                    P.drawText(Image.rect(), Qt::AlignCenter, osd_);
                    P.end();
                    Layers.append({{12, 12}, Image});
                }
                return Layers;
            }
            void draw(bool Retry = false)
            {
                retryPresent_ = QDeadlineTimer(QDeadlineTimer::Forever);
                const bool Still = state_.state_ == State::Paused || state_.state_ == State::Ready;
                if (Retry && !Still)
                    return;
                if (Retry && retryUntil_.hasExpired())
                {
                    ++state_.dropped_;
                    return;
                }
                cuesChanged_ = false;
                nextCue_ = MaxTimeMs;
                if (!picture_.frame_ || viewport_.isEmpty() || active_->Stopped())
                    return;
                auto H = display_->Resize(viewport_);
                if (H != surface_)
                {
                    surface_ = H;
                    post([this, H] { publishSurface(H); });
                }
                auto Area = VideoArea(viewport_, file_->info_, state_);
                // A scene may require a different ASS canvas. Do not alternate two graph sizes
                // during its preparation. Playback continues with the previous immutable layers.
                if (scenes_.empty())
                {
                    bool Pending = false;
                    screenLayers_ = layers(Area.size(), true, state_.positionMs_ - state_.subtitleDelayMs_,
                                           Pending, Area.top());
                    refresh_ = Pending ? QDeadlineTimer(16, Qt::PreciseTimer) : QDeadlineTimer(QDeadlineTimer::Forever);
                }
                auto Probe = options_.probe_;
                if (Probe && Probe->removeDevice_ && Probe->removeDevice_())
                    recover_ = true;
                else if (!H || !display_->Present(picture_.frame_.get(), Area, rotation(), screenLayers_,
                                                  controls_ && state_.place_ == Place::Pip, picture_.field_, Probe.get()))
                {
                    if (display_->Lost())
                        recover_ = true;
                    else if (H && Still && display_->Busy())
                    {
                        // A stopped clock has no next frame to repair a busy swap chain.
                        if (!Retry)
                            retryUntil_ = QDeadlineTimer(1000, Qt::PreciseTimer);
                        if (retryUntil_.remainingTime() > 16)
                            retryPresent_ = QDeadlineTimer(16, Qt::PreciseTimer);
                        else
                            ++state_.dropped_;
                    }
                    else
                        ++state_.dropped_;
                }
                else
                {
                    resets_ = 0;
                    if (Probe)
                    {
                        ++Probe->draws_;
                        if (!screenLayers_.isEmpty() && Probe->shown_ < 0)
                            Probe->shown_ = state_.positionMs_;
                        else if (screenLayers_.isEmpty() && Probe->shown_ >= 0 && Probe->hidden_ < 0)
                            Probe->hidden_ = state_.positionMs_;
                    }
                }
                if (recover_)
                    SetEvent(wake_);
            }
            void recoverDevice()
            {
                recover_ = false;
                if (++resets_ > 2)
                    return fail({FailureKind::Unsupported, QStringLiteral("D3D11")});
                pipeline_.reset();
                picture_ = {};
                video_.reset();
                surface_.reset();
                display_ = std::make_unique<VideoDisplay>();
                bool Warp = resets_ > 1 || options_.warp_;
                if (options_.probe_)
                {
                    ++options_.probe_->losses_;
                    if (Warp)
                        ++options_.probe_->warp_;
                }
                if (!display_->Init(Warp))
                    return fail({FailureKind::Unsupported, QStringLiteral("D3D11")});
                video_ = std::make_unique<VideoDecoder>(*file_);
                if (!decoder())
                    return fail({FailureKind::Unsupported, file_->info_.codec_});
                seek(state_.positionMs_);
            }
            void audioNotice(bool Missing)
            {
                if (Missing == noAudio_)
                    return;
                noAudio_ = Missing;
                notice({NoticeKind::NoAudio, {}, 0, 0, 0, Missing});
            }
            void restart()
            {
                if (pipeline_)
                    pipeline_->Update(state_);
                anchor_ = state_.positionMs_;
                clock_.start();
            }
            void cpu(const QString &Detail = {})
            {
                state_.hardware_ = false;
                if (!request_.hardware_)
                    return;
                // The status tooltip needs text. An empty notice selects the UI's standard explanation.
                state_.cpuReason_ = Detail.isEmpty()
                                        ? QObject::tr("그래픽 카드에서 %1 영상을 디코딩할 수 없습니다.").arg(file_->info_.codec_)
                                        : Detail;
                notice({NoticeKind::Cpu, Detail});
            }
            bool decoder()
            {
                auto Id = file_->Stream(file_->video_)->codecpar->codec_id;
                QString Detail;
                if (request_.hardware_ &&
                    (Id == AV_CODEC_ID_H264 || Id == AV_CODEC_ID_HEVC || Id == AV_CODEC_ID_AV1 ||
                     Id == AV_CODEC_ID_VP9 || Id == AV_CODEC_ID_MPEG2VIDEO || Id == AV_CODEC_ID_VC1))
                {
                    auto Hw = display_->Hardware();
                    if (!Hw)
                        Detail = QObject::tr("그래픽 카드의 영상 디코딩 장치를 초기화할 수 없습니다.");
                    else if (video_->Start(Hw))
                    {
                        state_.hardware_ = true;
                        state_.cpuReason_.clear();
                        return true;
                    }
                }
                cpu(Detail);
                return video_->Start(nullptr);
            }
            void primeCues()
            {
                if (!pipeline_)
                    return;
                for (int Slot = 0; Slot < 2; ++Slot)
                {
                    int Id = Slot ? state_.secondary_ : state_.subtitle_;
                    if (!subs_[Slot] || Id < 0 || Id >= 512)
                        continue;
                    for (auto &Packet : pipeline_->Captions(
                             Slot, Id, state_.positionMs_ + 2100 - qMin<qint64>(0, state_.subtitleDelayMs_)))
                    {
                        auto &P = *Packet;
                        if (P.stream_index != Id || P.pts == AV_NOPTS_VALUE)
                            continue;
                        cuesChanged_ = true;
                        subs_[Slot]->Feed({file_->Ms(Id, P.pts),
                                           av_rescale_q(P.duration, file_->Stream(Id)->time_base, {1, 1000}),
                                           QByteArray(reinterpret_cast<const char *>(P.data), P.size)});
                    }
                }
                if (cuesChanged_)
                    draw();
            }
            bool fallback()
            {
                if (!state_.hardware_ || video_->damaged_ || active_->Stopped() || file_->result_ == AVERROR(EACCES))
                    return false;
                cpu();
                return video_->Start(nullptr);
            }
            void readFailure()
            {
                if (pipeline_)
                    pipeline_->Stop();
                auto F = file_->error_;
                if (F.kind_ != FailureKind::Protected && file_->result_ != AVERROR(EIO))
                    F.kind_ = FailureKind::Incomplete;
                fail(F);
            }
            bool seek(qint64 Target, bool Fast = false, quint64 Serial = 0, bool Initial = false, int Step = 0)
            {
                auto Duration = file_->info_.durationMs_;
                if (state_.state_ == State::Buffering)
                    state_.state_ = State::Playing;
                Target = qBound<qint64>(0, Target, Duration > 0 ? Duration : MaxTimeMs);
                qint64 Prior = picture_.pts_;
                if (Step < 0)
                    Target = qMax<qint64>(0, Prior - 1);
                if (Step > 0)
                    Target = Prior + 1;
                qint64 Begin = Target;
                if (!Fast)
                {
                    if ((Initial && request_.autoSubtitle_ && options_.subtitles_ &&
                         !file_->info_.subtitles_.isEmpty()) ||
                        (state_.subtitle_ >= 0 && state_.subtitle_ < 512) ||
                        (state_.secondary_ >= 0 && state_.secondary_ < 512))
                        Begin -= 2000 + qBound(0LL, state_.subtitleDelayMs_, 2600LL);
                    if (state_.audio_ >= 0 && !options_.noDevice_)
                        Begin = qMin(Begin, Target - qBound(0LL, state_.audioDelayMs_, 2600LL) - 100);
                    if (Step < 0)
                        Begin = qMin(Begin, Target - 1000);
                }
                Begin = qMax<qint64>(0, Begin);
                if (!pipeline_)
                    pipeline_ = std::make_unique<VideoPipeline>(*file_, *video_, options_, wake_);
                pipeline_->Stop();
                if (options_.probe_)
                    ++options_.probe_->seekCount_;
                file_->readAhead_ = false;
                QElapsedTimer Stage;
                Stage.start();
                if ((!Initial || Begin) && !file_->Seek(Begin) && !file_->Seek(0) && !Initial)
                {
                    readFailure();
                    return false;
                }
                for (auto &S : subs_)
                    if (S)
                        S->Flush();
                video_->Reset(Begin);
                Selection Pick{Target, Fast};
                if (Initial && options_.probe_)
                    options_.probe_->seekMs_ = Stage.restart();
                pipeline_->Start(state_, Begin);
                auto Cancel = [&] { return active_->Stopped() || (Serial && Serial != seek_); };
                if (!pipeline_->Select(Pick, Step, Prior, Cancel))
                {
                    pipeline_->Stop();
                    if (Cancel())
                        return false;
                    if (pipeline_->codecFailed_ && fallback())
                        return seek(Target, Fast, Serial, false, Step);
                    if (!pipeline_->failed_ && !pipeline_->codecFailed_ && Begin > 0)
                        return seek(0);
                    readFailure();
                    return false;
                }
                if (Initial && options_.probe_)
                    options_.probe_->decodeMs_ = Stage.elapsed();
                picture_ = std::move(Pick.current_);
                state_.positionMs_ = Fast || Step ? qMax<qint64>(0, picture_.pts_) : Target;
                state_.bufferedMs_ = qMax(state_.positionMs_, picture_.pts_ + picture_.duration_);
                if ((picture_.frame_->flags & AV_FRAME_FLAG_INTERLACED) && !file_->info_.interlaced_)
                {
                    file_->info_.interlaced_ = true;
                    info();
                }
                primeCues();
                draw();
                restart();
                snapshot();
                return true;
            }
            void open(OpenRequest R)
            {
                close();
                request_ = std::move(R);
                auto Previous = std::exchange(state_, {});
                state_.endAction_ = Previous.endAction_;
                state_.volume_ = Previous.volume_;
                state_.audioDevice_ = Previous.audioDevice_;
                state_.rate_ = Previous.rate_;
                state_.muted_ = Previous.muted_ || request_.start_ == Start::MutedPlay;
                state_.place_ = request_.purpose_ == Purpose::Viewer ? Place::Viewer : Place::Panel;
                state_.state_ = State::Opening;
                noAudio_ = false;
                snapshot();
                QString Error;
                if (!runtime(Error))
                    return fail({FailureKind::MissingFfmpeg, Error});
                file_ = std::make_unique<VideoInput>(active_);
                file_->disconnect_ = options_.disconnect_;
                file_->probe_ = options_.probe_;
                file_->notify_ = [this, Token = active_](Notice N)
                {
                    QMetaObject::invokeMethod(
                        this,
                        [this, Token, N]
                        {
                            if (!Token->Stopped())
                                emit Notified(N);
                        },
                        Qt::QueuedConnection);
                };
                resets_ = 0;
                if (!file_->Open(request_.path_, options_.networkInput_))
                    return fail(file_->error_);
                if (!display_)
                    display_ = std::make_unique<VideoDisplay>();
                if (!display_->Init(options_.warp_))
                    return fail({FailureKind::Unsupported, QStringLiteral("D3D11")});
                auto &M = file_->info_;
                if (options_.probe_ && options_.probe_->unknownDuration_)
                    M.durationMs_ = 0;
                for (const auto &T : std::as_const(M.audio_))
                {
                    if (T.default_ || state_.audio_ < 0)
                        state_.audio_ = T.id_;
                    if (!request_.audioLanguage_.isEmpty() &&
                        (T.language_.compare(request_.audioLanguage_, Qt::CaseInsensitive) == 0 ||
                         QLocale(T.language_).language() == QLocale(request_.audioLanguage_).language()))
                    {
                        state_.audio_ = T.id_;
                        break;
                    }
                }
                // The CPU notice reads the display name from the receiving session's MediaInfo.
                info();
                video_ = std::make_unique<VideoDecoder>(*file_);
                if (!decoder())
                    return fail({FailureKind::Unsupported, M.codec_});
                if (options_.noDevice_ && state_.audio_ >= 0)
                    audioNotice(true);
                state_.state_ = request_.start_ == Start::Still ? State::Ready : State::Playing;
                qint64 Target = request_.startMs_ >= 0            ? request_.startMs_
                                : request_.start_ == Start::Still ? M.durationMs_ * request_.posterPercent_ / 100
                                                                  : 0;
                if (seek(Target, request_.start_ == Start::Still && request_.startMs_ < 0, 0, true) &&
                    options_.subtitles_ && !active_->Stopped())
                {
                    inbox_ = std::make_shared<SubtitleInbox>();
                    discover(false, request_.path_);
                }
            }
            void apply(const Job &J)
            {
                auto &C = J.command_;
                auto &S = state_;
                active_ = J.token_;
                if (C.action_ == Action::Close || C.action_ == Action::ReleaseFile)
                {
                    close();
                    display_.reset();
                    S.state_ = State::Idle;
                    S.positionMs_ = S.bufferedMs_ = 0;
                    post([this] { publishInfo({}); });
                    snapshot();
                    QMetaObject::invokeMethod(this, [this] { emit FileReleased(); }, Qt::QueuedConnection);
                    return;
                }
                // Settings and viewport often arrive immediately before Open (same GUI turn).
                // Cancel the obsolete file's work without dropping those session preferences.
                if (active_->Stopped())
                {
                    switch (C.action_)
                    {
                    case Action::SetOverlayControls:
                        controls_ = C.enabled_;
                        break;
                    case Action::SetViewport:
                        dpr_ = qBound(.25, C.dpr_, 16.);
                        viewport_ = C.size_.boundedTo({16384, 16384});
                        break;
                    case Action::SetRate:
                        S.rate_ = qBound(.5, C.rate_, 2.);
                        break;
                    case Action::SetAudioDevice:
                        S.audioDevice_ = C.text_;
                        break;
                    case Action::SetVolume:
                        S.volume_ = qBound(0, C.value_, 200);
                        break;
                    case Action::SetMuted:
                        S.muted_ = C.enabled_;
                        break;
                    case Action::SetSubtitleStyle:
                        style_ = C.style_;
                        break;
                    case Action::SetEndAction:
                        S.endAction_ = C.endAction_;
                        break;
                    default:
                        break;
                    }
                    return;
                }
                switch (C.action_)
                {
                case Action::Open:
                    return open(C.request_);
                case Action::Retry:
                {
                    auto R = request_;
                    R.startMs_ = S.positionMs_;
                    return open(R);
                }
                case Action::SetOverlayControls:
                    if (controls_ != C.enabled_)
                    {
                        controls_ = C.enabled_;
                        if (S.state_ == State::Playing)
                            nextCue_ = 0;
                        else
                            draw();
                    }
                    return;
                case Action::SetViewport:
                    dpr_ = qBound(.25, C.dpr_, 16.);
                    viewport_ = C.size_.boundedTo({16384, 16384});
                    draw();
                    return;
                case Action::SetAudioDevice:
                    S.audioDevice_ = C.text_;
                    if (file_)
                        restart();
                    break;
                case Action::SetVolume:
                    S.volume_ = qBound(0, C.value_, 200);
                    break;
                case Action::SetMuted:
                    S.muted_ = C.enabled_;
                    break;
                case Action::SetRate:
                    S.rate_ = qBound(.5, C.rate_, 2.);
                    if (file_)
                        restart();
                    break;
                case Action::SetSubtitleStyle:
                    style_ = C.style_;
                    styles();
                    if (subs_[0])
                    {
                        auto Encoding = SubtitleEncoding(*subs_[0]);
                        if (state_.subtitleEncoding_ != Encoding)
                        {
                            state_.subtitleEncoding_ = Encoding;
                            snapshot();
                        }
                    }
                    draw();
                    return;
                case Action::SetEndAction:
                    S.endAction_ = C.endAction_;
                    break;
                default:
                    if (file_ && picture_.frame_)
                        control(J);
                    return;
                }
                snapshot();
            }
            void control(const Job &J)
            {
                auto &C = J.command_;
                auto &S = state_;
                switch (C.action_)
                {
                case Action::Toggle:
                case Action::Pause:
                case Action::Play:
                    if (C.action_ == Action::Pause ||
                        (C.action_ == Action::Toggle && (S.state_ == State::Playing || S.state_ == State::Buffering)))
                    {
                        S.state_ = State::Paused;
                    }
                    else if (S.state_ != State::Playing)
                    {
                        bool Ended = S.state_ == State::Ended;
                        S.state_ = State::Playing;
                        if (Ended)
                        {
                            seek(Ended ? 0 : S.positionMs_);
                            return;
                        }
                        restart();
                    }
                    break;
                case Action::Stop:
                    S.state_ = State::Ready;
                    seek(0);
                    return;
                case Action::StepFrame:
                    S.state_ = State::Paused;
                    seek(S.positionMs_, false, 0, false, C.value_);
                    return;
                case Action::SeekTo:
                case Action::SeekBy:
                    if (S.state_ == State::Ended)
                        S.state_ = State::Paused;
                    seek(C.positionMs_ + (C.action_ == Action::SeekBy ? S.positionMs_ : 0),
                         C.seekMode_ == SeekMode::Fast, C.action_ == Action::SeekTo ? J.seek_ : 0);
                    return;
                case Action::SelectAudio:
                    if (C.value_ != -1 &&
                        !std::ranges::any_of(file_->info_.audio_, [&](auto &T) { return T.id_ == C.value_; }))
                        return;
                    S.audio_ = C.value_;
                    restart();
                    break;
                case Action::SetAudioDelay:
                    S.audioDelayMs_ = C.positionMs_;
                    restart();
                    break;
                case Action::SetSubtitleDelay:
                    S.subtitleDelayMs_ = C.positionMs_;
                    primeCues();
                    draw();
                    break;
                case Action::SelectSubtitle:
                case Action::SelectSecondarySubtitle:
                    subtitle(C.action_ == Action::SelectSecondarySubtitle ? 1 : 0, C.value_);
                    return;
                case Action::AddSubtitleFile:
                    discover(true, C.text_, C.value_ == 1);
                    return;
                case Action::SetLoop:
                    S.loopA_ = C.positionMs_;
                    S.loopB_ = C.endMs_;
                    break;
                case Action::SetAspect:
                    S.aspect_ = C.aspect_;
                    draw();
                    break;
                case Action::SetRotation:
                    S.rotation_ = C.value_;
                    draw();
                    break;
                case Action::SetFit:
                    S.fit_ = C.fit_;
                    draw();
                    break;
                case Action::SetPlace:
                    S.place_ = C.place_;
                    draw();
                    break;
                case Action::ShowOsd:
                    osd_ = C.text_;
                    osdEnd_ = QDeadlineTimer(C.value_);
                    draw();
                    return;
                case Action::RequestThumbnail:
                case Action::CaptureScene:
                    capture(C);
                    return;
                default:
                    return;
                }
                snapshot();
            }
            int tick()
            {
                auto &S = state_;
                if (auto Deadline = pipeline_->preRollUntil_.load(); Deadline && GetTickCount64() < Deadline)
                {
                    clock_.restart();
                    return 10;
                }
                auto Audio = pipeline_->audioClock_.load();
                auto Now = Audio < 0 || Audio == anchor_ ? anchor_ + qRound64(clock_.elapsed() * S.rate_) : Audio;
                if (Audio >= 0 && Audio != anchor_)
                {
                    anchor_ = Now;
                    clock_.restart();
                }
                // Switching clocks must not rewind the timeline. Only seek() moves it back.
                Now = qMax(Now, S.positionMs_);
                if (S.state_ == State::Buffering)
                    Now = S.positionMs_;
                if (S.loopB_ >= 0 && Now >= S.loopB_)
                {
                    seek(S.loopA_);
                    return 0;
                }
                auto Out = pipeline_->Take(Now);
                bool Changed = bool(Out.picture_.frame_);
                if (Changed)
                {
                    if (!viewport_.isEmpty())
                        S.dropped_ += Out.dropped_;
                    picture_ = std::move(Out.picture_);
                    if (auto P = options_.probe_)
                    {
                        ++P->frames_;
                        P->lag_ = Now - picture_.pts_;
                        P->maxLag_ = qMax(P->maxLag_.load(), P->lag_.load());
                    }
                }
                auto Last = picture_.pts_ + picture_.duration_;
                S.bufferedMs_ = qMax(Last, Out.buffered_);
                if (!file_->local_ && Out.starved_ && Now >= Last)
                {
                    if (S.state_ != State::Buffering)
                    {
                        S.state_ = State::Buffering;
                        pipeline_->Update(S);
                        snapshot();
                    }
                    return -1;
                }
                if (S.state_ == State::Buffering)
                {
                    S.state_ = State::Playing;
                    restart();
                    snapshot();
                }
                S.positionMs_ = qBound<qint64>(0, Now, MaxTimeMs);
                pipeline_->Update(S);
                if (Changed || (nextCue_ != MaxTimeMs && Now >= nextCue_))
                    draw();
                sendPosition(S.bufferedMs_);
                if (Out.end_)
                {
                    auto Duration = file_->info_.durationMs_;
                    if (Duration > Last + 5000 && Now >= Last && file_->info_.audio_.empty())
                    {
                        fail({FailureKind::Incomplete, {}});
                        return 0;
                    }
                    if (!Duration || S.audioDelayMs_ > 0)
                    {
                        auto End = pipeline_->audioEnd_.load();
                        if (End < 0)
                            return 10;
                        Last = qMax(Last, End);
                    }
                    if (Now >= qMax(Duration, Last))
                    {
                        if (S.endAction_ == EndAction::Repeat)
                        {
                            seek(0);
                            return 0;
                        }
                        S.state_ = State::Ended;
                        pipeline_->Update(S);
                        S.positionMs_ = Duration ? Duration : Last;
                        snapshot();
                        post([this] { emit Ended(); });
                        return 0;
                    }
                }
                auto WakeAt = qMin(nextCue_, Out.empty_ ? Now + 10 : Out.next_);
                return qBound(1, int(qMin<qint64>(50, qRound64((WakeAt - Now) / S.rate_))), 50);
            }
            void run()
            {
                auto Com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                HANDLE Timer =
                    CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
                for (;;)
                {
                    std::optional<Job> J;
                    {
                        std::lock_guard Lock(mutex_);
                        if (quit_)
                            break;
                        if (!jobs_.empty())
                        {
                            J = std::move(jobs_.front());
                            jobs_.pop_front();
                        }
                        else if (state_.state_ == State::Idle && !file_)
                        {
                            if (Timer)
                                CloseHandle(Timer);
                            if (SUCCEEDED(Com))
                                CoUninitialize();
                            running_ = false;
                            return;
                        }
                    }
                    if (J)
                    {
                        if (J->command_.action_ == Action::SeekBy)
                        {
                            // Keep one short window for key auto-repeat bursts. Do not reorder other commands.
                            WaitForSingleObject(J->token_->stop_, 8);
                            std::lock_guard Lock(mutex_);
                            if (!jobs_.empty() && jobs_.front().command_.action_ == Action::SeekBy)
                            {
                                auto &Next = jobs_.front().command_;
                                J->command_.positionMs_ =
                                    qBound(-MaxTimeMs, J->command_.positionMs_ + Next.positionMs_, MaxTimeMs);
                                J->command_.seekMode_ = Next.seekMode_;
                                jobs_.pop_front();
                            }
                        }
                        apply(*J);
                        if (J->command_.action_ != Action::SetOverlayControls && pipeline_ && !active_->Stopped())
                            pipeline_->Update(state_);
                        continue;
                    }
                    int PositionWait = -1;
                    if (pipeline_ && !active_->Stopped())
                    {
                        if (recover_ || (pipeline_->codecFailed_ && display_->Lost()))
                        {
                            recoverDevice();
                            continue;
                        }
                        if (pipeline_->failed_ || pipeline_->codecFailed_)
                        {
                            pipeline_->Stop();
                            if (pipeline_->codecFailed_ && fallback())
                                seek(state_.positionMs_);
                            else
                                readFailure();
                            continue;
                        }
                        if (state_.state_ == State::Paused || state_.state_ == State::Ready)
                        {
                            const auto Frontier = pipeline_->frontier_.load();
                            if (Frontier > state_.bufferedMs_)
                                PositionWait = sendPosition(Frontier);
                        }
                        if (pipeline_->RecoverWindows(state_))
                        {
                            restart();
                            snapshot();
                            osd_ = QObject::tr("추가 읽기 실패로 지연 시간을 조정했습니다.");
                            osdEnd_ = QDeadlineTimer(3000);
                            if (options_.probe_)
                                ++options_.probe_->windowNotices_;
                            draw();
                        }
                        int Missing = pipeline_->missing_.exchange(-1);
                        if (Missing >= 0)
                            audioNotice(Missing);
                        primeCues();
                    }
                    if (inbox_ && !active_->Stopped())
                        acceptSubtitles();
                    if (retryPresent_.hasExpired())
                        draw(true);
                    if (refresh_.hasExpired())
                    {
                        refresh_ = QDeadlineTimer(QDeadlineTimer::Forever);
                        if (!scenes_.empty())
                            finishScene();
                        else
                            draw();
                    }
                    int Wait = -1;
                    if (!osd_.isEmpty() && osdEnd_.hasExpired())
                    {
                        osd_.clear();
                        draw();
                    }
                    if (file_ && (state_.state_ == State::Playing || state_.state_ == State::Buffering) &&
                        !active_->Stopped())
                    {
                        Wait = tick();
                    }
                    else if (!osd_.isEmpty())
                        Wait = int(osdEnd_.remainingTime());
                    if (PositionWait >= 0)
                        Wait = Wait < 0 ? PositionWait : qMin(Wait, PositionWait);
                    if (!retryPresent_.isForever())
                        Wait = Wait < 0 ? int(retryPresent_.remainingTime())
                                        : qMin(Wait, int(retryPresent_.remainingTime()));
                    if (!refresh_.isForever())
                        Wait = Wait < 0 ? int(refresh_.remainingTime()) : qMin(Wait, int(refresh_.remainingTime()));
                    if (!Wait)
                        continue;
                    HANDLE Events[4] = {wake_};
                    DWORD Count = 1;
                    if (inbox_)
                        Events[Count++] = inbox_->event_;

                    if (Wait > 0 && Timer)
                    {
                        LARGE_INTEGER Due{};
                        Due.QuadPart = -10000LL * Wait;
                        if (SetWaitableTimer(Timer, &Due, 0, nullptr, nullptr, FALSE))
                        {
                            Events[Count++] = Timer;
                            Wait = -1;
                        }
                    }
                    WaitForMultipleObjects(Count, Events, FALSE, DWORD(Wait));
                }
                close();
                display_.reset();
                if (Timer)
                    CloseHandle(Timer);
                if (SUCCEEDED(Com))
                    CoUninitialize();
                std::lock_guard Lock(mutex_);
                running_ = false;
            }
        };
    } // namespace
    IVideoSession *CreateVideoSession(QObject *Owner, EngineOptions Options)
    {
        return new Engine(Owner, std::move(Options));
    }
} // namespace hc::video
