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
#include <QApplication>
#include <QDateTime>
#include <QPainterPath>
#include <QSvgRenderer>
#include <QPixmapCache>
#include <QDir>
#include <QStyleOption>
#include <QTableWidget>
#include <QHeaderView>
#include <algorithm>
#include <cmath>

namespace hc::books::ui
{

    QColor color( T Token )
    {
        return fm::style::ThemeManager::instance().colors()[Token];
    }
    QColor alpha( QColor Value, int Opacity )
    {
        Value.setAlpha( Opacity );
        return Value;
    }

    // 책 표지와 받침은 books.css의 삽화 색을 쓴다. 테마가 바뀌어도 표지 색은 유지한다.
    static bool dark()
    {
        return fm::style::isDarkVariant( fm::style::ThemeManager::instance().effectiveVariant() );
    }
    QColor ledge( bool Edge )
    {
        return QColor::fromRgb( dark() ? ( Edge ? 0x35342d : 0x4a4940 ) : ( Edge ? 0xb7b29b : 0xcfcbb8 ) );
    }
    QColor gold()
    {
        return QColor::fromRgb( dark() ? 0xe8b45a : 0x9a6500 );
    }
    QColor coverColor( const Work& Book )
    {
        static constexpr QRgb Palette[] = { 0x27345e, 0x4a3b6b, 0x24364a, 0x6a5b8c, 0x1f4fa3, 0xc79a10, 0x123a5e,
                                            0x2b313b, 0x4c7a55, 0x7a5a34, 0xa83226, 0x24523f, 0xb8455a, 0x1c5c73,
                                            0x5e8b69, 0x3a424e, 0xc63a25, 0xa8662c, 0x5f5e55, 0x8b8a7c };
        return QColor::fromRgb( Palette[qHash( Book.id_, 0 ) % std::size( Palette )] );
    }
    QFont face( int Pixels, bool Bold )
    {
        auto Font = QApplication::font();
        Font.setPixelSize( Pixels );
        if ( Bold )
            Font.setWeight( QFont::DemiBold );
        return Font;
    }
    static QPixmap renderSymbol( const QString& Name, T Tone, int Size, const QWidget* Context )
    {
        static const QHash<QString, QString> Paths = {
            { "book",
              "M3.5 12V4a1.500 1.500 0 0 1 1.500-1.500h7.500v11H5A1.500 1.500 0 0 1 3.500 12a1.500 1.500 0 0 1 1.500-1.500h7.500" },
            { "clock", "M8 2.500a5.500 5.500 0 1 0 0 11 5.500 5.500 0 0 0 0-11M8 5v3.200l2.200 1.300" },
            { "spark", "M8 2l1.500 4.500L14 8l-4.500 1.500L8 14l-1.500-4.500L2 8l4.500-1.500z" },
            { "circ", "M8 2.500a5.500 5.500 0 1 0 0 11 5.500 5.500 0 0 0 0-11" },
            { "okc", "M8 2.500a5.500 5.500 0 1 0 0 11 5.500 5.500 0 0 0 0-11M5.500 8.200l1.800 1.800 3.300-3.800" },
            { "shelf", "M2 13.500h12M3.500 13V4.500H6V13M6 13V3h2.500v10M10 13l-1-9 2.300-.300L12.500 13" },
            { "filter", "M2.500 3.500h11l-4.200 5v4.500l-2.600-1.500v-3z" },
            { "comic", "M2.500 2.500h11v11h-11zM2.500 7h11M8.500 2.500V7M6.500 7v6.500" },
            { "web", "M4.500 1.500h7v13h-7zM4.500 6h7M4.500 10.500h7" },
            { "doc", "M4 1.500h5.500l3 3v10H4zM9.500 1.500v3h3M6 8h5M6 10.500h5" },
            { "pdf", "M4 1.500h5.500l3 3v10H4zM9.500 1.500v3h3M6 12V8h1.500a1.200 1.200 0 0 1 0 2.400H6" },
            { "user",
              "M8 2.500a2.700 2.700 0 1 0 0 5.400 2.700 2.700 0 0 0 0-5.400M3 13.500c0-2.800 2-4.300 5-4.300s5 1.500 5 4.300" },
            { "house", "M3 13.500v-11h6v11M9 6h4v7.500M1.500 13.500h13M5 5h2M5 7.500h2M5 10h2" },
            { "tag", "M2.500 2.500h5.500l5.500 5.500-5.500 5.500-5.500-5.500zM5.500 5.500h.01" },
            { "folder", "M1.500 4.500v8h13v-7h-7L6 4z" },
            { "server", "M2.500 3h11v4h-11zM2.500 9h11v4h-11zM4.500 5h1M4.500 11h1" },
            { "plus", "M8 3v10M3 8h10" },
            { "x", "M4.500 4.500l7 7M11.500 4.500l-7 7" },
            { "down", "M4 6l4 4 4-4" },
            { "right", "M6 4l4 4-4 4" },
            { "lay1", "M2 3h12v10H2zM10.500 3v10" },
            { "lay2", "M2 3h12v10H2zM8 3v10" },
            { "lay3", "M2 3h12v10H2zM5 3v10" },
            { "dots", "M3.500 8h.01M8 8h.01M12.500 8h.01" },
            { "warn", "M8 2.500l6 11H2zM8 6.500v3.500M8 11.500v1" },
            { "info", "M8 2.500a5.500 5.500 0 1 0 0 11 5.500 5.500 0 0 0 0-11M8 7.300V11M8 5v.8" },
            { "lock", "M3.500 7.500h9v6h-9zM5.500 7.500V5.300a2.500 2.500 0 0 1 5 0v2.200" },
            { "check", "M3.500 8.500l3 3 6-7" },
            { "win", "M2 3h12v10H2zM2 6h12" },
            { "off", "M3 3l10 10M6 3.500A8 8 0 0 1 14 7M4.500 5A8 8 0 0 0 2 7M8 12.500h.01M5.500 9.700a3.500 3.500 0 0 1 3-1" },
            { "pen", "M3 13l.700-3L10.500 3.200l2.300 2.300L6 12.300z" },
            { "rot", "M13 8a5 5 0 1 1-1.500-3.600M13 2.500v3h-3" },
            { "star", "M8 1.800l1.900 4 4.300.600-3.100 3 .700 4.300L8 11.600l-3.800 2.100.700-4.300-3.100-3 4.300-.600z" } };
        auto Ink = Context ? fm::style::themeColorsFor( Context )[Tone] : color( Tone );
        if ( ( Name == "star" || Name == "warn" || Name == "off" ) && Tone == T::Warn )
            Ink = gold();
        auto Dpr = Context ? Context->devicePixelRatioF() : qApp->devicePixelRatio();
        QString Key = QString( "books/%1/%2/%3/%4" ).arg( Name, Ink.name() ).arg( Size ).arg( Dpr );
        QPixmap Pix;
        if ( QPixmapCache::find( Key, &Pix ) )
            return Pix;
        auto Svg =
            QString(
                R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16"><path d="%1" fill="%2" stroke="%3" stroke-width="%4" stroke-linejoin="round" stroke-linecap="round"/></svg>)" )
                .arg( Paths.value( Name ), Name == "star" ? Ink.name() : "none", Name == "star" ? "none" : Ink.name(),
                      Name == "check" || Name == "dots" || Name == "off" ? "1.5" : "1" );
        QSvgRenderer Renderer( Svg.toUtf8() );
        Pix = QPixmap( QSize( Size, Size ) * Dpr );
        Pix.fill( Qt::transparent );
        QPainter P( &Pix );
        Renderer.render( &P );
        P.end();
        Pix.setDevicePixelRatio( Dpr );
        QPixmapCache::insert( Key, Pix );
        return Pix;
    }
    QPixmap symbol( const QString& Name, T Tone, int Size )
    {
        return renderSymbol( Name, Tone, Size, nullptr );
    }
    QString kindSymbol( Kind Type )
    {
        return QStringList{ "comic", "web", "doc", "pdf" }.value( int( Type ), "book" );
    }
    QIcon KindIcon( Kind Type, const QWidget* Context )
    {
        return QIcon( renderSymbol( kindSymbol( Type ), T::Fg, 16, Context ) );
    }
    QIcon ShelfIcon( const QWidget* Context )
    {
        return QIcon( renderSymbol( "shelf", T::Fg, 16, Context ) );
    }
    void themed( QObject* Owner, Handler Apply )
    {
        Apply();
        QObject::connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, Owner, std::move( Apply ) );
    }
    void setSymbol( QLabel* Label, QString Name, T Tone, int Size )
    {
        themed( Label, [=] { Label->setPixmap( symbol( Name, Tone, Size ) ); } );
    }
    void paragraph( QLabel* Label, int Height )
    {
        auto Text = Label->text().toHtmlEscaped().replace( "\n", "<br>" );
        Label->setTextFormat( Qt::RichText );
        Label->setText( QString( "<div style=\"line-height:%1px\">%2</div>" ).arg( Height ).arg( Text ) );
        Label->setWordWrap( true );
    }
    class BookHeader final : public QHeaderView
    {
      public:
        BookHeader( QWidget* Parent, bool Small ) : QHeaderView( Qt::Horizontal, Parent ), small_( Small ) {}

      protected:
        void paintSection( QPainter* P, const QRect& R, int I ) const override
        {
            P->save();
            QLinearGradient Shade( R.topLeft(), R.bottomLeft() );
            Shade.setColorAt( 0, color( T::Head ) );
            Shade.setColorAt( 1, color( T::Alt ) );
            P->fillRect( R, Shade );
            P->setPen( color( T::Line ) );
            P->drawLine( R.bottomLeft(), R.bottomRight() );
            if ( I + 1 < count() )
                P->drawLine( R.topRight(), R.bottomRight() );
            bool Right = model()->headerData( I, Qt::Horizontal, Qt::TextAlignmentRole ).toInt() & Qt::AlignRight;
            line( *P, R.adjusted( 16, 0, -16, 0 ), model()->headerData( I, Qt::Horizontal ).toString(),
                  small_ && I == 1 ? T::Fg2 : T::Fg, small_ && I == 1 ? 12 : 15, false, Right ? Qt::AlignRight : Qt::AlignLeft );
            P->restore();
        }

      private:
        bool small_;
    };
    class TableEdge final : public QWidget
    {
      public:
        explicit TableEdge( QTableWidget* Table ) : QWidget( Table )
        {
            setAttribute( Qt::WA_TransparentForMouseEvents );
            Table->installEventFilter( this );
        }

      protected:
        bool eventFilter( QObject*, QEvent* E ) override
        {
            if ( E->type() == QEvent::Resize || E->type() == QEvent::Show )
            {
                setGeometry( parentWidget()->rect() );
                raise();
            }
            return false;
        }
        void paintEvent( QPaintEvent* ) override
        {
            QPainter P( this );
            P.setRenderHint( QPainter::Antialiasing );
            QPainterPath Outer;
            Outer.addRect( rect() );
            Outer.addRoundedRect( QRectF( rect() ).adjusted( .5, .5, -.5, -.5 ), 8, 8 );
            P.fillPath( Outer, parentWidget()->parentWidget()->palette().window() );
            P.setPen( color( T::Line ) );
            P.drawRoundedRect( QRectF( rect() ).adjusted( .5, .5, -.5, -.5 ), 8, 8 );
        }
    };
    void setupTable( QTableWidget* Table, bool Suggestion )
    {
        Table->setHorizontalHeader( new BookHeader( Table, Suggestion ) );
        new TableEdge( Table );
    }
    static void tint( QWidget* W, QPalette::ColorRole Role, T Token )
    {
        auto Apply = [W, Role, Token] {
            auto Palette = W->palette();
            Palette.setColor( Role, color( Token ) );
            W->setPalette( Palette );
        };
        Apply();
        QObject::connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, W, Apply );
    }
    void background( QWidget* W, T Token )
    {
        W->setAutoFillBackground( true );
        tint( W, QPalette::Window, Token );
    }
    QLabel* label( const QString& Text, int Size, T Tone, bool Bold )
    {
        auto* L = new QLabel( Text );
        L->setTextFormat( Qt::PlainText );
        L->setFont( face( Size, Bold ) );
        tint( L, QPalette::WindowText, Tone );
        return L;
    }
    Button* button( const QString& Text, Handler Run, Button::Role Role, const QString& Icon )
    {
        auto* B = new Button( Text );
        B->setAutoDefault( false );
        B->setRole( Role );
        B->setFixedHeight( 32 );
        if ( !Icon.isEmpty() )
        {
            auto Apply = [B, Icon] { B->setIcon( symbol( Icon, T::Fg ) ); };
            Apply();
            QObject::connect( &fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, B, Apply );
        }
        if ( Run )
            QObject::connect( B, &Button::clicked, B, std::move( Run ) );
        return B;
    }
    class Dropdown final : public Button
    {
      public:
        Dropdown( const QString& Title, bool Shelf ) : Button( Title ), shelf_( Shelf )
        {
            setAutoDefault( false );
            setCompact( !Shelf );
            setFixedHeight( Shelf ? 32 : 24 );
            setFont( face( Shelf ? 15 : 12 ) );
            if ( Shelf )
                setFixedWidth( 162 );
        }

      protected:
        void paintEvent( QPaintEvent* ) override
        {
            QPainter P( this );
            QStyleOptionButton Option;
            initStyleOption( &Option );
            Option.text.clear();
            style()->drawControl( QStyle::CE_PushButton, &Option, &P, this );
            const int Y = ( height() - 16 ) / 2;
            if ( shelf_ )
                P.drawPixmap( 17, Y, symbol( "shelf", T::Fg ) );
            line( P, rect().adjusted( shelf_ ? 41 : 9, 0, shelf_ ? -40 : -29, 0 ), text(), T::Fg, shelf_ ? 15 : 12 );
            P.drawPixmap( width() - ( shelf_ ? 33 : 25 ), Y, symbol( "down", T::Fg ) );
        }

      private:
        bool shelf_;
    };
    Button* dropdown( const QString& Title, bool Shelf )
    {
        return new Dropdown( Title, Shelf );
    }
    // 여러 값을 고르는 메뉴는 꺼진 항목도 확인란을 보여 준다.
    class BookPopup final : public Menu
    {
      public:
        using Menu::Menu;

      protected:
        void initStyleOption( QStyleOptionMenuItem* Option, const QAction* Action ) const override
        {
            Menu::initStyleOption( Option, Action );
            if ( !Action || !Action->isCheckable() || !Action->property( "bookMulti" ).toBool() )
                return;
            const bool On = Action->isChecked();
            QPixmap Mark( QSize( 16, 16 ) * devicePixelRatioF() );
            Mark.setDevicePixelRatio( devicePixelRatioF() );
            Mark.fill( Qt::transparent );
            QPainter P( &Mark );
            P.setRenderHint( QPainter::Antialiasing );
            P.setBrush( color( On ? T::Accent : T::Field ) );
            P.setPen( color( On ? T::Accent : T::BtnLine ) );
            P.drawRoundedRect( QRectF( .5, .5, 15, 15 ), 3, 3 );
            if ( On )
                P.drawPixmap( 1, 1, symbol( "check", T::OnAccent, 14 ) );
            P.end();
            Option->checked = false;
            Option->icon = QIcon( Mark );
        }
    };
    bool focusWithin( const QWidget* Group )
    {
        auto* Focus = QApplication::focusWidget();
        return Group && Focus && ( Group == Focus || Group->isAncestorOf( Focus ) );
    }
    void setBookVisible( QWidget* Widget, bool Visible, QWidget* Fallback )
    {
        // 숨긴 뒤에는 Qt가 이미 다음 탭 순서로 초점을 옮긴다.
        if ( !Visible && focusWithin( Widget ) )
            Fallback->setFocus( Qt::OtherFocusReason );
        Widget->setVisible( Visible );
    }
    void trackPopup( QWidget* Source, QWidget* Popup )
    {
        // 네이티브 자식 창은 팝업의 소유자가 될 수 없다. 원래 페이지의 수명도 지킨다.
        if ( Source && Source != Popup->parentWidget() )
            QObject::connect( Source, &QObject::destroyed, Popup, [Popup] {
                Popup->hide();
                Popup->deleteLater();
            } );
    }
    Menu* popup( QWidget* Parent, int Width )
    {
        auto* M = new BookPopup( Parent->window() );
        trackPopup( Parent, M );
        M->setAttribute( Qt::WA_DeleteOnClose );
        // 항목을 고르거나 Esc를 누르면 close 없이 숨을 수도 있다. 하위 메뉴는 상위 메뉴와 함께 지운다.
        QObject::connect( M, &QMenu::aboutToHide, M, [M] {
            if ( M->testAttribute( Qt::WA_DeleteOnClose ) )
                M->deleteLater();
        } );
        M->setAnimated( false );
        M->setItemHeight( 32 );
        M->setMinimumWidth( Width + M->shadowMargins().left() + M->shadowMargins().right() );
        return M;
    }
    QHBoxLayout* row( int Gap, QWidget* Parent )
    {
        auto* R = new QHBoxLayout( Parent );
        R->setSpacing( Gap );
        R->setContentsMargins( 0, 0, 0, 0 );
        return R;
    }
    QVBoxLayout* column( int Gap, QWidget* Parent )
    {
        auto* C = new QVBoxLayout( Parent );
        C->setSpacing( Gap );
        C->setContentsMargins( 0, 0, 0, 0 );
        return C;
    }
    QScrollArea* makeScrollArea( QWidget* Content )
    {
        auto* Area = new QScrollArea;
        Area->setFrameShape( QFrame::NoFrame );
        Area->setWidgetResizable( true );
        Area->setWidget( Content );
        return Area;
    }
    void clear( QLayout* Layout )
    {
        while ( auto* Item = Layout->takeAt( 0 ) )
        {
            if ( auto* Widget = Item->widget() )
            {
                Widget->hide();
                Widget->deleteLater();
            }
            else if ( auto* Child = Item->layout() )
                clear( Child );
            delete Item;
        }
    }
    void line( QPainter& P, const QRect& R, const QString& Text, T Tone, int Size, bool Bold, int Align )
    {
        if ( R.width() <= 0 )
            return;
        P.setPen( color( Tone ) );
        P.setFont( face( Size, Bold ) );
        P.drawText( R, Align | Qt::AlignVCenter | Qt::TextSingleLine, P.fontMetrics().elidedText( Text, Qt::ElideRight, R.width() ) );
    }
    void progress( QPainter& P, const QRect& R, double Value )
    {
        P.save();
        P.setRenderHint( QPainter::Antialiasing );
        QPainterPath Mask;
        Mask.addRoundedRect( R, 2, 2 );
        P.setClipPath( Mask, Qt::IntersectClip );
        P.fillRect( R, color( T::Line ) );
        P.fillRect( R.x(), R.y(), qRound( R.width() * qBound( 0., Value, 1. ) ), R.height(), color( T::Accent ) );
        P.restore();
    }
    QString kindName( Kind Value )
    {
        return QStringList{ QObject::tr( "만화" ), QObject::tr( "웹툰" ), QObject::tr( "전자책" ), QObject::tr( "PDF" ) }.value(
            int( Value ) );
    }
    QString kindKey( Kind Value )
    {
        return QStringList{ "comic", "webtoon", "epub", "pdf" }.value( int( Value ) );
    }
    QString sizeText( qint64 Bytes )
    {
        if ( Bytes <= 0 )
            return "—";
        double Size = double( Bytes );
        int Unit = 0;
        while ( Size >= 1024 && Unit < 4 )
        {
            Size /= 1024;
            ++Unit;
        }
        auto Count = QString::number( Size, 'f', Size >= 100 || Unit == 0 ? 0 : Size >= 10 ? 1 : 2 );
        if ( Count.endsWith( ".0" ) )
            Count.chop( 2 );
        return QObject::tr( "%1 %2" ).arg( Count, QStringList{ "B", "KB", "MB", "GB", "TB" }.at( Unit ) );
    }
    QString dateText( qint64 Ms, bool Year )
    {
        if ( Ms <= 0 )
            return {};
        auto Date = QDateTime::fromMSecsSinceEpoch( Ms ).date();
        if ( !Year )
        {
            if ( Date == QDate::currentDate() )
                return QObject::tr( "오늘" );
            if ( Date == QDate::currentDate().addDays( -1 ) )
                return QObject::tr( "어제" );
        }
        return Date.toString( Year ? "yyyy. MM. dd." : "MM. dd." );
    }
    QString number( const Volume& Part )
    {
        return Part.metadata_.number_.isEmpty() ? Part.metadata_.title_ : QObject::tr( "%1권" ).arg( Part.metadata_.number_ );
    }
    int current( const Work& Book, const QString& Id )
    {
        for ( int I = 0; I < Book.volumes_.size(); ++I )
            if ( Book.volumes_[I].id_ == ( Id.isEmpty() ? Book.currentVolumeId_ : Id ) )
                return I;
        return !Id.isEmpty() ? current( Book ) : Book.volumes_.isEmpty() ? -1 : 0;
    }
    int completed( const Work& Book )
    {
        return int( std::count_if( Book.volumes_.begin(), Book.volumes_.end(),
                                   []( const Volume& V ) { return V.reading_.state_ == ReadState::Done; } ) );
    }
    double fraction( const Volume& Part )
    {
        if ( Part.reading_.state_ == ReadState::Done )
            return 1;
        auto& Pos = Part.reading_.position_;
        return qBound( 0.,
                       Pos.progress_ >= 0                     ? Pos.progress_
                       : Pos.page_ >= 0 && Pos.pageCount_ > 0 ? double( Pos.page_ + 1 ) / Pos.pageCount_
                                                              : 0.,
                       1. );
    }
    double progressOf( const Work& Book )
    {
        if ( Book.state_ == ReadState::Done )
            return 1;
        int I = current( Book );
        if ( I < 0 )
            return 0;
        auto& Part = Book.volumes_[I];
        return ( completed( Book ) + ( Part.reading_.state_ == ReadState::Done ? 0 : fraction( Part ) ) ) /
               ( Book.volumes_.size() + Book.gaps_.size() );
    }
    QString percent( const Volume& Part )
    {
        return QObject::tr( "%1 %" ).arg( qRound( 100 * fraction( Part ) ) );
    }
    QString caption( const Work& Book, const Volume& Part, bool Grouped )
    {
        if ( Part.availability_ == Availability::Offline )
            return QObject::tr( "연결 안 됨" );
        if ( Part.availability_ == Availability::Pending )
            return QObject::tr( "정보 읽는 중" );
        auto State = Grouped ? Book.state_ : Part.reading_.state_;
        bool Series = Grouped && Book.volumes_.size() > 1;
        if ( State == ReadState::Done )
            return Series ? QObject::tr( "다 읽음 · %1권" ).arg( Book.volumes_.size() ) : QObject::tr( "다 읽음" );
        if ( State == ReadState::Reading )
        {
            auto& Pos = Part.reading_.position_;
            if ( Series )
            {
                int N = int( Book.volumes_.size() + Book.gaps_.size() );
                return fraction( Part ) > 0 ? QObject::tr( "%1권 중 %2 · %3" ).arg( N ).arg( number( Part ), percent( Part ) )
                                            : QObject::tr( "%1권 중 %2 차례" ).arg( N ).arg( number( Part ) );
            }
            if ( Part.kind_ == Kind::Webtoon && Pos.page_ >= 0 && Pos.pageCount_ > 0 )
                return QString( Part.episodic_ ? QObject::tr( "%1 / %2화" ) : QObject::tr( "%1 / %2쪽" ) )
                    .arg( Pos.page_ + 1 )
                    .arg( Pos.pageCount_ );
            if ( fraction( Part ) > 0 )
                return percent( Part );
            return QObject::tr( "읽는 중" );
        }
        auto Author = Book.metadata_.author_.isEmpty() ? QObject::tr( "정보 없음" ) : Book.metadata_.author_;
        return Series ? QObject::tr( "%1 · %2권" ).arg( Author ).arg( Book.volumes_.size() ) : Author;
    }
    QString resume( const Work& Book, const Volume& Part )
    {
        if ( Part.availability_ == Availability::Offline )
            return QObject::tr( "연결 안 됨" );
        if ( Book.state_ == ReadState::Done || Part.reading_.state_ == ReadState::Done )
            return QObject::tr( "다시 읽기" );
        const bool Series = Book.volumes_.size() > 1;
        int Page = Part.reading_.position_.page_ + 1;
        if ( Page <= 0 && fraction( Part ) <= 0 )
            return completed( Book ) > 0 && Series ? QObject::tr( "%1 읽기" ).arg( number( Part ) ) : QObject::tr( "읽기" );
        const auto Where = Part.kind_ == Kind::Epub || Page <= 0
                               ? percent( Part )
                               : ( Part.episodic_ ? QObject::tr( "%1화" ) : QObject::tr( "%1쪽" ) ).arg( Page );
        return Series ? QObject::tr( "이어 읽기 · %1 %2" ).arg( number( Part ), Where )
                      : QObject::tr( "이어 읽기 · %1" ).arg( Where );
    }
    QStringList filterKeys()
    {
        return { "kind", "state", "genre", "author", "rate", "year" };
    }
    QString filterText( const QString& Key, const QString& Value )
    {
        const QHash<QString, QString> Names = {
            { "comic", QObject::tr( "만화" ) },        { "webtoon", QObject::tr( "웹툰" ) },
            { "epub", QObject::tr( "전자책" ) },       { "pdf", QObject::tr( "PDF" ) },
            { "reading", QObject::tr( "읽는 중" ) },   { "unread", QObject::tr( "안 읽음" ) },
            { "done", QObject::tr( "다 읽음" ) },      { "high", QObject::tr( "4점 이상" ) },
            { "low", QObject::tr( "3점 이하" ) },      { "none", QObject::tr( "매기지 않음" ) },
            { "2024+", QObject::tr( "2024년 이후" ) }, { "2020-2023", QObject::tr( "2020 ~ 2023년" ) },
            { "2019-", QObject::tr( "2019년 이전" ) } };
        return Key == "author" || Key == "genre" ? Value : Names.value( Value, Value );
    }
    QString chip( const Query& Value, const QString& Key )
    {
        QStringList Values;
        for ( auto& Code : Value.filters_.value( Key ) )
            Values << filterText( Key, Code );
        auto Name = QStringList{ QObject::tr( "종류" ), QObject::tr( "읽기 상태" ), QObject::tr( "장르" ),
                                 QObject::tr( "작가" ), QObject::tr( "별점" ),      QObject::tr( "나온 해" ) }
                        .value( filterKeys().indexOf( Key ) );
        return Values.isEmpty() ? Name : QObject::tr( "%1: %2" ).arg( Name, Values.join( ", " ) );
    }
    QStringList conditions( const Query& Value )
    {
        QStringList Result;
        for ( auto& Key : filterKeys() )
            if ( !Value.filters_.value( Key ).isEmpty() )
                Result << chip( Value, Key );
        if ( !Value.text_.isEmpty() )
            Result << QObject::tr( "찾기: %1" ).arg( Value.text_ );
        return Result;
    }

    Covers::Covers( BookPage* Owner ) : owner_( Owner )
    {
    }
    void Covers::Reset()
    {
        failed_.clear();
        pending_.clear();
    }
    void Covers::Put( const QString& Key, const QImage& Image )
    {
        // 원본이 교체되면 그 표지에서 만든 모든 배율의 축소본과 대표색도 폐기한다.
        shades_.remove( Key );
        if ( auto* Old = images_.object( Key ) )
        {
            QString Prefix = QString::number( Old->cacheKey() ) + "/";
            for ( const auto& Id : scaled_.keys() )
                if ( Id.startsWith( Prefix ) )
                    scaled_.remove( Id );
        }
        if ( pending_.contains( Key ) )
            received_[Key] = pending_.take( Key );
        if ( Image.isNull() )
        {
            failed_.insert( Key );
            images_.remove( Key );
        }
        else
        {
            failed_.remove( Key );
            images_.insert( Key, new QPixmap( QPixmap::fromImage( Image ) ), qMax( 1, int( Image.sizeInBytes() / 1024 ) ) );
        }
        owner_->update();
    }
    void Covers::request( const QString& Key, QSize Pixels )
    {
        if ( Key.isEmpty() || failed_.contains( Key ) || pending_.value( Key ).width() >= Pixels.width() )
            return;
        auto* Image = images_.object( Key );
        if ( Image && ( Image->width() >= Pixels.width() || received_.value( Key ).width() >= Pixels.width() ) )
            return;
        pending_[Key] = Pixels;
        QTimer::singleShot( 0, owner_, [this, Key, Pixels] {
            if ( pending_.value( Key ) == Pixels )
                emit owner_->coverRequested( { Key, Pixels } );
        } );
    }
    static double luminance( QColor C )
    {
        auto Linear = []( double X ) { return X <= .04045 ? X / 12.92 : std::pow( ( X + .055 ) / 1.055, 2.4 ); };
        return .2126 * Linear( C.redF() ) + .7152 * Linear( C.greenF() ) + .0722 * Linear( C.blueF() );
    }
    static QColor dominantColor( const QImage& Image, QColor Fallback )
    {
        struct Bin
        {
            int area_ = 0, r_ = 0, g_ = 0, b_ = 0;
            void add( QColor C )
            {
                ++area_;
                r_ += C.red();
                g_ += C.green();
                b_ += C.blue();
            }
        };
        // 색상환은 15도 간격이다. 인접한 세 구간을 함께 세어 그라데이션이 경계에서 갈리지 않게 한다.
        // 유채색은 색상과 RGB 최댓값·최솟값 차이로 묶는다. 명암만 다른 부분은 함께 집계하고,
        // 같은 색상각인 옅은 바탕과 진한 장식은 구분한다. 무채색은 밝기로 나눈다.
        Bin Hues[24 * 6], Grays[8];
        int Pixels = 0;
        for ( int Y = 0; Y < Image.height(); ++Y )
            for ( int X = 0; X < Image.width(); ++X )
            {
                auto C = Image.pixelColor( X, Y );
                if ( C.alpha() < 128 )
                    continue;
                ++Pixels;
                int Chroma = C.value() - std::min( { C.red(), C.green(), C.blue() } );
                if ( Chroma < 12 || C.hsvSaturation() < 21 || C.value() < 32 || C.lightness() > 220 )
                {
                    int Brightness = C.value() / 32;
                    for ( int J = qMax( 0, Brightness - 1 ); J <= qMin( 7, Brightness + 1 ); ++J )
                        Grays[J].add( C );
                }
                else
                {
                    int I = C.hsvHue() / 15;
                    int Band = Chroma / 48;
                    for ( int J = I - 1; J <= I + 1; ++J )
                        for ( int K = qMax( 0, Band - 1 ); K <= qMin( 5, Band + 1 ); ++K )
                            Hues[K * 24 + ( J + 24 ) % 24].add( C );
                }
            }
        if ( !Pixels )
            return Fallback;
        auto Largest = []( const auto& Bins ) {
            return *std::max_element( std::begin( Bins ), std::end( Bins ),
                                      []( const Bin& A, const Bin& B ) { return A.area_ < B.area_; } );
        };
        const auto Gray = Largest( Grays );
        const auto Hue = Largest( Hues );
        const auto& Pick = Hue.area_ >= Gray.area_ || Hue.area_ * 100 >= Pixels * 8 ? Hue : Gray;
        return QColor( Pick.r_ / Pick.area_, Pick.g_ / Pick.area_, Pick.b_ / Pick.area_ );
    }
    QColor Covers::Spine( const Work& Book )
    {
        QString Key;
        for ( const auto& V : Book.volumes_ )
            if ( !V.coverKey_.isEmpty() && V.availability_ != Availability::Pending )
            {
                Key = V.coverKey_;
                break;
            }
        if ( !shades_.contains( Key ) )
        {
            request( Key, { 48, 68 } );
            auto* Cover = images_.object( Key );
            QColor Ink = coverColor( Book );
            if ( Cover )
                Ink = dominantColor( Cover->toImage().scaled( 24, 34, Qt::IgnoreAspectRatio, Qt::SmoothTransformation ), Ink );
            // 흰 글자와 적어도 4.5:1의 대비가 남도록 밝기를 내린다.
            while ( luminance( Ink ) > 1.05 / 4.5 - .05 )
                Ink = Ink.darker( 105 );
            if ( Cover )
                shades_[Key] = Ink;
            return Ink;
        }
        return shades_.value( Key );
    }
    QPixmap Covers::DragCover( const Work& Book, int Index, qreal Scale )
    {
        QPixmap Pix( QSize( 84, 110 ) * Scale );
        Pix.setDevicePixelRatio( Scale );
        Pix.fill( Qt::transparent );
        QPainter P( &Pix );
        P.translate( 42, 55 );
        P.rotate( -3 );
        Paint( P, { -32, -45, 64, 91 }, Book, Book.volumes_.at( Index ) );
        return Pix;
    }
    void Covers::Paint( QPainter& P, const QRect& R, const Work& Book, const Volume& Part, bool Stack, bool Chosen, bool Marks,
                        bool ShowNumber )
    {
        // 연결이 끊긴 책은 책장에서만 흐리게 한다. 책 정보의 큰 표지는 그대로 보인다.
        const bool Away = Marks && Part.availability_ == Availability::Offline && R.width() >= 100;
        P.save();
        P.setRenderHints( QPainter::SmoothPixmapTransform | QPainter::Antialiasing );
        P.setPen( color( T::BtnLine ) );
        P.setBrush( color( T::Surface ) );
        if ( Stack )
        {
            P.drawRoundedRect( QRectF( R ).adjusted( 7.5, -8.5, 6.5, -.5 ), 2, 2 );
            P.drawRoundedRect( QRectF( R ).adjusted( 3.5, -4.5, 3.5, -.5 ), 2, 2 );
        }
        if ( Chosen )
        {
            P.setPen( QPen( color( T::Accent ), 3 ) );
            P.drawRoundedRect( QRectF( R ).adjusted( -1.5, -1.5, 1.5, 1.5 ), 4, 4 );
        }
        else if ( R.width() >= 64 )
        {
            P.setPen( Qt::NoPen );
            for ( int I = 5; I >= 0; --I )
            {
                P.setBrush( QColor( 23, 23, 15, 5 + ( 5 - I ) * 3 ) );
                P.drawRoundedRect( QRectF( R ).adjusted( -I, 2 - I, I, 2 + I ), 3 + I, 3 + I );
            }
            P.setBrush( Qt::NoBrush );
            P.setPen( QColor( 23, 23, 15, 56 ) );
            P.drawRoundedRect( QRectF( R ).adjusted( -.5, -.5, .5, .5 ), 3, 3 );
        }
        QPainterPath Path;
        Path.addRoundedRect( R, 2, 2 );
        P.setClipPath( Path, Qt::IntersectClip );
        auto Key = Part.coverKey_;
        // 묶음 대표 표지가 비어도 읽은 정도는 현재 권을 따른다.
        if ( Key.isEmpty() && !ShowNumber && Part.availability_ != Availability::Pending )
            for ( const auto& V : Book.volumes_ )
                if ( !V.coverKey_.isEmpty() )
                {
                    Key = V.coverKey_;
                    break;
                }
        auto Pixels = R.size() * P.device()->devicePixelRatioF();
        auto* Image = images_.object( Key );
        if ( Part.availability_ != Availability::Pending )
            request( Key, Pixels );
        if ( Image )
        {
            const auto Scale = P.device()->devicePixelRatioF();
            const QString Id = QString( "%1/%2/%3/%4/%5" )
                                   .arg( Image->cacheKey() )
                                   .arg( Pixels.width() )
                                   .arg( Pixels.height() )
                                   .arg( Scale )
                                   .arg( Away );
            auto* Thumb = scaled_.object( Id );
            if ( !Thumb )
            {
                auto Src = Image->toImage();
                QSize Crop = Pixels.scaled( Src.size(), Qt::KeepAspectRatio );
                QRect From( {}, Crop );
                From.moveCenter( Src.rect().center() );
                auto Reduced = Src.copy( From ).scaled( Pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation );
                if ( Away )
                    Reduced = Reduced.convertToFormat( QImage::Format_Grayscale8 );
                Thumb = new QPixmap( QPixmap::fromImage( Reduced ) );
                Thumb->setDevicePixelRatio( Scale );
                if ( !scaled_.insert( Id, Thumb, qMax( 1, int( Pixels.width() * Pixels.height() / 256 ) ) ) )
                    Thumb = nullptr;
            }
            if ( Thumb )
                P.drawPixmap( R.topLeft(), *Thumb );
        }
        else
        {
            bool Raw = Part.availability_ == Availability::Pending;
            // 표지가 없는 권도 책등과 같은 색이라야 한 작품으로 보인다.
            P.fillRect( R, Raw ? color( T::Head ) : Spine( Book ) );
            P.setPen( color( Raw ? T::Fg2 : T::OnAccent ) );
            P.setFont( face( 15, true ) );
            if ( R.width() >= 100 )
            {
                const QFontMetricsF Metrics( P.font() );
                const int Width = R.width() - 20;
                int Y = R.y() + 12;
                QString Row;
                auto Flush = [&] {
                    P.drawText( QRect( R.left() + 10, Y, Width, 20 ), Qt::AlignCenter, Row );
                    Row.clear();
                    Y += 20;
                };
                for ( auto Word : Book.metadata_.title_.simplified().split( ' ', Qt::SkipEmptyParts ) )
                {
                    if ( Y >= R.bottom() - 8 )
                        break;
                    if ( !Row.isEmpty() && Metrics.horizontalAdvance( Row + " " + Word ) > Width )
                        Flush();
                    if ( !Row.isEmpty() )
                        Row += " ";
                    for ( const auto& C : Word )
                    {
                        if ( !Row.isEmpty() && Metrics.horizontalAdvance( Row + C ) > Width )
                            Flush();
                        Row += C;
                    }
                }
                if ( !Row.isEmpty() )
                    Flush();
            }
            if ( ShowNumber )
            {
                P.setFont( face( R.width() < 100 ? 24 : 28, true ) );
                P.drawText( R.adjusted( 0, 0, 0, -8 ), Qt::AlignHCenter | ( R.width() < 100 ? Qt::AlignVCenter : Qt::AlignBottom ),
                            Part.metadata_.number_ );
            }
        }
        if ( Away )
            P.fillRect( R, alpha( color( T::Surface ), 145 ) );
        if ( Marks && Part.reading_.state_ == ReadState::Done )
        {
            QRect Dot( R.right() - 23, R.bottom() - 23, 20, 20 );
            P.setPen( Qt::NoPen );
            P.setBrush( QColor( 0x1c, 0x7a, 0x32 ) );
            P.drawEllipse( Dot );
            P.setPen( QPen( Qt::white, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin ) );
            P.drawPolyline(
                QPolygon( { Dot.topLeft() + QPoint( 6, 10 ), Dot.topLeft() + QPoint( 9, 13 ), Dot.topLeft() + QPoint( 14, 7 ) } ) );
        }
        else if ( Marks && fraction( Part ) > 0 )
        {
            P.fillRect( R.left(), R.bottom() - 5, R.width(), 6, QColor( 23, 23, 15, 158 ) );
            P.fillRect( R.left(), R.bottom() - 5, qRound( R.width() * fraction( Part ) ), 6, QColor::fromRgb( 0x6fa0f2 ) );
        }
        P.restore();
    }
    CoverWidget::CoverWidget( Covers* Cache, const Work& Book, int Index, QSize Size, bool Stack, bool Current, bool Marks )
        : cache_( Cache ), book_( Book ), index_( Index ), stack_( Stack ), current_( Current ), marks_( Marks )
    {
        // 묶음의 가장 뒤쪽 선은 표지 위 8.5픽셀에 그린다.
        setContentsMargins( 8, 9, 8, 8 );
        setFixedSize( Size.grownBy( contentsMargins() ) );
        setAccessibleName( QObject::tr( "%1 %2" ).arg( Book.metadata_.title_, number( Book.volumes_.at( Index ) ) ) );
        setFocusPolicy( Marks ? Qt::StrongFocus : Qt::NoFocus );
    }
    void CoverWidget::paintEvent( QPaintEvent* )
    {
        QPainter P( this );
        cache_->Paint( P, contentsRect(), book_, book_.volumes_[index_], stack_, current_ || hasFocus(), marks_, marks_ );
    }
}
