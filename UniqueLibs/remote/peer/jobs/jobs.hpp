#pragma once

/// 모듈
#include "../browse/browse.hpp"
#include "UniqueLibs/jobs/fileJobService.hpp"

namespace hc::remote::peer
{
// Construct once for the lifetime of B's signed-in file job service.
// The scheduler, registry and authority table must outlive the receiver.
class Jobs final
{
public:
    Jobs(operations::JobScheduler& Scheduler, pair::Registry& Store, QString Directory, Lookup Find);
    Jobs(operations::FileJobService& Files, pair::Registry& Store, QString Directory, Lookup Find)
        : Jobs(Files.Scheduler(), Store, std::move(Directory), std::move(Find)) {}
    // Apply FileJobService::Recovered() once available, before accepting
    // reconnects. A missing journal entry never authorizes a replay.
    void Reconcile(const std::vector<operations::JobResult>& Recovered);
    using ArchiveFactory = std::function<storage::Result<operations::PreparedJob>(
        const Principal&, const std::shared_ptr<policy::Authority>&, policy::Checked&)>;
    // Install B's approved catalog before accepting sessions.
    void SetArchives(ArchiveFactory Factory);
    QList<QPair<QByteArray, operations::JobSnapshot>> Active() const;
    void Bind(Options& Config);
    std::optional<QCborMap> Call(const Principal& Who, const Request& Operation);
private:
    struct State;
    std::shared_ptr<State> state_;
};
}
