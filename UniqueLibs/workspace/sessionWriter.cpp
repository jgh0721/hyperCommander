#include "stdafx.h"
#include "sessionWriter.hpp"
#include "finishBy.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtConcurrentRun>

namespace hc::workspace {
SessionWriter::SessionWriter(QString File, LoadedSession Loaded, Capture Read, QObject* Parent)
    : QObject(Parent), file_(std::move(File)), loaded_(std::move(Loaded)), read_(std::move(Read)) {
    clock_.start();
    timer_.setSingleShot(true);
    timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_, &QTimer::timeout, this, &SessionWriter::start);
    connect(&watcher_, &QFutureWatcher<Result>::finished, this, &SessionWriter::finish);
}

SessionWriter::~SessionWriter() {
    if (running_) watcher_.waitForFinished();
}

void SessionWriter::Changed(Change Type) {
    const auto Now = clock_.elapsed();
    const auto Next = Now + (Type == Change::Structure ? 400 : 2000);
    // 선택 변경이 먼저 예약한 구조 저장을 늦추면 안 된다.
    if (first_ < 0) first_ = Now;
    else if (Type == Change::View && structure_) return;
    structure_ = Type == Change::Structure;
    const auto Due = qMin(first_ + 3000, Next);
    timer_.start(int(qMax<qint64>(0, Due - Now)));
}

void SessionWriter::start() {
    if (running_ || first_ < 0) return;
    timer_.stop();
    running_ = true;
    first_ = -1;
    // 화면 상태만 여기서 읽는다. 작업 스레드에서 UI의 JsonStore를 공유하지 않는다.
    watcher_.setFuture(QtConcurrent::run([File = file_, Previous = loaded_, Value = read_()]() mutable {
        QElapsedTimer Time;
        Time.start();
        Result Saved{std::move(Previous)};
        auto& Last = Saved.loaded_;
        if (Last.writable_ && Last.pending_.isEmpty() && EncodeSession(Value, Last.skipped_) == Last.original_) return Saved;
        using hc::settings::JsonStore;
        JsonStore Store(File, hc::defaults::StoreDefaults(), nullptr, JsonStore::Scope::Standalone, {{"workspace"}, true, {}});
        if (!Store.Writable()) {
            Last.error_ = Store.Error();
            Saved.ok_ = false;
        } else {
            Saved.written_ = Saved.ok_ = SaveSession(Store, Last, Value);
        }
        Saved.elapsed_ = Time.nsecsElapsed() / 1000;
        return Saved;
    }));
}

void SessionWriter::finish() {
    if (!running_ || !watcher_.isFinished()) return;
    auto Saved = watcher_.future().takeResult();
    loaded_ = std::move(Saved.loaded_);
    running_ = false;
    retry_ = !Saved.ok_;
    if (first_ >= 0 && !timer_.isActive()) timer_.start(0);
    if (retry_) emit failed(loaded_.error_);
    else if (Saved.written_) emit saved(Saved.elapsed_, loaded_.original_.size());
}

bool SessionWriter::FlushNow(QDeadlineTimer Until) {
    if (retry_ && first_ < 0 && !running_) Changed();
    while (running_ || first_ >= 0) {
        if (!running_) start();
        if (!FinishBy(watcher_, Until)) return false;
        finish();
    }
    return !retry_;
}
}
