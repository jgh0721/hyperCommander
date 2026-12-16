#include "stdafx.h"
#include "planExecutor.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "ruleScope.hpp"
#include "UniqueLibs/jobs/fileJobService.hpp"
#include "UniqueLibs/meta/safeTagWriter.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/storageProviders.hpp"
/// 공통 라이브러리
#include "commonLibs/operations/fileOperation.hpp"
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QScopeGuard>
#include <mutex>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcPlanExecutor,"hc.rule")

namespace hc::rules
{
    namespace
    {
        using namespace storage;
        using namespace operations;
        using operations::FileOperation;
        using meta::FileKey;
        using meta::RuleRecord;
        using meta::JournalStore;
        using Lock = std::unique_ptr<filetools::Handle>;

        // Reserve a group across the gap between individual scheduler jobs.
        // External races are checked again by the native provider at publication.
        class Reservation
        {
        public:
            bool Acquire(const QList<Item>& Items)
            {
                std::lock_guard Guard(mutex_);
                for (const auto& I : Items) {
                    for (const auto& Path : {I.source_.path_,I.target_}) {
                        if (Path.isEmpty()) continue;
                        const auto Key = Path.toCaseFolded();
                        if (active_.contains(Key)) return false;
                        active_.insert(Key);
                        keys_.insert(Key);
                    }
                }
                return true;
            }
            ~Reservation()
            {
                std::lock_guard Guard(mutex_);
                active_.subtract(keys_);
            }
        private:
            QSet<QString> keys_;
            inline static std::mutex mutex_;
            inline static QSet<QString> active_;
        };

