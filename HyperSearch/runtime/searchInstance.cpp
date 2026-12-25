#include "stdafx.h"
#include "searchInstance.hpp"

/// 고유 라이브러리
#include "UniqueLibs/settings/openRequest.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/ipc/identity.hpp"
#include "commonLibs/system/processInfo.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QLocalSocket>
#include <QWinEventNotifier>
#include <qt_windows.h>

namespace hc::search
{
    namespace
    {
        constexpr int MaxMessage = 256 * 1024;
        QByteArray encode(const Launch& Request)
        {
            QJsonObject Object{{"v", 1}, {"action", int(Request.action_)}};
            if (Request.query_) Object["query"] = *Request.query_;
            if (Request.scope_) Object["scope"] = *Request.scope_;
            return QJsonDocument(Object).toJson(QJsonDocument::Compact) + '\n';
        }

        // 다른 PC의 볼륨 전체(hc://<id>/)와 폴더. 형식이 다른 hc 주소를 로컬 경로로 읽지 않는다.
        std::optional<QString> readScope(const QString& Value)
        {
            if (Value.startsWith("hc:",Qt::CaseInsensitive)) {
                if (!settings::PeerFolder(Value)) return {};
                return Value;
            }
            if (!Value.isEmpty() && !QDir::isAbsolutePath(Value)) return {};
            return Value;
        }

        std::optional<Launch> decode(const QByteArray& Bytes)
        {
            const auto Object = QJsonDocument::fromJson(Bytes).object();
            const auto Action = Object["action"].toInt(-1);
            if (Object["v"].toInt() != 1 || Action < 0 || Action > int(Launch::Action::Quit)) return {};
            Launch Request{Launch::Action(Action)};
            for (const auto Key : {"query", "scope"}) {
                if (!Object.contains(Key)) continue;
                const auto Value = Object[Key].toString();
                if (!Object[Key].isString() || Value.contains(QChar::Null) || Request.action_ != Launch::Action::Show)
                    return {};
                if (QStringView(u"scope") == QLatin1StringView(Key)) {
                    Request.scope_ = readScope(Value);
                    if (!Request.scope_) return {};
                } else Request.query_ = Value;
            }
            return Request;
        }

