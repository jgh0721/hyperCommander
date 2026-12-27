#include "stdafx.h"
#include "tabGroupDialogs.hpp"

/// 모듈

/// UIs
#include "tabPopups.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리
#include "commonLibs/cmnIncludeLibrary.hpp"

/// 외부 라이브러리
#include <fmstyle/Glyphs.h>
#include <fmstyle/TabMarks.h>
#include <fmstyle/ThemeManager.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/SegmentedControl.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QButtonGroup>
#include <QGridLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QLoggingCategory>
#include <QPainter>
#include <QRadioButton>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QTreeView>

DECLARE_CMNLIBSV2_NAMESPACE

Q_LOGGING_CATEGORY( lcTabGroups, "hc.ui.tabs.groups" )

namespace hc::ui
{
using fm::style::Token;
using fm::ui::Label;
using hc::workspace::TabLockKind;

namespace
{
constexpr int Row = 32, LabelWidth = 128, Gap = 16;
enum Role { InfoRole = Qt::UserRole + 1, NoteRole };

QFont Sized( QFont Font, int Pixels, QFont::Weight Weight = QFont::Normal )
{
    Font.setPixelSize( Pixels );
    Font.setWeight( Weight );
    return Font;
}
CmpPanel::TabInfo Describe( const hc::workspace::TabState& Tab, const QWidget* Widget )
{
    CmpPanel::TabInfo Info;
    Info.title_ = Tab.name_.isEmpty() ? CmpPanel::PlaceTitle( Tab ) : Tab.name_;
    Info.place_ = CmpPanel::PlaceText( Tab );
    Info.icon_ = CmpPanel::PlaceIcon( Tab, Widget );
    Info.color_ = Tab.color_;
    Info.lock_ = Tab.lock_.kind_;
    return Info;
}
void PaintLock( QPainter* Painter, const QRectF& Box, TabLockKind Lock, const fm::style::ThemeColors& Colors )
{
    if( Lock != TabLockKind::None )
        fm::style::paintTabLock( Painter, Box, Lock == TabLockKind::Open ? fm::style::TabLock::Open : fm::style::TabLock::Closed, Colors[Token::Fg2] );
}

// 저장할 탭: 체크 · 그림 · 이름 · 위치 · 자물쇠.
class EntryDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint( const QStyleOptionViewItem&, const QModelIndex& ) const override { return { 200, Row }; }
    // 마우스는 줄 어디를 눌러도 목록이 한 번 바꾼다. 여기서 또 바꾸면 체크 칸을 눌렀을 때 그대로가 된다.
    bool editorEvent( QEvent* Event, QAbstractItemModel* Model, const QStyleOptionViewItem& Option, const QModelIndex& Index ) override
    {
        return Event->type() == QEvent::KeyPress && QStyledItemDelegate::editorEvent( Event, Model, Option, Index );
    }
    void paint( QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index ) const override
    {
        const auto& Colors = fm::style::themeColorsFor( Option.widget );
        const auto  Info = Index.data( InfoRole ).value<CmpPanel::TabInfo>();
        const auto  Box = Option.rect;
        const int   Middle = Box.top() + Box.height() / 2;
        Painter->save();
        if( Option.state.testFlag( QStyle::State_Selected ) && Option.state.testFlag( QStyle::State_HasFocus ) ) Painter->fillRect( Box, Colors[Token::AccentSoft] );
        QStyleOptionButton Check;
        Check.initFrom( Option.widget );
        Check.state = QStyle::State_Enabled | ( Index.data( Qt::CheckStateRole ).toInt() == Qt::Checked ? QStyle::State_On : QStyle::State_Off );
        Check.rect = QRect( Box.left() + 16, Middle - 8, 16, 16 );
        Option.widget->style()->drawPrimitive( QStyle::PE_IndicatorCheckBox, &Check, Painter, Option.widget );
        Info.icon_.paint( Painter, QRect( Box.left() + 48, Middle - 8, 16, 16 ) );
        const auto NameFont = Sized( Option.font, 15 ), NoteFont = Sized( Option.font, 12 );
        Painter->setFont( NameFont );
        Painter->setPen( Colors[Token::Fg] );
        Painter->drawText( QRect( Box.left() + 72, Box.top(), 128, Box.height() ), Qt::AlignVCenter, QFontMetrics( NameFont ).elidedText( Info.title_, Qt::ElideRight, 128 ) );
        Painter->setFont( NoteFont );
        Painter->setPen( Colors[Token::Fg2] );
        const QRect Place( Box.left() + 208, Box.top(), Box.width() - 208 - 40, Box.height() );
        Painter->drawText( Place, Qt::AlignVCenter, QFontMetrics( NoteFont ).elidedText( Index.data( NoteRole ).toString(), Qt::ElideMiddle, Place.width() ) );
        PaintLock( Painter, QRectF( Box.right() - 30, Middle - 7, 14, 14 ), Info.lock_, Colors );
        Painter->restore();
    }
};

// 묶음 이름과 탭 수.
class GroupDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint( const QStyleOptionViewItem&, const QModelIndex& ) const override { return { 200, Row }; }
    void paint( QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index ) const override
    {
        const auto& Colors = fm::style::themeColorsFor( Option.widget );
        const auto  Box = Option.rect.adjusted( 16, 0, -16, 0 );
        const bool  Chosen = Option.state.testFlag( QStyle::State_Selected );
        Painter->save();
        if( Chosen ) Painter->fillRect( Option.rect, Colors[Token::AccentSoft] );
        const auto NoteFont = Sized( Option.font, 12 ), NameFont = Sized( Option.font, 15, Chosen ? QFont::DemiBold : QFont::Normal );
        const auto Note = Index.data( NoteRole ).toString();
        const int  NoteWidth = QFontMetrics( NoteFont ).horizontalAdvance( Note );
        Painter->setFont( NoteFont );
        Painter->setPen( Colors[Token::Fg2] );
        Painter->drawText( Box, Qt::AlignVCenter | Qt::AlignRight, Note );
        Painter->setFont( NameFont );
        Painter->setPen( Colors[Token::Fg] );
        Painter->drawText( Box, Qt::AlignVCenter, QFontMetrics( NameFont ).elidedText( Index.data().toString(), Qt::ElideRight, Box.width() - NoteWidth - 12 ) );
        Painter->restore();
    }
};

