#include "stdafx.h"
#include "windowPlace.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <algorithm>

namespace hc::workspace {
namespace {
const WorkArea* nearest(const QVector<WorkArea>& Areas, const QPoint& Point) {
    const WorkArea* Best = nullptr;
    qint64 Distance = 0;
    for (const auto& Work : Areas) {
        const auto& R = Work.area_;
        if (!R.isValid()) continue;
        const qint64 X = qint64(Point.x()) - qBound(R.left(), Point.x(), R.right());
        const qint64 Y = qint64(Point.y()) - qBound(R.top(), Point.y(), R.bottom());
        const auto D = X * X + Y * Y;
        if (!Best || D < Distance) {
            Best = &Work;
            Distance = D;
        }
    }
    return Best;
}

QRect fit(QRect Frame, const QRect& Bounds) {
    // SetWindowGeometryInWorkArea와 달리 테두리까지 포함한 자리다.
    Frame.setSize(Frame.size().boundedTo(Bounds.size()));
    Frame.moveLeft(qBound(Bounds.left(), Frame.left(), Bounds.right() - Frame.width() + 1));
    Frame.moveTop(qBound(Bounds.top(), Frame.top(), Bounds.bottom() - Frame.height() + 1));
    return Frame;
}
}

WindowPlacement PlaceWindow(const QRect& Source, const QVector<WorkArea>& Areas,
                            const WindowPosition& Saved, std::optional<QPoint> Drop) {
    WindowPlacement Result;
    auto Frame = Saved.frame_.isValid() ? Saved.frame_ : Source;
    if (!Frame.isValid()) return Result;
    const WorkArea* Target = nullptr;
    if (Drop) {
        Frame.moveTopLeft(*Drop);
        Target = nearest(Areas, *Drop);
    } else if (Saved.frame_.isValid()) {
        // Windows에서는 배율이 다르면 논리 좌표 사이가 빌 수 있다. 전체 바탕 화면에 맞추지 않는다.
        for (const auto& Work : Areas) {
            if (!Work.area_.isValid()) continue;
            if (Saved.work_.screen_.isEmpty() ? !Work.area_.contains(Frame.center()) : Work.screen_ != Saved.work_.screen_) continue;
            Target = &Work;
            if (Saved.work_.area_.isValid()) Frame.translate(Work.area_.topLeft() - Saved.work_.area_.topLeft());
            break;
        }
        if (!Target) {
            Result.missing_ = Saved;
            Target = nearest(Areas, Source.isValid() ? Source.center() : Frame.center());
            if (Target && Saved.work_.area_.isValid())
                Frame.translate(Target->area_.topLeft() - Saved.work_.area_.topLeft());
        }
    } else {
        Target = nearest(Areas, Source.center());
        Frame.translate(32, 32);
    }
    if (Target) Result.visible_ = {fit(Frame, Target->area_), *Target};
    return Result;
}
}
