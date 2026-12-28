#include "stdafx.h"
#include "commonLibs/document/documentFormatSupport.hpp"
#include "commonLibs/win/restrictedEnvironment.hpp"
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "UniqueLibs/document/workspace/workspaceDiscovery.hpp"
#include "UniqueLibs/document/workspace/workspacePaths.hpp"
#include "UniqueLibs/document/remotePath.hpp"
#include "UniqueLibs/document/saveLocation.hpp"
#include "UniqueLibs/document/documentRecoveryMaintenance.hpp"
#include "UniqueLibs/document/recoveryPromptDialog.hpp"
#include "UniqueLibs/document/imageUpscaleRuntime.hpp"
#include "UniqueLibs/document/imageQuality.hpp"
#include "UniqueLibs/temporaryCleanup.hpp"
#include <QtConcurrentRun>
#ifdef HC_INSPECTOR_ENABLED
#include "HyperInspector/probe.hpp"
#endif
#include "UniqueLibs/fonts/startupFontWarmup.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include "runtimeVerification.hpp"
#include "UniqueLibs/bundledFonts.hpp"
#include "UniqueLibs/inputIndicatorSettings.hpp"
#include "editorInstance.hpp"
#include <fmstyle/ThemeManager.h>
#include "UniqueLibs/productTheme.hpp"
#include "UniqueLibs/qtTranslation.hpp"
#include <QJsonArray>
#include "../commonLibs/Qt/sha256.hpp"
#include <QDir>
#include <QSet>
#include <QJsonDocument>
#include "commonLibs/document/epub/epubAppearance.hpp"
#include "UniqueLibs/document/hwpStartupTrace.hpp"
#include "UniqueLibs/document/documentStallTrace.hpp"
#include "UniqueLibs/startupTrace.hpp"
#include "hwpProductPolicy.hpp"
#include "UniqueLibs/document/hwpOpenWindow.hpp"
#include <QApplication>
#include <QIcon>
#include <QCommandLineParser>
#include <QTimer>
#include <QCloseEvent>
#include <QStandardPaths>
#include <QFileInfo>
#include <QFile>
#include <QTemporaryDir>
#include <QMessageBox>
#include <QDateTime>
#include <memory>
#include <optional>
#include <vector>
#include "UniqueLibs/document/documentThemeAdapter.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "HyperCommanderUpdater/updateTransaction.hpp"
#include <Windows.h>

void InitializePortedViewResources();

