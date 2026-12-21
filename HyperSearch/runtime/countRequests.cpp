#include "stdafx.h"
#include "countRequests.hpp"

/// 모듈
#include "tagSearch.hpp"

/// 공용 라이브러리
#include "commonLibs/meta/metaJson.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QtConcurrent>

namespace hc::search
{
    namespace
    {
        struct Response {
            QMap<qsizetype, QString> counts_;
            QStringList values_;
            bool unsupported_ = false;
        };

        // 뒤늦게 본 짧은 값이 앞선 긴 값에도 포함될 수 있다. 상위 일곱 후보가 바뀔 때만
        // 이 세대에서 읽은 해당 필드를 다시 센다. 같은 파일의 반복 필드는 한 번만 센다.
        class TagCounts
        {
        public:
            TagCounts(const QString& Field, const QString& Prefix) : field_(Field)
            {
                input_.source_ = Field + ':' + Prefix;
                input_.limit_ = CountPlan::MaxCandidates;
                input_.tagValues_.insert(Field, {});
            }

            void Add(const QList<QList<meta::TagValue>>& Rows, const std::stop_token& Stop)
            {
                auto& Values = input_.tagValues_[field_];
                const auto Prefix = input_.source_.sliced(field_.size() + 1);
                const auto Before = Values;
                QSet<QString> Seen;
                for (const auto& Value : Before) Seen.insert(Value.toCaseFolded());
                for (const auto& Row : Rows) {
                    if (Stop.stop_requested()) return;
                    for (const auto& Item : Row) {
                        if (Item.truncated_) continue;
                        const auto Json = meta::ValueJson(Item)["value"];
                        const auto Text = Json.isDouble() ? QString::number(Json.toDouble(),'g',17) : Json.toString();
                        if (Text.isEmpty() || Text.contains('"') || Text.contains('|') || !Text.startsWith(Prefix,Qt::CaseInsensitive)) continue;
                        const auto Fold = Text.toCaseFolded();
                        if (Seen.contains(Fold)) continue;
                        Seen.insert(Fold);
                        Values.append(Text);
                    }
                }
                if (Before.size() != Values.size() || choices_.empty()) {
                    const auto Suggested = Suggest(input_);
                    // 연도·평점 비교 예시는 Suggest가 붙인다. 실제 값만 다음 페이지와 합친다.
                    Values.clear();
                    for (const auto& Choice : Suggested.items_) {
                        const auto Value = Choice.label_.sliced(field_.size()+1);
                        if (Seen.contains(Value.toCaseFolded())) Values.append(Value);
                    }
                    if (Before != Values || choices_.empty()) {
                        choices_ = Suggested.counts_.candidates_;
                        counts_.fill(0,choices_.size());
                        count(previous_, Stop);
                    }
                }
                count(Rows, Stop);
                for (const auto& Row : Rows)
                    if (!Row.empty()) previous_.append(Row);
            }

            void Publish(Response& Result, const CountPlan& Plan, bool Complete) const
            {
                Result.values_ = input_.tagValues_.value(field_);
                for (qsizetype I = 0; I < choices_.size(); ++I)
                    Result.counts_[choices_[I].item_] = Plan.Display(counts_[I], Complete);
            }

        private:
            void count(const QList<QList<meta::TagValue>>& Rows, const std::stop_token& Stop)
            {
                meta::ReadResult Record;
                Record.state_ = meta::ReadState::Hit;
                for (const auto& Row : Rows) {
                    if (Stop.stop_requested()) return;
                    Record.fields_[field_] = Row;
                    for (qsizetype I = 0; I < choices_.size(); ++I)
                        if (choices_[I].query_.tags_.Matches(Record)) ++counts_[I];
                }
            }

            QString field_;
            CompletionInput input_;
            QList<CountPlan::Candidate> choices_;
            QList<qsizetype> counts_;
            QList<QList<meta::TagValue>> previous_;
        };

        void media(QPromise<Response>& Updates, ReadPage Read, CountPlan Plan, SearchInput Input,
            std::stop_source Budget, std::stop_token Generation)
        {
            std::stop_callback Cancel(Generation, [&] { Budget.request_stop(); });
            const auto Stop = Budget.get_token();
            QElapsedTimer Clock;
            Clock.start();
            const bool Discover = !Input.field_.isEmpty();
            TagCounts Tags(Input.field_,Plan.tagPrefix_);
            if (!Discover) Input.query_ = Plan.stream_;
            if (!Input.query_.Valid() || Input.query_.content_) return;
            Input.limit_ = meta::limits::Files;
            ResultCache::Ticket Ticket{Plan.generation_,0,Input.limit_,0};
            QMap<qsizetype,qsizetype> Totals;
            qint64 Last = -CountPlan::DelayMs;
            while (!Stop.stop_requested() && Clock.elapsed() < CountPlan::BudgetMs) {
                const auto Reply = Read(Operation::Values,Input,Ticket,Stop);
                if (Stop.stop_requested()) break;
                if (Reply.caps_ && !SupportsTags(*Reply.caps_)) {
                    Response Unsupported;
                    Unsupported.unsupported_ = true;
                    Updates.addResult(Unsupported);
                    return;
                }
                if (!Reply.page_ || Reply.error_ != IndexReply::Error::None) break;
                const auto& Page = *Reply.page_;
                if (Ticket.offset_ && Page.revision_ != Ticket.revision_) return;
                const auto Next = quint64(Ticket.offset_) + Page.rows_.size();
                const bool Complete = !Page.approximate_ && Next == Page.total_;
                if (Next > UINT32_MAX || (!Complete && Page.rows_.empty())) break;
                if (Discover) Tags.Add(Reply.values_, Stop);
                else {
                    // 태그로 좁힌 검색에서 일반 조건 값을 제안할 때도 같은 공개 후보만 쓴다.
                    for (const auto& Choice : Plan.candidates_) {
                        const auto& Q = Choice.query_;
                        const index::SearchExpression Rule(Q.expression_,true,{},Q.options_);
                        auto& Count = Totals[Choice.item_];
                        for (const auto& Row : Page.rows_)
                            if (!Row.path_.isEmpty() && Rule.Matches(FileName(Row.path_),Row)) ++Count;
                    }
                }
                if (Complete || Clock.elapsed() - Last >= CountPlan::DelayMs) {
                    Response Result;
                    const bool Exact = Complete && !Stop.stop_requested() && Clock.elapsed() < CountPlan::BudgetMs;
                    if (Discover) Tags.Publish(Result,Plan,Exact);
                    else for (auto It = Totals.cbegin(); It != Totals.cend(); ++It)
                        Result.counts_[It.key()] = Plan.Display(It.value(),Exact);
                    Updates.addResult(Result);
                    Last = Clock.elapsed();
                }
                if (Complete) return;
                Ticket.offset_ = quint32(Next);
                Ticket.revision_ = Page.revision_;
            }
        }

