#pragma once
#include "videoPlayerWidget.hpp"
namespace hc::video
{
    class PipWindow final : public VideoPlayerWidget
    {
        Q_OBJECT
      public:
        PipWindow(IVideoSession *Session, bool OwnerAlive, QString Title = {}, QJsonObject Settings = {});
        ~PipWindow() override;
        void SetOwnerAlive(bool Alive);
        void SetTitle(QString Title);
        void RestoreGeometry(QRect Geometry, QString ScreenName);
        void SetSettings(const QJsonObject &Settings) override;
        QMenu *CreatePipMenu();
        static QRect CornerRect(QRect Area, QSize Size, int Corner);

      signals:
        void GeometrySettled(QRect Geometry, QString ScreenName);

      protected:
        bool event(QEvent *) override;
        bool eventFilter(QObject *, QEvent *) override;
        void moveEvent(QMoveEvent *) override;
        void resizeEvent(QResizeEvent *) override;
        void hideEvent(QHideEvent *) override;

      private:
        void syncOverlayStack();
        void updateOutline();
        void updateRegion();
        bool regionFallback_ = false;
        void keepVisible();
        void watchScreen(QScreen *);
        void showGuides(QScreen *);
        void hideGuides();
        void endMove();
        bool raisedForDrag_ = false, transferringGrab_ = false;
        QSize scaled(int Width, QRect Area) const;
        Qt::Edges edges(QPoint Point) const;
        double aspect() const;
        bool snap_ = true, dragging_ = false, pressed_ = false;
        Qt::Edges edges_;
        QPoint origin_;
        QRect start_, snapTarget_;
        QList<QWidget *> guides_;
        QTimer settled_;
    };
} // namespace hc::video
