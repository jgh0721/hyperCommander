#pragma once
#include "../wire/protocol.hpp"
#include <QFuture>
#include <functional>

namespace hc::remote
{
    // V1 Request = {1:op,2:profile UUID,3:settings generation,4:timeout ms,
    // 5:op arguments,6?:mutation UUID}. The client never replays a request.
    // A UI attaches QFutureWatcher to result_ and drains events using Take.
    // Wait is for workers only. Return credit only after consuming the bytes.
    struct Request
    {
        QString op_, id_;
        qint64 generation_ = 0;
        int timeoutMs_ = 30000;
        QCborMap args_;
        QString operationId_;
        QCborMap Fields() const;
        static std::optional<Request> Parse(const QCborMap &Fields);
    };
    // Update worker only. Never launch a broker to shut one down.
    bool StopBrokerForUpdate(const QString& Config);
    // Worker only. Computers that any program of this user already reaches. Never launches a broker or a link.
    QStringList ConnectedComputers(const QString& Config);
    struct Inbox;
    struct Ticket
    {
        quint64 id_;
        QFuture<Frame> result_;
        std::shared_ptr<Inbox> events_;
        bool WaitEvent() const;
        // Queued notification on the receiver's thread, including already buffered events.
        void OnEvent(QObject *Receiver, std::function<void()> Drain) const;
        std::optional<Frame> Take() const;
    };
    struct Window
    {
        quint64 consumed_, received_;
        quint32 limit_ = FileWindow;
        bool Receive(quint64 Position, quint32 Count);
        bool Consume(quint64 Position, quint32 Count);
    };
    class Client
    {
      public:
        explicit Client(QString Config);
        ~Client();
        Client(const Client &) = delete;
        Ticket Submit(Request R, QByteArray Payload = {});
        Frame Wait(Ticket T, std::stop_token Stop = {});

        bool Send(Frame F);
        void Cancel(quint64 Id);
        void Retry();
        // Ends every request now, even while tabs or workers still hold this client. Later requests fail at once.
        void Stop();
        int Pending() const;
        quint64 Generation() const;

      private:
        struct State;
        std::shared_ptr<State> state_;
    };
} // namespace hc::remote