// 묶음 안의 탭 표. 첫 열은 패널, 둘째는 탭( 색 · 그림 · 이름 · 자물쇠 ), 셋째는 위치다.
class CellHeader final : public QHeaderView
{
public:
    explicit CellHeader( QWidget* Parent ) : QHeaderView( Qt::Horizontal, Parent ) {}

protected:
    // 머리글 글자를 셀 글자와 같은 자리( 16 )에서 시작한다.
    void initStyleOptionForIndex( QStyleOptionHeader* Option, int Section ) const override
    {
        QHeaderView::initStyleOptionForIndex( Option, Section );
        Option->text.clear();
    }
    void paintSection( QPainter* Painter, const QRect& Box, int Section ) const override
    {
        Painter->save();
        QHeaderView::paintSection( Painter, Box, Section );
        Painter->restore();
        Painter->setPen( fm::style::themeColorsFor( this )[Token::Fg] );
        Painter->drawText( Box.adjusted( 16, 0, -8, 0 ), Qt::AlignVCenter | Qt::AlignLeft, model()->headerData( Section, orientation() ).toString() );
    }
};

class TabCellDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint( const QStyleOptionViewItem&, const QModelIndex& ) const override { return { 80, Row }; }
    void paint( QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index ) const override
    {
        const auto& Colors = fm::style::themeColorsFor( Option.widget );
        const auto  Box = Option.rect.adjusted( 16, 0, -8, 0 );
        const int   Middle = Box.top() + Box.height() / 2;
        Painter->save();
        if( Option.state.testFlag( QStyle::State_Selected ) ) Painter->fillRect( Option.rect, Colors[Token::AccentSoft] );
        const auto NameFont = Sized( Option.font, 15 ), NoteFont = Sized( Option.font, 12 );
        if( Index.column() != 1 )
        {
            const auto& Font = Index.column() == 0 ? NameFont : NoteFont;
            Painter->setFont( Font );
            Painter->setPen( Colors[Index.column() == 0 ? Token::Fg : Token::Fg2] );
            Painter->drawText( Box, Qt::AlignVCenter, QFontMetrics( Font ).elidedText( Index.data().toString(), Qt::ElideMiddle, Box.width() ) );
            Painter->restore();
            return;
        }
        const auto Info = Index.data( InfoRole ).value<CmpPanel::TabInfo>();
        int Left = Box.left();
        if( Info.color_ > 0 )
        {
            fm::style::paintTabColor( Painter, QRectF( Left, Middle - 8, 4, 16 ), 2, fm::style::TabColor( Info.color_ ), Colors );
            Left += 12;
        }
        if( !Info.icon_.isNull() )
        {
            Info.icon_.paint( Painter, QRect( Left, Middle - 8, 16, 16 ) );
            Left += 24;
        }
        const QFontMetrics Metrics( NameFont );
        const auto Name = Metrics.elidedText( Info.title_, Qt::ElideRight, Box.right() - Left - ( Info.lock_ == TabLockKind::None ? 0 : 24 ) );
        Painter->setFont( NameFont );
        Painter->setPen( Colors[Token::Fg] );
        Painter->drawText( QRect( Left, Box.top(), Box.right() - Left, Box.height() ), Qt::AlignVCenter, Name );
        PaintLock( Painter, QRectF( Left + Metrics.horizontalAdvance( Name ) + 8, Middle - 7, 14, 14 ), Info.lock_, Colors );
        Painter->restore();
    }
};

