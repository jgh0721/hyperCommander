#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/git/core/gitTypes.hpp"

/// 공통 라이브러리

/// 외부 라이브러리
#include <fmstyle/ThemeColors.h>

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QRect>
#include <QSet>
#include <vector>

class QPainter;

/// 이력의 흐름 그림. 차선은 읽는 순서대로 한 번만 정하고, 그릴 때는 그 줄이 가진 선만 본다.
namespace hc::git::ui
{
    struct GraphLine
    {
        enum Part : quint8 { Above = 1, Below = 2, Joins = 4 };     // Joins 는 점으로 모이거나 점에서 나가는 선
        quint16             lane_ = 0;
        quint8              color_ = 0;
        quint8              parts_ = 0;
        bool operator==( const GraphLine& ) const = default;
    };
    struct GraphRow
    {
        quint16             lane_ = 0;
        quint8              color_ = 0;
        std::vector<GraphLine> lines_;
        [[nodiscard]] int   Lanes() const;          // 이 줄에 필요한 차선 수
    };

    /// 커밋을 자식부터 차례로 받아 차선을 정한다. 각 차선은 다음에 나올 커밋 하나를 기다린다.
    /// 첫 부모는 자식의 차선을 이어받고, 같은 부모를 기다리는 차선들은 그 부모의 줄에서 만난다.
    class LaneBuilder
    {
    public:
        [[nodiscard]] GraphRow Next( const ObjectId& Id, const QList<ObjectId>& Parents );
    private:
        struct Lane { ObjectId waits_; quint8 color_ = 0; };    // waits_ 가 비어 있으면 빈 차선
        [[nodiscard]] int   open( const ObjectId& Waits );
        std::vector<Lane>   lanes_;
        QSet<size_t>        seen_;
        int                 nextColor_ = 0;
    };

    struct GraphLook
    {
        int                 left_ = 16;             // 첫 차선의 가운데
        int                 spacing_ = 20;
    };
    void PaintGraph( QPainter* Painter, const QRect& Rect, const GraphRow& Row, const GraphLook& Look, const fm::style::ThemeColors& Colors, bool DotOnly );
    [[nodiscard]] QColor LaneColor( int Color, const fm::style::ThemeColors& Colors );
}
