#include "stdafx.h"
#include "trustDialog.hpp"

/// 모듈
#include "UniqueLibs/git/runtime/gitRuntime.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
bool OfferLfs( QWidget* Parent, const QString& Repository, int Files )
{
    const auto Policy = Settings()["acquire"].toString();
    const auto& Info = PartInfo( Part::Lfs );
    if( Policy == "never" ) return false;
    if( Policy != "auto" && !setup::Ask( Parent, QObject::tr( "이 저장소에는 Git LFS가 필요합니다" ),
            QObject::tr( "%1 · 큰 파일 %2개를 LFS로 저장함" ).arg( Repository ).arg( Files ),
            QObject::tr( "Git LFS %1(%2 MB)을 HyperCommander 전용으로 내려받습니다.\n설치된 Git은 바꾸지 않습니다." )
                .arg( QString::fromLatin1( Info.version_ ), QString::number( Info.bytes_ / 1e6, 'f', 1 ) ),
            QObject::tr( "나중에(&L)" ), QObject::tr( "내려받기(&G)" ), setup::Prompt::Lfs ) ) return false;
    RuntimeInstaller::Shared().Install( { Part::Lfs } );
    return true;
}
}
