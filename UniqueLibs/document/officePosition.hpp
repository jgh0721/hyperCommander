#pragma once
#include <QJsonObject>

namespace hc::document
{
    /// Office 미리 보기의 위치는 보이는 시트, 쪽, 슬라이드 순서로 1부터 센다.
    inline bool IsOfficePosition(const QJsonObject& Position)
    {
        const int Current = Position["current"].toInt();
        const int Total = Position["total"].toInt();
        return Position.size() == 2 && Current > 0 && Current <= Total;
    }
}
