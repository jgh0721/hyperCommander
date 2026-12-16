#pragma once
#include "pipeChannel.hpp"
#include <sddl.h>
#include <QScopeGuard>
#include <vector>

namespace hc::plugins
{
    inline storage::Result<WinHandle> RestrictedToken()
    {
        HANDLE Raw = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ASSIGN_PRIMARY | TOKEN_ADJUST_DEFAULT, &Raw)) return HostError("host-token-open", GetLastError());
        WinHandle Original(Raw);
        BYTE Admin[SECURITY_MAX_SID_SIZE]; DWORD Size = sizeof(Admin);
        if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, Admin, &Size)) return HostError("host-admin-sid", GetLastError());
        SID_AND_ATTRIBUTES Denied{Admin, 0}; Raw = nullptr;
        if (!CreateRestrictedToken(Original.Get(), DISABLE_MAX_PRIVILEGE, 1, &Denied, 0, nullptr, 0, nullptr, &Raw)) return HostError("host-token-restrict", GetLastError());
        return WinHandle(Raw);
    }

    inline storage::Result<storage::Unit> restrictedSecurity(HANDLE Token, SECURITY_ATTRIBUTES& Security)
    {
        // An elevated token's default DACL can grant only Administrators and
        // SYSTEM. Administrators is deny-only in the host token: its loader
        // must still be able to open its own process/thread during DLL startup.
        // Grant those two new objects to the actual user, without restoring any
        // disabled administrator group or removed privilege.
        DWORD UserSize = 0; GetTokenInformation(Token, TokenUser, nullptr, 0, &UserSize);
        std::vector<std::byte> UserData(UserSize);
        if (!GetTokenInformation(Token, TokenUser, UserData.data(), UserSize, &UserSize)) return HostError("host-process-user", GetLastError());
        LPWSTR UserSid = nullptr;
        if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(UserData.data())->User.Sid, &UserSid)) return HostError("host-process-sid", GetLastError());
        const auto ProcessSddl = L"D:P(A;;GA;;;SY)(A;;GA;;;" + std::wstring(UserSid) + L")"; LocalFree(UserSid);
        PSECURITY_DESCRIPTOR ProcessDescriptor = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(ProcessSddl.c_str(), SDDL_REVISION_1, &ProcessDescriptor, nullptr)) return HostError("host-process-security", GetLastError());
        auto FreeDescriptor = qScopeGuard([&] { LocalFree(ProcessDescriptor); });
        // Loader-created objects must use the same user-accessible DACL too;
        // changing only the initial process/thread does not cover DLL startup.
        BOOL DaclPresent = FALSE, DaclDefaulted = FALSE; PACL DefaultAcl = nullptr;
        if (!GetSecurityDescriptorDacl(ProcessDescriptor, &DaclPresent, &DefaultAcl, &DaclDefaulted) || !DaclPresent)
            return HostError("host-token-default-acl", GetLastError());
        TOKEN_DEFAULT_DACL DefaultDacl{DefaultAcl};
        if (!SetTokenInformation(Token, TokenDefaultDacl, &DefaultDacl, sizeof(DefaultDacl)))
            return HostError("host-token-default-acl", GetLastError());
        Security = {sizeof(Security), ProcessDescriptor, FALSE};
        FreeDescriptor.dismiss();
        return storage::Unit{};
    }
}
