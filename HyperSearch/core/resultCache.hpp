#pragma once

/// 고유 라이브러리
#include "UniqueLibs/indexSearchWire.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <functional>

namespace hc::search
{
    class ResultCache
    {
    public:
        enum class State { Idle, Receiving, Complete, Failed, Cancelled };
        struct Ticket {
            quint64 generation_;
            quint32 offset_, limit_;
            quint64 revision_;
        };
        using Filter = std::function<bool(const index::SearchRow&)>;
        quint64 Start(index::SortColumn Sort = index::SortColumn::Name, bool Descending = false,
            Filter Visible = {}, quint32 Limit = 1000);
        quint64 Sort(index::SortColumn Column, bool Descending);
        std::optional<Ticket> Next() const;
        bool Append(const Ticket& Request, const index::SearchPage& Page);
        void Fail(quint64 Generation);
        void Cancel();
        void MarkStale(quint64 Generation) { if (Generation == generation_) stale_ = true; }
        bool Stale() const { return stale_; }
        State Status() const { return state_; }
        bool Complete() const { return state_ == State::Complete; }
        index::SortColumn Column() const { return sort_; }
        bool Descending() const { return descending_; }
        quint32 Received() const { return offset_; }
        const QList<index::SearchRow>& ReceivedRows() const { return rows_; }
        const QList<index::SearchRow>& Rows() const { return projection_ ? *projection_ : rows_; }
        // 화면에서 거른 행과 서버 커서의 offset·revision은 서로 독립적이다.
        void Project(const QList<index::SearchRow>& Rows, bool Reset, bool Active)
        {
            if (Reset || Active != projection_.has_value()) {
                ++view_;
                projection_.reset();
            }
            if (!Active) return;
            if (!projection_) projection_.emplace();
            projection_->append(Rows);
        }
        // 여러 PC의 결과를 합쳐 둔 목록. 자기 커서는 없고 더 올 것이 있는지만 안다.
        void Merge(const QList<index::SearchRow>& Rows, bool Reset, quint64 Total, bool Approximate, bool Complete)
        {
            if (Reset) {
                ++generation_;
                ++view_;
                rows_.clear();
                projection_.reset();
                visible_ = {};
                stale_ = false;
            }
            rows_.append(Rows);
            offset_ = quint32(rows_.size());
            total_ = Total;
            approximate_ = Approximate;
            state_ = Complete ? State::Complete : State::Receiving;
        }
        quint64 View() const { return view_; }
        // 숨김/태그 필터 앞의 후보 수는 공개하지 않는다.
        quint64 Total() const { return visible_ || projection_ ? quint64(Rows().size()) : total_; }
        bool Approximate() const { return visible_ || projection_ ? !Complete() : approximate_; }

    private:
        State state_ = State::Idle;
        quint64 generation_ = 0, revision_ = 0, total_ = 0;
        quint32 offset_ = 0, limit_ = 1000;
        bool stale_ = false, approximate_ = true, descending_ = false;
        index::SortColumn sort_ = index::SortColumn::Name;
        Filter visible_;
        QList<index::SearchRow> rows_;
        std::optional<QList<index::SearchRow>> projection_;
        quint64 view_ = 0;
    };
}
