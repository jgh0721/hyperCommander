#pragma once
#include <memory>

// PTY shells and SFTP on one session without a blocking call. Only used by the isolated loopback SSH server.
// The shell echoes its input and understands size, exit N, flood N and drop.

// Answers of the shell that the pictures of the design show. No command runs.
inline QByteArray DesignAnswer(const QByteArray &Line)
{
    static const QHash<QByteArray, QByteArray> Known{
        {"git status -sb", "## \x1b[32mmain\x1b[0m...\x1b[31morigin/main\x1b[0m\r\n \x1b[31mM\x1b[0m config.yml\r\n\x1b[31m??\x1b[0m notes.txt\r\n"},
        {"sudo systemctl restart app", "[sudo] password for dev: \r\n"},
        {"systemctl status app --no-pager",
         "\x1b[32m\xe2\x97\x8f\x1b[0m app.service - \xec\x9b\xb9 \xec\x84\x9c\xeb\xb9\x84\xec\x8a\xa4\r\n"
         "     Loaded: loaded (/etc/systemd/system/app.service; enabled)\r\n"
         "     Active: \x1b[32mactive (running)\x1b[0m since Thu 2026-12-24 11:02:18 KST; 4s ago\r\n"
         "   Main PID: 48213 (app)\r\n      Tasks: 12 (limit: 9390)\r\n     Memory: 84.6M\r\n"},
        {"tail -n 4 logs/app.log",
         "\x1b[90m11:02:18\x1b[0m INFO  listening on 0.0.0.0:8080\r\n\x1b[90m11:02:19\x1b[0m INFO  worker 1 ready\r\n"
         "\x1b[90m11:02:19\x1b[0m INFO  worker 2 ready\r\n\x1b[90m11:02:21\x1b[0m \x1b[31mWARN\x1b[0m  cache miss ratio 0.42\r\n"}};
    return Known.value(Line);
}

struct FixtureShells
{
    struct Channel
    {
        ssh_channel channel_;
        FixtureShells *owner_;
        int columns_ = 0, rows_ = 0;
        QByteArray term_, line_, output_, packets_, folder_ = "~";
        bool shell_ = false, sftp_ = false, closed_ = false;
        qint64 flood_ = 0, flooded_ = 0, exit_ = -1;
        QByteArray size() const { return QByteArray::number(columns_) + 'x' + QByteArray::number(rows_); }
    };
    ssh_session session_;
    FixtureFs &files_;
    bool refuse_ = false;
    // Asks the client all the time whether it is alive, or hangs up on it soon.
    bool asks_ = false, brief_ = false;
    // Prompt, window title and folder like a real login shell.
    bool design_ = false;
    bool dropped_ = false;
    std::vector<std::unique_ptr<Channel>> channels_;

