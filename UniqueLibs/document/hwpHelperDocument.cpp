#include "hwpStartupTrace.hpp"
#include "commonLibs/document/documentFormatSupport.hpp"
#include "hwpHelperDocument.hpp"
#include "hwpInputInspection.hpp"
#include "officeBundlePolicy.hpp"
#include <QWebEngineView>
#include <QWebEnginePage>
#include <QJsonArray>
#include <QApplication>
#include <QKeyEvent>
#include <QKeySequence>
#include <QTimer>
#include <QWinEventNotifier>
#include <algorithm>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
namespace hc::document
{
    namespace {
        QString NavigationScript(const QString& Key)
        {
            const QString Options=QStringLiteral(",behavior:'instant'});");
            if(Key=="Home")return "window.scrollTo({left:window.scrollX,top:0"+Options;
            if(Key=="End")return "window.scrollTo({left:window.scrollX,top:document.scrollingElement.scrollHeight"+Options;
            if(Key=="PgUp")return "window.scrollBy({left:0,top:-Math.max(1,window.innerHeight-40)"+Options;
            if(Key=="PgDown")return "window.scrollBy({left:0,top:Math.max(1,window.innerHeight-40)"+Options;
            if(Key=="Up")return "window.scrollBy({left:0,top:-40"+Options;
            if(Key=="Down")return "window.scrollBy({left:0,top:40"+Options;
            if(Key=="Left")return "window.scrollBy({left:-40,top:0"+Options;
            if(Key=="Right")return "window.scrollBy({left:40,top:0"+Options;
            return {};
        }
    }
    bool HwpHelperDocument::navigate(const QString& Key)
    {
        if(editing_ || state_!="ready" || !view_ || !print_.Idle())return false;
        const bool SheetKey = office_ && view_->LoadBridge()->CompactPreview()
            && (Key == "Ctrl+PgUp" || Key == "Ctrl+PgDown");
        const auto Script = NavigationScript(Key);
        if (Script.isEmpty() && !SheetKey) return false;
        if (office_) {
            // The office surfaces have separate sheet, slide and page viewports.
            auto* Receiver = view_->View()->focusProxy();
            if (!Receiver) Receiver = view_->View();
            const auto Stroke = QKeySequence::fromString(Key, QKeySequence::PortableText)[0];
            QKeyEvent Press(QEvent::KeyPress, Stroke.key(), Stroke.keyboardModifiers());
            QKeyEvent Release(QEvent::KeyRelease, Stroke.key(), Stroke.keyboardModifiers());
            QApplication::sendEvent(Receiver, &Press);
            QApplication::sendEvent(Receiver, &Release);
        } else view_->View()->page()->runJavaScript(Script);
        return true;
    }
    bool HwpHelperDocument::eventFilter(QObject* Object,QEvent* Event)
    {
        if(!editing_ && !office_ && view_ && state_=="ready" && print_.Idle()
            && (Event->type()==QEvent::KeyPress || Event->type()==QEvent::ShortcutOverride)) {
            auto* Widget=qobject_cast<QWidget*>(Object);auto* Key=static_cast<QKeyEvent*>(Event);
            const auto Modifiers=Key->modifiers() & ~Qt::KeypadModifier;
            if(Widget && (Widget==view_.get() || view_->isAncestorOf(Widget))
                && (Modifiers==Qt::NoModifier || (Modifiers==Qt::ControlModifier
                    && (Key->key()==Qt::Key_Home || Key->key()==Qt::Key_End)))) {
                const auto Name=QKeySequence(Key->key()).toString(QKeySequence::PortableText);
                if(!NavigationScript(Name).isEmpty()) {
                    if(Event->type()==QEvent::KeyPress)navigate(Name);
                    Event->accept();return true;
                }
            }
        }
        return QObject::eventFilter(Object,Event);
    }
    HwpHelperDocument::HwpHelperDocument(std::shared_ptr<const HwpBundle> Bundle,
        std::uintptr_t ParentWindow, int LoadTimeoutMs, bool AllowEdit)
        : bundle_(std::move(Bundle)), input_(bool(bundle_)), allowEdit_(AllowEdit), parent_(ParentWindow), timeoutMs_(LoadTimeoutMs) {}
    HwpHelperDocument::~HwpHelperDocument()
    {
        if(qApp)qApp->removeEventFilter(this);
        // QObject disconnects receivers only in its base destructor, after
        // derived members have died. Endpoint teardown can emit Failed while
        // the bridge is loading, so disconnect while our state is still alive.
        if(view_) {
            disconnect(view_->LoadBridge(), nullptr, this, nullptr);
            disconnect(view_->View()->page(), nullptr, this, nullptr);
            view_.reset();
        }
    }
    void HwpHelperDocument::fail(const QString& Code)
    {
        // A prepared page has no document to report about; DocumentStart creates a new one.
        // This can be a signal of that page, so it is destroyed after the signal has returned.
        if(!Started()) {
            if(!view_) return;
            auto Failed = std::shared_ptr<HwpBundleView>(std::move(view_));
            disconnect(Failed->LoadBridge(), nullptr, this, nullptr);
            disconnect(Failed->View()->page(), nullptr, this, nullptr);
            Failed->hide(); child_ = 0;
            QTimer::singleShot(0, this, [Failed] {});
            return;
        }
        state_ = "failed"; error_ = Code;
        // The native owner will terminate the entire Job. No local Retire ACK.
    }
    namespace {
        std::shared_ptr<const HwpBundle> OfficeBundle(QString& Error)
        {
            // Verified files stay in memory for every document of this process.
            static std::shared_ptr<const HwpBundle> Bundle;
            if(!Bundle) Bundle = HwpBundle::OpenPinned(QCoreApplication::applicationDirPath()+"/Libs/Office", OfficeAssetHashes(), Error, true);
            return Bundle;
        }
    }
    qint64 HwpHelperDocument::RendererPid() const { return view_ ? view_->View()->page()->renderProcessPid() : 0; }
    void HwpHelperDocument::discardView()
    {
        if(!view_) return;
        disconnect(view_->LoadBridge(), nullptr, this, nullptr);
        disconnect(view_->View()->page(), nullptr, this, nullptr);
        view_.reset(); child_ = 0;
    }
    void HwpHelperDocument::Prepare(bool Office)
    {
        if(!bundle_ || Started() || (view_ && viewOffice_ == Office)) return;
        discardView();
        QString Error;
        if(!createView(Office, Error)) discardView();
    }
    bool HwpHelperDocument::createView(bool Office, QString& Error)
    {
        const auto Bundle = Office ? OfficeBundle(Error) : bundle_;
        if(!Bundle) return false;
        view_ = HwpBundleView::Create(Bundle, Error, editing_ ? &editor_ : nullptr, Office ? nullptr : &print_);
        if(!view_) return false;
        viewOffice_ = Office;
        qApp->installEventFilter(this);
        auto* Bridge = view_->LoadBridge();
        connect(Bridge, &HwpLoadBridge::Ready, this, [this] { if(state_ != "failed") state_ = "ready"; });
        connect(Bridge, &HwpLoadBridge::ViewFailed, this, [this](const QString& Code) { fail(Code); });
        connect(Bridge, &HwpLoadBridge::Failed, this, [this](const QString& Code) { fail(Code); });
        view_->SetDeniedHandler([this] { fail("rhwp-bundle-hash"); });
        // Bridge load failure is intentionally terminal before Ready; process
        // health after Ready also belongs to this native controller.
        connect(view_->View()->page(), &QWebEnginePage::renderProcessTerminated, this,
            [this] { fail("rhwp-renderer-load"); });
        connect(view_->View()->page(), &QWebEnginePage::loadFinished, this,
            [this](bool Ok) { if(!Ok) fail("rhwp-renderer-load"); });
        return attachView(Error);
    }
    bool HwpHelperDocument::attachView(QString& Error)
    {
        view_->setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        if(parent_) {
            Error = "rhwp-renderer-surface";
            const auto Parent = reinterpret_cast<HWND>(parent_);
            DWORD Pid = 0; GetWindowThreadProcessId(Parent, &Pid);
            if(Pid != GetCurrentProcessId()) return false;
            // Keep Qt's native parent model in sync. Raw SetParent alone can
            // be undone by QWidget::show when it restores its QWindow state.
            parentWindow_.reset(QWindow::fromWinId(static_cast<WId>(parent_)));
            if(!parentWindow_) return false;
            viewDpi_ = GetDpiForWindow(Parent);
            child_ = static_cast<std::uintptr_t>(view_->winId());
            view_->windowHandle()->setParent(parentWindow_.get());
            Refresh();
            if(!view_ || state_ == "failed") return false;
            ShowWindow(Parent, SW_SHOWNOACTIVATE);
        } else view_->resize(900, 800); // Standalone native tests.
        Error.clear(); view_->show(); Refresh();
        return view_ && state_ != "failed";
    }
    QJsonObject HwpHelperDocument::status() const
    {
        QJsonObject Out{{"type", "DocumentStatus"}, {"version", 1}, {"identity", identity_},
            {"state", state_}, {"error", error_}};
        if (editing_) Out["editor"] = editor_.State();
        else if (office_ && state_ == "ready" && view_) {
            const auto& Position = view_->LoadBridge()->OfficePosition();
            if (!Position.isEmpty()) Out["officePosition"] = Position;
        }
        return Out;
    }
    void HwpHelperDocument::Refresh()
    {
        input_.Expire();
        if(!view_ || !parent_ || state_ == "failed") return;
        const auto Parent = reinterpret_cast<HWND>(parent_);
        const auto Child = reinterpret_cast<HWND>(child_);
        RECT Rect{};
        if(!IsWindow(Parent) || !IsWindow(Child) || GetParent(Child) != Parent || !GetClientRect(Parent, &Rect)) {
            fail("rhwp-renderer-surface"); return;
        }
        // Win32 client extents are physical pixels; QWidget/QWindow geometry is
        // logical. A foreign-parented top-level widget also needs an explicit
        // origin, otherwise show() can retain its former desktop position.
        const auto Dpr = view_->devicePixelRatioF();
        const QRect Geometry(0, 0, qRound(Rect.right / Dpr), qRound(Rect.bottom / Dpr));
        if(view_->geometry() != Geometry) view_->setGeometry(Geometry);
        if(view_->windowHandle()->geometry() != Geometry) view_->windowHandle()->setGeometry(Geometry);
    }
    QJsonObject HwpHelperDocument::Handle(const QJsonObject& Request)
    {
        const auto Reject = [](const char* Code) { return QJsonObject{{"version", 1}, {"error", Code}}; };
        if(!bundle_) return Reject("rhwp-input-package-not-approved");
        const auto Type = Request["type"].toString();
        if(Type=="DocumentFocus") {
            if(Request.size()!=3 || Request["version"]!=QJsonValue(1) || identity_.isEmpty()
                || Request["identity"]!=QJsonValue(identity_) || !editing_ || state_!="ready" || !view_)return Reject("rhwp-focus-unavailable");
            const auto Root=GetAncestor(reinterpret_cast<HWND>(view_->winId()),GA_ROOT);
            if(GetAncestor(GetForegroundWindow(),GA_ROOT)!=Root)return {{"ok",false}};
            auto* Input=view_->View()->focusProxy()?view_->View()->focusProxy():view_->View();
            SetFocus(reinterpret_cast<HWND>(Input->effectiveWinId()));Input->setFocus(Qt::OtherFocusReason);
            if (!office_) view_->View()->page()->runJavaScript(R"JS((()=>{
                if([...document.querySelectorAll('[role="dialog"],dialog')].some(e=>e.getClientRects().length))return;
                document.querySelector('textarea[aria-label]')?.focus({preventScroll:true});
            })())JS");
            return {{"ok",true}};
        }
        if(Type=="DocumentNavigate") {
            if(Request.size()!=4 || Request["version"]!=QJsonValue(1) || identity_.isEmpty()
                || Request["identity"]!=QJsonValue(identity_) || !Request["key"].isString())return Reject("rhwp-navigation-schema");
            return {{"ok",navigate(Request["key"].toString())}};
        }
        const auto PrintReply = [this] {
            QJsonObject Out{{"printIdle",print_.Idle()},{"printRetired",print_.Retired()}};
            if(print_.TakeAction())Out["action"]="print";
            const auto Message=print_.TakeMessage();if(!Message.isEmpty())Out["printMessage"]=Message;
            return Out;
        };
        if(Type.startsWith("DocumentPrint")) {
            if(state_!="ready"||Request["version"]!=QJsonValue(1)||Request["identity"]!=QJsonValue(identity_))return Reject("rhwp-print-unavailable");
            if(Type=="DocumentPrintPoll"&&Request.size()==3)return PrintReply();
            if(Type=="DocumentPrintCancel"&&Request.size()==4){const auto Ok=print_.Cancel(Request["printIdentity"].toObject());return QJsonObject{{"ok",Ok},{"printIdle",print_.Idle()},{"printRetired",print_.Retired()}};}
            if(Type=="DocumentPrint"&&Request.size()==5) {
                const auto Identity=Request["printIdentity"].toObject();
                const auto Model=editor_.Model();
                if(!editing_&&(Identity["changeSequence"]!="0"||Identity["savepoint"]!=QString::fromLatin1(inputSha_)))return Reject("rhwp-print-stale-model");
                if(editing_&&(Identity["changeSequence"]!=QString::number(Model.changeSequence_)||Identity["savepoint"].toString().toStdString()!=Model.savepoint_))return Reject("rhwp-print-stale-model");
                return {{"ok",print_.Begin(Identity,Request["pages"].toArray())}};
            }
            return Reject("rhwp-print-schema");
        }
        if(Type.startsWith("Input")) {
            auto Reply = input_.Handle(Request);
            if(Reply["type"] == QJsonValue("InputAccepted")) {
                startup::Data().SetBinding(Reply["identity"].toObject());startup::Data().Begin("helper.inputReceive");
            }
            if(Reply["type"] == QJsonValue("InputVerified")) startup::Data().EndNamed("helper.inputReceive");
            if(Reply["type"] == QJsonValue("InputVerified")) identity_ = Reply["identity"].toObject();
            return Reply;
        }
        if (Type == "DocumentEditorExport" || Type == "DocumentEditorPoll" || Type == "DocumentEditorSaved" || Type == "DocumentEditorDiscard" || Type == "DocumentEditorSynchronize" || Type == "DocumentEditorResume") {
            if (!editing_ || state_ != "ready" || Request["version"] != QJsonValue(1)
                || Request["identity"] != QJsonValue(identity_)) return Reject("rhwp-editor-unavailable");
            if (Type == "DocumentEditorSynchronize" && Request.size() == 4)
                return {{"ok", editor_.Synchronize(Request["id"].toString())}};
            if (Type == "DocumentEditorResume" && Request.size() == 3) return {{"ok", editor_.Resume()}};
            if (Type == "DocumentEditorDiscard" && Request.size() == 3) { editor_.DiscardExport(); return {{"ok", true}}; }
            if (Type == "DocumentEditorExport" && Request.size() == 5)
                return {{"ok", editor_.BeginExport(Request["exportIdentity"].toObject(), Request["format"].toString())},
                    {"editor", editor_.State()}};
            if (Type == "DocumentEditorSaved" && Request.size() == 5) {
                auto Model = editor_.Model();
                if (Request["sequence"] != QString::number(Model.changeSequence_)
                    || Request["savepoint"].toString().toStdString() != Model.savepoint_) return Reject("rhwp-editor-stale-save");
                return {{"ok", editor_.NotifySaved(Model)}};
            }
            if (Type == "DocumentEditorPoll" && Request.size() == 3) {
                QJsonObject Out=PrintReply(); Out["editor"]=editor_.State();
                const auto Action = editor_.TakeUserAction(); if (!Action.isEmpty()) Out["action"] = Action;
                if (auto Message = editor_.TakeExportMessage()) Out["message"] = *Message;
                return Out;
            }
            return Reject("rhwp-editor-schema");
        }
        const bool Compact = Type == "DocumentStart" && Request["compactPreview"] == QJsonValue(true);
        if(Request.size() != (Compact ? 4 : 3) || Request["version"] != QJsonValue(1) || !Request["identity"].isObject())
            return Reject("rhwp-document-schema");
        if(identity_.isEmpty() || Request["identity"].toObject() != identity_) return Reject("rhwp-document-stale");
        if(Type == "DocumentStatus") {
            Refresh();
            if(state_ == "loading" && view_ && view_->LoadBridge()->CurrentState() == HwpLoadBridge::State::Parsed)
                state_ = "parsed";
            return status();
        }
        if((Type != "DocumentStart" && Type != "DocumentStartEdit") || state_ != "idle") return Reject("rhwp-document-state");
        startup::Scope Start("helper.documentStart");
        auto Input = input_.Take();
        if(!Input) return Reject("rhwp-document-input");
        inputSha_=Input->sha256_;
        QString Error;
        office_ = IsOfficeDocumentFormat(Input->format_);
        if (Compact && !office_) return Reject("rhwp-document-schema");
        state_ = "loading";
        if (office_ || Type == "DocumentStartEdit") {
            const auto Inspection = InspectHwpInput(Input->bytes_, Input->format_);
            if (!Inspection.accepted_ || (Type == "DocumentStartEdit" && Inspection.restricted_)) {
                fail(Inspection.accepted_ ? "rhwp-edit-input-denied" : Inspection.error_); return status();
            }
        }
        if (Type == "DocumentStartEdit") {
            DocumentOperationTicket Load;
            Load.documentId_ = identity_["documentId"].toString().toStdString();
            Load.generation_ = identity_["generation"].toString().toULongLong();
            Load.token_ = identity_["token"].toString().toULongLong();
            Load.operation_ = DocumentOperation::Loading;
            if (!allowEdit_
                || !editor_.Activate(Load, identity_["bindingOwner"].toString().toULongLong(),
                    identity_["bindingGeneration"].toString().toULongLong(), Input->sha256_, true)) {
                fail("rhwp-edit-input-denied"); return status();
            }
            editing_ = true;
        }
        print_.Activate({{"documentId",identity_["documentId"]},{"generation",identity_["generation"]},
            {"bindingOwner",identity_["bindingOwner"]},{"bindingGeneration",identity_["bindingGeneration"]},{"epoch",identity_["epoch"]}});
        // A prepared page is read-only, belongs to one engine and to the scale of the window it was created in.
        if(view_ && (editing_ || viewOffice_ != office_ || (parent_ && viewDpi_ != GetDpiForWindow(reinterpret_cast<HWND>(parent_))))) discardView();
        if(!view_ && !createView(office_, Error)) { if(state_ != "failed") fail(Error); return status(); }
        auto* Bridge = view_->LoadBridge();
        HwpNativeLoad Load{identity_["documentId"].toString(),
            identity_["generation"].toString().toULongLong(), identity_["bindingOwner"].toString().toULongLong(),
            identity_["bindingGeneration"].toString().toULongLong(), identity_["epoch"].toString().toULongLong(),
            Input->format_, Input->sha256_, Compact};
        if(!Bridge->Begin(Load, std::move(Input->bytes_), Error, timeoutMs_, !editing_ && !office_)) fail(Error);
        else Refresh();
        return status();
    }

    HwpHelperSession::HwpHelperSession(std::shared_ptr<const HwpBundle> Bundle, std::uintptr_t ParentWindow, int LoadTimeoutMs, bool AllowEdit)
        : bundle_(std::move(Bundle)), parent_(ParentWindow), timeoutMs_(LoadTimeoutMs), allowEdit_(AllowEdit) { create(); }
    HwpHelperSession::~HwpHelperSession() = default;
    void HwpHelperSession::create() { document_ = std::make_unique<HwpHelperDocument>(bundle_, parent_, timeoutMs_, allowEdit_); }
    bool HwpHelperSession::IsEngine(const QString& Engine)
    { return QStringList{"hwp", "office", "hwp-edit", "office-edit"}.contains(Engine); }
    void HwpHelperSession::Prepare(const QString& Engine)
    {
        if(!bundle_ || !IsEngine(Engine) || document_->Started()) return;
        const bool Office = Engine.startsWith("office");
        QString Error;
        if(Office) HwpBundle::Preload(OfficeBundle(Error), {"office-engine.embed.js", "office.js", "editorAdapter.js", "index.html"});
        else HwpBundle::Preload(bundle_, {"rhwp_bg.wasm", "rhwp.js", "readOnlyAdapter.js", "viewer.js", "hostPrint.js", "printSnapshot.js", "viewer.css", "index.html"});
        if(!Engine.endsWith("-edit")) document_->Prepare(Office);
    }
    bool HwpHelperSession::recycle(const QString& Engine)
    {
        // Unsaved edits and their recovery state never pass through here, nor does a failed document.
        if(document_->Editing() || document_->Failed()) return false;
        std::shared_ptr<void> Renderer;
        if(const auto Pid = document_->RendererPid())
            if(const auto Handle = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, DWORD(Pid)))
                Renderer.reset(Handle, [](void* Value) { CloseHandle(Value); });
        document_.reset(); create();
        if(Renderer) {
            retiring_.push_back(Renderer);
            const auto Exited = [this, Raw = Renderer.get()] {
                std::erase_if(retiring_, [Raw](const auto& Each) { return Each.get() == Raw; });
            };
            auto* Exit = new QWinEventNotifier(Renderer.get(), this);
            connect(Exit, &QWinEventNotifier::activated, this, [Exit, Exited, Keep = Renderer] { Exit->setEnabled(false); Exit->deleteLater(); Exited(); });
            // The closed document lives on in its renderer until that process has exited.
            QTimer::singleShot(3000, this, [this, Raw = Renderer.get()] {
                if(std::any_of(retiring_.begin(), retiring_.end(), [Raw](const auto& Each) { return Each.get() == Raw; })
                    && !TerminateProcess(Raw, 0) && WaitForSingleObject(Raw, 0) != WAIT_OBJECT_0) emit RetirementFailed();
            });
        }
        // The reply goes first: starting the next page takes this thread for a while.
        QTimer::singleShot(0, this, [this, Engine] { Prepare(Engine); });
        return true;
    }
    QJsonObject HwpHelperSession::Handle(const QJsonObject& Request)
    {
        if(Request["type"] == QJsonValue("DocumentRecycle")) {
            const auto Engine = Request["engine"].toString();
            if(Request.size() != 3 || Request["version"] != QJsonValue(1) || !IsEngine(Engine) || Engine.endsWith("-edit"))
                return {{"version", 1}, {"error", "rhwp-recycle-schema"}};
            if(!recycle(Engine)) return {{"version", 1}, {"error", "rhwp-recycle-state"}};
            return {{"version", 1}, {"type", "DocumentRecycled"}};
        }
        auto Reply = document_->Handle(Request);
        // The format is known here for the first time. Replace a page of the other engine while the input arrives.
        if(Reply["type"] == QJsonValue("InputAccepted") && document_->RendererCreated())
            Prepare(IsOfficeDocumentFormat(Request["format"].toString()) ? "office" : "hwp");
        return Reply;
    }
}
