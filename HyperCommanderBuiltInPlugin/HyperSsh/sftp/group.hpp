// Only complete rounds run here. libssh must never see a reply for a raw request.
struct Round
{
    sftp_session session_;
    std::string requests_;
    std::vector<std::string> replies_;
    uint32_t first_ = 0;

    size_t send(char Op, const std::string &Args)
    {
        auto Id = ++session_->id_counter;
        if (replies_.empty()) first_ = Id;
        requests_ += field(std::string(1, Op) + word(Id) + Args);
        replies_.emplace_back();
        return replies_.size() - 1;
    }
    static uint32_t number(const char *Data)
    {
        uint32_t Value;
        memcpy(&Value, Data, 4);
        return ntohl(Value);
    }
    bool receive()
    {
        auto C = session_->channel;
        if (ssh_channel_write(C, requests_.data(), uint32_t(requests_.size())) != requests_.size())
            return false;
        auto Read = [&](char *Data, uint32_t N) {
            while (N)
            {
                auto Got = ssh_channel_read(C, Data, N, 0);
                if (Got <= 0) return false;
                N -= Got;
                Data += Got;
            }
            return true;
        };
        for (size_t I = 0; I < replies_.size(); ++I)
        {
            char Header[9];
            if (!Read(Header, sizeof Header)) return false;
            auto Size = number(Header);
            auto Index = number(Header + 5) - first_;
            if (Size < 9 || Size > 65536 || Index >= replies_.size() || !replies_[Index].empty()) return false;
            auto &Reply = replies_[Index];
            Reply.resize(Size - 4);
            Reply[0] = Header[4];
            if (!Read(Reply.data() + 1, Size - 5)) return false;
        }
        return true;
    }
    int status(size_t I) const
    {
        auto &R = replies_[I];
        if (R[0] != SSH_FXP_STATUS) return SSH_FX_BAD_MESSAGE;
        auto Code = number(R.data() + 1);
        return Code <= 31 ? int(Code) : SSH_FX_FAILURE;
    }
    bool attributes(size_t I, HcSftpEntry &E) const
    {
        const auto &R = replies_[I];
        if (R[0] != SSH_FXP_ATTRS) return false;
        E.flags = number(R.data() + 1);
        if ((E.flags & 5) != 5 || (E.flags & ~15u)) return false;
        auto Owner = E.flags & 2;
        if (R.size() != 17 + (Owner ? 8 : 0) + (E.flags & 8 ? 8 : 0)) return false;
        E.length = (uint64_t(number(R.data() + 5)) << 32) | number(R.data() + 9);
        if (Owner)
        {
            E.uid = number(R.data() + 13);
            E.gid = number(R.data() + 17);
        }
        E.mode = number(R.data() + (Owner ? 21 : 13));
        if ((E.mode & 0170000) != 0100000) return false;
        E.type = SSH_FILEXFER_TYPE_REGULAR;
        if (E.flags & 8) E.mtime = number(R.data() + R.size() - 4);
        return true;
    }
};
int raw(char Kind, std::string Args)
{
    auto S = session_.get();
    if (depth_ != 1 || sftp_server_version(S) != 3)
        return SSH_FX_OP_UNSUPPORTED;
    Round Calls{S};
    Calls.send(Kind, Args);
    if (!Calls.receive() || Calls.replies_[0][0] != SSH_FXP_STATUS) return SSH_FX_CONNECTION_LOST;
    return Calls.status(0);
}
// OPEN, CLOSE and attributes have no asynchronous libssh client API. Keep one
// SFTP channel so a small copy works even with a one-session server.
int group(HcSftpGroup &Group)
{
    auto &Q = Group.request;
    auto S = session_.get();
    const bool Upload = Q.op == HC_SFTP_STAGE_GROUP;
    if (depth_ != 1 || sftp_server_version(S) != 3 || !Group.items || Q.count < 2 || Q.count > 16 ||
        (!Upload && !Group.accept)) return SSH_FX_OP_UNSUPPORTED;
    auto Valid = [](HcSshBytes B) { return B.data && B.size && B.size <= 32768 && !memchr(B.data, 0, B.size); };
    auto Path = [](HcSshBytes B) { return field({B.data, B.size}); };
    auto Rows = Group.items;
    Round Check{S}, Open{S}, Data{S}, Finish{S};
    for (unsigned I = 0; I < Q.count; ++I)
    {
        auto &Item = Rows[I];
        if (!Valid(Item.path) || (Upload && !Valid(Item.stage)) || Item.size > 32768 ||
            Item.size > (Upload ? writeSize_ : readSize_) || (Item.size && !Item.data))
            return SSH_FX_OP_UNSUPPORTED;
        Check.send(SSH_FXP_LSTAT, Path(Item.path));
    }
    if (!Check.receive()) return SSH_FX_CONNECTION_LOST;
    std::array<std::optional<size_t>, 16> Handles{};
    for (unsigned I = 0; I < Q.count; ++I)
    {
        auto &Item = Rows[I];
        if (Upload)
        {
            if (Check.status(I) != SSH_FX_NO_SUCH_FILE)
            {
                HcSftpEntry Existing{};
                if (Check.attributes(I, Existing)) Item.attributes = Existing;
                continue;
            }
            Handles[I] = Open.send(SSH_FXP_OPEN, Path(Item.stage) + word(SSH_FXF_WRITE | SSH_FXF_CREAT | SSH_FXF_EXCL) +
                                    word(SSH_FILEXFER_ATTR_PERMISSIONS) + word(0666));
        }
        else
        {
            if (!Check.attributes(I, Item.attributes) || Item.attributes.length != Item.size ||
                !Group.accept(Q.context, I, &Item.attributes)) continue;
            Handles[I] = Open.send(SSH_FXP_OPEN, Path(Item.path) + word(SSH_FXF_READ) + word(0));
        }
    }
    if (Q.advanced) Q.advanced(Q.context);
    if (Open.replies_.empty()) return SSH_FX_OK;
    if (!Open.receive()) return SSH_FX_CONNECTION_LOST;
    const bool Flush = Upload && !(Q.flags & 1) && sftp_extension_supported(S, "fsync@openssh.com", "1");
    struct Pending { size_t start_, close_, stat_; };
    std::array<Pending, 16> PendingRows{};
    unsigned Accepted = 0, Refused = 0;
    for (unsigned I = 0; I < Q.count; ++I)
    {
        auto &Item = Rows[I];
        if (!Handles[I]) continue;
        auto Index = *Handles[I];
        const auto &Reply = Open.replies_[Index];
        if (Reply[0] == SSH_FXP_STATUS)
        {
            if (Accepted && Open.status(Index) == SSH_FX_FAILURE) ++Refused;
            continue;
        }
        ++Accepted;
        Refused = 0;
        if (Reply[0] != SSH_FXP_HANDLE || Reply.size() > 261 || Round::number(Reply.data() + 1) != Reply.size() - 5)
            return SSH_FX_CONNECTION_LOST;
        auto Handle = Reply.substr(1);
        auto &P = PendingRows[I];
        Item.created = 1;
        P.start_ = Data.replies_.size();
        if (Upload)
        {
            if (Item.size) Data.send(SSH_FXP_WRITE, Handle + wide(0) + field({Item.data, Item.size}));
            if (Item.setTime) Data.send(SSH_FXP_FSETSTAT, Handle + word(8) + word(Item.mtime) + word(Item.mtime));
            if (Flush) Data.send(char(SSH_FXP_EXTENDED), field("fsync@openssh.com") + Handle);
        }
        else
        {
            Data.send(SSH_FXP_FSTAT, Handle);
            if (Item.size) Data.send(SSH_FXP_READ, Handle + wide(0) + word(Item.size));
            Data.send(SSH_FXP_FSTAT, Handle);
        }
        P.close_ = Data.send(SSH_FXP_CLOSE, Handle);
    }
    // One failed file says nothing about the server's handle limit.
    if (Refused >= 2 && Accepted + Refused == Open.replies_.size()) Q.flags |= Accepted << 1;
    if (Data.replies_.empty()) return SSH_FX_OK;
    if (!Data.receive()) return SSH_FX_CONNECTION_LOST;
    if (Q.advanced) Q.advanced(Q.context);
    // A round owns a contiguous interval of request IDs.
    if (Upload)
    {
        for (unsigned I = 0; I < Q.count; ++I)
            if (Rows[I].created) PendingRows[I].stat_ = Finish.send(SSH_FXP_LSTAT, Path(Rows[I].stage));
        if (!Finish.receive()) return SSH_FX_CONNECTION_LOST;
    }
    for (unsigned I = 0; I < Q.count; ++I)
    {
        auto &Item = Rows[I];
        if (!Item.created) continue;
        const auto &P = PendingRows[I];
        if (Upload)
        {
            bool Ok = Finish.attributes(P.stat_, Item.attributes) && Item.attributes.length == Item.size;
            for (auto J = P.start_; J <= P.close_; ++J) Ok &= Data.status(J) == SSH_FX_OK;
            Item.ready = Ok;
        }
        else
        {
            if (Data.status(P.close_) || !Data.attributes(P.start_, Item.attributes) || !Group.accept(Q.context, I, &Item.attributes) ||
                !Data.attributes(P.close_ - 1, Item.attributes) || !Group.accept(Q.context, I, &Item.attributes)) continue;
            if (Item.size)
            {
                const auto &Reply = Data.replies_[P.start_ + 1];
                if (Reply[0] != SSH_FXP_DATA || Reply.size() != 5 + Item.size || Round::number(Reply.data() + 1) != Item.size)
                    continue;
                memcpy(Item.data, Reply.data() + 5, Item.size);
            }
            Item.ready = 1;
        }
    }
    return SSH_FX_OK;
}
int publish(HcSftpRequest &Q, const std::string &From, const std::string &To)
{
    auto S = session_.get();
    if (depth_ != 1 || sftp_server_version(S) != 3 || !Q.accept || !Q.entry || To.empty())
        return SSH_FX_OP_UNSUPPORTED;
    Round Check{S};
    Check.send(SSH_FXP_LSTAT, field(From));
    Check.send(SSH_FXP_LSTAT, field(To));
    if (!Check.receive()) return SSH_FX_CONNECTION_LOST;
    HcSftpEntry Stage{};
    if (Check.status(1) != SSH_FX_NO_SUCH_FILE || !Check.attributes(0, Stage) || !Q.accept(Q.context, &Stage)) return 100;
    // V3 RENAME never replaces a destination that appeared after LSTAT.
    Round Publish{S};
    Publish.send(SSH_FXP_RENAME, field(From) + field(To));
    Publish.send(SSH_FXP_LSTAT, field(To));
    if (!Publish.receive() || Publish.replies_[0][0] != SSH_FXP_STATUS) return SSH_FX_CONNECTION_LOST;
    auto Status = Publish.status(0);
    HcSftpEntry Target{};
    if (!Status && Publish.attributes(1, Target)) Q.entry(Q.context, &Target);
    return Status;
}
