#include "stdafx.h"
#include "multiIndexSession.hpp"

/// 고유 라이브러리
#include "UniqueLibs/remote/indexPipe.hpp"

/// 공통 라이브러리
#include "commonLibs/index/nameOrder.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <limits>

namespace hc::search
{
    OpenIndex PeerIndex(std::shared_ptr<remote::Client> Control, QString Config, QString Pc, QJsonObject Tags)
    {
        return [=]() -> ReadPage {
            // QtConcurrent copies its callable on every page. Share just this generation's cursor.
            auto Reader = std::make_shared<ReadPage>();
            return [=](Operation Action, const SearchInput& Input, ResultCache::Ticket Ticket, std::stop_token Stop) {
                IndexReply Error;
                if (Action == Operation::Everything || Action == Operation::Start) {
                    Error.error_ = IndexReply::Error::Rejected;
                    return Error;
                }
                if (!*Reader) {
                    auto Pipe = remote::OpenIndexPipe(Control, Config, Pc, Stop);
                    if (!Pipe || Pipe->isEmpty()) {
                        Error.error_ = IndexReply::Error::Disconnected;
                        return Error;
                    }
                    *Reader = NativeIndex(*Pipe, Config, Tags)();
                }
                return (*Reader)(Action, Input, Ticket, Stop);
            };
        };
    }

    MultiIndexSession::MultiIndexSession(QObject* Parent) : QObject(Parent) {}
    MultiIndexSession::~MultiIndexSession() { reset(); }

    void MultiIndexSession::reset()
    {
        ++generation_;
        order_.clear();
        for (auto& [Pc, Source] : sources_) {
            auto S = Source.session_;
            S->disconnect(this);
            S->Cancel();
            S->deleteLater();
        }
        sources_.clear();
        selected_ = top_ = {};
        inset_ = 0;
        changed_ = 0;
    }

    void MultiIndexSession::Cancel()
    {
        reset();
        emit changed();
    }

    void MultiIndexSession::Search(SearchInput Input, QList<Source> Sources, int DelayMs)
    {
        reset();
        input_ = std::move(Input);
        auto Generation = generation_;
        for (auto& Place : Sources) {
            if (!Place.open_ || sources_.contains(Place.pc_)) continue;
            auto& C = sources_[Place.pc_];
            C.pc_ = Place.pc_;
            C.number_ = Place.number_;
            C.rank_ = int(sources_.size());
            C.session_ = new IndexSession(std::move(Place.open_), this);
            connect(C.session_, &IndexSession::changed, this, [this, &C, Generation] {
                if (Generation == generation_) receive(C);
            });
        }
        if (sources_.empty()) { emit changed(); return; }
        for (const auto& Place : Sources) {
            if (Generation != generation_) return;
            auto S = Session(Place.pc_);
            if (!S || S->Status() != IndexSession::State::Idle) continue;
            auto Request = input_;
            if (Place.scope_) Request.scope_ = *Place.scope_;
            if (!Place.pc_.isEmpty()) Request.allowFallback_ = false;
            S->Search(std::move(Request), DelayMs);
        }
    }

    IndexSession* MultiIndexSession::Session(const QString& Pc) const
    {
        auto I = sources_.find(Pc);
        return I == sources_.end() ? nullptr : I->second.session_;
    }

    IndexSession* MultiIndexSession::LocalOnly() const
    {
        return sources_.size() == 1 ? Session({}) : nullptr;
    }

    void MultiIndexSession::SetConnected(const QString& Pc, bool Connected)
    {
        auto I = sources_.find(Pc);
        if (Pc.isEmpty() || I == sources_.end()) return;
        auto& C = I->second;
        if (Connected) {
            if (C.offline_ || C.stale_) Retry(Pc);
        } else if (!C.offline_) {
            C.offline_ = C.stale_ = true;
            C.session_->Cancel();
        }
    }

    void MultiIndexSession::Retry(const QString& Pc, bool Start)
    {
        auto I = sources_.find(Pc);
        if (I == sources_.end()) return;
        auto& C = I->second;
        C.offline_ = false;
        C.stale_ = !LocalOnly();
        C.session_->Retry(Start);
    }

