#pragma once

/// 고유 라이브러리
#include "qtViewerSurface.hpp"

namespace hc::settings { class Repository; }

namespace hc::viewer
{
    QString PluginHostExecutable();
    QtViewerSurface::PluginViewerSelectionMode ViewerSelection(settings::Repository& Settings);
    std::vector<QtViewerSurface::PluginViewerChoice> ViewerChoices(settings::Repository& Settings);
}
