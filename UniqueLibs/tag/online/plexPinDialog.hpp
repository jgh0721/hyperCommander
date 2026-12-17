#pragma once
#include "lookupClient.hpp"
#include <QDialog>
#include <QDeadlineTimer>

class QLabel;
class QProgressBar;
class QAbstractButton;

namespace hc::tag::online
{
    class PlexPinDialog final : public QDialog
    {
        Q_OBJECT
    public:
        explicit PlexPinDialog(LookupClient* Client,QWidget* Parent,int TimeoutMs=120000);
    private:
        void start();
        void poll();
        void verify(const QByteArray& Token);
        void failed(const QString& Reason);
        bool expired();
        bool error(const Reply& Result);
        void stop();
        LookupClient* client_;
        QTimer countdown_;
        QDeadlineTimer deadline_;
        int timeoutMs_;
        qint64 pin_=0;
        QWidget *waiting_,*success_,*failure_;
        QLabel *code_,*time_,*account_,*reason_,*message_;
        QAbstractButton *retry_,*close_;
        QProgressBar* bar_;
    };
}
