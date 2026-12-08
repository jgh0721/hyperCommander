#pragma once
#include <QString>
#include <QByteArray>
#include <atomic>

namespace hc::index
{
    bool DocumentFormat(const QString& Extension);
    QString ExtractDocument(const QString& Extension, const QByteArray& Bytes, const std::atomic_bool& Stop);
    int RunExtract(quintptr Section, quint32 InputSize, const QString& Extension);
}
