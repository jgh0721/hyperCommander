#include "stdafx.h"
#include "index.hpp"

/// 고유 라이브러리
#include "UniqueLibs/indexClient.hpp"
#include "HyperIndexer/query/nameOrder.hpp"
/// 플랫폼/프레임워크 헤더파일
#include <QScopeGuard>
#include <QSet>

namespace hc::remote::peer
{
namespace
{
using namespace hc::index;
constexpr int ReadFeatures = propsWire::Page | propsWire::Query | propsWire::Search;
constexpr int PayloadLimit = MaxBody - 1024;

bool contains(const QString& Root, const QString& Name)
{
    return !Root.compare(Name, Qt::CaseInsensitive) || Name.startsWith(Root.endsWith('/') ? Root : Root + '/', Qt::CaseInsensitive);
}

struct Access
{
    policy::Authority& auth_;
    const Principal& caller_;
    std::stop_token stop_;
    QMap<int, QString> roots_;

    bool Active() const { return !stop_.stop_requested() && auth_.Allows(caller_, policy::Right::Read); }

    std::optional<policy::Resolved> Open(const QString& Name, bool File = false) const
    {
        if (!propsWire::LocalPath(Name) || !Active()) return {};
        for (auto I = roots_.cbegin(); I != roots_.cend(); ++I) {
            if (!contains(*I, Name)) continue;
            auto Parts = Name.mid(I->size()).split('/', Qt::SkipEmptyParts);
            auto Item = auth_.Resolve(caller_, Path{I.key(), Parts}, File ? policy::Intent::Read : policy::Intent::Inspect);
            if (!Item || Item->stop_.stop_requested() || (File && Item->directory_)) return {};
            // The index stores a path, not a link target. Refuse aliases even
            // when the destination happens to be another authorized root.
            if (Item->actual_.compare("\\\\?\\" + QDir::toNativeSeparators(Name), Qt::CaseInsensitive)) return {};
            return Item;
        }
        return {};
    }

    QStringList Scopes(const QString& Requested) const
    {
        const auto Name = QDir::fromNativeSeparators(Requested);
        if (!Name.isEmpty() && !propsWire::LocalPath(Name)) return {};
        QStringList Result;
        for (const auto& Root : roots_) {
            const auto Part = Name.isEmpty() || contains(Name, Root) ? Root : contains(Root, Name) ? Name : QString{};
            if (Part.isEmpty() || std::any_of(Result.cbegin(), Result.cend(), [&](const auto& R) { return contains(R, Part); })) continue;
            auto Item = Open(Part);
            if (!Item || !Item->directory_) continue;
            Result.removeIf([&](const auto& R) { return contains(Part, R); });
            Result << Part;
        }
        return Result;
    }
};

QByteArray status(const QJsonObject& Stats, const Access& Filter)
{
    const auto Mode = Stats["mode"].toString();
    if (Mode != "user" && Mode != "service") return {};
    QJsonArray Volumes;
    for (const auto& V : Stats["volumes"].toArray()) {
        auto Volume = V.toObject();
        auto Root = QDir::fromNativeSeparators(Volume["root"].toString());
        if (!propsWire::LocalPath(Root)) continue;
        auto State = Volume["state"].toString();
        if (!QStringList{"ready", "stale", "building", "catching-up", "offline"}.contains(State)) State = "unavailable";
        for (const auto& Part : Filter.Scopes(Root))
            Volumes.append(QJsonObject{{"root", Part}, {"state", State}});
    }
    auto Content = Stats["content"].toObject()["state"].toString();
    if (Mode == "service" || Volumes.empty() || (Content != "ready" && Content != "building")) Content = "disabled";
    QJsonObject Clean{{"mode", Mode}, {"volumes", Volumes}, {"content", QJsonObject{{"state", Content}}}};
    if (Mode == "service") Clean["reason"] = "index.service";
    return propsWire::Json(Clean);
}

// The indexer never descends into reparse points. Validate each distinct
// directory once per reply against the authorized scope handle. Snippets
// and tags still validate the file itself on both sides of their query.
struct Parents
{
    const Access& filter_;
    QHash<QString, std::shared_ptr<policy::Resolved>> scopes_;
    QHash<QString, bool> checked_;