        Locator location(const QString& Path)
        {
            return {Path.startsWith("//") ? LocatorKind::Smb : LocatorKind::Local,Path.toStdString()};
        }
        std::optional<FileKey> current(const QString& Path)
        {
            std::optional<FileKey> Found;
            if (!Scope{}.Inspect(Path,Found)) return {};
            return Found;
        }
        Lock pin(const FileKey& Key)
        {
            auto Handle = std::make_unique<filetools::Handle>(CreateFileW(
                filetools::NativePath(Key.path_).toStdWString().c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
                OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
            if (Handle->value_==INVALID_HANDLE_VALUE || meta::OpenedKey(Handle->value_,Key.path_,Key.idSource_)!=Key) return {};
            return Handle;
        }
        bool canRecycle(const FileKey& Key)
        {
            const auto At = location(Key.path_);
            auto Writer = MakeNativeWritableStorage(At.kind_,MakeNativeReadProvider(At.kind_));
            auto Decision = Writer->Supports(Mutation::Recycle,At,{});
            return Decision.HasValue() && Decision.Value().availability_!=Availability::Unsupported;
        }

        QString waitFor(FileJobService& Jobs, Result<JobHandle> Ticket, std::stop_token Stop)
        {
            if (!Ticket.HasValue()) return QString::fromStdString(Ticket.Failure().code_);
            auto& Job = Ticket.Value();
            while (Job.completion_.wait_for(std::chrono::milliseconds(50))!=std::future_status::ready) {
                auto Info = Jobs.Scheduler().Snapshot(Job.id_);
                if (Stop.stop_requested() || (Info.HasValue() && Info.Value().state_==JobState::WaitingForUser))
                    Jobs.Scheduler().Cancel(Job.id_);
            }
            const auto& Result = Job.completion_.get();
            if (Result.snapshot_.state_!=JobState::Completed)
                return Result.snapshot_.error_ ? QString::fromStdString(Result.snapshot_.error_->code_) : "rule-incomplete";
            for (const auto& Item : Result.items_) if (Item.status_!=ItemOutcome::Status::Completed) return "rule-incomplete";
            return {};
        }

        QString submit(FileJobService& Jobs, const FileKey& Source, const QString& Target, FileOperation Op,
            std::stop_token Stop, bool Trash = false)
        {
            if (Stop.stop_requested()) return "runtime-interrupted";
            const auto At = location(Source.path_);
            auto Reader = MakeNativeReadProvider(At.kind_);
            auto Writer = MakeNativeWritableStorage(At.kind_,Reader);
            Scope Guard;
            auto Selected = Reader->Resolve(At,{}).get();
            if (!Selected.HasValue() || !Guard.Matches(Source)) return "rule-stale";
            FileOperationRequest Request;
            Request.sources_ = {{Selected.Value(),Reader,Writer}};
            Request.operation_ = Op;
            Request.conflict_ = ConflictPolicy::Skip;
            Request.readOnly_ = ReadOnlyPolicy::Skip;
            Request.confirmDelete_ = false;
            if (Op==FileOperation::Delete) {
                Request.deleteMode_ = Trash ? DeleteMode::Recycle : DeleteMode::Permanent;
            } else {
                const QFileInfo To(Target);
                std::optional<FileKey> Existing;
                QByteArray Chain;
                if (!Guard.Inspect(Target,Existing,&Chain) || Existing) return "rule-stale";
                Request.destination_ = location(Op==FileOperation::Rename ? Target : To.absolutePath());
                const auto Kind = Request.destination_.kind_;
                Request.destinationWriter_ = Kind==At.kind_ ? Writer : MakeNativeWritableStorage(Kind,MakeNativeReadProvider(Kind));
                if (Op!=FileOperation::Rename) {
                    Request.approvedDestination_ = DestinationExpectation{};
                    Request.destinationName_ = To.fileName().toStdString();
                    Request.createParents_ = true;
                    Request.copyOptions_.verify_ = true;
                }
            }
            auto Prepared = PrepareFileOperation(std::move(Request));
            if (!Prepared.HasValue()) return QString::fromStdString(Prepared.Failure().code_);
            Prepared.Value().request_.correlationId_="hc.rule.file";
            return waitFor(Jobs,Jobs.Submit(std::move(Prepared.Value())),Stop);
        }

        QString tags(FileJobService& Jobs, const Execution& Run, const QString& Id, int Index,
            const FileKey& Source, const QList<meta::Change>& Changes)
        {
            meta::WriteOptions Options;
            Options.config_ = Run.config_;
            Options.run_ = Id;
            Options.sequence_ = Index;
            Options.recoveryDays_ = 30;
            Options.unattended_ = true;
            Options.rule_ = true;
            Options.stop_ = Run.stop_;
            return waitFor(Jobs,meta::SafeTagWriter::Submit(Jobs,{Source,Changes},Options),Run.stop_);
        }

        ConflictPolicy policy(const QString& Name)
        {
            if (Name=="number") return ConflictPolicy::Number;
            if (Name=="recycleIdentical") return ConflictPolicy::RecycleIdentical;
            if (Name=="replace") return ConflictPolicy::Replace;
            return ConflictPolicy::Skip;
        }

        QString preflight(const Plan& Work, const QList<Item>& Rows, const Execution& Run, Scope& Guard,
            std::vector<Lock>& Pins, bool& Trash)
        {
            const auto Policy = policy(Work.Spec().Conflict(Rows.first().rule_));
            for (const auto& Row : Rows) {
                if (!Work.Current(Row) || !Guard.Matches(Row.source_) ||
                    (!Row.target_.isEmpty() && Guard.Directory(QFileInfo(Row.target_).absolutePath(),true).isEmpty()))
                    return "rule-stale";
                if (!Row.existing_) continue;
                if (Policy==ConflictPolicy::Skip || Policy==ConflictPolicy::Number) return "rule-conflict";
                if (Policy==ConflictPolicy::RecycleIdentical) Trash = true;
            }
            if (!Trash) return {};
            // Every destination must exist and match its own source. Keep each
            // destination pinned read-only through the last recycle operation.
            for (const auto& Row : Rows) {
                if (!Row.existing_ || Row.existing_->rev_.size_!=Row.source_.rev_.size_) return "rule-conflict";
                auto Source = pin(Row.source_), Target = pin(*Row.existing_);
                if (!Source || !Target) return "rule-stale";
                const auto Digest = meta::FileDigest(Source->value_,{},Run.stop_);
                if (Digest.size()!=32 || Digest!=meta::FileDigest(Target->value_,{},Run.stop_)) return "rule-conflict";
                Pins.push_back(std::move(Target));
            }
            for (const auto& Row : Rows) if (!Run.trash_ || !canRecycle(Row.source_)) return "rule-no-trash";
            return {};
        }

        QString database(const Execution& Run) { return QDir(Run.config_).filePath("meta/journal.db"); }
        QString backupPath(const Execution& Run, const RuleRecord& E)
        {
            return QDir(Run.config_).filePath("meta/recovery/"+E.run_+"-"+QString::number(E.seq_)+".rule");
        }

        QString apply(FileJobService& Jobs, const Execution& Run, const Item& Row, RuleRecord& E, bool Trash)
        {
            if (!JournalStore(database(Run)).Record(E)) return "tag-write-journal";
            QString Issue;
            if (Row.action_=="setTags") {
                Issue = tags(Jobs,Run,E.run_,E.seq_,Row.source_,Row.changes_);
            } else if (Trash) {
                Issue = submit(Jobs,Row.source_,{},FileOperation::Delete,Run.stop_,true);
            } else {
                if (Row.existing_) {
                    const auto Backup = backupPath(Run,E);
                    Issue = submit(Jobs,*Row.existing_,Backup,FileOperation::Move,Run.stop_);
                    if (Issue.isEmpty()) {
                        auto Key = current(Backup);
                        if (!Key) return "rule-incomplete";
                        E.backup_ = *Key;
                        E.reason_ = "rule-incomplete";
                        if (!JournalStore(database(Run)).Finish(E)) return "tag-write-journal";
                    }
                }
                if (Issue.isEmpty()) {
                    const auto Op = E.action_=="copy" ? FileOperation::Copy :
                        E.action_=="rename" ? FileOperation::Rename : FileOperation::Move;
                    Issue = submit(Jobs,Row.source_,E.target_,Op,Run.stop_);
                    if (!Issue.isEmpty() && E.backup_.IsValid() &&
                        !submit(Jobs,E.backup_,E.target_,FileOperation::Move,{}).isEmpty()) Issue = "rule-incomplete";
                }
            }
            if (Issue.isEmpty()) {
                const auto After = current(E.target_);
                if (!After) Issue = "rule-incomplete";
                else E.after_ = *After;
            }
            E.reason_ = Issue;
            if (!JournalStore(database(Run)).Finish(E)) return "tag-write-journal";
            return Issue;
        }

        QString reverse(FileJobService& Jobs, const Execution& Run, const RuleRecord& E, const QList<meta::JournalEntry>& Tags)
        {
            if (!E.after_.IsValid()) return E.reason_.isEmpty() ? "rule-incomplete" : E.reason_;
            Scope Guard;
            if (E.after_.path_!=E.target_ || !Guard.Matches(E.after_)) return "rule-stale";
            if (E.backup_.IsValid() && (E.backup_.path_!=backupPath(Run,E) || !Guard.Matches(E.backup_))) return "rule-stale";
            if (E.action_=="setTags") {
                for (const auto& Old : Tags) {
                    if (Old.seq_!=E.seq_ || Old.phase_!=meta::Phase::Done || Old.edit_.expected_.path_!=E.target_) continue;
                    auto Changes = Old.edit_.changes_;
                    for (auto& Change : Changes) Change.before_.swap(Change.values_);
                    return tags(Jobs,Run,QUuid::createUuid().toString(QUuid::WithoutBraces),0,E.after_,Changes);
                }
                return "rule-incomplete";
            }
            QString Issue;
            if (E.action_=="copy") {
                Issue = submit(Jobs,E.after_,{},FileOperation::Delete,Run.stop_);
            } else if (E.action_=="move" || E.action_=="rename" || E.action_=="recycle") {
                if (Guard.Directory(QFileInfo(E.source_.path_).absolutePath()).isEmpty()) return "rule-stale";
                const auto Op = E.action_=="recycle" ? FileOperation::Copy :
                    E.action_=="rename" ? FileOperation::Rename : FileOperation::Move;
                Issue = submit(Jobs,E.after_,E.source_.path_,Op,Run.stop_);
            } else return "rule-incomplete";
            if (Issue.isEmpty() && E.backup_.IsValid())
                Issue = submit(Jobs,E.backup_,E.target_,FileOperation::Move,{});
            return Issue;
        }

        void add(Report& Out, const Execution& Run, int Index, const QString& Issue)
        {
            Out.rows_.append({Index,Issue,Issue.isEmpty()});
            if (Run.progress_) Run.progress_(Out.rows_.last());
        }
    }

    Report Execute(FileJobService& Jobs, const Plan& Work, const QByteArray& Reviewed, Execution Run)
    {
        Report Out{Work.Run(),Work.Check()};
        if (Work.Items().size()>qBound(100,Run.maximum_,5000)) { Out.error_="rule-limit"; return Out; }
        if (Reviewed.isEmpty() || Reviewed!=Work.Hash() || Run.config_.isEmpty()) Out.error_="rule-approval";
        if (!Out.error_.isEmpty()) return Out;
        if (Run.stop_.stop_requested()) { Out.cancelled_=true; return Out; }
        if (!JournalStore(database(Run)).BeginRule(Out.run_)) { Out.error_="tag-write-journal"; return Out; }
        const auto& Entries = Work.Items();
        for (int I=0; I<Entries.size();) {
            if (Run.stop_.stop_requested()) { Out.cancelled_=true; break; }
            const int Start = I;
            QList<Item> Rows;
            do { Rows.append(Entries[I++]); } while (I<Entries.size() && Entries[I].group_==Start);
            if (Rows.first().action_=="skip" || Rows.first().action_=="note") {
                add(Out,Run,Start,"rule-skip");
                continue;
            }
            if (Rows.first().outside_) {
                add(Out,Run,Start,"rule-scope");
                Out.error_="rule-scope";
                return Out;
            }
            Reservation Claims;
            Scope Guard;
            bool Trash = false;
            std::vector<Lock> Pins;
            QString Issue = Claims.Acquire(Rows) ? preflight(Work,Rows,Run,Guard,Pins,Trash) : "rule-conflict";
            for (int J=Start; J<I; ++J) {
                if (Run.stop_.stop_requested()) { Out.cancelled_=true; return Out; }
                const auto& Entry = Entries[J];
                if (Issue.isEmpty() && !Work.Current(Entry)) Issue = "rule-stale";
                if (Issue.isEmpty()) {
                    RuleRecord Record{Work.Run(),J,Start,Trash ? "recycle" : Entry.action_,
                        Entry.target_.isEmpty() ? Entry.source_.path_ : Entry.target_,{},Entry.source_};
                    Issue = apply(Jobs,Run,Entry,Record,Trash);
                }
                add(Out,Run,J,Issue);
                if (Issue=="tag-write-journal") { Out.error_=Issue; return Out; }
            }
        }
        Out.cancelled_=Run.stop_.stop_requested();
        return Out;
    }

    Report Undo(FileJobService& Jobs, const QString& Id, Execution Run)
    {
        Report Out{Id};
        if (Run.config_.isEmpty() || QUuid(Id).isNull()) { Out.error_="rule-approval"; return Out; }
        const auto Db = database(Run);
        const auto Records = JournalStore(Db).Records(Id);
        const auto Tags = JournalStore(Db).Entries(Id);
        if (!Records || !Tags) { Out.error_="tag-write-journal"; return Out; }
        for (auto Entry : *Records) {
            if (Run.stop_.stop_requested()) { Out.cancelled_=true; break; }
            Item Row;
            Row.source_ = Entry.source_;
            if (Entry.action_!="setTags") Row.target_ = Entry.target_;
            Reservation Claim;
            if (!Claim.Acquire({Row})) { add(Out,Run,Entry.seq_,"rule-conflict"); continue; }
            Entry.reason_ = reverse(Jobs,Run,Entry,*Tags);
            Entry.undone_ = Entry.reason_.isEmpty();
            if (!JournalStore(Db).Finish(Entry)) { Out.error_="tag-write-journal"; break; }
            add(Out,Run,Entry.seq_,Entry.reason_);
        }
        Out.cancelled_=Run.stop_.stop_requested();
        return Out;
    }
}
