// The libssh rename helper selects posix-rename whenever it is advertised.
// V3 RENAME must instead remain non-replacing for a new destination. Send
// that request and copy-data only at quiescent points on our SFTP channel.
static std::string word(uint32_t N)
{
    N = htonl(N);
    return {reinterpret_cast<char *>(&N), 4};
}
static std::string wide(uint64_t N)
{
    return word(uint32_t(N >> 32)) + word(uint32_t(N));
}
static std::string field(std::string S)
{
    return word(uint32_t(S.size())) + S;
}
static std::string handle(sftp_file F)
{
    return field({static_cast<const char *>(ssh_string_data(F->handle)), ssh_string_len(F->handle)});
}
int raw(char Kind, std::string Args)
{
    auto S = session_.get();
    if (depth_ != 1 || sftp_server_version(S) != 3)
        return SSH_FX_OP_UNSUPPORTED;
    auto Id = word(++S->id_counter);
    auto Packet = field(std::string(1, Kind) + Id + Args);
    auto C = S->channel;
    if (ssh_channel_write(C, Packet.data(), uint32_t(Packet.size())) != Packet.size())
        return SSH_FX_CONNECTION_LOST;
    auto read = [&](char *B, uint32_t N) {
        while (N)
        {
            auto Got = ssh_channel_read(C, B, N, 0);
            if (Got <= 0)
                return false;
            N -= Got;
            B += Got;
        }
        return true;
    };
    uint32_t Size = 0;
    if (!read(reinterpret_cast<char *>(&Size), 4))
        return SSH_FX_CONNECTION_LOST;
    Size = ntohl(Size);
    if (Size < 9 || Size > 65536)
        return SSH_FX_CONNECTION_LOST;
    std::string Reply(Size, 0);
    if (!read(Reply.data(), Size) || Reply[0] != SSH_FXP_STATUS || Reply.compare(1, 4, Id))
        return SSH_FX_CONNECTION_LOST;
    uint32_t Code = 0;
    memcpy(&Code, Reply.data() + 5, 4);
    return int(ntohl(Code));
}
int append(HcSftpRequest &R, sftp_file F)
{
    if (!R.data.data || R.data.size > 4194304 || R.offset > INT64_MAX - R.data.size)
        return SSH_FX_BAD_MESSAGE;
    uint32_t At = 0;
    while (At < R.data.size)
    {
        std::array<Block, 16> Batch;
        unsigned N = 0;
        while (N < Batch.size() && At < R.data.size)
        {
            auto &B = Batch[N++];
            if (sftp_seek64(F, R.offset + At))
                return error();
            auto Sent = sftp_aio_begin_write(F, R.data.data + At, std::min(writeSize_, R.data.size - At), &B.aio_);
            if (Sent <= 0)
                return error();
            B.size_ = uint32_t(Sent);
            At += B.size_;
            // Filling the window can take longer than a shell may wait.
            if (R.advanced)
                R.advanced(R.context);
        }
        if (R.yield)
            R.yield(R.context);
        int Status = SSH_FX_OK;
        for (unsigned I = 0; I < N; ++I)
        {
            auto &B = Batch[I];
            auto Written = sftp_aio_wait_write(&B.aio_);
            if (Written > 0 && R.advanced)
                R.advanced(R.context);
            if (Written != B.size_ && !Status)
                Status = error();
        }
        if (Status)
            return Status;
    }
    return SSH_FX_OK;
}
int mutate(HcSftpRequest &R, const std::string &Path)
{
    auto S = session_.get();
    std::string Other;
    if (R.other.size)
    {
        if (!R.other.data || R.other.size > 32768 || memchr(R.other.data, 0, R.other.size))
            return SSH_FX_BAD_MESSAGE;
        Other.assign(R.other.data, R.other.size);
    }
    auto ok = [&](int Result) { return Result == SSH_OK ? SSH_FX_OK : error(); };
    if (R.op == HC_SFTP_CREATE)
    {
        if (stages_.size() >= 64)
            return SSH_FX_FAILURE;
        const bool Resume = R.flags == 1;
        if (Resume && !R.accept)
            return SSH_FX_BAD_MESSAGE;
        File F(sftp_open(S, Path.c_str(), Resume ? O_WRONLY : O_WRONLY | O_CREAT | O_EXCL, R.mode == 0666 ? 0666 : 0600),
               sftp_close);
        if (!F)
            return error();
        if (Resume)
        {
            Attributes A(sftp_fstat(F.get()), sftp_attributes_free);
            if (!A)
                return error();
            auto E = entry(A.get());
            if (E.type != SSH_FILEXFER_TYPE_REGULAR || !R.accept(R.context, &E))
                return 100;
        }
        R.cursor = next_++;
        stages_.emplace(R.cursor, std::move(F));
        return 0;
    }
    if (R.op == HC_SFTP_WRITE || R.op == HC_SFTP_SYNC || R.op == HC_SFTP_COPY)
    {
        auto I = stages_.find(R.cursor);
        if (I == stages_.end())
            return SSH_FX_INVALID_HANDLE;
        auto F = I->second.get();
        if (R.op == HC_SFTP_WRITE)
            return append(R, F);
        if (R.op == HC_SFTP_COPY)
        {
            if (!sftp_extension_supported(S, "copy-data", "1"))
                return SSH_FX_OP_UNSUPPORTED;
            File Source(sftp_open(S, Other.c_str(), O_RDONLY, 0), sftp_close);
            if (!Source)
                return error();
            return raw(char(SSH_FXP_EXTENDED),
                       field("copy-data") + handle(Source.get()) + wide(0) + wide(0) + handle(F) + wide(0));
        }
        int Result = 0;
        if (R.flags & 8)
        {
            // Set the timestamp on the still-open handle. An unsupported extension
            // or nested AIO request falls back to the checked path-based operation.
            Result = raw(SSH_FXP_FSETSTAT, handle(F) + word(8) + word(R.mtime) + word(R.mtime));
            if (Result == SSH_FX_OP_UNSUPPORTED)
            {
                R.flags &= ~8U;
                Result = 0;
            }
        }
        if (!Result && !(R.flags & 1) && sftp_extension_supported(S, "fsync@openssh.com", "1"))
            Result = ok(sftp_fsync(F));
        auto Closed = ok(sftp_close(I->second.release()));
        stages_.erase(I);
        return Result ? Result : Closed;
    }
    if (R.op == HC_SFTP_MKDIR)
        return ok(sftp_mkdir(S, Path.c_str(), 0755));
    if (R.op == HC_SFTP_REMOVE)
        return ok(R.flags ? sftp_rmdir(S, Path.c_str()) : sftp_unlink(S, Path.c_str()));
    if (R.op == HC_SFTP_RENAME && !Other.empty())
        return raw(SSH_FXP_RENAME, field(Path) + field(Other));
    if (R.op == HC_SFTP_REPLACE && !Other.empty())
    {
        if (!sftp_extension_supported(S, "posix-rename@openssh.com", "1"))
            return SSH_FX_OP_UNSUPPORTED;
        return ok(sftp_rename(S, Path.c_str(), Other.c_str()));
    }
    if (R.op == HC_SFTP_ATTR)
    {
        sftp_attributes_struct A{};
        A.flags = R.flags & (SSH_FILEXFER_ATTR_PERMISSIONS | SSH_FILEXFER_ATTR_ACMODTIME);
        A.permissions = R.mode & 07777;
        A.atime = A.mtime = R.mtime;
        return ok(sftp_setstat(S, Path.c_str(), &A));
    }
    return SSH_FX_OP_UNSUPPORTED;
}
