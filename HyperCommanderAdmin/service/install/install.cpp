#include "stdafx.h"
#include "install.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/ipc/identity.hpp"
#include "commonLibs/remote/admin/enrollment.hpp"
#include "HyperCommanderUpdater/updateTrust.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <aclapi.h>
#include <sddl.h>

namespace hc::remote::admin
{
QString ProgramRoot()
{
    PWSTR Base{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT, nullptr, &Base))) return {};
    auto Result = QDir::fromNativeSeparators(QString::fromWCharArray(Base)) + Folder;
    CoTaskMemFree(Base);
    return Result;
}

bool IsElevated()
{
    TOKEN_ELEVATION Elevation{};
    DWORD Size{};
    return GetTokenInformation(GetCurrentProcessToken(), TokenElevation, &Elevation, sizeof Elevation, &Size)
        && Elevation.TokenIsElevated;
}

namespace
{
struct Service
{
    SC_HANDLE value_{};
    ~Service() { if (value_) CloseServiceHandle(value_); }
};

QString policyFile(const QByteArray& Peer)
{
    return DataRoot() + '/' + QString::fromLatin1(Peer.toHex()) + ".policy";
}

QByteArray read(const QString& File)
{
    QFile Input(File);
    if (!Input.open(QIODevice::ReadOnly) || Input.size() > 65536) return {};
    return Input.readAll();
}

bool write(const QString& File, const QByteArray& Data)
{
    QSaveFile Out(File);
    return !Data.isEmpty() && Out.open(QIODevice::WriteOnly) && Out.write(Data) == Data.size() && Out.commit();
}

bool secure(const QString& Root, bool Create)
{
    const auto Native = QDir::toNativeSeparators(Root).toStdWString();
    SECURITY_ATTRIBUTES Sa{sizeof Sa};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &Sa.lpSecurityDescriptor, nullptr))
        return false;
    auto Free = qScopeGuard([&] { LocalFree(Sa.lpSecurityDescriptor); });
    if (Create && !CreateDirectoryW(Native.c_str(), &Sa) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
    Handle H(CreateFileW(Native.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    BY_HANDLE_FILE_INFORMATION Info{};
    if (!H || !GetFileInformationByHandle(H.value_, &Info) || Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT
        || !(Info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    PSID Owner{};
    PACL Acl{};
    PSECURITY_DESCRIPTOR Descriptor{};
    if (GetSecurityInfo(H.value_, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            &Owner, nullptr, &Acl, nullptr, &Descriptor)) return false;
    auto Cleanup = qScopeGuard([&] { LocalFree(Descriptor); });
    auto Trusted = [](PSID Sid) {
        return IsWellKnownSid(Sid, WinLocalSystemSid) || IsWellKnownSid(Sid, WinBuiltinAdministratorsSid);
    };
    if (!Acl || !Owner || !Trusted(Owner)) return false;
    for (DWORD I = 0; I < Acl->AceCount; ++I) {
        void* Raw{};
        if (!GetAce(Acl, I, &Raw)) return false;
        auto Ace = static_cast<ACCESS_ALLOWED_ACE*>(Raw);
        if (Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || !Trusted(&Ace->SidStart)) return false;
    }
    return true;
}

bool folders(bool Create)
{
    for (auto Root : {ProgramRoot(), DataRoot()}) {
        if (Root.isEmpty()) return false;
#ifndef HC_ADMIN_VM_FIXTURE
        if (!secure(QFileInfo(Root).absolutePath(), Create)) return false;
#endif
        if (!secure(Root, Create)) return false;
    }
    return true;
}

QString command(const QString& Version)
{
    return '"' + QDir::toNativeSeparators(ProgramRoot() + '/' + Version + '/' + Image) + "\" --admin-service";
}

bool sameService(SC_HANDLE H, const QString& Version)
{
    QByteArray Data(8192, 0);
    auto Config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(Data.data());
    DWORD Size{};
    return QueryServiceConfigW(H, Config, DWORD(Data.size()), &Size) && Config->dwServiceType == SERVICE_WIN32_OWN_PROCESS
        && QString::fromWCharArray(Config->lpBinaryPathName) == command(Version)
        && !QString::fromWCharArray(Config->lpServiceStartName).compare("LocalSystem", Qt::CaseInsensitive);
}

bool wait(SC_HANDLE H, DWORD State)
{
    QDeadlineTimer Deadline(9000);
    do {
        SERVICE_STATUS_PROCESS Status{};
        DWORD Count{};
        if (!QueryServiceStatusEx(H, SC_STATUS_PROCESS_INFO, reinterpret_cast<PBYTE>(&Status), sizeof Status, &Count))
            return false;
        if (Status.dwCurrentState == State) return true;
        if (State == SERVICE_RUNNING && Status.dwCurrentState == SERVICE_STOPPED) return false;
        Sleep(100);
    } while (!Deadline.hasExpired());
    return false;
}

bool stop(SC_HANDLE H)
{
    SERVICE_STATUS_PROCESS Process{};
    DWORD Count{};
    if (!QueryServiceStatusEx(H, SC_STATUS_PROCESS_INFO, reinterpret_cast<PBYTE>(&Process), sizeof Process, &Count))
        return false;
    Handle Exit(Process.dwProcessId ? OpenProcess(SYNCHRONIZE, FALSE, Process.dwProcessId) : nullptr);
    SERVICE_STATUS Status{};
    if (!ControlService(H, SERVICE_CONTROL_STOP, &Status) && GetLastError() != ERROR_SERVICE_NOT_ACTIVE
        && GetLastError() != ERROR_SERVICE_CANNOT_ACCEPT_CTRL) return false;
    return wait(H, SERVICE_STOPPED) && (!Exit || WaitForSingleObject(Exit.value_, 3000) == WAIT_OBJECT_0);
}

bool eventSource(bool Create)
{
    auto Path = std::wstring(L"SYSTEM\\CurrentControlSet\\Services\\EventLog\\Application\\") + Name;
    if (!Create) {
        auto Error = RegDeleteKeyW(HKEY_LOCAL_MACHINE, Path.c_str());
        return !Error || Error == ERROR_FILE_NOT_FOUND;
    }
    HKEY Key{};
    DWORD Created{};
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, Path.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &Key, &Created))
        return false;
    auto Close = qScopeGuard([&] { RegCloseKey(Key); });
    if (Created != REG_CREATED_NEW_KEY) return false;
    DWORD Types = EVENTLOG_INFORMATION_TYPE | EVENTLOG_WARNING_TYPE;
    if (!RegSetValueExW(Key, L"TypesSupported", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&Types), sizeof Types))
        return true;
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, Path.c_str());
    return false;
}

