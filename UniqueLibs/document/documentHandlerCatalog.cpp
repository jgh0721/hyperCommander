#include "documentOpenController.hpp"
#include "UniqueLibs/productDefaults.hpp"
#include "UniqueLibs/video/videoFormats.hpp"
#include "pluginHost/manifestFile.hpp"
#include "UniqueLibs/builtinPluginCatalog.hpp"
#include "UniqueLibs/qtViewerChoices.hpp"
#include "commonLibs/document/documentFormatSupport.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include <algorithm>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QCoreApplication>
#include <QDateTime>
#include <QJsonDocument>
#include <QMap>
#include <QThread>
#include "../../commonLibs/Qt/sha256.hpp"
namespace hc::document {
DocumentHandlerTarget BuildPluginViewerTarget(const QString& Name, hc::plugins::PluginViewerOptions Options,
    const QStringList& RegisteredExtensions) {
    DocumentHandlerTarget Target; Target.plugin_ = std::move(Options); auto& Descriptor = Target.descriptor_;
    const auto Key = hc::crypto::Sha256::Hash(QFileInfo(Target.plugin_.binaryPath_).absoluteFilePath().toLower().toUtf8()).toHex().left(20);
    Descriptor.stableId_ = "plugin." + Key.toStdString(); Descriptor.name_ = Name.toStdString();
    Descriptor.kind_ = HandlerKind::Plugin; Descriptor.view_ = true; Descriptor.maxFiles_ = 16;
    for (const auto& Extension : RegisteredExtensions) Descriptor.extensions_.push_back(Extension.toStdString());
    if (Descriptor.extensions_.empty()) Descriptor.extensions_ = {"*"};
    if (const auto Rule = Target.plugin_.applicationRule_.toObject(); Rule.value("mode").toString() == "extensions") {
        Descriptor.registeredExtensions_ = Descriptor.extensions_; Descriptor.extensions_.clear();
        for (const auto& Extension : Rule.value("extensions").toArray()) Descriptor.extensions_.push_back(Extension.toString().toStdString());
    }
    const auto& Approval = Target.plugin_.approval_;
    Descriptor.available_ = Approval.approved_ && QFileInfo(Target.plugin_.binaryPath_).isFile() && QFileInfo(Target.plugin_.executable_).isFile();
    Descriptor.editable_ = Approval.reviewed_.compatibility_ == "hyperviewer-v1";
    Descriptor.delivery_ = Descriptor.editable_ ? FileDelivery::Workspace : FileDelivery::OnePerProcess;
    return Target;
}
DocumentHandlerCatalog BuildDocumentHandlerCatalog(hc::settings::Repository& Settings, const QString& Directory,
    std::vector<DocumentHandlerTarget> Plugins) {
    DocumentHandlerCatalog Result;
    const auto Editors = MigrateEditors(Settings.Read(hc::settings::Section::Editors));
    Result.defaultView_ = "builtin.hyperviewer";
    Result.defaultEdit_ = "builtin.hypereditor";
    const auto PluginConfig = Settings.Read(hc::settings::Section::Plugins).toObject();
    Result.preferBuiltinView_ = PluginConfig.value("preferBuiltinView").toBool(true);
    Result.preferBuiltinEdit_ = PluginConfig.value("preferBuiltinEdit").toBool(true);
    const auto Add = [&](DocumentHandlerTarget Target) {
        auto& Descriptor = Target.descriptor_;
        if (Descriptor.stableId_.starts_with("builtin.")) {
            const auto Apply = [&](const QString& Id) {
                const auto Rule = hc::plugins::PluginApplicationRule::Parse(hc::plugins::BuiltinApplication(PluginConfig, Id));
                if (!Rule.HasValue() || !Rule.Value().Enabled()) {
                    Descriptor.available_ = false; Descriptor.unavailableReason_ = "builtin-application-disabled"; return;
                }
                for (const auto& Ext : Rule.Value().ExcludedExtensions()) Descriptor.excludedExtensions_.push_back(Ext.toStdString());
            };
            Apply((Descriptor.stableId_ == "builtin.rhwp-editor" || Descriptor.stableId_ == "builtin.office-editor") ? QStringLiteral("builtin.hypereditor") : QString::fromStdString(Descriptor.stableId_));
            if (Descriptor.stableId_ == "builtin.rhwp-editor") Apply("builtin.rhwp");
            if (Descriptor.stableId_ == "builtin.hyperviewer") {
                const auto Rhwp = hc::plugins::PluginApplicationRule::Parse(hc::plugins::BuiltinApplication(PluginConfig, "builtin.rhwp"));
                for (const auto* Ext : {"hwp", "hwpx"}) {
                    if (!Rhwp.HasValue()) { Descriptor.excludedExtensions_.push_back(Ext); continue; }
                    const auto Allowed = Rhwp.Value().Matches(QStringLiteral("file.") + Ext);
                    if (!Allowed.HasValue() || !Allowed.Value()) Descriptor.excludedExtensions_.push_back(Ext);
                }
            }
            QJsonArray Excluded; for (const auto& Ext : Descriptor.excludedExtensions_) Excluded.append(QString::fromStdString(Ext));
            Target.plugin_.applicationRule_ = QJsonObject{{"version", 1}, {"enabled", Descriptor.available_}, {"mode", "excludeExtensions"}, {"extensions", Excluded}};
        }
        if (Result.registry_.Register(Descriptor)) Result.targets_.emplace(Descriptor.stableId_, std::move(Target));
    };
    // ts는 영상 목록에서 빼도 TypeScript와 Qt 번역 문서로 열 수 있어야 한다.
    std::vector<std::string> Formats;
    for (const auto Ext : DocumentExtensions)
        if (Ext == "ts" || std::ranges::find(VideoDocumentExtensions, Ext) == VideoDocumentExtensions.end())
            Formats.emplace_back(Ext);
    const auto Video = Settings.Read(hc::settings::Section::General).toObject().value("videoPlayer").toObject();
    for (const auto& Suffix : hc::video::VideoExtensions(Video)) {
        const auto Ext = Suffix.toStdString();
        if (std::ranges::find(Formats, Ext) == Formats.end()) Formats.push_back(Ext);
    }
    DocumentHandlerTarget Viewer;
    Viewer.descriptor_ = {"builtin.hyperviewer", "HyperViewer", HandlerKind::Plugin, FileDelivery::Workspace, Formats, true, false, true, false, 16};
    Viewer.descriptor_.maxFiles_=std::numeric_limits<std::size_t>::max();
    const QDir ViewerPackage(QDir(Directory).filePath(hc::layout::HyperViewerPackage));
    [[maybe_unused]] const auto RhwpInventory = QDir::cleanPath(QDir(QDir(Directory).filePath(hc::layout::RhwpRuntime)).filePath("runtime-inventory.json"));
    auto& Options = Viewer.plugin_; Options.binaryPath_ = ViewerPackage.filePath("HyperViewer.dll");
    Options.manifestPath_ = ViewerPackage.filePath("hyperviewer.json");
    Options.executable_ = QDir(Directory).filePath(hc::layout::PluginHost);
    QFile Manifest(Options.manifestPath_);
    if (Manifest.open(QIODevice::ReadOnly) && Manifest.size() <= 1024 * 1024) {
        const auto Parsed = hc::plugins::ParseManifest(Manifest.readAll());
        if (Parsed.HasValue() && Parsed.Value().id_ == "builtin.hyperviewer" && Parsed.Value().compatibility_ == "hyperviewer-v1") {
            Options.approval_.reviewed_ = Parsed.Value(); Options.approval_.approved_ = true; Options.approval_.granted_ = Parsed.Value().permissions_;
            Viewer.descriptor_.available_ = QFileInfo(Options.binaryPath_).isFile() && QFileInfo(Options.executable_).isFile();
        }
    }
    const QDir OfficePackage(QDir(Directory).filePath("Libs/Office"));
    const auto OfficeAssets = {"office-engine.embed.js", "office.js", "index.html", "editorAdapter.js", "LICENSE.txt", "THIRD_PARTY_LICENSES.txt"};
    const bool OfficeAvailable = QFileInfo(RhwpInventory).isFile()
        && QFileInfo(QDir(Directory).filePath("HyperEditorWeb.exe")).isFile()
        && std::all_of(OfficeAssets.begin(), OfficeAssets.end(), [&](const char* Name) {
            return QFileInfo(OfficePackage.filePath(Name)).isFile();
        });
    if (!OfficeAvailable)
        for (auto Ext : {"docx", "xlsx", "pptx"}) Viewer.descriptor_.excludedExtensions_.emplace_back(Ext);
    Viewer.descriptor_.unavailableReason_ = "hyperviewer-package-unavailable"; Add(Viewer);
#ifdef HC_RHWP_F4_RUNTIME
    DocumentHandlerTarget RhwpEditor;
    RhwpEditor.rhwpEditor_ = true; RhwpEditor.executable_ = QDir(Directory).filePath("HyperEditor.exe");
    RhwpEditor.arguments_ = "--rhwp-edit -- %FILE%";
    RhwpEditor.descriptor_ = {"builtin.rhwp-editor", "HyperEditor (HWP/HWPX)", HandlerKind::Executable,
        FileDelivery::OnePerProcess, {"hwp", "hwpx"}, false, true, true,
        QFileInfo(RhwpEditor.executable_).isFile() && QFileInfo(RhwpInventory).isFile(), 16};
    RhwpEditor.descriptor_.unavailableReason_ = "rhwp-editor-runtime-unavailable";
    auto OfficeEditor = RhwpEditor;
    OfficeEditor.descriptor_.stableId_ = "builtin.office-editor";
    OfficeEditor.descriptor_.name_ = "HyperEditor (Office)";
    OfficeEditor.descriptor_.extensions_ = {"docx", "xlsx", "pptx"};
    OfficeEditor.arguments_ = "--office-edit -- %FILE%";
    OfficeEditor.descriptor_.available_ = OfficeEditor.descriptor_.available_
        && OfficeAvailable;
    OfficeEditor.descriptor_.unavailableReason_ = "office-editor-runtime-unavailable";
    Add(std::move(OfficeEditor));
    Add(std::move(RhwpEditor));
#endif
    DocumentHandlerTarget Editor; Editor.productEditor_ = true; Editor.plugin_ = Viewer.plugin_;
    Editor.executable_ = QDir(Directory).filePath("HyperEditor.exe");
    Editor.descriptor_ = {"builtin.hypereditor", "HyperEditor", HandlerKind::Executable, FileDelivery::ArgumentList, {"*"}, false, true, true, QFileInfo(Editor.executable_).isFile(), 16};
#ifdef HC_RHWP_F4_RUNTIME
    Editor.descriptor_.excludedExtensions_ = {"hwp", "hwpx", "docx", "xlsx", "pptx"};
#endif
    Editor.descriptor_.unavailableReason_ = "hypereditor-executable-unavailable"; Add(Editor);
    for (const auto& Value : Editors["items"].toArray()) {
        const auto Item = Value.toObject(); DocumentHandlerTarget Target;
        Target.executable_ = Item["program"].toString(); Target.executable_.replace("%COMMANDER_PATH%", Directory, Qt::CaseInsensitive);
        if (QDir::isRelativePath(Target.executable_)) Target.executable_ = QDir(Directory).absoluteFilePath(Target.executable_);
        Target.arguments_ = Item["arguments"].toString(); auto& Descriptor = Target.descriptor_;
        Descriptor.stableId_ = Item["stableId"].toString().toStdString(); Descriptor.name_ = Item["name"].toString().toStdString();
        Descriptor.edit_ = true; Descriptor.editable_ = true; Descriptor.available_ = QFileInfo(Target.executable_).isFile();
        Descriptor.unavailableReason_ = "external-executable-unavailable";
        // Existing editors receive each selected file in their own process; no
        // unrecognized detect expression is treated as executable code.
        Descriptor.maxFiles_ = 16;
        for (const auto& Ext : Item["extensions"].toArray()) if (Ext.isString()) Descriptor.extensions_.push_back(Ext.toString().toStdString());
        if (Descriptor.extensions_.empty() && Item["detect"].toString() == "*") Descriptor.extensions_ = {"*"};
        Add(std::move(Target));
    }
    for (auto& Target : Plugins) {
        if (QFileInfo(Target.plugin_.binaryPath_).absoluteFilePath().compare(QFileInfo(Viewer.plugin_.binaryPath_).absoluteFilePath(), Qt::CaseInsensitive) == 0) continue;
        Add(std::move(Target));
    }
    return Result;
}
std::shared_ptr<const DocumentHandlerCatalog> SharedHandlerCatalog(hc::settings::Repository& Settings) {
    Q_ASSERT(QThread::isMainThread());
    static std::shared_ptr<const DocumentHandlerCatalog> Catalog;
    static QByteArray Key;
    static QMap<QString, QPair<qint64, qint64>> Files;
    const auto Current = Settings.FileName().toUtf8() + '\0' + QJsonDocument(QJsonObject{
        {"videoExtensions", Settings.Read(hc::settings::Section::General).toObject().value("videoPlayer").toObject().value("extensions")},
        {"editors", Settings.Read(hc::settings::Section::Editors)}, {"plugins", Settings.Read(hc::settings::Section::Plugins)}}).toJson(QJsonDocument::Compact);
    const auto Stamp = [](const QString& Path) { const QFileInfo File(Path); return qMakePair(File.size(), File.lastModified().toMSecsSinceEpoch()); };
    bool Changed = !Catalog || Key != Current;
    for (auto It = Files.cbegin(); !Changed && It != Files.cend(); ++It) Changed = Stamp(It.key()) != It.value();
    if (!Changed) return Catalog;
    const auto Directory = QCoreApplication::applicationDirPath();
    std::vector<DocumentHandlerTarget> Plugins;
    for (const auto& Choice : hc::viewer::ViewerChoices(Settings))
        Plugins.push_back(BuildPluginViewerTarget(Choice.name_, Choice.options_, Choice.extensions_));
    Catalog = std::make_shared<const DocumentHandlerCatalog>(BuildDocumentHandlerCatalog(Settings, Directory, std::move(Plugins)));
    Key = Current; Files.clear();
    for (const auto& [Id, Target] : Catalog->targets_)
        for (const auto& Path : {Target.plugin_.binaryPath_, Target.plugin_.manifestPath_, Target.plugin_.executable_, Target.executable_})
            if (!Path.isEmpty()) Files.insert(Path, Stamp(Path));
    return Catalog;
}
}
