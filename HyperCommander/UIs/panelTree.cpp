#include "stdafx.h"
#include "panelTree.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAccessible>
#include <QAccessibleWidget>
#include <QDataStream>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QStyle>
#include <QStyleOption>

DECLARE_CMNLIBSV2_NAMESPACE

namespace
{
// QSplitter 는 화면 낭독기에 나눔 칸과 손잡이로 알린다. 직접 만든 위젯도 같은 역할로 알린다.
QAccessibleInterface* AccessibleTree( const QString& Class, QObject* Object )
{
    if( auto* Widget = qobject_cast<QWidget*>( Object ) )
    {
        if( Class == QLatin1String( "CPanelTree" ) ) return new QAccessibleWidget( Widget, QAccessible::Splitter );
        if( Class == QLatin1String( "CPanelTreeHandle" ) ) return new QAccessibleWidget( Widget, QAccessible::Grip );
    }
    return nullptr;
}

// QSplitter 와 같은 규칙으로 잰 최소 크기. setMinimumWidth 로 정한 값이 위젯이 바라는 값보다 먼저다.
QSize LeastSize( const QWidget* Widget )
{
    if( !Widget ) return { 0, 0 };
    const auto Policy = Widget->sizePolicy();
    const auto Hint = Widget->minimumSizeHint(), Wanted = Widget->sizeHint();
    const auto Pick = []( QSizePolicy::Policy Kind, int Least, int Size ) {
        return Kind == QSizePolicy::Ignored ? 0 : Kind & QSizePolicy::ShrinkFlag ? Least : qMax( Size, Least );
    };
    QSize Result( Pick( Policy.horizontalPolicy(), Hint.width(), Wanted.width() ), Pick( Policy.verticalPolicy(), Hint.height(), Wanted.height() ) );
    Result = Result.boundedTo( Widget->maximumSize() );
    if( Widget->minimumWidth() > 0 ) Result.setWidth( Widget->minimumWidth() );
    if( Widget->minimumHeight() > 0 ) Result.setHeight( Widget->minimumHeight() );
    return Result.expandedTo( { 0, 0 } );
}

constexpr qint32 SplitterMagic = 0xff, SplitterVersion = 1;
}

//////////////////////////////////////////////////////////////////////////////
/// CPanelTreeHandle

CPanelTreeHandle::CPanelTreeHandle( CPanelTree* Tree ) : QWidget( Tree ), tree_( Tree )
{
    setAttribute( Qt::WA_Hover );
    hide();
}

void CPanelTreeHandle::Place( const hc::workspace::PanelLayout::Handle& Which )
{
    if( which_.orientation_ != Which.orientation_ ) update();
    which_ = Which;
    setCursor( Which.orientation_ == Qt::Horizontal ? Qt::SplitHCursor : Qt::SplitVCursor );
    setGeometry( Which.area_ );
}

bool CPanelTreeHandle::event( QEvent* Event )
{
    if( Event->type() == QEvent::HoverEnter || Event->type() == QEvent::HoverLeave )
    {
        hover_ = Event->type() == QEvent::HoverEnter;
        update();
    }
    else if( Event->type() == QEvent::Hide ) setPressed( false );
    return QWidget::event( Event );
}

void CPanelTreeHandle::paintEvent( QPaintEvent* )
{
    QPainter     Painter( this );
    QStyleOption Option;
    Option.initFrom( this );
    Option.rect = rect();
    Option.state = which_.orientation_ == Qt::Horizontal ? QStyle::State_Horizontal : QStyle::State_None;
    if( hover_ ) Option.state |= QStyle::State_MouseOver;
    if( pressed_ ) Option.state |= QStyle::State_Sunken;
    if( isEnabled() ) Option.state |= QStyle::State_Enabled;
    tree_->style()->drawControl( QStyle::CE_Splitter, &Option, &Painter, tree_ );
}

