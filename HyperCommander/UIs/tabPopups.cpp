#include "stdafx.h"
#include "tabPopups.hpp"

/// 모듈

/// UIs
#include "panelSet.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/commandMgr.hpp"
#include "UniqueLibs/commandUiConfig.hpp"
#include "UniqueLibs/qtPopupPanel.hpp"

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/Glyphs.h>
#include <fmstyle/TabMarks.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/DialogHeader.h>
#include <fmwidgets/InputPopup.h>
#include <fmwidgets/Label.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAbstractButton>
#include <QApplication>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListView>
#include <QLoggingCategory>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QStyledItemDelegate>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY( lcTabPopups, "hc.ui.tabs" )

namespace hc::ui
{
using fm::style::Token;
using fm::ui::Label;

namespace
{
constexpr int Edge = 16, RowHeight = 56, HeadHeight = 28, FootHeight = 32, ListWidth = 480, NameWidth = 520;
constexpr int RevealDelay = 200, WatchInterval = 40;
enum Role { RowRole = Qt::UserRole + 1, HeadRole };

QString PanelName( const CmpPanel* Panel )
{
    const auto* Set = CPanelSet::Owner( Panel );
    return Set ? Set->DisplayName( Panel ) : QString{};
}

// 탭 색 견본 하나( 32 × 32 ).
class Swatch final : public QAbstractButton
{
public:
    Swatch( int Color, QWidget* Parent ) : QAbstractButton( Parent ), color_( Color )
    {
        setCheckable( true );
        setAutoExclusive( true );
        setFixedSize( 32, 32 );
        setToolTip( TabColorName( Color ) );
        setAccessibleName( TabColorName( Color ) );
        setObjectName( QStringLiteral( "hc.tabColor.%1" ).arg( Color ) );
    }

protected:
    void paintEvent( QPaintEvent* ) override
    {
        const auto& Colors = fm::style::themeColorsFor( this );
        QPainter Painter( this );
        Painter.setRenderHint( QPainter::Antialiasing );
        const qreal Pen = isChecked() ? 2 : 1;
        Painter.setPen( QPen( Colors[isChecked() ? Token::Accent : underMouse() ? Token::BtnLine : Token::Line], Pen ) );
        Painter.setBrush( Colors[Token::Surface] );
        Painter.drawRoundedRect( QRectF( rect() ).adjusted( Pen / 2, Pen / 2, -Pen / 2, -Pen / 2 ), 4, 4 );
        fm::style::tabColorIcon( fm::style::TabColor( color_ ), this ).paint( &Painter, QRect( 8, 8, 16, 16 ) );
        if( hasFocus() && !isChecked() )
        {
            Painter.setBrush( Qt::NoBrush );
            Painter.setPen( QPen( Colors[Token::Focus], 1 ) );
            Painter.drawRoundedRect( QRectF( rect() ).adjusted( 2.5, 2.5, -2.5, -2.5 ), 3, 3 );
        }
    }

private:
    int color_;
};

QFont Sized( QFont Font, int Pixels, QFont::Weight Weight = QFont::Normal )
{
    Font.setPixelSize( Pixels );
    Font.setWeight( Weight );
    return Font;
}

// 색 막대 · 그림 · 이름과 자물쇠 · 위치. 탭 목록은 왼쪽에 번호가 있고, 고른 줄에 닫기 단추가 있다.
class RowDelegate final : public QStyledItemDelegate
{
public:
    RowDelegate( bool Numbers, QObject* Parent ) : QStyledItemDelegate( Parent ), numbers_( Numbers ) {}

    static QRect CloseRect( const QRect& Row ) { return QRect( Row.right() - 36, Row.center().y() - 11, 24, 24 ); }

    QSize sizeHint( const QStyleOptionViewItem&, const QModelIndex& Index ) const override
    {
        return { ListWidth, Index.data( HeadRole ).isValid() ? HeadHeight : RowHeight };
    }

