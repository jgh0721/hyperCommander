#pragma once

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>

/// 플랫폼/프레임워크 헤더파일
#include <QApplication>
#include <QWidget>
#include <optional>

namespace hc::theme
{
    // 편집 중인 저장소를 다시 읽으면 새 창에 미적용 초안이 노출된다. 적용된 값만 GUI 스레드에 둔다.
    inline bool screenCode = false;
    inline std::optional<QFont> systemGridFont;
    // 코드 · 경로 입력을 직접 지정했을 때의 글꼴. 비어 있으면 고정폭 또는 화면 글꼴을 따른다.
    inline std::optional<QFont> customCodeFont;

    inline QFont CodeFont()
    {
        if (customCodeFont) return *customCodeFont;
        return screenCode ? QApplication::font() : fm::style::monoFontDelta();
    }
    inline void BindAreaFont(QWidget* Widget, bool Grid)
    {
        const auto Apply = [Widget, Grid] {
            Widget->setFont(Grid ? systemGridFont.value_or(QApplication::font()) : CodeFont());
        };
        Apply();
        QObject::connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, Widget, Apply);
    }
    inline void BindCodeFont(QWidget* Widget) { BindAreaFont(Widget, false); }
    inline void BindSystemGridFont(QWidget* Widget) { BindAreaFont(Widget, true); }
}
