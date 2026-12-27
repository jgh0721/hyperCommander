#pragma once

/// 고유 라이브러리
#include "panelLocation.hpp"
#include "profiles/profiles.hpp"
#include "storageRoute.hpp"
#include "ui/questions.hpp"
#include "UniqueLibs/qtArchivePassword.hpp"
/// 공통 라이브러리
#include "commonLibs/remote/client/links.hpp"
/// 외부 라이브러리
#include <fmwidgets/StatusDot.h>
#include <fmstyle/Glyphs.h>
/// 플랫폼/프레임워크 헤더파일
#include <QApplication>
#include <QCborArray>
#include <QFutureWatcher>
#include <QMenu>
#include <QPointer>
#include <QTime>
#include <QTimer>

namespace hc::remote::panel
{
    enum class State { Offline, Connecting, Ready, Waiting, Retrying, Updating, Failed };

    // All panels in this application share a transport. No connection is opened by a menu.
    struct Sessions
    {
        struct Waiting
        {
            QPointer<QObject> owner_;
            std::function<void(const Frame &)> done_;
            std::function<void()> password_;
        };
        struct Link
        {
            State state_ = State::Offline;
            QList<Waiting> waiting_;
            quint64 request_ = 0;
            // 다시 연결하는 중일 때의 시도 번호와 다음 시도까지 남은 시간(ms). 중개자가 알려 준다.
            int attempt_ = 0;
            qint64 delay_ = 0;
            bool late_ = false;
            int trip_ = -1; // 최근 왕복 시간(ms). 아직 모르면 -1.
            QTime stopped_;
            QString code_;
            // 다른 PC가 이 PC에 허용한 기능. 읽기만 허용하면 fs.write 가 없다. 아직 모르면 비어 있다.
            bool peer_ = false;
            QStringList features_;
        };
        QMap<QString, Link> links_;
        // 연결을 기다리는 파일 작업 수. 파일 작업 관리자가 갱신한다.
        QMap<QString, int> jobs_;
        QList<std::pair<QPointer<QObject>, std::function<void(const QString &)>>> observers_;
        QPointer<QTimer> poll_;
        bool polling_ = false;
        QElapsedTimer updating_;
        std::shared_ptr<Client> client_;
        QStringList recent_;

        static Sessions &Shared()
        {
            static Sessions Value;
            return Value;
        }

        const std::shared_ptr<Client> &Connection() const { return client_; }
        // 아직 아무 곳에도 연결하지 않았을 때 PC를 추가하려면 중개자가 먼저 필요하다. 접속은 하지 않는다.
        const std::shared_ptr<Client> &Ensure(const QString &Config)
        {
            if (!client_)
            {
                client_ = std::make_shared<Client>(Config);
                QObject::connect(qApp, &QCoreApplication::aboutToQuit, qApp, [this] {
                    links_.clear();
                    if (client_)
                        client_->Stop();
                    client_.reset();
                }, Qt::SingleShotConnection);
            }
            return client_;
        }

        // 권한을 아직 모르면 막지 않는다. 실제 판정은 항상 그 PC가 한다.
        bool ReadOnly(const QString &Id) const
        {
            const auto L = links_.value(Id);
            return L.peer_ && !L.features_.isEmpty() && !L.features_.contains("fs.write");
        }
        void Permit(const QString &Key, const Frame &F)
        {
            if (F.kind_ != Kind::Response || !links_.contains(Key))
                return;
            QStringList Now;
            for (const auto &One : F.Fields().value(2).toArray())
                Now << One.toString();
            if (std::exchange(links_[Key].features_, Now) != Now)
                Publish(Key);
        }
        // 그 PC에서 허용 범위를 바꾸면 연결을 끊는다. 다시 이어질 때마다 새로 읽는다.
        void Learn(const QString &Key)
        {
            auto *Reply = new QFutureWatcher<Frame>(qApp);
            QObject::connect(Reply, &QFutureWatcherBase::finished, Reply, [this, Key, Reply] {
                Reply->deleteLater();
                if (Reply->future().resultCount() == 1)
                    Permit(Key, Reply->result());
            });
            Reply->setFuture(client_->Submit({"peer.status", Key, 0, 10000}).result_);
        }