QGridLayout* MakeForm( QVBoxLayout* Into )
{
    auto* Form = new QGridLayout;
    Form->setContentsMargins( 0, 0, 0, 0 );
    Form->setHorizontalSpacing( Gap );
    Form->setVerticalSpacing( Gap );
    Form->setColumnMinimumWidth( 0, LabelWidth );
    Form->setColumnStretch( 1, 1 );
    Into->addLayout( Form );
    return Form;
}

QLineEdit* AddName( QGridLayout* Form, const char* Name )
{
    auto* Edit = new QLineEdit;
    Edit->setObjectName( Name );
    Edit->setMinimumHeight( Row );
    Edit->setMaxLength( hc::tabs::MaxGroupName );
    auto* Caption = new QLabel( QCoreApplication::translate( "hc::ui::TabGroupsDialog", "이름(&N)" ) );
    Caption->setBuddy( Edit );
    Edit->setAccessibleName( QCoreApplication::translate( "hc::ui::TabGroupsDialog", "이름" ) );
    Form->addWidget( Caption, Form->rowCount() - 1, 0 );
    Form->addWidget( Edit, Form->rowCount() - 1, 1 );
    return Edit;
}

std::pair<QRadioButton*, QRadioButton*> AddOpening( QGridLayout* Form, int Line )
{
    auto* Box = new QWidget;
    auto* Rows = new QVBoxLayout( Box );
    Rows->setContentsMargins( 0, 0, 0, 0 );
    Rows->setSpacing( 0 );
    auto* Add = new QRadioButton( QCoreApplication::translate( "hc::ui::TabGroupsDialog", "지금 탭 뒤에 더하기(&E)" ) );
    auto* Replace = new QRadioButton( QCoreApplication::translate( "hc::ui::TabGroupsDialog", "지금 탭을 닫고 열기 (잠긴 탭은 남김)(&R)" ) );
    Add->setObjectName( "hc.tabGroup.add" );
    Replace->setObjectName( "hc.tabGroup.replace" );
    for( auto* Radio : { Add, Replace } ) { Radio->setMinimumHeight( 24 ); Rows->addWidget( Radio ); }
    Add->setChecked( true );
    auto* Caption = new QLabel( QCoreApplication::translate( "hc::ui::TabGroupsDialog", "열 때" ) );
    Caption->setMinimumHeight( 24 );
    Form->addWidget( Caption, Line, 0, Qt::AlignTop );
    Form->addWidget( Box, Line, 1 );
    return { Add, Replace };
}
}

