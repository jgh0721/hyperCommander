#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "bookWidgets.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QScrollBar>
#include <QDrag>

namespace hc::books::ui
{

    inline constexpr auto WorkMime = "application/x-hc-book-work";
    QString sortName( Sort Order );

    class BookGrid final : public QWidget
    {
      public:
        BookGrid( ShelfPage* Page, Covers* Cache );
        void Populate( const Listing& Books, const ShelfState& State, const QString& Title, bool Narrow );
        void Refresh();
        QDrag* CreateDrag( int At );
        void RevealSelection();
        int Offset() const { return bar_->value(); }
        std::function<void( Selection, bool )> picked_;
        Handler reset_;

      protected:
        void resizeEvent( QResizeEvent* ) override;
        void enterEvent( QEnterEvent* ) override;
        void leaveEvent( QEvent* ) override;
        void wheelEvent( QWheelEvent* ) override;
        void paintEvent( QPaintEvent* ) override;
        void keyPressEvent( QKeyEvent* ) override;
        void inputMethodEvent( QInputMethodEvent* ) override;
        void contextMenuEvent( QContextMenuEvent* ) override;

      private:
        struct Item
        {
            int work_, part_;
            QRect rect_;
        };
        void jumpToTitle( QString Text );
        void arrange();
        void display();
        void paintItem( QPainter& P, int At );
        void select( int At, bool Read );
        void menu( int At, QPoint Global );
        void drag( int At );
        void drawList( QPainter& P, const QRect& R, const Work* Book, const Volume* Part, bool Chosen = false );
        void drawSpine( QPainter& P, const QRect& R, const Work& Book, const Volume& Part, bool Chosen );
        void drawSmall( QPainter& P, const QRect& R, const Work& Book, const Volume& Part, bool Continuing, bool Chosen );
        bool grouped() const;
        ShelfPage* page_;
        Covers* cache_;
        Listing books_;
        ShelfState state_;
        QString title_;
        bool narrow_ = false;
        View mode_ = View::Cover;
        int selected_ = -1, top_ = 0, columns_ = 1;
        QList<Item> items_;
        QScrollBar* bar_;
        QList<QAbstractButton*> pool_;
        QList<QAbstractButton*> continuing_;
        Button* resetButton_;
    };
}