        SearchInstance::Result forward(const QString& Name, const Launch& Request)
        {
            const auto Data = encode(Request);
            if (Data.size() > MaxMessage) return SearchInstance::Result::Failed;
            // 소유권을 얻은 프로세스가 아직 listen 전인 경우에만 접속을 재시도한다.
            // 전송 후 ACK를 잃었을 때 같은 요청을 중복 실행하지 않는다.
            QDeadlineTimer Deadline(5000);
            do {
                QLocalSocket Peer;
                Peer.connectToServer(Name);
                if (!Peer.waitForConnected(200)) { QThread::msleep(20); continue; }
                ULONG Pid = 0;
                if (Request.action_ == Launch::Action::Show
                    && GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(Peer.socketDescriptor()), &Pid))
                    AllowSetForegroundWindow(Pid);
                if (Peer.write(Data) != Data.size()) break;
                if (Peer.bytesToWrite() && !Peer.waitForBytesWritten(5000)) break;
                QDeadlineTimer Ack(10000);
                while (!Peer.canReadLine() && !Ack.hasExpired())
                    if (!Peer.waitForReadyRead(int(Ack.remainingTime()))) break;
                if (Peer.readLine() == "ok\n") return SearchInstance::Result::Forwarded;
                break;
            } while (!Deadline.hasExpired());
            return SearchInstance::Result::Failed;
        }
    }

    std::optional<Launch> Launch::Parse(const QStringList& Arguments)
    {
        Launch Request;
        QSet<QString> Seen;
        for (qsizetype I = 1; I < Arguments.size(); ++I) {
            const auto& Arg = Arguments[I];
            const auto Key = Arg.section('=', 0, 0);
            if (Seen.contains(Key)) return {};
            Seen.insert(Key);
            if (Arg == "--quit" || Arg == "--background") {
                if (Request.action_ != Action::Show) return {};
                Request.action_ = Arg == "--quit" ? Action::Quit : Action::Background;
                continue;
            }
            if (Key != "--query" && Key != "--scope" && Key != "--config-dir") return {};
            QString Value;
            if (Arg.contains('=')) Value = Arg.mid(Key.size() + 1);
            else {
                if (++I == Arguments.size() || Arguments[I].startsWith("--")) return {};
                Value = Arguments[I];
            }
            if (Arg == "--scope=") { Request.scope_ = QString{}; continue; }
            if (Value.contains(QChar::Null) || (Key != "--query" && Value.trimmed().isEmpty())) return {};
            if (Key == "--query") Request.query_ = Value;
            if (Key == "--scope") {
                const bool Peer = Value.startsWith("hc:",Qt::CaseInsensitive);
                Request.scope_ = Peer ? readScope(Value) : QDir::cleanPath(QFileInfo(Value).absoluteFilePath());
                if (!Request.scope_) return {};
            }
        }
        if (Request.action_ != Action::Show && (Request.query_ || Request.scope_)) return {};
        return Request;
    }

    std::optional<InstanceScope> InstanceScope::Current(const QString& Root, const QString& Config)
    {
        const auto Sid = QString::fromStdWString(system::CurrentUserSid());
        DWORD Session;
        if (Root.isEmpty() || Config.isEmpty() || Sid.isEmpty() || !ProcessIdToSessionId(GetCurrentProcessId(), &Session))
            return {};
        return InstanceScope{Root, Config, Sid, Session};
    }

    QString InstanceScope::Name() const
    {
        return "HyperSearch-" + ipc::Digest({ipc::Canonical(root_), ipc::Canonical(config_), user_, qint64(session_)});
    }

    QString InstanceScope::ShutdownEvent() const
    {
        return "Local\\HyperSearch-Quit-" + ipc::Digest({ipc::Canonical(root_), user_, qint64(session_)});
    }

    bool InstanceScope::RequestRootShutdown() const
    {
        const auto Name = ShutdownEvent().toStdWString();
        const auto Event = OpenEventW(EVENT_MODIFY_STATE, FALSE, Name.c_str());
        if (!Event) return GetLastError() == ERROR_FILE_NOT_FOUND;
        const bool Sent = SetEvent(Event);
        CloseHandle(Event);
        return Sent;
    }

    SearchInstance::Result SearchInstance::Start(const InstanceScope& Scope, const Launch& Request, Handler Receive)
    {
        if (owner_) return Result::Failed;
        const auto Name = Scope.Name();
        const auto Lock = ("Local\\" + Name).toStdWString();
        if (Request.action_ == Launch::Action::Quit) {
            // 미실행 --quit는 설정, 임시 잠금 파일, 서버, 상주 항목 어느 것도 만들지 않는다.
            const auto Existing = OpenMutexW(SYNCHRONIZE, FALSE, Lock.c_str());
            if (!Existing) return GetLastError() == ERROR_FILE_NOT_FOUND ? Result::Absent : Result::Failed;
            CloseHandle(Existing);
            return forward(Name, Request);
        }
        owner_ = CreateMutexW(nullptr, FALSE, Lock.c_str());
        if (!owner_) return Result::Failed;
        const auto Acquired = WaitForSingleObject(owner_, 0);
        if (Acquired != WAIT_OBJECT_0 && Acquired != WAIT_ABANDONED) {
            CloseHandle(std::exchange(owner_, nullptr));
            return Acquired == WAIT_TIMEOUT ? forward(Name, Request) : Result::Failed;
        }
        receive_ = std::move(Receive);
        server_.setSocketOptions(QLocalServer::UserAccessOption);
        // 수동 초기화 이벤트는 같은 루트의 모든 설정 프로세스가 닫힐 때까지 신호 상태를 유지한다.
        shutdown_ = CreateEventW(nullptr, TRUE, FALSE, Scope.ShutdownEvent().toStdWString().c_str());
        // Windows에서는 listen 도중에도 두 번째 인스턴스가 파이프에 접속해
        // newConnection이 발생할 수 있다. 첫 요청도 놓치지 않도록 먼저 연결한다.
        connect(&server_, &QLocalServer::newConnection, this, &SearchInstance::accept, Qt::UniqueConnection);
        if (!receive_ || !shutdown_ || !server_.listen(Name)) { Stop(); return Result::Failed; }
        notifier_ = new QWinEventNotifier(shutdown_, this);
        connect(notifier_, &QWinEventNotifier::activated, this, [this] {
            notifier_->setEnabled(false);
            receive_({Launch::Action::Quit});
        });
        return Result::Primary;
    }

    QString InstanceScope::UpdatePipe(quint32 Pid) const
    {
        return ShutdownEvent().section('\\', -1) + "-" + QString::number(Pid);
    }

    bool SearchInstance::PublishForUpdate(const InstanceScope& Scope)
    {
        // 명령행을 읽지 않고 실제로 선택된 설정 폴더만 같은 사용자에게 알린다.
        update_.setSocketOptions(QLocalServer::UserAccessOption);
        connect(&update_, &QLocalServer::newConnection, this, [this, Folder = Scope.config_] {
            while (auto* Peer = update_.nextPendingConnection()) {
                connect(Peer, &QLocalSocket::disconnected, Peer, &QObject::deleteLater);
                Peer->write(QJsonDocument(QJsonArray{Folder}).toJson(QJsonDocument::Compact) + '\n');
                // 이쪽에서 먼저 끊으면 상대가 아직 읽지 않은 답이 버려진다(DisconnectNamedPipe). 읽은 쪽이 닫는다.
                QTimer::singleShot(10000, Peer, [Peer] { Peer->abort(); });
            }
        });
        if (!update_.listen(Scope.UpdatePipe(GetCurrentProcessId()))) return false;
        // 종료 대상 조사 중 뒤늦게 도착한 실행은 새 상주 인스턴스를 만들지 않는다.
        return ipc::GateOpen(Scope.ShutdownEvent() + "-update");
    }

    void SearchInstance::accept()
    {
        while (auto* Peer = server_.nextPendingConnection()) {
            Peer->setReadBufferSize(MaxMessage + 1);
            connect(Peer, &QLocalSocket::disconnected, Peer, &QObject::deleteLater);
            QTimer::singleShot(10000, Peer, [Peer] { Peer->abort(); });
            const auto Read = [this, Peer] {
                if (Peer->bytesAvailable() > MaxMessage) { Peer->abort(); return; }
                if (!Peer->canReadLine()) return;
                const auto Request = decode(Peer->readLine());
                if (!Request || !receive_ || Peer->bytesAvailable()) { Peer->abort(); return; }
                // 답을 읽은 쪽이 닫는다. 닫지 않으면 위의 타이머가 끊는다.
                Peer->disconnect(this);
                Peer->write("ok\n");
                QTimer::singleShot(0, this, [this, Request] { if (receive_) receive_(*Request); });
            };
            connect(Peer, &QLocalSocket::readyRead, this, Read);
            Read();
        }
    }

    SearchInstance::~SearchInstance() { Stop(); }

    void SearchInstance::Stop()
    {
        update_.close();
        server_.close();
        receive_ = {};
        delete std::exchange(notifier_, nullptr);
        if (shutdown_) CloseHandle(std::exchange(shutdown_, nullptr));
        if (owner_) {
            ReleaseMutex(owner_);
            CloseHandle(std::exchange(owner_, nullptr));
        }
    }
}
