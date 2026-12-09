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
        quint32 nameOffset_;
        quint32 attributes_;
        quint64 size_;
        quint64 modified_;
        FileKey id_;
    };
    struct CollectedTree {
        QByteArray names_;
        std::vector<DirectoryEntry> entries_;
        std::vector<quint32> incomplete_;
        quint64 skippedDirectories_ = 0;
    };

    bool CollectDirectory(const QString& Root, const ScopeRules& Exclude, CollectedTree& Tree, const std::atomic_bool& Stop,
        quint32 EntryLimit = VolumeRoot, unsigned WorkerLimit = UINT_MAX);
    QStringList LocalRoots(bool Removable);
    QString VolumeId(const QString& Root);
}
