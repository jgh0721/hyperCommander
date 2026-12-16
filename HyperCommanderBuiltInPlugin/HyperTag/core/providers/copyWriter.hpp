#pragma once
#include "../tagPatch.hpp"
#include <QJsonObject>

namespace hc::tag
{
    bool WriteMetadata(HANDLE File, const QJsonObject& Edit);
}
