#pragma once
#include "commonLibs/storage/entryIndex.hpp"
#include "commonLibs/storage/storage.hpp"
#include <QByteArray>
#include <functional>
#include <mutex>

// An archive with one forward decoder, like a solid 7z file. It reports every
// read which a real decoder could not serve and how much was decoded.
namespace hc::storage::test
{
    class MemoryArchive final : public IStorageProvider, public std::enable_shared_from_this<MemoryArchive>
    {
    public:
        struct Member { std::string path_; QByteArray bytes_; bool broken_ = false; };
        std::vector<Member> members_; // stored order
        std::vector<int> decoded_;    // members whose contents were read, in order
        std::vector<int> prepared_;
        int violations_ = 0, separate_ = 0, passwords_ = 0;
        bool ordered_ = true, encrypted_ = false;
        std::size_t nesting_ = 1;
        std::function<void(int, std::uint64_t)> reading_; // before a member is decoded
        mutable std::mutex guard_;

        explicit MemoryArchive(std::string Path) : path_(std::move(Path)) {}
        ProviderId Id() const override { return {"wcx"}; }
        bool UsesOrderedReads() const override { return ordered_; }
        Locator At(const std::string& Path) const
        {
            Locator Value{LocatorKind::Archive, path_, {}};
            for (std::size_t I = 1; I < nesting_; ++I) Value.nesting_.push_back({"wcx", "/inner.7z"});
            Value.nesting_.push_back({"wcx", Path}); return Value;
        }
        std::optional<EntrySnapshot> Find(const std::string& Path) const
        {
            EntrySnapshot Entry; Entry.locator_ = At(Path); Entry.name_ = Path.substr(Path.find_last_of('/') + 1);
            Entry.id_ = {Id(), Path, IdentityScope::NavigationSession, ResourceRevision{"archive:" + Path}};
            for (std::size_t I = 0; I < members_.size(); ++I) {
                if (members_[I].path_ == Path) {
                    Entry.size_ = std::uint64_t(members_[I].bytes_.size()); Entry.attributes_ = 0x20; Entry.hints_["ordinal"] = std::to_string(I);
                    if (encrypted_) Entry.hints_["encrypted"] = "1";
                    return Entry;
                }
                if (members_[I].path_.starts_with(Path + "/")) { Entry.directory_ = true; Entry.attributes_ = 0x10; return Entry; }
            }
            return {};
        }
        Task<SupportDecision> Supports(Operation, OperationContext) override { return Ready<SupportDecision>(SupportDecision{Availability::Supported}); }
        Task<EntrySnapshot> Stat(ResourceId Resource, OperationContext) override
        {
            auto Entry = Find(Resource.key_);
            return Entry ? Ready<EntrySnapshot>(std::move(*Entry)) : Ready<EntrySnapshot>(Error{ErrorCategory::NotFound, "archive-entry-not-found"});
        }
        Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator Folder, OperationContext) override
        {
            class Cursor final : public IEntryCursor
            {
            public:
                std::vector<EntrySnapshot> entries_;
                Task<EntryPage> Next(std::size_t, OperationContext) override { EntryPage Page; Page.entries_ = std::move(entries_); entries_.clear(); Page.end_ = true; return Ready<EntryPage>(std::move(Page)); }
            };
            auto Result = std::make_unique<Cursor>(); std::vector<std::string> Seen;
            const auto Prefix = Folder.nesting_.back().entry_ + "/";
            // Listed in reverse: the job has to restore the stored order.
            for (auto I = members_.size(); I-- > 0;) if (members_[I].path_.starts_with(Prefix)) {
                const auto Child = members_[I].path_.substr(0, members_[I].path_.find('/', Prefix.size()));
                if (std::ranges::find(Seen, Child) == Seen.end()) { Seen.push_back(Child); Result->entries_.push_back(*Find(Child)); }
            }
            return Ready<std::unique_ptr<IEntryCursor>>(std::unique_ptr<IEntryCursor>(std::move(Result)));
        }
        Task<Unit> PrepareReadBatch(std::vector<EntrySnapshot> Entries, OperationContext) override
        {
            const std::lock_guard Lock(guard_);
            for (const auto& Entry : Entries) prepared_.push_back(std::stoi(Entry.hints_.at("ordinal")));
            last_ = -1; return Ready<Unit>(Unit{});
        }
        Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Resource, OperationContext Context) override
        {
            const auto Index = int(std::ranges::find(members_, Resource.key_, &Member::path_) - members_.begin());
            if (!Context.orderedBatchRead_) { const std::lock_guard Lock(guard_); ++separate_; }
            return Ready<std::shared_ptr<IReadStream>>(std::shared_ptr<IReadStream>(std::make_shared<Stream>(shared_from_this(), Index)));
        }
    private:
        class Stream final : public IReadStream
        {
        public:
            Stream(std::shared_ptr<MemoryArchive> Owner, int Index) : owner_(std::move(Owner)), index_(Index) {}
            bool CanSeek() const override { return false; }
            Task<Unit> Seek(std::uint64_t, OperationContext) override { return Ready<Unit>(Error{ErrorCategory::Unsupported, "archive-stream-seek"}); }
            Task<ReadChunk> Read(std::size_t Count, OperationContext Context) override
            {
                if (const auto Stop = Context.Check({"wcx"})) return Ready<ReadChunk>(*Stop);
                auto& Item = owner_->members_[std::size_t(index_)];
                if (!begun_) {
                    begun_ = true;
                    if (owner_->reading_) owner_->reading_(index_, std::uint64_t(Item.bytes_.size()));
                    const std::lock_guard Lock(owner_->guard_);
                    if (index_ <= owner_->last_) ++owner_->violations_;
                    owner_->last_ = index_; owner_->decoded_.push_back(index_);
                    if (owner_->encrypted_ && !std::exchange(owner_->unlocked_, true)) ++owner_->passwords_;
                }
                else { const std::lock_guard Lock(owner_->guard_); if (owner_->last_ != index_) ++owner_->violations_; }
                const auto Size = std::min<std::uint64_t>({Count, 300000, std::uint64_t(Item.bytes_.size()) - offset_});
                ReadChunk Chunk; const auto* Begin = reinterpret_cast<const std::byte*>(Item.bytes_.constData()) + offset_;
                Chunk.bytes_.assign(Begin, Begin + Size); offset_ += Size; Chunk.eof_ = offset_ == std::uint64_t(Item.bytes_.size());
                // The checksum is known at the end, after every byte was returned.
                if (Item.broken_ && Chunk.eof_) return Ready<ReadChunk>(Error{ErrorCategory::Unavailable, "7zip-extract-result:3", {"7zip"}});
                return Ready<ReadChunk>(std::move(Chunk));
            }
        private:
            std::shared_ptr<MemoryArchive> owner_;
            int index_; std::uint64_t offset_ = 0; bool begun_ = false;
        };
        std::string path_;
        int last_ = -1;
        bool unlocked_ = false;
    };
}
