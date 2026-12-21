#pragma once

/// 모듈
#include "contentCatalog.hpp"
#include "contentJournal.hpp"
#include "contentQuery.hpp"
#include "foldPolicy.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <atomic>
#include <future>
#include <span>

namespace hc::index::content
{
    struct VolumeOptions
    {
        uint32_t updateRows_ = format::UpdatePostingLimit;
        uint32_t buildRows_ = format::BuildPostingLimit;
        uint64_t updateBytes_ = format::DeltaByteLimit;
        uint32_t commitSeconds_ = format::CommitIntervalSeconds;
        bool props_ = false;
    };

    struct VolumeStats
    {
        CatalogStats catalog_;
        uint64_t generation_ = 0, baseBytes_ = 0, journalBytes_ = 0;
        uint64_t basePostings_ = 0, deltaPostings_ = 0, activeRecordBytes_ = 0;
        uint32_t deltaRecords_ = 0;
        bool foldDeferredForSpace_ = false;
        uint64_t lastBaseFoldSeconds_ = 0;
        uint64_t liveJournalBytes_ = 0, runBytes_ = 0, compactBytesWritten_ = 0, nextCompactBytes_ = 0;
    };

    using ContentFilter = std::function<bool(const CatalogFile&)>;
    using ContentOrder = std::function<bool(FileKey, FileKey)>;
    using ContentRanks = std::function<bool(std::span<const FileKey>, std::span<quint64>)>;

    struct VolumePage
    {
        std::vector<FileKey> rows_;
        uint64_t count_ = 0;
        bool approximate_ = false;
    };

    struct VolumeFile
    {
        FileMeta meta_;
        std::optional<ContentKey> content_;
        DocStatus status_;
    };

    class VolumeSearch : public std::enable_shared_from_this<VolumeSearch>
    {
    public:
        ~VolumeSearch();
        bool VisitCandidates(const std::function<bool(FileKey)>& Visit) const;
        std::optional<VolumePage> Page(uint64_t Offset, uint32_t Limit, const std::atomic_bool* Cancel = nullptr) const;
        std::optional<uint64_t> ExactCount(const std::atomic_bool* Cancel = nullptr) const;
        // 대기 중 검색 객체가 사라지면 알림에는 nullopt를 전달한다.
        std::future<void> CountAsync(std::shared_ptr<const std::atomic_bool> Cancel,
            std::function<void(std::optional<uint64_t>)> Notify) const;
    private:
        friend class VolumeStore;
        struct State;
        explicit VolumeSearch(std::unique_ptr<State> State);
        std::unique_ptr<State> state_;
    };

    class VolumeStore
    {
    public:
        VolumeStore(QString DataFolder, QString VolumeKey, VolumeOptions Options = {});
        ~VolumeStore();
        bool Open();
        bool HasContent(const ContentKey& Key) const;
        std::optional<VolumeFile> File(FileKey Key) const;
        bool Upsert(FileKey File, FileMeta Meta, const ContentKey& Key, std::optional<QString> NormalizedBody, DocStatus Status = {});
        bool Remove(FileKey File);
        bool UpsertProps(FileKey File, FileMeta Meta, QByteArray Bytes);
        std::optional<QString> ReadBody(FileKey File, uint64_t Size, uint64_t Modified, const std::atomic_bool& Cancel) const;
        std::optional<QByteArray> CommittedProps(FileKey File) const;
        bool Relocate(FileKey File, FileMeta Meta);
        bool Commit(std::optional<ContentCursor> Cursor = std::nullopt);
        ContentCursor Cursor() const;
        VolumeStats Stats() const;
        std::optional<std::vector<ReconcileChange>> Reconcile(const NameSnapshot& Snapshot) const;
        // Ranks가 있으면 후보 키 전체의 순위를 한 번 받아 (순위, 파일 키) 순으로 정렬한다.
        std::shared_ptr<VolumeSearch> Search(QStringView Query, const ContentFilter& Filter = {}, const ContentOrder& Order = {},
            const std::atomic_bool* Cancel = nullptr, ContentBoundary Boundary = ContentBoundary::None,
            const ContentRanks& Ranks = {}) const;
        bool RebuildBase(const std::atomic_bool* Cancel = nullptr);
        FoldAction FoldIfNeeded(FoldConditions Conditions, const std::atomic_bool* Cancel = nullptr);
        void SetCommitObserver(CommitObserver Observer);
    private:
        bool ensureBuildCatalogRoom();
        bool rebuildBase(const std::atomic_bool* Cancel, bool BuildCheckpoint);
        struct State;
        std::unique_ptr<State> state_;
    };
}
