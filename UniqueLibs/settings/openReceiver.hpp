#pragma once

/// 모듈
#include "openRequest.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QPointer>
#include <QtConcurrent/QtConcurrentRun>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQueue>
#include <QTimer>
#include <QWindow>
#include <algorithm>
#include <functional>

namespace hc::settings
{
    class OpenReceiver final : public QObject
    {
    public:
        using Deliver = std::function<void(const OpenRequest&)>;
        using Count = std::function<int()>;

        using Choose = std::function<QObject*(QObject*)>;
        using TabCount = std::function<int(QObject*)>;
        using DeliverTo = std::function<void(QObject*, const OpenRequest&)>;
        void Route(Choose Pick, TabCount Tabs, DeliverTo Open, std::function<bool()> Busy = {})
        {
            choose_ = std::move(Pick);
            busy_ = std::move(Busy);
            count_ = std::move(Tabs);
            deliver_ = std::move(Open);
        }

        using FileCheck = std::function<bool(const QString&)>;
        using Reply = std::function<void(QByteArray)>;
        OpenReceiver(QObject* Parent, Count Tabs, Deliver Open,
            FileCheck Check = [](const QString& Path) { return QFileInfo(Path).isFile(); })
            : QObject(Parent), tabs_(std::move(Tabs)), open_(std::move(Open)), check_(std::move(Check))
        {
            timer_.setSingleShot(true);
            connect(&timer_, &QTimer::timeout, this, [this] { drain(); });
            server_.setSocketOptions(QLocalServer::UserAccessOption);
            connect(&server_, &QLocalServer::newConnection, this, [this] {
                while (auto* Peer = server_.nextPendingConnection()) {
                    Peer->setReadBufferSize(262145);
                    connect(Peer, &QLocalSocket::disconnected, Peer, &QObject::deleteLater);
                    QTimer::singleShot(5000, Peer, [Peer] { Peer->abort(); });
                    const auto Read = [this, Peer] {
                        if (Peer->property("hc.processing").toBool()) return;
                        if (Peer->bytesAvailable() > 262144) { Peer->abort(); return; }
                        if (!Peer->canReadLine()) return;
                        const auto Request = OpenRequest::Decode(Peer->readLine());
                        Peer->setProperty("hc.processing", true);
                        const auto Respond = [Socket = QPointer<QLocalSocket>(Peer)](const QByteArray& Result) {
                            if (!Socket || Socket->state() != QLocalSocket::ConnectedState) return;
                            Socket->write(Result);
                            Socket->disconnectFromServer();
                        };
                        if (Request && !Peer->bytesAvailable()) AcceptAsync(*Request, Respond, Peer);
                        else Respond("ERROR\n");
                    };
                    connect(Peer, &QLocalSocket::readyRead, this, Read);
                    Read();
                }
            });
        }

        bool Listen(const QString& Scope)
        {
            if (Scope.isEmpty() || !server_.listen(OpenAddress(Scope, GetCurrentProcessId()))) return false;
            scope_ = Scope.toStdWString();
            return true;
        }

        bool Start(const QString& Scope)
        {
            if (!Listen(Scope)) return false;
            // 자동화만 상주하는 HC도 찾는다. 보이는 주창보다 뒤에서만 후보로 쓴다.
            marker_.create();
            return SetPropW(reinterpret_cast<HWND>(marker_.winId()), scope_.c_str(), HANDLE(2));
        }

        void MarkMain(WId Window)
        {
            if (scope_.empty() || marked_ == Window) return;
            if (marked_) RemovePropW(reinterpret_cast<HWND>(marked_), scope_.c_str());
            marked_ = Window;
            if (Window) SetPropW(reinterpret_cast<HWND>(Window), scope_.c_str(), HANDLE(1));
        }

        // Only syntactic requests can be accepted synchronously. Media validation
        // can block on a network share and must finish before we acknowledge it.
        QByteArray Accept(const OpenRequest& Request)
        {
            return Request.mediaFile_.isEmpty() ? enqueue(Request) : QByteArray("ERROR\n");
        }

        void AcceptAsync(const OpenRequest& Request, Reply Respond, QLocalSocket* Peer = nullptr)
        {
            if (!Request.Valid() || Request.mediaFile_.isEmpty() || recent_.contains(Request.id_))
                return Respond(enqueue(Request));
            if (checking_ + pending_.size() >= 64) return Respond("ERROR\n");
            ++checking_;
            auto* Watch = new QFutureWatcher<bool>(this);
            connect(Watch, &QFutureWatcher<bool>::finished, this,
                [this, Watch, Request, Respond, Local = !Peer, Socket = QPointer<QLocalSocket>(Peer)] {
                    --checking_;
                    Watch->deleteLater();
                    if (!Local && (!Socket || Socket->state() != QLocalSocket::ConnectedState)) return;
                    Respond(Watch->result() ? enqueue(Request) : QByteArray("ERROR\n"));
                });
            Watch->setFuture(QtConcurrent::run(check_, Request.mediaFile_));
        }

    private:
        QByteArray enqueue(const OpenRequest& Request)
        {
            if (!Request.Valid()) return "ERROR\n";
            if (recent_.contains(Request.id_)) return "ACCEPTED\n";
            if ((busy_ && busy_()) || pending_.size() >= 64) return "ERROR\n";
            auto* Target = choose_ ? choose_(nullptr) : nullptr;
            if (!Request.folder_.isEmpty() && Request.newTab_) {
                const auto Reserved = std::count_if(pending_.cbegin(), pending_.cend(), [this, Target](const Pending& Item) {
                    return (choose_ ? choose_(Item.target_) : Item.target_.data()) == Target && !Item.request_.folder_.isEmpty() && Item.request_.newTab_;
                });
                if ((count_ ? count_(Target) : tabs_()) + Reserved >= 64) return "ERROR\n";
            }
            pending_.enqueue({Request, Target});
            recent_.enqueue(Request.id_);
            if (recent_.size() > 128) recent_.dequeue();
            if (!delivering_ && !timer_.isActive()) timer_.start(0);
            return "OK\n";
        }

        void drain()
        {
            if ((busy_ && busy_()) || QApplication::activeModalWidget()) { timer_.start(100); return; }
            // 설정 대화상자의 exec()가 중첩 이벤트 루프를 돌려도 다음 요청은 닫힌 후 처리한다.
            delivering_ = true;
            auto Item = pending_.dequeue();
            if (choose_) Item.target_ = choose_(Item.target_);
            if (!deliver_) open_(Item.request_);
            else if (Item.request_.folder_.isEmpty() || !Item.request_.newTab_ || count_(Item.target_) < 64)
                deliver_(Item.target_, Item.request_);
            delivering_ = false;
            if (!pending_.isEmpty()) timer_.start(0);
        }

        QLocalServer server_;
        QWindow marker_;
        WId marked_ = 0;
        std::wstring scope_;
        struct Pending { OpenRequest request_; QPointer<QObject> target_; };
        QQueue<Pending> pending_;
        Choose choose_;
        std::function<bool()> busy_;
        TabCount count_;
        DeliverTo deliver_;
        QQueue<QString> recent_;
        QTimer timer_;
        Count tabs_;
        Deliver open_;
        FileCheck check_;
        int checking_ = 0;
        bool delivering_ = false;
    };
}
