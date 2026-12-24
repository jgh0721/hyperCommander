#pragma once

/// 모듈
/// UIs
/// 기타 헤더파일
/// 고유 라이브러리
/// 공통 라이브러리
/// 외부 라이브러리
/// 선언 헤더파일들
/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QHeaderView>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QTableView>

namespace hc::comic
{
    // Text, check boxes and pictures of a cell begin below the text of the header.
    class CellDelegate : public QStyledItemDelegate
    {
    public:
        using QStyledItemDelegate::QStyledItemDelegate;
        static constexpr int Pad = 5;
        void paint(QPainter* Paint, const QStyleOptionViewItem& Option, const QModelIndex& Index) const override
        {
            auto Whole = Option; initStyleOption(&Whole, Index); Whole.text.clear(); Whole.icon = {};
            Whole.features &= ~(QStyleOptionViewItem::HasDisplay | QStyleOptionViewItem::HasDecoration | QStyleOptionViewItem::HasCheckIndicator);
            const auto* Style = Option.widget ? Option.widget->style() : QApplication::style(); Style->drawControl(QStyle::CE_ItemViewItem, &Whole, Paint, Option.widget);
            auto Inner = inner(Option); Inner.state &= ~QStyle::State_HasFocus; QStyledItemDelegate::paint(Paint, Inner, Index);
        }
        QSize sizeHint(const QStyleOptionViewItem& Option, const QModelIndex& Index) const override { return QStyledItemDelegate::sizeHint(Option.rect.width() > 2 * Pad ? inner(Option) : Option, Index) + QSize(2 * Pad, 0); }
    protected:
        bool editorEvent(QEvent* Event, QAbstractItemModel* Model, const QStyleOptionViewItem& Option, const QModelIndex& Index) override { return QStyledItemDelegate::editorEvent(Event, Model, inner(Option), Index); }
    private:
        static QStyleOptionViewItem inner(QStyleOptionViewItem Option) { Option.rect.adjust(Pad, 0, -Pad, 0); return Option; }
    };
    // "–": nothing happens to this row, or nothing yet.
    inline QIcon DashIcon(const QColor& Colour)
    {
        QPixmap Out(32, 32); Out.setDevicePixelRatio(2); Out.fill(Qt::transparent);
        { QPainter Paint(&Out); Paint.fillRect(QRectF(4, 7.5, 8, 1.5), Colour); }
        return QIcon(Out);
    }
    // The look of the tables with values: 32 high rows without lines, one row at a time.
    inline void DressTable(QTableView* Table)
    {
        const int Row = qMax(32, Table->fontMetrics().height() + 10);
        Table->verticalHeader()->hide(); Table->verticalHeader()->setMinimumSectionSize(Row); Table->verticalHeader()->setDefaultSectionSize(Row); Table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        Table->horizontalHeader()->setFixedHeight(Row); Table->horizontalHeader()->setHighlightSections(false); Table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter); Table->horizontalHeader()->setSectionsMovable(false);
        Table->setShowGrid(false); Table->setWordWrap(false); Table->setSelectionBehavior(QAbstractItemView::SelectRows); Table->setSelectionMode(QAbstractItemView::SingleSelection); Table->setCornerButtonEnabled(false);
        Table->setTabKeyNavigation(false); Table->setItemDelegate(new CellDelegate(Table));
    }
    // The height which shows this many rows. The style decides how high a row is.
    inline int TableHeight(const QTableView* Table, int Rows)
    {
        const int Row = Table->model() && Table->model()->rowCount() ? Table->rowHeight(0) : qMax(Table->verticalHeader()->defaultSectionSize(), Table->verticalHeader()->minimumSectionSize());
        return Row * Rows + Table->horizontalHeader()->height() + 2 * Table->frameWidth();
    }
}