    void paint( QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index ) const override
    {
        const auto& Colors = fm::style::themeColorsFor( Option.widget );
        const auto  Row = Option.rect;
        Painter->save();
        if( const auto Head = Index.data( HeadRole ); Head.isValid() )
        {
            Painter->setFont( Sized( Option.font, 12 ) );
            Painter->setPen( Colors[Token::Fg2] );
            Painter->drawText( Row.adjusted( Edge, 0, -Edge, 0 ), Qt::AlignVCenter | Qt::AlignLeft, Head.toString() );
            Painter->restore();
            return;
        }
        const auto Value = Index.data( RowRole ).value<TabRow>();
        const bool Chosen = Option.state.testFlag( QStyle::State_Selected );
        if( Chosen ) Painter->fillRect( Row, Colors[Token::AccentSoft] );
        const int Middle = Row.top() + Row.height() / 2;
        if( numbers_ && Value.number_ > 0 )
        {
            Painter->setFont( Sized( Option.font, 14 ) );
            Painter->setPen( Colors[Token::Fg2] );
            Painter->drawText( QRect( Row.left(), Row.top(), 32, Row.height() ), Qt::AlignVCenter | Qt::AlignRight, QString::number( Value.number_ ) );
        }
        fm::style::paintTabColor( Painter, QRectF( Row.left() + 40, Middle - 8, 4, 16 ), 2, fm::style::TabColor( Value.info_.color_ ), Colors );
        Value.info_.icon_.paint( Painter, QRect( Row.left() + 52, Middle - 8, 16, 16 ) );
        const int Left = Row.left() + 76;
        const int Right = numbers_ && Chosen ? CloseRect( Row ).left() - 8 : Row.right() - Edge;
        const auto NameFont = Sized( Option.font, 15 );
        const QFontMetrics NameMetrics( NameFont );
        const bool Locked = Value.info_.lock_ != hc::workspace::TabLockKind::None;
        const auto Name = NameMetrics.elidedText( Value.info_.title_, Qt::ElideRight, Right - Left - ( Locked ? 24 : 0 ) );
        Painter->setFont( NameFont );
        Painter->setPen( Colors[Token::Fg] );
        const QRect NameRect( Left, Row.top() + 9, Right - Left, 20 );
        Painter->drawText( NameRect, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine, Name );
        if( Locked )
            fm::style::paintTabLock( Painter, QRectF( Left + NameMetrics.horizontalAdvance( Name ) + 8, NameRect.center().y() - 6, 14, 14 ),
                Value.info_.lock_ == hc::workspace::TabLockKind::Open ? fm::style::TabLock::Open : fm::style::TabLock::Closed, Colors[Token::Fg2] );
        auto Place = TabCrumbs( Value.info_.place_ );
        if( !numbers_ && Value.current_ ) Place += QCoreApplication::translate( "hc::ui::TabSwitcher", " · 지금 탭" );
        const auto PlaceFont = Sized( Option.font, 12 );
        Painter->setFont( PlaceFont );
        Painter->setPen( Colors[Token::Fg2] );
        Painter->drawText( QRect( Left, Row.top() + 30, Right - Left, 16 ), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine,
            QFontMetrics( PlaceFont ).elidedText( Place, Qt::ElideMiddle, Right - Left ) );
        if( numbers_ && Chosen )
        {
            const auto Box = CloseRect( Row );
            fm::style::glyphIcon( fm::style::Glyph::Close, Colors[Token::Fg], 8 ).paint( Painter, QRect( Box.left() + 8, Box.top() + 8, 8, 8 ) );
        }
        Painter->restore();
    }

private:
    bool numbers_;
};

QListView* MakeList( bool Numbers, QStandardItemModel* Model, QWidget* Parent )
{
    auto* List = new QListView( Parent );
    List->setModel( Model );
    List->setItemDelegate( new RowDelegate( Numbers, List ) );
    List->setFrameShape( QFrame::NoFrame );
    List->setFocusPolicy( Qt::NoFocus );
    List->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
    List->setVerticalScrollMode( QAbstractItemView::ScrollPerPixel );
    List->setEditTriggers( QAbstractItemView::NoEditTriggers );
    List->setSelectionMode( QAbstractItemView::SingleSelection );
    List->setMouseTracking( true );
    List->viewport()->setAutoFillBackground( false );
    List->setStyleSheet( QStringLiteral( "QListView { background: transparent; border: none; }" ) );
    return List;
}

QStandardItem* MakeHead( const QString& Text )
{
    auto* Item = new QStandardItem( Text );
    Item->setData( Text, HeadRole );
    Item->setFlags( Qt::NoItemFlags );
    return Item;
}

QStandardItem* MakeRow( const TabRow& Value )
{
    auto* Item = new QStandardItem( Value.info_.title_ );
    Item->setData( QVariant::fromValue( Value ), RowRole );
    Item->setData( Value.info_.title_ + QStringLiteral( ", " ) + TabCrumbs( Value.info_.place_ ), Qt::AccessibleTextRole );
    Item->setFlags( Qt::ItemIsEnabled | Qt::ItemIsSelectable );
    return Item;
}

QWidget* MakeFoot( const QString& Left, const QString& Right, QWidget* Parent )
{
    auto* Foot = new QWidget( Parent );
    Foot->setFixedHeight( FootHeight );
    auto* Line = new QHBoxLayout( Foot );
    Line->setContentsMargins( Edge, 0, Edge, 0 );
    Line->addWidget( new Label( Left, Label::Meta ), 1 );
    Line->addWidget( new Label( Right, Label::Meta ) );
    return Foot;
}
}

QString TabCrumbs( const QString& Place )
{
    auto Text = Place;
    if( Text.startsWith( QStringLiteral( "\\\\?\\UNC\\" ), Qt::CaseInsensitive ) ) Text.remove( 0, 8 );
    else if( Text.startsWith( QStringLiteral( "\\\\?\\" ) ) ) Text.remove( 0, 4 );
    const auto Parts = Text.replace( '/', '\\' ).split( '\\', Qt::SkipEmptyParts );
    return Parts.isEmpty() ? Place : Parts.join( QStringLiteral( " › " ) );
}

QString TabColorName( int Color )
{
    static const char* const Names[] = { QT_TRANSLATE_NOOP( "hc::ui::TabColorPicker", "없음" ), QT_TRANSLATE_NOOP( "hc::ui::TabColorPicker", "빨강" ),
        QT_TRANSLATE_NOOP( "hc::ui::TabColorPicker", "주황" ), QT_TRANSLATE_NOOP( "hc::ui::TabColorPicker", "노랑" ), QT_TRANSLATE_NOOP( "hc::ui::TabColorPicker", "초록" ),
        QT_TRANSLATE_NOOP( "hc::ui::TabColorPicker", "파랑" ), QT_TRANSLATE_NOOP( "hc::ui::TabColorPicker", "보라" ) };
    return QCoreApplication::translate( "hc::ui::TabColorPicker", Names[Color >= 0 && Color < fm::style::kTabColorCount ? Color : 0] );
}

// ---------------------------------------------------------------- 색 견본

TabColorPicker::TabColorPicker( QWidget* Parent ) : QWidget( Parent )
{
    setObjectName( "hc.tabColors" );
    auto* Line = new QHBoxLayout( this );
    Line->setContentsMargins( 0, 0, 0, 0 );
    Line->setSpacing( 8 );
    for( int Color = 0; Color < fm::style::kTabColorCount; ++Color )
    {
        auto* Item = new Swatch( Color, this );
        connect( Item, &QAbstractButton::toggled, this, [this, Color]( bool On ) {
            if( !On || color_ == Color ) return;
            color_ = Color;
            emit colorChanged( Color );
        } );
        Line->addWidget( Item );
        swatches_.append( Item );
    }
    Line->addStretch( 1 );
    swatches_.first()->setChecked( true );
}

void TabColorPicker::SetColor( int Color )
{
    swatches_[Color >= 0 && Color < swatches_.size() ? Color : 0]->setChecked( true );
}

// ---------------------------------------------------------------- 판

TabPopupFrame::TabPopupFrame( Qt::WindowFlags Kind, QWidget* Parent )
    : QFrame( Parent, Kind | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint )
{
    setAttribute( Qt::WA_TranslucentBackground );
    setAttribute( Qt::WA_DeleteOnClose );
    rows_ = new QVBoxLayout( this );
    rows_->setContentsMargins( ShadowMargins + QMargins( 1, 1, 1, 1 ) );
    rows_->setSpacing( 0 );
    connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] { update(); } );
}

