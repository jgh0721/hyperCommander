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
#include <QContextMenuEvent>
#include <QApplication>
#include <tuple>
#include <QDir>
#include <QFileInfo>
#include <QKeyEvent>
#include <QScrollBar>
#include <QDateTime>

namespace hc::books::ui
{

    namespace
    {
        class InfoScroll final : public QScrollArea
        {
          public:
            explicit InfoScroll( QWidget* Content )
            {
                setFrameShape( QFrame::NoFrame );
                setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff );
                verticalScrollBar()->setFixedWidth( 10 );
                setWidgetResizable( true );
                setWidget( Content );
            }

          protected:
            void resizeEvent( QResizeEvent* E ) override
            {
                // 뷰포트가 줄어든 폭만큼 오른쪽 여백만 줄여 표지 열 수와 줄바꿈을 유지한다.
                if ( widget() && widget()->layout() )
                {
                    const int Used = width() - viewport()->width();
                    widget()->layout()->setContentsMargins( 20, 24, qBound( 0, 20 - Used, 20 ), 24 );
                }
                QScrollArea::resizeEvent( E );
            }
        };
        class Pill final : public QLabel
        {
          public:
            Pill( QString Text, bool Kind ) : QLabel( Text ), kind_( Kind )
            {
                setTextFormat( Qt::PlainText );
                setFont( face( 12 ) );
                setFixedHeight( 16 );
                setContentsMargins( 8, 0, 8, 0 );
                setMaximumWidth( 240 );
            }

          protected:
            void paintEvent( QPaintEvent* ) override
            {
                QPainter P( this );
                P.setRenderHint( QPainter::Antialiasing );
                P.setPen( Qt::NoPen );
                P.setBrush( color( kind_ ? T::AccentSoft : T::Head ) );
                P.drawRoundedRect( rect(), 8, 8 );
                line( P, contentsRect(), text(), kind_ ? T::Fg : T::Fg2, 12 );
            }

          private:
            bool kind_;
        };
        class Meter final : public QWidget
        {
          public:
            explicit Meter( double Value ) : value_( Value ) { setFixedHeight( 6 ); }
            void paintEvent( QPaintEvent* ) override
            {
                QPainter P( this );
                progress( P, rect(), value_ );
            }

          private:
            double value_;
        };
        class VolumeButton final : public QAbstractButton
        {
          public:
            VolumeButton( Covers* Cache, const Work& Book, int Index, bool Now, int Gap )
                : cache_( Cache ), book_( Book ), index_( Index ), now_( Now )
            {
                setFixedSize( 80, 131 );
                if ( Index < 0 )
                {
                    setText( QObject::tr( "%1권" ).arg( Gap ) );
                    setAccessibleName( QObject::tr( "%1 없음" ).arg( text() ) );
                    setEnabled( false );
                    return;
                }
                const auto& V = Book.volumes_[Index];
                setText( Now && fraction( V ) > 0 ? QObject::tr( "%1 · %2" ).arg( number( V ), percent( V ) ) : number( V ) );
                setAccessibleName( text() );
                setToolTip( V.path_ );
                setFocusPolicy( Qt::StrongFocus );
            }

          protected:
            void keyPressEvent( QKeyEvent* E ) override
            {
                if ( E->key() == Qt::Key_Return || E->key() == Qt::Key_Enter )
                {
                    click();
                    return;
                }
                if ( E->key() == Qt::Key_Left || E->key() == Qt::Key_Right )
                {
                    focusNextPrevChild( E->key() == Qt::Key_Right );
                    return;
                }
                QAbstractButton::keyPressEvent( E );
            }
            void paintEvent( QPaintEvent* ) override
            {
                QPainter P( this );
                QRect R( 4, 4, 72, 103 );
                if ( index_ < 0 )
                {
                    P.setPen( QPen( color( T::BtnLine ), 1, Qt::DashLine ) );
                    P.drawRoundedRect( R, 3, 3 );
                    line( P, R, QObject::tr( "없음" ), T::Fg2, 15, false, Qt::AlignCenter );
                }
                else
                    cache_->Paint( P, R, book_, book_.volumes_.at( index_ ), false, now_ || hasFocus(), true, true );
                line( P, { 0, 111, 80, 16 }, text(), T::Fg, 12, false, Qt::AlignCenter );
            }

