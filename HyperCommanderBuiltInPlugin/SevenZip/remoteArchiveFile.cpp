#include "remoteArchiveFile.hpp"

/// 공통 라이브러리
#include "commonLibs/Qt/sha256.hpp"
#include "commonLibs/storage/contentCacheDirectory.hpp"
#include "commonLibs/storage/crc32c.hpp"
#include "UniqueLibs/nativeFilePath.hpp"
#include "UniqueLibs/nativeStorageRevision.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <winioctl.h>
#include <QDir>
#include <QFileInfo>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <utility>

namespace hc::plugins
{
using namespace storage;
namespace
{
using Clock = std::chrono::steady_clock;
constexpr std::uint32_t ChunkBlocks = 16; // 1 MiB: one request on a fast link, and short enough to give way
constexpr std::uint32_t EntryBlocks = 8;  // the first request at a new place; an entry header and most small pages
constexpr std::uint32_t DirectoryBlocks = 4;
// Copies in memory. Without a copy on disk they are all there is.
constexpr std::size_t MemoryWithDisk = 4 * 1024 * 1024, MemoryAlone = 48 * 1024 * 1024;
// The headers of a RAR archive lie between its pages, and every opening walks them again.
constexpr std::size_t DirectoryMemory = 24 * 1024 * 1024;
constexpr std::uint32_t WindowAlone = 16 * 1024 * 1024 / RemoteArchiveFile::BlockSize;
// A book that is only passed by costs one window. After this time the rest follows.
constexpr auto PassingBy = std::chrono::seconds(2);
// Reading ahead waits this long after a request of the reader, whose next one is likely.
constexpr auto Quiet = std::chrono::milliseconds(25);
// The last reader has gone. The next one of the same book, if any, follows at once.
constexpr auto LetGo = std::chrono::milliseconds(250);

std::wstring RegistryKey(const QString& Path)
{
    return QDir::cleanPath(Path).toCaseFolded().toStdWString();
}
std::mutex OpenFilesMutex;
std::map<std::wstring, std::weak_ptr<RemoteArchiveFile>> OpenFiles;
}

class RemoteArchiveFile::Handle_ final
{
public:
    explicit Handle_(HANDLE Value) : value_(Value) {}
    ~Handle_() { CloseHandle(value_); }
    Handle_(const Handle_&) = delete;
    Handle_& operator=(const Handle_&) = delete;
    static std::shared_ptr<Handle_> Open(const QString& Path)
    {
        const auto Value = CreateFileW(reinterpret_cast<LPCWSTR>(native::FilePath(Path).utf16()), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OVERLAPPED, nullptr);
        return Value == INVALID_HANDLE_VALUE ? nullptr : std::make_shared<Handle_>(Value);
    }
    HANDLE Get() const { return value_; }
    // Identity of the content behind the handle. Empty if it cannot be read.
    std::string Revision(BY_HANDLE_FILE_INFORMATION& Info) const
    {
        FILE_BASIC_INFO Basic{};
        if (!GetFileInformationByHandle(value_, &Info) || !GetFileInformationByHandleEx(value_, FileBasicInfo, &Basic, sizeof(Basic))) return {};
        return native::HandleRevision(Info).token_ + ':' + std::to_string(Basic.ChangeTime.QuadPart);
    }

private:
    HANDLE value_;
};

/// One sparse file: a header, one checksum per block and the blocks at their
/// own offsets. A block counts only while its checksum matches, so an
/// interrupted write, a crash or two programs writing the same copy are harmless.
class RemoteArchiveFile::DiskCopy final
{
public:
    static std::shared_ptr<DiskCopy> Open(const ContentCachePolicy& Policy, const QByteArray& Key, std::uint64_t Size, std::vector<std::uint32_t>& Checksums)
    {
        if (Policy.directory_.empty() || !Policy.limitBytes_) return {};
        const auto Folder = QString::fromStdString(Policy.directory_);
        if (!QDir::isAbsolutePath(Folder) || !QDir().mkpath(Folder)) return {};
        std::shared_ptr<DiskCopy> Out(new DiskCopy);
        Out->directory_ = QDir::toNativeSeparators(QDir::cleanPath(Folder)).toStdWString();
        Out->limit_ = Policy.limitBytes_;
        Out->path_ = Out->directory_ + L"\\" + QString::fromLatin1(Key.toHex().left(40)).toStdWString() + native::ContentCacheSuffix;
        Out->file_ = CreateFileW(Out->path_.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (Out->file_ == INVALID_HANDLE_VALUE) return {};
        BY_HANDLE_FILE_INFORMATION Info{};
        if (!GetFileInformationByHandle(Out->file_, &Info) || (Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return {};

        Header Wanted;
        Wanted.size_ = Size;
        std::memcpy(Wanted.key_, Key.constData(), std::min(sizeof(Wanted.key_), std::size_t(Key.size())));
        const auto TableBytes = Checksums.size() * sizeof(std::uint32_t);
        Out->data_ = (TableAt + TableBytes + BlockSize - 1) / BlockSize * BlockSize;
        Header Found{};
        if (Out->read(0, &Found, sizeof(Found)) && std::memcmp(&Found, &Wanted, sizeof(Found)) == 0
            && Out->read(TableAt, Checksums.data(), std::uint32_t(TableBytes))) {
            Out->held_ = std::uint64_t(std::ranges::count_if(Checksums, [](std::uint32_t Value) { return Value != 0; })) * BlockSize;
            FILETIME Now{};
            GetSystemTimeAsFileTime(&Now);
            SetFileTime(Out->file_, nullptr, nullptr, &Now);
            return Out;
        }
        std::ranges::fill(Checksums, 0u);
        DWORD Bytes = 0;
        LARGE_INTEGER Zero{}, End{};
        End.QuadPart = LONGLONG(Out->data_ + Size);
        // Without sparse files the first block of a jump would write everything before it.
        if (!SetFilePointerEx(Out->file_, Zero, nullptr, FILE_BEGIN) || !SetEndOfFile(Out->file_)
            || !DeviceIoControl(Out->file_, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &Bytes, nullptr)
            || !SetFilePointerEx(Out->file_, End, nullptr, FILE_BEGIN) || !SetEndOfFile(Out->file_)
            || !Out->write(0, &Wanted, sizeof(Wanted))) {
            Out->Discard();
            return {};
        }
        return Out;
    }
    ~DiskCopy()
    {
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
        if (discard_) DeleteFileW(path_.c_str());
    }
    DiskCopy(const DiskCopy&) = delete;
    DiskCopy& operator=(const DiskCopy&) = delete;

    bool Load(std::uint32_t First, std::vector<char>& Bytes, const std::uint32_t* Checksums) const
    {
        if (!read(data_ + std::uint64_t(First) * BlockSize, Bytes.data(), std::uint32_t(Bytes.size()))) return false;
        for (std::size_t Block = 0, At = 0; At < Bytes.size(); ++Block, At += BlockSize)
            if (checksum(Bytes.data() + At, std::min<std::size_t>(BlockSize, Bytes.size() - At)) != Checksums[Block]) return false;
        return true;
    }
    // The checksums of the written blocks; empty if the copy may not grow.
    std::vector<std::uint32_t> Store(std::uint32_t First, const std::vector<char>& Bytes)
    {
        if (!reserve(Bytes.size())) return {};
        std::vector<std::uint32_t> Checksums;
        for (std::size_t At = 0; At < Bytes.size(); At += BlockSize)
            Checksums.push_back(checksum(Bytes.data() + At, std::min<std::size_t>(BlockSize, Bytes.size() - At)));
        if (!write(data_ + std::uint64_t(First) * BlockSize, Bytes.data(), std::uint32_t(Bytes.size()))
            || !write(TableAt + std::uint64_t(First) * sizeof(std::uint32_t), Checksums.data(), std::uint32_t(Checksums.size() * sizeof(std::uint32_t)))) {
            full_ = true;
            return {};
        }
        return Checksums;
    }
    bool Full() const { return full_; }
    // Removes the file as soon as nothing reads it any more.
    void Discard() { discard_ = true; }

private:
    struct Header
    {
        char magic_[8] = {'H', 'C', 'B', 'L', 'O', 'C', 'K', '1'};
        std::uint32_t blockSize_ = BlockSize, reserved_ = 0;
        std::uint64_t size_ = 0;
        char key_[32]{};
    };
    static constexpr std::uint64_t TableAt = 4096;
    // Room is claimed in steps, because each claim looks through the folder.
    static constexpr std::uint64_t Step = 64ull * 1024 * 1024, FreeSpace = 1024ull * 1024 * 1024;

    DiskCopy() = default;
    // Zero marks an absent block.
    static std::uint32_t checksum(const char* Data, std::size_t Size)
    {
        const auto Value = storage::Crc32c(Data, Size);
        return Value ? Value : 1;
    }
    bool transfer(std::uint64_t Offset, void* Data, std::uint32_t Size, bool Write) const
    {
        auto* At = static_cast<char*>(Data);
        while (Size) {
            OVERLAPPED Place{};
            Place.Offset = DWORD(Offset);
            Place.OffsetHigh = DWORD(Offset >> 32);
            DWORD Count = 0;
            if (!(Write ? WriteFile(file_, At, Size, &Count, &Place) : ReadFile(file_, At, Size, &Count, &Place)) || !Count) return false;
            At += Count;
            Offset += Count;
            Size -= Count;
        }
        return true;
    }
    bool read(std::uint64_t Offset, void* Data, std::uint32_t Size) const { return transfer(Offset, Data, Size, false); }
    bool write(std::uint64_t Offset, const void* Data, std::uint32_t Size) const { return transfer(Offset, const_cast<void*>(Data), Size, true); }
    bool reserve(std::uint64_t Bytes)
    {
        std::lock_guard Lock(mutex_);
        if (full_) return false;
        if (granted_ >= Bytes) {
            granted_ -= Bytes;
            held_ += Bytes;
            return true;
        }
        const auto Claim = std::min(Step, limit_ / 4);
        ULARGE_INTEGER Available{};
        if (Bytes > Claim || native::TrimContentCache(directory_, limit_ - Claim, path_, held_) > limit_ - Claim
            || !GetDiskFreeSpaceExW(directory_.c_str(), &Available, nullptr, nullptr) || Available.QuadPart < FreeSpace + Claim) {
            full_ = true;
            return false;
        }
        granted_ = Claim - Bytes;
        held_ += Bytes;
        return true;
    }

    std::wstring directory_, path_;
    HANDLE file_ = INVALID_HANDLE_VALUE;
    std::uint64_t data_ = 0, limit_ = 0, granted_ = 0, held_ = 0;
    std::mutex mutex_;
    std::atomic_bool full_ = false, discard_ = false;
};

std::shared_ptr<RemoteArchiveFile> RemoteArchiveFile::Open(const QString& Path, const ContentCachePolicy& Policy)
{
    const auto Key = RegistryKey(Path);
    const auto Known = [&]() -> std::shared_ptr<RemoteArchiveFile> {
        std::lock_guard Lock(OpenFilesMutex);
        std::erase_if(OpenFiles, [](const auto& Item) { return Item.second.expired(); });
        const auto At = OpenFiles.find(Key);
        auto Value = At == OpenFiles.end() ? nullptr : At->second.lock();
        if (!Value) return {};
        std::lock_guard State(Value->mutex_);
        return Value->broken_ ? nullptr : Value;
    };
    // Nobody kept an unused file from changing, so its copy may be out of date.
    if (auto Value = Known(); Value && Value->resume()) {
        if (Policy.directory_.empty()) Value->forgetCopy();
        return Value;
    }
    std::shared_ptr<RemoteArchiveFile> Out(new RemoteArchiveFile(Path));
    if (!Out->open(Policy)) return {};
    std::lock_guard Lock(OpenFilesMutex);
    OpenFiles[Key] = Out;
    return Out;
}
bool RemoteArchiveFile::open(const ContentCachePolicy& Policy)
{
    handle_ = Handle_::Open(path_);
    if (!handle_) return false;
    revision_ = handle_->Revision(info_);
    if (revision_.empty()) return false;
    if (info_.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) {
        SetLastError(ERROR_FILE_INVALID);
        return false;
    }
    size_ = (std::uint64_t(info_.nFileSizeHigh) << 32) | info_.nFileSizeLow;
    if (size_ / BlockSize >= UINT32_MAX - ChunkBlocks) {
        SetLastError(ERROR_FILE_TOO_LARGE);
        return false;
    }
    checksums_.assign(blocks(), 0);
    const auto Identity = QDir::cleanPath(path_).toCaseFolded().toUtf8() + '\n' + QByteArray::fromStdString(revision_);
    disk_ = DiskCopy::Open(Policy, hc::crypto::Sha256::Hash(Identity), size_, checksums_);
    // The directory of these formats is at the end. Bring it here while the caller looks at the start.
    if (QStringList{"zip", "cbz", "zipx", "7z", "cb7"}.contains(QFileInfo(path_).suffix().toLower()) && blocks() > ChunkBlocks + DirectoryBlocks) {
        urgent_.push_back({blocks() - DirectoryBlocks, DirectoryBlocks});
        urgent_.push_back({1, ChunkBlocks});
    }
    ahead_ = std::jthread([this](std::stop_token Token) { readAhead(Token); });
    return true;
}
RemoteArchiveFile::~RemoteArchiveFile()
{
    {
        // Under the lock: the thread is either before its check or already waiting.
        std::lock_guard Lock(mutex_);
        ahead_.request_stop();
    }
    changed_.notify_all();
}
bool RemoteArchiveFile::resume()
{
    std::unique_lock Lock(mutex_);
    lastUsed_ = Clock::now();
    if (!handle_) {
        Lock.unlock();
        const bool Same = reconnect(nullptr);
        Lock.lock();
        if (!Same) broken_ = true;
    }
    changed_.notify_all();
    return !broken_;
}
// Private reading began while the file was open.
void RemoteArchiveFile::forgetCopy()
{
    std::lock_guard Lock(mutex_);
    if (!disk_) return;
    disk_->Discard();
    disk_.reset();
    std::ranges::fill(checksums_, 0u);
}
RemoteArchiveFile::Counters RemoteArchiveFile::Count() const
{
    std::lock_guard Lock(mutex_);
    return counters_;
}
std::uint32_t RemoteArchiveFile::rangeBytes(Range Range) const
{
    const auto Start = std::uint64_t(Range.first_) * BlockSize;
    return std::uint32_t(std::min<std::uint64_t>(std::uint64_t(Range.count_) * BlockSize, size_ - Start));
}
const RemoteArchiveFile::Chunk* RemoteArchiveFile::find(std::uint32_t Block) const
{
    for (auto At = memory_.rbegin(); At != memory_.rend(); ++At)
        if (Block >= At->first_ && Block - At->first_ < At->count_) return &*At;
    return nullptr;
}
bool RemoteArchiveFile::pending(std::uint32_t Block) const
{
    return std::ranges::any_of(pending_, [&](const Range& Item) { return Block >= Item.first_ && Block - Item.first_ < Item.count_; });
}
bool RemoteArchiveFile::stored(std::uint32_t Block) const
{
    return checksums_[Block] || find(Block);
}
// The blocks to read together, all from the same place.
std::uint32_t RemoteArchiveFile::plan(std::uint32_t Block, std::uint64_t End) const
{
    const bool Local = checksums_[Block] != 0;
    auto Wanted = std::uint32_t((End + BlockSize - 1) / BlockSize) - Block;
    // A reader that goes on, or starts an entry, wants more than it has asked for.
    if (Block && Block == cursor_) Wanted = ChunkBlocks;
    else if (entries_ && !directory_) Wanted = std::max(Wanted, EntryBlocks);
    Wanted = std::clamp(Wanted, 1u, std::min(ChunkBlocks, blocks() - Block));
    std::uint32_t Count = 1;
    while (Count < Wanted && (checksums_[Block + Count] != 0) == Local && !pending(Block + Count) && (Local || !find(Block + Count))) ++Count;
    return Count;
}
void RemoteArchiveFile::ReadsDirectory()
{
    std::lock_guard Lock(mutex_);
    directory_ = true;
}
void RemoteArchiveFile::ReadsEntries()
{
    std::lock_guard Lock(mutex_);
    directory_ = false;
    if (std::exchange(entries_, true)) return;
    entriesSince_ = Clock::now();
    changed_.notify_all();
}
bool RemoteArchiveFile::Read(std::uint64_t Offset, void* Data, std::uint32_t Size, std::uint32_t& Done, const Stop& Stopped)
{
    Done = 0;
    if (!Size || Offset >= size_) return true;
    const auto Block = std::uint32_t(Offset / BlockSize);
    const auto End = std::min(size_, Offset + Size);
    std::unique_lock Lock(mutex_);
    for (;;) {
        if (const auto* Found = find(Block)) {
            const auto Bytes = Found->bytes_;
            const auto Inside = Offset - std::uint64_t(Found->first_) * BlockSize;
            Done = std::uint32_t(std::min<std::uint64_t>(End - Offset, Bytes->size() - Inside));
            const auto Next = std::uint32_t((Offset + Done + BlockSize - 1) / BlockSize);
            // Reading ahead without a copy on disk only covers a window in front of the reader.
            if (std::exchange(cursor_, Next) != Next && (!disk_ || disk_->Full())) changed_.notify_all();
            counters_.localBytes_ += Done;
            Lock.unlock();
            std::memcpy(Data, Bytes->data() + Inside, Done);
            return true;
        }
        if (pending(Block)) {
            ++waiting_;
            changed_.wait_for(Lock, std::chrono::milliseconds(20));
            --waiting_;
            Lock.unlock();
            const bool Cancel = Stopped && Stopped();
            Lock.lock();
            if (Cancel) {
                SetLastError(ERROR_CANCELLED);
                return false;
            }
            continue;
        }
        const Range Wanted{Block, plan(Block, End)};
        const bool Local = checksums_[Block] != 0;
        const auto Disk = disk_;
        const std::vector<std::uint32_t> Expected(checksums_.begin() + Block, checksums_.begin() + Block + Wanted.count_);
        pending_.push_back(Wanted);
        ++waiting_;
        Lock.unlock();
        auto Bytes = std::make_shared<std::vector<char>>(rangeBytes(Wanted));
        const bool Read = Local ? Disk->Load(Block, *Bytes, Expected.data()) : fetch(Wanted, *Bytes, Stopped);
        const auto Code = GetLastError();
        if (Read && !Local) keep(Wanted, *Bytes);
        Lock.lock();
        --waiting_;
        if (!Local) lastWait_ = Clock::now();
        finish(Wanted);
        if (Read) remember(Wanted, std::move(Bytes), directory_);
        else if (Local) std::fill_n(checksums_.begin() + Block, Wanted.count_, 0u); // damaged: read them from the server
        else {
            SetLastError(Code);
            return false;
        }
    }
}
void RemoteArchiveFile::finish(Range Range)
{
    std::erase_if(pending_, [&](const auto& Item) { return Item.first_ == Range.first_; });
    changed_.notify_all();
}
void RemoteArchiveFile::remember(Range Range, std::shared_ptr<std::vector<char>> Bytes, bool Directory)
{
    const bool Stored = disk_ && !disk_->Full();
    Directory = Directory && !Stored && directoryBytes_ + Bytes->size() <= DirectoryMemory;
    memoryBytes_ += Bytes->size();
    if (Directory) directoryBytes_ += Bytes->size();
    memory_.push_back({Range.first_, Range.count_, std::move(Bytes), Directory});
    const auto Limit = Stored ? MemoryWithDisk : MemoryAlone;
    // The newest stays: the reader that asked for it has not copied it yet.
    for (std::size_t At = 0; memoryBytes_ > Limit && At + 1 < memory_.size();) {
        if (memory_[At].directory_) {
            ++At;
            continue;
        }
        memoryBytes_ -= memory_[At].bytes_->size();
        memory_.erase(memory_.begin() + std::ptrdiff_t(At));
    }
}
// Called without the lock by the owner of the pending range.
bool RemoteArchiveFile::keep(Range Range, const std::vector<char>& Bytes)
{
    std::unique_lock Lock(mutex_);
    const auto Disk = disk_;
    Lock.unlock();
    if (!Disk || Disk->Full()) return false;
    const auto Checksums = Disk->Store(Range.first_, Bytes);
    if (Checksums.empty()) return false;
    Lock.lock();
    if (disk_ != Disk) return false;
    std::ranges::copy(Checksums, checksums_.begin() + Range.first_);
    return true;
}
bool RemoteArchiveFile::transfer(HANDLE File, std::uint64_t Offset, char* Data, std::uint32_t Size, const Stop& Stopped)
{
    const auto Event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!Event) return false;
    DWORD Code = NO_ERROR;
    while (Size && Code == NO_ERROR) {
        OVERLAPPED Place{};
        Place.Offset = DWORD(Offset);
        Place.OffsetHigh = DWORD(Offset >> 32);
        Place.hEvent = Event;
        DWORD Count = 0;
        if (!ReadFile(File, Data, Size, nullptr, &Place) && GetLastError() != ERROR_IO_PENDING) {
            Code = GetLastError();
            break;
        }
        while (WaitForSingleObject(Event, 20) == WAIT_TIMEOUT)
            if (Stopped && Stopped()) {
                // The buffer must outlive the request, so wait for the cancellation itself.
                CancelIoEx(File, &Place);
                Code = ERROR_CANCELLED;
                break;
            }
        if (!GetOverlappedResult(File, &Place, &Count, TRUE)) {
            if (Code == NO_ERROR) Code = GetLastError();
        } else if (!Count) Code = ERROR_HANDLE_EOF;
        Data += Count;
        Offset += Count;
        Size -= Count;
    }
    CloseHandle(Event);
    SetLastError(Code);
    return Code == NO_ERROR;
}
bool RemoteArchiveFile::fetch(Range Range, std::vector<char>& Bytes, const Stop& Stopped)
{
    std::shared_ptr<Handle_> File;
    {
        std::lock_guard Lock(mutex_);
        File = handle_;
        ++counters_.serverReads_;
        counters_.serverBytes_ += Bytes.size();
    }
    const auto Offset = std::uint64_t(Range.first_) * BlockSize;
    if (File && transfer(File->Get(), Offset, Bytes.data(), std::uint32_t(Bytes.size()), Stopped)) return true;
    const auto Code = File ? GetLastError() : ERROR_FILE_INVALID;
    if (Code == ERROR_CANCELLED) return false;
    // A sleeping computer or a dropped connection ends the handle, not the book.
    if (reconnect(File)) {
        std::unique_lock Lock(mutex_);
        File = handle_;
        Lock.unlock();
        if (transfer(File->Get(), Offset, Bytes.data(), std::uint32_t(Bytes.size()), Stopped)) return true;
        if (GetLastError() == ERROR_CANCELLED) return false;
    }
    std::lock_guard Lock(mutex_);
    broken_ = true;
    SetLastError(Code);
    return false;
}
bool RemoteArchiveFile::reconnect(const std::shared_ptr<Handle_>& Broken)
{
    {
        std::lock_guard Lock(mutex_);
        if (broken_) return false;
        if (handle_ && handle_ != Broken) return true;
    }
    auto Again = Handle_::Open(path_);
    BY_HANDLE_FILE_INFORMATION Info{};
    if (!Again || Again->Revision(Info) != revision_) return false;
    std::lock_guard Lock(mutex_);
    if (!handle_ || handle_ == Broken) handle_ = std::move(Again);
    return true;
}
std::optional<RemoteArchiveFile::Range> RemoteArchiveFile::nextAhead() const
{
    const auto Missing = [&](std::uint32_t From, std::uint32_t To) -> std::optional<Range> {
        for (auto Block = From; Block < To; ++Block) {
            if (stored(Block) || pending(Block)) continue;
            Range Found{Block, 1};
            while (Found.count_ < ChunkBlocks && Block + Found.count_ < To && !stored(Block + Found.count_) && !pending(Block + Found.count_)) ++Found.count_;
            return Found;
        }
        return {};
    };
    if (!urgent_.empty()) return Missing(urgent_.front().first_, urgent_.front().first_ + urgent_.front().count_);
    if (!entries_) return {};
    const bool Whole = disk_ && !disk_->Full() && Clock::now() - entriesSince_ >= PassingBy;
    const auto From = std::min(cursor_, blocks());
    if (auto Found = Missing(From, Whole ? blocks() : std::min(blocks(), From + WindowAlone))) return Found;
    return Whole ? Missing(0, From) : std::nullopt;
}
void RemoteArchiveFile::readAhead(std::stop_token Token)
{
    const Stop Stopped = [Token] { return Token.stop_requested(); };
    std::unique_lock Lock(mutex_);
    while (!Token.stop_requested() && !broken_) {
        if (!unused()) lastUsed_ = Clock::now();
        else if (Clock::now() - lastUsed_ < LetGo) {
            changed_.wait_for(Lock, LetGo);
            continue;
        }
        else {
            // Closing asks the server, so not under the lock.
            if (auto Closed = std::move(handle_)) {
                Lock.unlock();
                Closed.reset();
                Lock.lock();
                continue;
            }
            changed_.wait(Lock);
            continue;
        }
        const auto Next = nextAhead();
        if (!Next) {
            if (!urgent_.empty()) {
                urgent_.pop_front();
                continue;
            }
            // Wakes for the first entry, for a new position, when the window may grow and to see if the reader has gone.
            const bool Grows = entries_ && disk_ && !disk_->Full() && Clock::now() - entriesSince_ < PassingBy;
            changed_.wait_until(Lock, std::min(Clock::now() + LetGo, Grows ? entriesSince_ + PassingBy : Clock::time_point::max()));
            continue;
        }
        if (urgent_.empty() && (waiting_ || Clock::now() - lastWait_ < Quiet)) {
            changed_.wait_for(Lock, Quiet);
            continue;
        }
        pending_.push_back(*Next);
        Lock.unlock();
        auto Bytes = std::make_shared<std::vector<char>>(rangeBytes(*Next));
        const bool Read = fetch(*Next, *Bytes, Stopped);
        const bool Kept = Read && keep(*Next, *Bytes);
        Lock.lock();
        finish(*Next);
        if (Read && !Kept) remember(*Next, std::move(Bytes), false);
    }
}
}
