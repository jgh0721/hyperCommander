#pragma once

/// 고유 라이브러리
#include "draftStore.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDeadlineTimer>
#include <QFutureWatcher>
#include <QTimer>
#include <functional>

namespace hc::workspace {
class DraftKeeper final : public QObject {
    Q_OBJECT
public:
    using Reader = std::function<std::optional<Draft>()>;
    using Clock = std::function<QDateTime()>;
    DraftKeeper(QString File, int Days, QObject* Parent = nullptr, Clock Now = [] { return QDateTime::currentDateTimeUtc(); });
    ~DraftKeeper() override;

    // loaded 뒤 Get으로 복원하고, 성공한 것만 Touch한다. Open은 이미 열려 있는 탭이다.
    void Start(QStringList Open = {});
    void SetOpenTabs(QStringList Open);
    void Watch(DraftKey Key, Reader Read, QObject* Owner = nullptr);
    void Unwatch(const QString& Tab, const QString& Kind);
    void Changed(const QString& Tab, const QString& Kind);
    std::optional<Draft> Get(const DraftKey& Key) const;
    void Touch(const DraftKey& Key);
    void RemoveTab(const QString& Tab);
    void MoveTab(const QString& Tab, const QString& Workspace);
    void RemoveWorkspace(const QString& Workspace);
    void SetDays(int Days);
    void Clear();
    void CheckTime();
    // Until 까지 못 쓰면 false 이며 쓰기는 계속한다.
    bool FlushNow(QDeadlineTimer Until = QDeadlineTimer(QDeadlineTimer::Forever));
    QList<DraftKey> Unkept() const;

signals:
    void loaded();
    void expired(const hc::workspace::Draft& Name, int Days);
    void unreadable(int Count);
    void failed(const QString& Error);

private:
    struct Watcher {
        DraftKey key_;
        Reader read_;
        QMetaObject::Connection owner_;
        QDateTime due_;
    };
    struct Batch {
        DraftStore store_;
        QByteArray version_;
        QList<DraftKey> pending_, rejected_;
        QList<QPair<Draft, int>> expired_;
        QString error_;
        bool loaded_ = false;
    };
    using Change = std::function<void(Batch&)>;
    void enqueue(Change Edit);
    void collect(bool All);
    void expire();
    void schedule();
    void write();
    void finish();
    void forget(const QString& Tab, const QString& Workspace);

    QString file_;
    int days_;
    Clock now_;
    QDateTime nextCheck_;
    QStringList open_;
    QList<Watcher> watches_;
    QList<Change> edits_;
    Batch batch_;
    QTimer timer_, save_;
    QFutureWatcher<Batch> worker_;
    bool running_ = false;
};
}
