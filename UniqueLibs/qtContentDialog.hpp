#pragma once

/// 고유 라이브러리
#include "qtDialogOutline.hpp"

/// 외부 라이브러리
#include <fmwidgets/ContentDialog.h>

namespace hc::ui {

class ContentDialog : public fm::ui::ContentDialog
{
public:
    explicit ContentDialog(QWidget* Parent = nullptr) : fm::ui::ContentDialog(Parent)
    {
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, qOverload<>(&QWidget::update));
    }
protected:
    void changeEvent(QEvent* Event) override
    {
        fm::ui::ContentDialog::changeEvent(Event);
        if (Event->type() == QEvent::ActivationChange) update();
    }

    void paintEvent(QPaintEvent* Event) override
    {
        fm::ui::ContentDialog::paintEvent(Event);
        // 그림자 안쪽의 카드 선만 덮는다. Watercolor는 사각형 창이다.
        const bool Rounded = !fm::style::themeColorsFor(this).isWatercolor();
        QPainter Painter(this);
        Painter.setRenderHint(QPainter::Antialiasing, Rounded);
        Painter.setPen(QPen(DialogOutlineColor(this), 2));
        const auto Card = QRectF(cardRect()).adjusted(1, 1, -1, -1);
        if (Rounded) Painter.drawRoundedRect(Card, 7.5, 7.5);
        else Painter.drawRect(Card);
    }
};

}
