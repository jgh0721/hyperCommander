#pragma once

/// 공통 라이브러리
#include "commonLibs/remote/ipc/pipe.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QDir>
#include <winternl.h>

namespace hc::remote::paths
{
inline bool component(const QString& Part, bool Alias = false)
{
    if (!Part.isValidUtf16() || Part.isEmpty() || Part.size() > 255 || Part.endsWith('.') || Part.endsWith(' ')) return false;
    for (auto C : Part)
        if (C.unicode() < 32 || QStringView(u"/\\:*?\"<>|").contains(C)) return false;
    const auto Base = Part.section('.', 0, 0).trimmed().toUpper();
    // Reject DOS alias spellings even when a target does not exist yet.
    const auto Tilde = Base.lastIndexOf('~');
    if (!Alias && Base.size() <= 8 && Tilde > 0 && Tilde < Base.size() - 1) {
        bool Numeric = false;
        Base.mid(Tilde + 1).toUInt(&Numeric);
        if (Numeric) return false;
    }
    if (Base == "CON" || Base == "PRN" || Base == "AUX" || Base == "NUL" || Base == "CONIN$" || Base == "CONOUT$"
        || (Base.size() == 4 && (Base.startsWith("COM") || Base.startsWith("LPT"))
            && QStringLiteral("0123456789¹²³").contains(Base[3]))) return false;
    using DeviceFn = ULONG(NTAPI*)(PCWSTR);
    static auto Device = reinterpret_cast<DeviceFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlIsDosDeviceName_U"));
    return Device && !Device(reinterpret_cast<PCWSTR>(Part.utf16()));
}

inline DWORD dosError(NTSTATUS Status)
{
    using Convert = ULONG(NTAPI*)(NTSTATUS);
    static auto ToDos = reinterpret_cast<Convert>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlNtStatusToDosError"));
    return ToDos ? ToDos(Status) : ERROR_GEN_FAILURE;
}

inline Handle relative(HANDLE Parent, QString Part, DWORD Access, bool Directory, bool Create = false, bool* Absent = nullptr,
    bool Peer = false, bool Follow = false, bool Share = false, DWORD* Failure = nullptr, bool AskReadOnly = false)
{
    if (Absent) *Absent = false;
    if (!component(Part, Peer && !Create)) return Handle();
    using OpenFn = NTSTATUS(NTAPI*)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK,
        PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
    static auto Open = reinterpret_cast<OpenFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateFile"));
    if (!Open) return Handle();
    UNICODE_STRING NamePart{};
    NamePart.Buffer = reinterpret_cast<PWSTR>(Part.data());
    NamePart.Length = NamePart.MaximumLength = USHORT(Part.size() * 2);
    OBJECT_ATTRIBUTES Attr{};
    Attr.Length = sizeof Attr;
    Attr.RootDirectory = Parent;
    Attr.ObjectName = &NamePart;
    Attr.Attributes = OBJ_CASE_INSENSITIVE;
    IO_STATUS_BLOCK Io{};
    HANDLE H{};
    // The administrator path keeps exact names, no redirects and exclusive delete access.
    const auto Status = Open(&H, Access | SYNCHRONIZE | FILE_READ_ATTRIBUTES, &Attr, &Io, nullptr, 0,
        Share ? FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE :
            Directory ? FILE_SHARE_READ | FILE_SHARE_WRITE : FILE_SHARE_READ, Create ? 2 : 1,
        (Follow ? 0x20 : 0x200020) | (Directory ? 1 : 0), nullptr, 0);
    if (Status < 0) {
        // The DOS mapping folds several unrelated conditions into access denied.
        if (Peer && (ULONG(Status) == 0xc0000056u || ULONG(Status) == 0xc0000123u)) {
            if (Failure) *Failure = ERROR_FILE_NOT_FOUND; // DELETE_PENDING or FILE_DELETED
            return Handle();
        }
        if (Peer && !Create && (Access & DELETE) && (ULONG(Status) == 0xc0000121u || ULONG(Status) == 0xc0000022u)) {
            // CANNOT_DELETE or ACCESS_DENIED. Inspect the same leaf without
            // following links. Only job preparation may defer to the scheduler.
            DWORD Reason{};
            auto Probe = relative(Parent, Part, Access & ~DELETE, Directory, false, nullptr, true, false, Share, &Reason);
            FILE_BASIC_INFO Basic{};
            FILE_STANDARD_INFO Standard{};
            if (Reason == ERROR_FILE_NOT_FOUND || (Probe && GetFileInformationByHandleEx(Probe.value_, FileStandardInfo,
                &Standard, sizeof Standard) && Standard.DeletePending)) {
                if (Failure) *Failure = ERROR_FILE_NOT_FOUND;
                return Handle();
            }
            if (Probe && GetFileInformationByHandleEx(Probe.value_, FileBasicInfo, &Basic, sizeof Basic)
                && (Basic.FileAttributes & FILE_ATTRIBUTE_READONLY) && !(Basic.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                if (AskReadOnly) return Probe;
                if (Failure) *Failure = ERROR_WRITE_PROTECT;
                return Handle();
            }
        }
        if (Failure) *Failure = dosError(Status);
        // Only STATUS_OBJECT_NAME_NOT_FOUND proves the leaf was absent.
        if (Absent && ULONG(Status) == 0xc0000034u) *Absent = true;
        return Handle();
    }
    // A case-folded lookup may have found an alias, including a short name.
    Handle Result(H);
    if (Peer) return Result;
    QByteArray Buffer(65536 + sizeof(FILE_NAME_INFO), Qt::Uninitialized);
    if (!GetFileInformationByHandleEx(H, FileNameInfo, Buffer.data(), DWORD(Buffer.size()))) return Handle();
    const auto* Info = reinterpret_cast<const FILE_NAME_INFO*>(Buffer.constData());
    auto Name = QString::fromWCharArray(Info->FileName, Info->FileNameLength / 2);
    if (Name.section('\\', -1) != Part) return Handle();
    return Result;
}

inline QByteArray identity(HANDLE H, QByteArray* Revision = nullptr, bool Peer = false, bool Link = false)
{
    // The product also builds with the Windows 7 declaration guard.
    struct FileIdentity { ULONGLONG volume_; struct { BYTE Identifier[16]; } FileId; } Id{};
    FILE_BASIC_INFO Basic{};
    FILE_STANDARD_INFO Info{};
    if (!GetFileInformationByHandleEx(H, static_cast<FILE_INFO_BY_HANDLE_CLASS>(18), &Id, sizeof Id)) {
        BY_HANDLE_FILE_INFORMATION Legacy{};
        if (!Peer || !GetFileInformationByHandle(H, &Legacy)) return {};
        Id.volume_ = Legacy.dwVolumeSerialNumber;
        DWORD Parts[]{Legacy.nFileIndexLow, Legacy.nFileIndexHigh, 0, 0xffffffff};
        memcpy(Id.FileId.Identifier, Parts, sizeof Parts);
    }
    if (!GetFileInformationByHandleEx(H, FileBasicInfo, &Basic, sizeof Basic)
        || !GetFileInformationByHandleEx(H, FileStandardInfo, &Info, sizeof Info)
        || Info.DeletePending || (!Peer && !Info.Directory && Info.NumberOfLinks != 1)
        || (!Link && (Basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))) return {};
    if (Revision) *Revision = QByteArray::number(Basic.ChangeTime.QuadPart) + "/" + QByteArray::number(Info.EndOfFile.QuadPart);
    return QByteArray(reinterpret_cast<const char*>(&Id), sizeof Id);
}

using Pins = std::vector<Handle>;
inline bool openRoot(const QString& Path, Pins& Handles, bool Mapped = false, bool List = false, bool Share = false)
{
    auto Parts = Path.split('/');
    const auto Drive = Parts.takeFirst();
    if (Drive.size() != 2 || Drive[0] < 'A' || Drive[0] > 'Z' || Drive[1] != ':') return false;
    const auto Base = (Drive + "\\").toStdWString();
    const auto Type = GetDriveTypeW(Base.c_str());
    if (Type != DRIVE_FIXED && !(Mapped && (Type == DRIVE_REMOTE || Type == DRIVE_REMOVABLE
        || Type == DRIVE_CDROM || Type == DRIVE_RAMDISK))) return false;
    if (Parts == QStringList{""}) Parts.clear();
    Handles.emplace_back(CreateFileW(Base.c_str(), FILE_READ_ATTRIBUTES | FILE_TRAVERSE
        | (List && Parts.isEmpty() ? FILE_LIST_DIRECTORY : 0),
        FILE_SHARE_READ | FILE_SHARE_WRITE | (Share ? FILE_SHARE_DELETE : 0), nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (identity(Handles.back().value_, nullptr, Mapped).isEmpty()) return false;
    for (int I = 0; I < Parts.size(); ++I) {
        Handles.push_back(relative(Handles.back().value_, Parts[I], FILE_TRAVERSE
            | (List && I + 1 == Parts.size() ? FILE_LIST_DIRECTORY : 0), true, false, nullptr, Mapped, false, Share));
        if (identity(Handles.back().value_, nullptr, Mapped).isEmpty()) return false;
    }
    wchar_t Final[32768];
    DWORD Count = GetFinalPathNameByHandleW(Handles.back().value_, Final, DWORD(std::size(Final)), 0);
    if (!Count || Count >= std::size(Final)) return false;
    const auto Actual = QString::fromWCharArray(Final, Count);
    if (Mapped && GetDriveTypeW(Base.c_str()) == DRIVE_REMOTE) return Actual.startsWith("\\\\?\\UNC\\");
    return Actual == "\\\\?\\" + QDir::toNativeSeparators(Path);
}

inline HANDLE descend(Pins& Pins, HANDLE Parent, const QStringList& Parts)
{
    for (const auto& Part : Parts) {
        Pins.push_back(relative(Parent, Part, FILE_TRAVERSE, true));
        Parent = Pins.back().value_;
        if (identity(Parent).isEmpty()) return nullptr;
    }
    return Parent;
}
}
