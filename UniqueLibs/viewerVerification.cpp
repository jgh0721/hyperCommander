#include "stdafx.h"
#include "viewerVerification.hpp"

/// 고유 라이브러리
#include "document/documentWebProcess.hpp"
#include "packageVerification.hpp"
#include "pluginHost/manifestFile.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include "qtViewerChoices.hpp"

/// 플랫폼/프레임워크 헤더파일
#include <QCoreApplication>
#include <QDir>

namespace hc::packages
{
    void ConfigureViewerVerification(QObject* Owner, settings::Repository& Settings, bool Strict)
    {
        ConfigureVerification(Owner, Strict, [Directory = QCoreApplication::applicationDirPath(),
            Choices = Strict ? std::vector<QtViewerSurface::PluginViewerChoice>{} : viewer::ViewerChoices(Settings)] {
            using namespace hc::plugins;
            QList<VerificationRequest> Requests;
            const auto ViewerManifest = QDir(Directory).filePath(QString::fromLatin1(hc::layout::HyperViewerPackage) + "/hyperviewer.json");
            const auto Viewer = InspectManifestFile(ViewerManifest, {}, ManifestInspection::Paths);
            if (Viewer.HasValue() && Viewer.Value().manifest_.id_ == "builtin.hyperviewer"
                && Viewer.Value().manifest_.compatibility_ == "hyperviewer-v1") {
                Requests.append(ForPlugin(Viewer.Value()));
            }
            Requests.append(document::ProductWebVerificationRequests(Directory));
            for (const auto& Choice : Choices) {
                const auto& Options = Choice.options_;
                if (!Options.approval_.approved_) continue;
                const auto Plugin = InspectManifestFile(Options.manifestPath_, {}, ManifestInspection::Paths);
                if (Plugin.HasValue() && Plugin.Value().manifest_ == Options.approval_.reviewed_)
                    Requests.append(ForPlugin(Plugin.Value()));
            }
            return Requests;
        });
    }
}
