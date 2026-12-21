#pragma once

/// 모듈
#include "searchStyle.hpp"

/// 고유 라이브러리
#include "UniqueLibs/qtDialogOutline.hpp"

/// 외부 라이브러리
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/DialogHeader.h>

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDialog>
#include <QEvent>
#include <QPainterPath>

namespace hc::search
{
    namespace detail
    {
        /// 둥근 틀의 테두리 색은 창의 활성 상태를 따른다. 활성 전환과 테마 변경 때 다시 그린다.
        class FrameActivation final : public QObject
        {
        public:
            explicit FrameActivation(QDialog* Dialog) : QObject(Dialog), dialog_(Dialog)
            {
                Dialog->installEventFilter(this);
                connect(&fm::style::ThemeManager::instance(),&fm::style::ThemeManager::changed,this,[this] { dialog_->update(); });
            }
        protected:
            bool eventFilter(QObject* Object,QEvent* Event) override
            {
                if (Event->type() == QEvent::ActivationChange) dialog_->update();
                return QObject::eventFilter(Object,Event);
            }
        private:
            QDialog* dialog_;
        };
    }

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
        new detail::FrameActivation(Dialog);
    }

    inline void PaintSaveFrame(QPainter& P,const QDialog* Dialog,const Colors& C)
    {
        const int W = Dialog->width()-2, Y = Dialog->height()-65;
        P.save();
        // 바닥 띠는 사각형으로 칠하므로 둥근 틀 안으로 잘라 모서리 밖으로 번지지 않게 한다.
        QPainterPath Shape;
        Shape.addRoundedRect(QRectF(Dialog->rect()),8,8);
        P.setClipPath(Shape);
        frame(P,Dialog->rect(),C[T::Win],Qt::transparent,8);
        frame(P,QRect(1,1,W,80),C[T::Surface],Qt::transparent,7);
        P.fillRect(1,73,W,8,C[T::Surface]);
        P.fillRect(1,Y,W,64,C[T::Foot]);
        P.fillRect(1,Y,W,1,C[T::Line]);
        P.restore();
        // HC 대화상자와 같은 활성 상태 테두리(2px, 활성 Focus · 비활성 Fg2)를 둥근 틀을 따라 맨 위에 그린다.
        P.save();
        P.setRenderHint(QPainter::Antialiasing);
        P.setPen(QPen(hc::ui::DialogOutlineColor(Dialog),2));
        P.setBrush(Qt::NoBrush);
        P.drawRoundedRect(QRectF(Dialog->rect()).adjusted(1,1,-1,-1),7,7);
        P.restore();
    }
}
