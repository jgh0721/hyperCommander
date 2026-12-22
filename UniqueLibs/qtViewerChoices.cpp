#include "qtViewerChoices.hpp"

/// 고유 라이브러리
#include "productDefaults.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include "settings/appSettings.hpp"
#include "pluginHost/manifestFile.hpp"
#include "pluginHost/pluginApplicationRule.hpp"

/// 플랫폼/프레임워크 헤더파일( Windows, Boost, Qt, ... )
#include <QCoreApplication>
#include <QDir>

namespace hc::viewer
{
    QString PluginHostExecutable()
    {
        return QDir(QCoreApplication::applicationDirPath()).filePath(hc::layout::PluginHost);
    }

    QtViewerSurface::PluginViewerSelectionMode ViewerSelection(settings::Repository& Settings)
    {
        const auto Mode = Settings.Read(settings::Section::Plugins).toObject()["viewerSelection"]
            .toString(defaults::DefaultValue("plugins/viewerSelection").toString());
        using ModeType = QtViewerSurface::PluginViewerSelectionMode;
        if (Mode == "automatic") return ModeType::Automatic;
        if (Mode == "force") return ModeType::Force;
        return ModeType::Manual;
    }

    std::vector<QtViewerSurface::PluginViewerChoice> ViewerChoices(settings::Repository& Settings)
    {
        using namespace hc::plugins;
        std::vector<QtViewerSurface::PluginViewerChoice> Choices;
        const auto Root = QCoreApplication::applicationDirPath();
        for (const auto Format : {PluginFormat::Wlx,PluginFormat::DopusViewer}) {
            const bool Wlx = Format == PluginFormat::Wlx;
            const auto Items = Settings.Plugins(Wlx ? "wlx" : "dopusViewer");
            const auto Count = qMin(Items.size(),qsizetype(1000));
            for (qsizetype Index = 0; Index < Count; ++Index) {
                const auto Record = Items[Index].toObject();
                const auto Rule = PluginApplicationRule::Parse(Record.value("application"));
                if (!Rule.HasValue() || !Rule.Value().Enabled() ||
                    !Record["hostEnabled"].toBool(defaults::DefaultValue("pluginRecord/hostEnabled").toBool())) continue;
                QtViewerSurface::PluginViewerChoice Choice;
                Choice.id_ = (Wlx ? QString{} : QStringLiteral("dopus-")) + QString::number(Index);
                Choice.extensions_ = settings::Strings(Record.value("extensions"));
                auto& Options = Choice.options_;
                Options.followSelection_ = Wlx && Record["followSelection"].toBool(defaults::DefaultValue("pluginRecord/followSelection").toBool());
                Options.binaryPath_ = Record["path"].toString();
                Options.applicationRule_ = Record.value("application");
                if (Wlx && Record["detectOverride"].toBool(!Record.contains("detectOverride") && !Record["detect"].toString().isEmpty()))
                    Options.detectionOverride_ = Record["detect"].toString();
                Options.binaryPath_.replace("%COMMANDER_PATH%",Root,Qt::CaseInsensitive);
                Choice.name_ = QFileInfo(Options.binaryPath_).fileName();
                if (Wlx && Options.binaryPath_.endsWith(".wlx",Qt::CaseInsensitive)) Options.binaryPath_ += "64";
                if (QDir::isRelativePath(Options.binaryPath_)) Options.binaryPath_ = QDir(Root).absoluteFilePath(Options.binaryPath_);
                Options.executable_ = PluginHostExecutable();
                Options.defaultIniPath_ = defaults::PluginIniFile(QFileInfo(Settings.FileName()).absolutePath(),Wlx ? "wlx" : "wdx");
                Options.manifestPath_ = Record["hostManifest"].toString();
                const auto Reviewed = ParseManifest(settings::JsonBytes(Record["hostReviewed"]));
                if (Reviewed.HasValue() && Reviewed.Value().format_ == Format) {
                    if (!Wlx && !Reviewed.Value().extensions_.contains(Extension::Viewer)) continue;
                    Options.approval_.reviewed_ = Reviewed.Value();
                    Options.approval_.approved_ = true;
                    Options.approval_.granted_ = Reviewed.Value().permissions_;
                }
                // 승인 취소된 항목도 목록에 남겨 실행 시 기존 호스트가 거부 사유를 표시한다.
                Choices.push_back(std::move(Choice));
            }
        }
        return Choices;
    }
}
