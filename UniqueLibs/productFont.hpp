#pragma once
#include "productDefaults.hpp"
#include <QFont>

namespace hc::theme
{
    inline QFont DisplayFont(const QJsonObject& Fonts, const QString& Role)
    {
        const auto Record = Fonts[Role].toObject();
        const auto Default = hc::defaults::FontDefaults(Role);
        const auto Family = Record["family"].toString(Default["family"].toString());
        const int Size = Record["pointSize"].toInt(Default["pointSize"].toInt());
        QFont Font(Family, Size);
        Font.setStyleStrategy(QFont::PreferAntialias);
        Font.setHintingPreference(QFont::PreferFullHinting);
        return Font;
    }
}