    static void event(const QByteArray &Text)
    {
        printf("%s\n", Text.constData());
        fflush(stdout);
    }
    Channel *find(ssh_channel C)
    {
        for (auto &I : channels_)
            if (I->channel_ == C)
                return I.get();
        return nullptr;
    }
    static QByteArray prompt(const Channel &C)
    {
        return "\x1b]0;dev@build-01: " + C.folder_ + "\x07\x1b[32mdev@build-01\x1b[0m:\x1b[34m" + C.folder_ + "\x1b[0m$ ";
    }
    static int request(ssh_session, ssh_message M, void *State)
    {
        auto &A = *static_cast<FixtureShells *>(State);
        const auto T = ssh_message_type(M), K = ssh_message_subtype(M);
        if (T == SSH_REQUEST_CHANNEL_OPEN && K == SSH_CHANNEL_SESSION)
        {
            auto C = ssh_message_channel_request_open_reply_accept(M);
            if (!C)
                return 1;
            A.channels_.push_back(std::make_unique<Channel>(Channel{C, &A}));
            event("channel");
            return 0;
        }
        auto C = T == SSH_REQUEST_CHANNEL ? A.find(ssh_message_channel_request_channel(M)) : nullptr;
        if (!C)
            return 1;
        if (K == SSH_CHANNEL_REQUEST_PTY && !A.refuse_)
        {
            C->term_ = ssh_message_channel_request_pty_term(M);
            C->columns_ = ssh_message_channel_request_pty_width(M);
            C->rows_ = ssh_message_channel_request_pty_height(M);
        }
        else if (K == SSH_CHANNEL_REQUEST_WINDOW_CHANGE)
        {
            C->columns_ = ssh_message_channel_request_pty_width(M);
            C->rows_ = ssh_message_channel_request_pty_height(M);
            event("resized " + C->size());
        }
        else if (K == SSH_CHANNEL_REQUEST_SHELL && !A.refuse_)
        {
            C->shell_ = true;
            C->output_ = A.design_ ? prompt(*C) : "ready " + C->term_ + ' ' + C->size() + "\r\n";
            event("shell-open");
        }
        else if (K == SSH_CHANNEL_REQUEST_SUBSYSTEM && QByteArray(ssh_message_channel_request_subsystem(M)) == "sftp")
            C->sftp_ = true;
        else
            return 1;
        ssh_message_channel_request_reply_success(M);
        return 0;
    }
    void input(Channel &C, const QByteArray &Bytes)
    {
        for (const char Key : Bytes)
        {
            C.output_ += Key;
            if (Key != '\r')
            {
                C.line_ += Key;
                continue;
            }
            C.output_ += '\n';
            const auto Line = std::exchange(C.line_, {});
            if (Line == "size")
                C.output_ += C.size() + "\r\n";
            else if (Line.startsWith("exit "))
                C.exit_ = Line.mid(5).toInt();
            else if (Line.startsWith("flood "))
                C.flood_ = Line.mid(6).toLongLong();
            else if (Line == "drop")
                dropped_ = true;
            if (design_)
            {
                event("line " + Line);
                if (Line.startsWith("cd "))
                    C.folder_ = Line.mid(3);
                else
                    C.output_ += DesignAnswer(Line);
                if (C.exit_ < 0)
                    C.output_ += prompt(C);
            }
        }
    }
    bool serve(Channel &C)
    {
        constexpr int Held = 1048576;
        bool Moved = false;
        char Buffer[32768];
        int N = 0;
        while (C.output_.size() < Held && (N = ssh_channel_read_nonblocking(C.channel_, Buffer, sizeof Buffer, 0)) > 0)
        {
            Moved = true;
            if (C.shell_)
                input(C, {Buffer, N});
            else if (C.sftp_)
                C.packets_.append(Buffer, N);
        }
        while (C.output_.size() < Held && C.packets_.size() >= 4)
        {
            const auto Size = qFromBigEndian<quint32>(C.packets_.constData());
            if (C.packets_.size() < 4 + qsizetype(Size))
                break;
            C.output_ += FixtureFs::str(files_.answer(quint8(C.packets_[4]), C.packets_.mid(5, Size - 1)));
            C.packets_.remove(0, 4 + Size);
        }
        for (; C.flooded_ < C.flood_ && C.output_.size() < 65536; ++C.flooded_)
            C.output_ += char(C.flooded_ % 251);
        // One piece per turn, so that a transfer does not starve the shells.
        if (const auto Room = std::min<qsizetype>({C.output_.size(), qsizetype(ssh_channel_window_size(C.channel_)), 65536}))
        {
            N = ssh_channel_write(C.channel_, C.output_.constData(), uint32_t(Room));
            if (N > 0)
                C.output_.remove(0, N);
            Moved |= N > 0;
        }
        const bool Exit = C.exit_ >= 0 && C.output_.isEmpty() && C.flooded_ == C.flood_;
        if (Exit)
        {
            ssh_channel_request_send_exit_status(C.channel_, int(C.exit_));
            ssh_channel_send_eof(C.channel_);
        }
        if (Exit || ssh_channel_is_eof(C.channel_) || ssh_channel_is_closed(C.channel_))
        {
            ssh_channel_close(C.channel_);
            ssh_channel_free(C.channel_);
            C.closed_ = true;
            if (C.shell_)
                event("shell-close");
        }
        return Moved;
    }
    void Run()
    {
        ssh_set_message_callback(session_, request, this);
        ssh_counter_struct Packets{};
        ssh_set_counters(session_, nullptr, &Packets);
        auto Event = ssh_event_new();
        ssh_event_add_session(Event, session_);
        ssh_set_blocking(session_, 0);
        const auto Start = GetTickCount64();
        auto Asked = Start;
        uint64_t Heard = 0;
        const int Pause = asks_ || brief_ ? 50 : 1000;
        for (bool Busy = false; !dropped_ && ssh_event_dopoll(Event, Busy ? 0 : Pause) != SSH_ERROR && ssh_is_connected(session_);)
        {
            if (brief_ && GetTickCount64() - Start > 300)
                break;
            if (asks_ && GetTickCount64() - Asked >= 100)
            {
                Asked = GetTickCount64();
                if (std::exchange(Heard, Packets.in_packets) != Packets.in_packets)
                    event("alive");
                ssh_send_keepalive(session_);
            }
            const auto Before = Packets.in_packets;
            Busy = false;
            for (auto &C : channels_)
                Busy |= serve(*C);
            // One channel may have taken in data for another that had its turn before.
            Busy |= Packets.in_packets != Before;
            std::erase_if(channels_, [](auto &C) { return C->closed_; });
        }
        ssh_event_remove_session(Event, session_);
        ssh_event_free(Event);
        ssh_set_message_callback(session_, nullptr, nullptr);
        ssh_set_counters(session_, nullptr, nullptr);
        // Freeing a channel tells the client that its shell ended. A broken link says nothing.
        if (dropped_)
            shutdown(ssh_get_fd(session_), SD_BOTH);
        for (auto &C : channels_)
            ssh_channel_free(C->channel_);
    }
};
