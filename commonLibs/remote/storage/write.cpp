#include "stdafx.h"
#include "write.hpp"
#include "smallFiles.hpp"

/// 공통 라이브러리
#include "commonLibs/Qt/sha256.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QUuid>
#include <QElapsedTimer>
#include <QDateTime>
#include <charconv>

namespace hc::remote
{
    using namespace storage;
    namespace
    {
        QByteArray token(const std::optional<ResourceRevision> &R)
        {
            return R ? QByteArray::fromStdString(R->token_) : QByteArray();
        }
        QString uuid()
        {
            return QUuid::createUuid().toString(QUuid::WithoutBraces);
        }
        std::optional<Location> stageName(const Location &Target, bool Unique)
        {
            auto Folder = Parent(Target);
            if (!Folder) return {};
            auto Name = QByteArray::fromPercentEncoding(Uri(Target).section('/', -1).toLatin1());
            auto Suffix = (Unique ? "." + uuid().toLatin1() : QByteArray()) + ".hc-part";
            return Child(*Folder, "." + Name.left(254 - Suffix.size()) + Suffix);
        }
        Result<Unit> change(const Endpoint &S, QString Op, QCborMap Fields, OperationContext C)
        {
            auto R = S.Call(Op, Fields, C, true);
            if (!R.HasValue())
                return R.Failure();
            return Unit{};
        }
        Result<Unit> remove(const Endpoint &S, const EntrySnapshot &E, OperationContext C)
        {
            if (!S.Owns(E.locator_) || !Parent(E.locator_) || E.id_.providerId_ != S.Id() || !E.id_.revision_)
                return S.Fail();
            QCborMap Args{{1, Uri(E.locator_)}, {3, 5}, {4, E.directory_ && !(E.attributes_ & 0x400)},
                          {5, token(E.id_.revision_)}};
            if (auto It = E.hints_.find("posix.mode"); It != E.hints_.end())
                Args.insert(6, QString::fromStdString(It->second).toInt());
            Args.insert(7, int(C.allowReadOnlyRemoval_));
            return change(S, "fs.write", Args, C);
        }
        Result<Unit> rename(const Endpoint &S, const EntrySnapshot &E, const Location &To, DestinationExpectation Expected,
                            OperationContext C, bool Publish = false, QCborMap* Stat = nullptr, bool Grouped = false)
        {
            if (!S.Owns(E.locator_) || !S.Owns(To) || !Parent(To) || !Parent(E.locator_) || !E.id_.revision_ ||
                E.id_.providerId_ != S.Id() || Expected.exists_ != Expected.revision_.has_value() ||
                (Expected.exists_ && token(Expected.revision_).isEmpty()))
                return S.Fail();
            QCborMap Args{{1, Uri(E.locator_)}, {3, Uri(To)}, {4, token(Expected.revision_)}, {5, token(E.id_.revision_)}};
            if (Publish && S.peer_ && Expected.exists_) Args.insert(6, true);
            if (!Stat || (!S.peer_ && !Grouped) || Expected.exists_)
                return change(S, "fs.rename", Args, C);
            Args.insert(7, true);
            auto R = S.Call("fs.rename", Args, C, true);
            if (!R.HasValue())
                return R.Failure();
            *Stat = R.Value().fields_.value(2).toMap();
            return Unit{};
        }
        Result<Unit> attributes(const Endpoint &S, const EntrySnapshot &E, int Mode, qint64 Time, OperationContext C)
        {
            if (!S.Owns(E.locator_) || E.attributes_ & 0x400 || !E.id_.revision_ || Mode > 07777 || (!S.peer_ && Time > UINT32_MAX))
                return S.Fail();
            return change(S, "fs.attrs", {{1, Uri(E.locator_)}, {3, Mode}, {4, Time}, {5, token(E.id_.revision_)}}, C);
        }
        struct Output final : IWriteSession
        {
            Endpoint server_;
            Location target_, stage_, requested_;
            std::optional<EntrySnapshot> existing_, link_;
            Result<Unit> resolveTarget(OperationContext C)
            {
                requested_ = target_;
                if (!expected_.exists_)
                    return Unit{};
                auto E = server_.Stat(target_, C);
                if (!E.HasValue())
                    return E.Failure();
                auto Changed = server_.Fail("save.changed", ErrorCategory::StaleRevision);
                if (E.Value().id_.revision_ != expected_.revision_)
                    return Changed;
                if (E.Value().attributes_ & 0x400)
                {
                    link_ = E.Value();
                    auto Target = LinkLocation(server_, *link_);
                    if (!Target)
                        return Changed;
                    target_ = *Target;
                    E = server_.Stat(target_, C);
                    if (!E.HasValue())
                        return E.Failure();
                    expected_.revision_ = E.Value().id_.revision_;
                }
                if (E.Value().directory_ || E.Value().attributes_ & 0x400)
                    return Changed;
                existing_ = E.Value();
                if (auto I = existing_->hints_.find("posix.mode"); I != existing_->hints_.end())
                {
                    int Mode = 0;
                    if (std::from_chars(I->second.data(), I->second.data() + I->second.size(), Mode).ec != std::errc{})
                        return Changed;
                    mode_ = Mode & 0777;
                }
                return Unit{};
            }
            // Optional snapshot captured by the editor when opening a file.
            std::optional<SaveBaseline> baseline_;
            Result<QByteArray> originalHash(OperationContext C)
            {
                auto Result = server_.Call("fs.hash", {{1, Uri(target_)}, {5, token(expected_.revision_)}}, C);
                if (Result.HasValue())
                {
                    auto Hex = Result.Value().fields_.value(2).toByteArray();
                    if (Hex.size() != 64 || QByteArray::fromHex(Hex).toHex() != Hex)
                        return server_.Fail("protocol.version");
                    return QByteArray::fromHex(Hex);
                }
                if (Result.Failure().category_ != ErrorCategory::Unsupported)
                    return Result.Failure();
                auto Stream = MakeReader(server_)->OpenRead(existing_->id_, C).get();
                if (!Stream.HasValue())
                    return Stream.Failure();
                crypto::Sha256 Hash;
                for (;;)
                {
                    auto Part = Stream.Value()->Read(FileWindow, C).get();
                    if (!Part.HasValue())
                        return Part.Failure();
                    const auto &B = Part.Value().bytes_;
                    Hash.AddData(QByteArrayView(reinterpret_cast<const char *>(B.data()), B.size()));
                    if (Part.Value().eof_)
                        return Hash.Result();
                }
            }
            DestinationExpectation expected_;
            QString epoch_, handle_;
            uint64_t written_ = 0;
            bool committed_ = false, preserve_ = false, aborted_ = false, verify_ = false, verified_ = false;
            int mode_ = -1;
            qint64 time_ = -1;
            EntrySnapshot source_;
            crypto::Sha256 sourceHash_, stageHash_;
            std::shared_ptr<IReadStream> verifyStream_;
            std::optional<EntrySnapshot> prepared_;
            // A journal row binds the stage to its original source and confirmed
            // byte count. A lost rename reply is never permission to publish again.
            WriteCheckpoint save_;
            std::optional<uint64_t> row_;
            std::string transaction_ = uuid().toStdString();
            crypto::Sha256 confirmed_, recheck_;
            QElapsedTimer lastSaved_;
            uint64_t savedBytes_ = 0;
            std::shared_ptr<const WriteRecoveryRecord> recovery_;
            std::optional<EntrySnapshot> candidate_;
            std::shared_ptr<IReadStream> checking_;
            uint64_t matched_ = 0, resumeEnd_ = 0;
            QByteArray digest_, sourceTag_;
            bool copied_ = false, grouped_ = false;
            Result<Unit> checkpoint(WritePhase Phase)
            {
                if (!save_)
                    return Unit{};
                auto Digest = copied_ ? QByteArray("-") : confirmed_.Result().toHex();
                auto Stamp = "sftp-v1:" + QByteArray::number(qulonglong(written_)) + ":" + Digest + ":" + sourceTag_;
                WriteRecoveryRecord Record{
                    transaction_, target_, stage_, target_, Stamp.toStdString(), token(expected_.revision_).toStdString(),
                    Phase};
                auto Saved = save_(Record, row_);
                if (!Saved.HasValue())
                    return Saved.Failure();
                row_ = Saved.Value();
                lastSaved_.start();
                savedBytes_ = written_;
                return Unit{};
            }
            Result<Unit> restore(const WriteRecoveryRecord &Record)
            {
                auto Parts = QByteArray::fromStdString(Record.stageIdentity_).split(':');
                bool Ok = false;
                if (Parts.size() != 4 || Parts[0] != "sftp-v1" || Parts[2].size() != 64 || Parts[3] != sourceTag_ ||
                    sourceTag_.isEmpty() || Record.transaction_.empty() || Record.phase_ != WritePhase::Writing ||
                    Record.originalIdentity_ != token(expected_.revision_).toStdString() || Record.destination_ != target_ ||
                    !server_.Owns(Record.stage_) || !Parent(target_) || Parent(Record.stage_) != Parent(target_) ||
                    Record.stage_ == target_ || !Record.stage_.root_.ends_with(".hc-part"))
                    return server_.Fail("recovery.invalid", ErrorCategory::StaleRevision);
                resumeEnd_ = Parts[1].toULongLong(&Ok);
                if (!Ok || resumeEnd_ > source_.size_)
                    return server_.Fail("recovery.invalid", ErrorCategory::StaleRevision);
                digest_ = Parts[2];
                stage_ = Record.stage_;
                transaction_ = Record.transaction_;
                return Unit{};
            }
            Result<CopyResumeProgress> AdvanceCopyResume(IReadStream &Source, OperationContext C) override
            {
                if (!recovery_)
                    return CopyResumeProgress{};
                return AdvanceReconnect(Source, matched_, resumeEnd_, C);
            }
            Result<CopyResumeProgress> AdvanceReconnect(IReadStream &Source, uint64_t At, uint64_t End,
                                                        OperationContext C) override
            {
                preserve_ = true;
                auto Changed = server_.Fail("copy-resume-mismatch", ErrorCategory::StaleRevision);
                constexpr uint64_t ResumeWindow = 1024 * 1024;
                uint64_t Tail = End > ResumeWindow ? End - ResumeWindow : 0;
                if (!At)
                {
                    matched_ = 0;
                    recheck_.Reset();
                    checking_.reset();
                    if (!handle_.isEmpty())
                    {
                        auto Closed = sync(C, true);
                        if (!Closed.HasValue() && Closed.Failure().code_ != "stream.stale")
                            return Closed.Failure();
                        handle_.clear();
                    }
                    auto E = server_.Stat(stage_, C);
                    if (!E.HasValue())
                        return E.Failure();
                    if (E.Value().directory_ || E.Value().attributes_ & 0x400 || E.Value().size_ < End ||
                        E.Value().size_ > source_.size_)
                        return Changed;
                    candidate_ = E.Value();
                    // Live sessions already carry their digest. Only a recovered
                    // job needs to rebuild its digest from the local source.
                    if (!recovery_ && Tail)
                    {
                        auto Sought = Source.Seek(Tail, C).get();
                        if (!Sought.HasValue())
                            return Sought.Failure();
                        matched_ = At = Tail;
                    }
                    if (recovery_ && source_.locator_.kind_ == LocatorKind::Plugin && Tail)
                        return Changed;
                    if (End)
                    {
                        auto Opened = MakeReader(server_)->OpenRead(E.Value().id_, C).get();
                        if (!Opened.HasValue())
                            return Opened.Failure();
                        checking_ = Opened.Value();
                        auto Sought = checking_->Seek(Tail, C).get();
                        if (!Sought.HasValue())
                            return Sought.Failure();
                    }
                }
                if (At != matched_ || At > End || !candidate_)
                    return Changed;
                if (At < End)
                {
                    auto A = Source.Read(size_t(std::min<uint64_t>(End - At, FileWindow)), C).get();
                    if (!A.HasValue())
                        return A.Failure();
                    auto &Bytes = A.Value().bytes_;
                    if (Bytes.empty() || Bytes.size() > End - At)
                        return Changed;
                    if (At + Bytes.size() > Tail)
                    {
                        auto Skip = size_t(At < Tail ? Tail - At : 0);
                        auto B = checking_->Read(Bytes.size() - Skip, C).get();
                        if (!B.HasValue())
                            return B.Failure();
                        if (!std::equal(B.Value().bytes_.begin(), B.Value().bytes_.end(), Bytes.begin() + Skip, Bytes.end()))
                            return Changed;
                    }
                    auto View = QByteArrayView(reinterpret_cast<const char *>(Bytes.data()), Bytes.size());
                    recheck_.AddData(View);
                    if (recovery_)
                    {
                        confirmed_.AddData(View);
                        if (verify_)
                            sourceHash_.AddData(View);
                    }
                    matched_ += Bytes.size();
                    if (matched_ < End)
                        return CopyResumeProgress{false, matched_};
                }
                if (recovery_ && recheck_.Result().toHex() != digest_)
                    return Changed;
                if (End && (server_.peer_ || recovery_ || save_))
                {
                    auto Hash = server_.Call("fs.hash",
                                             {{1, Uri(stage_)}, {5, token(candidate_->id_.revision_)}, {6, qint64(End)}}, C);
                    if (Hash.HasValue() && Hash.Value().fields_.value(2).toByteArray() != confirmed_.Result().toHex())
                        return Changed;
                    if (!Hash.HasValue() && (server_.peer_ || Hash.Failure().category_ != ErrorCategory::Unsupported))
                        return Hash.Failure();
                }
                auto R =
                    server_.Call("fs.write", {{1, Uri(stage_)}, {3, 7}, {5, token(candidate_->id_.revision_)}}, C, true);
                if (!R.HasValue())
                    return R.Failure();
                epoch_ = R.Value().fields_.value(1).toString();
                handle_ = R.Value().fields_.value(2).toString();
                if (handle_.isEmpty() || epoch_.isEmpty())
                    return server_.Fail("protocol.version");
                recovery_.reset();
                checking_.reset();
                candidate_.reset();
                written_ = End;
                preserve_ = false;
                auto Saved = checkpoint(WritePhase::Writing);
                if (!Saved.HasValue())
                    return Saved.Failure();
                return CopyResumeProgress{true, End};
            }
            Result<Unit> create(OperationContext C)
            {
                auto ParentDir = Parent(target_);
                if (!server_.Owns(target_) || !ParentDir || expected_.exists_ != expected_.revision_.has_value())
                    return server_.Fail();
                for (int I = 0; I < 8; ++I)
                {
                    auto Temp = stageName(target_, I != 0);
                    if (!Temp)
                        return server_.Fail();
                    auto R =
                        server_.Call("fs.write", {{1, Uri(*Temp)}, {3, 1}, {7, expected_.exists_ ? 0600 : 0666}}, C, true);
                    if (!R.HasValue())
                    {
                        if (R.Failure().code_ == "file.exists" || (R.Failure().code_ == "file.failed" && server_.Stat(*Temp, C).HasValue()))
                            continue;
                        return R.Failure();
                    }
                    stage_ = *Temp;
                    epoch_ = R.Value().fields_.value(1).toString();
                    handle_ = R.Value().fields_.value(2).toString();
                    if (handle_.isEmpty() || epoch_.isEmpty())
                        return server_.Fail("protocol.version");
                    return Unit{};
                }
                return server_.Fail("file.exists", ErrorCategory::StaleRevision);
            }
            Result<Unit> sync(OperationContext C, bool Discard = false, std::optional<EntrySnapshot>* Closed = nullptr)
            {
                if (handle_.isEmpty())
                    return Unit{};
                QCborMap Args{{1, Uri(stage_)}, {2, epoch_}, {3, Discard ? 6 : 3}, {4, handle_}};
                // A peer applies the time after closing and returns the settled row.
                // An SFTP broker sets it on the open handle and only acknowledges.
                const bool Peer = server_.peer_;
                if (Peer ? Closed != nullptr : !Discard && !baseline_ && !verify_ && time_ >= 0 && mode_ < 0)
                    Args.insert(8, time_);
                // The delayed write setting applies to a server as it does to a local disk.
                if (!Discard && !C.flushFileContents_)
                    Args.insert(9, false);
                auto R = server_.Call("fs.write", Args, C, true);
                if (!R.HasValue())
                    return R.Failure();
                handle_.clear();
                const auto& Fields = R.Value().fields_;
                if (Peer && Closed && Fields.contains(2))
                {
                    auto Entry = server_.Snapshot(stage_, Fields.value(2).toMap());
                    if (!Entry.HasValue())
                        return Entry.Failure();
                    *Closed = std::move(Entry.Value());
                    time_ = -1;
                }
                else if (!Peer && Args.contains(8) && Fields.value(3).toInteger() == 1)
                    time_ = -1; // Older brokers omit the acknowledgement; keep the SETSTAT path.
                return Unit{};
            }
            Result<Unit> Append(std::span<const std::byte> Data, OperationContext C) override
            {
                if (handle_.isEmpty() || written_ > INT64_MAX - Data.size())
                    return server_.Fail();
                while (!Data.empty())
                {
                    auto N = std::min<size_t>(Data.size(), FileWindow);
                    auto R = server_.Call(
                        "fs.write",
                        {{1, Uri(stage_)}, {2, epoch_}, {3, 2}, {4, handle_}, {5, qint64(written_)}, {6, int(N)}}, C, true,
                        QByteArray(reinterpret_cast<const char *>(Data.data()), N));
                    if (!R.HasValue())
                    {
                        preserve_ = R.Failure().category_ == ErrorCategory::Unavailable;
                        checkpoint(WritePhase::Writing);
                        return R.Failure();
                    }
                    if (server_.peer_ || save_ || recovery_)
                        confirmed_.AddData(QByteArrayView(reinterpret_cast<const char *>(Data.data()), N));
                    written_ += N;
                    Data = Data.subspan(N);
                    C.Advance();
                }
                if (lastSaved_.isValid() && lastSaved_.elapsed() < 1000 && written_ - savedBytes_ < 32ULL * 1024 * 1024)
                    return Unit{};
                return checkpoint(WritePhase::Writing);
            }
            Result<Unit> SetMetadata(FileMetadata M, OperationContext) override
            {
                if (M.modifiedUtcMs_ && *M.modifiedUtcMs_ >= 0 && *M.modifiedUtcMs_ / 1000 <= UINT32_MAX)
                    time_ = *M.modifiedUtcMs_ / (server_.peer_ ? 1 : 1000);
                return checkpoint(WritePhase::Writing);
            }
            Result<Unit> ConfigureCopy(EntrySnapshot Source, CopyOptions Options, OperationContext C) override
            {
                source_ = std::move(Source);
                if (source_.id_.revision_)
                    sourceTag_ = crypto::Sha256::Hash(QByteArray::fromStdString(Serialize(source_.locator_)) +
                                                      QByteArray(1, '\0') + token(source_.id_.revision_))
                                     .toHex();
                verify_ = Options.verify_;
                if (!existing_ && Options.metadata_ && source_.hints_.contains("posix.mode"))
                {
                    auto &Text = source_.hints_.at("posix.mode");
                    int Value = 0;
                    auto R = std::from_chars(Text.data(), Text.data() + Text.size(), Value);
                    if (R.ec == std::errc{} && R.ptr == Text.data() + Text.size())
                        mode_ = Value & 0777;
                }
                if (recovery_)
                    return restore(*recovery_);
                return checkpoint(WritePhase::Writing);
            }
            Result<ServerCopyStep> AppendFromServer(const ServerCopyKey &Key, uint64_t Offset, uint64_t Count,
                                                    OperationContext C) override
            {
                if (Key.protocol_ != ServerCopyKey::Protocol::Sftp || Offset || written_ || Count != source_.size_ ||
                    Key.server_ != server_.Id().value_ || !server_.Owns(source_.locator_) || verify_)
                    return ServerCopyStep{};
                auto R = change(server_, "fs.copy",
                                {{1, Uri(stage_)},
                                 {2, epoch_},
                                 {3, Uri(source_.locator_)},
                                 {4, handle_},
                                 {5, token(source_.id_.revision_)}},
                                C);
                if (!R.HasValue())
                {
                    if (R.Failure().category_ == ErrorCategory::Unsupported)
                        return ServerCopyStep{};
                    // The remote process may outlive its channel. Keep this
                    // exclusive name reserved, including on client cancellation.
                    preserve_ = true;
                    return R.Failure();
                }
                copied_ = true;
                written_ = Count;
                auto Saved = checkpoint(WritePhase::Writing);
                if (!Saved.HasValue())
                    return Saved.Failure();
                return ServerCopyStep{true, Count};
            }
            Result<Unit> RecordSourceBytes(std::span<const std::byte> Bytes, OperationContext) override
            {
                sourceHash_.AddData(QByteArrayView(reinterpret_cast<const char *>(Bytes.data()), Bytes.size()));
                return Unit{};
            }
            Result<std::string> RecordedSourceSha256() const override { return sourceHash_.Result().toHex().toStdString(); }
            Result<CopyExtraProgress> AdvanceCopyExtras(uint64_t, OperationContext C) override
            {
                // Closing can block in fsync. Only publication needs the commit boundary.
                if (!verify_)
                {
                    auto Flushed = sync(C, false, &prepared_);
                    if (!Flushed.HasValue()) return Flushed.Failure();
                }
                return CopyExtraProgress{};
            }
            Result<bool> VerifyContent(OperationContext C) override
            {
                if (!verifyStream_)
                {
                    auto Flushed = sync(C);
                    if (!Flushed.HasValue())
                        return Flushed.Failure();
                    auto E = server_.Stat(stage_, C);
                    if (!E.HasValue())
                        return E.Failure();
                    if (E.Value().size_ != written_)
                        return server_.Fail("save.changed", ErrorCategory::StaleRevision);
                    prepared_ = E.Value();
                    auto Hash = server_.Call("fs.hash", {{1, Uri(stage_)}, {5, token(E.Value().id_.revision_)}}, C);
                    if (Hash.HasValue())
                    {
                        if (Hash.Value().fields_.value(2).toByteArray() != sourceHash_.Result().toHex())
                            return server_.Fail("verify.failed", ErrorCategory::StaleRevision);
                        verified_ = true;
                        return true;
                    }
                    if (Hash.Failure().category_ != ErrorCategory::Unsupported)
                        return Hash.Failure();
                    auto Reader = MakeReader(server_);
                    auto Stream = Reader->OpenRead(E.Value().id_, C).get();
                    if (!Stream.HasValue())
                        return Stream.Failure();
                    verifyStream_ = Stream.Value();
                }
                auto Part = verifyStream_->Read(FileWindow, C).get();
                if (!Part.HasValue())
                    return Part.Failure();
                auto &B = Part.Value().bytes_;
                stageHash_.AddData(QByteArrayView(reinterpret_cast<const char *>(B.data()), B.size()));
                if (!Part.Value().eof_)
                    return false;
                // Windows OpenSSH cannot rename a stage while verification still holds it open.
                verifyStream_.reset();
                if (stageHash_.Result() != sourceHash_.Result())
                    return server_.Fail("verify.failed", ErrorCategory::StaleRevision);
                verified_ = true;
                return true;
            }
            Result<WriteReceipt> Commit(OperationContext C) override
            {
                if (committed_ || aborted_ || (verify_ && !verified_))
                    return server_.Fail();
                std::optional<EntrySnapshot> Closed;
                auto Flushed = sync(C, false, &Closed);
                if (!Flushed.HasValue())
                    return Flushed.Failure();
                if (grouped_ || (server_.peer_ && !verify_ && prepared_)) Closed = prepared_;
                auto E = Closed ? Result<EntrySnapshot>(std::move(*Closed)) : server_.Stat(stage_, C);
                if (!E.HasValue())
                    return E.Failure();
                if (E.Value().size_ != written_ || E.Value().attributes_ & 0x400 ||
                    (prepared_ && E.Value().id_ != prepared_->id_))
                    return server_.Fail("save.changed", ErrorCategory::StaleRevision);
                const auto StageMs = E.Value().modifiedUtcMs_;
                if (time_ >= 0 || mode_ >= 0)
                {
                    auto Modified = attributes(server_, E.Value(), mode_, time_, C);
                    if (!Modified.HasValue())
                        return Modified.Failure();
                    E = server_.Stat(stage_, C);
                    if (!E.HasValue())
                        return E.Failure();
                    if (E.Value().size_ != written_ || E.Value().attributes_ & 0x400)
                        return server_.Fail("save.changed", ErrorCategory::StaleRevision);
                }
                auto Saved = checkpoint(WritePhase::Prepared);
                if (!Saved.HasValue())
                    return Saved.Failure();
                if (link_)
                {
                    auto Current = server_.Stat(requested_, C);
                    if (!Current.HasValue() || Current.Value().id_ != link_->id_ ||
                        Current.Value().hints_["linkCanonical"] != link_->hints_["linkCanonical"])
                        return server_.Fail("save.changed", ErrorCategory::StaleRevision);
                }
                if (baseline_ && baseline_->NeedsHash(existing_->modifiedUtcMs_, StageMs, QDateTime::currentMSecsSinceEpoch()))
                {
                    auto Current = originalHash(C);
                    if (!Current.HasValue())
                        return Current.Failure();
                    if (Current.Value() != baseline_->sha256_)
                        return server_.Fail("save.changed", ErrorCategory::StaleRevision);
                }
                QCborMap Stat;
                auto Published = rename(server_, E.Value(), target_, expected_, C, true, &Stat, grouped_);
                if (!Published.HasValue())
                {
                    preserve_ = Published.Failure().category_ == ErrorCategory::Unavailable ||
                                Published.Failure().category_ == ErrorCategory::Unsupported;
                    if (Published.Failure().category_ == ErrorCategory::Unavailable)
                    {
                        // A disconnected rename can have succeeded. Inspect both
                        // names, never replay it or authorize a move's delete.
                        auto Stage = server_.Stat(stage_, C);
                        auto Target = server_.Stat(target_, C);
                        auto Failure = Published.Failure();
                        if (!Stage.HasValue() && Stage.Failure().category_ == ErrorCategory::NotFound && Target.HasValue() &&
                            Target.Value().size_ == written_)
                        {
                            Failure.code_ = "save.publication-unconfirmed";
                            Failure.retryable_ = false;
                            Failure.nativePath_ = target_.root_;
                        }
                        return Failure;
                    }
                    return Published.Failure();
                }
                committed_ = true;
                Saved = checkpoint(WritePhase::Published);
                if (!Saved.HasValue())
                    return Saved.Failure();
                auto Result = Stat.isEmpty() ? server_.Stat(target_, C) : server_.Snapshot(target_, Stat);
                if (!Result.HasValue())
                    return Result.Failure();
                if (Result.Value().size_ != written_)
                    return server_.Fail("save.changed", ErrorCategory::StaleRevision);
                WriteReceipt Receipt{requested_};
                if (existing_ && (existing_->hints_["uid"] != Result.Value().hints_["uid"] ||
                                  existing_->hints_["gid"] != Result.Value().hints_["gid"]))
                    Receipt.warnings_.push_back(server_.Fail("save.owner-changed", ErrorCategory::Unavailable));
                Receipt.destinationIdentity_ = Result.Value().id_.revision_->token_;
                Saved = checkpoint(WritePhase::Finished);
                if (!Saved.HasValue())
                    Receipt.cleanupErrors_.push_back(Saved.Failure());
                return Receipt;
            }
            Result<Unit> Abort() override
            {
                if (aborted_ || committed_ || stage_.root_.empty() || preserve_)
                    return Unit{};
                checkpoint(WritePhase::Writing);
                aborted_ = true;
                verifyStream_.reset();
                auto Closed = sync({}, true);
                if (!Closed.HasValue()) {
                    // After a receiver restart the live stage lease is gone.
                    // Leave the writing checkpoint and never unlink by name.
                    if (server_.peer_ && Closed.Failure().code_ == "stream.stale") {
                        preserve_ = true;
                        return checkpoint(WritePhase::Writing);
                    }
                    return Closed.Failure();
                }
                OperationContext Cleanup;
                // An interrupted group can leave many names on an offline host.
                if (grouped_ && !prepared_) Cleanup.deadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                auto E = server_.Stat(stage_, Cleanup);
                if (!E.HasValue())
                {
                    if (grouped_ && E.Failure().category_ == ErrorCategory::NotFound) return Unit{};
                    return E.Failure();
                }
                if (E.Value().directory_ || E.Value().attributes_ & 0x400 ||
                    (grouped_ ? E.Value().size_ > written_ : E.Value().size_ != written_) ||
                    (prepared_ && E.Value().id_ != prepared_->id_))
                    return server_.Fail("save.changed", ErrorCategory::StaleRevision);
                auto Removed = remove(server_, E.Value(), {});
                if (!Removed.HasValue())
                    return Removed.Failure();
                return checkpoint(WritePhase::Aborted);
            }
        };
        struct BufferedRead final : IReadStream
        {
            std::vector<std::byte> bytes_;
            size_t offset_ = 0;
            bool CanSeek() const override { return true; }
            ReadAccess Access() const override { return ReadAccess::RandomAccess; }
            Task<Unit> Seek(uint64_t Offset, OperationContext C) override
            {
                if (auto Stop = C.Check({})) return Ready<Unit>(*Stop);
                if (Offset > bytes_.size()) return Ready<Unit>(storage::Error{ErrorCategory::InvalidRequest, "copy-resume-offset"});
                offset_ = size_t(Offset);
                return Ready<Unit>(Unit{});
            }
            Task<ReadChunk> Read(size_t Count, OperationContext C) override
            {
                if (auto Stop = C.Check({})) return Ready<ReadChunk>(*Stop);
                auto End = offset_ + std::min({Count, C.maxReadBytes_, bytes_.size() - offset_});
                ReadChunk Part{{bytes_.begin() + offset_, bytes_.begin() + End}, End == bytes_.size()};
                offset_ = End;
                return Ready<ReadChunk>(std::move(Part));
            }
        };
        struct Writer final : IWritableStorage, ISftpFiles
        {
            std::optional<SaveBaseline> baseline_;
            Endpoint server_;
            ProviderId Id() const override { return server_.Id(); }
            CopyCapabilities CopySupport() const override { return {true, true, false, false}; }
            bool SupportsParallelCopies() const override { return true; }
            size_t PreferredCopyWorkers(Location, Location) const override { return 4; }
            size_t Parallel(const Location &Folder, OperationContext C) override
            {
                if (server_.peer_ || !server_.Owns(Folder)) return 1;
                // An older broker simply returns the ordinary stat response.
                auto R = server_.Call("fs.stat", {{1, Uri(Folder)}, {8, true}}, C);
                auto N = R.HasValue() ? R.Value().fields_.value(4).toInteger(1) : 1;
                return N > 1 && N <= 16 ? size_t(N) : 1;
            }
            size_t Prepare(std::span<SmallFile> Files, bool Upload, OperationContext C) override
            {
                if (server_.peer_ || Files.size() < 2 || Files.size() > 16) return 0;
                QCborArray Rows;
                std::vector<Location> Stages;
                for (auto &File : Files)
                {
                    if (!server_.Owns(File.path_) || File.data_.size() > 32768) return 0;
                    QCborMap Row{{1, Uri(File.path_)}};
                    if (Upload)
                    {
                        auto Stage = stageName(File.path_, true);
                        if (!Stage) return 0;
                        Row.insert(2, Uri(*Stage));
                        Stages.push_back(*Stage);
                        Row.insert(3, QByteArray(reinterpret_cast<const char *>(File.data_.data()), File.data_.size()));
                        if (File.time_) Row.insert(4, qint64(*File.time_ / 1000));
                    }
                    else
                    {
                        if (File.source_.providerId_ != Id() || !File.source_.revision_ ||
                            File.source_.key_ != File.path_.root_) return 0;
                        Row.insert(2, token(File.source_.revision_));
                        Row.insert(3, qint64(File.data_.size()));
                    }
                    Rows.append(Row);
                }
                QCborMap Args{{1, Uri(Files.front().path_)}, {9, Rows}};
                if (Upload)
                {
                    Args.insert(3, 8);
                    Args.insert(10, C.flushFileContents_);
                }
                if (Encode(Args).size() > MaxBody - 1024) return 0;
                auto R = server_.Call(Upload ? "fs.write" : "fs.read", Args, C, Upload);
                const auto Results = R.HasValue() ? R.Value().fields_.value(2).toArray() : QCborArray{};
                const bool Complete = size_t(Results.size()) == Files.size();
                for (size_t I = 0; I < Files.size(); ++I)
                {
                    auto &File = Files[I];
                    if (!Upload)
                    {
                        if (!Complete || !Results.at(I).isByteArray()) continue;
                        const auto Data = Results.at(I).toByteArray();
                        if (size_t(Data.size()) != File.data_.size()) continue;
                        auto Stream = std::make_shared<BufferedRead>();
                        Stream->bytes_ = std::move(File.data_);
                        if (!Data.isEmpty()) memcpy(Stream->bytes_.data(), Data.constData(), Data.size());
                        File.stream_ = std::move(Stream);
                        File.ready_ = true;
                        continue;
                    }
                    auto Row = Complete ? Results.at(I).toMap() : QCborMap{};
                    if (Complete && !Row.value(1).toBool())
                    {
                        if (Row.contains(3))
                        {
                            auto Existing = server_.Snapshot(File.path_, Row.value(3).toMap());
                            if (Existing.HasValue()) File.existing_ = std::move(Existing.Value());
                        }
                        continue;
                    }
                    // Lost replies leave only our random exclusive names. Keep
                    // them for Abort after reconnect, never for publication.
                    auto W = std::make_unique<Output>();
                    W->server_ = server_;
                    W->requested_ = W->target_ = File.path_;
                    W->stage_ = Stages[I];
                    W->written_ = File.data_.size();
                    W->grouped_ = true;
                    if (Row.contains(3))
                    {
                        auto E = server_.Snapshot(Stages[I], Row.value(3).toMap());
                        if (E.HasValue() && !E.Value().directory_ && !(E.Value().attributes_ & 0x400))
                        {
                            W->prepared_ = std::move(E.Value());
                            File.ready_ = Row.value(2).toBool() && W->written_ == W->prepared_->size_;
                        }
                    }
                    File.stage_ = std::move(W);
                }
                if (!Complete) return 0;
                auto Limit = R.Value().fields_.value(3).toInteger();
                return Limit > 0 && Limit < qint64(Files.size()) ? size_t(Limit) : Files.size();
            }
            Result<SupportDecision> Supports(Mutation Op, Location At, OperationContext C) override
            {
                if (auto Stop = C.Check(Id()))
                    return *Stop;
                return SupportDecision{server_.Owns(At) && Op != Mutation::Recycle ? Availability::Supported
                                                                                   : Availability::Unsupported};
            }
            Result<std::optional<EntrySnapshot>> Inspect(Location At, OperationContext C) override
            {
                auto E = server_.Stat(At, C);
                if (E.HasValue())
                    return std::optional<EntrySnapshot>{E.Value()};
                if (E.Failure().category_ == ErrorCategory::NotFound)
                    return std::optional<EntrySnapshot>{};
                return E.Failure();
            }
            Result<std::unique_ptr<IWriteSession>> BeginWrite(Location At, DestinationExpectation Expected,
                                                              OperationContext C) override
            {
                return begin(At, Expected, {}, C, true);
            }
            Result<std::unique_ptr<IWriteSession>> BeginCopy(Location At, DestinationExpectation Expected,
                                                             CopyOptions Options, OperationContext C) override
            {
                return begin(At, Expected, Options, C, false);
            }
            Result<std::unique_ptr<IWriteSession>> begin(Location At, DestinationExpectation Expected,
                                                         CopyOptions Options, OperationContext C, bool Save)
            {
                if (Options.acl_ || Options.streams_)
                    return server_.Fail("permission.unsupported", ErrorCategory::Unsupported);
                auto W = std::make_unique<Output>();
                W->target_ = At;
                W->server_ = server_;
                W->expected_ = Expected;
                W->verify_ = Options.verify_;
                auto Resolved = W->resolveTarget(C);
                if (!Resolved.HasValue())
                    return Resolved.Failure();
                // A peer revision already carries the exact change time.
                if (Save && Expected.exists_ && baseline_ && !server_.peer_)
                {
                    if (baseline_->sha256_.size() != crypto::Sha256::Length || baseline_->length_ != W->existing_->size_)
                        return server_.Fail("save.changed", ErrorCategory::StaleRevision);
                    W->baseline_ = baseline_;
                }
                W->save_ = C.writeCheckpoint_;
                if (C.remoteResume_ && C.remoteResume_->destination_ == At)
                {
                    if (!C.copyResumeSource_)
                        return server_.Fail("recovery.invalid");
                    W->recovery_ = C.remoteResume_;
                    W->preserve_ = true;
                    return std::unique_ptr<IWriteSession>(std::move(W));
                }
                auto Created = W->create(C);
                if (!Created.HasValue())
                    return Created.Failure();
                return std::unique_ptr<IWriteSession>(std::move(W));
            }
            Result<Unit> MakeDirectory(Location At, OperationContext C) override
            {
                if (!server_.Owns(At))
                    return server_.Fail();
                return change(server_, "fs.write", {{1, Uri(At)}, {3, 4}}, C);
            }
            Result<Unit> PatchMetadata(EntrySnapshot E, MetadataPatch M, OperationContext C) override
            {
                if (server_.peer_ && server_.Owns(E.locator_))
                    return change(server_, "fs.attrs", {{1, Uri(E.locator_)}, {3, -1}, {4, qint64(M.modifiedUtcMs_.value_or(-1))},
                        {5, token(E.id_.revision_)}, {6, qint64(M.setMask_)}, {7, qint64(M.clearMask_)}}, C);
                if (M.setMask_ || M.clearMask_ || !M.modifiedUtcMs_ || *M.modifiedUtcMs_ < 0)
                    return server_.Fail("permission.unsupported", ErrorCategory::Unsupported);
                return attributes(server_, E, -1, *M.modifiedUtcMs_ / 1000, C);
            }
            Result<Unit> Remove(EntrySnapshot E, OperationContext C) override { return remove(server_, E, C); }
            Result<bool> CanRenameTo(Location From, Location To, OperationContext) override
            {
                return server_.Owns(From) && server_.Owns(To);
            }
            Result<Unit> Rename(EntrySnapshot E, Location To, OperationContext C) override
            {
                return rename(server_, E, To, {}, C);
            }
            Result<RenameReplacement> ReplaceByRename(EntrySnapshot E, Location To, DestinationExpectation Expected,
                                                      OperationContext C) override
            {
                auto R = rename(server_, E, To, Expected, C);
                if (!R.HasValue())
                    return R.Failure();
                return RenameReplacement{true};
            }
        };
    } // namespace
    Result<Unit> SetPermissions(const Endpoint &S, const EntrySnapshot &E, uint32_t Mode, OperationContext C)
    {
        if (Mode > 07777)
            return S.Fail();
        return attributes(S, E, int(Mode), -1, C);
    }
    std::shared_ptr<IWritableStorage> MakeWriter(Endpoint Server, std::optional<SaveBaseline> Original)
    {
        auto W = std::make_shared<Writer>();
        W->server_ = std::move(Server);
        W->baseline_ = std::move(Original);
        return W;
    }
} // namespace hc::remote