QRect TabPopupFrame::PanelRect() const { return rect().marginsRemoved( ShadowMargins ); }

void TabPopupFrame::ShowAt( const QPoint& At, const QWidget* Owner )
{
    adjustSize();
    const QSize Panel = size().shrunkBy( ShadowMargins );
    auto Area = Owner->screen()->availableGeometry();
    if( const auto Frame = QRect( Owner->window()->mapToGlobal( QPoint() ), Owner->window()->size() ).intersected( Area ); Frame.width() >= Panel.width() + Edge )
    {
        Area.setLeft( Frame.left() );
        Area.setRight( Frame.right() );
    }
    QPoint Place = At;
    Place.setX( qBound( Area.left(), Place.x(), qMax( Area.left(), Area.right() + 1 - Panel.width() ) ) );
    Place.setY( qBound( Area.top(), Place.y(), qMax( Area.top(), Area.bottom() + 1 - Panel.height() ) ) );
    move( Place - QPoint( ShadowMargins.left(), ShadowMargins.top() ) );
    show();
}

void TabPopupFrame::paintEvent( QPaintEvent* Event )
{
    PaintPopupPanel( this, Event );
    const auto& Colors = fm::style::themeColorsFor( this );
    QPainter Painter( this );
    Painter.setRenderHint( QPainter::Antialiasing );
    const auto Panel = PanelRect();
    QPainterPath Inner;
    Inner.addRoundedRect( QRectF( Panel ).adjusted( 1, 1, -1, -1 ), 7, 7 );
    Painter.setClipPath( Inner );
    const auto Band = [&]( const QWidget* From, int Bottom, Token Color ) {
        const int Top = From->mapTo( this, QPoint() ).y();
        Painter.fillRect( QRect( Panel.left(), Top, Panel.width(), Bottom - Top ), Colors[Color] );
        Painter.fillRect( QRect( Panel.left(), Top, Panel.width(), 1 ), Colors[Token::Line] );
    };
    if( body_ ) Band( body_, foot_ ? foot_->mapTo( this, QPoint() ).y() : Panel.bottom() + 1, Token::Win );
    if( foot_ ) Band( foot_, Panel.bottom() + 1, body_ ? Token::Foot : Token::Win );
}

