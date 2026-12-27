#pragma once
#include "contract/videoSession.hpp"
#include <QPointer>
#include <QSlider>
#include <QTimer>
namespace hc::video
{
    class VideoTimeline final : public QSlider
    {
        Q_OBJECT
      public:
        VideoTimeline(IVideoSession *Session, bool Overlay, bool Pip, QWidget *Parent);
        void SetNetwork(bool Network) { network_ = Network; }
        void Refresh(qint64 Position);

      protected:
        void paintEvent(QPaintEvent *) override;
        void mousePressEvent(QMouseEvent *) override;
        void mouseMoveEvent(QMouseEvent *) override;
        void mouseReleaseEvent(QMouseEvent *) override;
        void leaveEvent(QEvent *) override;
        void hideEvent(QHideEvent *) override;
        void wheelEvent(QWheelEvent *E) override;

      private:
        void preview(int X);
        void clearPreview();
        qint64 at(int X) const;
        QPointer<IVideoSession> session_;
        bool overlay_, pip_, network_ = false;
        qint64 token_ = 0, hover_ = -1;
        QTimer debounce_;
        class Bubble;
        Bubble *bubble_;
    };
    class VideoVolume final : public QSlider
    {
      public:
        explicit VideoVolume(bool Overlay, QWidget *Parent);

      protected:
        void paintEvent(QPaintEvent *) override;
        void mousePressEvent(QMouseEvent *) override;
        void mouseMoveEvent(QMouseEvent *) override;
        void mouseReleaseEvent(QMouseEvent *) override;

      private:
        bool overlay_;
    };
} // namespace hc::video
