#pragma once
#include "commonLibs/storage/entryIndex.hpp"
#include "commonLibs/storage/writableStorage.hpp"
#include <QByteArray>
#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <set>

// A file server held in memory. It drives the coordinator's choices between
// server-side copy, stream copy and rename without a network or a real share.
namespace hc::storage::test
{
    struct MemoryShare
    {
        struct File { QByteArray bytes_; std::uint64_t id_ = 0; std::uint32_t attributes_ = 0x20; };
        mutable std::mutex guard_;
        std::map<std::string, File> files_;
        std::set<std::string> folders_;
        std::uint64_t nextId_ = 1;
        // Requests seen by the server.
        int keys_ = 0, serverRequests_ = 0, reads_ = 0, appends_ = 0, stages_ = 0, aborted_ = 0, commits_ = 0;
        int renames_ = 0, replacements_ = 0, removes_ = 0;
        std::uint64_t seekOffset_ = 0;
        int activeStages_ = 0, mostStages_ = 0;
        // Copies one bounded part. Empty: the server refuses every key.
        std::function<Result<ServerCopyStep>(int Request, std::uint64_t Offset, std::uint64_t Bytes, const OperationContext&)> serverCopy_;
        // Injected failure of one step for one path; empty means success.
        std::function<std::optional<Error>(const char* Step, const std::string& Path)> fail_;
        bool canRename_ = false, canReplace_ = false;
        // Bytes in the named streams of every file; no value: no stream support.
        std::optional<std::uint64_t> streamBytes_;
        int streamCopies_ = 0;
        // Completed mutations in order, such as "commit \\\\server\\share\\file".
        std::vector<std::string> events_;
        void Record(const char* Step, const std::string& Path) { const std::lock_guard Lock(guard_); events_.push_back(std::string(Step) + " " + Path); }

        void Put(const std::string& Path, QByteArray Bytes, std::uint32_t Attributes = 0x20)
        { const std::lock_guard Lock(guard_); files_[Path] = {std::move(Bytes), nextId_++, Attributes}; }
        std::optional<QByteArray> Get(const std::string& Path) const
        {
            const std::lock_guard Lock(guard_);
            const auto Found = files_.find(Path);
            return Found == files_.end() ? std::optional<QByteArray>{} : Found->second.bytes_;
        }
        std::optional<Error> Failed(const char* Step, const std::string& Path) const { return fail_ ? fail_(Step, Path) : std::nullopt; }
        std::optional<EntrySnapshot> Find(const Locator& At) const
        {
            const std::lock_guard Lock(guard_);
            EntrySnapshot Entry;
            Entry.locator_ = At; Entry.name_ = At.root_.substr(At.root_.find_last_of('\\') + 1);
            Entry.id_ = {{"smb"}, At.root_, IdentityScope::NavigationSession, {}};
            if (folders_.contains(At.root_)) {
                Entry.directory_ = true; Entry.attributes_ = 0x10; Entry.id_.revision_ = ResourceRevision{"folder:" + At.root_};
                return Entry;
            }
            const auto Found = files_.find(At.root_);
            if (Found == files_.end()) return {};
            Entry.size_ = std::uint64_t(Found->second.bytes_.size()); Entry.attributes_ = Found->second.attributes_;
            Entry.id_.revision_ = ResourceRevision{std::to_string(Found->second.id_)};
            return Entry;
        }
    };

    class MemoryStream final : public IReadStream
    {
    public:
        MemoryStream(std::shared_ptr<MemoryShare> Share, QByteArray Bytes) : share_(std::move(Share)), bytes_(std::move(Bytes)) {}
        bool CanSeek() const override { return true; }
        Task<ReadChunk> Read(std::size_t MaxBytes, OperationContext) override
        {
            { const std::lock_guard Lock(share_->guard_); ++share_->reads_; }
            const auto Count = std::min<std::uint64_t>(MaxBytes, std::uint64_t(bytes_.size()) - offset_);
            const auto* Begin = reinterpret_cast<const std::byte*>(bytes_.constData()) + offset_;
            ReadChunk Chunk; Chunk.bytes_.assign(Begin, Begin + Count); offset_ += Count;
            Chunk.eof_ = offset_ == std::uint64_t(bytes_.size());
            return Ready<ReadChunk>(std::move(Chunk));
        }
        Task<Unit> Seek(std::uint64_t Offset, OperationContext) override
        {
            { const std::lock_guard Lock(share_->guard_); share_->seekOffset_ = Offset; }
            offset_ = Offset; return Ready<Unit>(Unit{});
        }
        std::shared_ptr<const ServerCopyKey> RequestServerCopyKey(const Locator&, OperationContext) override
        {
            const std::lock_guard Lock(share_->guard_); ++share_->keys_;
            source_ = std::make_shared<ServerCopyKey>(); source_->server_ = "memory";
            // The server finds the open file by its key, as a real one does.
            const auto* Address = this; std::memcpy(source_->bytes_.data(), &Address, sizeof(Address));
            return source_;
        }
        const QByteArray& Bytes() const { return bytes_; }
    private:
        std::shared_ptr<MemoryShare> share_;
        QByteArray bytes_;
        std::uint64_t offset_ = 0;
        std::shared_ptr<ServerCopyKey> source_;
    };