// ---------------------------------------------------------------- 저장

TabGroupSaveDialog::TabGroupSaveDialog( const QList<GroupEntry>& Entries, const QStringList& Names, bool, QWidget* Parent )
    : DialogShell( tr( "탭 묶음으로 저장" ), Parent ), entries_( Entries ), names_( Names )
{
    setObjectName( "hc.tabGroup.save" );
    EnableCompactLayout( 600 );
    SetIconKey( "layoutsave" );
    SetSummary( tr( "지금 열린 탭을 이름을 붙여 저장합니다." ) );
    auto* Form = MakeForm( BodyLayout() );
    name_ = AddName( Form, "hc.tabGroup.name" );
    scope_ = new fm::ui::SegmentedControl( { tr( "왼쪽 패널" ), tr( "오른쪽 패널" ), tr( "양쪽 패널" ) } );
    scope_->setObjectName( "hc.tabGroup.scope" );
    scope_->setSingleTabStop( true );
    scope_->setCurrentIndex( 2 );
    Form->addWidget( new QLabel( tr( "저장할 탭" ) ), 1, 0 );
    Form->addWidget( scope_, 1, 1, Qt::AlignLeft );

    list_ = new QListWidget;
    list_->setObjectName( "hc.tabGroup.tabs" );
    list_->setAccessibleName( tr( "저장할 탭" ) );
    list_->setItemDelegate( new EntryDelegate( list_ ) );
    list_->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
    list_->setVerticalScrollMode( QAbstractItemView::ScrollPerPixel );
    for( const auto& Entry : entries_ )
    {
        auto* Item = new QListWidgetItem( Entry.info_.title_, list_ );
        const auto Note = ( Entry.left_ ? tr( "왼쪽 · %1" ) : tr( "오른쪽 · %1" ) ).arg( TabCrumbs( Entry.info_.place_ ) );
        Item->setData( InfoRole, QVariant::fromValue( Entry.info_ ) );
        Item->setData( NoteRole, Note );
        Item->setData( Qt::AccessibleTextRole, Entry.info_.title_ + QStringLiteral( ", " ) + Note );
        Item->setFlags( Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable );
        Item->setCheckState( Entry.checked_ ? Qt::Checked : Qt::Unchecked );
    }
    list_->setFixedHeight( int( qBound( qsizetype( 3 ), entries_.size(), qsizetype( 8 ) ) ) * Row + 2 * list_->frameWidth() );
    BodyLayout()->addWidget( list_ );
    const auto Opening = AddOpening( MakeForm( BodyLayout() ), 0 );
    replace_ = Opening.second;
    auto* Hint = new Label( tr( "이름, 색, 잠금, 보기 방식과 정렬을 함께 저장합니다. 비밀번호는 저장하지 않습니다." ), Label::Help );
    Hint->setWordWrap( true );
    BodyLayout()->addWidget( Hint );
    AcceptButton()->setText( tr( "저장(&S)" ) );
    connect( scope_, &fm::ui::SegmentedControl::currentIndexChanged, this, &TabGroupSaveDialog::filter );
    // 줄 어디를 눌러도 체크가 바뀐다.
    connect( list_, &QListWidget::itemClicked, this, []( QListWidgetItem* Item ) { Item->setCheckState( Item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked ); } );
    connect( list_, &QListWidget::itemChanged, this, &TabGroupSaveDialog::validate );
    connect( name_, &QLineEdit::textChanged, this, &TabGroupSaveDialog::validate );
    SetInitialInput( name_ );
    validate();
    FitToContents();
}

void TabGroupSaveDialog::filter()
{
    for( int At = 0; At < entries_.size(); ++At )
        list_->setRowHidden( At, scope_->currentIndex() != 2 && entries_[At].left_ != ( scope_->currentIndex() == 0 ) );
    validate();
}

