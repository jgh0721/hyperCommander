#pragma once

#include <QLabel>
#include <QJsonArray>
#include <QMouseEvent>
#include <QPainter>
#include <functional>

namespace hc::inspector
{
    // Coordinates are in the captured window's logical pixels. The displayed
    // pixmap may have been downsampled by both the probe and the zoom control.
    class Preview final : public QLabel
    {
    public:
        Preview()
        {
            setMouseTracking(true);
            setAlignment(Qt::AlignCenter);
            setTextFormat(Qt::PlainText);
        }

        void SetFrame(const QPixmap& Image, QSize Source, const QJsonArray& Regions)
        {
            source_=Source;
            regions_=Regions;
            setPixmap(Image);
            resize(Image.size());
            locate(mapFromGlobal(QCursor::pos()));
        }

        void Reset()
        {
            regions_={};
            clear();
            locate({});
        }

        std::function<void(QPoint)> measure_;
        QPoint SourcePoint() const {return point_;}
        qint64 Hovered() const { return hovered_; }
        std::function<void(qint64)> hover_,select_;

    protected:
        void mouseMoveEvent(QMouseEvent* Event) override { locate(Event->position()); }
        void mousePressEvent(QMouseEvent* Event) override
        {
            locate(Event->position());
            if (Event->button()==Qt::LeftButton && hovered_ && select_) select_(hovered_);
        }
        void leaveEvent(QEvent*) override { locate({-1,-1}); }
        void paintEvent(QPaintEvent* Event) override
        {
            QLabel::paintEvent(Event);
            if (!hovered_) return;
            QPainter P(this);
            auto Accent=palette().highlight().color();
            P.setPen(QPen(Accent,2));
            Accent.setAlpha(32);
            P.setBrush(Accent);
            P.drawRect(outline_.adjusted(1,1,-1,-1));
        }

    private:
        QPoint point_;
        QSize source_;
        QJsonArray regions_;
        QRectF outline_;
        qint64 hovered_=0;

        void locate(QPointF Position)
        {
            qint64 Next=0;
            QRectF Bounds;
            if (!source_.isEmpty() && !size().isEmpty() && rect().contains(Position.toPoint())) {
                const double X=double(width())/source_.width(), Y=double(height())/source_.height();
                point_=QPoint(int(Position.x()/X),int(Position.y()/Y));
                if (measure_) measure_(point_);
                // Children are serialized in paint order, so the last hit wins.
                for (auto I=regions_.size();I>0;--I) {
                    const auto R=regions_.at(I-1).toArray();
                    if (R.size()!=5) continue;
                    const QRectF Box(R[1].toInt()*X,R[2].toInt()*Y,R[3].toInt()*X,R[4].toInt()*Y);
                    if (Position.x()<Box.left() || Position.x()>=Box.right() ||
                        Position.y()<Box.top() || Position.y()>=Box.bottom()) continue;
                    Next=R[0].toInteger();
                    Bounds=Box;
                    break;
                }
            }
            if (Next==hovered_ && Bounds==outline_) return;
            outline_=Bounds;
            const bool Changed=Next!=hovered_;
            hovered_=Next;
            update();
            if (Changed && hover_) hover_(Next);
        }
    };
}
