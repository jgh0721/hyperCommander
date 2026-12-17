#pragma once
#include "servicePolicy.hpp"
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QQueue>
#include <QTimer>
#include <QSet>
#include <memory>
#include <functional>

namespace hc::tag::online
{
    struct Query {
        Service service_;
        QString path_;
        QString lang_="ko-KR";
        int days_=30;
        QByteArray post_;
        bool image_=false, login_=false;
        QByteArray bearer_;
    };
    struct Reply {
        QByteArray data_;
        QString error_;
        bool cached_=false;
    };
    class LookupClient final : public QObject
    {
        Q_OBJECT
    signals:
        void accountChanged();
        void requestDelay(QObject* Owner,int Milliseconds);
    public:
        explicit LookupClient(QString Config,QObject* Parent=nullptr);
        static LookupClient* Shared(const QString& Config);
        bool Available(Service Id) const;
        bool Connected(Service Id) const;
        QByteArray AppKey(Service Id) const;
        bool HasBuiltInAppKey(Service Id) const { return builtIn_.contains(Id); }
        bool AppKeyRejected(Service Id) const { return rejected_.contains(Id); }
        bool NeedsAppKey(Service Id) const { return Available(Id) && RequiresAppKey(Id) && (AppKey(Id).isEmpty() || AppKeyRejected(Id)); }
        bool SetAppKey(Service Id,const QByteArray& Key);
        bool SetKey(Service Id,const QByteArray& Key);
        bool Disconnect(Service Id);
        void Suspend(Service Id);
        using Handler=std::function<void(Reply)>;
        quint64 Request(Query Input,QObject* Owner,Handler Done);
        void Cancel(quint64 Ticket);
        void CancelAll(QObject* Owner);
        bool HasUserKey(Service Id) const { return keys_.contains(Id); }
        QByteArray Key(Service Id) const { return keys_.value(Id,Id==Service::TMDB ? AppKey(Id) : QByteArray{}); }
        QString ClientId() const;
#ifdef QT_TESTLIB_LIB
        void Fixture(quint16 Port,QList<Service> Enabled,QHash<Service,QByteArray> BuiltIn={});
        QPointer<QNetworkReply> FixtureReply(QObject* Owner) const
        {
            for (const auto& Item : active_) if (Item->owner_==Owner) return Item->reply_;
            return {};
        }
        qint64 offset_=0;
#endif
    private:
        struct Job {
            quint64 ticket_=0;
            Query query_;
            QPointer<QObject> owner_;
            QMetaObject::Connection destroyed_;
            Handler done_;
            QString account_,digest_;
            QUrl url_;
            int attempts_=0,redirects_=0;
            bool checked_=false,busy_=false;
            QPointer<QNetworkReply> reply_;
        };
        using Task=std::shared_ptr<Job>;
        void pump(Service Id);
        void finish(const Task& Item,Reply Result);
        void send(const Task& Item);
        void invalidate(Service Id);
        qint64 now() const;
        enum class Credential { User, Application };
        QString keyPath(Service Id,Credential Kind=Credential::User) const;
        void loadCredentials();
        bool storeCredential(Service Id,Credential Kind,const QByteArray& Value);
        QNetworkAccessManager manager_;
        QElapsedTimer timer_;
        QString config_;
        QHash<Service,QByteArray> keys_;
        QHash<Service,QByteArray> builtIn_,appKeys_;
        QSet<Service> rejected_;
        QHash<Service,QQueue<Task>> pending_;
        QHash<Service,qint64> next_;
        QHash<quint64,Task> active_;
        QSet<Service> revoked_;
        quint64 serial_=0;
        quint16 local_=0;
        QList<Service> enabled_;
    };
}
