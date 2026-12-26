#pragma once
#include "recycleBin.hpp"

class CFSModel;

namespace hc::recycle
{
    // 파일 패널이 휴지통의 어디를 보고 있는지. 탭 이름 · 경로 조각 · 버튼 줄 · 막을 명령을 모두 여기서 정한다.
    struct PanelView
    {
        enum class Kind
        {
            None,
            Drive,          // 드라이브 하나의 내 휴지통
            Everywhere,     // 모든 드라이브의 내 휴지통
            Others,         // 다른 사용자가 이 드라이브에서 지운 항목
            Inside,         // 지운 폴더 안
            Raw,            // $I · $R 을 그대로 보는 중
        };
        struct Crumb { QString label_, path_; };

        Kind kind_ = Kind::None;
        QString volume_;                    // "C:\" ( Everywhere 는 비어 있다 )
        QString item_;                      // Inside: 지운 폴더의 실제 경로
        QString original_;                  // Inside: 지운 폴더의 원래 경로
        QString title_;                     // 탭 이름
        std::vector<Crumb> crumbs_;         // 비어 있으면 실제 경로를 그대로 보인다
        bool own_ = true;

        explicit operator bool() const { return kind_ != Kind::None; }
        // 지운 항목의 목록( 원래 이름으로 보는 중 )인가.
        bool IsList() const { return kind_ == Kind::Drive || kind_ == Kind::Everywhere || kind_ == Kind::Others; }
    };
    PanelView ViewOf(const CFSModel* Model);
    // 아직 열지 않은 탭의 이름. 저장된 위치만 보고 정하며, 휴지통 보기로 열 위치가 아니면 비어 있다.
    QString StoredTitle(const hc::storage::Locator& At);

    // 새 파일이 들어가면 안 되는 곳( 휴지통 폴더와 그 아래 전부 )인가.
    bool IsBinPath(const QString& Path);

    // 휴지통 안에서 막는 명령. 휴지통의 파일 이름과 짝이 되는 기록이 어긋나거나, 지운 파일을 고치게 되는 것들이다.
    bool IsBlockedInside(const QString& CommandId);
}
