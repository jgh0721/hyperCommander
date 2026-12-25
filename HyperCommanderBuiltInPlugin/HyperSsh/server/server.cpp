#include "stdafx.h"
#include "transport.hpp"
#include "limits.hpp"

namespace peer
{
namespace
{
struct Server : Session
{
    HcPeerCallback callback_;
    void* context_;
    bool service_ = false, signed_ = false, failed_ = false;
    int round_ = 0, attempts_ = 0;
    std::vector<char> buffer_ = std::vector<char>(90001);
    std::array<std::string, 16> names_, pending_;
    std::array<size_t, 16> sent_{};
    Admission budget_{GetTickCount64()};
    ssh_counter socket_ = nullptr, packets_ = nullptr;

    bool WithinBudget() const
    {
        return budget_.Accept(GetTickCount64(), socket_->in_bytes, packets_->in_packets);
    }

    bool Exchange()
    {
        ssh_set_blocking(ssh_, 0);
        while (WithinBudget()) {
            auto Result = ssh_handle_key_exchange(ssh_);
            if (Result == SSH_OK) return WithinBudget();
            if (Result != SSH_AGAIN) return false;
            short Flags = POLLRDNORM;
            if (ssh_get_poll_flags(ssh_) & SSH_WRITE_PENDING) Flags |= POLLWRNORM;
            WSAPOLLFD P{ssh_get_fd(ssh_), Flags, 0};
            if (WSAPoll(&P, 1, 100) < 0 || (P.revents & (POLLERR | POLLHUP | POLLNVAL))) return false;
        }
        return false;
    }

    int Call(int Event, int Index = 0, const char* Subject = "", const char* Data = "", int Size = 0)
    {
        int N = callback_(context_, Event, Index, id_.data(), int(id_.size()), Subject,
            Data, Size, buffer_.data(), int(buffer_.size() - 1));
        if (N < 0 || N >= int(buffer_.size())) return -1;
        buffer_[N] = 0;
        return N;
    }

    int Interactive(ssh_message M)
    {
        auto User = ssh_message_auth_user(M);
        const char* Prompt = "start";
        if (round_ == 0) {
            if (!User || strcmp(User, "hc_pair") || ssh_message_auth_kbdint_is_response(M)) return 1;
        } else {
            if (round_ > 2 || !ssh_message_auth_kbdint_is_response(M) || ssh_userauth_kbdint_getnanswers(ssh_) != 1)
                return 1;
            auto Text = ssh_userauth_kbdint_getanswer(ssh_, 0);
            if (!Text || strlen(Text) > 90000 ||
                Call(round_ == 1 ? HcPairStart : HcPairProof, 0, "", Text, int(strlen(Text))) <= 0) {
                failed_ = true;
                return 1;
            }
            Prompt = round_ == 1 ? buffer_.data() : "staged";
        }
        ++round_;
        char Echo = 0;
        return ssh_message_auth_interactive_request(M, "hc_pair", "", 1, &Prompt, &Echo) == SSH_OK ? 0 : 1;
    }

