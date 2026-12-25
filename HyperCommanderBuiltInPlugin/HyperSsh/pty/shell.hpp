#pragma once
// Included by the ABI implementation. PTY channels share the destination session with SFTP and exec.
// The caller switches the session to non-blocking mode around every call.
struct Shells
{
    struct Pty
    {
        ssh_channel_callbacks_struct events_{};
        uint32_t state_ = HC_SHELL_OPENING, columns_ = 0, rows_ = 0, exit_ = UINT32_MAX, trip_ = 0;
        int step_ = 0;
        bool resized_ = false;
        // No more output can arrive. The rest may still sit in the libssh buffer.
        bool finished_ = false;
        Clock::time_point since_ = Clock::now();
        // Last, so that its callbacks still find the members above while it closes.
        Channel channel_{nullptr, ssh_channel_free};
    };
    // Some servers never close the channel or report a code after EOF.
    static constexpr auto Grace = 2s;
    std::map<uint32_t, std::unique_ptr<Pty>> list_;
    uint32_t next_ = 0;

    static bool sized(const HcSshShell &R) { return R.columns && R.rows && R.columns <= 1024 && R.rows <= 512; }
    static bool lost(ssh_session S) { return !ssh_is_connected(S) || (ssh_get_status(S) & SSH_CLOSED_ERROR); }

    int open(ssh_session S, HcSshShell &R)
    {
        const auto Live = std::ranges::count_if(list_, [](auto &I) { return bool(I.second->channel_); });
        if (Live >= 16 || !sized(R))
            return HC_SSH_LIMIT;
        auto P = std::make_unique<Pty>();
        P->channel_.reset(ssh_channel_new(S));
        P->columns_ = R.columns;
        P->rows_ = R.rows;
        ssh_callbacks_init(&P->events_);
        P->events_.userdata = P.get();
        P->events_.channel_eof_function = P->events_.channel_close_function = [](ssh_session, ssh_channel, void *V) {
            static_cast<Pty *>(V)->finished_ = true;
        };
        if (!P->channel_ || ssh_add_channel_callbacks(P->channel_.get(), &P->events_) != SSH_OK)
            return HC_SSH_LINK;
        R.id = ++next_;
        list_.emplace(R.id, std::move(P));
        return HC_SSH_OK;
    }
    void end(Pty &P, uint32_t State)
    {
        P.state_ = State;
        P.channel_.reset();
    }
    int begin(ssh_session S, Pty &P)
    {
        for (auto C = P.channel_.get(); P.step_ < 3;)
        {
            const auto Result = !P.step_       ? ssh_channel_open_session(C)
                                : P.step_ == 1 ? ssh_channel_request_pty_size(C, "xterm-256color", int(P.columns_), int(P.rows_))
                                               : ssh_channel_request_shell(C);
            if (Result == SSH_AGAIN)
                return HC_SSH_OK;
            if (Result != SSH_OK)
            {
                if (lost(S))
                    return HC_SSH_LINK;
                end(P, P.step_ ? HC_SHELL_REFUSED : HC_SHELL_NO_CHANNEL);
                return HC_SSH_OK;
            }
            if (!P.step_++)
                P.trip_ = uint32_t(std::chrono::ceil<std::chrono::milliseconds>(Clock::now() - P.since_).count());
        }
        P.state_ = HC_SHELL_RUNNING;
        if (P.resized_)
            ssh_channel_change_pty_size(P.channel_.get(), int(P.columns_), int(P.rows_));
        return HC_SSH_OK;
    }
    int read(ssh_session S, Pty &P, HcSshShell &R)
    {
        if (P.state_ == HC_SHELL_OPENING)
            if (auto Result = begin(S, P))
                return Result;
        if (P.state_ == HC_SHELL_RUNNING)
        {
            auto C = P.channel_.get();
            const bool Before = P.finished_;
            // Take packets off the socket even when the caller has no room, or WAIT would spin.
            if (ssh_channel_poll(C, 0) == SSH_ERROR)
                return HC_SSH_LINK;
            for (int Stream : {0, 1})
                while (R.count < R.data.size)
                {
                    int N = ssh_channel_read_nonblocking(C, const_cast<char *>(R.data.data) + R.count, R.data.size - R.count, Stream);
                    if (N == SSH_ERROR)
                        return HC_SSH_LINK;
                    if (N <= 0)
                        break;
                    R.count += uint32_t(N);
                }
            if (P.finished_ && !Before)
                P.since_ = Clock::now();
            if (P.finished_ && R.count < R.data.size && ssh_channel_is_eof(C))
            {
                const auto Known = ssh_channel_get_exit_state(C, &P.exit_, nullptr, nullptr) == SSH_OK;
                if (Known || ssh_channel_is_closed(C) || Clock::now() - P.since_ >= Grace)
                    end(P, HC_SHELL_ENDED);
            }
        }
        R.state = P.state_;
        R.exit = P.exit_;
        R.trip = P.trip_;
        return lost(S) ? HC_SSH_LINK : HC_SSH_OK;
    }
    int write(ssh_session S, Pty &P, HcSshShell &R)
    {
        if (P.state_ != HC_SHELL_RUNNING)
            return HC_SSH_OK;
        if (P.finished_ || !ssh_channel_is_open(P.channel_.get()))
        {
            R.count = R.data.size;
            return HC_SSH_OK;
        }
        int N = ssh_channel_write(P.channel_.get(), R.data.data, R.data.size);
        if (N < 0)
            return HC_SSH_LINK;
        R.count = uint32_t(N);
        return lost(S) ? HC_SSH_LINK : HC_SSH_OK;
    }
    int resize(Pty &P, const HcSshShell &R)
    {
        if (!sized(R))
            return HC_SSH_LIMIT;
        P.columns_ = R.columns;
        P.rows_ = R.rows;
        // A size that arrives while the PTY request is in flight follows once the shell runs.
        if (P.state_ == HC_SHELL_OPENING)
            P.resized_ = P.step_ > 0;
        else if (P.state_ == HC_SHELL_RUNNING && !P.finished_)
            ssh_channel_change_pty_size(P.channel_.get(), int(P.columns_), int(P.rows_));
        return HC_SSH_OK;
    }
    // Nothing on the socket can help a shell that only waits for its reader.
    bool watched(Clock::time_point &End) const
    {
        bool Any = false;
        for (auto &[Id, P] : list_)
        {
            if (!P->channel_)
                continue;
            if (!P->finished_)
                Any = true;
            else if (ssh_channel_is_eof(P->channel_.get()))
            {
                Any = true;
                End = std::min(End, P->since_ + Grace);
            }
        }
        return Any;
    }
};
