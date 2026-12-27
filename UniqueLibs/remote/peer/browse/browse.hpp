#pragma once

/// 모듈
#include "../policy/policy.hpp"
#include "vault.hpp"
#include "UniqueLibs/storageProviders.hpp"

namespace hc::remote::peer
{
// HC owns the authority table and supplies its approved archive provider.
using Lookup = std::function<std::shared_ptr<policy::Authority>(const Principal&)>;
using ArchiveCursor = std::function<std::unique_ptr<storage::IEntryCursor>(const Principal&, const policy::Authority&,
    const policy::Resolved&, const QStringList&, storage::OperationContext)>;

class Browse final
{
public:
    explicit Browse(Lookup Find, ArchiveCursor Archive = {});
    using Members = std::function<std::shared_ptr<storage::IStorageProvider>(const Principal&, const policy::Authority&,
        const policy::Resolved&, storage::Locator&)>;
    void SetMembers(Members Open);
    // fs.unlock이 받은 비밀번호를 넣을 곳. 없으면 그 요청을 거절한다.
    void SetVault(std::shared_ptr<Vault> Keys);
    void Bind(Options& Config);
private:
    struct State;
    std::shared_ptr<State> state_;
};
}
