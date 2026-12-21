#pragma once

/// 모듈
#include "core/refineStack.hpp"
#include "queryEdit.hpp"

class QAbstractButton;

namespace hc::search
{
    class RefineBar final : public QWidget
    {
        Q_OBJECT
    public:
        explicit RefineBar(QWidget* Parent);
        void Toggle();
        void Escape();
        void Update(const QString& Query, const QList<qsizetype>& Counts, qsizetype Remaining,
            RefinePlan::Action Mode, bool Fetching, const QString& Error);
        RefineStack& Stack() { return stack_; }
        SearchQueryEdit* Edit() const { return edit_; }
    signals:
        void changed();
        void fetch();

    protected:
        void paintEvent(QPaintEvent*) override;
        bool eventFilter(QObject* Target, QEvent* Event) override;
        void resizeEvent(QResizeEvent*) override;

    private:
        void sync();
        void arrange();
        RefineStack stack_{Query{}};
        SearchQueryEdit* edit_;
        QAbstractButton *close_, *fetch_;
        struct Crumb { QString title_, count_; QRect box_; };
        QList<Crumb> crumbs_;
        QList<QAbstractButton*> links_;
        QString remaining_, hint_, error_;
    };
}
