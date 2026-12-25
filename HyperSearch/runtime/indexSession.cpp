#include "stdafx.h"
#include "indexSession.hpp"

/// 모듈
#include "core/searchText.hpp"
#include "tagSearch.hpp"

/// 고유 라이브러리
#include "UniqueLibs/indexEngine.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtConcurrent>

namespace hc::search
{
    namespace
    {
        using namespace index;
        using Error = IndexReply::Error;

        struct Cursor {
            IndexClient::Connection pipe_;
            TagLookup tags_;
            QHash<QString, bool> access_;
            QList<SearchRow> fallback_;

            static void conditions(const SearchInput& Input, SearchPage& Page)
            {
                for (const auto& Expression : Input.conditions_) {
                    const SearchExpression Rule(Expression, true);
                    for (auto& Row : Page.rows_)
                        if (!Row.path_.isEmpty() && !Rule.Matches(FileName(Row.path_), Row)) Row = {};
                }
            }

            void filter(const SearchInput& Input, SearchPage& Page, std::stop_token Stop)
            {
                conditions(Input, Page);
                for (auto& Row : Page.rows_) {
                    if (Stop.stop_requested()) return;
                    if (!Row.path_.isEmpty() && Input.hide_ && !CanListParent(Row.path_, access_)) Row = {};
                }
            }

            // 별도 도우미가 보내는 단일 스냅샷을 작업 스레드에서 검증한다.
            bool everything(const SearchInput& Input, std::stop_token Stop)
            {
                QProcess Helper;
                Helper.setCreateProcessArgumentsModifier([](auto* Args) { Args->flags |= CREATE_NO_WINDOW; });
                Helper.start(QCoreApplication::applicationDirPath() + "/hc-search-index.exe",
                    {"--quick-find-stream", Input.query_.expression_, "everything"});
                QElapsedTimer Wait;
                Wait.start();
                qint64 Seq = 0, Total = -1;
                bool End = false;
                while (!Stop.stop_requested() && Wait.elapsed() < 30000) {
                    if (!Helper.canReadLine()) {
                        if (Helper.state() == QProcess::NotRunning) return End && Helper.bytesAvailable() == 0
                            && Helper.exitStatus() == QProcess::NormalExit && !Helper.exitCode();
                        Helper.waitForReadyRead(50);
                        if (Helper.bytesAvailable() > 262144 && !Helper.canReadLine()) break;
                        continue;
                    }
                    const auto Frame = QJsonDocument::fromJson(Helper.readLine(262144)).object();
                    if (End || Frame["v"] != 1 || Frame["seq"].toInteger(-1) != Seq++) break;
                    Wait.restart();
                    const auto Type = Frame["type"].toString();
                    if (Seq == 1 && Type == "started") continue;
                    bool Ok = false;
                    if (Seq == 2 && Type == "snapshot") {
                        Total = Frame["total"].toString().toLongLong(&Ok);
                        if (!Ok || Total < 0 || Total > UINT32_MAX) break;
                    } else if (Type == "items" && Total >= 0 && !Frame["paths"].toArray().empty()) {
                        for (const auto& Entry : Frame["paths"].toArray()) {
                            const auto Path = Entry.toString();
                            if (Stop.stop_requested() || !QDir::isAbsolutePath(Path) || Path.contains(QChar::Null)
                                || fallback_.size() >= Total) return false;
                            WIN32_FILE_ATTRIBUTE_DATA Info{};
                            SearchRow Row{};
                            if ((!Input.hide_ || CanListParent(Path, access_)) &&
                                GetFileAttributesExW(reinterpret_cast<LPCWSTR>(Path.utf16()), GetFileExInfoStandard, &Info))
                                Row = {Path, (quint64(Info.nFileSizeHigh) << 32) | Info.nFileSizeLow,
                                    (quint64(Info.ftLastWriteTime.dwHighDateTime) << 32) | Info.ftLastWriteTime.dwLowDateTime,
                                    Info.dwFileAttributes};
                            fallback_.append(Row);
                        }
                        Helper.write(QJsonDocument(QJsonObject{{"v",1},{"type","ack"},{"seq",Seq-1}}).toJson(QJsonDocument::Compact) + '\n');
                    } else if (Type == "end" && Frame["complete"].toBool() && fallback_.size() == Total
                        && Frame["emitted"].toString().toLongLong(&Ok) == Total && Ok) End = true;
                    else break;
                }
                Helper.kill();
                Helper.waitForFinished(1000);
                return false;
            }
        };

