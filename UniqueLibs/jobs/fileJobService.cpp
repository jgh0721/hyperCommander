#include "stdafx.h"
#include "fileJobService.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "UniqueLibs/qtJobJournal.hpp"
#include "UniqueLibs/nativeWritableStorage.hpp"
#include "UniqueLibs/nativeStorageRevision.hpp"
#include "UniqueLibs/ProductContants.hpp"
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/operations/itemOutcomeStore.hpp"
#include "commonLibs/meta/journalStore.hpp"
#include "commonLibs/operations/writeRecovery.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtConcurrent>
#include <QSaveFile>
#include <QStandardPaths>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcFileJobs, "hc.FileJobs")

namespace hc::operations
{
    using namespace storage;
    namespace {
        QString revision(const QString& Path)
        {
            if (Path.isEmpty()) return {};
            if (!QDir::isAbsolutePath(Path)) return QStringLiteral("unknown");
            const auto File = CreateFileW(reinterpret_cast<LPCWSTR>(Path.utf16()), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (File == INVALID_HANDLE_VALUE) {
                const auto Code = GetLastError();
                return Code == ERROR_FILE_NOT_FOUND || Code == ERROR_PATH_NOT_FOUND ? "missing" : "unknown";
            }
            BY_HANDLE_FILE_INFORMATION Info{};
            const bool Ok = GetFileInformationByHandle(File, &Info);
            CloseHandle(File);
            if (!Ok || Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return "unknown";
            return QString::fromStdString(native::HandleRevision(Info).token_) + "/" + QString::number(Info.dwFileAttributes);
        }

        QJsonObject capture(const QString& Source, const QString& Target)
        {
            return {{"source", Source}, {"target", Target}, {"from", revision(Source)}, {"to", revision(Target)}};
        }
    }

    // Only the job ID and file conditions survive. Credentials, choices and UI callbacks never do.
    class FileJobService::Questions final : public IJobQuestions
    {
    public:
        explicit Questions(QString Directory) : directory_(std::move(Directory)) {}
        void Attach() { std::lock_guard Lock(mutex_); ++views_; }
        void Detach(JobScheduler& Scheduler)
        {
            std::vector<std::string> Failed;
            {
                std::lock_guard Lock(mutex_);
                if (--views_) return;
                for (auto& [Id, Item] : pending_)
                    if (Item.isEmpty() && !hold(Id, Item)) Failed.push_back(Id);
            }
            for (const auto& Id : Failed) Scheduler.Cancel(Id);
        }
        Result<Unit> Asked(const std::string& Id, const InteractionRequest& Prompt, const JobMetadata& Metadata) override
        {
            std::lock_guard Lock(mutex_);
            paths_[Id] = {QString::fromStdString(Prompt.source_.empty() ? Metadata.source_ : Prompt.source_),
                QString::fromStdString(Prompt.destination_.empty() ? Metadata.destination_ : Prompt.destination_)};
            auto& Item = pending_[Id];
            if (!views_ && !hold(Id, Item)) return Error{ErrorCategory::Unavailable, "question-checkpoint"};
            return Unit{};
        }
        Result<Unit> Resume(const std::string& Id) override
        {
            std::lock_guard Lock(mutex_);
            auto Item = pending_.at(Id);
            if (!Item.isEmpty()) {
                auto [Source, Target] = paths_.at(Id);
                if (!views_ || (Source.isEmpty() && Target.isEmpty()) || Item["from"] == "unknown" || Item["to"] == "unknown"
                    || capture(Source, Target) != Item) return Error{ErrorCategory::StaleRevision, "question-stale"};
                if (!QFile::remove(path(Id))) return Error{ErrorCategory::Unavailable, "question-checkpoint"};
            }
            pending_.erase(Id);
            paths_.erase(Id);
            return Unit{};
        }
        void Finished(const std::string& Id) override
        {
            std::lock_guard Lock(mutex_);
            if (auto It = pending_.find(Id); It != pending_.end()) {
                if (views_ && !It->second.isEmpty()) QFile::remove(path(Id));
                pending_.erase(It);
            }
            paths_.erase(Id);
        }
        void Recover(std::vector<JobResult>& Jobs)
        {
            for (const auto& File : QDir(directory_).entryInfoList({"hc-job-*.hold"}, QDir::Files)) {
                const auto Id = File.completeBaseName().toStdString();
                if (std::ranges::any_of(Jobs, [&](const auto& Job) { return Job.snapshot_.id_ == Id; })) continue;
                QFile Input(File.absoluteFilePath());
                if (File.isSymLink() || File.size() > 1024 * 1024 || !Input.open(QIODevice::ReadOnly)) continue;
                const auto Record = QJsonDocument::fromJson(Input.readAll()).object();
                auto& Snapshot = Jobs.emplace_back().snapshot_;
                Snapshot.id_ = Id;
                Snapshot.state_ = JobState::Failed;
                Snapshot.metadata_.source_ = Record["source"].toString().toStdString();
                Snapshot.metadata_.destination_ = Record["target"].toString().toStdString();
                Snapshot.error_ = Error{ErrorCategory::Unavailable, "question-interrupted"};
            }
        }
        void Forget(const std::string& Id) { QFile::remove(path(Id)); }
    private:
        QString path(const std::string& Id) const { return QDir(directory_).filePath(QString::fromStdString(Id) + ".hold"); }
        bool hold(const std::string& Id, QJsonObject& Item)
        {
            const auto& [Source, Target] = paths_.at(Id);
            Item = capture(Source, Target);
            auto Data = QJsonDocument(Item).toJson(QJsonDocument::Compact);
            QSaveFile File(path(Id));
            return QDir().mkpath(directory_) && File.open(QIODevice::WriteOnly) && File.write(Data) == Data.size() && File.commit();
        }
        QString directory_;
        std::mutex mutex_;
        int views_ = 0;
        std::map<std::string, std::pair<QString, QString>> paths_;
        std::map<std::string, QJsonObject> pending_;
    };

    std::shared_ptr<commands::EventHub> FileJobService::Events()
    {
        static auto Bus = std::make_shared<commands::EventHub>();
        return Bus;
    }

    QString FileJobService::JournalDirectory()
    {
        return QDir(QStandardPaths::isTestModeEnabled() ? QCoreApplication::applicationDirPath()
            : QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)).filePath("HyperCommander")).filePath("operation-journal");
    }

