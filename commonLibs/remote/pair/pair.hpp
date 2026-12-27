#pragma once

/// 플랫폼/프레임워크 헤더파일
#include <QByteArray>
#include <QStringList>
#include <array>
#include <mutex>
#include <optional>
#include <QHash>
#include <stop_token>

namespace hc::remote::pair
{
// No implicit string conversion, debug operator or copy. Display only through the explicit view.
template<size_t N> class Secret final
{
public:
    Secret() = default;
    Secret(const Secret&) = delete;
    Secret(Secret&& Other) noexcept { *this = std::move(Other); }
    Secret& operator=(Secret&& Other) noexcept
    {
        bytes_ = Other.bytes_;
        Other.Clear();
        return *this;
    }
    ~Secret() { Clear(); }
    void Clear()
    {
        volatile char* Out = bytes_.data();
        for (size_t I = 0; I < N; ++I) Out[I] = 0;
    }
    char* Data() { return bytes_.data(); }
    QByteArrayView View() const { return {bytes_.data(), N}; }
private:
    std::array<char, N> bytes_{};
};

struct Code
{
    quint32 address_ = 0;
    quint16 port_ = 42022;
    Secret<10> secret_;
    Secret<34> Display() const;
    static Code Generate(quint32 Address, quint16 Port = 42022);
    static std::optional<Code> Parse(QStringView Text);
};

struct Peer
{
    QByteArray id_; // UUID in RFC 4122 byte order
    QString name_;
    QByteArray host_, user_, notify_, admin_;
    bool Valid() const;
    bool operator==(const Peer&) const = default;
};

struct Policy
{
    qint64 generation_ = 0;
    QStringList roots_;
    bool manage_ = false, terminal_ = false;
    QByteArray Summary() const;
};

struct Pending
{
    Peer peer_;
    Policy local_;
    QByteArray session_;
    qint64 until_ = 0;
    QByteArray settings_; // Local grants and pinned roots, never sent in the pairing transcript.
};

// All times are monotonic milliseconds. The exchange hash and observed host key
// come directly from the SSH transport, never from the keyboard-interactive packet.
class Initiator final
{
public:
    QByteArray Start(Code Value, Peer Self, QByteArray Random, QByteArray Session, QByteArray Host, qint64 Now);
    QByteArray Confirm(QByteArrayView Challenge, qint64 Now);
    std::optional<Peer> Verified() const { return verified_; }
    QByteArray Summary() const { return summary_; }
private:
    Secret<10> secret_;
    Peer self_;
    QByteArray random_, session_, host_, summary_;
    std::optional<Peer> verified_;
    qint64 start_ = -1;
};

namespace detail
{
bool VerifyProof(QByteArrayView Packet, const Secret<32>& Expected);
}

class Receiver final
{
public:
    void Open(Code Value, Peer Self, Policy Local, qint64 Now);
    void Cancel();
    QByteArray Begin(QByteArrayView Request, QByteArray Session, QByteArray AttemptId, QByteArray Random,
        QByteArray Address, qint64 Now);
    std::optional<Pending> Finish(QByteArrayView Proof, QByteArrayView Session, qint64 Now);
    void Abort(QByteArrayView Session);
private:
    void resetAttempt();
    bool live(qint64 Now);
    std::mutex lock_;
    Secret<10> secret_;
    Secret<32> expected_;
    Peer self_, remote_;
    Policy local_;
    QByteArray session_;
    QList<QPair<QByteArray, qint64>> recent_;
    int remaining_ = 0;
    qint64 opened_ = 0;
};

// Receiver-only storage. Pending records are invalid across process restarts.
// SignatureVerified must mean a completed SSH signature check, never a public key query.
class Registry final
{
public:
    explicit Registry(QString File);
    bool Stage(const Pending& Record, qint64 Now);
    bool Authenticate(QByteArrayView Id, QByteArrayView UserKey, QByteArrayView Session,
        bool SignatureVerified, qint64 Now);
    bool Expire(qint64 Now);
    bool Revoke(QByteArrayView Id);
    bool Restrict(QByteArrayView Id, const Policy& Reduced);
    QList<Pending> Registrations() const;
    // Only the local settings owner may change the scope or grant a new right.
    bool Configure(const Pending& Expected, const Policy& Local, const QByteArray& Settings);
    std::stop_token Watch(const QByteArray& Id, const QByteArray& Key, qint64 Generation);
    std::optional<Pending> Active(QByteArrayView Id) const;
private:
    bool save(const QList<Pending>& Next);
    QString file_;
    QList<Pending> records_;
    QHash<QByteArray, std::stop_source> watchers_;
    mutable std::mutex lock_;
    bool valid_ = false, foreign_ = false; // foreign_: another PC wrote the file
};
}
