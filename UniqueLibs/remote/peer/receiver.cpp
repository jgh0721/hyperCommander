#include "stdafx.h"
#include "receiver.hpp"

/// 모듈
#include "pluginHost/peer/peer.hpp"
#ifdef NOMINMAX
#undef NOMINMAX
#endif
#include "pluginHost/restrictedProcess.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/ipc/identity.hpp"
#include "commonLibs/remote/ipc/pipe.hpp"
#include "commonLibs/layout/productLayout.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QScopeGuard>
#include <QUuid>
#include <QSet>
#include <QThreadPool>
#include <condition_variable>
#include <bcrypt.h>

namespace hc::remote::peer
{
namespace
{
QByteArray randomBytes(int Count)
{
    QByteArray B(Count, 0);
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(B.data()), Count, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return {};
    return B;
}

struct Process
{
    Pipe ipc_;
    Handle job_;

    bool Start()
    {
        auto Root = QCoreApplication::applicationDirPath();
#if defined(HC_PEER_BROWSE_FIXTURE)
    const QString Image = "hc_remote_10b_tests.exe";
#elif defined(HC_PEER_FIXTURE)
        const QString Image = "hc_remote_9b_tests.exe";
#else
        const QString Image = layout::PluginHost;
#endif
        auto Identity = ipc::Identity(GetCurrentProcess(), true);
        if (Identity.split(':').value(3) != "0" || !TrustedFile(Root, Image)) return false;
        auto Restricted = plugins::RestrictedToken();
        if (!Restricted.HasValue()) return false;
        auto Token = Restricted.Value().Get();
        SECURITY_ATTRIBUTES Sa{};
        if (!plugins::restrictedSecurity(Token, Sa).HasValue()) return false;
        auto Free = qScopeGuard([&] { LocalFree(Sa.lpSecurityDescriptor); });
        job_ = Handle(CreateJobObjectW(nullptr, nullptr));
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
        Limits.BasicLimitInformation.ActiveProcessLimit = 1;
        Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
        if (!job_ || !SetInformationJobObject(job_.value_, JobObjectExtendedLimitInformation, &Limits, sizeof Limits)) return false;

        // Connect before launch. Only the explicitly inherited end can be used
        // by the new PID. No rendezvous name, token or key is passed in argv.
        auto Name = (QStringLiteral("\\\\.\\pipe\\HyperCommander.Remote.v1.listen.") + QUuid::createUuid().toString()).toStdWString();
        ipc_.file_ = Handle(CreateNamedPipeW(Name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED |
            FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, &Sa));
        SECURITY_ATTRIBUTES Inherit{sizeof Inherit, nullptr, TRUE};
        Handle Client(CreateFileW(Name.c_str(), FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, 0, &Inherit,
            OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
        ULONG Pid{};
        if (!ipc_.file_ || !Client || !GetNamedPipeClientProcessId(ipc_.file_.value_, &Pid) || Pid != GetCurrentProcessId())
            return false;
        SIZE_T Size{};
        InitializeProcThreadAttributeList(nullptr, 2, 0, &Size);
        QByteArray Attributes(Size, 0);
        STARTUPINFOEXW Info{};
        Info.StartupInfo.cb = sizeof Info;
        Info.StartupInfo.dwFlags = STARTF_USESHOWWINDOW;
        Info.StartupInfo.wShowWindow = SW_HIDE;
        Info.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(Attributes.data());
        if (!InitializeProcThreadAttributeList(Info.lpAttributeList, 2, 0, &Size)) return false;
        auto Release = qScopeGuard([&] { DeleteProcThreadAttributeList(Info.lpAttributeList); });
        DWORD Policy = PROCESS_CREATION_CHILD_PROCESS_RESTRICTED;
        if (!UpdateProcThreadAttribute(Info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            &Client.value_, sizeof(HANDLE), nullptr, nullptr)
            || !UpdateProcThreadAttribute(Info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_CHILD_PROCESS_POLICY,
                &Policy, sizeof Policy, nullptr, nullptr)) return false;
        auto File = QDir::toNativeSeparators(Root + '/' + Image).toStdWString();
        auto Command = L"\"" + File + L"\" --remote-peer " + std::to_wstring(quintptr(Client.value_));
        // Do not let the caller's SSH, OpenSSL or Qt environment select
        // configuration files or plugin search paths in the listener.
        const auto Windows = qEnvironmentVariable("SystemRoot").toStdWString();
        if (Windows.empty()) return false;
        std::wstring Environment;
        for (const auto& Entry : {L"PATH=" + Windows + L"\\System32", L"SystemRoot=" + Windows, L"windir=" + Windows}) {
            Environment.append(Entry);
            Environment.push_back(0);
        }
        Environment.push_back(0);
        PROCESS_INFORMATION Child{};
        if (!CreateProcessAsUserW(Token, File.c_str(), Command.data(), &Sa, &Sa, TRUE,
            CREATE_SUSPENDED | DETACHED_PROCESS | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
            Environment.data(),
            QDir::toNativeSeparators(Root).toStdWString().c_str(), &Info.StartupInfo, &Child)) return false;
        Handle Thread(Child.hThread);
        ipc_.process_ = Handle(Child.hProcess);
        if (!AssignProcessToJobObject(job_.value_, Child.hProcess)) {
            TerminateProcess(Child.hProcess, 1);
            return false;
        }
        return ipc::Image(Child.hProcess).compare(Root + '/' + Image, Qt::CaseInsensitive) == 0
            && Identity == ipc::Identity(Child.hProcess, true) && ResumeThread(Child.hThread) != DWORD(-1);
    }
};

struct Operation
{
    std::stop_source stop_;
    QList<Frame> waiting_;
    quint64 page_ = 0;
    QString drive_;
};

struct Channel
{
    QDeadlineTimer deadline_{5000};
    quint64 last_ = 0;
    bool ready_ = false;
    QByteArray notified_;
    QHash<quint64, std::shared_ptr<Operation>> pending_;
    QHash<quint64, Window> streams_;
    QHash<quint64, quint64> owners_;
    QList<quint64> outgoing_;
    QSet<quint64> ended_;
    QHash<quint64, Frame> deferred_;
    void Forget(quint64 Stream)
    {
        owners_.remove(Stream);
        streams_.remove(Stream);
        outgoing_.removeAll(Stream);
        ended_.remove(Stream);
        deferred_.remove(Stream);
    }
};

struct Session
{
    Principal caller_;
    Gate gate_;
    Offer offer_;
    QHash<int, Channel> channels_;
    QString address_;
    qsizetype buffered_ = 0;
};

QCborMap ok(QByteArray Payload = {}) { return {{1, true}, {2, Payload}}; }
}

struct Receiver::State
{
    Options config_;
    QHash<QByteArray, Session> sessions_;
    QHash<QByteArray, qint64> addressSeq_;
    std::mutex lock_;
    QByteArray drain_;
    QSet<QByteArray> disconnect_;
    struct Completion
    {
        QByteArray session_;
        int index_;
        Frame reply_;
    };
    struct Outbox
    {
        Handle wake_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        std::mutex completedLock_;
        std::condition_variable_any space_;
        QList<Completion> completed_;
        qsizetype bytes_ = 0;
    };
    std::shared_ptr<Outbox> outbox_ = std::make_shared<Outbox>();
    Handle& wake_ = outbox_->wake_;