    bool Accept(const QString& Scope, const QString& Name)
    {
        if (!propsWire::LocalPath(Name) || !contains(Scope, Name)) return false;
        if (Name == Scope) return bool(filter_.Open(Name));
        const auto Slash = Name.lastIndexOf('/');
        if (!paths::component(Name.mid(Slash + 1), true)) return false;
        auto Parent = Name.left(std::max<qsizetype>(3, Slash));
        if (!contains(Scope, Parent)) return false;
        if (auto It = checked_.constFind(Parent); It != checked_.cend()) return *It;
        auto& Root = scopes_[Scope];
        if (!Root) {
            auto Item = filter_.Open(Scope);
            if (!Item || !Item->directory_) return false;
            Root = std::make_shared<policy::Resolved>(std::move(*Item));
        }
        auto H = Root->object_;
        Handle Directory;
        for (const auto& Part : Parent.mid(Scope.size()).split('/', Qt::SkipEmptyParts)) {
            Directory = paths::relative(H, Part, FILE_TRAVERSE, true, false, nullptr, true, false, true);
            if (!Directory || paths::identity(Directory.value_, nullptr, true).isEmpty()) {
                checked_.insert(Parent, false);
                return false;
            }
            H = Directory.value_;
        }
        checked_.insert(Parent, true);
        return true;
    }
};

struct Source
{
    QString scope_;
    IndexClient::Connection connection_;
    SearchPage page_;
    quint32 offset_ = 0, skipped_ = 0;
    bool done_ = false;
};

struct Cursor
{
    std::mutex mutex_;
    SearchRequest original_;
    quint32 id_ = 0, sent_ = 0;
    std::vector<std::unique_ptr<Source>> sources_;
    std::stop_source cancel_;
    QDeadlineTimer expires_{300000};

    bool fill(Source& S, const IndexClient& Client, Parents& Cache)
    {
        const auto& Filter = Cache.filter_;
        while (Filter.Active()) {
            while (!S.page_.rows_.empty()) {
                const auto& Path = S.page_.rows_.front().path_;
                if (Cache.Accept(S.scope_, Path)) return true;
                ++S.skipped_;
                S.page_.rows_.removeFirst();
            }
            if (S.done_) return true;
            auto Q = original_;
            Q.scope_ = S.scope_;
            Q.offset_ = S.offset_;
            Q.revision_ = S.page_.revision_;
            Q.limit_ = original_.limit_;
            auto Kind = Q.match_ == "props" ? Message::PropsPage : Q.revision_ ? Message::Page : Message::Query;
            if (!Q.revision_) {
                auto Caps = Client.NegotiateSearch(S.connection_, Filter.stop_);
                if (!Caps || (Caps->service_ && (Kind == Message::PropsPage || Q.match_ == "content"))) return false;
            }
            auto Bytes = Client.Request(S.connection_, Kind, wire::Encode(Q), 28000, Filter.stop_);
            auto Page = Bytes ? wire::DecodePage(*Bytes) : std::nullopt;
            if (!Page || !Page->revision_ || (Q.revision_ && Page->revision_ != Q.revision_)
                || Page->rows_.size() > UINT32_MAX - S.offset_) return false;
            S.offset_ += quint32(Page->rows_.size());
            if (Page->total_ < S.offset_) return false;
            S.done_ = !Page->approximate_ && S.offset_ >= Page->total_;
            if (Page->rows_.isEmpty() && !S.done_) return false;
            S.page_ = std::move(*Page);
        }
        return false;
    }

