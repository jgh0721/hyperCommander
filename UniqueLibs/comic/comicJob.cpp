#include "stdafx.h"
#include "comicJob.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicPages.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/operations/fileOperation.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>
#include <map>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcComicJob, "hc.comic.job")

namespace hc::comic
{
    using namespace storage;
    using namespace operations;
    namespace
    {
        QByteArray Digest(const QByteArray& Bytes) { return QCryptographicHash::hash(Bytes, QCryptographicHash::Sha256).toHex(); }
        std::string Native(const QString& Path) { return QDir::toNativeSeparators(Path).toStdString(); }
        QString Text(const QByteArray& Bytes) { return QString::fromLatin1(Bytes.toBase64()); }

        // Reads, changes and records one book per item. Undo differs only in how
        // the edit of an item is made.
        class ComicTask final : public IJobTask
        {
        public:
            struct Item
            {
                QString path_;
                qint64 size_ = 0;
                std::optional<BookEdit> edit_;
                HistoryRecord undo_;
            };
            QList<Item> items_;
            QString history_, run_;
            int keepDays_ = 0;
            std::shared_ptr<plugins::IArchiveBackend> backend_;

            JobStep Advance(JobStepContext Context) override
            {
                if (index_ == items_.size()) return JobStep{JobState::Completed};
                auto& Current = items_[index_];
                if (!writer_)
                {
                    if (!index_ && keepDays_ > 0) ComicHistory(history_).Expire(keepDays_);
                    if (!backend_) backend_ = MakeBookBackend();
                    if (const auto Stop = Context.operation_.Check({"comic"})) return stopped(*Stop);
                    report(Context, Current);
                    if (!Current.edit_)
                    {
                        auto Edit = restore(Current.undo_, Context.operation_);
                        if (!Edit.HasValue()) return failed(Edit.Failure());
                        Current.edit_ = std::move(Edit.Value());
                    }
                    if (const auto Filled = FillPages(*Current.edit_, Context.operation_, backend_); !Filled.HasValue()) return failed(Filled.Failure());
                    writer_ = std::make_unique<BookWriter>(*Current.edit_, backend_);
                    const auto Prepared = writer_->Prepare(Context.operation_);
                    if (!Prepared.HasValue()) return failed(Prepared.Failure());
                    JobStep Step{JobState::Committing}; Step.progress_ = progress(Current, JobPhase::Committing); return Step;
                }
                if (!Context.committing_) return failed(Error{ErrorCategory::Internal, "comic-commit-boundary-required", {"comic"}});
                const auto& Edit = *Current.edit_; const bool Undo = !Current.undo_.path_.isEmpty();
                const int Sequence = Undo ? Current.undo_.sequence_ : int(index_);
                const ComicHistory History(history_);
                if (!Undo)
                {
                    HistoryRecord Record{Sequence, Edit.path_, Edit.sidecar_, Edit.infoEntry_, Edit.before_, Edit.after_ ? Digest(*Edit.after_) : QByteArray{},
                        writer_->CoverEntry(), Edit.cover_ ? Digest(Edit.cover_->bytes_) : QByteArray{}, Edit.convertTo_, QDateTime::currentMSecsSinceEpoch()};
                    // Without a record the save could not be undone.
                    if (!History.Append(run_, Record)) return failed(Error{ErrorCategory::Unavailable, "comic-history-write", {"comic"}});
                }
                auto Saved = writer_->Commit(Context.operation_); writer_.reset();
                if (!Saved.HasValue())
                {
                    if (!Undo) History.Mark(run_, Sequence, HistoryRecord::State::Failed);
                    return failed(Saved.Failure());
                }
                if (!History.Mark(run_, Sequence, Undo ? HistoryRecord::State::Undone : HistoryRecord::State::Done)) qCWarning(lcComicJob) << "history state" << run_ << Sequence;
                cleanup_.insert(cleanup_.end(), Saved.Value().cleanup_.begin(), Saved.Value().cleanup_.end());
                ItemOutcome Outcome{Native(Current.path_), ItemOutcome::Status::Completed}; Outcome.destinationCommitted_ = true;
                return next(std::move(Outcome));
            }
            std::vector<Error> Finalize(JobState) override
            {
                writer_.reset(); backend_.reset();
                return std::move(cleanup_);
            }
        private:
            Result<BookEdit> restore(const HistoryRecord& Record, const OperationContext& Context)
            {
                auto Read = ReadBook(Record.created_.isEmpty() ? Record.path_ : Record.created_, Context, backend_); if (!Read.HasValue()) return Read.Failure();
                auto& Now = Read.Value();
                const auto Changed = Error{ErrorCategory::StaleRevision, "comic-info-changed", {"comic"}};
                if ((Now.HasInfo() || !Now.sidecar_.isEmpty() ? Digest(Now.infoBytes_) : QByteArray{}) != Record.after_) return Changed;
                if (!Record.created_.isEmpty()) { BookEdit Gone; Gone.path_ = Record.created_; Gone.revision_ = Now.revision_; Gone.discard_ = true; return Gone; }
                BookEdit Edit; Edit.path_ = Record.path_; Edit.revision_ = Now.revision_; Edit.infoEntry_ = Now.infoEntry_; Edit.before_ = Now.infoBytes_; Edit.sidecar_ = Record.sidecar_;
                if (!Record.beforeEntry_.isEmpty() || !Record.before_.isEmpty()) Edit.after_ = Record.before_;
                if (!Record.cover_.isEmpty())
                {
                    // A cover the user replaced or removed meanwhile is not ours.
                    const auto Cover = ReadBookEntry(Record.path_, Record.cover_, 256LL * 1024 * 1024, Context, backend_);
                    if (Cover.HasValue() && Digest(Cover.Value()) == Record.coverHash_) Edit.remove_ << Record.cover_;
                    else if (!Cover.HasValue() && Cover.Failure().category_ == ErrorCategory::Cancelled) return Cover.Failure();
                }
                return Edit;
            }
            JobProgress progress(const Item& Current, JobPhase Phase) const
            {
                JobProgress Out; Out.phase_ = Phase; Out.source_ = Native(Current.path_); Out.currentItem_ = QFileInfo(Current.path_).fileName().toStdString();
                Out.bytesDone_ = bytes_; Out.bytesTotal_ = total(); Out.itemsDone_ = std::uint64_t(index_); Out.plannedItems_ = std::uint64_t(items_.size());
                return Out;
            }
            std::uint64_t total() const
            {
                std::uint64_t Out = 0; for (const auto& Item : items_) Out += std::uint64_t(qMax<qint64>(0, Item.size_)); return Out;
            }
            void report(JobStepContext& Context, const Item& Current) const
            {
                if (!Context.publishProgress_) return;
                auto Base = progress(Current, JobPhase::RewritingArchive); Context.publishProgress_(Base);
                Context.operation_.reportProgress_ = [Base, Size = std::uint64_t(qMax<qint64>(0, Current.size_)), Publish = Context.publishProgress_](const OperationContext::Progress& Value) {
                    // The session counts the work of all its stages once.
                    auto Shown = Base; const auto Done = Value.workDone_.value_or(0), All = Value.workTotal_.value_or(0);
                    if (All) Shown.bytesDone_ += std::uint64_t(double(Size) * std::min(1.0, double(Done) / double(All)));
                    Publish(Shown);
                };
            }
            JobStep failed(Error Failure)
            {
                writer_.reset();
                if (Failure.category_ == ErrorCategory::Cancelled) return stopped(std::move(Failure));
                qCWarning(lcComicJob) << "book" << Failure.code_.c_str();
                return next({Native(items_[index_].path_), ItemOutcome::Status::Failed, std::move(Failure)});
            }
            static JobStep stopped(Error Failure) { JobStep Step{JobState::Cancelled}; Step.error_ = std::move(Failure); return Step; }
            JobStep next(ItemOutcome Outcome)
            {
                bytes_ += std::uint64_t(qMax<qint64>(0, items_[index_].size_)); items_[index_].edit_.reset(); ++index_;
                JobStep Step{JobState::Running}; Step.item_ = std::move(Outcome);
                if (index_ < items_.size()) Step.progress_ = progress(items_[index_], JobPhase::RewritingArchive);
                else Step.progress_ = progress(items_.back(), JobPhase::Committing);
                return Step;
            }

