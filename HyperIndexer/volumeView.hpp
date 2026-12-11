#pragma once
#include "segment/nameIndex.hpp"
#include "journal/changeJournal.hpp"
#include <memory>

namespace hc::index
{
    struct VolumeView {
        std::shared_ptr<const NameIndex> base_;
        struct FolderDelta { quint64 added_ = 0, removed_ = 0; };
        QHash<FileKey, TreeEntry> entries_;
        QHash<FileKey, QList<FileKey>> children_;
        QSet<FileKey> unreachable_;
        qsizetype orphanedCount_ = 0, displacedCount_ = 0, visibleChanges_ = 0;
        QSet<quint32> overridden_;
        QBitArray displaced_, orphaned_;
        QHash<FileKey, FolderDelta> sizeDeltas_;
        struct Node { FileKey key_; quint32 baseRow_ = VolumeRoot; };
        void ApplyTree(const QList<DeltaRecord>& Records);
        FileKey BaseParent(quint32 I) const;
        bool Suppressed(quint32 I) const;
        QString ActualPath(quint32 I) const;
        QString ActualPath(FileKey Key) const;
        SearchRow ActualRow(quint32 I) const;
        std::optional<SearchRow> ActualRow(FileKey Key) const;
        std::optional<Node> Locate(QStringView Path) const;
        std::optional<quint64> Folder(const QString& Path) const;
        bool HasIncompleteTree(FileKey Key) const { return incompleteTrees_.contains(Key); }
        bool VisitChildren(FileKey Parent, const std::function<bool(Node)>& Visit, bool IncludeHidden = false) const;
        bool VisitTree(FileKey Root, const std::function<bool(Node)>& Visit, const std::atomic_bool& Stop, bool IncludeHidden = false) const;
        struct PathPart { size_t first_, end_, rank_; QString oldPrefix_, newPrefix_; };
        const std::vector<PathPart>& PathParts() const { return pathParts_; }
        quint32 PathRowAt(size_t Rank) const;
        SearchRow OrderedPathRowAt(size_t Rank) const;
        qsizetype MarkBaseScope(QStringView Scope, QBitArray& Visible, const std::atomic_bool& Stop) const;
        qsizetype EntryCount() const;
        bool Compact(const QString& Destination, const std::atomic_bool& Stop) const;
        NameIndex::Selection Select(const SearchRequest& Request, const std::atomic_bool& Stop,
            const std::function<bool(const SearchRow&)>& Visible = {}) const;
    private:
        QString resolvePath(FileKey Key, quint32 BaseRow = VolumeRoot) const;
        bool childBefore(FileKey A, FileKey B) const;
        void applyFile(const DeltaRecord& Record, std::span<const quint32> Rows);
        void changeFolderBytes(FileKey Parent, quint64 Bytes, bool Add);
        void rebuildMarks();
        void rebuildSizes();
        void rebuildCompleteness();
        QSet<FileKey> incompleteTrees_;
        void rebuildPathOrder();
        const PathPart& pathPartAt(size_t Rank) const;
        std::vector<PathPart> pathParts_;
    };
}
