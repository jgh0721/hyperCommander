#include "stdafx.h"
#include "client.hpp"
#include "links.hpp"

/// 공통 라이브러리
#include "../ipc/pipe.hpp"
#include "../path/location.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QPromise>
#include <condition_variable>
#include <QSet>
#include <QThread>
#include <QThreadPool>
using namespace std::chrono_literals;
namespace hc::remote
{
    QCborMap Request::Fields() const
    {
        QCborMap M{{1, op_}, {2, id_}, {3, generation_}, {4, timeoutMs_}, {5, args_}};
        if (!operationId_.isEmpty())
            M.insert(6, operationId_);
        return M;
    }
    std::optional<Request> Request::Parse(const QCborMap &M)
    {
        auto Timeout = M.value(4).toInteger();
        if (Timeout < 1 || Timeout > 300000 || !M.value(2).isString() || !M.value(5).isMap())
            return {};
        Request R{M.value(1).toString(), M.value(2).toString(), M.value(3).toInteger(-1),
                  int(Timeout),          M.value(5).toMap(),    M.value(6).toString()};
        if (R.op_.isEmpty() || R.op_.size() > 64 || (!R.id_.isEmpty() && !ValidId(R.id_)) || R.generation_ < 0 ||
            (!R.operationId_.isEmpty() && !ValidId(R.operationId_)) || M != R.Fields())
            return {};
        return R;
    }
    bool Window::Receive(quint64 Position, quint32 Count)
    {
        if (!Count || Position != received_ || Count > MaxData || Count > UINT64_MAX - received_ ||
            received_ - consumed_ + Count > limit_)
            return false;
        received_ += Count;
        return true;
    }
    bool Window::Consume(quint64 Position, quint32 Count)
    {
        if (!Count || Position <= consumed_ || Position > received_ || Position - consumed_ != Count)
            return false;
        consumed_ = Position;
        return true;
    }
    struct Inbox : QObject
    {
        Q_OBJECT
      signals:
        void available();
      public:
        std::mutex mutex_;
        std::condition_variable changed_;
        bool done_ = false;
        QList<Frame> queue_;
        qint64 bytes_ = 0;
        bool append(Frame F)
        {
            std::lock_guard Lock(mutex_);
            if (queue_.size() >= 256 || bytes_ + F.body_.size() > TotalWindow) {
                if (F.kind_ != Kind::Event || F.Fields().value(1) != "fs.changed") return false;
                // Keep an idle consumer from closing the shared application pipe.
                queue_.clear();
                bytes_ = 0;
                F.body_ = Encode({{1, "fs.changed"}, {2, QCborArray{}}, {3, QCborArray{}}, {4, true}});
            }
            bytes_ += F.body_.size();
            const bool Wake = queue_.isEmpty();
            queue_ << std::move(F);
            changed_.notify_all();
            if (Wake)
                emit available();
            return true;
        }
    };
    namespace
    {
        bool handshake(Pipe &P, const Scope &S, std::stop_token Stop)
        {
            auto A = Capabilities(S.role_, {});
            if (!P.Send({Kind::Hello, 0, 0, 0, Encode(A.Fields())}, Stop))
                return false;
            Frame F{};
            if (!P.Receive(F, QDeadlineTimer(5000), Stop) || F.kind_ != Kind::Welcome)
                return false;
            auto B = Offer::Parse(F.Fields());
            return B && B->role_ == "broker" && B->instance_ == P.instance_ && Negotiate(A, *B).has_value();
        }
        Frame failure(quint64 Id, QString Code)
        {
            auto Category = Code == "cancel" ? storage::ErrorCategory::Cancelled : storage::ErrorCategory::Unavailable;
            return {Kind::Error, Id, 0, 0, Encode(Error{Category, Code}.Fields())};
        }
        struct PendingCall
        {
            QPromise<Frame> promise_;
            std::shared_ptr<Inbox> events_ = std::make_shared<Inbox>();
            QDeadlineTimer expires_;
            int timeoutMs_ = 30000;
            quint64 eventSeq_ = 0;
            bool cancelled_ = false, shutdown_ = false;
            void finish(Frame F)
            {
                promise_.addResult(std::move(F));
                promise_.finish();
                std::lock_guard Lock(events_->mutex_);
                events_->done_ = true;
                events_->changed_.notify_all();
            }
        };
    } // namespace
    struct Client::State
    {
        QString config_;
        std::mutex mutex_;
        Handle wake_{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
        QMap<quint64, QSet<quint64>> retired_;
        std::stop_source stop_;
        QMap<quint64, std::shared_ptr<PendingCall>> table_;
        QMap<QPair<quint64, quint64>, Window> streams_;
        QList<Frame> out_;
        quint64 next_ = 1, generation_ = 1;
        int crashes_ = 0;
        bool draining_ = false;
        qint64 outstanding_ = 0;
        static void wipeAnswers(QList<Frame> &Frames)
        {
            for (auto &F : Frames)
                if (F.kind_ == Kind::Answer)
                    Frame::Wipe(F.body_);
        }
        void reset()
        {
            std::lock_guard Lock(mutex_);
            ++generation_;
            if (!draining_)
                ++crashes_;
            draining_ = false;
            retired_.clear();
            auto Calls = std::exchange(table_, {});
            wipeAnswers(out_);
            out_.clear();
            streams_.clear();
            outstanding_ = 0;
            for (auto I = Calls.begin(); I != Calls.end(); ++I)
                I.value()->finish(failure(I.key(), "link.failed"));
        }
        bool dispatch(Frame F)
        {
            std::lock_guard Lock(mutex_);
            if (F.kind_ == Kind::Draining)
            {
                draining_ = true;
                if (table_.size() == 1 && table_.first()->shutdown_)
                {
                    table_.first()->finish({Kind::Response, table_.firstKey(), 0, 0, Encode({})});
                    table_.clear();
                }
                return false;
            }
            auto Call = table_.value(F.request_);
            if (!Call)
            {
                auto I = retired_.find(F.request_);
                if (I == retired_.end() || (F.stream_ && !I->contains(F.stream_)))
                    return false;
                if (F.Final())
                    retired_.erase(I);
                return true;
            }
            auto Key = qMakePair(F.request_, F.stream_);
            auto Stream = streams_.find(Key);
            if (F.Final())
            {
                if (F.kind_ == Kind::Error && !Error::Parse(F.Fields()))
                    return false;
                for (auto I = streams_.begin(); I != streams_.end(); ++I)
                    if (I.key().first == F.request_)
                        return false;
                crashes_ = 0;
                table_.remove(F.request_);
                Call->finish(std::move(F));
                return true;
            }
            if (F.kind_ == Kind::Event)
            {
                if (F.seq_ != ++Call->eventSeq_)
                    return false;
            }
            else if (F.kind_ == Kind::Open)
            {
                if (Stream != streams_.end() || streams_.size() >= 16)
                    return false;
                streams_.insert(Key, Window{F.seq_, F.seq_});
            }
            else if (F.kind_ == Kind::Data)
            {
                if (Stream == streams_.end() || outstanding_ + F.body_.size() > TotalWindow ||
                    !Stream->Receive(F.seq_, quint32(F.body_.size())))
                    return false;
                outstanding_ += F.body_.size();
            }
            else if (F.kind_ == Kind::End)
            {
                if (Stream == streams_.end() || Stream->received_ != F.seq_)
                    return false;
                outstanding_ -= Stream->received_ - Stream->consumed_;
                streams_.erase(Stream);
            }
            else if (F.kind_ != Kind::Prompt)
                return false;

            auto Event = F.kind_ == Kind::Event ? F.Fields().value(1).toString() : QString();
            if (!Call->cancelled_) {
                if (Event == "fs.watch" || Event == "fs.changed" || Event == "peer.updating" || Event == "peer.delayed")
                    Call->expires_ = QDeadlineTimer(QDeadlineTimer::Forever);
                else Call->expires_ = QDeadlineTimer((Event == "auth.waiting" || Event == "fs.queued") ? 3600000
                    : Event == "agent.sign" ? 60000 : F.kind_ == Kind::Prompt ? 120000 : Call->timeoutMs_);
            }
            return Call->events_->append(std::move(F));
        }
        void expire()
        {
            for (auto I = table_.begin(); I != table_.end();)
            {
                auto Call = I.value();
                if (!Call->expires_.hasExpired())
                {
                    ++I;
                    continue;
                }
                const auto Id = I.key();
                if (!Call->cancelled_)
                    out_.append(Frame{Kind::Cancel, Id, 0, 0, Encode({})});
                QSet<quint64> Streams;
                for (auto J = streams_.begin(); J != streams_.end();)
                {
                    if (J.key().first != Id)
                    {
                        ++J;
                        continue;
                    }
                    Streams.insert(J.key().second);
                    outstanding_ -= J->received_ - J->consumed_;
                    J = streams_.erase(J);
                }
                if (retired_.size() >= 256)
                    retired_.erase(retired_.begin());
                retired_.insert(Id, Streams);
                I = table_.erase(I);
                Call->finish(failure(Id, Call->cancelled_ ? "cancel" : "link.timeout"));
            }
        }
        void run()
        {
            auto Stop = stop_.get_token();
            std::unique_ptr<Pipe> P;
            while (!Stop.stop_requested())
            {
                QList<Frame> Sends;
                DWORD Timeout = INFINITE;
                {
                    std::lock_guard Lock(mutex_);
                    expire();
                    for (auto &Call : table_)
                        Timeout = std::min(Timeout, DWORD(Call->expires_.remainingTime()));
                    Sends.swap(out_);
                }
                if (Sends.isEmpty())
                {
                    if (!P)
                    {
                        WaitForSingleObject(wake_.value_, Timeout);
                        continue;
                    }
                    if (!P->Wait(wake_.value_, Timeout))
                    {
                        P.reset();
                        reset();
                        continue;
                    }
                }
                if (!P)
                {
                    auto S = Scope::Current(config_);
                    if (S)
                        P = Connect(*S, QDeadlineTimer(15000), Stop);
                    if (!P || !handshake(*P, *S, Stop))
                    {
                        wipeAnswers(Sends);
                        P.reset();
                        reset();
                        continue;
                    }
                }
                bool Ok = true;
                for (auto &F : Sends)
                {
                    if (Ok)
                        Ok = P->Send(F, Stop);
                    if (F.kind_ == Kind::Answer)
                        Frame::Wipe(F.body_);
                }
                for (int I = 0; Ok && I < 32 && P->Available(); ++I)
                {
                    Frame F{};
                    Ok = P->Receive(F, QDeadlineTimer(5000), Stop) && dispatch(std::move(F));
                }
                if (!Ok)
                {
                    P.reset();
                    reset();
                }
            }
            reset();
        }
    };
    bool StopBrokerForUpdate(const QString& Config)
    {
        const auto S = Scope::Current(Config);
        if (!S || S->role_ != "hc") return false;
        bool Absent = false;
        auto P = Connect(*S, QDeadlineTimer(5000), {}, &Absent);
        if (!P) return Absent;
        if (!handshake(*P, *S, {}) || !P->Send({Kind::Request, 1, 0, 0, Encode(Request{"shutdown"}.Fields())}))
            return false;
        // The pipe may close before Draining arrives. Only process exit releases the DLLs.
        Frame Reply{};
        P->Receive(Reply, QDeadlineTimer(1000));
        Handle Process = std::move(P->process_);
        P.reset();
        return WaitForSingleObject(Process.value_, 5000) == WAIT_OBJECT_0;
    }
    QStringList ConnectedComputers(const QString& Config)
    {
        const auto S = Scope::Current(Config);
        bool Absent = false;
        auto P = S ? Connect(*S, QDeadlineTimer(1000), {}, &Absent) : nullptr;
        Request Ask{"links"};
        Ask.args_ = {{1, true}};
        Frame Reply{};
        if (!P || !handshake(*P, *S, {}) || !P->Send({Kind::Request, 1, 0, 0, Encode(Ask.Fields())})
            || !P->Receive(Reply, QDeadlineTimer(1000)) || Reply.kind_ != Kind::Response)
            return {};
        QStringList Ids;
        for (const auto& Row : Reply.Fields().value(1).toArray())
            if (LinkState(Row.toArray().at(1).toInteger()) == LinkState::Ready) Ids << Row.toArray().at(0).toString();
        return Ids;
    }
    Client::Client(QString Config) : state_(std::make_shared<State>())
    {
        state_->config_ = std::move(Config);
        QThreadPool::globalInstance()->reserveThread();
        QThreadPool::globalInstance()->startOnReservedThread([S = state_] { S->run(); });
    }
    Client::~Client() { Stop(); }
    void Client::Stop()
    {
        state_->stop_.request_stop();
        SetEvent(state_->wake_.value_);
    }
    Ticket Client::Submit(Request R, QByteArray Payload)
    {
        auto &S = *state_;
        std::lock_guard Lock(S.mutex_);
        auto Id = S.next_;
        S.next_ += 2;
        auto Call = std::make_shared<PendingCall>();
        Call->shutdown_ = R.op_ == "shutdown";
        Call->promise_.start();
        Ticket T{Id, Call->promise_.future(), Call->events_};
        auto B = Encode(R.Fields());
        if (Payload.size() > FileWindow ||
            (!Payload.isEmpty() &&
             (R.op_ != "fs.write" || R.args_.value(6).toInteger() != Payload.size() || S.out_.size() > 112)) ||
            S.table_.size() >= 64 || S.draining_ || S.stop_.stop_requested() || S.crashes_ >= 3 || !Request::Parse(R.Fields()) || !Decode(B))
        {
            Call->finish(failure(Id, "limit"));
            return T;
        }
        Call->timeoutMs_ = R.timeoutMs_;
        Call->expires_ = QDeadlineTimer(R.timeoutMs_);
        S.table_.insert(Id, Call);
        S.out_.append(Frame{Kind::Request, Id, 0, 0, B});
        if (!Payload.isEmpty())
        {
            auto Offset = quint64(R.args_.value(5).toInteger());
            S.out_.append(Frame{Kind::Open, Id, 1, Offset, Encode({{1, "file"}, {2, Payload.size()}})});
            for (qsizetype I = 0; I < Payload.size(); I += MaxData)
                S.out_.append(Frame{Kind::Data, Id, 1, Offset + I,
                                    Payload.sliced(I, std::min<qsizetype>(MaxData, Payload.size() - I))});
            S.out_.append(Frame{Kind::End, Id, 1, Offset + Payload.size(), Encode({})});
        }
        SetEvent(S.wake_.value_);
        return T;
    }
    Frame Client::Wait(Ticket T, std::stop_token Stop)
    {
        std::stop_callback Callback(Stop, [&] { Cancel(T.id_); });
        return T.result_.result();
    }
    void Ticket::OnEvent(QObject *Receiver, std::function<void()> Drain) const
    {
        std::lock_guard Lock(events_->mutex_);
        QObject::connect(events_.get(), &Inbox::available, Receiver, Drain, Qt::QueuedConnection);
        if (!events_->queue_.isEmpty())
            QMetaObject::invokeMethod(Receiver, std::move(Drain), Qt::QueuedConnection);
    }
    bool Ticket::WaitEvent() const
    {
        std::unique_lock Lock(events_->mutex_);
        events_->changed_.wait(Lock, [&] { return events_->done_ || !events_->queue_.isEmpty(); });
        return !events_->queue_.isEmpty();
    }
    std::optional<Frame> Ticket::Take() const
    {
        std::lock_guard Lock(events_->mutex_);
        if (events_->queue_.isEmpty())
            return {};
        auto F = events_->queue_.takeFirst();
        events_->bytes_ -= F.body_.size();
        return F;
    }
    void Client::Cancel(quint64 Id)
    {
        Send({Kind::Cancel, Id, 0, 0, Encode({})});
    }
    bool Client::Send(Frame F)
    {
        auto &S = *state_;
        std::lock_guard Lock(S.mutex_);
        auto C = S.table_.value(F.request_);
        if (!C || C->cancelled_ || S.out_.size() >= 256)
            return false;
        if (F.kind_ == Kind::Cancel)
        {
            C->cancelled_ = true;
            C->expires_ = QDeadlineTimer(5000);
        }
        else if (F.kind_ == Kind::Credit)
        {
            auto I = S.streams_.find({F.request_, F.stream_});
            auto N = F.Fields().value(1).toInteger();
            if (I == S.streams_.end() || N < 1 || N > TotalWindow || !I->Consume(F.seq_, quint32(N)))
                return false;
            S.outstanding_ -= N;
        }
        else if (F.kind_ != Kind::Answer)
            return false;
        if (F.kind_ != Kind::Cancel)
            C->expires_ = QDeadlineTimer(C->timeoutMs_);
        S.out_.append(std::move(F));
        SetEvent(S.wake_.value_);
        return true;
    }
    void Client::Retry()
    {
        std::lock_guard Lock(state_->mutex_);
        state_->crashes_ = 0;
    }
    int Client::Pending() const
    {
        std::lock_guard Lock(state_->mutex_);
        return int(state_->table_.size());
    }
    quint64 Client::Generation() const
    {
        std::lock_guard Lock(state_->mutex_);
        return state_->generation_;
    }
} // namespace hc::remote

#include "client.moc"
