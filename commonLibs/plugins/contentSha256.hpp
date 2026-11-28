#pragma once

#include "../win/cngSha256.hpp"
#include <QByteArray>

namespace hc::plugins {
class ContentSha256 final {
public:
    bool Add(const void* Data, ULONG Size) { return hash_.Add(Data, Size); }
    QByteArray Finish() {
        crypto::CngSha256::Digest Digest;
        if (!hash_.Finish(Digest)) return {};
        return QByteArray(reinterpret_cast<const char*>(Digest.data()), qsizetype(Digest.size()));
    }
private:
    crypto::CngSha256 hash_;
};
}
