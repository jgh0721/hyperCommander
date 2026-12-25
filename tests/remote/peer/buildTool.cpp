#include <Windows.h>
#include <cstdio>
#include <string>

// Stands in for the Python of the reStructuredText environment (hc.remote.15b). It never reads a project.

namespace
{
std::string utf8(const std::wstring& Text)
{
    std::string Out(WideCharToMultiByte(CP_UTF8, 0, Text.data(), int(Text.size()), nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, Text.data(), int(Text.size()), Out.data(), int(Out.size()), nullptr, nullptr);
    return Out;
}

void say(HANDLE Channel, const std::string& Text)
{
    DWORD Count = 0;
    WriteFile(Channel, Text.data(), DWORD(Text.size()), &Count, nullptr);
}
}

int wmain(int Count, wchar_t** Values)
{
    const auto Out = GetStdHandle(STD_OUTPUT_HANDLE), Error = GetStdHandle(STD_ERROR_HANDLE);
    if (Count < 7) {
        Sleep(60000);
        return 0;
    }
    std::string Line = "args";
    for (int I = 1; I < Count; ++I) Line += "|" + utf8(Values[I]);
    wchar_t Folder[1024];
    GetCurrentDirectoryW(1024, Folder);
    say(Out, Line + "\nfolder|" + utf8(Folder) + "\n");
    char Key;
    DWORD Read = 0;
    say(Out, ReadFile(GetStdHandle(STD_INPUT_HANDLE), &Key, 1, &Read, nullptr) && Read ? "input\n" : "input closed\n");
    wchar_t Direct[8]{};
    GetEnvironmentVariableW(L"PYTHONUNBUFFERED", Direct, 8);
    say(Out, "unbuffered|" + utf8(Direct) + "\n");
    const std::wstring Builder = Values[6];
    if (Builder == L"man") {
        say(Error, "error on the other channel\n");
        return 3;
    }
    if (Builder == L"epub")
        for (int I = 1; I <= 60; ++I) {
            say(Out, "line-" + std::to_string(I) + ".\n");
            Sleep(50);
        }
    if (Builder == L"singlehtml") {
        STARTUPINFOW Start{sizeof Start};
        PROCESS_INFORMATION Child{};
        std::wstring Command = L"\"" + std::wstring(Values[0]) + L"\"";
        if (CreateProcessW(Values[0], Command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &Start, &Child)) say(Out, "child started\n");
        Sleep(60000);
    }
    return 0;
}
