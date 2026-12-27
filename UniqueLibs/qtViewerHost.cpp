#include "qtViewerHost.hpp"
#include "qtViewerProvider.hpp"
#include "packageVerification.hpp"
#include "qtMessageDialog.hpp"
#include "commonLibs/layout/productLayout.hpp"
#include "commonLibs/document/documentFormatSupport.hpp"
#include "commonLibs/document/documentStateProgress.hpp"
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDialog>
#include <QMessageBox>
#include <QTimer>
#include <QVBoxLayout>
#include <QJsonArray>
#include <QCoreApplication>
#include "storageProviders.hpp"
#include "pluginHost/manifestFile.hpp"
#include <QPushButton>
#include <QApplication>
#include <algorithm>
#include <QKeyEvent>
#include <qt_windows.h>
#include "qtPluginReview.hpp"

namespace {
void ViewerActivity(QWidget* Window, const QString& Text)
{
    const auto Previous = Window->property("hc.viewer.activity").toString();
    auto Title = Window->windowTitle();
    if (!Previous.isEmpty() && Title.endsWith(" · " + Previous)) Title.chop(Previous.size() + 3);
    Window->setProperty("hc.viewer.activity", Text);
    Window->setWindowTitle(Text.isEmpty() ? Title : Title + " · " + Text);
}
// The session prepares further inputs itself, before the helper's state can show them.
QJsonObject SessionProgress(const hc::plugins::PluginViewerDetails& Details)
{
    QJsonObject Value{{"stage", Details.preparationStage_}, {"command", qint64(Details.commandSequence_)}};
    if (const auto& Progress = Details.preparationProgress_) {
        Value["bytes"] = qint64(Progress->bytesDone_);
        Value["items"] = qint64(Progress->itemsDone_);
    }
    return Value;
}
class ViewerDialog final : public QDialog {
public:
    using QDialog::QDialog;
    std::function<void()> escape_;
    std::function<bool()> closeRequested_;
    void RememberPreviousWindow() {
        previousWindow_ = GetForegroundWindow();
        previousFocus_ = QApplication::focusWidget();
        if (previousFocus_ && reinterpret_cast<HWND>(previousFocus_->window()->winId()) != previousWindow_) previousFocus_ = nullptr;
    }
    void done(int Result) override { returnFocus([&] { QDialog::done(Result); }); }
    // Hide without QDialog::done(): since Qt 6.3 it closes the window, which destroys
    // the HWND together with the helper's foreign child windows a warm viewer keeps.
    void Dismiss(bool Restore = true) { returnFocus([&] { hide(); }, Restore); }
    // Connections of one use (warm or document). Replacing it disconnects them.
    QObject* NewPhase() { delete phase_.data(); phase_ = new QObject(this); return phase_; }
protected:
    void closeEvent(QCloseEvent* Event) override {
        if (closeRequested_ && !closeRequested_()) { Event->ignore(); return; }
        QDialog::closeEvent(Event);
    }
    void keyPressEvent(QKeyEvent* Event) override {
        if (Event->key() == Qt::Key_Escape && Event->modifiers() == Qt::NoModifier && escape_) {
            if (!Event->isAutoRepeat()) escape_();
            Event->accept(); return;
        }
        QDialog::keyPressEvent(Event);
    }
private:
    void returnFocus(const std::function<void()>& Hide, bool Authorized = true) {
        const auto Root = reinterpret_cast<HWND>(winId());
        const auto Foreground = GetForegroundWindow();
        // A separate viewer may already have returned activation to its owner
        // before its close notification arrives. Restore native input focus too.
        const bool Restore = Authorized && (Foreground == Root || Foreground == previousWindow_ || (Foreground && IsChild(Root, Foreground)));
        const auto Previous = previousWindow_;
        const auto Focus = previousFocus_;
        auto* Owner = parentWidget();
        Hide();
        if (!Restore || !Owner || !Previous || Previous == Root || !IsWindow(Previous)) return;
        // The foreign viewer input queue may detach after the dialog hides.
        // Retry briefly, but stop immediately if the user activates another app.
        auto* Timer = new QTimer(Owner); Timer->setInterval(25);
        QObject::connect(Timer, &QTimer::timeout, Timer, [Timer, Previous, Focus, Root, Attempts = 0]() mutable {
            const auto Current = GetForegroundWindow();
            if (!IsWindow(Previous) || ++Attempts > 40 || (Current != Previous && Current != Root)) {
                Timer->stop(); Timer->deleteLater(); return;
            }
            SetForegroundWindow(Previous);
            if (GetForegroundWindow() != Previous) return;
            if (Focus && Focus->isVisible() && Focus->isEnabled()) {
                QApplication::setActiveWindow(Focus->window());
                Focus->clearFocus(); Focus->setFocus(Qt::OtherFocusReason);
                // Keep alien Qt widgets on their existing native ancestor.
                // Creating an HWND here changes the input hierarchy during close.
                const auto NativeFocus = reinterpret_cast<HWND>(Focus->effectiveWinId());
                if (GetForegroundWindow() != Previous) return;
                if (NativeFocus) SetFocus(NativeFocus);
                if (!Focus->hasFocus() || !NativeFocus || GetFocus() != NativeFocus) return;
            }
            Timer->stop(); Timer->deleteLater();
        });
        Timer->start();
    }
    HWND previousWindow_ = nullptr;
    QPointer<QWidget> previousFocus_;
    QPointer<QObject> phase_;
};
}


