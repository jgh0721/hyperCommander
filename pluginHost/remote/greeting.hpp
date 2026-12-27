#pragma once
#include <winsock2.h>

/// 모듈
#include "HyperCommanderBuiltInPlugin/HyperSsh/api.h"
/// 플랫폼/프레임워크 헤더파일
#include <QDeadlineTimer>
#include <cstring>

namespace hc::remote::peer
{
enum class Greeting { Ready, Refused, Closed, Silent };

// A local-network denial arrives before SSH. This hint never grants
// access and never causes us to trust or replace a host key.
inline Greeting Greet(SOCKET Fd, const HcSshCallbacks& C)
{
    WSAPOLLFD Poll{Fd, POLLRDNORM, 0};
    QDeadlineTimer Deadline(8000);
    while (!Deadline.hasExpired() && !C.cancelled(C.context)) {
        const int Ready = WSAPoll(&Poll, 1, 100);
        if (Ready < 0) return Greeting::Closed;
        if (!Ready) continue;
        char Prefix[16]{};
        const int N = recv(Fd, Prefix, sizeof Prefix, MSG_PEEK);
        if (N <= 0) return Greeting::Closed;
        if (Prefix[0] != 'H') return Greeting::Ready;
        if (N < 13 && !(Poll.revents & POLLHUP)) { Sleep(5); continue; }
        return memcmp(Prefix, "HC-LOCAL-ONLY", 13) ? Greeting::Closed : Greeting::Refused;
    }
    return Greeting::Silent;
}
}