    QByteArray Update()
    {
        std::lock_guard Guard(lock_);
        return drain_;
    }

    QCborMap Signed(const QByteArray& SessionId, const QString& Subject, const QByteArray& Key, const QString& Source)
    {
        auto Peer = QByteArray::fromHex(Subject.toLatin1());
        if (Peer.size() != 16 || Peer.toHex() != Subject.toLatin1() || sessions_.contains(SessionId)
            || sessions_.size() >= 32 || !Update().isEmpty()) return {};
        auto& Store = *config_.registry_;
        if (!Store.Expire(GetTickCount64())) return {};
        auto Record = Store.Active(Peer);
        const bool Outbound = config_.notificationKey_ && config_.notificationKey_(Peer, Key);
        bool Reverse = Outbound || (Record && Record->peer_.notify_ == Key);
        const bool Registration = !Record || Record->peer_.user_ != Key;
        if (!Reverse && !Store.Authenticate(Peer, Key, SessionId, true, GetTickCount64())) return {};
        Record = Store.Active(Peer);
        if (!Outbound && (!Record || (Reverse ? Record->peer_.notify_ : Record->peer_.user_) != Key)) return {};
        auto& S = sessions_[SessionId];
        auto& G = S.gate_;
        S.address_ = Source;
        G.generation_ = Outbound ? 1 : Record->local_.generation_;
        S.caller_ = {Peer, Key, SessionId, G.generation_, Reverse};
        if (!Reverse && config_.connected_) config_.connected_(S.caller_, Source, Registration);
        G.verified_ = true;
        G.address_ = Reverse;
        if (Reverse) G.features_ = {"address.notify"};
        else for (const auto& F : config_.features_) {
            if (!Record->local_.terminal_ && permits(Terminal, F)) continue;
            if (!Record->local_.manage_ && (F == "fs.write" || F == "fs.copy" || F == "fs.rename"
                || F == "fs.attrs" || F == "edit.patch" || F == "job.stage" || F == "admin.approve")) continue;
            if (Features().contains(F) && F != "exec") G.features_ << F;
        }
        return {{1, true}, {3, QCborArray::fromStringList(G.features_)}, {4, Reverse}, {5, G.generation_}};
    }

