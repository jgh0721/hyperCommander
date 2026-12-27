#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/operations/remotePath.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>

namespace hc::git
{
    // 화면의 이름(이름 변경 화살표나 이스케이프 포함)은 대상 경로로 쓰지 않는다.
    inline bool WindowsPath(const QByteArray& Path)
    {
        for (const auto& Name : Path.split('/')) {
            if (!Name.isValidUtf8() || !operations::WindowsLeaf(Name.toStdString()) ||
                Name.compare(".git", Qt::CaseInsensitive) == 0 || Name.compare("git~1", Qt::CaseInsensitive) == 0) return false;
        }
        return true;
    }
}
