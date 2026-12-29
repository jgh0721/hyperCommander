#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHash>
#include <QImage>
#include <QSet>
#include <QThread>
#include <QTimer>
#include <functional>
#include <optional>

namespace hc::workspace {
// 작업 표시줄의 점프 목록. 프로그램 전체 창이 공유한다.
class TaskbarMenu final : public QObject {
public:
    struct Item {
        QString id_, name_, icon_;
        bool visible_ = false;
        bool operator==(const Item&) const = default;
    };
    struct Link {
        QString title_, arguments_, iconPath_;
    };
    struct List {
        QString category_, executable_;
        QVector<Link> destinations_, tasks_;
    };
    using Icon = std::function<QImage(const QString&, int)>;
    using Writer = std::function<bool(const List&)>;

    // Icon은 GUI 스레드에서 그림 이름과 크기마다 한 번씩 부른다. Writer를 주면 실제 점프 목록에 접근하지 않는다.
    TaskbarMenu(QString Profile, bool SingleInstance, Icon Render, QObject* Parent = nullptr, Writer Write = {});
    ~TaskbarMenu() override;
    void Update(const QVector<Item>& Items);
    bool Flush();   // 끝내기와 시험에서만 기다린다.
    static QVector<Item> Select(const QVector<Item>& Items, unsigned Limit, const QSet<QString>& Removed);
    static bool ShiftClick(const QStringList& Arguments);

private:
    void submit();

    QString profile_;
    bool single_;
    Icon render_;
    Writer write_;
    QTimer timer_;
    QThread thread_;
    QObject* worker_ = nullptr;
    std::optional<QVector<Item>> pending_, sent_;
    QHash<QString, QVector<QImage>> icons_;
    bool waiting_ = false, saved_ = true;
};
}
