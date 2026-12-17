#pragma once
#include <QString>
#include <stop_token>

namespace hc::tag { struct EngineApproval; }

namespace hc::tag::online
{
    enum class FingerprintEngine { Unavailable, Bundled, Replacement };
    struct FingerprintResult {
        QString code_;
        int duration_=0;
        FingerprintEngine engine_=FingerprintEngine::Unavailable;
        QByteArray LookupFields() const;
    };

    FingerprintEngine CheckFingerprintEngine(const EngineApproval& Approval);
    FingerprintResult Fingerprint(const QString& Path,std::stop_token Stop={});
}
