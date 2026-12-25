#pragma once

/// 공통 라이브러리
#include "commonLibs/remote/path/location.hpp"

namespace hc::document
{
    // Only canonical server locations can cross application and session boundaries.
    inline bool RemotePath(const QString &Path)
    {
        if (!Path.startsWith("sftp://") && !Path.startsWith("hc://")) return false;
        auto Location = remote::Parse(Path);
        return Location && Location->nesting_.empty() && remote::Uri(*Location) == Path;
    }

    // 프로그램에 넘기는 원격 폴더는 끝에 '/' 를 붙여 파일과 구분한다. 정규 위치에는 맨 위 말고는 그 글자가 없다.
    inline QString RemoteFolder(const QString &Argument)
    {
        if (!Argument.endsWith('/')) return {};
        return RemotePath(Argument) ? Argument : RemotePath(Argument.chopped(1)) ? Argument.chopped(1) : QString();
    }
    inline QString RemoteFolderArgument(const QString &Path)
    {
        return RemotePath(Path) && !Path.endsWith('/') ? Path + '/' : Path;
    }
}
