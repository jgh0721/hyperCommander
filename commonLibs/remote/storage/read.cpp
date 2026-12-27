#include "stdafx.h"
#include "read.hpp"
#include "unlock.hpp"

/// 공통 라이브러리
#include "../interaction/answer.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QStringConverter>
#include <QUuid>
#include <QScopeGuard>
#include <mutex>
#include <QRandomGenerator>

namespace hc::remote
{
    using namespace storage;
    std::optional<Location> LinkLocation(const Endpoint &Server, const EntrySnapshot &Link)
    {
        auto It = Link.hints_.find("linkCanonical");
        if (It == Link.hints_.end() || !It->second.starts_with('/'))
            return {};
        auto Target = Parse((Server.peer_ ? "hc://" : "sftp://") + Server.id_ + "/");
        for (auto Part : QByteArray::fromStdString(It->second).mid(1).split('/'))
        {
            if (!Target)
                return {};
            Target = Child(*Target, Part);
        }
        return Target;
    }
    Result<Endpoint::Response> Endpoint::Call(QString Op, QCborMap Args, OperationContext Context, bool Mutation,
                                              QByteArray Payload) const
    {
        const auto Started = std::chrono::steady_clock::now();
        auto Reply = send(Op, Args, Context, Mutation, std::move(Payload));
        const auto Locked = [&] { return !Reply.HasValue() && Reply.Failure().code_ == "archive-password-required"; };
        if (!peer_ || !Locked() || (Op != "fs.list" && Op != "fs.stat" && Op != "fs.read"))
            return Reply;
        const auto Refused = Unlock(*this, LockedArchive(Args.value(1).toString(), Op == "fs.list" && Args.value(5).toBool()),
            Context, Started, [&] { Reply = send(Op, Args, Context, false, {}); return !Locked(); });
        if (Refused)
            return *Refused;
        return Reply;
    }
    Result<Endpoint::Response> Endpoint::send(const QString &Op, const QCborMap &Args, const OperationContext &Context,
                                              bool Mutation, QByteArray Payload) const
    {
        if (auto Stop = Context.CheckOrWait(Id()))
            return *Stop;
        if (!client_ || !ValidId(id_))
            return Fail();
        int Timeout = 30000;
        auto End = Context.Bounded().deadline_;
        if (End != std::chrono::steady_clock::time_point::max())
            Timeout = int(std::clamp<qint64>(
                std::chrono::duration_cast<std::chrono::milliseconds>(End - std::chrono::steady_clock::now()).count(), 1,
                Timeout));
        const auto Operation = Mutation ? QUuid::createUuid().toString(QUuid::WithoutBraces) : QString();
        auto T = client_->Submit({Op, id_, generation_, Timeout, Args, Operation}, std::move(Payload));
        // Keep the reply for one bounded stage mutation. Losing its handle or
        // acknowledged byte count would make cancellation cleanup unsafe.
        const auto Action = Op == "fs.write" ? Args.value(3).toInteger() : 0;
        const bool Stage = Action == 1 || Action == 2 || Action == 3 || Action == 6 || Action == 7 || Action == 8;
        std::stop_callback Cancel(Stage ? std::stop_token{} : Context.stopToken_, [&] { client_->Cancel(T.id_); });
        Response Out;
        // Chunk size is bounded by the local request. Avoid reallocating and
        // recopying the accumulated download on every series of data frames.
        if (Op == "fs.read") {
            const auto Count = Args.value(4).toInteger();
            if (Count > 0 && Count <= FileWindow) Out.data_.bytes_.reserve(size_t(Count));
        }
        bool Unattended = false;
        while (T.WaitEvent())
        {
            auto F = T.Take();
            if (!F)
                continue;
            if (F->kind_ == Kind::Prompt)
            {
                auto M = F->Fields();
                if (!answer_)
                    Unattended = true;
                auto Answer = answer_ ? answer_(T.id_, M) : Respond(T.id_, {M.value(1).toInteger(), Choice::Reject});
                if (!client_->Send(std::move(Answer)))
                    client_->Cancel(T.id_);
            }
            if (F->kind_ == Kind::Event)
            {
                auto Fields = F->Fields();
                if (Fields.value(1) == "fs.progress") Context.Advance();
                if (Fields.value(1) == "fs.list")
                {
                    auto Page = Fields.value(2);
                    if (peer_ && Args.value(6).toBool() && Page.isByteArray()) {
                        auto Inner = Decode(Page.toByteArray());
                        if (!Inner || Inner->size() != 1) return Fail("protocol.version");
                        Page = Inner->value(1);
                    }
                    if (Op != "fs.list" || !Page.isArray() || Page.toArray().size() > Args.value(3).toInteger(256))
                        return Fail("protocol.version");
                    Out.rows_ = Page.toArray();
                }
            }
            if (F->kind_ == Kind::Data)
            {
                auto &V = Out.data_.bytes_;
                if (Op != "fs.read" || F->seq_ != quint64(Args.value(3).toInteger()) + V.size() ||
                    V.size() + F->body_.size() > FileWindow)
                {
                    client_->Cancel(T.id_);
                    return Fail("protocol.version");
                }
                auto B = reinterpret_cast<const std::byte *>(F->body_.constData());
                V.insert(V.end(), B, B + F->body_.size());
                Context.Advance();
            }
        }
        auto F = T.result_.result();
        if (Unattended)
            return Fail("auth.wait", ErrorCategory::Unavailable);
        if (F.kind_ != Kind::Response)
        {
            auto E = remote::Error::Parse(F.Fields());
            if (!E)
                return Fail("protocol.version");
            auto Result = Fail(E->code_.toStdString(), E->category_);
            Result.retryable_ = peer_ ? E->retryable_ : Result.category_ == ErrorCategory::Unavailable;
            Result.userAction_ = E->action_.toStdString();
            if (peer_ && E->code_ == "file.locked") Result.code_ = "win32:" + std::to_string(E->native_);
            if (!peer_ && Op == "fs.rename" && Result.category_ == ErrorCategory::Unavailable)
            {
                auto From = Parse(Args.value(1).toString());
                auto To = Parse(Args.value(3).toString());
                if (From && To && Parent(*From) && Parent(*From) == Parent(*To) &&
                    Display(*From, {}).compare(Display(*To, {}), Qt::CaseInsensitive) == 0)
                {
                    auto Temp = Child(*Parent(*From), ".hc-case-" + Operation.toLatin1());
                    if (Temp)
                    {
                        Result.retryable_ = false;
                        Result.nativePath_ = Temp->root_;
                        Result.userAction_ = "inspect-remote-destination";
                    }
                }
            }
            return Result;
        }
        Out.fields_ = F.Fields();
        Context.Advance();
        return Out;
    }
    static Result<EntrySnapshot> snapshot(const Endpoint &Server, Location At, const QCborMap &M, const QByteArray &Raw)
    {
        if (M.value(11).toByteArray().size() != 64 || M.value(2).toInteger(-1) < 0)
            return Server.Fail();
        EntrySnapshot E;
        E.id_ = {Server.Id(), At.root_, IdentityScope::Persistent, ResourceRevision{M.value(11).toByteArray().toStdString()}};
        if (At.kind_ == LocatorKind::Archive) E.id_.key_ = Uri(At).toStdString();
        E.locator_ = std::move(At);
        auto &H = E.hints_;
        H["rawName"] = Raw.toStdString();
        H["caseSensitive"] = Server.peer_ ? "0" : "1";
        if (M.contains(16))
        {
            H["bytesFree"] = std::to_string(M.value(15).toInteger(-1));
            H["bytesTotal"] = std::to_string(M.value(16).toInteger(-1));
        }
        if (Server.peer_)
        {
            E.name_ = M.value(1).toByteArray().toStdString();
            E.directory_ = M.value(4).toInteger() == 2;
            E.attributes_ = uint32_t(M.value(5).toInteger());
            E.size_ = M.value(2).toInteger();
            E.modifiedUtcMs_ = M.value(3).toInteger();
            E.createdUtcMs_ = M.value(6).toInteger();
            H["timePrecision"] = "ms";
            if (M.contains(12))
            {
                H["peerLocation"] = M.value(12).toString().toStdString();
                H["volumeLabel"] = M.value(13).toString().toStdString();
                H["driveType"] = std::to_string(M.value(14).toInteger());
            }
            if (E.attributes_ & 0x400)
            {
                H["linkDirectory"] = M.value(10).toBool() ? "1" : "0";
                H["linkReadToken"] = M.value(17).toByteArray().toStdString();
                if (!M.value(9).toString().isEmpty())
                    H["linkCanonical"] = H["linkTarget"] = M.value(9).toString().toStdString();
            }
            H["peerIdentity"] = (M.contains(18) ? M.value(18) : M.value(8)).toByteArray().left(24).toHex().toStdString();
            H["peerRoot"] = std::to_string(M.value(7).toInteger(-1));
            H["peerExpected"] = M.value(8).toByteArray().toHex().toStdString();
            return E;
        }
        QStringDecoder Decode(Server.charset_.constData(), QStringConverter::Flag::Stateless);
        auto Text = Decode.isValid() ? QString(Decode(Raw)) : QString();
        const bool Lossless = NameBytes(Text, Server.charset_) == Raw;
        E.name_ = (Lossless ? Text : QString::fromLatin1(Raw.toPercentEncoding())).toStdString();
        if (!Lossless)
            E.hints_["nameUnrepresentable"] = "1";
        auto Flags = M.value(10).toInteger();
        E.directory_ = M.value(4).toInteger() == 2;
        E.attributes_ = E.directory_ ? 16 : 0;
        if (M.value(4).toInteger() == 3)
        {
            // Windows 의 폴더 링크처럼 보이고 정렬된다. 작업은 directory_ 와 0x400 을 보므로 링크 안으로 들어가지 않는다.
            E.attributes_ |= 0x400 | (M.value(13).toInteger() ? 0x10 : 0);
            H["linkTarget"] = M.value(9).toByteArray().toStdString();
            H["linkDirectory"] = M.value(13).toInteger() ? "1" : "0";
            if (!M.value(12).toByteArray().isEmpty())
                H["linkCanonical"] = M.value(12).toByteArray().toStdString();
        }
        if (Flags & 1)
            E.size_ = M.value(2).toInteger();
        if (Flags & 4)
            H["posix.mode"] = std::to_string(M.value(5).toInteger());
        if (Flags & 8)
        {
            H["timePrecision"] = "s";
            E.modifiedUtcMs_ = M.value(3).toInteger() * 1000;
        }
        if (Flags & 2)
        {
            H["owner"] = H["uid"] = std::to_string(M.value(6).toInteger());
            H["group"] = H["gid"] = std::to_string(M.value(7).toInteger());
        }
        {
            auto Parts = M.value(8).toByteArray().simplified().split(' ');
            if (Parts.size() >= 8 && Parts[0].size() >= 10 && Parts[1].toUInt())
            {
                H["owner"] = Parts[2].toStdString();
                H["group"] = Parts[3].toStdString();
            }
        }
        return E;
    }
    Result<EntrySnapshot> Endpoint::Snapshot(Location At, const QCborMap &M) const
    {
        if (!Owns(At)) return Fail();
        auto Raw = QByteArray::fromPercentEncoding(Uri(At).section('/', -1).toLatin1());
        return snapshot(*this, std::move(At), M, Raw);
    }
    Result<EntrySnapshot> Endpoint::Drive(const Location &At, OperationContext C) const
    {
        if (!peer_ || !Owns(At)) return Fail();
        auto Reply = Call("fs.stat", {{1, Uri(At)}, {7, true}}, C);
        if (!Reply.HasValue()) return Reply.Failure();
        return Snapshot(At, Reply.Value().fields_.value(2).toMap());
    }
    Result<EntrySnapshot> Endpoint::Stat(const Location &At, OperationContext C, QString *Epoch, bool Space) const
    {
        if (!Owns(At))
            return Fail();
        QCborMap Args{{1, Uri(At)}};
        if (Space)
            Args.insert(3, true);
        auto R = Call("fs.stat", Args, C);
        if (!R.HasValue())
            return R.Failure();
        if (Epoch)
            *Epoch = R.Value().fields_.value(1).toString();
        return Snapshot(At, R.Value().fields_.value(2).toMap());
    }
    namespace
    {
        // 압축 파일의 맨 위("/")에는 주소가 없다. 그때는 압축 파일의 주소를 돌려준다.
        std::optional<Location> opened(const Location &At)
        {
            if (At.kind_ != LocatorKind::Archive || At.nesting_.empty() || At.nesting_.back().entry_ != "/")
                return {};
            auto File = At;
            File.nesting_.pop_back();
            if (File.nesting_.empty())
                File.kind_ = LocatorKind::Plugin;
            return File;
        }
        struct Cursor final : IEntryCursor
        {
            Endpoint server_;
            Location at_;
            QString epoch_, cursor_;
            bool done_ = false, top_ = false;
            ~Cursor()
            {
                if (!cursor_.isEmpty())
                    server_.client_->Submit({"fs.list",
                                             server_.id_,
                                             server_.generation_,
                                             5000,
                                             {{1, Uri(at_)}, {2, epoch_}, {3, 0}, {4, cursor_}}});
            }
            Task<EntryPage> Next(size_t Count, OperationContext C) override
            {
                return std::async(std::launch::async, [this, Count, C]() -> Result<EntryPage> {
                    if (!Count)
                        return server_.Fail();
                    EntryPage Page;
                    if (!done_)
                    {
                        const auto Folder = Uri(at_);
                        QCborMap Args{{1, Folder}, {2, epoch_},
                            {3, int(std::min<size_t>({Count, C.maxPageItems_, 256}))}, {4, cursor_}};
                        if (server_.peer_) Args.insert(6, true);
                        if (top_) Args.insert(5, true);
                        auto R = server_.Call("fs.list", Args, C);
                        if (!R.HasValue())
                            return R.Failure();
                        epoch_ = R.Value().fields_.value(1).toString();
                        cursor_ = R.Value().fields_.value(2).toString();
                        const DirectoryNames Names(at_);
                        const bool Drives = server_.peer_ && Folder.endsWith('/');
                        Page.entries_.reserve(R.Value().rows_.size());
                        for (auto Value : std::as_const(R.Value().rows_))
                        {
                            auto M = Value.toMap();
                            auto Raw = M.value(1).toByteArray();
                            auto L = top_ ? Parse(Folder + "!/" + QString::fromLatin1(Raw.toPercentEncoding())) : Names.Child(Raw);
                            if (Drives)
                            {
                                L = at_;
                                for (const auto &Part : M.value(12).toString().split('/', Qt::SkipEmptyParts))
                                {
                                    L = Child(*L, Part.toUtf8());
                                    if (!L) return server_.Fail();
                                }
                            }
                            if (!L)
                                return server_.Fail();
                            auto E = Drives ? server_.Snapshot(*L, M) : snapshot(server_, std::move(*L), M, Raw);
                            if (!E.HasValue())
                                return E.Failure();
                            // 드라이브 일부만 허용한 PC에서는 같은 드라이브의 폴더가 여러 줄일 수 있다.
                            if (Drives)
                            {
                                auto Shown = M.value(12).toString().replace('/', '\\');
                                if (Shown.endsWith('\\')) Shown.chop(1);
                                E.Value().name_ = Shown.toStdString();
                            }
                            Page.entries_.push_back(std::move(E.Value()));
                        }
                        done_ = cursor_.isEmpty();
                    }
                    Page.end_ = done_;
                    return Page;
                });
            }
        };
        struct Stream final : IReadStream, std::enable_shared_from_this<Stream>
        {
            Endpoint server_;
            EntrySnapshot item_;
            QString epoch_;
            qint64 handle_ = qint64(QRandomGenerator::system()->generate64() & INT64_MAX);
            ~Stream() override
            {
                if (server_.client_ && !epoch_.isEmpty() && opened_)
                    server_.client_->Submit({"fs.read",
                                             server_.id_,
                                             server_.generation_,
                                             5000,
                                             {{1, Uri(item_.locator_)}, {2, epoch_}, {3, 0}, {4, 0}, {6, handle_}}});
            }
            bool opened_ = false, strict_ = false;
            std::mutex mutex_;
            uint64_t offset_ = 0, serial_ = 0;
            std::shared_ptr<const ServerCopyKey> RequestServerCopyKey(const Locator &To, OperationContext) override
            {
                if (server_.peer_ || !server_.Owns(To))
                    return {};
                auto Key = std::make_shared<ServerCopyKey>();
                Key->protocol_ = ServerCopyKey::Protocol::Sftp;
                Key->server_ = server_.Id().value_;
                return Key;
            }
            bool CanSeek() const override { return true; }
            ReadAccess Access() const override { return ReadAccess::RandomAccess; }
            Task<Unit> Seek(uint64_t Offset, OperationContext C) override
            {
                if (auto Stop = C.Check(server_.Id()))
                    return Ready<Unit>(*Stop);
                if (Offset > item_.size_)
                    return Ready<Unit>(server_.Fail());
                std::lock_guard Lock(mutex_);
                ++serial_;
                offset_ = Offset;
                return Ready<Unit>(Unit{});
            }
            Task<ReadChunk> Read(size_t Count, OperationContext C) override
            {
                std::lock_guard Lock(mutex_);
                opened_ = true;
                return std::async(
                    std::launch::async,
                    [this, Hold = shared_from_this(), Serial = ++serial_, Offset = offset_, Count,
                     C]() -> Result<ReadChunk> {
                        if (auto Stop = C.Check(server_.Id()))
                            return *Stop;
                        if (!Count || !C.maxReadBytes_)
                            return server_.Fail();
                        auto N = std::min<uint64_t>({Count, C.maxReadBytes_, FileWindow, item_.size_ - Offset});
                        if (!N)
                            return ReadChunk{{}, true};
                        if (!item_.id_.revision_ && !item_.hints_.contains("linkReadToken"))
                            return server_.Fail("save.changed", ErrorCategory::StaleRevision);
                        QCborMap Args{{1, Uri(item_.locator_)}, {2, epoch_}, {3, qint64(Offset)}, {4, int(N)},
                            {5, QByteArray::fromStdString(item_.hints_.contains("linkReadToken")
                                ? item_.hints_.at("linkReadToken") : item_.id_.revision_->token_)}, {6, handle_}};
                        auto Identity = item_.hints_.find("peerIdentity");
                        const bool Live = server_.peer_ && !strict_ && Identity != item_.hints_.end() && Identity->second.size() == 48;
                        if (server_.peer_) {
                            Args.insert(7, !Live);
                            if (Live) Args.insert(8, QByteArray::fromHex(QByteArray::fromStdString(Identity->second)));
                        }
                        auto R = server_.Call("fs.read", Args, C);
                        if (!R.HasValue())
                            return R.Failure();
                        auto &Data = R.Value().data_;
                        std::lock_guard Guard(mutex_);
                        if (serial_ != Serial || Data.bytes_.size() > N || (!Live && Data.bytes_.size() != N)
                            || epoch_ != R.Value().fields_.value(1).toString())
                            return server_.Fail("stream.stale", ErrorCategory::StaleRevision);
                        offset_ += Data.bytes_.size();
                        Data.eof_ = Data.bytes_.size() < N || offset_ == item_.size_;
                        return std::move(Data);
                    });
            }
        };
        struct Reader final : IStorageProvider
        {
            Endpoint server_;
            ProviderId Id() const override { return server_.Id(); }
            bool SupportsParallelReads() const override { return true; }
            ProviderCapabilities Capabilities() const override
            {
                return {ReadAccess::RandomAccess, BatchSupport::None, ProviderConcurrency::IndependentReaders};
            }
            Task<SupportDecision> Supports(Operation Op, OperationContext) override
            {
                return Ready<SupportDecision>(
                    SupportDecision{Op == Operation::Write ? Availability::Unsupported : Availability::Supported});
            }
            Task<std::unique_ptr<IEntryCursor>> Enumerate(Location At, OperationContext C) override
            {
                if (auto Stop = C.Check(Id()))
                    return Ready<std::unique_ptr<IEntryCursor>>(*Stop);
                const auto File = server_.peer_ ? opened(At) : std::nullopt;
                if (!server_.Owns(File.value_or(At)))
                    return Ready<std::unique_ptr<IEntryCursor>>(server_.Fail());
                auto D = std::make_unique<Cursor>();
                D->server_ = server_;
                D->at_ = File.value_or(At);
                D->top_ = File.has_value();
                return Ready<std::unique_ptr<IEntryCursor>>(std::unique_ptr<IEntryCursor>(std::move(D)));
            }
            Task<EntrySnapshot> Resolve(Location At, OperationContext C) override
            {
                return std::async(std::launch::async, [S = server_, At, C] { return S.Stat(At, C); });
            }
            static Result<EntrySnapshot> check(Endpoint S, ResourceId R, OperationContext C, QString *Epoch = nullptr)
            {
                if (R.providerId_ != S.Id())
                    return S.Fail();
                auto At = Parse(QString::fromStdString(R.key_));
                if (!At || Uri(*At).toStdString() != R.key_) return S.Fail();
                auto Item = S.Stat(*At, C, Epoch);
                if (Item.HasValue() && R.revision_ && R.revision_ != Item.Value().id_.revision_)
                    return S.Fail("save.changed", ErrorCategory::StaleRevision);
                return Item;
            }
            Task<EntrySnapshot> Stat(ResourceId R, OperationContext C) override
            {
                if (C.workerRead_ && !server_.peer_) return Ready<EntrySnapshot>(check(server_, R, C));
                return std::async(std::launch::async, [S = server_, R, C] { return check(S, R, C); });
            }
            Task<std::shared_ptr<IReadStream>> OpenRead(ResourceId R, OperationContext C) override
            {
                return std::async(std::launch::async, [S = server_, R, C]() -> Result<std::shared_ptr<IReadStream>> {
                    auto File = std::make_shared<Stream>();
                    auto Item = check(S, R, C, &File->epoch_);
                    if (!Item.HasValue())
                        return Item.Failure();
                    if (!S.peer_ && (Item.Value().attributes_ & 0x400))
                    {
                        auto Target = LinkLocation(S, Item.Value());
                        if (!Target)
                            return S.Fail("permission.unsupported", ErrorCategory::Unsupported);
                        Item = S.Stat(*Target, C, &File->epoch_);
                        if (!Item.HasValue())
                            return Item.Failure();
                    }
                    if (Item.Value().directory_ || (!S.peer_ && (Item.Value().attributes_ & 0x400)))
                        return S.Fail("permission.unsupported", ErrorCategory::Unsupported);
                    File->item_ = std::move(Item.Value());
                    File->server_ = S;
                    File->strict_ = C.denyConcurrentMutation_;
                    return std::shared_ptr<IReadStream>(File);
                });
            }
        };
    } // namespace
    std::shared_ptr<IStorageProvider> MakeReader(Endpoint Server)
    {
        auto R = std::make_shared<Reader>();
        R->server_ = std::move(Server);
        return R;
    }
} // namespace hc::remote