void CPanelTreeHandle::setPressed( bool Pressed )
{
    if( std::exchange( pressed_, Pressed ) != Pressed ) update();
}

void CPanelTreeHandle::mousePressEvent( QMouseEvent* Event )
{
    if( Event->button() != Qt::LeftButton ) return;
    grab_ = along( Event->position().toPoint() );
    setPressed( true );
}

void CPanelTreeHandle::mouseMoveEvent( QMouseEvent* Event )
{
    if( pressed_ && Event->buttons() & Qt::LeftButton )
        tree_->moveHandle( which_, along( tree_->mapFromGlobal( Event->globalPosition().toPoint() ) ) - grab_ );
}

void CPanelTreeHandle::mouseReleaseEvent( QMouseEvent* Event )
{
    if( Event->button() == Qt::LeftButton ) setPressed( false );
}

void CPanelTreeHandle::mouseDoubleClickEvent( QMouseEvent* Event )
{
    if( Event->button() != Qt::LeftButton ) return QWidget::mouseDoubleClickEvent( Event );
    Event->accept();
    tree_->equalizeHandle( which_ );
}

//////////////////////////////////////////////////////////////////////////////
/// CPanelTree

CPanelTree::CPanelTree( QWidget* Parent ) : QWidget( Parent )
{
    static const bool Installed = [] { QAccessible::installFactory( AccessibleTree ); return true; }();
    Q_UNUSED( Installed );
    setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Preferred );
}

void CPanelTree::Insert( const QString& Id, QWidget* Panel )
{
    Q_ASSERT( !Id.isEmpty() && Panel && !panels_.contains( Id ) );
    if( Panel->parentWidget() != this ) Panel->setParent( this );
    Panel->hide();
    panels_.insert( Id, Panel );
}

void CPanelTree::Forget( const QString& Id )
{
    Q_ASSERT( !layout_.Contains( Id ) && temporaryId_ != Id );
    const auto Panel = panels_.take( Id );
    if( !Panel ) return;
    if( first_ == Panel || second_ == Panel ) change( View::All, nullptr, nullptr );
    Panel->hide();
}

QString CPanelTree::IdOf( const QWidget* Panel ) const
{
    for( auto It = panels_.cbegin(); It != panels_.cend(); ++It )
        if( Panel && It.value() == Panel ) return It.key();
    return {};
}

bool CPanelTree::SetLayout( const Layout_t& Layout )
{
    const auto Ids = Layout.Ids();
    if( Ids.isEmpty() || Ids.contains( temporaryId_ ) || std::ranges::any_of( Ids, [this]( const QString& Id ) { return !Widget( Id ); } ) ) return false;
    layout_ = Layout;
    if( temporary_ ) SetTemporary( temporaryId_, Ids.front() );
    // 배치에서 빠진 패널은 어느 모양에서도 보이지 않는다.
    for( const auto& Panel : { first_, second_ } )
        if( const auto Id = IdOf( Panel ); Panel && !Shown().Contains( Id ) ) { view_ = View::All; first_ = second_ = nullptr; break; }
    change( view_, first_, second_ );
    emit layoutChanged();
    return true;
}

void CPanelTree::SetTemporary( const QString& Id, const QString& Beside )
{
    const auto Before = std::exchange( temporaryId_, Id );
    temporary_.reset();
    if( !Id.isEmpty() )
    {
        temporary_ = layout_;
        if( !Widget( Id ) || !temporary_->Split( Beside, hc::workspace::Edge::Right, Id ) ) { temporary_.reset(); temporaryId_.clear(); }
    }
    if( auto* Panel = Widget( Before ); Panel && Before != temporaryId_ )
    {
        if( first_ == Panel || second_ == Panel ) { view_ = View::All; first_ = second_ = nullptr; }
    }
    change( view_, first_, second_ );
}

