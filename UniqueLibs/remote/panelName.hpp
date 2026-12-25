#pragma once
#include "panelLocation.hpp"
#include <functional>

namespace hc::remote::panel
{
    // Capture the encoding once on the UI thread for all conflict retries.
    inline std::function<std::optional<Location>(const QString&)> NewName(const Location &Folder, const QJsonObject &Section)
    {
        if (!IsRemote(Folder) || Folder.kind_ != storage::LocatorKind::Plugin) return {};
        return [Folder, Codec = Charset(Profile(Section, Id(Folder)))](const QString &Name) -> std::optional<Location> {
            const auto Raw = NameBytes(Name, Codec);
            return Raw ? Child(Folder, *Raw) : std::nullopt;
        };
    }
}
