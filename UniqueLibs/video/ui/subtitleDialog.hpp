#pragma once
#include "contract/videoSession.hpp"
#include <QDialog>
#include <QPointer>
namespace hc::video
{
    class SubtitleDialog final : public QDialog
    {
        Q_OBJECT
      public:
        SubtitleDialog(const QJsonObject &Current, IVideoSession *Session, QWidget *Parent);
        // 미리 보기에는 전체 설정을 쓰고 저장할 때는 열린 동안 바뀐 키만 전달한다.
        QJsonObject Values() const { return Changes(initial_, values_); }
        static QJsonObject Changes(const QJsonObject &Initial, const QJsonObject &Current);
        static QJsonObject Merged(QJsonObject Base, const QJsonObject &Changes);

      private:
        void apply();
        void changeEvent(QEvent *Event) override;
        void updateCloseIcon();
        const QJsonObject initial_;
        QJsonObject values_;
        QPointer<IVideoSession> session_;
        QWidget *preview_;
    };
} // namespace hc::video
