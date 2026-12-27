#pragma once
#include "contract/videoSession.hpp"
#include <QListWidget>
#include <QPointer>
class QLabel;
namespace hc::video
{
    class VideoChapters final : public QListWidget
    {
        Q_OBJECT
      public:
        explicit VideoChapters(IVideoSession *Session, QWidget *Parent = nullptr);
        void SetNetwork(bool Network);

      protected:
        void resizeEvent(QResizeEvent *) override;
        void showEvent(QShowEvent *) override;
        void scrollContentsBy(int Dx, int Dy) override;

      private:
        void placeHeader();
        void refresh();
        void highlight();
        void requestVisible();
        QPointer<IVideoSession> session_;
        QLabel *count_ = nullptr, *hint_ = nullptr;
        int active_ = -1;
        bool network_ = false;
        QHash<qint64, int> pending_;
    };
} // namespace hc::video
