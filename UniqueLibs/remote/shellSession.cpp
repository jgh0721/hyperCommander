#include "stdafx.h"
#include "shellSession.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QFutureWatcher>
#include <QPointer>
#include <QTimer>

namespace hc::remote
{
namespace
{
constexpr qsizetype Piece = 16384;
// Output that may wait for the screen. The broker and the server hold the rest.
constexpr qint64 Unapplied = 131072;
constexpr int ReadWaitMs = 20000;
// The other PC keeps a detached shell this long.
constexpr int ResumeMs = 600000;

QString code(const Frame& F) { return F.Fields().value(2).toString(); }

bool dropped(const QString& Code)
{
    return Code.startsWith("link.") || Code == "peer.lost" || Code == "peer.updating" || Code == "peer.offline";
}

void close(Client& Connection, const QString& Key, const QString& Id)
{
    Connection.Submit({"shell", Key, 0, 10000, {{1, Id}, {2, "close"}}});
}
}

ShellSession::ShellSession(std::shared_ptr<Client> Connection, QString Id, QObject* Parent)
    : QObject(Parent), client_(std::move(Connection)), key_(std::move(Id))
{
}

ShellSession::~ShellSession() { Close(); }

void ShellSession::watch(const Ticket& Call, Handler Done)
{
    auto* Watcher = new QFutureWatcher<Frame>(this);
    connect(Watcher, &QFutureWatcher<Frame>::finished, this, [this, Watcher, Done = std::move(Done), Epoch = epoch_] {
        Watcher->deleteLater();
        if (Epoch == epoch_) Done(Watcher->result());
    });
    Watcher->setFuture(Call.result_);
}

Ticket ShellSession::call(QCborMap Args, Handler Done, int TimeoutMs, QString Op)
{
    auto Call = client_->Submit({std::move(Op), key_, 0, TimeoutMs, std::move(Args)});
    watch(Call, std::move(Done));
    return Call;
}

Ticket ShellSession::Open(QSize Grid, QString Folder, QString Kind)
{
    grid_ = sentGrid_ = Grid.expandedTo({1, 1}).boundedTo({1024, 512});
    return start({{2, "open"}, {3, Kind}, {4, Folder}, {5, grid_.width()}, {6, grid_.height()}}, "shell");
}

Ticket ShellSession::Build(QString Project, QString Builder, QString Output)
{
    return start({{3, Builder}, {4, Project}, {8, Output}}, "shell.build");
}

Ticket ShellSession::start(QCborMap Args, QString Op)
{
    if (state_ != State::Idle) return {};
    state_ = State::Opening;
    opening_ = call(std::move(Args), [this](const Frame& F) {
        if (F.kind_ != Kind::Response) {
            const auto Code = code(F);
            state_ = State::Done;
            emit Failed(Code == "permission.unsupported" ? QString("shell.unavailable") : Code);
            return;
        }
        id_ = F.Fields().value(1).toString();
        shell_ = F.Fields().value(2).toString();
        state_ = State::Running;
        read();
        write();
        resize();
        emit Opened();
    }, 30000, std::move(Op));
    return opening_;
}

void ShellSession::Send(QByteArray Bytes)
{
    // Keys typed while the link is down could reach a prompt that the user does not see.
    if (state_ != State::Opening && state_ != State::Running) return;
    input_ += Bytes;
    write();
}

void ShellSession::Resize(QSize Grid)
{
    grid_ = Grid.expandedTo({1, 1}).boundedTo({1024, 512});
    resize();
}

void ShellSession::Applied(qint64 Count)
{
    applied_ = std::min(received_, applied_ + std::max<qint64>(Count, 0));
    read();
}

void ShellSession::Close()
{
    const auto Was = std::exchange(state_, State::Done);
    ++epoch_;
    input_.clear();
    if (Was == State::Opening) {
        client_->Cancel(opening_.id_);
        // The shell may have opened before the cancellation arrived. The client is not kept alive for it.
        auto* Late = new QFutureWatcher<Frame>(QCoreApplication::instance());
        connect(Late, &QFutureWatcher<Frame>::finished, Late, [Late, Key = key_, Connection = std::weak_ptr(client_)] {
            Late->deleteLater();
            const auto F = Late->result();
            if (auto Shared = Connection.lock(); Shared && F.kind_ == Kind::Response)
                close(*Shared, Key, F.Fields().value(1).toString());
        });
        Late->setFuture(opening_.result_);
    } else if (Was == State::Running || Was == State::Resuming) close(*client_, key_, id_);
}

void ShellSession::read()
{
    if (state_ != State::Running || reading_ || received_ - applied_ > Unapplied) return;
    reading_ = true;
    call({{1, id_}, {2, "read"}, {3, std::max(applied_, resumed_)}, {7, ReadWaitMs}}, [this](const Frame& F) {
        reading_ = false;
        const auto M = F.Fields();
        if (F.kind_ != Kind::Response) {
            // Too many requests of this window at once. The shell itself is fine.
            if (code(F) == "limit") QTimer::singleShot(100, this, &ShellSession::read);
            else if (dropped(code(F))) lose();
            else end(true);
            return;
        }
        const auto Bytes = M.value(3).toByteArray();
        const bool Last = M.value(4).toBool();
        received_ += Bytes.size();
        // Ask for the next piece first. The screen may need time for this one.
        if (!Last) read();
        const QPointer Alive(this);
        if (!Bytes.isEmpty()) emit Output(Bytes);
        if (!Alive || !Last || state_ != State::Running) return;
        end(false, M.contains(5) ? std::optional(int(M.value(5).toInteger())) : std::nullopt);
    });
}

void ShellSession::write()
{
    if (state_ != State::Running || writing_ || input_.isEmpty()) return;
    writing_ = true;
    const auto Next = input_.first(std::min(Piece, input_.size()));
    call({{1, id_}, {2, "send"}, {3, Next}}, [this, Count = Next.size()](const Frame& F) {
        writing_ = false;
        const auto Code = F.kind_ == Kind::Response ? QString() : code(F);
        if (Code.isEmpty()) input_.remove(0, Count);
        else if (Code == "shell.busy" || Code == "limit") {
            QTimer::singleShot(20, this, &ShellSession::write);
            return;
        } else if (dropped(Code)) return lose();
        // The reader reports the end together with the last output.
        else input_.clear();
        write();
    });
}

void ShellSession::resize()
{
    if (state_ != State::Running || resizing_ || grid_ == sentGrid_) return;
    resizing_ = true;
    sentGrid_ = grid_;
    call({{1, id_}, {2, "resize"}, {5, grid_.width()}, {6, grid_.height()}}, [this](const Frame&) {
        resizing_ = false;
        resize();
    });
}

void ShellSession::lose()
{
    state_ = State::Resuming;
    resumeUntil_ = QDeadlineTimer(ResumeMs);
    // Nobody knows whether the last keys arrived. They are not sent twice.
    input_.clear();
    resume();
}

void ShellSession::resume()
{
    if (state_ != State::Resuming) return;
    ++epoch_;
    reading_ = writing_ = resizing_ = false;
    call({{1, id_}, {3, received_}}, [this](const Frame& F) {
        if (F.kind_ == Kind::Response) {
            state_ = State::Running;
            resumed_ = received_;
            // The size may have changed while the link was down.
            sentGrid_ = {};
            read();
            resize();
        } else if (dropped(code(F)) && !resumeUntil_.hasExpired()) QTimer::singleShot(1000, this, &ShellSession::resume);
        // An SSH server answers here that nothing can be resumed.
        else end(true);
    }, 30000, "shell.resume");
}

void ShellSession::end(bool Lost, std::optional<int> ExitCode)
{
    Close();
    emit Ended(Lost, ExitCode);
}
}
