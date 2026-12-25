#include "wcxMutation.hpp"
#include "wcxBackend.hpp"
#include "wcxStorage.hpp"
#include "nativeMaterializer.hpp"
#include "commonLibs/storage/archiveDiscovery.hpp"
#include "commonLibs/storage/nativeNetworkPath.hpp"
#include "commonLibs/storage/nativeTemporaryDirectory.hpp"
#include "HyperCommanderBuiltInPlugin/SevenZip/zipxVolumes.hpp"
#include "HyperCommanderBuiltInPlugin/SevenZip/zipRemoteEdit.hpp"
#include "commonLibs/plugins/archiveVolumeNames.hpp"
#include "nativeWritableStorage.hpp"
#include "storageProviders.hpp"
#include <QtCore>
#include <chrono>
#include <set>
#include <array>
#include <thread>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace hc::storage
{
    namespace
    {
        Error Invalid(std::string Code) { return {ErrorCategory::InvalidRequest, std::move(Code), {"wcx"}}; }
        std::wstring Native(const QString& Path) { return QDir::toNativeSeparators(Path).toStdWString(); }
        bool Inside(const std::string& Path, const std::string& Parent) { return Path == Parent || Path.starts_with(Parent + "/"); }
        std::string Parent(const std::string& Path) { const auto Slash = Path.find_last_of('/'); return Slash == 0 ? "/" : Path.substr(0, Slash); }
        Result<std::string> SafePath(std::string Path, std::size_t MaxDepth)
        {
            if (Path.size() < 2 || Path.front() != '/' || Path.back() == '/' || Path.find('\0') != std::string::npos)
                return Invalid("invalid-archive-mutation-path");
            const auto Text = QString::fromStdString(Path);
            if (Text.toUtf8().toStdString() != Path || Text.size() > 1000) return Invalid("archive-mutation-path-encoding-or-length");
            const auto Parts = Text.mid(1).split('/');
            if (static_cast<std::size_t>(Parts.size()) > MaxDepth) return Error{ErrorCategory::BudgetExceeded, "archive-depth-budget"};
            for (const auto& Part : Parts)
            {
                const auto Stem = Part.section('.', 0, 0).toUpper();
                if (Part.isEmpty() || Part == "." || Part == ".." || Part.endsWith('.') || Part.endsWith(' ')
                    || Part.size() > 255 || Part.contains(QRegularExpression("[\\\\:*?\"<>|\\x{0000}-\\x{001f}]"))
                    || Stem == "CON" || Stem == "PRN" || Stem == "AUX" || Stem == "NUL"
                    || Stem.contains(QRegularExpression("^(COM|LPT)[1-9¹²³]$")))
                    return Invalid("archive-mutation-name-not-representable");
            }
            return Path;
        }
        std::uint32_t Crc(std::uint32_t Value, const QByteArray& Bytes)
        {
            static const auto Table = [] { std::array<std::uint32_t, 256> Values{}; for (std::uint32_t Index = 0; Index < 256; ++Index) {
                auto Value = Index; for (int Bit = 0; Bit < 8; ++Bit) Value = (Value >> 1) ^ ((Value & 1) ? 0xedb88320u : 0); Values[Index] = Value; } return Values; }();
            for (const auto Byte : Bytes) Value = (Value >> 8) ^ Table[(Value ^ static_cast<unsigned char>(Byte)) & 255];
            return Value;
        }
        using Stage = OperationContext::Progress::Stage;
        // Reports the progress of one part of a change as its share of the whole.
        OperationContext PartOf(OperationContext Context, double From, double To)
        {
            if (!Context.reportProgress_ || To <= From) return Context;
            Context.reportProgress_ = [Report = std::move(Context.reportProgress_), From, To](const OperationContext::Progress& Value) {
                auto Shown = Value;
                if (Value.workTotal_)
                {
                    const auto Whole = double(*Value.workTotal_) / (To - From);
                    Shown.workTotal_ = std::uint64_t(Whole);
                    Shown.workDone_ = std::uint64_t(Whole * From) + Value.workDone_.value_or(0);
                }
                Report(Shown);
            };
            return Context;
        }
        // One bar for successive stages which each count their own bytes. The
        // expected bytes of a stage are its weight. It never goes back, not even
        // when another way to make the change starts over.
        class StageProgress
        {
        public:
            explicit StageProgress(std::function<void(const OperationContext::Progress&)> Report) : report_(std::move(Report)) {}
            void Expect(std::vector<std::pair<Stage, std::uint64_t>> Work)
            {
                std::lock_guard Lock(mutex_);
                before_ = share_; work_ = std::move(Work); total_ = 0; checked_ = false;
                for (const auto& Item : work_) total_ += double(Item.second);
                // The rest is the replacement of the original after Prepare.
                total_ /= 0.99;
            }
            void Report(Stage At, const OperationContext::Progress& Value)
            {
                if (!report_) return;
                std::lock_guard Lock(mutex_);
                // A writer may check what it added itself. That and the check of
                // the whole archive after it take half of the stage each.
                const bool Inner = At == Stage::Rewriting && Value.verifying_;
                if (Inner) { At = Stage::Verifying; checked_ = true; }
                auto Shown = Value; Shown.stage_ = At; Shown.workDone_.reset(); Shown.workTotal_.reset();
                if (total_ > 0)
                {
                    double Done = 0;
                    for (const auto& [Item, Bytes] : work_)
                    {
                        if (Item != At) { Done += double(Bytes); continue; }
                        auto Part = Value.bytesTotal_.value_or(0) ? std::min(1.0, double(Value.bytesDone_) / double(*Value.bytesTotal_)) : 0;
                        if (At == Stage::Verifying && checked_) Part = (Inner ? 0 : 0.5) + Part / 2;
                        Done += double(Bytes) * Part;
                        break;
                    }
                    share_ = std::max(share_, before_ + (1 - before_) * std::min(1.0, Done / total_));
                    const auto Whole = total_ / (1 - before_);
                    Shown.workTotal_ = std::uint64_t(Whole); Shown.workDone_ = std::uint64_t(Whole * share_);
                }
                report_(Shown);
            }
            void Report(Stage At, std::uint64_t Done, std::uint64_t Total)
            { OperationContext::Progress Value; Value.bytesDone_ = Done; Value.bytesTotal_ = Total; Report(At, Value); }
        private:
            std::function<void(const OperationContext::Progress&)> report_;
            std::mutex mutex_;
            std::vector<std::pair<Stage, std::uint64_t>> work_;
            double total_ = 0, before_ = 0, share_ = 0;
            bool checked_ = false;
        };
        struct DraftEntry
        {
            EntrySnapshot entry_;
            std::shared_ptr<IContentSource> content_;
            bool changed_ = false;
            bool reuseData_ = false;
            std::string metadataOrigin_;
            bool renamed_ = false; // an unmodified archive record under a new name
        };
        class Session final : public IArchiveMutationSession
        {
        public:
            Session(std::string Plugin, Locator Root, std::shared_ptr<IStorageProvider> Reader,
                std::string Temporary, ArchiveMutationLimits Limits, EntrySnapshot Original,
                std::shared_ptr<IStorageProvider> NativeReader, std::shared_ptr<IWritableStorage> Writer, std::shared_ptr<hc::plugins::IArchiveBackend> Backend)
                : plugin_(std::move(Plugin)), root_(std::move(Root)), reader_(std::move(Reader)), temporary_(std::move(Temporary)),
                  limits_(Limits), original_(std::move(Original)), native_(std::move(NativeReader)), writer_(std::move(Writer)),
                  backend_(Backend ? std::move(Backend) : hc::plugins::MakeInProcessWcxBackend(plugin_)) {}
            ~Session() { Abort(); }
            Result<Unit> PrepareTogether(std::vector<ArchiveChange> Changes, std::unique_ptr<IArchiveMutationSession> Other,
                std::vector<ArchiveChange> OtherChanges, OperationContext Context) override
            {
                auto* Peer = dynamic_cast<Session*>(Other.get());
                if (state_ != State::New || !Peer || Peer->state_ != State::New
                    || root_.root_ != Peer->root_.root_ || SameArchiveContainer(root_, Peer->root_))
                    return Invalid("archive-joint-session-mismatch");
                state_ = State::Preparing;
                try
                {
                    if (Changes.empty())
                    {
                        parent_ = std::move(Other);
                        auto Prepared = parent_->Prepare(std::move(OtherChanges), Context);
                        if (Prepared.HasValue()) { state_ = State::Prepared; return Unit{}; }
                        const auto Failure = Prepared.Failure(); Abort(); return Failure;
                    }
                    struct Branch { Session* session_; std::unique_ptr<IArchiveMutationSession> owner_; std::vector<ArchiveChange> changes_; };
                    Branch Left{this, {}, std::move(Changes)}, Right{Peer, std::move(Other), std::move(OtherChanges)};
                    std::vector<std::shared_ptr<IMaterializedFileLease>> Leases;
                    // Every rewritten container takes half of what is left.
                    double Reached = 0;
                    const auto NextPart = [&] { const auto From = std::exchange(Reached, (1 + Reached) / 2); return PartOf(Context, From, Reached); };
                    const auto Promote = [&](Branch& Branch) -> Result<Unit> {
                        auto& Current = *Branch.session_;
                        if (Current.root_.nesting_.size() <= 1) return Invalid("archive-joint-root-mismatch");
                        auto Candidate = Current.prepareCandidate(std::move(Branch.changes_), Current.track(NextPart()));
                        if (!Candidate.HasValue()) return Candidate.Failure();
                        Leases.push_back(Candidate.Value());
                        auto Container = ResolveWcxContainer(Current.native_, Context); if (!Container.HasValue()) return Container.Failure();
                        auto ParentRoot = Current.original_.locator_; ParentRoot.nesting_.back().entry_ = "/";
                        auto Parent = BeginWcxMutation({}, ParentRoot, Current.native_, Current.temporary_, Current.limits_, Context, Current.writer_, Container.Value().backend_);
                        if (!Parent.HasValue()) return Parent.Failure();
                        auto LocalReader = MakeNativeReadProvider(LocatorKind::Local);
                        auto Local = LocalReader->Resolve({LocatorKind::Local, Candidate.Value()->LocalPath()}, Context).get(); if (!Local.HasValue()) return Local.Failure();
                        ArchiveChange Change{ArchiveChangeKind::Put, Current.original_.locator_.nesting_.back().entry_, {},
                            std::make_shared<ProviderContentSource>(LocalReader, Local.Value()), {}, {true, Current.original_.id_.revision_}};
                        auto Fresh = Current.native_->Stat(Current.original_.id_, Context).get(); if (!Fresh.HasValue()) return Fresh.Failure();
                        Branch.owner_ = std::move(Parent.Value()); Branch.session_ = static_cast<Session*>(Branch.owner_.get());
                        Branch.changes_ = {std::move(Change)}; return Unit{};
                    };
                    Result<Unit> Prepared = Unit{};
                    while (!SameArchiveContainer(Left.session_->root_, Right.session_->root_))
                    {
                        Prepared = Promote(Left.session_->root_.nesting_.size() >= Right.session_->root_.nesting_.size() ? Left : Right);
                        if (!Prepared.HasValue()) break;
                    }
                    if (Prepared.HasValue())
                    {
                        if (Left.session_->original_.locator_ != Right.session_->original_.locator_
                            || Left.session_->original_.id_.revision_ != Right.session_->original_.id_.revision_)
                            Prepared = Error{ErrorCategory::StaleRevision, "archive-joint-base-changed"};
                        else
                        {
                            // Both child candidates replace members of the same
                            // original container. A single batch checks and lifts
                            // their combined result through the remaining parents.
                            auto& Target = Left.session_ == this ? Left : Right.session_ == this ? Right : Left;
                            auto& Source = &Target == &Left ? Right : Left;
                            for (auto& Change : Source.changes_)
                            {
                                if (!Change.source_) continue;
                                auto At = Target.session_->root_; At.nesting_.back().entry_ = Change.path_;
                                auto Selected = Source.session_->reader_->Stat(*Change.source_, Context).get();
                                if (!Selected.HasValue()) return Selected.Failure();
                                auto Fresh = Target.session_->reader_->Resolve(At, Context).get();
                                if (!Fresh.HasValue()) return Fresh.Failure();
                                if (Fresh.Value().locator_ != Selected.Value().locator_ || Fresh.Value().id_.revision_ != Change.source_->revision_)
                                    return Error{ErrorCategory::StaleRevision, "archive-joint-source-changed"};
                                Change.source_ = Fresh.Value().id_;
                            }
                            Target.changes_.insert(Target.changes_.end(), std::make_move_iterator(Source.changes_.begin()), std::make_move_iterator(Source.changes_.end()));
                            const auto Last = PartOf(Context, Reached, 1);
                            if (Target.session_ == this) Prepared = prepare(std::move(Target.changes_), Last);
                            else
                            {
                                parent_ = std::move(Target.owner_);
                                Prepared = parent_->Prepare(std::move(Target.changes_), Last);
                            }
                        }
                    }
                    if (Prepared.HasValue()) { state_ = State::Prepared; return Unit{}; }
                    auto Failure = Prepared.Failure(); const auto Errors = Abort();
                    if (!Errors.empty()) Failure.userAction_ = "cleanup-pending:" + Errors.front().userAction_;
                    return Failure;
                }
                catch (...) { const auto Errors = Abort(); auto Failure = Error{ErrorCategory::Internal, "archive-joint-prepare-exception"};
                    if (!Errors.empty()) Failure.userAction_ = "cleanup-pending:" + Errors.front().userAction_; return Failure; }
            }
            Result<Unit> Prepare(std::vector<ArchiveChange> Changes, OperationContext Context) override
            {
                if (state_ != State::New) return Invalid("archive-session-not-new");
                state_ = State::Preparing;
                try
                {
                    auto Prepared = prepare(std::move(Changes), Context);
                    if (Prepared.HasValue()) { state_ = State::Prepared; return Prepared; }
                    auto Failure = Prepared.Failure(); const auto Errors = Abort();
                    if (!Errors.empty()) Failure.userAction_ = "cleanup-pending:" + Errors.front().userAction_;
                    return Failure;
                }
                catch (...) { const auto Errors = Abort(); auto Failure = Error{ErrorCategory::Internal, "archive-prepare-exception"};
                    if (!Errors.empty()) Failure.userAction_ = "cleanup-pending:" + Errors.front().userAction_; return Failure; }
            }
            Result<WriteReceipt> Commit(OperationContext Context) override
            {
                if (state_ != State::Prepared || (!output_ && !parent_)) return Invalid("archive-session-not-prepared");
                if (const auto Failure = Context.Check({"wcx"})) return *Failure;
                auto Result = parent_ ? parent_->Commit(Context) : output_->Commit(Context);
                // A list of the same archive or a virus check can hold the original for
                // a moment. It is not replaced yet then, and the prepared file is kept.
                const auto Until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
                while (output_ && !Result.HasValue() && Result.Failure().code_ == "win32:32"
                    && std::chrono::steady_clock::now() < Until && !Context.Check({"wcx"}))
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    auto Again = output_->Commit(Context);
                    // Past the point where it can start again. The first failure is the reason.
                    if (!Again.HasValue() && Again.Failure().code_ == "write-session-closed") break;
                    Result = std::move(Again);
                }
                if (Result.HasValue()) { state_ = State::Committed; output_.reset(); parent_.reset(); }
                else
                {
                    auto Failure = Result.Failure(); const auto Errors = Abort();
                    if (!Errors.empty()) Failure.userAction_ += ";cleanup-pending:" + Errors.front().userAction_;
                    return Failure;
                }
                return Result;
            }
            std::vector<Error> Abort() override
            {
                std::vector<Error> Errors;
                if (parent_) { Errors = parent_->Abort(); parent_.reset(); }
                if (output_) { const auto Result = output_->Abort(); if (!Result.HasValue()) Errors.push_back(Result.Failure()); output_.reset(); }
                if (state_ != State::Committed) state_ = State::Aborted;
                return Errors;
            }
        private:
            enum class State { New, Preparing, Prepared, Committed, Aborted };
            // This session reports its stages itself. Whatever it calls gets a
            // context which reports nothing, or into one stage.
            OperationContext track(OperationContext Context)
            {
                stages_ = std::make_shared<StageProgress>(std::exchange(Context.reportProgress_, {}));
                return Context;
            }
            OperationContext during(Stage At, OperationContext Context) const
            {
                Context.reportProgress_ = [Stages = stages_, At](const OperationContext::Progress& Value) { Stages->Report(At, Value); };
                return Context;
            }
            Result<Unit> snapshot(OperationContext Context)
            {
                std::vector<Locator> Pending{root_};
                while (!Pending.empty())
                {
                    auto At = std::move(Pending.back()); Pending.pop_back();
                    auto Cursor = reader_->Enumerate(At, Context).get(); if (!Cursor.HasValue()) return Cursor.Failure();
                    for (;;)
                    {
                        auto Page = Cursor.Value()->Next(Context.maxPageItems_, Context).get(); if (!Page.HasValue()) return Page.Failure();
                        if (Page.Value().entries_.empty() && !Page.Value().end_) return Invalid("archive-cursor-no-progress");
                        for (const auto& Entry : Page.Value().entries_)
                        {
                            if (Entry.locator_.kind_ != LocatorKind::Archive || Entry.locator_.root_ != root_.root_
                                || !SameArchiveContainer(Entry.locator_, root_)
                                || Entry.id_.providerId_ != reader_->Id()) return Invalid("archive-provider-entry-mismatch");
                            const auto Path = SafePath(Entry.locator_.nesting_.back().entry_, limits_.maxDepth_); if (!Path.HasValue()) return Path.Failure();
                            if (Parent(Path.Value()) != At.nesting_.back().entry_ || ((Entry.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) && !Entry.hints_.contains("metadataRename")))
                                return Invalid("archive-provider-entry-parent");
                            const auto Raw = Entry.hints_.find("wcxName");
                            if (!draft_.emplace(Path.Value(), DraftEntry{Entry, {}, false, false, Raw == Entry.hints_.end() ? std::string{} : Raw->second}).second) return Invalid("duplicate-archive-entry");
                            if (draft_.size() > limits_.maxEntries_) return Error{ErrorCategory::BudgetExceeded, "archive-entry-budget"};
                            if (Entry.directory_ && !(Entry.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT)) Pending.push_back(Entry.locator_);
                        }
                        if (Page.Value().end_) break;
                    }
                }
                before_ = draft_; return Unit{};
            }
            Result<Unit> expected(const std::string& Path, DestinationExpectation Expected)
            {
                const auto Found = draft_.find(Path);
                if ((Found != draft_.end()) != Expected.exists_) return Error{ErrorCategory::StaleRevision, "archive-destination-changed"};
                if (Found != draft_.end() && (!Expected.revision_ || Found->second.entry_.id_.revision_ != Expected.revision_))
                    return Error{ErrorCategory::StaleRevision, "archive-destination-revision-changed"};
                return Unit{};
            }
            Result<Unit> planBatchRename(const std::vector<ArchiveChange>& Changes, OperationContext Context)
            {
                std::map<std::string, DraftEntry> Renamed;
                std::set<std::string> Sources;
                const auto Folder = Parent(Changes.front().path_);
                for (const auto& Change : Changes)
                {
                    if (const auto Failure = Context.Check({"wcx"})) return *Failure;
                    const auto From = SafePath(Change.path_, limits_.maxDepth_);
                    if (!From.HasValue()) return From.Failure();
                    const auto To = SafePath(Change.target_, limits_.maxDepth_);
                    if (!To.HasValue()) return To.Failure();
                    if (Change.kind_ != ArchiveChangeKind::BatchRename || Change.destination_.exists_
                        || Parent(From.Value()) != Folder || Parent(To.Value()) != Folder || From.Value() == To.Value())
                        return Invalid("invalid-archive-batch-rename");
                    const auto Found = draft_.find(From.Value());
                    if (!Change.source_ || Found == draft_.end() || Found->second.entry_.id_ != *Change.source_)
                        return Error{ErrorCategory::StaleRevision, "archive-source-changed"};
                    const auto Move = [&](const auto& Node) -> Result<Unit> {
                        if (const auto Failure = Context.Check({"wcx"})) return *Failure;
                        const auto& [Path, Original] = Node;
                        if (Original.entry_.hints_.contains("virtualArchiveRoot") || !Sources.insert(Path).second)
                            return Invalid("invalid-archive-batch-rename");
                        auto Item = Original;
                        Item.renamed_ = Item.entry_.hints_.contains("ordinal");
                        Item.reuseData_ = Item.entry_.hints_.contains("metadataRename");
                        if (!Item.reuseData_ && !Item.entry_.directory_)
                            Item.content_ = std::make_shared<ProviderContentSource>(reader_, Item.entry_);
                        // A synthesized folder follows its children without adding a directory record.
                        Item.changed_ = !Item.entry_.directory_ || !Item.entry_.hints_.empty();
                        if (!Renamed.emplace(To.Value() + Path.substr(From.Value().size()), std::move(Item)).second)
                            return Invalid("archive-rename-collision");
                        return Unit{};
                    };
                    auto Moved = Move(*Found); if (!Moved.HasValue()) return Moved;
                    const auto Prefix = From.Value() + "/";
                    for (auto It = draft_.lower_bound(Prefix); It != draft_.end() && It->first.starts_with(Prefix); ++It)
                    {
                        Moved = Move(*It); if (!Moved.HasValue()) return Moved;
                    }
                }
                for (const auto& Path : Sources) draft_.erase(Path);
                draft_.merge(Renamed);
                if (!Renamed.empty()) return Invalid("archive-rename-collision");
                return Unit{};
            }
            Result<Unit> plan(const std::vector<ArchiveChange>& Changes, OperationContext Context)
            {
                if (Changes.empty() || Changes.size() > limits_.maxEntries_) return Invalid("archive-change-count");
                batchRename_ = Changes.front().kind_ == ArchiveChangeKind::BatchRename;
                if (batchRename_)
                {
                    const auto Renamed = planBatchRename(Changes, Context);
                    if (!Renamed.HasValue()) return Renamed;
                }
                else for (const auto& Change : Changes)
                {
                    if (const auto Failure = Context.Check({"wcx"})) return *Failure;
                    const auto Valid = SafePath(Change.path_, limits_.maxDepth_); if (!Valid.HasValue()) return Valid.Failure();
                    if (Change.kind_ == ArchiveChangeKind::Remove || Change.kind_ == ArchiveChangeKind::Rename)
                    {
                        if (!Change.source_ || !draft_.contains(Change.path_) || draft_.at(Change.path_).changed_
                            || draft_.at(Change.path_).entry_.id_ != *Change.source_) return Error{ErrorCategory::StaleRevision, "archive-source-changed"};
                        if (Change.kind_ == ArchiveChangeKind::Rename)
                        {
                            const auto Target = SafePath(Change.target_, limits_.maxDepth_); if (!Target.HasValue()) return Target.Failure();
                            if (Inside(Change.target_, Change.path_)) return Invalid("archive-rename-inside-source");
                            if (Change.destination_.exists_) return Error{ErrorCategory::Unsupported, "archive-rename-replace-unavailable"};
                            const auto Expected = expected(Change.target_, Change.destination_); if (!Expected.HasValue()) return Expected;
                        }
                        std::vector<std::pair<std::string, DraftEntry>> Renamed;
                        std::vector<std::string> Affected{Change.path_};
                        const auto Prefix = Change.path_ + "/";
                        for (auto It = draft_.lower_bound(Prefix); It != draft_.end() && It->first.starts_with(Prefix); ++It) Affected.push_back(It->first);
                        for (const auto& Path : Affected)
                        {
                            if (Change.kind_ == ArchiveChangeKind::Rename)
                            {
                                auto Item = draft_.at(Path);
                                Item.renamed_ = Item.renamed_ || (!Item.changed_ && Item.entry_.hints_.contains("ordinal"));
                                Item.reuseData_ = Item.entry_.hints_.contains("metadataRename");
                                if (!Item.reuseData_ && !Item.entry_.directory_ && !Item.content_) Item.content_ = std::make_shared<ProviderContentSource>(reader_, Item.entry_);
                                Item.changed_ = true;
                                Renamed.emplace_back(Change.target_ + Path.substr(Change.path_.size()), std::move(Item));
                            }
                            draft_.erase(Path);
                        }
                        for (auto& [Path, Item] : Renamed)
                            if (!draft_.emplace(Path, std::move(Item)).second) return Invalid("archive-rename-collision");
                    }
                    else if (Change.kind_ == ArchiveChangeKind::Put || Change.kind_ == ArchiveChangeKind::MakeDirectory)
                    {
                        const auto Expected = expected(Change.path_, Change.destination_); if (!Expected.HasValue()) return Expected;
                        if (draft_.contains(Change.path_) && draft_.at(Change.path_).entry_.directory_) return Invalid("archive-directory-replace");
                        DraftEntry Item; Item.changed_ = true; Item.entry_.directory_ = Change.kind_ == ArchiveChangeKind::MakeDirectory;
                        if (draft_.contains(Change.path_) && (draft_.at(Change.path_).entry_.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT)) return Error{ErrorCategory::Unsupported, "archive-special-content-replace"};
                        if (draft_.contains(Change.path_)) Item.metadataOrigin_ = draft_.at(Change.path_).metadataOrigin_;
                        if (!Item.entry_.directory_)
                        {
                            if (!Change.content_) return Invalid("archive-content-required");
                            Item.content_ = Change.content_; Item.entry_ = Item.content_->Describe();
                            if (Item.entry_.directory_ || Item.entry_.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) return Invalid("archive-file-content-required");
                        }
                        if (draft_.contains(Change.path_) && draft_.at(Change.path_).entry_.hints_.contains("encrypted")) Item.entry_.hints_["encrypted"] = "1";
                        draft_[Change.path_] = std::move(Item);
                    }
                    else return Invalid("archive-change-kind");
                }
                std::set<QString> NativeNames;
                std::vector<std::string> Parents;
                std::uint64_t ExpandedBytes = 0;
                for (const auto& [Path, Item] : draft_)
                {
                    const auto Valid = SafePath(Path, limits_.maxDepth_); if (!Valid.HasValue()) return Valid.Failure();
                    if (!NativeNames.insert(QString::fromStdString(Path).toCaseFolded()).second) return Invalid("archive-native-name-collision");
                    if (!Item.entry_.directory_)
                    {
                        if (Item.entry_.size_ > limits_.maxInputBytes_ - ExpandedBytes) return Error{ErrorCategory::BudgetExceeded, "archive-expanded-byte-budget"};
                        ExpandedBytes += Item.entry_.size_;
                        if (Item.entry_.hints_.contains("packedSize"))
                        {
                            const auto Reported = std::stoull(Item.entry_.hints_.at("packedSize"));
                            const auto Packed = Reported ? Reported : original_.size_;
                            if (Context.workload_.IsAutomatic() && Item.entry_.size_ && (!Packed || (Item.entry_.size_ - 1) / Packed >= Context.workload_.automaticExpansionRatio_)) return Error{ErrorCategory::BudgetExceeded, "archive-expansion-budget"};
                        }
                    }
                    for (auto Up = Parent(Path); Up != "/"; Up = Parent(Up))
                    {
                        if (draft_.contains(Up) && !draft_.at(Up).entry_.directory_) return Invalid("archive-file-parent");
                        if (!draft_.contains(Up)) Parents.push_back(Up);
                    }
                }
                for (const auto& Path : Parents) { DraftEntry Item; Item.entry_.directory_ = true; Item.changed_ = true; draft_.try_emplace(Path, std::move(Item)); }
                // A synthesized parent has no archive record of its own. Once
                // its last descendant is removed it disappears naturally.
                std::vector<std::string> ImplicitParents;
                for (const auto& [Path, Item] : draft_)
                    if (Item.entry_.directory_ && !Item.changed_ && Item.entry_.hints_.empty()) ImplicitParents.push_back(Path);
                for (auto It = ImplicitParents.rbegin(); It != ImplicitParents.rend(); ++It)
                {
                    const auto Prefix = *It + "/";
                    const auto Child = draft_.lower_bound(Prefix);
                    if (Child == draft_.end() || !Child->first.starts_with(Prefix)) draft_.erase(*It);
                }
                if (draft_.size() > limits_.maxEntries_) return Error{ErrorCategory::BudgetExceeded, "archive-entry-budget"};
                return Unit{};
            }
            Result<Unit> copySource(const std::shared_ptr<IContentSource>& Source, const QString& To, OperationContext Context, std::uint32_t* Checksum = nullptr,
                const std::function<void(std::uint64_t)>& Copied = {})
            {
                const auto Description = Source->Describe();
                const auto Verified = Source->Verify(Context).get(); if (!Verified.HasValue()) return Verified.Failure();
                auto ReadContext = Context; ReadContext.denyConcurrentMutation_ = true;
                auto Stream = Source->OpenRead(ReadContext).get(); if (!Stream.HasValue()) return Stream.Failure();
                QFile File(To); if (!File.open(QIODevice::WriteOnly | QIODevice::Truncate)) return Error{ErrorCategory::Unavailable, "archive-stage-open"};
                std::uint64_t Written = 0; std::uint32_t Check = 0xffffffff;
                for (;;)
                {
                    if (const auto Failure = Context.CheckOrWait({"wcx"})) return *Failure;
                    auto Chunk = Stream.Value()->Read(std::min(Context.maxReadBytes_, std::size_t{1024 * 1024}), Context).get(); if (!Chunk.HasValue()) return Chunk.Failure();
                    if (Chunk.Value().bytes_.size() > std::min(Context.maxReadBytes_, std::size_t{1024 * 1024})
                        || Written > Description.size_ || Chunk.Value().bytes_.size() > Description.size_ - Written)
                        return Error{ErrorCategory::BudgetExceeded, "archive-input-size-changed"};
                    const auto Bytes = QByteArray::fromRawData(reinterpret_cast<const char*>(Chunk.Value().bytes_.data()), Chunk.Value().bytes_.size());
                    if (File.write(Bytes) != Bytes.size()) return Error{ErrorCategory::Unavailable, "archive-stage-write"};
                    Written += Bytes.size(); Check = Crc(Check, Bytes);
                    if (Copied) Copied(Written);
                    if (Chunk.Value().eof_) break;
                    if (Bytes.isEmpty()) return Invalid("archive-stream-no-progress");
                }
                if (Written != Description.size_) return Error{ErrorCategory::StaleRevision, "archive-input-size-changed"};
                if (!File.flush()) return Error{ErrorCategory::Unavailable, "archive-stage-flush"};
                if (Checksum) *Checksum = Check ^ 0xffffffff;
                if (!File.setFileTime(QDateTime::fromMSecsSinceEpoch(Description.modifiedUtcMs_), QFileDevice::FileModificationTime))
                    return Error{ErrorCategory::Unavailable, "archive-input-metadata"};
                File.close(); Stream.Value().reset();
                // Preserve Windows metadata for renamed/repacked members. Clear
                // readonly in the controlled input cleanup path below.
                const auto Attributes = Description.attributes_ & (FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_READONLY);
                if (Checksum && !SetFileAttributesW(Native(To).c_str(), Attributes ? Attributes : FILE_ATTRIBUTE_NORMAL))
                    return Error{ErrorCategory::Unavailable, "archive-input-attributes"};
                return Source->Verify(Context).get();
            }
            Result<Unit> build(const QString& Output, OperationContext Context)
            {
                const auto InputRoot = QFileInfo(Output).dir().filePath("inputs");
                if (!QDir().mkdir(InputRoot)) return Error{ErrorCategory::Unavailable, "archive-input-directory"};
                QStringList Files, Directories{InputRoot};
                const auto Clean = [&]() -> std::vector<Error> {
                    std::vector<Error> Errors;
                    for (const auto& File : Files) if (QFile::exists(File)) {
                        const auto Attributes = GetFileAttributesW(Native(File).c_str());
                        if (Attributes != INVALID_FILE_ATTRIBUTES && Attributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(Native(File).c_str(), Attributes & ~FILE_ATTRIBUTE_READONLY);
                        if (!QFile::remove(File)) Errors.push_back({ErrorCategory::Unavailable, "archive-input-cleanup", {}, {}, false, File.toStdString()}); }
                    std::sort(Directories.begin(), Directories.end(), [](const QString& A, const QString& B) { return A.size() > B.size(); });
                    Directories.removeDuplicates();
                    for (const auto& Directory : Directories) if (QDir(Directory).exists()) {
                        const auto Attributes = GetFileAttributesW(Native(Directory).c_str());
                        if (Attributes != INVALID_FILE_ATTRIBUTES && Attributes & FILE_ATTRIBUTE_READONLY)
                            SetFileAttributesW(Native(Directory).c_str(), Attributes & ~FILE_ATTRIBUTE_READONLY);
                        if (!QDir().rmdir(Directory)) Errors.push_back({ErrorCategory::Unavailable, "archive-input-directory-cleanup", {}, {}, false, Directory.toStdString()});
                    }
                    return Errors;
                };
                auto Cleanup = qScopeGuard([&] { Clean(); });
                const auto MakeParents = [&](const std::string& Path, bool Directory) -> Result<Unit> {
                    auto Parts = QString::fromStdString(Path).mid(1).split('/'); if (!Directory) Parts.removeLast();
                    auto At = InputRoot;
                    for (const auto& Part : Parts) { At += '/' + Part; if (!Directories.contains(At)) {
                        if (!QDir().mkdir(At)) return Error{ErrorCategory::Unavailable, "archive-input-parent"}; Directories.push_back(At); } }
                    return Unit{};
                };
                std::uint64_t Total = 0;
                // New members inherit archive protection. Replacements/renames
                // retain the destination member's protection via provenance.
                const bool Encrypt = std::ranges::any_of(before_, [](const auto& Pair) {
                    return Pair.second.entry_.hints_.contains("encrypted");
                });
                const bool Rebuild = Encrypt && std::ranges::any_of(before_, [](const auto& Pair) {
                    return Pair.second.entry_.hints_.contains("rebuildEncrypted");
                });
                std::set<std::string> EncryptedOrigins;
                for (const auto& [Path, Item] : before_) if (Item.entry_.hints_.contains("encrypted")) EncryptedOrigins.insert(Item.metadataOrigin_);
                if (Rebuild && draft_.empty()) return Error{ErrorCategory::Unsupported, "archive-encrypted-empty-rebuild-unsupported"};
                std::uint64_t Inputs = 0;
                for (const auto& [Path, Item] : draft_)
                    if (!Item.entry_.directory_ && (Rebuild || (Item.changed_ && !Item.reuseData_))) Inputs += Item.entry_.size_;
                const auto Kept = Rebuild ? 0 : base_ ? std::uint64_t(base_->isEmpty() ? 0 : QFileInfo(*base_).size()) : original_.size_;
                stages_->Expect({{Stage::Inputs, Inputs}, {Stage::Original, Rebuild || base_ ? 0 : original_.size_},
                    {Stage::Rewriting, Kept + Inputs}, {Stage::Verifying, Kept + Inputs}, {Stage::Saving, sends_}});
                if (Inputs) stages_->Report(Stage::Inputs, 0, Inputs);
                std::vector<std::string> Added, Removed, Origins;
                std::vector<bool> Reused;
                std::vector<std::pair<std::wstring, const EntrySnapshot*>> DirectoryMetadata;
                constexpr auto PortableAttributes = FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_READONLY;
                for (auto& [Path, Item] : draft_)
                {
                    if (Rebuild) {
                        if (Item.entry_.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) return Error{ErrorCategory::Unsupported, "archive-special-rebuild"};
                        Item.reuseData_ = false;
                        if (!Item.entry_.directory_ && !Item.content_) Item.content_ = std::make_shared<ProviderContentSource>(reader_, Item.entry_);
                        Item.changed_ = true;
                    }
                    if (!Item.changed_) continue;
                    if (!Item.entry_.directory_) {
                        const bool Protected = Rebuild || (Item.metadataOrigin_.empty() ? Encrypt : EncryptedOrigins.contains(Item.metadataOrigin_));
                        if (Protected) Item.entry_.hints_["encrypted"] = "1"; else Item.entry_.hints_.erase("encrypted");
                    }
                    if (!Item.reuseData_) { const auto Made = MakeParents(Path, Item.entry_.directory_); if (!Made.HasValue()) return Made; }
                    if (!Item.entry_.directory_ && !Item.reuseData_)
                    {
                        if (!Item.content_ || Item.entry_.size_ > limits_.maxInputBytes_ - Total) return Error{ErrorCategory::BudgetExceeded, "archive-input-budget"};
                        const auto Current = Item.content_->Describe();
                        if (Current.id_ != Item.entry_.id_ || Current.locator_ != Item.entry_.locator_ || Current.size_ != Item.entry_.size_ || Current.directory_)
                            return Error{ErrorCategory::StaleRevision, "archive-input-description-changed"};
                        Total += Item.entry_.size_;
                        ULARGE_INTEGER Free{};
                        if (!GetDiskFreeSpaceExW(Native(InputRoot).c_str(), &Free, nullptr, nullptr) || Free.QuadPart < Item.entry_.size_)
                            return Error{ErrorCategory::Unavailable, "archive-input-disk-space"};
                        const auto Name = InputRoot + QString::fromStdString(Path); Files.push_back(Name);
                        std::uint32_t Check = 0;
                        const auto Copied = copySource(Item.content_, Name, Context, &Check, [&, Before = Total - Item.entry_.size_](std::uint64_t Bytes) {
                            OperationContext::Progress Progress; Progress.bytesDone_ = Before + Bytes; Progress.bytesTotal_ = Inputs; Progress.currentItem_ = Path;
                            stages_->Report(Stage::Inputs, Progress);
                        });
                        if (!Copied.HasValue()) return Copied;
                        Item.entry_.hints_["crc"] = std::to_string(Check);
                    }
                    if (batchRename_ && !Item.reuseData_ && Item.entry_.directory_ && !Item.metadataOrigin_.empty())
                        DirectoryMetadata.emplace_back(Native(InputRoot + QString::fromStdString(Path)), &Item.entry_);
                    auto Name = Path.substr(1); if (Item.entry_.directory_) Name += "/";
                    Added.push_back(std::move(Name));
                    Origins.push_back(Rebuild ? std::string{} : Item.metadataOrigin_); Reused.push_back(Item.reuseData_);
                }
                pin_.reset();
                // Creating staged children can update their parent's timestamp.
                for (const auto& [Path, Entry] : DirectoryMetadata)
                {
                    if (const auto Failure = Context.Check({"wcx"})) return *Failure;
                    if (Entry->modifiedUtcMs_ && (!Entry->hints_.contains("isoHasTime") || Entry->hints_.at("isoHasTime") == "1"))
                    {
                        const auto Ticks = (static_cast<std::uint64_t>(Entry->modifiedUtcMs_) + 11644473600000ULL) * 10000;
                        const FILETIME Time{DWORD(Ticks), DWORD(Ticks >> 32)};
                        const auto Handle = CreateFileW(Path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                        if (Handle == INVALID_HANDLE_VALUE) return Error{ErrorCategory::Unavailable, "archive-input-metadata"};
                        const auto Saved = SetFileTime(Handle, nullptr, nullptr, &Time); CloseHandle(Handle);
                        if (!Saved) return Error{ErrorCategory::Unavailable, "archive-input-metadata"};
                    }
                    const auto Attributes = Entry->attributes_ & PortableAttributes;
                    if (!SetFileAttributesW(Path.c_str(), Attributes ? Attributes : FILE_ATTRIBUTE_NORMAL))
                        return Error{ErrorCategory::Unavailable, "archive-input-attributes"};
                }
                for (const auto& [Path, Item] : before_)
                    if (!draft_.contains(Path) || draft_.at(Path).changed_
                        || draft_.at(Path).entry_.id_ != Item.entry_.id_)
                    {
                        // Navigation synthesizes missing parent directories;
                        // they are not records accepted by DeleteFilesW.
                        if (Item.entry_.directory_ && Item.entry_.hints_.empty()) continue;
                        const auto Raw = Item.entry_.hints_.find("wcxName");
                        Removed.push_back(Raw == Item.entry_.hints_.end() ? Path.substr(1) : Raw->second);
                    }
                // TotalSQX's deletion callback cannot supply passwords for solid
                // encrypted data. Build a fresh candidate from bounded staging
                // instead; no deletion/recompression is attempted on the source.
                if (Rebuild) {
                    Removed.clear();
                    if (!QFile::remove(Output)) return Error{ErrorCategory::Unavailable, "archive-staging-placeholder-remove"};
                } else {
                    if (base_) {
                        if (!QFile::remove(Output) || (!base_->isEmpty() && !QFile::rename(*base_, Output))) return Invalid("archive-staging-rename");
                    } else {
                        stages_->Report(Stage::Original, 0, original_.size_);
                        const auto Copied = copySource(std::make_shared<ProviderContentSource>(native_, original_), Output, Context, nullptr,
                            [&](std::uint64_t Bytes) { stages_->Report(Stage::Original, Bytes, original_.size_); });
                        if (!Copied.HasValue()) return Copied;
                    }
                }
                if (std::ranges::all_of(Origins, [](const auto& Name) { return Name.empty(); })) Origins.clear();
                if (std::ranges::none_of(Reused, [](bool Flag) { return Flag; })) Reused.clear();
                stages_->Report(Stage::Rewriting, OperationContext::Progress{});
                auto Updated = backend_->Update({Output.toStdString(), InputRoot.toStdString(), std::move(Added), std::move(Removed), limits_.maxArchiveBytes_, Encrypt, {}, std::move(Origins), std::move(Reused)}, during(Stage::Rewriting, Context));
                if (!Updated.HasValue()) return Updated;
                stages_->Report(Stage::Verifying, OperationContext::Progress{});
                const auto VerifyContext = during(Stage::Verifying, Context);
                auto Cursor = backend_->Enumerate(Output.toStdString(), true, VerifyContext); if (!Cursor.HasValue()) return Cursor.Failure();
                std::set<std::string> Seen;
                std::vector<std::pair<hc::plugins::ArchiveHeader, std::string>> VerifyBytes;
                for (;;)
                {
                    auto Page = Cursor.Value()->Next(Context.maxPageItems_, VerifyContext); if (!Page.HasValue()) return Page.Failure();
                    if (Page.Value().entries_.empty() && !Page.Value().end_) return Invalid("archive-cursor-no-progress");
                    for (const auto& Header : Page.Value().entries_)
                    {
                        auto Name = QString::fromStdString(Header.name_); Name.replace('\\', '/'); if (Name.endsWith('/')) Name.chop(1);
                        const auto Path = "/" + Name.toStdString();
                        if (!draft_.contains(Path) || !Seen.insert(Path).second) return Invalid("archive-output-entry-mismatch");
                        const auto& Expected = draft_.at(Path).entry_;
                        const bool KnownCrc = Expected.hints_.contains("crc")
                            && ((draft_.at(Path).changed_ && !draft_.at(Path).reuseData_) || Expected.hints_.at("crc") != "0");
                        if ((Expected.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) != (Header.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT)) return Invalid("archive-output-special-kind-changed");
                        if (Expected.hints_.contains("encrypted") && !Header.encrypted_) return Invalid("archive-output-encryption-lost");
                        if (batchRename_ && draft_.at(Path).changed_ && Expected.hints_.contains("isoAttributeMask"))
                        {
                            const auto Mask = static_cast<std::uint32_t>(std::stoul(Expected.hints_.at("isoAttributeMask"))) & PortableAttributes;
                            if ((Header.attributeMask_.value_or(0) & Mask) != Mask
                                || (Header.attributes_ & Mask) != (Expected.attributes_ & Mask)
                                || (Expected.hints_.at("isoHasTime") == "1"
                                    && (!Header.hasModified_ || Expected.modifiedUtcMs_ != Header.modifiedUtcMs_)))
                                return Error{ErrorCategory::Unsupported, "archive-output-iso-metadata-not-preserved"};
                        }
                        const auto Packed = Header.packedSize_ ? Header.packedSize_ : std::uint64_t(QFileInfo(Output).size());
                        if (Context.workload_.IsAutomatic() && !Expected.directory_ && Expected.size_ && (!Packed || (Expected.size_ - 1) / Packed >= Context.workload_.automaticExpansionRatio_))
                            return Error{ErrorCategory::BudgetExceeded, "archive-expansion-budget"};
                        if (Expected.directory_ != Header.directory_ || (!Expected.directory_ && (Expected.size_ != Header.size_
                            || (Header.crc_ && KnownCrc && Expected.hints_.at("crc") != std::to_string(Header.crc_)))))
                            return Invalid("archive-output-content-mismatch");
                        // ISO and other WCX formats may have no on-disc CRC.
                        // Zero cannot prove a payload match: validate actual
                        // extracted bytes against the staged input checksum.
                        if (!Expected.directory_ && !(Expected.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) && !Header.crc_ && KnownCrc)
                            VerifyBytes.emplace_back(Header, Expected.hints_.at("crc"));
                    }
                    if (Page.Value().end_) break;
                }
                // Release the listing before another operation on a serialized
                // WCX module. Keep extraction inside the private staging tree.
                Cursor.Value().reset();
                for (const auto& [Header, ExpectedCrc] : VerifyBytes)
                {
                    const auto VerifyPath = QFileInfo(Output).dir().filePath("verify-member");
                    Files.push_back(VerifyPath);
                    auto Extracted = backend_->Extract(Output.toStdString(), Header, VerifyPath.toStdString(), Context);
                    if (!Extracted.HasValue()) return Extracted.Failure();
                    QFile File(VerifyPath);
                    if (!File.open(QIODevice::ReadOnly) || uint64_t(File.size()) != Header.size_) return Invalid("archive-output-content-mismatch");
                    uint32_t Check = 0xffffffff;
                    while (!File.atEnd()) {
                        if (auto Error = Context.CheckOrWait({"wcx"})) return *Error;
                        const auto Bytes = File.read(1024 * 1024);
                        if (Bytes.isEmpty()) return Invalid("archive-output-verify-read");
                        Check = Crc(Check, Bytes);
                    }
                    if (ExpectedCrc != std::to_string(Check ^ 0xffffffff)) return Invalid("archive-output-content-mismatch");
                    File.close();
                    const auto Attributes = GetFileAttributesW(Native(VerifyPath).c_str());
                    if (Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_READONLY))
                        SetFileAttributesW(Native(VerifyPath).c_str(), Attributes & ~FILE_ATTRIBUTE_READONLY);
                    if (!QFile::remove(VerifyPath)) return Invalid("archive-output-verify-cleanup");
                }
                for (const auto& [Path, Item] : draft_)
                    if (!Seen.contains(Path))
                    {
                        const auto Prefix = Path + "/";
                        const auto Child = Seen.lower_bound(Prefix);
                        const bool ImplicitDirectory = Item.entry_.directory_ && Child != Seen.end() && Child->starts_with(Prefix);
                        if (!ImplicitDirectory) return Invalid("archive-output-missing-entry");
                    }
                const auto Errors = Clean(); Cleanup.dismiss();
                if (!Errors.empty()) return Errors.front();
                return Unit{};
            }
            Result<Unit> preparePlan(const std::vector<ArchiveChange>& Changes, OperationContext& Context)
            {
                if (const auto Failure = Context.Check({"wcx"})) return *Failure;
                if (!Context.maxReadBytes_ || !Context.maxPageItems_) return Invalid("archive-zero-io-budget");
                Context.maxEnumerationEntries_ = std::min(Context.maxEnumerationEntries_, limits_.maxEntries_);
                draft_.clear(); before_.clear();
                // Without the pin every folder of the listing, and every member
                // read from it, opens the archive again to check its revision.
                if (auto* Archive = dynamic_cast<IArchiveDiscovery*>(reader_.get()))
                    if (auto Pin = Archive->PinForDiscovery(Context); Pin.HasValue()) pin_ = std::move(Pin.Value());
                auto Initial = snapshot(Context); if (!Initial.HasValue()) return Initial.Failure();
                return plan(Changes, Context);
            }
            Result<std::shared_ptr<IMaterializedFileLease>> prepareCandidate(std::vector<ArchiveChange> Changes, OperationContext Context)
            {
                const auto Unpin = qScopeGuard([&] { pin_.reset(); });
                auto Planned = preparePlan(Changes, Context); if (!Planned.HasValue()) return Planned.Failure();
                auto Store = MakeNativeContentStore(temporary_); if (!Store.HasValue()) return Store.Failure();
                auto Output = original_; Output.size_ = limits_.maxArchiveBytes_;
                // build() independently bounds and integrity-tests expansion.
                return Store.Value()->Produce(Output, {}, Output.size_, Context, [&](const std::string& Path, OperationContext Context) {
                    return build(QString::fromStdString(Path), Context);
                }, ProducedSize::Growing);
            }
            bool stageLocally(const std::vector<ArchiveChange>& Changes) const
            {
                // Building beside an archive on a mapped share sends every rewrite
                // and verification over the network. Use the local staging folder
                // like a UNC path does, unless its volume is too small.
                if (!native::ServerLocation(original_.locator_)) return false;
                auto Needed = original_.size_;
                for (const auto& Change : Changes) if (Change.content_) {
                    // An input exists twice: as staged input and in the candidate.
                    const auto Size = Change.content_->Describe().size_;
                    if (Size > (UINT64_MAX - Needed) / 2) return false;
                    Needed += Size * 2;
                }
                ULARGE_INTEGER Free{};
                const auto Folder = Native(temporary_.empty() ? QDir::tempPath() : QString::fromStdString(temporary_));
                return GetDiskFreeSpaceExW(Folder.c_str(), &Free, nullptr, nullptr) && Free.QuadPart > Needed;
            }
            // Changes a ZIP on a file server without downloading the members which
            // stay. False: use the ordinary path. Nothing was written then.
            Result<bool> editOnServer(const std::vector<ArchiveChange>& Changes, OperationContext Context)
            {
                using hc::plugins::RemoteZipMember;
                // Installers can align members with padding in local headers only.
                static const QStringList Excluded{"zipx", "7z", "apk", "apks", "apkm", "xapk", "aab", "aar"};
                if (root_.nesting_.size() != 1 || !writer_ || !Context.serverSideCopy_ || Context.writeCheckpoint_ || Context.workload_.IsAutomatic()
                    || original_.size_ < 1024 * 1024 || !backend_->SupportsZipxVolumeUpdate() || !native::ServerLocation(original_.locator_)
                    || Excluded.contains(QFileInfo(QString::fromStdString(original_.name_)).suffix().toLower())) return false;
                auto ReadContext = Context; ReadContext.denyConcurrentMutation_ = true;
                auto Source = native_->OpenRead(original_.id_, ReadContext).get(); if (!Source.HasValue()) return Source.Failure();
                auto Key = Source.Value()->RequestServerCopyKey(original_.locator_, Context); if (!Key) return false;
                const auto Planned = preparePlan(Changes, Context); if (!Planned.HasValue()) return Planned.Failure();

                std::vector<RemoteZipMember> Members; std::size_t Listed = 0;
                std::map<std::string, std::string> Paths; // archive name -> path
                const auto Ordinal = [](const EntrySnapshot& Entry) { return std::size_t(std::stoul(Entry.hints_.at("ordinal"))); };
                for (const auto& [Path, Item] : before_) {
                    const auto& Entry = Item.entry_;
                    if (Entry.hints_.empty()) continue; // a folder without a record of its own
                    if (!Entry.hints_.contains("ordinal") || !Entry.hints_.contains("crc") || Entry.hints_.contains("encrypted") || Entry.hints_.contains("virtualArchiveRoot")) return false;
                    const auto Index = Ordinal(Entry); if (Index >= before_.size()) return false;
                    if (Members.size() <= Index) Members.resize(Index + 1);
                    Members[Index] = {Path.substr(1), {}, Entry.size_, std::uint32_t(std::stoul(Entry.hints_.at("crc"))), Entry.directory_};
                    Paths.emplace(Item.metadataOrigin_, Path); ++Listed;
                }
                // A record which the listing left out must not disappear unnoticed.
                if (Listed != Members.size()) return false;
                std::map<std::string, DraftEntry> Added, Origins;
                for (const auto& [Path, Item] : draft_) {
                    if (Item.changed_ && !Item.renamed_) {
                        Added.emplace(Path, Item);
                        if (Item.metadataOrigin_.empty()) continue;
                        const auto& From = Paths.at(Item.metadataOrigin_); const auto& Origin = before_.at(From);
                        Members[Ordinal(Origin.entry_)].origin_ = true; Origins.emplace(From, Origin);
                    } else if (!Item.entry_.hints_.empty()) {
                        auto& Member = Members[Ordinal(Item.entry_)];
                        // A relative link must stay in its folder. The ordinary path reports it.
                        if (Item.renamed_ && Item.entry_.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT && Parent(Path) != Parent("/" + Member.name_)) return false;
                        Member.change_ = Item.renamed_ ? RemoteZipMember::Change::Rename : RemoteZipMember::Change::Keep; Member.target_ = Path.substr(1);
                    }
                }
                auto Edit = hc::plugins::OpenRemoteZip(std::move(Source.Value()), original_.size_, std::move(Key), std::move(Members), Context);
                if (!Edit.HasValue()) return Edit.Failure(); if (!Edit.Value()) return false;

                // New members are compressed and verified like in the ordinary path,
                // but in an archive which holds nothing else.
                const auto Unsupported = [](const Error& Failure) -> Result<bool> { if (Failure.category_ == ErrorCategory::Unsupported) return false; return Failure; };
                std::optional<native::TemporaryDirectory> Folder; QString Candidate;
                if (!Added.empty()) {
                    Folder.emplace(temporary_.empty() ? QDir::tempPath() : QString::fromStdString(temporary_), ".hc-archive-edit-"); if (!Folder->IsValid()) return false;
                    const auto Reset = qScopeGuard([&] { base_.reset(); }); base_ = QString{};
                    if (!Origins.empty()) {
                        base_ = Folder->FilePath("origins.zip");
                        auto Written = Edit.Value()->WriteOrigins(*base_, Context); if (!Written.HasValue()) return Unsupported(Written.Failure());
                    }
                    sends_ = original_.size_;
                    Candidate = Folder->FilePath("added.zip"); QFile Placeholder(Candidate);
                    if (!Placeholder.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Invalid("archive-staging-placeholder");
                    Placeholder.close(); draft_ = std::move(Added); before_ = std::move(Origins);
                    auto Built = build(Candidate, Context); if (!Built.HasValue()) return Unsupported(Built.Failure());
                }
                pin_.reset();
                const auto Last = Candidate.isEmpty() ? Stage::Rewriting : Stage::Saving;
                if (Candidate.isEmpty()) stages_->Expect({{Last, original_.size_}});
                stages_->Report(Last, 0, original_.size_);
                auto Written = Edit.Value()->Assemble(Candidate, *writer_, original_.locator_, {true, original_.id_.revision_}, limits_.maxArchiveBytes_, during(Last, Context));
                if (!Written.HasValue()) return Unsupported(Written.Failure()); if (!Written.Value()) return false;
                output_ = std::move(Written.Value());
                auto Described = output_->SetMetadata({{}, original_.attributes_}, Context); if (!Described.HasValue()) return Described.Failure();
                return true;
            }
            Result<Unit> prepare(std::vector<ArchiveChange> Changes, OperationContext Context)
            {
                // The containers around this one are rewritten afterwards.
                const auto Levels = double(root_.nesting_.size());
                const auto Outer = PartOf(Context, 1 / Levels, 1);
                Context = track(Levels > 1 ? PartOf(Context, 0, 1 / Levels) : Context);
                const auto Unpin = qScopeGuard([&] { pin_.reset(); });
                const auto Target = QString::fromStdString(original_.locator_.root_);
                if (root_.nesting_.size() == 1 && backend_->SupportsZipxVolumeUpdate() && Target.endsWith(".zipx", Qt::CaseInsensitive)) {
                    // The volumes, the joined file and the edited candidate.
                    const auto Stage = hc::plugins::MakeZipxWorkFolder(Target, ".hc-zipx-edit-", 4 * hc::plugins::ZipxSetBytes(Target));
                    const auto& Folder = *Stage;
                    if (!Folder.IsValid()) return Invalid("zipx-staging-directory");
                    single_ = Folder.FilePath("single.zipx");
                    auto Snapshot = hc::plugins::StageZipxSet(Target, single_, limits_.maxArchiveBytes_, Context);
                    if (!Snapshot.HasValue()) return Snapshot.Failure();
                    const auto Selected = QFileInfo(QString::fromStdString(root_.root_)).absoluteFilePath();
                    if (!Snapshot.Value().names_.contains(Selected, Qt::CaseInsensitive)
                        && QFileInfo(Target).absoluteFilePath().compare(Selected, Qt::CaseInsensitive) != 0)
                        return Invalid("zipx-volume-not-in-set");
                    if (Snapshot.Value().capacity_) {
                        zipx_ = std::move(Snapshot.Value());
                        auto Planned = preparePlan(Changes, Context);
                        if (!Planned.HasValue()) return Planned;
                        const auto Candidate = Folder.FilePath("candidate.zipx");
                        QFile Placeholder(Candidate);
                        if (!Placeholder.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Invalid("zipx-staging-placeholder");
                        Placeholder.close(); base_ = single_;
                        auto Built = build(Candidate, Context);
                        if (!Built.HasValue()) return Built;
                        const auto Capacity = zipx_.capacity_;
                        auto Written = hc::plugins::PrepareZipxSet(Candidate, original_.locator_, {true, original_.id_.revision_},
                            Capacity, Context, std::move(zipx_));
                        if (!Written.HasValue()) return Written.Failure();
                        output_ = std::move(Written.Value());
                        return Unit{};
                    }
                }
                const auto Edited = editOnServer(Changes, Context);
                if (!Edited.HasValue()) return Edited.Failure(); if (Edited.Value()) return Unit{};
                sends_ = 0;
                if (root_.nesting_.size() == 1 && original_.locator_.kind_ == LocatorKind::Local && writer_
                    && !Context.workload_.IsAutomatic() && writer_->CanProduceContent(Context) && !stageLocally(Changes)) {
                    const auto Parent = QFileInfo(QString::fromStdString(original_.locator_.root_)).absolutePath();
                    auto Directory = std::make_shared<native::TemporaryDirectory>(Parent, ".hc-archive-edit-");
                    if (Directory->IsValid()) {
                        const auto Planned = preparePlan(Changes, Context); if (!Planned.HasValue()) return Planned;
                        const auto Path = Directory->FilePath("candidate." + QFileInfo(QString::fromStdString(original_.name_)).suffix());
                        QFile Placeholder(Path);
                        if (!Placeholder.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Invalid("archive-staging-placeholder");
                        Placeholder.close();
                        auto Built = build(Path, Context); if (!Built.HasValue()) return Built;
                        const auto Size = QFileInfo(Path).size();
                        if (Size < 0 || uint64_t(Size) > limits_.maxArchiveBytes_) return Error{ErrorCategory::BudgetExceeded, "archive-output-budget"};
                        auto WriteContext = Context; WriteContext.expectedWriteBytes_ = uint64_t(Size); WriteContext.producingContent_ = true;
                        auto Written = writer_->BeginWrite(original_.locator_, {true, original_.id_.revision_}, WriteContext);
                        if (!Written.HasValue()) return Written.Failure();
                        output_ = std::move(Written.Value());
                        auto Adopted = output_->AdoptContent({Path.toStdString(), Directory}, WriteContext); if (!Adopted.HasValue()) return Adopted;
                        auto Fresh = native_->Stat(original_.id_, Context).get(); if (!Fresh.HasValue()) return Fresh.Failure();
                        return output_->SetMetadata({{}, original_.attributes_}, Context);
                    }
                }
                sends_ = root_.nesting_.size() == 1 ? original_.size_ : 0;
                auto Lease = prepareCandidate(std::move(Changes), Context);
                if (!Lease.HasValue()) return Lease.Failure();
                if (root_.nesting_.size() > 1)
                {
                    // Prepare outward, but publish only at the native root. No
                    // intermediate archive is committed to its original parent.
                    auto Container = ResolveWcxContainer(native_, Context); if (!Container.HasValue()) return Container.Failure();
                    auto ParentRoot = original_.locator_; ParentRoot.nesting_.back().entry_ = "/";
                    auto Session = BeginWcxMutation({}, ParentRoot, native_, temporary_, limits_, Context, writer_, Container.Value().backend_);
                    if (!Session.HasValue()) return Session.Failure(); parent_ = std::move(Session.Value());
                    auto LocalReader = MakeNativeReadProvider(LocatorKind::Local);
                    auto Local = LocalReader->Resolve({LocatorKind::Local, Lease.Value()->LocalPath()}, Context).get(); if (!Local.HasValue()) return Local.Failure();
                    ArchiveChange Change; Change.kind_ = ArchiveChangeKind::Put; Change.path_ = original_.locator_.nesting_.back().entry_;
                    Change.content_ = std::make_shared<ProviderContentSource>(LocalReader, Local.Value()); Change.destination_ = {true, original_.id_.revision_};
                    auto Prepared = parent_->Prepare({std::move(Change)}, Outer); if (!Prepared.HasValue()) return Prepared;
                    const auto Fresh = native_->Stat(original_.id_, Context).get(); return Fresh.HasValue() ? Result<Unit>(Unit{}) : Result<Unit>(Fresh.Failure());
                }
                auto WriteContext = Context; WriteContext.expectedWriteBytes_ = uint64_t(QFileInfo(QString::fromStdString(Lease.Value()->LocalPath())).size());
                auto Written = writer_->BeginWrite(original_.locator_, {true, original_.id_.revision_}, WriteContext); if (!Written.HasValue()) return Written.Failure();
                output_ = std::move(Written.Value());
                QFile File(QString::fromStdString(Lease.Value()->LocalPath())); if (!File.open(QIODevice::ReadOnly)) return Error{ErrorCategory::Unavailable, "archive-prepared-open"};
                const auto Size = std::uint64_t(File.size()); std::uint64_t Sent = 0;
                stages_->Report(Stage::Saving, 0, Size);
                while (!File.atEnd())
                {
                    if (const auto Failure = Context.CheckOrWait({"wcx"})) return *Failure;
                    const auto Bytes = File.read(std::min(Context.maxReadBytes_, std::size_t{1024 * 1024}));
                    if (Bytes.isEmpty()) return Error{ErrorCategory::Unavailable, "archive-prepared-read"};
                    const auto Appended = output_->Append({reinterpret_cast<const std::byte*>(Bytes.data()), static_cast<std::size_t>(Bytes.size())}, Context);
                    if (!Appended.HasValue()) return Appended;
                    Sent += std::uint64_t(Bytes.size()); stages_->Report(Stage::Saving, Sent, Size);
                }
                File.close(); Lease.Value().reset();
                const auto Fresh = native_->Stat(original_.id_, Context).get(); if (!Fresh.HasValue()) return Fresh.Failure();
                return output_->SetMetadata({{}, original_.attributes_}, Context);
            }
            std::string plugin_;
            Locator root_;
            std::shared_ptr<IStorageProvider> reader_;
            std::string temporary_;
            ArchiveMutationLimits limits_;
            EntrySnapshot original_;
            std::shared_ptr<IStorageProvider> native_;
            std::shared_ptr<IWritableStorage> writer_;
            std::shared_ptr<hc::plugins::IArchiveBackend> backend_;
            hc::plugins::ZipxSnapshot zipx_;
            QString single_;
            // build() starts from this archive, or from none, instead of the original.
            std::optional<QString> base_;
            std::shared_ptr<StageProgress> stages_ = std::make_shared<StageProgress>(nullptr);
            // Bytes which go to the archive's own folder after build().
            std::uint64_t sends_ = 0;
            std::shared_ptr<IReadStream> pin_;
            std::unique_ptr<IWriteSession> output_;
            std::unique_ptr<IArchiveMutationSession> parent_;
            std::map<std::string, DraftEntry> draft_, before_;
            State state_ = State::New;
            bool batchRename_ = false;
        };
    }
    Result<std::unique_ptr<IArchiveMutationSession>> BeginWcxMutation(std::string PluginPath, Locator Root,
        std::shared_ptr<IStorageProvider> Reader, std::string TemporaryBase, ArchiveMutationLimits Limits,
        OperationContext Context, std::shared_ptr<IWritableStorage> DestinationWriter, std::shared_ptr<hc::plugins::IArchiveBackend> Backend)
    {
        // Native ISO reads can feed the existing top-level WCX rewrite path.
        // Nested containers still require the WCX container resolver until P5.
        if (!Reader || (Reader->Id().value_ != "wcx" && !(Reader->Id().value_ == "iso" && Root.nesting_.size() == 1))
            || Root.kind_ != LocatorKind::Archive || Root.nesting_.empty() || Root.nesting_.size() > 8
            || !std::ranges::all_of(Root.nesting_, [](const ContainerHop& Hop) { return Hop.provider_ == "wcx"; })
            || Root.nesting_.back().entry_ != "/" || !Limits.maxEntries_
            || !Limits.maxDepth_ || Limits.maxDepth_ > 32 || !Limits.maxInputBytes_
            || !Limits.maxArchiveBytes_)
            return Invalid("invalid-archive-mutation-request");
        const auto Kind = Root.root_.starts_with("\\\\") || Root.root_.starts_with("//") ? LocatorKind::Smb : LocatorKind::Local;
        auto NativeReader = MakeNativeReadProvider(Kind);
        Result<EntrySnapshot> Original = Error{ErrorCategory::Internal, "archive-container-required"};
        if (Root.nesting_.size() > 1) {
            auto Container = ResolveWcxContainer(Reader, Context); if (!Container.HasValue()) return Container.Failure();
            if (!SameArchiveContainer(Root, Container.Value().root_)) return Invalid("archive-container-mismatch");
            NativeReader = Container.Value().reader_; Original = Container.Value().entry_;
            Backend = Container.Value().backend_;
        }
        else {
            auto NativePath = Root.root_;
            if (Backend && Backend->SupportsZipxVolumeUpdate()) {
                const QFileInfo Input(QString::fromStdString(Root.root_));
                const auto Volume = hc::plugins::ParseArchiveVolumeName(Input.fileName());
                if (Volume.kind_ == hc::plugins::ArchiveVolumeKind::Zipx)
                    NativePath = Input.dir().filePath(Volume.firstName_).toStdString();
            }
            Original = NativeReader->Resolve({Kind, NativePath}, Context).get();
        }
        if (!Original.HasValue()) return Original.Failure();
        if (Original.Value().directory_ || Original.Value().attributes_ & FILE_ATTRIBUTE_REPARSE_POINT || !Original.Value().id_.revision_)
            return Invalid("archive-native-file-required");
        if (Original.Value().size_ > Limits.maxArchiveBytes_) return Error{ErrorCategory::BudgetExceeded, "archive-original-size-budget"};
        if (!DestinationWriter && Root.nesting_.size() == 1) DestinationWriter = MakeNativeWritableStorage(Kind, NativeReader);
        if (TemporaryBase.empty()) TemporaryBase = QDir::tempPath().toStdString();
        return std::unique_ptr<IArchiveMutationSession>(new Session(std::move(PluginPath), std::move(Root), std::move(Reader),
            std::move(TemporaryBase), Limits, std::move(Original.Value()), std::move(NativeReader), std::move(DestinationWriter), std::move(Backend)));
    }
}
