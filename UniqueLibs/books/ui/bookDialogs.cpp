#include "stdafx.h"
#include "bookWidgets.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include "UniqueLibs/qtDialogFrame.hpp"
#ifdef DeleteFile
#undef DeleteFile
#endif
#include <QStyledItemDelegate>
#include <fmwidgets/DialogHeader.h>
#include <fmwidgets/DialogFooter.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCheckBox>
#include <QCompleter>
#include <QPlainTextEdit>
#include <QTextDocument>
#include <QFileInfo>
#include <QScreen>
#include <QShowEvent>
#include <tuple>
#include <QLineEdit>
#include <QRadioButton>
#include <QTableWidget>
#include <QHeaderView>
#include <QFileDialog>
#include <QDir>
#include <QRegularExpression>
#include <QSet>
#include <QDateTime>

namespace hc::books::ui
{

    namespace
    {
        class Badge final : public QWidget
        {
          public:
            Badge( QWidget* Parent, QString Symbol ) : QWidget( Parent ), symbol_( Symbol )
            {
                setFixedSize( 32, 32 );
                setAttribute( Qt::WA_TransparentForMouseEvents );
            }

          protected:
            void paintEvent( QPaintEvent* ) override
            {
                QPainter P( this );
                P.setRenderHint( QPainter::Antialiasing );
                P.setPen( Qt::NoPen );
                P.setBrush( color( T::AccentSoft ) );
                P.drawRoundedRect( rect(), 6, 6 );
                P.drawPixmap( 8, 8, symbol( symbol_, T::AccentFg ) );
            }

          private:
            QString symbol_;
        };
        class SeriesDelegate final : public QStyledItemDelegate
        {
          public:
            using QStyledItemDelegate::QStyledItemDelegate;
            void paint( QPainter* P, const QStyleOptionViewItem& O, const QModelIndex& Index ) const override
            {
                P->fillRect( O.rect, color( O.state.testFlag( QStyle::State_Selected ) ? T::AccentSoft : T::Surface ) );
                line( *P, O.rect.adjusted( 16, 0, -16, 0 ), Index.data().toString(), Index.column() == 2 ? T::Fg2 : T::Fg );
            }
            QWidget* createEditor( QWidget* Parent, const QStyleOptionViewItem&, const QModelIndex& ) const override
            {
                auto* Edit = new QLineEdit( Parent );
                Edit->setFixedSize( 64, 24 );
                Edit->setFont( face( 15 ) );
                Edit->setAutoFillBackground( true );
                themed( Edit, [Edit] {
                    Edit->setStyleSheet( "border:1px solid " + color( T::BtnLine ).name() +
                                         ";border-radius:6px;padding:0 7px;background:" + color( T::Field ).name() +
                                         ";color:" + color( T::Fg ).name() );
                } );
                return Edit;
            }
            void updateEditorGeometry( QWidget* Edit, const QStyleOptionViewItem& O, const QModelIndex& ) const override
            {
                Edit->move( O.rect.topLeft() + QPoint( 16, 4 ) );
            }
        };
        class Form
        {
          public:
            Form( QDialog* Box, QSize Size, QString Title, QString Note, fm::ui::glyph::Glyph Glyph, QString Primary,
                  QString Picture = {} )
            {
                Box->setWindowTitle( Title );
                Box->setFixedSize( Size );
                Box->setAttribute( Qt::WA_DeleteOnClose );
                auto* Root = column( 0, Box );
                auto* Header = new fm::ui::DialogHeader;
                Header->setTitle( Title );
                Header->setSubtitle( Note );
                Header->setGlyph( Glyph );
                hc::ui::PlaceHeaderBand( Box, Header, true, false )->setFixedHeight( 76 );
                if ( Picture.isEmpty() )
                {
                    if ( Glyph == fm::ui::glyph::Folder )
                        Picture = "folder";
                    else if ( Glyph == fm::ui::glyph::List )
                        Picture = "shelf";
                    else if ( Glyph == fm::ui::glyph::Numbering )
                        Picture = "comic";
                }
                if ( !Picture.isEmpty() )
                    new Badge( Header, Picture );
                body_ = column( 16 );
                body_->setContentsMargins( 16, 16, 16, 16 );
                body_->setAlignment( Qt::AlignTop );
                Root->addLayout( body_, 1 );
                auto* Footer = new fm::ui::DialogFooter;
                Footer->setFixedHeight( 64 );
                auto* Actions = row( 8, Footer );
                Actions->setContentsMargins( 16, 16, 16, 16 );
                note_ = label( "", 15, T::Fg2 );
                Actions->addWidget( note_, 1 );
                Actions->addWidget( button( QObject::tr( "취소(&C)" ), [Box] { Box->reject(); } ) );
                submit_ = button( Primary, [Box] { Box->accept(); }, Button::Primary );
                submit_->setDefault( true );
                submit_->setObjectName( "bookAccept" );
                Actions->addWidget( submit_ );
                Root->addWidget( Footer );
            }
            QHBoxLayout* Field( QString Name, bool Top = false )
            {
                auto* R = row( 16 );
                auto* Text = label( Name, 15, T::Fg2 );
                Text->setFixedWidth( 128 );
                Text->setMinimumHeight( Top ? 20 : 32 );
                R->addWidget( Text, 0, Top ? Qt::AlignTop : Qt::AlignVCenter );
                body_->addLayout( R );
                return R;
            }
            QLineEdit* Input( QString Name, QString Value )
            {
                auto* Edit = new QLineEdit( Value );
                Edit->setAccessibleName( Name );
                Edit->setFixedHeight( 32 );
                Field( Name )->addWidget( Edit, 1 );
                return Edit;
            }
            void RequireName( QLineEdit* Edit )
            {
                Edit->setFocus( Qt::OtherFocusReason );
                Edit->selectAll();
                auto Update = [B = submit_, Edit] { B->setEnabled( !Edit->text().trimmed().isEmpty() ); };
                QObject::connect( Edit, &QLineEdit::textChanged, submit_, Update );
                Update();
            }
            Button* submit_;
            QLabel* note_;
            QVBoxLayout* body_;
        };
        QStringList genres( const QStringList& Input )
        {
            QStringList Result;
            for ( const auto& Item : Input )
            {
                const auto Name = Item.trimmed();
                if ( !Name.isEmpty() && !Result.contains( Name, Qt::CaseInsensitive ) )
                    Result.append( Name );
            }
            return Result;
        }
        class GenreCompleter final : public QCompleter
        {
          public:
            explicit GenreCompleter( QLineEdit* Edit, const QStringList& Known ) : QCompleter( genres( Known ), Edit ), edit_( Edit )
            {
                setCaseSensitivity( Qt::CaseInsensitive );
            }
            QStringList splitPath( const QString& Input ) const override
            {
                return { Input.left( edit_->cursorPosition() ).section( ',', -1 ).trimmed() };
            }
            QString pathFromIndex( const QModelIndex& Index ) const override
            {
                const auto Text = edit_->text();
                const auto Pos = edit_->cursorPosition();
                const auto Start = Text.left( Pos ).lastIndexOf( ',' ) + 1;
                const auto End = Text.indexOf( ',', Pos );
                const auto Prefix = Start ? Text.left( Start ) + " " : QString();
                return Prefix + QCompleter::pathFromIndex( Index ) + ( End < 0 ? QString() : Text.mid( End ) );
            }

