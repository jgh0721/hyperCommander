#pragma once

// 본문 색인 시험 훅. BUILD_TESTING 빌드(HC_CONTENT_TEST_HOOKS)에서만 정의되며 제품 코드는 이 헤더를 쓰지 않는다.
// 파일을 실제로 만들지 않고 많은 행(20만 개 이상)을 시험하거나, 파일 열기 횟수를 세거나, 구축 도중 멈춘 상태를 만든다.

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArray>
#include <QString>
#include <functional>
#include <optional>

namespace hc::index::testing
{
    // 경로의 내용을 대신 준다. nullopt를 돌려주면 실제 파일을 읽는다. 빈 함수로 끈다.
    using ContentReader = std::function<std::optional<QByteArray>(const QString& Path)>;
    void SetContentReader(ContentReader Reader);
    // 본문 쪽이 파일 하나를 읽으려 할 때마다(실제 읽기든 대체 읽기든) 부른다.
    void SetContentReadObserver(std::function<void(const QString& Path)> Observer);
    // 최초 구축에서 이만큼 처리한 뒤 델타를 커밋하고 기본 파일을 만들지 않은 채 멈춘다(중간 종료 흉내). 0이면 끈다.
    void SetContentBuildStopAfter(qint64 Files);
    // 갱신 모드 저장소의 커밋 주기(초). 0이면 제품 값(30 s). 커밋·병합이 시험 시간 안에 일어나게 한다.
    // 음수면 타이머(주기 커밋·유휴 병합)를 끈다. 이미 만든 큰 색인을 다시 열어 재는 실측이 병합과 겹치지 않게 한다.
    void SetContentCommitSeconds(int Seconds);
}
