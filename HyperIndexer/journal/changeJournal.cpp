#include "stdafx.h"
#include "changeJournal.hpp"
#include <QCryptographicHash>
#include <QDir>
#include <QSaveFile>
#include <QScopeGuard>
#include <winioctl.h>
#include <io.h>

namespace hc::index
{
    ChangeJournal::ChangeJournal(const QString& Root, bool Service, bool NtfsWait, HANDLE Wake) : wake_(Wake)
    {
        wchar_t Mount[MAX_PATH + 1]{};
        const auto Native = QDir::toNativeSeparators(Root).toStdWString();
        if (VolumeId(Root).isEmpty() || !GetVolumePathNameW(Native.c_str(), Mount, MAX_PATH)) return;
        volume_ = CreateFileW(Mount, FILE_READ_ATTRIBUTES | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (!Service) return;
        wchar_t Volume[MAX_PATH + 1]{}, Fs[32]{};
        if (!GetVolumeNameForVolumeMountPointW(Mount, Volume, MAX_PATH)) return;
        auto Device = QString::fromWCharArray(Volume);
        if (Device.endsWith(u'\\')) Device.chop(1);
        named_ = CreateFileW(reinterpret_cast<LPCWSTR>(Device.utf16()), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        wait_ = named_ != INVALID_HANDLE_VALUE && NtfsWait
            && GetVolumeInformationW(Mount, nullptr, 0, nullptr, nullptr, nullptr, Fs, DWORD(std::size(Fs))) && !_wcsicmp(Fs, L"NTFS");
    }
    ChangeJournal::~ChangeJournal()
    {
        if (named_ != INVALID_HANDLE_VALUE) CloseHandle(named_);
        if (volume_ != INVALID_HANDLE_VALUE) CloseHandle(volume_);
    }
    std::optional<JournalPosition> ChangeJournal::Position() const
    {
        USN_JOURNAL_DATA_V2 Data{};
        DWORD Bytes = 0;
        if (named_ != INVALID_HANDLE_VALUE) {
            OVERLAPPED Read{};
            Read.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!Read.hEvent) return {};
            const auto Close = qScopeGuard([&] { CloseHandle(Read.hEvent); });
            if (!DeviceIoControl(named_, FSCTL_QUERY_USN_JOURNAL, nullptr, 0, &Data, sizeof(Data), &Bytes, &Read)
                && (GetLastError() != ERROR_IO_PENDING || !GetOverlappedResult(named_, &Read, &Bytes, TRUE))) return {};
        } else if (volume_ == INVALID_HANDLE_VALUE || !DeviceIoControl(volume_, FSCTL_QUERY_USN_JOURNAL, nullptr, 0,
            &Data, sizeof(Data), &Bytes, nullptr)) return {};
        if (Bytes < sizeof(USN_JOURNAL_DATA_V0)) return {};
        return JournalPosition{Data.UsnJournalID, Data.FirstUsn, Data.NextUsn};
    }
    bool ChangeJournal::Read(JournalPosition& Cursor, QList<FileChange>& Changes, bool WaitAtEnd) const
    {
        const auto End = Position();
        if (!End || Cursor.id_ != End->id_ || Cursor.next_ < End->first_ || Cursor.next_ > End->next_) return false;
        if ((!wait_ || !WaitAtEnd) && Cursor.next_ == End->next_) return true;
        READ_USN_JOURNAL_DATA_V1 Request{};
        Request.StartUsn = Cursor.next_;
        Request.ReasonMask = 0xffffffff;
        Request.UsnJournalID = Cursor.id_;
        Request.MinMajorVersion = 2;
        Request.MaxMajorVersion = 3;
        if (buffer_.empty()) buffer_.resize(128 * 1024);
        DWORD Bytes = 0;
        const DWORD Capacity = DWORD(buffer_.size() * sizeof(quint64));
        if (named_ != INVALID_HANDLE_VALUE) {
            OVERLAPPED Read{};
            Read.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!Read.hEvent) return false;
            const auto Close = qScopeGuard([&] { CloseHandle(Read.hEvent); });
            Request.BytesToWaitFor = wait_ && Cursor.next_ == End->next_ ? 1 : 0;
            if (!DeviceIoControl(named_, FSCTL_READ_USN_JOURNAL, &Request, sizeof(Request), buffer_.data(), Capacity, &Bytes, &Read)) {
                if (GetLastError() != ERROR_IO_PENDING) return false;
                const HANDLE Events[]{Read.hEvent, wake_};
                // A quiet journal sleeps in the kernel until a change, rebuild, stop or mount recheck.
                if (WaitForMultipleObjects(wake_ ? 2 : 1, Events, FALSE, wake_ ? 10000 : 500) != WAIT_OBJECT_0)
                    CancelIoEx(named_, &Read);
                if (!GetOverlappedResult(named_, &Read, &Bytes, TRUE))
                    return GetLastError() == ERROR_OPERATION_ABORTED;
            }
        } else if (!DeviceIoControl(volume_, FSCTL_READ_UNPRIVILEGED_USN_JOURNAL, &Request, sizeof(Request), buffer_.data(),
            Capacity, &Bytes, nullptr)) return false;
        if (Bytes < sizeof(USN)) return false;
        const auto* Data = reinterpret_cast<const char*>(buffer_.data());
        USN Next = 0;
        std::memcpy(&Next, Data, sizeof(Next));
        if (Next < Cursor.next_ || (Next == Cursor.next_ && Bytes > sizeof(USN))) return false;
        for (size_t At = sizeof(USN); At < Bytes;) {
            if (Bytes - At < sizeof(USN_RECORD_COMMON_HEADER)) return false;
            const auto* Head = reinterpret_cast<const USN_RECORD_COMMON_HEADER*>(Data + At);
            if (Head->RecordLength > Bytes - At || Head->RecordLength < sizeof(*Head) || Head->RecordLength % 8) return false;
            FileChange Change{};
            if (Head->MajorVersion == 2 && Head->RecordLength >= offsetof(USN_RECORD_V2, FileName)) {
                const auto* Entry = reinterpret_cast<const USN_RECORD_V2*>(Head);
                Change.id_ = {Entry->FileReferenceNumber, 0};
                Change.attributes_ = Entry->FileAttributes;
                Change.reason_ = Entry->Reason;
            } else if (Head->MajorVersion == 3 && Head->RecordLength >= offsetof(USN_RECORD_V3, FileName)) {
                const auto* Entry = reinterpret_cast<const USN_RECORD_V3*>(Head);
                std::memcpy(&Change.id_, &Entry->FileReferenceNumber, sizeof(FileKey));
                Change.attributes_ = Entry->FileAttributes;
                Change.reason_ = Entry->Reason;
            } else return false;
            Changes.append(Change);
            At += Head->RecordLength;
        }
        Cursor.next_ = Next;
        return true;
    }
    std::optional<SearchRow> ChangeJournal::Current(FileKey Id, bool& MultipleLinks) const
    {
        FILE_ID_DESCRIPTOR Descriptor{};
        Descriptor.dwSize = sizeof(Descriptor);
        Descriptor.Type = ExtendedFileIdType;
        std::memcpy(&Descriptor.ExtendedFileId, &Id, sizeof(Id));
        const auto Open = [&] { return OpenFileById(volume_, &Descriptor, FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT); };
        auto Handle = Open();
        if (Handle == INVALID_HANDLE_VALUE && !Id.high_) {
            Descriptor.Type = FileIdType;
            Descriptor.FileId.QuadPart = Id.low_;
            Handle = Open();
        }
        if (Handle == INVALID_HANDLE_VALUE) return {};
        const auto Close = qScopeGuard([&] { CloseHandle(Handle); });
        BY_HANDLE_FILE_INFORMATION Info{};
        if (!GetFileInformationByHandle(Handle, &Info)) return {};
        MultipleLinks = Info.nNumberOfLinks > 1 && !(Info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        std::wstring Path(512, L'\0');
        auto Length = GetFinalPathNameByHandleW(Handle, Path.data(), DWORD(Path.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (Length >= Path.size()) {
            if (Length > 32768) return {};
            Path.resize(Length + 1);
            Length = GetFinalPathNameByHandleW(Handle, Path.data(), DWORD(Path.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        }
        if (!Length || Length >= Path.size()) return {};
        auto Name = QString::fromWCharArray(Path.data(), Length);
        if (!Name.startsWith("\\\\?\\") || Name.startsWith("\\\\?\\UNC\\", Qt::CaseInsensitive)) return {};
        Name = QDir::fromNativeSeparators(Name.mid(4));
        return SearchRow{Name, (quint64(Info.nFileSizeHigh) << 32) | Info.nFileSizeLow,
            (quint64(Info.ftLastWriteTime.dwHighDateTime) << 32) | Info.ftLastWriteTime.dwLowDateTime, Info.dwFileAttributes};
    }

    namespace
    {
        QByteArray Digest(QByteArrayView Data)
        {
            return QCryptographicHash::hash(Data, QCryptographicHash::Sha256);
        }
        constexpr quint32 MaxBatch = 32u << 20;
        constexpr quint32 SubtreeBatch = 1u << 31;
    }

    bool DeltaFile::Reset(const Checkpoint& Point)
    {
        QSaveFile File(path_);
        QByteArray Header("HCIJ0001", 8);
        wire::Append(Header, Point.generation_);
        wire::Append(Header, Point.cursor_.id_);
        wire::Append(Header, Point.cursor_.next_);
        Header.append(Digest(Header));
        return File.open(QIODevice::WriteOnly) && File.write(Header) == Header.size() && File.commit();
    }

    bool DeltaFile::Load(Checkpoint& Point, QList<DeltaRecord>& Records)
    {
        QFile File(path_);
        if (!File.open(QIODevice::ReadWrite | QIODevice::ExistingOnly)) return false;
        const auto Raw = File.read(64);
        if (Raw.size() != 64 || !Raw.startsWith("HCIJ0001") || Digest(QByteArrayView(Raw).first(32)) != Raw.last(32)) return false;
        QByteArrayView Header = QByteArrayView(Raw).sliced(8, 24);
        if (!wire::Take(Header, Point.generation_) || !wire::Take(Header, Point.cursor_.id_) || !wire::Take(Header, Point.cursor_.next_)) return false;
        while (!File.atEnd()) {
            const auto At = File.pos();
            quint32 Length = 0;
            const auto Read = File.read(reinterpret_cast<char*>(&Length), sizeof(Length));
            if (Read != sizeof(Length)) return File.resize(At);
            if (Length < 12 || Length > MaxBatch) return false;
            if (File.size() - File.pos() < qint64(Length) + 32) return File.resize(At);
            const auto Data = File.read(Length);
            if (Digest(Data) != File.read(32)) return false;
            QByteArrayView Input(Data);
            qint64 Next = 0;
            quint32 Count = 0;
            if (!wire::Take(Input, Next) || Next < Point.cursor_.next_ || !wire::Take(Input, Count)) return false;
            Count &= ~SubtreeBatch;
            if (Count > Length / 17) return false;
            for (quint32 I = 0; I < Count; ++I) {
                DeltaRecord Record{};
                quint8 Present = 0;
                if (!wire::Take(Input, Record.id_) || !wire::Take(Input, Present) || Present > 1) return false;
                if (Present) {
                    SearchRow Row{};
                    if (!wire::TakeText(Input, Row.path_) || !wire::Take(Input, Row.size_) || !wire::Take(Input, Row.modified_)
                        || !wire::Take(Input, Row.attributes_)) return false;
                    Record.row_ = std::move(Row);
                }
                Records.append(std::move(Record));
            }
            if (!Input.empty()) return false;
            Point.cursor_.next_ = Next;
        }
        return true;
    }

    bool DeltaFile::Append(qint64 NextUsn, const QList<DeltaRecord>& Records, bool IncludesSubtree)
    {
        QByteArray Body;
        wire::Append(Body, NextUsn);
        // Readers that cannot replay directory deltas reject this count and rebuild the volume.
        wire::Append(Body, quint32(Records.size()) | (IncludesSubtree ? SubtreeBatch : 0));
        for (const auto& Record : Records) {
            wire::Append(Body, Record.id_);
            wire::Append(Body, quint8(Record.row_.has_value()));
            if (Record.row_) {
                wire::AppendText(Body, Record.row_->path_); wire::Append(Body, Record.row_->size_);
                wire::Append(Body, Record.row_->modified_); wire::Append(Body, Record.row_->attributes_);
            }
            if (Body.size() > MaxBatch) return false;
        }
        QFile File(path_);
        if (!File.open(QIODevice::ReadWrite) || File.size() < 64 || !File.seek(File.size())) return false;
        QByteArray Block;
        wire::Append(Block, quint32(Body.size()));
        Block.append(Body).append(Digest(Body));
        return File.write(Block) == Block.size() && File.flush()
            && FlushFileBuffers(reinterpret_cast<HANDLE>(_get_osfhandle(File.handle())));
    }
}
