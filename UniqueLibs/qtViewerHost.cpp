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
    if (Factory) {
        pluginViewer_ = std::make_unique<QtPluginViewerController>(Main, std::move(Factory));
        pluginViewer_->setParent(this);
    }
    choices_ = std::move(Choices);
    selection_ = std::move(Selection);
    setObjectName("hc.viewer.host"); Main->installEventFilter(this);
    closeTimer_ = new QTimer(this); closeTimer_->setInterval(16);
    connect(closeTimer_, &QTimer::timeout, this, [this] {
        service_->Collect();
        if (!IsIdle()) return;
        closeTimer_->stop();
        const QPointer<QtViewerHost> Alive(this);
        retryClose();
        if (Alive && pluginViewer_ && !closeTimer_->isActive()) pluginViewer_->SetClosing(false);
    });
    exitTimer_ = new QTimer(this); exitTimer_->setInterval(16);
    connect(exitTimer_, &QTimer::timeout, this, &QtViewerHost::pumpExit);
}
void QtViewerHost::retryClose()
{
    if (!main_) return;
    main_->setProperty("hc.viewer.closePending", false);
    const QPointer<QtViewerHost> Alive(this);
    const auto Retry = std::exchange(retryClose_, {});
    retrying_ = true;
    const bool Closed = Retry ? Retry() : main_->close();
    if (!Alive) return;
    retrying_ = false;
    if (Closed || !main_ || main_->property("hc.viewer.closePending").toBool() || (keeper_.continues_ && keeper_.continues_())) return;
    Abandon();
}
void QtViewerHost::Abandon()
{
    if (keeper_.resume_) keeper_.resume_();
    if (keeper_.abandoned_) keeper_.abandoned_();
}
void QtViewerHost::DocumentsDone(bool Kept)
{
    if (!std::exchange(documentsAsked_, false) || !main_) return;
    if (!Kept) {
        main_->setProperty("hc.viewer.closePending", false);
        retryClose_ = {};
        if (keeper_.abandoned_) keeper_.abandoned_();
        return;
    }
    const QPointer<QtViewerHost> Alive(this);
    agreed_ = documentsKept_ = true;
    retryClose();
    if (Alive) agreed_ = documentsKept_ = false;
}
void QtViewerHost::SetMain(QWidget* Window)
{
    if (main_) main_->removeEventFilter(this);
    main_ = Window;
}
bool QtViewerHost::Drain(QWidget* Window)
{
    SetMain(Window);
    QCloseEvent Event;
    return !eventFilter(Window, &Event);
}

void QtViewerHost::ReleaseWindow(QWidget* Window, QWidget* Next)
{
    if (main_ == Window) SetMain(Next);
    if (pluginViewer_) pluginViewer_->ReleaseWindow(Window, Next);
    if (!Next) return;
    for (auto* Dialog : Window->findChildren<QDialog*>(QString(), Qt::FindDirectChildrenOnly)) {
        if (Dialog != preparedWindow_ && Dialog->objectName() != "hc.viewer.full"
            && Dialog->objectName() != "hc.document.workspace" && !dynamic_cast<ViewerDialog*>(Dialog)) continue;
        const bool Visible = Dialog->isVisible();
        const auto Geometry = Dialog->saveGeometry();
        Dialog->setParent(Next, Dialog->windowFlags());
        Dialog->restoreGeometry(Geometry);
        if (Visible) Dialog->show();
    }
}