    int Message(ssh_message M)
    {
        const int Type = ssh_message_type(M), Kind = ssh_message_subtype(M);
        if (failed_ || id_.empty() || (!signed_ && !WithinBudget())) return 1;
        if (!service_ && Type == SSH_REQUEST_SERVICE) {
            auto Name = ssh_message_service_service(M);
            service_ = Name && !strcmp(Name, "ssh-userauth") && ssh_message_service_reply_success(M) == SSH_OK;
            return service_ ? 0 : 1;
        }
        if (!service_) return 1;
        if (!signed_ && Type == SSH_REQUEST_AUTH) {
            if (++attempts_ > 5) {
                failed_ = true;
                return 1;
            }
            if (Kind == SSH_AUTH_METHOD_INTERACTIVE) return Interactive(M);
            if (round_ || Kind != SSH_AUTH_METHOD_PUBLICKEY ||
                ssh_message_auth_publickey_state(M) != SSH_PUBLICKEY_STATE_VALID) return 1;
            auto User = ssh_message_auth_user(M);
            auto Key = publicKey(ssh_message_auth_pubkey(M));
            if (!User || strlen(User) != 32 || Key.empty() ||
                Call(HcSigned, 0, User, Key.data(), int(Key.size())) != 1) return 1;
            if (!WithinBudget()) return 1;
            signed_ = ssh_message_auth_reply_success(M, 0) == SSH_OK;
            if (signed_) buffer_.resize(1048617);
            return signed_ ? 0 : 1;
        }
        // This flag is set only above. Incoming success packets, unsigned key
        // probes and a completed pairing exchange can never set it.
        if (!signed_) return 1;
        if (Type == SSH_REQUEST_CHANNEL_OPEN && Kind == SSH_CHANNEL_SESSION && channels_.size() < names_.size()
            && Call(HcOpen, int(channels_.size())) == 1) {
            if (auto C = ssh_message_channel_request_open_reply_accept(M)) {
                channels_.push_back(C);
                return 0;
            }
        }
        if (Type == SSH_REQUEST_CHANNEL && Kind == SSH_CHANNEL_REQUEST_SUBSYSTEM) {
            auto Name = ssh_message_channel_request_subsystem(M);
            auto C = ssh_message_channel_request_channel(M);
            auto I = std::find(channels_.begin(), channels_.end(), C) - channels_.begin();
            if (known(Name) && I < channels_.size() && names_[I].empty() && Call(HcSubsystem, int(I), Name) == 1
                && ssh_message_channel_request_reply_success(M) == SSH_OK) {
                names_[I] = Name;
                return 0;
            }
        }
        return 1;
    }