          private:
            QLineEdit* edit_;
        };

        class MetadataBox final : public MetadataDialog
        {
          public:
            MetadataBox( QWidget* Parent, const Volume& Part, const QStringList& Known )
                : MetadataDialog( Parent ), id_( Part.id_ ), original_( Part.metadata_ ), file_( QFileInfo( Part.path_ ).fileName() )
            {
                Form F( this, { 720, 560 }, QObject::tr( "책 정보 편집" ), QObject::tr( "책 파일은 바꾸지 않고 책장에만 저장합니다" ),
                        fm::ui::glyph::List, QObject::tr( "저장(&S)" ), kindSymbol( Part.kind_ ) );
                submit_ = F.submit_;
                fileLabel_ = F.note_;
                fileLabel_->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
                fileLabel_->setToolTip( Part.path_ );
                fileLabel_->setAccessibleName( file_ );
                title_ = F.Input( QObject::tr( "제목" ), original_.title_ );
                auto Pair = [&]( QString First, QString Left, QString Second, QString Right, QLineEdit*& A, QLineEdit*& B ) {
                    auto* Line = F.Field( First );
                    A = new QLineEdit( Left );
                    B = new QLineEdit( Right );
                    A->setAccessibleName( First );
                    B->setAccessibleName( Second );
                    A->setFixedHeight( 32 );
                    B->setFixedSize( 112, 32 );
                    Line->addWidget( A, 1 );
                    auto* Caption = label( Second, 15, T::Fg2 );
                    Caption->setFixedWidth( 64 );
                    Line->addWidget( Caption );
                    Line->addWidget( B );
                };
                Pair( QObject::tr( "시리즈" ), original_.series_, QObject::tr( "권" ), original_.number_, series_, number_ );
                author_ = F.Input( QObject::tr( "작가" ), original_.author_ );
                Pair( QObject::tr( "출판사" ), original_.publisher_, QObject::tr( "나온 해" ),
                      original_.year_ ? QString::number( original_.year_ ) : QString(), publisher_, year_ );
                genres_ = F.Input( QObject::tr( "장르" ), original_.genres_.join( ", " ) );
                genres_->setPlaceholderText( QObject::tr( "여러 장르는 쉼표로 구분합니다" ) );
                if ( !Known.isEmpty() )
                    genres_->setCompleter( new GenreCompleter( genres_, Known ) );
                summary_ = new QPlainTextEdit( original_.summary_ );
                summary_->setAccessibleName( QObject::tr( "소개" ) );
                summary_->setFixedHeight( 112 );
                summary_->document()->setDocumentMargin( 9 );
                themed( summary_, [Edit = summary_] {
                    Edit->setStyleSheet(
                        QString( "QPlainTextEdit {border:1px solid %1;border-radius:6px;background:%2;}"
                                 "QPlainTextEdit:focus {border-bottom:2px solid %3;}" )
                            .arg( color( T::BtnLine ).name(), color( T::Field ).name(), color( T::Accent ).name() ) );
                } );
                summary_->setTabChangesFocus( true );
                F.Field( summary_->accessibleName(), true )->addWidget( summary_, 1 );
                error_ = label( "", 15, T::Danger );
                error_->setFixedHeight( 20 );
                F.Field( "", true )->addWidget( error_, 1 );
                initial_ = value();
                for ( auto* Edit : { title_, series_, number_, author_, publisher_, year_, genres_ } )
                    connect( Edit, &QLineEdit::textChanged, this, &MetadataBox::validate );
                connect( summary_, &QPlainTextEdit::textChanged, this, &MetadataBox::validate );
                connect( this, &QDialog::accepted, this, [this] {
                    auto Edited = value();
                    // 편집하지 않은 원문의 공백과 줄바꿈은 직접 고친 값으로 기록하지 않는다.
                    for ( auto Field : { &Metadata::title_, &Metadata::series_, &Metadata::number_, &Metadata::author_,
                                         &Metadata::publisher_, &Metadata::summary_ } )
                        if ( Edited.*Field == initial_.*Field )
                            Edited.*Field = original_.*Field;
                    emit changeRequested( EditMetadata{ id_, Edited } );
                } );
                validate();
                title_->setFocus( Qt::OtherFocusReason );
                title_->selectAll();
            }
            void accept() override
            {
                if ( submit_->isEnabled() )
                    MetadataDialog::accept();
            }

