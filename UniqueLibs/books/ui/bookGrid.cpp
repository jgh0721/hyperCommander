#include "stdafx.h"
#include "bookGrid.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QDateTime>
#include <QDrag>
#include <QMimeData>
#include <QMouseEvent>
#include <QContextMenuEvent>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QInputMethodEvent>
#include <QPainterPath>

namespace hc::books::ui
{

    static QString gridTitle( const Work& W, const Volume& V, bool IncludeVolume )
    {
        return IncludeVolume && W.volumes_.size() > 1 ? QObject::tr( "%1 %2" ).arg( W.metadata_.title_, V.metadata_.number_ )
                                                      : W.metadata_.title_;
    }
    QString sortName( Sort Order )
    {
        return QStringList{ QObject::tr( "최근 읽은 순" ), QObject::tr( "제목 순" ), QObject::tr( "작가 순" ),
                            QObject::tr( "넣은 날 순" ), QObject::tr( "별점 순" ) }
            .value( int( Order ) );
    }

    static bool modifiedEnter( const QKeyEvent* E )
    {
        return ( E->key() == Qt::Key_Return || E->key() == Qt::Key_Enter ) &&
               ( E->modifiers() & ( Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier ) );
    }

    class Tile final : public QAbstractButton
    {
      public:
        explicit Tile( QWidget* Parent ) : QAbstractButton( Parent )
        {
            setFocusPolicy( Qt::ClickFocus );
            setAttribute( Qt::WA_Hover );
        }
        std::function<void( QPainter& )> draw_;
        Handler open_, drag_;
        std::function<void( QPoint )> menu_;

      protected:
        void paintEvent( QPaintEvent* ) override
        {
            QPainter P( this );
            if ( draw_ )
                draw_( P );
            if ( hasFocus() && testAttribute( Qt::WA_KeyboardFocusChange ) )
            {
                P.setPen( QPen( color( T::Focus ), 2 ) );
                P.drawRect( rect().adjusted( 1, 1, -2, -2 ) );
            }
        }
        void mousePressEvent( QMouseEvent* E ) override
        {
            start_ = E->position().toPoint();
            QAbstractButton::mousePressEvent( E );
        }
        void mouseMoveEvent( QMouseEvent* E ) override
        {
            if ( drag_ && isDown() && ( E->position().toPoint() - start_ ).manhattanLength() >= QApplication::startDragDistance() )
            {
                setDown( false );
                drag_();
                return;
            }
            QAbstractButton::mouseMoveEvent( E );
        }
        void mouseDoubleClickEvent( QMouseEvent* E ) override
        {
            if ( open_ && E->button() == Qt::LeftButton )
            {
                setDown( false );
                open_();
                return;
            }
            QAbstractButton::mouseDoubleClickEvent( E );
        }
        void contextMenuEvent( QContextMenuEvent* E ) override
        {
            if ( menu_ )
                menu_( E->reason() == QContextMenuEvent::Keyboard ? mapToGlobal( rect().center() ) : E->globalPos() );
        }
        void keyPressEvent( QKeyEvent* E ) override
        {
            if ( modifiedEnter( E ) )
            {
                E->ignore();
                return;
            }
            if ( E->key() == Qt::Key_Return || E->key() == Qt::Key_Enter )
            {
                if ( open_ )
                    open_();
                else
                    click();
                return;
            }
            QAbstractButton::keyPressEvent( E );
        }

