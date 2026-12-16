#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include "ruleDocument.hpp"
#include <QDateTime>
#include <QLockFile>

namespace hc::rules
{
    class Scheduler final
    {
    public:
        explicit Scheduler(const QString& Config);
        bool Acquire();
        bool Owner() const { return lock_.isLocked(); }
        bool Claim(const QString& Key,const QJsonObject& Schedule,QDateTime Now,bool Event=false);
        bool Finish();
        QString Pending() const { return state_["pending"].toString(); }
        static qint64 Next(const QJsonObject& Schedule,QDateTime Now);
    private:
        QString path_;
        QLockFile lock_;
        QJsonObject state_;
        bool store(const QJsonObject& Data);
    };
}