        Response request(const OpenIndex& Open, const CountPlan& Plan,
            const QList<index::SearchRow>& Rows, bool Exhausted, std::stop_token Stop)
        {
            Response Result;
            const auto Requests = Plan.Requests();
            for (qsizetype I = 0; I < std::min<qsizetype>(Plan.candidates_.size(),CountPlan::MaxCandidates); ++I) {
                if (Stop.stop_requested()) break;
                const auto& Choice = Plan.candidates_[I];
                if (Plan.method_ == CountPlan::Method::VisibleRows) {
                    const auto& Q = Choice.query_;
                    const index::SearchExpression Rule(Q.expression_,true,{},Q.options_);
                    qsizetype Count = 0;
                    for (const auto& Row : Rows) {
                        if (Stop.stop_requested()) return {};
                        if (Rule.Matches(FileName(Row.path_),Row)) ++Count;
                    }
                    Result.counts_[Choice.item_] = Plan.Display(Count,Exhausted);
                } else if (Open && Plan.method_ == CountPlan::Method::Totals && I < Requests.size()) {
                    SearchInput Input;
                    Input.query_ = Choice.query_;
                    Input.scope_ = Plan.scope_;
                    Input.limit_ = Requests[I].limit_;
                    Input.hide_ = false;
                    const auto Reply = Open()(Operation::Read,Input,{Plan.generation_,0,Input.limit_,0},Stop);
                    if (Reply.page_ && Reply.error_ == IndexReply::Error::None)
                        Result.counts_[Choice.item_] = Plan.Display(Reply.page_->total_,!Reply.page_->approximate_);
                }
            }
            return Result;
        }
    }

    CountRequests::CountRequests(OpenIndex Open, QObject* Parent) : QObject(Parent), open_(std::move(Open))
    {
        delay_.setTimerType(Qt::PreciseTimer);
        delay_.setSingleShot(true);
    }

    CountRequests::~CountRequests() { Cancel(); }

    void CountRequests::Cancel()
    {
        delay_.stop();
        disconnect(&delay_,nullptr,this,nullptr);
        stop_.request_stop();
        ++generation_;
    }

    void CountRequests::Start(CountPlan Plan, SearchInput Base, QList<index::SearchRow> Rows, bool Exhausted)
    {
        Cancel();
        if (Base.field_.isEmpty() && Plan.candidates_.empty()) return;
        stop_ = {};
        generation_ = Plan.generation_;
        connect(&delay_,&QTimer::timeout,this,[this,Plan,Base,Rows,Exhausted,Stop = stop_.get_token()] {
            auto* Job = new QFutureWatcher<Response>(this);
            connect(Job,&QFutureWatcher<Response>::finished,Job,&QObject::deleteLater);
            connect(Job,&QFutureWatcher<Response>::resultReadyAt,this,[this,Job,Stop,G = Plan.generation_,Tags = !Base.field_.isEmpty()](int I) {
                if (Stop.stop_requested() || G != generation_) return;
                const auto Response = Job->resultAt(I);
                if (Response.unsupported_) { emit tagsUnavailable(G); return; }
                if (Tags) emit valuesReady(G,Response.values_);
                for (auto It = Response.counts_.cbegin(); It != Response.counts_.cend(); ++It)
                    if (!Stop.stop_requested() && G == generation_) emit counted(G,It.key(),It.value());
            });
            if (open_ && (!Base.field_.isEmpty() || Plan.method_ == CountPlan::Method::MediaStream)) {
                std::stop_source Budget;
                QTimer::singleShot(CountPlan::BudgetMs,Qt::PreciseTimer,Job,[Budget]() mutable { Budget.request_stop(); });
                Job->setFuture(QtConcurrent::run(media,open_(),Plan,Base,Budget,Stop));
            } else Job->setFuture(QtConcurrent::run(request,open_,Plan,Rows,Exhausted,Stop));
        },Qt::SingleShotConnection);
        delay_.start(CountPlan::DelayMs);
    }
}