        State Status(const QString &Id) const
        {
            return links_.value(Id).state_;
        }

        // 상태가 바뀐 연결의 id를 알린다. 받는 쪽은 links_ 를 다시 읽는다.
        void Observe(QObject *Owner, std::function<void(const QString &)> Changed)
        {
            observers_.append({Owner, std::move(Changed)});
        }
        void Publish(const QString &Key)
        {
            observers_.removeIf([](const auto &One) { return !One.first; });
            for (const auto &[Owner, Changed] : QList(observers_))
                if (Owner)
                    Changed(Key);
        }
        void Set(const QString &Key, State Value, int Attempt = 0, qint64 Delay = 0)
        {
            auto &L = links_[Key];
            const bool Late = Value == State::Updating && updating_.isValid() && updating_.elapsed() >= 600000;
            if (Value == State::Updating && L.state_ != Value)
                updating_.start();
            const bool Same = L.state_ == Value && L.attempt_ == Attempt && L.late_ == Late
                && (L.delay_ + 999) / 1000 == (Delay + 999) / 1000;
            if (Value == State::Failed && L.state_ != Value)
                L.stopped_ = QTime::currentTime();
            const bool Back = Value == State::Ready && (L.state_ == State::Retrying || L.state_ == State::Updating);
            L.state_ = Value;
            L.delay_ = Delay;
            L.late_ = Late;
            // 멈춘 뒤에도 몇 번 시도했는지 보이도록 마지막 번호를 남긴다.
            if (Attempt || Value == State::Ready || Value == State::Connecting)
                L.attempt_ = Attempt;
            if (Value == State::Ready)
                L.code_.clear();
            if (Back && L.peer_ && client_)
                Learn(Key);
            if (!Same)
                Publish(Key);
            Watch();
        }
        void SetJobs(const QMap<QString, int> &Counts)
        {
            if (jobs_ == Counts)
                return;
            const auto Old = std::exchange(jobs_, Counts);
            QSet<QString> Changed;
            for (const auto &Map : {Old, Counts})
                for (auto I = Map.cbegin(); I != Map.cend(); ++I)
                    if (Old.value(I.key()) != Counts.value(I.key()))
                        Changed.insert(I.key());
            for (const auto &Key : Changed)
                Publish(Key);
        }

