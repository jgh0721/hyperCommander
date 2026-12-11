#pragma once

/// 모듈
#include "bodyStore.hpp"
#include "collect/directoryCollector.hpp"
#include "segment/segmentFile.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QHash>
#include <QBitArray>
#include <QList>
#include <QSet>
#include <atomic>
#include <functional>
#include <memory>

class QFile;

namespace hc::index::content
{
    class ContentSegmentReader;
    inline constexpr ContentId NoContent = 0;

    struct ContentKey
    {
        std::array<uint8_t, 32> sha256_{};
        uint64_t originalBytes_ = 0;
        uint32_t extractor_ = 0, version_ = 0;
        auto operator<=>(const ContentKey&) const = default;
    };
    size_t qHash(const ContentKey& Key, size_t Seed = 0) noexcept;

    struct FileMeta
    {
        uint64_t size_ = 0, modified_ = 0;
        uint32_t format_ = 0, attributes_ = 0;
        auto operator<=>(const FileMeta&) const = default;
    };

    enum class DocState : uint8_t { Indexed, Truncated, Failed, Excluded, Removed };
    struct DocStatus
    {
        DocState state_ = DocState::Indexed;
        uint8_t reason_ = 0;
        uint16_t reserved_ = 0;
        bool Searchable() const { return state_ == DocState::Indexed || state_ == DocState::Truncated; }
        bool operator==(const DocStatus&) const = default;
    };

    struct CatalogFile
    {
        FileKey key_{};
        FileMeta meta_;
        ContentId content_ = NoContent;
        DocStatus status_;
        bool operator==(const CatalogFile&) const = default;
    };
    struct CatalogContent
    {
        ContentKey key_;
        uint64_t refOffset_ = 0;
        ContentId id_ = NoContent;
        uint32_t refCount_ = 0;
        DocStatus status_;
        uint32_t reserved_ = 0;
    };
    static_assert(sizeof(CatalogFile) == 48 && sizeof(CatalogContent) == 72);

    struct CatalogStats
    {
        uint64_t files_ = 0, documents_ = 0, contents_ = 0, failed_ = 0, truncated_ = 0;
    };

    struct ReconcileChange { FileKey key_; bool removed_; };
    using NameVisitor = std::function<bool(FileKey, const FileMeta&)>;
    using NameSnapshot = std::function<bool(const NameVisitor&)>;

    struct CatalogSections
    {
        QByteArray files_, refs_, contents_, hashes_, tomb_;
    };

    class ContentCatalog
    {
    public:
        using OverlayRefs = QMultiHash<ContentId, FileKey>;
        struct References
        {
            std::span<const FileKey> base_;
            OverlayRefs::const_iterator overlayFirst_, overlayEnd_;
            bool edited_ = false;
        };

        bool Open(std::shared_ptr<const ContentSegmentReader> Base, bool KeepUnreferenced = false);
        bool Replay(QByteArrayView Files, QByteArrayView Contents);
        void Apply(const CatalogFile& File);
        bool Add(const CatalogContent& Content);
        ContentId NextId() const;
        std::optional<CatalogFile> File(FileKey Key) const;
        std::optional<CatalogContent> Content(ContentId Id) const;
        std::optional<CatalogContent> Find(const ContentKey& Key) const;
        uint64_t RefCount(ContentId Id) const;
        std::optional<References> RefKeys(ContentId Id) const;
        bool RefChanged(FileKey Key) const { return changes_.contains(Key); }
        bool VisitRefs(ContentId Id, const std::function<bool(const CatalogFile&)>& Visit) const;
        bool VisitRefKeys(ContentId Id, const std::function<bool(FileKey)>& Visit) const;
        bool VisitFiles(const std::function<bool(const CatalogFile&)>& Visit) const;
        bool VisitContents(const std::function<bool(const CatalogContent&)>& Visit) const;
        std::optional<std::vector<ReconcileChange>> Reconcile(const NameSnapshot& Snapshot) const;
        CatalogSections BuildBase(DocumentId SegmentDocuments) const;
        bool WriteBase(const std::array<QFile*, format::CatalogSections.size()>& Files, DocumentId SegmentDocuments,
            const std::atomic_bool* Cancel) const;
        std::array<SegmentStreamSection, format::CatalogSections.size()> CheckpointSections(const std::atomic_bool* Cancel) const;
        CatalogStats Stats() const { return stats_; }
        uint64_t OverlayBytes() const;
    private:
        struct ContentBlock
        {
            uint64_t present_ = 0;
            uint32_t first_ = 0;
        };
        std::span<const CatalogFile>::iterator baseFile(FileKey Key) const;
        std::span<const CatalogContent>::iterator baseContent(ContentId Id) const;
        bool visitRefKeys(ContentId Id, const std::function<bool(FileKey, bool)>& Visit) const;
        bool visitSortedRefKeys(ContentId Id, std::vector<FileKey>& Added, const std::function<bool(FileKey)>& Visit) const;
        bool visitContents(const std::function<bool(const CatalogContent&)>& Visit, bool KeepUnreferenced) const;
        void markBaseEdit(ContentId Id);
        void changeRef(ContentId Id, int Change);

        std::shared_ptr<const ContentSegmentReader> base_;
        std::span<const CatalogFile> files_;
        std::span<const CatalogContent> contents_;
        std::span<const FileKey> refs_;
        std::span<const uint32_t> hashes_;
        QList<ContentBlock> contentBlocks_;
        QHash<FileKey, CatalogFile> changes_;
        QHash<ContentId, CatalogContent> added_;
        QHash<ContentKey, ContentId> addedKeys_;
        OverlayRefs overlayRefs_;
        QHash<ContentId, int64_t> refDeltas_;
        QBitArray baseEdits_, baseUnreferenced_;
        CatalogStats stats_;
        ContentId maxId_ = NoContent;
    };
}
