#include "stdafx.h"
#include "gitDistribution.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::runtime
{
    // 시험 실행 파일은 이 번역 단위 대신 로컬 서버용 배포 목록을 링크한다.
    const Distribution& Package( Part Which ) { return Which == Part::Git ? MinGit : Lfs; }
}
