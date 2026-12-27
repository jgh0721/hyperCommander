#pragma once
#include "contract/videoSession.hpp"
#include <functional>
namespace hc::video
{
    enum class ClientRole;
    // Derived from the authenticated pipe peer, never from the client's policy packet.
    struct VideoHostAccess
    {
        bool main_ = false, child_ = false, standalone_ = false, shutdown_ = false;
        bool Allows(ClientRole Role) const;
    };
    VideoHostAccess VideoAccessForRole(const QString &Role, bool Pattern);

    // GUI thread only. A null session means detach. The window borrows the
    // session. An update for the same session keeps the existing window alive.
    struct PipContext
    {
        IVideoSession *session_ = nullptr;
        bool ownerAlive_ = false;
        OpenRequest request_;
        QJsonObject settings_;
        std::function<void()> return_, viewer_;
        std::function<void(int)> step_;
    };
    // The factory returns a fresh session, parented to Owner.
    struct HostHooks
    {
        std::function<IVideoSession *(QObject *Owner)> create_;
        std::function<void(PipContext)> pip_;
        std::function<void(OpenRequest Request, qint64 PositionMs, QString PipKey)> viewer_;
    };
    // Blocking directory scan. Call only from a worker. No wrap at either end.
    QString AdjacentVideo(const QString &Path, int Step, const QJsonObject &Settings);
    int RunVideoHost(const QString &Config, HostHooks Hooks = {});
    // Existing-only, waits for actual process exit. Use alongside StopBrokerForUpdate.
    bool StopVideoHostForUpdate(const QString &Config);
} // namespace hc::video
