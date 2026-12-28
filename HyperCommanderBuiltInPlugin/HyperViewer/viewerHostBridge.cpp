#include "viewerHostBridge.hpp"
#include "UniqueLibs/document/documentWorkspaceWidget.hpp"
#include "UniqueLibs/document/documentThemeAdapter.hpp"
#include "UniqueLibs/document/hwpHostSession.hpp"
#include "UniqueLibs/document/archiveDraftDirectory.hpp"
#include "UniqueLibs/document/imageUpscaleRuntime.hpp"
#include "UniqueLibs/document/imageQuality.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "UniqueLibs/inputIndicatorSettings.hpp"
#include "hwpProductPolicy.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#ifdef HC_INSPECTOR_ENABLED
#include "HyperInspector/probe.hpp"
#endif
#include <QApplication>
#include <QCloseEvent>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTimer>
#include <QWindow>
#include <qt_windows.h>

namespace hc::document
{
    namespace
    {
        class ViewerWindow final : public DocumentWorkspaceWidget
        {
        public:
            ViewerWindow(const QString& Root, bool QuickPreview) : DocumentWorkspaceWidget(Root, true, nullptr, QuickPreview) {}
        protected:
            void closeEvent(QCloseEvent* Event) override
            {
                if (RequestViewerClose()) hide();
                Event->ignore();
            }
        };

        // 한 프로세스에 뷰어가 여럿이어도 입력 칸 표시는 하나만 둔다.
        std::shared_ptr<hc::ui::InputIndicatorSettings> sharedIndicator(const QString& Directory)
        {
            static std::weak_ptr<hc::ui::InputIndicatorSettings> Shared;
            auto Result = Shared.lock();
            if (!Result) Shared = Result = std::make_shared<hc::ui::InputIndicatorSettings>(Directory, hc::ui::InputIndicatorSettings::Document);
            return Result;
        }
    }

    struct ViewerHostBridge::State
    {
        std::shared_ptr<hc::ui::InputIndicatorSettings> indicator_;
        std::unique_ptr<ViewerWindow> window_;
#ifdef HC_INSPECTOR_ENABLED
        QPointer<QObject> inspector_;
#endif
        std::unique_ptr<QWindow> parentWindow_;
        std::unique_ptr<HwpHostSession> rhwp_;
        HANDLE abort_ = nullptr;
        QTimer* abortTimer_ = nullptr;
        HWND container_ = nullptr;
        bool closeHandled_ = false, closeForeground_ = false;
        bool failed_ = false;
        bool preview_ = false;
    };

    ViewerHostBridge::ViewerHostBridge(HWND Container, bool Preview) : state_(std::make_unique<State>())
    { state_->container_ = Container; state_->preview_ = Preview; }
    ViewerHostBridge::~ViewerHostBridge() { Stop(); }

