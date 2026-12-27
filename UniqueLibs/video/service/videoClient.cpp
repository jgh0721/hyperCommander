#include "stdafx.h"
#include "videoClient.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "videoWire.hpp"
#include "commonLibs/remote/ipc/identity.hpp"
#include <QCoreApplication>
#include <QWinEventNotifier>
#ifdef DECLARE_CMNLIBSV2_NAMESPACE
DECLARE_CMNLIBSV2_NAMESPACE
#endif

namespace hc::video
{

    struct ReadyWatch
    {
        remote::Handle event_, request_;
        QWinEventNotifier notifier_, start_;

        explicit ReadyWatch(const remote::Scope &Scope)
        {
            // Same protected current-user DACL as the pipe and launch mutex.
            const auto Sid = ipc::Identity(GetCurrentProcess()).split(':').first();
            if (Sid.isEmpty())
                return;
            const auto Dacl = QString("D:P(A;;GA;;;%1)").arg(QString::fromLatin1(Sid)).toStdWString();
            SECURITY_ATTRIBUTES Attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE};
            if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Dacl.c_str(), SDDL_REVISION_1,
                                                                      &Attributes.lpSecurityDescriptor, nullptr))
                return;
            event_ = remote::Handle(
                CreateEventW(&Attributes, FALSE, FALSE, VideoReadyEventName(Scope).toStdWString().c_str()));
            request_ = remote::Handle(
                CreateEventW(&Attributes, FALSE, FALSE, VideoStartRequestName(Scope).toStdWString().c_str()));
            LocalFree(Attributes.lpSecurityDescriptor);
            if (request_)
            {
                start_.setHandle(request_.value_);
                start_.setEnabled(true);
            }
            if (event_)
            {
                notifier_.setHandle(event_.value_);
                notifier_.setEnabled(true);
            }
        }
    };

    class RemoteSession final : public IVideoSession
    {
      public:
        explicit RemoteSession(VideoClient *Owner) : IVideoSession(Owner), owner_(Owner)
        {
            owner_->sessions_.insert(id_, this);
        }
        ~RemoteSession() override
        {
            owner_->sessions_.remove(id_);
            if (owner_->channel_ && active_)
                owner_->post({{"op", "drop"}, {"id", id_}});
        }
        void Submit(const Command &Input) override
        {
            auto C = Input;
            if (released_ && (C.action_ == Action::Play || C.action_ == Action::Toggle))
            {
                C.action_ = Action::Open;
                C.request_ = request_;
                C.request_.purpose_ = Purpose::Viewer;
                C.request_.start_ = Start::Play;
            }
            if (C.action_ == Action::Retry && crashed_)
            {
                C.action_ = Action::Open;
                C.request_ = request_;
                C.request_.startMs_ = Snapshot().positionMs_;
                if (crashes_ >= 2)
                    C.request_.hardware_ = false;
            }
            else if (C.action_ == Action::Retry && active_ && awaitingFirstFrame_ && Snapshot().state_ == State::Failed)
            {
                // A failed Open has no playback position. Let the host resolve
                // resume/poster again or honor the viewer's explicit start.
                C.action_ = Action::Open;
                C.request_ = request_;
            }
            else if (C.action_ == Action::Open)
                crashes_ = 0;
            Command Valid;
            if (!FromJson(ToJson(C), Valid))
            {
                if (C.action_ == Action::Open)
                {
                    if (active_)
                        Close();
                    emit Failed({FailureKind::Unreadable, C.request_.path_});
                }
                return;
            }
            if (IsSessionPreference(C.action_))
                preferences_[C.action_] = C;
            if (C.action_ == Action::Close || C.action_ == Action::ReleaseFile)
                released_ = viewer_ = false;
            if (C.action_ == Action::Open)
            {
                released_ = false;
                viewer_ = C.request_.purpose_ == Purpose::Viewer;
                // Keep the engine route across Open. Only file-specific replies
                // change generation. The swap chain belongs to the session.
                if (!active_)
                {
                    owner_->sessions_.remove(id_);
                    id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
                    owner_->sessions_.insert(id_, this);
                    publishSurface({});
                }
                // The previous visual must be gone while the host determines
                // the initial position, even before the new Open reaches it.
                detachOnOpen_ = C.request_.purpose_ == Purpose::Viewer && C.request_.resume_ &&
                                !C.request_.temporary_ && C.request_.startMs_ < 0;
                if (detachOnOpen_ && CurrentSurface())
                    publishSurface({});
                taking_ = false;
                ++generation_;
                active_ = true;
                crashed_ = false;
                awaitingFirstFrame_ = true;
                request_ = C.request_;
                publishInfo({});
                PlaybackSnapshot S;
                S.volume_ = Snapshot().volume_;
                S.rate_ = Snapshot().rate_;
                S.muted_ = Snapshot().muted_;
                S.endAction_ = Snapshot().endAction_;
                S.audioDevice_ = Snapshot().audioDevice_;
                S.state_ = State::Opening;
                S.positionMs_ = qMax<qint64>(0, request_.startMs_);
                publishSnapshot(S);
            }
            else if (C.action_ == Action::SetViewport)
                viewport_ = C;
            if (!active_)
                return;
            auto Send = [this](const Command &Cmd) {
                owner_->post({{"op", "cmd"}, {"id", id_}, {"data", ToJson(Cmd)}});
            };
            if (C.action_ == Action::Open)
            {
                owner_->connectHost(true);
                QJsonArray Preferences;
                for (const auto &Setting : std::as_const(preferences_))
                    Preferences.append(ToJson(Setting));
                owner_->post({{"op", "cmd"},
                              {"id", id_},
                              {"data", ToJson(C)},
                              {"preferences", Preferences},
                              {"generation", generation_}});
                if (viewport_)
                    Send(*viewport_);
            }
            else
                Send(C);
            if (C.action_ == Action::Close || C.action_ == Action::ReleaseFile)
                active_ = false;
        }
        void unavailable()
        {
            if (!std::exchange(taking_, false))
                return;
            active_ = false;
            emit PipUnavailable();
        }
        void lost()
        {
            if (taking_)
                return unavailable();
            publishSurface({});
            if (!active_)
                return;
            active_ = false;
            crashed_ = true;
            ++crashes_;
            auto S = Snapshot();
            S.state_ = State::Failed;
            publishSnapshot(S);
            emit Failed({FailureKind::Crashed, QStringLiteral("hc-plugin-host-x64")});
        }
        void receive(const Packet &Data)
        {
            auto J = Data.json_;
            auto Op = J.value("op").toString();
            if (Op == "surface" && !active_)
                return;
            if (J.value("generation").toInteger() != generation_)
            {
                // Reject the obsolete handle even when Open reuses a swap chain.
                // Ask the host to publish the current one in the new generation.
                if (Op == "surface" && !detachOnOpen_ && active_)
                    owner_->post({{"op", "refreshSurface"}, {"id", id_}});
                return;
            }
            auto Body = J.value("data").toObject();
            if (Op == "stepSession")
            {
                const int Step = J.value("step").toInt();
                if (active_ && (Step == -1 || Step == 1))
                    emit owner_->StepRequested(this, Step);
            }
            else if (Op == "surface")
                publishSurface(Data.surface_);
            else if (Op == "position")
            {
                auto P = J.value("pos").toInteger(-1), B = J.value("buffer").toInteger(-1);
                if (P >= 0 && P <= MaxTimeMs && B >= 0 && B <= MaxTimeMs)
                    publishPosition(P, B);
            }
            else if (Op == "info")
            {
                MediaInfo M;
                if (FromJson(Body, M))
                    publishInfo(M);
            }
            else if (Op == "state")
            {
                PlaybackSnapshot S;
                if (FromJson(Body, S))
                {
                    if (S.state_ == State::Ready || S.state_ == State::Playing || S.state_ == State::Paused)
                        awaitingFirstFrame_ = false;
                    if (S.state_ != State::Idle && S.state_ != State::Opening)
                    {
                        // Include hotkey changes and sessions taken from a different process.
                        Command Volume{Action::SetVolume}, Mute{Action::SetMuted}, Rate{Action::SetRate},
                            End{Action::SetEndAction}, Device{Action::SetAudioDevice};
                        Volume.value_ = S.volume_;
                        Mute.enabled_ = S.muted_;
                        Rate.rate_ = S.rate_;
                        End.endAction_ = S.endAction_;
                        Device.text_ = S.audioDevice_;
                        for (const auto &Pref : {Volume, Mute, Rate, End, Device})
                            preferences_[Pref.action_] = Pref;
                    }
                    publishSnapshot(S);
                }
            }
            else if (Op == "notice")
            {
                Notice N;
                if (FromJson(Body, N))
                    emit Notified(N);
            }
            else if (Op == "failure")
            {
                Failure F;
                if (FromJson(Body, F))
                    emit Failed(F);
            }
            else if (Op == "ended")
                emit Ended();
            else if (Op == "released")
            {
                // Only the owning viewer can restart, and only on a local
                // Play/Toggle. Keep the idle session out of global controls.
                OpenRequest Last;
                released_ = viewer_ && FromJson(Body, Last);
                if (released_)
                    request_ = std::move(Last);
                active_ = false;
                publishSurface({});
                publishSnapshot({});
                emit FileReleased();
            }
            else if (Op == "thumb")
                emit ThumbnailReady(J.value("token").toInteger(), J.value("pos").toInteger(), Data.image_);
            else if (Op == "scene")
                emit SceneReady(J.value("token").toInteger(), Data.image_);
            else if (Op == "away")
            {
                active_ = false;
                publishSurface({});
                auto S = Snapshot();
                S.place_ = Place::Pip;
                publishSnapshot(S);
            }
            else if (Op == "unavailable")
                unavailable();
            else if (Op == "taken" && taking_)
            {
                if (!FromJson(Body, request_))
                    return unavailable();
                taking_ = false;
                if (viewport_)
                    Submit(*viewport_);
                emit PipTaken(request_);
            }
        }
        VideoClient *owner_;
        QString id_ = QUuid::createUuid().toString(QUuid::WithoutBraces);
        OpenRequest request_;
        std::optional<Command> viewport_;
        QMap<Action, Command> preferences_;
        qint64 generation_ = 0;
        int crashes_ = 0;
        bool viewer_ = false, released_ = false, awaitingFirstFrame_ = false;
        bool crashed_ = false, active_ = false, detachOnOpen_ = false, taking_ = false;
    };

    VideoClient::VideoClient(QString Config, QObject *Parent) : QObject(Parent), config_(std::move(Config))
    {
        heartbeat_.setTimerType(Qt::PreciseTimer);
        heartbeat_.setInterval(5000);
        connect(&heartbeat_, &QTimer::timeout, this, &VideoClient::probe);
    }
    void VideoClient::monitor(bool Playing)
    {
        if (heartbeat_.isActive() == Playing)
            return;
        waiting_ = false;
        if (!Playing)
            return heartbeat_.stop();
        heartbeat_.start();
    }
    void VideoClient::probe()
    {
        // The GUI, not the pipe reader, must answer. GetTickCount64 includes
        // sleep while unbiased interrupt time does not. Give a delayed GUI or
        // a machine coming out of sleep a fresh interval to receive its reply.
        const auto Tick = GetTickCount64();
        ULONGLONG Awake = 0;
        QueryUnbiasedInterruptTime(&Awake);
        if (waiting_ && Tick - lastTick_ < 7500 && (Awake - lastAwake_) / 10000 + 250 >= Tick - lastTick_)
        {
            BOOL Debugging = FALSE;
            remote::Handle Process(OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, DWORD(pid_)));
            if (Process)
                CheckRemoteDebuggerPresent(Process.value_, &Debugging);
            if (!IsDebuggerPresent() && !Debugging)
            {
                monitor(false);
                WarnChannel(false, "heartbeat-timeout", {{"op", "ping"}});
                channel_->Stop(); // Disconnected follows the same recovery path as a dead host.
                return;
            }
        }
        lastTick_ = Tick;
        lastAwake_ = Awake;
        waiting_ = true;
        channel_->Post({{{"op", "ping"}, {"token", ++ping_}}});
    }
    VideoClient::~VideoClient()
    {
        delete std::exchange(channel_, nullptr);
        qDeleteAll(sessions_.values());
    }
    IVideoSession *VideoClient::CreateSession()
    {
        return new RemoteSession(this);
    }
    bool VideoClient::connectHost(bool Launch)
    {
        if (channel_)
        {
            if (Launch && !HostConnected())
                launchPending_ = true;
            return true;
        }
        if (!Launch)
        {
            // One local existence check makes absent-host releases synchronous.
            // Busy or starting hosts still go through the verified worker path.
            const auto Scope = remote::Scope::Current(config_, remote::PipeEndpoint::Video);
            if (!Scope || (!WaitNamedPipeW(Scope->Pipe().toStdWString().c_str(), NMPWAIT_NOWAIT) &&
                           GetLastError() == ERROR_FILE_NOT_FOUND))
                return false;
        }
        if (ready_)
            ready_->notifier_.setEnabled(false);
        channel_ = new Channel(this);
        connect(channel_, &Channel::Connected, this, [this](qint64 Pid) {
            pid_ = Pid;
            launchPending_ = false;
            pendingReleases_.clear();
            if (ready_)
                ResetEvent(ready_->event_.value_);
            emit HostConnectedChanged(true);
        });
        connect(channel_, &Channel::Absent, this, &VideoClient::absent);
        connect(channel_, &Channel::Received, this, &VideoClient::receive);
        connect(channel_, &Channel::Disconnected, this, &VideoClient::lost);
        channel_->Connect(config_, Launch, role_ == ClientRole::Child);
        policy();
        if (settings_)
            channel_->Post({{{"op", "settings"}, {"data", *settings_}}});
        return true;
    }
    void VideoClient::absent()
    {
        // An Open may have arrived while the existing-only probe was in flight.
        // Reuse its outgoing queue so policy and commands retain their order.
        if (std::exchange(launchPending_, false))
        {
            channel_->Connect(config_, true, role_ == ClientRole::Child);
            return;
        }
        std::exchange(channel_, nullptr)->deleteLater();
        if (ready_)
            ready_->notifier_.setEnabled(true);
        for (const auto &Id : sessions_.keys())
            if (auto S = sessions_.value(Id); S && S->taking_)
                S->unavailable();
        for (auto Token : std::exchange(pendingReleases_, {}))
            emit TargetsReleased(Token);
    }
    void VideoClient::policy()
    {
        channel_->Post({{{"op", "policy"}, {"role", int(role_)}, {"keep", keep_}, {"pushSurface", true}}});
    }
    void VideoClient::post(QJsonObject Json)
    {
        if (channel_)
            channel_->Post({Json});
    }
    void VideoClient::lost()
    {
        monitor(false);
        launchPending_ = false;
        pendingReleases_.clear();
        std::exchange(channel_, nullptr)->deleteLater();
        if (ready_)
            ready_->notifier_.setEnabled(true);
        const bool Connected = std::exchange(pid_, 0) != 0;
        last_.clear();
        sequence_ = 0;
        pipRequest_.reset();
        pip_.clear();
        for (auto Id : sessions_.keys())
            if (auto S = sessions_.value(Id))
                S->lost();
        emit LastChanged({}, 0);
        emit PipChanged({});
        if (Connected)
            emit HostConnectedChanged(false);
        emit HostLost();
    }
    void VideoClient::receive(const Packet &Data)
    {
        auto J = Data.json_;
        auto Op = J.value("op").toString(), Id = J.value("id").toString();
        if (Op == "pong")
        {
            if (J["token"].toInteger() == ping_)
                waiting_ = false;
        }
        else if (Op == "activity")
            monitor(J["playing"].toBool());
        else if (Op == "last" || Op == "started")
        {
            monitor(J["playing"].toBool());
            last_ = Id;
            sequence_ = J.value("seq").toInteger();
            emit LastChanged(Id, sequence_);
            if (Op == "started")
                emit PlaybackStarted(Id, sequence_);
        }
        else if (Op == "pip")
        {
            std::optional<OpenRequest> Request;
            if (J.value("owner").toBool())
            {
                if (Id.isEmpty() || !FromJson(J.value("data").toObject(), Request.emplace()))
                {
                    WarnChannel(false, "invalid-pip-owner", J);
                    channel_->Stop();
                    return;
                }
            }
            pipRequest_ = std::move(Request);
            pip_ = Id;
            emit PipChanged(Id, J.value("released").toBool());
        }
        else if (Op == "replaceRejected")
            emit PipReplaceRejected(Id);
        else if (Op == "return" || Op == "step")
        {
            OpenRequest Request;
            auto Step = J.value("step").toInt();
            if (!FromJson(J.value("data").toObject(), Request) || (Op == "step" && Step != -1 && Step != 1))
            {
                WarnChannel(false, "invalid-navigation", J);
                channel_->Stop();
                return;
            }
            if (Op == "return")
                emit PipReturnRequested(Request);
            else
                emit PipStepRequested(Step, Request);
        }
        else if (Op == "targets")
            emit TargetsReleased(J.value("token").toInteger());
        else if (auto S = sessions_.value(Id))
            S->receive(Data);
    }
    void VideoClient::SendToPip(IVideoSession *Session)
    {
        for (auto S : std::as_const(sessions_))
            if (S == Session && S->active_)
                post({{"op", "send"}, {"id", S->id_}});
    }
    IVideoSession *VideoClient::TakePip(Place Destination, PipKey Expected)
    {
        auto S = new RemoteSession(this);
        S->taking_ = true;
        S->viewer_ = Destination == Place::Viewer;
        if ((!Expected.isEmpty() && (Expected.size() != 36 || QUuid(Expected).isNull())) || !connectHost())
        {
            QTimer::singleShot(0, S, &RemoteSession::unavailable);
            return S;
        }
        S->active_ = true;
        post({{"op", "take"}, {"id", S->id_}, {"place", int(Destination)}, {"expected", Expected}});
        return S;
    }
    void VideoClient::SetKeepPipOnExit(bool Keep)
    {
        keep_ = Keep;
        if (channel_)
            policy();
    }
    void VideoClient::SetRole(ClientRole Role)
    {
        if (channel_)
            return;
        role_ = Role;
        ready_.reset();
        if (Role == ClientRole::Main)
        {
            // Register before probing so a concurrent viewer launch cannot be missed.
            if (const auto Scope = remote::Scope::Current(config_, remote::PipeEndpoint::Video))
            {
                auto Watch = std::make_unique<ReadyWatch>(*Scope);
                if (Watch->event_)
                {
                    if (Watch->request_)
                        connect(&Watch->start_, &QWinEventNotifier::activated, this, [this] {
                            if (!QCoreApplication::closingDown())
                                connectHost(true);
                        });
                    connect(&Watch->notifier_, &QWinEventNotifier::activated, this, [this] { connectHost(); });
                    ready_ = std::move(Watch);
                }
            }
        }
        connectHost();
    }
    bool VideoClient::SetPipSettings(QJsonObject Settings)
    {
        if (!ValidPipSettings(Settings))
            return false;
        settings_ = Settings;
        if (channel_)
            post({{"op", "settings"}, {"data", Settings}});
        return true;
    }
    void VideoClient::OpenInPip(OpenRequest Request, PipKey Expected)
    {
        if (Expected.isEmpty())
            Expected = pip_;
        if (!channel_ || !OwnsPip() || Expected.isEmpty() || Expected != pip_)
        {
            QTimer::singleShot(0, this, [this, Expected] { emit PipReplaceRejected(Expected); });
            return;
        }
        post({{"op", "replace"}, {"id", Expected}, {"data", ToJson(Request)}});
    }
    bool VideoClient::ControlPip(const Command &C)
    {
        if (!channel_ || !OwnsPip() || pip_.isEmpty() || !IsPlaybackControl(C.action_))
            return false;
        Command Valid;
        const auto Data = ToJson(C);
        if (!FromJson(Data, Valid))
            return false;
        post({{"op", "control"}, {"id", pip_}, {"data", Data}});
        return true;
    }
    void VideoClient::ReleaseIfTarget(const QStringList &Paths, qint64 Token)
    {
        if (!connectHost())
        {
            emit TargetsReleased(Token);
            return;
        }
        if (!HostConnected())
            pendingReleases_.append(Token);
        post({{"op", "release"}, {"paths", QJsonArray::fromStringList(Paths)}, {"token", Token}});
    }
    void VideoClient::StepLast(int Step)
    {
        if ((Step == -1 || Step == 1) && connectHost())
            post({{"op", "stepLast"}, {"step", Step}});
    }
    void VideoClient::ControlLast(const Command &C)
    {
        if (connectHost())
            post({{"op", "control"}, {"data", ToJson(C)}});
    }
} // namespace hc::video
