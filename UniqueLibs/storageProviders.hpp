#pragma once
#include "commonLibs/storage/storage.hpp"
#include <QString>

namespace hc::storage
{
    // The handle has already passed the caller's access checks. Only a
    // duplicate is owned by the cursor. No pathname is reopened.
    std::unique_ptr<IEntryCursor> NativeDirectoryCursor(void* Directory, Locator At);
    std::shared_ptr<IStorageProvider> MakeNativeReadProvider(LocatorKind Kind);
    // 네이티브(로컬 · SMB) 파일의 형식 설명(셸 연결 이름). 항목마다 힌트로 들고 있지 않고 확장자별로 한 번만 둔다
    // (300만 행에서 약 0.3 GB). 열거 작업 스레드가 처음 본 확장자를 미리 채우므로 화면을 그리는 동안 셸 연결을 조회하지 않는다.
    // 예전 스냅숏(페이지 저장소)의 "typeDescription" 힌트가 있으면 그것을 쓴다.
    QString NativeTypeDescription(const EntrySnapshot& Entry);
    Result<EntrySnapshot> BindNativeSnapshot(IStorageProvider& Provider, EntrySnapshot Entry);
    std::shared_ptr<IStorageProvider> MakeShellReadProvider(std::string RootParsingName);
    // The WCX owner copies its parsed tree before any worker request starts.
    using SnapshotDirectory = std::pair<Locator, std::vector<EntrySnapshot>>;
    std::shared_ptr<IStorageProvider> MakeArchiveReadProvider(Locator Root,
        std::vector<SnapshotDirectory> Directories);
}
