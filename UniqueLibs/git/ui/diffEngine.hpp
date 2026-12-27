#pragma once

/// 모듈

/// UIs
#include "gitParts.hpp"

/// 기타 헤더파일

/// 고유 라이브러리
#include "core/alignmentMap.hpp"
#include "core/inlineDiff.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <array>
#include <memory>

/// 두 버전을 읽어 비교한 결과. 모두 작업 스레드에서 만들고 그 뒤로는 바뀌지 않는다.
namespace hc::git::ui
{
    enum class Obstacle { None, Binary, Image, TooLarge, TooManyLines, TooSlow, NotReceived, Lfs, Submodule, Failed };
    /// 배치하고 그리는 한 줄의 글자 수. 한 줄이 아주 긴 파일( 묶은 스크립트 )을 끝까지 배치하면 한 줄에 몇 초가 걸린다.
    inline constexpr int LetterLimit = 10000;
    inline constexpr int TabLetters = 4;

    struct DiffText
    {
        bool                exists_ = false;
        qint64              size_ = -1;             // 저장된 크기. 모르면 -1
        QString             encoding_;              // UTF-8, CP949 …
        bool                bom_ = false;
        QString             ending_;                // CRLF, LF, CR, mixed. 한 줄뿐이면 빈 값
        std::string         text_;                  // UTF-8, 줄 끝은 \n 하나로 맞춘 것
        std::string         breaks_;                // 줄마다 원래의 줄 끝: 0 없음, 1 LF, 2 CRLF, 3 CR
        int                 columns_ = 0;           // 가장 긴 줄의 칸 수( LetterLimit 까지 )
        std::vector<std::size_t> starts_;           // 줄 시작. 줄 수만큼
        std::string         styles_;                // 바이트마다 SyntaxRole. 없으면 빈 값
        QSize               image_;
        qint64              lfsSize_ = -1;
        [[nodiscard]] int   Lines() const { return int( starts_.size() ); }
        /// 줄 끝을 뺀 한 줄.
        [[nodiscard]] std::string_view Line( int At ) const;
        [[nodiscard]] std::size_t Start( int At ) const { return starts_[ size_t( At ) ]; }
    };

    struct DiffRow
    {
        enum class Kind : quint8 { Same, Removed, Added, Changed, Hunk };
        int                 old_ = -1, new_ = -1;   // 0부터 센 줄. 그쪽에 없으면 -1
        Kind                kind_ = Kind::Same;
    };
    struct DiffRows
    {
        DiffView::Mode      mode_ = DiffView::Mode::SideBySide;
        std::vector<DiffRow> rows_;
        std::vector<int>    changes_;               // 차이마다 첫 줄의 자리
        std::vector<int>    ends_;                  // 차이마다 끝 다음 줄의 자리
        QHash<int, QString> hunks_;                 // 구역 머리의 글
    };

    struct DiffContent
    {
        DiffRequest         request_;
        std::array<DiffText, 2> sides_;
        std::array<Obstacle, 2> obstacles_{};      // 쪽마다 비교하지 못하는 이유
        Obstacle            obstacle_ = Obstacle::None;     // 그 가운데 먼저 알릴 것, 또는 비교 자체의 실패
        int                 obstacleSide_ = 1;
        std::optional<storage::Error> failure_;
        std::vector<hc::compare::Edit> edits_;
        hc::compare::AlignmentMap alignment_;
        hc::compare::InlineDiff inline_;
        std::vector<int>    apart_;                 // 자리는 나란하지만 서로 고친 것으로 보기 어려운 줄( 앞쪽 줄 번호, 오름차순 )
        QString             workTree_;
        TrustWatch::Target  trust_;                 // 이 내용을 보이는 동안 지켜볼 신뢰
        bool                breaksDiffer_ = false;  // 글은 같은데 줄 끝이 다른 줄이 있음
        [[nodiscard]] bool  Both() const { return sides_[ 0 ].exists_ && sides_[ 1 ].exists_; }
        [[nodiscard]] bool  SameText() const { return Both() && obstacle_ == Obstacle::None && edits_.empty(); }
        [[nodiscard]] bool  Blocked( Obstacle Value ) const { return obstacles_[ 0 ] == Value || obstacles_[ 1 ] == Value; }
        /// 보기 방식마다의 줄 구성. 줄 수에 비례하므로 작업 스레드에서 부른다. 취소되면 nullptr.
        [[nodiscard]] std::shared_ptr<const DiffRows> Rows( DiffView::Mode Mode, const std::stop_token& Stop = {} ) const;
    };

    /// 비교를 건너뛰는 크기와 줄 수. 이보다 큰 텍스트는 HyperCompare로 연다.
    inline constexpr qint64 DiffLimit = 5 * 1024 * 1024;
    inline constexpr int DiffLines = 400000;
    /// RawPointer 면 LFS 주소를 텍스트로 보인다.
    [[nodiscard]] std::shared_ptr<const DiffContent> BuildDiff( const DiffRequest& Request, const QJsonObject& Settings, bool RawPointer, const OperationContext& Context );
}