    std::shared_ptr<FileJobService> FileJobService::Acquire(std::shared_ptr<commands::EventHub> Bus,
        bool RecoveryEnabled, bool Progress, int Limit)
    {
        static std::weak_ptr<FileJobService> Current;
        const bool Application = Bus == Events();
        if (Application) if (auto Active = Current.lock()) return Active;
        auto Service = std::make_shared<FileJobService>(std::move(Bus), JournalDirectory(), RecoveryEnabled, Progress, Limit);
        if (Application) {
            Current = Service;
            QObject::connect(qApp, &QCoreApplication::aboutToQuit, qApp, [Service] { Service->Scheduler().Shutdown(); });
        }
        return Service;
    }

    FileJobService::FileJobService(std::shared_ptr<commands::EventHub> Bus, QString Directory,
        bool RecoveryEnabled, bool Progress, int Limit)
        : questions_(std::make_shared<Questions>(Directory)), journal_(MakeFileJobJournal(Directory, Progress, true, RecoveryEnabled)),
          scheduler_(std::move(Bus), hc::product::jobConcurrencyMax + 1, 1024, journal_, questions_)
    {
        scheduler_.SetConcurrencyLimit(Limit);
        recovered_ = QtConcurrent::run([Journal = journal_, Holds = questions_]() -> Recovery {
            auto Results = Journal->Recover(); if (!Results.HasValue()) return Results.Failure();
            for (auto& Job : Results.Value()) {
                if (!Job.writes_ || !Job.snapshot_.error_ || Job.snapshot_.error_->code_ != "job-interrupted") continue;
                uint64_t CommittedWrites = 0;
                for (uint64_t Row = 0; Row < Job.writes_->Count(); ++Row) {
                    auto Page = Job.writes_->Read(Row, 1); if (!Page.HasValue()) return Page.Failure();
                    auto Record = DecodeWriteRecovery(Page.Value().items_.front()); if (!Record.HasValue()) return Record.Failure();
                    if (Record.Value().phase_ == WritePhase::Aborted) continue;
                    if (Record.Value().phase_ == WritePhase::Finished) {
                        ++CommittedWrites;
                        continue;
                    }
                    if (Record.Value().destination_.kind_ == LocatorKind::Plugin
                        && Record.Value().destination_.root_.starts_with("sftp://")) {
                        // Startup must never sign in, remove a remote stage, or
                        // replay a publication with an unknown outcome.
                        if (Record.Value().phase_ == WritePhase::Published) ++CommittedWrites;
                        else Job.cleanupErrors_.push_back({ErrorCategory::Unavailable, "recovery-artifact-preserved",
                            {}, {}, false, Record.Value().stage_.root_});
                        continue;
                    }
                    auto Recovered = RecoverNativeWrite(Record.Value());
                    if (!Recovered.HasValue()) { Job.cleanupErrors_.push_back(Recovered.Failure()); continue; }
                    // Keep the interrupted checkpoint: recovery is idempotent and
                    // preserved artifacts must remain visible on subsequent starts.
                    Job.cleanupErrors_.insert(Job.cleanupErrors_.end(), Recovered.Value().cleanupErrors_.begin(), Recovered.Value().cleanupErrors_.end());
                    if (Recovered.Value().destinationCommitted_) ++CommittedWrites;
                    for (const auto& At : Recovered.Value().preservedArtifacts_)
                        Job.cleanupErrors_.push_back({ErrorCategory::Unavailable, "recovery-artifact-preserved", {}, {}, false, At.root_});
                }
                if (CommittedWrites) Job.cleanupErrors_.push_back({ErrorCategory::Unavailable, "recovery-committed-checkpoints", {}, {}, false, std::to_string(CommittedWrites)});
            }
            Holds->Recover(Results.Value());
            return Results;
        });
    }
    void FileJobService::StartMetadataRecovery(const QString& Config)
    {
        if (Config.isEmpty() || metadataRecovery_.isStarted()) return;
        metadataRecovery_ = QtConcurrent::run([Name = QDir(Config).filePath("meta/journal.db")] {
            if (!QFileInfo::exists(Name)) return;
            meta::JournalStore History(Name);
            if (!History.Reconcile() || !History.Expire(QDateTime::currentSecsSinceEpoch()))
                qCWarning(lcFileJobs) << "Metadata journal unavailable or incomplete";
        });
    }

    FileJobService::~FileJobService()
    {
        scheduler_.Shutdown();
        recovered_.waitForFinished();
        if (metadataRecovery_.isStarted()) metadataRecovery_.waitForFinished();
    }
    void FileJobService::Attach() { questions_->Attach(); }
    void FileJobService::Detach() { questions_->Detach(scheduler_); }
    Result<JobHandle> FileJobService::Submit(PreparedJob Job)
    {
        return scheduler_.Submit(std::move(Job.request_), std::move(Job.task_));
    }
    Result<Unit> FileJobService::Reply(const std::string& Id, InteractionAnswer Answer)
    {
        return scheduler_.Reply(Id, std::move(Answer));
    }
    void FileJobService::Forget(const std::string& Id)
    {
        scheduler_.Forget(Id);
        questions_->Forget(Id);
        forgotten_.insert(Id);
    }
}