    void ViewerHostBridge::Start()
    {
        if (!qobject_cast<QApplication*>(QCoreApplication::instance())) { state_->failed_ = true; return; }
        QApplication::setOrganizationName("HyperCommander");
        QApplication::setApplicationName("HyperViewer");
        const auto ConfigDirectory = qEnvironmentVariable("HC_DOCUMENT_CONFIG_DIR");
        if (!ConfigDirectory.isEmpty()) qApp->setProperty("documentViewsConfigDir", ConfigDirectory);
        // HyperEditor and the viewer share <config>/recovery. Only HyperEditor imports older copies: this DLL
        // also loads inside test and host processes whose configuration folder is not the product's.
        const auto Local = qEnvironmentVariable("HC_VIEWER_LOCAL_RECOVERY");
        const auto Root = qApp->property("hc.hostStateEvent").isValid() && QDir::isAbsolutePath(Local)
            ? Local : hc::defaults::edit::RecoveryDirectory(hc::document::DocumentConfigDirectory());
        state_->window_ = std::make_unique<ViewerWindow>(Root, state_->preview_);
#ifdef HC_INSPECTOR_ENABLED
        state_->inspector_ = hc::inspector::Install(state_->window_.get(), state_->window_.get());
#endif
        state_->window_->setProperty("hc.quickPreview", state_->preview_);
        state_->window_->setProperty("hc.videoChild", !state_->preview_ && qApp->property("hc.hostStateEvent").isValid());
        if (state_->preview_ && qApp->property("hc.compactPreview").toBool())
            state_->window_->setProperty("hc.compactPreview", true);
        state_->window_->ConfigureHwp(MakeProductHwpRuntime(QCoreApplication::applicationDirPath(),QByteArray(HC_RHWP_APPROVED_INVENTORY_SHA256)));
        state_->rhwp_ = std::make_unique<HwpHostSession>(
#ifdef HC_TEST_DOCUMENT_CACHE
            QDir::tempPath() + "/hc-test-viewer/rhwp",
#else
            QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/rhwp",
#endif
            MakeProductHwpRuntime(QCoreApplication::applicationDirPath(), QByteArray(HC_RHWP_APPROVED_INVENTORY_SHA256)));
        // Qt hands WA_ShowWithoutActivating to the native window only when it creates it: set it first, or every
        // show() of the preview (also the reopen of a cached host) activates the embedded shell.
        if (state_->preview_) state_->window_->setAttribute(Qt::WA_ShowWithoutActivating);
        state_->window_->winId();
        if (state_->preview_) {
            // This is a newly created session. Never adopt a full viewer's window.
            state_->parentWindow_.reset(QWindow::fromWinId(reinterpret_cast<WId>(state_->container_)));
            if (!state_->parentWindow_) { state_->failed_ = true; return; }
            // Qt 6.12 calls SetParent before converting WS_POPUP/overlapped to
            // WS_CHILD. Cross-process attachment can activate that intermediate
            // top-level window. Make it a child before the native parent changes.
            const auto Native = reinterpret_cast<HWND>(state_->window_->winId());
            const auto Style = GetWindowLongPtrW(Native, GWL_STYLE);
            SetWindowLongPtrW(Native, GWL_STYLE, (Style & ~(WS_POPUP | WS_OVERLAPPEDWINDOW)) | WS_CHILD);
            state_->window_->windowHandle()->setParent(state_->parentWindow_.get());
            Resize();
            state_->window_->show();
            // Consume the helper's STARTF_USESHOWWINDOW/SW_HIDE without activation.
            ShowWindow(reinterpret_cast<HWND>(state_->window_->winId()), SW_SHOWNOACTIVATE);
        }
        // The isolated helper owns this event for its whole lifetime; it wakes the session that shows the state.
        const auto Changed = reinterpret_cast<HANDLE>(quintptr(qApp->property("hc.hostStateEvent").toULongLong()));
        QObject::connect(state_->window_.get(), &DocumentWorkspaceWidget::StateChanged,
            state_->window_.get(), [this, Changed] {
                if (Changed) SetEvent(Changed);
                if (!state_->window_->ViewerCloseRequested()) {
                    // Ctrl+Q retains the closed preview host. Opening the next document
                    // clears its close request, but the embedded workspace is still hidden.
                    // Restore it without activating the full-viewer presentation path.
                    const bool ReopenPreview = state_->preview_ && state_->closeHandled_;
                    state_->closeHandled_ = state_->closeForeground_ = false;
                    if (ReopenPreview) { Resize(); state_->window_->show(); }
                    return;
                }
                if (state_->closeHandled_) return;
                state_->closeHandled_ = true;
                const auto Native = reinterpret_cast<HWND>(state_->window_->winId());
                state_->closeForeground_ = GetForegroundWindow() == Native;
                // Transfer activation while this process still owns the foreground.
                // After hide(), Windows may activate an unrelated application and
                // Commander can no longer distinguish that from a user switch.
                const auto Caller = GetAncestor(state_->container_, GA_ROOT);
                const auto Owner = GetWindow(Caller, GW_OWNER);
                DWORD CallerPid = 0, OwnerPid = 0;
                GetWindowThreadProcessId(Caller, &CallerPid);
                GetWindowThreadProcessId(Owner, &OwnerPid);
                const auto Return = Owner && CallerPid && OwnerPid == CallerPid ? Owner : Caller;
                if (!state_->preview_ && state_->closeForeground_ && Return && Return != Native && IsWindowVisible(Return)
                    && IsWindowEnabled(Return) && !IsIconic(Return) && GetForegroundWindow() == Native)
                    SetForegroundWindow(Return);
                state_->window_->hide();
            });
        const auto Config = ConfigDirectory.isEmpty() ? hc::settings::DocumentPaths()
            : hc::settings::ConfigPaths::Resolve({"HyperViewer", "--config-dir", ConfigDirectory},
                QCoreApplication::applicationDirPath(), {}, true);
        if (!Config.error_.isEmpty()) state_->window_->ShowShellError(Config.error_);
        else {
            hc::settings::JsonStore Settings(hc::settings::UnifiedConfig::FileName(Config.directory_),
                {{"schemaVersion", 2}}, nullptr, hc::settings::JsonStore::Scope::Product);
            const auto Appearance = Settings.Object()["appearance"].toObject();
            if (Appearance.contains("documentWorkspace"))
                state_->window_->ApplyChromeSettings(Appearance["documentWorkspace"].toObject());
            state_->indicator_ = sharedIndicator(Config.directory_);
        }
        JOBOBJECT_BASIC_UI_RESTRICTIONS Restrictions{};
        if (QueryInformationJobObject(nullptr, JobObjectBasicUIRestrictions, &Restrictions, sizeof(Restrictions), nullptr))
            state_->window_->SetClipboardBroker((Restrictions.UIRestrictionsClass
                & (JOB_OBJECT_UILIMIT_READCLIPBOARD | JOB_OBJECT_UILIMIT_WRITECLIPBOARD)) != 0);
        // 다른 파일 관리자에서 뷰어만 열어도 엔진과 켜 둔 AI 채우기 모델을 준비한다.
        QTimer::singleShot(3000, state_->window_.get(), [] { hc::document::ImageUpscaleRuntime::EnsureAll(hc::document::ImageUpscaleSettings::Instance().AiFill()); });
    }

