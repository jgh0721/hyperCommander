#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QImageReader>
#include <QStringList>
#include <Windows.h>

namespace hc::document
{
    inline DWORD PreloadBundledImageCodecs()
    {
        // Keep dependent DLL resolution within the installed image codec directory.
        static const DWORD Error = [] {
            DWORD LastError = ERROR_SUCCESS;
            const auto Root = QCoreApplication::applicationDirPath() + "/Libs/imageformats/";
            for (const auto* Name : {"libde265.dll", "dav1d.dll", "heif.dll", "avif.dll"})
            {
                const auto Path = (Root + QLatin1String(Name)).toStdWString();
                if (!LoadLibraryExW(Path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS))
                    LastError = GetLastError();
            }
            return LastError;
        }();
        return Error;
    }

    inline QStringList SupportedImageExtensions()
    {
        QStringList Result;
        for (const auto& Format : QImageReader::supportedImageFormats())
        {
            const auto Name = QString::fromLatin1(Format).toLower();
            if (Name != "pdf") Result << Name;
        }
        if (Result.contains("jpeg") || Result.contains("jpg"))
            Result << "jpg" << "jpeg" << "jpe";
        if (Result.contains("tiff") || Result.contains("tif"))
            Result << "tif" << "tiff";
        Result.removeDuplicates();
        Result.sort();
        return Result;
    }
}
