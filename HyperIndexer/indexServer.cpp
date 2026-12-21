#include "stdafx.h"
#include "indexServer.hpp"
#include "commonLibs/index/propsProtocol.hpp"
#include "content/mediaCandidates.hpp"
#include "content/contentQuery.hpp"
#include "compat/sdk2.hpp"
#include "compat/sdk3.hpp"
#include "query/searchExpression.hpp"
#include "service/queryAccess.hpp"
#include "service/indexedPath.hpp"
#include "service/bridgeLauncher.hpp"
#include "UniqueLibs/indexClient.hpp"
#include "commonLibs/system/defenderExclusion.hpp"
#include <QFileInfo>
#include <QPointer>
#include <QFileSystemWatcher>
#include <QTimer>
#include <psapi.h>

namespace hc::index
{
    namespace
    {
        // 본문 색인 첫 실행 전환은 끝날 때 content.tokenizer를 hcko1 → hcko2로 적는다. 그 표시만 바뀐 것은 색인을 다시 띄울 일이 아니다.
        bool OnlyTokenizerChanged(QJsonObject Previous, QJsonObject Next)
        {
            auto A = Previous["content"].toObject(), B = Next["content"].toObject();
            A.remove("tokenizer");
            B.remove("tokenizer");
            Previous["content"] = A;
            Next["content"] = B;
            return Previous == Next;
        }
    }

    IndexServer::IndexServer(IndexCatalog& Catalog, IndexConfig& Config, bool Service) : catalog_(Catalog), config_(Config), service_(Service)
    {
        configureCompatibility();
        if (!service_) {
            // QSaveFile replaces the directory entry. Watching the directory also covers first creation.
            auto* Changes = new QFileSystemWatcher({QFileInfo(config_.Path()).absolutePath()}, this);
            auto* Reload = new QTimer(this);
            Reload->setSingleShot(true);
            connect(Changes, &QFileSystemWatcher::directoryChanged, Reload, [Reload] { Reload->start(100); });
            connect(Reload, &QTimer::timeout, this, [this] {
                const auto Previous = config_.Value();
                if (!config_.Load() || config_.Value() == Previous) return;
                applyConfig(Previous);
            });
            Reload->start(0);
        }
        setSocketOptions(QLocalServer::UserAccessOption);
        queries_.setMaxThreadCount(4);
        connect(&catalog_, &IndexCatalog::Updated, this, [this](const QString& Root, const QStringList& Paths, bool Rescan, const QStringList& Subtrees) {
            const auto Within = [](const QString& Path, const QString& Parent) {
                return !Path.compare(Parent, Qt::CaseInsensitive) || Path.startsWith(Parent.endsWith('/') ? Parent : Parent + '/', Qt::CaseInsensitive);
            };
            const auto Subscriptions = subscriptions_;
            for (auto Peer = Subscriptions.cbegin(); Peer != Subscriptions.cend(); ++Peer) {
                auto* Client = Peer.key();
                for (auto Sub = Peer.value().cbegin(); Sub != Peer.value().cend(); ++Sub) {
                    if (!Within(Sub->folder_, Root) && !Within(Root, Sub->folder_)) continue;
                    QJsonArray Changed, Keys;
                    QList<meta::FileKey> Checked;
                    bool RescanScope = Rescan || std::any_of(Subtrees.cbegin(), Subtrees.cend(), [&](const QString& Path) {
                        return Within(Sub->folder_, Path) || Within(Path, Sub->folder_);
                    });
                    if (!RescanScope) for (const auto& Path : Paths) {
                        if (!Within(Path, Sub->folder_)) continue;
                        if (Changed.size() >= propsWire::MaxChanges) { RescanScope = true; break; }
                        const auto File = Sub->caller_->ReadableFile(Path);
                        if (!File || !catalog_.Named(*File)) { RescanScope = true; break; }
                        Changed.append(Path);
                        if (Sub->type_ == Message::PropsSubscribe) Keys.append(meta::FileJson(*File));
                        Checked.append(*File);
                    }
                    if (!RescanScope && Changed.empty()) continue;
                    auto Body = propsWire::Rescan;
                    if (!RescanScope) {
                        Body = propsWire::Notification(Sub->folder_, Changed, Keys);
                        if (!std::all_of(Checked.cbegin(), Checked.cend(),
                            [&](const auto& File) { return Sub->caller_->Allows(File); })) Body = propsWire::Rescan;
                    }
                    if (Client->bytesToWrite() > MaxPayload) {
                        QMetaObject::invokeMethod(Client, &QLocalSocket::abort, Qt::QueuedConnection);
                        break;
                    }
                    Client->write(Frame(Sub->type_, Sub.key(), Partial, Body));
                    Client->flush();
                }
            }
        }, Qt::QueuedConnection);
        connect(this, &QLocalServer::newConnection, this, &IndexServer::acceptClients);
        if (service_) {
            auto* Defender = new QTimer(this);
            connect(Defender, &QTimer::timeout, this, [this] { refreshDefender(); });
            Defender->start(5 * 60 * 1000);
            QTimer::singleShot(0, this, [this] { refreshDefender(); });
        }
        connect(&catalog_, &IndexCatalog::ContentMigrated, this, [this] {
            // v1 content.db를 지운 뒤에만 온다. 같은 설정 파일을 다른 창이 고치고 있으면 다음 시작 때 다시 시도한다.
            const auto Previous = config_.Value();
            auto Next = Previous;
            auto Content = Next["content"].toObject();
            if (Content["tokenizer"] == "hcko2") return;
            Content["tokenizer"] = "hcko2";
            Next["content"] = Content;
            if (config_.ApplyEdits(Previous, Next, service_).isEmpty()) applyConfig(Previous);
        }, Qt::QueuedConnection);
    }

