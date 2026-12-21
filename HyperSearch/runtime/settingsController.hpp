#pragma once

/// 모듈
#include "core/searchSettings.hpp"

namespace hc::search
{
    struct CommandRow {
        QString label_, scope_;
        QStringList ids_;
    };

    const QList<CommandRow>& Commands();

    inline QString CommandKey(const Preferences& Prefs,const QString& Id)
    {
        return Prefs.pages_["keys"].toObject()[Id].toString().replace("Down","↓").replace("Return","Enter");
    }

    inline QString KeySuffix(const Preferences& Prefs,const QString& Id)
    {
        const auto Key = CommandKey(Prefs,Id);
        return Key.isEmpty() ? QString() : " ("+Key+")";
    }

    struct SettingsResult {
        enum Error { None, Hotkey, Logon, Save };
        Error error_ = None;
        QString message_;
    };

    SettingsResult SaveSettings(SearchSettings& Store, Preferences Draft);
}
