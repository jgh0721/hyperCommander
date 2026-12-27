#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHeaderView>
#include <QStyledItemDelegate>
#include <QTreeView>
#include <QVariant>

namespace hc::document
{
    // 문서 개요의 트리. 빠른 보기에서는 펼침 표시 없이 제목만 한 줄씩 보인다(SimplifyOutlineTree).
    template <class Base>
    class OutlineTree final : public Base
    {
    public:
        using Base::Base;
    protected:
        void drawBranches( QPainter* Painter, const QRect& Rect, const QModelIndex& Index ) const override
        {
            if( !this->property( "hc.plainOutline" ).toBool() ) Base::drawBranches( Painter, Rect, Index );
        }
    };

    class OutlineRowDelegate final : public QStyledItemDelegate
    {
    public:
        using QStyledItemDelegate::QStyledItemDelegate;
        QSize sizeHint( const QStyleOptionViewItem& Option, const QModelIndex& Index ) const override
        {
            auto Size = QStyledItemDelegate::sizeHint( Option, Index );
            Size.setHeight( qMax( 30, Size.height() ) );
            return Size;
        }
    };

    inline void SimplifyOutlineTree( QTreeView* Tree )
    {
        Tree->setProperty( "hc.plainOutline", true );
        Tree->setHeaderHidden( true );
        Tree->setIndentation( 16 );
        Tree->setFrameShape( QFrame::NoFrame );
        Tree->setItemDelegate( new OutlineRowDelegate( Tree ) );
    }
}
