#include "stdafx.h"
#include "searchWindow.hpp"

/// 모듈
#include "queryCompleter.hpp"
#include "queryEdit.hpp"
#include "runtime/countRequests.hpp"

namespace hc::search
{
    SearchWindow::~SearchWindow()
    {
        // QWidget 소멸자가 보내는 WindowDeactivate보다 먼저 필터와 작업을 해제한다.
        // 그때는 파생 클래스의 후보와 검색어 멤버가 이미 파괴된 뒤다.
        edit_->removeEventFilter(this);
        hideCompletion();
        destroyDocks();
        delete popup_;
        delete counts_;
        qDeleteAll(peerCounts_);
    }

    void SearchWindow::buildCompletion()
    {
        popup_ = new QueryCompleter(this);
        counts_ = new CountRequests(services_.open_,this);
        connect(edit_,&SearchQueryEdit::committed,this,[this] { complete(); search(false); });
        connect(edit_,&SearchQueryEdit::composing,this,&SearchWindow::hideCompletion);
        connect(edit_,&QLineEdit::cursorPositionChanged,this,[this](int, int Cursor) {
            if (suggesting_ && candidates_.source_ == edit_->text() && Cursor != candidates_.cursor_) hideCompletion();
        });
        connect(popup_,&QueryCompleter::dismissed,this,&SearchWindow::hideCompletion);
        connect(popup_,&QueryCompleter::chosen,this,&SearchWindow::acceptCompletion);
        connect(counts_,&CountRequests::counted,this,[this](quint64 G, qsizetype Item, const QString& Count) {
            if (G == generation_ && candidates_.showCounts_ && popup_->isVisible()) popup_->SetCount(Item,Count);
        });
        connect(counts_,&CountRequests::tagsUnavailable,this,[this](quint64 G) {
            if (G != generation_ || !suggesting_) return;
            candidates_.tagsAvailable_ = false;
            updateCompletion();
            search(false);
        });
        connect(counts_,&CountRequests::valuesReady,this,[this](quint64 G, const QStringList& Values) {
            if (G != generation_ || !suggesting_) return;
            candidates_.tagValues_.insert(valueField_,Values);
            updateCompletion();
            if (!input_.query_.Valid() && choices_.Selectable()) search(false);
        });
    }

    void SearchWindow::hideCompletion()
    {
        ++generation_;
        suggesting_ = false;
        valueField_.clear();
        counts_->Cancel();
        for (auto* Requests : std::as_const(peerCounts_)) Requests->Cancel();
        tallies_.clear();
        peerValues_.clear();
        asked_.clear();
        popup_->hide();
        candidates_.rows_.clear();
    }

    void SearchWindow::complete(bool Force)
    {
        hideCompletion();
        const auto Pref = prefs_.pages_["complete"].toObject();
        if (edit_->Composing() || (!Force && !Pref["enabled"].toBool(true))) return;
        suggesting_ = true;
        candidates_ = CompletionInput();
        auto& In = candidates_;
        In.source_ = edit_->text();
        In.cursor_ = edit_->cursorPosition();
        In.generation_ = generation_;
        In.options_ = options_ | (prefs_.pages_["search"].toObject()["initials"].toBool(true) ? 0u : index::DisableInitials);
        In.forced_ = Force;
        In.content_ = content_;
        In.scope_ = scope_;
        In.hideInaccessible_ = input_.hide_ || session_->Everything();
        In.limit_ = Pref["limit"].toInt(defaults::search::CandidateLimit);
        In.shortcuts_ = Pref["shortcuts"].toBool(true);
        In.showCounts_ = Pref["counts"].toBool(true);
        In.history_ = prefs_.history_;
        In.facets_ = prefs_.facets_;
        In.fields_ = services_.fields_;
        In.tagsAvailable_ = session_->TagsAvailable() && !session_->Everything();
        if (scope_ == rowScope_ && rowConditions_ == rowFilters() && !session_->Cache().Stale()) {
            In.rows_ = rows_;
            if (session_->Status() == IndexSession::State::Results && !session_->Cache().Complete())
                In.rows_ = session_->Cache().Rows();
        }
        const auto Token = Replacement(In.source_,In.cursor_);
        const auto Body = In.source_.mid(Token.start_,In.cursor_-Token.start_);
        if (In.tagsAvailable_ && Body.contains(':') && !(In.options_ & index::MatchRegex) && !content_
            && !In.source_.trimmed().startsWith("content:",Qt::CaseInsensitive))
            valueField_ = FieldId(Body.section(':',0,0));
        updateCompletion();
    }

