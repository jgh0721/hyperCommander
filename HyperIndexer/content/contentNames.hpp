#pragma once

/// 선언 헤더파일들
#include "contentIndex.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <memory>
#include <QHash>

namespace hc::index
{
    struct VolumeView;
    // 일괄 순위에서 후보 행을 찾는 방법. Auto는 후보 수로 고르고, 나머지는 두 길이 같은 순서를 내는지 시험·실측할 때 쓴다.
    //  Lookup: 후보마다 파일 키로 이름 색인 행을 찾는다(키 정렬 배열 이분 탐색) — 후보가 적을 때.
    //  Scan:   이름 색인 행을 처음부터 훑어 후보인 행을 표시한다 — 후보가 많을 때.
    enum class ContentRankPath { Auto, Lookup, Scan };
    // 이름 색인 스냅샷 하나를 본문 색인이 쓰는 이름 원본으로 감싼다(경로·순회·정렬 순위). 바뀌지 않는 뷰를 붙잡는다.
    std::shared_ptr<const ContentNames> ContentNamesOf(const std::shared_ptr<const VolumeView>& View, ContentRankPath Path = ContentRankPath::Auto);
    // Used only while a full rebuild is pending. The current file paths can
    // include directories that have yet to enter the public name snapshot.
    std::shared_ptr<const ContentNames> ContentNamesOf(const std::shared_ptr<const VolumeView>& View,
        QHash<FileKey, std::optional<SearchRow>> Files);
}