    void ViewerHostBridge::Stop()
    {
#ifdef HC_INSPECTOR_ENABLED
        delete state_->inspector_.data();
#endif
        if (state_->abortTimer_) { delete state_->abortTimer_; state_->abortTimer_ = nullptr; }
        if (state_->abort_) { CloseHandle(state_->abort_); state_->abort_ = nullptr; }
        if (state_->rhwp_) { state_->rhwp_->Shutdown(); state_->rhwp_.reset(); }
        if (state_->window_) { state_->window_->Checkpoint(); state_->window_.reset(); }
        state_->parentWindow_.reset();
        state_->indicator_.reset();
    }

    bool ViewerHostBridge::Load(const wchar_t* Path)
    {
        if (!state_->window_ || !Path) return false;
        const auto LocalPath = QString::fromWCharArray(Path);
        const auto Prefix = qApp->property("hc.readPrefix").toJsonObject();
        qApp->setProperty("hc.readPrefix", QVariant{});
        const auto Result = state_->window_->Handle({{"action", "openHost"}, {"path", Prefix["remoteUri"].toString(LocalPath)}, {"readPrefix", Prefix}});
        return !Result.contains("error");
    }

    void ViewerHostBridge::Focus()
    {
        if (state_->window_ && state_->window_->isVisible()) state_->window_->Handle({{"action", "focus"}});
    }

    void ViewerHostBridge::Resize()
    {
        if (!state_->preview_ || !state_->window_) return;
        RECT Bounds{};
        if (!GetClientRect(state_->container_, &Bounds)) return;
        const auto Scale = state_->window_->devicePixelRatioF();
        state_->window_->setGeometry(0, 0, qRound((Bounds.right - Bounds.left) / Scale),
            qRound((Bounds.bottom - Bounds.top) / Scale));
    }

    void ViewerHostBridge::SetAbort(HANDLE Event)
    {
        if (state_->abortTimer_) { delete state_->abortTimer_; state_->abortTimer_ = nullptr; }
        if (state_->abort_) { CloseHandle(state_->abort_); state_->abort_ = nullptr; }
        if (!Event || !state_->window_) return;
        if (!DuplicateHandle(GetCurrentProcess(), Event, GetCurrentProcess(), &state_->abort_, SYNCHRONIZE, FALSE, 0)) return;
        state_->abortTimer_ = new QTimer(state_->window_.get());
        state_->abortTimer_->setInterval(50);
        QObject::connect(state_->abortTimer_, &QTimer::timeout, state_->window_.get(), [this] {
            if (state_->abort_ && WaitForSingleObject(state_->abort_, 0) == WAIT_OBJECT_0) {
                state_->abortTimer_->stop(); state_->window_->Handle({{"action", "cancelHost"}});
                if (state_->rhwp_) state_->rhwp_->CancelHost();
            }
        });
        state_->abortTimer_->start();
    }

