#pragma once

/// 공통 라이브러리
#include "commonLibs/storage/storage.hpp"

/// 플랫폼/프레임워크 헤더파일
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <QString>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace hc::plugins
{
/// An archive on a file server that is read block by block and kept on this
/// computer, so that opening it again, turning back or jumping does not use the
/// network. A background thread reads ahead of the reader while it is idle.
///
/// While somebody reads it, the server file is open without write or delete
/// sharing, as the archive readers always did. When only a Keeper is left, the
/// file is closed and reading ahead stops, so that other programs can change it.
class RemoteArchiveFile final : public std::enable_shared_from_this<RemoteArchiveFile>
{
public:
    /// Keeps what is known about a book between its readers without counting as one.
    class Keeper final
    {
    public:
        Keeper() = default;
        explicit Keeper(std::shared_ptr<RemoteArchiveFile> File) : file_(std::move(File)) { if (file_) ++file_->keepers_; }
        Keeper(Keeper&& Other) noexcept : file_(std::move(Other.file_)) {}
        Keeper& operator=(Keeper&& Other) noexcept { std::swap(file_, Other.file_); return *this; }
        ~Keeper() { if (file_) --file_->keepers_; }

    private:
        std::shared_ptr<RemoteArchiveFile> file_;
    };
    static constexpr std::uint32_t BlockSize = 64 * 1024;
    using Stop = std::function<bool()>;

    /// Readers of one file share one object. Null with the thread's last error on failure.
    static std::shared_ptr<RemoteArchiveFile> Open(const QString& Path, const storage::ContentCachePolicy& Policy);
    ~RemoteArchiveFile();
    RemoteArchiveFile(const RemoteArchiveFile&) = delete;
    RemoteArchiveFile& operator=(const RemoteArchiveFile&) = delete;

    std::uint64_t Size() const { return size_; }
    const BY_HANDLE_FILE_INFORMATION& Info() const { return info_; }
    /// Reads at least one byte unless Offset is at the end. False with the thread's last error.
    bool Read(std::uint64_t Offset, void* Data, std::uint32_t Size, std::uint32_t& Done, const Stop& Stopped);
    /// The archive is being opened: small reads that every later opening repeats.
    void ReadsDirectory();
    /// The directory is known and entries are being read: large reads and reading ahead pay off now.
    void ReadsEntries();

    struct Counters { std::uint64_t serverReads_ = 0, serverBytes_ = 0, localBytes_ = 0; };
    Counters Count() const;

private:
    class Handle_;
    class DiskCopy;
    struct Chunk { std::uint32_t first_ = 0, count_ = 0; std::shared_ptr<std::vector<char>> bytes_; bool directory_ = false; };
    struct Range { std::uint32_t first_ = 0, count_ = 0; };

    explicit RemoteArchiveFile(QString Path) : path_(std::move(Path)) {}
    bool open(const storage::ContentCachePolicy& Policy);
    bool resume();
    void forgetCopy();
    std::uint32_t blocks() const { return std::uint32_t((size_ + BlockSize - 1) / BlockSize); }
    std::uint32_t rangeBytes(Range Range) const;
    const Chunk* find(std::uint32_t Block) const;
    bool pending(std::uint32_t Block) const;
    bool stored(std::uint32_t Block) const;
    std::uint32_t plan(std::uint32_t Block, std::uint64_t End) const;
    std::optional<Range> nextAhead() const;
    bool fetch(Range Range, std::vector<char>& Bytes, const Stop& Stopped);
    bool transfer(HANDLE File, std::uint64_t Offset, char* Data, std::uint32_t Size, const Stop& Stopped);
    // Without a handle, or in place of a broken one. False if the file is gone or another one now.
    bool reconnect(const std::shared_ptr<Handle_>& Broken);
    bool unused() const { return weak_from_this().use_count() <= keepers_; }
    bool keep(Range Range, const std::vector<char>& Bytes);
    void remember(Range Range, std::shared_ptr<std::vector<char>> Bytes, bool Directory);
    void finish(Range Range);
    void readAhead(std::stop_token Token);

    const QString path_;
    std::uint64_t size_ = 0;
    BY_HANDLE_FILE_INFORMATION info_{};
    std::string revision_;
    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    std::shared_ptr<Handle_> handle_;
    std::shared_ptr<DiskCopy> disk_;
    std::vector<std::uint32_t> checksums_;
    std::deque<Chunk> memory_;
    std::size_t memoryBytes_ = 0, directoryBytes_ = 0;
    std::vector<Range> pending_;
    std::deque<Range> urgent_;
    std::uint32_t cursor_ = 0;
    unsigned waiting_ = 0;
    bool entries_ = false, directory_ = true, broken_ = false;
    std::chrono::steady_clock::time_point lastWait_{}, entriesSince_{}, lastUsed_{};
    std::atomic_long keepers_ = 0;
    Counters counters_;
    std::jthread ahead_;
};
}
