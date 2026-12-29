#include "stdafx.h"
#include "bookWidgets.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QKeyEvent>
#include <QCheckBox>
#include <QLineEdit>
#include <QDir>
#include <QHideEvent>
#include <QPainterPath>
#include <QHeaderView>
#include <QTableWidget>
#include <QStyledItemDelegate>

namespace hc::books::ui
{

    namespace
    {
        class Illustration final : public QWidget
        {
          public:
            Illustration() { setFixedSize( 317, 116 ); }

          protected:
            void paintEvent( QPaintEvent* ) override
            {
                QPainter P( this );
                P.setRenderHint( QPainter::Antialiasing );
                const int Heights[] = { 100, 100, 100, 92, 108, 96, 88, 104, 100, 100 };
                const QRgb Colors[] = { 0x27345e, 0x27345e, 0x27345e, 0xb8455a, 0xc79a10, 0x1c5c73, 0x5e8b69, 0xa83226 };
                int X = 24;
                for ( int I = 0; I < 10; ++I )
                {
                    int W = I > 2 ? 26 : 20;
                    if ( I < 8 )
                    {
                        P.setPen( Qt::NoPen );
                        P.setBrush( QColor::fromRgb( Colors[I] ) );
                    }
                    else
                    {
                        P.setBrush( Qt::NoBrush );
                        P.setPen( QPen( color( T::BtnLine ), 1, Qt::DashLine ) );
                    }
                    P.drawRoundedRect( X, 110 - Heights[I], W, Heights[I], 2, 2 );
                    X += W + 3;
                }
                P.fillRect( 0, 110, width(), 6, ledge() );
            }
        };
        class DetailButton final : public Button
        {
          public:
            explicit DetailButton( QString Title ) : Button( Title )
            {
                setRole( Button::Subtle );
                setCompact( true );
                setFont( face( 12 ) );
                setFixedSize( fontMetrics().horizontalAdvance( Title ) + 42, 24 );
                setCheckable( true );
            }

          protected:
            void paintEvent( QPaintEvent* ) override
            {
                QPainter P( this );
                P.setRenderHint( QPainter::Antialiasing );
                P.setPen( hasFocus() ? QPen( color( T::Focus ) ) : QPen( Qt::NoPen ) );
                P.setBrush( isDown()       ? QBrush( color( T::AccentSoft ) )
                            : underMouse() ? QBrush( color( T::Btn ) )
                                           : QBrush( Qt::NoBrush ) );
                P.drawRoundedRect( QRectF( rect() ).adjusted( .5, .5, -.5, -.5 ), 6, 6 );
                P.drawPixmap( 9, 4, symbol( isChecked() ? "down" : "right", T::Fg2 ) );
                line( P, rect().adjusted( 24, 0, 0, 0 ), text(), T::Fg2, 12, false, Qt::AlignCenter );
            }
        };
        class SuggestionDelegate final : public QStyledItemDelegate
        {
          public:
            using QStyledItemDelegate::QStyledItemDelegate;
            void paint( QPainter* P, const QStyleOptionViewItem& O, const QModelIndex& I ) const override
            {
                auto R = O.rect;
                P->save();
                P->translate( R.topLeft() );
                R.moveTo( 0, 0 );
                bool On = I.siblingAtColumn( 0 ).data( Qt::CheckStateRole ) == Qt::Checked;
                P->fillRect( R, color( On ? T::AccentSoft : T::Surface ) );
                if ( I.column() == 0 )
                {
                    P->setRenderHint( QPainter::Antialiasing );
                    P->setPen( color( On ? T::Accent : T::BtnLine ) );
                    P->setBrush( color( On ? T::Accent : T::Field ) );
                    P->drawRoundedRect( 16, 20, 16, 16, 3, 3 );
                    if ( On )
                        P->drawPixmap( 17, 21, symbol( "check", T::OnAccent, 14 ) );
                    P->drawPixmap( 44, 20, symbol( "folder", T::Fg ) );
                    line( *P, { 72, 10, R.width() - 80, 20 }, I.data().toString(), T::Fg, 15, true );
                    line( *P, { 72, 30, R.width() - 80, 16 }, I.data( Qt::UserRole ).toString(), T::Fg2, 12 );
                }
                else
                    line( *P, R.adjusted( 0, 0, -16, 0 ), I.data().toString(), T::Fg2, 12, false, Qt::AlignRight );
                if ( O.state.testFlag( QStyle::State_HasFocus ) )
                {
                    P->setPen( QPen( color( T::Focus ), 2 ) );
                    P->setBrush( Qt::NoBrush );
                    P->drawRect( R.adjusted( 1, 1, -2, -2 ) );
                }
                P->restore();
            }
            bool editorEvent( QEvent*, QAbstractItemModel*, const QStyleOptionViewItem&, const QModelIndex& ) override
            {
                return false;
            }
        };
        class SuggestionTable final : public QTableWidget
        {
          public:
            using QTableWidget::QTableWidget;
            void Toggle( int I )
            {
                if ( I >= 0 )
                {
                    auto* Item = item( I, 0 );
                    Item->setCheckState( Item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked );
                    viewport()->update();
                }
            }

