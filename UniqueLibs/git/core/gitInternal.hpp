#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitTypes.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

namespace hc::git
{
    bool localGitPath( const QString& Path );
    bool gitHome( const QString& Path );
    QString physicalPath( const QString& Path );
    QString bundledLfs( const QString& Git, const QStringList& Dirs, const QString& Fallback );

    class SizedStream : public storage::IReadStream
    {
    public:
        virtual qint64 Size() const = 0;
    };

    inline storage::Error failure( const char* Code = code::Failed, storage::ErrorCategory Category = storage::ErrorCategory::Unavailable,
                                   const QString& Path = {}, const QString& Detail = {} )
    {
        return { Category, Code, { "git" }, {}, false, Detail.toStdString(), Path.toStdString() };
    }

    inline std::optional<storage::Error> stopped( const OperationContext& Context )
    {
        auto Error = Context.CheckOrWait( { "git" } );
        if( Error && Error->category_ != storage::ErrorCategory::Cancelled ) Error->code_ = code::TimedOut;
        return Error;
    }

    inline bool hexId( QByteArrayView Id )
    {
        return !Id.empty() && std::all_of( Id.begin(), Id.end(), []( char C ) {
            return ( C >= '0' && C <= '9' ) || ( C >= 'a' && C <= 'f' );
        } );
    }

    inline bool validPath( const RepoPath& Path )
    {
        if( Path.contains( '\0' ) ) return false;
        if( Path.isEmpty() ) return true;
        for( const auto& Part : Path.split( '/' ) )
            if( Part.isEmpty() || Part == "." || Part == ".." ) return false;
        return true;
    }
}
