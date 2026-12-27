#include "stdafx.h"
#include "archiveExtractJob.hpp"
#include "commonLibs/operations/providerInteractionTask.hpp"
#include "commonLibs/operations/directoryPreparation.hpp"
#include "commonLibs/plugins/archiveVolumeNames.hpp"
#include "commonLibs/operations/remotePath.hpp"
#include "nativeWritableStorage.hpp"
#include "storageProviders.hpp"
#include "scratchSession.hpp"
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QHash>
#include <QSet>
#include <QDir>
#include <QFileInfo>

namespace hc::operations {
using namespace storage;
namespace {
JobLanes ArchiveInputs(const Locator& At) {
    JobLanes Lanes;
    if (At.kind_ == LocatorKind::Plugin) {
        Lanes.writes_.push_back(FileOperationLane(At));
        return Lanes;
    }
    Lanes.reads_.push_back(FileOperationLane(At));
    const QFileInfo File(QString::fromStdString(At.root_));
    const auto Name = File.fileName();
    const auto Volume = hc::plugins::ParseArchiveVolumeName(Name);
    const auto AddPrefix = [&](const QString& Prefix) {
        Lanes.reads_.push_back("digits:" + FileOperationPath(File.dir().filePath(Prefix).toStdString()));
    };
    const auto AddRar = [&](const QString& Stem) {
        // Old RAR increments r00 through zNN after the .rar member.
        for (QChar Letter = 'r'; Letter <= QChar('z'); Letter = QChar(Letter.unicode() + 1))
            AddPrefix(Stem + '.' + Letter);
    };
    const auto Extension = File.suffix().toLower();
    const auto Stem = File.completeBaseName();
    using Kind = hc::plugins::ArchiveVolumeKind;
    for (const auto& Anchor : {Volume.firstName_, Volume.alternateName_}) {
        if (!Anchor.isEmpty()) Lanes.reads_.push_back("path:" + FileOperationPath(File.dir().filePath(Anchor).toStdString()));
    }
    if (Volume.kind_ == Kind::Numbered) {
        AddPrefix(Stem + '.');
    } else if (Volume.kind_ == Kind::Rar && Extension == "rar") {
        AddPrefix(Stem.left(Stem.lastIndexOf(".part", -1, Qt::CaseInsensitive) + 5));
    } else if (Volume.kind_ == Kind::Rar || (Extension == "rar" && !Stem.isEmpty() && !Stem.back().isDigit())) {
        AddRar(Stem);
    } else if (Volume.kind_ == Kind::Zip || Volume.kind_ == Kind::Zipx || Extension == "zip" || Extension == "zipx") {
        AddPrefix(Stem + (Volume.kind_ == Kind::Zipx || Extension == "zipx" ? ".zx" : ".z"));
        if (!Volume.alternateName_.isEmpty()) AddRar(Stem);
    } else if (Extension != "7z" && Extension != "iso") {
        // A provider can request arbitrary siblings (e.g. external MSI cabinets).
        Lanes.reads_ = {FileOperationLane(DirectoryPreparation::ParentOf(At))};
    }
    return Lanes;
}
Result<Locator> ExtractTarget(const ExtractRequest& Request, const EntrySnapshot& Source) {
    auto Target = Request.destination_;
    if (Request.separateFolders_) {
        const auto Name = QFileInfo(QString::fromStdString(Source.name_)).completeBaseName();
        if (Name.isEmpty() || Name == "." || Name == ".." || Name.contains('/') || Name.contains('\\'))
            return Error{ErrorCategory::InvalidRequest, "extract-folder-name"};
        if (RemoteFile(Target)) {
            if (!WindowsLeaf(Name.toStdString())) return Error{ErrorCategory::InvalidRequest, "extract-folder-name"};
            Target.root_ += "/" + RemoteComponent(Name.toStdString());
        } else Target.root_ = QDir(QString::fromStdString(Target.root_)).filePath(Name).toStdString();
    }
    return Target;
}
class EmptyExtract final : public IJobTask {
public:
    JobStep Advance(JobStepContext) override { return JobStep{JobState::Completed}; }
    std::vector<Error> Finalize(JobState) override { return {}; }
};
class ExtractTask final : public IJobTask {
public:
    explicit ExtractTask(ExtractRequest Request) : request_(std::move(Request)) {}
    JobStep Advance(JobStepContext Context) override {
        if (const auto Error = Context.operation_.Check({"archive-extract"})) return failed(*Error);
        if (!origins_.empty() && Context.operation_.interactionStart_) {
            // The question names the archive the user chose, not the copy in a temporary folder.
            Context.operation_.interactionStart_ = [Origins = origins_, Ask = Context.operation_.interactionStart_](
                const ProviderInteractionRequest& Query, const OperationContext& C) {
                const auto Origin = Query.kind_ == ProviderInteractionKind::Password ? Origins.find(FileOperationPath(Query.subject_)) : Origins.end();
                if (Origin == Origins.end()) return Ask(Query, C);
                auto Named = Query;
                Named.subject_ = Origin->second;
                return Ask(Named, C);
            };
        }
        AnswerArchivePasswords(Context.operation_, request_.saved_);
        if (request_.selection_) {
            const auto Count = request_.selection_->Count();
            if (selectionOffset_ < Count) {
                auto Page = request_.selection_->Read(selectionOffset_, 256, Context.operation_);
                if (!Page.HasValue()) return failed(Page.Failure());
                if (Page.Value().entries_.empty() || Page.Value().entries_.size() > 256 || Page.Value().entries_.size() > Count-selectionOffset_
                    || (Page.Value().end_ && selectionOffset_ + Page.Value().entries_.size() != Count)) return failed({ErrorCategory::StaleRevision, "extract-selection-incomplete"});
                for (const auto& Entry : Page.Value().entries_) request_.archives_.push_back({Entry, request_.selection_->Provider(), {}});
                selectionOffset_ += Page.Value().entries_.size(); return JobStep{JobState::Preparing};
            }
            request_.selection_.reset();
        }
        // 서버와 다른 PC의 압축 파일은 이 PC로 받은 뒤 푼다.
        if (!received_ && (RemoteFile(request_.sourceRoot_) || request_.sourceRoot_.root_.starts_with("hc://"))) return receive(std::move(Context));
        if (!protectedPaths_) {
            auto Paths = std::make_shared<std::set<std::string>>();
            for (const auto& Input : request_.archives_) {
                if (!Input.reader_ || (!Input.entry_.hints_.contains("virtualArchiveRoot") && (Input.entry_.directory_
                    || (Input.entry_.locator_.kind_ != LocatorKind::Local && Input.entry_.locator_.kind_ != LocatorKind::Smb))))
                    return failed({ErrorCategory::Unsupported, "extract-native-archive-file-required"});
                Paths->insert(FileOperationLane(Input.entry_.locator_));
            }
            protectedPaths_ = std::move(Paths);
        }
        if (archive_ == request_.archives_.size()) return JobStep{JobState::Completed};
        const auto& Source = request_.archives_[archive_];
        if (!inputs_) {
            inputs_ = ArchiveInputs(Source.entry_.locator_);
            if (!received_ && request_.sourceRoot_.kind_ == LocatorKind::Plugin)
                inputs_->writes_.push_back(FileOperationLane(request_.sourceRoot_));
            JobStep Step{JobState::Preparing};
            Step.nextLanes_ = *inputs_;
            return Step;
        }
        if (inner_) {
            auto Step = inner_->Advance(Context);
            if (Step.nextLanes_) addInputs(*Step.nextLanes_);
            if (Step.narrowedWrites_) Step.narrowedWrites_->insert(Step.narrowedWrites_->end(), inputs_->writes_.begin(), inputs_->writes_.end());
            currentItems_ += Step.items_.size();
            if (Step.replaceItem_) *Step.replaceItem_ += itemOffset_;
            else if (Step.item_) ++currentItems_;
            if (Step.progress_) {
                currentBytes_ = Step.progress_->bytesDone_; Step.progress_->bytesDone_ += bytesOffset_;
                // Each archive is planned independently; the final batch total
                // is unknown until all archive contents have been enumerated.
                if (request_.archives_.size()>1) { Step.progress_->bytesTotal_.reset(); Step.progress_->plannedItems_.reset(); }
            }
            if (Step.next_ == JobState::Completed) {
                auto Errors = inner_->Finalize(JobState::Completed); inner_.reset();
                if (!Errors.empty()) { cleanup_.insert(cleanup_.end(), Errors.begin(), Errors.end()); return failed({ErrorCategory::Unavailable, "extract-cleanup-incomplete"}); }
                itemOffset_ += currentItems_; currentItems_ = 0; bytesOffset_ += currentBytes_; currentBytes_ = 0;
                ++archive_; cursor_.reset(); reader_.reset(); pin_.reset(); entries_.clear(); inputs_.reset();
                Step.next_ = JobState::Preparing;
                Step.nextLanes_.emplace();
            }
            return Step;
        }
        if (!reader_) {
            if (Source.entry_.hints_.contains("virtualArchiveRoot")) {
                auto Fresh = Source.reader_->Stat(Source.entry_.id_, Context.operation_).get();
                if (!Fresh.HasValue()) return failed(Fresh.Failure());
            } else {
                auto Pinned = Context.operation_; Pinned.denyConcurrentMutation_ = true;
                auto Id = Source.entry_.id_;
                const auto Listing = Source.entry_.hints_.find("nativeListingRevision");
                if (!Id.revision_ && Listing != Source.entry_.hints_.end()) Id.revision_ = ResourceRevision{Listing->second};
                auto Opened = Source.reader_->OpenRead(std::move(Id), Pinned).get();
                if (!Opened.HasValue()) return failed(Opened.Failure());
                pin_ = std::move(Opened.Value());
            }
            const auto Candidates = request_.readers_(Source.entry_);
            if (Candidates.empty()) return failed({ErrorCategory::Unsupported, "extract-no-configured-plugin: " + Source.entry_.name_});
            Error Last{ErrorCategory::Unsupported, "extract-cannot-open"};
            root_ = Source.entry_.hints_.contains("virtualArchiveRoot") ? Source.entry_.locator_ : Locator{LocatorKind::Archive, Source.entry_.locator_.root_, {{"wcx", "/"}}};
            for (const auto& Candidate : Candidates) {
                auto Opened = Candidate->Enumerate(root_, Context.operation_).get();
                if (Opened.HasValue()) { reader_ = Candidate; cursor_ = std::move(Opened.Value()); break; }
                Last = Opened.Failure();
                if (Last.category_ == ErrorCategory::Cancelled || Last.category_ == ErrorCategory::AccessDenied) break;
            }
            if (!reader_) return failed(Last);
            auto Target = ExtractTarget(request_, Source.entry_);
            if (!Target.HasValue()) return failed(Target.Failure());
            target_ = std::move(Target.Value());
            return JobStep{JobState::Preparing};
        }
        auto Selected = request_.members_.find(Source.entry_.locator_.root_);
        if (!listed_ && Selected != request_.members_.end()) {
            auto At = root_;
            for (const auto& Name : Selected->second) {
                At.nesting_.back().entry_ = "/" + Name;
                auto Item = reader_->Resolve(At, Context.operation_).get();
                if (!Item.HasValue()) return failed(Item.Failure());
                if (Item.Value().locator_ != At || (Item.Value().attributes_ & 0x400)
                    || Item.Value().hints_.contains("virtualArchiveRoot"))
                    return failed({ErrorCategory::AccessDenied, "extract-unsafe-member"});
                entries_.push_back({std::move(Item.Value()), reader_, {}});
            }
            if (entries_.empty()) return failed({ErrorCategory::InvalidRequest, "extract-empty-selection"});
            listed_ = true;
        }
        if (!listed_) {
            auto Page = cursor_->Next(256, Context.operation_).get(); if (!Page.HasValue()) return failed(Page.Failure());
            if (entries_.size() + Page.Value().entries_.size() > Context.operation_.EnumerationLimit()) return failed({ErrorCategory::BudgetExceeded, "extract-entry-budget"});
            if (Page.Value().entries_.empty() && !Page.Value().end_) return failed({ErrorCategory::Unavailable, "extract-list-no-progress"});
            for (const auto& Entry : Page.Value().entries_)
                if (!Entry.hints_.contains("virtualArchiveRoot")) entries_.push_back({Entry, reader_, {}});
            listed_ = Page.Value().end_; return JobStep{JobState::Preparing};
        }
        JobStep Step{JobState::Running};
        cursor_.reset();
        if (entries_.empty()) {
            inner_ = std::make_unique<DirectoryPreparation>(target_, request_.writer_, std::make_unique<EmptyExtract>(), std::make_shared<JobLanes>());
        }
        else {
            FileOperationRequest Copy; Copy.sources_ = std::move(entries_); Copy.destination_ = target_; Copy.destinationWriter_ = request_.writer_;
            Copy.copyOptions_.metadata_ = request_.preserveTime_;
            Copy.destinationName_ = request_.destinationName_; Copy.copyOptions_.verify_ = request_.verify_;
            Copy.bytesPerSecondLimit_ = request_.bytesPerSecondLimit_;
            Copy.preservePaths_ = request_.preservePaths_; Copy.includePattern_ = request_.includePattern_;
            Copy.protectedInputPaths_ = protectedPaths_;
            Copy.conflict_ = request_.conflict_; Copy.createParents_ = true; Copy.elevation_ = request_.elevation_; Copy.maxEntries_ = Context.operation_.EnumerationLimit();
            auto Prepared = PrepareFileOperation(std::move(Copy), Context.operation_); if (!Prepared.HasValue()) return failed(Prepared.Failure());
            Step.nextLanes_ = TakeJobLanes(Prepared.Value().request_);
            addInputs(*Step.nextLanes_);
            inner_ = std::move(Prepared.Value().task_);
        }
        listed_ = false; return Step;
    }
    std::vector<Error> Finalize(JobState State) override {
        if (inner_) { auto Errors = inner_->Finalize(State); cleanup_.insert(cleanup_.end(), Errors.begin(), Errors.end()); inner_.reset(); }
        cursor_.reset(); reader_.reset(); pin_.reset(); entries_.clear();
        if (stage_ && !stage_->remove()) cleanup_.push_back({ErrorCategory::Unavailable, "archive-create-staging-cleanup"});
        stage_.reset(); return cleanup_;
    }
private:
    JobStep failed(Error Error) { JobStep Step{JobState::Failed}; Step.error_ = std::move(Error); return Step; }
    // 서버에는 대소문자만 다른 파일이 함께 있을 수 있다. 조각을 찾을 때는 확장자의 대소문자만 무시한다.
    static QString fold(const QString& Name, bool Server) {
        const auto Dot = Server ? Name.lastIndexOf('.') : 0;
        return Dot < 0 ? Name : Name.left(Dot) + Name.mid(Dot).toCaseFolded();
    }
    // 한 번에 고른 조각은 한 세트로 묶는다. 다른 압축 파일의 조각은 받지 않는다.
    static QString volumeKey(const QString& Name, bool Server) {
        const auto Volume = plugins::ParseArchiveVolumeName(Name);
        return fold(Volume.firstName_.isEmpty() ? Name : Volume.firstName_, Server);
    }
    JobStep receive(JobStepContext Context) {
        if (!stage_) {
            auto& Archives = request_.archives_;
            if (Archives.empty() || !Archives.front().reader_) return failed({ErrorCategory::InvalidRequest, "extract-empty-selection"});
            auto Reader = Archives.front().reader_;
            if (request_.sourceRoot_.kind_ == LocatorKind::Archive) {
                auto Outer = request_.sourceRoot_;
                Outer.kind_ = LocatorKind::Plugin; Outer.nesting_.clear();
                auto Source = Reader->Resolve(Outer, Context.operation_).get();
                if (!Source.HasValue()) return failed(Source.Failure());
                for (const auto& Item : Archives) {
                    const auto& At = Item.entry_.locator_;
                    if (At.root_ != Outer.root_ || At.nesting_.size() != 1)
                        return failed({ErrorCategory::Unsupported, "extract-unsafe-member"});
                    if (Item.entry_.hints_.contains("virtualArchiveRoot")) continue;
                    if (Item.entry_.id_.revision_ != Source.Value().id_.revision_)
                        return failed({ErrorCategory::StaleRevision, "save.changed"});
                    request_.members_[Outer.root_].push_back(At.nesting_.front().entry_);
                }
                Archives = {{std::move(Source.Value()), Reader, {}}};
            }
            stage_ = std::make_unique<QTemporaryDir>(scratch::Session::Current().Template("archive-extract"));
            if (!stage_->isValid()) return failed({ErrorCategory::Unavailable, "archive-create-staging-directory"});
            // 세트마다 번호를 붙인다. 서버에서 받은 세트는 번호 폴더에 따로 두어, 이 PC에서 쓸 수 있게 바꾼 이름이 겹치지 않게 한다.
            const bool Server = Sftp(Archives.front().entry_.locator_);
            QHash<QString, qsizetype> Sets;
            std::vector<QString> Keys;
            const auto Place = [&](OperationSource& Source, const QString& Key) {
                if (!Server) return;
                Source.relativeParent_ = std::to_string(Sets.value(Key));
                Source.targetName_ = WindowsName(Source.entry_.name_);
            };
            QSet<QString> Seen;
            bool Siblings = false;
            for (auto& Source : Archives) {
                const auto& E = Source.entry_;
                if (Server && (E.attributes_ & 0x400)) return failed({ErrorCategory::Unsupported, "reparse-entry-denied"});
                if (E.directory_ || !RemoteFile(E.locator_) || (E.attributes_ & 0x400) || (!Server && !WindowsLeaf(E.name_)))
                    return failed({ErrorCategory::InvalidRequest, "extract-native-archive-file-required"});
                const auto Name = QString::fromStdString(E.name_);
                // x.zip과 x.ZIP은 서로 다른 압축 파일이다.
                const auto Key = Seen.contains(fold(Name, Server)) ? Name : volumeKey(Name, Server);
                Seen.insert(fold(Name, Server));
                const auto Kind = Key.toCaseFolded();
                Siblings |= plugins::IsArchiveVolumeName(Name) || Kind.endsWith(".zip") || Kind.endsWith(".zipx") || Kind.endsWith(".rar");
                if (!Sets.contains(Key)) Sets.insert(Key, Sets.size());
                Keys.push_back(Key);
                Place(Source, Key);
            }
            FileOperationRequest Copy;
            Copy.sources_ = Archives;
            Copy.bytesPerSecondLimit_ = request_.bytesPerSecondLimit_;
            if (Siblings) {
                const auto Folder = DirectoryPreparation::ParentOf(Archives.front().entry_.locator_);
                auto Cursor = Reader->Enumerate(Folder, Context.operation_).get();
                if (!Cursor.HasValue()) return failed(Cursor.Failure());
                for (;;) {
                    auto Page = Cursor.Value()->Next(256, Context.operation_).get();
                    if (!Page.HasValue()) return failed(Page.Failure());
                    for (auto& E : Page.Value().entries_) {
                        const auto Name = fold(QString::fromStdString(E.name_), Server);
                        if (E.directory_ || Seen.contains(Name)) continue;
                        const auto Volume = plugins::ParseArchiveVolumeName(Name);
                        auto Key = volumeKey(Name, Server);
                        if (!Sets.contains(Key)) Key = Volume.alternateName_.isEmpty() ? QString() : fold(Volume.alternateName_, Server);
                        if (!Sets.contains(Key)) continue;
                        if ((E.attributes_ & 0x400) || (!Server && !WindowsLeaf(E.name_)) || Copy.sources_.size() >= Context.operation_.EnumerationLimit())
                            return failed({ErrorCategory::InvalidRequest, "extract-unsafe-member"});
                        Seen.insert(Name);
                        Copy.sources_.push_back({std::move(E), Reader, {}});
                        Place(Copy.sources_.back(), Key);
                    }
                    if (Page.Value().end_) break;
                    if (Page.Value().entries_.empty()) return failed({ErrorCategory::Unavailable, "extract-list-no-progress"});
                }
                QSet<QString> Kept;
                std::size_t At = 0;
                std::erase_if(Archives, [&](const auto&) {
                    const auto& Key = Keys[At++];
                    if (Kept.contains(Key)) return true;
                    Kept.insert(Key); return false;
                });
            }
            auto Free = QStorageInfo(stage_->path()).bytesAvailable();
            for (const auto& Input : Copy.sources_) {
                if (Free < 0 || Input.entry_.size_ > uint64_t(Free)) return failed({ErrorCategory::Unavailable, "win32:112"});
                Free -= qint64(Input.entry_.size_);
            }
            Copy.destination_ = {LocatorKind::Local, stage_->path().toStdString()};
            Copy.destinationWriter_ = MakeNativeWritableStorage(LocatorKind::Local, MakeNativeReadProvider(LocatorKind::Local));
            auto Prepared = PrepareFileOperation(std::move(Copy), Context.operation_);
            if (!Prepared.HasValue()) return failed(Prepared.Failure());
            inner_ = std::move(Prepared.Value().task_);
            JobStep Start{JobState::Preparing};
            Start.nextLanes_ = TakeJobLanes(Prepared.Value().request_);
            return Start;
        }
        Context.operation_.writeCheckpoint_ = {};
        auto Step = inner_->Advance(Context);
        // 받는 동안 쓰는 임시 폴더 대신 사용자가 고른 폴더를 보인다.
        if (Step.progress_) Step.progress_->destination_ = Serialize(request_.destination_);
        if (Step.next_ == JobState::Failed || Step.next_ == JobState::Cancelled) return Step;
        const auto Incomplete = [](const auto& Item) { return Item.status_ != ItemOutcome::Status::Completed; };
        if ((Step.item_ && Incomplete(*Step.item_)) || std::ranges::any_of(Step.items_, Incomplete))
            return failed({ErrorCategory::Unavailable, "extract-selection-incomplete"});
        Step.items_.clear(); Step.item_.reset(); Step.replaceItem_.reset();
        if (Step.next_ != JobState::Completed) return Step;
        auto Errors = inner_->Finalize(JobState::Completed);
        inner_.reset();
        if (!Errors.empty()) return failed(Errors.front());
        auto Reader = MakeNativeReadProvider(LocatorKind::Local);
        for (auto& Input : request_.archives_) {
            const auto Name = QString::fromStdString(Input.targetName_.empty() ? Input.entry_.name_ : Input.relativeParent_ + '/' + Input.targetName_);
            const auto Path = stage_->filePath(Name).toStdString();
            auto Local = Reader->Resolve({LocatorKind::Local, Path}, Context.operation_).get();
            if (!Local.HasValue()) return failed(Local.Failure());
            if (auto Members = request_.members_.extract(Input.entry_.locator_.root_); !Members.empty()) {
                Members.key() = Path;
                request_.members_.insert(std::move(Members));
            }
            origins_[FileOperationPath(Path)] = Input.entry_.locator_.root_;
            Input = {std::move(Local.Value()), Reader, {}};
        }
        received_ = true;
        Step.next_ = JobState::Preparing;
        Step.nextLanes_.emplace();
        return Step;
    }
    std::unique_ptr<QTemporaryDir> stage_;
    bool received_ = false;
    std::map<std::string, std::string> origins_;
    ExtractRequest request_;
    void addInputs(JobLanes& Lanes) const {
        Lanes.reads_ = inputs_->reads_; // The inner copy reads members of this same archive.
        Lanes.writes_.insert(Lanes.writes_.end(), inputs_->writes_.begin(), inputs_->writes_.end());
    }
    std::shared_ptr<const std::set<std::string>> protectedPaths_;
    std::optional<JobLanes> inputs_;
    std::shared_ptr<IReadStream> pin_;
    std::shared_ptr<IStorageProvider> reader_;
    std::unique_ptr<IEntryCursor> cursor_;
    std::vector<OperationSource> entries_;
    std::unique_ptr<IJobTask> inner_;
    Locator root_, target_;
    std::vector<Error> cleanup_;
    std::size_t archive_ = 0, itemOffset_ = 0, currentItems_ = 0;
    std::uint64_t selectionOffset_ = 0, bytesOffset_ = 0, currentBytes_ = 0;
    bool listed_ = false;
};
}
void AnswerArchivePasswords(OperationContext& Context, const PasswordPrompt& Saved) {
    if (!Saved || !Context.interactionStart_) return;
    Context.interactionStart_ = [Saved, Ask = Context.interactionStart_](const ProviderInteractionRequest& Query, const OperationContext& C) {
        if (Query.kind_ == ProviderInteractionKind::Password) {
            auto Candidate = Saved(Query.subject_, Query.attempt_, C);
            if (Candidate.HasValue())
                return Ready<ProviderInteractionReply>(ProviderInteractionReply{true, std::move(Candidate.Value())});
        }
        return Ask(Query, C);
    };
}
Result<PreparedJob> PrepareExtract(ExtractRequest Request, OperationContext Context) {
    if (!IsValidCopyPattern(Request.includePattern_) || !Request.writer_ || !Request.readers_ || (Request.archives_.empty() && !Request.selection_)
        || (Request.selection_ && (!Request.selection_->Provider() || !Request.selection_->Count() || !Request.archives_.empty()))
        || (!RemoteFile(Request.destination_)
            && ((Request.destination_.kind_ != LocatorKind::Local && Request.destination_.kind_ != LocatorKind::Smb)
                || !QDir::isAbsolutePath(QString::fromStdString(Request.destination_.root_))))) return Error{ErrorCategory::InvalidRequest, "invalid-extract-request"};
    PreparedJob Out; Out.request_.operation_ = Context; Out.request_.maxItemResults_ = Context.EnumerationLimit();
    Out.request_.metadata_ = {QObject::tr("파일 압축 해제").toStdString(), Request.sourceRoot_.root_, Request.destination_.root_, Request.separateFolders_ ? "extract; separate-folders" : "extract; shared-folder"};
    Out.request_.metadata_.kind_ = JobKind::Extract;
    if (Request.sourceRoot_.kind_ == LocatorKind::Plugin)
        Out.request_.resourceLanes_.push_back(FileOperationLane(Request.sourceRoot_));
    Out.task_ = std::make_unique<ProviderInteractionTask>(std::make_unique<ExtractTask>(std::move(Request)), QObject::tr("압축 내용을 준비·해독하는 중…").toStdString()); return Out;
}
}
