#pragma once

/// UIs
#include "workspaceMarks.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QIconEngine>
#include <QPainter>
#include <QPointer>

namespace hc::ui::workspace::detail {
// menuIcon의 solo는 양방향 화살표다. 여기서는 시안처럼 어느 쪽이 남는지 면으로 보인다.
enum class PanelGlyph { Pin, Solo, Send };

inline void PaintPanelGlyph(QPainter* Painter, PanelGlyph Which, const QRectF& Area, const QColor& Color)
{
    Painter->save();
    Painter->setRenderHint(QPainter::Antialiasing);
    Painter->translate(Area.topLeft());
    Painter->scale(Area.width() / 16, Area.height() / 16);
    Painter->setPen(QPen(Color, 1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    Painter->setBrush(Qt::NoBrush);
    switch (Which) {
    case PanelGlyph::Pin:
        Painter->drawPolygon(QPolygonF{{5.5, 2.5}, {10.5, 2.5}, {10.5, 7}, {12.5, 9.5}, {3.5, 9.5}, {5.5, 7}});
        Painter->drawLine(QPointF(8, 9.5), QPointF(8, 13.5));
        break;
    case PanelGlyph::Solo:
        Painter->drawRoundedRect(QRectF(9.5, 2.5, 5, 11), 1, 1);
        Painter->setBrush(Color);
        Painter->drawRoundedRect(QRectF(1.5, 2.5, 5, 11), 1, 1);
        break;
    case PanelGlyph::Send:
        Painter->drawPolyline(QPolygonF{{6.5, 3.5}, {2.5, 3.5}, {2.5, 12.5}, {6.5, 12.5}});
        Painter->drawLine(QPointF(6, 8), QPointF(14, 8));
        Painter->drawPolyline(QPolygonF{{11, 5}, {14, 8}, {11, 11}});
        break;
    }
    Painter->restore();
}

class PanelGlyphEngine final : public QIconEngine {
public:
    PanelGlyphEngine(PanelGlyph Which, const QWidget* On) : which_(Which), on_(On) {}
    QIconEngine* clone() const override { return new PanelGlyphEngine(*this); }
    bool isNull() override { return false; }
    void paint(QPainter* Painter, const QRect& Area, QIcon::Mode Mode, QIcon::State) override
    {
        PaintPanelGlyph(Painter, which_, Area, InkColor(Mode == QIcon::Disabled ? Ink::Faint : Ink::Text, on_));
    }
    QPixmap pixmap(const QSize& Size, QIcon::Mode Mode, QIcon::State State) override { return scaledPixmap(Size, Mode, State, 1); }
    QPixmap scaledPixmap(const QSize& Size, QIcon::Mode Mode, QIcon::State State, qreal Scale) override
    {
        QPixmap Pic((QSizeF(Size) * Scale).toSize());
        Pic.fill(Qt::transparent);
        Pic.setDevicePixelRatio(Scale);
        QPainter Painter(&Pic);
        paint(&Painter, QRect(QPoint(), Size), Mode, State);
        return Pic;
    }
private:
    PanelGlyph which_;
    QPointer<const QWidget> on_;
};

inline QIcon PanelIcon(PanelGlyph Which, const QWidget* On) { return QIcon(new PanelGlyphEngine(Which, On)); }
}