bool protect(SC_HANDLE H)
{
    PSECURITY_DESCRIPTOR Descriptor{};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;CCLCSWLOCRRC;;;IU)", SDDL_REVISION_1, &Descriptor, nullptr)) return false;
    auto Free = qScopeGuard([&] { LocalFree(Descriptor); });
    return SetServiceObjectSecurity(H, DACL_SECURITY_INFORMATION, Descriptor);
}

void discard(const QString& Version)
{
    const auto Path = ProgramRoot() + '/' + Version;
    if (!secure(Path, false)) return;
    for (auto Leaf : {Image, "Qt6Core.dll", "Qt6Network.dll"}) QFile::remove(Path + '/' + Leaf);
    QDir().rmdir(Path);
}

bool numeric(const QString& Version)
{
    if (Version.isEmpty() || Version.size() > 23) return false;
    try { update::ParseVersion(Version.toStdString()); }
    catch (...) { return false; }
    return true;
}

bool removeFiles()
{
    auto Data = DataRoot();
    for (auto File : QDir(Data).entryList({"*.policy", "*.acl", "version", "ledger", "install.id"}, QDir::Files | QDir::NoSymLinks))
        if (!QFile::remove(Data + '/' + File)) return false;
    for (auto V : QDir(ProgramRoot()).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks))
        if (numeric(V)) discard(V);
    return QDir().rmdir(ProgramRoot()) && QDir().rmdir(Data);
}

