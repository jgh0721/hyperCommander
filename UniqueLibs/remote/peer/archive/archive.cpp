#include "stdafx.h"
#include "archive.hpp"
#include "../browse/wcx.hpp"

/// 고유 라이브러리
#include "UniqueLibs/archiveExtractJob.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/wcxMutation.hpp"
#include "UniqueLibs/wcxStorage.hpp"
/// 공통 라이브러리
#include "commonLibs/operations/moveOperation.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QFileInfo>

namespace hc::remote::peer
{
namespace
{
using namespace operations;
using namespace storage;
using namespace plugins;

QString local(const policy::Resolved& Item)
{
    auto Name = Item.actual_;
    if (Name.startsWith("\\\\?\\UNC\\")) Name = "\\\\" + Name.mid(8);
    else if (Name.startsWith("\\\\?\\")) Name.remove(0, 4);
    Name = QDir::fromNativeSeparators(Name);
    return Item.object_ ? Name : QDir(Name).filePath(Item.leaf_);
}

storage::Error denied() { return {ErrorCategory::AccessDenied, "peer.scope"}; }

// 묻는 창은 이 PC에 띄우지 않는다. 답이 없으면 archive-password-required로 끝나고, 그쪽 PC가 묻는다.
PasswordPrompt answers(const ArchiveCatalog& Catalog, const Principal& Who, const policy::Authority& Auth, const QString& File)
{
    return Vault::Prompt(Catalog.vault_, Who.session_, File, Auth.Allows(Who, policy::Right::Password) ? Catalog.saved_ : PasswordPrompt{});
}

std::shared_ptr<IArchiveBackend> backend(const ArchiveCatalog& Catalog, const QString& Name, bool Update, PasswordPrompt Answers)
{
    if (!Catalog.select_) return {};
    auto Options = Catalog.select_(Name, Update);
    if (!Options) return {};
    Options->passwordPrompt_ = std::move(Answers);
    return MakeApprovedWcxBackend(std::move(*Options));
}

Result<PreparedJob> create(const ArchiveCatalog& Catalog, const JobSpec& Spec, Locator Target,
    std::vector<OperationSource> Sources, OperationContext Context)
{
    archive::CreateJobRequest Job;
    auto& R = Job.value_;
    const auto Settings = Spec.options_.value(14).toMap();
    R.format_ = Spec.options_.value(10).toString().toStdString();
    R.output_ = std::move(Target);
    R.composition_.preservePaths_ = Spec.options_.value(11).toBool(true);
    R.composition_.separateArchives_ = Spec.options_.value(12).toBool();
    R.composition_.includeSubdirectories_ = Settings.value(13).toBool(true);
    R.composition_.omitSelectedFolderRoot_ = Settings.value(14).toBool();
    R.volumeBytes_ = Settings.value(11).toInteger();
    R.selfExtracting_ = Settings.value(12).toBool();
    Job.requestPassword_ = Settings.value(8).toBool();
    Job.sources_ = std::move(Sources);
    auto Creator = std::ranges::find_if(Catalog.creators_, [&](const auto& Item) {
        return Item.available_ && std::ranges::any_of(Item.descriptor_.formats_,
            [&](const auto& Format) { return Format.format_ == R.format_; });
    });
    if (Creator == Catalog.creators_.end()) return denied();
    Job.creator_ = *Creator;
    Job.creator_.options_.passwordPrompt_ = {};
    R.creator_ = Creator->descriptor_;
    if (R.creator_.kind_ == ArchiveCreatorKind::BuiltinSevenZip) {
        SevenZipCreateSettings S;
        S.level_ = unsigned(Settings.value(1).toInteger(5));
        S.method_ = SevenZipMethod(Settings.value(2).toInteger(R.format_ == "zipx" ? int(SevenZipMethod::PerFile) : 0));
        if (Settings.contains(3)) S.dictionaryBytes_ = Settings.value(3).toInteger();
        if (Settings.contains(4)) S.wordSize_ = unsigned(Settings.value(4).toInteger());
        if (Settings.contains(5)) S.threads_ = unsigned(Settings.value(5).toInteger());
        S.solid_ = ArchiveSolidMode(Settings.value(6).toInteger(R.format_ == "7z" ? 1 : 0));
        if (Settings.contains(7)) S.solidBlockBytes_ = Settings.value(7).toInteger();
        S.encrypt_ = Job.requestPassword_;
        S.encryptHeaders_ = Settings.value(9).toBool();
        S.verifyContents_ = Settings.value(10).toBool(true);
        if (S.encryptHeaders_ && R.format_ != "7z") return denied();
        R.settings_ = S;
    } else if (R.creator_.kind_ == ArchiveCreatorKind::BuiltinIso) {
        IsoCreateSettings S;
        S.profile_ = IsoCreateProfile(Settings.value(15).toInteger(2));
        if (Settings.contains(16)) S.volumeLabel_ = Settings.value(16).toString().toStdString();
        S.shareDuplicateContents_ = Settings.value(17).toBool();
        S.maxImageBytes_ = Settings.value(18).toInteger();
        S.preserveEntryTimes_ = Settings.value(19).toBool(true);
        S.verifyContents_ = Settings.value(10).toBool(true);
        R.settings_ = S;
    } else R.settings_ = ExternalArchiveCreateSettings{Job.requestPassword_, Settings.value(9).toBool(), false};
    return archive::PrepareCreation(std::move(Job), Context);
}

// Tries what is known before the question goes to the other PC.
struct AnsweredTask final : IJobTask
{
    std::unique_ptr<IJobTask> inner_;
    PasswordPrompt answers_;

