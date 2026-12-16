#pragma once

/// 모듈
#include "ruleRunner.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
namespace hc::operations { class FileJobService; }

namespace hc::rules
{
    struct Outcome
    {
        int index_ = 0;
        QString reason_;
        bool completed_ = false;
    };
    struct Report
    {
        QString run_, error_;
        QList<Outcome> rows_;
        bool cancelled_ = false;
    };
    struct Execution
    {
        QString config_;
        std::stop_token stop_;
        std::function<void(const Outcome&)> progress_;
        // A host policy can forbid trash, never grant the provider extra rights.
        bool trash_ = true;
        int maximum_=5000;
    };

    // Worker thread only. The reviewed digest is supplied by the preview owner.
    Report Execute(operations::FileJobService& Jobs, const Plan& Work, const QByteArray& Reviewed, Execution Run);
    Report Undo(operations::FileJobService& Jobs, const QString& Id, Execution Run);
}
