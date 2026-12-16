#include "stdafx.h"
#include "tagHostPool.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
#include "commonLibs/meta/metaJson.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY(lcTagHostPool, "hc.TagHostPool")

namespace hc::meta
{
    void TagHostPool::RecordDeath()
    {
        QMutexLocker Lock(&mutex_);
        deaths_.append(options_.now_());
    }

    bool TagHostPool::Allowed(const FileKey& Key, bool Died)
    {
        auto Identity = FileJson(Key);
        if (!Key.fileId_.isEmpty()) Identity.remove("path");
        const auto Token = QJsonDocument(Identity).toJson(QJsonDocument::Compact);
        QMutexLocker Lock(&mutex_);
        const auto Now = options_.now_();
        while (!deaths_.isEmpty() && deaths_.first() <= Now - 60) deaths_.removeFirst();
        auto It = files_.find(Token);
        if (It != files_.end() && It->second <= Now - 7*86400) {
            files_.erase(It);
            It = files_.end();
        }
        if (!Died) return deaths_.size() <= 3 && (It == files_.end() || It->first < 2);
        if (files_.size() >= 4096)
            files_.removeIf([&](const auto& V) { return V.value().second <= Now - 7*86400; });
        auto& Entry = files_[Token];
        ++Entry.first;
        Entry.second = Now;
        return Entry.first < 2;
    }
}