            qsizetype index_ = 0;
            std::uint64_t bytes_ = 0;
            std::unique_ptr<BookWriter> writer_;
            std::vector<Error> cleanup_;
        };
        PreparedJob Job(std::unique_ptr<ComicTask> Task, JobKind Kind, OperationContext Context)
        {
            JobRequest Request; Request.operation_ = std::move(Context); Request.maxItemResults_ = std::size_t(Task->items_.size()); Request.metadata_.kind_ = Kind;
            Request.metadata_.source_ = Native(Task->items_.size() == 1 ? Task->items_.front().path_ : QFileInfo(Task->items_.front().path_).absolutePath());
            for (const auto& Item : std::as_const(Task->items_)) Request.resourceLanes_.push_back(FileOperationLane({LocatorKind::Local, Native(Item.path_)}));
            return {std::move(Request), std::move(Task)};
        }
    }

    QString ComicHistory::NewRun()
    {
        return QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss-zzz-") + QUuid::createUuid().toString(QUuid::Id128).left(8);
    }
    QString ComicHistory::file(const QString& Run) const { return QDir(directory_).filePath(Run + ".jsonl"); }
    bool ComicHistory::append(const QString& Run, const QByteArray& Line) const
    {
        if (Run.isEmpty() || Run.contains('/') || Run.contains('\\') || !QDir().mkpath(directory_)) return false;
        QFile File(file(Run));
        return File.open(QIODevice::Append) && File.write(Line + '\n') == Line.size() + 1 && File.flush();
    }
    bool ComicHistory::Append(const QString& Run, const HistoryRecord& Record) const
    {
        const QJsonObject Value{{"seq", Record.sequence_}, {"path", Record.path_}, {"sidecar", Record.sidecar_}, {"entry", Record.beforeEntry_}, {"before", Text(Record.before_)},
            {"after", QString::fromLatin1(Record.after_)}, {"cover", Record.cover_}, {"coverHash", QString::fromLatin1(Record.coverHash_)}, {"created", Record.created_}, {"time", double(Record.time_)}};
        return append(Run, QJsonDocument(Value).toJson(QJsonDocument::Compact));
    }
    bool ComicHistory::Mark(const QString& Run, int Sequence, HistoryRecord::State State) const
    {
        return append(Run, QJsonDocument(QJsonObject{{"seq", Sequence}, {"state", int(State)}}).toJson(QJsonDocument::Compact));
    }
    QList<HistoryRecord> ComicHistory::Read(const QString& Run) const
    {
        QFile File(file(Run)); std::map<int, HistoryRecord> Found;
        if (!File.open(QIODevice::ReadOnly)) return {};
        while (!File.atEnd())
        {
            const auto Value = QJsonDocument::fromJson(File.readLine()).object(); const int Sequence = Value["seq"].toInt(-1);
            if (Sequence < 0) continue;
            if (Value.contains("state"))
            {
                const int State = Value["state"].toInt(-1);
                if (const auto At = Found.find(Sequence); At != Found.end() && State >= 0 && State <= int(HistoryRecord::State::Undone)) At->second.state_ = HistoryRecord::State(State);
                continue;
            }
            if (Value["path"].toString().isEmpty()) continue;
            Found[Sequence] = {Sequence, Value["path"].toString(), Value["sidecar"].toBool(), Value["entry"].toString(), QByteArray::fromBase64(Value["before"].toString().toLatin1()),
                Value["after"].toString().toLatin1(), Value["cover"].toString(), Value["coverHash"].toString().toLatin1(), Value["created"].toString(), qint64(Value["time"].toDouble())};
        }
        QList<HistoryRecord> Out; for (auto& [Sequence, Record] : Found) Out << std::move(Record);
        return Out;
    }
    QStringList ComicHistory::Runs() const
    {
        auto Names = QDir(directory_).entryList({"*.jsonl"}, QDir::Files, QDir::Name | QDir::Reversed);
        for (auto& Name : Names) Name.chop(6);
        return Names;
    }
    std::pair<QString, QList<HistoryRecord>> ComicHistory::Latest(const QStringList& Paths) const
    {
        const auto Key = [](const QString& Path) { return QDir::cleanPath(QDir::fromNativeSeparators(Path)).toLower(); };
        QSet<QString> Wanted; for (const auto& Path : Paths) Wanted.insert(Key(Path));
        for (const auto& Run : Runs())
        {
            QList<HistoryRecord> Found;
            for (const auto& Record : Read(Run))
                if ((Record.state_ == HistoryRecord::State::Done || Record.state_ == HistoryRecord::State::Prepared) && (Wanted.contains(Key(Record.path_)) || (!Record.created_.isEmpty() && Wanted.contains(Key(Record.created_))))) Found << Record;
            if (!Found.isEmpty()) return {Run, Found};
        }
        return {};
    }
    void ComicHistory::Expire(int Days, const QDateTime& Now) const
    {
        if (Days <= 0) return;
        for (const auto& Run : Runs())
        {
            const auto Written = QDateTime::fromString(Run.left(19), "yyyyMMdd-HHmmss-zzz");
            if (!Written.isValid()) continue;
            if (QDateTime(Written.date(), Written.time(), QTimeZone::UTC).daysTo(Now) > Days) QFile::remove(file(Run));
        }
    }

