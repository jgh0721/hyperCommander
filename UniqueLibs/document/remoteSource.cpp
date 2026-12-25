#include "stdafx.h"
#include "remoteSource.hpp"

/// 모듈
#include "remotePath.hpp"
#include "archiveDraftDirectory.hpp"

/// 고유 라이브러리
#include "UniqueLibs/errorPresentation.hpp"

/// 공통 라이브러리
#include "commonLibs/document/documentSaveCoordinator.hpp"
#include "commonLibs/operations/jobScheduler.hpp"
#include "commonLibs/remote/client/find.hpp"
#include "commonLibs/remote/client/links.hpp"
#include "commonLibs/remote/peer/jobs/jobs.hpp"
#include "commonLibs/remote/storage/write.hpp"
#include "pluginHost/imageArchiveTransport.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>

namespace hc::document
{
    using namespace explorer;
    namespace
    {
        using storage::ErrorCategory;
        constexpr int WatchTimeout = 30000;

        QString codeOf(const storage::Error &Failure) { return QString::fromStdString(Failure.code_); }
        QString codeOf(const remote::Frame &F)
        {
            if (F.kind_ == remote::Kind::Response) return {};
            const auto Failure = remote::Error::Parse(F.Fields());
            if (!Failure) return QStringLiteral("protocol.version");
            return Failure->native_ ? "win32:" + QString::number(Failure->native_) : Failure->code_;
        }

        // 느린 드라이브가 다른 작업의 자리를 빼앗지 않도록 문서 작업과 다른 묶음에서 읽는다.
        QThreadPool *pool()
        {
            static QPointer<QThreadPool> Pool;
            if (!Pool) {
                Pool = new QThreadPool(QCoreApplication::instance());
                Pool->setMaxThreadCount(16);
            }
            return Pool;
        }

        // 결과는 Owner 의 스레드에서 받는다. Owner 가 사라지거나 멈추면 더 부르지 않는다.
        template <class Value>
        void start(QObject *Owner, std::stop_token Stop, std::function<void(Value)> Receive, std::function<void(const std::function<void(Value)> &)> Work)
        {
            using Box = std::shared_ptr<Value>;
            auto *Watcher = new QFutureWatcher<Box>(Owner);
            QObject::connect(Watcher, &QFutureWatcherBase::resultReadyAt, Owner, [Watcher, Stop, Receive = std::move(Receive)](int At) {
                const auto Result = Watcher->resultAt(At);
                if (!Stop.stop_requested()) Receive(std::move(*Result));
            });
            QObject::connect(Watcher, &QFutureWatcherBase::finished, Watcher, &QObject::deleteLater);
            Watcher->setFuture(QtConcurrent::run(pool(), [Work = std::move(Work)](QPromise<Box> &Out) {
                Work([&Out](Value Result) { Out.addResult(std::make_shared<Value>(std::move(Result))); });
            }));
        }

        RemoteItem itemOf(const storage::EntrySnapshot &Entry, bool Place, const QCollator &Order)
        {
            const auto Hint = [&](const char *Key) {
                const auto Found = Entry.hints_.find(Key);
                return Found == Entry.hints_.end() ? QString() : QString::fromStdString(Found->second);
            };
            RemoteItem Item;
            Item.uri_ = remote::Uri(Entry.locator_);
            // 허용한 드라이브는 이름만('D:'), 허용한 폴더는 전체 경로로 보인다.
            Item.name_ = Place && !Hint("peerLocation").isEmpty() ? QDir::toNativeSeparators(Hint("peerLocation")) : QString::fromStdString(Entry.name_);
            if (Item.name_.endsWith('\\')) Item.name_.chop(1);
            Item.link_ = Entry.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT;
            Item.folder_ = Item.link_ ? Hint("linkDirectory") == "1" : Entry.directory_;
            Item.attributes_ = Entry.attributes_;
            Item.size_ = qint64(Entry.size_);
            Item.modifiedMs_ = Entry.modifiedUtcMs_;
            Item.expected_ = QByteArray::fromHex(Hint("peerExpected").toLatin1());
            Item.order_ = Order.sortKey(Item.name_);
            return Item;
        }

        QCollator order()
        {
            QCollator Order;
            Order.setNumericMode(true);
            Order.setCaseSensitivity(Qt::CaseInsensitive);
            return Order;
        }

