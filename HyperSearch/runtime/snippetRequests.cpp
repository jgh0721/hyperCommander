#include "stdafx.h"
#include "snippetRequests.hpp"

/// 모듈
#include "core/searchText.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

namespace hc::search
{
    SnippetRequests::SnippetRequests(OpenIndex Open, QObject* Parent, quint32 Source)
        : QObject(Parent), open_(std::move(Open)), source_(Source)
    {
        quiet_.setSingleShot(true);
        quiet_.setTimerType(Qt::PreciseTimer);
        connect(&quiet_,&QTimer::timeout,this,&SnippetRequests::request);
    }

    SnippetRequests::~SnippetRequests() { stop_.request_stop(); }

    index::SnippetRow SnippetRequests::At(int Row) const { return cells_.value(Row); }

    void SnippetRequests::Visible(const Query& Search, const QList<index::SearchRow>& Rows, int First, int Last, bool Supported)
    {
        QMap<int,Key> Next;
        const auto Phrase = Search.content_ && Search.Valid() && !Search.pending_ ? Search.expression_ : QString{};
        if (open_ && !Phrase.isEmpty() && First >= 0) {
            for (int I = First; I <= Last && I < Rows.size(); ++I)
                if (Rows[I].source_ == source_) Next.insert(I,{Rows[I].path_,Rows[I].modified_});
        }
        // 문구와 옵션은 캐시 전체의 공통 키다. 페이지 추가로 가시 행이 그대로면 진행 중인 요청도 유지한다.
        if (phrase_ != Phrase || options_ != Search.options_ || supported_ != Supported) {
            phrase_ = Phrase;
            options_ = Search.options_;
            supported_ = Supported;
            cache_.clear();
            cells_.clear();
        } else if (visible_ == Next) return;

        quiet_.stop();
        stop_.request_stop();
        stop_ = {};
        QMap<int,index::SnippetRow> Cells;
        for (auto It = Next.cbegin(); It != Next.cend(); ++It) {
            const auto Row = It.key();
            if (!supported_) Cells.insert(Row,{tr("발췌 미지원")});
            else if (const auto* Hit = cache_.object(It.value())) Cells.insert(Row,*Hit);
            else if (visible_.value(Row) == It.value() && cells_.contains(Row)) Cells.insert(Row,cells_.value(Row));
        }
        visible_ = std::move(Next);
        cells_ = std::move(Cells);
        if (cells_.size() < visible_.size()) quiet_.start(100);
        emit changed();
    }

    void SnippetRequests::request()
    {
        SearchInput Input;
        Input.snippet_.phrase_ = phrase_;
        QList<int> Batch;
        for (auto It = visible_.cbegin(); It != visible_.cend() && Batch.size() < index::wire::MaxSnippetFiles; ++It) {
            if (cells_.contains(It.key())) continue;
            Batch.append(It.key());
            Input.snippet_.files_.append({It->first,It->second});
        }
        if (Batch.empty()) return;
        auto* Watch = new QFutureWatcher<IndexReply>(this);
        const auto Stop = stop_.get_token();
        connect(Watch,&QFutureWatcherBase::finished,this,[this,Watch,Stop,Batch] {
            Watch->deleteLater();
            if (Stop.stop_requested()) return;
            const auto Result = Watch->result().snippets_;
            const bool Ok = Result.status_ == index::SnippetStatus::Ok && Result.page_.rows_.size() == Batch.size();
            for (int I = 0; I < Batch.size(); ++I) {
                const int Row = Batch[I];
                if (!Ok) {
                    // 실패는 가시 범위에서 벗어날 때 버린다. 휠 한 칸마다 같은 실패를 재시도하지 않는다.
                    cells_.insert(Row,{Result.status_ == index::SnippetStatus::Unsupported ? tr("발췌 미지원") : tr("발췌 불가")});
                    continue;
                }
                auto Cell = Result.page_.rows_[I];
                if (!Cell.hits_) Cell.text_ = text::NoSnippet;
                cells_.insert(Row,Cell);
                cache_.insert(visible_.value(Row),new index::SnippetRow(Cell));
            }
            emit changed();
            if (!Stop.stop_requested()) request();
        });
        Watch->setFuture(QtConcurrent::run(open_(),Operation::Snippets,Input,ResultCache::Ticket{},Stop));
    }
}