    QCborMap Next(Session& S, Channel& C, const QString& Name)
    {
        if (!config_.next_ || C.outgoing_.isEmpty()) return ok();
        quint64 Busy = 0;
        for (const auto& Other : std::as_const(S.channels_))
            for (auto W : Other.streams_) Busy += W.received_ - W.consumed_;
        if (Busy >= TotalWindow) return ok();
        for (int I = 0; I < C.outgoing_.size(); ++I) {
            const auto Stream = C.outgoing_.takeFirst();
            C.outgoing_.append(Stream);
            auto& W = C.streams_[Stream];
            const auto Request = C.owners_[Stream];
            auto Max = std::min<quint64>({S.offer_.frame_, TotalWindow - Busy, Name == Terminal ? 16384u : MaxData,
                W.limit_ - (W.received_ - W.consumed_)});
            auto Active = C.pending_.value(Request);
            if (!Active || Active->stop_.stop_requested()) {
                if (W.received_ != W.consumed_) continue;
                if (config_.aborted_) config_.aborted_(S.caller_, Name, Request);
                C.pending_.remove(Request);
                C.Forget(Stream);
                return ok(Pack({Kind::Error, Request, 0, 0, Encode(Error{storage::ErrorCategory::Cancelled, "cancel"}.Fields())}));
            }
            if (!Max) continue;
            if (C.deferred_.contains(Stream) && W.received_ != W.consumed_) continue;
            auto Reply = C.deferred_.contains(Stream) ? std::optional<Frame>(C.deferred_.take(Stream))
                : config_.next_(S.caller_, Name, Request, Stream, W.received_, quint32(Max));
            if (!Reply) continue;
            if (Reply->request_ != Request || Reply->body_.size() > S.offer_.frame_) return {};
            if (Reply->Final()) {
                if (Reply->kind_ != Kind::Error && !C.ended_.contains(Stream)) return {};
                C.pending_.remove(Request);
                C.Forget(Stream);
            } else {
                if (Reply->stream_ != Stream || Reply->seq_ != W.received_ || C.ended_.contains(Stream)) return {};
                if (Reply->kind_ == Kind::End) {
                    if (W.consumed_ != W.received_) {
                        C.deferred_.insert(Stream, *Reply);
                        continue;
                    }
                    C.ended_.insert(Stream);
                } else if (Reply->kind_ != Kind::Data || Reply->body_.size() > Max
                    || !W.Receive(Reply->seq_, quint32(Reply->body_.size()))) return {};
            }
            return ok(Pack(*Reply));
        }
        return ok();
    }