        // 첫 묶음은 바로, 그 뒤에는 모아서 보낸다. 큰 폴더에서 화면이 묶음마다 다시 정렬하지 않게 한다.
        void deliver(std::stop_token Stop, const std::function<void(RemotePage)> &Send, const std::function<QString(RemotePage &)> &Next)
        {
            RemotePage Page;
            QElapsedTimer Beat;
            for (bool First = true; !Stop.stop_requested();) {
                Page.error_ = Next(Page);
                if (!Page.error_.isEmpty()) { Page.end_ = true; Page.items_.clear(); }
                if (!Page.end_ && !First && Beat.elapsed() < 150) continue;
                First = false;
                Beat.restart();
                const bool End = Page.end_;
                Send(std::exchange(Page, {}));
                if (End) return;
            }
        }

        RemoteLink linkOf(qint64 State)
        {
            switch (remote::LinkState(State)) {
            case remote::LinkState::Closed: return RemoteLink::Idle;
            case remote::LinkState::Connecting: return RemoteLink::Connecting;
            case remote::LinkState::Ready: return RemoteLink::Ready;
            case remote::LinkState::Failed: return RemoteLink::Failed;
            default: return RemoteLink::Retrying;
            }
        }

        // HC 가 준 항목 번호. 이 프로세스는 경로가 아니라 번호로만 부탁한다.
        struct HostNodes
        {
            std::mutex mutex_;
            QHash<QString, qint64> ids_;
            qint64 Find(const QString &Uri) { std::lock_guard Guard(mutex_); return ids_.value(Uri); }
            void Keep(const QString &Uri, qint64 Id) { std::lock_guard Guard(mutex_); ids_.insert(Uri, Id); }
        };
        HostNodes &hostNodes() { static HostNodes Nodes; return Nodes; }

        storage::Result<QCborMap> hostPage(const QJsonObject &Pipe, qint64 Node, const QString &Cursor, const storage::OperationContext &C)
        {
            auto Reply = plugins::CallImageArchive(Pipe, {{"op", "tree.list"}, {"node", Node}, {"cursor", Cursor}}, C);
            if (!Reply.HasValue()) return Reply.Failure();
            auto Page = remote::Decode(Reply.Value().bytes_);
            if (!Page) return storage::Error{ErrorCategory::Unavailable, "protocol.version"};
            for (const auto &Value : Page->value(1).toArray()) hostNodes().Keep(Value.toMap().value(1).toString(), Value.toMap().value(7).toInteger());
            return *Page;
        }

        // 트리에서 온 위치는 번호를 안다. 최근 문서처럼 처음 보는 위치는 위에서부터 찾아 내려간다.
        storage::Result<qint64> hostNode(const QJsonObject &Pipe, const QString &Uri, const storage::OperationContext &C)
        {
            if (const auto Id = hostNodes().Find(Uri)) return Id;
            const auto At = remote::Parse(Uri);
            const auto Up = At ? remote::Parent(*At) : std::nullopt;
            if (!Up) {
                auto Reply = plugins::CallImageArchive(Pipe, {{"op", "tree.places"}}, C);
                if (!Reply.HasValue()) return Reply.Failure();
                const auto Places = Reply.Value().json_["places"].toArray();
                for (const auto &Value : Places) hostNodes().Keep(Value.toObject()["uri"].toString(), Value.toObject()["node"].toInteger());
            } else if (const auto Above = hostNode(Pipe, remote::Uri(*Up), C); Above.HasValue()) {
                for (QString Cursor;;) {
                    auto Page = hostPage(Pipe, Above.Value(), Cursor, C);
                    if (!Page.HasValue()) return Page.Failure();
                    Cursor = Page.Value().value(2).toString();
                    if (Cursor.isEmpty() || hostNodes().Find(Uri)) break;
                }
            } else if (Above.Failure().category_ != ErrorCategory::NotFound) return Above.Failure();
            if (const auto Id = hostNodes().Find(Uri)) return Id;
            return storage::Error{ErrorCategory::NotFound, "file.missing"};
        }

