#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QColor>
#include <QString>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

/// 차이 보기의 구문 색. HyperCompare와 같은 언어 판별 · 낱말표 · Lexilla를 쓰고 편집기 위젯은 쓰지 않는다.
namespace hc::git::ui
{
    enum class SyntaxRole : char { None, Comment, Keyword, Type, String, Number, Preprocessor, Definition, Inactive, Function };
    /// 바이트마다 역할 하나. 모르는 언어면 빈 값. 작업 스레드에서 부른다.
    [[nodiscard]] std::string StyleText( const QString& Path, std::string_view Text, const std::vector<std::size_t>& Starts, std::stop_token Stop );
    /// 색이 없는 역할은 유효하지 않은 값.
    [[nodiscard]] QColor SyntaxColor( SyntaxRole Role, bool Dark );
}
