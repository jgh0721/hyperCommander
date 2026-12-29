#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QDateTime>
#include <QIcon>
#include <QList>
#include <QPixmap>
#include <QRectF>
#include <QString>

namespace hc::ui::workspace {
// 화면이 그릴 자료. 패널이나 모델을 가리키지 않으므로 아직 열지 않은 워크스페이스도 똑같이 그린다.
// 관리자(CWorkspaceManager)가 만들고, 위젯은 신호로만 되돌려 알린다.

// 카드에 하나만 보인다. 앞에 있는 것이 먼저다(시안 SwitchStates).
enum class Badge { Answer, Disconnected, Unsaved, Copy, Playing, Terminal, None };

struct TabEntry {
    QString id_, title_, place_;   // place_: 사람이 읽는 위치
    QIcon   icon_;
    int     color_ = 0;
    bool    tool_ = false, unsaved_ = false;
    QString selection_;            // 고른 항목('파일 2개'). 비어 있으면 찾기 화면이 그 줄을 빼고 보인다
};
struct PanelEntry {
    QString         id_, name_;    // name_: 붙인 이름, 없으면 자리 이름
    QRectF          area_;         // 워크스페이스 안의 자리(0..1)
    QList<TabEntry> tabs_;
    int             active_ = 0;
    bool            current_ = false, target_ = false, pinned_ = false, full_ = false;  // full_: 탭 64개
};
struct Entry {
    QString           id_, name_, icon_;   // icon_: IconNames() 가운데 하나
    int               number_ = 0;         // 1..9, 없으면 0
    bool              current_ = false, opened_ = false;
    QList<PanelEntry> panels_;
    Badge             badge_ = Badge::None;
    QString           badgeText_;          // '복사 64%', '터미널 3개'
    QPixmap           picture_;            // 떠날 때 찍은 창 그림. 없으면 배치 그림을 그린다
    QRectF            pictureArea_{0, 0, 1, 1};  // 그 그림 안에서 패널들이 차지하는 자리(0..1). 찾은 탭의 패널을 표시할 때 쓴다
    bool              otherWindow_ = false;     // current_ 는 이 창, 둘 다 아니면 어느 창에도 보이지 않는다
    bool              detached_ = false;        // 이 항목을 보이는 창이 분리한 창이다
    bool              canDetach_ = false;       // 이 항목을 새 창으로 떼어 낼 수 있다
    bool              canBring_ = true;         // 다른 창에서 이 창으로 가져올 수 있다
    QString           bookSummary_;
    int               TabCount() const { int Sum = 0; for (const auto& Panel : panels_) Sum += int(Panel.tabs_.size()); return Sum; }
};
// 목록을 보는 창의 설정. 창 수는 current_ 와 otherWindow_ 를 표시한 항목으로 센다.
struct WindowOptions {
    bool newWindow_ = false, bringHere_ = false;   // Enter. Ctrl+Enter 는 반대
};
struct ClosedEntry {
    QString   id_, name_, icon_;
    QDateTime closed_;
    int       panels_ = 0, tabs_ = 0;
};

QString CloseWindowTip(const QString& Name);

// 최근 폴더. 전환 화면의 찾기에만 쓴다.
struct FolderEntry { QString title_, place_; };

QStringList IconNames();                               // folder, git, terminal, document, picture …
QString     IconTitle(const QString& Name);             // 고르기 화면과 화면 읽기 프로그램이 쓰는 이름
QIcon       WorkspaceIcon(const QString& Name, const QWidget* On);
}