        class HostedSource final : public RemoteSource
        {
          public:
            HostedSource(QJsonObject Pipe, const QString &Id) : pipe_(std::move(Pipe)), root_("hc://" + Id + "/") {}
            void List(QObject *Owner, const QString &Folder, std::stop_token Stop, std::function<void(RemotePage)> Receive) override
            {
                start<RemotePage>(Owner, Stop, std::move(Receive), [Pipe = pipe_, Folder, Stop](const auto &Send) {
                    storage::OperationContext Context;
                    Context.stopToken_ = Stop;
                    const auto Node = hostNode(Pipe, Folder, Context);
                    const auto Order = order();
                    QString Cursor;
                    deliver(Stop, Send, [&](RemotePage &Page) {
                        if (!Node.HasValue()) return codeOf(Node.Failure());
                        const auto Rows = hostPage(Pipe, Node.Value(), Cursor, Context);
                        if (!Rows.HasValue()) return codeOf(Rows.Failure());
                        for (const auto &Value : Rows.Value().value(1).toArray()) {
                            const auto Row = Value.toMap();
                            RemoteItem Item;
                            Item.uri_ = Row.value(1).toString();
                            Item.name_ = QDir::toNativeSeparators(Row.value(2).toString());
                            if (Item.name_.endsWith('\\')) Item.name_.chop(1);
                            Item.folder_ = Row.value(3).toBool();
                            Item.attributes_ = quint32(Row.value(4).toInteger());
                            Item.link_ = Item.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT;
                            Item.size_ = Row.value(5).toInteger();
                            Item.modifiedMs_ = Row.value(6).toInteger();
                            Item.order_ = Order.sortKey(Item.name_);
                            Page.items_.push_back(std::move(Item));
                        }
                        Cursor = Rows.Value().value(2).toString();
                        Page.end_ = Cursor.isEmpty();
                        return QString();
                    });
                });
            }
            void Stat(QObject *, const QStringList &, std::stop_token, std::function<void(RemotePage)> Receive) override
            {
                RemotePage Page;
                Page.end_ = true;
                Receive(std::move(Page));
            }
            void Health(QObject *Owner, std::function<void(RemoteLink)> Receive) override
            {
                if (asking_->exchange(true)) return;
                start<std::optional<RemoteLink>>(Owner, {}, [Receive = std::move(Receive)](std::optional<RemoteLink> Link) { if (Link) Receive(*Link); },
                    [Pipe = pipe_, Root = root_, Asking = asking_](const auto &Send) {
                        const auto Node = hostNodes().Find(Root);
                        auto Reply = Node ? plugins::CallImageArchive(Pipe, {{"op", "tree.link"}, {"node", Node}})
                                          : storage::Result<plugins::ImageArchiveReply>(storage::Error{ErrorCategory::NotFound, "file.missing"});
                        *Asking = false;
                        if (Reply.HasValue()) Send(linkOf(Reply.Value().json_["state"].toInteger()));
                    });
            }
            void Writable(QObject *, std::function<void(bool)> Receive) override { Receive(false); }
            void Retry() override
            {
                pool()->start([Pipe = pipe_, Root = root_] {
                    if (const auto Node = hostNodes().Find(Root)) (void)plugins::CallImageArchive(Pipe, {{"op", "tree.retry"}, {"node", Node}});
                });
            }
            // 보기 전용이다. 이 동작을 부르는 메뉴도 보이지 않는다.
            void Create(QObject *, const QString &, const QString &, bool, Changed Receive) override { Receive("permission.denied", {}); }
            void Rename(QObject *, const RemoteItem &, const QString &, Changed Receive) override { Receive("permission.denied", {}); }
            void Remove(QObject *, const RemoteItem &, Changed Receive) override { Receive("permission.denied", {}); }

          private:
            QJsonObject pipe_;
            QString root_;
            std::shared_ptr<std::atomic<bool>> asking_ = std::make_shared<std::atomic<bool>>(false);
        };

        // 목록에서 고른 바로 그 항목인지 확인한다. 이름만 같은 다른 항목은 바꾸거나 지우지 않는다.
        storage::Result<storage::EntrySnapshot> same(const remote::Endpoint &Server, const RemoteItem &Item)
        {
            const auto At = remote::Parse(Item.uri_);
            if (!At) return Server.Fail();
            auto Now = Server.Stat(*At, {});
            if (!Now.HasValue() || Item.expected_.isEmpty()) return Now;
            const auto Expected = Now.Value().hints_.find("peerExpected");
            if (Expected == Now.Value().hints_.end()
                || QByteArray::fromHex(QByteArray::fromStdString(Expected->second)).left(24) != Item.expected_.left(24))
                return Server.Fail("save.changed", ErrorCategory::StaleRevision);
            return Now;
        }

