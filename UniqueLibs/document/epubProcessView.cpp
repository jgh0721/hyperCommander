#include "stdafx.h"
#include "epubProcessView.hpp"
#include "documentParkingThread.hpp"
#include "documentFocusRestore.hpp"
#include "UniqueLibs/ProductDefaults_Edit.hpp"
#include "commonLibs/document/epub/epubAppearance.hpp"
#include "UniqueLibs/settings/appSettings.hpp"
#include "UniqueLibs/settings/unifiedConfig.hpp"

/// Internal libraries
#include "commonLibs/document/epub/epubPackage.hpp"
#include "commonLibs/document/epub/epubInputSender.hpp"
#include "commonLibs/document/epub/epubScrollRequest.hpp"

/// Platform/framework headers
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <QApplication>
#include "../../commonLibs/Qt/sha256.hpp"
#include <QDeadlineTimer>
#include <QEvent>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QPointer>
#include <QTimer>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <system_error>
#include <thread>
#include <optional>
#include <vector>

namespace hc::document
{
    struct EpubProcessView::Work
    {
        QByteArray bytes_;
        qint64 generation_ = 1;
        NativeBinding native_;
        std::uintptr_t parent_ = 0;
        WebProcessSnapshot snapshot_;
        std::atomic<bool> cancel_ = false, done_ = false, ready_ = false, attached_ = false;
        std::function<void()> notify_; // Wakes the GUI-side collection from the worker.
        std::atomic<bool> focusRequested_ = false;
        // Ctrl+Q preview window: the reader activates itself when focused, so a request is sent only while
        // the keyboard is already inside that window (the user entered the preview).
        std::atomic<std::uintptr_t> previewShell_ = 0;
        // The view's GUI thread, and the reader thread joined to its input for an entered preview (worker only).
        DWORD ownerThread_ = 0, attachedReader_ = 0;
        mutable std::mutex mutex_;
        std::condition_variable wake_;
        QJsonObject state_{{"status", "opening"}};
        QJsonObject metrics_;
        QJsonObject appearance_;
        QString settingsPath_, globalSettingsPath_;
        bool initiallyInteractive_=true,sourceLines_=false;
        std::deque<QJsonObject> settingsRequests_;
        std::optional<QJsonObject> sourceScroll_;
        QJsonObject settingsResult_;
        // Editing previews: a new export opened in the same helper (EpubProcessView::Reload).
        struct ReloadRequest { QByteArray bytes_; QJsonObject position_; qint64 serial_ = 0; };
        std::optional<ReloadRequest> reload_;
        qint64 reloadSerial_ = 0;
        QJsonObject reloadState_;
        void Metrics(QJsonObject Value) { std::lock_guard Lock(mutex_); metrics_ = std::move(Value); }
        std::thread worker_;
        void Update(QJsonObject Value) { std::lock_guard Lock(mutex_); state_ = std::move(Value); }
    };
    struct EpubProcessView::BindingState
    {
        NativeBinding token_;
        QPointer<EpubProcessView> host_;
        HWND hostWindow_ = nullptr, proxy_ = nullptr;
        std::shared_ptr<Work> work_;
        bool valid_ = true, retired_ = false, attached_ = false, geometryApplied_ = false;
    };
    namespace
    {
        // Settings file -> the bindings a workspace applied from it.
        std::optional<std::pair<QString, QJsonObject>>& DefaultBindings() { static std::optional<std::pair<QString, QJsonObject>> Value; return Value; }
    }
    class EpubProcessView::Registry final : public QObject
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
            if(Value && Value->Drained()) delete Value.data();
        }
        std::shared_ptr<BindingState> Add(EpubProcessView* Host, const std::shared_ptr<Work>& Work)
        {
            if(shutdown_ || !parking_) return {};
            const auto HostWindow = reinterpret_cast<HWND>(Host->winId());
            auto Entry = std::make_shared<BindingState>();
            Entry->token_ = {++sequence_, 1}; Entry->host_ = Host;
            Work->native_ = Entry->token_;
            Entry->hostWindow_ = HostWindow; Entry->work_ = Work;
            // Launch only against a stable parking-owned proxy. The view can die
            // during startup without freeing/recycling the HWND sent to Start.
            Entry->proxy_ = parkingThread_.CreateProxy(Host->width(), Host->height(), property_, reinterpret_cast<HANDLE>(Entry.get()));
            if(!Entry->proxy_) return {};
            Work->parent_ = reinterpret_cast<std::uintptr_t>(Entry->proxy_);
            Work->notify_ = [Wake = wake_] {
                std::lock_guard Lock(Wake->mutex_);
                if(Wake->registry_) QMetaObject::invokeMethod(Wake->registry_, [Registry = Wake->registry_] { Registry->collect(); Registry->deliver(); }, Qt::QueuedConnection);
            };
            entries_.push_back(Entry); timer_.start(); return Entry;
        }
        bool Current(const std::shared_ptr<BindingState>& Entry, NativeBinding Token) const
        {
            return Entry && Entry->valid_ && !Entry->retired_ && Entry->token_ == Token
                && Entry->host_ && Entry->hostWindow_ == reinterpret_cast<HWND>(Entry->host_->internalWinId())
                && owns(*Entry) && GetParent(Entry->proxy_) == (Entry->attached_ ? Entry->hostWindow_ : parking_);
        }
        void Invalidate(const std::shared_ptr<BindingState>& Entry)
        {
            if(!Entry || !Entry->valid_) return;
            Entry->valid_ = false; ++Entry->token_.generation_; Entry->work_->cancel_.store(true);
            Entry->work_->wake_.notify_all();
            // This never changes the helper's immediate parent HWND. If external
            // destruction has already removed the proxy, do not touch its reuse.
            if(owns(*Entry)) { ShowWindow(Entry->proxy_, SW_HIDE); SetParent(Entry->proxy_, parking_); }
        }
        void Shutdown()
        {
            shutdown_ = true;
            for(const auto& Entry : entries_) Invalidate(Entry);
        }
        bool Drained() const { return entries_.empty(); }
        void Resize(const std::shared_ptr<BindingState>& Entry)
        {
            RECT Host{}, Proxy{};
            if(!GetClientRect(Entry->hostWindow_, &Host) || !GetClientRect(Entry->proxy_, &Proxy)) { Invalidate(Entry); return; }
            // SetWindowPos dispatches native layout/paint messages even at rest, and an attached
            // proxy shares the GUI thread's input queue. Apply only a real size change, including
            // the first attachment.
            if(Entry->geometryApplied_ && Host.right == Proxy.right && Host.bottom == Proxy.bottom) return;
            if(!SetWindowPos(Entry->proxy_, nullptr, 0, 0, Host.right, Host.bottom, SWP_NOACTIVATE | SWP_NOZORDER)) { Invalidate(Entry); return; }
            Entry->geometryApplied_ = true;
            const auto& Snapshot = Entry->work_->snapshot_;
            const auto Child = reinterpret_cast<HWND>(Snapshot.childWindow_);
            DWORD Pid = 0; GetWindowThreadProcessId(Child, &Pid);
            if(Pid != Snapshot.processId_ || GetParent(Child) != Entry->proxy_) { Invalidate(Entry); return; }
            // Never enter the helper's GUI thread synchronously: it fits its surface to the proxy
            // when this arrives. Its 100 ms parent poll stays the fallback.
            static const auto Message = RegisterWindowMessageW(WebSurfaceResizeMessage);
            if(Message) PostMessageW(Child, Message, 0, 0);
        }
        ~Registry() override
        {
            // QApplication::exit()/destruction without a drained event loop is a
            // caller contract violation. Never turn it into a successful ACK.
            Q_ASSERT(entries_.empty());
            { std::lock_guard Lock(wake_->mutex_); wake_->registry_ = nullptr; }
            parkingThread_.Stop();
        }
    protected:
        bool eventFilter(QObject* Object, QEvent* Event) override
        {
            if(Object == qApp && Event->type() == QEvent::Quit && !Drained()) {
                quitPending_ = true; Shutdown(); Event->ignore(); return true;
            }
            return QObject::eventFilter(Object, Event);
        }
    private:
        static QPointer<Registry>& instance()
        {
            static QPointer<Registry> Value;
            return Value;
        }
        Registry() : QObject(qApp)
        {
            wake_->registry_ = this;
            parking_ = parkingThread_.Start();
            qApp->installEventFilter(this); timer_.setInterval(10);
            connect(&timer_, &QTimer::timeout, this, [this] { collect(); });
        }
        static bool owns(const BindingState& Entry)
        {
            return Entry.proxy_ && GetPropW(Entry.proxy_, property_) == reinterpret_cast<HANDLE>(const_cast<BindingState*>(&Entry));
        }
        void deliver()
        {
            // Signals of a view may delete it or run a nested loop.
            std::vector<QPointer<EpubProcessView>> Hosts;
            for(const auto& Entry : entries_) if(Entry->host_) Hosts.push_back(Entry->host_);
            for(const auto& Host : Hosts) if(Host) Host->collect();
        }
        void collect()
        {
            for(auto At = entries_.begin(); At != entries_.end();) {
                const auto Entry = *At;
                if(!Current(Entry, Entry->token_) || Entry->work_->cancel_.load()) Invalidate(Entry);
                if(Entry->valid_ && !Entry->attached_ && Entry->work_->ready_.load(std::memory_order_acquire)) {
                    const auto& Snapshot = Entry->work_->snapshot_;
                    const auto Child = reinterpret_cast<HWND>(Snapshot.childWindow_);
                    DWORD Pid = 0; GetWindowThreadProcessId(Child, &Pid);
                    if(!Snapshot.authenticated_ || Pid != Snapshot.processId_ || GetParent(Child) != Entry->proxy_
                        || !SetParent(Entry->proxy_, Entry->hostWindow_)) Invalidate(Entry);
                    else {
                        ShowWindow(Entry->proxy_, SW_SHOWNOACTIVATE);
                        Entry->attached_ = true;
                        { std::lock_guard Lock(Entry->work_->mutex_); Entry->work_->attached_.store(true, std::memory_order_release); }
                        Entry->work_->wake_.notify_all();
                    }
                }
                if(Entry->valid_ && Entry->attached_) Resize(Entry);
                if(!Entry->work_->done_.load(std::memory_order_acquire)) { ++At; continue; }
                auto& Worker = Entry->work_->worker_;
                if(Worker.joinable()) {
                    if(WaitForSingleObject(Worker.native_handle(), 0) != WAIT_OBJECT_0) { ++At; continue; }
                    Worker.join(); // Already signalled: no live worker wait on the GUI.
                }
                if(Entry->valid_) { Entry->valid_ = false; ++Entry->token_.generation_; }
                if(owns(*Entry)) parkingThread_.DestroyProxy(Entry->proxy_, property_);
                Entry->proxy_ = nullptr; Entry->retired_ = true; At = entries_.erase(At);
            }
            if(entries_.empty()) {
                timer_.stop();
                if(quitPending_) { quitPending_ = false; QTimer::singleShot(0, qApp, &QCoreApplication::quit); }
            }
        }
        static constexpr const wchar_t* property_ = L"HyperCommander.EpubProxyOwner";
        struct Wake { std::mutex mutex_; Registry* registry_ = nullptr; };
        const std::shared_ptr<Wake> wake_ = std::make_shared<Wake>();
        DocumentParkingThread parkingThread_;
        HWND parking_ = nullptr;
        QTimer timer_;
        std::vector<std::shared_ptr<BindingState>> entries_;
        quint64 sequence_ = 0;
        bool shutdown_ = false, quitPending_ = false;
    };

    EpubProcessView::EpubProcessView(WebProcessRuntime Runtime, WebProcessLimits Limits, QWidget* Parent)
        : QWidget(Parent), runtime_(std::move(Runtime)), limits_(Limits), timer_(new QTimer(this))
    {
        const auto Changed = [this] {
            if(work_) { const auto Value = epubui::Appearance(); std::lock_guard Lock(work_->mutex_); work_->appearance_ = Value;work_->wake_.notify_one(); }
        };
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, Changed);
        connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, Changed);
        timer_->setInterval(20);
        connect(timer_, &QTimer::timeout, this, &EpubProcessView::collect);
    }
    EpubProcessView::~EpubProcessView() { RequestClose(); }
    void EpubProcessView::InitializeLifecycle() { Registry::Instance(); }
    void EpubProcessView::RequestShutdown() { Registry::Instance().Shutdown(); }
    bool EpubProcessView::IsDrained() { return Registry::Instance().Drained(); }
    void EpubProcessView::ReleaseLifecycle() { Registry::ReleaseLifecycle(); }
    void EpubProcessView::RequestClose()
    {
        if(work_){work_->cancel_.store(true);work_->wake_.notify_all();}
        if(native_ && !native_->retired_) Registry::Instance().Invalidate(native_);
    }
    bool EpubProcessView::ChangeReadingSettings(const QString& Action,const QJsonObject& Profile,bool Global) {
        if(!work_ || !native_ || !native_->valid_ || !native_->attached_ || work_->cancel_.load() || work_->done_.load()
            || !QStringList{"preview","apply","cancel","reload"}.contains(Action)
            || QJsonDocument(Profile).toJson(QJsonDocument::Compact).size()>65536)return false;
        std::lock_guard Lock(work_->mutex_);if(work_->state_["status"]!="ready" || work_->settingsRequests_.size()>=16)return false;
        work_->settingsRequests_.push_back({{"kind","reading-settings"},{"action",Action},{"profile",Profile},{"global",Global}});work_->wake_.notify_one();return true;
    }
    bool EpubProcessView::FocusInput()
    {
        if(!work_ || !isVisible() || work_->cancel_.load() || work_->done_.load() || PreviewKeepsPanelKeyboard(this)) return false;
        if (work_->previewShell_.load() && !inputActivationRequested_) {
            // A passive Ctrl+Q reader starts without keyboard activation. Only
            // explicit entry (checked above) enables it, before the focus command.
            std::lock_guard Lock(work_->mutex_);
            if (work_->settingsRequests_.size() >= 16) return false;
            work_->settingsRequests_.push_front({{"kind","reader-action"},{"action","enable-input"},{"value",true}});
            inputActivationRequested_ = true;
        }
        work_->focusRequested_.store(true);
        work_->wake_.notify_one();
        return true;
    }
    void EpubProcessView::collect()
    {
        auto State = ViewState();
        // Poll counters advance even in a hidden, idle reader. Only presentation changes refresh the workspace.
        State.remove("metrics");
        State.remove("detailSnapshots");
        if(State == reported_) return;
        const bool Escape=State["escapeRequests"].toInt()>reported_["escapeRequests"].toInt();
        const bool Fullscreen=State["fullscreenRequests"].toInt()>reported_["fullscreenRequests"].toInt();
        reported_ = State;
        const QPointer<EpubProcessView> Guard(this);
        const bool Retired = State["retired"].toBool();
        if(Retired) timer_->stop();
        if(!loaded_ && !work_->cancel_.load() && State["attached"].toBool() && State["status"] == "ready" && !State["readerBusy"].toBool() && !State["locator"].toString().isEmpty()) {
            loaded_ = true;
            emit Loaded();
            if(!Guard) return;
        }
        if(Retired && State["status"] == "error" && !failed_) {
            failed_ = true;
            emit Failed(State["message"].toString());
            if(!Guard) return;
        }
        if(Retired && !closed_) {
            closed_ = true;
            emit Closed();
            if(!Guard) return;
        }
        if(Escape && !Retired) {emit EscapeRequested();if(!Guard)return;}
        if(Fullscreen && !Retired){emit FullscreenRequested();if(!Guard)return;}
        // The reader keeps its last few window shortcuts with growing serials: two presses between polls both arrive.
        QStringList Commands;
        for(const auto& Value:State["hostCommands"].toArray()) {
            const auto Entry=Value.toObject();const auto Serial=Entry["serial"].toInteger();
            if(Serial<=hostCommandSerial_ || !Entry["id"].isString())continue;
            hostCommandSerial_=Serial;if(!Retired)Commands.append(Entry["id"].toString().left(64));
        }
        for(const auto& Id:Commands){emit HostCommandRequested(Id);if(!Guard)return;}
        // Serials only grow (the reader numbers frame and margin requests together); each one is shown once.
        const auto Context=State["contextRequest"].toObject();const auto ContextSerial=Context["serial"].toInteger();
        const bool ContextMenu=ContextSerial>contextSerial_ && !Retired;if(ContextSerial>contextSerial_)contextSerial_=ContextSerial;
        emit ViewStateChanged();
        if(ContextMenu && Guard)emit ContextMenuRequested(Context);
    }
    bool EpubProcessView::event(QEvent* Event)
    {
        if(work_ && Event->type() == QEvent::Hide) work_->focusRequested_.store(false);
        if(native_ && !native_->retired_ && (Event->type() == QEvent::ParentAboutToChange || Event->type() == QEvent::WinIdChange))
            RequestClose();
        return QWidget::event(Event);
    }
    bool EpubProcessView::ReaderAction(const QString& Action,const QJsonValue& Value) {
        // Chapter text of an editing preview has no transport limit: a request above one pipe frame
        // travels through a section (DocumentWebProcess::Exchange). Other actions stay small.
        const bool Source=Action=="preview-chapter" || Action=="preview-edit";
        if(!work_ || closed_ || failed_ || !bound_ || !QStringList{"toggle-notes","focus-notes","annotation-select","annotation-link","annotation-add","annotation-update","annotation-remove","annotation-go","annotation-reload","annotations-import","annotation-transfer-cancel","annotations-transient","toggle-toc","toggle-search","toggle-bookmarks","toggle-settings","fullscreen","focus-bookmarks","book-shortcuts","bindings","focus-settings","cycle-focus","next","previous","back","chapter","next-chapter","previous-chapter","toc","focus-toc","search","locate","preview-location","source-position","enable-input","bookmark-add","bookmark-remove","image","footnote","close-popup","focus-search","context-menu","preview-width","preview-chapter","preview-edit"}.contains(Action)
            || (Source && (!work_->sourceLines_ || Value.toObject()[Action=="preview-chapter"?"text":"inserted"].toString().size()>epub::InputLimit/3))
            || (!Source && QJsonDocument(QJsonArray{Value}).toJson(QJsonDocument::Compact).size()>16384))return false;
        std::lock_guard Lock(work_->mutex_);if(work_->state_["status"]!="ready" || work_->settingsRequests_.size()>=16)return false;
        work_->settingsRequests_.push_back({{"kind","reader-action"},{"action",Action},{"value",Value.isUndefined()?QJsonValue(QJsonValue::Null):Value}});work_->wake_.notify_one();
        if(Action=="bindings" && Value.isObject())bindings_=Value.toObject();
        return true;
    }
    bool EpubProcessView::RequestSourceScroll(const QJsonObject& Value) {
        if(!work_ || closed_ || failed_ || !bound_ || !epub::ValidSourceScrollRequest(Value))return false;
        // Only the newest target matters; an unsent older one is replaced rather than queued behind reader commands.
        std::lock_guard Lock(work_->mutex_);if(work_->state_["status"]!="ready")return false;
        work_->sourceScroll_=Value;work_->wake_.notify_one();return true;
    }
    qint64 EpubProcessView::Reload(QByteArray Bytes, const QJsonObject& Position)
    {
        if(!work_ || closed_ || failed_ || !bound_ || !loaded_ || !work_->sourceLines_ || Bytes.isEmpty() || Bytes.size() > epub::InputLimit) return 0;
        std::lock_guard Lock(work_->mutex_);
        if(work_->state_["status"] != "ready") return 0;
        const auto Serial = ++work_->reloadSerial_;
        work_->reload_ = Work::ReloadRequest{std::move(Bytes), Position, Serial};
        work_->reloadState_ = {{"serial", Serial}, {"status", "sending"}};
        work_->wake_.notify_one(); return Serial;
    }
    QJsonObject EpubProcessView::ViewState() const
    {
        if(!work_) return {{"status", "idle"}};
        std::lock_guard Lock(work_->mutex_);
        auto Result = work_->state_;
        Result["metrics"] = work_->metrics_;
        Result["settingsResult"] = work_->settingsResult_;
        Result["attached"] = native_ && native_->valid_ && native_->attached_;
        Result["retired"] = native_ ? native_->retired_ : work_->done_.load();
        // The proxy belongs to the parking thread; a GUI-owned proxy would join every helper's
        // input queue with the GUI thread from launch to teardown.
        const auto Proxy = native_ ? native_->proxy_ : nullptr;
        Result["proxyOwner"] = !Proxy || !IsWindow(Proxy) ? "none"
            : GetWindowThreadProcessId(Proxy, nullptr) == GetCurrentThreadId() ? "gui" : "parking";
        return Result;
    }
    void EpubProcessView::SetDefaultBindings(const QString& SettingsFile, const QJsonObject& Bindings)
    {
        DefaultBindings() = std::pair{QFileInfo(SettingsFile).absoluteFilePath(), Bindings};
    }
    bool EpubProcessView::Load(QByteArray Bytes, qint64 Generation, const QString& SettingsDirectory, bool InitiallyInteractive, bool SourceLines, QByteArray SourceHash)
    {
        if(bound_) return false;
        bound_ = true;
        timer_->start();
        work_ = std::make_shared<Work>();
        work_->initiallyInteractive_=InitiallyInteractive && !QuickPreviewShell(this);work_->sourceLines_=SourceLines;
        if(auto* Shell=QuickPreviewShell(this))work_->previewShell_=static_cast<std::uintptr_t>(Shell->internalWinId());
        work_->ownerThread_=GetCurrentThreadId();
        work_->appearance_ = epubui::Appearance();
        auto Config = qApp->property("documentViewsConfigDir").toString();
        if(Config.isEmpty()) Config = hc::settings::DocumentPaths().directory_;
        work_->globalSettingsPath_ = hc::defaults::edit::EpubReadingFile(Config);
        work_->settingsPath_ = hc::defaults::edit::EpubReadingFile(SettingsDirectory.isEmpty()?Config:SettingsDirectory);
        // A workspace hands over the bindings it applied; every editor preview refresh starts a
        // view, and reading the settings file here stalled the GUI thread each time.
        const auto SettingsFile=hc::settings::UnifiedConfig::FileName(Config);
        if(const auto& Defaults=DefaultBindings(); Defaults && Defaults->first==QFileInfo(SettingsFile).absoluteFilePath()) {
            bindings_=Defaults->second;
            work_->settingsRequests_.push_back({{"kind","reader-action"},{"action","bindings"},{"value",bindings_}});
        } else {
            QJsonObject Preferences;QString PreferencesError;
            if(hc::settings::UnifiedConfig::Load(SettingsFile,Preferences,PreferencesError)) {
                bindings_=Preferences["documentViews"].toObject()["shortcuts"].toObject()["bindings"].toObject();
                work_->settingsRequests_.push_back({{"kind","reader-action"},{"action","bindings"},{"value",bindings_}});
            }
        }
        if((runtime_.kind_ != WebProcessKind::EpubPrototype && runtime_.kind_ != WebProcessKind::EpubReadOnly) || Generation < 1 || Generation > 9007199254740991LL
            || Bytes.isEmpty() || Bytes.size() > epub::InputLimit) {
            work_->Update({{"status", "error"}, {"message", "epub-view-admission"}});
            work_->done_.store(true); return false;
        }
        work_->bytes_ = std::move(Bytes); work_->generation_ = Generation;
        native_ = Registry::Instance().Add(this, work_);
        if(!native_) {
            work_->Update({{"status", "error"}, {"message", "epub-native-binding-unavailable"}});
            work_->done_.store(true); return false;
        }
        try {
            work_->worker_ = std::thread([State = work_, Runtime = std::move(runtime_), Limits = limits_, SourceHash = std::move(SourceHash)] {
                run(State, Runtime, Limits, SourceHash);
            });
        } catch(const std::system_error&) {
            work_->Update({{"status", "error"}, {"message", "epub-worker-start"}});
            work_->done_.store(true, std::memory_order_release); return false;
        }
        return true;
    }
    void EpubProcessView::run(const std::shared_ptr<Work>& State, WebProcessRuntime Runtime, WebProcessLimits Limits, QByteArray SourceHash)
    {
        std::unique_ptr<DocumentWebProcess> Owner, Pending;
        WebProcessError Error;
        QString Failure;
        QJsonObject LastReaderState;
        QString Id;
        QByteArray Payload; // Retain input until proven retirement.
        QElapsedTimer Elapsed; Elapsed.start();
        QJsonObject Metrics{{"processLimit", int(Limits.processes_)}, {"jobMemoryLimit", qint64(Limits.memoryBytes_)}};
        quint64 PeakBytes = 0;
        quint32 PeakProcesses = 0;
        const auto Cancelled = [&] { return State->cancel_.load(); };
        try {
            const auto Process = [&] {
                State->Update({{"status","loading"}});
                QDeadlineTimer Deadline(60000);
                // The authenticated helper verifies the mapped bytes and builds the
                // publication index before any resource reaches WebEngine.
                // It needs the hash only after its start, so both run at the same time.
                std::future<QByteArray> Hashing;
                if (SourceHash.size() != hc::crypto::Sha256::Length)
                    Hashing = std::async(std::launch::async, [State] { return hc::crypto::Sha256::Hash(State->bytes_); });
                Owner = DocumentWebProcess::Start(Runtime, Limits, State->parent_, Error, &Pending, Cancelled);
                Metrics["authenticatedMs"] = Elapsed.elapsed();
                if (!Owner) { Failure = Error.code_; return; }
                if (Cancelled()) return;
                State->snapshot_ = Owner->Snapshot();
                State->ready_.store(true, std::memory_order_release); State->notify_();
                if(Hashing.valid()) SourceHash = Hashing.get();
                Id = QString::fromLatin1(SourceHash.toHex()); Payload = State->bytes_;
                {
                    std::unique_lock Lock(State->mutex_);
                    while(!State->attached_.load(std::memory_order_acquire) && !Cancelled() && !Deadline.hasExpired())
                        State->wake_.wait_for(Lock, std::chrono::milliseconds(100));
                }
                if(Cancelled()) return;
                if(Deadline.hasExpired()) { Failure = "epub-view-attach-timeout"; return; }
                QJsonObject Applied;
                { std::lock_guard Lock(State->mutex_); Applied = State->appearance_; }
                // hostChrome: the document pane draws the reading row and the status line for readers and previews.
                const auto Configure = QJsonDocument(QJsonObject{{"protocolVersion", 1}, {"documentId", Id},
                    {"generation", State->generation_}, {"kind", "configure"}, {"appearance", Applied}, {"settingsPath", State->settingsPath_},{"initiallyInteractive",State->initiallyInteractive_},{"sourceLines",State->sourceLines_},{"globalSettingsPath",State->globalSettingsPath_},{"hostChrome",true}}).toJson(QJsonDocument::Compact);
                QByteArray ConfigureReply;
                if(!Owner->Exchange(Configure, ConfigureReply, 5000, Error)
                    || !QJsonDocument::fromJson(ConfigureReply).object()["accepted"].toBool()
                    || QJsonDocument::fromJson(ConfigureReply).object()["epubInputVersion"]!=QJsonValue(2)) { Failure = "epub-configuration-rejected"; return; }
                const auto TransferAt=Elapsed.elapsed();
                const auto Shared=Owner->ShareEpubInput(Payload,Error);
                if(Shared.isEmpty()) { Failure=Error.code_; return; }
                if(Cancelled()) return;
                const QJsonObject Open{{"protocolVersion",1},{"kind","input-map"},{"documentId",Id},{"generation",State->generation_},
                    {"epubInputVersion",2},{"engine","epubjs"},{"byteLength",Payload.size()},{"sha256",Id},{"handle",Shared}};
                QByteArray OpenReply;
                if(!Owner->Exchange(QJsonDocument(Open).toJson(QJsonDocument::Compact),OpenReply,5000,Error)) { Failure=Error.code_; return; }
                const auto Accepted=QJsonDocument::fromJson(OpenReply).object();
                if(!Accepted["accepted"].toBool() || Accepted["epubInputVersion"]!=QJsonValue(2) || Accepted["documentId"]!=Id
                    || Accepted["generation"]!=QJsonValue(State->generation_)) { Failure="epub-mapping-rejected"; return; }
                Metrics["epubInputVersion"]=2; Metrics["inputBytes"]=Payload.size();
                Metrics["transferMs"]=Elapsed.elapsed()-TransferAt;
                const auto Request = QJsonDocument(QJsonObject{{"protocolVersion", 1}, {"documentId", Id},
                    {"generation", State->generation_}, {"kind", "snapshot-delta"}}).toJson(QJsonDocument::Compact);
                bool DocumentReady = false;
                bool FocusAcknowledged = false;
                qint64 SnapshotBytes=0,SnapshotReplies=0,ScrollSerial=-1;
                // While either side scrolls, the preview state is collected at 33 ms instead of 100 ms.
                QElapsedTimer ScrollActive;
                while(!Cancelled()) {
                    QJsonObject Next;
                    { std::lock_guard Lock(State->mutex_); Next = State->appearance_; }
                    QJsonObject Scroll;
                    {std::lock_guard Lock(State->mutex_);if(DocumentReady && State->sourceScroll_){Scroll=std::move(*State->sourceScroll_);State->sourceScroll_.reset();}}
                    if(!Scroll.isEmpty()) {
                        const auto Message=QJsonDocument(QJsonObject{{"protocolVersion",1},{"documentId",Id},{"generation",State->generation_},{"kind","source-scroll"},{"value",Scroll}}).toJson(QJsonDocument::Compact);
                        QByteArray Reply;if(!Owner->Exchange(Message,Reply,5000,Error)){Failure=Error.code_;return;}
                        ScrollActive.restart();
                    }
                    if(Next != Applied) {
                        const auto ThemeRequest = QJsonDocument(QJsonObject{{"protocolVersion", 1}, {"documentId", Id},
                            {"generation", State->generation_}, {"kind", "appearance"}, {"appearance", Next}}).toJson(QJsonDocument::Compact);
                        QByteArray ThemeReply;
                        if(!Owner->Exchange(ThemeRequest, ThemeReply, 5000, Error)
                            || !QJsonDocument::fromJson(ThemeReply).object()["accepted"].toBool()) { Failure = "epub-appearance-rejected"; return; }
                        Applied = Next;
                    }
                    QJsonObject Settings;
                    {std::lock_guard Lock(State->mutex_);if(DocumentReady && !State->settingsRequests_.empty()){Settings=std::move(State->settingsRequests_.front());State->settingsRequests_.pop_front();}}
                    if(!Settings.isEmpty()) {
                        Settings["protocolVersion"]=1;Settings["documentId"]=Id;Settings["generation"]=State->generation_;
                        QByteArray Reply;const WebProcessIdentity Identity{Id,State->generation_};
                        if(!Owner->Exchange(QJsonDocument(Settings).toJson(QJsonDocument::Compact),Reply,5000,Error,&Identity)) {
                            // A request refused before sending (too large for any transport) fails alone.
                            if(!Error.kept_){Failure=Error.code_;return;}
                            std::lock_guard Lock(State->mutex_);State->settingsResult_={{"action",Settings["action"]},{"error",Error.code_}};
                        } else {
                        QJsonParseError SettingsError;const auto SettingsDocument=QJsonDocument::fromJson(Reply,&SettingsError);
                        auto Result=SettingsDocument.object();
                        if(SettingsError.error!=QJsonParseError::NoError || !SettingsDocument.isObject()
                            || Result["protocolVersion"]!=QJsonValue(1) || Result["documentId"]!=QJsonValue(Id)
                            || Result["generation"]!=QJsonValue(State->generation_)) {Failure="epub-settings-reply-identity";return;}
                        Result["action"]=Settings["action"];
                        {std::lock_guard Lock(State->mutex_);State->settingsResult_=Result;}
                        }
                    }
                    std::optional<Work::ReloadRequest> Reload;
                    {std::lock_guard Lock(State->mutex_);if(DocumentReady && State->reload_){Reload=std::move(State->reload_);State->reload_.reset();}}
                    if(Reload) {
                        // The helper maps, checks and opens the copy off its GUI thread; this side keeps no handle.
                        QJsonObject Outcome{{"serial",Reload->serial_},{"status","preparing"}};
                        const auto Sha=QString::fromLatin1(hc::crypto::Sha256::Hash(Reload->bytes_).toHex());
                        const auto Handle=Owner->SharePayload(Reload->bytes_,Error);
                        if(Handle.isEmpty())Outcome={{"serial",Reload->serial_},{"status","failed"},{"error",Error.code_}};
                        else {
                            const auto Position=Reload->position_;
                            const auto Message=QJsonDocument(QJsonObject{{"protocolVersion",1},{"documentId",Id},{"generation",State->generation_},{"kind","reload"},
                                {"reloadSerial",Reload->serial_},{"byteLength",Reload->bytes_.size()},{"sha256",Sha},{"handle",Handle},
                                {"chapter",Position["chapter"].toInt(-1)},{"locator",Position["locator"].toString()},{"scroll",Position["scroll"].toObject()}}).toJson(QJsonDocument::Compact);
                            QByteArray Reply;if(!Owner->Exchange(Message,Reply,5000,Error)){Failure=Error.code_;return;}
                            const auto Result=QJsonDocument::fromJson(Reply).object();
                            if(!Result["accepted"].toBool())Outcome={{"serial",Reload->serial_},{"status","failed"},{"error",Result["error"].toString("epub-reload-rejected")}};
                        }
                        std::lock_guard Lock(State->mutex_);if(State->reloadState_["serial"].toInteger()==Reload->serial_)State->reloadState_=Outcome;
                    }
                    QByteArray Bytes;
                    if(!Owner->Exchange(Request, Bytes, 5000, Error)) { Failure = Error.code_; return; }
                    QJsonParseError ParseError;
                    const auto Document = QJsonDocument::fromJson(Bytes, &ParseError);
                    const auto Reply = Document.object();
                    if(ParseError.error != QJsonParseError::NoError || !Document.isObject()
                        || Reply["protocolVersion"] != QJsonValue(1) || Reply["documentId"] != QJsonValue(Id)
                        || Reply["generation"] != QJsonValue(State->generation_) || !Reply["state"].isObject() || Reply.contains("error")) {
                        Failure = "epub-view-snapshot-identity"; return;
                    }
                    SnapshotBytes+=Bytes.size();++SnapshotReplies;Metrics["snapshotReplyBytes"]=SnapshotBytes;Metrics["snapshotReplies"]=SnapshotReplies;
                    auto View = Reply["state"].toObject();
                    if(Reply.contains("stateDelta")) {
                        if(Reply["stateDelta"]!=true || !Reply["replaceState"].isBool() || !Reply["removed"].isArray()){Failure="epub-view-delta-shape";return;}
                        auto Merged=Reply["replaceState"].toBool()?QJsonObject{}:LastReaderState;
                        for(const auto Key:Reply["removed"].toArray()){if(!Key.isString()){Failure="epub-view-delta-key";return;}Merged.remove(Key.toString());}
                        for(auto At=View.begin();At!=View.end();++At)Merged[At.key()]=At.value();View=std::move(Merged);
                    }
                    LastReaderState = View;
                    const auto Reported=View["previewScroll"].toObject()["serial"].toInteger(-1);if(Reported!=ScrollSerial){ScrollSerial=Reported;ScrollActive.restart();}
                    const auto Status = View["status"].toString();
                    if(Status == "error" || Status == "cancelled") { Failure = View["message"].toString("epub-renderer-failed"); return; }
                    const bool Stable=Status=="ready" && !View["readerBusy"].toBool() && !View["locator"].toString().isEmpty();
                    const bool FirstReady = !DocumentReady && Stable;
                    if(FirstReady) Metrics["readyMs"] = Elapsed.elapsed();
                    DocumentReady = DocumentReady || Stable;
                    const auto Usage = Owner->Snapshot();Metrics["ownerStartup"]=Usage.startupMetrics_;
                    PeakBytes = qMax(PeakBytes, Usage.peakJobBytes_);
                    PeakProcesses = qMax(PeakProcesses, Usage.activeProcesses_);
                    Metrics["peakJobBytes"] = qint64(PeakBytes);
                    Metrics["peakObservedProcesses"] = int(PeakProcesses);
                    Metrics["activeProcesses"] = int(Usage.activeProcesses_);
                    State->Metrics(Metrics);
                    const auto PreviewShell = reinterpret_cast<HWND>(State->previewShell_.load());
                    // Queued reader actions go first, and a passive reader takes the focus only once it reports its
                    // input on: activating a window whose focus flag is still being changed leaves the keyboard outside.
                    bool SettingsPending = false;
                    { std::lock_guard Lock(State->mutex_); SettingsPending = !State->settingsRequests_.empty(); }
                    const bool InputEnabled = !View.contains("inputEnabled") || View["inputEnabled"].toBool();
                    if(DocumentReady && !SettingsPending && InputEnabled && State->focusRequested_.exchange(false) && !Cancelled()
                        && IsWindowVisible(reinterpret_cast<HWND>(State->parent_)) && (!PreviewShell || KeyboardInside(PreviewShell))) {
                        // An entered Ctrl+Q preview: HyperCommander keeps the foreground, and the reader can set its own
                        // focus only while its thread shares the input of this view's thread (joined to HyperCommander's).
                        if(PreviewShell && !State->attachedReader_) {
                            const auto Reader = GetWindowThreadProcessId(reinterpret_cast<HWND>(State->snapshot_.childWindow_), nullptr);
                            if(Reader && State->ownerThread_ && AttachThreadInput(State->ownerThread_, Reader, TRUE)) State->attachedReader_ = Reader;
                        }
                        auto Focus = QJsonDocument::fromJson(Request).object(); Focus["kind"] = "focus";
                        QByteArray FocusBytes;
                        if(!Owner->Exchange(QJsonDocument(Focus).toJson(QJsonDocument::Compact), FocusBytes, 5000, Error)) {
                            Failure = Error.code_; return;
                        }
                        const auto Ack = QJsonDocument::fromJson(FocusBytes).object();
                        if(Ack["protocolVersion"] != QJsonValue(1) || Ack["documentId"] != QJsonValue(Id)
                            || Ack["generation"] != QJsonValue(State->generation_) || Ack["accepted"] != QJsonValue(true)
                            || !Ack["focusRequested"].isBool() || Ack.contains("error")) {
                            Failure = "epub-view-focus-identity"; return;
                        }
                        FocusAcknowledged = Ack["focusRequested"].toBool();
                    }
                    View["focusAcknowledged"] = FocusAcknowledged;
                    View["readerInputJoined"] = State->attachedReader_ != 0;
                    View["processId"] = int(State->snapshot_.processId_);
                    {
                        // The helper reports the newest reload it received; a newer one may still be on its way.
                        std::lock_guard Lock(State->mutex_);const auto Helper=Reply["reload"].toObject();
                        if(!Helper.isEmpty() && Helper["serial"].toInteger()>=State->reloadState_["serial"].toInteger() && State->reloadState_["status"]!="sending")State->reloadState_=Helper;
                        if(!State->reloadState_.isEmpty())View["reload"]=State->reloadState_;
                    }
                    State->Update(std::move(View));
                    if(FirstReady) State->notify_();
                    if(!DocumentReady && Deadline.hasExpired()) { Failure = "epub-view-load-timeout"; return; }
                    std::unique_lock Lock(State->mutex_);
                    const bool Scrolling=ScrollActive.isValid() && ScrollActive.elapsed()<500;
                    State->wake_.wait_for(Lock,std::chrono::milliseconds(!DocumentReady || Scrolling?(DocumentReady?33:20):100),[&]{
                        return Cancelled() || State->appearance_!=Applied || (DocumentReady && (!State->settingsRequests_.empty() || State->sourceScroll_.has_value() || State->reload_.has_value()
                            || (State->focusRequested_.load() && IsWindowVisible(reinterpret_cast<HWND>(State->parent_)))));
                    });
                }
            };
            Process();
        } catch(...) { Failure = "epub-view-worker-exception"; }
        // The process job is terminated after retirement. Flush durable reading
        // state first; a quick close must not race the navigation save debounce.
        if(Owner && Failure.isEmpty() && LastReaderState["status"]=="ready") {
            QByteArray Reply;WebProcessError FlushError;
            const auto Request=QJsonDocument(QJsonObject{{"protocolVersion",1},{"documentId",Id},{"generation",State->generation_},{"kind","flush-reading"}}).toJson(QJsonDocument::Compact);
            Metrics["readingFlushSaved"]=Owner->Exchange(Request,Reply,1000,FlushError) && QJsonDocument::fromJson(Reply).object()["accepted"].toBool();
        }
        // Leave the reader's input before it is retired; a closing reader must not hold this thread's keys.
        if(State->attachedReader_) AttachThreadInput(State->ownerThread_, std::exchange(State->attachedReader_, 0), FALSE);
        const auto ClosingAt = Elapsed.elapsed();
        State->Update({{"status", "closing"}});
        while((Owner && !Owner->Close(100)) || (Pending && !Pending->Close(100)))
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if(Owner) {
            const auto Usage = Owner->Snapshot();
            Metrics["peakJobBytes"] = qint64(qMax(PeakBytes, Usage.peakJobBytes_));
            Metrics["activeProcesses"] = int(Usage.activeProcesses_);
        } else Metrics["activeProcesses"] = 0;
        Owner.reset(); Pending.reset();
        Metrics["closeMs"] = Elapsed.elapsed() - ClosingAt;
        State->Metrics(Metrics);
        State->Update({{"status", Failure.isEmpty() || Cancelled() ? "closed" : "error"},
            {"message", Failure}, {"activeProcessesAfterClose", 0},
            {"nativeError",qint64(Error.native_)},{"childExitCode",Error.childExitCode_?QJsonValue(qint64(*Error.childExitCode_)):QJsonValue(QJsonValue::Null)},
            {"lastReaderState", Failure.isEmpty() ? QJsonObject{} : LastReaderState}});
        State->done_.store(true, std::memory_order_release); State->notify_();
    }
}
