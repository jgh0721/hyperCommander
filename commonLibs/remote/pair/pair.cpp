#include "stdafx.h"
#include "pair.hpp"

/// 외부 라이브러리
#include <openssl/evp.h>
#include <openssl/crypto.h>

/// 플랫폼/프레임워크 헤더파일
#include <QRandomGenerator>
#include <QtEndian>

namespace hc::remote::pair
{
namespace
{
constexpr QByteArrayView Alphabet("0123456789ABCDEFGHJKMNPQRSTVWXYZ");

unsigned bits(const char* Bytes, int Offset, int Width)
{
    unsigned Result = 0;
    for (int I = Offset; I < Offset + Width; ++I)
        Result = (Result << 1) | ((uchar(Bytes[I / 8]) >> (7 - I % 8)) & 1);
    return Result;
}

void put(char* Bytes, int Offset, int Width, unsigned Value)
{
    for (int I = 0; I < Width; ++I)
        Bytes[(Offset + I) / 8] |= char(((Value >> (Width - I - 1)) & 1) << (7 - (Offset + I) % 8));
}

int checksum(const char* Data)
{
    Secret<32> Result;
    if (EVP_Digest(Data, 17, reinterpret_cast<uchar*>(Result.Data()), nullptr, EVP_sha256(), nullptr) != 1)
        return -1;
    return int(bits(Result.Data(), 0, 10));
}

QByteArray pack(std::initializer_list<QByteArrayView> Fields)
{
    QByteArray Result;
    for (auto Field : Fields) {
        const auto Size = qToBigEndian(quint32(Field.size()));
        Result.append(reinterpret_cast<const char*>(&Size), 4);
        Result.append(Field);
    }
    return Result;
}

struct Reader
{
    QByteArrayView rest_;
    bool valid_ = true;
    QByteArray next()
    {
        if (rest_.size() >= 4) {
            const auto Size = qFromBigEndian<quint32>(rest_.data());
            if (Size && Size <= 16384 && Size <= rest_.size() - 4) {
                auto Field = rest_.sliced(4, Size).toByteArray();
                rest_ = rest_.sliced(4 + Size);
                return Field;
            }
        }
        valid_ = false;
        return {};
    }
    Peer peer()
    {
        auto Id = next(), Name = next();
        if (!Name.isValidUtf8()) valid_ = false;
        return {Id, QString::fromUtf8(Name), next(), next(), next(), next()};
    }
};

QByteArray encode(const Peer& P)
{
    return pack({P.id_, P.name_.toUtf8(), P.host_, P.user_, P.notify_, P.admin_});
}

struct Proofs
{
    Secret<32> a_, b_;
    bool derive(Secret<10>& SecretValue, const QByteArray& Id, const QByteArray& A, const QByteArray& B,
        const QByteArray& Session, const Peer& First, const Peer& Second, const QByteArray& Summary)
    {
        auto Data = pack({"HC-Pair/v1", Id, A, B, Session}) + encode(First) + encode(Second) + pack({Summary});
        unsigned char Hash[32];
        Secret<64> Keys;
        if (EVP_Digest(Data.constData(), Data.size(), Hash, nullptr, EVP_sha256(), nullptr) != 1 ||
            EVP_PBE_scrypt(SecretValue.Data(), 10, reinterpret_cast<const uchar*>(Id.constData()), 16,
                1 << 17, 8, 1, 256 << 20, reinterpret_cast<uchar*>(Keys.Data()), 64) != 1) return false;
        auto Mac = [&](char Role, char* Key, Secret<32>& Out) {
            unsigned char Input[33] = {uchar(Role)};
            memcpy(Input + 1, Hash, 32);
            size_t Length = 0;
            return EVP_Q_mac(nullptr, "HMAC", nullptr, "SHA256", nullptr, Key, 32, Input, sizeof Input,
                reinterpret_cast<uchar*>(Out.Data()), 32, &Length) && Length == 32;
        };
        return Mac('A', Keys.Data(), a_) && Mac('B', Keys.Data() + 32, b_);
    }
};
}

Code Code::Generate(quint32 Address, quint16 Port)
{
    Code Value{Address, Port};
    quint32 Random[3];
    QRandomGenerator::system()->fillRange(Random);
    memcpy(Value.secret_.Data(), Random, 10);
    OPENSSL_cleanse(Random, sizeof Random);
    return Value;
}

Secret<34> Code::Display() const
{
    Secret<18> Bytes;
    auto P = Bytes.Data();
    put(P, 0, 2, 1);
    put(P, 2, 32, address_);
    put(P, 34, 16, port_);
    for (int I = 0; I < 10; ++I) put(P, 50 + I * 8, 8, uchar(secret_.View()[I]));
    Secret<34> Text;
    const auto Check = checksum(P);
    if (Check < 0 || !port_) return Text;
    put(P, 130, 10, Check);
    for (int I = 0, J = 0; I < 28; ++I) {
        if (I && !(I % 4)) Text.Data()[J++] = '-';
        Text.Data()[J++] = Alphabet[bits(P, I * 5, 5)];
    }
    return Text;
}

std::optional<Code> Code::Parse(QStringView Text)
{
    if (Text.size() > 256) return {};
    Secret<18> Bytes;
    auto P = Bytes.Data();
    int Offset = 0;
    for (auto C : Text) {
        if (C.isSpace() || C == '-') continue;
        if (C.unicode() > 127 || Offset == 140) return {};
        auto Letter = C.toUpper().toLatin1();
        if (Letter == 'O') Letter = '0';
        if (Letter == 'I' || Letter == 'L') Letter = '1';
        const auto Value = Alphabet.indexOf(Letter);
        if (Value < 0) return {};
        put(P, Offset, 5, unsigned(Value));
        Offset += 5;
    }
    if (Offset != 140 || bits(P, 0, 2) != 1 || !bits(P, 34, 16)) return {};
    const int Check = bits(P, 130, 10);
    P[16] &= char(0xc0);
    if (Check != checksum(P)) return {};
    Code Result{bits(P, 2, 32), quint16(bits(P, 34, 16))};
    for (int I = 0; I < 10; ++I) Result.secret_.Data()[I] = char(bits(P, 50 + I * 8, 8));
    return Result;
}

bool Peer::Valid() const
{
    if (id_.size() != 16 || name_.isEmpty() || name_.size() > 128 || name_.contains(QChar::Null)) return false;
    for (const auto* Key : {&host_, &user_, &notify_, &admin_})
        if (Key->isEmpty() || Key->size() > 4096) return false;
    return host_ != user_ && host_ != notify_ && host_ != admin_ && user_ != notify_ && user_ != admin_ && notify_ != admin_;
}

QByteArray Policy::Summary() const
{
    if (generation_ < 1 || roots_.isEmpty() || roots_.size() > 64) return {};
    auto Result = pack({QByteArray::number(generation_), manage_ ? "manage" : "read", terminal_ ? "shell" : "files"});
    for (const auto& Root : roots_) {
        if (Root.isEmpty() || Root.contains(QChar::Null)) return {};
        Result += pack({Root.toUtf8()});
        if (Result.size() > 16384) return {};
    }
    return Result;
}

QByteArray Initiator::Start(Code Value, Peer Self, QByteArray Random, QByteArray Session, QByteArray Host, qint64 Now)
{
    if (start_ != -1 || !Value.port_ || !Self.Valid() || Random.size() != 32 || Session.size() < 32
        || Session.size() > 64 || Host.isEmpty() || Now < 0) return {};
    start_ = Now;
    self_ = std::move(Self);
    random_ = std::move(Random);
    session_ = std::move(Session);
    host_ = std::move(Host);
    secret_ = std::move(Value.secret_);
    return pack({"start", random_}) + encode(self_);
}

QByteArray Initiator::Confirm(QByteArrayView Challenge, qint64 Now)
{
    auto Value = std::move(secret_);
    auto Start = std::exchange(start_, -2);
    if (Start < 0 || Now < Start || Now - Start >= 600000 || Challenge.size() > 65536) return {};
    Reader R{Challenge};
    if (R.next() != "challenge") return {};
    auto Id = R.next(), Random = R.next();
    auto Remote = R.peer();
    auto Summary = R.next(), Mac = R.next();
    Proofs Result;
    if (!R.valid_ || !R.rest_.empty() || Id.size() != 16 || Random.size() != 32 || !Remote.Valid()
        || Remote.id_ == self_.id_ || Remote.host_ != host_ || Mac.size() != 32
        || !Result.derive(Value, Id, random_, Random, session_, self_, Remote, Summary)
        || CRYPTO_memcmp(Mac.constData(), Result.b_.Data(), 32)) return {};
    verified_ = Remote;
    summary_ = Summary;
    return pack({"proof", Result.a_.View()});
}

void Receiver::resetAttempt()
{
    expected_.Clear();
    session_.clear();
    if (!remaining_) secret_.Clear();
}

void Receiver::Cancel()
{
    std::lock_guard Guard(lock_);
    remaining_ = 0;
    resetAttempt();
}

void Receiver::Open(Code Value, Peer Self, Policy Local, qint64 Now)
{
    std::lock_guard Guard(lock_);
    remaining_ = 0;
    resetAttempt();
    if (!Self.Valid() || Local.Summary().isEmpty() || Now < 0 || !Value.port_) return;
    self_ = std::move(Self);
    local_ = std::move(Local);
    opened_ = Now;
    recent_.clear();
    secret_ = std::move(Value.secret_);
    remaining_ = 5;
}

bool Receiver::live(qint64 Now)
{
    if (Now >= opened_ && Now - opened_ < 600000) return true;
    remaining_ = 0;
    resetAttempt();
    return false;
}

QByteArray Receiver::Begin(QByteArrayView Request, QByteArray Session, QByteArray AttemptId, QByteArray Random,
    QByteArray Address, qint64 Now)
{
    std::unique_lock Guard(lock_, std::try_to_lock);
    if (!Guard || !live(Now) || !remaining_ || !session_.isEmpty() || Address.isEmpty() || Address.size() > 128) return {};
    for (const auto& [Source, When] : std::as_const(recent_))
        if (Source == Address && Now - When < 1000) return {};
    recent_.append({Address, Now});
    --remaining_; // Reserve before parsing or producing a challenge, including aborted attempts.
    Reader R{Request};
    auto Kind = R.next(), Nonce = R.next();
    remote_ = R.peer();
    Proofs Value;
    auto Summary = local_.Summary();
    if (Request.size() > 65536 || !R.valid_ || !R.rest_.empty() || Kind != "start" || Nonce.size() != 32
        || !remote_.Valid() || self_.id_ == remote_.id_ || Session.size() < 32 || Session.size() > 64
        || AttemptId.size() != 16 || Random.size() != 32
        || !Value.derive(secret_, AttemptId, Nonce, Random, Session, remote_, self_, Summary)) {
        resetAttempt();
        return {};
    }
    if (!remaining_) secret_.Clear();
    session_ = std::move(Session);
    expected_ = std::move(Value.a_);
    return pack({"challenge", AttemptId, Random}) + encode(self_) + pack({Summary, Value.b_.View()});
}

bool detail::VerifyProof(QByteArrayView Packet, const Secret<32>& Expected)
{
    Reader R{Packet};
    auto Kind = R.next(), Mac = R.next();
    return R.valid_ && R.rest_.empty() && Kind == "proof" && Mac.size() == 32
        && !CRYPTO_memcmp(Mac.constData(), Expected.View().data(), 32);
}

std::optional<Pending> Receiver::Finish(QByteArrayView Proof, QByteArrayView Session, qint64 Now)
{
    std::lock_guard Guard(lock_);
    if (!live(Now) || session_.isEmpty() || session_ != Session) return {};
    auto Value = std::move(expected_);
    resetAttempt();
    if (!detail::VerifyProof(Proof, Value)) return {};
    remaining_ = 0;
    secret_.Clear();
    return Pending{remote_, local_, Session.toByteArray(), opened_ + 600000};
}

void Receiver::Abort(QByteArrayView Session)
{
    std::lock_guard Guard(lock_);
    if (session_ == Session) resetAttempt();
}
}
