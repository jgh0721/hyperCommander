#include "stdafx.h"
#include <winsock2.h>
#include "peer.hpp"

/// 모듈
#include "../peer/peer.hpp"
#include "HyperCommanderBuiltInPlugin/HyperSsh/api.h"
#include "HyperCommanderBuiltInPlugin/HyperSsh/network.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/ipc/pipe.hpp"
#include "commonLibs/remote/storage/computers.hpp"
#include "commonLibs/remote/peer/update.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QScopeGuard>
#include <QSettings>
#include <QSet>
#include <array>
#include <thread>

namespace hc::remote::peer
{
std::optional<Computer> loadComputer(const QString&, const QString&, QByteArray*);

namespace
{
using Call = std::shared_ptr<Work>;
struct Pending
{
    Call work_;
    int channel_;
    QList<Frame> reads_;
    quint64 next_ = 0, stream_ = 0, sequence_ = 0;
    qsizetype offset_ = 0;
    bool cancelled_ = false, ended_ = false;
};
struct Channel
{
    int index_ = -1;
    Decoder decoder_;
    QList<Frame> inbox_;
};
}

struct Link::State
{
    QString config_, id_;
    const HcPeerApi* api_ = nullptr;
    void* session_ = nullptr;
    SOCKET socket_ = INVALID_SOCKET; // borrowed until release()
    Handle readable_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    bool received_ = false;
    Offer offer_;
    std::array<Channel, 4> channels_;
    quint64 serial_ = 1;
    quint64 drain_ = 0, retry_ = 0, ping_ = 0;
    int failures_ = 0;
    qint64 generation_ = 0;
    quint64 previous_ = 0;
    QMap<quint64, Pending> active_;
    LinkHealth health_;
    // Who may use a shell. The other PC knows only this computer, not its clients.
    QHash<QString, std::stop_token> shells_;
    QElapsedTimer pinged_;
    QSet<Work*> updating_, late_;
    void Hold(const Call& W, quint64 Now)
    {
        if (!drain_ || W->cancel_.stop_requested()) return;
        const auto Id = W.get();
        if (!updating_.contains(Id)) {
            W->waiting_ = true;
            W->Event({{1, "peer.updating"}, {2, id_}});
            updating_.insert(Id);
            QMutexLocker Guard(&W->mutex_);
            if (!W->cancel_.stop_requested()) W->deadline_ = QDeadlineTimer(QDeadlineTimer::Forever);
        }
        if (!late_.contains(Id) && RetryDelay(Now - drain_) == 30000) {
            W->Event({{1, "peer.delayed"}, {2, id_}});
            late_.insert(Id);
            QMutexLocker Guard(&W->mutex_);
            if (!W->cancel_.stop_requested()) W->deadline_ = QDeadlineTimer(QDeadlineTimer::Forever);
        }
    }
    QMutex mutex_;
    QList<Call> queue_;
    Handle ready_{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    Handle cancel_{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    QString failure_;
    std::jthread thread_; // Last member: it stops before the ones it uses are gone.

    bool Send(int I, const Frame& F)
    {
        auto B = Pack(F);
        if (B.isEmpty()) return false;
        for (qsizetype Pos = 0; Pos < B.size();) {
            auto N = api_->send(session_, channels_[I].index_, B.constData() + Pos, int(B.size() - Pos));
            if (N <= 0) return false;
            Pos += N;
        }
        return true;
    }

    bool Read(int I, int Wait)
    {
        auto& C = channels_[I];
        char Buffer[65536];
        auto N = api_->receive(session_, C.index_, Buffer, sizeof Buffer, Wait);
        if (N > 0) received_ = true;
        return N >= 0 && (!N || C.decoder_.Feed({Buffer, N}, C.inbox_));
    }

    bool Open(int I)
    {
        auto& C = channels_[I];
        if (C.index_ >= 0) return true;
        const char* Names[]{Control, Data, Index, Terminal};
        C.index_ = api_->open(session_, Names[I]);
        if (C.index_ < 0 || !Send(I, {Kind::Hello, 0, 0, 0, Encode(offer_.Fields())})) return false;
        QDeadlineTimer End(5000);
        while (C.inbox_.isEmpty()) if (End.hasExpired() || !Read(I, 100)) return false;
        auto F = C.inbox_.takeFirst();
        auto Common = Offer::Parse(F.Fields());
        if (F.kind_ != Kind::Welcome || !Common || Common->role_ != "peer" || !Common->features_.contains("session")
            || (I && Common->Fields() != offer_.Fields())) return false;
        offer_ = *Common;
        generation_ = offer_.instance_.section('-', 0, 0).toLongLong();
        return generation_ > 0;
    }

    void Reset()
    {
        if (session_) {
            previous_ += api_->traffic(session_);
            api_->release(std::exchange(session_, nullptr));
        }
        socket_ = INVALID_SOCKET;
        channels_ = {};
        serial_ = 1;
        health_.trip_ = -1;
    }

    static std::stop_token gone()
    {
        std::stop_source Client;
        Client.request_stop();
        return Client.get_token();
    }

    // A close that was lost with the link is sent again after the reconnect.
    void keepClosing(const Work& W)
    {
        const auto& R = W.request_;
        const auto Id = R.args_.value(1).toString();
        if (R.op_ == "shell" && R.args_.value(2) == "close" && (!shells_.contains(Id) || shells_[Id] == W.client_))
            shells_[Id] = gone();
    }

    // Shells of clients that are gone, or all of them when the link itself ends.
    // The other PC would keep them for ten minutes otherwise.
    bool CloseShells(bool All)
    {
        // The other PC drops a connection with 64 open requests.
        constexpr int Limit = 62;
        for (auto I = shells_.begin(); I != shells_.end();) {
            if ((!All && !I->stop_requested()) || active_.size() >= Limit) { ++I; continue; }
            auto W = std::make_shared<Work>();
            W->number_ = 0;
            W->request_ = {"shell", {}, 0, 5000, {{1, I.key()}, {2, "close"}}};
            W->deadline_ = QDeadlineTimer(5000);
            W->wake_ = [] {};
            I = shells_.erase(I);
            if (!Submit(W)) return false;
        }
        return true;
    }

    bool Connect()
    {
        failure_.clear();
        QByteArray Key;
        auto Wipe = qScopeGuard([&] { Frame::Wipe(Key); });
        auto Pc = loadComputer(config_, id_, &Key);
        if (!Pc) { failure_ = "peer.unknown"; return false; }
        if (!(api_ = Engine())) { failure_ = "peer.version"; return false; }
        Socket S;
        HcSshCallbacks C{};
        C.context = this;
        C.cancelled = [](void* V) -> int {
            return WaitForSingleObject(static_cast<State*>(V)->cancel_.value_, 0) == WAIT_OBJECT_0;
        };
        C.wake = cancel_.value_;
        std::string Ip;
        if (!dial(S, Pc->host_.toStdString(), Pc->port_, Ip, &C)) return false;
        // A local-network denial arrives before SSH. This hint never grants
        // access and never causes us to trust or replace a host key.
        WSAPOLLFD Poll{S.fd_, POLLRDNORM, 0};
        QDeadlineTimer Deadline(8000);
        while (!Deadline.hasExpired() && !C.cancelled(this)) {
            int Ready = WSAPoll(&Poll, 1, 100);
            if (Ready < 0) return false;
            if (!Ready) continue;
            char Prefix[16]{};
            int N = recv(S.fd_, Prefix, sizeof Prefix, MSG_PEEK);
            if (N <= 0) return false;
            if (Prefix[0] == 'H') {
                if (N < 13 && !(Poll.revents & POLLHUP)) { Sleep(5); continue; }
                if (!memcmp(Prefix, "HC-LOCAL-ONLY", 13)) failure_ = "peer.refused";
                return false;
            }
            break;
        }
        if (Deadline.hasExpired() || C.cancelled(this)) return false;
        u_long Blocking = 0;
        if (ioctlsocket(S.fd_, FIONBIO, &Blocking)) return false;
        // Let libssh queue a full channel window without serializing each
        // 256 KiB application frame on a small Winsock send buffer.
        int SendBuffer = FileWindow / 2;
        setsockopt(S.fd_, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&SendBuffer), sizeof SendBuffer);
        socket_ = S.fd_;
        session_ = api_->connect(std::exchange(S.fd_, INVALID_SOCKET), Pc->pin_.constData(), Pc->user_.toHex().constData(),
            Key.constData(), nullptr, nullptr);
        QSettings Settings(config_ + "/peer.ini", QSettings::IniFormat);
        auto Port = Settings.value("enabled", false).toBool() && Settings.value("internet", false).toBool()
            ? Settings.value("port", 42022).toUInt() : 0;
        offer_ = {"1", "peer", "broker-p" + QString::number(Port <= 65535 ? Port : 0), Features(), {"session"}};
        offer_.frame_ = MaxBody - 512;
        if (!session_ || !Open(0)) {
            if (session_) failure_ = "peer.version";
            else switch (api_->connectError()) {
            case HcKeyChanged: failure_ = "peer.key-changed"; break;
            case HcRevoked: failure_ = "peer.revoked"; break;
            case HcVersion: failure_ = "peer.version"; break;
            }
            Reset();
            return false;
        }
        ping_ = GetTickCount64();
        health_.Set(LinkState::Ready);
        {
            QMutexLocker Lock(&mutex_);
            for (auto& W : queue_) {
                if (!updating_.contains(W.get())) continue;
                W->waiting_ = false;
                W->Event({{1, "peer.reconnected"}, {2, id_}});
            }
            updating_.clear();
            late_.clear();
            retry_ = drain_ = 0;
        }
        return true;
    }

    bool Submit(Call W)
    {
        auto R = W->request_;
        if (W->Cancelled()) { W->Fail("cancel", storage::ErrorCategory::Cancelled); return true; }
        W->Queued(false);
        if (R.op_ == "peer.status") {
            W->Reply({{1, generation_}, {2, QCborArray::fromStringList(offer_.features_)},
                {3, qint64(previous_ + api_->traffic(session_))}, {4, offer_.instance_}});
            return true;
        }
        if ((R.generation_ && R.generation_ != generation_) || !offer_.features_.contains(R.op_)) {
            W->Fail("permission.unsupported", storage::ErrorCategory::Unsupported);
            return true;
        }
        if (const auto Id = R.args_.value(1).toString(); R.op_.startsWith("shell") && !Id.isEmpty() && W->number_) {
            const auto Owner = shells_.constFind(Id);
            // A restarted broker does not know the shell yet. The other PC checks a resume itself.
            if (Owner == shells_.cend() ? R.op_ != "shell.resume" : *Owner != W->client_) {
                W->Fail("link.failed");
                return true;
            }
            if (R.args_.value(2) == "close") shells_.remove(Id);
        }
        int I = permits(Control, R.op_) ? 0 : permits(Data, R.op_) ? 1 : permits(Index, R.op_) ? 2 : 3;
        if (!Open(I)) {
            keepClosing(*W);
            W->Fail("peer.lost");
            return false;
        }
        R.generation_ = generation_;
        R.id_.clear();
        auto Number = serial_;
        serial_ += 2;
        active_.insert(Number, Pending{W, I});
        return Send(I, {Kind::Request, Number, 0, 0, Encode(R.Fields())});
    }

    bool Upload(quint64 Number, Pending& P, quint32 Limit)
    {
        auto& Payload = P.work_->payload_;
        while (Limit && P.offset_ < Payload.size()) {
            auto N = std::min<qsizetype>({MaxData, Limit, Payload.size() - P.offset_});
            // Send packs the frame synchronously while the request owns Payload.
            auto Part = QByteArray::fromRawData(Payload.constData() + P.offset_, N);
            if (!Send(P.channel_, {Kind::Data, Number, P.stream_, P.next_, Part})) return false;
            P.offset_ += N;
            P.next_ += N;
            Limit -= quint32(N);
        }
        return true;
    }

    bool Process(int I, Frame F)
    {
        if (!I && F.kind_ == Kind::Draining) {
            if (F.Fields().value(1).toByteArray().size() != 16) return false;
            if (!drain_) drain_ = GetTickCount64();
            return false;
        }
        if (!I && F.kind_ == Kind::Pong) {
            if (pinged_.isValid()) health_.trip_ = int(pinged_.elapsed());
            pinged_.invalidate();
            return true;
        }
        auto It = active_.find(F.request_);
        if (It == active_.end() || It->channel_ != I || F.body_.size() > offer_.frame_) return false;
        auto& P = *It;
        auto W = P.work_;
        const auto Number = F.request_;
        F.request_ = W->number_;
        auto& Args = W->request_.args_;
        if (F.Final()) {
            if (F.kind_ == Kind::Error && !Error::Parse(F.Fields())) return false;
            if (F.kind_ == Kind::Response) {
                if (P.stream_ && !P.ended_) return false;
                for (auto& Part : P.reads_) W->Progress(Part);
            }
            failures_ = 0;
            if (F.kind_ == Kind::Response && (W->request_.op_ == "shell.resume" || W->request_.op_ == "shell.build" ||
                (W->request_.op_ == "shell" && Args.value(2) == "open"))) {
                const bool Unwanted = W->cancel_.stop_requested();
                shells_.insert(F.Fields().value(1).toString(), Unwanted ? gone() : W->client_);
                if (Unwanted) {
                    W->Fail("cancel", storage::ErrorCategory::Cancelled);
                    active_.erase(It);
                    return true;
                }
            }
            W->Progress(F);
            active_.erase(It);
            return true;
        }
        if (F.kind_ == Kind::Event) {
            if (F.seq_ != ++P.sequence_) return false;
            bool Refresh = W->subscribed_ && F.Fields().value(1) == "fs.watch";
            if (F.Fields().value(1) == "fs.watch") W->subscribed_ = true;
            W->Event(F.Fields());
            if (Refresh) W->Event({{1, "fs.changed"}, {2, QCborArray{}}, {3, QCborArray{}}, {4, true}});
            return true;
        }
        if (I != 1) return false;
        bool Uploading = !W->payload_.isEmpty();
        if (F.kind_ == Kind::Open) {
            if (P.stream_ || !F.stream_ || F.seq_ != quint64(Args.value(Uploading ? 5 : 3).toInteger(-1))
                || F.Fields().value(5) != QCborValue(Uploading ? "receive" : "send")) return false;
            P.stream_ = F.stream_;
            P.next_ = F.seq_;
            if (Uploading) return Upload(Number, P, offer_.window_);
            P.reads_ << F;
            return true;
        }
        if (!P.stream_ || F.stream_ != P.stream_ || P.ended_) return false;
        W->TransferProgress();
        if (Uploading) {
            auto Count = F.Fields().value(1).toInteger();
            if (F.kind_ != Kind::Credit || Count <= 0 || Count > MaxData || F.seq_ > P.next_
                || F.seq_ != quint64(Args.value(5).toInteger()) + P.sequence_ + Count) return false;
            P.sequence_ += Count;
            if (P.sequence_ == W->payload_.size()) {
                P.ended_ = true;
                return Send(I, {Kind::End, Number, P.stream_, P.next_, Encode({})});
            }
            return Upload(Number, P, quint32(Count));
        }
        if (P.next_ != F.seq_) return false;
        P.reads_ << F;
        if (F.kind_ == Kind::End) {
            P.ended_ = true;
            return true;
        }
        if (F.kind_ != Kind::Data || (P.offset_ += F.body_.size()) > FileWindow || P.reads_.size() > 240) return false;
        P.next_ += F.body_.size();
        return Send(I, {Kind::Credit, Number, P.stream_, P.next_, Encode({{1, F.body_.size()}})});
    }

    bool Pump()
    {
        if (GetTickCount64() >= ping_) {
            pinged_.start();
            if (!Send(0, {Kind::Ping, 0, 0, 0, Encode({})})) return false;
            ping_ = GetTickCount64() + 30000;
        }
        for (auto I = active_.begin(); I != active_.end(); ++I) {
            if (!I->work_->Cancelled()) continue;
            if (I->cancelled_) {
                if (!I->work_->Remaining()) return false;
                continue;
            }
            I->cancelled_ = true;
            I->work_->TransferProgress();
            if (!Send(I->channel_, {Kind::Cancel, I.key(), 0, 0, Encode({})})) return false;
        }
        received_ = false;
        const auto Before = api_->traffic(session_);
        for (int I = 0; I < 4; ++I) {
            auto& C = channels_[I];
            if (C.index_ < 0) continue;
            if (!Read(I, 0)) return false;
            while (!C.inbox_.isEmpty()) {
                if (!Process(I, C.inbox_.takeFirst())) return false;
            }
        }
        // Reading one channel can take in data for another that was read before.
        if (!received_ && api_->traffic(session_) == Before) {
            // Never wait for a timer between pieces of a large frame. Restore
            // blocking mode before handing the socket back to libssh.
            HANDLE Events[]{ready_.value_, readable_.value_};
            ResetEvent(readable_.value_);
            if (!readable_ || WSAEventSelect(socket_, readable_.value_, FD_READ | FD_CLOSE)) return false;
            auto Wait = WaitForMultipleObjects(2, Events, FALSE, 100);
            u_long Blocking = 0;
            if (WSAEventSelect(socket_, nullptr, 0) || ioctlsocket(socket_, FIONBIO, &Blocking) || Wait == WAIT_FAILED)
                return false;
        }
        return true;
    }

    void Retry()
    {
        Reset();
        QMutexLocker Lock(&mutex_);
        for (const auto& P : std::as_const(active_)) {
            auto W = P.work_;
            keepClosing(*W);
            auto Op = W->request_.op_;
            if (!W->Cancelled() && (Op == "fs.watch" || Op == "fs.read" || (drain_ && Op == "job.follow" && W->Subscription()))) {
                W->Queued(true);
                queue_ << W;
            } else W->Fail(W->Cancelled() ? "cancel" : drain_ ? "peer.updating" : "peer.lost",
                W->Cancelled() ? storage::ErrorCategory::Cancelled : storage::ErrorCategory::Unavailable);
        }
        active_.clear();
        // Input that waited here belongs to the lost link. It is never sent to the resumed shell.
        queue_.removeIf([this](const Call& C) {
            if (C->request_.op_ != "shell" || C->request_.args_.value(2) == "open") return false;
            if (shells_.contains(C->request_.args_.value(1).toString())) keepClosing(*C);
            updating_.remove(C.get());
            late_.remove(C.get());
            C->Fail(drain_ ? "peer.updating" : "peer.lost");
            return true;
        });
        auto Now = GetTickCount64();
        if (!failure_.isEmpty()) {
            for (auto& W : queue_) W->Fail(failure_, failure_ == "peer.version" ?
                storage::ErrorCategory::Unsupported : storage::ErrorCategory::AccessDenied);
            queue_.clear();
            retry_ = drain_ = failures_ = 0;
            updating_.clear();
            late_.clear();
            health_.Set(LinkState::Failed);
            return;
        }
        if (drain_) {
            retry_ = Now + RetryDelay(Now - drain_);
            health_.Set(LinkState::Updating, 0, RetryDelay(Now - drain_));
            for (auto& W : queue_) Hold(W, Now);
        }
        else if (failures_ < 3) {
            const auto Delay = 1000 << failures_++;
            retry_ = Now + Delay;
            health_.Set(LinkState::Retrying, failures_, Delay);
        }
        else {
            health_.Set(LinkState::Failed, failures_);
            for (auto& W : queue_) W->Fail("peer.offline");
            queue_.clear();
            retry_ = failures_ = 0;
        }
    }

    void Run(std::stop_token Stop)
    {
        while (!Stop.stop_requested()) {
            Call W;
            {
                QMutexLocker Guard(&mutex_);
                queue_.removeIf([this](const Call& C) {
                    if (!C->Cancelled()) { Hold(C, GetTickCount64()); return false; }
                    updating_.remove(C.get());
                    late_.remove(C.get());
                    C->Fail("cancel", storage::ErrorCategory::Cancelled);
                    return true;
                });
                if (session_ && !queue_.isEmpty() && active_.size() < 60) {
                    int Subscriptions = 0;
                    for (const auto& P : std::as_const(active_)) if (P.work_->Subscription()) ++Subscriptions;
                    auto Next = std::find_if(queue_.begin(), queue_.end(), [&](const auto& C) {
                        // Keys must not wait for the files.
                        return C->Subscription() ? Subscriptions < 48 : C->request_.op_ == "shell" || active_.size() - Subscriptions < 8;
                    });
                    if (Next != queue_.end()) W = queue_.takeAt(Next - queue_.begin());
                }
                if (!session_ && queue_.isEmpty() && !retry_) {
                    Guard.unlock();
                    WaitForSingleObject(ready_.value_, INFINITE);
                    continue;
                }
            }
            if (!session_) {
                if (GetTickCount64() < retry_) WaitForSingleObject(ready_.value_, 100);
                else {
                    if (!retry_) health_.Set(LinkState::Connecting);
                    if (!Connect()) Retry();
                }
                continue;
            }
            if (W) {
                if (!Submit(W)) Retry();
                continue;
            }
            if (!CloseShells(false) || !Pump()) Retry();
        }
        if (session_ && !shells_.isEmpty() && CloseShells(true)) {
            auto Closing = [this] {
                return std::ranges::any_of(active_, [](const auto& P) { return !P.work_->number_; });
            };
            for (QDeadlineTimer End(1000); Closing() && !End.hasExpired() && Pump();) {}
        }
        Reset();
        auto End = [](const Call& W) {
            const bool Cancelled = W->cancel_.stop_requested();
            W->Fail(Cancelled ? "cancel" : "peer.lost", Cancelled ? storage::ErrorCategory::Cancelled : storage::ErrorCategory::Unavailable);
        };
        for (auto& P : active_) End(P.work_);
        for (auto& W : queue_) End(W);
    }
};

Link::Link(QString Config, QString Id) : state_(std::make_unique<State>())
{
    state_->config_ = Config;
    state_->id_ = Id;
    state_->thread_ = std::jthread([this](std::stop_token Stop) { state_->Run(Stop); });
}

Link::~Link()
{
    state_->thread_.request_stop();
    SetEvent(state_->cancel_.value_);
    SetEvent(state_->ready_.value_);
}

const LinkHealth& Link::Health() const { return state_->health_; }

void Link::Post(Call C)
{
    QMutexLocker Guard(&state_->mutex_);
    if (state_->queue_.size() >= 64) return C->Fail("limit");
    C->Queued(true);
    state_->queue_ << C;
    SetEvent(state_->ready_.value_);
}
}
