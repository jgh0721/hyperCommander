#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/git/core/gitTypes.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

/// git 오류를 화면 문구로 바꾸는 한 곳. 제목은 무엇이 안 되는지, 설명은 이유와 다음에 할 일을 적는다.
namespace hc::git::ui
{
    struct ErrorText { QString title_, detail_; };
    [[nodiscard]] ErrorText Describe( const storage::Error& Failure );
}
