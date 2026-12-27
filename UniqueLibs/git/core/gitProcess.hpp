#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "gitProgram.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QByteArrayList>
#include <QProcessEnvironment>

/// git 실행 하나. 화면 코드는 쓰지 않고 Repository 를 거친다. 부르는 스레드를 막으므로 작업 스레드에서만 쓴다.
///
/// 자동 조회가 지켜야 할 것( Automatic ): 잠금을 만들지 않는다( --no-optional-locks ), 없는 내용을 받지 않는다( --no-lazy-fetch ),
/// 로그인을 묻지 않는다, 외부 diff · textconv · fsmonitor · pager 를 쓰지 않는다.
/// 인수는 배열로만 넘기고 셸을 거치지 않는다. 경로는 --literal-pathspecs 와 -- 뒤에 둔다. 입력한 이름은 --end-of-options 뒤에 둔다.
namespace hc::git
{
    struct Invocation
    {
        QByteArrayList      arguments_;             // UTF-8. git 자신의 이름과 공통 옵션은 넣지 않는다
        QString             directory_;             // 작업 폴더 또는 git-dir
        QByteArray          input_;                 // 표준 입력( 작은 것만 )
        bool                automatic_ = true;      // 사용자가 누른 명령이면 false
        QString             trustedPath_;           // safe.directory 로 이 실행에만 넘긴다
        QList<int>          accepted_ = { 0 };      // 실패로 보지 않는 종료 코드
        qint64              outputLimit_ = 256LL * 1024 * 1024;
        QString             indexFile_;             // 작업 비교가 새로 고칠 수 있는 임시 복사본
    };
    /// 출력 조각을 받는 함수. false 를 돌려주면 프로세스를 끝내고 성공으로 마친다.
    using OutputSink = std::function<bool( const QByteArray& Chunk )>;

    [[nodiscard]] Result<QByteArray> RunGit( const Program& Program, const Invocation& Invocation, const OperationContext& Context );
    [[nodiscard]] Result<storage::Unit> StreamGit( const Program& Program, const Invocation& Invocation, const OutputSink& Sink, const OperationContext& Context );

    /// 시험용: 지금까지 띄운 git 프로세스 수. "줄마다 실행하지 않음"을 확인한다.
    [[nodiscard]] quint64 StartedProcessCount();
}
