#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QCryptographicHash>
#include <QFile>
#include <QMap>
#include <QMutex>
#include <QScopeGuard>
#include <QStringList>

namespace hc::remote::admin
{
// UAC approves the exact policy bytes produced by the invoking HC.
inline QString PolicyDigest(const QByteArray& Bytes)
{
    return QString::fromLatin1(QCryptographicHash::hash(Bytes, QCryptographicHash::Sha256).toHex());
}

// Read once and verify the whole batch before creating any service state.
inline QList<QByteArray> ReadPolicies(const QStringList& Pairs)
{
    QList<QByteArray> Result;
    if (Pairs.isEmpty() || Pairs.size() > 128 || (Pairs.size() & 1)) return {};
    for (qsizetype I = 0; I < Pairs.size(); I += 2) {
        QFile File(Pairs[I]);
        if (!File.open(QIODevice::ReadOnly)) return {};
        auto Bytes = File.read(65537);
        if (Bytes.isEmpty() || Bytes.size() > 65536 || File.error() != QFile::NoError
            || !File.atEnd() || PolicyDigest(Bytes) != Pairs[I + 1]) return {};
        Result.append(std::move(Bytes));
    }
    return Result;
}

// The maintenance lock is held throughout. Never undo an existing enrollment.
template<typename Add, typename Remove>
bool StorePolicies(const QMap<QByteArray, QByteArray>& Records, Add Write, Remove Undo)
{
    if (Records.isEmpty()) return false;
    auto It = Records.cbegin();
    auto Abort = qScopeGuard([&] { while (It != Records.cbegin()) Undo((--It).key()); });
    for (; It != Records.cend(); ++It) if (!Write(It.key(), It.value())) return false;
    Abort.dismiss();
    return true;
}

// Requests arriving within the interval still receive a normal acknowledgment.
class Notices final
{
public:
    bool Allow(const QByteArray& Peer, quint64 Now)
    {
        QMutexLocker Lock(&mutex_);
        if (next_.value(Peer) > Now) return false;
        next_.insert(Peer, Now + 30000);
        return true;
    }
private:
    QMutex mutex_;
    QMap<QByteArray, quint64> next_;
};
}
