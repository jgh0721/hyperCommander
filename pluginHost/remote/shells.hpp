#pragma once
#include "loader/loader.hpp"
#include "work.hpp"
#include <QHash>
#include <optional>

namespace hc::remote
{
    // The terminals of one SSH session, used on its thread only. Requests are answered later,
    // and only the session loop waits. Shell contents are never logged.
    class ShellTable
    {
        // Unapplied output of one shell. Beyond it the channel is left unread and the server waits.
        static constexpr quint64 OutputWindow = 262144;
        static constexpr qsizetype InputWindow = 262144, Piece = 16384;
        struct Wake
        {
            HANDLE event_;
            void operator()() const { SetEvent(event_); }
        };
        using Notice = std::optional<std::stop_callback<Wake>>;
        struct Shell
        {
            uint32_t engine_ = 0, exit_ = UINT32_MAX;
            bool open_ = false, ended_ = false, closing_ = false;
            quint64 sent_ = 0, applied_ = 0;
            QByteArray output_, input_;
            std::shared_ptr<Work> opening_, read_;
            QDeadlineTimer due_;
            std::stop_token client_;
            Notice gone_, dropped_, cancelled_;
        };
        QHash<QString, std::shared_ptr<Shell>> shells_;
        QByteArray buffer_;
        bool again_ = false, heard_ = false;
        int trip_ = -1;

        static void cancel(std::shared_ptr<Work> &W, const QString &Code = "cancel")
        {
            if (auto Old = std::exchange(W, {}))
                Old->Fail(Old->cancel_.stop_requested() ? "cancel" : Code,
                          Old->cancel_.stop_requested() || Code == "cancel" ? storage::ErrorCategory::Cancelled
                                                                            : storage::ErrorCategory::Unavailable);
        }
        static bool call(const HcSshApi *Api, void *Engine, const HcSshCallbacks &C, HcSshShell &Q)
        {
            return Api->shell(Engine, &Q, &C) != HC_SSH_LINK;
        }
        // True once the reader has the end. The shell is forgotten then.
        static bool deliver(const QString &Id, Shell &S)
        {
            if (!S.read_)
                return false;
            if (S.read_->cancel_.stop_requested())
            {
                cancel(S.read_);
                return false;
            }
            const auto Bytes = S.output_.first(std::min(Piece, S.output_.size()));
            const bool Done = S.ended_ && Bytes.size() == S.output_.size();
            if (Bytes.isEmpty() && !Done && !S.due_.hasExpired())
                return false;
            QCborMap Reply{{1, Id}, {2, qint64(S.sent_)}, {3, Bytes}};
            if (Done)
            {
                Reply.insert(4, true);
                if (S.exit_ != UINT32_MAX)
                    Reply.insert(5, qint64(S.exit_));
            }
            S.sent_ += Bytes.size();
            S.output_.remove(0, Bytes.size());
            std::exchange(S.read_, {})->Reply(Reply);
            return Done;
        }

      public:
        bool Empty() const { return shells_.isEmpty(); }
        int Count() const { return int(shells_.size()); }
        // Libssh can hold more output than one round takes. The socket does not announce it again.
        bool Again() const { return again_; }
        bool Heard() { return std::exchange(heard_, false); }
        int Trip() const { return trip_; }

        // A reader or an opening shell has to be answered within this time.
        qint64 Remaining() const
        {
            qint64 Left = INT_MAX;
            for (auto &S : shells_)
            {
                if (S->read_)
                    Left = std::min(Left, S->due_.remainingTime());
                if (S->opening_)
                    Left = std::min<qint64>(Left, S->opening_->Remaining());
            }
            return Left;
        }

        // The link is gone. A new connection starts without shells and repeats no input.
        void Lose()
        {
            for (auto &S : std::exchange(shells_, {}))
            {
                cancel(S->opening_, "link.failed");
                cancel(S->read_, "link.failed");
            }
            again_ = false;
        }

