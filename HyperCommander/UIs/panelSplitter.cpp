#include "stdafx.h"
#include "panelSplitter.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QMouseEvent>
#include <QResizeEvent>

DECLARE_CMNLIBSV2_NAMESPACE

namespace
{
class CPanelSplitterHandle : public QSplitterHandle
{
  public:
    using QSplitterHandle::QSplitterHandle;

    // QSplitter 는 너비가 0인 손잡이도 잡을 수 있게 4px 로 두고 맨 위에 그린다. 이웃 칸을 가리지 않게 그 칠을 막는다.
    void SyncMask()
    {
        const int Width = splitter()->handleWidth();
        const int Margin = qMax( 0, ( 5 - Width ) / 2 );
        orientation() == Qt::Horizontal ? setContentsMargins( Margin, 0, Margin, 0 ) : setContentsMargins( 0, Margin, 0, Margin );
        if( Width <= 0 ) setMask( QRegion( -1, -1, 1, 1 ) );
        else if( Margin > 0 ) setMask( QRegion( contentsRect() ) );
        else clearMask();
    }

  protected:
    void resizeEvent( QResizeEvent* Event ) override
    {
        QSplitterHandle::resizeEvent( Event );
        SyncMask();
    }
    void mouseDoubleClickEvent( QMouseEvent* Event ) override
    {
        if( Event->button() != Qt::LeftButton ) return QSplitterHandle::mouseDoubleClickEvent( Event );
        Event->accept();
        if( auto* Owner = qobject_cast<CPanelSplitter*>( splitter() ) ) emit Owner->sigHandleDoubleClicked();
    }
};
}

CPanelSplitter::CPanelSplitter( QWidget* Parent ) : QSplitter( Parent ) {}
CPanelSplitter::CPanelSplitter( Qt::Orientation Orientation, QWidget* Parent ) : QSplitter( Orientation, Parent ) {}

QSplitterHandle* CPanelSplitter::createHandle()
{
    return new CPanelSplitterHandle( orientation(), this );
}

QWidget* CPanelSplitter::other( const QWidget* Widget ) const
{
    for( int Index = 0; Index < count(); ++Index )
        if( widget( Index ) != Widget ) return widget( Index );
    return nullptr;
}

void CPanelSplitter::setHandleShown( bool Shown )
{
    if( !Shown && savedHandleWidth_ < 0 )
    {
        savedHandleWidth_ = handleWidth();
        setHandleWidth( 0 );
    }
    else if( Shown && savedHandleWidth_ >= 0 )
        setHandleWidth( std::exchange( savedHandleWidth_, -1 ) );
    // 너비가 0이어도 잡는 영역은 남는다. 마우스를 받지 않게 한다.
    for( int Index = 1; Index < count(); ++Index )
    {
        handle( Index )->setAttribute( Qt::WA_TransparentForMouseEvents, !Shown );
        static_cast<CPanelSplitterHandle*>( handle( Index ) )->SyncMask();
    }
}

void CPanelSplitter::Cover( QWidget* Hidden )
{
    if( covered_ == Hidden ) return;
    if( covered_ )
    {
        auto* Before = covered_.data();
        covered_.clear();
        setCollapsible( indexOf( Before ), false );
        Before->setMinimumWidth( coveredMinimum_ );
        setHandleShown( true );
    }
    if( !Hidden || indexOf( Hidden ) < 0 ) { updateGeometry(); return; }
    coveredMinimum_ = Hidden->minimumWidth();
    covered_ = Hidden;
    setHandleShown( false );
    setCollapsible( indexOf( Hidden ), true );
    holdCovered();
    auto Sizes = sizes();
    for( int Index = 0; Index < Sizes.size(); ++Index ) Sizes[Index] = widget( Index ) == Hidden ? 0 : qMax( 1, width() );
    setSizes( Sizes );
    updateGeometry();
}

// QSplitter 는 접은 칸을 크기 0으로 위쪽 밖에 둔다. 최소 너비가 있으면 그 너비를 지키므로,
// 최소 너비를 전체 너비로 두면 목록은 넓을 때와 같은 크기로 남는다.
void CPanelSplitter::holdCovered()
{
    if( covered_ && covered_->minimumWidth() != contentsRect().width() ) covered_->setMinimumWidth( qMax( coveredMinimum_, contentsRect().width() ) );
}

