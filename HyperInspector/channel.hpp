#pragma once
#include <QJsonObject>
#include <QLocalSocket>

namespace hc::inspector
{
    QString Endpoint();
    QString Peer(QLocalSocket* Socket, bool Server, quint32& Pid);
    bool AllowedProcess();
    QByteArray Frame(const QJsonObject& Message);
    class Channel final : public QObject
    {
    public:
        explicit Channel(QLocalSocket* Socket);
        bool Send(const QJsonObject& Message);
        std::function<void(QJsonObject)> receive_;
    private:
        void read();
        QLocalSocket* socket_;
        bool reading_ = false;
    };
}