        // 열린 연결의 상태만 중개자에게 묻는다. 서버와는 통신하지 않는다.
        void Watch()
        {
            int Wait = 0;
            for (const auto &L : links_)
                if (L.state_ == State::Ready)
                    Wait = Wait ? Wait : 3000;
                else if (L.state_ != State::Offline)
                    Wait = 1000;
            if (!Wait || !client_)
            {
                if (poll_)
                    poll_->stop();
                return;
            }
            if (!poll_)
            {
                poll_ = new QTimer(qApp);
                QObject::connect(poll_, &QTimer::timeout, poll_, [this] { Poll(); });
            }
            if (!poll_->isActive() || poll_->interval() != Wait)
                poll_->start(Wait);
        }
        void Poll()
        {
            if (polling_ || !client_)
                return;
            polling_ = true;
            auto *Reply = new QFutureWatcher<Frame>(qApp);
            QObject::connect(Reply, &QFutureWatcherBase::finished, Reply, [this, Reply] {
                polling_ = false;
                Reply->deleteLater();
                if (Reply->future().resultCount() != 1)
                    return;
                const auto F = Reply->result();
                if (F.kind_ != Kind::Response)
                    return;
                QSet<QString> Seen;
                for (const auto &Value : F.Fields().value(1).toArray())
                {
                    const auto Row = Value.toArray();
                    const auto Key = Row.at(0).toString();
                    Seen.insert(Key);
                    const auto L = links_.value(Key);
                    if (!links_.contains(Key) || L.state_ == State::Offline)
                        continue;
                    const auto Now = LinkState(Row.at(1).toInteger());
                    const int Attempt = int(Row.at(2).toInteger());
                    const auto Delay = Row.at(3).toInteger();
                    if (const int Trip = int(Row.at(4).toInteger(-1)); std::exchange(links_[Key].trip_, Trip) != Trip)
                        Publish(Key);
                    // 사용자가 응답하는 중이거나 요청의 결과를 기다리는 중이면 그 결과가 상태를 정한다.
                    if (L.request_ && (L.state_ == State::Waiting || Now == LinkState::Ready || Now == LinkState::Failed
                        || Now == LinkState::Locked || Now == LinkState::Closed))
                        continue;
                    switch (Now)
                    {
                    case LinkState::Closed: break;
                    case LinkState::Connecting: Set(Key, State::Connecting); break;
                    case LinkState::Ready: Set(Key, State::Ready); break;
                    case LinkState::Retrying: Set(Key, State::Retrying, Attempt, Delay); break;
                    case LinkState::Locked: Set(Key, State::Waiting); break;
                    case LinkState::Updating: Set(Key, State::Updating, 0, Delay); break;
                    case LinkState::Failed:
                        if (L.state_ != State::Waiting)
                            Set(Key, State::Failed, Attempt);
                        break;
                    }
                }
                // 중개자가 더는 갖고 있지 않은 연결은 스스로 돌아오지 않는다.
                for (const auto &Key : links_.keys())
                    if (const auto L = links_.value(Key); !Seen.contains(Key) && !L.request_
                        && (L.state_ == State::Retrying || L.state_ == State::Connecting || L.state_ == State::Updating))
                        Set(Key, State::Failed);
            });
            Reply->setFuture(client_->Submit({"links", {}, 0, 5000}).result_);
        }
        // 요청 하나가 연결 문제로 실패했다. 중개자가 다시 연결하는지 바로 확인한다.
        void Lost(const QString &Key)
        {
            if (!client_)
                return;
            const auto Now = links_.value(Key).state_;
            if (Now == State::Ready || Now == State::Offline)
                Set(Key, State::Retrying, 1);
            Poll();
        }
        // 다시 연결을 멈춘다. 받아 둔 목록은 남고 사용자가 다시 연결할 수 있다.
        void Stop(const QString &Key)
        {
            const auto Old = links_.value(Key);
            links_[Key].request_ = 0;
            links_[Key].waiting_.clear();
            if (client_)
            {
                if (Old.request_)
                    client_->Cancel(Old.request_);
                client_->Submit({"close", Key});
            }
            Set(Key, State::Failed);
        }

        void Open(QWidget *Parent, QObject *Owner, const QString &Config, const QJsonObject &Profiles,
                  const Location &At, std::function<void(const Frame &)> Done, std::function<void()> Password = [] {})
        {
            const auto Key = Id(At);
            auto &Active = links_[Key];
            Active.waiting_.append(Waiting{Owner, std::move(Done), std::move(Password)});
            if (Active.request_)
            {
                if (Active.state_ == State::Waiting)
                    Active.waiting_.last().password_();
                return;
            }
            Ensure(Config);
            const bool Peer = At.root_.starts_with("hc://");
            Active.peer_ = Peer;
            if (Active.state_ == State::Failed)
                client_->Retry();
            const auto Call = client_->Submit({Peer ? "peer.status" : "open", Key});
            Active.request_ = Call.id_;
            Active.code_.clear();
            Set(Key, State::Connecting);
            ui::Watch(Parent->window(), client_, Call, Profiles, [this, Key, Number = Call.id_](const Frame &F) {
                auto &Current = links_[Key];
                if (Current.request_ != Number)
                    return;
                Current.request_ = 0;
                const auto WaitingTabs = std::exchange(Current.waiting_, {});
                const auto Code = F.Fields().value(2).toString();
                if (F.kind_ == Kind::Response)
                {
                    recent_.removeAll(Key);
                    recent_.prepend(Key);
                }
                else
                    Current.code_ = Code;
                // 비밀번호 창을 닫았으면 비밀번호가 필요한 상태 그대로다.
                const auto Next = F.kind_ == Kind::Response ? State::Ready
                    : Code != "cancel" ? State::Failed : Current.state_ == State::Waiting ? State::Waiting : State::Offline;
                if (Current.peer_)
                    Permit(Key, F);
                for (const auto &Tab : WaitingTabs)
                    if (Tab.owner_)
                        Tab.done_(F);
                Set(Key, Next, Next == State::Failed ? links_.value(Key).attempt_ : 0);
            }, [this, Key, Number = Call.id_](const Frame &F) {
                auto &Current = links_[Key];
                if (Current.request_ != Number)
                    return;
                const auto Code = F.Fields().value(1).toString();
                const auto Type = F.Fields().value(2).toString();
                if (F.kind_ == Kind::Prompt && (Type == "auth.required" || Type == "auth.rejected"))
                {
                    const auto Tabs = Current.waiting_;
                    for (const auto &Tab : Tabs)
                        if (Tab.owner_)
                            Tab.password_();
                    Set(Key, State::Waiting);
                }
                else if (Code == "auth.ready")
                    Set(Key, State::Connecting);
            });
        }