          protected:
            void keyPressEvent( QKeyEvent* E ) override
            {
                if ( E->key() == Qt::Key_Space || E->key() == Qt::Key_Return )
                {
                    Toggle( currentRow() );
                    return;
                }
                QTableWidget::keyPressEvent( E );
            }
        };
        class Failure final : public ErrorPage
        {
          public:
            Failure( QWidget* Parent, const QString& Id, const Volume& V ) : ErrorPage( Parent )
            {
                background( this, T::Surface );
                bool Locked = V.availability_ == Availability::Locked;
                bool Gone = V.availability_ == Availability::Missing;
                bool Some = !Locked && !Gone && V.readablePages_ > 0;
                auto* Root = column( 0, this );
                auto* Content = new QWidget;
                background( Content, T::Surface );
                Root->addWidget( makeScrollArea( Content ) );
                auto* Body = column( 0, Content );
                Body->setContentsMargins( 16, Some ? 15 : 24, 16, Some ? 11 : 24 );
                Body->addStretch();
                auto* Icon = label( "" );
                setSymbol( Icon, Locked ? "lock" : Gone ? "off" : "warn", Locked ? T::Fg2 : Gone ? T::Danger : T::Warn, 32 );
                Body->addWidget( Icon, 0, Qt::AlignCenter );
                Body->addSpacing( 16 );
                QString Title = Locked ? QObject::tr( "암호가 필요한 책입니다" )
                                : Gone ? QObject::tr( "책 파일을 찾을 수 없습니다" )
                                : Some ? QObject::tr( "일부 쪽을 읽을 수 없습니다" )
                                       : QObject::tr( "책을 읽을 수 없습니다" );
                setAccessibleName( Title );
                auto* Heading = label( Title, 20, T::Fg, true );
                Heading->setMinimumHeight( 28 );
                Body->addWidget( Heading, 0, Qt::AlignCenter );
                Body->addSpacing( 8 );
                QString Message = Locked ? QObject::tr( "한 번 넣은 암호는 비밀번호 관리에 저장할 수 있습니다." )
                                  : Gone ? QObject::tr( "%1 파일이 옮겨지거나 지워졌습니다. 별점과 읽던 위치는 남아 있습니다." )
                                               .arg( QDir::toNativeSeparators( V.path_ ) )
                                  : Some ? QObject::tr( "압축 파일의 뒷부분이 손상됐습니다. %1쪽 가운데 1–%2쪽은 읽을 수 있습니다. "
                                                        "원본 파일은 바꾸지 않았습니다." )
                                               .arg( V.reading_.position_.pageCount_ )
                                               .arg( V.readablePages_ )
                                         : QObject::tr( "원본 파일은 바꾸지 않았습니다." );
                if ( Some && V.reading_.position_.pageCount_ <= V.readablePages_ )
                    Message =
                        QObject::tr( "압축 파일의 뒷부분이 손상됐습니다. 1–%1쪽은 읽을 수 있습니다. 원본 파일은 바꾸지 않았습니다." )
                            .arg( V.readablePages_ );
                auto* Text = label( Message, 15, T::Fg2 );
                paragraph( Text, 22 );
                Text->setMaximumWidth( Some ? 490 : Gone ? 552 : 520 );
                Text->setMinimumHeight( 22 );
                Text->setAlignment( Qt::AlignCenter );
                auto* Explanation = row( 0 );
                Explanation->addStretch( 1 );
                Explanation->addWidget( Text, Gone ? 552 : 520 );
                Explanation->addStretch( 1 );
                Body->addLayout( Explanation );
                Body->addSpacing( 16 );
                auto Target = Selection{ Id, V.id_ };
                auto* Actions = new Flow( 8, 8 );
                Actions->setContentsMargins( 0, 0, 0, 0 );
                Actions->setLineAlignment( Qt::AlignHCenter );
                Body->addLayout( Actions );
                auto Secondary = []( Button* B ) {
                    themed( B, [B] { B->setStyleSheet( "color:" + color( T::Fg2 ).name() + ";" ); } );
                    return B;
                };
                auto Add = [&]( QString Text, Action Command, Button::Role Role ) {
                    auto* B = button( Text, [this, Target, Command] { emit actionRequested( Command, Target ); }, Role );
                    if ( Some )
                        B->setFixedWidth( B->fontMetrics().horizontalAdvance( Text ) + 34 );
                    Actions->addWidget( Role == Button::Subtle ? Secondary( B ) : B );
                };
                if ( Locked )
                {
                    password_ = new QLineEdit;
                    password_->setFixedSize( 280, 32 );
                    password_->setAccessibleName( QObject::tr( "암호" ) );
                    password_->setPlaceholderText( QObject::tr( "암호" ) );
                    password_->setEchoMode( QLineEdit::Password );
                    password_->setContextMenuPolicy( Qt::NoContextMenu );
                    Actions->addWidget( password_ );
                    setFocusProxy( password_ );
                    auto* Remember = new QCheckBox( QObject::tr( "암호 저장" ) );
                    Body->addSpacing( 12 );
                    Body->addWidget( Remember, 0, Qt::AlignCenter );
                    auto Submit = [this, Remember, Target] {
                        QString Value = password_->text();
                        password_->setText( {} );
                        if ( Value.isEmpty() )
                            return;
                        emit unlockRequested( Target, Value, Remember->isChecked() );
                        Value.fill( QChar( 0 ) );
                    };
                    auto* Open = button( QObject::tr( "열기" ), Submit, Button::Primary );
                    Open->setFixedWidth( 64 );
                    Actions->addWidget( Open );
                    connect( password_, &QLineEdit::returnPressed, this, Submit );
                }
                else if ( Gone )
                {
                    Add( QObject::tr( "옮긴 위치 찾기" ), Action::Locate, Button::Primary );
                    Add( QObject::tr( "파일 고르기…" ), Action::ChooseFile, Button::Normal );
                    Actions->addWidget( Secondary( button(
                        QObject::tr( "책장에서 빼기" ),
                        [this, Target] {
                            toast( this, QObject::tr( "책장에서 뺐습니다." ),
                                   [this, Target] { emit changeRequested( HideVolumes{ { Target.volumeId_ }, false } ); } );
                            emit changeRequested( HideVolumes{ { Target.volumeId_ }, true } );
                        },
                        Button::Subtle ) ) );
                }
                else
                {
                    if ( Some )
                        Add( QObject::tr( "%1쪽까지 읽기" ).arg( V.readablePages_ ), Action::ReadPartial, Button::Primary );
                    Add( QObject::tr( "다시 읽기" ), Action::Retry, Some ? Button::Normal : Button::Primary );
                    Add( QObject::tr( "책이 있는 폴더 열기" ), Action::OpenFolder, Button::Subtle );
                }
                Body->addSpacing( 12 );
                auto* Detail = new DetailButton( Locked ? QObject::tr( "파일 위치 보기" ) : QObject::tr( "세부 정보" ) );
                Body->addWidget( Detail, 0, Qt::AlignCenter );
                auto* Extra = label( V.path_ + ( Locked ? QString() : "\n" + V.error_ ), 12, T::Fg2 );
                Extra->setTextInteractionFlags( Qt::TextSelectableByMouse );
                Extra->setWordWrap( true );
                Extra->hide();
                Body->addWidget( Extra, 0, Qt::AlignCenter );
                Body->addStretch();
                connect( Detail, &Button::toggled, Extra, &QWidget::setVisible );
            }
            void SetCover( const QString&, const QImage& ) override {}

