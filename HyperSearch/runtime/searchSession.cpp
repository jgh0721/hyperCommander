#include "stdafx.h"
#include "searchSession.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

namespace hc::search
{
    namespace
    {
        // 먼저 온 PC의 결과를 바로 그리면 곧이어 온 PC의 행이 사이에 끼며 목록이 튄다. 이 시간만 기다린다.
        constexpr int HoldMs = 120;
        using Link = SearchSession::Pc::Link;
    }

    SearchSession::SearchSession(OpenIndex Local, PeerAccess Peers, QObject* Parent)
        : QObject(Parent), open_(std::move(Local)), peers_(std::move(Peers)), local_(new IndexSession(open_,this))
    {
        connect(local_,&IndexSession::changed,this,[this] { if (!combined_) emit changed(); });
        connect(&many_,&MultiIndexSession::changed,this,&SearchSession::refresh);
        hold_.setSingleShot(true);
        hold_.setInterval(HoldMs);
        connect(&hold_,&QTimer::timeout,this,&SearchSession::refresh);
        poll_.setInterval(peers_.checkMs_);
        connect(&poll_,&QTimer::timeout,this,&SearchSession::poll);
    }

    SearchSession::~SearchSession()
    {
        stop_.request_stop();
        many_.disconnect(this);
    }

    quint32 SearchSession::Number(const QString& Id)
    {
        const auto It = numbers_.constFind(Id);
        return It != numbers_.cend() ? *It : *numbers_.insert(Id,quint32(numbers_.size()));
    }

    SearchSession::Pc* SearchSession::find(const QString& Id)
    {
        for (auto& Item : pcs_) if (Item.id_ == Id) return &Item;
        return nullptr;
    }

    const SearchSession::Pc* SearchSession::Find(quint32 Number) const
    {
        for (const auto& Item : pcs_) if (Item.number_ == Number) return &Item;
        return nullptr;
    }

    OpenIndex SearchSession::Reader(quint32 Number) const
    {
        if (!Number) return open_;
        const auto Id = numbers_.key(Number);
        return peers_.open_ && !Id.isEmpty() ? peers_.open_(Id) : OpenIndex{};
    }

    void SearchSession::Search(SearchInput Input, int DelayMs)
    {
        stop_.request_stop();
        stop_ = {};
        hold_.stop();
        for (auto& Item : known_) Item.asked_ = Item.polling_ = Item.again_ = false;
        input_ = std::move(Input);
        if (scope_.LocalOnly()) {
            if (combined_) {
                combined_ = false;
                pcs_.clear();
                many_.Cancel();
                merged_.Cancel();
                ++layout_;
            }
            input_.scope_ = scope_.places_.first().folder_;
            local_->Search(input_,DelayMs);
            return;
        }
        if (!combined_) {
            combined_ = true;
            ++layout_;
            local_->Cancel();
        }
        blank_ = true;
        cleared_ = held_ = false;

        QHash<QString,QString> Names{{QString{},tr("내 PC")}};
        for (const auto& Item : peers_.Computers()) Names.insert(Item.id_,Item.name_);
        auto Places = scope_.places_;
        Places.removeIf([&](const ScopePlace& Place) { return !Names.contains(Place.pc_); });
        std::stable_sort(Places.begin(),Places.end(),[&](const ScopePlace& A, const ScopePlace& B) {
            if (A.pc_.isEmpty() != B.pc_.isEmpty()) return A.pc_.isEmpty();
            const int Order = Names[A.pc_].localeAwareCompare(Names[B.pc_]);
            return Order ? Order < 0 : A.pc_ < B.pc_;
        });
        pcs_.clear();
        QList<MultiIndexSession::Source> Sources;
        for (const auto& Place : std::as_const(Places)) {
            Pc Item{Place.pc_,Names[Place.pc_],Number(Place.pc_)};
            Item.volumes_ = known_.value(Place.pc_).volumes_;
            pcs_.append(Item);
            Sources.append({Place.pc_,Reader(Item.number_),Place.folder_,Item.number_});
        }
        many_.Search(input_,Sources,DelayMs);
        if (auto* Own = many_.Session({})) Own->SetVisible(visible_);
    }

