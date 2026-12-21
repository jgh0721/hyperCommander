#pragma once

/// 모듈
#include "core/querySyntax.hpp"

/// 외부 라이브러리
#include <fmwidgets/FindBox.h>

namespace hc::search
{
    class SearchQueryEdit final : public fm::ui::FindBox
    {
        Q_OBJECT
    public:
        explicit SearchQueryEdit(QWidget* Parent);
        bool Composing() const { return composing_; }
        void SetSyntax(const Query& Parsed);

    signals:
        void committed();
        void composing();

    protected:
        void inputMethodEvent(QInputMethodEvent* Event) override;
        void focusInEvent(QFocusEvent* Event) override;
        void focusOutEvent(QFocusEvent* Event) override;

    private:
        void schedule();
        QList<Span> spans_;
        bool composing_ = false, applying_ = false, scheduled_ = false;
    };
}
