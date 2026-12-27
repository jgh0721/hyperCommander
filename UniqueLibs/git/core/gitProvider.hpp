#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitLocation.hpp"
#include "gitRepository.hpp"

/// 공통 라이브러리
#include "commonLibs/storage/storage.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

/// 커밋 하나를 읽기 전용 폴더로 보이는 공급자. 목록 · 보기 · 복사 · 압축이 모두 이것으로 읽는다.
///
/// - ResourceId.key_ = git:// 주소, revision_ = 내용 번호와 종류. 커밋은 바뀌지 않으므로 Persistent.
/// - 심볼릭 링크는 대상 글을 내용으로 하는 파일, 서브모듈은 열 수 없는 항목( code::Submodule )으로 보인다.
/// - Windows에서 쓸 수 없는 이름도 목록에는 그대로 보이고, 꺼낼 때만 건너뛴다.
/// - 부분 복제에서 받지 않은 내용은 크기를 모르며 열면 code::ObjectMissing.
/// - modifiedUtcMs_ 는 extractDate 설정을 따른다. 목록에서는 아는 만큼 채우고, 복사 계획을 세울 때( freshEnumerationMetadata_ )는 다 찾을 때까지 기다린다.
namespace hc::git
{
    struct ProviderOptions
    {
        enum class Date { LastChange, Commit, Now } date_ = Date::LastChange;
        bool                filtered_ = false;      // 작업 폴더에 꺼낼 때처럼 변환
        /// 커밋 전체 대신 이 경로들만 보인다( 달라진 파일만 꺼낼 때 ). 비어 있으면 전체.
        QList<RepoPath>     only_;
    };
    [[nodiscard]] std::shared_ptr<storage::IStorageProvider> MakeProvider( std::shared_ptr<Repository> Repository, const ObjectId& Commit, ProviderOptions Options = {} );
}
