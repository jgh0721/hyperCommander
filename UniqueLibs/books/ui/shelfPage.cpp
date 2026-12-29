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
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QKeyEvent>
#include <QListWidget>
#include <QScrollBar>
#include <QMimeData>
#include <QStackedLayout>
#include <QStyledItemDelegate>
#include <QProgressBar>
#include <QPainterPath>
#include <QCollator>
#include <QDrag>
#include <QDir>

namespace hc::books::ui
{

    namespace
    {
        enum Roles
        {
            Code = Qt::UserRole + 1,
            Icon,
            Count,
            Head,
            Sub
        };
        class DropHint final : public QWidget
        {
          public:
            explicit DropHint( QWidget* Parent ) : QWidget( Parent )
            {
                setAttribute( Qt::WA_TransparentForMouseEvents );
                hide();
            }
            void Show( const Work& W, const QString& Target, QPoint At )
            {
                const int Index = current( W );
                if ( Index < 0 )
                    return;
                message_ = QObject::tr( "‘%1’에 넣기 · %2권" ).arg( Target ).arg( W.volumes_.size() );
                setAccessibleName( message_ );
                resize( 104 + QFontMetrics( face( 12 ) ).horizontalAdvance( message_ ), 112 );
                move( At - QPoint( 66, 14 ) );

                show();
                raise();
                update();
            }

          protected:
            void paintEvent( QPaintEvent* ) override
            {
                QPainter P( this );
                P.setRenderHints( QPainter::Antialiasing | QPainter::SmoothPixmapTransform );

                P.setPen( Qt::NoPen );
                P.setBrush( color( T::Fg ) );
                QRect Label( 86, 34, width() - 86, 24 );
                P.drawRoundedRect( Label, 4, 4 );
                line( P, Label, message_, T::Surface, 12, false, Qt::AlignCenter );
            }

          private:
            QString message_;
        };
        class TreeBar final : public QScrollBar
        {
          public:
            using QScrollBar::QScrollBar;
            QSize sizeHint() const override
            {
                // QAbstractScrollArea는 고정 폭을 설정해도 sizeHint 폭으로 자리를 잡는다.
                return { 8, QScrollBar::sizeHint().height() };
            }
        };
        class Tree final : public QListWidget
        {
          public:
            Tree()
            {
                setFrameShape( QFrame::NoFrame );
                setViewportMargins( 0, 4, 0, 8 );
                background( this, T::Alt );
                viewport()->setBackgroundRole( QPalette::Window );
                background( viewport(), T::Alt );
                setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
                setVerticalScrollMode( ScrollPerPixel );
                setVerticalScrollBar( new TreeBar( Qt::Vertical, this ) );
                setAcceptDrops( true );
                setDragDropMode( DropOnly );
                setMouseTracking( true );
                setAccessibleName( QObject::tr( "분류" ) );
                setObjectName( "bookTree" );
                setFixedWidth( 247 );
                setSpacing( 0 );
                setContextMenuPolicy( Qt::CustomContextMenu );
            }
            QString active_, drop_;
            DropHint* hint_ = nullptr;
            QPoint cursor_;
            std::function<bool( QString, QString, bool )> accept_;

          protected:
            void dragEnterEvent( QDragEnterEvent* E ) override
            {
                if ( E->mimeData()->hasFormat( WorkMime ) )
                    E->acceptProposedAction();
            }
            void dragMoveEvent( QDragMoveEvent* E ) override
            {
                auto* At = itemAt( E->position().toPoint() );
                cursor_ = viewport()->mapTo( hint_->parentWidget(), E->position().toPoint() );
                auto Target = At ? At->data( Code ).toString() : QString();
                if ( accept_( Target, QString::fromUtf8( E->mimeData()->data( WorkMime ) ), false ) )
                {
                    drop_ = Target;
                    E->acceptProposedAction();
                }
                else
                {
                    hint_->hide();
                    drop_.clear();
                    E->ignore();
                }
                viewport()->update();
            }
            void dragLeaveEvent( QDragLeaveEvent* ) override
            {
                hint_->hide();
                drop_.clear();
                viewport()->update();
            }
            void dropEvent( QDropEvent* E ) override
            {
                hint_->hide();
                auto* At = itemAt( E->position().toPoint() );
                if ( At && accept_( At->data( Code ).toString(), QString::fromUtf8( E->mimeData()->data( WorkMime ) ), true ) )
                    E->acceptProposedAction();
                drop_.clear();
                viewport()->update();
            }
        };
        class TreeDelegate : public QStyledItemDelegate
        {
          public:
            explicit TreeDelegate( Tree* View ) : QStyledItemDelegate( View ), view_( View ) {}
            void paint( QPainter* P, const QStyleOptionViewItem& O, const QModelIndex& I ) const override
            {
                auto R = O.rect;
                P->save();
                P->translate( R.topLeft() );
                R.moveTo( 0, 0 );
                // 스크롤 막대는 오른쪽 여백 안에 두고 수와 추가 아이콘의 위치는 유지한다.
                const int Width = view_->width();
                auto Key = I.data( Code ).toString();
                auto Text = I.data().toString();
                auto Picture = I.data( Icon ).toString();
                bool On = Key == view_->active_ && !Key.isEmpty();
                bool Drop = !Key.isEmpty() && Key == view_->drop_;
                bool Header = I.data( Head ).toBool();
                int X = I.data( Sub ).toBool() ? 40 : 16;
                P->fillRect( R, color( On || Drop                                    ? T::AccentSoft
                                       : O.state.testFlag( QStyle::State_MouseOver ) ? T::Tint
                                                                                     : T::Alt ) );
                if ( Header )
                {
                    line( *P, { 16, 8, 180, 24 }, Text, T::Fg3, 12 );
                    if ( !Picture.isEmpty() )
                        P->drawPixmap( Width - 27, 12, symbol( "plus" ) );
                }
                else
                {
                    if ( On )
                        P->fillRect( 0, 0, 3, 28, color( T::Accent ) );
                    P->drawPixmap( X, 6, symbol( Picture ) );
                    line( *P, { X + 24, 0, Width - X - 84, 28 }, Text, T::Fg, 15, On );
                    line( *P, { Width - 60, 0, 44, 28 }, I.data( Count ).toString(), On ? T::Fg2 : T::Fg3, 12, On, Qt::AlignRight );
                }
                if ( Drop || ( O.state.testFlag( QStyle::State_HasFocus ) && view_->testAttribute( Qt::WA_KeyboardFocusChange ) ) )
                {
                    P->setBrush( Qt::NoBrush );
                    P->setPen( QPen( color( T::Focus ), 2 ) );
                    P->drawRect( R.adjusted( 1, 1, -1, -1 ) );
                }
                P->restore();
            }