// ---------------------------------------------------------------- 이름과 색

TabNamePopup::TabNamePopup( const QString& Name, const QString& Folder, const QString& Place, int Color, QWidget* Parent )
    : TabPopupFrame( Qt::Popup, Parent ), folder_( Folder )
{
    setObjectName( "hc.tabName" );
    setAccessibleName( tr( "탭 이름과 색" ) );
    fm::ui::InputPopup::install( this );

    auto* Head = new QWidget( this );
    auto* HeadLine = new QHBoxLayout( Head );
    HeadLine->setContentsMargins( Edge, Edge, Edge, Edge );
    HeadLine->setSpacing( 8 );
    auto* Title = new fm::ui::DialogHeader( Head );
    Title->setGlyph( fm::ui::glyph::Rename );
    Title->setTitle( tr( "탭 이름과 색" ) );
    Title->setSubtitle( TabCrumbs( Place ) );
    Title->setSubtitleElide( Qt::ElideMiddle );
    auto* Shut = new fm::ui::Button( Head );
    Shut->setIcon( fm::style::glyphIcon( fm::style::Glyph::Close, fm::style::themeColorsFor( this )[Token::Fg], 8 ) );
    Shut->setIconSize( { 8, 8 } );
    Shut->setRole( fm::ui::Button::Subtle );
    Shut->setCompact( true );
    Shut->setFixedSize( 24, 24 );
    Shut->setFocusPolicy( Qt::NoFocus );
    Shut->setToolTip( tr( "닫기" ) );
    Shut->setAccessibleName( tr( "닫기" ) );
    HeadLine->addWidget( Title, 1 );
    HeadLine->addWidget( Shut, 0, Qt::AlignTop );
    rows_->addWidget( Head );

    body_ = new QWidget( this );
    auto* Form = new QGridLayout( body_ );
    Form->setContentsMargins( Edge, Edge + 1, Edge, Edge );
    Form->setHorizontalSpacing( Edge );
    Form->setVerticalSpacing( Edge );
    Form->setColumnMinimumWidth( 0, 128 );
    Form->setColumnStretch( 1, 1 );
    name_ = new QLineEdit( Name.isEmpty() ? Folder : Name );
    name_->setObjectName( "hc.tabName.edit" );
    name_->setMinimumHeight( 32 );
    name_->setMaxLength( hc::workspace::MaxTabName );
    name_->selectAll();
    auto* NameLabel = new QLabel( tr( "이름" ) );
    NameLabel->setBuddy( name_ );
    name_->setAccessibleName( NameLabel->text() );
    auto* Hint = new Label( tr( "비워 두면 폴더 이름을 씁니다. 바꾼 이름은 폴더를 옮겨 다녀도 그대로입니다." ), Label::Help );
    Hint->setWordWrap( true );
    colors_ = new TabColorPicker;
    colors_->SetColor( Color );
    Form->addWidget( NameLabel, 0, 0 );
    Form->addWidget( name_, 0, 1 );
    Form->addWidget( Hint, 1, 1 );
    Form->addWidget( new QLabel( tr( "색" ) ), 2, 0 );
    Form->addWidget( colors_, 2, 1 );
    rows_->addWidget( body_ );

    foot_ = new QWidget( this );
    auto* FootLine = new QHBoxLayout( foot_ );
    FootLine->setContentsMargins( Edge, Edge + 1, Edge, Edge );
    FootLine->setSpacing( 8 );
    auto* Reset = new fm::ui::Button( tr( "폴더 이름으로 되돌리기" ) );
    Reset->setObjectName( "hc.tabName.reset" );
    Reset->setRole( fm::ui::Button::Subtle );
    auto* Cancel = new fm::ui::Button( tr( "취소" ) );
    Cancel->setObjectName( "hc.tabName.cancel" );
    auto* Accept = new fm::ui::Button( tr( "확인" ) );
    Accept->setObjectName( "hc.tabName.accept" );
    Accept->setRole( fm::ui::Button::Primary );
    for( auto* Button : { Reset, Cancel, Accept } ) { Button->setMinimumHeight( 32 ); Button->setAutoDefault( false ); }
    // 단추의 기본 최소 폭( 88 )보다 좁게 글자에 맞춘다.
    for( auto* Button : { Cancel, Accept } ) Button->setFixedWidth( qMax( 64, Button->fontMetrics().horizontalAdvance( Button->text() ) + 34 ) );
    FootLine->addWidget( Reset );
    FootLine->addStretch( 1 );
    FootLine->addWidget( Cancel );
    FootLine->addWidget( Accept );
    rows_->addWidget( foot_ );

    connect( Shut, &QPushButton::clicked, this, &QWidget::close );
    connect( Cancel, &QPushButton::clicked, this, &QWidget::close );
    connect( Accept, &QPushButton::clicked, this, &TabNamePopup::submit );
    connect( Reset, &QPushButton::clicked, this, [this] { name_->setText( folder_ ); name_->selectAll(); name_->setFocus( Qt::OtherFocusReason ); } );
    setFixedWidth( NameWidth + ShadowMargins.left() + ShadowMargins.right() );
    name_->setFocus( Qt::OtherFocusReason );
}

