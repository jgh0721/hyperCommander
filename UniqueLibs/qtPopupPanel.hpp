#pragma once

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>

/// 플랫폼/프레임워크 헤더파일들( Windows, Boost, Qt, ... )
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWidget>

namespace hc::ui
{
    inline constexpr QMargins ShadowMargins( 8, 4, 8, 12 );

    inline void PaintPopupPanel( QWidget* Widget, QPaintEvent* Event )
    {
        using T = fm::style::Token;
        constexpr int PanelRadius = 8;
        const auto&  Colors = fm::style::themeColorsFor( Widget );
        QPainter     Painter( Widget );
        Painter.setRenderHint( QPainter::Antialiasing );
        const QRectF Card = QRectF( Widget->rect().marginsRemoved( ShadowMargins ) ).adjusted( 0.5, 0.5, -0.5, -0.5 );
        QPainterPath Shape;
        Shape.addRoundedRect( Card, PanelRadius, PanelRadius );
        // fm::ui::Menu 와 같은 아래로 치우친 부드러운 그림자. 카드 안쪽만 다시 칠할 때(마우스 올림)는 건너뛴다.
        if( !Card.adjusted( PanelRadius, PanelRadius, -PanelRadius, -PanelRadius ).contains( QRectF( Event->rect() ) ) )
        {
            QColor             Shadow = Colors[ T::Shadow ];
            const qreal        Base   = Shadow.alphaF();
            const QPainterPath Lifted = Shape.translated( 0, 3 );
            Painter.setPen( Qt::NoPen );
            for( int I = 8; I >= 1; --I )
            {
                QPainterPathStroker Stroker;
                Stroker.setWidth( I * 2.0 );
                Stroker.setJoinStyle( Qt::RoundJoin );
                Shadow.setAlphaF( Base * 0.10 * ( 9 - I ) / 8.0 );
                Painter.setBrush( Shadow );
                Painter.drawPath( Stroker.createStroke( Lifted ).united( Lifted ) );
            }
        }
        Painter.setBrush( Colors[ T::Surface ] );
        Painter.setPen( QPen( Colors[ T::Line ], 1 ) );
        Painter.drawPath( Shape );
    }
}