    void IndexServer::refreshDefender()
    {
        // WMI 조회는 수백 ms가 걸릴 수 있어 질의 스레드에서 하고, 결과만 주 스레드에 넣는다.
        queries_.start([this] {
            const auto Image = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
            const auto Status = hc::system::QueryDefenderStatus();
            QJsonObject Result{{"availability", Status.availability == hc::system::DefenderAvailability::Active ? "active"
                : Status.availability == hc::system::DefenderAvailability::Passive ? "passive"
                : Status.availability == hc::system::DefenderAvailability::Absent ? "absent" : "unknown"},
                {"checkedMs", QDateTime::currentMSecsSinceEpoch()}};
            if (Status.availability == hc::system::DefenderAvailability::Active)
                if (const auto Excluded = hc::system::DefenderProcessExcluded(Image)) Result["excluded"] = *Excluded;
            QMetaObject::invokeMethod(this, [this, Result] { defender_ = Result; }, Qt::QueuedConnection);
        });
    }

    void IndexServer::applyConfig(const QJsonObject& Previous)
    {
        if (Previous == config_.Value()) return;
        if (Previous["compatibility"] != config_.Value()["compatibility"]) configureCompatibility();
        if (!OnlyTokenizerChanged(Previous, config_.Value())) catalog_.Reconfigure(config_.Value());
    }

    void IndexServer::relocateContent(QLocalSocket* Client, const FrameHeader& Header, const QString& Location, bool Move)
    {
        const QPointer<QLocalSocket> Guard(Client);
        queries_.start([this, Guard, Header, Location, Move] {
            const bool Ok = catalog_.RelocateContent(Location, Move);
            QMetaObject::invokeMethod(this, [this, Guard, Header, Location, Ok] {
                bool Applied = false;
                if (Ok) {
                    const auto Previous = config_.Value();
                    auto Next = Previous;
                    auto Content = Next["content"].toObject();
                    Content["location"] = Location;
                    Next["content"] = Content;
                    Applied = config_.ApplyEdits(Previous, Next, service_).isEmpty();
                }
                // 옮기기에 실패했거나 설정을 쓰지 못했으면 원래 설정으로 색인을 다시 띄운다.
                catalog_.Reconfigure(config_.Value());
                if (!Guard || Guard->state() != QLocalSocket::ConnectedState) return;
                Guard->write(Frame(Header.type_, Header.requestId_, Applied ? Final : Final | Error, Applied ? QByteArray{} : QByteArray("relocate")));
                Guard->flush();
            }, Qt::QueuedConnection);
        });
    }

    void IndexServer::configureCompatibility()
    {
        sdk2_.reset();
        sdk3_.reset();
        const auto Options = config_.Value()["compatibility"].toObject();
        const auto Instance = Options["instance"].toString();
        if (!service_ && Options["sdk2"].toBool()) {
            auto Server = std::make_unique<compat::Sdk2>(catalog_);
            if (Server->Start(Instance)) sdk2_ = std::move(Server);
        }
        configureBridges();
        if (Options["sdk3"].toBool()) {
            auto Server = std::make_unique<compat::Sdk3>(catalog_, service_);
            if (Server->Start(Instance)) sdk3_ = std::move(Server);
        }
    }