        // Both calls below return false when the link is gone.
        bool Handle(const std::shared_ptr<Work> &W, const HcSshApi *Api, void *Engine, const HcSshCallbacks &C)
        {
            const auto &A = W->request_.args_;
            const auto Id = A.value(1).toString(), Mode = A.value(2).toString();
            HcSshShell Q{};
            Q.columns = uint32_t(std::clamp<qint64>(A.value(5).toInteger(), 0, UINT16_MAX));
            Q.rows = uint32_t(std::clamp<qint64>(A.value(6).toInteger(), 0, UINT16_MAX));
            auto Invalid = [&] {
                W->Fail("name.invalid", storage::ErrorCategory::InvalidRequest);
                return true;
            };
            if (Mode == "open")
            {
                if (!Q.columns || Q.columns > 1024 || !Q.rows || Q.rows > 512 || shells_.contains(Id))
                    return Invalid();
                Q.op = HC_SHELL_OPEN;
                const auto Result = Api->shell(Engine, &Q, &C);
                if (Result != HC_SSH_OK)
                {
                    W->Fail(Result == HC_SSH_LINK ? "link.failed" : "shell.limit");
                    return Result != HC_SSH_LINK;
                }
                auto S = std::make_shared<Shell>();
                S->engine_ = Q.id;
                S->opening_ = W;
                S->client_ = W->client_;
                S->gone_.emplace(W->client_, Wake{C.wake});
                S->dropped_.emplace(W->cancel_.get_token(), Wake{C.wake});
                shells_.insert(Id, std::move(S));
                return true;
            }
            auto S = shells_.value(Id);
            // Another client of this broker cannot reach the shell.
            if (!S || S->closing_ || S->client_ != W->client_)
            {
                W->Fail("link.failed");
                return true;
            }
            if (Mode == "read")
            {
                const auto Applied = A.contains(3) ? A.value(3).toInteger(-1) : qint64(S->applied_);
                if (Applied < qint64(S->applied_) || Applied > qint64(S->sent_))
                    return Invalid();
                S->applied_ = Applied;
                cancel(S->read_);
                S->read_ = W;
                S->due_ = QDeadlineTimer(std::clamp<qint64>(A.value(7).toInteger(), 0,
                                                            std::min(20000, W->request_.timeoutMs_ / 3 * 2)));
                S->cancelled_.emplace(W->cancel_.get_token(), Wake{C.wake});
                return true;
            }
            if (Mode == "send")
            {
                const auto Bytes = A.value(3).toByteArray();
                if (Bytes.isEmpty() || Bytes.size() > Piece)
                    return Invalid();
                if (S->ended_ || S->input_.size() + Bytes.size() > InputWindow)
                {
                    W->Fail(S->ended_ ? "shell.ended" : "shell.busy");
                    return true;
                }
                S->input_ += Bytes;
            }
            else if (Mode == "resize")
            {
                Q.op = HC_SHELL_RESIZE;
                Q.id = S->engine_;
                const auto Result = S->ended_ ? HC_SSH_OK : Api->shell(Engine, &Q, &C);
                if (Result == HC_SSH_LIMIT)
                    return Invalid();
                if (Result != HC_SSH_OK)
                {
                    W->Fail("link.failed");
                    return false;
                }
            }
            else if (Mode == "close")
            {
                S->closing_ = true;
                cancel(S->read_);
            }
            else
                return Invalid();
            W->Reply({{1, Id}});
            return true;
        }

        // One round of every shell. The rest continues after the next event.
        bool Step(const HcSshApi *Api, void *Engine, const HcSshCallbacks &C)
        {
            again_ = false;
            if (buffer_.isEmpty())
                buffer_.resizeForOverwrite(65536);
            for (auto I = shells_.begin(); I != shells_.end();)
            {
                const auto Held = I.value();
                auto &S = *Held;
                HcSshShell Q{};
                Q.id = S.engine_;
                auto forget = [&] {
                    I = shells_.erase(I);
                    Q.op = HC_SHELL_CLOSE;
                    return call(Api, Engine, C, Q);
                };
                if (S.client_.stop_requested())
                {
                    S.closing_ = true;
                    cancel(S.read_);
                }
                if (S.opening_ && S.opening_->Cancelled())
                {
                    S.closing_ = true;
                    cancel(S.opening_, "link.timeout");
                }
                if (!S.ended_)
                {
                    const auto Room = S.closing_ ? OutputWindow : OutputWindow - (S.sent_ + S.output_.size() - S.applied_);
                    Q.op = HC_SHELL_READ;
                    Q.data = {buffer_.constData(), uint32_t(std::min<quint64>(Room, buffer_.size()))};
                    if (!call(Api, Engine, C, Q))
                        return false;
                    heard_ |= Q.count > 0;
                    if (!S.closing_)
                    {
                        S.output_.append(buffer_.constData(), Q.count);
                        again_ |= Q.count == Q.data.size && Room > Q.count;
                    }
                    if (Q.state == HC_SHELL_NO_CHANNEL || Q.state == HC_SHELL_REFUSED)
                    {
                        // An SFTP-only account refuses the terminal. A busy one refuses only another channel.
                        if (auto W = std::exchange(S.opening_, {}))
                            W->Fail(Q.state == HC_SHELL_NO_CHANNEL && shells_.size() > 1 ? "shell.limit" : "shell.refused",
                                    storage::ErrorCategory::AccessDenied);
                        if (!forget())
                            return false;
                        continue;
                    }
                    if (Q.state != HC_SHELL_OPENING && !S.open_)
                    {
                        S.open_ = heard_ = true;
                        trip_ = int(Q.trip);
                        S.dropped_.reset();
                        if (auto W = std::exchange(S.opening_, {}))
                            W->Reply({{1, I.key()}});
                    }
                    if (Q.state == HC_SHELL_ENDED)
                    {
                        S.ended_ = true;
                        S.exit_ = Q.exit;
                        S.input_.clear();
                    }
                }
                // The confirmation of a channel must arrive first, or the server would keep it.
                if ((S.closing_ && (S.open_ || S.ended_)) || deliver(I.key(), S))
                {
                    if (!forget())
                        return false;
                    continue;
                }
                if (S.open_ && !S.input_.isEmpty())
                {
                    Q.op = HC_SHELL_WRITE;
                    Q.data = {S.input_.constData(), uint32_t(S.input_.size())};
                    if (!call(Api, Engine, C, Q))
                        return false;
                    S.input_.remove(0, Q.count);
                }
                ++I;
            }
            return true;
        }
    };
} // namespace hc::remote
