#pragma once

/// 모듈
#include "remoteDocument.hpp"

/// 고유 라이브러리
#include "UniqueLibs/scratchSession.hpp"

/// 공통 라이브러리
#include "commonLibs/Qt/sha256.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QBuffer>
#include <QTemporaryFile>
#include <QUuid>

namespace hc::document
{
// Retain the precise serialized revision. Large saves compare two local
// scratch files in bounded chunks, independent of ongoing editor input.
struct PeerCopy
{
    std::shared_ptr<QTemporaryFile> file_;
    QByteArray bytes_, hash_;
    static constexpr int Block = 512 * 1024;

    std::unique_ptr<QIODevice> Open() const
    {
        std::unique_ptr<QIODevice> Stream;
        if (file_) Stream = std::make_unique<QFile>(file_->fileName());
        else {
            auto Buffer = std::make_unique<QBuffer>();
            Buffer->setData(bytes_);
            Stream = std::move(Buffer);
        }
        if (!Stream->open(QIODevice::ReadOnly)) return {};
        return Stream;
    }

    static storage::Result<QByteArray> Hash(const remote::Endpoint& Server, const storage::EntrySnapshot& Entry,
        storage::OperationContext Context)
    {
        if (!Entry.id_.revision_) return Server.Fail("save.changed", storage::ErrorCategory::StaleRevision);
        auto Token = Entry.hints_.contains("linkReadToken") ? Entry.hints_.at("linkReadToken") : Entry.id_.revision_->token_;
        auto R = Server.Call("fs.hash", {{1, remote::Uri(Entry.locator_)}, {5, QByteArray::fromStdString(Token)}}, Context);
        if (!R.HasValue()) return R.Failure();
        auto Hex = R.Value().fields_.value(2).toByteArray();
        auto Value = QByteArray::fromHex(Hex);
        if (Value.size() != 32 || Value.toHex() != Hex) return Server.Fail("protocol.version");
        return Value;
    }

    // Avoid sending the unchanged middle between distant in-place edits.
    // Fall back to the streamed span when a fragmented edit exceeds one frame.
    static QCborArray Substitutions(QIODevice& Left, QIODevice& Right, qint64 Head, qint64 Length,
        std::stop_token Stop)
    {
        QCborArray Parts;
        if (!Left.seek(Head) || !Right.seek(Head)) return {};
        qint64 Payload = 0;
        for (qint64 Pos = 0; Pos < Length; Pos += Block) {
            if (Stop.stop_requested()) return {};
            auto Count = qMin<qint64>(Block, Length - Pos);
            auto A = Left.read(Count), B = Right.read(Count);
            if (A.size() != Count || B.size() != Count) return {};
            if (A == B) continue;
            for (qsizetype I = 0; I < Count;) {
                if (A.at(I) == B.at(I)) { ++I; continue; }
                const auto Start = I;
                while (I < Count && A.at(I) != B.at(I)) ++I;
                Payload += I - Start;
                if (Parts.size() >= 4096 || Payload > Block) return {};
                Parts.append(QCborMap{{1, Head + Pos + Start}, {2, I - Start}, {3, B.mid(Start, I - Start)}});
            }
        }
        return Parts;
    }

