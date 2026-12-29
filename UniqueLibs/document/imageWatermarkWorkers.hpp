#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QPointer>
#include <QThreadPool>

namespace hc::document
{
    enum class WatermarkQueue { Learn, Group, Range };

    // GUI 스레드에서만 작업을 등록한다. 책을 넘길 때마다 대기하지 않되,
    // 프로세스의 정적 견본 표보다 먼저 세 작업 풀을 끝내야 한다.
    inline QThreadPool& WatermarkWorkers(WatermarkQueue Queue)
    {
        Q_ASSERT(QThread::isMainThread());
        static QPointer<QThreadPool> Pools[3];
        auto& Pool = Pools[int(Queue)];
        if (!Pool) {
            Pool = new QThreadPool(QCoreApplication::instance());
            Pool->setObjectName("hc.watermark.workers");
            Pool->setMaxThreadCount(1);
            Pool->setThreadPriority(QThread::LowPriority);
        }
        return *Pool;
    }
}
