#include "stdafx.h"
#include "directory.hpp"
#include "UniqueLibs/nativeFilePath.hpp"
#include "session.hpp"
#include "controllerMemory.hpp"
#include "UniqueLibs/storageProviders.hpp"
#include "UniqueLibs/document/documentTextCodec.hpp"
#include <QDir>
#include <thread>
#include <future>
#include <QThreadPool>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <winioctl.h>
#include <cstring>

namespace hc::compare
{
    namespace
    {
        storage::Locator locator(const QString& Path)
        { return {Path.startsWith("//") || Path.startsWith("\\\\") ? storage::LocatorKind::Smb : storage::LocatorKind::Local, Path.toUtf8().toStdString()}; }
        auto reader(const QString& Path) { return storage::MakeNativeReadProvider(locator(Path).kind_); }
        template<class T> T require(storage::Result<T> Value)
        { if (!Value.HasValue()) throw Failure(Value.Failure().code_); return std::move(Value.Value()); }
        storage::OperationContext context(const Budget& Limits)
        {
            storage::OperationContext ctx; ctx.deadline_ = Limits.deadline_; ctx.workerRead_ = true;
            ctx.denyConcurrentMutation_ = true; ctx.incrementalEnumeration_ = true;
            return ctx;
        }
        bool matches(const QStringList& Patterns, const QString& Relative)
        {
            for (const auto& pattern : Patterns)
                if (QDir::match(pattern, pattern.contains('/') ? Relative : Relative.section('/', -1))) return true;
            return false;
        }
        bool recoverable(const Failure& Error)
        { return Error.code_.starts_with("win32:") || Error.code_ == "ChangedDuringRead"; }
        void readLink(DirectoryEntry& Entry, const QString& Path)
        {
            const auto native = hc::storage::native::FilePath(Path);
            const auto handle = CreateFileW(reinterpret_cast<const wchar_t*>(native.utf16()), 0,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (handle == INVALID_HANDLE_VALUE) throw Failure("win32:" + std::to_string(GetLastError()));
            const auto close = qScopeGuard([&] { CloseHandle(handle); });
            QByteArray bytes(MAXIMUM_REPARSE_DATA_BUFFER_SIZE, '\0'); DWORD count = 0;
            if (!DeviceIoControl(handle, FSCTL_GET_REPARSE_POINT, nullptr, 0, bytes.data(), DWORD(bytes.size()), &count, nullptr))
                throw Failure("win32:" + std::to_string(GetLastError()));
            if (count < 8) throw Failure("InvalidReparseData");
            DWORD tag = 0; WORD length = 0; std::memcpy(&tag, bytes.constData(), 4); std::memcpy(&length, bytes.constData() + 4, 2);
            if (DWORD(length) + 8 > count) throw Failure("InvalidReparseData");
            // Third-party tags may include a GUID header beyond the 8-byte prefix.
            bytes.resize(count); bytes[6] = bytes[7] = 0; auto link = std::make_shared<DirectoryLink>(); link->data_ = bytes;
            const int prefix = tag == IO_REPARSE_TAG_SYMLINK ? 20 : tag == IO_REPARSE_TAG_MOUNT_POINT ? 16 : 0;
            if (prefix) {
                if (bytes.size() < prefix) throw Failure("InvalidReparseData");
                WORD offset = 0, size = 0; std::memcpy(&offset, bytes.constData() + 8, 2); std::memcpy(&size, bytes.constData() + 10, 2);
                if (bytes.size() < prefix || (offset & 1) || (size & 1) || prefix + int(offset) + int(size) > bytes.size()) throw Failure("InvalidReparseData");
                link->target_ = QString::fromUtf16(reinterpret_cast<const char16_t*>(bytes.constData() + prefix + offset), size / 2);
            } else link->target_ = QString("tag 0x%1").arg(tag, 8, 16, QChar('0'));
            Entry.link_ = std::move(link);
        }
        struct Enumeration
        {
            using Item = std::pair<storage::Locator, QString>;
            QMap<QString, Item> pending_;
            std::deque<QString> order_;
            explicit Enumeration(const storage::EntrySnapshot& Root) { Add(Root.locator_, {}); }
            void Add(const storage::Locator& At, const QString& Prefix)
            {
                const auto key = Prefix.isEmpty() ? QString{} : Prefix.chopped(1).toCaseFolded();
                pending_.insert(key, {At, Prefix}); order_.push_back(key);
            }
            Item Take(QString Priority)
            {
                auto selected = pending_.end(); Priority = Priority.toCaseFolded();
                while (!Priority.isEmpty())
                {
                    selected = pending_.find(Priority); if (selected != pending_.end()) break;
                    const auto slash = Priority.lastIndexOf('/'); Priority = slash < 0 ? QString{} : Priority.left(slash);
                }
                if (selected == pending_.end())
                {
                    while (!order_.empty() && !pending_.contains(order_.front())) order_.pop_front();
                    selected = pending_.find(order_.front()); order_.pop_front();
                }
                auto item = std::move(selected.value()); pending_.erase(selected); return item;
            }
        };
        void enumerate(DirectorySnapshot& Snapshot, const DirectoryPolicy& Policy, const Budget& Limits, bool AllowIncomplete, const std::function<void(const DirectoryEntry&)>& Discovered, Enumeration* Work = nullptr, const QString& Priority = {})
        {
            auto& result = Snapshot.entries_; const auto provider = reader(Snapshot.root_); auto ctx = context(Limits);
            // Retain listing metadata until filters run; included unavailable entries
            // still fail strict mutation capture below.
            ctx.allowUnavailableChildMetadata_ = true;
            const auto& root = Snapshot.entry_;
            if (!root.directory_) throw Failure("ExpectedDirectory");
            Enumeration local(root); auto& pending = Work ? *Work : local;
            if (root.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) {
                if (!AllowIncomplete) throw Failure("ReparseDirectoryUnsupported");
                DirectoryEntry link{".", root.id_.revision_, root.size_, root.createdUtcMs_, root.modifiedUtcMs_, root.attributes_, root.directory_};
                readLink(link, Snapshot.root_); result.insert(".", link); pending.pending_.clear(); pending.order_.clear(); if (Discovered) Discovered(link); return;
            }
            while (!pending.pending_.isEmpty())
            {
                Limits.Check(); auto [at, prefix] = pending.Take(Priority);
                try
                {
                    const auto cursor = require(provider->Enumerate(at, ctx).get());
                    for (;;)
                    {
                        Limits.Check(); auto page = require(cursor->Next(256, ctx).get());
                        for (auto& entry : page.entries_)
                        {
                            const auto relative = prefix + QString::fromStdString(entry.name_);
                            if (matches(Policy.exclude_, relative)) { ++Snapshot.excluded_; continue; }
                            if (!entry.directory_ && !Policy.include_.isEmpty() && !matches(Policy.include_, relative)) { ++Snapshot.excluded_; continue; }
                            const auto key = relative.toCaseFolded();
                            if (result.contains(key)) throw Failure("CaseCollision");
                            QString error;
                            if (const auto found = entry.hints_.find("comparisonError"); found != entry.hints_.end()) error = QString::fromStdString(found->second);
                            const bool link = entry.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT;
                            if (link && !AllowIncomplete) error = "ReparseDirectoryUnsupported";
                            if (relative.count('/') > 128) error = "DirectoryDepthLimit";
                            if (!error.isEmpty())
                            {
                                if (!AllowIncomplete) throw Failure(error.toStdString());
                                Snapshot.issues_.insert(key, error);
                            }
                            if (entry.directory_ && !link && error.isEmpty()) pending.Add(entry.locator_, relative + '/');
                            const auto inserted = result.insert(key, {relative, std::move(entry.id_.revision_), entry.size_, entry.createdUtcMs_, entry.modifiedUtcMs_, entry.attributes_, entry.directory_});
                            if (link && AllowIncomplete && error.isEmpty()) {
                                try { readLink(*inserted, QDir(Snapshot.root_).filePath(relative)); }
                                catch (const Failure& failure) { Snapshot.issues_.insert(key, QString::fromStdString(failure.code_)); }
                            }
                            if (Discovered) Discovered(*inserted);
                        }
                        if (page.end_) break;
                    }
                }
                catch (const Failure& error)
                {
                    if (!AllowIncomplete || !recoverable(error)) throw;
                    Snapshot.issues_.insert(prefix.isEmpty() ? QString{} : prefix.chopped(1).toCaseFolded(), QString::fromStdString(error.code_));
                }
                if (Work) break; // One directory per turn keeps the roots interleaved.
            }
        }
        QString issueFor(const DirectorySnapshot& Snapshot, QString Key, bool Present)
        {
            for (;;)
            {
                const auto found = Snapshot.issues_.constFind(Key);
                if (found != Snapshot.issues_.cend() && (!Key.isEmpty() || !Present)) return found.value();
                if (Key.isEmpty()) return {};
                const auto slash = Key.lastIndexOf('/'); Key = slash < 0 ? QString{} : Key.left(slash);
            }
        }
        struct ReadMetrics
        {
            quint64 reads_ = 0, bytes_ = 0, hits_ = 0;
            void Record(size_t Bytes) { ++reads_; bytes_ += Bytes; }
        };
        using ByteProgress = std::function<void(quint64, quint64)>;
        bool sameContent(const storage::EntrySnapshot& A, const storage::EntrySnapshot& B, const Budget& Limits, const ByteProgress& Report, std::array<QByteArray, 2>& Reuse, ReadMetrics& Metrics, bool Text)
        {
            if (A.size_ != B.size_) return false;
            const auto pa = reader(QString::fromStdString(A.locator_.root_)), pb = reader(QString::fromStdString(B.locator_.root_));
            const auto ctx = context(Limits);
            // Resource keys are provider-session scoped. Rebind locators and verify captured revisions.
            const auto boundA = require(pa->Resolve(A.locator_, ctx).get()), boundB = require(pb->Resolve(B.locator_, ctx).get());
            if (boundA.id_.revision_ != A.id_.revision_ || boundB.id_.revision_ != B.id_.revision_) throw Failure("ChangedDuringRead");
            auto a = require(pa->OpenRead(boundA.id_, ctx).get()), b = require(pb->OpenRead(boundB.id_, ctx).get());
            // Small SDK headers must not allocate/zero a megabyte for every read and EOF probe.
            const auto readBytes = std::size_t(std::clamp<std::uint64_t>(A.size_, 1, 1024 * 1024));
            // Streams may return different short-read sizes, so compare a rolling byte window.
            std::vector<std::byte> aa, bb; std::size_t ai = 0, bi = 0; bool ae = false, be = false, equal = true;
            quint64 Compared = 0;
            if (Report) Report(0, A.size_);
            for (;;)
            {
                Limits.Check();
                if (ai == aa.size() && !ae) { auto chunk = require(a->Read(readBytes, ctx).get()); aa = std::move(chunk.bytes_); Metrics.Record(aa.size()); ai = 0; ae = chunk.eof_; if (aa.empty() && !ae) throw Failure("ReadMadeNoProgress"); }
                if (bi == bb.size() && !be) { auto chunk = require(b->Read(readBytes, ctx).get()); bb = std::move(chunk.bytes_); Metrics.Record(bb.size()); bi = 0; be = chunk.eof_; if (bb.empty() && !be) throw Failure("ReadMadeNoProgress"); }
                const auto count = std::min(aa.size() - ai, bb.size() - bi);
                if (count && !std::equal(aa.begin() + ai, aa.begin() + ai + count, bb.begin() + bi)) { equal = false; break; }
                ai += count; bi += count; Compared += count;
                if (Report) Report(Compared, A.size_);
                if (ae && ai == aa.size() && be && bi == bb.size()) break;
                if ((ae && ai == aa.size() && bi < bb.size()) || (be && bi == bb.size() && ai < aa.size())) { equal = false; break; }
            }
            if (require(pa->Stat(boundA.id_, ctx).get()).id_.revision_ != A.id_.revision_ ||
                require(pb->Stat(boundB.id_, ctx).get()).id_.revision_ != B.id_.revision_) throw Failure("ChangedDuringRead");
            // Only complete first blocks from this revision can satisfy the
            // decoder. Short reads and larger inputs use the snapshot path.
            if (Text && !equal && !Compared && A.size_ <= 64 * 1024 && aa.size() == A.size_ && bb.size() == B.size_) {
                Reuse[0] = QByteArray(reinterpret_cast<const char*>(aa.data()), qsizetype(aa.size()));
                Reuse[1] = QByteArray(reinterpret_cast<const char*>(bb.data()), qsizetype(bb.size()));
            }
            return equal;
        }

        std::array<QString, 3> threeWayBytes(const std::array<storage::EntrySnapshot, 3>& Entries,
            const Budget& Limits, const ByteProgress& Report, ReadMetrics& Metrics)
        {
            const auto Context = context(Limits);
            std::array<std::shared_ptr<storage::IStorageProvider>, 3> Providers;
            std::array<storage::ResourceId, 3> Ids;
            std::array<std::shared_ptr<storage::IReadStream>, 3> Streams;
            for (int Side = 0; Side < 3; ++Side) {
                Providers[Side] = reader(QString::fromStdString(Entries[Side].locator_.root_));
                Ids[Side] = require(Providers[Side]->Resolve(Entries[Side].locator_, Context).get()).id_;
                if (Ids[Side].revision_ != Entries[Side].id_.revision_) throw Failure("ChangedDuringRead");
                Streams[Side] = require(Providers[Side]->OpenRead(Ids[Side], Context).get());
            }
            const auto Size = Entries[0].size_;
            std::array<bool, 3> Equal{true, true, true};
            std::array<std::vector<std::byte>, 3> Blocks;
            if (Report) Report(0, Size);
            for (std::uint64_t Offset = 0; Offset < Size && (Equal[0] || Equal[1] || Equal[2]);) {
                Limits.Check();
                const auto Count = std::min<std::uint64_t>(Size - Offset, 1024 * 1024);
                for (int Side = 0; Side < 3; ++Side) {
                    if ((Side == 0 && !Equal[0] && !Equal[1]) || (Side == 1 && !Equal[0] && !Equal[2])
                        || (Side == 2 && !Equal[1] && !Equal[2])) continue;
                    auto& Block = Blocks[Side]; Block.clear();
                    while (Block.size() < Count) {
                        auto Chunk = require(Streams[Side]->Read(size_t(Count - Block.size()), Context).get());
                        Metrics.Record(Chunk.bytes_.size());
                        if (Chunk.bytes_.empty() || Chunk.bytes_.size() > Count - Block.size()) throw Failure("ChangedDuringRead");
                        if (Block.empty()) Block = std::move(Chunk.bytes_);
                        else Block.insert(Block.end(), Chunk.bytes_.begin(), Chunk.bytes_.end());
                        if (Chunk.eof_ && Offset + Block.size() != Size) throw Failure("ChangedDuringRead");
                    }
                }
                Equal[0] = Equal[0] && Blocks[0] == Blocks[1];
                Equal[1] = Equal[1] && Blocks[0] == Blocks[2];
                Equal[2] = Equal[2] && Blocks[1] == Blocks[2];
                Offset += Count;
                if (Report) Report(Offset, Size);
            }
            for (int Side = 0; Side < 3; ++Side)
                if (require(Providers[Side]->Stat(Ids[Side], Context).get()).id_.revision_ != Ids[Side].revision_)
                    throw Failure("ChangedDuringRead");
            return {Equal[0] ? "Equal" : "Different", Equal[1] ? "Equal" : "Different", Equal[2] ? "Equal" : "Different"};
        }
        using DecodedRow = std::array<std::optional<std::optional<QString>>, 3>;
        QString textRelation(const storage::EntrySnapshot& A, const storage::EntrySnapshot& B,
            const QString& EncodingA, const QString& EncodingB, bool RawEqual, const Budget& Limits, DecodedRow& Cache, int SideA, int SideB, const std::array<QByteArray, 2>& Reuse, ReadMetrics& Metrics)
        {
            constexpr qsizetype maxTextBytes = 16 * 1024 * 1024;
            if (A.size_ > maxTextBytes || B.size_ > maxTextBytes) return RawEqual ? "Equal" : "Different";
            const auto decode = [&](const storage::EntrySnapshot& Entry, const QString& Encoding, QByteArray raw) -> std::optional<QString> {
                Limits.Check();
                if (raw.isNull() && Encoding != "UTF-16LE" && Encoding != "UTF-16BE")
                {
                    // Reject obvious binary data before reading an entire DLL,
                    // library or image merely to discover a NUL during decoding.
                    const auto provider = reader(QString::fromStdString(Entry.locator_.root_)); const auto ctx = context(Limits);
                    const auto bound = require(provider->Resolve(Entry.locator_, ctx).get());
                    if (bound.id_.revision_ != Entry.id_.revision_) throw Failure("ChangedDuringRead");
                    const auto stream = require(provider->OpenRead(bound.id_, ctx).get());
                    const auto prefix = require(stream->Read(4096, ctx).get());
                    Metrics.Record(prefix.bytes_.size());
                    const QByteArray probe(reinterpret_cast<const char*>(prefix.bytes_.data()), qsizetype(prefix.bytes_.size()));
                    if (require(provider->Stat(bound.id_, ctx).get()).id_.revision_ != Entry.id_.revision_) throw Failure("ChangedDuringRead");
                    if (!probe.startsWith("\xff\xfe") && !probe.startsWith("\xfe\xff") && probe.contains('\0')) return {};
                }
                if (raw.isNull()) {
                    const auto snapshot = ReadFileSnapshot(QString::fromStdString(Entry.locator_.root_), maxTextBytes, Limits);
                    if (snapshot.entry_.id_.revision_ != Entry.id_.revision_) throw Failure("ChangedDuringRead");
                    raw = snapshot.raw_;
                } else {
                    ++Metrics.hits_;
                    if (Encoding != "UTF-16LE" && Encoding != "UTF-16BE" && !raw.startsWith("\xff\xfe")
                        && !raw.startsWith("\xfe\xff") && raw.left(4096).contains('\0')) return {};
                }
                const auto bom = raw.startsWith("\xef\xbb\xbf") ? QString("UTF-8") : raw.startsWith("\xff\xfe") ? QString("UTF-16LE") : raw.startsWith("\xfe\xff") ? QString("UTF-16BE") : QString{};
                if (!Encoding.isEmpty() && !bom.isEmpty() && Encoding != bom) return {};
                const auto reservation = ProcessControllerMemory()->ReserveController(std::uint64_t(raw.size()) * 2 + 2 * 1024 * 1024);
                const auto decoded = document::DecodeDocumentText(raw, Encoding.isEmpty() ? (bom.isEmpty() ? QString("UTF-8") : bom) : Encoding);
                Limits.Check(); if (!decoded.HasValue()) return {};
                return decoded.Value().text_;
            };
            if (!Cache[SideA]) Cache[SideA].emplace(decode(A, EncodingA, Reuse[0]));
            const auto& a = *Cache[SideA]; if (!a) return RawEqual ? "Equal" : "Different";
            if (!Cache[SideB]) Cache[SideB].emplace(decode(B, EncodingB, Reuse[1]));
            const auto& b = *Cache[SideB]; if (!b) return RawEqual ? "Equal" : "Different";
            return *a == *b ? (RawEqual ? "Equal" : "Equivalent") : "Different";
        }
        QString relative(const DirectoryEntry* Entry)
        { return Entry ? Entry->path_ : QString{}; }
        QString relation(const DirectoryEntry* A, const DirectoryEntry* B,
            const DirectorySnapshot& RootA, const DirectorySnapshot& RootB, const Request& Input, int SideA, int SideB, const Budget& Limits, const ByteProgress& Report, DecodedRow& Decoded, ReadMetrics& Metrics, std::optional<bool> KnownEqual)
        {
            if (!A && !B) return "Equal";
            if (!A) return "RightOnly";
            if (!B) return "LeftOnly";
            if (A->directory_ != B->directory_) return "TypeConflict";
            if (relative(A) != relative(B)) return "NameDifferent";
            const bool linkA = A->attributes_ & FILE_ATTRIBUTE_REPARSE_POINT, linkB = B->attributes_ & FILE_ATTRIBUTE_REPARSE_POINT;
            if (linkA != linkB) return "TypeConflict";
            if (linkA) return A->link_ && B->link_ && A->link_->data_ == B->link_->data_ ? "Equal" : "Different";
            if (A->directory_) return "Equal";
            if (Input.directory_.level_ == "metadata")
                return A->size_ == B->size_ && A->modifiedUtcMs_ == B->modifiedUtcMs_ ? "Equal" : "Different";
            const auto a = RootA.Expand(*A), b = RootB.Expand(*B);
            std::array<QByteArray, 2> Reuse;
            const bool rawEqual = KnownEqual ? *KnownEqual : sameContent(a, b, Limits, Report, Reuse, Metrics, Input.directory_.level_ == "text");
            const auto codecA = InputEncoding(Input, SideA), codecB = InputEncoding(Input, SideB);
            if (Input.directory_.level_ != "text" || (rawEqual && codecA == codecB)) return rawEqual ? "Equal" : "Different";
            return textRelation(a, b, codecA, codecB, rawEqual, Limits, Decoded, SideA, SideB, Reuse, Metrics);
        }
    }
    namespace
    {
        const QStringList& statusNames()
        {
            static const QStringList names{"", "Equal", "Different", "LeftOnly", "RightOnly", "TypeConflict", "NameDifferent", "LeftChanged", "RightChanged",
                "LeftAdded", "RightAdded", "LeftDeleted", "RightDeleted", "BothDeleted", "BothSame", "Conflict", "MirrorExtra", "Error", "Pending", "Equivalent"};
            return names;
        }
    }
    void DirectoryProgressChannel::Push(DirectoryProgress Value, const Budget& Limits)
    {
        Limits.Check();
        std::unique_lock Lock(mutex_);
        while (queue_.size() >= 4)
        {
            Limits.Check();
            // Also support callers that only set the atomic cancellation flag.
            space_.wait_for(Lock, std::chrono::milliseconds(50));
        }
        Limits.Check();
        const bool Notify = queue_.empty();
        queue_.push_back(std::move(Value));
        Lock.unlock();
        if (Notify && ready_) ready_();
    }
    bool DirectoryProgressChannel::HasRows()
    {
        std::lock_guard Lock(mutex_);
        return !queue_.empty();
    }
    std::optional<DirectoryProgress> DirectoryProgressChannel::Take(qsizetype Limit)
    {
        std::unique_lock Lock(mutex_);
        if (queue_.empty() || Limit <= 0) return {};
        auto& Head = queue_.front();
        const auto Remaining = Head.rows_.size() - offset_;
        if (Remaining > Limit) {
            auto Part = Head;
            Part.rows_ = DirectoryEntries{};
            Part.rows_.reserve(Limit);
            for (qsizetype I = 0; I < Limit; ++I) Part.rows_.append(Head.rows_.at(offset_++));
            Part.processed_ = std::max<qsizetype>(0, Part.processed_ - (Remaining - Limit));
            Part.currentPath_.clear();
            return Part;
        }
        auto Value = std::move(Head);
        queue_.pop_front();
        if (offset_) { Value.rows_.remove(0, offset_); offset_ = 0; }
        Lock.unlock();
        space_.notify_one();
        return Value;
    }
    DirectoryRow::DirectoryRow(const QJsonObject& Object) : path_(Object["path"].toString()), errors_(Object["errors"].toArray())
    {
        static const QStringList fields{"status", "leftRight", "leftBase", "rightBase"}, sides{"left", "right", "base"};
        for (int i = 0; i < 4; ++i)
        {
            const auto index = statusNames().indexOf(Object[fields[i]].toString());
            if (index < 0) throw Failure("InvalidDirectoryStatus"); statuses_[i] = quint8(index);
        }
        for (int i = 0; i < 3; ++i)
        {
            const auto side = Object[sides[i]].toObject(); auto& target = sides_[i];
            target.present_ = side["present"].toBool(); target.directory_ = side["directory"].toBool();
            target.reparse_ = side["reparse"].toBool(); if (target.reparse_) target.link_ = std::make_shared<DirectoryLink>(DirectoryLink{{}, side["linkTarget"].toString()});
            const auto path = side["path"].toString(path_); if (path != path_) target.path_ = path;
            target.size_ = side["size"].toString().toULongLong(); target.modified_ = side["modifiedUtcMs"].toString().toLongLong();
        }
    }
    QString DirectoryRow::Status(int Index) const { return statusNames()[statuses_[Index]]; }
    QJsonObject DirectoryRow::toObject() const
    {
        QJsonObject result{{"path", path_}, {"status", Status()}, {"leftRight", Status(1)}, {"leftBase", Status(2)}, {"rightBase", Status(3)}, {"errors", errors_}};
        static const QStringList sides{"left", "right", "base"};
        for (int i = 0; i < 3; ++i)
        {
            const auto& side = sides_[i]; QJsonObject value{{"present", side.present_}};
            if (side.present_) { value["path"] = side.path_.isEmpty() ? path_ : side.path_; value["directory"] = side.directory_;
                value["size"] = QString::number(side.size_); value["modifiedUtcMs"] = QString::number(side.modified_); }
            if (side.reparse_) { value["reparse"] = true; value["linkTarget"] = side.link_ ? side.link_->target_ : QString{}; }
            result[sides[i]] = value;
        }
        return result;
    }
    storage::EntrySnapshot DirectorySnapshot::Expand(const DirectoryEntry& Entry) const
    {
        storage::EntrySnapshot result; result.locator_ = locator(QDir(root_).filePath(Entry.path_));
        result.id_.revision_ = Entry.revision_; result.directory_ = Entry.directory_; result.size_ = Entry.size_;
        result.createdUtcMs_ = Entry.createdUtcMs_; result.modifiedUtcMs_ = Entry.modifiedUtcMs_; result.attributes_ = Entry.attributes_;
        result.name_ = Entry.path_.section('/', -1).toStdString(); result.hints_["relativePath"] = Entry.path_.toStdString(); return result;
    }
    namespace
    {
        DirectorySnapshot prepareDirectory(const QString& Root, const DirectoryPolicy& Policy, const Budget& Limits)
        {
            if (Policy.level_ != "bytes" && Policy.level_ != "metadata" && Policy.level_ != "text") throw Failure("InvalidDirectoryLevel");
            for (const auto& patterns : {Policy.include_, Policy.exclude_})
            {
                if (patterns.size() > 32) throw Failure("DirectoryFilterLimit");
                for (const auto& pattern : patterns)
                    if (pattern.isEmpty() || pattern.size() > 256 || pattern.contains('\\')) throw Failure("InvalidDirectoryFilter");
            }
            Limits.Check(); DirectorySnapshot snapshot; snapshot.root_ = Root;
            snapshot.entry_ = require(reader(Root)->Resolve(locator(Root), context(Limits)).get());
            return snapshot;
        }
    }
    DirectorySnapshot CaptureDirectory(const QString& Root, const DirectoryPolicy& Policy, const Budget& Limits, bool AllowIncomplete, const std::function<void(const DirectoryEntry&)>& Discovered)
    {
        auto snapshot = prepareDirectory(Root, Policy, Limits);
        enumerate(snapshot, Policy, Limits, AllowIncomplete, Discovered);
        return snapshot;
    }
    void DirectoryProgressChannel::Prioritize(const QString& Path)
    {
        std::lock_guard Lock(mutex_);
        priority_ = Path;
        const auto Key = Path.toCaseFolded();
        priorities_.removeAll(Key);
        priorities_.prepend(Key);
        if (priorities_.size() > 64) priorities_.removeLast();
    }
    void DirectoryProgressChannel::SetVisible(QStringList Paths)
    {
        if (Paths.size() > 64) Paths.resize(64);
        for (auto& Path : Paths) Path = Path.toCaseFolded();
        std::lock_guard Lock(mutex_);
        visible_ = std::move(Paths);
    }
    QStringList DirectoryProgressChannel::TakePriorities(std::optional<QStringList>* Visible)
    {
        std::lock_guard Lock(mutex_);
        if (Visible) *Visible = std::exchange(visible_, std::nullopt);
        return std::exchange(priorities_, QStringList{});
    }
    QString DirectoryProgressChannel::Priority()
    { std::lock_guard lock(mutex_); return priority_; }
    void ValidateDirectory(const DirectorySnapshot& Snapshot, const DirectoryPolicy& Policy, const Budget& Limits)
    {
        if (!Snapshot.issues_.isEmpty()) throw Failure("DirectoryComparisonIncomplete");
        const auto current = CaptureDirectory(Snapshot.root_, Policy, Limits, true);
        if (!current.issues_.isEmpty()) throw Failure("DirectoryChanged");
        if (current.entry_.id_.revision_ != Snapshot.entry_.id_.revision_ || current.entries_.size() != Snapshot.entries_.size())
            throw Failure("DirectoryChanged");
        auto before = Snapshot.entries_.cbegin(), after = current.entries_.cbegin();
        for (; before != Snapshot.entries_.cend(); ++before, ++after)
        {
            Limits.Check();
            if (before.key() != after.key() || before->revision_ != after->revision_ ||
                before->directory_ != after->directory_ || bool(before->link_) != bool(after->link_) || (before->link_ && before->link_->data_ != after->link_->data_) || relative(&*before) != relative(&*after)) throw Failure("DirectoryChanged");
        }
    }
    namespace
    {
        DirectoryRow compareRow(const Request& Input, const std::vector<DirectorySnapshot>& Trees,
            const QString& key, const Budget& Limits, const ByteProgress& Report, ReadMetrics& Metrics)
        {
            const bool three = Trees.size() == 3, independent = !Input.file3_.isEmpty();
            Limits.Check(); std::array<const DirectoryEntry*, 3> entries{};
            for (std::size_t i = 0; i < Trees.size(); ++i)
            {
                const auto found = Trees[i].entries_.constFind(key);
                if (found != Trees[i].entries_.cend()) entries[i] = &*found;
            }
            QJsonArray errors;
            for (std::size_t i = 0; i < Trees.size(); ++i)
            {
                const auto issue = issueFor(Trees[i], key, entries[i] != nullptr);
                if (!issue.isEmpty()) errors.append(QJsonObject{{"side", int(i)}, {"root", Trees[i].root_}, {"path", key}, {"error", issue}});
            }
            DecodedRow Decoded;
            std::optional<std::array<QString, 3>> Relations;
            const auto safeRelation = [&](int A, int B, int Pair) -> QString {
                if (!errors.isEmpty()) return "Error";
                try { return relation(entries[A], entries[B], Trees[A], Trees[B], Input, A, B, Limits, Report, Decoded, Metrics,
                    Relations ? std::optional<bool>((*Relations)[Pair] == "Equal") : std::nullopt); }
                catch (const Failure& error)
                {
                    if (!recoverable(error)) throw;
                    errors.append(QJsonObject{{"path", key}, {"error", QString::fromStdString(error.code_)}}); return "Error";
                }
            };
            if (three && entries[0] && Input.directory_.level_ != "metadata" && errors.isEmpty()
                && std::all_of(entries.begin(), entries.end(), [&](const auto* Entry) {
                    return Entry && !Entry->directory_ && !(Entry->attributes_ & FILE_ATTRIBUTE_REPARSE_POINT)
                        && Entry->size_ == entries[0]->size_ && Entry->path_ == entries[0]->path_;
                })) {
                try {
                    Relations = threeWayBytes({Trees[0].Expand(*entries[0]), Trees[1].Expand(*entries[1]),
                        Trees[2].Expand(*entries[2])}, Limits, Report, Metrics);
                } catch (const Failure& Error) {
                    if (!recoverable(Error)) throw;
                    errors.append(QJsonObject{{"path", key}, {"error", QString::fromStdString(Error.code_)}});
                }
            }
            const auto lr = safeRelation(0, 1, 0);
            QString status = lr, lb, rb;
            if (three)
            {
                lb = safeRelation(0, 2, 1);
                rb = safeRelation(1, 2, 2);
                if (independent) status = DirectoryContentEqual(lr) && DirectoryContentEqual(lb) && DirectoryContentEqual(rb) ? ((lr == "Equivalent" || lb == "Equivalent" || rb == "Equivalent") ? "Equivalent" : "Equal") : (lr == "TypeConflict" || lb == "TypeConflict" || rb == "TypeConflict") ? "TypeConflict" : "Different";
                else if (DirectoryContentEqual(lr)) status = DirectoryContentEqual(lb) ? lr : !entries[0] ? "BothDeleted" : "BothSame";
                else if (DirectoryContentEqual(lb)) status = !entries[1] ? "RightDeleted" : !entries[2] ? "RightAdded" : "RightChanged";
                else if (DirectoryContentEqual(rb)) status = !entries[0] ? "LeftDeleted" : !entries[2] ? "LeftAdded" : "LeftChanged";
                else status = "Conflict";
            }
            if (!errors.isEmpty()) status = "Error";
            DirectoryRow Row;
            Row.path_ = relative(entries[0] ? entries[0] : entries[1] ? entries[1] : entries[2]);
            Row.errors_ = std::move(errors);
            int Index = 0;
            for (const auto& Name : {status, lr, lb, rb}) {
                const auto Id = statusNames().indexOf(Name);
                if (Id < 0) throw Failure("InvalidDirectoryStatus");
                Row.statuses_[Index++] = quint8(Id);
            }
            for (int Side = 0; Side < 3; ++Side) {
                const auto* Entry = entries[Side];
                if (!Entry) continue;
                Row.sides_[Side] = {Entry->path_ == Row.path_ ? QString{} : Entry->path_, Entry->size_,
                    Entry->modifiedUtcMs_, true, Entry->directory_, bool(Entry->attributes_ & FILE_ATTRIBUTE_REPARSE_POINT), Entry->link_};
            }
            return Row;
        }
        int directoryJobs(const QStringList& Roots, qsizetype Count, const DirectoryPolicy& Policy)
        {
            if (Policy.level_ == "metadata") return 1;
            const auto Jobs = qEnvironmentVariableIntValue("HC_COMPARE_DIRECTORY_JOBS");
            if (Jobs == 1 || Jobs == 2 || Jobs == 4) return Jobs;
            if (Count < 64) return 1;
            // A remote root caps the entire comparison, including mixed
            // local/remote pairs. Avoid parallel seeks on removable media.
            int Limit = 4;
            for (const auto& Root : Roots) {
                if (locator(Root).kind_ == storage::LocatorKind::Smb) { Limit = 2; continue; }
                const auto Drive = QDir::toNativeSeparators(QDir(Root).absolutePath()).left(3);
                if (Drive.size() != 3 || Drive[1] != ':') return 1;
                const auto Type = GetDriveTypeW(reinterpret_cast<LPCWSTR>(Drive.utf16()));
                if (Type == DRIVE_REMOTE) Limit = 2;
                else if (Type != DRIVE_FIXED) return 1;
            }
            return Limit;
        }
    }
    void CompareDirectory(const Request& Input, Result& Value, const Budget& Limits)
    {
        const bool independent = !Input.file3_.isEmpty();
        QElapsedTimer Time; Time.start();
        auto captured = std::make_shared<std::vector<DirectorySnapshot>>();
        DirectoryProgress progress; progress.phase_ = "scan";
        auto flushed = std::chrono::steady_clock::now();
        const auto flush = [&](bool Force) {
            if (!Input.directoryProgress_) return;
            const auto now = std::chrono::steady_clock::now();
            if (!Force && progress.rows_.size() < 512 && now - flushed < std::chrono::milliseconds(100)) return;
            DirectoryProgress batch; batch.phase_ = progress.phase_; batch.side_ = progress.side_; batch.processed_ = progress.processed_; batch.total_ = progress.total_;
            batch.currentPath_ = progress.currentPath_; batch.comparedBytes_ = progress.comparedBytes_; batch.fileBytes_ = progress.fileBytes_;
            batch.rows_ = std::move(progress.rows_); Input.directoryProgress_->Push(std::move(batch), Limits);
            progress.rows_ = {}; flushed = now;
        };
        const QStringList roots = independent ? QStringList{Input.file1_, Input.file2_, Input.file3_} : Input.base_.isEmpty() ? QStringList{Input.file1_, Input.file2_} : QStringList{Input.file1_, Input.file2_, Input.base_};
        captured->reserve(roots.size());
        std::vector<Enumeration> scans;
        for (const auto& root : roots)
        {
            captured->push_back(prepareDirectory(root, Input.directory_, Limits));
            scans.emplace_back(captured->back().entry_);
        }
        bool scanning = true;
        while (scanning)
        {
            scanning = false;
            for (int side = 0; side < roots.size(); ++side)
            {
                if (scans[side].pending_.isEmpty()) continue;
                scanning = true; progress.side_ = -2; progress.phase_ = "scan";
                const bool rootListing = (*captured)[side].entries_.isEmpty();
                enumerate((*captured)[side], Input.directory_, Limits, true, [&](const DirectoryEntry& Entry) {
                    ++progress.processed_;
                    if (!Input.directoryProgress_) return;
                    DirectoryRow row; row.path_ = Entry.path_; row.statuses_[0] = 18;
                    row.sides_[side] = {Entry.path_, Entry.size_, Entry.modifiedUtcMs_, true, Entry.directory_, bool(Entry.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT), Entry.link_};
                    progress.rows_.append(row); flush(false);
                }, &scans[side], Input.directoryProgress_ ? Input.directoryProgress_->Priority() : QString{});
                flush(rootListing);
            }
        }
        flush(true);
        const auto ScanMs = Time.elapsed();
        const bool three = captured->size() == 3;
        Value.operation_ = independent ? "directory-compare3" : three ? "directory3" : "directory2";
        Value.directoryLevel_ = Input.directory_.level_;
        Value.directoryFiltered_ = !Input.directory_.include_.isEmpty() || !Input.directory_.exclude_.isEmpty();
        QSet<QString> keys;
        for (const auto& tree : *captured) for (auto it = tree.entries_.cbegin(); it != tree.entries_.cend(); ++it) keys.insert(it.key());
        auto sorted = keys.values(); std::sort(sorted.begin(), sorted.end());
        bool different = false, conflict = false;
        progress.phase_ = "compare"; progress.side_ = -1; progress.processed_ = 0; progress.total_ = sorted.size(); flush(true);
        for (const auto& snapshot : *captured) for (auto it = snapshot.issues_.cbegin(); it != snapshot.issues_.cend(); ++it)
        {
            Value.directoryComplete_ = false;
            Value.warnings_.append(QJsonObject{{"root", snapshot.root_}, {"path", it.key()}, {"error", it.value()}});
        }
        std::vector<bool> compared(std::size_t(sorted.size()), false);
        Value.entries_.resize(sorted.size());
        struct CompletedRows
        {
            DirectoryEntries& rows_;
            ~CompletedRows() { rows_.removeIf([](const DirectoryRow& Row) { return Row.path_.isEmpty(); }); }
        } completedRows{Value.entries_};
        // Exact requests precede subtree ranges. Keep the range cursor so a
        // large expanded folder never incurs a fresh scan for every child.
        struct Range { QString prefix_; qsizetype cursor_; };
        std::deque<Range> Branches;
        std::deque<qsizetype> Preferred, VisibleRows;
        int Consecutive = 0;
        qsizetype next = 0;
        const auto Pick = [&]() -> qsizetype
        {
            qsizetype selected = -1;
            if (Input.directoryProgress_)
            {
                std::optional<QStringList> Visible;
                const auto Paths = Input.directoryProgress_->TakePriorities(&Visible);
                if (Visible) {
                    VisibleRows.clear();
                    for (const auto& Path : *Visible) {
                        const auto At = std::lower_bound(sorted.cbegin(), sorted.cend(), Path);
                        if (At != sorted.cend() && *At == Path) VisibleRows.push_back(At - sorted.cbegin());
                    }
                }
                for (auto It = Paths.crbegin(); It != Paths.crend(); ++It)
                {
                    const auto At = std::lower_bound(sorted.cbegin(), sorted.cend(), *It);
                    if (At != sorted.cend() && *At == *It) Preferred.push_front(At - sorted.cbegin());
                    const auto Prefix = *It + '/';
                    const auto Child = std::lower_bound(sorted.cbegin(), sorted.cend(), Prefix);
                    if (Child != sorted.cend() && Child->startsWith(Prefix))
                        Branches.push_front({Prefix, Child - sorted.cbegin()});
                }
                while (Preferred.size() > 64) Preferred.pop_back();
                while (Branches.size() > 64) Branches.pop_back();
                if (Consecutive < 3)
                {
                    while (!Preferred.empty() && selected < 0) {
                        const auto Row = Preferred.front(); Preferred.pop_front();
                        if (!compared[Row]) selected = Row;
                    }
                    while (!VisibleRows.empty() && selected < 0) {
                        const auto Row = VisibleRows.front(); VisibleRows.pop_front();
                        if (!compared[Row]) selected = Row;
                    }
                    while (!Branches.empty() && selected < 0) {
                        auto& Branch = Branches.front();
                        if (Branch.cursor_ >= sorted.size() || !sorted.at(Branch.cursor_).startsWith(Branch.prefix_)) {
                            Branches.pop_front(); continue;
                        }
                        const auto Row = Branch.cursor_++;
                        if (!compared[Row]) selected = Row;
                    }
                }
            }
            Consecutive = selected < 0 ? 0 : Consecutive + 1;
            if (selected < 0)
            {
                while (next < sorted.size() && compared[std::size_t(next)]) ++next;
                selected = next++;
            }
            compared[std::size_t(selected)] = true;
            return selected;
        };
        struct Work { DirectoryRow row_; ReadMetrics metrics_; };
        ReadMetrics Stats;
        const int Jobs = directoryJobs(roots, sorted.size(), Input.directory_);
        const auto& Trees = *captured;
        const auto Publish = [&](qsizetype Selected, Work Result) {
            Stats.reads_ += Result.metrics_.reads_;
            Stats.bytes_ += Result.metrics_.bytes_;
            Stats.hits_ += Result.metrics_.hits_;
            const auto status = Result.row_.Status();
            if (status == "Error") Value.directoryComplete_ = false;
            conflict |= status == "Conflict" || status == "TypeConflict";
            different |= !DirectoryContentEqual(status);
            Value.entries_[Selected] = std::move(Result.row_);
            ++progress.processed_;
            if (Input.directoryProgress_) { progress.rows_.append(Value.entries_.at(Selected)); flush(false); }
        };
        // Only the coordinator publishes results or waits for the GUI. A
        // private pool joins on unwind before the immutable snapshots expire.
        struct Pending { qsizetype index_; std::future<Work> result_; };
        std::deque<Pending> Small;
        std::optional<Pending> Large;
        std::atomic<quint64> Done{0}, Total{0};
        QThreadPool Pool;
        Pool.setMaxThreadCount(Jobs);
        const auto FinishSmall = [&] {
            auto& Item = Small.front();
            Publish(Item.index_, Item.result_.get());
            Small.pop_front();
        };
        const auto FinishLarge = [&](bool Wait) {
            if (!Large) return;
            while (Large->result_.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) {
                Limits.Check();
                progress.comparedBytes_ = Done.load(); progress.fileBytes_ = Total.load();
                flush(false);
                if (!Wait) return;
                Large->result_.wait_for(std::chrono::milliseconds(25));
            }
            progress.currentPath_.clear();
            Publish(Large->index_, Large->result_.get());
            Large.reset();
        };
        for (qsizetype I = 0; I < sorted.size(); ++I)
        {
            Limits.Check();
            FinishLarge(false);
            if (Small.size() + size_t(Large.has_value()) >= size_t(Jobs)) FinishSmall();
            const auto Selected = Pick();
            const auto& Key = sorted.at(Selected);
            QString LargePath;
            if (Input.directory_.level_ != "metadata") {
                for (const auto& Tree : Trees) {
                    const auto It = Tree.entries_.constFind(Key);
                    if (It != Tree.entries_.cend() && !It->directory_ && It->size_ >= 1024 * 1024) {
                        LargePath = It->path_; break;
                    }
                }
            }
            const bool Big = !LargePath.isEmpty();
            if (Big) {
                FinishLarge(true);
                progress.comparedBytes_ = progress.fileBytes_ = 0;
                Done = 0; Total = 0;
                progress.currentPath_ = LargePath;
            }
            const auto Run = [&, Key, Big] {
                Work Item;
                ByteProgress Report;
                if (Big && Input.directoryProgress_) Report = [&](quint64 Bytes, quint64 Size) {
                    if (Jobs > 1) { Total = Size; Done = Bytes; }
                    else { progress.comparedBytes_ = Bytes; progress.fileBytes_ = Size; flush(false); }
                };
                Item.row_ = compareRow(Input, Trees, Key, Limits, Report, Item.metrics_);
                return Item;
            };
            if (Jobs == 1) {
                auto Item = Run();
                progress.currentPath_.clear();
                Publish(Selected, std::move(Item));
                continue;
            }
            auto Task = std::make_shared<std::packaged_task<Work()>>(Run);
            Pending Item{Selected, Task->get_future()};
            Pool.start([Task] { (*Task)(); });
            if (Big) Large.emplace(std::move(Item));
            else Small.push_back(std::move(Item));
        }
        while (!Small.empty()) FinishSmall();
        FinishLarge(true);
        const auto CompareMs = Time.elapsed();
        flush(true); progress.phase_ = "validate"; flush(true);
        // Two traversals detect membership/revision changes; this is not an atomic filesystem snapshot.
        if (Value.directoryComplete_) for (const auto& snapshot : *captured) ValidateDirectory(snapshot, Input.directory_, Limits);
        if (qEnvironmentVariableIsSet("HC_COMPARE_TIMINGS"))
            qInfo("directory id=%llu jobs=%d rows=%lld scanMs=%lld compareMs=%lld validateMs=%lld blockReads=%llu blockBytes=%llu reuse=%llu",
                Input.directoryProgress_ ? Input.directoryProgress_->traceId_ : 0ULL, Jobs, sorted.size(), ScanMs, CompareMs - ScanMs, Time.elapsed() - CompareMs, Stats.reads_, Stats.bytes_, Stats.hits_);
        Value.directories_ = std::move(captured);
        Value.exitCode_ = Value.directoryComplete_ ? (different ? 1 : 0) : 2;
        Value.outcome_ = Value.directoryComplete_ ? (conflict ? "Conflict" : different ? "Different" : "Equal") : "Partial";
        if (!Value.directoryComplete_) Value.error_ = "DirectoryComparisonIncomplete";
    }
    void ProjectDirectoryPair(const Request& Input, const Result& Comparison, Request& PairInput, Result& PairComparison, const Budget& Limits)
    {
        const auto pair = Input.directoryPair_;
        if (Input.file3_.isEmpty() || !Comparison.directories_ || Comparison.directories_->size() != 3 || pair[0] < 0 || pair[1] > 2 || pair[0] >= pair[1]) throw Failure("DirectoryPairInvalid");
        PairInput = Input; PairInput.file3_.clear(); PairInput.base_.clear(); PairInput.directoryProgress_.reset();
        const std::array roots{Input.file1_, Input.file2_, Input.file3_}; PairInput.file1_ = roots[pair[0]]; PairInput.file2_ = roots[pair[1]];
        PairInput.inputEncodings_ = {Input.inputEncodings_[pair[0]], Input.inputEncodings_[pair[1]], QString{}};
        // The unselected third tree remains protected when a pair writes elsewhere.
        for (int side = 0; side < 3; ++side) if (side != pair[0] && side != pair[1]) PairInput.protectedInputs_.append(roots[side]);
        PairComparison = Comparison; PairComparison.operation_ = "directory2"; PairComparison.entries_.clear();
        PairComparison.directories_ = std::make_shared<const std::vector<DirectorySnapshot>>(std::vector<DirectorySnapshot>{(*Comparison.directories_)[pair[0]], (*Comparison.directories_)[pair[1]]});
        const int statusIndex = pair == std::array{0, 1} ? 1 : pair == std::array{0, 2} ? 2 : 3;
        for (const auto& row : Comparison.entries_) {
            Limits.Check(); if (!row.sides_[pair[0]].present_ && !row.sides_[pair[1]].present_) continue;
            DirectoryRow projected; projected.path_ = row.path_; projected.errors_ = row.errors_; projected.sides_[0] = row.sides_[pair[0]]; projected.sides_[1] = row.sides_[pair[1]]; projected.statuses_[0] = projected.statuses_[1] = row.statuses_[statusIndex]; PairComparison.entries_.append(projected);
        }
    }
}
