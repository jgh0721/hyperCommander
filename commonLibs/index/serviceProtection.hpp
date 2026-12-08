#pragma once
#include <Windows.h>
#include <AclAPI.h>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hc::index::service
{
    inline bool Trusted(PSID Sid)
    {
        if (!Sid || !IsValidSid(Sid)) return false;
        if (IsWellKnownSid(Sid, WinLocalSystemSid) || IsWellKnownSid(Sid, WinBuiltinAdministratorsSid)) return true;
        // Windows Modules Installer owns Program Files on standard Windows installations.
        static const std::vector<unsigned char> Installer = [] {
            DWORD Size = 0, DomainSize = 0;
            SID_NAME_USE Use{};
            LookupAccountNameW(nullptr, L"NT SERVICE\\TrustedInstaller", nullptr, &Size, nullptr, &DomainSize, &Use);
            if (!Size || Size > SECURITY_MAX_SID_SIZE || DomainSize > 32768) return std::vector<unsigned char>{};
            std::vector<unsigned char> Value(Size);
            std::wstring Domain(DomainSize, wchar_t(0));
            if (!LookupAccountNameW(nullptr, L"NT SERVICE\\TrustedInstaller", Value.data(), &Size, Domain.data(), &DomainSize, &Use)) Value.clear();
            return Value;
        }();
        return !Installer.empty() && EqualSid(Sid, const_cast<unsigned char*>(Installer.data()));
    }
    enum class Check { Ancestor, ProgramData, Product, PrivateData };

    // 일반 사용자가 설치 폴더·실행 파일·DLL을 바꾸거나 지울 수 있다는 사유 두 가지:
    // 관리자 계열이 아닌 주체에 쓰기·삭제 권한이 있음(-permissions), 소유자가 관리자 계열이 아님(-owner,
    // 소유자는 DACL을 고쳐 쓰기 권한을 얻을 수 있으므로 위험이 같다). 이 둘만 관리자가 위험을 확인한 뒤
    // 서비스 등록을 허용할 수 있다. 연결 경로(-reparse)·해석할 수 없는 DACL(-dacl)·경로·볼륨·이미지 사유는
    // 언제나 등록과 시작을 막는다.
    inline constexpr char PermissionsReason[] = "index-service-permissions";
    inline constexpr char OwnerReason[] = "index-service-owner";
    inline bool Overridable(const char* Reason)
    {
        return Reason && (std::string_view(Reason) == PermissionsReason || std::string_view(Reason) == OwnerReason);
    }

    inline const char* FailureAt(const std::filesystem::path& Path, Check Kind)
    {
        HANDLE H = CreateFileW(Path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (H == INVALID_HANDLE_VALUE) return "index-service-inspection";
        struct CloseOnExit { HANDLE h_; ~CloseOnExit() { CloseHandle(h_); } } Close{H};
        BY_HANDLE_FILE_INFORMATION Info{};
        if (!GetFileInformationByHandle(H, &Info)) return "index-service-inspection";
        if (Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return "index-service-reparse";
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        PSID Owner = nullptr;
        PACL Dacl = nullptr;
        const auto Error = GetSecurityInfo(H, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            &Owner, nullptr, &Dacl, nullptr, &Descriptor);
        struct FreeOnExit { PSECURITY_DESCRIPTOR sd_; ~FreeOnExit() { LocalFree(sd_); } } Free{Descriptor};
        if (Error != ERROR_SUCCESS) return "index-service-inspection";
        // The DACL is read even for a foreign owner: an entry that cannot be evaluated stays a hard
        // failure and must not hide behind an overridable owner reason.
        if (!Dacl || !IsValidAcl(Dacl)) return "index-service-dacl";
        const DWORD Replace = DELETE | WRITE_DAC | WRITE_OWNER | FILE_DELETE_CHILD | GENERIC_ALL | GENERIC_WRITE;
        const DWORD Common = Replace | FILE_WRITE_ATTRIBUTES | FILE_WRITE_EA;
        // Windows grants Users create and attribute rights on the ProgramData
        // known folder. Check the existing product child separately before use.
        const DWORD Disallowed = Kind == Check::ProgramData ? Replace : Kind == Check::Ancestor ? Common :
            Kind == Check::PrivateData ? MAXDWORD : Common | FILE_WRITE_DATA | FILE_APPEND_DATA;
        // Every entry is read first: an entry that cannot be evaluated is a hard failure
        // even when an earlier entry already lets other principals write.
        bool Writable = false;
        for (DWORD I = 0; I < Dacl->AceCount; ++I) {
            void* Raw = nullptr;
            if (!GetAce(Dacl, I, &Raw)) return "index-service-dacl";
            const auto* Head = static_cast<ACE_HEADER*>(Raw);
            if (Head->AceFlags & INHERIT_ONLY_ACE) continue;
            if (Head->AceType == ACCESS_DENIED_ACE_TYPE) continue;
            if (Head->AceType != ACCESS_ALLOWED_ACE_TYPE || Head->AceSize < sizeof(ACCESS_ALLOWED_ACE)) return "index-service-dacl";
            const auto* Ace = static_cast<ACCESS_ALLOWED_ACE*>(Raw);
            if ((Ace->Mask & Disallowed) && !Trusted(const_cast<DWORD*>(&Ace->SidStart))) Writable = true;
        }
        if (!Trusted(Owner)) return OwnerReason;
        return Writable ? PermissionsReason : nullptr;
    }

    using Inspector = const char* (*)(const std::filesystem::path&, Check);

    // 넘길 수 있는 사유(Overridable)를 처음 발견한 경로와 그 사유.
    struct OverridableFinding
    {
        std::filesystem::path path_;
        const char* reason_ = nullptr;
    };

    // Writable이 없으면 엄격한 검사다: 첫 실패 사유를 돌려준다. 있으면 넘길 수 있는 사유는 처음 발견한
    // 경로만 *Writable에 적고 계속 검사해, 위험 동의로도 넘길 수 없는 사유만 돌려준다.
    inline const char* InspectInstallation(const std::filesystem::path& Root, std::filesystem::path& Failed,
        OverridableFinding* Writable = nullptr, Inspector Inspect = FailureAt)
    {
        if (Writable) *Writable = {};
        const auto Examine = [&](const std::filesystem::path& Path, Check Kind) -> const char* {
            const auto Reason = Inspect(Path, Kind);
            if (!Writable || !Overridable(Reason)) return Reason;
            if (!Writable->reason_) *Writable = {Path, Reason};
            return nullptr;
        };
        Failed = Root;
        if (!Root.is_absolute() || Root.root_name().wstring().size() != 2 || Root == Root.root_path()
            || Root != Root.lexically_normal()) return "index-service-path";
        DWORD Flags = 0;
        if (GetDriveTypeW(Root.root_path().c_str()) != DRIVE_FIXED ||
            !GetVolumeInformationW(Root.root_path().c_str(), nullptr, 0, nullptr, nullptr, &Flags, nullptr, 0)
            || !(Flags & FILE_PERSISTENT_ACLS)) return "index-service-volume";

        auto At = Root.root_path();
        for (const auto& Part : Root.relative_path()) {
            Failed = At;
            if (const auto Reason = Examine(At, Check::Ancestor)) return Reason;
            At /= Part;
        }
        Failed = Root;
        if (const auto Reason = Examine(Root, Check::Product)) return Reason;
        Failed = Root / L"hc-indexd.exe";
        std::error_code Error;
        if (!std::filesystem::is_regular_file(Failed, Error)) return "index-service-image";
        std::filesystem::recursive_directory_iterator It(Root, Error), End;
        while (!Error && It != End) {
            Failed = It->path();
            if (const auto Reason = Examine(Failed, Check::Product)) return Reason;
            It.increment(Error);
        }
        if (Error) return "index-service-inspection";
        Failed.clear();
        return nullptr;
    }

    struct InstallationReport
    {
        const char* reason_ = nullptr;      // 엄격한 검사의 사유. nullptr이면 관리자가 보호하는 설치다
        std::filesystem::path failed_;      // 사유가 생긴 경로
        bool overridable_ = false;          // 권한·소유자 사유만 있어 위험 동의로 서비스 등록을 허용할 수 있다
    };

    // 한 번의 탐색으로 넘길 수 없는 사유를 먼저, 없으면 처음 발견한 권한·소유자 사유를 알려 준다.
    inline InstallationReport ReportInstallation(const std::filesystem::path& Root, Inspector Inspect = FailureAt)
    {
        InstallationReport Report;
        OverridableFinding Writable;
        Report.reason_ = InspectInstallation(Root, Report.failed_, &Writable, Inspect);
        if (!Report.reason_ && Writable.reason_) {
            Report.reason_ = Writable.reason_;
            Report.failed_ = std::move(Writable.path_);
            Report.overridable_ = true;
        }
        return Report;
    }

    // 쓰기 가능 설치의 위험 동의는 서비스 등록 때 HKLM의 서비스 Parameters 키에 이 설치 경로로 남긴다.
    // 서비스 키는 관리자와 SYSTEM만 쓸 수 있고, 서비스를 지우면 함께 지워진다.
    inline constexpr wchar_t ServiceParametersKey[] = L"SYSTEM\\CurrentControlSet\\Services\\HyperCommanderIndex\\Parameters";
    inline constexpr wchar_t AcceptedWritableValue[] = L"AcceptedWritableInstall";

    // 소유자가 관리자 계열이고 그 밖의 주체에게 쓰기·삭제·권한 변경을 주지 않는 레지스트리 키인지 본다.
    inline bool AdminOnlyDescriptor(PSECURITY_DESCRIPTOR Descriptor)
    {
        BOOL Present = FALSE, Defaulted = FALSE;
        PACL Dacl = nullptr;
        PSID Owner = nullptr;
        if (!Descriptor || !IsValidSecurityDescriptor(Descriptor) || !GetSecurityDescriptorOwner(Descriptor, &Owner, &Defaulted)
            || !Trusted(Owner)) return false;
        if (!GetSecurityDescriptorDacl(Descriptor, &Present, &Dacl, &Defaulted) || !Present || !Dacl || !IsValidAcl(Dacl)) return false;
        const DWORD Write = KEY_SET_VALUE | KEY_CREATE_SUB_KEY | KEY_CREATE_LINK | DELETE | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL;
        for (DWORD I = 0; I < Dacl->AceCount; ++I) {
            void* Raw = nullptr;
            if (!GetAce(Dacl, I, &Raw)) return false;
            const auto* Head = static_cast<ACE_HEADER*>(Raw);
            if (Head->AceFlags & INHERIT_ONLY_ACE) continue;
            if (Head->AceType == ACCESS_DENIED_ACE_TYPE) continue;
            if (Head->AceType != ACCESS_ALLOWED_ACE_TYPE || Head->AceSize < sizeof(ACCESS_ALLOWED_ACE)) return false;
            const auto* Ace = static_cast<const ACCESS_ALLOWED_ACE*>(Raw);
            if ((Ace->Mask & Write) && !Trusted(const_cast<DWORD*>(&Ace->SidStart))) return false;
        }
        return true;
    }

    inline bool AdminOnlyKey(HKEY Key)
    {
        DWORD Size = 0;
        if (RegGetKeySecurity(Key, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, nullptr, &Size) != ERROR_INSUFFICIENT_BUFFER
            || !Size || Size > 65536) return false;
        std::vector<BYTE> Buffer(Size);
        return RegGetKeySecurity(Key, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, Buffer.data(), &Size) == ERROR_SUCCESS
            && AdminOnlyDescriptor(Buffer.data());
    }

    inline std::wstring InstallRootText(const std::filesystem::path& Root)
    {
        auto Text = Root.lexically_normal().wstring();
        while (Text.size() > 3 && (Text.back() == L'\\' || Text.back() == L'/')) Text.pop_back();
        return Text;
    }

    inline bool SameInstallRoot(const std::wstring& A, const std::wstring& B)
    {
        return !A.empty() && CompareStringOrdinal(A.c_str(), int(A.size()), B.c_str(), int(B.size()), TRUE) == CSTR_EQUAL;
    }

    // 값은 REG_SZ 하나다. 다른 형식·빈 값·NUL이 섞인 값은 동의가 없는 것으로 본다.
    inline std::optional<std::wstring> ReadAcceptedRoot(HKEY Key)
    {
        DWORD Type = 0, Size = 0;
        if (RegQueryValueExW(Key, AcceptedWritableValue, nullptr, &Type, nullptr, &Size) != ERROR_SUCCESS || Type != REG_SZ
            || Size < 2 * sizeof(wchar_t) || Size > 65536 || Size % sizeof(wchar_t)) return std::nullopt;
        std::wstring Text(Size / sizeof(wchar_t), L'\0');
        if (RegQueryValueExW(Key, AcceptedWritableValue, nullptr, &Type, reinterpret_cast<BYTE*>(Text.data()), &Size) != ERROR_SUCCESS
            || Type != REG_SZ) return std::nullopt;
        Text.resize(Size / sizeof(wchar_t));
        while (!Text.empty() && Text.back() == L'\0') Text.pop_back();
        if (Text.empty() || Text.find(L'\0') != std::wstring::npos) return std::nullopt;
        return Text;
    }

    inline bool WritableInstallAccepted(const std::filesystem::path& Root, HKEY Hive = HKEY_LOCAL_MACHINE,
        const wchar_t* SubKey = ServiceParametersKey)
    {
        HKEY Key = nullptr;
        if (RegOpenKeyExW(Hive, SubKey, 0, KEY_QUERY_VALUE | READ_CONTROL, &Key) != ERROR_SUCCESS) return false;
        struct CloseKey { HKEY key_; ~CloseKey() { RegCloseKey(key_); } } Close{Key};
        const auto Value = ReadAcceptedRoot(Key);
        return Value && AdminOnlyKey(Key) && SameInstallRoot(*Value, InstallRootText(Root));
    }

    // 관리자 권한이 필요하다. 서비스를 등록한 직후에 부른다.
    inline DWORD RecordWritableInstall(const std::filesystem::path& Root, HKEY Hive = HKEY_LOCAL_MACHINE,
        const wchar_t* SubKey = ServiceParametersKey)
    {
        HKEY Key = nullptr;
        auto Error = RegCreateKeyExW(Hive, SubKey, 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &Key, nullptr);
        if (Error != ERROR_SUCCESS) return Error;
        const auto Text = InstallRootText(Root);
        Error = RegSetValueExW(Key, AcceptedWritableValue, 0, REG_SZ, reinterpret_cast<const BYTE*>(Text.c_str()),
            DWORD((Text.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(Key);
        return Error;
    }

    inline DWORD ClearWritableInstall(HKEY Hive = HKEY_LOCAL_MACHINE, const wchar_t* SubKey = ServiceParametersKey)
    {
        const auto Error = RegDeleteKeyValueW(Hive, SubKey, AcceptedWritableValue);
        return Error == ERROR_FILE_NOT_FOUND || Error == ERROR_KEY_DELETED ? ERROR_SUCCESS : Error;
    }

    // 서비스 시작·관리 요청·업데이터가 쓴다. 관리자 보호 설치이거나, 권한·소유자 사유만 있고 등록 때 위험 동의가
    // 기록된 설치면 nullptr을 돌려준다. *Writable은 뒤의 경우에만 true다.
    inline const char* ServiceInstallationFailure(const std::filesystem::path& Root, std::filesystem::path& Failed, bool* Writable = nullptr)
    {
        if (Writable) *Writable = false;
        auto Report = ReportInstallation(Root);
        Failed = std::move(Report.failed_);
        if (!Report.reason_) return nullptr;
        if (!Report.overridable_ || !WritableInstallAccepted(Root)) return Report.reason_;
        if (Writable) *Writable = true;
        return nullptr;
    }
}
