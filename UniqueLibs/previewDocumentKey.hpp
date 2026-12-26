#pragma once
/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QString>

namespace hc::ui {

// 미리 보기의 문서 안에 키 입력이 있을 때 기능 키 막대에 보일 문서의 키 하나.
struct DocumentKey
{
    QString id_, label_, key_;
    bool operator==( const DocumentKey& ) const = default;
};

}
