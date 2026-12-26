#pragma once

/// 공통 라이브러리
#include "commonLibs/remote/wire/protocol.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCryptographicHash>

namespace hc::remote::peer
{
struct Path
{
    int root_ = -1;
    QStringList segments_, hops_;
    QByteArray expected_;
    QCborMap Fields() const;
    static std::optional<Path> Parse(const QCborMap& Fields);
};

struct JobSpec
{
    QString operationId_, op_;
    QList<Path> sources_;
    std::optional<Path> destination_;
    QCborMap options_; // keys 6..18 of the v1 map
    QByteArray digest_;
    bool Valid() const;
    static std::optional<JobSpec> Parse(const QByteArray& Body);
};

class Batches final
{
public:
    bool Append(int Number, const QByteArray& Body);
    std::optional<JobSpec> Finish(const QByteArray& Header, int Count, const QByteArray& Hash);
private:
    QList<Path> paths_;
    QCryptographicHash hash_{QCryptographicHash::Sha256};
    int next_ = 0;
    qsizetype bytes_ = 0;
    bool closed_ = false;
};
}
