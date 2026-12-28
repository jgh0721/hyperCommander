#pragma once

/// 고유 라이브러리
#include "workspaceModel.hpp"
#include "UniqueLibs/workspace/layoutTree.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QWidget>

namespace fm::ui { class PanelTabStrip; }

namespace hc::ui::workspace {
// 위치는 모두 배치와 같은 좌표계. 탭 줄은 PanelTabStrip::insertionIndexAt과 표시할 선의 x를 넘긴다.
struct TabDropInput {
    QString source_, name_;              // 출발 패널 id, 받는 패널 표시 이름
    QRect strip_;
    int insertion_ = -1, lineX_ = -1;
    int tabs_ = 0, handleWidth_ = 0;
    bool copy_ = false, unsaved_ = false, quick_ = false;
    // 숨은 패널은 제외하고 실제 탭 줄에서 순번, 선 위치, 탭 수만 읽어 둔다.
    void ReadStrip(const QWidget* View, const fm::ui::PanelTabStrip* Strip, QPoint Cursor);
};

struct TabDrop {
    enum class Kind { Invalid, Insert, Append, Split };
    Kind kind_ = Kind::Invalid;
    QString panel_, hint_;
    int insertion_ = -1;
    hc::workspace::Edge edge_ = hc::workspace::Edge::Right;
    QRect panelRect_, mark_;
    QList<hc::workspace::Edge> edges_;
    bool Allowed() const { return kind_ != Kind::Invalid; }
};
TabDrop TabDropAt(const hc::workspace::PanelLayout& Layout, const hc::workspace::PanelLayout::Placement& Placed,
                  QPoint Cursor, const TabDropInput& Input);

// 입력을 받지 않는 도구 창. 끌기 끝·워크스페이스 전환 때 hide()한다.
class TabDropOverlay final : public QWidget {
    Q_OBJECT
public:
    explicit TabDropOverlay(QWidget* Parent);
    void ShowDrop(const QWidget* View, const TabDrop& Drop, QPoint Cursor, const TabEntry& Tab);
protected:
    void paintEvent(QPaintEvent*) override;
private:
    TabDrop drop_;
    QPoint cursor_;
    TabEntry tab_;
};
}
