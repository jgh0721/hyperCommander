#include "stdafx.h"
#include "bookWidgets.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmwidgets/Card.h>
#include <fmwidgets/Switch.h>
#include <fmwidgets/ContentDialog.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QTableWidget>
#include <QHeaderView>
#include <QComboBox>
#include <QLineEdit>
#include <QDir>
#include <QFileDialog>
#include <QSignalBlocker>
#include <QCheckBox>
#include <QStyledItemDelegate>

namespace hc::books::ui
{

    namespace
    {
        class FolderDelegate final : public QStyledItemDelegate
        {
          public:
            using QStyledItemDelegate::QStyledItemDelegate;
            void paint( QPainter* P, const QStyleOptionViewItem& O, const QModelIndex& I ) const override
            {
                bool Selected = O.state.testFlag( QStyle::State_Selected );
                auto R = O.rect;
                P->fillRect( R, color( Selected ? T::AccentSoft : T::Surface ) );
                if ( !I.column() )
                {
                    P->drawPixmap( R.left() + 16, R.top() + 12,
                                   symbol( I.data( Qt::UserRole ).toBool() ? "server" : "folder", T::Fg ) );
                    R.setLeft( R.left() + 24 );
                }
                line( *P, R.adjusted( 16, 0, -16, 0 ), I.data().toString(), I.column() == 1 || I.column() == 2 ? T::Fg2 : T::Fg, 15,
                      false, I.column() == 3 ? Qt::AlignRight : Qt::AlignLeft );
            }
        };
        class Options final : public SettingsPage
        {
          public:
            explicit Options( QWidget* Parent ) : SettingsPage( Parent )
            {
                setAccessibleName( QObject::tr( "서적" ) );
                auto* Content = new QWidget;
                background( Content, T::Win );
                column( 0, this )->addWidget( makeScrollArea( Content ) );
                auto* Root = column( 16, Content );
                Root->setContentsMargins( 32, 24, 32, 12 );
                auto* Title = column( 4 );
                Root->addLayout( Title );
                auto* Head = label( QObject::tr( "서적" ), 20, T::Fg, true );
                Head->setMinimumHeight( 28 );
                Title->addWidget( Head );
                Title->addWidget( label(
                    QObject::tr( "책장에 꽂을 폴더와 읽기 기본값을 정합니다. 모든 서적 워크스페이스가 같은 책장 자료를 씁니다." ), 12,
                    T::Fg2 ) );
                auto* Folders = card( Root, QObject::tr( "책 폴더" ), 8 );
                table_ = new QTableWidget( 0, 4 );
                setupTable( table_ );
                table_->setAccessibleName( QObject::tr( "책 폴더" ) );
                table_->setHorizontalHeaderLabels(
                    { QObject::tr( "폴더" ), QObject::tr( "꽂을 책" ), QObject::tr( "새 책 확인" ), QObject::tr( "작품" ) } );
                table_->horizontalHeader()->setDefaultAlignment( Qt::AlignLeft | Qt::AlignVCenter );
                table_->setItemDelegate( new FolderDelegate( table_ ) );
                table_->setEditTriggers( QAbstractItemView::NoEditTriggers );
                table_->setShowGrid( false );
                table_->setSelectionBehavior( QAbstractItemView::SelectRows );
                table_->setSelectionMode( QAbstractItemView::SingleSelection );
                table_->verticalHeader()->hide();
                table_->verticalHeader()->setDefaultSectionSize( 40 );
                table_->horizontalHeader()->setFixedHeight( 32 );
                table_->horizontalHeader()->setSectionResizeMode( 0, QHeaderView::Stretch );
                table_->setColumnWidth( 1, 208 );
                table_->setColumnWidth( 2, 168 );
                table_->setColumnWidth( 3, 88 );
                table_->horizontalHeaderItem( 3 )->setTextAlignment( Qt::AlignRight | Qt::AlignVCenter );
                table_->setFixedHeight( 154 );
                Folders->addWidget( table_ );
                auto* Actions = row( 8 );
                Folders->addLayout( Actions );
                Actions->addWidget( button( QObject::tr( "추가(&A)…" ), [this] { editFolder( -1 ); }, Button::Primary ) );
                edit_ = button( QObject::tr( "바꾸기(&E)…" ), [this] { editFolder( table_->currentRow() ); } );
                Actions->addWidget( edit_ );
                remove_ = button( QObject::tr( "빼기(&R)" ), [this] {
                    int I = table_->currentRow();
                    if ( I < 0 )
                        return;
                    settings_.folders_.removeAt( I );
                    populate( I );
                    emit edited();
                } );
                Actions->addWidget( remove_ );
                Actions->addStretch();
                status_ = label( "", 12, T::Fg2 );
                status_->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
                Actions->addWidget( status_, 1 );
                scan_ = button( QObject::tr( "지금 다시 읽기(&S)" ), [this] {
                    int I = table_->currentRow();
                    if ( I >= 0 )
                        emit requestSubmitted( Scan{ settings_.folders_.at( I ), false } );
                } );
                Actions->addWidget( scan_ );
                connect( table_, &QTableWidget::currentCellChanged, this, [this] { updateButtons(); } );
                connect( table_, &QTableWidget::cellDoubleClicked, this, [this]( int I, int ) { editFolder( I ); } );
                auto* Defaults = row( 16 );
                Root->addLayout( Defaults );
                auto* Shelf = card( Defaults, QObject::tr( "책장" ), 12 );
                auto* Reader = card( Defaults, QObject::tr( "읽기" ), 12 );
                view_ = choice( Shelf, QObject::tr( "처음 보기" ),
                                { QObject::tr( "표지" ), QObject::tr( "책등" ), QObject::tr( "목록" ) } );
                resume_ =
                    choice( Shelf, QObject::tr( "두 번 눌렀을 때" ), { QObject::tr( "이어 읽기" ), QObject::tr( "처음부터 읽기" ) } );
                days_ = choice( Shelf, QObject::tr( "새로 들어온 책으로 두는 기간" ), {} );
                for ( int Days : { 1, 3, 7, 14, 30, 60, 90 } )
                    days_->addItem( QObject::tr( "%1일" ).arg( Days ), Days );
                group_ = toggle( Shelf, QObject::tr( "시리즈로 묶기" ) );
                finish_ = choice( Reader, QObject::tr( "다 읽음으로 바꾸는 때" ),
                                  { QObject::tr( "마지막 쪽을 볼 때" ), QObject::tr( "마지막 쪽을 넘길 때" ) } );
                direction_ = choice( Reader, QObject::tr( "만화 읽는 방향" ),
                                     { QObject::tr( "책 정보를 따름" ), QObject::tr( "오른쪽부터" ), QObject::tr( "왼쪽부터" ) },
                                     QObject::tr( "책 정보에 없으면 오른쪽부터 읽습니다. 책마다 바꾼 방향은 그 책에 기억합니다." ) );
                ask_ = toggle( Reader, QObject::tr( "다 읽으면 다음 권 묻기" ) );
                Reader->addStretch();
                auto* Locations = card( Root, QObject::tr( "저장 위치와 기록" ), 12 );
                auto* Grid = new QGridLayout;
                Grid->setContentsMargins( 0, 0, 0, 0 );
                Grid->setHorizontalSpacing( 16 );
                Grid->setVerticalSpacing( 12 );
                Locations->addLayout( Grid );
                Grid->setColumnMinimumWidth( 0, 392 );
                Grid->setColumnStretch( 1, 1 );
                auto Location = [&]( int I, QString Name, QWidget* Action, QString Help ) {
                    auto* C = column( 4 );
                    Grid->addLayout( C, 0, I );
                    auto* R = row( 8 );
                    C->addLayout( R );
                    auto* Text = label( Name );
                    Text->setFixedWidth( 72 );
                    R->addWidget( Text );
                    auto* Path = new QLineEdit;
                    Path->setReadOnly( true );
                    Path->setAccessibleName( Name );
                    Path->setFont( face( 13 ) );
                    Path->setFixedHeight( 32 );
                    R->addWidget( Path, 1 );
                    R->addWidget( Action );
                    auto* Note = label( Help, 12, T::Fg2 );
                    C->addWidget( Note );
                    if ( I )
                        usage_ = Note;
                    return Path;
                };
                auto* Browse = button(
                    "",
                    [this] {
                        emit openFolderRequested( QDir::toNativeSeparators( QDir( paths_.configDirectory_ ).filePath( "meta" ) ) );
                    },
                    Button::Normal, "folder" );
                Browse->setFixedWidth( 32 );
                Browse->setAccessibleName( QObject::tr( "폴더 열기" ) );
                db_ = Location( 0, QObject::tr( "책장 정보" ), Browse,
                                QObject::tr( "책 목록, 내 책장, 별점, 읽던 위치. 책 파일에는 쓰지 않습니다." ) );
                covers_ = Location(
                    1, QObject::tr( "표지 그림" ),
                    button( QObject::tr( "비우기(&D)" ), [this] { emit requestSubmitted( Change{ ClearCovers{} } ); } ), "" );
                auto* Backup = column( 4 );
                Grid->addLayout( Backup, 1, 0 );
                auto* Buttons = row( 8 );
                Backup->addLayout( Buttons );
                Buttons->addWidget( label( QObject::tr( "백업" ) ), 1 );
                Buttons->addWidget( button( QObject::tr( "내보내기(&X)…" ), [this] {
                    QPointer<Options> Guard( this );
                    auto File =
                        QFileDialog::getSaveFileName( window(), QObject::tr( "책장 내보내기" ), "library.json", "JSON (*.json)" );
                    if ( Guard && !File.isEmpty() )
                        emit requestSubmitted( Change{ ExportLibrary{ File } } );
                } ) );
                Buttons->addWidget( button( QObject::tr( "가져오기(&I)…" ), [this] {
                    QPointer<Options> Guard( this );
                    auto File = QFileDialog::getOpenFileName( window(), QObject::tr( "책장 가져오기" ), {}, "JSON (*.json)" );
                    if ( Guard && !File.isEmpty() )
                        emit requestSubmitted( Change{ ImportLibrary{ File } } );
                } ) );
                Backup->addWidget( label( QObject::tr( "다른 PC로 옮길 때 씁니다. 표지 그림은 담지 않습니다." ), 12, T::Fg2 ) );
                auto* History = column( 4 );
                Grid->addLayout( History, 1, 1 );
                auto* Import = row( 8 );
                History->addLayout( Import );
                Import->addWidget( label( QObject::tr( "HyperViewer의 읽기 기록" ) ), 1 );
                Import->addWidget(
                    button( QObject::tr( "책장으로 옮기기(&M)" ), [this] { emit requestSubmitted( Change{ ImportHistory{} } ); } ) );
                History->addWidget(
                    label( QObject::tr( "지금까지 읽던 만화 쪽과 전자책 위치. 원래 기록은 남깁니다." ), 12, T::Fg2 ) );
                Root->addStretch();
                SetSettings( {}, {}, 0 );
            }
            void SetSettings( const Settings& Value, const Paths& Locations, qint64 CoverBytes ) override
            {
                QSignalBlocker Block( this );
                paths_ = Locations;
                settings_ = Value;
                populate( 0 );
                view_->setCurrentIndex( int( Value.initialView_ ) );
                resume_->setCurrentIndex( Value.resume_ ? 0 : 1 );
                if ( days_->findData( Value.newDays_ ) < 0 )
                    days_->addItem( QObject::tr( "%1일" ).arg( Value.newDays_ ), Value.newDays_ );
                days_->setCurrentIndex( days_->findData( Value.newDays_ ) );
                group_->setChecked( Value.grouped_ );
                direction_->setCurrentIndex( int( Value.direction_ ) );
                finish_->setCurrentIndex( Value.finishOnLastPage_ ? 0 : 1 );
                ask_->setChecked( Value.askNext_ );
                db_->setText( QDir::toNativeSeparators( QDir( Locations.configDirectory_ ).filePath( "meta/library.db" ) ) );
                db_->setCursorPosition( 0 );
                covers_->setText( QDir::toNativeSeparators( Locations.coverDirectory_ ) );
                covers_->setCursorPosition( 0 );
                SetCoverBytes( CoverBytes );
            }
            Settings Capture() const override
            {
                auto S = settings_;
                S.initialView_ = View( view_->currentIndex() );
                S.resume_ = resume_->currentIndex() == 0;
                S.newDays_ = days_->currentData().toInt();
                S.grouped_ = group_->isChecked();
                S.direction_ = Direction( direction_->currentIndex() );
                S.finishOnLastPage_ = finish_->currentIndex() == 0;
                S.askNext_ = ask_->isChecked();
                return S;
            }
            void SetScanStatus( const ScanStatus& S ) override
            {
                if ( box_ )
                {
                    box_->SetPreview( S );
                    return;
                }
                running_ = S.running_;
                updateButtons();
                auto Text = S.offline_            ? QObject::tr( "연결 안 됨" )
                            : !S.error_.isEmpty() ? S.error_
                            : S.running_          ? QObject::tr( "%1 / %2권" ).arg( S.processed_ ).arg( S.found_ )
                                                  : QString();
                status_->setText( Text );
                status_->setToolTip( Text );
            }
            void SetFolderCounts( const QHash<QString, int>& Counts ) override
            {
                counts_ = Counts;
                populate( table_->currentRow() );
            }
            void SetCoverBytes( qint64 Bytes ) override
            {
                usage_->setText( QObject::tr( "지금 %1. 비워도 책에서 다시 만듭니다." )
                                     .arg( Bytes == 0 ? QObject::tr( "0 B" ) : sizeText( Bytes ) ) );
            }