    void SearchSession::Cancel()
    {
        stop_.request_stop();
        stop_ = {};
        hold_.stop();
        if (combined_) {
            combined_ = false;
            pcs_.clear();
            many_.Cancel();
            merged_.Cancel();
            ++layout_;
        }
        local_->Cancel();
    }

    void SearchSession::Next()
    {
        if (combined_) many_.Next();
        else local_->Next();
    }

    void SearchSession::Retry(bool Start)
    {
        if (combined_) many_.Retry({},Start);
        else local_->Retry(Start);
    }

    void SearchSession::Reconnect(const QString& Id)
    {
        auto* Item = find(Id);
        if (!combined_ || !Item) return;
        Item->fault_ = PeerFault::None;
        known_[Id].asked_ = false;
        retry(Id);
    }

    void SearchSession::retry(const QString& Id)
    {
        if (auto* Item = find(Id)) Item->link_ = Item->seen_ ? Link::Retrying : Link::Connecting;
        many_.Retry(Id);
    }

    bool SearchSession::CanFallback() const
    {
        const auto* Own = local();
        return Own && Own->CanFallback();
    }

    bool SearchSession::Everything() const
    {
        const auto* Own = local();
        return Own && Own->Everything();
    }

    void SearchSession::Fallback()
    {
        if (auto* Own = local()) Own->Fallback();
    }

    QJsonObject SearchSession::Stats() const
    {
        const auto* Own = local();
        return Own ? Own->Stats() : QJsonObject{};
    }

    std::optional<index::SearchCapabilities> SearchSession::Capabilities() const
    {
        const auto* Own = local();
        return Own ? Own->Capabilities() : std::nullopt;
    }

    bool SearchSession::TagsAvailable() const
    {
        if (!combined_) return local_->TagsAvailable();
        return pcs_.empty() || std::any_of(pcs_.cbegin(),pcs_.cend(),[this](const Pc& Item) {
            const auto* Session = many_.Session(Item.id_);
            return Session && Session->TagsAvailable();
        });
    }

    bool SearchSession::Snippets(quint32 Number) const
    {
        const auto* Session = combined_ ? many_.Session(numbers_.key(Number)) : local_;
        return !Session || !Session->Capabilities() || Session->Capabilities()->snippet_;
    }

    void SearchSession::SetVisible(bool Visible)
    {
        visible_ = Visible;
        if (auto* Own = local()) Own->SetVisible(Visible);
        if (Visible) poll_.start();
        else poll_.stop();
    }

    void SearchSession::CheckPublication()
    {
        if (auto* Own = local()) Own->CheckPublication();
    }

    void SearchSession::Project(const QList<index::SearchRow>& Rows, bool Reset, bool Active)
    {
        if (combined_) merged_.Project(Rows,Reset,Active);
        else local_->Project(Rows,Reset,Active);
    }