        // B 의 작업 목록에 '휴지통으로 이동'을 하나 넣고 끝날 때까지 결과를 받는다.
        QString recycle(const remote::Endpoint &Server, const RemoteItem &Item)
        {
            const auto Entry = same(Server, Item);
            if (!Entry.HasValue()) return codeOf(Entry.Failure());
            const auto Hint = [&](const char *Key) {
                const auto Found = Entry.Value().hints_.find(Key);
                return Found == Entry.Value().hints_.end() ? std::string() : Found->second;
            };
            const int Root = QString::fromStdString(Hint("peerRoot")).toInt();
            const auto Expected = QByteArray::fromHex(QByteArray::fromStdString(Hint("peerExpected")));
            const auto Name = QString::fromUtf8(QByteArray::fromPercentEncoding(Item.uri_.section('/', 3).toLatin1()));
            const auto Drives = Server.Call("fs.list", {{1, "hc://" + Server.id_ + "/"}}, {});
            if (!Drives.HasValue()) return codeOf(Drives.Failure());
            QStringList Segments;
            for (const auto &Row : Drives.Value().rows_) {
                const auto Drive = Row.toMap();
                if (Drive.value(7).toInteger(-1) != Root) continue;
                auto Base = Drive.value(12).toString();
                if (!Base.endsWith('/')) Base += '/';
                if (Name.startsWith(Base, Qt::CaseInsensitive)) Segments = Name.mid(Base.size()).split('/', Qt::SkipEmptyParts);
            }
            // 허용한 폴더 자신이나 드라이브는 지우지 않는다.
            if (Segments.isEmpty() || Expected.isEmpty()) return QStringLiteral("peer.scope");
            const auto Id = QUuid::createUuid().toString(QUuid::WithoutBraces);
            const auto Body = remote::Encode({{1, 1}, {2, Id}, {3, "recycle"}, {4, QCborArray{remote::peer::Path{Root, Segments, {}, Expected}.Fields()}}});
            const auto &Connection = Server.client_;
            auto Reply = Connection->Wait(Connection->Submit({"job.submit", Server.id_, 0, 30000, {{1, Body}}, Id}));
            if (const auto Code = codeOf(Reply); !Code.isEmpty()) return Code;
            auto Update = Reply.Fields();
            const auto Job = Update.value(1).toString();
            QElapsedTimer Clock;
            Clock.start();
            qint64 Serial = -1;
            int State = -1;
            for (;;) {
                Serial = Update.value(2).toInteger(Serial);
                State = int(Update.value(3).toInteger(State));
                if (Job.isEmpty() || State < 0) return QStringLiteral("protocol.version");
                if (State == int(operations::JobState::Completed)) return {};
                const auto Why = Update.value(14).toString();
                if (State > int(operations::JobState::Completed)) return Why.isEmpty() ? QStringLiteral("job.unavailable") : Why;
                // 물어볼 사람이 이 창에 없다. 다른 방법으로 지우지 않고 그만둔다.
                if (State == int(operations::JobState::WaitingForUser) || Clock.elapsed() > 600000) {
                    Connection->Submit({"job.follow", Server.id_, 0, 5000, {{1, Job}, {2, "cancel"}}});
                    return Why.isEmpty() ? QStringLiteral("job.unavailable") : Why;
                }
                Reply = Connection->Wait(Connection->Submit({"job.follow", Server.id_, 0, 30000, {{1, Job}, {2, "wait"}, {3, Serial}}}));
                if (const auto Code = codeOf(Reply); !Code.isEmpty()) return Code;
                Update = Reply.Fields();
            }
        }
    }

    std::shared_ptr<remote::Client> SharedRemoteClient()
    {
        static QHash<QString, std::weak_ptr<remote::Client>> Clients;
        const auto Directory = DocumentConfigDirectory();
        auto Client = Clients.value(Directory).lock();
        if (!Client) {
            Client = std::make_shared<remote::Client>(Directory);
            Clients[Directory] = Client;
        }
        return Client;
    }

    QJsonObject HostedPipe()
    {
        return QJsonDocument::fromJson(QByteArray::fromBase64(qgetenv("HC_IMAGE_ARCHIVE_BROKER"))).object();
    }

    std::shared_ptr<RemoteSource> PeerSource(const QString &Id)
    {
        if (auto Pipe = HostedPipe(); !Pipe.isEmpty()) return std::make_shared<HostedSource>(std::move(Pipe), Id);
        remote::Endpoint Server;
        Server.client_ = SharedRemoteClient();
        Server.id_ = Id;
        Server.peer_ = true;
        return std::make_shared<EndpointSource>(std::move(Server));
    }

    storage::Result<QJsonObject> OpenHosted(const QString &Path, const storage::OperationContext &Context)
    {
        const auto Pipe = HostedPipe();
        const auto Node = hostNode(Pipe, Path, Context);
        if (!Node.HasValue()) return Node.Failure();
        auto Reply = plugins::CallImageArchive(Pipe, {{"op", "tree.open"}, {"node", Node.Value()}}, Context);
        if (!Reply.HasValue()) return Reply.Failure();
        return std::move(Reply.Value().json_);
    }