QList<QtViewerHost::LostDocument> QtViewerHost::Losing() const
{
    QList<LostDocument> Result;
    const auto Windows = windows_ ? windows_() : QList<QWidget*>{main_.data()};
    for (const auto& Surface : surfaces_) {
        if (!Surface || !Windows.contains(Surface->window()) || (Surface->Unsaved() && keeper_.place_ && keeper_.place_(Surface))) continue;
        if (const auto Name = Surface->DirtyName(); !Name.isEmpty()) Result.append({Surface.data(), Name, true, Surface->Content().value_or(hc::ui::UnsavedItem{})});
    }
    if (keeper_.losing_) Result += keeper_.losing_();
    return Result;
}
void QtViewerHost::Drop(const QList<LostDocument>& Items)
{
    dropped_.clear();
    for (const auto& Item : Items) if (auto* Surface = dynamic_cast<QtViewerSurface*>(Item.view_.data())) dropped_.append({Surface, Item.content_});
    if (keeper_.drop_) keeper_.drop_(Items);
}
const QtViewerHost::Dropped* QtViewerHost::answerOf(const QtViewerSurface* Surface) const
{
    const auto Item = std::ranges::find_if(dropped_, [Surface](const auto& Each) { return Surface && Each.surface_ == Surface; });
    return Item == dropped_.end() ? nullptr : &*Item;
}
void QtViewerHost::revoke(QtViewerSurface* Surface)
{
    dropped_.removeIf([Surface](const auto& Each) { return Each.surface_ == Surface; });
    refused_.push_back(Surface);
}
bool QtViewerHost::canExit(const QtViewerSurface* Surface) const
{
    if (answerOf(Surface)) return true;
    if (std::ranges::any_of(refused_, [Surface](const auto& Item) { return Item == Surface; })) return false;
    return Surface->Unsaved() ? keeper_.place_ && keeper_.place_(Surface) : Surface->CanUnpin();
}
// 미리 보기가 여러 워크스페이스에 열려 있어도 한 번에 닫는다. 뷰어들이 같은 복구 색인을 잠그므로 하나씩 묻는다.
void QtViewerHost::pumpExit()
{
    using State = QtViewerSurface::Exit;
    bool Refused = false;
    while (exitAt_ < exits_.size()) {
        auto& Item = exits_[exitAt_];
        auto* Surface = Item.surface_.data();
        const auto* Answer = answerOf(Surface);
        const bool Drops = Answer != nullptr;
        auto Now = !Surface ? State::Clean : Drops ? State::Waiting : Item.asked_ ? Surface->ExitState() : State::Retry;
        if (Drops) {
            const auto Reply = Surface->Check(Answer->content_);
            if (Reply != hc::ui::CloseReply::Waiting) Now = Reply == hc::ui::CloseReply::Closed ? State::Clean : State::Refused;
        }
        if (Now == State::Retry) {
            // 고친 것이 없는데 그리기가 끝나지 않은 뷰어는 오래 기다리지 않는다.
            if (Item.asked_ && !Surface->Unsaved() && Surface->CanUnpin() && exitClock_.elapsed() > 1000) Now = State::Clean;
            else {
                // 기다리는 사이에 고치기 시작했을 수 있다.
                const bool Unsaved = Surface->Unsaved().has_value();
                Item.kept_ = Unsaved && keeper_.place_ ? keeper_.place_(Surface) : std::function<void()>{};
                if ((Unsaved && !Item.kept_) || !Surface->PrepareExit()) Now = State::Refused;
                else { Item.asked_ = true; Now = State::Waiting; }
            }
        }
        if (Now == State::Waiting) {
            if (exitClock_.elapsed() < (hurried_ ? 1000 : 5000)) return;
            exitTimer_->stop();
            const QPointer<QtViewerHost> Alive(this);
            const auto Rest = exits_.size() - exitAt_;
            hc::ui::MessageDialog Box(QMessageBox::Question, QObject::tr("문서 보관"),
                (Rest > 1 ? QObject::tr("뷰어가 문서를 보관하고 있습니다. 남은 문서는 %1개입니다. 더 기다리시겠습니까?").arg(Rest)
                    : QObject::tr("뷰어가 문서를 보관하고 있습니다. 더 기다리시겠습니까?"))
                    + '\n' + QObject::tr("지금 끝내면 마지막에 고친 내용이 빠질 수 있습니다."),
                QMessageBox::NoButton, main_);
            Box.setObjectName("hc.viewer.waitExit");
            auto* Wait = Box.addButton(QObject::tr("더 기다리기"), QMessageBox::AcceptRole);
            auto* Leave = Box.addButton(QObject::tr("지금 끝내기"), QMessageBox::DestructiveRole);
            Box.setDefaultButton(Wait); Box.setEscapeButton(Wait);
            if (!hurried_) Box.exec();
            if (!Alive) return;
            exitTimer_->start();
            if (!hurried_ && Box.clickedButton() != Leave) { exitClock_.start(); return; }
            hurried_ = true;
            Now = Item.kept_ ? State::Kept : State::Clean;
        }
        if (Now == State::Refused) { revoke(Surface); Refused = true; break; }
        // 보관한 문서는 뷰어에서 이미 닫혔다. 창이 닫히지 않으면 부른 쪽이 다시 연다.
        if (Now == State::Kept && Surface) { if (Item.kept_) Item.kept_(); Surface->Close(); }
        ++exitAt_;
        // 버리기로 한 것은 맨 뒤에 모여 있다. 하나마다 새로 세지 않고 모두 합쳐 한 번만 기다린다.
        if (!Drops) exitClock_.start();
    }
    exitTimer_->stop(); exits_.clear(); exitAt_ = 0;
    const QPointer<QtViewerHost> Alive(this);
    agreed_ = !Refused;
    retryClose();
    if (Alive) agreed_ = false;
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
    auto* Window = new QDialog(Owner()); Window->setObjectName("hc.viewer.full"); Window->setAttribute(Qt::WA_DeleteOnClose);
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
    if (Inputs.front().sessionId_.isEmpty()) Inputs.front().sessionId_ = Options.sessionId_;
    // 다른 뷰어에 원본만 열면 사용자가 보관한 편집본을 잃어버린 것처럼 보인다.
    if (std::ranges::any_of(Inputs, [](const auto& Input) { return !Input.sessionId_.isEmpty(); })) {
        if (!Standalone) {
            if (Completion) Completion(false, "document-session-unsupported");
            return nullptr;
        }
        AutomaticViewers = {};
    }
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
    auto* Window = Prepared || Pending ? static_cast<ViewerDialog*>(preparedWindow_.data()) : new ViewerDialog(Owner());
    if ((Prepared || Pending) && Window->parentWidget() != Owner()) Window->setParent(Owner(), Window->windowFlags());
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
        if (!Details.documentChannel_ || Details.idle_ || (Details.host_.processId_ && !Details.host_.running_)) return true;
        if (!Details.HasDocumentState(Sequence)) return false;
        if (Details.documentState_["closeRequested"].toBool()) return true;
        const auto Sent = Surface->SendDocument({{"action", "requestViewerClose"}});
        if (Sent.HasValue()) Sequence = Sent.Value();
        return false;
    };
    const auto Expected = Inputs.size();
    auto PreparedInputs = Prepared || Pending ? Inputs : std::vector<hc::plugins::HostedViewerSession::DocumentInput>{};
    Options.video_ = Inputs.front().video_;
    Options.sessionId_ = Inputs.front().sessionId_;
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
        if (!exits_.empty() || documentsAsked_) { static_cast<QCloseEvent*>(Event)->ignore(); return true; }
        // 트레이에 숨는 것은 끝내기가 아니다. 고치던 미리 보기와 F3 창은 그대로 둔다.
        const bool Hiding = keeper_.hiding_ && keeper_.hiding_();
        const auto Stays = [this, Hiding](const QtViewerSurface* Surface) { return Hiding && Surface->AsksToClose(); };
        bool Left = false;
        std::vector<Exiting> Waiting;
        for (const auto& Surface : surfaces_) {
            if (!Surface) continue;
            if (Stays(Surface)) { Left = true; continue; }
            if (agreed_) {
                // 확인한 뒤 창이 닫히기까지 더 고쳤을 수 있다.
                const auto* Answer = answerOf(Surface);
                const auto Now = Answer ? Surface->Content() : std::nullopt;
                if (!Now || *Now == Answer->content_) continue;
                revoke(Surface);
            }
            if (canExit(Surface)) { Waiting.push_back({Surface}); continue; }
            if (keeper_.reveal_ && Surface->IsPinned()) keeper_.reveal_(Surface);
            if (!Surface->RequestClose()) {
                // The helper may be waiting for a save/discard decision. Leave
                // every session alive; the user can retry exit after resolving it.
                refused_.clear();
                static_cast<QCloseEvent*>(Event)->ignore();
                return true;
            }
        }
        // F3's standalone helpers have hidden transport dialogs rather than a
        // QtViewerSurface. They own editable documents too: ask their document
        // channel before graceful runtime stop, including while a save prompt
        // is already open. A rejected close leaves every runtime and lease alive.
        const auto Windows = windows_ ? windows_() : QList<QWidget*>{main_.data()};
        for (auto* Main : Windows) for (auto* Window : Main->findChildren<QDialog*>("hc.document.workspace")) {
            auto* Surface = Window->findChild<QtPluginViewerSurface*>();
            if (!Surface || !Surface->Details().documentChannel_) continue;
            if (Hiding && std::ranges::any_of(Surface->Details().documentState_["documents"].toArray(), [](const QJsonValue& Item) { return Item["dirty"].toBool() || Item["saving"].toBool(); })) { Left = true; continue; }
            if (!Window->close()) { static_cast<QCloseEvent*>(Event)->ignore(); return true; }
        }
        refused_.clear();
        if (!Waiting.empty()) {
            // 버리기로 한 것은 마지막에 확인한다. 앞에서 기다리는 동안 고친 것까지 알 수 있다.
            std::ranges::stable_partition(Waiting, [this](const auto& Item) { return !answerOf(Item.surface_); });
            exits_ = std::move(Waiting); exitAt_ = 0; hurried_ = false;
            exitClock_.start(); exitTimer_->start();
            main_->setProperty("hc.viewer.closePending", true);
            static_cast<QCloseEvent*>(Event)->ignore(); return true;
        }
        if (!Hiding && !documentsKept_ && keeper_.documents_) {
            documentsAsked_ = true;
            if (!keeper_.documents_()) {
                main_->setProperty("hc.viewer.closePending", true);
                static_cast<QCloseEvent*>(Event)->ignore(); return true;
            }
            documentsAsked_ = false;
        }
        if (Left) {
            for (const auto& Surface : surfaces_) if (Surface && !Stays(Surface)) Surface->Close();
            return QObject::eventFilter(Object, Event);
        }
        CloseAll();
        if (!IsIdle())
        {
            // The updater must retain its restart request across this deferred
            // close, while still cancelling it for a genuine close rejection.
            main_->setProperty("hc.viewer.closePending", true);
            if (pluginViewer_) pluginViewer_->SetClosing(true);
            static_cast<QCloseEvent*>(Event)->ignore(); closeTimer_->start(); return true;
        }
    }
    return QObject::eventFilter(Object, Event);
}
