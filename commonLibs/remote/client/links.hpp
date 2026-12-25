#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <Windows.h>
#include <atomic>

namespace hc::remote
{
    // 중개자가 아는 전송 하나의 상태. "links" 요청이 이 값을 그대로 돌려주며, 상태를 읽는 일은
    // 연결을 열지도 유지 시간을 늘리지도 않는다. 응답 1 = [[id, 상태, 시도 번호, 다음 시도까지 ms, 응답 시간 ms]].
    enum class LinkState { Closed, Connecting, Ready, Retrying, Locked, Failed, Updating };

    struct LinkHealth
    {
        std::atomic<LinkState> state_{LinkState::Closed};
        std::atomic<int> attempt_{0};
        std::atomic<quint64> due_{0};
        // 마지막으로 확인한 왕복 시간(ms). -1 은 아직 재지 않은 것이다.
        std::atomic<int> trip_{-1};

        void Set(LinkState State, int Attempt = 0, quint64 Delay = 0)
        {
            attempt_ = Attempt;
            due_ = Delay ? GetTickCount64() + Delay : 0;
            state_ = State;
        }
        qint64 Remaining() const
        {
            const auto Due = due_.load(), Now = GetTickCount64();
            return Due > Now ? qint64(Due - Now) : 0;
        }
    };
} // namespace hc::remote