        QMap<QString, qint64> publications(const QJsonObject& Stats, const QString& Scope)
        {
            QMap<QString, qint64> Result;
            for (const auto& Item : Stats["volumes"].toArray()) {
                const auto Volume = Item.toObject();
                if (!Volume.contains("publication")) continue;
                auto Probe = Volume;
                Probe["state"] = "ready";
                if (VolumeAvailability({Probe}, Scope).searchable_)
                    Result.insert(Volume["root"].toString(), Volume["publication"].toInteger());
            }
            return Result;
        }
    }

    OpenIndex NativeIndex(QString Pipe, QString Config, QJsonObject Tags)
    {
        auto Lifetime = Pipe.isEmpty() ? std::make_shared<ClientLifetime>() : nullptr;
        return [Pipe, Config, Tags, Lifetime]() -> ReadPage {
            return [Pipe, Config, Tags, Lifetime, Session = std::make_shared<Cursor>()](Operation Action, const SearchInput& Input,
                ResultCache::Ticket Ticket, std::stop_token Stop) -> IndexReply {
                IndexReply Reply;
                if (Action == Operation::Everything) {
                    if (index::RemotePipe(Pipe)) {
                        Reply.error_ = Error::Rejected;
                        return Reply;
                    }
                    if (!Ticket.offset_ && !Session->everything(Input, Stop)) {
                        Reply.error_ = Error::Rejected;
                        Reply.detail_ = QObject::tr("Everything 검색 응답이 완료되지 않았습니다. Everything 실행 상태를 확인하십시오.");
                    } else {
                        Reply.page_ = SearchPage{quint64(Session->fallback_.size()), Session->fallback_.mid(Ticket.offset_, Ticket.limit_), 1};
                        Cursor::conditions(Input, *Reply.page_);
                    }
                    return Reply;
                }
                const auto Name = Pipe.isEmpty() ? SelectedPipeName() : Pipe;
                IndexClient Client(Name);
                if (Action == Operation::Snippets) {
                    Reply.snippets_ = ReadSnippets(Client,Session->pipe_,Input.snippet_,Stop);
                    return Reply;
                }
                DWORD Reason = 0;
                std::optional<QByteArray> Stats;
                if (!Ticket.offset_) {
                    Stats = Client.RequestStats(Reason, Stop);
                    if (!Stats && Reason == ERROR_FILE_NOT_FOUND && Action != Operation::Stats && Pipe.isEmpty() && !Stop.stop_requested()) {
                        const auto Mode = UserStartupMode();
                        if ((Action == Operation::Start || Mode == StartupMode::OnDemand) && StartUserIndexer(Mode))
                            for (int I = 0; !Stats && I < 10 && !Stop.stop_requested(); ++I) {
                                QThread::msleep(50);
                                Stats = Client.RequestStats(Reason, Stop);
                            }
                    }
                    if (!Stats) {
                        Reply.error_ = !Client.Remote() && Reason == ERROR_FILE_NOT_FOUND ? Error::Disconnected : Error::Communication;
                        if (Reason) Reply.detail_ = QObject::tr(R"(\\.\pipe\%1 연결 실패 · 오류 %2 (%3))")
                            .arg(Name).arg(Reason).arg(qt_error_string(Reason));
                        return Reply;
                    }
                    Reply.stats_ = QJsonDocument::fromJson(*Stats).object();
                    if (Action == Operation::Stats) return Reply;
                    Reply.caps_ = Client.NegotiateSearch(Session->pipe_, Stop);
                    if (!Reply.caps_) { Reply.error_ = Error::Communication; return Reply; }
                    if (Input.query_.Media() || Action == Operation::Values) {
                        if (Client.Remote() && Reply.caps_->service_) {
                            Reply.error_ = Error::Rejected;
                            Reply.detail_ = QObject::tr("이 PC의 색인기가 서비스 모드라서 태그를 검색할 수 없습니다.");
                            return Reply;
                        }
                        if (SupportsTags(*Reply.caps_)) Session->tags_ = OpenTagReader(Pipe, Config, Tags);
                        if (!Session->tags_) {
                            Reply.error_ = Error::Rejected;
                            Reply.detail_ = SupportsTags(*Reply.caps_) ? TagSearchInputError() : text::TagUnsupported;
                            return Reply;
                        }
                    }
                }
                SearchRequest Request{Input.query_.expression_, Action == Operation::Values ? "props" : Input.query_.Match(), Input.scope_, Ticket.offset_,
                    Ticket.limit_, Ticket.revision_, Input.sort_, Input.descending_, Input.query_.options_};
                const auto Prepare = [&](SearchPage& Page) {
                    if (Client.Remote()) Cursor::conditions(Input, Page);
                    else Session->filter(Input, Page, Stop);
                };
                const auto& TagsQuery = Input.query_.tags_;
                auto Result = Request.match_ == "props"
                    ? TagSearchFilter{TagsQuery, Session->tags_, Input.field_, Input.field_.isEmpty() ? nullptr : &Reply.values_}
                        .Read(Session->pipe_, Request, Stop, Client, Stats, Prepare)
                    : ReadIndexPage(Session->pipe_, Request, Stop, Client, Stats, true);
                Reply.detail_ = Result.detail_;
                if (!Result.page_) {
                    Reply.error_ = QByteArrayView(Result.errorCode_) == "hc-index-query-failed" &&
                        Client.Request(Message::Ping, {}, 500, Stop) == std::nullopt ? Error::Communication : Error::Rejected;
                } else {
                    if (Request.match_ != "props") Prepare(*Result.page_);
                    Reply.page_ = std::move(Result.page_);
                }
                return Reply;
            };
        };
    }

