#include "stdafx.h"
#include "previewToolBar.hpp"

/// 모듈

/// UIs
#include "soloTabBar.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/MenuIcons.h>
#include <fmstyle/StylePaint.h>
#include <fmstyle/ThemeColors.h>
#include <fmstyle/ThemeManager.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAction>
#include <QEvent>
#include <QLabel>
#include <QPainter>

DECLARE_CMNLIBSV2_NAMESPACE

namespace
{
constexpr int BarHeight = 32, SideMargin = 8, Gap = 8, HeldIcon = 16, MinimumInfo = 48;
using fm::style::Token;
}

CPreviewToolBar::CPreviewToolBar( QAction* Return, QAction* Follow, QAction* Close, QWidget* Parent ) : QWidget( Parent )
{
    setObjectName( "hc.previewToolBar" );
    setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Fixed );
    return_ = add( "hc.preview.return", "listpanel", Return );
    follow_ = add( "hc.preview.follow", "chain", Follow );
    close_ = add( "hc.preview.close", "cross", Close );
    for( auto* Button : { return_, follow_, close_ } ) Button->SetFlat( true );
    previous_ = add( "hc.preview.previous", "" );
    next_ = add( "hc.preview.next", "" );
    save_ = add( "hc.preview.save", "" );
    connect( previous_, &QPushButton::clicked, this, [this] { emit stepRequested( -1 ); } );
    connect( next_, &QPushButton::clicked, this, [this] { emit stepRequested( 1 ); } );
    connect( save_, &QPushButton::clicked, this, &CPreviewToolBar::saveRequested );
    save_->SetCaption( tr( "저장" ), QKeySequence( QKeySequence::Save ).toString( QKeySequence::NativeText ) );
    separator_ = new QWidget( this );
    const auto Label = [this]( const char* Name ) {
        auto* Result = new QLabel( this );
        Result->setObjectName( Name );
        Result->setTextFormat( Qt::PlainText );
        return Result;
    };
    position_ = Label( "hc.preview.position" );
    heldIcon_ = Label( "hc.preview.heldIcon" );
    held_ = Label( "hc.preview.held" );
    info_ = Label( "hc.preview.info" );
    held_->setText( tr( "편집 보호를 위해 현재 파일 유지" ) );
    connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, &CPreviewToolBar::arrange );
    connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, &CPreviewToolBar::arrange );
    arrange();
}

CKeyButton* CPreviewToolBar::add( const char* Name, const char* Icon, QAction* Action )
{
    auto* Button = new CKeyButton( Icon, this );
    Button->setObjectName( Name );
    if( Action )
    {
        connect( Button, &QPushButton::clicked, Action, &QAction::trigger );
        const auto Sync = [Button, Action] {
            Button->setToolTip( Action->toolTip() );
            Button->setEnabled( Action->isEnabled() );
        };
        connect( Action, &QAction::changed, Button, Sync );
        Button->SetCaption( Action->text() );
        Button->setAccessibleName( Action->text() );
        Sync();
    }
    return Button;
}

void CPreviewToolBar::SetState( const State& Value )
{
    if( state_ == Value ) return;
    state_ = Value;
    arrange();
}

QSize CPreviewToolBar::minimumSizeHint() const
{
    return { 0, std::max( BarHeight, return_->sizeHint().height() + 8 ) };
}

