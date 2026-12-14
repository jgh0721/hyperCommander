#pragma once

// 관리자 도우미 시스템 세션(--system-session). 한 번의 UAC 확인으로 세션을 열고,
// 관리자 권한이 필요한 프로세스·서비스 동작을 요청마다 처리한다.
//
// 요청 종류
//   ping
//   process.terminate   { targets:[{pid,created,image}], gracefulMs, allowWarned }
//   process.suspend     { target, resume:bool, allowWarned }
//   process.priority    { target, priorityClass, allowWarned }
//   process.efficiency  { target, enable, allowWarned }
//   process.details     { pid, created }
//   process.performance { pid, created }
//   service.query       { name }  — 표준 권한으로 구성을 읽지 못한 서비스
//   service.details   { name }  — 속성과 종속 서비스 조회
//   service.preflight { name, expected, restart } — 제어 전 권한 및 상태 확인
//   service.control     { name, control: start|stop|pause|continue|restart }
//   service.config      { name, changes:{ ... } }

#include "commonLibs/system/serviceControl.hpp"
#include <QJsonObject>
#include <QString>
#include <functional>
#include <memory>
#include <mutex>
#include <atomic>

namespace hc::system { struct ProcessKey; struct ProcessPerformance; }
namespace hc::admin {

class ChannelClient;

class SystemSessionClient
{
public:
    using Launcher = std::function<void*( const QString&, const QString&, bool )>;
    explicit SystemSessionClient( QString Helper = {}, Launcher Launch = {}, bool Elevated = true );
    ~SystemSessionClient();
    // 블로킹 호출. 작업자 스레드에서만 부른다. 연결이 끊기면 다음 요청에서 새 세션(새 UAC 확인)을 연다.
    QJsonObject Request( const QString& Kind, QJsonObject Payload, unsigned long Timeout = 60000 );
    // 이미 연결된 세션에만 보낸다. 연결이 없으면 도우미를 띄우지(UAC 확인) 않고 outcome = "Unavailable".
    QJsonObject RequestIfConnected( const QString& Kind, QJsonObject Payload, unsigned long Timeout = 15000 );
    bool ReadPerformanceIfConnected( const hc::system::ProcessKey& Key, hc::system::ProcessPerformance& Value );
    bool        Connected() const;
    bool        Starting() const { return starting_.load(); }
    quint64     Generation() const { return generation_.load(); }
    void        Disconnect() { disconnect_.store(true); }
    bool        Disconnecting() const { return disconnect_.load(); }
    void        Close();
    // 세션 유휴 제한(밀리초). 다음 연결부터 적용한다.
    void        SetIdleTimeout( int Milliseconds ) { idleMs_ = Milliseconds; }

private:
    QString                        helper_;
    Launcher                       launcher_;
    bool                           elevated_ = true;
    std::atomic_int                idleMs_{600000};
    std::atomic_bool               starting_{false}, disconnect_{false};
    mutable std::atomic_bool       connected_{false};
    std::atomic<quint64>           generation_{0}, failedStarts_{0};
    QJsonObject                    lastFailure_;
    std::unique_ptr<ChannelClient> channel_;
    mutable std::mutex             mutex_;
};

// 한 사용자 명령이 시작할 수 있는 도우미는 하나뿐이다. 실패하거나 끊긴 쓰기를 재전송하지 않는다.
class SystemCommandSession
{
public:
    explicit SystemCommandSession( SystemSessionClient& Client ) : client_( Client ) {}
    QJsonObject Request( const QString& Kind, QJsonObject Payload );
    bool Stopped() const { return stopped_; }
private:
    SystemSessionClient& client_;
    bool attempted_ = false;
    bool stopped_ = false;
};

struct ServiceDetails
{
    hc::system::ServiceConfig config;
    hc::system::ServiceStatusInfo status;
    std::vector<hc::system::ServiceStatusInfo> dependents;
    quint32 configError = 0, dependentError = 0, statusError = 0;
};
// 화면 조회는 연결된 도우미만 사용한다. 제어 명령은 사용자가 시작한 세션을 전달한다.
ServiceDetails ReadServiceDetails( const QString& Name, SystemSessionClient* Client = nullptr, SystemCommandSession* Command = nullptr );

// RequireElevation은 제품 진입점에서 항상 true다. 시험만 표준 권한 채널로 프로토콜을 검증한다.
unsigned long ExecuteSystemSession( const QJsonObject& Bootstrap, const QString& ExpectedCaller = {}, bool RequireElevation = true, const QString& RegistryTestRoot = {} );

} // namespace hc::admin
