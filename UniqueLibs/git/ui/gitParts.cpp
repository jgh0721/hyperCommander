#include "stdafx.h"
#include "gitParts.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/areaFontBinding.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "UniqueLibs/fileIconService.hpp"

/// 공통 라이브러리
#include "commonLibs/view/listIconSize.hpp"

/// 외부 라이브러리
#include <fmstyle/MenuIcons.h>
#include <fmstyle/Glyphs.h>
#include <fmstyle/StylePaint.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/FlexLayout.h>
#include <fmwidgets/Label.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QHelpEvent>
#include <QHBoxLayout>
#include <QIconEngine>
#include <QKeyEvent>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScrollBar>
#include <QStyleOptionHeader>
#include <QToolTip>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
    namespace fs = fm::style;

    // ---- 작업 스레드
    Result<std::shared_ptr<Repository>> OpenRepository( const QString& Path, const QString& Id, const QJsonObject& Settings, const OperationContext& Context )
    {
        return Id.isEmpty() ? Repository::Open( Path, Settings, Context ) : Repository::OpenId( Id, Settings, Context );
    }

    QThreadPool* Pool()
    {
        // 앱과 함께 사라지면서 남은 조회가 끝나기를 기다린다. 조회는 모두 취소를 확인하므로 오래 걸리지 않는다.
        static QPointer<QThreadPool> Value;
        if( !Value ) {
            Value = new QThreadPool( QCoreApplication::instance() );
            Value->setObjectName( QStringLiteral( "hc.git.ui" ) );
            Value->setMaxThreadCount( 6 );
            Value->setExpiryTimeout( 30000 );
        }
        return Value;
    }

    void Retire( std::shared_ptr<const void> Value )
    {
        if( Value ) Pool()->start( [Value = std::move( Value )]() mutable { Value.reset(); } );
    }

    TrustWatch::TrustWatch( QObject* Parent ) : QObject( Parent ), work_( new Latest( this ) )
    {
        connect( &RepositoryRegistry::Shared(), &RepositoryRegistry::sigChanged, this, [this] { check(); } );
    }

    TrustWatch::Target TrustWatch::Of( const Result<std::shared_ptr<Repository>>& Opened )
    {
        if( !Opened.HasValue() ) return Opened.Failure().code_ == code::Untrusted ? Target{ QString::fromStdString( Opened.Failure().nativePath_ ), true } : Target{};
        const auto& Info = Opened.Value()->Info();
        const auto Root = Info.workTree_.isEmpty() ? Info.gitDirectory_ : Info.workTree_;
        const auto Found = FindCandidate( Root, true );
        return Found && Found->ownedByOther_ ? Target{ Root, false } : Target{};
    }

    void TrustWatch::Start( const Target& Value ) { target_ = Value; check(); }
    void TrustWatch::Stop() { work_->Cancel(); target_ = {}; }

    void TrustWatch::check()
    {
        if( target_.root_.isEmpty() ) return;
        work_->Run( [Root = target_.root_]( const OperationContext& ) { return RepositoryRegistry::Shared().IsTrusted( Root ); }, [this]( const bool Trusted ) {
            if( Trusted != target_.blocked_ ) return;
            target_.blocked_ = !Trusted;
            emit sigChanged();
        } );
    }

    OperationContext MakeContext( std::stop_token Stop, const std::chrono::seconds Limit )
    {
        OperationContext Result;
        Result.stopToken_ = std::move( Stop );
        Result.deadline_ = std::chrono::steady_clock::now() + Limit;
        return Result;
    }

    // ---- 글
    QString ShortDate( const QDateTime& At )
    {
        if( !At.isValid() ) return {};
        const auto Local = At.toLocalTime();
        return Local.toString( Local.date().year() == QDate::currentDate().year() ? QStringLiteral( "MM-dd HH:mm" ) : QStringLiteral( "yyyy-MM-dd" ) );
    }

    QString FullDate( const QDateTime& At )
    {
        return At.isValid() ? At.toLocalTime().toString( QStringLiteral( "yyyy-MM-dd HH:mm" ) ) : QString();
    }

    QString SizeText( const qint64 Bytes )
    {
        if( Bytes < 1024 ) return QStringLiteral( "%1 B" ).arg( QLocale().toString( qMax<qint64>( 0, Bytes ) ) );
        return QLocale().formattedDataSize( Bytes, 2, QLocale::DataSizeTraditionalFormat ).replace( QStringLiteral( "kB" ), QStringLiteral( "KB" ) );
    }

    QString NativePath( const RepoPath& Path )
    {
        return DisplayPath( Path ).replace( '/', '\\' );
    }

    namespace
    {
        QString realPath( const QString& Path )
        {
            const auto Native = QDir::toNativeSeparators( QDir::cleanPath( Path ) );
            const auto Folder = CreateFileW( reinterpret_cast<LPCWSTR>( Native.utf16() ), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr );
            if( Folder == INVALID_HANDLE_VALUE ) return Native;
            std::wstring Name( 32768, L'\0' );
            const auto Length = GetFinalPathNameByHandleW( Folder, Name.data(), DWORD( Name.size() ), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS );
            CloseHandle( Folder );
            return Length && Length < Name.size() ? QString::fromWCharArray( Name.data(), Length ) : Native;
        }
    }

    RepoPath FolderInside( const RepositoryInfo& Info, const QString& Path )
    {
        if( Info.bare_ || Info.workTree_.isEmpty() || Path.isEmpty() ) return {};
        const auto within = []( const QString& Folder, QString Root ) -> std::optional<QString> {
            if( !Root.endsWith( '\\' ) ) Root += '\\';
            if( Folder.compare( QStringView( Root ).chopped( 1 ), Qt::CaseInsensitive ) == 0 ) return QString();
            return Folder.startsWith( Root, Qt::CaseInsensitive ) ? std::optional( Folder.mid( Root.size() ) ) : std::nullopt;
        };
        const auto Folder = realPath( Path );
        const auto Found = within( Folder, realPath( Info.workTree_ ) );
        if( !Found || within( Folder, realPath( Info.gitDirectory_ ) ) ) return {};
        return QString( *Found ).replace( '\\', '/' ).toUtf8();
    }

    QString FileName( const RepoPath& Path )
    {
        return DisplayPath( Path.mid( Path.lastIndexOf( '/' ) + 1 ) );
    }

    QString Subject( const Commit& Value )
    {
        // 제목에 든 제어 문자와 글 방향을 바꾸는 문자는 옆 칸의 글까지 어지럽힌다. 아주 긴 제목은 그릴 만큼만 남긴다.
        auto Text = Value.subject_.left( 1000 );
        Text.removeIf( []( const QChar Letter ) { return ( Letter >= QChar( 0x202A ) && Letter <= QChar( 0x202E ) ) || ( Letter >= QChar( 0x2066 ) && Letter <= QChar( 0x2069 ) ); } );
        for( auto& Letter : Text ) if( Letter.category() == QChar::Other_Control ) Letter = ' ';
        Text = Text.trimmed();
        return Text.isEmpty() ? QCoreApplication::translate( "hc::git::ui", "(제목 없음)" ) : Text;
    }

    QString Called( const QString& Word )
    {
        const auto Final = hc::ui::FinalConsonant( Word );
        return Word + ( !Final ? QStringLiteral( "이라는(라는)" ) : *Final ? QStringLiteral( "이라는" ) : QStringLiteral( "라는" ) );
    }

    // ---- 그림
    void PaintPicture( QPainter* Painter, const Picture Which, const QRectF& Rect, const QColor& Color )
    {
        if( Which == Picture::Commit ) { fs::paintMenuIcon( Painter, u"commit", Rect, Color ); return; }
        // 16 격자의 1 px 선. 메뉴 아이콘 표에 없는 그림만 여기서 그린다.
        const qreal Scale = Rect.width() / 16.0;
        Painter->save();
        Painter->setRenderHint( QPainter::Antialiasing );
        Painter->translate( Rect.topLeft() ); Painter->scale( Scale, Scale );
        Painter->setPen( QPen( Color, qMax( 1.0, 1.2 / qMax( 1.0, Scale / 1.6 ) ), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin ) );
        Painter->setBrush( Qt::NoBrush );
        switch( Which ) {
        case Picture::Cloud: {
            QPainterPath Path( QPointF( 4.5, 12.5 ) );
            Path.cubicTo( 0.7, 12.5, 0.7, 7.6, 4.1, 7.3 );
            Path.cubicTo( 4.2, 2.6, 10.6, 2.2, 11.4, 6.5 );
            Path.cubicTo( 15.6, 6.3, 15.6, 12.5, 11.6, 12.5 );
            Path.closeSubpath();
            Painter->drawPath( Path );
            break;
        }
        case Picture::Chain:
            Painter->translate( 8, 8 ); Painter->rotate( -45 );
            Painter->drawRoundedRect( QRectF( -7, -2.4, 7.6, 4.8 ), 2.4, 2.4 );
            Painter->drawRoundedRect( QRectF( -0.6, -2.4, 7.6, 4.8 ), 2.4, 2.4 );
            break;
        case Picture::Download:
            Painter->drawLine( QPointF( 8, 2.5 ), QPointF( 8, 10.5 ) );
            Painter->drawPolyline( QPolygonF{ { 5, 7.5 }, { 8, 10.5 }, { 11, 7.5 } } );
            Painter->drawLine( QPointF( 3.5, 13.5 ), QPointF( 12.5, 13.5 ) );
            break;
        case Picture::Wrong:
            Painter->drawEllipse( QPointF( 8, 8 ), 6.2, 6.2 );
            Painter->drawLine( QPointF( 6, 6 ), QPointF( 10, 10 ) ); Painter->drawLine( QPointF( 10, 6 ), QPointF( 6, 10 ) );
            break;
        }
        Painter->restore();
    }

    namespace
    {
        class PictureEngine final : public QIconEngine
        {
        public:
            PictureEngine( const Picture Which, const QWidget* Widget ) : which_( Which ), widget_( Widget ) {}
            void paint( QPainter* Painter, const QRect& Rect, const QIcon::Mode Mode, QIcon::State ) override
            {
                const auto& Colors = widget_ ? fs::themeColorsFor( widget_ ) : fs::ThemeManager::instance().colors();
                const auto Ink = which_ == Picture::Download ? Token::OnAccent : Token::Fg;
                PaintPicture( Painter, which_, Rect, Colors[ Mode == QIcon::Disabled ? Token::Fg3 : Ink ] );
            }
            QPixmap pixmap( const QSize& Size, const QIcon::Mode Mode, const QIcon::State State ) override { return scaledPixmap( Size, Mode, State, 1.0 ); }
            QPixmap scaledPixmap( const QSize& Size, const QIcon::Mode Mode, const QIcon::State State, qreal ) override
            {
                QPixmap Result( Size ); Result.fill( Qt::transparent );
                QPainter Painter( &Result );
                paint( &Painter, QRect( QPoint(), Size ), Mode, State );
                return Result;
            }
            QIconEngine* clone() const override { return new PictureEngine( *this ); }
        private:
            Picture                 which_;
            QPointer<const QWidget> widget_;
        };
    }

    void MakeSmall( fm::ui::Button* Button )
    {
        Button->setCompact( true );
        const auto apply = [Button] { Button->setFont( fs::pixelFont( QApplication::font(), 12 ) ); };
        apply(); QObject::connect( &fs::ThemeManager::instance(), &fs::ThemeManager::fontsChanged, Button, apply );
    }

    void MakeSmallMenu( fm::ui::Button* Button, QMenu* Menu )
    {
        MakeSmall( Button );
        QObject::connect( Button, &QPushButton::clicked, Menu, [Button, Menu] { Menu->popup( Button->mapToGlobal( QPoint( 0, Button->height() ) ) ); } );
        QObject::connect( &fs::ThemeManager::instance(), &fs::ThemeManager::fontsChanged, Button, [Button] { SetMenuText( Button, Button->property( "hc.menuText" ).toString() ); } );
    }

    void SetMenuText( fm::ui::Button* Button, const QString& Text )
    {
        Button->setProperty( "hc.menuText", Text ); Button->setText( Text + QStringLiteral( " \u25be" ) );
        Button->setAccessibleName( QString( Text ).remove( '&' ) );
        // 테두리 1 + 안쪽 8 을 양쪽에 둔다. 공용 작은 단추의 12 는 이 단추에 쓰면 글과 화살표가 시안보다 떨어져 보인다.
        Button->setFixedWidth( QFontMetrics( fs::pixelFont( QApplication::font(), 12 ) ).size( Qt::TextShowMnemonic, Button->text() ).width() + 18 );
    }

    fm::ui::FlexLayout* WrapRow( QWidget* Owner )
    {
        using F = fm::ui::FlexLayout;
        auto* Result = new F( F::Direction::Row, Owner );
        Result->setWrap( F::Wrap::Wrap ); Result->setAlignItems( F::Align::Center ); Result->setGap( 8 );
        return Result;
    }

    void UseBodyFont( QWidget* Widget )
    {
        // 공용 위젯은 테마 · 팔레트 · 글꼴이 바뀔 때마다 제 크기로 되돌린다. 바뀐 자리에서 바로 다시 맞춘다.
        class Keeper final : public QObject
        {
        public:
            using QObject::QObject;
            static void apply( QWidget* Widget )
            {
                const auto Wanted = QApplication::font(), Now = Widget->font();
                if( Now.pixelSize() != Wanted.pixelSize() || !qFuzzyCompare( Now.pointSizeF(), Wanted.pointSizeF() ) || Now.weight() != Wanted.weight() ) Widget->setFont( Wanted );
            }
        protected:
            bool eventFilter( QObject* Object, QEvent* Event ) override
            {
                if( Event->type() == QEvent::FontChange ) apply( static_cast<QWidget*>( Object ) );
                return false;
            }
        };
        Keeper::apply( Widget );
        Widget->installEventFilter( new Keeper( Widget ) );
        QObject::connect( &fs::ThemeManager::instance(), &fs::ThemeManager::fontsChanged, Widget, [Widget] { Keeper::apply( Widget ); } );
    }

    QIcon PictureIcon( const Picture Which, const QWidget* Widget )
    {
        return QIcon( new PictureEngine( Which, Widget ) );
    }

    IconSignals& FileIcons()
    {
        // 화면마다 따로 구독하지 않고 하나로 묶는다. 셸 설정이 바뀌면 서비스가 다시 읽고 여기로 알린다.
        static QPointer<IconSignals> Value;
        if( !Value ) {
            auto& Service = hc::icons::FileIconService::Instance();
            Value = new IconSignals; Value->setParent( &Service );
            Service.Subscribe( Value, [] { if( Value ) emit Value->sigReady(); } );
            // 확장자 아이콘은 셸이 알려 줄 때만 바뀐다. 시간이 지났다고 뒤에서 되풀이해 읽지 않는다.
            Service.SetAutomaticRefresh( Value, false );
        }
        return *Value;
    }

    namespace
    {
        class FileEngine final : public QIconEngine
        {
        public:
            explicit FileEngine( QString Extension ) : extension_( std::move( Extension ) ) {}
            void paint( QPainter* Painter, const QRect& Rect, QIcon::Mode, QIcon::State ) override
            {
                const auto Ratio = Painter->device() ? Painter->device()->devicePixelRatioF() : 1.0;
                Painter->save(); Painter->setRenderHint( QPainter::SmoothPixmapTransform );
                Painter->drawPixmap( Rect, read( qCeil( Rect.width() * Ratio ) ) );
                Painter->restore();
            }
            QPixmap pixmap( const QSize& Size, const QIcon::Mode Mode, const QIcon::State State ) override { return scaledPixmap( Size, Mode, State, 1.0 ); }
            QPixmap scaledPixmap( const QSize& Size, QIcon::Mode, QIcon::State, qreal ) override { return read( Size.width() ); }
            QIconEngine* clone() const override { return new FileEngine( *this ); }
        private:
            QPixmap read( const int Pixels ) const
            {
                auto& Service = hc::icons::FileIconService::Instance(); auto* Owner = &FileIcons();
                hc::icons::Request Query; Query.kind_ = hc::icons::Kind::Associated; Query.extension_ = extension_; Query.pixels_ = Pixels;
                const auto Found = Service.Read( Query, Owner );
                return Found.pixmap_.isNull() ? Service.DefaultIcon( false, Pixels, true, Owner ) : Found.pixmap_;
            }
            QString                 extension_;
        };
    }

    void PaintCheck( QPainter* Painter, const QRectF& Rect, const QColor& Color )
    {
        Painter->save(); Painter->setRenderHint( QPainter::Antialiasing );
        Painter->translate( Rect.topLeft() ); Painter->scale( Rect.width() / 16.0, Rect.height() / 16.0 );
        Painter->setBrush( Qt::NoBrush );
        Painter->setPen( QPen( Color, 1.0 ) ); Painter->drawEllipse( QRectF( 1.5, 1.5, 13, 13 ) );
        Painter->setPen( QPen( Color, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin ) );
        Painter->drawPolyline( QPolygonF{ QPointF( 5.2, 8.4 ), QPointF( 7.2, 10.4 ), QPointF( 10.9, 6.0 ) } );
        Painter->restore();
    }

    CheckMark::CheckMark( QWidget* Parent ) : QWidget( Parent )
    {
        setFixedSize( 16, 16 );
        connect( &fs::ThemeManager::instance(), &fs::ThemeManager::changed, this, qOverload<>( &QWidget::update ) );
    }

    void CheckMark::SetChecked( const bool Value ) { checked_ = Value; update(); }

    void CheckMark::paintEvent( QPaintEvent* )
    {
        if( !checked_ ) return;
        QPainter Painter( this );
        PaintCheck( &Painter, rect(), fs::themeColorsFor( this )[ Token::Ok ] );
    }

    QIcon FileIcon( const QString& Name )
    {
        // 폴더 이름의 점을 확장자로 보지 않는다( dir.v1/README ).
        return QIcon( new FileEngine( QFileInfo( Name.mid( Name.lastIndexOf( '/' ) + 1 ) ).suffix().toLower() ) );
    }

    QColor TagColor( const fs::ThemeColors& Colors )
    {
        return Colors[ Token::Surface ].lightnessF() < 0.5 ? QColor( 0xe8, 0xb4, 0x5a ) : QColor( 0x9a, 0x65, 0x00 );
    }

    // ---- 목록
    RowSignals& RowSignals::Shared()
    {
        static RowSignals Value;
        return Value;
    }

    void RowSignals::Set( const Density Value )
    {
        if( std::exchange( value_, Value ) != Value ) emit sigChanged();
    }

    int RowHeight( const QWidget* Widget )
    {
        // 파일 목록과 같은 단계: 조밀 -2, 여유 +4. 글꼴이 커지면 그만큼 자란다.
        const int Extra = RowSignals::Shared().Value() == Density::Compact ? -2 : RowSignals::Shared().Value() == Density::Relaxed ? 4 : 0;
        return qMax( 24, Widget->fontMetrics().height() + 12 ) + Extra;
    }

    QFont ListMono()
    {
        if( hc::theme::customCodeFont ) return *hc::theme::customCodeFont;
        return hc::theme::screenCode ? QApplication::font() : fs::monoFontDelta( 1 );
    }

    RowHeader::RowHeader( const int Inset, QWidget* Parent ) : QHeaderView( Qt::Horizontal, Parent ), inset_( Inset )
    {
        setHighlightSections( false ); setSectionsMovable( false ); setSectionsClickable( false );
        setMinimumSectionSize( 40 );
    }

    void RowHeader::paintSection( QPainter* Painter, const QRect& Rect, const int Section ) const
    {
        if( !Rect.isValid() ) return;
        QStyleOptionHeader Option; initStyleOption( &Option );
        Option.rect = Rect; initStyleOptionForIndex( &Option, Section );
        Painter->save();
        style()->drawControl( QStyle::CE_HeaderSection, &Option, Painter, this );
        const bool Right = model() && model()->headerData( Section, Qt::Horizontal, Qt::TextAlignmentRole ).toInt() & Qt::AlignRight;
        const auto Content = Rect.adjusted( Right ? 4 : inset_, 0, Right ? -inset_ : -4, -1 );
        Painter->setPen( fs::themeColorsFor( this )[ Token::Fg ] );
        Painter->drawText( Content, ( Right ? Qt::AlignRight : Qt::AlignLeft ) | Qt::AlignVCenter, fontMetrics().elidedText( Option.text, Qt::ElideRight, Content.width() ) );
        Painter->restore();
    }

    namespace
    {
        /// 세로 스크롤 막대 위의 머리 띠. 표의 머리는 내용 폭까지만 그리므로, 막대가 있으면 이 조각이 오른쪽 끝까지 잇는다.
        class HeaderTail final : public QWidget
        {
        public:
            HeaderTail( QHeaderView* Header, QWidget* Parent ) : QWidget( Parent ), header_( Header ) { setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Fixed ); }
            QSize sizeHint() const override { return QSize( 1, header_->isHidden() ? 0 : header_->height() ); }
            QSize minimumSizeHint() const override { return sizeHint(); }
        protected:
            void paintEvent( QPaintEvent* ) override
            {
                QPainter Painter( this );
                QStyleOptionHeader Option; Option.initFrom( header_ ); Option.orientation = Qt::Horizontal; Option.position = QStyleOptionHeader::End; Option.section = header_->count() - 1;
                Option.rect = rect();
                header_->style()->drawControl( QStyle::CE_HeaderSection, &Option, &Painter, header_ );
            }
        private:
            QHeaderView*            header_;
        };
    }

    RowList::RowList( const int Inset, QWidget* Parent ) : QTableView( Parent ), inset_( Inset )
    {
        setFrameShape( QFrame::NoFrame );
        setHorizontalHeader( new RowHeader( Inset, this ) );
        verticalHeader()->hide(); verticalHeader()->setSectionResizeMode( QHeaderView::Fixed );
        setShowGrid( false ); setWordWrap( false ); setCornerButtonEnabled( false ); setTabKeyNavigation( false );
        setSelectionBehavior( SelectRows ); setSelectionMode( SingleSelection ); setEditTriggers( NoEditTriggers );
        setHorizontalScrollBarPolicy( Qt::ScrollBarAlwaysOff ); setVerticalScrollMode( ScrollPerItem );
        setItemDelegate( new RowDelegate( this ) );
        hc::theme::BindSystemGridFont( this );
        connect( horizontalHeader(), &QHeaderView::sectionResized, this, [this]( const int Index, int, const int Size ) { if( Size > 0 && Index != stretch_ && Index < widths_.size() ) widths_[ Index ] = Size; } );
        connect( &RowSignals::Shared(), &RowSignals::sigChanged, this, [this] { applyRows(); } );
        connect( &fs::ThemeManager::instance(), &fs::ThemeManager::changed, viewport(), qOverload<>( &QWidget::update ) );
        connect( &FileIcons(), &IconSignals::sigReady, viewport(), qOverload<>( &QWidget::update ) );
        tail_ = new HeaderTail( horizontalHeader(), this ); tail_->setObjectName( QStringLiteral( "hc.git.headerTail" ) );
        addScrollBarWidget( tail_, Qt::AlignTop );
        applyRows();
    }

    void RowList::applyRows()
    {
        if( applying_ ) return;
        const QScopedValueRollback Guard( applying_, true );
        const int Height = RowHeight( this );
        verticalHeader()->setMinimumSectionSize( Height ); verticalHeader()->setDefaultSectionSize( Height );
        horizontalHeader()->setFont( font() );
        horizontalHeader()->setFixedHeight( qMax( 32, fontMetrics().height() + 12 ) );
        if( tail_ ) tail_->updateGeometry();
        // 제품 파일 목록과 같은 표로 고른다: 줄 높이 32면 24.
        const int Icon = hc::view::ListIconSize( Height, false ); setIconSize( QSize( Icon, Icon ) );
    }

    void RowList::SetOptional( const QList<int>& Columns ) { optional_ = Columns; fitColumns(); }

    void RowList::fitColumns()
    {
        constexpr int Readable = 120;
        if( optional_.isEmpty() || widths_.size() != horizontalHeader()->count() ) return;
        int Rest = viewport()->width();
        for( int Index = 0; Index < widths_.size(); ++Index ) if( Index != stretch_ ) Rest -= widths_[ Index ];
        for( const int Index : std::as_const( optional_ ) ) {
            const bool Hide = Rest < Readable;
            if( Hide ) Rest += widths_[ Index ];
            if( isColumnHidden( Index ) != Hide ) setColumnHidden( Index, Hide );
        }
    }

    void RowList::SetColumns( const QList<int>& Widths, const int Stretch )
    {
        auto* Header = horizontalHeader();
        stretch_ = Stretch; widths_ = Widths; widths_.resize( Header->count() );
        for( int Index = 0; Index < Widths.size() && Index < Header->count(); ++Index ) {
            Header->setSectionResizeMode( Index, Index == Stretch ? QHeaderView::Stretch : QHeaderView::Interactive );
            if( Index != Stretch && Widths[ Index ] > 0 ) { widths_[ Index ] = qBound( 40, Widths[ Index ], 1200 ); Header->resizeSection( Index, widths_[ Index ] ); }
        }
        fitColumns();
    }

    QList<int> RowList::Columns() const
    {
        QList<int> Result;
        for( int Index = 0; Index < horizontalHeader()->count(); ++Index ) Result.append( isColumnHidden( Index ) ? widths_.value( Index ) : horizontalHeader()->sectionSize( Index ) );
        return Result;
    }

    void RowList::SelectRow( const int Row, const bool Scroll )
    {
        if( !model() || Row < 0 || Row >= model()->rowCount() ) return;
        const auto Index = model()->index( Row, 0 );
        // 고른 줄을 옮기는 일과 화면을 움직이는 일을 나눈다. 배경에서 새로 읽은 뒤에는 보던 자리를 지켜야 한다.
        const bool Auto = hasAutoScroll();
        setAutoScroll( Scroll );
        setCurrentIndex( Index );
        setAutoScroll( Auto );
        viewport()->update();
    }

    void RowList::paintEvent( QPaintEvent* Event )
    {
        QTableView::paintEvent( Event );
        const auto Current = currentIndex();
        if( !Current.isValid() ) return;
        const auto Row = visualRect( Current.siblingAtColumn( 0 ) );
        const QRect Frame( 0, Row.top(), viewport()->width(), Row.height() );
        if( !Frame.intersects( Event->rect() ) ) return;
        QPainter Painter( viewport() );
        const int Width = strong_ || hasFocus() ? 2 : 1;
        const auto Color = fs::themeColorsFor( this )[ Token::Focus ];
        Painter.fillRect( Frame.left(), Frame.top(), Frame.width(), Width, Color );
        Painter.fillRect( Frame.left(), Frame.bottom() - Width + 1, Frame.width(), Width, Color );
        Painter.fillRect( Frame.left(), Frame.top(), Width, Frame.height(), Color );
        Painter.fillRect( Frame.right() - Width + 1, Frame.top(), Width, Frame.height(), Color );
    }

    void RowList::focusInEvent( QFocusEvent* Event )
    {
        // Qt의 목록은 포커스를 받으면 첫 줄을 지금 줄로 삼는다. 고르는 것이 곧 답인 자리에서는 그 부분을 건너뛴다.
        if( pickOnFocus_ || currentIndex().isValid() ) QTableView::focusInEvent( Event ); else QAbstractScrollArea::focusInEvent( Event );
        if( pickOnFocus_ && !currentIndex().isValid() && model() && model()->rowCount() ) SelectRow( 0 );
        viewport()->update();
    }

    void RowList::focusOutEvent( QFocusEvent* Event )
    {
        QTableView::focusOutEvent( Event );
        viewport()->update();
    }

    void RowList::keyPressEvent( QKeyEvent* Event )
    {
        const auto Modifiers = Event->modifiers() & ~Qt::KeypadModifier;
        const int Rows = model() ? model()->rowCount() : 0;
        if( Rows && Modifiers == Qt::NoModifier ) {
            // 표의 기본 동작은 같은 줄의 첫 칸 · 끝 칸이다. 한 줄이 한 항목이므로 처음과 끝 줄로 보낸다.
            if( Event->key() == Qt::Key_Home ) return SelectRow( 0 );
            if( Event->key() == Qt::Key_End ) return SelectRow( Rows - 1 );
            if( ( Event->key() == Qt::Key_Return || Event->key() == Qt::Key_Enter ) && opened_ && currentIndex().isValid() ) return opened_( CurrentRow() );
        }
        // Ctrl · Alt 조합은 창의 명령이다. 표가 먼저 먹으면 Ctrl+C 가 셀의 글을 복사한다.
        if( Modifiers & ( Qt::ControlModifier | Qt::AltModifier ) ) { Event->ignore(); return; }
        if( Event->key() == Qt::Key_Left || Event->key() == Qt::Key_Right ) { Event->ignore(); return; }
        QTableView::keyPressEvent( Event );
    }

    void RowList::mouseDoubleClickEvent( QMouseEvent* Event )
    {
        const auto Index = indexAt( Event->position().toPoint() );
        if( Event->button() == Qt::LeftButton && Index.isValid() && opened_ ) return opened_( Index.row() );
        QTableView::mouseDoubleClickEvent( Event );
    }

    void RowList::contextMenuEvent( QContextMenuEvent* Event )
    {
        if( !menu_ ) return QTableView::contextMenuEvent( Event );
        if( Event->reason() == QContextMenuEvent::Keyboard ) {
            // 메뉴 키는 창 가운데가 아니라 고른 줄 옆에 연다.
            if( !currentIndex().isValid() ) return;
            const auto Row = visualRect( currentIndex() );
            return menu_( CurrentRow(), viewport()->mapToGlobal( QPoint( qMin( 40, Row.width() ), Row.bottom() ) ) );
        }
        const auto Index = indexAt( viewport()->mapFromGlobal( Event->globalPos() ) );
        if( Index.isValid() ) menu_( Index.row(), Event->globalPos() );
    }

    void RowList::currentChanged( const QModelIndex& Current, const QModelIndex& Previous )
    {
        QTableView::currentChanged( Current, Previous );
        viewport()->update();
        if( Current.row() != Previous.row() && Current.isValid() && picked_ ) picked_( Current.row() );
    }

    void RowList::changeEvent( QEvent* Event )
    {
        QTableView::changeEvent( Event );
        if( Event->type() == QEvent::FontChange ) applyRows();
    }

    void RowList::resizeEvent( QResizeEvent* Event )
    {
        QTableView::resizeEvent( Event );
        fitColumns();
        if( Event->oldSize().height() <= 0 && currentIndex().isValid() ) scrollTo( currentIndex() );
    }

    int ChipWidth( const Chip& Value )
    {
        const bool Note = Value.kind_ == Chip::Kind::Note;
        const auto Font = fs::pixelFont( QApplication::font(), Note ? 11 : 12, Note ? QFont::Normal : QFont::DemiBold );
        return qMin( 260, QFontMetrics( Font ).horizontalAdvance( Value.text_ ) + ( Note ? 16 : 18 ) );
    }

    void PaintChip( QPainter* Painter, const QRect& Rect, const Chip& Value, const fs::ThemeColors& Colors )
    {
        const bool Note = Value.kind_ == Chip::Kind::Note;
        Painter->save();
        Painter->setRenderHint( QPainter::Antialiasing );
        if( Note ) {
            Painter->setPen( Qt::NoPen ); Painter->setBrush( Colors[ Token::Head ] );
            Painter->drawRoundedRect( Rect, Rect.height() / 2.0, Rect.height() / 2.0 );
        } else {
            Painter->setPen( Value.kind_ == Chip::Kind::Tag ? TagColor( Colors ) : Colors[ Value.kind_ == Chip::Kind::Branch ? Token::Accent : Token::BtnLine ] ); Painter->setBrush( Colors[ Token::Surface ] );
            Painter->drawRoundedRect( QRectF( Rect ).adjusted( 0.5, 0.5, -0.5, -0.5 ), 3.5, 3.5 );
        }
        Painter->setFont( fs::pixelFont( QApplication::font(), Note ? 11 : 12, Note ? QFont::Normal : QFont::DemiBold ) );
        Painter->setPen( Value.kind_ == Chip::Kind::Tag ? TagColor( Colors ) : Colors[ Value.kind_ == Chip::Kind::Branch ? Token::AccentFg : Token::Fg2 ] );
        const auto Inner = Rect.adjusted( 8, 0, -8, 0 );
        Painter->drawText( Inner, Qt::AlignCenter, Painter->fontMetrics().elidedText( Value.text_, Qt::ElideMiddle, Inner.width() ) );
        Painter->restore();
    }

    RowDelegate::RowDelegate( RowList* List ) : QStyledItemDelegate( List ), list_( List )
    {
    }

    void RowDelegate::paintRow( QPainter* Painter, const QStyleOptionViewItem& Option ) const
    {
        const auto& Colors = fs::themeColorsFor( list_ );
        Painter->fillRect( Option.rect, Colors[ Option.state & QStyle::State_Selected ? Token::AccentSoft : Token::Surface ] );
    }

    namespace
    {
        constexpr int ChipHeight = 20, NoteHeight = 16, Gap = 8;

        QFont cellFont( const Cell& Value, const QFont& Base )
        {
            auto Result = Value.mono_ ? ListMono() : Base;
            if( Value.bold_ ) Result.setWeight( QFont::DemiBold );
            return Result;
        }
    }

    void RowDelegate::paint( QPainter* Painter, const QStyleOptionViewItem& Option, const QModelIndex& Index ) const
    {
        paintRow( Painter, Option );
        const auto Value = Index.data( CellRole ).value<Cell>();
        const auto& Colors = fs::themeColorsFor( list_ );
        Painter->save();
        Painter->setClipRect( Option.rect, Qt::IntersectClip );
        auto Room = Option.rect.adjusted( list_->Inset(), 0, Value.right_ ? -list_->Inset() : -4, 0 );
        if( !Value.icon_.isNull() ) {
            const int Size = list_->iconSize().width();
            Value.icon_.paint( Painter, QRect( Room.left(), Option.rect.top() + ( Option.rect.height() - Size ) / 2, Size, Size ) );
            Room.setLeft( Room.left() + Size + Gap );
        }
        const auto Font = cellFont( Value, Option.font );
        const QFontMetrics Metrics( Font );
        const auto chips = [&]( const int Limit ) {
            for( int At = 0, Used = 0; At < Value.chips_.size(); ++At ) {
                auto Item = Value.chips_[ At ];
                int Width = qMin( ChipWidth( Item ), qMax( 40, Limit ) );
                // 이름표가 많은 커밋에서 제목이 사라지지 않게 자리의 일부만 쓰고 나머지는 개수로 적는다.
                const bool Rest = At && Used + Width > Limit;
                if( Rest ) { Item = { Chip::Kind::Remote, QStringLiteral( "+%1" ).arg( Value.chips_.size() - At ) }; Width = ChipWidth( Item ); }
                const int Height = Item.kind_ == Chip::Kind::Note ? NoteHeight : ChipHeight;
                PaintChip( Painter, QRect( Room.left(), Option.rect.top() + ( Option.rect.height() - Height ) / 2, Width, Height ), Item, Colors );
                Used += Width + Gap; Room.setLeft( Room.left() + Width + Gap );
                if( Rest ) break;
            }
        };
        if( !Value.chipsAfter_ && !Value.chips_.isEmpty() ) chips( Room.width() * 6 / 10 );
        Painter->setFont( Font ); Painter->setPen( Colors[ Value.tone_ ] );
        int Width = Room.width();
        if( Value.chipsAfter_ && !Value.chips_.isEmpty() ) Width = qMax( Width / 3, Width - ChipWidth( Value.chips_[ 0 ] ) - Gap );
        const auto Text = Metrics.elidedText( Value.text_, Qt::ElideRight, Width );
        Painter->drawText( QRect( Room.left(), Room.top(), Width, Room.height() ), ( Value.right_ ? Qt::AlignRight : Qt::AlignLeft ) | Qt::AlignVCenter | Qt::TextSingleLine, Text );
        if( Value.chipsAfter_ && !Value.chips_.isEmpty() ) { Room.setLeft( Room.left() + Metrics.horizontalAdvance( Text ) + Gap ); chips( Room.width() ); }
        Painter->restore();
    }

    QSize RowDelegate::sizeHint( const QStyleOptionViewItem& Option, const QModelIndex& ) const
    {
        return QSize( 80, qMax( RowHeight( list_ ), Option.fontMetrics.height() ) );
    }

    int RowDelegate::wanted( const Cell& Value, const QStyleOptionViewItem& Option ) const
    {
        int Width = 2 * list_->Inset() + QFontMetrics( cellFont( Value, Option.font ) ).horizontalAdvance( Value.text_ );
        if( !Value.icon_.isNull() ) Width += list_->iconSize().width() + Gap;
        for( const auto& Item : Value.chips_ ) Width += ChipWidth( Item ) + Gap;
        return Width;
    }

    bool RowDelegate::helpEvent( QHelpEvent* Event, QAbstractItemView* View, const QStyleOptionViewItem& Option, const QModelIndex& Index )
    {
        if( Event->type() != QEvent::ToolTip || !Index.isValid() ) return QStyledItemDelegate::helpEvent( Event, View, Option, Index );
        // 모델이 따로 정한 도움말이 없으면 잘린 칸만 전체를 보인다.
        auto Text = Index.data( Qt::ToolTipRole ).toString();
        if( Text.isEmpty() ) {
            const auto Value = Index.data( CellRole ).value<Cell>();
            if( wanted( Value, Option ) > Option.rect.width() ) {
                QStringList Parts;
                for( const auto& Item : Value.chips_ ) Parts.append( Item.text_ );
                Text = ( Parts.isEmpty() ? QString() : Parts.join( QStringLiteral( ", " ) ) + '\n' ) + Value.text_;
            }
        }
        QToolTip::showText( Event->globalPos(), Text.isEmpty() ? QString() : Text.toHtmlEscaped().replace( '\n', QStringLiteral( "<br>" ) ), View );
        return true;
    }

    // ---- 안내
    namespace
    {
        class NoticePicture final : public QWidget
        {
        public:
            using QWidget::QWidget;
            std::optional<Picture>  which_;
            fm::ui::glyph::Glyph    glyph_ = fm::ui::glyph::None;
        protected:
            void paintEvent( QPaintEvent* ) override
            {
                QPainter Painter( this );
                const auto Color = fs::themeColorsFor( this )[ Token::Fg ];
                if( which_ ) PaintPicture( &Painter, *which_, rect(), Color );
                else if( glyph_ != fm::ui::glyph::None ) fs::paintGlyph( &Painter, fm::ui::glyph::toStyle( glyph_ ), rect(), Color );
            }
        };
    }

    Notice::Notice( QWidget* Parent ) : QWidget( Parent )
    {
        auto* Layout = new QVBoxLayout( this ); Layout->setContentsMargins( 24, 24, 24, 24 ); Layout->setSpacing( 8 );
        Layout->addStretch( 1 );
        picture_ = new NoticePicture( this ); picture_->setFixedSize( 16, 16 );
        Layout->addWidget( picture_, 0, Qt::AlignHCenter ); Layout->addSpacing( 8 );
        title_ = new fm::ui::Label( QString(), fm::ui::Label::Heading, this ); title_->setAlignment( Qt::AlignCenter ); title_->setWordWrap( true );
        detail_ = new fm::ui::Label( QString(), fm::ui::Label::Help, this ); detail_->setAlignment( Qt::AlignCenter ); detail_->setTone( fm::ui::Label::Secondary ); UseBodyFont( detail_ );
        detail_->setTextInteractionFlags( Qt::TextSelectableByMouse );
        Layout->addWidget( title_ ); Layout->addWidget( detail_ );
        buttons_ = new QHBoxLayout; buttons_->setSpacing( 8 ); buttons_->addStretch( 1 ); buttons_->addStretch( 1 );
        Layout->addSpacing( 4 ); Layout->addLayout( buttons_ );
        Layout->addStretch( 1 );
    }

    void Notice::Set( const QString& Title, const QString& Detail, const std::optional<Picture> Which, const fm::ui::glyph::Glyph Glyph )
    {
        auto* Drawn = static_cast<NoticePicture*>( picture_ );
        Drawn->which_ = Which; Drawn->glyph_ = Glyph;
        Drawn->setVisible( Which || Glyph != fm::ui::glyph::None ); Drawn->update();
        title_->setText( Title ); title_->setVisible( !Title.isEmpty() );
        detail_->setText( Detail.toHtmlEscaped().replace( '\n', QStringLiteral( "<br>" ) ) ); detail_->setVisible( !Detail.isEmpty() );
        setAccessibleName( Title ); setAccessibleDescription( Detail );
    }

    fm::ui::Button* Notice::AddButton( const QString& Text )
    {
        auto* Button = new fm::ui::Button( Text, this );
        buttons_->insertWidget( buttons_->count() - 1, Button );
        // 배치가 나중에 보이게 하면 그 전에는 숨은 것으로 보여, 포커스를 넘길 첫 단추를 찾지 못한다.
        Button->show();
        return Button;
    }

    QWidget* FirstControl( QWidget* Root )
    {
        if( !Root ) return nullptr;
        if( auto* Chosen = Root->focusProxy(); Chosen && Chosen->isVisibleTo( Root ) && Chosen->isEnabledTo( Root ) ) return Chosen;
        for( auto* Item : Root->findChildren<QWidget*>() )
            if( ( qobject_cast<QAbstractButton*>( Item ) || qobject_cast<QLineEdit*>( Item ) ) && Item->focusPolicy() != Qt::NoFocus && Item->isVisibleTo( Root ) && Item->isEnabledTo( Root ) ) return Item;
        return nullptr;
    }

    bool HoldsFocus( const QWidget* Root )
    {
        const auto* Now = Root->window()->focusWidget();
        return Now && ( Now == Root || Root->isAncestorOf( Now ) );
    }

    void Notice::ClearButtons()
    {
        while( buttons_->count() > 2 ) {
            auto* Item = buttons_->takeAt( 1 );
            // 지워지기 전에 누르면 이미 지난 상태에 대한 명령이 된다.
            if( auto* Widget = Item->widget() ) { Widget->hide(); Widget->disconnect(); Widget->deleteLater(); }
            delete Item;
        }
    }

    QString Notice::Title() const { return title_->text(); }
    QString Notice::Detail() const { return accessibleDescription(); }

    void Notice::paintEvent( QPaintEvent* )
    {
        QPainter( this ).fillRect( rect(), fs::themeColorsFor( this )[ Token::Surface ] );
    }

    Strip::Strip( const Token Fill, const Qt::Edges Lines, QWidget* Parent ) : QWidget( Parent ), fill_( Fill ), lines_( Lines )
    {
        connect( &fs::ThemeManager::instance(), &fs::ThemeManager::changed, this, qOverload<>( &QWidget::update ) );
    }

    void Strip::paintEvent( QPaintEvent* )
    {
        QPainter Painter( this );
        const auto& Colors = fs::themeColorsFor( this );
        Painter.fillRect( rect(), Colors[ fill_ ] );
        if( lines_ & Qt::TopEdge ) Painter.fillRect( 0, 0, width(), 1, Colors[ Token::Line ] );
        if( lines_ & Qt::BottomEdge ) Painter.fillRect( 0, height() - 1, width(), 1, Colors[ Token::Line ] );
    }
}
