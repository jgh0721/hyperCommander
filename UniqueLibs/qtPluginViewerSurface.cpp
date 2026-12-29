#include "qtPluginViewerSurface.hpp"
#include "UniqueLibs/errorPresentation.hpp"
#include "packageVerification.hpp"
#include "document/loadingImageFrame.hpp"
#include "UniqueLibs/qtMessageDialog.hpp"
#include <QMainWindow>
#include <QMessageBox>
#include "commonLibs/document/epub/epubAppearance.hpp"
#include <QEvent>
#include <QFileInfo>
#include <QDateTime>
#include <qt_windows.h>
#include "pluginHost/wlxWindowMessage.hpp"
#include <QFocusEvent>
#include <QWheelEvent>
#include <QLabel>
#include <QProgressBar>
#include <fmwidgets/ProgressBar.h>
#include <QTimer>
#include <QVBoxLayout>
#include <QStackedLayout>
#include <QApplication>
#include <QClipboard>
#include <QMimeData>
#include <QImage>
#include <QJsonArray>
#include "commonLibs/document/documentHostProtocol.hpp"

using namespace hc::plugins;
using namespace hc::storage;
using namespace hc::viewer;

namespace
{
    QByteArray PreviewFiles(const PluginViewerOptions& Options)
    {
        QByteArray Key;
        for (const auto& Path : {Options.binaryPath_, Options.manifestPath_, Options.executable_, Options.defaultIniPath_}) {
            const QFileInfo File(Path);
            Key += Path.toUtf8() + '\0' + QByteArray::number(File.size()) + ':' + QByteArray::number(File.lastModified().toMSecsSinceEpoch()) + '\0';
        }
        return Key;
    }
    // A retired helper is reaped soon; otherwise nothing waits for the controller.
    constexpr int RetireMs = 16, CollectMs = 250;
    // The session reports every change. These only drive the elapsed time and notice a stalled helper.
    constexpr int PrepareMs = 50, IdleMs = 250;
    // A quick switch keeps the previous document on screen instead of flashing the preparation page.
    constexpr int KeepPreviousMs = 150;
    class WlxAnchor final : public QWidget
    {
    public:
        using QWidget::QWidget;
        std::function<void(quintptr)> closeRequested_;
        std::function<void(quintptr)> returnRequested_;
        std::function<void(quintptr)> interactionRequested_;
        std::function<bool(QPoint, bool)> pressed_;
    protected:
        bool nativeEvent(const QByteArray& Type, void* Event, qintptr* Result) override
        {
            const auto* Message = static_cast<MSG*>(Event);
            static const auto CloseMessage = RegisterWindowMessageW(WlxCloseMessage);
            static const auto ReturnMessage = RegisterWindowMessageW(WlxReturnMessage);
            static const auto InteractionMessage = RegisterWindowMessageW(WlxInteractionMessage);
            // Handled before Qt sees it: Qt would capture the mouse and the release would not reach the viewer.
            if (Type == "windows_generic_MSG" && pressed_ && (Message->message == WM_LBUTTONDOWN || Message->message == WM_RBUTTONDOWN)) {
                POINT At{short(LOWORD(Message->lParam)), short(HIWORD(Message->lParam))};
                if (ClientToScreen(Message->hwnd, &At) && pressed_(QPoint(At.x, At.y), Message->message == WM_RBUTTONDOWN)) { *Result = 0; return true; }
            }
            if (Type == "windows_generic_MSG" && InteractionMessage && Message->message == InteractionMessage) {
                if (interactionRequested_) interactionRequested_(Message->wParam);
                *Result = 0; return true;
            }
            if (Type == "windows_generic_MSG" && ReturnMessage && Message->message == ReturnMessage) {
                if (returnRequested_) returnRequested_(Message->wParam);
                *Result = 0; return true;
            }
            if (Type == "windows_generic_MSG" && CloseMessage && Message->message == CloseMessage)
            {
                if (closeRequested_) closeRequested_(Message->wParam);
                *Result = 0; return true;
            }
            return QWidget::nativeEvent(Type, Event, Result);
        }
    };
}

