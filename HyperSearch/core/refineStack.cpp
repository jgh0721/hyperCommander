#include "stdafx.h"
#include "refineStack.hpp"

/// 모듈
#include "searchText.hpp"

namespace hc::search
{
    static bool hasTag(const Query& Q)
    {
        return std::ranges::any_of(Q.tokens_, [](const Token& T) {
            const auto* Key = index::FindQueryKey(T.key_);
            return Key && Key->key_ == index::QueryKey::Tag;
        });
    }

    bool RefineStack::Push()
    {
        const auto Q = ParseQuery(edit_.trimmed());
        if (!open_ || Q.source_.isEmpty() || !Q.Valid() || Q.content_ || hasTag(Q)) return false;
        steps_.append(Q.source_);
        edit_.clear();
        return true;
    }

    bool RefineStack::Backspace()
    {
        if (!open_ || !edit_.isEmpty() || steps_.isEmpty()) return false;
        steps_.removeLast();
        return true;
    }

    void RefineStack::ReturnTo(qsizetype Count)
    {
        if (Count < 0 || Count > steps_.size()) return;
        steps_.resize(Count);
        edit_.clear();
    }

    void RefineStack::Close()
    {
        ReturnTo(0);
        open_ = false;
    }

    RefinePlan RefineStack::Plan(const QList<index::SearchRow>& Rows, bool Complete) const
    {
        RefinePlan Result;
        Result.query_ = base_;
        if (!base_.Valid()) { Result.error_ = base_.error_; return Result; }
        auto Steps = steps_;
        if (open_ && !edit_.trimmed().isEmpty()) Steps.append(edit_.trimmed());
        Result.counts_.append(Rows.size());
        Result.rows_.reserve(Rows.size());
        for (qsizetype I = 0; I < Rows.size(); ++I) Result.rows_.append(I);
        if (Steps.empty()) return Result;

        // 전역 옵션은 기본 이름 식에만 적용한다. 기본 태그 조건은 그대로 둔다.
        std::optional<QString> Combined;
        if (!Complete && !base_.content_) Combined = base_.expression_;
        auto Flags = base_.options_;
        qsizetype Length = base_.source_.size();
        for (const auto& Step : Steps) {
            const auto Q = ParseQuery(Step);
            if (hasTag(Q)) {
                Result.error_ = {{0, Step.size()}, text::TagStep};
                Combined.reset();
                break;
            }
            if (!Q.Valid() || Q.content_) {
                Result.error_ = Q.content_ ? Diagnostic{{0, Step.size()}, text::ContentPosition} : Q.error_;
                Combined.reset();
                break;
            }
            if (Combined) {
                Length += 1 + Step.size();
                Combined = index::RefineQuery(*Combined, Flags, Q.expression_);
                Flags = 0;
                if (Length > 4096 || !Combined
                    || (base_.Media() && Combined->contains('|'))
                    || !index::SearchExpression(*Combined, true).Valid()) Combined.reset();
            }
            const index::SearchExpression Test(Q.expression_, true);
            Result.rows_.removeIf([&](qsizetype I) {
                const auto& Row = Rows[I];
                return !Test.Matches(FileName(Row.path_), Row);
            });
            Result.counts_.append(Result.rows_.size());
        }
        if (Combined) {
            Result.action_ = RefinePlan::Action::Requery;
            Result.query_.expression_ = *Combined;
            Result.query_.tags_.names_ = *Combined;
            Result.query_.options_ = 0;
        } else Result.action_ = Complete ? RefinePlan::Action::Filter : RefinePlan::Action::FilterAndFetch;
        return Result;
    }
}