void TabNamePopup::submit()
{
    const auto Text = name_->text().simplified();
    const int Color = colors_->Color();
    // 받는 쪽이 창을 다시 그려도 이 창이 남아 있지 않게 먼저 닫는다. 지우기는 이벤트 루프로 미뤄진다.
    close();
    emit accepted( Text == folder_ ? QString{} : Text, Color );
}

void TabNamePopup::keyPressEvent( QKeyEvent* Event )
{
    if( Event->key() == Qt::Key_Return || Event->key() == Qt::Key_Enter ) { Event->accept(); submit(); return; }
    if( Event->key() == Qt::Key_Escape ) { Event->accept(); close(); return; }
    if( colors_->isAncestorOf( focusWidget() ) && ( Event->key() == Qt::Key_Left || Event->key() == Qt::Key_Right ) )
    {
        const int Next = ( colors_->Color() + ( Event->key() == Qt::Key_Left ? fm::style::kTabColorCount - 1 : 1 ) ) % fm::style::kTabColorCount;
        colors_->SetColor( Next );
        if( auto* Item = colors_->findChild<QWidget*>( QStringLiteral( "hc.tabColor.%1" ).arg( Next ) ) ) Item->setFocus( Qt::OtherFocusReason );
        Event->accept();
        return;
    }
    TabPopupFrame::keyPressEvent( Event );
}

// ---------------------------------------------------------------- 탭 목록

TabListPopup::TabListPopup( TyRows Rows, QWidget* Parent ) : TabPopupFrame( Qt::Popup, Parent ), source_( std::move( Rows ) )
{
    setObjectName( "hc.tabList" );
    setAccessibleName( tr( "탭 목록" ) );
    fm::ui::InputPopup::install( this );
    auto* Top = new QWidget( this );
    auto* TopLine = new QVBoxLayout( Top );
    TopLine->setContentsMargins( Edge, 12, Edge, 8 );
    find_ = new QLineEdit;
    find_->setObjectName( "hc.tabList.find" );
    find_->setMinimumHeight( 32 );
    find_->setPlaceholderText( tr( "탭 이름이나 경로" ) );
    find_->setAccessibleName( find_->placeholderText() );
    auto* Mark = find_->addAction( fm::style::glyphIcon( fm::style::Glyph::Search, fm::style::themeColorsFor( this )[Token::Fg2], 16 ), QLineEdit::LeadingPosition );
    Mark->setEnabled( false );
    TopLine->addWidget( find_ );
    rows_->addWidget( Top );
    model_ = new QStandardItemModel( this );
    list_ = MakeList( true, model_, this );
    list_->setObjectName( "hc.tabList.rows" );
    rows_->addWidget( list_ );
    auto* Empty = new Label( tr( "맞는 탭이 없습니다." ), Label::Meta );
    Empty->setAlignment( Qt::AlignCenter );
    Empty->setFixedHeight( RowHeight );
    empty_ = Empty;
    rows_->addWidget( empty_ );
    foot_ = MakeFoot( tr( "↑↓ 고르기 · Enter 이동 · Del 닫기" ), tr( "Alt+1–9 바로 가기" ), this );
    rows_->addWidget( foot_ );
    find_->installEventFilter( this );
    list_->viewport()->installEventFilter( this );
    connect( find_, &QLineEdit::textChanged, this, &TabListPopup::Refresh );
    connect( list_, &QListView::entered, this, [this]( const QModelIndex& Index ) { if( Index.data( RowRole ).isValid() ) list_->setCurrentIndex( Index ); } );
    setFixedWidth( ListWidth + 2 + ShadowMargins.left() + ShadowMargins.right() );
    Refresh();
    find_->setFocus( Qt::OtherFocusReason );
}

