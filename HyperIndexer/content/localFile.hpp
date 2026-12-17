#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QtCore/qt_windows.h>

namespace hc::index::content
{
    constexpr bool IsLocalFile(DWORD Attributes)
    {
        constexpr DWORD Skip = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE |
            FILE_ATTRIBUTE_RECALL_ON_OPEN | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS;
        return !(Attributes & Skip);
    }

    // 열거 후 온라인 전용으로 바뀔 수 있어 열기 전과 실제 읽을 핸들에서 모두 확인한다.
    inline HANDLE OpenLocalFile(const QString& Path, DWORD Flags, bool* Denied = nullptr)
    {
        auto Native = QDir::toNativeSeparators(Path);
        if (Native.size() > 2 && Native[1] == ':' && Native[2] == '\\') Native.prepend("\\\\?\\");
        else if (Native.startsWith("\\\\") && !Native.startsWith("\\\\?\\") && !Native.startsWith("\\\\.\\"))
            Native = "\\\\?\\UNC\\" + Native.mid(2);
        const auto Name = reinterpret_cast<LPCWSTR>(Native.utf16());
        const auto Attributes = GetFileAttributesW(Name);
        if (Attributes == INVALID_FILE_ATTRIBUTES) return INVALID_HANDLE_VALUE;
        if (!IsLocalFile(Attributes)) {
            if (Denied) *Denied = true;
            return INVALID_HANDLE_VALUE;
        }
        const auto File = CreateFileW(Name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, Flags | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OPEN_NO_RECALL, nullptr);
        if (File == INVALID_HANDLE_VALUE) return File;
        FILE_BASIC_INFO Info{};
        if (GetFileType(File) == FILE_TYPE_DISK && GetFileInformationByHandleEx(File, FileBasicInfo, &Info, sizeof(Info))) {
            if (IsLocalFile(Info.FileAttributes)) return File;
            if (Denied) *Denied = true;
        }
        CloseHandle(File);
        return INVALID_HANDLE_VALUE;
    }
}