    QByteArray Read(const SearchRequest& Q, const IndexClient& Client, const Access& Filter)
    {
        auto Check = Q;
        Check.limit_ = original_.limit_;
        Check.revision_ = Check.offset_ = 0;
        if (wire::Encode(Check) != wire::Encode(original_) || Q.offset_ != sent_
            || (Q.revision_ && Q.revision_ != id_)) return {};
        Parents Cache{Filter};
        SearchPage Out;
        Out.revision_ = id_;
        qsizetype Bytes = 21;
        for (;;) {
            Source* Next = nullptr;
            for (auto& S : sources_) {
                if (!fill(*S, Client, Cache)) return {};
                if (S->page_.rows_.empty()) continue;
                if (!Next) Next = S.get();
                else {
                    auto& A = S->page_.rows_.front();
                    auto& B = Next->page_.rows_.front();
                    if (Q.descending_ ? order::Less(B, A, Q.sort_) : order::Less(A, B, Q.sort_)) Next = S.get();
                }
            }
            if (!Next) break;
            Bytes += 24 + Next->page_.rows_.front().path_.toUtf8().size();
            if (Out.rows_.size() == Q.limit_ || Bytes > PayloadLimit) break;
            Out.rows_.append(Next->page_.rows_.takeFirst());
        }
        if (Out.rows_.size() > UINT32_MAX - sent_) return {};
        // Each source is a disjoint, already restricted native query.
        for (const auto& S : sources_) {
            auto Total = S->page_.total_ - S->skipped_;
            if (Total > UINT64_MAX - Out.total_) return {};
            Out.total_ += Total;
            Out.approximate_ |= S->page_.approximate_;
        }
        sent_ += quint32(Out.rows_.size());
        return wire::Encode(Out);
    }
};

QByteArray snippets(const IndexClient& Client, IndexClient::Connection& Session, const Access& Filter, const QByteArray& Body)
{
    auto Batch = wire::DecodeSnippetRequest(Body);
    if (!Batch) return {};
    std::vector<QByteArray> Keys;
    for (const auto& File : std::as_const(Batch->files_)) {
        auto Item = Filter.Open(File.path_, true);
        if (!Item) return {};
        Keys.push_back(Item->Expected());
    }
    auto Reply = Client.Request(Session, Message::Snippet, wire::Encode(*Batch), 10000, Filter.stop_);
    auto Page = Reply ? wire::DecodeSnippetPage(*Reply) : std::nullopt;
    if (!Page || Page->rows_.size() != Batch->files_.size()) return {};
    for (qsizetype I = 0; I < Page->rows_.size(); ++I) {
        auto Item = Filter.Open(Batch->files_[I].path_, true);
        if (!Item || Item->Expected() != Keys[I]) return {};
    }
    return wire::Encode(*Page);
}

QByteArray tags(const IndexClient& Client, IndexClient::Connection& Session, const Access& Filter, const QByteArray& Body)
{
    auto Batch = propsWire::Decode(Body);
    if (!Batch) return {};
    std::vector<QByteArray> Keys;
    for (const auto& File : std::as_const(Batch->files_)) {
        auto Item = Filter.Open(File.path_, true);
        if (!Item) return {};
        Keys.push_back(Item->Expected());
    }
    auto Reply = Client.Request(Session, Message::PropsQuery, propsWire::Encode(*Batch), 5000, Filter.stop_);
    if (!Reply) return {};
    auto Object = QJsonDocument::fromJson(*Reply).object();
    if (Object["split"].toBool() || Reply->size() > PayloadLimit) return propsWire::Json({{"split", true}});
    if (Object["rescan"].toBool()) return propsWire::Rescan;
    auto Rows = Object["results"].toArray();
    if (Rows.size() != Batch->files_.size()) return {};
    QJsonArray Values;
    for (qsizetype I = 0; I < Rows.size(); ++I) {
        auto Row = meta::ParseResult(propsWire::Json(Rows[I].toObject()));
        auto Item = Filter.Open(Batch->files_[I].path_, true);
        if (!Row || !Item || Item->Expected() != Keys[I] || Row->key_.path_ != Batch->files_[I].path_) return {};
        Row->fields_.removeIf([&](auto It) { return !Batch->fields_.contains(It.key()); });
        Row->errorCode_.clear();
        Values.append(meta::ResultJson(*Row));
    }
    return propsWire::Json({{"results", Values}});
}

struct Relay
{
    IndexAuthority find_;
    QString pipe_;
    std::mutex mutex_;
    QHash<QByteArray, std::shared_ptr<Cursor>> cursors_;