          private:
            Tree* view_;
        };
        class Chip final : public QAbstractButton
        {
          public:
            QString icon_ = "down";
            bool on_ = false;
            int segment_ = -1;
            explicit Chip( const QString& Name, Handler Press )
            {
                setText( Name );
                setFont( face( 12 ) );
                setFixedHeight( 24 );
                setFocusPolicy( Qt::StrongFocus );
                connect( this, &Chip::clicked, this, std::move( Press ) );
            }
            QSize sizeHint() const override
            {
                return { segment_ >= 0 ? 49 : qMin( 188, QFontMetrics( face( 12, on_ ) ).horizontalAdvance( text() ) + 32 ), 24 };
            }
            void paintEvent( QPaintEvent* ) override
            {
                QPainter P( this );
                P.setRenderHint( QPainter::Antialiasing );
                bool Seg = segment_ >= 0;
                QRectF Box = QRectF( rect() ).adjusted( .5, .5, -.5, -.5 );
                if ( Seg )
                {
                    if ( segment_ != 0 )
                        Box.setLeft( -6 );
                    if ( segment_ != 2 )
                        Box.setRight( width() + 6 );
                }
                QLinearGradient Shade( 0, 0, 0, height() );
                Shade.setColorAt( 0, color( T::Surface ) );
                Shade.setColorAt( 1, color( T::Head ) );
                if ( Seg && !on_ && !underMouse() )
                    P.setBrush( Shade );
                else
                    P.setBrush( color( on_ ? T::AccentSoft : underMouse() ? T::Tint : T::Surface ) );
                P.setPen( color( on_ && !Seg ? T::Accent : T::BtnLine ) );
                P.drawRoundedRect( Box, Seg ? 6 : 12, Seg ? 6 : 12 );
                if ( Seg && segment_ != 2 )
                    P.fillRect( width() - 1, 1, 1, 22, color( T::BtnLine ) );
                line( P, Seg ? rect() : rect().adjusted( 9, 0, -22, 0 ), text(),
                      on_   ? T::AccentFg
                      : Seg ? T::Fg2
                            : T::Fg,
                      12, on_, Seg ? Qt::AlignCenter : Qt::AlignLeft );
                if ( !Seg )
                    P.drawPixmap( width() - 19, 5, symbol( icon_, on_ ? T::AccentFg : T::Fg, 14 ) );
                if ( hasFocus() )
                {
                    P.setPen( QPen( color( T::Focus ), 2 ) );
                    P.setBrush( Qt::NoBrush );
                    P.drawRoundedRect( rect().adjusted( 1, 1, -1, -1 ), Seg ? 5 : 11, Seg ? 5 : 11 );
                }
            }
        };
        class ToggleButton final : public Button
        {
          public:
            explicit ToggleButton( QString Text ) : Button( Text )
            {
                setCheckable( true );
                setCompact( true );
                setFont( face( 12 ) );
                setFixedSize( 94, 24 );
                setAutoDefault( false );
            }

          protected:
            void paintEvent( QPaintEvent* E ) override
            {
                if ( !isChecked() )
                {
                    Button::paintEvent( E );
                    return;
                }
                QPainter P( this );
                P.setRenderHint( QPainter::Antialiasing );
                P.setBrush( color( T::AccentSoft ) );
                P.setPen( QPen( color( hasFocus() ? T::Focus : T::Accent ), hasFocus() ? 2 : 1 ) );
                P.drawRoundedRect( QRectF( rect() ).adjusted( .5, .5, -.5, -.5 ), 6, 6 );
                line( P, rect(), text(), T::Fg, 12, false, Qt::AlignCenter );
            }
        };
        class LayoutButton final : public QAbstractButton
        {
          public:
            LayoutButton( Layout L ) : layout_( L )
            {
                setAccessibleName( L == Layout::ShelfWide ? QObject::tr( "책장 넓게" )
                                   : L == Layout::Both    ? QObject::tr( "책장과 뷰어" )
                                                          : QObject::tr( "뷰어 넓게" ) );
                setToolTip( accessibleName() );
                setFocusPolicy( Qt::StrongFocus );
                setFixedSize( 29, 24 );
                setCheckable( true );
            }

          protected:
            void paintEvent( QPaintEvent* ) override
            {
                QPainter P( this );
                P.setRenderHint( QPainter::Antialiasing );
                bool First = layout_ == Layout::ShelfWide, Last = layout_ == Layout::ReadWide;
                QLinearGradient Shade( 0, 0, 0, 24 );
                Shade.setColorAt( 0, color( T::Surface ) );
                Shade.setColorAt( 1, color( T::Head ) );
                P.setBrush( isChecked()    ? QBrush( color( T::AccentSoft ) )
                            : underMouse() ? QBrush( color( T::Tint ) )
                                           : QBrush( Shade ) );
                P.setPen( color( T::BtnLine ) );
                P.drawRoundedRect( QRectF( rect() ).adjusted( First ? .5 : -6, .5, Last ? -.5 : 6, -.5 ), 6, 6 );
                if ( !Last )
                    P.fillRect( 28, 1, 1, 22, color( T::BtnLine ) );
                P.drawPixmap( 6, 4, symbol( First ? "lay3" : Last ? "lay1" : "lay2", isChecked() ? T::AccentFg : T::Fg2 ) );
                if ( hasFocus() )
                {
                    P.setBrush( Qt::NoBrush );
                    P.setPen( QPen( color( T::Focus ), 2 ) );
                    P.drawRect( rect().adjusted( 1, 1, -2, -2 ) );
                }
            }

