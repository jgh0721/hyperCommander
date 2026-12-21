#pragma once

/// 모듈
#include "searchStyle.hpp"

/// 외부 라이브러리
#include <fmwidgets/DialogHeader.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>

namespace hc::search
{
    inline void SaveHeader(QDialog* Dialog,int Width,fm::ui::glyph::Glyph Icon,QString Subtitle)
    {
        Dialog->setAttribute(Qt::WA_TranslucentBackground);
        auto* Header = new fm::ui::DialogHeader(Dialog);
        Header->setObjectName("saveHeader");
        Header->setGlyph(Icon);
        Header->setTitle(Dialog->windowTitle());
        Header->setSubtitle(Subtitle);
        Header->setToolTip(Subtitle);
        Header->setGeometry(17,17,Width-68,48);
        auto* Close = new BarButton(Dialog,"dismiss",{},32,32,BarButton::Flat);
        Close->glyph_ = G::Close;
        Close->setAccessibleName(QObject::tr("닫기"));
        Close->move(Width-41,9);
        QObject::connect(Close,&QToolButton::clicked,Dialog,&QDialog::reject);
    }

    inline void PaintSaveFrame(QPainter& P,const QWidget* Dialog,const Colors& C)
    {
        const int W = Dialog->width()-2, Y = Dialog->height()-65;
        frame(P,Dialog->rect(),C[T::Win],C[T::Line],8);
        frame(P,QRect(1,1,W,80),C[T::Surface],Qt::transparent,7);
        P.fillRect(1,73,W,8,C[T::Surface]);
        P.fillRect(1,Y,W,64,C[T::Foot]);
        P.fillRect(1,Y,W,1,C[T::Line]);
    }
}
