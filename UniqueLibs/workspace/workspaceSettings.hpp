#pragma once

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QJsonObject>
#include <QUuid>

namespace hc::workspace {
struct Settings {
    QString menu_ = "button";
    bool pictures_ = true;
    QString startup_ = "last";
    QString lastTab_ = "closeWhenThree";
    int sleepMinutes_ = 30;
    int draftDays_ = 30;
    bool newWindow_ = false;
    bool bringHere_ = false;
    bool restoreWindows_ = true;
    int closedLimit_ = 10;
    bool rememberPosition_ = true;
    bool operator==(const Settings&) const = default;
};

inline Settings ReadSettings(const QJsonObject& General) {
    Settings Result;
    const auto Saved = General.value("workspaces").toObject();
    if (Saved.contains("version") && Saved["version"] != 1) return Result;
    if (Saved["menu"] == "expanded") Result.menu_ = "expanded";
    Result.pictures_ = Saved["pictures"].toBool(Result.pictures_);
    const auto Start = Saved["startup"].toString();
    if (!QUuid::fromString(Start).isNull()) Result.startup_ = Start;
    if (Saved["lastTab"] == "newTab") Result.lastTab_ = "newTab";
    for (const int Minutes : {0, 10, 30, 60, 120})
        if (Saved["sleepMinutes"] == Minutes) Result.sleepMinutes_ = Minutes;
    for (const int Days : {0, 7, 30, 90, -1})
        if (Saved["draftDays"] == Days) Result.draftDays_ = Days;
    Result.newWindow_ = Saved["newWindow"].toBool(Result.newWindow_);
    Result.bringHere_ = Saved["bringHere"].toBool(Result.bringHere_);
    Result.restoreWindows_ = Saved["restoreWindows"].toBool(Result.restoreWindows_);
    for (const int Count : {0, 5, 10, 20})
        if (Saved["closedLimit"] == Count) Result.closedLimit_ = Count;
    Result.rememberPosition_ = Saved["rememberPosition"].toBool(Result.rememberPosition_);
    return Result;
}

inline QJsonObject EncodeSettings(const Settings& Value) {
    return {{"version", 1}, {"menu", Value.menu_}, {"pictures", Value.pictures_}, {"startup", Value.startup_},
            {"lastTab", Value.lastTab_}, {"sleepMinutes", Value.sleepMinutes_}, {"draftDays", Value.draftDays_},
            {"newWindow", Value.newWindow_}, {"bringHere", Value.bringHere_}, {"restoreWindows", Value.restoreWindows_},
            {"closedLimit", Value.closedLimit_}, {"rememberPosition", Value.rememberPosition_}};
}

inline void WriteSettings(QJsonObject& General, const Settings& Value) {
    auto Saved = General.value("workspaces").toObject();
    if (Saved.value("version").toInt(1) > 1) return;
    const auto Valid = EncodeSettings(ReadSettings({{"workspaces", EncodeSettings(Value)}}));
    for (auto It = Valid.begin(); It != Valid.end(); ++It) Saved[It.key()] = It.value();
    General["workspaces"] = Saved;
}
}
