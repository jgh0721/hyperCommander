#include "stdafx.h"
#include "diffCanvas.hpp"

/// 모듈

/// UIs
#include "diffSyntax.hpp"
#include "gitParts.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmwidgets/Menu.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QAccessibleWidget>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QTextBoundaryFinder>
#include <algorithm>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
    namespace fs = fm::style;

    namespace
    {
        constexpr int TopPad = 8;

        const std::shared_ptr<const DiffRows>& none()
        {
            static const auto Value = std::make_shared<const DiffRows>();
            return Value;
        }

        // 직접 그리는 본문이라 화면 읽기는 글을 볼 수 없다. 지금 줄을 값으로 준다.
        class CanvasAccess final : public QAccessibleWidget
        {
        public:
            explicit CanvasAccess( DiffCanvas* Canvas ) : QAccessibleWidget( Canvas, QAccessible::Document ), canvas_( Canvas ) {}
            QString text( const QAccessible::Text Which ) const override { return Which == QAccessible::Value ? canvas_->Reading() : QAccessibleWidget::text( Which ); }
            QAccessible::State state() const override { auto Result = QAccessibleWidget::state(); Result.readOnly = true; return Result; }
        private:
            DiffCanvas*     canvas_;
        };

        QAccessibleInterface* access( const QString&, QObject* Object )
        {
            auto* Canvas = qobject_cast<DiffCanvas*>( Object );
            return Canvas ? new CanvasAccess( Canvas ) : nullptr;
        }

        QColor blend( const QColor& Base, const QColor& Over, const qreal Amount )
        {
            return QColor::fromRgbF( float( Base.redF() + ( Over.redF() - Base.redF() ) * Amount ), float( Base.greenF() + ( Over.greenF() - Base.greenF() ) * Amount ), float( Base.blueF() + ( Over.blueF() - Base.blueF() ) * Amount ) );
        }
        bool dark( const fs::ThemeColors& Colors ) { return Colors[ Token::Surface ].lightnessF() < 0.5; }

        // 앞에서 Limit 까지 자른 길이. 이모지나 겹친 글자의 가운데에서 자르지 않으며, 첫 글자 하나가 한도보다 길면 0 이다.
        qsizetype clip( const QString& Text, const qsizetype Limit )
        {
            if( Text.size() <= Limit ) return Text.size();
            QTextBoundaryFinder Finder( QTextBoundaryFinder::Grapheme, Text ); Finder.setPosition( Limit );
            return Finder.isAtBoundary() ? Limit : qMax<qsizetype>( 0, Finder.toPreviousBoundary() );
        }

        // At 에서 시작하는 글자가 낱말의 글자인지.
        bool wordAt( const QString& Text, const qsizetype At )
        {
            if( At < 0 || At >= Text.size() ) return false;
            const bool Pair = Text[ At ].isHighSurrogate() && At + 1 < Text.size() && Text[ At + 1 ].isLowSurrogate();
            const char32_t Letter = Pair ? QChar::surrogateToUcs4( Text[ At ], Text[ At + 1 ] ) : Text[ At ].unicode();
            return QChar::isLetterOrNumber( Letter ) || Letter == '_';
        }
    }

    DiffCanvas::DiffCanvas( QWidget* Parent ) : QAbstractScrollArea( Parent ), rows_( none() )
    {
        static const bool Ready = [] { QAccessible::installFactory( access ); return true; }(); Q_UNUSED( Ready )
        setAccessibleName( tr( "차이 본문" ) );
        setFrameShape( QFrame::NoFrame );
        setFocusPolicy( Qt::StrongFocus );
        viewport()->setCursor( Qt::IBeamCursor );
        measure();
        connect( &fs::ThemeManager::instance(), &fs::ThemeManager::fontsChanged, this, [this] { measure(); } );
        connect( &fs::ThemeManager::instance(), &fs::ThemeManager::changed, this, [this] { layouts_.clear(); viewport()->update(); } );
        scrollTimer_.setInterval( 50 );
        connect( &scrollTimer_, &QTimer::timeout, this, &DiffCanvas::autoScroll );
    }

    // 바깥의 참조는 먼저 놓이므로 여기가 마지막일 때가 많다.
    DiffCanvas::~DiffCanvas() { Retire( std::move( content_ ) ); Retire( std::move( rows_ ) ); }

    void DiffCanvas::Set( std::shared_ptr<const DiffContent> Content, std::shared_ptr<const DiffRows> Rows )
    {
        if( !Content || !Rows ) { Content.reset(); Rows = none(); }
        scrollTimer_.stop();
        if( content_ != Content ) Retire( std::exchange( content_, std::move( Content ) ) );
        if( rows_ != Rows ) Retire( std::exchange( rows_, std::move( Rows ) ) );
        layouts_.clear(); anchor_ = caret_ = {}; change_ = -1; reading_ = 0; told_ = -1; marked_ = false; widest_ = 0;
        // 한쪽만 있는 파일은 있는 쪽에서 고르기를 시작한다. 그러지 않으면 마우스로 누르기 전에는 모두 선택해도 복사할 글이 없다.
        side_ = content_ && !content_->sides_[ 1 ].exists_ ? 0 : 1;
        int Lines = 1;
        if( content_ ) for( const auto& Side : content_->sides_ ) { Lines = qMax( Lines, Side.Lines() ); widest_ = qMax( widest_, ( Side.columns_ + 2 ) * letter_ ); }
        digits_ = int( QString::number( Lines ).size() );
        updateBars();
        {
            const QScopedValueRollback Guard( jumping_, true );
            horizontalScrollBar()->setValue( 0 ); verticalScrollBar()->setValue( 0 );
        }
        if( Changes() ) GoTo( 0, false ); else emit sigMoved();
        read( reading_ );
        viewport()->update();
    }

    void DiffCanvas::SetInlineMarks( const bool Visible )
    {
        if( std::exchange( marks_, Visible ) != Visible ) { layouts_.clear(); viewport()->update(); }
    }

    int DiffCanvas::page() const { return qMax( 1, ( viewport()->height() - ( Mode() == DiffView::Mode::Unified ? 0 : TopPad ) ) / line_ ); }
    // 앞의 세 줄( 위아래에서는 구역 머리까지 )이 함께 보이게 둔다. 낮은 화면에서는 가려던 줄이 밀려나지 않게 줄인다.
    int DiffCanvas::lead() const { return qMin( Mode() == DiffView::Mode::Unified ? 4 : 3, ( page() - 1 ) / 2 ); }

    std::pair<int, int> DiffCanvas::span( const int Change ) const
    {
        return { rows_->changes_[ size_t( Change ) ], rows_->ends_[ size_t( Change ) ] };
    }

    void DiffCanvas::GoTo( const int Change, const bool Mark )
    {
        if( !Changes() ) return;
        change_ = qBound( 0, Change, Changes() - 1 ); marked_ = Mark;
        const int Row = rows_->changes_[ size_t( change_ ) ];
        {
            const QScopedValueRollback Guard( jumping_, true );
            verticalScrollBar()->setValue( Row - lead() );
        }
        if( Mark ) read( Row, true ); else reading_ = Row;
        viewport()->update();
        emit sigMoved();
    }

    void DiffCanvas::follow()
    {
        const auto* Bar = verticalScrollBar(); const int First = Bar->value(), Last = First + page() - 1;
        if( !moving_ ) read( qBound( First, reading_, qMax( First, qMin( Last, Rows() - 1 ) ) ) );
        if( !Changes() ) return;
        // 짚은 차이가 화면 위로 지나갔는지에 따라서도 단추가 바뀌므로 언제나 알린다.
        const auto Tell = qScopeGuard( [this] { emit sigMoved(); } );
        // 짚어 둔 차이가 아직 보이면 그대로 둔다. 조금 움직였다고 다음 차이가 앞으로 돌아가지 않는다.
        if( change_ >= 0 && rows_->changes_[ size_t( change_ ) ] >= First && rows_->changes_[ size_t( change_ ) ] <= Last ) return;
        const int Edge = Bar->value() == Bar->maximum() ? Last : First + lead();
        const int Now = int( std::ranges::upper_bound( rows_->changes_, Edge ) - rows_->changes_.begin() ) - 1;
        change_ = Now; marked_ = false;
    }

    int DiffCanvas::Target( const int Direction ) const
    {
        if( !Changes() ) return -1;
        if( Direction > 0 ) return change_ + 1 < Changes() ? change_ + 1 : -1;
        // 스크롤로 지나쳐 온 차이는 아직 화면 위에 있다. 그 앞의 것이 아니라 그것이 이전 차이다.
        return change_ >= 0 && rows_->changes_[ size_t( change_ ) ] < verticalScrollBar()->value() ? change_ : change_ - 1;
    }

    QString DiffCanvas::describe( const int Row ) const
    {
        if( !content_ || Row < 0 || Row >= Rows() ) return {};
        using Kind = DiffRow::Kind;
        const auto& Value = rows_->rows_[ size_t( Row ) ];
        if( Value.kind_ == Kind::Hunk ) return rows_->hunks_.value( Row );
        const auto text = [this]( const int Side, const int Line ) {
            const auto View = content_->sides_[ size_t( Side ) ].Line( Line );
            // 들여쓰기와 빈칸도 바뀐 내용일 수 있으므로 그대로 준다.
            auto Text = QString::fromUtf8( View.data(), qsizetype( qMin<size_t>( View.size(), 1000 ) ) ); Text.truncate( clip( Text, 300 ) );
            return Text.trimmed().isEmpty() ? tr( "빈 줄" ) : Text;
        };
        const int Side = Value.new_ >= 0 ? 1 : 0, Line = Side ? Value.new_ : Value.old_;
        const auto Number = QLocale().toString( Line + 1 );
        switch( Value.kind_ ) {
        case Kind::Changed: return tr( "%1줄 고침, 앞: %2, 뒤: %3" ).arg( Number, text( 0, Value.old_ ), text( 1, Value.new_ ) );
        case Kind::Removed: return tr( "%1줄 지움: %2" ).arg( Number, text( Side, Line ) );
        case Kind::Added: return tr( "%1줄 넣음: %2" ).arg( Number, text( Side, Line ) );
        default: return tr( "%1줄: %2" ).arg( Number, text( Side, Line ) );
        }
    }

    void DiffCanvas::read( const int Row, const bool Away )
    {
        reading_ = qBound( 0, Row, qMax( 0, Rows() - 1 ) );
        if( !Rows() || told_ == reading_ || !( Away || hasFocus() ) ) return;
        told_ = reading_;
        if( !QAccessible::isActive() ) return;
        QAccessibleValueChangeEvent Changed( this, Reading() ); QAccessible::updateAccessibility( &Changed );
        QAccessibleAnnouncementEvent Said( this, Reading() ); QAccessible::updateAccessibility( &Said );
    }

    void DiffCanvas::focusInEvent( QFocusEvent* Event )
    {
        QAbstractScrollArea::focusInEvent( Event );
        // 돌아올 때마다 어디인지 알린다. 마우스로 들어오면 누른 줄을 바로 뒤에 알리므로 앞의 줄은 읽지 않는다.
        told_ = -1; if( Event->reason() != Qt::MouseFocusReason ) read( reading_ );
    }

    void DiffCanvas::grow( const qreal Width ) const
    {
        const int Wide = qCeil( Width ) + 2 * letter_;
        if( Wide <= widest_ ) return;
        // 그리는 도중에 스크롤 막대를 바꾸면 다시 그리기가 겹친다.
        widest_ = Wide; QMetaObject::invokeMethod( const_cast<DiffCanvas*>( this ), [this] { const_cast<DiffCanvas*>( this )->updateBars(); }, Qt::QueuedConnection );
    }

    void DiffCanvas::measure()
    {
        font_ = ListMono();
        numbers_ = font_;
        if( font_.pixelSize() > 0 ) numbers_.setPixelSize( qMax( 9, font_.pixelSize() - 1 ) ); else numbers_.setPointSizeF( qMax( 7.0, font_.pointSizeF() - 0.75 ) );
        const QFontMetrics Metrics( font_ );
        line_ = qMax( 20, Metrics.height() + 4 ); letter_ = qMax( 1, Metrics.horizontalAdvance( '0' ) ); digit_ = qMax( 1, QFontMetrics( numbers_ ).horizontalAdvance( '0' ) );
        if( content_ ) { widest_ = 0; for( const auto& Side : content_->sides_ ) widest_ = qMax( widest_, ( Side.columns_ + 2 ) * letter_ ); }
        layouts_.clear(); updateBars(); viewport()->update();
    }

    DiffCanvas::Lane DiffCanvas::lane( const int Side ) const
    {
        const int Wide = viewport()->width(), Number = qMax( 36, 14 + digits_ * digit_ );
        Lane Result;
        if( split() ) {
            const int Half = ( Wide - 1 ) / 2;
            Result.left_ = Side ? Half + 1 : 0; Result.right_ = Side ? Wide : Half;
            Result.number_ = Result.left_ + Number; Result.text_ = Result.number_ + 16;
        } else {
            Result.right_ = Wide;
            const bool Two = Mode() == DiffView::Mode::Unified;
            Result.number_ = Two && Side ? Number + qMax( 44, 14 + digits_ * digit_ ) : Number;
            Result.text_ = Two ? Number + qMax( 44, 14 + digits_ * digit_ ) + 32 : Number + 16;
        }
        return Result;
    }

    int DiffCanvas::sideOf( const int Row, const int Side ) const
    {
        if( split() ) return Side;
        return rows_->rows_[ size_t( Row ) ].new_ >= 0 ? 1 : 0;
    }

    int DiffCanvas::lineOf( const int Row, const int Side ) const
    {
        const auto& Value = rows_->rows_[ size_t( Row ) ];
        return sideOf( Row, Side ) ? Value.new_ : Value.old_;
    }

    void DiffCanvas::updateBars()
    {
        // 창 크기가 바뀌어 자리가 밀린 것은 사용자가 스크롤한 것이 아니다.
        const QScopedValueRollback Guard( jumping_, true );
        const int Page = page();
        verticalScrollBar()->setPageStep( Page ); verticalScrollBar()->setSingleStep( 3 );
        verticalScrollBar()->setRange( 0, qMax( 0, Rows() - Page ) );
        const auto Area = lane( split() ? 0 : 1 );
        const int Room = qMax( 20, Area.right_ - Area.text_ - 8 );
        horizontalScrollBar()->setPageStep( Room ); horizontalScrollBar()->setSingleStep( letter_ * 4 );
        horizontalScrollBar()->setRange( 0, qMax( 0, widest_ - Room ) );
    }

    DiffCanvas::Laid* DiffCanvas::layout( const int Side, const int Line ) const
    {
        const qint64 Key = ( qint64( Line ) << 1 ) | Side;
        if( auto* Found = layouts_.object( Key ) ) return Found;
        const auto& Source = content_->sides_[ size_t( Side ) ];
        auto View = Source.Line( Line );
        const auto Begin = Source.Start( Line );
        auto Text = QString::fromUtf8( View.data(), qsizetype( qMin<size_t>( View.size(), size_t( LetterLimit ) * 4 ) ) );
        auto* Result = new Laid;
        Result->cut_ = Text.size() > LetterLimit;
        if( Result->cut_ ) Text.truncate( clip( Text, LetterLimit ) );
        Result->letters_ = int( Text.size() );
        if( Result->cut_ ) Text += QStringLiteral( " …" );
        const auto& Colors = fs::themeColorsFor( this );
        const bool Dark = dark( Colors );

        // 구문과 줄 안의 차이는 바이트 자리로 온다. 글자를 한 번 훑으면서 두 가지를 함께 옮긴다.
        QList<QTextLayout::FormatRange> Formats;
        const auto& Marks = content_->inline_.ranges_[ size_t( Side ) ];
        auto Mark = marks_ && split() ? std::lower_bound( Marks.begin(), Marks.end(), Begin, []( const hc::compare::ByteRange& Range, const size_t At ) { return Range.end_ <= At; } ) : Marks.end();
        const auto MarkColor = blend( Colors[ Side ? Token::OkBg : Token::DangerBg ], Colors[ Side ? Token::Ok : Token::Danger ], Dark ? 0.3 : 0.16 );
        int Position = 0, From = 0; char Role = 0; bool Marked = false;
        const auto close = [&]( const int End ) {
            if( End > From && ( Role || Marked ) ) {
                QTextCharFormat Format;
                if( const auto Color = SyntaxColor( SyntaxRole( Role ), Dark ); Color.isValid() ) Format.setForeground( Color );
                if( Role == char( SyntaxRole::Function ) ) Format.setFontWeight( QFont::Bold );
                if( Marked ) Format.setBackground( MarkColor );
                Formats.append( { From, End - From, Format } );
            }
            From = End;
        };
        for( size_t At = 0; At < View.size() && Position < Result->letters_; ++At ) {
            const auto Byte = uchar( View[ At ] );
            if( ( Byte & 0xc0 ) == 0x80 ) continue;
            while( Mark != Marks.end() && Mark->end_ <= Begin + At ) ++Mark;
            const bool NowMarked = Mark != Marks.end() && Mark->begin_ <= Begin + At;
            const char NowRole = Source.styles_.empty() ? 0 : Source.styles_[ Begin + At ];
            if( NowRole != Role || NowMarked != Marked ) { close( Position ); Role = NowRole; Marked = NowMarked; }
            Position += Byte >= 0xf0 ? 2 : 1;
        }
        close( qMin( Position, Result->letters_ ) );

        auto& Whole = Result->text_; Whole.setText( Text ); Whole.setFont( font_ );
        QTextOption Option; Option.setWrapMode( QTextOption::NoWrap ); Option.setTabStopDistance( letter_ * TabLetters );
        Whole.setTextOption( Option ); Whole.setFormats( Formats ); Whole.setCacheEnabled( true );
        Whole.beginLayout(); auto One = Whole.createLine(); if( One.isValid() ) { One.setLineWidth( 1e7 ); One.setPosition( {} ); grow( One.naturalTextWidth() ); } Whole.endLayout();
        layouts_.insert( Key, Result );
        return Result;
    }

    void DiffCanvas::hatch( QPainter& Painter, const QRect& Rect ) const
    {
        Painter.save();
        Painter.setClipRect( Rect, Qt::IntersectClip );
        Painter.setPen( QPen( fs::themeColorsFor( this )[ Token::Line ], 1 ) );
        // 빗금은 줄이 이어져도 끊기지 않게 내용 좌표에 맞춘다.
        const qreal Step = 8.485;
        const qreal Shift = std::fmod( qreal( Rect.top() + verticalScrollBar()->value() * line_ ) + Rect.left(), Step );
        Painter.setRenderHint( QPainter::Antialiasing );
        for( qreal At = -Shift; At < Rect.width() + Rect.height(); At += Step )
            Painter.drawLine( QPointF( Rect.left() + At, Rect.top() ), QPointF( Rect.left() + At - Rect.height(), Rect.top() + Rect.height() ) );
        Painter.restore();
    }

    std::pair<DiffCanvas::Place, DiffCanvas::Place> DiffCanvas::selection() const
    {
        return anchor_ < caret_ ? std::pair{ anchor_, caret_ } : std::pair{ caret_, anchor_ };
    }

    void DiffCanvas::paintEvent( QPaintEvent* Event )
    {
        QPainter Painter( viewport() );
        const auto& Colors = fs::themeColorsFor( this );
        Painter.fillRect( Event->rect(), Colors[ Token::Surface ] );
        if( !content_ || !Rows() ) return;
        using Kind = DiffRow::Kind;
        const int First = verticalScrollBar()->value(), Offset = horizontalScrollBar()->value(), Pad = Mode() == DiffView::Mode::Unified ? 0 : TopPad;
        const auto [Begin, End] = selection();
        const auto Pointed = marked_ && change_ >= 0 ? span( change_ ) : std::pair{ -1, -1 };
        QTextLayout::FormatRange Selected; Selected.format.setBackground( Colors[ hasFocus() ? Token::AccentSoft : Token::SelIn ] );
        const int Ascent = QFontMetrics( font_ ).ascent(), Drop = ( line_ - QFontMetrics( font_ ).height() ) / 2;

        const auto draw = [&]( const int Row, const int Top, const int Side, const int Line, const Lane& Area ) {
            const auto& Source = content_->sides_[ size_t( Side ) ];
            Painter.setPen( Colors[ Token::Fg3 ] ); Painter.setFont( numbers_ );
            auto* Text = layout( Side, Line );
            Painter.save();
            Painter.setClipRect( QRect( Area.text_ - 2, Top, Area.right_ - Area.text_ + 2, line_ ), Qt::IntersectClip );
            Painter.setPen( Colors[ Token::Fg ] );
            QList<QTextLayout::FormatRange> Ranges;
            if( Row >= Begin.row_ && Row <= End.row_ && Begin != End && ( !split() || Side == side_ ) ) {
                const int Whole = int( Text->text_.text().size() );
                Selected.start = Row == Begin.row_ ? qMin( Begin.column_, Whole ) : 0;
                Selected.length = ( Row == End.row_ ? qMin( End.column_, Whole ) : Whole ) - Selected.start;
                if( Selected.length > 0 ) Ranges.append( Selected );
                else if( Row != End.row_ ) Painter.fillRect( Area.text_ - Offset, Top, letter_ / 2, line_, Selected.format.background() );
            }
            Text->text_.draw( &Painter, QPointF( Area.text_ - Offset, Top + Drop ), Ranges );
            // 마지막 줄의 끝에 줄바꿈이 있고 없는 차이는 글자로는 보이지 않는다.
            if( Line + 1 == Source.Lines() && !Source.text_.ends_with( '\n' ) && rows_->rows_[ size_t( Row ) ].kind_ != Kind::Same ) {
                const auto Note = tr( "파일 끝에 줄바꿈 없음" ); const auto Left = Text->text_.lineAt( 0 ).naturalTextWidth() + 12;
                Painter.setPen( Colors[ Token::Fg3 ] ); Painter.setFont( fs::pixelFont( font(), 12 ) );
                Painter.drawText( QPointF( Area.text_ - Offset + Left, Top + Drop + Ascent ), Note );
                grow( Left + Painter.fontMetrics().horizontalAdvance( Note ) );
            }
            Painter.restore();
        };
        const auto number = [&]( const int Top, const int Right, const int Line ) {
            if( Line < 0 ) return;
            Painter.setPen( Colors[ Token::Fg3 ] ); Painter.setFont( numbers_ );
            Painter.drawText( QRect( Right - 80, Top, 80, line_ ), Qt::AlignRight | Qt::AlignVCenter, QString::number( Line + 1 ) );
        };

        for( int Row = First; Row < Rows(); ++Row ) {
            const int Top = Pad + ( Row - First ) * line_;
            if( Top > Event->rect().bottom() ) break;
            if( Top + line_ <= Event->rect().top() ) continue;
            const auto& Value = rows_->rows_[ size_t( Row ) ];
            const auto Point = qScopeGuard( [&] { if( Row >= Pointed.first && Row < Pointed.second ) Painter.fillRect( 0, Top, 3, line_, Colors[ Token::Accent ] ); } );
            if( Value.kind_ == Kind::Hunk ) {
                Painter.fillRect( 0, Top, viewport()->width(), line_, Colors[ Token::Alt ] );
                Painter.setPen( Colors[ Token::Fg2 ] ); Painter.setFont( font_ );
                const auto Area = lane( 1 );
                Painter.drawText( QRect( Area.text_, Top, Area.right_ - Area.text_ - 8, line_ ), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, QFontMetrics( font_ ).elidedText( rows_->hunks_.value( Row ), Qt::ElideRight, Area.right_ - Area.text_ - 8 ) );
                continue;
            }
            if( split() ) {
                for( int Side = 0; Side < 2; ++Side ) {
                    const auto Area = lane( Side );
                    const int Line = Side ? Value.new_ : Value.old_;
                    const QRect Whole( Area.left_, Top, Area.right_ - Area.left_, line_ );
                    if( Line < 0 ) { hatch( Painter, Whole ); continue; }
                    if( Value.kind_ != Kind::Same ) Painter.fillRect( Whole, Colors[ Value.kind_ == Kind::Changed ? Token::WarnBg : Side ? Token::OkBg : Token::DangerBg ] );
                    number( Top, Area.number_, Line );
                    draw( Row, Top, Side, Line, Area );
                }
                continue;
            }
            if( Value.kind_ != Kind::Same ) Painter.fillRect( 0, Top, viewport()->width(), line_, Colors[ Value.kind_ == Kind::Added ? Token::OkBg : Token::DangerBg ] );
            const int Side = Value.new_ >= 0 ? 1 : 0;
            if( Mode() == DiffView::Mode::Unified ) {
                number( Top, lane( 0 ).number_, Value.old_ ); number( Top, lane( 1 ).number_, Value.new_ );
                if( Value.kind_ != Kind::Same ) {
                    Painter.setPen( Colors[ Token::Fg2 ] ); Painter.setFont( font_ );
                    Painter.drawText( QRect( lane( 1 ).number_ + 8, Top, 16, line_ ), Qt::AlignCenter, Value.kind_ == Kind::Added ? QStringLiteral( "+" ) : QStringLiteral( "\u2212" ) );
                }
            }
            else number( Top, lane( Side ).number_, Side ? Value.new_ : Value.old_ );
            draw( Row, Top, Side, Side ? Value.new_ : Value.old_, lane( Side ) );
        }
        if( split() ) Painter.fillRect( ( viewport()->width() - 1 ) / 2, 0, 1, viewport()->height(), Colors[ Token::Line ] );
    }

    void DiffCanvas::resizeEvent( QResizeEvent* Event )
    {
        QAbstractScrollArea::resizeEvent( Event );
        updateBars();
    }

    void DiffCanvas::scrollContentsBy( int, const int Dy )
    {
        viewport()->update();
        if( Dy && !jumping_ ) follow();
    }

    void DiffCanvas::changeEvent( QEvent* Event )
    {
        QAbstractScrollArea::changeEvent( Event );
        if( Event->type() == QEvent::PaletteChange || Event->type() == QEvent::StyleChange ) { layouts_.clear(); viewport()->update(); }
    }

    DiffCanvas::Place DiffCanvas::hit( const QPoint& At, const int Side ) const
    {
        if( !Rows() ) return {};
        const int Pad = Mode() == DiffView::Mode::Unified ? 0 : TopPad;
        Place Result{ qBound( 0, verticalScrollBar()->value() + int( std::floor( qreal( At.y() - Pad ) / line_ ) ), Rows() - 1 ), 0 };
        const int Line = lineOf( Result.row_, Side );
        if( Line < 0 ) return Result;
        const int Shown = sideOf( Result.row_, Side );
        const auto* Text = layout( Shown, Line );
        Result.column_ = Text->text_.lineAt( 0 ).xToCursor( At.x() - lane( Shown ).text_ + horizontalScrollBar()->value() );
        if( Text->cut_ && Result.column_ > Text->letters_ ) Result.column_ = LineEnd;
        return Result;
    }

    void DiffCanvas::mousePressEvent( QMouseEvent* Event )
    {
        if( Event->button() != Qt::LeftButton || !Rows() ) return QAbstractScrollArea::mousePressEvent( Event );
        side_ = split() && Event->position().x() < viewport()->width() / 2.0 ? 0 : 1;
        caret_ = hit( Event->position().toPoint(), side_ );
        if( !( Event->modifiers() & Qt::ShiftModifier ) || anchor_.row_ < 0 ) anchor_ = caret_;
        read( caret_.row_ ); viewport()->update();
    }

    void DiffCanvas::mouseMoveEvent( QMouseEvent* Event )
    {
        if( !( Event->buttons() & Qt::LeftButton ) || anchor_.row_ < 0 ) return;
        mouse_ = Event->position().toPoint();
        caret_ = hit( mouse_, side_ );
        if( mouse_.y() < 0 || mouse_.y() >= viewport()->height() ) { if( !scrollTimer_.isActive() ) scrollTimer_.start(); }
        else scrollTimer_.stop();
        read( caret_.row_ ); viewport()->update();
    }

    void DiffCanvas::autoScroll()
    {
        const int Away = mouse_.y() < 0 ? mouse_.y() : mouse_.y() - viewport()->height();
        const QScopedValueRollback Guard( moving_, true );
        verticalScrollBar()->setValue( verticalScrollBar()->value() + qBound( -10, Away / line_ + ( Away < 0 ? -1 : 1 ), 10 ) );
        caret_ = hit( mouse_, side_ ); read( caret_.row_ ); viewport()->update();
    }

    void DiffCanvas::mouseReleaseEvent( QMouseEvent* )
    {
        scrollTimer_.stop();
    }

    void DiffCanvas::mouseDoubleClickEvent( QMouseEvent* Event )
    {
        if( Event->button() != Qt::LeftButton || !Rows() ) return;
        side_ = split() && Event->position().x() < viewport()->width() / 2.0 ? 0 : 1;
        const auto At = hit( Event->position().toPoint(), side_ );
        const int Line = lineOf( At.row_, side_ );
        if( Line < 0 ) return;
        const auto Text = layout( sideOf( At.row_, side_ ), Line )->text_.text();
        // 글자 하나( 문자소 )씩 넓힌다. 뒤에 붙은 악센트는 앞 글자의 일부다.
        qsizetype From = qMin<qsizetype>( At.column_, Text.size() ), To = From;
        QTextBoundaryFinder Finder( QTextBoundaryFinder::Grapheme, Text );
        Finder.setPosition( From ); for( auto Before = Finder.toPreviousBoundary(); Before >= 0 && wordAt( Text, Before ); Before = Finder.toPreviousBoundary() ) From = Before;
        Finder.setPosition( To ); while( wordAt( Text, To ) ) { const auto Next = Finder.toNextBoundary(); if( Next < 0 ) break; To = Next; }
        anchor_ = { At.row_, int( From ) }; caret_ = { At.row_, int( To ) };
        viewport()->update();
    }

    QString DiffCanvas::SelectedText() const
    {
        const auto [Begin, End] = selection();
        if( Begin.row_ < 0 || Begin == End ) return {};
        QStringList Lines; bool Break = false;
        for( int Row = Begin.row_; Row <= End.row_ && Row < Rows(); ++Row ) {
            const int Line = lineOf( Row, side_ );
            // 빈 자리와 구역 머리는 파일의 내용이 아니다.
            if( Line < 0 ) continue;
            const auto& Source = content_->sides_[ size_t( sideOf( Row, side_ ) ) ];
            const auto View = Source.Line( Line );
            auto Text = QString::fromUtf8( View.data(), qsizetype( View.size() ) );
            if( Row == End.row_ && End.column_ < LineEnd ) Text.truncate( End.column_ );
            if( Row == Begin.row_ ) Text.remove( 0, qMin( qsizetype( Begin.column_ ), Text.size() ) );
            Lines.append( Text ); Break = Line + 1 < Source.Lines() || Source.text_.ends_with( '\n' );
        }
        return Lines.join( QStringLiteral( "\n" ) ) + ( End.column_ == FileEnd && Break ? QStringLiteral( "\n" ) : QString() );
    }

    void DiffCanvas::SelectAll()
    {
        if( !Rows() ) return;
        anchor_ = { 0, 0 }; caret_ = { Rows() - 1, FileEnd }; viewport()->update();
    }

    void DiffCanvas::copy() const
    {
        if( const auto Text = SelectedText(); !Text.isEmpty() ) QGuiApplication::clipboard()->setText( Text );
    }

    void DiffCanvas::contextMenuEvent( QContextMenuEvent* Event )
    {
        if( !Rows() ) return;
        auto* Menu = new fm::ui::Menu( this ); Menu->setAttribute( Qt::WA_DeleteOnClose );
        auto* Copy = Menu->addAction( fm::ui::glyph::Copy, tr( "복사(&C)" ), QKeySequence::Copy );
        Copy->setEnabled( !SelectedText().isEmpty() );
        connect( Copy, &QAction::triggered, this, [this] { copy(); } );
        connect( Menu->addAction( fm::ui::glyph::None, tr( "모두 선택(&A)" ), QKeySequence::SelectAll ), &QAction::triggered, this, [this] { SelectAll(); } );
        Menu->popup( Event->globalPos() );
    }

    void DiffCanvas::keyPressEvent( QKeyEvent* Event )
    {
        auto* Vertical = verticalScrollBar(); auto* Horizontal = horizontalScrollBar();
        const auto Modifiers = Event->modifiers() & ~Qt::KeypadModifier;
        if( Event->matches( QKeySequence::Copy ) && !SelectedText().isEmpty() ) return copy();
        if( Event->matches( QKeySequence::SelectAll ) && Rows() ) return SelectAll();
        // 화면이 더 내려가지 않아도 읽는 줄은 파일 끝까지 간다.
        const QScopedValueRollback Guard( moving_, true );
        const auto move = [&]( const int Lines ) {
            Vertical->setValue( Vertical->value() + Lines );
            read( reading_ + Lines );
        };
        if( Modifiers == Qt::NoModifier || Modifiers == Qt::ControlModifier ) {
            switch( Event->key() ) {
            case Qt::Key_Home: Vertical->setValue( 0 ); if( Modifiers == Qt::NoModifier ) Horizontal->setValue( 0 ); read( 0 ); return;
            case Qt::Key_End: Vertical->setValue( Vertical->maximum() ); read( Rows() - 1 ); return;
            default: break;
            }
        }
        if( Modifiers == Qt::NoModifier ) {
            switch( Event->key() ) {
            case Qt::Key_Up: return move( -1 );
            case Qt::Key_Down: return move( 1 );
            case Qt::Key_PageUp: return move( -page() );
            case Qt::Key_PageDown: case Qt::Key_Space: return move( page() );
            case Qt::Key_Left: Horizontal->setValue( Horizontal->value() - Horizontal->singleStep() ); return;
            case Qt::Key_Right: Horizontal->setValue( Horizontal->value() + Horizontal->singleStep() ); return;
            case Qt::Key_N: emit sigStep( 1 ); return;
            case Qt::Key_P: emit sigStep( -1 ); return;
            default: break;
            }
        }
        // 나머지는 창의 명령이다( Esc, Tab, Ctrl+Q … ).
        Event->ignore();
    }
}