    QCborMap FrameReceived(Session& S, int Index, const QString& Name, const Frame& F)
    {
        auto& G = S.gate_;
        auto& C = S.channels_[Index];
        auto UpdateId = Update();
        if (!C.ready_) {
            if (C.deadline_.hasExpired() || F.kind_ != Kind::Hello || !UpdateId.isEmpty()) return {};
            auto Remote = Offer::Parse(F.Fields());
            if (!Remote || Remote->role_ != "peer") return {};
            Offer Local = Capabilities("peer", QString::number(G.generation_) + "-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
            Local.features_ = G.features_;
            Local.required_ = {G.address_ ? "address.notify" : "session"};
            Local.frame_ = MaxBody - 512;
            auto Common = Negotiate(Local, *Remote);
            if (!Common || !allowed(Name, Common->features_)) return {};
            if (!G.negotiated_) {
                if (!G.address_ && Name == Control && config_.returnPort_) {
                    // Use only the port advertised inside the authenticated channel.
                    // The destination IP always comes from the accepted socket.
                    auto Port = Remote->instance_.startsWith("broker-p") ? Remote->instance_.mid(8).toUShort() : 0;
                    config_.returnPort_(S.caller_, S.address_, quint16(Port));
                }
                S.offer_ = *Common;
                G.negotiated_ = true;
                G.features_ = Common->features_;
            } else if (Remote->instance_ != S.offer_.instance_ || Common->features_ != G.features_
                || Common->frame_ != S.offer_.frame_ || Common->window_ != S.offer_.window_) return {};
            C.ready_ = true;
            auto Welcome = S.offer_.Fields();
            return {{1, true}, {2, Pack({Kind::Welcome, 0, 0, 0, Encode(Welcome)})},
                {3, QCborArray::fromStringList(G.features_)}};
        }
        if (F.body_.size() > S.offer_.frame_) return {};
        if (F.kind_ == Kind::Ping) return ok(Pack({Kind::Pong, 0, 0, 0, Encode({})}));
        if (F.kind_ == Kind::Request) {
            if (!(F.request_ & 1) || F.request_ <= C.last_ || !UpdateId.isEmpty()) return {};
            C.last_ = F.request_;
            auto R = Request::Parse(F.Fields());
            if (!R || R->generation_ != G.generation_ || !R->id_.isEmpty() || !permits(Name, R->op_)
                || !G.features_.contains(R->op_)) return {};
            if (G.address_) {
                auto Seq = R->args_.value(1).toInteger(), Port = R->args_.value(2).toInteger();
                if (R->args_.size() != 2 || Seq <= addressSeq_.value(S.caller_.peer_) || Port <= 0 || Port > 65535
                    || !R->operationId_.isEmpty() || !config_.address_
                    || !config_.address_(S.caller_, S.address_, quint16(Port), Seq)) return {};
                addressSeq_[S.caller_.peer_] = Seq;
                return ok(Pack({Kind::Response, F.request_, 0, 0, Encode({})}));
            }
            if (R->op_ == "session" && R->args_.isEmpty())
                return ok(Pack({Kind::Response, F.request_, 0, 0, Encode({{1, G.generation_}})}));
        } else if (F.kind_ == Kind::Credit) {
            auto Count = F.Fields().value(1).toInteger();
            if (!C.outgoing_.contains(F.stream_) || C.owners_.value(F.stream_) != F.request_
                || Count < 1 || Count > FileWindow || F.Fields().size() != 1
                || !C.streams_[F.stream_].Consume(F.seq_, quint32(Count))) return {};
            SetEvent(wake_.value_);
            return ok();
        } else if (F.kind_ == Kind::Data || F.kind_ == Kind::End) {
            if (G.address_ || C.outgoing_.contains(F.stream_) || !C.streams_.contains(F.stream_) || C.owners_.value(F.stream_) != F.request_) return {};
            auto& W = C.streams_[F.stream_];
            if (F.kind_ == Kind::Data) {
                if ((Name == Terminal && F.body_.size() > 16384) || !W.Receive(F.seq_, quint32(F.body_.size()))) return {};
            } else if (F.seq_ != W.received_) return {};
        } else if (F.kind_ != Kind::Cancel || G.address_ || F.request_ > C.last_) return {};
        if (!config_.request_ && !config_.execute_) return {};
        if (F.kind_ == Kind::Cancel) {
            if (auto Work = C.pending_.value(F.request_)) {
                Work->stop_.request_stop();
                SetEvent(wake_.value_);
                if (Work->waiting_.isEmpty() && !C.outgoing_.contains(C.owners_.key(F.request_))) {
                    auto Stream = C.owners_.key(F.request_);
                    if (config_.aborted_) config_.aborted_(S.caller_, Name, F.request_);
                    C.Forget(Stream);
                    C.pending_.remove(F.request_);
                    return ok(Pack({Kind::Error, F.request_, 0, 0, Encode(Error{storage::ErrorCategory::Cancelled, "cancel"}.Fields())}));
                }
            }
            return ok();
        }
        if (F.kind_ == Kind::Request) {
            int Count = 0;
            for (const auto& Other : std::as_const(S.channels_)) Count += int(Other.pending_.size());
            if (Count >= 64) return {};
            auto New = std::make_shared<Operation>();
            if (config_.drive_) {
                if (auto RequestInfo = Request::Parse(F.Fields()))
                    New->drive_ = config_.drive_(S.caller_, *RequestInfo);
            }
            C.pending_.insert(F.request_, New);
        }
        auto Work = C.pending_.value(F.request_);
        if (!Work || S.buffered_ + F.body_.size() > TotalWindow || Work->waiting_.size() >= 256) return {};
        S.buffered_ += F.body_.size();
        Work->waiting_.append(F);
        if (Work->waiting_.size() == 1) {
            queued_.append({S.caller_, Index, Name, Work});
            Dispatch();
        }
        return ok();
    }

    struct Queued
    {
        Principal who_;
        int index_;
        QString channel_;
        std::shared_ptr<Operation> work_;
    };
    QList<Queued> queued_;
    std::mutex admission_;
    QHash<QByteArray, int> running_;
    QHash<QString, int> drives_;
    QThreadPool workers_;

    void Dispatch()
    {
        std::lock_guard Guard(admission_);
        for (auto It = queued_.begin(); It != queued_.end();) {
            const auto& SessionId = It->who_.session_;
            const auto& Drive = It->work_->drive_;
            if (!sessions_.contains(SessionId)) {
                It = queued_.erase(It);
                continue;
            }
            // Keys must not wait for the files. A terminal request never blocks for long.
            if (!It->work_->stop_.stop_requested() && It->channel_ != Terminal &&
                (running_.value(SessionId) >= 6 || (!Drive.isEmpty() && drives_.value(Drive) >= 4))) {
                ++It;
                continue;
            }
            ++running_[SessionId];
            if (!Drive.isEmpty()) ++drives_[Drive];
            Start(*It);
            It = queued_.erase(It);
        }
    }

    void Start(const Queued& Item)
    {
        auto Who = Item.who_;
        auto Name = Item.channel_;
        auto Index = Item.index_;
        auto Work = Item.work_;
        auto Input = Work->waiting_.first();
        workers_.start([this, Who, Index, Name, Input, Work] {
            auto Release = qScopeGuard([&] {
                std::lock_guard Guard(admission_);
                if (!--running_[Who.session_]) running_.remove(Who.session_);
                if (!Work->drive_.isEmpty() && !--drives_[Work->drive_]) drives_.remove(Work->drive_);
                SetEvent(wake_.value_);
            });
            auto Stop = Work->stop_.get_token();
            HANDLE Thread{};
            DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &Thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
            Handle ThreadHandle(Thread);
            std::stop_callback Interrupt(Stop, [Thread] { if (Thread) CancelSynchronousIo(Thread); });
            const bool Watch = Input.kind_ == Kind::Request && Input.Fields().value(1) == "fs.watch";
            auto Post = [Weak = std::weak_ptr<Outbox>(outbox_), SessionId = Who.session_, Index, Stop, Watch](Frame Reply) {
                auto Owner = Weak.lock();
                if (!Owner) return false;
                std::unique_lock Guard(Owner->completedLock_, std::defer_lock);
                auto Size = Reply.body_.size();
                auto Fits = [&] { return Owner->completed_.size() < 1024 && Owner->bytes_ + Size <= TotalWindow; };
                if (Watch && !Reply.Final()) {
                    if (!Guard.try_lock() || !Fits()) return false;
                } else {
                    Guard.lock();
                    // A watch can finish once. Its small final reply has a
                    // reserved slot bounded by the pending-request limits.
                    if (!Watch && !Owner->space_.wait_for(Guard, Stop, std::chrono::seconds(30), Fits)) return false;
                }
                Owner->bytes_ += Size;
                Owner->completed_.append({SessionId, Index, std::move(Reply)});
                SetEvent(Owner->wake_.value_);
                return true;
            };
            auto Emit = [Stop, Post, Work, Id = Input.request_](QCborMap Page) {
                if (Stop.stop_requested()) return false;
                if (!Post({Kind::Event, Id, 0, Work->page_ + 1, Encode(Page)})) return false;
                ++Work->page_;
                return true;
            };
            Frame Reply{Kind::Error, Input.request_, 0, 0, Encode(Error{storage::ErrorCategory::Cancelled, "cancel"}.Fields())};
            try {
                if (!Stop.stop_requested()) {
                    if (Input.kind_ == Kind::Request && config_.defer_ && config_.defer_(Who, Input, Stop, Emit, Post))
                        return;
                    Reply = config_.execute_ ? config_.execute_(Who, Name, Input, Stop, Emit)
                                             : config_.request_(Who, Name, Input);
                }
            } catch (...) {
                Reply.body_ = Encode(Error{storage::ErrorCategory::Unavailable, "file.failed"}.Fields());
            }
            Post(Reply);
        });
    }

    QCborMap Complete(Session& S, int Index, const Frame& Reply)
    {
        auto& C = S.channels_[Index];
        auto Name = S.gate_.channels_.value(Index);
        auto Work = C.pending_.value(Reply.request_);
        if (!Work || Work->waiting_.isEmpty()) return {};
        if (Reply.kind_ == Kind::Event) return ok(Pack(Reply));
        auto F = Work->waiting_.takeFirst();
        S.buffered_ -= F.body_.size();
        if (Reply.request_ != F.request_ || Reply.body_.size() > S.offer_.frame_) return {};
        if (F.kind_ == Kind::Request && Reply.kind_ == Kind::Open) {
            int Total = 0;
            for (const auto& Other : std::as_const(S.channels_)) Total += int(Other.streams_.size());
            if ((Name != Data && Name != Terminal) || Total >= 16 || !Reply.stream_ || C.streams_.contains(Reply.stream_))
                return {};
            C.streams_.insert(Reply.stream_, Window{Reply.seq_, Reply.seq_,
                std::min(S.offer_.window_, Name == Terminal ? MaxData : FileWindow)});
            C.owners_[Reply.stream_] = F.request_;
            auto Direction = Reply.Fields().value(5).toString();
            auto Op = F.Fields().value(1).toString();
            if (Direction == "send" && config_.next_) C.outgoing_.append(Reply.stream_);
            else if (Direction != "receive" || (Name == Data && Op != "fs.write" && Op != "edit.patch")) return {};
        } else if (F.kind_ == Kind::Data && Reply.kind_ == Kind::Credit) {
            auto Count = Reply.Fields().value(1).toInteger();
            if (Reply.stream_ != F.stream_ || Count <= 0 || Count > MaxData
                || !C.streams_[F.stream_].Consume(Reply.seq_, quint32(Count))) return {};
        } else if (!Reply.Final()) return {};
        if (!Reply.Final() && Work->stop_.stop_requested() && !C.outgoing_.contains(Reply.stream_)) {
            if (config_.aborted_) config_.aborted_(S.caller_, Name, F.request_);
            C.Forget(Reply.stream_);
            C.pending_.remove(F.request_);
            for (const auto& Waiting : std::as_const(Work->waiting_)) S.buffered_ -= Waiting.body_.size();
            return ok(Pack({Kind::Error, F.request_, 0, 0, Encode(Error{storage::ErrorCategory::Cancelled, "cancel"}.Fields())}));
        }
        if (Reply.Final()) {
            auto Stream = C.owners_.key(F.request_);
            if (Stream && Reply.kind_ == Kind::Error && config_.aborted_) config_.aborted_(S.caller_, Name, F.request_);
            C.Forget(Stream);
            C.pending_.remove(F.request_);
            for (const auto& Waiting : std::as_const(Work->waiting_)) S.buffered_ -= Waiting.body_.size();
        } else if (!Work->waiting_.isEmpty()) {
            queued_.append({S.caller_, Index, Name, Work});
            Dispatch();
        }
        return ok(Pack(Reply));
    }

    QCborMap HandleEvent(const QCborMap& M)
    {
        auto Event = M.value(1).toInteger(), Index = M.value(2).toInteger(-1);
        auto Id = M.value(3).toByteArray(), Payload = M.value(5).toByteArray();
        auto Subject = M.value(4).toString(), Source = M.value(6).toString();
        if (M.size() != 6 || Id.size() < 32 || Id.size() > 64 || Index < 0 || Index >= 16
            || Source.isEmpty() || Source.size() > 128 || Subject.size() > 64) return {};
        if (Event == HcClosed) {
            if (config_.pairing_) config_.pairing_->Abort(Id);
            if (sessions_.contains(Id)) Cancel(sessions_[Id]);
            if (sessions_.contains(Id) && config_.closed_) config_.closed_(sessions_[Id].caller_);
            sessions_.remove(Id);
            return ok();
        }
        if (Event == HcPairStart || Event == HcPairProof) {
            if (!config_.pairing_ || sessions_.contains(Id) || !Update().isEmpty() || Payload.size() > 90000) return {};
            auto Bytes = QByteArray::fromBase64(Payload, QByteArray::AbortOnBase64DecodingErrors);
            if (Bytes.isEmpty() || Bytes.toBase64() != Payload) return {};
            if (Event == HcPairStart) {
                auto Answer = config_.pairing_->Begin(Bytes, Id, randomBytes(16), randomBytes(32),
                    Source.toLatin1(), GetTickCount64());
                return Answer.isEmpty() ? QCborMap() : ok(Answer.toBase64());
            }
            auto Record = config_.pairing_->Finish(Bytes, Id, GetTickCount64());
            return Record && config_.registry_->Stage(*Record, GetTickCount64()) ? ok() : QCborMap();
        }
        if (Event == HcSigned) return Signed(Id, Subject, Payload, Source);
        if (!sessions_.contains(Id)) return {};
        auto& S = sessions_[Id];
        auto& G = S.gate_;
        auto Current = config_.registry_->Active(S.caller_.peer_);
        const bool Outbound = G.address_ && config_.notificationKey_
            && config_.notificationKey_(S.caller_.peer_, S.caller_.key_);
        if (Source != S.address_ || (!Outbound && (!Current || Current->local_.generation_ != G.generation_
            || S.caller_.key_ != (G.address_ ? Current->peer_.notify_ : Current->peer_.user_)))) return {};
        if (Event == HcValidate) return ok();
        if (Event == HcOpen || Event == HcSubsystem) {
            if (!Update().isEmpty() || !G.Check(int(Event), int(Index), Subject)) return {};
            if (Event == HcSubsystem) {
                G.channels_.insert(int(Index), Subject);
                S.channels_.insert(int(Index), Channel{});
            }
            return ok();
        }
        if (!G.channels_.contains(int(Index)) || G.channels_.value(int(Index)) != Subject) return {};
        if (Event == HcTick) {
            auto& C = S.channels_[int(Index)];
            if (!C.ready_ && C.deadline_.hasExpired()) return {};
            auto Notice = Update();
            if (C.ready_ && Subject == Control && !Notice.isEmpty() && C.notified_ != Notice
                && G.features_.contains("update.notice")) {
                C.notified_ = Notice;
                return ok(Pack({Kind::Draining, 0, 0, 0, Encode({{1, Notice}})}));
            }
            return ok();
        }
        QList<Frame> Frames;
        Decoder Input;
        if (Event != HcBytes || !Input.Feed(Payload, Frames) || !Input.Complete() || Frames.size() != 1) return {};
        return FrameReceived(S, int(Index), Subject, Frames[0]);
    }

    void Cancel(Session& S)
    {
        for (const auto& C : std::as_const(S.channels_))
            for (const auto& W : C.pending_) W->stop_.request_stop();
    }

    bool Flush(Pipe& P, std::stop_token Stop)
    {
        QSet<QByteArray> Disconnect;
        {
            std::lock_guard Guard(lock_);
            Disconnect.swap(disconnect_);
        }
        if (!Disconnect.isEmpty()) {
            for (auto It = sessions_.begin(); It != sessions_.end();) {
                if (!Disconnect.contains(It->caller_.peer_)) { ++It; continue; }
                Cancel(*It);
                if (config_.closed_) config_.closed_(It->caller_);
                It = sessions_.erase(It);
            }
        }
        Dispatch();
        auto& [Wake, completedLock_, space_, completed_, bytes_] = *outbox_;
        auto Send = [&](const Session& S, int Index, const QCborMap& Result) {
            auto Bytes = Result.value(2).toByteArray();
            if (Result.value(1).toBool() && Bytes.isEmpty()) return true;
            return P.Send({Kind::Event, 1, 0, 1, Encode({{1, S.caller_.session_}, {2, Index}, {3, Bytes}})}, Stop);
        };
        for (int N = 0; N < 16; ++N) {
            std::unique_lock Guard(completedLock_);
            if (completed_.isEmpty()) break;
            auto Item = completed_.takeFirst();
            bytes_ -= Item.reply_.body_.size();
            if (!completed_.isEmpty()) SetEvent(wake_.value_);
            Guard.unlock();
            space_.notify_all();
            auto I = sessions_.find(Item.session_);
            if (I == sessions_.end()) continue;
            auto Current = config_.registry_->Active(I->caller_.peer_);
            if (!Current || Current->local_.generation_ != I->caller_.generation_
                || Current->peer_.user_ != I->caller_.key_) continue;
            if (!Send(*I, Item.index_, Complete(*I, Item.index_, Item.reply_))) return false;
        }
        for (auto& S : sessions_) {
            for (auto I = S.channels_.begin(); I != S.channels_.end(); ++I) {
                if (I->outgoing_.isEmpty()) continue;
                auto Current = config_.registry_->Active(S.caller_.peer_);
                if (!Current || Current->local_.generation_ != S.caller_.generation_
                    || Current->peer_.user_ != S.caller_.key_) continue;
                auto Result = Next(S, *I, S.gate_.channels_.value(I.key()));
                if (!Send(S, I.key(), Result)) return false;
                if (!Result.value(2).toByteArray().isEmpty()) SetEvent(wake_.value_);
            }
        }
        return true;
    }

    bool Serve(std::stop_token Stop)
    {
        Process Child;
        if (!Child.Start()) return false;
        auto& P = Child.ipc_;
        Frame Hello{}, Ready{};
        if (!P.Receive(Hello, QDeadlineTimer(5000), Stop) || Hello.kind_ != Kind::Hello) return false;
        auto Greeting = Offer::Parse(Hello.Fields());
        if (!Greeting || Greeting->role_ != "listener" || !Negotiate(Capabilities("peer", {}), *Greeting)) return false;
        auto Init = Encode({{1, config_.bind_}, {2, config_.port_}, {3, config_.internet_}});
        if (!P.Send({Kind::Welcome, 0, 0, 0, Init}, Stop)
            || !P.Send({Kind::Data, 1, 1, 0, config_.hostPrivate_}, Stop)
            || !P.Receive(Ready, QDeadlineTimer(5000), Stop) || Ready.kind_ != Kind::Response || Ready.request_ != 1)
            return false;
        auto Port = Ready.Fields().value(1).toInteger();
        if (Port < 1 || Port > 65535) return false;
        if (config_.ready_) config_.ready_(quint16(Port), GetProcessId(P.process_.value_));
        quint64 Serial = 1;
        while (!Stop.stop_requested() && P.Wait(wake_.value_, INFINITE)) {
            ResetEvent(wake_.value_);
            if (Stop.stop_requested() || !Flush(P, Stop)) break;
            if (!P.Available()) continue;
            Frame F{};
            if (!P.Receive(F, QDeadlineTimer(5000), Stop) || F.kind_ != Kind::Request || F.request_ != (Serial += 2)) break;
            auto Reply = HandleEvent(F.Fields());
            if (!P.Send({Kind::Response, F.request_, 0, 0, Encode(Reply)}, Stop)) break;
        }
        return true;
    }

    void Run(std::stop_token Stop)
    {
        if (!config_.enabled_ || config_.hostPrivate_.isEmpty() || config_.hostPrivate_.size() > 16384
            || !config_.registry_ || !wake_) return;
        for (int Attempt = 0; !Stop.stop_requested() && Attempt <= 3; ++Attempt) {
            if (Attempt) {
                QDeadlineTimer Delay(1000 << (Attempt - 1));
                while (!Stop.stop_requested() && !Delay.hasExpired()) {
                    WaitForSingleObject(wake_.value_, DWORD(Delay.remainingTime()));
                    ResetEvent(wake_.value_);
                }
                if (Stop.stop_requested()) break;
            }
            if (!Update().isEmpty()) break;
            Serve(Stop);
            if (!Stop.stop_requested() && config_.failed_) config_.failed_();
            for (auto& S : sessions_) {
                Cancel(S);
                if (config_.closed_) config_.closed_(S.caller_);
            }
            sessions_.clear();
            queued_.clear();
            if (config_.pairing_) config_.pairing_->Cancel();
        }
    }
};

Receiver::Receiver(Options Config) : state_(std::make_unique<State>())
{
    state_->workers_.setMaxThreadCount(16);
    state_->config_ = Config;
    thread_ = std::jthread([this](std::stop_token Stop) { state_->Run(Stop); });
}

void Receiver::Drain(QByteArray Id)
{
    std::lock_guard Guard(state_->lock_);
    if (Id.size() == 16 || Id.isEmpty()) state_->drain_ = std::move(Id);
}

void Receiver::Disconnect(const QByteArray& Peer)
{
    std::lock_guard Guard(state_->lock_);
    state_->disconnect_.insert(Peer);
    Notify();
}

void Receiver::Notify() { SetEvent(state_->wake_.value_); }

void Receiver::Stop()
{
    thread_.request_stop();
    SetEvent(state_->wake_.value_);
}

Receiver::~Receiver() { Stop(); }
}