    search::RemoteSearch RemoteTextSearch()
    {
        return [Client = SharedRemoteClient()](QObject *Owner, const QJsonObject &Query, std::stop_token Stop, std::function<void(search::RemotePage)> Receive) {
            const auto Root = Query["root"].toString();
            const auto At = remote::Parse(Root);
            if (!Root.startsWith("hc://") || !At) {
                search::RemotePage Page;
                Page.end_ = Page.failed_ = true;
                Page.message_ = QObject::tr("SSH 서버의 폴더에서는 찾을 수 없습니다.");
                return Receive(std::move(Page));
            }
            int Flags = 0;
            if (Query["case"].toBool()) Flags |= remote::find::CaseSensitive;
            if (Query["regex"].toBool()) Flags |= remote::find::RegularExpression;
            if (Query["recursive"].toBool(true)) Flags |= remote::find::Recursive;
            auto Call = Client->Submit({"fs.find", Root.section('/', 2, 2), 0, 30000, {{1, Root}, {2, "text"}, {3, Query["query"].toString()}, {4, Flags},
                {6, Query["include"].toString()}, {7, Query["exclude"].toString()}, {8, remote::find::LineLimit}}});
            const auto Wake = std::make_shared<std::stop_callback<std::function<void()>>>(Stop, [Client, Id = Call.id_] { Client->Cancel(Id); });
            struct Progress { qint64 files_ = 0; int rows_ = 0; QString relative_, path_; };
            const auto State = std::make_shared<Progress>();
            const auto Drain = [Call, Stop, Receive, State, At = *At] {
                while (const auto F = Call.Take()) {
                    if (Stop.stop_requested()) return;
                    if (F->kind_ != remote::Kind::Event) continue;
                    const auto M = F->Fields();
                    search::RemotePage Page;
                    if (M.value(1) == "fs.progress") State->files_ = M.value(2).toInteger();
                    else if (M.value(1) == "fs.find") for (const auto &Value : M.value(2).toArray()) {
                        const auto Row = Value.toArray();
                        if (++State->rows_ > remote::find::LineLimit) break;
                        if (const auto Relative = Row.at(0).toString(); Relative != State->relative_ || State->path_.isEmpty()) {
                            auto File = std::optional(At);
                            for (const auto &Name : Relative.split('/')) if (File) File = remote::Child(*File, Name.toUtf8());
                            State->relative_ = Relative;
                            State->path_ = File && !Relative.isEmpty() ? remote::Uri(*File) : QString();
                        }
                        if (State->path_.isEmpty()) continue;
                        Page.rows_.append(QJsonObject{{"path", State->path_}, {"relative", State->relative_}, {"line", Row.at(1).toInteger()}, {"column", Row.at(2).toInteger()},
                            {"before", Row.at(3).toString().right(400)}, {"match", Row.at(4).toString().left(500)}, {"after", Row.at(5).toString().left(400)},
                            {"start", Row.at(6).toInteger()}, {"length", Row.at(7).toInteger()}});
                    }
                    Page.files_ = State->files_;
                    Receive(std::move(Page));
                }
            };
            Call.OnEvent(Owner, Drain);
            Call.result_.then(Owner, [Wake, Stop, Drain, Receive, State](const remote::Frame &F) {
                Drain();
                if (Stop.stop_requested()) return;
                search::RemotePage Page;
                Page.end_ = true;
                Page.files_ = State->files_;
                const auto Code = codeOf(F);
                Page.failed_ = !Code.isEmpty();
                if (Code == "permission.unsupported") Page.message_ = QObject::tr("그 PC의 HyperCommander가 폴더에서 찾기를 지원하지 않습니다. 그 PC에서 업데이트한 뒤 다시 찾으세요.");
                else if (Page.failed_) Page.message_ = hc::ui::DescribeDocumentError(Code).Summary();
                else {
                    const auto M = F.Fields();
                    Page.files_ = M.value(2).toInteger();
                    Page.errors_ = M.value(3).toInteger();
                    if (M.value(1).toInteger() == remote::find::Count) Page.message_ = QObject::tr("맞는 줄이 많아 처음 %1건만 표시합니다").arg(State->rows_);
                    if (M.value(1).toInteger() == remote::find::Time) Page.message_ = QObject::tr("시간이 오래 걸려 여기까지만 찾았습니다");
                }
                Receive(std::move(Page));
            });
        };
    }

    struct EndpointSource::Shared
    {
        remote::Endpoint server_;
        std::optional<QFuture<remote::Frame>> opened_;
        std::stop_source stop_;
        std::atomic<bool> asking_{false};

        // 작업 스레드에서만 부른다.
        storage::Result<remote::Endpoint> Ready(std::stop_token Stop) const
        {
            auto Server = server_;
            if (!opened_) return Server;
            while (!opened_->isFinished()) {
                if (Stop.stop_requested() || stop_.stop_requested()) return Server.Fail("cancel", ErrorCategory::Cancelled);
                QThread::msleep(20);
            }
            if (!opened_->resultCount()) return Server.Fail("cancel", ErrorCategory::Cancelled);
            const auto Reply = opened_->result();
            if (const auto Code = codeOf(Reply); !Code.isEmpty()) return Server.Fail(Code.toStdString(), ErrorCategory::Unavailable);
            Server.generation_ = Reply.Fields().value(2).toInteger();
            return Server;
        }
    };