    void Drop(const QByteArray& Session)
    {
        std::lock_guard Guard(mutex_);
        cursors_.removeIf([&](auto I) {
            if (!I.key().startsWith(Session)) return false;
            I.value()->cancel_.request_stop();
            return true;
        });
    }

    QByteArray query(const IndexClient& Client, Access Filter, const QByteArray& Key, quint32 Id, const SearchRequest& Q)
    {
        std::shared_ptr<Cursor> Current;
        {
            std::lock_guard Guard(mutex_);
            cursors_.removeIf([](auto I) { return I.value()->expires_.hasExpired(); });
            Current = cursors_.value(Key);
            if (!Q.revision_) {
                if (Q.offset_ || (!Current && cursors_.size() >= 32)) return {};
                if (Current) Current->cancel_.request_stop();
                Current = std::make_shared<Cursor>();
                Current->original_ = Q;
                Current->id_ = Id;
                cursors_.insert(Key, Current);
            }
            if (!Current) return {};
            Current->expires_ = QDeadlineTimer(300000);
        }
        std::unique_lock Lock(Current->mutex_, std::try_to_lock);
        if (!Lock) return {};
        std::stop_callback Interrupt(Filter.stop_, [&] { Current->cancel_.request_stop(); });
        Filter.stop_ = Current->cancel_.get_token();
        if (!Q.revision_) {
            for (auto& Part : Filter.Scopes(Q.scope_)) {
                auto& S = Current->sources_.emplace_back(std::make_unique<Source>());
                S->scope_ = Part;
            }
        }
        auto Bytes = Current->Read(Q, Client, Filter);
        if (!Filter.Active()) Bytes.clear();
        if (Bytes.isEmpty()) {
            std::lock_guard Guard(mutex_);
            if (cursors_.value(Key) == Current) cursors_.remove(Key);
        }
        return Bytes;
    }

