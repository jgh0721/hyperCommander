#pragma once

#include <QByteArray>
#include "scopeRules.hpp"
#include <QStringList>
#include <atomic>
#include <compare>
#include <QHashFunctions>
#include <vector>

namespace hc::index
{
    inline constexpr quint32 VolumeRoot = UINT32_MAX;
    struct FileKey {
        quint64 low_; quint64 high_;
        auto operator<=>(const FileKey&) const = default;
    };
    inline size_t qHash(const FileKey& Id, size_t Seed = 0) noexcept { return qHashMulti(Seed, Id.low_, Id.high_); }
    struct DirectoryEntry {
        quint32 parent_;
        quint32 attributes_;
        quint64 size_;
        quint64 modified_;
        FileKey id_;
    };
    struct CollectedTree {
        QByteArray names_;
        std::vector<quint32> parents_, nameOffsets_, attributes_;
        std::vector<quint64> sizes_, modified_;
        std::vector<FileKey> ids_;
        std::vector<quint32> incomplete_;
        quint64 skippedDirectories_ = 0;

        size_t Count() const { return parents_.size(); }
        void Reserve(size_t Count)
        {
            parents_.reserve(Count);
            nameOffsets_.reserve(Count);
            attributes_.reserve(Count);
            sizes_.reserve(Count);
            modified_.reserve(Count);
            ids_.reserve(Count);
        }
        bool Append(QByteArrayView Name, quint32 Parent, quint32 Attributes, quint64 Size, quint64 Modified, FileKey Id)
        {
            if (Name.isEmpty() || Count() >= VolumeRoot || quint64(names_.size()) + Name.size() + 1 > UINT32_MAX) return false;
            parents_.push_back(Parent);
            nameOffsets_.push_back(quint32(names_.size()));
            attributes_.push_back(Attributes);
            sizes_.push_back(Size);
            modified_.push_back(Modified);
            ids_.push_back(Id);
            names_.append(Name).append('\0');
            return true;
        }
        DirectoryEntry Row(size_t I) const
        {
            return {parents_[I], attributes_[I], sizes_[I], modified_[I], ids_[I]};
        }
        QByteArrayView Name(size_t I) const
        {
            const auto End = I + 1 < Count() ? qsizetype(nameOffsets_[I + 1]) : names_.size();
            return QByteArrayView(names_).sliced(nameOffsets_[I], End - nameOffsets_[I] - 1);
        }
    };

    bool CollectDirectory(const QString& Root, const ScopeRules& Exclude, CollectedTree& Tree, const std::atomic_bool& Stop,
        quint32 EntryLimit = VolumeRoot, unsigned WorkerLimit = UINT_MAX, FileKey ExpectedRoot = {});
    QStringList LocalRoots(bool Removable);
    QString VolumeId(const QString& Root);
}
