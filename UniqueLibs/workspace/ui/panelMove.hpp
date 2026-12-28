#pragma once

/// 고유 라이브러리
#include "panelDestination.hpp"
#include <QCoreApplication>
#include "UniqueLibs/workspace/layoutTree.hpp"
#include "UniqueLibs/workspace/workspaceSettings.hpp"

namespace hc::ui::workspace {
// 메뉴를 띄울 때의 순번은 전환하거나 탭을 닫으면 바뀐다. 놓을 때 id로 다시 확인한다.
struct TabRoute {
    QString workspace_, panel_, tab_;
    QString intoWorkspace_, intoPanel_;
    SendMode mode_ = SendMode::Move;
    int insertion_ = -1;
    std::optional<hc::workspace::Edge> split_;
    bool newWorkspace_ = false;
};

enum class EmptyPanel { Unchanged, NewTab, Close };

struct MovePlan {
    TabRoute route_;
    EmptyPanel empty_ = EmptyPanel::Unchanged;
    QString problem_, message_;
    bool Allowed() const { return problem_.isEmpty(); }
};

class MoveRules {
    Q_DECLARE_TR_FUNCTIONS(MoveRules)
public:
    static QString Blocked(bool Preview, bool Unsaved, bool Copy)
    {
        if (Preview) return tr("빠른 보기는 혼자 옮기지 못합니다. F3으로 따로 여세요.");
        if (Copy && Unsaved) return tr("저장하지 않은 문서는 복사할 수 없습니다. 저장한 뒤 다시 여세요.");
        return {};
    }

    static QString Capacity(int Tabs, int Incoming)
    {
        if (Tabs + Incoming <= 64) return {};
        return Tabs >= 64 ? tr("받는 패널의 탭이 64개입니다. 다른 패널에 놓으세요.")
                          : tr("받는 패널에 탭을 %1개까지만 더 열 수 있습니다.").arg(64 - Tabs);
    }

    // 새 패널을 만든 뒤에 출발 패널을 비운다. 복사와 같은 패널의 순서 변경은 탭을 빼지 않는다.
    static EmptyPanel Last(int Panels, int Tabs, bool Leaves, const hc::workspace::Settings& Settings)
    {
        if (!Leaves || Tabs != 1) return EmptyPanel::Unchanged;
        return Panels >= 3 && Settings.lastTab_ != "newTab" ? EmptyPanel::Close : EmptyPanel::NewTab;
    }

    static MovePlan Decide(const QList<Entry>& Entries, TabRoute Route, bool Preview, const hc::workspace::Settings& Settings)
    {
        MovePlan Plan{Route};
        const auto Reject = [&](const QString& Why) { Plan.problem_ = Why; return Plan; };
        const Entry *From = nullptr, *Into = nullptr;
        for (const auto& Value : Entries) {
            if (Value.id_ == Route.workspace_) From = &Value;
            if (Value.id_ == Route.intoWorkspace_) Into = &Value;
        }
        if (!From) return Reject(tr("보낼 워크스페이스가 닫혔습니다."));
        const PanelEntry* Source = nullptr;
        const TabEntry* Tab = nullptr;
        for (const auto& Panel : From->panels_) if (Panel.id_ == Route.panel_) {
            Source = &Panel;
            for (const auto& Item : Panel.tabs_) if (Item.id_ == Route.tab_) Tab = &Item;
        }
        if (!Tab) return Reject(tr("보낼 탭이 닫혔거나 다른 패널로 옮겨졌습니다."));
        const bool Copy = Route.mode_ == SendMode::Copy;
        if (const auto Why = Blocked(Preview, Tab->unsaved_, Copy); !Why.isEmpty()) return Reject(Why);
        bool Same = false;
        QString Name;
        if (Route.newWorkspace_) {
            if (Route.split_ || !Route.intoWorkspace_.isEmpty() || !Route.intoPanel_.isEmpty()) return Reject(tr("보낼 곳을 하나만 고르세요."));
            Name = tr("새 워크스페이스");
        } else {
            if (!Into) return Reject(tr("같은 창에 있는 워크스페이스에만 보낼 수 있습니다."));
            const PanelEntry* Target = nullptr;
            for (const auto& Panel : Into->panels_)
                if (Route.intoPanel_.isEmpty() ? Panel.current_ : Panel.id_ == Route.intoPanel_) Target = &Panel;
            if (!Target) return Reject(tr("받을 패널이 닫혔습니다."));
            Plan.route_.intoPanel_ = Target->id_;
            Same = Target == Source && !Route.split_;
            if (Route.split_) {
                if (Into->panels_.size() >= hc::workspace::PanelLayout::MaxPanels) return Reject(tr("패널은 여섯 개까지 둘 수 있습니다."));
                Name = tr("새 패널");
            } else {
                if (!Same || Copy) {
                    const auto Why = Capacity(Target->full_ ? 64 : int(Target->tabs_.size()), 1);
                    if (!Why.isEmpty()) return Reject(Why);
                }
                if (Route.insertion_ < -1 || Route.insertion_ > Target->tabs_.size()) return Reject(tr("놓을 자리가 바뀌었습니다."));
                Name = Target->name_;
            }
            if (From != Into) Name = Into->name_ + " · " + Name;
        }
        Plan.empty_ = Last(int(From->panels_.size()) + int(From == Into && Route.split_.has_value()),
                           int(Source->tabs_.size()), !Copy && !Same, Settings);
        Plan.message_ = Copy ? tr("‘%1’ 탭을 ‘%2’에 복사했습니다.").arg(Tab->title_, Name)
                             : tr("‘%1’ 탭을 ‘%2’에 옮겼습니다.").arg(Tab->title_, Name);
        if (Plan.empty_ == EmptyPanel::Close) Plan.message_ += tr(" 빈 패널을 닫았습니다.");
        return Plan;
    }
};
}
