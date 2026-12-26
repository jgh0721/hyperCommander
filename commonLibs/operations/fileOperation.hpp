#pragma once
#include "jobScheduler.hpp"
#include "remotePath.hpp"
#include "fileElevation.hpp"
#include "../storage/writableStorage.hpp"
#include "../storage/entryIndex.hpp"
#include <atomic>
#include <set>

namespace hc::operations
{
    // Native paths exclude equal/ancestor/descendant paths across all mutation kinds.
    // An archive's outer file participates in the same exclusion as native files.
    inline std::string FileOperationLane(const storage::Locator& At)
    {
        if (RemoteOuter(At)) return "path:" + RemoteKey(At.root_);
        if (At.kind_ != storage::LocatorKind::Plugin) return "path:" + FileOperationPath(At.root_);
        auto Path = At.root_; std::replace(Path.begin(), Path.end(), '/', '\\');
        for (auto& Letter : Path) if (Letter >= 'A' && Letter <= 'Z') Letter += 'a' - 'A';
        return "plugin:" + Path.substr(0, Path.find('\\'));
    }
    enum class FileOperation { Copy, Move, Delete, MakeDirectory, Rename };
    enum class DeleteMode { Permanent, Recycle };
    enum class ReadOnlyPolicy { Ask, Allow, Skip };
    // KeepBoth: 이름이 겹친 파일에 "이름 (2)" 를 붙여 둘 다 남긴다( offerKeepBoth_ 인 작업에서만 ).
    enum class ConflictPolicy { Ask, Replace, Skip, Number, RecycleIdentical, KeepBoth };
    // A rule resolves the whole group before submitting a native operation.
    // Callers without that evidence may never fall back to Ask or Replace.
    constexpr bool RequiresGroupResolution(ConflictPolicy Policy)
    {
        return Policy==ConflictPolicy::Number || Policy==ConflictPolicy::RecycleIdentical;
    }
    struct OperationSource
    {
        storage::EntrySnapshot entry_;
        std::shared_ptr<storage::IStorageProvider> reader_;
        std::shared_ptr<storage::IWritableStorage> writer_;
        // 복사 · 이동: 대상 폴더 아래에 둘 상대 폴더(\ 구분, 끝 구분자 없음). 평면 보기의 "폴더 구조 유지"가 채운다.
        // 비어 있으면 대상 폴더 바로 아래다. 없는 중간 폴더는 작업이 만든다.
        std::string relativeParent_;
        // 복사 · 이동: 대상에서 쓸 이름. 비어 있으면 원본의 이름을 쓴다.
        std::string targetName_;
    };
    struct FileOperationRequest
    {
        FileOperation operation_ = FileOperation::Copy;
        std::vector<OperationSource> sources_;
        std::shared_ptr<storage::ISelectionManifest> selection_;
        storage::Locator selectionRoot_;
        std::shared_ptr<storage::IWritableStorage> selectionWriter_;
        // Copy/move: destination directory. Mkdir/rename: complete destination.
        storage::Locator destination_;
        std::shared_ptr<storage::IWritableStorage> destinationWriter_;
        ConflictPolicy conflict_ = ConflictPolicy::Ask;
        // Selected archive inputs must survive extraction even between independent mounts.
        std::shared_ptr<const std::set<std::string>> protectedInputPaths_;
        // Shared only by the children of this job (selection pages and copy workers).
        std::shared_ptr<std::atomic<ConflictPolicy>> conflictDecision_;
        // A single-item helper preserves the caller's immutable overwrite
        // decision instead of making a fresh replacement decision after UAC.
        std::optional<storage::DestinationExpectation> approvedDestination_;
        bool confirmDelete_ = true;
        // Product UI opts in; headless callers retain terminal failure semantics.
        bool fileLockInteractions_ = false;
        bool calculateSizeBefore_ = true;
        // Internal composition of a bounded manifest page of regular files.
        // Preserve independent selected-root failures while sharing workers.
        bool continueSelectedFiles_ = false;
        bool deleteWhileListing_ = true;
        DeleteMode deleteMode_ = DeleteMode::Permanent;
        ReadOnlyPolicy readOnly_ = ReadOnlyPolicy::Ask;
        bool createParents_ = false;
        storage::CopyOptions copyOptions_;
        std::shared_ptr<IFileElevationService> elevation_;
        std::shared_ptr<FileElevationApproval> elevationApproval_;
        // Semicolon-separated basename wildcards. Directories are always visited;
        // excluded files keep their source parent alive during a filtered move.
        std::string includePattern_ = "*";
        // Extraction may visit directories while writing every file into one folder.
        bool preservePaths_ = true;
        std::uint64_t bytesPerSecondLimit_ = 0; // Zero means unlimited, per job.
        // Optional single-selection output name for copy/move.
        std::string destinationName_;
        // 휴지통에서 꺼내기: 이동에서도 들어오는 파일에 새 이름을 붙이는 선택과 '모두 둘 다 남기기' 를 준다.
        bool offerKeepBoth_ = false;
        // 화면에 보일 작업 종류. 없으면 operation_ 으로 정한다.
        std::optional<JobKind> presentation_;
        // 작업이 어떤 결과로든 끝날 때 작업 스레드에서 한 번 부른다( 다시 시도할 때마다 한 번 ).
        std::function<void()> finished_;
        std::size_t maxEntries_ = std::numeric_limits<std::size_t>::max();
        std::size_t maxDepth_ = 32;
        std::uint64_t maxBytes_ = std::numeric_limits<std::uint64_t>::max();
        std::string correlationId_;
    };
    inline bool IsValidCopyPattern(const std::string& Pattern)
    {
        if (Pattern.empty() || Pattern.size() > 4096 || Pattern.find_first_of("/\\:") != std::string::npos) return false;
        for (const auto Ch : Pattern) if (static_cast<unsigned char>(Ch) < 32) return false;
        for (std::size_t Begin = 0; Begin <= Pattern.size();) {
            const auto End = Pattern.find(';', Begin);
            if (Pattern.substr(Begin, End == std::string::npos ? End : End - Begin).find_first_not_of(' ') == std::string::npos) return false;
            if (End == std::string::npos) break;
            Begin = End + 1;
        }
        return true;
    }
    // Pure construction/validation, no I/O; allows coordinators to compose tasks
    // while retaining one scheduler job and one set of resource lanes.
    Result<PreparedJob> PrepareFileOperation(FileOperationRequest Request, storage::OperationContext Context = {});
    Result<JobHandle> SubmitFileOperation(JobScheduler& Scheduler, FileOperationRequest Request,
        storage::OperationContext Context = {});
}