    IndexSession::IndexSession(OpenIndex Open, QObject* Parent) : QObject(Parent), open_(std::move(Open))
    {
        delay_.setSingleShot(true);
        connect(&delay_, &QTimer::timeout, this, [this] { begin(Operation::Read); });
        poll_.setInterval(5000);
        connect(&poll_, &QTimer::timeout, this, &IndexSession::CheckPublication);
    }

    IndexSession::~IndexSession() { invalidate(); }

    void IndexSession::setState(State Value)
    {
        state_ = Value;
        emit changed();
    }

    void IndexSession::invalidate()
    {
        delay_.stop();
        stop_.request_stop();
        stop_ = {};
        read_ = {};
        busy_ = polling_ = disconnected_ = false;
    }

    void IndexSession::Cancel()
    {
        invalidate();
        cache_.Cancel();
        everything_ = false;
        attempt_ = 0;
        elapsed_ = 0;
        detail_.clear();
        setState(State::Idle);
    }

    bool IndexSession::TagsAvailable() const
    {
        return !caps_ || SupportsTags(*caps_);
    }

    void IndexSession::Search(SearchInput Input, int DelayMs)
    {
        invalidate();
        input_ = std::move(Input);
        attempt_ = 0;
        detail_.clear();
        if (!input_.query_.Valid()) { setState(State::Syntax); return; }
        if (input_.query_.pending_ || !open_) { setState(State::Idle); return; }
        if (DelayMs > 0) {
            delay_.start(DelayMs);
            setState(State::Waiting);
        } else begin(Operation::Read);
    }

    void IndexSession::Retry(bool Start)
    {
        if (!open_ || !input_.query_.Valid() || input_.query_.pending_) return;
        invalidate();
        attempt_ = 0;
        begin(Start ? Operation::Start : Operation::Read);
    }

