#pragma once

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>

namespace hc::document::book
{
    // books.css의 전용 토큰은 공용 팔레트에 없다.
    inline QColor Stage(const QWidget* Widget)
    {
        return fm::style::themeColorsFor(Widget).isDark() ? QColor(0x14, 0x14, 0x12) : QColor(0xde, 0xdd, 0xd3);
    }
    inline QColor Gold(const QWidget* Widget)
    {
        return fm::style::themeColorsFor(Widget).isDark() ? QColor(0xe8, 0xb4, 0x5a) : QColor(0x9a, 0x65, 0);
    }
}
