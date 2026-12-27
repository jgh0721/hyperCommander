#pragma once

/// 모듈
#include "../jobs/jobs.hpp"
/// 고유 라이브러리
#include "UniqueLibs/archive/creationJob.hpp"

namespace hc::remote::peer
{
// Snapshot of B's enabled, approved handlers. Never populated from JobSpec.
// The saved-password callback must be noninteractive and scoped to B.
struct ArchiveCatalog
{
    std::vector<archive::CreatorRuntime> creators_;
    std::function<std::optional<plugins::ApprovedWcxOptions>(const QString&, bool)> select_;
    storage::PasswordPrompt saved_;
    std::shared_ptr<Vault> vault_ = std::make_shared<Vault>();
};
void EnableArchives(Jobs& Tasks, Browse& Files, ArchiveCatalog Catalog);
// 압축 파일 안의 목록을 읽는 Browse의 두 번째 인자. 압축 속 압축도 그 자리에서 연다.
ArchiveCursor ListArchives(ArchiveCatalog Catalog);
}