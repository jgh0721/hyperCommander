#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QByteArray>
#include <QMap>
#include <QSize>
#include <QStringList>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>

namespace hc::conpty
{
using Clock = std::chrono::steady_clock;
struct Chunk
{
    quint64 offset;
    QByteArray bytes;
};

// Single owner or externally locked. All offsets denote the next byte, never the last byte.
class OutputWindow final
{
public:
    static constexpr qsizetype Capacity = 8 << 20;
    static constexpr auto Lifetime = std::chrono::minutes(10);
    qsizetype Available() const { return Capacity - qsizetype(end_ - ack_); }
    bool Append(QByteArrayView Bytes);
    Chunk Take(qsizetype Limit);
    bool Ack(quint64 Next);
    void Detach(Clock::time_point Now);
    bool Attach(quint64 Applied, Clock::time_point Now);
    bool Expired(Clock::time_point Now) const;
    std::optional<Clock::time_point> Deadline() const
    {
        if (!since_) return {};
        return *since_ + Lifetime;
    }
    bool Connected() const { return !since_; }

private:
    QByteArray ring_;
    quint64 ack_ = 0, sent_ = 0, end_ = 0;
    std::optional<Clock::time_point> since_;
};

// The trusted local executor creates this table. The wire carries only the lookup key.
struct Command
{
    QString executable;
    QStringList arguments;
    QMap<QString, QString> environment;
    // A tool instead of a shell: a pipe carries its output, nobody types and there is no screen.
    bool plain = false;
};
using Commands = QMap<QString, Command>;
Commands Builtins();

class Session final
{
public:
    using Now = std::function<Clock::time_point()>;
    explicit Session(Commands Allowed, Now Time = Clock::now);
    ~Session();

    // Set before Start. Runs on an internal thread after new output or the end, and must not block.
    void Notify(std::function<void()> Changed);

    // Start and Close are serialized on the executor, outside the UI thread. One shell per Session.
    bool Start(const QString& Id, const QString& Folder, QSize Grid);
    bool Send(QByteArray Bytes);
    bool Resize(QSize Grid);
    Chunk Take(qsizetype Limit = 65536);
    bool Ack(quint64 Applied);
    void Detach();
    bool Attach(quint64 Applied);
    void Stop();
    void Close();
    bool Finished() const;
    // Nobody attached again in time.
    bool Expired() const;
    std::optional<quint32> ExitCode() const;
    static bool OrdinaryUser();

private:
    struct State;
    std::unique_ptr<State> state_;
};
}