          private:
            QVBoxLayout* card( QBoxLayout* Parent, QString Title, int Gap )
            {
                auto* C = new fm::ui::Card( Title );
                Parent->addWidget( C );
                auto* Body = column( Gap, C );
                Body->setContentsMargins( 16, 16, 16, 16 );
                return Body;
            }
            QComboBox* choice( QVBoxLayout* Parent, QString Name, QStringList Items, QString Note = {} )
            {
                auto* C = column( 4 );
                Parent->addLayout( C );
                auto* R = row( 16 );
                C->addLayout( R );
                R->addWidget( label( Name ), 1 );
                auto* Box = new QComboBox;
                Box->setAccessibleName( Name );
                Box->addItems( Items );
                Box->setFixedSize( 208, 32 );
                R->addWidget( Box );
                connect( Box, &QComboBox::currentIndexChanged, this, &SettingsPage::edited );
                if ( !Note.isEmpty() )
                {
                    auto* Help = label( Note, 12, T::Fg2 );
                    Help->setWordWrap( true );
                    C->addWidget( Help );
                }
                return Box;
            }
            QCheckBox* toggle( QVBoxLayout* Parent, QString Name )
            {
                auto* R = row();
                Parent->addLayout( R );
                auto* Text = label( Name );
                Text->setMinimumHeight( 32 );
                R->addWidget( Text, 1 );
                auto* Switch = new fm::ui::Switch;
                Switch->setAccessibleName( Name );
                R->addWidget( Switch );
                connect( Switch, &QCheckBox::toggled, this, &SettingsPage::edited );
                return Switch;
            }
            void populate( int Selected )
            {
                table_->setRowCount( int( settings_.folders_.size() ) );
                for ( int I = 0; I < settings_.folders_.size(); ++I )
                {
                    auto& F = settings_.folders_.at( I );
                    bool Network = QDir::fromNativeSeparators( F.path_ ).startsWith( "//" );
                    QStringList Kinds;
                    for ( auto K : F.kinds_ )
                        Kinds << kindName( K );
                    auto* Path = new QTableWidgetItem( QDir::toNativeSeparators( F.path_ ) );
                    Path->setData( Qt::UserRole, Network );
                    Path->setToolTip( Path->text() );
                    table_->setItem( I, 0, Path );
                    table_->setItem( I, 1, new QTableWidgetItem( Kinds.join( " · " ) ) );
                    table_->setItem( I, 2,
                                     new QTableWidgetItem( !F.automatic_ ? QObject::tr( "수동" )
                                                           : Network     ? QObject::tr( "30분마다" )
                                                                         : QObject::tr( "바로" ) ) );
                    table_->setItem(
                        I, 3,
                        new QTableWidgetItem( counts_.contains( F.path_ ) ? QString::number( counts_[F.path_] ) : QString( "—" ) ) );
                }
                if ( table_->rowCount() )
                    table_->setCurrentCell( qBound( 0, Selected, table_->rowCount() - 1 ), 0 );
                updateButtons();
            }
            void updateButtons()
            {
                bool Any = table_->currentRow() >= 0;
                if ( ( !Any && ( edit_->hasFocus() || remove_->hasFocus() ) ) || ( ( !Any || running_ ) && scan_->hasFocus() ) )
                    table_->setFocus( Qt::OtherFocusReason );
                edit_->setEnabled( Any );
                remove_->setEnabled( Any );
                scan_->setEnabled( Any && !running_ );
            }
            void editFolder( int I )
            {
                box_ = CreateFolderDialog( this, settings_.folders_.value( I ), I >= 0 );
                connect( box_, &FolderDialog::previewRequested, this,
                         [this]( Folder F ) { emit requestSubmitted( Scan{ F, true } ); } );
                connect( box_, &FolderDialog::folderAccepted, this, [this, I]( Folder F ) {
                    if ( I >= 0 && I < settings_.folders_.size() )
                        settings_.folders_[I] = F;
                    else
                        settings_.folders_ << F;
                    populate( I < 0 ? int( settings_.folders_.size() - 1 ) : I );
                    emit edited();
                } );
                box_->open();
            }
            Settings settings_;
            Paths paths_;
            QHash<QString, int> counts_;
            QPointer<FolderDialog> box_;
            bool running_ = false;
            QTableWidget* table_;
            Button *edit_, *remove_, *scan_;
            QLineEdit *db_, *covers_;
            QLabel *usage_, *status_;
            QComboBox *view_, *resume_, *days_, *finish_, *direction_;
            QCheckBox *group_, *ask_;
        };
    }
    SettingsPage* CreateSettingsPage( QWidget* Parent )
    {
        return new Options( Parent );
    }
}
