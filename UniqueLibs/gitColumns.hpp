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

namespace hc::git
{
    inline const QString ColumnPrefix = QStringLiteral("dopusvfs.537fd6656e8c41e9bdafac9d76b7cd63.");
    inline const QString DifferenceColumn = ColumnPrefix + '1';
    inline const QString DateColumn = ColumnPrefix + '2';
    inline const QString OldSizeColumn = ColumnPrefix + '3';
    inline const QString NewSizeColumn = ColumnPrefix + '4';
}