          private:
            Layout layout_;
        };
        class ScanBanner final : public QWidget
        {
          public:
            bool offline_ = false;
            void paintEvent( QPaintEvent* ) override
            {
                QPainter P( this );
                P.fillRect( rect(), color( offline_ ? T::Surface : T::AccentSoft ) );
                if ( offline_ )
                    P.fillRect( rect(), alpha( QColor::fromRgb(
                                                   fm::style::isDarkVariant( fm::style::ThemeManager::instance().effectiveVariant() )
                                                       ? 0xf2ba52
                                                       : 0xe5a11a ),
                                               41 ) );
                P.fillRect( 0, height() - 1, width(), 1, color( T::Line ) );
            }
        };
        class ScanMeter final : public QWidget
        {
          public:
            double fraction_ = 0.;
            void paintEvent( QPaintEvent* ) override
            {
                QPainter P( this );
                progress( P, rect(), fraction_ );
            }
        };
        class ShelfWidget final : public ShelfPage
        {
          public:
            explicit ShelfWidget( QWidget* Parent ) : ShelfPage( Parent ), cache_( this )
            {
                setAccessibleName( QObject::tr( "책장" ) );
                background( this, T::Surface );
                stack_ = new QStackedLayout( this );
                stack_->setSizeConstraint( QLayout::SetNoConstraint );
                auto* Main = new QWidget;
                stack_->addWidget( Main );
                auto* Root = column( 0, Main );
                auto* Tools = new QWidget;
                Tools->setFixedHeight( 40 );
                Root->addWidget( Tools );
                tools_ = row( 8, Tools );
                tools_->setContentsMargins( 8, 0, 8, 0 );
                auto* Border = new QWidget;
                Border->setFixedHeight( 1 );
                background( Border, T::Line );
                Root->addWidget( Border );
                auto* Body = row( 0 );
                Root->addLayout( Body, 1 );
                tree_ = new Tree;
                tree_->hint_ = new DropHint( this );
                tree_->setItemDelegate( new TreeDelegate( tree_ ) );
                tree_->accept_ = [this]( QString Target, QString Id, bool Drop ) {
                    if ( !Target.startsWith( "shelf:" ) || Id.isEmpty() )
                        return false;
                    auto* W = find( Id );
                    if ( !W )
                        return false;
                    for ( auto& S : std::as_const( books_.shelves_ ) )
                        if ( !S.smart_ && S.id_ == Target.mid( 6 ) )
                        {
                            if ( Drop )
                                membership( this, S, Id, true );
                            else
                                tree_->hint_->Show( *W, S.name_, tree_->cursor_ );
                            return true;
                        }
                    return false;
                };
                connect( tree_, &Tree::itemClicked, this,
                         [this]( QListWidgetItem* Item ) { pickCategory( Item->data( Code ).toString() ); } );
                connect( tree_, &Tree::customContextMenuRequested, this, [this]( QPoint At ) {
                    auto* Item = At.x() < 0 ? tree_->currentItem() : tree_->itemAt( At );
                    if ( !Item )
                        return;
                    auto Key = Item->data( Code ).toString();
                    for ( auto S : std::as_const( books_.shelves_ ) )
                        if ( Key == ( S.smart_ ? "smart:" : "shelf:" ) + S.id_ )
                        {
                            auto* M = popup( this );
                            M->addAction( QObject::tr( "이름 바꾸기…" ), this, [this, S] { shelfName( this, S ); } );
                            M->addAction( QObject::tr( "지우기…" ), this, [this, S, Key] {
                                removeShelf( this, S, [this, Key] {
                                    if ( state_.query_.category_ == Key )
                                        pickCategory( "all" );
                                } );
                            } );
                            M->popup( tree_->viewport()->mapToGlobal( tree_->visualItemRect( Item ).center() ) );
                            break;
                        }
                } );
                tree_->installEventFilter( this );
                Body->addWidget( tree_ );
                divider_ = new QWidget;
                divider_->setFixedWidth( 1 );
                background( divider_, T::Line );
                Body->addWidget( divider_ );
                auto* Middle = column( 0 );
                Body->addLayout( Middle, 1 );
                filterBox_ = new QWidget;
                Middle->addWidget( filterBox_ );
                auto* FilterRow = row( 0, filterBox_ );
                FilterRow->setContentsMargins( 16, 8, 16, 7 );
                filters_ = new Flow( 8, 6 );
                filters_->setContentsMargins( 0, 0, 0, 0 );
                FilterRow->addLayout( filters_, 1 );
                filterActions_ = row();
                FilterRow->addLayout( filterActions_ );
                FilterRow->setAlignment( filterActions_, Qt::AlignTop );
                filterBox_->setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Minimum );
                filterLine_ = new QWidget;
                filterLine_->setFixedHeight( 1 );
                background( filterLine_, T::Grid );
                Middle->addWidget( filterLine_ );
                banner_ = new ScanBanner;
                banner_->hide();
                Middle->addWidget( banner_ );
                bannerRow_ = row( 12, banner_ );
                bannerRow_->setContentsMargins( 16, 4, 16, 4 );
                banner_->setMinimumHeight( 40 );
                scanIcon_ = label( "" );
                bannerRow_->addWidget( scanIcon_ );
                scanText_ = label( "" );
                bannerRow_->addWidget( scanText_ );
                scanBar_ = new ScanMeter;
                scanBar_->setFixedHeight( 4 );
                bannerRow_->addWidget( scanBar_, 1 );
                scanCount_ = label( "", 12, T::Fg2 );
                scanCount_->setMaximumWidth( 245 );
                bannerRow_->addWidget( scanCount_ );
                stop_ = small( QObject::tr( "멈추기" ), [this] { emit actionRequested( Action::CancelScan, {} ); } );
                bannerRow_->addWidget( stop_ );
                retry_ = small( QObject::tr( "다시 연결" ), [this] { emit retryRequested( scanFolder_ ); } );
                bannerRow_->addWidget( retry_ );
                options_ =
                    small( QObject::tr( "폴더 설정" ), [this] { emit actionRequested( Action::Settings, {} ); }, Button::Subtle );
                bannerRow_->addWidget( options_ );
                themed( banner_, [this] {
                    scanIcon_->setPixmap( symbol( banner_->offline_ ? "off" : "rot", banner_->offline_ ? T::Warn : T::Fg ) );
                    banner_->update();
                } );
                grid_ = new BookGrid( this, &cache_ );
                Middle->addWidget( grid_, 1 );
                grid_->picked_ = [this]( Selection What, bool Read ) {
                    state_.selection_ = What;
                    if ( state_.layout_ == Layout::ShelfWide )
                        layoutTo( Layout::Both );
                    status();
                    emit actionRequested( Read ? Action::Resume : state_.follow_ ? Action::Preview : Action::Select, What );
                };
                grid_->reset_ = [this] { reset(); };
                connect( this, &BookPage::changeRequested, this, [this]( const Change& Value ) {
                    // 생성 ID는 코어가 발급하므로 다음 목록에서 새로 생긴 책장만 되돌릴 수 있다.
                    if ( auto* Created = std::get_if<Shelf>( &Value ); Created && Created->id_.isEmpty() )
                    {
                        pendingShelf_ = *Created;
                        previousShelves_.clear();
                        for ( const auto& S : std::as_const( books_.shelves_ ) )
                            previousShelves_.insert( S.id_ );
                    }
                } );
                setFocusProxy( grid_ );
                SetSuggestions( {} );
                sync();
            }
            void SetSuggestions( const QList<FolderSuggestion>& Value ) override
            {
                const bool Restore = focusWithin( stack_->widget( 1 ) );
                if ( auto* Previous = stack_->widget( 1 ) )
                {
                    stack_->removeWidget( Previous );
                    Previous->deleteLater();
                }
                stack_->addWidget( startPage( this, Value ) );
                showPage();
                if ( Restore )
                    stack_->currentWidget()->setFocus( Qt::OtherFocusReason );
            }
            void SetCover( const QString& Key, const QImage& Image ) override
            {
                cache_.Put( Key, Image );
                grid_->Refresh();
                if ( saveDialog_ )
                    saveDialog_->update();
            }
            void SetSettings( const Settings& Value ) override
            {
                if ( !restored_ && !initialized_ )
                {
                    state_.view_ = Value.initialView_;
                    state_.grouped_ = Value.grouped_;
                }
                initialized_ = true;
                settings_ = Value;
                if ( hasListing_ && !restoreScroll_ )
                    state_.scroll_ = grid_->Offset();
                sync();
            }
            void SetListing( const Listing& Value ) override
            {
                if ( books_.revision_ > Value.revision_ && Value.revision_ )
                    return;
                if ( !restored_ && !queried_ )
                    state_.query_ = Value.query_;
                if ( hasListing_ && !restoreScroll_ )
                    state_.scroll_ = grid_->Offset();
                hasListing_ = true;
                if ( books_.revision_ != Value.revision_ )
                    cache_.Reset();
                books_ = Value;
                sync();
                restoreScroll_ = false;
                if ( !pendingShelf_.name_.isEmpty() )
                {
                    const auto Pending = pendingShelf_;
                    pendingShelf_ = {};
                    QString CreatedId;
                    for ( const auto& S : Value.shelves_ )
                    {
                        if ( previousShelves_.contains( S.id_ ) || S.name_ != Pending.name_ || S.smart_ != Pending.smart_ ||
                             S.query_.category_ != Pending.query_.category_ || S.query_.text_ != Pending.query_.text_ ||
                             S.query_.filters_ != Pending.query_.filters_ || S.workIds_ != Pending.workIds_ )
                            continue;
                        if ( !CreatedId.isEmpty() )
                        {
                            CreatedId.clear();
                            break;
                        }
                        CreatedId = S.id_;
                    }
                    previousShelves_.clear();
                    if ( !CreatedId.isEmpty() )
                    {
                        const auto Message =
                            ( Pending.smart_ ? QObject::tr( "‘%1’ 책장을 만들었습니다. 조건에 맞는 책이 들어오면 저절로 담깁니다." )
                                             : QObject::tr( "‘%1’ 책장을 만들었습니다." ) )
                                .arg( Pending.name_ );
                        toast( this, Message, [this, CreatedId] { emit changeRequested( RemoveShelf{ CreatedId } ); } );
                    }
                }
            }
            void Restore( const ShelfState& Value ) override
            {
                restored_ = true;
                state_ = Value;
                restoreScroll_ = true;
                sync();
            }
            ShelfState Capture() const override
            {
                auto S = state_;
                if ( hasListing_ && !restoreScroll_ )
                    S.scroll_ = grid_->Offset();
                return S;
            }
            void SetSearch( const QString& Text ) override
            {
                if ( Text == state_.query_.text_ )
                    return;
                state_.query_.text_ = Text;
                query();
            }
            void SetLayout( Layout Value ) override
            {
                if ( Value != state_.layout_ )
                    layoutTo( Value );
            }
            void SetFollow( bool Enabled ) override
            {
                if ( state_.follow_ == Enabled )
                    return;
                state_.follow_ = Enabled;
                emit followChanged( Enabled );
                if ( Enabled && !state_.selection_.workId_.isEmpty() )
                    emit actionRequested( Action::Preview, state_.selection_ );
            }
            void SetScanStatus( const ScanStatus& Status ) override
            {
                setBookVisible( banner_, Status.running_ || Status.offline_ || !Status.error_.isEmpty(), grid_ );
                if ( banner_->isHidden() )
                    return;
                scanFolder_ = Status.folder_;
                const bool Running = Status.running_;
                banner_->offline_ = Status.offline_ && !Running;
                banner_->update();
                scanIcon_->setPixmap( symbol( banner_->offline_ ? "off" : "rot", banner_->offline_ ? T::Warn : T::Fg ) );
                scanText_->setWordWrap( !Running );
                scanText_->setTextFormat( banner_->offline_ ? Qt::RichText : Qt::PlainText );
                bannerRow_->setStretch( 1, Running ? 0 : 1 );
                bannerRow_->setContentsMargins( 16, 4, 16, Running ? 4 : 5 );
                scanBar_->setVisible( Running );
                scanCount_->setVisible( Running );
                setBookVisible( stop_, Running, grid_ );
                setBookVisible( retry_, !Running, grid_ );
                setBookVisible( options_, !Running, grid_ );
                if ( Running )
                {
                    scanText_->setText( QObject::tr( "새 책을 읽어 들이는 중" ) );
                    scanBar_->fraction_ = Status.found_ > 0 ? double( Status.processed_ ) / Status.found_ : 0.;
                    scanBar_->update();
                    scanCount_->setText(
                        QObject::tr( "%1 / %2권 · %3" ).arg( Status.processed_ ).arg( Status.found_ ).arg( Status.folder_ ) );
                    scanCount_->setToolTip( scanCount_->text() );
                }
                else
                {
                    scanText_->setText( Status.offline_ ? QObject::tr( "<b>%1에 연결할 수 없습니다.</b> 이 폴더의 책 %2작품은 정보만 "
                                                                       "볼 수 있습니다. 연결되면 저절로 돌아옵니다." )
                                                              .arg( Status.folder_.toHtmlEscaped() )
                                                              .arg( Status.works_ )
                                                        : Status.error_ );
                }
            }