          protected:
            void showEvent( QShowEvent* E ) override
            {
                MetadataDialog::showEvent( E );
                fileLabel_->setText( fileLabel_->fontMetrics().elidedText( file_, Qt::ElideMiddle, fileLabel_->width() ) );
                if ( auto* Parent = parentWidget() )
                {
                    const auto Window = Parent->window();
                    const auto Center = Window->mapToGlobal( Window->rect().center() );
                    const auto Screen = Window->screen()->availableGeometry();
                    QRect Frame = frameGeometry();
                    Frame.moveCenter( Center );
                    Frame.moveLeft(
                        qBound( Screen.left(), Frame.left(), qMax( Screen.left(), Screen.right() + 1 - Frame.width() ) ) );
                    Frame.moveTop( qBound( Screen.top(), Frame.top(), qMax( Screen.top(), Screen.bottom() + 1 - Frame.height() ) ) );
                    move( Frame.topLeft() );
                }
            }

          private:
            Metadata value() const
            {
                Metadata M = original_;
                M.title_ = title_->text().trimmed();
                M.series_ = series_->text().trimmed();
                M.number_ = number_->text().trimmed();
                M.author_ = author_->text().trimmed();
                M.publisher_ = publisher_->text().trimmed();
                M.year_ = year_->text().trimmed().toInt();
                M.genres_ = genres( genres_->text().split( ',' ) );
                M.summary_ = summary_->toPlainText();
                return M;
            }
            void validate()
            {
                const auto Current = value();
                const auto Year = year_->text().trimmed();
                static const QRegularExpression Digits( "^[0-9]{1,4}$" );
                QString Reason;
                if ( Current.title_.isEmpty() )
                    Reason = QObject::tr( "제목을 입력해 주세요." );
                else if ( !Year.isEmpty() && ( !Digits.match( Year ).hasMatch() || Current.year_ < 1 ) )
                    Reason = QObject::tr( "나온 해를 비우거나 1부터 9999까지의 숫자를 입력해 주세요." );
                error_->setText( Reason );
                auto Fields = []( const Metadata& M ) {
                    return std::tie( M.title_, M.series_, M.number_, M.author_, M.publisher_, M.year_, M.genres_, M.summary_ );
                };
                submit_->setEnabled( Reason.isEmpty() && Fields( Current ) != Fields( initial_ ) );
            }

            QString id_;
            Metadata original_, initial_;
            QString file_;
            QLineEdit *title_, *series_, *number_, *author_, *publisher_, *year_, *genres_;
            QPlainTextEdit* summary_;
            Button* submit_;
            QLabel *fileLabel_, *error_;
        };

