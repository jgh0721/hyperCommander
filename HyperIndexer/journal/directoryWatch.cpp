#include "stdafx.h"
#include "directoryWatch.hpp"
#include <QDir>

namespace hc::index
{
    DirectoryWatch::DirectoryWatch(const QString& Root, QStringList Excluded, QString Within)
        : root_(Root), within_(std::move(Within)), excluded_(std::move(Excluded))
    {
        const auto Path = QDir::toNativeSeparators(Root).toStdWString();
        directory_ = CreateFileW(Path.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (directory_ == INVALID_HANDLE_VALUE) return;
        read_.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (read_.hEvent) begin();
    }
    DirectoryWatch::~DirectoryWatch()
    {
        if (active_) {
            CancelIoEx(directory_, &read_);
            DWORD Ignored = 0;
            GetOverlappedResult(directory_, &read_, &Ignored, TRUE);
        }
        if (read_.hEvent) CloseHandle(read_.hEvent);
        if (directory_ != INVALID_HANDLE_VALUE) CloseHandle(directory_);
    }
    bool DirectoryWatch::begin()
    {
        ResetEvent(read_.hEvent);
        const DWORD Reasons = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE
            | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_ATTRIBUTES | FILE_NOTIFY_CHANGE_SECURITY;
        active_ = ReadDirectoryChangesW(directory_, data_.data(), DWORD(data_.size()), TRUE, Reasons, nullptr, &read_, nullptr) != FALSE;
        return active_;
    }
    bool DirectoryWatch::Changed()
    {
        if (!active_ || WaitForSingleObject(read_.hEvent, 0) != WAIT_OBJECT_0) return false;
        DWORD Length = 0;
        active_ = false;
        bool Dirty = !GetOverlappedResult(directory_, &read_, &Length, FALSE) || !Length;
        for (size_t At = 0; !Dirty && At < Length;) {
            constexpr auto Fixed = offsetof(FILE_NOTIFY_INFORMATION, FileName);
            if (Length - At < Fixed) { Dirty = true; break; }
            const auto& Entry = *reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(data_.data() + At);
            if (Entry.FileNameLength % 2 || Entry.FileNameLength > Length - At - Fixed) { Dirty = true; break; }
            const auto Relative = QDir::fromNativeSeparators(QString::fromWCharArray(Entry.FileName, Entry.FileNameLength / 2));
            const auto Path = QDir(root_).filePath(Relative);
            const auto Parts = Relative.split('/');
            bool Skip = !within_.isEmpty() && Path.compare(within_, Qt::CaseInsensitive) && !Path.startsWith(within_ + '/', Qt::CaseInsensitive);
            for (const auto& Exclude : excluded_) {
                if (Skip) break;
                if (QDir::isAbsolutePath(Exclude)) Skip = !Path.compare(Exclude, Qt::CaseInsensitive) || Path.startsWith(Exclude + '/', Qt::CaseInsensitive);
                else Skip = Parts.contains(Exclude, Qt::CaseInsensitive);
                if (Skip) break;
            }
            Dirty = !Skip;
            if (!Entry.NextEntryOffset) break;
            if (Entry.NextEntryOffset > Length - At || Entry.NextEntryOffset < Fixed + Entry.FileNameLength || Entry.NextEntryOffset % 4) { Dirty = true; break; }
            At += Entry.NextEntryOffset;
        }
        begin();
        return Dirty;
    }
}
