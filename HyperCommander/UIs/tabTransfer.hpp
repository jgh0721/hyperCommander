#pragma once

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리
#include "UniqueLibs/workspace/ui/panelMove.hpp"
#include "UniqueLibs/workspace/workspaceState.hpp"

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들
class CmpPanel;
class CPanelSet;
class CWorkspaceManager;

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )

#include <functional>
#include <utility>

// 화면이 있는 워크스페이스끼리는 탭의 페이지와 목록 모델을 그대로 넘긴다.
// 성공하면 빈 문자열, 취소하거나 실패하면 상태 줄에 보일 이유를 돌려준다.
class CTabTransfer final
{
    Q_DECLARE_TR_FUNCTIONS( CTabTransfer )
  public:
    using Plan = hc::ui::workspace::MovePlan;
    using Panel = hc::workspace::Panel;
    using Tab = hc::workspace::TabState;
    using Open = std::function<CPanelSet*()>;

    static QString Dispatch( CWorkspaceManager* Manager, const Plan& Request );
    static QString Apply( CPanelSet* Source, CPanelSet* Destination, const Plan& Request );
    static QString Merge( CmpPanel* From, CmpPanel* To, const QStringList& Ids );
    // 배치를 줄일 때 여러 패널의 탭을 앞에서부터 차례로 모두 옮긴다. 하나라도 옮기지 못하면 앞서 옮긴 것까지 되돌린다.
    // 되돌리기는 처음 떼어 낸 탭과 자리를 그대로 쓰므로 옮길 때의 검사에 막히지 않는다.
    // 받는 패널은 보던 탭을 그대로 보인다. 보낸 패널에는 빈 폴더 탭이 하나 남고, 그 패널은 CPanelSet이 없앤다.
    // Try 면 다 옮겨지는지만 보고 되돌린다.
    static QString MoveAll( const QList<std::pair<CmpPanel*, CmpPanel*>>& Moves, bool Try = false );
    // KeepPanel이면 마지막 탭을 옮겨도 패널을 닫지 않는다.
    static QString Move( CmpPanel* From, CmpPanel* To, int Index, int At, bool KeepPanel = false );
    static bool CanCopy( CmpPanel* From, int Index );
    static QString Copy( CmpPanel* From, CmpPanel* To, int Index, int At );

    // 저장된 목록에만 보낼 때. true이면 먼저 도착지 화면을 만든 뒤 Apply를 부른다.
    static bool NeedsPage( CmpPanel* From, int Index, const Plan& Request );
    static QString SendTo( CPanelSet* Source, Panel* Sleeping, const Plan& Request, const Open& EnsurePage );
    static QString Store( CPanelSet* Source, Panel& Destination, const Plan& Request );
#ifdef QT_TESTLIB_LIB
    static inline int failAfterForTest_ = 0;
    static inline std::function<bool()> askPreviewForTest_;
#endif
  private:
    struct Page;
    static Tab folder( CmpPanel* From, int Index );
    static bool place( CmpPanel* Owner, const Page& Item, int At );
    // Show는 옮긴 탭 가운데 받는 패널이 보일 것의 순번. -1이면 보던 탭을 그대로 둔다.
    static QString movePages( CmpPanel* From, CmpPanel* To, const QStringList& Ids, int At, int Show, bool Close );
    static void bind( CmpPanel* From, CmpPanel* To, int Index );
    static void removeSeed( CmpPanel* To, const QString& Id );
};
