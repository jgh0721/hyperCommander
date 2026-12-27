#include "stdafx.h"
#include "gitTypes.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git
{
    QString DisplayPath( const RepoPath& Path )
    {
        if( Path.isValidUtf8() ) return QString::fromUtf8( Path );
        return QString::fromLatin1( Path.toPercentEncoding( "/" ) );
    }

    QString ShortId( const ObjectId& Id ) { return QString::fromLatin1( Id.first( std::min<qsizetype>( 7, Id.size() ) ) ); }
}