void CPanelTree::ShowAll() { change( View::All, nullptr, nullptr ); }
void CPanelTree::ShowSingle( QWidget* Only ) { change( View::Single, Only, nullptr ); }
void CPanelTree::ShowCover( QWidget* Front, QWidget* Behind ) { change( View::Cover, Front, Behind ); }

void CPanelTree::ShowDetail( QWidget* List, QWidget* Detail, int Width, int DetailMinimum, int ListMinimum )
{
    detailWidth_ = Width; detailMinimum_ = DetailMinimum; listMinimum_ = ListMinimum;
    change( View::Detail, List, Detail );
    // 바란 너비가 들어가지 않으면 지금 들어가는 너비를 기준으로 삼는다. 창을 넓혀도 상세 칸은 그대로다.
    if( isVisible() ) detailWidth_ = DetailWidth();
}

void CPanelTree::change( View Next, QWidget* First, QWidget* Second )
{
    view_ = Next; first_ = First; second_ = Second;
    const auto IsShown = [&]( const QString& Id ) {
        const auto* Panel = Widget( Id );
        return Next == View::All ? Shown().Contains( Id ) : Panel == First || Panel == Second;
    };
    // 자리를 먼저 정하고, 나타날 것을 보인 뒤에 숨긴다. 순서가 바뀌면 빈 화면이 스친다.
    relayout();
    for( auto It = panels_.cbegin(); It != panels_.cend(); ++It )
        if( It.value() && IsShown( It.key() ) && It.value()->isHidden() ) It.value()->show();
    QList<QPointer<QWidget>> Hiding;
    for( auto It = panels_.cbegin(); It != panels_.cend(); ++It )
        if( It.value() && !IsShown( It.key() ) && !It.value()->isHidden() ) Hiding.append( It.value() );
    for( const auto& Panel : Hiding )
    {
        if( Panel ) emit aboutToHide( Panel );
        if( Panel ) Panel->hide();
    }
    updateGeometry();
    checkFit();
}

int CPanelTree::HandleWidth() const { return style()->pixelMetric( QStyle::PM_SplitterWidth, nullptr, this ); }
QSize CPanelTree::MinimumOf( const QString& Id ) const { return LeastSize( Widget( Id ) ); }

QList<CPanelTreeHandle*> CPanelTree::Handles() const
{
    QList<CPanelTreeHandle*> Result;
    for( auto* Handle : handles_ ) if( !Handle->isHidden() ) Result.append( Handle );
    return Result;
}

QList<int> CPanelTree::Widths() const
{
    QList<int> Result;
    if( view_ == View::All )
        for( const auto& Id : Shown().Ids() ) Result.append( Widget( Id )->width() );
    else
        for( auto* Panel : { first_.data(), second_.data() } ) if( Panel ) Result.append( Panel == Covered() ? 0 : Panel->width() );
    return Result;
}

bool CPanelTree::SetWidths( int First, int Second )
{
    // 처음 한 번의 자리에서만 쓰는 넉넉한 칸. 최소 너비는 실제 자리를 정할 때 지킨다.
    const int Gap = HandleWidth();
    const QRect Area( 0, 0, First + Second + Gap, 1000 );
    const auto Placed = layout_.Arrange( Area, Gap, {} );
    if( First <= 0 || Second <= 0 || layout_.Count() != 2 || Placed.handles_.size() != 1 || Placed.handles_[0].orientation_ != Qt::Horizontal
        || !layout_.MoveHandle( Placed.handles_[0], First, Area, Gap, {} ) ) return false;
    relayout();
    emit layoutChanged();
    return true;
}

void CPanelTree::showHandles( const QVector<Layout_t::Handle>& Handles )
{
    while( handles_.size() < Handles.size() )
    {
        auto* Handle = new CPanelTreeHandle( this );
        Handle->setAccessibleName( tr( "패널 경계" ) );
        handles_.append( Handle );
    }
    for( int Index = 0; Index < handles_.size(); ++Index )
    {
        if( Index < Handles.size() ) handles_[Index]->Place( Handles[Index] );
        handles_[Index]->setVisible( Index < Handles.size() );
    }
}

