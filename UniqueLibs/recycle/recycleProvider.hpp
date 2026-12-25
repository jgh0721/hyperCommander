#pragma once
#include "recycleBin.hpp"
#include "UniqueLibs/nativeFileElevation.hpp"
#include "commonLibs/operations/fileOperation.hpp"

namespace hc::recycle
{
    // 휴지통 보기의 목록을 만드는 공급자. 폴더 안과 휴지통 밖의 경로는 로컬 공급자에 그대로 넘긴다.
    // 목록 모델이 공급자 주소를 비교하므로 프로그램에서 하나만 쓴다.
    std::shared_ptr<hc::storage::IStorageProvider> ViewProvider();
    // 다른 사용자의 휴지통( 관리자 권한으로 실행했을 때만 다 보인다 ).
    std::shared_ptr<hc::storage::IStorageProvider> OtherUsersProvider();
    bool IsViewProvider(const hc::storage::IStorageProvider* Provider);

    // 목록을 읽을 때 함께 센 값. 화면의 안내 줄이 쓴다.
    struct ViewSummary
    {
        int items_ = 0, unknown_ = 0;
        int unreadable_ = 0;                // 열지 못한 휴지통 폴더 수
        QStringList folders_;               // 읽은 폴더( 있는 것만 )
        bool elevated_ = false;             // 관리자 권한 도우미가 읽었는가
    };
    ViewSummary LastSummary(const hc::storage::Locator& At, bool Others = false);

    // 다른 사용자의 휴지통을 관리자 권한 도우미로 읽는다. 승인을 기다리므로 작업 스레드에서 부른다.
    // 세션은 받은 쪽( 탭의 목록 모델 )이 잡고 있는 동안만 살아 있고, 놓으면 도우미도 끝난다.
    hc::storage::Result<std::shared_ptr<hc::permissions::DirectoryElevationSession>> OpenOthers(const QString& Volume,
        const hc::storage::OperationContext& Context, hc::permissions::FileElevationLauncher Launcher = {});

    enum class Transfer
    {
        Take,        // 꺼내기( 복사 · 이동 ): 원래 이름으로 대상 폴더에
        Restore,     // 원래 위치로
        Purge,       // 영구 삭제
    };
    // 휴지통 항목이 들어 있는 요청을 고친다. 원래 이름 · 겹치지 않는 출력 이름 · 권한 재상속 · $I 정리를 붙인다.
    // 휴지통 항목이 하나도 없으면 아무것도 바꾸지 않는다.
    hc::storage::Result<hc::storage::Unit> Adapt(hc::operations::FileOperationRequest& Request, Transfer Kind);

    // 원래 위치로 되돌리는 요청을 드라이브마다 하나씩 만든다. 원래 이름을 모르는 항목은 Skipped 에 담는다.
    struct RestorePlan
    {
        std::vector<hc::operations::FileOperationRequest> requests_;
        std::vector<hc::storage::EntrySnapshot> skipped_;
        int missingFolders_ = 0;            // 원래 폴더가 없어 새로 만들 항목 수
        QStringList newFolders_;            // 새로 만들 원래 폴더( 겹치지 않게 )
    };
    hc::storage::Result<RestorePlan> PlanRestore(const std::vector<hc::storage::EntrySnapshot>& Entries, hc::operations::ConflictPolicy Conflict);

    // 고른 항목만 영구 삭제한다. 다른 사용자의 항목은 $I 도 대상에 넣어 관리자 권한으로 함께 지운다. 작업 스레드에서 부른다.
    hc::storage::Result<hc::operations::FileOperationRequest> PlanPurge(std::vector<hc::storage::EntrySnapshot> Entries, const hc::storage::OperationContext& Context);

    // 비우기: 내 항목 전부와 짝이 없는 $I 를 지우는 요청. 지울 것이 없으면 sources_ 가 비어 있다.
    hc::storage::Result<hc::operations::FileOperationRequest> PlanEmpty(const QStringList& Volumes, const hc::storage::OperationContext& Context);

    // 내 휴지통의 항목 수와 크기. 위치 메뉴가 작업 스레드에서 부른다. 읽지 못하면 값이 없다.
    struct BinTotals { int items_ = 0; quint64 bytes_ = 0; };
    std::optional<BinTotals> CountOwn(const QStringList& Volumes);

    // 작업이 끝난 뒤 탐색기와 바탕 화면의 휴지통 아이콘에 알린다.
    void NotifyShell(const QStringList& Folders);
}
