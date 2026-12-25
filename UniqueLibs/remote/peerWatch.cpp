#include "stdafx.h"
#include "peerWatch.hpp"

/// 고유 라이브러리
#include "panelSessions.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QFutureWatcher>

namespace hc::remote::panel
{
    PeerWatch::PeerWatch(QObject *Parent, std::function<void(bool)> Armed, std::function<void()> Changed)
        : QObject(Parent), armed_(std::move(Armed)), changed_(std::move(Changed))
    {
    }
    PeerWatch::~PeerWatch()
    {
        stop();
    }
    void PeerWatch::stop()
    {
        if (const auto Connection = client_.lock(); Connection && request_)
            Connection->Cancel(request_);
        request_ = 0;
        if (auto *Old = std::exchange(subscription_, nullptr))
        {
            Old->disconnect();
            Old->deleteLater();
        }
    }
    void PeerWatch::Follow(const std::optional<Location> &At)
    {
        const auto Uri = At && IsPeer(*At) && At->nesting_.empty() ? Path(*At) : QString();
        // 그 PC의 드라이브 목록은 감시할 폴더가 아니다.
        const auto Connection = Uri.section('/', 3).isEmpty() ? nullptr : Sessions::Shared().Connection();
        if (Connection && Uri == uri_ && (request_ || refused_) && client_.lock() == Connection)
            return;
        const bool Was = request_;
        stop();
        uri_ = Connection ? Uri : QString();
        client_ = Connection;
        refused_ = false;
        if (Was)
            armed_(false);
        if (!Connection)
            return;
        const auto Call = Connection->Submit({"fs.watch", Id(*At), 0, 15000, {{1, Uri}}});
        request_ = Call.id_;
        subscription_ = new QObject(this);
        auto *Reply = new QFutureWatcher<Frame>(subscription_);
        const auto Drain = [this, Call, Seen = std::make_shared<bool>(false)] {
            while (const auto F = Call.Take())
            {
                if (request_ != Call.id_ || F->kind_ != Kind::Event)
                    continue;
                const auto Event = F->Fields().value(1).toString();
                if (Event == "fs.watch")
                {
                    armed_(true);
                    // 연결이 다시 이어져 새로 구독했다. 그 사이의 변화는 알림으로 오지 않는다.
                    if (std::exchange(*Seen, true))
                        changed_();
                }
                else if (Event == "fs.changed")
                    changed_();
            }
        };
        connect(Reply, &QFutureWatcherBase::finished, this, [this, Reply, Number = Call.id_] {
            if (request_ != Number)
                return;
            request_ = 0;
            const auto Failure = Reply->future().resultCount() ? remote::Error::Parse(Reply->result().Fields()) : std::nullopt;
            // 연결이 끊겨 끝난 구독은 다음에 목록을 읽을 때 다시 건다. 알림을 못 하는 폴더에는 되풀이해 묻지 않는다.
            refused_ = Failure && (Failure->category_ != storage::ErrorCategory::Unavailable || Failure->code_ == "watch.unavailable");
            armed_(false);
        });
        Call.OnEvent(subscription_, Drain);
        Reply->setFuture(Call.result_);
        Drain();
    }
} // namespace hc::remote::panel
