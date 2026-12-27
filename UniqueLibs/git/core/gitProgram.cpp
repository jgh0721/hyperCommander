#include "stdafx.h"
#include "gitProgram.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitProcess.hpp"
#include "gitInternal.hpp"
#include "../runtime/gitRuntime.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git
{
    QVersionNumber MinimumVersion()
    {
        // Git 2.36의 cat-file --batch-command만으로는 부분 복제에서 자동 접속을 막을 수 없다.
        // 2.45부터 --no-lazy-fetch가 있으므로 그 이전 버전은 조회 전에 건너뛴다.
        // https://github.com/git/git/blob/v2.45.0/Documentation/RelNotes/2.45.0.txt
        return { 2, 45, 0 };
    }

    namespace
    {
        QMutex CacheLock;
        std::optional<ProgramLookup> Cache;
        QString CacheKey;
        QList<QFileInfo> Watched;
        quint64 Generation = 0;

        QStringList searchPath()
        {
            QStringList Dirs;
            for( auto Item : qEnvironmentVariable( "PATH" ).split( ';', Qt::SkipEmptyParts ) ) {
                Item = QDir::fromNativeSeparators( Item.remove( '"' ).trimmed() );
                if( QDir::isAbsolutePath( Item ) && !Item.startsWith( "//" ) &&
                    Item.size() > 2 && Item[1] == ':' && Item[2] == '/' && QDir( Item ) != QDir::current() )
                    Dirs << QDir::cleanPath( Item );
            }
            return Dirs;
        }

        QString executable( QString File )
        {
            if( !QDir::isAbsolutePath( File ) ) return {};
            File = QDir::cleanPath( File );
            const auto Dir = QFileInfo( File ).absolutePath();
            // Scoop의 shim과 .cmd 자체를 실행하지 않고 설치 대상만 읽는다.
            QFile Shim( Dir + "/git.shim" );
            if( Shim.open( QIODevice::ReadOnly ) ) {
                const auto Line = QString::fromUtf8( Shim.readLine( 8192 ) ).trimmed();
                const auto Target = QDir::fromNativeSeparators( Line.section( '=', 1 ).trimmed().remove( '"' ) );
                if( QDir::isAbsolutePath( Target ) && Target.endsWith( "/git.exe", Qt::CaseInsensitive ) )
                    File = Target;
                else return {};
            }
            if( File.endsWith( ".cmd", Qt::CaseInsensitive ) ) {
                for( const auto& Path : { Dir + "/git.exe", Dir + "/../cmd/git.exe", Dir + "/../apps/git/current/cmd/git.exe" } )
                    if( QFileInfo( Path ).isFile() ) return QDir::cleanPath( Path );
                // 절대 경로로 바로 넘기는 래퍼만 인식한다. 임의 명령이나 변수 확장은 실행하지 않는다.
                QFile Script( File );
                if( Script.open( QIODevice::ReadOnly ) ) {
                    static const QRegularExpression Target( R"hc("([A-Za-z]:[\\/][^"%\r\n]+[\\/]git\.exe)")hc",
                                                              QRegularExpression::CaseInsensitiveOption );
                    const auto Match = Target.match( QString::fromUtf8( Script.read( 16384 ) ) );
                    if( Match.hasMatch() && QFileInfo( Match.captured( 1 ) ).isFile() )
                        return QDir::cleanPath( Match.captured( 1 ) );
                }
                return {};
            }
            if( File.endsWith( "/bin/git.exe", Qt::CaseInsensitive ) ) {
                const auto Root = QFileInfo( File ).absolutePath();
                for( const auto& Path : { Root + "/../cmd/git.exe", Root + "/../../cmd/git.exe" } )
                    if( QFileInfo( Path ).isFile() ) return QDir::cleanPath( Path );
            }
            return File.endsWith( ".exe", Qt::CaseInsensitive ) && QFileInfo( File ).isFile() ? File : QString();
        }

    }

    QString bundledLfs( const QString& Git, const QStringList& Dirs, const QString& Fallback )
    {
        const auto Dir = QFileInfo( Git ).absolutePath();
        const QStringList Places{ Dir, Dir + "/../ucrt64/bin", Dir + "/../ucrt64/libexec/git-core",
                                 Dir + "/../mingw64/bin", Dir + "/../mingw64/libexec/git-core", Dir + "/../bin" };
        for( const auto& Folder : Places + Dirs ) {
            const auto Path = Folder + "/git-lfs.exe";
            if( QFileInfo( Path ).isFile() ) return QDir::cleanPath( Path );
        }
        return Fallback;
    }

    std::optional<ProgramLookup> KnownProgram()
    {
        QMutexLocker Guard( &CacheLock );
        return Cache;
    }

    void ForgetProgram()
    {
        QMutexLocker Guard( &CacheLock );
        ++Generation;
        Cache.reset();
    }

    ProgramLookup FindProgram( const QJsonObject& Settings, const OperationContext& Context )
    {
        const auto Chosen = Settings["program"].toString() == "path" ? Settings["programPath"].toString() : QString();
        const auto Key = Chosen + '\n' + qEnvironmentVariable( "PATH" ) + '\n' + qEnvironmentVariable( "HC_GIT_RUNTIME_DIR" );
        quint64 Ticket;
        {
            QMutexLocker Guard( &CacheLock );
            if( Cache && CacheKey == Key && Cache->program_.Usable() &&
                std::all_of( Watched.cbegin(), Watched.cend(), []( const QFileInfo& Before ) {
                    const QFileInfo Now( Before.filePath() );
                    return Before.lastModified() == Now.lastModified() && Before.size() == Now.size();
                } ) ) return *Cache;
            Ticket = Generation;
        }

        const auto Dirs = searchPath();
        const auto Runtime = InstalledRuntime();
        QList<QPair<QString, ProgramSource>> Choices;
        auto Add = [&]( const QString& Name, ProgramSource Source = ProgramSource::Installed ) {
            if( !Name.isEmpty() ) Choices.append( { Name, Source } );
        };
        Add( Chosen, ProgramSource::Chosen );
        // QSettings는 없는 키를 만들 수 있어 읽기 전용 API로만 확인한다.
        for( const auto Hive : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER } )
            for( DWORD View : { RRF_SUBKEY_WOW6464KEY, RRF_SUBKEY_WOW6432KEY } ) {
                wchar_t Root[32768]{};
                DWORD Bytes = sizeof Root;
                if( RegGetValueW( Hive, L"SOFTWARE\\GitForWindows", L"InstallPath", RRF_RT_REG_SZ | View,
                                  nullptr, Root, &Bytes ) == ERROR_SUCCESS )
                    Add( QString::fromWCharArray( Root ) + "/cmd/git.exe" );
            }
        Add( qEnvironmentVariable( "ProgramFiles" ) + "/Git/cmd/git.exe" );
        Add( qEnvironmentVariable( "LOCALAPPDATA" ) + "/Programs/Git/cmd/git.exe" );
        for( const auto& Folder : Dirs ) {
            Add( Folder + "/git.exe" );
            if( QFileInfo( Folder + "/git.cmd" ).isFile() ) Add( Folder + "/git.cmd" );
        }
        Add( Runtime.git_, ProgramSource::Downloaded );
        QSet<QString> Tried;
        ProgramLookup Found;
        QList<QFileInfo> Files;
        for( const auto& [Name, Source] : std::as_const( Choices ) ) {
            if( Context.Check( {} ) ) return {};
            const auto Path = executable( Name );
            if( Path.isEmpty() || Tried.contains( Path.toCaseFolded() ) ) continue;
            Tried.insert( Path.toCaseFolded() );
            Files.emplaceBack( Path );
            Program Candidate{ Source, Path };
            auto Probe = Context;
            Probe.deadline_ = std::min( Probe.deadline_, std::chrono::steady_clock::now() + std::chrono::seconds( 10 ) );
            auto Output = RunGit( Candidate, Invocation{ { "--version" }, QFileInfo( Path ).absolutePath() }, Probe );
            if( !Output.HasValue() || !Output.Value().startsWith( "git version " ) ) continue;
            Candidate.version_ = QVersionNumber::fromString( QString::fromLatin1( Output.Value().mid( 12 ) ) );
            if( Candidate.version_ < MinimumVersion() ) {
                if( Found.skippedPath_.isEmpty() ) {
                    Found.skippedPath_ = Path;
                    Found.skippedVersion_ = Candidate.version_;
                }
                continue;
            }
            Candidate.lfsPath_ = bundledLfs( Path, Dirs, Runtime.lfs_ );
            if( !Candidate.lfsPath_.isEmpty() ) Files.emplaceBack( Candidate.lfsPath_ );
            Found.program_ = Candidate;
            break;
        }
        for( auto& File : Files ) File.stat();
        QMutexLocker Guard( &CacheLock );
        if( Ticket == Generation && !Context.Check( {} ) ) {
            Cache = Found;
            CacheKey = Key;
            Watched = Files;
        }
        return Found;
    }
}
