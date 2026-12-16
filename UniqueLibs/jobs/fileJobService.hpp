#pragma once
#include "commonLibs/operations/jobScheduler.hpp"
#include <QFuture>
#include <QString>
#include <set>

namespace hc::operations
{
    class FileJobService final
    {
    public:
        using Recovery = Result<std::vector<JobResult>>;
        static std::shared_ptr<commands::EventHub> Events();
        static std::shared_ptr<FileJobService> Acquire(std::shared_ptr<commands::EventHub> Events,
            bool RecoveryEnabled, bool Progress, int Limit);
        FileJobService(std::shared_ptr<commands::EventHub> Events, QString Directory, bool RecoveryEnabled,
            bool Progress, int Limit);
        ~FileJobService();
        void StartMetadataRecovery(const QString& Config);
        void Attach();
        void Detach();
        JobScheduler& Scheduler() { return scheduler_; }
        QFuture<Recovery> Recovered() const { return recovered_; }
        std::shared_ptr<IJobJournal> Journal() const { return journal_; }
        Result<JobHandle> Submit(PreparedJob Job);
        Result<storage::Unit> Reply(const std::string& Id, InteractionAnswer Answer);
        bool Forgotten(const std::string& Id) const { return forgotten_.contains(Id); }
        void Forget(const std::string& Id);
    private:
        class Questions;
        std::shared_ptr<Questions> questions_;
        std::shared_ptr<IJobJournal> journal_;
        JobScheduler scheduler_;
        QFuture<Recovery> recovered_;
        QFuture<void> metadataRecovery_;
        std::set<std::string> forgotten_;
    };
}