bool maintain(const QStringList& Args)
{
    const bool Install = Args.size() >= 4 && Args[1] == "--admin-enroll";
    QList<QByteArray> Policies;
    if (Install) {
        Policies = ReadPolicies(Args.mid(2));
        if (Policies.isEmpty()) return false;
    }
    const bool Remove = Args.size() == 2 && Args[1] == "--admin-remove";
    const bool Replace = Args.size() == 3 && Args[1] == "--admin-switch";
    if (!(Install || Remove || Replace) || !IsElevated()) return false;
    const auto Program = ProgramRoot(), Data = DataRoot();
    if (Program.isEmpty() || Data.isEmpty()) return false;
    const bool NewProgram = Install && !QFileInfo::exists(Program);
    const bool NewData = Install && !QFileInfo::exists(Data);
    auto RollbackFolders = qScopeGuard([&] {
        if (NewProgram) QDir().rmdir(Program);
        if (NewData) QDir().rmdir(Data);
    });
    if (!folders(Install)) return false;
    Handle Lock(CreateFileW((DataRoot() + "/maintenance.lock").toStdWString().c_str(), GENERIC_WRITE | DELETE,
        0, nullptr, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr));
    if (!Lock) return false;
    Service Manager{OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE)};
    if (!Manager.value_) return false;
    const auto VersionPath = DataRoot() + "/version";
    const auto Previous = QString::fromLatin1(read(VersionPath));
    Service S{OpenServiceW(Manager.value_, Name, SERVICE_ALL_ACCESS)};
    if (S.value_) {
        if (!numeric(Previous) || !sameService(S.value_, Previous)) return false;
    } else if (GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST || !Install || !Previous.isEmpty()) return false;
    if (Remove) {
        if (!stop(S.value_) || !DeleteService(S.value_)) return false;
        Report(Audit::Ok, QUuid::createUuid().toRfc4122());
        Lock = Handle();
        return eventSource(false) && removeFiles();
    }
    const auto Peer = Replace ? QByteArray::fromHex(Args[2].toLatin1()) : QByteArray();
    if (Replace && (Peer.size() != 16 || ipc::Identity(GetCurrentProcess()).split(':').first() != "S-1-5-18"
        || QCoreApplication::applicationDirPath().compare(ProgramRoot() + '/' + Previous, Qt::CaseInsensitive)))
        return false;
    auto P = Policy::Parse(Replace ? read(policyFile(Peer)) : Policies.first());
    if (!P || (Replace && P->context_.a_ != Peer)) return false;
    const auto IdPath = DataRoot() + "/install.id";
    QMap<QByteArray, QByteArray> Records;
    if (Install) {
        auto Id = Previous.isEmpty() ? QUuid::createUuid().toRfc4122() : read(IdPath);
        if (Id.size() != 16) return false;
        const auto Sid = ipc::Identity(GetCurrentProcess()).split(':').first();
        for (auto& Bytes : Policies) {
            auto Entry = Policy::Parse(Bytes);
            if (!Entry || Entry->context_.sid_ != Sid
                || Entry->product_.compare(QCoreApplication::applicationDirPath(), Qt::CaseInsensitive)
                || !Entry->CheckRoots() || Records.contains(Entry->context_.a_)
                || QFile::exists(policyFile(Entry->context_.a_))) return false;
            Entry->context_.install_ = Id;
            Records.insert(Entry->context_.a_, Entry->EncodePolicy());
        }
        P->context_.install_ = Id;
    }
    auto Save = [&] {
        return StorePolicies(Records, [](const QByteArray& Key, const QByteArray& Data) {
            return write(policyFile(Key), Data);
        }, [](const QByteArray& Key) { QFile::remove(policyFile(Key)); });
    };
    const auto Version = QJsonDocument::fromJson([&] {
        QFile File(P->product_ + "/product-inventory.json");
        return File.open(QIODevice::ReadOnly) && File.size() <= 1048576 ? File.readAll() : QByteArray();
    }()).object()["version"].toString();
    if (!numeric(Version)) return false;