// 넓을 때는 모두 보이고, 모자라면 파일 정보 → 편집 보호 글 → 단추의 글자 순서로 줄인다.
void CPreviewToolBar::arrange()
{
    const auto& Colors = fm::style::themeColorsFor( this );
    const auto  Font = fm::style::pixelFont( font(), 12 );
    const auto  Style = [&]( QLabel* Label, Token Color ) {
        Label->setFont( Font );
        auto Palette = Label->palette();
        if( Palette.color( QPalette::WindowText ) == Colors[Color] ) return;
        Palette.setColor( QPalette::WindowText, Colors[Color] );
        Label->setPalette( Palette );
    };
    Style( position_, Token::Fg );
    Style( held_, Token::Fg );
    Style( info_, Token::Fg2 );
    heldIcon_->setPixmap( fm::style::menuIcon( u"lock", heldIcon_ ).pixmap( QSize( HeldIcon, HeldIcon ), devicePixelRatioF() ) );

    const auto& S = state_;
    return_->SetCaption( return_->text(), S.inside_ ? S.returnKey_ : QString{} );
    close_->SetCaption( close_->text(), S.closeKey_ );
    follow_->SetOn( S.following_ );
    previous_->SetCaption( tr( "이전" ), S.inside_ ? QString{} : QString( QChar( 0x2191 ) ) );
    next_->SetCaption( tr( "다음" ), S.inside_ ? QString{} : QString( QChar( 0x2193 ) ) );
    previous_->setEnabled( !S.held_ && ( S.total_ <= 0 || S.current_ > 1 ) );
    next_->setEnabled( !S.held_ && ( S.total_ <= 0 || S.current_ < S.total_ ) );
    position_->setText( S.total_ > 0 ? tr( "%1 / %2" ).arg( S.current_ ).arg( S.total_ ) : QString{} );

    const QFontMetrics Metrics( Font );
    const auto LabelWidth = [&]( const QLabel* Label ) { return Metrics.horizontalAdvance( Label->text() ) + 2; };
    const int  Room = width() - 2 * SideMargin;
    bool       ShowHeld = S.held_, Collapsed = false;
    const auto Needed = [&] {
        for( auto* Button : { return_, follow_, close_ } ) Button->SetCollapsed( Collapsed );
        int Width = return_->sizeHint().width() + Gap + follow_->sizeHint().width() + Gap + close_->sizeHint().width();
        if( S.solo_ )
        {
            Width += 1 + 2 * Gap + previous_->sizeHint().width() + Gap + next_->sizeHint().width();
            if( S.total_ > 0 ) Width += Gap + LabelWidth( position_ );
        }
        if( S.held_ )
        {
            if( S.save_ ) Width += Gap + save_->sizeHint().width();
            if( ShowHeld ) Width += Gap + HeldIcon + 4 + LabelWidth( held_ );
        }
        return Width;
    };
    if( Needed() > Room && ShowHeld ) ShowHeld = false;
    if( Needed() > Room ) Collapsed = true;
    const int Used = Needed();

    const auto Middle = ( height() - 1 ) / 2.0;
    int        X = SideMargin;
    const auto Put = [&]( QWidget* Item, int Width, int Height ) {
        Item->setGeometry( X, qRound( Middle - Height / 2.0 ), Width, Height );
        X += Width;
    };
    const auto PutButton = [&]( CKeyButton* Button ) {
        const auto Size = Button->sizeHint();
        Put( Button, Size.width(), Size.height() );
        X += Gap;
    };
    PutButton( return_ );
    PutButton( follow_ );
    for( auto* Item : std::initializer_list<QWidget*>{ separator_, previous_, next_ } ) Item->setVisible( S.solo_ );
    position_->setVisible( S.solo_ && S.total_ > 0 );
    if( S.solo_ )
    {
        Put( separator_, 1, 16 );
        X += Gap;
        PutButton( previous_ );
        if( S.total_ > 0 ) { Put( position_, LabelWidth( position_ ), Metrics.height() ); X += Gap; }
        PutButton( next_ );
    }
    heldIcon_->setVisible( ShowHeld );
    held_->setVisible( ShowHeld );
    save_->setVisible( S.held_ && S.save_ );
    if( ShowHeld )
    {
        Put( heldIcon_, HeldIcon, HeldIcon );
        X += 4;
        Put( held_, LabelWidth( held_ ), Metrics.height() );
        X += Gap;
    }
    if( S.held_ && S.save_ ) PutButton( save_ );
    const auto CloseSize = close_->sizeHint();
    const int  Left = X;
    X = std::max( Left, width() - SideMargin - CloseSize.width() );
    const int Right = X;
    Put( close_, CloseSize.width(), CloseSize.height() );

    // 폴더 경로는 앞을 줄인다. 해상도와 크기는 마지막까지 남긴다.
    const auto Detail = S.detail_;
    const auto Folder = S.solo_ ? S.folder_ : QString{};
    const int  Space = std::min( Right - Gap - Left, Room - Used - Gap );
    QString    Shown;
    if( Space >= MinimumInfo )
    {
        const auto Separator = Folder.isEmpty() || Detail.isEmpty() ? QString{} : QStringLiteral( " · " );
        const int  Tail = Metrics.horizontalAdvance( Separator + Detail );
        if( !Folder.isEmpty() && Space - Tail >= MinimumInfo ) Shown = Metrics.elidedText( Folder, Qt::ElideMiddle, Space - Tail ) + Separator + Detail;
        else Shown = Metrics.elidedText( Detail, Qt::ElideRight, Space );
    }
    info_->setText( Shown );
    info_->setToolTip( Folder.isEmpty() ? QString{} : Folder );
    info_->setVisible( !Shown.isEmpty() );
    const int InfoWidth = LabelWidth( info_ );
    info_->setGeometry( Right - Gap - InfoWidth, qRound( Middle - Metrics.height() / 2.0 ), InfoWidth, Metrics.height() );
    if( const int Height = minimumSizeHint().height(); minimumHeight() != Height ) setFixedHeight( Height );
    update();
}

void CPreviewToolBar::resizeEvent( QResizeEvent* Event )
{
    QWidget::resizeEvent( Event );
    arrange();
}

void CPreviewToolBar::changeEvent( QEvent* Event )
{
    QWidget::changeEvent( Event );
    if( Event->type() == QEvent::FontChange || Event->type() == QEvent::DevicePixelRatioChange ) arrange();
}

void CPreviewToolBar::paintEvent( QPaintEvent* )
{
    const auto& Colors = fm::style::themeColorsFor( this );
    QPainter    Painter( this );
    Painter.fillRect( rect(), Colors[Token::Surface] );
    Painter.fillRect( QRect( 0, height() - 1, width(), 1 ), Colors[Token::Line] );
    if( state_.solo_ ) Painter.fillRect( separator_->geometry(), Colors[Token::Line] );
}