    bool ViewerHostBridge::Exchange(const char* Input, unsigned Size, std::string& Output)
    {
        if (!state_->window_ || !Input || !Size || Size > HostPayloadLimit) return false;
        QJsonParseError Error;
        const auto Request = QJsonDocument::fromJson(QByteArray(Input, qsizetype(Size)), &Error);
        if (Error.error != QJsonParseError::NoError || !Request.isObject()) return false;
        const auto Object = Request.object();
        if (Object["action"] == "hostRuntime" && Object.size() == 1) {
            BOOL InJob = FALSE; JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
            JOBOBJECT_BASIC_UI_RESTRICTIONS Ui{};
            const bool Valid = IsProcessInJob(GetCurrentProcess(), nullptr, &InJob) && InJob
                && QueryInformationJobObject(nullptr, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits), nullptr)
                && QueryInformationJobObject(nullptr, JobObjectBasicUIRestrictions, &Ui, sizeof(Ui), nullptr);
            const auto Runtime = MakeProductHwpRuntime(QCoreApplication::applicationDirPath(),
                QByteArray(HC_RHWP_APPROVED_INVENTORY_SHA256));
            const QJsonObject Reply{{"version", 1}, {"jobPolicyAvailable", Valid},
                {"processLimit", Valid ? int(Limits.BasicLimitInformation.ActiveProcessLimit) : 0},
                {"processMemoryBytes", Valid ? QString::number(Limits.ProcessMemoryLimit) : QString()},
                {"jobMemoryBytes", Valid ? QString::number(Limits.JobMemoryLimit) : QString()},
                {"killOnClose", Valid && bool(Limits.BasicLimitInformation.LimitFlags & JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE)},
                {"breakaway", Valid && bool(Limits.BasicLimitInformation.LimitFlags & (JOB_OBJECT_LIMIT_BREAKAWAY_OK | JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK))},
                {"uiRestricted", Valid && bool(Ui.UIRestrictionsClass)},
                {"rhwpRuntimeRoot", Runtime.root_},
                {"rhwpPolicyAvailable", !Runtime.approvedInventorySha256_->isEmpty()},
                {"rhwpHostCommands", true}, {"rhwpHostEdit", false}};
            Output = QJsonDocument(Reply).toJson(QJsonDocument::Compact).toStdString();
            return true;
        }
        const auto Dispatch = [this](const QJsonObject& Command) {
            const auto Action = (Command.contains("messageType") ? Command["payload"].toObject() : Command)["action"].toString();
            if (Action == "present" && state_->preview_) {
                Resize(); state_->window_->show();
            } else if (Action == "present") {
                // A warm viewer may predate a resize in another viewer window.
                if (!state_->window_->isVisible()) state_->window_->RestoreWindowSize();
                state_->window_->show();
                // The isolated host starts with STARTF_USESHOWWINDOW/SW_HIDE.
                // The first native show consumes that startup state.
                ShowWindow(reinterpret_cast<HWND>(state_->window_->winId()), SW_RESTORE);
                state_->window_->raise(); state_->window_->activateWindow();
                QTimer::singleShot(0, state_->window_.get(), [this] { Focus(); });
            } else if (Action == "conceal") state_->window_->hide();
            auto Reply = Command.contains("messageType") ? state_->window_->HandleMessage(Command) : state_->window_->Handle(Command);
            const auto AddWindowState = [this, &Action](QJsonObject Body) {
                if (Action == "present" && Body["accepted"].toBool())
                    Body.insert("nativeWindow", QString::number(static_cast<quintptr>(state_->window_->winId()), 16));
                if (Body.contains("closeRequested")) {
                    Body.insert("closeForeground", state_->closeHandled_ && state_->closeForeground_);
                    // Optional: the host stops its time limits while a prompt waits for an answer.
                    if (QApplication::activeModalWidget()) Body.insert("awaitingUser", true);
                }
                return Body;
            };
            if (Command.contains("messageType")) {
                const auto Body = AddWindowState(Reply["payload"].toObject());
                Reply.insert("payload", Body);
                Reply.insert("payloadLength", QJsonDocument(Body).toJson(QJsonDocument::Compact).size());
            } else Reply = AddWindowState(Reply);
            return Reply;
        };
        // Explicit diagnostic RHWP commands retain their versioned endpoint;
        // every product open, including SDK HWP loads, belongs to mixed tabs.
        const auto Reply = state_->rhwp_&&Object["action"].toString().startsWith("rhwp") ? state_->rhwp_->Handle(Object) : Dispatch(Object);
        Output = QJsonDocument(Reply).toJson(QJsonDocument::Compact).toStdString();
        return true;
    }

    HWND ViewerHostBridge::Child() const
    { return state_->preview_ && state_->window_ ? reinterpret_cast<HWND>(state_->window_->winId()) : nullptr; }
    bool ViewerHostBridge::Failed() const { return state_->failed_; }
    std::string ViewerHostBridge::Diagnostic() const { return R"({"error":"viewer-not-ready"})"; }
}