    void SearchSession::update(Pc& Item, IndexSession& Session)
    {
        const auto Status = Session.Status();
        const auto& Stats = Session.Stats();
        const bool Remote = !Item.id_.isEmpty();
        const bool Again = Item.Lost() && Item.seen_;
        if (Stats["volumes"].isArray()) {
            Item.volumes_ = Stats["volumes"].toArray();
            auto& Memory = known_[Item.id_];
            Memory.volumes_ = Item.volumes_;
            Memory.connected_ = true;
        }
        Item.attempt_ = Session.Attempt();
        Item.seconds_ = Session.Seconds();
        Item.complete_ = Session.Cache().Complete();
        switch (Status) {
        case State::Results:
            if (Item.elapsed_ < 0) Item.elapsed_ = Session.Milliseconds();
            // 다시 연결한 PC는 전에 보이던 만큼 받을 때까지 이어 받는다.
            if (Again && many_.Rows(Item.id_) > Session.Cache().ReceivedRows().size() && !Item.complete_) break;
            Item.link_ = Link::Ready;
            Item.fault_ = PeerFault::None;
            Item.detail_.clear();
            Item.seen_ = true;
            break;
        case State::Changed:
            Item.link_ = Link::Ready;
            Item.changed_ = true;
            break;
        case State::Retry:
            Item.link_ = Link::Retrying;
            if (Remote) {
                known_[Item.id_].connected_ = false;
                if (Item.fault_ == PeerFault::None) explain(Item.id_);
            }
            break;
        case State::Failed:
            if (Session.Fault() == IndexReply::Error::Rejected) {
                Item.detail_ = Session.Detail();
                const auto Content = Stats["content"].toObject()["state"].toString();
                const bool Service = Stats["mode"] == "service" || (Session.Capabilities() && Session.Capabilities()->service_);
                Item.fault_ = Service && (input_.query_.content_ || input_.query_.Media()) ? PeerFault::Service :
                    input_.query_.content_ && Content == "disabled" ? PeerFault::ContentOff : PeerFault::Query;
                Item.link_ = Link::Skipped;
                // 이어 받는 사이에 그 PC의 색인이 바뀌면 커서가 끊긴다. 한 번은 처음부터 다시 받는다.
                auto& Memory = known_[Item.id_];
                if (Session.Cache().Received() && !Memory.again_) {
                    Memory.again_ = true;
                    Item.link_ = Link::Ready;
                    QMetaObject::invokeMethod(this,[this,Id = Item.id_,Stop = stop_.get_token()] {
                        if (!Stop.stop_requested()) retry(Id);
                    },Qt::QueuedConnection);
                }
            } else if (Session.Cache().Received()) {
                Item.link_ = Link::Retrying;
                QMetaObject::invokeMethod(this,[this,Id = Item.id_,Stop = stop_.get_token()] {
                    if (!Stop.stop_requested()) retry(Id);
                },Qt::QueuedConnection);
            } else {
                Item.link_ = Link::Down;
                if (Remote) {
                    known_[Item.id_].connected_ = false;
                    if (Item.fault_ == PeerFault::None) explain(Item.id_);
                } else Item.fault_ = PeerFault::IndexOff;
            }
            break;
        default:
            break;
        }
    }

    void SearchSession::refresh()
    {
        if (!combined_) return;
        bool Waiting = false, Pending = false, Answered = false, Syntax = false, Active = false;
        for (auto& Item : pcs_) {
            auto* Session = many_.Session(Item.id_);
            if (!Session) continue;
            update(Item,*Session);
            const auto Status = Session->Status();
            Active |= Status != State::Idle || Item.link_ != Link::Connecting;
            Syntax |= Status == State::Syntax;
            Waiting |= Status == State::Waiting;
            Pending |= !Item.seen_ && (Item.link_ == Link::Connecting || Item.link_ == Link::Retrying)
                && (Status == State::Reading || Status == State::Retry);
            Answered |= Item.link_ == Link::Ready || many_.Rows(Item.id_) > 0;
        }
        if (Syntax) state_ = State::Syntax;
        else if (Waiting) state_ = State::Waiting;
        else if (!Active) state_ = State::Idle;
        else {
            if (Answered && Pending && blank_ && !held_) { held_ = true; hold_.start(); }
            const bool Show = Answered && !(Pending && blank_ && hold_.isActive());
            if (Show) {
                collect(Pending);
                blank_ = false;
                state_ = State::Results;
            } else {
                if (!cleared_) merged_.Merge({},true,0,true,false);
                state_ = Pending ? State::Reading : State::Failed;
            }
            cleared_ = true;
        }
        emit changed();
    }

