// 파일 패널 시험용 파일 시스템 플러그인. 서버 자료를 흉내 내고 <DLL>.mode 의 낱말로 동작을 고른다.
// 부른 함수는 <DLL>.calls 에 남긴다. 기존 hc_tc_data_fixture 의 원장 비교에 영향을 주지 않으려고 따로 둔다.
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define API extern "C" __declspec(dllexport)

namespace
{
    struct Item
    {
        std::wstring name_;
        bool folder_ = false;
        unsigned long long size_ = 0;
        unsigned mode_ = 0;
        std::string owner_;
        SYSTEMTIME modified_{};
    };
    struct Enumeration { std::vector<Item> items_; std::size_t at_ = 0; };

    HMODULE Module;
    std::mutex RecordLock;
    std::recursive_mutex ModeLock;
    std::map<std::wstring, unsigned> Modes;
    std::atomic_bool StopValue{false};
    int Plugin;
    int (__stdcall *Progress)(int, wchar_t*, wchar_t*, int);
    void (__stdcall *Log)(int, int, wchar_t*);

    std::wstring beside(const wchar_t* Suffix)
    {
        wchar_t Path[MAX_PATH]{};
        GetModuleFileNameW(Module, Path, MAX_PATH);
        return std::wstring(Path) + Suffix;
    }
    std::string utf8(const std::wstring& Text)
    {
        const int Bytes = WideCharToMultiByte(CP_UTF8, 0, Text.data(), int(Text.size()), nullptr, 0, nullptr, nullptr);
        std::string Value(Bytes, '\0');
        if (Bytes) WideCharToMultiByte(CP_UTF8, 0, Text.data(), int(Text.size()), Value.data(), Bytes, nullptr, nullptr);
        return Value;
    }
    std::string read(const wchar_t* Suffix)
    {
        FILE* File = nullptr;
        if (_wfopen_s(&File, beside(Suffix).c_str(), L"rb")) return {};
        char Text[2048]{};
        const auto Count = fread(Text, 1, sizeof(Text) - 1, File);
        fclose(File);
        return {Text, Count};
    }
    bool has(const char* Word) { return (" " + read(L".mode") + " ").find(std::string(" ") + Word + " ") != std::string::npos; }
    void record(const char* Name, const std::string& Args = {})
    {
        const auto Error = GetLastError();
        std::lock_guard Lock(RecordLock);
        FILE* File = nullptr;
        if (!_wfopen_s(&File, beside(L".calls").c_str(), L"ab")) {
            fprintf(File, "%s %s\n", Name, Args.c_str());
            fclose(File);
        }
        SetLastError(Error);
    }
    SYSTEMTIME at(WORD Year, WORD Month, WORD Day, WORD Hour, WORD Minute) { return {Year, Month, 0, Day, Hour, Minute, 0, 0}; }
    std::vector<Item> list(const std::wstring& Folder)
    {
        const auto Server = at(2026, 12, 24, 9, 0);
        if (Folder == L"\\") return {{L"배포 서버", true, 0, 0755, "root", Server}, {L"테스트 서버", true, 0, 0755, "root", Server}};
        if (Folder == L"\\배포 서버")
            return {{L"big", true, 0, 0755, "web", Server}, {L"htdocs", true, 0, 0755, "web", Server},
                {L"links", true, 0, 0755, "web", Server}, {L"logs", true, 0, 0755, "web", Server}};
        if (Folder == L"\\배포 서버\\htdocs")
            return {{L"backup", true, 0, 0750, "web", at(2026, 12, 23, 23, 10)},
                {L"css", true, 0, 0755, "web", at(2026, 12, 11, 10, 2)},
                {L"images", true, 0, 0755, "web", at(2026, 12, 24, 10, 48)},
                {L"backup-1223.tar", false, 9577777069ull, 0640, "web", at(2026, 12, 23, 23, 42)},
                {L"index.html", false, 14541, 0644, "web", at(2026, 12, 11, 10, 5)},
                {L"README.md", false, 1106, 0644, "web", at(2026, 10, 2, 8, 55)},
                {L"site.conf", false, 2365, 0644, "root", {}}};
        if (Folder == L"\\배포 서버\\links")
            return {{L"fail.txt", false, 10, 0644, "web", Server}, {L"go.lnk", false, 10, 0777, "web", Server},
                {L"hang.txt", false, 10, 0644, "web", Server}, {L"self.txt", false, 10, 0644, "web", Server}};
        if (Folder == L"\\배포 서버\\logs")
            return {{L"app.log", false, 10, 0644, "web", Server}, {L"slow.bin", false, 400, 0644, "web", Server}};
        if (Folder == L"\\배포 서버\\big") {
            std::vector<Item> Items;
            for (int I = 1; I <= 1500; ++I) {
                wchar_t Name[32];
                swprintf_s(Name, L"file-%04d.txt", I);
                Items.push_back({Name, false, unsigned(I), 0644, I % 2 ? "web" : "root", Server});
            }
            return Items;
        }
        return {};
    }
    bool find(const std::wstring& Path, Item& Out)
    {
        const auto Cut = Path.find_last_of(L'\\');
        if (Cut == std::wstring::npos) return false;
        for (auto& Value : list(Cut ? Path.substr(0, Cut) : L"\\"))
            if (Value.name_ == Path.substr(Cut + 1)) { Out = Value; return true; }
        return false;
    }
    void fill(const Item& Value, const std::wstring& Folder, WIN32_FIND_DATAW* Data)
    {
        *Data = {};
        wcscpy_s(Data->cFileName, Value.name_.c_str());
        Data->dwFileAttributes = (Value.folder_ ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL) | 0x80000000;
        Data->nFileSizeLow = DWORD(Value.size_);
        Data->nFileSizeHigh = DWORD(Value.size_ >> 32);
        std::lock_guard Lock(ModeLock);
        const auto Changed = Modes.find((Folder == L"\\" ? Folder : Folder + L"\\") + Value.name_);
        Data->dwReserved0 = Changed == Modes.end() ? Value.mode_ : Changed->second;
        if (Value.modified_.wYear) {
            FILETIME Local{};
            SystemTimeToFileTime(&Value.modified_, &Local);
            LocalFileTimeToFileTime(&Local, &Data->ftLastWriteTime);
        } else Data->ftLastWriteTime = {0xfffffffe, 0xffffffff};
    }
    std::map<HANDLE, std::wstring> Folders;
}

BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Reason, void*)
{
    if (Reason == DLL_PROCESS_ATTACH) Module = Instance;
    return TRUE;
}
API int __stdcall FsInitW(int Id, decltype(Progress) P, decltype(Log) L, void*) { Plugin = Id; Progress = P; Log = L; return 0; }
API void __stdcall FsGetDefRootName(char* Out, int Limit) { strcpy_s(Out, Limit, "FTPS"); }
API int __stdcall FsGetBackgroundFlags() { return has("ask") ? 7 : has("nobg") ? 0 : 3; }
API HANDLE __stdcall FsFindFirstW(wchar_t* Path, WIN32_FIND_DATAW* Data)
{
    record("list", utf8(Path));
    const std::wstring Folder(Path);
    if (Folder.size() > 1 && has("connect")) {
        // 기록에는 이름과 시각만 남아야 한다. 이 글자는 어느 화면에도 나오면 안 된다.
        wchar_t Open[] = L"CONNECT \\배포 서버", Secret[] = L"PASS hunter2", Ready[] = L"230 hunter2 logged in";
        Log(Plugin, 1, Open); Log(Plugin, 3, Secret); Log(Plugin, 5, Ready);
    }
    auto Items = list(Folder);
    if (Items.empty()) { SetLastError(ERROR_NO_MORE_FILES); return INVALID_HANDLE_VALUE; }
    auto* Cursor = new Enumeration{std::move(Items)};
    { std::lock_guard Lock(ModeLock); Folders[Cursor] = Folder; }
    fill(Cursor->items_[Cursor->at_++], Folder, Data);
    return Cursor;
}
API BOOL __stdcall FsFindNextW(HANDLE Handle, WIN32_FIND_DATAW* Data)
{
    auto& Cursor = *static_cast<Enumeration*>(Handle);
    if (Cursor.at_ == Cursor.items_.size()) { SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
    std::wstring Folder;
    { std::lock_guard Lock(ModeLock); Folder = Folders[Handle]; }
    fill(Cursor.items_[Cursor.at_++], Folder, Data);
    return TRUE;
}
API int __stdcall FsFindClose(HANDLE Handle)
{
    { std::lock_guard Lock(ModeLock); Folders.erase(Handle); }
    delete static_cast<Enumeration*>(Handle);
    return 0;
}
API int __stdcall FsGetFileW(wchar_t* Remote, wchar_t* Local, int, void*)
{
    record("get", utf8(Remote));
    Item Value;
    if (!find(Remote, Value) || Value.size_ > 1 << 20) return 2;
    const auto File = CreateFileW(Local, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (File == INVALID_HANDLE_VALUE) return 4;
    const std::string Bytes(std::size_t(Value.size_), 'x');
    DWORD Written = 0;
    int Result = 0;
    if (Value.name_ == L"slow.bin") {
        for (DWORD Done = 0; Done < Bytes.size() && !Result; Done += 2) {
            WriteFile(File, Bytes.data() + Done, 2, &Written, nullptr);
            if (Progress(Plugin, Remote, Local, int(Done * 100 / Bytes.size()))) Result = 5;
            Sleep(50);
        }
    } else WriteFile(File, Bytes.data(), DWORD(Bytes.size()), &Written, nullptr);
    CloseHandle(File);
    if (Result) DeleteFileW(Local);
    return Result;
}
API int __stdcall FsPutFileW(wchar_t*, wchar_t* Remote, int) { record("put", utf8(Remote)); return 0; }
API BOOL __stdcall FsDisconnectW(wchar_t* Path)
{
    record("disconnect", utf8(Path));
    if (has("disconnectfail")) return FALSE;
    wchar_t Text[] = L"DISCONNECT hunter2";
    Log(Plugin, 2, Text);
    return TRUE;
}
API int __stdcall FsExecuteFileW(HWND, wchar_t* Path, wchar_t* Verb)
{
    record("execute", utf8(Path) + " " + utf8(Verb));
    const std::wstring Command(Verb), Name(Path);
    if (Command == L"open") {
        if (Name.ends_with(L"fail.txt")) return 1;
        if (Name.ends_with(L"hang.txt")) { Sleep(6000); return 0; }
        if (Name.ends_with(L"go.lnk")) {
            const auto Target = read(L".target");
            Path[MultiByteToWideChar(CP_UTF8, 0, Target.data(), int(Target.size()), Path, MAX_PATH - 1)] = 0;
            return -2;
        }
        return -1;
    }
    if (Command.starts_with(L"chmod ")) {
        if (has("chmodfail")) return 1;
        std::lock_guard Lock(ModeLock);
        Modes[Name] = wcstoul(Command.c_str() + 6, nullptr, 8);
        return 0;
    }
    if (Command == L"properties") {
        if (has("propsslow")) Sleep(2000);
        return has("propsfail") ? 1 : has("propsnone") ? -1 : 0;
    }
    if (Command == L"quote slow") Sleep(2000);
    return Command == L"quote fail" ? 1 : 0;
}
API BOOL __stdcall FsLinksToLocalFiles() { return has("local"); }
API BOOL __stdcall FsGetLocalNameW(wchar_t* Path, int Limit)
{
    record("local", utf8(Path));
    Item Value;
    if (!has("local") || !find(Path, Value) || Value.folder_) return FALSE;
    const auto Target = read(L".target");
    Path[MultiByteToWideChar(CP_UTF8, 0, Target.data(), int(Target.size()), Path, Limit - 1)] = 0;
    return TRUE;
}
API int __stdcall FsContentGetSupportedField(int Index, char* Name, char* Units, int Limit)
{
    static const struct { const char* name_; const char* units_; int type_; } Fields[]{
        {"Owner", "", 8}, {"Slow", "", 8}, {"Checksum", "", 8}, {"Length", "bytes|KB", 2}, {"Broken", "", 8}};
    if (Index < 0 || Index >= int(std::size(Fields))) return 0;
    strcpy_s(Name, Limit, Fields[Index].name_);
    strcpy_s(Units, Limit, Fields[Index].units_);
    return Fields[Index].type_;
}
API int __stdcall FsContentGetDefaultSortOrder(int Index) { return Index == 3 ? -1 : 1; }
API int __stdcall FsContentGetValueW(wchar_t* Path, int Index, int Unit, void* Out, int Limit, int Flags)
{
    record("value", utf8(Path) + " " + std::to_string(Index) + " " + std::to_string(Flags));
    Item Value;
    if (!find(Path, Value)) return -2;
    const auto Text = [&](const std::string& Bytes) { strcpy_s(static_cast<char*>(Out), Limit, Bytes.c_str()); return 8; };
    if (Index == 0) return Text(Value.owner_);
    if (Index == 1) {
        if (Flags & 1) { Text("..."); return 0; }
        StopValue = false;
        const int Turns = has("hang") ? 1500 : 30;
        for (int I = 0; I < Turns; ++I) {
            Sleep(10);
            if (StopValue && !has("stubborn")) return -2;
        }
        return Text("slow " + utf8(Value.name_));
    }
    if (Index == 2) {
        if (Flags & 1) { Text("?"); return -4; }
        return Text("sum " + utf8(Value.name_));
    }
    if (Index == 3) {
        if (Value.folder_) return -3;
        const long long Number = Unit ? Value.size_ / 1024 : Value.size_;
        std::memcpy(Out, &Number, sizeof(Number));
        return 2;
    }
    return -2;
}
API void __stdcall FsContentStopGetValueW(wchar_t* Path) { record("stop", utf8(Path)); StopValue = true; }
API BOOL __stdcall FsContentGetDefaultViewW(wchar_t* Body, wchar_t* Headers, wchar_t* Widths, wchar_t* Options, int Limit)
{
    if (has("noview")) return FALSE;
    // SDK 규격대로 줄바꿈은 역슬래시와 n 두 글자로 준다.
    wcscpy_s(Body, Limit, L"[=tc.size]\\n[=tc.attributestr]\\n[=<fs>.Owner]\\n[=tc.writetime]\\n[=<fs>.Missing]");
    wcscpy_s(Headers, Limit, L"크기\\n권한\\n소유자\\n수정한 날짜\\n없는 열");
    wcscpy_s(Widths, Limit, L"150,25,-75,95,60,120,40");
    wcscpy_s(Options, Limit, L"-1|0");
    return TRUE;
}
API int __stdcall FsExtractCustomIconW(wchar_t* Path, int Flags, HICON* Icon)
{
    if (has("noicon")) return 0;
    record("icon", utf8(Path) + " " + std::to_string(Flags));
    const std::wstring Name(Path);
    const bool Late = Name.ends_with(L"README.md");
    if (!Late && !Name.ends_with(L"index.html")) return 0;
    if (Late && !(Flags & 2)) return 3;
    std::vector<DWORD> Pixels(32 * 32, Late ? 0xff0000ff : 0xffff0000);
    std::vector<BYTE> Mask(32 * 32 / 8);
    ICONINFO Info{TRUE};
    Info.hbmColor = CreateBitmap(32, 32, 1, 32, Pixels.data());
    Info.hbmMask = CreateBitmap(32, 32, 1, 1, Mask.data());
    *Icon = CreateIconIndirect(&Info);
    DeleteObject(Info.hbmColor);
    DeleteObject(Info.hbmMask);
    return 2;
}
API int __stdcall FsGetPreviewBitmapW(wchar_t* Path, int Width, int Height, HBITMAP* Bitmap)
{
    record("preview", utf8(Path));
    const std::wstring Name(Path);
    const bool Keep = Name.ends_with(L"index.html");
    if (!Keep && !Name.ends_with(L"site.conf")) return 0;
    std::vector<DWORD> Pixels(std::size_t(Width) * Height, Keep ? 0xff00ff00 : 0xffff00ff);
    *Bitmap = CreateBitmap(Width, Height, 1, 32, Pixels.data());
    return Keep ? 257 : 1;
}
