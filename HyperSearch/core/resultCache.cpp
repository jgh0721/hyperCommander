#include "stdafx.h"
#include "resultCache.hpp"

namespace hc::search
{
    quint64 ResultCache::Start(index::SortColumn Sort, bool Descending, Filter Visible, quint32 Limit)
    {
        rows_.clear();
        projection_.reset();
        state_ = State::Receiving;
        revision_ = total_ = offset_ = 0;
        stale_ = false;
        approximate_ = true;
        sort_ = Sort;
        descending_ = Descending;
        visible_ = std::move(Visible);
        limit_ = std::clamp(Limit, 1u, 1000u);
        return ++generation_;
    }

    quint64 ResultCache::Sort(index::SortColumn Column, bool Descending)
    {
        return Start(Column, Descending, visible_, limit_);
    }

    std::optional<ResultCache::Ticket> ResultCache::Next() const
    {
        if (state_ != State::Receiving) return {};
        return Ticket{generation_, offset_, limit_, revision_};
    }

    void ResultCache::Fail(quint64 Generation)
    {
        if (Generation == generation_ && state_ == State::Receiving) state_ = State::Failed;
    }

    void ResultCache::Cancel()
    {
        ++generation_;
        rows_.clear();
        projection_.reset();
        visible_ = {};
        revision_ = total_ = offset_ = 0;
        approximate_ = stale_ = false;
        state_ = State::Cancelled;
    }

    bool ResultCache::Append(const Ticket& Request, const index::SearchPage& Page)
    {
        if (Request.generation_ != generation_ || state_ != State::Receiving) return false;
        const auto End = quint64(offset_) + Page.rows_.size();
        // 프레임 한도 때문에 짧아진 페이지도 마지막이라고 단정하지 않는다.
        if (Request.offset_ != offset_ || Request.limit_ != limit_ || Request.revision_ != revision_
            || (offset_ && Page.revision_ != revision_) || Page.rows_.size() > limit_
            || End > UINT32_MAX || Page.total_ < End
            || (!approximate_ && (Page.approximate_ || Page.total_ != total_))
            || (Page.rows_.isEmpty() && (Page.approximate_ || End != Page.total_))) {
            Fail(generation_);
            return false;
        }
        // 행 번호가 식별자다. 같은 경로가 다시 와도 경로 기반 맵으로 앞 행을 덮지 않는다.
        for (const auto& Row : Page.rows_)
            if (!visible_ || visible_(Row)) rows_.append(Row);
        revision_ = Page.revision_;
        offset_ = quint32(End);
        total_ = Page.total_;
        approximate_ = Page.approximate_;
        if (!approximate_ && offset_ == total_) state_ = State::Complete;
        return true;
    }
}