          protected:
            void hideEvent( QHideEvent* E ) override
            {
                if ( password_ )
                    password_->setText( {} );
                ErrorPage::hideEvent( E );
            }

          private:
            QLineEdit* password_ = nullptr;
        };
    }
    QWidget* startPage( ShelfPage* Page, const QList<FolderSuggestion>& Folders )
    {
        auto* Panel = new QWidget;
        background( Panel, T::Surface );
        auto* Root = column( 0, Panel );
        Root->setContentsMargins( 16, 16, 16, 16 );
        Root->addStretch();
        Root->addWidget( new Illustration, 0, Qt::AlignCenter );
        Root->addSpacing( 24 );
        auto* Head = label( QObject::tr( "책이 있는 폴더를 골라 주세요" ), 28, T::Fg, true );
        Head->setWordWrap( true );
        Head->setAlignment( Qt::AlignCenter );
        Head->setMinimumHeight( 36 );
        Root->addWidget( Head );
        Root->addSpacing( 8 );
        auto* Note =
            label( QObject::tr( "파일은 옮기거나 바꾸지 않습니다. 폴더를 지켜보다가 새 책이 생기면 책장에 꽂습니다." ), 15, T::Fg2 );
        Note->setAlignment( Qt::AlignCenter );
        Note->setWordWrap( true );
        Note->setMinimumHeight( 22 );
        Root->addWidget( Note );
        Root->addSpacing( 24 );
        auto* Table = new SuggestionTable( int( Folders.size() ), 2 );
        setupTable( Table, true );
        Table->setAccessibleName( QObject::tr( "책이 많은 폴더" ) );
        Table->setHorizontalHeaderLabels( { QObject::tr( "책이 많은 폴더" ), QObject::tr( "색인에서 찾음" ) } );
        Table->horizontalHeader()->setDefaultAlignment( Qt::AlignLeft | Qt::AlignVCenter );
        Table->horizontalHeaderItem( 1 )->setTextAlignment( Qt::AlignRight | Qt::AlignVCenter );
        Table->setItemDelegate( new SuggestionDelegate( Table ) );
        Table->verticalHeader()->hide();
        Table->verticalHeader()->setDefaultSectionSize( 56 );
        Table->horizontalHeader()->setFixedHeight( 32 );
        Table->horizontalHeader()->setSectionResizeMode( 0, QHeaderView::Stretch );
        Table->setColumnWidth( 1, 160 );
        Table->setShowGrid( false );
        Table->setSelectionMode( QAbstractItemView::NoSelection );
        Table->setEditTriggers( QAbstractItemView::NoEditTriggers );
        Table->setFixedHeight( 34 + 56 * qMin( 4, int( Folders.size() ) ) );
        Table->setMaximumWidth( 640 );
        Table->setMinimumWidth( 0 );
        auto* Wrap = row( 0 );
        Wrap->addStretch( 1 );
        Wrap->addWidget( Table, 640 );
        Wrap->addStretch( 1 );
        Root->addLayout( Wrap );
        Table->setVisible( !Folders.isEmpty() );
        for ( int I = 0; I < Folders.size(); ++I )
        {
            auto& F = Folders[I];
            auto* Path = new QTableWidgetItem( F.folder_.path_ );
            QStringList Names;
            if ( F.comics_ )
                Names << QObject::tr( "만화 %1개" ).arg( F.comics_ );
            if ( F.epubs_ )
                Names << QObject::tr( "전자책 %1개" ).arg( F.epubs_ );
            if ( F.pdfs_ )
                Names << QObject::tr( "PDF %1개" ).arg( F.pdfs_ );
            if ( F.subfolders_ )
                Names << QObject::tr( "하위 폴더 %1개" ).arg( F.subfolders_ );
            if ( !F.comics_ && !F.epubs_ && F.pdfs_ )
                Names << QObject::tr( "문서가 섞여 있음" );
            Path->setData( Qt::UserRole, Names.join( " · " ) );
            Path->setCheckState( F.comics_ || F.epubs_ ? Qt::Checked : Qt::Unchecked );
            Table->setItem( I, 0, Path );
            Table->setItem( I, 1, new QTableWidgetItem( sizeText( F.bytes_ ) ) );
        }
        Root->addSpacing( 24 );
        auto* Actions = new Flow( 8, 8 );
        Actions->setContentsMargins( 0, 0, 0, 0 );
        Actions->setLineAlignment( Qt::AlignHCenter );
        Root->addLayout( Actions );
        auto Selected = [Table, Folders] {
            QList<Folder> Value;
            for ( int I = 0; I < Folders.size(); ++I )
                if ( Table->item( I, 0 )->checkState() == Qt::Checked )
                    Value << Folders[I].folder_;
            return Value;
        };
        auto* Make = button( "", [Page, Selected] { emit Page->foldersRequested( Selected() ); }, Button::Primary );
        Make->setVisible( !Folders.isEmpty() );
        Actions->addWidget( Make );
        auto Update = [Make, Selected] {
            int N = int( Selected().size() );
            Make->setEnabled( N > 0 );
            Make->setText( QObject::tr( "고른 폴더 %1개로 책장 만들기" ).arg( N ) );
        };
        Update();
        QObject::connect( Table, &QTableWidget::cellClicked, Table, [Table]( int I, int ) { Table->Toggle( I ); } );
        QObject::connect( Table, &QTableWidget::itemChanged, Make, [Table, Update] {
            Table->viewport()->update();
            Update();
        } );
        Actions->addWidget( button(
            QObject::tr( "다른 폴더 고르기…" ), [Page] { emit Page->actionRequested( Action::AddFolder, {} ); }, Button::Normal,
            "folder" ) );
        Actions->addWidget( button(
            QObject::tr( "네트워크 폴더…" ), [Page] { emit Page->actionRequested( Action::AddNetworkFolder, {} ); },
            Button::Subtle ) );
        Root->addStretch();
        auto* Area = makeScrollArea( Panel );
        Area->setAccessibleName( QObject::tr( "책 폴더 고르기" ) );
        return Area;
    }
    ErrorPage* CreateErrorPage( QWidget* Parent, const QString& WorkId, const Volume& Value )
    {
        return new Failure( Parent, WorkId, Value );
    }
}
