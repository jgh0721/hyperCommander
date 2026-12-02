#include "processInfo.hpp"

#include "ntApi.hpp"
#include "processSnapshot.hpp"

#include <appmodel.h>
#include <processsnapshot.h>
#include <psapi.h>
#include <sddl.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cwctype>
#include <map>
#include <mutex>

namespace hc::system {

namespace {
struct Handle
{
    HANDLE value = nullptr;
    explicit Handle( HANDLE Value = nullptr ) : value( Value ) {}
    ~Handle() { if( value && value != INVALID_HANDLE_VALUE ) CloseHandle( value ); }
    Handle( const Handle& ) = delete;
    Handle& operator=( const Handle& ) = delete;
};

HANDLE OpenVerified( const ProcessKey& Key, DWORD Rights )
{
    HANDLE Process = OpenProcess( Rights | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Key.pid );
    if( Process && ( !Key.createTime || ProcessCreateTime( Process ) != Key.createTime ) )
    {
        CloseHandle( Process );
        SetLastError( ERROR_NOT_FOUND );
        return nullptr;
    }
    return Process;
}

// ProcessVmCounters uses the native VM_COUNTERS_EX layout, including the virtual address space.
struct VmCounters
{
    SIZE_T peakVirtual, virtualSize;
    ULONG faults;
    SIZE_T peakWs, ws, peakPagedPool, pagedPool, peakNonPagedPool, nonPagedPool, pagefile, peakPagefile, privateBytes;
};

void ReadWorkingSet( HANDLE Process, ProcessPerformance& Out )
{
    SYSTEM_INFO System{};
    GetSystemInfo( &System );
    const auto PageSize = System.dwPageSize;
    size_t Capacity = Out.workingSet.value_or( 0 ) / PageSize + 1024;
    for( int Attempt = 0; Attempt < 3 && Capacity <= 8 * 1024 * 1024; ++Attempt )
    {
        std::vector<ULONG_PTR> Buffer( Capacity + 1 );
        auto* Ws = reinterpret_cast<PSAPI_WORKING_SET_INFORMATION*>( Buffer.data() );
        if( QueryWorkingSet( Process, Ws, DWORD( Buffer.size() * sizeof( ULONG_PTR ) ) ) )
        {
            uint64_t Shareable = 0, Shared = 0;
            for( size_t Index = 0; Index < Ws->NumberOfEntries; ++Index )
            {
                const auto& Page = Ws->WorkingSetInfo[Index];
                if( Page.Shared ) ++Shareable;
                if( Page.Shared && Page.ShareCount > 1 ) ++Shared;
            }
            Out.privateWorkingSet = ( Ws->NumberOfEntries - Shareable ) * PageSize;
            Out.shareableWorkingSet = Shareable * PageSize;
            Out.sharedWorkingSet = Shared * PageSize;
            return;
        }
        if( GetLastError() != ERROR_BAD_LENGTH ) return;
        Capacity = std::max<size_t>( Capacity * 2, Ws->NumberOfEntries + 1024 );
    }
}

std::wstring Lower( std::wstring Text )
{
    std::transform( Text.begin(), Text.end(), Text.begin(), [] ( wchar_t C ) { return wchar_t( std::towlower( C ) ); } );
    return Text;
}

std::wstring FileName( const std::wstring& Path )
{
    const auto Cut = Path.find_last_of( L"\\/" );
    return Cut == std::wstring::npos ? Path : Path.substr( Cut + 1 );
}

std::vector<unsigned char> TokenInformation( HANDLE Token, TOKEN_INFORMATION_CLASS Class )
{
    DWORD Size = 0;
    GetTokenInformation( Token, Class, nullptr, 0, &Size );
    if( Size == 0 )
        return {};
    std::vector<unsigned char> Buffer( Size );
    if( !GetTokenInformation( Token, Class, Buffer.data(), Size, &Size ) )
        return {};
    return Buffer;
}

std::wstring SidString( PSID Sid )
{
    LPWSTR Text = nullptr;
    if( !Sid || !ConvertSidToStringSidW( Sid, &Text ) )
        return {};
    std::wstring Result( Text );
    LocalFree( Text );
    return Result;
}

Integrity IntegrityFromRid( DWORD Rid )
{
    if( Rid >= SECURITY_MANDATORY_PROTECTED_PROCESS_RID ) return Integrity::Protected;
    if( Rid >= SECURITY_MANDATORY_SYSTEM_RID ) return Integrity::System;
    if( Rid >= SECURITY_MANDATORY_HIGH_RID ) return Integrity::High;
    if( Rid >= SECURITY_MANDATORY_MEDIUM_PLUS_RID ) return Integrity::MediumPlus;
    if( Rid >= SECURITY_MANDATORY_MEDIUM_RID ) return Integrity::Medium;
    if( Rid >= SECURITY_MANDATORY_LOW_RID ) return Integrity::Low;
    return Integrity::Untrusted;
}

std::wstring CommandLine( HANDLE Process )
{
    const auto& Api = nt::Functions();
    if( !Api.QueryInformationProcess )
        return {};
    ULONG Length = 0;
    Api.QueryInformationProcess( Process, nt::ProcessCommandLineInformationClass, nullptr, 0, &Length );
    if( Length == 0 || Length > 1024 * 1024 )
        return {};
    std::vector<unsigned char> Buffer( Length + sizeof( wchar_t ) );
    if( !nt::Succeeded( Api.QueryInformationProcess( Process, nt::ProcessCommandLineInformationClass, Buffer.data(), ULONG( Buffer.size() ), &Length ) ) )
        return {};
    const auto* Text = reinterpret_cast<const nt::UnicodeString*>( Buffer.data() );
    if( !Text->Buffer || Text->Length == 0 )
        return {};
    return std::wstring( Text->Buffer, Text->Length / sizeof( wchar_t ) );
}
} // namespace

ProcessSecurity QueryProcessSecurity( const ProcessKey& Key )
{
    ProcessSecurity Out;
    Handle Process( OpenVerified( Key, PROCESS_QUERY_INFORMATION ) );
    if( !Process.value ) return Out;
    PROCESS_MITIGATION_DEP_POLICY Dep{};
    if( GetProcessMitigationPolicy( Process.value, ProcessDEPPolicy, &Dep, sizeof( Dep ) ) )
    {
        Out.dep = Dep.Enable != 0;
        Out.permanentDep = Dep.Permanent != 0;
    }
    else
    {
        USHORT Machine{}, Native{};
        if( IsWow64Process2( Process.value, &Machine, &Native ) && Machine == IMAGE_FILE_MACHINE_UNKNOWN
            && ( Native == IMAGE_FILE_MACHINE_AMD64 || Native == IMAGE_FILE_MACHINE_ARM64 ) )
            Out.dep = Out.permanentDep = true;
    }
    PROCESS_MITIGATION_ASLR_POLICY Aslr{};
    if( GetProcessMitigationPolicy( Process.value, ProcessASLRPolicy, &Aslr, sizeof( Aslr ) ) )
        Out.aslrFlags = Aslr.Flags;
    PROCESS_MITIGATION_CONTROL_FLOW_GUARD_POLICY Cfg{};
    if( GetProcessMitigationPolicy( Process.value, ProcessControlFlowGuardPolicy, &Cfg, sizeof( Cfg ) ) )
        Out.cfg = Cfg.EnableControlFlowGuard != 0;
    PROCESS_MITIGATION_USER_SHADOW_STACK_POLICY Stack{};
    if( GetProcessMitigationPolicy( Process.value, ProcessUserShadowStackPolicy, &Stack, sizeof( Stack ) ) )
    {
        Out.shadowStack = Stack.EnableUserShadowStack != 0;
        Out.strictShadowStack = Stack.EnableUserShadowStackStrictMode != 0;
    }
    // Windows Information Protection is an optional OS component.
    struct EdpContext { ULONG states, count; PCWSTR identity; };
    static const HMODULE Edp = LoadLibraryExW( L"edputil.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32 );
    static const auto Get = Edp ? reinterpret_cast<HRESULT (WINAPI*)( ULONG, EdpContext** )>( GetProcAddress( Edp, "EdpGetContextForProcess" ) ) : nullptr;
    static const auto Free = Edp ? reinterpret_cast<void (WINAPI*)( EdpContext* )>( GetProcAddress( Edp, "EdpFreeContext" ) ) : nullptr;
    EdpContext* Context = nullptr;
    if( Get && Free && SUCCEEDED( Get( Key.pid, &Context ) ) && Context )
    {
        Out.enterprise = Context->identity ? Context->identity : L"";
        if( Out.enterprise->empty() && Context->states )
        {
            wchar_t Flags[24]{};
            swprintf_s( Flags, L"EDP (0x%lX)", Context->states );
            Out.enterprise = Flags;
        }
        Free( Context );
    }
    return Out;
}

ProcessPerformance QueryProcessPerformance( const ProcessKey& Key )
{
    ProcessPerformance Out;
    Handle Process( OpenVerified( Key, PROCESS_QUERY_INFORMATION | PROCESS_VM_READ ) );
    const bool CanReadWs = Process.value != nullptr;
    if( !Process.value ) Process.value = OpenVerified( Key, 0 );
    if( !Process.value ) { Out.error = GetLastError(); return Out; }
    FILETIME Created{}, Exited{}, Kernel{}, User{};
    if( GetProcessTimes( Process.value, &Created, &Exited, &Kernel, &User ) )
    {
        Out.kernelTime = ( uint64_t( Kernel.dwHighDateTime ) << 32 ) | Kernel.dwLowDateTime;
        Out.userTime = ( uint64_t( User.dwHighDateTime ) << 32 ) | User.dwLowDateTime;
    }
    ULONG64 Cycles{};
    if( QueryProcessCycleTime( Process.value, &Cycles ) ) Out.cycles = Cycles;
    IO_COUNTERS Io{};
    if( GetProcessIoCounters( Process.value, &Io ) )
    {
        Out.read = { Io.ReadOperationCount, Io.ReadTransferCount };
        Out.write = { Io.WriteOperationCount, Io.WriteTransferCount };
        Out.other = { Io.OtherOperationCount, Io.OtherTransferCount };
    }
    const auto Query = nt::Functions().QueryInformationProcess;
    VmCounters Vm{};
    if( Query && nt::Succeeded( Query( Process.value, 3, &Vm, sizeof( Vm ), nullptr ) ) )
    {
        Out.privateBytes = Vm.privateBytes;
        Out.peakPrivate = Vm.peakPagefile;
        Out.virtualBytes = Vm.virtualSize;
        Out.faults = Vm.faults;
        Out.workingSet = Vm.ws;
        Out.peakWorkingSet = Vm.peakWs;
    }
    ULONG IoPriority{}, Counts[2]{};
    if( Query && nt::Succeeded( Query( Process.value, 33, &IoPriority, sizeof( IoPriority ), nullptr ) ) )
        Out.ioPriority = IoPriority;
    if( Query && nt::Succeeded( Query( Process.value, 20, Counts, sizeof( Counts ), nullptr ) ) )
    {
        Out.handles = Counts[0];
        Out.peakHandles = Counts[1];
    }
    MEMORY_PRIORITY_INFORMATION Memory{};
    if( GetProcessInformation( Process.value, ProcessMemoryPriority, &Memory, sizeof( Memory ) ) )
        Out.memoryPriority = Memory.MemoryPriority;
    const auto GuiCount = [&]( DWORD Kind ) -> std::optional<uint32_t> {
        SetLastError( ERROR_SUCCESS );
        const DWORD Count = GetGuiResources( Process.value, Kind );
        if( Count || GetLastError() == ERROR_SUCCESS ) return Count;
        return {};
    };
    Out.gdi = GuiCount( GR_GDIOBJECTS );
    Out.user = GuiCount( GR_USEROBJECTS );
    if( CanReadWs ) ReadWorkingSet( Process.value, Out );
    return Out;
}

ProcessObjects QueryProcessHandles( const ProcessKey& Key )
{
    ProcessObjects Out;
    Handle Process( OpenVerified( Key, PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_DUP_HANDLE ) );
    if( !Process.value ) { Out.error = GetLastError(); return Out; }
    struct Capture
    {
        HPSS snapshot{};
        HPSSWALK marker{};
        ~Capture()
        {
            if( marker ) PssWalkMarkerFree( marker );
            if( snapshot ) PssFreeSnapshot( GetCurrentProcess(), snapshot );
        }
    } Data;
    Out.error = PssCaptureSnapshot( Process.value, PSS_CAPTURE_HANDLES | PSS_CAPTURE_HANDLE_BASIC_INFORMATION
                                    | PSS_CAPTURE_HANDLE_NAME_INFORMATION, 0, &Data.snapshot );
    if( Out.error ) return Out;
    Out.error = PssWalkMarkerCreate( nullptr, &Data.marker );
    if( Out.error ) return Out;
    PSS_HANDLE_ENTRY Entry{};
    while( ( Out.error = PssWalkSnapshot( Data.snapshot, PSS_WALK_HANDLES, Data.marker, &Entry, sizeof( Entry ) ) ) == ERROR_SUCCESS )
    {
        ProcessObject Row{ reinterpret_cast<uintptr_t>( Entry.Handle ), Entry.GrantedAccess };
        if( Entry.TypeName ) Row.typeOrModule.assign( Entry.TypeName, Entry.TypeNameLength / sizeof( wchar_t ) );
        if( Entry.ObjectName ) Row.nameOrPath.assign( Entry.ObjectName, Entry.ObjectNameLength / sizeof( wchar_t ) );
        Out.rows.push_back( std::move( Row ) );
    }
    if( Out.error == ERROR_NO_MORE_ITEMS ) Out.error = 0;
    return Out;
}

ProcessObjects QueryProcessModules( const ProcessKey& Key )
{
    ProcessObjects Out;
    Handle Process( OpenVerified( Key, 0 ) );
    if( !Process.value ) { Out.error = GetLastError(); return Out; }
    Handle Modules;
    for( int Attempt = 0; Attempt < 4; ++Attempt )
    {
        Modules.value = CreateToolhelp32Snapshot( TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, Key.pid );
        if( Modules.value != INVALID_HANDLE_VALUE ) break;
        Out.error = GetLastError();
        if( Out.error != ERROR_BAD_LENGTH ) return Out;
    }
    if( Modules.value == INVALID_HANDLE_VALUE ) return Out;
    MODULEENTRY32W Module{ sizeof( Module ) };
    if( Module32FirstW( Modules.value, &Module ) ) do
    {
        Out.rows.push_back( { reinterpret_cast<uintptr_t>( Module.modBaseAddr ), Module.modBaseSize, Module.szModule, Module.szExePath } );
    } while( Module32NextW( Modules.value, &Module ) );
    Out.error = GetLastError();
    if( Out.error == ERROR_NO_MORE_FILES ) Out.error = 0;
    return Out;
}

std::wstring ProcessImagePath( void* Process )
{
    std::wstring Path( 32768, L'\0' );
    DWORD Size = DWORD( Path.size() );
    if( !Process || !QueryFullProcessImageNameW( HANDLE( Process ), 0, Path.data(), &Size ) )
        return {};
    Path.resize( Size );
    return Path;
}

uint64_t ProcessCreateTime( void* Process )
{
    FILETIME Created{}, Exited{}, Kernel{}, User{};
    if( !Process || !GetProcessTimes( HANDLE( Process ), &Created, &Exited, &Kernel, &User ) )
        return 0;
    return ( uint64_t( Created.dwHighDateTime ) << 32 ) | Created.dwLowDateTime;
}

std::wstring ProcessUserSid( void* Process )
{
    HANDLE Raw = nullptr;
    if( !Process || !OpenProcessToken( HANDLE( Process ), TOKEN_QUERY, &Raw ) )
        return {};
    Handle Token( Raw );
    const auto Buffer = TokenInformation( Raw, TokenUser );
    if( Buffer.empty() )
        return {};
    return SidString( reinterpret_cast<const TOKEN_USER*>( Buffer.data() )->User.Sid );
}

std::wstring CurrentUserSid()
{
    static const std::wstring Value = ProcessUserSid( GetCurrentProcess() );
    return Value;
}

std::wstring AccountName( const std::wstring& Sid )
{
    static std::mutex Lock;
    static std::map<std::wstring, std::wstring> Cache;
    {
        std::lock_guard Guard( Lock );
        if( const auto Found = Cache.find( Sid ); Found != Cache.end() )
            return Found->second;
    }
    PSID Native = nullptr;
    std::wstring Result;
    if( ConvertStringSidToSidW( Sid.c_str(), &Native ) )
    {
        wchar_t Name[256]{}, Domain[256]{};
        DWORD NameSize = 256, DomainSize = 256;
        SID_NAME_USE Use{};
        if( LookupAccountSidW( nullptr, Native, Name, &NameSize, Domain, &DomainSize, &Use ) )
            Result = DomainSize && Use != SidTypeWellKnownGroup ? std::wstring( Domain ) + L"\\" + Name : std::wstring( Name );
        LocalFree( Native );
    }
    if( Result.empty() )
        Result = Sid;
    std::lock_guard Guard( Lock );
    if( Cache.size() > 512 )
        Cache.clear();
    Cache.emplace( Sid, Result );
    return Result;
}

bool QueryProcessDetails( uint32_t Pid, uint64_t CreateTime, ProcessDetails& Out )
{
    Out = {};
    if( Pid == 0 || Pid == 4 )
        return false;
    Handle Process( OpenProcess( PROCESS_QUERY_LIMITED_INFORMATION, FALSE, Pid ) );
    if( !Process.value )
        return false;
    if( CreateTime && ProcessCreateTime( Process.value ) != CreateTime )
        return false;
    Out.opened = true;
    Out.imagePath = ProcessImagePath( Process.value );
    Out.commandLine = CommandLine( Process.value );
    Out.priorityClass = GetPriorityClass( Process.value );
    BOOL Critical = FALSE;
    if( IsProcessCritical( Process.value, &Critical ) )
        Out.critical = Critical != FALSE;
    PROCESS_PROTECTION_LEVEL_INFORMATION Protection{};
    if( GetProcessInformation( Process.value, ProcessProtectionLevelInfo, &Protection, sizeof( Protection ) ) )
        Out.protectedProcess = Protection.ProtectionLevel != PROTECTION_LEVEL_NONE;
    USHORT ProcessMachine = 0, NativeMachine = 0;
    if( IsWow64Process2( Process.value, &ProcessMachine, &NativeMachine ) )
        Out.wow64 = ProcessMachine != IMAGE_FILE_MACHINE_UNKNOWN;
    UINT32 PackageLength = 0;
    if( GetPackageFullName( Process.value, &PackageLength, nullptr ) == ERROR_INSUFFICIENT_BUFFER && PackageLength )
    {
        std::wstring Package( PackageLength, L'\0' );
        if( GetPackageFullName( Process.value, &PackageLength, Package.data() ) == ERROR_SUCCESS )
        {
            Package.resize( wcslen( Package.c_str() ) );
            Out.packaged = true;
            Out.packageName = Package;
        }
    }
    HANDLE RawToken = nullptr;
    if( OpenProcessToken( Process.value, TOKEN_QUERY, &RawToken ) )
    {
        Handle Token( RawToken );
        Out.tokenRead = true;
        if( const auto User = TokenInformation( RawToken, TokenUser ); !User.empty() )
        {
            Out.userSid = SidString( reinterpret_cast<const TOKEN_USER*>( User.data() )->User.Sid );
            Out.userName = AccountName( Out.userSid );
        }
        if( const auto Label = TokenInformation( RawToken, TokenIntegrityLevel ); !Label.empty() )
        {
            const auto* Mandatory = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>( Label.data() );
            const auto Count = *GetSidSubAuthorityCount( Mandatory->Label.Sid );
            if( Count > 0 )
                Out.integrity = IntegrityFromRid( *GetSidSubAuthority( Mandatory->Label.Sid, Count - 1 ) );
        }
        TOKEN_ELEVATION Elevation{};
        DWORD Size = 0;
        if( GetTokenInformation( RawToken, TokenElevation, &Elevation, sizeof( Elevation ), &Size ) )
            Out.elevated = Elevation.TokenIsElevated != 0;
    }
    return true;
}

bool IsSystemCriticalName( const std::wstring& ImageName )
{
    static const std::vector<std::wstring> Names{ L"system", L"registry", L"smss.exe", L"csrss.exe", L"wininit.exe", L"services.exe",
                                                  L"lsass.exe", L"winlogon.exe", L"memory compression", L"secure system", L"lsaiso.exe" };
    const auto Name = Lower( FileName( ImageName ) );
    return std::find( Names.begin(), Names.end(), Name ) != Names.end();
}

ActionCheck CheckAction( void* Process, uint32_t Pid, uint32_t CallerPid, const std::vector<std::wstring>& Blocked, const std::vector<std::wstring>& Product )
{
    if( Pid <= 4 )
        return { Verdict::Blocked, "system-process" };
    if( Pid == CallerPid || Pid == GetCurrentProcessId() )
        return { Verdict::Blocked, "self" };
    const auto Image = Process ? ProcessImagePath( Process ) : std::wstring{};
    if( Image.empty() )
        return { Verdict::Blocked, "process-unverified" };
    const auto Name = Lower( FileName( Image ) );
    for( const auto& Item : Blocked )
        if( Lower( Item ) == Name )
            return { Verdict::Blocked, "self" };
    BOOL Critical = FALSE;
    if( IsProcessCritical( HANDLE( Process ), &Critical ) && Critical )
        return { Verdict::Blocked, "critical-process" };
    static const std::wstring WindowsDirectory = [] {
        wchar_t Buffer[MAX_PATH]{};
        const UINT Length = GetWindowsDirectoryW( Buffer, MAX_PATH );
        return Lower( std::wstring( Buffer, Length ) + L"\\" );
    }();
    if( IsSystemCriticalName( Image ) && Lower( Image ).rfind( WindowsDirectory, 0 ) == 0 )
        return { Verdict::Blocked, "critical-process" };
    PROCESS_PROTECTION_LEVEL_INFORMATION Protection{};
    if( GetProcessInformation( HANDLE( Process ), ProcessProtectionLevelInfo, &Protection, sizeof( Protection ) )
        && Protection.ProtectionLevel != PROTECTION_LEVEL_NONE )
        return { Verdict::Blocked, "protected-process" };
    for( const auto& Item : Product )
        if( Lower( Item ) == Name )
            return { Verdict::Warn, "product-process" };
    return { Verdict::Allowed, {} };
}

} // namespace hc::system
