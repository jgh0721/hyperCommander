#include "stdafx.h"
#include "gitLocation.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitInternal.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git
{
    bool IsGit( QStringView Text ) { return Text.startsWith( u"git://", Qt::CaseInsensitive ); }

    bool IsGit( const storage::Locator& At )
    {
        return At.kind_ == storage::LocatorKind::Plugin && At.nesting_.empty() && IsGit( QString::fromStdString( At.root_ ) );
    }

    std::optional<Location> ParseLocation( QStringView Text )
    {
        if( !IsGit( Text ) ) return {};
        auto Rest = Text.sliced( 6 );
        if( Rest.size() < 36 + 8 + 40 || Rest.mid( 36, 8 ) != u"/commit/" ) return {};
        const QUuid Id( Rest.first( 36 ) );
        if( Id.isNull() ) return {};
        Rest = Rest.sliced( 44 );
        const auto Slash = Rest.indexOf( '/' );
        if( Slash != 40 && Slash != 64 ) return {};
        Location Value{ Id.toString( QUuid::WithoutBraces ), Rest.first( Slash ).toLatin1().toLower() };
        if( !hexId( Value.commit_ ) ) return {};
        Rest = Rest.sliced( Slash + 1 );
        Value.folder_ = Rest.isEmpty() || Rest.endsWith( '/' );
        if( Rest.endsWith( '/' ) ) {
            if( Rest.size() == 1 ) return {};
            Rest.chop( 1 );
        }
        auto Encoded = Rest.toUtf8();
        for( qsizetype I = 0; I < Encoded.size(); ++I ) {
            if( Encoded[I] != '%' ) continue;
            const auto Pair = Encoded.mid( I + 1, 2 ).toLower();
            if( Pair.size() != 2 || !hexId( Pair ) || Pair == "2f" ) return {};
            I += 2;
        }
        Value.path_ = QByteArray::fromPercentEncoding( Encoded );
        if( !validPath( Value.path_ ) ) return {};
        return Value;
    }

    std::optional<Location> ParseLocation( const storage::Locator& At )
    {
        if( !IsGit( At ) || !QByteArrayView( At.root_ ).isValidUtf8() ) return {};
        return ParseLocation( QString::fromStdString( At.root_ ) );
    }

    QString Address( const Location& At )
    {
        QString Result = "git://" + At.repository_ + "/commit/" + QString::fromLatin1( At.commit_ ) + '/';
        if( !At.path_.isEmpty() ) {
            Result += QString::fromLatin1( At.path_.toPercentEncoding( "/" ) );
            if( At.folder_ ) Result += '/';
        }
        return Result;
    }

    storage::Locator ToLocator( const Location& At )
    {
        return { storage::LocatorKind::Plugin, Address( At ).toStdString() };
    }

    std::optional<Location> ParentOf( const Location& At )
    {
        if( At.path_.isEmpty() ) return {};
        auto Value = At;
        Value.path_.truncate( std::max<qsizetype>( 0, At.path_.lastIndexOf( '/' ) ) );
        Value.folder_ = true;
        return Value;
    }

    Location ChildOf( const Location& At, const QByteArray& Name, bool Folder )
    {
        return { At.repository_, At.commit_, At.path_.isEmpty() ? Name : At.path_ + '/' + Name, Folder };
    }
}
