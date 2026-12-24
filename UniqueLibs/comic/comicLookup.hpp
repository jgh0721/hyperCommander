#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
#include "comicFinder.hpp"
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

namespace hc::comic
{
    // The lookup over the online services of the tags: their keys, limits and cache.
    class OnlineLookup final : public LookupPort
    {
    public:
        // Folder of the settings, days a reply is kept.
        OnlineLookup(QString Config, std::function<int()> Days);
        bool Ready(Service Id) const override;
        void Request(Service Id, const QString& Path, bool Image, QObject* Owner, Handler Done) override;
        void Cancel(QObject* Owner) override;
    private:
        QString config_;
        std::function<int()> days_;
    };
}
