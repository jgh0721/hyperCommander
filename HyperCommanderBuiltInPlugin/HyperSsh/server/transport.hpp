#pragma once
#include "peer.h"
#include <string_view>
#include <array>

namespace peer
{
inline constexpr std::array Names{"hc-control-v1", "hc-data-v1", "hc-index-v1", "hc-terminal-v1", "hc-address-v1"};
inline bool known(const char* Name)
{
    return Name && std::find(Names.begin(), Names.end(), std::string_view(Name)) != Names.end();
}

inline std::string identifier(ssh_session S)
{
    using Accessor = size_t(*)(ssh_session, unsigned char*, size_t);
    static auto Read = reinterpret_cast<Accessor>(GetProcAddress(GetModuleHandleW(L"ssh.dll"), "hc_ssh_session_id"));
    unsigned char Hash[64];
    auto N = Read ? Read(S, Hash, sizeof Hash) : 0;
    return N >= 32 && N <= sizeof Hash ? std::string(reinterpret_cast<const char*>(Hash), N) : std::string();
}

inline std::string publicKey(ssh_key Key)
{
    char* Text{};
    if (!Key || ssh_key_type(Key) != SSH_KEYTYPE_ED25519 || ssh_pki_export_pubkey_base64(Key, &Text) != SSH_OK) return {};
    std::string Value(Text);
    ssh_string_free_char(Text);
    return Value;
}

struct Session
{
    ssh_counter_struct traffic_{};
    ssh_session ssh_ = ssh_new();
    SOCKET clientSocket_ = INVALID_SOCKET;
    std::vector<ssh_channel> channels_;
    std::string id_;
    ~Session()
    {
        for (auto C : channels_) ssh_channel_free(C);
        if (ssh_) {
            ssh_disconnect(ssh_);
            ssh_free(ssh_);
        }
        // libssh leaves sockets supplied via SSH_OPTIONS_FD with the caller.
        if (clientSocket_ != INVALID_SOCKET) closesocket(clientSocket_);
    }
    bool Configure()
    {
        bool Off = false;
        long Timeout = 15;
        return ssh_ && !ssh_options_set(ssh_, SSH_OPTIONS_PROCESS_CONFIG, &Off)
            && !ssh_options_set(ssh_, SSH_OPTIONS_TIMEOUT, &Timeout);
    }
};
int serve(uintptr_t Socket, const char* Key, HcPeerCallback Callback, void* Context);
}
