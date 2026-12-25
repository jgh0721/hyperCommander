#pragma once
#include "commonLibs/remote/client/client.hpp"
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QMutex>
#include <QWaitCondition>
#include <functional>
namespace hc::remote
{
    struct Work
    {
        ~Work() { Frame::Wipe(answer_); }
        quint64 number_;
        Request request_;
        std::stop_source cancel_;
        // Stops when the client that sent the request is gone. Its shells end with it.
        std::stop_token client_;
        QDeadlineTimer deadline_;
        mutable QMutex mutex_;
        QWaitCondition answered_;
        quint64 events_ = 0;
        bool waiting_ = false;
        bool subscribed_ = false;
        bool Subscription() const
        {
            return request_.op_ == "fs.watch" ||
                (request_.op_ == "job.follow" && request_.args_.value(2) == "wait") ||
                (request_.op_ == "shell" && request_.args_.value(2) == "read");
        }
        QElapsedTimer notified_;
        void TransferProgress()
        {
            if (!notified_.isValid() || notified_.elapsed() >= std::min(1000, std::max(1, request_.timeoutMs_ / 3)))
            {
                notified_.start();
                Event({{1, "fs.progress"}});
            }
            else
            {
                QMutexLocker Guard(&mutex_);
                deadline_ = QDeadlineTimer(request_.timeoutMs_);
            }
        }
        void Queued(bool Start)
        {
            if (!request_.op_.startsWith("fs."))
                return;
            waiting_ = Start;
            Event({{1, Start ? "fs.queued" : "fs.ready"}});
        }
        void Event(QCborMap Data) { Progress({Kind::Event, number_, 0, ++events_, Encode(Data)}); }
        void Waiting(bool Start)
        {
            if (waiting_ == Start)
                return;
            waiting_ = Start;
            Event({{1, Start ? "auth.waiting" : "auth.ready"}, {4, request_.id_}});
        }
        QList<Frame> replies_;
        std::function<void()> wake_;
        void Progress(Frame Value)
        {
            QMutexLocker Guard(&mutex_);
            deadline_ = subscribed_ && !cancel_.stop_requested() ? QDeadlineTimer(QDeadlineTimer::Forever)
                : QDeadlineTimer(waiting_ ? 3600000 : request_.timeoutMs_);
            replies_.append(std::move(Value));
            wake_();
        }
        QByteArray answer_, payload_;
        qint64 prompt_ = 0;
        int Remaining() const
        {
            QMutexLocker Lock(&mutex_);
            return int(deadline_.remainingTime());
        }
        bool Cancelled() const { return cancel_.stop_requested() || !Remaining(); }
        void Reply(const QCborMap &M) { Progress(Frame{Kind::Response, number_, 0, 0, Encode(M)}); }
        void Fail(QString Code, storage::ErrorCategory Category = storage::ErrorCategory::Unavailable)
        {
            if (!cancel_.stop_requested() && !Remaining())
            {
                Code = "link.timeout";
                Category = storage::ErrorCategory::Unavailable;
            }
            Progress(Frame{Kind::Error, number_, 0, 0, Encode(Error{Category, Code}.Fields())});
        }
    };
} // namespace hc::remote
