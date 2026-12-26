#include "stdafx.h"
#include "broker.hpp"

/// 모듈
#include "work.hpp"
#include "peer.hpp"
#include "index/listener.hpp"
/// 고유 라이브러리
#include "UniqueLibs/remote/profiles/profiles.hpp"
#include "auth/connection.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/ipc/pipe.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QSet>
#include <QThread>
#include <io.h>
#include <list>
#include <map>
namespace hc::remote
{
    namespace
    {
        using Call = std::shared_ptr<Work>;
        struct Revision
        {
            DWORD volume_, high_, low_, size_, timeHigh_, timeLow_;
            bool operator==(const Revision &) const = default;
            static std::optional<Revision> Read(QFile &File)
            {
                BY_HANDLE_FILE_INFORMATION Info{};
                auto H = reinterpret_cast<HANDLE>(_get_osfhandle(File.handle()));
                if (!GetFileInformationByHandle(H, &Info) || Info.nFileSizeHigh || Info.nFileSizeLow > 16 * 1024 * 1024 ||
                    (!Info.nFileIndexHigh && !Info.nFileIndexLow))
                    return {};
                return Revision{Info.dwVolumeSerialNumber,
                                Info.nFileIndexHigh,
                                Info.nFileIndexLow,
                                Info.nFileSizeLow,
                                Info.ftLastWriteTime.dwHighDateTime,
                                Info.ftLastWriteTime.dwLowDateTime};
            }
        };
        struct Session
        {
            QList<QJsonObject> chain_;
            QString config_;
            IdleTimer idle_;
            QMutex lock_;
            QList<Call> jobs_;
            // The session also waits for its socket while a shell is open.
            Handle event_{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
            bool authenticating_ = false;
            std::shared_ptr<LinkHealth> health_ = std::make_shared<LinkHealth>();
            std::atomic_int shells_ = 0;
            std::jthread owner_;
            explicit Session(QList<QJsonObject> Chain, QString Config)
                : chain_(std::move(Chain)), config_(Config), owner_([this](std::stop_token Stop) { run(Stop); })
            {
            }
            ~Session()
            {
                owner_.request_stop();
                SetEvent(event_.value_);
            }
            void Post(Call C)
            {
                QMutexLocker Guard(&lock_);
                if (C->request_.op_.startsWith("fs."))
                    C->Queued(true);
                else if (authenticating_)
                    C->Waiting(true);
                jobs_ << std::move(C);
                SetEvent(event_.value_);
            }
            void run(std::stop_token Stop)
            {
                Connection Transport(chain_, config_, Stop);
                Transport.health_ = health_;
                Transport.authentication_ = [this](bool Start) {
                    QMutexLocker Lock(&lock_);
                    authenticating_ = Start;
                    for (auto &C : jobs_)
                        if (!C->request_.op_.startsWith("fs."))
                            C->Waiting(Start);
                };
                Transport.nextFile_ = [&](bool MetadataOnly, bool InCommand) -> Call {
                    QMutexLocker Guard(&lock_);
                    for (auto &C : jobs_)
                        if (C->request_.op_ == "fs.list" || C->request_.op_ == "fs.stat")
                            return jobs_.takeAt(jobs_.indexOf(C));
                    if (!MetadataOnly)
                        for (auto &C : jobs_)
                            if ((InCommand && (C->request_.op_ == "fs.write" || C->request_.op_ == "fs.rename" ||
                                               C->request_.op_ == "fs.attrs")) ||
                                C->request_.op_ == "fs.read" ||
                                (C->request_.op_ == "fs.write" && C->request_.args_.value(3).toInteger() == 2))
                                return jobs_.takeAt(jobs_.indexOf(C));
                    return {};
                };
                Transport.ready_ = event_.value_;
                Transport.nextShell_ = [this]() -> Call {
                    QMutexLocker Guard(&lock_);
                    for (auto I = jobs_.begin(); I != jobs_.end(); ++I)
                        if ((*I)->request_.op_ == "shell")
                        {
                            auto C = *I;
                            jobs_.erase(I);
                            return C;
                        }
                    return {};
                };
                while (!Stop.stop_requested())
                {
                    Transport.Tick();
                    Transport.ServeShells();
                    shells_ = Transport.Shells();
                    Call C;
                    {
                        QMutexLocker Guard(&lock_);
                        if (jobs_.isEmpty())
                        {
                            Guard.unlock();
                            Transport.Wait();
                            continue;
                        }
                        auto Priority = std::find_if(jobs_.begin(), jobs_.end(), [](auto &V) {
                            return V->request_.op_ == "fs.list" || V->request_.op_ == "fs.stat";
                        });
                        C = jobs_.takeAt(Priority == jobs_.end() ? 0 : Priority - jobs_.begin());
                    }
                    C->Queued(false);
                    if (C->Cancelled())
                        C->Fail("cancel", storage::ErrorCategory::Cancelled);
                    else if (C->request_.op_ == "shell")
                        Transport.Shell(C);
                    else
                        Transport.Execute(*C);
                }
            }
        };
        struct Broker
        {
            Scope scope_;
            std::stop_source stop_;
            QMutex mutex_;
            QMap<QString, std::shared_ptr<Session>> sessions_;
            QMap<QString, std::weak_ptr<peer::Link>> peers_;
            QMap<QString, std::weak_ptr<peer::IndexListener>> indexes_;
            struct Reference
            {
                Revision revision_;
                qint64 generation_;
                std::shared_ptr<Session> session_;
            };
            std::shared_ptr<Session> acquire(const Request &R, QMap<QString, Reference> &Refs)
            {
                QFile F(scope_.config_ + "/HyperCommander.json");
                if (!F.open(QIODevice::ReadOnly) || F.size() > 16 * 1024 * 1024)
                    return {};
                auto Rev = Revision::Read(F);
                auto Found = Refs.constFind(R.id_);
                if (Rev && Found != Refs.cend() && Found->revision_ == *Rev)
                    return !R.generation_ || R.generation_ == Found->generation_ ? Found->session_ : nullptr;
                auto Root = QJsonDocument::fromJson(F.readAll()).object();
                if (F.error() != QFile::NoError || Rev != Revision::Read(F))
                    return {};
                if (Root["schemaVersion"] != 1)
                    return {};
                auto Chain = profiles::Chain(Root["connections"].toObject(), R.id_);
                if (Chain.isEmpty())
                    return {};
                auto Generation = profiles::Generation(Chain);
                if (R.generation_ && R.generation_ != Generation)
                    return {};
                auto Key = R.id_ + '/' + QString::number(Generation);
                QMutexLocker Guard(&mutex_);
                if (!sessions_.contains(Key))
                {
                    if (sessions_.size() >= 64)
                        return {};
                    sessions_[Key] = std::make_shared<Session>(Chain, scope_.config_);
                }
                auto Selected = sessions_.value(Key);
                Refs.insert(R.id_, Reference{Rev.value_or(Revision{}), Generation, Selected});
                return Selected;
            }
            bool tick(qint64 Now)
            {
                QList<std::shared_ptr<Session>> Retired;
                QMutexLocker Guard(&mutex_);
                for (auto I = sessions_.begin(); I != sessions_.end();)
                {
                    auto &S = I.value();
                    auto Limit = S->chain_.last()["advanced"].toObject()["idleMin"].toInt(10) * 60000LL;
#if HC_REMOTE_FIXTURE
                    Limit = 2000;
#endif
                    if (S->idle_.Expired(Now, S.use_count() > 1 || S->shells_, Limit))
                    {
                        Retired.append(std::move(S));
                        I = sessions_.erase(I);
                    }
                    else
                        ++I;
                }
                return !sessions_.isEmpty();
            }
            void settings(Work &W)
            {
                auto &R = W.request_;
                auto Op = R.op_;
                if (Op == "peer.initialize" || Op == "peer.pair" || Op == "peer.notify")
                    return peer::Register(scope_.config_, W);
                if (Op == "agent.list" && R.id_.isEmpty() && R.args_.isEmpty())
                {
                    int Count = 0;
                    auto State = AgentCount(W.cancel_.get_token(), Count);
                    if (W.cancel_.stop_requested())
                        W.Fail("cancel", storage::ErrorCategory::Cancelled);
                    else
                        W.Reply({{1, State}, {2, Count}});
                    return;
                }
                auto Invalid = [&] { W.Fail("name.invalid", storage::ErrorCategory::InvalidRequest); };
                if (R.id_.isEmpty() || (Op != "test" && Op != "secret.forget" && !R.args_.isEmpty()))
                    return Invalid();
                if (Op == "test")
                {
                    auto Data = R.args_.value(1).toByteArray();
                    if (Data.isEmpty() || Data.size() > 262144 || R.args_.size() != 1)
                        return Invalid();
                    auto D = QJsonDocument::fromJson(Data);
                    auto Section = profiles::Defaults();
                    if (D.isArray())
                        Section["items"] = D.array();
                    else
                        Section = D.object();
                    auto Chain = profiles::Chain(Section, R.id_);
                    if (Chain.isEmpty())
                        return Invalid();
                    Connection Test(Chain, scope_.config_, W.cancel_.get_token());
                    Test.authentication_ = [](bool) {};
                    Test.Execute(W);
                    return;
                }
                if (Op == "cache.stat" || Op == "cache.clear")
                {
                    W.Reply({{1, 0}, {2, 0}});
                    return;
                }
                Store St(scope_.config_);
                QCborMap Result;
                bool Ok = false;
                if (Op == "secret.get" || Op == "secret.forget")
                {
                    auto Purpose = R.args_.value(1).toString();
                    if (Op == "secret.forget" && (R.args_.size() != 1 || !R.args_.value(1).isString() ||
                                                  (!Purpose.isEmpty() && Purpose != "password" && Purpose != "passphrase")))
                        return Invalid();
                    Ok = St.Secrets(R.id_, Purpose, Op == "secret.forget", Result);
                }
                else if (Op == "trust.get" || Op == "trust.forget")
                {
                    QFile File(scope_.config_ + "/HyperCommander.json");
                    if (!File.open(QIODevice::ReadOnly) || File.size() > 16 * 1024 * 1024)
                        return Invalid();
                    auto Section = QJsonDocument::fromJson(File.readAll()).object()["connections"].toObject();
                    auto Chain = profiles::Chain(Section, R.id_);
                    if (Chain.isEmpty())
                        return Invalid();
                    Ok = St.TrustInfo(Store::Host(Chain.last()), Result, Op == "trust.forget");
                }
                else
                    return Invalid();
                if (Ok)
                    W.Reply(Result);
                else
                    W.Fail("save.denied", storage::ErrorCategory::AccessDenied);
            }
            void serve(Pipe &P)
            {
                Frame F{};
                if (!P.Receive(F, QDeadlineTimer(5000)) || F.kind_ != Kind::Hello)
                    return;
                auto A = Offer::Parse(F.Fields());
                if (!A || A->role_ != P.role_ || A->instance_ != P.instance_)
                    return;
                auto B = Negotiate(Capabilities("broker", {}), *A);
                if (!B)
                {
                    P.Send({Kind::Error, 0, 0, 0,
                            Encode(Error{storage::ErrorCategory::Unsupported, "protocol.version"}.Fields())});
                    return;
                }
                if (!P.Send({Kind::Welcome, 0, 0, 0, Encode(B->Fields())}))
                    return;
                QMap<quint64, Call> Calls;
                std::map<quint64, std::jthread> Settings;
                struct CancelAll
                {
                    QMap<quint64, Call> &calls_;
                    ~CancelAll()
                    {
                        for (auto &C : calls_)
                            C->cancel_.request_stop();
                    }
                } Guard{Calls};
                QMap<QString, Reference> Refs;
                QMap<QString, std::shared_ptr<peer::Link>> Computers;
                QMap<QString, std::shared_ptr<peer::IndexListener>> Indexes;
                // Shells of this client on SSH servers. A changed profile gets a new session, its shells stay.
                QMap<QString, std::weak_ptr<Session>> Terminals;
                struct Presence
                {
                    std::stop_source source_;
                    ~Presence() { source_.request_stop(); }
                };
                // By connection. Closing one ends its shells, and so does the end of the client.
                std::map<QString, Presence> Presences;
                quint64 Last = 0;
                auto Wake = std::make_shared<Handle>(CreateEventW(nullptr, FALSE, FALSE, nullptr));
                if (!*Wake)
                    return;
                auto Notify = [Wake] { SetEvent(Wake->value_); };
                std::stop_callback Stopping(stop_.get_token(), Notify);
#if HC_REMOTE_FIXTURE
                qint64 Wakes = 0;
#endif
                while (P.Alive() && !stop_.stop_requested())
                {
                    for (auto I = Calls.begin(); I != Calls.end();)
                    {
                        auto C = I.value();
#if HC_REMOTE_FIXTURE
                        if (C->request_.op_ == "wait" && C->Cancelled())
                            C->Fail("cancel", storage::ErrorCategory::Cancelled);
#endif
                        QList<Frame> Replies;
                        {
                            QMutexLocker Lock(&C->mutex_);
                            Replies.swap(C->replies_);
                        }
                        bool Done = false;
                        for (auto &Reply : Replies)
                        {
                            if (Done || Reply.body_.size() > B->frame_ || !P.Send(Reply))
                                return;
                            Done = Reply.Final();
                        }
                        if (Done)
                        {
                            Settings.erase(I.key());
                            I = Calls.erase(I);
                        }
                        else
                            ++I;
                    }
                    if (!P.Available())
                    {
                        DWORD Timeout = INFINITE;
#if HC_REMOTE_FIXTURE
                        for (const auto &Call : Calls)
                            if (Call->request_.op_ == "wait")
                                Timeout = std::min(Timeout, DWORD(Call->deadline_.remainingTime()));
#endif
#if HC_REMOTE_FIXTURE
                        ++Wakes;
#endif
                        if (!P.Wait(Wake->value_, Timeout))
                            return;
                        continue;
                    }
                    if (!P.Receive(F, QDeadlineTimer(5000)) || F.body_.size() > B->frame_)
                        return;
                    if (F.kind_ == Kind::Cancel)
                    {
                        if (!(F.request_ & 1) || F.request_ > Last)
                            return;
                        if (auto C = Calls.value(F.request_))
                            C->cancel_.request_stop();
                        continue;
                    }
                    if (F.kind_ == Kind::Answer)
                    {
                        auto C = Calls.value(F.request_);
                        if (!C)
                            return;
                        QMutexLocker Lock(&C->mutex_);
                        if (!C->prompt_ || !C->answer_.isEmpty() || C->cancel_.stop_requested() || C->deadline_.hasExpired())
                            return;
                        C->answer_ = std::move(F.body_);
                        C->answered_.wakeOne();
                        continue;
                    }
                    if (F.kind_ != Kind::Request || F.request_ <= Last || !(F.request_ & 1) || Calls.size() >= 64)
                        return;
                    Last = F.request_;
                    auto R = Request::Parse(F.Fields());
                    if (!R)
                        return;
                    auto C = std::make_shared<Work>();
                    C->wake_ = Notify;
                    C->number_ = Last;
                    C->request_ = *R;
                    C->deadline_ = QDeadlineTimer(R->timeoutMs_);
                    if (R->op_.startsWith("shell"))
                        C->client_ = Presences[R->id_].source_.get_token();
                    Calls.insert(Last, C);
#if HC_REMOTE_FIXTURE
                    if (R->op_ == "wait")
                    {
                        continue;
                    }
#endif
                    if (R->op_ == "status")
                    {
#if HC_REMOTE_FIXTURE
                        C->Reply({{1, B->instance_}, {2, Wakes}});
#else
                        C->Reply({{1, B->instance_}});
#endif
                        continue;
                    }
                    if (R->op_ == "shutdown" && P.role_ == "hc")
                    {
                        P.Send({Kind::Draining, 0, 0, 0, Encode({})});
                        stop_.request_stop();
                        return;
                    }
                    if (R->op_ == "links")
                    {
                        QCborArray Rows;
                        const auto Row = [&Rows](const QString &Id, const LinkHealth &Now) {
                            Rows.append(QCborArray{Id, int(Now.state_.load()), Now.attempt_.load(), Now.Remaining(), Now.trip_.load()});
                        };
                        // 1 = 다른 프로그램이 연결해 둔 PC까지. 상태만 알리고 연결을 붙잡지 않는다.
                        if (R->args_.value(1).toBool()) {
                            QMap<QString, std::shared_ptr<peer::Link>> Shared;
                            {
                                QMutexLocker Guard(&mutex_);
                                for (auto I = peers_.cbegin(); I != peers_.cend(); ++I)
                                    if (auto Link = I.value().lock()) Shared.insert(I.key(), std::move(Link));
                            }
                            for (auto I = Shared.cbegin(); I != Shared.cend(); ++I)
                                Row(I.key(), I.value()->Health());
                            C->Reply({{1, Rows}});
                            continue;
                        }
                        for (auto I = Refs.cbegin(); I != Refs.cend(); ++I)
                            Row(I.key(), *I->session_->health_);
                        for (auto I = Computers.cbegin(); I != Computers.cend(); ++I)
                            Row(I.key(), I.value()->Health());
                        C->Reply({{1, Rows}});
                        continue;
                    }
                    if (R->op_ == "close")
                    {
                        Refs.remove(R->id_);
                        Indexes.remove(R->id_);
                        for (auto &Open : Calls)
                            if (Open->request_.op_.startsWith("shell") && Open->request_.id_ == R->id_)
                                Open->cancel_.request_stop();
                        Presences.erase(R->id_);
                        Computers.remove(R->id_);
                        C->Reply({});
                        continue;
                    }
                    static const QStringList Management{"trust.get", "trust.forget", "secret.get", "secret.forget",
                                                        "test", "agent.list", "cache.stat", "cache.clear", "peer.initialize", "peer.pair", "peer.notify"};
                    if (Management.contains(R->op_))
                    {
                        if (P.role_ != "hc")
                            return;
                        if (Settings.size() >= 4)
                            C->Fail("limit");
                        else
                            Settings.try_emplace(Last, [this, C] { settings(*C); });
                        continue;
                    }
                    const bool Compare = R->op_ == "compare" && B->features_.contains("compare") && !R->id_.isEmpty()
                        && (P.role_ == "hc" || P.role_ == "compare" || P.role_ == "cli");
                    bool PeerJob = R->op_ == "job.submit" || R->op_ == "job.follow" || R->op_ == "job.stage" || R->op_ == "peer.status"
                        || R->op_ == "shell" || R->op_ == "shell.resume" || R->op_ == "shell.build" || R->op_ == "admin.approve";
                    // A document window follows its own build but never types into a shell.
                    const auto Step = R->args_.value(2).toString();
                    const bool Building = P.role_ == "editor" && (R->op_ == "shell.build" || R->op_ == "shell.resume"
                        || (R->op_ == "shell" && (Step == "read" || Step == "close")));
                    if (PeerJob && R->id_.isEmpty()) return;
                    if (PeerJob && P.role_ != "hc" && !Building) {
                        // The document tree asks what it may change, and moves one listed item to the other PC's recycle bin.
                        const bool Editor = P.role_ == "editor";
                        if (!Editor && P.role_ != "compare" && P.role_ != "cli") return;
                        if (R->op_ == "peer.status") {
                            if (!Editor || !R->args_.isEmpty()) return;
                        } else if (R->op_ == "job.follow") {
                            if (Editor && R->args_.size() == 2 && R->args_.value(2) == "cancel") {}
                            else if (R->args_.size() != 3 || R->args_.value(2) != "wait") return;
                        } else if (R->op_ == "job.submit") {
                            if (R->args_.size() != 1) return;
                            const auto Job = Decode(R->args_.value(1).toByteArray());
                            if (!Job || Job->value(2) != R->operationId_ || Job->value(4).toArray().size() != 1 ||
                                Job->value(4).toArray().first().toMap().value(4).toByteArray().isEmpty()) return;
                            if (Editor) {
                                if (Job->value(3) != "recycle" || Job->size() != 4) return;
                            } else if (Job->value(3) == "copy") {
                                if (Job->size() != 8 || !Job->value(9).toBool() || Job->value(5).toMap().value(4).toByteArray().isEmpty() ||
                                    (Job->value(6) != "skip" && Job->value(6) != "replace")) return;
                            } else if (Job->value(3) != "delete" || Job->size() != 5 || Job->value(7) != "permanent") return;
                        } else return;
                    }
                    // The same requests drive a server and another PC. Only the PC resumes a shell.
                    if (R->op_ == "shell") {
                        auto Id = R->args_.value(1).toString();
                        std::shared_ptr<Session> Server;
                        if (R->args_.value(2) == "open") {
                            if (!Id.isEmpty()) return;
                            if (!Computers.contains(R->id_)) Server = acquire(*R, Refs);
                            if (Server) {
                                Id = profiles::NewId();
                                C->request_.args_.insert(1, Id);
                                Terminals.insert(Id, Server);
                            }
                        } else Server = Terminals.value(Id).lock();
                        if (Server) {
                            Server->Post(C);
                            if (R->args_.value(2) == "close") Terminals.remove(Id);
                            continue;
                        }
                        if (Refs.contains(R->id_) || Terminals.contains(Id)) {
                            C->Fail("link.failed");
                            continue;
                        }
                    }
                    if (R->op_ == "shell.resume" && !Computers.contains(R->id_) && acquire(*R, Refs)) {
                        C->Fail("permission.unsupported", storage::ErrorCategory::Unsupported);
                        continue;
                    }
                    const bool Index = R->op_ == "index.query" && B->features_.contains(R->op_) && !R->id_.isEmpty() && R->args_.isEmpty()
                        && (P.role_ == "search" || P.role_ == "hc");
                    const bool Picture = (R->op_ == "view.tile" || R->op_ == "view.pdf") && B->features_.contains(R->op_)
                        && !R->id_.isEmpty() && R->args_.value(1).toString().startsWith("hc://" + R->id_ + '/');
                    const bool Patch = R->op_ == "edit.patch" && B->features_.contains(R->op_) && !R->operationId_.isEmpty()
                        && (P.role_ == "editor" || P.role_ == "hc") && !R->id_.isEmpty()
                        && R->args_.value(1).toString().startsWith("hc://" + R->id_ + '/');
                    if (!Patch && !Picture && !Index && !PeerJob && !Compare && R->op_ != "open" && R->op_ != "exec" && !((R->op_.startsWith("fs.") || R->op_ == "view.lines") && B->features_.contains(R->op_)))
                        return;
                    if (R->op_ == "exec" && (!B->features_.contains("exec") || P.role_ != "hc" || R->operationId_.isEmpty()))
                        return;
                    if (R->op_ == "open" && !R->args_.isEmpty())
                        return;
                    if (R->op_ == "exec" && (R->args_.size() != 1 || !R->args_.value(1).isByteArray() ||
                                             R->args_.value(1).toByteArray().size() > 4096))
                        return;
                    if (R->op_ == "fs.write" || R->op_ == "fs.rename" || R->op_ == "fs.attrs" || R->op_ == "fs.copy")
                    {
                        if (R->operationId_.isEmpty() || (P.role_ != "hc" && P.role_ != "editor" && P.role_ != "compare" && P.role_ != "cli"))
                            return;
                    }
                    if (R->op_ == "fs.write" && R->args_.value(3).toInteger() == 2)
                    {
                        auto Count = R->args_.value(6).toInteger(-1), Offset = R->args_.value(5).toInteger(-1);
                        if (Count < 1 || Count > FileWindow || Offset < 0 || Offset > INT64_MAX - Count)
                            return;
                        qint64 Used = Count;
                        for (auto &Existing : Calls)
                            Used += Existing->payload_.size();
                        if (Used > TotalWindow)
                            return;
                        auto receive = [&](Kind Type) {
                            return P.Receive(F, C->deadline_, stop_.get_token()) && F.kind_ == Type && F.request_ == Last &&
                                   F.stream_ == 1 && F.seq_ == quint64(Offset + C->payload_.size());
                        };
                        if (!receive(Kind::Open) || F.Fields().value(2).toInteger() != Count)
                            return;
                        C->payload_.reserve(Count);
                        while (C->payload_.size() < Count)
                        {
                            if (!receive(Kind::Data) || F.body_.size() > Count - C->payload_.size())
                                return;
                            C->payload_ += F.body_;
                            C->deadline_ = QDeadlineTimer(R->timeoutMs_);
                        }
                        if (!receive(Kind::End))
                            return;
                    }
                    if (Patch || Picture || Compare || Index || PeerJob || ((R->op_.startsWith("fs.") || R->op_ == "view.lines") && !R->id_.isEmpty() &&
                        R->args_.value(1).toString().startsWith("hc://" + R->id_ + '/')))
                    {
                        auto& Link = Computers[R->id_];
                        if (!Link) {
                            QMutexLocker Guard(&mutex_);
                            for (auto I = peers_.begin(); I != peers_.end();)
                                if (I.value().expired()) I = peers_.erase(I);
                                else ++I;
                            if (!peers_.contains(R->id_) && peers_.size() >= 64) {
                                C->Fail("limit");
                                continue;
                            }
                            Link = peers_[R->id_].lock();
                            if (!Link) peers_[R->id_] = Link = std::make_shared<peer::Link>(scope_.config_, R->id_);
                        }
                        if (Index) {
                            auto& Listener = Indexes[R->id_];
                            if (!Listener) {
                                QMutexLocker Guard(&mutex_);
                                indexes_.removeIf([](auto I) { return I.value().expired(); });
                                Listener = indexes_[R->id_].lock();
                                if (!Listener) indexes_[R->id_] = Listener =
                                    std::make_shared<peer::IndexListener>(scope_, R->id_, B->instance_, Link);
                            }
                            if (Listener->Name().isEmpty()) {
                                Listener.reset();
                                C->Fail("link.unavailable");
                            } else C->Reply({{1, Listener->Name()}, {2, B->instance_}});
                            continue;
                        }
                        Link->Post(C);
                        continue;
                    }
                    auto S = acquire(*R, Refs);
                    if (!S)
                    {
                        C->Fail("name.invalid", storage::ErrorCategory::InvalidRequest);
                        continue;
                    }
                    S->Post(C);
                }
                if (stop_.stop_requested())
                    P.Send({Kind::Draining, 0, 0, 0, Encode({})});
            }
        };
    } // namespace
    int RunBroker(const QString &Config)
    {
        auto S = Scope::Current(Config);
        if (!S || S->role_ != "broker" || !S->Ready())
            return 2;
        auto Listener = Listen(*S, true);
        if (!Listener)
            return 3;
        Broker B{*S};
        struct Connection
        {
            std::atomic_bool done_{};
            std::jthread worker_;
        };
        std::list<Connection> Clients;
        IdleTimer Idle;
#if HC_REMOTE_FIXTURE
        constexpr int BrokerIdle = 2000;
#else
        constexpr int BrokerIdle = 30000;
#endif
        QElapsedTimer Clock;
        Clock.start();
        while (!B.stop_.stop_requested() && Listener && S->Ready())
        {
            Clients.remove_if([](auto &C) { return C.done_.load(); });
            auto P = Accept(Listener, *S, QDeadlineTimer(1000), B.stop_.get_token());
            if (P && Clients.size() < 63)
            {
                auto &C = Clients.emplace_back();
                C.worker_ = std::jthread([&B, &C, P = std::move(P)] {
                    B.serve(*P);
                    C.done_ = true;
                });
            }
            if (Idle.Expired(Clock.elapsed(), B.tick(Clock.elapsed()) || !Clients.empty(), BrokerIdle))
                break;
        }
        B.stop_.request_stop();
        Clients.clear();
        return 0;
    }
} // namespace hc::remote
