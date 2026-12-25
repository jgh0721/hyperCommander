#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QCborMap>
#include <QObject>

namespace hc::remote::peer
{
// Monotonic time since receiving the update notice, in milliseconds.
constexpr quint64 RetryDelay(quint64 Elapsed)
{
    return Elapsed < 600000 ? 2000 : 30000;
}

struct UpdateBand
{
    bool visible_ = false, late_ = false;
    QString title_, detail_;
    bool Apply(const QCborMap& Event, const QString& Name)
    {
        auto Kind = Event.value(1).toString();
        if (Kind == "peer.reconnected") { *this = {}; return true; }
        if (Kind != "peer.updating" && Kind != "peer.delayed") return false;
        visible_ = true;
        late_ = Kind == "peer.delayed";
        title_ = late_ ? QObject::tr("%1의 업데이트가 끝나지 않았습니다").arg(Name)
            : QObject::tr("%1의 HyperCommander를 업데이트하는 중입니다").arg(Name);
        detail_ = late_ ? QObject::tr("30초마다 다시 연결을 시도합니다.")
            : QObject::tr("끝나면 자동으로 다시 연결합니다. 그동안 추가한 작업은 연결된 뒤 시작합니다.");
        return true;
    }
};
}
