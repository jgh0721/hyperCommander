#include "stdafx.h"
#include "soloTabBar.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/MenuIcons.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/StyleProps.h>
#include <fmstyle/ThemeColors.h>
#include <fmstyle/ThemeManager.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDropEvent>
#include <QHBoxLayout>
#include <QStyleOptionButton>
#include <QStylePainter>
#include <QToolTip>

DECLARE_CMNLIBSV2_NAMESPACE

namespace
{
constexpr int ButtonHeight = 24, IconSize = 16, Padding = 8, Gap = 8, ProgressWidth = 64;
constexpr int HoverOpenMs = 700;
using fm::style::Token;
}

CKeyButton::CKeyButton( const QString& Icon, QWidget* Parent ) : QPushButton( Parent ), icon_( Icon )
{
    setFocusPolicy( Qt::NoFocus );
    setAutoDefault( false );
    fm::style::setSmall( this );
    setSizePolicy( QSizePolicy::Fixed, QSizePolicy::Fixed );
    const auto Refresh = [this] {
        updateGeometry();
        update();
    };
    connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, Refresh );
    connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, Refresh );
}

void CKeyButton::SetIcon( const QString& Icon )
{
    if( std::exchange( icon_, Icon ) != Icon ) update();
}

void CKeyButton::SetCaption( const QString& Text, const QString& Key )
{
    if( text() == Text && key_ == Key ) return;
    key_ = Key;
    setText( Text );
    updateGeometry();
    update();
}

void CKeyButton::SetCaptionLimit( int Width )
{
    if( std::exchange( limit_, Width ) == Width ) return;
    updateGeometry();
    update();
}

void CKeyButton::SetProgress( std::optional<double> Value )
{
    if( progress_ == Value ) return;
    const bool Resize = progress_.has_value() != Value.has_value();
    progress_ = Value;
    if( Resize ) updateGeometry();
    update();
}

void CKeyButton::SetDropHot( bool Hot )
{
    if( std::exchange( dropHot_, Hot ) != Hot ) update();
}

void CKeyButton::SetFlat( bool Flat )
{
    if( std::exchange( flat_, Flat ) != Flat ) update();
}

void CKeyButton::SetOn( bool On )
{
    if( std::exchange( on_, On ) != On ) update();
}

void CKeyButton::SetCollapsed( bool Collapsed )
{
    if( std::exchange( collapsed_, Collapsed ) == Collapsed ) return;
    updateGeometry();
    update();
}

// 줄의 다른 글자처럼 글꼴 설정(크기 조절)을 따르는 12px.
QFont CKeyButton::labelFont() const
{
    return fm::style::pixelFont( font(), 12 );
}

QString CKeyButton::caption() const
{
    return limit_ > 0 ? QFontMetrics( labelFont() ).elidedText( text(), Qt::ElideMiddle, limit_ ) : text();
}

QSize CKeyButton::sizeHint() const
{
    if( iconOnly() ) return { ButtonHeight, ButtonHeight };
    int Width = Padding + ( icon_.isEmpty() ? 0 : IconSize + Gap ) + QFontMetrics( labelFont() ).horizontalAdvance( caption() ) + Padding;
    if( progress_ ) Width += Gap + ProgressWidth;
    if( !key_.isEmpty() && !collapsed_ ) Width += Gap + QFontMetrics( labelFont() ).horizontalAdvance( key_ );
    // 테두리 안쪽 여백이다. 글자가 테두리에 닿지 않게 좌우 1씩 더한다.
    return { Width + 2, std::max( ButtonHeight, QFontMetrics( labelFont() ).height() + 6 ) };
}

void CKeyButton::paintEvent( QPaintEvent* )
{
    const auto&        Colors = fm::style::themeColorsFor( this );
    QStylePainter      Painter( this );
    QStyleOptionButton Option;
    initStyleOption( &Option );
    Option.text.clear();
    Option.icon = {};
    const bool Hover = isEnabled() && ( underMouse() || isDown() );
    if( !flat_ ) Painter.drawControl( QStyle::CE_PushButtonBevel, Option );
    else if( on_ || Hover )
    {
        Painter.setRenderHint( QPainter::Antialiasing );
        Painter.setPen( Qt::NoPen );
        Painter.setBrush( Colors[on_ ? Token::AccentSoft : Token::Head] );
        Painter.drawRoundedRect( rect(), 4, 4 );
    }
    if( dropHot_ )
    {
        Painter.setRenderHint( QPainter::Antialiasing );
        Painter.setPen( QPen( Colors[Token::Accent], 2 ) );
        Painter.setBrush( Colors[Token::AccentSoft] );
        Painter.drawRoundedRect( QRectF( rect() ).adjusted( 1, 1, -1, -1 ), 5, 5 );
    }
    const auto Text = isEnabled() ? Colors[Token::Fg] : Colors[Token::Fg3];
    const int  Shift = !flat_ && isDown() && Colors.isWatercolor() ? 1 : 0;
    const int  Top = ( height() - IconSize ) / 2 + Shift;
    if( iconOnly() )
    {
        fm::style::paintMenuIcon( &Painter, icon_, QRectF( ( width() - IconSize ) / 2.0 + Shift, Top, IconSize, IconSize ), Text );
        return;
    }
    Painter.setFont( labelFont() );
    int X = Padding + 1 + Shift;
    if( !icon_.isEmpty() )
    {
        fm::style::paintMenuIcon( &Painter, icon_, QRectF( X, Top, IconSize, IconSize ), Text );
        X += IconSize + Gap;
    }
    const auto Draw = [&]( const QString& Value, const QColor& Color ) {
        const int Width = QFontMetrics( labelFont() ).horizontalAdvance( Value );
        Painter.setPen( Color );
        Painter.drawText( QRect( X, Shift, Width + 2, height() ), Qt::AlignLeft | Qt::AlignVCenter, Value );
        X += Width + Gap;
    };
    Draw( caption(), Text );
    if( progress_ )
    {
        const QRectF Track( X, height() / 2.0 - 2, ProgressWidth, 4 );
        Painter.fillRect( Track, Colors[Token::Line] );
        Painter.fillRect( QRectF( Track.topLeft(), QSizeF( Track.width() * qBound( 0.0, *progress_, 1.0 ), Track.height() ) ), Colors[Token::Accent] );
        X += ProgressWidth + Gap;
    }
    if( !key_.isEmpty() && !collapsed_ ) Draw( key_, Colors[Token::Fg3] );
}