void TabGroupSaveDialog::validate()
{
    const auto Name = name_->text().trimmed();
    SetAcceptEnabled( !Name.isEmpty() && Result().Count() > 0 );
    SetMessage( names_.contains( Name, Qt::CaseInsensitive ) ? tr( "같은 이름의 묶음을 이 탭들로 바꿉니다." ) : QString{} );
}

hc::tabs::Group TabGroupSaveDialog::Result() const
{
    hc::tabs::Group Group{ name_->text().simplified(), {}, {}, replace_->isChecked() };
    for( int At = 0; At < entries_.size(); ++At )
        if( !list_->isRowHidden( At ) && list_->item( At )->checkState() == Qt::Checked ) ( entries_[At].left_ ? Group.left_ : Group.right_ ).append( entries_[At].tab_ );
    return Group;
}

// ---------------------------------------------------------------- 관리

TabGroupsDialog::TabGroupsDialog( const QList<hc::tabs::Group>& Groups, TyCurrent Current, QWidget* Parent )
    : DialogShell( tr( "탭 묶음 관리" ), Parent ), groups_( Groups ), current_( std::move( Current ) )
{
    setObjectName( "hc.tabGroup.manage" );
    EnableCompactLayout( 840 );
    SetIconKey( "layoutsave" );
    SetSummary( tr( "저장한 묶음을 열고, 고치고, 순서를 바꿉니다." ) );
    auto* Columns = new QHBoxLayout;
    Columns->setSpacing( Gap );
    BodyLayout()->addLayout( Columns );

    const auto MakeButton = [this]( const QString& Text, const char* Name, auto Run ) {
        auto* Button = new fm::ui::Button( Text );
        Button->setObjectName( Name );
        Button->setAutoDefault( false );
        Button->setMinimumHeight( Row );
        connect( Button, &QPushButton::clicked, this, Run );
        return Button;
    };
    auto* Left = new QVBoxLayout;
    Left->setSpacing( 8 );
    list_ = new QListWidget;
    list_->setObjectName( "hc.tabGroup.list" );
    list_->setAccessibleName( tr( "탭 묶음" ) );
    list_->setItemDelegate( new GroupDelegate( list_ ) );
    list_->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
    list_->setFixedWidth( 256 );
    list_->setMinimumHeight( 282 );
    list_->installEventFilter( this );
    Left->addWidget( list_, 1 );
    auto* Moves = new QHBoxLayout;
    Moves->setSpacing( 8 );
    up_ = MakeButton( tr( "위로" ), "hc.tabGroup.up", [this] { move( -1 ); } );
    down_ = MakeButton( tr( "아래로" ), "hc.tabGroup.down", [this] { move( 1 ); } );
    delete_ = MakeButton( tr( "삭제" ), "hc.tabGroup.delete", [this] { removeGroup(); } );
    // 목록 폭( 256 ) 안에 들어가게 기본 최소 폭( 88 ) 대신 글자에 맞춘다.
    for( auto* Button : { up_, down_, delete_ } ) Button->setFixedWidth( Button->fontMetrics().horizontalAdvance( Button->text() ) + 34 );
    Moves->addWidget( up_ );
    Moves->addWidget( down_ );
    Moves->addStretch( 1 );
    Moves->addWidget( delete_ );
    Left->addLayout( Moves );
    Columns->addLayout( Left );

    auto* Right = new QVBoxLayout;
    Right->setSpacing( Gap );
    Columns->addLayout( Right, 1 );
    auto* Form = MakeForm( Right );
    Form->setColumnMinimumWidth( 0, 80 );
    name_ = AddName( Form, "hc.tabGroup.name" );
    model_ = new QStandardItemModel( this );
    tabs_ = new QTreeView;
    tabs_->setObjectName( "hc.tabGroup.tabs" );
    tabs_->setAccessibleName( tr( "묶음의 탭" ) );
    tabs_->setModel( model_ );
    tabs_->setItemDelegate( new TabCellDelegate( tabs_ ) );
    tabs_->setRootIsDecorated( false );
    tabs_->setUniformRowHeights( true );
    tabs_->setAllColumnsShowFocus( true );
    tabs_->setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
    tabs_->setHeader( new CellHeader( tabs_ ) );
    tabs_->header()->setFixedHeight( Row );
    tabs_->header()->setSectionsMovable( false );
    tabs_->installEventFilter( this );
    tabs_->setFixedHeight( Row * 5 + 2 * tabs_->frameWidth() );
    Right->addWidget( tabs_ );
    auto* Edits = new QHBoxLayout;
    Edits->setSpacing( 8 );
    auto* Replace = MakeButton( tr( "지금 탭으로 바꾸기" ), "hc.tabGroup.current", [this] {
        const int Row = current();
        if( Row < 0 ) return;
        groups_[Row] = current_( groups_[Row] );
        showRow( Row );
        showGroup();
    } );
    takeOut_ = MakeButton( tr( "이 탭 빼기" ), "hc.tabGroup.takeOut", [this] { removeTab(); } );
    Edits->addWidget( Replace );
    Edits->addWidget( takeOut_ );
    Edits->addStretch( 1 );
    Right->addLayout( Edits );
    auto* Last = MakeForm( Right );
    Last->setColumnMinimumWidth( 0, 80 );
    std::tie( add_, replace_ ) = AddOpening( Last, 0 );
    Right->addStretch( 1 );
    fields_ = { name_, tabs_, Replace, takeOut_, add_, replace_ };

    open_ = MakeButton( tr( "열기" ), "hc.tabGroup.open", [this] {
        if( current() < 0 || !AcceptButton()->isEnabled() ) return;
        opened_ = groups_[current()];
        accept();
    } );
    open_->setIcon( fm::style::glyphIcon( fm::style::Glyph::NewFolder, fm::style::themeColorsFor( this )[Token::Fg], 16 ) );
    FooterLayout()->insertWidget( 0, open_ );

    connect( list_, &QListWidget::currentRowChanged, this, &TabGroupsDialog::showGroup );
    connect( name_, &QLineEdit::textEdited, this, [this]( const QString& Text ) {
        if( const int Row = current(); Row >= 0 ) { groups_[Row].name_ = Text.simplified(); showRow( Row ); validate(); }
    } );
    connect( replace_, &QRadioButton::toggled, this, [this]( bool On ) { if( const int Row = current(); Row >= 0 && !filling_ ) groups_[Row].replace_ = On; } );
    connect( tabs_->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this] { validate(); } );
    fillList( 0 );
    list_->setFocus( Qt::OtherFocusReason );
    FitToContents();
}

