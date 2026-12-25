#include "hostedDataProviders.hpp"
#include "pipeChannel.hpp"
#include <QFile>
#include <QDateTime>
#include "commonLibs/Qt/sha256.hpp"
#include <QLocale>
#include <QScopeGuard>
#include "UniqueLibs/nativeStorageRevision.hpp"
#include <QFileInfo>
#include <QTemporaryDir>
#include <QDir>
#include <QJsonArray>
#include <QSet>
#include <cstring>
#include <cmath>

namespace hc::plugins
{
    using namespace storage;
    namespace
    {
        Error Invalid(const char* Code) { return {ErrorCategory::InvalidRequest, Code, {"hosted-data"}}; }
        Error Unsupported(const char* Code) { return {ErrorCategory::Unsupported, Code, {"hosted-data"}}; }
        QString S(const std::string& Text) { return QString::fromStdString(Text); }
        std::string Root(ProviderId Id, const std::string& Scheme = "wfx") { return Scheme + ":" + Id.value_ + ":"; }
        Result<QString> Remote(const Locator& At, ProviderId Id, const std::string& Scheme = "wfx")
        {
            const auto Prefix = Root(Id, Scheme);
            if (At.kind_ != LocatorKind::Plugin || !At.nesting_.empty() || !At.root_.starts_with(Prefix)) return Invalid("hosted-storage-locator");
            const auto Name = S(At.root_.substr(Prefix.size()));
            if (!Name.startsWith('\\') || Name.startsWith("\\\\") || Name.size() > 1023 || Name.contains(QChar::Null) || Name.contains('/')) return Invalid("hosted-storage-path");
            for (const auto& Part : Name.split('\\')) if (Part == "." || Part == "..") return Invalid("hosted-storage-path-traversal");
            return Name;
        }
        Result<EntrySnapshot> DecodeEntry(QJsonObject Object, Locator Parent, ProviderId Id)
        {
            const auto Name = Object["name"].toString();
            if (Name.isEmpty() || Name == "." || Name == ".." || Name.contains('\\') || Name.contains('/') || Name.contains(QChar::Null)) return Invalid("hosted-storage-entry-name");
            EntrySnapshot Entry; Entry.name_ = Name.toStdString(); Entry.locator_ = Parent;
            if (!Entry.locator_.root_.ends_with('\\')) Entry.locator_.root_ += '\\'; Entry.locator_.root_ += Entry.name_;
            Entry.id_ = {Id, Entry.locator_.root_, IdentityScope::NavigationSession};
            bool Parsed = false; Entry.size_ = Object["size"].toString().toULongLong(&Parsed); if (!Parsed) return Invalid("hosted-storage-entry-size");
            const auto Modified = Object["modified"].toString().toULongLong(&Parsed); if (!Parsed) return Invalid("hosted-storage-entry-time");
            const auto Created = Object["created"].toString().toULongLong(&Parsed); if (!Parsed) return Invalid("hosted-storage-entry-time");
            Entry.attributes_ = std::uint32_t(Object["attributes"].toInteger()); Entry.directory_ = (Entry.attributes_ & 16) != 0;
            if (Modified == 0xfffffffffffffffeULL) Entry.hints_["wfxHasTime"] = "0";
            else Entry.modifiedUtcMs_ = std::int64_t(Modified / 10000) - 11644473600000LL;
            if (Object.contains("unixMode")) {
                auto Mode = Object["unixMode"].toInteger(-1);
                if (Mode < 0 || Mode > UINT32_MAX) return Invalid("hosted-storage-unix-mode");
                Entry.hints_["unixMode"] = std::to_string(Mode);
            }
            Entry.createdUtcMs_ = std::int64_t(Created / 10000) - 11644473600000LL;
            Entry.id_.revision_ = ResourceRevision{std::to_string(Modified) + ":" + std::to_string(Entry.size_) + ":" + std::to_string(Entry.attributes_)};
            if (Object.contains("columns")) {
                if (!Object["columns"].isObject() || Object["columns"].toObject().size() > 64) return Invalid("hosted-storage-column-envelope");
                const auto Columns = Object["columns"].toObject();
                for (auto It = Columns.begin(); It != Columns.end(); ++It) {
                    bool Valid = false; const auto Key = It.key().toInt(&Valid);
                    if (!Valid || Key < 1 || !It.value().isString() || It.value().toString().size() > 4096) return Invalid("hosted-storage-column-value");
                    Entry.hints_["dopus.column." + It.key().toStdString()] = It.value().toString().toStdString();
                }
            }
            return Entry;
        }
        class Cursor final : public IEntryCursor
        {
        public:
            Cursor(std::shared_ptr<PluginProcess> Process, ProviderId Id, Locator At, int Handle, std::size_t Budget)
                : process_(std::move(Process)), id_(std::move(Id)), at_(std::move(At)), handle_(Handle), budget_(Budget) {}
            ~Cursor() override { if (handle_) process_->DataCall(WireKind::StorageEnumerate, {{"action", "close"}, {"cursor", handle_}}); }
            Task<EntryPage> Next(std::size_t MaxItems, OperationContext Context) override
            {
                if (const auto Stop = Context.Check(id_)) return Ready<EntryPage>(*Stop);
                if (!MaxItems || !Context.maxPageItems_) return Ready<EntryPage>(Invalid("hosted-storage-page-size"));
                EntryPage Page; Page.end_ = !handle_ || end_; if (Page.end_) return Ready<EntryPage>(std::move(Page));
                auto Reply = process_->DataCall(WireKind::StorageEnumerate, {{"action", "next"}, {"cursor", handle_},
                    {"count", int(std::min({MaxItems, Context.maxPageItems_, std::size_t(256)}))}}, Context);
                if (!Reply.HasValue()) return Ready<EntryPage>(Reply.Failure());
                if (!Reply.Value()["entries"].isArray() || !Reply.Value()["end"].isBool()) return Ready<EntryPage>(Invalid("hosted-storage-page-envelope"));
                for (const auto& Item : Reply.Value()["entries"].toArray())
                {
                    if (++seen_ > std::min(budget_, Context.EnumerationLimit())) return Ready<EntryPage>(Error{ErrorCategory::BudgetExceeded, "hosted-storage-enumeration-budget", id_});
                    auto Entry = DecodeEntry(Item.toObject(), at_, id_); if (!Entry.HasValue()) return Ready<EntryPage>(Entry.Failure());
                    Page.entries_.push_back(std::move(Entry.Value()));
                }
                Page.end_ = end_ = Reply.Value()["end"].toBool(); return Ready<EntryPage>(std::move(Page));
            }
        private:
            std::shared_ptr<PluginProcess> process_;
            ProviderId id_; Locator at_; int handle_;
            std::size_t budget_, seen_ = 0;
            bool end_ = false;
        };
        class LeaseStream final : public IReadStream
        {
        public:
            explicit LeaseStream(std::shared_ptr<IMaterializedFileLease> Lease) : lease_(std::move(Lease)) {}
            bool CanSeek() const override { return true; }
            ReadAccess Access() const override { return ReadAccess::Materialized; }
            Task<ReadChunk> Read(std::size_t MaxBytes, OperationContext Context) override
            {
                if (const auto Stop = Context.Check(lease_->Describe().id_.providerId_)) return Ready<ReadChunk>(*Stop);
                const auto Count = std::min({MaxBytes, Context.maxReadBytes_, std::size_t(1024 * 1024)});
                if (!Count) return Ready<ReadChunk>(Invalid("hosted-storage-read-size"));
                QFile File(S(lease_->LocalPath()));
                if (!File.open(QIODevice::ReadOnly) || !File.seek(qint64(offset_))) return Ready<ReadChunk>(Error{ErrorCategory::Unavailable, "hosted-storage-lease-read"});
                const auto Bytes = File.read(qint64(Count)); if (File.error() != QFileDevice::NoError) return Ready<ReadChunk>(Error{ErrorCategory::Unavailable, "hosted-storage-lease-read"});
                ReadChunk Chunk; Chunk.bytes_.resize(Bytes.size()); std::memcpy(Chunk.bytes_.data(), Bytes.constData(), Bytes.size());
                offset_ += Bytes.size(); Chunk.eof_ = offset_ >= lease_->Describe().size_; return Ready<ReadChunk>(std::move(Chunk));
            }
            Task<Unit> Seek(std::uint64_t Offset, OperationContext Context) override
            {
                if (const auto Stop = Context.Check(lease_->Describe().id_.providerId_)) return Ready<Unit>(*Stop);
                if (Offset > lease_->Describe().size_) return Ready<Unit>(Invalid("hosted-storage-seek")); offset_ = Offset; return Ready<Unit>(Unit{});
            }
        private:
            std::shared_ptr<IMaterializedFileLease> lease_;
            std::uint64_t offset_ = 0;
        };
        enum class StorageFeature { Copy, ReadFile, WriteFile, CreateDirectory, DeleteFile, RemoveDirectory, Rename, Attributes, Modified };
        class RemoteStream final : public IReadStream
        {
        public:
            RemoteStream(std::shared_ptr<PluginProcess> Process, QString Token, std::uint64_t Size, std::function<Result<Unit>(OperationContext)> Verify)
                : process_(std::move(Process)), token_(std::move(Token)), size_(Size), verify_(std::move(Verify)) {}
            ~RemoteStream() override {
                OperationContext Context; Context.deadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
                process_->SessionCall(WireKind::StreamClose, {{"stream", token_}}, Context);
            }
            bool CanSeek() const override { return false; }
            ReadAccess Access() const override { return ReadAccess::Sequential; }
            Task<Unit> Seek(std::uint64_t, OperationContext) override { return Ready<Unit>(Unsupported("hosted-stream-seek-unavailable")); }
            Task<ReadChunk> Read(std::size_t Count, OperationContext Context) override
            {
                if (failed_) return Ready<ReadChunk>(*failed_);
                auto Chunk = process_->ReadStream(token_, Count, Context);
                if (!Chunk.HasValue()) { failed_ = Chunk.Failure(); return Ready<ReadChunk>(*failed_); }
                if (Chunk.Value().bytes_.size() > size_ - offset_ || (Chunk.Value().eof_ && offset_ + Chunk.Value().bytes_.size() != size_))
                { failed_ = Error{ErrorCategory::StaleRevision, "hosted-stream-size-changed"}; return Ready<ReadChunk>(*failed_); }
                offset_ += Chunk.Value().bytes_.size();
                if (Chunk.Value().eof_) { auto Fresh = verify_(Context); if (!Fresh.HasValue()) { failed_ = Fresh.Failure(); return Ready<ReadChunk>(*failed_); } }
                return Ready<ReadChunk>(std::move(Chunk));
            }
        private:
            std::shared_ptr<PluginProcess> process_; QString token_; std::uint64_t size_, offset_ = 0;
            std::function<Result<Unit>(OperationContext)> verify_; std::optional<Error> failed_;
        };
        class HostedStorageProvider;
        // A typed callable preserves the mount identity without changing the
        // storage contract. The captured function owns the provider.
        struct WfxDownload
        {
            const HostedStorageProvider* owner_;
            bool move_;
            std::function<Result<Unit>(const std::string&, OperationContext, bool)> download_;
            Result<Unit> operator()(const std::string& Path, OperationContext Context) const
            { return download_(Path, Context, move_); }
        };
        class HostedStorageProvider final : public IStorageProvider, public IWritableStorage, public std::enable_shared_from_this<HostedStorageProvider>
        {
        public:
            HostedStorageProvider(std::shared_ptr<PluginProcess> Process, ProviderId Id, std::shared_ptr<INativeContentStore> Store, std::set<StorageFeature> Features, bool Writable, std::string Scheme = "wfx")
                : process_(std::move(Process)), id_(std::move(Id)), store_(std::move(Store)), features_(std::move(Features)), writable_(Writable), scheme_(std::move(Scheme)) {}
            ProviderId Id() const override { return id_; }
            ProviderCapabilities Capabilities() const override
            {
                ProviderCapabilities Value;
                // DOpus selects direct I/O or batch materialization per path.
                // Only the opened stream can report the chosen access mode.
                Value.read_ = scheme_ == "dopus" && !process_->Session().epoch_.empty() ? ReadAccess::Unknown : ReadAccess::Materialized;
                Value.batch_ = BatchSupport::Emulated;
                Value.concurrency_ = ProviderConcurrency::SerializedPerModule; Value.commit_ = writable_ ? CommitSemantics::BestEffort : CommitSemantics::ReadOnly;
                return Value;
            }
            std::vector<PresentationColumn> Columns() const override { return columns_; }
            void SetColumns(std::vector<PresentationColumn> Columns) { columns_ = std::move(Columns); }
            Task<SupportDecision> Supports(Operation Request, OperationContext Context) override
            {
                if (const auto Stop = Context.Check(id_)) return Ready<SupportDecision>(*Stop);
                const bool Available = Request != Operation::Write && (Request != Operation::OpenRead || features_.contains(StorageFeature::ReadFile));
                return Ready<SupportDecision>(SupportDecision{Available ? Availability::Supported : Availability::Unsupported, Available ? "" : "hosted-storage-capability-unavailable", Request == Operation::OpenRead});
            }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Locator At, OperationContext Context) override
            {
                auto Path = Remote(At, id_, scheme_); if (!Path.HasValue()) return Ready<std::unique_ptr<IEntryCursor>>(Path.Failure());
                auto Reply = process_->DataCall(WireKind::StorageEnumerate, {{"action", "open"}, {"path", Path.Value()}}, Context);
                if (!Reply.HasValue()) return Ready<std::unique_ptr<IEntryCursor>>(Reply.Failure());
                const int Handle = Reply.Value()["cursor"].toInt(-1); if (Handle < 0) return Ready<std::unique_ptr<IEntryCursor>>(Invalid("hosted-storage-cursor-envelope"));
                return Ready<std::unique_ptr<IEntryCursor>>(std::unique_ptr<IEntryCursor>(std::make_unique<Cursor>(process_, id_, std::move(At), Handle, Context.EnumerationLimit())));
            }
            Task<EntrySnapshot> Resolve(Locator At, OperationContext Context) override
            {
                auto Path = Remote(At, id_, scheme_); if (!Path.HasValue()) return Ready<EntrySnapshot>(Path.Failure());
                if (Path.Value() == "\\")
                {
                    if (const auto Stop = Context.Check(id_)) return Ready<EntrySnapshot>(*Stop);
                    EntrySnapshot Entry; Entry.locator_ = At; Entry.id_ = {id_, At.root_, IdentityScope::NavigationSession}; Entry.directory_ = true; Entry.name_ = id_.value_;
                    return Ready<EntrySnapshot>(std::move(Entry));
                }
                const auto Slash = At.root_.find_last_of('\\'); const auto Name = At.root_.substr(Slash + 1);
                Locator Parent = At; Parent.root_.resize(std::max(Slash, Root(id_, scheme_).size() + 1));
                auto Entries = Enumerate(Parent, Context).get(); if (!Entries.HasValue()) return Ready<EntrySnapshot>(Entries.Failure());
                for (;;)
                {
                    auto Page = Entries.Value()->Next(256, Context).get(); if (!Page.HasValue()) return Ready<EntrySnapshot>(Page.Failure());
                    for (auto& Entry : Page.Value().entries_) if (Entry.name_ == Name) return Ready<EntrySnapshot>(std::move(Entry));
                    if (Page.Value().end_) return Ready<EntrySnapshot>(Error{ErrorCategory::NotFound, "hosted-storage-entry-missing", id_});
                }
            }
            Task<EntrySnapshot> Stat(ResourceId Resource, OperationContext Context) override
            {
                if (Resource.providerId_ != id_) return Ready<EntrySnapshot>(Invalid("hosted-storage-resource-provider"));
                auto Fresh = Resolve({LocatorKind::Plugin, Resource.key_}, Context).get(); if (!Fresh.HasValue()) return Ready<EntrySnapshot>(Fresh.Failure());
                if (Resource.revision_ && Resource.revision_ != Fresh.Value().id_.revision_) return Ready<EntrySnapshot>(Error{ErrorCategory::StaleRevision, "hosted-storage-resource-changed", id_, Resource});
                return Ready<EntrySnapshot>(std::move(Fresh.Value()));
            }
            CopyCapabilities CopySupport() const override
            { return {true, SupportsNativeUpload() && features_.contains(StorageFeature::ReadFile)}; }
            bool CanProduceContent(OperationContext Context) const override
            { return SupportsNativeUpload() && features_.contains(StorageFeature::Copy) && !Context.workload_.IsAutomatic(); }
            bool SupportsNativeUpload() const override
            { return scheme_ == "wfx" && writable_ && features_.contains(StorageFeature::WriteFile); }
            Task<std::optional<ContentProducer>> PrepareContent(ResourceId Resource, OperationContext Context) override
            {
                using Prepared = std::optional<ContentProducer>;
                if (scheme_ != "wfx" || !features_.contains(StorageFeature::ReadFile) || !Resource.revision_
                    || Context.workload_.IsAutomatic()) return Ready<Prepared>(Prepared{});
                auto Entry = Stat(Resource, Context).get();
                if (!Entry.HasValue()) return Ready<Prepared>(Entry.Failure());
                auto RemotePath = Remote(Entry.Value().locator_, id_, scheme_);
                if (!RemotePath.HasValue()) return Ready<Prepared>(RemotePath.Failure());
                const auto& Item = Entry.Value();
                ContentProducer Producer;
                Producer.remoteDownload_ = true;
                Producer.providerMove_ = Context.providerMove_ && writable_;
                if (!Item.hints_.contains("wfxHasTime") && Item.modifiedUtcMs_ && Item.size_) {
                    Locator Stable{LocatorKind::Plugin, "wfx:" + process_->WfxIdentity() + RemotePath.Value().toStdString()};
                    Producer.resume_ = CopyResumeSource{std::move(Stable), *Resource.revision_};
                }
                Producer.produce_ = WfxDownload{this, Producer.providerMove_,
                    [Owner = shared_from_this(), Item, Path = RemotePath.Value(),
                    Resumable = bool(Producer.resume_)](const std::string& Local, OperationContext Operation, bool Move) -> Result<Unit> {
                    auto Fresh = Owner->Stat(Item.id_, Operation).get();
                    if (!Fresh.HasValue()) return Fresh.Failure();
                    const auto Process = Owner->process_;
                    const auto Name = S(Local);
                    QJsonObject Info{{"size", QString::number(Item.size_)}, {"attributes", qint64(Item.attributes_)},
                        {"modified", S(Item.id_.revision_->token_.substr(0, Item.id_.revision_->token_.find(':')))}};
                    const auto Get = [&](int Flags) {
                        return Process->DataCall(WireKind::StorageGet, {{"path", Path}, {"local", Name}, {"info", Info},
                            {"flags", Flags | (Move ? 4 : 0)}}, Operation);
                    };
                    const QFileInfo Partial(Name);
                    const auto Bytes = Partial.size();
                    const auto Time = Partial.lastModified();
                    auto Reply = Get(0);
                    if (Reply.HasValue()) return Unit{};
                    const bool Allowed = Reply.Failure().code_ == "host-wfx-resume-allowed";
                    if (!Resumable || !Bytes || quint64(Bytes) >= Item.size_ || (!Allowed && Reply.Failure().code_ != "host-wfx-exists"))
                        return Reply.Failure();
                    int Flags = 1;
                    if (Allowed) {
                        ProviderInteractionRequest Query{ProviderInteractionKind::WfxResume};
                        Query.plugin_ = Process->WfxIdentity(); Query.subject_ = Item.name_;
                        if (Path.count('\\') > 1) Query.title_ = Path.section('\\', 1, 1).toStdString();
                        Query.text_ = QStringLiteral("%1 / %2").arg(QLocale().formattedDataSize(Bytes),
                            QLocale().formattedDataSize(qint64(Item.size_))).toStdString();
                        Query.initial_ = Time.toString("yyyy-MM-dd HH:mm").toStdString();
                        auto Start = Operation.interactionStart_ ? Operation.interactionStart_ : Process->WfxInteraction();
                        Result<ProviderInteractionReply> Answer = Error{ErrorCategory::AccessDenied, "wfx-interaction-required"};
                        if (Start) {
                            auto Future = Start(Query, Operation);
                            while (Future.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready)
                                if (auto Stop = Operation.Check(Owner->Id())) return *Stop;
                            Answer = Future.get();
                        } else if (Operation.interactionPrompt_) Answer = Operation.interactionPrompt_(Query, Operation);
                        if (!Answer.HasValue()) return Answer.Failure();
                        if (!Answer.Value().accepted_) return Error{ErrorCategory::Cancelled, "host-wfx-cancelled"};
                        if (Answer.Value().value_.Value() != "restart") Flags = 2;
                    }
                    Fresh = Owner->Stat(Item.id_, Operation).get();
                    if (!Fresh.HasValue()) return Fresh.Failure();
                    if (QFileInfo(Name).size() != Bytes || QFileInfo(Name).lastModified() != Time)
                        return Error{ErrorCategory::StaleRevision, "wfx-stage-changed"};
                    Reply = Get(Flags);
                    if (!Reply.HasValue()) return Reply.Failure();
                    return Unit{};
                }};
                return Ready<Prepared>(Prepared{std::move(Producer)});
            }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId Resource, OperationContext Context) override
            {
                if (!features_.contains(StorageFeature::ReadFile)) return Ready<std::shared_ptr<IReadStream>>(Unsupported("hosted-storage-get-unavailable"));
                auto Entry = Stat(Resource, Context).get(); if (!Entry.HasValue()) return Ready<std::shared_ptr<IReadStream>>(Entry.Failure());
                if (Entry.Value().directory_) return Ready<std::shared_ptr<IReadStream>>(Invalid("hosted-storage-read-directory"));
                auto Path = Remote(Entry.Value().locator_, id_, scheme_); if (!Path.HasValue()) return Ready<std::shared_ptr<IReadStream>>(Path.Failure());
                if (Context.workload_.IsAutomatic() && Entry.Value().size_ > Context.workload_.automaticFileBytes_)
                    return Ready<std::shared_ptr<IReadStream>>(Error{ErrorCategory::BudgetExceeded, "automatic-content-budget", id_, {}, true, "open-explicitly"});
                if (scheme_ == "dopus" && !process_->Session().epoch_.empty())
                {
                    auto Opened = process_->SessionCall(WireKind::StreamOpen, {{"path", Path.Value()}}, Context);
                    if (Opened.HasValue())
                    {
                        const auto Token = Opened.Value()["stream"].toString();
                        if (Token.size() != 32 || Opened.Value()["seek"].toBool(true) || Opened.Value()["access"].toInt() != int(ReadAccess::Sequential))
                            return Ready<std::shared_ptr<IReadStream>>(Invalid("hosted-stream-envelope"));
                        auto Owner = shared_from_this(); const auto Captured = Entry.Value().id_;
                        return Ready<std::shared_ptr<IReadStream>>(std::shared_ptr<IReadStream>(std::make_shared<RemoteStream>(process_, Token, Entry.Value().size_,
                            [Owner, Captured](OperationContext Operation) -> Result<Unit> { auto Fresh = Owner->Stat(Captured, Operation).get(); if (!Fresh.HasValue()) return Fresh.Failure(); return Unit{}; })));
                    }
                    if (Opened.Failure().category_ != ErrorCategory::Unsupported) return Ready<std::shared_ptr<IReadStream>>(Opened.Failure());
                }
                auto Lease = store_->Produce(Entry.Value(), {}, {}, Context, [&](const std::string& Local, OperationContext Operation) -> Result<Unit>
                {
                    const auto& Item = Entry.Value(); QJsonObject Info{{"size", QString::number(Item.size_)}, {"attributes", qint64(Item.attributes_)},
                        {"modified", Item.hints_.contains("wfxHasTime") ? QStringLiteral("18446744073709551614") : QString::number((Item.modifiedUtcMs_ + 11644473600000LL) * 10000)}};
                    auto Reply = process_->DataCall(WireKind::StorageGet, {{"path", Path.Value()}, {"local", S(Local)}, {"info", Info}}, Operation);
                    if (!Reply.HasValue()) return Reply.Failure();
                    auto Fresh = Stat(Item.id_, Operation).get(); if (!Fresh.HasValue()) return Fresh.Failure(); return Unit{};
                });
                if (!Lease.HasValue()) return Ready<std::shared_ptr<IReadStream>>(Lease.Failure());
                return Ready<std::shared_ptr<IReadStream>>(std::shared_ptr<IReadStream>(std::make_shared<LeaseStream>(std::move(Lease.Value()))));
            }
            Result<SupportDecision> Supports(Mutation Request, Locator At, OperationContext Context) override
            {
                if (const auto Stop = Context.Check(id_)) return *Stop;
                auto Path = Remote(At, id_, scheme_); if (!Path.HasValue()) return Path.Failure();
                const auto Feature = Request == Mutation::CreateContent ? StorageFeature::WriteFile : Request == Mutation::MakeDirectory ? StorageFeature::CreateDirectory : Request == Mutation::Rename ? StorageFeature::Rename : StorageFeature::DeleteFile;
                const bool Available = writable_ && features_.contains(Feature);
                return SupportDecision{Available ? Availability::Conditional : Availability::Unsupported, Available ? "hosted-storage-no-atomic-revision-commit" : "hosted-storage-write-unavailable",
                    Request == Mutation::CreateContent, false, {"remote provider has no atomic compare-and-swap or rollback"}};
            }
            Result<std::optional<EntrySnapshot>> Inspect(Locator At, OperationContext Context) override
            {
                auto Value = Resolve(std::move(At), Context).get(); if (Value.HasValue()) return std::optional<EntrySnapshot>{std::move(Value.Value())};
                if (Value.Failure().category_ == ErrorCategory::NotFound) return std::optional<EntrySnapshot>{}; return Value.Failure();
            }
            Result<std::unique_ptr<IWriteSession>> BeginWrite(Locator At, DestinationExpectation Expected, OperationContext Context) override;
            Result<std::unique_ptr<IWriteSession>> BeginCopy(Locator At, DestinationExpectation Expected, CopyOptions Options, OperationContext Context) override
            {
                if (Options.verify_ && CopySupport().verify_)
                    Options.verify_ = false; // VerifyContent reads back the uploaded data before allowing source removal.
                return IWritableStorage::BeginCopy(std::move(At), std::move(Expected), Options, Context);
            }
            Result<Unit> MakeDirectory(Locator At, OperationContext Context) override
            { return Mutate(At, {{"action", "mkdir"}}, Context); }
            Result<Unit> Remove(EntrySnapshot Entry, OperationContext Context) override
            {
                auto Fresh = Stat(Entry.id_, Context).get(); if (!Fresh.HasValue()) return Fresh.Failure();
                return Mutate(Fresh.Value().locator_, {{"action", Fresh.Value().directory_ ? "rmdir" : "delete"}}, Context);
            }
            Result<Unit> Rename(EntrySnapshot Entry, Locator To, OperationContext Context) override
            {
                auto Fresh = Stat(Entry.id_, Context).get(); if (!Fresh.HasValue()) return Fresh.Failure();
                auto Target = Remote(To, id_, scheme_); if (!Target.HasValue()) return Target.Failure();
                return Mutate(Fresh.Value().locator_, {{"action", "rename"}, {"to", Target.Value()}}, Context);
            }
            Result<Unit> Mutate(Locator At, QJsonObject Request, OperationContext Context)
            {
                if (!writable_) return Error{ErrorCategory::AccessDenied, "hosted-storage-write-denied", id_};
                auto Path = Remote(At, id_, scheme_); if (!Path.HasValue()) return Path.Failure(); if (Path.Value() == "\\") return Invalid("hosted-storage-mutate-root");
                const auto Action = Request["action"].toString();
                const auto Feature = Action == "put" ? StorageFeature::WriteFile : Action == "mkdir" ? StorageFeature::CreateDirectory
                    : Action == "rmdir" ? StorageFeature::RemoveDirectory : Action == "delete" ? StorageFeature::DeleteFile
                    : Action == "copy" ? StorageFeature::Copy : Action == "rename" ? StorageFeature::Rename : Action == "attributes" ? StorageFeature::Attributes : StorageFeature::Modified;
                if (!features_.contains(Feature)) return Unsupported("hosted-storage-operation-unavailable");
                Request.insert("path", Path.Value()); auto Reply = process_->DataCall(WireKind::StorageMutate, Request, Context);
                if (!Reply.HasValue()) return Reply.Failure(); return Unit{};
            }
        private:
            std::shared_ptr<PluginProcess> process_; ProviderId id_; std::shared_ptr<INativeContentStore> store_; std::set<StorageFeature> features_; bool writable_;
            std::string scheme_;
            std::vector<PresentationColumn> columns_;
        };
        class WriteSession final : public IWriteSession
        {
        public:
            WriteSession(std::shared_ptr<HostedStorageProvider> Provider, Locator At, DestinationExpectation Expected)
                : provider_(std::move(Provider)), at_(std::move(At)), expected_(std::move(Expected)) {}
            Result<Unit> ConfigureCopy(EntrySnapshot Source, CopyOptions Options, OperationContext Context) override
            {
                auto Check = IWriteSession::ConfigureCopy(Source, Options, Context);
                if (!Check.HasValue()) return Check;
                if (Context.producingContent_ || Context.nativeUpload_) source_ = std::move(Source);
                if (Options.verify_) hash_.emplace();
                return Unit{};
            }
            Result<Unit> ProduceContent(ContentProducer Producer, OperationContext Context) override
            {
                if (!Producer.nativeUpload_ && source_ && !done_ && !uploaded_ && provider_->CanProduceContent(Context))
                    return produce(std::move(Producer), Context);
                if (!Producer.nativeUpload_ || !source_ || !source_->id_.revision_ || source_->locator_.kind_ != LocatorKind::Local
                    || !provider_->SupportsNativeUpload() || done_ || uploaded_) return Invalid("hosted-upload-state");
                const auto Name = QDir::toNativeSeparators(S(source_->locator_.root_));
                const auto Path = Name.toStdWString();
                const auto File = CreateFileW(Path.c_str(), GENERIC_READ, FILE_SHARE_READ | (Producer.providerMove_ ? FILE_SHARE_DELETE : 0),
                    nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                if (File == INVALID_HANDLE_VALUE) return Error{ErrorCategory::Unavailable, "host-wfx-read-error"};
                auto Close = qScopeGuard([&] { CloseHandle(File); });
                auto Current = [&] {
                    BY_HANDLE_FILE_INFORMATION Info{};
                    return GetFileInformationByHandle(File, &Info) && !(Info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
                        && ((quint64(Info.nFileSizeHigh) << 32) | Info.nFileSizeLow) == source_->size_
                        && native::MatchesRevision(*source_->id_.revision_, Info, File, Path);
                };
                auto Existing = provider_->Inspect(at_, Context); if (!Existing.HasValue()) return Existing.Failure();
                if (bool(Existing.Value()) != expected_.exists_ || (expected_.exists_ && Existing.Value()->id_.revision_ != expected_.revision_))
                    return Error{ErrorCategory::StaleRevision, "hosted-storage-destination-changed"};
                if (!Current()) return Error{ErrorCategory::StaleRevision, "hosted-storage-source-changed"};
                auto Written = provider_->Mutate(at_, {{"action", "put"}, {"local", Name}, {"replace", expected_.exists_},
                    {"flags", (expected_.exists_ ? 1 : 0) | (Producer.providerMove_ ? 4 : 0)}}, Context);
                if (!Written.HasValue()) { auto Error = Written.Failure(); Error.retryable_ = false; Error.userAction_ = "inspect-remote-destination"; return Error; }
                if (!Current()) return Error{ErrorCategory::StaleRevision, "hosted-storage-source-changed"};
                uploaded_ = true;
                return Unit{};
            }
            Result<Unit> Open()
            {
                directory_.emplace();
                if (!directory_->isValid()) return Error{ErrorCategory::Unavailable, "hosted-storage-stage-create"};
                file_.setFileName(directory_->filePath("upload"));
                if (!file_.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return Error{ErrorCategory::Unavailable, "hosted-storage-stage-create"}; return Unit{};
            }
            Result<Unit> Append(std::span<const std::byte> Bytes, OperationContext Context) override
            {
                if (const auto Stop = Context.Check(provider_->Id())) return *Stop;
                if (done_ || !file_.isOpen()) return Invalid("hosted-storage-write-closed");
                if (Bytes.size() > Context.maxReadBytes_ || Bytes.size() > uint64_t(INT64_MAX) - uint64_t(file_.size())
                    || (Context.workload_.IsAutomatic() && std::uint64_t(file_.size()) + Bytes.size() > Context.workload_.automaticFileBytes_)) return Error{ErrorCategory::BudgetExceeded, "hosted-storage-write-budget"};
                if (file_.write(reinterpret_cast<const char*>(Bytes.data()), qint64(Bytes.size())) != qint64(Bytes.size())) return Error{ErrorCategory::Unavailable, "hosted-storage-stage-write"}; return Unit{};
            }
            Result<Unit> SetMetadata(FileMetadata Metadata, OperationContext Context) override
            {
                if (const auto Stop = Context.Check(provider_->Id())) return *Stop;
                if (done_) return Invalid("hosted-storage-write-closed");
                if (Metadata.modifiedUtcMs_ && (*Metadata.modifiedUtcMs_ < -11644473600000LL || *Metadata.modifiedUtcMs_ > 900000000000000LL)) return Invalid("hosted-storage-metadata-time");
                metadata_ = Metadata; return Unit{};
            }
            Result<Unit> RecordSourceBytes(std::span<const std::byte> Bytes, OperationContext) override
            {
                if (!hash_) return Unsupported("copy-verification-unavailable");
                hash_->AddData(QByteArrayView(reinterpret_cast<const char*>(Bytes.data()), qsizetype(Bytes.size())));
                return Unit{};
            }
            Result<std::string> RecordedSourceSha256() const override
            {
                if (!hash_) return Unsupported("copy-verification-unavailable");
                return hash_->Result().toHex().toStdString();
            }
            Result<bool> VerifyContent(OperationContext Context) override
            {
                if (!hash_) return Unsupported("copy-verification-unavailable");
                if (!verification_) {
                    auto Written = upload(Context); if (!Written.HasValue()) return Written.Failure();
                    auto Item = provider_->Resolve(at_, Context).get(); if (!Item.HasValue()) return Item.Failure();
                    auto Read = provider_->OpenRead(Item.Value().id_, Context).get(); if (!Read.HasValue()) return Read.Failure();
                    verification_ = std::move(Read.Value());
                    remoteHash_.emplace();
                }
                auto Chunk = verification_->Read(std::min<std::size_t>(Context.maxReadBytes_, 1024 * 1024), Context).get();
                if (!Chunk.HasValue()) return Chunk.Failure();
                const auto& Bytes = Chunk.Value().bytes_;
                remoteHash_->AddData(QByteArrayView(reinterpret_cast<const char*>(Bytes.data()), qsizetype(Bytes.size())));
                if (!Chunk.Value().eof_) return false;
                verification_.reset();
                if (remoteHash_->Result() != hash_->Result()) return Error{ErrorCategory::StaleRevision, "copy-verification-mismatch"};
                verified_ = true;
                return true;
            }
        private:
            // Only two locators in the same mount and connection may use the
            // server's copy operation. FS_FILE_NOTSUPPORTED is safe to retry.
            Result<bool> copyWithinServer(const WfxDownload& Download, OperationContext Context)
            {
                if (Download.owner_ != provider_.get()) return false;
                auto From = Remote(source_->locator_, provider_->Id());
                auto To = Remote(at_, provider_->Id());
                if (!From.HasValue() || !To.HasValue()) return false;
                const auto RootName = [](const QString& Path) {
                    return Path.count('\\') > 1 ? Path.section('\\', 1, 1) : QString{};
                };
                if (RootName(From.Value()) != RootName(To.Value())) return false;
                if (From.Value() == To.Value()) return Invalid("host-wfx-copy-self");
                auto Fresh = provider_->Stat(source_->id_, Context).get();
                if (!Fresh.HasValue()) return Fresh.Failure();
                auto Check = checkDestination(Context);
                if (!Check.HasValue()) return Check.Failure();
                const auto& Token = Fresh.Value().id_.revision_->token_;
                QJsonObject Info{{"size", QString::number(source_->size_)}, {"attributes", qint64(source_->attributes_)},
                    {"modified", S(Token.substr(0, Token.find(':')))}};
                auto Copied = provider_->Mutate(source_->locator_, {{"action", "copy"}, {"to", To.Value()},
                    {"replace", expected_.exists_}, {"info", Info}}, Context);
                if (!Copied.HasValue()) {
                    if (Copied.Failure().code_ == "host-wfx-unsupported") return false;
                    auto Error = Copied.Failure();
                    Error.retryable_ = false;
                    Error.userAction_ = "inspect-remote-destination";
                    return Error;
                }
                return true;
            }
            Result<Unit> checkDestination(OperationContext Context)
            {
                auto Existing = provider_->Inspect(at_, Context);
                if (!Existing.HasValue()) return Existing.Failure();
                if (bool(Existing.Value()) != expected_.exists_ || (expected_.exists_ &&
                    (!expected_.revision_ || Existing.Value()->id_.revision_ != expected_.revision_)))
                    return Error{ErrorCategory::StaleRevision, "hosted-storage-destination-changed", provider_->Id()};
                return Unit{};
            }
            // The job engine can supply other producers (including archives)
            // once a writer accepts direct content. Retain their lease or pin
            // the private output until the SDK has finished reading it.
            Result<Unit> produce(ContentProducer Producer, OperationContext Context)
            {
                if (auto Download = Producer.produce_.target<WfxDownload>()) {
                    auto Copied = copyWithinServer(*Download, Context);
                    if (!Copied.HasValue()) return Copied.Failure();
                    if (Copied.Value()) { uploaded_ = true; return Unit{}; }
                    // Never let the SDK delete the source while staging an upload.
                    Download->move_ = false;
                }
                QTemporaryDir Temp;
                if (!Temp.isValid()) return HostError("hosted-storage-stage-create");
                WinHandle Pin(CreateFileW(QDir::toNativeSeparators(Temp.path()).toStdWString().c_str(), FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                BY_HANDLE_FILE_INFORMATION Info{};
                if (!Pin.Valid() || !GetFileInformationByHandle(Pin.Get(), &Info) ||
                    !(Info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
                    return HostError("hosted-storage-stage-pin");
                auto Path = Temp.filePath("upload").toStdString();
                std::shared_ptr<void> Lease;
                if (Producer.take_) {
                    auto Taken = Producer.take_(Temp.path().toStdString(), Context);
                    if (!Taken.HasValue()) return Taken.Failure();
                    Path = Taken.Value().path_;
                    Lease = std::move(Taken.Value().lifetime_);
                    if (Path.empty() || !Lease) return Invalid("hosted-storage-content-lease");
                } else {
                    std::string Identity;
                    if (!Producer.copyToNewFile_ && !Producer.produce_) return Invalid("hosted-storage-producer");
                    auto Produced = Producer.copyToNewFile_ ? Producer.copyToNewFile_(Path, Context, Identity) :
                        Producer.produce_(Path, Context);
                    if (!Produced.HasValue()) return Produced;
                }
                if (auto Stop = Context.Check(provider_->Id())) return *Stop;
                const auto Local = QDir::toNativeSeparators(S(Path));
                WinHandle File(CreateFileW(Local.toStdWString().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                    OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
                if (!File.Valid() || !GetFileInformationByHandle(File.Get(), &Info) ||
                    (Info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
                    ((quint64(Info.nFileSizeHigh) << 32) | Info.nFileSizeLow) != source_->size_)
                    return Invalid("hosted-storage-produced-file");
                auto Check = checkDestination(Context);
                if (!Check.HasValue()) return Check;
                auto Written = provider_->Mutate(at_, {{"action", "put"}, {"local", Local}, {"replace", expected_.exists_}}, Context);
                if (!Written.HasValue()) {
                    auto Error = Written.Failure(); Error.retryable_ = false;
                    Error.userAction_ = "inspect-remote-destination";
                    return Error;
                }
                uploaded_ = true;
                return Unit{};
            }
            Result<Unit> upload(OperationContext Context)
            {
                if (!uploaded_) {
                    if (done_ || !file_.isOpen()) return Invalid("hosted-storage-write-closed");
                    auto Existing = provider_->Inspect(at_, Context); if (!Existing.HasValue()) return Existing.Failure();
                    if (bool(Existing.Value()) != expected_.exists_ || (expected_.exists_ && (!expected_.revision_ || Existing.Value()->id_.revision_ != expected_.revision_)))
                        return Error{ErrorCategory::StaleRevision, "hosted-storage-destination-changed", provider_->Id()};
                    if (!file_.flush()) return Error{ErrorCategory::Unavailable, "hosted-storage-stage-flush"}; file_.close();
                    // The SDK owns the remote commit. Failure may mean a partial
                    // remote write; never retry or delete the destination blindly.
                    done_ = true;
                    auto Written = provider_->Mutate(at_, {{"action", "put"}, {"local", file_.fileName()}, {"replace", expected_.exists_}}, Context);
                    if (!Written.HasValue()) { auto Error = Written.Failure(); Error.retryable_ = false; Error.userAction_ = "inspect-remote-destination"; return Error; }
                    uploaded_ = true;
                    done_ = false;
                }
                return Unit{};
            }
        public:
            Result<WriteReceipt> Commit(OperationContext Context) override
            {
                if (done_ || (hash_ && !verified_)) return Invalid("hosted-storage-write-closed");
                auto Written = upload(Context); if (!Written.HasValue()) return Written.Failure();
                done_ = true;
                WriteReceipt Receipt{at_};
                if (metadata_.modifiedUtcMs_)
                {
                    auto Applied = provider_->Mutate(at_, {{"action", "modified"}, {"value", QString::number((*metadata_.modifiedUtcMs_ + 11644473600000LL) * 10000)}}, Context);
                    if (!Applied.HasValue()) Receipt.cleanupErrors_.push_back(Applied.Failure());
                }
                if (metadata_.attributes_)
                {
                    auto Applied = provider_->Mutate(at_, {{"action", "attributes"}, {"value", int(*metadata_.attributes_ & 0xffff)}}, Context);
                    if (!Applied.HasValue()) Receipt.cleanupErrors_.push_back(Applied.Failure());
                }
                return Receipt;
            }
            Result<Unit> Abort() override { done_ = true; file_.close(); if (!file_.fileName().isEmpty() && QFile::exists(file_.fileName()) && !file_.remove()) return Error{ErrorCategory::Unavailable, "hosted-storage-stage-cleanup"}; return Unit{}; }
        private:
            std::shared_ptr<HostedStorageProvider> provider_; Locator at_; DestinationExpectation expected_; std::optional<QTemporaryDir> directory_;
            std::optional<hc::crypto::Sha256> hash_, remoteHash_;
            std::shared_ptr<IReadStream> verification_;
            bool verified_ = false;
            std::optional<EntrySnapshot> source_; bool uploaded_ = false; QFile file_; FileMetadata metadata_; bool done_ = false;
        };

        Result<std::unique_ptr<IWriteSession>> HostedStorageProvider::BeginWrite(Locator At, DestinationExpectation Expected, OperationContext Context)
        {
            auto Support = Supports(Mutation::CreateContent, At, Context); if (!Support.HasValue()) return Support.Failure();
            if (Support.Value().availability_ == Availability::Unsupported) return Unsupported("hosted-storage-write-unavailable");
            auto Session = std::make_unique<WriteSession>(shared_from_this(), std::move(At), std::move(Expected));
            if ((Context.nativeUpload_ && SupportsNativeUpload()) || (Context.producingContent_ && CanProduceContent(Context))) return std::unique_ptr<IWriteSession>(std::move(Session));
            auto Opened = Session->Open(); if (!Opened.HasValue()) return Opened.Failure();
            return std::unique_ptr<IWriteSession>(std::move(Session));
        }
        MetadataType Type(int Sdk)
        {
            switch (Sdk) { case 1: case 2: return MetadataType::Integer; case 3: return MetadataType::Real; case 4: return MetadataType::Date;
            case 5: return MetadataType::Time; case 6: return MetadataType::Boolean; case 9: case 12: return MetadataType::FullText; case 10: return MetadataType::Timestamp; default: return MetadataType::Text; }
        }
        class HostedMetadataProvider final : public IMetadataProvider
        {
        public:
            HostedMetadataProvider(std::shared_ptr<PluginProcess> Process, std::shared_ptr<IMaterializer> Materializer) : process_(std::move(Process)), materializer_(std::move(Materializer)) {}
            Task<std::vector<MetadataField>> Fields(OperationContext Context) override
            {
                auto Reply = process_->DataCall(WireKind::MetadataQuery, {{"action", "fields"}}, Context);
                if (!Reply.HasValue()) return Ready<std::vector<MetadataField>>(Reply.Failure());
                if (!Reply.Value()["fields"].isArray()) return Ready<std::vector<MetadataField>>(Invalid("hosted-metadata-fields-envelope"));
                std::vector<MetadataField> Fields;
                for (const auto& Item : Reply.Value()["fields"].toArray()) Fields.push_back(DecodeMetadataField(Item.toObject()));
                return Ready<std::vector<MetadataField>>(std::move(Fields));
            }
            Task<MetadataValue> Query(std::shared_ptr<IContentSource> Source, MetadataRequest Request, OperationContext Context) override
            {
                if (!Source || Request.field_ < 0 || Request.field_ > 255 || Request.unit_ < 0) return Ready<MetadataValue>(Invalid("hosted-metadata-query"));
                auto Verified = Source->Verify(Context).get(); if (!Verified.HasValue()) return Ready<MetadataValue>(Verified.Failure());
                // Materialization changes names and attributes. Local metadata
                // uses the verified original; virtual metadata uses a copy.
                const auto Description = Source->Describe();
                auto Path = S(Description.locator_.root_);
                std::shared_ptr<IMaterializedFileLease> Lease;
                if ((Description.locator_.kind_ != LocatorKind::Local && Description.locator_.kind_ != LocatorKind::Smb) || !Description.locator_.nesting_.empty() || !QFileInfo(Path).isAbsolute())
                {
                    if (!Request.allowMaterialize_) return Ready<MetadataValue>(Unsupported("metadata-local-path-required"));
                    auto Materialized = materializer_->Materialize({Source}, Context).get(); if (!Materialized.HasValue()) return Ready<MetadataValue>(Materialized.Failure());
                    Lease = Materialized.Value(); Path = S(Lease->LocalPath());
                }
                auto Reply = process_->DataCall(WireKind::MetadataQuery, {{"action", "value"}, {"path", Path},
                    {"field", Request.field_}, {"unit", Request.unit_}, {"defer", Request.deferSlow_}}, Context);
                // Keep the lease until the host reply or watchdog teardown.
                if (!Reply.HasValue()) return Ready<MetadataValue>(Reply.Failure());
                Verified = Source->Verify(Context).get(); if (!Verified.HasValue()) return Ready<MetadataValue>(Verified.Failure());
                return Ready<MetadataValue>(DecodeMetadataValue(Reply.Value()));
            }
        private:
            std::shared_ptr<PluginProcess> process_; std::shared_ptr<IMaterializer> materializer_;
        };
    }
    MetadataField DecodeMetadataField(const QJsonObject& Item)
    {
        MetadataField Field; Field.index_ = Item["index"].toInt(); Field.name_ = Item["name"].toString().toStdString();
        Field.type_ = Type(Item["type"].toInt()); Field.descending_ = Item["descending"].toBool();
        for (const auto& Unit : Item["units"].toString().split('|'))
            (Item["type"].toInt() == 7 ? Field.choices_ : Field.units_).push_back(Unit.toStdString());
        return Field;
    }
    Result<MetadataValue> DecodeMetadataValue(const QJsonObject& Reply)
    {
        const int Sdk = Reply["type"].toInt(-99); MetadataValue Out; Out.display_ = Reply["display"].toString().toStdString();
        if (Sdk == -3 || Sdk == -4 || Sdk == 0) { Out.status_ = Sdk == -3 ? MetadataStatus::Empty : Sdk == -4 ? MetadataStatus::OnDemand : MetadataStatus::Delayed; return Out; }
        if (Sdk < 1 || Sdk > 12) return Invalid("hosted-metadata-value-envelope");
        Out.status_ = MetadataStatus::Value; Out.type_ = Type(Sdk); const auto Value = Reply["value"];
        if (Out.type_ == MetadataType::Integer || Out.type_ == MetadataType::Timestamp)
        { bool Parsed; Out.value_ = std::int64_t(Value.toString().toLongLong(&Parsed)); if (!Parsed) return Invalid("hosted-metadata-integer-envelope"); }
        else if (Out.type_ == MetadataType::Real) { if (!Value.isDouble() || !std::isfinite(Value.toDouble())) return Invalid("hosted-metadata-real-envelope"); Out.value_ = Value.toDouble(); }
        else if (Out.type_ == MetadataType::Boolean) Out.value_ = Value.toBool();
        else Out.value_ = Value.toString().toStdString();
        return Out;
    }
    Result<HostedStorage> MakeHostedWfxProvider(std::shared_ptr<PluginProcess> Process, ProviderId Id, std::shared_ptr<INativeContentStore> Store, bool Writable)
    {
        if (!Process || !Store || Id.value_.empty() || Id.value_.find_first_of(":\\/\0", 0, 4) != std::string::npos) return Invalid("wfx-provider-options");
        auto Probe = Process->Probe(); if (!Probe.HasValue()) return Probe.Failure(); if (Probe.Value()["format"] != "wfx") return Invalid("wfx-provider-format");
        QSet<QString> Exports; for (const auto& Item : Probe.Value()["exports"].toArray()) Exports.insert(Item.toString());
        std::set<StorageFeature> Features;
        for (const auto& [Name, Feature] : std::initializer_list<std::pair<const char*, StorageFeature>>{
            {"FsGetFileW", StorageFeature::ReadFile}, {"FsPutFileW", StorageFeature::WriteFile},
            {"FsMkDirW", StorageFeature::CreateDirectory}, {"FsDeleteFileW", StorageFeature::DeleteFile},
            {"FsRemoveDirW", StorageFeature::RemoveDirectory}, {"FsRenMovFileW", StorageFeature::Rename},
            {"FsSetAttrW", StorageFeature::Attributes}, {"FsSetTimeW", StorageFeature::Modified}})
            if (Exports.contains(Name) || Exports.contains(QString::fromLatin1(Name).chopped(1))) Features.insert(Feature);
        if (Features.contains(StorageFeature::Rename) && Probe.Value()["serverCopy"].toBool())
            Features.insert(StorageFeature::Copy);
        auto Provider = std::make_shared<HostedStorageProvider>(std::move(Process), Id, std::move(Store), std::move(Features), Writable);
        return HostedStorage{Provider, Provider, {LocatorKind::Plugin, Root(Id) + "\\"}};
    }
    Result<HostedStorage> MakeHostedDopusVfsProvider(std::shared_ptr<PluginProcess> Process, ProviderId Id,
        std::shared_ptr<INativeContentStore> Store, bool Writable, const QString& NativeRoot, const QString& FormatHint, OperationContext Context)
    {
        if (!Process || !Store || Id.value_.empty() || Id.value_.find_first_of(":\\/\0", 0, 4) != std::string::npos) return Invalid("dopus-vfs-provider-options");
        auto Probe = Process->Probe(Context); if (!Probe.HasValue()) return Probe.Failure();
        if (Probe.Value()["format"] != "dopus-vfs" || !Probe.Value()["readOnly"].isBool()) return Invalid("dopus-vfs-provider-format");
        QSet<QString> Native; for (const auto& Item : Probe.Value()["exports"].toArray()) Native.insert(Item.toString());
        // Only the SDK boundary interprets export names. Shared storage code
        // receives neutral features and never treats a DOpus export as a TC ABI.
        std::set<StorageFeature> Features;
        if (Native.contains("VFS_CreateFileW") && Native.contains("VFS_CloseFile"))
        {
            if (Native.contains("VFS_ReadFile")) Features.insert(StorageFeature::ReadFile);
            if (Native.contains("VFS_WriteFile")) Features.insert(StorageFeature::WriteFile);
        }
        for (const auto& [Name, Feature] : std::initializer_list<std::pair<const char*, StorageFeature>>{
            {"VFS_CreateDirectoryW", StorageFeature::CreateDirectory}, {"VFS_DeleteFileW", StorageFeature::DeleteFile},
            {"VFS_RemoveDirectoryW", StorageFeature::RemoveDirectory}, {"VFS_MoveFileW", StorageFeature::Rename},
            {"VFS_SetFileAttrW", StorageFeature::Attributes}, {"VFS_SetFileTimeW", StorageFeature::Modified}})
            if (Native.contains(Name)) Features.insert(Feature);
        QJsonObject Mount{{"action", "mount"}, {"root", NativeRoot}};
        if (!FormatHint.isEmpty()) Mount["formatHint"] = FormatHint;
        auto Mounted = Process->DataCall(WireKind::StorageEnumerate, Mount, Context);
        if (!Mounted.HasValue()) return Mounted.Failure();
        if (Mounted.Value()["batchAdd"].toBool()) Features.insert(StorageFeature::WriteFile);
        if (Mounted.Value()["batchExtract"].toBool()) Features.insert(StorageFeature::ReadFile);
        if (Mounted.Value()["batchDelete"].toBool()) Features.insert(StorageFeature::DeleteFile);
        auto Provider = std::make_shared<HostedStorageProvider>(std::move(Process), Id, std::move(Store), std::move(Features), Writable && !Probe.Value()["readOnly"].toBool(), "dopus");
        std::vector<PresentationColumn> Columns;
        for (const auto& Value : Mounted.Value()["columns"].toArray()) {
            const auto Field = Value.toObject(); Columns.push_back({Field["key"].toString().toStdString(), Field["label"].toString().toStdString(), "dopus.column." + std::to_string(Field["id"].toInt()), std::uint32_t(Field["flags"].toInteger())});
        }
        Provider->SetColumns(std::move(Columns));
        return HostedStorage{Provider, Provider, {LocatorKind::Plugin, Root(Id, "dopus") + "\\"}};
    }
    Result<std::shared_ptr<IMetadataProvider>> MakeHostedWdxProvider(std::shared_ptr<PluginProcess> Process, std::shared_ptr<IMaterializer> Materializer)
    {
        if (!Process || !Materializer) return Invalid("wdx-provider-options");
        auto Probe = Process->Probe(); if (!Probe.HasValue()) return Probe.Failure(); if (Probe.Value()["format"] != "wdx") return Invalid("wdx-provider-format");
        return std::shared_ptr<IMetadataProvider>(std::make_shared<HostedMetadataProvider>(std::move(Process), std::move(Materializer)));
    }
    Result<std::shared_ptr<IMetadataProvider>> MakeHostedDopusMetadataProvider(std::shared_ptr<PluginProcess> Process, std::shared_ptr<IMaterializer> Materializer)
    {
        if (!Process || !Materializer) return Invalid("dopus-metadata-provider-options");
        auto Probe = Process->Probe(); if (!Probe.HasValue()) return Probe.Failure();
        if (Probe.Value()["format"] != "dopus-viewer") return Invalid("dopus-metadata-provider-format");
        return std::shared_ptr<IMetadataProvider>(std::make_shared<HostedMetadataProvider>(std::move(Process), std::move(Materializer)));
    }
    namespace
    {
        class HostedConverter final : public IContentConverter
        {
        public:
            HostedConverter(std::shared_ptr<PluginProcess> Process, std::shared_ptr<IMaterializer> Materializer)
                : process_(std::move(Process)), materializer_(std::move(Materializer)) {}
            Task<ConvertedContent> Convert(std::shared_ptr<IContentSource> Source, OperationContext Context) override
            {
                if (!Source) return Ready<ConvertedContent>(Invalid("hosted-convert-source"));
                auto Lease = materializer_->Materialize({Source}, Context).get(); if (!Lease.HasValue()) return Ready<ConvertedContent>(Lease.Failure());
                auto Reply = process_->DataCall(WireKind::ContentConvert, {{"path", S(Lease.Value()->LocalPath())}}, Context);
                if (!Reply.HasValue()) return Ready<ConvertedContent>(Reply.Failure());
                auto Verified = Source->Verify(Context).get(); if (!Verified.HasValue()) return Ready<ConvertedContent>(Verified.Failure());
                const auto Type = Reply.Value()["textType"].toInt(-1);
                if (Type < 0 || Type > 2 || Reply.Value()["textType"].toDouble() != Type || !Reply.Value()["bytes"].isString())
                    return Ready<ConvertedContent>(Invalid("hosted-convert-envelope"));
                auto Bytes = QByteArray::fromBase64Encoding(Reply.Value()["bytes"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
                if (!Bytes) return Ready<ConvertedContent>(Invalid("hosted-convert-encoding"));
                if (std::uint64_t(Bytes.decoded.size()) > Context.maxReadBytes_) return Ready<ConvertedContent>(Error{ErrorCategory::BudgetExceeded, "hosted-convert-budget"});
                ConvertedContent Out{static_cast<ConvertedTextType>(Type)}; Out.bytes_.resize(Bytes.decoded.size());
                if (!Out.bytes_.empty()) std::memcpy(Out.bytes_.data(), Bytes.decoded.constData(), Out.bytes_.size());
                return Ready<ConvertedContent>(std::move(Out));
            }
        private:
            std::shared_ptr<PluginProcess> process_; std::shared_ptr<IMaterializer> materializer_;
        };
    }
    Result<std::shared_ptr<IContentConverter>> MakeHostedDopusConverter(std::shared_ptr<PluginProcess> Process, std::shared_ptr<IMaterializer> Materializer)
    {
        if (!Process || !Materializer) return Invalid("dopus-converter-options");
        auto Probe = Process->Probe(); if (!Probe.HasValue()) return Probe.Failure();
        if (Probe.Value()["format"] != "dopus-viewer") return Invalid("dopus-converter-format");
        return std::shared_ptr<IContentConverter>(std::make_shared<HostedConverter>(std::move(Process), std::move(Materializer)));
    }

}