CSoloTabBar::CSoloTabBar( QWidget* Parent ) : QWidget( Parent )
{
    setObjectName( "hc.soloTabBar" );
    auto* Row = new QHBoxLayout( this );
    Row->setContentsMargins( 0, 0, 0, 0 );
    Row->setSpacing( 8 );
    const auto Add = [&]( const char* Name, const char* Icon, void ( CSoloTabBar::*Signal )() ) {
        auto* Button = new CKeyButton( Icon, this );
        Button->setObjectName( Name );
        connect( Button, &QPushButton::clicked, this, Signal );
        Button->hide();
        Row->addWidget( Button );
        return Button;
    };
    swap_ = Add( "hc.solo.swap", "forward", &CSoloTabBar::swapRequested );
    fullscreen_ = Add( "hc.solo.fullscreen", "fullscreen", &CSoloTabBar::fullscreenRequested );
    both_ = Add( "hc.solo.both", "twopanel", &CSoloTabBar::bothRequested );
    wide_ = Add( "hc.solo.wide", "solo", &CSoloTabBar::wideRequested );
    swap_->SetCaptionLimit( 360 );
    swap_->setAcceptDrops( true );
    swap_->installEventFilter( this );
    hover_.setSingleShot( true );
    hover_.setInterval( HoverOpenMs );
    connect( &hover_, &QTimer::timeout, this, &CSoloTabBar::swapRequested );
    hide();
}

void CSoloTabBar::SetLook( const Look& Value )
{
    if( look_ == Value ) return;
    look_ = Value;
    const auto Tip = []( const QString& Text, const QString& Key ) { return Key.isEmpty() ? Text : Text + " · " + Key; };
    wide_->setToolTip( Tip( tr( "이 패널만 보기" ), Value.wideKey_ ) );
    wide_->setAccessibleName( tr( "이 패널만 보기" ) );
    swap_->SetIcon( Value.hiddenRight_ ? "forward" : "back" );
    swap_->SetCaption( ( Value.hidden_ ? tr( "대상 · %1" ) : Value.hiddenRight_ ? tr( "오른쪽 · %1" ) : tr( "왼쪽 · %1" ) ).arg( Value.hiddenPath_ ), Value.swapKey_ );
    const auto Swap = Value.hidden_ ? tr( "숨은 대상 패널로 바꾸기" ) : Value.hiddenRight_ ? tr( "숨은 오른쪽 패널로 바꾸기" ) : tr( "숨은 왼쪽 패널로 바꾸기" );
    swap_->setToolTip( Tip( Swap, Value.swapKey_ ) + "\n" + Value.hiddenPath_ );
    swap_->setAccessibleName( Swap );
    fullscreen_->SetCaption( tr( "전체 화면" ), Value.fullscreenKey_ );
    fullscreen_->setToolTip( Tip( tr( "모니터 전체로 보기" ), Value.fullscreenKey_ ) );
    both_->SetCaption( Value.hidden_ ? tr( "숨은 패널 %1개" ).arg( Value.hidden_ ) : tr( "양쪽 보기" ), Value.narrow_ ? QString{} : Value.bothKey_ );
    both_->setToolTip( Value.narrow_ ? tr( "창을 넓히면 모두 보입니다" ) : Tip( Value.hidden_ ? tr( "모든 패널 보기" ) : tr( "두 패널을 나란히 보기" ), Value.bothKey_ ) );
    both_->setEnabled( !Value.narrow_ );
    wide_->setVisible( Value.wide_ );
    swap_->setVisible( Value.swap_ );
    fullscreen_->setVisible( Value.fullscreen_ );
    both_->setVisible( Value.both_ );
    if( !Value.swap_ ) hover_.stop();
    setVisible( Value.wide_ || Value.swap_ || Value.fullscreen_ || Value.both_ );
    updateGeometry();
}

bool CSoloTabBar::eventFilter( QObject* Watched, QEvent* Event )
{
    if( Watched == swap_ )
        switch( Event->type() )
        {
        case QEvent::DragEnter:
        case QEvent::DragMove:
        case QEvent::Drop:
        {
            auto* Drop = static_cast<QDropEvent*>( Event );
            Drop->ignore();
            emit fileDrag( Event, swap_ );
            const bool Over = Event->type() != QEvent::Drop && Drop->isAccepted() && Drop->dropAction() != Qt::IgnoreAction;
            swap_->SetDropHot( Over );
            if( !Over ) hover_.stop();
            else if( !hover_.isActive() )
            {
                hover_.start();
                QToolTip::showText( swap_->mapToGlobal( QPoint( 0, swap_->height() ) ), tr( "놓으면 %1(으)로 복사" ).arg( look_.hiddenPath_ ), swap_ );
            }
            return true;
        }
        case QEvent::DragLeave:
            hover_.stop();
            swap_->SetDropHot( false );
            QToolTip::hideText();
            emit fileDrag( Event, swap_ );
            return true;
        default: break;
        }
    return QWidget::eventFilter( Watched, Event );
}
