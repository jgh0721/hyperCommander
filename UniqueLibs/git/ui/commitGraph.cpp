#include "stdafx.h"
#include "commitGraph.hpp"

/// 모듈

/// UIs
#include "gitParts.hpp"

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <array>

DECLARE_CMNLIBSV2_NAMESPACE

namespace hc::git::ui
{
    namespace
    {
        using fm::style::Token;
        // 시안의 파랑 · 주황 · 초록 순서다. 주황은 태그와 같은 색이라 테마 역할이 아니라 TagColor 에서 온다.
        // 뒤는 파일 종류 색이며 밝은 테마와 어두운 테마 모두 값이 있다.
        constexpr int Orange = 1;
        constexpr std::array Palette = { Token::Accent, Token::Warn, Token::Ok, Token::KZip, Token::KImg, Token::KPdf, Token::KDoc };
        // 이보다 오른쪽은 어떤 폭에서도 보이지 않는다. 차선이 수백 개인 저장소에서 줄마다 모두 담지 않게 한다.
        constexpr int StoredLanes = 64;
    }

    int GraphRow::Lanes() const
    {
        int Result = lane_ + 1;
        for( const auto& Line : lines_ ) Result = qMax( Result, Line.lane_ + 1 );
        return Result;
    }

    int LaneBuilder::open( const ObjectId& Waits )
    {
        // 지금 쓰는 색을 피해 고른다. 차선이 색보다 많으면 순서대로 되풀이한다.
        int Color = nextColor_;
        for( int Try = 0; Try < int( Palette.size() ); ++Try ) {
            const int Candidate = ( nextColor_ + Try ) % int( Palette.size() );
            if( std::none_of( lanes_.begin(), lanes_.end(), [Candidate]( const Lane& Value ) { return !Value.waits_.isEmpty() && Value.color_ == Candidate; } ) ) { Color = Candidate; break; }
        }
        nextColor_ = ( Color + 1 ) % int( Palette.size() );
        const auto Free = std::find_if( lanes_.begin(), lanes_.end(), []( const Lane& Value ) { return Value.waits_.isEmpty(); } );
        const auto At = int( Free - lanes_.begin() );
        if( Free == lanes_.end() ) lanes_.push_back( {} );
        lanes_[ At ] = { Waits, quint8( Color ) };
        return At;
    }

    GraphRow LaneBuilder::Next( const ObjectId& Id, const QList<ObjectId>& Parents )
    {
        GraphRow Result;
        const auto Before = lanes_;
        int Own = -1;
        for( int At = 0; At < int( lanes_.size() ); ++At )
            if( lanes_[ At ].waits_ == Id ) {
                if( Own < 0 ) Own = At;
                else lanes_[ At ].waits_.clear();
            }
        const bool Tip = Own < 0;
        if( Tip ) Own = open( Id );
        Result.lane_ = quint16( Own ); Result.color_ = lanes_[ Own ].color_;
        seen_.insert( qHash( Id ) );

        // 순서가 어긋나 부모가 먼저 나온 저장소에서는 기다려도 오지 않는다. 그런 부모의 선은 여기서 끝낸다.
        QList<ObjectId> Waiting;
        for( const auto& Parent : Parents )
            if( Parent != Id && !Waiting.contains( Parent ) && !seen_.contains( qHash( Parent ) ) ) Waiting.append( Parent );
        const bool Follows = !Waiting.isEmpty() && Waiting.first() == Parents.value( 0 );
        lanes_[ Own ].waits_ = Follows ? Waiting.takeFirst() : ObjectId();
        std::vector<int> Joined;
        for( const auto& Parent : Waiting ) {
            const auto Found = std::find_if( lanes_.begin(), lanes_.end(), [&Parent]( const Lane& Value ) { return Value.waits_ == Parent; } );
            Joined.push_back( Found == lanes_.end() ? open( Parent ) : int( Found - lanes_.begin() ) );
        }

        const auto add = [&Result]( const int LaneAt, const quint8 Color, const int Parts ) {
            if( LaneAt < StoredLanes || Parts & GraphLine::Joins ) Result.lines_.push_back( { quint16( LaneAt ), Color, quint8( Parts ) } );
        };
        for( int At = 0; At < int( qMax( Before.size(), lanes_.size() ) ); ++At ) {
            const bool Came = At < int( Before.size() ) && !Before[ At ].waits_.isEmpty();
            const bool Ends = Came && Before[ At ].waits_ == Id;
            const bool Goes = At < int( lanes_.size() ) && !lanes_[ At ].waits_.isEmpty();
            const bool Starts = std::find( Joined.begin(), Joined.end(), At ) != Joined.end();
            if( At == Own ) {
                if( const int Parts = ( Came ? GraphLine::Above : 0 ) | ( Goes ? GraphLine::Below : 0 ) ) add( At, Result.color_, Parts );
                continue;
            }
            if( Ends ) add( At, Before[ At ].color_, GraphLine::Above | GraphLine::Joins );
            else if( Came ) add( At, Before[ At ].color_, GraphLine::Above | GraphLine::Below );
            if( Starts ) add( At, lanes_[ At ].color_, GraphLine::Below | GraphLine::Joins );
        }
        while( !lanes_.empty() && lanes_.back().waits_.isEmpty() ) lanes_.pop_back();
        return Result;
    }

