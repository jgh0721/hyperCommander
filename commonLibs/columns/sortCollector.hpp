#pragma once
#include <QList>
#include <QSet>

namespace hc::columns
{
    // 순위는 표시 위치, 인덱스는 해당 목록 세대 동안 고정된 행 번호다.
    class SortCollector
    {
        enum State : quint8 { Done, Waiting, Sent };
    public:
        static constexpr int Batch = 256;
        void Add(bool Pending)
        {
            if (Pending) { ++remaining_; queue_.append(int(states_.size())); }
            states_.append(Pending ? Waiting : Done);
        }
        void Reorder(const QVector<int>& Ranks)
        {
            QVector<int> Order(Ranks.size(), -1);
            for (int Row = 0; Row < Ranks.size() && Row < states_.size(); ++Row)
                if (states_[Row] == Waiting) Order[Ranks[Row]] = Row;
            queue_.clear();
            for (int Row : Order) if (Row >= 0) queue_.append(Row);
        }
        void Retry(int Row)
        {
            if (states_[Row] == Waiting) return;
            if (states_[Row] == Done) ++remaining_;
            states_[Row] = Waiting;
            queue_.prepend(Row);
        }
        void Finish(int Row)
        {
            if (states_[Row] != Done) --remaining_;
            states_[Row] = Done;
        }
        int Remaining() const { return remaining_; }
        int Count() const { return int(states_.size()); }
        bool Pending(int Row) const { return Row >= 0 && Row < Count() && states_[Row] != Done; }
        template<class Full, class Request>
        void Pump(const QSet<int>& Visible, Full Saturated, Request Send)
        {
            int Budget = Batch;
            const auto Submit = [&](int Row) {
                states_[Row] = Sent;
                --Budget;
                Send(Row);
            };
            for (int Row : Visible) {
                if (!Budget || Saturated()) return;
                if (Pending(Row) && states_[Row] == Waiting) Submit(Row);
            }
            while (Budget && !queue_.isEmpty() && !Saturated()) {
                const int Row = queue_.takeFirst();
                if (states_[Row] == Waiting) Submit(Row);
            }
        }
    private:
        QVector<State> states_;
        QList<int> queue_;
        int remaining_ = 0;
    };
}
