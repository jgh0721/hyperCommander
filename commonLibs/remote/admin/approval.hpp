#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QHash>
#include <QStringList>
#include <mutex>
#include <optional>

namespace hc::remote::admin
{
struct Context
{
    QByteArray a_, b_, install_, sid_, logon_, key_;
    qint64 generation_ = 0;
    bool operator==(const Context&) const = default;
};

struct Item
{
    QStringList source_, target_;
    QByteArray sourceId_, sourceRevision_, targetId_, targetRevision_, acl_;
    qint64 options_ = 0;
    int sourceRoot_ = 0, targetRoot_ = 0;
    QByteArray payload_;
    bool operator==(const Item&) const = default;
};

struct Job
{
    QByteArray job_, operation_;
    int action_ = -1;
    QList<Item> items_;
    bool operator==(const Job&) const = default;
    QByteArray EncodeJob() const;
    static std::optional<Job> Parse(const QByteArray& Bytes);
};

struct Challenge
{
    Context context_;
    Job job_;
    QByteArray nonce_;
    qint64 issued_ = 0;
    QByteArray Body() const;
    static std::optional<Challenge> Parse(const QByteArray& Bytes);
};

struct Signed
{
    QByteArray body_, signature_;
    bool Verify(const QByteArray& Public) const;
};

class SigningKey final
{
public:
    SigningKey() = default;
    SigningKey(const SigningKey&) = delete;
    ~SigningKey();
    bool Open(const QString& Name, bool Create);
    bool Remove();
    QByteArray Public() const;
    Signed Sign(const Challenge& Request, const Job& Confirmed, const Context& Expected) const;

private:
    quintptr provider_ = 0, key_ = 0;
};

enum class Result { Accepted, Invalid, Unknown, Expired, Revoked, Changed, Signature, Storage };

class Ledger final
{
public:
    // One owner per service. New processes never restore outstanding authorizations.
    explicit Ledger(QString File);
    ~Ledger();
    bool Ready() const { return handle_ != nullptr; }
    Ledger(const Ledger&) = delete;
    void Register(Context Allowed);
    void Revoke(QByteArrayView Peer);
    std::optional<Challenge> Issue(const Context& Current, const Job& Request, qint64 Now);
    Result Consume(const Context& Current, const Signed& Approval, qint64 Now);
private:
    bool append(char Action, const QByteArray& Nonce);
    std::mutex lock_;
    void* handle_ = nullptr;
    QHash<QByteArray, Context> peers_;
    QHash<QByteArray, Challenge> pending_;
};
}
