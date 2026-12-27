#pragma once
#include "contract/compositionTarget.hpp"
#include "contract/videoSession.hpp"
#include <QWidget>
#include <QPointer>
namespace hc::video
{
    class VideoSurface final : public QWidget
    {
        Q_OBJECT
      public:
        explicit VideoSurface(IVideoSession *Session, QWidget *Parent);
        ~VideoSurface() override;
        void SetActive(bool Active);
        void Refresh();
      signals:
        void AttachFailed();

      protected:
        bool event(QEvent *Event) override;
        void paintEvent(QPaintEvent *) override;

      private:
        QPointer<IVideoSession> session_;
        CompositionTarget target_;
        Surface attached_;
        WId window_ = 0;
        QSize size_{0, 0};
        qreal dpr_ = 1;
        bool active_ = true;
    };
} // namespace hc::video
