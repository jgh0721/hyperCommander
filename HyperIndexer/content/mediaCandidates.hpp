#pragma once
#include <QStringView>
#include <QByteArrayView>

namespace hc::index::content
{
    quint32 MediaFormat(QStringView Leaf);
    bool MediaCandidate(QByteArrayView Leaf, quint32 Attributes);
}