    IndexServer::~IndexServer()
    {
        const auto Peers = findChildren<QLocalSocket*>(Qt::FindDirectChildrenOnly);
        for (auto* Peer : Peers) {
            Peer->disconnect(this);
            QObject::disconnect(Peer, &QLocalSocket::readyRead, Peer, nullptr);
            Peer->abort();
        }
        for (const auto& Requests : std::as_const(pending_))
            for (const auto& Stop : Requests) *Stop = true;
        for (const auto& Cursor : std::as_const(cursors_))
            if (Cursor->contentCancel_) Cursor->contentCancel_->store(true);
        queries_.waitForDone();
    }

    void IndexServer::configureBridges()
    {
        // 세션 0의 서비스 창은 사용자 앱이 찾지 못한다. 서비스 모드 SDK2는 사용자 세션마다 띄운 evbridge가
        // 창을 열고 RelaySdk2로 넘긴다. 이 중계는 실제 Everything과 같이 호출자 권한으로 거르지 않는다.
        if (!service_ || !bridges_) return;
        const auto Options = config_.Value()["compatibility"].toObject();
        bridges_->Configure(Options["sdk2"].toBool(), Options["instance"].toString(), config_.Value()["log"].toObject()["level"].toString());
    }

    void IndexServer::AttachBridges(service::BridgeLauncher* Bridges)
    {
        bridges_ = Bridges;
        configureBridges();
    }

    bool IndexServer::relayAllowed(QLocalSocket* Client) const
    {
        // The relay answers without the caller-impersonation filter that native and SDK3 queries get.
        // Only a bridge this service launched may ask: its PID, its session and this installation's image.
        ULONG Pid = 0, Session = 0;
        const auto Pipe = reinterpret_cast<HANDLE>(Client->socketDescriptor());
        return service_ && bridges_ && GetNamedPipeClientProcessId(Pipe, &Pid) && GetNamedPipeClientSessionId(Pipe, &Session)
            && bridges_->Allows(Pid, Session);
    }

    void IndexServer::AcceptServicePeer(HANDLE Handle)
    {
        auto* Peer = new QLocalSocket(this);
        if (!Peer->setSocketDescriptor(reinterpret_cast<qintptr>(Handle))) {
            CloseHandle(Handle);
            delete Peer;
            return;
        }
        attachClient(Peer);
    }

