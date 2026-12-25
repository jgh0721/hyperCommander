#pragma once

/// 고유 라이브러리
#include "UniqueLibs/remote/indexPipe.hpp"
#include "UniqueLibs/remote/indexTags.hpp"
#include "UniqueLibs/remote/peer/index/index.hpp"
#include "UniqueLibs/ProductDefaults_Indexer.hpp"
#include "UniqueLibs/indexSearchSession.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QProcess>
#include <QLocalServer>
#include "mergeChecks.hpp"

namespace hc::remote::test
{
// A private test pipe advertises service mode. It deliberately returns an
// unrestricted total and a forbidden path even for a scoped query.
inline int serviceMode(const peer::Principal& Who, const std::shared_ptr<peer::policy::Authority>& Auth,
    const QString& Allowed, const QString& Hidden)
{
    using namespace hc::index;
    const auto Pipe = "hc-service-test-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSemaphore Listening;
    std::atomic<int> Queries = 0;
    std::jthread Server([&](std::stop_token Stop) {
        QLocalServer Local;
        Local.setSocketOptions(QLocalServer::UserAccessOption);
        if (!Local.listen(Pipe)) return;
        Listening.release();
        while (!Stop.stop_requested()) {
            if (!Local.waitForNewConnection(100)) continue;
            std::unique_ptr<QLocalSocket> S(Local.nextPendingConnection());
            if (!S) return;
            while (!Stop.stop_requested()) {
                if (!S->bytesAvailable() && !S->waitForReadyRead(100)) break;
                if (S->bytesAvailable() < sizeof(FrameHeader)) return;
                FrameHeader Header{};
                S->read(reinterpret_cast<char*>(&Header), sizeof Header);
                if (!ValidRequest(Header)) return;
                auto Input = S->read(Header.length_);
                QByteArray Body;
                if (Header.type_ == Message::Hello) {
                    Body = propsWire::Json({{"version", 1}, {"mode", "service"}, {"searchVersion", 1},
                        {"features", 15}, {"propsVersion", 1}});
                } else if (Header.type_ == Message::Stats) {
                    Body = propsWire::Json({{"mode", "service"}, {"entries", 12345},
                        {"volumes", QJsonArray{QJsonObject{{"root", Allowed}, {"state", "catching-up"}},
                            QJsonObject{{"root", Hidden}, {"state", "ready"}}}}});
                } else {
                    auto Q = wire::DecodeRequest(Input);
                    if (Header.type_ != Message::Query || !Q || Q->scope_ != Allowed) return;
                    ++Queries;
                    Body = wire::Encode(SearchPage{2, {{Allowed + "/needle-0.txt", 1, 2, 0},
                        {Hidden + "/needle-1.txt", 1, 2, 0}}, 1});
                }
                S->write(hc::index::Frame(Header.type_, Header.requestId_, Final, Body));
                S->flush();
                if (S->bytesToWrite()) S->waitForBytesWritten(500);
            }
        }
    });
    CHECK(Listening.tryAcquire(1, 3000));
    peer::Options O;
    peer::EnableIndex(O, [Auth](const auto&) { return Auth; }, Pipe);
    auto Call = [&](Message Type, QByteArray Body = {}) {
        const auto Op = Type == Message::Snippet ? "index.snippet" :
            (Type == Message::PropsPage || Type == Message::PropsQuery) ? "index.tags" : "index.query";
        Request R{Op, {}, 7, 3000, {{1, QByteArray(16, 'k')}, {2, int(Type)}, {3, 1}, {4, Body}}};
        return O.execute_(Who, "hc-index-v1", {Kind::Request, 1, 0, 0, Encode(R.Fields())}, {}, {}).Fields().value(1).toByteArray();
    };
    const auto Info = Call(Message::Stats);
    CHECK(Info.contains("catching-up") && !Info.contains("secret") && !Info.contains("12345"));
    CHECK(Call(Message::Hello, propsWire::Hello()).contains("index.service"));
    CHECK(Call(Message::PropsQuery) == "index.service");
    CHECK(Call(Message::PropsPage, wire::Encode(SearchRequest{"needle", "props"})) == "index.service");
    CHECK(Call(Message::Snippet) == "index.service");
    CHECK(Call(Message::Query, wire::Encode(SearchRequest{"report", "content"})) == "index.service");
    auto Page = wire::DecodePage(Call(Message::Query, wire::Encode(SearchRequest{"needle", "contains"})));
    CHECK(Page && Page->total_ == 1 && Page->rows_.size() == 1 && !Page->rows_.first().path_.contains("secret"));
    CHECK(Queries == 1);
    return 0;
}

inline int indexChecks(const std::shared_ptr<Client>& Control, const QString& Pc, const QString& Config,
    const QString& Pipe, const QString& Root, const QString& Allowed, const std::shared_ptr<peer::policy::Authority>& Auth,
    peer::Options& O, const peer::Principal& Who, bool Merge)
{
    using namespace hc::index;
    const auto Hidden = Root + "/secret";
    CHECK(QDir().mkdir(Hidden));
    QStringList Paths;
    for (const auto& Folder : {Allowed, Hidden}) {
        for (int I = 0; I < 4; ++I) {
            QFile F(Folder + QString("/needle-%1.txt").arg(I));
            CHECK(F.open(QIODevice::WriteOnly | QIODevice::NewOnly));
            CHECK(F.write(Folder == Allowed ? "report fixture example" : "report classified") > 0);
            if (Folder == Allowed) Paths << F.fileName();
        }
    }
    CHECK(!serviceMode(Who, Auth, Allowed, Hidden));
    for (int I = 0; I < 1001; ++I) {
        QFile F(Allowed + QString("/extra%1.dat").arg(I));
        CHECK(F.open(QIODevice::WriteOnly | QIODevice::NewOnly) && F.write("x") == 1);
    }
    for (int I = 0; I < 1000; ++I) {
        const auto Folder = Allowed + QString("/folder%1").arg(I);
        CHECK(QDir().mkdir(Folder));
        QFile F(Folder + "/different.dat");
        CHECK(F.open(QIODevice::WriteOnly | QIODevice::NewOnly) && F.write("x") == 1);
    }
    auto Settings = DefaultIndexerConfig();
    auto Content = Settings["content"].toObject();
    Content["enabled"] = true;
    Content["roots"] = QJsonArray{Root};
    Content["exclude"] = QJsonArray{};
    Settings["content"] = Content;
    QFile File(Config + "/index.json");
    CHECK(File.open(QIODevice::WriteOnly) && File.write(propsWire::Json(Settings)) > 0);
    File.close();
    QProcess Daemon;
    Daemon.start(QCoreApplication::applicationDirPath() + "/hc-indexd.exe", {"user", "--root", Root,
        "--data", Config + "/isolated", "--config", File.fileName(), "--pipe", Pipe});
    CHECK(Daemon.waitForStarted());
    IndexClient Direct(Pipe);
    auto Cleanup = qScopeGuard([&] {
        if (Daemon.state() == QProcess::Running) {
            Direct.Request(Message::Shutdown, {}, 3000);
            Daemon.waitForFinished(5000);
        }
    });
    auto Page = [](const IndexClient& C, IndexClient::Connection& Session, SearchRequest Q) {
        auto Reply = C.Request(Session, Q.match_ == "props" ? Message::PropsPage : Q.offset_ ? Message::Page : Message::Query,
            wire::Encode(Q), 5000);
        return Reply ? wire::DecodePage(*Reply).value_or(SearchPage{}) : SearchPage{};
    };
    SearchRequest Q{"needle", "contains", Allowed};
    IndexClient::Connection Local, Session;
    QDeadlineTimer Limit(15000);
    while (!Limit.hasExpired() && Page(Direct, Local, Q).total_ != 4) Sleep(50);
    auto Expected = Page(Direct, Local, Q);
    if (Expected.total_ != 4) qWarning() << "daemon" << Daemon.state() << Daemon.readAllStandardError() << Direct.Request(Message::Stats).value_or("");
    CHECK(Expected.total_ == 4);
    Q.scope_.clear();
    CHECK(Page(Direct, Local, Q).total_ == 8);
    auto Name = OpenIndexPipe(Control, Config, Pc);
    // Another program sees the link of this one. Asking for a scope without a broker does not start one.
    CHECK(ConnectedComputers(Root).isEmpty());
    QDeadlineTimer Seen(5000);
    while (!Seen.hasExpired() && ConnectedComputers(Config) != QStringList{Pc}) Sleep(20);
    CHECK(ConnectedComputers(Config) == QStringList{Pc});
    CHECK(Name && OpenIndexPipe(Control, Config, Pc) == Name);
    CHECK(!OpenIndexPipe(Control, Root, Pc));
    if (Merge) return mergeChecks(Control, Pc, Config, Pipe, Allowed);
    IndexClient Via(*Name);
    CHECK(Via.Request(Message::Ping, {}, 3000));
    auto Stats = Via.Request(Message::Stats, {}, 3000);
    if (Stats) qInfo() << "public stats" << *Stats;
    CHECK(Stats && Stats->contains(Allowed.toUtf8()) && !Stats->contains("secret") && !Stats->contains("residentBytes")
        && !Stats->contains("entries") && !Stats->contains("progress"));
    auto Caps = Via.NegotiateSearch(Session);
    CHECK(Caps && !Caps->service_ && !(Caps->props_ & propsWire::Subscribe));
    for (const auto* Term : {"extra", "different.dat"}) {
        QElapsedTimer Timer;
        Timer.start();
        auto Native = Page(Direct, Local, {Term, "contains", Allowed});
        auto LocalUs = Timer.nsecsElapsed() / 1000;
        Timer.restart();
        auto Relay = Page(Via, Session, {Term, "contains", Allowed});
        qInfo() << Term << "1000 rows us direct" << LocalUs << "relay" << Timer.nsecsElapsed() / 1000;
        CHECK(Native.rows_.size() == 1000 && Relay.rows_.size() == 1000);
    }
    Q.limit_ = 2;
    auto First = Page(Via, Session, Q);
    CHECK(First.rows_.size() == 2 && !First.approximate_ && First.total_ == 4);
    Q.offset_ = 2;
    Q.revision_ = First.revision_;
    IndexClient::Connection Other;
    CHECK(!Page(Via, Other, Q).revision_);
    auto Last = Page(Via, Session, Q);
    CHECK(Last.total_ == 4 && !Last.approximate_ && Last.rows_.size() == 2);
    Last.rows_ = First.rows_ + Last.rows_;
    Last.revision_ = Expected.revision_;
    CHECK(wire::Encode(Last) == wire::Encode(Expected));
    QByteArray Target;
    wire::Append(Target, quint32(Q.revision_));
    CHECK(!Via.Request(Other, Message::Cancel, Target, 1000));
    CHECK(Via.Request(Session, Message::Cancel, Target, 1000));
    CHECK(!Page(Via, Session, Q).revision_);
    Q = {"needle", "contains", Hidden};
    auto None = Page(Via, Session, Q);
    CHECK(None.revision_ && !None.total_ && None.rows_.empty());
    CHECK(Via.Request(Session, Message::Close, Target, 1000));
    Q.scope_ = Root;
    auto Good = ReadIndexPage(Session, Q, {}, Via);
    CHECK(Good.page_ && Good.page_->total_ == 4);
    // Every enum member outside the allowlist, and arbitrary future values,
    // is also checked directly at B, independently of the local proxy.
    for (int I = 1; I <= int(Message::Snippet) + 1; ++I) {
        switch (Message(I)) {
        case Message::Hello: case Message::Ping: case Message::Stats: case Message::Query:
        case Message::Page: case Message::PropsPage: case Message::PropsQuery: case Message::Snippet:
        case Message::Cancel: case Message::Close: continue;
        default: break;
        }
        Request Ask{"index.query", {}, 7, 3000, {{1, QByteArray(16, 'T')}, {2, I}, {3, 1}, {4, QByteArray{}}}};
        auto Reply = O.execute_(Who, "hc-index-v1", {Kind::Request, 1, 0, 0, Encode(Ask.Fields())}, {}, {});
        CHECK(Reply.kind_ == Kind::Error);
        CHECK(!Via.Request(Message(I), {}, 2000));
    }
    CHECK(Direct.Request(Message::Ping, {}, 1000));
    auto Denied = Hidden + "/needle-0.txt";
    auto Props = [](const QString& Path) {
        meta::FileKey File;
        File.path_ = Path;
        return propsWire::Encode({{File}, {"tag.title"}});
    };
    CHECK(!Via.Request(Message::PropsQuery, Props(Denied), 2000));
    const auto Link = Allowed + "/outside";
    CHECK(!hc::links::Create(Hidden, Link, hc::links::Kind::Junction));
    auto RemoveLink = qScopeGuard([&] { RemoveDirectoryW(QDir::toNativeSeparators(Link).toStdWString().c_str()); });
    CHECK(!Via.Request(Message::PropsQuery, Props(Link + "/needle-0.txt"), 2000));
    CHECK(!Via.Request(Message::Snippet, wire::Encode(SnippetRequest{"report", {{Link + "/needle-0.txt", 0}}}), 2000));
    CHECK(!Via.Request(Message::Snippet, wire::Encode(SnippetRequest{"report", {{Denied, 0}}}), 2000));
    CHECK(Via.NegotiateSearch(Session) && Direct.NegotiateSearch(Local));
    auto LocalTags = Direct.Request(Local, Message::PropsQuery, Props(Paths[0]), 3000);
    auto Tags = Via.Request(Session, Message::PropsQuery, Props(Paths[0]), 3000);
    CHECK(LocalTags && Tags && !Tags->contains("secret"));
    qInfo() << "tag results" << QJsonDocument::fromJson(*Tags).object()["results"].toArray().size();
    CHECK(IndexTags(*Name, {Denied}, {"tag.title"}, {}).isEmpty());
    CHECK(IndexTags(*Name, Paths, {"tag.title"}, {}).size() == Paths.size());
    CHECK(QJsonDocument::fromJson(*Tags).object()["results"].toArray().size() ==
        QJsonDocument::fromJson(*LocalTags).object()["results"].toArray().size());
    Q = {"needle", "props", Allowed};
    auto PropsPage = Page(Via, Session, Q);
    CHECK(PropsPage.revision_ && PropsPage.total_ <= 4);
    Q = {"report", "content", Allowed};
    Limit = QDeadlineTimer(12000);
    while (!Limit.hasExpired() && Page(Direct, Local, Q).rows_.empty()) Sleep(100);
    auto ContentPage = Page(Direct, Local, Q);
    CHECK(!ContentPage.rows_.empty());
    auto ContentVia = Page(Via, Session, Q);
    CHECK(ContentVia.rows_.size() == ContentPage.rows_.size());
    auto Row = ContentPage.rows_.first();
    auto Body = wire::Encode(SnippetRequest{"report", {{Row.path_, Row.modified_}}});
    auto Snippet = Direct.Request(Message::Snippet, Body, 3000);
    CHECK(Snippet && Snippet->contains("fixture") && Via.Request(Message::Snippet, Body, 3000) == Snippet);
    QList<qint64> A, B;
    for (int I = 0; I < 21; ++I) {
        Q = {"needle", "contains", Allowed};
        QElapsedTimer Time;
        Time.start();
        auto Native = Page(Direct, Local, Q);
        A << Time.nsecsElapsed();
        Q.scope_.clear();
        Time.restart();
        auto Relayed = Page(Via, Session, Q);
        B << Time.nsecsElapsed();
        CHECK(Native.total_ == 4 && Relayed.total_ == Native.total_);
        Relayed.revision_ = Native.revision_;
        CHECK(wire::Encode(Relayed) == wire::Encode(Native));
    }
    std::sort(A.begin(), A.end());
    std::sort(B.begin(), B.end());
    qInfo() << "median us (21) direct" << A[10]/1000 << "relay" << B[10]/1000;
    Q = {"extra", "contains", Allowed};
    auto Many = Page(Direct, Local, Q);
    auto ManyVia = Page(Via, Session, Q);
    CHECK(Many.total_ == 1001 && ManyVia.rows_.size() == 1000 && !ManyVia.approximate_ && ManyVia.total_ == 1001);
    CHECK(ManyVia.rows_.first().path_ == Many.rows_.first().path_ && ManyVia.rows_.last().path_ == Many.rows_.last().path_);
    Q.offset_ = 1000;
    Q.revision_ = ManyVia.revision_;
    auto Final = Page(Via, Session, Q);
    CHECK(Final.total_ == 1001 && !Final.approximate_ && Final.rows_.size() == 1 && Final.rows_.first().path_.endsWith("extra1000.dat"));
    qInfo() << "verified rows" << Final.total_;
    Q = {"needle", "contains", Allowed, 0, 2};
    auto Pending = Page(Via, Session, Q);
    CHECK(Pending.revision_);
    Q.offset_ = 2;
    Q.revision_ = Pending.revision_;
    Auth->Revoke();
    CHECK(!Page(Via, Session, Q).revision_ && !Via.Request(Message::Stats, {}, 2000));
    CHECK(Control->Wait(Control->Submit({"close", Pc})).kind_ == Kind::Response);
    CHECK(!Via.Request(Message::Ping, {}, 1000));
    return 0;
}
}