namespace
{
    class Workspace final : public hc::document::DocumentWorkspaceWidget
    {
    public:
        using hc::document::DocumentWorkspaceWidget::DocumentWorkspaceWidget;
        std::function<void()> closed_;
        bool startupPainted_ = false;
    protected:
        void paintEvent(QPaintEvent* Event) override {
            DocumentWorkspaceWidget::paintEvent(Event);
            if (!startupPainted_) { startupPainted_ = true; hc::document::startup::Data().Aggregate("editor.firstPaint", hc::document::startup::Data().Now()); }
        }
        void closeEvent(QCloseEvent* Event) override { if (RequestClose()) {Event->accept();if(closed_)closed_();} else Event->ignore(); }
    };
}
int main(int Argc, char** Argv)
{
    hc::win::DropViewerEnvironment();
    hc::fonts::StartupFontWarmup FontWarmup(Argc, Argv);
    if (!hc::update::StartupAllowed(hc::update::ExecutableRoot())) {
        MessageBoxW(nullptr, QObject::tr("업데이트가 진행 중이거나 복구가 필요합니다. HyperCommanderUpdater.exe --recover <설치 폴더>로 복구하십시오.").toStdWString().c_str(), L"HyperEditor", MB_OK | MB_ICONWARNING); return ERROR_BUSY;
    }
    hc::document::startup::Initialize("editor");
    hc::document::startup::Data().Begin("editor.entryToTitle");
    const auto QtStart = hc::document::startup::Data().Begin("editor.qtApplication");
    // The preview and flyout need HWNDs. Keep adjacent dock chrome in Qt's backing store
    // so it paints at the updated splitter and sidebar positions when a flyout opens.
    QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
    QApplication App(Argc, Argv); App.setOrganizationName("HyperCommander"); App.setApplicationName("HyperEditor"); hc::ui::InstallQtTranslation(App);
    FontWarmup.WatchFirstWindow();
    hc::document::startup::Scope ResourcesTrace("editor.resources"); InitializePortedViewResources(); ResourcesTrace.End(); App.setWindowIcon(QIcon(":/icons/app/hypereditor.svg"));
    hc::document::startup::Data().End(QtStart);
    // HC_UI_STALL_TRACE=<file>: GUI thread stalls and delayed key input, for diagnosis only.
    hc::document::DocumentStallTrace::Install();
    QCommandLineParser Parser; Parser.addHelpOption();
    Parser.addOption(QCommandLineOption("new-hwpx", "Create a new HWPX document in edit mode"));
    Parser.addOption(QCommandLineOption("office-view", "Open one Office document read-only"));
    Parser.addOption(QCommandLineOption("office-edit", "Edit one Office document"));
    Parser.addOption(QCommandLineOption("office-edit-copy", "Edit a copy of an Office document"));
    Parser.addOption(QCommandLineOption("rhwp-edit", "Edit one HWP/HWPX document"));
    Parser.addOption(QCommandLineOption("rhwp-edit-copy", "Edit a provider copy with Save As only"));
    Parser.addOption(QCommandLineOption("video-view", "Return a playing video from PIP", "position-ms"));
    Parser.addOption(QCommandLineOption("rhwp-view", "Open one HWP/HWPX in the isolated read-only viewer"));
    Parser.addOption(QCommandLineOption("epub-edit", "Open one DRM-free EPUB in edit mode"));
    Parser.addOption(QCommandLineOption("new-epub", "Create a new EPUB (dialog) and open it in edit mode"));
    Parser.addOption(QCommandLineOption("find-in-files", "Restore a find/replace session without applying changes", "base64"));
    Parser.addOption(QCommandLineOption("document-copy", "Open a provider copy with Save As only"));
    Parser.addOption(QCommandLineOption("document-name", "Original name of a provider copy", "name"));
    Parser.addOption(QCommandLineOption("epub-locator", "Initial EPUB reading position", "cfi"));
    Parser.addOption(QCommandLineOption("epub-chapter", "Initial EPUB spine index", "index"));
    Parser.addOption(QCommandLineOption("document-appearance", "Initial Watercolor appearance supplied by Commander", "base64"));
    Parser.addOption(QCommandLineOption("verify-epub-runtime", "Verify the installed EPUB reader without changing the book", "file"));
    Parser.addOption(QCommandLineOption("verify-runtime", "Verify installed codecs, fonts and document saves using temporary files"));
    Parser.addOption(QCommandLineOption("config-dir", "Settings directory", "path"));
    Parser.addOption(QCommandLineOption("portable", "Use the executable directory (default)"));
    Parser.addOption(QCommandLineOption("theme", "system/light/dark", "mode"));
    Parser.addPositionalArgument("files", "PDF, text and image files", "[files...]"); Parser.process(App);
    const auto Config = hc::settings::DocumentPaths();
    if (!Config.error_.isEmpty()) { hc::ui::MessageDialog::critical(nullptr, QObject::tr("설정 경로 오류"), Config.error_); return 11; }
    hc::document::startup::Scope ThemeTrace("editor.theme");
    hc::document::DocumentThemeAdapter::Install(App);
    // Product tokens, accent and fonts first, so every entry point (HWP, EPUB, editor) opens in the product look.
    hc::document::DocumentThemeAdapter::LoadProductTheme(Config.directory_);
    ThemeTrace.End();
    hc::ui::InputIndicatorSettings Indicator(Config.directory_, hc::ui::InputIndicatorSettings::Document);
    QJsonObject ParentAppearance;
    if(Parser.isSet("document-appearance")) {
        const auto Encoded=Parser.value("document-appearance").toLatin1(); if(Encoded.size()>16384)return 9;
        const auto Decoded=QJsonDocument::fromJson(QByteArray::fromBase64(Encoded,QByteArray::AbortOnBase64DecodingErrors));
        if(!Decoded.isObject() || !hc::document::epubui::ApplyAppearance(Decoded.object()))return 9;
        ParentAppearance=Decoded.object();
    }
    if (Parser.isSet("verify-epub-runtime")) return VerifyEpubRuntime(QFileInfo(Parser.value("verify-epub-runtime")).absoluteFilePath());
    if (Parser.isSet("verify-runtime")) { hc::fonts::RegisterBundledFonts(); return VerifyDocumentRuntime(); }
    if (Parser.isSet("video-view")) {
        bool Valid = false;
        const auto Position = Parser.value("video-view").toLongLong(&Valid);
        const auto Files = Parser.positionalArguments();
        // --video-view 위치 PIP키 -- 파일경로
        if (!Valid || Position < 0 || Files.size() != 2 || Files.first().isEmpty()
            || !QFileInfo(Files.last()).isAbsolute()) return 10;
        Workspace Window(hc::defaults::edit::RecoveryDirectory(Config.directory_), true);
        QObject::connect(&Window, &Workspace::StateChanged, &Window, [&Window] {
            if (Window.Snapshot()["closeRequested"].toBool()) Window.close();
        });
        Window.show();
        Window.Handle({{"action", "open"}, {"path", Files.last()},
            {"readPrefix", QJsonObject{{"video", QJsonObject{{"takePip", Position}, {"pipKey", Files.first()}}}}}});
        return App.exec();
    }
    const bool OfficeView = Parser.isSet("office-view");
    const bool ViewWebDocument = OfficeView || Parser.isSet("rhwp-view");
    if (OfficeView && Parser.isSet("rhwp-view")) return 10;
    const bool NewHwpx = Parser.isSet("new-hwpx");
    // Keep the template input alive until the dedicated editor has drained and closed. Only --new-hwpx needs
    // it; created unconditionally, every start left an empty %TEMP%\HyperEditor-XXXXXX after a crash.
    std::optional<QTemporaryDir> NewHwpxDirectory;
    if (NewHwpx) NewHwpxDirectory.emplace(hc::scratch::Session::Current().Template("new-hwpx"));
    if (NewHwpx && (Parser.isSet("rhwp-edit") || Parser.isSet("rhwp-edit-copy") || ViewWebDocument
        || Parser.isSet("epub-edit") || Parser.isSet("new-epub") || Parser.isSet("find-in-files")
        || Parser.isSet("document-copy") || Parser.isSet("epub-locator") || Parser.isSet("epub-chapter")
        || !Parser.positionalArguments().isEmpty())) return 10;
    const bool OfficeCopy = Parser.isSet("office-edit-copy");
    const bool DirectOffice = Parser.positionalArguments().size() == 1
        && !hc::document::RemotePath(Parser.positionalArguments().first())
        && hc::document::IsOfficeDocumentFormat(QFileInfo(Parser.positionalArguments().first()).suffix().toLower())
        && !Parser.isSet("find-in-files") && !ViewWebDocument && !Parser.isSet("rhwp-edit") && !Parser.isSet("rhwp-edit-copy");
    const bool OfficeEdit = DirectOffice || OfficeCopy || Parser.isSet("office-edit");
    if (OfficeEdit && (NewHwpx || ViewWebDocument || Parser.isSet("rhwp-edit")
        || Parser.isSet("rhwp-edit-copy") || (OfficeCopy && Parser.isSet("office-edit")))) return 10;
    const bool RhwpEdit = OfficeEdit || NewHwpx || Parser.isSet("rhwp-edit") || Parser.isSet("rhwp-edit-copy");
    const bool EpubEdit=Parser.isSet("epub-edit");
    // HyperViewer's Ctrl+N › EPUB: HyperEditor shows the dialog and creates the file; no path is passed in.
    const bool NewEpub=Parser.isSet("new-epub");
    if(NewEpub && (EpubEdit || RhwpEdit || ViewWebDocument || Parser.isSet("find-in-files") || Parser.isSet("document-copy")
        || Parser.isSet("epub-locator") || Parser.isSet("epub-chapter") || !Parser.positionalArguments().isEmpty()))return 10;
    QJsonObject SearchContext;
    if(Parser.isSet("find-in-files")) {
        const auto Encoded=Parser.value("find-in-files").toLatin1();
        if(Encoded.size()>16384 || Parser.positionalArguments().size()!=1)return 9;
        const auto Json=QJsonDocument::fromJson(QByteArray::fromBase64(Encoded,QByteArray::AbortOnBase64DecodingErrors));
        if(!Json.isObject())return 9; SearchContext=Json.object();
    }
    const auto EpubLocator=Parser.value("epub-locator");bool ChapterValid=true;
    const int EpubChapter=Parser.isSet("epub-chapter")?Parser.value("epub-chapter").toInt(&ChapterValid):-1;
    if((!EpubEdit && (Parser.isSet("epub-locator") || Parser.isSet("epub-chapter"))) || (EpubEdit &&
        (RhwpEdit || ViewWebDocument || Parser.positionalArguments().size()!=1
        || QFileInfo(Parser.positionalArguments().value(0)).suffix().compare("epub",Qt::CaseInsensitive)!=0
        || !ChapterValid || EpubChapter < -1 || EpubChapter>=4096 || EpubLocator.size()>4096
        || (!EpubLocator.isEmpty() && (!EpubLocator.startsWith("epubcfi(") || !EpubLocator.endsWith(')') || EpubLocator.contains(QChar::Null))))))return 10;
    if (ViewWebDocument || RhwpEdit) {
        if ((ViewWebDocument && RhwpEdit) || (Parser.isSet("rhwp-edit") && Parser.isSet("rhwp-edit-copy"))) return 10;
        if (!NewHwpx && Parser.positionalArguments().size() != 1) return 10;
        const auto Path = NewHwpx ? NewHwpxDirectory->filePath(QObject::tr("새 문서.hwpx"))
            : QFileInfo(Parser.positionalArguments().first()).absoluteFilePath();
        if (NewHwpx && (!NewHwpxDirectory->isValid() || !QFile::copy(":/templates/blank.hwpx", Path))) {
            hc::ui::MessageDialog::warning(nullptr, QObject::tr("새 문서"), QObject::tr("새 아래한글 문서를 만들지 못했습니다."));
            return 11;
        }
        const auto Format = QFileInfo(Path).suffix().toLower();
        if ((OfficeEdit || OfficeView) ? !hc::document::IsOfficeDocumentFormat(Format) : (Format != "hwp" && Format != "hwpx")) return 10;
        if (Parser.isSet("theme") && !hc::document::DocumentThemeAdapter::SetMode(Parser.value("theme"))) return 9;
        auto Runtime = hc::document::MakeProductHwpRuntime(QCoreApplication::applicationDirPath(),
            QByteArray(HC_RHWP_APPROVED_INVENTORY_SHA256));
        if(!RhwpEdit){
            Workspace Window(hc::defaults::edit::RecoveryDirectory(Config.directory_),true);
            Window.ConfigureHwp(std::move(Runtime));
            QObject::connect(&Window,&hc::document::DocumentWorkspaceWidget::StateChanged,&Window,[&Window]{
                if(Window.Snapshot()["closeRequested"].toBool())Window.close();
            });
            Window.show();
            Window.Handle({{"action","open"},{"path",Path}});return App.exec();
        }
        hc::document::HwpOpenWindow Window(Path,
            hc::defaults::edit::HwpCacheDirectory(), std::move(Runtime), {}, RhwpEdit, !NewHwpx && !OfficeCopy && !Parser.isSet("rhwp-edit-copy"));
        if ((OfficeCopy || Parser.isSet("rhwp-edit-copy")) && !Parser.value("document-name").isEmpty()) Window.SetSaveStart(hc::document::CopySavePath(Parser.value("document-name")));
        QObject::connect(&Window, &hc::document::HwpOpenWindow::SavedAs, &App, &hc::document::RememberSaveFolder);
        QObject::connect(&Window, &hc::document::HwpOpenWindow::Closed, &App, &QCoreApplication::quit);
        QObject::connect(&App,&QCoreApplication::aboutToQuit,&App,[] {
            // The Ready observation has completed; all owners drain before normal quit.
            const auto Trace = hc::document::startup::Data().Snapshot();
            hc::document::startup::Write(Trace,"editor",QCoreApplication::applicationPid());
        });
        Window.show(); QTimer::singleShot(0, &Window, &hc::document::HwpOpenWindow::Open);
        const int Result = App.exec();
        hc::startup::Flush();
        return Result;
    }
    QObject::connect(&App, &QCoreApplication::aboutToQuit, &App, [] { hc::document::startup::Write(hc::document::startup::Data().Snapshot(), "editor", QCoreApplication::applicationPid()); });
    hc::document::startup::Scope InstanceTrace("editor.instance");
    EditorInstance Instance;
    if(!EpubEdit && !NewEpub && !Parser.isSet("find-in-files") && !Parser.isSet("document-copy")){
        const auto Canonical=[](const QString& Path){const QFileInfo Info(Path);const auto Name=Info.canonicalFilePath();return (Name.isEmpty()?Info.absoluteFilePath():Name).toCaseFolded();};
        const auto Scope=QJsonDocument(QJsonArray{Canonical(QCoreApplication::applicationFilePath()),Canonical(Config.directory_),Parser.value("theme"),Parser.value("document-appearance")}).toJson(QJsonDocument::Compact);
        const auto Started=Instance.Start(Scope,Parser.positionalArguments());
        if(Started==EditorInstance::Forwarded)return 0;
        if(Started==EditorInstance::Failed){hc::ui::MessageDialog::warning(nullptr,QObject::tr("문서 열기"),QObject::tr("기존 HyperEditor에 열기 요청을 전달하지 못했습니다. 잠시 후 다시 시도하십시오."));return 12;}
    }
    InstanceTrace.End();
    hc::document::startup::Scope SettingsTrace("editor.settings");
    // Independent installations/configurations must not consume one another's editor sessions.
    const auto Profile = QJsonDocument(QJsonArray{QDir::cleanPath(QCoreApplication::applicationFilePath()).toCaseFolded(),
        QDir::cleanPath(Config.directory_).toCaseFolded()}).toJson(QJsonDocument::Compact);
    const auto ProfileId = QString::fromLatin1(hc::crypto::Sha256::Hash(Profile).toHex());
    App.setProperty("documentRecoveryProfile", ProfileId);
    const auto RecoveryRoot = hc::defaults::edit::RecoveryDirectory(Config.directory_);
    hc::settings::JsonStore Settings(hc::settings::UnifiedConfig::FileName(Config.directory_),
        {{"schemaVersion", 2}}, nullptr, hc::settings::JsonStore::Scope::Product);
    bool HotExitMigrationFailed = false;
    if (Settings.Object()["documentViews"].toObject()["textView"].toObject()["hotExitPolicyVersion"].toInt() != 1) {
        auto Root = Settings.Object();
        hc::settings::UnifiedConfig::Set(Root, {"documentViews", "textView", "hotExitPolicyVersion"}, 1);
        hc::settings::UnifiedConfig::Set(Root, {"documentViews", "textView", "hotExitEnabled"}, Root["documentViews"].toObject()["textView"].toObject()["hotExitEnabled"].toBool(true));
        hc::settings::UnifiedConfig::Set(Root, {"documentViews", "textView", "restoreCleanDocuments"}, Root["documentViews"].toObject()["textView"].toObject()["restoreCleanDocuments"].toBool(true));
        HotExitMigrationFailed = !Settings.Replace(Root);
    }
    const auto Appearance = Settings.Object()["appearance"].toObject();
    // Light/dark follows the product unless the editor's own setting overrides it.
    hc::document::DocumentThemeAdapter::SetMode(Appearance["documentWorkspace"].toObject()["themeMode"].toString(hc::defaults::edit::WorkspaceValue("themeMode").toString()));
    if (Parser.isSet("theme") && !hc::document::DocumentThemeAdapter::SetMode(Parser.value("theme"))) return 9;
    SettingsTrace.End();
    std::vector<std::unique_ptr<Workspace>> Windows;
    const auto MakeWindow=[&]()->std::unique_ptr<Workspace>{
        hc::document::startup::Scope WindowTrace("editor.windowSetup");
        hc::document::startup::Scope ConstructorTrace("editor.workspaceConstructor");
        auto Window = std::make_unique<Workspace>(RecoveryRoot, false);
        ConstructorTrace.End();
        Window->ConfigureHwp(hc::document::MakeProductHwpRuntime(QCoreApplication::applicationDirPath(),QByteArray(HC_RHWP_APPROVED_INVENTORY_SHA256)));
        if (Appearance.contains("documentWorkspace") && !Window->ApplyChromeSettings(Appearance["documentWorkspace"].toObject()))
            Window->ShowShellError(QObject::tr("문서 표시 설정을 적용하지 못하여 기본 표시를 사용합니다."));
        if(!ParentAppearance.isEmpty()) hc::document::epubui::ApplyAppearance(ParentAppearance);
        auto* Current = Window.get();
        if (HotExitMigrationFailed) Current->ShowShellError(QObject::tr("HotExit 설정을 저장하지 못했습니다. 기존 종료 동작을 유지합니다."));
        QObject::connect(Current, &hc::document::DocumentWorkspaceWidget::ChromeSettingsChanged, &App,
            [Current, &Settings](const QJsonObject& Chrome) {
                auto Next = Settings.Object()["appearance"].toObject(); Next["documentWorkspace"] = Chrome;
                auto Root = Settings.Object(); Root["appearance"] = Next;
                if (!Settings.Replace(Root)) Current->ShowShellError(QObject::tr("표시 설정을 저장하지 못했습니다."));
                else Current->ShowShellError({});
            });
        if (hc::document::startup::Enabled()) {
            const auto Ready = std::make_shared<bool>(false);
            QObject::connect(Current, &hc::document::DocumentWorkspaceWidget::StateChanged, Current, [Current, Ready] {
                if (*Ready || !Current->IsIdle()) return;
                for (const auto& Item : Current->Snapshot()["documents"].toArray()) {
                    const auto Record = Item.toObject();
                    if (!Record["loading"].toBool() && Record["error"].toString().isEmpty()
                        && Record["view"].toObject()["viewId"] == "text") {
                        *Ready = true;
                        hc::document::startup::Data().Aggregate("editor.textReady", hc::document::startup::Data().Now());
                        break;
                    }
                }
            });
        }
        const auto EditPending=std::make_shared<bool>(EpubEdit);
        if(Parser.isSet("find-in-files")) {
            auto* SearchWait=new QTimer(Current); SearchWait->setInterval(50);
            QObject::connect(SearchWait,&QTimer::timeout,Current,[Current,SearchWait,SearchContext] {
                const auto Documents=Current->Snapshot()["documents"].toArray(); if(Documents.isEmpty())return;
                const auto Record=Documents.first().toObject(); if(Record["loading"].toBool() || !Current->IsIdle())return;
                SearchWait->stop();SearchWait->deleteLater();
                if(Record["error"].toString().isEmpty())Current->OpenSearchContext(SearchContext);
            }); SearchWait->start();
        }
        QObject::connect(Current, &hc::document::DocumentWorkspaceWidget::StateChanged, Current, [Current,EditPending,EpubLocator,EpubChapter] {
            const auto Documents = Current->Snapshot()["documents"].toArray();
            for(const auto& Item : Documents) {
                const auto Record = Item.toObject();
                if(Record["view"].toObject()["viewId"] != "epub") continue;
                if(*EditPending && !Record["loading"].toBool() && Record["error"].toString().isEmpty()) {
                    *EditPending=false;const auto Id=Record["documentId"].toString();
                    QTimer::singleShot(0,Current,[Current,Id,EpubLocator,EpubChapter]{
                        const auto Result=Current->Handle({{"action","epub.edit.begin"},{"documentId",Id},{"locator",EpubLocator},{"chapter",EpubChapter}});
                        if(Result.contains("error"))Current->ShowShellError(QObject::tr("EPUB 편집 모드를 열지 못했습니다: %1").arg(Result["error"].toString()));
                    });
                }
                return;
            }
        });
        Current->closed_=[&App,&Windows,Current]{QTimer::singleShot(0,&App,[&Windows,Current]{
            std::erase_if(Windows,[Current](const auto& Window){return Window.get()==Current;});
        });};
        WindowTrace.End();
        hc::document::startup::Scope ShowTrace("editor.show");
        // show() activates a newly created top-level window; avoid redundant native activation.
        Current->show();
        ShowTrace.End();
        return Window;
    };
    // 워크스페이스(탐색기 · 워크스페이스 설계 6.1 · 6.2). 폴더 인자는 그 폴더에 묶인 창이고, 그 뒤의 파일은 그 창의
    // 탭이다(MRE 와 같음). 열린 워크스페이스 안의 파일은 그 창에 탭으로 연다(설정 workspace/routeFiles = newWindow 면 새 창).
    // 편집 넘기기로 연 창은 상위 워크스페이스에 묶기만 하고 지난 세션 문서는 되살리지 않는다.
    const auto WorkspaceValue=[&](const QString& Key){
        const auto Value=hc::settings::UnifiedConfig::Value(Settings.Object()["documentViews"].toObject(),QStringList{"workspace",Key});
        return Value.isUndefined()?hc::defaults::edit::ViewValue("workspace/"+Key):hc::settings::UnifiedConfig::Decode(Value);
    };
    const auto AncestorMode=(EpubEdit || Parser.isSet("find-in-files") || Parser.isSet("document-copy"))?QStringLiteral("bind"):QStringLiteral("plain");
    const auto CopyName=Parser.isSet("document-copy")?Parser.value("document-name"):QString{};
    const auto Raise=[](hc::document::DocumentWorkspaceWidget* Target){
        auto* Window=Target->window(); if(Window->isMinimized())Window->showNormal();
        Window->raise(); Window->activateWindow();
    };
    const auto OpenFiles=[&](QStringList Files, QString SessionId = {}, std::optional<QStringList> Documents = std::nullopt){
    if (Files.isEmpty()) Files.append(QString{});
    Windows.reserve(Windows.size()+Files.size());
    hc::document::DocumentWorkspaceWidget* FolderWindow=nullptr;
    const bool Route=WorkspaceValue("routeFiles").toString()!="newWindow";
    for (const auto& File : Files) {
        const QFileInfo Info(File);
        const auto RemoteFolder = hc::document::RemoteFolder(File);
        const bool Remote = hc::document::RemotePath(File);
        const auto Path = !RemoteFolder.isEmpty() ? RemoteFolder : Remote ? File : Info.absoluteFilePath();
        if (!File.isEmpty() && SessionId.isEmpty() && (!RemoteFolder.isEmpty() || (!Remote && Info.isDir()))) {
            auto& Registry=hc::document::workspace::Registry::Instance();
            if(auto* Owner=qobject_cast<hc::document::DocumentWorkspaceWidget*>(Registry.WindowFor(RemoteFolder.isEmpty() ? hc::document::workspace::NormalizeRoot(Path) : Path))){
                Raise(Owner); FolderWindow=Owner; continue;
            }
            auto Window=MakeWindow(); auto* Current=Window.get(); Windows.push_back(std::move(Window));
            hc::document::startup::Scope OpenTrace("editor.openRequest");
            Current->OpenWorkspace(Path, hc::document::DocumentWorkspaceWidget::WorkspaceOrigin::Startup);
            FolderWindow=Current; continue;
        }
        if (!File.isEmpty() && SessionId.isEmpty()) {
            auto* Target=FolderWindow;
            if(!Target && Route) Target=qobject_cast<hc::document::DocumentWorkspaceWidget*>(hc::document::workspace::Registry::Instance().WindowContaining(Path));
            if(Target){
                if (Target->Handle({{"action", "open"}, {"path", Path},{"copyOnly",Parser.isSet("document-copy")},{"displayName",CopyName}}).contains("error"))
                    Target->ShowShellError(QObject::tr("문서 한도 때문에 파일을 열지 못했습니다: %1").arg(File));
                Raise(Target); continue;
            }
        }
        auto Window=MakeWindow(); auto* Current=Window.get();
        hc::document::startup::Scope OpenTrace("editor.openRequest");
        if (!SessionId.isEmpty() && !Current->RestoreHotExit(SessionId, Documents)) continue;
        if (!File.isEmpty() && Current->Handle({{"action", "open"}, {"path", Path},{"copyOnly",Parser.isSet("document-copy")},{"displayName",CopyName},{"ancestors",AncestorMode}}).contains("error"))
            Current->ShowShellError(QObject::tr("문서 한도 때문에 파일을 열지 못했습니다: %1").arg(File));
        Windows.push_back(std::move(Window));
    }
    };
    // 워크스페이스가 있는 창에서 다른 폴더를 열면 새 창에 연다(지금 창의 탭을 닫지 않는다).
    hc::document::DocumentWorkspaceWidget::SetWindowRequestHandler([&](const QString& Root, const QStringList& Files) {
        const auto Before=Windows.size(); OpenFiles(QStringList{hc::document::RemoteFolderArgument(Root)}+Files); return Windows.size()>Before || hc::document::workspace::Registry::Instance().WindowFor(Root);
    });
    Instance.SetOpenHandler([&](const QStringList& Files) { OpenFiles(Files); });
    // Show a shell first. Restoration itself reads snapshots off the GUI thread.
    QTimer::singleShot(0, &App, [&] {
        QSet<QString> RestoredPaths; bool Restored = false;
        QStringList ArchiveCopies; QString Notice;
        const auto Text = Settings.Object()["documentViews"].toObject()["textView"].toObject();
        if (!EpubEdit && !NewEpub && !Parser.isSet("document-copy") && !Parser.isSet("find-in-files")) {
            namespace recovery = hc::document::recovery;
            const bool HotExit = Text["hotExitEnabled"].toBool(true);
            const auto Policy = recovery::PolicyFrom(Settings.Object());
            // Copies from the pre-2026.11 locations first, then the retention clean-up, then the sessions.
            // Only the executable's own configuration folder imports them; --config-dir folders never do.
            if (QDir::cleanPath(Config.directory_).compare(QDir::cleanPath(hc::defaults::edit::ConfigDirectory(QCoreApplication::applicationDirPath())), Qt::CaseInsensitive) == 0)
                recovery::MigrateLegacy(Config.directory_, ProfileId, hc::defaults::edit::LegacyRecoveryDirectories(), QDir::tempPath());
            hc::document::DocumentRecoveryStore Store(RecoveryRoot);
            const auto Ours = [&](const QJsonObject& Session) { return Session["profileId"].toString() == ProfileId; };
            // A HotExit session waits for HotExit; with HotExit turned off its copies stay in the recovery list.
            if (!HotExit) for (const auto& Id : Store.Sessions()) {
                const auto Session = Store.ReadSession(Id);
                if (Session.HasValue() && Ours(Session.Value()) && Session.Value()["cleanShutdown"].toBool()) recovery::ReleaseSession(RecoveryRoot, Id);
            }
            recovery::Purge(RecoveryRoot, Policy, QDateTime::currentDateTime(), recovery::PurgeScope::Startup);
            const auto Restore = [&](const QString& Id, std::optional<QStringList> Documents) {
                const auto Session = Store.ReadSession(Id); if (!Session.HasValue()) return false;
                const auto Before = Windows.size(); OpenFiles({}, Id, std::move(Documents));
                if (Windows.size() <= Before) return false;
                Restored = true;
                for (const auto& Item : Session.Value()["documents"].toArray()) {
                    const auto Path = Item.toObject()["path"].toString();
                    if (!Path.isEmpty()) RestoredPaths.insert(hc::document::workspace::PathKey(Path));
                }
                return true;
            };
            if (HotExit) for (const auto& Id : Store.Sessions()) {
                const auto Session = Store.ReadSession(Id);
                if (Session.HasValue() && Ours(Session.Value()) && Session.Value()["cleanShutdown"].toBool() && !Session.Value()["documents"].toArray().isEmpty()) Restore(Id, std::nullopt);
            }
            // Windows that ended abnormally. One with only unchanged documents reopens like HotExit (or just ends);
            // the others are asked once, all together, also with HotExit off.
            std::vector<recovery::PromptGroup> Asked;
            for (auto& Group : recovery::CrashGroups(RecoveryRoot, ProfileId)) {
                if (!Group.entries_.empty()) { Asked.push_back(std::move(Group)); continue; }
                if (!HotExit || !Restore(Group.sessionId_, std::nullopt)) recovery::ReleaseSession(RecoveryRoot, Group.sessionId_);
            }
            if (!Asked.empty()) {
                using Prompt = hc::document::RecoveryPromptDialog;
                auto Choice = Prompt::Keep; QStringList Selected;
                if (Policy.startupAction_ == "restore") { Choice = Prompt::Restore; for (const auto& Group : Asked) for (const auto& Entry : Group.entries_) Selected.append(Entry.key_); }
                else if (Policy.startupAction_ == "ask") {
                    Prompt Dialog(Asked, Policy.retentionDays_, Windows.empty() ? nullptr : Windows.front().get());
                    Dialog.exec(); Choice = Dialog.Chosen(); Selected = Dialog.Selected();
                }
                int Kept = 0;
                for (const auto& Group : Asked) {
                    QStringList Mine; for (const auto& Entry : Group.entries_) if (Selected.contains(Entry.key_)) Mine.append(Entry.key_);
                    Kept += int(Group.entries_.size()) - (Choice == Prompt::Keep ? 0 : int(Mine.size()));
                    if (Group.sessionId_.isEmpty()) {
                        // Archive copies are asked once; afterwards they wait in the recovery list.
                        QStringList All; for (const auto& Entry : Group.entries_) All.append(Entry.key_);
                        if (Choice == Prompt::Delete) for (const auto& Key : Mine) recovery::RemoveArchiveDraft(Key);
                        if (Choice == Prompt::Restore) ArchiveCopies = Mine;
                        recovery::KeepArchiveDrafts(All);
                        continue;
                    }
                    if (Choice == Prompt::Restore && (!Mine.isEmpty() || Group.clean_) && Restore(Group.sessionId_, Mine)) continue;
                    recovery::ReleaseSession(RecoveryRoot, Group.sessionId_, Choice == Prompt::Delete ? Mine : QStringList{});
                }
                if (Kept && Policy.startupAction_ == "keep")
                    Notice = QObject::tr("강제 종료로 남은 문서 %1개를 복구 목록에 보관했습니다. 파일 › 복구 › 복구 목록에서 열 수 있습니다.").arg(Kept);
            }
        }
        QStringList Files; for (const auto& File : Parser.positionalArguments())
            if (!RestoredPaths.contains(hc::document::workspace::PathKey(File))) Files.append(File);
        // 인자도 HotExit 복원도 없으면 마지막 워크스페이스를 다시 연다(workspace/reopenLast).
        if (Files.isEmpty() && !Restored && !EpubEdit && !NewEpub && WorkspaceValue("reopenLast").toBool())
            if (const auto Last=WorkspaceValue("lastRoot").toString(); !Last.isEmpty() && QFileInfo(Last).isDir()) Files.append(Last);
        if (!Files.isEmpty() || !Restored) OpenFiles(Files);
        if (!Windows.empty()) {
            for (const auto& Directory : ArchiveCopies)
                if (Windows.front()->OpenArchiveDraftCopy(Directory).contains("error")) Windows.front()->ShowShellError(QObject::tr("압축 파일 편집본을 열지 못했습니다. 복구 목록에 남아 있습니다."));
            if (!Notice.isEmpty()) Windows.front()->ShowShellError(Notice);
        }
        // Cancelling the dialog of a --new-epub window with nothing open closes that window.
        if (NewEpub && !Windows.empty()) Windows.back()->ShowNewEpubDialog(true);
    });
    hc::document::startup::Data().EndNamed("editor.entryToTitle");
    QTimer::singleShot(0, &App, [] { hc::document::startup::Data().Aggregate("editor.eventLoopReached", hc::document::startup::Data().Now()); });
    // Temporary files a crash left behind: ended processes' scratch folders, older releases' %TEMP% folders and
    // HWP lease copies. After start-up, off the GUI thread; only the product executable does this.
    QTimer::singleShot(3000, &App, [] {
        (void)QtConcurrent::run([] {
            hc::scratch::RunStartupCleanup({hc::defaults::edit::HwpCacheDirectory()}, QDir(hc::defaults::edit::RstRuntimeDirectory()).filePath("shadow"));
        });
        // 뷰어를 따로 실행해도 엔진과 켜 둔 AI 채우기 모델을 준비한다.
        hc::document::ImageUpscaleRuntime::EnsureAll(hc::document::ImageUpscaleSettings::Instance().AiFill());
    });
#ifdef HC_INSPECTOR_ENABLED
    hc::inspector::Install(&App);
#endif
    const int Result = App.exec();
    hc::startup::Flush();
    return Result;
}