CPanelTree::Limits CPanelTree::detailLimits() const
{
    const int Total = width() - HandleWidth();
    const int ListOwn = LeastSize( first_ ).width(), DetailOwn = LeastSize( second_ ).width();
    Limits Result;
    Result.list_ = qBound( qMin( ListOwn, listMinimum_ ), Total - detailMinimum_, listMinimum_ );
    Result.detail_ = qBound( qMin( DetailOwn, detailMinimum_ ), Total - Result.list_, detailMinimum_ );
    Result.width_ = qBound( Result.detail_, detailWidth_, qMax( Result.detail_, Total - Result.list_ ) );
    return Result;
}

int CPanelTree::DetailWidth() const { return view_ == View::Detail && second_ ? detailLimits().width_ : 0; }

void CPanelTree::relayout()
{
    const auto Area = rect();
    QVector<Layout_t::Handle> Handles;
    switch( view_ )
    {
    case View::All:
    {
        const auto Placed = Shown().Arrange( Area, HandleWidth(), [this]( const QString& Id ) { return MinimumOf( Id ); } );
        for( auto It = Placed.panels_.cbegin(); It != Placed.panels_.cend(); ++It )
            if( auto* Panel = Widget( It.key() ) ) Panel->setGeometry( It.value() );
        Handles = Placed.handles_;
        break;
    }
    case View::Single:
        if( first_ ) first_->setGeometry( Area );
        break;
    case View::Cover:
        if( first_ ) first_->setGeometry( Area );
        if( second_ ) second_->setGeometry( Area.translated( 0, -Area.height() - 1 ) );
        break;
    case View::Detail:
        if( first_ && second_ )
        {
            const int Gap = HandleWidth(), Width = detailLimits().width_, List = Area.width() - Gap - Width;
            first_->setGeometry( Area.x(), Area.y(), List, Area.height() );
            second_->setGeometry( Area.x() + List + Gap, Area.y(), Width, Area.height() );
            Handles.append( { {}, 0, Qt::Horizontal, QRect( Area.x() + List, Area.y(), Gap, Area.height() ) } );
        }
        break;
    }
    showHandles( Handles );
}

void CPanelTree::checkFit()
{
    // 처음 자리를 받기 전의 크기는 뜻이 없다.
    if( !sized_ ) return;
    bool Fits = true;
    if( Shown().Count() > 2 )
    {
        const auto Least = Shown().MinimumSize( HandleWidth(), [this]( const QString& Id ) { return MinimumOf( Id ); } );
        Fits = width() >= Least.width() && height() >= Least.height();
    }
    if( std::exchange( fits_, Fits ) != Fits ) emit fitsChanged( Fits );
}

void CPanelTree::moveHandle( const Layout_t::Handle& Which, int Position )
{
    if( view_ == View::Detail )
    {
        const auto Now = detailLimits();
        const int Total = width() - HandleWidth();
        detailWidth_ = qBound( Now.detail_, Total - Position, qMax( Now.detail_, Total - Now.list_ ) );
    }
    else if( view_ != View::All || !shown().MoveHandle( Which, Position, rect(), HandleWidth(), [this]( const QString& Id ) { return MinimumOf( Id ); } ) ) return;
    relayout();
    emit handleMoved();
    if( view_ == View::All ) emit layoutChanged();
}

void CPanelTree::equalizeHandle( const Layout_t::Handle& Which )
{
    if( view_ == View::All && shown().EqualizeHandle( Which ) )
    {
        relayout();
        emit handleMoved();
        emit layoutChanged();
    }
    emit handleDoubleClicked();
}

bool CPanelTree::IsSideBySide() const
{
    const auto Placed = layout_.Arrange( { 0, 0, 10000, 1000 }, HandleWidth(), {} );
    return layout_.Count() == 2 && Placed.handles_.size() == 1 && Placed.handles_[0].orientation_ == Qt::Horizontal;
}