    void SearchWindow::updateCompletion()
    {
        const auto& In = candidates_;
        const bool Refresh = popup_->isVisible();
        // 완성용 재료만 한 페이지로 제한한다. 접근 검사 후의 개수는 받은 행 전체에서 센다.
        auto Material = In;
        if (Material.rows_.size() > 1000) Material.rows_ = In.rows_.first(1000);
        choices_ = Suggest(Material);
        const auto Token = choices_.replacement_;
        // Main의 acLeft는 한글 16px, 영숫자 8.6px의 접두어 폭으로 시작점을 맞춘다.
        double Offset = -27;
        for (auto Ch : QStringView(In.source_).left(Token.start_))
            Offset += (Ch >= u'가' && Ch <= u'힣') || (Ch >= u'ㄱ' && Ch <= u'ㅎ') ? 16 : 8.6;
        popup_->Present(field_,choices_,std::clamp(qRound(Offset),0,772),Refresh);
        if (!valueField_.isEmpty() && (!In.tagsAvailable_ || In.tagValues_.contains(valueField_))) return;
        auto Plan = choices_.counts_;
        if (!In.tagsAvailable_ && Plan.method_ == CountPlan::Method::MediaStream) return;
        Plan.candidates_.removeIf([this](const auto& Candidate) { return Candidate.item_ >= popup_->Rows().size(); });
        auto Base = input_;
        Base.scope_ = In.scope_;
        if (!valueField_.isEmpty()) {
            Base.query_ = ParseQuery(In.source_.left(Token.start_) + In.source_.mid(Token.End()),In.options_);
            if (!Base.query_.Valid() || Base.query_.content_ || In.source_.contains('|')) return;
            // 시안의 cnt는 검색어와 제안 값을 합친다. 도크의 로컬 조건은 실행 뒤에 적용한다.
            Base.conditions_.clear();
            Base.field_ = valueField_;
        }
        if (Plan.method_ == CountPlan::Method::Totals && !Base.conditions_.empty()) {
            // 필터는 본 검색에서 수신 뒤 적용하므로 total 요청에는 AND로 직접 포함한다.
            auto Filtered = Plan.candidates_;
            for (auto& Candidate : Filtered) {
                auto& Q = Candidate.query_;
                QString Expression = '<' + Q.expression_ + '>';
                for (const auto& Rule : Base.conditions_) Expression += " <" + Rule + '>';
                const auto WithFilters = ParseQuery(Expression,Q.options_);
                if (!WithFilters.Valid() || WithFilters.Media() || Q.options_ & ~index::DisableInitials) {
                    Plan.method_ = CountPlan::Method::VisibleRows;
                    break;
                }
                Q = WithFilters;
            }
            if (Plan.method_ == CountPlan::Method::Totals) Plan.candidates_ = std::move(Filtered);
        }
        if (session_->Many() && (!Base.field_.isEmpty() || Plan.method_ == CountPlan::Method::Totals
            || Plan.method_ == CountPlan::Method::MediaStream)) {
            askPeers(Plan,Base);
            return;
        }
        counts_->Start(Plan,Base,In.rows_,exhausted_ && !session_->Cache().Stale()
            && rowScope_ == In.scope_ && rowConditions_ == rowFilters());
    }

