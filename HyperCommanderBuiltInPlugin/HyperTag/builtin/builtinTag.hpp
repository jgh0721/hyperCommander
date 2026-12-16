#pragma once
#include "commonLibs/plugins/pluginManifest.hpp"
#include <QString>
#include <optional>

namespace hc::tag {
    struct Options {
        QString executable_, manifestPath_, heifPath_;
        QByteArray heifHash_;
        plugins::PluginApproval approval_;
    };
    std::optional<Options> BuiltinTagOptions(bool ForceVerification = false);
}
