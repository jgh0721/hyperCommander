#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일
#include "UniqueLibs/errorPresentation.hpp"

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Button.h>
#include <fmwidgets/ErrorPanel.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

namespace hc::ui
{
    /// 오류 화면(errorPresentation.hpp 의 ErrorScreen) 다섯 칸을 공용 오류 패널(fm::ui::ErrorPanel)에 옮긴다.
    /// 패널 이동 · 파일 작업 · 편집기/뷰어 · HyperCompare 가 같은 문장 표와 같은 그림 규칙을 쓰게 하는 한 곳.
    inline fm::ui::ErrorPanel::Icon ErrorPanelIcon(ErrorScreenIcon Icon)
    {
        switch (Icon) {
        case ErrorScreenIcon::MissingFolder: return fm::ui::ErrorPanel::MissingFolder;
        case ErrorScreenIcon::MissingFile: return fm::ui::ErrorPanel::MissingFile;
        case ErrorScreenIcon::Locked: return fm::ui::ErrorPanel::Locked;
        case ErrorScreenIcon::Reconnect: return fm::ui::ErrorPanel::Reconnect;
        case ErrorScreenIcon::BrokenFile: return fm::ui::ErrorPanel::BrokenFile;
        case ErrorScreenIcon::Severity: break;
        }
        return fm::ui::ErrorPanel::SeverityIcon;
    }

    inline void ApplyErrorScreen(fm::ui::ErrorPanel* Panel, const ErrorScreen& Screen)
    {
        if (!Panel) return;
        // 취소는 오류가 아니라 안내(파랑), 나머지는 오류(빨강).
        Panel->setSeverity(Screen.kind_ == ErrorKind::Cancelled ? fm::ui::ErrorPanel::Info : fm::ui::ErrorPanel::Error);
        Panel->setIcon(ErrorPanelIcon(Screen.icon_));
        Panel->setTitle(Screen.title_);
        Panel->setDescription(Screen.description_);
        Panel->setHint(Screen.hint_);
        Panel->setImpact(Screen.impact_);
        Panel->setDetails(Screen.summary_, Screen.details_);
    }
}