    JobStep Advance(JobStepContext Context) override
    {
        AnswerArchivePasswords(Context.operation_, answers_);
        return inner_->Advance(std::move(Context));
    }
    CompletedEffects TakeCompletedEffects() override { return inner_->TakeCompletedEffects(); }
    std::vector<storage::Error> Finalize(JobState State) override
    {
        inner_->finalizeProgress_ = finalizeProgress_;
        return inner_->Finalize(State);
    }
};

Result<PreparedJob> answered(Result<PreparedJob> Job, const PasswordPrompt& Answers)
{
    if (!Job.HasValue()) return Job;
    auto Task = std::make_unique<AnsweredTask>();
    Task->inner_ = std::move(Job.Value().task_);
    Task->answers_ = Answers;
    Job.Value().task_ = std::move(Task);
    return Job;
}

Result<PreparedJob> prepare(const ArchiveCatalog& Catalog, const Principal& Who,
    const std::shared_ptr<policy::Authority>& Auth, policy::Checked& Bound)
{
    const auto& Spec = Bound.spec_;
    const bool Remove = Spec.op_ == "removeArchive", Add = Spec.op_ == "addArchive";
    const bool Taking = Add && Spec.options_.value(18).toBool();
    OperationContext Context;
    Context.stopToken_ = Bound.stop_;
    auto Reader = MakeNativeReadProvider(LocatorKind::Local);
    auto Writer = MakeNativeWritableStorage(LocatorKind::Local, Reader);
    auto Choice = Spec.options_.value(6).toString();
    auto Conflict = Choice == "replace" ? ConflictPolicy::Replace : Choice == "number" ? ConflictPolicy::Number :
        Choice == "skip" ? ConflictPolicy::Skip : ConflictPolicy::Ask;
    Locator Target{LocatorKind::Local};
    if (Bound.destination_) {
        auto& Destination = *Bound.destination_;
        Target.root_ = local(Destination).toStdString();
        if (Destination.object_ && !Destination.directory_) {
            if (Destination.held_.empty() || Destination.held_.back().value_ != Destination.object_
                || paths::identity(Destination.object_, nullptr, true).isEmpty()) return denied();
            // Native publication reopens the leaf with DELETE. Keep all parents pinned.
            Destination.held_.pop_back();
            Destination.object_ = nullptr;
        }
    }
    std::vector<OperationSource> Sources;
    ExtractRequest Extract;
    std::set<std::string> Seen;
    // Adding reads members of another archive on this PC, or of the archive itself, without unpacking them first.
    std::vector<std::pair<Locator, bool>> Members;
    const auto Release = [](policy::Resolved& Source) {
        if (Source.held_.empty() || Source.held_.back().value_ != Source.object_) return false;
        Source.held_.pop_back();
        Source.object_ = nullptr;
        Source.actual_.truncate(Source.actual_.lastIndexOf('\\') + 1);
        return !Source.actual_.isEmpty();
    };
    for (auto& Source : Bound.sources_) {
        if (Source.hops_.size() > 1 || paths::identity(Source.object_, nullptr, true).isEmpty()) return denied();
        if (Remove) {
            if (!Release(Source)) return denied();
            continue;
        }
        Locator At{LocatorKind::Local, local(Source).toStdString()};
        if (Add && !Source.hops_.isEmpty()) {
            if (Source.directory_) return denied();
            const bool Same = At.root_ == Target.root_;
            if ((!Same && Taking) || (Same && !Release(Source))) return denied();
            Members.push_back({{LocatorKind::Archive, At.root_, {{"wcx", "/" + Source.hops_.front().toStdString()}}}, Same});
            continue;
        }
        if (Spec.op_ == "extract") {
            if (Source.directory_) return denied();
            if (!Source.hops_.isEmpty()) {
                if (Seen.contains(At.root_) && !Extract.members_.contains(At.root_)) return denied();
                Extract.members_[At.root_].push_back(Source.hops_.front().toStdString());
            } else if (Extract.members_.contains(At.root_)) return denied();
            if (!Seen.insert(At.root_).second) continue;
        }
        auto File = Reader->Resolve(At, Context).get();
        if (!File.HasValue()) return File.Failure();
        if (File.Value().attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) return denied();
        Sources.push_back({std::move(File.Value()), Reader, Writer});
        // The mover reopens each source for DELETE and compares the captured revision.
        if (Taking && !Release(Source)) return denied();
    }
    if (!Bound.stage_.isEmpty()) {
        auto Cursor = Reader->Enumerate({LocatorKind::Local, Bound.stage_.toStdString()}, Context).get();
        if (!Cursor.HasValue()) return Cursor.Failure();
        for (bool End = false; !End;) {
            auto Page = Cursor.Value()->Next(256, Context).get();
            if (!Page.HasValue()) return Page.Failure();
            for (const auto& Item : Page.Value().entries_) {
                if (Item.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT) return denied();
                auto File = Reader->Resolve(Item.locator_, Context).get();
                if (!File.HasValue()) return File.Failure();
                Sources.push_back({std::move(File.Value()), Reader, Writer});
            }
            End = Page.Value().end_;
        }
        if (Sources.empty()) return denied();
    }
    if (Spec.op_ == "createArchive") return create(Catalog, Spec, Target, std::move(Sources), Context);
    if (Spec.op_ == "extract") {
        Extract.archives_ = std::move(Sources);
        Extract.destination_ = Target;
        Extract.writer_ = Writer;
        Extract.conflict_ = Conflict;
        Extract.preservePaths_ = Spec.options_.value(11).toBool(true);
        Extract.separateFolders_ = Spec.options_.value(12).toBool();
        Extract.includePattern_ = Spec.options_.value(13).toString("*.*").toStdString();
        Extract.preserveTime_ = Spec.options_.value(8).toBool(true);
        Extract.saved_ = answers(Catalog, Who, *Auth, {});
        Extract.readers_ = [Catalog, Answers = Extract.saved_](const EntrySnapshot& Source) {
            std::vector<std::shared_ptr<IStorageProvider>> Results;
            auto Backend = backend(Catalog, QString::fromStdString(Source.locator_.root_), false, Answers);
            Locator Root{LocatorKind::Archive, Source.locator_.root_, {{"wcx", "/"}}};
            if (Backend) Results.push_back(MakeWcxReadProvider({}, Root, {}, std::move(Backend)));
            return Results;
        };
        return PrepareExtract(std::move(Extract), Context);
    }
    if (!Add && !Remove) return denied();
    if (Remove) Target.root_ = local(Bound.sources_.front()).toStdString();
    // The rewrite reads a temporary copy, whose name means nothing to the user.
    const auto Answers = answers(Catalog, Who, *Auth, QString::fromStdString(Target.root_));
    auto Backend = backend(Catalog, QString::fromStdString(Target.root_), true, Answers);
    if (!Backend) return denied();
    ArchiveOperationRequest Change;
    Change.archive_ = {LocatorKind::Archive, Target.root_, {{"wcx", "/"}}};
    Change.destination_ = Change.archive_;
    if (Add && !Bound.destination_->hops_.isEmpty())
        Change.destination_.nesting_.back().entry_ = "/" + Bound.destination_->hops_.front().toStdString();
    Change.reader_ = MakeWcxReadProvider({}, Change.archive_, {}, Backend);
    Change.conflict_ = Conflict;
    Change.confirmDelete_ = false;
    if (Remove) {
        Change.operation_ = FileOperation::Delete;
        for (const auto& Source : Bound.sources_) {
            if (Source.hops_.size() != 1 || local(Source).toStdString() != Target.root_) return denied();
            auto At = Change.archive_;
            At.nesting_.back().entry_ = "/" + Source.hops_.front().toStdString();
            auto File = Change.reader_->Resolve(At, Context).get();
            if (!File.HasValue()) return File.Failure();
            Sources.push_back({std::move(File.Value()), Change.reader_, {}});
        }
    }
    std::map<std::string, std::shared_ptr<IStorageProvider>> Others;
    for (const auto& [At, Same] : Members) {
        auto& From = Same ? Change.reader_ : Others[At.root_];
        if (!From) {
            auto Other = backend(Catalog, QString::fromStdString(At.root_), false, Answers);
            if (!Other) return denied();
            From = MakeWcxReadProvider({}, {LocatorKind::Archive, At.root_, {{"wcx", "/"}}}, {}, std::move(Other));
        }
        auto File = From->Resolve(At, Context).get();
        if (!File.HasValue()) return File.Failure();
        if (File.Value().locator_ != At || (File.Value().attributes_ & FILE_ATTRIBUTE_REPARSE_POINT)) return denied();
        Sources.push_back({std::move(File.Value()), From, {}});
    }
    Change.begin_ = [Backend, Writer, Root = Change.archive_, Mounted = Change.reader_](OperationContext C) {
        return BeginWcxMutation({}, Root, Mounted, {}, {}, C, Writer, Backend);
    };
    if (Taking && Members.empty()) {
        MoveOperationRequest Move;
        for (auto& Source : Sources) Move.sources_.push_back(std::move(Source.entry_));
        Move.sourceReader_ = Reader;
        Move.sourceWriter_ = Writer;
        Move.destination_ = Change.destination_;
        Move.destinationArchive_ = ArchiveMoveEndpoint{Change.archive_, Change.reader_, Change.begin_, Change.limits_};
        Move.conflict_ = Conflict;
        return answered(PrepareMoveOperation(std::move(Move), Context), Answers);
    }
    if (Taking) {
        if (Members.size() != Sources.size()) return denied();
        Change.operation_ = FileOperation::Move;
    }
    Change.sources_ = std::move(Sources);
    return answered(PrepareArchiveOperation(std::move(Change), Context), Answers);
}
}

ArchiveCursor ListArchives(ArchiveCatalog Catalog)
{
    return [Catalog = std::move(Catalog)](const Principal& Who, const policy::Authority& Auth, const policy::Resolved& File,
        const QStringList& Hops, OperationContext Context) {
        const auto Answers = answers(Catalog, Who, Auth, local(File));
        WcxBackends Parents;
        auto Name = File.actual_;
        for (qsizetype I = 0; I < Hops.size(); ++I) {
            auto Backend = backend(Catalog, Name, false, Answers);
            if (!Backend) break;
            if (I + 1 == Hops.size()) return WcxListing(File, Hops, Context, {}, Backend, std::move(Parents));
            Parents.push_back(std::move(Backend));
            Name = Hops[I];
        }
        return std::unique_ptr<IEntryCursor>{};
    };
}

void EnableArchives(Jobs& Tasks, Browse& Files, ArchiveCatalog Catalog)
{
    Files.SetVault(Catalog.vault_);
    Files.SetMembers([Catalog](const Principal& Who, const policy::Authority& Auth, const policy::Resolved& File,
        storage::Locator& At) -> std::shared_ptr<storage::IStorageProvider> {
        if (File.directory_ || File.hops_.size() != 1 || paths::identity(File.object_, nullptr, true).isEmpty()) return {};
        auto Name = local(File);
        auto Backend = backend(Catalog, Name, false, answers(Catalog, Who, Auth, Name));
        if (!Backend) return {};
        At = {storage::LocatorKind::Archive, Name.toStdString(), {{"wcx", "/" + File.hops_.front().toStdString()}}};
        auto Root = At;
        Root.nesting_.back().entry_ = "/";
        return storage::MakeWcxReadProvider({}, Root, {}, Backend);
    });
    Tasks.SetArchives([Catalog = std::move(Catalog)](const Principal& Who,
        const std::shared_ptr<policy::Authority>& Auth, policy::Checked& Checked) {
        return prepare(Catalog, Who, Auth, Checked);
    });
}
}