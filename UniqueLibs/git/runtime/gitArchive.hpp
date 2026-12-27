#pragma once

/// 모듈
#include "gitRuntime.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <atomic>

namespace hc::git::runtime
{
    // 호출자가 비어 있는 새 폴더를 만들고 실패하면 통째로 버린다.
    RuntimeError Extract( const QByteArray& Archive, const QString& Folder, int ExpectedFiles, const std::atomic_bool& Cancel );
}