    remote::Frame Run(const Principal& Who, const Request& R, quint64 Number, std::stop_token Stop)
    {
        auto Deny = [&] { return remote::Frame{Kind::Error, Number, 0, 0, Encode(policy::FileError(0).Fields())}; };
        auto Auth = find_(Who);
        if (!Auth || !Auth->Allows(Who, policy::Right::Read) || Stop.stop_requested()) return Deny();
        Access Filter{*Auth, Who, Stop, Auth->Locations(Who)};
        auto Token = R.args_.value(1).toByteArray();
        auto Code = R.args_.value(2).toInteger();
        auto Id = R.args_.value(3).toInteger();
        auto Body = R.args_.value(4).toByteArray();
        if (Token.size() != 16 || Code < 1 || Code > UINT16_MAX || Id < 1 || Id > UINT32_MAX
            || R.args_ != QCborMap{{1, Token}, {2, Code}, {3, Id}, {4, Body}} || Body.size() > PayloadLimit) return Deny();
        const auto Type = Message(Code);
        // This is the entire remote allowlist. In particular there is no
        // generic passthrough to the more privileged local index protocol.
        switch (Type) {
        case Message::Hello:
        case Message::Stats:
        case Message::Ping:
        case Message::Query:
        case Message::Page:
        case Message::Cancel:
        case Message::Close:
            if (R.op_ != "index.query") return Deny();
            break;
        case Message::Snippet:
            if (R.op_ != "index.snippet") return Deny();
            break;
        case Message::PropsPage:
        case Message::PropsQuery:
            if (R.op_ != "index.tags") return Deny();
            break;
        default: return Deny();
        }
        auto Key = Who.session_ + Token;
        auto Send = [&](const QByteArray& Out, bool Failed = false) {
            if (Out.size() > PayloadLimit || !Filter.Active()) return Deny();
            return remote::Frame{Kind::Response, Number, 0, 0, Encode({{1, Out}, {2, Failed}})};
        };
        if (Type == Message::Close || Type == Message::Cancel) {
            QByteArrayView Data(Body);
            quint32 Target{};
            if (!wire::Take(Data, Target) || !Data.empty()) return Deny();
            std::lock_guard Guard(mutex_);
            auto Current = cursors_.value(Key);
            if (!Current || Target != Current->id_) return Deny();
            Current->cancel_.request_stop();
            cursors_.remove(Key);
            return Send("found");
        }
        IndexClient Client(pipe_.isEmpty() ? SelectedPipeName() : pipe_);
        if (Type == Message::Ping || Type == Message::Stats) {
            if (!Body.isEmpty()) return Deny();
            auto Reply = Client.Request(Type, {}, 2000, Stop);
            if (!Reply) return Deny();
            if (Type == Message::Ping) return Send({});
            auto Info = status(QJsonDocument::fromJson(*Reply).object(), Filter);
            return Info.isEmpty() ? Deny() : Send(Info);
        }
        IndexClient::Connection Session;
        auto Caps = Client.NegotiateSearch(Session, Stop);
        if (!Caps) return Deny();
        if (Type == Message::Hello) {
            auto Hello = QJsonDocument::fromJson(Body).object();
            if (Hello["version"].toInt() != ProtocolVersion) return Deny();
            int Bits = Caps->service_ ? 0 : propsWire::Negotiated(Hello) & Caps->props_ & ReadFeatures;
            QJsonObject Result{{"version", int(ProtocolVersion)}, {"mode", Caps->service_ ? "service" : "user"},
                {"searchVersion", SearchVersion}, {"queryOptions", int(Caps->options_)}, {"snippet", !Caps->service_ && Caps->snippet_},
                {"propsVersion", propsWire::Version}, {"features", Bits}};
            if (Caps->service_) Result["reason"] = "index.service";
            return Send(propsWire::Json(Result));
        }
        QByteArray Out;
        if (Type == Message::Snippet || Type == Message::PropsQuery) {
            if (Caps->service_) return Send("index.service", true);
            Out = Type == Message::Snippet ? snippets(Client, Session, Filter, Body) : tags(Client, Session, Filter, Body);
        } else {
            auto Q = wire::DecodeRequest(Body);
            if (!Q || ((Type == Message::PropsPage) != (Q->match_ == "props"))
                || (Type == Message::Query && Q->revision_) || (Type == Message::Page && !Q->revision_)) return Deny();
            if (Caps->service_ && (Type == Message::PropsPage || Q->match_.split(':').contains("content")))
                return Send("index.service", true);
            Out = query(Client, Filter, Key, quint32(Id), *Q);
        }
        return Out.isEmpty() ? Deny() : Send(Out);
    }
};
}

void EnableIndex(Options& Config, IndexAuthority Find, QString Pipe)
{
    auto State = std::make_shared<Relay>();
    State->find_ = std::move(Find);
    State->pipe_ = std::move(Pipe);
    Config.features_ << "index.query" << "index.tags" << "index.snippet";
    Config.execute_ = [State, Previous = Config.execute_](const Principal& Who, const QString& Channel,
        const remote::Frame& F, std::stop_token Stop, const Options::Publish& Emit) {
        auto R = F.kind_ == Kind::Request ? Request::Parse(F.Fields()) : std::nullopt;
        if (R && R->op_.startsWith("index.")) return State->Run(Who, *R, F.request_, Stop);
        if (Previous) return Previous(Who, Channel, F, Stop, Emit);
        return remote::Frame{Kind::Error, F.request_, 0, 0, Encode(policy::FileError(0).Fields())};
    };
    Config.closed_ = [State, Previous = Config.closed_](const Principal& Who) {
        State->Drop(Who.session_);
        if (Previous) Previous(Who);
    };
}
}