        class FolderBox final : public FolderDialog
        {
          public:
            FolderBox( QWidget* Parent, const Folder& Initial, bool Editing ) : FolderDialog( Parent )
            {
                Form F( this, { 720, 480 }, Editing ? QObject::tr( "책 폴더 바꾸기" ) : QObject::tr( "책 폴더 추가" ),
                        QObject::tr( "이 폴더에 있는 책을 책장에 꽂습니다" ), fm::ui::glyph::Folder,
                        Editing ? QObject::tr( "적용(&A)" ) : QObject::tr( "추가(&A)" ) );
                setAttribute( Qt::WA_DeleteOnClose, Parent != nullptr );
                submit_ = F.submit_;
                auto* Path = F.Field( QObject::tr( "폴더" ) );
                Path->setSpacing( 8 );
                Path->insertSpacerItem( 1, new QSpacerItem( 8, 0 ) );
                path_ = new QLineEdit( Initial.path_ );
                path_->setFixedHeight( 32 );
                path_->setAccessibleName( QObject::tr( "폴더" ) );
                path_->setObjectName( "bookFolderPath" );
                Path->addWidget( path_, 1 );
                Path->addWidget( button( QObject::tr( "찾아보기…" ), [this] {
                    QPointer<QLineEdit> Path( path_ );
                    auto Folder = QFileDialog::getExistingDirectory( window(), QObject::tr( "책 폴더" ) );
                    if ( Path && !Folder.isEmpty() )
                        Path->setText( QDir::toNativeSeparators( Folder ) );
                } ) );
                auto* Kinds = column( 8 );
                F.Field( QObject::tr( "꽂을 책" ), true )->addLayout( Kinds, 1 );
                auto* Checks = row( 24 );
                Kinds->addLayout( Checks );
                for ( auto K : { Kind::Comic, Kind::Webtoon, Kind::Epub, Kind::Pdf } )
                {
                    auto* C = new QCheckBox( kindName( K ) );
                    C->setChecked( Initial.kinds_.contains( K ) );
                    kinds_.append( C );
                    C->setFixedHeight( 20 );
                    Checks->addWidget( C );
                    connect( C, &QCheckBox::toggled, this, [this] { changed(); } );
                }
                Checks->addStretch();
                Kinds->addWidget( label( QObject::tr( "PDF는 책이 아닌 문서도 많아 처음에는 꺼져 있습니다." ), 12, T::Fg2 ) );
                exclude_ = F.Input( QObject::tr( "뺄 폴더" ), Initial.exclusions_.join( "; " ) );
                exclude_->setPlaceholderText( QObject::tr( "예: 임시; 스캔 원본" ) );
                auto* New = column( 8 );
                F.Field( QObject::tr( "새 책" ), true )->addLayout( New, 1 );
                recursive_ = new QCheckBox( QObject::tr( "하위 폴더까지 찾기" ) );
                automatic_ = new QCheckBox( QObject::tr( "새 책이 생기면 저절로 꽂기" ) );
                recursive_->setChecked( Initial.recursive_ );
                automatic_->setChecked( Initial.automatic_ );
                recursive_->setFixedHeight( 20 );
                automatic_->setFixedHeight( 20 );
                New->addWidget( recursive_ );
                New->addWidget( automatic_ );
                auto* Advice = label(
                    QObject::tr( "네트워크 폴더는 색인기가 지켜볼 수 없어 30분마다, 그리고 책장을 열 때 확인합니다." ), 12, T::Fg2 );
                Advice->setWordWrap( true );
                New->addWidget( Advice );
                preview_ = label( "" );
                preview_->setWordWrap( true );
                F.Field( QObject::tr( "미리 보기" ) )->addWidget( preview_, 1 );
                timer_.setSingleShot( true );
                connect( &timer_, &QTimer::timeout, this, [this] { emit previewRequested( value() ); } );
                connect( path_, &QLineEdit::textChanged, this, [this] { changed(); } );
                connect( exclude_, &QLineEdit::textChanged, this, [this] { changed(); } );
                connect( recursive_, &QCheckBox::toggled, this, [this] { changed(); } );
                connect( this, &QDialog::accepted, this, [this] {
                    timer_.stop();
                    emit folderAccepted( value() );
                } );
                connect( this, &QDialog::rejected, this, [this] { timer_.stop(); } );
                changed();
                if ( submit_->isEnabled() )
                    submit_->setFocus( Qt::OtherFocusReason );
                else
                    path_->setFocus( Qt::OtherFocusReason );
            }
            void SetPreview( const ScanStatus& Status ) override
            {
                if ( QDir::fromNativeSeparators( Status.folder_ )
                             .compare( QDir::fromNativeSeparators( value().path_ ), Qt::CaseInsensitive ) != 0 ||
                     timer_.isActive() )
                    return;
                QStringList Results;
                for ( int I = 0; I < 4; ++I )
                {
                    int Count = Status.counts_.value( Kind( I ) );
                    if ( Count )
                        Results << QObject::tr( "%1 %2개" ).arg( kindName( Kind( I ) ) ).arg( Count );
                }
                preview_->setText( Status.offline_            ? QObject::tr( "연결 안 됨" )
                                   : !Status.error_.isEmpty() ? Status.error_
                                   : Status.running_          ? QObject::tr( "읽는 중…" )
                                   : Results.isEmpty()        ? QObject::tr( "찾은 책이 없습니다" )
                                                              : QObject::tr( "%1를 찾았습니다" ).arg( Results.join( " · " ) ) );
            }