    static storage::Result<LocalSaveResult> Save(const RemoteDocument& Doc, const storage::EntrySnapshot& Entry,
        const QByteArray& Before, const std::optional<TextSnapshot>& Snapshot, const QByteArray& Bytes,
        storage::OperationContext C, bool Replace)
    {
        using namespace storage;
        auto& Server = Doc.server_;
        auto Original = Doc.peerCopy_;
        auto Stale = Server.Fail("save.changed", ErrorCategory::StaleRevision);
        bool Recovered = false;
        if (Doc.pendingCopy_ && !Replace) {
            auto Current = Server.Stat(*remote::Parse(Doc.path_), C);
            if (!Current.HasValue()) return Current.Failure();
            auto Actual = Hash(Server, Current.Value(), C);
            if (!Actual.HasValue()) return Actual.Failure();
            if (Actual.Value() == Doc.pendingCopy_->hash_) {
                Original = Doc.pendingCopy_;
                Recovered = true;
            } else if (Actual.Value() != Before) return Stale;
            Doc.pendingCopy_.reset();
        }
        if (!Original || Replace || (!Recovered && Original->hash_ != Before)) {
            // Recovery and explicit overwrite need the exact bytes of the confirmed version.
            auto Fresh = Doc;
            auto Read = Fresh.Read(C, false, true, LargeTextOptions(true), {});
            if (!Read.HasValue()) return Read.Failure();
            if (!Fresh.peerCopy_ || (Replace && Fresh.entry_.id_.revision_ != Entry.id_.revision_)) return Stale;
            Original = Fresh.peerCopy_;
        }
        if (!Recovered && !Replace && Original->hash_ != Before) return Stale;
        auto New = std::make_shared<PeerCopy>();
        auto Size = Snapshot ? Snapshot->SerializedSize() : quint64(Bytes.size());
        if (Size > 5ULL << 30) return Server.Fail("document-text-too-large", ErrorCategory::BudgetExceeded);
        auto Scratch = Server.Fail("document-scratch-space", ErrorCategory::Unavailable);
        if (Size > (8 << 20)) {
            New->file_ = std::make_shared<QTemporaryFile>(scratch::Session::Current().Template("remote-edit"));
            if (!New->file_->open()) return Scratch;
        }
        crypto::Sha256 Digest;
        auto Write = [&](QByteArrayView Chunk) {
            if (C.stopToken_.stop_requested()) return false;
            Digest.AddData(Chunk);
            if (New->file_) return New->file_->write(Chunk.data(), Chunk.size()) == Chunk.size();
            New->bytes_.append(Chunk);
            return true;
        };
        bool Serialized = Snapshot ? Snapshot->ForEachSerialized([&](std::string_view Part) {
            return Write(QByteArrayView(Part.data(), qsizetype(Part.size())));
        }) : Write(Bytes);
        if (!Serialized) return Scratch;
        if (New->file_) {
            if (!New->file_->flush()) return Scratch;
            New->file_->close();
        }
        New->hash_ = Digest.Result();
        auto Left = Original->Open(), Right = New->Open();
        if (!Left || !Right || quint64(Right->size()) != Size) return Scratch;
        auto Common = qMin(Left->size(), Right->size());
        auto Same = [&](bool Back, qint64 Limit) -> qint64 {
            qint64 N = 0;
            while (N < Limit) {
                if (C.stopToken_.stop_requested()) return -1;
                auto Count = qMin<qint64>(Block, Limit - N);
                auto Read = [&](QIODevice& In) {
                    if (!In.seek(Back ? In.size() - N - Count : N)) return QByteArray{};
                    return In.read(Count);
                };
                auto A = Read(*Left), B = Read(*Right);
                if (A.size() != Count || B.size() != Count) return -1;
                if (A != B) {
                    if (Back) return N + (std::mismatch(A.crbegin(), A.crend(), B.crbegin()).first - A.crbegin());
                    return N + (std::mismatch(A.cbegin(), A.cend(), B.cbegin()).first - A.cbegin());
                }
                N += Count;
            }
            return N;
        };
        auto Head = Same(false, Common);
        if (Head < 0) return Scratch;
        auto Tail = Same(true, Common - Head);
        if (Tail < 0 || !Right->seek(Head)) return Scratch;
        auto Removed = Left->size() - Head - Tail, Inserted = Right->size() - Head - Tail;
        auto Ticket = QUuid::createUuid().toRfc4122();
        bool Acknowledged = false;
        std::optional<Error> Lost;
        if (Removed || Inserted) {
            auto Parts = Removed == Inserted && Inserted > 32
                ? Substitutions(*Left, *Right, Head, Inserted, C.stopToken_) : QCborArray{};
            if (Parts.isEmpty() && !Right->seek(Head)) return Scratch;
            qint64 Done = 0;
            do {
                if (auto Error = C.Check(Server.Id())) return *Error;
                auto Count = Parts.isEmpty() ? qMin<qint64>(Block, Inserted - Done) : Inserted;
                auto Ranges = Parts;
                if (Ranges.isEmpty()) {
                    auto Data = Right->read(Count);
                    if (Data.size() != Count) return Scratch;
                    Ranges.append(QCborMap{{1, Head}, {2, Removed}, {3, Data}});
                }
                QCborMap Args{{1, Doc.path_}, {3, Original->hash_}, {4, Ranges}, {5, qint64(Size)}, {6, New->hash_}};
                if (Parts.isEmpty() && Inserted > Block) {
                    Args.insert(7, Ticket);
                    Args.insert(8, Done);
                    Args.insert(9, Inserted);
                }
                auto Reply = Server.Call("edit.patch", Args, C, true);
                Done += Count;
                if (!Reply.HasValue()) {
                    if (Done != Inserted || Reply.Failure().category_ != ErrorCategory::Unavailable) return Reply.Failure();
                    Doc.pendingCopy_ = New;
                    Lost = Reply.Failure();
                    break;
                }
                if (Done < Inserted) {
                    if (Reply.Value().fields_.value(2).toInteger(-1) != Done) return Server.Fail("protocol.version");
                } else Acknowledged = Reply.Value().fields_.value(1).toByteArray() == New->hash_;
                if (C.reportProgress_) C.reportProgress_({quint64(Done), 0, 0, quint64(Inserted), {}});
            } while (Done < Inserted);
        }
        // An interrupted reply may follow a successful rename. Never resend a patch.
        auto Current = Server.Stat(*remote::Parse(Doc.path_), C);
        if (!Acknowledged) {
            if (!Current.HasValue()) return Lost.value_or(Current.Failure());
            auto Verified = Hash(Server, Current.Value(), C);
            if (!Verified.HasValue()) return Lost.value_or(Verified.Failure());
            if (Verified.Value() != New->hash_) return Lost.value_or(Stale);
        }
        LocalSaveResult Result;
        Result.hash_ = New->hash_;
        Result.receipt_.destination_ = *remote::Parse(Doc.path_);
        if (Current.HasValue()) Result.source_ = Current.Value();
        else Result.receipt_.cleanupErrors_.push_back(Current.Failure());
        Doc.pendingCopy_.reset();
        Doc.peerCopy_ = New;
        return Result;
    }
};
}
