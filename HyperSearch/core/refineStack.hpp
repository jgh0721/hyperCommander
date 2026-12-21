#pragma once

/// 모듈
#include "querySyntax.hpp"

namespace hc::search
{
    struct RefinePlan {
        enum class Action { Base, Requery, Filter, FilterAndFetch };
        Action action_ = Action::Base;
        Query query_;
        QList<qsizetype> rows_, counts_;
        Diagnostic error_;
    };

    class RefineStack
    {
    public:
        explicit RefineStack(Query Base) : base_(std::move(Base)) {}
        void SetBase(Query Base) { base_ = std::move(Base); }
        void Open() { open_ = true; }
        bool IsOpen() const { return open_; }
        void Edit(QString Value) { edit_ = std::move(Value); }
        bool Push();
        bool Backspace();
        void ReturnTo(qsizetype Count);
        void Close();
        const QStringList& Steps() const { return steps_; }
        const QString& Editing() const { return edit_; }
        // Rows는 기본 검색에서 받은 공개 행이다. 단계별 수는 조건 묶음보다 먼저 센다.
        RefinePlan Plan(const QList<index::SearchRow>& Rows, bool Complete) const;

    private:
        Query base_;
        QStringList steps_;
        QString edit_;
        bool open_ = false;
    };
}