          private:
            Folder value() const
            {
                Folder F;
                F.path_ = path_->text().trimmed();
                F.kinds_.clear();
                for ( int I = 0; I < kinds_.size(); ++I )
                    if ( kinds_[I]->isChecked() )
                        F.kinds_ << Kind( I );
                for ( auto& Name : exclude_->text().split( ';', Qt::SkipEmptyParts ) )
                    if ( !Name.trimmed().isEmpty() )
                        F.exclusions_ << Name.trimmed();
                F.recursive_ = recursive_->isChecked();
                F.automatic_ = automatic_->isChecked();
                return F;
            }
            void changed()
            {
                auto F = value();
                timer_.stop();
                bool Ready = QDir::isAbsolutePath( F.path_ ) && !F.kinds_.isEmpty();
                submit_->setEnabled( Ready );
                preview_->setText( Ready ? QObject::tr( "읽는 중…" ) : "" );
                if ( Ready )
                    timer_.start( 300 );
            }
            QLineEdit *path_, *exclude_;
            QCheckBox *recursive_, *automatic_;
            QList<QCheckBox*> kinds_;
            QTimer timer_;
            Button* submit_;
            QLabel* preview_;
        };
    }
    MetadataDialog* CreateMetadataDialog( QWidget* Parent, const Volume& Part, const QStringList& KnownGenres )
    {
        auto* Box = new MetadataBox( Parent ? Parent->window() : nullptr, Part, KnownGenres );
        trackPopup( Parent, Box );
        return Box;
    }

    FolderDialog* CreateFolderDialog( QWidget* Parent, const Folder& Initial, bool Editing )
    {
        auto* Box = new FolderBox( Parent ? Parent->window() : nullptr, Initial, Editing );
        trackPopup( Parent, Box );
        return Box;
    }

