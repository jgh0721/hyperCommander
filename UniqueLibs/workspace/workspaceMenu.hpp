#pragma once

/// 고유 라이브러리
#include "UniqueLibs/settings/appSettings.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>

namespace hc::workspace {
// 메뉴 파일은 사용자가 직접 편집한다. 기존 항목의 순서와 이름, 글자 키를 유지한다.
inline bool UpgradeMenu(QJsonArray& Menus, const QByteArray& BuiltIn) {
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
    bool Changed = false;
    for (int I = 0; I < Menus.size(); ++I) {
        auto Menu = Menus[I].toObject();
        const bool View = Menu["id"] == "show";
        if ((!View && Menu["id"] != "tabs") || !Menu["items"].isArray()) continue;
        auto Items = Menu["items"].toArray();
        int At = View ? 0 : int(Items.size());
        int Index = 0;
        QSet<QChar> Keys;
        for (const auto& Existing : Items) {
            const auto Entry = Existing.toObject();
            auto Label = Entry["label"].toString();
            Label.remove("&&");
            const auto Amp = Label.indexOf('&');
            if (Amp >= 0 && Amp + 1 < Label.size()) Keys.insert(Label[Amp + 1].toCaseFolded());
            if (!View && Entry["command"] == "hc.tab.moveToOther") At = Index;
            ++Index;
        }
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
                auto Label = Entry["label"].toString();
                const auto Key = Label.indexOf("(&");
                if (Key >= 0 && Key + 3 < Label.size() && Keys.contains(Label[Key + 2].toCaseFolded()))
                    Entry["label"] = Label.remove(Key, 4);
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
    if (Done.contains(Marker) || !Store.Writable()) return;
    if (QFile File(Path); File.exists()) {
        if (File.size() > 1024 * 1024 || !File.open(QIODevice::ReadOnly)) return;
        auto Root = QJsonDocument::fromJson(File.readAll()).object();
        File.close();
        auto Menus = Root.value("menus").toArray();
        if (Menus.isEmpty()) return;
        if (UpgradeMenu(Menus, BuiltIn)) {
            Root["menus"] = Menus;
            const auto Next = QJsonDocument(Root).toJson();
            QSaveFile Save(Path);
            if (Next.size() > 1024 * 1024 || !Save.open(QIODevice::WriteOnly) ||
                Save.write(Next) != Next.size() || !Save.commit()) return;
        }
    }
    Done.append(Marker);
    General["menuMigrations"] = Done;
    Store.Put(hc::settings::Section::General, General);
}
}
