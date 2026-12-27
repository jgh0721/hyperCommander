#pragma once
#include <QByteArray>
#include <QString>
#include <QStringList>

/// 시험 저장소를 만드는 도구. 제품 코드를 쓰지 않고 git.exe를 직접 실행해, 제품이 읽은 결과를 따로 확인할 수 있게 한다.
namespace hc::test
{
    /// 사용자의 전역 · 시스템 Git 설정, 로그인, 자동 관리를 끊는다. 시험마다 맨 먼저 부른다.
    void IsolateGit();
    /// 시험에 쓸 git.exe. HC_TEST_GIT 이 있으면 그것, 없으면 설치된 것.
    [[nodiscard]] QString GitProgram();
    /// 실패하면 시험을 멈추도록 빈 값 대신 오류를 qFatal 로 알린다.
    QByteArray RunGit( const QString& Directory, const QStringList& Arguments, const QByteArray& Input = {} );
    void WriteFile( const QString& Path, const QByteArray& Bytes );
    /// 작성자와 시각이 고정된 커밋. 번호를 돌려준다. Index 마다 하루씩 늦다.
    QByteArray Commit( const QString& Repository, const QString& Subject, int Index, const QString& Author = QStringLiteral( "김하늘" ) );
}