    QColor LaneColor( const int Color, const fm::style::ThemeColors& Colors )
    {
        const auto At = size_t( Color ) % Palette.size();
        return At == Orange ? TagColor( Colors ) : Colors[ Palette[ At ] ];
    }

    void PaintGraph( QPainter* Painter, const QRect& Rect, const GraphRow& Row, const GraphLook& Look, const fm::style::ThemeColors& Colors, const bool DotOnly )
    {
        const auto place = [&]( const int LaneAt ) { return qreal( Rect.left() + Look.left_ + LaneAt * Look.spacing_ ); };
        const qreal Middle = Rect.top() + Rect.height() / 2.0, Top = Rect.top(), Bottom = Rect.top() + Rect.height();
        // 점이 칸 밖이면 오른쪽 끝에 빈 점으로 남겨 커밋이 있다는 것은 보인다.
        const qreal Edge = Rect.right() - 6;
        const bool Hidden = place( DotOnly ? 0 : Row.lane_ ) > Edge;
        const QPointF Dot( Hidden ? Edge : place( DotOnly ? 0 : Row.lane_ ), Middle );
        Painter->save();
        Painter->setClipRect( Rect, Qt::IntersectClip );
        Painter->setRenderHint( QPainter::Antialiasing );
        Painter->setBrush( Qt::NoBrush );
        if( !DotOnly )
            for( const auto& Line : Row.lines_ ) {
                const qreal At = place( Line.lane_ );
                Painter->setPen( QPen( LaneColor( Line.color_, Colors ), 2, Qt::SolidLine, Qt::FlatCap ) );
                if( !( Line.parts_ & GraphLine::Joins ) || Line.lane_ == Row.lane_ ) {
                    Painter->drawLine( QPointF( At, Line.parts_ & GraphLine::Above ? Top : Middle ), QPointF( At, Line.parts_ & GraphLine::Below ? Bottom : Middle ) );
                    continue;
                }
                // 차선에서 곧게 내려오다가 모서리만 둥글게 꺾어 점으로 간다.
                const qreal Away = Line.parts_ & GraphLine::Above ? Top : Bottom, Half = Middle - Away;
                QPainterPath Path( QPointF( At, Away ) );
                Path.cubicTo( QPointF( At, Away + Half * 0.55 ), QPointF( At + ( Dot.x() - At ) * 0.45, Away + Half * 0.72 ), Dot );
                Painter->drawPath( Path );
            }
        const auto Color = LaneColor( DotOnly ? 0 : Row.color_, Colors );
        Painter->setPen( Hidden ? QPen( Color, 2 ) : QPen( Qt::NoPen ) );
        Painter->setBrush( Hidden ? Colors[ Token::Surface ] : Color );
        Painter->drawEllipse( Dot, Hidden ? 4.0 : 5.25, Hidden ? 4.0 : 5.25 );
        Painter->restore();
    }
}