      private:
        QPoint start_;
    };
    BookGrid::BookGrid( ShelfPage* Page, Covers* Cache ) : page_( Page ), cache_( Cache )
    {
        setAccessibleName( QObject::tr( "책장" ) );
        setObjectName( "bookGrid" );
        setAttribute( Qt::WA_InputMethodEnabled );
        setFocusPolicy( Qt::StrongFocus );
        bar_ = new QScrollBar( Qt::Vertical, this );
        bar_->setAccessibleName( QObject::tr( "책장 스크롤" ) );
        bar_->setSingleStep( 40 );
        connect( bar_, &QScrollBar::valueChanged, this, [this]( int Offset ) {
            state_.scroll_ = Offset;
            display();
        } );
        resetButton_ = button( QObject::tr( "필터 지우기" ), [this] { reset_(); } );
        resetButton_->setParent( this );
        for ( int I = 0; I < 4; ++I )
        {
            auto* B = new Tile( this );
            B->setFocusPolicy( Qt::StrongFocus );
            B->hide();
            B->draw_ = [this, I, B]( QPainter& P ) {
                if ( I >= books_.continuing_.size() )
                    return;
                const auto& W = books_.continuing_.at( I );
                int V = current( W );
                if ( V < 0 )
                    return;
                drawSmall( P, B->rect(), W, W.volumes_[V], true, B->underMouse() );
            };
            connect( B, &Tile::clicked, this, [this, I] {
                if ( I >= books_.continuing_.size() )
                    return;
                const auto& W = books_.continuing_.at( I );
                if ( int V = current( W ); V >= 0 )
                    picked_( { W.id_, W.volumes_[V].id_ }, true );
            } );
            continuing_ << B;
        }
    }
    bool BookGrid::grouped() const
    {
        return state_.grouped_ && mode_ != View::Spine;
    }
    void BookGrid::Populate( const Listing& Books, const ShelfState& State, const QString& Title, bool Narrow )
    {
        books_ = Books;
        state_ = State;
        title_ = Title;
        narrow_ = Narrow;
        mode_ = Narrow ? View::List : state_.view_;
        selected_ = -1;
        items_.clear();
        items_.reserve( grouped() ? Books.works_.size() : Books.volumeCount_ );
        for ( int I = 0; I < Books.works_.size(); ++I )
        {
            const auto& W = Books.works_[I];
            int Current = current( W );
            if ( Current < 0 )
                continue;
            if ( W.id_ == State.selection_.workId_ )
                selected_ = int( items_.size() ) + ( grouped() ? 0 : current( W, State.selection_.volumeId_ ) );
            if ( grouped() )
                items_.append( { I, Current, {} } );
            else
                for ( int V = 0; V < W.volumes_.size(); ++V )
                    items_.append( { I, V, {} } );
        }
        arrange();
    }
    void BookGrid::arrange()
    {
        int Width = width();
        bool Cont = mode_ != View::List && state_.query_.category_ == "all" && conditions( state_.query_ ).isEmpty() &&
                    !books_.continuing_.isEmpty() && !items_.isEmpty();
        top_ = Cont ? 160 : 0;
        columns_ = 1;
        int End = 0;
        if ( mode_ == View::Cover )
        {
            columns_ = qMax( 1, ( Width - 34 + 16 ) / 136 );
            int I = 0;
            for ( auto& Item : items_ )
            {
                int X = 17 + qRound( ( I % columns_ ) * double( Width - 34 - 120 ) / qMax( 1, columns_ - 1 ) );
                Item.rect_ = QRect( X - 5, top_ + I / columns_ * 240, 136, 240 );
                ++I;
            }
            End = top_ + ( ( I + columns_ - 1 ) / columns_ ) * 240;
        }
        else if ( mode_ == View::Spine )
        {
            int X = 17, Y = top_;
            for ( auto& Item : items_ )
            {
                const auto& W = books_.works_.at( Item.work_ );
                auto K = W.volumes_.at( Item.part_ ).kind_;
                int Size = K == Kind::Pdf ? 34 : K == Kind::Epub ? 30 : 28;
                int Gap = Item.part_ + 1 == W.volumes_.size() ? 14 : 0;
                if ( X > 17 && X + Size + Gap > Width - 17 )
                {
                    X = 17;
                    Y += 232;
                }
                Item.rect_ = QRect( X, Y, Size, 232 );
                X += Size + 2 + Gap;
            }
            End = Y + 232;
        }
        else
        {
            End = narrow_ ? 0 : 32;
            for ( auto& Item : items_ )
            {
                Item.rect_ = QRect( 0, End, Width, narrow_ ? 72 : 40 );
                End += Item.rect_.height();
            }
        }
        bar_->setGeometry( Width - 7, 0, 7, height() );
        bar_->setPageStep( height() );
        {
            // 필터 칩이 재배치될 때 잠깐 늘어난 표시 영역 때문에 복원할 위치가 잘리지 않도록 한다.
            const QSignalBlocker Block( bar_ );
            bar_->setRange( 0, items_.isEmpty() ? 0 : qMax( 0, End + ( narrow_ ? 0 : 16 ) - height() ) );
            bar_->setValue( state_.scroll_ );
        }
        display();
    }
    void BookGrid::resizeEvent( QResizeEvent* )
    {
        arrange();
    }
    void BookGrid::enterEvent( QEnterEvent* )
    {
        bar_->setVisible( bar_->maximum() > 0 );
        bar_->raise();
    }
    void BookGrid::leaveEvent( QEvent* )
    {
        bar_->hide();
    }
    void BookGrid::wheelEvent( QWheelEvent* E )
    {
        bar_->setValue( bar_->value() - ( E->pixelDelta().isNull() ? E->angleDelta().y() : E->pixelDelta().y() ) );
    }
    void BookGrid::Refresh()
    {
        update();
        for ( auto* B : pool_ )
            B->update();
        for ( auto* B : continuing_ )
            B->update();
    }
    void BookGrid::display()
    {
        int Y = bar_->value();
        int Card = ( width() - 34 - 24 ) / 4;
        for ( int I = 0; I < 4; ++I )
        {
            auto* B = continuing_[I];
            bool Shown = top_ > 0 && Y < 112 && I < books_.continuing_.size();
            if ( Shown )
            {
                B->setAccessibleName( QObject::tr( "이어 읽기 %1" ).arg( books_.continuing_.at( I ).metadata_.title_ ) );
                B->setGeometry( 17 + I * ( Card + 8 ), 40 - Y, Card, 72 );
                B->update();
            }
            setBookVisible( B, Shown, this );
        }
        // 논리 좌표는 모두 보존하고 화면에 걸친 행의 단추만 재사용한다.
        int Used = 0;
        auto Begin =
            std::lower_bound( items_.cbegin(), items_.cend(), Y, []( const Item& I, int Y ) { return I.rect_.bottom() < Y; } );
        for ( auto It = Begin; It != items_.cend() && It->rect_.top() < Y + height(); ++It )
        {
            if ( Used == pool_.size() )
            {
                auto* B = new Tile( this );
                pool_ << B;
                auto Id = [B] { return B->property( "index" ).toInt(); };
                B->draw_ = [this, B, Id]( QPainter& P ) {
                    if ( B->underMouse() && mode_ == View::List )
                        P.fillRect( B->rect(), color( T::Tint ) );
                    paintItem( P, Id() );
                };
                connect( B, &Tile::clicked, this, [this, Id] {
                    setFocus( Qt::MouseFocusReason );
                    select( Id(), false );
                } );
                B->open_ = [this, Id] { select( Id(), true ); };
                B->menu_ = [this, Id]( QPoint At ) { menu( Id(), At ); };
                B->drag_ = [this, Id] { drag( Id() ); };
            }
            auto* B = pool_[Used++];
            const auto& W = books_.works_.at( It->work_ );
            const auto& V = W.volumes_[It->part_];
            const auto Title = !grouped() && W.volumes_.size() > 1 ? QObject::tr( "%1 %2" ).arg( W.metadata_.title_, number( V ) )
                                                                   : W.metadata_.title_;
            auto Name = QObject::tr( "%1, %2" ).arg( Title, caption( W, V, grouped() ) );
            B->setAccessibleName( Name );
            B->setToolTip( Name );
            B->setProperty( "index", int( It - items_.cbegin() ) );
            QRect Geometry = It->rect_.translated( 0, -Y );
            if ( mode_ == View::Spine && It - items_.cbegin() == selected_ )
            {
                Geometry.adjust( -4, 0, 4, 0 );
                B->raise();
            }
            B->setGeometry( Geometry );
            B->show();
            B->update();
        }
        for ( int I = Used; I < pool_.size(); ++I )
            setBookVisible( pool_[I], false, this );
        setBookVisible( resetButton_, items_.isEmpty(), this );
        resetButton_->adjustSize();
        resetButton_->move( ( width() - resetButton_->width() ) / 2, qMax( 0, qMin( 210, height() / 2 ) + 24 ) );
        bar_->setVisible( bar_->maximum() > 0 && underMouse() );
        bar_->raise();
        update();
    }
    void BookGrid::paintEvent( QPaintEvent* )
    {
        QPainter P( this );
        P.fillRect( rect(), color( T::Surface ) );
        P.translate( 0, -bar_->value() );
        if ( items_.isEmpty() )
        {
            int Mid = qMin( 210, height() / 2 );
            line( P, QRect( 8, Mid - 54, width() - 16, 24 ), QObject::tr( "조건에 맞는 책이 없습니다" ), T::Fg, 16, true,
                  Qt::AlignCenter );
            line( P, QRect( 8, Mid - 14, width() - 16, 22 ),
                  QObject::tr( "%1에서 %2 조건으로 찾았습니다." ).arg( title_, conditions( state_.query_ ).join( " · " ) ), T::Fg2,
                  15, false, Qt::AlignCenter );
            return;
        }
        if ( top_ )
        {
            line( P, QRect( 17, 0, width() - 34, 40 ), QObject::tr( "이어 읽기" ), T::Fg, 15, true );
            int Length = qMin( width() / 2, QFontMetrics( face( 15, true ) ).horizontalAdvance( title_ ) );
            line( P, QRect( 17, 120, Length + 1, 40 ), title_, T::Fg, 15, true );
            line( P, QRect( 25 + Length, 120, 200, 40 ), sortName( state_.query_.sort_ ), T::Fg2, 12 );
        }
        if ( mode_ == View::List )
        {
            if ( !narrow_ )
                drawList( P, QRect( 0, 0, width(), 32 ), nullptr, nullptr );
            return;
        }
        int Step = mode_ == View::Cover ? 240 : 232;
        int End = qMin( height() + bar_->value(), items_.constLast().rect_.bottom() + 1 );
        for ( int Y = top_ + qMax( 0, ( bar_->value() - top_ ) / Step ) * Step; Y < End; Y += Step )
        {
            int Ledge = Y + ( mode_ == View::Cover ? 183 : 212 );
            int H = mode_ == View::Cover ? 4 : 6;
            P.fillRect( 8, Ledge, width() - 16, H, ledge() );
            P.fillRect( 8, Ledge + H, width() - 16, 1, ledge( true ) );
        }
    }
    void BookGrid::drawSmall( QPainter& P, const QRect& R, const Work& W, const Volume& V, bool Continuing, bool Chosen )
    {
        int Left = Continuing ? 8 : 16;
        int Text = Continuing ? 55 : 67;
        int Width = R.width() - Left - Text - ( Continuing ? 0 : 2 );
        if ( Continuing )
        {
            P.setRenderHint( QPainter::Antialiasing );
            P.setPen( color( Chosen ? T::Accent : T::Line ) );
            P.setBrush( color( T::Surface ) );
            P.drawRoundedRect( QRectF( R ).adjusted( .5, .5, -.5, -.5 ), 8, 8 );
        }
        else
        {
            if ( Chosen )
                P.fillRect( R, color( T::AccentSoft ) );
            P.fillRect( 0, 71, R.width(), 1, color( T::Grid ) );
        }
        cache_->Paint( P, { Left, 8, 39, 56 }, W, V );
        line( P, { Text, Continuing ? 12 : 14, Width, 20 }, gridTitle( W, V, Continuing || !grouped() ) );
        auto& Pos = V.reading_.position_;
        QString Sub = caption( W, V, grouped() );
        if ( Continuing )
        {
            Sub = V.kind_ == Kind::Epub || Pos.pageCount_ <= 0
                      ? percent( V )
                      : ( V.episodic_ ? QObject::tr( "%1 / %2화" ) : QObject::tr( "%1 / %2쪽" ) )
                            .arg( Pos.page_ + 1 )
                            .arg( Pos.pageCount_ );
            if ( V.reading_.lastReadMs_ )
                Sub = QObject::tr( "%1 · %2" ).arg( Sub, dateText( V.reading_.lastReadMs_ ) );
        }
        line( P, { Text, 34, Width, 16 }, Sub, T::Fg2, 12 );
        progress( P, { Text, Continuing ? 56 : 54, Width, 4 }, Continuing || !grouped() ? fraction( V ) : progressOf( W ) );
    }
    void BookGrid::drawList( QPainter& P, const QRect& R, const Work* Book, const Volume* Part, bool Chosen )
    {
        bool Wide = state_.layout_ == Layout::ShelfWide;
        auto Sizes = Wide ? QList<int>{ 160, 88, 200, 120, 112 } : QList<int>{ 96, 72, 144, 96, 80 };
        int First = R.width();
        for ( auto Size : Sizes )
            First -= Size;
        Sizes.prepend( First );
        if ( !Book )
        {
            QLinearGradient G( 0, 0, 0, 32 );
            G.setColorAt( 0, color( T::Head ) );
            G.setColorAt( 1, color( T::Alt ) );
            P.fillRect( R, G );
            int X = 0, I = 0;
            for ( auto Text : QStringList{ QObject::tr( "제목" ), QObject::tr( "작가" ), QObject::tr( "종류" ),
                                           QObject::tr( "읽은 정도" ), QObject::tr( "별점" ), QObject::tr( "넣은 날" ) } )
            {
                int Size = Sizes[I++];
                line( P, { X + ( X ? 8 : 16 ), 0, Size - 16, 32 }, Text );
                X += Size;
                P.fillRect( X - 1, 0, 1, 32, color( T::Line ) );
            }
            P.fillRect( 0, 31, width(), 1, color( T::Line ) );
            return;
        }
        const auto& W = *Book;
        const auto& V = *Part;
        if ( Chosen )
            P.fillRect( R, color( T::AccentSoft ) );
        P.fillRect( 0, 39, width(), 1, color( T::Grid ) );
        cache_->Paint( P, { 16, 4, 22, 32 }, W, V );
        auto Title = gridTitle( W, V, !grouped() );
        bool Series = grouped() && W.volumes_.size() > 1;
        auto Badge = QObject::tr( "%1권" ).arg( W.volumes_.size() );
        int BWidth = QFontMetrics( face( 12 ) ).horizontalAdvance( Badge ) + 16;
        int WTitle = First - 54 - ( Series ? BWidth + 8 : 0 );
        line( P, { 46, 0, WTitle, 40 }, Title );
        if ( Series && WTitle > 0 )
        {
            QRect B( 54 + qMin( WTitle, QFontMetrics( face() ).horizontalAdvance( Title ) ), 12, BWidth, 16 );
            P.setPen( Qt::NoPen );
            P.setBrush( color( T::Head ) );
            P.setRenderHint( QPainter::Antialiasing );
            P.drawRoundedRect( B, 8, 8 );
            line( P, B, Badge, T::Fg2, 12, false, Qt::AlignCenter );
        }
        int X = First + 8;
        line( P, { X, 0, Sizes[1] - 16, 40 }, W.metadata_.author_.isEmpty() ? "—" : W.metadata_.author_ );
        X += Sizes[1];
        line( P, { X, 0, Sizes[2] - 16, 40 }, kindName( V.kind_ ) );
        X += Sizes[2];
        progress( P, { X, 18, 56, 4 }, Series ? progressOf( W ) : fraction( V ) );
        auto Status = Series ? QObject::tr( "%1 / %2권" ).arg( completed( W ) ).arg( W.volumes_.size() )
                      : V.reading_.state_ == ReadState::Done ? QObject::tr( "다 읽음" )
                      : fraction( V ) > 0                    ? percent( V )
                                                             : QString( "—" );
        line( P, { X + 64, 0, Sizes[3] - 80, 40 }, Status, T::Fg2, 12 );
        X += Sizes[3];
        P.setPen( gold() );
        P.setFont( face() );
        P.drawText( QRect( X, 0, Sizes[4] - 12, 40 ), Qt::AlignVCenter, QString( W.rating_, QChar( 0x2605 ) ) );
        X += Sizes[4];
        line( P, { X, 0, Sizes[5] - 12, 40 }, V.addedMs_ ? QDateTime::fromMSecsSinceEpoch( V.addedMs_ ).toString( "MM. dd." ) : "—",
              T::Fg2, 12 );
    }
    void BookGrid::drawSpine( QPainter& P, const QRect& R, const Work& W, const Volume& V, bool Chosen )
    {
        if ( Chosen )
            P.translate( 4, 0 );
        int H = ( V.kind_ == Kind::Pdf ? 204 : V.kind_ == Kind::Epub ? 196 : 188 ) - int( W.metadata_.title_.size() % 3 ) * 6;
        QRect Spine( 0, 212 - H - ( Chosen ? 8 : 0 ), R.width(), H );
        auto Fill = cache_->Spine( W );
        QLinearGradient G( 0, 0, R.width(), 0 );
        G.setColorAt( 0, Fill.lighter( 135 ) );
        G.setColorAt( .16, Fill );
        G.setColorAt( .84, Fill );
        G.setColorAt( 1, Fill.darker( 135 ) );
        P.setRenderHint( QPainter::Antialiasing );
        P.setPen( QColor( 0, 0, 0, 71 ) );
        P.setBrush( G );
        P.drawRoundedRect( QRectF( Spine ).adjusted( .5, .5, -.5, -.5 ), 2, 2 );
        if ( Chosen )
        {
            P.setPen( QPen( color( T::Accent ), 3 ) );
            P.setBrush( Qt::NoBrush );
            P.drawRoundedRect( QRectF( Spine ).adjusted( -2.5, -2.5, 2.5, 2.5 ), 4, 4 );
        }
        int Y = Spine.y() + 10;
        int Bottom = qMin( Y + 160, Spine.bottom() - ( W.volumes_.size() > 1 ? 24 : 8 ) );
        P.setPen( Qt::white );
        P.setFont( face( 14, true ) );
        const auto& Title = W.metadata_.title_;
        auto Latin = []( QChar C ) {
            return C.script() == QChar::Script_Latin || C.isDigit() || ( !C.isSpace() && C.unicode() < 128 );
        };
        for ( int I = 0; I < Title.size(); )
        {
            if ( Title[I].isSpace() )
            {
                Y += 5;
                ++I;
                continue;
            }
            if ( Latin( Title[I] ) )
            {
                int Begin = I;
                while ( I < Title.size() && Latin( Title[I] ) )
                    ++I;
                auto Run = Title.mid( Begin, I - Begin );
                while ( !Run.isEmpty() && P.fontMetrics().horizontalAdvance( Run ) > Bottom - Y )
                    Run.chop( 1 );
                if ( Run.isEmpty() )
                    break;
                int Len = P.fontMetrics().horizontalAdvance( Run );
                P.save();
                P.translate( R.width(), Y );
                P.rotate( 90 );
                P.drawText( QRect( 0, 0, Len, R.width() ), Qt::AlignCenter, Run );
                P.restore();
                Y += Len;
                if ( Run.size() != I - Begin )
                    break;
            }
            else
            {
                if ( Y + 15 > Bottom )
                    break;
                int Length = Title[I].isHighSurrogate() && I + 1 < Title.size() ? 2 : 1;
                P.drawText( QRect( 0, Y, R.width(), 16 ), Qt::AlignCenter, Title.mid( I, Length ) );
                I += Length;
                Y += 15;
            }
        }
        if ( W.volumes_.size() > 1 )
        {
            P.setFont( face( 12, true ) );
            P.drawText( QRect( 0, Spine.bottom() - 24, R.width(), 16 ), Qt::AlignCenter, V.metadata_.number_ );
        }
        if ( V.reading_.state_ == ReadState::Reading && fraction( V ) > 0 )
        {
            P.setPen( Qt::NoPen );
            P.setBrush( QColor::fromRgb( 0xd2402f ) );
            P.translate( R.width() - 13, Spine.top() - 6 );
            P.drawPolygon( QPolygon{ { 0, 0 }, { 8, 0 }, { 8, 30 }, { 4, 23 }, { 0, 30 } } );
        }
    }
    void BookGrid::paintItem( QPainter& P, int At )
    {
        if ( At < 0 || At >= items_.size() )
            return;
        const auto& Item = items_.at( At );
        const auto& W = books_.works_.at( Item.work_ );
        const auto& V = W.volumes_[Item.part_];
        bool Chosen = At == selected_;
        QRect R( {}, Item.rect_.size() );
        if ( narrow_ )
            drawSmall( P, R, W, V, false, Chosen );
        else if ( mode_ == View::List )
            drawList( P, R, &W, &V, Chosen );
        else if ( mode_ == View::Spine )
            drawSpine( P, R, W, V, Chosen );
        else
        {
            cache_->Paint( P, { 5, 12, 120, 171 }, W, V, grouped() && W.volumes_.size() > 1, Chosen, true, !grouped() );
            line( P, { 5, 201, 120, 20 }, gridTitle( W, V, !grouped() ), Chosen ? T::AccentFg : T::Fg, 15, Chosen );
            int X = 5;
            if ( ( grouped() ? W.isNew_ : V.isNew_ ) && V.reading_.state_ == ReadState::Unread )
            {
                line( P, { 5, 221, 40, 16 }, QObject::tr( "새 책" ), T::Danger, 12, true );
                X += QFontMetrics( face( 12, true ) ).horizontalAdvance( QObject::tr( "새 책" ) ) + 4;
            }
            line( P, { X, 221, 125 - X, 16 }, caption( W, V, grouped() ),
                  V.availability_ == Availability::Offline ? T::Danger : T::Fg2, 12 );
        }
    }
    void BookGrid::RevealSelection()
    {
        if ( selected_ < 0 )
        {
            bar_->setValue( 0 );
            return;
        }
        auto Rect = items_.at( selected_ ).rect_;
        if ( Rect.top() < bar_->value() )
            bar_->setValue( Rect.top() );
        else if ( Rect.bottom() >= bar_->value() + height() )
            bar_->setValue( Rect.bottom() + 1 - height() );
    }
    void BookGrid::select( int At, bool Read )
    {
        if ( At < 0 || At >= items_.size() )
            return;
        selected_ = At;
        if ( mode_ == View::Spine )
            display();
        auto I = items_.at( At );
        const auto& W = books_.works_.at( I.work_ );
        auto Target = Selection{ W.id_, W.volumes_[I.part_].id_ };
        if ( I.rect_.top() < bar_->value() )
            bar_->setValue( I.rect_.top() );
        else if ( I.rect_.bottom() >= bar_->value() + height() )
            bar_->setValue( I.rect_.bottom() + 1 - height() );
        Refresh();
        picked_( Target, Read );
    }
    void BookGrid::menu( int At, QPoint Global )
    {
        if ( At < 0 || At >= items_.size() )
            return;
        auto Item = items_.at( At );
        bookMenu( page_, books_.works_.at( Item.work_ ), Item.part_, books_.shelves_, Global, grouped() );
    }
    void BookGrid::contextMenuEvent( QContextMenuEvent* E )
    {
        if ( selected_ >= 0 )
            menu( selected_, mapToGlobal( items_.at( selected_ ).rect_.center() - QPoint( 0, bar_->value() ) ) );
    }
    QDrag* BookGrid::CreateDrag( int At )
    {
        if ( At < 0 || At >= items_.size() )
            return nullptr;
        auto I = items_.at( At );
        const auto& W = books_.works_.at( I.work_ );
        auto* D = new QDrag( this );
        auto* Data = new QMimeData;
        Data->setData( WorkMime, W.id_.toUtf8() );
        D->setMimeData( Data );
        D->setPixmap( cache_->DragCover( W, I.part_, devicePixelRatioF() ) );
        D->setHotSpot( QPoint( 66, 14 ) );
        return D;
    }
    void BookGrid::drag( int At )
    {
        QPointer<QDrag> D = CreateDrag( At );
        if ( !D )
            return;
        D->exec( Qt::CopyAction );
        if ( !D )
            return;
        D->deleteLater();
    }
    void BookGrid::jumpToTitle( QString Text )
    {
        if ( Text.isEmpty() || !Text.front().isLetterOrNumber() )
            return;
        for ( int I = 1; I <= items_.size(); ++I )
        {
            int Next = ( selected_ + I ) % int( items_.size() );
            if ( books_.works_.at( items_.at( Next ).work_ ).metadata_.title_.startsWith( Text, Qt::CaseInsensitive ) )
            {
                select( Next, false );
                return;
            }
        }
    }
    void BookGrid::inputMethodEvent( QInputMethodEvent* E )
    {
        jumpToTitle( E->commitString() );
        E->accept();
    }
    void BookGrid::keyPressEvent( QKeyEvent* E )
    {
        if ( modifiedEnter( E ) )
        {
            E->ignore();
            return;
        }

        if ( E->modifiers() == Qt::ControlModifier && E->key() == Qt::Key_Q )
        {
            page_->SetFollow( !page_->Capture().follow_ );
            return;
        }
        if ( items_.isEmpty() )
        {
            QWidget::keyPressEvent( E );
            return;
        }
        if ( E->key() == Qt::Key_Menu || ( E->key() == Qt::Key_F10 && E->modifiers() == Qt::ShiftModifier ) )
        {
            if ( selected_ >= 0 )
                menu( selected_, mapToGlobal( items_[selected_].rect_.center() - QPoint( 0, bar_->value() ) ) );
            return;
        }
        if ( E->modifiers() == Qt::NoModifier && selected_ >= 0 &&
             ( E->key() == Qt::Key_F3 || E->key() == Qt::Key_F4 || E->key() == Qt::Key_Delete ) )
        {
            const auto& Item = items_.at( selected_ );
            const auto& W = books_.works_.at( Item.work_ );
            emit page_->actionRequested( E->key() == Qt::Key_F3   ? Action::Separate
                                         : E->key() == Qt::Key_F4 ? Action::Edit
                                                                  : Action::DeleteFile,
                                         { W.id_, W.volumes_[Item.part_].id_ } );
            return;
        }
        if ( !( E->modifiers() & ( Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier ) ) && !E->text().isEmpty() &&
             E->text().front().isLetterOrNumber() )
        {
            jumpToTitle( E->text() );
            return;
        }
        int At = qMax( 0, selected_ );
        int Step = 0;
        switch ( E->key() )
        {
            case Qt::Key_Return:
            case Qt::Key_Enter:
                select( At, true );
                return;
            case Qt::Key_Space:
                select( At, false );
                return;
            case Qt::Key_Home:
                At = 0;
                break;
            case Qt::Key_End:
                At = int( items_.size() ) - 1;
                break;
            case Qt::Key_Left:
                --At;
                break;
            case Qt::Key_Right:
                ++At;
                break;
            case Qt::Key_Up:
                Step = -1;
                break;
            case Qt::Key_Down:
                Step = 1;
                break;
            case Qt::Key_PageUp:
                Step = -qMax( 1, height() / items_.at( At ).rect_.height() );
                break;
            case Qt::Key_PageDown:
                Step = qMax( 1, height() / items_.at( At ).rect_.height() );
                break;
            default:
                QWidget::keyPressEvent( E );
                return;
        }
        if ( Step && mode_ == View::Spine )
        {
            auto Target = items_.at( At ).rect_.center() + QPoint( 0, Step * 232 );
            int Distance = INT_MAX;
            for ( int I = 0; I < items_.size(); ++I )
            {
                auto Delta = items_.at( I ).rect_.center() - Target;
                int Score = qAbs( Delta.y() ) + qAbs( Delta.x() );
                if ( Score < Distance )
                {
                    Distance = Score;
                    At = I;
                }
            }
        }
        else
            At += Step * columns_;
        select( selected_ < 0 && E->key() != Qt::Key_End ? 0 : qBound( 0, At, int( items_.size() - 1 ) ), false );
    }
}
