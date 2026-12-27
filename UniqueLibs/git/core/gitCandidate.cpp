#include "stdafx.h"
#include "gitRepository.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitInternal.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <Aclapi.h>
#include <sddl.h>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git
{
    bool localGitPath( const QString& Path )
    {
        // cleanPath, QFileInfo보다 먼저 원문을 검사한다. 장치 경로의 접두사가 없어질 수 있다.
        auto Name = Path;
        Name.replace( '\\', '/' );
        if( Name.isEmpty() || Name.startsWith( '/' ) || Name.contains( '\0' ) ) return false;
        if( !Name.contains( ':' ) ) return true;
        if( Name.size() < 3 || Name[1] != ':' || Name[2] != '/' || Name.indexOf( ':', 2 ) >= 0 ) return false;
        const auto Root = QDir::toNativeSeparators( Name.first( 3 ) ).toStdWString();
        const auto Type = GetDriveTypeW( Root.c_str() );
        return Type == DRIVE_FIXED || Type == DRIVE_REMOVABLE || Type == DRIVE_RAMDISK || Type == DRIVE_CDROM;
    }

    bool gitHome( const QString& Path )
    {
        auto Home = qEnvironmentVariable( "HOME" );
        if( Home.isEmpty() ) Home = qEnvironmentVariable( "USERPROFILE" );
        return !Home.isEmpty() && Path.compare( QDir::cleanPath( QDir::fromNativeSeparators( Home ) ), Qt::CaseInsensitive ) == 0;
    }

    QString physicalPath( const QString& Path )
    {
        const auto Native = QDir::toNativeSeparators( Path ).toStdWString();
        HANDLE File = CreateFileW( Native.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr );
        if( File == INVALID_HANDLE_VALUE ) return {};
        auto Close = qScopeGuard( [&] { CloseHandle( File ); } );
        std::wstring Buffer( 32768, 0 );
        const auto Length = GetFinalPathNameByHandleW( File, Buffer.data(), DWORD( Buffer.size() ), FILE_NAME_NORMALIZED );
        if( !Length || Length >= Buffer.size() ) return {};
        auto Final = QString::fromWCharArray( Buffer.data(), Length );
        if( Final.startsWith( "\\\\?\\UNC\\", Qt::CaseInsensitive ) ) Final = "\\\\" + Final.mid( 8 );
        else if( Final.startsWith( "\\\\?\\" ) ) Final.remove( 0, 4 );
        return QDir::fromNativeSeparators( Final );
    }

    namespace
    {
        QByteArray firstLine( const QString& Path )
        {
            QFile File( Path );
            if( !File.open( QIODevice::ReadOnly ) ) return {};
            auto Data = File.readLine( 32768 );
            while( Data.endsWith( '\n' ) || Data.endsWith( '\r' ) ) Data.chop( 1 );
            return Data;
        }

        // Git for Windows compat/mingw.c의 is_path_owned_by_current_sid와 같은 판정이다.
        // 제한 토큰일 때 Administrators 소유 파일은 연결된 토큰의 그룹도 확인한다.
        bool owned( const QString& Path, QString& Name )
        {
            if( gitHome( Path ) ) return true;
            auto Native = QDir::toNativeSeparators( Path ).toStdWString();
            PSID Owner = nullptr;
            PSECURITY_DESCRIPTOR Descriptor = nullptr;
            if( GetNamedSecurityInfoW( Native.data(), SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                                       &Owner, nullptr, nullptr, nullptr, &Descriptor ) != ERROR_SUCCESS ) return false;
            auto Free = qScopeGuard( [&] { LocalFree( Descriptor ); } );
            if( !Owner || !IsValidSid( Owner ) ) return false;
            HANDLE Token{};
            if( !OpenProcessToken( GetCurrentProcess(), TOKEN_QUERY, &Token ) ) return false;
            auto Close = qScopeGuard( [&] { CloseHandle( Token ); } );
            DWORD Size;
            alignas( TOKEN_USER ) BYTE User[sizeof( TOKEN_USER ) + SECURITY_MAX_SID_SIZE];
            if( GetTokenInformation( Token, TokenUser, User, sizeof User, &Size )
                && EqualSid( Owner, reinterpret_cast<TOKEN_USER*>( User )->User.Sid ) ) return true;
            if( IsWellKnownSid( Owner, WinBuiltinAdministratorsSid ) ) {
                BOOL Member = FALSE;
                if( CheckTokenMembership( nullptr, Owner, &Member ) && Member ) return true;
                TOKEN_ELEVATION_TYPE Type{};
                TOKEN_LINKED_TOKEN Linked{};
                if( GetTokenInformation( Token, TokenElevationType, &Type, sizeof Type, &Size ) && Type == TokenElevationTypeLimited
                    && GetTokenInformation( Token, TokenLinkedToken, &Linked, sizeof Linked, &Size ) ) {
                    const bool Allowed = CheckTokenMembership( Linked.LinkedToken, Owner, &Member ) && Member;
                    CloseHandle( Linked.LinkedToken );
                    if( Allowed ) return true;
                }
            }
            // 파일 시스템에 소유권이 없는 경우도 Git은 명시적 허용을 요구한다.
            // 계정명 조회가 도메인에 접속할 수 있어 자동 탐색에서는 SID를 표시한다.
            LPWSTR Sid{};
            if( ConvertSidToStringSidW( Owner, &Sid ) ) {
                Name = QString::fromWCharArray( Sid );
                LocalFree( Sid );
            }
            return false;
        }

        QString target( const QDir& Base, const QByteArray& Line, bool AllowRemote )
        {
            if( Line.isEmpty() || !Line.isValidUtf8() || Line.contains( '\0' ) ) return {};
            const auto Path = QString::fromUtf8( Line );
            if( !AllowRemote && !localGitPath( Path ) ) return {};
            return QDir::cleanPath( Base.absoluteFilePath( QDir::fromNativeSeparators( Path ) ) );
        }

        QString commonDir( const QString& Git, bool AllowRemote )
        {
            const auto Line = firstLine( Git + "/commondir" );
            return Line.isEmpty() ? Git : target( QDir( Git ), Line, AllowRemote );
        }
    }

    std::optional<Candidate> FindCandidate( const QString& Path, bool AllowRemote )
    {
        if( Path.isEmpty() || ( !AllowRemote && !localGitPath( Path ) ) || !QFileInfo::exists( Path ) ) return {};
        const QFileInfo Here( Path );
        QDir Folder( Here.isDir() ? Here.absoluteFilePath() : Here.absolutePath() );
        do {
            const auto Root = Folder.absolutePath();
            const QFileInfo Marker( Folder.filePath( ".git" ) );
            Candidate Value;
            if( Marker.isDir() || Marker.isFile() ) {
                Value.workTree_ = Root;
                Value.gitDirectory_ = Marker.absoluteFilePath();
                if( Marker.isFile() ) {
                    auto Line = firstLine( Value.gitDirectory_ );
                    if( !Line.startsWith( "gitdir: " ) || !Line.isValidUtf8() ) return {};
                    Value.gitDirectory_ = target( Folder, Line.mid( 8 ), AllowRemote );
                    if( Value.gitDirectory_.isEmpty() ) return {};
                }
            } else if( QFileInfo( Folder.filePath( "HEAD" ) ).isFile() && Folder.exists( "objects" ) && Folder.exists( "refs" ) ) {
                Value.gitDirectory_ = Root;
                Value.bare_ = true;
            } else continue;
            if( !QFileInfo( Value.gitDirectory_ + "/HEAD" ).isFile() || commonDir( Value.gitDirectory_, AllowRemote ).isEmpty() ) return {};
            Value.ownedByOther_ = ( Marker.isFile() && !owned( Marker.absoluteFilePath(), Value.ownerName_ ) )
                || ( !Value.bare_ && !owned( Root, Value.ownerName_ ) )
                || !owned( Value.gitDirectory_, Value.ownerName_ );
            return Value;
        } while( Folder.cdUp() );
        return {};
    }

    std::optional<HeadLabel> ReadHeadLabel( const Candidate& Candidate, bool AllowRemote )
    {
        if( !AllowRemote && !localGitPath( Candidate.gitDirectory_ ) ) return {};
        auto Head = firstLine( Candidate.gitDirectory_ + "/HEAD" );
        if( ( Head.size() == 40 || Head.size() == 64 ) && hexId( Head ) ) return HeadLabel{ ShortId( Head ), true };
        if( !Head.startsWith( "ref: refs/heads/" ) || Head == "ref: refs/heads/.invalid" ) return {};
        auto Ref = Head.mid( 5 );
        if( !validPath( Ref ) || Ref.contains( '\\' ) || Ref.contains( ':' ) ) return {};
        const auto Common = commonDir( Candidate.gitDirectory_, AllowRemote );
        if( Common.isEmpty() ) return {};
        bool Born = QFileInfo::exists( Common + '/' + QString::fromUtf8( Ref ) );
        if( !Born ) {
            QFile Packed( Common + "/packed-refs" );
            if( Packed.open( QIODevice::ReadOnly ) ) {
                const auto Suffix = ' ' + Ref;
                while( !Packed.atEnd() ) {
                    if( Packed.readLine( 32768 ).trimmed().endsWith( Suffix ) ) { Born = true; break; }
                }
            }
        }
        return HeadLabel{ DisplayPath( Ref.mid( 11 ) ), false, !Born };
    }
}