          private:
            Covers* cache_;
            Work book_;
            int index_;
            bool now_;
        };
        class VolumeRows final : public QWidget
        {
          public:
            void Add( VolumeButton* Part )
            {
                Part->setParent( this );
                parts_.append( Part );
            }
            int heightForWidth( int Width ) const override
            {
                const int Columns = qMax( 1, ( Width + 6 ) / 86 );
                return int( ( parts_.size() + Columns - 1 ) / Columns ) * 139 - 8;
            }
            bool hasHeightForWidth() const override { return true; }
            QSize sizeHint() const override { return { 80, heightForWidth( width() ) }; }

          protected:
            void resizeEvent( QResizeEvent* ) override
            {
                // 72px 표지 양쪽의 4px 선택 테두리를 열 간격에 포함한다.
                const int Columns = qMax( 1, ( width() + 6 ) / 86 );
                for ( int I = 0; I < parts_.size(); ++I )
                    parts_[I]->move( ( I % Columns ) * 86, I / Columns * 139 );
                const int Height = heightForWidth( width() );
                if ( minimumHeight() != Height )
                    setFixedHeight( Height );
            }

          private:
            QList<VolumeButton*> parts_;
        };
        // 화면과 명령이 참조하는 값이 그대로이면 기존 위젯과 진행 중인 입력을 유지한다.
        static bool sameWork( const Work& A, const Work& B )
        {
            auto Meta = []( const Metadata& M ) {
                return std::tie( M.title_, M.series_, M.number_, M.author_, M.publisher_, M.summary_, M.genres_, M.year_,
                                 M.direction_ );
            };
            auto Fields = []( const Work& W ) {
                return std::tie( W.id_, W.currentVolumeId_, W.gaps_, W.state_, W.rating_, W.isNew_ );
            };
            if ( Fields( A ) != Fields( B ) || Meta( A.metadata_ ) != Meta( B.metadata_ ) || A.volumes_.size() != B.volumes_.size() )
                return false;
            auto Details = []( const Volume& V ) {
                const auto& R = V.reading_;
                const auto& P = R.position_;
                return std::tie( V.id_, V.path_, V.folder_, V.coverKey_, V.numberSource_, V.error_, V.kind_, V.availability_,
                                 V.bytes_, V.modifiedMs_, V.addedMs_, V.hasMetadata_, V.readablePages_, V.isNew_, V.episodic_,
                                 R.state_, R.direction_, R.lastReadMs_, P.page_, P.pageCount_, P.relative_, P.progress_, P.pageId_,
                                 P.pageName_, P.part_, P.locator_ );
            };
            for ( int I = 0; I < A.volumes_.size(); ++I )
                if ( Details( A.volumes_[I] ) != Details( B.volumes_[I] ) ||
                     Meta( A.volumes_[I].metadata_ ) != Meta( B.volumes_[I].metadata_ ) )
                    return false;
            return true;
        }
        static QString focusKey( QWidget* W )
        {
            if ( !W )
                return {};
            if ( !W->objectName().isEmpty() )
                return W->objectName();
            if ( !W->accessibleName().isEmpty() )
                return W->accessibleName();
            if ( auto* B = qobject_cast<QAbstractButton*>( W ) )
                return B->text();
            return {};
        }
        class Info final : public BookInfoPage
        {
          public:
            explicit Info( QWidget* Parent ) : BookInfoPage( Parent ), cache_( this )
            {
                setAccessibleName( QObject::tr( "책 정보" ) );
                background( this, T::Surface );
                root_ = column( 0, this );
                SetWork( {}, {}, {} );
            }
            void SetCover( const QString& Key, const QImage& Image ) override
            {
                cache_.Put( Key, Image );
                for ( auto* B : findChildren<QAbstractButton*>() )
                    B->update();
            }
            void SetWork( const Work& Value, const QString& VolumeId, const QList<Shelf>& Shelves ) override
            {
                shelves_ = Shelves;
                const auto Revision = ++revision_;
                if ( initialized_ && index_ == current( Value, VolumeId ) && sameWork( book_, Value ) )
                    return;
                if ( area_ )
                {
                    for ( auto* B : area_->findChildren<QAbstractButton*>() )
                        if ( B->isDown() )
                        {
                            // 눌렀던 단추가 해제된 뒤 가장 최근의 변경만 반영한다.
                            QTimer::singleShot( 16, this, [this, Revision, Value, VolumeId] {
                                if ( revision_ == Revision )
                                    SetWork( Value, VolumeId, shelves_ );
                            } );
                            return;
                        }
                }
                initialized_ = true;
                int Offset = area_ ? area_->verticalScrollBar()->value() : 0;
                const bool Restore = focusWithin( area_ );
                const QString Key = Restore ? focusKey( QApplication::focusWidget() ) : QString();
                if ( Restore )
                    setFocus( Qt::OtherFocusReason );
                clear( root_ );
                area_ = nullptr;
                book_ = Value;

                index_ = current( Value, VolumeId );
                cache_.Reset();
                if ( index_ < 0 )
                {
                    root_->addStretch();
                    auto* Icon = label( "" );
                    setSymbol( Icon, "book", T::BtnLine, 40 );
                    root_->addWidget( Icon, 0, Qt::AlignCenter );
                    root_->addSpacing( 16 );
                    root_->addWidget( label( QObject::tr( "여기에서 책을 읽습니다" ), 15, T::Fg, true ), 0, Qt::AlignCenter );
                    root_->addSpacing( 4 );
                    auto* Text = label( QObject::tr( "책장에서 책을 고르면 정보가, 두 번 누르면 내용이 나옵니다." ), 15, T::Fg2 );
                    Text->setWordWrap( true );
                    Text->setAlignment( Qt::AlignCenter );
                    root_->addWidget( Text );
                    root_->addStretch();
                    return;
                }
                auto* Content = new QWidget;
                background( Content, T::Surface );
                area_ = new InfoScroll( Content );
                root_->addWidget( area_ );
                area_->setAccessibleName( QObject::tr( "책 정보" ) );
                auto* Column = column( 24, Content );
                // 권 목록은 표지 바깥쪽의 테와 그림자까지 그릴 수 있도록 좌우 4px을 더 쓴다.
                Column->setContentsMargins( 20, 24, 20, 24 );
                const auto& V = Value.volumes_[index_];
                auto* Intro = new QWidget;
                Intro->setMinimumHeight( 293 );
                auto* Top = row( 0, Intro );
                Top->setContentsMargins( 4, 0, 4, 0 );
                Column->addWidget( Intro );
                Top->addSpacing( 224 );
                auto* Cover = new CoverWidget( &cache_, Value, index_, { 200, 285 }, Value.volumes_.size() > 1 );
                Cover->setParent( Content );
                Cover->move( QPoint( 24, 32 ) - Cover->contentsRect().topLeft() );
                Cover->raise();
                auto* Details = new QWidget;
                Details->setMinimumHeight( 293 );
                Top->addWidget( Details, 1 );
                auto* Body = column( 12, Details );
                Body->setAlignment( Qt::AlignTop );
                auto* Badges = new Flow( 8, 4 );
                Badges->setContentsMargins( 0, 0, 0, 0 );
                Body->addLayout( Badges );
                Badges->addWidget( new Pill( Value.volumes_.size() > 1
                                                 ? QObject::tr( "%1 · %2권" ).arg( kindName( V.kind_ ) ).arg( Value.volumes_.size() )
                                                 : kindName( V.kind_ ),
                                             true ) );
                for ( auto& Genre : Value.metadata_.genres_ )
                    Badges->addWidget( new Pill( Genre, false ) );
                auto* Title = column( 4 );
                Body->addLayout( Title );
                auto* Name = label( Value.metadata_.title_, 28, T::Fg, true );
                Name->setWordWrap( true );
                Name->setMinimumHeight( 36 );
                Title->addWidget( Name );
                QStringList By{ Value.metadata_.author_, Value.metadata_.publisher_ };
                By.removeAll( "" );
                if ( Value.metadata_.year_ )
                    By << QObject::tr( "%1년" ).arg( Value.metadata_.year_ );
                auto* Author = label( By.isEmpty() ? QObject::tr( "작가 · 출판사 정보 없음" ) : By.join( " · " ), 15, T::Fg2 );
                Author->setWordWrap( true );
                Author->setMinimumHeight( 20 );
                Title->addWidget( Author );
                auto* Rating = row( 0 );
                Body->addLayout( Rating );
                for ( int I = 1; I <= 5; ++I )
                {
                    auto* B = button(
                        {}, [this, I] { emit changeRequested( Rate{ book_.id_, book_.rating_ == I ? 0 : I } ); }, Button::Subtle );
                    B->setAccessibleName( QObject::tr( "%1점" ).arg( I ) );
                    B->setIconSize( { 18, 18 } );
                    B->setFixedSize( 24, 24 );
                    B->setCompact( true );
                    auto Apply = [B, On = Value.rating_ >= I] { B->setIcon( symbol( "star", On ? T::Warn : T::BtnLine, 18 ) ); };
                    Apply();
                    connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, B, Apply );
                    Rating->addWidget( B );
                }
                Rating->addSpacing( 8 );
                Rating->addWidget(
                    label( Value.rating_ ? QObject::tr( "%1점" ).arg( Value.rating_ ) : QObject::tr( "매기지 않음" ), 12, T::Fg2 ) );
                Rating->addStretch();
                auto* Progress = column( 8 );
                Body->addLayout( Progress );
                Progress->addWidget( new Meter( progressOf( Value ) ) );
                int Read = completed( Value );
                auto& Pos = V.reading_.position_;
                QString Last = dateText( V.reading_.lastReadMs_ );
                QString Detail = QObject::tr( "아직 읽지 않음" );
                if ( Value.state_ == ReadState::Done )
                    Detail = QObject::tr( "다 읽음" );
                else if ( Value.volumes_.size() > 1 && Read )
                    Detail = QObject::tr( "%1권 중 %2권 읽음" ).arg( Value.volumes_.size() ).arg( Read );
                else if ( fraction( V ) > 0 )
                    Detail = V.kind_ == Kind::Epub || Pos.pageCount_ <= 0
                                 ? QObject::tr( "%1 읽음" ).arg( percent( V ) )
                                 : ( V.episodic_ ? QObject::tr( "%1 / %2화" ) : QObject::tr( "%1 / %2쪽" ) )
                                       .arg( Pos.page_ + 1 )
                                       .arg( Pos.pageCount_ );
                if ( !Last.isEmpty() )
                    Detail = ( Value.state_ == ReadState::Done ? QString( "%1 · %2" ) : QObject::tr( "%1 · 마지막으로 읽은 날 %2" ) )
                                 .arg( Detail, Last );
                auto* Status = label( Detail, 12, T::Fg2 );
                Status->setMinimumHeight( 16 );
                Progress->addWidget( Status );
                auto* Actions = new Flow( 8, 8 );
                Actions->setContentsMargins( 0, 0, 0, 0 );
                Body->addLayout( Actions );
                auto* Open = button( resume( Value, V ), [this] { request( Action::Resume ); }, Button::Primary );
                Open->setObjectName( "bookResume" );
                if ( Open->text() == QObject::tr( "읽기" ) )
                    Open->setFixedWidth( 64 );
                Open->setEnabled( V.availability_ != Availability::Offline );
                Actions->addWidget( Open );
                auto* Put = dropdown( QObject::tr( "책장에 넣기" ), true );
                connect( Put, &Button::clicked, this,
                         [this, Put] { putMenu( this, book_, shelves_ )->popup( Put->mapToGlobal( QPoint{ 0, 36 } ) ); } );
                Actions->addWidget( Put );
                Actions->addWidget(
                    button( QObject::tr( "정보 편집" ), [this] { request( Action::Edit ); }, Button::Normal, "pen" ) );
                auto* More = button( {}, {}, Button::Normal, "dots" );
                More->setAccessibleName( QObject::tr( "더 보기" ) );
                More->setFixedWidth( 32 );
                connect( More, &Button::clicked, this,
                         [this, More] { bookMenu( this, book_, index_, shelves_, More->mapToGlobal( QPoint{ 0, 36 } ), true ); } );
                Actions->addWidget( More );
                if ( !Value.metadata_.summary_.isEmpty() )
                {
                    auto* Summary = label( Value.metadata_.summary_ );
                    paragraph( Summary, 24 );
                    Summary->setTextInteractionFlags( Qt::TextSelectableByMouse );
                    Body->addWidget( Summary );
                }
                if ( !V.hasMetadata_ && Value.metadata_.author_.isEmpty() && Value.metadata_.genres_.isEmpty() )
                {
                    auto* Box = new QWidget;
                    Box->setObjectName( "bookMissingMetadata" );
                    auto* R = row( 16, Box );
                    R->setContentsMargins( 16, 12, 16, 12 );
                    auto* Icon = label( "" );
                    setSymbol( Icon, "warn", T::Warn );
                    Icon->setFixedHeight( 20 );
                    Icon->setAlignment( Qt::AlignCenter );
                    R->addWidget( Icon, 0, Qt::AlignTop );
                    auto* Help = column( 0 );
                    Help->addWidget( label( QObject::tr( "책 정보를 찾지 못했습니다" ), 15, T::Fg, true ) );
                    auto* Why = label(
                        QObject::tr(
                            "파일 이름과 압축 안에 제목 · 작가가 없어 분류와 필터에 나오지 않습니다. 읽는 데는 문제가 없습니다." ),
                        15, T::Fg2 );
                    Why->setWordWrap( true );
                    Help->addWidget( Why );
                    R->addLayout( Help, 1 );
                    R->addWidget( button( QObject::tr( "정보 찾기" ), [this] { request( Action::Edit ); } ), 0, Qt::AlignTop );
                    Box->setStyleSheet( "#bookMissingMetadata {border:1px solid #B98A2E;border-radius:8px;}" );
                    auto* Warning = row( 0 );
                    Warning->setContentsMargins( 4, 0, 4, 0 );
                    Warning->addWidget( Box );
                    Column->addLayout( Warning );
                }
                if ( Value.volumes_.size() > 1 || !Value.gaps_.isEmpty() )
                    volumes( Column, Read );
                auto* File = column( 12 );
                File->setContentsMargins( 4, 0, 4, 0 );
                Column->addLayout( File );
                File->addWidget( label( QObject::tr( "파일" ), 16, T::Fg, true ) );
                auto* Kv = new QGridLayout;
                Kv->setContentsMargins( 0, 0, 0, 0 );
                Kv->setHorizontalSpacing( 16 );
                Kv->setVerticalSpacing( 4 );
                Kv->setColumnMinimumWidth( 0, 88 );
                Kv->setColumnStretch( 1, 1 );
                File->addLayout( Kv );
                auto Pair = [&]( int I, QString Key, QString Value ) {
                    Kv->addWidget( label( Key, 15, T::Fg2 ), I, 0 );
                    auto* Text = label( Value );
                    Text->setMinimumHeight( 20 );
                    Text->setToolTip( Value );
                    Text->setTextInteractionFlags( Qt::TextSelectableByMouse );
                    Text->setSizePolicy( QSizePolicy::Ignored, QSizePolicy::Preferred );
                    Kv->addWidget( Text, I, 1 );
                };
                QString Path = QDir::toNativeSeparators( V.path_ );
                if ( Value.volumes_.size() > 1 )
                    Path = Path.left( Path.lastIndexOf( QDir::separator() ) + 1 );
                Pair( 0, QObject::tr( "위치" ), Path );
                auto FileSize = QObject::tr( "%1 · %2" ).arg( QFileInfo( V.path_ ).suffix().toUpper(), sizeText( V.bytes_ ) );
                Pair( 1, QObject::tr( "형식 · 크기" ),
                      Value.volumes_.size() > 1 ? QObject::tr( "%1 (%2)" ).arg( FileSize, number( V ) ) : FileSize );
                Pair( 2, QObject::tr( "정보 출처" ),
                      V.hasMetadata_              ? ( V.kind_ == Kind::Pdf    ? QObject::tr( "PDF 속성" )
                                                      : V.kind_ == Kind::Epub ? QObject::tr( "OPF" )
                                                                              : QObject::tr( "ComicInfo.xml" ) )
                      : V.numberSource_.isEmpty() ? QObject::tr( "없음" )
                                                  : V.numberSource_ );
                Pair( 3, QObject::tr( "넣은 날" ), dateText( V.addedMs_, true ) );
                Column->addStretch();
                if ( Restore || Offset )
                    QTimer::singleShot( 0, area_, [this, Area = area_, Offset, Key, Restore, Open, Put] {
                        if ( Area != area_ )
                            return;
                        if ( Restore && QApplication::focusWidget() == this )
                        {
                            QWidget* Target = Open->isEnabled() ? Open : Put;
                            for ( auto* W : Area->findChildren<QWidget*>() )
                                if ( !Key.isEmpty() && focusKey( W ) == Key && W->isEnabled() && W->focusPolicy() != Qt::NoFocus )
                                {
                                    Target = W;
                                    break;
                                }
                            Target->setFocus( Qt::OtherFocusReason );
                        }
                        Area->verticalScrollBar()->setValue( Offset );
                    } );
            }

