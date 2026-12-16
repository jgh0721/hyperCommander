#include "stdafx.h"
#include "queryAccess.hpp"
#include "commonLibs/index/propsProtocol.hpp"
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
            // FILE_SHARE_DELETE: 판정에 쓰려고 잠시 들고 있는 폴더 핸들이 남의 이름 변경·삭제를 막지 않게 한다. 핸들은 판정한
            // 그 폴더 객체를 계속 가리키므로, 그 사이 이름이 바뀌어도 아래 단계는 판정한 객체를 기준으로 열린다.
            constexpr ULONG Synchronous = 0x20, OpenReparse = 0x200000;
            if (Open(&Result, READ_CONTROL | SYNCHRONIZE | FILE_READ_ATTRIBUTES, &Attr, &Io,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, Synchronous | OpenReparse) < 0) return {};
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
        // 리소스 특성 ACE(RA)는 조건부 ACE가 참조하는 값일 뿐 접근을 제한하지 않는다(AccessCheck가 DACL과 함께 평가한다).
        // Windows 11은 Downloads에 ("IMAGELOAD",TU,0x0,1) 특성을 두고 하위에 상속하므로, 이것을 거부하면 다운로드 폴더 전체가 숨는다.
        constexpr BYTE ResourceAttributeAce = 0x12;     // SYSTEM_RESOURCE_ATTRIBUTE_ACE_TYPE
        if (Policy) {
            for (DWORD I = 0; I < Policy->AceCount; ++I) {
                void* Raw = nullptr;
                if (!GetAce(Policy, I, &Raw)) return false;
                const auto* Head = static_cast<ACE_HEADER*>(Raw);
                if (Head->AceFlags & INHERIT_ONLY_ACE) continue;
                if (Head->AceType == ResourceAttributeAce) continue;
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
        // 핸들은 1초까지, 4096개까지 들고 있는다(FILE_SHARE_DELETE라 남의 이름 변경·삭제를 막지 않는다). 질의는 경로 순서로
        // 판정하므로(NameIndex::Select) 조상 폴더는 대개 열려 있고, 새 폴더마다 마지막 구성 요소 하나만 열면 된다.
        const auto Now = GetTickCount64();
        if (Now >= expires_) { parents_.clear(); expires_ = Now + 1000; }
        QString Prefix = Path.left(3);
        if (denied_.contains(Prefix)) return {};
        auto Lookup = parents_.constFind(Prefix);
        Handle Parent;
        if (Lookup == parents_.cend()) {
            const auto Root = QDir::toNativeSeparators(Prefix).toStdWString();
            const auto Type = GetDriveTypeW(Root.c_str());
            if (Type != DRIVE_FIXED && Type != DRIVE_REMOVABLE) return {};
            Parent = Own(CreateFileW(Root.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (!Parent || !readable(Parent.get(), FILE_LIST_DIRECTORY)) { denied_.insert(Prefix); return {}; }
            parents_.insert(Prefix, Parent);
        } else Parent = Lookup.value();

        for (const auto& Part : Path.mid(3).split('/', Qt::SkipEmptyParts)) {
            if (!Prefix.endsWith('/')) Prefix += '/';
            Prefix += Part;
            // 목록 권한이 없거나 열 수 없는 폴더는 이 요청 동안 기억해 그 아래 폴더마다 다시 열지 않는다.
            if (denied_.contains(Prefix)) return {};
            const auto It = parents_.constFind(Prefix);
            if (It != parents_.cend()) { Parent = It.value(); continue; }
            auto Next = OpenChild(Parent.get(), Part);
            BY_HANDLE_FILE_INFORMATION Info{};
            if (!Next || !GetFileInformationByHandle(Next.get(), &Info) || !(Info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                || (Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !readable(Next.get(), FILE_LIST_DIRECTORY)) {
                denied_.insert(Prefix);
                return {};
            }
            if (parents_.size() < 4096) parents_.insert(Prefix, Next);
            Parent = std::move(Next);
        }
        return Parent;
    }

    std::optional<meta::FileKey> QueryAccess::ReadableFile(const QString& Path) const
    {
        // Never inherit a directory verdict (even a one-second one) from another result.
        if (!propsWire::LocalPath(Path)) return {};
        QueryAccess Fresh(token_);
        const auto Slash = Path.lastIndexOf('/');
        const auto Parent = Fresh.directory(Path.left(std::max<qsizetype>(Slash, 3)));
        if (!Parent) return {};
        const auto File = OpenChild(Parent.get(), Path.mid(Slash + 1));
        FILE_STANDARD_INFO Size{};
        FILE_BASIC_INFO Basic{};
        struct Identity { ULONGLONG serial_; BYTE id_[16]; } Id{};
        if (!File || !GetFileInformationByHandleEx(File.get(), FileStandardInfo, &Size, sizeof(Size))
            || Size.Directory || Size.DeletePending || !GetFileInformationByHandleEx(File.get(), FileBasicInfo, &Basic, sizeof(Basic))
            || (Basic.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_ENCRYPTED))
            || !readable(File.get(), FILE_READ_DATA | FILE_READ_ATTRIBUTES)
            || !GetFileInformationByHandleEx(File.get(), FILE_INFO_BY_HANDLE_CLASS(18), &Id, sizeof(Id))) return {};
        // An ancestor may have been renamed during the handle-relative walk.
        std::wstring Final(32768, wchar_t{});
        const auto Length = GetFinalPathNameByHandleW(File.get(), Final.data(), DWORD(Final.size()), FILE_NAME_OPENED);
        if (!Length || Length >= Final.size() ||
            QString::fromWCharArray(Final.data(), int(Length)).replace('\\', '/') != "//?/" + Path) return {};
        wchar_t Fs[32]{};
        if (!GetVolumeInformationByHandleW(File.get(), nullptr, 0, nullptr, nullptr, nullptr, Fs, 32)) return {};
        return meta::FileKey{{}, Id.serial_, QByteArray(reinterpret_cast<const char*>(Id.id_), 16),
            !_wcsicmp(Fs, L"ReFS") ? meta::IdSource::Refs128 : meta::IdSource::Ntfs128, Path,
            {Size.EndOfFile.QuadPart, Basic.LastWriteTime.QuadPart, Basic.ChangeTime.QuadPart}};
    }

    bool QueryAccess::Allows(const meta::FileKey& File) const
    {
        const auto Current = ReadableFile(File.path_);
        return Current && *Current == File;
    }

    bool QueryAccess::Allows(const SearchRow& Row)
    {
        // 이름·크기·수정 시각은 부모 폴더의 목록 권한(FILE_LIST_DIRECTORY)만 있으면 열거로 보인다. NTFS도 이 권한이면 자식의
        // FILE_READ_ATTRIBUTES를 준다([MS-FSA] 2.1.5.1.2.1). 그래서 판정은 폴더 단위로 하고 파일을 따로 열지 않는다.
        // 예전에는 일치 행마다 파일을 열어 보안 설명자·AccessCheck·크기·시각을 다시 확인했고, 결과가 많은 질의는 30초를 넘겼다.
        constexpr qsizetype MaxVerdicts = 131072;
        const auto& Path = Row.path_;
        const auto Slash = Path.lastIndexOf('/');
        if (Slash < 2 || Slash == Path.size() - 1) return false;
        const auto Parent = Path.left(std::max<qsizetype>(3, Slash));
        if (const auto Known = verdicts_.constFind(Parent); Known != verdicts_.cend()) return *Known;
        const bool Allowed = bool(directory(Parent));
        if (verdicts_.size() < MaxVerdicts) verdicts_.insert(Parent, Allowed);
        return Allowed;
    }
}
