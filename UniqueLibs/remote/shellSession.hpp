#pragma once

/// 공통 라이브러리
#include "commonLibs/remote/client/client.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QDeadlineTimer>
#include <QObject>
#include <QSize>
#include <functional>
#include <optional>

namespace hc::remote
{
// One terminal on an SSH server or another PC. GUI thread only, never blocks.
class ShellSession final : public QObject
{
    Q_OBJECT
public:
    ShellSession(std::shared_ptr<Client> Connection, QString Id, QObject* Parent = nullptr);
    ~ShellSession() override;

    // Folder and Kind apply to another PC only. The ticket is for ui::Watch when the
    // connection may still have to ask for a password.
    Ticket Open(QSize Grid, QString Folder = {}, QString Kind = "powershell");
    // Sphinx of the HyperEditor on another PC. The output is plain UTF-8 text without a screen.
    Ticket Build(QString Project, QString Builder, QString Output);
    void Send(QByteArray Bytes);
    void Resize(QSize Grid);
    // Bytes that the screen has processed since the last call. Output stops without it.
    void Applied(qint64 Count);
    // Ends the shell without a signal.
    void Close();
    // Empty for an SSH server, which starts the login shell of the account.
    QString Shell() const { return shell_; }

signals:
    void Opened();
    void Output(QByteArray Bytes);
    void Ended(bool Lost, std::optional<int> ExitCode);
    void Failed(QString Code);

private:
    enum class State { Idle, Opening, Running, Resuming, Done };
    using Handler = std::function<void(const Frame&)>;
    void watch(const Ticket& Call, Handler Done);
    Ticket start(QCborMap Args, QString Op);
    Ticket call(QCborMap Args, Handler Done, int TimeoutMs = 30000, QString Op = "shell");
    void read();
    void write();
    void resize();
    void lose();
    void resume();
    void end(bool Lost, std::optional<int> ExitCode = {});

    std::shared_ptr<Client> client_;
    QString key_, id_, shell_;
    State state_ = State::Idle;
    // Replies from before a reconnect are ignored.
    int epoch_ = 0;
    Ticket opening_{};
    QSize grid_, sentGrid_;
    QByteArray input_;
    bool reading_ = false, writing_ = false, resizing_ = false;
    qint64 received_ = 0, applied_ = 0, resumed_ = 0;
    QDeadlineTimer resumeUntil_;
};
}
