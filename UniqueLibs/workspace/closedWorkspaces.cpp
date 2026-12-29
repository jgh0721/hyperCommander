#include "stdafx.h"
#include "closedWorkspaces.hpp"

/// 모듈

/// UIs

/// 기타 헤더파일

/// 고유 라이브러리

/// 공통 라이브러리

/// 외부 라이브러리

/// 선언 헤더파일들

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QUuid>

namespace hc::workspace {
namespace {
void collect(RecoveryIds& Ids, const Workspace& W) {
    for (const auto* Panels : {&W.panels_, &W.fixed_}) {
        for (const auto& P : *Panels) for (const auto& Tab : P.tabs_) {
            Ids.tabs_.insert(Tab.id_);
            const auto Session = ViewerSessionOf(Tab);
            if (!Session.isEmpty()) Ids.viewers_.insert(Session);
        }
    }
}

void renamePanels(QJsonObject& Node, const QHash<QString, QString>& Names) {
    if (Node.contains("panel")) {
        const auto Id = Node["panel"].toString();
        Node["panel"] = Names.value(Id, Id);
        return;
    }
    auto Children = Node["children"].toArray();
    for (int I = 0; I < Children.size(); ++I) {
        auto Child = Children[I].toObject();
        renamePanels(Child, Names);
        Children[I] = Child;
    }
    Node["children"] = Children;
}

void freshShell(TabState& Tab) {
    const auto Info = TerminalOf(Tab);
    if (!Info) return;
    // 메모리에서 곧바로 다시 열어도 파일을 거쳐 열 때와 같은 연결 정보만 넘긴다.
    TabState Fresh;
    Fresh.id_ = Tab.id_;
    Fresh.name_ = Tab.name_;
    Fresh.color_ = Tab.color_;
    SetTerminal(Fresh, *Info);
    Tab = std::move(Fresh);
}

bool resolveIds(Workspace& W, const QVector<Workspace>& Open) {
    QSet<QString> Used;
    for (const auto& Other : Open) {
        Used.insert(Other.id_);
        for (const auto* Panels : {&Other.panels_, &Other.fixed_}) for (const auto& P : *Panels) {
            Used.insert(P.id_);
            for (const auto& Tab : P.tabs_) Used.insert(Tab.id_);
        }
    }
    QHash<QString, QString> Names;
    const auto Resolve = [&](QString& Id) {
        if (!Used.contains(Id)) return;
        if (!Names.contains(Id)) Names.insert(Id, QUuid::createUuid().toString(QUuid::WithoutBraces));
        Id = Names.value(Id);
    };
    Resolve(W.id_);
    for (auto* Panels : {&W.panels_, &W.fixed_}) for (auto& P : *Panels) {
        Resolve(P.id_);
        for (auto& Tab : P.tabs_) {
            Resolve(Tab.id_);
            freshShell(Tab);
        }
    }
    if (Names.isEmpty()) return true;
    W.activePanel_ = Names.value(W.activePanel_, W.activePanel_);
    W.target_ = Names.value(W.target_, W.target_);
    for (auto* Panels : {&W.panels_, &W.fixed_}) for (auto& P : *Panels) for (auto& Tab : P.tabs_) {
        auto Detail = DetailOf(Tab);
        for (const auto* Key : {"panel", "at"}) {
            const auto Id = Detail.value(Key).toString();
            if (Names.contains(Id)) Detail[Key] = Names.value(Id);
        }
        SetDetail(Tab, Detail);
    }
    auto Layout = W.layout_.Encode();
    renamePanels(Layout, Names);
    QStringList Panels;
    for (const auto& P : std::as_const(W.panels_)) Panels.append(P.id_);
    auto Changed = PanelLayout::Decode(Layout, Panels);
    if (!Changed) return false;
    W.layout_ = std::move(*Changed);
    return true;
}
}

RecoveryIds ClosedIds(const Session& Value) {
    RecoveryIds Ids;
    for (const auto& Item : Value.closed_) collect(Ids, Item.workspace_);
    return Ids;
}

RecoveryIds TrimClosed(Session& Value, int Limit) {
    if (Limit != 0 && Limit != 5 && Limit != 10 && Limit != 20) Limit = 10;
    RecoveryIds Removed;
    if (Value.closed_.size() <= Limit) return Removed;
    while (Value.closed_.size() > Limit) collect(Removed, Value.closed_.takeLast().workspace_);
    auto Kept = ClosedIds(Value);
    for (const auto& W : std::as_const(Value.workspaces_)) collect(Kept, W);
    Removed.tabs_.subtract(Kept.tabs_);
    Removed.viewers_.subtract(Kept.viewers_);
    return Removed;
}

RecoveryIds RememberClosed(Session& Value, ClosedWorkspace Item, int Limit) {
    Item.closedAt_ = Item.closedAt_.isValid() ? Item.closedAt_.toUTC() : QDateTime::currentDateTimeUtc();
    Value.closed_.prepend(std::move(Item));
    return TrimClosed(Value, Limit);
}

RecoveryIds ClearClosed(Session& Value) { return TrimClosed(Value, 0); }

std::optional<ClosedWorkspace> ReopenClosed(Session& Value, int Index) {
    if (Index < 0 || Index >= Value.closed_.size() || Value.workspaces_.size() >= WorkspaceLimit) return {};
    auto Item = Value.closed_.at(Index);
    if (!resolveIds(Item.workspace_, Value.workspaces_)) return {};
    Value.workspaces_.append(Item.workspace_);
    Value.closed_.removeAt(Index);
    return Item;
}
}