        void Close(const QString &Key)
        {
            const auto Old = links_.take(Key);
            if (!client_)
                return;
            if (Old.request_)
                client_->Cancel(Old.request_);
            client_->Submit({"close", Key});
            Publish(Key);
        }

        std::optional<Endpoint> Server(const Location &At, const QJsonObject &Profiles) const
        {
            const auto Key = Id(At);
            const auto Item = Profile(Profiles, Key);
            const bool Peer = At.root_.starts_with("hc://");
            if (!client_ || (!Peer && Item.isEmpty()))
                return std::nullopt;
            Endpoint Result{client_, Key, 0, Charset(Item)};
            Result.peer_ = Peer;
            if (Peer)
                Result.password_ = plugins::PromptArchivePassword;
            return Result;
        }

        storage::Result<StorageRoute> Route(const Location &At, const QJsonObject &Profiles)
        {
            Bindings B;
            B.endpoint_ = [&](const QString &) { return Server(At, Profiles); };
            return ResolveStorage(At, Intent::Read, {}, B);
        }
    };

    inline QIcon StatusIcon(QWidget *Owner, State Current)
    {
        using fm::style::Token;
        const auto Tone = Current == State::Ready ? Token::Ok : Current == State::Offline ? Token::Fg3
                        : Current == State::Failed ? Token::Danger : Token::Warn;
        return QIcon(fm::ui::statusDot(Owner, Tone, Current == State::Offline, 16));
    }

    // Render the right column from cached profile data only.
    inline QAction *ConnectionAction(QMenu *Menu, const QJsonObject &Item, std::function<void(QString)> Navigate)
    {
        const auto Key = Item["id"].toString();
        const auto Status = Sessions::Shared().Status(Key);
        auto Address = Item["user"].toString() + "@" + Item["host"].toString();
        if (Item["port"].toInt() != 22)
            Address += ":" + QString::number(Item["port"].toInt());
        if (Status == State::Waiting)
            Address = QObject::tr("비밀번호 입력 필요");
        const auto Ink = fm::style::themeColorsFor(Menu)[fm::style::Token::Fg];
        auto *Choice = Menu->addAction(fm::style::glyphIcon(fm::style::Glyph::Server, Ink, 16),
            (Item["name"].toString() + '\t' + Address).replace('&', "&&"));
        Choice->setProperty("fm.afterLabelIcon", StatusIcon(Menu, Status));
        Choice->setObjectName("hc.location.connection");
        QObject::connect(Choice, &QAction::triggered, Menu, [Item, Key, Navigate] {
            Navigate("sftp://" + Key + Item["start"].toString("/"));
        });
        return Choice;
    }

    inline void AddConnection(QMenu *Menu, QWidget *Window)
    {
        const auto Ink = fm::style::themeColorsFor(Menu)[fm::style::Token::Fg];
        auto *New = Menu->addAction(fm::style::glyphIcon(fm::style::Glyph::PlusSmall, Ink, 12),
                                    QObject::tr("새 연결…") + "\tCtrl+Alt+N");
        New->setObjectName("hc.location.add");
        QObject::connect(New, &QAction::triggered, Window, [Window] {
            if (auto *Action = Window->findChild<QAction *>("hc.action.hc.connection.add"))
                Action->trigger();
        });
    }
} // namespace hc::remote::panel
