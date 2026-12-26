#include "stdafx.h"
#include "api.h"

/// 플랫폼/프레임워크 헤더파일
#include "network.hpp"
#include <libssh/callbacks.h>
#include <libssh/sftp.h>
#include <fcntl.h>
#include <map>
#include <optional>
#include <array>
#include <set>
#include <thread>
#include <utility>

namespace
{
    using Clock = std::chrono::steady_clock;
    using namespace std::chrono_literals;
    using Channel = std::unique_ptr<ssh_channel_struct, decltype(&ssh_channel_free)>;
    struct Hop
    {
        ssh_session ssh_ = ssh_new();
        Socket local_, remote_;
        Channel tunnel_{nullptr, ssh_channel_free};
        std::string incoming_, outgoing_;
        // The last pump moved a piece. More may be buffered, which no socket event announces.
        bool moved_ = false;
        ssh_counter_struct socket_{};
        ~Hop()
        {
            tunnel_.reset();
            if (ssh_)
            {
                ssh_disconnect(ssh_);
                ssh_free(ssh_);
            }
        }
        // libssh on Windows has no pthread ProxyJump. A connected, checked
        // loopback pair adapts a direct-tcpip channel to SSH_OPTIONS_FD.
        bool pair()
        {
            Socket Listener;
            Listener.fd_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            local_.fd_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in Addr{};
            Addr.sin_family = AF_INET;
            Addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            int N = sizeof Addr;
            if (bind(Listener.fd_, reinterpret_cast<sockaddr *>(&Addr), N) || listen(Listener.fd_, 1) ||
                getsockname(Listener.fd_, reinterpret_cast<sockaddr *>(&Addr), &N) ||
                ::connect(local_.fd_, reinterpret_cast<sockaddr *>(&Addr), N))
                return false;
            sockaddr_in Peer{}, Own{};
            remote_.fd_ = accept(Listener.fd_, reinterpret_cast<sockaddr *>(&Peer), &N);
            u_long On = 1;
            return remote_.fd_ != INVALID_SOCKET && !getsockname(local_.fd_, reinterpret_cast<sockaddr *>(&Own), &N) &&
                   Peer.sin_port == Own.sin_port && Peer.sin_addr.s_addr == Own.sin_addr.s_addr &&
                   !ioctlsocket(remote_.fd_, FIONBIO, &On) && !ioctlsocket(local_.fd_, FIONBIO, &On);
        }
        bool pump()
        {
            moved_ = false;
            if (!tunnel_)
                return true;
            char B[16384];
            if (outgoing_.empty())
            {
                auto N = recv(remote_.fd_, B, sizeof B, 0);
                if (!N || (N < 0 && WSAGetLastError() != WSAEWOULDBLOCK))
                    return false;
                if (N > 0)
                    outgoing_.assign(B, N);
            }
            if (!outgoing_.empty())
            {
                int N = ssh_channel_write(tunnel_.get(), outgoing_.data(), uint32_t(outgoing_.size()));
                if (N < 0 && N != SSH_AGAIN)
                    return false;
                if (N > 0)
                    outgoing_.erase(0, N);
                moved_ |= N > 0;
            }
            if (incoming_.empty())
            {
                int N = ssh_channel_read_nonblocking(tunnel_.get(), B, sizeof B, 0);
                if ((N < 0 && N != SSH_AGAIN) || ssh_channel_is_eof(tunnel_.get()))
                    return false;
                if (N > 0)
                    incoming_.assign(B, N);
            }
            if (!incoming_.empty())
            {
                int N = send(remote_.fd_, incoming_.data(), int(incoming_.size()), 0);
                if (N < 0 && WSAGetLastError() != WSAEWOULDBLOCK)
                    return false;
                if (N > 0)
                    incoming_.erase(0, N);
                moved_ |= N > 0;
            }
            return true;
        }
    };
    HcSshBytes bytes(const char *S)
    {
        return {S, S ? uint32_t(strlen(S)) : 0};
    }
#include "sftp/read.hpp"
#include "pty/shell.hpp"
    struct Engine
    {
        // The sessions count into it until they are freed.
        ssh_counter_struct packets_{};
        uint64_t seen_ = 0;
        std::vector<std::unique_ptr<Hop>> hops_;
        std::string output_;
        Files files_;
        Shells shells_;
        const HcSshCallbacks *callbacks_ = nullptr;
        ~Engine()
        {
            shells_.list_.clear();
            files_.clear();
            while (!hops_.empty())
                hops_.pop_back();
        }
        bool stopped() const { return callbacks_->cancelled(callbacks_->context); }
        bool pump()
        {
            for (auto &H : hops_)
                if (!H->pump())
                    return false;
            return true;
        }
        bool wait(Clock::time_point End)
        {
            bool Full = false;
            for (auto &H : hops_)
            {
                const bool Pending = ssh_get_poll_flags(H->ssh_) & SSH_WRITE_PENDING;
                WSAPOLLFD P{H->local_.fd_, short(POLLRDNORM | (Pending ? POLLWRNORM : 0)), 0};
                if (H->moved_ || WSAPoll(&P, 1, 0) > 0)
                    return true;
                Full |= Pending;
            }
            HANDLE Events[33];
            Socket *Sockets[32];
            DWORD Count = 0;
            for (auto &H : hops_)
                for (auto S : {&H->local_, &H->remote_})
                    if (S->fd_ != INVALID_SOCKET)
                    {
                        Sockets[Count] = S;
                        Events[Count++] = S->event_;
                    }
            DWORD N = Count;
            if (callbacks_->wake)
                Events[N++] = callbacks_->wake;
            auto Ms = std::chrono::ceil<std::chrono::milliseconds>(End - Clock::now()).count();
            auto Timeout = budget(callbacks_, GetTickCount64() + std::max<long long>(0, Ms));
            // libssh never sends into a full socket, so FD_WRITE is not armed. Look again soon.
            auto W = WaitForMultipleObjects(N, Events, FALSE, Full ? std::min<DWORD>(Timeout, 10) : Timeout);
            if (W >= Count)
                return W == WAIT_TIMEOUT && Full && Timeout > 10;
            WSANETWORKEVENTS E{};
            return !WSAEnumNetworkEvents(Sockets[W]->fd_, Events[W], &E);
        }
        template <class F> int retry(F Call, int Again = SSH_AGAIN, std::chrono::seconds Limit = 15s)
        {
            auto End = Clock::now() + Limit;
            while (!stopped() && Clock::now() < End && pump())
            {
                auto Result = Call();
                if (Result != Again)
                    return Result;
                if (!wait(End))
                    break;
            }
            return SSH_ERROR;
        }
        bool key(ssh_session S, uint32_t Index)
        {
            ssh_key K = nullptr;
            if (ssh_get_server_publickey(S, &K) != SSH_OK)
                return false;
            char *Base = nullptr;
            unsigned char *Hash = nullptr;
            size_t N = 0;
            bool Ok = false;
            auto Type = ssh_key_type_to_char(ssh_key_type(K));
            if (Type && ssh_pki_export_pubkey_base64(K, &Base) == SSH_OK &&
                ssh_get_publickey_hash(K, SSH_PUBLICKEY_HASH_SHA256, &Hash, &N) == SSH_OK)
            {
                auto Pin = ssh_get_fingerprint_hash(SSH_PUBLICKEY_HASH_SHA256, Hash, N);
                if (Pin)
                {
                    Ok = callbacks_->hostKey(callbacks_->context, Index, bytes(Type), bytes(Base), bytes(Pin)) != 0;
                    ssh_string_free_char(Pin);
                }
            }
            if (Hash)
                ssh_clean_pubkey_hash(&Hash);
            if (Base)
                ssh_string_free_char(Base);
            ssh_key_free(K);
            return Ok;
        }
        int open(const HcSshHop *Chain, uint32_t Count)
        {
            if (!Count || Count > 16 || !hops_.empty())
                return HC_SSH_LIMIT;
            std::set<std::pair<std::string, uint32_t>> Seen;
            for (uint32_t I = 0; I < Count; ++I)
            {
                auto &H = Chain[I];
                if (!H.host.data || !H.user.data || !H.port || H.port > 65535 || H.host.size > 1024 || H.user.size > 1024)
                    return HC_SSH_LIMIT;
                std::string Host(H.host.data, H.host.size), User(H.user.data, H.user.size);
                if (!Seen.emplace(Host, H.port).second)
                    return HC_SSH_LIMIT;
                auto &Next = *hops_.emplace_back(std::make_unique<Hop>());
                auto S = Next.ssh_;
                int Off = 0;
                long Timeout = 15;
                if (!S || ssh_options_set(S, SSH_OPTIONS_PROCESS_CONFIG, &Off) ||
                    ssh_options_set(S, SSH_OPTIONS_HOST, Host.c_str()) || ssh_options_set(S, SSH_OPTIONS_PORT, &H.port) ||
                    ssh_options_set(S, SSH_OPTIONS_USER, User.c_str()) ||
                    ssh_options_set(S, SSH_OPTIONS_TIMEOUT, &Timeout) ||
                    ssh_options_set(S, SSH_OPTIONS_IDENTITY_AGENT, R"(\\.\pipe\openssh-ssh-agent)"))
                    return HC_SSH_LINK;
                std::string Address;
                auto Preferred = H.preferred.size ? std::string(H.preferred.data, H.preferred.size) : std::string();
                if (H.compress && ssh_options_set(S, SSH_OPTIONS_COMPRESSION, "yes"))
                    return HC_SSH_LINK;
                if (H.legacy)
                {
                    if (ssh_options_set(S, SSH_OPTIONS_KEY_EXCHANGE, "+diffie-hellman-group14-sha1") ||
                        ssh_options_set(S, SSH_OPTIONS_CIPHERS_C_S, "+aes128-cbc,aes256-cbc") ||
                        ssh_options_set(S, SSH_OPTIONS_CIPHERS_S_C, "+aes128-cbc,aes256-cbc") ||
                        ssh_options_set(S, SSH_OPTIONS_PUBLICKEY_ACCEPTED_TYPES, "+ssh-rsa"))
                        return HC_SSH_LINK;
                    if (!Preferred.empty())
                        Preferred += ",";
                    Preferred += "ssh-ed25519,ecdsa-sha2-nistp256,ecdsa-sha2-nistp384,"
                                 "ecdsa-sha2-nistp521,rsa-sha2-512,rsa-sha2-256,ssh-rsa";
                }
                else if (!Preferred.empty())
                    Preferred = "^" + Preferred;
                if (!Preferred.empty() && ssh_options_set(S, SSH_OPTIONS_HOSTKEYS, Preferred.c_str()))
                    return HC_SSH_LINK;
                ssh_set_blocking(S, 0);
                if (I)
                {
                    auto Parent = hops_[I - 1]->ssh_;
                    Channel Tunnel(ssh_channel_new(Parent), ssh_channel_free);
                    if (!Tunnel || retry([&] {
                                       return ssh_channel_open_forward(Tunnel.get(), Host.c_str(), H.port, "127.0.0.1", 0);
                                   }) != SSH_OK ||
                        !Next.pair() || !Next.remote_.watch() || ssh_options_set(S, SSH_OPTIONS_FD, &Next.local_.fd_))
                        return HC_SSH_LINK;
                    Next.tunnel_ = std::move(Tunnel);
                }
                else if (!dial(Next.local_, Host, H.port, Address, callbacks_) ||
                         ssh_options_set(S, SSH_OPTIONS_FD, &Next.local_.fd_))
                    return HC_SSH_LINK;
                ssh_set_counters(S, &Next.socket_, I + 1 == Count ? &packets_ : nullptr);
                // libssh changes the socket mode on its first POLLOUT. Winsock forbids
                // that while WSAEventSelect is armed.
                auto Initial = ssh_connect(S);
                if (!Next.local_.watch() ||
                    (Initial != SSH_OK && (Initial != SSH_AGAIN || retry([&] { return ssh_connect(S); }) != SSH_OK)))
                    return HC_SSH_LINK;
                if (callbacks_->connected)
                    callbacks_->connected(callbacks_->context, bytes(Address.c_str()), bytes(ssh_get_serverbanner(S)));
                if (!key(S, I))
                    return HC_SSH_HOST;
                if (!callbacks_->authenticate(callbacks_->context, I, this))
                    return HC_SSH_AUTH;
            }
            return HC_SSH_OK;
        }
        int command(HcSshBytes Cmd, HcSshBytes *Result, uint32_t *Exit)
        {
            if (hops_.empty())
                return HC_SSH_LINK;
            Channel C(ssh_channel_new(hops_.back()->ssh_), ssh_channel_free);
            if (!C || retry([&] { return ssh_channel_open_session(C.get()); }) != SSH_OK)
                return HC_SSH_LINK;
            if (!Result)
            {
                ssh_channel_close(C.get());
                return HC_SSH_OK;
            }
            if (!Cmd.data || !Cmd.size || Cmd.size > 4096 || memchr(Cmd.data, 0, Cmd.size))
                return HC_SSH_LIMIT;
            std::string Command(Cmd.data, Cmd.size);
            output_.clear();
            if (retry([&] { return ssh_channel_request_exec(C.get(), Command.c_str()); }) != SSH_OK)
                return HC_SSH_LINK;
            auto End = Clock::now() + 30s;
            const bool Service = callbacks_->serviceFiles;
            // File commands watch stdin to stop when we close the channel early.
            if (!Service)
                ssh_channel_send_eof(C.get());
            for (;;)
            {
                if (stopped())
                    return HC_SSH_CANCEL;
                if (Service)
                {
                    callbacks_->serviceFiles(callbacks_->serviceContext);
                    End = Clock::now() + 30s;
                }
                if (!pump() || Clock::now() >= End)
                    return HC_SSH_LINK;
                bool Progress = false;
                for (int Stream : {0, 1})
                {
                    char B[16384];
                    int N = ssh_channel_read_nonblocking(C.get(), B, sizeof B, Stream);
                    if (N == SSH_ERROR)
                        return HC_SSH_LINK;
                    if (N > 0)
                    {
                        if (output_.size() + N > 524288)
                            return HC_SSH_LIMIT;
                        output_.append(B, N);
                        Progress = true;
                    }
                }
                if (!Progress && ssh_channel_is_eof(C.get()))
                    break;
                if (Progress)
                    End = Clock::now() + 30s;
                if (!Progress)
                {
                    auto Until = Service ? Clock::now() + 50ms : End;
                    if (!wait(Until) && (!Service || stopped() || Clock::now() < Until))
                        return stopped() ? HC_SSH_CANCEL : HC_SSH_LINK;
                }
            }
            *Result = {output_.data(), uint32_t(output_.size())};
            *Exit = UINT32_MAX;
            ssh_channel_get_exit_state(C.get(), Exit, nullptr, nullptr);
            ssh_channel_close(C.get());
            return HC_SSH_OK;
        }
        // Without a shell nobody reads the socket. A closed link would stay unnoticed until the next probe,
        // and a server that asks whether we are alive would give up on us.
        int idle(ssh_session S, HcSshShell &R)
        {
            // Never opened. It only makes libssh read what has arrived.
            const Channel Ear(ssh_channel_new(S), ssh_channel_free);
            const auto End = Clock::now() + std::chrono::milliseconds(R.count);
            auto Received = [&] {
                uint64_t Sum = 0;
                for (auto &H : hops_)
                    Sum += H->socket_.in_bytes;
                return Sum;
            };
            // Some events bring no input. Many in a row would become a busy loop.
            for (int Empty = 0; Empty < 8;)
            {
                const auto Before = Received();
                if (!Ear || !pump() || ssh_channel_poll(Ear.get(), 0) == SSH_ERROR || Shells::lost(S) || !pump())
                    return HC_SSH_LINK;
                Empty = Received() == Before ? Empty + 1 : 0;
                if (!wait(End))
                    return HC_SSH_OK;
            }
            R.state = HC_SHELL_DOUBT;
            return HC_SSH_OK;
        }
        int shell(HcSshShell &R)
        {
            if (hops_.empty())
                return HC_SSH_LINK;
            auto S = hops_.back()->ssh_;
            struct Mode
            {
                ssh_session ssh_;
                int blocking_ = ssh_is_blocking(ssh_);
                explicit Mode(ssh_session V) : ssh_(V) { ssh_set_blocking(ssh_, 0); }
                ~Mode() { ssh_set_blocking(ssh_, blocking_); }
            } Restore(S);
            if (R.op == HC_SHELL_WAIT)
            {
                if (shells_.list_.empty())
                    return idle(S, R);
                // Reading one shell may take packets of another off the socket. The socket does not
                // announce them again, so every shell gets one more look before the wait.
                if (std::exchange(seen_, packets_.in_packets) != packets_.in_packets)
                    return HC_SSH_OK;
                auto End = Clock::now() + std::chrono::milliseconds(R.count);
                if (shells_.watched(End))
                    wait(End);
                else if (callbacks_->wake)
                    WaitForSingleObject(callbacks_->wake, R.count);
                return HC_SSH_OK;
            }
            // During a file request its relay thread owns the ancestor sessions.
            const bool Alone = !files_.depth_;
            if (Alone && !pump())
                return HC_SSH_LINK;
            int Result = HC_SSH_LIMIT;
            R.exit = UINT32_MAX;
            R.count = 0;
            if (R.op == HC_SHELL_OPEN)
                Result = shells_.open(S, R);
            else if (auto I = shells_.list_.find(R.id); I != shells_.list_.end())
            {
                auto &P = *I->second;
                if (R.op == HC_SHELL_READ && (R.data.data || !R.data.size))
                    Result = shells_.read(S, P, R);
                else if (R.op == HC_SHELL_WRITE && R.data.data && R.data.size)
                    Result = shells_.write(S, P, R);
                else if (R.op == HC_SHELL_RESIZE)
                    Result = shells_.resize(P, R);
                else if (R.op == HC_SHELL_CLOSE)
                {
                    shells_.list_.erase(I);
                    Result = HC_SSH_OK;
                }
            }
            return Alone && !pump() ? HC_SSH_LINK : Result;
        }
    };
    void *create()
    {
        try
        {
            return new Engine;
        }
        catch (...)
        {
            return nullptr;
        }
    }
    void release(void *E)
    {
        delete static_cast<Engine *>(E);
    }
    template <class F> int invoke(void *E, const HcSshCallbacks *C, F Call)
    {
        if (!E || !C || C->size != sizeof *C || !C->cancelled)
            return HC_SSH_LIMIT;
        auto &A = *static_cast<Engine *>(E);
        A.callbacks_ = C;
        try
        {
            return Call(A);
        }
        catch (...)
        {
            return HC_SSH_LINK;
        }
    }
    int open(void *E, const HcSshHop *H, uint32_t N, const HcSshCallbacks *C)
    {
        if (!H || !C || !C->hostKey || !C->authenticate)
            return HC_SSH_LIMIT;
        return invoke(E, C, [&](Engine &A) { return A.open(H, N); });
    }
    int exec(void *E, HcSshBytes B, const HcSshCallbacks *C, HcSshBytes *Out, uint32_t *Exit)
    {
        if (!Out || !Exit)
            return HC_SSH_LIMIT;
        return invoke(E, C, [&](Engine &A) { return A.command(B, Out, Exit); });
    }
    struct Sensitive
    {
        std::vector<char> value_;
        explicit Sensitive(size_t Size) : value_(Size + 1, 0) {}
        ~Sensitive() { SecureZeroMemory(value_.data(), value_.size()); }
    };
    int auth(void *E, uint32_t Method, HcSshBytes Path, HcSshBytes Secret)
    try
    {
        if (!E || Secret.size > 8192 || (!Secret.data && Secret.size))
            return HC_SSH_AUTH;
        auto &A = *static_cast<Engine *>(E);
        if (A.hops_.empty())
            return HC_SSH_AUTH;
        auto S = A.hops_.back()->ssh_;
        Sensitive Input(Secret.size);
        if (Secret.size)
            memcpy(Input.value_.data(), Secret.data, Secret.size);
        int R = SSH_AUTH_ERROR;
        if (Method == HC_SSH_NONE)
            R = A.retry([&] { return ssh_userauth_none(S, nullptr); }, SSH_AUTH_AGAIN);
        if (Method == HC_SSH_AGENT)
        {
            // libssh's named-pipe agent uses synchronous ReadFile/WriteFile.
            // Only cancel the owner thread's I/O. No second thread enters libssh.
            auto Owner = OpenThread(THREAD_TERMINATE, FALSE, GetCurrentThreadId());
            if (!Owner)
                return HC_SSH_AUTH;
            std::atomic_bool Expired = false;
            {
                std::jthread Guard([&](std::stop_token Stop) {
                    auto End = Clock::now() + 60s;
                    while (!Stop.stop_requested())
                    {
                        if (Clock::now() >= End || A.stopped())
                        {
                            Expired = true;
                            CancelSynchronousIo(Owner);
                        }
                        Sleep(10);
                    }
                });
                R = A.retry([&] { return Expired ? SSH_AUTH_ERROR : ssh_userauth_agent(S, nullptr); }, SSH_AUTH_AGAIN, 60s);
            }
            CloseHandle(Owner);
        }
        if (Method == HC_SSH_KEY)
        {
            if (!Path.data || !Path.size || Path.size > 32768)
                return HC_SSH_AUTH;
            std::wstring File(Path.size, 0);
            auto Length =
                MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Path.data, Path.size, File.data(), int(File.size()));
            if (Length < 3 || File[1] != ':')
                return HC_SSH_AUTH;
            File.resize(Length);
            HANDLE H = CreateFileW(File.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                   FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (H == INVALID_HANDLE_VALUE)
                return HC_SSH_AUTH;
            DWORD Size = GetFileSize(H, nullptr), Read = 0;
            Sensitive Bytes(Size <= 1048576 ? Size : 0);
            bool Ok = Size && Size <= 1048576 && ReadFile(H, Bytes.value_.data(), Size, &Read, nullptr) && Read == Size;
            CloseHandle(H);
            if (!Ok || memchr(Bytes.value_.data(), 0, Size))
                return HC_SSH_AUTH;
            ssh_key K = nullptr;
            if (ssh_pki_import_privkey_base64(Bytes.value_.data(), Input.value_.data(), nullptr, nullptr, &K) != SSH_OK)
                return HC_SSH_NEED_KEY;
            R = A.retry([&] { return ssh_userauth_publickey(S, nullptr, K); }, SSH_AUTH_AGAIN);
            ssh_key_free(K);
        }
        if (Method == HC_SSH_PASSWORD)
            R = A.retry([&] { return ssh_userauth_password(S, nullptr, Input.value_.data()); }, SSH_AUTH_AGAIN);
        if (Method == HC_SSH_INTERACTIVE && A.callbacks_->respond)
        {
            for (int Round = 0; Round < 16; ++Round)
            {
                R = A.retry([&] { return ssh_userauth_kbdint(S, nullptr, nullptr); }, SSH_AUTH_AGAIN);
                if (R != SSH_AUTH_INFO)
                    break;
                int Count = ssh_userauth_kbdint_getnprompts(S);
                if (Count < 0 || Count > 16)
                    return HC_SSH_AUTH;
                for (int I = 0; I < Count; ++I)
                {
                    char Echo = 0;
                    auto Text = ssh_userauth_kbdint_getprompt(S, I, &Echo);
                    Sensitive Response(8192);
                    if (!Text || strlen(Text) > 4096 ||
                        !A.callbacks_->respond(A.callbacks_->context, uint32_t(A.hops_.size() - 1), bytes(Text),
                                               bytes(ssh_userauth_kbdint_getname(S)),
                                               bytes(ssh_userauth_kbdint_getinstruction(S)), Echo, I + 1, Count,
                                               Response.value_.data(), 8192))
                        return HC_SSH_CANCEL;
                    if (ssh_userauth_kbdint_setanswer(S, I, Response.value_.data()) != SSH_OK)
                        return HC_SSH_AUTH;
                }
            }
        }
        if (R == SSH_AUTH_SUCCESS)
            return HC_SSH_OK;
        if (R == SSH_AUTH_PARTIAL)
            return HC_SSH_PARTIAL;
        return A.stopped() ? HC_SSH_CANCEL : HC_SSH_AUTH;
    }
    catch (...)
    {
        return HC_SSH_LINK;
    }
    uint32_t methods(void *E)
    {
        if (!E || static_cast<Engine *>(E)->hops_.empty())
            return 0;
        auto Mask = ssh_userauth_list(static_cast<Engine *>(E)->hops_.back()->ssh_, nullptr);
        return ((Mask & SSH_AUTH_METHOD_PUBLICKEY) ? (1U << HC_SSH_AGENT) | (1U << HC_SSH_KEY) : 0U) |
               ((Mask & SSH_AUTH_METHOD_PASSWORD) ? (1U << HC_SSH_PASSWORD) : 0U) |
               ((Mask & SSH_AUTH_METHOD_INTERACTIVE) ? (1U << HC_SSH_INTERACTIVE) : 0U);
    }
    int file(void *P, HcSftpRequest *R, const HcSshCallbacks *C)
    {
        if (!P || !R || !C || C->size != sizeof(*C) || !C->cancelled)
            return SSH_FX_BAD_MESSAGE;
        auto &E = *static_cast<Engine *>(P);
        if (E.hops_.empty())
            return SSH_FX_NO_CONNECTION;
        auto &H = *E.hops_.back();
        auto S = H.ssh_;
        auto Outer = E.files_.depth_++ == 0;
        struct Restore
        {
            Files &files_;
            ssh_session ssh_;
            bool outer_;
            ~Restore()
            {
                --files_.depth_;
                if (outer_)
                    ssh_set_blocking(ssh_, 0);
            }
        } Guard{E.files_, S, Outer};
        try
        {
            Signal Done;
            std::jthread Relay;
            if (Outer)
            {
                ssh_set_blocking(S, 1);
                // Only the destination session enters blocking libssh SFTP.
                // Ancestor sessions remain owned by the relay until it joins.
                if (E.hops_.size() > 1)
                    Relay = std::jthread([&] {
                        while (WaitForSingleObject(Done.event_, 0) == WAIT_TIMEOUT)
                        {
                            HANDLE Events[34]{Done.event_};
                            DWORD N = 1;
                            bool Moved = false, Full = false;
                            Socket *Sockets[34]{};
                            for (auto &A : E.hops_)
                            {
                                if (!A->pump())
                                {
                                    shutdown(H.local_.fd_, SD_BOTH);
                                    return;
                                }
                                Moved |= A->moved_;
                                Full |= A.get() != &H && (ssh_get_poll_flags(A->ssh_) & SSH_WRITE_PENDING);
                                for (auto Socket : {&A->local_, &A->remote_})
                                {
                                    if (Socket->fd_ == INVALID_SOCKET || Socket == &H.local_)
                                        continue;
                                    Sockets[N] = Socket;
                                    Events[N++] = Socket->event_;
                                }
                            }
                            if (Moved)
                                continue;
                            auto W = WaitForMultipleObjects(N, Events, FALSE, Full ? 10 : INFINITE);
                            if (W == WAIT_TIMEOUT)
                                continue;
                            if (!W || W >= N)
                                return;
                            WSANETWORKEVENTS Net{};
                            WSAEnumNetworkEvents(Sockets[W]->fd_, Events[W], &Net);
                        }
                    });
            }
            struct Finish
            {
                HANDLE done_;
                ~Finish() { SetEvent(done_); }
            };
            Finish StopRelay{Done.event_};
            // Short requests normally finish without running a timeout callback.
            struct Watch
            {
                HANDLE done_, wake_;
                SOCKET socket_;
                HcSftpRequest *request_;
                HANDLE wait_ = nullptr;
                static void CALLBACK expired(void *Data, BOOLEAN TimedOut)
                {
                    auto &W = *static_cast<Watch *>(Data);
                    HANDLE Events[]{W.done_, W.wake_};
                    while (TimedOut && W.request_->idleRemaining)
                    {
                        auto Left = W.request_->idleRemaining(W.request_->context);
                        if (Left <= 0) break;
                        auto Result = WaitForMultipleObjects(W.wake_ ? 2 : 1, Events, FALSE, DWORD(Left));
                        if (Result == WAIT_OBJECT_0) return;
                        TimedOut = Result == WAIT_TIMEOUT;
                    }
                    if (WaitForSingleObject(W.done_, 0) != WAIT_OBJECT_0) shutdown(W.socket_, SD_BOTH);
                }
                ~Watch()
                {
                    SetEvent(done_);
                    if (wait_) UnregisterWaitEx(wait_, INVALID_HANDLE_VALUE);
                }
            } Timer{Done.event_, C->wake, H.local_.fd_, R};
            if (!RegisterWaitForSingleObject(&Timer.wait_, C->wake ? C->wake : Done.event_, Watch::expired, &Timer,
                                             budget(C, GetTickCount64() + 30000), WT_EXECUTEONLYONCE))
                return SSH_FX_CONNECTION_LOST;
            int Status = E.files_.run(S, *R);
            auto Channel = E.files_.session_ ? E.files_.session_->channel : nullptr;
            if (!ssh_is_connected(S) || (Channel && (!ssh_channel_is_open(Channel) || ssh_channel_is_eof(Channel))) ||
                (Status && ssh_get_error_code(S) == SSH_FATAL))
                return SSH_FX_CONNECTION_LOST;
            return Status;
        }
        catch (...)
        {
            return SSH_FX_CONNECTION_LOST;
        }
    }
    int shell(void *E, HcSshShell *R, const HcSshCallbacks *C)
    {
        if (!E || !R)
            return HC_SSH_LIMIT;
        // Runs between the pieces of a file request or an exec, which still need their own callbacks.
        auto &A = *static_cast<Engine *>(E);
        const auto Outer = A.callbacks_;
        const auto Result = invoke(E, C, [&](Engine &) { return A.shell(*R); });
        A.callbacks_ = Outer;
        return Result;
    }
    int probe(void *E, const HcSshCallbacks *C)
    {
        return invoke(E, C, [&](Engine &A) { return A.command({}, nullptr, nullptr); });
    }
} // namespace
extern "C" __declspec(dllexport) const HcSshApi *HcSshGetApi(uint32_t Version, uint32_t Size)
{
    struct Runtime
    {
        bool ready_ = ssh_init() == SSH_OK;
        ~Runtime()
        {
            if (ready_)
                ssh_finalize();
        }
    };
    static Runtime Library;
    if (!Library.ready_)
        return nullptr;
    static const HcSshApi Api{HC_SSH_ABI, sizeof(HcSshApi), create, release, open, exec, auth, methods, probe, file, shell};
    return Version == Api.version && Size == Api.size ? &Api : nullptr;
}
