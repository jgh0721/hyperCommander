#include "stdafx.h"
#include "storageProviders.hpp"
#include "folderSize.hpp"
#include "shellDriveSort.hpp"
#include "UniqueLibs/nativeFilePath.hpp"
#include "operationMetrics.hpp"
#include <thread>
#include <atomic>
#include "nativeStorageRevision.hpp"
#include "nativeCopyCapabilities.hpp"
#include "smbServerCopy.hpp"
#include "mappedDriveRecovery.hpp"
#include <lm.h>
#include <winnetwk.h>
#include <shlobj.h>
#include <QUuid>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <shared_mutex>
#include <shlwapi.h>
#include <QLoggingCategory>
#pragma comment(lib, "shlwapi")

#pragma comment(lib, "netapi32")
#pragma comment(lib, "mpr")

namespace hc::storage
{
    namespace
    {
        Q_LOGGING_CATEGORY(directoryLog, "hc.storage.directory")
        std::wstring Wide(const std::string& Value) { return QString::fromUtf8(Value).toStdWString(); }
        std::wstring FilePath(const std::string& Value)
        {
            return native::FilePath(QString::fromUtf8(Value)).toStdWString();
        }
        std::string Utf8(const wchar_t* Value) { return QString::fromWCharArray(Value).toStdString(); }
        std::string Session() { return QUuid::createUuid().toString(QUuid::Id128).toStdString() + ":"; }
        // 확장자(소문자) → 형식 설명. 프로세스 전체에서 한 번만 셸 연결을 조회한다.
        QString TypeDescription(const QString& Extension)
        {
            static std::shared_mutex Mutex; static QHash<QString, QString> Values;
            { std::shared_lock Lock(Mutex); if (const auto It = Values.constFind(Extension); It != Values.cend()) return *It; }
            wchar_t Buffer[1024]{}; DWORD Length = DWORD(std::size(Buffer));
            const auto Result = AssocQueryStringW(ASSOCF_NOTRUNCATE, ASSOCSTR_FRIENDLYDOCNAME,
                (L"." + Extension.toStdWString()).c_str(), nullptr, Buffer, &Length);
            const auto Value = SUCCEEDED(Result) ? QString::fromWCharArray(Buffer) : QString{};
            std::unique_lock Lock(Mutex);
            return *Values.insert(Extension, Value);
        }
        QString NativeExtension(const std::string& Name) { return QFileInfo(QString::fromStdString(Name)).suffix().toLower(); }
        Error NativeError(DWORD Code, const ProviderId& Provider)
        {
            if ((Code & 0xffff0000UL) == 0x80070000UL) Code &= 0xffffUL;
            auto Category = ErrorCategory::Unavailable;
            if (Code == ERROR_FILE_NOT_FOUND || Code == ERROR_PATH_NOT_FOUND || Code == ERROR_BAD_NET_NAME)
                Category = ErrorCategory::NotFound;
            else if (Code == ERROR_ACCESS_DENIED || Code == ERROR_LOGON_FAILURE)
                Category = ErrorCategory::AccessDenied;
            return {Category, "win32:" + std::to_string(Code), Provider, {}, Category == ErrorCategory::Unavailable, "refresh-or-reconnect"};
        }
        void LogDirectoryError(DWORD Code, const std::string& Path, const char* Stage, const native::MappedDriveRecovery* Recovery)
        {
            qCWarning(directoryLog).noquote() << "stage=" << Stage << "path=" << QString::fromStdString(Path)
                << "error=" << Code << (Recovery ? Recovery->Diagnostics() : QString{});
        }
        Error DirectoryError(DWORD Code, const ProviderId& Provider, const std::string& Path, const char* Stage,
            const native::MappedDriveRecovery* Recovery = nullptr)
        {
            LogDirectoryError(Code, Path, Stage, Recovery);
            auto Failure = NativeError(Code, Provider); Failure.nativePath_ = Path; return Failure;
        }
        template<class T, class F> Task<T> Run(F Work, bool Inline = false)
        {
            const bool Detailed = !Inline && operations::OperationMetrics::Instance().DetailedEnabled();
            const auto Queued = Detailed ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            auto Guarded = [Work = std::move(Work), Detailed, Queued]() mutable -> Result<T> {
                try {
                    if (Detailed) operations::OperationMetrics::Instance().Add("native.dispatch.wait", Queued,
                        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - Queued).count());
                    return Work();
                }
                catch (const std::exception&) { return Error{ErrorCategory::Internal, "provider-exception"}; }
            };
            return Inline ? Ready<T>(Guarded()) : std::async(std::launch::async, std::move(Guarded));
        }
        std::uint64_t Ticks(FILETIME Time)
        {
            return (static_cast<std::uint64_t>(Time.dwHighDateTime) << 32) | Time.dwLowDateTime;
        }
        std::int64_t Milliseconds(FILETIME Time)
        {
            return static_cast<std::int64_t>(Ticks(Time) / 10000) - 11644473600000LL;
        }
        ResourceRevision Revision(const WIN32_FILE_ATTRIBUTE_DATA& Data)
        {
            return native::ListingRevision(Data);
        }
        bool ReadAttributes(const std::wstring& Path, WIN32_FILE_ATTRIBUTE_DATA& Data, ResourceRevision* ActualRevision = nullptr, BY_HANDLE_FILE_INFORMATION* ActualInfo = nullptr, DWORD* ReparseTag = nullptr)
        {
            // Query the opened object. SMB/NTFS pathname metadata caches can lag
            // behind a child's deletion and falsely invalidate a directory job.
            const auto Handle = CreateFileW(Path.c_str(), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (Handle == INVALID_HANDLE_VALUE) return false;
            BY_HANDLE_FILE_INFORMATION Info{};
            const bool RedirectedSnapshot = !ActualInfo && native::IsRedirectedPath(Path)
                && native::ReadRedirectedBasicAndSize(Handle, Info);
            const bool Success = RedirectedSnapshot || GetFileInformationByHandle(Handle, &Info);
            const auto Code = GetLastError();
            if (ReparseTag) {
                FILE_ATTRIBUTE_TAG_INFO Tag{};
                *ReparseTag = Success && (Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                    && GetFileInformationByHandleEx(Handle, FileAttributeTagInfo, &Tag, sizeof(Tag)) ? Tag.ReparseTag : 0;
            }
            if (Success && ActualRevision) *ActualRevision = RedirectedSnapshot
                ? native::RedirectedRevision(Info) : native::HandleRevision(Handle, Info, Path);
            CloseHandle(Handle);
            if (!Success) { SetLastError(Code); return false; }
            Data = {Info.dwFileAttributes, Info.ftCreationTime, Info.ftLastAccessTime, Info.ftLastWriteTime, Info.nFileSizeHigh, Info.nFileSizeLow};
            if (ActualInfo) *ActualInfo = Info;
            return true;
        }
        EntrySnapshot Entry(const ProviderId& Provider, const std::string& Prefix, const Locator& At,
            std::string Name, const WIN32_FILE_ATTRIBUTE_DATA& Data, bool Presentation = true)
        {
            EntrySnapshot Value;
            Value.id_ = {Provider, Prefix + Serialize(At), IdentityScope::NavigationSession, Revision(Data)};
            Value.locator_ = At;
            Value.name_ = std::move(Name);
            Value.attributes_ = Data.dwFileAttributes;
            Value.directory_ = (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            Value.size_ = (static_cast<std::uint64_t>(Data.nFileSizeHigh) << 32) | Data.nFileSizeLow;
            Value.createdUtcMs_ = Milliseconds(Data.ftCreationTime);
            Value.modifiedUtcMs_ = Milliseconds(Data.ftLastWriteTime);
            if (Ticks(Data.ftLastAccessTime)) Value.hints_["accessedUtcMs"] = std::to_string(Milliseconds(Data.ftLastAccessTime));
            // Called on the provider worker: the shared extension cache is filled here, so no shell association
            // lookup occurs during painting. The description itself is read by NativeTypeDescription(), not stored per entry.
            if (Presentation && !Value.directory_) {
                const auto Extension = NativeExtension(Value.name_);
                static thread_local QSet<QString> Warmed;
                if (!Extension.isEmpty() && !Warmed.contains(Extension)) { (void)TypeDescription(Extension); Warmed.insert(Extension); }
            }
            return Value;
        }
        // SMB can return the persistent 64-bit file ID and display metadata for
        // an entire page. Stat upgrades this token when an operation selects a row.
        bool readNetworkDirectory(const Locator& At, const std::wstring& Path, const ProviderId& Id,
            const std::string& Prefix, const OperationContext& Context, std::vector<EntrySnapshot>& Entries)
        {
            const auto Handle = CreateFileW(Path.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (Handle == INVALID_HANDLE_VALUE) return false;
            const auto Close = qScopeGuard([&] { CloseHandle(Handle); });
            BY_HANDLE_FILE_INFORMATION Parent{};
            if (!GetFileInformationByHandle(Handle, &Parent)) return false;
            std::vector<ULONGLONG> Buffer(64 * 1024 / sizeof(ULONGLONG));
            for (;;) {
                if (Context.Check(Id)) return false;
                if (!GetFileInformationByHandleEx(Handle, FileIdBothDirectoryInfo, Buffer.data(), DWORD(Buffer.size() * sizeof(ULONGLONG))))
                    return GetLastError() == ERROR_NO_MORE_FILES;
                for (auto* Row = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(Buffer.data());;) {
                    const auto Name = QString::fromWCharArray(Row->FileName, int(Row->FileNameLength / sizeof(wchar_t)));
                    if (Name != "." && Name != "..") {
                        if (Entries.size() >= Context.EnumerationLimit() || Context.Check(Id)) return false;
                        const auto Time = [](LARGE_INTEGER Value) { return FILETIME{Value.LowPart, DWORD(Value.HighPart)}; };
                        WIN32_FILE_ATTRIBUTE_DATA Data{Row->FileAttributes, Time(Row->CreationTime), Time(Row->LastAccessTime),
                            Time(Row->LastWriteTime), DWORD(Row->EndOfFile.HighPart), Row->EndOfFile.LowPart};
                        const auto Child = At.root_ + (At.root_.ends_with('\\') ? "" : "\\") + Name.toStdString();
                        ResourceRevision Revision; DWORD Tag = 0;
                        BY_HANDLE_FILE_INFORMATION Info{};
                        Info.dwVolumeSerialNumber = Parent.dwVolumeSerialNumber;
                        Info.nFileIndexHigh = DWORD(Row->FileId.HighPart); Info.nFileIndexLow = Row->FileId.LowPart;
                        Info.dwFileAttributes = Data.dwFileAttributes; Info.ftCreationTime = Data.ftCreationTime;
                        Info.ftLastWriteTime = Data.ftLastWriteTime; Info.nFileSizeHigh = Data.nFileSizeHigh; Info.nFileSizeLow = Data.nFileSizeLow;
                        if (Row->FileId.QuadPart && !(Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                            Revision = native::HandleRevision(Info);
                        else if (!ReadAttributes(FilePath(Child), Data, &Revision, nullptr, &Tag))
                            return false;
                        auto Item = Entry(Id, Prefix, {At.kind_, Child}, Name.toStdString(), Data);
                        Item.id_.revision_ = std::move(Revision);
                        if (Row->ShortNameLength > 0 && Row->ShortNameLength <= sizeof(Row->ShortName))
                            Item.hints_["nativeAlternateName"] = QString::fromWCharArray(Row->ShortName, Row->ShortNameLength / sizeof(wchar_t)).toStdString();
                        if (Tag) Item.hints_["reparseTag"] = std::to_string(Tag);
                        Entries.push_back(std::move(Item));
                    }
                    if (!Row->NextEntryOffset) break;
                    Row = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(reinterpret_cast<const BYTE*>(Row) + Row->NextEntryOffset);
                }
            }
        }
        // FileIdExtdDirectoryInfo ABI for the project's baseline SDK declarations.
        struct ArchiveDirectoryRow {
            DWORD next_, index_;
            LARGE_INTEGER created_, accessed_, written_, changed_, size_, allocation_;
            DWORD attributes_, nameBytes_, eaSize_, tag_;
            BYTE identifier_[16];
            WCHAR name_[1];
        };
        static_assert(offsetof(ArchiveDirectoryRow, name_) == 88);
        // FILE_ID_INFO ABI. The product keeps the Windows 7 declarations.
        struct NativeFileIdentity { ULONGLONG volume_; BYTE identifier_[16]; };
        static_assert(sizeof(NativeFileIdentity) == 24);
        constexpr auto FileIdentityInfo = static_cast<FILE_INFO_BY_HANDLE_CLASS>(18);

        class ArchiveDirectoryCursor final : public IEntryCursor {
        public:
            ArchiveDirectoryCursor(Locator At, ProviderId Provider, std::string Prefix)
                : at_(std::move(At)), provider_(std::move(Provider)), prefix_(std::move(Prefix)) {}
            ~ArchiveDirectoryCursor() override { if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_); }
            bool Attach(HANDLE Directory) {
                if (!DuplicateHandle(GetCurrentProcess(), Directory, GetCurrentProcess(), &handle_,
                    0, FALSE, DUPLICATE_SAME_ACCESS)) return false;
                NativeFileIdentity Id{};
                if (GetFileInformationByHandleEx(handle_, FileIdentityInfo, &Id, sizeof Id)) volume_ = Id.volume_;
                else legacy_ = true;
                attached_ = true;
                return true;
            }
            bool Open(const std::wstring& Path) {
                handle_ = CreateFileW(Path.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (handle_ == INVALID_HANDLE_VALUE) return false;
                NativeFileIdentity Identity{};
                wchar_t FileSystem[32]{};
                if (!GetVolumeInformationByHandleW(handle_, nullptr, 0, nullptr, nullptr, nullptr, FileSystem, DWORD(std::size(FileSystem)))
                    || (_wcsicmp(FileSystem, L"NTFS") && _wcsicmp(FileSystem, L"ReFS"))
                    || !GetFileInformationByHandleEx(handle_, FileIdentityInfo, &Identity, sizeof(Identity))) return false;
                volume_ = Identity.volume_;
                return refill() == ERROR_SUCCESS;
            }
            Task<EntryPage> Next(size_t MaxItems, OperationContext Context) override {
                return Run<EntryPage>([this, MaxItems, Context]() -> Result<EntryPage> {
                    const auto Limit = (std::min)(MaxItems, Context.maxPageItems_);
                    if (!Limit) return Error{ErrorCategory::InvalidRequest, "zero-page-size", provider_};
                    EntryPage Page;
                    Page.verifiedChildMetadata_ = true;
                    while (!ended_ && Page.entries_.size() < Limit) {
                        if (const auto Stop = Context.Check(provider_)) return *Stop;
                        if (!row_) {
                            const auto Code = refill();
                            if (Code) return DirectoryError(Code, provider_, at_.root_, "archive-directory-page");
                            if (ended_) break;
                        }
                        ArchiveDirectoryRow Row{};
                        const wchar_t* Text;
                        if (legacy_) {
                            const auto& Old = *reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(row_);
                            Row.next_ = Old.NextEntryOffset;
                            Row.created_ = Old.CreationTime;
                            Row.accessed_ = Old.LastAccessTime;
                            Row.written_ = Old.LastWriteTime;
                            Row.changed_ = Old.ChangeTime;
                            Row.size_ = Old.EndOfFile;
                            Row.attributes_ = Old.FileAttributes;
                            Row.nameBytes_ = Old.FileNameLength;
                            Text = Old.FileName;
                        } else {
                            memcpy(&Row, row_, offsetof(ArchiveDirectoryRow, name_));
                            Text = row_->name_;
                        }
                        row_ = Row.next_ ? reinterpret_cast<const ArchiveDirectoryRow*>(reinterpret_cast<const BYTE*>(row_) + Row.next_) : nullptr;
                        const auto Name = QString::fromWCharArray(Text, int(Row.nameBytes_ / sizeof(WCHAR)));
                        if (Name == "." || Name == "..") continue;
                        if (++count_ > Context.EnumerationLimit()) return Error{ErrorCategory::BudgetExceeded, "entry-limit", provider_};
                        const auto Time = [](LARGE_INTEGER Value) { return FILETIME{Value.LowPart, DWORD(Value.HighPart)}; };
                        WIN32_FILE_ATTRIBUTE_DATA Data{Row.attributes_, Time(Row.created_), Time(Row.accessed_), Time(Row.written_),
                            DWORD(Row.size_.HighPart), Row.size_.LowPart};
                        const auto ChildName = Name.toStdString();
                        const auto Child = at_.root_ + (at_.root_.ends_with('\\') || at_.root_.ends_with('/') ? "" : "\\") + ChildName;
                        auto Item = Entry(provider_, prefix_, {at_.kind_, Child}, ChildName, Data, false);
                        if (std::any_of(std::begin(Row.identifier_), std::end(Row.identifier_), [](BYTE Value) { return Value != 0; })) {
                            const auto Identity = native::PersistentIdentity(volume_, Row.identifier_);
                            Item.id_.revision_ = ResourceRevision{(Item.directory_ ? "directory" : Item.id_.revision_->token_) + ":identity:" + Identity};
                        } else Item.id_.revision_.reset();
                        Item.hints_["archiveWriteTicks"] = std::to_string(Row.written_.QuadPart);
                        if (attached_ && !legacy_) {
                            NativeFileIdentity Id{volume_};
                            memcpy(Id.identifier_, Row.identifier_, sizeof Row.identifier_);
                            Item.hints_["handleRevision"] = std::string(reinterpret_cast<const char*>(&Id), sizeof Id)
                                + (Item.directory_ ? std::string("directory") : std::to_string(Row.changed_.QuadPart) + "/" + std::to_string(Row.size_.QuadPart));
                        }
                        if (Row.tag_) Item.hints_["reparseTag"] = std::to_string(Row.tag_);
                        Page.entries_.push_back(std::move(Item));
                    }
                    Page.end_ = ended_; return Page;
                }, Context.workerRead_);
            }
        private:
            DWORD refill() {
                constexpr auto ExtendedDirectory = static_cast<FILE_INFO_BY_HANDLE_CLASS>(19);
                if (GetFileInformationByHandleEx(handle_, legacy_ ? FileIdBothDirectoryInfo : ExtendedDirectory, buffer_, DWORD(sizeof(buffer_)))) {
                    row_ = reinterpret_cast<const ArchiveDirectoryRow*>(buffer_); return ERROR_SUCCESS;
                }
                const auto Code = GetLastError();
                if (attached_ && !count_ && !legacy_ && (Code == ERROR_INVALID_PARAMETER || Code == ERROR_NOT_SUPPORTED)) {
                    legacy_ = true;
                    return refill();
                }
                if (Code != ERROR_NO_MORE_FILES) return Code;
                ended_ = true; return ERROR_SUCCESS;
            }
            Locator at_; ProviderId provider_; std::string prefix_;
            HANDLE handle_ = INVALID_HANDLE_VALUE;
            ULONGLONG volume_ = 0, buffer_[8192];
            bool attached_ = false, legacy_ = false;
            const ArchiveDirectoryRow* row_ = nullptr;
            size_t count_ = 0;
            bool ended_ = false;
        };
        // Mutation discovery must yield bounded pages even in one large folder.
        // Browsing retains its immutable snapshot; this cursor is used only when
        // the coordinator explicitly requests incremental enumeration.
        class NativeMutationCursor final : public IEntryCursor
        {
        public:
            NativeMutationCursor(Locator At, ProviderId Provider, std::string Prefix, native::MappedDriveRecovery Recovery)
                : at_(std::move(At)), provider_(std::move(Provider)), prefix_(std::move(Prefix)), recovery_(std::move(Recovery)) {}
            ~NativeMutationCursor() override { if (handle_ != INVALID_HANDLE_VALUE) FindClose(handle_); }
            Task<EntryPage> Next(std::size_t MaxItems, OperationContext Context) override
            {
                return Run<EntryPage>([this, MaxItems, Context]() -> Result<EntryPage> {
                    if (const auto Failure = Context.Check(provider_)) return *Failure;
                    operations::OperationMetric Timing(started_ ? "native.enumerate.page" : "native.enumerate.first-page", 0, true);
                    const auto Limit = (std::min)(MaxItems, Context.maxPageItems_);
                    if (!Limit) return Error{ErrorCategory::InvalidRequest, "zero-page-size", provider_};
                    EntryPage Page;
                    while (!ended_ && Page.entries_.size() < Limit) {
                        if (const auto Failure = Context.Check(provider_)) return *Failure;
                        if (!started_) {
                            started_ = true;
                            handle_ = recovery_.Invoke([&] {
                                const auto Pattern = FilePath(at_.root_) + (at_.root_.ends_with('\\') || at_.root_.ends_with('/') ? L"*" : L"\\*");
                                return native::FindFirstCompatible([&](DWORD Flags) {
                                    return FindFirstFileExW(Pattern.c_str(), FindExInfoBasic, &found_, FindExSearchNameMatch, nullptr, Flags);
                                }, Context);
                            }, [](HANDLE Value) { return Value == INVALID_HANDLE_VALUE; }, Context);
                            if (handle_ == INVALID_HANDLE_VALUE) {
                                const auto Code = GetLastError();
                                if (const auto Failure = Context.Check(provider_)) return *Failure;
                                if (Code != ERROR_FILE_NOT_FOUND) return DirectoryError(Code, provider_, at_.root_, "first-entry", &recovery_);
                                ended_ = true; break;
                            }
                        } else if (!FindNextFileW(handle_, &found_)) {
                            const auto Code = GetLastError();
                            if (Code != ERROR_NO_MORE_FILES) return DirectoryError(Code, provider_, at_.root_, "next-entry", &recovery_);
                            ended_ = true; break;
                        }
                        if (wcscmp(found_.cFileName, L".") == 0 || wcscmp(found_.cFileName, L"..") == 0) continue;
                        if (count_ >= Context.EnumerationLimit()) return Error{ErrorCategory::BudgetExceeded, "entry-limit", provider_};
                        const auto Name = Utf8(found_.cFileName);
                        const auto Path = at_.root_ + (at_.root_.ends_with('\\') ? "" : "\\") + Name;
                        if (Context.removalPreparation_ && !(found_.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_READONLY))) {
                            const WIN32_FILE_ATTRIBUTE_DATA Listed{found_.dwFileAttributes, found_.ftCreationTime, found_.ftLastAccessTime,
                                found_.ftLastWriteTime, found_.nFileSizeHigh, found_.nFileSizeLow};
                            auto Prepared = Context.removalPreparation_->Prepare(Entry(provider_, prefix_, {at_.kind_, Path}, Name, Listed, false), Context);
                            if (Prepared.HasValue()) { Page.entries_.push_back(std::move(Prepared.Value())); ++count_; continue; }
                            // Access, readonly and locking errors keep the normal
                            // metadata path, so the coordinator can prompt/retry.
                            if (const auto Failure = Context.Check(provider_)) return *Failure;
                        }
                        WIN32_FILE_ATTRIBUTE_DATA Data{}; ResourceRevision Revision;
                        DWORD metadataError = ERROR_SUCCESS;
                        if (!ReadAttributes(FilePath(Path), Data, &Revision)) {
                            metadataError = GetLastError();
                            if (const auto Failure = Context.Check(provider_)) return *Failure;
                            if (!Context.allowUnavailableChildMetadata_)
                                return DirectoryError(metadataError, provider_, Path, "child-metadata", &recovery_);
                            if (!metadataWarning_ && metadataError != ERROR_ACCESS_DENIED && metadataError != ERROR_SHARING_VIOLATION)
                            { metadataWarning_ = true; LogDirectoryError(metadataError, Path, "child-metadata-fallback", &recovery_); }
                            Data = {found_.dwFileAttributes, found_.ftCreationTime, found_.ftLastAccessTime, found_.ftLastWriteTime, found_.nFileSizeHigh, found_.nFileSizeLow};
                        }
                        auto Item = Entry(provider_, prefix_, {at_.kind_, Path}, Name, Data, false);
                        if (metadataError) { Item.hints_["nativeListingRevision"] = Item.id_.revision_->token_; Item.id_.revision_.reset(); Item.hints_["comparisonError"] = "win32:" + std::to_string(metadataError); }
                        else Item.id_.revision_ = std::move(Revision); if (found_.dwReserved0) Item.hints_["reparseTag"] = std::to_string(found_.dwReserved0);
                        Page.entries_.push_back(std::move(Item)); ++count_;
                    }
                    Page.end_ = ended_;
                    Page.verifiedChildMetadata_ = !Context.allowUnavailableChildMetadata_ && !Context.removalPreparation_;
                    return Page;
                }, Context.workerRead_);
            }
        private:
            Locator at_; ProviderId provider_; std::string prefix_;
            native::MappedDriveRecovery recovery_;
            bool metadataWarning_ = false;
            HANDLE handle_ = INVALID_HANDLE_VALUE; WIN32_FIND_DATAW found_{};
            size_t count_ = 0; bool started_ = false, ended_ = false;
        };
        class SnapshotCursor final : public IEntryCursor
        {
        public:
            SnapshotCursor(std::vector<EntrySnapshot> Entries, ProviderId Provider, bool VerifiedChildMetadata = false)
                : entries_(std::move(Entries)), provider_(std::move(Provider)), verifiedChildMetadata_(VerifiedChildMetadata) {}
            Task<EntryPage> Next(std::size_t MaxItems, OperationContext Context) override
            {
                if (const auto Failure = Context.Check(provider_)) return Ready<EntryPage>(*Failure);
                if (!MaxItems || !Context.maxPageItems_) return Ready<EntryPage>(Error{ErrorCategory::InvalidRequest, "zero-page-size", provider_});
                const auto Count = (std::min)({MaxItems, Context.maxPageItems_, entries_.size() - offset_});
                EntryPage Page;
                Page.entries_.assign(entries_.begin() + offset_, entries_.begin() + offset_ + Count);
                offset_ += Count;
                Page.end_ = offset_ == entries_.size();
                Page.verifiedChildMetadata_ = verifiedChildMetadata_;
                return Ready<EntryPage>(std::move(Page));
            }
        private:
            std::vector<EntrySnapshot> entries_;
            ProviderId provider_;
            std::size_t offset_ = 0;
            bool verifiedChildMetadata_ = false;
        };
        struct FileState
        {
            HANDLE handle_ = INVALID_HANDLE_VALUE;
            std::mutex mutex_;
            std::optional<std::uint64_t> pinnedSize_;
            std::uint64_t position_ = 0;
            ProviderId provider_;
            ~FileState() { if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_); }
        };
        class FileStream final : public IReadStream
        {
        public:
            explicit FileStream(std::shared_ptr<FileState> State) : state_(std::move(State)) {}
            bool CanSeek() const override { return true; }
            Task<ReadChunk> Read(std::size_t MaxBytes, OperationContext Context) override
            {
                auto Work = [State = state_, MaxBytes, Context]() -> Result<ReadChunk> {
                    std::lock_guard Lock(State->mutex_);
                    if (const auto Failure = Context.Check(State->provider_)) return *Failure;
                    if (!MaxBytes || !Context.maxReadBytes_) return Error{ErrorCategory::InvalidRequest, "zero-read-size", State->provider_};
                    const auto Count = (std::min)({MaxBytes, Context.maxReadBytes_,
                        std::clamp<std::size_t>(Context.nativeCopyBufferBytes_, 1, 8 * 1024 * 1024)});
                    ReadChunk Chunk;
                    if (State->pinnedSize_ && State->position_ == *State->pinnedSize_) { Chunk.eof_ = true; return Chunk; }
                    { operations::OperationMetric Timing("native.read.allocate", Count, true); Chunk.bytes_.resize(Count); }
                    DWORD Read = 0;
                    { operations::OperationMetric Timing("native.read.io", 0, true);
                        if (!ReadFile(State->handle_, Chunk.bytes_.data(), static_cast<DWORD>(Count), &Read, nullptr))
                            return NativeError(GetLastError(), State->provider_);
                        Timing.SetBytes(Read); }
                    Chunk.bytes_.resize(Read);
                    State->position_ += Read;
                    Chunk.eof_ = Read == 0 || (State->pinnedSize_ && State->position_ == *State->pinnedSize_);
                    return Chunk;
                };
                return Run<ReadChunk>(std::move(Work), Context.workerRead_);
            }
            Task<Unit> Seek(std::uint64_t Offset, OperationContext Context) override
            {
                return Run<Unit>([State = state_, Offset, Context]() -> Result<Unit> {
                    std::lock_guard Lock(State->mutex_);
                    if (const auto Failure = Context.Check(State->provider_)) return *Failure;
                    LARGE_INTEGER Size, Position;
                    if (!GetFileSizeEx(State->handle_, &Size)) return NativeError(GetLastError(), State->provider_);
                    if (Offset > static_cast<std::uint64_t>(Size.QuadPart)) return Error{ErrorCategory::InvalidRequest, "seek-out-of-range", State->provider_};
                    Position.QuadPart = static_cast<LONGLONG>(Offset);
                    if (!SetFilePointerEx(State->handle_, Position, nullptr, FILE_BEGIN)) return NativeError(GetLastError(), State->provider_);
                    State->position_ = Offset;
                    return Unit{};
                });
            }
            std::shared_ptr<const ServerCopyKey> RequestServerCopyKey(const Locator& Destination, OperationContext Context) override
            {
                std::lock_guard Lock(state_->mutex_);
                if (Context.Check(state_->provider_)) return {};
                const auto Server = native::SmbServer(state_->handle_);
                if (!Server) return {};
                const auto Target = native::ServerName(FilePath(Destination.root_));
                if (Target.empty() || native::servercopy::Refused().Contains(*Server, Target)) return {};
                operations::OperationMetric Timing("native.server-copy.key", 0, true);
                DWORD Error = ERROR_SUCCESS;
                const auto Bytes = native::RequestServerCopyKey(state_->handle_, Error);
                if (!Bytes) {
                    if (!native::IsConnectionError(Error)) native::servercopy::Refused().Add(*Server, Target);
                    return {};
                }
                return std::make_shared<const ServerCopyKey>(ServerCopyKey{*Bytes, Utf8(Server->c_str())});
            }
        private:
            std::shared_ptr<FileState> state_;
        };
        Result<std::vector<EntrySnapshot>> ReadShell(const Locator& At, const OperationContext& Context);
        class NativeProvider final : public IStorageProvider
        {
        public:
            explicit NativeProvider(LocatorKind Kind) : kind_(Kind), id_{Kind == LocatorKind::Smb ? "smb" : "local"}, session_(Session()) {}
            ProviderId Id() const override { return id_; }
            bool SupportsFreshEnumerationMetadata() const override { return kind_ == LocatorKind::Local; }
            bool SupportsParallelReads() const override { return true; }
            Task<CopyExtras> CopyExtrasAt(Locator At, OperationContext Context) override {
                return Run<CopyExtras>([At = std::move(At), Context, Id = id_, Kind = kind_]() -> Result<CopyExtras> {
                    if (const auto Failure = Context.Check(Id)) return *Failure;
                    if (At.kind_ != Kind || At.root_.empty() || !At.nesting_.empty()) return Error{ErrorCategory::InvalidRequest, "locator-kind", Id};
                    return native::CopyExtrasAt(FilePath(At.root_), Context);
                }, Context.workerRead_);
            }
            Result<EntrySnapshot> BindSnapshot(EntrySnapshot Entry) const {
                if (Entry.locator_.kind_ != kind_ || !Entry.locator_.nesting_.empty()) return Error{ErrorCategory::InvalidRequest, "native-snapshot-kind"};
                Entry.id_.providerId_ = id_; Entry.id_.key_ = session_ + Serialize(Entry.locator_);
                Entry.id_.scope_ = IdentityScope::NavigationSession;
                return Entry;
            }
            Task<EntrySnapshot> Resolve(Locator At, OperationContext Context) override
            {
                return Run<EntrySnapshot>([At = std::move(At), Context, Id = id_, Prefix = session_, Kind = kind_]() mutable -> Result<EntrySnapshot> {
                    if (const auto Failure = Context.Check(Id)) return *Failure;
                    if (At.kind_ != Kind || At.root_.empty() || !At.nesting_.empty()) return Error{ErrorCategory::InvalidRequest, "locator-kind", Id};
                    WIN32_FIND_DATAW Found{};
                    const bool Listing = Context.directoryEntryName_;
                    if (Listing) {
                        const auto File = FindFirstFileW(FilePath(At.root_).c_str(), &Found);
                        if (File == INVALID_HANDLE_VALUE) return NativeError(GetLastError(), Id);
                        FindClose(File);
                        const auto Separator = At.root_.find_last_of("\\/");
                        At.root_.replace(Separator == std::string::npos ? 0 : Separator + 1, std::string::npos, Utf8(Found.cFileName));
                    }
                    WIN32_FILE_ATTRIBUTE_DATA Data{};
                    ResourceRevision ActualRevision;
                    DWORD ReparseTag = 0;
                    DWORD MetadataError = ERROR_SUCCESS;
                    if (!ReadAttributes(FilePath(At.root_), Data, &ActualRevision, nullptr, &ReparseTag)) {
                        MetadataError = GetLastError();
                        if (!Listing || (MetadataError != ERROR_ACCESS_DENIED && MetadataError != ERROR_SHARING_VIOLATION))
                            return NativeError(MetadataError, Id);
                        Data = {Found.dwFileAttributes, Found.ftCreationTime, Found.ftLastAccessTime, Found.ftLastWriteTime,
                            Found.nFileSizeHigh, Found.nFileSizeLow};
                        ReparseTag = Found.dwReserved0;
                    }
                    const auto Separator = At.root_.find_last_of("\\/");
                    auto Value = Entry(Id, Prefix, At, At.root_.substr(Separator == std::string::npos ? 0 : Separator + 1), Data);
                    if (MetadataError) {
                        Value.hints_["nativeListingRevision"] = Value.id_.revision_->token_;
                        Value.id_.revision_.reset();
                        Value.hints_["comparisonError"] = "win32:" + std::to_string(MetadataError);
                    } else Value.id_.revision_ = std::move(ActualRevision);
                    if (Found.cAlternateFileName[0]) Value.hints_["nativeAlternateName"] = Utf8(Found.cAlternateFileName);
                    if (ReparseTag) Value.hints_["reparseTag"] = std::to_string(ReparseTag);
                    return Value;
                }, Context.workerRead_);
            }
            Task<SupportDecision> Supports(Operation Request, OperationContext Context) override
            {
                if (const auto Failure = Context.Check(id_)) return Ready<SupportDecision>(*Failure);
                return Ready<SupportDecision>(Request == Operation::Write
                    ? SupportDecision{Availability::Unsupported, "read-only-contract"}
                    : SupportDecision{Availability::Supported, "native-read", false, false, {"access-checked-at-execution", "metadata-revision"}});
            }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext Context) override
            {
                return Run<std::unique_ptr<IEntryCursor>>([At = std::move(At), Context, Id = id_, Prefix = session_, Kind = kind_]() -> Result<std::unique_ptr<IEntryCursor>> {
                    if (const auto Failure = Context.Check(Id)) return *Failure;
                    if (At.kind_ != Kind || At.root_.empty() || !At.nesting_.empty()) return Error{ErrorCategory::InvalidRequest, "locator-kind", Id};
                    if (Kind == LocatorKind::Smb && At.root_ == "\\")
                    {
                        auto Items = ReadShell({LocatorKind::Shell, "::{F02C1A0D-BE21-4350-88B0-7367FC96EF3C}"}, Context);
                        if (!Items.HasValue()) return Items.Failure();
                        return std::unique_ptr<IEntryCursor>(new SnapshotCursor(std::move(Items.Value()), Id));
                    }
                    auto Path = FilePath(At.root_);
                    auto Server = QDir::toNativeSeparators(QString::fromStdString(At.root_));
                    while (Server.size() > 2 && Server.endsWith('\\')) Server.chop(1);
                    std::vector<EntrySnapshot> Entries;
                    bool VerifiedRedirectedChildren = false;
                    if (Kind == LocatorKind::Smb && Server.compare("\\\\tsclient", Qt::CaseInsensitive) == 0)
                    {
                        // RDP redirected devices are connected resources, not SMB
                        // server shares. NetShareEnum rejects this virtual server.
                        HANDLE Handle = nullptr;
                        const auto Opened = WNetOpenEnumW(RESOURCE_CONNECTED, RESOURCETYPE_DISK, 0, nullptr, &Handle);
                        if (Opened != NO_ERROR) return NativeError(Opened, Id);
                        const auto Close = qScopeGuard([&] { WNetCloseEnum(Handle); });
                        std::vector<NETRESOURCEW> Buffer((64 * 1024 + sizeof(NETRESOURCEW) - 1) / sizeof(NETRESOURCEW));
                        const auto ServerPrefix = Server + '\\';
                        QSet<QString> Seen;
                        for (;;)
                        {
                            if (const auto Failure = Context.Check(Id)) return *Failure;
                            DWORD Count = 0xffffffffUL, Bytes = DWORD(Buffer.size() * sizeof(NETRESOURCEW));
                            const auto Status = WNetEnumResourceW(Handle, &Count, Buffer.data(), &Bytes);
                            if (Status == ERROR_NO_MORE_ITEMS) break;
                            if (Status == ERROR_MORE_DATA && Count == 0)
                            {
                                if (Bytes > 1024 * 1024 || Buffer.size() * sizeof(NETRESOURCEW) >= 1024 * 1024)
                                    return Error{ErrorCategory::BudgetExceeded, "network-resource-buffer-limit", Id};
                                Buffer.resize((std::max)(Buffer.size() * 2, (Bytes + sizeof(NETRESOURCEW) - 1) / sizeof(NETRESOURCEW)));
                                continue;
                            }
                            if (Status != NO_ERROR && Status != ERROR_MORE_DATA) return NativeError(Status, Id);
                            if (Count == 0) break;
                            for (DWORD Index = 0; Index < Count; ++Index)
                            {
                                if (const auto Failure = Context.Check(Id)) return *Failure;
                                if (!Buffer[Index].lpRemoteName) continue;
                                auto Remote = QDir::toNativeSeparators(QString::fromWCharArray(Buffer[Index].lpRemoteName));
                                while (Remote.endsWith('\\')) Remote.chop(1);
                                if (!Remote.startsWith(ServerPrefix, Qt::CaseInsensitive)) continue;
                                const auto Name = Remote.mid(ServerPrefix.size());
                                if (Name.isEmpty() || Name.contains('\\') || Seen.contains(Name.toCaseFolded())) continue;
                                if (Entries.size() >= Context.EnumerationLimit()) return Error{ErrorCategory::BudgetExceeded, "entry-limit", Id};
                                Seen.insert(Name.toCaseFolded());
                                WIN32_FILE_ATTRIBUTE_DATA Data{};
                                Data.dwFileAttributes = FILE_ATTRIBUTE_DIRECTORY;
                                Entries.push_back(Entry(Id, Prefix, {Kind, (ServerPrefix + Name).toStdString()}, Name.toStdString(), Data));
                                Entries.back().id_.revision_.reset();
                            }
                        }
                        if (Entries.empty()) return Error{ErrorCategory::Unavailable, "rdp-drives-unavailable", Id, {}, true, "reconnect-rdp"};
                    }
                    else if (Kind == LocatorKind::Smb && At.root_.starts_with("\\\\") && std::count(At.root_.begin(), At.root_.end(), '\\') == 2)
                    {
                        DWORD Resume = 0;
                        NET_API_STATUS Status;
                        do
                        {
                            if (const auto Failure = Context.Check(Id)) return *Failure;
                            BYTE* Buffer = nullptr;
                            DWORD Read = 0, Total = 0;
                            Status = NetShareEnum(Wide(At.root_).data(), 1, &Buffer, 64 * 1024, &Read, &Total, &Resume);
                            auto Free = qScopeGuard([&] { if (Buffer) NetApiBufferFree(Buffer); });
                            if (Status != NERR_Success && Status != ERROR_MORE_DATA) return NativeError(Status, Id);
                            const auto Shares = reinterpret_cast<SHARE_INFO_1*>(Buffer);
                            for (DWORD Index = 0; Index < Read; ++Index)
                            {
                                if (Shares[Index].shi1_type != STYPE_DISKTREE) continue;
                                if (Entries.size() >= Context.EnumerationLimit()) return Error{ErrorCategory::BudgetExceeded, "entry-limit", Id};
                                WIN32_FILE_ATTRIBUTE_DATA Data{};
                                Data.dwFileAttributes = FILE_ATTRIBUTE_DIRECTORY;
                                const auto Name = Utf8(Shares[Index].shi1_netname);
                                Entries.push_back(Entry(Id, Prefix, {Kind, At.root_ + "\\" + Name}, Name, Data));
                                Entries.back().id_.revision_.reset();
                            }
                        } while (Status == ERROR_MORE_DATA);
                    }
                    else
                    {
                        native::MappedDriveRecovery Recovery(Path);
                        const auto Attributes = Recovery.Invoke([&] { return GetFileAttributesW(Path.c_str()); },
                            [](DWORD Value) { return Value == INVALID_FILE_ATTRIBUTES; }, Context);
                        if (Attributes == INVALID_FILE_ATTRIBUTES) {
                            const auto Code = GetLastError();
                            if (const auto Failure = Context.Check(Id)) return *Failure;
                            return DirectoryError(Code, Id, At.root_, "attributes", &Recovery);
                        }
                        if (!(Attributes & FILE_ATTRIBUTE_DIRECTORY)) return Error{ErrorCategory::InvalidRequest, "not-directory", Id};
                        if (Context.archivePlanning_ && Kind == LocatorKind::Local && !hc::folders::IsNetwork(At)
                            && !(Attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                            auto Cursor = std::make_unique<ArchiveDirectoryCursor>(At, Id, Prefix);
                            if (Cursor->Open(Path)) return std::unique_ptr<IEntryCursor>(std::move(Cursor));
                        }
                        if (Context.incrementalEnumeration_)
                            return std::unique_ptr<IEntryCursor>(new NativeMutationCursor(std::move(At), Id, Prefix, std::move(Recovery)));
                        if (Context.freshEnumerationMetadata_ && Context.allowUnavailableChildMetadata_
                            && hc::folders::IsNetwork(At) && !native::IsRedirectedPath(Path)) {
                            if (readNetworkDirectory(At, Path, Id, Prefix, Context, Entries))
                                return std::unique_ptr<IEntryCursor>(new SnapshotCursor(std::move(Entries), Id));
                            if (const auto Failure = Context.Check(Id)) return *Failure;
                            Entries.clear();
                        }
                        WIN32_FIND_DATAW Found{};
                        const auto Handle = Recovery.Invoke([&] {
                            const auto Pattern = Path + (Path.ends_with(L'\\') || Path.ends_with(L'/') ? L"*" : L"\\*");
                            return native::FindFirstCompatible([&](DWORD Flags) {
                                const auto Info = Context.allowUnavailableChildMetadata_ ? FindExInfoStandard : FindExInfoBasic;
                                return FindFirstFileExW(Pattern.c_str(), Info, &Found, FindExSearchNameMatch, nullptr, Flags);
                            }, Context);
                        }, [](HANDLE Value) { return Value == INVALID_HANDLE_VALUE; }, Context);
                        if (Handle == INVALID_HANDLE_VALUE)
                        {
                            const auto Code = GetLastError();
                            if (const auto Failure = Context.Check(Id)) return *Failure;
                            if (Code != ERROR_FILE_NOT_FOUND) return DirectoryError(Code, Id, At.root_, "first-entry", &Recovery);
                        }
                        else
                        {
                            auto Close = qScopeGuard([&] { FindClose(Handle); });
                            bool MetadataWarning = false;
                            do
                            {
                                if (const auto Failure = Context.Check(Id)) return *Failure;
                                if (wcscmp(Found.cFileName, L".") == 0 || wcscmp(Found.cFileName, L"..") == 0) continue;
                                if (Entries.size() >= Context.EnumerationLimit()) return Error{ErrorCategory::BudgetExceeded, "entry-limit", Id};
                                const auto Name = Utf8(Found.cFileName);
                                WIN32_FILE_ATTRIBUTE_DATA Data{Found.dwFileAttributes, Found.ftCreationTime, Found.ftLastAccessTime, Found.ftLastWriteTime, Found.nFileSizeHigh, Found.nFileSizeLow};
                                const auto ChildPath = At.root_ + (At.root_.ends_with('\\') ? "" : "\\") + Name;
                                auto ActualRevision = Revision(Data);
                                bool HasRevision = true;
                                DWORD MetadataError = ERROR_SUCCESS;
                                // NTFS directory enumeration can retain a cached
                                // mtime after children change. Use the same metadata
                                // source as Stat so a fresh snapshot is revalidatable.
                                if (((Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || Context.freshEnumerationMetadata_)
                                    && !ReadAttributes(FilePath(ChildPath), Data, &ActualRevision)) {
                                    const auto Code = GetLastError();
                                    MetadataError = Code;
                                    if (const auto Failure = Context.Check(Id)) return *Failure;
                                    // Listing a readable parent must not disappear because
                                    // one child (e.g. System Volume Information) is protected.
                                    // Browsing may use FindFirstFile metadata, without claiming
                                    // a verified revision. Mutation planning still requires it.
                                    if ((Context.freshEnumerationMetadata_ && !Context.allowUnavailableChildMetadata_)
                                        || (!Context.allowUnavailableChildMetadata_ && Code != ERROR_ACCESS_DENIED && Code != ERROR_SHARING_VIOLATION))
                                        return DirectoryError(Code, Id, ChildPath, "child-metadata", &Recovery);
                                    if (!MetadataWarning && Code != ERROR_ACCESS_DENIED && Code != ERROR_SHARING_VIOLATION)
                                    { MetadataWarning = true; LogDirectoryError(Code, ChildPath, "child-metadata-fallback", &Recovery); }
                                    HasRevision = false;
                                }
                                auto Item = Entry(Id, Prefix, {Kind, ChildPath}, Name, Data);
                                if (HasRevision) Item.id_.revision_ = std::move(ActualRevision);
                                else { Item.hints_["nativeListingRevision"] = Item.id_.revision_->token_; Item.id_.revision_.reset(); Item.hints_["comparisonError"] = "win32:" + std::to_string(MetadataError); }
                                if (Found.cAlternateFileName[0]) Item.hints_["nativeAlternateName"] = Utf8(Found.cAlternateFileName);
                                if (Found.dwReserved0) Item.hints_["reparseTag"] = std::to_string(Found.dwReserved0);
                                Entries.push_back(std::move(Item));
                            } while (FindNextFileW(Handle, &Found));
                            const auto Code = GetLastError();
                            if (Code != ERROR_NO_MORE_FILES) return DirectoryError(Code, Id, At.root_, "next-entry", &Recovery);
                            VerifiedRedirectedChildren = Context.freshEnumerationMetadata_ && !Context.allowUnavailableChildMetadata_
                                && native::IsRedirectedPath(Path);
                        }
                    }
                    if (const auto Failure = Context.Check(Id)) return *Failure;
                    return std::unique_ptr<IEntryCursor>(new SnapshotCursor(std::move(Entries), Id, VerifiedRedirectedChildren));
                }, Context.workerRead_);
            }
            Task<EntrySnapshot> Stat(ResourceId Resource, OperationContext Context) override
            {
                return Run<EntrySnapshot>([Resource = std::move(Resource), Context, Id = id_, Prefix = session_]() -> Result<EntrySnapshot> {
                    operations::OperationMetric Timing("native.stat", 0, true);
                    if (const auto Failure = Context.Check(Id)) return *Failure;
                    if (!(Resource.providerId_ == Id) || !Resource.key_.starts_with(Prefix)) return Error{ErrorCategory::NotFound, "foreign-session", Id, Resource};
                    const auto At = ParseLocator(std::string_view(Resource.key_).substr(Prefix.size()));
                    if (!At.HasValue()) return At.Failure();
                    WIN32_FILE_ATTRIBUTE_DATA Data{};
                    ResourceRevision ActualRevision;
                    BY_HANDLE_FILE_INFORMATION Info{};
                    // A redirected revision is fully described by basic information and size.
                    // Legacy revisions still need the full handle snapshot for the fallback below.
                    const bool RedirectedRevision = Resource.revision_ && Resource.revision_->token_.starts_with("rdp:");
                    if (!ReadAttributes(FilePath(At.Value().root_), Data, &ActualRevision, RedirectedRevision ? nullptr : &Info))
                        return NativeError(GetLastError(), Id);
                    auto Value = Entry(Id, Prefix, At.Value(), QFileInfo(QString::fromUtf8(At.Value().root_)).fileName().toStdString(), Data);
                    Value.id_.revision_ = std::move(ActualRevision);
                    if (Resource.revision_ && *Resource.revision_ != *Value.id_.revision_
                        && (RedirectedRevision || !native::MatchesRevision(*Resource.revision_, Info)))
                        return Error{ErrorCategory::StaleRevision, "revision-changed", Id, Resource, false, "refresh"};
                    return Value;
                }, Context.workerRead_);
            }
            Task<std::optional<ContentProducer>> PrepareContent(ResourceId Resource, OperationContext Context) override
            {
                using Prepared = std::optional<ContentProducer>;
                if ((kind_ != LocatorKind::Local && kind_ != LocatorKind::Smb) || Context.workload_.IsAutomatic() || !Resource.revision_) return Ready<Prepared>(Prepared{});
                if (Context.expectedWriteBytes_ && *Context.expectedWriteBytes_ <= 1024 * 1024) return Ready<Prepared>(Prepared{});
                // Redirected snapshots use the streaming reader below. Decline before
                // a remote Stat merely to rediscover the transport. OpenRead still
                // checks the source revision on its pinned handle.
                if (Resource.revision_->token_.starts_with("rdp:")) return Ready<Prepared>(Prepared{});
                // Some product targets use an older NTDDI header guard. The flag
                // itself is available at runtime starting with Windows 10 19041.
                static const bool CopyAvailable = [] {
                    using VersionFunction = LONG(WINAPI*)(OSVERSIONINFOW*);
                    const auto Version = reinterpret_cast<VersionFunction>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
                    OSVERSIONINFOW Info{}; Info.dwOSVersionInfoSize = sizeof(Info);
                    return Version && Version(&Info) >= 0 && (Info.dwMajorVersion > 10 || (Info.dwMajorVersion == 10 && Info.dwBuildNumber >= 19041));
                }();
                if (!CopyAvailable) return Ready<Prepared>(Prepared{});
                auto Entry = Stat(Resource, Context).get(); if (!Entry.HasValue()) return Ready<Prepared>(Entry.Failure());
                // A single-buffer transfer avoids CopyFile2 setup.
                // Cold small/mixed trials favour this route.
                if (Entry.Value().size_ <= 1024 * 1024 || native::IsRedirectedPath(FilePath(Entry.Value().locator_.root_))) return Ready<Prepared>(Prepared{});
                constexpr DWORD Special = FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_ENCRYPTED | FILE_ATTRIBUTE_COMPRESSED;
                if (Entry.Value().directory_ || (Entry.Value().attributes_ & Special)) return Ready<Prepared>(Prepared{});
                Context.denyConcurrentMutation_ = true;
                auto Pin = OpenRead(Resource, Context).get(); if (!Pin.HasValue()) return Ready<Prepared>(Pin.Failure());
                ContentProducer Producer;
                Producer.copyToNewFile_ = [Pin = std::move(Pin.Value()), Path = FilePath(Entry.Value().locator_.root_), Id = id_, Revision = *Resource.revision_]
                    (const std::string& Output, OperationContext Context, std::string& OutputIdentity) -> Result<Unit> {
                    if (const auto Stop = Context.Check(Id)) return *Stop;
                    COPYFILE2_EXTENDED_PARAMETERS Parameters{}; Parameters.dwSize = sizeof(Parameters);
                    constexpr DWORD SkipAlternateStreams = 0x00008000;
                    Parameters.dwCopyFlags = COPY_FILE_FAIL_IF_EXISTS | SkipAlternateStreams;
                    struct CallbackState {
                        OperationContext& context_;
                        const ResourceRevision& revision_;
                        const std::wstring& path_;
                        std::string& outputIdentity_;
                        bool sourceChanged_ = false;
                        DWORD identityError_ = ERROR_SUCCESS;
                    };
                    CallbackState Callback{Context, Revision, Path, OutputIdentity};
                    Parameters.pvCallbackContext = &Callback;
                    Parameters.pProgressRoutine = [](const COPYFILE2_MESSAGE* Message, void* Opaque) -> COPYFILE2_MESSAGE_ACTION {
                        auto& Callback = *static_cast<CallbackState*>(Opaque); const auto& Context = Callback.context_;
                        try {
                            if (Message->Type == COPYFILE2_CALLBACK_STREAM_STARTED) {
                                BY_HANDLE_FILE_INFORMATION Info{};
                                if (!GetFileInformationByHandle(Message->Info.StreamStarted.hDestinationFile, &Info)) {
                                    Callback.identityError_ = GetLastError(); return COPYFILE2_PROGRESS_CANCEL;
                                }
                                Callback.outputIdentity_ = native::PersistentIdentity(Message->Info.StreamStarted.hDestinationFile, Info);
                                if (!GetFileInformationByHandle(Message->Info.StreamStarted.hSourceFile, &Info)
                                    || !native::MatchesRevision(Callback.revision_, Info, Message->Info.StreamStarted.hSourceFile, Callback.path_)) {
                                    Callback.sourceChanged_ = true; return COPYFILE2_PROGRESS_CANCEL;
                                }
                            }
                            while (Context.pauseRequested_ && Context.pauseRequested_()) {
                                if (Context.Check({"local"})) return COPYFILE2_PROGRESS_CANCEL;
                                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                            }
                            if (Context.Check({"local"})) return COPYFILE2_PROGRESS_CANCEL;
                            if (Context.progress_ && Message->Type == COPYFILE2_CALLBACK_CHUNK_FINISHED)
                                Context.progress_(Message->Info.ChunkFinished.uliTotalBytesTransferred.QuadPart);
                            return COPYFILE2_PROGRESS_CONTINUE;
                        } catch (...) { return COPYFILE2_PROGRESS_CANCEL; }
                    };
                    const auto Code = CopyFile2(Path.c_str(), FilePath(Output).c_str(), &Parameters);
                    if (const auto Stop = Context.Check(Id)) return *Stop;
                    if (Callback.sourceChanged_) return Error{ErrorCategory::StaleRevision, "native-copy-source-changed", Id};
                    if (Callback.identityError_) return NativeError(Callback.identityError_, Id);
                    if (FAILED(Code)) return NativeError(HRESULT_CODE(Code), Id);
                    return Unit{};
                };
                return Ready<Prepared>(Prepared{std::move(Producer)});
            }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Resource, OperationContext Context) override
            {
                return Run<std::shared_ptr<IReadStream>>([Resource = std::move(Resource), Context, Id = id_, Prefix = session_]() -> Result<std::shared_ptr<IReadStream>> {
                    operations::OperationMetric Timing("native.open-read", 0, true);
                    if (const auto Failure = Context.Check(Id)) return *Failure;
                    if (!(Resource.providerId_ == Id) || !Resource.key_.starts_with(Prefix)) return Error{ErrorCategory::NotFound, "foreign-session", Id, Resource};
                    const auto At = ParseLocator(std::string_view(Resource.key_).substr(Prefix.size()));
                    if (!At.HasValue()) return At.Failure();
                    auto State = std::make_shared<FileState>();
                    State->provider_ = Id;
                    const DWORD Share = Context.denyConcurrentMutation_ ? FILE_SHARE_READ : FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
                    const auto Path = FilePath(At.Value().root_);
                    State->handle_ = CreateFileW(Path.c_str(), GENERIC_READ, Share,
                        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
                    if (State->handle_ == INVALID_HANDLE_VALUE) return NativeError(GetLastError(), Id);
                    BY_HANDLE_FILE_INFORMATION Info{};
                    const bool RedirectedInfo = Context.denyConcurrentMutation_ && native::IsRedirectedPath(Path)
                        && native::ReadRedirectedBasicAndSize(State->handle_, Info);
                    if (!RedirectedInfo && !GetFileInformationByHandle(State->handle_, &Info)) return NativeError(GetLastError(), Id);
                    // The copy handle denies writers. Its final data packet can carry EOF, saving a remote read per file.
                    if (Context.denyConcurrentMutation_ && GetFileType(State->handle_) == FILE_TYPE_DISK)
                        State->pinnedSize_ = (std::uint64_t(Info.nFileSizeHigh) << 32) | Info.nFileSizeLow;
                    if (Resource.revision_ && !native::MatchesRevision(*Resource.revision_, Info, State->handle_, Path)) return Error{ErrorCategory::StaleRevision, "revision-changed", Id, Resource};
                    if (const auto Failure = Context.Check(Id)) return *Failure;
                    return std::shared_ptr<IReadStream>(new FileStream(std::move(State)));
                }, Context.workerRead_);
            }
        private:
            LocatorKind kind_;
            ProviderId id_;
            std::string session_;
        };

        using CatalogReader = std::function<Result<std::vector<EntrySnapshot>>(const Locator&, const OperationContext&)>;
        class CatalogProvider final : public IStorageProvider
        {
        public:
            CatalogProvider(ProviderId Id, CatalogReader Reader) : id_(std::move(Id)), reader_(std::move(Reader)), session_(Session()) {}
            ProviderId Id() const override { return id_; }
            Task<SupportDecision> Supports(Operation Request, OperationContext Context) override
            {
                if (const auto Failure = Context.Check(id_)) return Ready<SupportDecision>(*Failure);
                if (Request == Operation::OpenRead)
                    return Ready<SupportDecision>(SupportDecision{Availability::Conditional, "materialization-required", true, false, {"content-materializer"}});
                if (Request == Operation::Stat && id_.value_ == "shell")
                    return Ready<SupportDecision>(SupportDecision{Availability::Unsupported, "shell-stat-requires-binding"});
                return Ready<SupportDecision>(Request == Operation::Write
                    ? SupportDecision{Availability::Unsupported, "read-only-contract"}
                    : SupportDecision{Availability::Supported, "catalog-read"});
            }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext Context) override
            {
                return Run<std::unique_ptr<IEntryCursor>>([Reader = reader_, At = std::move(At), Context, Id = id_, Prefix = session_]() -> Result<std::unique_ptr<IEntryCursor>> {
                    if (const auto Failure = Context.Check(Id)) return *Failure;
                    auto Items = Reader(At, Context);
                    if (!Items.HasValue()) return Items.Failure();
                    if (Items.Value().size() > Context.EnumerationLimit()) return Error{ErrorCategory::BudgetExceeded, "entry-limit", Id};
                    for (auto& Item : Items.Value())
                    {
                        Item.id_.providerId_ = Id;
                        Item.id_.key_ = Prefix + Serialize(Item.locator_);
                        Item.id_.scope_ = IdentityScope::NavigationSession;
                    }
                    if (const auto Failure = Context.Check(Id)) return *Failure;
                    return std::unique_ptr<IEntryCursor>(new SnapshotCursor(std::move(Items.Value()), Id));
                });
            }
            Task<EntrySnapshot> Stat(ResourceId Resource, OperationContext Context) override
            {
                return Run<EntrySnapshot>([Reader = reader_, Resource = std::move(Resource), Context, Id = id_, Prefix = session_]() -> Result<EntrySnapshot> {
                    if (const auto Failure = Context.Check(Id)) return *Failure;
                    if (!(Resource.providerId_ == Id) || !Resource.key_.starts_with(Prefix)) return Error{ErrorCategory::NotFound, "foreign-session", Id, Resource};
                    const auto Parsed = ParseLocator(std::string_view(Resource.key_).substr(Prefix.size()));
                    if (!Parsed.HasValue()) return Parsed.Failure();
                    auto Parent = Parsed.Value();
                    if (Parent.kind_ != LocatorKind::Archive)
                        return Error{ErrorCategory::Unsupported, "shell-stat-requires-binding", Id, Resource};
                    auto& Path = Parent.nesting_.back().entry_;
                    const auto Slash = Path.find_last_of('/');
                    Path = Slash == 0 ? "/" : Path.substr(0, Slash);
                    auto Items = Reader(Parent, Context);
                    if (!Items.HasValue()) return Items.Failure();
                    for (auto& Item : Items.Value())
                    {
                        if (!(Item.locator_ == Parsed.Value())) continue;
                        if (Resource.revision_ && Resource.revision_ != Item.id_.revision_) return Error{ErrorCategory::StaleRevision, "revision-changed", Id, Resource};
                        Item.id_ = Resource;
                        return Item;
                    }
                    return Error{ErrorCategory::NotFound, "entry-not-found", Id, Resource};
                });
            }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Resource, OperationContext Context) override
            {
                if (const auto Failure = Context.Check(id_)) return Ready<std::shared_ptr<IReadStream>>(*Failure);
                return Ready<std::shared_ptr<IReadStream>>(Error{ErrorCategory::Unsupported, "materialization-required", id_, Resource, false, "use-legacy-viewer"});
            }
        private:
            ProviderId id_;
            CatalogReader reader_;
            std::string session_;
        };

        Result<std::vector<EntrySnapshot>> ReadShell(const Locator& At, const OperationContext& Context)
        {
            const ProviderId Id{"shell"};
            if (At.kind_ != LocatorKind::Shell || At.root_.empty()) return Error{ErrorCategory::InvalidRequest, "shell-location", Id};
            const auto Initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            if (FAILED(Initialized)) return NativeError(Initialized, Id);
            auto Uninitialize = qScopeGuard([] { CoUninitialize(); });
            PIDLIST_ABSOLUTE Root = nullptr;
            auto Status = SHParseDisplayName(Wide(At.root_).c_str(), nullptr, &Root, 0, nullptr);
            if (FAILED(Status)) return NativeError(Status, Id);
            auto FreeRoot = qScopeGuard([&] { CoTaskMemFree(Root); });
            IShellFolder* Desktop = nullptr;
            Status = SHGetDesktopFolder(&Desktop);
            if (FAILED(Status)) return NativeError(Status, Id);
            auto FreeDesktop = qScopeGuard([&] { Desktop->Release(); });
            IShellFolder* Folder = nullptr;
            Status = Desktop->BindToObject(Root, nullptr, IID_PPV_ARGS(&Folder));
            if (FAILED(Status)) return NativeError(Status, Id);
            auto FreeFolder = qScopeGuard([&] { Folder->Release(); });
            IEnumIDList* Enumerator = nullptr;
            // Network discovery may wait for slow/offline devices. Ask the
            // shell for its quickly enumerable snapshot; refresh can discover
            // later arrivals without holding the previous panel for a timeout.
            // QSHChangeNotify subscribes to the network namespace and invalidates
            // active network panels when asynchronous discovery adds entries.
            const bool Network = At.root_ == "::{F02C1A0D-BE21-4350-88B0-7367FC96EF3C}";
            const bool Computer = hc::ui::IsDriveList(At);
            const SHCONTF Flags = Network ? SHCONTF_FOLDERS | SHCONTF_FASTITEMS | SHCONTF_ENABLE_ASYNC
                : SHCONTF_FOLDERS | SHCONTF_NONFOLDERS | SHCONTF_INCLUDEHIDDEN;
            Status = Folder->EnumObjects(nullptr, Flags, &Enumerator);
            if (FAILED(Status)) return NativeError(Status, Id);
            std::vector<EntrySnapshot> Entries;
            if (!Enumerator) return Entries;
            auto FreeEnumerator = qScopeGuard([&] { Enumerator->Release(); });
            for (;;)
            {
                if (const auto Failure = Context.Check(Id)) return *Failure;
                PITEMID_CHILD Child = nullptr;
                Status = Enumerator->Next(1, &Child, nullptr);
                if (Status == S_FALSE) break;
                if (FAILED(Status)) return NativeError(Status, Id);
                auto FreeChild = qScopeGuard([&] { CoTaskMemFree(Child); });
                if (Entries.size() >= Context.EnumerationLimit()) return Error{ErrorCategory::BudgetExceeded, "entry-limit", Id};
                const auto Absolute = ILCombine(Root, Child);
                if (!Absolute) return Error{ErrorCategory::Internal, "shell-id-allocation", Id};
                auto FreeAbsolute = qScopeGuard([&] { CoTaskMemFree(Absolute); });
                PWSTR Name = nullptr, Parsing = nullptr;
                Status = SHGetNameFromIDList(Absolute, SIGDN_NORMALDISPLAY, &Name);
                if (FAILED(Status)) return NativeError(Status, Id);
                auto FreeName = qScopeGuard([&] { CoTaskMemFree(Name); });
                Status = SHGetNameFromIDList(Absolute, SIGDN_DESKTOPABSOLUTEPARSING, &Parsing);
                if (FAILED(Status)) return NativeError(Status, Id);
                auto FreeParsing = qScopeGuard([&] { CoTaskMemFree(Parsing); });
                // HIDDEN/SYSTEM can query redirected media before publishing the list.
                // Computer children only need the namespace navigation attribute.
                SFGAOF Attributes = Computer ? SFGAO_FOLDER : SFGAO_FOLDER | SFGAO_HIDDEN | SFGAO_SYSTEM;
                PCUITEMID_CHILD ChildArray[] = {Child};
                Status = Folder->GetAttributesOf(1, ChildArray, &Attributes);
                if (FAILED(Status)) return NativeError(Status, Id);
                EntrySnapshot Value;
                Value.name_ = Utf8(Name);
                Value.locator_ = {LocatorKind::Shell, Utf8(Parsing)};
                Value.directory_ = (Attributes & SFGAO_FOLDER) != 0;
                Value.attributes_ = (Value.directory_ ? FILE_ATTRIBUTE_DIRECTORY : 0)
                    | ((Attributes & SFGAO_HIDDEN) ? FILE_ATTRIBUTE_HIDDEN : 0)
                    | ((Attributes & SFGAO_SYSTEM) ? FILE_ATTRIBUTE_SYSTEM : 0);
                Value.hints_["shellPidl"] = QByteArray(reinterpret_cast<const char*>(Absolute), ILGetSize(Absolute)).toBase64().toStdString();
                PWSTR FilePath = nullptr;
                if (SUCCEEDED(SHGetNameFromIDList(Absolute, SIGDN_FILESYSPATH, &FilePath)))
                {
                    Value.hints_["filesystemPath"] = Utf8(FilePath);
                    CoTaskMemFree(FilePath);
                }
                Entries.push_back(std::move(Value));
            }
            return Entries;
        }
    }

    std::unique_ptr<IEntryCursor> NativeDirectoryCursor(void* Directory, Locator At)
    {
        auto Cursor = std::make_unique<ArchiveDirectoryCursor>(std::move(At), ProviderId{"local"}, "");
        if (!Cursor->Attach(Directory)) return {};
        return Cursor;
    }

    std::shared_ptr<IStorageProvider> MakeNativeReadProvider(LocatorKind Kind)
    {
        return std::make_shared<NativeProvider>(Kind);
    }
    QString NativeTypeDescription(const EntrySnapshot& Entry)
    {
        if (const auto It = Entry.hints_.find("typeDescription"); It != Entry.hints_.end()) return QString::fromStdString(It->second);
        // 네이티브 공급자(NativeProvider의 ID)의 파일만 셸 연결 이름을 쓴다. 압축 · 플러그인 · 셸 항목은 예전처럼 비어 있다.
        if (Entry.directory_ || (Entry.id_.providerId_.value_ != "local" && Entry.id_.providerId_.value_ != "smb")) return {};
        const auto Extension = NativeExtension(Entry.name_);
        return Extension.isEmpty() ? QString{} : TypeDescription(Extension);
    }
    Result<EntrySnapshot> BindNativeSnapshot(IStorageProvider& Provider, EntrySnapshot Entry)
    {
        if (auto* Native = dynamic_cast<NativeProvider*>(&Provider)) return Native->BindSnapshot(std::move(Entry));
        return Error{ErrorCategory::Unsupported, "native-snapshot-provider"};
    }

    namespace
    {
        // Some Computer namespace extensions block inside IEnumIDList::Next even
        // with FASTITEMS. Never make the visible drive list wait for that call.
        // One process-wide worker warms names/PIDLs/redirected and virtual drives;
        // subsequent navigation reuses that snapshot while it is refreshed.
        struct ComputerSnapshot
        {
            std::mutex mutex_;
            std::vector<EntrySnapshot> entries_;
            bool busy_ = false;
            std::chrono::steady_clock::time_point attempted_{};
        };

        Result<std::vector<EntrySnapshot>> ReadComputer(const OperationContext& Context)
        {
            const ProviderId Id{"shell"};
            if (const auto Failure = Context.Check(Id)) return *Failure;
            static const auto Cache = std::make_shared<ComputerSnapshot>();
            std::vector<EntrySnapshot> Entries;
            bool Start = false;
            {
                std::lock_guard Lock(Cache->mutex_);
                Entries = Cache->entries_;
                const auto Now = std::chrono::steady_clock::now();
                Start = !Cache->busy_ && Now - Cache->attempted_ > std::chrono::seconds(5);
                if (Start) { Cache->busy_ = true; Cache->attempted_ = Now; }
            }
            if (Start) {
                try {
                    std::thread([State = Cache] {
                        bool Changed = false;
                        try {
                            auto Result = ReadShell({LocatorKind::Shell, "::{20D04FE0-3AEA-1069-A2D8-08002B30309D}"}, {});
                            if (Result.HasValue()) {
                                std::lock_guard Lock(State->mutex_);
                                const auto& Fresh = Result.Value();
                                Changed = Fresh.size() != State->entries_.size();
                                for (std::size_t Index = 0; !Changed && Index < Fresh.size(); ++Index) {
                                    const auto& A = Fresh[Index]; const auto& B = State->entries_[Index];
                                    Changed = A.name_ != B.name_ || A.locator_ != B.locator_
                                        || A.attributes_ != B.attributes_ || A.hints_ != B.hints_;
                                }
                                State->entries_ = std::move(Result.Value());
                            }
                        } catch (...) { /* Keep the last usable snapshot; later navigation retries. */ }
                        {
                            std::lock_guard Lock(State->mutex_);
                            State->busy_ = false;
                        }
                        if (Changed && SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
                            PIDLIST_ABSOLUTE Computer = nullptr;
                            if (SUCCEEDED(SHGetKnownFolderIDList(FOLDERID_ComputerFolder, 0, nullptr, &Computer))) {
                                SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_IDLIST, Computer, nullptr);
                                CoTaskMemFree(Computer);
                            }
                            CoUninitialize();
                        }
                    }).detach();
                } catch (...) {
                    std::lock_guard Lock(Cache->mutex_);
                    Cache->busy_ = false;
                }
            }
            // GetLogicalDrives reads drive mappings without opening their roots.
            // Keep shell-only children, but immediately drop removed drive letters.
            const DWORD Drives = GetLogicalDrives();
            if (!Drives) return NativeError(GetLastError(), Id);
            std::erase_if(Entries, [&](const EntrySnapshot& Item) {
                const int Letter = hc::ui::DriveLetterSortKey(Item);
                return Letter < 26 && !(Drives & (DWORD(1) << Letter));
            });
            for (int Letter = 0; Letter < 26; ++Letter) {
                if (!(Drives & (DWORD(1) << Letter))) continue;
                if (std::any_of(Entries.begin(), Entries.end(), [&](const EntrySnapshot& Item) {
                    return hc::ui::DriveLetterSortKey(Item) == Letter;
                })) continue;
                EntrySnapshot Item;
                const std::string Path = std::string(1, char('A' + Letter)) + ":\\";
                Item.name_ = Path;
                Item.locator_ = {LocatorKind::Shell, Path};
                Item.directory_ = true; Item.attributes_ = FILE_ATTRIBUTE_DIRECTORY;
                Item.hints_["filesystemPath"] = Path;
                Entries.push_back(std::move(Item));
            }
            return Entries;
        }
    }

    std::shared_ptr<IStorageProvider> MakeShellReadProvider(std::string RootParsingName)
    {
        return std::make_shared<CatalogProvider>(ProviderId{"shell"}, [Root = std::move(RootParsingName)](const Locator& At, const OperationContext& Context) {
            const auto Location = At.root_.empty() ? Locator{LocatorKind::Shell, Root} : At;
            return hc::ui::IsDriveList(Location) ? ReadComputer(Context) : ReadShell(Location, Context);
        });
    }

    std::shared_ptr<IStorageProvider> MakeArchiveReadProvider(Locator Root, std::vector<SnapshotDirectory> Directories)
    {
        return std::make_shared<CatalogProvider>(ProviderId{"wcx"}, [Root = std::move(Root), Directories = std::move(Directories)](const Locator& At, const OperationContext&) -> Result<std::vector<EntrySnapshot>> {
            if (At.kind_ != LocatorKind::Archive || At.root_ != Root.root_) return Error{ErrorCategory::InvalidRequest, "archive-location", {"wcx"}};
            for (const auto& [Location, Entries] : Directories)
                if (Location == At) return Entries;
            return Error{ErrorCategory::NotFound, "archive-directory-not-found", {"wcx"}};
        });
    }
}