int TabGroupsDialog::current() const { const int Row = list_->currentRow(); return Row < groups_.size() ? Row : -1; }

void TabGroupsDialog::showRow( int Row )
{
    const auto& Group = groups_[Row];
    const auto Left = tr( "왼쪽 %1" ).arg( Group.left_.size() ), Right = tr( "오른쪽 %1" ).arg( Group.right_.size() );
    auto* Item = list_->item( Row );
    Item->setText( Group.name_ );
    Item->setData( NoteRole, Group.right_.isEmpty() ? Left : Group.left_.isEmpty() ? Right : Left + QStringLiteral( " · " ) + Right );
    Item->setData( Qt::AccessibleTextRole, Group.name_ + QStringLiteral( ", " ) + Item->data( NoteRole ).toString() );
}

void TabGroupsDialog::fillList( int Choose )
{
    {
        QSignalBlocker Blocker( list_ );
        list_->clear();
        for( int Row = 0; Row < groups_.size(); ++Row ) { list_->addItem( QString{} ); showRow( Row ); }
        list_->setCurrentRow( qBound( -1, Choose, int( groups_.size() ) - 1 ) );
    }
    showGroup();
}

void TabGroupsDialog::showGroup()
{
    const QScopedValueRollback Filling( filling_, true );
    const int Row = current();
    const auto Group = Row >= 0 ? groups_[Row] : hc::tabs::Group{};
    name_->setText( Group.name_ );
    ( Group.replace_ ? replace_ : add_ )->setChecked( true );
    model_->clear();
    model_->setHorizontalHeaderLabels( { tr( "패널" ), tr( "탭" ), tr( "위치" ) } );
    for( const bool Left : { true, false } )
        for( const auto& Tab : Left ? Group.left_ : Group.right_ )
        {
            const auto Info = Describe( Tab, this );
            auto* Name = new QStandardItem( Info.title_ );
            Name->setData( QVariant::fromValue( Info ), InfoRole );
            QList<QStandardItem*> Cells{ new QStandardItem( Left ? tr( "왼쪽" ) : tr( "오른쪽" ) ), Name, new QStandardItem( TabCrumbs( Info.place_ ) ) };
            for( auto* Cell : Cells ) Cell->setEditable( false );
            Cells[2]->setToolTip( Info.place_ );
            model_->appendRow( Cells );
        }
    tabs_->header()->setStretchLastSection( true );
    tabs_->setColumnWidth( 0, 80 );
    tabs_->setColumnWidth( 1, 176 );
    validate();
}