    CountRequests* SearchWindow::peerCounts(quint32 Source)
    {
        auto& Requests = peerCounts_[Source];
        if (Requests) return Requests;
        Requests = new CountRequests(session_->Reader(Source),this);
        connect(Requests,&CountRequests::counted,this,[this,Source](quint64 G, qsizetype Item, const QString& Count) {
            if (G == generation_ && candidates_.showCounts_ && popup_->isVisible()) tally(Source,Item,Count);
        });
        connect(Requests,&CountRequests::tagsUnavailable,this,[this,Source](quint64 G) {
            if (G != generation_ || !suggesting_) return;
            // 태그를 모르는 PC만 뺀다. 남은 PC가 없을 때만 태그 후보를 거둔다.
            asked_.remove(Source);
            uncounted_ = true;
            if (!asked_.empty()) { showTallies(); return; }
            candidates_.tagsAvailable_ = false;
            updateCompletion();
            search(false);
        });
        connect(Requests,&CountRequests::valuesReady,this,[this,Source](quint64 G, const QStringList& Values) {
            if (G != generation_ || !suggesting_) return;
            peerValues_[Source] = Values;
            QStringList All;
            for (const auto& Each : std::as_const(peerValues_)) for (const auto& Value : Each)
                if (!All.contains(Value,Qt::CaseInsensitive)) All << Value;
            candidates_.tagValues_.insert(valueField_,All);
            updateCompletion();
            showTallies();
            if (!input_.query_.Valid() && choices_.Selectable()) search(false);
        });
        return Requests;
    }

    void SearchWindow::askPeers(const CountPlan& Plan, const SearchInput& Base)
    {
        // 필터의 PC와 드라이브는 PC마다 다르다. 물을 필요가 없는 PC에는 보내지 않는다.
        asked_.clear();
        tallies_.clear();
        uncounted_ = false;
        const auto Scope = SearchScope::Parse(scope_);
        for (const auto& Pc : session_->Computers()) {
            QStringList Conditions;
            const auto* Place = Scope.Find(Pc.id_);
            if (!Place || !peerConditions(Pc.number_,Conditions)) continue;
            // 검색어가 바뀐 직후에는 아직 답하지 않은 상태다. 끊긴 것이 확인된 PC만 뺀다.
            if (Pc.Lost() || Pc.link_ == SearchSession::Pc::Link::Skipped) { uncounted_ = true; continue; }
            auto Mine = Plan;
            auto Input = Base;
            Input.scope_ = Mine.scope_ = Place->folder_;
            const auto Narrow = [&](search::Query& Q) {
                if (Conditions.empty()) return true;
                const auto With = ParseQuery((Q.expression_.isEmpty() ? QString{} : '<' + Q.expression_ + "> ")
                    + Conditions.join(' '),Q.options_);
                if (!With.Valid() || Q.Media() || Q.options_ & ~index::DisableInitials) return false;
                Q = With;
                return true;
            };
            if (Mine.method_ == CountPlan::Method::Totals && !std::all_of(Mine.candidates_.begin(),Mine.candidates_.end(),
                [&](auto& Candidate) { return Narrow(Candidate.query_); })) { uncounted_ = true; continue; }
            asked_.insert(Pc.number_);
            peerCounts(Pc.number_)->Start(Mine,Input);
        }
    }

    void SearchWindow::tally(quint32 Source, qsizetype Item, const QString& Count)
    {
        // 태그 값의 순번은 PC마다 다르다. 그 PC가 준 값으로 만든 목록에서 이름을 찾아 더한다.
        auto Items = choices_.items_;
        if (!valueField_.isEmpty()) {
            auto Mine = candidates_;
            Mine.tagValues_.insert(valueField_,peerValues_.value(Source));
            Items = Suggest(Mine).items_;
        }
        if (Item < 0 || Item >= Items.size()) return;
        tallies_[Items[Item].label_][Source] = Count;
        showTallies();
    }

