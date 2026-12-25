#pragma once
struct Key
{
    QByteArray priv_, pub_;
    ssh_key key_{};
    ~Key() { Frame::Wipe(priv_); SSH(ssh_key_free)(key_); }
    bool Make()
    {
        char* Text{};
        if (SSH(ssh_pki_generate)(SSH_KEYTYPE_ED25519, 0, &key_)
            || SSH(ssh_pki_export_privkey_base64)(key_, nullptr, nullptr, nullptr, &Text)) return false;
        priv_ = Text;
        SecureZeroMemory(Text, strlen(Text));
        SSH(ssh_string_free_char)(Text);
        if (SSH(ssh_pki_export_pubkey_base64)(key_, &Text)) return false;
        pub_ = Text;
        SSH(ssh_string_free_char)(Text);
        return true;
    }
};
