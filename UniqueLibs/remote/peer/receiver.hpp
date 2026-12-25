#pragma once

/// 공통 라이브러리
#include "commonLibs/remote/pair/pair.hpp"
#include "commonLibs/remote/client/client.hpp"
#include <thread>

namespace hc::remote::peer
{
struct Principal
{
    QByteArray peer_, key_, session_;
    qint64 generation_ = 0;
    bool address_ = false;
};

struct Options
{
    bool enabled_ = false, internet_ = false;
    QString bind_;
    quint16 port_ = 42022;
    QByteArray hostPrivate_;
    QStringList features_{"session", "update.notice"};
    pair::Registry* registry_ = nullptr;
    pair::Receiver* pairing_ = nullptr;
    // Callbacks run on workers, in order within each request. Publish is
    // borrowed for the call and waits for space in the bounded IPC queue.
    using Publish = std::function<bool(QCborMap)>;
    // A deferred operation owns copies of Publish and Finish until it posts
    // one final reply or the connection closes. No worker waits for it.
    using Finish = std::function<bool(Frame)>;
    std::function<bool(const Principal&, const Frame&, std::stop_token, Publish, Finish)> defer_;
    std::function<QString(const Principal&, const Request&)> drive_;
    std::function<Frame(const Principal&, const QString&, const Frame&, std::stop_token, const Publish&)> execute_;
    std::function<Frame(const Principal&, const QString&, const Frame&)> request_;
    // Return nullopt when no output is ready. The arguments after the channel
    // are request, stream, absolute offset and currently available bytes.
    std::function<std::optional<Frame>(const Principal&, const QString&, quint64, quint64, quint64, quint32)> next_;
    std::function<bool(const QByteArray&, const QByteArray&)> notificationKey_;
    std::function<bool(const Principal&, const QString&, quint16, qint64)> address_;
    std::function<void(quint16, quint32)> ready_;
    std::function<void()> failed_;
    // Drop service buffers after a stream stops without an End frame.
    std::function<void(const Principal&, const QString&, quint64)> aborted_;
    std::function<void(const Principal&)> closed_;
    std::function<void(const Principal&, const QString&, bool)> connected_;
    // Authenticated public listener for the address notification, zero if disabled.
    std::function<void(const Principal&, const QString&, quint16)> returnPort_;
    ~Options() { if (hostPrivate_.isDetached()) Frame::Wipe(hostPrivate_); }
};

class Receiver final
{
public:
    explicit Receiver(Options Config);
    Receiver(const Receiver&) = delete;
    ~Receiver();
    void Drain(QByteArray Update);
    void Notify();
    void Disconnect(const QByteArray& Peer);
    void Stop();
private:
    struct State;
    std::unique_ptr<State> state_;
    std::jthread thread_;
};
}
