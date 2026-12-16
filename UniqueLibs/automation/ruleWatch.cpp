#include "stdafx.h"
#include "ruleWatch.hpp"

/// 모듈
#include "UniqueLibs/qtDirectoryTracker.hpp"
#include "UniqueLibs/indexClient.hpp"
#include "UniqueLibs/indexEngine.hpp"
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

DECLARE_CMNLIBSV2_NAMESPACE
Q_LOGGING_CATEGORY(lcruleWatch,"hc.rule")

namespace hc::rules
{
    RuleWatch::RuleWatch(QString Path,QObject* Parent,std::function<void(QStringList)> Notify)
        : QObject(Parent), path_(QDir::cleanPath(QDir::fromNativeSeparators(Path))), notify_(std::move(Notify))
    {
        debounce_.setSingleShot(true);
        debounce_.setInterval(250);
        connect(&debounce_, &QTimer::timeout, this, [this] {
            auto Changed = rescan_ ? QStringList{} : paths_.values();
            paths_.clear();
            rescan_ = false;
            notify_(Changed);
        });
        auto* Tracker=new QtDirectoryTracker(this,true);
        refresh::Settings Policy;
        Policy.names=Policy.metadata=Policy.fallbackEnabled=true;
        Policy.excludedDrives.clear();
        Tracker->Configure(Policy);
        connect(Tracker,&QtDirectoryTracker::RefreshRequired,this,[this]{ enqueue({}); });
        connect(Tracker,&QtDirectoryTracker::NamesChanged,this,[this,Path](QStringList Names) {
            for (auto& N : Names) N=QDir(Path).filePath(QDir::fromNativeSeparators(N));
            enqueue(Names);
        });
        Tracker->SetLocation(Path,Path,Path,Path.startsWith("//"));
        if (!index::propsWire::LocalPath(path_)) return;
        retry_.setInterval(30000);
        connect(&retry_, &QTimer::timeout, this, &RuleWatch::subscribe);
        retry_.start();
        subscribe();
    }

    void RuleWatch::enqueue(const QStringList& Changes)
    {
        if (Changes.isEmpty()) rescan_ = true;
        for (const auto& File : Changes) {
            if (rescan_) break;
            paths_.insert(File);
            if (paths_.size() > 5000) rescan_ = true;
        }
        // The scheduler combines later arrivals in the same rule's collection window.
        if (!debounce_.isActive()) debounce_.start();
    }

    void RuleWatch::subscribe()
    {
        if (index::SearchEngine() == "everything") {
            if (peer_) peer_->abort();
            return;
        }
        if (peer_ && peer_->state() == QLocalSocket::ConnectedState) return;
        delete peer_;
        peer_ = new QLocalSocket(this);
        index::IndexClient().Subscribe(*peer_, path_, [this](QStringList Changes) { enqueue(Changes); });
    }
}