QByteArray CPanelTree::SaveSplitter() const
{
    auto Placed = layout_.Arrange( rect(), HandleWidth(), [this]( const QString& Id ) { return MinimumOf( Id ); } );
    if( layout_.Count() != 2 || Placed.handles_.size() != 1 || Placed.handles_[0].orientation_ != Qt::Horizontal ) return {};
    // 아직 자리를 받지 않았으면 비율만 남긴다. 다시 열 때도 비율로만 쓴다.
    if( !sized_ || !Placed.fits_ ) Placed = layout_.Arrange( { 0, 0, 10000 + HandleWidth(), 1000 }, HandleWidth(), {} );
    QList<int> Sizes;
    for( const auto& Id : layout_.Ids() ) Sizes.append( Placed.panels_.value( Id ).width() );
    QByteArray  Result;
    QDataStream Stream( &Result, QIODevice::WriteOnly );
    Stream.setVersion( QDataStream::Qt_5_0 );
    Stream << SplitterMagic << SplitterVersion << Sizes << false << qint32( HandleWidth() ) << true << qint32( Qt::Horizontal ) << false;
    return Result;
}

bool CPanelTree::RestoreSplitter( const QByteArray& Saved )
{
    QDataStream Stream( Saved );
    Stream.setVersion( QDataStream::Qt_5_0 );
    qint32     Magic = 0, Version = 0;
    QList<int> Sizes;
    Stream >> Magic >> Version;
    if( Magic != SplitterMagic || Version < 0 || Version > SplitterVersion ) return false;
    Stream >> Sizes;
    if( Stream.status() != QDataStream::Ok ) return false;
    // 형식은 맞지만 한쪽 너비가 없는 값은 옮길 것이 없다.
    return Sizes.size() != 2 || Sizes[0] <= 0 || Sizes[1] <= 0 || SetWidths( Sizes[0], Sizes[1] );
}

QSize CPanelTree::minimumSizeHint() const
{
    const auto Least = [this]( const QString& Id ) { return MinimumOf( Id ); };
    if( view_ == View::Single ) return LeastSize( first_ );
    if( view_ == View::Cover ) return { LeastSize( first_ ).width(), qMax( LeastSize( first_ ).height(), LeastSize( second_ ).height() ) };
    if( view_ == View::Detail )
        return { LeastSize( first_ ).width() + LeastSize( second_ ).width() + HandleWidth(), qMax( LeastSize( first_ ).height(), LeastSize( second_ ).height() ) };
    if( Shown().Count() <= 2 ) return Shown().MinimumSize( HandleWidth(), Least );
    // 셋 이상은 창을 더 줄일 수 있다. 모두 들어가지 않으면 하나만 보인다.
    QSize Result( 0, 0 );
    for( const auto& Id : Shown().Ids() ) Result = Result.expandedTo( Least( Id ) );
    return Result;
}

QSize CPanelTree::sizeHint() const
{
    QSize Result( 0, 0 );
    for( const auto& Id : Shown().Ids() )
        if( const auto* Panel = Widget( Id ) )
        {
            const auto Hint = Panel->sizeHint();
            Result = { Result.width() + qMax( 0, Hint.width() ), qMax( Result.height(), Hint.height() ) };
        }
    return Result.expandedTo( minimumSizeHint() );
}

void CPanelTree::resizeEvent( QResizeEvent* Event )
{
    QWidget::resizeEvent( Event );
    sized_ = true;
    relayout();
    checkFit();
}

bool CPanelTree::event( QEvent* Event )
{
    // 패널의 최소 크기나 스타일이 바뀌었다.
    if( Event->type() == QEvent::LayoutRequest || Event->type() == QEvent::StyleChange )
    {
        relayout();
        updateGeometry();
        checkFit();
    }
    return QWidget::event( Event );
}
