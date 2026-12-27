#include "stdafx.h"
#include "gitUi.hpp"

/// 모듈

/// UIs
#include "diffCanvas.hpp"
#include "gitErrorText.hpp"
#include "selection.hpp"
#include "gitParts.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/StylePaint.h>
#include <fmstyle/StyleProps.h>
#include <fmwidgets/Button.h>
#include <fmwidgets/FlexLayout.h>
#include <fmwidgets/Label.h>
#include <fmwidgets/SegmentedControl.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHBoxLayout>
#include <QPainter>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
    namespace fs = fm::style;

    namespace
    {
        // 쪽마다 무엇을 보고 있는지. 굵은 이름 한 줄과 작은 설명 한 줄.
        class SideHead final : public QWidget
        {
        public:
            explicit SideHead( QWidget* Parent ) : QWidget( Parent )
            {
                setFixedHeight( 41 );
                connect( &fs::ThemeManager::instance(), &fs::ThemeManager::changed, this, qOverload<>( &QWidget::update ) );
            }
            void Set( const QList<std::pair<QString, QString>>& Texts )
            {
                texts_ = Texts; update();
                QStringList All; for( const auto& [Name, Note] : Texts ) All.append( Name + QStringLiteral( ", " ) + Note );
                setAccessibleName( All.join( QStringLiteral( " / " ) ) ); setToolTip( All.join( '\n' ) );
            }
        protected:
            void paintEvent( QPaintEvent* ) override
            {
                QPainter Painter( this );
                const auto& Colors = fs::themeColorsFor( this );
                Painter.fillRect( rect(), Colors[ Token::Head ] );
                const int Count = qMax( 1, int( texts_.size() ) );
                // 아래 내용의 경계와 맞춘다. 내용은 세로 스크롤 막대만큼 좁다.
                const int Half = ( ( wide_ ? wide_() : width() ) - 1 ) / 2;
                for( int At = 0; At < texts_.size(); ++At ) {
                    const int Left = At ? Half + 1 : 0, Right = Count > 1 && !At ? Half : width();
                    const QRect Room( Left + 16, 0, Right - Left - 24, height() );
                    Painter.setFont( fs::pixelFont( font(), 15, QFont::DemiBold ) ); Painter.setPen( Colors[ Token::Fg ] );
                    Painter.drawText( Room.adjusted( 0, 3, 0, 0 ), Qt::AlignLeft | Qt::AlignTop | Qt::TextSingleLine, Painter.fontMetrics().elidedText( texts_[ At ].first, Qt::ElideMiddle, Room.width() ) );
                    Painter.setFont( fs::pixelFont( font(), 12 ) ); Painter.setPen( Colors[ Token::Fg2 ] );
                    Painter.drawText( Room.adjusted( 0, 0, 0, -4 ), Qt::AlignLeft | Qt::AlignBottom | Qt::TextSingleLine, Painter.fontMetrics().elidedText( texts_[ At ].second, Qt::ElideRight, Room.width() ) );
                }
                if( Count > 1 ) Painter.fillRect( Half, 0, 1, height(), Colors[ Token::Line ] );
            }
        public:
            std::function<int()> wide_;
        private:
            QList<std::pair<QString, QString>> texts_;
        };

        class DiffPane final : public DiffView
        {
        public:
            explicit DiffPane( QWidget* Parent ) : DiffView( Parent ), answer_( this ), rowWork_( new Latest( this ) ), trust_( new TrustWatch( this ) )
            {
                setFocusPolicy( Qt::StrongFocus );      // 글도 단추도 없는 안내가 보이는 동안 포커스를 지킨다
                auto* Layout = new QVBoxLayout( this ); Layout->setContentsMargins( 0, 0, 0, 0 ); Layout->setSpacing( 0 );
                tools_ = new Strip( Token::Surface, Qt::BottomEdge, this ); tools_->setObjectName( QStringLiteral( "hc.git.diff.tools" ) );
                auto* Row = WrapRow( tools_ ); Row->setContentsMargins( 8, 8, 8, 8 );
                previous_ = new fm::ui::Button( tr( "\u2191 이전 차이(&P)" ), tools_ ); next_ = new fm::ui::Button( tr( "\u2193 다음 차이(&N)" ), tools_ );
                count_ = new fm::ui::Label( QString(), fm::ui::Label::Meta, tools_ ); count_->setElideMode( Qt::ElideRight );
                modes_ = new fm::ui::SegmentedControl( { tr( "나란히" ), tr( "위아래" ), tr( "내용만" ) }, tools_ );
                modes_->setSegmentSize( fm::ui::SegmentedControl::Compact ); modes_->setSingleTabStop( true ); modes_->setAccessibleName( tr( "보기 방식" ) );
                compare_ = new fm::ui::Button( tr( "HyperCompare로 열기(&O)" ), tools_ );
                for( auto* Button : { previous_, next_, compare_ } ) MakeSmall( Button );
                previous_->setObjectName( QStringLiteral( "hc.git.diff.previous" ) ); next_->setObjectName( QStringLiteral( "hc.git.diff.next" ) ); compare_->setObjectName( QStringLiteral( "hc.git.diff.compare" ) );
                Row->addWidget( previous_, 0, 0 ); Row->addWidget( next_, 0, 0 ); Row->addWidget( count_, 1, 1, 130 ); Row->addWidget( modes_, 0, 0 ); Row->addWidget( compare_, 0, 0 );
                Layout->addWidget( tools_ );
                head_ = new SideHead( this ); Layout->addWidget( head_ );
                stack_ = new QStackedWidget( this ); Layout->addWidget( stack_, 1 );
                canvas_ = new DiffCanvas( stack_ ); canvas_->setObjectName( QStringLiteral( "hc.git.diff.text" ) );
                notice_ = new Notice( stack_ ); notice_->setObjectName( QStringLiteral( "hc.git.diff.notice" ) );
                stack_->addWidget( canvas_ ); stack_->addWidget( notice_ );
                setFocusProxy( canvas_ );
                head_->wide_ = [this] { return stack_->currentWidget() == canvas_ ? canvas_->viewport()->width() : width(); };
                connect( canvas_->verticalScrollBar(), &QScrollBar::rangeChanged, head_, qOverload<>( &QWidget::update ) );

                connect( previous_, &QPushButton::clicked, this, [this] { step( -1 ); } );
                connect( next_, &QPushButton::clicked, this, [this] { step( 1 ); } );
                connect( canvas_, &DiffCanvas::sigStep, this, [this]( const int Direction ) { step( Direction ); } );
                connect( canvas_, &DiffCanvas::sigMoved, this, [this] { refreshTools(); } );
                connect( modes_, &fm::ui::SegmentedControl::currentIndexChanged, this, [this]( const int Index ) { apply( Mode( Index ) ); } );
                // 단추는 지금 요청의 답이 있을 때만 켜진다. 보고 있는 것과 보내는 것이 언제나 같다.
                connect( compare_, &QPushButton::clicked, this, [this] { if( content() ) emit sigCompare( content()->request_ ); } );
                slow_.setSingleShot( true ); slow_.setInterval( 300 );
                connect( &slow_, &QTimer::timeout, this, [this] { const bool Mine = HoldsFocus( this ); notice_->Set( tr( "차이를 읽는 중…" ), {} ); present( notice_, Mine ); emit sigChanged(); } );
                // 신뢰가 바뀌면 보이던 내용을 비우고 같은 것을 다시 묻는다. 허용하지 않았으면 그 이유가 보인다.
                connect( trust_, &TrustWatch::sigChanged, this, [this] { ask( answer_.Asked() ); } );
                modes_->setCurrentIndex( int( mode_ ) );
                refreshTools();
            }
            ~DiffPane() override { answer_.Drop(); }

            void Show( const DiffRequest& Request ) override { ask( Wanted{ Request, false } ); }
            void Clear() override { ask( std::nullopt ); }
            void SetMode( const Mode Value ) override { modes_->setCurrentIndex( int( Value ) ); }
            Mode CurrentMode() const override { return mode_; }
            void SetToolBarVisible( const bool Visible ) override
            {
                tools_->setVisible( Visible ); head_->setVisible( Visible );
                canvas_->SetInlineMarks( Visible );
            }
            QString Title() const override
            {
                const auto Asked = request(); const auto& Path = Asked.new_.kind_ == DiffSide::Kind::None ? Asked.old_.path_ : Asked.new_.path_;
                return Path.isEmpty() ? tr( "차이" ) : tr( "%1 차이" ).arg( FileName( Path ) );
            }
            QString StatusLeft() const override { return tr( "Ctrl+Q 닫기 · Tab으로 드나들기" ); }
            QString StatusRight() const override
            {
                if( !content() ) return answer_.Reading() && !slow_.isActive() ? tr( "읽는 중…" ) : QString();
                if( content()->obstacle_ != Obstacle::None || !content()->Both() ) return {};
                const auto& Old = content()->sides_[ 0 ]; const auto& New = content()->sides_[ 1 ];
                const bool Kinds = Old.ending_ != New.ending_ && !Old.ending_.isEmpty() && !New.ending_.isEmpty();
                const auto Endings = Kinds ? QStringLiteral( "%1 → %2" ).arg( endingName( Old.ending_ ), endingName( New.ending_ ) ) : content()->breaksDiffer_ ? tr( "섞인 자리" ) : QString();
                const auto Encodings = Old.encoding_ != New.encoding_ || Old.bom_ != New.bom_ ? QStringLiteral( "%1 → %2" ).arg( encodingName( Old ), encodingName( New ) ) : QString();
                if( content()->SameText() ) {
                    if( !Endings.isEmpty() && !Encodings.isEmpty() ) return tr( "줄 끝과 인코딩만 다름(%1 · %2)" ).arg( Endings, Encodings );
                    if( !Endings.isEmpty() ) return tr( "줄 끝만 다름(%1)" ).arg( Endings );
                    if( !Encodings.isEmpty() ) return tr( "인코딩만 다름(%1)" ).arg( Encodings );
                    return tr( "차이 없음" );
                }
                QStringList Parts;
                if( !Endings.isEmpty() ) Parts.append( tr( "줄 끝 차이는 숨김" ) );
                if( !Encodings.isEmpty() ) Parts.append( tr( "인코딩 다름(%1)" ).arg( Encodings ) );
                return Parts.join( QStringLiteral( " · " ) );
            }

        private:
            static QString endingName( const QString& Value ) { return Value == QStringLiteral( "mixed" ) ? tr( "섞임" ) : Value; }
            static QString encodingName( const DiffText& Value ) { return Value.bom_ && Value.encoding_ == QStringLiteral( "UTF-8" ) ? QStringLiteral( "UTF-8 BOM" ) : Value.encoding_; }

            struct Wanted { DiffRequest request_; bool pointer_ = false; bool operator==( const Wanted& ) const = default; };   // pointer_ 는 LFS 주소를 글로 보는지
            [[nodiscard]] const DiffContent* content() const { return answer_.Get() ? answer_.Get()->get() : nullptr; }
            [[nodiscard]] DiffRequest request() const { return answer_.Asked() ? answer_.Asked()->request_ : DiffRequest(); }

            // 안내가 보이는 동안 숨은 본문이 포커스를 받지 않게 한다. 단추가 있으면 그 단추가, 없으면 이 화면이 받는다.
            void present( QWidget* Which, const bool Mine )
            {
                stack_->setCurrentWidget( Which );
                auto* Next = Which == canvas_ ? static_cast<QWidget*>( canvas_ ) : FirstControl( notice_ );
                setFocusProxy( Next );
                if( Mine && ( Next ? !HoldsFocus( Next ) : window()->focusWidget() != this ) ) ( Next ? Next : this )->setFocus();
            }

            void ask( std::optional<Wanted> Next )
            {
                const bool Mine = HoldsFocus( stack_ ) || window()->focusWidget() == this;
                // 앞의 내용과 고른 글, 단추를 먼저 비운다. 새 내용이 오기 전에는 아무것도 복사하거나 보낼 수 없다.
                rowWork_->Cancel(); trust_->Stop(); slow_.stop(); notice_->ClearButtons(); canvas_->Set( {}, {} ); present( canvas_, Mine );
                // 작업 폴더의 파일은 같은 요청이어도 내용이 바뀌었을 수 있으므로 언제나 다시 읽는다.
                if( !answer_.Ask( std::move( Next ) ) ) answer_.Drop();
                if( answer_.Asked() ) {
                    slow_.start();
                    using Built = std::pair<std::shared_ptr<const DiffContent>, std::shared_ptr<const DiffRows>>;
                    answer_.Read( [Key = *answer_.Asked(), Values = Settings(), Mode = mode_]( const OperationContext& Context ) {
                        auto Content = BuildDiff( Key.request_, Values, Key.pointer_, Context );
                        auto Rows = Content->obstacle_ == Obstacle::None ? Content->Rows( Mode, Context.stopToken_ ) : nullptr;
                        return Built( std::move( Content ), std::move( Rows ) );
                    }, [this]( Built Got ) {
                        slow_.stop(); answer_.Set( std::move( Got.first ) ); trust_->Start( content()->trust_ );
                        // 읽는 사이에 보기 방식을 바꾸었으면 줄 구성만 다시 만든다.
                        if( Got.second && Got.second->mode_ != mode_ ) arrange(); else show( std::move( Got.second ) );
                    } );
                }
                refreshHead(); refreshTools();
                emit sigChanged();
            }

            void apply( const Mode Value )
            {
                if( std::exchange( mode_, Value ) == Value ) return;
                if( content() && content()->obstacle_ == Obstacle::None ) arrange(); else { refreshHead(); refreshTools(); }
            }

            // 줄이 수십만이면 줄 구성에도 시간이 걸린다. 그동안 지금 보기를 그대로 둔다. 같은 두 파일이므로 고른 글과 단추는 여전히 맞다.
            void arrange()
            {
                rowWork_->Run( [Content = *answer_.Get(), Mode = mode_]( const OperationContext& Context ) { return Content->Rows( Mode, Context.stopToken_ ); },
                    [this]( std::shared_ptr<const DiffRows> Rows ) { if( content() ) show( std::move( Rows ) ); } );
            }

            // 쪽 머리의 글: 이름 · 경로 / 어디의 것인지 · 크기 · 인코딩
            std::pair<QString, QString> describe( const int At ) const
            {
                const auto Request = request(); const auto& Asked = At ? Request.new_ : Request.old_;
                if( Asked.kind_ == DiffSide::Kind::None ) return { At ? tr( "지운 뒤" ) : tr( "앞 버전 없음" ), At ? tr( "이 커밋에서 지운 파일" ) : tr( "이 커밋에서 새로 추가한 파일" ) };
                const auto Name = Asked.label_.isEmpty() ? Asked.kind_ == DiffSide::Kind::WorkFile ? tr( "현재" ) : ShortId( Asked.commit_ ) : Asked.label_;
                QStringList Notes{ Asked.kind_ == DiffSide::Kind::WorkFile ? tr( "작업 폴더" ) : tr( "커밋 %1" ).arg( ShortId( Asked.commit_ ) ) };
                if( content() ) {
                    const auto& Side = content()->sides_[ size_t( At ) ];
                    if( !Side.exists_ ) Notes.append( tr( "이 버전에는 없음" ) );
                    else {
                        if( Side.size_ >= 0 ) Notes.append( SizeText( Side.size_ ) );
                        if( !Side.encoding_.isEmpty() ) Notes.append( encodingName( Side ) );
                    }
                }
                return { Name + QStringLiteral( " · " ) + DisplayPath( Asked.path_ ), Notes.join( QStringLiteral( " · " ) ) };
            }

            void refreshHead()
            {
                if( !answer_.Asked() ) return head_->Set( {} );
                const auto Old = describe( 0 ), New = describe( 1 );
                if( mode_ == Mode::SideBySide || ( content() && content()->obstacle_ != Obstacle::None ) ) return head_->Set( { Old, New } );
                if( mode_ == Mode::Content ) return head_->Set( { ( content() ? content()->sides_[ 1 ].exists_ : request().new_.kind_ != DiffSide::Kind::None ) ? New : Old } );
                head_->Set( { { Old.first + QStringLiteral( " → " ) + New.first, Old.second + QStringLiteral( " → " ) + New.second } } );
            }

            void show( std::shared_ptr<const DiffRows> Rows )
            {
                const bool Mine = HoldsFocus( stack_ ) || window()->focusWidget() == this;
                refreshHead();
                notice_->ClearButtons();
                const auto& Value = *content();
                if( Value.obstacle_ == Obstacle::None ) {
                    canvas_->Set( *answer_.Get(), std::move( Rows ) );
                    if( canvas_->Rows() ) present( canvas_, Mine );
                    else {
                        // 위아래는 바뀐 곳만 보이므로 다르지 않으면 보일 줄이 없다. 빈 파일도 여기로 온다.
                        const auto Reason = StatusRight();
                        notice_->Set( Value.SameText() ? tr( "내용이 같습니다" ) : tr( "빈 파일입니다" ), Value.SameText() && Reason != tr( "차이 없음" ) ? Reason : QString() );
                        present( notice_, Mine );
                    }
                }
                else { canvas_->Set( {}, {} ); explain( Value ); present( notice_, Mine ); }
                refreshTools();
                emit sigChanged();
            }

            static QString shortReason( const Obstacle Value )
            {
                switch( Value ) {
                case Obstacle::Binary: return tr( "바이너리" );
                case Obstacle::Image: return tr( "이미지" );
                case Obstacle::TooLarge: return tr( "큰 파일" );
                case Obstacle::TooManyLines: return tr( "줄이 많은 파일" );
                case Obstacle::NotReceived: return tr( "내용이 아직 없음" );
                case Obstacle::Lfs: return tr( "실제 파일의 주소만 있음" );
                case Obstacle::Submodule: return tr( "다른 저장소를 가리키는 항목" );
                default: return {};
                }
            }

            void explain( const DiffContent& Value )
            {
                const auto& Asked = Value.obstacleSide_ ? Value.request_.new_ : Value.request_.old_; const auto& Side = Value.sides_[ size_t( Value.obstacleSide_ ) ];
                // 다른 쪽도 다른 이유로 막혔으면 함께 적는다. 앞의 것을 풀고 나서야 알게 되지 않는다.
                const auto Other = Value.obstacles_[ size_t( 1 - Value.obstacleSide_ ) ];
                const auto Rest = Other != Obstacle::None && Other != Value.obstacle_ ? QStringLiteral( "\n" ) + ( Value.obstacleSide_ ? tr( "앞 버전: %1" ) : tr( "뒤 버전: %1" ) ).arg( shortReason( Other ) ) : QString();
                const auto Path = DisplayPath( Asked.path_ );
                const auto sizes = [&] {
                    QStringList Parts;
                    for( int At = 0; At < 2; ++At ) {
                        const auto& One = Value.sides_[ size_t( At ) ];
                        if( !One.exists_ || One.size_ < 0 ) continue;
                        Parts.append( ( One.image_.isValid() ? tr( "%1×%2 · " ).arg( One.image_.width() ).arg( One.image_.height() ) : QString() ) + SizeText( One.size_ ) );
                    }
                    return Path + QStringLiteral( "\n" ) + Parts.join( QStringLiteral( " → " ) ) + Rest;
                };
                switch( Value.obstacle_ ) {
                case Obstacle::Binary: notice_->Set( tr( "바이너리 파일은 여기서 비교하지 않습니다" ), sizes(), {}, fm::ui::glyph::File ); break;
                case Obstacle::Image: notice_->Set( tr( "이미지는 여기서 비교하지 않습니다" ), sizes(), {}, fm::ui::glyph::Image ); break;
                case Obstacle::TooLarge: notice_->Set( tr( "파일이 커서 여기서 비교하지 않습니다" ), sizes() + QStringLiteral( "\n" ) + tr( "%1까지 비교합니다. 더 큰 파일은 HyperCompare로 엽니다." ).arg( SizeText( DiffLimit ) ), {}, fm::ui::glyph::File ); break;
                case Obstacle::TooManyLines: notice_->Set( tr( "줄이 많아 여기서 비교하지 않습니다" ), sizes() + QStringLiteral( "\n" ) + tr( "%1줄까지 비교합니다. 더 긴 파일은 HyperCompare로 엽니다." ).arg( QLocale().toString( DiffLines ) ), {}, fm::ui::glyph::File ); break;
                case Obstacle::TooSlow: notice_->Set( tr( "다른 곳이 많아 비교를 마치지 못했습니다" ), sizes() + QStringLiteral( "\n" ) + tr( "여기서 쓰는 시간과 메모리의 한도를 넘었습니다. HyperCompare로 엽니다." ), {}, fm::ui::glyph::File ); break;
                case Obstacle::NotReceived:
                    notice_->Set( tr( "이 버전의 내용이 아직 없습니다" ), QStringList{ Path, Asked.label_.isEmpty() ? ShortId( Asked.commit_ ) : Asked.label_,
                        Side.size_ >= 0 ? tr( "원격에서 %1를 받아야 합니다." ).arg( SizeText( Side.size_ ) ) : tr( "원격에서 받아야 합니다." ) }.join( QStringLiteral( " · " ) ) + Rest, Picture::Cloud );
                    break;
                case Obstacle::Lfs: {
                    notice_->Set( tr( "커밋에는 실제 파일의 주소만 있습니다" ), ( Side.lfsSize_ >= 0 ? tr( "%1 · 실제 크기 %2" ).arg( Path, SizeText( Side.lfsSize_ ) ) : Path ) + Rest, Picture::Chain );
                    auto* Raw = notice_->AddButton( tr( "저장된 주소 보기(&V)" ) );
                    connect( Raw, &QPushButton::clicked, this, [this, Request = Value.request_] { if( request() == Request ) ask( Wanted{ Request, true } ); } );
                    break;
                }
                case Obstacle::Submodule: notice_->Set( tr( "다른 저장소를 가리키는 항목입니다" ), Path + Rest, Picture::Commit ); break;
                case Obstacle::Failed: {
                    const auto Text = Describe( Value.failure_.value_or( storage::Error{} ) );
                    notice_->Set( Text.title_, Text.detail_, {}, fm::ui::glyph::Warning );
                    break;
                }
                case Obstacle::None: break;
                }
            }

            void step( const int Direction )
            {
                if( const int Next = canvas_->Target( Direction ); Next >= 0 ) canvas_->GoTo( Next, true );
            }

            void refreshTools()
            {
                const auto* Value = content();
                const bool Text = Value && Value->obstacle_ == Obstacle::None;
                const int Count = Text && mode_ != Mode::Content ? canvas_->Changes() : 0, At = canvas_->CurrentChange();
                previous_->setEnabled( Count && canvas_->Target( -1 ) >= 0 ); next_->setEnabled( Count && canvas_->Target( 1 ) >= 0 );
                modes_->setEnabled( Text || !Value );
                compare_->setEnabled( Value && Value->Both() && !Value->Blocked( Obstacle::NotReceived ) && !Value->Blocked( Obstacle::Submodule ) && Value->obstacle_ != Obstacle::Failed );
                count_->setText( !Text || mode_ == Mode::Content ? QString() : !Count ? tr( "차이 없음" ) : At < 0 ? tr( "차이 %1개" ).arg( QLocale().toString( Count ) ) : tr( "차이 %1개 가운데 %2번째" ).arg( QLocale().toString( Count ), QLocale().toString( At + 1 ) ) );
            }

            Answer<Wanted, std::shared_ptr<const DiffContent>> answer_;
            Latest*             rowWork_;
            TrustWatch*         trust_;
            QTimer              slow_;
            Mode                mode_ = Mode::SideBySide;
            Strip*              tools_;
            fm::ui::Button      *previous_, *next_, *compare_;
            fm::ui::Label*      count_;
            fm::ui::SegmentedControl* modes_;
            SideHead*           head_;
            QStackedWidget*     stack_;
            DiffCanvas*         canvas_;
            Notice*             notice_;
        };
    }

    DiffView* MakeDiffView( QWidget* Parent )
    {
        return new DiffPane( Parent );
    }
}