    void MultiIndexSession::receive(Cursor& Source)
    {
        using State = IndexSession::State;
        const auto Generation = generation_;
        auto S = Source.session_;
        auto Pc = Source.pc_;
        if (!LocalOnly() && !Source.offline_) {
            const auto StateNow = S->Status();
            if (StateNow == State::Results) {
                // Only reconnects may prefetch, up to the number of rows previously displayed.
                if (Source.stale_ && !S->Cache().Complete()
                    && S->Cache().ReceivedRows().size() < Source.rows_.size()) {
                    QMetaObject::invokeMethod(S, [S] {
                        if (S->Status() == State::Results) S->Next();
                    }, Qt::QueuedConnection);
                } else {
                    append(Source, Source.stale_);
                    Source.stale_ = false;
                }
            } else if (StateNow == State::Failed || StateNow == State::Retry || StateNow == State::Changed) {
                Source.stale_ = true;
            }
        }
        emit sourceChanged(Pc);
        if (Generation == generation_) emit changed();
    }

    bool MultiIndexSession::before(const Ref& A, const Ref& B) const
    {
        const auto& X = A.Value();
        const auto& Y = B.Value();
        const int Rank = A.source_->rank_ - B.source_->rank_;
        int C = input_.byPc_ ? Rank : 0;
        if (!C) C = index::order::Primary(X, Y, input_.sort_);
        if (!C) C = Rank;
        if (!C) C = index::order::FullName(X.path_, Y.path_);
        if (!C) C = X.path_.compare(Y.path_);
        if (!C) return A.row_ < B.row_;
        return input_.descending_ ? C > 0 : C < 0;
    }

    const MultiIndexSession::Cursor* MultiIndexSession::edge() const
    {
        const Cursor* First = nullptr;
        for (const auto& [Pc, C] : sources_) {
            if (C.offline_ || C.stale_ || C.rows_.empty() || !C.session_->Cache().Next()) continue;
            if (!First || before({&C, C.last_}, {First, First->last_})) First = &C;
        }
        return First;
    }

    IndexSession* MultiIndexSession::nextSource() const
    {
        using State = IndexSession::State;
        for (const auto& [Pc, C] : sources_)
            if (!C.offline_ && !C.stale_ && C.rows_.empty() && C.session_->Status() == State::Results
                && C.session_->Cache().Next()) return C.session_;
        // While the earliest boundary is being read, another page would not move it.
        const auto* First = edge();
        return First && First->session_->Status() == State::Results ? First->session_ : nullptr;
    }

    qsizetype MultiIndexSession::Ready() const
    {
        if (LocalOnly()) return Size();
        const auto* First = edge();
        if (!First) return order_.size();
        const auto End = std::upper_bound(order_.cbegin(), order_.cend(), Ref{First, First->last_},
            [this](const Ref& A, const Ref& B) { return before(A, B); });
        return End - order_.cbegin();
    }

    qsizetype MultiIndexSession::TakeChanged()
    {
        return std::exchange(changed_, std::numeric_limits<qsizetype>::max());
    }

    void MultiIndexSession::Next()
    {
        if (auto S = nextSource()) S->Next();
    }

