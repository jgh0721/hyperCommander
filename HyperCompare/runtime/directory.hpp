#pragma once
#include "core/compare.hpp"
#include "commonLibs/storage/storage.hpp"
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <array>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <QMap>
#include <QStringList>

namespace hc::compare
{
    inline bool DirectoryContentEqual(const QString& Status) { return Status == "Equal" || Status == "Equivalent"; }
    inline bool DirectoryConfirmedDifference(const QString& Status)
    { return !Status.isEmpty() && Status != "Pending" && Status != "Error" && !DirectoryContentEqual(Status); }
    struct Request;
    struct Result;
    struct DirectoryPolicy
    {
        QStringList include_, exclude_;
        QString level_ = "bytes";
        bool caseSensitive_ = false;
    };
    struct DirectoryLink { QByteArray data_; QString target_; };
    struct DirectoryEntry
    {
        QString path_;
        std::optional<storage::ResourceRevision> revision_;
        std::uint64_t size_ = 0;
        std::int64_t createdUtcMs_ = 0, modifiedUtcMs_ = 0;
        std::uint32_t attributes_ = 0;
        bool directory_ = false;
        std::shared_ptr<const DirectoryLink> link_;
    };
    // Keep native locators and provider session IDs out of the per-entry inventory.
    using DirectoryTree = QMap<QString, DirectoryEntry>;
    struct DirectoryRow
    {
        struct Side { QString path_; std::uint64_t size_ = 0; std::int64_t modified_ = 0; bool present_ = false, directory_ = false, reparse_ = false; std::shared_ptr<const DirectoryLink> link_; };
        QString path_;
        std::array<Side, 3> sides_;
        std::array<quint8, 4> statuses_{};
        bool lineEndingsOnly_ = false;
        QJsonArray errors_;
        DirectoryRow() = default;
        explicit DirectoryRow(const QJsonObject& Object);
        QJsonObject toObject() const;
        QString Status(int Index = 0) const;
    };
    // Implicit sharing preserves cheap Result/model copies; JSON is materialized only on demand.
    class DirectoryEntries : public QList<DirectoryRow>
    {
    public:
        DirectoryEntries() = default;
        DirectoryEntries(const QJsonArray& Array) { reserve(Array.size()); for (const auto& value : Array) append(value.toObject()); }
        using QList<DirectoryRow>::append;
        void append(const QJsonObject& Object) { QList<DirectoryRow>::append(DirectoryRow(Object)); }
        QJsonArray Json() const { QJsonArray result; for (const auto& row : *this) result.append(row.toObject()); return result; }
    };
    struct DirectoryProgress
    {
        DirectoryEntries rows_;
        QString phase_, currentPath_;
        quint64 serverHashes_ = 0, receivedBytes_ = 0;
        quint64 comparedBytes_ = 0, fileBytes_ = 0;
        int side_ = -1; // -1: final comparison row; -2: mixed-side discovery batch.
        qsizetype processed_ = 0, total_ = 0;
    };
    class DirectoryProgressChannel
    {
    public:
        void Push(DirectoryProgress Value, const Budget& Limits);
        std::optional<DirectoryProgress> Take(qsizetype Limit = 512);
        // Installed before the worker starts. Only an empty-to-nonempty
        // transition posts a notification to the owning window.
        std::function<void()> ready_;
        void Wake() { space_.notify_all(); }
        bool HasRows();
        quint64 traceId_ = 0;
        // Set before scheduling a case-sensitive remote comparison.
        bool caseSensitive_ = false;
        void SetVisible(QStringList Paths);
        QStringList TakePriorities(std::optional<QStringList>* Visible = nullptr);
        void Prioritize(const QString& Path);
        QString Priority();
    private:
        std::mutex mutex_;
        std::deque<DirectoryProgress> queue_;
        std::condition_variable space_;
        QString priority_;
        QStringList priorities_;
        std::optional<QStringList> visible_;
        qsizetype offset_ = 0;
    };
    struct DirectorySnapshot
    {
        QString root_;
        storage::EntrySnapshot entry_;
        DirectoryTree entries_;
        storage::EntrySnapshot Expand(const DirectoryEntry& Entry) const;
        QMap<QString, QString> issues_; // Incomplete subtrees use the same comparison keys as entries.
        QMap<QString, storage::EntrySnapshot> remoteEntries_; // Preserve raw names and provider revisions.
        bool caseSensitive_ = false;
        qsizetype excluded_ = 0; // Filtered entries per root. A pruned directory counts once.
    };
    DirectorySnapshot CaptureDirectory(const QString& Root, const DirectoryPolicy& Policy, const Budget& Limits, bool AllowIncomplete = false, const std::function<void(const DirectoryEntry&)>& Discovered = {});
    void ValidateDirectory(const DirectorySnapshot& Snapshot, const DirectoryPolicy& Policy, const Budget& Limits);
    void CompareDirectory(const Request& Input, Result& Value, const Budget& Limits);
    void ProjectDirectoryPair(const Request& Input, const Result& Comparison, Request& PairInput, Result& PairComparison, const Budget& Limits);
}
