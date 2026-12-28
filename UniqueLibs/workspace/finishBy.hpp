#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDeadlineTimer>
#include <QFutureWatcher>
#include <QThread>

namespace hc::workspace {
// Windows 가 끝날 때처럼 끝까지 기다릴 수 없으면 Until 까지만 기다린다. 끝났으면 true.
template <class T> bool FinishBy(QFutureWatcher<T>& Watcher, QDeadlineTimer Until) {
    if (Until.isForever()) Watcher.waitForFinished();
    while (!Watcher.isFinished()) {
        if (Until.hasExpired()) return false;
        QThread::msleep(1);
    }
    return true;
}
}
