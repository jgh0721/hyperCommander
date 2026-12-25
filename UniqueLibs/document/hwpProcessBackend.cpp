#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "hwpStartupTrace.hpp"
#include <Windows.h>
#include "hwpProcessBackend.hpp"
#include "hwpInputSender.hpp"
#include "commonLibs/document/documentFormatSupport.hpp"
#include "officePosition.hpp"
#include "documentParkingThread.hpp"
#include <QDeadlineTimer>
#include <QFileInfo>
#include <QJsonParseError>
#include <QApplication>
#include <QEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <QKeyEvent>
#include <QKeySequence>
#include <QWinEventNotifier>
#include <algorithm>
#include <deque>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <system_error>
#include <thread>
#include <mutex>
#include <utility>
#include <vector>

namespace hc::document
{
    struct HwpProcessBackend::Work
    {
        DocumentOperationTicket ticket_;
        SourceIdentity source_;
        HwpNativeBinding native_;
        int timeoutMs_ = 30000;
        std::unique_ptr<HwpAdmittedInput> input_;
        ExternalModelRevision model_;
        bool editable_ = false;
        std::mutex editorMutex_;
        std::condition_variable wake_;
        QJsonObject command_, reply_, officePosition_;
        bool compactPreview_ = false;
        bool drainMessages_ = false;
        std::deque<QString> navigation_;
        bool focusRequested_=false;
        std::atomic<bool> documentReady_ = false;
        std::uintptr_t parent_ = 0;
        // Before the worker starts: an idle helper to use. After done_: a helper without a document.
        std::unique_ptr<DocumentWebProcess> owner_;
        // The runtime whose helper this document may take over and leave behind; empty for neither.
        QString root_, engine_;
        QByteArray pin_;
        std::function<void()> notify_; // Wakes the GUI-side collection from the worker.
        WebProcessSnapshot snapshot_;
        std::atomic<bool> cancel_ = false, done_ = false, ready_ = false, attached_ = false;
        std::atomic<bool> faulted_ = false; // The GUI side retired this document for a failure.
        QString error_;
        QString retirementError_; // GUI-thread only; worker owns error_.
        std::thread worker_; // GUI-owned handle; registry joins only after native exit proof.
    };
    struct HwpProcessBackend::BindingState
    {
        HwpNativeBinding token_;
        QPointer<HwpProcessBackend> host_;
        HWND hostWindow_ = nullptr, proxy_ = nullptr;
        std::shared_ptr<Work> work_;
        std::function<void()> start_; // Set until the worker is started.
        QDeadlineTimer startBy_;
        bool valid_ = true, retired_ = false, attached_ = false, geometryApplied_ = false;
    };
    class HwpProcessBackend::Registry final : public QObject
    {
    public:
        static Registry& Instance()
        {
            auto& Value = instance();
            if(!Value) Value = new Registry;
            return *Value;
        }
        static void ReleaseLifecycle()
        {
            auto& Value = instance();
            if(Value && Value->entries_.empty()) delete Value.data();
        }
        // Start creates the worker. It runs now, or when the helper of a closing document is free.
        std::shared_ptr<BindingState> Add(HwpProcessBackend* Host, const std::shared_ptr<Work>& Work, std::function<void()> Start)
        {
            if(shutdown_ || !parking_) return {};
            const auto HostWindow = reinterpret_cast<HWND>(Host->winId());
            auto Entry = std::make_shared<BindingState>();
            Entry->token_ = {++sequence_, 1}; Entry->host_ = Host;
            Work->native_ = Entry->token_;
            Entry->hostWindow_ = HostWindow; Entry->work_ = Work;
            // Launch only against a stable parking-owned proxy. The SDI can die
            // during startup without freeing/recycling the HWND sent to Start.
            // The parking thread owns the proxy: a starting or retiring helper never shares the
            // GUI thread's input queue (documentParkingThread.hpp).
            Entry->proxy_ = parkingThread_.CreateProxy(Host->width(), Host->height(), property_, reinterpret_cast<HANDLE>(Entry.get()));
            if(!Entry->proxy_) return {};
            Work->parent_ = reinterpret_cast<std::uintptr_t>(Entry->proxy_);
            Work->notify_ = [Wake = wake_] {
                std::lock_guard Lock(Wake->mutex_);
                if(Wake->registry_) QMetaObject::invokeMethod(Wake->registry_, [Registry = Wake->registry_] { Registry->collect(true); }, Qt::QueuedConnection);
            };
            Entry->start_ = std::move(Start); Entry->startBy_.setRemainingTime(ReuseWaitMs);
            entries_.push_back(Entry); timer_.start(); begin(Entry); return Entry;
        }
        bool Current(const std::shared_ptr<BindingState>& Entry, HwpNativeBinding Token) const
        {
            return Entry && Entry->valid_ && !Entry->retired_ && Entry->token_ == Token
                && Entry->host_ && Entry->hostWindow_ == reinterpret_cast<HWND>(Entry->host_->internalWinId())
                && owns(*Entry) && GetParent(Entry->proxy_) == (Entry->attached_ ? Entry->hostWindow_ : parking_);
        }
        void Invalidate(const std::shared_ptr<BindingState>& Entry)
        {
            if(!Entry || !Entry->valid_) return;
            Entry->valid_ = false; ++Entry->token_.generation_;
            signal(Entry->work_->cancel_, *Entry->work_);
            // This never changes the helper's immediate parent HWND. If external
            // destruction has already removed the proxy, do not touch its reuse.
            if(owns(*Entry)) { ShowWindow(Entry->proxy_, SW_HIDE); SetParent(Entry->proxy_, parking_); }
        }
        void Shutdown()
        {
            shutdown_ = true;
            for(const auto& Entry : entries_) Invalidate(Entry);
            DiscardIdle();
        }
        bool Drained() const { return entries_.empty() && !(shutdown_ && (idle_ || !retiring_.empty())); }
        std::uint32_t IdleHelper() const { return idle_ ? idle_->pid_ : 0; }
        // The Job retires on a worker. Its proxy stays until that is proved.
        void DiscardIdle()
        {
            if(!idle_) return;
            idleTimer_.stop(); idleExit_.reset();
            auto Helper = std::exchange(idle_, nullptr);
            retire(std::move(Helper->owner_), Helper->proxy_);
        }
        // One worker at a time may keep its helper; the others retire theirs.
        static bool Reserve() { return !reserved_.exchange(true); }
        static void Unreserve() { reserved_.store(false); }
        void Resize(const std::shared_ptr<BindingState>& Entry)
        {
            if(!Entry || !Entry->valid_ || !Entry->attached_) return;
            if(!Current(Entry, Entry->token_) || Entry->work_->cancel_.load()) { Invalidate(Entry); return; }
            RECT Host{}, Proxy{};
            if(!GetClientRect(Entry->hostWindow_, &Host) || !GetClientRect(Entry->proxy_, &Proxy)) {
                Invalidate(Entry); return;
            }
            // SetWindowPos dispatches native layout/paint messages even at rest.
            // Resize only on a real size change, including the first attachment.
            if(Entry->geometryApplied_ && Host.right == Proxy.right && Host.bottom == Proxy.bottom) return;
            if(!SetWindowPos(Entry->proxy_, nullptr, 0, 0, Host.right, Host.bottom, SWP_NOACTIVATE | SWP_NOZORDER)) {
                Invalidate(Entry); return;
            }
            Entry->geometryApplied_ = true;
            const auto& Snapshot = Entry->work_->snapshot_;
            const auto Child = reinterpret_cast<HWND>(Snapshot.childWindow_);
            DWORD Pid = 0; GetWindowThreadProcessId(Child, &Pid);
            if(Pid != Snapshot.processId_ || GetParent(Child) != Entry->proxy_) { Invalidate(Entry); return; }
            // Never synchronously enter the WebEngine/helper thread during a
            // host resize. Existing polling remains a fallback if posting fails.
            static const auto Message = RegisterWindowMessageW(WebSurfaceResizeMessage);
            if(Message) PostMessageW(Child, Message, 0, 0);
        }
        ~Registry() override
        {
            // QApplication::exit()/destruction without a drained event loop is a
            // caller contract violation. Never turn it into a successful ACK.
            Q_ASSERT(entries_.empty());
            { std::lock_guard Lock(wake_->mutex_); wake_->registry_ = nullptr; }
            // An idle helper holds no document: ending it here loses nothing.
            DiscardIdle();
            for(auto& Each : retiring_) { if(Each.worker_.joinable()) Each.worker_.join(); parkingThread_.DestroyProxy(Each.proxy_, property_); }
            parkingThread_.Stop();
        }
    protected:
        bool eventFilter(QObject* Object, QEvent* Event) override
        {
            if(Object == qApp && Event->type() == QEvent::Quit && (!entries_.empty() || idle_ || !retiring_.empty())) {
                quitPending_ = true; Shutdown(); Event->ignore(); return true;
            }
            return QObject::eventFilter(Object, Event);
        }
    private:
        static constexpr int ReuseWaitMs = 1000, IdleCheckMs = 5000;
        struct Wake { std::mutex mutex_; Registry* registry_ = nullptr; };
        // A started helper stays with the proxy it was started against: it checks that parent all its life.
        struct Helper
        {
            std::unique_ptr<DocumentWebProcess> owner_;
            HWND proxy_ = nullptr;
            QString root_;
            QByteArray pin_;
            std::uint32_t pid_ = 0;
            QDeadlineTimer until_;
        };
        struct Retiring
        {
            HWND proxy_ = nullptr;
            std::shared_ptr<std::atomic<bool>> done_;
            std::thread worker_;
        };
        static QPointer<Registry>& instance()
        {
            static QPointer<Registry> Value;
            return Value;
        }
        Registry() : QObject(qApp)
        {
            wake_->registry_ = this; Unreserve();
            parking_ = parkingThread_.Start();
            qApp->installEventFilter(this); timer_.setInterval(10);
            connect(&timer_, &QTimer::timeout, this, [this] { collect(false); });
            idleTimer_.setInterval(IdleCheckMs);
            connect(&idleTimer_, &QTimer::timeout, this, [this] { if(idle_ && (idle_->until_.hasExpired() || !healthy(*idle_))) DiscardIdle(); });
        }
        static bool owns(const BindingState& Entry)
        {
            return Entry.proxy_ && GetPropW(Entry.proxy_, property_) == reinterpret_cast<HANDLE>(const_cast<BindingState*>(&Entry));
        }
        static void signal(std::atomic<bool>& Flag, Work& Work)
        {
            { std::lock_guard Lock(Work.editorMutex_); Flag.store(true); }
            Work.wake_.notify_one();
        }
        bool healthy(const Helper& Idle) const
        {
            const auto Snapshot = Idle.owner_->Snapshot(); const auto Bytes = Idle.owner_->PrivateBytes();
            return Snapshot.running_ && Snapshot.authenticated_ && Bytes && Bytes <= IdleHelperBytes
                && GetPropW(Idle.proxy_, property_) == reinterpret_cast<HANDLE>(const_cast<Helper*>(&Idle))
                && GetParent(Idle.proxy_) == parking_;
        }
        void begin(const std::shared_ptr<BindingState>& Entry)
        {
            if(!Entry->start_) return;
            auto& Work = *Entry->work_;
            if(Work.cancel_.load()) { Entry->start_ = nullptr; Work.done_.store(true, std::memory_order_release); return; }
            if(idle_ && !Work.root_.isEmpty()) {
                if(idle_->root_ != Work.root_ || idle_->pin_ != Work.pin_ || !healthy(*idle_)) DiscardIdle();
                else {
                    idleTimer_.stop(); idleExit_.reset();
                    const auto Idle = std::exchange(idle_, nullptr); Unreserve();
                    parkingThread_.DestroyProxy(Entry->proxy_, property_);
                    Entry->proxy_ = Idle->proxy_; Work.owner_ = std::move(Idle->owner_);
                    SetPropW(Entry->proxy_, property_, reinterpret_cast<HANDLE>(Entry.get()));
                    Work.parent_ = reinterpret_cast<std::uintptr_t>(Entry->proxy_);
                }
            }
            // A document that is closing now leaves its helper in a moment. That is faster than a new one.
            if(!Work.owner_ && !Work.root_.isEmpty() && !Entry->startBy_.hasExpired()
                && std::ranges::any_of(entries_, [&](const auto& Other) {
                    const auto& Closing = *Other->work_;
                    // Done with an owner: its worker thread is about to end and the helper becomes idle then.
                    return Closing.root_ == Work.root_ && Closing.pin_ == Work.pin_ && Closing.cancel_.load()
                        && !Closing.faulted_.load() && (!Closing.done_.load(std::memory_order_acquire) || Closing.owner_); })) return;
            std::exchange(Entry->start_, nullptr)();
        }
        void keep(BindingState& Entry)
        {
            auto& Work = *Entry.work_;
            idle_ = std::make_unique<Helper>(Helper{std::move(Work.owner_), std::exchange(Entry.proxy_, nullptr),
                Work.root_, Work.pin_, Work.snapshot_.processId_, QDeadlineTimer(IdleHelperMs)});
            SetPropW(idle_->proxy_, property_, reinterpret_cast<HANDLE>(idle_.get()));
            const std::shared_ptr<void> Process(OpenProcess(SYNCHRONIZE, FALSE, idle_->pid_), [](void* Value) { if(Value) CloseHandle(Value); });
            if(!Process) { DiscardIdle(); return; }
            idleExit_.reset(new QWinEventNotifier(Process.get()));
            connect(idleExit_.get(), &QWinEventNotifier::activated, this, [this, Process] { DiscardIdle(); }, Qt::QueuedConnection);
            idleTimer_.start();
        }
        void retire(std::unique_ptr<DocumentWebProcess> Owner, HWND Proxy)
        {
            Unreserve();
            Retiring Out{Proxy, std::make_shared<std::atomic<bool>>(false), {}};
            const auto Shared = std::shared_ptr<DocumentWebProcess>(std::move(Owner));
            const auto Close = [Shared, Done = Out.done_] {
                while(!Shared->Close(5000)) std::this_thread::sleep_for(std::chrono::milliseconds(100));
                Done->store(true, std::memory_order_release);
            };
            try { Out.worker_ = std::thread(Close); }
            catch(const std::system_error&) { Close(); }
            retiring_.push_back(std::move(Out)); timer_.start();
        }
        void collect(bool Deliver)
        {
            // Signals of a document may delete it or run a nested loop: deliver after this pass.
            std::vector<QPointer<HwpProcessBackend>> Hosts;
            for(auto At = entries_.begin(); At != entries_.end();) {
                const auto Entry = *At;
                if(Deliver && Entry->host_) Hosts.push_back(Entry->host_);
                if(!Current(Entry, Entry->token_) || Entry->work_->cancel_.load()) Invalidate(Entry);
                if(Entry->valid_ && !Entry->attached_ && Entry->work_->ready_.load(std::memory_order_acquire)) {
                    const auto& Snapshot = Entry->work_->snapshot_;
                    const auto Child = reinterpret_cast<HWND>(Snapshot.childWindow_);
                    DWORD Pid = 0; GetWindowThreadProcessId(Child, &Pid);
                    if(!Snapshot.authenticated_ || Pid != Snapshot.processId_ || GetParent(Child) != Entry->proxy_
                        || !SetParent(Entry->proxy_, Entry->hostWindow_)) Invalidate(Entry);
                    else {
                        ShowWindow(Entry->proxy_, SW_SHOWNOACTIVATE);
                        Entry->attached_ = true; signal(Entry->work_->attached_, *Entry->work_);
                    }
                }
                Resize(Entry);
                if(!Entry->work_->done_.load(std::memory_order_acquire)) { ++At; continue; }
                auto& Worker = Entry->work_->worker_;
                if(Worker.joinable()) {
                    if(WaitForSingleObject(Worker.native_handle(), 0) != WAIT_OBJECT_0) {
                        QTimer::singleShot(1, this, [this] { collect(true); }); ++At; continue;
                    }
                    Worker.join(); // Already signalled: no live worker wait on the GUI.
                }
                if(Entry->valid_) { Entry->valid_ = false; ++Entry->token_.generation_; }
                if(Entry->work_->owner_) {
                    if(!shutdown_ && owns(*Entry) && GetParent(Entry->proxy_) == parking_) keep(*Entry);
                    else retire(std::move(Entry->work_->owner_), owns(*Entry) ? std::exchange(Entry->proxy_, nullptr) : nullptr);
                }
                if(owns(*Entry)) parkingThread_.DestroyProxy(Entry->proxy_, property_);
                Entry->proxy_ = nullptr; Entry->retired_ = true; At = entries_.erase(At);
            }
            for(const auto& Entry : entries_) begin(Entry);
            std::erase_if(retiring_, [this](Retiring& Each) {
                if(!Each.done_->load(std::memory_order_acquire)) return false;
                if(Each.worker_.joinable()) Each.worker_.join(); // Only its return is left.
                parkingThread_.DestroyProxy(Each.proxy_, property_); return true;
            });
            if(entries_.empty() && retiring_.empty()) {
                timer_.stop();
                if(quitPending_) { quitPending_ = false; QTimer::singleShot(0, qApp, &QCoreApplication::quit); }
            }
            for(const auto& Host : Hosts) if(Host) Host->collect();
        }
        static constexpr const wchar_t* property_ = L"HyperCommander.RhwpProxyOwner";
        inline static std::atomic<bool> reserved_{false};
        const std::shared_ptr<Wake> wake_ = std::make_shared<Wake>();
        DocumentParkingThread parkingThread_;
        HWND parking_ = nullptr;
        QTimer timer_, idleTimer_;
        std::vector<std::shared_ptr<BindingState>> entries_;
        std::vector<Retiring> retiring_;
        std::unique_ptr<Helper> idle_;
        std::unique_ptr<QWinEventNotifier> idleExit_;
        quint64 sequence_ = 0;
        bool shutdown_ = false, quitPending_ = false;
    };
    namespace
    {
        QString failure(const WebProcessError& Error)
        { return Error.code_ + (Error.childExitCode_ ? "-exit-" + QString::number(*Error.childExitCode_) : QString{}); }
        QString sourceFormat(const SourceIdentity& Source)
        { return QFileInfo(QString::fromUtf8(Source.entry_ ? Source.entry_->name_ : Source.localPath_)).suffix().toLower(); }
    }
    HwpProcessBackend::HwpProcessBackend(WebProcessRuntime Runtime, WebProcessLimits Limits, int LoadTimeoutMs, bool Editable)
        : runtime_(std::move(Runtime)), limits_(Limits), timer_(new QTimer(this)), loadTimeoutMs_(LoadTimeoutMs), editable_(Editable)
    {
        timer_->setInterval(10);
        if(!editable_)setFocusPolicy(Qt::StrongFocus);
        connect(timer_, &QTimer::timeout, this, &HwpProcessBackend::collect);
    }
    HwpProcessBackend::~HwpProcessBackend()
    {
        if(native_) Registry::Instance().Invalidate(native_);
        if(work_) work_->cancel_.store(true);
    }
    HwpNativeBinding HwpProcessBackend::NativeBinding() const { return native_ ? native_->token_ : HwpNativeBinding{}; }
    bool HwpProcessBackend::IsCurrentBinding(HwpNativeBinding Binding) const { return Registry::Instance().Current(native_, Binding); }
    void HwpProcessBackend::InvalidateBinding(HwpNativeBinding Binding)
    {
        if(IsCurrentBinding(Binding)) Registry::Instance().Invalidate(native_);
    }
    void HwpProcessBackend::InitializeLifecycle() { Registry::Instance(); }
    void HwpProcessBackend::ReleaseLifecycle() { Registry::ReleaseLifecycle(); }
    void HwpProcessBackend::RequestShutdown() { Registry::Instance().Shutdown(); }
    bool HwpProcessBackend::IsDrained() { return Registry::Instance().Drained(); }
    std::uint32_t HwpProcessBackend::IdleHelper() { return Registry::Instance().IdleHelper(); }
    void HwpProcessBackend::DiscardIdleHelper() { Registry::Instance().DiscardIdle(); }
    bool HwpProcessBackend::event(QEvent* Event)
    {
        if(native_ && (Event->type() == QEvent::ParentAboutToChange || Event->type() == QEvent::WinIdChange))
            Registry::Instance().Invalidate(native_);
        const auto Result = HwpSdiBackend::event(Event);
        if(native_ && Event->type() == QEvent::Resize) Registry::Instance().Resize(native_);
        return Result;
    }
    void HwpProcessBackend::Load(quint64 Binding, DocumentOperationTicket Ticket, SourceIdentity Source)
    {
        if(bound_) return;
        bound_ = true; binding_ = Binding;
        work_ = std::make_shared<Work>(); work_->ticket_ = std::move(Ticket); work_->source_ = std::move(Source);
        work_->timeoutMs_ = loadTimeoutMs_; work_->editable_ = editable_;
        work_->compactPreview_ = !editable_ && property("hc.compactPreview").toBool();
        if(runtime_.approvedInventorySha256_) {
            const auto Engine = IsOfficeDocumentFormat(sourceFormat(work_->source_)) ? QStringLiteral("office") : QStringLiteral("hwp");
            runtime_.engine_ = editable_ ? Engine + "-edit" : Engine;
            // Editing never shares a helper: its limits, unsaved changes and recovery state belong to one document.
            if(!editable_ && !limits_.processes_ && !limits_.memoryBytes_) {
                work_->root_ = runtime_.root_; work_->pin_ = *runtime_.approvedInventorySha256_; work_->engine_ = Engine;
            }
        }
        native_ = Registry::Instance().Add(this, work_, [State = work_, Runtime = runtime_, Limits = limits_] {
            try {
                if(startup::Enabled()) startup::Data().SetBinding({{"documentId",QString::fromStdString(State->ticket_.documentId_)},
                    {"generation",QString::number(State->ticket_.generation_)},{"token",QString::number(State->ticket_.token_)},
                    {"bindingOwner",QString::number(State->native_.owner_)},{"bindingGeneration",QString::number(State->native_.generation_)},
                    {"epoch",QString::number(State->native_.owner_)}});
                State->worker_ = std::thread([State, Runtime, Limits] { run(State, Runtime, Limits); });
            } catch(const std::system_error&) {
                State->error_ = "rhwp-worker-start"; State->done_.store(true, std::memory_order_release);
            }
        });
        if(!native_) { work_->error_ = "rhwp-native-binding-unavailable"; work_->done_.store(true, std::memory_order_release); }
        timer_->start();
    }
    bool HwpProcessBackend::OwnsLoad(quint64 Binding, const DocumentOperationTicket& Ticket, HwpNativeBinding Native) const
    {
        return bound_ && Binding == binding_ && work_ && Ticket == work_->ticket_
            && IsCurrentBinding(Native) && !work_->done_.load(std::memory_order_acquire);
    }
    bool HwpProcessBackend::RequestRetirement(quint64 Binding, const DocumentOperationTicket& Ticket,
        HwpNativeBinding Native, const QString& FailureCode)
    {
        if(!OwnsLoad(Binding, Ticket, Native)) return false;
        if(!FailureCode.isEmpty() && FailureCode != "rhwp-load-timeout"
            && FailureCode != "rhwp-native-load" && FailureCode != "rhwp-renderer-load") return false;
        work_->retirementError_ = FailureCode;
        if(!FailureCode.isEmpty()) work_->faulted_.store(true);
        Registry::Instance().Invalidate(native_);
        return true;
    }
    void HwpProcessBackend::Cancel(quint64 Binding, DocumentOperationTicket Ticket)
    {
        if(bound_ && Binding == binding_ && work_ && Ticket == work_->ticket_) {
            work_->cancel_.store(true); Registry::Instance().Invalidate(native_);
        }
    }
    void HwpProcessBackend::Stop(quint64 Binding)
    {
        if(!bound_) {
            bound_ = true; binding_ = Binding;
            QTimer::singleShot(0, this, [this, Binding] { emit Stopped(Binding); });
        } else if(Binding == binding_ && work_) {
            work_->cancel_.store(true); Registry::Instance().Invalidate(native_);
        }
    }
    void HwpProcessBackend::keyPressEvent(QKeyEvent* Event)
    {
        const auto Modifiers=Event->modifiers() & ~Qt::KeypadModifier;
        const bool SheetKey = work_ && work_->compactPreview_ && Modifiers == Qt::ControlModifier
            && (Event->key() == Qt::Key_PageUp || Event->key() == Qt::Key_PageDown);
        if(!editable_ && (Modifiers==Qt::NoModifier || SheetKey
            || (Modifiers==Qt::ControlModifier && (Event->key()==Qt::Key_Home || Event->key()==Qt::Key_End)))
            && QList<int>{Qt::Key_Home,Qt::Key_End,Qt::Key_PageUp,Qt::Key_PageDown,
                Qt::Key_Up,Qt::Key_Down,Qt::Key_Left,Qt::Key_Right}.contains(Event->key())
            && work_ && loadReported_ && IsCurrentBinding(work_->native_)
            && !work_->cancel_.load() && !work_->done_.load()) {
            std::lock_guard Lock(work_->editorMutex_);
            const auto Key = QKeyCombination(SheetKey ? Qt::ControlModifier : Qt::NoModifier, Qt::Key(Event->key()));
            work_->navigation_.push_back(QKeySequence(Key).toString(QKeySequence::PortableText));
            work_->wake_.notify_one();
            Event->accept();return;
        }
        HwpSdiBackend::keyPressEvent(Event);
    }
    void HwpProcessBackend::FocusInput()
    {
        if(!editable_ || !work_ || !loadReported_ || !IsCurrentBinding(work_->native_)
            || work_->cancel_.load() || work_->done_.load())return;
        std::lock_guard Lock(work_->editorMutex_);work_->focusRequested_=true;
        work_->wake_.notify_one();
    }
    bool HwpProcessBackend::EditorCommand(const QJsonObject& Request)
    {
        if ((!editable_ && !Request["type"].toString().startsWith("DocumentPrint")) || !work_ || !loadReported_ || !IsCurrentBinding(work_->native_)
            || work_->cancel_.load() || work_->done_.load()) return false;
        const auto Type = Request["type"].toString();
        if (Type != "DocumentPrint" && Type != "DocumentPrintCancel" && Type != "DocumentEditorExport" && Type != "DocumentEditorSaved" && Type != "DocumentEditorDiscard" && Type != "DocumentEditorSynchronize" && Type != "DocumentEditorResume") return false;
        std::lock_guard Lock(work_->editorMutex_);
        if (!work_->command_.isEmpty()) return false;
        work_->command_ = Request;
        work_->wake_.notify_one();
        return true;
    }
    bool HwpProcessBackend::checkRuntime(DocumentWebProcess& Owner, quint32 TimeoutMs, WebProcessError& Error, QString& Code)
    {
        QByteArray Reply;
        if(!Owner.Exchange(R"({"type":"RuntimeStatus","version":1})", Reply, TimeoutMs, Error)) { Code = failure(Error); return false; }
        QJsonParseError Parse;
        const auto Json = QJsonDocument::fromJson(Reply, &Parse);
        const auto Status = Json.object();
        if(Reply.size() > 4096 || Parse.error != QJsonParseError::NoError || !Json.isObject()
            || Status.value("type") != QJsonValue("RuntimeStatus")
            || Status.value("version") != QJsonValue(1)
            || Status.value("transportReady") != QJsonValue(true)
            || !Status.value("packageApproved").isBool()
            || !Status.value("packageError").isString()
            // A page can be loaded before the document. It must not have been given one.
            || Status.value("documentStarted") != QJsonValue(false)
            || !Status.value("documentCommands").isBool()
            || !Status.value("inputTransfer").isBool()) Code = "rhwp-runtime-status";
        else if(!Status.value("packageApproved").toBool()) Code = "rhwp-package-not-approved";
        else if(Status.value("documentCommands") != QJsonValue(true) || Status.value("inputTransfer") != QJsonValue(true))
            Code = "rhwp-document-bridge-unavailable";
        else return true;
        return false;
    }
    bool HwpProcessBackend::recycle(Work& State, DocumentWebProcess& Owner, bool Used)
    {
        // Only a document the user left keeps its helper; every failure ends the process with it.
        if(State.root_.isEmpty() || !State.cancel_.load() || State.faulted_.load()
            || (!State.error_.isEmpty() && State.error_ != "rhwp-input-cancelled") || !Registry::Reserve()) return false;
        if(!Used) return true;
        QByteArray Reply; WebProcessError Error;
        const QJsonObject Request{{"version", 1}, {"type", "DocumentRecycle"}, {"engine", State.engine_}};
        if(Owner.Exchange(QJsonDocument(Request).toJson(QJsonDocument::Compact), Reply, 2000, Error)
            && QJsonDocument::fromJson(Reply).object() == QJsonObject{{"version", 1}, {"type", "DocumentRecycled"}}) return true;
        Registry::Unreserve(); return false;
    }
    void HwpProcessBackend::run(const std::shared_ptr<Work>& State, WebProcessRuntime Runtime, WebProcessLimits Limits)
    {
        WebProcessError Error;
        // Usable: a checked helper of the approved runtime. Used: it was sent something of this document.
        bool Usable = false, Used = false;
        std::unique_ptr<DocumentWebProcess> Pending;
        if(State->timeoutMs_ < 1 || State->timeoutMs_ > 120000) {
            State->error_ = "rhwp-load-timeout-policy";
            Pending = std::move(State->owner_);
        }
        QDeadlineTimer Deadline(State->timeoutMs_, Qt::PreciseTimer);
        const auto Active = [&] {
            if(State->cancel_.load()) return false;
            if(!State->documentReady_.load() && Deadline.hasExpired()) {
                State->error_ = "rhwp-load-timeout"; return false;
            }
            return true;
        };
        const auto Budget = [&] {
            return State->documentReady_.load() ? quint32{3000}
                : static_cast<quint32>(qBound<qint64>(qint64{1}, Deadline.remainingTime(), qint64{3000}));
        };
        if(State->error_.isEmpty() && (State->owner_ || Active())) {
            auto Owner = std::move(State->owner_);
            // An idle helper can have failed since its last check. The document then starts its own.
            QString Unusable;
            if(Owner && !(Usable = checkRuntime(*Owner, Budget(), Error, Unusable))) {
                while(!Owner->Close(100)) std::this_thread::sleep_for(std::chrono::milliseconds(100));
                Owner.reset(); Error = {};
            }
            Limits.startupMs_ = qMin(Limits.startupMs_, static_cast<quint32>(qMax<qint64>(1, Deadline.remainingTime())));
            if(!Owner && Active()) Owner = DocumentWebProcess::Start(Runtime, Limits, State->parent_, Error, &Pending, [&] { return !Active(); });
            if(!Owner) {
                if(State->error_.isEmpty()) State->error_ = failure(Error);
            }
            else {
                State->snapshot_ = Owner->Snapshot();
                State->ready_.store(true, std::memory_order_release); State->notify_();
                // Checked even when the user has already left the document: the next one can use the helper.
                if(!Usable) Usable = checkRuntime(*Owner, Budget(), Error, State->error_);
                if(Usable) {
                    startup::Scope Attach("editor.attachWait");
                    {
                        std::unique_lock Lock(State->editorMutex_);
                        while(Active() && !State->attached_.load(std::memory_order_acquire))
                            State->wake_.wait_for(Lock, std::chrono::milliseconds(100));
                    }
                    Attach.End();
                    if(Active()) {
                        QByteArray Reply;
                        {
                            // The GUI registry has authenticated/attached this immutable
                            // owner binding; any subsequent invalidation sets cancel_.
                            const auto Format = sourceFormat(State->source_);
                            if(Active()) State->input_ = HwpAdmittedInput::Read(State->ticket_, State->source_,
                                State->native_.owner_, State->native_.generation_, State->native_.owner_, Format, State->error_);
                            Used = bool(State->input_);
                            if(State->input_ && Active() && State->input_->Send(*Owner,
                                [&] { return State->cancel_.load(); }, State->error_,
                                static_cast<int>(qMax<qint64>(1, Deadline.remainingTime()))) && Active()) {
                                const auto Identity = State->input_->Identity();
                                const bool Compact = State->compactPreview_ && IsOfficeDocumentFormat(Format);
                                bool Started = false, Parsed = false;
                                int TraceAttempts = 0;
                                startup::Data().Begin("editor.documentStart");
                                while(Active()) {
                                    QJsonObject Request{{"version", 1}, {"identity", Identity},
                                        {"type", Started ? "DocumentStatus" : State->editable_ ? "DocumentStartEdit" : "DocumentStart"}};
                                    if (!Started && Compact) Request["compactPreview"] = true;
                                    if(!Owner->Exchange(QJsonDocument(Request).toJson(QJsonDocument::Compact), Reply, Budget(), Error)) {
                                        State->error_ = failure(Error); break;
                                    }
                                    if(!Active()) break;
                                    QJsonParseError StatusParse;
                                    const auto Document = QJsonDocument::fromJson(Reply, &StatusParse);
                                    const auto Result = Document.object();
                                    const bool HasPosition = Result.contains("officePosition");
                                    State->error_ = "rhwp-document-status";
                                    if(Reply.size() > 4096 || StatusParse.error != QJsonParseError::NoError || !Document.isObject()
                                        || Result.size() != (State->editable_ || HasPosition ? 6 : 5) || Result["version"] != QJsonValue(1)
                                        || Result["type"] != QJsonValue("DocumentStatus") || Result["identity"] != QJsonValue(Identity)
                                        || !Result["error"].isString() || !Result["state"].isString()) break;
                                    const auto Stage = Result["state"].toString();
                                    if (HasPosition) {
                                        const auto Position = Result["officePosition"].toObject();
                                        if (!Compact || Stage != "ready" || !IsOfficePosition(Position)) break;
                                        std::lock_guard Lock(State->editorMutex_);
                                        State->officePosition_ = Position;
                                    }
                                    if(Stage == "failed") {
                                        const auto Code = Result["error"].toString();
                                        State->error_ = Code == "rhwp-load-timeout" || Code == "rhwp-renderer-surface"
                                            || Code == "rhwp-native-load" ? Code : QString("rhwp-renderer-load");
                                        break;
                                    }
                                    if(!Result["error"].toString().isEmpty()
                                        || (Stage != "loading" && Stage != "parsed" && Stage != "ready")
                                        || (Parsed && Stage == "loading")
                                        || (State->documentReady_.load() && Stage != "ready")) break;
                                    Parsed = Parsed || Stage == "parsed";
                                    State->error_.clear();
                                    if(!Started) {startup::Data().EndNamed("editor.documentStart");startup::Data().Begin("editor.documentWait");}
                                    Started = true;
                                    if(Stage == "ready" && !State->documentReady_.load()) {
                                        // Read-only snapshot identity is generated natively,
                                        // not accepted as a revision/savepoint from renderer JSON.
                                        { std::lock_guard Lock(State->editorMutex_);
                                          State->model_ = {State->native_.owner_, 0, State->source_.inputSha256_}; }
                                        startup::Data().EndNamed("editor.documentWait");
                                        startup::Data().Begin("editor.publishReady");
                                        State->documentReady_.store(true, std::memory_order_release); State->notify_();
                                    }
                                    if (State->documentReady_.load()) {
                                        const auto ApplyEditor = [&](const QJsonObject& Editor) {
                                        bool ValidSequence = false;
                                        const auto SequenceText = Editor["sequence"].toString();
                                        const auto Sequence = SequenceText.toULongLong(&ValidSequence);
                                        const auto Savepoint = Editor["savepoint"].toString();
                                        const auto Binding = Editor["binding"].toObject();
                                        if (Editor["version"] != QJsonValue(1) || !ValidSequence
                                            || QString::number(Sequence) != SequenceText || Savepoint.isEmpty() || Savepoint.size() > 128
                                            || Binding["documentId"] != Identity["documentId"] || Binding["generation"] != Identity["generation"]
                                            || Binding["bindingOwner"] != Identity["bindingOwner"] || Binding["bindingGeneration"] != Identity["bindingGeneration"]
                                            || Binding["epoch"] != Identity["epoch"]) { State->error_ = "rhwp-editor-state"; return false; }
                                        std::lock_guard Lock(State->editorMutex_);
                                        if (Sequence < State->model_.changeSequence_) { State->error_ = "rhwp-editor-sequence"; return false; }
                                        State->model_ = {State->native_.owner_, Sequence, Savepoint.toStdString()};
                                        return true;
                                        };
                                        if (State->editable_ && !ApplyEditor(Result["editor"].toObject())) break;
                                        QJsonObject EditorRequest;
                                        bool CanPoll = false;
                                        {
                                            std::lock_guard Lock(State->editorMutex_);
                                            CanPoll = State->reply_.isEmpty();
                                            if (CanPoll) {
                                                State->drainMessages_ = false;
                                                EditorRequest = std::exchange(State->command_, {});
                                                if(EditorRequest.isEmpty() && std::exchange(State->focusRequested_,false))EditorRequest={{"type","DocumentFocus"}};
                                                if(EditorRequest.isEmpty() && !State->navigation_.empty()) {
                                                    EditorRequest={{"type","DocumentNavigate"},{"key",State->navigation_.front()}};
                                                    State->navigation_.pop_front();
                                                }
                                            }
                                        }
                                        if (CanPoll) {
                                            if (EditorRequest.isEmpty()) EditorRequest["type"] = State->editable_ ? "DocumentEditorPoll" : "DocumentPrintPoll";
                                            const auto Action = EditorRequest["type"].toString();
                                            EditorRequest["version"] = 1; EditorRequest["identity"] = Identity;
                                            if (!Owner->Exchange(QJsonDocument(EditorRequest).toJson(QJsonDocument::Compact), Reply, Budget(), Error)) {
                                                State->error_ = failure(Error); break;
                                            }
                                            QJsonParseError EditorParse; const auto Response = QJsonDocument::fromJson(Reply, &EditorParse);
                                            if (EditorParse.error != QJsonParseError::NoError || !Response.isObject() || Reply.size() > 300 * 1024) {
                                                State->error_ = "rhwp-editor-reply"; break;
                                            }
                                            auto Out = Response.object(); Out["requestType"] = Action;
                                            // Poll can observe a newer edit than the preceding status.
                                            // Publish it before delivering a save action or export reply.
                                            if (Out["editor"].isObject() && !ApplyEditor(Out["editor"].toObject())) break;
                                            { std::lock_guard Lock(State->editorMutex_); State->reply_ = std::move(Out); }
                                            State->notify_();
                                        }
                                    }
                                        // Opt-in diagnostics only, after readiness publication. Bounded
                                        // memory export preserves the helper's existing hard Job retirement.
                                        if(State->documentReady_.load() && startup::Enabled() && TraceAttempts < 5) {
                                            ++TraceAttempts; QByteArray TraceReply; WebProcessError TraceError;
                                            if(Owner->Exchange(R"({"type":"RuntimeStartupTrace","version":1})",TraceReply,3000,TraceError)
                                                && TraceReply.size() <= 64*1024) {
                                                auto Trace = QJsonDocument::fromJson(TraceReply).object();
                                                if(Trace["schemaVersion"]==1 && Trace["runId"]==qEnvironmentVariable("HC_RHWP_STARTUP_TRACE_ID")
                                                    && Trace["pid"].toInteger()==State->snapshot_.processId_
                                                    && Trace["binding"]==QJsonValue(Identity) && Trace["rendererReceived"]==true) {
                                                    Trace["collectorPid"]=double(QCoreApplication::applicationPid());Trace["collectionAck"]=true;
                                                    if(!startup::Write(Trace,"helper",State->snapshot_.processId_)) startup::Data().MissingHelper("trace-output-write-failed");
                                                    TraceAttempts=5;
                                                }
                                            }
                                        }
                                    // Never queue another request behind an undelivered reply.
                                    // Wake immediately for navigation and save commands; idle health
                                    // polls stay infrequent after the first frame has been published.
                                    std::unique_lock Lock(State->editorMutex_);
                                    State->wake_.wait_for(Lock, std::chrono::milliseconds(
                                        State->documentReady_.load() ? 100 : 16), [&] {
                                        return State->cancel_.load() || (State->reply_.isEmpty()
                                            && (State->drainMessages_ || !State->command_.isEmpty() || State->focusRequested_ || !State->navigation_.empty()));
                                    });
                                }
                            }
                        }
                    }
                }
                if(Usable && recycle(*State, *Owner, Used)) State->owner_ = std::move(Owner);
                else Pending = std::move(Owner);
            }
        }
        if(startup::Enabled()&&!State->documentReady_.load())
            startup::Data().MissingHelper(State->cancel_.load()?"cancelled-before-ready":State->error_);
        // Even failed startup can retain an unconfirmed process tree. Never
        // translate a timeout into Cancelled/Stopped or release the input lease.
        while(Pending && !Pending->Close(100))
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        Pending.reset(); State->input_.reset();
        State->done_.store(true, std::memory_order_release); State->notify_();
    }
    void HwpProcessBackend::collect()
    {
        if(!work_) return;
        if(!loadReported_ && work_->documentReady_.load(std::memory_order_acquire)
            && !work_->cancel_.load() && !work_->done_.load(std::memory_order_acquire)
            && IsCurrentBinding(work_->native_)) {
            loadReported_ = true;
            ExternalModelRevision Model;
            { std::lock_guard Lock(work_->editorMutex_); Model = work_->model_; }
            reportedSequence_ = 0;
            // Initial load establishes the admitted byte baseline. Mutations
            // observed during delivery are published separately on the next tick.
            emit Loaded(binding_, work_->ticket_, ExternalModelRevision{Model.epoch_, 0, work_->source_.inputSha256_});
            // Direct observers may delete us or drain work_ in a nested loop.
            return;
        }
        if (loadReported_ && !work_->done_.load() && !work_->cancel_.load()
            && IsCurrentBinding(work_->native_)) {
            if (work_->compactPreview_) {
                QJsonObject Position;
                { std::lock_guard Lock(work_->editorMutex_); Position = work_->officePosition_; }
                if (Position != reportedPosition_) {
                    reportedPosition_ = Position;
                    emit OfficePositionChanged(binding_, Position);
                    return;
                }
            }
            ExternalModelRevision Model; QJsonObject Reply;
            {
                std::lock_guard Lock(work_->editorMutex_);
                Model = work_->model_;
                Reply = std::exchange(work_->reply_, {});
                // Continue an active export without paying an idle poll per chunk.
                if (Reply.contains("message") || Reply.contains("printMessage")) work_->drainMessages_ = true;
            }
            const QPointer<HwpProcessBackend> Guard(this);
            if (!Reply.isEmpty()) work_->wake_.notify_one();
            if (Model.changeSequence_ > reportedSequence_) {
                reportedSequence_ = Model.changeSequence_; emit ModelChanged(binding_, Model);
                if (!Guard) return;
            }
            if (!Reply.isEmpty()) { emit EditorReply(binding_, std::move(Reply)); return; }
        }
        if(!work_->done_.load(std::memory_order_acquire) || (native_ && !native_->retired_)) return;
        timer_->stop();
        const auto Work = std::move(work_); native_.reset();
        const auto Binding = binding_;
        QPointer<HwpProcessBackend> Guard(this);
        if(!loadReported_) {
            if(Work->cancel_.load() && Work->retirementError_.isEmpty()) emit Cancelled(Binding, Work->ticket_);
            else emit Loaded(Binding, Work->ticket_, storage::Error{storage::ErrorCategory::InvalidRequest,
                !Work->retirementError_.isEmpty() ? Work->retirementError_.toStdString()
                    : Work->error_.isEmpty() ? "rhwp-document-bridge-unavailable" : Work->error_.toStdString()});
        }
        if(Guard) emit Stopped(Binding);
    }
}
