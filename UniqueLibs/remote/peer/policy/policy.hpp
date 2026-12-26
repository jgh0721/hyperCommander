#pragma once

/// 모듈
#include "handles.hpp"
#include "../receiver.hpp"

/// 공통 라이브러리
#include "commonLibs/remote/peer/jobs/jobs.hpp"

namespace hc::remote::peer::policy
{
enum class Right { Read, Manage, Permanent, Password, Terminal };
enum class Intent { Inspect, Read, List, Write, Remove, Create, Rename, Metadata, Publish, Pin, PinDirectory, Link, Upload };

// Zero is a policy rejection. Never return an unapproved path or target.
Error FileError(DWORD Code);

struct Root
{
    QString path_, final_, device_;
    QByteArray id_;
    static std::optional<Root> Capture(const QString& Path);
    bool operator==(const Root&) const = default;
};

struct Grant
{
    QByteArray peer_, key_;
    qint64 generation_ = 0;
    QList<Root> roots_;
    bool manage_ = false, permanent_ = false, password_ = false, terminal_ = false;
    QStringList formats_;
    bool allDrives_ = false;
};

struct Resolved
{
    std::stop_token stop_;
    std::shared_ptr<const paths::Pins> rootPins_;
    paths::Pins held_;
    HANDLE parent_ = nullptr, object_ = nullptr;
    QString leaf_, actual_;
    QStringList hops_;
    QByteArray id_, revision_;
    bool directory_ = false;
    // 폴더는 안에 항목이 생겨도 같은 폴더다. 목록이 읽는 변경 시각은 폴더를 직접 연 값보다 늦게 바뀌므로 비교하지 않는다.
    QByteArray Expected() const { return id_ + (directory_ ? QByteArray("directory") : revision_); }
};

struct Checked
{
    JobSpec spec_;
    std::vector<Resolved> sources_;
    std::optional<Resolved> destination_;
    std::stop_token stop_;
    QString stage_; // the folder of a "job.stage" request, already bound to this caller
};

// One authority per active registration. Replacing the grant invalidates
// outstanding leases. Hold Checked (or Resolved) through the last native I/O.
class Authority final
{
public:
    explicit Authority(pair::Registry& Registry) : registry_(Registry) {}
    ~Authority() { Revoke(); }
    bool Install(Grant Value);
    void Revoke();
    QMap<int, QString> Locations(const Principal& Caller) const;
    bool Allows(const Principal& Caller, Right Need) const;
    std::optional<Resolved> Resolve(const Principal& Caller, const Path& At, Intent How, DWORD* Failure = nullptr) const;
    std::optional<Checked> Check(const Principal& Caller, const JobSpec& Request, DWORD* Failure = nullptr) const;
private:
    struct State;
    using Roots = QHash<int, std::shared_ptr<const paths::Pins>>;
    std::optional<Resolved> resolve(const std::shared_ptr<State>& S, const Path& At, Intent How, DWORD Access, Roots& Held, DWORD* Failure, bool AskReadOnly = false) const;
    std::shared_ptr<State> current(const Principal& Caller) const;
    pair::Registry& registry_;
    mutable std::mutex mutex_;
    std::shared_ptr<State> state_;
};
}
