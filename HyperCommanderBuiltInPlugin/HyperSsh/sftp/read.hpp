#pragma once
// Included by the ABI implementation. No libssh handles cross the DLL boundary.
struct Files
{
    using Attributes = std::unique_ptr<sftp_attributes_struct, decltype(&sftp_attributes_free)>;
    using File = std::unique_ptr<sftp_file_struct, decltype(&sftp_close)>;
    using Directory = std::unique_ptr<sftp_dir_struct, decltype(&sftp_closedir)>;
    std::unique_ptr<sftp_session_struct, decltype(&sftp_free)> session_{nullptr, sftp_free};
    std::map<uint64_t, Directory> directories_;
    std::map<uint64_t, File> stages_;
    struct ReaderHandle
    {
        std::string path_;
        std::shared_ptr<sftp_file_struct> file_;
        uint64_t used_;
    };
    std::map<uint64_t, ReaderHandle> readers_;
    uint64_t next_ = 1;
    uint32_t readSize_ = 0, writeSize_ = 0;
    int depth_ = 0;
    void clear()
    {
        readers_.clear();
        stages_.clear();
        directories_.clear();
        session_.reset();
    }
    int error() const
    {
        int Status = sftp_get_error(session_.get());
        return Status > 0 ? Status : SSH_FX_FAILURE;
    }
    static HcSftpEntry entry(sftp_attributes A)
    {
        return {bytes(A->name), bytes(A->longname), {},     A->flags, A->type, A->permissions, A->uid,
                A->gid,         A->mtime,           A->size};
    }
    int emit(HcSftpRequest &R, const std::string &Path, sftp_attributes A)
    {
        auto E = entry(A);
        std::unique_ptr<char, decltype(&ssh_string_free_char)> Link(nullptr, ssh_string_free_char);
        std::unique_ptr<char, decltype(&ssh_string_free_char)> Canonical(nullptr, ssh_string_free_char);
        if (E.type == SSH_FILEXFER_TYPE_SYMLINK)
        {
            Link.reset(sftp_readlink(session_.get(), Path.c_str()));
            E.target = bytes(Link.get());
            Attributes Target(sftp_stat(session_.get(), Path.c_str()), sftp_attributes_free);
            E.linkDirectory = Target && Target->type == SSH_FILEXFER_TYPE_DIRECTORY;
            if (R.op == HC_SFTP_STAT)
            {
                Canonical.reset(sftp_canonicalize_path(session_.get(), Path.c_str()));
                E.canonical = bytes(Canonical.get());
            }
            if (R.advanced)
                R.advanced(R.context);
        }
        if (R.op == HC_SFTP_STAT && (R.flags & 1) && sftp_extension_supported(session_.get(), "statvfs@openssh.com", "2"))
        {
            std::unique_ptr<sftp_statvfs_struct, decltype(&sftp_statvfs_free)> Space(sftp_statvfs(session_.get(), Path.c_str()), sftp_statvfs_free);
            if (Space && Space->f_frsize && Space->f_blocks <= INT64_MAX / Space->f_frsize && Space->f_bavail <= Space->f_blocks)
            {
                E.bytesFree = Space->f_bavail * Space->f_frsize;
                E.bytesTotal = Space->f_blocks * Space->f_frsize;
            }
        }
        return R.entry(R.context, &E);
    }
    int list(HcSftpRequest &R, const std::string &Path)
    {
        auto S = session_.get();
        if (!R.cursor)
        {
            if (directories_.size() >= 64)
                return SSH_FX_FAILURE;
            Directory D(sftp_opendir(S, Path.c_str()), sftp_closedir);
            if (!D)
                return error();
            R.cursor = next_++;
            directories_.emplace(R.cursor, std::move(D));
        }
        auto I = directories_.find(R.cursor);
        if (I == directories_.end())
            return SSH_FX_INVALID_HANDLE;
        auto D = I->second.get();
        for (uint32_t N = 0; N < R.count;)
        {
            Attributes A(sftp_readdir(S, D), sftp_attributes_free);
            if (!A)
            {
                int Status = sftp_dir_eof(D) ? SSH_FX_OK : error();
                directories_.erase(I);
                R.cursor = 0;
                return Status;
            }
            if (!A->name || !*A->name || strchr(A->name, '/'))
                return SSH_FX_BAD_MESSAGE;
            std::string Name = A->name;
            if (Name == "." || Name == "..")
                continue;
            ++N;
            if (N % 16 == 0 && R.yield)
                R.yield(R.context);
            int Result = emit(R, Path + (Path == "/" ? "" : "/") + Name, A.get());
            if (Result < 0)
            {
                directories_.erase(I);
                return SSH_FX_BAD_MESSAGE;
            }
            if (!Result)
                break;
        }
        return SSH_FX_OK;
    }
    struct Block
    {
        sftp_aio aio_ = nullptr;
        uint32_t offset_ = 0, size_ = 0;
        ~Block()
        {
            if (aio_)
                sftp_aio_free(aio_);
        }
    };
#include "write.hpp"
    int read(HcSftpRequest &R, const std::string &Path)
    {
        auto S = session_.get();
        // A stream token is scoped to this SSH generation and its path.
        // Keep a local reference across nested yields and LRU eviction.
        std::shared_ptr<sftp_file_struct> F;
        if (R.cursor)
        {
            auto I = readers_.find(R.cursor);
            if (I != readers_.end() && I->second.path_ == Path && I->second.file_.use_count() == 1)
            {
                F = I->second.file_;
                I->second.used_ = next_++;
            }
        }
        const bool Fresh = !F;
        if (!F)
            F.reset(sftp_open(S, Path.c_str(), O_RDONLY, 0), sftp_close);
        if (!F)
            return error();
        auto matches = [&] {
            Attributes A(sftp_fstat(F.get()), sftp_attributes_free);
            if (!A)
                return false;
            auto E = entry(A.get());
            return E.type == SSH_FILEXFER_TYPE_REGULAR && R.accept(R.context, &E);
        };
        if (Fresh && !matches())
            return 100;
        if (Fresh && R.cursor)
        {
            if (readers_.size() >= 32)
            {
                auto Old = std::min_element(readers_.begin(), readers_.end(),
                                            [](auto &A, auto &B) { return A.second.used_ < B.second.used_; });
                readers_.erase(Old);
            }
            readers_.insert_or_assign(R.cursor, ReaderHandle{Path, F, next_++});
        }
        uint32_t At = 0;
        while (At < R.count)
        {
            std::array<Block, 16> Blocks;
            unsigned N = 0;
            while (N < Blocks.size() && At < R.count)
            {
                auto &B = Blocks[N++];
                B.offset_ = At;
                if (sftp_seek64(F.get(), R.offset + At))
                    return error();
                auto Size = sftp_aio_begin_read(F.get(), std::min(readSize_, R.count - At), &B.aio_);
                if (Size <= 0)
                    return error();
                B.size_ = uint32_t(Size);
                At += B.size_;
            }
            if (R.yield)
                R.yield(R.context);
            for (unsigned I = 0; I < N; ++I)
            {
                auto &B = Blocks[I];
                while (B.size_)
                {
                    auto Got = sftp_aio_wait_read(&B.aio_, const_cast<char *>(R.data.data) + B.offset_, B.size_);
                    if (Got < 0)
                        return error();
                    if (!Got)
                        return 100;
                    if (R.advanced)
                        R.advanced(R.context);
                    B.offset_ += uint32_t(Got);
                    B.size_ -= uint32_t(Got);
                    if (!B.size_)
                        break;
                    readSize_ = std::min(readSize_, uint32_t(Got));
                    if (sftp_seek64(F.get(), R.offset + B.offset_) ||
                        sftp_aio_begin_read(F.get(), B.size_, &B.aio_) != B.size_)
                        return error();
                }
            }
        }
        if (matches())
            return SSH_FX_OK;
        readers_.erase(R.cursor);
        return 100;
    }
    int run(ssh_session SSH, HcSftpRequest &R)
    {
        if (!R.path.data || !R.path.size || R.path.size > 32768 || memchr(R.path.data, 0, R.path.size))
            return SSH_FX_BAD_MESSAGE;
        std::string Path(R.path.data, R.path.size);
        if (R.op == HC_SFTP_INFO)
        {
            R.count = 0;
            R.data = bytes(ssh_get_kex_algo(SSH));
        }
        if (!session_)
        {
            session_.reset(sftp_new(SSH));
            if (!session_ || sftp_init(session_.get()) != SSH_OK)
            {
                clear();
                return SSH_FX_CONNECTION_LOST;
            }
            auto Limits = sftp_limits(session_.get());
            if (!Limits)
            {
                clear();
                return SSH_FX_CONNECTION_LOST;
            }
            readSize_ = uint32_t(std::clamp<uint64_t>(Limits->max_read_length, 1, 261120));
            writeSize_ = uint32_t(std::clamp<uint64_t>(Limits->max_write_length, 1, 261120));
            sftp_limits_free(Limits);
        }
        if (R.op == HC_SFTP_INFO)
        {
            R.count = uint32_t(sftp_server_version(session_.get()));
            return SSH_FX_OK;
        }
        if (R.op == HC_SFTP_STAGE_GROUP || R.op == HC_SFTP_READ_GROUP)
            return group(reinterpret_cast<HcSftpGroup &>(R));
        if (R.op == HC_SFTP_CLOSE)
        {
            if (R.flags == 1)
                readers_.erase(R.cursor);
            else
                directories_.erase(R.cursor);
            return SSH_FX_OK;
        }
        if (R.op == HC_SFTP_LIST && R.entry && R.count && R.count <= 256)
            return list(R, Path);
        if (R.op == HC_SFTP_STAT && R.entry)
        {
            Attributes A(sftp_lstat(session_.get(), Path.c_str()), sftp_attributes_free);
            if (!A)
                return error();
            return emit(R, Path, A.get()) < 0 ? SSH_FX_BAD_MESSAGE : SSH_FX_OK;
        }
        if (R.op == HC_SFTP_READ && R.accept && R.data.data && R.count <= R.data.size && R.count <= 4194304 &&
            R.offset <= INT64_MAX - R.count)
            return read(R, Path);
        return mutate(R, Path);
    }
};