void TabListPopup::Refresh()
{
    const auto Kept = list_->currentIndex().data( RowRole ).value<TabRow>();
    const int KeptRow = list_->currentIndex().row();
    const bool First = model_->rowCount() == 0;
    const auto Text = find_->text().trimmed();
    const auto All = source_();
    model_->clear();
    const CmpPanel* Group = nullptr;
    int Choice = -1;
    for( const auto& Row : All )
    {
        if( !Text.isEmpty() && !Row.info_.title_.contains( Text, Qt::CaseInsensitive ) && !Row.info_.place_.contains( Text, Qt::CaseInsensitive )
            && !TabCrumbs( Row.info_.place_ ).contains( Text, Qt::CaseInsensitive ) ) continue;
        if( Row.panel_ != Group )
        {
            Group = Row.panel_;
            const auto Count = std::ranges::count_if( All, [&]( const TabRow& Other ) { return Other.panel_ == Group; } );
            model_->appendRow( MakeHead( QStringLiteral( "%1 · %2" ).arg( PanelName( Row.panel_ ) ).arg( Count ) ) );
        }
        if( First ? Row.current_ && Choice < 0 : Row.panel_ == Kept.panel_ && Row.info_.id_ == Kept.info_.id_ ) Choice = model_->rowCount();
        model_->appendRow( MakeRow( Row ) );
    }
    const auto IsRow = [this]( int Row ) { return model_->index( Row, 0 ).data( RowRole ).isValid(); };
    // 닫은 탭의 자리에 있는 다음 탭을 고른다. 끝이면 앞 탭이다.
    if( Choice < 0 && model_->rowCount() > 0 )
    {
        Choice = qBound( 0, Text.isEmpty() ? KeptRow : 0, model_->rowCount() - 1 );
        while( Choice < model_->rowCount() && !IsRow( Choice ) ) ++Choice;
        while( Choice >= model_->rowCount() || ( Choice > 0 && !IsRow( Choice ) ) ) --Choice;
    }
    list_->setVisible( model_->rowCount() > 0 );
    empty_->setVisible( model_->rowCount() == 0 );
    fit();
    if( Choice >= 0 ) { list_->setCurrentIndex( model_->index( Choice, 0 ) ); list_->scrollTo( list_->currentIndex() ); }
}

void TabListPopup::fit()
{
    int Height = 0;
    for( int Row = 0; Row < model_->rowCount(); ++Row ) Height += model_->index( Row, 0 ).data( RowRole ).isValid() ? RowHeight : HeadHeight;
    // 탭이 많으면 이 창 안에서 굴린다. 창 높이를 넘지 않는다.
    const auto* Owner = parentWidget() ? parentWidget()->window() : nullptr;
    const int Limit = qMax( RowHeight * 3, ( Owner ? qMin( Owner->height(), screen()->availableGeometry().height() ) : 720 ) - 160 );
    list_->setFixedHeight( qMin( Height, Limit ) );
    adjustSize();
}

void TabListPopup::step( int Delta )
{
    const int Count = model_->rowCount();
    int Row = list_->currentIndex().row();
    for( int Tries = 0; Tries < Count; ++Tries )
    {
        Row = ( Row + ( Delta > 0 ? 1 : -1 ) + Count ) % Count;
        if( !model_->index( Row, 0 ).data( RowRole ).isValid() ) continue;
        list_->setCurrentIndex( model_->index( Row, 0 ) );
        // 묶음의 첫 줄을 고르면 그 이름도 보인다.
        if( Row > 0 && !model_->index( Row - 1, 0 ).data( RowRole ).isValid() ) list_->scrollTo( model_->index( Row - 1, 0 ) );
        list_->scrollTo( list_->currentIndex() );
        return;
    }
}

void TabListPopup::go( const QModelIndex& Index )
{
    const auto Row = Index.data( RowRole ).value<TabRow>();
    if( !Row.panel_ ) return;
    close();
    emit activated( Row.panel_, Row.info_.id_ );
}

void TabListPopup::shut( const QModelIndex& Index )
{
    const auto Row = Index.data( RowRole ).value<TabRow>();
    if( !Row.panel_ ) return;
    const QPointer<TabListPopup> Alive( this );
    emit closeRequested( Row.panel_, Row.info_.id_ );
    if( Alive ) Refresh();
}

