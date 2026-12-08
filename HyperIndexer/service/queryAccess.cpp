#include "stdafx.h"
#include "queryAccess.hpp"
#include <AclAPI.h>
#include <QDir>
#include <QScopeGuard>
#include <winternl.h>

namespace hc::index::service
{
    namespace
    {
        using Handle = std::shared_ptr<void>;
        Handle Own(HANDLE Value) { return Value && Value != INVALID_HANDLE_VALUE ? Handle(Value, CloseHandle) : Handle{}; }

        Handle OpenChild(HANDLE Parent, const QString& Leaf)
        {
            if (Leaf.isEmpty() || Leaf == "." || Leaf == ".." || Leaf.contains(QChar(92)) || Leaf.contains(':')
                || Leaf.contains(QChar::Null) || Leaf.size() > USHRT_MAX / sizeof(wchar_t)) return {};
            using OpenFn = NTSTATUS(NTAPI*)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, ULONG, ULONG);
            static const auto Open = reinterpret_cast<OpenFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtOpenFile"));
            if (!Open) return {};
            UNICODE_STRING Name{};
            Name.Buffer = const_cast<wchar_t*>(reinterpret_cast<const wchar_t*>(Leaf.utf16()));
            Name.Length = Name.MaximumLength = USHORT(Leaf.size() * sizeof(wchar_t));
            OBJECT_ATTRIBUTES Attr{};
            Attr.Length = sizeof(Attr);
            Attr.RootDirectory = Parent;
            Attr.ObjectName = &Name;
            IO_STATUS_BLOCK Io{};
            HANDLE Result = nullptr;
            // Pin the checked name until its descendants have been checked. A reparse
            // point is opened as an object and never traversed under the service token.
            constexpr ULONG Synchronous = 0x20, OpenReparse = 0x200000;
            if (Open(&Result, READ_CONTROL | SYNCHRONIZE | FILE_READ_ATTRIBUTES, &Attr, &Io,
                FILE_SHARE_READ | FILE_SHARE_WRITE, Synchronous | OpenReparse) < 0) return {};
            return Own(Result);
        }
    }

    std::shared_ptr<QueryAccess> QueryAccess::Capture(HANDLE Pipe)
    {
        if (!ImpersonateNamedPipeClient(Pipe)) return {};
        HANDLE Token = nullptr;
        const bool Opened = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token) != FALSE;
        if (!RevertToSelf()) std::terminate();
        if (!Opened) return {};
        return std::shared_ptr<QueryAccess>(new QueryAccess(Own(Token)));
    }

    QByteArray QueryAccess::ContextId() const
    {
        TOKEN_STATISTICS Stats{};
        DWORD Size = 0;
        if (!GetTokenInformation(token_.get(), TokenStatistics, &Stats, sizeof(Stats), &Size)) return {};
        QByteArray Id;
        wire::Append(Id, Stats.AuthenticationId);
        wire::Append(Id, Stats.ModifiedId);
        return Id;
    }

    bool QueryAccess::Administrator() const
    {
        BYTE Group[SECURITY_MAX_SID_SIZE];
        DWORD Size = sizeof(Group);
        BOOL Member = FALSE;
        return CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, Group, &Size)
            && CheckTokenMembership(token_.get(), Group, &Member) && Member;
    }

    bool QueryAccess::readable(HANDLE File, DWORD Right) const
    {
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        PACL Policy = nullptr;
        const auto Result = GetSecurityInfo(File, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION |
            GROUP_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION |
            SCOPE_SECURITY_INFORMATION | ATTRIBUTE_SECURITY_INFORMATION, nullptr, nullptr, nullptr, &Policy, &Descriptor);
        const auto Free = qScopeGuard([&] { LocalFree(Descriptor); });
        if (Result != ERROR_SUCCESS || !Descriptor) return false;
        // AccessCheck handles the discretionary ACL and the actual (possibly restricted)
        // pipe token. Unsupported central policies or read-up restrictions fail closed.
        if (Policy) {
            for (DWORD I = 0; I < Policy->AceCount; ++I) {
                void* Raw = nullptr;
                if (!GetAce(Policy, I, &Raw)) return false;
                const auto* Head = static_cast<ACE_HEADER*>(Raw);
                if (Head->AceFlags & INHERIT_ONLY_ACE) continue;
                if (Head->AceType != SYSTEM_MANDATORY_LABEL_ACE_TYPE || Head->AceSize < sizeof(SYSTEM_MANDATORY_LABEL_ACE)) return false;
                if (static_cast<SYSTEM_MANDATORY_LABEL_ACE*>(Raw)->Mask & SYSTEM_MANDATORY_LABEL_NO_READ_UP) return false;
            }
        }
        GENERIC_MAPPING Mapping{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
        alignas(PRIVILEGE_SET) BYTE Storage[1024]{};
        DWORD Size = sizeof(Storage), Granted = 0;
        BOOL Allowed = FALSE;
        return AccessCheck(Descriptor, token_.get(), Right, &Mapping, reinterpret_cast<PRIVILEGE_SET*>(Storage),
            &Size, &Granted, &Allowed) && Allowed && (Granted & Right) == Right;
    }

    QueryAccess::Handle QueryAccess::directory(const QString& Path)
    {
        if (Path.size() < 3 || Path[1] != ':' || Path[2] != '/' || !Path[0].isLetter()) return {};
        QString Prefix = Path.left(3);
        auto Lookup = parents_.constFind(Prefix);
        Handle Parent;
        if (Lookup == parents_.cend()) {
            const auto Root = QDir::toNativeSeparators(Prefix).toStdWString();
            const auto Type = GetDriveTypeW(Root.c_str());
            if (Type != DRIVE_FIXED && Type != DRIVE_REMOVABLE) return {};
            Parent = Own(CreateFileW(Root.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (!Parent || !readable(Parent.get(), FILE_LIST_DIRECTORY)) return {};
            parents_.insert(Prefix, Parent);
        } else Parent = Lookup.value();

        for (const auto& Part : Path.mid(3).split('/', Qt::SkipEmptyParts)) {
            if (!Prefix.endsWith('/')) Prefix += '/';
            Prefix += Part;
            const auto It = parents_.constFind(Prefix);
            if (It != parents_.cend()) { Parent = It.value(); continue; }
            auto Next = OpenChild(Parent.get(), Part);
            BY_HANDLE_FILE_INFORMATION Info{};
            if (!Next || !GetFileInformationByHandle(Next.get(), &Info) || !(Info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                || (Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !readable(Next.get(), FILE_LIST_DIRECTORY)) return {};
            if (parents_.size() < 256) parents_.insert(Prefix, Next);
            Parent = std::move(Next);
        }
        return Parent;
    }

    bool QueryAccess::Allows(const SearchRow& Row)
    {
        const auto Now = GetTickCount64();
        if (Now >= expires_) { parents_.clear(); expires_ = Now + 250; }
        const auto& Path = Row.path_;
        const auto Slash = Path.lastIndexOf('/');
        if (Slash < 2 || Slash == Path.size() - 1) return false;
        auto Parent = directory(Path.left(std::max<qsizetype>(3, Slash)));
        if (!Parent) return false;
        auto File = OpenChild(Parent.get(), Path.mid(Slash + 1));
        BY_HANDLE_FILE_INFORMATION Info{};
        if (!File || !GetFileInformationByHandle(File.get(), &Info) || !readable(File.get(), FILE_READ_ATTRIBUTES)) return false;
        const auto Size = (quint64(Info.nFileSizeHigh) << 32) | Info.nFileSizeLow;
        const auto Modified = (quint64(Info.ftLastWriteTime.dwHighDateTime) << 32) | Info.ftLastWriteTime.dwLowDateTime;
        return Modified == Row.modified_ && ((Info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || Size == Row.size_);
    }
}
