#pragma once
#include "collect/directoryCollector.hpp"
#include "UniqueLibs/indexSearchWire.hpp"
#include <QHash>
#include <QFile>
#include <QtCore/qt_windows.h>

namespace hc::index
{
    struct JournalPosition { quint64 id_ = 0; qint64 first_ = 0; qint64 next_ = 0; };
    struct FileChange { FileKey id_; quint32 reason_; quint32 attributes_; };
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
    private:
        HANDLE named_ = INVALID_HANDLE_VALUE;
        bool wait_ = false;
        HANDLE wake_ = nullptr;
        mutable std::vector<quint64> buffer_;
        HANDLE volume_ = INVALID_HANDLE_VALUE;
    };

    struct DeltaRecord {
        FileKey id_;
        std::optional<SearchRow> row_;
    };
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
        bool Append(qint64 NextUsn, const QList<DeltaRecord>& Records, bool IncludesSubtree = false);
    private:
        QString path_;
    };
}
