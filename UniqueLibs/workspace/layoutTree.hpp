#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QHash>
#include <QJsonObject>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <optional>

namespace hc::workspace {
enum class Edge { Left, Top, Right, Bottom };

// 한 워크스페이스의 패널 배치. 위젯을 모르는 자료와 계산이다. 화면은 CPanelTree 가 그린다.
// 가지는 자식을 한 방향으로 늘어놓고, 비율의 합은 1이다. 같은 방향으로 나누면 가지를 겹치지 않고 형제로 넣는다.
struct LayoutNode {
    QString              panel_;                          // 비어 있지 않으면 잎(패널 id)
    Qt::Orientation      orientation_ = Qt::Horizontal;   // Horizontal: 좌우로 늘어놓음
    QVector<LayoutNode>  children_;
    QVector<double>      ratio_;
    bool                 IsLeaf() const { return !panel_.isEmpty(); }
    bool                 operator==(const LayoutNode&) const = default;
};

class PanelLayout {
public:
    static constexpr int MaxPanels = 6, SplitWidth = 384, SplitHeight = 240;
    // 미리 만든 배치(시안 Layouts). 필요한 패널 수는 PresetCount.
    enum class Preset { One, SideBySide, NarrowWide, Stacked, OneAndTwo, Four };
    static int                         PresetCount(Preset Kind);
    static PanelLayout                 Make(Preset Kind, const QStringList& Ids);
    // 저장한 값. Ids 의 패널이 한 번씩 모두 나오지 않으면 nullopt.
    static std::optional<PanelLayout>  Decode(const QJsonObject& Saved, const QStringList& Ids);
    QJsonObject                        Encode() const;

    const LayoutNode& Root() const { return root_; }
    // 가지를 왼쪽 · 위부터 훑은 순서. 첫째 · 둘째 패널과 Panels() 의 순서다.
    QStringList Ids() const;
    int         Count() const { return int(Ids().size()); }
    bool        Contains(const QString& Id) const { return Ids().contains(Id); }
    std::optional<Preset> Matches() const;

    // 나눔 경계. path_ 는 뿌리에서 그 가지까지 내려가는 자식 순번, index_ 는 앞쪽 자식의 순번이다.
    struct Handle { QVector<int> path_; int index_ = 0; Qt::Orientation orientation_ = Qt::Horizontal; QRect area_; };
    struct Placement { QHash<QString, QRect> panels_; QVector<Handle> handles_; bool fits_ = true; };
    using MinimumOf = std::function<QSize(const QString& Id)>;
    // 비율대로 나누되 최소 크기에 닿은 패널부터 멈춘다. 모두 지킬 수 없으면 fits_ 가 false 다.
    Placement   Arrange(const QRect& Area, int HandleWidth, const MinimumOf& Minimum) const;
    QSize       MinimumSize(int HandleWidth, const MinimumOf& Minimum) const;

    // Where 쪽을 반으로 나눠 New 를 놓는다. 여섯 개를 넘거나 없는 id 면 false.
    // Most 는 나눈 뒤의 패널 수 한도. 배치를 바꾸는 동안에는 없앨 패널과 새 패널이 함께 있어 잠깐 넘는다.
    bool        Split(const QString& Id, Edge Where, const QString& New, int Most = MaxPanels);
    // 붙어 있던 패널이 자리를 채운다. 마지막 하나는 뺄 수 없다.
    bool        Remove(const QString& Id);
    bool        Exchange(const QString& A, const QString& B);
    // 경계를 Position(Area 안의 좌표)으로 옮긴다. 그 경계에 닿은 두 자식의 비율만 바뀐다.
    bool        MoveHandle(const Handle& Which, int Position, const QRect& Area, int HandleWidth, const MinimumOf& Minimum);
    bool        EqualizeHandle(const Handle& Which);
    void        Equalize();
    // Where 쪽에 붙은 패널. 여럿이면 맞닿은 길이가 가장 긴 것, 같으면 Prefer 의 앞쪽. 없으면 빈 글자.
    QString     Neighbor(const QString& Id, Edge Where, const QRect& Area, const QStringList& Prefer = {}) const;
    // 가장 길게 맞닿은 패널. 하나뿐이면 빈 글자.
    QString     LongestBorder(const QString& Id, const QRect& Area) const;
    // 이름 없는 패널을 부르는 자리 이름: '왼쪽 패널', '오른쪽 위 패널', '가운데 패널' …. 하나뿐이면 '패널'.
    QString     PlaceName(const QString& Id) const;
    bool        operator==(const PanelLayout&) const = default;
private:
    LayoutNode root_;
};
}
