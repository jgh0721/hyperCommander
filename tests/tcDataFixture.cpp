#include <windows.h>
#include <string>
#include <map>
#include <vector>
#include <cstring>
#include <cstdio>
#include <thread>

#define API extern "C" __declspec(dllexport)
#include "tcWfxFixture.inl"
namespace
{
    std::recursive_mutex FileLock;
    std::map<std::wstring, std::string> Files{{L"\\hello.txt", "hello from WFX"}, {L"\\한글.txt", "unicode"}, {L"\\folder\\child.txt", "child"}};
    int Plugin, Crypto;
    int (__stdcall *Progress)(int, wchar_t*, wchar_t*, int);
    BOOL (__stdcall *Ask)(int, int, wchar_t*, wchar_t*, wchar_t*, int);
    void (__stdcall *Log)(int, int, wchar_t*);
    int (__stdcall *Crypt)(int, int, int, wchar_t*, wchar_t*, int);
    std::map<std::wstring, DWORD> Attributes;
    std::map<std::wstring, FILETIME> Modified;
    struct Enumeration { std::vector<std::wstring> names_; std::size_t at_ = 0; std::wstring parent_; };
    void Fill(Enumeration& Cursor, WIN32_FIND_DATAW* Data)
    {
        *Data = {}; const auto Name = Cursor.names_[Cursor.at_++]; wcscpy_s(Data->cFileName, Name.c_str());
        Data->dwFileAttributes = Name == L"folder" ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        Data->nFileSizeLow = DWORD(Files[Cursor.parent_ + Name].size());
        Data->ftLastWriteTime = {123456789, 31000000};
        const auto Path = Cursor.parent_ + Name;
        if (Name == L"child.txt") {
            Data->ftLastWriteTime = {0xfffffffe, 0xffffffff};
            Data->dwFileAttributes |= 0x80000000;
            Data->dwReserved0 = 0644;
        }
        if (Attributes.contains(Path)) Data->dwFileAttributes = Attributes[Path];
        if (Modified.contains(Path)) Data->ftLastWriteTime = Modified[Path];
    }
    void Fault(const wchar_t* Name)
    { if (wcsstr(Name, L"crash")) RaiseException(0xc0000005, 0, 0, nullptr); if (wcsstr(Name, L"hang")) Sleep(INFINITE); }
}
API int __stdcall FsInit(int Id, void*, void*, void*) { record(__FUNCTION__, std::to_string(Id)); return 0; }
API int __stdcall FsInitW(int Id, decltype(Progress) P, decltype(Log) L, decltype(Ask) A)
{ record(__FUNCTION__,std::to_string(Id)); Plugin = Id; Progress = P; Log = L; Ask = A; return 0; }
API void __stdcall FsSetCryptCallbackW(decltype(Crypt) Callback, int Number, int)
{ record(__FUNCTION__,std::to_string(Number)); Crypt = Callback; Crypto = Number; }
API HANDLE __stdcall FsFindFirstW(wchar_t* Path, WIN32_FIND_DATAW* Data)
{
    record(__FUNCTION__,text(Path));
    if (!wcscmp(Path, L"\\ask")) {
        bool Ok = true;
        std::thread([&] {
            wchar_t Title[] = L"fixture", Text[] = L"question";
            Log(Plugin, 1, Title);
            for (int Type = 0; Type <= 10; ++Type) {
                wchar_t Answer[16] = L"default";
                if (!Ask(Plugin, Type, Title, Text, Type < 8 ? Answer : nullptr, Type < 8 ? 16 : 0)
                    || (Type < 8 && wcscmp(Answer, L"answer"))) { Ok = false; break; }
            }
        }).join();
        if (!Ok) { SetLastError(ERROR_ACCESS_DENIED); return INVALID_HANDLE_VALUE; }
    }
    if (!wcscmp(Path, L"\\login")) {
        wchar_t Connection[] = L"test", Password[64]{};
        if (!Crypt || (Crypt(Plugin, Crypto, 3, Connection, Password, 64) != 0
            && (!Ask(Plugin, 2, Connection, nullptr, Password, 64) || Crypt(Plugin, Crypto, 1, Connection, Password, 0)))
            || wcscmp(Password, L"answer")) { SetLastError(ERROR_ACCESS_DENIED); return INVALID_HANDLE_VALUE; }
    }
    if (!wcscmp(Path, L"\\late")) {
        std::thread([] {
            Sleep(75);
            wchar_t Result[16]{};
            Ask(Plugin, 2, nullptr, nullptr, Result, 16);
            Progress(Plugin, nullptr, nullptr, 100);
        }).detach();
    }
    std::lock_guard Lock(FileLock);
    Fault(Path); auto* Cursor = new Enumeration; Cursor->parent_ = Path; if (Cursor->parent_.back() != L'\\') Cursor->parent_ += L'\\';
    if (Cursor->parent_ == L"\\") Cursor->names_.push_back(L"folder");
    for (const auto& [Key, Value] : Files)
        if (Key.starts_with(Cursor->parent_)) { const auto Tail = Key.substr(Cursor->parent_.size()); if (!Tail.empty() && Tail.find(L'\\') == std::wstring::npos && Tail != L"folder") Cursor->names_.push_back(Tail); }
    if (Cursor->names_.empty()) { delete Cursor; SetLastError(ERROR_NO_MORE_FILES); return INVALID_HANDLE_VALUE; }
    Fill(*Cursor, Data); return Cursor;
}
API BOOL __stdcall FsFindNextW(HANDLE Handle, WIN32_FIND_DATAW* Data)
{ record(__FUNCTION__); std::lock_guard Lock(FileLock); auto& Cursor = *static_cast<Enumeration*>(Handle); if (Cursor.at_ == Cursor.names_.size()) { SetLastError(ERROR_NO_MORE_FILES); return FALSE; } Fill(Cursor, Data); return success(); }
API int __stdcall FsFindClose(HANDLE Handle) { record(__FUNCTION__); delete static_cast<Enumeration*>(Handle); return 0; }
API int __stdcall FsGetFileW(wchar_t* Remote, wchar_t* Local, int Flags, void*)
{
    record(__FUNCTION__,text(Remote)+" "+std::to_string(Flags));
    Fault(Remote);
    const std::wstring Path(Remote);
    if (Path == L"\\ask-transfer") {
        wchar_t Answer[16]{};
        if (!Ask(Plugin, 2, nullptr, nullptr, Answer, 16)) return 5;
        return 3;
    }
    if (Path.starts_with(L"\\code")) return Remote[5] - L'0';
    if (Path == L"\\silent") Sleep(450);
    if (Path == L"\\growth") {
        auto File = CreateFileW(Local, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (File == INVALID_HANDLE_VALUE) return 4;
        for (int I = 0; I < 14; ++I) {
            DWORD Written; WriteFile(File, "a", 1, &Written, nullptr); FlushFileBuffers(File); Sleep(70);
        }
        CloseHandle(File);
        return 0;
    }
    if (Path == L"\\tenminutes") Sleep(605000);
    if (Path == L"\\slow") {
        for (int I = 0; I < 200; ++I) {
            if (Progress(Plugin, Remote, Local, I / 2)) return 5;
            Sleep(10);
        }
    }
    std::lock_guard Lock(FileLock);
    auto At = Files.find(Path == L"\\silent" || Path == L"\\tenminutes" || Path == L"\\slow" ? L"\\hello.txt" : Path);
    if (At == Files.end()) return 2;
    if (Path == L"\\before.bin") return 3;
    if (!(Flags & 3) && GetFileAttributesW(Local) != INVALID_FILE_ATTRIBUTES) return 7;
    const auto File = CreateFileW(Local, GENERIC_WRITE, FILE_SHARE_READ, nullptr, (Flags & 2) ? OPEN_EXISTING : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (File == INVALID_HANDLE_VALUE) return 4;
    const DWORD Offset = (Flags & 2) ? SetFilePointer(File, 0, nullptr, FILE_END) : 0;
    DWORD Written = 0;
    const bool Interrupted = Path == L"\\during.bin" || (Path == L"\\partial.bin" && !(Flags & 2));
    const auto Ok = Offset <= At->second.size() && WriteFile(File, At->second.data() + Offset,
        Interrupted ? 5 : DWORD(At->second.size() - Offset), &Written, nullptr);
    CloseHandle(File);
    if (!Ok) return 4;
    if (Interrupted) return 5;
    if (Flags & 2) Files[L"\\resume\\bytes"] = std::string(Written, 'x');
    if (Flags & 4) {
        Files.erase(At);
        if (Path == L"\\after.bin") return 4;
        if (Path == L"\\abort.bin") return 5;
        if (Path == L"\\killed.bin") Sleep(INFINITE);
    }
    return 0;
}
API int __stdcall FsPutFileW(wchar_t* Local, wchar_t* Remote, int Flags)
{
    record(__FUNCTION__,text(Remote)+" "+std::to_string(Flags));
    if (!wcscmp(Remote,L"\\slow")) {
        for(int I=0;I<200;++I){ if(Progress(Plugin,Local,Remote,I/2))return 5;Sleep(10); }
    }
    std::lock_guard Lock(FileLock);
    Fault(Remote); if (!(Flags & 3) && Files.contains(Remote)) return 1;
    const auto File = CreateFileW(Local, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); if (File == INVALID_HANDLE_VALUE) return 3;
    std::string Bytes(GetFileSize(File, nullptr), '\0'); DWORD Read; const auto Ok = ReadFile(File, Bytes.data(), DWORD(Bytes.size()), &Read, nullptr); CloseHandle(File);
    if (!Ok) return 3;
    if (!wcscmp(Remote, L"\\corrupt.bin") && !Bytes.empty()) Bytes[0] ^= 1;
    Files[Remote] = std::move(Bytes); if ((Flags & 4) && !DeleteFileW(Local)) return 4; return 0;
}
API BOOL __stdcall FsDeleteFileW(wchar_t* Name) { record(__FUNCTION__,text(Name)); std::lock_guard Lock(FileLock); return Files.erase(Name) ? success() : FALSE; }
API BOOL __stdcall FsMkDirW(wchar_t* Name) { record(__FUNCTION__,text(Name)); return success(); }
API BOOL __stdcall FsRemoveDirW(wchar_t* Name) { record(__FUNCTION__,text(Name)); return success(); }
API BOOL __stdcall FsSetAttrW(wchar_t* Name, int Value) { record(__FUNCTION__,text(Name)+" "+std::to_string(Value)); std::lock_guard Lock(FileLock);
    if(mode()=="bad")return 42;
    if(mode()=="fail"||!Files.contains(Name)) return FALSE; Attributes[Name] = DWORD(Value); return success(); }
API BOOL __stdcall FsSetTimeW(wchar_t* Name, FILETIME*, FILETIME*, FILETIME* Value) { record(__FUNCTION__,text(Name)+" "+(Value?std::to_string(Value->dwLowDateTime):"-")); std::lock_guard Lock(FileLock);
    if(mode()=="bad")return 42;
    if(mode()=="fail"||!Files.contains(Name)) return FALSE; if (Value) Modified[Name] = *Value; return success(); }
API int __stdcall FsRenMovFileW(wchar_t* From, wchar_t* To, BOOL Move, BOOL Replace, void*)
{
    record(__FUNCTION__,text(From)+" "+text(To)+" "+std::to_string(Move)+" "+std::to_string(Replace));
    std::lock_guard Lock(FileLock);
    if(mode()=="bad")return 42;
    if(mode()=="fail")return 3;
    if(!Move && mode()=="fallback")return 6;
    if(!Files.contains(From))return 2;
    if(!Replace && Files.contains(To))return 1;
    Files[To]=Files[From];
    if(Move)Files.erase(From);
    return 0;
}
API int __stdcall ContentGetDefaultSortOrder(int Index) { return Index == 0 ? -1 : 1; }
API int __stdcall ContentGetSupportedField(int Index, char* Name, char* Units, int Max)
{
    if (Index >= 10) return 0; sprintf_s(Name, Max, "field%d", Index); Units[0] = 0;
    if (Index == 1) strcpy_s(Units, Max, "base|tenfold"); if (Index == 7) strcpy_s(Units, Max, "alpha|beta");
    const int Types[]{2, 3, 6, 11, 4, 10, 11, 7, 11, 9}; return Types[Index];
}
API int __stdcall ContentGetValueW(wchar_t* Name, int Field, int Unit, void* Value, int Max, int Flags)
{
    Fault(Name); if (Unit == 99) { memset(Value, 'X', Max); return 11; }
    if (Field == 0) { const long long Number = 9007199254740993LL; memcpy(Value, &Number, 8); return 2; }
    if (Field == 1) { const double Number = Unit == 1 ? 32.5 : 3.25; memcpy(Value, &Number, 8); wcscpy_s(reinterpret_cast<wchar_t*>(static_cast<char*>(Value) + 8), (Max - 8) / 2, L"표시값"); return 3; }
    if (Field == 2) { const int Number = 1; memcpy(Value, &Number, 4); return 6; }
    if (Field == 3) { wcscpy_s(static_cast<wchar_t*>(Value), Max / 2, L"한글 metadata"); return 11; }
    if (Field == 4) { const WORD Date[]{2026, 9, 12}; memcpy(Value, Date, 6); return 4; }
    if (Field == 5) { const long long Time = 134000000000000000LL; memcpy(Value, &Time, 8); return 10; }
    if (Field == 7) { strcpy_s(static_cast<char*>(Value), Max, "alpha"); return 7; }
    if (Field == 8) { if (Flags) { wcscpy_s(static_cast<wchar_t*>(Value), Max / 2, L"요청 필요"); return -4; } wcscpy_s(static_cast<wchar_t*>(Value), Max / 2, L"explicit"); return 11; }
    if (Field == 9) { strcpy_s(static_cast<char*>(Value), Max, "search only"); return 9; }
    if (Field == 6) { if (Flags) return 0; wcscpy_s(static_cast<wchar_t*>(Value), Max / 2, L"resolved"); return 11; }
    return -1;
}