QtPluginViewerController::QtPluginViewerController(QWidget* Main, PluginViewerService::MaterializerFactory Factory, int PreviewIdleMs)
    : QObject(Main), service_(std::make_unique<PluginViewerService>(std::move(Factory)))
{
    previewIdleMs_ = std::max(1, PreviewIdleMs);
    parking_ = new QWidget(Main); parking_->setObjectName("hc.wlx.retiring");
    parking_->setAttribute(Qt::WA_NativeWindow); parking_->resize(1, 1); parking_->hide(); parking_->winId();
    timer_ = new QTimer(this); timer_->setInterval(CollectMs); connect(timer_, &QTimer::timeout, this, &QtPluginViewerController::collect); timer_->start();
}
QtPluginViewerController::~QtPluginViewerController()
{
    CloseAll();
    // Normal host close drains IsIdle first. Direct owner destruction still
    // joins workers before destroying retained native parents and content.
    service_.reset();
    for (auto& Record : records_) delete Record.anchor_.data();
    records_.clear(); delete parking_.data();
}
Result<std::shared_ptr<HostedViewerSession>> QtPluginViewerController::Prepare(QWidget* Anchor, PluginViewerOptions Options)
{
    if (!Anchor || !service_) return Error{ErrorCategory::InvalidRequest, "viewer-parent-required", {"wlx"}};
    if (closing_) return Error{ErrorCategory::Cancelled, "window-closing", {"wlx"}};
    auto Prepared = service_->Prepare(std::move(Options), QString::number(Anchor->winId(), 16),
        qRound(Anchor->width() * Anchor->devicePixelRatioF()), qRound(Anchor->height() * Anchor->devicePixelRatioF()));
    if (Prepared.HasValue()) records_.push_back({Anchor, Prepared.Value()});
    return Prepared;
}
Result<std::shared_ptr<HostedViewerSession>> QtPluginViewerController::Open(QWidget* Anchor, PluginViewerOptions Options, std::shared_ptr<IContentSource> Source)
{
    if (!Anchor || !service_) return Error{ErrorCategory::InvalidRequest, "viewer-parent-required", {"wlx"}};
    if (closing_) return Error{ErrorCategory::Cancelled, "window-closing", {"wlx"}};
    auto Opened = service_->Open(std::move(Options), std::move(Source), QString::number(Anchor->winId(), 16),
        qRound(Anchor->width() * Anchor->devicePixelRatioF()), qRound(Anchor->height() * Anchor->devicePixelRatioF()));
    if (Opened.HasValue()) records_.push_back({Anchor, Opened.Value()});
    return Opened;
}
Result<std::shared_ptr<HostedViewerSession>> QtPluginViewerController::OpenAutomatic(QWidget* Anchor,
    std::vector<PluginViewerOptions> Candidates, std::shared_ptr<IContentSource> Source, PluginViewerSelectionPolicy Policy)
{
    if (!Anchor || !service_) return Error{ErrorCategory::InvalidRequest, "viewer-parent-required", {"wlx"}};
    if (closing_) return Error{ErrorCategory::Cancelled, "window-closing", {"wlx"}};
    auto Opened = service_->OpenAutomatic(std::move(Candidates), std::move(Source), QString::number(Anchor->winId(), 16),
        qRound(Anchor->width() * Anchor->devicePixelRatioF()), qRound(Anchor->height() * Anchor->devicePixelRatioF()), std::move(Policy));
    if (Opened.HasValue()) records_.push_back({Anchor, Opened.Value()});
    return Opened;
}
void QtPluginViewerController::Retire(QWidget* Anchor, const std::shared_ptr<HostedViewerSession>& Session)
{
    if (Session) Session->Close();
    if (timer_) timer_->start(RetireMs);
    if (Anchor && parking_)
    {
        // Same Qt::Widget flags retain the HWND on Windows. The hidden native
        // parent outlives tab/surface deletion until SDK close and process reap.
        park(Anchor);
    }
}
void QtPluginViewerController::park(QWidget* Anchor)
{
    // 키보드를 쥔 화면이 다른 최상위 창으로 들어가면 Windows가 그 창을 앞으로 활성화해, 문서를 닫은 창에 입력이 끊긴다.
    // 보관 위젯이 먼저 그 화면이 있는 메인 창으로 간다.
    for (auto* At = parking_ ? Anchor->window() : nullptr; At; At = At->parentWidget() ? At->parentWidget()->window() : nullptr) {
        if (!qobject_cast<QMainWindow*>(At)) continue;
        if (parking_->parentWidget() != At && !At->property("hc.viewer.released").toBool()) parking_->setParent(At);
        break;
    }
    Anchor->hide(); Anchor->setParent(parking_);
}
void QtPluginViewerController::ReleaseWindow(QWidget* Window, QWidget* Next)
{
    // 닫힌 창에서 회수한 네이티브 뷰어도 서비스가 다 정리할 때까지 살아 있어야 한다. 곧 지울 창에는 다시 넣지 않는다.
    Window->setProperty("hc.viewer.released", true);
    if (parking_ && parking_->parentWidget() == Window) parking_->setParent(Next);
}
void QtPluginViewerController::HoldPreview(QWidget* Owner)
{
    std::erase_if(holders_, [](const auto& Item) { return !Item; });
    if (Owner && std::ranges::none_of(holders_, [Owner](const auto& Item) { return Item == Owner; })) holders_.push_back(Owner);
}
bool QtPluginViewerController::held() const
{ return std::ranges::any_of(holders_, [](const auto& Owner) { return Owner && Owner->isVisible(); }); }
bool QtPluginViewerController::CachePreview(QWidget* Anchor, const std::shared_ptr<HostedViewerSession>& Session,
    const PluginViewerOptions& Options, bool Interacted)
{
    if (qEnvironmentVariableIsSet(hc::packages::VerifyEachOpen)
        || !Anchor || !Session || Options.purpose_ != ViewerPurpose::QuickPreview
        || Options.approval_.reviewed_.id_ != "builtin.hyperviewer") return false;
    const auto Details = Session->Details();
    // A preview that has not shown its first document yet keeps its started helper as well.
    const bool Replaceable = Session->CanReplace();
    if (!Replaceable && (!Details.documentChannel_ || Details.viewer_.status_ != ViewerStatus::Ready)) return false;
    for (const auto& Item : Details.documentState_["documents"].toArray()) {
        const auto Tab = Item.toObject();
        if (Tab["dirty"].toBool() || (!Replaceable && Tab["loading"].toBool()) || Tab["saving"].toBool() || Tab["archivePending"].toBool() || Tab["archiveUpdating"].toBool()) return false;
    }
    const auto Clear = Replaceable ? Session->ClearPreview() : Session->SendDocument({{"action", "clearPreview"}});
    if (!Clear.HasValue()) return false;
    if (previewCache_.session_) Retire(previewCache_.anchor_, previewCache_.session_);
    previewCache_ = {Anchor, Session}; previewOptions_ = Options; previewFiles_ = PreviewFiles(Options);
    // Writer authority belongs to a document, never to the cached process.
    previewOptions_->writer_.reset(); previewClearSequence_ = Clear.Value(); previewIdle_.invalidate();
    previewInteracted_ = Interacted || !Replaceable;
    park(Anchor);
    return true;
}
QtPluginViewerController::CachedPreview QtPluginViewerController::TakePreview(const PluginViewerOptions& Options)
{
    if (!previewCache_.session_ || !previewOptions_) return {};
    const auto& Cached = *previewOptions_;
    const auto Details = previewCache_.session_->Details();
    const bool Compatible = !qEnvironmentVariableIsSet(hc::packages::VerifyEachOpen)
        && previewFiles_ == PreviewFiles(Options) && Options.purpose_ == ViewerPurpose::QuickPreview && Options.approval_.approved_
        && Cached.approval_.reviewed_ == Options.approval_.reviewed_
        && Cached.approval_.granted_ == Options.approval_.granted_
        && Cached.binaryPath_ == Options.binaryPath_ && Cached.manifestPath_ == Options.manifestPath_
        && Cached.executable_ == Options.executable_ && Cached.applicationRule_ == Options.applicationRule_
        && Cached.detectionOverride_ == Options.detectionOverride_ && Cached.flags_ == Options.flags_
        && Cached.compactPreview_ == Options.compactPreview_;
    if (!Compatible || Details.idle_ || Details.commandError_) {
        Retire(previewCache_.anchor_, previewCache_.session_); previewCache_ = {}; previewOptions_.reset(); return {};
    }
    // Clear and replacement are serialized on the same worker. Waiting for an empty
    // snapshot prevents a failed close from becoming an implicit discard. A preview that
    // was never entered has nothing to discard: its next document replaces the pending clear.
    if (previewInteracted_ && (!Details.HasDocumentState(previewClearSequence_) || !Details.documentState_["documents"].toArray().isEmpty())) return {};
    previewOptions_.reset(); previewIdle_.invalidate();
    return std::exchange(previewCache_, {});
}
void QtPluginViewerController::CloseAll()
{
    previewCache_ = {}; previewOptions_.reset(); previewIdle_.invalidate();
    for (auto& Record : records_) Retire(Record.anchor_, Record.session_);
    if (service_) service_->CancelAll();
}
bool QtPluginViewerController::IsIdle() const { return !service_ || service_->IsIdle(); }
void QtPluginViewerController::collect()
{
    std::erase_if(holders_, [](const auto& Item) { return !Item; });
    if (previewCache_.session_ && held()) previewIdle_.invalidate();
    if (previewCache_.session_) {
        const auto Details = previewCache_.session_->Details();
        const bool Cleared = Details.commandSequence_ >= previewClearSequence_;
        if (Cleared && (!previewInteracted_ || Details.HasDocumentState(previewClearSequence_)) && !Details.commandError_ && Details.documentState_["documents"].toArray().isEmpty() && !held() && !previewIdle_.isValid()) previewIdle_.start();
        if (Details.idle_ || (Cleared && Details.commandError_) || (previewIdle_.isValid() && previewIdle_.elapsed() >= previewIdleMs_)) {
            Retire(previewCache_.anchor_, previewCache_.session_); previewCache_ = {}; previewOptions_.reset(); previewIdle_.invalidate();
        }
    }
    for (auto It = records_.begin(); It != records_.end();)
    {
        if (!It->session_->Details().idle_) { ++It; continue; }
        delete It->anchor_.data(); It = records_.erase(It);
    }
    service_->Collect(); follow();
}
void QtPluginViewerController::follow()
{
    // Poll quickly only while a closed session still has to end; a live one ends through Retire.
    const bool Retiring = std::ranges::any_of(records_, [this](const auto& Record) {
        return Record.anchor_ && Record.anchor_->parentWidget() == parking_ && Record.session_ != previewCache_.session_; });
    const int Period = Retiring ? RetireMs : previewCache_.session_ && !held() ? std::min(CollectMs, std::max(RetireMs, previewIdleMs_ / 4)) : CollectMs;
    if (timer_->interval() != Period) timer_->start(Period);
}
QtPluginViewerSurface::QtPluginViewerSurface(QtPluginViewerController* Controller, QWidget* Parent) : QWidget(Parent), controller_(Controller)
{
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::changed, this, [this] { appearancePending_ = true; });
    connect(&fm::style::ThemeManager::instance(), &fm::style::ThemeManager::fontsChanged, this, [this] { appearancePending_ = true; if (ready_) resizeNative(); });
    setObjectName("hc.viewer.wlx"); setFocusPolicy(Qt::StrongFocus);
    auto* Layout = new QStackedLayout(this); Layout->setContentsMargins(0, 0, 0, 0);
    preparation_ = new QWidget(this);
    preparation_->setAutoFillBackground(true);
    auto* PreparationLayout = new QVBoxLayout(preparation_);
    PreparationLayout->addStretch();
    preparationImage_ = new QLabel(preparation_);
    preparationImage_->setObjectName("viewerPreparationImage");
    PreparationLayout->addWidget(preparationImage_, 0, Qt::AlignHCenter);
    preparationImage_->hide();
    status_ = new QLabel(preparation_);
    status_->setObjectName("viewerPreparationStatus");
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    status_->setAlignment(Qt::AlignCenter);
    PreparationLayout->addWidget(status_);
    preparationDetail_ = new QLabel(preparation_);
    preparationDetail_->setObjectName("viewerPreparationDetail");
    preparationDetail_->setTextFormat(Qt::PlainText);
    preparationDetail_->setAlignment(Qt::AlignCenter);
    preparationDetail_->setWordWrap(true);
    PreparationLayout->addWidget(preparationDetail_);
    progress_ = new fm::ui::ProgressBar(preparation_);
    progress_->setMinimumWidth(260);
    progress_->setObjectName("viewerPreparationProgress");
    progress_->setMaximumWidth(420);
    auto ProgressPolicy = progress_->sizePolicy();
    ProgressPolicy.setRetainSizeWhenHidden(true);
    progress_->setSizePolicy(ProgressPolicy);
    PreparationLayout->addWidget(progress_, 0, Qt::AlignHCenter);
    progress_->hide();
    PreparationLayout->addStretch();
    Layout->addWidget(preparation_);
    timer_ = new QTimer(this); timer_->setInterval(PrepareMs); connect(timer_, &QTimer::timeout, this, &QtPluginViewerSurface::poll);
}
QtPluginViewerSurface::~QtPluginViewerSurface() { Close(); }
bool QtPluginViewerSurface::IsFormatRejection(const QString& Code)
{
    // A suffix can only suggest an image book, database, PDF or text file.
    // Never retry permission, integrity, cancellation or resource failures.
    return Code == "7zip-format-not-recognized" || Code == "image-book-no-images"
        || Code == "document-sqlite-not-database" || Code == "document-pdf-invalid-header"
        || Code == "document-text-nul-or-surrogate" || Code == "document-decode-invalid"
        || Code == "document-image-codec-unavailable-or-corrupt";
}
void QtPluginViewerSurface::Prepare(PluginViewerOptions Options)
{ open({std::move(Options)}, {}, {}, true); }
void QtPluginViewerSurface::Open(PluginViewerOptions Options, std::shared_ptr<IContentSource> Source)
{ open({std::move(Options)}, std::move(Source), {}); }
void QtPluginViewerSurface::OpenDocument(PluginViewerOptions Options, std::shared_ptr<IContentSource> Source)
{
    // 네이티브 자식 창과 편집 도구는 그대로 사용하고 선택 변경용 캐시는 공유하지 않는다.
    Options.purpose_ = ViewerPurpose::QuickPreview;
    Options.compactPreview_ = Options.documentTab_ = true;
    Options.followSelection_ = false;
    open({std::move(Options)}, std::move(Source), {}, false, true);
}
void QtPluginViewerSurface::ForceStop()
{
    if (session_) session_->ForceStop();
}
void QtPluginViewerSurface::OpenAutomatic(std::vector<PluginViewerOptions> Candidates, std::shared_ptr<IContentSource> Source, PluginViewerSelectionPolicy Policy)
{ open(std::move(Candidates), std::move(Source), std::move(Policy)); }
PluginViewerDetails QtPluginViewerSurface::Details() const
{ return session_ ? session_->Details() : PluginViewerDetails{}; }
void QtPluginViewerSurface::open(std::vector<PluginViewerOptions> Candidates, std::shared_ptr<IContentSource> Source, std::optional<PluginViewerSelectionPolicy> Policy, bool Preparing, bool Document)
{
    Close();
    documentTab_ = Document;
    preparing_ = Preparing;
    const auto& Theme = fm::style::ThemeManager::instance();
    for (auto& Candidate : Candidates)
        if (Candidate.approval_.reviewed_.format_ == PluginFormat::DopusViewer)
            Candidate.textFont_ = {{"family", Theme.monoFontFamily().left(128)}, {"px", Theme.monoFontPx()}};
    preview_ = !Candidates.empty() && Candidates.front().purpose_ == ViewerPurpose::QuickPreview;
    if (!controller_) { status_->setText(tr("뷰어를 사용할 수 없습니다.")); emit Failed("viewer-host-unavailable"); return; }
    presentationTrace_=std::make_unique<hc::document::ImageTraceSpan>("viewer.prepare-to-present");
    beginPreparation(Source ? QString::fromStdString(Source->Describe().name_) : QString{});
    previewOptions_.reset();
    if (preview_ && !Candidates.empty() && Candidates.front().approval_.reviewed_.id_ == "builtin.hyperviewer") previewOptions_ = Candidates.front();
    if (previewOptions_ && !documentTab_) previewFiles_ = PreviewFiles(*previewOptions_);
    auto Cached = !documentTab_ && previewOptions_ ? controller_->TakePreview(*previewOptions_) : QtPluginViewerController::CachedPreview{};
    auto* Anchor = Cached.anchor_ ? static_cast<WlxAnchor*>(Cached.anchor_.data()) : new WlxAnchor(this);
    if (Cached.anchor_) Anchor->setParent(this);
    anchor_ = Anchor; anchor_->setObjectName("hc.wlx.native-parent");
    Anchor->interactionRequested_ = [this](quintptr Child) {
        if (session_ && session_->Details().child_ == QString::number(Child, 16)) {
            interacted_ = true;
            if (documentTab_) QMetaObject::invokeMethod(this, [this] { emit DocumentActivated(); }, Qt::QueuedConnection);
        }
    };
    Anchor->pressed_ = [this](QPoint Screen, bool Right) { return pressThrough(Screen, Right); };
    Anchor->returnRequested_ = [this](quintptr Child) {
        if (!session_ || session_->Details().child_ != QString::number(Child, 16)) return;
        const auto Id = session_->Snapshot().id_;
        QMetaObject::invokeMethod(this, [this, Id] {
            if (session_ && session_->Snapshot().id_ == Id) emit ReturnFocusRequested();
        }, Qt::QueuedConnection);
    };
    Anchor->closeRequested_ = [this](quintptr Child) {
        if (!session_ || !ready_ || session_->Details().child_ != QString::number(Child, 16)) return;
        const auto Id = session_->Snapshot().id_;
        // The receiver may delete this surface. Leave the native message stack
        // first, and discard gestures from a replaced or already closed session.
        QMetaObject::invokeMethod(this, [this, Id] {
            if (session_ && ready_ && session_->Snapshot().id_ == Id) emit CloseRequested();
        }, Qt::QueuedConnection);
    };
    // Fix the native root before the isolated worker grants HWND access.
    window()->winId();
    anchor_->setAttribute(Qt::WA_DontCreateNativeAncestors); anchor_->setAttribute(Qt::WA_NativeWindow);
    anchor_->setFocusPolicy(Qt::StrongFocus); anchor_->installEventFilter(this);
    layout()->addWidget(anchor_);anchor_->setGeometry(rect());anchor_->hide();
    static_cast<QStackedLayout*>(layout())->setCurrentWidget(preparation_);layout()->activate();
    if (Cached.session_) {
        session_ = std::move(Cached.session_); ready_ = true; observe();
        if (OpenPrepared({{Source, previewOptions_->writer_, previewOptions_->video_, previewOptions_->sessionId_}})) { SetReturnKey(returnKey_); return; }
        Close(); open(std::move(Candidates), std::move(Source), std::move(Policy)); return;
    }
    auto Opened = Preparing ? controller_->Prepare(anchor_, std::move(Candidates.front()))
        : Policy ? controller_->OpenAutomatic(anchor_, std::move(Candidates), std::move(Source), std::move(*Policy))
        : controller_->Open(anchor_, std::move(Candidates.front()), std::move(Source));
    if (!Opened.HasValue())
    {
        delete anchor_.data(); status_->setText(tr("뷰어를 열 수 없습니다."));
        emit Failed(QString::fromStdString(Opened.Failure().code_)); return;
    }
    session_ = std::move(Opened.Value()); observe(); SetReturnKey(returnKey_); timer_->start(PrepareMs);
}
void QtPluginViewerSurface::observe()
{
    // The worker reports many steps; one queued event is enough to read the latest state.
    notified_ = std::make_shared<std::atomic_bool>(false);
    session_->SetObserver([this, Notified = notified_] {
        if (!Notified->exchange(true)) QMetaObject::invokeMethod(this, [this, Notified] {
            Notified->store(false); if (Notified == notified_ && timer_->isActive()) poll();
        }, Qt::QueuedConnection);
    });
}
void QtPluginViewerSurface::Close()
{
    const bool Cache = !documentTab_ && preview_ && previewOptions_ && session_ && (ready_ || session_->CanReplace()) && previewFiles_ == PreviewFiles(*previewOptions_);
    const bool Interacted = interacted_;
    // Ends a running notification before this surface lets go of the session.
    if (session_) session_->SetObserver({}); notified_.reset();
    preview_ = interacted_ = false; if (pressed_) pressed_->stop();
    presentationTrace_.reset();
    lastSearch_.clear(); clipboardToken_.clear();
    timer_->stop(); ready_ = false; preparedSequence_ = 0;
    preparationElapsed_.invalidate(); progress_->hide(); preparationDetail_->clear();
    preparationImage_->clear(); preparationImage_->hide();
    if (anchor_)
    {
        static_cast<WlxAnchor*>(anchor_.data())->closeRequested_ = {};
        static_cast<WlxAnchor*>(anchor_.data())->returnRequested_ = {};
        static_cast<WlxAnchor*>(anchor_.data())->interactionRequested_ = {};
        static_cast<WlxAnchor*>(anchor_.data())->pressed_ = {};
        anchor_->removeEventFilter(this); layout()->removeWidget(anchor_);
    }
    if (controller_) {
        if (!Cache || !controller_->CachePreview(anchor_, session_, *previewOptions_, Interacted)) controller_->Retire(anchor_, session_);
    }
    else if (session_) session_->Close();
    previewOptions_.reset(); anchor_ = nullptr; session_.reset(); status_->setText(tr("뷰어를 닫았습니다.")); static_cast<QStackedLayout*>(layout())->setCurrentWidget(preparation_);
    archiveCloseSequence_ = 0;
}
void QtPluginViewerSurface::RequestArchiveClose()
{
    if (!session_ || archiveCloseSequence_) return;
    const auto Sent = session_->CloseArchive();
    if (Sent.HasValue()) { archiveCloseSequence_ = Sent.Value(); timer_->start(PrepareMs); }
}
bool QtPluginViewerSurface::ReusePreview(const PluginViewerOptions& Options, std::shared_ptr<IContentSource> Source)
{
    if (qEnvironmentVariableIsSet(hc::packages::VerifyEachOpen)
        || !previewOptions_ || !preview_ || !session_ || (!ready_ && !session_->CanReplace()) || interacted_ || previewFiles_ != PreviewFiles(Options)) return false;
    const auto& Previous = *previewOptions_;
    if (!Options.approval_.approved_ || Previous.approval_.reviewed_ != Options.approval_.reviewed_
        || Previous.approval_.granted_ != Options.approval_.granted_ || Previous.applicationRule_ != Options.applicationRule_
        || Previous.detectionOverride_ != Options.detectionOverride_ || Previous.flags_ != Options.flags_
        || Previous.compactPreview_ != Options.compactPreview_) return false;
    if (!OpenPrepared({{std::move(Source), Options.writer_, Options.video_, Options.sessionId_}})) return false;
    previewOptions_ = Options; previewOptions_->purpose_ = ViewerPurpose::QuickPreview; return true;
}
bool QtPluginViewerSurface::OpenPrepared(std::vector<HostedViewerSession::DocumentInput> Inputs)
{
    if (!session_ || (!ready_ && !session_->CanReplace())) return false;
    presentationTrace_=std::make_unique<hc::document::ImageTraceSpan>("viewer.prepare-to-present");
    const auto Name = Inputs.empty() || !Inputs.front().source_ ? QString{} : QString::fromStdString(Inputs.front().source_->Describe().name_);
    auto Queued = session_->OpenDocuments(std::move(Inputs), true);
    if (!Queued.HasValue()) return false;
    preparing_ = false;
    preparedSequence_ = Queued.Value(); ready_ = false; timer_->start(PrepareMs);
    // The preparation time of consecutive replacements counts from the first one, or a held key
    // would keep an outdated document on screen.
    const bool Following = preparationElapsed_.isValid() && !preparedShown_;
    const auto Since = preparationElapsed_;
    beginPreparation(Name);
    if (Following) preparationElapsed_ = Since;
    if (static_cast<QStackedLayout*>(layout())->currentWidget() != anchor_ || preparationElapsed_.elapsed() >= KeepPreviousMs) showPreparation();
    return true;
}
void QtPluginViewerSurface::showPreparation()
{ static_cast<QStackedLayout*>(layout())->setCurrentWidget(preparation_); }
// Keep the native surface attached during recovery without announcing a second Ready signal.
bool QtPluginViewerSurface::IsReady() const { return ready_ && !markdownPending_; }
ViewerSnapshot QtPluginViewerSurface::Snapshot() const
{
    if (session_) return session_->Snapshot();
    ViewerSnapshot Result; Result.status_ = ViewerStatus::Closed; return Result;
}
void QtPluginViewerSurface::beginPreparation(const QString& Name)
{
    markdownPending_ = false;
    loadFailureReported_ = preparedShown_ = false;
    preparationImage_->clear(); preparationImage_->hide();
    status_->setText(tr("파일을 준비하는 중…\n%1").arg(Name));
    progress_->hide();
    progress_->setRange(0, 0);
    preparationDetail_->setText(tr("파일 확인 중"));
    preparationElapsed_.start();
}
void QtPluginViewerSurface::poll()
{
    if (!session_) return;
    const auto Details = session_->Details();
    QString Activity;
    if (Details.resultUnknown_) Activity = tr("요청 결과를 확인할 수 없습니다");
    else if (Details.uiSuspect_) Activity = tr("뷰어 응답 확인 중");
    else if (Details.host_.callerDetached_) Activity = tr("요청 결과를 기다리는 중");
    else if (Details.waitingResponsive_) Activity = tr("뷰어에서 작업을 마칠 때까지 기다리는 중");
    if (activity_ != Activity) {
        activity_ = Activity; setStatusTip(Activity); setAccessibleDescription(Activity);
        emit ActivityChanged(Activity);
    }
    if (archiveCloseSequence_) {
        if (Details.commandSequence_ < archiveCloseSequence_) return;
        archiveCloseSequence_ = 0;
        if (Details.externalArchiveClosed_) {
            static_cast<QStackedLayout*>(layout())->setCurrentWidget(preparation_);
            status_->setText(tr("플러그인이 종료되었습니다. 편집본: %1").arg(Details.externalArchiveDraft_));
        }
        if (Details.commandError_) {
            hc::ui::MessageDialog::warning(this, tr("압축 갱신 실패"),
                tr("편집본을 보존했습니다. 다시 닫기를 실행하면 재시도할 수 있습니다.\n%1\n%2")
                    .arg(Details.externalArchiveDraft_, QString::fromStdString(Details.commandError_->code_)));
            return;
        }
        if (Details.externalArchiveDone_) { timer_->stop(); emit CloseRequested(); return; }
        const auto Decision = hc::ui::MessageDialog::question(this, tr("압축 파일 갱신"),
            tr("플러그인에서 저장한 변경 내용을 압축 파일에 반영하시겠습니까?\n아니요: 저장한 편집본 폐기\n취소: 편집본 보존\n%1").arg(Details.externalArchiveDraft_),
            QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Cancel);
        if (Decision == QMessageBox::Cancel) return;
        const auto Sent = session_->CloseArchive(Decision == QMessageBox::Yes ? 1 : 2);
        if (Sent.HasValue()) archiveCloseSequence_ = Sent.Value();
        return;
    }
    if (Details.externalArchiveClosed_) return;
    if (!ready_ && !preparedShown_ && preparationElapsed_.isValid() && preparationElapsed_.elapsed() >= KeepPreviousMs) showPreparation();
    if (!ready_ && preparationElapsed_.isValid()) {
        QString Stage;
        const auto Phase=Details.preparationStage_;
        if(Phase=="materialize")Stage=tr("파일 준비 중");
        else if(Phase=="host")Stage=tr("뷰어 시작 중");
        else if(Phase=="content")Stage=tr("문서 내용 읽는 중");
        else if(Phase=="verify")Stage=tr("파일 검증 중");
        else Stage=tr("파일 확인 중");
        auto Progress=Details.preparationProgress_;
        if(Phase!="verify")for(const auto& Value:Details.documentState_["documents"].toArray()) {
            const auto Document=Value.toObject(), Preparation=Document["preparation"].toObject();
            if(Document["loading"].toBool()) {
                Stage=Document["path"].toString().endsWith(".zip",Qt::CaseInsensitive) || Document["path"].toString().endsWith(".cbz",Qt::CaseInsensitive)
                    ? tr("압축파일 목록·이미지 확인 중") : tr("문서 내용 읽는 중");
                if(!Preparation.isEmpty()) {
                    OperationContext::Progress P;P.bytesDone_=Preparation["bytesDone"].toInteger();
                    if(Preparation.contains("bytesTotal"))P.bytesTotal_=Preparation["bytesTotal"].toInteger();
                    P.itemsDone_=Preparation["itemsDone"].toInteger();P.itemsTotal_=Preparation["itemsTotal"].toInteger();Progress=P;
                    if(P.itemsTotal_)Stage=tr("이미지 구성 분석 중");
                }
            } else Stage=tr("첫 화면 그리는 중");
            break;
        }
        QString Amount=tr("진행률 계산 중");
        const auto Total=Progress ? (Progress->itemsTotal_ ? Progress->itemsTotal_ : Progress->bytesTotal_.value_or(0)) : 0;
        const auto Done=Progress ? (Progress->itemsTotal_ ? Progress->itemsDone_ : Progress->bytesDone_) : 0;
        if(Total) {
            const auto Percent=int(100.0L * std::min(Done,Total) / Total);
            progress_->setRange(0,100);progress_->setValue(Percent);
            Amount=tr("%1%").arg(Percent);
            if(Progress->itemsTotal_)Amount+=tr(" (%1/%2)").arg(Done).arg(Total);
        } else {
            progress_->setRange(0,0);
            if(Progress && Progress->itemsDone_)Amount=tr("%1개 확인 · 전체 개수 확인 중").arg(Progress->itemsDone_);
        }
        const bool Show=preparationElapsed_.elapsed()>=500;
        preparationDetail_->setText(Show ? tr("%1 · %2 · %3초").arg(Stage,Amount).arg(preparationElapsed_.elapsed()/1000) : Stage);
        progress_->setVisible(Show);
    }
    if(appearancePending_ && Details.documentChannel_ && Details.viewer_.status_ == ViewerStatus::Ready) {
        if(session_->SendDocument({{"action", "setDocumentAppearance"}, {"appearance", hc::document::epubui::Appearance()}}).HasValue()) appearancePending_ = false;
    }
    if (Details.documentChannel_) {
        // A recycled viewer still reports the old close until the replacing open completes.
        if (Details.HasDocumentState(preparedSequence_) && Details.documentState_["closeRequested"].toBool()) {
            timer_->stop();
            emit CloseRequested();
            return;
        }
        const auto Request = Details.documentState_["clipboard"].toObject();
        const auto Token = Request["token"].toString();
        if (!Token.isEmpty() && Token != clipboardToken_) {
            clipboardToken_ = Token; const auto Mode = Request["mode"].toString();
            QJsonObject Reply{{"action", "clipboardResult"}, {"token", Token}, {"accepted", false}};
            auto* Clipboard = QApplication::clipboard();
            if (Mode == "paste" && Clipboard) {
                const auto Text = Clipboard->text();
                if (Text.toUtf8().size() <= 64 * 1024 && !Text.contains(QChar::Null) && Text.isValidUtf16())
                    { Reply["text"] = Text; Reply["accepted"] = true; }
            } else if ((Mode == "copy" || Mode == "cut") && Clipboard) {
                if (Request["mime"].toString() == "text/plain" && Request["text"].toString().toUtf8().size() <= 64 * 1024) {
                    Clipboard->setText(Request["text"].toString()); Reply["accepted"] = true;
                } else if (Request["mime"].toString() == "image/png") {
                    const auto Encoded = Request["bytes"].toString().toLatin1();
                    if (Encoded.size() <= ((hc::document::HostChunkLimit + 2) / 3) * 4) {
                        const auto Bytes = QByteArray::fromBase64(Encoded, QByteArray::AbortOnBase64DecodingErrors);
                        const auto Image = QImage::fromData(Bytes, "PNG");
                        if (!Image.isNull() && quint64(Image.width()) * Image.height() <= 8 * 1024 * 1024) {
                            Clipboard->setImage(Image); Reply["accepted"] = true;
                        }
                    }
                }
            }
            auto Sent = session_->SendDocument(Reply);
            if (!Sent.HasValue()) clipboardToken_.clear();
        }
    }
    const bool Extracting = Details.frontSequence_ && Details.frontSequence_ == preparedSequence_ && !Details.frontImage_.isEmpty();
    if (!ready_ && Details.documentChannel_ && (Details.HasDocumentState(preparedSequence_) || Extracting)
        && preparationImage_->isHidden()) {
        const auto Image = Extracting ? hc::document::DecodeLoadingImageFrame(Details.frontImage_, hc::document::FrontImageExtent)
            : hc::document::DecodeLoadingImageFrame(Details.documentState_["loadingImage"].toObject());
        if (!Image.isNull()) {
            preparationImage_->setPixmap(QPixmap::fromImage(Image));
            preparationImage_->show();
            hc::document::ImageTraceSpan FirstImage("viewer.first-image-preview");
        }
    }
    if (!ready_ && Details.documentChannel_ && Details.HasDocumentState(preparedSequence_) && !Details.child_.isEmpty()) {
        for (const auto& Item : Details.documentState_["documents"].toArray()) {
            if (!Item.toObject()["textPresentationReady"].toBool()) continue;
            if (std::exchange(preparedShown_, true)) break;
            static_cast<QStackedLayout*>(layout())->setCurrentWidget(anchor_); layout()->activate(); resizeNative();
            if (presentationTrace_) { hc::document::ImageTraceSpan FirstText("viewer.first-text-prefix"); presentationTrace_.reset(); }
            break;
        }
    }
    bool ContentReady = Details.viewer_.status_ == ViewerStatus::Ready
        && (Details.documentChannel_ ? Details.HasDocumentState(preparedSequence_) : Details.commandSequence_ >= preparedSequence_);
    // 문서를 연 뒤에 거절된 명령(고친 문서 닫기 등)은 여는 데 실패한 것이 아니다. 고치던 화면을 그대로 둔다.
    // 화면이 준비되기 전에도 문서가 열려 있으면 마찬가지다.
    const bool Unopened = Details.commandSequence_ == preparedSequence_ || Details.documentState_["documents"].toArray().isEmpty();
    if (!ready_ && preparedSequence_ && Details.commandSequence_ >= preparedSequence_ && Details.commandError_ && Unopened) {
        preparedSequence_ = 0; timer_->stop(); progress_->hide(); preparationDetail_->clear(); status_->setText(tr("문서를 열 수 없습니다.")); showPreparation();
        emit Failed(QString::fromStdString(Details.commandError_->code_)); return;
    }
    if (Details.documentChannel_ && Details.HasDocumentState(preparedSequence_)) {
        for (const auto& Item : Details.documentState_["documents"].toArray()) {
            const auto Record = Item.toObject();
            const auto Failure = Record["error"].toString();
            // A save conflict is a live document state, not a failed viewer.
            // Keep polling so the user can resolve it and save again.
            if (ready_ && Record["lifecycle"].toString() != "failed") continue;
            if (Failure.isEmpty() && Record["lifecycle"].toString() != "failed") continue;
            if (loadFailureReported_) break;
            loadFailureReported_ = true;
            preparedSequence_ = 0; timer_->stop(); progress_->hide(); preparationDetail_->clear(); showPreparation();
            const auto Reason = Failure.isEmpty() ? tr("문서 읽기 실패") : Failure;
            status_->setText(tr("문서를 열 수 없습니다: %1").arg(hc::ui::ErrorText(Reason)));
            emit Failed(Reason); return;
        }
    }
    QJsonObject ActiveView;
    if(ContentReady&&Details.documentChannel_){
        const auto Documents=Details.documentState_["documents"].toArray();
        markdownPending_ = false;
        ContentReady=preparing_ ? Documents.isEmpty() && Details.documentState_["idle"].toBool() : !Documents.isEmpty();
        for(const auto& Item:Documents){
            const auto Record=Item.toObject();
            if (Record["documentId"] == Details.documentState_["activeDocumentId"])
            {
                ActiveView = Record["view"].toObject();
                // 이름과 고침 표시도 보기의 일부로 본다. 도구 줄과 탭 이름이 따라 바뀐다.
                ActiveView["hc.document"] = QJsonArray{Record["path"], Record["displayName"], Record["dirty"]};
                markdownPending_ = ActiveView["markdown"].toObject()["pending"].toBool();
            }
            const bool EpubSource=Record["view"].toObject()["viewId"]=="epub" && Record["sourceReady"].toBool()
                && !Record["canSave"].toBool() && !Record["canSaveAs"].toBool();
            // Retired-tab recovery cleanup must not hide an already attached text document.
            const bool Detached = !Record["sessionId"].toString().isEmpty() && !Record["originalComparison"].toString().isEmpty();
            ContentReady &= (Detached || !Record["sourceToken"].toString().isEmpty()) && (EpubSource || Record["imagePresentationReady"].toBool() ||
                ((Record["view"].toObject()["viewId"] == "text" || Details.documentState_["idle"].toBool())
                    && !Record["loading"].toBool() && Record["lifecycle"].toString()=="ready"));
        }
    }
    if (ready_ && Details.documentChannel_ && !Details.idle_) {
        syncFullscreen();
        const auto Request = Details.documentState_["hostRequest"].toObject();
        if (const int Token = Request["token"].toInt(); Token != hostRequest_) {
            hostRequest_ = Token;
            // The receiver moves windows and may replace this document. Leave the poll first.
            QMetaObject::invokeMethod(this, [this, Id = session_->Snapshot().id_, Enter = Request["enter"].toBool()] {
                if (session_ && session_->Snapshot().id_ == Id) emit FullscreenRequested(Enter);
            }, Qt::QueuedConnection);
        }
    }
    if (ContentReady && ready_ && !Details.idle_ && lastView_ != ActiveView) {
        lastView_ = ActiveView;
        emit DocumentViewChanged();
        return;
    }
    if (ContentReady && !ready_)
    {
        lastView_ = ActiveView;
        previewWheel_ = 0;
        presentationTrace_.reset();
        ready_ = preparedShown_ = true; timer_->start(IdleMs);
        // A recycled helper keeps counting its requests; only later ones belong to this document.
        hostRequest_ = Details.documentState_["hostRequest"].toObject()["token"].toInt();
        fullscreenPending_ = fullscreen_;
        if (Details.documentChannel_) syncFullscreen();
        static_cast<QStackedLayout*>(layout())->setCurrentWidget(anchor_);layout()->activate(); resizeNative();
        // Focus may arrive while content is still being materialized; replay
        // the current Qt focus after the worker publishes the native window.
        if ((!preview_ || interacted_) && isVisible() && (hasFocus() || (anchor_ && anchor_->hasFocus()))) session_->Focus();
        emit Ready(QString::fromStdString(Details.viewer_.id_)); return;
    }
    if (!Details.idle_) return;
    timer_->stop(); progress_->hide(); preparationDetail_->clear(); ready_ = false;static_cast<QStackedLayout*>(layout())->setCurrentWidget(preparation_);
    // NoMatch is published after host/lease cleanup. Failure and cancellation
    // must never initiate another read through the builtin fallback.
    if (Details.noMatch_) { emit NoMatch(); return; }
    if (Details.viewer_.status_ == ViewerStatus::Failed)
    {
        status_->setText(tr("뷰어를 열 수 없습니다. 플러그인 설정과 파일을 확인하세요."));
        auto Error = QString::fromStdString(Details.viewer_.error_ ? Details.viewer_.error_->code_ : "viewer-failed");
        if (Details.externalArchive_) Error += tr("\n보존한 압축 편집본: %1").arg(Details.externalArchiveDraft_);
        emit Failed(Error);
    }
    else status_->setText(tr("뷰어를 닫았습니다."));
}
void QtPluginViewerSurface::resizeNative()
{
    if (!session_ || !anchor_) return;
    const auto& Theme = fm::style::ThemeManager::instance();
    session_->Resize(qRound(anchor_->width() * anchor_->devicePixelRatioF()), qRound(anchor_->height() * anchor_->devicePixelRatioF()),
                     Theme.monoFontFamily(), Theme.monoFontPx());
}
bool QtPluginViewerSurface::eventFilter(QObject* Object, QEvent* Event)
{
    if (Object == anchor_)
    {
        if (Event->type() == QEvent::Resize || Event->type() == QEvent::DevicePixelRatioChange
            || (documentTab_ && Event->type() == QEvent::Show)) resizeNative();
        // 명시적으로 들어가기 전까지 네이티브 자식은 비활성이다. 이때 부모에 도착한
        // 휠과 쪽 키만 전달한다. 연속 입력은 뷰어의 최신 쪽을 기준으로 이동한다.
        if (session_ && ready_ && !documentTab_ && previewOptions_ && previewOptions_->compactPreview_
            && (Event->type() == QEvent::Wheel || Event->type() == QEvent::KeyPress)) {
            const auto Kind = lastView_["viewId"].toString();
            int Delta = 0;
            if (Event->type() == QEvent::Wheel) {
                const auto* Wheel = static_cast<QWheelEvent*>(Event);
                const int Y = Wheel->angleDelta().y();
                if ((Kind == "pdf" || Kind == "pptx") && Wheel->modifiers() == Qt::NoModifier && Y) {
                    if ((previewWheel_ < 0) != (Y < 0)) previewWheel_ = 0;
                    previewWheel_ += qBound(-14400,Y,14400);
                    Delta = -previewWheel_ / 120;
                    previewWheel_ %= 120;
                    if (!Delta) return true;
                }
            } else {
                const auto* Key = static_cast<QKeyEvent*>(Event);
                if ((Kind == "xlsx" && Key->modifiers() == Qt::ControlModifier)
                    || ((Kind == "pdf" || Kind == "docx" || Kind == "pptx") && Key->modifiers() == Qt::NoModifier))
                    Delta = Key->key() == Qt::Key_PageDown ? 1 : Key->key() == Qt::Key_PageUp ? -1 : 0;
            }
            if (Delta) {
                const auto Id = session_->Details().documentState_["activeDocumentId"].toString();
                if (Kind != "pdf")
                    return session_->SendDocument({{"action","office.step"},{"documentId",Id},{"delta",Delta > 0 ? 1 : -1}}).HasValue();
                return session_->SendDocument({{"action","pdf.step"},{"documentId",Id},{"delta",Delta}}).HasValue();
            }
        }
        if (Event->type() == QEvent::MouseButtonPress && preview_) EnterPreview();
        if (Event->type() == QEvent::FocusIn && session_ && ready_ && isVisible() && (!preview_ || interacted_)) session_->Focus();
    }
    return QWidget::eventFilter(Object, Event);
}
void QtPluginViewerSurface::focusInEvent(QFocusEvent* Event)
{
    if (preview_ && (Event->reason() == Qt::TabFocusReason || Event->reason() == Qt::BacktabFocusReason
        || Event->reason() == Qt::MouseFocusReason)) interacted_ = true;
    if (session_ && ready_ && isVisible() && (!preview_ || interacted_)) session_->Focus();
    QWidget::focusInEvent(Event);
}
void QtPluginViewerSurface::EnterPreview()
{
    if (!preview_) return;
    interacted_ = true;
    if (session_ && ready_ && isVisible()) session_->Focus();
}
bool QtPluginViewerSurface::pressThrough(QPoint Screen, bool Right)
{
    // Only the built-in viewer is disabled until the user enters it. Every other child gets its own press.
    if (!preview_ || !previewOptions_ || !session_ || !ready_ || !isVisible()
        || !session_->Press(Screen.x(), Screen.y(), Right).HasValue()) return false;
    interacted_ = true;
    if (!pressed_) {
        pressed_ = new QTimer(this); pressed_->setInterval(15);
        connect(pressed_, &QTimer::timeout, this, [this] {
            // Moving the keyboard during the press makes Qt in the viewer drop the click.
            if (GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000) return;
            pressed_->stop();
            if (hasFocus()) EnterPreview(); else setFocus(Qt::MouseFocusReason);
        });
    }
    // A context menu opens on the release, so the right button enters at once.
    if (Right) { pressed_->stop(); if (hasFocus()) EnterPreview(); else setFocus(Qt::MouseFocusReason); }
    else pressed_->start();
    return true;
}
void QtPluginViewerSurface::LeavePreview()
{
    if (!preview_) return;
    interacted_ = false;
    // Binding the keys again also makes the host report the next click or key.
    SetReturnKey(returnKey_);
}
void QtPluginViewerSurface::SetFullscreen(bool Active, const QString& Key)
{
    if (fullscreen_ == Active && fullscreenKey_ == Key) return;
    fullscreen_ = Active; fullscreenKey_ = Key; fullscreenPending_ = true;
    if (session_ && ready_ && session_->Details().documentChannel_) syncFullscreen();
}
void QtPluginViewerSurface::syncFullscreen()
{
    if (!fullscreenPending_ || !session_) return;
    if (session_->SendDocument({{"action", "hostFullscreen"}, {"active", fullscreen_}, {"key", fullscreenKey_}}).HasValue()) fullscreenPending_ = false;
}
void QtPluginViewerSurface::SetReturnKey(QKeyCombination Key)
{
    returnKey_ = Key;
    if (!session_ || !preview_) return;
    const auto Code = int(Key.key());
    quintptr Virtual = Code >= Qt::Key_F1 && Code <= Qt::Key_F24 ? VK_F1 + Code - Qt::Key_F1
        : Code >= Qt::Key_A && Code <= Qt::Key_Z ? Code : Code >= Qt::Key_0 && Code <= Qt::Key_9 ? Code : 0;
    if (!Virtual && Code >= 32 && Code < 127) {
        const auto Mapped = VkKeyScanW(wchar_t(Code));
        if (Mapped != -1) Virtual = LOBYTE(Mapped);
    }
    if (!Virtual) switch (Code) {
    case Qt::Key_Escape: Virtual = VK_ESCAPE; break;
    case Qt::Key_Tab: Virtual = VK_TAB; break;
    case Qt::Key_Return: case Qt::Key_Enter: Virtual = VK_RETURN; break;
    case Qt::Key_Backspace: Virtual = VK_BACK; break;
    case Qt::Key_Delete: Virtual = VK_DELETE; break;
    case Qt::Key_Insert: Virtual = VK_INSERT; break;
    case Qt::Key_Home: Virtual = VK_HOME; break;
    case Qt::Key_End: Virtual = VK_END; break;
    case Qt::Key_PageUp: Virtual = VK_PRIOR; break;
    case Qt::Key_PageDown: Virtual = VK_NEXT; break;
    case Qt::Key_Left: Virtual = VK_LEFT; break;
    case Qt::Key_Right: Virtual = VK_RIGHT; break;
    case Qt::Key_Up: Virtual = VK_UP; break;
    case Qt::Key_Down: Virtual = VK_DOWN; break;
    default: break;
    }
    const auto Mods = Key.keyboardModifiers();
    const quintptr Bits = (Mods.testFlag(Qt::ControlModifier) ? 1 : 0) | (Mods.testFlag(Qt::AltModifier) ? 2 : 0) | (Mods.testFlag(Qt::ShiftModifier) ? 4 : 0)
        | (Mods.testFlag(Qt::MetaModifier) ? 8 : 0);
    session_->SetReturnKey(unsigned(Virtual), unsigned(Bits), RegisterWindowMessageW(WlxReturnMessage),
        RegisterWindowMessageW(WlxInteractionMessage));
}
bool QtPluginViewerSurface::WasInteracted() const
{
    return interacted_;
}
void QtPluginViewerSurface::Execute(const QString& Command)
{
    if (!session_) return;
    if (Command == "force-stop") {
        if (hc::ui::MessageDialog::question(this, tr("뷰어 강제 종료"),
            tr("저장하지 않은 변경 내용과 실행 중인 요청의 결과를 잃을 수 있습니다. 이 뷰어를 강제로 종료하시겠습니까?"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes) session_->ForceStop();
        return;
    }
    if (Command == "cancel") { Close(); return; }
    if (session_->Details().documentChannel_) {
        auto State = session_->Details().documentState_;
        const auto Id = State["activeDocumentId"].toString();
        if (Command == "copy") session_->SendDocument({{"action", "clipboard"}, {"documentId", Id}, {"mode", "copy"}});
        else if (Command == "select-all") session_->SendDocument({{"action", "selectAll"}, {"documentId", Id}});
        return;
    }
    if (Command == "copy") session_->SendCommand(1, 0);
    else if (Command == "select-all") session_->SendCommand(3, 0);
}
bool QtPluginViewerSurface::CanSearch() const
{
    if (!session_) return false; if (session_->Details().documentChannel_) return true; const auto Commands = session_->Commands(); return std::ranges::find(Commands, "find") != Commands.end();
}
void QtPluginViewerSurface::Search(const QString& Text, bool Backward)
{
    if (!session_) return;
    if (session_->Details().documentChannel_) {
        const auto State = session_->Details().documentState_; const auto Id = State["activeDocumentId"].toString();
        QString View; for (const auto& Item : State["documents"].toArray()) if (Item.toObject()["documentId"].toString() == Id) View = Item.toObject()["view"].toObject()["viewId"].toString();
        session_->SendDocument({{"action", View == "pdf" ? "pdf.search" : "text.find"}, {"documentId", Id}, {"text", Text}, {"backward", Backward}}); return;
    }
    const auto Result = session_->Search(Text, (Backward ? 8 : 0) | (Text != lastSearch_ ? 1 : 0));
    if (Result.HasValue()) lastSearch_ = Text;
    if (!Result.HasValue()) status_->setText(hc::ui::ErrorText(Result.Failure()));
}

Result<std::uint64_t> QtPluginViewerSurface::SendDocument(QJsonObject Request)
{
    if (!session_) return Error{ErrorCategory::Unavailable,"document-channel-not-ready"};
    const bool Closing = Request["action"] == "requestViewerClose";
    auto Sent = session_->SendDocument(std::move(Request));
    if (Closing && Sent.HasValue()) timer_->start(PrepareMs);
    return Sent;
}
Result<std::uint64_t> QtPluginViewerSurface::OpenDocuments(std::vector<HostedViewerSession::DocumentInput> Inputs)
{ if (!session_) return Error{ErrorCategory::Unavailable,"document-channel-not-ready"}; return session_->OpenDocuments(std::move(Inputs)); }