bool TabListPopup::eventFilter( QObject* Object, QEvent* Event )
{
    if( Object == find_ && Event->type() == QEvent::KeyPress )
    {
        auto* Key = static_cast<QKeyEvent*>( Event );
        const auto Plain = Key->modifiers() & ~Qt::KeypadModifier;
        if( Plain == Qt::AltModifier && Key->key() >= Qt::Key_1 && Key->key() <= Qt::Key_9 )
        {
            for( int Row = 0; Row < model_->rowCount(); ++Row )
                if( const auto Index = model_->index( Row, 0 ); Index.data( RowRole ).value<TabRow>().number_ == Key->key() - Qt::Key_0 ) { go( Index ); break; }
            return true;
        }
        if( Plain != Qt::NoModifier ) return false;
        switch( Key->key() )
        {
        case Qt::Key_Up: step( -1 ); return true;
        case Qt::Key_Down: step( 1 ); return true;
        case Qt::Key_PageUp: for( int Count = 0; Count < 5; ++Count ) step( -1 ); return true;
        case Qt::Key_PageDown: for( int Count = 0; Count < 5; ++Count ) step( 1 ); return true;
        case Qt::Key_Return: case Qt::Key_Enter: go( list_->currentIndex() ); return true;
        case Qt::Key_Escape: close(); return true;
        case Qt::Key_Delete:
            // 찾는 글자를 지우는 중이면 글자를 지운다.
            if( find_->hasSelectedText() || find_->cursorPosition() < find_->text().size() ) return false;
            shut( list_->currentIndex() );
            return true;
        default: return false;
        }
    }
    if( Object == list_->viewport() && ( Event->type() == QEvent::MouseButtonRelease || Event->type() == QEvent::MouseButtonPress ) )
    {
        const auto* Mouse = static_cast<QMouseEvent*>( Event );
        if( Event->type() == QEvent::MouseButtonPress ) return true;
        const auto Index = list_->indexAt( Mouse->position().toPoint() );
        if( !Index.data( RowRole ).isValid() ) return true;
        const bool Shut = Mouse->button() == Qt::MiddleButton
            || ( Mouse->button() == Qt::LeftButton && RowDelegate::CloseRect( list_->visualRect( Index ) ).contains( Mouse->position().toPoint() ) );
        if( Shut ) shut( Index ); else if( Mouse->button() == Qt::LeftButton ) go( Index );
        return true;
    }
    return TabPopupFrame::eventFilter( Object, Event );
}

// ---------------------------------------------------------------- 전환 창

namespace
{
class SwitcherFrame final : public TabPopupFrame
{
public:
    SwitcherFrame( const QString& Title, const QList<TabRow>& Rows, std::function<void( int )> Pick, QWidget* Parent ) : TabPopupFrame( Qt::ToolTip, Parent )
    {
        setObjectName( "hc.tabSwitcher" );
        setAttribute( Qt::WA_ShowWithoutActivating );
        setFocusPolicy( Qt::NoFocus );
        auto* Head = new Label( Title, Label::Meta );
        Head->setContentsMargins( Edge, 8, Edge, 0 );
        Head->setFixedHeight( 32 );
        rows_->addWidget( Head );
        auto* Model = new QStandardItemModel( this );
        for( const auto& Row : Rows ) Model->appendRow( MakeRow( Row ) );
        list_ = MakeList( false, Model, this );
        list_->setObjectName( "hc.tabSwitcher.rows" );
        const int Limit = qMax( RowHeight * 3, Parent->window()->height() - 200 );
        list_->setFixedHeight( qMin( int( Rows.size() ) * RowHeight, Limit / RowHeight * RowHeight ) );
        rows_->addWidget( list_ );
        foot_ = MakeFoot( QCoreApplication::translate( "hc::ui::TabSwitcher", "Ctrl을 놓으면 이동 · Esc 취소" ), QCoreApplication::translate( "hc::ui::TabSwitcher", "Shift 반대로" ), this );
        rows_->addWidget( foot_ );
        connect( list_, &QListView::clicked, this, [Pick = std::move( Pick )]( const QModelIndex& Index ) { Pick( Index.row() ); } );
        setFixedWidth( ListWidth + 2 + ShadowMargins.left() + ShadowMargins.right() );
    }
    void Choose( int Row )
    {
        list_->setCurrentIndex( list_->model()->index( Row, 0 ) );
        list_->scrollTo( list_->currentIndex() );
    }

private:
    QListView* list_ = nullptr;
};
}

TabSwitcher::TabSwitcher( QWidget* Window ) : QObject( Window ), window_( Window )
{
    setObjectName( "hc.tabSwitch" );
    ctrlDown_ = [] { return ( GetAsyncKeyState( VK_CONTROL ) & 0x8000 ) != 0; };
    reveal_.setSingleShot( true );
    reveal_.setInterval( RevealDelay );
    watch_.setInterval( WatchInterval );
    connect( &reveal_, &QTimer::timeout, this, &TabSwitcher::reveal );
    // Ctrl 을 뗀 신호가 다른 창으로 가도 끝낸다.
    connect( &watch_, &QTimer::timeout, this, [this] { if( !ctrlDown_() ) commit(); } );
}

