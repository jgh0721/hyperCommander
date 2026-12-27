#include "stdafx.h"
#include "videoHost.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "videoWire.hpp"
#include "videoClient.hpp"
#include "UniqueLibs/video/videoFormats.hpp"
#include "testPattern.hpp"
#include "resumeStore.hpp"
#include "contract/fakeVideoSession.hpp"
#include "commonLibs/remote/ipc/identity.hpp"
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    namespace
    {
        using namespace hc::remote;
        QString normalized(QString P)
        {
            P = QDir::fromNativeSeparators(P);
            if (P.startsWith("//?/UNC/", Qt::CaseInsensitive))
                P = "//" + P.mid(8);
            else if (P.startsWith("//?/"))
                P.remove(0, 4);
            return QDir::cleanPath(P).toCaseFolded();
        }

    } // namespace

    bool VideoHostAccess::Allows(ClientRole Role) const
    {
        return (main_ && Role == ClientRole::Main) || (child_ && Role == ClientRole::Child) ||
               (standalone_ && Role == ClientRole::Standalone);
    }
    VideoHostAccess VideoAccessForRole(const QString &Role, bool Pattern)
    {
        if (Role == "hc")
            return {true, Pattern, true, true};
        if (Role == "broker")
            return {false, true, true, false};
        if (Role == "editor" || Role == "search")
            return {false, false, true, false};
        return {};
    }

    // Enumerate on a pool thread. Compare once per file instead of sorting
    // a potentially large UNC directory. Only ambiguous formats need I/O.
    QString AdjacentVideo(const QString &Path, int Step, const QJsonObject &Settings)
    {
        if (Step != -1 && Step != 1)
            return {};
        const QFileInfo Current(Path);
        const auto Name = Current.fileName();
        const auto Extensions = VideoExtensions(Settings);
        QCollator Order{QLocale::system()};
        Order.setNumericMode(true);
        Order.setCaseSensitivity(Qt::CaseInsensitive);
        auto Compare = [&](const QString &A, const QString &B) {
            auto Result = Order.compare(A, B);
            if (Result == 0)
                Result = A.compare(B, Qt::CaseInsensitive);
            return Step > 0 ? Result : -Result;
        };
        QString Best;
        QDirListing Files(Current.absolutePath(), QDirListing::IteratorFlag::FilesOnly);
        for (const auto &Item : Files)
        {
            auto Candidate = Item.fileName();
            if (Compare(Candidate, Name) <= 0 || (!Best.isEmpty() && Compare(Candidate, Best) >= 0))
                continue;
            auto Suffix = QFileInfo(Candidate).suffix().toLower();
            if (!Extensions.contains(Suffix))
                continue;
            QByteArray Prefix;
            if (Suffix == "ts" || Suffix == "vob")
            {
                QFile File(Item.filePath());
                if (!File.open(QIODevice::ReadOnly))
                    continue;
                Prefix = File.read(512);
            }
            if (IsVideoDocument(Suffix, Prefix, Extensions))
                Best = Candidate;
        }
        return Best.isEmpty() ? QString{} : Current.absoluteDir().filePath(Best);
    }

    namespace
    {
        struct Peer
        {
            DWORD pid_ = 0;
            std::optional<ClientRole> role_;
            bool keep_ = false;
            bool rejected_ = false;
        };

        struct Entry final : IVideoSession
        {
            QString key_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
            Channel *owner_ = nullptr;
            QString route_, pipOrigin_, fileKey_;
            OpenRequest request_;
            IVideoSession *player_ = nullptr;
            // PIP uses the same presentation and command path as a remote viewer.
            using IVideoSession::publishInfo;
            using IVideoSession::publishPosition;
            using IVideoSession::publishSnapshot;
            using IVideoSession::publishSurface;
            std::optional<Failure> failure_;
            std::optional<OpenRequest> releasedRequest_;
            std::unique_ptr<TestPattern> pattern_;
            qint64 frame_ = 0, durationMs_ = 0;
            quint64 openGeneration_ = 0;
            qint64 routeGeneration_ = 0;
            quint64 submitted_ = 0;
            std::optional<Command> nextOpen_;
            QStringList previousPaths_;
            QSet<QString> requestedSubtitles_;
            QList<std::function<void()>> previousReleased_;
            Command viewport_{Action::SetViewport};
            QSize patternSize_;
            Place place_ = Place::Panel;
            Surface pendingSurface_;
            QDeadlineTimer resumeDeadline_{QDeadlineTimer::Forever};
            bool awaitingDraw_ = false;
            bool closing_ = false;
            bool opening_ = false;
            bool resumePending_ = false, resumeResolved_ = false;
            std::optional<Action> resumeControl_;
            QList<Command> pending_;
            // An Opening snapshot is the engine's acknowledgement of closing
            // the previous file. Never have two unacknowledged Opens. A newer
            // request supersedes any queued one, including its resume lookup.
            void dispatchOpen()
            {
                if (submitted_ || !nextOpen_ || closing_)
                    return;
                submitted_ = openGeneration_;
                auto Cmd = *std::exchange(nextOpen_, std::nullopt);
                const int Delay =
                    pattern_ && !previousPaths_.isEmpty() ? qEnvironmentVariableIntValue("HC_VIDEO_TEST_OPEN_MS") : 0;
                if (Delay > 0)
                    QTimer::singleShot(Delay, Qt::PreciseTimer, this, [this, Cmd] {
                        if (!closing_)
                            player_->Submit(Cmd);
                    });
                else
                    player_->Submit(Cmd);
            }
            void retired()
            {
                previousPaths_.clear();
                for (auto &Done : std::exchange(previousReleased_, {}))
                    Done();
            }
            bool holdFrame(State StateNow)
            {
                if (StateNow == State::Failed)
                {
                    resumePending_ = awaitingDraw_ = false;
                    pendingSurface_.reset();
                }
                if (StateNow == State::Opening || StateNow == State::Failed || StateNow == State::Idle)
                    return false;
                if (resumePending_)
                {
                    if (StateNow == State::Ready && resumeDeadline_.isForever())
                    {
                        // Opening only acknowledges release of the previous file.
                        // Ready is the first decoded picture, even with a hidden viewport.
                        if (resumeResolved_)
                        {
                            restoreViewport();
                            return true;
                        }
                        resumeDeadline_.setRemainingTime(500, Qt::PreciseTimer);
                        QTimer::singleShot(500, Qt::PreciseTimer, this, [this, Generation = openGeneration_] {
                            if (Generation == openGeneration_)
                                finishResume(-1);
                        });
                    }
                    return true;
                }
                // Resize publishes the handle just before Present. Wait for the
                // following playback snapshot before attaching a reused chain.
                return awaitingDraw_ && !pendingSurface_;
            }
            void finishResume(qint64 Position)
            {
                if (!resumePending_ || closing_)
                    return;
                resumeResolved_ = true;
                if (Position > 0)
                {
                    Command Seek{Action::SeekTo};
                    Seek.positionMs_ = Position;
                    forward(Seek);
                }
                // Submit a known seek immediately, but keep user controls ahead
                // of the first presentation while the engine is opening.
                if (!resumeDeadline_.isForever())
                    restoreViewport();
            }
            void restoreViewport()
            {
                // Queue the viewport behind the seek. Until then even a repaint
                // or a subtitle update cannot present the provisional picture.
                resumePending_ = false;
                awaitingDraw_ = !viewport_.size_.isEmpty();
                forward(viewport_);
                // Still needs an acknowledgement after drawing, even while
                // minimized. SetPlace leaves its playback state unchanged.
                Command Activate{resumeControl_.value_or(Action::SetPlace)};
                Activate.place_ = place_;
                forward(Activate);
            }
            void Submit(const Command &C) override
            {
                if (closing_)
                    return;
                if (C.action_ == Action::Close || C.action_ == Action::ReleaseFile)
                {
                    // A local PIP close must interrupt a slow open immediately.
                    resumePending_ = awaitingDraw_ = false;
                    pending_.clear();
                    nextOpen_.reset();
                    player_->Submit(C);
                    return;
                }
                if (C.action_ == Action::AddSubtitleFile)
                {
                    // Discovery can outlive the IPC turn and may still be
                    // queued behind Opening. Protect the input from receipt.
                    auto Path = normalized(C.text_);
                    if (requestedSubtitles_.size() >= 512 && !requestedSubtitles_.contains(Path))
                        return;
                    requestedSubtitles_.insert(Path);
                }
                if (C.action_ == Action::SetPlace)
                    place_ = C.place_;
                if (C.action_ == Action::SetViewport)
                {
                    viewport_ = C;
                    if (resumePending_)
                        return;
                    // An already issued handle survives a zero-size viewport.
                    // The engine reuses it without emitting SurfaceChanged again.
                    if (C.size_.isEmpty() && !pendingSurface_)
                        awaitingDraw_ = false;
                }
                // While the first frame is held, apply the user's intent before
                // autorun. Never let a late lookup undo an explicit seek or stop.
                if (resumePending_)
                {
                    switch (C.action_)
                    {
                    case Action::Toggle:
                        resumeControl_ = resumeControl_ == Action::Play ? Action::Pause : Action::Play;
                        return;
                    case Action::Play:
                    case Action::Pause:
                        resumeControl_ = C.action_;
                        return;
                    case Action::StepFrame:
                    case Action::Stop:
                        resumeControl_.reset();
                        [[fallthrough]];
                    case Action::SeekBy:
                    case Action::SeekTo:
                        forward(C);
                        restoreViewport();
                        return;
                    case Action::Retry:
                        resumePending_ = false;
                        break;
                    default:
                        break;
                    }
                }
                forward(C);
            }
            void forward(const Command &C)
            {
                // File-local commands may be superseded. Preferences live on
                // the engine and must survive even if another Open arrives now.
                // Overlay visibility belongs to the current surface, not to a media file.
                // Keep the latest state across rapid opens without queuing a viewport resize.
                if (opening_ && !IsSessionPreference(C.action_) && C.action_ != Action::SetOverlayControls)
                {
                    if (pending_.size() < 512)
                        pending_.append(C);
                    return;
                }
                if (pattern_ && C.action_ == Action::SetViewport)
                {
                    // FakeVideoSession also processes seeks asynchronously.
                    QMetaObject::invokeMethod(
                        this,
                        [this, C, Generation = openGeneration_] {
                            if (closing_ || Generation != openGeneration_)
                                return;
                            // Model the engine retaining its swap chain on minimize.
                            const bool Minimize = qEnvironmentVariableIsSet("HC_VIDEO_TEST_MINIMIZE");
                            if (Minimize && C.size_.isEmpty())
                                return;
                            auto Handle = pattern_->Create(C.size_, !request_.hardware_);
                            if (Minimize && Handle == player_->CurrentSurface())
                                return;
                            draw();
                            if (Handle != CurrentSurface() || awaitingDraw_ || C.size_ != patternSize_)
                                static_cast<FakeVideoSession *>(player_)->SetSurface(Handle);
                            patternSize_ = C.size_;
                        },
                        Qt::QueuedConnection);
                    return;
                }
                if (C.action_ == Action::Retry)
                {
                    opening_ = true;
                    failure_.reset();
                    submitted_ = ++openGeneration_;
                    // Retry repeats the engine's temporary Still request.
                    // Restore the original play intent after it reopens.
                    pending_.append(viewport_);
                    if (resumeControl_)
                        pending_.append(Command{*resumeControl_});
                }
                player_->Submit(C);
            }
            QList<std::function<void()>> released_;
            void send(QJsonObject Json, QImage Image = {}, Surface Handle = {})
            {
                if (!owner_ || route_.isEmpty())
                    return;
                Json["id"] = route_;
                Json["generation"] = routeGeneration_;
                owner_->Post({Json, Image, Handle});
            }
            void draw()
            {
                if (!pattern_)
                    return;
                auto Image = pattern_->Draw(++frame_);
                if (Image.isNull())
                    return;
                auto Fake = static_cast<FakeVideoSession *>(player_);
                Fake->SetThumbnail(Image);
                Fake->SetScene(Image);
            }
        };

        class Host : public QObject
        {
            Scope scope_;
            HostHooks hooks_;
            ResumeStore resume_;
            QHash<Channel *, Peer> clients_;
            QJsonObject settings_;
            bool lastKeep_ = false, playing_ = false;
            quint64 generation_ = 0;
            QList<Entry *> entries_;
            Entry *pip_ = nullptr;
            qint64 sequence_ = 0;
            QElapsedTimer idle_;
            QTimer tick_;
            std::jthread listener_;

          public:
            Host(Scope S, HostHooks Hooks) : scope_(S), hooks_(std::move(Hooks)), resume_(S.config_) {}
            ~Host() override
            {
                if (listener_.joinable())
                {
                    listener_.request_stop();
                    listener_.join();
                }
                qDeleteAll(entries_);
                qDeleteAll(clients_.keys());
            }
            int Run()
            {
                auto L = Listen(scope_, true);
                if (!L)
                    return 3;
                listener_ = std::jthread([this, L = std::move(L)](std::stop_token Stop) mutable {
                    while (!Stop.stop_requested() && L)
                    {
                        auto P = Accept(L, scope_, QDeadlineTimer(1000), Stop);
                        if (P)
                            QMetaObject::invokeMethod(
                                this, [this, P = std::move(P)]() mutable { accept(std::move(P)); },
                                Qt::QueuedConnection);
                    }
                    if (!Stop.stop_requested())
                        QCoreApplication::quit();
                });
                // Main owns the event. A standalone player never creates it.
                if (Handle Ready{
                        OpenEventW(EVENT_MODIFY_STATE, FALSE, VideoReadyEventName(scope_).toStdWString().c_str())})
                    SetEvent(Ready.value_);
                idle_.start();
                connect(&tick_, &QTimer::timeout, this, [this] {
                    if (!scope_.Ready() || (clients_.isEmpty() && entries_.isEmpty() && idle_.elapsed() >= 10000))
                        QCoreApplication::quit();
                });
                connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
                    for (auto E : entries_)
                        if (!E->closing_)
                            save(E);
                    if (pip_ && hooks_.pip_)
                        hooks_.pip_({});
                    // This is the dedicated --video-session process. Keep the
                    // watchdog alive through deferred deletes, engine joins and
                    // Qt pool teardown, any of which can stall on a dead share.
                    std::thread([] {
                        Sleep(2000);
                        TerminateProcess(GetCurrentProcess(), ERROR_TIMEOUT);
                    }).detach();
                });
                tick_.start(100);
                return QCoreApplication::exec();
            }

          private:
            Entry *last() const
            {
                Entry *Best = nullptr;
                for (auto E : entries_)
                    if (!E->closing_ && E->Snapshot().playSequence_ > 0 &&
                        (!Best || E->Snapshot().playSequence_ > Best->Snapshot().playSequence_))
                        Best = E;
                return Best;
            }
            void broadcast(QJsonObject Json)
            {
                for (auto C : clients_.keys())
                    C->Post({Json});
            }
            void activity()
            {
                const bool Active = std::any_of(entries_.cbegin(), entries_.cend(), [](const Entry *E) {
                    auto S = E->Snapshot().state_;
                    return !E->closing_ && (S == State::Playing || S == State::Buffering);
                });
                if (std::exchange(playing_, Active) != Active)
                    broadcast({{"op", "activity"}, {"playing", Active}});
            }
            QJsonObject lastEvent(bool Started = false) const
            {
                auto E = last();
                return {{"op", Started ? "started" : "last"},
                        {"id", E ? E->key_ : QString{}},
                        {"seq", E ? E->Snapshot().playSequence_ : 0},
                        {"playing", playing_}};
            }
            Channel *mainClient() const
            {
                for (auto It = clients_.cbegin(); It != clients_.cend(); ++It)
                    if (It->role_ == ClientRole::Main)
                        return It.key();
                return nullptr;
            }
            void disconnected(Channel *C)
            {
                auto Removed = clients_.take(C);
                if (pip_)
                {
                    auto Owner = pip_->owner_;
                    const bool Child = Owner && clients_.value(Owner).role_ == ClientRole::Child;
                    if (Removed.role_ == ClientRole::Main && (Owner == C || Child))
                    {
                        pip_->owner_ = nullptr;
                        pip_->pipOrigin_.clear();
                        if (!Removed.keep_)
                            close(pip_);
                        else
                            pipChanged();
                    }
                    else if (Owner == C)
                    {
                        const bool WasChild = Removed.role_ == ClientRole::Child;
                        pip_->owner_ = WasChild ? mainClient() : nullptr;
                        pip_->pipOrigin_.clear();
                        if (WasChild && !pip_->owner_ && !lastKeep_)
                            close(pip_);
                        else
                            pipChanged();
                    }
                }
                for (auto E : QList<Entry *>(entries_))
                    if (E->owner_ == C)
                    {
                        E->owner_ = nullptr;
                        close(E);
                    }
                C->deleteLater();
                idle_.restart();
            }
            QJsonObject pipEvent(Channel *C, bool Released = false) const
            {
                const bool Owner = pip_ && pip_->owner_ == C;
                QJsonObject Event{{"op", "pip"}, {"id", pip_ ? pip_->key_ : QString{}},
                                  {"owner", Owner}, {"released", Released}};
                // An adopting main window needs the request and the new key atomically.
                // Other connections must not receive the owner's media path.
                if (Owner)
                    Event["data"] = ToJson(pip_->request_);
                return Event;
            }
            void request(int Step)
            {
                if (!pip_ || Step < -1 || Step > 1)
                    return;
                auto E = pip_;
                if (auto Owner = E->owner_)
                {
                    auto Pid = clients_.value(Owner).pid_;
                    if (Pid)
                        AllowSetForegroundWindow(Pid);
                    Owner->Post({{{"op", Step ? "step" : "return"}, {"step", Step}, {"data", ToJson(E->request_)}}});
                    return;
                }
                if (!Step)
                {
                    if (hooks_.viewer_)
                        hooks_.viewer_(E->request_, E->Snapshot().positionMs_, E->key_);
                    return;
                }
                if (E->request_.temporary_ || E->opening_)
                    return;
                const auto Generation = ++generation_;
                auto Watcher = new QFutureWatcher<QString>(E);
                connect(Watcher, &QFutureWatcher<QString>::finished, E, [this, E, Generation, Watcher] {
                    Watcher->deleteLater();
                    if (E != pip_ || E->owner_ || Generation != generation_ || Watcher->result().isEmpty())
                        return;
                    auto Next = E->request_;
                    Next.path_ = Watcher->result();
                    Next.itemKey_ = Next.path_;
                    Next.displayName_ = QFileInfo(Next.path_).fileName();
                    Next.startMs_ = -1;
                    Next.start_ = Start::Play;
                    replace(Next);
                });
                QPromise<QString> Promise;
                Watcher->setFuture(Promise.future());
                QThreadPool::globalInstance()->start(
                    [Promise = std::move(Promise), Path = E->request_.path_, Step, Settings = settings_]() mutable {
                        Promise.start();
                        Promise.addResult(AdjacentVideo(Path, Step, Settings));
                        Promise.finish();
                    });
            }
            void replace(Entry *E, const OpenRequest &Request)
            {
                save(E);
                if (!E->opening_ || E->submitted_ == E->openGeneration_)
                    E->previousPaths_.append(E->request_.path_);
                if (!E->opening_)
                    for (const auto &T : E->player_->Info().subtitles_)
                        if (!T.path_.isEmpty())
                            E->previousPaths_.append(T.path_);
                E->previousPaths_.append(E->requestedSubtitles_.values());
                E->requestedSubtitles_.clear();
                E->fileKey_.clear();
                E->durationMs_ = 0;
                E->request_ = Request;
                E->pending_.clear();
                E->nextOpen_.reset();
                Command Cmd{Action::Open};
                Cmd.request_ = Request;
                const bool Full = E->place_ == Place::Fullscreen;
                begin(E, Cmd);
                if (Full)
                    E->SetPlace(Place::Fullscreen);
            }
            void replace(const OpenRequest &Request)
            {
                auto E = pip_;
                if (!E || E->closing_)
                    return;
                replace(E, Request);
                Command Move{Action::SetPlace};
                Move.place_ = Place::Pip;
                E->Submit(Move);
                newPipKey();
            }
            void updateWindow()
            {
                if (!hooks_.pip_)
                    return;
                PipContext Context;
                if (auto E = pip_)
                {
                    Context.session_ = E;
                    Context.ownerAlive_ = E->owner_ != nullptr;
                    Context.request_ = E->request_;
                    Context.settings_ = settings_;
                    auto Dispatch = [this, Target = QPointer<Entry>(E)](int Step) {
                        if (Target && Target == pip_)
                            request(Step);
                    };
                    Context.return_ = Context.viewer_ = [Dispatch] { Dispatch(0); };
                    Context.step_ = [Dispatch](int Step) {
                        if (Step == -1 || Step == 1)
                            Dispatch(Step);
                    };
                }
                hooks_.pip_(std::move(Context));
            }
            void newPipKey()
            {
                // A delayed viewer launch must match this particular placement
                // AND file, even when both use the same engine and window.
                pip_->key_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
                pipChanged();
                if (pip_ == last())
                    broadcast(lastEvent());
            }
            void pipChanged(bool Released = false)
            {
                ++generation_;
                updateWindow();
                for (auto C : clients_.keys())
                    C->Post({pipEvent(C, Released)});
            }
            void preparePipResume(Entry *E)
            {
                // Quick previews skip lookup on Open. Cache the key on promotion
                // so shutdown can flush position without touching the share.
                if (E->request_.purpose_ != Purpose::QuickPreview || !E->request_.resume_ || E->request_.temporary_ ||
                    !E->fileKey_.isEmpty())
                    return;
                auto Watcher = new QFutureWatcher<QString>(E);
                connect(Watcher, &QFutureWatcher<QString>::finished, E, [E, Watcher, Generation = E->openGeneration_] {
                    if (Generation == E->openGeneration_)
                        E->fileKey_ = Watcher->result();
                    Watcher->deleteLater();
                });
                resolveKey(Watcher, E->request_.path_);
            }
            void save(Entry *E)
            {
                if (!E->request_.resume_ || E->request_.temporary_ || E->opening_ ||
                    E->Snapshot().state_ == State::Opening || E->durationMs_ <= 300000)
                    return;
                if (!E->fileKey_.isEmpty())
                {
                    resume_.Save(E->fileKey_, E->Snapshot().positionMs_, E->durationMs_);
                    return;
                }
                // A rapid PIP replacement can beat the background lookup.
                if (E != pip_ || E->request_.purpose_ != Purpose::QuickPreview || QCoreApplication::closingDown())
                    return;
                auto Watcher = new QFutureWatcher<QString>(this);
                connect(Watcher, &QFutureWatcher<QString>::finished, this,
                        [this, Watcher, Pos = E->Snapshot().positionMs_, Duration = E->durationMs_] {
                            resume_.Save(Watcher->result(), Pos, Duration);
                            Watcher->deleteLater();
                        });
                resolveKey(Watcher, E->request_.path_);
            }
            void finish(Entry *E)
            {
                if (!entries_.removeOne(E))
                    return;
                if (E == pip_)
                {
                    pip_ = nullptr;
                    pipChanged();
                }
                E->retired();
                QJsonObject Event{{"op", "released"}};
                if (E->releasedRequest_)
                    Event["data"] = ToJson(*E->releasedRequest_);
                E->send(Event);
                for (auto &Done : E->released_)
                    Done();
                E->deleteLater();
                activity();
                idle_.restart();
                broadcast(lastEvent());
            }
            void close(Entry *E, bool Released = false)
            {
                if (E->closing_)
                    return;
                E->closing_ = true;
                if (Released)
                {
                    // Only a file-operation release permits explicit viewer replay.
                    // The away proxy may still describe the first file in a PIP.
                    E->releasedRequest_ = E->request_;
                    E->releasedRequest_->startMs_ = qMax<qint64>(0, E->Snapshot().positionMs_);
                }
                activity();
                save(E);
                if (E == pip_)
                {
                    pip_ = nullptr;
                    // The away proxy receives the ordinary release only after
                    // the engine drains the file. Never route playback to it.
                    if (Released)
                        E->route_ = std::exchange(E->pipOrigin_, {});
                    pipChanged(Released);
                }
                E->player_->ReleaseFile();
            }
            void accept(std::unique_ptr<Pipe> P)
            {
                if (clients_.size() >= 63)
                    return;
                auto C = new Channel(this);
                clients_.insert(C, Peer{GetProcessId(P->process_.value_)});
                // Only unsigned test builds authenticate hc_video_tests as an
                // HC peer. Exercise child handoff with the actual engine too.
                const bool Fixture =
                    P->role_ == "hc" && QFileInfo(ipc::Image(P->process_.value_)).fileName() == "hc_video_tests.exe";
                connect(C, &Channel::Received, this,
                        [this, C, Access = VideoAccessForRole(P->role_, !hooks_.create_ || Fixture)](
                            const Packet &Data) { receive(C, Access, Data.json_); });
                connect(C, &Channel::Disconnected, this, [this, C] { disconnected(C); });
                C->Accept(std::move(P));
                C->Post({lastEvent()});
                C->Post({pipEvent(C)});
            }
            Entry *create(Channel *Owner, const QString &Id, Command Cmd, const QList<Command> &Preferences)
            {
                auto E = new Entry;
                E->setParent(this);
                E->owner_ = Owner;
                E->route_ = Id;
                E->request_ = Cmd.request_;
                entries_.append(E);
                if (hooks_.create_)
                    E->player_ = hooks_.create_(E);
                else
                {
                    E->player_ = new FakeVideoSession(E);
                    E->pattern_ = std::make_unique<TestPattern>();
                    if (qEnvironmentVariableIsSet("HC_VIDEO_TEST_BLOCK_TEARDOWN"))
                        connect(E->player_, &QObject::destroyed, [] { Sleep(10000); });
                }
                auto P = E->player_;
                connect(P, &IVideoSession::Notified, E, &IVideoSession::Notified);
                connect(P, &IVideoSession::Failed, E, &IVideoSession::Failed);
                connect(P, &IVideoSession::Ended, E, &IVideoSession::Ended);
                connect(P, &IVideoSession::ThumbnailReady, E, &IVideoSession::ThumbnailReady);
                connect(P, &IVideoSession::SceneReady, E, &IVideoSession::SceneReady);
                connect(P, &IVideoSession::FileReleased, E, &IVideoSession::FileReleased);
                connect(P, &IVideoSession::InfoChanged, E, [E](const MediaInfo &M) {
                    if (E->opening_ || E->closing_)
                        return;
                    if (M.durationMs_ > 0)
                        E->durationMs_ = M.durationMs_;
                    E->publishInfo(M);
                    E->send({{"op", "info"}, {"data", ToJson(M)}});
                });
                connect(P, &IVideoSession::SnapshotChanged, E, [this, E](PlaybackSnapshot S) {
                    if (E->closing_)
                        return;
                    if (E->opening_)
                    {
                        if (S.state_ != State::Opening || !E->submitted_)
                            return;
                        if (std::exchange(E->submitted_, 0) != E->openGeneration_)
                        {
                            E->dispatchOpen();
                            return;
                        }
                        E->opening_ = false;
                        E->retired();
                        for (const auto &Next : std::exchange(E->pending_, {}))
                            E->forward(Next);
                    }
                    if (S.state_ == State::Opening)
                        E->failure_.reset();
                    if (E->holdFrame(S.state_))
                        return;
                    if (S.state_ == State::Failed && E->CurrentSurface())
                    {
                        E->publishSurface({});
                        E->send({{"op", "surface"}});
                    }
                    if (S.state_ == State::Idle && E == pip_)
                        save(E);
                    bool Started = S.state_ == State::Playing && E->Snapshot().state_ != State::Playing &&
                                   E->Snapshot().state_ != State::Buffering;
                    S.playSequence_ = Started ? ++sequence_ : E->Snapshot().playSequence_;
                    E->publishSnapshot(S);
                    activity();
                    E->send({{"op", "state"}, {"data", ToJson(S)}});
                    if (E->awaitingDraw_ && E->pendingSurface_)
                    {
                        E->awaitingDraw_ = false;
                        E->publishSurface(std::exchange(E->pendingSurface_, {}));
                        E->send({{"op", "surface"}}, {}, E->CurrentSurface());
                    }
                    if (Started)
                        broadcast(lastEvent(true));
                    if (S.state_ == State::Paused || S.state_ == State::Ended)
                        save(E);
                });
                connect(P, &IVideoSession::PositionChanged, E, [E](qint64 Pos, qint64 Buffer) {
                    if (E->opening_ || E->closing_ || E->resumePending_ || E->awaitingDraw_)
                        return;
                    E->publishPosition(Pos, Buffer);
                    E->draw();
                    E->send({{"op", "position"}, {"pos", Pos}, {"buffer", Buffer}});
                });
                connect(P, &IVideoSession::SurfaceChanged, E, [E](Surface H) {
                    // The real engine clears its published handle before Opening,
                    // but Resize returns the same swap chain for the next file.
                    if (E->closing_ || E->opening_ || (H == E->CurrentSurface() && !E->pattern_))
                        return;
                    if (E->resumePending_)
                        return;
                    if (E->awaitingDraw_)
                    {
                        E->pendingSurface_ = H;
                        if (H && E->pattern_ && qEnvironmentVariableIsSet("HC_VIDEO_TEST_MINIMIZE"))
                        {
                            const auto Restore = E->viewport_;
                            E->SetViewport({});
                            QTimer::singleShot(50, E, [E, Restore] { E->Submit(Restore); });
                        }
                        return;
                    }
                    E->publishSurface(H);
                    E->send({{"op", "surface"}}, {}, H);
                });
                connect(P, &IVideoSession::Notified, E, [E](const Notice &N) {
                    if (!E->opening_ && !E->closing_)
                        E->send({{"op", "notice"}, {"data", ToJson(N)}});
                });
                connect(P, &IVideoSession::Failed, E, [E](const Failure &F) {
                    if (E->opening_ || E->closing_)
                        return;
                    E->failure_ = F;
                    E->send({{"op", "failure"}, {"data", ToJson(F)}});
                });
                connect(P, &IVideoSession::Ended, E, [this, E] {
                    if (E->opening_ || E->closing_)
                        return;
                    E->send({{"op", "ended"}});
                    if (E == pip_ && E->player_->Snapshot().endAction_ == EndAction::Next)
                        request(1);
                });
                connect(P, &IVideoSession::ThumbnailReady, E, [E](qint64 Token, qint64 Pos, const QImage &I) {
                    if (!E->opening_ && !E->closing_)
                        E->send({{"op", "thumb"}, {"token", Token}, {"pos", Pos}}, I);
                });
                connect(P, &IVideoSession::SceneReady, E, [E](qint64 Token, const QImage &I) {
                    if (!E->opening_ && !E->closing_)
                        E->send({{"op", "scene"}, {"token", Token}}, I);
                });
                connect(P, &IVideoSession::FileReleased, E, [this, E] { finish(E); });
                // Prime audio settings before Open, including the very first output sample.
                for (const auto &Preference : Preferences)
                    P->Submit(Preference);
                begin(E, Cmd);
                return E;
            }
            static void resolveKey(QFutureWatcher<QString> *Watcher, const QString &Path)
            {
                QPromise<QString> Promise;
                Watcher->setFuture(Promise.future());
                QThreadPool::globalInstance()->start([Promise = std::move(Promise), Path]() mutable {
                    Promise.start();
                    Promise.addResult(ResumeStore::FileKey(Path));
                    Promise.finish();
                });
            }
            void begin(Entry *E, Command Cmd)
            {
                E->opening_ = true;
                E->failure_.reset();
                const bool Restore = E->resumePending_ || E->awaitingDraw_;
                E->resumePending_ = E->awaitingDraw_ = false;
                E->resumeResolved_ = false;
                E->resumeControl_.reset();
                E->pendingSurface_.reset();
                E->resumeDeadline_ = QDeadlineTimer(QDeadlineTimer::Forever);
                E->place_ = Cmd.request_.purpose_ == Purpose::Viewer ? Place::Viewer : Place::Panel;
                const auto Generation = ++E->openGeneration_;
                if ((Cmd.request_.purpose_ == Purpose::Viewer || E == pip_) && Cmd.request_.resume_ &&
                    !Cmd.request_.temporary_)
                {
                    // Submit Open now: it cancels the old engine job, closes the
                    // old file and keeps the D3D device. Decode the first frame
                    // while the key lookup runs, holding playback until resolved.
                    if (Cmd.request_.startMs_ < 0)
                    {
                        E->resumePending_ = true;
                        if (Cmd.request_.start_ != Start::Still)
                        {
                            E->resumeControl_ = Action::Play;
                            if (Cmd.request_.start_ == Start::MutedPlay)
                                E->player_->SetMuted(true);
                            Cmd.request_.start_ = Start::Still;
                            Cmd.request_.startMs_ = 0;
                        }
                        // Suspend presentation before Open, including an existing
                        // swap chain. Keep the requested viewport for the selected frame.
                        if (E->CurrentSurface())
                            E->publishSurface({});
                        E->player_->SetViewport({});
                    }
                    auto Watcher = new QFutureWatcher<QString>(E);
                    connect(Watcher, &QFutureWatcher<QString>::finished, E, [this, E, Watcher, Generation] {
                        Watcher->deleteLater();
                        if (E->closing_ || Generation != E->openGeneration_)
                            return;
                        // After the deadline the key is still useful for saving,
                        // but must no longer cause a seek or start playback.
                        E->fileKey_ = Watcher->result();
                        E->finishResume(E->resumeDeadline_.hasExpired() ? -1 : resume_.Lookup(E->fileKey_));
                    });
                    const int Delay = E->pattern_ ? qEnvironmentVariableIntValue("HC_VIDEO_TEST_KEY_MS") : 0;
                    if (Delay > 0)
                        QTimer::singleShot(Delay, Qt::PreciseTimer, Watcher,
                                           [Watcher, Path = Cmd.request_.path_] { resolveKey(Watcher, Path); });
                    else
                        resolveKey(Watcher, Cmd.request_.path_);
                }
                if (Restore && !E->resumePending_)
                    E->pending_.append(E->viewport_);
                E->nextOpen_ = Cmd;
                E->dispatchOpen();
            }

            void release(Channel *C, const QJsonObject &J)
            {
                const auto Paths = J["paths"].toArray();
                const auto Token = J["token"].toInteger();
                if (Paths.size() > 2048)
                {
                    return reject(C, J, "release-count");
                }
                QSet<Entry *> Matches, Previous;
                for (auto V : Paths)
                {
                    if (!IsMediaPath(V.toString()))
                    {
                        return reject(C, J, "release-path");
                    }
                    auto Target = normalized(V.toString());
                    for (auto E : entries_)
                    {
                        auto MatchesPath = [&](const QString &Name) {
                            auto File = normalized(Name);
                            return File == Target || File.startsWith(Target + (Target.endsWith('/') ? "" : "/"));
                        };
                        if (MatchesPath(E->request_.path_) ||
                            std::any_of(E->requestedSubtitles_.cbegin(), E->requestedSubtitles_.cend(), MatchesPath))
                            Matches.insert(E);
                        if (std::any_of(E->previousPaths_.cbegin(), E->previousPaths_.cend(), MatchesPath))
                            Previous.insert(E);
                        if (E->opening_)
                            continue;
                        for (const auto &T : E->player_->Info().subtitles_)
                            if (!T.path_.isEmpty() && MatchesPath(T.path_))
                                Matches.insert(E);
                    }
                }
                Previous.subtract(Matches);
                auto Left = std::make_shared<int>(int(Matches.size() + Previous.size()) + 1);
                auto Done = [Peer = QPointer<Channel>(C), Left, Token] {
                    if (--*Left == 0 && Peer)
                        Peer->Post({{{"op", "targets"}, {"token", Token}}});
                };
                for (auto E : Previous)
                    E->previousReleased_.append(Done);
                for (auto E : Matches)
                {
                    E->released_.append(Done);
                    close(E, true);
                }
                Done();
            }
            void reject(Channel *C, const QJsonObject &J, const char *Reason)
            {
                WarnChannel(true, Reason, J);
                clients_[C].rejected_ = true;
                C->Stop();
            }
            void receive(Channel *C, VideoHostAccess Access, const QJsonObject &J)
            {
                if (!clients_.contains(C) || clients_[C].rejected_)
                    return;
                auto &Peer = clients_[C];
                auto Op = J["op"].toString(), Id = J["id"].toString();
                if (Op == "shutdown" && Access.shutdown_ && J.size() == 1)
                {
                    QCoreApplication::quit();
                    return;
                }
                if (Op == "policy")
                {
                    auto Value = J["role"].toInt(-1);
                    if (J.size() != 3 || !J["keep"].isBool() || Value < 0 || Value > int(ClientRole::Standalone))
                        return reject(C, J, "policy-shape");
                    auto Kind = ClientRole(Value);
                    if (!Access.Allows(Kind) || (Peer.role_ && *Peer.role_ != Kind))
                        return reject(C, J, "policy-access");
                    bool Joined = !Peer.role_;
                    Peer.role_ = Kind;
                    Peer.keep_ = J["keep"].toBool();
                    if (Kind == ClientRole::Main)
                    {
                        lastKeep_ = Peer.keep_;
                        if (Joined && pip_ && !pip_->owner_)
                        {
                            pip_->owner_ = C;
                            pipChanged();
                        }
                    }
                    return;
                }
                if (!Peer.role_)
                    return reject(C, J, "policy-missing");
                if (Op == "stepLast")
                {
                    const int Step = J["step"].toInt();
                    if (J.size() != 2 || (Step != -1 && Step != 1))
                        return reject(C, J, "step-direction");
                    if (auto E = last())
                    {
                        if (E == pip_)
                            request(Step);
                        else
                            E->send({{"op", "stepSession"}, {"step", Step}});
                    }
                    return;
                }
                if (Op == "ping")
                {
                    if (J.size() != 2 || J["token"].toInteger() <= 0)
                        return reject(C, J, "ping-token");
                    if (!hooks_.create_ && qEnvironmentVariableIsSet("HC_VIDEO_TEST_BLOCK_GUI"))
                        Sleep(6200);
                    C->Post({{{"op", "pong"}, {"token", J["token"]}}});
                    return;
                }
                if (Op == "settings")
                {
                    if (J.size() != 2 || !ValidPipSettings(J["data"]))
                        return reject(C, J, "settings-invalid");
                    settings_ = J["data"].toObject();
                    if (pip_)
                        updateWindow();
                    return;
                }
                if (Op == "release")
                {
                    if (J.size() != 3 || !J["paths"].isArray() || J["token"].toInteger(-1) < 0)
                        return reject(C, J, "release-shape");
                    release(C, J);
                    return;
                }
                if (Op == "replace")
                {
                    OpenRequest Request;
                    const bool ValidKey = Id.size() == 36 && !QUuid(Id).isNull();
                    if (J.size() != 3 || !ValidKey || !FromJson(J["data"].toObject(), Request) || !pip_ ||
                        pip_->closing_ || pip_->owner_ != C || pip_->key_ != Id)
                    {
                        C->Post({{{"op", "replaceRejected"}, {"id", ValidKey ? Id : QString{}}}});
                        return;
                    }
                    replace(Request);
                    return;
                }
                if (Op != "cmd" && Op != "control" && Op != "send" && Op != "take" && Op != "drop" &&
                    Op != "refreshSurface")
                    return reject(C, J, "unknown-operation");
                const bool WithPrefs = Op == "cmd" && J.contains("preferences");
                const bool ControlPip = Op == "control" && J.contains("id");
                if (J.size() != (WithPrefs ? 5 : Op == "take" ? 4 : (Op == "cmd" || ControlPip) ? 3 : 2))
                    return reject(C, J, "command-shape");
                Command Cmd;
                if ((Op == "cmd" || Op == "control") && !FromJson(J["data"].toObject(), Cmd))
                {
                    return reject(C, J, "command-invalid");
                }
                QList<Command> Preferences;
                if (WithPrefs)
                {
                    const auto Values = J["preferences"].toArray();
                    if (Cmd.action_ != Action::Open || !J["preferences"].isArray() || Values.size() > 6 ||
                        J["generation"].toInteger() <= 0)
                        return reject(C, J, "preferences-shape");
                    QSet<Action> Seen;
                    for (const auto &Value : Values)
                    {
                        Command Pref;
                        if (!FromJson(Value.toObject(), Pref) || !IsSessionPreference(Pref.action_) ||
                            Seen.contains(Pref.action_))
                            return reject(C, J, "preference-invalid");
                        Seen.insert(Pref.action_);
                        Preferences.append(Pref);
                    }
                }
                if (Op == "control")
                {
                    if (ControlPip && (!pip_ || pip_->closing_ || pip_->owner_ != C || pip_->key_ != Id))
                        return;
                    if (auto E = ControlPip ? pip_ : last(); E && IsPlaybackControl(Cmd.action_))
                        E->Submit(Cmd);
                    return;
                }
                if (QUuid(Id).isNull() || Id.size() != 36)
                {
                    return reject(C, J, "session-id");
                }
                Entry *E = nullptr;
                for (auto Item : entries_)
                    if (!Item->closing_ && Item->owner_ == C && Item->route_ == Id)
                        E = Item;
                if (Op == "take")
                {
                    auto Destination = J["place"].toInt(-1);
                    if (Destination < 0 || Destination >= int(Place::Pip))
                        return reject(C, J, "take-place");
                    const auto Expected = J["expected"].toString();
                    if (!J["expected"].isString() ||
                        (!Expected.isEmpty() && (Expected.size() != 36 || QUuid(Expected).isNull())))
                        return reject(C, J, "take-key");
                    if (E || !pip_ || (!Expected.isEmpty() && pip_->key_ != Expected))
                    {
                        C->Post({pipEvent(C)});
                        C->Post({{{"op", "unavailable"}, {"id", Id}}});
                        return;
                    }
                    E = std::exchange(pip_, nullptr);
                    pipChanged();
                    E->owner_ = C;
                    E->pipOrigin_.clear();
                    E->route_ = Id;
                    E->routeGeneration_ = 0;
                    if (!E->opening_)
                        E->send({{"op", "info"}, {"data", ToJson(E->player_->Info())}});
                    E->send({{"op", "surface"}}, {}, E->CurrentSurface());
                    Command Move{Action::SetPlace};
                    Move.place_ = Place(Destination);
                    // A failed engine has no picture and ignores SetPlace.
                    // Transfer the state even if it never emits another signal.
                    auto StateNow = E->opening_ ? PlaybackSnapshot{} : E->Snapshot();
                    if (E->opening_)
                        StateNow.state_ = State::Opening;
                    StateNow.place_ = Move.place_;
                    E->send({{"op", "state"}, {"data", ToJson(StateNow)}});
                    if (StateNow.state_ == State::Failed && E->failure_)
                        E->send({{"op", "failure"}, {"data", ToJson(*E->failure_)}});
                    // Deliver the initial state before reporting success so a
                    // receiver may immediately inspect the transferred session.
                    E->send({{"op", "taken"}, {"data", ToJson(E->request_)}});
                    E->Submit(Move);
                    return;
                }
                if (Op == "cmd" && Cmd.action_ == Action::Open)
                {
                    if (E)
                        replace(E, Cmd.request_);
                    else
                    {
                        if (entries_.size() >= 64)
                            return reject(C, J, "session-limit");
                        E = create(C, Id, Cmd, Preferences);
                    }
                    E->routeGeneration_ = J["generation"].toInteger();
                    return;
                }
                if (!E)
                    return;
                if (Op == "refreshSurface")
                {
                    if (E->opening_)
                        E->publishSurface({});
                    else if (!E->closing_ && !E->resumePending_ && !E->awaitingDraw_)
                        E->send({{"op", "surface"}}, {}, E->CurrentSurface());
                    return;
                }
                if (Op == "send")
                {
                    if (pip_)
                        close(pip_);
                    E->send({{"op", "away"}});
                    E->pipOrigin_ = std::exchange(E->route_, {});
                    pip_ = E;
                    preparePipResume(E);
                    Command Move{Action::SetPlace};
                    Move.place_ = Place::Pip;
                    E->Submit(Move);
                    newPipKey();
                    return;
                }
                if (Op == "drop" || Cmd.action_ == Action::Close || Cmd.action_ == Action::ReleaseFile)
                {
                    close(E);
                    return;
                }
                if (Op != "cmd" || (Cmd.action_ == Action::SetPlace && Cmd.place_ == Place::Pip))
                    return reject(C, J, "session-command");
                E->Submit(Cmd);
            }
        };
    } // namespace
    int RunVideoHost(const QString &Config, HostHooks Hooks)
    {
        auto S = remote::Scope::Current(Config, remote::PipeEndpoint::Video);
        if (!S || S->role_ != "broker" || !S->Ready())
            return 2;
        Host Server(*S, std::move(Hooks));
        return Server.Run();
    }
    bool StopVideoHostForUpdate(const QString &Config)
    {
        auto S = remote::Scope::Current(Config, remote::PipeEndpoint::Video);
        if (!S || S->role_ != "hc")
            return false;
        bool Absent = false;
        auto P = remote::Connect(*S, QDeadlineTimer(5000), {}, &Absent);
        if (!P)
            return Absent;
        return WritePacket(*P, {{{"op", "shutdown"}}}, 1) &&
               WaitForSingleObject(P->process_.value_, 5000) == WAIT_OBJECT_0;
    }
} // namespace hc::video
