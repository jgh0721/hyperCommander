#pragma once

/// 모듈
#include "setupPage.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

namespace hc::git::ui::setup
{
    struct ProgramState
    {
        ProgramLookup   lookup_;
        RuntimeFiles    local_;
    };

    using Lookup = std::function<ProgramState( const QJsonObject&, const OperationContext& )>;
    SettingsPage* CreateSettings( QWidget* Parent, Lookup Find );
}