    void SearchWindow::showTallies()
    {
        for (qsizetype I = 0; I < choices_.items_.size(); ++I) {
            const auto Each = tallies_.constFind(choices_.items_[I].label_);
            if (Each == tallies_.cend()) continue;
            quint64 Sum = 0;
            bool More = uncounted_;
            for (const auto Source : std::as_const(asked_)) {
                const auto Count = Each->constFind(Source);
                if (Count == Each->cend()) {
                    // 값을 다 알려 준 PC에 없는 태그 값은 0개다.
                    const auto Values = peerValues_.constFind(Source);
                    More |= Values == peerValues_.cend() || Values->size() >= CountPlan::MaxCandidates;
                    continue;
                }
                quint64 N = 0;
                for (const auto Ch : *Count) if (Ch.isDigit()) N = N*10 + Ch.digitValue();
                Sum += N;
                More |= Count->contains('+');
            }
            popup_->SetCount(I,choices_.counts_.Display(Sum,!More));
        }
    }

    void SearchWindow::receiveRows()
    {
        const auto& Cache = session_->Cache();
        const auto& Rows = Cache.Rows();
        if (!jump_.isEmpty()) {
            const auto It = std::find_if(Rows.cbegin(),Rows.cend(),[this](const auto& R) {
                return R.path_ == jump_ && R.source_ == jumpSource_;
            });
            if (It != Rows.cend()) { Select(int(It-Rows.cbegin())); jump_.clear(); }
            else if (!Cache.Complete()) { session_->Next(); return; }
            else jump_.clear();
        }
        // 완성 중에는 넓은 검색의 행을 보존한다. 부분 입력으로 좁아져도 다음 확장자와 경로를 제안한다.
        if (suggesting_ && (!candidates_.rows_.empty() || choices_.counts_.method_ == CountPlan::Method::Totals)
            && candidates_.source_ == query_
            && candidates_.source_.mid(choices_.replacement_.start_,choices_.replacement_.length_).contains(':')) return;
        // 진행 중인 캐시에는 다음 페이지가 붙는다. 스냅샷 공유는 완료 후에만 한다.
        if (Cache.Complete()) rows_ = Rows;
        else if (Cache.Received() <= input_.limit_ || rows_.isEmpty()) {
            rows_ = Rows;
            rows_.detach();
        }
        rowScope_ = input_.scope_;
        rowConditions_ = rowFilters();
        exhausted_ = Cache.Complete() && !Cache.Approximate() && input_.query_.expression_.trimmed().isEmpty()
            && !input_.query_.Media() && !input_.query_.content_;
        if (suggesting_ && candidates_.source_ == query_ && valueField_.isEmpty()) {
            candidates_.rows_ = rows_;
            updateCompletion();
        }
    }

    void SearchWindow::acceptCompletion(int Index)
    {
        const auto Item = choices_.items_.at(Index);
        if (Item.disabled_ || edit_->text() != candidates_.source_) return;
        hideCompletion();
        if (Item.savedIndex_ >= 0) {
            restore(prefs_.history_.Saved().at(Item.savedIndex_));
            return;
        }
        if (!Item.jumpPath_.isEmpty()) {
            if (session_->Status() != IndexSession::State::Results) search(true);
            jump_ = Item.jumpPath_;
            jumpSource_ = Item.jumpSource_;
            if (session_->Status() == IndexSession::State::Results) receiveRows();
            return;
        }
        const auto Next = choices_.Apply(edit_->text(),Item);
        {
            QSignalBlocker Block(edit_);
            const auto Range = choices_.replacement_;
            if (Item.whole_) edit_->selectAll();
            else edit_->setSelection(int(Range.start_),int(Range.length_));
            edit_->insert(Item.whole_ ? Next : Next.mid(Range.start_,Next.size()-query_.size()+Range.length_));
            edit_->setCursorPosition(int(Item.cursor_));
        }
        if (Item.keep_) complete(true);
        search(!Item.keep_);
    }
}