    bool IndexSession::CanFallback() const
    {
        const auto& Q = input_.query_;
        return disconnected_ && input_.allowFallback_ && !Q.Media() && !Q.content_ && !Q.options_
            && !Q.expression_.isEmpty() && input_.scope_.isEmpty() && !Q.expression_.contains(QChar::Null)
            && std::none_of(Q.expression_.cbegin(),Q.expression_.cend(),[](QChar Ch) { return quickfind::ChoseongIndex(Ch) >= 0; });
    }

    void IndexSession::Fallback()
    {
        if (!CanFallback()) return;
        invalidate();
        begin(Operation::Everything);
    }

    void IndexSession::begin(Operation Action)
    {
        invalidate();
        action_ = Action;
        everything_ = Action == Operation::Everything;
        read_ = open_();
        stats_ = {};
        clock_.start();
        ResultCache::Filter Filter;
        if (input_.hide_ || input_.query_.Media() || !input_.conditions_.isEmpty() || everything_)
            Filter = [](const auto& Row) { return !Row.path_.isEmpty(); };
        generation_ = cache_.Start(input_.sort_, input_.descending_, Filter, input_.limit_);
        Next();
    }

    void IndexSession::Next()
    {
        const auto Ticket = cache_.Next();
        if (!Ticket || busy_ || !read_) return;
        busy_ = true;
        auto* Watch = new QFutureWatcher<IndexReply>(this);
        const auto Stop = stop_.get_token();
        connect(Watch, &QFutureWatcherBase::finished, this, [this, Stop, Watch, Ticket] {
            Watch->deleteLater();
            if (!Stop.stop_requested()) receive(*Ticket, Watch->result());
        });
        Watch->setFuture(QtConcurrent::run(read_, action_, input_, *Ticket, Stop));
        setState(State::Reading);
    }

    void IndexSession::receive(ResultCache::Ticket Ticket, IndexReply Reply)
    {
        busy_ = false;
        elapsed_ = clock_.nsecsElapsed();
        error_ = Reply.error_;
        if (Reply.caps_) caps_ = Reply.caps_;
        if (!Ticket.offset_) stats_ = Reply.stats_;
        detail_ = Reply.detail_;
        const auto Previous = cache_.ReceivedRows().size();
        if (!Reply.page_ || !cache_.Append(Ticket, *Reply.page_)) {
            cache_.Fail(Ticket.generation_);
            read_ = {};
            disconnected_ = !Ticket.offset_ && Reply.error_ == Error::Disconnected;
            if (!Ticket.offset_ && (disconnected_ || Reply.error_ == Error::Communication) && attempt_ < 3) {
                ++attempt_;
                delay_.start(Seconds() * 1000);
                setState(State::Retry);
            } else setState(State::Failed);
            return;
        }
        if (cache_.Complete()) read_ = {};
        else if (cache_.ReceivedRows().size() == Previous) { Next(); return; }
        setState(State::Results);
    }

    void IndexSession::SetVisible(bool Visible)
    {
        if (Visible) poll_.start();
        else poll_.stop();
    }

    void IndexSession::CheckPublication()
    {
        if (!poll_.isActive() || polling_ || everything_ || (state_ != State::Results && !(busy_ && cache_.Received()))) return;
        const auto Before = publications(stats_, input_.scope_);
        if (Before.isEmpty()) return;
        polling_ = true;
        auto* Watch = new QFutureWatcher<IndexReply>(this);
        const auto Stop = stop_.get_token();
        connect(Watch, &QFutureWatcherBase::finished, this, [this, Stop, Watch, Before] {
            Watch->deleteLater();
            if (Stop.stop_requested()) return;
            polling_ = false;
            if (!poll_.isActive() || state_ == State::Failed) return;
            const auto After = publications(Watch->result().stats_, input_.scope_);
            if (After.isEmpty() || Before == After) return;
            cache_.MarkStale(generation_);
            invalidate();
            setState(State::Changed);
        });
        Watch->setFuture(QtConcurrent::run(open_(), Operation::Stats, input_, ResultCache::Ticket{}, Stop));
    }
}
