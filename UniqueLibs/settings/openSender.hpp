#pragma once

/// 고유 라이브러리
#include "openRequest.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDeadlineTimer>
#include <QLocalSocket>
#include <QThread>
#include <functional>

namespace hc::settings
{
    // 호출자가 작업 스레드에서 전송한다. 검색과 문서 뷰어가 동일한 창 선택과 ACK 규칙을 쓴다.
    struct OpenSender
    {
        enum class Result { Accepted, AlreadyAccepted, Rejected, Timeout, Unavailable };
        struct Target {
            QString root_, config_;
            std::function<DWORD(const QString&)> first_;
            std::function<bool(const QString&, const QStringList&, const QString&)> start_;
        };

        struct Candidate {
            DWORD pid_;
            bool main_, visible_;
        };
        static DWORD Choose(const QList<Candidate>& Windows)
        {
            for (const auto& Window : Windows)
                if (Window.main_ && Window.visible_) return Window.pid_;
            return Windows.isEmpty() ? 0 : Windows.first().pid_;
        }

        static DWORD FirstWindow(const QString& Scope)
        {
            if (Scope.isEmpty()) return 0;
            struct Candidates {
                std::wstring scope_;
                QList<Candidate> windows_;
            } Found{Scope.toStdWString()};
            // EnumWindows는 위에서 아래 순이다. 다른 제품 창·대화상자에는 해당 속성이 없다.
            EnumWindows([](HWND Window, LPARAM Param) -> BOOL {
                auto& List = *reinterpret_cast<Candidates*>(Param);
                const auto Kind = GetPropW(Window, List.scope_.c_str());
                if (!Kind) return TRUE;
                DWORD Pid = 0;
                GetWindowThreadProcessId(Window, &Pid);
                List.windows_.append(Candidate{Pid, Kind == HANDLE(1), bool(IsWindowVisible(Window))});
                return TRUE;
            }, reinterpret_cast<LPARAM>(&Found));
            return Choose(Found.windows_);
        }

        static Result Deliver(const Target& To, const OpenRequest& Request, int TimeoutMs = 10000)
        {
            if (!Request.Valid() || !To.first_) return Result::Rejected;
            const auto Data = Request.Encode();
            if (Data.size() > 262144) return Result::Rejected;
            const auto Scope = OpenScope(To.root_, To.config_);
            if (Scope.isEmpty()) return Result::Unavailable;
            auto Pid = To.first_(Scope);
            if (!Pid) {
                // HyperCommander.exe는 루트 본체이며 루트 보충 파일 승격의 주체다.
                const auto Program = QDir(To.root_).filePath("HyperCommander.exe");
                QStringList Args;
                if (QDir(To.config_) != QDir(To.root_)) Args << "--config-dir" << To.config_;
                if (!To.start_ || !To.start_(Program, Args, To.root_)) return Result::Unavailable;
            }

            QDeadlineTimer Deadline(TimeoutMs);
            const auto Left = [&] { return int(std::max<qint64>(0, Deadline.remainingTime())); };
            // 한 번도 보내지 않은 동안에만 서버 기동을 기다린다. ACK 유실 후 창을 다시 열지 않는다.
            while (!Deadline.hasExpired()) {
                if (!Pid) Pid = To.first_(Scope);
                if (!Pid) { QThread::msleep(40); continue; }
                QLocalSocket Peer;
                Peer.connectToServer(OpenAddress(Scope, Pid));
                if (!Peer.waitForConnected(qMin(200, Left()))) { QThread::msleep(40); continue; }
                ULONG Owner = 0;
                if (!GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(Peer.socketDescriptor()), &Owner)
                    || Owner != Pid) return Result::Rejected;
                AllowSetForegroundWindow(Pid);
                if (Peer.write(Data) != Data.size()) return Result::Unavailable;
                // Windows 파이프에서 수신자가 ACK를 쓰고 바로 닫으면 쓰기 완료 대기가 false여도
                // 응답이 이미 도착해 있을 수 있다. 같은 기한 안에서 ACK로만 판정하고 재전송하지 않는다.
                if (Peer.bytesToWrite()) Peer.waitForBytesWritten(Left());
                while (!Peer.canReadLine() && !Deadline.hasExpired())
                    if (!Peer.waitForReadyRead(Left())) break;
                const auto Ack = Peer.readLine();
                if (Ack == "OK\n") return Result::Accepted;
                if (Ack == "ACCEPTED\n") return Result::AlreadyAccepted;
                if (Ack == "ERROR\n") return Result::Rejected;
                return Result::Timeout;
            }
            return Result::Timeout;
        }
    };
}