    Result<PreparedJob> PrepareComicSave(SaveRequest Request, OperationContext Context)
    {
        if (Request.edits_.isEmpty() || Request.history_.isEmpty() || Request.run_.isEmpty()) return Error{ErrorCategory::InvalidRequest, "comic-save-request", {"comic"}};
        auto Task = std::make_unique<ComicTask>();
        Task->history_ = Request.history_; Task->run_ = Request.run_; Task->keepDays_ = Request.keepDays_; Task->backend_ = std::move(Request.backend_);
        for (auto& Edit : Request.edits_)
        {
            const auto Path = Edit.path_; const auto Size = Edit.sidecar_ ? 0 : Edit.revision_.size_;
            Task->items_.append({Path, Size, std::move(Edit), {}});
        }
        return Job(std::move(Task), JobKind::ComicInfoSave, std::move(Context));
    }
    Result<PreparedJob> PrepareComicUndo(UndoRequest Request, OperationContext Context)
    {
        auto Task = std::make_unique<ComicTask>();
        Task->history_ = Request.history_; Task->run_ = Request.run_; Task->backend_ = std::move(Request.backend_);
        for (auto& Record : ComicHistory(Request.history_).Read(Request.run_))
        {
            // A record without a state can be a save the program did not live to confirm.
            if (Record.state_ != HistoryRecord::State::Done && Record.state_ != HistoryRecord::State::Prepared) continue;
            if (!Request.sequences_.isEmpty() && !Request.sequences_.contains(Record.sequence_)) continue;
            const auto Path = Record.path_; const auto Size = Record.sidecar_ ? 0 : QFileInfo(Path).size();
            Task->items_.append({Path, Size, {}, std::move(Record)});
        }
        if (Task->items_.isEmpty()) return Error{ErrorCategory::NotFound, "comic-history-empty", {"comic"}};
        return Job(std::move(Task), JobKind::ComicInfoUndo, std::move(Context));
    }
}
