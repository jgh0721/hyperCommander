#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitTypes.hpp"

/// 공통 라이브러리
#include "commonLibs/storage/storage.hpp"

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <optional>

/// 커밋 폴더의 주소: git://<저장소 UUID>/commit/<전체 번호>/<경로>
/// LocatorKind::Plugin 의 root_ 에 그대로 둔다. 경로의 각 이름은 바이트를 %XX로 적고, 폴더는 '/'로 끝난다.
/// 저장소가 옮겨져도 UUID는 그대로이고, 실제 위치는 RepositoryRegistry 가 안다.
namespace hc::git
{
    struct Location
    {
        QString             repository_;            // UUID( 중괄호 없음 )
        ObjectId            commit_;
        RepoPath            path_;
        bool                folder_ = true;
        bool operator==( const Location& ) const = default;
    };
    [[nodiscard]] bool IsGit( QStringView Text );                       // "git://" 로 시작
    [[nodiscard]] bool IsGit( const storage::Locator& At );
    [[nodiscard]] std::optional<Location> ParseLocation( QStringView Text );
    [[nodiscard]] std::optional<Location> ParseLocation( const storage::Locator& At );
    [[nodiscard]] QString Address( const Location& At );
    [[nodiscard]] storage::Locator ToLocator( const Location& At );
    [[nodiscard]] std::optional<Location> ParentOf( const Location& At );       // 맨 위면 값이 없다
    [[nodiscard]] Location ChildOf( const Location& At, const QByteArray& Name, bool Folder );
}