    class MemoryReader final : public IStorageProvider
    {
    public:
        explicit MemoryReader(std::shared_ptr<MemoryShare> Share) : share_(std::move(Share)) {}
        ProviderId Id() const override { return {"smb"}; }
        bool SupportsParallelReads() const override { return true; }
        Task<SupportDecision> Supports(Operation, OperationContext) override { return Ready<SupportDecision>(SupportDecision{Availability::Supported}); }
        Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext) override
        {
            class Cursor final : public IEntryCursor
            {
            public:
                std::vector<EntrySnapshot> entries_;
                Task<EntryPage> Next(std::size_t MaxItems, OperationContext) override
                {
                    EntryPage Page; const auto Count = std::min(MaxItems, entries_.size());
                    Page.entries_.assign(entries_.begin(), entries_.begin() + std::ptrdiff_t(Count));
                    entries_.erase(entries_.begin(), entries_.begin() + std::ptrdiff_t(Count));
                    Page.end_ = entries_.empty(); return Ready<EntryPage>(std::move(Page));
                }
            };
            std::vector<std::string> Children;
            {
                const std::lock_guard Lock(share_->guard_);
                const auto Prefix = At.root_ + "\\";
                const auto Add = [&](const std::string& Path) { if (Path.starts_with(Prefix) && Path.find('\\', Prefix.size()) == Path.npos) Children.push_back(Path); };
                for (const auto& [Path, File] : share_->files_) Add(Path);
                for (const auto& Path : share_->folders_) Add(Path);
            }
            auto Result = std::make_unique<Cursor>();
            for (const auto& Path : Children) if (auto Entry = share_->Find({LocatorKind::Smb, Path})) Result->entries_.push_back(std::move(*Entry));
            return Ready<std::unique_ptr<IEntryCursor>>(std::unique_ptr<IEntryCursor>(std::move(Result)));
        }
        Task<CopyExtras> CopyExtrasAt(Locator, OperationContext) override { return Ready<CopyExtras>(CopyExtras{false, share_->streamBytes_.has_value()}); }
        Task<EntrySnapshot> Stat(ResourceId Id, OperationContext Context) override { return Resolve({LocatorKind::Smb, Id.key_}, std::move(Context)); }
        Task<EntrySnapshot> Resolve(Locator At, OperationContext) override
        {
            auto Entry = share_->Find(At);
            if (!Entry) return Ready<EntrySnapshot>(Error{ErrorCategory::NotFound, "win32:2", Id()});
            return Ready<EntrySnapshot>(std::move(*Entry));
        }
        Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Resource, OperationContext) override
        {
            using Opened = std::shared_ptr<IReadStream>;
            if (const auto Failure = share_->Failed("open", Resource.key_)) return Ready<Opened>(*Failure);
            const auto Entry = share_->Find({LocatorKind::Smb, Resource.key_});
            if (!Entry) return Ready<Opened>(Error{ErrorCategory::NotFound, "win32:2", Id()});
            if (Resource.revision_ && Resource.revision_ != Entry->id_.revision_) return Ready<Opened>(Error{ErrorCategory::StaleRevision, "revision-changed", Id()});
            return Ready<Opened>(Opened(std::make_shared<MemoryStream>(share_, *share_->Get(Resource.key_))));
        }
    private:
        std::shared_ptr<MemoryShare> share_;
    };

    // A page-wise selection of files, as a panel supplies it.
    class MemorySelection final : public ISelectionManifest
    {
    public:
        MemorySelection(std::vector<EntrySnapshot> Entries, std::shared_ptr<IStorageProvider> Provider) : entries_(std::move(Entries)), provider_(std::move(Provider)) {}
        std::uint64_t Count() const override { return entries_.size(); }
        Result<EntryPage> Read(std::uint64_t Offset, std::size_t MaxItems, const OperationContext&) const override
        {
            EntryPage Page; const auto End = std::min<std::uint64_t>(entries_.size(), Offset + MaxItems);
            for (; Offset < End; ++Offset) Page.entries_.push_back(entries_[std::size_t(Offset)]);
            Page.end_ = End == entries_.size(); return Page;
        }
        std::shared_ptr<IStorageProvider> Provider() const override { return provider_; }
    private:
        std::vector<EntrySnapshot> entries_;
        std::shared_ptr<IStorageProvider> provider_;
    };

    class MemoryWriter final : public IWritableStorage
    {
        class Session final : public IWriteSession
        {
        public:
            Session(std::shared_ptr<MemoryShare> Share, std::string Path) : share_(std::move(Share)), path_(std::move(Path))
            {
                const std::lock_guard Lock(share_->guard_); ++share_->stages_;
                share_->mostStages_ = std::max(share_->mostStages_, ++share_->activeStages_);
            }
            ~Session() override { close(); }
            Result<Unit> Append(std::span<const std::byte> Bytes, OperationContext Context) override
            {
                if (const auto Stop = Context.Check({"smb"})) return *Stop;
                if (const auto Failure = share_->Failed("append", path_)) return *Failure;
                if (!Bytes.empty()) { const std::lock_guard Lock(share_->guard_); ++share_->appends_; }
                stage_.append(reinterpret_cast<const char*>(Bytes.data()), qsizetype(Bytes.size()));
                return Unit{};
            }
            Result<ServerCopyStep> AppendFromServer(const ServerCopyKey& Key, std::uint64_t Offset, std::uint64_t Bytes, OperationContext Context) override
            {
                int Request = 0;
                { const std::lock_guard Lock(share_->guard_); Request = ++share_->serverRequests_; }
                if (!share_->serverCopy_) return ServerCopyStep{};
                auto Copied = share_->serverCopy_(Request, Offset, Bytes, Context);
                if (!Copied.HasValue() || !Copied.Value().supported_) return Copied;
                const MemoryStream* Source = nullptr; std::memcpy(&Source, Key.bytes_.data(), sizeof(Source));
                stage_.append(Source->Bytes().mid(qsizetype(Offset), qsizetype(Copied.Value().bytes_)));
                return Copied;
            }
            Result<Unit> SetMetadata(FileMetadata, OperationContext) override { return Unit{}; }
            Result<Unit> ConfigureCopy(EntrySnapshot, CopyOptions Options, OperationContext) override { streams_ = Options.streams_; return Unit{}; }
            Result<CopyExtraProgress> AdvanceCopyExtras(std::uint64_t Remaining, OperationContext Context) override
            {
                if (const auto Stop = Context.Check({"smb"})) return *Stop;
                if (!std::exchange(streams_, false) || !share_->streamBytes_.value_or(0)) return CopyExtraProgress{};
                if (*share_->streamBytes_ > Remaining) return Error{ErrorCategory::BudgetExceeded, "copy-ads-byte-budget", {"smb"}};
                const std::lock_guard Lock(share_->guard_); ++share_->streamCopies_;
                return CopyExtraProgress{false, *share_->streamBytes_};
            }
            Result<WriteReceipt> Commit(OperationContext Context) override
            {
                if (const auto Stop = Context.Check({"smb"})) return *Stop;
                if (const auto Failure = share_->Failed("commit", path_)) return *Failure;
                share_->Put(path_, std::move(stage_));
                { const std::lock_guard Lock(share_->guard_); ++share_->commits_; }
                share_->Record("commit", path_);
                close(); return WriteReceipt{{LocatorKind::Smb, path_}};
            }
            Result<Unit> Abort() override
            {
                if (open_) { const std::lock_guard Lock(share_->guard_); ++share_->aborted_; }
                close(); return Unit{};
            }
        private:
            void close() { if (std::exchange(open_, false)) { const std::lock_guard Lock(share_->guard_); --share_->activeStages_; } }
            std::shared_ptr<MemoryShare> share_;
            std::string path_;
            QByteArray stage_;
            bool open_ = true, streams_ = false;
        };
    public:
        explicit MemoryWriter(std::shared_ptr<MemoryShare> Share) : share_(std::move(Share)) {}
        ProviderId Id() const override { return {"smb"}; }
        Result<SupportDecision> Supports(Mutation, Locator, OperationContext) override { return SupportDecision{Availability::Supported}; }
        Result<std::optional<EntrySnapshot>> Inspect(Locator At, OperationContext) override { return share_->Find(At); }
        CopyCapabilities CopySupport() const override { return {true, false, false, share_->streamBytes_.has_value()}; }
        Result<std::unique_ptr<IWriteSession>> BeginCopy(Locator At, DestinationExpectation Expected, CopyOptions, OperationContext Context) override
        { return BeginWrite(std::move(At), std::move(Expected), std::move(Context)); }
        bool SupportsParallelCopies() const override { return true; }
        std::size_t PreferredCopyWorkers(Locator, Locator) const override { return 8; }
        Result<std::unique_ptr<IWriteSession>> BeginWrite(Locator At, DestinationExpectation, OperationContext) override
        {
            if (const auto Failure = share_->Failed("stage", At.root_)) return *Failure;
            return std::unique_ptr<IWriteSession>(std::make_unique<Session>(share_, At.root_));
        }
        Result<Unit> MakeDirectory(Locator At, OperationContext) override
        { const std::lock_guard Lock(share_->guard_); share_->folders_.insert(At.root_); return Unit{}; }
        Result<Unit> Remove(EntrySnapshot Entry, OperationContext) override
        {
            if (const auto Failure = share_->Failed("remove", Entry.locator_.root_)) return *Failure;
            const auto& Path = Entry.locator_.root_;
            const std::lock_guard Lock(share_->guard_); ++share_->removes_;
            if (Entry.directory_) {
                const auto Below = [&](const std::string& Other) { return Other.starts_with(Path + "\\"); };
                if (std::ranges::any_of(share_->files_, Below, [](const auto& File) { return File.first; }) || std::ranges::any_of(share_->folders_, Below))
                    return Error{ErrorCategory::Unavailable, "win32:145", Id()};
                share_->folders_.erase(Path);
            }
            else if (!share_->files_.erase(Path)) return Error{ErrorCategory::NotFound, "win32:2", Id()};
            share_->events_.push_back("remove " + Path);
            return Unit{};
        }
        Result<bool> CanRenameTo(Locator, Locator, OperationContext) override { return share_->canRename_; }
        Result<Unit> Rename(EntrySnapshot Entry, Locator To, OperationContext) override
        {
            if (const auto Failure = share_->Failed("rename", Entry.locator_.root_)) return *Failure;
            const std::lock_guard Lock(share_->guard_); ++share_->renames_;
            if (share_->files_.contains(To.root_)) return Error{ErrorCategory::Unavailable, "win32:183", Id()};
            auto Node = share_->files_.extract(Entry.locator_.root_);
            if (Node.empty()) return Error{ErrorCategory::NotFound, "win32:2", Id()};
            Node.key() = To.root_; share_->files_.insert(std::move(Node)); return Unit{};
        }
        Result<RenameReplacement> ReplaceByRename(EntrySnapshot Entry, Locator To, DestinationExpectation Expected, OperationContext) override
        {
            if (!share_->canReplace_) return RenameReplacement{};
            if (const auto Failure = share_->Failed("replace", Entry.locator_.root_)) return *Failure;
            const auto Existing = share_->Find(To);
            if (!Existing || Existing->id_.revision_ != Expected.revision_) return Error{ErrorCategory::StaleRevision, "revision-changed", Id()};
            const auto Kept = share_->Failed("backup", Entry.locator_.root_);
            const std::lock_guard Lock(share_->guard_); ++share_->replacements_;
            auto Node = share_->files_.extract(Entry.locator_.root_);
            if (Node.empty()) return Error{ErrorCategory::NotFound, "win32:2", Id()};
            share_->files_.erase(To.root_); Node.key() = To.root_; share_->files_.insert(std::move(Node));
            RenameReplacement Replaced{true};
            if (Kept) { Replaced.cleanupErrors_.push_back(*Kept); Replaced.preservedArtifacts_.push_back({LocatorKind::Smb, To.root_ + ".backup"}); }
            return Replaced;
        }
    private:
        std::shared_ptr<MemoryShare> share_;
    };
}