          protected:
            void contextMenuEvent( QContextMenuEvent* E ) override
            {
                if ( index_ >= 0 )
                    bookMenu( this, book_, index_, shelves_,
                              E->reason() == QContextMenuEvent::Keyboard ? mapToGlobal( rect().center() ) : E->globalPos(), true );
            }

          private:
            void request( Action Command ) { emit actionRequested( Command, { book_.id_, book_.volumes_.at( index_ ).id_ } ); }
            void volumes( QVBoxLayout* Column, int Read )
            {
                auto* Section = column( 8 );
                Column->addLayout( Section );
                auto* Header = row( 8 );
                Header->setContentsMargins( 4, 0, 4, 0 );
                Section->addLayout( Header );
                Header->addWidget( label( QObject::tr( "권 목록" ), 16, T::Fg, true ) );
                QStringList Gaps;
                for ( int I : std::as_const( book_.gaps_ ) )
                    Gaps << QString::number( I );
                auto* Status =
                    label( Gaps.isEmpty() ? QObject::tr( "%1권 읽음 · %2권 남음" ).arg( Read ).arg( book_.volumes_.size() - Read )
                                          : QObject::tr( "%1권을 책 폴더에서 찾지 못했습니다" ).arg( Gaps.join( ", " ) ),
                           12, T::Fg2 );
                Status->setWordWrap( true );
                Header->addWidget( Status, 1 );
                auto* Grid = new VolumeRows;
                Section->addWidget( Grid );
                int Gap = 0;
                auto Missing = [&] { Grid->Add( new VolumeButton( &cache_, book_, -1, false, book_.gaps_.at( Gap++ ) ) ); };
                for ( int I = 0; I < book_.volumes_.size(); ++I )
                {
                    const auto& V = book_.volumes_.at( I );
                    bool Numeric = false;
                    auto N = V.metadata_.number_.toDouble( &Numeric );
                    while ( Gap < book_.gaps_.size() && ( !Numeric || book_.gaps_.at( Gap ) < N ) )
                        Missing();
                    auto* B = new VolumeButton( &cache_, book_, I, I == index_ && book_.state_ != ReadState::Done, 0 );
                    B->setObjectName( "volume." + V.id_ );
                    B->setEnabled( V.availability_ != Availability::Offline );
                    connect( B, &QAbstractButton::clicked, this,
                             [this, Target = Selection{ book_.id_, V.id_ }] { emit actionRequested( Action::Resume, Target ); } );
                    Grid->Add( B );
                }
                while ( Gap < book_.gaps_.size() )
                    Missing();
            }
            bool initialized_ = false;
            quint64 revision_ = 0;
            Work book_;
            int index_ = -1;
            QList<Shelf> shelves_;
            Covers cache_;
            QVBoxLayout* root_;
            QScrollArea* area_ = nullptr;
        };
    }
    BookInfoPage* CreateBookInfoPage( QWidget* Parent )
    {
        return new Info( Parent );
    }
}
