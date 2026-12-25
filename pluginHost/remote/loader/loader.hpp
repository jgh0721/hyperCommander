#pragma once
#include "HyperCommanderBuiltInPlugin/HyperSsh/api.h"
#include <QString>
namespace hc::remote
{
    bool ManifestValid(const QByteArray &Bytes);
    const HcSshApi *LoadEngine();
} // namespace hc::remote
