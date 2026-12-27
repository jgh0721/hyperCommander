#pragma once

/// 모듈
#include "gitUi.hpp"
#include "UniqueLibs/git/runtime/gitRuntime.hpp"

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

namespace hc::git::ui::setup
{
    // 한 번의 진행 알림에 담긴 두 파일과 확인·설치 단계가 같은 시점의 값을 표시한다.
    struct Progress
    {
        RuntimeState state_;
        QList<Part> parts_, finished_;
        std::optional<Part> current_;
        qint64 received_, total_, partReceived_;
    };
    using ReadProgress = Progress (*)( const RuntimeInstaller& );
    SetupPage* CreatePage( QWidget* Parent, ReadProgress Read );

    QString DownloadText();
    QString Megabytes( qint64 Bytes );
    bool Busy();
    void ChooseFiles( QWidget* Parent );
    QString ChooseProgram( QWidget* Parent );
    QString CheckProgram( const QString& File, const OperationContext& Context );
    bool SaveProgram( const QString& File );
}