void TabGroupsDialog::validate()
{
    const int Row = current();
    for( auto* Field : fields_ ) Field->setEnabled( Row >= 0 );
    up_->setEnabled( Row > 0 );
    down_->setEnabled( Row >= 0 && Row + 1 < groups_.size() );
    delete_->setEnabled( Row >= 0 );
    takeOut_->setEnabled( Row >= 0 && tabs_->currentIndex().isValid() && groups_[Row].Count() > 1 );
    QString Problem;
    QSet<QString> Names;
    for( const auto& Group : groups_ )
    {
        if( Group.name_.isEmpty() ) Problem = tr( "이름이 없는 묶음이 있습니다." );
        else if( Names.contains( Group.name_.toCaseFolded() ) ) Problem = tr( "‘%1’ 이름의 묶음이 둘 있습니다." ).arg( Group.name_ );
        Names.insert( Group.name_.toCaseFolded() );
    }
    SetMessage( !Problem.isEmpty() ? Problem : groups_.isEmpty() ? tr( "저장한 묶음이 없습니다." ) : QString{}, !Problem.isEmpty() );
    SetAcceptEnabled( Problem.isEmpty() );
    open_->setEnabled( Row >= 0 && Problem.isEmpty() );
}

void TabGroupsDialog::move( int Delta )
{
    const int Row = current(), To = Row + Delta;
    if( Row < 0 || To < 0 || To >= groups_.size() ) return;
    groups_.swapItemsAt( Row, To );
    fillList( To );
}

void TabGroupsDialog::removeGroup()
{
    // 확인을 누르기 전에는 저장하지 않으므로 취소로 되돌릴 수 있다.
    if( const int Row = current(); Row >= 0 ) { groups_.removeAt( Row ); fillList( qMin( Row, int( groups_.size() ) - 1 ) ); }
}

void TabGroupsDialog::removeTab()
{
    const int Row = current(), Tab = tabs_->currentIndex().row();
    if( Row < 0 || Tab < 0 || groups_[Row].Count() <= 1 ) return;
    auto& Group = groups_[Row];
    if( Tab < Group.left_.size() ) Group.left_.removeAt( Tab ); else Group.right_.removeAt( Tab - Group.left_.size() );
    showRow( Row );
    showGroup();
    tabs_->setCurrentIndex( model_->index( qMin( Tab, model_->rowCount() - 1 ), 0 ) );
}

bool TabGroupsDialog::eventFilter( QObject* Object, QEvent* Event )
{
    if( Event->type() == QEvent::KeyPress && ( Object == list_ || Object == tabs_ ) )
    {
        const auto* Key = static_cast<QKeyEvent*>( Event );
        const bool Alt = ( Key->modifiers() & ~Qt::KeypadModifier ) == Qt::AltModifier;
        if( Object == list_ && Alt && ( Key->key() == Qt::Key_Up || Key->key() == Qt::Key_Down ) ) { move( Key->key() == Qt::Key_Up ? -1 : 1 ); return true; }
        if( Key->key() == Qt::Key_Delete && Key->modifiers() == Qt::NoModifier ) { if( Object == list_ ) removeGroup(); else removeTab(); return true; }
    }
    return DialogShell::eventFilter( Object, Event );
}
}