#ifndef HC_ADMIN_VM_FIXTURE
    if (Install && update::ParseVersion(Version.toStdString()) != update::ParseVersion(HC_ADMIN_VERSION)) return false;
#endif
    if (Version == Previous) return Replace || Save();
    if (Install && !Previous.isEmpty()) return false;
    const auto Destination = ProgramRoot() + '/' + Version;
    if (!Stage(P->product_, Destination, Version, Previous)) {
        if (Replace) Report(Audit::UpdateFailed, QUuid::createUuid().toRfc4122());
        return false;
    }
    auto Cleanup = qScopeGuard([&] { discard(Version); });
    if (Install) {
        S.value_ = CreateServiceW(Manager.value_, Name, Name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
            SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, command(Version).toStdWString().c_str(), nullptr, nullptr,
            nullptr, nullptr, nullptr);
        if (!S.value_) return false;
    }
    bool Event = false;
    auto Undo = qScopeGuard([&] {
        if (Install) {
            stop(S.value_);
            DeleteService(S.value_);
            if (Event) eventSource(false);
            for (auto It = Records.cbegin(); It != Records.cend(); ++It) QFile::remove(policyFile(It.key()));
            QFile::remove(IdPath);
            if (NewData) QFile::remove(Data + "/ledger");
        }
    });
    SERVICE_SID_INFO SidInfo{SERVICE_SID_TYPE_UNRESTRICTED};
    if (Install && (!protect(S.value_) || !ChangeServiceConfig2W(S.value_, SERVICE_CONFIG_SERVICE_SID_INFO, &SidInfo)
        || !(Event = eventSource(true))
        || !write(IdPath, P->context_.install_) || !Save())) return false;
    auto Boot = [&](const QString& Target) {
        if (!ChangeServiceConfigW(S.value_, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE,
            command(Target).toStdWString().c_str(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr)) return false;
#ifdef HC_ADMIN_VM_FIXTURE
        if (Target != Previous && QFile::exists(P->product_ + "/fail-start.fixture")) return false;
#endif
        return StartServiceW(S.value_, 0, nullptr) && wait(S.value_, SERVICE_RUNNING) && sameService(S.value_, Target);
    };
    auto Ok = Switch(Previous, Version, [&] { return stop(S.value_); }, Boot,
        [&](const QString& Target) { return write(VersionPath, Target.toLatin1()); });
    if (Ok) {
        Cleanup.dismiss();
        Undo.dismiss();
        RollbackFolders.dismiss();
    }
    Report(Ok ? Audit::Ok : Audit::UpdateFailed, QUuid::createUuid().toRfc4122());
    return Ok;
}
}

bool StartUpdate(const QByteArray& Peer)
{
    if (Peer.size() != 16) return false;
    const auto File = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
    auto Command = L"\"" + File + L"\" --admin-switch " + QString::fromLatin1(Peer.toHex()).toStdWString();
    STARTUPINFOW Startup{sizeof Startup};
    PROCESS_INFORMATION Process{};
    if (!CreateProcessW(File.c_str(), Command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
        &Startup, &Process)) return false;
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    return true;
}

int Maintenance(const QStringList& Args)
{
    try { return maintain(Args) ? 0 : ERROR_ACCESS_DENIED; }
    catch (...) { return ERROR_INVALID_DATA; }
}
}