    EndpointSource::EndpointSource(remote::Endpoint Server, std::optional<QFuture<remote::Frame>> Opened)
        : shared_(std::make_shared<Shared>())
    {
        shared_->server_ = std::move(Server);
        shared_->opened_ = std::move(Opened);
    }

    EndpointSource::~EndpointSource() { shared_->stop_.request_stop(); }

    void EndpointSource::List(QObject *Owner, const QString &Folder, std::stop_token Stop, std::function<void(RemotePage)> Receive)
    {
        start<RemotePage>(Owner, Stop, std::move(Receive), [S = shared_, Folder, Stop](const auto &Send) {
            const auto Fail = [&](const QString &Code) { RemotePage Page; Page.end_ = true; Page.error_ = Code; Send(std::move(Page)); };
            const auto Server = S->Ready(Stop);
            if (!Server.HasValue()) return Fail(codeOf(Server.Failure()));
            const auto At = remote::Parse(Folder);
            if (!At) return Fail("name.invalid");
            storage::OperationContext Context;
            Context.stopToken_ = Stop;
            auto Cursor = remote::MakeReader(Server.Value())->Enumerate(*At, Context).get();
            if (!Cursor.HasValue()) return Fail(codeOf(Cursor.Failure()));
            const auto Order = order();
            const bool Place = Folder.endsWith('/') && Server.Value().peer_;
            deliver(Stop, Send, [&](RemotePage &Page) {
                auto Next = Cursor.Value()->Next(256, Context).get();
                if (!Next.HasValue()) return codeOf(Next.Failure());
                for (const auto &Entry : Next.Value().entries_) Page.items_.push_back(itemOf(Entry, Place, Order));
                Page.end_ = Next.Value().end_;
                return QString();
            });
        });
    }

    void EndpointSource::Stat(QObject *Owner, const QStringList &Uris, std::stop_token Stop, std::function<void(RemotePage)> Receive)
    {
        start<RemotePage>(Owner, Stop, std::move(Receive), [S = shared_, Uris, Stop](const auto &Send) {
            RemotePage Page;
            Page.end_ = true;
            const auto Server = S->Ready(Stop);
            if (!Server.HasValue()) Page.error_ = codeOf(Server.Failure());
            storage::OperationContext Context;
            Context.stopToken_ = Stop;
            const auto Order = order();
            for (const auto &Uri : Uris) {
                if (!Page.error_.isEmpty() || Stop.stop_requested()) break;
                const auto At = remote::Parse(Uri);
                if (!At) continue;
                const auto Entry = Server.Value().Stat(*At, Context);
                if (Entry.HasValue()) Page.items_.push_back(itemOf(Entry.Value(), false, Order));
                else if (Entry.Failure().category_ != ErrorCategory::NotFound) Page.error_ = codeOf(Entry.Failure());
            }
            Send(std::move(Page));
        });
    }

    bool EndpointSource::CanWatch() const { return shared_->server_.peer_; }

    void EndpointSource::Watch(QObject *Owner, const QString &Folder, std::stop_token Stop, Changes Receive)
    {
        const auto Client = shared_->server_.client_;
        auto Call = Client->Submit({"fs.watch", shared_->server_.id_, 0, WatchTimeout, {{1, Folder}}});
        // 요청을 그만두면 받는 쪽의 감시도 바로 걷는다.
        const auto Wake = std::make_shared<std::stop_callback<std::function<void()>>>(Stop, [Client, Id = Call.id_] { Client->Cancel(Id); });
        const auto Drain = [Call, Stop, Receive] {
            while (const auto F = Call.Take()) {
                if (Stop.stop_requested()) return;
                if (F->kind_ != remote::Kind::Event) continue;
                const auto M = F->Fields();
                if (M.value(1) == "fs.watch") Receive({}, {}, false, false);
                if (M.value(1) != "fs.changed") continue;
                const auto Names = [&](int Key) {
                    QStringList Result;
                    for (const auto &Name : M.value(Key).toArray()) if (Name.isString()) Result.append(Name.toString());
                    return Result;
                };
                Receive(Names(2), Names(3), M.value(4).toBool(), false);
            }
        };
        Call.OnEvent(Owner, Drain);
        Call.result_.then(Owner, [Wake, Stop, Drain, Receive](const remote::Frame &) {
            Drain();
            if (!Stop.stop_requested()) Receive({}, {}, false, true);
        });
    }