QtViewerHost::QtViewerHost(QWidget* Main, hc::plugins::PluginViewerService::MaterializerFactory Factory,
    QtViewerSurface::ViewerChoices Choices, QtViewerSurface::ViewerSelection Selection) : QObject(Main), main_(Main),
    service_(std::make_unique<hc::viewer::ViewerService>(hc::viewer::MakeBuiltinViewerRegistry()))
{
    if (Factory) pluginViewer_ = std::make_unique<QtPluginViewerController>(Main, std::move(Factory));
    choices_ = std::move(Choices);
    selection_ = std::move(Selection);
    setObjectName("hc.viewer.host"); Main->installEventFilter(this);
    closeTimer_ = new QTimer(this); closeTimer_->setInterval(16);
    connect(closeTimer_, &QTimer::timeout, this, [this] {
        service_->Collect();
        if (!IsIdle()) return;
        closeTimer_->stop();
        if (main_) {
            main_->setProperty("hc.viewer.closePending", false);
            if (auto Retry = std::exchange(retryClose_, {})) Retry();
            else main_->close();
        }
    });
}
QtViewerHost::~QtViewerHost()
{
    // Normal window closure reaches here after the close-event drain. Parent
    // destruction without a close event still cancels and joins owned work.
    CloseAll();
}
QtViewerSurface* QtViewerHost::CreateSurface(QWidget* Parent)
{
    std::erase_if(surfaces_, [](const auto& Surface) { return Surface.isNull(); });
    auto* Surface = new QtViewerSurface(*service_, Parent); surfaces_.push_back(Surface);
    if (pluginViewer_) Surface->ConfigurePlugins(pluginViewer_.get(), choices_, selection_);
    connect(Surface, &QtViewerSurface::LinkRequested, Surface, [Surface](const QUrl& Url) {
        if (!Url.isValid() || (Url.scheme() != "https" && Url.scheme() != "http") || Url.host().isEmpty()) return;
        auto* Prompt = new hc::ui::MessageDialog(QMessageBox::Question, tr("외부 링크 열기"), tr("브라우저에서 다음 주소를 여시겠습니까?"),
            QMessageBox::Yes | QMessageBox::No, Surface);
        Prompt->setAttribute(Qt::WA_DeleteOnClose); Prompt->setTextFormat(Qt::PlainText);
        Prompt->setInformativeText(Url.toDisplayString()); Prompt->setDefaultButton(QMessageBox::No);
        connect(Prompt, &QDialog::finished, Surface, [Guard = QPointer<QtViewerSurface>(Surface), Url](int Answer) {
            if (Guard && Guard->IsReady() && Answer == QMessageBox::Yes) QDesktopServices::openUrl(Url);
        });
        Prompt->open();
    });
    return Surface;
}
QDialog* QtViewerHost::OpenFull(std::shared_ptr<hc::storage::IContentSource> Source)
{
    auto* Window = new QDialog(main_); Window->setObjectName("hc.viewer.full"); Window->setAttribute(Qt::WA_DeleteOnClose);
    Window->setWindowTitle(tr("내장 뷰어")); Window->resize(960, 680);
    auto* Layout = new QVBoxLayout(Window); Layout->setContentsMargins(0, 0, 0, 0);
    auto* Surface = CreateSurface(Window); Layout->addWidget(Surface);
    connect(Surface, &QtViewerSurface::CloseRequested, Window, &QDialog::close);
    connect(Surface, &QtViewerSurface::ActivityChanged, Window, [Window](const QString& Text) { ViewerActivity(Window, Text); });
    connect(Window, &QDialog::finished, Surface, [Surface] { Surface->Close(); });
    connect(Surface, &QtViewerSurface::Ready, Window, [Window, Surface] { Window->setWindowTitle(QString::fromStdString(Surface->Snapshot().source_.name_) + tr(" — 읽기 전용")); });
    Surface->Open(std::move(Source)); Window->show(); return Window;
}
void QtViewerHost::HoldPreview(QWidget* Owner) { if (pluginViewer_) pluginViewer_->HoldPreview(Owner); }
void QtViewerHost::PreparePlugin(hc::plugins::PluginViewerOptions Options)
{
    if (qEnvironmentVariableIsSet(hc::packages::VerifyEachOpen)
        || closing_ || !pluginViewer_ || preparedWindow_ || !Options.approval_.approved_
        || Options.approval_.reviewed_.id_ != "builtin.hyperviewer"
        || Options.approval_.reviewed_.compatibility_ != "hyperviewer-v1"
        || QFileInfo(Options.binaryPath_).canonicalFilePath() != QFileInfo(QCoreApplication::applicationDirPath() + '/'
            + hc::layout::HyperViewerPackage + "/HyperViewer.dll").canonicalFilePath()) return;
    // Warm exactly one isolated, pinned package. It has no user document and
    // keeps its native parent for adoption, so no reparenting or new HWND grant
    // is needed on F3. CloseAll cancels it like every other viewer session.
    preparedOptions_ = Options;
    auto* Window = new ViewerDialog(main_); Window->resize(1100,760);
    Window->winId(); // Pin the hidden dialog root before granting native access.
    auto* Layout = new QVBoxLayout(Window); Layout->setContentsMargins(0,0,0,0);
    auto* Surface = new QtPluginViewerSurface(pluginViewer_.get(),Window); Layout->addWidget(Surface);
    parkPrepared(Window, Surface);
    Surface->Prepare(std::move(Options));
}
bool QtViewerHost::matchesPrepared(const hc::plugins::PluginViewerOptions& Options) const
{
    return !qEnvironmentVariableIsSet(hc::packages::VerifyEachOpen)
        && preparedOptions_ && Options.approval_.approved_ && preparedOptions_->approval_.reviewed_ == Options.approval_.reviewed_
        && preparedOptions_->approval_.granted_ == Options.approval_.granted_
        && preparedOptions_->approval_.allowInProcess_ == Options.approval_.allowInProcess_
        && preparedOptions_->limits_ == Options.limits_ && preparedOptions_->purpose_ == Options.purpose_
        && preparedOptions_->defaultIniPath_ == Options.defaultIniPath_
        && preparedOptions_->binaryPath_ == Options.binaryPath_ && preparedOptions_->manifestPath_ == Options.manifestPath_
        && preparedOptions_->executable_ == Options.executable_ && preparedOptions_->flags_ == Options.flags_;
}
void QtViewerHost::parkPrepared(QDialog* Dialog, QtPluginViewerSurface* Surface)
{
    auto* Window = static_cast<ViewerDialog*>(Dialog); auto* Phase = Window->NewPhase();
    Window->escape_ = {}; Window->closeRequested_ = {}; Window->setObjectName("hc.document.prepared");
    // Warm windows stay hidden and are deleted explicitly; the surface destructor closes the session.
    Window->setAttribute(Qt::WA_DeleteOnClose, false); Window->setAttribute(Qt::WA_ShowWithoutActivating);
    preparedWindow_ = Window; preparedSurface_ = Surface;
    connect(Surface, &QtPluginViewerSurface::Failed, Phase, [this, Window] {
        if (preparedWindow_ != Window) return;
        preparedWindow_ = nullptr; preparedSurface_ = nullptr; Window->deleteLater();
    });
}
void QtViewerHost::retirePlugin(QDialog* Window, QtPluginViewerSurface* Surface, bool Recyclable)
{
    // ESC closed every document but left the helper running. Keep it as the
    // next warm viewer instead of starting another helper for the next F3.
    const auto Details = Surface->Details();
    if (Recyclable && !qEnvironmentVariableIsSet(hc::packages::VerifyEachOpen)
        && !closing_ && Surface->IsReady() && Details.documentChannel_
        && Details.documentState_["closeRequested"].toBool() && (!preparedSurface_ || !preparedSurface_->IsReady()))
        {
            if (preparedWindow_) preparedWindow_->deleteLater(); // A slower, still starting warm viewer.
            parkPrepared(Window, Surface);
            // ESC already closed the documents. Keep that empty workspace; the next
            // OpenDocuments clears closeRequested without inventing a placeholder.
            return;
        }
    Surface->Close(); Window->deleteLater();
}
QDialog* QtViewerHost::OpenPlugin(hc::plugins::PluginViewerOptions Options,
    std::vector<hc::plugins::HostedViewerSession::DocumentInput> Inputs, const QString& Title,
    std::function<void(bool, const QString&)> Completion,
    std::function<std::vector<hc::plugins::PluginViewerOptions>()> AutomaticViewers)
{
    if (!pluginViewer_ || Inputs.empty()) return nullptr;
    const bool Recyclable = matchesPrepared(Options);
    const bool Standalone = Options.approval_.reviewed_.compatibility_ == "hyperviewer-v1";
    const bool EpubStandalone = Standalone && Completion && std::any_of(Inputs.begin(), Inputs.end(), [](const auto& Input) {
        return Input.source_ && QFileInfo(QString::fromStdString(Input.source_->Describe().name_)).suffix().compare("epub", Qt::CaseInsensitive) == 0;
    });
    // The standalone viewer owns the visible window. Showing its hidden
    // transport dialog first causes a second activation and a visible flash.
    const bool DirectText = Standalone && Completion && std::all_of(Inputs.begin(), Inputs.end(), [](const auto& Input) {
        if (!Input.source_) return false;
        const auto Entry = Input.source_->Describe();
        return !Entry.directory_ && hc::document::IsPlainTextOrMarkdown(QFileInfo(QString::fromStdString(Entry.name_)).suffix().toLower());
    });
    const bool DirectVideo = Standalone && Completion && std::all_of(Inputs.begin(), Inputs.end(), [](const auto& Input) {
        if (!Input.source_) return false;
        const auto Entry = Input.source_->Describe();
        if (Entry.directory_ || Entry.locator_.kind_ != hc::storage::LocatorKind::Local
            || (Entry.attributes_ & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        const auto Suffix = QFileInfo(QString::fromStdString(Entry.name_)).suffix().toLower().toStdString();
        const auto& Extensions = hc::document::VideoDocumentExtensions;
        return !Input.video_.isEmpty() || std::ranges::find(Extensions, Suffix) != Extensions.end();
    });
    // 로컬 재생기는 비동기로 열린다. 임시 파일을 가져오는 동안에는 진행과 취소 창을 유지한다.
    const bool HideTransport = EpubStandalone || DirectText || DirectVideo;
    if(EpubStandalone) {
        const auto Complete=std::move(Completion);
        const QPointer<QtViewerHost> Guard(this);
        Completion=[Guard,Complete](bool Ready,const QString& Error){
            Complete(Ready,Error);
            if(Guard && Ready && Guard->preparedOptions_ && !Guard->preparedWindow_ && !Guard->closing_)
                QTimer::singleShot(500,Guard,[Guard]{if(Guard && Guard->preparedOptions_ && !Guard->preparedWindow_ && !Guard->closing_)Guard->PreparePlugin(*Guard->preparedOptions_);});
        };
    }
    const auto Warm = Recyclable && preparedWindow_ && preparedSurface_ ? preparedSurface_->Snapshot().status_ : hc::viewer::ViewerStatus::Closed;
    const bool Prepared = Warm == hc::viewer::ViewerStatus::Ready && preparedSurface_->IsReady();
    // A warm viewer that is still starting is ready sooner than a cold start:
    // adopt it now and open the documents on its first Ready.
    const bool Pending = !Prepared && (Warm == hc::viewer::ViewerStatus::Loading || Warm == hc::viewer::ViewerStatus::Ready);
    auto* Window = Prepared || Pending ? static_cast<ViewerDialog*>(preparedWindow_.data()) : new ViewerDialog(main_);
    // Capture the caller before opening/presenting can change activation.
    Window->RememberPreviousWindow();
    auto* Surface = Prepared || Pending ? preparedSurface_.data() : nullptr;
    if (Prepared || Pending) { preparedWindow_ = nullptr; preparedSurface_ = nullptr; Window->setAttribute(Qt::WA_ShowWithoutActivating, false); }
    // Closing goes through retirePlugin, which may keep the window as the next warm viewer.
    auto* Phase = Window->NewPhase();
    Window->setObjectName("hc.document.workspace"); Window->setAttribute(Qt::WA_DeleteOnClose, false);
    Window->setWindowTitle(Title); Window->resize(1100, 760);
    if (!Surface) {
        auto* Layout = new QVBoxLayout(Window); Layout->setContentsMargins(0, 0, 0, 0);
        Surface = new QtPluginViewerSurface(pluginViewer_.get(), Window); Layout->addWidget(Surface);
    }
    if (Options.approval_.reviewed_.compatibility_ == "hyperviewer-v1")
        Window->escape_ = [Surface] { if (Surface->IsReady()) Surface->SendDocument({{"action", "escape"}}); };
    Window->closeRequested_ = [Surface, Sequence = std::uint64_t(0)]() mutable {
        const auto Details = Surface->Details();
        if (!Details.documentChannel_ || Details.idle_ || (Details.host_.processId_ && !Details.host_.running_)
            || Details.documentState_["closeRequested"].toBool()) return true;
        if (Sequence && Details.commandSequence_ < Sequence) return false;
        const auto Sent = Surface->SendDocument({{"action", "requestViewerClose"}});
        if (Sent.HasValue()) Sequence = Sent.Value();
        return false;
    };
    const auto Expected = Inputs.size();
    auto PreparedInputs = Prepared || Pending ? Inputs : std::vector<hc::plugins::HostedViewerSession::DocumentInput>{};
    Options.video_ = Inputs.front().video_;
    Options.writer_ = Inputs.front().writer_; auto First = Inputs.front().source_; Inputs.erase(Inputs.begin());
    if (Prepared || Pending) Inputs.clear();
    // Any other close destroyed the HWND, so only the helper's accepted close can recycle.
    connect(Window, &QDialog::finished, Phase, [this, Window, Surface] { retirePlugin(Window, Surface, false); });
    connect(Surface, &QtPluginViewerSurface::CloseRequested, Phase, [this, Window, Surface, Recyclable, Standalone] {
        // The standalone helper snapshots ownership before hiding. A background
        // close must not restore an old input widget over the user's new focus.
        Window->Dismiss(!Standalone || Surface->Details().documentState_["closeForeground"].toBool());
        retirePlugin(Window, Surface, Recyclable);
    });
    connect(Surface, &QtPluginViewerSurface::ActivityChanged, Phase, [Window](const QString& Text) { ViewerActivity(Window, Text); });
    // Only automatic single-file F3 requests can fall through. Explicit choices,
    // editing and a multi-document workspace retain their own failure handling.
    auto OpenExternal = [Window, Surface, AutomaticViewers](hc::plugins::HostedViewerSession::DocumentInput Input) {
        auto Candidates = AutomaticViewers();
        for (auto& Candidate : Candidates) Candidate.writer_ = Input.writer_;
        Window->escape_ = {};
        Window->setWindowTitle(QString::fromStdString(Input.source_->Describe().name_));
        Surface->OpenAutomatic(std::move(Candidates), std::move(Input.source_), {});
    };
    connect(Surface, &QtPluginViewerSurface::NoMatch, Phase, [Window, Completion] {
        if (Completion) Completion(false, "viewer-no-match");
        Window->reject();
    });
    using Input = hc::plugins::HostedViewerSession::DocumentInput;
    auto Retry = Standalone && AutomaticViewers ? std::make_shared<Input>(Input{First, Options.writer_}) : nullptr;
    connect(Surface, &QtPluginViewerSurface::Failed, Phase, [this, Window, Surface, Expected, Completion, HideTransport, Binary = Options.binaryPath_, Retry, OpenExternal](const QString& Code) {
        if (Retry && Retry->source_ && QtPluginViewerSurface::IsFormatRejection(Code)) {
            if (HideTransport) Window->show();
            OpenExternal(std::exchange(*Retry, {})); return;
        }
        // A failed first open has no presented document. Its error dialog
        // must be dismissible even if the helper has stopped processing IPC.
        if (HideTransport && Expected == 1 && Window->isHidden() && !Surface->IsReady()) {
            const auto Documents = Surface->Details().documentState_["documents"].toArray();
            if (Documents.isEmpty() || (Documents.size() == 1 && !Documents.first().toObject()["dirty"].toBool()
                && !Documents.first().toObject()["saving"].toBool())) {
                Window->closeRequested_ = {};
                Window->escape_ = {};
            }
        }
        Window->setWindowTitle(QObject::tr("문서를 열 수 없습니다: %1").arg(Code)); if (Completion) Completion(false, Code);
        if (HideTransport) Window->show();
        if (reviewPlugin_) hc::plugins::OfferPluginReview(Window, Code, Binary, [Window, Review = reviewPlugin_](const QString& Path) { Window->close(); Review(Path); });
    });
    connect(Surface, &QtPluginViewerSurface::Ready, Phase, [Surface, Window, Phase, Expected, Completion, Standalone, HideTransport, Waiting = Pending,
        PreparedInputs, Retry, Inputs = std::move(Inputs)](const QString&) mutable {
        if (std::exchange(Waiting, false)) {
            // The adopted empty viewer finished initializing its document channel.
            if (Surface->OpenPrepared(std::exchange(PreparedInputs, {}))) return;
            Window->setWindowTitle(QObject::tr("문서를 열 수 없습니다: %1").arg("document-channel-not-ready"));
            if (HideTransport) Window->show();
            if (Completion) Completion(false, "document-channel-not-ready");
            return;
        }
        if (Retry) *Retry = {};
        if (!Inputs.empty()) { const auto Queued = Surface->OpenDocuments(std::exchange(Inputs, {})); if (!Queued.HasValue()) { if (Completion) Completion(false, QString::fromStdString(Queued.Failure().code_)); return; } }
        if (!Completion) return;
        if (!Surface->Details().documentChannel_) { Completion(true, {}); return; }
        // A large document may load for longer than this as long as its state keeps changing.
        auto* Timer = new QTimer(Phase); auto Watch = std::make_shared<hc::document::DocumentProgressWatch>(std::chrono::seconds(30));
        connect(Timer, &QTimer::timeout, Phase, [Timer, Watch, Surface, Window, Phase, Expected, Completion, Standalone, HideTransport, EpubPresented=false]() mutable {
            // Ready normally includes the entire single document. Check on the
            // next event turn and retain the slower retry for multipart opens.
            if (!Timer->interval()) Timer->setInterval(50);
            const auto Details = Surface->Details(); const auto Documents = Details.documentState_["documents"].toArray();
            QString Error; bool Loading = Documents.size() != Expected;
            if (Details.commandError_) Error = QString::fromStdString(Details.commandError_->code_);
            for (const auto& Item : Documents) { const auto Record = Item.toObject(); Loading |= Record["loading"].toBool(); if (!Record["error"].toString().isEmpty()) Error = Record["error"].toString(); }
            if(Standalone && !EpubPresented && Error.isEmpty() && Documents.size()==Expected) {
                bool EpubSource=false, Bound=true;
                for(const auto& Item:Documents) {
                    const auto Record=Item.toObject(); Bound &= !Record["sourceToken"].toString().isEmpty();
                    EpubSource |= Record["view"].toObject()["viewId"]=="epub" && Record["sourceReady"].toBool();
                }
                if(EpubSource && Bound) {
                    // The EPUB first frame requires a visible surface. Original-provider
                    // bindings are complete; completion still waits for actual rendering.
                    const auto Presented=Surface->SendDocument({{"action","present"}});
                    if(Presented.HasValue()) { EpubPresented=true; Window->hide(); }
                    else Error=QString::fromStdString(Presented.Failure().code_);
                }
            }
            if (Error.isEmpty() && Loading && !Watch->Stalled(Details.documentState_, SessionProgress(Details))) return;
            if (Error.isEmpty() && Loading) Error = "document-open-timeout";
            Timer->stop(); Timer->deleteLater();
            if (Error.isEmpty() && Standalone) {
                // Hide the loading dialog before the separate top-level viewer
                // is presented. Hiding an active QDialog afterwards can return
                // the foreground to HyperCommander over the viewer.
                Window->hide();
                const auto Presented = Surface->SendDocument({{"action", "present"}});
                if (!Presented.HasValue()) {
                    Error = QString::fromStdString(Presented.Failure().code_);
                    Window->show();
                }
                else {
                    auto* PresentTimer = new QTimer(Phase);
                    auto PresentWatch = std::make_shared<hc::document::DocumentProgressWatch>(std::chrono::seconds(10));
                    connect(PresentTimer, &QTimer::timeout, Phase,
                        [PresentTimer, PresentWatch, Surface, Window, Completion, Sequence = Presented.Value()] {
                            const auto Details = Surface->Details();
                            if (Details.commandSequence_ < Sequence && !PresentWatch->Stalled(Details.documentState_, SessionProgress(Details))) return;
                            PresentTimer->stop(); PresentTimer->deleteLater();
                            const auto Failure = Details.commandError_ ? QString::fromStdString(Details.commandError_->code_)
                                : Details.commandSequence_ < Sequence ? QString("viewer-present-timeout") : QString{};
                            if (Failure.isEmpty()) {
                                // The viewer belongs to the isolated host. Its own
                                // activation request can be denied while HC is in
                                // front, so the foreground owner hands it focus.
                                bool Parsed = false;
                                const auto Value = Details.documentReply_["nativeWindow"].toString().toULongLong(&Parsed, 16);
                                const auto Viewer = reinterpret_cast<HWND>(quintptr(Value));
                                DWORD Process = 0;
                                const auto Main = Window->parentWidget()
                                    ? reinterpret_cast<HWND>(Window->parentWidget()->winId()) : nullptr;
                                if (Parsed && Viewer && Details.host_.processId_
                                    && GetWindowThreadProcessId(Viewer, &Process) && Process == Details.host_.processId_
                                    && GetAncestor(Viewer, GA_ROOT) == Viewer && IsWindowVisible(Viewer)) {
                                    if (GetForegroundWindow() == Main) {
                                        if (IsIconic(Viewer)) ShowWindow(Viewer, SW_RESTORE);
                                        SetForegroundWindow(Viewer);
                                    }
                                    // A warm helper can reject its initial focus
                                    // request before HC grants the foreground.
                                    // Replay it on the helper's GUI thread only
                                    // after its own top-level window is in front.
                                    if (GetForegroundWindow() == Viewer)
                                        Surface->SendDocument({{"action", "focus"}});
                                }
                            } else {
                                Window->setWindowTitle(QObject::tr("문서를 열 수 없습니다: %1").arg(Failure));
                                Window->show();
                            }
                            Completion(Failure.isEmpty(), Failure);
                        });
                    PresentTimer->start(10); return;
                }
            }
            if (!Error.isEmpty()) {
                Window->setWindowTitle(QObject::tr("문서를 열 수 없습니다: %1").arg(Error));
                if (HideTransport && !EpubPresented) Window->show();
            }
            Completion(Error.isEmpty(), Error);
        }); Timer->start(0);
    });
    if (Prepared) {
        if (!Surface->OpenPrepared(std::move(PreparedInputs))) { Window->deleteLater(); return nullptr; }
    } else if (AutomaticViewers && !Standalone) OpenExternal({std::move(First), Options.writer_});
    else if (!Pending) Surface->Open(std::move(Options), std::move(First));
    if (!EpubStandalone && preparedOptions_ && !preparedWindow_) QTimer::singleShot(500, this, [this] { if (preparedOptions_ && !closing_) PreparePlugin(*preparedOptions_); });
    if (!HideTransport) { Window->show(); Surface->setFocus(); }
    return Window;
}
void QtViewerHost::CloseAll()
{
    closing_ = true;
    if (preparedWindow_) { delete preparedWindow_.data(); preparedWindow_ = nullptr; preparedSurface_ = nullptr; }
    for (auto& Surface : surfaces_) if (Surface) Surface->Close();
    service_->CancelAll();
    if (pluginViewer_) pluginViewer_->CloseAll();
}
bool QtViewerHost::IsIdle() const { return service_->IsIdle() && (!pluginViewer_ || pluginViewer_->IsIdle()); }
bool QtViewerHost::eventFilter(QObject* Object, QEvent* Event)
{
    if (Object == main_ && Event->type() == QEvent::Close)
    {
        for (const auto& Surface : surfaces_) {
            if (Surface && !Surface->RequestClose()) {
                // The helper may be waiting for a save/discard decision. Leave
                // every session alive; the user can retry exit after resolving it.
                static_cast<QCloseEvent*>(Event)->ignore();
                return true;
            }
        }
        // F3's standalone helpers have hidden transport dialogs rather than a
        // QtViewerSurface. They own editable documents too: ask their document
        // channel before graceful runtime stop, including while a save prompt
        // is already open. A rejected close leaves every runtime and lease alive.
        for (auto* Window : main_->findChildren<QDialog*>("hc.document.workspace")) {
            auto* Surface = Window->findChild<QtPluginViewerSurface*>();
            if (!Surface || !Surface->Details().documentChannel_) continue;
            if (!Window->close()) { static_cast<QCloseEvent*>(Event)->ignore(); return true; }
        }
        CloseAll();
        if (!IsIdle())
        {
            // The updater must retain its restart request across this deferred
            // close, while still cancelling it for a genuine close rejection.
            main_->setProperty("hc.viewer.closePending", true);
            static_cast<QCloseEvent*>(Event)->ignore(); closeTimer_->start(); return true;
        }
    }
    return QObject::eventFilter(Object, Event);
}
