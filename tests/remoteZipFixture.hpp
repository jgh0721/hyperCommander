#pragma once
#include "commonLibs/storage/writableStorage.hpp"
#include <QByteArray>
#include <QtEndian>

// Raw ZIP fixtures with full control over headers, and a writer which fails at a
// chosen step while a remote archive is assembled.
namespace remoteZip {
struct Entry {
    QByteArray name_, payload_, localExtra_, centralExtra_, comment_;
    quint16 flags_ = 0, madeBy_ = 20;
    quint32 attributes_ = 0x20;
    bool descriptor_ = false;
    QByteArray gap_; // bytes which belong to no member
};
inline quint32 Crc(const QByteArray& Bytes) {
    static const auto Table = [] { std::array<quint32, 256> T{}; for (quint32 I = 0; I < 256; ++I) { auto V = I; for (int B = 0; B < 8; ++B) V = (V >> 1) ^ ((V & 1) ? 0xedb88320u : 0); T[I] = V; } return T; }();
    quint32 Value = 0xffffffff; for (const char Byte : Bytes) Value = (Value >> 8) ^ Table[(Value ^ quint8(Byte)) & 255]; return Value ^ 0xffffffff;
}
inline QByteArray Numbers(std::initializer_list<std::pair<int, quint64>> Values) {
    QByteArray Out; for (const auto& [Bytes, Value] : Values) for (int I = 0; I < Bytes; ++I) Out += char(Value >> (I * 8)); return Out;
}
inline QByteArray Write(const std::vector<Entry>& Entries, const QByteArray& Comment = {}, const QByteArray& Prefix = {}) {
    constexpr quint32 Time = 0x5c97'6b2a; // 2026-04-23 13:25:20
    QByteArray Out = Prefix, Central;
    for (const auto& E : Entries) {
        const auto At = quint32(Out.size()), Size = quint32(E.payload_.size()), Check = Crc(E.payload_);
        const auto Flags = quint16(E.flags_ | (E.descriptor_ ? 8 : 0));
        Out += Numbers({{4, 0x04034b50}, {2, 20}, {2, Flags}, {2, 0}, {4, Time}, {4, E.descriptor_ ? 0 : Check}, {4, E.descriptor_ ? 0 : Size}, {4, E.descriptor_ ? 0 : Size}, {2, quint64(E.name_.size())}, {2, quint64(E.localExtra_.size())}});
        Out += E.name_ + E.localExtra_ + E.payload_;
        if (E.descriptor_) Out += Numbers({{4, 0x08074b50}, {4, Check}, {4, Size}, {4, Size}});
        Out += E.gap_;
        Central += Numbers({{4, 0x02014b50}, {2, E.madeBy_}, {2, 20}, {2, Flags}, {2, 0}, {4, Time}, {4, Check}, {4, Size}, {4, Size}, {2, quint64(E.name_.size())}, {2, quint64(E.centralExtra_.size())}, {2, quint64(E.comment_.size())}, {2, 0}, {2, 0}, {4, E.attributes_}, {4, At}});
        Central += E.name_ + E.centralExtra_ + E.comment_;
    }
    const auto At = quint32(Out.size()); const auto Count = quint64(Entries.size()), Bytes = quint64(Central.size());
    if (Count >= 0xffff) Central += Numbers({{4, 0x06064b50}, {8, 44}, {2, 45}, {2, 45}, {8, 0}, {8, Count}, {8, Count}, {8, Bytes}, {8, At}, {4, 0x07064b50}, {4, 0}, {8, At + Bytes}, {4, 1}});
    const auto Short = std::min<quint64>(Count, 0xffff);
    return Out + Central + Numbers({{4, 0x06054b50}, {4, 0}, {2, Short}, {2, Short}, {4, Bytes}, {4, At}, {2, quint64(Comment.size())}}) + Comment;
}

using namespace hc::storage;
struct Fault {
    enum class Kind { None, Refuse, Disconnect, Cancel, Mismatch } kind_ = Kind::None;
    int request_ = 0; // of the server, counted from 0
    std::stop_source stop_;
    int requests_ = 0, sessions_ = 0, aborted_ = 0;
};
class FaultySession final : public IWriteSession {
public:
    FaultySession(std::unique_ptr<IWriteSession> Inner, std::shared_ptr<Fault> Plan) : inner_(std::move(Inner)), fault_(std::move(Plan)) {}
    Result<Unit> Append(std::span<const std::byte> Bytes, OperationContext Context) override { return inner_->Append(Bytes, std::move(Context)); }
    Result<ServerCopyStep> AppendFromServer(const ServerCopyKey& Key, std::uint64_t Offset, std::uint64_t Bytes, OperationContext Context) override {
        if (fault_->requests_++ == fault_->request_) switch (fault_->kind_) {
        case Fault::Kind::Refuse: return ServerCopyStep{};
        case Fault::Kind::Disconnect: return Error{ErrorCategory::Unavailable, "win32:64", {"smb"}};
        case Fault::Kind::Cancel: fault_->stop_.request_stop(); break;
        default: break;
        }
        return inner_->AppendFromServer(Key, Offset, Bytes, std::move(Context));
    }
    Result<bool> CheckWritten(const std::vector<WrittenBytes>& Parts, OperationContext Context) override {
        if (fault_->kind_ != Fault::Kind::Mismatch) return inner_->CheckWritten(Parts, std::move(Context));
        // The real comparison has to notice one different byte.
        auto Changed = Parts; Changed.back().bytes_.back() ^= std::byte{1};
        return inner_->CheckWritten(Changed, std::move(Context));
    }
    bool CanProduceContent(OperationContext Context) const override { return inner_->CanProduceContent(std::move(Context)); }
    Result<Unit> SetMetadata(FileMetadata Metadata, OperationContext Context) override { return inner_->SetMetadata(Metadata, std::move(Context)); }
    Result<WriteReceipt> Commit(OperationContext Context) override { return inner_->Commit(std::move(Context)); }
    Result<Unit> Abort() override { ++fault_->aborted_; return inner_->Abort(); }
private:
    std::unique_ptr<IWriteSession> inner_;
    std::shared_ptr<Fault> fault_;
};
class FaultyWriter final : public IWritableStorage {
public:
    FaultyWriter(std::shared_ptr<IWritableStorage> Inner, std::shared_ptr<Fault> Plan) : inner_(std::move(Inner)), fault_(std::move(Plan)) {}
    ProviderId Id() const override { return inner_->Id(); }
    Result<SupportDecision> Supports(Mutation Operation, Locator At, OperationContext Context) override { return inner_->Supports(Operation, std::move(At), std::move(Context)); }
    Result<std::optional<EntrySnapshot>> Inspect(Locator At, OperationContext Context) override { return inner_->Inspect(std::move(At), std::move(Context)); }
    Result<std::unique_ptr<IWriteSession>> BeginWrite(Locator At, DestinationExpectation Expected, OperationContext Context) override {
        auto Session = inner_->BeginWrite(std::move(At), std::move(Expected), std::move(Context)); if (!Session.HasValue()) return Session;
        ++fault_->sessions_; return std::unique_ptr<IWriteSession>(new FaultySession(std::move(Session.Value()), fault_));
    }
    Result<Unit> MakeDirectory(Locator At, OperationContext Context) override { return inner_->MakeDirectory(std::move(At), std::move(Context)); }
    Result<Unit> Remove(EntrySnapshot Entry, OperationContext Context) override { return inner_->Remove(std::move(Entry), std::move(Context)); }
    Result<Unit> Rename(EntrySnapshot Entry, Locator To, OperationContext Context) override { return inner_->Rename(std::move(Entry), std::move(To), std::move(Context)); }
private:
    std::shared_ptr<IWritableStorage> inner_;
    std::shared_ptr<Fault> fault_;
};
}
