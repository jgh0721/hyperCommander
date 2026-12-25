#include <windows.h>
#include <cstring>

#define API extern "C" __declspec(dllexport)
#ifndef HC_MINIMAL_WFX
#define HC_FIXTURE_ANSI
#include "tcWfxFixture.inl"
#define NOTE(...) record(__FUNCTION__, __VA_ARGS__)
API void __stdcall FsSetCryptCallback(void *, int Id, int Flags)
{
    NOTE(std::to_string(Id) + " " + std::to_string(Flags));
}
API int __stdcall FsPutFile(char *, char *To, int Flags)
{
    NOTE(text(To) + " " + std::to_string(Flags));
    return 0;
}
API BOOL __stdcall FsMkDir(char *Path)
{
    NOTE(text(Path));
    return success();
}
API BOOL __stdcall FsDeleteFile(char *Path)
{
    NOTE(text(Path));
    return success();
}
API BOOL __stdcall FsRemoveDir(char *Path)
{
    NOTE(text(Path));
    return success();
}
#else
#define NOTE(...)
#endif
namespace
{
    int Number;
    BOOL(__stdcall *Ask)(int, int, char *, char *, char *, int);
    int(__stdcall *Progress)(int, char *, char *, int);
} // namespace
API int __stdcall FsInit(int Id, decltype(Progress) P, void *, decltype(Ask) A)
{
    NOTE(std::to_string(Id));
    Number = Id;
    Progress = P;
    Ask = A;
    return 0;
}
API HANDLE __stdcall FsFindFirst(char *Path, WIN32_FIND_DATAA *Data)
{
    NOTE(text(Path));
    if (!strcmp(Path, "\\ask"))
    {
        char Answer[16]{};
        if (!Ask(Number, 2, nullptr, nullptr, Answer, 16) || strcmp(Answer, "answer"))
        {
            SetLastError(ERROR_ACCESS_DENIED);
            return INVALID_HANDLE_VALUE;
        }
    }
    *Data = {};
    Data->nFileSizeLow = 4;
    strcpy_s(Data->cFileName, "ansi.txt");
    return reinterpret_cast<HANDLE>(1);
}
API BOOL __stdcall FsFindNext(HANDLE, WIN32_FIND_DATAA *)
{
    NOTE("");
    SetLastError(ERROR_NO_MORE_FILES);
    return FALSE;
}
API int __stdcall FsFindClose(HANDLE)
{
    NOTE("");
    return 0;
}
API int __stdcall FsGetFile(char *From, char *To, int Flags, void *)
{
    NOTE(text(From) + " " + std::to_string(Flags));
    if (Progress(Number, From, To, 0))
        return 5;
    auto File = CreateFileA(To, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (File == INVALID_HANDLE_VALUE)
        return 4;
    DWORD Written{};
    const auto Ok = WriteFile(File, "ansi", 4, &Written, nullptr);
    CloseHandle(File);
    return Ok ? 0 : 4;
}
