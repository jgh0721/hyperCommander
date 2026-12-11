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
                Change.parent_ = {Entry->ParentFileReferenceNumber, 0};
                Change.attributes_ = Entry->FileAttributes;
                Change.reason_ = Entry->Reason;
            } else if (Head->MajorVersion == 3 && Head->RecordLength >= offsetof(USN_RECORD_V3, FileName)) {
                const auto* Entry = reinterpret_cast<const USN_RECORD_V3*>(Head);
                std::memcpy(&Change.id_, &Entry->FileReferenceNumber, sizeof(FileKey));
                std::memcpy(&Change.parent_, &Entry->ParentFileReferenceNumber, sizeof(FileKey));
                Change.attributes_ = Entry->FileAttributes;
                Change.reason_ = Entry->Reason;
            } else return false;
            Changes.append(Change);
            At += Head->RecordLength;
        }
        Cursor.next_ = Next;
        return true;
    }
    std::optional<FileKey> ChangeJournal::KeyAt(const QString& Path) const
    {
        const auto Native = QStringLiteral("\\\\?\\") + QDir::toNativeSeparators(Path);
        const auto File = CreateFileW(reinterpret_cast<LPCWSTR>(Native.utf16()), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (File == INVALID_HANDLE_VALUE) return {};
        const auto Close = qScopeGuard([&] { CloseHandle(File); });
        struct { quint64 serial_; FileKey key_; } Id{};
        return GetFileInformationByHandleEx(File, static_cast<FILE_INFO_BY_HANDLE_CLASS>(18), &Id, sizeof(Id))
            ? std::optional(Id.key_) : std::nullopt;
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
        // The name segment stores raw byte lengths only for files, even on filesystems
        // that report storage allocated to a directory's index.
        const auto Size = Info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? 0
            : (quint64(Info.nFileSizeHigh) << 32) | Info.nFileSizeLow;
        return SearchRow{Name, Size, (quint64(Info.ftLastWriteTime.dwHighDateTime) << 32)
            | Info.ftLastWriteTime.dwLowDateTime, Info.dwFileAttributes};
    }

    namespace
    {
        QByteArray Digest(QByteArrayView Data)
        {
            return QCryptographicHash::hash(Data, QCryptographicHash::Sha256);
        }
        constexpr quint32 MaxBatch = 32u << 20;
        constexpr quint32 Continuation = 1u << 31;
        constexpr qsizetype BatchPrefix = sizeof(qint64) + sizeof(quint32);
        constexpr qsizetype FixedRecord = 2 * sizeof(FileKey) + sizeof(quint8) + sizeof(quint32) + 2 * sizeof(quint64) + sizeof(quint32);

        void AppendEntry(QByteArray& Bytes, const DeltaRecord& Record)
        {
            const auto& Entry = Record.entry_;
            wire::Append(Bytes, Record.id_);
            wire::Append(Bytes, quint8(Entry.kind_));
            wire::Append(Bytes, Entry.parent_);
            wire::Append(Bytes, quint32(Entry.name_.size()));
            Bytes.append(Entry.name_);
            wire::Append(Bytes, Entry.size_);
            wire::Append(Bytes, Entry.modified_);
            wire::Append(Bytes, Entry.attributes_);
        }

        bool TakeEntry(QByteArrayView& Bytes, DeltaRecord& Record)
        {
            quint8 Kind = 0;
            quint32 NameLength = 0;
            auto& Entry = Record.entry_;
            if (!wire::Take(Bytes, Record.id_) || Record.id_ == ScopeRootKey || !wire::Take(Bytes, Kind)
                || Kind > quint8(EntryKind::Excluded) || !wire::Take(Bytes, Entry.parent_)
                || !wire::Take(Bytes, NameLength) || NameLength > Bytes.size()) return false;
            Entry.kind_ = EntryKind(Kind);
            Entry.name_ = Bytes.first(NameLength).toByteArray();
            Bytes = Bytes.sliced(NameLength);
            if (Entry.kind_ == EntryKind::Present && (Entry.name_.isEmpty() || Entry.name_.contains('/')
                || Entry.name_.contains(char(92)) || Entry.name_.contains(char(0)) || Entry.name_ == "." || Entry.name_ == "..")) return false;
            return wire::Take(Bytes, Entry.size_) && wire::Take(Bytes, Entry.modified_) && wire::Take(Bytes, Entry.attributes_);
        }
    }

    bool DeltaFile::Reset(const Checkpoint& Point)
    {
        QSaveFile File(path_);
        QByteArray Header("HCIJ0002", 8);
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
        if (Raw.size() != 64 || !Raw.startsWith("HCIJ0002") || Digest(QByteArrayView(Raw).first(32)) != Raw.last(32)) return false;
        QByteArrayView Header = QByteArrayView(Raw).sliced(8, 24);
        if (!wire::Take(Header, Point.generation_) || !wire::Take(Header, Point.cursor_.id_) || !wire::Take(Header, Point.cursor_.next_)) return false;
        qint64 Transaction = -1, PendingUsn = 0;
        qsizetype Committed = Records.size();
        const auto Trim = [&](qint64 At) {
            Records.resize(Committed);
            return File.resize(Transaction < 0 ? At : Transaction);
        };
        while (!File.atEnd()) {
            const auto At = File.pos();
            quint32 Length = 0;
            if (File.read(reinterpret_cast<char*>(&Length), sizeof(Length)) != sizeof(Length)) return Trim(At);
            if (Length < BatchPrefix || Length > MaxBatch) return false;
            if (File.size() - File.pos() < qint64(Length) + 32) return Trim(At);
            const auto Data = File.read(Length);
            if (Digest(Data) != File.read(32)) return false;
            QByteArrayView Input(Data);
            qint64 Next = 0;
            quint32 Count = 0;
            if (!wire::Take(Input, Next) || Next < Point.cursor_.next_ || !wire::Take(Input, Count)
                || (Transaction >= 0 && PendingUsn != Next)) return false;
            const bool More = Count & Continuation;
            Count &= ~Continuation;
            if (Count > Input.size() / FixedRecord || (More && !Count)) return false;
            for (quint32 I = 0; I < Count; ++I) {
                DeltaRecord Record{};
                if (!TakeEntry(Input, Record)) return false;
                Records.append(std::move(Record));
            }
            if (!Input.empty()) return false;
            // A crash between blocks must leave the cursor at the preceding batch.
            // Otherwise the journal reader would skip the uncommitted continuation.
            if (More) {
                if (Transaction < 0) Transaction = At;
                PendingUsn = Next;
            } else {
                Transaction = -1;
                Committed = Records.size();
                Point.cursor_.next_ = Next;
            }
        }
        return Transaction < 0 || Trim(File.pos());
    }

    bool DeltaFile::Append(qint64 NextUsn, const QList<DeltaRecord>& Records)
    {
        QFile File(path_);
        if (!File.open(QIODevice::ReadWrite) || File.size() < 64 || File.read(8) != "HCIJ0002" || !File.seek(File.size())) return false;
        const auto Write = [&](QByteArray& Body, quint32 Count, bool More) {
            if (More) Count |= Continuation;
            std::memcpy(Body.data() + sizeof(NextUsn), &Count, sizeof(Count));
            QByteArray Prefix;
            wire::Append(Prefix, quint32(Body.size()));
            const auto Hash = Digest(Body);
            return File.write(Prefix) == Prefix.size() && File.write(Body) == Body.size() && File.write(Hash) == Hash.size();
        };
        QByteArray Body;
        wire::Append(Body, NextUsn);
        wire::Append(Body, quint32(0));
        quint32 Count = 0;
        for (const auto& Record : Records) {
            const auto Length = FixedRecord + Record.entry_.name_.size();
            if (Length > MaxBatch - BatchPrefix) return false;
            if (Body.size() + Length > MaxBatch) {
                if (!Write(Body, Count, true)) return false;
                Body.truncate(BatchPrefix);
                Count = 0;
            }
            AppendEntry(Body, Record);
            ++Count;
        }
        return Write(Body, Count, false) && File.flush()
            && FlushFileBuffers(reinterpret_cast<HANDLE>(_get_osfhandle(File.handle())));
    }
}
