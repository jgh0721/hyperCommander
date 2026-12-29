#pragma once

/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <utility>

namespace hc::workspace {
// 메뉴 파일은 사용자가 직접 편집한다. 기존 항목의 순서와 이름, 글자 키를 유지한다.
inline bool UpgradeMenu(QJsonArray& Menus, const QByteArray& BuiltIn, bool WindowsOnly = false) {
    QSet<QString> Ids, Commands;
    const auto Collect = [&](auto&& Self, const QJsonArray& Array) -> void {
        for (const auto& Value : Array) {
            const auto Entry = Value.toObject();
            Ids.insert(Entry["id"].toString());
            Commands.insert(Entry["command"].toString());
            Self(Self, Entry["items"].toArray());
        }
    };
    Collect(Collect, Menus);
    const auto Stock = QJsonDocument::fromJson(BuiltIn).object()["menus"].toArray();
    const auto KeysOf = [](const QJsonArray& Items) {
        QSet<QChar> Keys;
        for (const auto& Item : Items) {
            auto Label = Item.toObject()["label"].toString();
            Label.remove("&&");
            const auto Amp = Label.indexOf('&');
            if (Amp >= 0 && Amp + 1 < Label.size()) Keys.insert(Label[Amp + 1].toCaseFolded());
        }
        return Keys;
    };
    const auto AvoidConflict = [](QJsonObject& Entry, const QSet<QChar>& Keys) {
        auto Label = Entry["label"].toString();
        const auto Key = Label.indexOf("(&");
        if (Key >= 0 && Key + 3 < Label.size() && Keys.contains(Label[Key + 2].toCaseFolded()))
            Entry["label"] = Label.remove(Key, 4);
    };
    bool Changed = false;
    // 이전 설치에서 이미 옮긴 메뉴는 새 명령만 더한다. 지운 메뉴나 명령은 되살리지 않는다.
    QJsonArray Additions;
    for (const auto& Group : Stock) for (const auto& Entry : Group.toObject()["items"].toArray()) {
        if (Entry.toObject()["id"] != "workspaces") continue;
        for (const auto& Child : Entry.toObject()["items"].toArray()) {
            const auto Id = Child.toObject()["command"].toString();
            if (Id == "hc.workspace.newWindow" || Id == "hc.workspace.detach" ||
                Id == "hc.workspace.gather" || Id == "hc.workspace.reopenClosed") Additions.append(Child);
        }
    }
    const auto Extend = [&](auto&& Self, QJsonArray& Items) -> bool {
        for (int I = 0; I < Items.size(); ++I) {
            auto Entry = Items[I].toObject();
            if (!Entry["items"].isArray()) continue;
            auto Children = Entry["items"].toArray();
            if (Entry["id"] == "workspaces") {
                const auto Used = KeysOf(Children);
                for (const auto& Addition : std::as_const(Additions)) {
                    auto Item = Addition.toObject();
                    if (Ids.contains(Item["id"].toString()) || Commands.contains(Item["command"].toString())) continue;
                    AvoidConflict(Item, Used);
                    Children.append(Item);
                    Changed = true;
                }
            } else if (!Self(Self, Children)) continue;
            Entry["items"] = Children;
            Items[I] = Entry;
            return true;
        }
        return false;
    };
    Extend(Extend, Menus);
    if (WindowsOnly) return Changed;
    for (int I = 0; I < Menus.size(); ++I) {
        auto Menu = Menus[I].toObject();
        const bool View = Menu["id"] == "show";
        if ((!View && Menu["id"] != "tabs") || !Menu["items"].isArray()) continue;
        auto Items = Menu["items"].toArray();
        int At = View ? 0 : int(Items.size());
        const auto Keys = KeysOf(Items);
        if (!View) for (int Index = 0; Index < Items.size(); ++Index)
            if (Items[Index].toObject()["command"] == "hc.tab.moveToOther") At = Index;
        for (const auto& Group : Stock) {
            if (Group.toObject()["id"] != Menu["id"]) continue;
            for (const auto& Value : Group.toObject()["items"].toArray()) {
                auto Entry = Value.toObject();
                const auto Id = Entry["id"].toString();
                if (View ? (Id != "workspaces" && Id != "panel-layout") : Id != "tab-send-to") continue;
                if (Ids.contains(Id) || (!View && Commands.contains("hc.tab.sendTo"))) continue;
                if (View) {
                    QJsonArray Children;
                    for (const auto& Child : Entry["items"].toArray()) {
                        const auto Item = Child.toObject();
                        if (!Ids.contains(Item["id"].toString()) && !Commands.contains(Item["command"].toString()))
                            Children.append(Item);
                    }
                    if (Children.isEmpty()) continue;
                    Entry["items"] = Children;
                }
                AvoidConflict(Entry, Keys);
                Items.insert(At++, Entry);
                Changed = true;
            }
        }
        Menu["items"] = Items;
        Menus[I] = Menu;
    }
    return Changed;
}

// 단독 모드와 탭 메뉴의 이전이 끝난 뒤 부른다. 지운 항목은 다음 실행 때 되살리지 않는다.
inline void MigrateMenu(const QString& Path, const QByteArray& BuiltIn, hc::settings::Repository& Store) {
    const auto Marker = QStringLiteral("workspace-1");
    auto General = Store.Read(hc::settings::Section::General).toObject();
    auto Done = General.value("menuMigrations").toArray();
    const auto Windows = QStringLiteral("workspace-windows-1");
    if (Done.contains(Windows) || !Store.Writable()) return;
    if (QFile File(Path); File.exists()) {
        if (File.size() > 1024 * 1024 || !File.open(QIODevice::ReadOnly)) return;
        auto Root = QJsonDocument::fromJson(File.readAll()).object();
        File.close();
        auto Menus = Root.value("menus").toArray();
        if (Menus.isEmpty()) return;
        if (UpgradeMenu(Menus, BuiltIn, Done.contains(Marker))) {
            Root["menus"] = Menus;
            const auto Next = QJsonDocument(Root).toJson();
            QSaveFile Save(Path);
            if (Next.size() > 1024 * 1024 || !Save.open(QIODevice::WriteOnly) ||
                Save.write(Next) != Next.size() || !Save.commit()) return;
        }
    }
    if (!Done.contains(Marker)) Done.append(Marker);
    Done.append(Windows);
    General["menuMigrations"] = Done;
    Store.Put(hc::settings::Section::General, General);
}
}
