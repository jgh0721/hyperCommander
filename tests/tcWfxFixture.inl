#pragma once
/// 플랫폼/프레임워크 헤더파일
#include <string>
#include <mutex>
#include <cstdio>

#ifdef HC_FIXTURE_ANSI
#define SDK(Name) Name
#define TXT(Text) Text
using Letter = char;
#else
#define SDK(Name) Name##W
#define TXT(Text) L##Text
using Letter = wchar_t;
#endif

namespace
{
    struct Defaults
    {
        int size_;
        DWORD low_, high_;
        char ini_[MAX_PATH];
    };
    std::string Ini, FieldValue = "before";
    std::mutex RecordLock;
    std::string mode()
    {
        FILE *File = nullptr;
        if (fopen_s(&File, (Ini + ".mode").c_str(), "rb"))
            return {};
        char Text[64]{};
        fread(Text, 1, sizeof(Text) - 1, File);
        fclose(File);
        return Text;
    }
    BOOL success() { return mode() == "longbool" ? -1 : TRUE; }
    std::string text(const Letter *S)
    {
        if (!S)
            return "-";
#ifdef HC_FIXTURE_ANSI
        return S;
#else
        const int Length = int(wcslen(S));
        const int Bytes = WideCharToMultiByte(CP_UTF8, 0, S, Length, nullptr, 0, nullptr, nullptr);
        std::string Value(Bytes, '\0');
        if (Bytes)
            WideCharToMultiByte(CP_UTF8, 0, S, Length, Value.data(), Bytes, nullptr, nullptr);
        return Value;
#endif
    }
    void record(const char *Fn, std::string Args = {})
    {
        DWORD Error = GetLastError();
        std::lock_guard Guard(RecordLock);
        FILE *F = nullptr;
        if (!Ini.empty() && !fopen_s(&F, (Ini + ".calls").c_str(), "ab"))
        {
            fprintf(F, "%s %lu %s\r\n", Fn, GetCurrentThreadId(), Args.c_str());
            fclose(F);
        }
        SetLastError(Error);
    }
    void fill(Letter *Out, const Letter *Value, int Limit)
    {
        if (mode() == "bad")
            std::fill_n(Out, Limit, Letter('!'));
        else
            std::char_traits<Letter>::copy(Out, Value, std::char_traits<Letter>::length(Value) + 1);
    }
} // namespace
API void __stdcall FsSetDefaultParams(Defaults *P)
{
    Ini = P->ini_;
    record(__FUNCTION__, std::to_string(P->high_) + "." + std::to_string(P->low_));
}
API int __stdcall FsGetBackgroundFlags()
{
    record(__FUNCTION__);
    auto M = mode();
    return M.starts_with("bg") ? atoi(M.c_str() + 2) : 3;
}
API void __stdcall SDK(FsStatusInfo)(Letter *Path, int Phase, int Op)
{
    record(__FUNCTION__, text(Path) + " " + std::to_string(Phase) + " " + std::to_string(Op));
}
API int __stdcall SDK(FsExecuteFile)(HWND, Letter *Path, Letter *Verb)
{
    record(__FUNCTION__, text(Path) + " " + text(Verb));
    if (mode() == "bad")
        return 42;
    if (mode() == "fail")
        return 1;
    if (text(Verb) == "open")
    {
        fill(Path, TXT("\\folder"), MAX_PATH);
        return -2;
    }
    return 0;
}
API BOOL __stdcall SDK(FsDisconnect)(Letter *Path)
{
    record(__FUNCTION__, text(Path));
    return mode() == "bad" ? 5 : mode() == "fail" ? FALSE : success();
}
API void __stdcall FsGetDefRootName(char *Out, int Limit)
{
    record(__FUNCTION__, std::to_string(Limit));
    if (mode() == "bad")
        memset(Out, 'x', Limit);
    else if (mode() != "fail")
        strcpy_s(Out, Limit, "Fixture");
}
API BOOL __stdcall FsLinksToLocalFiles()
{
    record(__FUNCTION__);
    return mode() == "bad" ? 3 : mode() == "fail" ? FALSE : success();
}
API BOOL __stdcall SDK(FsGetLocalName)(Letter *Path, int Limit)
{
    record(__FUNCTION__, text(Path) + " " + std::to_string(Limit));
    fill(Path, TXT("C:\\fixture.txt"), Limit);
    return mode() == "fail" ? FALSE : success();
}
API int __stdcall FsContentGetSupportedField(int Index, char *Name, char *Unit, int Limit)
{
    record(__FUNCTION__, std::to_string(Index) + " " + std::to_string(Limit));
    if (mode() == "fail")
        return -2;
    if (mode() == "mixed" && Index == 0) return 99;
    if (Index > (mode() == "mixed" ? 1 : 0))
        return 0;
    if (mode() == "bad")
        memset(Name, 'x', Limit);
    else
        strcpy_s(Name, Limit, "Title");
    Unit[0] = 0;
    return 8;
}
API int __stdcall FsContentGetSupportedFieldFlags(int Index)
{
    record(__FUNCTION__, std::to_string(Index));
    return mode() == "flags" ? 99 : 1;
}
API int __stdcall FsContentGetDefaultSortOrder(int Index)
{
    record(__FUNCTION__, std::to_string(Index));
    return mode() == "sort" ? -2 : -1;
}
API int __stdcall SDK(FsContentGetValue)(Letter *Path, int Index, int Unit, void *Out, int Limit, int Flags)
{
    record(__FUNCTION__, text(Path) + " " + std::to_string(Index) + " " + std::to_string(Unit) + " " +
                             std::to_string(Limit) + " " + std::to_string(Flags));
    if (mode() == "fail")
        return -2;
    if (mode() == "longbool") { int Flag = -1; memcpy(Out, &Flag, sizeof(Flag)); return 6; }
    if (mode() == "bad")
        memset(Out, 'x', Limit);
    else
        strcpy_s(static_cast<char *>(Out), Limit, FieldValue.c_str());
    return 8;
}
API int __stdcall SDK(FsContentSetValue)(Letter *Path, int Index, int Unit, int Type, void *In, int Flags)
{
    record(__FUNCTION__, text(Path) + " " + std::to_string(Index) + " " + std::to_string(Unit) + " " + std::to_string(Type) +
                             " " + std::to_string(Flags));
    if (!Path)
        return 0;
    if (mode() == "bad")
        return 44;
    if (mode() == "fail")
        return -2;
    if (Type == 8)
        FieldValue = static_cast<const char *>(In);
    return 0;
}
API void __stdcall SDK(FsContentStopGetValue)(Letter *Path)
{
    record(__FUNCTION__, text(Path));
}
API void __stdcall FsContentPluginUnloading()
{
    record(__FUNCTION__);
}
API BOOL __stdcall SDK(FsContentGetDefaultView)(Letter *Body, Letter *Headers, Letter *Widths, Letter *Options, int Limit)
{
    record(__FUNCTION__, std::to_string(Limit));
    fill(Body, TXT("[=<fs>.Title]"), Limit);
    fill(Headers, TXT("Title"), Limit);
    fill(Widths, TXT("120,30,90"), Limit);
    fill(Options, TXT("-1|0"), Limit);
    return mode() == "fail" ? FALSE : success();
}
API int __stdcall SDK(FsExtractCustomIcon)(Letter *Path, int Flags, HICON *Icon)
{
    record(__FUNCTION__, text(Path) + " " + std::to_string(Flags));
    if (mode() == "fail")
        return 0;
    if (mode() == "bad")
        return 99;
    static DWORD Users = 0, Gdi = 0;
    const auto CurrentUser = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    const auto CurrentGdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    if (!Users)
    {
        Users = CurrentUser;
        Gdi = CurrentGdi;
    }
    if (CurrentUser > Users + 4 || CurrentGdi > Gdi + 4)
        return 99;
    auto Shared = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    if (Flags & 1)
    {
        *Icon = CopyIcon(Shared);
        return 2;
    }
    *Icon = Shared;
    return 1;
}
API int __stdcall SDK(FsGetPreviewBitmap)(Letter *Path, int W, int H, HBITMAP *Bitmap)
{
    record(__FUNCTION__, text(Path) + " " + std::to_string(W) + " " + std::to_string(H));
    if (mode() == "fail")
        return 0;
    if (mode() == "bad")
        return 99;
    DWORD Data[4]{0xff00ff00, 0xffff0000, 0xff0000ff, 0xffffffff};
    *Bitmap = CreateBitmap(2, 2, 1, 32, Data);
    return 257;
}
#ifdef HC_FIXTURE_ANSI
API int __stdcall FsRenMovFile(char *From, char *To, BOOL Move, BOOL Replace, void *)
{
    record(__FUNCTION__, text(From) + " " + text(To) + " " + std::to_string(Move) + " " + std::to_string(Replace));
    return mode() == "bad" ? 12 : mode() == "fail" ? 3 : 0;
}
API BOOL __stdcall FsSetAttr(char *Path, int Value)
{
    record(__FUNCTION__, text(Path) + " " + std::to_string(Value));
    return mode() == "bad" ? 42 : mode() == "fail" ? FALSE : success();
}
API BOOL __stdcall FsSetTime(char *Path, FILETIME *, FILETIME *, FILETIME *Value)
{
    record(__FUNCTION__, text(Path) + " " + std::to_string(Value->dwLowDateTime));
    return mode() == "bad" ? 42 : mode() == "fail" ? FALSE : success();
}
#endif
#undef SDK
#undef TXT
