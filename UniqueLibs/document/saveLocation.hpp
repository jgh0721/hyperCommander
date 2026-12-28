#pragma once

/// 공통 라이브러리
#include "commonLibs/operations/remotePath.hpp"

/// 외부 라이브러리
#include "core/AppSettings.h"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace hc::document
{
    // 마지막으로 저장한 폴더. 없거나 사라졌으면 문서 폴더.
    inline QString LastSaveFolder()
    {
        const auto Folder = AppSettings().value("common/lastSaveFolder").toString();
        if (!Folder.isEmpty() && QFileInfo(Folder).isAbsolute() && QFileInfo(Folder).isDir()) return Folder;
        return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    }
    inline void RememberSaveFolder(const QString& File)
    {
        AppSettings Settings;
        Settings.setValue("common/lastSaveFolder", QFileInfo(File).absolutePath());
        Settings.sync();
    }
    // 임시 폴더에 꺼내 연 사본과 서버의 문서가 저장 창을 시작할 위치. 사본의 경로에는 원래 폴더도 이름도 없다.
    // Git이나 서버의 이름에는 이 PC에서 쓸 수 없는 글자가 있을 수 있다.
    inline QString CopySavePath(const QString& Name)
    {
        return QDir(LastSaveFolder()).filePath(QString::fromStdString(operations::WindowsName(Name.toStdString())));
    }
}
