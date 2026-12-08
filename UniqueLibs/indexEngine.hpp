#pragma once
#include "settings/appSettings.hpp"

namespace hc::index
{
    inline QString SearchEngine(const QJsonObject& Search)
    {
        auto Engine = Search.value("indexEngine").toString(Search.value("engine").toString());
        if (Engine == "index" || Engine == "hcindex") return "hcindex";
        return Engine == "everything" ? Engine : QStringLiteral("auto");
    }

    inline QString SearchEngine()
    {
        return SearchEngine(settings::AppSettings().Read(settings::Section::General).toObject()["search"].toObject());
    }
}
