#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QStringList>
#include <functional>
#include <memory>

namespace hc::settings { class Repository; }
namespace hc::operations { class FileJobService; }
namespace hc::remote::peer
{
struct Settings
{
    bool enabled_ = false, internet_ = false, login_ = true;
    quint16 port_ = 42022;
    QString address_;
    bool operator==(const Settings&) const = default;
};

struct Access
{
    QByteArray id_, key_;
    qint64 generation_ = 0;
    QString name_;
    QStringList roots_{"*"};
    bool manage_ = false, permanent_ = false, password_ = false, admin_ = false, terminal_ = false;
    bool operator==(const Access&) const = default;
};

struct Task
{
    QString id_, title_;
    int percent_ = 0;
    bool operator==(const Task&) const = default;
};

struct State
{
    Settings settings_;
    QList<Access> peers_;
    QHash<QByteArray, QDateTime> connected_, last_;
    QHash<QByteArray, QList<Task>> tasks_;
    QString address_, message_;
    bool listening_ = false, firewall_ = false, service_ = false;
    bool operator==(const State&) const = default;
};

// UI snapshots have no SSH credentials. Commands are queued on the host owner.
class Model final : public QObject
{
    Q_OBJECT
public:
    explicit Model(QObject* Parent = nullptr) : QObject(Parent) {}
    State state_;
    std::function<void(Settings, QList<Access>)> apply_;
    std::function<void(bool)> issue_;
    std::function<void()> cancel_, refresh_, removeService_, plugins_, checkRules_;
    std::function<void(QByteArray)> revoke_, disconnect_;
    std::function<void(QString)> stop_;
    std::function<void(QList<Access>)> install_;
    std::function<void(bool)> update_;
    std::function<void(QString, QString)> notify_;
    bool Owner() const { return bool(apply_) || bool(refresh_); }
    void Publish(State Value) { if (state_ != Value) { state_ = std::move(Value); emit Changed(); } }
signals:
    void Changed();
    void Drained();
    void Code(QString Text, QString Address, qint64 Until);
};

Model* Current();
bool PrepareUpdate();
void RestoreAfterUpdate();
void StartHost(QObject* Parent, const QString& Directory, settings::Repository& Settings,
    std::shared_ptr<operations::FileJobService> Jobs);
}
