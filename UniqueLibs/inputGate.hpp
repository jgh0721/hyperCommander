#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtGlobal>

namespace hc::ui
{
    // Background result application asks this before doing GUI-thread work. It is busy while
    // keyboard or mouse button input waits in the GUI thread's queue, or for QuietMs after the
    // last native/Qt navigation key (including a single tap), auto-repeat or wheel event. Enter and
    // clicks do not delay the initial folder display. Callers bound how long they defer. GUI thread only.
    struct InputGate
    {
        static constexpr int DefaultQuietMs = 120;
        static bool Busy(int QuietMs = DefaultQuietMs);
        // Two steps within this time are one run: a held key, repeated taps or a turning wheel.
        static constexpr int RunMs = 250;
        // Busy only inside such a run. A single step is not delayed, so replaceable work (a preview)
        // starts with the first key and only the following ones wait until the run settles.
        static bool Settling(int QuietMs = DefaultQuietMs);
        // Milliseconds since the last navigation, auto-repeated key or wheel event, or -1 before any.
        static qint64 SinceInput();
        // A command key that also moves the cursor (선택 반전 후 다음 항목, 기본 Space) starts the same quiet period.
        static void NoteNavigation();
    };
}
