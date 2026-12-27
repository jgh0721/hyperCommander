#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Label.h>
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QEvent>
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

    // 역할에 없는 크기로 쓰는 이름표. Label 은 색이나 부모가 바뀔 때마다 역할의 글꼴로 되돌리므로 그 뒤에 다시 건다.
    class ScreenLabel final : public fm::ui::Label
    {
    public:
        using fm::ui::Label::Label;
        // 0 이면 역할의 글꼴을 따른다.
        void SetScreenFont(qreal Px, QFont::Weight Weight = QFont::Normal)
        {
            px_ = Px; weight_ = Weight;
            applyFont();
        }
    protected:
        void changeEvent(QEvent* Event) override
        {
            fm::ui::Label::changeEvent(Event);
            if (Event->type() != QEvent::FontChange) applyFont();
        }
    private:
        void applyFont()
        {
            if (px_ <= 0) return;
            const auto Font = fm::style::pixelFont(QApplication::font(), px_, weight_);
            if (font() != Font) setFont(Font);
        }
        qreal px_ = 0;
        QFont::Weight weight_ = QFont::Normal;
    };
}