bool TabSwitcher::Step( CmpPanel* Panel, int Delta )
{
    if( Active() ) { move( Delta ); return true; }
    if( !Panel || !ctrlDown_() ) return false;
    const auto Order = Panel->SwitchOrder();
    if( Order.size() < 2 ) return false;
    panel_ = Panel;
    order_ = Order;
    at_ = qMax( 0, int( Order.indexOf( Panel->DescribeTab( Panel->CurrentTabIndex() ).id_ ) ) );
    qApp->installEventFilter( this );
    connect( qApp, &QGuiApplication::applicationStateChanged, this, &TabSwitcher::Cancel, Qt::UniqueConnection );
    watch_.start();
    reveal_.start();
    move( Delta );
    return true;
}

void TabSwitcher::move( int Delta )
{
    at_ = int( ( at_ + Delta % order_.size() + order_.size() ) % order_.size() );
    if( auto* Frame = static_cast<SwitcherFrame*>( popup_.data() ) ) Frame->Choose( at_ );
}

void TabSwitcher::reveal()
{
    if( !Active() || popup_ || !panel_ || !window_ ) return;
    QList<TabRow> Rows;
    const auto Now = panel_->DescribeTab( panel_->CurrentTabIndex() ).id_;
    for( const auto& Id : order_ )
    {
        const int Index = panel_->FindTab( Id );
        if( Index < 0 ) { Cancel(); return; }
        Rows.append( { panel_, panel_->DescribeTab( Index ), Id == Now } );
    }
    auto* Frame = new SwitcherFrame( tr( "탭 전환 · %1" ).arg( PanelName( panel_ ) ), Rows, [this]( int Row ) { at_ = Row; commit(); }, window_ );
    popup_ = Frame;
    Frame->Choose( at_ );
    // 패널의 가운데, 목록이 시작하는 높이에 둔다.
    const auto* List = panel_->GetFocusView( panel_->CurrentTabIndex() );
    const int Top = List && List->isVisible() ? List->mapToGlobal( QPoint() ).y() + 8 : panel_->mapToGlobal( QPoint( 0, 40 ) ).y();
    Frame->ShowAt( { panel_->mapToGlobal( QPoint( panel_->width() / 2, 0 ) ).x() - ( ListWidth + 2 ) / 2, Top }, panel_ );
}

void TabSwitcher::commit()
{
    const QPointer<CmpPanel> Panel = panel_;
    const auto Id = order_.value( at_ );
    finish();
    if( const int Index = Panel ? Panel->FindTab( Id ) : -1; Index >= 0 && Index != Panel->CurrentTabIndex() )
    {
        Panel->ActivateTab( Index );
        Panel->SetFocusView( Index );
    }
}

void TabSwitcher::Cancel() { if( Active() ) finish(); }

void TabSwitcher::finish()
{
    qApp->removeEventFilter( this );
    watch_.stop();
    reveal_.stop();
    order_.clear();
    panel_.clear();
    if( popup_ ) { popup_->hide(); popup_->deleteLater(); popup_.clear(); }
}

bool TabSwitcher::eventFilter( QObject* Object, QEvent* Event )
{
    const auto Type = Event->type();
    if( Type == QEvent::KeyRelease && static_cast<QKeyEvent*>( Event )->key() == Qt::Key_Control && !static_cast<QKeyEvent*>( Event )->isAutoRepeat() )
    {
        commit();
        return false;
    }
    if( Type == QEvent::MouseButtonPress && Object->isWidgetType() && ( !popup_ || static_cast<QWidget*>( Object )->window() != popup_ ) ) { Cancel(); return false; }
    if( Type != QEvent::KeyPress && Type != QEvent::ShortcutOverride ) return false;
    auto* Key = static_cast<QKeyEvent*>( Event );
    // 창 하나에 온 키가 부모로 다시 오지 않게, 처음 받은 곳에서 끝낸다.
    Key->accept();
    if( Type == QEvent::ShortcutOverride ) return true;
    const auto Id = hc::ui::ShortcutCommand( *Key, TyStCommandMgr::GetInstance()->Retrieve() );
    if( Id == "hc.tab.next" ) move( 1 );
    else if( Id == "hc.tab.previous" ) move( -1 );
    else switch( Key->key() )
    {
    case Qt::Key_Tab: move( Key->modifiers().testFlag( Qt::ShiftModifier ) ? -1 : 1 ); break;
    case Qt::Key_Backtab: case Qt::Key_Up: case Qt::Key_Left: move( -1 ); break;
    case Qt::Key_Down: case Qt::Key_Right: move( 1 ); break;
    case Qt::Key_Escape: Cancel(); break;
    case Qt::Key_Return: case Qt::Key_Enter: commit(); break;
    default: break;
    }
    return true;
}
}