    void SearchSession::collect(bool Waiting)
    {
        const auto From = many_.TakeChanged();
        const auto Ready = many_.Ready();
        auto Start = merged_.ReceivedRows().size();
        const bool Again = blank_ || From < Start || Ready < Start;
        if (Again) {
            if (!blank_) emit rearranging();
            Start = 0;
            ++layout_;
        }
        QList<index::SearchRow> Rows;
        Rows.reserve(Ready-Start);
        for (auto I = Start; I < Ready; ++I) Rows.append(many_.At(I));
        // 끊긴 PC의 행은 받은 데까지가 전부다. 남은 PC를 다 받았으면 목록도 끝난 것이다.
        bool Approximate = Waiting, Complete = !Waiting;
        for (const auto& Item : std::as_const(pcs_)) {
            const auto* Session = many_.Session(Item.id_);
            if (!Session || Item.link_ != Link::Ready || Item.changed_) continue;
            Approximate |= Session->Cache().Approximate();
            Complete &= Item.complete_;
        }
        merged_.Merge(Rows,Again,many_.Total(),Approximate,Complete);
    }

    void SearchSession::explain(const QString& Id)
    {
        auto& Memory = known_[Id];
        if (Memory.asked_ || !peers_.explain_) return;
        Memory.asked_ = true;
        auto* Watch = new QFutureWatcher<PeerFault>(this);
        const auto Stop = stop_.get_token();
        connect(Watch,&QFutureWatcherBase::finished,this,[this,Watch,Stop,Id] {
            Watch->deleteLater();
            if (Stop.stop_requested()) return;
            known_[Id].asked_ = false;
            auto* Item = find(Id);
            if (!Item || !(Item->Lost() || Item->link_ == Link::Connecting)) return;
            Item->fault_ = Watch->result();
            if (Settled(Item->fault_)) {
                Item->link_ = Link::Down;
                many_.SetConnected(Id,false);
            }
            refresh();
        });
        Watch->setFuture(QtConcurrent::run(peers_.explain_,Id,Stop));
    }

    void SearchSession::poll()
    {
        if (!combined_) return;
        for (const auto& Item : std::as_const(pcs_)) {
            const auto Id = Item.id_;
            auto& Memory = known_[Id];
            // 연결을 시도하는 중이면 그 결과를 기다린다.
            const bool Up = Item.link_ == Link::Ready;
            if (Id.isEmpty() || Memory.polling_ || Settled(Item.fault_) || !(Up || Item.link_ == Link::Down)) continue;
            const auto Open = Reader(Item.number_);
            if (!Open) continue;
            Memory.polling_ = true;
            auto* Watch = new QFutureWatcher<IndexReply>(this);
            const auto Stop = stop_.get_token();
            connect(Watch,&QFutureWatcherBase::finished,this,[this,Watch,Stop,Id] {
                Watch->deleteLater();
                if (Stop.stop_requested()) return;
                known_[Id].polling_ = false;
                auto* Now = find(Id);
                if (!Now || !visible_) return;
                const auto Reply = Watch->result();
                const bool Alive = Reply.error_ == IndexReply::Error::None && Reply.stats_["volumes"].isArray();
                if (Alive && Now->link_ == Link::Down) {
                    Now->fault_ = PeerFault::None;
                    retry(Id);
                } else if (Alive) {
                    const auto Volumes = Reply.stats_["volumes"].toArray();
                    if (Volumes == Now->volumes_) return;
                    Now->volumes_ = known_[Id].volumes_ = Volumes;
                    emit changed();
                } else if (Now->link_ == Link::Ready) {
                    known_[Id].connected_ = false;
                    retry(Id);
                }
            });
            // 상태 요청의 제한 시간은 짧다. 먼 PC가 한 번 늦은 것을 끊긴 것으로 보지 않는다.
            Watch->setFuture(QtConcurrent::run([Open,Stop] {
                IndexReply Reply;
                for (int I = 0; I < 2 && !Stop.stop_requested(); ++I) {
                    Reply = Open()(Operation::Stats,{},{},Stop);
                    if (Reply.error_ == IndexReply::Error::None) break;
                }
                return Reply;
            }));
        }
    }
}
