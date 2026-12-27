#pragma once

/// 모듈

/// UIs
#include "diffEngine.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractScrollArea>
#include <QCache>
#include <QTextLayout>
#include <QTimer>
#include <limits>

/// 비교한 줄을 그리는 자리. 보이는 줄만 배치하므로 수십만 줄에서도 스크롤이 줄 수와 관계없다.
namespace hc::git::ui
{
    class DiffCanvas final : public QAbstractScrollArea
    {
        Q_OBJECT
    public:
        explicit DiffCanvas( QWidget* Parent = nullptr );
        ~DiffCanvas() override;
        /// 둘은 한 짝이다. 비우면 고른 글도 사라지므로 앞 파일의 글을 복사할 수 없다.
        void                Set( std::shared_ptr<const DiffContent> Content, std::shared_ptr<const DiffRows> Rows );
        /// 줄 안에서 바뀐 부분을 짙게 칠할지. 시안에서 도구 줄이 있는 화면만 칠한다.
        void                SetInlineMarks( bool Visible );
        [[nodiscard]] int   Changes() const { return int( rows_->changes_.size() ); }
        /// 지금 자리의 차이. 첫 차이보다 위를 보고 있으면 -1.
        [[nodiscard]] int   CurrentChange() const { return change_; }
        /// Mark 는 어느 줄인지 왼쪽에 표시할지. 짧은 파일은 화면이 움직이지 않아 표시가 없으면 어디로 갔는지 모른다.
        void                GoTo( int Change, bool Mark );
        /// 이전( -1 ) · 다음( 1 ) 차이. 없으면 -1.
        [[nodiscard]] int   Target( int Direction ) const;
        [[nodiscard]] int   Rows() const { return int( rows_->rows_.size() ); }
        [[nodiscard]] DiffView::Mode Mode() const { return rows_->mode_; }
        [[nodiscard]] QString SelectedText() const;
        void                SelectAll();
        /// 화면 읽기에 알리는 지금 줄: 번호 · 종류 · 글.
        [[nodiscard]] QString Reading() const { return describe( reading_ ); }
    signals:
        void                sigStep( int Direction );       // N · P
        void                sigMoved();
    protected:
        void                paintEvent( QPaintEvent* Event ) override;
        void                resizeEvent( QResizeEvent* Event ) override;
        void                keyPressEvent( QKeyEvent* Event ) override;
        void                mousePressEvent( QMouseEvent* Event ) override;
        void                mouseMoveEvent( QMouseEvent* Event ) override;
        void                mouseReleaseEvent( QMouseEvent* Event ) override;
        void                mouseDoubleClickEvent( QMouseEvent* Event ) override;
        void                contextMenuEvent( QContextMenuEvent* Event ) override;
        void                changeEvent( QEvent* Event ) override;
        void                scrollContentsBy( int Dx, int Dy ) override;
        void                focusInEvent( QFocusEvent* Event ) override;
    private:
        /// column_ 의 두 끝값. 잘라서 그린 긴 줄에서도 원본의 끝까지, 모두 선택이면 파일 끝의 줄바꿈까지 뜻한다.
        static constexpr int LineEnd = std::numeric_limits<int>::max() - 1, FileEnd = std::numeric_limits<int>::max();
        struct Place { int row_ = -1, column_ = 0; auto operator<=>( const Place& ) const = default; };
        struct Laid { QTextLayout text_; int letters_ = 0; bool cut_ = false; };     // letters_ 는 줄임표를 뺀 글자 수
        struct Lane { int left_ = 0, right_ = 0, number_ = 0, text_ = 0; };      // 한쪽 칸: 왼쪽 끝, 오른쪽 끝, 줄 번호의 오른쪽 끝, 글의 왼쪽 끝
        [[nodiscard]] Lane  lane( int Side ) const;
        [[nodiscard]] bool  split() const { return Mode() == DiffView::Mode::SideBySide; }
        [[nodiscard]] int   page() const;
        [[nodiscard]] int   lead() const;                           // 차이로 갈 때 위에 남기는 줄
        [[nodiscard]] std::pair<int, int> span( int Change ) const; // 그 차이의 첫 줄과 끝 다음 줄
        [[nodiscard]] QString describe( int Row ) const;
        /// 읽는 줄을 정하고, 앞서 알린 줄과 다르면 화면 읽기에 알린다. Away 면 포커스가 다른 곳에 있어도 알린다( 단추로 옮긴 때 ).
        void                read( int Row, bool Away = false );
        void                follow();                               // 손으로 스크롤한 뒤 지금 차이를 다시 찾는다
        void                grow( qreal Width ) const;
        [[nodiscard]] int   lineOf( int Row, int Side ) const;      // 그 줄이 보이는 쪽의 줄 번호. 없으면 -1
        [[nodiscard]] int   sideOf( int Row, int Side ) const;      // 나란히가 아니면 줄마다 쪽이 정해진다
        [[nodiscard]] Laid* layout( int Side, int Line ) const;
        [[nodiscard]] Place hit( const QPoint& At, int Side ) const;
        [[nodiscard]] std::pair<Place, Place> selection() const;
        void                measure();
        void                updateBars();
        void                hatch( QPainter& Painter, const QRect& Rect ) const;
        void                copy() const;
        void                autoScroll();

        std::shared_ptr<const DiffContent> content_;
        std::shared_ptr<const DiffRows> rows_;      // 비었을 때에도 빈 묶음을 가리킨다
        mutable QCache<qint64, Laid> layouts_{ 600 };
        QFont               font_, numbers_;
        int                 line_ = 20, letter_ = 8, digit_ = 7, digits_ = 1, change_ = -1, reading_ = 0, told_ = -1;     // told_ 는 마지막으로 알린 줄
        mutable int         widest_ = 0;            // 가로 스크롤할 폭. 어림에서 시작해 그린 줄의 실제 폭으로 늘린다
        bool                marks_ = true, marked_ = false, jumping_ = false;
        bool                moving_ = false;        // 읽을 줄을 따로 정하는 중. 스크롤은 그 줄을 바꾸지 않는다
        int                 side_ = 1;              // 고르기를 시작한 쪽
        Place               anchor_, caret_;
        QPoint              mouse_;
        QTimer              scrollTimer_;
    };
}
