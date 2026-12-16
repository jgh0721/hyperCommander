#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QWidget>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::tag
{
    // 이미 열려 있는 폼의 글꼴도 매번 화면 기준값에서 계산한다. 혼합 값의 기울임은 유지한다.
    inline void BindScreenFont(QWidget* Widget, qreal Px, QFont::Weight Weight = QFont::Normal, int Height = 0)
    {
        const auto Apply = [Widget, Px, Weight, Height] {
            auto Font = fm::style::pixelFont(QApplication::font(), Px, Weight);
            Font.setItalic(Widget->font().italic());
            Widget->setFont(Font);
            if (Height) Widget->setFixedHeight(qMax(Height, Widget->fontMetrics().height() + 9));
        };
        Apply();
        QObject::connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, Widget, Apply);
    }
}
