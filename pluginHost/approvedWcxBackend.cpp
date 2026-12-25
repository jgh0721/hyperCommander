#include "approvedWcxBackend.hpp"
#include "UniqueLibs/packageVerification.hpp"
#include <QFileInfo>
#include <QThreadPool>

namespace hc::plugins
{
    using namespace storage;
    namespace
    {
        class PromptListing final : public IArchiveListing
        {
        public:
            PromptListing(std::unique_ptr<IArchiveListing> Inner, PasswordPrompt Prompt) : inner_(std::move(Inner)), prompt_(std::move(Prompt)) {}
            Result<ArchivePage> Next(std::size_t Count, OperationContext Context) override
            { if (!Context.passwordPrompt_) Context.passwordPrompt_ = prompt_; return inner_->Next(Count, std::move(Context)); }
        private:
            std::unique_ptr<IArchiveListing> inner_;
            PasswordPrompt prompt_;
        };
        class Backend final : public IArchiveBackend
        {
            bool SupportsZipxVolumeUpdate() const override
            {
                const auto& Approval = options_.approval_;
                return Approval.approved_ && Approval.reviewed_.format_ == PluginFormat::SevenZip
                    && Approval.reviewed_.id_ == "hc.builtin.sevenzip" && Approval.granted_.contains(Permission::WriteContent);
            }
        public:
            explicit Backend(ApprovedWcxOptions Options) : options_(std::move(Options)) {}
            Result<std::unique_ptr<IArchiveListing>> Enumerate(std::string Archive, bool Test, OperationContext Context) override
            {
                configureCache(Context);
                if (!Context.passwordPrompt_) Context.passwordPrompt_ = options_.passwordPrompt_;
                auto Listed = read(Context, [&](IArchiveBackend& Host) { return Host.Enumerate(Archive, Test, Context); }); if (!Listed.HasValue()) return Listed.Failure();
                return std::unique_ptr<IArchiveListing>(new PromptListing(std::move(Listed.Value()), Context.passwordPrompt_));
            }
            Result<Unit> Extract(std::string Archive, ArchiveHeader Expected, std::string Output, OperationContext Context) override
            {
                configureCache(Context);
                if (!Context.passwordPrompt_) Context.passwordPrompt_ = options_.passwordPrompt_;
                auto Host = connect(Context); if (!Host.HasValue()) return Host.Failure();
                return Host.Value()->Extract(std::move(Archive), std::move(Expected), std::move(Output), Context);
            }
            Result<Unit> ExtractAll(std::string Archive, std::string Directory, OperationContext Context) override
            {
                if (!Context.passwordPrompt_) Context.passwordPrompt_ = options_.passwordPrompt_;
                auto Host = connect(Context); if (!Host.HasValue()) return Host.Failure();
                return Host.Value()->ExtractAll(std::move(Archive), std::move(Directory), Context);
            }
            Result<Unit> ExtractSelected(std::string Archive, std::string Directory, std::vector<std::uint32_t> Indices, OperationContext Context) override {
                if (!Context.passwordPrompt_) Context.passwordPrompt_ = options_.passwordPrompt_;
                auto Host = connect(Context); if (!Host.HasValue()) return Host.Failure();
                return Host.Value()->ExtractSelected(std::move(Archive), std::move(Directory), std::move(Indices), std::move(Context));
            }
            Result<std::unique_ptr<IArchiveReadSession>> OpenReadSession(std::string Archive,std::vector<std::uint32_t> Indices,OperationContext Context) override {
                configureCache(Context);
                if (!Context.passwordPrompt_) Context.passwordPrompt_=options_.passwordPrompt_;
                return read(Context, [&](IArchiveBackend& Host) { return Host.OpenReadSession(Archive, Indices, Context); });
            }
            Result<Unit> Update(ArchiveUpdate Request, OperationContext Context) override
            {
                if (!Context.passwordPrompt_) Context.passwordPrompt_ = options_.passwordPrompt_;
                if (!options_.approval_.approved_) return Error{ErrorCategory::AccessDenied, "plugin-review-required", {"wcx"}};
                auto Policy = ArchiveWritePolicy(options_.approval_.reviewed_); if (!Policy.HasValue()) return Policy;
                auto Host = connect(Context); if (!Host.HasValue()) return Host.Failure();
                return Host.Value()->Update(std::move(Request), Context);
            }
            void Close()
            {
                std::lock_guard Lock(mutex_);
                if (process_) { process_->Close(); process_.reset(); }
                package_.reset();
            }
        private:
            void configureCache(OperationContext& Context) const
            {
                if (!options_.contentCache_) return;
                auto Policy = *options_.contentCache_;
                if (Context.contentCache_) {
                    Policy.privateReading_ = Context.contentCache_->privateReading_;
                    Policy.frontBytes_ = Context.contentCache_->frontBytes_;
                }
                Context.contentCache_ = std::move(Policy);
            }
            // Denies writing and replacing the files of a bundled package, so that bytes hashed
            // under the lease need no second hash. Other plugins may be updated while they run.
            std::shared_ptr<packages::FileLease> lease(const OperationContext& Context) const
            {
                const auto& Reviewed = options_.approval_.reviewed_;
                if (!Reviewed.id_.starts_with("hc.builtin.") || qEnvironmentVariableIsSet(packages::VerifyEachOpen)) return {};
                const auto Declared = InspectManifestFile(options_.manifestPath_, Context, ManifestInspection::Paths);
                if (!Declared.HasValue() || Declared.Value().manifest_ != Reviewed) return {};
                return packages::FileLease::Acquire(packages::ForPlugin(Declared.Value()));
            }
            Result<InspectedPlugin> inspect(const OperationContext& Context)
            {
                // The manifest, the layout and the headers are still checked on every call.
                if (package_ && !qEnvironmentVariableIsSet(packages::VerifyEachOpen))
                    return InspectManifestFile(options_.manifestPath_, Context, ManifestInspection::Headers);
                package_.reset();
                auto Lease = lease(Context);
                auto Inspected = InspectManifestFile(options_.manifestPath_, Context);
                if (Inspected.HasValue() && Inspected.Value().manifest_ == options_.approval_.reviewed_) package_ = std::move(Lease);
                return Inspected;
            }
            // Cancelling one request can end the host that others share. A read that was not
            // cancelled itself starts again in a new host. Nothing else is ever repeated.
            template <typename Call> auto read(const OperationContext& Context, Call Use) -> decltype(Use(std::declval<IArchiveBackend&>()))
            {
                std::shared_ptr<PluginProcess> Process;
                for (int Attempts = 3;;)
                {
                    auto Host = connect(Context, &Process); if (!Host.HasValue()) return Host.Failure();
                    auto Value = Use(*Host.Value());
                    if (Value.HasValue() || !--Attempts || Value.Failure().code_ != "cancelled" || Context.Check({"wcx"})) return Value;
                }
            }
            // Process returns the host in use. On entry it names one that must not be used again.
            Result<std::shared_ptr<IArchiveBackend>> connect(OperationContext Context, std::shared_ptr<PluginProcess>* Process = nullptr)
            {
                std::unique_lock Lock(mutex_, std::defer_lock);
                while (!Lock.try_lock_for(std::chrono::milliseconds(25))) if (const auto Stop = Context.Check({"wcx"})) return *Stop;
                if (const auto Failure = Context.Check({"wcx"})) return *Failure;
                if (!options_.approval_.approved_) return Error{ErrorCategory::AccessDenied, "plugin-review-required", {"wcx"}};
                if (Process && *Process == process_) process_.reset();
                const auto Usable = [&] { const auto State = process_->Snapshot(); return State.running_ && !State.failure_; };
                if (process_ && Usable()) {
                    auto Inspected = inspect(Context); if (!Inspected.HasValue()) return Inspected.Failure();
                    if (Inspected.Value().manifest_ != options_.approval_.reviewed_)
                        return Error{ErrorCategory::AccessDenied, "plugin-review-required", {"wcx"}};
                    const auto ExpectedBinary = QFileInfo(options_.binaryPath_).canonicalFilePath();
                    if (ExpectedBinary.isEmpty() || ExpectedBinary.compare(Inspected.Value().binaryPath_, Qt::CaseInsensitive) != 0)
                        return Error{ErrorCategory::InvalidRequest, "plugin-configured-binary-mismatch", {"wcx"}};
                    if (Process) *Process = process_;
                    return MakeHostedArchiveBackend(process_);
                }
                // Faulted epochs are never replayed. A subsequent operation may
                // start a newly admitted host; old listings keep the old epoch.
                process_.reset();
                package_.reset();
                auto Lease = lease(Context);
                auto Started = PluginProcess::Start(options_.executable_, options_.manifestPath_, options_.approval_, options_.limits_, Context, options_.defaultIniPath_, {}, options_.binaryPath_);
                if (!Started.HasValue()) return Started.Failure();
                package_ = std::move(Lease); // Start has hashed the reviewed package under it.
                process_ = std::shared_ptr<PluginProcess>(Started.Value().release(), [](PluginProcess* Value) {
                    QThreadPool::globalInstance()->start([Value] { delete Value; });
                });
                if (Process) *Process = process_;
                return MakeHostedArchiveBackend(process_);
            }
            ApprovedWcxOptions options_;
            std::timed_mutex mutex_;
            std::shared_ptr<PluginProcess> process_;
            std::shared_ptr<packages::FileLease> package_;
        };
    }
    std::shared_ptr<IArchiveBackend> MakeApprovedWcxBackend(ApprovedWcxOptions Options) { return std::make_shared<Backend>(std::move(Options)); }
    void CloseApprovedWcxBackend(const std::shared_ptr<IArchiveBackend>& Value)
    {
        if (auto Admitted = std::dynamic_pointer_cast<Backend>(Value)) Admitted->Close();
    }
}