void CPanelSplitter::SetDetail( QWidget* Detail, int Width, int DetailMinimum, int ListMinimum )
{
    const auto Stretch = []( QWidget* Widget, int Value ) {
        auto Policy = Widget->sizePolicy();
        Policy.setHorizontalStretch( Value );
        Widget->setSizePolicy( Policy );
    };
    if( detail_ && detail_ != Detail )
    {
        auto* Before = detail_.data();
        detail_.clear();
        Before->setMinimumWidth( savedDetailMinimum_ );
        Stretch( Before, 0 );
        if( auto* List = other( Before ) ) { List->setMinimumWidth( savedListMinimum_ ); Stretch( List, 0 ); }
    }
    if( !Detail || indexOf( Detail ) < 0 ) { updateGeometry(); return; }
    auto* List = other( Detail );
    if( !List ) return;
    if( !detail_ ) { savedDetailMinimum_ = Detail->minimumWidth(); savedListMinimum_ = List->minimumWidth(); }
    detail_ = Detail; detailMinimum_ = DetailMinimum; listMinimum_ = ListMinimum;
    // 상세는 늘 오른쪽이다. 부모가 바뀌지 않으므로 창 핸들과 포커스는 그대로다.
    if( indexOf( Detail ) != count() - 1 ) insertWidget( count() - 1, Detail );
    // 늘어난 너비는 목록만 받는다.
    Stretch( List, 1 ); Stretch( Detail, 0 );
    applyDetailLimits( contentsRect().width() );
    const int Total = qMax( 1, contentsRect().width() - handleWidth() );
    const int Wanted = qBound( Detail->minimumWidth(), Width, qMax( Detail->minimumWidth(), Total - List->minimumWidth() ) );
    setSizes( { Total - Wanted, Wanted } );
    updateGeometry();
}

int CPanelSplitter::DetailWidth() const
{
    return detail_ ? sizes().value( indexOf( detail_ ) ) : 0;
}

void CPanelSplitter::applyDetailLimits( int Width )
{
    auto* List = detail_ ? other( detail_ ) : nullptr;
    if( !List || Width <= 0 ) return;
    const int Total = Width - handleWidth();
    const int ListLeast = qBound( qMin( savedListMinimum_, listMinimum_ ), Total - detailMinimum_, listMinimum_ );
    const int DetailLeast = qBound( qMin( savedDetailMinimum_, detailMinimum_ ), Total - ListLeast, detailMinimum_ );
    if( List->minimumWidth() != ListLeast ) List->setMinimumWidth( ListLeast );
    if( detail_->minimumWidth() != DetailLeast ) detail_->setMinimumWidth( DetailLeast );
}

QSize CPanelSplitter::minimumSizeHint() const
{
    auto Size = QSplitter::minimumSizeHint();
    // 보이는 배치를 위해 잠시 늘린 최소 너비가 창의 최소 너비가 되지 않게 한다.
    const auto Least = []( const QWidget* Widget, int Minimum ) {
        return !Widget || Widget->isHidden() ? 0 : Minimum > 0 ? Minimum : Widget->minimumSizeHint().width();
    };
    if( covered_ )
    {
        const auto* Shown = other( covered_ );
        Size.setWidth( Least( Shown, Shown ? Shown->minimumWidth() : 0 ) );
    }
    else if( detail_ )
        Size.setWidth( Least( other( detail_ ), savedListMinimum_ ) + Least( detail_, savedDetailMinimum_ ) + handleWidth() );
    return Size;
}

void CPanelSplitter::resizeEvent( QResizeEvent* Event )
{
    holdCovered();
    applyDetailLimits( contentsRect().width() );
    QSplitter::resizeEvent( Event );
}

bool CPanelSplitter::event( QEvent* Event )
{
    if( Event->type() == QEvent::LayoutRequest ) holdCovered();
    return QSplitter::event( Event );
}
