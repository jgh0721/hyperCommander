#pragma once
#include "bridgeRegistry.hpp"
#include <QJsonObject>
#include <QObject>
#include <map>
#include <memory>

namespace hc::index::service
{
    // 서비스 모드에서 Everything 호환 SDK2가 켜져 있으면 대화형 세션마다 SDK2 창 도우미
    // (hc-indexd evbridge)를 하나씩 띄운다. 세션 0의 서비스 창은 사용자 앱이 찾지 못하기 때문이다.
    //
    // 실행: 서비스 시작·설정 변경 때 이미 있는 세션, 그 뒤에는 SERVICE_CONTROL_SESSIONCHANGE의
    // 로그온·잠금 해제·콘솔/원격 연결. 사용자 토큰(WTSQueryUserToken)으로 winsta0\default에 띄운다.
    // 정지: 로그오프·세션 종료·설정 끔·서비스 정지. 브리지는 상태를 저장하지 않으므로 TerminateProcess로 끝내고,
    // 서비스가 비정상 종료해도 남지 않도록 KILL_ON_JOB_CLOSE 작업 개체에 넣는다.
    class BridgeLauncher final : public QObject
    {
    public:
        BridgeLauncher(const QString& Root, QString Data, QObject* Parent = nullptr);
        ~BridgeLauncher() override;
        BridgeLauncher(const BridgeLauncher&) = delete;
        BridgeLauncher& operator=(const BridgeLauncher&) = delete;

        void Configure(bool Enabled, const QString& Instance, const QString& LogLevel);
        void SessionChanged(DWORD Event, DWORD Session);
        // RelaySdk2의 PID 확인. 이 서비스가 띄운 살아 있는 브리지이고 이미지가 이 설치의 hc-indexd.exe여야 한다.
        bool Allows(DWORD Pid, DWORD Session) const { return registry_.Allows(Pid, Session); }
        int Count() const;
    private:
        struct Watch {
            BridgeLauncher* self_;
            DWORD session_;
            HANDLE process_;
            HANDLE wait_ = nullptr;
        };
        static void CALLBACK exitedCallback(void* Context, BOOLEAN TimedOut);
        bool running(DWORD Session) const;
        void ensure(DWORD Session, bool Reset);
        void stop(DWORD Session);
        void stopAll();
        void unwatch(DWORD Session);
        void exited(DWORD Session, HANDLE Process);
        void log(QJsonObject Entry, bool Failure) const;
        QString root_, data_, instance_, level_ = QStringLiteral("normal");
        bool enabled_ = false;
        BridgeRegistry registry_;
        std::map<DWORD, std::unique_ptr<Watch>> watches_;
        std::map<DWORD, int> retries_;
        HANDLE job_ = nullptr;
    };
}