    void IndexServer::dispatchQuery(QLocalSocket* Client, const FrameHeader& Header, const SearchRequest& Query)
    {
        std::shared_ptr<service::QueryAccess> Caller;
        QByteArray Context;
        const bool Props = Header.type_ == Message::PropsPage;
        if (service_ || Props) {
            Caller = service::QueryAccess::Capture(reinterpret_cast<HANDLE>(Client->socketDescriptor()));
            if (Caller) Context = Caller->ContextId();
            if (Context.isEmpty() || Query.match_ == "content") {
                Client->write(Frame(Header.type_, Header.requestId_, Props ? Final : Final | Error,
                    Props ? propsWire::Rescan : QByteArray("access")));
                Client->flush();
                return;
            }
        }
        const bool First = Props ? !Query.revision_ : Header.type_ == Message::Query;
        if (First) {
            closeCursor(Client);
            cursors_.insert(Client, std::make_shared<QueryCursor>(Query, Header.requestId_, Context));
        }
        const auto Cursor = cursors_.value(Client);
        if (!Cursor || (!First && (Query.revision_ != Cursor->id_ || Query.text_ != Cursor->query_.text_
            || Query.scope_ != Cursor->query_.scope_ || Query.match_ != Cursor->query_.match_
            || Query.sdkFlags_ != Cursor->query_.sdkFlags_
            || Query.sort_ != Cursor->query_.sort_ || Query.descending_ != Cursor->query_.descending_
            || Context != Cursor->context_))) {
            Client->write(Frame(Header.type_, Header.requestId_, Final | Error, "cursor"));
            Client->flush();
            return;
        }
        const auto Checked = std::make_shared<QList<meta::FileKey>>();
        runRequest(Client, Header, [this, Query, Caller, Cursor, First, Props, Checked](const std::atomic_bool& Stop) -> std::optional<QByteArray> {
            std::unique_lock Lock(Cursor->mutex_, std::try_to_lock);
            if (!Lock.owns_lock()) return {};
            std::function<bool(const SearchRow&)> Visible;
            if (Props) Visible = [](const SearchRow& Row) {
                return content::MediaCandidate(Row.path_.toUtf8(), Row.attributes_);
            };
            else if (Caller) Visible = [Caller](const SearchRow& Row) { return Caller->Allows(Row); };
            if (First) {
                if (Query.match_ == "content") {
                    Cursor->content_ = catalog_.SnapshotContent(Query, Stop, Cursor->contentCancel_);
                    if (!Cursor->content_) return {};
                } else if (!Cursor->names_.Build(catalog_.snapshot(), Stop, Visible)) return {};
                Cursor->initialized_ = true;
            }
            if (!Cursor->initialized_ || Stop) return {};
            SearchPage Page;
            if (Props) {
                // Only the number released so far is public. The name cursor's
                // candidate count includes denied files and must never cross the pipe.
                if (Cursor->emitted_ != Query.offset_) return {};
                const auto Limit = std::min<quint32>(Query.limit_, meta::limits::Files);
                qsizetype Bytes = 21;
                while (Page.rows_.size() < Limit && !Stop) {
                    const auto Next = Cursor->names_.Read(Cursor->scanned_, 1, Stop);
                    if (!Next) return {};
                    if (Next->rows_.isEmpty()) break;
                    const auto& Row = Next->rows_.front();
                    Bytes += Row.path_.toUtf8().size() + 24;
                    if (Bytes > MaxPayload) { Page.approximate_ = true; break; }
                    ++Cursor->scanned_;
                    const auto File = Caller->ReadableFile(Row.path_);
                    if (!File || !catalog_.Named(*File)) { Bytes -= Row.path_.toUtf8().size() + 24; continue; }
                    Checked->append(*File);
                    Page.rows_.append({File->path_, quint64(File->rev_.size_), quint64(File->rev_.mtime_), Row.attributes_});
                }
                Cursor->emitted_ += quint32(Page.rows_.size());
                Page.total_ = Cursor->emitted_;
                Page.approximate_ |= Page.rows_.size() == Limit;
            } else if (Cursor->content_) {
                Page = Cursor->content_->Page(Query.offset_, Query.limit_);
            } else {
                auto Result = Cursor->names_.Read(Query.offset_, Query.limit_, Stop, First ? decltype(Visible){} : Visible);
                if (!Result) return {};
                Page = std::move(*Result);
            }
            Page.revision_ = Cursor->id_;
            return wire::Encode(Page);
        }, false, [this, Caller, Checked] {
            return std::all_of(Checked->cbegin(), Checked->cend(), [&](const auto& File) {
                return catalog_.Named(File) && Caller->Allows(File);
            });
        });
    }

    void IndexServer::closeCursor(QLocalSocket* Client)
    {
        const auto Cursor = cursors_.take(Client);
        // 페이지 요청이 이전 커서를 보유 중이어도 개수 작업은 즉시 취소한다.
        if (Cursor && Cursor->contentCancel_) Cursor->contentCancel_->store(true);
    }

    void IndexServer::runRequest(QLocalSocket* Client, const FrameHeader& Header,
        std::function<std::optional<QByteArray>(const std::atomic_bool&)> Work, bool Chunked, std::function<bool()> Recheck)
    {
        auto& Requests = pending_[Client];
        if (Requests.contains(Header.requestId_) || Requests.size() >= 8) { Client->abort(); return; }
        auto Stop = std::make_shared<std::atomic_bool>(false);
        Requests.insert(Header.requestId_, Stop);
        const QPointer<QLocalSocket> Guard(Client);
        queries_.start([this, Guard, Header, Stop, Chunked, Recheck, Work = std::move(Work)] {
            auto Result = Work(*Stop);
            QMetaObject::invokeMethod(this, [this, Guard, Header, Stop, Chunked, Recheck, Result = std::move(Result)] {
                if (!Guard || Guard->state() != QLocalSocket::ConnectedState) return;
                pending_[Guard].remove(Header.requestId_);
                if (Guard->bytesToWrite() > MaxPayload) { Guard->abort(); return; }
                const bool Aborted = Stop->load();
                QByteArrayView Body;
                if (!Aborted && Result) Body = Recheck && !Recheck() ? propsWire::Rescan : *Result;
                if (Chunked) {
                    while (Body.size() > qsizetype(MaxPayload)) {
                        Guard->write(Frame(Header.type_, Header.requestId_, Partial, Body.first(MaxPayload).toByteArray()));
                        Body = Body.sliced(MaxPayload);
                    }
                }
                Guard->write(Frame(Header.type_, Header.requestId_, Aborted ? Final | Cancelled : Result ? Final : Final | Error,
                    Body.toByteArray()));
                Guard->flush();
            }, Qt::QueuedConnection);
        });
    }

    void IndexServer::acceptClients()
    {
        while (hasPendingConnections()) attachClient(nextPendingConnection());
    }

