#pragma once

/// 모듈
#include "gitUi.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

namespace hc::git::ui::setup
{
    QString WrapPath( QString Text );
    QString TrustSubtitle( const Candidate& Info );
    void ShowTrustFailure( QWidget* Parent, bool Removing = false );
    // 기본 단추와 머리 그림은 질문 종류에 맞춘다. 신뢰와 삭제는 취소가 기본이다.
    enum class Prompt { Trust, Lfs, Remove };
    bool Ask( QWidget* Parent, const QString& Title, const QString& Subtitle, const QString& Message,
              const QString& Reject, const QString& Accept, Prompt Kind, const QString& Details = {} );
}