    void EndpointSource::Find(QObject *Owner, const QString &Folder, const QString &Text, const RemoteOptions &Options, std::stop_token Stop,
        std::function<void(RemoteFindPage)> Receive)
    {
        if (!shared_->server_.peer_) return RemoteSource::Find(Owner, Folder, Text, Options, Stop, std::move(Receive));
        const auto Client = shared_->server_.client_;
        auto Call = Client->Submit({"fs.find", shared_->server_.id_, 0, 30000, {{1, Folder}, {2, "names"}, {3, Text},
            {4, Options.hidden_ ? int(remote::find::ShowHidden) : 0}, {5, QCborArray::fromStringList(Options.excluded_)}, {8, remote::find::NameLimit}}});
        const auto Wake = std::make_shared<std::stop_callback<std::function<void()>>>(Stop, [Client, Id = Call.id_] { Client->Cancel(Id); });
        const auto Total = std::make_shared<int>(0);
        const auto Drain = [Call, Stop, Receive, Total] {
            while (const auto F = Call.Take()) {
                if (Stop.stop_requested()) return;
                if (F->kind_ != remote::Kind::Event) continue;
                const auto M = F->Fields();
                RemoteFindPage Page;
                if (M.value(1) == "fs.progress") Page.checked_ = M.value(2).toInteger();
                else if (M.value(1) == "fs.find") for (const auto &Value : M.value(2).toArray()) {
                    // 약속한 수보다 많이 보내도 화면은 그만큼만 받는다.
                    if (++*Total > remote::find::NameLimit) break;
                    const auto Row = Value.toArray();
                    Page.items_.push_back({Row.at(0).toString(), Row.at(1).toInteger() == 2, quint32(Row.at(4).toInteger()),
                        Row.at(2).toInteger(), Row.at(3).toInteger()});
                }
                Receive(std::move(Page));
            }
        };
        Call.OnEvent(Owner, Drain);
        Call.result_.then(Owner, [Wake, Stop, Drain, Receive](const remote::Frame &F) {
            Drain();
            if (Stop.stop_requested()) return;
            RemoteFindPage Page;
            Page.end_ = true;
            Page.error_ = codeOf(F);
            Page.reason_ = int(F.Fields().value(1).toInteger());
            if (Page.error_.isEmpty()) Page.checked_ = F.Fields().value(2).toInteger();
            Receive(std::move(Page));
        });
    }

    void EndpointSource::Ancestors(QObject *Owner, const QString &Folder, std::stop_token Stop, std::function<void(std::vector<RemoteAncestor>, QString)> Receive)
    {
        if (!shared_->server_.peer_) return RemoteSource::Ancestors(Owner, Folder, Stop, std::move(Receive));
        const auto Client = shared_->server_.client_;
        auto Call = Client->Submit({"fs.find", shared_->server_.id_, 0, 10000, {{1, Folder}, {2, "above"}}});
        const auto Wake = std::make_shared<std::stop_callback<std::function<void()>>>(Stop, [Client, Id = Call.id_] { Client->Cancel(Id); });
        Call.result_.then(Owner, [Wake, Stop, Call, Receive](const remote::Frame &F) {
            if (Stop.stop_requested()) return;
            std::vector<RemoteAncestor> Result;
            while (const auto Event = Call.Take()) {
                const auto M = Event->Fields();
                if (Event->kind_ != remote::Kind::Event || M.value(1) != "fs.find") continue;
                for (const auto &Value : M.value(2).toArray()) {
                    const auto Row = Value.toArray();
                    Result.push_back({int(std::clamp<qint64>(Row.at(0).toInteger(), 0, 1024)), Row.at(1).toInteger() == remote::find::Editor,
                        Row.at(2).toInteger(), int(std::clamp<qint64>(Row.at(3).toInteger(), 0, INT_MAX))});
                }
            }
            Receive(std::move(Result), codeOf(F));
        });
    }

    void EndpointSource::Health(QObject *Owner, std::function<void(RemoteLink)> Receive)
    {
        if (shared_->asking_.exchange(true)) return;
        auto Call = shared_->server_.client_->Submit({"links", {}, 0, 5000});
        Call.result_.then(Owner, [S = shared_, Receive](const remote::Frame &F) {
            S->asking_ = false;
            if (F.kind_ != remote::Kind::Response) return;
            auto Link = RemoteLink::Idle;
            for (const auto &Value : F.Fields().value(1).toArray()) {
                const auto Row = Value.toArray();
                if (Row.at(0).toString() == S->server_.id_) Link = linkOf(Row.at(1).toInteger());
            }
            Receive(Link);
        }).onCanceled(Owner, [S = shared_] { S->asking_ = false; });
    }