    void MultiIndexSession::append(Cursor& Source, bool Replace)
    {
        if (Replace && !Source.rows_.empty()) {
            const auto Old = std::find_if(order_.cbegin(), order_.cend(), [&](const Ref& Item) { return Item.source_ == &Source; });
            changed_ = std::min<qsizetype>(changed_, Old - order_.cbegin());
            order_.removeIf([&](const Ref& Item) { return Item.source_ == &Source; });
            Source.rows_.clear();
            Source.last_ = 0;
        }
        const auto& Received = Source.session_->Cache().ReceivedRows();
        const auto First = Source.rows_.size();
        if (First >= Received.size()) return;
        const auto Compare = [this](const Ref& A, const Ref& B) { return before(A, B); };
        auto Start = order_.size();
        for (auto I = First; I < Received.size(); ++I) {
            Source.rows_.append(Received.at(I));
            Source.rows_.last().source_ = Source.number_;
            order_.append(Ref{&Source, I});
            if (before({&Source, Source.last_}, {&Source, I})) Source.last_ = I;
        }
        // A relay may omit NLS data. Sort every new run locally then merge,
        // so a late page can also precede earlier pages from the same peer.
        auto Begin = order_.begin(), Mid = Begin + Start, End = order_.end();
        const auto Version = Source.session_->Stats()["nameOrderVersion"].toString().toULongLong();
        if ((!Source.pc_.isEmpty() && (!Version || Version != index::order::KeyVersion()))
            || !std::is_sorted(Mid, End, Compare)) std::sort(Mid, End, Compare);
        auto From = Mid;
        if (Start && Compare(*Mid, *(Mid - 1))) {
            From = std::lower_bound(Begin, Mid, *Mid, Compare);
            std::inplace_merge(From, Mid, End, Compare);
        }
        if (From != Mid || !Start) changed_ = std::min<qsizetype>(changed_, From - Begin);
    }

    qsizetype MultiIndexSession::Size() const
    {
        if (auto S = LocalOnly()) return S->Cache().Rows().size();
        return order_.size();
    }

    quint64 MultiIndexSession::Total() const
    {
        if (auto S = LocalOnly()) return S->Cache().Total();
        quint64 Sum = 0;
        for (const auto& [Pc, C] : sources_)
            Sum += C.stale_ ? quint64(C.rows_.size()) : C.session_->Cache().Total();
        return Sum;
    }

    qsizetype MultiIndexSession::Rows(const QString& Pc) const
    {
        const auto I = sources_.find(Pc);
        return I == sources_.end() ? 0 : I->second.rows_.size();
    }

    bool MultiIndexSession::Complete() const
    {
        if (sources_.empty()) return false;
        for (const auto& [Pc, C] : sources_)
            if (C.stale_ || C.offline_ || C.session_->Status() != IndexSession::State::Results
                || !C.session_->Cache().Complete()) return false;
        return true;
    }

    const index::SearchRow& MultiIndexSession::At(qsizetype Row) const
    {
        if (auto S = LocalOnly()) return S->Cache().Rows().at(Row);
        return order_.at(Row).Value();
    }

    bool MultiIndexSession::Stale(qsizetype Row) const
    {
        if (auto S = LocalOnly()) return S->Cache().Stale();
        return order_.at(Row).source_->stale_;
    }

    FacetCounts MultiIndexSession::Count(const FacetCounter& Filter) const
    {
        if (auto S = LocalOnly()) return Filter.Count(S->Cache().Rows(), Complete());
        QList<index::SearchRow> Rows;
        Rows.reserve(Size());
        for (const auto& R : order_) Rows.append(R.Value());
        return Filter.Count(Rows, Complete());
    }

    MultiIndexSession::RowKey MultiIndexSession::Key(qsizetype Row) const
    {
        if (Row < 0 || Row >= Size()) return {};
        auto Local = LocalOnly();
        RowKey Result{Local ? QString{} : order_.at(Row).source_->pc_, At(Row).path_};
        // SearchRow has no file id. Keep exact, case-sensitive paths and distinguish duplicate hits.
        for (qsizetype I = Row; I > 0 && At(I - 1).path_ == Result.path_
            && (Local || order_.at(I - 1).source_->pc_ == Result.pc_); --I) ++Result.occurrence_;
        return Result;
    }

    void MultiIndexSession::Remember(qsizetype Selected, qsizetype Top, int Inset)
    {
        selected_ = Key(Selected);
        top_ = Key(Top);
        inset_ = Inset;
    }

    qsizetype MultiIndexSession::find(const RowKey& Target) const
    {
        if (Target.path_.isEmpty()) return -1;
        for (qsizetype I = 0; I < Size(); ++I)
            if (At(I).path_ == Target.path_ && Key(I) == Target) return I;
        return -1;
    }

    qsizetype MultiIndexSession::Selected() const { return find(selected_); }
    qsizetype MultiIndexSession::Top() const { return find(top_); }
}