          protected:
            bool eventFilter( QObject* O, QEvent* E ) override
            {
                if ( O == tree_ && E->type() == QEvent::KeyPress && tree_->currentItem() )
                {
                    int K = static_cast<QKeyEvent*>( E )->key();
                    auto Key = tree_->currentItem()->data( Code ).toString();
                    if ( K == Qt::Key_Return || K == Qt::Key_Enter || K == Qt::Key_Space ||
                         ( ( K == Qt::Key_Left || K == Qt::Key_Right ) && Key.startsWith( "expand:" ) &&
                           expanded_.contains( Key ) == ( K == Qt::Key_Left ) ) )
                    {
                        pickCategory( Key );
                        return true;
                    }
                }
                return ShelfPage::eventFilter( O, E );
            }
            void resizeEvent( QResizeEvent* E ) override
            {
                ShelfPage::resizeEvent( E );
                if ( ( width() < 620 ) != compact_ || ( width() >= 932 ) != space_ )
                {
                    compact_ = width() < 620;
                    space_ = width() >= 932;
                    if ( !restoreScroll_ )
                        state_.scroll_ = grid_->Offset();
                    sync();
                }
            }

          private:
            const Work* find( const QString& Id ) const
            {
                for ( auto& W : books_.works_ )
                    if ( W.id_ == Id )
                        return &W;
                return nullptr;
            }
            void showPage()
            {
                bool Empty = settings_.folders_.isEmpty() && books_.works_.isEmpty() && books_.categories_.isEmpty() &&
                             conditions( state_.query_ ).isEmpty() && state_.query_.category_ == "all";
                const int Next = Empty ? 1 : 0;
                const bool Restore = stack_->currentIndex() != Next && focusWithin( stack_->currentWidget() );
                stack_->setCurrentIndex( Next );
                if ( Restore )
                {
                    if ( Empty )
                        stack_->currentWidget()->setFocus( Qt::OtherFocusReason );
                    else
                        grid_->setFocus( Qt::OtherFocusReason );
                }
            }
            void status()
            {
                auto* W = find( state_.selection_.workId_ );
                if ( stack_->currentIndex() == 1 )
                    emit statusChanged( QObject::tr( "책 폴더 없음" ), {} );
                else
                    emit statusChanged( W ? QObject::tr( "1개 고름 · %1" ).arg( W->metadata_.title_ ) : QString(),
                                        state_.view_ == View::Cover   ? QObject::tr( "두 번 누르면 이어 읽기" )
                                        : state_.view_ == View::Spine ? QObject::tr( "빨간 갈피 = 읽는 중" )
                                                                      : sortName( state_.query_.sort_ ) );
            }
            void sync()
            {
                showPage();
                bool Narrow = compact_ || state_.layout_ == Layout::ReadWide;
                bool TreeOn = !Narrow && space_ && state_.treeVisible_;
                setBookVisible( tree_, TreeOn, grid_ );
                divider_->setVisible( TreeOn );
                setBookVisible( filterBox_, !Narrow, grid_ );
                filterLine_->setVisible( !Narrow );
                categories();
                toolbar( Narrow );
                updateFilters();
                grid_->Populate( books_, state_, title_, Narrow );
                if ( revealSelection_ )
                {
                    grid_->RevealSelection();
                    revealSelection_ = false;
                }
                status();
            }
            void query()
            {
                state_.scroll_ = 0;
                restoreScroll_ = true;
                queried_ = true;
                updateFilters();
                emit queryRequested( state_.query_ );
            }
            void reset()
            {
                state_.query_.filters_.clear();
                state_.query_.text_.clear();
                query();
            }
            void layoutTo( Layout Value )
            {
                if ( hasListing_ && !restoreScroll_ )
                    state_.scroll_ = grid_->Offset();
                state_.layout_ = Value;
                sync();
                emit layoutRequested( Value );
            }
            void pickCategory( QString Key )
            {
                if ( Key.isEmpty() )
                    return;
                if ( Key.startsWith( "expand:" ) )
                {
                    if ( !expanded_.remove( Key ) )
                        expanded_.insert( Key );
                    categories();
                    return;
                }
                if ( Key == "create" )
                {
                    shelfName( this, {} );
                    return;
                }
                if ( Key == "add" )
                {
                    emit actionRequested( Action::AddFolder, {} );
                    return;
                }
                state_.query_.category_ = Key;
                query();
            }
            void categories()
            {
                int Offset = tree_->verticalScrollBar()->value();
                auto Focus = tree_->currentItem() ? tree_->currentItem()->data( Code ).toString() : QString();
                tree_->setUpdatesEnabled( false );
                tree_->clear();
                tree_->active_ = state_.query_.category_;
                title_ = QObject::tr( "모든 책" );
                auto Add = [&]( QString Text, QString Picture, QString Key, bool Header = false, bool Subrow = false,
                                int Total = -1 ) {
                    auto* Item = new QListWidgetItem( Text, tree_ );
                    Item->setData( Icon, Picture );
                    Item->setData( Code, Key );
                    Item->setData( Head, Header );
                    Item->setData( Sub, Subrow );
                    if ( !Header )
                    {
                        int Number = Total < 0 ? books_.categories_.value( Key ) : Total;
                        Item->setData( Count, Number );
                        Item->setData( Qt::AccessibleTextRole, QObject::tr( "%1, %2" ).arg( Text, QString::number( Number ) ) );
                    }
                    Item->setSizeHint( { 200, Header ? 32 : 28 } );
                    if ( Header && Key.isEmpty() )
                        Item->setFlags( Qt::NoItemFlags );
                    if ( Header && !Picture.isEmpty() )
                        Item->setData( Qt::AccessibleTextRole,
                                       Key == "add" ? QObject::tr( "책 폴더 추가" ) : QObject::tr( "새 책장" ) );
                    if ( Key == tree_->active_ )
                        title_ = Text;
                    if ( !Key.isEmpty() && Key == ( Focus.isEmpty() ? tree_->active_ : Focus ) )
                        tree_->setCurrentItem( Item );
                };
                Add( QObject::tr( "모든 책" ), "book", "all" );
                Add( QObject::tr( "읽는 중" ), "clock", "reading" );
                Add( QObject::tr( "새로 들어온 책" ), "spark", "new" );
                Add( QObject::tr( "안 읽음" ), "circ", "unread" );
                Add( QObject::tr( "다 읽음" ), "okc", "done" );
                Add( QObject::tr( "내 책장" ), "plus", "create", true );
                for ( bool Smart : { false, true } )
                    for ( auto& S : std::as_const( books_.shelves_ ) )
                        if ( S.smart_ == Smart )
                            Add( S.name_, Smart ? "filter" : "shelf", ( Smart ? "smart:" : "shelf:" ) + S.id_ );
                Add( QObject::tr( "종류" ), {}, {}, true );
                for ( auto K : { Kind::Comic, Kind::Webtoon, Kind::Epub, Kind::Pdf } )
                    Add( kindName( K ), kindSymbol( K ), "kind:" + kindKey( K ) );
                Add( QObject::tr( "나눠 보기" ), {}, {}, true );
                auto Fold = [&]( QString Name, QString Prefix, QString Pic ) {
                    QStringList Values;
                    for ( auto I = books_.categories_.cbegin(); I != books_.categories_.cend(); ++I )
                        if ( I.key().startsWith( Prefix ) )
                            Values << I.key().mid( Prefix.size() );
                    auto Key = "expand:" + Prefix;
                    bool Open = expanded_.contains( Key );
                    Add( Name, Open ? "down" : "right", Key, false, false, int( Values.size() ) );
                    if ( tree_->active_.startsWith( Prefix ) )
                        title_ = tree_->active_.mid( Prefix.size() );
                    if ( Open )
                    {
                        QCollator Sort( QLocale::Korean );
                        std::sort( Values.begin(), Values.end(), Sort );
                        for ( auto& V : Values )
                            Add( V, Pic, Prefix + V, false, true );
                    }
                };
                Fold( QObject::tr( "작가" ), "author:", "user" );
                Fold( QObject::tr( "출판사" ), "pub:", "house" );
                Fold( QObject::tr( "장르" ), "genre:", "tag" );
                Add( QObject::tr( "책 폴더" ), "plus", "add", true );
                QStringList Paths;
                for ( const auto& F : std::as_const( settings_.folders_ ) )
                    Paths << F.path_;
                if ( Paths.isEmpty() )
                {
                    for ( auto I = books_.categories_.cbegin(); I != books_.categories_.cend(); ++I )
                        if ( I.key().startsWith( "dir:" ) )
                            Paths << I.key().mid( 4 );
                    Paths.sort( Qt::CaseInsensitive );
                }
                for ( const auto& Path : std::as_const( Paths ) )
                    Add( QDir::toNativeSeparators( Path ),
                         QDir::fromNativeSeparators( Path ).startsWith( "//" ) ? "server" : "folder", "dir:" + Path );
                tree_->setUpdatesEnabled( true );
                tree_->verticalScrollBar()->setValue( Offset );
            }
            Button* small( QString Text, Handler Run, Button::Role Role = Button::Normal, QString Icon = {} )
            {
                auto* B = button( Text, Run, Role, Icon );
                B->setFont( face( 12 ) );
                B->setCompact( true );
                B->setFixedHeight( 24 );
                if ( Text.isEmpty() )
                    B->setFixedWidth( 24 );
                return B;
            }
            void toolbar( bool Narrow )
            {
                if ( !wideTools_ )
                    createTools();
                setBookVisible( wideTools_, !Narrow, grid_ );
                setBookVisible( narrowTools_, Narrow, grid_ );
                const int Count = int( books_.works_.size() );
                compactTitle_->setText( QObject::tr( "%1 · %2" ).arg( title_, QString::number( Count ) ) );
                treeToggle_->setChecked( state_.treeVisible_ );
                toolTitle_->setText( title_ );
                toolTitle_->setToolTip( title_ );
                QString Text = books_.volumeCount_ == Count
                                   ? QObject::tr( "작품 %1" ).arg( Count )
                                   : QObject::tr( "작품 %1 · 낱권 %2" ).arg( Count ).arg( books_.volumeCount_ );
                toolCount_->setText( Text );
                sortBy_->setText( sortName( state_.query_.sort_ ) );
                group_->setChecked( state_.grouped_ );
                for ( int I = 0; I < 3; ++I )
                {
                    views_[I]->on_ = int( state_.view_ ) == I;
                    views_[I]->update();
                }
                setBookVisible( wideBar_, state_.layout_ == Layout::ShelfWide, grid_ );
            }
            void createTools()
            {
                narrowTools_ = new QWidget;
                tools_->addWidget( narrowTools_ );
                auto* Compact = row( 8, narrowTools_ );
                compactTitle_ = dropdown( "" );
                connect( compactTitle_, &Button::clicked, this, [this] { layoutTo( Layout::Both ); } );
                compactTitle_->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Fixed );
                Compact->addWidget( compactTitle_, 1 );
                auto* Expand = small( {}, [this] { layoutTo( Layout::Both ); }, Button::Subtle, "lay2" );
                Expand->setAccessibleName( QObject::tr( "책장 펼치기" ) );
                Compact->addWidget( Expand );
                wideTools_ = new QWidget;
                tools_->addWidget( wideTools_ );
                auto* Tools = row( 8, wideTools_ );
                auto* Toggle = treeToggle_ = small(
                    {},
                    [this] {
                        if ( !restoreScroll_ )
                            state_.scroll_ = grid_->Offset();
                        state_.treeVisible_ = !state_.treeVisible_;
                        sync();
                    },
                    Button::Subtle, "lay3" );
                Toggle->setAccessibleName( QObject::tr( "분류 보이기" ) );
                Toggle->setCheckable( true );
                Toggle->setChecked( state_.treeVisible_ );
                Tools->addWidget( Toggle );
                toolTitle_ = label( "", 15, T::Fg, true );
                toolTitle_->setMinimumWidth( 0 );
                toolTitle_->setMaximumWidth( 230 );
                Tools->addWidget( toolTitle_ );
                toolCount_ = label( "", 12, T::Fg2 );
                Tools->addWidget( toolCount_ );
                Tools->addStretch();
                auto* SortBy = sortBy_ = dropdown( "" );
                SortBy->setFixedWidth( 111 );
                SortBy->setAccessibleName( QObject::tr( "정렬" ) );
                Tools->addWidget( SortBy );
                connect( SortBy, &Button::clicked, this, [this, SortBy] {
                    auto* M = popup( this, 176 );
                    for ( int I = 0; I < 5; ++I )
                    {
                        auto* A = M->addAction( sortName( Sort( I ) ), this, [this, I] {
                            state_.query_.sort_ = Sort( I );
                            revealSelection_ = true;
                            sortBy_->setText( sortName( state_.query_.sort_ ) );
                            query();
                        } );
                        A->setCheckable( true );
                        A->setChecked( state_.query_.sort_ == Sort( I ) );
                    }
                    M->popup( SortBy->mapToGlobal( QPoint{ 0, 28 } ) );
                } );
                group_ = new ToggleButton( QObject::tr( "시리즈로 묶기" ) );
                connect( group_, &Button::clicked, this, [this]( bool On ) {
                    state_.grouped_ = On;
                    state_.scroll_ = 0;
                    revealSelection_ = true;
                    sync();
                } );
                Tools->addWidget( group_ );
                auto* Views = row( 0 );
                Tools->addLayout( Views );
                for ( int I = 0; I < 3; ++I )
                {
                    auto* B =
                        new Chip( QStringList{ QObject::tr( "표지" ), QObject::tr( "책등" ), QObject::tr( "목록" ) }[I], [this, I] {
                            state_.view_ = View( I );
                            revealSelection_ = true;
                            state_.scroll_ = 0;
                            sync();
                        } );
                    B->segment_ = I;
                    B->on_ = int( state_.view_ ) == I;
                    views_.append( B );
                    Views->addWidget( B );
                }
                wideBar_ = new QWidget;
                auto* Buttons = row( 0, wideBar_ );
                for ( auto L : { Layout::ShelfWide, Layout::Both, Layout::ReadWide } )
                {
                    auto* B = new LayoutButton( L );
                    B->setChecked( L == Layout::ShelfWide );
                    connect( B, &QAbstractButton::clicked, this, [this, L, B] {
                        B->setChecked( L == Layout::ShelfWide );
                        layoutTo( L );
                    } );
                    Buttons->addWidget( B );
                }
                Tools->addWidget( wideBar_ );
            }
            void updateFilters()
            {
                if ( chips_.isEmpty() )
                {
                    auto* FilterLabel = label( QObject::tr( "필터" ), 12, T::Fg2 );
                    FilterLabel->setFixedHeight( 24 );
                    filters_->addWidget( FilterLabel );
                    for ( auto& Key : filterKeys() )
                    {
                        auto* B = new Chip( chip( state_.query_, Key ), [this, Key] { facet( Key ); } );
                        B->setObjectName( "filter." + Key );
                        B->on_ = !state_.query_.filters_.value( Key ).isEmpty();
                        B->setToolTip( B->text() );
                        filters_->addWidget( B );
                        chips_[Key] = B;
                    }
                    searchChip_ = new Chip( "", [this] { SetSearch( {} ); } );
                    searchChip_->icon_ = "x";
                    searchChip_->on_ = true;
                    filters_->addWidget( searchChip_ );
                    filterActions_->addWidget( small( QObject::tr( "지우기" ), [this] { reset(); }, Button::Subtle ) );
                    filterActions_->addWidget( small(
                        QObject::tr( "책장으로 저장" ),
                        [this] {
                            auto Value = books_;
                            Value.query_ = state_.query_;
                            saveDialog_ = saveShelf( this, Value, &cache_ );
                        },
                        Button::Normal, "shelf" ) );
                }
                for ( auto I = chips_.cbegin(); I != chips_.cend(); ++I )
                {
                    auto* B = I.value();
                    B->on_ = !state_.query_.filters_.value( I.key() ).isEmpty();
                    B->setText( chip( state_.query_, I.key() ) );
                    B->setToolTip( B->text() );
                    B->updateGeometry();
                    B->update();
                }
                searchChip_->setText( QObject::tr( "찾기: %1" ).arg( state_.query_.text_ ) );
                setBookVisible( searchChip_, !state_.query_.text_.isEmpty(), grid_ );
                for ( int I = 0; I < filterActions_->count(); ++I )
                    setBookVisible( filterActions_->itemAt( I )->widget(), !conditions( state_.query_ ).isEmpty(), grid_ );
                if ( menu_ )
                    for ( auto* A : menu_->actions() )
                    {
                        auto Code = A->data().toString();
                        A->setText( filterText( facet_, Code ) + "\t" +
                                    QString::number( books_.facets_.value( facet_ ).value( Code ) ) );
                        A->setChecked( state_.query_.filters_.value( facet_ ).contains( Code ) );
                    }
            }
            void facet( QString Key )
            {
                auto* M = popup( this );
                menu_ = M;
                facet_ = Key;
                auto Counts = books_.facets_.value( Key );
                auto Selected = state_.query_.filters_.value( Key );
                auto Codes = Counts.keys();
                for ( auto& V : Selected )
                    if ( !Codes.contains( V ) )
                        Codes << V;
                QCollator Sort( QLocale::Korean );
                std::sort( Codes.begin(), Codes.end(), [&]( auto& A, auto& B ) {
                    return Counts.value( A ) != Counts.value( B ) ? Counts.value( A ) > Counts.value( B )
                                                                  : Sort( filterText( Key, A ), filterText( Key, B ) );
                } );
                for ( auto Code : Codes )
                {
                    if ( !Counts.value( Code ) && !Selected.contains( Code ) )
                        continue;
                    auto* A = M->addPersistentCheck( filterText( Key, Code ) + "\t" + QString::number( Counts.value( Code ) ),
                                                     Selected.contains( Code ) );
                    A->setData( Code );
                    A->setIcon( symbol( "check" ) );
                    A->setProperty( "bookMulti", true );
                    connect( A, &QAction::triggered, this, [this, Key, Code]( bool On ) {
                        auto& List = state_.query_.filters_[Key];
                        if ( On )
                        {
                            if ( !List.contains( Code ) )
                                List << Code;
                        }
                        else
                            List.removeAll( Code );
                        if ( List.isEmpty() )
                            state_.query_.filters_.remove( Key );
                        query();
                    } );
                }
                auto* Chip = chips_[Key];
                M->popup( Chip->mapToGlobal( QPoint{ 0, Chip->height() + 12 } ) );
            }
            QWidget *wideTools_ = nullptr, *narrowTools_ = nullptr, *wideBar_ = nullptr;
            Button *compactTitle_, *sortBy_, *treeToggle_, *group_;
            QLabel *toolTitle_, *toolCount_;
            QList<Chip*> views_;
            Chip* searchChip_;
            bool revealSelection_ = false;
            Listing books_;
            Shelf pendingShelf_;
            QSet<QString> previousShelves_;
            Settings settings_;
            ShelfState state_;
            Covers cache_;
            bool restored_ = false, queried_ = false, initialized_ = false, hasListing_ = false, restoreScroll_ = false,
                 compact_ = false, space_ = true;
            QString title_, facet_;
            QSet<QString> expanded_;
            QPointer<Menu> menu_;
            QPointer<QDialog> saveDialog_;
            QHash<QString, Chip*> chips_;
            QStackedLayout* stack_;
            Tree* tree_;
            QWidget *divider_, *filterBox_, *filterLine_;
            ScanBanner* banner_;
            ScanMeter* scanBar_;
            QLabel *scanIcon_, *scanText_, *scanCount_;
            Button *stop_, *retry_, *options_;
            QString scanFolder_;
            QHBoxLayout *tools_, *bannerRow_;
            Flow* filters_;
            QHBoxLayout* filterActions_;
            BookGrid* grid_;
        };
    }
    QWidget* CreateLayoutBar( QWidget* Parent, ShelfPage* Shelf )
    {
        auto* Bar = new QWidget( Parent );
        Bar->setAccessibleName( QObject::tr( "배치" ) );
        auto* Layouts = row( 0, Bar );
        auto* Follow = new ToggleButton( QObject::tr( "선택 따라가기" ) );
        Follow->setChecked( Shelf->Capture().follow_ );
        QObject::connect( Follow, &Button::clicked, Shelf, &ShelfPage::SetFollow );
        QObject::connect( Shelf, &ShelfPage::followChanged, Follow, &Button::setChecked );
        QObject::connect( Shelf, &QObject::destroyed, Bar, &QWidget::deleteLater );
        Layouts->addWidget( Follow );
        Layouts->addSpacing( 8 );
        for ( auto L : { Layout::ShelfWide, Layout::Both, Layout::ReadWide } )
        {
            auto* B = new LayoutButton( L );
            B->setChecked( Shelf->Capture().layout_ == L );
            QObject::connect( B, &QAbstractButton::clicked, Shelf, [Shelf, L, B] {
                B->setChecked( true );
                if ( L == Layout::ShelfWide && B->hasFocus() )
                    Shelf->setFocus( Qt::OtherFocusReason );
                Shelf->SetLayout( L );
            } );
            QObject::connect( Shelf, &ShelfPage::layoutRequested, B, [B, L]( Layout Current ) { B->setChecked( Current == L ); } );
            Layouts->addWidget( B );
        }
        return Bar;
    }
    ShelfPage* CreateShelfPage( QWidget* Parent )
    {
        return new ShelfWidget( Parent );
    }
}
