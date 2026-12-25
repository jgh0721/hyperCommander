#include "stdafx.h"
#include "server/transport.hpp"

namespace peer
{
namespace
{
thread_local HcPeerFailure LastFailure = HcOffline;

bool pair(Session& C, const std::string& Host, HcPeerCallback Callback, void* Context)
{
    auto S = C.ssh_;
    std::vector<char> Buffer(90000);
    for (int Round = 0; Round < 3; ++Round) {
        if (ssh_userauth_kbdint(S, "hc_pair", nullptr) != SSH_AUTH_INFO || ssh_userauth_kbdint_getnprompts(S) != 1)
            return false;
        auto Name = ssh_userauth_kbdint_getname(S);
        char Echo = 1;
        auto Prompt = ssh_userauth_kbdint_getprompt(S, 0, &Echo);
        if (!Name || strcmp(Name, "hc_pair") || !Prompt || Echo || strlen(Prompt) >= Buffer.size()) return false;
        if (Round == 2) return !strcmp(Prompt, "staged");
        if (!Round && strcmp(Prompt, "start")) return false;
        int N = Callback(Context, Round ? HcClientConfirm : HcClientStart, 0, C.id_.data(), int(C.id_.size()),
            Host.c_str(), Prompt, int(strlen(Prompt)), Buffer.data(), int(Buffer.size() - 1));
        if (N <= 0 || N >= int(Buffer.size())) return false;
        Buffer[N] = 0;
        if (ssh_userauth_kbdint_setanswer(S, 0, Buffer.data()) != SSH_OK) return false;
    }
    return false;
}

void* connectPeer(uintptr_t Socket, const char* Pin, const char* User, const char* Key, HcPeerCallback Pair, void* Context)
{
    LastFailure = HcOffline;
    auto C = std::make_unique<Session>();
    auto S = C->ssh_;
    C->clientSocket_ = Socket;
    if (Socket == INVALID_SOCKET || (!Pair && (!Pin || !Key || !User))
        || !C->Configure() || ssh_options_set(S, SSH_OPTIONS_FD, &Socket)) return nullptr;
    ssh_set_counters(S, &C->traffic_, nullptr);
    if (ssh_options_set(S, SSH_OPTIONS_HOST, "hc-peer") || ssh_options_set(S, SSH_OPTIONS_USER, Pair ? "hc_pair" : User)
        || ssh_connect(S) != SSH_OK) return nullptr;
    ssh_key Server{};
    if (ssh_get_server_publickey(S, &Server) != SSH_OK) return nullptr;
    auto Host = publicKey(Server);
    ssh_key_free(Server);
    C->id_ = identifier(S);
    if (Host.empty() || C->id_.empty()) return nullptr;
    if (Pair) {
        if (!pair(*C, Host, Pair, Context)) return nullptr;
        return C.release(); // Staged only. No authentication on this transport.
    }
    ssh_key Identity{};
    if (Host != Pin) {
        LastFailure = HcKeyChanged;
        return nullptr;
    }
    if (ssh_pki_import_privkey_base64(Key, nullptr, nullptr, nullptr, &Identity)) return nullptr;
    auto Auth = ssh_userauth_publickey(S, User, Identity);
    if (Auth == SSH_AUTH_DENIED || Auth == SSH_AUTH_PARTIAL) LastFailure = HcRevoked;
    const bool Ok = Auth == SSH_AUTH_SUCCESS;
    ssh_key_free(Identity);
    return Ok ? C.release() : nullptr;
}

int generate(char* Secret, int SecretSize, char* Public, int PublicSize)
{
    ssh_key Key{};
    if (!Secret || !Public || ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &Key) != SSH_OK) return 0;
    auto Pin = publicKey(Key);
    char* Text{};
    auto Status = ssh_pki_export_privkey_base64(Key, nullptr, nullptr, nullptr, &Text);
    ssh_key_free(Key);
    if (Status != SSH_OK || !Text) return 0;
    auto Size = strlen(Text);
    bool Ok = Size && !Pin.empty() && SecretSize > 0 && Size < size_t(SecretSize)
        && PublicSize > 0 && Pin.size() < size_t(PublicSize);
    if (Ok) {
        memcpy(Secret, Text, Size + 1);
        memcpy(Public, Pin.c_str(), Pin.size() + 1);
    }
    SecureZeroMemory(Text, Size);
    ssh_string_free_char(Text);
    return Ok;
}

int open(void* Handle, const char* Name)
{
    auto& C = *static_cast<Session*>(Handle);
    if (!known(Name) || C.channels_.size() >= 16) return -1;
    auto Channel = ssh_channel_new(C.ssh_);
    if (!Channel) return -1;
    if (ssh_channel_open_session(Channel) || ssh_channel_request_subsystem(Channel, Name)) {
        ssh_channel_free(Channel);
        return -1;
    }
    C.channels_.push_back(Channel);
    return int(C.channels_.size()) - 1;
}

int send(void* Handle, int Index, const char* Bytes, int Size)
{
    auto& C = *static_cast<Session*>(Handle);
    if (size_t(Index) >= C.channels_.size() || !Bytes || Size < 1 || Size > 1048616) return -1;
    return ssh_channel_write(C.channels_[Index], Bytes, Size);
}

int receive(void* Handle, int Index, char* Bytes, int Size, int Timeout)
{
    auto& C = *static_cast<Session*>(Handle);
    if (size_t(Index) >= C.channels_.size() || !Bytes || Size < 1 || Timeout < 0 || Timeout > 30000) return -1;
    auto Channel = C.channels_[Index];
    auto N = Timeout ? ssh_channel_read_timeout(Channel, Bytes, Size, 0, Timeout)
                     : ssh_channel_read_nonblocking(Channel, Bytes, Size, 0);
    if (N > 0) return N;
    return N == SSH_ERROR || !ssh_is_connected(C.ssh_) || ssh_channel_is_eof(Channel)
        || !ssh_channel_is_open(Channel) ? -1 : 0;
}
}
}

extern "C" __declspec(dllexport) const HcPeerApi* HcPeerGetApi(uint32_t Version, uint32_t Size)
{
    static const HcPeerApi Api{1, sizeof(HcPeerApi), peer::serve, peer::connectPeer, peer::open, peer::send,
        peer::receive, [](void* P) { delete static_cast<peer::Session*>(P); },
        [](void* P) -> uint64_t {
            const auto& Counter = static_cast<peer::Session*>(P)->traffic_;
            return Counter.in_bytes + Counter.out_bytes;
        }, []() -> int { return peer::LastFailure; }, peer::generate};
    return Version == Api.version && Size == Api.size ? &Api : nullptr;
}
