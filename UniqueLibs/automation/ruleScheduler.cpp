#include "stdafx.h"
#include "ruleScheduler.hpp"

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDir>
#include <QJsonDocument>
#include <QSaveFile>

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcruleScheduler,"hc.rule")

namespace hc::rules
{
    Scheduler::Scheduler(const QString& Config)
        : path_(Config+"/meta/scheduler.json"),lock_(Config+"/meta/scheduler.lock")
    {
        lock_.setStaleLockTime(0);
    }

    bool Scheduler::Acquire()
    {
        if (Owner()) return true;
        if (!QDir().mkpath(QFileInfo(path_).absolutePath()) || !lock_.tryLock(0)) return false;
        QFile F(path_);
        if (F.exists()) {
            if (F.open(QIODevice::ReadOnly)) state_=QJsonDocument::fromJson(F.read(1024*1024)).object();
            if (state_["version"]!=1) { lock_.unlock(); return false; }
        }
        return true;
    }

    bool Scheduler::store(const QJsonObject& Data)
    {
        if (!Owner()) return false;
        QSaveFile Out(path_);
        auto Next=Data;
        Next["version"]=1;
        const auto Bytes=QJsonDocument(Next).toJson(QJsonDocument::Compact);
        if (Bytes.size()>1024*1024 || !Out.open(QIODevice::WriteOnly) || Out.write(Bytes)!=Bytes.size() || !Out.commit()) return false;
        state_=Next;
        return true;
    }

    qint64 Scheduler::Next(const QJsonObject& Schedule,QDateTime Now)
    {
        const auto Mode=Schedule["mode"].toString();
        if (Mode=="interval") return Now.addSecs(60*qBound(1,Schedule["minutes"].toInt(5),1440)).toSecsSinceEpoch();
        if (Mode!="daily" && Mode!="weekly") return 0;
        auto Candidate=Now;
        Candidate.setTime(QTime::fromString(Schedule["time"].toString(),"HH:mm"));
        if (!Candidate.isValid()) return 0;
        if (Mode=="weekly") Candidate=Candidate.addDays((qBound(1,Schedule["day"].toInt(1),7)+7-Candidate.date().dayOfWeek())%7);
        if (Candidate<=Now) Candidate=Candidate.addDays(Mode=="weekly"?7:1);
        return Candidate.toSecsSinceEpoch();
    }

    // Claim durably before submitting anything. A crash leaves a held run, never a replay.
    bool Scheduler::Claim(const QString& Key,const QJsonObject& Schedule,QDateTime Now,bool Event)
    {
        if (!Owner() || Key.isEmpty() || !Pending().isEmpty()) return false;
        auto NextState=state_;
        auto Due=state_["due"].toObject();
        const auto At=Due.value(Key).toInteger();
        const bool Ready=At>0 && At<=Now.toSecsSinceEpoch();
        if (!Due.contains(Key) || Ready) {
            Due[Key]=Next(Schedule,Now);
            NextState["due"]=Due;
        }
        if (!Ready && !Event) {
            if (NextState!=state_) store(NextState);
            return false;
        }
        NextState["pending"]=Key;
        return store(NextState);
    }

    bool Scheduler::Finish()
    {
        auto Data=state_;
        Data.remove("pending");
        return store(Data);
    }
}