    static void dismissToast( QWidget* Box )
    {
        setBookVisible( Box, false, Box->parentWidget() );
        Box->setObjectName( {} );
        Box->deleteLater();
    }
    void toast( BookPage* Page, const QString& Message, Handler Undo )
    {
        if ( auto* Old = Page->findChild<QWidget*>( "bookToast" ) )
            dismissToast( Old );
        auto* Box = new QWidget( Page );
        Box->setObjectName( "bookToast" );
        Box->setAccessibleName( Message );
        themed( Box, [Box] { Box->setStyleSheet( "#bookToast {background:" + color( T::Fg ).name() + "; border-radius:8px;}" ); } );
        auto* R = row( 16, Box );
        R->setContentsMargins( 16, 4, 16, 4 );
        auto* Text = label( Message, 15, T::Surface );
        Text->setWordWrap( true );
        R->addWidget( Text );
        auto* B = button(
            QObject::tr( "되돌리기" ),
            [Undo, Box] {
                dismissToast( Box );
                Undo();
            },
            Button::Subtle );
        themed( B, [B] { B->setStyleSheet( "color:" + color( T::Surface ).name() + ";text-decoration:underline;" ); } );
        R->addWidget( B );
        Box->setMaximumWidth( qMax( 220, Page->width() - 16 ) );
        Box->adjustSize();
        Box->move( ( Page->width() - Box->width() ) / 2, qMax( 0, Page->height() - 88 - Box->height() ) );
        Box->show();
        Box->raise();
        auto* Timer = new QTimer( Box );
        Timer->setSingleShot( true );
        QObject::connect( Timer, &QTimer::timeout, Box, [Box] { dismissToast( Box ); } );
        Timer->start( 9000 );
    }
    static QDialog* bookDialog( BookPage* Page )
    {
        auto* Box = new QDialog( Page->window() );
        trackPopup( Page, Box );
        return Box;
    }
    void shelfName( BookPage* Page, const Shelf& Value, const QString& WorkId )
    {
        auto* Box = bookDialog( Page );
        Form F( Box, { 480, 224 }, Value.id_.isEmpty() ? QObject::tr( "새 책장 만들기" ) : QObject::tr( "책장 이름 바꾸기" ),
                QObject::tr( "내 책장" ), fm::ui::glyph::List, QObject::tr( "저장(&S)" ) );
        auto* Edit = F.Input( QObject::tr( "이름" ), Value.name_ );
        F.RequireName( Edit );
        QObject::connect( Box, &QDialog::accepted, Page, [Page, Value, WorkId, Edit] {
            auto S = Value;
            S.name_ = Edit->text().trimmed();
            if ( !WorkId.isEmpty() )
                S.workIds_ << WorkId;
            emit Page->changeRequested( S );
        } );
        Box->open();
    }
    void removeShelf( BookPage* Page, const Shelf& Value, Handler After )
    {
        auto* Box = bookDialog( Page );
        Form F( Box, { 480, 224 }, QObject::tr( "책장 지우기" ), QObject::tr( "책 파일은 그대로 둡니다." ), fm::ui::glyph::Trash,
                QObject::tr( "지우기(&D)" ) );
        F.body_->addWidget( label( QObject::tr( "‘%1’ 책장을 지우시겠습니까?" ).arg( Value.name_ ) ) );
        QObject::connect( Box, &QDialog::accepted, Page, [Page, Value, After] {
            QPointer<BookPage> Guard( Page );
            After();
            if ( Guard )
                emit Guard->changeRequested( RemoveShelf{ Value.id_ } );
        } );
        Box->open();
    }
    QDialog* saveShelf( BookPage* Page, const Listing& Value, Covers* Cache )
    {
        auto* Box = bookDialog( Page );
        Form F( Box, { 640, 472 }, QObject::tr( "책장으로 저장" ), QObject::tr( "지금 건 필터를 왼쪽 ‘내 책장’에 남깁니다" ),
                fm::ui::glyph::List, QObject::tr( "저장(&S)" ) );
        QStringList Names;
        for ( auto& Key : filterKeys() )
            for ( auto& Code : Value.query_.filters_.value( Key ) )
                Names << filterText( Key, Code );
        if ( !Value.query_.text_.isEmpty() )
            Names << Value.query_.text_;
        auto* Edit = F.Input( QObject::tr( "이름" ), Names.join( " · " ) );
        F.RequireName( Edit );
        auto* Conditions = new Flow( 8, 4 );
        Conditions->setContentsMargins( 0, 4, 0, 4 );
        F.Field( QObject::tr( "조건" ) )->addLayout( Conditions, 1 );
        for ( auto& Text : conditions( Value.query_ ) )
        {
            auto* Tag = label( Text, 12, T::Fg2 );
            Tag->setFixedHeight( 24 );
            themed( Tag, [Tag] {
                Tag->setStyleSheet( "border: 1px solid " + color( T::Line ).name() +
                                    ";border-radius:6px;padding:0 8px;background:" + color( T::Surface ).name() );
            } );
            Conditions->addWidget( Tag );
        }
        auto* Methods = column( 0 );
        F.Field( QObject::tr( "담는 방법" ), true )->addLayout( Methods, 1 );
        auto* Auto = new QRadioButton( QObject::tr( "조건에 맞는 책을 저절로 담기" ) );
        Auto->setChecked( true );
        Auto->setFixedHeight( 20 );
        Methods->addWidget( Auto );
        auto* Help = label( QObject::tr( "새 책이 들어오거나 다 읽으면 책장이 저절로 바뀝니다." ), 12, T::Fg2 );
        Help->setFixedHeight( 16 );
        Help->setIndent( 24 );
        Methods->addWidget( Help );
        Methods->addSpacing( 12 );
        auto* Fixed = new QRadioButton( QObject::tr( "지금 찾은 %1작품만 담기" ).arg( Value.works_.size() ) );
        Fixed->setFixedHeight( 20 );
        Methods->addWidget( Fixed );
        auto* Manual = label( QObject::tr( "그 뒤에는 직접 넣고 뺍니다." ), 12, T::Fg2 );
        Manual->setFixedHeight( 16 );
        Manual->setIndent( 24 );
        Methods->addWidget( Manual );
        auto* Preview = F.Field( QObject::tr( "미리 보기" ), true );
        auto* Images = row( 16 );
        Preview->addLayout( Images );
        for ( auto& W : Value.works_.mid( 0, 4 ) )
            if ( int V = current( W ); V >= 0 )
            {
                auto* Picture = new QWidget;
                Picture->setFixedSize( 64, 91 );
                auto* Art = new CoverWidget( Cache, W, V, { 64, 91 } );
                Art->setParent( Picture );
                Art->move( -Art->contentsRect().topLeft() );
                Images->addWidget( Picture );
            }
        Preview->addWidget( label( QObject::tr( "%1작품" ).arg( Value.works_.size() ), 15, T::Fg2 ) );
        Preview->addStretch();
        QObject::connect( Box, &QDialog::accepted, Page, [Page, Value, Edit, Auto] {
            Shelf S;
            S.name_ = Edit->text().trimmed();
            S.smart_ = Auto->isChecked();
            if ( S.smart_ )
                S.query_ = Value.query_;
            else
                for ( auto& W : Value.works_ )
                    S.workIds_ << W.id_;
            emit Page->changeRequested( S );
        } );
        Box->open();
        return Box;
    }
    void seriesFix( BookPage* Page, const Work& Book )
    {
        auto* Box = bookDialog( Page );
        Form F( Box, { 720, 472 }, QObject::tr( "시리즈 고치기" ),
                QObject::tr( "파일 이름으로 묶은 결과가 다를 때 바로잡습니다. 파일 이름은 바뀌지 않습니다" ),
                fm::ui::glyph::Numbering, QObject::tr( "적용(&A)" ) );
        auto* Name = F.Input( QObject::tr( "시리즈 이름" ), Book.metadata_.title_ );
        F.RequireName( Name );
        auto* Table = new QTableWidget( int( Book.volumes_.size() ), 3 );
        setupTable( Table );
        Table->setItemDelegate( new SeriesDelegate( Table ) );
        Table->setHorizontalHeaderLabels( { QObject::tr( "파일" ), QObject::tr( "권" ), QObject::tr( "찾은 근거" ) } );
        Table->horizontalHeader()->setDefaultAlignment( Qt::AlignLeft | Qt::AlignVCenter );
        Table->setAccessibleName( QObject::tr( "시리즈 권 번호" ) );
        Table->verticalHeader()->hide();
        Table->verticalHeader()->setMinimumSectionSize( 32 );
        Table->verticalHeader()->setDefaultSectionSize( 32 );
        Table->horizontalHeader()->setSectionResizeMode( 0, QHeaderView::Stretch );
        Table->horizontalHeader()->setFixedHeight( 32 );
        Table->setColumnWidth( 1, 96 );
        Table->setColumnWidth( 2, 200 );
        Table->setShowGrid( false );
        Table->setSelectionBehavior( QAbstractItemView::SelectRows );
        Table->setFixedHeight( 34 + qMin( 5, int( Book.volumes_.size() ) ) * 32 );
        F.body_->addWidget( Table );
        for ( int I = 0; I < Book.volumes_.size(); ++I )
        {
            const auto& V = Book.volumes_[I];
            auto* File = new QTableWidgetItem( QFileInfo( V.path_ ).fileName() );
            File->setFlags( File->flags() & ~Qt::ItemIsEditable );
            Table->setItem( I, 0, File );
            Table->setItem( I, 1, new QTableWidgetItem( V.metadata_.number_ ) );
            auto* Source = new QTableWidgetItem( V.numberSource_ );
            Source->setFlags( File->flags() );
            Table->setItem( I, 2, Source );
        }
        auto* Gaps = label( "" );
        Gaps->setFixedHeight( 46 );
        themed( Gaps, [Gaps] {
            Gaps->setStyleSheet( "border:1px solid " + color( T::Line ).name() +
                                 ";border-radius:8px;padding:0 16px 0 48px;background:" + color( T::Surface ).name() );
        } );
        auto* Info = new QLabel( Gaps );
        Info->setStyleSheet( "border:none;padding:0;background:transparent;" );
        Info->setGeometry( 16, 15, 16, 16 );
        setSymbol( Info, "info", T::Fg2 );
        F.body_->addWidget( Gaps );
        auto Update = [Gaps, Table] {
            QSet<int> Found;
            int Max = 0;
            for ( int I = 0; I < Table->rowCount(); ++I )
            {
                int N = Table->item( I, 1 )->text().toInt();
                if ( N > 0 && N <= 10000 )
                {
                    Found.insert( N );
                    Max = qMax( Max, N );
                }
            }
            QStringList Missing;
            for ( int I = 1; I < Max && Missing.size() < 10; ++I )
                if ( !Found.contains( I ) )
                    Missing << QString::number( I );
            Gaps->setVisible( !Missing.isEmpty() );
            Gaps->setText(
                QObject::tr( "%1권을 책 폴더에서 찾지 못했습니다. 책장에는 빈자리로 표시합니다." ).arg( Missing.join( ", " ) ) );
        };
        Update();
        QObject::connect( Table, &QTableWidget::cellChanged, Box, Update );
        F.note_->setText( QObject::tr( "%1개 파일" ).arg( Book.volumes_.size() ) );
        QObject::connect( Box, &QDialog::accepted, Page, [Page, Book, Name, Table] {
            FixSeries Fix;
            Fix.series_ = Name->text().trimmed();
            for ( int I = 0; I < Book.volumes_.size(); ++I )
                Fix.numbersByVolume_.insert( Book.volumes_[I].id_, Table->item( I, 1 )->text().trimmed() );
            emit Page->changeRequested( Fix );
        } );
        Box->open();
    }
    // 변경과 되돌리기 모두 코어가 최신 책장에 적용할 작품 ID만 전달한다.
    void membership( BookPage* Page, Shelf Value, const QString& Id, bool Add )
    {
        if ( Value.smart_ || Value.workIds_.contains( Id ) == Add )
            return;
        ShelfItems Command{ Value.id_, {}, {} };
        ( Add ? Command.add_ : Command.remove_ ).append( Id );
        toast( Page, ( Add ? QObject::tr( "‘%1’ 책장에 넣었습니다." ) : QObject::tr( "‘%1’ 책장에서 뺐습니다." ) ).arg( Value.name_ ),
               [Page, Command] { emit Page->changeRequested( ShelfItems{ Command.shelfId_, Command.remove_, Command.add_ } ); } );
        emit Page->changeRequested( Command );
    }
    Menu* putMenu( BookPage* Page, const Work& Book, const QList<Shelf>& Shelves, Menu* Parent )
    {
        auto* M = popup( Parent ? static_cast<QWidget*>( Parent ) : Page, 240 );
        if ( Parent )
        {
            M->setAttribute( Qt::WA_DeleteOnClose, false );
            M->setIcon( symbol( "shelf" ) );
            M->setTitle( QObject::tr( "책장에 넣기" ) );
            Parent->addMenu( M );
        }
        for ( auto S : Shelves )
            if ( !S.smart_ )
            {
                auto* A = M->addPersistentCheck( S.name_ + ( Parent ? QString() : "\t" + QString::number( S.workIds_.size() ) ),
                                                 S.workIds_.contains( Book.id_ ) );
                A->setProperty( "bookMulti", true );
                QObject::connect( A, &QAction::triggered, Page, [Page, S, Id = Book.id_]( bool Add ) mutable {
                    membership( Page, S, Id, Add );
                    if ( Add )
                        S.workIds_.append( Id );
                    else
                        S.workIds_.removeAll( Id );
                } );
            }
        M->addSeparator();
        M->addAction( symbol( "plus" ), Parent ? QObject::tr( "새 책장…" ) : QObject::tr( "새 책장 만들기" ), Page,
                      [Page, Id = Book.id_] { shelfName( Page, {}, Id ); } );
        return M;
    }
    void bookMenu( BookPage* Page, const Work& Book, int Index, const QList<Shelf>& Shelves, QPoint At, bool Grouped )
    {
        if ( Index < 0 || Index >= Book.volumes_.size() )
            return;
        auto* M = popup( Page, 296 );
        auto V = Book.volumes_[Index];
        auto Target = Selection{ Book.id_, V.id_ };
        auto Act = [&]( QString Text, QString Icon, Action Command ) {
            auto* A = M->addAction( Text, Page, [Page, Target, Command] { emit Page->actionRequested( Command, Target ); } );
            if ( !Icon.isEmpty() )
                A->setIcon( symbol( Icon ) );
            return A;
        };
        Act( resume( Book, V ) + "\tEnter", "book", Action::Resume )->setEnabled( V.availability_ != Availability::Offline );
        Act( QObject::tr( "따로 보기\tF3" ), "win", Action::Separate );
        Act( QObject::tr( "책이 있는 폴더 열기" ), "folder", Action::OpenFolder );
        M->addSeparator();
        putMenu( Page, Book, Shelves, M );
        auto* States = M->addMenu( symbol( "okc" ), QObject::tr( "읽기 상태" ) );
        for ( auto S : { ReadState::Unread, ReadState::Reading, ReadState::Done } )
        {
            auto* A = States->addAction(
                QStringList{ QObject::tr( "안 읽음" ), QObject::tr( "읽는 중" ), QObject::tr( "다 읽음" ) }.at( int( S ) ), Page,
                [Page, S, V, Book, Grouped] {
                    const auto Volumes = Grouped && S != ReadState::Reading ? Book.volumes_ : QList<Volume>{ V };
                    SetReadings Previous, Next;
                    const auto When = QDateTime::currentMSecsSinceEpoch();
                    for ( const auto& Part : Volumes )
                    {
                        Previous.items_.append( { Part.id_, Part.reading_ } );
                        auto R = Part.reading_;
                        R.state_ = S;
                        if ( S == ReadState::Unread )
                        {
                            R.position_ = {};
                            R.lastReadMs_ = 0;
                        }
                        else
                        {
                            R.lastReadMs_ = When;
                            if ( S == ReadState::Done )
                            {
                                R.position_.progress_ = 1.;
                                R.position_.page_ = R.position_.pageCount_ - 1;
                            }
                            else if ( Part.reading_.state_ == ReadState::Done )
                            {
                                // 마지막 쪽의 식별자와 전자책 위치도 함께 지운다.
                                R.position_ = {};
                                R.position_.pageCount_ = Part.reading_.position_.pageCount_;
                                R.position_.page_ = 0;
                                R.position_.progress_ = 0.;
                            }
                        }
                        Next.items_.append( { Part.id_, R } );
                    }
                    toast( Page, QObject::tr( "읽기 상태를 바꿨습니다." ),
                           [Page, Previous] { emit Page->changeRequested( Previous ); } );
                    emit Page->changeRequested( Next );
                } );
            A->setCheckable( true );
            A->setChecked( ( Grouped ? Book.state_ : V.reading_.state_ ) == S );
        }
        auto* Rates = M->addMenu( symbol( "spark" ), QObject::tr( "별점" ) );
        for ( int I = 0; I <= 5; ++I )
        {
            auto* A = Rates->addAction( I ? QObject::tr( "%1점" ).arg( I ) : QObject::tr( "매기지 않음" ), Page,
                                        [Page, Id = Book.id_, I] { emit Page->changeRequested( Rate{ Id, I } ); } );
            A->setCheckable( true );
            A->setChecked( Book.rating_ == I );
        }
        M->addSeparator();
        Act( QObject::tr( "책 정보 편집…\tF4" ), "pen", Action::Edit );
        M->addAction( QObject::tr( "표지 바꾸기…" ), Page, [Page, V] {
            QPointer<BookPage> Guard( Page );
            auto Path = QFileDialog::getOpenFileName( Page->window(), QObject::tr( "표지 바꾸기" ), {},
                                                      QObject::tr( "그림 (*.jpg *.png *.jpeg *.webp *.bmp)" ) );
            if ( Guard && !Path.isEmpty() )
                emit Guard->changeRequested( hc::books::SetCover{ V.id_, Path } );
        } );
        M->addAction( QObject::tr( "시리즈 고치기…" ), Page, [Page, Book] { seriesFix( Page, Book ); } );
        M->addSeparator();
        M->addAction( QObject::tr( "책장에서 빼기" ), Page, [Page, Book, V, Grouped] {
            QStringList Ids;
            if ( Grouped )
                for ( auto& Volume : Book.volumes_ )
                    Ids << Volume.id_;
            else
                Ids << V.id_;
            toast( Page, QObject::tr( "‘%1’ 책장에서 뺐습니다." ).arg( Book.metadata_.title_ ),
                   [Page, Ids] { emit Page->changeRequested( HideVolumes{ Ids, false } ); } );
            emit Page->changeRequested( HideVolumes{ Ids, true } );
        } );
        Act( QObject::tr( "파일 삭제…\tDel" ), {}, Action::DeleteFile );
        M->popup( At );
    }
}
