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
#include <QJsonObject>
#include <QVersionNumber>

/// 사용할 git.exe 하나를 정한다. 순서: 설정에서 고른 것 → PC에 설치된 것 → HyperCommander가 내려받은 것.
/// PATH, 레지스트리, 사용자의 Git 설정을 바꾸지 않는다.
namespace hc::git
{
    enum class ProgramSource { None, Chosen, Installed, Downloaded };
    struct Program
    {
        ProgramSource       source_ = ProgramSource::None;
        QString             path_;                  // git.exe 의 전체 경로
        QVersionNumber      version_;
        QString             lfsPath_;               // git-lfs.exe. 없으면 빈 값
        [[nodiscard]] bool  Usable() const { return source_ != ProgramSource::None; }
    };
    struct ProgramLookup
    {
        Program             program_;               // 쓸 것
        /// 오래되어 건너뛴 것. program_ 이 없을 때 화면이 이유를 알린다.
        QString             skippedPath_;
        QVersionNumber      skippedVersion_;
    };

    /// 이보다 오래되면 쓰지 않는다. 근거( 필요한 옵션과 나온 버전 )는 gitProgram.cpp 에 적는다.
    [[nodiscard]] QVersionNumber MinimumVersion();

    /// Settings 는 general.git. 프로그램을 실행해 버전을 확인하므로 작업 스레드에서 부른다. 결과는 파일이 바뀔 때까지 기억한다.
    [[nodiscard]] ProgramLookup FindProgram( const QJsonObject& Settings, const OperationContext& Context );
    /// 기억한 결과. 아직 찾지 않았으면 값이 없다. UI 스레드에서 불러도 된다.
    [[nodiscard]] std::optional<ProgramLookup> KnownProgram();
    /// 설정이나 내려받은 것이 바뀌었을 때 기억을 지운다.
    void ForgetProgram();
}
