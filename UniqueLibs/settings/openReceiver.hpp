#pragma once

/// 모듈
#include "openRequest.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQueue>
#include <QTimer>
#include <QWindow>
#include <functional>

namespace hc::settings
{
    class OpenReceiver final : public QObject
    {
    public:
        using Deliver = std::function<void(const OpenRequest&)>;
        using Count = std::function<int()>;

        OpenReceiver(QObject* Parent, Count Tabs, Deliver Open)
            : QObject(Parent), tabs_(std::move(Tabs)), open_(std::move(Open))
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
                        if (Peer->bytesAvailable() > 262144) { Peer->abort(); return; }
                        if (!Peer->canReadLine()) return;
                        const auto Request = OpenRequest::Decode(Peer->readLine());
                        Peer->write(Request && !Peer->bytesAvailable() ? Accept(*Request) : QByteArray("ERROR\n"));
                        Peer->disconnectFromServer();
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

        void MarkMain(WId Window) const
        {
            if (!scope_.empty()) SetPropW(reinterpret_cast<HWND>(Window), scope_.c_str(), HANDLE(1));
        }

        QByteArray Accept(const OpenRequest& Request)
        {
            if (!Request.Valid()) return "ERROR\n";
            if (recent_.contains(Request.id_)) return "ACCEPTED\n";
            if (pending_.size() >= 64) return "ERROR\n";
            if (!Request.folder_.isEmpty() && Request.newTab_) {
                if (tabs_() + reserved_ >= 64) return "ERROR\n";
                ++reserved_;
            }
            pending_.enqueue(Request);
            recent_.enqueue(Request.id_);
            if (recent_.size() > 128) recent_.dequeue();
            if (!delivering_ && !timer_.isActive()) timer_.start(0);
            return "OK\n";
        }

    private:
        void drain()
        {
            if (QApplication::activeModalWidget()) { timer_.start(100); return; }
            // 설정 대화상자의 exec()가 중첩 이벤트 루프를 돌려도 다음 요청은 닫힌 후 처리한다.
            delivering_ = true;
            const auto Request = pending_.dequeue();
            if (!Request.folder_.isEmpty() && Request.newTab_) --reserved_;
            open_(Request);
            delivering_ = false;
            if (!pending_.isEmpty()) timer_.start(0);
        }

        QLocalServer server_;
        QWindow marker_;
        std::wstring scope_;
        QQueue<OpenRequest> pending_;
        QQueue<QString> recent_;
        QTimer timer_;
        Count tabs_;
        Deliver open_;
        int reserved_ = 0;
        bool delivering_ = false;
    };
}
