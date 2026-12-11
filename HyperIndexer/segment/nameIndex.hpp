#pragma once
#include "segmentFile.hpp"
#include "gramIndex.hpp"
#include "UniqueLibs/indexSearchWire.hpp"
#include "collect/directoryCollector.hpp"
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QBitArray>
#include <span>
#include <optional>
#include <functional>

namespace hc::index
{

    struct VolumeView;

    class NameIndex
    {
    public:
        static bool Build(const QString& Root, const QString& Destination, const ScopeRules& Exclude, const std::atomic_bool& Stop, bool RawNtfs = false);
        std::span<const quint32> Find(FileKey Id) const;
        SearchRow Row(quint32 Index) const;
        QByteArrayView FileName(quint32 Index) const { return name(Index); }
        std::optional<std::vector<quint32>> Subtree(quint32 Root, size_t Limit, const std::atomic_bool& Stop) const;
        FileKey FileId(quint32 Index) const { return id(Index); }
        // 경로를 만들지 않고 행을 훑는 쪽(본문 색인 Reconcile)용. 부모 행 번호는 자식보다 작다(볼륨 루트 바로 아래면 VolumeRoot).
        quint32 Parent(quint32 Index) const { return Index < parents_.size() ? parents_[Index] : VolumeRoot; }
        quint64 Size(quint32 Index) const { return Index < sizes_.size() ? sizes_[Index] : 0; }
        quint64 Modified(quint32 Index) const { return Index < modified_.size() ? modified_[Index] : 0; }
        bool Open(const QString& File, const QString& CurrentRoot);
        quint32 Attributes(quint32 I) const
        {
            if (I >= parents_.size()) return 0;
            return attrCodes_.empty() ? attributes_[I] : attributes_[attrCodes_[I]];
        }
        quint64 TreeSize(quint32 I) const { return I < Count() && !incomplete(I) ? folderSize(I) : 0; }
        quint64 StoredTreeSize(quint32 I) const { return I == VolumeRoot ? totalSize_ : folderSize(I); }
        const std::vector<quint32>& IncompleteFolders() const { return incompleteFolders_; }
        bool CompleteTree(quint32 I) const { return I == VolumeRoot ? complete_ : !incomplete(I); }
        std::span<const quint32> Children(quint32 Parent) const;
        std::span<const quint32> DescendantCandidates(quint32 Parent) const;
        bool IsDescendant(quint32 Row, quint32 Parent) const;
        const QString& Collector() const { return collector_; }
        qsizetype Count() const { return parents_.size(); }
        const QString& Root() const { return root_; }
        QString PathOf(quint32 Index) const;
        std::optional<quint32> Locate(const QString& Path, QBitArray* Matches = nullptr, Qt::CaseSensitivity Case = Qt::CaseInsensitive) const;
        std::optional<quint64> FolderSize(const QString& Path) const;
        struct Selection {
            QBitArray base_;
            bool nameRanks_ = false;
            std::vector<quint32> orderedRows_;
            QList<SearchRow> delta_;
            quint64 count_ = 0;
        };
        Selection Select(const SearchRequest& Request, const std::atomic_bool& Stop, const VolumeView& View,
            const std::function<bool(const SearchRow&)>& Visible) const;
        std::span<const quint32> Sorted(SortColumn Column) const;
    private:
        friend struct VolumeView;
        static bool Pack(const QString& Root, const QString& Destination, CollectedTree& Tree,
            const std::atomic_bool& Stop, const QString& Collector);
        QByteArrayView name(quint32 Index) const;
        std::span<const quint32> subtreeCandidates(QStringView Directory) const;
        SegmentFile file_;
        QString root_, collector_;
        quint64 folderSize(quint32 Index) const;
        bool incomplete(quint32 Index) const;
        FileKey id(quint32 Index) const { return idLow_.empty() ? ids_[Index] : FileKey{idLow_[Index], idHigh_}; }
        QByteArrayView runName(quint32 Run) const;
        quint32 runId(quint32 I) const;
        QByteArrayView names_, postings_, directoryBits_, rowRuns24_;
        std::span<const quint32> letterMasks_;
        std::span<const quint32> runStarts_, runOffsets_, folders_, incompleteRows_;
        std::span<const quint64> idLow_;
        quint64 idHigh_ = 0;
        bool grouped_ = false;
        std::span<const PostingRange> dictionary_;
        std::span<const quint32> offsets_, parents_, attributes_, byName_, byPath_, bySize_, byModified_;
        std::span<const FileKey> ids_;
        std::span<const quint32> byId_;
        std::span<const quint64> sizes_, modified_, folderSizes_;
        std::span<const quint8> incomplete_, attrCodes_;
        std::vector<quint32> incompleteFolders_;
        bool complete_ = false;
        quint64 totalSize_ = 0;
    };
}