    void EndpointSource::Writable(QObject *Owner, std::function<void(bool)> Receive)
    {
        if (!shared_->server_.peer_) { Receive(true); return; }
        auto Call = shared_->server_.client_->Submit({"peer.status", shared_->server_.id_, 0, 10000});
        Call.result_.then(Owner, [Receive](const remote::Frame &F) {
            if (F.kind_ != remote::Kind::Response) return;
            Receive(F.Fields().value(2).toArray().contains(QStringLiteral("fs.write")));
        });
    }

    void EndpointSource::Retry() { shared_->server_.client_->Retry(); }

    void EndpointSource::Create(QObject *Owner, const QString &Folder, const QString &Name, bool AsFolder, Changed Receive)
    {
        using Reply = std::pair<QString, RemoteItem>;
        start<Reply>(Owner, {}, [Receive](Reply R) { Receive(R.first, std::move(R.second)); }, [S = shared_, Folder, Name, AsFolder](const auto &Send) {
            const auto Fail = [&](const QString &Code) { Send({Code, {}}); };
            const auto Server = S->Ready({});
            if (!Server.HasValue()) return Fail(codeOf(Server.Failure()));
            const auto Base = remote::Parse(Folder);
            const auto Raw = remote::NameBytes(Name, Server.Value().charset_);
            const auto At = Base && Raw ? remote::Child(*Base, *Raw) : std::nullopt;
            if (!At) return Fail("name.invalid");
            const auto Writer = remote::MakeWriter(Server.Value());
            if (AsFolder) {
                const auto Made = Writer->MakeDirectory(*At, {});
                if (!Made.HasValue()) return Fail(codeOf(Made.Failure()));
            } else {
                const auto Made = SaveDocumentBytes(*Writer, *At, {}, {}, {});
                if (!Made.HasValue()) return Fail(codeOf(Made.Failure()));
            }
            const auto Entry = Server.Value().Stat(*At, {});
            if (!Entry.HasValue()) return Fail(codeOf(Entry.Failure()));
            Send({{}, itemOf(Entry.Value(), false, order())});
        });
    }

    void EndpointSource::Rename(QObject *Owner, const RemoteItem &Item, const QString &Name, Changed Receive)
    {
        using Reply = std::pair<QString, RemoteItem>;
        start<Reply>(Owner, {}, [Receive](Reply R) { Receive(R.first, std::move(R.second)); }, [S = shared_, Item, Name](const auto &Send) {
            const auto Fail = [&](const QString &Code) { Send({Code, {}}); };
            const auto Server = S->Ready({});
            if (!Server.HasValue()) return Fail(codeOf(Server.Failure()));
            const auto Entry = same(Server.Value(), Item);
            if (!Entry.HasValue()) return Fail(codeOf(Entry.Failure()));
            const auto Base = remote::Parent(Entry.Value().locator_);
            const auto Raw = remote::NameBytes(Name, Server.Value().charset_);
            const auto At = Base && Raw ? remote::Child(*Base, *Raw) : std::nullopt;
            if (!At) return Fail("name.invalid");
            const auto Moved = remote::MakeWriter(Server.Value())->Rename(Entry.Value(), *At, {});
            if (!Moved.HasValue()) return Fail(codeOf(Moved.Failure()));
            const auto Now = Server.Value().Stat(*At, {});
            if (Now.HasValue()) return Send({{}, itemOf(Now.Value(), false, order())});
            // 이름은 바뀌었다. 바뀐 항목을 다시 읽지 못했을 뿐이므로 실패로 알리지 않는다.
            auto Next = Item;
            Next.name_ = Name;
            Next.uri_ = remote::Uri(*At);
            Next.order_ = order().sortKey(Name);
            Send({{}, std::move(Next)});
        });
    }

    void EndpointSource::Remove(QObject *Owner, const RemoteItem &Item, Changed Receive)
    {
        using Reply = std::pair<QString, RemoteItem>;
        start<Reply>(Owner, {}, [Receive](Reply R) { Receive(R.first, std::move(R.second)); }, [S = shared_, Item](const auto &Send) {
            const auto Server = S->Ready({});
            if (!Server.HasValue()) return Send({codeOf(Server.Failure()), {}});
            if (Server.Value().peer_) return Send({recycle(Server.Value(), Item), Item});
            const auto Entry = same(Server.Value(), Item);
            if (!Entry.HasValue()) return Send({codeOf(Entry.Failure()), {}});
            const auto Gone = remote::MakeWriter(Server.Value())->Remove(Entry.Value(), {});
            Send({Gone.HasValue() ? QString() : codeOf(Gone.Failure()), Item});
        });
    }
}
