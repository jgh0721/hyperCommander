#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QRect>
#include <QString>
#include <QVector>
#include <optional>

namespace hc::workspace {
// QScreen::availableGeometry와 frameGeometry 모두 Qt 논리 좌표다. 배율을 다시 곱하지 않는다.
struct WorkArea {
    QString screen_;
    QRect area_;
    bool operator==(const WorkArea&) const = default;
};
struct WindowPosition {
    QRect frame_;
    WorkArea work_;
    bool operator==(const WindowPosition&) const = default;
};
struct WindowPlacement {
    WindowPosition visible_;
    // 모니터가 돌아올 때까지 이것과 원래 saveGeometry() 바이트를 함께 보관한다.
    std::optional<WindowPosition> missing_;
};
WindowPlacement PlaceWindow(const QRect& Source, const QVector<WorkArea>& Areas,
                            const WindowPosition& Saved = {}, std::optional<QPoint> Drop = {});
}
