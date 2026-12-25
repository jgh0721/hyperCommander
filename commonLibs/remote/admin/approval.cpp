#include "stdafx.h"
#include "approval.hpp"

/// 공통 라이브러리
#include "../wire/protocol.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCryptographicHash>
#include <qt_windows.h>
#include <bcrypt.h>

namespace hc::remote::admin
{
namespace
{
QByteArray digest(const QByteArray& Bytes)
{
    return QCryptographicHash::hash(Bytes, QCryptographicHash::Sha256);
}

QStringList path(QCborValue Value)
{
    QStringList Result;
    for (const auto& V : Value.toArray()) Result.append(V.toString());
    return Result;
}

bool valid(const Context& C)
{
    return C.a_.size() == 16 && C.b_.size() == 16 && C.a_ != C.b_ && C.install_.size() == 16
        && !C.sid_.isEmpty() && C.sid_.size() <= 184 && !C.logon_.isEmpty() && C.logon_.size() <= 256
        && C.key_.size() == 72 && C.generation_ > 0;
}
}

QByteArray Job::EncodeJob() const
{
    if (job_.size() != 16 || operation_.size() != 16 || action_ < 0 || action_ > 255 || items_.isEmpty()
        || items_.size() > 256) return {};
    QCborArray List;
    for (const auto& I : items_) {
        if (I.options_ < 0 || I.sourceRoot_ < 0 || I.sourceRoot_ >= 64 || I.targetRoot_ < 0 || I.targetRoot_ >= 64
            || I.payload_.size() > 8192 || I.acl_.size() > 8192 || (I.source_.isEmpty() && I.target_.isEmpty())) return {};
        for (const auto* Path : {&I.source_, &I.target_}) {
            if (Path->size() > 128) return {};
            for (const auto& Part : *Path)
                if (Part.isEmpty() || Part.size() > 255 || Part.contains(QChar::Null)) return {};
        }
        List.append(QCborArray{QCborArray::fromStringList(I.source_), QCborArray::fromStringList(I.target_),
            I.sourceId_, I.sourceRevision_, I.targetId_, I.targetRevision_, I.acl_, I.options_, I.sourceRoot_, I.targetRoot_, I.payload_});
    }
    auto Bytes = Encode({{1, job_}, {2, operation_}, {3, action_}, {4, List}});
    return Bytes.size() <= 512 * 1024 ? Bytes : QByteArray();
}

std::optional<Job> Job::Parse(const QByteArray& Bytes)
{
    auto M = Decode(Bytes);
    if (!M || M->size() != 4) return {};
    Job Value{M->value(1).toByteArray(), M->value(2).toByteArray(), int(M->value(3).toInteger(-1))};
    for (auto Entry : M->value(4).toArray()) {
        auto A = Entry.toArray();
        if (A.size() != 11) return {};
        Value.items_.append(Item{path(A[0]), path(A[1]), A[2].toByteArray(), A[3].toByteArray(),
            A[4].toByteArray(), A[5].toByteArray(), A[6].toByteArray(), A[7].toInteger(-1),
            int(A[8].toInteger(-1)), int(A[9].toInteger(-1)), A[10].toByteArray()});
    }
    if (Value.EncodeJob() != Bytes) return {};
    return Value;
}

QByteArray Challenge::Body() const
{
    const auto& C = context_;
    const auto Request = job_.EncodeJob();
    if (!valid(C) || Request.isEmpty() || nonce_.size() != 32 || issued_ < 0 || issued_ > INT64_MAX - 120000)
        return {};
    auto Fields = Decode(Request);
    if (!Fields) return {};
    const auto List = Fields->value(4).toCbor();
    return Encode({{1, 1}, {2, C.a_}, {3, C.b_}, {4, C.install_}, {5, C.sid_}, {6, C.logon_},
        {7, C.generation_}, {8, C.key_}, {9, Request}, {10, nonce_}, {11, issued_}, {12, issued_ + 120000},
        {13, qint64(job_.items_.size())}, {14, digest(List)}});
}

std::optional<Challenge> Challenge::Parse(const QByteArray& Bytes)
{
    auto M = Decode(Bytes);
    if (!M || M->size() != 14) return {};
    auto Request = Job::Parse(M->value(9).toByteArray());
    if (!Request) return {};
    auto Field = [&](int I) { return M->value(I).toByteArray(); };
    Challenge Value{{Field(2), Field(3), Field(4), Field(5), Field(6), Field(8), M->value(7).toInteger()},
        *Request, Field(10), M->value(11).toInteger(-1)};
    if (Value.Body() != Bytes) return {};
    return Value;
}

Ledger::Ledger(QString File)
{
    HANDLE H = CreateFileW(File.toStdWString().c_str(), FILE_APPEND_DATA | SYNCHRONIZE | GENERIC_WRITE,
        0, nullptr, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    BY_HANDLE_FILE_INFORMATION Info{};
    if (H == INVALID_HANDLE_VALUE) return;
    if (!GetFileInformationByHandle(H, &Info) || Info.nNumberOfLinks != 1
        || (Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !SetFilePointerEx(H, {}, nullptr, FILE_END))
        CloseHandle(H);
    else handle_ = H;
}

Ledger::~Ledger()
{
    if (handle_) CloseHandle(handle_);
}

bool Ledger::append(char Action, const QByteArray& Nonce)
{
    const auto Entry = QByteArray(1, Action) + digest(Nonce);
    DWORD Count{};
    return handle_ && WriteFile(handle_, Entry.constData(), DWORD(Entry.size()), &Count, nullptr)
        && Count == Entry.size() && FlushFileBuffers(handle_);
}

void Ledger::Register(Context Allowed)
{
    std::lock_guard Guard(lock_);
    pending_.removeIf([&](auto I) { return I.value().context_.a_ == Allowed.a_; });
    peers_.remove(Allowed.a_);
    if (valid(Allowed)) peers_.insert(Allowed.a_, Allowed);
}

void Ledger::Revoke(QByteArrayView Peer)
{
    std::lock_guard Guard(lock_);
    peers_.remove(Peer.toByteArray());
    pending_.removeIf([&](auto I) { return I.value().context_.a_ == Peer; });
}

std::optional<Challenge> Ledger::Issue(const Context& Current, const Job& Request, qint64 Now)
{
    std::lock_guard Guard(lock_);
    if (!valid(Current) || peers_.value(Current.a_) != Current) return {};
    pending_.removeIf([&](auto I) { return Now >= I.value().issued_ + 120000; });
    if (pending_.size() >= 128) return {};
    Challenge Value{Current, Request, QByteArray(32, 0), Now};
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(Value.nonce_.data()), 32, BCRYPT_USE_SYSTEM_PREFERRED_RNG)
        || pending_.contains(Value.nonce_) || Value.Body().isEmpty() || !append('I', Value.nonce_)) return {};
    pending_.insert(Value.nonce_, Value);
    return Value;
}

Result Ledger::Consume(const Context& Current, const Signed& Approval, qint64 Now)
{
    auto Value = Challenge::Parse(Approval.body_);
    if (!Value) return Result::Invalid;
    std::lock_guard Guard(lock_);
    if (peers_.value(Value->context_.a_) != Current || Current != Value->context_) return Result::Revoked;
    auto It = pending_.find(Value->nonce_);
    if (It == pending_.end()) return Result::Unknown;
    if (It->issued_ > Now || Now >= It->issued_ + 120000) {
        pending_.erase(It);
        return Result::Expired;
    }
    if (It->Body() != Approval.body_) return Result::Changed;
    if (!Approval.Verify(Current.key_)) return Result::Signature;
    pending_.erase(It);
    return append('C', Value->nonce_) ? Result::Accepted : Result::Storage;
}
}
