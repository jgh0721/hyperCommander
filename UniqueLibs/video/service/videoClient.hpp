#pragma once
#include "contract/videoSession.hpp"
#include <QPointer>
#include <optional>
#include <QHash>
#include <QTimer>

namespace hc::video
{
    using PipKey = QString;
    enum class ClientRole
    {
        Main,
        Child,
        Standalone
    };
    class Channel;
    class RemoteSession;
    struct ReadyWatch;
    struct Packet;

    // One per client process, GUI thread. Sessions live under the client unless
    // reparented and must never outlive it. Destroying a proxy leaves PIP alone.
    // TakePip returns an empty proxy immediately, populated when ownership changes.
    // LastPlayedId identifies a session across clients in this host process.
    // SetKeepPipOnExit applies while connected, including abnormal process exit.
    class VideoClient final : public QObject
    {
        Q_OBJECT
      public:
        explicit VideoClient(QString Config, QObject *Parent = nullptr);
        ~VideoClient() override;
        IVideoSession *CreateSession();
        void SendToPip(IVideoSession *Session);
        // Empty Expected accepts the current PIP. The session reports one asynchronous result.
        IVideoSession *TakePip(Place Destination, PipKey Expected = {});
        // Register before opening sessions. Only Open can launch the host.
        // Main also watches for viewer startup requests and existing hosts.
        // The role is fixed until disconnect. Only Main controls the exit policy.
        void SetRole(ClientRole Role);
        void SetKeepPipOnExit(bool Keep);
        bool SetPipSettings(QJsonObject Settings);
        // A replacement must still refer to our PIP when it reaches the host.
        void OpenInPip(OpenRequest Request, PipKey Expected = {});
        // True means queued for this key. The host rechecks ownership on arrival.
        bool ControlPip(const Command &C);
        bool OwnsPip() const { return pipRequest_.has_value(); }
        const std::optional<OpenRequest> &PipRequest() const { return pipRequest_; }
        void ReleaseIfTarget(const QStringList &Paths, qint64 Token = 0);
        QString PipId() const { return pip_; }
        QString LastPlayedId() const { return last_; }
        qint64 LastSequence() const { return sequence_; }
        qint64 HostPid() const { return pid_; }
        bool HostConnected() const { return pid_ != 0; }
        void ControlLast(const Command &C);
        void StepLast(int Step);
      signals:
        void PlaybackStarted(QString Id, qint64 Sequence);
        void LastChanged(QString Id, qint64 Sequence);
        void PipChanged(QString Id, bool Released = false);
        void PipReplaceRejected(QString Id);
        void PipReturnRequested(hc::video::OpenRequest Request);
        void PipStepRequested(int Step, hc::video::OpenRequest Request);
        void TargetsReleased(qint64 Token);
        void StepRequested(hc::video::IVideoSession *Session, int Step);
        void HostConnectedChanged(bool Connected);
        void HostLost();

      private:
        friend class RemoteSession;
        void post(QJsonObject Json);
        bool connectHost(bool Launch = false);
        void absent();
        void policy();
        void receive(const Packet &Data);
        void lost();
        void monitor(bool Playing);
        void probe();
        QTimer heartbeat_;
        quint64 lastTick_ = 0, lastAwake_ = 0;
        qint64 ping_ = 0;
        bool waiting_ = false;
        QString config_, last_, pip_;
        qint64 sequence_ = 0, pid_ = 0;
        ClientRole role_ = ClientRole::Main;
        std::optional<QJsonObject> settings_;
        bool keep_ = false;
        std::optional<OpenRequest> pipRequest_;
        std::unique_ptr<ReadyWatch> ready_;
        bool launchPending_ = false;
        QList<qint64> pendingReleases_;
        Channel *channel_ = nullptr;
        QHash<QString, RemoteSession *> sessions_;
    };
} // namespace hc::video
