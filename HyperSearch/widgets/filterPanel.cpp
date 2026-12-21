#include "stdafx.h"
#include "filterPanel.hpp"

/// 모듈
#include "searchStyle.hpp"

namespace hc::search
{
    FilterPanel::FilterPanel(QWidget* Parent) : QScrollArea(Parent)
    {
        setObjectName("filterPanel");
        setFrameShape(QFrame::NoFrame);
        setWidgetResizable(true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        list_ = new FacetList(this);
        auto Palette = palette();
        Palette.setColor(QPalette::Window,themeColorsFor(this)[T::Surface]);
        list_->setPalette(Palette);
        setWidget(list_);
    }
}