    void IndexServer::attachClient(QLocalSocket* Client)
    {
        const bool Full = clients_ >= (service_ ? 64 : 32);
        const auto Account = service_ && !Full ? quota_.Acquire(reinterpret_cast<HANDLE>(Client->socketDescriptor()), 12) : QByteArray{};
        if (Full || (service_ && Account.isEmpty())) {
            Client->abort();
            Client->deleteLater();
            return;
        }
        ++clients_;
        Client->setReadBufferSize(sizeof(FrameHeader) + MaxPayload);
        connect(Client, &QLocalSocket::disconnected, this, [this, Client, Account] {
            quota_.Release(Account);
            subscriptions_.remove(Client);
            features_.remove(Client);
            closeCursor(Client);
            for (const auto& Stop : pending_.take(Client)) *Stop = true;
            --clients_;
            Client->deleteLater();
        });
        connect(Client, &QLocalSocket::readyRead, Client, [this, Client] { readFrames(Client); });
        readFrames(Client);
    }

    void IndexServer::readFrames(QLocalSocket* Client)
    {
        while (Client->bytesAvailable() >= sizeof(FrameHeader)) {
            FrameHeader Header{};
            if (Client->peek(reinterpret_cast<char*>(&Header), sizeof(Header)) != sizeof(Header)) return;
            if (!ValidRequest(Header) || Client->bytesToWrite() > MaxPayload) { Client->abort(); return; }
            if (Client->bytesAvailable() < qint64(sizeof(Header) + Header.length_)) return;
            Client->read(sizeof(Header));
            const auto Payload = Client->read(Header.length_);
            QByteArray Response;
            std::uint16_t Flags = Final;
            bool Stop = false;
            const bool SetServiceConfig = service_ && Header.type_ == Message::SetConfig;
            const bool Maintenance = Header.type_ == Message::RebuildVolume || Header.type_ == Message::RefreshContent;
            const auto Admin = (SetServiceConfig || (service_ && Maintenance)) ? service::QueryAccess::Capture(reinterpret_cast<HANDLE>(Client->socketDescriptor())) : nullptr;
            if (service_ && !(Admin && Admin->Administrator()) && Header.type_ != Message::Ping && Header.type_ != Message::Hello && Header.type_ != Message::Stats
                && Header.type_ != Message::PropsQuery && Header.type_ != Message::PropsPage
                && Header.type_ != Message::PropsSubscribe && Header.type_ != Message::Unsubscribe
                && Header.type_ != Message::Folder && Header.type_ != Message::FolderBatch && Header.type_ != Message::RelaySdk2
                && Header.type_ != Message::Query && Header.type_ != Message::Page && Header.type_ != Message::Cancel && Header.type_ != Message::Close) {
                Flags |= Error;
                Response = "unsupported";
            } else switch (Header.type_) {
            case Message::Hello:
                if (QJsonDocument::fromJson(Payload).object().value("version").toInt() != ProtocolVersion) {
                    Flags |= Error;
                    Response = "version";
                } else {
                    const auto Bits = propsWire::Negotiated(QJsonDocument::fromJson(Payload).object());
                    features_[Client] = Bits;
                    QJsonObject Hello{{"version", int(ProtocolVersion)}, {"mode", service_ ? "service" : "user"}};
                    Hello["searchVersion"] = SearchVersion;
                    Hello["queryOptions"] = int(QueryOptions);
                    Hello["snippet"] = !service_;
                    if (Bits) {
                        Hello["propsVersion"] = propsWire::Version;
                        Hello["features"] = Bits;
                    }
                    Response = propsWire::Json(Hello);
                }
                break;
            case Message::Stats: {
                auto Stats = catalog_.Stats();
                const auto Caller = service_ ? service::QueryAccess::Capture(reinterpret_cast<HANDLE>(Client->socketDescriptor())) : nullptr;
                if (service_ && (!Caller || !Caller->Administrator())) {
                    QJsonArray Volumes;
                    for (const auto& Item : Stats["volumes"].toArray()) {
                        const auto V = Item.toObject();
                        Volumes.append(QJsonObject{{"root", V["root"]}, {"state", V["state"]}, {"tracking", V["tracking"]},
                            {"publication", V["publication"]},
                            {"filesystem", V["filesystem"]}, {"collector", V["collector"]}, {"waitJournal", V["waitJournal"]}, {"pollMs", V["pollMs"]}});
                    }
                    Stats = QJsonObject{{"volumes", Volumes}};
                }
                Stats.insert("mode", service_ ? "service" : "user");
                if (service_ && !defender_.isEmpty()) Stats.insert("defender", defender_);
                Stats.insert("connections", clients_);
                PROCESS_MEMORY_COUNTERS Memory{};
                if (GetProcessMemoryInfo(GetCurrentProcess(), &Memory, sizeof(Memory)))
                    Stats.insert("residentBytes", qint64(Memory.WorkingSetSize));
                const int Bridges = service_ && bridges_ ? bridges_->Count() : 0;
                Stats.insert("sdk2", service_ ? Bridges > 0 : bool(sdk2_));
                if (service_) Stats.insert("sdk2Bridges", Bridges);
                Stats.insert("sdk3", bool(sdk3_));
                Response = QJsonDocument(Stats).toJson(QJsonDocument::Compact);
                break;
            }
            case Message::RebuildVolume:
                if (Payload.size() > 32768 || !catalog_.RequestRebuild(QString::fromUtf8(Payload))) Flags |= Error;
                break;
            case Message::RefreshContent:
                // "move:<폴더>" / "recreate:<폴더>": 본문 색인 파일 위치를 바꾼다(옮기기 / 버리고 새 위치에서 다시 만들기).
                if (Payload.startsWith("move:") || Payload.startsWith("recreate:")) {
                    const bool Move = Payload.startsWith("move:");
                    const auto Location = QDir::cleanPath(QDir::fromNativeSeparators(QString::fromUtf8(Payload.mid(Move ? 5 : 9))));
                    if (Payload.size() > 32768 || Location.size() < 3 || !Location[0].isLetter() || Location.mid(1, 2) != ":/"
                        || Location.contains(QChar::Null) || !catalog_.Stats()["content"].toObject().contains("folder")) { Flags |= Error; break; }
                    relocateContent(Client, Header, Location, Move);
                    continue;
                }
                if ((!Payload.isEmpty() && Payload != "rebuild") || !catalog_.RefreshContent(Payload == "rebuild")) Flags |= Error;
                break;
            case Message::GetConfig:
                if (!Payload.isEmpty()) Flags |= Error;
                else Response = QJsonDocument(config_.Value()).toJson(QJsonDocument::Compact);
                break;
            case Message::SetConfig: {
                const auto Previous = config_.Value();
                QByteArray Bytes = Payload;
                const auto Request = QJsonDocument::fromJson(Payload).object();
                const bool Merge = Request.value("merge") == true;
                if (Merge) {
                    const auto Problem = config_.ApplyEdits(Request.value("expected").toObject(), Request.value("config").toObject(), service_);
                    Response = QJsonDocument(QJsonObject{{"problem", Problem}, {"config", config_.Value()}}).toJson(QJsonDocument::Compact);
                    if (!Problem.isEmpty()) break;
                } else if (SetServiceConfig) {
                    const auto Object = QJsonDocument::fromJson(Payload).object();
                    if (!Object["expected"].isObject() || Object["expected"].toObject() != Previous || !Object["config"].isObject()) {
                        Flags |= Error; Response = "config-changed"; break;
                    }
                    Bytes = QJsonDocument(Object["config"].toObject()).toJson(QJsonDocument::Compact);
                }
                if (!Merge && !config_.ApplyEdits(Previous, QJsonDocument::fromJson(Bytes).object(), service_).isEmpty()) {
                    Flags |= Error; Response = "config";
                }
                else applyConfig(Previous);
                break;
            }
            case Message::Snippet: {
                if (service_) { Flags |= Error; Response = "access"; break; }
                auto Request = wire::DecodeSnippetRequest(Payload);
                if (!Request) { Flags |= Error; Response = "snippet"; break; }
                const auto Caller = service::QueryAccess::Capture(reinterpret_cast<HANDLE>(Client->socketDescriptor()));
                if (!Caller) { Flags |= Error; Response = "access"; break; }
                runRequest(Client, Header, [this, Caller, Batch = std::move(*Request)](const std::atomic_bool& Stop) -> std::optional<QByteArray> {
                    auto Phrase = Batch.phrase_;
                    const auto Boundary = content::TakeBoundary(Phrase);
                    const auto Plan = content::PlanQuery(Phrase, Boundary);
                    const auto Index = catalog_.Bodies();
                    if (!Index || Plan.text_.size() < 2 || Plan.text_.size() > wire::MaxSnippetPhrase || Stop) return {};
                    SnippetPage Page;
                    QList<std::pair<qsizetype, meta::FileKey>> Checked;
                    for (const auto& Target : Batch.files_) {
                        if (Stop) return {};
                        auto& Row = Page.rows_.emplaceBack();
                        const auto File = Caller->ReadableFile(Target.path_);
                        // 이름 색인 밖의 본문 전용 루트도 있다. ContentIndex가 실제 본문 스냅샷의 키와 경로를 검사한다.
                        if (!File || quint64(File->rev_.mtime_) != Target.modified_) continue;
                        Row = Index->Snippet(*File, Plan, Stop);
                        if (Row.hits_) Checked.emplaceBack(Page.rows_.size() - 1, *File);
                    }
                    // 긴 묶음 처리 중 앞 파일이 교체·이동되거나 권한이 회수되었으면 그 행만 비운다.
                    for (const auto& [At, File] : std::as_const(Checked)) {
                        if (Stop) return {};
                        if (!Caller->Allows(File)) Page.rows_[At] = {};
                    }
                    if (Stop || Index != catalog_.Bodies()) return {};
                    auto Bytes = wire::Encode(Page);
                    if (Bytes.isEmpty()) return {};
                    return Bytes;
                });
                continue;
            }
            case Message::PropsPage:
            case Message::Page:
            case Message::Query: {
                const auto Request = wire::DecodeRequest(Payload);
                const bool Props = Header.type_ == Message::PropsPage;
                if (!Request || (Request->match_ == "props") != Props
                    || (Props && ((features_.value(Client) & (propsWire::Search | propsWire::Page)) != (propsWire::Search | propsWire::Page)
                        || (!Request->revision_ && Request->offset_)))
                    || ((Props || Request->match_ == "syntax" || Request->sdkFlags_)
                        && !SearchExpression(Request->text_, Request->match_ == "everything", {}, Request->sdkFlags_).Valid())) { Flags |= Error; Response = "query"; break; }
                dispatchQuery(Client, Header, *Request);
                continue;
            }
            case Message::RelaySdk2:
                // 서비스 모드 SDK2 중계: 사용자 결정에 따라 실제 Everything처럼 호출자 권한으로 거르지 않는다.
                // 그래서 이 서비스가 띄운 evbridge만 보낼 수 있다. 다른 프로세스는 "access"로 거절한다.
                if (!relayAllowed(Client)) { Flags |= Error; Response = "access"; break; }
                runRequest(Client, Header, [this, Payload](const std::atomic_bool& Stop) -> std::optional<QByteArray> {
                    auto Bytes = compat::AnswerSdk2Relay(catalog_, Payload, Stop);
                    if (Bytes.isEmpty()) return {};
                    return Bytes;
                }, true);
                continue;
            case Message::PropsQuery: {
                const auto Batch = propsWire::Decode(Payload);
                if (!(features_.value(Client) & propsWire::Query) || !Batch) { Flags |= Error; break; }
                const auto Caller = service::QueryAccess::Capture(reinterpret_cast<HANDLE>(Client->socketDescriptor()));
                const auto Store = catalog_.Properties();
                if (!Caller || !Store) { Response = propsWire::Rescan; break; }
                const auto Files = std::make_shared<QList<meta::FileKey>>();
                runRequest(Client, Header, [Caller, Store, Batch, Files](const std::atomic_bool& Cancel) -> std::optional<QByteArray> {
                    QJsonArray Results;
                    qsizetype Bytes = 32;
                    for (const auto& Target : Batch->files_) {
                        if (Cancel) return {};
                        const auto File = Caller->ReadableFile(Target.path_);
                        if (!File || (!Target.fileId_.isEmpty() && (File->fileId_ != Target.fileId_
                            || File->volumeSerial_ != Target.volumeSerial_))) return propsWire::Rescan;
                        const auto Result = meta::ResultJson(Store->Properties(*File, Batch->fields_));
                        Bytes += propsWire::Json(Result).size() + 1;
                        if (Bytes > MaxPayload) return propsWire::Json({{"split", true}});
                        Results.append(Result);
                        Files->append(*File);
                    }
                    return propsWire::Json({{"results", Results}});
                }, false, [this, Store, Caller, Files] {
                    return Store == catalog_.Properties() && std::all_of(Files->cbegin(), Files->cend(),
                        [&](const auto& File) { return Caller->Allows(File); });
                });
                continue;
            }
            case Message::PropsSubscribe:
            case Message::Subscribe: {
                if (Header.type_ == Message::PropsSubscribe && !(features_.value(Client) & propsWire::Subscribe)) { Flags |= Error; break; }
                const auto Folder = QDir::cleanPath(QDir::fromNativeSeparators(QString::fromUtf8(Payload)));
                auto& Subs = subscriptions_[Client];
                if (Payload.size() > 131072 || Folder.contains(QChar::Null) || !QDir::isAbsolutePath(Folder)
                    || Subs.contains(Header.requestId_) || Subs.size() >= 16 || VolumeId(Folder).isEmpty()) { Flags |= Error; break; }
                if (!Payload.isValidUtf8() || !propsWire::LocalPath(Folder)) { Flags |= Error; break; }
                const auto Caller = service::QueryAccess::Capture(reinterpret_cast<HANDLE>(Client->socketDescriptor()));
                if (!Caller || !Caller->CanList(Folder)) { Response = propsWire::Rescan; break; }
                Subs.insert(Header.requestId_, {Folder, Header.type_, Caller});
                Flags = Partial; Response = R"({"subscribed":true})";
                break;
            }
            case Message::Unsubscribe: {
                QByteArrayView Data(Payload);
                quint32 Target;
                if (!wire::Take(Data, Target) || !Data.empty() || !subscriptions_[Client].contains(Target)) { Flags |= Error; break; }
                Client->write(Frame(subscriptions_[Client].take(Target).type_, Target, Final, {}));
                break;
            }
            case Message::Close:
            case Message::Cancel: {
                QByteArrayView Data(Payload);
                quint32 Target = 0;
                if (!wire::Take(Data, Target) || !Data.empty()) { Flags |= Error; break; }
                const auto Stop = pending_.value(Client).value(Target);
                if (Stop) *Stop = true;
                if (Header.type_ == Message::Close && cursors_.value(Client) && cursors_.value(Client)->id_ == Target)
                    closeCursor(Client);
                Response = Stop ? "found" : "finished";
                break;
            }
            case Message::Folder:
            case Message::FolderBatch: {
                QStringList Targets;
                if (Header.type_ == Message::Folder) {
                    const auto Path = QDir::fromNativeSeparators(QString::fromUtf8(Payload));
                    if (!QDir::isAbsolutePath(Path) || Path.contains(QChar::Null)) { Flags |= Error; break; }
                    Targets.append(QDir::cleanPath(Path));
                } else {
                    QByteArrayView Remaining(Payload);
                    quint32 Count = 0;
                    QString Parent;
                    if (!wire::TakeText(Remaining, Parent) || !QDir::isAbsolutePath(Parent) || !wire::Take(Remaining, Count) || Count > 256) { Flags |= Error; break; }
                    for (quint32 I = 0; I < Count; ++I) {
                        QString Name;
                        if (!wire::TakeText(Remaining, Name) || Name.isEmpty() || Name == "." || Name == ".." || Name.contains('/') || Name.contains(QChar(92)) || Name.contains(':')) {
                            Flags |= Error; break;
                        }
                        Targets.append(QDir(Parent).filePath(Name));
                    }
                    if (!Remaining.empty() || (Flags & Error)) { Flags |= Error; break; }
                }
                const auto Caller = service_ ? service::QueryAccess::Capture(reinterpret_cast<HANDLE>(Client->socketDescriptor())) : nullptr;
                if (service_ && !Caller) { Flags |= Error; break; }
                runRequest(Client, Header, [this, Targets, Caller, Batch = Header.type_ == Message::FolderBatch](const std::atomic_bool& Stop) -> std::optional<QByteArray> {
                    QByteArray Bytes;
                    for (const auto& Path : Targets) {
                        if (Stop) return {};
                        const auto Size = Caller ? IndexedPathValue(catalog_, Path, false, Caller, Stop) : catalog_.Folder(Path);
                        if (Batch) wire::Append(Bytes, quint8(Size.has_value()));
                        else if (!Size) return {};
                        if (Size) wire::Append(Bytes, *Size);
                    }
                    return Bytes;
                });
                continue;
            }
            case Message::Ping:
                break;
            case Message::Shutdown:
                Stop = Payload.isEmpty();
                break;
            default:
                Flags |= Error;
                Response = "unsupported";
                break;
            }
            if ((Header.type_ == Message::Ping || Header.type_ == Message::Stats || Header.type_ == Message::Shutdown) && !Payload.isEmpty()) { Flags |= Error; Response = "payload"; }
            const auto Bytes = Frame(Header.type_, Header.requestId_, Flags, Response);
            if (Client->write(Bytes) != Bytes.size()) { Client->abort(); return; }
            Client->flush();
            if (Stop) {
                close();
                Client->disconnectFromServer();
                QTimer::singleShot(0, qApp, &QCoreApplication::quit);
                return;
            }
        }
    }
}
