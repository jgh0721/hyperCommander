#include "stdafx.h"
#include "serviceAccess.hpp"
#include "indexService.hpp"
#include <QUuid>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QScopeGuard>
#include <QtCore/qt_windows.h>
#include "commonLibs/index/serviceProtection.hpp"
#include <sddl.h>
#include <shlobj.h>

namespace hc::index::service
{
    namespace
    {
        constexpr wchar_t DataDirectoryValue[] = L"DataDirectory";
        constexpr auto PrivateDirectorySddl = L"O:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";

        QString SystemDataDirectory()
        {
            PWSTR Path = nullptr;
            if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramData, KF_FLAG_DEFAULT, nullptr, &Path))) return {};
            const auto Free = qScopeGuard([&] { CoTaskMemFree(Path); });
            return QDir::fromNativeSeparators(QString::fromWCharArray(Path));
        }

        QString DefaultServiceData(const QString& Base)
        {
            return Base.isEmpty() ? QString{} : QDir(Base).filePath("HyperCommander/Index");
        }

        QString CheckedPath(const QString& Path, Check Kind)
        {
            return QString::fromLatin1(FailureAt(QDir::toNativeSeparators(Path).toStdWString(), Kind));
        }
        QString AncestorFailure(const QString& Path, const QString& ProgramData = {})
        {
            auto Parent = QFileInfo(Path).path();
            QStringList Parents;
            for (;;) {
                Parents.prepend(Parent);
                const auto Next = QFileInfo(Parent).path();
                if (Parent == Next) break;
                Parent = Next;
            }
            for (const auto& Item : Parents) {
                const auto Reason = CheckedPath(Item, !Item.compare(ProgramData, Qt::CaseInsensitive) ? Check::ProgramData : Check::Ancestor);
                if (!Reason.isEmpty()) return Reason;
            }
            return {};
        }
        bool QuarantineUntrusted(const std::wstring& Path)
        {
            const auto Handle = CreateFileW(Path.c_str(), READ_CONTROL | DELETE | FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (Handle == INVALID_HANDLE_VALUE) return false;
            const auto Close = qScopeGuard([&] { CloseHandle(Handle); });
            PSID Owner = nullptr;
            PSECURITY_DESCRIPTOR Descriptor = nullptr;
            const auto Error = GetSecurityInfo(Handle, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION,
                &Owner, nullptr, nullptr, nullptr, &Descriptor);
            const auto Free = qScopeGuard([&] { LocalFree(Descriptor); });
            if (Error != ERROR_SUCCESS || !Owner || !IsValidSid(Owner) || Trusted(Owner)) return false;
            // Rename the inspected object itself. Do not traverse it, change its ACL or replace another name.
            const auto Target = Path + L".quarantine-" + QUuid::createUuid().toString(QUuid::WithoutBraces).toStdWString();
            const auto NameBytes = DWORD(Target.size() * sizeof(wchar_t));
            std::vector<BYTE> Buffer(sizeof(FILE_RENAME_INFO) + NameBytes);
            auto* Rename = reinterpret_cast<FILE_RENAME_INFO*>(Buffer.data());
            Rename->FileNameLength = NameBytes;
            std::memcpy(Rename->FileName, Target.data(), NameBytes);
            if (!SetFileInformationByHandle(Handle, FileRenameInfo, Rename, DWORD(Buffer.size()))) return false;
            if (const auto Source = RegisterEventSourceW(nullptr, ServiceName)) {
                const auto Text = L"색인 데이터 경로에 있던 신뢰할 수 없는 소유자의 항목을 옮겼습니다. " + Target;
                const wchar_t* Messages[]{Text.c_str()};
                ReportEventW(Source, EVENTLOG_WARNING_TYPE, 0, 2, nullptr, 1, 0, Messages, nullptr);
                DeregisterEventSource(Source);
            }
            return true;
        }

        bool CreatePrivate(const QString& Path, PSECURITY_DESCRIPTOR Descriptor, Check Kind)
        {
            SECURITY_ATTRIBUTES Security{sizeof(SECURITY_ATTRIBUTES), Descriptor, FALSE};
            const auto Native = QDir::toNativeSeparators(Path).toStdWString();
            if (!CreateDirectoryW(Native.c_str(), &Security)) {
                if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
                if (!CheckedPath(Path, Kind).isEmpty()) {
                    if (!QuarantineUntrusted(Native) || !CreateDirectoryW(Native.c_str(), &Security)) return false;
                }
            }
            const DWORD Flags = GetFileAttributesW(Native.c_str());
            return Flags != INVALID_FILE_ATTRIBUTES && (Flags & FILE_ATTRIBUTE_DIRECTORY) && CheckedPath(Path, Kind).isEmpty();
        }

        bool ValidCustomLocation(const QString& Path)
        {
            const auto Native = NativeInstallRoot(Path);
            if (!Native.is_absolute() || Native.root_name().wstring().size() != 2 || Native == Native.root_path()
                || Path != QDir::cleanPath(Path) || Path.contains(QChar::Null)) return false;
            DWORD Flags = 0;
            return GetDriveTypeW(Native.root_path().c_str()) == DRIVE_FIXED
                && GetVolumeInformationW(Native.root_path().c_str(), nullptr, 0, nullptr, nullptr, &Flags, nullptr, 0)
                && (Flags & FILE_PERSISTENT_ACLS) && AncestorFailure(Path, SystemDataDirectory()).isEmpty();
        }

        bool PrivateTree(const QString& Path)
        {
            if (!QFileInfo(Path).isDir() || !CheckedPath(Path, Check::PrivateData).isEmpty()) return false;
            QDirIterator It(Path, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
            while (It.hasNext()) if (!CheckedPath(It.next(), Check::PrivateData).isEmpty()) return false;
            return true;
        }
    }
    std::filesystem::path NativeInstallRoot(const QString& Root)
    {
        return QDir::toNativeSeparators(QDir::cleanPath(Root)).toStdWString();
    }
    QString InstallationFailure(const QString& Root, QString* FailedPath)
    {
        std::filesystem::path Failed;
        const auto Reason = InspectInstallation(NativeInstallRoot(Root), Failed);
        if (FailedPath) *FailedPath = QDir::fromNativeSeparators(QString::fromStdWString(Failed.wstring()));
        return QString::fromLatin1(Reason);
    }
    QString ConfiguredDataDirectory()
    {
        HKEY Key = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, ServiceParametersKey, 0, KEY_QUERY_VALUE | READ_CONTROL, &Key) == ERROR_SUCCESS) {
            const auto Close = qScopeGuard([&] { RegCloseKey(Key); });
            if (AdminOnlyKey(Key)) {
                DWORD Bytes = 0;
                if (RegGetValueW(Key, nullptr, DataDirectoryValue, RRF_RT_REG_SZ, nullptr, nullptr, &Bytes) == ERROR_SUCCESS
                    && Bytes >= sizeof(wchar_t) && Bytes <= 65536 && !(Bytes % sizeof(wchar_t))) {
                    QString Path(int(Bytes / sizeof(wchar_t)), QChar::Null);
                    if (RegGetValueW(Key, nullptr, DataDirectoryValue, RRF_RT_REG_SZ, nullptr, Path.data(), &Bytes) == ERROR_SUCCESS) {
                        Path.chop(1);
                        if (!Path.isEmpty()) return Path;
                    }
                }
            }
        }
        return DefaultServiceData(SystemDataDirectory());
    }

    bool CheckPrivateDataDirectory(const QString& Path)
    {
        return ValidCustomLocation(Path) && PrivateTree(Path);
    }

    bool CreatePrivateDataDirectory(const QString& Path)
    {
        if (!ValidCustomLocation(Path)) return false;
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(PrivateDirectorySddl, SDDL_REVISION_1, &Descriptor, nullptr)) return false;
        const auto Release = qScopeGuard([&] { LocalFree(Descriptor); });
        SECURITY_ATTRIBUTES Security{sizeof(SECURITY_ATTRIBUTES), Descriptor, FALSE};
        const auto Native = QDir::toNativeSeparators(Path).toStdWString();
        if (!CreateDirectoryW(Native.c_str(), &Security)) return false;
        if (PrivateTree(Path)) return true;
        RemoveDirectoryW(Native.c_str());
        return false;
    }

    quint32 StoreDataDirectory(const QString& Path)
    {
        HKEY Key = nullptr;
        const auto Open = RegCreateKeyExW(HKEY_LOCAL_MACHINE, ServiceParametersKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
            KEY_SET_VALUE | READ_CONTROL, nullptr, &Key, nullptr);
        if (Open != ERROR_SUCCESS) return Open;
        const auto Close = qScopeGuard([&] { RegCloseKey(Key); });
        if (!AdminOnlyKey(Key)) return ERROR_ACCESS_DENIED;
        return RegSetValueExW(Key, DataDirectoryValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(Path.utf16()),
            DWORD((Path.size() + 1) * sizeof(wchar_t)));
    }

    QString PrivateDataDirectory()
    {
        if (!IsUserAnAdmin()) return {};
        const auto SystemData = SystemDataDirectory();
        if (SystemData.isEmpty()) return {};
        const auto Data = ConfiguredDataDirectory();
        if (Data.compare(DefaultServiceData(SystemData), Qt::CaseInsensitive))
            return CheckPrivateDataDirectory(Data) ? Data : QString{};
        if (!AncestorFailure(SystemData).isEmpty() || !CheckedPath(SystemData, Check::ProgramData).isEmpty()) return {};
        const auto Parent = QDir(SystemData).filePath("HyperCommander");
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(PrivateDirectorySddl, SDDL_REVISION_1, &Descriptor, nullptr)) return {};
        const auto Release = qScopeGuard([&] { LocalFree(Descriptor); });
        if (!CreatePrivate(Parent, Descriptor, Check::Product)) return {};
        if (!CreatePrivate(Data, Descriptor, Check::PrivateData)) return {};
        return PrivateTree(Data) ? Data : QString{};
    }
}
