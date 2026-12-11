#pragma once
#include "collect/directoryCollector.hpp"
#include "UniqueLibs/indexSearchWire.hpp"
#include <QHash>
#include <QFile>
#include <QtCore/qt_windows.h>

namespace hc::index
{
    struct JournalPosition { quint64 id_ = 0; qint64 first_ = 0; qint64 next_ = 0; };
    struct FileChange { FileKey id_; quint32 reason_; quint32 attributes_; FileKey parent_; };
    class ChangeJournal
    {
    public:
        explicit ChangeJournal(const QString& Root, bool Service = false, bool NtfsWait = false, HANDLE Wake = nullptr);
        ~ChangeJournal();
        ChangeJournal(const ChangeJournal&) = delete;
        std::optional<JournalPosition> Position() const;
        bool WaitsForChanges() const { return wait_; }
        bool Read(JournalPosition& Cursor, QList<FileChange>& Changes, bool WaitAtEnd = true) const;
        std::optional<SearchRow> Current(FileKey Id, bool& MultipleLinks) const;
        std::optional<FileKey> KeyAt(const QString& Path) const;
    private:
        HANDLE named_ = INVALID_HANDLE_VALUE;
        bool wait_ = false;
        HANDLE wake_ = nullptr;
        mutable std::vector<quint64> buffer_;
        HANDLE volume_ = INVALID_HANDLE_VALUE;
    };

    inline constexpr FileKey ScopeRootKey{};
    // Directory sizes are derived from children. The stored directory size
    // records an enumeration failure without changing the v2 record layout.
    inline constexpr quint64 IncompleteFolder = UINT64_MAX;
    enum class EntryKind : quint8 { Present, Deleted, Excluded };
    struct TreeEntry {
        FileKey parent_{};
        QByteArray name_;
        quint64 size_ = 0, modified_ = 0;
        quint32 attributes_ = 0;
        EntryKind kind_ = EntryKind::Present;
        bool Incomplete() const { return (attributes_ & FILE_ATTRIBUTE_DIRECTORY) && size_ == IncompleteFolder; }
        quint64 Size() const { return attributes_ & FILE_ATTRIBUTE_DIRECTORY ? 0 : size_; }
    };
    struct DeltaRecord { FileKey id_; TreeEntry entry_; };
    struct Checkpoint {
        quint64 generation_;
        JournalPosition cursor_;
    };
    class DeltaFile
    {
    public:
        explicit DeltaFile(QString File) : path_(std::move(File)) {}
        bool Reset(const Checkpoint& Point);
        bool Load(Checkpoint& Point, QList<DeltaRecord>& Records);
        bool Append(qint64 NextUsn, const QList<DeltaRecord>& Records);
    private:
        QString path_;
    };
}
