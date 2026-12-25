#pragma once

/// 모듈
#include "../policy/policy.hpp"
#include "UniqueLibs/storageProviders.hpp"

namespace hc::remote::peer
{
// HC owns the authority table and supplies its approved archive provider.
using Lookup = std::function<std::shared_ptr<policy::Authority>(const Principal&)>;
using ArchiveCursor = std::function<std::unique_ptr<storage::IEntryCursor>(
    const policy::Resolved&, const QStringList&, storage::OperationContext)>;

class Browse final
{
public:
    explicit Browse(Lookup Find, ArchiveCursor Archive = {});
    using Members = std::function<std::shared_ptr<storage::IStorageProvider>(const policy::Resolved&, storage::Locator&)>;
    void SetMembers(Members Open);
    void Bind(Options& Config);
private:
    struct State;
    std::shared_ptr<State> state_;
};
}
