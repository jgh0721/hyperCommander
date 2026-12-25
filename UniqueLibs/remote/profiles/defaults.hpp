#pragma once
#include <QJsonObject>
#include <QJsonArray>
namespace hc::remote::profiles
{
    inline QJsonObject Defaults()
    {
        return {{"version", 1},
                {"folders", QJsonArray{}},
                {"items", QJsonArray{}},
                {"peers", QJsonArray{}},
                {"accept", QJsonObject{{"enabled", false},
                                       {"internet", false},
                                       {"atLogon", false},
                                       {"port", 42022},
                                       {"externalAddress", ""},
                                       {"externalPort", 42022}}}};
    }
} // namespace hc::remote::profiles