    bool more_ = false;
    bool Pump(int Index, bool Tick)
    {
        auto C = channels_[Index];
        if (!ssh_channel_is_open(C) || ssh_channel_is_eof(C)) return true;
        auto& Queue = pending_[Index];
        if (Queue.empty()) {
            char Chunk[65536];
            int Size = ssh_channel_read_nonblocking(C, Chunk, sizeof Chunk, 0);
            if (ssh_channel_poll(C, 1) > 0 || Size == SSH_ERROR || (Size > 0 && names_[Index].empty())) return false;
            if (Size > 0 || (Tick && !names_[Index].empty())) {
                auto N = Call(Size > 0 ? HcBytes : HcTick, Index, names_[Index].c_str(), Chunk, std::max(Size, 0));
                if (N < 0) return false;
                Queue.assign(buffer_.data(), N);
            }
        }
        if (Queue.empty() && !names_[Index].empty()) {
            auto N = Call(HcPull, Index);
            if (N < 0) return false;
            if (N) Queue.assign(buffer_.data(), N);
        }
        if (!Queue.empty() && ssh_channel_window_size(C)) {
            // A short write advances a cursor in the same bounded frame.
            auto& Sent = sent_[Index];
            auto N = ssh_channel_write(C, Queue.data() + Sent, uint32_t(std::min<size_t>(Queue.size() - Sent, 65536)));
            if (N == SSH_ERROR) return false;
            if (N > 0) {
                Sent += N;
                if (Sent == Queue.size()) { Queue.clear(); Sent = 0; }
                more_ = true;
            }
        }
        return true;
    }
};
}

int serve(uintptr_t Socket, const char* Key, HcPeerCallback Callback, void* Context)
{
    // Counters must outlive ssh_free, including failure before authentication.
    ssh_counter_struct SocketCounter{}, RawCounter{};
    Server State;
    State.socket_ = &SocketCounter;
    State.packets_ = &RawCounter;
    State.callback_ = Callback;
    State.context_ = Context;
    auto S = State.ssh_;
    bool Off = false;
    std::unique_ptr<ssh_bind_struct, decltype(&ssh_bind_free)> Bind(ssh_bind_new(), ssh_bind_free);
    if (!Callback || !Key || !State.Configure() || !Bind
        || ssh_bind_options_set(Bind.get(), SSH_BIND_OPTIONS_PROCESS_CONFIG, &Off)
        || ssh_bind_options_set(Bind.get(), SSH_BIND_OPTIONS_IMPORT_KEY_STR, Key)
        || ssh_bind_accept_fd(Bind.get(), S, Socket)) {
        if (!S || ssh_get_fd(S) != Socket) closesocket(Socket);
        return 0;
    }
    ssh_set_counters(S, State.socket_, State.packets_);
    if (!State.Exchange() || (State.id_ = identifier(S)).empty()) return 0;
    ssh_set_auth_methods(S, SSH_AUTH_METHOD_PUBLICKEY | SSH_AUTH_METHOD_INTERACTIVE);
    ssh_set_message_callback(S, [](ssh_session, ssh_message Message, void* Context) {
        return static_cast<Server*>(Context)->Message(Message);
    }, &State);
    // The read completing key exchange can include the service request.
    // libssh queues messages received before callback installation. Polling
    // the socket alone never delivers them, and the client waits for a reply.
    if (ssh_execute_message_callbacks(S) != SSH_OK || !State.WithinBudget()) return 0;
    ssh_set_blocking(S, 0);
    std::unique_ptr<ssh_event_struct, decltype(&ssh_event_free)> Events(ssh_event_new(), ssh_event_free);
    if (!Events.get() || ssh_event_add_session(Events.get(), S)) return 0;
    HANDLE Wake{};
    if (State.Call(HcWake) != sizeof Wake) return 0;
    memcpy(&Wake, State.buffer_.data(), sizeof Wake);
    auto Network = WSACreateEvent();
    if (Network == WSA_INVALID_EVENT) return 0;
    BOOL NoDelay = TRUE;
    setsockopt(Socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char*>(&NoDelay), sizeof NoDelay);
    ULONGLONG Next = 0;
    bool Good = !WSAEventSelect(Socket, Network, FD_READ | FD_WRITE | FD_CLOSE);
    while (Good && !State.failed_ && ssh_is_connected(S)) {
        if (!State.signed_ && !State.WithinBudget()) break;
        bool Buffered = false;
        const auto Packets = State.packets_->in_packets;
        for (size_t I = 0; I < State.channels_.size(); ++I) {
            auto C = State.channels_[I];
            if (ssh_channel_is_open(C) && (State.pending_[I].empty() ? ssh_channel_poll(C, 0) > 0
                : ssh_channel_window_size(C) != 0)) Buffered = true;
        }
        // Looking at one channel can take in data for another that was looked at before.
        if (!Buffered && !State.more_ && Packets == State.packets_->in_packets) {
            HANDLE Signals[]{Network, Wake};
            WSANETWORKEVENTS Flags{};
            WSAPOLLFD Full{Socket, POLLRDNORM | POLLWRNORM, 0};
            // libssh never sends into a full socket, so FD_WRITE is not armed and would never come.
            if (ssh_get_poll_flags(S) & SSH_WRITE_PENDING) {
                if (WSAPoll(&Full, 1, 100) < 0) break;
            } else if (WaitForMultipleObjects(2, Signals, FALSE, 100) == WAIT_FAILED
                || WSAEnumNetworkEvents(Socket, Network, &Flags)) break;
        }
        State.more_ = false;
        if (ssh_event_dopoll(Events.get(), 0) == SSH_ERROR) break;
        if (!State.signed_) continue;
        bool Tick = GetTickCount64() >= Next;
        if (Tick) {
            // Revalidate idle, partially framed and SSH-window-blocked sessions too.
            if (State.Call(HcValidate) != 1) break;
            Next = GetTickCount64() + 200;
        }
        for (size_t I = 0; Good && I < State.channels_.size(); ++I) Good = State.Pump(int(I), Tick);
    }
    WSAEventSelect(Socket, nullptr, 0);
    WSACloseEvent(Network);
    ssh_event_remove_session(Events.get(), S);
    State.Call(HcClosed);
    return State.signed_ || State.round_ == 3;
}
}
