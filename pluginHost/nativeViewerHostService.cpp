#include "nativeViewerHostService.hpp"
#include <QFileInfo>
#include <QJsonDocument>
#include <QCoreApplication>
#include "commonLibs/document/documentHostProtocol.hpp"
#include <commctrl.h>
#include "wlxWindowMessage.hpp"
#include "viewerUiDispatcher.hpp"

namespace hc::plugins
{
    using namespace storage;
    namespace
    {
        constexpr auto WindowClass = L"HyperCommander.PluginViewerSurface.1";
        Error Invalid(const char* Code) { return {ErrorCategory::InvalidRequest, Code, {"plugin-viewer"}}; }
        bool ValidTextFont(const QJsonObject& Font)
        {
            const auto Family = Font["family"].toString();
            const int Size = Font["px"].toInt();
            return Font.size() == 2 && !Family.isEmpty() && Family.size() <= 128 && !Family.contains(QChar::Null)
                && Size >= 8 && Size <= 32;
        }
        bool Dimension(const QJsonValue& Value)
        { const auto Number = Value.toInt(-1); return Value.isDouble() && Value.toDouble() == Number && Number >= 0 && Number <= 32768; }

    }
    NativeViewerHostService::NativeViewerHostService(HMODULE Module, DWORD ParentProcess, const PluginManifest& Manifest) : module_(Module), manifest_(Manifest), parentProcess_(ParentProcess)
    {
        if (Manifest.format_ == PluginFormat::DopusViewer) dopus_ = std::make_unique<DopusViewerBackend>(Module);
        else wlx_ = std::make_unique<WlxViewerBackend>(Module);
    }
    thread_local NativeViewerHostService* NativeViewerHostService::inputOwner_ = nullptr;
    NativeViewerHostService::~NativeViewerHostService() { close(); }
    Result<Unit> NativeViewerHostService::Initialize(const QString& DefaultIniPath)
    { return dopus_ ? dopus_->Initialize() : wlx_->Initialize(DefaultIniPath); }
    Result<QJsonObject> NativeViewerHostService::Probe()
    { return dopus_ ? dopus_->Probe() : wlx_->Probe(); }
    void NativeViewerHostService::close()
    {
        Q_ASSERT(GetCurrentThreadId() == thread_);
        if (QCoreApplication::instance()) QCoreApplication::instance()->removeNativeEventFilter(this);
        if (inputHook_) UnhookWindowsHookEx(std::exchange(inputHook_, nullptr));
        if (inputOwner_ == this) inputOwner_ = nullptr;
        // A plugin's close/uninit may block. Release the application's input
        // queue before entering that SDK teardown, on the owning UI thread.
        if (inputThread_) AttachThreadInput(GetCurrentThreadId(), std::exchange(inputThread_, 0), FALSE);
        ViewerUiDispatcher::SetInputAttached(false);
        const auto Viewer = std::exchange(viewer_, nullptr);
        if (dopus_) dopus_->Close();
        else if (Viewer && IsWindow(Viewer)) wlx_->Close(Viewer);
        if (container_) DestroyWindow(std::exchange(container_, nullptr));
        returnKey_ = returnModifiers_ = returnMessage_ = interactionMessage_ = 0;
        preview_ = interacted_ = false;
    }
    LRESULT CALLBACK NativeViewerHostService::inputHook(int Code, WPARAM WParam, LPARAM LParam)
    {
        ViewerUiDispatcher::NativeCallback Callback;
        auto* Self = inputOwner_;
        if (Code == HC_ACTION && WParam == PM_REMOVE && Self && Self->viewer_)
            Self->filterInput(reinterpret_cast<MSG*>(LParam));
        return CallNextHookEx(nullptr, Code, WParam, LParam);
    }
    bool NativeViewerHostService::nativeEventFilter(const QByteArray& Type, void* Message, qintptr* Result)
    {
        ViewerUiDispatcher::NativeCallback Callback;
        if (viewer_ && (Type == "windows_generic_MSG" || Type == "windows_dispatcher_MSG")
            && filterInput(static_cast<MSG*>(Message))) { if (Result) *Result = 0; return true; }
        return false;
    }
    bool NativeViewerHostService::filterInput(MSG* Message)
    {
        auto* Self = this;
        if ((Message->message == WM_LBUTTONDOWN || Message->message == WM_KEYDOWN || Message->message == WM_SYSKEYDOWN)
            && (Message->hwnd == Self->viewer_ || IsChild(Self->viewer_, Message->hwnd)) && !interacted_ && interactionMessage_)
            interacted_ = PostMessageW(GetParent(container_), interactionMessage_, reinterpret_cast<WPARAM>(viewer_), 0);
        if ((Message->message == WM_KEYDOWN || Message->message == WM_SYSKEYDOWN)
            && (Message->hwnd == Self->viewer_ || IsChild(Self->viewer_, Message->hwnd)))
        {
            const auto Parent = GetParent(Self->container_);
            const auto Key = returnKey_;
            const auto Modifiers = returnModifiers_;
            const quintptr Current = ((GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0)
                | ((GetKeyState(VK_MENU) & 0x8000) ? 2 : 0) | ((GetKeyState(VK_SHIFT) & 0x8000) ? 4 : 0)
                | (((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) ? 8 : 0);
            if (Key && returnMessage_ && Message->wParam == Key && Current == Modifiers) {
                if (!(Message->lParam & (1LL << 30))) PostMessageW(Parent, returnMessage_, reinterpret_cast<WPARAM>(Self->viewer_), 0);
                Message->message = WM_NULL;
                return true;
            }
            const bool Control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool Modified = (GetKeyState(VK_MENU) & 0x8000) != 0 || (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool Close = !Modified && ((!Control && Message->wParam == VK_ESCAPE) || (Control && Message->wParam == 'Q'));
            // HyperViewer owns its setting and unsaved-document prompt in
            // the helper. Do not bypass either through the native hook.
            if (Close && !preview_ && Self->manifest_.compatibility_ != "hyperviewer-v1")
            {
                // Post to the one granted native parent. Queuing avoids a
                // synchronous call into the GUI while it retires this host.
                const bool Repeated = (Message->lParam & (1LL << 30)) != 0;
                if (!Repeated) PostMessageW(GetParent(Self->container_), Self->closeMessage_, reinterpret_cast<WPARAM>(Self->viewer_), 0);
                Message->message = WM_NULL;
            }
        }
        // The dispatcher may supply a null result pointer and unrelated WM_NULL wakeups.
        // Consume only gestures actually handled here, never a previously filtered message.
        return false;
    }
    LRESULT CALLBACK NativeViewerHostService::windowProc(HWND Window, UINT Message, WPARAM WParam, LPARAM LParam)
    {
        ViewerUiDispatcher::NativeCallback Callback;
        auto* Self = reinterpret_cast<NativeViewerHostService*>(GetWindowLongPtrW(Window, GWLP_USERDATA));
        if (Message == WM_NCCREATE)
        {
            Self = static_cast<NativeViewerHostService*>(reinterpret_cast<CREATESTRUCTW*>(LParam)->lpCreateParams);
            SetWindowLongPtrW(Window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(Self));
        }
        // Plugins can request the background while constructing their window,
        // before Open has returned the child HWND.
        if (Self && Self->dopus_ && Message == WM_NOTIFY && LParam
            && reinterpret_cast<NMHDR*>(LParam)->code == UINT(0 - 2000)) return RGB(32, 32, 32);
        if (Self && Self->viewer_)
        {
            if (Message == WM_SHOWWINDOW && !WParam && Self->inputThread_) {
                AttachThreadInput(GetCurrentThreadId(), std::exchange(Self->inputThread_, 0), FALSE);
                ViewerUiDispatcher::SetInputAttached(false);
            }
            if (Message == WM_SIZE) { if (Self->dopus_) Self->dopus_->Resize(LOWORD(LParam), HIWORD(LParam)); else MoveWindow(Self->viewer_, 0, 0, LOWORD(LParam), HIWORD(LParam), TRUE); return 0; }
            if (Message == WM_SETFOCUS) { SetFocus(Self->viewer_); return 0; }
            if ((Message == WM_COMMAND || Message == WM_NOTIFY) && Self->wlx_)
                if (const auto Result = Self->wlx_->Notify(Self->viewer_, Message, WParam, LParam)) return *Result;
        }
        // The parent owns the session through IPC; the plugin cannot close the
        // application's surface by sending WM_CLOSE to its lister parent.
        if (Message == WM_CLOSE) return 0;
        return DefWindowProcW(Window, Message, WParam, LParam);
    }
    Result<QJsonObject> NativeViewerHostService::Handle(WireKind Kind, const QJsonObject& Request)
    {
        Q_ASSERT(GetCurrentThreadId() == thread_);
        if (Kind == WireKind::MetadataQuery || Kind == WireKind::ContentConvert)
        {
            const auto Required = Kind == WireKind::MetadataQuery ? Extension::Metadata : Extension::ContentConvert;
            if (!dopus_ || !manifest_.extensions_.contains(Required)) return Error{ErrorCategory::AccessDenied, "host-viewer-data-denied", {"plugin"}};
            return dopus_->Data(Kind, Request);
        }
        if (!manifest_.extensions_.contains(Extension::Viewer)) return Error{ErrorCategory::AccessDenied, "host-viewer-denied", {"plugin"}};
        if (Kind == WireKind::ViewerOpen)
        {
            if (container_) return Invalid("host-viewer-already-open");
            preview_ = Request["preview"].toBool();
            const bool Preparing = Request["prepareOnly"].toBool();
            if (Request.contains("prepareOnly") && (!Preparing || !dopus_ || manifest_.id_ != "builtin.hyperviewer"
                || manifest_.compatibility_ != "hyperviewer-v1" || Request["file"].toString().size()))
                return Invalid("host-viewer-prepare-fields");
            const bool HasPrefix = Request.contains("readPrefix");
            const auto Font = Request["textFont"].toObject();
            if (Request.contains("textFont") && (!dopus_ || !ValidTextFont(Font))) return Invalid("host-viewer-font");
            const bool Compact = Request["compactPreview"].toBool();
            if (Request.contains("compactPreview") && (!Compact || !preview_ || !dopus_
                || manifest_.id_ != "builtin.hyperviewer" || manifest_.compatibility_ != "hyperviewer-v1"))
                return Invalid("host-viewer-compact");
            const bool DocumentTab = Request["documentTab"].toBool();
            if (Request.contains("documentTab") && (!DocumentTab || !Compact)) return Invalid("host-viewer-document-tab");
            const auto FieldCount = Request.size() - (DocumentTab ? 1 : 0) - (Compact ? 1 : 0) - (Font.isEmpty() ? 0 : 1) - (HasPrefix ? 1 : 0) - (Preparing ? 1 : 0);
            if (HasPrefix && (manifest_.id_ != "builtin.hyperviewer" || !Request["readPrefix"].isObject()
                || Request["readPrefix"].toObject()["bytes"].toString().size() > 87384)) return Invalid("host-viewer-prefix");
            if ((FieldCount != 5 && FieldCount != 6) || (FieldCount == 6 && !Request["preview"].isBool())
                || !Request["parent"].isString() || !Request["file"].isString()
                || !Dimension(Request["width"]) || !Dimension(Request["height"])) return Invalid("host-viewer-open-fields");
            const auto Flags = Request["flags"].toInt(-1);
            if (!Request["flags"].isDouble() || Flags < 0 || Flags > 511 || Request["flags"].toDouble() != Flags) return Invalid("host-viewer-flags");
            // Width and height are physical pixels at this Win32 boundary.
            // The Qt presentation adapter performs the logical/DPR conversion.
            const auto File = Request["file"].toString();
            if (!Preparing && (File.isEmpty() || File.size() > 32767 || File.contains(QChar(0)) || !QFileInfo(File).isAbsolute())) return Invalid("host-viewer-file");
            if (!Preparing && !QFileInfo(File).isFile()) return Error{ErrorCategory::NotFound, "host-viewer-file-missing", {"plugin-viewer"}};
            bool Parsed = false; const auto ParentValue = Request["parent"].toString().toULongLong(&Parsed, 16);
            const auto Parent = reinterpret_cast<HWND>(static_cast<quintptr>(ParentValue)); DWORD Process = 0;
            if (!Parsed || !Parent || !GetWindowThreadProcessId(Parent, &Process) || Process != parentProcess_) return Invalid("host-viewer-parent");
            const auto Dpi = GetWindowDpiAwarenessContext(Parent);
            if (!Dpi || !SetThreadDpiAwarenessContext(Dpi)) return HostError("host-viewer-dpi", GetLastError());
            WNDCLASSW Class{}; Class.lpfnWndProc = windowProc; Class.hInstance = GetModuleHandleW(nullptr); Class.lpszClassName = WindowClass;
            if (!RegisterClassW(&Class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return HostError("host-viewer-window-class", GetLastError());
            const bool Standalone = manifest_.id_ == "builtin.hyperviewer" && manifest_.compatibility_ == "hyperviewer-v1"
                && !Request["preview"].toBool();
            container_ = CreateWindowExW(0, WindowClass, L"", Standalone ? WS_OVERLAPPED : WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                0, 0, Request["width"].toInt(), Request["height"].toInt(), Standalone ? nullptr : Parent, nullptr, Class.hInstance, this);
            if (!container_) return HostError("host-viewer-container", GetLastError());
            // Qt may focus a newly shown/reparented child even with NOACTIVATE.
            // Gate the plain Win32 parent; Qt cannot re-enable this HWND on show.
            if (preview_ && manifest_.compatibility_ == "hyperviewer-v1") EnableWindow(container_, FALSE);
            if (dopus_)
            {
                if (QCoreApplication::instance()) QCoreApplication::instance()->setProperty("hc.documentTab", DocumentTab);
                if (QCoreApplication::instance()) QCoreApplication::instance()->setProperty("hc.compactPreview", Compact);
                if (QCoreApplication::instance()) QCoreApplication::instance()->setProperty("hc.readPrefix", Request["readPrefix"].toObject());
                auto Opened = Preparing ? dopus_->Prepare(container_, Request["width"].toInt(), Request["height"].toInt(), preview_)
                    : dopus_->Open(container_, File, Request["width"].toInt(), Request["height"].toInt(), Request["preview"].toBool());
                if (!Opened.HasValue()) { close(); return Opened.Failure(); } viewer_ = Opened.Value();
                if (!Font.isEmpty()) dopus_->SetTextFont(Font["family"].toString(), Font["px"].toInt());
            }
            else viewer_ = wlx_->Open(container_, File, Flags);
            DWORD ViewerProcess = 0;
            if (!viewer_ || !GetWindowThreadProcessId(viewer_, &ViewerProcess) || ViewerProcess != GetCurrentProcessId() || !IsChild(container_, viewer_))
            {
                // Never pass an unvalidated, foreign HWND to plugin cleanup.
                viewer_ = nullptr; close(); return Error{ErrorCategory::Unsupported, "host-viewer-load-rejected", {"plugin-viewer"}};
            }
            MoveWindow(viewer_, 0, 0, Request["width"].toInt(), Request["height"].toInt(), TRUE);
            if (!Standalone) {
                closeMessage_ = RegisterWindowMessageW(WlxCloseMessage); inputOwner_ = this;
                inputHook_ = SetWindowsHookExW(WH_GETMESSAGE, inputHook, nullptr, GetCurrentThreadId());
                if (!closeMessage_ || !inputHook_) { const auto Error = GetLastError(); close(); return HostError("host-viewer-input-hook", Error); }
                if (QCoreApplication::instance()) QCoreApplication::instance()->installNativeEventFilter(this);
            }
            ShowWindow(viewer_, SW_SHOWNOACTIVATE);
            if (!Standalone) ShowWindow(container_, SW_SHOWNOACTIVATE);
            return QJsonObject{{"window", QString::number(reinterpret_cast<quintptr>(container_), 16)},
                {"viewer", QString::number(reinterpret_cast<quintptr>(viewer_), 16)}, {"processId", qint64(GetCurrentProcessId())}};
        }
        if (Kind == WireKind::ViewerClose)
        { if (!Request.isEmpty()) return Invalid("host-viewer-close-fields"); close(); return QJsonObject{{"closed", true}}; }
        if (!container_ || !viewer_ || !IsWindow(container_) || !IsWindow(viewer_)) return HostError("host-viewer-not-open");
        // A hidden viewer is kept warm for reuse and has no input target. Leave
        // HC's input queue; the next explicit focus request joins it again.
        if (inputThread_ && !IsWindowVisible(container_)) {
            AttachThreadInput(GetCurrentThreadId(), std::exchange(inputThread_, 0), FALSE);
            ViewerUiDispatcher::SetInputAttached(false);
        }
        if (Kind == WireKind::ViewerResize)
        {
            const auto Font = Request["textFont"].toObject();
            if (Request.contains("textFont") && !ValidTextFont(Font)) return Invalid("host-viewer-font");
            if (Request.size() != (Font.isEmpty() ? 2 : 3) || !Dimension(Request["width"]) || !Dimension(Request["height"])) return Invalid("host-viewer-size");
            if (dopus_ && !Font.isEmpty()) dopus_->SetTextFont(Font["family"].toString(), Font["px"].toInt());
            if (!MoveWindow(container_, 0, 0, Request["width"].toInt(), Request["height"].toInt(), TRUE)) return HostError("host-viewer-resize", GetLastError());
            return QJsonObject{{"resized", true}};
        }
        if (Kind == WireKind::ViewerFocus)
        {
            if (Request.size() == 5 && Request["configureOnly"].isBool() && Request["configureOnly"].toBool()) {
                const auto Integer = [&](const char* Name, int Min, int Max) {
                    const auto Value = Request[Name]; const auto Number = Value.toInt(-1);
                    return Value.isDouble() && Value.toDouble() == Number && Number >= Min && Number <= Max;
                };
                if (!preview_ || !Integer("returnKey", 0, 255) || !Integer("returnModifiers", 0, 15)
                    || !Integer("returnMessage", 0xc000, 0xffff) || !Integer("interactionMessage", 0xc000, 0xffff))
                    return Invalid("host-viewer-input-binding");
                returnKey_ = Request["returnKey"].toInt(); returnModifiers_ = Request["returnModifiers"].toInt();
                returnMessage_ = Request["returnMessage"].toInt(); interactionMessage_ = Request["interactionMessage"].toInt();
                // 다시 묶으면 다음 클릭이나 키를 새로 알린다.
                interacted_ = false;
                return QJsonObject{{"configured", true}};
            }
            if (Request.size() == 3 && Request["press"].isString()) {
                // The disabled preview passed this press to its parent. Enable the preview and repeat the press on the
                // window under the pointer, so the first click already works its button. The release follows by itself.
                const bool Right = Request["press"].toString() == "right";
                POINT At{Request["x"].toInt(INT_MIN), Request["y"].toInt(INT_MIN)};
                if ((!Right && Request["press"].toString() != "left") || At.x == INT_MIN || At.y == INT_MIN) return Invalid("host-viewer-press");
                // Losing a click is harmless, but an error here would end the viewer.
                if (!preview_ || manifest_.compatibility_ != "hyperviewer-v1") return QJsonObject{{"pressed", false}};
                EnableWindow(container_, TRUE);
                const auto Under = WindowFromPoint(At);
                if (!Under || (Under != container_ && !IsChild(container_, Under))) return QJsonObject{{"pressed", false}};
                ScreenToClient(Under, &At);
                const auto Position = MAKELPARAM(At.x, At.y);
                PostMessageW(Under, Right ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, Right ? MK_RBUTTON : MK_LBUTTON, Position);
                // A short click is over before this request arrived, and its release went to the parent.
                const bool Physical = Right != (GetSystemMetrics(SM_SWAPBUTTON) != 0);
                if (!(GetAsyncKeyState(Physical ? VK_RBUTTON : VK_LBUTTON) & 0x8000)) PostMessageW(Under, Right ? WM_RBUTTONUP : WM_LBUTTONUP, 0, Position);
                return QJsonObject{{"pressed", true}};
            }
            if (!Request.isEmpty()) return Invalid("host-viewer-focus-fields");
            if (manifest_.id_ == "builtin.hyperviewer" && manifest_.compatibility_ == "hyperviewer-v1"
                && !(GetWindowLongPtrW(container_, GWL_STYLE) & WS_CHILD))
                return QJsonObject{{"focused", false}};
            const auto Parent = GetParent(container_);
            const auto Root = GetAncestor(container_, GA_ROOT);
            // HyperCommander's foreground can be reported as one of its child windows (its file list).
            if (!Root || GetAncestor(GetForegroundWindow(), GA_ROOT) != Root) return QJsonObject{{"focused", false}};
            const auto Thread = GetWindowThreadProcessId(Parent, nullptr);
            // SetFocus in an isolated GUI thread otherwise only updates that
            // thread's inactive queue. Join the granted caller on explicit entry.
            if (!inputThread_ && Thread && Thread != GetCurrentThreadId()) {
                if (!AttachThreadInput(GetCurrentThreadId(), Thread, TRUE))
                    return HostError("host-viewer-input-attach", GetLastError());
                inputThread_ = Thread;
                ViewerUiDispatcher::SetInputAttached(true);
            }
            // Surface and anchor FocusIn may queue the same entry twice. After
            // the first request reached a nested reader, resetting focus to the
            // plugin root would take its keyboard away again.
            if (preview_ && manifest_.compatibility_ == "hyperviewer-v1") EnableWindow(container_, TRUE);
            const auto Focus = GetFocus();
            if (Focus != viewer_ && !IsChild(viewer_, Focus)) SetFocus(viewer_);
            return QJsonObject{{"focused", GetFocus() == viewer_ || IsChild(viewer_, GetFocus())}};
        }
        if (Kind == WireKind::DocumentCommand)
        {
            if (!dopus_ || manifest_.compatibility_ != "hyperviewer-v1")
                return Error{ErrorCategory::Unsupported, "host-document-channel-unavailable"};
            const auto Action = (Request.contains("messageType") ? Request["payload"].toObject() : Request)["action"].toString();
            if ((Action == "save" || Action == "saveAs" || Action == "prepareSave" || Action == "commitSave")
                && !manifest_.permissions_.contains(Permission::WriteContent))
                return Error{ErrorCategory::AccessDenied, "host-document-write-denied"};
            if (preview_ && (Action == "open" || Action == "openHost" || Action == "conceal"
                || Request["messageType"] == "OpenDocuments")) EnableWindow(container_, FALSE);
            using Call = BOOL (*)(HWND, const char*, UINT, char*, UINT*);
            const auto Invoke = reinterpret_cast<Call>(GetProcAddress(module_, "HC_DocumentCommand"));
            if (!Invoke) return Error{ErrorCategory::Unsupported, "host-document-export"};
            auto Input = QJsonDocument(Request).toJson(QJsonDocument::Compact);
            QByteArray Output(document::HostPayloadLimit, Qt::Uninitialized); UINT Size = Output.size();
            if (!Invoke(viewer_, Input.constData(), UINT(Input.size()), Output.data(), &Size) || Size > UINT(Output.size()))
                return Error{ErrorCategory::Unavailable, "host-document-not-ready", {}, {}, true};
            Output.resize(Size); QJsonParseError Parse; auto Reply = QJsonDocument::fromJson(Output, &Parse);
            if (Parse.error != QJsonParseError::NoError || !Reply.isObject()) return Error{ErrorCategory::InvalidRequest, "host-document-reply"};
            return Reply.object();
        }
        if (Kind == WireKind::ViewerCommand)
        {
            if (dopus_) return Error{ErrorCategory::Unsupported, "host-viewer-command-unsupported", {"dopus-viewer"}};
            return wlx_->HandleCommand(viewer_, Request);
        }
        return Invalid("host-viewer-command");
    }
    void NativeViewerHostService::PrepareWork(WireKind Kind)
    {
        Q_ASSERT(GetCurrentThreadId() == thread_);
        if (dopus_ && Kind == WireKind::ViewerOpen) close();
    }
    Result<HANDLE> NativeViewerHostService::ArmWork(WireKind Kind)
    { Q_ASSERT(GetCurrentThreadId() == thread_); return dopus_ ? dopus_->ArmWork(Kind) : Result<HANDLE>(static_cast<HANDLE>(nullptr)); }
    void NativeViewerHostService::FinishWork(WireKind Kind, bool Cancelled)
    {
        Q_ASSERT(GetCurrentThreadId() == thread_);
        if (!dopus_) return;
        dopus_->FinishWork();
        if (Cancelled && Kind == WireKind::ViewerOpen) close();
    }
}
