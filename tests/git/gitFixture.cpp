#include "gitFixture.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

namespace hc::test
{
    void IsolateGit()
    {
        // 상위 프로세스가 고른 오브젝트·인덱스·공통 폴더로 시험 파일이 새지 않게 한다.
        for( const auto& Key : QProcessEnvironment::systemEnvironment().keys() )
            if( Key.startsWith( "GIT_", Qt::CaseInsensitive ) ) qunsetenv( Key.toLocal8Bit().constData() );
        qputenv( "GIT_CONFIG_GLOBAL", "NUL" );
        qputenv( "GIT_CONFIG_NOSYSTEM", "1" );
        qputenv( "GIT_TERMINAL_PROMPT", "0" );
        qputenv( "GCM_INTERACTIVE", "never" );
    }

    QString GitProgram()
    {
        static const QString Path = [] {
            const auto Chosen = qEnvironmentVariable( "HC_TEST_GIT" );
            if( !Chosen.isEmpty() ) return Chosen;
            for( const auto& Candidate : { qEnvironmentVariable( "ProgramFiles" ) + "/Git/cmd/git.exe", QStandardPaths::findExecutable( "git" ) } )
                if( QFileInfo( Candidate ).isFile() ) return Candidate;
            qFatal( "git.exe not found; set HC_TEST_GIT" );
            return QString();
        }();
        return Path;
    }

    QByteArray RunGit( const QString& Directory, const QStringList& Arguments, const QByteArray& Input )
    {
        QProcess Process;
        Process.setWorkingDirectory( Directory );
        Process.start( GitProgram(), QStringList{ "-c", "user.name=HC", "-c", "user.email=hc@example.invalid", "-c", "commit.gpgsign=false", "-c", "gc.auto=0",
            "-c", "core.autocrlf=false", "-c", "init.defaultBranch=main", "-c", "protocol.file.allow=always" } + Arguments );
        if( !Input.isEmpty() ) Process.write( Input );
        Process.closeWriteChannel();
        if( !Process.waitForFinished( 60000 ) || Process.exitStatus() != QProcess::NormalExit || Process.exitCode() != 0 )
            qFatal( "git %s failed: %s", qPrintable( Arguments.join( ' ' ) ), Process.readAllStandardError().constData() );
        return Process.readAllStandardOutput();
    }

    void WriteFile( const QString& Path, const QByteArray& Bytes )
    {
        QDir().mkpath( QFileInfo( Path ).absolutePath() );
        QFile File( Path );
        if( !File.open( QIODevice::WriteOnly ) || File.write( Bytes ) != Bytes.size() ) qFatal( "cannot write %s", qPrintable( Path ) );
    }

    QByteArray Commit( const QString& Repository, const QString& Subject, const int Index, const QString& Author )
    {
        const auto When = QDateTime( QDate( 2026, 6, 1 ), QTime( 9, 0 ), QTimeZone::UTC ).addDays( Index ).toString( Qt::ISODate ).toUtf8();
        qputenv( "GIT_AUTHOR_DATE", When ); qputenv( "GIT_COMMITTER_DATE", When );
        RunGit( Repository, { "add", "-A" } );
        RunGit( Repository, { "commit", "--allow-empty", "-q", "--author", Author + " <author@example.invalid>", "-m", Subject } );
        qunsetenv( "GIT_AUTHOR_DATE" ); qunsetenv( "GIT_COMMITTER_DATE" );
        return RunGit( Repository, { "rev-parse", "HEAD" } ).trimmed();
    }
}
