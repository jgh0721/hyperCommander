#pragma once

/// 고유 라이브러리
#include "workspaceState.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QTimer>

namespace hc::workspace {
class SessionWriter final : public QObject {
    Q_OBJECT
public:
    enum class Change { Structure, View };
    using Capture = std::function<Session()>;

    SessionWriter(QString File, LoadedSession Loaded, Capture Read, QObject* Parent = nullptr);
    ~SessionWriter() override;
    void Changed(Change Type = Change::Structure);
    // 화면을 없애기 전에 부른다. 진행 중이던 쓰기와 그 사이에 바뀐 상태까지 기다린다. Until 까지 못 쓰면 false 이며 쓰기는 계속한다.
    bool FlushNow(QDeadlineTimer Until = QDeadlineTimer(QDeadlineTimer::Forever));

signals:
    void failed(const QString& Error);
    void saved(qint64 Microseconds, qsizetype Bytes);

private:
    struct Result {
        LoadedSession loaded_;
        qint64 elapsed_ = 0;
        bool ok_ = true, written_ = false;
    };
    void start();
    void finish();

    QString file_;
    LoadedSession loaded_;
    Capture read_;
    QElapsedTimer clock_;
    QTimer timer_;
    QFutureWatcher<Result> watcher_;
    qint64 first_ = -1;
    bool running_ = false, retry_ = false, structure_ = false;
};
}
